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

#include <QAbstractItemModel>
#include <QComboBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QLabel>
#include <QSet>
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

enum Role { UuidRole = Qt::UserRole + 1, NewRole, LaneRole, ScenesRole, TrackRole, RowIdRole };
// Show: Sources, Tracks or All (kept with the window), then the status filters, which list sources.
enum Show { ShowSources, ShowTracks, ShowAll, ShowNew, ShowOnFaders, ShowRest };
constexpr int TRACKS = 6;

// The rows: OBS's audio tracks 1–6, each opening to the sources ticked for it, then every source
// (the list shows the sources first: SourcesFilter::lessThan). A track is picked, moved and
// dragged like a source, and the TRACK goes on the fader ("track:N", placement.h): it brings the
// never-placed sources ticked for it. A source under a track is that source.
// Top-level rows have internalId 0; a source under Track N has internalId N.
class SourcesModel : public QAbstractItemModel {
public:
	using QAbstractItemModel::QAbstractItemModel;

	struct Track {
		QVector<Source> members;
		bool stream = false, twitch = false, youtube = false;
		QString onFader; // "3 Music" while the track is on a fader, else ""
	};

	void set(const Snapshot &s)
	{
		beginResetModel();
		sources_ = s.sources;
		std::stable_sort(sources_.begin(), sources_.end(), [](const Source &a, const Source &b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
		for (int t = 0; t < TRACKS; t++) {
			Track &k = tracks_[t];
			k = Track();
			// The stream's track carries both platforms, or Twitch's side when a fader is split.
			k.stream = t + 1 == s.streamTrack && !s.split.on;
			k.twitch = t + 1 == s.streamTrack && s.split.on;
			k.youtube = s.split.on && t + 1 == s.split.track;
			if (const TrackFader *tf = s.trackFader(t + 1))
				k.onFader = tf->lane >= 0 ? QStringLiteral("%1 %2%3").arg(tf->lane + 1).arg(tf->fader, tf->state == QLatin1String("locked") ? QStringLiteral(" (locked)") : QString())
							  : QStringLiteral("%1 (gone)").arg(tf->fader);
			for (const auto &src : sources_)
				if (src.tracks & (1 << t))
					k.members.push_back(src);
		}
		faders_ = s.faders;
		notInStream_.clear();
		for (const auto &src : sources_)
			if (!s.inStream(src))
				notInStream_.insert(src.uuid);
		endResetModel();
	}
	void setMode(int mode)
	{
		if (mode == mode_)
			return;
		mode_ = mode;
		emit headerDataChanged(Qt::Horizontal, 0, 1);
	}
	QString faderText(const Source &s) const
	{
		const bool heard = !notInStream_.contains(s.uuid);
		if (s.lane >= 0 && s.lane < faders_.size())
			return QStringLiteral("%1 %2%3%4%5").arg(s.lane + 1).arg(faders_[s.lane].name, faders_[s.lane].locked ? QStringLiteral(" (locked)") : QString(),
									       s.viaTrack > 0 ? QStringLiteral(" · Track %1 · NEW").arg(s.viaTrack) : QString(),
									       heard ? QString() : QStringLiteral(" · not in stream"));
		// Everything else is the stream's track minus the faders: a source the stream doesn't carry isn't in it.
		const QString where = heard ? QStringLiteral("Everything else") : QStringLiteral("Not in your stream");
		return s.isNew() ? where + QStringLiteral(" · NEW") : where;
	}
	const Source *find(const QString &uuid) const
	{
		for (const auto &s : sources_)
			if (s.uuid == uuid)
				return &s;
		return nullptr;
	}
	// Every row with this id ("track:N", "track:N/<uuid>" or a source's uuid), and for a plain
	// uuid also the source under each track (where it's listed when Show is Tracks).
	QModelIndexList indexesFor(const QString &id) const
	{
		QModelIndexList out;
		if (id.startsWith(QLatin1String("track:"))) {
			const int slash = id.indexOf(QLatin1Char('/'));
			const int t = id.mid(6, slash < 0 ? -1 : slash - 6).toInt();
			if (t < 1 || t > TRACKS)
				return out;
			if (slash < 0)
				return {index(t - 1, 0)};
			const QString uuid = id.mid(slash + 1);
			for (int r = 0; r < tracks_[t - 1].members.size(); r++)
				if (tracks_[t - 1].members[r].uuid == uuid)
					out << index(r, 0, index(t - 1, 0));
			return out;
		}
		for (int r = 0; r < sources_.size(); r++)
			if (sources_[r].uuid == id)
				out << index(TRACKS + r, 0);
		for (int t = 0; t < TRACKS; t++)
			for (int r = 0; r < tracks_[t].members.size(); r++)
				if (tracks_[t].members[r].uuid == id)
					out << index(r, 0, index(t, 0));
		return out;
	}
	static QString count(int n) { return n == 0 ? QStringLiteral("no sources") : n == 1 ? QStringLiteral("1 source") : QStringLiteral("%1 sources").arg(n); }

	QModelIndex index(int row, int column, const QModelIndex &parent = {}) const override
	{
		if (!hasIndex(row, column, parent))
			return {};
		return createIndex(row, column, quintptr(parent.isValid() ? parent.row() + 1 : 0));
	}
	QModelIndex parent(const QModelIndex &child) const override
	{
		if (!child.isValid() || child.internalId() == 0)
			return {};
		return createIndex(int(child.internalId()) - 1, 0, quintptr(0));
	}
	int rowCount(const QModelIndex &parent = {}) const override
	{
		if (!parent.isValid())
			return TRACKS + int(sources_.size());
		if (parent.internalId() == 0 && parent.row() < TRACKS && parent.column() == 0)
			return int(tracks_[parent.row()].members.size());
		return 0;
	}
	int columnCount(const QModelIndex & = {}) const override { return 2; }
	QVariant headerData(int section, Qt::Orientation o, int role) const override
	{
		if (o != Qt::Horizontal || role != Qt::DisplayRole)
			return {};
		if (section == 1)
			return QStringLiteral("Fader");
		return mode_ == ShowTracks ? QStringLiteral("Track and its sources") : mode_ == ShowAll ? QStringLiteral("Source or track") : QStringLiteral("Source");
	}
	QVariant data(const QModelIndex &index, int role) const override
	{
		if (!index.isValid())
			return {};
		const bool top = index.internalId() == 0;
		if (top && index.row() < TRACKS)
			return trackData(index.row() + 1, index.column(), role);
		const Source &s = top ? sources_[index.row() - TRACKS] : tracks_[index.internalId() - 1].members[index.row()];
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
		case RowIdRole:
			return top ? s.uuid : QStringLiteral("track:%1/%2").arg(index.internalId()).arg(s.uuid);
		case NewRole:
			return s.isNew();
		case LaneRole:
			return s.lane;
		case ScenesRole:
			return s.scenes.join(QLatin1Char('\n'));
		case TrackRole:
			return 0;
		default:
			return {};
		}
	}
	Qt::ItemFlags flags(const QModelIndex &index) const override
	{
		return QAbstractItemModel::flags(index) | Qt::ItemIsDragEnabled; // a track moves like a source
	}
	QStringList mimeTypes() const override { return {QString::fromLatin1(SOURCES_MIME)}; }
	QMimeData *mimeData(const QModelIndexList &indexes) const override
	{
		// In list order (as number keys and Move to… take them), each source once.
		QModelIndexList rows;
		for (const auto &i : indexes)
			if (i.column() == 0)
				rows << i;
		auto key = [](const QModelIndex &i) { return i.parent().isValid() ? qMakePair(i.parent().row(), i.row()) : qMakePair(i.row(), -1); };
		std::sort(rows.begin(), rows.end(), [&](const QModelIndex &a, const QModelIndex &b) { return key(a) < key(b); });
		QStringList uuids;
		for (const auto &i : rows) {
			const QString u = i.data(UuidRole).toString();
			if (!u.isEmpty() && !uuids.contains(u))
				uuids << u;
		}
		return sourcesMimeData(uuids);
	}
	// Copy, as far as Qt is concerned: after a "move" a list view removes the dragged rows itself.
	Qt::DropActions supportedDragActions() const override { return Qt::CopyAction; }

private:
	QVariant trackData(int t, int column, int role) const
	{
		const Track &k = tracks_[t - 1];
		QStringList names;
		for (const auto &m : k.members)
			names << m.name;
		const QString marks = QStringLiteral("%1%2%3").arg(k.stream ? QStringLiteral(" · stream") : QString(), k.twitch ? QStringLiteral(" · Twitch") : QString(),
								   k.youtube ? QStringLiteral(" · YouTube") : QString());
		switch (role) {
		case Qt::DisplayRole:
			return column == 0 ? QStringLiteral("Track %1%2 · %3").arg(t).arg(marks, count(int(k.members.size()))) : k.onFader; // the fader the track is on

		case Qt::ForegroundRole:
			if (k.members.isEmpty())
				return QGuiApplication::palette().brush(QPalette::Disabled, QPalette::Text); // nothing on it
			return {};
		case Qt::ToolTipRole:
			return QStringLiteral("OBS Track %1: %2.\nMove it onto a fader and the track goes there: sources ticked for it that you haven't placed play on that fader (NEW until you look at them). A source you placed stays put.")
				.arg(t)
				.arg(k.members.isEmpty() ? QStringLiteral("no source is ticked for it") : names.join(QStringLiteral(", ")));
		case Qt::AccessibleTextRole:
			return QStringLiteral("Track %1%2%3%4, %5%6").arg(t).arg(k.stream ? QStringLiteral(", the stream's track") : QString(), k.twitch ? QStringLiteral(", Twitch's track") : QString(),
									      k.youtube ? QStringLiteral(", YouTube's track") : QString(), count(int(k.members.size())),
									      k.onFader.isEmpty() ? QString() : QStringLiteral(", on ") + k.onFader);
		case Qt::AccessibleDescriptionRole:
			return names.join(QStringLiteral(", "));
		case RowIdRole:
		case UuidRole:
			return QStringLiteral("track:%1").arg(t); // what moves: the track itself
		case TrackRole:
			return t;
		case ScenesRole:
			return names.join(QLatin1Char('\n')); // search finds a track by its sources
		case LaneRole:
			return -2;
		case NewRole:
			return false;
		default:
			return {};
		}
	}

	QVector<Source> sources_;
	Track tracks_[TRACKS];
	QVector<Fader> faders_;
	QSet<QString> notInStream_; // uuids of the sources the stream doesn't carry (Snapshot::inStream)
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
		// A track with nothing on it is drawn as the theme draws disabled text (OBS's style
		// sheets colour items themselves, over a model's colour).
		if (index.data(TrackRole).toInt() > 0 && !index.model()->hasChildren(index.siblingAtColumn(0)))
			option->state &= ~QStyle::State_Enabled;
		if (index.column() == 0)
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
	// All lists the sources first, then the six tracks (Josh, Dec 8); otherwise the model's order.
	bool lessThan(const QModelIndex &l, const QModelIndex &r) const override
	{
		if (!l.parent().isValid()) {
			const bool lt = l.data(TrackRole).toInt() > 0, rt = r.data(TrackRole).toInt() > 0;
			if (lt != rt)
				return rt;
		}
		return l.row() < r.row();
	}
	bool matches(const QModelIndex &i) const
	{
		return text.isEmpty() || i.data(Qt::DisplayRole).toString().contains(text, Qt::CaseInsensitive) || i.data(ScenesRole).toString().contains(text, Qt::CaseInsensitive);
	}
	bool filterAcceptsRow(int row, const QModelIndex &parent) const override
	{
		const QModelIndex i = sourceModel()->index(row, 0, parent);
		if (parent.isValid()) // a source under a track: all of them, or those the search finds
			return text.isEmpty() || parent.data(Qt::DisplayRole).toString().contains(text, Qt::CaseInsensitive) || matches(i);
		if (i.data(TrackRole).toInt() > 0)
			return (show == ShowTracks || show == ShowAll) && matches(i);
		if (show == ShowTracks)
			return false; // Tracks lists tracks; Sources, All and the status filters list sources
		const int lane = i.data(LaneRole).toInt();
		if (show == ShowNew && !i.data(NewRole).toBool())
			return false;
		if (show == ShowOnFaders && lane < 0)
			return false;
		if (show == ShowRest && lane >= 0)
			return false;
		return matches(i);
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
	show_->setAccessibleName(QStringLiteral("Show"));
	show_->setToolTip(QStringLiteral("Sources: your audio sources.\nTracks: OBS's audio tracks 1–6; open one to see the sources ticked for it.\nAll: both.\nNew, On faders and Everything else narrow the sources."));
	connect(show_, &QComboBox::currentIndexChanged, this, [this](int index) {
		if (index < 0)
			return;
		showMode_ = show_->itemData(index).toInt();
		applyFilter();
		// Sources, Tracks or All is kept with the window; a status filter is for now and doesn't
		// replace it.
		if (showMode_ <= ShowAll && showMode_ != baseMode_) {
			baseMode_ = showMode_;
			emit showChanged();
		}
	});
	showRow->addWidget(show_, 1);
	v->addLayout(showRow);

	model_ = new SourcesModel(this);
	auto *proxy = new SourcesFilter(this);
	proxy->setSourceModel(model_);
	proxy->sort(0); // sources before tracks in All (SourcesFilter::lessThan); kept as the model changes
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
	view_->setItemDelegate(new CheckDelegate(view_));
	view_->setDragDropMode(QAbstractItemView::DragOnly);
	view_->setDefaultDropAction(Qt::CopyAction);
	view_->setContextMenuPolicy(Qt::CustomContextMenu);
	view_->setAccessibleName(QStringLiteral("Sources"));
	view_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
	view_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
	view_->header()->setStretchLastSection(false);
	connect(view_, &QWidget::customContextMenuRequested, this, [this](const QPoint &at) {
		if (!selectedUuids().isEmpty())
			emit moveMenuRequested(selectedUuids(), view_->viewport()->mapToGlobal(at));
	});
	// Which tracks are open survives a refresh (the model is rebuilt each time).
	connect(view_, &QTreeView::expanded, this, [this](const QModelIndex &i) {
		if (const int t = i.data(TrackRole).toInt())
			openTracks_.insert(t);
	});
	connect(view_, &QTreeView::collapsed, this, [this](const QModelIndex &i) { openTracks_.remove(i.data(TrackRole).toInt()); });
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
	// What was picked and where the cursor was, by row (a source, or a source under a track).
	QStringList keep;
	for (const auto &i : view_->selectionModel()->selectedRows(0))
		keep << i.data(RowIdRole).toString();
	const QString current = view_->currentIndex().data(RowIdRole).toString();
	model_->set(s);
	all_ = int(s.sources.size());
	newCount_ = s.newCount();
	onFaders_ = all_ - s.countIn(-1);
	rest_ = s.countIn(-1);
	const QSignalBlocker block(show_);
	show_->clear();
	show_->addItem(QStringLiteral("Sources (%1)").arg(all_), ShowSources);
	show_->addItem(QStringLiteral("Tracks"), ShowTracks);
	show_->addItem(QStringLiteral("All"), ShowAll);
	show_->insertSeparator(show_->count());
	show_->addItem(QStringLiteral("New (%1)").arg(newCount_), ShowNew);
	show_->addItem(QStringLiteral("On faders (%1)").arg(onFaders_), ShowOnFaders);
	show_->addItem(QStringLiteral("Everything else (%1)").arg(rest_), ShowRest);
	show_->setCurrentIndex(std::max(0, show_->findData(showMode_)));
	applyFilter();
	selectRows(keep);
	for (const auto &i : model_->indexesFor(current)) {
		const QModelIndex p = proxy_->mapFromSource(i);
		if (p.isValid()) {
			view_->selectionModel()->setCurrentIndex(p, QItemSelectionModel::NoUpdate);
			break;
		}
	}
}

void SourcesPalette::applyFilter()
{
	auto *f = static_cast<SourcesFilter *>(proxy_);
	f->text = search_->text().trimmed();
	f->show = showMode_;
	model_->setMode(showMode_);
	f->refilter();
	const bool tracks = showMode_ == ShowTracks || showMode_ == ShowAll;
	view_->setRootIsDecorated(tracks);
	for (const int t : openTracks_)
		view_->expand(proxy_->mapFromSource(model_->index(t - 1, 0)));
	const QString what = showMode_ == ShowTracks ? QStringLiteral("Tracks") : showMode_ == ShowAll ? QStringLiteral("Sources and tracks") : QStringLiteral("Sources");
	title_->setText(showMode_ == ShowTracks || showMode_ == ShowAll ? what : QStringLiteral("Sources  %1").arg(all_));
	view_->setAccessibleName(what);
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
	// In list order, each source once (it may be picked under two tracks).
	QModelIndexList rows = view_->selectionModel()->selectedRows(0);
	auto key = [](const QModelIndex &i) { return i.parent().isValid() ? qMakePair(i.parent().row(), i.row()) : qMakePair(i.row(), -1); };
	std::sort(rows.begin(), rows.end(), [&](const QModelIndex &a, const QModelIndex &b) { return key(a) < key(b); });
	QStringList out;
	for (const auto &i : rows) {
		const QString u = i.data(UuidRole).toString();
		if (!u.isEmpty() && !out.contains(u))
			out << u;
	}
	return out;
}

QString SourcesPalette::showKind() const
{
	return baseMode_ == ShowTracks ? QStringLiteral("tracks") : baseMode_ == ShowAll ? QStringLiteral("all") : QStringLiteral("sources");
}

void SourcesPalette::setShowKind(const QString &kind)
{
	baseMode_ = showMode_ = kind == QLatin1String("tracks") ? ShowTracks : kind == QLatin1String("all") ? ShowAll : ShowSources;
	const QSignalBlocker block(show_);
	show_->setCurrentIndex(std::max(0, show_->findData(showMode_)));
	applyFilter();
}

void SourcesPalette::select(const QStringList &uuids)
{
	selectRows(uuids);
}

// Rows by id: a source's uuid (where it's listed now: at the top, else under a track),
// "track:N" for a track, "track:N/<uuid>" for a source under a track.
void SourcesPalette::selectRows(const QStringList &ids)
{
	QItemSelection sel;
	for (const auto &id : ids)
		for (const auto &i : model_->indexesFor(id)) {
			const QModelIndex p = proxy_->mapFromSource(i);
			if (p.isValid() && (p.flags() & Qt::ItemIsSelectable)) {
				sel.select(p, p.siblingAtColumn(1));
				break;
			}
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
