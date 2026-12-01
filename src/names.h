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
// Fader names as Tools → Faders checks one the streamer typed, without OBS (so the window and its
// tests use the same rules): at most 24 UTF-16 units, the way the hub counts them (an emoji is
// two), and at most 31 bytes of UTF-8, what the plugin stores (FDR_STEM_NAME_MAX), so accented
// letters and emoji fit fewer; unique, ignoring ASCII case (as the plugin matches names); never
// "Everything else"; not blank; no control characters or broken UTF-8. Outer spaces don't count.
// A name that breaks a rule is refused with the rule, never cut to fit.
#pragma once
#include <stdbool.h>

#define FDR_NAME_UNITS 24
#define FDR_NAME_BYTES 31 // = FDR_STEM_NAME_MAX - 1 (uplink.h)

enum fdr_name_problem {
	FDR_NAME_OK,
	FDR_NAME_EMPTY,
	FDR_NAME_TOO_LONG,
	FDR_NAME_TAKEN,
	FDR_NAME_RESERVED,
	FDR_NAME_INVALID, // control characters or broken UTF-8
};

// `others`: the other faders' names (n_others of them; NULL when 0).
enum fdr_name_problem fdr_name_check(const char *name, const char *const *others, int n_others);
// The rule a name broke, as the window says it ("" for FDR_NAME_OK).
const char *fdr_name_problem_text(enum fdr_name_problem p);
// UTF-16 units in a UTF-8 string.
int fdr_name_units(const char *utf8);
// The plan that opens the n-th fader (1-based): Free 3, Pro 4, Partner 8; NULL past 8.
const char *fdr_plan_for_faders(int n);
