/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// faders-meters: what Tools → Faders' meters read, through the real plugin (headless: real libobs,
// tone sources, no hub; the mixer runs while the uplink retries).
//
//   lanes    each fader's level is what the mixer puts on that layer; Everything else's is the
//            rest; a fader with nothing on it reads 0; levels are peaks since the last read
//   sources  a watched source has its own meter (an OBS volmeter); an unwatched one has none;
//            watching nothing releases them all
//   busy     reading the levels never waits on the plugin's lock (the window reads them on OBS's
//            UI thread, 15–20 times a second): a held lock gives "no new reading", at once
#include "harness.h"
#include <math.h>

#define RATE 48000

struct tone {
	obs_source_t *source;
	double freq, amp, phase;
	pthread_t thread;
	volatile bool stop;
};
static void *tone_thread(void *param)
{
	struct tone *t = param;
	const size_t block = RATE / 100;
	float l[RATE / 100], r[RATE / 100];
	uint64_t t0 = os_gettime_ns();
	for (uint64_t n = 0; !t->stop; n++) {
		for (size_t i = 0; i < block; i++) {
			l[i] = r[i] = (float)(t->amp * sin(t->phase));
			t->phase += 2.0 * M_PI * t->freq / RATE;
		}
		if (t->phase > 2.0 * M_PI)
			t->phase -= 2.0 * M_PI;
		struct obs_source_audio a = {
			.data = {(uint8_t *)l, (uint8_t *)r},
			.frames = (uint32_t)block,
			.speakers = SPEAKERS_STEREO,
			.format = AUDIO_FORMAT_FLOAT_PLANAR,
			.samples_per_sec = RATE,
			.timestamp = t0 + n * 10000000ULL,
		};
		obs_source_output_audio(t->source, &a);
		os_sleepto_ns(t0 + (n + 1) * 10000000ULL);
	}
	return NULL;
}
static const char *tone_name(void *u) { return "Tone"; }
static void *tone_create(obs_data_t *settings, obs_source_t *source)
{
	struct tone *t = bzalloc(sizeof(*t));
	t->source = source;
	t->freq = obs_data_get_double(settings, "freq");
	t->amp = obs_data_get_double(settings, "amp");
	pthread_create(&t->thread, NULL, tone_thread, t);
	return t;
}
static void tone_destroy(void *data)
{
	struct tone *t = data;
	t->stop = true;
	pthread_join(t->thread, NULL);
	bfree(t);
}
static struct obs_source_info tone_info = {
	.id = "faders_test_tone",
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_AUDIO,
	.get_name = tone_name,
	.create = tone_create,
	.destroy = tone_destroy,
};

static obs_source_t *tone(const char *name, double freq, double amp, obs_scene_t *scene)
{
	obs_data_t *s = obs_data_create();
	obs_data_set_double(s, "freq", freq);
	obs_data_set_double(s, "amp", amp);
	obs_source_t *src = obs_source_create("faders_test_tone", name, s, NULL);
	obs_data_release(s);
	obs_source_set_audio_mixers(src, 1);
	obs_scene_add(scene, src);
	return src;
}

// faders_panel_levels: {"running": bool, "levels": [fader 0, …, Everything else]} (peak, linear).
static int levels(float *out, int max, bool *running)
{
	calldata_t cd = {0};
	int n = 0;
	*running = false;
	if (call("faders_panel_levels", &cd)) {
		obs_data_t *d = obs_data_create_from_json(calldata_string(&cd, "json"));
		*running = obs_data_get_bool(d, "running");
		obs_data_array_t *arr = obs_data_get_array(d, "levels");
		for (size_t i = 0; arr && i < obs_data_array_count(arr) && n < max; i++) {
			obs_data_t *v = obs_data_array_item(arr, i);
			out[n++] = (float)obs_data_get_double(v, "peak");
			obs_data_release(v);
		}
		obs_data_array_release(arr);
		obs_data_release(d);
	}
	calldata_free(&cd);
	return n;
}
static void watch(const char *uuids) // "\n"-joined
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "uuids", uuids);
	call("faders_panel_watch", &cd);
	calldata_free(&cd);
}
// faders_panel_source_levels: {"sources": [{"uuid", "peak"}]}; -1 if `uuid` isn't metered.
static float source_level(const char *uuid, int *metered)
{
	calldata_t cd = {0};
	float peak = -1;
	*metered = 0;
	if (call("faders_panel_source_levels", &cd)) {
		obs_data_t *d = obs_data_create_from_json(calldata_string(&cd, "json"));
		obs_data_array_t *arr = obs_data_get_array(d, "sources");
		for (size_t i = 0; arr && i < obs_data_array_count(arr); i++) {
			obs_data_t *v = obs_data_array_item(arr, i);
			(*metered)++;
			if (!strcmp(obs_data_get_string(v, "uuid"), uuid))
				peak = (float)obs_data_get_double(v, "peak");
			obs_data_release(v);
		}
		obs_data_array_release(arr);
		obs_data_release(d);
	}
	calldata_free(&cd);
	return peak;
}

static obs_scene_t *scene;
static obs_source_t *voice, *game, *other;

static void setup(void)
{
	obs_register_source(&tone_info);
	scene = obs_scene_create("Meters");
	obs_set_output_source(0, obs_scene_get_source(scene));
	configure("Voice,Game,Music", true); // run: the mixer runs while the uplink retries
	voice = tone("Voice tone", 440, 0.5, scene);
	game = tone("Game tone", 660, 0.1, scene);
	other = tone("Other tone", 880, 0.25, scene);
	place(voice, "Voice");
	place(game, "Game");
	calldata_t cd = {0};
	call("faders_rebuild", &cd);
	calldata_free(&cd);
	pump_for(1500);
}

static void scenario_lanes(void)
{
	setup();
	float lv[16];
	bool running;
	levels(lv, 16, &running); // drop the peaks since start
	pump_for(400);
	int n = levels(lv, 16, &running);
	result(running && n == 4, "lanes 1 a level per fader and Everything else", "running %d, %d levels (want 4)", running, n);
	result(n == 4 && fabsf(lv[0] - 0.5f) < 0.06f, "lanes 2 Voice reads its source's peak", "%.3f (want 0.5)", n ? lv[0] : -1);
	result(n == 4 && fabsf(lv[1] - 0.1f) < 0.03f, "lanes 3 Game reads its own, quieter", "%.3f (want 0.1)", n > 1 ? lv[1] : -1);
	result(n == 4 && lv[2] < 0.001f, "lanes 4 Music, with nothing on it, reads 0", "%.4f", n > 2 ? lv[2] : -1);
	result(n == 4 && fabsf(lv[3] - 0.25f) < 0.05f, "lanes 5 Everything else reads the unplaced source", "%.3f (want 0.25)", n > 3 ? lv[3] : -1);
	// Peaks since the last read: Voice off for a while reads 0 after one more read.
	obs_source_set_muted(voice, true);
	pump_for(300);
	levels(lv, 16, &running);
	pump_for(300);
	n = levels(lv, 16, &running);
	result(n == 4 && lv[0] < 0.001f, "lanes 6 levels are peaks since the last read", "%.4f after muting", n ? lv[0] : -1);
}

static void scenario_sources(void)
{
	setup();
	int metered = 0;
	char list[256];
	snprintf(list, sizeof(list), "%s\n%s", obs_source_get_uuid(voice), obs_source_get_uuid(game));
	watch(list);
	pump_for(400);
	source_level(obs_source_get_uuid(voice), &metered); // drop the first, partial interval
	pump_for(400);
	float v = source_level(obs_source_get_uuid(voice), &metered);
	result(metered == 2 && fabsf(v - 0.5f) < 0.06f, "sources 1 a watched source has its own meter", "%.3f, %d metered", v, metered);
	float o = source_level(obs_source_get_uuid(other), &metered);
	result(o < 0, "sources 2 an unwatched one has none", "%.3f", o);
	watch("");
	source_level(obs_source_get_uuid(voice), &metered);
	result(metered == 0, "sources 3 watching nothing releases every meter", "%d metered", metered);
	watch("no-such-uuid");
	source_level("no-such-uuid", &metered);
	result(metered == 0, "sources 4 a source that's gone isn't metered", "%d metered", metered);
}

// A track on a fader: what viewers hear on it. A source never placed, ticked for Track 3 (on Music),
// plays on Music only if it's also on the track the stream carries (Track 1 here).
static bool move_track(const char *id, const char *value)
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "uuid", id);
	calldata_set_string(&cd, "value", value);
	bool ok = call("faders_panel_move", &cd) && calldata_bool(&cd, "ok");
	calldata_free(&cd);
	return ok;
}
static void scenario_tracks(void)
{
	setup();
	float lv[16];
	bool running;
	bool ok = move_track("track:3", "f:Music");
	obs_source_set_audio_mixers(other, 0x4); // Track 3 only: not in the stream
	pump_for(400);
	levels(lv, 16, &running);
	pump_for(400);
	int n = levels(lv, 16, &running);
	result(ok && n == 4 && lv[2] < 0.001f, "tracks 1 on Music through Track 3, but off the stream's track: Music is silent", "Music %.3f", n > 2 ? lv[2] : -1);
	obs_source_set_audio_mixers(other, 0x5); // Track 1 and 3: in the stream, through Track 3
	pump_for(400);
	levels(lv, 16, &running);
	pump_for(400);
	n = levels(lv, 16, &running);
	result(n == 4 && fabsf(lv[2] - 0.25f) < 0.05f && lv[3] < 0.02f, "tracks 2 on the stream's track too: it plays on Music, not in Everything else", "Music %.3f, Everything else %.3f",
	       n > 2 ? lv[2] : -1, n > 3 ? lv[3] : -1);
}

static void scenario_busy(void)
{
	setup();
	float lv[16];
	bool running;
	calldata_t cd = {0};
	calldata_set_int(&cd, "ms", 500);
	call("faders_test_hold_lock", &cd); // another thread holds the plugin's lock for 500 ms
	calldata_free(&cd);
	os_sleep_ms(50);
	uint64_t t0 = os_gettime_ns();
	int n = levels(lv, 16, &running);
	double ms = (double)(os_gettime_ns() - t0) / 1e6;
	result(ms < 20.0, "busy 1 reading levels doesn't wait on the plugin's lock", "%.1f ms (lock held 500 ms)", ms);
	result(n == 0, "busy 2 a busy plugin gives no new reading", "%d levels", n);
	pump_for(600);
	n = levels(lv, 16, &running);
	result(n == 4, "busy 3 and the next one reads again", "%d levels", n);
}

int main(int argc, char **argv)
{
	const char *which = argc > 1 ? argv[1] : "";
	// Enable faders_test_hold_lock in this process only.
#ifdef _WIN32
	_putenv_s("FADERS_TEST_HOOKS", "1");
#else
	setenv("FADERS_TEST_HOOKS", "1", 1);
#endif
	if (!start(which, NULL))
		return 1;
	if (!strcmp(which, "lanes"))
		scenario_lanes();
	else if (!strcmp(which, "sources"))
		scenario_sources();
	else if (!strcmp(which, "busy"))
		scenario_busy();
	else if (!strcmp(which, "tracks"))
		scenario_tracks();
	else {
		fprintf(stderr, "usage: %s lanes|sources|busy\n", argv[0]);
		return 2;
	}
	obs_source_remove(voice);
	obs_source_remove(game);
	obs_source_remove(other);
	return finish();
}
