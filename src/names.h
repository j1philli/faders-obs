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
// The editor and settings loader share the hub's 24 UTF-16 unit budget,
// whitespace rules and Unicode lowercase comparison. An invalid edit is
// refused before the settings loader can truncate it or drop a duplicate.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define FDR_NAME_UNITS 24
#define FDR_NAME_BYTES (FDR_NAME_UNITS * 3)

struct fdr_name_key {
	uint32_t chars[FDR_NAME_UNITS * 2 + 1];
};

// Return the comparison key and write the cleaned display name.
struct fdr_name_key fdr_name_key_for(const char *name, char out[FDR_NAME_BYTES + 1]);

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
// The plan that opens the n-th fader (1-based): Free 3, Pro 4, Studio 8; NULL past 8.
const char *fdr_plan_for_faders(int n);
