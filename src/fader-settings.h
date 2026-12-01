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
#pragma once
#include <obs.h>
#include "uplink.h"

#define S_FADERS "faders" // editable list: [{"value":"Voice"},…]
void fdr_clean_name(const char *name, char out[FDR_STEM_NAME_MAX]);
int fader_names(obs_data_t *s, char names[][FDR_STEM_NAME_MAX], int max);
obs_data_array_t *names_array(const char *const *names, int n);
