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

// A fader name as it goes on the wire (PROTOCOL.md): no control characters, no outer spaces, at
// most 24 characters the way the hub counts them (UTF-16 units, so an emoji is two), cut between
// characters, never inside one.
static int clean_name(const char *v, char out[FDR_NAME_BYTES + 1], uint32_t chars[FDR_NAME_UNITS], bool *too_long)
{
	size_t len = 0, kept = 0;
	int units = 0, count = 0, visible = 0;
	while (*v) {
		unsigned char c = (unsigned char)*v;
		size_t bytes = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 0;
		bool whole = bytes > 0;
		for (size_t i = 1; i < bytes && whole; i++)
			whole = ((unsigned char)v[i] & 0xc0) == 0x80;
		if (!whole) { // not UTF-8: skip the byte
			v++;
			continue;
		}
		if (c < 0x20) { // control characters are dropped
			v++;
			continue;
		}
		// Match String.trim() on the hub, including NBSP and the byte-order mark.
		uint32_t cp = bytes == 1 ? c : c & (0x7f >> bytes);
		for (size_t i = 1; i < bytes; i++)
			cp = (cp << 6) | ((unsigned char)v[i] & 63);
		bool space = cp == 0x20 || cp == 0xa0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200a) ||
			     cp == 0x2028 || cp == 0x2029 || cp == 0x202f || cp == 0x205f || cp == 0x3000 || cp == 0xfeff;
		if (space && !len) {
			v += bytes;
			continue;
		}
		int u = bytes == 4 ? 2 : 1;
		if (units + u > FDR_NAME_UNITS || len + bytes > FDR_NAME_BYTES) {
			// Outer whitespace never consumes the typing budget.
			if (space) {
				v += bytes;
				continue;
			}
			if (too_long)
				*too_long = true;
			break;
		}
		memcpy(out + len, v, bytes);
		len += bytes;
		chars[count++] = cp;
		if (!space) {
			kept = len;
			visible = count;
		}
		units += u;
		v += bytes;
	}
	out[kept] = 0;
	return visible;
}

// Compare the same Unicode lowercase keys on macOS and Windows. The user's
// locale must not change which layouts the hub will accept.
#include "lowercase.inc"

static uint32_t lowercase(uint32_t cp)
{
	size_t lo = 0, hi = sizeof(ranges) / sizeof(*ranges);
	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		if (cp < ranges[mid].first)
			hi = mid;
		else if (cp > ranges[mid].last)
			lo = mid + 1;
		else
			return (cp - ranges[mid].first) % ranges[mid].step ? cp : cp + ranges[mid].delta;
	}
	return cp;
}

// Unicode Final_Sigma ignores combining marks and other case-ignorable scalars.
static bool cased_neighbor(const uint32_t *chars, int n, int pos, int step)
{
	for (pos += step; pos >= 0 && pos < n; pos += step) {
		size_t lo = 0, hi = sizeof(sigma_context) / sizeof(*sigma_context);
		while (lo + 1 < hi) {
			size_t mid = (lo + hi) / 2;
			if ((sigma_context[mid] >> 2) <= chars[pos])
				lo = mid;
			else
				hi = mid;
		}
		int kind = sigma_context[lo] & 3;
		if (kind != 2)
			return kind == 1;
	}
	return false;
}

static struct fdr_name_key lowercase_key(const uint32_t *chars, int n)
{
	struct fdr_name_key key = {0};
	int i = 0;
	for (int j = 0; j < n; j++) {
		uint32_t cp = chars[j];
		if (cp == 0x130) { // LATIN CAPITAL LETTER I WITH DOT ABOVE
			key.chars[i++] = 'i';
			key.chars[i++] = 0x307;
		} else if (cp == 0x3a3 && cased_neighbor(chars, n, j, -1) && !cased_neighbor(chars, n, j, 1)) {
			key.chars[i++] = 0x3c2;
		} else {
			key.chars[i++] = lowercase(cp);
		}
	}
	return key;
}

struct fdr_name_key fdr_name_key_for(const char *name, char out[FDR_NAME_BYTES + 1])
{
	uint32_t chars[FDR_NAME_UNITS];
	int count = clean_name(name, out, chars, NULL);
	return lowercase_key(chars, count);
}

enum fdr_name_problem fdr_name_check(const char *name, const char *const *others, int n_others)
{
	if (!name)
		return FDR_NAME_EMPTY;
	size_t len = strlen(name);
	// Whole UTF-8 characters only, no control characters (the plugin would drop them when saving,
	// and the name would change under the streamer).
	for (size_t i = 0; i < len;) {
		unsigned char c = (unsigned char)name[i];
		size_t bytes = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 0;
		if (!bytes || i + bytes > len || c < 0x20 || c == 0x7f)
			return FDR_NAME_INVALID;
		for (size_t k = 1; k < bytes; k++)
			if (((unsigned char)name[i + k] & 0xc0) != 0x80)
				return FDR_NAME_INVALID;
		i += bytes;
	}
	char display[FDR_NAME_BYTES + 1];
	uint32_t chars[FDR_NAME_UNITS];
	bool too_long = false;
	int count = clean_name(name, display, chars, &too_long);
	if (too_long)
		return FDR_NAME_TOO_LONG;
	if (!*display)
		return FDR_NAME_EMPTY;
	struct fdr_name_key key = lowercase_key(chars, count);
	struct fdr_name_key other = fdr_name_key_for(FDR_REST_NAME, display);
	if (!memcmp(&key, &other, sizeof(key)))
		return FDR_NAME_RESERVED;
	for (int i = 0; i < n_others; i++) {
		if (!others[i])
			continue;
		other = fdr_name_key_for(others[i], display);
		if (!memcmp(&key, &other, sizeof(key)))
			return FDR_NAME_TAKEN;
	}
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
	return n <= 3 ? "Free" : n <= 4 ? "Pro" : n <= 8 ? "Studio" : NULL;
}
