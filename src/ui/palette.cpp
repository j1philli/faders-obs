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
#include "palette.hpp"
#include "dragdrop.hpp"

#include <QAbstractTableModel>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QStyledItemDelegate>
#include <QTreeView>
#include <QVBoxLayout>

namespace fdr {

// Says when a drag from the list starts and ends: while it's on, the window doesn't rebuild the
// list under it (QDrag::exec runs its own event loop).
void SourcesView::startDrag(Qt::DropActions supported)
{
	emit dragStarted();
	QTreeView::startDrag(supported);
	emit dragFinished();
}

enum Role { UuidRole = Qt::UserRole + 1, NewRole, LaneRole, ScenesRole, TrackRole, MembersRole };
// Show: Sources, Tracks or All (kept with the window), then the status filters, which list sources.
enum Show { ShowSources, ShowTracks, ShowAll, ShowNew, ShowOnFaders, ShowRest };

// A row: an audio source, or one of OBS's audio tracks 1–6 with the sources ticked for it. A track
// is a way to pick its sources (moving it moves them, once); nothing is placed by track.
struct Row {
	int track = 0; // 1–6, or 0 for a source
	Source src;
	QStringList members, memberNames; // a track's sources, by name
	bool stream = false, youtube = false;
};

class SourcesModel : public QAbstractTableModel {
public:
	using QAbstractTableModel::QAbstractTableModel;

	void set(const Snapshot &s)
	{
		beginResetModel();
		rows_.clear();
		QVector<Source> sorted = s.sources;
		std::stable_sort(sorted.begin(), sorted.end(), [](const Source &a, const Source &b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
		for (int t = 1; t <= 6; t++) {
			Row r;
			r.track = t;
			r.stream = t == s.streamTrack;
			r.youtube = !s.split.fader.isEmpty() && t == s.split.track;
			for (const auto &src : sorted)
				if (src.tracks & (1 << (t - 1))) {
					r.members << src.uuid;
					r.memberNames << src.name;
				}
			rows_.push_back(r);
		}
		for (const auto &src : sorted) {
			Row r;
			r.src = src;
			rows_.push_back(r);
		}
		faders_ = s.faders;
		endResetModel();
	}
	QString faderText(const Source &s) const
	{
		if (s.lane >= 0 && s.lane < faders_.size())
			return QStringLiteral("%1 %2%3").arg(s.lane + 1).arg(faders_[s.lane].name, faders_[s.lane].locked ? QStringLiteral(" (locked)") : QString());
		return s.isNew() ? QStringLiteral("Everything else · NEW") : QStringLiteral("Everything else");
	}
	const Source *find(const QString &uuid) const
	{
		for (const auto &r : rows_)
			if (!r.track && r.src.uuid == uuid)
				return &r.src;
		return nullptr;
	}
	int row(const QString &uuid) const
	{
		for (int i = 0; i < rows_.size(); i++)
			if (idOf(rows_[i]) == uuid)
				return i;
		return -1;
	}
	static QString idOf(const Row &r) { return r.track ? QStringLiteral("track:%1").arg(r.track) : r.src.uuid; }
	static QString trackTitle(const Row &r)
	{
		QString t = QStringLiteral("Track %1").arg(r.track);
		if (r.stream)
			t += QStringLiteral(" · stream");
		if (r.youtube)
			t += QStringLiteral(" · YouTube");
		return t;
	}
	static QString count(int n) { return n == 0 ? QStringLiteral("no sources") : n == 1 ? QStringLiteral("1 source") : QStringLiteral("%1 sources").arg(n); }

	int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(rows_.size()); }
	int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : 2; }
	QVariant headerData(int section, Qt::Orientation o, int role) const override
	{
		if (o != Qt::Horizontal || role != Qt::DisplayRole)
			return {};
		if (mode_ == ShowTracks)
			return section == 0 ? QStringLiteral("Track") : QStringLiteral("Sources");
		return section == 0 ? (mode_ == ShowAll ? QStringLiteral("Source or track") : QStringLiteral("Source")) : QStringLiteral("Fader");
	}
	// What the columns are called follows Show (a track's second column is its sources).
	void setMode(int mode)
	{
		if (mode == mode_)
			return;
		mode_ = mode;
		emit headerDataChanged(Qt::Horizontal, 0, 1);
	}
	QVariant data(const QModelIndex &index, int role) const override
	{
		if (!index.isValid() || index.row() >= rows_.size())
			return {};
		const Row &r = rows_[index.row()];
		if (r.track) {
			switch (role) {
			case Qt::DisplayRole:
				return index.column() == 0 ? trackTitle(r) : count(int(r.members.size()));
			case Qt::ToolTipRole:
				return r.members.isEmpty() ? QStringLiteral("OBS Track %1: no audio source is ticked for it.").arg(r.track)
							   : QStringLiteral("OBS Track %1: %2\nMoving it moves these sources, once. Nothing follows the track later.").arg(r.track).arg(r.memberNames.join(QStringLiteral(", ")));
			case Qt::AccessibleTextRole:
				return QStringLiteral("Track %1%2%3, %4%5").arg(r.track).arg(r.stream ? QStringLiteral(", the stream's track") : QString(), r.youtube ? QStringLiteral(", YouTube's track") : QString(),
										 count(int(r.members.size())), r.members.isEmpty() ? QString() : QStringLiteral(": ") + r.memberNames.join(QStringLiteral(", ")));
			case UuidRole:
				return idOf(r);
			case TrackRole:
				return r.track;
			case MembersRole:
				return r.members;
			case ScenesRole:
				return r.memberNames.join(QLatin1Char('\n')); // search finds a track by its sources
			case LaneRole:
				return -2;
			case NewRole:
				return false;
			default:
				return {};
			}
		}
		const Source &s = r.src;
		switch (role) {
		case Qt::DisplayRole:
			if (index.column() == 0)
				return s.isNew() ? QStringLiteral("%1  NEW").arg(s.name) : s.name;
			return faderText(s);
		case Qt::ToolTipRole:
			return QStringLiteral("%1\n%2%3").arg(s.name, s.kindName, s.scenes.isEmpty() ? QString() : QStringLiteral(" · in ") + s.scenes.join(QStringLiteral(", ")));
		case Qt::AccessibleTextRole:
			return QStringLiteral("%1, %2").arg(s.name, faderText(s));
		case UuidRole:
			return s.uuid;
		case NewRole:
			return s.isNew();
		case LaneRole:
			return s.lane;
		case ScenesRole:
			return s.scenes.join(QLatin1Char('\n'));
		case TrackRole:
			return 0;
		case MembersRole:
			return QStringList{s.uuid};
		default:
			return {};
		}
	}
	Qt::ItemFlags flags(const QModelIndex &index) const override
	{
		if (index.isValid() && index.row() < rows_.size() && rows_[index.row()].track && rows_[index.row()].members.isEmpty())
			return Qt::ItemIsEnabled; // a track with nothing on it: nothing to pick
		return QAbstractTableModel::flags(index) | Qt::ItemIsDragEnabled;
	}
	QStringList mimeTypes() const override { return {QString::fromLatin1(SOURCES_MIME)}; }
	QMimeData *mimeData(const QModelIndexList &indexes) const override
	{
		QStringList uuids;
		for (const auto &i : indexes)
			if (i.column() == 0)
				for (const auto &u : i.data(MembersRole).toStringList()) // a track: its sources
					if (!uuids.contains(u))
						uuids << u;
		return sourcesMimeData(uuids);
	}
	// Copy, as far as Qt is concerned: after a "move" a list view removes the dragged rows itself.
	Qt::DropActions supportedDragActions() const override { return Qt::CopyAction; }

private:
	QVector<Row> rows_;
	QVector<Fader> faders_;
	int mode_ = ShowSources;
};

// Selected rows show a ✓ as well as the fill, so selection never depends on colour (c-refined-1).
class CheckDelegate : public QStyledItemDelegate {
public:
	using QStyledItemDelegate::QStyledItemDelegate;

protected:
	void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
	{
		QStyledItemDelegate::initStyleOption(option, index);
		option->text = (option->state & QStyle::State_Selected ? QStringLiteral("✓  ") : QStringLiteral("    ")) + option->text;
	}
};

class SourcesFilter : public QSortFilterProxyModel {
public:
	using QSortFilterProxyModel::QSortFilterProxyModel;
	QString text;
	int show = ShowSources;
	void refilter()
	{
		beginFilterChange(); // Qt 6.10+: replaces invalidateFilter()
		endFilterChange(QSortFilterProxyModel::Direction::Rows);
	}

protected:
	bool filterAcceptsRow(int row, const QModelIndex &parent) const override
	{
		const QModelIndex i = sourceModel()->index(row, 0, parent);
		const bool track = i.data(TrackRole).toInt() > 0;
		if (track != (show == ShowTracks) && show != ShowAll)
			return false; // Tracks lists tracks; Sources and the status filters list sources
		const int lane = i.data(LaneRole).toInt();
		if (show == ShowNew && !i.data(NewRole).toBool())
			return false;
		if (show == ShowOnFaders && lane < 0)
			return false;
		if (show == ShowRest && lane >= 0)
			return false;
		if (text.isEmpty())
			return true;
		return i.data(Qt::DisplayRole).toString().contains(text, Qt::CaseInsensitive) || i.data(ScenesRole).toString().contains(text, Qt::CaseInsensitive);
	}
};

SourcesPalette::SourcesPalette(QWidget *parent) : QWidget(parent)
{
	setObjectName(QStringLiteral("palette"));
	auto *v = new QVBoxLayout(this);
	v->setContentsMargins(0, 0, 0, 0);
	v->setSpacing(6);
	title_ = new QLabel(this);
	QFont f = title_->font();
	f.setBold(true);
	title_->setFont(f);
	v->addWidget(title_);
	search_ = new QLineEdit(this);
	search_->setObjectName(QStringLiteral("search"));
	search_->setPlaceholderText(QStringLiteral("Search sources or scenes…  (%1)").arg(QKeySequence(QKeySequence::Find).toString(QKeySequence::NativeText)));
	search_->setClearButtonEnabled(true);
	search_->setAccessibleName(QStringLiteral("Search sources or scenes"));
	connect(search_, &QLineEdit::textChanged, this, &SourcesPalette::applyFilter);
	v->addWidget(search_);
	auto *showRow = new QHBoxLayout;
	showRow->addWidget(new QLabel(QStringLiteral("Show"), this));
	show_ = new QComboBox(this);
	show_->setObjectName(QStringLiteral("show"));
	show_->setAccessibleName(QStringLiteral("Show sources, tracks or both"));
	show_->setToolTip(QStringLiteral("Sources: your audio sources. Tracks: OBS's audio tracks 1–6, each with the sources ticked for it (moving a track moves those sources, once). All: both."));
	connect(show_, &QComboBox::currentIndexChanged, this, [this](int index) {
		if (index < 0)
			return;
		showMode_ = show_->itemData(index).toInt();
		applyFilter();
		emit showChanged();
	});
	showRow->addWidget(show_, 1);
	v->addLayout(showRow);

	model_ = new SourcesModel(this);
	auto *proxy = new SourcesFilter(this);
	proxy->setSourceModel(model_);
	proxy_ = proxy;
	view_ = new SourcesView(this);
	connect(static_cast<SourcesView *>(view_), &SourcesView::dragStarted, this, &SourcesPalette::dragStarted);
	connect(static_cast<SourcesView *>(view_), &SourcesView::dragFinished, this, &SourcesPalette::dragFinished);
	view_->setObjectName(QStringLiteral("sourcesList"));
	view_->setModel(proxy_);
	view_->setRootIsDecorated(false);
	view_->setUniformRowHeights(true); // hundreds of rows stay cheap
	view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
	view_->setSelectionBehavior(QAbstractItemView::SelectRows);
	view_->setDragEnabled(true);
	view_->setItemDelegateForColumn(0, new CheckDelegate(view_));
	view_->setDragDropMode(QAbstractItemView::DragOnly);
	view_->setDefaultDropAction(Qt::CopyAction);
	view_->setContextMenuPolicy(Qt::CustomContextMenu);
	view_->setAccessibleName(QStringLiteral("Sources"));
	view_->header()->setStretchLastSection(true);
	view_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
	view_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
	view_->header()->setStretchLastSection(false);
	connect(view_, &QWidget::customContextMenuRequested, this, [this](const QPoint &at) {
		if (!selectedUuids().isEmpty())
			emit moveMenuRequested(selectedUuids(), view_->viewport()->mapToGlobal(at));
	});
	connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
		updateSelectionBar();
		emit selectionChanged();
	});
	v->addWidget(view_, 1);

	selectionBar_ = new QFrame(this);
	auto *sb = new QHBoxLayout(selectionBar_);
	sb->setContentsMargins(8, 4, 8, 4);
	selectedCount_ = new QLabel(selectionBar_);
	selectedCount_->setObjectName(QStringLiteral("selectedCount"));
	QFont bold = selectedCount_->font();
	bold.setBold(true);
	selectedCount_->setFont(bold);
	sb->addWidget(selectedCount_, 1);
	auto *moveTo = new QPushButton(QStringLiteral("Move to…"), selectionBar_);
	moveTo->setObjectName(QStringLiteral("paletteMoveTo"));
	moveTo->setAutoDefault(false);
	connect(moveTo, &QPushButton::clicked, this, [this, moveTo] { emit moveMenuRequested(selectedUuids(), moveTo->mapToGlobal(QPoint(0, moveTo->height()))); });
	sb->addWidget(moveTo);
	auto *clear = new QPushButton(QStringLiteral("Clear"), selectionBar_);
	clear->setObjectName(QStringLiteral("paletteClear"));
	clear->setAutoDefault(false);
	connect(clear, &QPushButton::clicked, this, &SourcesPalette::clearSelection);
	sb->addWidget(clear);
	selectionBar_->hide();
	v->addWidget(selectionBar_);
	auto *keys = new QLabel(QStringLiteral("Keys: 1–8 move · 0 Everything else · M menu"), this);
	keys->setProperty("muted", true);
	v->addWidget(keys);
	setMinimumWidth(280);
}

void SourcesPalette::setSnapshot(const Snapshot &s)
{
	const QStringList keep = selectedUuids();
	const QString current = view_->currentIndex().data(UuidRole).toString();
	model_->set(s);
	all_ = int(s.sources.size());
	newCount_ = s.newCount();
	onFaders_ = all_ - s.countIn(-1);
	rest_ = s.countIn(-1);
	title_->setText(QStringLiteral("Sources  %1").arg(all_));
	const QSignalBlocker block(show_);
	show_->clear();
	show_->addItem(QStringLiteral("Sources (%1)").arg(all_), ShowSources);
	show_->addItem(QStringLiteral("Tracks (6)"), ShowTracks);
	show_->addItem(QStringLiteral("All (%1)").arg(all_ + 6), ShowAll);
	show_->insertSeparator(show_->count());
	show_->addItem(QStringLiteral("New (%1)").arg(newCount_), ShowNew);
	show_->addItem(QStringLiteral("On faders (%1)").arg(onFaders_), ShowOnFaders);
	show_->addItem(QStringLiteral("Everything else (%1)").arg(rest_), ShowRest);
	show_->setCurrentIndex(std::max(0, show_->findData(showMode_)));
	applyFilter();
	select(keep);
	const int cur = model_->row(current);
	if (cur >= 0)
		view_->selectionModel()->setCurrentIndex(proxy_->mapFromSource(model_->index(cur, 0)), QItemSelectionModel::NoUpdate);
}

void SourcesPalette::applyFilter()
{
	auto *f = static_cast<SourcesFilter *>(proxy_);
	f->text = search_->text().trimmed();
	f->show = showMode_;
	model_->setMode(showMode_);
	f->refilter();
	updateSelectionBar();
}

int SourcesPalette::visibleRows() const
{
	return proxy_->rowCount();
}

QString SourcesPalette::faderText(const QString &uuid) const
{
	const Source *s = model_->find(uuid);
	return s ? model_->faderText(*s) : QString();
}

QStringList SourcesPalette::selectedUuids() const
{
	// A selected track stands for the sources ticked for it now.
	QStringList out;
	QModelIndexList rows = view_->selectionModel()->selectedRows(0);
	std::sort(rows.begin(), rows.end(), [](const QModelIndex &a, const QModelIndex &b) { return a.row() < b.row(); });
	for (const auto &i : rows)
		for (const auto &u : i.data(MembersRole).toStringList())
			if (!out.contains(u))
				out << u;
	return out;
}

QString SourcesPalette::showKind() const
{
	return showMode_ == ShowTracks ? QStringLiteral("tracks") : showMode_ == ShowAll ? QStringLiteral("all") : QStringLiteral("sources");
}

void SourcesPalette::setShowKind(const QString &kind)
{
	showMode_ = kind == QLatin1String("tracks") ? ShowTracks : kind == QLatin1String("all") ? ShowAll : ShowSources;
	const QSignalBlocker block(show_);
	show_->setCurrentIndex(std::max(0, show_->findData(showMode_)));
	applyFilter();
}

void SourcesPalette::select(const QStringList &uuids)
{
	QItemSelection sel;
	for (const auto &u : uuids) {
		const int r = model_->row(u);
		if (r < 0)
			continue;
		const QModelIndex i = proxy_->mapFromSource(model_->index(r, 0));
		if (i.isValid())
			sel.select(i, i.siblingAtColumn(1));
	}
	view_->selectionModel()->select(sel, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
	if (!sel.isEmpty())
		view_->selectionModel()->setCurrentIndex(sel.indexes().first(), QItemSelectionModel::NoUpdate);
	updateSelectionBar();
}

void SourcesPalette::clearSelection()
{
	view_->selectionModel()->clearSelection();
	updateSelectionBar();
}

QAbstractItemView *SourcesPalette::view() const
{
	return view_;
}

void SourcesPalette::updateSelectionBar()
{
	const int n = int(selectedUuids().size());
	selectedCount_->setText(QStringLiteral("%1 selected").arg(n));
	selectionBar_->setVisible(n > 1);
}

} // namespace fdr
