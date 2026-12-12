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
#include "placement.h"

#include <stdio.h>
#include <string.h>

#define PREFIX_FADER "f:"
#define VALUE_REST "x:rest"

static int lower(int c)
{
	return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

// Like OBS's astrcmpi: ASCII letters compare without case, everything else byte for byte.
static int casecmp(const char *a, const char *b)
{
	for (;; a++, b++) {
		int ca = lower((unsigned char)*a), cb = lower((unsigned char)*b);
		if (ca != cb || !ca)
			return ca - cb;
	}
}

int fdr_place_find(const struct fdr_fader_list *l, const char *name)
{
	if (!l || !name || !*name)
		return -1;
	for (int i = 0; i < l->n; i++)
		if (l->names[i] && casecmp(l->names[i], name) == 0)
			return i;
	return -1;
}

static bool locked(const struct fdr_fader_list *l, int i)
{
	return l->open > 0 && l->open < l->n && i >= l->open;
}

// A fader by name: on it, locked, gone, or dropped by the oracle.
static int on_fader(const struct fdr_fader_list *l, const char *name, bool dropped, enum fdr_state on, enum fdr_state *st)
{
	int idx = fdr_place_find(l, name);
	if (idx < 0) {
		*st = FDR_STATE_DELETED;
	} else if (locked(l, idx)) {
		*st = FDR_STATE_LOCKED;
		idx = -1;
	} else if (dropped) {
		*st = FDR_STATE_DROPPED;
		idx = -1;
	} else {
		*st = on;
	}
	return idx;
}

bool fdr_place_same_name(const char *a, const char *b)
{
	return a && b && casecmp(a, b) == 0;
}

int fdr_place_track_of(const struct fdr_fader_list *l, const struct fdr_track_map *tracks, const struct fdr_place_source *s)
{
	if (!tracks || !s || s->split_held)
		return 0;
	int best = 0;
	long long best_when = 0;
	for (int t = 0; t < FDR_TRACKS; t++) {
		const char *f = tracks->fader[t];
		// The box's last action for this source: the track put on, or the source ticked for it.
		const long long when = tracks->at[t] > s->ticked_at[t] ? tracks->at[t] : s->ticked_at[t];
		if (!(s->mixers & (1u << t)) || !f || !*f || when < s->at)
			continue; // not ticked, on no fader, or the source was placed since
		if (l && fdr_place_find(l, f) < 0)
			continue; // its fader is gone: it takes nothing
		if (!best || when > best_when) {
			best = t + 1; // the latest (equal: the lower-numbered)
			best_when = when;
		}
	}
	return best;
}

int fdr_place_plan_member(const struct fdr_fader_list *l, const struct fdr_track_map *tracks, const struct fdr_place_source *s, bool overflow, uint32_t *broken)
{
	const int via = overflow ? 0 : fdr_place_track_of(l, tracks, s);
	for (int t = 0; t < FDR_TRACKS; t++)
		if (via != t + 1 && (s->mixers & (1u << t)) && fdr_place_find(l, tracks->fader[t]) >= 0)
			*broken |= 1u << t;
	return via;
}

int fdr_place_resolve(const struct fdr_fader_list *l, const struct fdr_track_map *tracks, const struct fdr_place_source *s, bool dropped, enum fdr_state *state, int *track)
{
	enum fdr_state st;
	int idx = -1;
	// A track's box takes it first, whatever its own placement (kept underneath).
	const int via = fdr_place_track_of(l, tracks, s);
	if (via) {
		idx = on_fader(l, tracks->fader[via - 1], dropped, FDR_STATE_TRACK, &st);
	} else if (!s || s->saved == FDR_SAVED_REST || !s->name || !*s->name) {
		st = FDR_STATE_REST;
	} else {
		idx = on_fader(l, s->name, dropped, FDR_STATE_ON_FADER, &st);
	}
	if (state)
		*state = st;
	if (track)
		*track = via;
	return idx;
}

int fdr_place_listed(const struct fdr_fader_list *l, const struct fdr_track_map *tracks, int effective, enum fdr_state state, const char *name, int track)
{
	if (state != FDR_STATE_LOCKED && state != FDR_STATE_DROPPED)
		return effective;
	return fdr_place_find(l, track > 0 && tracks ? tracks->fader[track - 1] : name);
}

bool fdr_place_leaves_box(const struct fdr_track_map *tracks, int via, enum fdr_value kind, const char *fader)
{
	if (!tracks || via < 1 || via > FDR_TRACKS || !tracks->fader[via - 1] || !*tracks->fader[via - 1])
		return false;
	return kind != FDR_VALUE_FADER || !fader || casecmp(fader, tracks->fader[via - 1]) != 0;
}

int fdr_place_effective(const struct fdr_fader_list *l, enum fdr_saved saved, const char *name, bool dropped, enum fdr_state *state)
{
	const struct fdr_place_source s = {saved, name, 0, 0, false, {0}};
	return fdr_place_resolve(l, NULL, &s, dropped, state, NULL);
}

const char *fdr_state_name(enum fdr_state s)
{
	switch (s) {
	case FDR_STATE_REST:
		return "rest";
	case FDR_STATE_ON_FADER:
		return "ok";
	case FDR_STATE_LOCKED:
		return "locked";
	case FDR_STATE_DELETED:
		return "deleted";
	case FDR_STATE_TRACK:
		return "track";
	case FDR_STATE_DROPPED:
		return "dropped";
	}
	return "?";
}

bool fdr_value_encode(enum fdr_value kind, const char *fader, char *out, size_t size)
{
	if (!out || !size)
		return false;
	out[0] = 0;
	int n;
	switch (kind) {
	case FDR_VALUE_FADER:
		if (!fader || !*fader)
			return false;
		n = snprintf(out, size, PREFIX_FADER "%s", fader);
		break;
	case FDR_VALUE_REST:
		n = snprintf(out, size, VALUE_REST);
		break;
	default:
		return false;
	}
	if (n < 0 || (size_t)n >= size) {
		out[0] = 0;
		return false;
	}
	return true;
}

enum fdr_value fdr_value_decode(const char *value, char *fader, size_t size)
{
	if (fader && size)
		fader[0] = 0;
	if (!value)
		return FDR_VALUE_INVALID;
	if (strncmp(value, PREFIX_FADER, strlen(PREFIX_FADER)) == 0) {
		const char *name = value + strlen(PREFIX_FADER);
		if (!*name)
			return FDR_VALUE_INVALID;
		if (fader && size)
			snprintf(fader, size, "%s", name);
		return FDR_VALUE_FADER;
	}
	if (strcmp(value, VALUE_REST) == 0)
		return FDR_VALUE_REST;
	return FDR_VALUE_INVALID;
}

enum fdr_reject fdr_place_check(const struct fdr_fader_list *l, const char *value, enum fdr_value *kind, char *name, int *index)
{
	char want[FDR_PLACE_NAME_MAX * 2];
	enum fdr_value k = fdr_value_decode(value, want, sizeof(want));
	if (kind)
		*kind = k;
	if (index)
		*index = -1;
	if (name)
		name[0] = 0;
	if (k == FDR_VALUE_INVALID)
		return FDR_REJECT_BAD_VALUE;
	if (k != FDR_VALUE_FADER)
		return FDR_OK;
	int i = fdr_place_find(l, want);
	if (i < 0)
		return FDR_REJECT_MISSING;
	if (locked(l, i))
		return FDR_REJECT_LOCKED;
	if (index)
		*index = i;
	if (name)
		snprintf(name, FDR_PLACE_NAME_MAX, "%s", l->names[i]);
	return FDR_OK;
}

const char *fdr_reject_name(enum fdr_reject r)
{
	switch (r) {
	case FDR_OK:
		return "ok";
	case FDR_REJECT_BAD_VALUE:
		return "bad value";
	case FDR_REJECT_MISSING:
		return "missing";
	case FDR_REJECT_LOCKED:
		return "locked";
	}
	return "?";
}
