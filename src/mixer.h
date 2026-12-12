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
// The virtual mixer: builds every Faders layer from per-source audio instead of
// OBS mixer tracks, plus "Everything else" = the streamed track minus the layers, so the sum of
// all layers is the stream, sample for sample. See PROTOCOL.md "Virtual mixer" for the libobs
// facts this relies on.
//
// Main thread: fader names (settings), source discovery and assignment (per-source private
// setting "faders_fader"), transition bookkeeping. Audio thread: one raw callback on the
// streamed track per tick, gating + summing per-source buffers (obs_source_get_audio_mix) into
// the faders, the residual, an oracle that drops a source the stream lacks and warns about one the stream has twice,
// and a push of every stem to the uplink.
#pragma once
#include <obs.h>
#include <stdio.h>
#include <util/dstr.h>
#include "uplink.h"
#include "splitmix.h"

typedef struct fdr_mixer fdr_mixer_t;

// Private setting on an audio source: which fader it belongs to, by name. "" = placed in
// Everything else; absent = never placed, also Everything else (see placement.h).
// Nothing is ever placed for the streamer: not by kind of source, not by OBS track.
#define FDR_FADER_SETTING "faders_fader"
// Private setting (int): when it was last placed, on the plugin's placement clock (placement.h:
// the last action wins between a source's own placement and a track's box). Absent = 0.
#define FDR_PLACED_AT_SETTING "faders_placed_at"
// Private settings (int) "faders_ticked_at_1".."_6": when it was last ticked for each track in OBS
// (placement.h: one ticked for a track later joins its box). Absent = 0.
#define FDR_TICKED_AT_PREFIX "faders_ticked_at_"
static inline void fdr_read_ticked_at(obs_data_t *priv, long long out[6])
{
	for (int t = 0; t < 6; t++) {
		char key[32];
		snprintf(key, sizeof(key), FDR_TICKED_AT_PREFIX "%d", t + 1);
		out[t] = obs_data_get_int(priv, key);
	}
}
// Writing placements while the mixer reads them. A source's placement is several private settings
// (the ones above and split.h's FDR_PLATFORM_SETTING), and one action can write several sources and
// the settings (track map, fader names). The mixer reads them on its own thread (a rebuild, every
// 50 ms when something changed): it must never see half of an action, nor read an obs_data while
// it is written (not thread-safe in libobs).
//
// So every write of those settings, and everything else the same action changes, goes between
// fdr_place_begin and fdr_place_end, on one thread (nestable: an inner pair is part of the outer
// one). Meanwhile:
//   - a mixer rebuild on another thread doesn't wait: it keeps the source list it has and is owed
//     (the mixer's thread does it once the action ends);
//   - a rebuild the action itself causes (fdr_mixer_rebuild, fdr_mixer_set_faders) is owed too, not
//     done halfway.
// fdr_place_end (the outermost) returns true when a rebuild is owed: call fdr_mixer_rebuild then
// (or the mixer's thread does it within 50 ms).
// Lock order: fdr_place_begin first, before any other lock (the plugin's uplink_mu, the mixer's,
// splitmix's, the uplink's) and never inside a libobs callback that holds libobs locks
// (obs_enum_sources, a signal handler): a rebuild holds the placement lock while it takes those. The
// rebuild only ever try-locks it, and the audio thread never takes it.
void fdr_place_begin(void);
bool fdr_place_end(void);
// Test hook (private setting, bool): include the source even if the gate says no. Used to
// inject a mismatch and watch the oracle drop it.
#define FDR_FORCE_SETTING "faders_test_force"
#define FDR_MAX_AUDIO_SOURCES 256
#define FDR_MAX_FADERS (FDR_MAX_STEMS - 1)

// Needs stereo 48 kHz OBS audio output; returns NULL otherwise (nothing runs then).
// stream_track: the track OBS streams (1-6), the one the residual is measured against.
fdr_mixer_t *fdr_mixer_start(fdr_uplink_t *uplink, int stream_track);
void fdr_mixer_stop(fdr_mixer_t *m);
void fdr_mixer_set_stream_track(fdr_mixer_t *m, int stream_track);
// libobs doesn't expose a running transition's duration: the frontend's setting is passed in
// here (obs_frontend_get_transition_duration), and the mixer also learns it from the fade it
// watches (used when none was given, e.g. headless). 0 = unknown.
void fdr_mixer_set_transition_duration(fdr_mixer_t *m, int duration_ms);
// Fader names in id order (≤ FDR_MAX_FADERS, ≤ FDR_STEM_NAME_MAX chars each) and the plan's
// allowance: faders past max_stems are folded into Everything else, never dropped.
void fdr_mixer_set_faders(fdr_mixer_t *m, const char *const *names, int n, int max_stems);
// Tracks on faders: faders[t - 1] is the fader OBS's Track t is on (NULL or "" = none; 6 entries,
// placement.h's FDR_TRACKS), at[t - 1] when it was put there (the placement clock). A source
// ticked for one plays on it (its box) unless placed since. Stored only: call
// fdr_mixer_set_faders (which rebuilds) after it.
void fdr_mixer_set_track_faders(fdr_mixer_t *m, const char *const *faders, const long long *at);
// Something the mixer can't see changed (a source's track ticks): rebuild soon, off this thread.
void fdr_mixer_mark_dirty(fdr_mixer_t *m);
// Re-read the sources and their assignments (after a change the mixer didn't see itself).
void fdr_mixer_rebuild(fdr_mixer_t *m);
// Fader names as configured, how many are on the wire (the rest folded), and the mismatch.
int fdr_mixer_fader_count(fdr_mixer_t *m);
int fdr_mixer_faders_on_wire(fdr_mixer_t *m);
const char *fdr_mixer_fader_name(fdr_mixer_t *m, int i);

// The fader a source is in right now, given the configured names (NULL = Everything else).
const char *fdr_mixer_effective_fader(fdr_mixer_t *m, obs_source_t *src);
// Whether the oracle dropped this source for the stream (it then plays in Everything else).
bool fdr_mixer_is_dropped(fdr_mixer_t *m, obs_source_t *src);

// The split fader's side of the mixer (splitmix.h): configure it with fdr_splitmix_set, then
// fdr_mixer_rebuild (fdr_mixer_set_faders rebuilds too).
fdr_splitmix_t *fdr_mixer_split(fdr_mixer_t *m);

// Test hook: JSON with the window's residual/fader levels, callback timing and gate decisions;
// resets the window.
void fdr_mixer_stats_json(fdr_mixer_t *m, struct dstr *out);
// Tools → Faders' lane meters: each layer's peak (linear) since the last call, faders on the wire
// then Everything else; returns how many (0 if m is NULL). Lock-free: the audio thread keeps the
// running peaks in atomics, this takes and clears them.
int fdr_mixer_take_levels(fdr_mixer_t *m, float *out, int max);
