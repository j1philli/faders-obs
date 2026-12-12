/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// A track on a fader is a box (Josh, Dec 11: "labeled track 1 with like a parent boundary around
// the sources it moved there. if one of the sources is removed from within that, the track 1
// parent goes away and its just individual sources left"). While the box is there, every source
// ticked for the track plays on that fader. Putting it on asks first when it takes sources that
// are on another fader. And there's no NEW any more (Josh: "remove the entire new concept").
// Against the stand-in plugin, which uses the plugin's own placement rules (src/placement.c).
#include <QtTest/QtTest>
#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>

#include "dialog-answer.hpp"
#include "fake-backend.hpp"
#include "ui/chip.hpp"
#include "ui/lane.hpp"
#include "ui/palette.hpp"
#include "ui/window.hpp"

using fdr::test::DialogAnswer;
using fdr::test::FakeBackend;

class TrackBoxTest : public QObject {
	Q_OBJECT

	// Track 3: Mic (placed on Voice), Spotify (never placed), BRB music (placed in Everything
	// else). Cam mic: Track 1 only.
	static void basic(FakeBackend &b)
	{
		b.add(QStringLiteral("Mic"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("Voice"));
		b.add(QStringLiteral("Spotify"), QStringLiteral("ffmpeg_source"));
		b.add(QStringLiteral("BRB music"), QStringLiteral("ffmpeg_source"));
		b.add(QStringLiteral("Cam mic"), QStringLiteral("ffmpeg_source"));
		b.byName(QStringLiteral("Mic"))->tracks = 0x5;
		b.byName(QStringLiteral("Spotify"))->tracks = 0x5; // the stream's Track 1 too: heard
		b.byName(QStringLiteral("BRB music"))->tracks = 0x5;
		b.byName(QStringLiteral("Cam mic"))->tracks = 0x1;
	}
	static QString uuid(FakeBackend &b, const char *name) { return b.byName(QString::fromUtf8(name))->uuid; }
	static void show(fdr::Window &w)
	{
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
	}
	static QWidget *box(fdr::Lane *l, int track)
	{
		for (QWidget *w : l->findChildren<QWidget *>(QStringLiteral("trackBox")))
			if (w->property("track").toInt() == track && !w->isHidden())
				return w;
		return nullptr;
	}
	static QStringList chipNames(QWidget *w)
	{
		QStringList out;
		for (fdr::Chip *c : w->findChildren<fdr::Chip *>())
			if (!c->isHidden())
				out << c->text();
		out.sort();
		return out;
	}

private slots:
	void aTrackOnAFaderIsABox()
	{
		FakeBackend b;
		basic(b);
		b.trackFaders[2] = QStringLiteral("Music");
		fdr::Window w(&b);
		show(w);
		QWidget *music = box(w.lane(2), 3);
		QVERIFY2(music, "no Track 3 box on Music");
		// The box's label is the track; inside, every source ticked for it, by name only.
		fdr::Chip *label = w.lane(2)->chip(QStringLiteral("track:3"));
		QVERIFY(label && music->isAncestorOf(label));
		QCOMPARE(label->text(), QStringLiteral("Track 3"));
		QCOMPARE(chipNames(music), (QStringList{QStringLiteral("BRB music"), QStringLiteral("Mic"), QStringLiteral("Spotify"), QStringLiteral("Track 3")}));
		// Mic moved from Voice with the whole track to Music.
		QVERIFY(!w.lane(0)->chip(uuid(b, "Mic")));
		QVERIFY2(w.lane(2)->chip(uuid(b, "Mic"))->accessibleName().contains(QStringLiteral("Track 3")), qPrintable(w.lane(2)->chip(uuid(b, "Mic"))->accessibleName()));
		// Live: a source ticked for Track 3 later joins the box.
		b.byName(QStringLiteral("Cam mic"))->tracks = 0x5;
		w.refresh();
		QVERIFY(music->isAncestorOf(w.lane(2)->chip(uuid(b, "Cam mic"))));
	}

	void takingOneOutBreaksTheBox()
	{
		FakeBackend b;
		basic(b);
		QVERIFY(b.move(QStringLiteral("track:3"), QStringLiteral("f:Music"), nullptr));
		fdr::Window w(&b);
		show(w);
		QVERIFY(w.moveSources({uuid(b, "Spotify")}, QStringLiteral("x:rest")));
		QVERIFY2(!box(w.lane(2), 3), "the box is still there");
		QVERIFY(b.trackFaders[2].isEmpty());
		// What was left stays on Music, as single sources; Spotify went where it was sent.
		QVERIFY(w.lane(2)->chip(uuid(b, "Mic")) && w.lane(2)->chip(uuid(b, "BRB music")));
		QCOMPARE(b.byName(QStringLiteral("Mic"))->fader, QStringLiteral("Music"));
		QCOMPARE(b.byName(QStringLiteral("BRB music"))->fader, QStringLiteral("Music"));
		QVERIFY(w.lane(-1)->chip(uuid(b, "Spotify")));
		const QString said = w.findChild<QLabel *>(QStringLiteral("lastMove"))->text();
		QVERIFY2(said.contains(QStringLiteral("Track 3")) && said.contains(QStringLiteral("Music")), qPrintable(said));
		// Undo restores the group. Only the track owns these placements.
		QVERIFY(w.undo());
		QVERIFY(box(w.lane(2), 3));
		QCOMPARE(b.trackFaders[2], QStringLiteral("Music"));
		QVERIFY(b.byName(QStringLiteral("Mic"))->fader.isEmpty());
		QVERIFY(b.byName(QStringLiteral("BRB music"))->fader.isEmpty());
	}

	// Onto its own box's fader: no move, the box stays.
	void aSourceOntoItsBoxsFaderStays()
	{
		FakeBackend b;
		basic(b);
		b.trackFaders[2] = QStringLiteral("Music");
		fdr::Window w(&b);
		show(w);
		QVERIFY(w.moveSources({uuid(b, "Spotify")}, QStringLiteral("f:Music")));
		QVERIFY(box(w.lane(2), 3));
		QCOMPARE(b.trackFaders[2], QStringLiteral("Music"));
	}

	void removingAConfirmedTrackDoesNotUndoTheMove()
	{
		FakeBackend b;
		basic(b);
		b.byName(QStringLiteral("BRB music"))->fader = QStringLiteral("Game");
		b.byName(QStringLiteral("Spotify"))->fader = QStringLiteral("Music");
		fdr::Window w(&b);
		show(w);
		const QString track = QStringLiteral("track:3");
		{
			DialogAnswer yes(QStringLiteral("Move"));
			QVERIFY(w.moveSources({track}, QStringLiteral("f:Music")));
			QVERIFY(yes.shown);
		}
		auto *label = w.lane(2)->chip(track);
		QVERIFY(label);
		emit label->removeRequested(track);
		QVERIFY(!w.lane(2)->chip(track));
		for (auto name : {"Mic", "BRB music", "Spotify"})
			QVERIFY2(w.lane(-1)->chip(uuid(b, name)), name);
		QVERIFY(w.findChild<QLabel *>("lastMove")->text().contains(QStringLiteral("Everything else")));
		QVERIFY(w.undo()); // undo removal
		QVERIFY(box(w.lane(2), 3));
		QVERIFY(b.byName(QStringLiteral("Mic"))->fader.isEmpty());
		QVERIFY(w.undo()); // only an explicit undo of the original move restores the old faders
		QVERIFY(w.lane(0)->chip(uuid(b, "Mic")));
		QVERIFY(w.lane(1)->chip(uuid(b, "BRB music")));
		QVERIFY(w.lane(2)->chip(uuid(b, "Spotify")));
	}

	void selectedTrackCanGoToEverythingElse()
	{
		FakeBackend b;
		basic(b);
		b.trackFaders[2] = QStringLiteral("Music");
		fdr::Window w(&b);
		show(w);
		// Merely viewing an existing collection must not clear its saved placements.
		QCOMPARE(b.byName(QStringLiteral("Mic"))->fader, QStringLiteral("Voice"));
		auto *label = w.lane(2)->chip(QStringLiteral("track:3"));
		QVERIFY(label);
		QTest::mouseClick(label, Qt::LeftButton);
		auto *rest = w.findChild<QAbstractButton *>("selectionToRest");
		QVERIFY(rest && rest->isEnabled());
		rest->click();
		QVERIFY(b.trackFaders[2].isEmpty());
		QVERIFY(w.lane(-1)->chip(uuid(b, "Mic")));
	}

	void puttingATrackOnAsksWhenItTakesPlacedSources()
	{
		FakeBackend b;
		basic(b);
		b.byName(QStringLiteral("BRB music"))->at = ++b.clock;
		fdr::Window w(&b);
		show(w);
		{
			DialogAnswer no(QStringLiteral("Cancel"));
			QVERIFY(!w.moveSources({QStringLiteral("track:3")}, QStringLiteral("f:Music")));
			QVERIFY2(no.shown, "nothing asked");
			QVERIFY(!no.text.contains(QStringLiteral("BRB music")) && !no.text.contains(QStringLiteral("Everything else")));
			QVERIFY2(no.text.contains(QStringLiteral("Mic")) && no.text.contains(QStringLiteral("Voice")), qPrintable(no.text));
			QVERIFY(b.trackFaders[2].isEmpty());
			QCOMPARE(b.byName(QStringLiteral("Mic"))->fader, QStringLiteral("Voice"));
		}
		{
			DialogAnswer yes(QStringLiteral("Move"));
			QVERIFY(w.moveSources({QStringLiteral("track:3")}, QStringLiteral("f:Music")));
			QVERIFY(yes.shown);
			QCOMPARE(b.trackFaders[2], QStringLiteral("Music"));
			QVERIFY(box(w.lane(2), 3));
		}
		// Taking only sources from Everything else: nothing to ask.
		{
			DialogAnswer none(QStringLiteral("Cancel"));
			b.byName(QStringLiteral("Cam mic"))->tracks = 0x10;
			w.refresh();
			QVERIFY(w.moveSources({QStringLiteral("track:5")}, QStringLiteral("f:Game")));
			QTest::qWait(30);
			QVERIFY(!none.shown);
			QCOMPARE(b.trackFaders[4], QStringLiteral("Game"));
		}
	}

	// A split fader's two sources stay in their slots: no box takes one, so a track one of them is
	// ticked for can't go on a fader (plugin-main.c's place_track; the stand-in does the same).
	void aSplitSourceKeepsItsSlot()
	{
		FakeBackend b;
		basic(b);
		b.add(QStringLiteral("Duet (Twitch)"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music"), QStringLiteral("twitch"));
		b.byName(QStringLiteral("Duet (Twitch)"))->tracks = 0x5;
		b.splitFader = QStringLiteral("Music");
		fdr::Window w(&b);
		show(w);
		QVERIFY(!w.moveSources({QStringLiteral("track:3")}, QStringLiteral("f:Game")));
		QVERIFY(b.trackFaders[2].isEmpty());
		const QString why = w.findChild<QLabel *>(QStringLiteral("feedback"))->text();
		QVERIFY2(why.contains(QStringLiteral("Duet (Twitch)")) && why.contains(QStringLiteral("Untick Track 3")), qPrintable(why));
	}

	// OBS ticks every track for a new source, so boxes overlap (Fable, Astra). The track put on last
	// takes them; taking one out leaves the rest on that fader on their own, not in the older box.
	void overlappingBoxes()
	{
		FakeBackend b;
		b.add(QStringLiteral("Cam A"));
		b.add(QStringLiteral("Cam B"));
		b.byName(QStringLiteral("Cam A"))->tracks = 0x3f;
		b.byName(QStringLiteral("Cam B"))->tracks = 0x3f;
		b.trackFaders[1] = QStringLiteral("Game");
		b.trackAt[1] = 1;
		b.trackFaders[2] = QStringLiteral("Music");
		b.trackAt[2] = 2;
		b.clock = 2;
		fdr::Window w(&b);
		show(w);
		QVERIFY2(box(w.lane(2), 3) && w.lane(2)->chip(uuid(b, "Cam A")), "Cam A isn't in Track 3's box (put on last)");
		QVERIFY(w.moveSources({uuid(b, "Cam A")}, QStringLiteral("x:rest")));
		QVERIFY(w.lane(-1)->chip(uuid(b, "Cam A")));
		QVERIFY2(w.lane(2)->chip(uuid(b, "Cam B")) && !box(w.lane(2), 3), "Cam B isn't on Music on its own");
		QVERIFY2(!box(w.lane(1), 2) || !w.lane(1)->chip(uuid(b, "Cam B")), "Cam B fell into Track 2's box");
		QVERIFY(b.trackFaders[1].isEmpty());
		// Undo puts back exactly what that move changed (the backend's journal).
		QVERIFY(w.undo());
		QVERIFY(box(w.lane(2), 3) && w.lane(2)->chip(uuid(b, "Cam A")) && w.lane(2)->chip(uuid(b, "Cam B")));
		QVERIFY(b.byName(QStringLiteral("Cam B"))->fader.isEmpty());
	}

	// A track whose fader is removed takes nothing: its sources play where they were put.
	void aGoneFadersTrackTakesNothing()
	{
		FakeBackend b;
		basic(b);
		b.trackFaders[2] = QStringLiteral("Gone");
		fdr::Window w(&b);
		show(w);
		QVERIFY(w.lane(0)->chip(uuid(b, "Mic"))); // on Voice, where it was put
	}

	// A platform tag on a source that isn't on the split fader holds nothing: it joins boxes.
	void aLeftoverPlatformTagIsNoSplitSource()
	{
		FakeBackend b;
		basic(b);
		b.byName(QStringLiteral("Mic"))->platform = QStringLiteral("twitch"); // Voice isn't split
		QVERIFY(b.move(QStringLiteral("track:3"), QStringLiteral("f:Music"), nullptr));
		fdr::Window w(&b);
		show(w);
		QVERIFY(w.lane(2)->chip(uuid(b, "Mic")));
	}

	// Undo after breaking a box on a locked fader puts the box back (the journal is restored as it
	// was, past the plan's checks).
	void undoRestoresABoxOnALockedFader()
	{
		FakeBackend b;
		basic(b);
		QVERIFY(b.move(QStringLiteral("track:3"), QStringLiteral("f:Music"), nullptr));
		b.allowance = 2; // Music is locked
		fdr::Window w(&b);
		show(w);
		QVERIFY(w.moveSources({uuid(b, "Spotify")}, QStringLiteral("f:Voice")));
		QVERIFY(b.trackFaders[2].isEmpty());
		QVERIFY(w.undo());
		QCOMPARE(b.trackFaders[2], QStringLiteral("Music"));
		QVERIFY(b.byName(QStringLiteral("Mic"))->fader.isEmpty());
	}

	// Up and Down go by where chips are on screen, through boxes and the loose sources below them.
	void upAndDownThroughBoxes()
	{
		FakeBackend b;
		basic(b);
		b.add(QStringLiteral("Game Capture"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music"));
		b.trackFaders[2] = QStringLiteral("Music");
		fdr::Window w(&b);
		show(w);
		fdr::Chip *inBox = w.lane(2)->chip(uuid(b, "Mic"));
		inBox->setFocus();
		QTest::keyClick(inBox, Qt::Key_Down);
		auto *below = qobject_cast<fdr::Chip *>(QApplication::focusWidget());
		QVERIFY2(below && below->uuid() == uuid(b, "Game Capture"), below ? qPrintable(below->text()) : "focus left the chips");
		QTest::keyClick(below, Qt::Key_Up);
		auto *above = qobject_cast<fdr::Chip *>(QApplication::focusWidget());
		QVERIFY2(above && box(w.lane(2), 3)->isAncestorOf(above), above ? qPrintable(above->text()) : "focus left the chips");
	}

	// A drop runs its move after the drag is over: never a dialog inside the drop.
	void aDropMovesAfterTheDrag()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		emit w.lane(1)->dropRequested(1, {uuid(b, "Cam mic")}, QString());
		QCOMPARE(b.moves, 0);
		QTRY_COMPARE(b.byName(QStringLiteral("Cam mic"))->fader, QStringLiteral("Game"));
	}

	// The question lists at most a handful by name, then how many more.
	void theQuestionIsShort()
	{
		FakeBackend b;
		for (int i = 0; i < 12; i++) {
			b.add(QStringLiteral("Cam %1").arg(i), QStringLiteral("ffmpeg_source"), QStringLiteral("Voice"));
			b.sources.last().tracks = 0x5;
		}
		fdr::Window w(&b);
		show(w);
		DialogAnswer yes(QStringLiteral("Move"));
		QVERIFY(w.moveSources({QStringLiteral("track:3")}, QStringLiteral("f:Music")));
		QVERIFY2(yes.text.contains(QStringLiteral("and 4 more")) && !yes.text.contains(QStringLiteral("Cam 11")), qPrintable(yes.text));
	}

	// A fader renamed by a script (not the window): Undo still puts the source back on it, renamed.
	void undoFollowsAScriptsRename()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(w.moveSources({uuid(b, "Mic")}, QStringLiteral("f:Game")));
		QString error;
		QVERIFY(b.setFaders({QStringLiteral("Dialogue"), QStringLiteral("Game"), QStringLiteral("Music")}, &error));
		w.refresh();
		QVERIFY(w.undo());
		QCOMPARE(b.byName(QStringLiteral("Mic"))->fader, QStringLiteral("Dialogue"));
	}

	// Undo never puts a source back onto a fader split since (Fable): that move is forgotten.
	void splittingAFaderForgetsMovesOntoIt()
	{
		FakeBackend b;
		basic(b);
		b.add(QStringLiteral("Duet"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music"));
		b.add(QStringLiteral("Band"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music"));
		fdr::Window w(&b);
		show(w);
		QVERIFY(w.moveSources({uuid(b, "Band")}, QStringLiteral("f:Voice")));
		QString error;
		QVERIFY(b.setSplit(QStringLiteral("Music"), true, &error));
		w.refresh();
		QVERIFY(!w.undo());
		QCOMPARE(b.byName(QStringLiteral("Band"))->fader, QStringLiteral("Voice"));
	}

	void everythingElseNeverPrompts()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(w.moveSources({uuid(b, "Mic")}, QStringLiteral("x:rest")));
		DialogAnswer no(QStringLiteral("Cancel"));
		QVERIFY(w.moveSources({QStringLiteral("track:3")}, QStringLiteral("f:Music")));
		QVERIFY(!no.shown);
		QVERIFY(box(w.lane(2), 3)->isAncestorOf(w.lane(2)->chip(uuid(b, "Mic"))));
	}

	void takingPartOfAnotherTrackDissolvesIt()
	{
		FakeBackend b;
		basic(b);
		b.byName(QStringLiteral("Spotify"))->tracks |= 2;
		QVERIFY(b.move(QStringLiteral("track:3"), QStringLiteral("f:Music"), nullptr));
		fdr::Window w(&b);
		show(w);
		DialogAnswer yes(QStringLiteral("Move"));
		QVERIFY(w.moveSources({QStringLiteral("track:2")}, QStringLiteral("f:Game")));
		QVERIFY(yes.shown);
		QVERIFY(!box(w.lane(2), 3) && !w.lane(2)->chip(QStringLiteral("track:3")));
		QVERIFY(w.lane(2)->chip(uuid(b, "Mic")) && w.lane(2)->chip(uuid(b, "BRB music")));
		QVERIFY(box(w.lane(1), 2)->isAncestorOf(w.lane(1)->chip(uuid(b, "Spotify"))));
		QVERIFY(w.undo());
		QVERIFY(!box(w.lane(1), 2));
		QVERIFY(box(w.lane(2), 3)->isAncestorOf(w.lane(2)->chip(uuid(b, "Spotify"))));
		QVERIFY(b.byName(QStringLiteral("Mic"))->fader.isEmpty());
	}

	void aDeferredDropCannotRecreateABrokenBox()
	{
		FakeBackend b;
		basic(b);
		b.trackFaders[2] = QStringLiteral("Music");
		fdr::Window w(&b);
		show(w);
		DialogAnswer yes(QStringLiteral("Move"));
		emit w.lane(1)->dropRequested(1, {QStringLiteral("track:3")}, QString());
		QVERIFY(b.move(uuid(b, "Mic"), QStringLiteral("x:rest"), nullptr));
		w.refresh();
		QTest::qWait(50);
		QVERIFY(!yes.shown && b.trackFaders[2].isEmpty());
		QVERIFY(w.lane(-1)->chip(uuid(b, "Mic")));
	}

	void changedMembershipDuringConfirmationCancelsMove()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QTimer::singleShot(0, &w, [&] { b.byName(QStringLiteral("Mic"))->tracks = 1; });
		DialogAnswer yes(QStringLiteral("Move"));
		QVERIFY(!w.moveSources({QStringLiteral("track:3")}, QStringLiteral("f:Music")));
		QVERIFY(yes.shown && !b.moves && b.trackFaders[2].isEmpty());
	}

	void overlappingTracksCannotBePlacedTogether()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		DialogAnswer yes(QStringLiteral("Move"));
		QVERIFY(!w.moveSources({QStringLiteral("track:1"), QStringLiteral("track:3")}, QStringLiteral("f:Game")));
		QVERIFY(!yes.shown && !b.moves);
		QVERIFY(w.findChild<QLabel *>(QStringLiteral("feedback"))->text().contains(QStringLiteral("share")));
	}

	// Unticking "Two sources" moves only the split's chosen YouTube source, as the plugin does; a
	// duplicate keeps its place and tag (a leftover, holding nothing).
	void splitOffMovesOnlyItsChosenSources()
	{
		FakeBackend b;
		b.add(QStringLiteral("Tw"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music"), QStringLiteral("twitch"));
		b.add(QStringLiteral("Yt"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music"), QStringLiteral("youtube"));
		b.add(QStringLiteral("Yt copy"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music"), QStringLiteral("youtube"));
		b.splitFader = QStringLiteral("Music");
		QString error;
		QVERIFY(b.setSplit(QStringLiteral("Music"), false, &error));
		QCOMPARE(b.byName(QStringLiteral("Tw"))->fader, QStringLiteral("Music"));
		QVERIFY(b.byName(QStringLiteral("Tw"))->platform.isEmpty());
		QVERIFY(b.byName(QStringLiteral("Yt"))->fader.isEmpty());
		QCOMPARE(b.byName(QStringLiteral("Yt copy"))->fader, QStringLiteral("Music"));
		QCOMPARE(b.byName(QStringLiteral("Yt copy"))->platform, QStringLiteral("youtube"));
	}

	void thereIsNoNew()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		for (fdr::Chip *c : w.findChildren<fdr::Chip *>())
			QVERIFY2(!c->accessibleName().contains(QStringLiteral("NEW")), qPrintable(c->accessibleName()));
		QVERIFY2(!w.lane(-1)->headerText().contains(QStringLiteral("NEW")), qPrintable(w.lane(-1)->headerText()));
		for (QWidget *x : w.findChildren<QWidget *>(QStringLiteral("bannerReview")))
			QVERIFY2(x->isHidden(), "a Review button");
		QAbstractItemModel *m = w.sourcesPalette()->view()->model();
		for (int r = 0; r < m->rowCount(); r++)
			QVERIFY2(!m->index(r, 0).data().toString().contains(QStringLiteral("NEW")) && !m->index(r, 1).data().toString().contains(QStringLiteral("NEW")),
				 qPrintable(m->index(r, 0).data().toString() + QStringLiteral(" | ") + m->index(r, 1).data().toString()));
		QComboBox *showBox = w.sourcesPalette()->findChild<QComboBox *>(QStringLiteral("show"));
		for (int i = 0; i < showBox->count(); i++)
			QVERIFY2(!showBox->itemText(i).startsWith(QStringLiteral("New")), qPrintable(showBox->itemText(i)));
		for (QAction *a : w.moveMenu({uuid(b, "Spotify")})->actions())
			QVERIFY2(!a->text().contains(QStringLiteral("Keep")), qPrintable(a->text()));
	}
};

QTEST_MAIN(TrackBoxTest)
#include "track-box-test.moc"
