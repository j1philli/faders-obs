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
// What Tools → Faders' window shows, read from the plugin in one snapshot (src/panel.h has the
// JSON). Plain values: the window rebuilds its view from a new one whenever the plugin changes.
#pragma once
#include <QString>
#include <QStringList>
#include <QVector>

namespace fdr {

enum class Tone { Neutral, Ok, Warn, Error, Accent };
Tone toneFrom(const QString &name);

struct Status {
	Tone tone = Tone::Neutral;
	QString title, detailHtml, metaHtml, fine;
	bool live = false;
};

struct Callout {
	QString id;
	Tone tone = Tone::Neutral;
	QString titleHtml, bodyHtml;
};

struct Fader {
	QString name;
	bool locked = false;
	QString unlockPlan; // the plan that opens it, when locked ("Pro", "Studio", "")
	QString splitGate;  // "" = may be the split fader; else why not ("Needs Pro or Studio")
	QString splitUpgrade; // on Free: the split item offers this plan ("Pro", "Studio"; split.h's fdr_split_upgrade_plan)
};

struct Source {
	QString uuid, name, kind, kindName;
	QString saved;     // "new", "rest", or the fader it was put on
	QString savedKind; // "new", "rest" or "fader" (a fader may be called "new")
	QString state;    // new, rest, ok, locked, deleted, dropped, parked, extra, unmixed
	QString platform; // on the split fader: "twitch" / "youtube"
	int lane = -1;    // the fader it's listed under, -1 = Everything else
	QStringList scenes;
	int tracks = 0;   // the OBS tracks it's ticked for (bit 0 = Track 1)
	int viaTrack = 0; // never placed, it plays through this track on a fader (0 = no)
	bool monitorOnly = false; // Audio Monitoring is Monitor Only: not in the stream
	// Never placed by the streamer: NEW in Everything else, or NEW on the fader a track of its
	// brought it to (until it's looked at: OBS ticks every track for a new source).
	bool isNew() const { return state == QLatin1String("new") || viaTrack > 0; }
};

struct SplitView {
	QString fader; // "" = none
	int lane = -1;
	bool on = false;
	QString why; // split.h's fdr_split_why_name
	int track = 0;
	QString twitch, youtube; // the chosen sources' uuids
	QString infoHtml, warningsHtml;
};

// A track on a fader (the plugin's track_faders): OBS's Track `track` brings the never-placed
// sources ticked for it to `fader`.
struct TrackFader {
	int track = 0;
	QString fader;
	int lane = -1;     // -1: the fader is gone
	QString state;     // "ok", "locked", "deleted"
};

struct Snapshot {
	QString version;
	Status status;
	QVector<Callout> callouts;
	QString key;
	bool enabled = true, onlyLive = true;
	QString plan;
	int allowance = 0; // 0 = not known
	int maxFaders = 15;
	QVector<Fader> faders;
	SplitView split;
	QVector<Source> sources;
	int unmixed = 0;
	int streamTrack = 1; // the OBS track the stream carries (1–6)
	QVector<TrackFader> trackFaders;
	const TrackFader *trackFader(int track) const; // nullptr: on no fader
	// Whether the stream carries this source: not Monitor Only, and ticked for the stream's track
	// (or, while a fader is split, YouTube's track). If not, viewers don't hear it anywhere: not in
	// Everything else (the stream's track minus the faders), and the mixer leaves it off its fader.
	bool inStream(const Source &s) const;
	// Why not, for the chip and its tooltip ("" = it is): "isn't on Track 1" or "is Monitor Only".
	QString notInStreamWhy(const Source &s) const;

	static Snapshot fromJson(const QByteArray &json);
	int newCount() const;
	int countIn(int lane) const; // -1 = Everything else
	const Source *find(const QString &uuid) const;
	// The value that puts a source back where it is now (for Undo): x:new, x:rest, f:/tw:/yt:<fader>.
	// For "track:N", the track's fader (f:<fader>) or x:new (on none).
	QString placementValue(const QString &uuid) const;
};

} // namespace fdr
