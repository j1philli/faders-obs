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
// faders-split <scenario>: the split fader ("Two sources: one per platform") in Tools → Faders,
// headless (real libobs, the real plugin, no hub: the account is the one remembered in the
// settings, as after an earlier connection).
//
//   window     every fader may split; once ticked: the two source slots, the YouTube track,
//              "Counts as 1 fader.", the per-platform status lines; one fader only
//   free       Free: every fader says "Needs Pro or Studio" and offers the upgrade; a tick
//              changes nothing; Studio and Pro: no upgrade offer
//   noyoutube  no YouTube on the account: "Connect YouTube to use this"
//   onlytwo    the split fader holds its Twitch and YouTube sources and nothing else
//   roundtrip  save/load and duplicate keep it; the settings keep the fader and the track
//   reload     the plugin settings bring the split back after a restart
//   downgrade  Free turns it off and keeps the picks (YouTube source in Everything else);
//              Pro again restores it
//   counts     the split fader counts as one fader against the plan's allowance
//   report     the debug report says what the split is doing, names on and off, and why it's off
//   quality    more faders than the hub's splitMaxFaders: off, picks kept, the window says why
// One PASS/FAIL line per check; exits non-zero if any fails.
#define main placement_main
#include "placement.c"
#undef main

static const char *const PRO_SETTINGS =
	"{\"enabled\":true,\"server\":\"ws://127.0.0.1:9/ingest/placement\",\"key\":\"fdr_test_placementFAKEKEY\",\"only_live\":true,"
	"\"account\":\"some_channel\",\"account_key\":\"AKEKEY\",\"account_plan\":\"%s\",\"account_platforms\":\"%s\",\"account_faders\":%d,"
	"\"faders\":[{\"value\":\"Voice\"},{\"value\":\"Game\"},{\"value\":\"Music\"}]%s}";

static bool start_as(const char *name, const char *plan, const char *platforms, int faders, const char *extra)
{
	char json[2048];
	snprintf(json, sizeof(json), PRO_SETTINGS, plan, platforms, faders, extra ? extra : "");
	if (!start(name, json))
		return false;
	configure("Voice,Game,Music", true); // the mixer runs (nothing answers at the server)
	return true;
}

// The remembered account changes (as the hub's next hello would make it).
static void set_account(const char *plan, const char *platforms)
{
	obs_data_t *change = obs_data_create();
	obs_data_set_string(change, "account_plan", plan);
	obs_data_set_string(change, "account_platforms", platforms);
	obs_source_update(settings_source, change);
	obs_data_release(change);
	pump_for(100);
}

// faders_placement with the platform: "<saved>|<effective>|<state>|<platform>".
static const char *where(obs_source_t *s)
{
	static char bufs[8][256];
	static int next;
	char *out = bufs[next++ % 8];
	calldata_t cd = {0};
	calldata_set_string(&cd, "source", obs_source_get_name(s));
	if (call("faders_placement", &cd))
		snprintf(out, sizeof(bufs[0]), "%s|%s|%s|%s", calldata_string(&cd, "saved"), calldata_string(&cd, "effective"), calldata_string(&cd, "state"),
			 calldata_string(&cd, "platform") ? calldata_string(&cd, "platform") : "(no platform)");
	else
		snprintf(out, sizeof(bufs[0]), "(no faders_placement)");
	calldata_free(&cd);
	return out;
}
// The saved platform tag ("" = none).
static const char *tag(obs_source_t *s)
{
	static char bufs[8][32];
	static int next;
	char *out = bufs[next++ % 8];
	obs_data_t *priv = obs_source_get_private_settings(s);
	snprintf(out, sizeof(bufs[0]), "%s", obs_data_get_string(priv, "faders_platform"));
	obs_data_release(priv);
	return out;
}
// ── The split as Tools → Faders' window reads it (faders_panel: split, faders[].split_gate) ──
static const char *split_string(const char *key)
{
	static char bufs[8][1024];
	static int next;
	char *out = bufs[next++ % 8];
	obs_data_t *sp = obs_data_get_obj(panel_now, "split");
	snprintf(out, sizeof(bufs[0]), "%s", sp ? obs_data_get_string(sp, key) : "");
	obs_data_release(sp);
	return out;
}
static long long split_int(const char *key)
{
	obs_data_t *sp = obs_data_get_obj(panel_now, "split");
	long long v = sp ? obs_data_get_int(sp, key) : 0;
	obs_data_release(sp);
	return v;
}
// "Two sources: one per platform" on fader index i: why it can't be ticked ("" = it can).
static const char *gate(int i)
{
	static char bufs[8][128];
	static int next;
	char *out = bufs[next++ % 8];
	obs_data_array_t *arr = obs_data_get_array(panel_now, "faders");
	obs_data_t *f = arr && i >= 0 && (size_t)i < obs_data_array_count(arr) ? obs_data_array_item(arr, (size_t)i) : NULL;
	snprintf(out, sizeof(bufs[0]), "%s", f ? obs_data_get_string(f, "split_gate") : "(no such fader)");
	obs_data_release(f);
	obs_data_array_release(arr);
	return out;
}
// On Free, "Two sources: one per platform" on fader index i is an upgrade offer: the plan it
// offers ("Pro", "Studio"), "" = none.
static const char *upgrade_offer(int i)
{
	static char bufs[8][32];
	static int next;
	char *out = bufs[next++ % 8];
	obs_data_array_t *arr = obs_data_get_array(panel_now, "faders");
	obs_data_t *f = arr && i >= 0 && (size_t)i < obs_data_array_count(arr) ? obs_data_array_item(arr, (size_t)i) : NULL;
	snprintf(out, sizeof(bufs[0]), "%s", f ? obs_data_get_string(f, "split_upgrade") : "");
	obs_data_release(f);
	obs_data_array_release(arr);
	return out;
}
// Ticked: fader i is the split fader.
static bool checkbox_on(int i)
{
	return split_int("index") == i;
}
// Can't be ticked (the split fader's own box always can be unticked), and says why.
static bool checkbox_disabled(int i, const char *why)
{
	return !checkbox_on(i) && *gate(i) && (!why || strstr(gate(i), why) != NULL);
}
// For messages: "[x] " or "[ ] " and why it can't be ticked.
static const char *checkbox(int i)
{
	static char bufs[8][160];
	static int next;
	char *out = bufs[next++ % 8];
	snprintf(out, sizeof(bufs[0]), "%s%s", checkbox_on(i) ? "[x] " : "[ ] ", gate(i));
	return out;
}
static const char *fader_name(int i)
{
	static char bufs[4][64];
	static int next;
	char *out = bufs[next++ % 4];
	obs_data_array_t *arr = obs_data_get_array(panel_now, "faders");
	obs_data_t *f = arr && i >= 0 && (size_t)i < obs_data_array_count(arr) ? obs_data_array_item(arr, (size_t)i) : NULL;
	snprintf(out, sizeof(bufs[0]), "%s", f ? obs_data_get_string(f, "name") : "");
	obs_data_release(f);
	obs_data_array_release(arr);
	return out;
}
// Ticked or unticked in the window; panel_error says why a tick was refused.
static bool tick(int i, bool on)
{
	panel_read();
	bool ok = panel_set_split(fader_name(i), on);
	pump_for(150);
	panel_read();
	return ok;
}
// The split fader's Twitch / YouTube source as the window shows it ("(none)"), and its track.
static const char *slot(const char *platform)
{
	static char bufs[4][256];
	static int next;
	char *out = bufs[next++ % 4];
	const char *uuid = split_string(platform);
	snprintf(out, sizeof(bufs[0]), "(none)");
	obs_data_array_t *arr = *uuid ? obs_data_get_array(panel_now, "sources") : NULL;
	for (size_t i = 0; arr && i < obs_data_array_count(arr); i++) {
		obs_data_t *src = obs_data_array_item(arr, i);
		if (!strcmp(obs_data_get_string(src, "uuid"), uuid))
			snprintf(out, sizeof(bufs[0]), "%s", obs_data_get_string(src, "name"));
		obs_data_release(src);
	}
	obs_data_array_release(arr);
	return out;
}
static const char *track_shown(void)
{
	static char out[32];
	long long t = split_int("track");
	if (t)
		snprintf(out, sizeof(out), "Track %lld", t);
	else
		snprintf(out, sizeof(out), "Pick a track");
	return out;
}
// A source dropped on the split fader's Twitch or YouTube slot ("tw:"/"yt:" moves), or taken off
// it ("x:rest", the old list's "(none)").
static bool pick_slot(obs_source_t *s, const char *value)
{
	bool ok = panel_move(s, value);
	pump_for(150);
	panel_read();
	return ok;
}
static void pick_track(int track)
{
	char value[8];
	snprintf(value, sizeof(value), "%d", track);
	panel_set("youtube_track", value);
	pump_for(150);
	panel_read();
}
static const char *settings_string(const char *key)
{
	static char out[256];
	obs_data_t *s = obs_source_get_settings(settings_source);
	snprintf(out, sizeof(out), "%s", obs_data_get_string(s, key));
	obs_data_release(s);
	return out;
}
static long long settings_int(const char *key)
{
	obs_data_t *s = obs_source_get_settings(settings_source);
	long long v = obs_data_get_int(s, key);
	obs_data_release(s);
	return v;
}

static void scenario_window(void)
{
	if (!start_as("split-window", "pro", "twitch,youtube", 4, NULL))
		return;
	obs_source_t *spotify = make("wasapi_process_output_capture", "Spotify");
	obs_source_t *ytm = make("browser_source", "YT Music");
	obs_source_t *mic = make("wasapi_input_capture", "Mic");
	place(mic, "Voice");
	panel_read();
	bool boxes = !checkbox_on(0) && !checkbox_on(1) && !checkbox_on(2) && !*gate(0) && !*gate(1) && !*gate(2);
	result(boxes, "window 1 every fader may have \"Two sources: one per platform\"", "Voice \"%s\" | Game \"%s\" | Music \"%s\"", checkbox(0), checkbox(1), checkbox(2));
	result(split_int("index") == -1 && !*split_string("fader") && !*split_string("info"), "window 2 no split fader until it's ticked", "split fader \"%s\" (index %lld), info \"%s\"",
	       split_string("fader"), split_int("index"), split_string("info"));

	bool ticked = tick(2, true);
	result(ticked && checkbox_on(2) && !strcmp(settings_string("split_fader"), "Music") && checkbox_disabled(0, "Only one fader can do this.") && checkbox_disabled(1, "Only one fader can do this.") &&
		       !checkbox_disabled(2, NULL),
	       "window 3 ticked on Music: the others say only one", "ticked %d, saved \"%s\"; Voice \"%s\" | Game \"%s\" | Music \"%s\"", ticked, settings_string("split_fader"), checkbox(0), checkbox(1),
	       checkbox(2));
	// A tick on another fader changes nothing.
	tick(0, true);
	result(!strcmp(settings_string("split_fader"), "Music") && !checkbox_on(0), "window 4 a second split fader is refused", "saved \"%s\", Voice \"%s\", feedback \"%s\"", settings_string("split_fader"),
	       checkbox(0), panel_error);

	bool lists = !strcmp(slot("twitch"), "(none)") && !strcmp(slot("youtube"), "(none)") && !strcmp(split_string("fader"), "Music") && split_int("index") == 2 && panel_in_lane("Voice", "Mic");
	result(lists, "window 5 a Twitch slot and a YouTube slot, both empty", "twitch [%s] youtube [%s], fader \"%s\"", slot("twitch"), slot("youtube"), split_string("fader"));
	// "Which OBS track goes to YouTube?": none picked yet, and Track 1-6 only.
	bool none_picked = split_int("track") == 0;
	// Every one of Track 1-6 can be picked; 7 and -1 can't.
	int took = 0;
	for (int t = 1; t <= 6; t++) {
		pick_track(t);
		took += split_int("track") == t && settings_int("split_youtube_track") == t;
	}
	pick_track(0);
	pick_track(7);
	bool no_seven = split_int("track") == 0 && settings_int("split_youtube_track") == 0;
	pick_track(4);
	pick_track(-1);
	bool no_minus = split_int("track") == 0;
	result(none_picked && took == 6 && no_seven && no_minus, "window 6 the YouTube track: Track 1-6, none picked", "picked %lld at first; Track 1-6 taken %d/6; after 7: %lld, after -1: %lld (want 0)", none_picked ? 0LL : split_int("track"), took,
	       no_seven ? 0LL : 7LL, split_int("track"));
	result(strstr(split_string("info"), "Counts as 1 fader.") != NULL, "window 7 \"Counts as 1 fader.\"", "\"%s\"", split_string("info"));
	// Only Pro and Studio, both platforms, both sources and the track: says what's missing.
	result(strstr(split_string("info"), "pick") != NULL || strstr(split_string("info"), "Pick") != NULL, "window 8 says what's still missing", "\"%s\"", split_string("info"));

	bool p1 = pick_slot(spotify, "tw:Music");
	bool p2 = pick_slot(ytm, "yt:Music");
	pick_track(3);
	result(p1 && p2 && !strcmp(slot("twitch"), "Spotify") && !strcmp(slot("youtube"), "YT Music") && !strcmp(track_shown(), "Track 3") && settings_int("split_youtube_track") == 3 &&
		       !strcmp(saved(spotify), "Music") && !strcmp(tag(spotify), "twitch") && !strcmp(saved(ytm), "Music") && !strcmp(tag(ytm), "youtube"),
	       "window 9 picks are saved on the sources, the track in the settings", "Spotify %s/%s, YT Music %s/%s, track %lld; shown %s / %s / %s", saved(spotify), tag(spotify), saved(ytm), tag(ytm),
	       settings_int("split_youtube_track"), slot("twitch"), slot("youtube"), track_shown());
	result(!strcmp(where(spotify), "Music|Music|ok|twitch") && !strcmp(where(ytm), "Music|Music|ok|youtube"), "window 10 both play on Music, one per platform", "Spotify %s, YT Music %s", where(spotify), where(ytm));

	// Status lines. make() puts sources on Track 1 only: YT Music isn't on Track 3, and it's on
	// the Twitch track as well.
	const char *s = split_string("warnings");
	result(strstr(s, "YouTube source isn't on Track 3.") != NULL, "window 11 \"YouTube source isn't on Track 3.\"", "\"%s\"", s);
	obs_source_set_audio_mixers(ytm, 4);
	obs_source_set_audio_mixers(spotify, 1 | 4);
	panel_read();
	s = split_string("warnings");
	result(!strstr(s, "isn't on Track") && strstr(s, "Twitch source is also on the YouTube track: YouTube viewers will hear it twice.") != NULL, "window 12 \"Twitch source is also on the YouTube track\"",
	       "\"%s\"", s);
	obs_source_set_audio_mixers(spotify, 1);
	panel_read();
	result(!*split_string("warnings") || !strstr(split_string("warnings"), "Track"), "window 13 no status line when both are right", "\"%s\"", split_string("warnings"));
	result(strstr(split_string("info"), "Music · Twitch") != NULL && strstr(split_string("info"), "Music · YouTube") != NULL, "window 14 viewers get \"Music · Twitch\" and \"Music · YouTube\"", "\"%s\"",
	       split_string("info"));

	// Unticking: the Twitch source stays on Music, the YouTube source goes to Everything else.
	tick(2, false);
	result(!checkbox_on(2) && !*settings_string("split_fader") && !strcmp(saved(spotify), "Music") && !*tag(spotify) && !strcmp(saved(ytm), "") && !*tag(ytm) && in_block("Music", "Spotify") &&
		       !checkbox_disabled(0, NULL),
	       "window 15 untick: Twitch source stays, YouTube source to Everything else", "Spotify %s/%s, YT Music \"%s\"/%s, Music [%s], Voice \"%s\"", saved(spotify), tag(spotify), saved(ytm), tag(ytm),
	       block("Music"), checkbox(0));
	drop(spotify);
	drop(ytm);
	drop(mic);
}

static void scenario_free(void)
{
	if (!start_as("split-free", "free", "twitch,youtube", 3, NULL))
		return;
	panel_read();
	result(checkbox_disabled(0, "Needs Pro or Studio") && checkbox_disabled(1, "Needs Pro or Studio") && checkbox_disabled(2, "Needs Pro or Studio"),
	       "free 1 every fader: \"Needs Pro or Studio\"", "Voice \"%s\" | Game \"%s\" | Music \"%s\"", checkbox(0), checkbox(1), checkbox(2));
	result(!strcmp(upgrade_offer(0), "Pro") && !strcmp(upgrade_offer(1), "Pro") && !strcmp(upgrade_offer(2), "Pro"), "free 1b every fader offers Pro (Josh, Dec 9)",
	       "Voice \"%s\" | Game \"%s\" | Music \"%s\"", upgrade_offer(0), upgrade_offer(1), upgrade_offer(2));
	tick(2, true);
	result(!*settings_string("split_fader") && !checkbox_on(2), "free 2 a tick on Free changes nothing", "saved \"%s\", feedback \"%s\"", settings_string("split_fader"), panel_error);
	set_account("studio", "twitch,youtube");
	panel_read();
	bool boxes = !checkbox_disabled(0, NULL) && !checkbox_disabled(2, NULL);
	bool ok = boxes && tick(2, true) && !strcmp(settings_string("split_fader"), "Music");
	result(ok, "free 3 Studio: every fader may split again, and it ticks", "Voice \"%s\", Music \"%s\", saved \"%s\"", checkbox(0), checkbox(2), settings_string("split_fader"));
	result(!*upgrade_offer(0) && !*upgrade_offer(2), "free 4 Studio: no upgrade offer", "Voice \"%s\" | Music \"%s\"", upgrade_offer(0), upgrade_offer(2));
	set_account("pro", "twitch,youtube");
	panel_read();
	result(!*upgrade_offer(0) && !*upgrade_offer(2), "free 5 Pro: no upgrade offer", "Voice \"%s\" | Music \"%s\"", upgrade_offer(0), upgrade_offer(2));
}

static void scenario_noyoutube(void)
{
	if (!start_as("split-noyoutube", "pro", "twitch", 3, NULL))
		return;
	panel_read();
	result(checkbox_disabled(2, "Connect YouTube to use this") && checkbox_disabled(0, "Connect YouTube to use this"), "noyoutube 1 disabled: \"Connect YouTube to use this\"", "Music \"%s\"", checkbox(2));
	tick(2, true);
	result(!*settings_string("split_fader"), "noyoutube 2 a tick changes nothing", "saved \"%s\"", settings_string("split_fader"));
	set_account("pro", "twitch,youtube");
	panel_read();
	result(!checkbox_disabled(2, NULL), "noyoutube 3 enabled once YouTube is connected", "Music \"%s\"", checkbox(2));
}

static void scenario_onlytwo(void)
{
	if (!start_as("split-onlytwo", "pro", "twitch,youtube", 4, NULL))
		return;
	obs_source_t *spotify = make("wasapi_process_output_capture", "Spotify");
	obs_source_t *ytm = make("browser_source", "YT Music");
	obs_source_t *clip = make("ffmpeg_source", "Clip");
	obs_source_t *other = make("ffmpeg_source", "Other");
	place(spotify, "Music");
	place(clip, "Music");
	panel_read();
	tick(2, true);
	result(!*settings_string("split_fader") && strstr(panel_error, "Music") != NULL, "onlytwo 1 a fader with two sources can't be ticked", "saved \"%s\", feedback \"%s\"",
	       settings_string("split_fader"), panel_error);
	place_value(clip, "x:rest");
	panel_read();
	tick(2, true);
	result(!strcmp(settings_string("split_fader"), "Music") && !strcmp(tag(spotify), "twitch") && !strcmp(slot("twitch"), "Spotify") && !strcmp(slot("youtube"), "(none)"),
	       "onlytwo 2 its one source becomes the Twitch source", "saved \"%s\", Spotify %s/%s, twitch list \"%s\"", settings_string("split_fader"), saved(spotify), tag(spotify), slot("twitch"));
	bool dropped = panel_move_to(other, "Music");
	result(!dropped && strcmp(saved(other), "(never placed)") == 0 && strstr(panel_error, "Twitch") && strstr(panel_error, "YouTube"), "onlytwo 3 a drop on the split fader in the window is refused, with why",
	       "taken %d, saved %s, \"%s\"", dropped, saved(other), panel_error);
	bool moved = place_value(other, "f:Music");
	result(!moved && strcmp(saved(other), "(never placed)") == 0 && strstr(place_error, "Twitch") && strstr(place_error, "YouTube"), "onlytwo 4 moving another source onto it is refused, with why",
	       "taken %d, saved %s, \"%s\"", moved, saved(other), place_error);
	bool tw_by_value = place_value(ytm, "yt:Music");
	result(tw_by_value && !strcmp(saved(ytm), "Music") && !strcmp(tag(ytm), "youtube"), "onlytwo 5 yt:Music picks the YouTube source",
	       "taken %d (%s), YT Music %s/%s", tw_by_value, place_error, saved(ytm), tag(ytm));
	bool wrong = place_value(other, "tw:Voice");
	result(!wrong && strcmp(saved(other), "(never placed)") == 0, "onlytwo 6 a platform pick for another fader is refused", "taken %d \"%s\"", wrong, place_error);
	// A new Twitch pick replaces the old one, which goes to Everything else.
	panel_read();
	pick_slot(other, "tw:Music");
	result(!strcmp(saved(other), "Music") && !strcmp(tag(other), "twitch") && !strcmp(saved(spotify), "") && !*tag(spotify) && panel_in_rest("Spotify"), "onlytwo 7 a new Twitch pick replaces the old one",
	       "Other %s/%s, Spotify \"%s\"/%s; Everything else: %s", saved(other), tag(other), saved(spotify), tag(spotify), panel_rest());
	// (none) takes it off.
	pick_slot(ytm, "x:rest");
	result(!strcmp(saved(ytm), "") && !*tag(ytm) && !strcmp(slot("youtube"), "(none)"), "onlytwo 8 (none) puts the pick in Everything else", "YT Music \"%s\"/%s", saved(ytm), tag(ytm));
	// Moving a pick elsewhere drops its platform.
	place_value(other, "f:Voice");
	result(!strcmp(saved(other), "Voice") && !*tag(other), "onlytwo 9 a pick moved to another fader loses its platform", "Other %s/%s", saved(other), tag(other));
	drop(spotify);
	drop(ytm);
	drop(clip);
	drop(other);
}

static void setup_split(obs_source_t *tw, obs_source_t *yt, int track)
{
	panel_read();
	tick(2, true);
	place_value(tw, "tw:Music");
	place_value(yt, "yt:Music");
	obs_data_t *change = obs_data_create();
	obs_data_set_int(change, "split_youtube_track", track);
	obs_source_update(settings_source, change);
	obs_data_release(change);
	pump_for(100);
	panel_read();
}

static void scenario_roundtrip(void)
{
	if (!start_as("split-roundtrip", "pro", "twitch,youtube", 4, NULL))
		return;
	obs_source_t *spotify = make("wasapi_process_output_capture", "Spotify");
	obs_source_t *ytm = make("browser_source", "YT Music");
	setup_split(spotify, ytm, 3);
	const char *file = settings_file();
	result(strstr(file, "\"split_fader\": \"Music\"") || strstr(file, "\"split_fader\":\"Music\""), "roundtrip 1 settings.json keeps the split fader", "%s", strstr(file, "split") ? strstr(file, "split") : file);
	result(strstr(file, "\"split_youtube_track\": 3") || strstr(file, "\"split_youtube_track\":3"), "roundtrip 2 settings.json keeps the YouTube track", "%s", strstr(file, "split_youtube") ? strstr(file, "split_youtube") : "-");
	// Saved and loaded with the scene collection.
	obs_data_t *a = obs_save_source(spotify), *b = obs_save_source(ytm);
	drop(spotify);
	drop(ytm);
	obs_wait_for_destroy_queue();
	spotify = obs_load_source(a);
	ytm = obs_load_source(b);
	obs_data_release(a);
	obs_data_release(b);
	panel_read();
	result(spotify && ytm && !strcmp(where(spotify), "Music|Music|ok|twitch") && !strcmp(where(ytm), "Music|Music|ok|youtube") && !strcmp(slot("twitch"), "Spotify") && !strcmp(slot("youtube"), "YT Music"),
	       "roundtrip 3 save and load keep both picks", "Spotify %s, YT Music %s", where(spotify), where(ytm));
	// Duplicate: the copy can't be a second Twitch source; it plays in Everything else.
	obs_source_t *copy = obs_source_duplicate(spotify, "Spotify 2", false);
	panel_read();
	result(copy && !strcmp(where(spotify), "Music|Music|ok|twitch") && !strcmp(where(copy), "Music||extra|twitch") && panel_in_rest("Spotify 2"),
	       "roundtrip 4 a duplicate keeps the original's slot; the copy is extra", "Spotify %s, copy %s; Everything else: %s", where(spotify), copy ? where(copy) : "-", panel_rest());
	fetch_stats();
	result(!strcmp(mixer_fader_of("Spotify"), "Music") && !strcmp(mixer_fader_of("Spotify 2"), "") && !strcmp(mixer_fader_of("YT Music"), ""), "roundtrip 5 the mixer agrees (YouTube is mixed by the second tap)",
	       "Spotify \"%s\", copy \"%s\", YT Music \"%s\"", mixer_fader_of("Spotify"), mixer_fader_of("Spotify 2"), mixer_fader_of("YT Music"));
	drop(copy);
	drop(spotify);
	drop(ytm);
}

static void scenario_reload(void)
{
	if (!start_as("split-reload", "pro", "twitch,youtube", 4, ",\"split_fader\":\"Music\",\"split_youtube_track\":5"))
		return;
	obs_data_t *a = obs_data_create_from_json("{\"id\":\"ffmpeg_source\",\"name\":\"Tw\",\"settings\":{},\"private_settings\":{\"faders_fader\":\"Music\",\"faders_platform\":\"twitch\"}}");
	obs_data_t *b = obs_data_create_from_json("{\"id\":\"ffmpeg_source\",\"name\":\"Yt\",\"settings\":{},\"private_settings\":{\"faders_fader\":\"Music\",\"faders_platform\":\"youtube\"}}");
	obs_source_t *tw = obs_load_source(a), *yt = obs_load_source(b);
	obs_data_release(a);
	obs_data_release(b);
	panel_read();
	result(checkbox_on(2) && !strcmp(slot("twitch"), "Tw") && !strcmp(slot("youtube"), "Yt") && !strcmp(track_shown(), "Track 5") && !strcmp(where(yt), "Music|Music|ok|youtube"),
	       "reload 1 a restart brings the split back", "Music \"%s\", twitch \"%s\", youtube \"%s\", track \"%s\", Yt %s", checkbox(2), slot("twitch"), slot("youtube"),
	       track_shown(), where(yt));
	// Renaming the fader keeps it split.
	configure("Voice,Game,Tunes", false);
	panel_read();
	result(!strcmp(settings_string("split_fader"), "Tunes") && checkbox_on(2) && !strcmp(saved(tw), "Tunes") && !strcmp(tag(tw), "twitch"), "reload 2 renaming the split fader keeps it", "saved \"%s\", Tw %s/%s",
	       settings_string("split_fader"), saved(tw), tag(tw));
	drop(tw);
	drop(yt);
}

static void scenario_downgrade(void)
{
	if (!start_as("split-downgrade", "pro", "twitch,youtube", 4, NULL))
		return;
	obs_source_t *spotify = make("wasapi_process_output_capture", "Spotify");
	obs_source_t *ytm = make("browser_source", "YT Music");
	obs_source_set_audio_mixers(ytm, 4);
	setup_split(spotify, ytm, 3);
	result(!strcmp(where(ytm), "Music|Music|ok|youtube"), "downgrade 1 on while Pro", "YT Music %s", where(ytm));
	set_account("free", "twitch,youtube");
	panel_read();
	result(!strcmp(where(spotify), "Music|Music|ok|twitch") && !strcmp(where(ytm), "Music||parked|youtube") && !strcmp(tag(ytm), "youtube") && !strcmp(settings_string("split_fader"), "Music") &&
		       settings_int("split_youtube_track") == 3,
	       "downgrade 2 Free: off, Twitch source on the fader, YouTube source in Everything else, picks kept", "Spotify %s, YT Music %s, saved \"%s\" track %lld", where(spotify), where(ytm),
	       settings_string("split_fader"), settings_int("split_youtube_track"));
	// The YouTube source stays in its slot, saying it plays in Everything else until the split is on.
	bool parked = !strcmp(panel_state_of(ytm), "parked") && panel_lane_of(ytm) == 2 && !strcmp(slot("youtube"), "YT Music") && !strcmp(slot("twitch"), "Spotify");
	result(checkbox_on(2) && strstr(split_string("info"), "Pro or Studio") != NULL && parked && checkbox_disabled(0, "Needs Pro or Studio") && checkbox_disabled(1, "Needs Pro or Studio"),
	       "downgrade 3 the window says why and keeps the picks shown", "Music \"%s\"; Voice \"%s\"; YT Music %s in lane %d; \"%s\"", checkbox(2), checkbox(0), panel_state_of(ytm), panel_lane_of(ytm),
	       split_string("info"));
	set_account("pro", "twitch");
	panel_read();
	result(!strcmp(where(ytm), "Music||parked|youtube") && strstr(split_string("info"), "YouTube") != NULL, "downgrade 4 YouTube disconnected: off too", "YT Music %s; \"%s\"", where(ytm), split_string("info"));
	set_account("pro", "twitch,youtube");
	panel_read();
	result(!strcmp(where(ytm), "Music|Music|ok|youtube") && !strcmp(where(spotify), "Music|Music|ok|twitch"), "downgrade 5 upgrade restores it", "Spotify %s, YT Music %s", where(spotify), where(ytm));
	drop(spotify);
	drop(ytm);
}

static void scenario_counts(void)
{
	// Allowance 2: Voice and Music (split) are in; Game, third, is locked.
	char json[2048];
	snprintf(json, sizeof(json), PRO_SETTINGS, "pro", "twitch,youtube", 2, "");
	if (!start("split-counts", json))
		return;
	configure("Voice,Music,Game", true);
	obs_source_t *spotify = make("wasapi_process_output_capture", "Spotify");
	obs_source_t *ytm = make("browser_source", "YT Music");
	obs_source_t *game = make("game_capture", "Game Capture");
	place(game, "Game");
	panel_read();
	tick(1, true);
	place_value(spotify, "tw:Music");
	place_value(ytm, "yt:Music");
	panel_read();
	result(!strcmp(settings_string("split_fader"), "Music") && !strcmp(where(ytm), "Music||parked|youtube") && !strcmp(placement(game), "Game||locked") && strstr(split_string("info"), "Counts as 1 fader."),
	       "counts 1 the split fader is one of the plan's 2 faders", "split \"%s\", YT Music %s, Game %s, \"%s\"", settings_string("split_fader"), where(ytm), placement(game), split_string("info"));
	drop(spotify);
	drop(ytm);
	drop(game);
}


// The plugin's debug report (faders_debug_report): its text, and whether its JSON parses.
static char *report_text;
static bool report_json_ok;
static bool debug_report(bool names)
{
	calldata_t cd = {0};
	calldata_set_bool(&cd, "names", names);
	bool ok = call("faders_debug_report", &cd) && calldata_bool(&cd, "ok");
	bfree(report_text);
	report_text = bstrdup(calldata_string(&cd, "report") ? calldata_string(&cd, "report") : "");
	calldata_free(&cd);
	report_json_ok = false;
	const char *a = strstr(report_text, "```json\n"), *b = a ? strstr(a + 8, "\n```") : NULL;
	if (a && b) {
		char *json = bstrdup_n(a + 8, (size_t)(b - a - 8));
		obs_data_t *d = obs_data_create_from_json(json);
		report_json_ok = d != NULL;
		obs_data_release(d);
		bfree(json);
	}
	return ok;
}
static bool in_report(const char *s)
{
	return report_text && strstr(report_text, s) != NULL;
}
// The report's one-line summary of the split ("" if it has none).
static const char *split_line(void)
{
	static char out[1024];
	out[0] = 0;
	const char *p = report_text ? strstr(report_text, "- **Per-platform fader**") : NULL;
	if (p)
		snprintf(out, sizeof(out), "%.*s", (int)strcspn(p, "\n"), p);
	return out;
}

static void scenario_report(void)
{
	if (!start_as("split-report", "pro", "twitch,youtube", 4, NULL))
		return;
	obs_source_t *spotify = make("wasapi_process_output_capture", "Spotify");
	obs_source_t *ytm = make("browser_source", "YT Music"); // on Track 1 only: not on YouTube's Track 3
	panel_read();
	bool none = debug_report(true) && strstr(split_line(), "none") && in_report("\"split\": {\"fader\": \"\", \"ticked\": false");
	result(none && report_json_ok, "report 1 no split: says so", "line \"%s\", JSON %s", split_line(), report_json_ok ? "valid" : "INVALID");

	setup_split(spotify, ytm, 3);
	bool on = debug_report(true);
	const char *line = split_line();
	result(on && report_json_ok && strstr(line, "Music") && strstr(line, ", on") && strstr(line, "Twitch: Spotify") && strstr(line, "YouTube: YT Music") && strstr(line, "Track 3") &&
		       strstr(line, "YouTube source isn't on Track 3") &&
		       in_report("\"split\": {\"fader\": \"Music\", \"ticked\": true, \"on\": true, \"why\": \"on\", \"twitch_source\": \"Spotify\", \"youtube_source\": \"YT Music\", \"youtube_track\": 3") &&
		       in_report("\"youtube-source-not-on-track\""),
	       "report 2 on: fader, both sources, the track, the warnings", "line \"%s\", JSON %s", line, report_json_ok ? "valid" : "INVALID");

	bool off_names = debug_report(false);
	result(off_names && report_json_ok && !in_report("Spotify") && !in_report("YT Music") && !in_report("Music") && strstr(split_line(), "Fader 3") && in_report("\"twitch_source\": \"Source ") &&
		       in_report("\"youtube_source\": \"Source "),
	       "report 3 names off: the split's names are aliases too", "line \"%s\"; Spotify %d, YT Music %d, Music %d", split_line(), in_report("Spotify"), in_report("YT Music"), in_report("Music"));

	set_account("free", "twitch,youtube");
	panel_read();
	debug_report(true);
	line = split_line();
	result(report_json_ok && strstr(line, "off (needs Pro or Studio)") && in_report("\"on\": false, \"why\": \"plan\"") && in_report("YT Music (Music's YouTube source, until it's on)") &&
		       in_report("\"state\": \"parked\""),
	       "report 4 downgraded: off, why, and the YouTube source parked", "line \"%s\"", line);
	set_account("pro", "twitch");
	debug_report(true);
	result(strstr(split_line(), "off (YouTube isn't connected)") && in_report("\"why\": \"no youtube\""), "report 5 YouTube not connected: off, and why", "line \"%s\"", split_line());
	set_account("pro", "twitch,youtube");
	place_value(ytm, "x:rest");
	debug_report(true);
	result(strstr(split_line(), "off (no YouTube source picked)") && in_report("\"youtube_source\": \"\""), "report 6 a missing source: off, and why", "line \"%s\"", split_line());
	drop(spotify);
	drop(ytm);
}

static void scenario_quality(void)
{
	// As remembered from the hub's quality message: a split is allowed with 2 faders at most.
	if (!start_as("split-quality", "pro", "twitch,youtube", 4, ",\"account_split_max_faders\":2"))
		return;
	obs_source_t *spotify = make("wasapi_process_output_capture", "Spotify");
	obs_source_t *ytm = make("browser_source", "YT Music");
	obs_source_set_audio_mixers(ytm, 4);
	setup_split(spotify, ytm, 3);
	const char *why = "Too many faders for two sources at this audio quality (max 2 with a split).";
	result(checkbox_on(2) && !strcmp(where(ytm), "Music||parked|youtube") && !strcmp(where(spotify), "Music|Music|ok|twitch") && strstr(split_string("info"), why) && !strcmp(tag(ytm), "youtube"),
	       "quality 1 3 faders, max 2: off, picks kept, says why", "YT Music %s, Spotify %s; \"%s\"", where(ytm), where(spotify), split_string("info"));
	debug_report(true);
	result(strstr(split_line(), "off (too many faders for two sources at this audio quality: max 2 with a split)") && in_report("\"why\": \"quality\"") && in_report("\"split_max_faders\": 2"),
	       "quality 2 the debug report says why", "line \"%s\"", split_line());
	// Down to 2 faders: on.
	configure("Voice,Music", true);
	panel_read();
	result(!strcmp(where(ytm), "Music|Music|ok|youtube") && !strstr(split_string("info"), "Too many faders"), "quality 3 2 faders: on", "YT Music %s; \"%s\"", where(ytm), split_string("info"));
	drop(spotify);
	drop(ytm);
}

int main(int argc, char **argv)
{
	const char *which = argc > 1 ? argv[1] : "";
	if (!strcmp(which, "window"))
		scenario_window();
	else if (!strcmp(which, "free"))
		scenario_free();
	else if (!strcmp(which, "noyoutube"))
		scenario_noyoutube();
	else if (!strcmp(which, "onlytwo"))
		scenario_onlytwo();
	else if (!strcmp(which, "roundtrip"))
		scenario_roundtrip();
	else if (!strcmp(which, "reload"))
		scenario_reload();
	else if (!strcmp(which, "downgrade"))
		scenario_downgrade();
	else if (!strcmp(which, "counts"))
		scenario_counts();
	else if (!strcmp(which, "report"))
		scenario_report();
	else if (!strcmp(which, "quality"))
		scenario_quality();
	else {
		fprintf(stderr, "usage: %s window|free|noyoutube|onlytwo|roundtrip|reload|downgrade|counts|report|quality\n", argv[0]);
		return 2;
	}
	if (!settings_source) {
		result(false, "start", "the plugin didn't load");
	}
	return finish();
}
