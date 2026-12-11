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
// faders-placement-unit: the placement model on its own (src/placement.c, no OBS): the value
// codec, saved vs effective placement, and which destinations a move may use.
// One PASS/FAIL line per check; exits non-zero if any fails.
#include "../src/placement.c"

#include <stdio.h>
#include <stdarg.h>

static int fails;
static void result(bool ok, const char *name, const char *fmt, ...)
{
	char detail[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(detail, sizeof(detail), fmt, ap);
	va_end(ap);
	printf("%s  %-58s %s\n", ok ? "PASS" : "FAIL", name, detail);
	if (!ok)
		fails++;
}

static const char *kind_name(enum fdr_value k)
{
	switch (k) {
	case FDR_VALUE_FADER:
		return "fader";
	case FDR_VALUE_REST:
		return "rest";
	case FDR_VALUE_NEW:
		return "new";
	case FDR_VALUE_KEEP:
		return "keep";
	default:
		return "invalid";
	}
}

static void codec(void)
{
	// Round trips: any fader name, including ones that look like the plugin's own values.
	const char *names[] = {"Voice", "~new", "~rest", "x:rest", "x:new", "f:Voice", "f:", "Música 🎵", "Everything elsewhere", "  spaced  "};
	for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
		char v[128], back[128] = "";
		bool enc = fdr_value_encode(FDR_VALUE_FADER, names[i], v, sizeof(v));
		enum fdr_value k = fdr_value_decode(v, back, sizeof(back));
		char name[96];
		snprintf(name, sizeof(name), "codec round trip \"%s\"", names[i]);
		result(enc && k == FDR_VALUE_FADER && strcmp(back, names[i]) == 0, name, "encoded \"%s\" → %s \"%s\"", v, kind_name(k), back);
	}
	struct {
		const char *in;
		enum fdr_value want;
		const char *name;
	} cases[] = {
		{"x:rest", FDR_VALUE_REST, ""}, {"x:new", FDR_VALUE_NEW, ""}, {"x:keep", FDR_VALUE_KEEP, ""},
		{"f:x:rest", FDR_VALUE_FADER, "x:rest"}, {"f:~new", FDR_VALUE_FADER, "~new"},
		{"", FDR_VALUE_INVALID, ""}, {"f:", FDR_VALUE_INVALID, ""}, {"~new", FDR_VALUE_INVALID, ""}, {"~rest", FDR_VALUE_INVALID, ""},
		{"Voice", FDR_VALUE_INVALID, ""}, {"x:", FDR_VALUE_INVALID, ""}, {"x:REST", FDR_VALUE_INVALID, ""}, {"x:other", FDR_VALUE_INVALID, ""},
		{"F:Voice", FDR_VALUE_INVALID, ""}, {NULL, FDR_VALUE_INVALID, ""},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		char back[128] = "";
		enum fdr_value k = fdr_value_decode(cases[i].in, back, sizeof(back));
		char name[96];
		snprintf(name, sizeof(name), "codec decode \"%s\"", cases[i].in ? cases[i].in : "(null)");
		result(k == cases[i].want && strcmp(back, cases[i].name) == 0, name, "%s \"%s\" (want %s \"%s\")", kind_name(k), back, kind_name(cases[i].want), cases[i].name);
	}
	char v[8];
	result(!fdr_value_encode(FDR_VALUE_FADER, "A name too long for it", v, sizeof(v)) && !fdr_value_encode(FDR_VALUE_FADER, "", v, sizeof(v)) && fdr_value_encode(FDR_VALUE_REST, NULL, v, sizeof(v)) &&
		       strcmp(v, "x:rest") == 0,
	       "codec refuses what it can't encode", "too long / empty fader name refused; x:rest \"%s\"", v);
}

static void model(void)
{
	const char *const names[] = {"Voice", "Game", "~new", "Alerts"};
	// The plan allows 3: Alerts is locked.
	struct fdr_fader_list l = {names, 4, 3};
	enum fdr_state st;
	int idx;
	struct {
		enum fdr_saved saved;
		const char *name;
		bool dropped;
		int want_idx;
		enum fdr_state want;
		const char *why;
	} cases[] = {
		{FDR_SAVED_NEW, NULL, false, -1, FDR_STATE_NEW, "never placed: NEW, Everything else"},
		{FDR_SAVED_REST, NULL, false, -1, FDR_STATE_REST, "placed in Everything else"},
		{FDR_SAVED_FADER, "Voice", false, 0, FDR_STATE_ON_FADER, "on Voice"},
		{FDR_SAVED_FADER, "voice", false, 0, FDR_STATE_ON_FADER, "stored in another case"},
		{FDR_SAVED_FADER, "~new", false, 2, FDR_STATE_ON_FADER, "a fader named ~new is a fader"},
		{FDR_SAVED_FADER, "Alerts", false, -1, FDR_STATE_LOCKED, "past the plan: locked"},
		{FDR_SAVED_FADER, "Music", false, -1, FDR_STATE_DELETED, "fader gone: deleted"},
		{FDR_SAVED_FADER, "Game", true, -1, FDR_STATE_DROPPED, "dropped by the oracle"},
		{FDR_SAVED_FADER, "", false, -1, FDR_STATE_REST, "an empty name is Everything else"},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		idx = fdr_place_effective(&l, cases[i].saved, cases[i].name, cases[i].dropped, &st);
		char name[96];
		snprintf(name, sizeof(name), "effective: %s", cases[i].why);
		result(idx == cases[i].want_idx && st == cases[i].want, name, "index %d state %s (want %d %s)", idx, fdr_state_name(st), cases[i].want_idx, fdr_state_name(cases[i].want));
	}
	// Unknown allowance (0 or more than the faders): nothing locked.
	struct fdr_fader_list open = {names, 4, 0};
	idx = fdr_place_effective(&open, FDR_SAVED_FADER, "Alerts", false, &st);
	result(idx == 3 && st == FDR_STATE_ON_FADER, "effective: unknown plan locks nothing", "index %d state %s", idx, fdr_state_name(st));
}

// A track on a fader (Josh, Dec 8): a source never placed follows the lowest-numbered assigned
// OBS track it's ticked for; a source's own placement always wins.
static void tracks(void)
{
	const char *const names[] = {"Voice", "Game", "Music", "Alerts"};
	struct fdr_fader_list l = {names, 4, 3}; // Alerts is past the plan
	// Track 2 → Game, 3 → Music, 5 → Alerts (locked), 6 → a fader that's gone.
	struct fdr_track_map map = {{NULL, "Game", "music", "", "Alerts", "Gone"}};
	struct {
		enum fdr_saved saved;
		const char *name;
		uint32_t mixers;
		bool dropped;
		int want_idx;
		enum fdr_state want;
		int want_track;
		const char *why;
	} cases[] = {
		{FDR_SAVED_NEW, NULL, 0x4, false, 2, FDR_STATE_TRACK, 3, "never placed, on Track 3: plays on Music through it"},
		{FDR_SAVED_NEW, NULL, 0x6, false, 1, FDR_STATE_TRACK, 2, "on Tracks 2 and 3: the lowest-numbered wins"},
		{FDR_SAVED_NEW, NULL, 0x9, false, -1, FDR_STATE_NEW, 0, "on Tracks 1 and 4, neither assigned: NEW"},
		{FDR_SAVED_REST, NULL, 0x4, false, -1, FDR_STATE_REST, 0, "placed in Everything else: its own placement wins"},
		{FDR_SAVED_FADER, "Voice", 0x4, false, 0, FDR_STATE_ON_FADER, 0, "placed on Voice: its own placement wins"},
		{FDR_SAVED_NEW, NULL, 0x10, false, -1, FDR_STATE_LOCKED, 5, "Track 5's fader is past the plan: locked"},
		{FDR_SAVED_NEW, NULL, 0x20, false, -1, FDR_STATE_DELETED, 6, "Track 6's fader is gone: deleted"},
		{FDR_SAVED_NEW, NULL, 0x4, true, -1, FDR_STATE_DROPPED, 3, "dropped by the oracle, still through Track 3"},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		enum fdr_state st;
		int track = -1;
		int idx = fdr_place_resolve(&l, &map, cases[i].saved, cases[i].name, cases[i].mixers, cases[i].dropped, &st, &track);
		char name[128];
		snprintf(name, sizeof(name), "tracks: %s", cases[i].why);
		result(idx == cases[i].want_idx && st == cases[i].want && track == cases[i].want_track, name, "index %d state %s track %d (want %d %s %d)", idx, fdr_state_name(st), track,
		       cases[i].want_idx, fdr_state_name(cases[i].want), cases[i].want_track);
	}
	enum fdr_state st;
	int track = -1;
	int idx = fdr_place_resolve(&l, NULL, FDR_SAVED_NEW, NULL, 0x3f, false, &st, &track);
	result(idx == -1 && st == FDR_STATE_NEW && track == 0, "tracks: no map, no track rule", "index %d state %s track %d", idx, fdr_state_name(st), track);
	result(!strcmp(fdr_state_name(FDR_STATE_TRACK), "track"), "tracks: the state's name", "\"%s\"", fdr_state_name(FDR_STATE_TRACK));
	result(fdr_place_track_of(&map, 0x6) == 2 && fdr_place_track_of(&map, 0x9) == 0 && fdr_place_track_of(NULL, 0x4) == 0, "tracks: which track a source follows", "%d %d",
	       fdr_place_track_of(&map, 0x6), fdr_place_track_of(&map, 0x9));
	// Track 1 (OBS ticks every track for a new source): with it on a fader, it catches every source
	// never placed; the lowest assigned track wins even when its fader is locked (no fall-through to
	// the next); a source's own locked fader stays locked (no fall-through to a track).
	struct fdr_track_map one = {{"Voice", "Game", NULL, NULL, NULL, NULL}};
	idx = fdr_place_resolve(&l, &one, FDR_SAVED_NEW, NULL, 0x3f, false, &st, &track);
	result(idx == 0 && st == FDR_STATE_TRACK && track == 1, "tracks: Track 1 on Voice catches an untouched source (all six ticked)", "index %d state %s track %d", idx, fdr_state_name(st), track);
	struct fdr_track_map lowlocked = {{NULL, "Alerts", "Music", NULL, NULL, NULL}};
	idx = fdr_place_resolve(&l, &lowlocked, FDR_SAVED_NEW, NULL, 0x6, false, &st, &track);
	result(idx == -1 && st == FDR_STATE_LOCKED && track == 2, "tracks: the lowest track decides even when its fader is locked", "index %d state %s track %d", idx, fdr_state_name(st), track);
	idx = fdr_place_resolve(&l, &map, FDR_SAVED_FADER, "Alerts", 0x4, false, &st, &track);
	result(idx == -1 && st == FDR_STATE_LOCKED && track == 0, "tracks: its own locked fader isn't overruled by a track", "index %d state %s track %d", idx, fdr_state_name(st), track);
	// The stream's track (OBS ticks it for everything streamed) is the catch-all: a more specific
	// assigned track wins over it (Argon, #40 review); unknown stream (0): the lowest wins.
	struct fdr_track_map catchall = {{"Voice", NULL, "Music", NULL, NULL, NULL}, 1};
	idx = fdr_place_resolve(&l, &catchall, FDR_SAVED_NEW, NULL, 0x5, false, &st, &track);
	result(idx == 2 && track == 3, "tracks: Track 3 wins over the stream's Track 1", "index %d track %d", idx, track);
	idx = fdr_place_resolve(&l, &catchall, FDR_SAVED_NEW, NULL, 0x1, false, &st, &track);
	result(idx == 0 && track == 1, "tracks: the stream's track catches the rest", "index %d track %d", idx, track);
	// Where the window lists it, and what Keep here writes.
	result(fdr_place_listed(&l, &map, -1, FDR_STATE_LOCKED, NULL, 5) == 3 && fdr_place_listed(&l, &map, -1, FDR_STATE_LOCKED, "Alerts", 0) == 3 &&
		       fdr_place_listed(&l, &map, 2, FDR_STATE_TRACK, NULL, 3) == 2 && fdr_place_listed(&l, &map, -1, FDR_STATE_DELETED, NULL, 6) == -1,
	       "tracks: listed under its track's fader when that's locked", "");
	result(fdr_place_keep(FDR_SAVED_NEW, 2) == FDR_VALUE_FADER && fdr_place_keep(FDR_SAVED_NEW, -1) == FDR_VALUE_REST && fdr_place_keep(FDR_SAVED_FADER, 0) == FDR_VALUE_KEEP &&
		       fdr_place_keep(FDR_SAVED_REST, -1) == FDR_VALUE_KEEP,
	       "tracks: Keep here places a NEW source where it plays, and leaves a placed one", "");
	// The same rule through fdr_place_effective (no tracks): unchanged.
	idx = fdr_place_effective(&l, FDR_SAVED_NEW, NULL, false, &st);
	result(idx == -1 && st == FDR_STATE_NEW, "tracks: fdr_place_effective is the no-tracks case", "index %d", idx);
}

// A track's box (Josh, Dec 11): while a track is on a fader, every source ticked for it plays
// there, whatever its own placement says, including one ticked later. A split fader's source is
// passed with no tracks (mixers 0): a box never takes it.
static void boxes(void)
{
	const char *const names[] = {"Voice", "Game", "Music", "Alerts"};
	struct fdr_fader_list l = {names, 4, 3}; // Alerts is past the plan
	struct fdr_track_map map = {{NULL, NULL, "Music", NULL, NULL, NULL}, 1};
	struct {
		enum fdr_saved saved;
		const char *name;
		uint32_t mixers;
		int want_idx;
		enum fdr_state want;
		int want_track;
		const char *why;
	} cases[] = {
		{FDR_SAVED_FADER, "Voice", 0x5, 2, FDR_STATE_TRACK, 3, "placed on Voice, ticked for Track 3: in Music's box"},
		{FDR_SAVED_REST, "", 0x4, 2, FDR_STATE_TRACK, 3, "placed in Everything else, ticked for Track 3: in Music's box"},
		{FDR_SAVED_FADER, "Alerts", 0x4, 2, FDR_STATE_TRACK, 3, "placed on a locked fader, ticked for Track 3: in Music's box"},
		{FDR_SAVED_FADER, "Voice", 0x0, 0, FDR_STATE_ON_FADER, 0, "a split fader's source (no tracks passed): its own place"},
		{FDR_SAVED_FADER, "Voice", 0x3, 0, FDR_STATE_ON_FADER, 0, "not ticked for a boxed track: its own place"},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		enum fdr_state st;
		int track = -1;
		int idx = fdr_place_resolve(&l, &map, cases[i].saved, cases[i].name, cases[i].mixers, false, &st, &track);
		char name[160];
		snprintf(name, sizeof(name), "boxes: %s", cases[i].why);
		result(idx == cases[i].want_idx && st == cases[i].want && track == cases[i].want_track, name, "index %d state %s track %d (want %d %s %d)", idx, fdr_state_name(st), track,
		       cases[i].want_idx, fdr_state_name(cases[i].want), cases[i].want_track);
	}
}

static void validate(void)
{
	const char *const names[] = {"Voice", "Game", "~new", "Alerts"};
	struct fdr_fader_list l = {names, 4, 3};
	struct {
		const char *value;
		enum fdr_reject want;
		enum fdr_value kind;
		int idx;
	} cases[] = {
		{"f:Voice", FDR_OK, FDR_VALUE_FADER, 0},
		{"f:game", FDR_OK, FDR_VALUE_FADER, 1},
		{"f:~new", FDR_OK, FDR_VALUE_FADER, 2},
		{"x:rest", FDR_OK, FDR_VALUE_REST, -1},
		{"x:new", FDR_OK, FDR_VALUE_NEW, -1},
		{"x:keep", FDR_OK, FDR_VALUE_KEEP, -1},
		{"f:Alerts", FDR_REJECT_LOCKED, FDR_VALUE_FADER, -1},
		{"f:Music", FDR_REJECT_MISSING, FDR_VALUE_FADER, -1},
		{"f:Everything else", FDR_REJECT_MISSING, FDR_VALUE_FADER, -1},
		{"~new", FDR_REJECT_BAD_VALUE, FDR_VALUE_INVALID, -1},
		{"Voice", FDR_REJECT_BAD_VALUE, FDR_VALUE_INVALID, -1},
		{"", FDR_REJECT_BAD_VALUE, FDR_VALUE_INVALID, -1},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		enum fdr_value kind;
		int idx = 99;
		char name[FDR_PLACE_NAME_MAX] = "";
		enum fdr_reject r = fdr_place_check(&l, cases[i].value, &kind, name, &idx);
		char label[96];
		snprintf(label, sizeof(label), "check \"%s\"", cases[i].value);
		bool ok = r == cases[i].want && (r != FDR_OK || (kind == cases[i].kind && idx == cases[i].idx));
		result(ok, label, "%s, %s index %d \"%s\"", fdr_reject_name(r), kind_name(kind), idx, name);
	}
	// The name a move stores is the list's spelling, not the request's.
	enum fdr_value kind;
	int idx;
	char name[FDR_PLACE_NAME_MAX] = "";
	fdr_place_check(&l, "f:GAME", &kind, name, &idx);
	result(strcmp(name, "Game") == 0, "check stores the list's spelling", "\"%s\"", name);
}

int main(void)
{
	codec();
	model();
	tracks();
	boxes();
	validate();
	printf("%s\n", fails ? "FAILED" : "ALL PASSED");
	return fails ? 1 : 0;
}
