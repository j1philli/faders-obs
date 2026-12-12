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
// Tools → Faders: a window of its own (not a dock), parented to OBS's main window and never
// modal, so OBS stays usable and live while it's open. There is no OK or Cancel: every change
// applies as it's made, and Close only closes. It's never smaller than the design; bigger is fine.
//
// Top to bottom: the status card and any problem with the stream, the settings (key, on/off, only
// while live), then the faders as lanes of chips (a track on a fader as a box of its sources),
// Everything else, and the faders past the plan in one locked group. Pure Qt: it talks to the
// plugin through a Backend.
#pragma once
#include "model.hpp"
#include "theme.hpp"

#include <QByteArray>
#include <QPixmap>
#include <QHash>
#include <QPointer>
#include <QSize>
#include <QVector>
#include <QElapsedTimer>
#include <QWidget>

class QCheckBox;
class QFrame;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class QTimer;
class QToolButton;
class QVBoxLayout;

namespace fdr {

// A padlock glyph in a colour (also used by lanes).
QPixmap lockPixmap(const QColor &color, qreal dpr);

class Backend;
class Chip;
class Lane;
class SourcesPalette;
class DebugDialog;

class Window : public QWidget {
	Q_OBJECT

public:
	explicit Window(Backend *backend, QWidget *parent = nullptr);
	~Window() override;

	static QSize designSize();
	// Chips' and lane headers' accessible interfaces (QAccessible factories): installed by the
	// first window, removed when the plugin shuts its window down.
	static void installAccessibility();
	static void uninstallAccessibility();
	// Where it is and how big, to keep between runs (opaque bytes; restoreState takes them back
	// and puts the window on a screen that exists now). False: nothing usable, nothing changed.
	QByteArray saveState() const;
	bool restoreState(const QByteArray &state);

	// Read the plugin again now (changes arrive coalesced on their own).
	void refresh();
	// The lane of fader `index` (0-based), -1 for Everything else; nullptr if there's none.
	Lane *lane(int index) const;
	void showLanes(); // just shown (Tools → Faders): meter what's on screen now
	// Move to… for these sources: faders by number with their counts, Everything else, and the
	// locked faders (disabled, with the plan that opens them). Nothing is highlighted.
	QMenu *moveMenu(const QStringList &uuids);
	QMenu *trackMenu(const QString &id); // moveMenu for "track:N"
	// Move sources (a placement value). False if any was refused; the window says why.
	// Before tracks go on a fader: ask when their boxes would take sources from other faders.
	bool confirmTracksOn(const Snapshot &now, const QVector<int> &tracks, const QString &value);
	bool moveSources(const QStringList &uuids, const QString &value);
	// Undo the last move (or set of moves): each source goes back where it was, a track's box too.
	bool undo();
	const Snapshot &snapshot() const { return snap_; }
	// The chips selected in the lanes (Ctrl/⌘ or Shift click, Space, Ctrl+A), in the order picked.
	QStringList selectedChips() const { return selected_; }
	void clearSelection();
	// Debug info…: a preview of the support report, to copy, save or email.
	void openDebugInfo();
	// OBS changed theme (OBS_FRONTEND_EVENT_THEME_CHANGED): restyle now. A palette change does this
	// on its own; some themes only change OBS's style sheet.
	void themeChanged();
	SourcesPalette *sourcesPalette() const { return palette_; }

signals:
	// Moved, resized, shown or hidden: the host should remember saveState().
	void stateChanged();

protected:
	void changeEvent(QEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	bool eventFilter(QObject *watched, QEvent *event) override;
	void moveEvent(QMoveEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private:
	struct Move {
		QVector<QByteArray> undo; // the plugin's journal of each move in it (Backend::move), in order
		QString text;
	};

	void clearFader(const QString &name);
	bool finishMove(const Move &move, const QStringList &errors);
	void keepOnScreen();
	void applyTheme();
	void announce(const QString &text, bool urgent = false);
	// The keyboard map (c-refined-4): 1–8 move, 0 / Del to Everything else, M menu,
	// + / − all lanes, Ctrl+Z undo, Esc clears, Ctrl+F or / search. False: not ours (typing).
	bool handleKey(QKeyEvent *event, bool fromPalette);
	QStringList keyTargets(bool fromPalette) const;
	void moveToNumber(const QStringList &uuids, int number);
	void selectChip(const QString &uuid, Qt::KeyboardModifiers mods);
	void setSelection(const QStringList &uuids);
	void navigateFrom(const QString &uuid, int dx, int dy, bool extend);
	void startDrag(const QStringList &uuids);
	void beginDrag();
	void endDrag();
	void dropOnLane(int index, const QStringList &uuids, const QString &platform);
	void autoScrollAt(const QPoint &viewportPos);
	void stopAutoScroll();
	// Meters: poll the plugin (only while shown), and meter only the chips on screen.
	void pollMeters();
	void updateWatched();
	void stopMeters();
	Lane *laneOf(const QString &uuid) const;
	void focusChip(const QString &uuid);
	void fixTabOrder();
	void buildStatus(QVBoxLayout *into);
	void buildSettings(QVBoxLayout *into);
	void applyStatus();
	void applySettings();
	void applyLanes();
	void updateUndo();
	void updateActionLine();
	void showFeedback(const QString &text);
	QString describe(const QStringList &uuids, const QString &value, const QStringList &previous) const;
	void setFaders(const QStringList &names);
	void followFaderChange(const QStringList &before, const QStringList &after);
	void forgetMovesOnto(const QString &fader); // Undo history: drop moves putting something on it
	QStringList faderNames() const;
	Chip *chipFor(const Source &s);

	Backend *backend_;
	Snapshot snap_;
	QTimer *refreshTimer_;
	QVector<Move> history_;
	int pendingRename_ = -1;
	bool settingsShown_ = false, settingsNeeded_ = false;
	QScrollArea *lanesScroll_ = nullptr;

	QFrame *statusCard_;
	QLabel *statusDot_, *statusTitle_, *statusLive_, *statusDetail_, *statusMeta_, *statusFine_;
	QWidget *callouts_;
	QVBoxLayout *calloutsLayout_;
	QToolButton *settingsToggle_;
	QWidget *settingsBody_;
	QCheckBox *enabled_, *onlyLive_;
	QLineEdit *key_;
	QVBoxLayout *lanesLayout_;
	QPushButton *addFader_;
	QVector<Lane *> lanes_;
	Lane *rest_;
	QFrame *lockedGroup_;
	QLabel *lockedTitle_, *lockedWhy_, *lockedGlyph_, *lockedNote_;
	SourcesPalette *palette_;
	Theme theme_;
	bool inThemeChange_ = false;
	QElapsedTimer typeAhead_; // the Sources list's type-ahead: a digit typed during it isn't a move
	int typed_ = 0;           // letters typed in it so far
	QToolButton *lockedToggle_;
	QWidget *lockedBody_;
	QVBoxLayout *lockedLayout_;
	QLabel *footer_;
	QPushButton *close_;
	QHash<QString, QPointer<Chip>> chips_;
	QStringList selected_;
	QString anchor_;
	QStackedWidget *actionLine_;
	QLabel *hint_, *selectionText_, *lastMove_, *feedback_;
	QPushButton *selectionMove_, *selectionRest_, *deselect_, *lanesUndo_;
	QTimer *autoScroll_;
	QTimer *meterTimer_ = nullptr, *watchTimer_ = nullptr;
	QStringList watched_;
	QPointer<DebugDialog> debug_;
	int autoScrollY_ = -1;
	bool dragging_ = false, refreshPending_ = false, movedUnderDrag_ = false;
	QPointer<QMenu> menu_;
};

} // namespace fdr
