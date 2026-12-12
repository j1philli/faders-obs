/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// A headless host for one test process (real libobs, the real plugin, no hub): stand-in source
// kinds, PASS/FAIL lines, OBS's UI task queue, and a fresh config folder per run. Include once.
#pragma once
#include <obs.h>
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>
#include <util/dstr.h>
#include <callback/calldata.h>
#include <callback/proc.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "test-process.h"
#include "panel-model.h"

// ── Stand-ins for OBS's source kinds (only the id and the flags matter to the plugin) ─────
static const char *stub_name(void *u) { return "Stand-in"; }
static void *stub_create(obs_data_t *settings, obs_source_t *source) { return bzalloc(1); }
static void stub_destroy(void *data) { bfree(data); }
#define KIND(kind_id, flags) {.id = kind_id, .type = OBS_SOURCE_TYPE_INPUT, .output_flags = (flags), .get_name = stub_name, .create = stub_create, .destroy = stub_destroy}
static struct obs_source_info kinds[] = {
	// Device captures can't be duplicated in OBS (Paste makes a reference).
	KIND("wasapi_input_capture", OBS_SOURCE_AUDIO | OBS_SOURCE_DO_NOT_DUPLICATE),
	KIND("coreaudio_input_capture", OBS_SOURCE_AUDIO | OBS_SOURCE_DO_NOT_DUPLICATE),
	KIND("wasapi_output_capture", OBS_SOURCE_AUDIO | OBS_SOURCE_DO_NOT_DUPLICATE),
	KIND("wasapi_process_output_capture", OBS_SOURCE_AUDIO),
	KIND("browser_source", OBS_SOURCE_AUDIO),
	KIND("ffmpeg_source", OBS_SOURCE_AUDIO),
	KIND("game_capture", OBS_SOURCE_AUDIO),
	KIND("window_capture", OBS_SOURCE_AUDIO),
};

// ── Harness ─────────────────────────────────────────────────────────────────────────────
static int fails;
static void result(bool ok, const char *name, const char *fmt, ...)
{
	char detail[8192];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(detail, sizeof(detail), fmt, ap);
	va_end(ap);
	printf("%s  %-60s %s\n", ok ? "PASS" : "FAIL", name, detail);
	fflush(stdout);
	if (!ok)
		fails++;
}

// Whether the plugin has this procedure (a missing one fails the check that needs it).
static bool call(const char *proc, calldata_t *cd)
{
	bool ok = proc_handler_call(obs_get_proc_handler(), proc, cd);
	if (!ok)
		fprintf(stderr, "proc %s is missing\n", proc);
	return ok;
}

// OBS's UI task handler as the app has it: a task queued from the UI thread (this main thread)
// runs at once; one from another thread waits for pump_ui.
static pthread_t ui_thread;
static pthread_mutex_t ui_mu = PTHREAD_MUTEX_INITIALIZER;
static struct queued_ui_task {
	obs_task_t task;
	void *param;
} ui_queue[1024];
static int ui_queued;
static void ui_task_handler(obs_task_t task, void *param, bool wait)
{
	if (pthread_equal(pthread_self(), ui_thread)) {
		task(param);
		return;
	}
	pthread_mutex_lock(&ui_mu);
	if (ui_queued < (int)(sizeof(ui_queue) / sizeof(*ui_queue)))
		ui_queue[ui_queued++] = (struct queued_ui_task){task, param};
	pthread_mutex_unlock(&ui_mu);
	(void)wait;
}
static void pump_ui(void)
{
	for (;;) {
		pthread_mutex_lock(&ui_mu);
		if (!ui_queued) {
			pthread_mutex_unlock(&ui_mu);
			return;
		}
		struct queued_ui_task t = ui_queue[0];
		memmove(ui_queue, ui_queue + 1, sizeof(ui_queue[0]) * (size_t)--ui_queued);
		pthread_mutex_unlock(&ui_mu);
		t.task(t.param);
	}
}
// Run the UI thread for `ms` (the plugin's graphics-tick work reaches it as queued tasks).
static void pump_for(int ms)
{
	uint64_t end = os_gettime_ns() + (uint64_t)ms * 1000000ULL;
	while (os_gettime_ns() < end) {
		pump_ui();
		os_sleep_ms(10);
	}
	pump_ui();
}

static char config_dir[512];
static obs_source_t *settings_source; // the plugin's private settings holder (what the window edits)

static bool find_settings(void *param, obs_source_t *s)
{
	if (strcmp(obs_source_get_id(s), "faders_uplink") != 0)
		return true;
	*(obs_source_t **)param = obs_source_get_ref(s);
	return false;
}

static char settings_path[600];
// The plugin's settings.json as written now ("" if there is none).
static const char *settings_file(void)
{
	static char *text;
	bfree(text);
	text = os_quick_read_utf8_file(settings_path);
	return text ? text : "";
}

static void configure(const char *faders, bool run)
{
	calldata_t cd = {0};
	// Nothing listens there: with run set the uplink keeps retrying and the mixer runs.
	calldata_set_string(&cd, "server", "ws://127.0.0.1:9/ingest/placement");
	calldata_set_string(&cd, "key", "fdr_test_placementFAKEKEY");
	calldata_set_string(&cd, "faders", faders);
	calldata_set_bool(&cd, "only_live", !run);
	call("faders_configure", &cd);
	calldata_free(&cd);
	calldata_t wc = {0};
	calldata_set_int(&wc, "track", 1);
	call("faders_watch_stream_track", &wc);
	calldata_free(&wc);
}

// Start libobs with a fresh config folder (or `settings_json` already saved as the plugin's
// settings, as an earlier version left them) and load the plugin.
static bool start(const char *name, const char *settings_json)
{
	const char *tmp = getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
	snprintf(config_dir, sizeof(config_dir), "%s/faders-%s-%d-%llu", tmp, name, test_process_id(), (unsigned long long)os_gettime_ns());
	// obs_startup's folder is the modules' config folder: the plugin keeps faders/settings.json there.
	snprintf(settings_path, sizeof(settings_path), "%s/faders/settings.json", config_dir);
	if (settings_json) {
		char dir[600];
		snprintf(dir, sizeof(dir), "%s/faders", config_dir);
		os_mkdirs(dir);
		os_quick_write_utf8_file(settings_path, settings_json, strlen(settings_json), false);
	}
	ui_thread = pthread_self();
	if (!obs_startup("en-US", config_dir, NULL)) {
		fprintf(stderr, "obs_startup failed\n");
		return false;
	}
	struct obs_video_info ovi = {
		.graphics_module = FADERS_GRAPHICS_MODULE, .fps_num = 30, .fps_den = 1,
		.base_width = 320, .base_height = 180, .output_width = 320, .output_height = 180,
		.output_format = VIDEO_FORMAT_NV12, .colorspace = VIDEO_CS_709, .range = VIDEO_RANGE_PARTIAL,
		.scale_type = OBS_SCALE_BICUBIC, .gpu_conversion = true,
	};
	obs_set_ui_task_handler(ui_task_handler);
	struct obs_audio_info ai = {.samples_per_sec = 48000, .speakers = SPEAKERS_STEREO};
	if (obs_reset_video(&ovi) != OBS_VIDEO_SUCCESS || !obs_reset_audio(&ai)) {
		fprintf(stderr, "obs_reset_video/audio failed\n");
		return false;
	}
	for (size_t i = 0; i < sizeof(kinds) / sizeof(*kinds); i++)
		obs_register_source(&kinds[i]);
	obs_module_t *mod = NULL;
	if (obs_open_module(&mod, FADERS_PLUGIN_BIN, FADERS_PLUGIN_DATA) != MODULE_SUCCESS || !obs_init_module(mod)) {
		fprintf(stderr, "failed to load %s\n", FADERS_PLUGIN_BIN);
		return false;
	}
	obs_enum_all_sources(find_settings, &settings_source);
	return settings_source != NULL;
}

static int finish(void)
{
	pump_ui();
	printf("%s\n", fails ? "FAILED" : "ALL PASSED");
	fflush(stdout);
	// Like the other hosts, skip teardown races: exit straight away with the result.
	_exit(fails ? 1 : 0);
}

static obs_source_t *make(const char *kind, const char *name)
{
	obs_data_t *s = obs_data_create();
	obs_data_set_string(s, "device_id", name);
	obs_source_t *src = obs_source_create(kind, name, s, NULL);
	obs_data_release(s);
	obs_source_set_audio_mixers(src, 1);
	return src;
}
static void drop(obs_source_t *s)
{
	if (!s)
		return;
	obs_source_remove(s);
	obs_source_release(s);
}

// Put a source on a fader the way the plugin stores it ("" = Everything else).
static void place(obs_source_t *s, const char *fader)
{
	obs_data_t *priv = obs_source_get_private_settings(s);
	obs_data_set_string(priv, "faders_fader", fader);
	obs_data_release(priv);
}
// The stored placement: a fader name, "" (placed in Everything else) or "(never placed)" (none saved).
static const char *saved(obs_source_t *s)
{
	static char bufs[8][96];
	static int next;
	char *out = bufs[next++ % 8];
	obs_data_t *priv = obs_source_get_private_settings(s);
	snprintf(out, sizeof(bufs[0]), "%s", obs_data_has_user_value(priv, "faders_fader") ? obs_data_get_string(priv, "faders_fader") : "(never placed)");
	obs_data_release(priv);
	return out;
}


// A test hook that counts something (faders_window_opens, faders_panel_changes…): out int n.
static long count_proc(const char *proc)
{
	calldata_t cd = {0};
	long n = call(proc, &cd) ? (long)calldata_int(&cd, "n") : -1;
	calldata_free(&cd);
	return n;
}
