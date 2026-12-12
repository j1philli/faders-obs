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
// Harness for the test/panel-listing-*.c tests: the sources Tools → Faders lists on each fader,
// headless (the window's model, test/panel-model.h). Real libobs and the real plugin, no hub (the
// model is built from the settings alone, so nothing connects). Sources are silent stand-ins registered under real source ids
// (wasapi_input_capture: an Audio Input Capture, e.g. of a virtual cable; browser_source), so the
// streamer's placements are all that put them anywhere (a source never placed is in Everything else). Each test prints one PASS/FAIL line per case and exits non-zero
// if any fails.
#pragma once
#include <obs.h>
#include <obs-module.h>
#include <util/platform.h>
#include <callback/calldata.h>
#include <callback/proc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "panel-model.h"

static const char *panel_wasapi_name(void *u) { return "Audio Input Capture"; }
static const char *panel_browser_name(void *u) { return "Browser"; }
static void *panel_stub_create(obs_data_t *settings, obs_source_t *source) { return bzalloc(1); }
static void panel_stub_destroy(void *data) { bfree(data); }
static struct obs_source_info panel_wasapi_info = {
	.id = "wasapi_input_capture",
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_AUDIO | OBS_SOURCE_DO_NOT_DUPLICATE,
	.get_name = panel_wasapi_name,
	.create = panel_stub_create,
	.destroy = panel_stub_destroy,
};
// Browser sources have audio, so every one in a scene collection is an audio input to the plugin.
static struct obs_source_info panel_browser_info = {
	.id = "browser_source",
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_AUDIO,
	.get_name = panel_browser_name,
	.create = panel_stub_create,
	.destroy = panel_stub_destroy,
};

static int panel_fails;
static inline void result(bool ok, const char *name, const char *fmt, ...)
{
	char detail[4096];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(detail, sizeof(detail), fmt, ap);
	va_end(ap);
	printf("%s  %-56s %s\n", ok ? "PASS" : "FAIL", name, detail);
	fflush(stdout);
	if (!ok)
		panel_fails++;
}

static inline void call(const char *proc, calldata_t *cd)
{
	if (!proc_handler_call(obs_get_proc_handler(), proc, cd))
		fprintf(stderr, "proc %s failed\n", proc);
}

// An Audio Input Capture (wasapi_input_capture) of a device, e.g. a virtual cable.
static inline obs_source_t *cable(const char *name, const char *device_id)
{
	obs_data_t *s = obs_data_create();
	obs_data_set_string(s, "device_id", device_id);
	obs_source_t *src = obs_source_create("wasapi_input_capture", name, s, NULL);
	obs_data_release(s);
	return src;
}

// Put a source on a fader the way the plugin stores it ("" = Everything else).
static inline void place(obs_source_t *s, const char *fader)
{
	obs_data_t *priv = obs_source_get_private_settings(s);
	obs_data_set_string(priv, "faders_fader", fader);
	obs_data_release(priv);
}
// Where a source is stored as being: a fader name, "" (Everything else) or "(never placed)".
static inline const char *placed(obs_source_t *s)
{
	static char bufs[4][64];
	static int next;
	char *out = bufs[next++ % 4];
	obs_data_t *priv = obs_source_get_private_settings(s);
	snprintf(out, sizeof(bufs[0]), "%s", obs_data_has_user_value(priv, "faders_fader") ? obs_data_get_string(priv, "faders_fader") : "(never placed)");
	obs_data_release(priv);
	return out;
}

// A fader's sources as the window lists them, "|"-joined (test/panel-model.h).
static inline const char *block(const char *fader)
{
	return panel_lane(fader);
}
static inline bool in_block(const char *fader, const char *name)
{
	return panel_in_lane(fader, name);
}
// Everything else's sources as the window lists them, "|"-joined.
static inline const char *everything_else(void)
{
	return panel_rest();
}

static inline bool panel_find_settings(void *param, obs_source_t *s)
{
	if (strcmp(obs_source_get_id(s), "faders_uplink") != 0)
		return true;
	*(obs_source_t **)param = obs_source_get_ref(s);
	return false;
}

// Start libobs, load the plugin with these fader names (offline: only while live) and return its
// private settings source (what the window edits), or NULL on failure.
static inline obs_source_t *panel_start(const char *faders)
{
	char config_dir[512];
	const char *tmp = getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
	snprintf(config_dir, sizeof(config_dir), "%s/faders-panel-listing-%llu", tmp, (unsigned long long)os_gettime_ns());
	if (!obs_startup("en-US", config_dir, NULL)) {
		fprintf(stderr, "obs_startup failed\n");
		return NULL;
	}
	panel_install_ui(); // this thread is OBS's UI thread, where the window's model lives
	struct obs_video_info ovi = {
		.graphics_module = FADERS_GRAPHICS_MODULE, .fps_num = 30, .fps_den = 1,
		.base_width = 320, .base_height = 180, .output_width = 320, .output_height = 180,
		.output_format = VIDEO_FORMAT_NV12, .colorspace = VIDEO_CS_709, .range = VIDEO_RANGE_PARTIAL,
		.scale_type = OBS_SCALE_BICUBIC, .gpu_conversion = true,
	};
	struct obs_audio_info ai = {.samples_per_sec = 48000, .speakers = SPEAKERS_STEREO};
	if (obs_reset_video(&ovi) != OBS_VIDEO_SUCCESS || !obs_reset_audio(&ai)) {
		fprintf(stderr, "obs_reset_video/audio failed\n");
		return NULL;
	}
	obs_register_source(&panel_wasapi_info);
	obs_register_source(&panel_browser_info);
	obs_module_t *mod = NULL;
	if (obs_open_module(&mod, FADERS_PLUGIN_BIN, FADERS_PLUGIN_DATA) != MODULE_SUCCESS || !obs_init_module(mod)) {
		fprintf(stderr, "failed to load %s\n", FADERS_PLUGIN_BIN);
		return NULL;
	}
	calldata_t cd = {0};
	calldata_set_string(&cd, "server", "ws://127.0.0.1:9/ingest/none");
	calldata_set_string(&cd, "key", "panel-test");
	calldata_set_string(&cd, "faders", faders);
	calldata_set_bool(&cd, "only_live", true);
	call("faders_configure", &cd);
	calldata_free(&cd);
	obs_source_t *settings_source = NULL;
	obs_enum_all_sources(panel_find_settings, &settings_source);
	return settings_source;
}

static inline int panel_end(obs_source_t *settings_source)
{
	panel_pump_ui();
	obs_source_release(settings_source);
	obs_wait_for_destroy_queue();
	obs_shutdown();
	printf("%s: %d check(s) failed\n", panel_fails ? "FAIL" : "PASS", panel_fails);
	return panel_fails ? 1 : 0;
}
