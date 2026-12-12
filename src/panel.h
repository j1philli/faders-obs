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
// What Tools → Faders' window reads and does (src/plugin-main.c). Everything here runs on OBS's
// UI thread. The headless tests call the same functions through faders_panel* procedures.
//
// The window reads one snapshot, as JSON (src/ui/model.cpp parses it):
//   version, status {tone, title, detail (HTML), meta (HTML), fine, live},
//   callouts [{id, tone, title (HTML), body (HTML)}],
//   settings {enabled, key, only_live}, plan ("free"/"pro"/"studio"/""), allowance (0 = not
//   known), max_faders,
//   faders [{name, locked, unlock_plan ("Pro"/"Studio"/""), split_gate ("" = may split, else
//   why not)}],
//   split {fader, index, on, why, track, twitch (uuid), youtube (uuid), info (HTML), warnings (HTML)},
//   sources [{uuid, name, kind, kind_name, saved ("rest"/a fader), saved_kind, state, lane, platform,
//   tracks, via_track (the track whose box it's in, 0 = none), monitor_only, scenes [names]}], unmixed
// A source's lane is the fader it's listed under (where it was put, also when that fader is
// locked, the mixer dropped it, or it is the split fader's YouTube source while the split is
// off), or -1 for Everything else. state: "rest", "ok", "track",
// "locked", "deleted", "dropped", "parked", "extra" (placement.h, split.h), "unmixed" (past the
// mixer's limit: always plays in Everything else).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

char *fdr_panel_snapshot(void); // JSON; bfree() it
// A move (placement.h values, plus "tw:<fader>" / "yt:<fader>" for the split fader). False: refused,
// nothing changed, and error says why in words for the window. *undo (bfree it; NULL if nothing
// changed): what the move changed, for fdr_panel_restore.
bool fdr_panel_move(const char *uuid, const char *value, char *error, size_t error_size, char **undo);
// Send the fader's sources to Everything else and take its tracks off in one undoable move.
bool fdr_panel_clear(const char *fader, char *error, size_t error_size, char **undo);
// Put back what a move changed: its *undo from fdr_panel_move, written as it was, unchecked.
bool fdr_panel_restore(const char *undo, char *error, size_t error_size);
// The whole fader list, in order: renaming one in place keeps its sources. False: a name breaks a
// rule (src/names.h), nothing changed.
bool fdr_panel_set_faders(const char *const *names, int n, char *error, size_t error_size);
// "Two sources: one per platform" on or off for a fader.
bool fdr_panel_set_split(const char *fader, bool on, char *error, size_t error_size);
void fdr_panel_set_youtube_track(int track); // 0-6
void fdr_panel_set_key(const char *key);
void fdr_panel_set_enabled(bool on);
void fdr_panel_set_only_live(bool on);
// Meters (src/meters.h): each fader's peak since the last read then Everything else's; returns how
// many, 0 if nothing is running, -1 if the plugin is busy (no new reading: never waits).
int fdr_panel_levels(float *out, int max, bool *running);
// Debug info…: the report (bfree() *report), names and the plugin log switchable, and how many
// audio inputs and log lines are in it. False: *error says why there's none (fail closed).
bool fdr_panel_debug_report(bool names, bool with_log, char **report, const char **error, int *n_sources, int *n_log_lines);
// Meter these sources (the chips on screen), and take their peaks since the last read.
void fdr_panel_watch(const char *const *uuids, int n);
int fdr_panel_source_levels(const char **uuids, float *peaks, int max);

#ifdef __cplusplus
}
#endif
