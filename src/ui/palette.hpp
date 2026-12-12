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
// The Sources palette beside the lanes: every audio source once, with the fader it's on ("2 Game",
// "Everything else", NEW). Show picks Sources (the default), Tracks (OBS's audio tracks 1–6, each
// opening to the sources ticked for it; a track is shown, never moved) or All, or narrows the
// sources to New, On faders or Everything else, each with its count (NEW sources are counted
// inside Everything else, so the counts add up). Search matches names and scenes, and a track by
// its sources. Select several with Ctrl/Shift, then Move to…, a number key or a drag.
#pragma once
#include "model.hpp"

#include <QSet>
#include <QTreeView>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSortFilterProxyModel;
class QAbstractItemView;

namespace fdr {

class SourcesModel;

class SourcesView : public QTreeView {
	Q_OBJECT

public:
	using QTreeView::QTreeView;

signals:
	void dragStarted();
	void dragFinished();

protected:
	void startDrag(Qt::DropActions supported) override;
};

class SourcesPalette : public QWidget {
	Q_OBJECT

public:
	explicit SourcesPalette(QWidget *parent = nullptr);
	void setSnapshot(const Snapshot &s);

	int visibleRows() const;
	QString faderText(const QString &uuid) const;
	QStringList selectedUuids() const;
	void select(const QStringList &uuids);
	void clearSelection();
	QAbstractItemView *view() const;
	QLineEdit *searchField() const { return search_; }
	// Show's Sources, Tracks or All ("sources", "tracks", "all"), kept with the window. A status
	// filter (New, On faders, Everything else) is for now: it's kept as "sources".
	QString showKind() const;
	void setShowKind(const QString &kind);

signals:
	void moveMenuRequested(const QStringList &uuids, const QPoint &globalPos);
	void selectionChanged();
	void dragStarted();
	void dragFinished();
	void showChanged(); // Sources, Tracks or All picked: the window keeps it

private:
	void applyFilter();
	void updateSelectionBar();
	void selectRows(const QStringList &ids);

	SourcesModel *model_;
	QSortFilterProxyModel *proxy_;
	QTreeView *view_;
	QLineEdit *search_;
	QComboBox *show_;
	QLabel *title_, *selectedCount_;
	QWidget *selectionBar_;
	int newCount_ = 0, onFaders_ = 0, rest_ = 0, all_ = 0;
	int showMode_ = 0, baseMode_ = 0; // palette.cpp's Show: now, and Sources/Tracks/All (kept)
	QSet<int> openTracks_;
};

} // namespace fdr
