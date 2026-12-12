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
// faders-place-race: the mixer never reads half of a placement write (mixer.h, "Writing
// placements while the mixer reads them"). The real mixer (src/mixer.c, compiled in) with real
// libobs sources, no audio thread. A write is made to land in the middle of a rebuild's read (a
// hook between a source's settings), or a rebuild is asked for in the middle of a batch of writes
// (from another thread, and from the batch's own), and the source list the mixer keeps is checked:
// every source where it was before the write or where it is after, never somewhere in between.
// One PASS/FAIL line per case; exits non-zero if any fails. ctest runs it.
//
//   faders-place-race
#include <util/threading.h>
#include <util/platform.h>

struct obs_source;
static void place_hook(struct obs_source *src);
#define FDR_PLACE_TEST_HOOK place_hook
#include "../src/mixer.c"

#include <stdarg.h>
#include <stdio.h>

// ── The uplink, stubbed: the mixer only reports to it ───────────────────────────────────
void fdr_uplink_set_stems(fdr_uplink_t *u, const char *const *names, int n, bool rest) {}
void fdr_uplink_push_tick(fdr_uplink_t *u, uint64_t ts, const float *const *stems, int n, size_t frames, float track_peak) {}
void fdr_uplink_set_mismatch(fdr_uplink_t *u, const char *source_name) {}
void fdr_uplink_set_duplicate(fdr_uplink_t *u, const char *source_name) {}
int fdr_uplink_max_stems(fdr_uplink_t *u) { return FDR_MAX_FADERS; }
void fdr_uplink_get_status(fdr_uplink_t *u, fdr_uplink_status *out) { memset(out, 0, sizeof(*out)); }
void fdr_uplink_set_layout(fdr_uplink_t *u, const struct fdr_stem_desc *stems, int n) {}
void fdr_uplink_set_split_status(fdr_uplink_t *u, int youtube_track, unsigned warnings) {}

static const char *silent_name(void *u) { return "Test input"; }
static void *silent_create(obs_data_t *settings, obs_source_t *source) { return (void *)1; }
static void silent_destroy(void *data) {}
static struct obs_source_info silent_info = {
	.id = "faders_test_input",
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_AUDIO,
	.get_name = silent_name,
	.create = silent_create,
	.destroy = silent_destroy,
};

static int fails;
static void result(bool ok, const char *name, const char *fmt, ...)
{
	char detail[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(detail, sizeof(detail), fmt, ap);
	va_end(ap);
	printf("%s  %-62s %s\n", ok ? "PASS" : "FAIL", name, detail);
	fflush(stdout);
	if (!ok)
		fails++;
}

// Faders Music (0) and Voice (1); Track 1 on Voice since 5 (a box). Track 1 streamed.
static struct fdr_mixer *new_mixer(void)
{
	struct fdr_mixer *m = bzalloc(sizeof(*m));
	pthread_mutex_init(&m->mu, NULL);
	pthread_mutex_init(&m->tr_mu, NULL);
	m->stream_track = 1;
	m->stream_bit = 1;
	snprintf(m->names[0], sizeof(m->names[0]), "Music");
	snprintf(m->names[1], sizeof(m->names[1]), "Voice");
	snprintf(m->tracks[0], sizeof(m->tracks[0]), "Voice");
	m->track_at[0] = 5;
	m->n_faders = m->n_wire = 2;
	m->max_stems = FDR_MAX_FADERS;
	fdr_mixer_rebuild(m);
	return m;
}
static void free_mixer(struct fdr_mixer *m)
{
	free_snapshot(m->snap);
	pthread_mutex_destroy(&m->mu);
	pthread_mutex_destroy(&m->tr_mu);
	bfree(m);
}

// An input ticked for Track 1 (since `ticked`), saved on `fader` ("" = Everything else) at `at`.
static obs_source_t *input(const char *name, const char *fader, long long at, long long ticked)
{
	obs_source_t *s = obs_source_create("faders_test_input", name, NULL, NULL);
	obs_source_set_audio_mixers(s, 1);
	obs_data_t *priv = obs_source_get_private_settings(s);
	obs_data_set_string(priv, FDR_FADER_SETTING, fader);
	obs_data_set_int(priv, FDR_PLACED_AT_SETTING, at);
	obs_data_set_int(priv, FDR_TICKED_AT_PREFIX "1", ticked);
	obs_data_release(priv);
	return s;
}
static void gone(obs_source_t *s)
{
	obs_source_remove(s);
	obs_source_release(s);
	obs_wait_for_destroy_queue();
}
// A placement as plugin-main.c's write_placement writes it: the fader, then the stamp.
static void write_place(obs_source_t *s, const char *fader, long long at)
{
	obs_data_t *priv = obs_source_get_private_settings(s);
	obs_data_set_string(priv, FDR_FADER_SETTING, fader);
	obs_data_set_int(priv, FDR_PLACED_AT_SETTING, at);
	obs_data_release(priv);
}

// The lane the mixer's source list has a source on (REST = Everything else), or -2 if not listed.
static int lane(struct fdr_mixer *m, obs_source_t *s)
{
	int f = -2;
	pthread_mutex_lock(&m->mu);
	for (int i = 0; m->snap && i < m->snap->n; i++)
		if (obs_weak_source_references_source(m->snap->e[i].weak, s))
			f = m->snap->e[i].fader;
	pthread_mutex_unlock(&m->mu);
	return f;
}
static const char *lane_name(int f)
{
	return f == 0 ? "Music" : f == 1 ? "Voice" : f == 2 ? "Tunes" : f == REST ? "Everything else" : "not listed";
}

// ── The hook: once armed for a source, a rebuild reading it lets another thread write ─────
static obs_source_t *hook_src;
static os_event_t *hook_go, *hook_done;
static bool hook_wrote; // the write finished while the read was halfway
static void place_hook(struct obs_source *src)
{
	if (!hook_src || src != hook_src)
		return;
	hook_src = NULL;
	os_event_signal(hook_go);
	// Unprotected, the write lands at once; behind the placement lock it waits for the read.
	hook_wrote = os_event_timedwait(hook_done, 300) == 0;
}

struct writer {
	obs_source_t *s;
	const char *fader;
	long long at;
	pthread_t thread;
};
static void *write_on_go(void *param)
{
	struct writer *w = param;
	os_event_wait(hook_go);
	fdr_place_begin();
	write_place(w->s, w->fader, w->at);
	fdr_place_end();
	os_event_signal(hook_done);
	return NULL;
}

// A batch (a box breaking, a rename) on its own thread, with a rebuild asked for by another thread
// halfway through it.
struct batch {
	struct fdr_mixer *m;
	obs_source_t *a, *b;
	os_event_t *half, *resume;
	bool owed;
	pthread_t thread;
};
static void *rename_batch(void *param)
{
	struct batch *x = param;
	fdr_place_begin();
	write_place(x->a, "Tunes", 10); // stamps stay on a rename
	os_event_signal(x->half);
	os_event_wait(x->resume);
	write_place(x->b, "Tunes", 10);
	const char *names[] = {"Tunes", "Voice"};
	fdr_mixer_set_faders(x->m, names, 2, FDR_MAX_FADERS); // src_update's apply_faders, inside the batch
	x->owed = fdr_place_end();
	if (x->owed)
		fdr_mixer_rebuild(x->m); // plugin-main.c's mixer_reread after the batch
	return NULL;
}

// Flips a source between two whole placements, as fast as it can.
struct hammer {
	obs_source_t *s;
	volatile bool stop;
	int writes;
};
static void *hammer_run(void *param)
{
	struct hammer *h = param;
	for (long long i = 1; !os_atomic_load_bool(&h->stop); i++, h->writes++) {
		fdr_place_begin();
		if (i & 1)
			write_place(h->s, "Music", 100 + i); // a name of another length: the item is reallocated
		else
			write_place(h->s, "", 0);
		fdr_place_end();
	}
	return NULL;
}

int main(void)
{
	char config_dir[512];
	const char *tmp = getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
	snprintf(config_dir, sizeof(config_dir), "%s/faders-place-race-config", tmp);
	if (!obs_startup("en-US", config_dir, NULL)) {
		fprintf(stderr, "obs_startup failed\n");
		return 1;
	}
	struct obs_video_info ovi = {
		.graphics_module = FADERS_GRAPHICS_MODULE, .fps_num = 30, .fps_den = 1,
		.base_width = 320, .base_height = 180, .output_width = 320, .output_height = 180,
		.output_format = VIDEO_FORMAT_NV12, .colorspace = VIDEO_CS_709, .range = VIDEO_RANGE_PARTIAL,
		.scale_type = OBS_SCALE_BICUBIC, .gpu_conversion = true,
	};
	if (obs_reset_video(&ovi) != OBS_VIDEO_SUCCESS) {
		fprintf(stderr, "obs_reset_video failed\n");
		return 1;
	}
	obs_register_source(&silent_info);
	os_event_init(&hook_go, OS_EVENT_TYPE_AUTO);
	os_event_init(&hook_done, OS_EVENT_TYPE_AUTO);

	// ── 1: a move lands while a rebuild reads the source ──────────────────────────────────
	// In Track 1's box (Voice): never placed since it was ticked. Moved to Music: the fader and its
	// stamp are written together. Read halfway (the old fader, the new stamp), the box no longer
	// takes it and its own placement is Everything else: a lane it was never sent to.
	{
		struct fdr_mixer *m = new_mixer();
		obs_source_t *s = input("mic", "", 1, 6);
		fdr_mixer_rebuild(m);
		int before = lane(m, s);
		struct writer w = {s, "Music", 30};
		pthread_create(&w.thread, NULL, write_on_go, &w);
		hook_wrote = false;
		hook_src = s;
		fdr_mixer_rebuild(m);
		int during = lane(m, s);
		pthread_join(w.thread, NULL);
		fdr_mixer_rebuild(m);
		int after = lane(m, s);
		result(before == 1 && (during == 1 || during == 0) && after == 0, "1 a move isn't read halfway (fader and stamp together)",
		       "before %s, rebuilt during the write %s (write %s the read), after %s", lane_name(before), lane_name(during),
		       hook_wrote ? "landed inside" : "waited for", lane_name(after));
		free_mixer(m);
		gone(s);
	}

	// ── 2: a rename's batch, with the mixer's thread rebuilding halfway ───────────────────
	// Music renamed to Tunes: its sources' settings are rewritten one by one, then the fader list.
	// A rebuild between the two (the first source says Tunes, the faders still say Music) would put
	// it in Everything else (a fader that doesn't exist). Placed after Track 1 went on Voice: no box.
	{
		struct fdr_mixer *m = new_mixer();
		obs_source_t *a = input("song", "Music", 10, 0), *b = input("game", "Music", 10, 0);
		fdr_mixer_rebuild(m);
		struct snapshot *snap0 = m->snap;
		struct batch x = {m, a, b, NULL, NULL, false};
		os_event_init(&x.half, OS_EVENT_TYPE_AUTO);
		os_event_init(&x.resume, OS_EVENT_TYPE_AUTO);
		pthread_create(&x.thread, NULL, rename_batch, &x);
		os_event_wait(x.half);
		fdr_mixer_rebuild(m); // the mixer's thread, 50 ms after a change
		int during = lane(m, a);
		bool kept = m->snap == snap0;
		os_event_signal(x.resume);
		pthread_join(x.thread, NULL);
		int after_a = lane(m, a), after_b = lane(m, b);
		result(during == 0 && kept, "2 a batch isn't read halfway from another thread", "halfway: \"song\" on %s, source list %s", lane_name(during),
		       kept ? "kept" : "rebuilt");
		result(x.owed && after_a == 0 && after_b == 0 && !strcmp(m->names[0], "Tunes"), "2b the batch's end owes the rebuild, which reads it whole",
		       "owed %s; after: \"song\" on %s, \"game\" on %s (lane 0 is %s)", x.owed ? "yes" : "no", after_a == 0 ? "Tunes" : lane_name(after_a),
		       after_b == 0 ? "Tunes" : lane_name(after_b), m->names[0]);
		os_event_destroy(x.half);
		os_event_destroy(x.resume);
		free_mixer(m);
		gone(a);
		gone(b);
	}

	// ── 3: a box breaking, rebuilt halfway by the batch's own thread ─────────────────────
	// plugin-main.c's place_source: the moved source is written, then mixer_reread (or break_box's
	// writes and the track map). A rebuild inside the batch is owed until it ends, not done halfway.
	{
		struct fdr_mixer *m = new_mixer();
		obs_source_t *a = input("mic", "", 1, 6), *b = input("cam", "", 1, 6);
		fdr_mixer_rebuild(m);
		struct snapshot *snap0 = m->snap;
		fdr_place_begin();
		write_place(a, "Music", 40);
		fdr_mixer_rebuild(m); // mixer_reread, halfway
		bool kept = m->snap == snap0;
		write_place(b, "Voice", 40); // break_box: the box's other sources stay on its fader
		const char *off[FDR_TRACKS] = {""};
		long long at[FDR_TRACKS] = {0};
		fdr_mixer_set_track_faders(m, off, at);
		const char *names[] = {"Music", "Voice"};
		fdr_mixer_set_faders(m, names, 2, FDR_MAX_FADERS); // store_track_fader → src_update
		kept = kept && m->snap == snap0;
		bool owed = fdr_place_end();
		if (owed)
			fdr_mixer_rebuild(m);
		int la = lane(m, a), lb = lane(m, b);
		result(kept && owed, "3 a rebuild inside a batch waits for its end", "source list %s halfway; owed at the end: %s", kept ? "kept" : "rebuilt", owed ? "yes" : "no");
		result(la == 0 && lb == 1, "3b then reads the batch whole", "\"mic\" on %s, \"cam\" on %s", lane_name(la), lane_name(lb));
		free_mixer(m);
		gone(a);
		gone(b);
	}

	// ── 4: nested batches are one; a rebuild after the end isn't owed again ──────────────
	{
		struct fdr_mixer *m = new_mixer();
		obs_source_t *a = input("mic", "", 1, 6);
		fdr_mixer_rebuild(m);
		fdr_place_begin();
		fdr_place_begin();
		write_place(a, "Music", 50);
		bool inner = fdr_place_end();
		fdr_mixer_rebuild(m); // still inside the outer one
		int during = lane(m, a);
		bool owed = fdr_place_end();
		if (owed)
			fdr_mixer_rebuild(m);
		int after = lane(m, a);
		bool owed_again = (fdr_place_begin(), fdr_place_end());
		result(!inner && during == 1 && owed && after == 0 && !owed_again, "4 nested batches are one; nothing owed twice",
		       "inner end owes %s; halfway on %s; outer owes %s; after on %s; next empty batch owes %s", inner ? "yes" : "no", lane_name(during),
		       owed ? "yes" : "no", lane_name(after), owed_again ? "yes" : "no");
		free_mixer(m);
		gone(a);
	}

	// A lane index means nothing without its name. During a reorder the old snapshot must
	// still point at the old names, then both switch on the same rebuild.
	{
		struct fdr_mixer *m = new_mixer();
		obs_source_t *a = input("song", "Music", 10, 0);
		fdr_mixer_rebuild(m);
		fdr_place_begin();
		const char *names[] = {"Voice", "Music"};
		fdr_mixer_set_faders(m, names, 2, FDR_MAX_FADERS);
		bool before = lane(m, a) == 0 && !strcmp(m->names[0], "Music");
		if (fdr_place_end())
			fdr_mixer_rebuild(m);
		bool after = lane(m, a) == 1 && !strcmp(m->names[1], "Music");
		result(before && after, "4b reorder publishes names and source lanes together", "before %d after %d", before, after);
		free_mixer(m);
		gone(a);
	}

	// ── 5: hammered: writes and rebuilds on two threads, every read whole ─────────────────
	// Two placements a source flips between, each consistent: on Music since a stamp later than its
	// tick, or never placed since it was ticked (Track 1's box, Voice). Read halfway, it would be in
	// Everything else or (rarely) back in the box with Music's name.
	{
		struct fdr_mixer *m = new_mixer();
		struct hammer h = {input("mic", "", 0, 6), false, 0};
		fdr_mixer_rebuild(m);
		pthread_t t;
		pthread_create(&t, NULL, hammer_run, &h);
		int torn = 0, rebuilds = 0;
		uint64_t until = os_gettime_ns() + 500000000ULL;
		while (os_gettime_ns() < until) {
			fdr_mixer_rebuild(m);
			rebuilds++;
			int f = lane(m, h.s);
			if (f != 0 && f != 1)
				torn++;
		}
		os_atomic_set_bool(&h.stop, true);
		pthread_join(t, NULL);
		result(!torn, "5 writes and rebuilds hammered on two threads: every read whole", "%d of %d rebuild(s) read a torn placement (%d write(s))", torn, rebuilds,
		       h.writes);
		free_mixer(m);
		gone(h.s);
	}

	os_event_destroy(hook_go);
	os_event_destroy(hook_done);
	obs_wait_for_destroy_queue();
	obs_shutdown();
	printf("%s: %d check(s) failed\n", fails ? "FAIL" : "PASS", fails);
	return fails ? 1 : 0;
}
