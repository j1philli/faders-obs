/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Tools → Faders' lanes (src/ui/), against a stand-in plugin (fake-backend.hpp) that checks moves
// with the plugin's own rules. Nothing is placed for the streamer: a source plays in Everything
// else until it's moved. What the window shows always adds up to every audio source.
#include <QtTest/QtTest>
#include <QAbstractButton>
#include <QAction>
#include <QComboBox>
#include <QCheckBox>
#include <QPointer>
#include <QPushButton>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>

#include "fake-backend.hpp"
#include "ui/chip.hpp"
#include "ui/lane.hpp"
#include "ui/palette.hpp"
#include "ui/window.hpp"

using fdr::test::FakeBackend;

class LanesTest : public QObject {
	Q_OBJECT

	// Voice: Mic. Game: Game Capture, Capture card. Music: none. 5 in Everything else.
	static void basic(FakeBackend &b)
	{
		b.add(QStringLiteral("Mic"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("Voice"));
		b.add(QStringLiteral("Game Capture"), QStringLiteral("ffmpeg_source"), QStringLiteral("Game"));
		b.add(QStringLiteral("Capture card · HDMI"), QStringLiteral("ffmpeg_source"), QStringLiteral("Game"));
		b.add(QStringLiteral("Alert Box"), QStringLiteral("browser_source"));
		b.add(QStringLiteral("Intro video"), QStringLiteral("ffmpeg_source"));
		b.add(QStringLiteral("Wave Link Stream"), QStringLiteral("coreaudio_input_capture"));
		b.add(QStringLiteral("Spotify"), QStringLiteral("ffmpeg_source"));
		b.add(QStringLiteral("Raid alert"), QStringLiteral("browser_source"));
	}

	static QAction *action(QMenu *m, const QString &startsWith)
	{
		// Raw texts: a name's & must be doubled, or Qt would eat it as a shortcut marker.
		for (QAction *a : m->actions())
			if (a->text().startsWith(startsWith))
				return a;
		return nullptr;
	}
	static QStringList texts(QMenu *m)
	{
		QStringList t;
		for (QAction *a : m->actions())
			if (!a->isSeparator())
				t << a->text();
		return t;
	}

private slots:
	// ── The model, as lanes ────────────────────────────────────────────────────────────
	void countsAddUp()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		QCOMPARE(w.lane(0)->count(), 1);
		QCOMPARE(w.lane(1)->count(), 2);
		QCOMPARE(w.lane(2)->count(), 0);
		QCOMPARE(w.lane(-1)->count(), 5);
		int total = 0;
		for (int i = -1; i < 3; i++)
			total += w.lane(i)->count();
		QCOMPARE(total, b.sources.size());
		QVERIFY(w.lane(0)->headerText().contains(QStringLiteral("Voice")));
		QVERIFY(w.lane(1)->headerText().contains(QStringLiteral("2 sources")));
		QVERIFY(w.lane(-1)->headerText().contains(QStringLiteral("Everything else")));
	}

	void everythingElseStartsCollapsedWithItsCounts()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		QVERIFY(!w.lane(-1)->expanded());
		QVERIFY(w.lane(0)->expanded());
		// c-refined-1: Everything else, collapsed, gives its count and what else plays there.
		QVERIFY2(w.lane(-1)->headerText().contains(QStringLiteral("5 sources · plus transition sounds")), qPrintable(w.lane(-1)->headerText()));
		// c-refined-4: a collapsed fader lists its first sources by name, with the real count.
		w.lane(1)->setExpanded(false);
		QVERIFY2(w.lane(1)->headerText().contains(QStringLiteral("2 sources: Capture card · HDMI, Game Capture")), qPrintable(w.lane(1)->headerText()));
		w.lane(-1)->setExpanded(true);
		QCOMPARE(w.lane(-1)->chipCount(), 5);
	}

	// ── Show all N / Show fewer ────────────────────────────────────────────────────────
	void showAllExpandsInPlace()
	{
		FakeBackend b;
		for (int i = 0; i < 12; i++)
			b.add(QStringLiteral("Game %1").arg(i + 1), QStringLiteral("ffmpeg_source"), QStringLiteral("Game"));
		fdr::Window w(&b);
		fdr::Lane *game = w.lane(1);
		QCOMPARE(game->count(), 12);
		QVERIFY(game->chipCount() < 12);
		QAbstractButton *all = game->showAllButton();
		QVERIFY(all && all->isVisibleTo(game));
		QCOMPARE(all->text(), QStringLiteral("Show all 12"));
		all->click();
		QCOMPARE(game->chipCount(), 12);
		QCOMPARE(all->text(), QStringLiteral("Show fewer"));
		all->click();
		QVERIFY(game->chipCount() < 12);
		QVERIFY(game->headerText().contains(QStringLiteral("12 sources"))); // always the real count
	}

	void noShowAllWhenEverythingFits()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		QVERIFY(!w.lane(1)->showAllButton() || !w.lane(1)->showAllButton()->isVisibleTo(w.lane(1)));
	}

	// ── A lane with more than 20 sources gets its own filter ────────────────────────────
	void filterPastTwenty()
	{
		FakeBackend b;
		for (int i = 0; i < 84; i++)
			b.add(i % 20 == 0 ? QStringLiteral("Webcam %1").arg(i) : QStringLiteral("Thing %1").arg(i), QStringLiteral("ffmpeg_source"));
		for (int i = 0; i < 20; i++)
			b.add(QStringLiteral("Voice %1").arg(i), QStringLiteral("ffmpeg_source"), QStringLiteral("Voice"));
		fdr::Window w(&b);
		QVERIFY(!w.lane(0)->filterField()); // 20: no filter
		fdr::Lane *rest = w.lane(-1);
		rest->setExpanded(true);
		QLineEdit *filter = rest->filterField();
		QVERIFY(filter);
		QTest::keyClicks(filter, QStringLiteral("cam"));
		QCOMPARE(rest->chipCount(), 5);
		QLabel *matches = rest->findChild<QLabel *>(QStringLiteral("filterCount"));
		QVERIFY(matches);
		QCOMPARE(matches->text(), QStringLiteral("5 of 84"));
		QVERIFY(rest->headerText().contains(QStringLiteral("84 sources")));
		filter->clear();
		QVERIFY(rest->chipCount() > 5);
	}

	// ── Move to… ───────────────────────────────────────────────────────────────────────
	void moveToListsFadersByNumber()
	{
		FakeBackend b;
		basic(b);
		b.faders << QStringLiteral("Effects");
		fdr::Window w(&b);
		const QString mic = b.byName(QStringLiteral("Mic"))->uuid;
		QMenu *m = w.moveMenu({mic});
		QVERIFY(m);
		const QStringList t = texts(m);
		QVERIFY2(t.size() >= 5, qPrintable(t.join(" | ")));
		QVERIFY(t[0].startsWith(QStringLiteral("Move Mic to")));
		QVERIFY(action(m, QStringLiteral("1  Voice")));
		QVERIFY(!action(m, QStringLiteral("1  Voice"))->isEnabled()); // it's there
		QVERIFY(action(m, QStringLiteral("2  Game")));
		QVERIFY(action(m, QStringLiteral("2  Game"))->text().endsWith(QStringLiteral("\t2"))); // with its count
		QVERIFY(action(m, QStringLiteral("1  Voice"))->text().endsWith(QStringLiteral("\t1")));
		QVERIFY(action(m, QStringLiteral("0  Everything else"))->text().endsWith(QStringLiteral("\t5")));
		// Nothing is highlighted for the streamer: no default action.
		QVERIFY(!m->defaultAction());
		action(m, QStringLiteral("3  Music"))->trigger();
		QCOMPARE(b.byName(QStringLiteral("Mic"))->fader, QStringLiteral("Music"));
		QTRY_COMPARE(w.lane(2)->count(), 1);
		QCOMPARE(w.lane(0)->count(), 0);
	}

	void everythingElseIsOnePlace()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		const QString spotify = b.byName(QStringLiteral("Spotify"))->uuid;
		QMenu *m = w.moveMenu({spotify});
		QAction *rest = action(m, QStringLiteral("0  Everything else"));
		QVERIFY2(rest && !rest->isEnabled() && rest->text().contains(QStringLiteral("(it's here)")), rest ? qPrintable(rest->text()) : "no Everything else entry");
		QVERIFY(!action(m, QStringLiteral("0  Keep")));
	}

	void ampersandsShowInMenus()
	{
		FakeBackend b;
		b.faders = {QStringLiteral("Q&A"), QStringLiteral("Game")};
		b.add(QStringLiteral("Mic & chat"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("Game"));
		fdr::Window w(&b);
		QMenu *m = w.moveMenu({b.byName(QStringLiteral("Mic & chat"))->uuid});
		QVERIFY(action(m, QStringLiteral("Move Mic && chat to")));
		QVERIFY(action(m, QStringLiteral("1  Q&&A")));
		QVERIFY(action(w.lane(0)->laneMenu(), QStringLiteral("Remove Q&&A")));
	}

	// ── Locked lanes (past the plan) ────────────────────────────────────────────────────
	void lockedLanesAreGroupedAndRefuse()
	{
		FakeBackend b;
		basic(b);
		b.allowance = 3;
		b.plan = QStringLiteral("free");
		b.faders << QStringLiteral("Discord") << QStringLiteral("Effects");
		b.add(QStringLiteral("Discord call"), QStringLiteral("ffmpeg_source"), QStringLiteral("Discord"));
		fdr::Window w(&b);
		QWidget *locked = w.findChild<QWidget *>(QStringLiteral("lockedGroup"));
		QVERIFY(locked && locked->isVisibleTo(&w));
		QLabel *title = locked->findChild<QLabel *>(QStringLiteral("lockedTitle"));
		QVERIFY(title);
		QVERIFY2(title->text().contains(QStringLiteral("Faders 4–5")), qPrintable(title->text()));
		QLabel *why = locked->findChild<QLabel *>(QStringLiteral("lockedWhy"));
		QVERIFY(why && why->text() == QStringLiteral("Locked · Pro plan")); // c-refined-1's row
		QLabel *note = locked->findChild<QLabel *>(QStringLiteral("lockedNote"));
		QVERIFY(note && note->text().contains(QStringLiteral("Everything else"))); // where their audio is, inside
		QVERIFY(locked->accessibleName().contains(QStringLiteral("Everything else")));
		// The source saved on a locked fader stays listed under it, and says why.
		QCOMPARE(w.lane(3)->count(), 1);
		QVERIFY(w.lane(3)->isLocked());
		// Move to… shows locked faders disabled, with the plan that unlocks them.
		QMenu *m = w.moveMenu({b.byName(QStringLiteral("Mic"))->uuid});
		QAction *discord = action(m, QStringLiteral("4  Discord"));
		QVERIFY(discord);
		QVERIFY(!discord->isEnabled());
		QVERIFY(discord->text().contains(QStringLiteral("Pro")));
		// A move there anyway (a drop, a script) is refused, and the window says why.
		QString error;
		QVERIFY(!w.moveSources({b.byName(QStringLiteral("Mic"))->uuid}, QStringLiteral("f:Discord")));
		QLabel *feedback = w.findChild<QLabel *>(QStringLiteral("feedback"));
		QVERIFY(feedback && feedback->isVisibleTo(&w));
		QVERIFY2(feedback->text().contains(QStringLiteral("isn't in your plan")), qPrintable(feedback->text()));
		QCOMPARE(b.byName(QStringLiteral("Mic"))->fader, QStringLiteral("Voice"));
	}

	// ── Rename (F2) ────────────────────────────────────────────────────────────────────
	void renameInPlace()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
		fdr::Lane *voice = w.lane(0);
		voice->header()->setFocus();
		QTest::keyClick(voice->header(), Qt::Key_F2);
		QLineEdit *edit = voice->renameField();
		QVERIFY(edit && edit->isVisible());
		QCOMPARE(edit->text(), QStringLiteral("Voice"));
		edit->selectAll();
		QTest::keyClicks(edit, QStringLiteral("Mic & chat"));
		QTest::keyClick(edit, Qt::Key_Return);
		QTRY_COMPARE(b.faders[0], QStringLiteral("Mic & chat"));
		QCOMPARE(b.byName(QStringLiteral("Mic"))->fader, QStringLiteral("Mic & chat")); // its sources follow
		QTRY_VERIFY(w.lane(0)->headerText().contains(QStringLiteral("Mic & chat")));
	}

	void renameEscCancels()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
		w.lane(0)->startRename();
		QLineEdit *edit = w.lane(0)->renameField();
		edit->selectAll();
		QTest::keyClicks(edit, QStringLiteral("Nope"));
		QTest::keyClick(edit, Qt::Key_Escape);
		QCOMPARE(b.faders[0], QStringLiteral("Voice"));
		QVERIFY(!edit->isVisible());
	}

	void renameRules_data()
	{
		QTest::addColumn<QString>("name");
		QTest::addColumn<QString>("why");
		QTest::newRow("taken") << QStringLiteral("game") << QStringLiteral("already");
		QTest::newRow("reserved") << QStringLiteral("Everything else") << QStringLiteral("Everything else");
		QTest::newRow("too long") << QStringLiteral("abcdefghijklmnopqrstuvwxy") << QStringLiteral("24");
		QTest::newRow("emoji counts double") << QStringLiteral("abcdefghijklmnopqrstuvw😀") << QStringLiteral("24");
		QTest::newRow("empty") << QStringLiteral("   ") << QStringLiteral("name");
	}
	void renameRules()
	{
		QFETCH(QString, name);
		QFETCH(QString, why);
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
		w.lane(0)->startRename();
		QLineEdit *edit = w.lane(0)->renameField();
		edit->setText(name);
		QTest::keyClick(edit, Qt::Key_Return);
		QCOMPARE(b.faders[0], QStringLiteral("Voice"));
		QLabel *problem = w.lane(0)->findChild<QLabel *>(QStringLiteral("renameProblem"));
		QVERIFY(problem && problem->isVisibleTo(w.lane(0)));
		QVERIFY2(problem->text().contains(why, Qt::CaseInsensitive), qPrintable(problem->text()));
		QVERIFY(edit->isVisible()); // still editing
	}

	// ── The split fader: two chip slots ─────────────────────────────────────────────────
	void splitLaneHasTwoSlots()
	{
		FakeBackend b;
		basic(b);
		b.add(QStringLiteral("Music (Twitch)"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music"), QStringLiteral("twitch"));
		b.add(QStringLiteral("Music (YouTube)"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music"), QStringLiteral("youtube"));
		b.splitFader = QStringLiteral("Music");
		b.youtubeTrack = 3;
		fdr::Window w(&b);
		fdr::Lane *music = w.lane(2);
		QVERIFY(music->isSplit());
		QWidget *tw = music->slotFor(QStringLiteral("twitch"));
		QWidget *yt = music->slotFor(QStringLiteral("youtube"));
		QVERIFY(tw && yt);
		QVERIFY(tw->findChild<fdr::Chip *>());
		QCOMPARE(tw->findChild<fdr::Chip *>()->text(), QStringLiteral("Music (Twitch)"));
		QCOMPARE(yt->findChild<fdr::Chip *>()->text(), QStringLiteral("Music (YouTube)"));
		QVERIFY(music->headerText().contains(QStringLiteral("Twitch and YouTube")));
		QCOMPARE(tw->findChildren<QLabel *>().first()->text(), QStringLiteral("Twitch"));
		QCOMPARE(yt->findChildren<QLabel *>().first()->text(), QStringLiteral("YouTube"));
		QComboBox *track = music->findChild<QComboBox *>(QStringLiteral("youtubeTrack"));
		QVERIFY(track);
		QCOMPARE(track->currentData().toInt(), 3);
		track->setCurrentIndex(track->findData(4));
		QCOMPARE(b.youtubeTrack, 4);
	}

	void splitMoveOffersPlatformsAndRefusesPlainMoves()
	{
		FakeBackend b;
		basic(b);
		b.splitFader = QStringLiteral("Music");
		fdr::Window w(&b);
		QVERIFY(w.lane(2)->slotFor(QStringLiteral("twitch")));
		QVERIFY(!w.lane(2)->slotFor(QStringLiteral("twitch"))->findChild<fdr::Chip *>()); // empty slot
		const QString spotify = b.byName(QStringLiteral("Spotify"))->uuid;
		QMenu *m = w.moveMenu({spotify});
		QVERIFY2(action(m, QStringLiteral("3  Music · Twitch")), qPrintable(texts(m).join(" | ")));
		QVERIFY(action(m, QStringLiteral("3  Music · YouTube")));
		action(m, QStringLiteral("3  Music · YouTube"))->trigger();
		QCOMPARE(b.byName(QStringLiteral("Spotify"))->platform, QStringLiteral("youtube"));
		QTRY_VERIFY(w.lane(2)->slotFor(QStringLiteral("youtube"))->findChild<fdr::Chip *>());
		// A plain move onto the split fader is refused, with the reason.
		QVERIFY(!w.moveSources({b.byName(QStringLiteral("Raid alert"))->uuid}, QStringLiteral("f:Music")));
		QLabel *feedback = w.findChild<QLabel *>(QStringLiteral("feedback"));
		QVERIFY(feedback->text().contains(QStringLiteral("one Twitch source and one YouTube source")));
	}

	void splitIsOfferedOnlyWhereAllowed()
	{
		FakeBackend b;
		basic(b);
		b.plan = QStringLiteral("free");
		b.allowance = 3;
		fdr::Window w(&b);
		QMenu *menu = w.lane(2)->laneMenu();
		QAction *split = action(menu, QStringLiteral("Two sources: one per platform"));
		QVERIFY(split);
		// On Free it's an upgrade offer (split-upgrade-test.cpp), not a box to tick.
		QVERIFY(!split->isCheckable());
		QVERIFY(split->text().contains(QStringLiteral("Upgrade to Pro")));
	}

	// ── Settings: apply as you go ──────────────────────────────────────────────────────
	void settingsApplyImmediately()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		QCheckBox *only = w.findChild<QCheckBox *>(QStringLiteral("onlyLive"));
		QVERIFY(only);
		QVERIFY(only->isChecked());
		only->click();
		QCOMPARE(b.onlyLive, false);
		QCheckBox *on = w.findChild<QCheckBox *>(QStringLiteral("enabled"));
		QVERIFY(on);
		on->click();
		QCOMPARE(b.enabled, false);
		QLineEdit *key = w.findChild<QLineEdit *>(QStringLiteral("key"));
		QVERIFY(key);
		QCOMPARE(key->echoMode(), QLineEdit::Password);
		key->setText(QStringLiteral("fdr_new_key"));
		emit key->editingFinished();
		QCOMPARE(b.key, QStringLiteral("fdr_new_key"));
	}

	void clearKeepsFaderAndUndoesAllItsContentsTogether()
	{
		FakeBackend b;
		basic(b);
		b.sources[0].tracks = 4; // Mic joins the track on Game from Voice.
		QVERIFY(b.move(QStringLiteral("track:3"), QStringLiteral("f:Game"), nullptr));
		b.trackFaders[4] = QStringLiteral("Game"); // empty track
		for (int i = 0; i < 22; ++i)
			b.add(QString::number(i), QStringLiteral("ffmpeg_source"), QStringLiteral("Game"));
		const auto names = b.faders;
		fdr::Window w(&b);
		auto *game = w.lane(1);
		QVERIFY(game->filterField());
		game->filterField()->setText(QStringLiteral("Capture"));
		auto *clear = action(game->laneMenu(), QStringLiteral("Clear Game"));
		QVERIFY(clear && clear->isEnabled());
		clear->trigger();
		QCOMPARE(b.faders, names);
		QCOMPARE(game->count(), 0);
		QCOMPARE(w.lane(-1)->count(), b.sources.size());
		QVERIFY(b.trackFaders[2].isEmpty() && b.trackFaders[4].isEmpty());
		QVERIFY(w.findChild<QLabel *>(QStringLiteral("lastMove"))->text().contains(QStringLiteral("Cleared Game")));
		clear = action(game->laneMenu(), QStringLiteral("Clear Game"));
		QVERIFY(clear && !clear->isEnabled());
		QVERIFY(!action(w.lane(-1)->laneMenu(), QStringLiteral("Clear")));
		QVERIFY(w.undo());
		QCOMPARE(game->count(), 25);
		QVERIFY(b.sources[0].fader.isEmpty());
		QCOMPARE(b.trackFaders[2], QStringLiteral("Game"));
		QCOMPARE(b.trackFaders[4], QStringLiteral("Game"));
		QVERIFY(!w.undo());
	}

	void clearSplitKeepsBothSlotsAndOtherFaders()
	{
		FakeBackend b;
		basic(b);
		b.splitFader = QStringLiteral("Game");
		b.youtubeTrack = 3;
		b.sources[1].platform = QStringLiteral("twitch");
		b.sources[2].platform = QStringLiteral("youtube");
		fdr::Window w(&b);
		auto *clear = action(w.lane(1)->laneMenu(), QStringLiteral("Clear Game"));
		QVERIFY(clear && clear->isEnabled());
		clear->trigger();
		QCOMPARE(w.lane(1)->count(), 0);
		QCOMPARE(w.lane(0)->count(), 1);
		QCOMPARE(b.splitFader, QStringLiteral("Game"));
		QCOMPARE(b.youtubeTrack, 3);
		QVERIFY(b.sources[1].platform.isEmpty() && b.sources[2].platform.isEmpty());
		QVERIFY(w.undo());
		QCOMPARE(b.sources[1].platform, QStringLiteral("twitch"));
		QCOMPARE(b.sources[2].platform, QStringLiteral("youtube"));
	}

	void clearEmptyTrackOnLockedFader()
	{
		FakeBackend b;
		b.allowance = 2;
		b.trackFaders[5] = QStringLiteral("Music");
		fdr::Window w(&b);
		auto *clear = action(w.lane(2)->laneMenu(), QStringLiteral("Clear Music"));
		QVERIFY(clear && clear->isEnabled());
		clear->trigger();
		QVERIFY(b.trackFaders[5].isEmpty());
		QVERIFY(w.undo());
		QCOMPARE(b.trackFaders[5], QStringLiteral("Music"));
	}

	void addAndRemoveFaders()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		QAbstractButton *add = w.findChild<QAbstractButton *>(QStringLiteral("addFader"));
		QVERIFY(add);
		add->click();
		QTRY_COMPARE(b.faders.size(), 4);
		QTRY_VERIFY(w.lane(3));
		QMenu *menu = w.lane(1)->laneMenu();
		QAction *remove = action(menu, QStringLiteral("Remove"));
		QVERIFY(remove);
		remove->trigger();
		QTRY_COMPARE(b.faders.size(), 3);
		QVERIFY(!b.faders.contains(QStringLiteral("Game")));
	}

	// ── The window follows the plugin ──────────────────────────────────────────────────
	// ── The Sources palette beside the lanes (c-refined-1) ───────────────────────────────
	void paletteListsEverySourceWithItsFader()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		fdr::SourcesPalette *p = w.sourcesPalette();
		QVERIFY(p && p->isVisibleTo(&w));
		QCOMPARE(p->visibleRows(), 8);
		QCOMPARE(p->faderText(b.byName(QStringLiteral("Mic"))->uuid), QStringLiteral("1 Voice"));
		QCOMPARE(p->faderText(b.byName(QStringLiteral("Alert Box"))->uuid), QStringLiteral("Everything else"));
		QCOMPARE(p->faderText(b.byName(QStringLiteral("Spotify"))->uuid), QStringLiteral("Everything else"));
		// Show: every filter has a count; they add up.
		QComboBox *showBox = p->findChild<QComboBox *>(QStringLiteral("show"));
		QVERIFY(showBox);
		QStringList items;
		for (int i = 0; i < showBox->count(); i++)
			if (!showBox->itemText(i).isEmpty()) // the separator
				items << showBox->itemText(i);
		QCOMPARE(items, (QStringList{QStringLiteral("Sources (8)"), QStringLiteral("Tracks"), QStringLiteral("All"), QStringLiteral("On faders (3)"),
					     QStringLiteral("Everything else (5)")}));
		showBox->setCurrentIndex(showBox->findText(QStringLiteral("Everything else (5)")));
		QCOMPARE(p->visibleRows(), 5);
	}

	void paletteSearchMatchesNamesAndScenes()
	{
		FakeBackend b;
		basic(b);
		b.byName(QStringLiteral("Raid alert"))->scenes = {QStringLiteral("Alerts"), QStringLiteral("BRB")};
		fdr::Window w(&b);
		QLineEdit *search = w.sourcesPalette()->findChild<QLineEdit *>(QStringLiteral("search"));
		QVERIFY(search);
		QTest::keyClicks(search, QStringLiteral("capt"));
		QCOMPARE(w.sourcesPalette()->visibleRows(), 2);
		search->clear();
		QTest::keyClicks(search, QStringLiteral("brb"));
		QCOMPARE(w.sourcesPalette()->visibleRows(), 1); // Raid alert is in BRB
		// Right-click there is Move to…, the same menu.
		w.sourcesPalette()->select({b.byName(QStringLiteral("Raid alert"))->uuid});
		QCOMPARE(w.sourcesPalette()->selectedUuids(), QStringList{b.byName(QStringLiteral("Raid alert"))->uuid});
	}

	// ── Review fixes ───────────────────────────────────────────────────────────────────
	void undoKnowsAFaderCalledRest()
	{
		FakeBackend b;
		b.faders = {QStringLiteral("rest"), QStringLiteral("x")};
		b.add(QStringLiteral("Mic"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("rest"));
		fdr::Window w(&b);
		QVERIFY(w.moveSources({b.byName(QStringLiteral("Mic"))->uuid}, QStringLiteral("f:x")));
		QVERIFY(w.undo());
		QCOMPARE(b.byName(QStringLiteral("Mic"))->fader, QStringLiteral("rest")); // its fader, not Everything else
	}

	void aFilterInUseSurvivesTheLaneShrinking()
	{
		FakeBackend b;
		for (int i = 0; i < 21; i++)
			b.add(QStringLiteral("Cam %1").arg(i), QStringLiteral("ffmpeg_source"));
		fdr::Window w(&b);
		w.lane(-1)->setExpanded(true);
		QLineEdit *filter = w.lane(-1)->filterField();
		QVERIFY(filter);
		filter->setText(QStringLiteral("Cam 1"));
		QVERIFY(w.moveSources({b.byName(QStringLiteral("Cam 1"))->uuid}, QStringLiteral("f:Voice")));
		QCOMPARE(w.lane(-1)->count(), 20);
		QCOMPARE(filter->text(), QStringLiteral("Cam 1"));
		QVERIFY(filter->isVisibleTo(w.lane(-1)));
	}

	void renameEndsWhenYouClickAway()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
		w.lane(1)->startRename();
		QLineEdit *edit = w.lane(1)->renameField();
		edit->setText(QStringLiteral("Games"));
		w.lane(0)->header()->setFocus(); // click away
		QTRY_VERIFY(!edit->isVisible());
		QTRY_COMPARE(b.faders[1], QStringLiteral("Games")); // a good name is kept
		w.lane(1)->startRename();
		edit->setText(QStringLiteral("voice")); // taken
		w.lane(0)->header()->setFocus();
		QTRY_VERIFY(!edit->isVisible());
		QCOMPARE(b.faders[1], QStringLiteral("Games")); // a bad one is dropped
	}

	void settingsStayWhereYouPutThem()
	{
		FakeBackend b;
		b.key.clear();
		fdr::Window w(&b);
		QWidget *body = w.findChild<QCheckBox *>(QStringLiteral("onlyLive"))->parentWidget();
		QVERIFY(body->isVisibleTo(&w)); // no key: open
		body->hide(); // the streamer closes it
		b.notify();
		QTest::qWait(60);
		QVERIFY(!body->isVisibleTo(&w));
	}

	void aLockedSplitShowsEverythingSavedOnIt()
	{
		FakeBackend b;
		b.faders << QStringLiteral("Music2");
		b.add(QStringLiteral("Tw"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music2"), QStringLiteral("twitch"));
		b.add(QStringLiteral("Yt"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music2"), QStringLiteral("youtube"));
		b.add(QStringLiteral("Yt copy"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music2"), QStringLiteral("youtube"));
		b.splitFader = QStringLiteral("Music2");
		b.allowance = 3; // Music2 is the 4th: locked
		fdr::Window w(&b);
		int shown = 0;
		for (const auto &s : b.sources)
			for (int i = -1; i < b.faders.size(); i++)
				shown += w.lane(i) && w.lane(i)->chip(s.uuid) ? 1 : 0;
		QCOMPARE(shown, b.sources.size()); // every source in exactly one lane
	}

	void followsChanges()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		b.add(QStringLiteral("New mic"), QStringLiteral("coreaudio_input_capture"));
		b.notify();
		QTRY_COMPARE(w.lane(-1)->count(), 6);
		// Many changes at once are read once (OBS loading a scene collection).
		const int before = b.snapshots;
		for (int i = 0; i < 50; i++)
			b.notify();
		QTRY_VERIFY(b.snapshots > before);
		QTest::qWait(150);
		QVERIFY2(b.snapshots - before <= 2, qPrintable(QString::number(b.snapshots - before)));
	}

	void keepsChipsAcrossRefresh()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
		const QString mic = b.byName(QStringLiteral("Mic"))->uuid;
		QPointer<fdr::Chip> chip = w.lane(0)->chip(mic);
		QVERIFY(chip);
		chip->setFocus();
		b.add(QStringLiteral("Another"), QStringLiteral("ffmpeg_source"));
		b.notify();
		QTRY_COMPARE(w.lane(-1)->count(), 6);
		QVERIFY(chip); // the same widget: focus and selection survive a refresh
		QCOMPARE(w.lane(0)->chip(mic), chip.data());
		QVERIFY(chip->hasFocus());
		// And a move keeps focus on it, in its new lane.
		QVERIFY(w.moveSources({mic}, QStringLiteral("f:Music")));
		QCOMPARE(w.lane(2)->chip(mic), chip.data());
		QVERIFY(chip->hasFocus());
	}

	void tabGoesThroughLanesInOrder()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
		w.lane(0)->header()->setFocus();
		QWidget *next = w.lane(0)->header()->nextInFocusChain();
		while (next && next->focusPolicy() == Qt::NoFocus)
			next = next->nextInFocusChain();
		QCOMPARE(next, static_cast<QWidget *>(w.lane(0)->chip(b.byName(QStringLiteral("Mic"))->uuid)));
		next = next->nextInFocusChain();
		while (next && next->focusPolicy() == Qt::NoFocus)
			next = next->nextInFocusChain();
		QCOMPARE(next, w.lane(1)->header()); // then the next fader's header
	}
};

QTEST_MAIN(LanesTest)
#include "lanes-test.moc"
