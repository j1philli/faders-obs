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
	QString saved;     // "rest", or the fader it was put on (its own placement, kept under a box)
	QString savedKind; // "rest" or "fader" (a fader may be called "rest")
	QString state;    // rest, ok, track, locked, deleted, dropped, parked, extra, unmixed
	QString platform; // on the split fader: "twitch" / "youtube"
	int lane = -1;    // the fader it's listed under, -1 = Everything else
	QStringList scenes;
	int tracks = 0;   // the OBS tracks it's ticked for (bit 0 = Track 1)
	int viaTrack = 0; // in this track's box on a fader (0 = no): see placement.h
	bool placed = false; // the streamer put it somewhere (Everything else too); false = never placed
	bool monitorOnly = false; // Audio Monitoring is Monitor Only: not in the stream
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

// A track on a fader (the plugin's track_faders): a box on `fader` holding every source ticked for
// OBS's Track `track` (placement.h). Taking one out breaks the box: the track comes off, the rest
// stay on `fader` on their own.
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
	int countIn(int lane) const; // -1 = Everything else
	int laneOf(const QString &fader) const; // -1: no such fader
	const Source *find(const QString &uuid) const;
	// A source's own placement, for Undo: x:rest or f:/tw:/yt:<fader> (in a box, what's underneath).
	// For "track:N", the track's fader (f:<fader>) or x:rest (on none).
	QString placementValue(const QString &uuid) const;
	// Putting these tracks on the fader at `lane` would take these sources from another fader
	// (placement.c's rule, run on the snapshot): the confirm before it happens. None when the
	// plugin would refuse the move.
	struct Taken {
		const Source *source;
		QString from; // "on Game", "in Track 2's box on Game", "in Everything else"
	};
	QVector<Taken> tracksWouldTake(const QVector<int> &tracks, int lane) const;
	// One of the split fader's own two sources (split.h's fdr_split_held): no box takes it.
	bool splitHeld(const Source &s) const;
};

} // namespace fdr
