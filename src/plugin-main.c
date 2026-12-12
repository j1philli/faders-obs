/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of
 * the GNU General Public License as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Faders OBS plugin: sends your audio as separate layers (faders) so viewers can mix them.
//
// Each fader is a set of OBS sources, mixed by the plugin from per-source audio (mixer.c),
// plus "Everything else". A whole OBS track can group sources on a fader.
//
// Tools → Faders opens a Qt window of its own (src/ui/); a private "Faders" source holds the
// settings, which persist in the plugin's config folder. OBS 32.2 or newer (src/obs-version.h).
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>
#include <util/threading.h>
#include <util/dstr.h>
#include <util/config-file.h>
#include <callback/calldata.h>
#include <callback/proc.h>
#include <stdlib.h>
#include <time.h>
#include "uplink.h"
#include "mixer.h"
#include "fader-settings.h"
#include "placement.h"
#include "split.h"
#include "splitmix.h"
#include "logring.h"
#include "report.h"
#include "sysinfo.h"
#include "obs-version.h"
#include "ui/frontend.h"
#include "panel.h"
#include "names.h"
#include "meters.h"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("faders", "en-US")

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Faders: let viewers set their own levels for your voice, game, music and more.";
}

#define SOURCE_ID "faders_uplink"
#define PORTAL_URL "https://faders.tv/portal/"
#define PORTAL_KEYS_URL "https://faders.tv/portal/#plugin-keys"
#define DOWNLOAD_URL "https://faders.tv/streamers/#download"
#define DOCS_URL "https://faders.tv/docs/faders-sources/"
#define SETUP_URL "https://faders.tv/docs/streamer-setup/"
#define SUPPORT_URL "https://faders.tv/support/"
// Production hub. The key alone identifies the channel, so streamers only paste their key. The
// server isn't shown in the settings; tests point it elsewhere through faders_configure.
#define DEFAULT_SERVER "wss://hub.faders.tv/ingest"
// Tracks on faders (placement.h): [{"track": 3, "fader": "Music", "at": 17}, …], one entry per track
// at most; "at" is when it went on (the placement clock, below).
#define S_TRACK_FADERS "track_faders"
// 0.4.0 mapped OBS tracks to faders as top-level "track:<1-6>" keys, a rule nobody chose per source:
// erased. A track goes on a fader now only by the streamer's move (track_faders, placement.h).
#define LEGACY_TRACK_PREFIX "track:"
// Set once Tools → Faders has been opened on a first start (see open_on_first_start).
#define S_FIRST_START "first_start_done"
// Where Tools → Faders' window was and how big (base64, src/ui/window.hpp).
#define S_WINDOW "window_state" // Tools → Faders: where it is, its size, Show's Sources/Tracks/All

static obs_source_t *settings_source; // private, never shown in a scene
static fdr_uplink_t *uplink;
static fdr_mixer_t *mixer;
static pthread_mutex_t uplink_mu = PTHREAD_MUTEX_INITIALIZER;
static _Atomic bool streaming;
static bool have_window;  // OBS has a main window to open Tools → Faders' window from
static bool frontend_loaded;
static uint64_t loaded_ns, stream_started_ns; // for the debug report's uptimes
static int forced_stream_track; // headless tests: faders_watch_stream_track
static int forced_transition_ms; // headless tests: faders_transition_duration
static int max_stems_seen = FDR_MAX_FADERS; // the mixer's cap: none until the hub says
static _Atomic bool mixer_unavailable; // incompatible audio settings or worker startup failed

static char *config_file(void)
{
	return obs_module_config_path("settings.json");
}

// What the plugin itself remembers: the hub's last hello for this key (who it is, the plan, the
// platforms, the faders and splitMaxFaders), the update notice, the first start. Kept out of the
// source's settings, which hold only what the window edits: the hub saying hello is no edit, and
// settings put back to an earlier copy don't lose it. Saved in the same settings.json.
static obs_data_t *plugin_state;
static const char *const STATE_KEYS[] = {"account", "account_key", "account_plan", "account_platforms", "account_faders", "account_split_max_faders",
					 "update_available", "update_announced", S_FIRST_START, S_WINDOW, NULL};

// Move any of those found in `settings` (a settings.json from before, a script) into plugin_state.
static bool adopt_state(obs_data_t *settings)
{
	bool any = false;
	for (const char *const *k = STATE_KEYS; settings && *k; k++) {
		if (!obs_data_has_user_value(settings, *k))
			continue;
		obs_data_item_t *item = obs_data_item_byname(settings, *k);
		enum obs_data_type type = obs_data_item_gettype(item);
		if (type == OBS_DATA_STRING)
			obs_data_set_string(plugin_state, *k, obs_data_item_get_string(item));
		else if (type == OBS_DATA_NUMBER)
			obs_data_set_int(plugin_state, *k, obs_data_item_get_int(item));
		else if (type == OBS_DATA_BOOLEAN)
			obs_data_set_bool(plugin_state, *k, obs_data_item_get_bool(item));
		obs_data_item_release(&item);
		obs_data_erase(settings, *k);
		any = true;
	}
	return any;
}

// settings.json: the settings the window edits plus what the plugin remembers.
static void save_settings(obs_data_t *settings)
{
	obs_data_t *all = obs_data_create();
	if (settings)
		obs_data_apply(all, settings);
	obs_data_apply(all, plugin_state);
	char *path = config_file();
	obs_data_save_json_safe(all, path, "tmp", "bak");
	bfree(path);
	obs_data_release(all);
}

static void update_available(const char *version);

// ── Fader names from the settings' editable list ───────────────────────────────────────

// Which fader each OBS track (1–6) is on, by name ("" = none), and when it was put there (the
// placement clock). The split fader never carries a track (it holds one source per platform): a
// saved one that ends up there (a fader removed, then the split fader renamed to its name) counts
// as on no fader. Everything reads tracks through here.
struct track_set {
	char fader[FDR_TRACKS][FDR_STEM_NAME_MAX];
	long long at[FDR_TRACKS];
};
// As saved (track_faders_saved: what a change writes back, so a track hidden by the split fader
// isn't lost), or as it counts (track_faders).
static void track_faders_saved(obs_data_t *s, struct track_set *out)
{
	memset(out, 0, sizeof(*out));
	obs_data_array_t *arr = obs_data_get_array(s, S_TRACK_FADERS);
	for (size_t i = 0; arr && i < obs_data_array_count(arr); i++) {
		obs_data_t *x = obs_data_array_item(arr, i);
		const long long t = obs_data_get_int(x, "track");
		if (t >= 1 && t <= FDR_TRACKS) {
			snprintf(out->fader[t - 1], FDR_STEM_NAME_MAX, "%s", obs_data_get_string(x, "fader"));
			out->at[t - 1] = obs_data_get_int(x, "at");
		}
		obs_data_release(x);
	}
	obs_data_array_release(arr);
}
static void track_faders(obs_data_t *s, struct track_set *out)
{
	track_faders_saved(s, out);
	const char *split = obs_data_get_string(s, FDR_SPLIT_FADER_KEY);
	for (int t = 0; t < FDR_TRACKS; t++)
		if (*split && !astrcmpi(split, out->fader[t])) {
			out->fader[t][0] = 0;
			out->at[t] = 0;
		}
}
static obs_data_array_t *track_faders_array(const struct track_set *tracks)
{
	obs_data_array_t *arr = obs_data_array_create();
	for (int t = 0; t < FDR_TRACKS; t++) {
		if (!tracks->fader[t][0])
			continue;
		obs_data_t *x = obs_data_create();
		obs_data_set_int(x, "track", t + 1);
		obs_data_set_string(x, "fader", tracks->fader[t]);
		obs_data_set_int(x, "at", tracks->at[t]);
		obs_data_array_push_back(arr, x);
		obs_data_release(x);
	}
	return arr;
}

// Every audio input, each with a reference: read and changed after OBS's source list is unlocked
// (obs_enum_sources holds it, and reading a placement can take the plugin's and the mixer's locks,
// which the mixer holds while it enumerates: never both orders). Free with inputs_free.
struct inputs {
	obs_source_t **s;
	size_t n, cap;
};
static bool is_audio_input(obs_source_t *s);
static bool collect_input(void *param, obs_source_t *s)
{
	struct inputs *in = param;
	if (!is_audio_input(s) || obs_source_removed(s))
		return true;
	obs_source_t *ref = obs_source_get_ref(s);
	if (!ref)
		return true;
	if (in->n == in->cap) {
		in->cap = in->cap ? in->cap * 2 : 64;
		in->s = brealloc(in->s, sizeof(*in->s) * in->cap);
	}
	in->s[in->n++] = ref;
	return true;
}
static void inputs_get(struct inputs *in)
{
	memset(in, 0, sizeof(*in));
	obs_enum_sources(collect_input, in);
}
static void inputs_free(struct inputs *in)
{
	for (size_t i = 0; i < in->n; i++)
		obs_source_release(in->s[i]);
	bfree(in->s);
	memset(in, 0, sizeof(*in));
}

// The placement clock (placement.h: the last action wins between a source's own placement and a
// track's box). One stamp per action, later = higher: milliseconds since 1970, or one past the
// highest stamp saved anywhere (sources, tracks) if that's more, so it never goes back, whatever
// the system clock or the scene collection does. UI thread.
static long long placement_clock;
static long long next_at(void)
{
	long long high = placement_clock;
	struct inputs in;
	inputs_get(&in);
	for (size_t i = 0; i < in.n; i++) {
		obs_data_t *priv = obs_source_get_private_settings(in.s[i]);
		long long ticked[FDR_TRACKS];
		fdr_read_ticked_at(priv, ticked);
		const long long placed = obs_data_get_int(priv, FDR_PLACED_AT_SETTING);
		high = placed > high ? placed : high;
		for (int t = 0; t < FDR_TRACKS; t++)
			high = ticked[t] > high ? ticked[t] : high;
		obs_data_release(priv);
	}
	inputs_free(&in);
	if (settings_source) {
		obs_data_t *settings = obs_source_get_settings(settings_source);
		struct track_set tf;
		track_faders_saved(settings, &tf);
		for (int t = 0; t < FDR_TRACKS; t++)
			high = tf.at[t] > high ? tf.at[t] : high;
		obs_data_release(settings);
	}
	const long long now = (long long)time(NULL) * 1000;
	placement_clock = now > high ? now : high + 1;
	return placement_clock;
}

// The fader list as of the last update (main thread), to tell a rename from other edits.
static char last_names[FDR_MAX_FADERS][FDR_STEM_NAME_MAX];
static int n_last_names = -1;

// Every fader name used this session (main thread), newest last: the log can hold renamed and
// removed ones, which a debug report with names off must hide too.
#define USED_NAMES 128
static char used_names[USED_NAMES][FDR_STEM_NAME_MAX];
static int n_used_names;
static void remember_names(const char names[][FDR_STEM_NAME_MAX], int n)
{
	for (int i = 0; i < n; i++) {
		bool known = false;
		for (int j = 0; j < n_used_names && !known; j++)
			known = strcmp(used_names[j], names[i]) == 0;
		if (known || !names[i][0])
			continue;
		if (n_used_names == USED_NAMES) { // full: forget the oldest
			memmove(used_names[0], used_names[1], sizeof(used_names[0]) * (USED_NAMES - 1));
			n_used_names--;
		}
		snprintf(used_names[n_used_names++], FDR_STEM_NAME_MAX, "%s", names[i]);
	}
}

// ── Starting / stopping ─────────────────────────────────────────────────────────────────

static bool should_run(obs_data_t *s)
{
	if (!obs_data_get_bool(s, "enabled"))
		return false;
	if (!*obs_data_get_string(s, "server") || !*obs_data_get_string(s, "key"))
		return false;
	return streaming || !obs_data_get_bool(s, "only_live");
}

// The track (1-6) the stream's audio encoder mixes from; 0 when not streaming (or headless).
static int stream_audio_track(void)
{
	if (forced_stream_track)
		return forced_stream_track;
	obs_output_t *out = obs_frontend_get_streaming_output();
	if (!out)
		return 0;
	obs_encoder_t *enc = obs_output_get_audio_encoder(out, 0);
	int track = enc ? (int)obs_encoder_get_mixer_index(enc) + 1 : 0;
	obs_output_release(out);
	return track;
}

// The track OBS streams, live or not (Tools → Faders marks it): the stream's encoder when there
// is one, else the profile's choice (Advanced output: Streaming → Audio Track; Simple: Track 1).
static int streamed_track(void)
{
	int track = stream_audio_track();
	if (track > 0 || !frontend_loaded)
		return track > 0 ? track : 1;
	config_t *profile = obs_frontend_get_profile_config();
	const char *mode = profile ? config_get_string(profile, "Output", "Mode") : NULL;
	if (mode && astrcmpi(mode, "Advanced") == 0) {
		const int64_t t = config_get_int(profile, "AdvOut", "TrackIndex");
		if (t >= 1 && t <= 6)
			return (int)t;
	}
	return 1;
}

// Locked. Push the fader list (and the plan's allowance) into a running mixer.
static void apply_faders(obs_data_t *s)
{
	if (!mixer)
		return;
	char names[FDR_MAX_FADERS][FDR_STEM_NAME_MAX];
	int n = fader_names(s, names, FDR_MAX_FADERS);
	const char *ptrs[FDR_MAX_FADERS];
	for (int i = 0; i < n; i++)
		ptrs[i] = names[i];
	// The split fader (split.h) first: set_faders rebuilds, which applies it.
	int track = (int)obs_data_get_int(s, FDR_SPLIT_TRACK_KEY);
	fdr_splitmix_set(fdr_mixer_split(mixer), obs_data_get_string(s, FDR_SPLIT_FADER_KEY), track);
	struct track_set tf;
	track_faders(s, &tf);
	const char *tptrs[FDR_TRACKS];
	for (int t = 0; t < FDR_TRACKS; t++)
		tptrs[t] = tf.fader[t];
	fdr_mixer_set_track_faders(mixer, tptrs, tf.at); // stored; set_faders rebuilds once with both
	fdr_mixer_set_faders(mixer, ptrs, n, max_stems_seen);
}

// 0.4.0's track-to-fader settings are erased, never read: OBS ticks every new source for every
// track, so a track on a fader placed sources the streamer never chose. Whether any were there.
static bool erase_legacy_tracks(obs_data_t *s)
{
	bool any = false;
	for (int t = 1; t <= 6; t++) {
		char key[16];
		snprintf(key, sizeof(key), LEGACY_TRACK_PREFIX "%d", t);
		if (obs_data_has_user_value(s, key) || obs_data_has_default_value(s, key)) {
			obs_data_erase(s, key);
			any = true;
		}
	}
	if (any)
		fdr_log(LOG_INFO, "removed the old OBS track settings: tracks don't decide faders any more");
	return any;
}

// What the running uplink was started with (locked by uplink_mu).
static struct dstr run_server, run_key;

// Locked. The running uplink and mixer are what these settings ask for: only the fader list and
// the assignments can differ, and those are applied without a restart.
static bool running_as(obs_data_t *s)
{
	return uplink && mixer && should_run(s) && run_server.array && run_key.array && strcmp(run_server.array, obs_data_get_string(s, "server")) == 0 &&
	       strcmp(run_key.array, obs_data_get_string(s, "key")) == 0;
}

static void apply(obs_data_t *s)
{
	pthread_mutex_lock(&uplink_mu);
	fdr_mixer_stop(mixer);
	mixer = NULL;
	fdr_uplink_stop(uplink);
	uplink = NULL;
	mixer_unavailable = false;
	if (s && should_run(s)) {
		fdr_uplink_config cfg = {.server = obs_data_get_string(s, "server"), .key = obs_data_get_string(s, "key"), .update_available = update_available};
		dstr_copy(&run_server, cfg.server);
		dstr_copy(&run_key, cfg.key);
		int stream_track = stream_audio_track();
		uplink = fdr_uplink_start(&cfg);
		// The mixer needs a stereo, 48 kHz output; without it nothing is sent.
		mixer = uplink ? fdr_mixer_start(uplink, stream_track ? stream_track : 1) : NULL;
		if (uplink && !mixer) {
			fdr_uplink_stop(uplink);
			uplink = NULL;
			mixer_unavailable = true;
		}
		if (mixer) {
			apply_faders(s);
			if (frontend_loaded)
				fdr_mixer_set_transition_duration(mixer, obs_frontend_get_transition_duration());
			else if (forced_transition_ms)
				fdr_mixer_set_transition_duration(mixer, forced_transition_ms);
		}
		if (uplink && (streaming || forced_stream_track))
			fdr_uplink_watch_stream_track(uplink, stream_track);
	}
	pthread_mutex_unlock(&uplink_mu);
}

static void apply_current(void)
{
	obs_data_t *s = settings_source ? obs_source_get_settings(settings_source) : NULL;
	apply(s);
	obs_data_release(s);
}

static void get_status(fdr_uplink_status *st)
{
	pthread_mutex_lock(&uplink_mu);
	fdr_uplink_get_status(uplink, st);
	// Remembered for the window when the plugin is idle (the mixer follows the hub itself).
	if (uplink && st->max_stems > 0)
		max_stems_seen = st->max_stems;
	pthread_mutex_unlock(&uplink_mu);
}

static void notify_window(void);

// The hub only says a release is newer when the plugin connects, which by default is only while
// live. Keeping the version in the settings lets the notice outlive the stream: Tools → Faders
// shows it and OBS's next start opens that window once.
static void remember_update(void *param)
{
	char *version = param;
	if (settings_source) {
		obs_data_t *settings = obs_source_get_settings(settings_source);
		if (strcmp(obs_data_get_string(plugin_state, "update_available"), version) != 0) {
			obs_data_set_string(plugin_state, "update_available", version);
			save_settings(settings);
		}
		obs_data_release(settings);
		notify_window();
	}
	bfree(version);
}

static void update_available(const char *version)
{
	obs_queue_task(OBS_TASK_UI, remember_update, bstrdup(version), false);
}

// The saved release, or NULL once this build is that version or newer (the user has updated).
static const char *pending_update(obs_data_t *settings)
{
	const char *latest = settings ? obs_data_get_string(plugin_state, "update_available") : "";
	int a[3], b[3];
	if (sscanf(latest, "%d.%d.%d", &a[0], &a[1], &a[2]) != 3 || sscanf(FDR_VERSION_STR, "%d.%d.%d", &b[0], &b[1], &b[2]) != 3)
		return NULL;
	for (int i = 0; i < 3; i++)
		if (a[i] != b[i])
			return a[i] > b[i] ? latest : NULL;
	return NULL;
}

// The end of a key: enough to tell whether the remembered account belongs to the key in the
// field, without keeping a second copy of the key.
static const char *key_tail(const char *key)
{
	size_t n = strlen(key);
	return n > 6 ? key + n - 6 : key;
}

// ── Text for the window ─────────────────────────────────────────────────────────────────
// The status, callouts and split lines are small pieces of HTML the window shows as rich text.

enum tone { TONE_NEUTRAL, TONE_OK, TONE_WARN, TONE_ERROR, TONE_ACCENT };

// Text for an HTML label: names come from the streamer and the hub.
static void cat_escaped(struct dstr *out, const char *s)
{
	for (; s && *s; s++) {
		if (*s == '&')
			dstr_cat(out, "&amp;");
		else if (*s == '<')
			dstr_cat(out, "&lt;");
		else if (*s == '>')
			dstr_cat(out, "&gt;");
		else
			dstr_ncat(out, s, 1);
	}
}

// ── Status ──────────────────────────────────────────────────────────────────────────────
// One description of where things stand, shown at the top of the window (and as plain text by
// faders_status for the tests). Problems the stream has get their own callouts below it, which
// it then only points at.

struct status_view {
	enum tone tone;
	struct dstr title;  // plain text
	struct dstr detail; // HTML
	struct dstr meta;   // HTML, muted: plan, faders, platforms
	struct dstr fine;   // plain text, small: the technical reason, for support
	bool live;
};

static void status_view_free(struct status_view *v)
{
	dstr_free(&v->title);
	dstr_free(&v->detail);
	dstr_free(&v->meta);
	dstr_free(&v->fine);
}

static const char *plan_label(const char *plan)
{
	if (!plan || !*plan)
		return NULL;
	if (!strcmp(plan, "free"))
		return "Free";
	if (!strcmp(plan, "pro"))
		return "Pro";
	if (!strcmp(plan, "studio"))
		return "Studio";
	return NULL;
}

// The stream's problems the plugin can see, each shown as a callout (see stream_callouts).
static int problem_count(const fdr_uplink_status *st)
{
	return (st->stream_track_silent ? 1 : 0) + (st->mix_mismatch[0] ? 1 : 0) + (st->mix_duplicate[0] ? 1 : 0);
}

static void describe_status(obs_data_t *s, const fdr_uplink_status *st, struct status_view *v)
{
	memset(v, 0, sizeof(*v));
	v->live = streaming;
	const char *account = obs_data_get_string(plugin_state, "account");
	bool remembered = *account && strcmp(obs_data_get_string(plugin_state, "account_key"), key_tail(obs_data_get_string(s, "key"))) == 0;
	if (mixer_unavailable) {
		v->tone = TONE_ERROR;
		dstr_copy(&v->title, "Faders can't run");
		dstr_copy(&v->detail, "Check for stereo, 48 kHz audio in OBS Settings → Audio and look for [faders] in the OBS log.");
		return;
	}
	if (!obs_data_get_bool(s, "enabled")) {
		v->tone = TONE_NEUTRAL;
		dstr_copy(&v->title, "Faders is off");
		dstr_copy(&v->detail, "Viewers can't mix your stream. Tick <b>Send audio to Faders</b> to turn it on.");
		return;
	}
	if (!*obs_data_get_string(s, "key")) {
		v->tone = TONE_ACCENT;
		dstr_copy(&v->title, "Add your plugin key");
		dstr_copy(&v->detail, "<a href=\"" PORTAL_KEYS_URL "\">Create a plugin key</a> in the Faders portal, then paste it below.");
		return;
	}
	if (st->encoder_failed || (st->connected && st->layout_rejected)) {
		v->tone = TONE_ERROR;
		dstr_copy(&v->title, st->encoder_failed ? "Audio encoding failed" : "Check your fader names");
		dstr_copy(&v->detail, st->encoder_failed ? "Faders is retrying. Check the OBS log if this continues." :
			"The server rejected the fader list. Give each fader a distinct name and check the split settings.");
		return;
	}
	if (!st->running && should_run(s)) { // should be running: the uplink didn't start
		v->tone = TONE_ERROR;
		dstr_copy(&v->title, "Faders didn't start");
		dstr_copy(&v->detail, "Look for [faders] lines in Help → Log Files → View Current Log.");
		return;
	}
	if (!st->running) {
		v->tone = TONE_NEUTRAL;
		dstr_copy(&v->title, "Ready");
		if (remembered) {
			dstr_copy(&v->detail, "Connects as <b>");
			cat_escaped(&v->detail, account);
			dstr_cat(&v->detail, "</b> when you go live.");
		} else {
			dstr_copy(&v->detail, "Connects when you go live.");
		}
		return;
	}
	if (!st->connected) {
		int code = st->rejected_status;
		if (code == 401 || code == 403) {
			v->tone = TONE_ERROR;
			dstr_copy(&v->title, "Plugin key not accepted");
			dstr_copy(&v->detail, "It may have been revoked, or only part of it was pasted. <a href=\"" PORTAL_KEYS_URL "\">Create a new key</a> and paste it below.");
		} else if (code == 429) {
			v->tone = TONE_WARN;
			dstr_copy(&v->title, "Too many connection attempts");
			dstr_copy(&v->detail, "Faders will try again shortly.");
		} else if (st->failure[0]) {
			v->tone = TONE_WARN;
			dstr_copy(&v->title, "Can't reach Faders");
			dstr_copy(&v->detail, "Retrying automatically. If this doesn't clear, check your internet connection or firewall.");
			dstr_copy(&v->fine, st->failure);
		} else {
			v->tone = TONE_NEUTRAL;
			dstr_copy(&v->title, "Connecting…");
		}
		return;
	}

	int problems = problem_count(st);
	v->tone = st->stream_track_silent ? TONE_ERROR : problems ? TONE_WARN : TONE_OK;
	const char *who = st->channel[0] ? st->channel : remembered ? account : NULL;
	if (who) {
		dstr_copy(&v->title, "Connected as ");
		dstr_cat(&v->title, who);
	} else {
		dstr_copy(&v->title, "Connected");
	}
	if (problems)
		dstr_printf(&v->detail, "%s needs your attention below.", problems == 1 ? "One thing" : problems == 2 ? "Two things" : "Three things");
	else if (st->listeners == 0)
		dstr_copy(&v->detail, "No one is mixing yet. Viewers start by clicking <b>Mix this stream</b> on your channel.");
	else if (st->listener_limit > 0 && st->listeners >= st->listener_limit)
		dstr_printf(&v->detail, "<b>%d of %d</b> viewers are mixing: your plan's limit. <a href=\"" PORTAL_URL "\">More with Pro</a>", st->listeners, st->listener_limit);
	else if (st->listener_limit > 0)
		dstr_printf(&v->detail, "<b>%d</b> of %d viewers are mixing.", st->listeners, st->listener_limit);
	else
		dstr_printf(&v->detail, "<b>%d</b> viewer%s mixing.", st->listeners, st->listeners == 1 ? " is" : "s are");

	const char *plan = plan_label(st->plan);
	if (plan)
		dstr_catf(&v->meta, "%s plan", plan);
	if (st->stems > 0) // a split fader is one fader with two more layers
		dstr_catf(&v->meta, "%s%d faders + Everything else", v->meta.len ? " · " : "", st->stems - (st->split ? 1 + FDR_SPLIT_EXTRA : 1));
	if (st->platforms[0])
		dstr_catf(&v->meta, "%s%s", v->meta.len ? " · " : "",
			  !strcmp(st->platforms, "twitch,youtube") ? "Twitch and YouTube" : !strcmp(st->platforms, "youtube") ? "YouTube" : "Twitch");
}

// HTML → text, for faders_status (the tests read it).
static void strip_tags(const char *html, struct dstr *out)
{
	bool tag = false;
	for (const char *p = html; p && *p; p++) {
		if (*p == '<') {
			tag = true;
			if (!strncmp(p, "<br", 3))
				dstr_cat(out, " ");
		}
		else if (*p == '>')
			tag = false;
		else if (!tag && !strncmp(p, "&amp;", 5))
			dstr_cat(out, "&"), p += 4;
		else if (!tag && !strncmp(p, "&lt;", 4))
			dstr_cat(out, "<"), p += 3;
		else if (!tag && !strncmp(p, "&gt;", 4))
			dstr_cat(out, ">"), p += 3;
		else if (!tag && !strncmp(p, "&nbsp;", 6))
			dstr_cat(out, " "), p += 5;
		else if (!tag)
			dstr_ncat(out, p, 1);
	}
}

static void status_text(struct dstr *out)
{
	fdr_uplink_status st;
	get_status(&st);
	obs_data_t *s = settings_source ? obs_source_get_settings(settings_source) : obs_data_create();
	struct status_view v;
	describe_status(s, &st, &v);
	dstr_copy(out, v.title.array);
	if (v.detail.len) {
		dstr_cat(out, ". ");
		strip_tags(v.detail.array, out);
	}
	if (v.meta.len) {
		dstr_cat(out, " (");
		strip_tags(v.meta.array, out);
		dstr_cat(out, ")");
	}
	if (st.connected && st.listeners > 0)
		dstr_catf(out, " %d kbps.", st.uplink_kbps);
	if (v.fine.len)
		dstr_catf(out, " [%s]", v.fine.array);
	status_view_free(&v);
	obs_data_release(s);
}

// ── Keeping an open window current ──────────────────────────────────────────────────────
// The window reads the model again when told to (notify_window), so a cheap fingerprint of what
// the status shows is checked twice a second from the tick, and the window is told when it
// changes (at most every 2 s: a busy channel's listener count moves).

static uint64_t status_fingerprint(const fdr_uplink_status *st)
{
	uint64_t h = 1469598103934665603ULL;
#define MIX(x) (h = (h ^ (uint64_t)(x)) * 1099511628211ULL)
	MIX(st->running);
	MIX(st->connected);
	MIX(st->listeners);
	MIX(st->failure[0] != 0);
	MIX(st->rejected_status);
	MIX(st->layout_rejected);
	MIX(st->encoder_failed);
	MIX(st->stream_track_silent);
	MIX(st->stream_track);
	MIX(st->stems);
	MIX(st->max_stems);
	MIX(st->listener_limit);
	MIX(st->split);
	MIX(st->split_warnings);
	MIX(st->split_max_faders);
	MIX(streaming);
	MIX(mixer_unavailable);
	for (const char *p = st->mix_mismatch; *p; p++)
		MIX(*p);
	for (const char *p = st->mix_duplicate; *p; p++)
		MIX(*p);
	for (const char *p = st->channel; *p; p++)
		MIX(*p);
	for (const char *p = st->plan; *p; p++)
		MIX(*p);
	for (const char *p = st->platforms; *p; p++)
		MIX(*p);
#undef MIX
	return h;
}

static _Atomic uint64_t shown_fingerprint;
static uint64_t last_check_ns, last_refresh_ns;
static _Atomic bool refresh_queued;

// A settings change (src_update) can come from any thread, often inside OBS's own locks, and the
// window lives on the UI thread: src_update only raises this flag, and the next graphics tick
// queues the window's refresh onto the UI thread.
static volatile bool redraw_wanted;

// Tools → Faders' window reads the model again (it coalesces too); the count is a test hook.
static long panel_changes;
static void notify_window(void)
{
	os_atomic_inc_long(&panel_changes);
	fdr_window_changed();
}

static void reconcile_live_tracks(void);
static void redraw_window(void *unused)
{
	UNUSED_PARAMETER(unused);
	reconcile_live_tracks();
	notify_window();
}

// An open window lists every audio input, so it is redrawn when one is created, renamed or
// removed. libobs sends those signals from whichever thread made the change, often while holding
// its own locks, so the handler only raises a flag. The graphics tick turns it into at most one
// redraw every 250 ms (loading a scene collection creates hundreds of sources), and none while a
// scene collection is being switched: one redraw follows the switch.
#define SOURCES_REDRAW_NS 250000000ULL
#define COLLECTION_SWITCH_MAX_NS 10000000000ULL // a switch we never saw end stops holding redraws back
static volatile bool sources_changed;
static volatile bool collection_switching;
static _Atomic bool exiting;
static _Atomic uint64_t collection_switch_ns;
static uint64_t sources_redraw_ns;
static const char *const SOURCE_SIGNALS[] = {"source_create", "source_rename", "source_remove", "source_destroy", NULL};

static bool is_audio_input(obs_source_t *s)
{
	uint32_t flags = s ? obs_source_get_output_flags(s) : 0;
	return (flags & OBS_SOURCE_AUDIO) && !(flags & OBS_SOURCE_COMPOSITE) && obs_source_get_type(s) == OBS_SOURCE_TYPE_INPUT;
}

static void on_source_signal(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	if (is_audio_input(calldata_ptr(cd, "source")))
		os_atomic_set_bool(&sources_changed, true);
}

// Ticking a track in OBS (Advanced Audio Properties) is a source's own signal: an open window
// lists which sources each track has (Show → Tracks), so it reads the model again; and a track on
// a fader takes the sources ticked for it, so the mixer re-reads them (watch_status).
static volatile bool tracks_ticked;
// Ticking a track for a source is an action on the placement clock (placement.h): one ticked for a
// track on a fader joins its box, even if it was placed since the track went on. The stamp is
// written on the UI thread, where the clock is.
struct ticked {
	obs_weak_source_t *source;
	uint32_t tracks; // the ones just ticked
};
static void mixer_reread(void);
// Every write of a source's placement settings, and everything else the same action changes, is
// one batch the mixer reads whole or not at all (mixer.h): fdr_place_begin before any other lock,
// place_end after, never with uplink_mu held (it rereads when a rebuild was put off).
static void place_end(void)
{
	if (fdr_place_end())
		mixer_reread();
}
static void join_ticked_tracks(obs_source_t *s, uint32_t tracks);
static void stamp_ticks(void *param)
{
	struct ticked *k = param;
	obs_source_t *s = obs_weak_source_get_source(k->source);
	if (s && !obs_source_removed(s)) {
		fdr_place_begin();
		const long long at = next_at();
		obs_data_t *priv = obs_source_get_private_settings(s);
		for (int t = 0; t < FDR_TRACKS; t++)
			if (k->tracks & (1u << t)) {
				char key[32];
				snprintf(key, sizeof(key), FDR_TICKED_AT_PREFIX "%d", t + 1);
				obs_data_set_int(priv, key, at);
			}
		obs_data_release(priv);
		join_ticked_tracks(s, k->tracks);
		fdr_place_end();
		mixer_reread();
	}
	obs_source_release(s);
	obs_weak_source_release(k->source);
	bfree(k);
}
static void on_track_tick(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	obs_source_t *s = calldata_ptr(cd, "source");
	if (!is_audio_input(s))
		return;
	os_atomic_set_bool(&sources_changed, true);
	os_atomic_set_bool(&tracks_ticked, true);
	// libobs signals before it stores the new ticks: the old ones are still the source's. Loading a
	// scene collection sets them from OBS's default (all), which ticks nothing new.
	const uint32_t now = (uint32_t)calldata_int(cd, "mixers"), ticked = now & ~obs_source_get_audio_mixers(s) & 0x3f;
	if (!ticked || os_atomic_load_bool(&collection_switching))
		return;
	struct ticked *k = bzalloc(sizeof(*k));
	k->source = obs_source_get_weak_source(s);
	k->tracks = ticked;
	obs_queue_task(OBS_TASK_UI, stamp_ticks, k, false);
}
// Audio Monitoring (Advanced Audio Properties) is a source's own signal too: Monitor Only takes it
// out of the stream, which an open window says. The mixer checks it every tick by itself.
static void on_monitoring_change(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	if (is_audio_input(calldata_ptr(cd, "source")))
		os_atomic_set_bool(&sources_changed, true);
}
static void watch_source(obs_source_t *s)
{
	signal_handler_t *sh = obs_source_get_signal_handler(s);
	signal_handler_connect(sh, "audio_mixers", on_track_tick, NULL);
	signal_handler_connect(sh, "audio_monitoring", on_monitoring_change, NULL);
}
static void on_source_created(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	obs_source_t *s = calldata_ptr(cd, "source");
	if (is_audio_input(s))
		watch_source(s);
}
static bool start_watching_tracks(void *unused, obs_source_t *s)
{
	UNUSED_PARAMETER(unused);
	if (is_audio_input(s)) // libobs keeps one connection per handler and callback, however often
		watch_source(s);
	return true;
}
static bool stop_watching_tracks(void *unused, obs_source_t *s)
{
	UNUSED_PARAMETER(unused);
	signal_handler_t *sh = obs_source_get_signal_handler(s);
	signal_handler_disconnect(sh, "audio_mixers", on_track_tick, NULL);
	signal_handler_disconnect(sh, "audio_monitoring", on_monitoring_change, NULL);
	return true;
}

static void connect_source_signals(bool on)
{
	signal_handler_t *sh = obs_get_signal_handler();
	for (const char *const *sig = SOURCE_SIGNALS; *sig; sig++) {
		if (on)
			signal_handler_connect(sh, *sig, on_source_signal, NULL);
		else
			signal_handler_disconnect(sh, *sig, on_source_signal, NULL);
	}
	if (on) {
		signal_handler_connect(sh, "source_create", on_source_created, NULL);
		obs_enum_sources(start_watching_tracks, NULL); // any already there (a plugin loaded late)
	} else {
		signal_handler_disconnect(sh, "source_create", on_source_created, NULL);
		obs_enum_sources(stop_watching_tracks, NULL); // the plugin's code goes with it
	}
}

// UI thread: remember who the key belongs to (so the window can say so while offline), then
// redraw an open window.
static void refresh_window(void *unused)
{
	UNUSED_PARAMETER(unused);
	refresh_queued = false;
	if (!settings_source)
		return;
	fdr_uplink_status st;
	get_status(&st);
	obs_data_t *s = obs_source_get_settings(settings_source);
	const char *tail = key_tail(obs_data_get_string(s, "key"));
	if (st.connected && st.channel[0] &&
	    (strcmp(obs_data_get_string(plugin_state, "account"), st.channel) != 0 || strcmp(obs_data_get_string(plugin_state, "account_key"), tail) != 0 ||
	     (st.max_stems > 0 && obs_data_get_int(plugin_state, "account_faders") != st.max_stems) || strcmp(obs_data_get_string(plugin_state, "account_plan"), st.plan) != 0 ||
	     strcmp(obs_data_get_string(plugin_state, "account_platforms"), st.platforms) != 0 || obs_data_get_int(plugin_state, "account_split_max_faders") != st.split_max_faders)) {
		obs_data_set_string(plugin_state, "account", st.channel);
		obs_data_set_string(plugin_state, "account_key", tail);
		obs_data_set_string(plugin_state, "account_plan", st.plan);
		obs_data_set_string(plugin_state, "account_platforms", st.platforms);
		obs_data_set_int(plugin_state, "account_split_max_faders", st.split_max_faders);
		if (st.max_stems > 0)
			obs_data_set_int(plugin_state, "account_faders", st.max_stems);
		save_settings(s);
	}
	obs_data_release(s);
	notify_window();
}

static void watch_status(void *unused, float seconds)
{
	UNUSED_PARAMETER(unused);
	UNUSED_PARAMETER(seconds);
	uint64_t now = os_gettime_ns();
	if (os_atomic_load_bool(&collection_switching) && now - collection_switch_ns > COLLECTION_SWITCH_MAX_NS)
		os_atomic_set_bool(&collection_switching, false);
	// Nothing while a scene collection loads (sources and settings come and go): held until after.
	const bool switching = os_atomic_load_bool(&collection_switching);
	bool redraw = !switching && os_atomic_exchange_bool(&redraw_wanted, false);
	if (!switching && now - sources_redraw_ns >= SOURCES_REDRAW_NS && os_atomic_exchange_bool(&sources_changed, false)) {
		sources_redraw_ns = now;
		redraw = true;
	}
	if (redraw)
		obs_queue_task(OBS_TASK_UI, redraw_window, NULL, false);
	// A track tick: the mixer re-reads which sources each track brings (never waits on the lock).
	if (os_atomic_load_bool(&tracks_ticked) && pthread_mutex_trylock(&uplink_mu) == 0) {
		os_atomic_set_bool(&tracks_ticked, false);
		fdr_mixer_mark_dirty(mixer);
		pthread_mutex_unlock(&uplink_mu);
	}
	if (now - last_check_ns < 500000000ULL || refresh_queued)
		return;
	last_check_ns = now;
	// Never wait on the lock here (this is the graphics thread; starting or stopping holds it).
	if (pthread_mutex_trylock(&uplink_mu) != 0)
		return;
	fdr_uplink_status st;
	fdr_uplink_get_status(uplink, &st);
	pthread_mutex_unlock(&uplink_mu);
	uint64_t fp = status_fingerprint(&st);
	if (fp == shown_fingerprint || now - last_refresh_ns < 2000000000ULL)
		return;
	shown_fingerprint = fp;
	last_refresh_ns = now;
	refresh_queued = true;
	obs_queue_task(OBS_TASK_UI, refresh_window, NULL, false);
}

// ── Settings source: the plugin's private settings holder (what the window edits) ───────────

static const char *src_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return "Faders";
}

static void *src_create(obs_data_t *settings, obs_source_t *source)
{
	if (erase_legacy_tracks(settings))
		save_settings(settings);
	n_last_names = fader_names(settings, last_names, FDR_MAX_FADERS);
	remember_names(last_names, n_last_names);
	return source;
}

static void src_destroy(void *data)
{
	UNUSED_PARAMETER(data);
}

static void src_defaults(obs_data_t *s)
{
	obs_data_set_default_bool(s, "enabled", true);
	obs_data_set_default_string(s, "server", DEFAULT_SERVER);
	obs_data_set_default_bool(s, "only_live", true);
	// Names only: the faders start empty. Nothing is put on them for the streamer.
	static const char *const defaults[] = {"Voice", "Game", "Music"};
	obs_data_array_t *arr = names_array(defaults, 3);
	obs_data_set_default_array(s, S_FADERS, arr);
	obs_data_array_release(arr);
	// No split fader, no YouTube track until the streamer picks one (split.h).
	obs_data_set_default_string(s, FDR_SPLIT_FADER_KEY, "");
	obs_data_set_default_int(s, FDR_SPLIT_TRACK_KEY, 0);
}

// The plan's allowance: from the hub while connected, else as last seen for this key; 0 = not
// known. *plan: its name for the window, or NULL.
static int known_allowance(obs_data_t *settings, const fdr_uplink_status *st, const char **plan)
{
	int allowance = st->max_stems > 0 ? st->max_stems : 0;
	const char *p = plan_label(st->plan);
	if (!allowance && !strcmp(obs_data_get_string(plugin_state, "account_key"), key_tail(obs_data_get_string(settings, "key")))) {
		allowance = (int)obs_data_get_int(plugin_state, "account_faders");
		p = plan_label(obs_data_get_string(plugin_state, "account_plan"));
	}
	if (plan)
		*plan = p;
	return allowance;
}

// The faders as the settings have them now, and how many the plan opens (for checking a move).
struct fader_set {
	char names[FDR_MAX_FADERS][FDR_STEM_NAME_MAX];
	const char *ptrs[FDR_MAX_FADERS];
	struct fdr_fader_list list;
	struct track_set track_set;
	struct fdr_track_map tracks;   // tracks on faders (placement.h), pointing into track_set
	char split[FDR_STEM_NAME_MAX]; // the split fader as saved ("" = none): its own sources are in no box
};
static void current_faders(obs_data_t *settings, struct fader_set *f)
{
	fdr_uplink_status st;
	get_status(&st);
	int n = fader_names(settings, f->names, FDR_MAX_FADERS);
	for (int i = 0; i < n; i++)
		f->ptrs[i] = f->names[i];
	int allowance = known_allowance(settings, &st, NULL);
	f->list = (struct fdr_fader_list){f->ptrs, n, allowance > 0 && allowance < n ? allowance : n};
	track_faders(settings, &f->track_set);
	for (int t = 0; t < FDR_TRACKS; t++) {
		f->tracks.fader[t] = f->track_set.fader[t];
		f->tracks.at[t] = f->track_set.at[t];
	}
	// A split fader that's been removed holds nothing (its sources play where they're listed).
	const int split = fdr_place_find(&f->list, obs_data_get_string(settings, FDR_SPLIT_FADER_KEY));
	snprintf(f->split, sizeof(f->split), "%s", split >= 0 ? f->names[split] : "");
}
// A struct fader_set copied by value points into the original: point it at its own copy.
static void faders_own(struct fader_set *f)
{
	for (int i = 0; i < f->list.n; i++)
		f->ptrs[i] = f->names[i];
	f->list.names = f->ptrs;
	for (int t = 0; t < FDR_TRACKS; t++)
		f->tracks.fader[t] = f->track_set.fader[t];
}

// A source's saved placement (its private setting); name gets the fader, if any. None saved is
// Everything else, the same as "".
static enum fdr_saved saved_placement(obs_source_t *s, char name[FDR_STEM_NAME_MAX])
{
	obs_data_t *priv = obs_source_get_private_settings(s);
	snprintf(name, FDR_STEM_NAME_MAX, "%s", obs_data_get_string(priv, FDR_FADER_SETTING));
	obs_data_release(priv);
	return *name ? FDR_SAVED_FADER : FDR_SAVED_REST;
}

// A source as placement.h's rule sees it; name gets the fader it was put on, if any.
static void place_source_of(const struct fader_set *f, obs_source_t *s, char name[FDR_STEM_NAME_MAX], struct fdr_place_source *out)
{
	obs_data_t *priv = obs_source_get_private_settings(s);
	snprintf(name, FDR_STEM_NAME_MAX, "%s", obs_data_get_string(priv, FDR_FADER_SETTING));
	*out = (struct fdr_place_source){*name ? FDR_SAVED_FADER : FDR_SAVED_REST, name, obs_data_get_int(priv, FDR_PLACED_AT_SETTING),
					 obs_source_get_audio_mixers(s), fdr_split_held(f->split, name, obs_data_get_string(priv, FDR_PLATFORM_SETTING)), {0}};
	fdr_read_ticked_at(priv, out->ticked_at);
	obs_data_release(priv);
}

// Where a source plays now: the fader's index (in f's list) or -1, and why (placement.h); *via
// (if given) the track it plays through, 0 = none. The mixer resolves it the same way. Takes the
// plugin's and the mixer's locks: never while OBS's source list is locked (struct inputs).
static int effective_placement_via(const struct fader_set *f, obs_source_t *s, enum fdr_saved *saved, char name[FDR_STEM_NAME_MAX], enum fdr_state *state, int *via)
{
	struct fdr_place_source src;
	place_source_of(f, s, name, &src);
	*saved = src.saved;
	pthread_mutex_lock(&uplink_mu);
	bool dropped = fdr_mixer_is_dropped(mixer, s);
	pthread_mutex_unlock(&uplink_mu);
	return fdr_place_resolve(&f->list, &f->tracks, &src, dropped, state, via);
}
static int effective_placement(const struct fader_set *f, obs_source_t *s, enum fdr_saved *saved, char name[FDR_STEM_NAME_MAX], enum fdr_state *state)
{
	return effective_placement_via(f, s, saved, name, state, NULL);
}


// ── The split fader (split.h): the account, its sources, whether it is on ───────────────

// The account the window goes by: the hub's hello in this connection, else as remembered for
// this key (so it can be set up while offline).
struct account_view {
	char plan[24];
	struct fdr_account a;
	int split_max_faders; // the hub's splitMaxFaders (split.h): 0 = no limit
};
static void known_account(obs_data_t *settings, const fdr_uplink_status *st, struct account_view *v)
{
	bool live = st->plan[0] != 0;
	bool remembered = !strcmp(obs_data_get_string(plugin_state, "account_key"), key_tail(obs_data_get_string(settings, "key")));
	const char *plan = live ? st->plan : remembered ? obs_data_get_string(plugin_state, "account_plan") : "";
	const char *platforms = live ? st->platforms : remembered ? obs_data_get_string(plugin_state, "account_platforms") : "";
	snprintf(v->plan, sizeof(v->plan), "%s", plan);
	v->a = (struct fdr_account){v->plan, strstr(platforms, "twitch") != NULL, strstr(platforms, "youtube") != NULL};
	v->split_max_faders = live ? st->split_max_faders : remembered ? (int)obs_data_get_int(plugin_state, "account_split_max_faders") : 0;
}

static enum fdr_platform platform_of(obs_source_t *s)
{
	obs_data_t *priv = obs_source_get_private_settings(s);
	enum fdr_platform p = fdr_platform_parse(obs_data_get_string(priv, FDR_PLATFORM_SETTING));
	obs_data_release(priv);
	return p;
}

// The split fader's sources: the first audio input of each platform saved on `fader` (as the
// mixer picks them, splitmix.c), and how many sources are saved on it in all.
struct split_sources {
	const char *fader;
	obs_source_t *tw, *yt; // references
	int on_fader;
	obs_source_t *only; // the one source on it (when on_fader == 1), a reference
};
// A source in a track's box (placement.h) plays on the box's fader, not where it was saved: it
// isn't one of the split fader's sources, and doesn't count toward what the split fader holds.
static void find_split_sources(const struct fader_set *f, const char *fader, struct split_sources *out)
{
	memset(out, 0, sizeof(*out));
	out->fader = fader;
	if (!fader || !*fader)
		return;
	struct inputs in;
	inputs_get(&in);
	for (size_t i = 0; i < in.n; i++) {
		obs_source_t *s = in.s[i];
		char name[FDR_STEM_NAME_MAX];
		struct fdr_place_source src;
		place_source_of(f, s, name, &src);
		if (src.saved != FDR_SAVED_FADER || astrcmpi(name, fader) != 0 || fdr_place_track_of(&f->list, &f->tracks, &src))
			continue;
		out->on_fader++;
		out->only = s;
		enum fdr_platform p = platform_of(s);
		if (p == FDR_PLATFORM_TWITCH && !out->tw)
			out->tw = obs_source_get_ref(s);
		else if (p == FDR_PLATFORM_YOUTUBE && !out->yt)
			out->yt = obs_source_get_ref(s);
	}
	out->only = out->on_fader == 1 ? obs_source_get_ref(out->only) : NULL;
	inputs_free(&in);
}

// Everything the window and the procedures need to know about the split, now.
struct split_view {
	struct account_view acc;
	struct fader_set faders;
	char fader[FDR_STEM_NAME_MAX]; // saved, "" = none (or not one of the faders any more)
	int index;                     // its index, -1 = none
	int track;                     // YouTube's track, 0 = not picked
	struct split_sources src;
	struct fdr_split_state state;
	int stream_track; // Twitch's
};
static void split_view_get(obs_data_t *settings, struct split_view *v)
{
	fdr_uplink_status st;
	get_status(&st);
	known_account(settings, &st, &v->acc);
	current_faders(settings, &v->faders);
	v->index = fdr_place_find(&v->faders.list, obs_data_get_string(settings, FDR_SPLIT_FADER_KEY));
	snprintf(v->fader, sizeof(v->fader), "%s", v->index >= 0 ? v->faders.names[v->index] : "");
	int t = (int)obs_data_get_int(settings, FDR_SPLIT_TRACK_KEY);
	v->track = t >= 1 && t <= 6 ? t : 0;
	find_split_sources(&v->faders, v->fader, &v->src);
	struct fdr_split_input in = {&v->faders.list, v->fader, v->track, v->acc.a, v->src.tw != NULL, v->src.yt != NULL, v->acc.split_max_faders};
	fdr_split_evaluate(&in, &v->state);
	int stream = stream_audio_track();
	v->stream_track = stream ? stream : 1;
}
static void split_view_free(struct split_view *v)
{
	obs_source_release(v->src.tw);
	obs_source_release(v->src.yt);
	obs_source_release(v->src.only);
	v->src.tw = v->src.yt = v->src.only = NULL;
}
// The split's warnings now (FDR_SPLIT_WARN_*): each source's tracks, and what the mixer measured
// (YouTube's track silent, its source dropped). 0 until both sources and the track are picked.
static unsigned split_warnings(const struct split_view *v)
{
	if (!v->src.tw || !v->src.yt || !v->track)
		return 0;
	unsigned w = fdr_split_track_warnings(obs_source_get_audio_mixers(v->src.tw), obs_source_get_audio_mixers(v->src.yt), v->stream_track, v->track);
	fdr_uplink_status st;
	get_status(&st);
	if (st.split_track == v->track)
		w |= st.split_warnings & (FDR_SPLIT_WARN_YOUTUBE_TRACK_SILENT | FDR_SPLIT_WARN_YOUTUBE_NOT_ON_TRACK);
	return w;
}

// What a source does on the split fader (split.h): FDR_SPLIT_ROLE_NONE when it isn't on it.
static enum fdr_split_role split_role_of(const struct split_view *v, obs_source_t *s)
{
	char name[FDR_STEM_NAME_MAX];
	if (!v->fader[0] || saved_placement(s, name) != FDR_SAVED_FADER)
		return FDR_SPLIT_ROLE_NONE;
	enum fdr_platform p = platform_of(s);
	bool chosen = (p == FDR_PLATFORM_TWITCH && s == v->src.tw) || (p == FDR_PLATFORM_YOUTUBE && s == v->src.yt);
	return fdr_split_role(&v->state, v->fader, name, p, chosen);
}

// What the split fader counts as and what it still needs (HTML).
static void split_info_html(const struct split_view *v, const char *fader, struct dstr *text)
{
	struct dstr name = {0};
	cat_escaped(&name, fader);
	dstr_printf(text, "Counts as 1 fader. Viewers get two sliders: %s · Twitch and %s · YouTube, with their own platform's at 100%% and the other at 0%%.", name.array, name.array);
	dstr_free(&name);
	switch (v->state.why) {
	case FDR_SPLIT_ON:
		break;
	case FDR_SPLIT_PLAN:
		dstr_cat(text, "<br><b>Off for now:</b> it needs Pro or Studio. Your picks are kept, and the YouTube source plays in Everything else until then.");
		break;
	case FDR_SPLIT_NO_TWITCH:
		dstr_cat(text, "<br><b>Off for now:</b> connect Twitch to your Faders account to use this. Your picks are kept.");
		break;
	case FDR_SPLIT_NO_YOUTUBE:
		dstr_cat(text, "<br><b>Off for now:</b> connect YouTube to your Faders account to use this. Your picks are kept.");
		break;
	case FDR_SPLIT_LOCKED:
		dstr_cat(text, "<br><b>Off:</b> this fader isn't in your plan, so it plays in Everything else.");
		break;
	case FDR_SPLIT_TOO_MANY:
		dstr_catf(text, "<br><b>Off:</b> with a fader split per platform, the stream holds %d faders at most.", FDR_SPLIT_STEMS_MAX - 1 - FDR_SPLIT_EXTRA);
		break;
	case FDR_SPLIT_QUALITY:
		// The hub's splitMaxFaders: more would leave viewers who join late too little catch-up.
		if (v->acc.split_max_faders > 0)
			dstr_catf(text, "<br><b>Off for now:</b> Too many faders for two sources at this audio quality (max %d with a split). Your picks are kept.", v->acc.split_max_faders);
		else
			dstr_cat(text, "<br><b>Off for now:</b> two sources aren't available at this audio quality. Your picks are kept.");
		break;
	default: {
		dstr_cat(text, "<br><b>To turn it on, pick</b> ");
		const char *missing[3];
		int n = 0;
		if (!v->src.tw)
			missing[n++] = "a Twitch source";
		if (!v->src.yt)
			missing[n++] = "a YouTube source";
		if (!v->track)
			missing[n++] = "the YouTube track";
		for (int i = 0; i < n; i++)
			dstr_catf(text, "%s%s", i == 0 ? "" : i == n - 1 ? " and " : ", ", missing[i]);
		dstr_cat(text, ".");
		break;
	}
	}
}

// The split's track problems, one line each (HTML, <br>-separated), or nothing.
static void split_warnings_html(const struct split_view *v, struct dstr *text)
{
	if (!v->src.tw || !v->src.yt || !v->track)
		return;
	unsigned w = split_warnings(v);
	if (w & FDR_SPLIT_WARN_TWITCH_NOT_ON_TRACK)
		dstr_catf(text, "%sTwitch source isn't on Track %d.", text->len ? "<br>" : "", v->stream_track);
	if (w & FDR_SPLIT_WARN_YOUTUBE_NOT_ON_TRACK)
		dstr_catf(text, "%sYouTube source isn't on Track %d.", text->len ? "<br>" : "", v->track);
	if (w & FDR_SPLIT_WARN_TWITCH_ON_YOUTUBE_TRACK)
		dstr_catf(text, "%sTwitch source is also on the YouTube track: YouTube viewers will hear it twice.", text->len ? "<br>" : "");
	if (w & FDR_SPLIT_WARN_YOUTUBE_ON_TWITCH_TRACK)
		dstr_catf(text, "%sYouTube source is also on the Twitch track: Twitch viewers will hear it twice.", text->len ? "<br>" : "");
	if (w & FDR_SPLIT_WARN_YOUTUBE_TRACK_SILENT)
		dstr_catf(text, "%sTrack %d, the one you picked for YouTube, is silent.", text->len ? "<br>" : "", v->track);
}

// The stream's problems and an available update, each a callout under the status:
// a title (HTML) and a body (HTML). Free them with dstr_free.
struct callout {
	const char *id;
	enum tone tone;
	struct dstr title, body;
};
#define MAX_CALLOUTS 4
static int stream_callouts(obs_data_t *settings, const fdr_uplink_status *st, struct callout *out)
{
	int n = 0;
	if (st->stream_track_silent) {
		struct callout *c = &out[n++];
		*c = (struct callout){.id = "stream_silent", .tone = TONE_ERROR};
		dstr_copy(&c->title, "Your stream has no audio");
		dstr_printf(&c->body,
			    "Track %d, the one OBS streams, is silent, so viewers hear nothing. In Edit → Advanced Audio "
			    "Properties, tick Track %d for your mic, game and music. <a href=\"" SETUP_URL "\">Setup guide</a>",
			    st->stream_track, st->stream_track);
	}
	if (st->mix_mismatch[0]) {
		struct callout *c = &out[n++];
		*c = (struct callout){.id = "mix_mismatch", .tone = TONE_WARN};
		dstr_cat(&c->title, "\"");
		cat_escaped(&c->title, st->mix_mismatch);
		dstr_cat(&c->title, "\" moved to Everything else");
		dstr_printf(&c->body,
			    "It's sent to Faders but isn't in your stream the same way: not on Track %d, captured twice, or "
			    "monitor only. Fix the source, then restart the stream. <a href=\"" DOCS_URL "\">How to assign sources</a>",
			    st->stream_track);
	}
	if (st->mix_duplicate[0]) {
		struct callout *c = &out[n++];
		*c = (struct callout){.id = "mix_duplicate", .tone = TONE_WARN};
		dstr_cat(&c->title, "\"");
		cat_escaped(&c->title, st->mix_duplicate);
		dstr_cat(&c->title, "\" is in your stream twice");
		dstr_copy(&c->body, "It's captured twice (for example by Desktop Audio as well), or another source plays the same "
				    "audio. Its fader controls one copy; the other stays in Everything else.");
	}
	// The hub says when a newer release is out (kept in the settings, so it outlives the stream).
	const char *update = pending_update(settings);
	if (update) {
		struct callout *c = &out[n++];
		*c = (struct callout){.id = "update", .tone = TONE_ACCENT};
		dstr_printf(&c->title, "Faders %s is available", update);
		dstr_printf(&c->body, "You have %s. <a href=\"%s\">Download the update</a>", FDR_VERSION_STR, DOWNLOAD_URL);
	}
	return n;
}

// ── Writing placements, journaled for Undo ─────────────────────────────────────────────

// What a move changed, so Undo can put it back exactly (fdr_panel_restore): each source's and
// each track's value from before the move, recorded the first time the move touches it. NULL =
// not journaled.
struct journal {
	obs_data_array_t *undo;
};
static bool journal_has(struct journal *j, const char *key, const char *uuid, long long track)
{
	for (size_t i = 0; i < obs_data_array_count(j->undo); i++) {
		obs_data_t *x = obs_data_array_item(j->undo, i);
		bool same = uuid ? obs_data_has_user_value(x, "uuid") && !strcmp(obs_data_get_string(x, key), uuid)
				 : obs_data_has_user_value(x, "track") && obs_data_get_int(x, key) == track;
		obs_data_release(x);
		if (same)
			return true;
	}
	return false;
}
static void journal_source(struct journal *j, obs_source_t *s)
{
	const char *uuid = obs_source_get_uuid(s);
	if (!j || !uuid || journal_has(j, "uuid", uuid, 0))
		return;
	obs_data_t *priv = obs_source_get_private_settings(s);
	obs_data_t *x = obs_data_create();
	obs_data_set_string(x, "uuid", uuid);
	obs_data_set_bool(x, "had", obs_data_has_user_value(priv, FDR_FADER_SETTING)); // placed at all
	obs_data_set_string(x, "fader", obs_data_get_string(priv, FDR_FADER_SETTING));
	obs_data_set_string(x, "platform", obs_data_get_string(priv, FDR_PLATFORM_SETTING));
	obs_data_set_int(x, "at", obs_data_get_int(priv, FDR_PLACED_AT_SETTING));
	obs_data_array_push_back(j->undo, x);
	obs_data_release(x);
	obs_data_release(priv);
}
static void journal_track(struct journal *j, const struct track_set *tracks, int t)
{
	if (!j || journal_has(j, "track", NULL, t))
		return;
	obs_data_t *x = obs_data_create();
	obs_data_set_int(x, "track", t);
	obs_data_set_string(x, "fader", tracks->fader[t - 1]);
	obs_data_set_int(x, "at", tracks->at[t - 1]);
	// Undo must not put back a label after OBS has removed a member. Keep identities
	// in the window's temporary journal only, never in the saved track map.
	if (*tracks->fader[t - 1]) {
		struct inputs in;
		inputs_get(&in);
		obs_data_array_t *group = obs_data_array_create();
		for (size_t i = 0; i < in.n; i++) {
			if (!(obs_source_get_audio_mixers(in.s[i]) & (1u << (t - 1))))
				continue;
			obs_data_t *member = obs_data_create();
			obs_data_set_string(member, "uuid", obs_source_get_uuid(in.s[i]));
			obs_data_array_push_back(group, member);
			obs_data_release(member);
		}
		obs_data_set_array(x, "members", group);
		obs_data_array_release(group);
		inputs_free(&in);
	}
	obs_data_array_push_back(j->undo, x);
	obs_data_release(x);
}

// A source's placement, written as is: the fader (NULL = never placed, "" = Everything else), the
// platform tag (ALL erases it) and the stamp (placement clock; < 0 keeps it). Doesn't rebuild the
// mixer: the caller does once it's written everything (mixer_reread or a track change).
// Main/UI thread.
static void write_placement(struct journal *j, obs_source_t *s, const char *to, enum fdr_platform platform, long long at)
{
	journal_source(j, s);
	fdr_place_begin(); // part of the caller's batch (place_end); whole on its own at least
	obs_data_t *priv = obs_source_get_private_settings(s);
	if (to)
		obs_data_set_string(priv, FDR_FADER_SETTING, to);
	else
		obs_data_erase(priv, FDR_FADER_SETTING);
	if (platform == FDR_PLATFORM_ALL)
		obs_data_erase(priv, FDR_PLATFORM_SETTING);
	else
		obs_data_set_string(priv, FDR_PLATFORM_SETTING, fdr_platform_name(platform));
	if (at >= 0)
		obs_data_set_int(priv, FDR_PLACED_AT_SETTING, at);
	obs_data_release(priv);
	fdr_place_end(); // the caller rereads (see above); the mixer's thread does if it doesn't
}
// The mixer reads the placements again.
static void mixer_reread(void)
{
	pthread_mutex_lock(&uplink_mu);
	if (mixer)
		fdr_mixer_rebuild(mixer);
	pthread_mutex_unlock(&uplink_mu);
}

// Track t on `fader` ("" = off any) since `at`, saved and applied (src_update gives the mixer the
// map and rebuilds it).
static void write_tracks(const struct track_set *tracks)
{
	obs_data_t *change = obs_data_create();
	obs_data_array_t *arr = track_faders_array(tracks);
	obs_data_set_array(change, S_TRACK_FADERS, arr);
	obs_data_array_release(arr);
	obs_source_update(settings_source, change);
	obs_data_release(change);
}
// Remember only members actually seen in this collection. OBS emits audio_mixers before
// storing the bits, including during source creation (all tracks initially ticked). Compare
// the settled membership on the UI thread, never mutate settings from a removal signal.
struct box_member {
	obs_weak_source_t *source;
	int track;
	long long at;
};
static struct box_member members[FDR_MAX_AUDIO_SOURCES];
static size_t n_members;

static void forget_members(void)
{
	while (n_members)
		obs_weak_source_release(members[--n_members].source);
}

// Plan against the proposed map before publishing any of it. Lost members, overlaps, split
// slots and old partial maps all obey the same rule. Retire every affected track together,
// preserving its remaining sources as individual placements. UI thread only.
static bool reconcile_tracks(struct journal *j, obs_data_t *settings, struct track_set *tf)
{
	struct fader_set f;
	current_faders(settings, &f);
	uint32_t active = 0, broken = 0;
	for (int t = 0; t < FDR_TRACKS; t++) {
		f.tracks.fader[t] = fdr_place_same_name(tf->fader[t], f.split) ? NULL : tf->fader[t];
		f.tracks.at[t] = tf->at[t];
		if (fdr_place_find(&f.list, f.tracks.fader[t]) >= 0)
			active |= 1u << t;
	}
	for (size_t i = 0; i < n_members; i++) {
		const struct box_member *m = &members[i];
		const int t = m->track - 1;
		if (!(active & (1u << t)) || tf->at[t] != m->at)
			continue; // taken off or explicitly placed again
		obs_source_t *s = obs_weak_source_get_source(m->source);
		if (!s || obs_source_removed(s) || !(obs_source_get_audio_mixers(s) & (1u << t)))
			broken |= 1u << t;
		obs_source_release(s);
	}
	forget_members();
	if (!active)
		return false;

	struct inputs in;
	inputs_get(&in);
	int via[FDR_MAX_AUDIO_SOURCES] = {0};
	for (size_t i = 0; i < in.n; i++) {
		struct fdr_place_source src;
		char name[FDR_STEM_NAME_MAX];
		place_source_of(&f, in.s[i], name, &src);
		const bool overflow = i >= FDR_MAX_AUDIO_SOURCES;
		const int owner = fdr_place_plan_member(&f.list, &f.tracks, &src, overflow, &broken);
		if (!overflow)
			via[i] = owner;
	}
	const long long at = broken ? next_at() : 0;
	for (size_t i = 0; i < in.n && i < FDR_MAX_AUDIO_SOURCES; i++) {
		if (!via[i])
			continue;
		const int t = via[i] - 1;
		if (broken & (1u << t))
			write_placement(j, in.s[i], tf->fader[t], FDR_PLATFORM_ALL, at);
		else
			members[n_members++] = (struct box_member){obs_source_get_weak_source(in.s[i]), via[i], tf->at[t]};
	}
	inputs_free(&in);
	for (int t = 0; t < FDR_TRACKS; t++)
		if (broken & (1u << t)) {
			journal_track(j, tf, t + 1);
			tf->fader[t][0] = 0;
			tf->at[t] = 0;
		}
	return broken != 0;
}

static void reconcile_live_tracks(void)
{
	if (!settings_source || exiting || os_atomic_load_bool(&collection_switching) || (have_window && !frontend_loaded))
		return;
	fdr_place_begin();
	obs_data_t *settings = obs_source_get_settings(settings_source);
	struct track_set tf;
	track_faders_saved(settings, &tf);
	if (reconcile_tracks(NULL, settings, &tf))
		write_tracks(&tf);
	obs_data_release(settings);
	place_end();
}

// Only an action replaces direct placements. The track map is global, but a
// source belongs to its collection. Reading a snapshot must not erase its fader.
static void replace_member_placement(struct journal *j, const struct fader_set *f, obs_source_t *s, uint32_t tracks, uint32_t ticked)
{
	char name[FDR_STEM_NAME_MAX];
	struct fdr_place_source src;
	place_source_of(f, s, name, &src);
	if (src.saved != FDR_SAVED_FADER)
		return;
	src.mixers |= ticked; // libobs may still be storing the newly checked bits
	const int owner = fdr_place_track_of(&f->list, &f->tracks, &src);
	if (owner && (tracks & (1u << (owner - 1))))
		write_placement(j, s, "", FDR_PLATFORM_ALL, -1); // keep the placement clock
}

static void join_ticked_tracks(obs_source_t *s, uint32_t tracks)
{
	if (!settings_source || exiting || os_atomic_load_bool(&collection_switching) || (have_window && !frontend_loaded))
		return;
	obs_data_t *settings = obs_source_get_settings(settings_source);
	struct fader_set f;
	current_faders(settings, &f);
	replace_member_placement(NULL, &f, s, tracks, tracks);
	obs_data_release(settings);
}

static void store_track_fader(struct journal *j, obs_data_t *settings, struct fader_set *f, int t, const char *fader, long long at)
{
	struct track_set tf;
	track_faders_saved(settings, &tf);
	// Resolve members against the incoming track on placement, or the existing
	// track on removal (including older collections and pending OBS changes).
	if (*fader) {
		f->tracks.fader[t - 1] = fader;
		f->tracks.at[t - 1] = at;
	}
	if (*fader || *tf.fader[t - 1]) {
		struct inputs in;
		inputs_get(&in);
		for (size_t i = 0; i < in.n && i < FDR_MAX_AUDIO_SOURCES; i++)
			replace_member_placement(j, f, in.s[i], 1u << (t - 1), 0);
		inputs_free(&in);
	}
	journal_track(j, &tf, t);
	snprintf(tf.fader[t - 1], sizeof(tf.fader[t - 1]), "%s", fader);
	tf.at[t - 1] = *fader ? at : 0;
	reconcile_tracks(j, settings, &tf);
	write_tracks(&tf);
}

// Every other source of `platform` saved on the split fader goes to Everything else, not just the
// one the mixer picked (a duplicated source makes two), so the pick is the one the split uses.
static void evict_split_platform(struct journal *j, const char *fader, enum fdr_platform platform, obs_source_t *keep, long long at)
{
	struct inputs in;
	inputs_get(&in);
	for (size_t i = 0; i < in.n; i++) {
		obs_source_t *s = in.s[i];
		char name[FDR_STEM_NAME_MAX];
		if (s == keep || saved_placement(s, name) != FDR_SAVED_FADER || astrcmpi(name, fader) != 0 || platform_of(s) != platform)
			continue;
		write_placement(j, s, "", FDR_PLATFORM_ALL, at);
		fdr_log(LOG_INFO, "\"" FDR_LOGNAME "\" → Everything else (replaced as " FDR_LOGNAME "'s %s source)", obs_source_get_name(s), fader, platform == FDR_PLATFORM_TWITCH ? "Twitch" : "YouTube");
	}
	inputs_free(&in);
}

// The track whose box a source is in now (0 = none).
static int box_of(const struct fader_set *f, obs_source_t *s)
{
	char name[FDR_STEM_NAME_MAX];
	struct fdr_place_source src;
	place_source_of(f, s, name, &src);
	return fdr_place_track_of(&f->list, &f->tracks, &src);
}

// The departing member has already been stamped. The same planner that handles another
// track taking it now sees an incomplete group and keeps the other members on their fader.
static void finish_source_move(struct journal *j, obs_data_t *settings, int box)
{
	if (box) {
		struct track_set tf;
		track_faders_saved(settings, &tf);
		if (reconcile_tracks(j, settings, &tf)) {
			write_tracks(&tf);
			return;
		}
	}
	mixer_reread();
}

// A platform pick for the split fader ("tw:<fader>" / "yt:<fader>", split.h): the source becomes
// its Twitch (or YouTube) source; the one it had goes to Everything else.
static bool place_split_source(struct journal *j, obs_data_t *settings, obs_source_t *s, const char *value, struct dstr *error)
{
	struct fader_set f;
	current_faders(settings, &f);
	enum fdr_platform p = FDR_PLATFORM_ALL;
	char fader[FDR_PLACE_NAME_MAX];
	enum fdr_split_reject r = fdr_split_check_pick(&f.list, obs_data_get_string(settings, FDR_SPLIT_FADER_KEY), value, &p, fader, sizeof(fader));
	if (r != FDR_SPLIT_OK || !s) {
		if (error) {
			dstr_printf(error, "Couldn't move \"%s\": ", s ? obs_source_get_name(s) : "?");
			if (!s)
				dstr_copy(error, "Couldn't move that source: it no longer exists.");
			else if (r == FDR_SPLIT_REJECT_MISSING)
				dstr_cat(error, "that fader isn't there any more, or isn't in your plan.");
			else
				dstr_cat(error, "only a fader with \"Two sources: one per platform\" takes a source per platform.");
		}
		fdr_log(LOG_INFO, "move of \"" FDR_LOGNAME "\" to \"" FDR_LOGNAME "\" refused: %s", s ? obs_source_get_name(s) : "?", value ? value : "(null)", fdr_split_reject_name(r));
		return false;
	}
	const long long at = next_at();
	const int box = box_of(&f, s); // a split fader carries no track: out of its box
	write_placement(j, s, fader, p, at);
	evict_split_platform(j, fader, p, s, at);
	finish_source_move(j, settings, box);
	fdr_log(LOG_INFO, "\"" FDR_LOGNAME "\" → " FDR_LOGNAME " (%s)", obs_source_get_name(s), fader, p == FDR_PLATFORM_TWITCH ? "Twitch" : "YouTube");
	return true;
}

// Move a source to where `value` says (placement.h), after checking the destination against the
// faders as they are now. A refused move changes nothing; *error (if given) says why, in words for
// the window. Main/UI thread.
static bool place_source(struct journal *j, obs_data_t *settings, obs_source_t *s, const char *value, struct dstr *error)
{
	if (fdr_split_value_decode(value, NULL, NULL, 0))
		return place_split_source(j, settings, s, value, error);
	struct fader_set f;
	current_faders(settings, &f);
	enum fdr_value kind;
	char name[FDR_PLACE_NAME_MAX];
	int idx;
	enum fdr_reject r = fdr_place_check(&f.list, value, &kind, name, &idx);
	if (r != FDR_OK) {
		char want[FDR_PLACE_NAME_MAX * 2];
		fdr_value_decode(value, want, sizeof(want));
		if (error) {
			dstr_printf(error, "Couldn't move \"%s\": ", s ? obs_source_get_name(s) : "?");
			if (r == FDR_REJECT_LOCKED)
				dstr_catf(error, "\"%s\" isn't in your plan, so it plays in Everything else.", want);
			else if (r == FDR_REJECT_MISSING)
				dstr_catf(error, "there's no fader called \"%s\" any more.", want);
			else
				dstr_cat(error, "that isn't a place a source can go.");
		}
		fdr_log(LOG_INFO, "move of \"" FDR_LOGNAME "\" to \"" FDR_LOGNAME "\" refused: %s", s ? obs_source_get_name(s) : "?", value ? value : "(null)", fdr_reject_name(r));
		return false;
	}
	// The split fader holds its Twitch and YouTube sources and nothing else.
	if (kind == FDR_VALUE_FADER && fdr_split_check_move(obs_data_get_string(settings, FDR_SPLIT_FADER_KEY), name) == FDR_SPLIT_REJECT_ONLY_TWO) {
		if (error)
			dstr_printf(error,
				    "Couldn't move \"%s\": \"%s\" takes one Twitch source and one YouTube source. Use Move to… → %s · Twitch or %s · YouTube.",
				    s ? obs_source_get_name(s) : "?", name, name, name);
		fdr_log(LOG_INFO, "move of \"" FDR_LOGNAME "\" to \"" FDR_LOGNAME "\" refused: only two", s ? obs_source_get_name(s) : "?", value);
		return false;
	}
	if (!s) {
		if (error)
			dstr_copy(error, "Couldn't move that source: it no longer exists.");
		return false;
	}
	// In a track's box: onto the box's own fader it's there already; anywhere else breaks the box.
	const int box = box_of(&f, s);
	if (box && !fdr_place_leaves_box(&f.tracks, box, kind, name))
		return true;
	const char *to = kind == FDR_VALUE_FADER ? name : "";
	const long long at = next_at();
	write_placement(j, s, to, FDR_PLATFORM_ALL, at); // a plain move: no platform any more
	finish_source_move(j, settings, box);
	if (*to)
		fdr_log(LOG_INFO, "\"" FDR_LOGNAME "\" → " FDR_LOGNAME, obs_source_get_name(s), to);
	else
		fdr_log(LOG_INFO, "\"" FDR_LOGNAME "\" → Everything else", obs_source_get_name(s));
	return true;
}

// "Two sources: one per platform" ticked or unticked on `fader`. Ticking is checked (split.h): its
// one source, if any, becomes its Twitch source. Unticking keeps the Twitch source on the fader
// and puts the YouTube source in Everything else. A refusal says why in *error_out.
static bool toggle_split(obs_data_t *settings, const char *fader, bool on, struct dstr *error_out)
{
	struct split_view v;
	split_view_get(settings, &v);
	struct dstr error = {0};
	bool ok = true;
	// A fader that carries a track can't be split: it would hold one source per platform.
	int carried = 0;
	for (int t = 0; t < FDR_TRACKS && on && !carried; t++)
		if (v.faders.track_set.fader[t][0] && !astrcmpi(v.faders.track_set.fader[t], fader))
			carried = t + 1;
	if (carried) {
		ok = false;
		dstr_printf(&error, "Couldn't give \"%s\" two sources: Track %d is on it. Take the track off first.", fader, carried);
	} else if (on) {
		struct split_sources here;
		find_split_sources(&v.faders, fader, &here);
		enum fdr_split_reject r = fdr_split_check_tick(&v.acc.a, &v.faders.list, v.fader, fader, here.on_fader);
		if (r != FDR_SPLIT_OK) {
			ok = false;
			dstr_printf(&error, "Couldn't give \"%s\" two sources: ", fader);
			if (r == FDR_SPLIT_REJECT_PLAN)
				dstr_cat(&error, "that needs Pro or Studio.");
			else if (r == FDR_SPLIT_REJECT_TWITCH)
				dstr_cat(&error, "connect Twitch to your Faders account first.");
			else if (r == FDR_SPLIT_REJECT_YOUTUBE)
				dstr_cat(&error, "connect YouTube to your Faders account first.");
			else if (r == FDR_SPLIT_REJECT_OTHER)
				dstr_catf(&error, "only one fader can do this, and \"%s\" does.", v.fader);
			else if (r == FDR_SPLIT_REJECT_FULL)
				dstr_catf(&error, "it has %d sources, and it would hold only one for Twitch and one for YouTube. Move the others off it first.", here.on_fader);
			else
				dstr_cat(&error, "it isn't in your plan.");
			fdr_log(LOG_INFO, "split on \"" FDR_LOGNAME "\" refused: %s", fader, fdr_split_reject_name(r));
		} else {
			obs_data_set_string(settings, FDR_SPLIT_FADER_KEY, fader);
			if (here.only) {
				write_placement(NULL, here.only, fader, FDR_PLATFORM_TWITCH, next_at());
				fdr_log(LOG_INFO, "\"" FDR_LOGNAME "\" is " FDR_LOGNAME "'s Twitch source", obs_source_get_name(here.only), fader);
			}
			fdr_log(LOG_INFO, "fader \"" FDR_LOGNAME "\": two sources, one per platform", fader);
		}
		obs_source_release(here.tw);
		obs_source_release(here.yt);
		obs_source_release(here.only);
	} else if (v.index >= 0 && !astrcmpi(v.fader, fader)) {
		obs_data_set_string(settings, FDR_SPLIT_FADER_KEY, "");
		const long long at = next_at();
		if (v.src.tw)
			write_placement(NULL, v.src.tw, v.fader, FDR_PLATFORM_ALL, at);
		if (v.src.yt)
			write_placement(NULL, v.src.yt, "", FDR_PLATFORM_ALL, at);
		fdr_log(LOG_INFO, "fader \"" FDR_LOGNAME "\": one source list again", fader);
	}
	split_view_free(&v);
	dstr_move(error_out, &error);
	return ok;
}

struct rename {
	const char *from, *to;
};

// Sources are stored by fader name: a renamed fader's follow (their stamps stay).
static void rename_sources(const char *from, const char *to)
{
	struct inputs in;
	inputs_get(&in);
	for (size_t i = 0; i < in.n; i++) {
		obs_data_t *priv = obs_source_get_private_settings(in.s[i]);
		if (obs_data_has_user_value(priv, FDR_FADER_SETTING) && astrcmpi(obs_data_get_string(priv, FDR_FADER_SETTING), from) == 0)
			obs_data_set_string(priv, FDR_FADER_SETTING, to);
		obs_data_release(priv);
	}
	inputs_free(&in);
}

// A fader renamed in place (same position, same number of faders, the old name gone and the new
// one new) keeps what was on it: sources are stored by fader name, so they follow.
static void follow_renames(obs_data_t *settings, const char names[][FDR_STEM_NAME_MAX], int n)
{
	if (n_last_names == n) {
		for (int i = 0; i < n; i++) {
			if (astrcmpi(last_names[i], names[i]) == 0)
				continue;
			bool reused = false;
			for (int j = 0; j < n; j++)
				reused = reused || astrcmpi(names[j], last_names[i]) == 0 || astrcmpi(last_names[j], names[i]) == 0;
			if (reused)
				continue; // a swap or a reorder, not a rename
			struct rename r = {last_names[i], names[i]};
			rename_sources(r.from, r.to);
			pthread_mutex_lock(&uplink_mu);
			fdr_uplink_rename(uplink, r.from, r.to);
			pthread_mutex_unlock(&uplink_mu);
			if (!astrcmpi(obs_data_get_string(settings, FDR_SPLIT_FADER_KEY), r.from))
				obs_data_set_string(settings, FDR_SPLIT_FADER_KEY, r.to); // still the split fader
			struct track_set tf;
			track_faders_saved(settings, &tf);
			bool moved = false;
			for (int t = 0; t < FDR_TRACKS; t++)
				if (tf.fader[t][0] && !astrcmpi(tf.fader[t], r.from)) {
					snprintf(tf.fader[t], sizeof(tf.fader[t]), "%s", r.to); // its tracks follow too
					moved = true;
				}
			if (moved) {
				obs_data_array_t *arr = track_faders_array(&tf);
				obs_data_set_array(settings, S_TRACK_FADERS, arr);
				obs_data_array_release(arr);
			}
			fdr_log(LOG_INFO, "fader \"" FDR_LOGNAME "\" renamed to \"" FDR_LOGNAME "\": its sources follow", r.from, r.to);
		}
	}
	memcpy(last_names, names, sizeof(last_names));
	n_last_names = n;
	remember_names(names, n);
}

static void src_update(void *data, obs_data_t *settings)
{
	UNUSED_PARAMETER(data);
	// A rename rewrites sources' placements, then the faders reach the mixer: one batch (mixer.h).
	fdr_place_begin();
	adopt_state(settings);
	erase_legacy_tracks(settings);
	char names[FDR_MAX_FADERS][FDR_STEM_NAME_MAX];
	int n = fader_names(settings, names, FDR_MAX_FADERS);
	follow_renames(settings, names, n);
	save_settings(settings);
	// A change of names or placements while running doesn't need a restart.
	pthread_mutex_lock(&uplink_mu);
	// A new key or server, or "Only send while streaming" switched on while offline, does.
	bool live = running_as(settings);
	if (live)
		apply_faders(settings);
	pthread_mutex_unlock(&uplink_mu);
	if (!live)
		apply(settings);
	place_end();
	// An open window reads the model again, from the UI thread (see redraw_wanted).
	os_atomic_set_bool(&redraw_wanted, true);
}

static struct obs_source_info settings_source_info = {
	.id = SOURCE_ID,
	.type = OBS_SOURCE_TYPE_INPUT,
	// Disabled: never listed under "Add source". It only exists as our private settings holder.
	.output_flags = OBS_SOURCE_CAP_DISABLED,
	.get_name = src_get_name,
	.create = src_create,
	.destroy = src_destroy,
	.get_defaults = src_defaults,
	.update = src_update,
};

// ── Tools → Faders' window: the model it reads, the changes it makes (panel.h) ──────────
// One snapshot as JSON, rebuilt from what's true whenever the window asks (it asks after each
// notify_window, coalesced). Every change goes through the same checks as a script's.

static const char *tone_name(enum tone t)
{
	static const char *const names[] = {"neutral", "ok", "warn", "error", "accent"};
	return names[t];
}

struct panel_source {
	obs_source_t *src; // not a reference: only used within one snapshot, on the UI thread
	obs_data_t *data;
	obs_data_array_t *scenes;
	int n_scenes;
};
struct panel_build {
	struct panel_source *list;
	int n, cap;
	struct fader_set faders;
	const struct split_view *split;
	const char *scene; // the scene being walked
};

static void panel_add_source(struct panel_build *b, obs_source_t *s)
{
	if (b->n == b->cap) {
		b->cap = b->cap ? b->cap * 2 : 64;
		b->list = brealloc(b->list, sizeof(*b->list) * (size_t)b->cap);
	}
	struct panel_source *ps = &b->list[b->n++];
	ps->src = s;
	ps->data = obs_data_create();
	ps->scenes = obs_data_array_create();
	ps->n_scenes = 0;
	const char *kind = obs_source_get_id(s);
	obs_data_set_string(ps->data, "uuid", obs_source_get_uuid(s));
	obs_data_set_string(ps->data, "name", obs_source_get_name(s));
	obs_data_set_string(ps->data, "kind", kind);
	const char *kind_name = obs_source_get_display_name(kind);
	obs_data_set_string(ps->data, "kind_name", kind_name && *kind_name ? kind_name : kind);
	enum fdr_saved saved;
	enum fdr_state state;
	char name[FDR_STEM_NAME_MAX];
	int via = 0;
	int lane = effective_placement_via(&b->faders, s, &saved, name, &state, &via);
	// Listed where it was put: a locked or dropped source stays under its fader (its track's).
	lane = fdr_place_listed(&b->faders.list, &b->faders.tracks, lane, state, name, via);
	const char *state_name = fdr_state_name(state);
	if (state == FDR_STATE_ON_FADER) {
		enum fdr_split_role role = split_role_of(b->split, s);
		// Its YouTube source while the split is off stays in its slot (it plays in Everything
		// else, and says so); anything else saved on it is listed in Everything else.
		if (role == FDR_SPLIT_ROLE_PARKED || role == FDR_SPLIT_ROLE_EXTRA) {
			lane = role == FDR_SPLIT_ROLE_PARKED ? lane : -1;
			state_name = fdr_split_role_name(role);
		}
	}
	// Past what the mixer takes, a source isn't mixed on its own: it plays in Everything else.
	if (b->n > FDR_MAX_AUDIO_SOURCES) {
		state_name = "unmixed";
		lane = -1;
		via = 0; // not on its track's fader either
	}
	obs_data_set_string(ps->data, "saved", saved == FDR_SAVED_REST ? "rest" : name);
	// A fader may be called "rest": this says which saved is.
	obs_data_set_string(ps->data, "saved_kind", saved == FDR_SAVED_REST ? "rest" : "fader");
	obs_data_set_string(ps->data, "state", state_name);
	obs_data_set_int(ps->data, "lane", lane);
	obs_data_set_string(ps->data, "platform", fdr_platform_name(platform_of(s)));
	obs_data_set_int(ps->data, "tracks", obs_source_get_audio_mixers(s) & 0x3f); // OBS's Track 1–6 ticks
	obs_data_set_int(ps->data, "via_track", via);                                // plays through a track on a fader
	{
		obs_data_t *priv = obs_source_get_private_settings(s);
		obs_data_set_bool(ps->data, "placed", obs_data_has_user_value(priv, FDR_FADER_SETTING)); // put somewhere, Everything else too
		obs_data_release(priv);
	}
	// Monitor Only keeps it out of the stream (the mixer leaves it out too): the window says so.
	obs_data_set_bool(ps->data, "monitor_only", obs_source_get_monitoring_type(s) == OBS_MONITORING_TYPE_MONITOR_ONLY);
}

static void panel_note_scene(struct panel_build *b, obs_source_t *src)
{
	for (int i = 0; i < b->n; i++) {
		struct panel_source *ps = &b->list[i];
		if (ps->src != src)
			continue;
		for (int j = 0; j < ps->n_scenes; j++) {
			obs_data_t *it = obs_data_array_item(ps->scenes, (size_t)j);
			bool dup = !strcmp(obs_data_get_string(it, "value"), b->scene);
			obs_data_release(it);
			if (dup)
				return;
		}
		obs_data_t *it = obs_data_create();
		obs_data_set_string(it, "value", b->scene);
		obs_data_array_push_back(ps->scenes, it);
		obs_data_release(it);
		ps->n_scenes++;
		return;
	}
}
static bool panel_scene_item(obs_scene_t *scene, obs_sceneitem_t *item, void *param)
{
	UNUSED_PARAMETER(scene);
	struct panel_build *b = param;
	if (obs_sceneitem_is_group(item))
		obs_sceneitem_group_enum_items(item, panel_scene_item, b);
	else
		panel_note_scene(b, obs_sceneitem_get_source(item));
	return true;
}
static bool panel_scene(void *param, obs_source_t *scene_source)
{
	struct panel_build *b = param;
	obs_scene_t *scene = obs_scene_from_source(scene_source);
	if (!scene || obs_source_is_group(scene_source))
		return true;
	b->scene = obs_source_get_name(scene_source);
	obs_scene_enum_items(scene, panel_scene_item, b);
	return true;
}

static void panel_set_html(obs_data_t *d, const char *key, const char *html)
{
	obs_data_set_string(d, key, html ? html : "");
}

char *fdr_panel_snapshot(void)
{
	reconcile_live_tracks();
	obs_data_t *root = obs_data_create();
	obs_data_t *settings = settings_source ? obs_source_get_settings(settings_source) : obs_data_create();
	fdr_uplink_status st;
	get_status(&st);
	obs_data_set_string(root, "version", FDR_VERSION_STR);
	obs_data_set_int(root, "stream_track", streamed_track());
	{
		// Tracks on faders, as the window shows them: the fader as the list spells it, its lane,
		// and whether it plays ("ok"), is past the plan ("locked") or is gone ("deleted").
		struct fader_set tfs;
		current_faders(settings, &tfs);
		obs_data_array_t *arr = obs_data_array_create();
		for (int t = 0; t < FDR_TRACKS; t++) {
			if (!tfs.track_set.fader[t][0])
				continue;
			const int lane = fdr_place_find(&tfs.list, tfs.track_set.fader[t]);
			obs_data_t *x = obs_data_create();
			obs_data_set_int(x, "track", t + 1);
			obs_data_set_string(x, "fader", lane >= 0 ? tfs.names[lane] : tfs.track_set.fader[t]);
			obs_data_set_int(x, "lane", lane);
			obs_data_set_string(x, "state", lane < 0 ? "deleted" : lane >= tfs.list.open ? "locked" : "ok");
			obs_data_array_push_back(arr, x);
			obs_data_release(x);
		}
		obs_data_set_array(root, "track_faders", arr);
		obs_data_array_release(arr);
	}

	struct status_view view;
	describe_status(settings, &st, &view);
	obs_data_t *status = obs_data_create();
	obs_data_set_string(status, "tone", tone_name(view.tone));
	obs_data_set_string(status, "title", view.title.array ? view.title.array : "");
	panel_set_html(status, "detail", view.detail.array);
	panel_set_html(status, "meta", view.meta.array);
	obs_data_set_string(status, "fine", view.fine.array ? view.fine.array : "");
	obs_data_set_bool(status, "live", view.live);
	obs_data_set_obj(root, "status", status);
	obs_data_release(status);
	status_view_free(&view);

	struct callout callouts[MAX_CALLOUTS];
	int n_callouts = stream_callouts(settings, &st, callouts);
	obs_data_array_t *carr = obs_data_array_create();
	for (int i = 0; i < n_callouts; i++) {
		obs_data_t *c = obs_data_create();
		obs_data_set_string(c, "id", callouts[i].id);
		obs_data_set_string(c, "tone", tone_name(callouts[i].tone));
		panel_set_html(c, "title", callouts[i].title.array);
		panel_set_html(c, "body", callouts[i].body.array);
		obs_data_array_push_back(carr, c);
		obs_data_release(c);
		dstr_free(&callouts[i].title);
		dstr_free(&callouts[i].body);
	}
	obs_data_set_array(root, "callouts", carr);
	obs_data_array_release(carr);

	obs_data_t *set = obs_data_create();
	obs_data_set_bool(set, "enabled", obs_data_get_bool(settings, "enabled"));
	obs_data_set_string(set, "key", obs_data_get_string(settings, "key"));
	obs_data_set_bool(set, "only_live", obs_data_get_bool(settings, "only_live"));
	obs_data_set_obj(root, "settings", set);
	obs_data_release(set);

	static struct split_view split; // large: off the stack (UI thread only)
	split_view_get(settings, &split);
	const struct fader_set *f = &split.faders;
	obs_data_set_string(root, "plan", split.acc.plan);
	int allowance = known_allowance(settings, &st, NULL);
	obs_data_set_int(root, "allowance", allowance);
	obs_data_set_int(root, "max_faders", FDR_MAX_FADERS);
	obs_data_array_t *farr = obs_data_array_create();
	for (int i = 0; i < f->list.n; i++) {
		obs_data_t *fd = obs_data_create();
		bool locked = i >= f->list.open;
		obs_data_set_string(fd, "name", f->names[i]);
		obs_data_set_bool(fd, "locked", locked);
		const char *unlock = locked ? fdr_plan_for_faders(i + 1) : NULL;
		// On that plan already (a Studio channel with fewer faders agreed): not "needs Studio".
		if (unlock && !astrcmpi(unlock, split.acc.plan))
			unlock = NULL;
		obs_data_set_string(fd, "unlock_plan", unlock ? unlock : "");
		enum fdr_split_gate g = fdr_split_gate(&split.acc.a, &f->list, split.fader, f->names[i]);
		obs_data_set_string(fd, "split_gate", g == FDR_SPLIT_GATE_OK ? "" : fdr_split_gate_text(g));
		const char *offer = fdr_split_upgrade_plan(&split.acc.a, g, locked, locked ? fdr_plan_for_faders(i + 1) : NULL);
		obs_data_set_string(fd, "split_upgrade", offer ? offer : "");
		obs_data_array_push_back(farr, fd);
		obs_data_release(fd);
	}
	obs_data_set_array(root, "faders", farr);
	obs_data_array_release(farr);

	obs_data_t *sp = obs_data_create();
	obs_data_set_string(sp, "fader", split.fader);
	obs_data_set_int(sp, "index", split.index);
	obs_data_set_bool(sp, "on", split.state.on);
	obs_data_set_string(sp, "why", fdr_split_why_name(split.state.why));
	obs_data_set_int(sp, "track", split.track);
	obs_data_set_string(sp, "twitch", split.src.tw ? obs_source_get_uuid(split.src.tw) : "");
	obs_data_set_string(sp, "youtube", split.src.yt ? obs_source_get_uuid(split.src.yt) : "");
	struct dstr text = {0};
	if (split.index >= 0) {
		split_info_html(&split, split.fader, &text);
		obs_data_set_string(sp, "info", text.array);
		dstr_copy(&text, "");
		split_warnings_html(&split, &text);
	}
	obs_data_set_string(sp, "warnings", text.array ? text.array : "");
	dstr_free(&text);
	obs_data_set_obj(root, "split", sp);
	obs_data_release(sp);

	struct panel_build b = {.faders = split.faders, .split = &split};
	faders_own(&b.faders);
	struct inputs in; // held until the scenes are walked (they're matched by pointer)
	inputs_get(&in);
	for (size_t i = 0; i < in.n; i++)
		panel_add_source(&b, in.s[i]);
	obs_enum_scenes(panel_scene, &b);
	obs_data_array_t *sarr = obs_data_array_create();
	for (int i = 0; i < b.n; i++) {
		obs_data_set_array(b.list[i].data, "scenes", b.list[i].scenes);
		obs_data_array_push_back(sarr, b.list[i].data);
		obs_data_array_release(b.list[i].scenes);
		obs_data_release(b.list[i].data);
	}
	bfree(b.list);
	obs_data_set_array(root, "sources", sarr);
	obs_data_array_release(sarr);
	obs_data_set_int(root, "unmixed", b.n > FDR_MAX_AUDIO_SOURCES ? b.n - FDR_MAX_AUDIO_SOURCES : 0);
	inputs_free(&in);
	split_view_free(&split);

	char *json = bstrdup(obs_data_get_json(root));
	obs_data_release(root);
	obs_data_release(settings);
	return json;
}

static void copy_error(char *out, size_t size, const struct dstr *e)
{
	if (out && size)
		snprintf(out, size, "%s", e->array ? e->array : "");
}

// A track onto a fader ("f:<name>") or off it ("x:rest"), checked like a source's move:
// not a fader that's gone or past the plan, and not the split fader (one source per platform).
// A split fader's own source (fdr_split_held) ticked for track t: a box never takes one
// (placement.h), so the track can't go on a fader. A reference, or NULL.
static obs_source_t *unavailable_member(const struct fader_set *f, int t, bool *overflow)
{
	obs_source_t *found = NULL;
	struct inputs in;
	inputs_get(&in);
	for (size_t i = 0; i < in.n && !found; i++) {
		char name[FDR_STEM_NAME_MAX];
		struct fdr_place_source src;
		place_source_of(f, in.s[i], name, &src);
		if ((src.split_held || i >= FDR_MAX_AUDIO_SOURCES) && (src.mixers & (1u << (t - 1)))) {
			*overflow = i >= FDR_MAX_AUDIO_SOURCES;
			found = obs_source_get_ref(in.s[i]);
		}
	}
	inputs_free(&in);
	return found;
}

static bool place_track(struct journal *j, obs_data_t *settings, int t, const char *value, struct dstr *error)
{
	if (t < 1 || t > FDR_TRACKS) {
		dstr_copy(error, "There's no such track in OBS (Track 1 to 6).");
		return false;
	}
	struct fader_set f;
	current_faders(settings, &f);
	enum fdr_value kind;
	char name[FDR_PLACE_NAME_MAX];
	int idx;
	char want[FDR_PLACE_NAME_MAX * 2];
	if (fdr_split_value_decode(value ? value : "", NULL, NULL, 0)) {
		dstr_printf(error, "Couldn't put Track %d there: a fader split per platform takes one Twitch source and one YouTube source, not a track.", t);
		return false;
	}
	fdr_value_decode(value ? value : "", want, sizeof(want));
	enum fdr_reject r = fdr_place_check(&f.list, value ? value : "", &kind, name, &idx);
	if (r == FDR_REJECT_LOCKED) {
		dstr_printf(error, "Couldn't put Track %d on \"%s\": it isn't in your plan.", t, want);
		return false;
	}
	if (r == FDR_REJECT_MISSING) {
		dstr_printf(error, "Couldn't put Track %d on \"%s\": there's no fader called that any more.", t, want);
		return false;
	}
	if (r != FDR_OK) {
		dstr_printf(error, "Couldn't put Track %d there: that isn't a place a track can go.", t);
		return false;
	}
	if (kind == FDR_VALUE_FADER && fdr_split_check_move(obs_data_get_string(settings, FDR_SPLIT_FADER_KEY), name) == FDR_SPLIT_REJECT_ONLY_TWO) {
		dstr_printf(error, "Couldn't put Track %d on \"%s\": it takes one Twitch source and one YouTube source, not a track.", t, name);
		return false;
	}
	// A split fader's two sources stay where the split has them: a track one of them is ticked
	// for can't go on a fader (its box would take it).
	bool overflow = false;
	obs_source_t *held = kind == FDR_VALUE_FADER ? unavailable_member(&f, t, &overflow) : NULL;
	if (held && overflow) {
		dstr_printf(error, "Track %d includes \"%s\", which is beyond the mixer's %d-source limit.", t, obs_source_get_name(held), FDR_MAX_AUDIO_SOURCES);
		obs_source_release(held);
		return false;
	}
	if (held) {
		char own[FDR_STEM_NAME_MAX];
		saved_placement(held, own);
		dstr_printf(error, "Couldn't put Track %d on \"%s\": \"%s\" is ticked for it, and it's %s's %s source. Untick Track %d for it in OBS (Edit → Advanced Audio Properties) first.", t,
			    name, obs_source_get_name(held), own, platform_of(held) == FDR_PLATFORM_YOUTUBE ? "YouTube" : "Twitch", t);
		obs_source_release(held);
		return false;
	}
	// Removing the group sends its members to Everything else. Only Undo of the
	// original placement can recover their previous assignments.
	store_track_fader(j, settings, &f, t, kind == FDR_VALUE_FADER ? name : "", next_at());
	fdr_log(LOG_INFO, "Track %d → %s", t, kind == FDR_VALUE_FADER ? name : "no fader");
	return true;
}

// The journal as Undo takes it back (fdr_panel_restore), or NULL if nothing changed.
static char *journal_json(struct journal *j)
{
	if (!obs_data_array_count(j->undo))
		return NULL;
	obs_data_t *root = obs_data_create();
	obs_data_set_array(root, "undo", j->undo);
	char *json = bstrdup(obs_data_get_json(root));
	obs_data_release(root);
	return json;
}

bool fdr_panel_move(const char *uuid, const char *value, char *error, size_t error_size, char **undo)
{
	if (undo)
		*undo = NULL;
	struct journal j = {obs_data_array_create()};
	fdr_place_begin(); // the mixer reads the whole move or none of it (mixer.h)
	obs_data_t *settings = obs_source_get_settings(settings_source);
	struct dstr e = {0};
	bool ok;
	if (uuid && !strncmp(uuid, "track:", 6)) { // a track on a fader (placement.h): exactly "track:1".."track:6"
		const char *d = uuid + 6;
		const int t = d[0] >= '1' && d[0] <= '6' && !d[1] ? d[0] - '0' : -1;
		ok = place_track(&j, settings, t, value, &e);
	} else {
		obs_source_t *s = uuid && *uuid ? obs_get_source_by_uuid(uuid) : NULL;
		// Removed in OBS but still alive (something holds a reference): as good as gone. A drag
		// that started before it was removed mustn't move it, or evict a split slot's live
		// source for it.
		if (s && (!is_audio_input(s) || obs_source_removed(s))) {
			obs_source_release(s);
			s = NULL;
		}
		ok = place_source(&j, settings, s, value, &e);
		if (!ok && !e.len)
			dstr_copy(&e, "That move didn't happen.");
		obs_source_release(s);
	}
	place_end();
	copy_error(error, error_size, &e);
	dstr_free(&e);
	obs_data_release(settings);
	if (ok && undo)
		*undo = journal_json(&j);
	obs_data_array_release(j.undo);
	if (ok)
		notify_window();
	return ok;
}

bool fdr_panel_clear(const char *fader, char *error, size_t error_size, char **undo)
{
	if (undo)
		*undo = NULL;
	obs_data_t *settings = obs_source_get_settings(settings_source);
	struct fader_set f;
	current_faders(settings, &f);
	const int lane = fdr_place_find(&f.list, fader);
	if (lane < 0) {
		obs_data_release(settings);
		if (error && error_size)
			snprintf(error, error_size, "%s", "That fader no longer exists.");
		return false;
	}
	if (error && error_size)
		*error = 0;
	struct journal j = {obs_data_array_create()};
	fdr_place_begin();
	// Resolve against the original map. After taking tracks off, their members
	// would no longer be listed on this lane.
	struct inputs in;
	inputs_get(&in);
	const long long at = next_at();
	for (size_t i = 0; i < in.n && i < FDR_MAX_AUDIO_SOURCES; i++) {
		char name[FDR_STEM_NAME_MAX];
		struct fdr_place_source src;
		place_source_of(&f, in.s[i], name, &src);
		const int via = fdr_place_track_of(&f.list, &f.tracks, &src);
		if (fdr_place_find(&f.list, via ? f.tracks.fader[via - 1] : name) == lane)
			write_placement(&j, in.s[i], "", FDR_PLATFORM_ALL, at);
	}
	inputs_free(&in);
	struct track_set tf;
	track_faders_saved(settings, &tf);
	bool tracks = false;
	for (int t = 0; t < FDR_TRACKS; t++) {
		if (fdr_place_find(&f.list, f.tracks.fader[t]) != lane)
			continue;
		journal_track(&j, &tf, t + 1);
		tf.fader[t][0] = 0;
		tf.at[t] = 0;
		tracks = true;
	}
	if (tracks) {
		reconcile_tracks(&j, settings, &tf);
		write_tracks(&tf);
	} else if (obs_data_array_count(j.undo)) {
		mixer_reread();
	}
	place_end();
	obs_data_release(settings);
	if (undo)
		*undo = journal_json(&j);
	obs_data_array_release(j.undo);
	notify_window();
	return true;
}

// Check before writing even the first source. An old journal may cover several tracks.
static bool journal_tracks_intact(obs_data_array_t *arr)
{
	bool intact = true;
	for (size_t i = 0; intact && i < obs_data_array_count(arr); i++) {
		obs_data_t *item = obs_data_array_item(arr, i);
		const long long t = obs_data_get_int(item, "track");
		obs_data_array_t *group = obs_data_get_array(item, "members");
		for (size_t k = 0; intact && group && k < obs_data_array_count(group); k++) {
			obs_data_t *member = obs_data_array_item(group, k);
			obs_source_t *s = obs_get_source_by_uuid(obs_data_get_string(member, "uuid"));
			intact = t >= 1 && t <= FDR_TRACKS && s && !obs_source_removed(s) && (obs_source_get_audio_mixers(s) & (1u << (t - 1)));
			obs_source_release(s);
			obs_data_release(member);
		}
		obs_data_array_release(group);
		obs_data_release(item);
	}
	return intact;
}

bool fdr_panel_restore(const char *json, char *error, size_t error_size)
{
	obs_data_t *root = json && *json ? obs_data_create_from_json(json) : NULL;
	obs_data_array_t *arr = root ? obs_data_get_array(root, "undo") : NULL;
	if (!arr) {
		if (error && error_size)
			snprintf(error, error_size, "%s", "There's nothing to undo.");
		obs_data_release(root);
		return false;
	}
	if (!journal_tracks_intact(arr)) {
		if (error && error_size)
			snprintf(error, error_size, "%s", "A source left the track in OBS. The original track can no longer be restored.");
		obs_data_array_release(arr);
		obs_data_release(root);
		return false;
	}
	fdr_place_begin(); // the mixer reads the whole Undo or none of it (mixer.h)
	obs_data_t *settings = obs_source_get_settings(settings_source);
	struct track_set tf;
	track_faders_saved(settings, &tf);
	bool tracks = false;
	int gone = 0;
	for (size_t i = 0; i < obs_data_array_count(arr); i++) {
		obs_data_t *x = obs_data_array_item(arr, i);
		const long long t = obs_data_get_int(x, "track");
		if (obs_data_has_user_value(x, "uuid")) {
			// Written back as it was, unchecked: Undo puts back what was there, even a fader
			// that is locked now (it then plays in Everything else, as it would have).
			obs_source_t *s = obs_get_source_by_uuid(obs_data_get_string(x, "uuid"));
			if (s && is_audio_input(s) && !obs_source_removed(s))
				write_placement(NULL, s, obs_data_get_bool(x, "had") ? obs_data_get_string(x, "fader") : NULL,
						fdr_platform_parse(obs_data_get_string(x, "platform")), obs_data_get_int(x, "at"));
			else
				gone++; // removed from OBS since (or another scene collection)
			obs_source_release(s);
		} else if (t >= 1 && t <= FDR_TRACKS) {
			snprintf(tf.fader[t - 1], sizeof(tf.fader[t - 1]), "%s", obs_data_get_string(x, "fader"));
			tf.at[t - 1] = obs_data_get_int(x, "at");
			tracks = true;
		}
		obs_data_release(x);
	}
	const bool dissolved = reconcile_tracks(NULL, settings, &tf);
	if (tracks || dissolved)
		write_tracks(&tf); // rebuilds the mixer
	else
		mixer_reread();
	place_end();
	fdr_log(LOG_INFO, gone ? "a move undone, but for %d source(s) removed since" : "a move undone", gone);
	obs_data_array_release(arr);
	obs_data_release(root);
	obs_data_release(settings);
	if (error && error_size)
		snprintf(error, error_size, "%s", gone ? "Some of that couldn't be put back: a source it moved isn't in OBS any more." : "");
	notify_window();
	return !gone;
}

// The lane meters: each fader's level since the last read, then Everything else's. Faders past
// the plan read 0 (their audio is in Everything else). Never waits: the UI thread reads this
// 15–20 times a second, and a start or stop holds the lock for longer than a frame. Busy: -1.
int fdr_panel_levels(float *out, int max, bool *running)
{
	*running = false;
	if (pthread_mutex_trylock(&uplink_mu) != 0)
		return -1;
	float wire[FDR_MAX_STEMS];
	int n = fdr_mixer_take_levels(mixer, wire, FDR_MAX_STEMS);
	*running = mixer != NULL;
	pthread_mutex_unlock(&uplink_mu);
	if (!n)
		return 0;
	obs_data_t *settings = obs_source_get_settings(settings_source);
	char names[FDR_MAX_FADERS][FDR_STEM_NAME_MAX];
	int faders = fader_names(settings, names, FDR_MAX_FADERS);
	obs_data_release(settings);
	int n_wire = n - 1, k = 0;
	for (int i = 0; i < faders && k < max; i++)
		out[k++] = i < n_wire ? wire[i] : 0.0f;
	if (k < max)
		out[k++] = wire[n_wire];
	return k;
}

static bool debug_report(bool names, bool no_log, char **report, const char **error, int *n_sources, int *n_log_lines);
bool fdr_panel_debug_report(bool names, bool with_log, char **report, const char **error, int *n_sources, int *n_log_lines)
{
	return debug_report(names, !with_log, report, error, n_sources, n_log_lines);
}

void fdr_panel_watch(const char *const *uuids, int n)
{
	fdr_meters_watch(uuids, n);
}

int fdr_panel_source_levels(const char **uuids, float *peaks, int max)
{
	return fdr_meters_take(uuids, peaks, max);
}

// Apply a change to the settings the way an edit does (src_update: saved, applied, renames).
static void panel_update(obs_data_t *change)
{
	obs_source_update(settings_source, change);
	notify_window();
}

bool fdr_panel_set_faders(const char *const *names, int n, char *error, size_t error_size)
{
	struct dstr e = {0};
	if (n > FDR_MAX_FADERS)
		dstr_printf(&e, "There can be %d faders at most.", FDR_MAX_FADERS);
	for (int i = 0; i < n && !e.len; i++) {
		const char *others[FDR_MAX_FADERS];
		int k = 0;
		for (int j = 0; j < n; j++)
			if (j != i)
				others[k++] = names[j];
		enum fdr_name_problem p = fdr_name_check(names[i], others, k);
		if (p != FDR_NAME_OK)
			dstr_copy(&e, fdr_name_problem_text(p));
	}
	if (e.len) {
		copy_error(error, error_size, &e);
		dstr_free(&e);
		return false;
	}
	char trimmed[FDR_MAX_FADERS][FDR_STEM_NAME_MAX];
	const char *ptrs[FDR_MAX_FADERS];
	for (int i = 0; i < n; i++) {
		fdr_clean_name(names[i], trimmed[i]);
		ptrs[i] = trimmed[i];
	}
	obs_data_t *change = obs_data_create();
	obs_data_array_t *arr = names_array(ptrs, n);
	obs_data_set_array(change, S_FADERS, arr);
	obs_data_array_release(arr);
	panel_update(change);
	obs_data_release(change);
	copy_error(error, error_size, &e);
	return true;
}

bool fdr_panel_set_split(const char *fader, bool on, char *error, size_t error_size)
{
	fdr_place_begin(); // its sources' placements and the split fader's key: one batch (mixer.h)
	obs_data_t *settings = obs_source_get_settings(settings_source);
	struct dstr e = {0};
	bool ok = toggle_split(settings, fader ? fader : "", on, &e);
	obs_data_release(settings);
	copy_error(error, error_size, &e);
	dstr_free(&e);
	if (ok) {
		// Saved and applied like any edit (the split fader's key is in the settings).
		obs_data_t *none = obs_data_create();
		panel_update(none);
		obs_data_release(none);
	}
	place_end();
	return ok; // refused: nothing changed, nothing to save
}

void fdr_panel_set_youtube_track(int track)
{
	obs_data_t *change = obs_data_create();
	obs_data_set_int(change, FDR_SPLIT_TRACK_KEY, track >= 0 && track <= 6 ? track : 0);
	panel_update(change);
	obs_data_release(change);
}

void fdr_panel_set_key(const char *key)
{
	obs_data_t *change = obs_data_create();
	obs_data_set_string(change, "key", key ? key : "");
	panel_update(change);
	obs_data_release(change);
}

void fdr_panel_set_enabled(bool on)
{
	obs_data_t *change = obs_data_create();
	obs_data_set_bool(change, "enabled", on);
	panel_update(change);
	obs_data_release(change);
}

void fdr_panel_set_only_live(bool on)
{
	obs_data_t *change = obs_data_create();
	obs_data_set_bool(change, "only_live", on);
	panel_update(change);
	obs_data_release(change);
}

// ── Frontend glue ───────────────────────────────────────────────────────────────────────

static long window_opens; // test hook: times Tools → Faders was opened by the plugin or the menu

static const char *window_state(void)
{
	return obs_data_get_string(plugin_state, S_WINDOW);
}

static void remember_window_state(const char *state)
{
	if (!settings_source || !strcmp(window_state(), state))
		return;
	obs_data_set_string(plugin_state, S_WINDOW, state);
	obs_data_t *settings = obs_source_get_settings(settings_source);
	save_settings(settings);
	obs_data_release(settings);
}

static const struct fdr_window_host window_host = {window_state, remember_window_state};

static void open_settings(void *unused)
{
	UNUSED_PARAMETER(unused);
	os_atomic_inc_long(&window_opens);
	if (have_window)
		fdr_window_show();
}

// At startup: the first start opens the window on the faders (every source starts in Everything
// else), a release to announce opens it too, showing the notice under the status.
static void open_at_first_start(void *unused)
{
	UNUSED_PARAMETER(unused);
	os_atomic_inc_long(&window_opens);
	if (have_window)
		fdr_window_show();
}

// Once per release: open Tools → Faders at startup so the update notice is seen without a stream.
static bool announce_update(obs_data_t *settings)
{
	const char *update = pending_update(settings);
	if (update && strcmp(obs_data_get_string(plugin_state, "update_announced"), update) != 0) {
		obs_data_set_string(plugin_state, "update_announced", update);
		return true;
	}
	return false;
}

static bool placed_anywhere(void)
{
	bool placed = false;
	struct inputs in;
	inputs_get(&in);
	for (size_t i = 0; i < in.n && !placed; i++) {
		obs_data_t *priv = obs_source_get_private_settings(in.s[i]);
		placed = obs_data_has_user_value(priv, FDR_FADER_SETTING);
		obs_data_release(priv);
	}
	inputs_free(&in);
	return placed;
}

// The first start after installing: nothing is placed for the streamer, so Tools → Faders opens
// once to show the faders are empty and every source in Everything else. Not if something is
// already placed (an earlier install), and never again.
static bool open_on_first_start(obs_data_t *settings)
{
	if (obs_data_get_bool(plugin_state, S_FIRST_START))
		return false;
	obs_data_set_bool(plugin_state, S_FIRST_START, true);
	return !placed_anywhere();
}

static void on_finished_loading(void)
{
	frontend_loaded = true;
	reconcile_live_tracks();
	apply_current();
	obs_data_t *settings = obs_source_get_settings(settings_source);
	bool first = open_on_first_start(settings);
	bool update = announce_update(settings);
	if (first || update || !obs_data_has_user_value(plugin_state, S_FIRST_START))
		save_settings(settings);
	if (first)
		obs_queue_task(OBS_TASK_UI, open_at_first_start, NULL, false);
	else if (update)
		obs_queue_task(OBS_TASK_UI, open_settings, NULL, false);
	obs_data_release(settings);
}

static void on_frontend_event(enum obs_frontend_event event, void *unused)
{
	UNUSED_PARAMETER(unused);
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		on_finished_loading();
		break;
	case OBS_FRONTEND_EVENT_TRANSITION_DURATION_CHANGED:
		pthread_mutex_lock(&uplink_mu);
		fdr_mixer_set_transition_duration(mixer, obs_frontend_get_transition_duration());
		pthread_mutex_unlock(&uplink_mu);
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
		forget_members();
		// The window waits for the switch to finish (see watch_status), then redraws once.
		collection_switch_ns = os_gettime_ns();
		os_atomic_set_bool(&collection_switching, true);
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		pthread_mutex_lock(&uplink_mu);
		fdr_mixer_rebuild(mixer);
		pthread_mutex_unlock(&uplink_mu);
		os_atomic_set_bool(&collection_switching, false);
		reconcile_live_tracks();
		os_atomic_set_bool(&sources_changed, true);
		break;
	case OBS_FRONTEND_EVENT_SCENE_CHANGED:
	case OBS_FRONTEND_EVENT_TRANSITION_CHANGED:
	case OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED:
	case OBS_FRONTEND_EVENT_STUDIO_MODE_DISABLED:
		pthread_mutex_lock(&uplink_mu);
		fdr_mixer_rebuild(mixer);
		pthread_mutex_unlock(&uplink_mu);
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
		streaming = true;
		stream_started_ns = os_gettime_ns();
		apply_current();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		streaming = false;
		apply_current();
		break;
	case OBS_FRONTEND_EVENT_THEME_CHANGED:
		fdr_window_theme_changed(); // some themes change OBS's style sheet, not the palette
		break;
	case OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN:
		exiting = true;
		forget_members();
		break;
	case OBS_FRONTEND_EVENT_EXIT:
		exiting = true;
		forget_members();
		fdr_window_shutdown();
		fdr_meters_watch(NULL, 0); // OBS is quitting: release every volmeter
		apply(NULL);
		break;
	default:
		break;
	}
}

#include "automation.inc"

// ── Debug report ────────────────────────────────────────────────────────────────────────
// A snapshot of what the plugin knows, built into the report by report.c (redacted, names on or
// off, fail closed). Nothing here sends it anywhere: the streamer copies or saves it.

#define REPORT_MAX_SOURCES 1000 // read at most this many audio inputs (the report lists 200)

struct report_sources {
	struct fdr_report_source list[REPORT_MAX_SOURCES];
	char *strings[REPORT_MAX_SOURCES * 5]; // name, kind, saved, plays, listed
	int n, n_strings, total;
	struct fader_set faders;
	uint32_t stream_bit;
	const struct split_view *split;
};

static const char *keep(struct report_sources *r, const char *s)
{
	char *d = bstrdup(s ? s : "");
	r->strings[r->n_strings++] = d;
	return d;
}

static const char *monitoring_name(enum obs_monitoring_type t)
{
	return t == OBS_MONITORING_TYPE_MONITOR_ONLY ? "monitor only" : t == OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT ? "monitor and output" : "none";
}

static void collect_report_source(struct report_sources *r, obs_source_t *s)
{
	r->total++;
	if (r->n >= REPORT_MAX_SOURCES)
		return;
	enum fdr_saved saved;
	enum fdr_state state;
	char name[FDR_STEM_NAME_MAX];
	int via = 0;
	int idx = effective_placement_via(&r->faders, s, &saved, name, &state, &via);
	const int listed = fdr_place_listed(&r->faders.list, &r->faders.tracks, idx, state, name, via);
	// On the split fader, its YouTube source while it's off and anything else saved on it play in
	// Everything else (as faders_placement says).
	const char *state_name = fdr_state_name(state);
	enum fdr_split_role role = state == FDR_STATE_ON_FADER ? split_role_of(r->split, s) : FDR_SPLIT_ROLE_NONE;
	if (role == FDR_SPLIT_ROLE_PARKED || role == FDR_SPLIT_ROLE_EXTRA) {
		idx = -1;
		state_name = fdr_split_role_name(role);
	}
	uint32_t mixers = obs_source_get_audio_mixers(s);
	r->list[r->n++] = (struct fdr_report_source){
		.name = keep(r, obs_source_get_name(s)),
		.kind = keep(r, obs_source_get_id(s)),
		.saved = keep(r, saved == FDR_SAVED_REST ? "rest" : name),
		.plays = keep(r, idx >= 0 ? r->faders.names[idx] : ""),
		.state = state_name,
		.muted = obs_source_muted(s),
		.monitoring = monitoring_name(obs_source_get_monitoring_type(s)),
		.tracks = mixers,
		.on_stream_track = (mixers & r->stream_bit) != 0,
		.via_track = via,
		.listed = keep(r, listed >= 0 ? r->faders.names[listed] : ""),
	};
}

// The last part of a home folder path: the OS user name as folders spell it.
static const char *home_user(char *buf, size_t size)
{
	const char *home = getenv("HOME") ? getenv("HOME") : getenv("USERPROFILE");
	if (!home || !*home)
		return NULL;
	snprintf(buf, size, "%s", home);
	size_t n = strlen(buf);
	while (n > 0 && (buf[n - 1] == '/' || buf[n - 1] == '\\'))
		buf[--n] = 0;
	const char *a = strrchr(buf, '/'), *b = strrchr(buf, '\\');
	const char *last = a > b ? a : b;
	return last ? last + 1 : buf;
}

static int utc_offset_minutes(time_t now)
{
	struct tm lt, gt;
#ifdef _WIN32
	localtime_s(&lt, &now);
	gmtime_s(&gt, &now);
#else
	localtime_r(&now, &lt);
	gmtime_r(&now, &gt);
#endif
	gt.tm_isdst = lt.tm_isdst;
	return (int)(difftime(mktime(&lt), mktime(&gt)) / 60.0);
}

// Build the report. true: *report is it (bfree() it). false: *error says why there is none.
// no_log leaves the plugin's log out (Debug info… has a switch); counts: the audio inputs and
// log lines in it, for Debug info…'s labels (either may be NULL).
static bool debug_report(bool names, bool no_log, char **report, const char **error, int *n_sources, int *n_log_lines)
{
	*report = NULL;
	*error = NULL;
	static struct report_sources r; // large: off the stack (UI thread, or a test's main thread)
	memset(&r, 0, sizeof(r));
	obs_data_t *settings = obs_source_get_settings(settings_source);
	fdr_uplink_status st;
	get_status(&st);
	current_faders(settings, &r.faders);
	int track = forced_stream_track ? forced_stream_track : frontend_loaded ? stream_audio_track() : 0;
	r.stream_bit = 1u << ((track ? track : 1) - 1);
	static struct split_view split; // as Tools → Faders shows it
	split_view_get(settings, &split);
	r.split = &split;
	struct inputs all;
	inputs_get(&all);
	for (size_t i = 0; i < all.n; i++)
		collect_report_source(&r, all.s[i]);
	inputs_free(&all);
	unsigned split_w = split.fader[0] ? split_warnings(&split) : 0;
	char split_codes[256] = "";
	for (int b = 0; b < FDR_SPLIT_WARN_COUNT; b++)
		if (split_w & (1u << b))
			snprintf(split_codes + strlen(split_codes), sizeof(split_codes) - strlen(split_codes), "%s%s", split_codes[0] ? "," : "", fdr_split_warning_code(1u << b));

	struct fdr_report_fader faders[FDR_MAX_FADERS];
	for (int i = 0; i < r.faders.list.n; i++)
		faders[i] = (struct fdr_report_fader){r.faders.names[i], i < r.faders.list.open};
	const char *used[USED_NAMES];
	for (int i = 0; i < n_used_names; i++)
		used[i] = used_names[i];
	static struct fdr_log_line log[FDR_LOG_LINES];
	uint64_t log_total = 0;
	int n_log = fdr_logring_copy(log, FDR_LOG_LINES, &log_total);

	struct obs_audio_info ai = {0};
	obs_get_audio_info(&ai);
	char *config_dir = obs_module_config_path("");
	const char *module_dir = obs_get_module_binary_path(obs_current_module());
	// The stream key is read only to scrub it from the report, never to put it in.
	char *stream_key = NULL;
	if (frontend_loaded) {
		obs_service_t *svc = obs_frontend_get_streaming_service();
		const char *k = svc ? obs_service_get_connect_info(svc, OBS_SERVICE_CONNECT_INFO_STREAM_KEY) : NULL;
		stream_key = k && *k ? bstrdup(k) : NULL;
	}
	char home[512];
	const char *key = obs_data_get_string(settings, "key");
	const char *server = obs_data_get_string(settings, "server");
	const char *account = obs_data_get_string(plugin_state, "account");
	bool remembered = *account && strcmp(obs_data_get_string(plugin_state, "account_key"), key_tail(key)) == 0;
	const char *plan = st.plan[0] ? st.plan : remembered ? obs_data_get_string(plugin_state, "account_plan") : "";
	const char *allow_plan = NULL;
	time_t now = time(NULL);
	uint64_t now_ns = os_gettime_ns();
	struct fdr_report_input in = {
		.names = names,
		.now = (int64_t)now,
		.utc_offset_min = utc_offset_minutes(now),
		.plugin_version = FDR_VERSION_STR,
		.plugin_uptime_s = (int64_t)((now_ns - loaded_ns) / 1000000000ULL),
		.update_available = pending_update(settings) ? pending_update(settings) : "",
		.config_dir = config_dir ? config_dir : "",
		.module_dir = module_dir ? module_dir : "",
		.obs_version = obs_get_version_string(),
		.obs_locale = obs_get_locale(),
		.streaming = streaming,
		.stream_uptime_s = streaming && stream_started_ns ? (int64_t)((now_ns - stream_started_ns) / 1000000000ULL) : 0,
		.stream_audio_track = track,
		.sample_rate = (int)ai.samples_per_sec,
		.channels = (int)get_audio_channels(ai.speakers),
		.mixer_ok = !mixer_unavailable && ai.samples_per_sec == 48000 && ai.speakers == SPEAKERS_STEREO,
		.enabled = obs_data_get_bool(settings, "enabled"),
		.only_live = obs_data_get_bool(settings, "only_live"),
		.plugin_key_set = *key != 0,
		.channel = st.channel[0] ? st.channel : remembered ? account : "",
		.plan = plan,
		.platforms = st.platforms,
		.listener_limit = st.listener_limit,
		.max_stems = st.max_stems,
		.running = st.running,
		.connected = st.connected,
		.ever_connected = st.ever_connected,
		.server = strcmp(server, DEFAULT_SERVER) == 0 ? DEFAULT_SERVER : "custom",
		.listeners = st.listeners,
		.uplink_kbps = st.uplink_kbps,
		.stems_on_wire = st.stems,
		.stream_track = st.stream_track,
		.stream_track_silent = st.stream_track_silent,
		.chunks_sent = st.chunks_sent,
		.last_failure = st.failure,
		.rejected_status = st.rejected_status,
		.mix_mismatch = st.mix_mismatch,
		.mix_duplicate = st.mix_duplicate,
		.split = {split.fader, split.state.on, fdr_split_why_name(split.state.why), split.src.tw ? obs_source_get_name(split.src.tw) : "",
			  split.src.yt ? obs_source_get_name(split.src.yt) : "", split.track, split_codes, split.acc.split_max_faders},
		.faders = faders,
		.n_faders = r.faders.list.n,
		.former_faders = used,
		.n_former_faders = n_used_names,
		.allowance = known_allowance(settings, &st, &allow_plan),
		.sources = r.list,
		.n_sources = r.n,
		.audio_total = r.total,
		.past_limit = r.total > FDR_MAX_AUDIO_SOURCES ? r.total - FDR_MAX_AUDIO_SOURCES : 0,
		.log = log,
		.n_log = no_log ? 0 : n_log,
		.log_left_out = no_log,
		.log_total = log_total,
		.redact = {.plugin_key = key, .stream_key = stream_key, .user_names = {getenv("USER") ? getenv("USER") : getenv("USERNAME"), home_user(home, sizeof(home))}},
	};
	fdr_sysinfo_get(&in.sys);
	if (n_sources)
		*n_sources = r.total;
	if (n_log_lines)
		*n_log_lines = n_log; // what the switch adds, on or off
	char *text = NULL;
	bool ok = fdr_report_build(&in, &text) == 0;
	if (ok) {
		*report = bstrdup(text);
		free(text);
	} else {
		*error = "Couldn't build a safe report: your plugin key or stream key would have been in it.";
		fdr_log(LOG_WARNING, "debug report refused: a key would have been in it");
	}
	if (stream_key) {
		memset(stream_key, 0, strlen(stream_key));
		bfree(stream_key);
	}
	bfree(config_dir);
	split_view_free(&split);
	for (int i = 0; i < r.n_strings; i++)
		bfree(r.strings[i]);
	obs_data_release(settings);
	return ok;
}

static void proc_debug_report(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	char *report = NULL;
	const char *error = NULL;
	int n_sources = 0, n_log = 0;
	bool ok = debug_report(calldata_bool(cd, "names"), calldata_bool(cd, "no_log"), &report, &error, &n_sources, &n_log);
	calldata_set_bool(cd, "ok", ok);
	calldata_set_int(cd, "sources", n_sources);
	calldata_set_int(cd, "log_lines", n_log);
	calldata_set_string(cd, "report", report ? report : "");
	calldata_set_string(cd, "error", error ? error : "");
	bfree(report);
}

static void log_to_obs(int level, const char *msg)
{
	blog(level, "[faders] %s", msg);
}

bool obs_module_load(void)
{
	loaded_ns = os_gettime_ns();
	fdr_log_set_sink(log_to_obs);
	// Tools → Faders' window is built against OBS 32.2's Qt; an older OBS can't run it.
	if (!fdr_obs_supported(obs_get_version())) {
		fdr_log(LOG_ERROR, "needs OBS " FDR_OBS_MIN_STR " or newer, and this is OBS %s: not loaded", obs_get_version_string());
		return false;
	}
	obs_register_source(&settings_source_info);

	char *path = config_file();
	obs_data_t *saved = obs_data_create_from_json_file_safe(path, "bak");
	bfree(path);
	plugin_state = obs_data_create();
	adopt_state(saved); // the source gets only what the window edits
	char *dir = obs_module_config_path("");
	os_mkdirs(dir);
	bfree(dir);

	settings_source = obs_source_create_private(SOURCE_ID, "Faders", saved);
	obs_data_release(saved);

	proc_handler_t *ph = obs_get_proc_handler();
	// Headless tests have no streaming output: point the streamed-track check at a track directly.
	proc_handler_add(ph, "void faders_watch_stream_track(in int track)", proc_watch_stream_track, NULL);
	proc_handler_add(ph, "void faders_configure(in string server, in string key, in string faders, in bool only_live)", proc_configure, NULL);
	proc_handler_add(ph, "void faders_assign(in string source, in string fader, out bool ok, out string error)", proc_assign, NULL);
	proc_handler_add(ph, "void faders_place(in string source, in string value, out bool ok, out string error)", proc_place, NULL);
	proc_handler_add(ph, "void faders_placement(in string source, out string saved, out string effective, out string state, out string platform)", proc_placement, NULL);
	proc_handler_add(ph, "void faders_frontend_event(in int event)", proc_frontend_event, NULL);
	proc_handler_add(ph, "void faders_window_opens(out int n)", proc_window_opens, NULL);
	proc_handler_add(ph, "void faders_debug_report(in bool names, in bool no_log, out bool ok, out string report, out string error, out int sources, out int log_lines)", proc_debug_report, NULL);
	proc_handler_add(ph, "void faders_status(out string status)", proc_status, NULL);
	proc_handler_add(ph, "void faders_panel(out string json)", proc_panel, NULL);
	proc_handler_add(ph, "void faders_panel_move(in string uuid, in string value, out bool ok, out string error, out string undo)", proc_panel_move, NULL);
	proc_handler_add(ph, "void faders_panel_clear(in string fader, out bool ok, out string error, out string undo)", proc_panel_clear, NULL);
	proc_handler_add(ph, "void faders_panel_restore(in string undo, out bool ok, out string error)", proc_panel_restore, NULL);
	proc_handler_add(ph, "void faders_panel_set_faders(in string names, out bool ok, out string error)", proc_panel_set_faders, NULL);
	proc_handler_add(ph, "void faders_panel_set_split(in string fader, in bool on, out bool ok, out string error)", proc_panel_set_split, NULL);
	proc_handler_add(ph, "void faders_panel_set(in string what, in string value)", proc_panel_set, NULL);
	proc_handler_add(ph, "void faders_panel_changes(out int n)", proc_panel_changes, NULL);
	proc_handler_add(ph, "void faders_panel_levels(out string json)", proc_panel_levels, NULL);
	proc_handler_add(ph, "void faders_panel_watch(in string uuids)", proc_panel_watch, NULL);
	proc_handler_add(ph, "void faders_panel_source_levels(out string json)", proc_panel_source_levels, NULL);
	// Holds the plugin's lock: only for the tests (a script could freeze OBS with it otherwise).
	if (getenv("FADERS_TEST_HOOKS"))
		proc_handler_add(ph, "void faders_test_hold_lock(in int ms)", proc_test_hold_lock, NULL);
	proc_handler_add(ph, "void faders_mixer_stats(out string json)", proc_mixer_stats, NULL);
	proc_handler_add(ph, "void faders_split_stats(out string json)", proc_split_stats, NULL);
	proc_handler_add(ph, "void faders_rebuild()", proc_rebuild, NULL);
	proc_handler_add(ph, "void faders_transition_duration(in int ms)", proc_transition_duration, NULL);

	// No-ops when there's no OBS frontend (e.g. the headless test host).
	have_window = fdr_window_init(&window_host);
	obs_frontend_add_tools_menu_item("Faders", open_settings, NULL);
	obs_frontend_add_event_callback(on_frontend_event, NULL);
	connect_source_signals(true);
	obs_add_tick_callback(watch_status, NULL);
	fdr_log(LOG_INFO, "loaded (version %s%s)", FDR_VERSION_STR, have_window ? ", Tools → Faders window ready" : "");
	return true;
}

void obs_module_unload(void)
{
	forget_members();
	fdr_window_shutdown(); // normally already done on OBS_FRONTEND_EVENT_EXIT
	fdr_meters_watch(NULL, 0);
	obs_frontend_remove_event_callback(on_frontend_event, NULL);
	obs_remove_tick_callback(watch_status, NULL);
	connect_source_signals(false);
	apply(NULL);
	obs_source_release(settings_source);
	settings_source = NULL;
	obs_data_release(plugin_state);
	plugin_state = NULL;
}
