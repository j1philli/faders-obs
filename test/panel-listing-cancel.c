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
// faders-panel-listing-cancel: the settings put back as they were (what OBS's Cancel, Discard and
// Undo did to the old properties window's copy) after a move in the window moves nothing else.
//
// A source's place is its own private setting, never a key in the plugin's settings: putting the
// settings back to an earlier copy must leave every source where the window last put it.
#include "panel-listing.h"

int main(void)
{
	obs_source_t *settings_source = panel_start("Voice,Game,Music");
	if (!settings_source)
		return 1;

	// Voice has two sources (a mic and a music cable, both put on it), Game one.
	obs_source_t *mic = cable("Mic", "{0.0.1.00000000}.{6f1c0a3e-0000-4000-8000-000000000001}");
	place(mic, "Voice");
	obs_source_t *other = cable("Discord cable", "{0.0.1.00000000}.{6f1c0a3e-0000-4000-8000-000000000002}");
	place(other, "Game");
	obs_source_t *music = cable("Music (VB-Cable)", "{0.0.1.00000000}.{6f1c0a3e-0000-4000-8000-000000000003}");
	place(music, "Voice");

	panel_read();
	obs_data_t *at_open = obs_data_create();
	obs_data_t *cur = obs_source_get_settings(settings_source);
	obs_data_apply(at_open, cur); // a copy, taken before the change
	char before[512];
	snprintf(before, sizeof(before), "Voice [%s] Game [%s]", block("Voice"), block("Game"));
	// Take the mic off Voice in the window.
	bool removed = panel_move(mic, "x:rest");
	panel_read();
	char after_remove[512];
	snprintf(after_remove, sizeof(after_remove), "Voice [%s]", block("Voice"));
	// The settings put back to the copy.
	obs_data_clear(cur);
	obs_source_update(settings_source, at_open);
	obs_data_release(cur);
	obs_data_release(at_open);
	panel_read();
	result(removed && strcmp(placed(mic), "") == 0 && strcmp(placed(music), "Voice") == 0 && strcmp(placed(other), "Game") == 0 && in_block("Voice", "Music (VB-Cable)") && in_block("Game", "Discord cable") &&
		       panel_in_rest("Mic"),
	       "cancel: old settings put back after a removal move nothing", "before %s; after removing Mic %s; after Voice [%s] Game [%s]; stored: Mic \"%s\", Music %s, Discord cable %s", before, after_remove,
	       block("Voice"), block("Game"), placed(mic), placed(music), placed(other));

	obs_source_release(mic);
	obs_source_release(other);
	obs_source_release(music);
	return panel_end(settings_source);
}
