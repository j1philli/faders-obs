/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// The OBS the plugin runs in (src/obs-version.h): 32.2 or newer, because Tools → Faders is built
// against the Qt 6.11 that OBS 32.2 ships (OBS 32.1 and older ship Qt 6.8). No OBS needed.
#include <stdio.h>
#include <string.h>
#include "obs-version.h"

static int fails;
#define CHECK(cond)                                         \
	do {                                                \
		if (cond) {                                 \
			printf("PASS: %s\n", #cond);        \
		} else {                                    \
			printf("FAIL: %s (line %d)\n", #cond, __LINE__); \
			fails++;                            \
		}                                           \
	} while (0)

// libobs's own encoding (util/c99defs.h MAKE_SEMANTIC_VERSION, what obs_get_version() returns).
#define V(major, minor, patch) (((unsigned)(major) << 24) | ((unsigned)(minor) << 16) | (unsigned)(patch))

int main(void)
{
	CHECK(strcmp(FDR_OBS_MIN_STR, "32.2") == 0);
	CHECK(fdr_obs_supported(V(32, 2, 0)));
	CHECK(fdr_obs_supported(V(32, 2, 2)));
	CHECK(fdr_obs_supported(V(32, 3, 0)));
	CHECK(fdr_obs_supported(V(33, 0, 2)));
	CHECK(fdr_obs_supported(V(34, 0, 0)));
	CHECK(!fdr_obs_supported(V(32, 1, 9)));
	CHECK(!fdr_obs_supported(V(32, 0, 4)));
	CHECK(!fdr_obs_supported(V(31, 1, 2)));
	CHECK(!fdr_obs_supported(V(30, 2, 3)));
	CHECK(!fdr_obs_supported(0));
	printf("%d failed\n", fails);
	return fails ? 1 : 0;
}
