// SPDX-License-Identifier: GPL-2.0-or-later
// Called by the real libobs mixtest host after the plugin loads. Only the capture
// backend is synthetic. Use the IDs and flags OBS registers for device captures.
#include <obs-module.h>
#include <stdio.h>
#include <string.h>
#include "../src/mixer.h"
#include "panel-model.h"

static const char *name(void *unused) { return "Cable"; }
static void *create(obs_data_t *settings, obs_source_t *source) { return source; }
static void destroy(void *unused) {}

static void set_fader(obs_source_t *source, const char *fader)
{
	obs_data_t *settings = obs_source_get_private_settings(source);
	obs_data_set_string(settings, FDR_FADER_SETTING, fader);
	obs_data_release(settings);
}

// Tools → Faders lists both cables under Voice and every "Other input" under Game, wherever OBS
// keeps them (a global audio channel, a hidden group in an inactive nested scene) and however many
// there are.
static bool count_other_inputs(obs_data_t *s, void *param)
{
	int *n = param;
	*n += strncmp(obs_data_get_string(s, "name"), "Other input ", 12) == 0 && obs_data_get_int(s, "lane") == panel_fader("Game");
	return true;
}
static int check(const char *scenario, obs_source_t *mic, obs_source_t *cable, int expected_game_inputs)
{
	panel_read();
	int mic_times = 0, cable_times = 0, game_inputs = 0;
	obs_data_release(panel_source(mic, &mic_times));
	obs_data_release(panel_source(cable, &cable_times));
	int voice = panel_fader("Voice");
	bool mic_ok = mic_times == 1 && panel_lane_of(mic) == voice;
	bool cable_ok = cable_times == 1 && panel_lane_of(cable) == voice;
	panel_each(count_other_inputs, &game_inputs);
	bool ok = voice >= 0 && mic_ok && cable_ok && game_inputs == expected_game_inputs;
	printf("%s  %s: on Voice mic=%d cable=%d (listed %d, %d times; want once each, on Voice), other inputs on Game=%d/%d\n",
	       ok ? "PASS" : "FAIL", scenario, mic_ok, cable_ok, mic_times, cable_times, game_inputs, expected_game_inputs);
	return !ok;
}

int panel_enumeration(void)
{
	struct obs_source_info input = {.id = "wasapi_input_capture", .type = OBS_SOURCE_TYPE_INPUT,
		.output_flags = OBS_SOURCE_AUDIO | OBS_SOURCE_DO_NOT_DUPLICATE, .get_name = name, .create = create, .destroy = destroy};
	obs_register_source(&input);
	input.id = "coreaudio_input_capture";
	obs_register_source(&input);
	obs_source_t *mic = obs_source_create(input.id, "Control mic", NULL, NULL);
	obs_source_t *music = obs_source_create("wasapi_input_capture", "Music cable", NULL, NULL);
	set_fader(mic, "Voice");
	set_fader(music, "Voice");
	int failures = 0;
	for (int channel = 1; channel <= 6; channel++) {
		obs_source_t *old = obs_get_output_source(channel);
		obs_set_output_source(channel, music);
		char scenario[32];
		snprintf(scenario, sizeof(scenario), "global channel %d", channel);
		failures += check(scenario, mic, music, 0);
		obs_set_output_source(channel, old);
		obs_source_release(old);
	}

	obs_scene_t *live = obs_scene_create("Live");
	obs_scene_t *other = obs_scene_create("Other");
	obs_scene_t *nested = obs_scene_create("Nested");
	obs_set_output_source(0, obs_scene_get_source(live));
	obs_scene_add(other, obs_scene_get_source(nested));
	obs_sceneitem_t *group = obs_scene_add_group(nested, "Group");
	obs_sceneitem_t *item = obs_scene_add(obs_sceneitem_group_get_scene(group), music);
	obs_sceneitem_set_visible(item, false);
	obs_source_set_muted(music, true);
	obs_source_set_enabled(music, false);
	obs_source_set_audio_active(music, false);
	obs_source_set_audio_mixers(music, 0);
	failures += check("hidden group input in inactive nested scene", mic, music, 0);
	obs_set_output_source(0, NULL);
	obs_sceneitem_remove(item);
	obs_source_remove(obs_scene_get_source(live));
	obs_source_remove(obs_scene_get_source(other));
	obs_source_remove(obs_scene_get_source(nested));
	obs_scene_release(live);
	obs_scene_release(other);
	obs_scene_release(nested);
	obs_source_release(music);
	obs_wait_for_destroy_queue();

	// The cable made after 249 others: past the properties window's old 128-row cutoff, within the
	// mixer's capacity.
	obs_source_t *padding[249];
	for (size_t i = 0; i < 249; i++) {
		char label[32];
		snprintf(label, sizeof(label), "Other input %u", (unsigned)i);
		padding[i] = obs_source_create(input.id, label, NULL, NULL);
		set_fader(padding[i], "Game");
	}
	music = obs_source_create("wasapi_input_capture", "Music cable", NULL, NULL);
	set_fader(music, "Voice");
	failures += check("assigned input beyond 128", mic, music, 249);
	obs_source_release(music);
	for (size_t i = 0; i < 249; i++)
		obs_source_release(padding[i]);
	obs_source_release(mic);
	return failures;
}
