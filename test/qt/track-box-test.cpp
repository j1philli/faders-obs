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

#include "fake-backend.hpp"
#include "ui/chip.hpp"
#include "ui/lane.hpp"
#include "ui/palette.hpp"
#include "ui/window.hpp"

using fdr::test::FakeBackend;

// Answers the next modal dialog as a person would: notes its text, clicks the button named.
class DialogAnswer : public QObject {
	Q_OBJECT
public:
	QString text;
	bool shown = false;
	explicit DialogAnswer(const QString &button) : button_(button) { QTimer::singleShot(0, this, &DialogAnswer::answer); }
private slots:
	void answer()
	{
		QWidget *w = QApplication::activeModalWidget();
		if (!w) {
			if (++tries_ < 50)
				QTimer::singleShot(10, this, &DialogAnswer::answer);
			return;
		}
		shown = true;
		for (QLabel *l : w->findChildren<QLabel *>())
			text += l->text() + QLatin1Char('\n');
		for (QAbstractButton *b : w->findChildren<QAbstractButton *>())
			if (b->text().remove(QLatin1Char('&')) == button_) {
				b->click();
				return;
			}
		if (auto *d = qobject_cast<QDialog *>(w))
			d->reject();
	}

private:
	QString button_;
	int tries_ = 0;
};

class TrackBoxTest : public QObject {
	Q_OBJECT

	// Track 3: Mic (placed on Voice), Spotify (never placed), BRB music (placed in Everything
	// else). Cam mic: Track 1 only.
	static void basic(FakeBackend &b)
	{
		b.add(QStringLiteral("Mic"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("Voice"));
		b.add(QStringLiteral("Spotify"), QStringLiteral("ffmpeg_source"));
		b.add(QStringLiteral("BRB music"), QStringLiteral("ffmpeg_source"), QString(), true);
		b.add(QStringLiteral("Cam mic"), QStringLiteral("ffmpeg_source"));
		b.byName(QStringLiteral("Mic"))->tracks = 0x5;
		b.byName(QStringLiteral("Spotify"))->tracks = 0x4;
		b.byName(QStringLiteral("BRB music"))->tracks = 0x4;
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
		// Mic is placed on Voice, but the whole track is on Music.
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
		b.trackFaders[2] = QStringLiteral("Music");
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
		// Undo: the box is back, and so is what each source had underneath.
		QVERIFY(w.undo());
		QVERIFY(box(w.lane(2), 3));
		QCOMPARE(b.trackFaders[2], QStringLiteral("Music"));
		QCOMPARE(b.byName(QStringLiteral("Mic"))->fader, QStringLiteral("Voice"));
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

	void puttingATrackOnAsksWhenItTakesPlacedSources()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		{
			DialogAnswer no(QStringLiteral("Cancel"));
			QVERIFY(!w.moveSources({QStringLiteral("track:3")}, QStringLiteral("f:Music")));
			QVERIFY2(no.shown, "nothing asked");
			QVERIFY2(no.text.contains(QStringLiteral("Mic")) && no.text.contains(QStringLiteral("Voice")), qPrintable(no.text));
			QVERIFY(b.trackFaders[2].isEmpty());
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
