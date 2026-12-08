/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// faders-panel <scenario>: what Tools → Faders' window reads and does, through the real plugin
// (headless: real libobs, no hub, no Qt). The window reads one snapshot (faders_panel, JSON) and
// changes things with the faders_panel_* procedures; these are those calls.
//
//   model     every audio input once, NEW in Everything else, lanes, locked faders and their plan
//   moves     by uuid, checked: refusals say why and change nothing; Keep here clears NEW; Undo
//   faders    rename (sources follow), add, remove, reorder; bad names refused, nothing changed
//   split     the split fader: gated, its two slots, platform picks, a plain move refused
//   settings  key, on/off and "only while live" apply at once
//   changes   the window is told when sources or placements change, coalesced
//   nodialog  the old OBS properties window is gone: none of its procedures, no properties
//   tracks    each source says which OBS tracks it's ticked for, the snapshot says which one OBS
//             streams, and ticking a track tells the window (Show → Tracks lists them)
#include "harness.h"

// "<saved>|<state>|<lane>" of a source as the window sees it, e.g. "new|new|-1", "Voice|ok|0".
static const char *row(const char *name)
{
	static char bufs[8][160];
	static int next;
	char *out = bufs[next++ % 8];
	obs_data_t *p = panel();
	obs_data_t *s = source_in(p, name);
	if (s)
		snprintf(out, sizeof(bufs[0]), "%s|%s|%lld", obs_data_get_string(s, "saved"), obs_data_get_string(s, "state"), obs_data_get_int(s, "lane"));
	else
		snprintf(out, sizeof(bufs[0]), "(not listed)");
	obs_data_release(s);
	obs_data_release(p);
	return out;
}
static const char *uuid(obs_source_t *s)
{
	return obs_source_get_uuid(s);
}

static char error[512];
static bool move(obs_source_t *s, const char *value)
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "uuid", s ? uuid(s) : "no-such-uuid");
	calldata_set_string(&cd, "value", value);
	bool ok = call("faders_panel_move", &cd) && calldata_bool(&cd, "ok");
	snprintf(error, sizeof(error), "%s", calldata_string(&cd, "error") ? calldata_string(&cd, "error") : "");
	calldata_free(&cd);
	return ok;
}
static bool set_faders(const char *names) // "\n"-joined
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "names", names);
	bool ok = call("faders_panel_set_faders", &cd) && calldata_bool(&cd, "ok");
	snprintf(error, sizeof(error), "%s", calldata_string(&cd, "error") ? calldata_string(&cd, "error") : "");
	calldata_free(&cd);
	return ok;
}
static bool set_split(const char *fader, bool on)
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "fader", fader);
	calldata_set_bool(&cd, "on", on);
	bool ok = call("faders_panel_set_split", &cd) && calldata_bool(&cd, "ok");
	snprintf(error, sizeof(error), "%s", calldata_string(&cd, "error") ? calldata_string(&cd, "error") : "");
	calldata_free(&cd);
	return ok;
}
static void set(const char *what, const char *value)
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "what", what);
	calldata_set_string(&cd, "value", value);
	call("faders_panel_set", &cd);
	calldata_free(&cd);
}
static const char *fader_names(void)
{
	static char out[512];
	out[0] = 0;
	obs_data_t *p = panel();
	obs_data_array_t *arr = obs_data_get_array(p, "faders");
	for (size_t i = 0; arr && i < obs_data_array_count(arr); i++) {
		obs_data_t *f = obs_data_array_item(arr, i);
		snprintf(out + strlen(out), sizeof(out) - strlen(out), "%s%s%s", i ? "," : "", obs_data_get_string(f, "name"), obs_data_get_bool(f, "locked") ? "(locked)" : "");
		obs_data_release(f);
	}
	obs_data_array_release(arr);
	obs_data_release(p);
	return out;
}
static const char *status_text(void)
{
	static char out[512];
	calldata_t cd = {0};
	call("faders_status", &cd);
	snprintf(out, sizeof(out), "%s", calldata_string(&cd, "status") ? calldata_string(&cd, "status") : "");
	calldata_free(&cd);
	return out;
}

static void scenario_model(void)
{
	configure("Voice,Game,Music,Discord", false);
	obs_source_t *mic = make("wasapi_input_capture", "Mic");
	obs_source_t *game = make("game_capture", "Game Capture");
	obs_source_t *alert = make("browser_source", "Alert Box");
	obs_source_t *talk = make("ffmpeg_source", "Discord call");
	place(mic, "Voice");
	place(alert, "");
	place(talk, "Discord");
	obs_data_t *p = panel();
	result(count_of(p, "sources") == 4, "model 1 every audio input is listed once", "%zu listed (want 4)", count_of(p, "sources"));
	result(!strcmp(row("Game Capture"), "new|new|-1"), "model 2 a source never placed is NEW in Everything else", "%s", row("Game Capture"));
	result(!strcmp(row("Mic"), "Voice|ok|0"), "model 3 a placed source is in its fader's lane", "%s", row("Mic"));
	result(!strcmp(row("Alert Box"), "rest|rest|-1"), "model 4 placed in Everything else, not NEW", "%s", row("Alert Box"));
	obs_data_t *g = source_in(p, "Game Capture");
	result(g && !strcmp(obs_data_get_string(g, "uuid"), uuid(game)) && !strcmp(obs_data_get_string(g, "kind"), "game_capture") && *obs_data_get_string(g, "kind_name"),
	       "model 5 sources carry their uuid, kind and kind's name", "%s / %s", g ? obs_data_get_string(g, "kind") : "-", g ? obs_data_get_string(g, "kind_name") : "-");
	obs_data_release(g);
	obs_data_t *st = obs_data_get_obj(p, "status");
	result(st && *obs_data_get_string(st, "title"), "model 6 the status card's title", "\"%s\"", st ? obs_data_get_string(st, "title") : "");
	obs_data_release(st);
	obs_data_t *settings = obs_data_get_obj(p, "settings");
	result(settings && obs_data_get_bool(settings, "only_live") && obs_data_get_bool(settings, "enabled"), "model 7 settings for the window", "only_live %d", settings ? obs_data_get_bool(settings, "only_live") : -1);
	obs_data_release(settings);
	obs_data_release(p);

	drop(mic);
	drop(game);
	drop(alert);
	drop(talk);
}

// A plan with 3 faders, remembered for the key as the hub's hello leaves it.
static const char *FREE_SETTINGS = "{\"enabled\":true,\"server\":\"ws://127.0.0.1:9/ingest/panel\",\"key\":\"fdr_test_panelLKEY12\",\"only_live\":true,"
				   "\"faders\":[{\"value\":\"Voice\"},{\"value\":\"Game\"},{\"value\":\"Music\"},{\"value\":\"Discord\"},{\"value\":\"Effects\"}],"
				   "\"account\":\"testchannel\",\"account_key\":\"LKEY12\",\"account_plan\":\"free\",\"account_faders\":3,\"account_platforms\":\"twitch\"}";

// A Studio channel whose agreed allowance is under 8 (staff can set it): a fader past it isn't
// "needs Studio" (it's on Studio already), just not in the plan.
static void scenario_lockedstudio(void)
{
	if (!start("panel-lockedstudio", "{\"enabled\":true,\"server\":\"ws://127.0.0.1:9/ingest/panel\",\"key\":\"fdr_test_panelSKEY12\",\"only_live\":true,"
					 "\"faders\":[{\"value\":\"A\"},{\"value\":\"B\"},{\"value\":\"C\"},{\"value\":\"D\"},{\"value\":\"E\"},{\"value\":\"F\"}],"
					 "\"account\":\"testchannel\",\"account_key\":\"SKEY12\",\"account_plan\":\"studio\",\"account_faders\":5,\"account_platforms\":\"twitch\"}"))
		return;
	obs_data_t *p = panel();
	obs_data_array_t *faders = obs_data_get_array(p, "faders");
	obs_data_t *sixth = obs_data_array_item(faders, 5);
	result(obs_data_get_bool(sixth, "locked") && !*obs_data_get_string(sixth, "unlock_plan"), "lockedstudio 1 on Studio, the sixth isn't \"needs Studio\"", "locked %d, \"%s\"",
	       obs_data_get_bool(sixth, "locked"), obs_data_get_string(sixth, "unlock_plan"));
	obs_data_release(sixth);
	obs_data_array_release(faders);
	obs_data_release(p);
}

static void scenario_locked(void)
{
	if (!start("panel-locked", FREE_SETTINGS))
		return;
	obs_source_t *mic = make("wasapi_input_capture", "Mic");
	obs_source_t *talk = make("ffmpeg_source", "Discord call");
	place(talk, "Discord");
	result(!strcmp(fader_names(), "Voice,Game,Music,Discord(locked),Effects(locked)"), "locked 1 faders past the plan are locked", "%s", fader_names());
	obs_data_t *p = panel();
	obs_data_array_t *faders = obs_data_get_array(p, "faders");
	obs_data_t *discord = obs_data_array_item(faders, 3);
	result(!strcmp(obs_data_get_string(discord, "unlock_plan"), "Pro"), "locked 2 says which plan opens it", "\"%s\" (want Pro)", obs_data_get_string(discord, "unlock_plan"));
	obs_data_t *effects = obs_data_array_item(faders, 4);
	result(!strcmp(obs_data_get_string(effects, "unlock_plan"), "Studio"), "locked 3 the fifth needs Studio", "\"%s\"", obs_data_get_string(effects, "unlock_plan"));
	obs_data_release(discord);
	obs_data_release(effects);
	obs_data_array_release(faders);
	result(obs_data_get_int(p, "allowance") == 3 && !strcmp(obs_data_get_string(p, "plan"), "free"), "locked 4 the plan and allowance", "%s, %lld", obs_data_get_string(p, "plan"), obs_data_get_int(p, "allowance"));
	obs_data_release(p);
	result(!strcmp(row("Discord call"), "Discord|locked|3"), "locked 5 a source on a locked fader stays under it", "%s", row("Discord call"));
	bool ok = move(mic, "f:Discord");
	result(!ok && strstr(error, "isn't in your plan") && !strcmp(row("Mic"), "new|new|-1"), "locked 6 a move to a locked fader is refused and says why", "ok %d, \"%s\", %s", ok, error, row("Mic"));
	drop(mic);
	drop(talk);
}

static void scenario_moves(void)
{
	configure("Voice,Game,Music", false);
	obs_source_t *mic = make("wasapi_input_capture", "Mic");
	obs_source_t *spotify = make("wasapi_process_output_capture", "Spotify");
	bool ok = move(mic, "f:Voice");
	result(ok && !strcmp(row("Mic"), "Voice|ok|0"), "moves 1 by uuid onto a fader", "ok %d, %s, \"%s\"", ok, row("Mic"), error);
	ok = move(mic, "f:Nope");
	result(!ok && *error && !strcmp(row("Mic"), "Voice|ok|0"), "moves 2 to a fader that isn't there: refused, nothing changes", "ok %d, \"%s\", %s", ok, error, row("Mic"));
	ok = move(spotify, "x:rest");
	result(ok && !strcmp(row("Spotify"), "rest|rest|-1"), "moves 3 Keep here: placed in Everything else, not NEW", "%s", row("Spotify"));
	ok = move(spotify, "x:new");
	result(ok && !strcmp(row("Spotify"), "new|new|-1"), "moves 4 Undo of a keep: NEW again", "%s", row("Spotify"));
	ok = move(NULL, "f:Voice");
	result(!ok && *error, "moves 5 a source that's gone: refused", "\"%s\"", error);
	// Removed in OBS while something still holds it (a drag that started before): refused too.
	obs_source_t *gone = make("ffmpeg_source", "Gone");
	char gone_uuid[64];
	snprintf(gone_uuid, sizeof(gone_uuid), "%s", uuid(gone));
	obs_source_remove(gone);
	calldata_t cd = {0};
	calldata_set_string(&cd, "uuid", gone_uuid);
	calldata_set_string(&cd, "value", "f:Voice");
	call("faders_panel_move", &cd);
	ok = calldata_bool(&cd, "ok");
	calldata_free(&cd);
	result(!ok, "moves 5b a source removed in OBS (still referenced): refused", "ok %d", ok);
	obs_source_release(gone);
	ok = move(mic, "bogus");
	result(!ok && !strcmp(row("Mic"), "Voice|ok|0"), "moves 6 not a placement value: refused", "\"%s\"", error);
	drop(mic);
	drop(spotify);
}

static void scenario_faders(void)
{
	configure("Voice,Game,Music", false);
	obs_source_t *mic = make("wasapi_input_capture", "Mic");
	place(mic, "Voice");
	bool ok = set_faders("Mic & chat\nGame\nMusic");
	result(ok && !strcmp(fader_names(), "Mic & chat,Game,Music") && !strcmp(row("Mic"), "Mic & chat|ok|0"), "faders 1 a rename keeps the fader's sources", "%s, %s", fader_names(), row("Mic"));
	ok = set_faders("Mic & chat\ngame\nMusic\nGame");
	result(!ok && strstr(error, "already") && !strcmp(fader_names(), "Mic & chat,Game,Music"), "faders 2 a duplicate name is refused, nothing changes", "\"%s\", %s", error, fader_names());
	ok = set_faders("Everything else\nGame\nMusic");
	result(!ok && !strcmp(fader_names(), "Mic & chat,Game,Music"), "faders 3 \"Everything else\" is refused", "\"%s\"", error);
	ok = set_faders("abcdefghijklmnopqrstuvwxy\nGame\nMusic");
	result(!ok && strstr(error, "24"), "faders 4 a name over 24 characters is refused (not cut)", "\"%s\", %s", error, fader_names());
	ok = set_faders("Mic & chat\nGame\nMusic\nEffects");
	result(ok && !strcmp(fader_names(), "Mic & chat,Game,Music,Effects"), "faders 5 add a fader", "%s", fader_names());
	ok = set_faders("Game\nMusic\nEffects");
	result(ok && !strcmp(row("Mic"), "Mic & chat|deleted|-1"), "faders 6 remove a fader: its sources play in Everything else, choice kept", "%s", row("Mic"));
	ok = set_faders("Game\nMusic\nEffects\nMic & chat");
	result(ok && !strcmp(row("Mic"), "Mic & chat|ok|3"), "faders 7 add it back: its sources return", "%s", row("Mic"));
	// Reorder: a swap moves no source onto another fader.
	obs_source_t *game = make("game_capture", "Game Capture");
	place(game, "Game");
	ok = set_faders("Music\nGame\nEffects\nMic & chat");
	result(ok && !strcmp(row("Game Capture"), "Game|ok|1") && !strcmp(row("Mic"), "Mic & chat|ok|3"), "faders 8 a reorder keeps every source on its fader", "%s / %s", row("Game Capture"), row("Mic"));
	// What's stored is what was typed, or the name is refused: never cut, never merged.
	const char *before = "Music,Game,Effects,Mic & chat";
	ok = set_faders("abcdefghijklmnopqrstuvwxy\nGame\nEffects\nMic & chat");
	result(!ok && strstr(error, "24") && !strcmp(fader_names(), before), "faders 9 a name that would be cut to fit is refused", "\"%s\", %s", error, fader_names());
	ok = set_faders("\tgame\nGame\nEffects\nMic & chat");
	result(!ok && !strcmp(fader_names(), before), "faders 10 control characters are refused (not dropped into a duplicate)", "\"%s\", %s", error, fader_names());
	ok = set_faders("\xC3\x84rger\nGame\nEffects\nMic & chat");
	result(ok && !strcmp(fader_names(), "\xC3\x84rger,Game,Effects,Mic & chat"), "faders 11 accented names are stored whole", "%s", fader_names());
	ok = set_faders("\xC3\x84rger\nGame\nEffects\n\xC3\xA4rger");
	result(!ok && !strcmp(fader_names(), "\xC3\x84rger,Game,Effects,Mic & chat"), "faders: a Unicode duplicate is refused before saving", "%s", error);
	// A long list over the proc isn't cut (the window passes any length).
	char longlist[2048];
	snprintf(longlist, sizeof(longlist), "Voice%1500s\nGame", "");
	ok = set_faders(longlist);
	result(ok && !strcmp(fader_names(), "Voice,Game"), "faders 12 a long list arrives whole", "%s", fader_names());
	drop(game);
	drop(mic);
}

static const char *PRO_SETTINGS = "{\"enabled\":true,\"server\":\"ws://127.0.0.1:9/ingest/panel\",\"key\":\"fdr_test_panelPKEY12\",\"only_live\":true,"
				  "\"faders\":[{\"value\":\"Voice\"},{\"value\":\"Game\"},{\"value\":\"Music\"}],"
				  "\"account\":\"testchannel\",\"account_key\":\"PKEY12\",\"account_plan\":\"pro\",\"account_faders\":4,\"account_platforms\":\"twitch,youtube\"}";

static void scenario_split(void)
{
	if (!start("panel-split", PRO_SETTINGS))
		return;
	obs_source_t *tw = make("ffmpeg_source", "Music (Twitch)");
	obs_source_t *yt = make("ffmpeg_source", "Music (YouTube)");
	obs_source_t *alert = make("browser_source", "Raid alert");
	place(tw, "Music");
	bool ok = set_split("Music", true);
	obs_data_t *p = panel();
	obs_data_t *split = obs_data_get_obj(p, "split");
	result(ok && !strcmp(obs_data_get_string(split, "fader"), "Music") && obs_data_get_int(split, "index") == 2 && !strcmp(obs_data_get_string(split, "twitch"), uuid(tw)),
	       "split 1 ticked: its one source becomes the Twitch source", "ok %d, \"%s\" %lld, twitch %s", ok, obs_data_get_string(split, "fader"), obs_data_get_int(split, "index"),
	       obs_data_get_string(split, "twitch"));
	obs_data_release(split);
	obs_data_release(p);
	ok = move(yt, "yt:Music");
	p = panel();
	split = obs_data_get_obj(p, "split");
	result(ok && !strcmp(obs_data_get_string(split, "youtube"), uuid(yt)), "split 2 a YouTube pick fills the YouTube slot", "ok %d, \"%s\"", ok, error);
	result(!strcmp(obs_data_get_string(split, "why"), "no track"), "split 3 off until the YouTube track is picked", "why \"%s\"", obs_data_get_string(split, "why"));
	obs_data_release(split);
	obs_data_release(p);
	set("youtube_track", "3");
	p = panel();
	split = obs_data_get_obj(p, "split");
	result(obs_data_get_int(split, "track") == 3 && obs_data_get_bool(split, "on"), "split 4 track picked: on", "track %lld, on %d, why \"%s\"", obs_data_get_int(split, "track"), obs_data_get_bool(split, "on"),
	       obs_data_get_string(split, "why"));
	obs_data_release(split);
	obs_data_release(p);
	ok = move(alert, "f:Music");
	result(!ok && strstr(error, "one Twitch source and one YouTube source"), "split 5 a plain move onto it is refused", "\"%s\"", error);
	p = panel();
	obs_data_array_t *faders = obs_data_get_array(p, "faders");
	obs_data_t *game = obs_data_array_item(faders, 1);
	result(!strcmp(obs_data_get_string(game, "split_gate"), "Only one fader can do this."), "split 6 another fader can't also split, and says why", "\"%s\"", obs_data_get_string(game, "split_gate"));
	obs_data_release(game);
	obs_data_array_release(faders);
	obs_data_release(p);
	// A refused tick changes nothing (and isn't saved).
	ok = set_split("Game", true);
	p = panel();
	split = obs_data_get_obj(p, "split");
	result(!ok && !strcmp(obs_data_get_string(split, "fader"), "Music"), "split 6b a refused tick changes nothing", "ok %d, \"%s\", split \"%s\"", ok, error, obs_data_get_string(split, "fader"));
	obs_data_release(split);
	obs_data_release(p);
	// Two YouTube sources saved on it (a duplicate): a new pick replaces both, so it's the one used.
	obs_source_t *dup = make("ffmpeg_source", "Music (YouTube) 2");
	place(dup, "Music");
	obs_data_t *priv = obs_source_get_private_settings(dup);
	obs_data_set_string(priv, "faders_platform", "youtube");
	obs_data_release(priv);
	obs_source_t *fresh = make("ffmpeg_source", "Music (new)");
	ok = move(fresh, "yt:Music");
	p = panel();
	split = obs_data_get_obj(p, "split");
	result(ok && !strcmp(obs_data_get_string(split, "youtube"), uuid(fresh)) && !strcmp(row("Music (YouTube)"), "rest|rest|-1") && !strcmp(row("Music (YouTube) 2"), "rest|rest|-1"),
	       "split 6c a pick replaces every YouTube source saved there", "youtube %s; %s; %s", obs_data_get_string(split, "youtube"), row("Music (YouTube)"), row("Music (YouTube) 2"));
	obs_data_release(split);
	obs_data_release(p);
	ok = move(yt, "yt:Music");
	drop(dup);
	drop(fresh);
	ok = set_split("Music", false);
	result(ok && !strcmp(row("Music (Twitch)"), "Music|ok|2") && !strcmp(row("Music (YouTube)"), "rest|rest|-1"), "split 7 unticked: Twitch stays, YouTube to Everything else", "%s / %s", row("Music (Twitch)"),
	       row("Music (YouTube)"));
	drop(tw);
	drop(yt);
	drop(alert);
}

static void scenario_settings(void)
{
	configure("Voice,Game,Music", false);
	set("enabled", "false");
	result(strstr(status_text(), "Faders is off") != NULL, "settings 1 off applies at once", "\"%s\"", status_text());
	set("enabled", "true");
	set("key", "");
	result(strstr(status_text(), "Add your plugin key") != NULL, "settings 2 the key applies at once", "\"%s\"", status_text());
	set("key", "fdr_test_panelOTHERKEY");
	set("only_live", "false");
	obs_data_t *p = panel();
	obs_data_t *s = obs_data_get_obj(p, "settings");
	result(!obs_data_get_bool(s, "only_live") && !strcmp(obs_data_get_string(s, "key"), "fdr_test_panelOTHERKEY"), "settings 3 only-while-live and the key read back", "only_live %d",
	       obs_data_get_bool(s, "only_live"));
	obs_data_release(s);
	obs_data_release(p);
	result(strstr(settings_file(), "fdr_test_panelOTHERKEY") != NULL, "settings 4 saved to settings.json", "");
}

static void scenario_changes(void)
{
	configure("Voice,Game,Music", false);
	pump_for(400);
	long before = count_proc("faders_panel_changes");
	obs_source_t *a = make("ffmpeg_source", "A");
	pump_for(400);
	long after_one = count_proc("faders_panel_changes");
	result(after_one > before, "changes 1 a new audio input tells the window", "%ld → %ld", before, after_one);
	obs_source_t *many[60];
	for (int i = 0; i < 60; i++) {
		char name[16];
		snprintf(name, sizeof(name), "S%d", i);
		many[i] = make("ffmpeg_source", name);
	}
	pump_for(600);
	long after_many = count_proc("faders_panel_changes");
	result(after_many - after_one >= 1 && after_many - after_one <= 3, "changes 2 sixty at once: told a few times, not sixty", "%ld", after_many - after_one);
	move(a, "f:Voice");
	pump_for(100);
	result(count_proc("faders_panel_changes") > after_many, "changes 3 a move tells the window", "");
	drop(a);
	for (int i = 0; i < 60; i++)
		drop(many[i]);
}

static void scenario_tracks(void)
{
	configure("Voice,Game,Music", false);
	calldata_t cd = {0};
	calldata_set_int(&cd, "track", 2);
	call("faders_watch_stream_track", &cd); // as if OBS streamed Track 2
	calldata_free(&cd);
	obs_source_t *mic = make("wasapi_input_capture", "Mic");
	obs_source_t *music = make("ffmpeg_source", "Music bed");
	obs_source_set_audio_mixers(mic, 0x3);    // Track 1 and 2
	obs_source_set_audio_mixers(music, 0x22); // Track 2 and 6
	pump_for(400);
	obs_data_t *p = panel();
	obs_data_t *m = source_in(p, "Mic"), *b = source_in(p, "Music bed");
	result(m && b && obs_data_get_int(m, "tracks") == 0x3 && obs_data_get_int(b, "tracks") == 0x22, "tracks 1 each source carries the OBS tracks it's ticked for", "Mic %lld, Music bed %lld (want 3, 34)",
	       m ? obs_data_get_int(m, "tracks") : -1, b ? obs_data_get_int(b, "tracks") : -1);
	result(obs_data_get_int(p, "stream_track") == 2, "tracks 2 and which track OBS streams", "%lld (want 2)", obs_data_get_int(p, "stream_track"));
	obs_data_release(m);
	obs_data_release(b);
	obs_data_release(p);
	// Ticking a track in OBS (Advanced Audio Properties) tells an open window, like a rename does.
	long before = count_proc("faders_panel_changes");
	obs_source_set_audio_mixers(music, 0x4); // Track 3 only
	pump_for(400);
	long told = count_proc("faders_panel_changes") - before;
	p = panel();
	b = source_in(p, "Music bed");
	result(told >= 1 && b && obs_data_get_int(b, "tracks") == 0x4, "tracks 3 ticking a track tells the window", "told %ld time(s), tracks %lld (want 4)", told, b ? obs_data_get_int(b, "tracks") : -1);
	obs_data_release(b);
	obs_data_release(p);
	drop(mic);
	drop(music);
}

// Tools → Faders is the window: the OBS properties window it replaced, and its test hooks, are gone.
static void scenario_nodialog(void)
{
	configure("Voice,Game,Music", false);
	// Spelt in two parts, so that a search of the tree for the old names finds nothing else.
#define OLD "faders_" "dialog"
	const char *const old[] = {OLD, OLD "_set", OLD "_redraws", OLD "_opens"};
#undef OLD
	char still[256] = "";
	for (size_t i = 0; i < sizeof(old) / sizeof(*old); i++) {
		calldata_t cd = {0};
		calldata_set_string(&cd, "key", "nothing"); // what the old ones read, so calling one is harmless
		calldata_set_string(&cd, "choice", "nothing");
		if (proc_handler_call(obs_get_proc_handler(), old[i], &cd))
			snprintf(still + strlen(still), sizeof(still) - strlen(still), "%s%s", *still ? ", " : "", old[i]);
		calldata_free(&cd);
	}
	result(!*still, "nodialog 1 the properties window's procedures are gone", "%s", *still ? still : "none registered");
	obs_properties_t *props = obs_source_properties(settings_source);
	int n = 0;
	for (obs_property_t *p = props ? obs_properties_first(props) : NULL; p; obs_property_next(&p))
		n++;
	obs_properties_destroy(props);
	result(n == 0, "nodialog 2 the settings source has no properties", "%s, %d propert%s", props ? "properties" : "NULL", n, n == 1 ? "y" : "ies");
	// What it offered is the window's: the window opens from Tools → Faders and is counted.
	result(count_proc("faders_window_opens") == 0, "nodialog 3 the window's open counter is there", "faders_window_opens %ld (want 0)", count_proc("faders_window_opens"));
}

int main(int argc, char **argv)
{
	const char *which = argc > 1 ? argv[1] : "";
	bool own_start = !strcmp(which, "locked") || !strcmp(which, "split") || !strcmp(which, "lockedstudio");
	if (!own_start && !start(which, NULL))
		return 1;
	if (!strcmp(which, "model"))
		scenario_model();
	else if (!strcmp(which, "locked"))
		scenario_locked();
	else if (!strcmp(which, "lockedstudio"))
		scenario_lockedstudio();
	else if (!strcmp(which, "moves"))
		scenario_moves();
	else if (!strcmp(which, "faders"))
		scenario_faders();
	else if (!strcmp(which, "split"))
		scenario_split();
	else if (!strcmp(which, "settings"))
		scenario_settings();
	else if (!strcmp(which, "changes"))
		scenario_changes();
	else if (!strcmp(which, "nodialog"))
		scenario_nodialog();
	else if (!strcmp(which, "tracks"))
		scenario_tracks();
	else {
		fprintf(stderr, "usage: %s model|locked|moves|faders|split|settings|changes|nodialog\n", argv[0]);
		return 2;
	}
	return finish();
}
