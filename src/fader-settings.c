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
#include "names.h"
#include <stdio.h>
#include <string.h>

_Static_assert(FDR_STEM_NAME_MAX == FDR_NAME_BYTES + 1, "wire and editor name capacities must match");

void fdr_clean_name(const char *name, char out[FDR_STEM_NAME_MAX])
{
	fdr_name_key_for(name, out);
}

int fader_names(obs_data_t *s, char names[][FDR_STEM_NAME_MAX], int max)
{
	obs_data_array_t *arr = obs_data_get_array(s, S_FADERS);
	int n = 0;
	struct fdr_name_key keys[FDR_MAX_FADERS + 1];
	char tmp[FDR_STEM_NAME_MAX];
	keys[0] = fdr_name_key_for("Everything else", tmp);
	if (max > FDR_MAX_FADERS)
		max = FDR_MAX_FADERS;
	size_t count = arr ? obs_data_array_count(arr) : 0;
	for (size_t i = 0; i < count && n < max; i++) {
		obs_data_t *item = obs_data_array_item(arr, i);
		const char *v = obs_data_get_string(item, "value");
		// Trim, cap the length, skip blanks and duplicates (names identify faders).
		struct fdr_name_key key = fdr_name_key_for(v, tmp);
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
