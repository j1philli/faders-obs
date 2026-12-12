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
#include "model.hpp"
extern "C" {
#include "../placement.h"
#include "../split.h"
}

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace fdr {

Tone toneFrom(const QString &name)
{
	if (name == QLatin1String("ok"))
		return Tone::Ok;
	if (name == QLatin1String("warn"))
		return Tone::Warn;
	if (name == QLatin1String("error"))
		return Tone::Error;
	if (name == QLatin1String("accent"))
		return Tone::Accent;
	return Tone::Neutral;
}

Snapshot Snapshot::fromJson(const QByteArray &json)
{
	Snapshot s;
	const QJsonObject o = QJsonDocument::fromJson(json).object();
	s.version = o.value(QLatin1String("version")).toString();
	const QJsonObject st = o.value(QLatin1String("status")).toObject();
	s.status.tone = toneFrom(st.value(QLatin1String("tone")).toString());
	s.status.title = st.value(QLatin1String("title")).toString();
	s.status.detailHtml = st.value(QLatin1String("detail")).toString();
	s.status.metaHtml = st.value(QLatin1String("meta")).toString();
	s.status.fine = st.value(QLatin1String("fine")).toString();
	s.status.live = st.value(QLatin1String("live")).toBool();
	for (const auto &v : o.value(QLatin1String("callouts")).toArray()) {
		const QJsonObject c = v.toObject();
		s.callouts.push_back({c.value(QLatin1String("id")).toString(), toneFrom(c.value(QLatin1String("tone")).toString()),
				      c.value(QLatin1String("title")).toString(), c.value(QLatin1String("body")).toString()});
	}
	const QJsonObject set = o.value(QLatin1String("settings")).toObject();
	s.key = set.value(QLatin1String("key")).toString();
	s.enabled = set.value(QLatin1String("enabled")).toBool(true);
	s.onlyLive = set.value(QLatin1String("only_live")).toBool(true);
	s.plan = o.value(QLatin1String("plan")).toString();
	s.allowance = o.value(QLatin1String("allowance")).toInt();
	s.maxFaders = o.value(QLatin1String("max_faders")).toInt(15);
	for (const auto &v : o.value(QLatin1String("faders")).toArray()) {
		const QJsonObject f = v.toObject();
		s.faders.push_back({f.value(QLatin1String("name")).toString(), f.value(QLatin1String("locked")).toBool(),
				    f.value(QLatin1String("unlock_plan")).toString(), f.value(QLatin1String("split_gate")).toString(),
				    f.value(QLatin1String("split_upgrade")).toString()});
	}
	const QJsonObject sp = o.value(QLatin1String("split")).toObject();
	s.split.fader = sp.value(QLatin1String("fader")).toString();
	s.split.lane = sp.value(QLatin1String("index")).toInt(-1);
	s.split.on = sp.value(QLatin1String("on")).toBool();
	s.split.why = sp.value(QLatin1String("why")).toString();
	s.split.track = sp.value(QLatin1String("track")).toInt();
	s.split.twitch = sp.value(QLatin1String("twitch")).toString();
	s.split.youtube = sp.value(QLatin1String("youtube")).toString();
	s.split.infoHtml = sp.value(QLatin1String("info")).toString();
	s.split.warningsHtml = sp.value(QLatin1String("warnings")).toString();
	for (const auto &v : o.value(QLatin1String("sources")).toArray()) {
		const QJsonObject x = v.toObject();
		Source src;
		src.uuid = x.value(QLatin1String("uuid")).toString();
		src.name = x.value(QLatin1String("name")).toString();
		src.kind = x.value(QLatin1String("kind")).toString();
		src.kindName = x.value(QLatin1String("kind_name")).toString();
		src.saved = x.value(QLatin1String("saved")).toString();
		src.savedKind = x.value(QLatin1String("saved_kind")).toString();
		src.state = x.value(QLatin1String("state")).toString();
		src.platform = x.value(QLatin1String("platform")).toString();
		src.lane = x.value(QLatin1String("lane")).toInt(-1);
		src.tracks = x.value(QLatin1String("tracks")).toInt();
		src.viaTrack = x.value(QLatin1String("via_track")).toInt();
		src.placed = x.value(QLatin1String("placed")).toBool();
		src.monitorOnly = x.value(QLatin1String("monitor_only")).toBool();
		// obs_data arrays hold objects: [{"value": "Gameplay"}, …]
		for (const auto &sc : x.value(QLatin1String("scenes")).toArray())
			src.scenes << (sc.isObject() ? sc.toObject().value(QLatin1String("value")).toString() : sc.toString());
		s.sources.push_back(src);
	}
	s.unmixed = o.value(QLatin1String("unmixed")).toInt();
	s.streamTrack = o.value(QLatin1String("stream_track")).toInt(1);
	for (const auto &v : o.value(QLatin1String("track_faders")).toArray()) {
		const QJsonObject x = v.toObject();
		TrackFader t;
		t.track = x.value(QLatin1String("track")).toInt();
		t.fader = x.value(QLatin1String("fader")).toString();
		t.lane = x.value(QLatin1String("lane")).toInt(-1);
		t.state = x.value(QLatin1String("state")).toString();
		if (t.track >= 1 && t.track <= 6)
			s.trackFaders.push_back(t);
	}
	return s;
}

int Snapshot::countIn(int lane) const
{
	int n = 0;
	for (const auto &s : sources)
		n += s.lane == lane ? 1 : 0;
	return n;
}

int Snapshot::laneOf(const QString &fader) const
{
	const QByteArray want = fader.toUtf8();
	for (int i = 0; i < faders.size(); i++)
		if (fdr_place_same_name(faders[i].name.toUtf8().constData(), want.constData()))
			return i; // as the plugin compares names (ASCII letters without case)
	return -1;
}

bool Snapshot::splitHeld(const Source &s) const
{
	return fdr_split_held(split.fader.toUtf8().constData(), s.savedKind == QLatin1String("fader") ? s.saved.toUtf8().constData() : "", s.platform.toUtf8().constData());
}

QVector<Snapshot::Taken> Snapshot::tracksWouldTake(const QVector<int> &tracks, int lane) const
{
	QVector<Taken> out;
	// A move the plugin refuses takes nothing (so nothing is asked): a fader that's gone, locked or
	// split, or a track a split fader's source is ticked for (plugin-main.c's place_track; the
	// window moves each track on its own, so one refused leaves the others).
	if (lane < 0 || lane >= faders.size() || faders[lane].locked || (lane == split.lane && !split.fader.isEmpty()))
		return out;
	uint32_t going = 0;
	for (int t : tracks) {
		if (t < 1 || t > FDR_TRACKS)
			continue;
		bool refused = false;
		for (const auto &s : sources)
			refused = refused || (splitHeld(s) && (s.tracks & (1 << (t - 1))));
		if (!refused)
			going |= 1u << (t - 1);
	}
	// Put on now, they're the last action (placement.h): each takes every source ticked for it
	// but the split fader's own, whatever box or fader it's in.
	for (const auto &s : sources) {
		if (s.uuid.startsWith(QLatin1String("track:")) || splitHeld(s) || !(uint32_t(s.tracks) & going))
			continue;
		if (s.lane == lane || (s.lane < 0 && !s.placed))
			continue; // there already, or never placed: nothing to ask
		if (s.lane < 0) {
			out.push_back({&s, QStringLiteral("in Everything else")}); // put there
			continue;
		}
		const QString on = faders.value(s.lane).name;
		out.push_back({&s, s.viaTrack > 0 ? QStringLiteral("in Track %1's box on %2").arg(s.viaTrack).arg(on) : QStringLiteral("on %1").arg(on)});
	}
	return out;
}

const Source *Snapshot::find(const QString &uuid) const
{
	for (const auto &s : sources)
		if (s.uuid == uuid)
			return &s;
	return nullptr;
}

const TrackFader *Snapshot::trackFader(int track) const
{
	for (const auto &t : trackFaders)
		if (t.track == track)
			return &t;
	return nullptr;
}

QString Snapshot::notInStreamWhy(const Source &s) const
{
	if (s.uuid.startsWith(QLatin1String("track:")))
		return QString(); // a track's row, not a source
	if (s.monitorOnly)
		return QStringLiteral("is Monitor Only");
	if (streamTrack < 1 || streamTrack > 6)
		return QString(); // not known: say nothing
	int bits = 1 << (streamTrack - 1);
	const bool youtube = split.on && split.track >= 1 && split.track <= 6 && split.track != streamTrack;
	if (youtube)
		bits |= 1 << (split.track - 1);
	if (s.tracks & bits)
		return QString();
	return youtube ? QStringLiteral("isn't on Track %1 or Track %2 (YouTube's)").arg(streamTrack).arg(split.track) : QStringLiteral("isn't on Track %1").arg(streamTrack);
}

bool Snapshot::inStream(const Source &s) const
{
	return notInStreamWhy(s).isEmpty();
}

QString Snapshot::placementValue(const QString &uuid) const
{
	if (uuid.startsWith(QLatin1String("track:"))) {
		const TrackFader *t = trackFader(uuid.mid(6).toInt());
		// On a fader that's gone: nothing a move could restore (it would be refused), so off.
		return t && t->lane >= 0 ? QStringLiteral("f:") + t->fader : QStringLiteral("x:rest");
	}
	const Source *s = find(uuid);
	if (!s || s->savedKind != QLatin1String("fader"))
		return QStringLiteral("x:rest");
	if (s->platform == QLatin1String("twitch"))
		return QStringLiteral("tw:") + s->saved;
	if (s->platform == QLatin1String("youtube"))
		return QStringLiteral("yt:") + s->saved;
	return QStringLiteral("f:") + s->saved;
}

} // namespace fdr
