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
// One fader (or Everything else) in Tools → Faders: a header with its number, name and how many
// sources it has, then the tracks on it as boxes ("Track 3" around the sources it brought), then
// its own sources as chips. Long lanes show their first
// chips and "Show all N" (expanding in place); past 20 sources a lane gets its own filter. F2 on
// the header renames it in place. The split fader shows two slots, Twitch and YouTube, instead.
#pragma once
#include "model.hpp"

#include <QFrame>
#include <QHash>
#include <QPointer>
#include <functional>

class QAbstractButton;
class QAccessibleInterface;
class QComboBox;
class QLabel;
class QLineEdit;
class QMenu;
class QToolButton;
class QVBoxLayout;

namespace fdr {

class Chip;
class FlowLayout;
class LaneMeter;
class LaneHeader;

// For QAccessible::installFactory (Window does it): a lane header as a button that opens and closes.
QAccessibleInterface *laneHeaderAccessible(const QString &className, QObject *object);

// A track on this fader, drawn as a box: its label chip ("Track 3", ✕ takes it off) and the sources
// it brought, inside one border (placement.h: taking one out breaks the box).
struct LaneBox {
	int track = 0;
	Chip *head = nullptr;
	QVector<Chip *> members;
};

class Lane : public QFrame {
	Q_OBJECT

public:
	static constexpr int PREVIEW = 8;       // chips shown before "Show all N"
	static constexpr int FILTER_ABOVE = 20; // more sources than this: a filter field

	Lane(int index, QWidget *parent = nullptr); // index -1 = Everything else
	int index() const { return index_; }

	// What it is now. split: the split view when this is the split fader, else nullptr.
	void setFader(const Fader &f, const SplitView *split, bool last = false);
	void setEverythingElse();
	// The tracks' boxes on it, then its own sources, in order.
	void setChips(const QVector<Chip *> &chips, const QVector<LaneBox> &boxes = {});
	// The split fader's chosen sources (nullptr = empty slot), and anything else saved on it (only
	// while it's locked: then nothing on it is split).
	void setSlots(Chip *twitch, Chip *youtube, const QVector<Chip *> &others = {});
	// Everything else's line after its count ("plus transition sounds").
	void setNote(const QString &note);

	int count() const { return count_; }
	QString headerText() const;
	int chipCount() const; // chips showing (when expanded)
	bool expanded() const { return expanded_; }
	void setExpanded(bool on);
	QAbstractButton *showAllButton() const;
	QLineEdit *filterField() const;
	Chip *chip(const QString &uuid) const;
	QFrame *trackBox(int track) const; // nullptr: that track isn't on this fader
	bool isLocked() const { return locked_; }
	bool isSplit() const { return split_; }
	// The level of what this lane sends (0…1 on the meter scale): its fader's layer, or the rest.
	double meterLevel() const { return meter_; }
	void setMeterLevel(double level);
	void setMeterShown(bool on);
	QWidget *slotFor(const QString &platform) const;
	QWidget *header() const;
	// Show a chip that Show all / the filter hides (keyboard focus is going to it).
	void reveal(Chip *chip);
	// Its chips in reading order, for Tab.
	QVector<Chip *> tabChips() const;
	QMenu *laneMenu();
	void startRename();
	QLineEdit *renameField() const { return renameEdit_; }

	// Drops, for the header and the split fader's slots as well as the lane (src/ui/lane.cpp).
	void dragEntered(QDragEnterEvent *e, const QString &platform, bool header, QWidget *over = nullptr);
	void dragMoved(QDragMoveEvent *e, const QString &platform, QWidget *over = nullptr);
	void dragLeft();
	void dropped(QDropEvent *e, const QString &platform);

	// Set by the window: try a rename, return "" when done or the rule it broke.
	std::function<QString(const QString &)> commitRename;

signals:
	void clearRequested(const QString &name);
	void removeRequested(int index);
	void moveRequested(int index, int delta);
	void splitRequested(int index, bool on);
	void upgradeRequested(const QString &plan); // Free's "Two sources…" offer: open that plan's page in the portal
	void youtubeTrackPicked(int track);
	// A drop of sources here (platform: the split fader's slot, "" for the lane itself).
	void dropRequested(int index, const QStringList &uuids, const QString &platform);
	// Where a drag is over the lanes now (global), for auto-scroll.
	void dragHover(const QPoint &globalPos);
	void dragLeftLane();
	void expandedChanged();
	void visibilityChanged(); // chips shown or hidden (Show all, the filter)

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;
	void dragEnterEvent(QDragEnterEvent *e) override { dragEntered(e, QString(), false); }
	void dragMoveEvent(QDragMoveEvent *e) override { dragMoved(e, QString()); }
	void dragLeaveEvent(QDragLeaveEvent *) override { dragLeft(); }
	void dropEvent(QDropEvent *e) override { dropped(e, QString()); }
	void changeEvent(QEvent *e) override;

private:
	friend class LaneHeader;
	void updateLockGlyph();
	void applyVisibility();
	void updateHeader();
	void finishRename(bool commit, bool takeFocus = true);
	void openMenu(const QPoint &globalPos);
	void layBoxes(const QVector<LaneBox> &boxes);

	int index_;
	Fader fader_;
	bool locked_ = false, split_ = false, expanded_ = true, showAll_ = false, renaming_ = false;
	int count_ = 0, boxChips_ = 0; // boxChips_: the first chips_ are in boxes
	QVector<QPointer<Chip>> chips_;
	QHash<int, QPointer<QFrame>> boxes_; // by track
	QWidget *boxesBox_;
	QVBoxLayout *boxesLayout_;
	QStringList firstNames_;

	LaneHeader *header_;
	QLabel *twisty_;
	QLabel *number_, *name_, *summary_, *summaryTail_, *lockTag_, *lockGlyph_, *renameProblem_, *renameHint_;
	QString note_;
	QLineEdit *renameEdit_;
	QToolButton *menuButton_;
	QWidget *body_;
	QWidget *filterRow_;
	QLineEdit *filter_;
	QLabel *filterCount_;
	QWidget *chipsBox_;
	FlowLayout *flow_;
	QAbstractButton *showAll_btn_;
	QWidget *slots_;
	QWidget *twitchSlot_, *youtubeSlot_;
	QLabel *twitchEmpty_, *youtubeEmpty_;
	QComboBox *track_;
	QLabel *splitInfo_, *splitWarnings_;
	QLabel *empty_;
	QMenu *menu_ = nullptr;
	QLabel *dropHint_;
	LaneMeter *meterBar_;
	double meter_ = 0;
	class QTimer *springTimer_;
	bool settingTrack_ = false, last_ = false;
};

} // namespace fdr
