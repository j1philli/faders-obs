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
// The oldest OBS the plugin runs in. Tools → Faders is a Qt window built against the Qt OBS
// ships, Qt 6.11, which OBS 32.2 and newer ship (OBS 32.1 and older: Qt 6.8, which can't load
// it). README, PROTOCOL and both installers say the same (test/check-min-obs.cmake).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define FDR_OBS_MIN_MAJOR 32
#define FDR_OBS_MIN_MINOR 2
#define FDR_OBS_MIN_STR "32.2"

// v as obs_get_version() returns it (libobs's MAKE_SEMANTIC_VERSION: major << 24 | minor << 16 | patch).
static inline bool fdr_obs_supported(uint32_t v)
{
	return v >= (((uint32_t)FDR_OBS_MIN_MAJOR << 24) | ((uint32_t)FDR_OBS_MIN_MINOR << 16));
}
