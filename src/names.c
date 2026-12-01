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
#include "names.h"
#include "placement.h"

#include <ctype.h>
#include <string.h>

int fdr_name_units(const char *s)
{
	int units = 0;
	for (; s && *s; s++) {
		unsigned char c = (unsigned char)*s;
		if ((c & 0xc0) == 0x80)
			continue; // a continuation byte
		units += c >= 0xf0 ? 2 : 1;
	}
	return units;
}

// a and b equal, ASCII case ignored, with outer spaces of each ignored.
static bool same(const char *a, size_t alen, const char *b)
{
	while (*b == ' ')
		b++;
	size_t blen = strlen(b);
	while (blen > 0 && b[blen - 1] == ' ')
		blen--;
	if (alen != blen)
		return false;
	for (size_t i = 0; i < alen; i++)
		if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
			return false;
	return true;
}

enum fdr_name_problem fdr_name_check(const char *name, const char *const *others, int n_others)
{
	if (!name)
		return FDR_NAME_EMPTY;
	while (*name == ' ')
		name++;
	size_t len = strlen(name);
	while (len > 0 && name[len - 1] == ' ')
		len--;
	if (len == 0)
		return FDR_NAME_EMPTY;
	int units = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)name[i];
		if ((c & 0xc0) != 0x80)
			units += c >= 0xf0 ? 2 : 1;
	}
	if (units > FDR_NAME_UNITS)
		return FDR_NAME_TOO_LONG;
	if (same(name, len, FDR_REST_NAME))
		return FDR_NAME_RESERVED;
	for (int i = 0; i < n_others; i++)
		if (others[i] && same(name, len, others[i]))
			return FDR_NAME_TAKEN;
	return FDR_NAME_OK;
}

const char *fdr_name_problem_text(enum fdr_name_problem p)
{
	switch (p) {
	case FDR_NAME_EMPTY:
		return "Give the fader a name.";
	case FDR_NAME_TOO_LONG:
		return "Names can be up to 24 characters (an emoji counts as 2).";
	case FDR_NAME_TAKEN:
		return "There's already a fader with that name.";
	case FDR_NAME_RESERVED:
		return "\"Everything else\" is always there: pick another name.";
	default:
		return "";
	}
}

const char *fdr_plan_for_faders(int n)
{
	return n <= 3 ? "Free" : n <= 4 ? "Pro" : n <= 8 ? "Partner" : NULL;
}
