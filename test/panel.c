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
//   model     every audio input once, in Everything else, lanes, locked faders and their plan
//   moves     by uuid, checked: refusals say why and change nothing; Undo
//   faders    rename (sources follow), add, remove, reorder; bad names refused, nothing changed
//   split     the split fader: gated, its two slots, platform picks, a plain move refused
//   settings  key, on/off and "only while live" apply at once
//   changes   the window is told when sources or placements change, coalesced
//   nodialog  the old OBS properties window is gone: none of its procedures, no properties
//   tracks    each source says which OBS tracks it's ticked for, the snapshot says which one OBS
//             streams, and ticking a track tells the window (Show → Tracks lists them)
//   trackfader  a track on a fader (Josh, Dec 8): "track:N" moves like a source; every source
//             ticked for it plays on that fader, live; not onto a locked fader; renames follow;
//             saved with the settings
//   boxes     the track's box (Josh, Dec 11): replaces individual placements, a split fader's
//             sources never taken, taking one out breaks the box, and there's no NEW
#include "harness.h"

// "<saved>|<state>|<lane>" of a source as the window sees it, e.g. "rest|rest|-1", "Voice|ok|0".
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
// What the last move changed, as the plugin journals it for Undo (faders_panel_restore takes it).
static char undo[8192];
static bool move(obs_source_t *s, const char *value)
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "uuid", s ? uuid(s) : "no-such-uuid");
	calldata_set_string(&cd, "value", value);
	bool ok = call("faders_panel_move", &cd) && calldata_bool(&cd, "ok");
	snprintf(error, sizeof(error), "%s", calldata_string(&cd, "error") ? calldata_string(&cd, "error") : "");
	snprintf(undo, sizeof(undo), "%s", calldata_string(&cd, "undo") ? calldata_string(&cd, "undo") : "");
	calldata_free(&cd);
	return ok;
}
// Put back what a move changed (its journal, from undo).
static bool restore(const char *journal)
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "undo", journal);
	bool ok = call("faders_panel_restore", &cd) && calldata_bool(&cd, "ok");
	snprintf(error, sizeof(error), "%s", calldata_string(&cd, "error") ? calldata_string(&cd, "error") : "");
	calldata_free(&cd);
	return ok;
}
// Track t onto a fader ("f:<name>") or off it ("x:rest"), as the window moves a track row.
static bool move_track(int t, const char *value)
{
	char id[16];
	snprintf(id, sizeof(id), "track:%d", t);
	calldata_t cd = {0};
	calldata_set_string(&cd, "uuid", id);
	calldata_set_string(&cd, "value", value);
	bool ok = call("faders_panel_move", &cd) && calldata_bool(&cd, "ok");
	snprintf(error, sizeof(error), "%s", calldata_string(&cd, "error") ? calldata_string(&cd, "error") : "");
	snprintf(undo, sizeof(undo), "%s", calldata_string(&cd, "undo") ? calldata_string(&cd, "undo") : "");
	calldata_free(&cd);
	return ok;
}
static bool clear_fader(const char *fader)
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "fader", fader);
	bool ok = call("faders_panel_clear", &cd) && calldata_bool(&cd, "ok");
	snprintf(error, sizeof(error), "%s", calldata_string(&cd, "error") ? calldata_string(&cd, "error") : "");
	snprintf(undo, sizeof(undo), "%s", calldata_string(&cd, "undo") ? calldata_string(&cd, "undo") : "");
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
	result(!strcmp(row("Game Capture"), "rest|rest|-1"), "model 2 a source never placed is in Everything else", "%s", row("Game Capture"));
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
	result(!ok && strstr(error, "isn't in your plan") && !strcmp(row("Mic"), "rest|rest|-1"), "locked 6 a move to a locked fader is refused and says why", "ok %d, \"%s\", %s", ok, error, row("Mic"));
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
	result(ok && !strcmp(row("Spotify"), "rest|rest|-1"), "moves 3 to Everything else", "%s", row("Spotify"));
	ok = move(spotify, "x:new");
	result(!ok && *error && !strcmp(row("Spotify"), "rest|rest|-1"), "moves 4 x:new is no place (no NEW): refused", "ok %d, %s", ok, row("Spotify"));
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
	ok = !clear_fader("Missing") && *error && !*undo && !strcmp(row("Mic"), "Voice|ok|0");
	result(ok, "clear refuses a missing fader without changing anything", "ok %d", ok);
	ok = clear_fader("Game") && !*undo && !strcmp(row("Mic"), "Voice|ok|0");
	result(ok, "clear of an empty fader leaves no undo entry", "ok %d", ok);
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
	ok = clear_fader("Music");
	p = panel();
	split = obs_data_get_obj(p, "split");
	result(ok && !strcmp(obs_data_get_string(split, "fader"), "Music") && obs_data_get_int(split, "track") == 3 && !*obs_data_get_string(split, "twitch") &&
		       !*obs_data_get_string(split, "youtube") && !*saved(tw) && !*saved(yt),
	       "clear leaves both slots empty and keeps the split configuration", "ok %d", ok);
	obs_data_release(split);
	obs_data_release(p);
	ok = restore(undo);
	p = panel();
	split = obs_data_get_obj(p, "split");
	result(ok && obs_data_get_bool(split, "on") && !strcmp(obs_data_get_string(split, "twitch"), uuid(tw)) && !strcmp(obs_data_get_string(split, "youtube"), uuid(yt)),
	       "undo clear returns the same sources to their platforms", "ok %d", ok);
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
	// A track can't go onto the split fader (it takes one source per platform), and a fader that
	// carries a track can't be split.
	ok = move_track(4, "f:Music");
	result(!ok && strstr(error, "one Twitch source and one YouTube source, not a track"), "split 7 a track onto the split fader is refused", "ok %d, \"%s\"", ok, error);
	ok = set_split("Music", false) && move_track(4, "f:Game") && !set_split("Game", true) && strstr(error, "Track 4");
	result(ok, "split 8 a fader with a track on it can't be split", "\"%s\"", error);
	move_track(4, "x:rest");
	set_split("Music", true);
	// Saved onto the split fader anyway (a removed fader's name taken by the split fader): no track.
	obs_data_t *bad = obs_data_create_from_json("{\"track_faders\":[{\"track\":4,\"fader\":\"Music\"}]}");
	obs_source_update(settings_source, bad);
	obs_data_release(bad);
	p = panel();
	obs_data_array_t *arr = obs_data_get_array(p, "track_faders");
	result(obs_data_array_count(arr) == 0, "split 9 a track saved onto the split fader counts as on none", "%zu listed", obs_data_array_count(arr));
	obs_data_array_release(arr);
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
	// Audio Monitoring set to Monitor Only keeps a source out of the stream (and the mixer leaves
	// it out): the window says so, and hears of the change like a track tick.
	before = count_proc("faders_panel_changes");
	obs_source_set_monitoring_type(music, OBS_MONITORING_TYPE_MONITOR_ONLY);
	pump_for(400);
	told = count_proc("faders_panel_changes") - before;
	p = panel();
	m = source_in(p, "Mic");
	b = source_in(p, "Music bed");
	result(told >= 1 && b && obs_data_get_bool(b, "monitor_only") && m && !obs_data_get_bool(m, "monitor_only"), "tracks 4 a Monitor Only source tells the window",
	       "told %ld time(s), Music bed %d, Mic %d (want 1, 0)", told, b ? obs_data_get_bool(b, "monitor_only") : -1, m ? obs_data_get_bool(m, "monitor_only") : -1);
	obs_data_release(m);
	obs_data_release(b);
	obs_data_release(p);
	drop(mic);
	drop(music);
}

// The fader the running mixer plays `name` on ("" = Everything else), as faders_mixer_stats lists
// it, without asking for a rebuild (a track tick has to cause one on its own).
static const char *mixer_of(const char *name)
{
	static char bufs[4][128];
	static int next;
	char *out = bufs[next++ % 4];
	calldata_t sd = {0};
	call("faders_mixer_stats", &sd);
	const char *stats = calldata_string(&sd, "json") ? calldata_string(&sd, "json") : "";
	char key[256];
	snprintf(key, sizeof(key), "{\"name\":\"%s\",\"fader\":\"", name);
	const char *p = strstr(stats, key);
	if (p) {
		p += strlen(key);
		snprintf(out, sizeof(bufs[0]), "%.*s", (int)strcspn(p, "\""), p);
	} else {
		snprintf(out, sizeof(bufs[0]), "(not listed)");
	}
	calldata_free(&sd);
	return out;
}

// The track a source plays through ("via_track" in the snapshot), its state and its lane.
static void track_row(obs_source_t *src, int *via, const char **state, int *lane)
{
	obs_data_t *p = panel();
	obs_data_t *s = source_in(p, obs_source_get_name(src));
	static char st[32];
	snprintf(st, sizeof(st), "%s", s ? obs_data_get_string(s, "state") : "-");
	*via = s ? (int)obs_data_get_int(s, "via_track") : -1;
	*lane = s ? (int)obs_data_get_int(s, "lane") : -9;
	*state = st;
	obs_data_release(s);
	obs_data_release(p);
}
// Track t's fader in the snapshot's track_faders ("" = none).
static const char *track_fader(int t)
{
	static char out[64];
	out[0] = 0;
	obs_data_t *p = panel();
	obs_data_array_t *arr = obs_data_get_array(p, "track_faders");
	for (size_t i = 0; arr && i < obs_data_array_count(arr); i++) {
		obs_data_t *x = obs_data_array_item(arr, i);
		if (obs_data_get_int(x, "track") == t)
			snprintf(out, sizeof(out), "%s", obs_data_get_string(x, "fader"));
		obs_data_release(x);
	}
	obs_data_array_release(arr);
	obs_data_release(p);
	return out;
}

static void scenario_trackfader(void)
{
	configure("Voice,Game,Music", true); // the mixer runs while the uplink retries
	obs_source_t *mic = make("wasapi_input_capture", "Mic");
	obs_source_t *spotify = make("ffmpeg_source", "Spotify");
	obs_source_t *brb = make("ffmpeg_source", "BRB music");
	obs_source_t *cam = make("ffmpeg_source", "Cam mic");
	obs_source_set_audio_mixers(mic, 0x5);     // Track 1 and 3, placed on Voice
	obs_source_set_audio_mixers(spotify, 0x4); // Track 3, never placed
	obs_source_set_audio_mixers(brb, 0x4);     // Track 3, kept in Everything else
	obs_source_set_audio_mixers(cam, 0x1);     // Track 1 only, never placed
	place(mic, "Voice");
	place(brb, "");
	pump_for(300);

	// Track 3 onto Music: one move, like a source's.
	bool ok = move_track(3, "f:Music");
	char initial[sizeof(undo)];
	snprintf(initial, sizeof(initial), "%s", undo);
	pump_for(300);
	int via, lane;
	const char *state;
	track_row(spotify, &via, &state, &lane);
	result(ok && !strcmp(track_fader(3), "Music") && via == 3 && !strcmp(state, "track") && lane == 2, "trackfader 1 Track 3 on Music: a source ticked for it plays on Music through it",
	       "ok %d (%s), track 3 on \"%s\", Spotify via %d, %s, lane %d", ok, panel_error, track_fader(3), via, state, lane);
	result(!strcmp(mixer_of("Spotify"), "Music") && !strcmp(mixer_of("BRB music"), "Music") && !strcmp(mixer_of("Mic"), "Music") && !strcmp(mixer_of("Cam mic"), ""),
	       "trackfader 2 the mixer plays everything ticked for it on Music (its box), and nothing else", "Spotify \"%s\", BRB music \"%s\", Mic \"%s\", Cam mic \"%s\"",
	       mixer_of("Spotify"), mixer_of("BRB music"), mixer_of("Mic"), mixer_of("Cam mic"));
	track_row(mic, &via, &state, &lane);
	bool mic_in = via == 3 && lane == 2 && !strcmp(state, "track");
	result(mic_in && !*saved(mic) && !*saved(brb), "trackfader 3 the track replaces individual placements",
	       "Mic via %d %s lane %d, saved Mic \"%s\" BRB \"%s\"", via, state, lane, saved(mic), saved(brb));
	ok = move_track(3, "x:rest") && !*saved(mic) && !*track_fader(3);
	ok = ok && restore(undo) && !strcmp(track_fader(3), "Music") && !*saved(mic);
	ok = ok && restore(initial) && !*track_fader(3) && !strcmp(saved(mic), "Voice");
	result(ok, "Undo of removal restores the group, then Undo of placement restores the old fader", "Mic %s", saved(mic));
	ok = move_track(3, "f:Music");
	snprintf(initial, sizeof(initial), "%s", undo);
	// Clear includes loose sources and empty tracks too.
	ok = ok && move(cam, "f:Music") && move_track(6, "f:Music");
	ok = ok && clear_fader("Music");
	pump_for(200);
	result(ok && !*track_fader(3) && !*track_fader(6) && !*saved(mic) && !*saved(cam) && !*mixer_of("Mic") && !*mixer_of("Spotify") && !*mixer_of("Cam mic"),
	       "clear removes tracks and sends every member and single source to Everything else", "clear %d", ok);
	ok = ok && restore(undo);
	pump_for(200);
	result(ok && !strcmp(track_fader(3), "Music") && !strcmp(track_fader(6), "Music") && !*saved(mic) && !strcmp(mixer_of("Mic"), "Music") && !strcmp(saved(cam), "Music"),
	       "one Undo restores both tracks and individual sources", "restore %d", ok);
	move_track(6, "x:rest");
	move(cam, "x:rest");
	result(restore(initial) && !*track_fader(3) && !strcmp(saved(mic), "Voice"), "explicit Undo of track placement restores the original fader", "Mic %s", saved(mic));
	ok = move_track(3, "f:Music") && move(cam, "f:Game");
	// Live: a source ticked for Track 3 later follows it.
	obs_source_set_audio_mixers(cam, 0x5);
	pump_for(400);
	track_row(cam, &via, &state, &lane);
	result(ok && via == 3 && lane == 2 && !*saved(cam) && !strcmp(mixer_of("Cam mic"), "Music"), "trackfader 4 ticked for Track 3 later, it follows (window and mixer)", "via %d lane %d, mixer \"%s\"", via, lane, mixer_of("Cam mic"));
	// Saved with the settings.
	result(strstr(settings_file(), "track_faders") && strstr(settings_file(), "Music"), "trackfader 5 saved with the settings", "%s", strstr(settings_file(), "track_faders") ? "saved" : "missing");
	// A rename follows; a fader that isn't there, or a bad track, is refused and changes nothing.
	ok = set_faders("Voice\nGame\nTunes");
	pump_for(300);
	result(ok && !strcmp(track_fader(3), "Tunes"), "trackfader 6 renaming the fader keeps the track on it", "track 3 on \"%s\"", track_fader(3));
	bool refused = !panel_move_uuid("track:2", "f:Nope") && *panel_error && !panel_move_uuid("track:7", "f:Voice") && !*track_fader(2);
	result(refused, "trackfader 7 no such fader, no such track: refused", "\"%s\"", panel_error);
	// Taking the whole track off sends all members to Everything else.
	ok = panel_move_uuid("track:3", "x:rest");
	pump_for(300);
	track_row(spotify, &via, &state, &lane);
	track_row(mic, &via, &state, &lane);
	const int mic_lane = lane;
	track_row(spotify, &via, &state, &lane);
	result(ok && !*track_fader(3) && via == 0 && !strcmp(state, "rest") && lane == -1 && mic_lane == -1 && !*mixer_of("Mic") && !*mixer_of("Cam mic"), "trackfader 8 removing the track sends original and later members to Everything else",
	       "track 3 on \"%s\", Spotify %s lane %d, Mic lane %d", track_fader(3), state, lane, mic_lane);
	// The journal covers the original move. A later OBS tick is a separate action.
	obs_source_set_audio_mixers(cam, 0x1);
	ok = move(cam, "f:Game") && move(mic, "f:Voice") && move_track(3, "f:Tunes");
	snprintf(initial, sizeof(initial), "%s", undo);
	obs_source_set_audio_mixers(cam, 0x5);
	pump_for(300);
	ok = ok && !strcmp(mixer_of("Cam mic"), "Tunes") && restore(initial);
	pump_for(200);
	result(ok && !strcmp(saved(mic), "Voice") && !*saved(cam) && !*mixer_of("Cam mic"),
	       "Undo restores the original members' assignments only, a later OBS join goes to Everything else", "Mic %s Cam %s", saved(mic), saved(cam));
	drop(mic);
	drop(spotify);
	drop(brb);
	drop(cam);
}

// The rest of the rule through the real plugin and mixer (review round on #40).
static const char *saved_of(obs_source_t *src)
{
	static char bufs[4][64]; // several in one message
	static int next;
	char *out = bufs[next++ % 4];
	obs_data_t *priv = obs_source_get_private_settings(src);
	snprintf(out, sizeof(bufs[0]), "%s", obs_data_has_user_value(priv, "faders_fader") ? obs_data_get_string(priv, "faders_fader") : "(none)");
	obs_data_release(priv);
	return out;
}
static bool report_has(const char *text)
{
	calldata_t cd = {0};
	calldata_set_bool(&cd, "names", true);
	bool ok = call("faders_debug_report", &cd) && calldata_string(&cd, "report") && strstr(calldata_string(&cd, "report"), text);
	calldata_free(&cd);
	return ok;
}
static void scenario_trackrules(void)
{
	configure("Voice,Game,Music", true);
	obs_source_t *both = make("ffmpeg_source", "Both");   // Track 2 and 3, never placed
	obs_source_t *loose = make("ffmpeg_source", "Loose"); // Track 1 only (as make() leaves it)
	obs_source_set_audio_mixers(both, 0x6);
	pump_for(300);
	// The fader as the list spells it, whatever the request's case.
	bool ok = panel_move_uuid("track:3", "f:music") && !strcmp(track_fader(3), "Music");
	result(ok, "trackrules 1 stored as the list spells the fader", "track 3 on \"%s\"", track_fader(3));
	// A refused move changes no other track.
	ok = !panel_move_uuid("track:2", "f:Nope") && !strcmp(track_fader(3), "Music") && !*track_fader(2);
	result(ok, "trackrules 2 a refused move leaves the other tracks", "track 3 \"%s\", track 2 \"%s\"", track_fader(3), track_fader(2));
	// Taking the only member dissolves the older track.
	panel_move_uuid("track:2", "f:Game");
	pump_for(300);
	ok = !strcmp(mixer_of("Both"), "Game") && !*track_fader(3);
	result(ok, "trackrules 3 on Tracks 2 and 3: Track 2's fader (window and mixer)", "mixer \"%s\"", mixer_of("Both"));
	// Track 1 on Voice catches every source never placed that's ticked for it.
	panel_move_uuid("track:1", "f:Voice");
	pump_for(300);
	ok = !strcmp(mixer_of("Loose"), "Voice") && !strcmp(mixer_of("Both"), "Game");
	result(ok, "trackrules 4 Track 1 takes its own sources", "Loose \"%s\", Both \"%s\"", mixer_of("Loose"), mixer_of("Both"));
	// The debug report says so.
	result(report_has("Loose (in Track 1's box)"), "trackrules 5 the debug report lists it on Voice, in Track 1's box", "");
	// A snapshot alone must not rewrite source settings from another collection.
	place(loose, "Game");
	obs_data_release(panel());
	pump_for(300);
	ok = !strcmp(mixer_of("Loose"), "Voice") && !strcmp(saved_of(loose), "Game");
	result(ok, "trackrules 6 reading a saved track leaves source settings alone", "mixer \"%s\", saved \"%s\"", mixer_of("Loose"), saved_of(loose));
	// A removed fader keeps the track's name (deleted); naming it again brings it back.
	ok = panel_move_uuid("track:3", "f:Music") && set_faders("Voice\nGame") && !strcmp(track_fader(3), "Music");
	obs_data_t *p = panel();
	obs_data_array_t *arr = obs_data_get_array(p, "track_faders");
	bool deleted = false;
	for (size_t i = 0; arr && i < obs_data_array_count(arr); i++) {
		obs_data_t *x = obs_data_array_item(arr, i);
		deleted = deleted || (obs_data_get_int(x, "track") == 3 && !strcmp(obs_data_get_string(x, "state"), "deleted"));
		obs_data_release(x);
	}
	obs_data_array_release(arr);
	obs_data_release(p);
	result(ok && deleted, "trackrules 7 a removed fader keeps the track (deleted)", "track 3 on \"%s\"", track_fader(3));
	drop(both);
	drop(loose);
}

// A track's box (Josh, Dec 11): on a fader, a track takes every source ticked for it, whatever
// its own placement, and ones ticked later; the group replaces individual placements. Taking one
// out breaks the box: the track comes off, the others stay on that fader as single sources. A
// split fader's source is never taken, and a track it's ticked for can't go on a fader. And no
// source is NEW any more: never placed is Everything else.
static void scenario_boxes(void)
{
	if (!start("panel-boxes", PRO_SETTINGS)) {
		result(false, "boxes 0 OBS started", "");
		return;
	}
	obs_source_t *duet = make("ffmpeg_source", "Duet (Twitch)");
	obs_source_t *mic = make("wasapi_input_capture", "Mic");
	obs_source_t *spotify = make("ffmpeg_source", "Spotify");
	obs_source_t *brb = make("ffmpeg_source", "BRB music");
	obs_source_t *fresh = make("ffmpeg_source", "Fresh");
	set("only_live", "false"); // the mixer runs while the uplink retries
	calldata_t wc = {0};
	calldata_set_int(&wc, "track", 1);
	call("faders_watch_stream_track", &wc);
	calldata_free(&wc);
	place(duet, "Game");
	place(mic, "Voice");
	place(brb, "");
	obs_source_set_audio_mixers(mic, 0x5);     // Tracks 1 and 3, placed on Voice
	obs_source_set_audio_mixers(spotify, 0x4); // Track 3, never placed
	obs_source_set_audio_mixers(brb, 0x4);     // Track 3, placed in Everything else
	bool ok = set_split("Game", true);         // Duet is Game's Twitch source
	pump_for(300);
	int via, lane;
	const char *state;
	track_row(fresh, &via, &state, &lane);
	result(ok && !strcmp(state, "rest") && lane == -1, "boxes 1 a source never placed is in Everything else, not NEW", "split %d, %s lane %d", ok, state, lane);
	ok = !move(fresh, "x:new") && !move(fresh, "x:keep");
	result(ok, "boxes 2 x:new and x:keep are no longer places a source can go", "\"%s\"", error);

	// A split fader's source ticked for Track 3: Track 3 can't go on a fader, and says why.
	obs_source_set_audio_mixers(duet, 0x5);
	pump_for(300);
	ok = move_track(3, "f:Music");
	result(!ok && strstr(error, "Duet (Twitch)") && strstr(error, "Game") && !*track_fader(3), "boxes 3 not while a split fader's source is ticked for the track",
	       "ok %d, \"%s\", track 3 on \"%s\"", ok, error, track_fader(3));
	obs_source_set_audio_mixers(duet, 0x1);
	pump_for(300);

	// Track 3 on Music takes Mic (placed on Voice) and BRB music (placed in Everything else) too.
	ok = move_track(3, "f:Music");
	pump_for(300);
	track_row(mic, &via, &state, &lane);
	bool mic_in = via == 3 && lane == 2 && !strcmp(state, "track");
	track_row(brb, &via, &state, &lane);
	result(ok && mic_in && via == 3 && lane == 2 && !strcmp(mixer_of("Mic"), "Music") && !strcmp(mixer_of("BRB music"), "Music"),
	       "boxes 4 Track 3 on Music takes every source ticked for it, placed or not (window and mixer)", "ok %d \"%s\", Mic in %d, BRB via %d lane %d, mixer Mic \"%s\" BRB \"%s\"", ok,
	       error, mic_in, via, lane, mixer_of("Mic"), mixer_of("BRB music"));
	result(!*saved_of(mic) && !*saved_of(brb), "boxes 5 the group replaces individual placements", "Mic \"%s\", BRB \"%s\"", saved_of(mic), saved_of(brb));
	// Ticked later, a split fader's source stays where the split has it.
	obs_source_set_audio_mixers(duet, 0x5);
	pump_for(400);
	track_row(duet, &via, &state, &lane);
	result(via == 0 && lane == 1 && !*track_fader(3), "boxes 6 a split source stays in its slot and the incomplete box dissolves", "via %d lane %d %s", via, lane, state);
	obs_source_set_audio_mixers(duet, 0x1);
	// Onto its own box's fader: nothing changes.
	ok = move_track(3, "f:Music");
	char before[64];
	snprintf(before, sizeof(before), "%s", saved_of(spotify));
	ok = ok && move(spotify, "f:Music");
	pump_for(300);
	result(ok && !strcmp(track_fader(3), "Music") && !strcmp(saved_of(spotify), before) && !*undo, "boxes 7 moving a source onto its box's fader changes nothing",
	       "ok %d, track 3 on \"%s\", Spotify saved \"%s\"", ok, track_fader(3), saved_of(spotify));
	// Taking one out breaks the box.
	ok = move(spotify, "f:Voice");
	pump_for(300);
	track_row(mic, &via, &state, &lane);
	bool mic_stays = via == 0 && lane == 2 && !strcmp(saved_of(mic), "Music");
	track_row(brb, &via, &state, &lane);
	bool brb_stays = via == 0 && lane == 2 && !strcmp(saved_of(brb), "Music");
	result(ok && !*track_fader(3) && mic_stays && brb_stays && !strcmp(saved_of(spotify), "Voice"),
	       "boxes 8 taking one out: the track comes off, the rest stay on Music as single sources", "ok %d \"%s\", track 3 on \"%s\", Mic %d, BRB %d, Spotify \"%s\"", ok, error,
	       track_fader(3), mic_stays, brb_stays, saved_of(spotify));
	result(!strcmp(mixer_of("Mic"), "Music") && !strcmp(mixer_of("BRB music"), "Music") && !strcmp(mixer_of("Spotify"), "Voice"), "boxes 9 the mixer agrees",
	       "Mic \"%s\", BRB \"%s\", Spotify \"%s\"", mixer_of("Mic"), mixer_of("BRB music"), mixer_of("Spotify"));
	// Off as a whole: even the source already on the target fader goes to Everything else.
	ok = move_track(3, "f:Voice"); // (Game is the split fader: it takes no track)
	pump_for(300);
	ok = ok && move_track(3, "x:rest");
	pump_for(300);
	track_row(spotify, &via, &state, &lane);
	result(ok && !*track_fader(3) && via == 0 && lane == -1 && !*mixer_of("Mic") && !*mixer_of("Spotify"), "boxes 10 the whole track goes to Everything else",
	       "ok %d, Spotify via %d lane %d, Mic \"%s\"", ok, via, lane, mixer_of("Mic"));

	// Overlapping boxes (Fable, Astra; Dec 11): OBS ticks every track for a new source. The track
	// put on a fader last takes it; and a source moved after a track went on stays out of that box.
	obs_source_t *a = make("ffmpeg_source", "Cam A");
	obs_source_t *b = make("ffmpeg_source", "Cam B");
	obs_source_set_audio_mixers(a, 0x3f);
	obs_source_set_audio_mixers(b, 0x3f);
	ok = move_track(2, "f:Voice");
	pump_for(200);
	ok = ok && move_track(3, "f:Music");
	pump_for(300);
	track_row(a, &via, &state, &lane);
	result(ok && via == 3 && lane == 2, "boxes 11 ticked for two tracks on faders, a source is in the box put on last", "ok %d \"%s\", via %d lane %d", ok, error, via, lane);
	// Out of the newer box: it goes where it was sent, the rest stay on Music as single sources
	// (not dropped into Track 2's older box), and Track 2 is already off Voice.
	ok = move(a, "x:rest");
	char journal[sizeof(undo)];
	snprintf(journal, sizeof(journal), "%s", undo);
	pump_for(300);
	int bvia, blane;
	track_row(a, &via, &state, &lane);
	track_row(b, &bvia, &state, &blane);
	result(ok && via == 0 && lane == -1 && bvia == 0 && blane == 2 && !*track_fader(3) && !*track_fader(2) && !strcmp(mixer_of("Cam B"), "Music") &&
		       !strcmp(mixer_of("Cam A"), ""),
	       "boxes 12 out of the newer box: it goes where it was sent, the rest stay on Music on their own, not in Track 2's box",
	       "ok %d \"%s\", A via %d lane %d, B via %d lane %d, track 3 \"%s\", track 2 \"%s\", mixer A \"%s\" B \"%s\"", ok, error, via, lane, bvia, blane, track_fader(3), track_fader(2),
	       mixer_of("Cam A"), mixer_of("Cam B"));
	// Undo is the plugin's own journal of what that move changed: all of it comes back.
	ok = *journal && restore(journal);
	pump_for(300);
	track_row(a, &via, &state, &lane);
	track_row(b, &bvia, &state, &blane);
	result(ok && via == 3 && lane == 2 && bvia == 3 && blane == 2 && !strcmp(track_fader(3), "Music") && !strcmp(saved_of(b), "(none)") && !strcmp(mixer_of("Cam B"), "Music"),
	       "boxes 13 Undo (the plugin's journal) puts the box back", "ok %d \"%s\" journal %s, A via %d lane %d, B via %d lane %d saved \"%s\", track 3 \"%s\"",
	       ok, error, journal, via, lane, bvia, blane, saved_of(b), track_fader(3));
	ok = move_track(2, "x:rest") && move_track(3, "x:rest");
	pump_for(200);

	// Removing the fader does not resurrect earlier assignments.
	place(spotify, "Voice");
	ok = move_track(3, "f:Music");
	pump_for(300);
	track_row(spotify, &via, &state, &lane);
	bool boxed = via == 3 && lane == 2;
	ok = ok && set_faders("Voice\nGame");
	pump_for(300);
	track_row(spotify, &via, &state, &lane);
	result(ok && boxed && via == 0 && lane == -1 && !*mixer_of("Spotify"), "boxes 14 removing the fader does not resurrect the earlier placement",
	       "ok %d \"%s\", boxed %d, via %d lane %d %s, mixer \"%s\"", ok, error, boxed, via, lane, state, mixer_of("Spotify"));
	ok = set_faders("Voice\nGame\nMusic") && move_track(3, "x:rest");
	pump_for(200);

	// A source moved away by a track no longer counts against the old fader when splitting it.
	ok = set_split("Game", false);
	place(mic, "Voice");
	ok = ok && move_track(3, "f:Music"); // Mic (Tracks 1 and 3) goes in the box; Voice looks empty
	pump_for(300);
	ok = ok && set_split("Voice", true);
	pump_for(300);
	track_row(mic, &via, &state, &lane);
	obs_data_t *mp = obs_source_get_private_settings(mic);
	const bool tagged = *obs_data_get_string(mp, "faders_platform");
	obs_data_release(mp);
	result(ok && !tagged && via == 3 && lane == 2, "boxes 15 splitting a fader leaves a source in a box alone", "ok %d \"%s\", Mic tagged %d, via %d lane %d", ok, error, tagged, via, lane);
	ok = set_split("Voice", false) && move_track(3, "x:rest");
	pump_for(200);

	// A platform tag on a source that isn't on the split fader (a leftover) holds nothing: it joins
	// a box, and doesn't stop a track going on.
	obs_data_t *bp = obs_source_get_private_settings(b);
	obs_data_set_string(bp, "faders_platform", "twitch");
	obs_data_release(bp);
	place(b, "Voice");
	ok = move_track(4, "f:Music");
	pump_for(300);
	track_row(b, &bvia, &state, &blane);
	result(ok && bvia == 4 && blane == 2, "boxes 16 a leftover platform tag is no split source: it joins a box and doesn't block a track", "ok %d \"%s\", via %d lane %d", ok, error,
	       bvia, blane);
	move_track(4, "x:rest");
	pump_for(200);

	// Ticked for a track later, it joins the box, even placed after the track went on (Josh: "Yes,
	// join the box"; Fable's re-review).
	obs_source_set_audio_mixers(mic, 0x1);
	ok = move_track(3, "f:Music") && move(mic, "f:Voice");
	pump_for(300);
	int mvia_before, mlane_before;
	track_row(mic, &mvia_before, &state, &mlane_before);
	obs_source_set_audio_mixers(mic, 0x5);
	pump_for(300);
	track_row(mic, &via, &state, &lane);
	result(ok && mvia_before == 0 && mlane_before == 0 && via == 3 && lane == 2 && !strcmp(mixer_of("Mic"), "Music"), "boxes 17 a source ticked for a track later joins its box",
	       "ok %d \"%s\", before via %d lane %d, after via %d lane %d, mixer \"%s\"", ok, error, mvia_before, mlane_before, via, lane, mixer_of("Mic"));
	move_track(3, "x:rest");
	pump_for(200);

	// A split fader that's removed holds nothing: its old Twitch source doesn't stop a track going on
	// (Fable, Astra).
	obs_data_t *dp = obs_source_get_private_settings(duet);
	obs_data_erase(dp, "faders_platform");
	obs_data_release(dp);
	place(duet, "Game");
	ok = set_split("Game", true);
	obs_source_set_audio_mixers(duet, 0x5);
	ok = ok && set_faders("Voice\nMusic");
	pump_for(300);
	bool on = move_track(3, "f:Music");
	result(ok && on, "boxes 18 a removed split fader holds nothing: a track its old source is ticked for goes on", "ok %d, on %d \"%s\"", ok, on, error);
	move_track(3, "x:rest");
	set_faders("Voice\nGame\nMusic");
	set_split("Game", false);
	obs_source_set_audio_mixers(duet, 0x1);
	pump_for(200);

	// Undo of a move whose source is gone since says so (Astra).
	obs_source_t *gone = make("ffmpeg_source", "Gone soon");
	ok = move(gone, "f:Voice");
	char gone_journal[sizeof(undo)];
	snprintf(gone_journal, sizeof(gone_journal), "%s", undo);
	drop(gone);
	pump_for(200);
	bool undone = restore(gone_journal);
	result(ok && !undone && *error, "boxes 19 Undo says so when a source it would put back is gone", "ok %d, undone %d \"%s\"", ok, undone, error);
	// A track taking one member of another must retire that box in the same journal.
	obs_source_set_audio_mixers(a, 0x30);
	obs_source_set_audio_mixers(b, 0x10);
	pump_for(300);
	ok = move(b, "f:Game") && move_track(5, "f:Voice") && move_track(6, "f:Music");
	snprintf(journal, sizeof(journal), "%s", undo);
	track_row(b, &bvia, &state, &blane);
	result(ok && !*track_fader(5) && bvia == 0 && blane == 0 && !strcmp(saved_of(b), "Voice") &&
		       !strcmp(mixer_of("Cam B"), "Voice") && !strcmp(mixer_of("Cam A"), "Music"),
	       "boxes 20 overlapping move leaves only loose sources on the old fader", "B via %d lane %d, saved %s", bvia, blane, saved_of(b));
	ok = restore(journal);
	track_row(b, &bvia, &state, &blane);
	result(ok && bvia == 5 && !*track_fader(6) && !*saved_of(b) && !strcmp(mixer_of("Cam A"), "Voice"),
	       "boxes 21 Undo restores the whole previous track", "via %d, saved %s", bvia, saved_of(b));

	obs_source_set_audio_mixers(a, 0x20);
	pump_for(400);
	track_row(b, &bvia, &state, &blane);
	result(!*track_fader(5) && bvia == 0 && blane == 0 && !strcmp(saved_of(b), "Voice"),
	       "boxes 22 unticking a member leaves the others loose", "via %d lane %d", bvia, blane);
	ok = move_track(5, "f:Voice") && move_track(6, "f:Music");
	obs_source_set_audio_mixers(b, 0x30);
	pump_for(400);
	track_row(b, &bvia, &state, &blane);
	result(ok && !*track_fader(5) && bvia == 6 && blane == 2 && !strcmp(mixer_of("Cam B"), "Music"),
	       "boxes 23 ticking into a second box retires the first", "via %d lane %d", bvia, blane);
	drop(a);
	pump_for(400);
	track_row(b, &bvia, &state, &blane);
	result(!*track_fader(6) && !bvia && blane == 2 && !strcmp(saved_of(b), "Music") && !strcmp(mixer_of("Cam B"), "Music"),
	       "boxes 24 removing a member from OBS retires the box even with the window closed", "via %d lane %d", bvia, blane);
	// Undo can't resurrect a box that lost one of its members since it broke.
	obs_source_t *other = make("ffmpeg_source", "Other");
	obs_source_set_audio_mixers(other, 0x20);
	ok = move_track(6, "f:Voice") && move(other, "f:Music");
	snprintf(journal, sizeof(journal), "%s", undo);
	drop(other);
	pump_for(300);
	undone = restore(journal);
	result(ok && !undone && *error && !*track_fader(6) && !strcmp(saved_of(b), "Voice"),
	       "boxes 25 no partial box on Undo after a member disappeared", "undone %d, track %s, B %s", undone, track_fader(6), saved_of(b));

	// An OBS collection switch is teardown, not someone removing sources from a box.
	ok = move_track(6, "f:Music");
	calldata_t event = {0};
	calldata_set_int(&event, "event", OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING);
	call("faders_frontend_event", &event);
	drop(b);
	pump_for(300);
	obs_source_t *incoming = make("ffmpeg_source", "Incoming");
	obs_source_set_audio_mixers(incoming, 0x20);
	place(incoming, "Voice");
	calldata_set_int(&event, "event", OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED);
	call("faders_frontend_event", &event);
	calldata_free(&event);
	result(ok && !strcmp(track_fader(6), "Music"), "boxes 26 collection teardown keeps track placements", "track %s", track_fader(6));
	track_row(incoming, &via, &state, &lane);
	result(via == 6 && !strcmp(saved(incoming), "Voice"), "switching collections leaves incoming source settings alone", "via %d saved %s", via, saved(incoming));
	ok = move_track(6, "x:rest");
	result(ok && !*saved(incoming), "explicit track removal clears a legacy assignment in the active collection", "saved %s", saved(incoming));
	drop(incoming);
	drop(duet);
	drop(mic);
	drop(spotify);
	drop(brb);
	drop(fresh);
}

// Saved with the settings, read back at start.
static void scenario_trackreload(void)
{
	if (!start("panel-trackreload", "{\"enabled\":true,\"server\":\"ws://127.0.0.1:9/ingest/panel\",\"key\":\"fdr_test_panelRKEY12\",\"only_live\":true,"
					 "\"faders\":[{\"value\":\"Voice\"},{\"value\":\"Game\"},{\"value\":\"Music\"}],\"track_faders\":[{\"track\":3,\"fader\":\"Music\"}]}"))
		return;
	result(!strcmp(track_fader(3), "Music"), "trackreload 1 a saved track is on its fader after a restart", "\"%s\"", track_fader(3));
	// Before the next window snapshot, a saved group may still have legacy placements.
	obs_source_t *mic = make("ffmpeg_source", "Mic");
	place(mic, "Voice");
	obs_source_set_audio_mixers(mic, 0x5);
	bool ok = move_track(3, "x:rest");
	result(ok && !*saved(mic) && !*track_fader(3), "trackreload 2 removing an older group immediately leaves no previous fader", "saved %s", saved(mic));
	obs_source_t *other = make("ffmpeg_source", "Other");
	obs_source_set_audio_mixers(other, 0x4);
	ok = move_track(3, "f:Music");
	obs_source_set_audio_mixers(other, 0x1);
	ok = ok && move_track(3, "x:rest");
	result(ok && !*saved(mic) && !*track_fader(3), "explicit removal before the next OBS refresh sends remaining members to Everything else", "Mic %s", saved(mic));
	drop(other);
	drop(mic);
}

// Not onto a fader past the plan.
static void scenario_tracklocked(void)
{
	if (!start("panel-tracklocked", FREE_SETTINGS))
		return;
	bool ok = panel_move_uuid("track:2", "f:Effects");
	result(!ok && strstr(panel_error, "plan") && !*track_fader(2), "tracklocked 1 not onto a locked fader", "ok %d \"%s\"", ok, panel_error);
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
	bool own_start = !strcmp(which, "locked") || !strcmp(which, "split") || !strcmp(which, "lockedstudio") || !strcmp(which, "tracklocked") || !strcmp(which, "trackreload") ||
			 !strcmp(which, "boxes");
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
	else if (!strcmp(which, "trackfader"))
		scenario_trackfader();
	else if (!strcmp(which, "tracklocked"))
		scenario_tracklocked();
	else if (!strcmp(which, "trackrules"))
		scenario_trackrules();
	else if (!strcmp(which, "trackreload"))
		scenario_trackreload();
	else if (!strcmp(which, "boxes"))
		scenario_boxes();
	else {
		fprintf(stderr, "usage: %s model|locked|moves|faders|split|settings|changes|nodialog\n", argv[0]);
		return 2;
	}
	return finish();
}
