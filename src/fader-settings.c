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
#include "fader-settings.h"
#include "mixer.h"
#include <stdio.h>
#include <string.h>

// A fader name as it goes on the wire (PROTOCOL.md): no control characters, no outer spaces, at
// most 24 characters the way the hub counts them (UTF-16 units, so an emoji is two), cut between
// characters, never inside one.
#define NAME_UNITS 24
static int clean_name(const char *v, char out[FDR_STEM_NAME_MAX], uint32_t chars[NAME_UNITS])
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
		if (units + u > NAME_UNITS || len + bytes >= FDR_STEM_NAME_MAX)
			break;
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

struct name_key {
	uint32_t chars[NAME_UNITS * 2 + 1];
};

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

static struct name_key name_key(const char *name, char out[FDR_STEM_NAME_MAX])
{
	struct name_key key = {0};
	uint32_t chars[NAME_UNITS];
	int n = clean_name(name, out, chars), i = 0;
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

void fdr_clean_name(const char *name, char out[FDR_STEM_NAME_MAX])
{
	uint32_t chars[NAME_UNITS];
	clean_name(name, out, chars);
}

int fader_names(obs_data_t *s, char names[][FDR_STEM_NAME_MAX], int max)
{
	obs_data_array_t *arr = obs_data_get_array(s, S_FADERS);
	int n = 0;
	struct name_key keys[FDR_MAX_FADERS + 1];
	char tmp[FDR_STEM_NAME_MAX];
	keys[0] = name_key("Everything else", tmp);
	if (max > FDR_MAX_FADERS)
		max = FDR_MAX_FADERS;
	size_t count = arr ? obs_data_array_count(arr) : 0;
	for (size_t i = 0; i < count && n < max; i++) {
		obs_data_t *item = obs_data_array_item(arr, i);
		const char *v = obs_data_get_string(item, "value");
		// Trim, cap the length, skip blanks and duplicates (names identify faders).
		struct name_key key = name_key(v, tmp);
		bool dup = false;
		for (int j = 0; j <= n; j++)
			dup = dup || !memcmp(&key, &keys[j], sizeof(key));
		if (*tmp && !dup) {
			snprintf(names[n++], FDR_STEM_NAME_MAX, "%s", tmp);
			keys[n] = key;
		}
		obs_data_release(item);
	}
	obs_data_array_release(arr);
	return n;
}

obs_data_array_t *names_array(const char *const *names, int n)
{
	obs_data_array_t *arr = obs_data_array_create();
	for (int i = 0; i < n; i++) {
		obs_data_t *item = obs_data_create();
		obs_data_set_string(item, "value", names[i]);
		obs_data_array_push_back(arr, item);
		obs_data_release(item);
	}
	return arr;
}
