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
// Included in plugin-main.c to keep the private dialog and lifecycle state local.
// ── Scripting / automation procedures (also used by the headless tests) ─────────────────
// faders_configure(server, key, faders, only_live): faders = comma list ("Voice,Game,Music").
// faders_assign(source, fader → ok, error): fader name, "" = Everything else. Checked like a pick.
// faders_place(source, value → ok, error): a placement value (placement.h): "f:<fader>", "x:rest".
// faders_placement(source → saved, effective, state, platform): saved = "rest" / the fader's
//   name; effective = the fader it plays on ("" = Everything else); state = "rest", "ok",
//   "locked", "deleted", "dropped", "track" (in a track's box), or on the split fader "parked" (its YouTube source while
//   the split is off) or "extra" (anything else saved on it); platform = "twitch", "youtube", "".
// faders_place also takes "tw:<fader>" / "yt:<fader>": the split fader's Twitch / YouTube source.
// faders_watch_stream_track(track) · faders_status(out status) · faders_mixer_stats(out json)

static void proc_watch_stream_track(void *data, calldata_t *cd)
{
	UNUSED_PARAMETER(data);
	forced_stream_track = (int)calldata_int(cd, "track");
	pthread_mutex_lock(&uplink_mu);
	fdr_uplink_watch_stream_track(uplink, forced_stream_track);
	fdr_mixer_set_stream_track(mixer, forced_stream_track);
	pthread_mutex_unlock(&uplink_mu);
}

static void proc_configure(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	obs_data_t *s = obs_data_create();
	obs_data_set_bool(s, "enabled", true);
	obs_data_set_string(s, "server", calldata_string(cd, "server"));
	obs_data_set_string(s, "key", calldata_string(cd, "key"));
	obs_data_set_bool(s, "only_live", calldata_bool(cd, "only_live"));
	// "Voice,Game,Music,Discord"
	char list[512];
	snprintf(list, sizeof(list), "%s", calldata_string(cd, "faders") ? calldata_string(cd, "faders") : "");
	const char *names[FDR_MAX_FADERS];
	int n = 0;
	for (char *tok = strtok(list, ","); tok && n < FDR_MAX_FADERS; tok = strtok(NULL, ","))
		names[n++] = tok;
	obs_data_array_t *arr = names_array(names, n);
	obs_data_set_array(s, S_FADERS, arr);
	obs_data_array_release(arr);
	obs_source_update(settings_source, s);
	obs_data_release(s);
}

static void place_proc(calldata_t *cd, const char *value)
{
	obs_source_t *src = obs_get_source_by_name(calldata_string(cd, "source"));
	obs_data_t *settings = obs_source_get_settings(settings_source);
	struct dstr error = {0};
	fdr_place_begin(); // one batch (mixer.h)
	bool ok = place_source(NULL, settings, src, value, &error);
	place_end();
	calldata_set_bool(cd, "ok", ok);
	calldata_set_string(cd, "error", error.array ? error.array : "");
	dstr_free(&error);
	obs_data_release(settings);
	obs_source_release(src);
}

static void proc_assign_ui(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	const char *fader = calldata_string(cd, "fader");
	char value[FDR_STEM_NAME_MAX * 2] = "";
	if (fader && !*fader)
		fdr_value_encode(FDR_VALUE_REST, NULL, value, sizeof(value));
	else if (fader)
		fdr_value_encode(FDR_VALUE_FADER, fader, value, sizeof(value));
	place_proc(cd, value);
}

static void proc_place_ui(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	place_proc(cd, calldata_string(cd, "value"));
}

static void proc_placement(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	obs_source_t *src = obs_get_source_by_name(calldata_string(cd, "source"));
	obs_data_t *settings = obs_source_get_settings(settings_source);
	struct fader_set f;
	current_faders(settings, &f);
	enum fdr_saved saved = FDR_SAVED_REST;
	enum fdr_state state = FDR_STATE_REST;
	char name[FDR_STEM_NAME_MAX] = "";
	int idx = src ? effective_placement(&f, src, &saved, name, &state) : -1;
	// On the split fader: the YouTube source while it's off ("parked") and anything else saved on
	// it ("extra") play in Everything else (split.h).
	const char *state_name = fdr_state_name(state);
	if (src && state == FDR_STATE_ON_FADER) {
		struct split_view v;
		split_view_get(settings, &v);
		enum fdr_split_role role = split_role_of(&v, src);
		if (role == FDR_SPLIT_ROLE_PARKED || role == FDR_SPLIT_ROLE_EXTRA) {
			idx = -1;
			state_name = fdr_split_role_name(role);
		}
		split_view_free(&v);
	}
	calldata_set_string(cd, "saved", saved == FDR_SAVED_REST ? "rest" : name);
	calldata_set_string(cd, "effective", idx >= 0 ? f.names[idx] : "");
	calldata_set_string(cd, "state", state_name);
	calldata_set_string(cd, "platform", src ? fdr_platform_name(platform_of(src)) : "");
	obs_data_release(settings);
	obs_source_release(src);
}

// Headless tests have no frontend: deliver one of its events the way OBS would.
static void proc_frontend_event(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	on_frontend_event((enum obs_frontend_event)calldata_int(cd, "event"), NULL);
}

static void proc_window_opens(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	calldata_set_int(cd, "n", os_atomic_load_long(&window_opens));
}

// ── Tools → Faders' window, for scripts and the headless tests (panel.h) ──────────────────
static void proc_panel_ui(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	char *json = fdr_panel_snapshot();
	calldata_set_string(cd, "json", json);
	bfree(json);
}
static void proc_panel_move_ui(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	char error[512];
	char *undo = NULL;
	calldata_set_bool(cd, "ok", fdr_panel_move(calldata_string(cd, "uuid"), calldata_string(cd, "value"), error, sizeof(error), &undo));
	calldata_set_string(cd, "error", error);
	calldata_set_string(cd, "undo", undo ? undo : "");
	bfree(undo);
}
static void proc_panel_clear_ui(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	char error[512];
	char *undo = NULL;
	calldata_set_bool(cd, "ok", fdr_panel_clear(calldata_string(cd, "fader"), error, sizeof(error), &undo));
	calldata_set_string(cd, "error", error);
	calldata_set_string(cd, "undo", undo ? undo : "");
	bfree(undo);
}
static void proc_panel_restore_ui(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	char error[512];
	calldata_set_bool(cd, "ok", fdr_panel_restore(calldata_string(cd, "undo"), error, sizeof(error)));
	calldata_set_string(cd, "error", error);
}
static void proc_panel_set_faders_ui(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	char error[512];
	char *list = bstrdup(calldata_string(cd, "names") ? calldata_string(cd, "names") : "");
	const char *names[FDR_MAX_FADERS + 1];
	int n = 0;
	// "\n"-joined; strsep isn't on Windows.
	for (char *line = list; *list && n <= FDR_MAX_FADERS;) {
		char *nl = strchr(line, '\n');
		names[n++] = line;
		if (!nl)
			break;
		*nl = 0;
		line = nl + 1;
	}
	calldata_set_bool(cd, "ok", fdr_panel_set_faders(names, n, error, sizeof(error)));
	calldata_set_string(cd, "error", error);
	bfree(list);
}
static void proc_panel_set_split_ui(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	char error[512];
	calldata_set_bool(cd, "ok", fdr_panel_set_split(calldata_string(cd, "fader"), calldata_bool(cd, "on"), error, sizeof(error)));
	calldata_set_string(cd, "error", error);
}
// what: "key", "enabled", "only_live" ("true"/"false"), "youtube_track" (0-6).
static void proc_panel_set_ui(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	const char *what = calldata_string(cd, "what"), *value = calldata_string(cd, "value");
	if (!what || !value)
		return;
	if (!strcmp(what, "key"))
		fdr_panel_set_key(value);
	else if (!strcmp(what, "enabled"))
		fdr_panel_set_enabled(!strcmp(value, "true"));
	else if (!strcmp(what, "only_live"))
		fdr_panel_set_only_live(!strcmp(value, "true"));
	else if (!strcmp(what, "youtube_track"))
		fdr_panel_set_youtube_track(atoi(value));
}
// The window's model lives on OBS's UI thread; a script may call these from any thread, so they
// run there (straight away when already on it, else queued and waited for).
struct ui_call {
	void (*fn)(void *, calldata_t *);
	calldata_t *cd;
};
static void run_ui_call(void *param)
{
	struct ui_call *c = param;
	c->fn(NULL, c->cd);
}
static void on_ui(void (*fn)(void *, calldata_t *), calldata_t *cd)
{
	struct ui_call c = {fn, cd};
	obs_queue_task(OBS_TASK_UI, run_ui_call, &c, true);
}
#define UI_PROC(name)                                    \
	static void name(void *unused, calldata_t *cd)   \
	{                                                \
		UNUSED_PARAMETER(unused);                \
		on_ui(name##_ui, cd);                    \
	}
UI_PROC(proc_panel)
UI_PROC(proc_panel_move)
UI_PROC(proc_panel_clear)
UI_PROC(proc_panel_restore)
UI_PROC(proc_panel_set_faders)
UI_PROC(proc_panel_set_split)
UI_PROC(proc_panel_set)
// Scripts place from any thread: on the UI thread, like the window (the placement clock is its).
UI_PROC(proc_assign)
UI_PROC(proc_place)

// Meters, for the headless tests: faders_panel_levels(out json {running, levels: [{peak}]}),
// faders_panel_watch(in "\n"-joined uuids), faders_panel_source_levels(out json {sources: [{uuid,
// peak}]}), and faders_test_hold_lock(in ms): another thread holds the plugin's lock that long.
static void proc_panel_levels_ui(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	float lv[FDR_MAX_STEMS];
	bool running;
	int n = fdr_panel_levels(lv, FDR_MAX_STEMS, &running);
	struct dstr json = {0};
	dstr_printf(&json, "{\"running\":%s,\"levels\":[", running ? "true" : "false");
	for (int i = 0; i < n; i++)
		dstr_catf(&json, "%s{\"peak\":%.6f}", i ? "," : "", lv[i]);
	dstr_cat(&json, "]}");
	calldata_set_string(cd, "json", json.array);
	dstr_free(&json);
}
static void proc_panel_watch_ui(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	char *list = bstrdup(calldata_string(cd, "uuids") ? calldata_string(cd, "uuids") : "");
	const char *uuids[FDR_MAX_AUDIO_SOURCES];
	int n = 0;
	for (char *line = list; *list && n < FDR_MAX_AUDIO_SOURCES;) {
		char *nl = strchr(line, '\n');
		uuids[n++] = line;
		if (!nl)
			break;
		*nl = 0;
		line = nl + 1;
	}
	fdr_panel_watch(uuids, n);
	bfree(list);
}
static void proc_panel_source_levels_ui(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	const char *uuids[FDR_MAX_AUDIO_SOURCES];
	float peaks[FDR_MAX_AUDIO_SOURCES];
	int n = fdr_panel_source_levels(uuids, peaks, FDR_MAX_AUDIO_SOURCES);
	struct dstr json = {0};
	dstr_copy(&json, "{\"sources\":[");
	for (int i = 0; i < n; i++)
		dstr_catf(&json, "%s{\"uuid\":\"%s\",\"peak\":%.6f}", i ? "," : "", uuids[i], peaks[i]);
	dstr_cat(&json, "]}");
	calldata_set_string(cd, "json", json.array);
	dstr_free(&json);
}
UI_PROC(proc_panel_levels)
UI_PROC(proc_panel_watch)
UI_PROC(proc_panel_source_levels)

static void *hold_lock_thread(void *param)
{
	long ms = (long)(intptr_t)param;
	pthread_mutex_lock(&uplink_mu);
	os_sleep_ms((uint32_t)ms);
	pthread_mutex_unlock(&uplink_mu);
	return NULL;
}
static void proc_test_hold_lock(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	pthread_t t;
	if (pthread_create(&t, NULL, hold_lock_thread, (void *)(intptr_t)calldata_int(cd, "ms")) == 0)
		pthread_detach(t);
}

static void proc_panel_changes(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	calldata_set_int(cd, "n", os_atomic_load_long(&panel_changes));
}

static void proc_status(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	struct dstr text = {0};
	status_text(&text);
	calldata_set_string(cd, "status", text.array);
	dstr_free(&text);
}

static void proc_mixer_stats(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	struct dstr json = {0};
	pthread_mutex_lock(&uplink_mu);
	fdr_mixer_stats_json(mixer, &json);
	pthread_mutex_unlock(&uplink_mu);
	calldata_set_string(cd, "json", json.array);
	dstr_free(&json);
}

static void proc_split_stats(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	struct dstr json = {0};
	pthread_mutex_lock(&uplink_mu);
	fdr_splitmix_stats_json(fdr_mixer_split(mixer), &json);
	pthread_mutex_unlock(&uplink_mu);
	calldata_set_string(cd, "json", json.array);
	dstr_free(&json);
}

static void proc_transition_duration(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	forced_transition_ms = (int)calldata_int(cd, "ms");
	pthread_mutex_lock(&uplink_mu);
	fdr_mixer_set_transition_duration(mixer, forced_transition_ms);
	pthread_mutex_unlock(&uplink_mu);
}

static void proc_rebuild(void *unused, calldata_t *cd)
{
	UNUSED_PARAMETER(unused);
	UNUSED_PARAMETER(cd);
	pthread_mutex_lock(&uplink_mu);
	fdr_mixer_rebuild(mixer);
	pthread_mutex_unlock(&uplink_mu);
}
