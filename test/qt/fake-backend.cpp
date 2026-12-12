/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "fake-backend.hpp"

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <vector>

namespace fdr::test {

// The plugin matches fader names ignoring ASCII case only (astrcmpi, src/names.c).
static bool asciiSame(const QString &a, const QString &b)
{
	const QByteArray x = a.toUtf8(), y = b.toUtf8();
	if (x.size() != y.size())
		return false;
	for (int i = 0; i < x.size(); i++) {
		const char cx = x[i] >= 'A' && x[i] <= 'Z' ? char(x[i] + 32) : x[i];
		const char cy = y[i] >= 'A' && y[i] <= 'Z' ? char(y[i] + 32) : y[i];
		if (cx != cy)
			return false;
	}
	return true;
}
static bool asciiContains(const QStringList &list, const QString &name)
{
	for (const auto &n : list)
		if (asciiSame(n, name))
			return true;
	return false;
}

namespace {
struct List {
	std::vector<QByteArray> bytes;
	std::vector<const char *> ptrs;
	fdr_fader_list list{};
	List(const QStringList &names, int allowance)
	{
		for (const auto &n : names)
			bytes.push_back(n.toUtf8());
		for (const auto &b : bytes)
			ptrs.push_back(b.constData());
		const int n = int(ptrs.size());
		list = {ptrs.data(), n, allowance > 0 && allowance < n ? allowance : n};
	}
};
} // namespace

// A source as placement.c sees it (plugin-main.c's place_source_of): the split fader's own two
// (fdr_split_held) are in no box.
void FakeBackend::placed(const FakeSource &s, Placed *out) const
{
	out->name = s.fader.toUtf8();
	// A split fader that's been removed holds nothing.
	const QByteArray split = asciiContains(faders, splitFader) ? splitFader.toUtf8() : QByteArray(), plat = s.platform.toUtf8();
	out->src = {s.fader.isEmpty() ? FDR_SAVED_REST : FDR_SAVED_FADER, out->name.constData(), s.at, uint32_t(s.tracks),
		    fdr_split_held(split.constData(), out->name.constData(), plat.constData()), {0}};
	for (int t = 0; t < 6; t++)
		out->src.ticked_at[t] = s.tickedAt[t];
}

// The map placement.c resolves with: the plugin's track_faders (the split fader carries none).
void FakeBackend::trackMap(fdr_track_map *map, QByteArray bytes[6]) const
{
	*map = {};
	for (int t = 0; t < 6; t++) {
		bytes[t] = trackFaders[t].toUtf8();
		map->fader[t] = trackFaders[t].isEmpty() || asciiSame(trackFaders[t], splitFader) ? nullptr : bytes[t].constData();
		map->at[t] = trackAt[t];
	}
}

// The track whose box a source is in now (0 = none): plugin-main.c's box_of.
int FakeBackend::boxOf(const FakeSource &s) const
{
	List l(faders, allowance);
	QByteArray tb[6];
	fdr_track_map tmap;
	trackMap(&tmap, tb);
	Placed p;
	placed(s, &p);
	return fdr_place_track_of(&l.list, &tmap, &p.src);
}

void FakeBackend::journalSource(const FakeSource &s)
{
	for (const auto &x : journal_)
		if (x.toObject().value(QLatin1String("uuid")).toString() == s.uuid)
			return;
	journal_.append(QJsonObject{{QStringLiteral("uuid"), s.uuid},
				    {QStringLiteral("had"), !s.fader.isEmpty()},
				    {QStringLiteral("fader"), s.fader},
				    {QStringLiteral("platform"), s.platform},
				    {QStringLiteral("at"), double(s.at)}});
}
void FakeBackend::journalTrack(int t)
{
	for (const auto &x : journal_)
		if (x.toObject().value(QLatin1String("track")).toInt() == t)
			return;
	journal_.append(QJsonObject{{QStringLiteral("track"), t}, {QStringLiteral("fader"), trackFaders[t - 1]}, {QStringLiteral("at"), double(trackAt[t - 1])}});
}

// Taking `leaving` out of Track t's box: the others are placed on its fader (stamped with the
// move's `at`), the track comes off (plugin-main.c's break_box).
void FakeBackend::breakBox(int t, const FakeSource *leaving, long long at)
{
	const QString fader = trackFaders[t - 1];
	QVector<FakeSource *> members;
	for (auto &o : sources)
		if (&o != leaving && boxOf(o) == t)
			members << &o;
	for (FakeSource *o : members) {
		journalSource(*o);
		o->fader = fader;
		o->platform.clear();
		o->at = at;
	}
	journalTrack(t);
	trackFaders[t - 1].clear();
	trackAt[t - 1] = 0;
	boxBreaks++;
}

// Use the plugin's planner, including for a saved map from before whole-track placement.
void FakeBackend::reconcileBoxes()
{
	List l(faders, allowance);
	QByteArray tb[6];
	fdr_track_map map;
	trackMap(&map, tb);
	uint32_t broken = 0;
	for (const auto &s : sources) {
		Placed p;
		placed(s, &p);
		fdr_place_plan_member(&l.list, &map, &p.src, false, &broken);
	}
	for (int t = 0; t < 6; t++)
		if (broken & (1u << t))
			breakBox(t + 1, nullptr, ++clock);
	for (auto &s : sources) {
		if (s.fader.isEmpty() || !boxOf(s))
			continue;
		journalSource(s);
		s.fader.clear();
		s.platform.clear();
	}
}

Snapshot FakeBackend::snapshot()
{
	reconcileBoxes();
	snapshots++;
	Snapshot s;
	s.version = QStringLiteral("0.4.1");
	s.key = key;
	s.enabled = enabled;
	s.onlyLive = onlyLive;
	s.plan = plan;
	s.allowance = allowance;
	s.status.tone = statusTone;
	s.status.title = QStringLiteral("Connected as testchannel");
	s.status.detailHtml = QStringLiteral("No one is mixing yet.");
	List l(faders, allowance);
	const QByteArray split = splitFader.toUtf8();
	const QByteArray planBytes = plan.toUtf8();
	fdr_account acc{planBytes.constData(), true, youtube};

	// The split fader's chosen sources: the first of each platform saved on it.
	QString tw, yt;
	for (const auto &src : sources)
		if (!splitFader.isEmpty() && asciiSame(src.fader, splitFader)) {
			if (src.platform == QLatin1String("twitch") && tw.isEmpty())
				tw = src.uuid;
			if (src.platform == QLatin1String("youtube") && yt.isEmpty())
				yt = src.uuid;
		}
	fdr_split_input in{&l.list, split.constData(), youtubeTrack, acc, !tw.isEmpty(), !yt.isEmpty(), 0};
	fdr_split_state st{};
	fdr_split_evaluate(&in, &st);
	s.split.fader = st.fader >= 0 ? faders[st.fader] : QString();
	s.split.lane = st.fader;
	s.split.on = st.on;
	s.split.why = QString::fromUtf8(fdr_split_why_name(st.why));
	s.split.track = youtubeTrack;
	s.streamTrack = streamTrack;
	s.split.twitch = tw;
	s.split.youtube = yt;

	// Tracks on faders, as the plugin's track_faders: and the map placement.c resolves with.
	QByteArray tbytes[6];
	fdr_track_map tmap{};
	trackMap(&tmap, tbytes);
	for (int t = 0; t < 6; t++) {
		if (!tmap.fader[t]) // the split fader carries no track
			continue;
		TrackFader tf;
		tf.track = t + 1;
		tf.fader = trackFaders[t];
		tf.lane = fdr_place_find(&l.list, tbytes[t].constData());
		tf.state = tf.lane < 0 ? QStringLiteral("deleted") : tf.lane >= l.list.open ? QStringLiteral("locked") : QStringLiteral("ok");
		if (tf.lane >= 0 && faders[tf.lane] != trackFaders[t])
			tf.fader = faders[tf.lane];
		s.trackFaders.push_back(tf);
	}
	for (int i = 0; i < faders.size(); i++) {
		Fader f;
		f.name = faders[i];
		f.locked = i >= l.list.open;
		const char *unlock = f.locked ? fdr_plan_for_faders(i + 1) : nullptr;
		f.unlockPlan = unlock && !asciiSame(QString::fromUtf8(unlock), plan) ? QString::fromUtf8(unlock) : QString(); // on it already: none
		const QByteArray name = faders[i].toUtf8();
		const enum fdr_split_gate g = fdr_split_gate(&acc, &l.list, split.constData(), name.constData());
		f.splitGate = g == FDR_SPLIT_GATE_OK ? QString() : QString::fromUtf8(fdr_split_gate_text(g));
		const char *offer = fdr_split_upgrade_plan(&acc, g, f.locked, unlock);
		f.splitUpgrade = offer ? QString::fromUtf8(offer) : QString();
		s.faders.push_back(f);
	}
	for (const auto &src : sources) {
		Source o;
		o.uuid = src.uuid;
		o.name = src.name;
		o.kind = src.kind;
		o.kindName = src.kindName;
		o.platform = src.platform;
		o.scenes = src.scenes;
		o.tracks = src.tracks;
		o.monitorOnly = src.monitorOnly;
		const fdr_saved saved = src.fader.isEmpty() ? FDR_SAVED_REST : FDR_SAVED_FADER;
		o.saved = saved == FDR_SAVED_REST ? QStringLiteral("rest") : src.fader;
		o.savedKind = saved == FDR_SAVED_REST ? QStringLiteral("rest") : QStringLiteral("fader");
		Placed p;
		placed(src, &p);
		const QByteArray &fname = p.name;
		fdr_state state;
		int via = 0;
		int lane = fdr_place_resolve(&l.list, &tmap, &p.src, false, &state, &via);
		o.viaTrack = via;
		lane = fdr_place_listed(&l.list, &tmap, lane, state, fname.constData(), via); // the plugin's own rule
		o.state = QString::fromUtf8(fdr_state_name(state));
		if (state == FDR_STATE_ON_FADER && !splitFader.isEmpty()) {
			const QByteArray plat = src.platform.toUtf8();
			const bool chosen = src.uuid == tw || src.uuid == yt;
			const enum fdr_split_role role = fdr_split_role(&st, split.constData(), fname.constData(), fdr_platform_parse(plat.constData()), chosen);
			if (role == FDR_SPLIT_ROLE_PARKED || role == FDR_SPLIT_ROLE_EXTRA) {
				lane = role == FDR_SPLIT_ROLE_PARKED ? lane : -1;
				o.state = QString::fromUtf8(fdr_split_role_name(role));
			}
		}
		o.lane = lane;
		s.sources.push_back(o);
	}
	return s;
}

bool FakeBackend::move(const QString &uuid, const QString &value, QString *error, QByteArray *undo)
{
	journal_ = QJsonArray();
	if (undo)
		undo->clear();
	auto done = [&](bool ok) {
		if (ok && undo && !journal_.isEmpty())
			*undo = QJsonDocument(QJsonObject{{QStringLiteral("undo"), journal_}}).toJson(QJsonDocument::Compact);
		journal_ = QJsonArray();
		return ok;
	};
	if (uuid.startsWith(QLatin1String("track:")))
		return done(moveTrack(uuid.mid(6).toInt(), value, error));
	FakeSource *src = nullptr;
	for (auto &s : sources)
		if (s.uuid == uuid)
			src = &s;
	List l(faders, allowance);
	const QByteArray v = value.toUtf8(), split = splitFader.toUtf8();
	auto refuse = [&](const QString &why) {
		refusals++;
		if (error)
			*error = QStringLiteral("Couldn't move \"%1\": %2").arg(src ? src->name : QStringLiteral("?"), why);
		return false;
	};
	fdr_platform p = FDR_PLATFORM_ALL;
	char fader[FDR_PLACE_NAME_MAX];
	if (fdr_split_value_decode(v.constData(), nullptr, nullptr, 0)) {
		const fdr_split_reject r = fdr_split_check_pick(&l.list, split.constData(), v.constData(), &p, fader, sizeof(fader));
		if (r != FDR_SPLIT_OK || !src)
			return refuse(QStringLiteral("only a fader with \"Two sources: one per platform\" takes a source per platform."));
		const QString plat = QString::fromUtf8(fdr_platform_name(p));
		const long long at = ++clock;
		const int box = boxOf(*src); // a split fader carries no track: out of its box
		journalSource(*src);
		src->fader = QString::fromUtf8(fader);
		src->platform = plat;
		src->at = at;
		for (auto &o : sources)
			if (&o != src && asciiSame(o.fader, QString::fromUtf8(fader)) && o.platform == plat) {
				journalSource(o);
				o.fader.clear();
				o.platform.clear();
				o.at = at;
			}
		if (box)
			breakBox(box, src, at);
		moves++;
		emit changed();
		return done(true);
	}
	fdr_value kind;
	int idx;
	const fdr_reject r = fdr_place_check(&l.list, v.constData(), &kind, fader, &idx);
	if (r == FDR_REJECT_LOCKED)
		return refuse(QStringLiteral("\"%1\" isn't in your plan, so it plays in Everything else.").arg(QString::fromUtf8(fader)));
	if (r != FDR_OK)
		return refuse(QStringLiteral("there's no fader called that any more."));
	if (kind == FDR_VALUE_FADER && fdr_split_check_move(split.constData(), fader) == FDR_SPLIT_REJECT_ONLY_TWO)
		return refuse(QStringLiteral("\"%1\" takes one Twitch source and one YouTube source.").arg(QString::fromUtf8(fader)));
	if (!src)
		return refuse(QStringLiteral("it no longer exists."));
	// In a track's box: onto the box's own fader it's there already; anywhere else breaks the box.
	const int box = boxOf(*src);
	if (box) {
		QByteArray tb[6];
		fdr_track_map tmap;
		trackMap(&tmap, tb);
		if (!fdr_place_leaves_box(&tmap, box, kind, fader))
			return done(true);
	}
	const long long at = ++clock;
	journalSource(*src);
	src->fader = kind == FDR_VALUE_FADER ? QString::fromUtf8(fader) : QString();
	src->platform.clear();
	src->at = at;
	if (box)
		breakBox(box, src, at);
	moves++;
	emit changed();
	return done(true);
}

bool FakeBackend::clearFader(const QString &fader, QString *error, QByteArray *undo)
{
	const auto before = snapshot();
	const int lane = before.laneOf(fader);
	if (lane < 0) {
		*error = QStringLiteral("That fader no longer exists.");
		return false;
	}
	journal_ = {};
	const auto at = ++clock;
	for (auto &s : sources) {
		const auto *row = before.find(s.uuid);
		if (row->lane != lane && !(row->state == QLatin1String("extra") && asciiSame(s.fader, fader)))
			continue;
		journalSource(s);
		s.fader.clear();
		s.platform.clear();
		s.at = at;
	}
	for (const auto &tf : before.trackFaders) {
		if (tf.lane != lane)
			continue;
		journalTrack(tf.track);
		trackFaders[tf.track - 1].clear();
		trackAt[tf.track - 1] = 0;
	}
	if (!journal_.isEmpty())
		*undo = QJsonDocument(QJsonObject{{QStringLiteral("undo"), journal_}}).toJson(QJsonDocument::Compact);
	journal_ = {};
	emit changed();
	return true;
}

// Undo: the journal written back as it was, unchecked (plugin-main.c's fdr_panel_restore).
bool FakeBackend::restore(const QByteArray &undo, QString *error)
{
	const QJsonArray items = QJsonDocument::fromJson(undo).object().value(QLatin1String("undo")).toArray();
	if (items.isEmpty()) {
		if (error)
			*error = QStringLiteral("There's nothing to undo.");
		return false;
	}
	for (const auto &v : items) {
		const QJsonObject x = v.toObject();
		if (x.contains(QLatin1String("uuid"))) {
			for (auto &s : sources)
				if (s.uuid == x.value(QLatin1String("uuid")).toString()) {
					s.fader = x.value(QLatin1String("had")).toBool() ? x.value(QLatin1String("fader")).toString() : QString();
					s.platform = x.value(QLatin1String("platform")).toString();
					s.at = (long long)x.value(QLatin1String("at")).toDouble();
				}
		} else {
			const int t = x.value(QLatin1String("track")).toInt();
			if (t >= 1 && t <= 6) {
				trackFaders[t - 1] = x.value(QLatin1String("fader")).toString();
				trackAt[t - 1] = (long long)x.value(QLatin1String("at")).toDouble();
			}
		}
	}
	restores++;
	emit changed();
	return true;
}

// A track onto a fader or off it, checked like the plugin does (fdr_panel_move, plugin-main.c).
bool FakeBackend::moveTrack(int t, const QString &value, QString *error)
{
	List l(faders, allowance);
	const QByteArray v = value.toUtf8(), split = splitFader.toUtf8();
	auto refuse = [&](const QString &why) {
		refusals++;
		if (error)
			*error = why;
		return false;
	};
	if (t < 1 || t > 6)
		return refuse(QStringLiteral("There's no Track %1 in OBS.").arg(t));
	fdr_value kind;
	int idx;
	char fader[FDR_PLACE_NAME_MAX];
	const fdr_reject r = fdr_place_check(&l.list, v.constData(), &kind, fader, &idx);
	if (r == FDR_REJECT_LOCKED)
		return refuse(QStringLiteral("Couldn't put Track %1 on \"%2\": it isn't in your plan.").arg(t).arg(value.mid(2)));
	if (r == FDR_REJECT_MISSING)
		return refuse(QStringLiteral("Couldn't put Track %1 on \"%2\": there's no fader called that any more.").arg(t).arg(value.mid(2)));
	if (r != FDR_OK)
		return refuse(QStringLiteral("Couldn't put Track %1 there: that isn't a place a track can go.").arg(t));
	if (kind == FDR_VALUE_FADER && fdr_split_check_move(split.constData(), fader) == FDR_SPLIT_REJECT_ONLY_TWO)
		return refuse(QStringLiteral("Couldn't put Track %1 on \"%2\": it takes one Twitch source and one YouTube source, not a track.").arg(t).arg(QString::fromUtf8(fader)));
	// A split fader's two sources stay where the split has them (placement.h): a track one of them is
	// ticked for can't go on a fader.
	if (kind == FDR_VALUE_FADER)
		for (const auto &o : sources)
			if (Placed p; (placed(o, &p), p.src.split_held) && (o.tracks & (1 << (t - 1))))
				return refuse(QStringLiteral("Couldn't put Track %1 on \"%2\": \"%3\" is ticked for it, and it's %4's %5 source. Untick Track %1 for it in OBS (Edit → Advanced Audio Properties) first.")
						      .arg(t)
						      .arg(QString::fromUtf8(fader), o.name, o.fader, o.platform == QLatin1String("youtube") ? QStringLiteral("YouTube") : QStringLiteral("Twitch")));
	if (kind == FDR_VALUE_REST && !trackFaders[t - 1].isEmpty())
		reconcileBoxes();
	journalTrack(t);
	trackFaders[t - 1] = kind == FDR_VALUE_FADER ? QString::fromUtf8(fader) : QString();
	trackAt[t - 1] = kind == FDR_VALUE_FADER ? ++clock : 0;
	reconcileBoxes();
	moves++;
	emit changed();
	return true;
}

bool FakeBackend::setFaders(const QStringList &names, QString *error)
{
	for (int i = 0; i < names.size(); i++) {
		std::vector<QByteArray> others;
		std::vector<const char *> ptrs;
		for (int j = 0; j < names.size(); j++)
			if (j != i)
				others.push_back(names[j].toUtf8());
		for (const auto &b : others)
			ptrs.push_back(b.constData());
		const QByteArray n = names[i].toUtf8();
		const fdr_name_problem p = fdr_name_check(n.constData(), ptrs.data(), int(ptrs.size()));
		if (p != FDR_NAME_OK) {
			if (error)
				*error = QString::fromUtf8(fdr_name_problem_text(p));
			return false;
		}
	}
	// A rename in place (same count, one name changed) keeps what was on it.
	if (names.size() == faders.size())
		for (int i = 0; i < names.size(); i++)
			if (names[i] != faders[i] && !asciiContains(faders, names[i]) && !asciiContains(names, faders[i])) {
				for (auto &s : sources)
					if (asciiSame(s.fader, faders[i]))
						s.fader = names[i];
				if (asciiSame(splitFader, faders[i]))
					splitFader = names[i];
				for (auto &t : trackFaders) // its tracks follow (follow_renames)
					if (asciiSame(t, faders[i]))
						t = names[i];
			}
	faders = names;
	emit changed();
	return true;
}

bool FakeBackend::setSplit(const QString &fader, bool on, QString *error)
{
	if (!on) {
		if (asciiSame(splitFader, fader)) {
			// As toggle_split: the chosen Twitch source stays on it, the chosen YouTube source
			// goes to Everything else, both untagged; anything else keeps its place and tag.
			const long long at = ++clock;
			FakeSource *tw = nullptr, *yt = nullptr;
			for (auto &s : sources)
				if (asciiSame(s.fader, fader)) {
					if (s.platform == QLatin1String("twitch") && !tw)
						tw = &s;
					if (s.platform == QLatin1String("youtube") && !yt)
						yt = &s;
				}
			if (tw) {
				tw->platform.clear();
				tw->at = at;
			}
			if (yt) {
				yt->fader.clear();
				yt->platform.clear();
				yt->at = at;
			}
			splitFader.clear();
		}
		emit changed();
		return true;
	}
	for (int t = 0; t < 6; t++) // a fader that carries a track can't be split (toggle_split)
		if (asciiSame(trackFaders[t], fader)) {
			if (error)
				*error = QStringLiteral("Couldn't give \"%1\" two sources: Track %2 is on it. Take the track off first.").arg(fader).arg(t + 1);
			return false;
		}
	List l(faders, allowance);
	const QByteArray planBytes = plan.toUtf8(), split = splitFader.toUtf8(), name = fader.toUtf8();
	fdr_account acc{planBytes.constData(), true, youtube};
	int on_fader = 0;
	FakeSource *only = nullptr;
	for (auto &s : sources)
		if (asciiSame(s.fader, fader) && !boxOf(s)) { // one in a track's box plays on the box's fader
			on_fader++;
			only = &s;
		}
	const fdr_split_reject r = fdr_split_check_tick(&acc, &l.list, split.constData(), name.constData(), on_fader);
	if (r != FDR_SPLIT_OK) {
		if (error)
			*error = QStringLiteral("Couldn't give \"%1\" two sources: %2").arg(fader, QString::fromUtf8(fdr_split_reject_name(r)));
		return false;
	}
	splitFader = fader;
	if (on_fader == 1) {
		only->platform = QStringLiteral("twitch");
		only->at = ++clock;
	}
	emit changed();
	return true;
}

} // namespace fdr::test
