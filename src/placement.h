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
// Where a source goes: the placement model, without OBS (so it is unit-tested on its own).
//
// Nothing is placed for the streamer. A source's saved placement is its private setting
// "faders_fader": absent or "" = Everything else (never placed is the same as put there), a name
// = that fader. A track on a fader (below) takes every source ticked for it, over that. What a
// source plays on (its effective placement) can differ:
// a fader past the plan's allowance is locked and plays in Everything else, a fader that no
// longer exists is deleted and plays in Everything else (the saved name is kept, so renaming it
// back restores it), and the mixer's oracle can drop a source for the stream.
//
// Moves are written as values that can't collide with a fader name, whatever it is:
//   "f:<name>"  that fader         "x:rest"  Everything else
// A move is checked against the faders as they are now: a fader that is gone or locked is refused.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FDR_PLACE_NAME_MAX 73 // bytes, with the terminator (= FDR_STEM_NAME_MAX)
#define FDR_REST_NAME "Everything else"

enum fdr_saved {
	FDR_SAVED_REST,  // Everything else (never placed, or put there)
	FDR_SAVED_FADER, // placed on a fader, by name
};

enum fdr_state {
	FDR_STATE_REST,     // in Everything else
	FDR_STATE_ON_FADER, // plays on its fader
	FDR_STATE_LOCKED,   // its fader is past the plan's allowance: plays in Everything else
	FDR_STATE_DELETED,  // its fader no longer exists: plays in Everything else
	FDR_STATE_DROPPED,  // the mixer dropped it for this stream: plays in Everything else
	FDR_STATE_TRACK,    // in a track's box: ticked for a track that's on a fader, it plays there
};

// The faders as configured, in order. `open` faders (the plan's allowance) are sent; the rest
// are locked. open <= 0 or >= n: none locked (the allowance isn't known).
struct fdr_fader_list {
	const char *const *names;
	int n;
	int open;
};

// The fader called `name` (ASCII case-insensitive), or -1.
int fdr_place_find(const struct fdr_fader_list *l, const char *name);
// Two fader names the same, as the plugin compares them (ASCII letters without case, like OBS's
// astrcmpi; everything else byte for byte).
bool fdr_place_same_name(const char *a, const char *b);
// A track on a fader (Josh, Dec 8; a box, Dec 11): OBS's audio track t (1–6) put on a fader, by
// name; fader[t - 1] NULL or "" = that track is on no fader. The window shows it as a "Track t" box
// on that fader. Every source ticked for the track joins it, including sources ticked
// later. The group replaces each member's direct placement. Removing the whole track
// sends its sources to Everything else.
//
// A label represents the whole track. A source can be ticked for several tracks, but
// can belong to only one box. A placement or a new tick has a clock stamp to resolve
// that conflict. All losing boxes dissolve in the same change, leaving their remaining
// members on their faders as individual sources. Moving a member away, unticking it
// or deleting it also dissolves its box. No partial map is kept for a later move.
//
// A deleted fader holds nothing. Split slots stay with their platforms, so a track
// containing one can't be placed on a fader.
#define FDR_TRACKS 6
struct fdr_track_map {
	const char *fader[FDR_TRACKS];
	long long at[FDR_TRACKS]; // when it went on that fader (the placement clock)
};
// A source, as the rule sees it.
struct fdr_place_source {
	enum fdr_saved saved;
	const char *name;   // the fader it was put on (saved FDR_SAVED_FADER)
	long long at;       // when it was last placed (the placement clock; 0 = never)
	uint32_t mixers;    // the OBS tracks it's ticked for (bit 0 = Track 1)
	bool split_held;    // the split fader's own source (split.h's fdr_split_held): in no box
	long long ticked_at[FDR_TRACKS]; // when it was last ticked for each track in OBS (0 = not since loaded)
};
// The track (1–6) whose box takes it, or 0. l may be NULL (then a gone fader isn't noticed).
int fdr_place_track_of(const struct fdr_fader_list *l, const struct fdr_track_map *tracks, const struct fdr_place_source *s);

// Plan a whole-track change. For each input, resolve its prospective owner and accumulate
// tracks that would be missing this member. Dissolve those tracks together, after the scan.
// A source beyond the mixer's capacity cannot belong to a box.
int fdr_place_plan_member(const struct fdr_fader_list *l, const struct fdr_track_map *tracks, const struct fdr_place_source *s, bool overflow, uint32_t *broken);

// Where a source plays: the fader's index, or -1 for Everything else; *state says why, *track
// (if given) which track's box it's in (0 = none: its own placement). tracks may be NULL.
int fdr_place_resolve(const struct fdr_fader_list *l, const struct fdr_track_map *tracks, const struct fdr_place_source *s, bool dropped, enum fdr_state *state, int *track);
// Where the window lists a source: where it plays, except that a source whose fader is past the
// plan or dropped by the oracle stays listed under that fader (its own, or its track's).
int fdr_place_listed(const struct fdr_fader_list *l, const struct fdr_track_map *tracks, int effective, enum fdr_state state, const char *name, int track);
// The same without tracks.
int fdr_place_effective(const struct fdr_fader_list *l, enum fdr_saved saved, const char *name, bool dropped, enum fdr_state *state);
const char *fdr_state_name(enum fdr_state s); // "rest", "ok", "locked", "deleted", "dropped", "track"

enum fdr_value { FDR_VALUE_INVALID, FDR_VALUE_FADER, FDR_VALUE_REST };
// Whether a move takes a source out of the box of the track it plays through (`via`, from
// fdr_place_resolve; 0 = in none): anywhere but that track's own fader. Then the box breaks.
// A move to a split fader's slot is a move to that fader (kind FDR_VALUE_FADER, its name).
bool fdr_place_leaves_box(const struct fdr_track_map *tracks, int via, enum fdr_value kind, const char *fader);

// Write a value; false (and out = "") if it can't be: an empty fader name, or no room.
bool fdr_value_encode(enum fdr_value kind, const char *fader, char *out, size_t size);
// Read a value. For a fader, its name goes to `fader` (cut to fit); otherwise fader = "".
enum fdr_value fdr_value_decode(const char *value, char *fader, size_t size);

enum fdr_reject {
	FDR_OK,
	FDR_REJECT_BAD_VALUE, // not a placement value
	FDR_REJECT_MISSING,   // no fader by that name (deleted, renamed, or never there)
	FDR_REJECT_LOCKED,    // past the plan's allowance
};
// Check a move. On FDR_OK: *kind, and for a fader its index and the name as the list spells it
// (name: FDR_PLACE_NAME_MAX bytes). Otherwise *index = -1.
enum fdr_reject fdr_place_check(const struct fdr_fader_list *l, const char *value, enum fdr_value *kind, char *name, int *index);
const char *fdr_reject_name(enum fdr_reject r); // "ok", "bad value", "missing", "locked"
