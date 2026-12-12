/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Moving sources in Tools → Faders without a mouse and with one (src/ui/): the Sources palette,
// selecting several, number keys, Undo, and drag and drop with auto-scroll and
// collapsed lanes that open. Every move works without dragging. Against the stand-in plugin.
#include <QtTest/QtTest>
#include <QAbstractButton>
#include <QAccessible>
#include <QAbstractItemView>
#include <QCheckBox>
#include <QToolButton>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>

#include "fake-backend.hpp"
#include "ui/chip.hpp"
#include "ui/dragdrop.hpp"
#include "ui/lane.hpp"
#include "ui/palette.hpp"
#include "ui/window.hpp"

using fdr::test::FakeBackend;

class InteractionTest : public QObject {
	Q_OBJECT

	static void basic(FakeBackend &b)
	{
		b.faders << QStringLiteral("Effects");
		b.add(QStringLiteral("Mic"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("Voice"));
		b.add(QStringLiteral("Game Capture"), QStringLiteral("ffmpeg_source"), QStringLiteral("Game"));
		b.add(QStringLiteral("Capture card"), QStringLiteral("ffmpeg_source"), QStringLiteral("Game"));
		b.add(QStringLiteral("Arena crowd"), QStringLiteral("ffmpeg_source"), QStringLiteral("Game"));
		b.add(QStringLiteral("Alert Box"), QStringLiteral("browser_source"));
		b.add(QStringLiteral("Spotify"), QStringLiteral("ffmpeg_source"));
		b.add(QStringLiteral("Raid alert"), QStringLiteral("browser_source"));
		b.byName(QStringLiteral("Raid alert"))->scenes = {QStringLiteral("Alerts"), QStringLiteral("BRB")};
	}
	static void clear(fdr::Window &w) { w.clearSelection(); }
	static QString uuid(FakeBackend &b, const char *name) { return b.byName(QString::fromUtf8(name))->uuid; }
	static QString fader(FakeBackend &b, const char *name)
	{
		auto *s = b.byName(QString::fromUtf8(name));
		return s->fader.isEmpty() ? QStringLiteral("(rest)") : s->fader;
	}
	static void show(fdr::Window &w)
	{
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
	}
	static QMimeData *sourcesMime(const QStringList &uuids)
	{
		auto *m = new QMimeData;
		m->setData(QStringLiteral("application/x-faders-sources"), uuids.join(QLatin1Char('\n')).toUtf8());
		return m;
	}
	// A drag that enters `target`, moves to `at` and drops there, as Qt delivers one.
	static bool dropOn(QWidget *target, const QPoint &at, const QStringList &uuids)
	{
		std::unique_ptr<QMimeData> mime(sourcesMime(uuids));
		QDragEnterEvent enter(at, Qt::MoveAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(target, &enter);
		QDragMoveEvent move(at, Qt::MoveAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(target, &move);
		if (!move.isAccepted())
			return false;
		QDropEvent drop(QPointF(at), Qt::MoveAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(target, &drop);
		return drop.isAccepted();
	}

private slots:
	// ── The Sources palette ─────────────────────────────────────────────────────────────
	void paletteBulkMove()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		fdr::SourcesPalette *p = w.sourcesPalette();
		p->select({uuid(b, "Spotify"), uuid(b, "Raid alert"), uuid(b, "Alert Box")});
		QLabel *count = p->findChild<QLabel *>(QStringLiteral("selectedCount"));
		QVERIFY(count && count->isVisibleTo(p));
		QCOMPARE(count->text(), QStringLiteral("3 selected"));
		QMenu *m = w.moveMenu(p->selectedUuids());
		QVERIFY(m->actions().first()->text().contains(QStringLiteral("3 sources")));
		QVERIFY(w.moveSources(p->selectedUuids(), QStringLiteral("f:Effects")));
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("Effects"));
		QCOMPARE(fader(b, "Raid alert"), QStringLiteral("Effects"));
		QCOMPARE(fader(b, "Alert Box"), QStringLiteral("Effects"));
		QCOMPARE(w.lane(3)->count(), 3);
	}

	// ── Number keys ────────────────────────────────────────────────────────────────────
	void numberKeysMoveThePaletteSelection()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::SourcesPalette *p = w.sourcesPalette();
		p->select({uuid(b, "Spotify"), uuid(b, "Raid alert")});
		p->view()->setFocus();
		QTest::keyClick(p->view(), Qt::Key_3);
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("Music"));
		QCOMPARE(fader(b, "Raid alert"), QStringLiteral("Music"));
		p->select({uuid(b, "Mic")});
		QTest::keyClick(p->view(), Qt::Key_0);
		QCOMPARE(fader(b, "Mic"), QStringLiteral("(rest)"));
	}

	void numberKeysMoveTheFocusedChip()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::Chip *mic = w.lane(0)->chip(uuid(b, "Mic"));
		mic->setFocus();
		QTest::keyClick(mic, Qt::Key_2);
		QCOMPARE(fader(b, "Mic"), QStringLiteral("Game"));
		// The focus follows the chip to its new lane.
		QTRY_VERIFY(w.lane(1)->chip(uuid(b, "Mic")) && w.lane(1)->chip(uuid(b, "Mic"))->hasFocus());
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_Delete);
		QCOMPARE(fader(b, "Mic"), QStringLiteral("(rest)"));
	}

	void numberKeysNeverActWhileTyping()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::SourcesPalette *p = w.sourcesPalette();
		p->select({uuid(b, "Spotify")});
		QLineEdit *search = p->findChild<QLineEdit *>(QStringLiteral("search"));
		search->setFocus();
		QTest::keyClicks(search, QStringLiteral("2"));
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("(rest)"));
		QCOMPARE(search->text(), QStringLiteral("2"));
		// Even a key that reaches the window itself while a field has focus (the field didn't take
		// it) moves nothing.
		QKeyEvent two(QEvent::KeyPress, Qt::Key_2, Qt::NoModifier, QStringLiteral("2"));
		QApplication::sendEvent(&w, &two);
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("(rest)"));
		// Nor in a lane's rename field.
		w.lane(0)->startRename();
		QTest::keyClicks(w.lane(0)->renameField(), QStringLiteral("1"));
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("(rest)"));
	}

	void numberKeysToALockedFaderAreRefused()
	{
		FakeBackend b;
		basic(b);
		b.allowance = 3;
		b.plan = QStringLiteral("free");
		fdr::Window w(&b);
		show(w);
		fdr::Chip *mic = w.lane(0)->chip(uuid(b, "Mic"));
		mic->setFocus();
		QTest::keyClick(mic, Qt::Key_4);
		QCOMPARE(fader(b, "Mic"), QStringLiteral("Voice"));
		QLabel *feedback = w.findChild<QLabel *>(QStringLiteral("feedback"));
		QVERIFY(feedback->isVisibleTo(&w));
		QVERIFY(feedback->text().contains(QStringLiteral("Pro")));
	}

	// ── Selecting several chips ─────────────────────────────────────────────────────────
	void actionTargetsStayPut()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		w.resize(fdr::Window::designSize());
		show(w);
		auto *scroll = w.findChild<QScrollArea *>("lanesScroll");
		auto *move = w.findChild<QAbstractButton *>("selectionMoveTo");
		auto *rest = w.findChild<QAbstractButton *>("selectionToRest");
		auto *deselect = w.findChild<QAbstractButton *>("selectionClear");
		auto *undo = w.findChild<QAbstractButton *>("lanesUndo");
		QVERIFY(scroll && move && rest && deselect && undo);
		auto positions = [&] {
			QCoreApplication::processEvents();
			QList<QRect> rects;
			for (QWidget *widget : QList<QWidget *>{scroll->viewport(), move, rest, deselect, undo})
				rects << QRect(widget->mapTo(&w, QPoint()), widget->size());
			return rects;
		};
		const auto idle = positions();
		auto *arena = w.lane(1)->chip(uuid(b, "Arena crowd"));
		QTest::mouseClick(arena, Qt::LeftButton);
		QCOMPARE(positions(), idle);
		QVERIFY(move->isEnabled() && rest->isEnabled() && deselect->isEnabled());
		QVERIFY(!undo->isEnabled());
		QTest::keyClick(arena, Qt::Key_A, Qt::ControlModifier);
		QCOMPARE(positions(), idle);
		QVERIFY(!w.moveSources(w.selectedChips(), QStringLiteral("f:Missing")));
		QCOMPARE(positions(), idle);
		auto *feedback = w.findChild<QLabel *>("feedback");
		QVERIFY(feedback->isVisible());
		QCOMPARE(feedback->width(), scroll->width());
		QCOMPARE(w.selectedChips().size(), 3);
		rest->click();
		QCOMPARE(positions(), idle);
		QVERIFY(undo->isEnabled() && !move->isEnabled() && !rest->isEnabled() && !deselect->isEnabled());
		QVERIFY(undo->accessibleDescription().contains(QStringLiteral("3 sources")));
		QTest::mouseClick(w.lane(0)->chip(uuid(b, "Mic")), Qt::LeftButton);
		QCOMPARE(positions(), idle);
		QVERIFY(undo->isEnabled() && move->isEnabled());
		QVERIFY(w.findChild<QLabel *>("selectionText")->isVisible());
		QVERIFY(w.findChild<QLabel *>("lastMove")->isVisible());
		deselect->setFocus();
		deselect->click();
		QCOMPARE(positions(), idle);
		QVERIFY(w.selectedChips().isEmpty());
		QCOMPARE(QApplication::focusWidget(), w.lane(0)->chip(uuid(b, "Mic")));
		undo->click();
		QCOMPARE(positions(), idle);
		QVERIFY(!undo->isEnabled());
		QCOMPARE(w.lane(1)->count(), 3);
		for (auto *button : {move, rest, deselect, undo})
			QVERIFY(button->isVisible() && !button->isEnabled());
	}

	void largeTypeKeepsTheHeaderStable()
	{
		FakeBackend b;
		basic(b);
		b.sources[0].name = QStringLiteral("🎙 Mic");
		const QFont original = qApp->font();
		auto restore = qScopeGuard([&] { qApp->setFont(original); });
		QFont large = original;
		large.setPixelSize(24);
		qApp->setFont(large);
		fdr::Window w(&b);
		w.resize(fdr::Window::designSize());
		show(w);
		auto *scroll = w.findChild<QScrollArea *>("lanesScroll");
		const auto area = scroll->geometry();
		for (const auto *name : {"selectionMoveTo", "selectionToRest", "selectionClear", "lanesUndo"}) {
			auto *button = w.findChild<QAbstractButton *>(name);
			QVERIFY2(button->width() >= button->fontMetrics().horizontalAdvance(button->text()) + 12, name);
		}
		QVERIFY(w.moveSources({b.sources[0].uuid}, QStringLiteral("f:Game")));
		QCoreApplication::processEvents();
		QCOMPARE(scroll->geometry(), area);
		QVERIFY(w.undo());
		QCoreApplication::processEvents();
		QCOMPARE(scroll->geometry(), area);
	}

	void selectionDoesNotScrollADenseList()
	{
		FakeBackend b;
		basic(b);
		for (int i = 0; i < 100; i++)
			b.add(QStringLiteral("Source %1").arg(i), QStringLiteral("ffmpeg_source"), QStringLiteral("Game"));
		fdr::Window w(&b);
		w.resize(fdr::Window::designSize());
		show(w);
		auto *scroll = w.findChild<QScrollArea *>("lanesScroll");
		auto *bar = scroll->verticalScrollBar();
		auto *game = w.lane(1);
		game->setExpanded(true);
		game->showAllButton()->click();
		QTRY_VERIFY(bar->maximum() > 0);
		bar->setValue(bar->maximum());
		const auto before = bar->value();
		auto *chip = game->tabChips().last();
		QTest::mouseClick(chip, Qt::LeftButton);
		QCoreApplication::processEvents();
		QCOMPARE(bar->value(), before);
		w.clearSelection();
		QCoreApplication::processEvents();
		QCOMPARE(bar->value(), before);
	}

	void longMoveKeepsTheViewportAndUndoTarget()
	{
		FakeBackend b;
		basic(b);
		b.sources[0].name = QString(180, QLatin1Char('W')) + QStringLiteral(" Mic");
		fdr::Window w(&b);
		w.resize(fdr::Window::designSize());
		show(w);
		auto *scroll = w.findChild<QScrollArea *>("lanesScroll");
		auto *undo = w.findChild<QAbstractButton *>("lanesUndo");
		auto *last = w.findChild<QLabel *>("lastMove");
		QVERIFY(undo && undo->isVisible() && !undo->isEnabled());
		const auto area = scroll->geometry();
		QVERIFY(w.moveSources({b.sources[0].uuid}, QStringLiteral("f:Game")));
		QTRY_VERIFY(!last->toolTip().isEmpty());
		QVERIFY(last->toolTip().contains(b.sources[0].name));
		QVERIFY(undo->toolTip().contains(b.sources[0].name));
		QCOMPARE(scroll->geometry(), area);
		QVERIFY(w.moveSources({uuid(b, "Spotify")}, QStringLiteral("f:Voice")));
		QVERIFY(undo->accessibleDescription().contains(QStringLiteral("Spotify")));
		undo->setFocus();
		QTest::keyClick(undo, Qt::Key_Z, Qt::ControlModifier);
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("(rest)"));
		QVERIFY(undo->accessibleDescription().contains(b.sources[0].name));
		QCOMPARE(scroll->geometry(), area);
	}

	void paletteSelectionKeepsItsViewport()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		auto *p = w.sourcesPalette();
		auto *list = p->view()->viewport();
		const QSize size = list->size();
		p->select({uuid(b, "Mic"), uuid(b, "Spotify")});
		QCoreApplication::processEvents();
		QCOMPARE(list->size(), size);
		p->clearSelection();
		QCoreApplication::processEvents();
		QCOMPARE(list->size(), size);
	}

	void chipSelection()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::Lane *game = w.lane(1);
		fdr::Chip *arena = game->chip(uuid(b, "Arena crowd"));
		fdr::Chip *card = game->chip(uuid(b, "Capture card"));
		fdr::Chip *capture = game->chip(uuid(b, "Game Capture"));
		QTest::mouseClick(arena, Qt::LeftButton);
		QCOMPARE(w.selectedChips(), (QStringList{uuid(b, "Arena crowd")}));
		QTest::mouseClick(capture, Qt::LeftButton, Qt::ControlModifier);
		QCOMPARE(w.selectedChips().size(), 2);
		QVERIFY(arena->isSelected() && capture->isSelected() && !card->isSelected());
		QVERIFY(QAccessible::queryAccessibleInterface(arena)->state().selected); // a state screen readers get
		QTest::mouseClick(capture, Qt::LeftButton, Qt::ControlModifier); // toggles off
		QCOMPARE(w.selectedChips().size(), 1);
		QTest::mouseClick(arena, Qt::LeftButton);                        // the range starts here
		QTest::mouseClick(capture, Qt::LeftButton, Qt::ShiftModifier); // a range in the lane
		QCOMPARE(w.selectedChips().size(), 3);
		QLabel *bar = w.findChild<QLabel *>(QStringLiteral("selectionText"));
		QVERIFY(bar && bar->isVisibleTo(&w));
		QCOMPARE(bar->text(), QStringLiteral("3 selected in Game"));
		// Ctrl+click sets where a Shift range starts, as in file lists.
		clear(w);
		QTest::mouseClick(card, Qt::LeftButton, Qt::ControlModifier);
		QTest::mouseClick(capture, Qt::LeftButton, Qt::ShiftModifier);
		QCOMPARE(w.selectedChips().size(), 2);
		QTest::mouseClick(arena, Qt::LeftButton);
		QTest::mouseClick(capture, Qt::LeftButton, Qt::ShiftModifier);
		QTest::keyClick(capture, Qt::Key_4); // all of them
		QCOMPARE(fader(b, "Arena crowd"), QStringLiteral("Effects"));
		QCOMPARE(fader(b, "Capture card"), QStringLiteral("Effects"));
		QCOMPARE(fader(b, "Game Capture"), QStringLiteral("Effects"));
		QTRY_VERIFY(w.selectedChips().isEmpty()); // a move clears the selection
	}

	void spaceCtrlAAndEsc()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::Chip *arena = w.lane(1)->chip(uuid(b, "Arena crowd"));
		arena->setFocus();
		QTest::keyClick(arena, Qt::Key_Space);
		QCOMPARE(w.selectedChips().size(), 1);
		QTest::keyClick(arena, Qt::Key_A, Qt::ControlModifier); // everything in this lane
		QCOMPARE(w.selectedChips().size(), 3);
		QTest::keyClick(arena, Qt::Key_Escape);
		QVERIFY(w.selectedChips().isEmpty());
	}

	void arrowKeysMoveFocusInALane()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::Lane *game = w.lane(1);
		// Chips are sorted by name: Arena crowd, Capture card, Game Capture.
		game->chip(uuid(b, "Arena crowd"))->setFocus();
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_Right);
		QCOMPARE(QApplication::focusWidget(), game->chip(uuid(b, "Capture card")));
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_Right, Qt::ShiftModifier);
		QCOMPARE(QApplication::focusWidget(), game->chip(uuid(b, "Game Capture")));
		QCOMPARE(w.selectedChips().size(), 2);
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_Up);
		QCOMPARE(QApplication::focusWidget(), game->header());
	}

	// ── Undo ───────────────────────────────────────────────────────────────────────────
	void undoRestoresNew()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(w.moveSources({uuid(b, "Spotify"), uuid(b, "Raid alert")}, QStringLiteral("f:Voice")));
		QVERIFY(w.moveSources({uuid(b, "Mic")}, QStringLiteral("f:Music")));
		QLabel *last = w.findChild<QLabel *>(QStringLiteral("lastMove"));
		QVERIFY(last && last->isVisibleTo(&w));
		QVERIFY(last->text().contains(QStringLiteral("Mic")));
		w.lane(0)->header()->setFocus();
		QTest::keyClick(w.lane(0)->header(), Qt::Key_Z, Qt::ControlModifier);
		QCOMPARE(fader(b, "Mic"), QStringLiteral("Voice"));
		QAbstractButton *undo = w.findChild<QAbstractButton *>(QStringLiteral("lanesUndo"));
		QVERIFY(undo && undo->isVisibleTo(&w));
		undo->click();
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("(rest)")); // back in Everything else
		QCOMPARE(fader(b, "Raid alert"), QStringLiteral("(rest)"));
		QTRY_VERIFY(w.lane(-1)->chip(uuid(b, "Spotify")));
		QVERIFY(!w.undo()); // nothing left
	}

	void undoIsntTypingUndo()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(w.moveSources({uuid(b, "Spotify")}, QStringLiteral("f:Voice")));
		QLineEdit *search = w.sourcesPalette()->findChild<QLineEdit *>(QStringLiteral("search"));
		search->setFocus();
		QTest::keyClicks(search, QStringLiteral("ab"));
		QTest::keyClick(search, Qt::Key_Z, Qt::ControlModifier); // the field's own undo
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("Voice"));
		QKeyEvent undo(QEvent::KeyPress, Qt::Key_Z, Qt::ControlModifier);
		QApplication::sendEvent(&w, &undo); // reaching the window while typing: still not a move undo
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("Voice"));
	}

	// ── Expand and collapse all ─────────────────────────────────────────────────────────
	void plusMinusExpandCollapseAll()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		w.lane(0)->header()->setFocus();
		QTest::keyClick(w.lane(0)->header(), Qt::Key_Minus);
		for (int i = -1; i < 4; i++)
			QVERIFY(!w.lane(i)->expanded());
		QTest::keyClick(w.lane(0)->header(), Qt::Key_Plus);
		for (int i = -1; i < 4; i++)
			QVERIFY(w.lane(i)->expanded());
	}

	// ── Drag and drop ──────────────────────────────────────────────────────────────────
	void dropMovesAndSaysWhatItWillDo()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::Lane *music = w.lane(2);
		std::unique_ptr<QMimeData> mime(sourcesMime({uuid(b, "Spotify"), uuid(b, "Raid alert"), uuid(b, "Mic")}));
		const QPoint at = music->rect().center();
		QDragEnterEvent enter(at, Qt::MoveAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(music, &enter);
		QVERIFY(enter.isAccepted());
		QLabel *hint = music->findChild<QLabel *>(QStringLiteral("dropHint"));
		QVERIFY(hint && hint->isVisibleTo(music));
		QCOMPARE(hint->text(), QStringLiteral("Drop: move 3 here"));
		QDragLeaveEvent leave;
		QApplication::sendEvent(music, &leave);
		QVERIFY(!hint->isVisibleTo(music));
		QVERIFY(dropOn(music, at, {uuid(b, "Spotify"), uuid(b, "Raid alert"), uuid(b, "Mic")}));
		QTRY_COMPARE(fader(b, "Spotify"), QStringLiteral("Music")); // once the drag is over
		QCOMPARE(fader(b, "Mic"), QStringLiteral("Music"));
		QTRY_COMPARE(w.lane(2)->count(), 3);
		QVERIFY(w.undo()); // a drop is undone like any move
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("(rest)"));
	}

	void lockedLaneRefusesADropAndSaysWhy()
	{
		FakeBackend b;
		basic(b);
		b.allowance = 3;
		b.plan = QStringLiteral("free");
		fdr::Window w(&b);
		show(w);
		fdr::Lane *effects = w.lane(3);
		QVERIFY(effects->isLocked());
		std::unique_ptr<QMimeData> mime(sourcesMime({uuid(b, "Spotify")}));
		QDragEnterEvent enter(QPoint(5, 5), Qt::MoveAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(effects, &enter);
		QLabel *hint = effects->findChild<QLabel *>(QStringLiteral("dropHint"));
		QVERIFY(hint && hint->text().contains(QStringLiteral("Locked")));
		w.findChild<QToolButton *>(QStringLiteral("lockedToggle"))->click(); // open the group: the hint is on screen
		QVERIFY(hint->isVisible());
		QVERIFY(hint->text().contains(QStringLiteral("Pro")));
		QVERIFY(!dropOn(effects, QPoint(5, 5), {uuid(b, "Spotify")}));
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("(rest)"));
	}

	void collapsedLaneOpensAfterAHoverAndTakesTheDrop()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::Lane *voice = w.lane(0);
		voice->setExpanded(false);
		std::unique_ptr<QMimeData> mime(sourcesMime({uuid(b, "Spotify")}));
		QWidget *header = voice->header();
		const QPoint at = header->rect().center();
		QDragEnterEvent enter(at, Qt::MoveAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(header, &enter);
		QVERIFY(enter.isAccepted());
		QTest::qWait(200);
		QVERIFY(!voice->expanded());
		QTRY_VERIFY_WITH_TIMEOUT(voice->expanded(), 1500); // springs open after 600 ms
		QVERIFY(dropOn(header, at, {uuid(b, "Spotify")}));
		QTRY_COMPARE(fader(b, "Spotify"), QStringLiteral("Voice"));
	}

	void dropOnTheSplitFadersSlots()
	{
		FakeBackend b;
		basic(b);
		b.splitFader = QStringLiteral("Music");
		fdr::Window w(&b);
		show(w);
		QWidget *tw = w.lane(2)->slotFor(QStringLiteral("twitch"));
		QVERIFY(dropOn(tw, tw->rect().center(), {uuid(b, "Spotify")}));
		QTRY_COMPARE(fader(b, "Spotify"), QStringLiteral("Music"));
		QCOMPARE(b.byName(QStringLiteral("Spotify"))->platform, QStringLiteral("twitch"));
		// Two at once can't fill one slot.
		QVERIFY(!dropOn(w.lane(2)->slotFor(QStringLiteral("youtube")), QPoint(5, 5), {uuid(b, "Raid alert"), uuid(b, "Alert Box")}));
	}

	// ── Review fixes (Grok) ────────────────────────────────────────────────────────────
	void nothingIsRebuiltUnderADrag()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QPointer<fdr::Chip> mic = w.lane(0)->chip(uuid(b, "Mic"));
		emit w.sourcesPalette()->dragStarted(); // a drag from the list is under way
		b.add(QStringLiteral("New mic"), QStringLiteral("coreaudio_input_capture"));
		b.byName(QStringLiteral("Mic"))->fader = QStringLiteral("Game"); // and something moved meanwhile
		b.notify();
		QTest::qWait(120);
		QCOMPARE(w.lane(-1)->count(), 3); // not yet: the window isn't rebuilt mid-drag
		QCOMPARE(w.lane(0)->chip(uuid(b, "Mic")), mic.data());
		emit w.sourcesPalette()->dragFinished();
		QTRY_COMPARE(w.lane(-1)->count(), 4); // then it catches up at once
		QVERIFY(w.lane(1)->chip(uuid(b, "Mic")));
	}

	void aHeldKeyMovesOnce()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::Chip *spotify = nullptr;
		w.lane(-1)->setExpanded(true);
		spotify = w.lane(-1)->chip(uuid(b, "Spotify"));
		spotify->setFocus();
		QTest::keyClick(spotify, Qt::Key_2);
		QCOMPARE(b.moves, 1);
		QKeyEvent repeat(QEvent::KeyPress, Qt::Key_3, Qt::NoModifier, QStringLiteral("3"), true);
		QApplication::sendEvent(QApplication::focusWidget(), &repeat);
		QCOMPARE(b.moves, 1); // the repeat moved nothing (and added no Undo step)
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("Game"));
	}

	// ── Review fixes (Fable) ───────────────────────────────────────────────────────────
	void keysNeedFocusInTheLanes()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QTest::mouseClick(w.lane(1)->chip(uuid(b, "Arena crowd")), Qt::LeftButton);
		QCheckBox *only = w.findChild<QCheckBox *>(QStringLiteral("onlyLive"));
		w.findChild<QToolButton *>(QStringLiteral("settingsToggle"))->setChecked(true);
		only->setFocus();
		QTest::keyClick(only, Qt::Key_3);
		QCOMPARE(fader(b, "Arena crowd"), QStringLiteral("Game")); // a checkbox's 3 moves nothing
	}

	void aMoveToWhereItIsIsNoMove()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::Chip *mic = w.lane(0)->chip(uuid(b, "Mic"));
		mic->setFocus();
		QTest::keyClick(mic, Qt::Key_1);
		QCOMPARE(b.moves, 0);
		QVERIFY(!w.undo()); // nothing to undo
		QVERIFY(!w.findChild<QLabel *>(QStringLiteral("lastMove"))->isVisibleTo(&w));
	}

	void mOpensMoveToForTheSelection()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::Chip *arena = w.lane(1)->chip(uuid(b, "Arena crowd"));
		QTest::mouseClick(arena, Qt::LeftButton);
		QTest::mouseClick(w.lane(1)->chip(uuid(b, "Capture card")), Qt::LeftButton, Qt::ControlModifier);
		arena->setFocus();
		QTest::keyClick(arena, Qt::Key_M);
		QMenu *m = w.findChild<QMenu *>(QStringLiteral("moveMenu"));
		QTRY_VERIFY(m && m->isVisible());
		QVERIFY2(m->actions().first()->text().contains(QStringLiteral("2 sources")), qPrintable(m->actions().first()->text()));
		m->close();
	}

	void backspaceIsDelete()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::Chip *mic = w.lane(0)->chip(uuid(b, "Mic"));
		mic->setFocus();
		QTest::keyClick(mic, Qt::Key_Backspace); // the key labelled "delete" on a Mac
		QCOMPARE(fader(b, "Mic"), QStringLiteral("(rest)"));
	}

	void theFoldedLockedRowRefusesADropAndSaysWhy()
	{
		FakeBackend b;
		basic(b);
		b.allowance = 3;
		b.plan = QStringLiteral("free");
		fdr::Window w(&b);
		show(w);
		QWidget *locked = w.findChild<QWidget *>(QStringLiteral("lockedGroup"));
		QVERIFY(locked->isVisible());
		QVERIFY(!w.lane(3)->isVisible()); // folded: the lane itself isn't on screen
		QVERIFY(!dropOn(locked, QPoint(10, 10), {uuid(b, "Spotify")}));
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("(rest)"));
		std::unique_ptr<QMimeData> mime(sourcesMime({uuid(b, "Spotify")}));
		QDragEnterEvent enter(QPoint(10, 10), Qt::MoveAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(locked, &enter);
		QLabel *why = locked->findChild<QLabel *>(QStringLiteral("lockedWhy"));
		QVERIFY2(why->text().contains(QStringLiteral("Can't drop here")) && why->text().contains(QStringLiteral("Pro")), qPrintable(why->text()));
		QDragLeaveEvent leave;
		QApplication::sendEvent(locked, &leave);
		QVERIFY(!why->text().contains(QStringLiteral("Can't drop here")));
	}

	void autoScrollThroughALaneStopsWhenItLeaves()
	{
		FakeBackend b;
		for (int i = 0; i < 8; i++)
			b.faders << QStringLiteral("Lane %1").arg(i);
		for (int i = 0; i < 120; i++)
			b.add(QStringLiteral("Source %1").arg(i), QStringLiteral("ffmpeg_source"), b.faders[i % b.faders.size()]);
		b.allowance = 0;
		fdr::Window w(&b);
		show(w);
		QScrollArea *lanes = w.findChild<QScrollArea *>(QStringLiteral("lanesScroll"));
		QScrollBar *bar = lanes->verticalScrollBar();
		QWidget *vp = lanes->viewport();
		// The lane under the bottom edge of the view.
		fdr::Lane *under = nullptr;
		for (int i = 0; i < b.faders.size() && !under; i++)
			if (fdr::Lane *l = w.lane(i); l->isVisible() && QRect(l->mapTo(vp, QPoint(0, 0)), l->size()).contains(QPoint(20, vp->height() - 6)))
				under = l;
		QVERIFY(under);
		std::unique_ptr<QMimeData> mime(sourcesMime({uuid(b, "Source 1")}));
		const QPoint at = under->mapFrom(vp, QPoint(20, vp->height() - 6));
		QDragEnterEvent enter(at, Qt::MoveAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(under, &enter);
		QDragMoveEvent move(at, Qt::MoveAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(under, &move);
		const int before = bar->value();
		QTRY_VERIFY_WITH_TIMEOUT(bar->value() > before + 20, 1500);
		QDragLeaveEvent leave;
		QApplication::sendEvent(under, &leave); // out of the list
		const int stopped = bar->value();
		QTest::qWait(150);
		QCOMPARE(bar->value(), stopped);
	}

	// ── Review fixes (Sol) ─────────────────────────────────────────────────────────────
	void undoPutsBackASplitSlotsSource()
	{
		FakeBackend b;
		basic(b);
		b.add(QStringLiteral("Music (Twitch)"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music"), QStringLiteral("twitch"));
		b.splitFader = QStringLiteral("Music");
		fdr::Window w(&b);
		QVERIFY(w.moveSources({uuid(b, "Spotify")}, QStringLiteral("tw:Music")));
		QCOMPARE(fader(b, "Music (Twitch)"), QStringLiteral("(rest)")); // displaced
		QVERIFY(w.undo());
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("(rest)"));
		QCOMPARE(fader(b, "Music (Twitch)"), QStringLiteral("Music"));
		QCOMPARE(b.byName(QStringLiteral("Music (Twitch)"))->platform, QStringLiteral("twitch"));
	}

	void severalCantFillOneSlot()
	{
		FakeBackend b;
		basic(b);
		b.splitFader = QStringLiteral("Music");
		fdr::Window w(&b);
		QMenu *m = w.moveMenu({uuid(b, "Spotify"), uuid(b, "Raid alert")});
		for (QAction *a : m->actions())
			if (a->text().contains(QStringLiteral("Music ·")))
				QVERIFY2(!a->isEnabled(), qPrintable(a->text()));
		QVERIFY(!w.moveSources({uuid(b, "Spotify"), uuid(b, "Raid alert")}, QStringLiteral("yt:Music")));
		QCOMPARE(fader(b, "Spotify"), QStringLiteral("(rest)"));
	}

	void undoFollowsARenameAndForgetsARemovedFader()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		QVERIFY(w.moveSources({uuid(b, "Mic")}, QStringLiteral("f:Music")));
		w.lane(0)->startRename();
		w.lane(0)->renameField()->setText(QStringLiteral("Dialogue"));
		QTest::keyClick(w.lane(0)->renameField(), Qt::Key_Return);
		QCOMPARE(b.faders[0], QStringLiteral("Dialogue"));
		QVERIFY(w.undo());
		QCOMPARE(fader(b, "Mic"), QStringLiteral("Dialogue")); // back on the same fader, renamed
		// A move back to a fader that's since removed is forgotten, not misrouted.
		QVERIFY(w.moveSources({uuid(b, "Arena crowd")}, QStringLiteral("f:Effects")));
		QMenu *menu = w.lane(1)->laneMenu();
		for (QAction *a : menu->actions())
			if (a->text().startsWith(QStringLiteral("Remove")))
				a->trigger();
		QTRY_VERIFY(!b.faders.contains(QStringLiteral("Game")));
		QVERIFY(!w.undo());
		QCOMPARE(fader(b, "Arena crowd"), QStringLiteral("Effects"));
	}

	void everythingElseKeysKeepAGoneFadersMemory()
	{
		FakeBackend b;
		basic(b);
		b.faders.removeAll(QStringLiteral("Voice")); // Mic's fader is gone: it plays in Everything else
		fdr::Window w(&b);
		QVERIFY(w.lane(-1)->chip(uuid(b, "Mic")));
		w.moveSources({uuid(b, "Mic")}, QStringLiteral("x:rest")); // 0, or a drop on Everything else
		QCOMPARE(fader(b, "Mic"), QStringLiteral("Voice")); // still remembered: naming a fader Voice brings it back
	}

	void autoScrollNearTheEdges()
	{
		FakeBackend b;
		for (int i = 0; i < 8; i++)
			b.faders << QStringLiteral("Lane %1").arg(i);
		for (int i = 0; i < 120; i++)
			b.add(QStringLiteral("Source %1").arg(i), QStringLiteral("ffmpeg_source"), b.faders[i % b.faders.size()]);
		b.allowance = 0;
		fdr::Window w(&b);
		show(w);
		QScrollArea *lanes = w.findChild<QScrollArea *>(QStringLiteral("lanesScroll"));
		QVERIFY(lanes);
		QScrollBar *bar = lanes->verticalScrollBar();
		QVERIFY(bar->maximum() > 0);
		const int before = bar->value();
		std::unique_ptr<QMimeData> mime(sourcesMime({uuid(b, "Source 1")}));
		QWidget *vp = lanes->viewport();
		const QPoint nearBottom(vp->width() / 2, vp->height() - 4); // within 32 px of the edge
		QDragEnterEvent enter(nearBottom, Qt::MoveAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(vp, &enter);
		QDragMoveEvent move(nearBottom, Qt::MoveAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(vp, &move);
		QTRY_VERIFY_WITH_TIMEOUT(bar->value() > before + 40, 1500);
		// Within 32 px of an edge, faster nearer it (down near the bottom, up near the top); none between.
		const int h = vp->height();
		QVERIFY(fdr::autoScrollSpeed(h - 4, h) > fdr::autoScrollSpeed(h - 28, h));
		QVERIFY(fdr::autoScrollSpeed(h - 28, h) > 0);
		QVERIFY(fdr::autoScrollSpeed(4, h) < fdr::autoScrollSpeed(28, h));
		QVERIFY(fdr::autoScrollSpeed(28, h) < 0);
		QCOMPARE(fdr::autoScrollSpeed(h - 40, h), 0);
		QCOMPARE(fdr::autoScrollSpeed(h / 2, h), 0);
		QDragLeaveEvent leave;
		QApplication::sendEvent(vp, &leave);
		const int stopped = bar->value();
		QTest::qWait(150);
		QCOMPARE(bar->value(), stopped); // stops when the drag leaves
	}
};

QTEST_MAIN(InteractionTest)
#include "interaction-test.moc"
