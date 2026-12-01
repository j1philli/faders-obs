/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Tools → Faders' window model for the headless tests: the snapshot it reads (faders_panel, JSON:
// src/panel.h) and the changes it makes (faders_panel_move, _set_split, _set), read the way the
// window lays them out. A source's lane is the fader it is listed under, or -1 for Everything
// else. Self-contained (each test host has its own result/call), so any test can include it.
#pragma once
#include <obs.h>
#include <callback/calldata.h>
#include <callback/proc.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

// A new snapshot (release it), or an empty object when the plugin has none.
static inline obs_data_t *panel(void)
{
	calldata_t cd = {0};
	obs_data_t *d = NULL;
	if (proc_handler_call(obs_get_proc_handler(), "faders_panel", &cd) && calldata_string(&cd, "json"))
		d = obs_data_create_from_json(calldata_string(&cd, "json"));
	else
		fprintf(stderr, "proc faders_panel is missing\n");
	calldata_free(&cd);
	return d ? d : obs_data_create();
}

// The source called `name` in a snapshot (a new reference), or NULL.
static inline obs_data_t *source_in(obs_data_t *p, const char *name)
{
	obs_data_array_t *arr = obs_data_get_array(p, "sources");
	obs_data_t *found = NULL;
	for (size_t i = 0; arr && i < obs_data_array_count(arr) && !found; i++) {
		obs_data_t *s = obs_data_array_item(arr, i);
		if (!strcmp(obs_data_get_string(s, "name"), name))
			found = s;
		else
			obs_data_release(s);
	}
	obs_data_array_release(arr);
	return found;
}
static inline size_t count_of(obs_data_t *p, const char *key)
{
	obs_data_array_t *arr = obs_data_get_array(p, key);
	size_t n = arr ? obs_data_array_count(arr) : 0;
	obs_data_array_release(arr);
	return n;
}

// ── The window as last read (panel_read), for the helpers below ─────────────────────────
static obs_data_t *panel_now;
static char *panel_json; // its JSON text

static inline const char *panel_read(void)
{
	obs_data_release(panel_now);
	panel_now = panel();
	bfree(panel_json);
	panel_json = bstrdup(obs_data_get_json(panel_now));
	return panel_json;
}

// A fader's index in the window's list (exact name), or -1.
static inline int panel_fader(const char *fader)
{
	obs_data_array_t *arr = obs_data_get_array(panel_now, "faders");
	int found = -1;
	for (size_t i = 0; arr && i < obs_data_array_count(arr) && found < 0; i++) {
		obs_data_t *f = obs_data_array_item(arr, i);
		if (!strcmp(obs_data_get_string(f, "name"), fader))
			found = (int)i;
		obs_data_release(f);
	}
	obs_data_array_release(arr);
	return found;
}
static inline bool panel_locked(const char *fader)
{
	obs_data_array_t *arr = obs_data_get_array(panel_now, "faders");
	int i = panel_fader(fader);
	obs_data_t *f = arr && i >= 0 ? obs_data_array_item(arr, (size_t)i) : NULL;
	bool locked = f && obs_data_get_bool(f, "locked");
	obs_data_release(f);
	obs_data_array_release(arr);
	return locked;
}

// Calls fn for each listed source; stops when it returns false.
static inline void panel_each(bool (*fn)(obs_data_t *s, void *param), void *param)
{
	obs_data_array_t *arr = obs_data_get_array(panel_now, "sources");
	bool go = true;
	for (size_t i = 0; arr && i < obs_data_array_count(arr) && go; i++) {
		obs_data_t *s = obs_data_array_item(arr, i);
		go = fn(s, param);
		obs_data_release(s);
	}
	obs_data_array_release(arr);
}

// A listed source by uuid (a new reference), or NULL; *times: how often it is listed.
struct panel_find {
	const char *uuid;
	obs_data_t *found;
	int times;
};
static inline bool panel_find_cb(obs_data_t *s, void *param)
{
	struct panel_find *f = param;
	if (strcmp(obs_data_get_string(s, "uuid"), f->uuid) != 0)
		return true;
	if (!f->found) {
		obs_data_addref(s);
		f->found = s;
	}
	f->times++;
	return true;
}
static inline obs_data_t *panel_source(obs_source_t *src, int *times)
{
	struct panel_find f = {src ? obs_source_get_uuid(src) : "", NULL, 0};
	panel_each(panel_find_cb, &f);
	if (times)
		*times = f.times;
	return f.found;
}
// Where the window lists a source: its lane (-1: Everything else), or -2 when it isn't listed.
static inline int panel_lane_of(obs_source_t *src)
{
	obs_data_t *s = panel_source(src, NULL);
	int lane = s ? (int)obs_data_get_int(s, "lane") : -2;
	obs_data_release(s);
	return lane;
}
// Its state ("new", "rest", "ok", "locked", "deleted", "unmixed"…), or "(not listed)".
static inline const char *panel_state_of(obs_source_t *src)
{
	static char bufs[8][32];
	static int next;
	char *out = bufs[next++ % 8];
	obs_data_t *s = panel_source(src, NULL);
	snprintf(out, sizeof(bufs[0]), "%s", s ? obs_data_get_string(s, "state") : "(not listed)");
	obs_data_release(s);
	return out;
}
// The fader a source is listed under, by name ("" for Everything else, "(not listed)").
static inline const char *panel_fader_of(obs_source_t *src)
{
	static char bufs[8][128];
	static int next;
	char *out = bufs[next++ % 8];
	int lane = panel_lane_of(src);
	snprintf(out, sizeof(bufs[0]), "%s", lane == -2 ? "(not listed)" : "");
	obs_data_array_t *arr = lane >= 0 ? obs_data_get_array(panel_now, "faders") : NULL;
	obs_data_t *f = arr && (size_t)lane < obs_data_array_count(arr) ? obs_data_array_item(arr, (size_t)lane) : NULL;
	if (f)
		snprintf(out, sizeof(bufs[0]), "%s", obs_data_get_string(f, "name"));
	obs_data_release(f);
	obs_data_array_release(arr);
	return out;
}

// The names listed in one lane (a fader's, or -1: Everything else), "|"-joined, in order.
struct panel_names {
	int lane;
	const char *state; // only sources in this state (NULL: any)
	char *out;
	size_t size;
	int n;
};
static inline bool panel_names_cb(obs_data_t *s, void *param)
{
	struct panel_names *p = param;
	if (obs_data_get_int(s, "lane") != p->lane || (p->state && strcmp(obs_data_get_string(s, "state"), p->state) != 0))
		return true;
	size_t len = strlen(p->out);
	snprintf(p->out + len, p->size - len, "%s%s", p->n++ ? "|" : "", obs_data_get_string(s, "name"));
	return true;
}
static inline const char *panel_lane_names(int lane)
{
	static char bufs[4][16384];
	static int next;
	char *out = bufs[next++ % 4];
	out[0] = 0;
	struct panel_names p = {lane, NULL, out, sizeof(bufs[0]), 0};
	panel_each(panel_names_cb, &p);
	return out;
}
// A fader's sources as listed ("" when it has none, or there's no such fader).
static inline const char *panel_lane(const char *fader)
{
	int i = panel_fader(fader);
	return i >= 0 ? panel_lane_names(i) : "";
}
static inline const char *panel_rest(void)
{
	return panel_lane_names(-1);
}
static inline bool panel_has(const char *joined, const char *name)
{
	size_t n = strlen(name);
	for (const char *p = joined; (p = strstr(p, name)); p++)
		if ((p == joined || p[-1] == '|') && (p[n] == 0 || p[n] == '|'))
			return true;
	return false;
}
// Whether `name` is listed under `fader` / in Everything else.
static inline bool panel_in_lane(const char *fader, const char *name)
{
	return panel_fader(fader) >= 0 && panel_has(panel_lane(fader), name);
}
static inline bool panel_in_rest(const char *name)
{
	return panel_has(panel_rest(), name);
}

// How many sources the window lists in this state / under any fader.
struct panel_count {
	const char *state;
	int n;
};
static inline bool panel_count_cb(obs_data_t *s, void *param)
{
	struct panel_count *c = param;
	c->n += c->state ? !strcmp(obs_data_get_string(s, "state"), c->state) : obs_data_get_int(s, "lane") >= 0;
	return true;
}
static inline int panel_count_state(const char *state)
{
	struct panel_count c = {state, 0};
	panel_each(panel_count_cb, &c);
	return c.n;
}
static inline int panel_on_faders(void)
{
	struct panel_count c = {NULL, 0};
	panel_each(panel_count_cb, &c);
	return c.n;
}

// ── Changes, as the window makes them ───────────────────────────────────────────────────
// The last refusal's words for the window ("" after a move that went through).
static char panel_error[512];

// A move by uuid (placement.h values: "f:<fader>", "x:rest", "x:new", "x:keep", and "tw:"/"yt:"
// <fader> for the split fader); whether it went through.
static inline bool panel_move_uuid(const char *uuid, const char *value)
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "uuid", uuid);
	calldata_set_string(&cd, "value", value);
	bool ok = proc_handler_call(obs_get_proc_handler(), "faders_panel_move", &cd) && calldata_bool(&cd, "ok");
	snprintf(panel_error, sizeof(panel_error), "%s", calldata_string(&cd, "error") ? calldata_string(&cd, "error") : "");
	calldata_free(&cd);
	return ok;
}
static inline bool panel_move(obs_source_t *s, const char *value)
{
	return panel_move_uuid(s ? obs_source_get_uuid(s) : "no-such-uuid", value);
}
// Move a source to a fader by name ("f:<fader>"; the fader may be called anything).
static inline bool panel_move_to(obs_source_t *s, const char *fader)
{
	char value[256];
	snprintf(value, sizeof(value), "f:%s", fader);
	return panel_move(s, value);
}
// "Two sources: one per platform" on or off.
static inline bool panel_set_split(const char *fader, bool on)
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "fader", fader);
	calldata_set_bool(&cd, "on", on);
	bool ok = proc_handler_call(obs_get_proc_handler(), "faders_panel_set_split", &cd) && calldata_bool(&cd, "ok");
	snprintf(panel_error, sizeof(panel_error), "%s", calldata_string(&cd, "error") ? calldata_string(&cd, "error") : "");
	calldata_free(&cd);
	return ok;
}
// what: "key", "enabled", "only_live" ("true"/"false"), "youtube_track" ("0"-"6").
static inline bool panel_set(const char *what, const char *value)
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "what", what);
	calldata_set_string(&cd, "value", value);
	bool ok = proc_handler_call(obs_get_proc_handler(), "faders_panel_set", &cd);
	calldata_free(&cd);
	return ok;
}
// How often the window has been told to read the model again (it coalesces).
static inline long panel_changes(void)
{
	calldata_t cd = {0};
	long n = proc_handler_call(obs_get_proc_handler(), "faders_panel_changes", &cd) ? (long)calldata_int(&cd, "n") : -1;
	calldata_free(&cd);
	return n;
}

// ── A UI thread for hosts that have none ────────────────────────────────────────────────
// The faders_panel* procedures run on OBS's UI thread. This handler makes the calling thread
// that thread: a task queued from it runs at once; one from another thread waits for
// panel_pump_ui.
static pthread_t panel_ui;
static pthread_mutex_t panel_ui_mu = PTHREAD_MUTEX_INITIALIZER;
static struct {
	obs_task_t task;
	void *param;
} panel_ui_queue[256];
static int panel_ui_queued;
static inline void panel_ui_task(obs_task_t task, void *param, bool wait)
{
	(void)wait;
	if (pthread_equal(pthread_self(), panel_ui)) {
		task(param);
		return;
	}
	pthread_mutex_lock(&panel_ui_mu);
	if (panel_ui_queued < (int)(sizeof(panel_ui_queue) / sizeof(*panel_ui_queue))) {
		panel_ui_queue[panel_ui_queued].task = task;
		panel_ui_queue[panel_ui_queued++].param = param;
	}
	pthread_mutex_unlock(&panel_ui_mu);
}
static inline void panel_install_ui(void)
{
	panel_ui = pthread_self();
	obs_set_ui_task_handler(panel_ui_task);
}
static inline void panel_pump_ui(void)
{
	for (;;) {
		pthread_mutex_lock(&panel_ui_mu);
		if (!panel_ui_queued) {
			pthread_mutex_unlock(&panel_ui_mu);
			return;
		}
		obs_task_t task = panel_ui_queue[0].task;
		void *param = panel_ui_queue[0].param;
		memmove(panel_ui_queue, panel_ui_queue + 1, sizeof(panel_ui_queue[0]) * (size_t)--panel_ui_queued);
		pthread_mutex_unlock(&panel_ui_mu);
		task(param);
	}
}
