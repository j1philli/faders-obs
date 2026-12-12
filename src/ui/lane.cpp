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
#include "lane.hpp"
#include "chip.hpp"
#include "flowlayout.hpp"
#include "dragdrop.hpp"
#include "meter.hpp"
#include "theme.hpp"

#include <QAccessible>
#include <QAccessibleWidget>
#include <QDragEnterEvent>
#include <QMimeData>

#include <QAction>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include "window.hpp"
#include <QVBoxLayout>

namespace fdr {

// A lane's level: a slim bar in its header (what this lane sends to viewers). It has a name and a
// tooltip in dB, so it isn't colour alone, and it doesn't announce itself as it moves.
class LaneMeter : public QWidget {
public:
	explicit LaneMeter(QWidget *parent) : QWidget(parent)
	{
		setObjectName(QStringLiteral("laneMeter"));
		setFixedSize(54, 6);
		setToolTip(QStringLiteral("silent"));
	}
	void set(double v)
	{
		if (std::abs(v - level_) < 0.01 && !(v == 0 && level_ != 0))
			return;
		level_ = v;
		// Words change in 6 dB steps, so a screen reader isn't told 16 times a second.
		const QString words = meterWords(v);
		if (words != words_) {
			words_ = words;
			setToolTip(words + note_);
			setAccessibleDescription(words);
		}
		if (isVisible())
			update();
	}
	void setNote(const QString &note)
	{
		note_ = note;
		setToolTip(words_ + note_);
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const Theme &t = Theme::cached(palette());
		p.setPen(Qt::NoPen);
		p.setBrush(t.border);
		p.drawRoundedRect(QRectF(rect()), 2, 2);
		if (level_ > 0) {
			p.setBrush(level_ > 0.95 ? t.warn : t.ok);
			p.drawRoundedRect(QRectF(0, 0, width() * level_, height()), 2, 2);
		}
	}

private:
	double level_ = 0;
	QString words_, note_;
};


// The header row: focusable, F2 renames, Enter/Space folds, right-click is the lane's menu.
class LaneHeader : public QWidget {
	Q_OBJECT // its own class name: Qt asks for its accessible again once it's built (not a plain QWidget's)

public:
	explicit LaneHeader(Lane *lane) : QWidget(lane), lane_(lane)
	{
		setObjectName(QStringLiteral("laneHeader"));
		setFocusPolicy(Qt::StrongFocus);
		setAcceptDrops(true);
	}

protected:
	void keyPressEvent(QKeyEvent *e) override
	{
		if (e->key() == Qt::Key_F2 && lane_->index() >= 0) {
			lane_->startRename();
			return;
		}
		if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter || e->key() == Qt::Key_Space) {
			lane_->setExpanded(!lane_->expanded());
			return;
		}
		if (e->key() == Qt::Key_Menu || (e->key() == Qt::Key_F10 && (e->modifiers() & Qt::ShiftModifier))) {
			lane_->openMenu(mapToGlobal(QPoint(0, height())));
			return;
		}
		QWidget::keyPressEvent(e);
	}
	void mousePressEvent(QMouseEvent *e) override
	{
		if (e->button() == Qt::LeftButton)
			lane_->setExpanded(!lane_->expanded());
		setFocus(Qt::MouseFocusReason);
	}
	void contextMenuEvent(QContextMenuEvent *e) override { lane_->openMenu(e->globalPos()); }
	// A collapsed lane's header takes drops too, and opens after a moment under one.
	void dragEnterEvent(QDragEnterEvent *e) override { lane_->dragEntered(e, QString(), true, this); }
	void dragMoveEvent(QDragMoveEvent *e) override { lane_->dragMoved(e, QString(), this); }
	void dragLeaveEvent(QDragLeaveEvent *) override { lane_->dragLeft(); }
	void dropEvent(QDropEvent *e) override { lane_->dropped(e, QString()); }
	void paintEvent(QPaintEvent *e) override
	{
		QWidget::paintEvent(e);
		if (hasFocus()) { // the theme's ring (readable on every theme, theme.cpp)
			QPainter p(this);
			p.setPen(QPen(Theme::cached(palette()).focus, 2));
			p.drawRect(rect().adjusted(1, 1, -1, -1));
		}
	}

	void focusInEvent(QFocusEvent *e) override
	{
		update();
		QWidget::focusInEvent(e);
	}
	void focusOutEvent(QFocusEvent *e) override
	{
		update();
		QWidget::focusOutEvent(e);
	}

public:
	bool expanded() const { return lane_->expanded(); }
	void toggle() { lane_->setExpanded(!lane_->expanded()); }
	void menu() { lane_->openMenu(mapToGlobal(QPoint(0, height()))); }

private:
	Lane *lane_;
};

namespace {
// A lane's header for screen readers: a button that opens and closes the lane (expanded or
// collapsed, as a state), named with the fader, its number of sources and what it sends.
class HeaderAccessible : public QAccessibleWidget { // QAccessibleWidget is its own action interface
public:
	explicit HeaderAccessible(LaneHeader *h) : QAccessibleWidget(h, QAccessible::Button) {}
	LaneHeader *header() const { return static_cast<LaneHeader *>(widget()); }
	QAccessible::State state() const override
	{
		QAccessible::State s = QAccessibleWidget::state();
		s.expandable = true;
		s.expanded = header()->expanded();
		s.collapsed = !header()->expanded();
		s.focusable = true;
		return s;
	}
	QStringList actionNames() const override { return {pressAction(), showMenuAction()}; }
	void doAction(const QString &name) override
	{
		if (name == pressAction())
			header()->toggle();
		else if (name == showMenuAction())
#ifdef Q_OS_WIN
			header()->toggle(); // UIA's Expand/Collapse is showMenu in Qt: it opens and closes the lane (the ⋯ button is the menu)
#else
			header()->menu();
#endif
	}
	QStringList keyBindingsForAction(const QString &name) const override
	{
		return name == pressAction() ? QStringList{QStringLiteral("Space")} : QStringList{QStringLiteral("Menu")};
	}
};
} // namespace

QAccessibleInterface *laneHeaderAccessible(const QString &, QObject *object)
{
	if (auto *h = qobject_cast<LaneHeader *>(object))
		return new HeaderAccessible(h);
	return nullptr;
}

// A one-line label that shortens its text with "…" instead of pushing the lane wider.
class ElideLabel : public QLabel {
public:
	using QLabel::QLabel;
	QSize minimumSizeHint() const override { return QSize(0, QLabel::minimumSizeHint().height()); }

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setPen(palette().color(foregroundRole()));
		const QString shown = fontMetrics().elidedText(text(), Qt::ElideRight, contentsRect().width());
		p.drawText(contentsRect(), int(alignment()) | Qt::TextSingleLine, shown);
		setToolTip(shown == text() ? QString() : text());
	}
};

namespace {
QFont smaller(QFont f, double by, bool bold = false)
{
	if (f.pointSizeF() > 0)
		f.setPointSizeF(f.pointSizeF() * by);
	else if (f.pixelSize() > 0)
		f.setPixelSize(std::max(8, int(f.pixelSize() * by)));
	if (bold)
		f.setWeight(QFont::DemiBold);
	return f;
}
QLabel *muted(const QString &text, QWidget *parent)
{
	auto *l = new QLabel(text, parent);
	l->setProperty("muted", true); // coloured by the window's style sheet (theme.cpp)
	return l;
}
// One of the split fader's slots: it takes a drop of exactly one source, for its platform.
class SlotFrame : public QFrame {
public:
	SlotFrame(Lane *lane, const QString &platform, QWidget *parent) : QFrame(parent), lane_(lane), platform_(platform) { setAcceptDrops(true); }

protected:
	void dragEnterEvent(QDragEnterEvent *e) override { lane_->dragEntered(e, platform_, false, this); }
	void dragMoveEvent(QDragMoveEvent *e) override { lane_->dragMoved(e, platform_, this); }
	void dragLeaveEvent(QDragLeaveEvent *) override { lane_->dragLeft(); }
	void dropEvent(QDropEvent *e) override { lane_->dropped(e, platform_); }

private:
	Lane *lane_;
	QString platform_;
};

QWidget *makeSlot(Lane *lane, const QString &platform, const QString &title, QLabel **empty, QWidget *parent)
{
	auto *slot = new SlotFrame(lane, platform, parent);
	slot->setObjectName(QStringLiteral("slot"));
	slot->setProperty("platform", platform);
	slot->setAccessibleName(QStringLiteral("%1 source").arg(title));
	auto *row = new QHBoxLayout(slot);
	row->setContentsMargins(8, 4, 8, 4);
	auto *label = new QLabel(title, slot);
	label->setMinimumWidth(70);
	QFont f = label->font();
	f.setBold(true);
	label->setFont(f);
	row->addWidget(label);
	*empty = muted(QStringLiteral("No %1 source yet: pick one with Move to…").arg(title), slot);
	row->addWidget(*empty);
	row->addStretch(1);
	return slot;
}
} // namespace

Lane::Lane(int index, QWidget *parent) : QFrame(parent), index_(index)
{
	setObjectName(QStringLiteral("lane")); // styled by the window (theme.cpp)
	setProperty("index", index);
	setAcceptDrops(true);
	springTimer_ = new QTimer(this);
	springTimer_->setSingleShot(true);
	springTimer_->setInterval(SPRING_OPEN_MS);
	connect(springTimer_, &QTimer::timeout, this, [this] { setExpanded(true); });
	auto *v = new QVBoxLayout(this);
	v->setContentsMargins(0, 0, 0, 0);
	v->setSpacing(0);

	header_ = new LaneHeader(this);
	auto *h = new QHBoxLayout(header_);
	h->setContentsMargins(8, 5, 8, 5);
	h->setSpacing(7);
	header_->setMinimumHeight(28);
	twisty_ = muted(QStringLiteral("▾"), header_);
	twisty_->setFixedWidth(10);
	h->addWidget(twisty_);
	number_ = muted(QString(), header_);
	number_->setFixedWidth(12);
	number_->setFont(smaller(number_->font(), 0.92));
	h->addWidget(number_);
	name_ = new QLabel(header_);
	name_->setFont(smaller(name_->font(), 1.08, true));
	h->addWidget(name_);
	renameEdit_ = new QLineEdit(header_);
	renameEdit_->setObjectName(QStringLiteral("rename"));
	renameEdit_->setAccessibleName(QStringLiteral("Fader name"));
	renameEdit_->hide();
	renameEdit_->installEventFilter(this);
	h->addWidget(renameEdit_);
	renameHint_ = muted(QStringLiteral("Enter saves · Esc cancels"), header_);
	renameHint_->hide();
	h->addWidget(renameHint_);
	lockGlyph_ = new QLabel(header_);
	lockGlyph_->setObjectName(QStringLiteral("laneLock"));
	lockGlyph_->setAccessibleName(QStringLiteral("Locked"));
	lockGlyph_->hide();
	h->addWidget(lockGlyph_);
	lockTag_ = muted(QString(), header_);
	lockTag_->setFont(smaller(lockTag_->font(), 0.92));
	lockTag_->hide();
	h->addWidget(lockTag_);
	summary_ = new ElideLabel(header_);
	summary_->setProperty("muted", true);
	summary_->setFont(smaller(summary_->font(), 0.92));
	summary_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	summary_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	h->addWidget(summary_, 1);
	summaryTail_ = new ElideLabel(header_);
	summaryTail_->setProperty("muted", true);
	summaryTail_->setFont(smaller(summaryTail_->font(), 0.92));
	summaryTail_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	summaryTail_->hide();
	h->addWidget(summaryTail_, 1);
	meterBar_ = new LaneMeter(header_);
	h->addWidget(meterBar_);
	dropHint_ = new QLabel(header_);
	dropHint_->setObjectName(QStringLiteral("dropHint"));
	dropHint_->setFont(smaller(dropHint_->font(), 0.92, true));
	dropHint_->hide();
	h->addWidget(dropHint_);
	menuButton_ = new QToolButton(header_);
	menuButton_->setText(QStringLiteral("⋯"));
	menuButton_->setProperty("flat", true);
	menuButton_->setAccessibleName(QStringLiteral("Fader menu"));
	connect(menuButton_, &QToolButton::clicked, this, [this] { openMenu(menuButton_->mapToGlobal(QPoint(0, menuButton_->height()))); });
	h->addWidget(menuButton_);
	v->addWidget(header_);
	connect(renameEdit_, &QLineEdit::returnPressed, this, [this] { finishRename(true); });

	renameProblem_ = new QLabel(this);
	renameProblem_->setObjectName(QStringLiteral("renameProblem"));
	renameProblem_->setWordWrap(true);
	renameProblem_->hide();
	v->addWidget(renameProblem_);

	body_ = new QWidget(this);
	auto *bv = new QVBoxLayout(body_);
	bv->setContentsMargins(26, 0, 8, 8);
	bv->setSpacing(6);
	filterRow_ = new QWidget(body_);
	auto *fr = new QHBoxLayout(filterRow_);
	fr->setContentsMargins(0, 0, 0, 0);
	filter_ = new QLineEdit(filterRow_);
	filter_->setObjectName(QStringLiteral("filter"));
	filter_->setClearButtonEnabled(true);
	filter_->setAccessibleName(QStringLiteral("Filter this fader's sources"));
	fr->addWidget(filter_, 1);
	filterCount_ = muted(QString(), filterRow_);
	filterCount_->setObjectName(QStringLiteral("filterCount"));
	fr->addWidget(filterCount_);
	filterRow_->hide();
	connect(filter_, &QLineEdit::textChanged, this, [this] { applyVisibility(); });
	bv->addWidget(filterRow_);

	boxesBox_ = new QWidget(body_);
	boxesLayout_ = new QVBoxLayout(boxesBox_);
	boxesLayout_->setContentsMargins(0, 0, 0, 0);
	boxesLayout_->setSpacing(6);
	boxesBox_->hide();
	bv->addWidget(boxesBox_);
	chipsBox_ = new QWidget(body_);
	flow_ = new FlowLayout(chipsBox_, 5);
	auto *more = new QPushButton(chipsBox_);
	more->setObjectName(QStringLiteral("showAll")); // an outline pill (theme.cpp)
	more->setAutoDefault(false);
	showAll_btn_ = more;
	connect(more, &QPushButton::clicked, this, [this] {
		showAll_ = !showAll_;
		applyVisibility();
	});
	flow_->addWidget(more);
	bv->addWidget(chipsBox_);
	empty_ = muted(QString(), body_);
	empty_->hide();
	bv->addWidget(empty_);

	slots_ = new QWidget(body_);
	auto *sv = new QVBoxLayout(slots_);
	sv->setContentsMargins(0, 0, 0, 0);
	twitchSlot_ = makeSlot(this, QStringLiteral("twitch"), QStringLiteral("Twitch"), &twitchEmpty_, slots_);
	youtubeSlot_ = makeSlot(this, QStringLiteral("youtube"), QStringLiteral("YouTube"), &youtubeEmpty_, slots_);
	sv->addWidget(twitchSlot_);
	sv->addWidget(youtubeSlot_);
	auto *trackRow = new QHBoxLayout;
	trackRow->addWidget(new QLabel(QStringLiteral("Which OBS track goes to YouTube?"), slots_));
	track_ = new QComboBox(slots_);
	track_->setObjectName(QStringLiteral("youtubeTrack"));
	track_->setAccessibleName(QStringLiteral("The OBS track that goes to YouTube"));
	track_->addItem(QStringLiteral("Pick a track"), 0);
	for (int i = 1; i <= 6; i++)
		track_->addItem(QStringLiteral("Track %1").arg(i), i);
	connect(track_, &QComboBox::currentIndexChanged, this, [this] {
		if (!settingTrack_)
			emit youtubeTrackPicked(track_->currentData().toInt());
	});
	trackRow->addWidget(track_);
	trackRow->addStretch(1);
	sv->addLayout(trackRow);
	splitInfo_ = muted(QString(), slots_);
	splitInfo_->setWordWrap(true);
	splitInfo_->setTextFormat(Qt::RichText);
	sv->addWidget(splitInfo_);
	splitWarnings_ = new QLabel(slots_);
	splitWarnings_->setObjectName(QStringLiteral("splitWarnings"));
	splitWarnings_->setWordWrap(true);
	splitWarnings_->setTextFormat(Qt::RichText);
	sv->addWidget(splitWarnings_);
	slots_->hide();
	bv->addWidget(slots_);
	v->addWidget(body_);
}

void Lane::setFader(const Fader &f, const SplitView *split, bool last)
{
	last_ = last;
	// The lane now shows another fader (one before it was removed or moved): drop an open rename.
	if (renaming_ && f.name != fader_.name)
		finishRename(false);
	fader_ = f;
	locked_ = f.locked;
	split_ = split != nullptr;
	number_->setText(QString::number(index_ + 1));
	if (!renaming_)
		name_->setText(f.name);
	lockTag_->setVisible(locked_);
	lockGlyph_->setVisible(locked_);
	if (locked_ && lockGlyph_->pixmap().isNull())
		updateLockGlyph();
	lockTag_->setText(f.unlockPlan.isEmpty() ? QStringLiteral("Locked") : QStringLiteral("Locked: needs %1").arg(f.unlockPlan));
	slots_->setVisible(split_);
	chipsBox_->setVisible(!split_);
	if (split_) {
		settingTrack_ = true;
		track_->setCurrentIndex(std::max(0, track_->findData(split->track)));
		settingTrack_ = false;
		splitInfo_->setText(split->infoHtml);
		splitWarnings_->setText(split->warningsHtml);
		splitWarnings_->setVisible(!split->warningsHtml.isEmpty());
	}
	updateHeader();
}

void Lane::setEverythingElse()
{
	number_->setText(QStringLiteral("0"));
	name_->setText(QStringLiteral("Everything else"));
	menuButton_->hide();
	lockTag_->hide();
	updateHeader();
}

void Lane::layBoxes(const QVector<LaneBox> &boxes)
{
	// One frame per track, kept while the track stays here (focus inside it stays put).
	QHash<int, QPointer<QFrame>> keep;
	while (boxesLayout_->count() > 0)
		delete boxesLayout_->takeAt(0);
	for (const auto &b : boxes) {
		QFrame *f = boxes_.value(b.track);
		if (!f) {
			f = new QFrame(boxesBox_);
			f->setObjectName(QStringLiteral("trackBox"));
			f->setProperty("track", b.track);
			auto *fl = new FlowLayout(f, 5);
			fl->setContentsMargins(6, 5, 6, 6);
		}
		auto *fl = static_cast<FlowLayout *>(f->layout());
		while (fl->count() > 0)
			delete fl->takeAt(0);
		fl->addWidget(b.head);
		chips_.push_back(b.head);
		for (Chip *c : b.members) {
			fl->addWidget(c);
			chips_.push_back(c);
			if (firstNames_.size() < 3)
				firstNames_ << c->text();
		}
		const int n = int(b.members.size());
		f->setAccessibleName(QStringLiteral("Track %1's box: %2").arg(b.track).arg(n == 1 ? QStringLiteral("1 source") : QStringLiteral("%1 sources").arg(n)));
		f->setToolTip(QStringLiteral("OBS Track %1 is on this fader: every source ticked for it plays here.\nTake one out and the box breaks: Track %1 comes off, the others stay here on their own.").arg(b.track));
		boxesLayout_->addWidget(f);
		f->show();
		fl->invalidate();
		keep.insert(b.track, f);
	}
	// A track that's left: hand back what's still in its frame (a chip going to another lane later
	// in this refresh), then the frame goes.
	for (auto it = boxes_.begin(); it != boxes_.end(); ++it) {
		if (!it.value() || keep.contains(it.key()))
			continue;
		for (Chip *c : it.value()->findChildren<Chip *>(Qt::FindDirectChildrenOnly)) {
			c->hide();
			c->setParent(chipsBox_);
		}
		delete it.value().data();
	}
	boxes_ = keep;
	boxChips_ = int(chips_.size());
	boxesBox_->setVisible(!boxes.isEmpty());
}

void Lane::setChips(const QVector<Chip *> &chips, const QVector<LaneBox> &boxes)
{
	// Take out what's no longer here (the window reparents moved chips), then lay out in order.
	while (flow_->count() > 0)
		delete flow_->takeAt(0);
	chips_.clear();
	firstNames_.clear();
	layBoxes(boxes);
	for (Chip *c : chips) {
		flow_->addWidget(c);
		chips_.push_back(c);
		if (firstNames_.size() < 3)
			firstNames_ << c->text();
	}
	flow_->addWidget(showAll_btn_);
	// Sources, not the tracks on this fader (a track's chip is no source).
	count_ = int(std::count_if(chips_.begin(), chips_.end(), [](const QPointer<Chip> &c) { return c && !c->uuid().startsWith(QLatin1String("track:")); }));
	// A filter in use stays (moving the 21st source out mustn't wipe what you typed).
	filterRow_->setVisible(count_ > FILTER_ABOVE || !filter_->text().isEmpty());
	empty_->setText(index_ >= 0 ? QStringLiteral("No sources yet. Right-click any source (or press M on it) and pick this fader.")
				    : QStringLiteral("Every source is on a fader. Transition sounds still play here."));
	flow_->invalidate();
	updateHeader();
	applyVisibility();
}

void Lane::setNote(const QString &note)
{
	note_ = note;
	updateHeader();
}

void Lane::setSlots(Chip *twitch, Chip *youtube, const QVector<Chip *> &others)
{
	auto place = [](QWidget *slot, QLabel *emptyLabel, Chip *c) {
		auto *row = static_cast<QHBoxLayout *>(slot->layout());
		for (Chip *old : slot->findChildren<Chip *>(Qt::FindDirectChildrenOnly))
			if (old != c)
				row->removeWidget(old);
		if (c) {
			c->setParent(slot);
			row->insertWidget(1, c);
			c->show();
		}
		emptyLabel->setVisible(!c);
	};
	place(twitchSlot_, twitchEmpty_, twitch);
	place(youtubeSlot_, youtubeEmpty_, youtube);
	// Anything else saved on it (a locked split) is listed under the slots, never lost.
	while (flow_->count() > 0)
		delete flow_->takeAt(0);
	chips_.clear();
	firstNames_.clear();
	layBoxes({});
	for (Chip *c : others)
		flow_->addWidget(c);
	flow_->addWidget(showAll_btn_);
	chipsBox_->setVisible(!others.isEmpty());
	empty_->hide(); // the slots say what's missing
	for (Chip *c : {twitch, youtube})
		if (c) {
			chips_.push_back(c);
			firstNames_ << c->text();
		}
	for (Chip *c : others) {
		chips_.push_back(c);
		c->show();
	}
	count_ = int(chips_.size());
	flow_->invalidate();
	updateHeader();
}

QString Lane::headerText() const
{
	QStringList parts{number_->text(), name_->text()};
	if (locked_)
		parts << lockTag_->text();
	parts << summary_->text();
	if (!summaryTail_->text().isEmpty())
		parts << summaryTail_->text();
	return parts.join(QLatin1Char(' '));
}

void Lane::updateHeader()
{
	twisty_->setText(expanded_ ? QStringLiteral("▾") : QStringLiteral("▸"));
	QString summary = count_ == 1 ? QStringLiteral("1 source") : QStringLiteral("%1 sources").arg(count_);
	QString tail;
	if (split_)
		summary = QStringLiteral("Twitch and YouTube · %1").arg(summary);
	if (index_ < 0) {
		// "84 sources · plus transition sounds"
		const QString note = note_.isEmpty() ? QStringLiteral("plus transition sounds") : note_;
		summary += QStringLiteral(" · ") + note;
	} else if (!expanded_ && !firstNames_.isEmpty()) {
		summary += QStringLiteral(": ") + firstNames_.join(QStringLiteral(", ")) + (count_ > firstNames_.size() ? QStringLiteral("…") : QString());
	}
	summary_->setText(summary);
	summaryTail_->setText(tail);
	summaryTail_->setVisible(!tail.isEmpty());
	// With a tail (Everything else), the count keeps its width and the tail shortens; otherwise the
	// count line takes the room and shortens itself.
	summary_->setSizePolicy(tail.isEmpty() ? QSizePolicy::Ignored : QSizePolicy::Fixed, QSizePolicy::Preferred);
	if (!tail.isEmpty())
		summary_->setFixedWidth(summary_->fontMetrics().horizontalAdvance(summary) + 2);
	else
	{
		summary_->setMinimumWidth(0);
		summary_->setMaximumWidth(QWIDGETSIZE_MAX);
	}
	static_cast<QBoxLayout *>(header_->layout())->setStretchFactor(summary_, tail.isEmpty() ? 1 : 0);
	static_cast<QBoxLayout *>(header_->layout())->setStretchFactor(summaryTail_, tail.isEmpty() ? 0 : 1);
	setProperty("locked", locked_);
	style()->unpolish(this);
	style()->polish(this);
	// The split fader's lane carries its Twitch side; its YouTube source has its own chip meter.
	meterBar_->setAccessibleName(index_ < 0 ? QStringLiteral("Everything else level")
				     : split_     ? QStringLiteral("%1 level, Twitch side").arg(fader_.name)
						  : QStringLiteral("%1 level").arg(fader_.name));
	meterBar_->setNote(split_ ? QStringLiteral(" (Twitch side; the YouTube source's level is on its chip)") : QString());
	// Open or closed is a state (HeaderAccessible); VoiceOver doesn't always say it for a button,
	// so on macOS the name says it too (NVDA would say it twice).
	auto stateWords = [this] {
#ifdef Q_OS_MACOS
		return expanded_ ? QStringLiteral(", expanded") : QStringLiteral(", collapsed");
#else
		return QString();
#endif
	};
	header_->setAccessibleName(QStringLiteral("%1, %2%3%4").arg(name_->text(), locked_ ? QStringLiteral("locked, ") : QString(), summary, stateWords()));
}

int Lane::chipCount() const
{
	int n = 0;
	for (const auto &c : chips_)
		n += c && !c->isHidden() ? 1 : 0;
	return n;
}

void Lane::updateLockGlyph()
{
	lockGlyph_->setPixmap(lockPixmap(Theme::cached(palette()).lock, devicePixelRatioF()));
}

void Lane::changeEvent(QEvent *e)
{
	QFrame::changeEvent(e);
	// A theme switch or a move to a screen of another scale: the lock in the new colour, sharp.
	if ((e->type() == QEvent::PaletteChange || e->type() == QEvent::DevicePixelRatioChange) && locked_)
		updateLockGlyph();
}

void Lane::setExpanded(bool on)
{
	const bool changed = expanded_ != on;
	expanded_ = on;
	body_->setVisible(on);
	updateHeader();
	if (changed) {
		QAccessible::State st;
		st.expanded = true;
		st.collapsed = true;
		QAccessibleStateChangeEvent ev(header_, st);
		QAccessible::updateAccessibility(&ev);
		emit expandedChanged(); // what's below it moves (a drag may be over another lane), and meters follow what's on screen
	}
}

void Lane::setMeterLevel(double level)
{
	meter_ = level;
	meterBar_->set(level);
}

void Lane::setMeterShown(bool on)
{
	// Not sending, or a locked fader (its audio is in Everything else): no bar rather than a
	// "silent" one that looks like broken routing.
	if (meterBar_->isHidden() == on)
		meterBar_->setVisible(on);
	if (!on)
		setMeterLevel(0);
}

void Lane::applyVisibility()
{
	const QString f = filter_->text().trimmed();
	const bool filtering = !f.isEmpty() && !filterRow_->isHidden();
	int shown = 0, matches = 0, at = 0, loose = 0;
	for (const auto &c : chips_) {
		const bool inBox = at++ < boxChips_; // a box shows whole: Show all cuts only the loose ones
		if (!c)
			continue;
		const bool track = c->uuid().startsWith(QLatin1String("track:"));
		bool show;
		if (filtering) {
			show = c->text().contains(f, Qt::CaseInsensitive);
			matches += show && !track ? 1 : 0;
		} else {
			show = inBox || showAll_ || shown < PREVIEW;
		}
		c->setHighlight(filtering ? f : QString());
		c->setVisible(show);
		shown += show && !inBox ? 1 : 0;
		loose += inBox ? 0 : 1;
	}
	// Filtering: a box shows while anything in it matches, with its label.
	for (auto it = boxes_.begin(); it != boxes_.end(); ++it) {
		if (!it.value())
			continue;
		bool any = !filtering;
		Chip *head = nullptr;
		for (Chip *c : it.value()->findChildren<Chip *>(Qt::FindDirectChildrenOnly)) {
			if (c->uuid().startsWith(QLatin1String("track:")))
				head = c;
			else
				any = any || !c->isHidden();
		}
		if (filtering && head && head->isHidden() && any)
			head->show();
		it.value()->setVisible(any || (head && !head->isHidden()));
	}
	filterCount_->setText(filtering ? QStringLiteral("%1 of %2").arg(matches).arg(count_) : QString());
	filter_->setPlaceholderText(QStringLiteral("Filter %1 sources").arg(count_));
	const bool more = !split_ && !filtering && loose > PREVIEW;
	showAll_btn_->setVisible(more);
	showAll_btn_->setText(showAll_ ? QStringLiteral("Show fewer") : QStringLiteral("Show all %1").arg(loose));
	empty_->setVisible(!split_ && count_ == 0 && boxes_.isEmpty());
	chipsBox_->updateGeometry();
	emit visibilityChanged(); // the window meters only the chips on screen
}

QAbstractButton *Lane::showAllButton() const
{
	return showAll_btn_;
}

QLineEdit *Lane::filterField() const
{
	return count_ > FILTER_ABOVE ? filter_ : nullptr;
}

QFrame *Lane::trackBox(int track) const
{
	return boxes_.value(track).data();
}

Chip *Lane::chip(const QString &uuid) const
{
	for (const auto &c : chips_)
		if (c && c->uuid() == uuid)
			return c;
	return nullptr;
}

QWidget *Lane::slotFor(const QString &platform) const
{
	if (!split_)
		return nullptr;
	return platform == QLatin1String("twitch") ? twitchSlot_ : platform == QLatin1String("youtube") ? youtubeSlot_ : nullptr;
}

QWidget *Lane::header() const
{
	return header_;
}

void Lane::reveal(Chip *chip)
{
	if (chip && chip->isHidden() && !split_) {
		if (!filter_->text().isEmpty())
			filter_->clear();
		showAll_ = true;
		applyVisibility();
	}
}

QVector<Chip *> Lane::tabChips() const
{
	QVector<Chip *> out;
	for (const auto &c : chips_)
		if (c)
			out << c;
	return out;
}

QMenu *Lane::laneMenu()
{
	delete menu_;
	menu_ = new QMenu(this);
	menu_->setToolTipsVisible(true);
	if (index_ < 0)
		return menu_;
	auto *rename = menu_->addAction(QStringLiteral("Rename\tF2"));
	connect(rename, &QAction::triggered, this, &Lane::startRename);
	auto *up = menu_->addAction(QStringLiteral("Move up"));
	connect(up, &QAction::triggered, this, [this] { emit moveRequested(index_, -1); });
	auto *down = menu_->addAction(QStringLiteral("Move down"));
	connect(down, &QAction::triggered, this, [this] { emit moveRequested(index_, +1); });
	up->setEnabled(index_ > 0);
	down->setEnabled(!last_);
	menu_->addSeparator();
	QString text = QStringLiteral("Two sources: one per platform");
	if (!fader_.splitUpgrade.isEmpty() && !split_) {
		// On Free: an offer for the plan that opens it here, not a box that won't tick.
		auto *upgrade = menu_->addAction(text + QStringLiteral(" — Upgrade to %1…").arg(fader_.splitUpgrade));
		upgrade->setToolTip(QStringLiteral("One source for Twitch and one for YouTube, for example different music on each. It comes with Pro and Studio: this "
						   "opens the Faders portal, where you can upgrade to %1.")
					    .arg(fader_.splitUpgrade));
		// Read again when clicked: the plan may have changed while the menu was open.
		connect(upgrade, &QAction::triggered, this, [this] {
			if (!fader_.splitUpgrade.isEmpty() && !split_)
				emit upgradeRequested(fader_.splitUpgrade);
		});
	} else {
		const bool may = split_ || fader_.splitGate.isEmpty();
		if (!may)
			text += QStringLiteral(" (%1)").arg(fader_.splitGate);
		auto *split = menu_->addAction(text);
		split->setCheckable(true);
		split->setChecked(split_);
		split->setEnabled(may && !locked_);
		split->setToolTip(QStringLiteral("One source for Twitch and one for YouTube, for example different music on each. Viewers get a slider for each. Counts as 1 fader."));
		connect(split, &QAction::toggled, this, [this](bool on) { emit splitRequested(index_, on); });
	}
	menu_->addSeparator();
	const QString label = QString(fader_.name).replace(QLatin1Char('&'), QStringLiteral("&&"));
	auto *clear = menu_->addAction(QStringLiteral("Clear %1").arg(label));
	clear->setEnabled(!chips_.isEmpty()); // includes track labels, even when a track has no sources
	clear->setToolTip(QStringLiteral("Move all sources to Everything else and take all tracks off this fader. Keep the fader and its settings."));
	connect(clear, &QAction::triggered, this, [this, name = fader_.name] { emit clearRequested(name); });
	auto *remove = menu_->addAction(QStringLiteral("Remove %1").arg(label));
	connect(remove, &QAction::triggered, this, [this] { emit removeRequested(index_); });
	return menu_;
}

void Lane::openMenu(const QPoint &globalPos)
{
	if (index_ < 0)
		return;
	laneMenu()->popup(globalPos);
}

void Lane::startRename()
{
	if (index_ < 0)
		return;
	renaming_ = true;
	renameEdit_->setText(fader_.name);
	name_->hide();
	renameEdit_->show();
	renameHint_->show();
	renameEdit_->selectAll();
	renameEdit_->setFocus(Qt::OtherFocusReason);
}

void Lane::finishRename(bool commit, bool takeFocus)
{
	if (!renaming_)
		return;
	if (commit && renameEdit_->text().trimmed() != fader_.name && commitRename) {
		const QString problem = commitRename(renameEdit_->text());
		if (!problem.isEmpty()) {
			renameProblem_->setText(problem);
			renameProblem_->show();
			renameEdit_->setFocus(Qt::OtherFocusReason);
			return;
		}
		name_->setText(renameEdit_->text().trimmed());
	}
	renaming_ = false;
	renameProblem_->hide();
	renameEdit_->hide();
	renameHint_->hide();
	name_->show();
	if (takeFocus)
		header_->setFocus(Qt::OtherFocusReason);
}

// ── Drops ────────────────────────────────────────────────────────────────────────────────
// What a drop here would do, said in words before it happens ("Drop: move 3 here"); a lane that
// can't take it says why and refuses.
void Lane::dragEntered(QDragEnterEvent *e, const QString &platform, bool header, QWidget *over)
{
	const QStringList uuids = sourcesFromMime(e->mimeData());
	if (uuids.isEmpty()) {
		e->ignore();
		return;
	}
	e->acceptProposedAction(); // entered: the hint shows even where the drop is refused
	QString hint;
	if (locked_)
		hint = fader_.unlockPlan.isEmpty() ? QStringLiteral("Locked: not in your plan") : QStringLiteral("Locked: needs %1").arg(fader_.unlockPlan);
	else if (split_ && platform.isEmpty())
		hint = QStringLiteral("Drop on Twitch or YouTube");
	else if (split_ && uuids.size() > 1)
		hint = QStringLiteral("One source per platform");
	else if (split_)
		hint = QStringLiteral("Drop: %1 source").arg(platform == QLatin1String("twitch") ? QStringLiteral("Twitch") : QStringLiteral("YouTube"));
	else
		hint = uuids.size() == 1 ? QStringLiteral("Drop: move it here") : QStringLiteral("Drop: move %1 here").arg(uuids.size());
	dropHint_->setText(hint);
	dropHint_->show();
	summary_->hide();
	summaryTail_->hide();
	setProperty("drop", !locked_ && !(split_ && (platform.isEmpty() || uuids.size() > 1)));
	style()->unpolish(this);
	style()->polish(this);
	if (header && !expanded_)
		springTimer_->start();
	emit dragHover((over ? over : this)->mapToGlobal(e->position().toPoint()));
}

void Lane::dragMoved(QDragMoveEvent *e, const QString &platform, QWidget *over)
{
	const QStringList uuids = sourcesFromMime(e->mimeData());
	const bool can = !uuids.isEmpty() && !locked_ && !(split_ && (platform.isEmpty() || uuids.size() > 1));
	if (can)
		e->acceptProposedAction();
	else
		e->ignore();
	emit dragHover((over ? over : this)->mapToGlobal(e->position().toPoint()));
}

void Lane::dragLeft()
{
	emit dragLeftLane();
	springTimer_->stop();
	dropHint_->hide();
	summary_->show();
	updateHeader();
	setProperty("drop", false);
	style()->unpolish(this);
	style()->polish(this);
}

void Lane::dropped(QDropEvent *e, const QString &platform)
{
	const QStringList uuids = sourcesFromMime(e->mimeData());
	const bool can = !uuids.isEmpty() && !locked_ && !(split_ && (platform.isEmpty() || uuids.size() > 1));
	dragLeft();
	if (!can) {
		e->ignore();
		return;
	}
	e->acceptProposedAction();
	emit dropRequested(index_, uuids, platform);
}

bool Lane::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == renameEdit_ && event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
		finishRename(false);
		return true;
	}
	// Clicking away keeps a good name and drops a bad one, so a lane is never left half-renamed.
	if (watched == renameEdit_ && event->type() == QEvent::FocusOut && renaming_) {
		const auto reason = static_cast<QFocusEvent *>(event)->reason();
		if (reason != Qt::PopupFocusReason && reason != Qt::ActiveWindowFocusReason)
			QTimer::singleShot(0, this, [this] {
				if (!renaming_ || renameEdit_->hasFocus())
					return;
				if (renameEdit_->text().trimmed() != fader_.name && commitRename && commitRename(renameEdit_->text()).isEmpty())
					name_->setText(renameEdit_->text().trimmed());
				finishRename(false, false); // focus stays where the click put it
			});
	}
	return QFrame::eventFilter(watched, event);
}

} // namespace fdr

#include "lane.moc"
