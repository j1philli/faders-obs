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
		{"x:rest", FDR_VALUE_REST, ""}, {"x:new", FDR_VALUE_INVALID, ""}, {"x:keep", FDR_VALUE_INVALID, ""}, // no NEW, no Keep (Dec 11)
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
		{FDR_SAVED_REST, NULL, false, -1, FDR_STATE_REST, "Everything else (never placed, or put there)"},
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

// A track on a fader (Josh, Dec 8): a source ticked for an assigned track plays in its box; its own
// placement counts only when no box takes it.
static void tracks(void)
{
	const char *const names[] = {"Voice", "Game", "Music", "Alerts"};
	struct fdr_fader_list l = {names, 4, 3}; // Alerts is past the plan
	// Track 2 → Game, 3 → Music (put on after Track 2), 5 → Alerts (locked), 6 → a fader that's gone.
	struct fdr_track_map map = {{NULL, "Game", "music", "", "Alerts", "Gone"}, {0, 10, 20, 0, 30, 40}};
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
		{FDR_SAVED_REST, NULL, 0x4, false, 2, FDR_STATE_TRACK, 3, "on Track 3: plays on Music, in its box"},
		{FDR_SAVED_REST, NULL, 0x6, false, 2, FDR_STATE_TRACK, 3, "on Tracks 2 and 3: the one put on last wins"},
		{FDR_SAVED_REST, NULL, 0x9, false, -1, FDR_STATE_REST, 0, "on Tracks 1 and 4, neither assigned: Everything else"},
		{FDR_SAVED_FADER, "Voice", 0x9, false, 0, FDR_STATE_ON_FADER, 0, "placed on Voice, on no assigned track: Voice"},
		{FDR_SAVED_REST, NULL, 0x10, false, -1, FDR_STATE_LOCKED, 5, "Track 5's fader is past the plan: locked"},
		{FDR_SAVED_FADER, "Voice", 0x20, false, 0, FDR_STATE_ON_FADER, 0, "Track 6's fader is gone: it takes nothing, the source plays where it was put"},
		{FDR_SAVED_REST, NULL, 0x4, true, -1, FDR_STATE_DROPPED, 3, "dropped by the oracle, still in Track 3's box"},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		enum fdr_state st;
		int track = -1;
		const struct fdr_place_source src = {cases[i].saved, cases[i].name, 0, cases[i].mixers, false};
		int idx = fdr_place_resolve(&l, &map, &src, cases[i].dropped, &st, &track);
		char name[160];
		snprintf(name, sizeof(name), "tracks: %s", cases[i].why);
		result(idx == cases[i].want_idx && st == cases[i].want && track == cases[i].want_track, name, "index %d state %s track %d (want %d %s %d)", idx, fdr_state_name(st), track,
		       cases[i].want_idx, fdr_state_name(cases[i].want), cases[i].want_track);
	}
	enum fdr_state st;
	int track = -1;
	const struct fdr_place_source all = {FDR_SAVED_REST, NULL, 0, 0x3f, false};
	int idx = fdr_place_resolve(&l, NULL, &all, false, &st, &track);
	result(idx == -1 && st == FDR_STATE_REST && track == 0, "tracks: no map, no track rule", "index %d state %s track %d", idx, fdr_state_name(st), track);
	result(!strcmp(fdr_state_name(FDR_STATE_TRACK), "track") && !strcmp(fdr_state_name(FDR_STATE_REST), "rest"), "tracks: the states' names", "\"%s\"", fdr_state_name(FDR_STATE_TRACK));
	const struct fdr_place_source s23 = {FDR_SAVED_REST, NULL, 0, 0x6, false}, s14 = {FDR_SAVED_REST, NULL, 0, 0x9, false};
	result(fdr_place_track_of(&l, &map, &s23) == 3 && fdr_place_track_of(&l, &map, &s14) == 0 && fdr_place_track_of(&l, NULL, &s23) == 0, "tracks: which box takes a source", "%d %d",
	       fdr_place_track_of(&l, &map, &s23), fdr_place_track_of(&l, &map, &s14));
	// The last action wins (Fable, Astra; Dec 11). A source placed after Track 3 went on (at 25) isn't
	// in its box, but Track 5's (on at 30) still takes it; placed after all of them, in none.
	const struct fdr_place_source later = {FDR_SAVED_FADER, "Voice", 25, 0x14, false}, latest = {FDR_SAVED_FADER, "Voice", 50, 0x3f, false};
	result(fdr_place_track_of(&l, &map, &later) == 5 && fdr_place_track_of(&l, &map, &latest) == 0, "tracks: a source placed after a track went on is out of its box",
	       "%d %d", fdr_place_track_of(&l, &map, &later), fdr_place_track_of(&l, &map, &latest));
	// Ticking a track for a source in OBS is an action too (Josh: one ticked later joins): ticked for
	// Track 3 (at 60) after it was placed (50), Track 3's box takes it again. A stamp for a track
	// it isn't ticked for counts for nothing.
	const struct fdr_place_source reticked = {FDR_SAVED_FADER, "Voice", 50, 0x3f, false, {0, 0, 60, 0, 0, 0}};
	const struct fdr_place_source unticked = {FDR_SAVED_FADER, "Voice", 50, 0x3b, false, {0, 0, 60, 0, 0, 0}};
	result(fdr_place_track_of(&l, &map, &reticked) == 3 && fdr_place_track_of(&l, &map, &unticked) == 0, "tracks: ticked for a track after being placed: in its box again",
	       "%d %d", fdr_place_track_of(&l, &map, &reticked), fdr_place_track_of(&l, &map, &unticked));
	// Placed at the same moment (stamps equal): in the box. Equal tracks: the lower-numbered.
	struct fdr_track_map same = {{"Voice", "Game", NULL, NULL, NULL, NULL}, {7, 7, 0, 0, 0, 0}};
	const struct fdr_place_source at7 = {FDR_SAVED_REST, NULL, 7, 0x3, false};
	result(fdr_place_track_of(&l, &same, &at7) == 1, "tracks: equal stamps: in the box, the lower-numbered track", "%d", fdr_place_track_of(&l, &same, &at7));
	// A split fader's own source is in no box.
	const struct fdr_place_source held = {FDR_SAVED_FADER, "Game", 0, 0x3f, true};
	result(fdr_place_track_of(&l, &map, &held) == 0, "tracks: a split fader's source is in no box", "%d", fdr_place_track_of(&l, &map, &held));
	// Where the window lists it.
	result(fdr_place_listed(&l, &map, -1, FDR_STATE_LOCKED, NULL, 5) == 3 && fdr_place_listed(&l, &map, -1, FDR_STATE_LOCKED, "Alerts", 0) == 3 &&
		       fdr_place_listed(&l, &map, 2, FDR_STATE_TRACK, NULL, 3) == 2,
	       "tracks: listed under its track's fader when that's locked", "");
	// The same rule through fdr_place_effective (no tracks): unchanged.
	idx = fdr_place_effective(&l, FDR_SAVED_REST, NULL, false, &st);
	result(idx == -1 && st == FDR_STATE_REST, "tracks: fdr_place_effective is the no-tracks case", "index %d", idx);
	result(fdr_place_same_name("Music", "mUSIC") && !fdr_place_same_name("\xc3\x89" "cho", "\xc3\xa9" "cho") && !fdr_place_same_name(NULL, "x"),
	       "tracks: names compare as the plugin does (ASCII case only)", "");
}

// A track's box (Josh, Dec 11): while a track is on a fader, every source ticked for it plays
// there, whatever its own placement says, including one ticked later.
static void boxes(void)
{
	const char *const names[] = {"Voice", "Game", "Music", "Alerts"};
	struct fdr_fader_list l = {names, 4, 3}; // Alerts is past the plan
	struct fdr_track_map map = {{NULL, NULL, "Music", NULL, NULL, NULL}, {0, 0, 5, 0, 0, 0}};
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
		{FDR_SAVED_FADER, "Voice", 0x3, 0, FDR_STATE_ON_FADER, 0, "not ticked for a boxed track: its own place"},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		enum fdr_state st;
		int track = -1;
		const struct fdr_place_source src = {cases[i].saved, cases[i].name, 1, cases[i].mixers, false};
		int idx = fdr_place_resolve(&l, &map, &src, false, &st, &track);
		char name[160];
		snprintf(name, sizeof(name), "boxes: %s", cases[i].why);
		result(idx == cases[i].want_idx && st == cases[i].want && track == cases[i].want_track, name, "index %d state %s track %d (want %d %s %d)", idx, fdr_state_name(st), track,
		       cases[i].want_idx, fdr_state_name(cases[i].want), cases[i].want_track);
	}
	// The loser must come off even if it had other members or the winner shares its fader.
	struct fdr_track_map shared = {{"Voice", "Music", "Music", "Gone"}, {5, 6, 7, 8}};
	struct fdr_place_source input = {FDR_SAVED_REST, "", 0, 0xf, false, {0}};
	uint32_t broken = 0;
	int owner = fdr_place_plan_member(&l, &shared, &input, false, &broken);
	result(owner == 3 && broken == 3, "boxes: every losing track dissolves, except a missing fader", "owner %d broken %u", owner, broken);
	owner = fdr_place_plan_member(&l, &shared, &input, true, &broken);
	result(!owner && broken == 7, "boxes: no label when a member is beyond the mixer limit", "owner %d broken %u", owner, broken);

	// Taking one out of the box breaks it; onto the box's own fader (any case) it stays.
	result(fdr_place_leaves_box(&map, 3, FDR_VALUE_REST, "") && fdr_place_leaves_box(&map, 3, FDR_VALUE_FADER, "Voice") && !fdr_place_leaves_box(&map, 3, FDR_VALUE_FADER, "music") &&
		       !fdr_place_leaves_box(&map, 0, FDR_VALUE_REST, "") && !fdr_place_leaves_box(&map, 2, FDR_VALUE_REST, "") && !fdr_place_leaves_box(NULL, 3, FDR_VALUE_REST, ""),
	       "boxes: what takes a source out of its box", "");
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
		{"x:new", FDR_REJECT_BAD_VALUE, FDR_VALUE_INVALID, -1},
		{"x:keep", FDR_REJECT_BAD_VALUE, FDR_VALUE_INVALID, -1},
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
