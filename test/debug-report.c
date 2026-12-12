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
// faders-debug-report: the debug report through the real plugin, headless (real libobs, no hub):
// faders_debug_report(names) builds it from what the plugin knows. Names on (the default) lists
// sources and faders; names off leaves none; the plugin's own log lines are in it; the plugin key
// never is, and if it would be the report is refused (fail closed). The JSON block is valid JSON.
// Nothing is uploaded: the plugin has no code that sends this report anywhere.
// One PASS/FAIL line per check; exits non-zero if any fails.
#include <obs.h>
#include <obs-module.h>
#include <util/platform.h>
#include <util/dstr.h>
#include <callback/calldata.h>
#include <callback/proc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "test-process.h"

#define FAKE_KEY "fdr_live_FAKEheadlessKEY0123456789abcd"

static const char *stub_name(void *u) { return "Stand-in"; }
static void *stub_create(obs_data_t *settings, obs_source_t *source) { return bzalloc(1); }
static void stub_destroy(void *data) { bfree(data); }
#define KIND(kind_id) {.id = kind_id, .type = OBS_SOURCE_TYPE_INPUT, .output_flags = OBS_SOURCE_AUDIO, .get_name = stub_name, .create = stub_create, .destroy = stub_destroy}
static struct obs_source_info kinds[] = {
	KIND("wasapi_input_capture"),
	KIND("wasapi_process_output_capture"),
	// A source kind whose id carries the key: ids are copied into the report as they are, so
	// this is the one way the key could reach it, and the report must refuse to be built.
	KIND("leaky_" FAKE_KEY),
};

static int fails;
static void result(bool ok, const char *name, const char *fmt, ...)
{
	char detail[4096];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(detail, sizeof(detail), fmt, ap);
	va_end(ap);
	printf("%s  %-58s %s\n", ok ? "PASS" : "FAIL", name, detail);
	fflush(stdout);
	if (!ok)
		fails++;
}
static bool call(const char *proc, calldata_t *cd)
{
	bool ok = proc_handler_call(obs_get_proc_handler(), proc, cd);
	if (!ok)
		fprintf(stderr, "proc %s is missing\n", proc);
	return ok;
}

static bool report_ok;
static char *report, *report_error;
static int report_sources, report_log_lines;
static void build_with(bool names, bool no_log)
{
	calldata_t cd = {0};
	calldata_set_bool(&cd, "names", names);
	calldata_set_bool(&cd, "no_log", no_log);
	bool have = call("faders_debug_report", &cd);
	report_ok = have && calldata_bool(&cd, "ok");
	bfree(report);
	bfree(report_error);
	report = bstrdup(have && calldata_string(&cd, "report") ? calldata_string(&cd, "report") : "");
	report_error = bstrdup(have && calldata_string(&cd, "error") ? calldata_string(&cd, "error") : "");
	report_sources = (int)calldata_int(&cd, "sources");
	report_log_lines = (int)calldata_int(&cd, "log_lines");
	calldata_free(&cd);
}
static void build(bool names)
{
	build_with(names, false);
}
static bool has(const char *needle)
{
	return report && strstr(report, needle) != NULL;
}
// The ```json block of the report, parsed by libobs (NULL if missing or not valid JSON).
static obs_data_t *json_block(void)
{
	const char *a = report ? strstr(report, "```json\n") : NULL;
	const char *b = a ? strstr(a + 8, "\n```") : NULL;
	if (!a || !b)
		return NULL;
	char *json = bstrdup_n(a + 8, (size_t)(b - a - 8));
	obs_data_t *d = obs_data_create_from_json(json);
	bfree(json);
	return d;
}

static void configure_faders(const char *faders)
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "server", "ws://127.0.0.1:9/ingest/debug");
	calldata_set_string(&cd, "key", FAKE_KEY);
	calldata_set_string(&cd, "faders", faders);
	calldata_set_bool(&cd, "only_live", false);
	call("faders_configure", &cd);
	calldata_free(&cd);
}

static obs_source_t *make(const char *kind, const char *name)
{
	obs_source_t *s = obs_source_create(kind, name, NULL, NULL);
	obs_source_set_audio_mixers(s, 1);
	return s;
}

// OBS runs UI tasks on its UI thread; here there's one thread: run them at once.
static void run_ui_task(obs_task_t task, void *param, bool wait)
{
	UNUSED_PARAMETER(wait);
	task(param);
}

int main(void)
{
	char config_dir[512];
	const char *tmp = getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
	snprintf(config_dir, sizeof(config_dir), "%s/faders-debug-report-%d-%llu", tmp, test_process_id(), (unsigned long long)os_gettime_ns());
	if (!obs_startup("en-US", config_dir, NULL))
		return 1;
	struct obs_video_info ovi = {
		.graphics_module = FADERS_GRAPHICS_MODULE, .fps_num = 30, .fps_den = 1,
		.base_width = 320, .base_height = 180, .output_width = 320, .output_height = 180,
		.output_format = VIDEO_FORMAT_NV12, .colorspace = VIDEO_CS_709, .range = VIDEO_RANGE_PARTIAL,
		.scale_type = OBS_SCALE_BICUBIC, .gpu_conversion = true,
	};
	struct obs_audio_info ai = {.samples_per_sec = 48000, .speakers = SPEAKERS_STEREO};
	if (obs_reset_video(&ovi) != OBS_VIDEO_SUCCESS || !obs_reset_audio(&ai))
		return 1;
	for (size_t i = 0; i < sizeof(kinds) / sizeof(*kinds); i++)
		obs_register_source(&kinds[i]);
	obs_module_t *mod = NULL;
	obs_set_ui_task_handler(run_ui_task);
	if (obs_open_module(&mod, FADERS_PLUGIN_BIN, FADERS_PLUGIN_DATA) != MODULE_SUCCESS || !obs_init_module(mod))
		return 1;
	calldata_t cd = {0};
	calldata_set_string(&cd, "server", "ws://127.0.0.1:9/ingest/debug");
	calldata_set_string(&cd, "key", FAKE_KEY);
	calldata_set_string(&cd, "faders", "Voice,Game,Music");
	calldata_set_bool(&cd, "only_live", false);
	call("faders_configure", &cd);
	calldata_free(&cd);

	obs_source_t *mic = make("wasapi_input_capture", "Podcast Mic");
	obs_source_t *spotify = make("wasapi_process_output_capture", "Spotify Premium");
	calldata_t ac = {0};
	calldata_set_string(&ac, "source", "Podcast Mic");
	calldata_set_string(&ac, "fader", "Voice");
	call("faders_assign", &ac);
	calldata_free(&ac);

	// Names on (the default).
	build(true);
	if (getenv("FADERS_DUMP_REPORT"))
		printf("%s\n", report);
	obs_data_t *json = json_block();
	result(report_ok && has("## Faders debug info") && has("Nothing was uploaded") && has("**Voice**: Podcast Mic") && has("Everything else**: 1 source — Spotify Premium") && has("\"Podcast Mic\" → Voice") &&
		       has("loaded (version ") && !has(FAKE_KEY) && json && obs_data_get_int(json, "schema") >= 1,
	       "names on: sources, faders and the plugin's log; no key; valid JSON", "ok %d, %zu bytes, JSON %s; error \"%s\"", report_ok, strlen(report), json ? "valid" : "INVALID", report_error);
	obs_data_release(json);

	// Names off.
	build(false);
	json = json_block();
	result(report_ok && !has("Podcast Mic") && !has("Spotify") && !has("Voice") && has("Source 1") && has("Fader 1") && json, "names off: no source or fader name anywhere", "ok %d, Podcast Mic %d, Spotify %d, Voice %d",
	       report_ok, has("Podcast Mic"), has("Spotify"), has("Voice"));
	obs_data_release(json);

	// Tools → Faders' dialog: the plugin log can be left out, and it says how many sources and
	// log lines there are.
	build_with(true, false);
	int lines_on = report_log_lines;
	result(report_ok && report_sources == 2 && lines_on > 0 && has("**Recent plugin log**"), "Debug info…'s counts: sources and log lines", "%d sources, %d log lines", report_sources, lines_on);
	build_with(true, true);
	result(report_ok && !has("**Recent plugin log** (") && has("**Recent plugin log**: left out.") && !has("loaded (version ") && report_log_lines == lines_on && has("**Voice**: Podcast Mic"),
	       "log off: no log lines, the rest as before; the switch still says how many",
	       "ok %d, log section %d, %d log lines", report_ok, has("**Recent plugin log**"), report_log_lines);

	result(report_ok && has("\"log\": {\"left_out\": true, \"lines\": []") && !has("\"total\""), "log off: the JSON says so, without the log's length", "%s", "");

	// Names off hides the names only the log still has: a fader renamed away, a source since
	// deleted.
	configure_faders("Alice Room,Game,Music"); // Voice renamed…
	configure_faders("Voice,Game,Music");      // …and back
	obs_source_t *cam = make("wasapi_input_capture", "Deleted Cam");
	calldata_t dc = {0};
	calldata_set_string(&dc, "source", "Deleted Cam");
	calldata_set_string(&dc, "fader", "Game");
	call("faders_assign", &dc);
	calldata_free(&dc);
	obs_source_remove(cam);
	obs_source_release(cam);
	build(true);
	bool logged = has("\"Alice Room\"") && has("\"Deleted Cam\" → Game");
	build(false);
	result(logged && report_ok && !has("Alice Room") && !has("Deleted Cam") && has("Earlier fader 1") && has("\"[name]\" → Fader 2") && !has("\x1d"),
	       "names off: renamed faders and deleted sources in the log too", "logged with names on %d; names off: Alice Room %d, Deleted Cam %d", logged, has("Alice Room"), has("Deleted Cam"));

	// Fail closed, with the log in or out.
	obs_source_t *leaky = make("leaky_" FAKE_KEY, "Leaky");
	build(true);
	result(!report_ok && !*report && *report_error, "fails closed when the key would be in it", "ok %d, %zu bytes of report, error \"%s\"", report_ok, strlen(report), report_error);
	build_with(false, true);
	result(!report_ok && !*report && *report_error, "fails closed with names and the log off too", "ok %d, %zu bytes of report", report_ok, strlen(report));
	obs_source_remove(leaky);
	obs_source_release(leaky);
	obs_source_remove(mic);
	obs_source_release(mic);
	obs_source_remove(spotify);
	obs_source_release(spotify);

	printf("%s\n", fails ? "FAILED" : "ALL PASSED");
	fflush(stdout);
	_exit(fails ? 1 : 0);
}
