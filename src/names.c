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

static int ascii_lower(unsigned char c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

// a and b equal, ASCII case ignored (whatever the C locale), with outer spaces of each ignored.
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
		if (ascii_lower((unsigned char)a[i]) != ascii_lower((unsigned char)b[i]))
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
	// Whole UTF-8 characters only, no control characters (the plugin would drop them when saving,
	// and the name would change under the streamer).
	int units = 0;
	for (size_t i = 0; i < len;) {
		unsigned char c = (unsigned char)name[i];
		size_t bytes = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 0;
		if (!bytes || i + bytes > len || c < 0x20 || c == 0x7f)
			return FDR_NAME_INVALID;
		for (size_t k = 1; k < bytes; k++)
			if (((unsigned char)name[i + k] & 0xc0) != 0x80)
				return FDR_NAME_INVALID;
		units += bytes == 4 ? 2 : 1;
		i += bytes;
	}
	if (units > FDR_NAME_UNITS || len > FDR_NAME_BYTES)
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
		return "Names can be up to 24 characters (an emoji counts as 2; with emoji or accented letters, fewer fit).";
	case FDR_NAME_TAKEN:
		return "There's already a fader with that name.";
	case FDR_NAME_INVALID:
		return "Names can't have tabs, line breaks or other control characters.";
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
