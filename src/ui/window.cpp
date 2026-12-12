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
#include "window.hpp"
#include "elide-label.hpp"
#include "backend.hpp"
#include "chip.hpp"
#include "lane.hpp"
#include "palette.hpp"
#include "debug-dialog.hpp"
#include "dragdrop.hpp"
#include "meter.hpp"

extern "C" {
#include "../names.h"
#include "../placement.h"
}

#include <QAccessible>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDrag>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPushButton>
#include <QKeyEvent>
#include <QMimeData>
#include <QScrollBar>
#include <QAbstractItemView>
#include <QComboBox>
#include <QPainter>
#include <QUrl>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>

namespace {
// Two fader names the same, as the plugin compares them (ASCII letters without case).
bool sameFader(const QString &a, const QString &b)
{
	return fdr_place_same_name(a.toUtf8().constData(), b.toUtf8().constData());
}
int indexOfFader(const QStringList &names, const QString &name)
{
	for (int i = 0; i < names.size(); i++)
		if (sameFader(names[i], name))
			return i;
	return -1;
}
} // namespace

namespace fdr {

// c-refined-1: an 880 px wide window holds the Sources palette (about 310 px) beside the lanes.
static constexpr int DESIGN_WIDTH = 880;
static constexpr int DESIGN_HEIGHT = 600;
// Free's "Two sources: one per platform" offer: the plan's page in the portal, as the pricing page
// links them (Go Pro → the Pro checkout; Go Studio → the Studio card).
static constexpr const char *UPGRADE_PRO_URL = "https://faders.tv/portal/#upgrade";
static constexpr const char *UPGRADE_STUDIO_URL = "https://faders.tv/portal/#studio";

namespace {
QLabel *mutedLabel(const QString &text, QWidget *parent)
{
	auto *l = new QLabel(text, parent);
	l->setProperty("muted", true); // coloured by the window's style sheet (theme.cpp)
	return l;
}
} // namespace

// A small padlock in the text colour: locks show a glyph and words, never colour alone.
QPixmap lockPixmap(const QColor &color, qreal dpr)
{
	const int s = 14;
	QPixmap pm(QSize(s, s) * dpr);
	pm.setDevicePixelRatio(dpr);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(QPen(color, 1.6));
	p.setBrush(Qt::NoBrush);
	p.drawArc(QRectF(3.5, 1.5, 7, 8), 0, 180 * 16);
	p.drawLine(QPointF(3.5, 5.5), QPointF(3.5, 7));
	p.drawLine(QPointF(10.5, 5.5), QPointF(10.5, 7));
	p.setBrush(color);
	p.drawRoundedRect(QRectF(2, 6.5, 10, 7), 1.5, 1.5);
	return pm;
}

namespace {
QFont scaled(QFont f, double by, bool bold)
{
	if (f.pointSizeF() > 0)
		f.setPointSizeF(f.pointSizeF() * by);
	else if (f.pixelSize() > 0)
		f.setPixelSize(int(f.pixelSize() * by));
	f.setBold(bold);
	return f;
}
QString faderOf(const QString &value)
{
	return value.mid(value.indexOf(QLatin1Char(':')) + 1);
}
} // namespace

QSize Window::designSize()
{
	return QSize(DESIGN_WIDTH, DESIGN_HEIGHT);
}

Window::Window(Backend *backend, QWidget *parent) : QWidget(parent, Qt::Window), backend_(backend)
{
	setWindowTitle(QStringLiteral("Faders"));
	setObjectName(QStringLiteral("FadersWindow"));
	installAccessibility(); // what chips and lane headers are, for screen readers
	setWindowModality(Qt::NonModal);
	setAttribute(Qt::WA_DeleteOnClose, false); // Close hides it; Tools → Faders shows it again
	setMinimumSize(designSize());
	resize(DESIGN_WIDTH, 742);

	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(0, 0, 0, 0);
	root->setSpacing(0);
	// ── Above both pages (c-refined-1): the status line, the stream's problems, the settings
	// (behind the status line's Settings button) ──
	buildStatus(root);
	callouts_ = new QWidget(this);
	calloutsLayout_ = new QVBoxLayout(callouts_);
	calloutsLayout_->setContentsMargins(0, 0, 0, 0);
	calloutsLayout_->setSpacing(0);
	root->addWidget(callouts_);
	buildSettings(root);

	auto *lanesPage = new QWidget(this);
	root->addWidget(lanesPage, 1);
	auto *lp = new QVBoxLayout(lanesPage);
	lp->setContentsMargins(0, 0, 0, 0);
	lp->setSpacing(0);

	// The Sources palette beside the lanes.
	auto *split = new QHBoxLayout;
	split->setContentsMargins(0, 0, 0, 0);
	split->setSpacing(0);
	palette_ = new SourcesPalette(lanesPage);
	palette_->setFixedWidth(318);
	palette_->setContentsMargins(10, 9, 9, 9);
	connect(palette_, &SourcesPalette::moveMenuRequested, this, [this](const QStringList &uuids, const QPoint &at) { moveMenu(uuids)->popup(at); });
	palette_->view()->installEventFilter(this); // its keys: numbers, 0, M, N, Ctrl+Z… before its type-ahead
	connect(palette_, &SourcesPalette::dragStarted, this, &Window::beginDrag);
	connect(palette_, &SourcesPalette::dragFinished, this, &Window::endDrag);
	connect(palette_, &SourcesPalette::showChanged, this, &Window::stateChanged); // Sources, Tracks or All is kept
	split->addWidget(palette_);

	auto *lanesColumn = new QWidget(lanesPage);
	auto *lc = new QVBoxLayout(lanesColumn);
	lc->setContentsMargins(11, 9, 10, 0);
	lc->setSpacing(7);
	// A single header outside the scroll area. Targets stay put, even when selecting,
	// moving, undoing the last move or reporting a refusal. Only the line below changes.
	auto *header = new QVBoxLayout;
	header->setSpacing(4);
	auto *heading = new QHBoxLayout;
	heading->setSpacing(6);
	auto *fadersTitle = new QLabel(QStringLiteral("Faders"), lanesColumn);
	fadersTitle->setFont(scaled(fadersTitle->font(), 1.15, true));
	heading->addWidget(fadersTitle, 1);
	auto action = [&](const QString &name, const QString &text) {
		auto *button = new QPushButton(text, lanesColumn);
		button->setObjectName(name);
		button->setProperty("placementAction", true);
		button->setAutoDefault(false);
		heading->addWidget(button);
		return button;
	};
	selectionMove_ = action(QStringLiteral("selectionMoveTo"), QStringLiteral("Move to…"));
	selectionMove_->setProperty("primary", true);
	connect(selectionMove_, &QPushButton::clicked, this, [this] {
		moveMenu(selected_)->popup(selectionMove_->mapToGlobal(QPoint(0, selectionMove_->height())));
	});
	selectionRest_ = action(QStringLiteral("selectionToRest"), QStringLiteral("To Everything else"));
	connect(selectionRest_, &QPushButton::clicked, this, [this] { moveSources(selected_, QStringLiteral("x:rest")); });
	deselect_ = action(QStringLiteral("selectionClear"), QStringLiteral("Deselect"));
	deselect_->setToolTip(QStringLiteral("Deselect without moving anything (Esc)"));
	connect(deselect_, &QPushButton::clicked, this, &Window::clearSelection);
	auto *divider = new QFrame(lanesColumn);
	divider->setObjectName(QStringLiteral("actionDivider"));
	divider->setFixedWidth(1);
	heading->addWidget(divider);
	lanesUndo_ = action(QStringLiteral("lanesUndo"), QStringLiteral("Undo"));
	connect(lanesUndo_, &QPushButton::clicked, this, &Window::undo);
	updateUndo();
	header->addLayout(heading);

	// Reserve the tallest label's line even when idle. Elide only the paint, keeping
	// full names, outcomes and explanations available to accessibility and hover.
	auto *status = new QHBoxLayout;
	status->setSpacing(12);
	selectionText_ = new ElideLabel(lanesColumn);
	selectionText_->setObjectName(QStringLiteral("selectionText"));
	selectionText_->setFont(scaled(selectionText_->font(), 1.0, true));
	selectionText_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	status->addWidget(selectionText_, 2);
	actionLine_ = new QStackedWidget(lanesColumn);
	actionLine_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
	auto line = [&](const QString &name) {
		auto *label = new ElideLabel(actionLine_, Qt::ElideMiddle);
		label->setObjectName(name);
		label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		actionLine_->addWidget(label);
		return label;
	};
	hint_ = line(QStringLiteral("moveHint"));
	hint_->setProperty("muted", true);
	lastMove_ = line(QStringLiteral("lastMove"));
	lastMove_->setAlignment(Qt::AlignRight | Qt::AlignVCenter); // anchored under Undo even with a selection
	feedback_ = line(QStringLiteral("feedback"));
	feedback_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	status->addWidget(actionLine_, 3);
	header->addLayout(status);
	lc->addLayout(header);

	auto *scroll = new QScrollArea(lanesColumn);
	scroll->setObjectName(QStringLiteral("lanesScroll"));
	lanesScroll_ = scroll;
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // lanes wrap; they never scroll sideways
	auto *lanesBox = new QWidget(scroll);
	auto *lv = new QVBoxLayout(lanesBox);
	lv->setContentsMargins(0, 0, 0, 9);
	lv->setSpacing(7);
	lanesLayout_ = new QVBoxLayout;
	lanesLayout_->setSpacing(7);
	lv->addLayout(lanesLayout_);
	rest_ = new Lane(-1, lanesBox);
	rest_->setEverythingElse();
	rest_->setExpanded(false);
	connect(rest_, &Lane::dropRequested, this, &Window::dropOnLane);
	connect(rest_, &Lane::dragHover, this, [this](const QPoint &global) { autoScrollAt(lanesScroll_->viewport()->mapFromGlobal(global)); });
	connect(rest_, &Lane::dragLeftLane, this, &Window::stopAutoScroll);
	lv->addWidget(rest_);

	// Faders past the plan: one dashed, locked row (c-refined-1, 6).
	lockedGroup_ = new QFrame(lanesBox);
	lockedGroup_->setObjectName(QStringLiteral("lockedGroup"));
	auto *lg = new QVBoxLayout(lockedGroup_);
	lg->setContentsMargins(8, 4, 8, 4);
	lg->setSpacing(4);
	auto *lgh = new QHBoxLayout;
	lgh->setSpacing(7);
	lockedToggle_ = new QToolButton(lockedGroup_);
	lockedToggle_->setObjectName(QStringLiteral("lockedToggle"));
	lockedToggle_->setProperty("flat", true);
	lockedToggle_->setText(QStringLiteral("▸"));
	lockedToggle_->setAccessibleName(QStringLiteral("Show the locked faders"));
	lgh->addWidget(lockedToggle_);
	lockedGlyph_ = new QLabel(lockedGroup_);
	lockedGlyph_->setAccessibleName(QStringLiteral("Locked"));
	lgh->addWidget(lockedGlyph_);
	lockedTitle_ = new QLabel(lockedGroup_);
	lockedTitle_->setObjectName(QStringLiteral("lockedTitle"));
	lockedTitle_->setFont(scaled(lockedTitle_->font(), 1.08, true));
	lockedTitle_->setProperty("muted", true);
	lgh->addWidget(lockedTitle_);
	lgh->addStretch(1);
	lockedWhy_ = mutedLabel(QString(), lockedGroup_);
	lockedWhy_->setObjectName(QStringLiteral("lockedWhy"));
	lockedWhy_->setFont(scaled(lockedWhy_->font(), 0.92, false));
	lgh->addWidget(lockedWhy_);
	auto *upgrade = new QPushButton(QStringLiteral("Upgrade…"), lockedGroup_);
	upgrade->setObjectName(QStringLiteral("upgrade"));
	upgrade->setProperty("flat", true);
	upgrade->setCursor(Qt::PointingHandCursor);
	upgrade->setAutoDefault(false);
	upgrade->setToolTip(QStringLiteral("Opens the Faders portal, where you can change your plan."));
	connect(upgrade, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl(QStringLiteral("https://faders.tv/portal/"))); });
	lgh->addWidget(upgrade);
	lg->addLayout(lgh);
	lockedBody_ = new QWidget(lockedGroup_);
	auto *lockedOuter = new QVBoxLayout(lockedBody_);
	lockedOuter->setContentsMargins(0, 0, 0, 4);
	lockedOuter->setSpacing(7);
	lockedNote_ = mutedLabel(QString(), lockedBody_);
	lockedNote_->setObjectName(QStringLiteral("lockedNote"));
	lockedNote_->setWordWrap(true);
	lockedOuter->addWidget(lockedNote_);
	lockedLayout_ = new QVBoxLayout;
	lockedLayout_->setSpacing(7);
	lockedOuter->addLayout(lockedLayout_);
	lockedBody_->hide();
	lg->addWidget(lockedBody_);
	connect(lockedToggle_, &QToolButton::clicked, this, [this] {
		lockedBody_->setVisible(!lockedBody_->isVisible());
		lockedToggle_->setText(lockedBody_->isVisible() ? QStringLiteral("▾") : QStringLiteral("▸"));
	});
	lockedGroup_->setAcceptDrops(true);
	lockedGroup_->installEventFilter(this);
	// The whole row opens it, not just the arrow.
	lockedTitle_->installEventFilter(this);
	lockedWhy_->installEventFilter(this);
	lv->addWidget(lockedGroup_);

	addFader_ = new QPushButton(QStringLiteral("+ Add a fader"), lanesBox);
	addFader_->setObjectName(QStringLiteral("addFader"));
	addFader_->setProperty("flat", true);
	addFader_->setAutoDefault(false);
	connect(addFader_, &QPushButton::clicked, this, [this] {
		QStringList names = faderNames();
		int n = names.size() + 1;
		QString name;
		do
			name = QStringLiteral("Fader %1").arg(n++);
		while (names.contains(name, Qt::CaseInsensitive));
		names << name;
		pendingRename_ = int(names.size()) - 1;
		setFaders(names);
	});
	auto *addRow = new QHBoxLayout;
	addRow->addWidget(addFader_);
	addRow->addStretch(1);
	lv->addLayout(addRow);
	lv->addStretch(1);
	scroll->setWidget(lanesBox);
	lc->addWidget(scroll, 1);
	// A drag near the top or bottom edge scrolls the lanes (faster nearer the edge).
	scroll->viewport()->setAcceptDrops(true);
	scroll->viewport()->installEventFilter(this);
	autoScroll_ = new QTimer(this);
	autoScroll_->setInterval(30);
	connect(autoScroll_, &QTimer::timeout, this, [this] {
		const int speed = autoScrollY_ < 0 ? 0 : autoScrollSpeed(autoScrollY_, lanesScroll_->viewport()->height());
		if (!speed) {
			autoScroll_->stop();
			return;
		}
		QScrollBar *bar = lanesScroll_->verticalScrollBar();
		const int was = bar->value();
		bar->setValue(bar->value() + speed);
		if (bar->value() != was)
			movedUnderDrag_ = true; // what's under the pointer changed without a drag move
	});
	lanesColumn->installEventFilter(this);
	split->addWidget(lanesColumn, 1);
	lp->addLayout(split, 1);

	// ── Footer: links, and Close (no OK, Cancel or Apply: changes apply as they're made) ──
	auto *footerBar = new QFrame(this);
	footerBar->setObjectName(QStringLiteral("footer"));
	auto *footer = new QHBoxLayout(footerBar);
	footer->setContentsMargins(10, 5, 10, 5);
	footer_ = mutedLabel(QString(), footerBar);
	footer_->setTextFormat(Qt::RichText);
	footer_->setOpenExternalLinks(true);
	footer_->setFont(scaled(footer_->font(), 0.92, false));
	footer->addWidget(footer_, 1);
	// Debug info… (c-refined-1's footer): a preview of what would be shared; nothing uploads.
	auto *debug = new QPushButton(QStringLiteral("Debug info…"), footerBar);
	debug->setObjectName(QStringLiteral("debugInfo"));
	debug->setAccessibleName(QStringLiteral("Debug info"));
	debug->setAutoDefault(false);
	debug->setToolTip(QStringLiteral("See, copy or save what Faders support would need. Nothing is sent automatically."));
	connect(debug, &QPushButton::clicked, this, &Window::openDebugInfo);
	footer->addWidget(debug);
	close_ = new QPushButton(QStringLiteral("Close"), footerBar);
	close_->setAutoDefault(false);
	footer->addWidget(close_);
	root->addWidget(footerBar);
	connect(close_, &QPushButton::clicked, this, &QWidget::close);

	applyTheme();

	// Meters: polled at meter rate while the window shows (never per audio callback); only the
	// chips on screen are metered, worked out again a moment after anything moves.
	meterTimer_ = new QTimer(this);
	meterTimer_->setInterval(METER_INTERVAL_MS);
	connect(meterTimer_, &QTimer::timeout, this, &Window::pollMeters);
	watchTimer_ = new QTimer(this);
	watchTimer_->setSingleShot(true);
	watchTimer_->setInterval(80);
	connect(watchTimer_, &QTimer::timeout, this, &Window::updateWatched);
	connect(lanesScroll_->verticalScrollBar(), &QScrollBar::valueChanged, watchTimer_, qOverload<>(&QTimer::start));
	connect(rest_, &Lane::expandedChanged, watchTimer_, qOverload<>(&QTimer::start));
	connect(rest_, &Lane::visibilityChanged, watchTimer_, qOverload<>(&QTimer::start));
	connect(lockedToggle_, &QToolButton::clicked, watchTimer_, qOverload<>(&QTimer::start));

	// The plugin says when something changed; many changes at once are read once.
	refreshTimer_ = new QTimer(this);
	refreshTimer_->setSingleShot(true);
	refreshTimer_->setInterval(16);
	connect(refreshTimer_, &QTimer::timeout, this, &Window::refresh);
	connect(backend_, &Backend::changed, refreshTimer_, qOverload<>(&QTimer::start));
	refresh();
}

// The look follows OBS's theme: worked out again whenever the palette changes (Yami → Light).
void Window::applyTheme()
{
	theme_ = Theme::from(palette());
	setStyleSheet(theme_.styleSheet());
	lockedGlyph_->setPixmap(lockPixmap(theme_.lock, devicePixelRatioF()));
}

void Window::changeEvent(QEvent *event)
{
	QWidget::changeEvent(event);
	if (event->type() == QEvent::WindowStateChange && meterTimer_) {
		if (isMinimized())
			stopMeters(); // not every platform hides a minimized window
		else if (isVisible() && !meterTimer_->isActive()) {
			meterTimer_->start();
			watchTimer_->start();
		}
	}
	if (event->type() == QEvent::DevicePixelRatioChange)
		lockedGlyph_->setPixmap(lockPixmap(theme_.lock, devicePixelRatioF())); // sharp on the new screen
	if (event->type() == QEvent::PaletteChange && !inThemeChange_) {
		inThemeChange_ = true;
		applyTheme();
		if (backend_)
			refreshTimer_->start();
		inThemeChange_ = false;
	}
}

void Window::buildStatus(QVBoxLayout *into)
{
	// One line (c-refined-1): ● Connected as NightOwlPlays LIVE  3 of 50 viewers mixing · Pro · 4 of 4 faders
	statusCard_ = new QFrame(this);
	statusCard_->setObjectName(QStringLiteral("statusBar"));
	auto *h = new QHBoxLayout(statusCard_);
	h->setContentsMargins(10, 7, 10, 7);
	h->setSpacing(8);
	statusDot_ = new QLabel(QStringLiteral("●"), statusCard_);
	h->addWidget(statusDot_);
	statusTitle_ = new QLabel(statusCard_);
	statusTitle_->setObjectName(QStringLiteral("statusTitle"));
	statusTitle_->setTextFormat(Qt::PlainText);
	statusTitle_->setFont(scaled(statusTitle_->font(), 1.0, true));
	h->addWidget(statusTitle_);
	statusLive_ = new QLabel(QStringLiteral("LIVE"), statusCard_);
	statusLive_->setProperty("tag", QStringLiteral("live"));
	statusLive_->setFont(scaled(statusLive_->font(), 0.8, true));
	h->addWidget(statusLive_);
	statusDetail_ = mutedLabel(QString(), statusCard_);
	statusDetail_->setObjectName(QStringLiteral("statusDetail"));
	statusDetail_->setTextFormat(Qt::RichText);
	statusDetail_->setOpenExternalLinks(false); // "faders:debug" opens Debug info…; the rest a browser
	connect(statusDetail_, &QLabel::linkActivated, this, [this](const QString &link) {
		if (link == QLatin1String("faders:debug"))
			openDebugInfo();
		else
			QDesktopServices::openUrl(QUrl(link));
	});
	statusDetail_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	h->addWidget(statusDetail_, 1);
	statusMeta_ = statusDetail_; // one line: detail · meta
	statusFine_ = statusDetail_;
	settingsToggle_ = new QToolButton(statusCard_);
	settingsToggle_->setObjectName(QStringLiteral("settingsToggle"));
	settingsToggle_->setText(QStringLiteral("Settings"));
	settingsToggle_->setCheckable(true);
	settingsToggle_->setToolTip(QStringLiteral("Your plugin key, and whether Faders sends audio"));
	h->addWidget(settingsToggle_);
	into->addWidget(statusCard_);
}

void Window::buildSettings(QVBoxLayout *into)
{
	settingsBody_ = new QFrame(this);
	settingsBody_->setObjectName(QStringLiteral("settingsPanel"));
	auto *b = new QVBoxLayout(settingsBody_);
	b->setContentsMargins(28, 6, 10, 8);
	b->setSpacing(5);
	enabled_ = new QCheckBox(QStringLiteral("Send audio to Faders"), settingsBody_);
	enabled_->setObjectName(QStringLiteral("enabled"));
	connect(enabled_, &QCheckBox::clicked, this, [this](bool on) { backend_->setEnabled(on); });
	b->addWidget(enabled_);
	auto *keyRow = new QHBoxLayout;
	keyRow->addWidget(new QLabel(QStringLiteral("Plugin key"), settingsBody_));
	key_ = new QLineEdit(settingsBody_);
	key_->setObjectName(QStringLiteral("key"));
	key_->setEchoMode(QLineEdit::Password);
	key_->setAccessibleName(QStringLiteral("Plugin key"));
	key_->setToolTip(QStringLiteral("Your key from the Faders portal. It isn't your Twitch or YouTube stream key."));
	key_->setMaximumWidth(360);
	keyRow->addWidget(key_, 1);
	auto *show = new QToolButton(settingsBody_);
	show->setText(QStringLiteral("Show"));
	show->setCheckable(true);
	connect(show, &QToolButton::toggled, this, [this, show](bool on) {
		key_->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
		show->setText(on ? QStringLiteral("Hide") : QStringLiteral("Show"));
	});
	keyRow->addWidget(show);
	auto *hint = mutedLabel(QStringLiteral("Manage your keys in the <a href=\"https://faders.tv/portal/#plugin-keys\">Faders portal</a>."), settingsBody_);
	hint->setTextFormat(Qt::RichText);
	hint->setOpenExternalLinks(true);
	keyRow->addSpacing(8);
	keyRow->addWidget(hint);
	keyRow->addStretch(1);
	b->addLayout(keyRow);
	// A key applies when you're done with it (Enter, or leaving the field), not per keystroke.
	connect(key_, &QLineEdit::editingFinished, this, [this] {
		if (key_->text().trimmed() != snap_.key)
			backend_->setKey(key_->text().trimmed());
	});
	onlyLive_ = new QCheckBox(QStringLiteral("Only connect while I'm live"), settingsBody_);
	onlyLive_->setObjectName(QStringLiteral("onlyLive"));
	onlyLive_->setToolTip(QStringLiteral("Untick to stay connected whenever OBS is open, for example to try it with a viewer before going live."));
	connect(onlyLive_, &QCheckBox::clicked, this, [this](bool on) { backend_->setOnlyLive(on); });
	b->addWidget(onlyLive_);
	settingsBody_->hide();
	connect(settingsToggle_, &QToolButton::toggled, settingsBody_, &QWidget::setVisible);
	into->addWidget(settingsBody_);
}

void Window::refresh()
{
	refreshTimer_->stop();
	// Not during a drag: QDrag::exec runs its own event loop, and rebuilding now would delete or
	// move the chip (or reset the list) the drag started from. Once it's over.
	if (dragging_) {
		refreshPending_ = true;
		return;
	}
	// Keep keyboard focus on the same source, wherever it moved to.
	QString focusedChip;
	if (auto *c = qobject_cast<Chip *>(QApplication::focusWidget()); c && isAncestorOf(c))
		focusedChip = c->uuid();
	const QStringList namesBefore = faderNames();
	const QString splitBefore = snap_.split.fader;
	snap_ = backend_->snapshot();
	// Undo's journals name faders: follow a change made anywhere (a script too), and forget a move
	// that would put a source back onto a fader split since (it takes one per platform).
	if (namesBefore != faderNames())
		followFaderChange(namesBefore, faderNames());
	if (!snap_.split.fader.isEmpty() && !sameFader(snap_.split.fader, splitBefore))
		forgetMovesOnto(snap_.split.fader);
	applyStatus();
	applySettings();
	applyLanes();
	palette_->setSnapshot(snap_);
	if (!focusedChip.isEmpty())
		focusChip(focusedChip);
	if (isVisible())
		watchTimer_->start(); // chips came and went
	QStringList still;
	for (const auto &u : selected_)
		if (snap_.find(u) || (u.startsWith(QLatin1String("track:")) && snap_.trackFader(u.mid(6).toInt())))
			still << u;
	setSelection(still);
	fixTabOrder();
	footer_->setText(QStringLiteral("Faders %1 · <a href=\"https://faders.tv/docs/streamer-setup/\">Setup guide</a> · "
					"<a href=\"https://faders.tv/portal/\">Portal</a> · <a href=\"https://faders.tv/support/\">Help</a>")
				 .arg(snap_.version.toHtmlEscaped()));
	if (pendingRename_ >= 0) {
		if (Lane *l = lane(pendingRename_)) {
			if (l->isLocked()) { // past the plan: it's in the locked group, so open that first
				lockedBody_->show();
				lockedToggle_->setText(QStringLiteral("▾"));
				showFeedback(QStringLiteral("Fader %1 is past your plan, so it's locked: its sources play in Everything else.").arg(pendingRename_ + 1));
			}
			l->startRename();
		}
		pendingRename_ = -1;
	}
}

void Window::applyStatus()
{
	const Status &st = snap_.status;
	statusDot_->setStyleSheet(QStringLiteral("QLabel { color: %1; }").arg(theme_.toneEdge[int(st.tone)].name()));
	statusTitle_->setText(st.title);
	statusTitle_->setAccessibleName(QStringLiteral("Status: %1").arg(st.title));
	statusLive_->setVisible(st.live);
	QStringList parts;
	if (!st.detailHtml.isEmpty())
		parts << st.detailHtml;
	if (!st.metaHtml.isEmpty())
		parts << st.metaHtml;
	// Something's wrong: the way to send support what they'd need is right there.
	if (st.tone == Tone::Error)
		parts << QStringLiteral("<a href=\"faders:debug\">Copy debug info for support…</a>");
	statusDetail_->setText(parts.join(QStringLiteral(" · ")));
	statusDetail_->setToolTip(st.fine);

	while (QLayoutItem *item = calloutsLayout_->takeAt(0)) {
		if (QWidget *w = item->widget()) {
			w->hide();
			w->deleteLater(); // a link in it may be what was just clicked
		}
		delete item;
	}
	for (const auto &c : snap_.callouts) {
		auto *f = new QFrame(callouts_);
		const QString name = QStringLiteral("callout_") + c.id;
		f->setObjectName(name);
		f->setStyleSheet(QStringLiteral("QFrame#%1 { border-left: 4px solid %2; border-bottom: 1px solid %3; background: %4; }")
					 .arg(name, theme_.toneEdge[int(c.tone)].name(), theme_.border.name(), theme_.toneFill[int(c.tone)].name()));
		auto *v = new QHBoxLayout(f);
		v->setContentsMargins(10, 6, 10, 6);
		v->setSpacing(8);
		auto *t = new QLabel(QStringLiteral("<b>%1</b>").arg(c.titleHtml), f);
		t->setTextFormat(Qt::RichText);
		v->addWidget(t);
		auto *body = new QLabel(c.bodyHtml, f);
		body->setTextFormat(Qt::RichText);
		body->setWordWrap(true);
		body->setOpenExternalLinks(true);
		v->addWidget(body, 1);
		calloutsLayout_->addWidget(f);
	}
	callouts_->setVisible(!snap_.callouts.isEmpty());
}

void Window::applySettings()
{
	enabled_->setChecked(snap_.enabled);
	onlyLive_->setChecked(snap_.onlyLive);
	onlyLive_->setEnabled(snap_.enabled);
	key_->setEnabled(snap_.enabled);
	if (!key_->hasFocus())
		key_->setText(snap_.key);
	QString summary;
	if (!snap_.enabled)
		summary = QStringLiteral("Off: not sending audio");
	else if (snap_.key.isEmpty())
		summary = QStringLiteral("No plugin key yet");
	else
		summary = QStringLiteral("Sending audio · key …%1 · %2").arg(snap_.key.right(4), snap_.onlyLive ? QStringLiteral("only while live") : QStringLiteral("whenever OBS is open"));
	settingsToggle_->setToolTip(summary);
	settingsToggle_->setAccessibleDescription(summary);
	// Opened when something needs doing there: on the first read, or when the key goes missing.
	// After that it's the streamer's to open or close.
	const bool needs = snap_.key.isEmpty() || !snap_.enabled;
	if (!settingsShown_ || (needs && !settingsNeeded_))
		settingsToggle_->setChecked(needs);
	settingsNeeded_ = needs;
	settingsShown_ = true;
}

Chip *Window::chipFor(const Source &s)
{
	QPointer<Chip> &c = chips_[s.uuid];
	if (!c) {
		c = new Chip(s.uuid, this);
		connect(c, &Chip::menuRequested, this, [this](const QString &uuid, const QPoint &at) { moveMenu(selected_.contains(uuid) ? selected_ : QStringList{uuid})->popup(at); });
		connect(c, &Chip::removeRequested, this, [this](const QString &uuid) { moveSources({uuid}, QStringLiteral("x:rest")); });
		connect(c, &Chip::clicked, this, &Window::selectChip);
		connect(c, &Chip::toggleRequested, this, [this](const QString &uuid) { selectChip(uuid, Qt::ControlModifier); });
		connect(c, &Chip::navigate, this, &Window::navigateFrom);
		connect(c, &Chip::selectAllRequested, this, [this](const QString &uuid) {
			if (Lane *l = laneOf(uuid)) {
				QStringList all;
				for (Chip *x : l->tabChips())
					if (!x->isHidden())
						all << x->uuid();
				setSelection(all);
			}
		});
		connect(c, &Chip::dragRequested, this, [this](const QString &uuid) {
			// Out of the chip's own mouse event: a refresh during the drag may delete that chip.
			const QStringList what = selected_.contains(uuid) ? selected_ : QStringList{uuid};
			QTimer::singleShot(0, this, [this, what] { startDrag(what); });
		});
	}
	QString where;
	if (s.uuid.startsWith(QLatin1String("track:")) && s.lane >= 0 && s.lane < snap_.faders.size())
		where = QStringLiteral("OBS track on %1: every source ticked for it plays there, in its box").arg(snap_.faders[s.lane].name);
	else if (s.viaTrack > 0 && s.lane >= 0 && s.lane < snap_.faders.size())
		where = s.state == QLatin1String("locked") ? QStringLiteral("on %1 in Track %2's box, locked: plays in Everything else").arg(snap_.faders[s.lane].name).arg(s.viaTrack)
							     : QStringLiteral("on %1 in Track %2's box").arg(snap_.faders[s.lane].name).arg(s.viaTrack);
	else if (s.lane >= 0 && s.lane < snap_.faders.size())
		where = s.state == QLatin1String("locked") ? QStringLiteral("on %1, locked: plays in Everything else").arg(snap_.faders[s.lane].name)
							     : QStringLiteral("on %1").arg(snap_.faders[s.lane].name);
	else if (s.state == QLatin1String("deleted")) // a track on a gone fader takes nothing: its own
		where = QStringLiteral("in Everything else (its fader \"%1\" is gone)").arg(s.saved);
	else
		where = QStringLiteral("in Everything else");
	// Not carried by the stream (off its track, or Monitor Only): viewers don't hear it anywhere. On a
	// fader the mixer leaves it out; and Everything else is the stream's track minus the faders, so
	// it isn't in there either.
	const QString notHeard = snap_.notInStreamWhy(s);
	if (!notHeard.isEmpty())
		where = s.lane >= 0 ? where + QStringLiteral(", but it %1, so viewers don't hear it").arg(notHeard)
				    : where.replace(QStringLiteral("in Everything else"), QStringLiteral("not in your stream: it %1").arg(notHeard)); // keeps why it's not on a fader
	// Not in the stream: say so on the chip itself. (In a box, the box says which track.)
	QString text = s.name;
	if (!notHeard.isEmpty())
		text += QStringLiteral(" · not in stream");
	c->set(text, s.lane >= 0, where);
	QString tip = s.name;
	if (s.uuid.startsWith(QLatin1String("track:")))
		tip = QStringLiteral("OBS %1 on %2: every source ticked for it plays here. Remove the track to send them all to Everything else.\nTake one out and the box breaks: %1 comes off %2, its other sources stay here on their own.").arg(QStringLiteral("Track ") + s.uuid.mid(6), snap_.faders.value(s.lane).name);
	else if (s.viaTrack > 0)
		tip += QStringLiteral("\nIn Track %1's box: it's ticked for Track %1. Move it anywhere else and the box breaks (Track %1 comes off; the others stay on %2).").arg(s.viaTrack).arg(snap_.faders.value(s.lane).name);
	if (s.uuid.startsWith(QLatin1String("track:")))
		; // a track: no stream notes
	else if (s.monitorOnly)
		tip += QStringLiteral("\nNot in your stream: its Audio Monitoring is Monitor Only. Set it to Monitor Off or Monitor and Output in Advanced Audio Properties for viewers to hear it.");
	else if (!notHeard.isEmpty())
		tip += snap_.split.on && snap_.split.track >= 1 && snap_.split.track != snap_.streamTrack
			       ? QStringLiteral("\nNot in your stream: tick Track %1 (or YouTube's Track %2) in Advanced Audio Properties for viewers to hear it.").arg(snap_.streamTrack).arg(snap_.split.track)
			       : QStringLiteral("\nNot in your stream: tick Track %1 in Advanced Audio Properties for viewers to hear it.").arg(snap_.streamTrack);
	if (s.state == QLatin1String("deleted"))
		tip += QStringLiteral("\nIts fader \"%1\" is gone. Name a fader that again to bring it back.").arg(s.saved);
	else if (s.state == QLatin1String("dropped"))
		tip += QStringLiteral("\nPlays in Everything else for this stream: it isn't in your stream the same way.");
	else if (s.state == QLatin1String("parked"))
		tip += QStringLiteral("\n%1's YouTube source. It plays in Everything else until the split is on.").arg(snap_.split.fader);
	else if (s.state == QLatin1String("extra"))
		tip += QStringLiteral("\n%1 takes one source per platform.").arg(snap_.split.fader);
	else if (s.state == QLatin1String("unmixed"))
		tip += QStringLiteral("\nPast the mixer's limit of 256 sources: always plays in Everything else.");
	c->setToolTip(tip + (s.uuid.startsWith(QLatin1String("track:")) ? QStringLiteral("\nRight-click or M: Move to…  ·  ✕ or Delete: move all its sources to Everything else")
			     : s.viaTrack > 0                         ? QStringLiteral("\nRight-click or M: Move to…  ·  ✕ or Delete: Everything else (breaks the box)")
			     : s.lane >= 0                            ? QStringLiteral("\nRight-click or M: Move to…  ·  ✕ or Delete: Everything else")
								      : QStringLiteral("\nRight-click or M: Move to…")));
	return c;
}

void Window::applyLanes()
{
	const int n = int(snap_.faders.size());
	while (lanes_.size() > n)
		delete lanes_.takeLast();
	while (lanes_.size() < n) {
		auto *l = new Lane(int(lanes_.size()), this);
		const int i = l->index();
		l->commitRename = [this, i](const QString &text) -> QString {
			QStringList names = faderNames();
			if (i >= names.size())
				return QString();
			QStringList others = names;
			others.removeAt(i);
			QVector<QByteArray> bytes;
			for (const auto &o : others)
				bytes << o.toUtf8();
			QVector<const char *> ptrs;
			for (const auto &b : bytes)
				ptrs << b.constData();
			const QByteArray typed = text.toUtf8();
			const fdr_name_problem p = fdr_name_check(typed.constData(), ptrs.data(), int(ptrs.size()));
			if (p != FDR_NAME_OK)
				return QString::fromUtf8(fdr_name_problem_text(p));
			const QStringList before = names;
			names[i] = text.trimmed();
			QString error;
			if (!backend_->setFaders(names, &error))
				return error.isEmpty() ? QStringLiteral("That name didn't work.") : error;
			followFaderChange(before, names);
			refresh();
			return QString();
		};
		connect(l, &Lane::clearRequested, this, &Window::clearFader);
		connect(l, &Lane::removeRequested, this, [this](int index) {
			QStringList names = faderNames();
			if (index >= 0 && index < names.size()) {
				names.removeAt(index);
				setFaders(names);
			}
		});
		connect(l, &Lane::moveRequested, this, [this](int index, int delta) {
			QStringList names = faderNames();
			const int to = index + delta;
			if (to >= 0 && to < names.size()) {
				names.swapItemsAt(index, to);
				setFaders(names);
			}
		});
		connect(l, &Lane::splitRequested, this, [this](int index, bool on) {
			QString error;
			if (index < snap_.faders.size() && !backend_->setSplit(snap_.faders[index].name, on, &error))
				showFeedback(error);
			refreshTimer_->start();
		});
		connect(l, &Lane::upgradeRequested, this, [](const QString &plan) {
			const bool studio = plan.compare(QLatin1String("Studio"), Qt::CaseInsensitive) == 0;
			QDesktopServices::openUrl(QUrl(QString::fromLatin1(studio ? UPGRADE_STUDIO_URL : UPGRADE_PRO_URL)));
		});
		connect(l, &Lane::youtubeTrackPicked, this, [this](int track) { backend_->setYoutubeTrack(track); });
		connect(l, &Lane::dropRequested, this, &Window::dropOnLane);
		connect(l, &Lane::expandedChanged, this, [this] {
			if (dragging_ || autoScrollY_ >= 0)
				movedUnderDrag_ = true;
		});
		connect(l, &Lane::expandedChanged, watchTimer_, qOverload<>(&QTimer::start));
		connect(l, &Lane::visibilityChanged, watchTimer_, qOverload<>(&QTimer::start));
		connect(l, &Lane::dragHover, this, [this](const QPoint &global) { autoScrollAt(lanesScroll_->viewport()->mapFromGlobal(global)); });
		connect(l, &Lane::dragLeftLane, this, &Window::stopAutoScroll);
		lanes_.push_back(l);
	}

	// Chips: one per source, kept across refreshes (focus and selection stay put).
	QHash<QString, bool> seen;
	QVector<QVector<Chip *>> byLane(n);
	QVector<Chip *> rest;
	QVector<QVector<LaneBox>> boxesIn(n);
	QVector<const Source *> order;
	for (const auto &s : snap_.sources)
		order << &s;
	std::stable_sort(order.begin(), order.end(), [](const Source *a, const Source *b) { return a->name.compare(b->name, Qt::CaseInsensitive) < 0; });
	// A track on a fader: a box in that lane, its label chip ("Track 3": ✕ takes it off; it drags
	// like a source) around the sources it brought there (placement.h).
	QHash<int, QPair<int, int>> boxAt; // track → (lane, index in boxesIn[lane])
	QVector<const TrackFader *> onFaders;
	for (const auto &tf : snap_.trackFaders)
		onFaders << &tf;
	std::sort(onFaders.begin(), onFaders.end(), [](const TrackFader *a, const TrackFader *b) { return a->track < b->track; });
	for (const TrackFader *tf : onFaders) {
		if (tf->lane < 0 || tf->lane >= n)
			continue;
		Source t;
		t.uuid = QStringLiteral("track:%1").arg(tf->track);
		t.name = QStringLiteral("Track %1").arg(tf->track);
		t.lane = tf->lane;
		t.state = tf->state;
		t.savedKind = QStringLiteral("fader");
		LaneBox b;
		b.track = tf->track;
		b.head = chipFor(t);
		seen.insert(t.uuid, true);
		boxAt.insert(tf->track, {tf->lane, int(boxesIn[tf->lane].size())});
		boxesIn[tf->lane] << b;
	}
	Chip *tw = nullptr, *yt = nullptr;
	for (const Source *s : order) {
		Chip *c = chipFor(*s);
		seen.insert(s->uuid, true);
		if (s->lane >= 0 && s->lane < n) {
			const auto box = boxAt.value(s->viaTrack, {-1, -1});
			if (s->lane == snap_.split.lane && s->uuid == snap_.split.twitch)
				tw = c;
			else if (s->lane == snap_.split.lane && s->uuid == snap_.split.youtube)
				yt = c;
			else if (s->viaTrack > 0 && box.first == s->lane)
				boxesIn[s->lane][box.second].members << c;
			else
				byLane[s->lane] << c; // on the split fader: anything else saved there (a locked split)
		} else {
			rest << c;
		}
	}
	for (auto it = chips_.begin(); it != chips_.end();) {
		if (!seen.contains(it.key())) {
			// Later, not now: this can run inside the chip's own click (✕ on a stale chip).
			if (it.value()) {
				it.value()->hide();
				it.value()->deleteLater();
			}
			it = chips_.erase(it);
		} else {
			++it;
		}
	}

	// Open faders in order, then the locked ones in their own group.
	while (QLayoutItem *item = lanesLayout_->takeAt(0))
		delete item;
	while (QLayoutItem *item = lockedLayout_->takeAt(0))
		delete item;
	int firstLocked = -1, lastLocked = -1;
	QString unlock;
	for (int i = 0; i < n; i++) {
		Lane *l = lanes_[i];
		const Fader &f = snap_.faders[i];
		const bool isSplit = snap_.split.lane == i && !snap_.split.fader.isEmpty();
		l->setFader(f, isSplit ? &snap_.split : nullptr, i == n - 1);
		if (isSplit) {
			QVector<Chip *> others; // no box on a split fader: what's on it is listed under the slots
			for (const auto &b : boxesIn[i])
				others << b.head << b.members;
			l->setSlots(tw, yt, others + byLane[i]);
		} else {
			l->setChips(byLane[i], boxesIn[i]);
		}
		if (f.locked) {
			lockedLayout_->addWidget(l);
			if (firstLocked < 0) {
				firstLocked = i;
				unlock = f.unlockPlan;
			}
			lastLocked = i;
		} else {
			lanesLayout_->addWidget(l);
		}
		l->show();
	}
	rest_->setChips(rest);
	// Alerts are sources (listed, placed like any); what Everything else has besides them is the
	// sound no source makes: transitions'.
	rest_->setNote(firstLocked >= 0 ? QStringLiteral("plus transition sounds and the locked faders") : QStringLiteral("plus transition sounds"));
	lockedGroup_->setVisible(firstLocked >= 0);
	if (firstLocked >= 0) {
		lockedTitle_->setText(firstLocked == lastLocked ? QStringLiteral("Fader %1").arg(firstLocked + 1)
								: QStringLiteral("Faders %1–%2").arg(firstLocked + 1).arg(lastLocked + 1));
		// c-refined-1: "Locked · Studio plan"; the rest of the story in the tooltip and spoken name.
		lockedWhy_->setText(unlock.isEmpty() ? QStringLiteral("Locked") : QStringLiteral("Locked · %1 plan").arg(unlock));
		const QString why = QStringLiteral("Not in your plan%1: their audio plays in Everything else, and your choices are kept.")
					    .arg(unlock.isEmpty() ? QString() : QStringLiteral(" (they need %1)").arg(unlock));
		lockedWhy_->setToolTip(why);
		lockedNote_->setText(why);
		lockedTitle_->setToolTip(why);
		lockedGroup_->setAccessibleName(QStringLiteral("%1, locked. %2").arg(lockedTitle_->text(), why));
	}
	addFader_->setEnabled(n < snap_.maxFaders);
	addFader_->setToolTip(n < snap_.maxFaders ? QStringLiteral("Add a fader at the end. Your plan decides how many are sent.")
						 : QStringLiteral("There can be %1 faders at most.").arg(snap_.maxFaders));
}

Lane *Window::lane(int index) const
{
	if (index < 0)
		return rest_;
	return index < lanes_.size() ? lanes_[index] : nullptr;
}

QStringList Window::faderNames() const
{
	QStringList names;
	for (const auto &f : snap_.faders)
		names << f.name;
	return names;
}

// Undo history names faders (the plugin's journals): follow a rename, and forget a move that
// would put something back on a fader that's gone (it would land on a different fader that later
// took the name, or nowhere).
void Window::followFaderChange(const QStringList &before, const QStringList &after)
{
	QStringList from, to, removed;
	if (before.size() == after.size()) {
		for (int i = 0; i < before.size(); i++)
			if (!sameFader(before[i], after[i]) && indexOfFader(after, before[i]) < 0 && indexOfFader(before, after[i]) < 0)
				from << before[i], to << after[i];
	}
	for (const auto &b : before)
		if (indexOfFader(after, b) < 0 && indexOfFader(from, b) < 0)
			removed << b;
	// false: it puts something back on a removed fader.
	auto fix = [&](QByteArray &journal) -> bool {
		QJsonObject root = QJsonDocument::fromJson(journal).object();
		QJsonArray items = root.value(QLatin1String("undo")).toArray();
		for (int i = 0; i < items.size(); i++) {
			QJsonObject x = items[i].toObject();
			const QString name = x.value(QLatin1String("fader")).toString();
			const bool names = !name.isEmpty() && (x.contains(QLatin1String("track")) || x.value(QLatin1String("had")).toBool());
			if (!names)
				continue;
			if (indexOfFader(removed, name) >= 0)
				return false;
			const int r = indexOfFader(from, name);
			if (r >= 0) {
				x.insert(QLatin1String("fader"), to[r]);
				items[i] = x;
			}
		}
		root.insert(QLatin1String("undo"), items);
		journal = QJsonDocument(root).toJson(QJsonDocument::Compact);
		return true;
	};
	for (int i = int(history_.size()) - 1; i >= 0; i--) {
		bool keep = true;
		for (auto &j : history_[i].undo)
			keep = fix(j) && keep;
		if (!keep)
			history_.removeAt(i);
	}
	updateUndo();
}

void Window::forgetMovesOnto(const QString &fader)
{
	for (int i = int(history_.size()) - 1; i >= 0; i--) {
		bool onto = false;
		for (const auto &j : history_[i].undo)
			for (const auto &v : QJsonDocument::fromJson(j).object().value(QLatin1String("undo")).toArray()) {
				const QJsonObject x = v.toObject();
				const bool names = x.contains(QLatin1String("track")) || x.value(QLatin1String("had")).toBool();
				onto = onto || (names && sameFader(x.value(QLatin1String("fader")).toString(), fader));
			}
		if (onto)
			history_.removeAt(i);
	}
	updateUndo();
}

void Window::setFaders(const QStringList &names)
{
	QString error;
	const QStringList before = faderNames();
	if (!backend_->setFaders(names, &error))
		showFeedback(error);
	else
		followFaderChange(before, names);
	// Not now: this runs inside a lane's own menu action, and the lane may be the one removed.
	refreshTimer_->start();
}

void Window::showLanes()
{
	watchTimer_->start();
}

QMenu *Window::moveMenu(const QStringList &uuids)
{
	delete menu_.data();
	menu_ = new QMenu(this);
	menu_->setObjectName(QStringLiteral("moveMenu"));
	if (uuids.size() == 1 && uuids[0].startsWith(QLatin1String("track:")))
		return trackMenu(uuids[0]);
	QVector<const Source *> picked;
	for (const auto &u : uuids)
		if (const Source *s = snap_.find(u))
			picked << s;
	// Names go into menu texts, where & would underline the next letter instead of showing.
	auto esc = [](QString t) { return t.replace(QLatin1Char('&'), QStringLiteral("&&")); };
	const QString who = picked.size() == 1 ? esc(picked[0]->name) : QStringLiteral("%1 sources").arg(picked.size());
	auto *title = menu_->addAction(QStringLiteral("Move %1 to").arg(who));
	title->setEnabled(false);
	auto allIn = [&](int lane) { // in a box there counts: it plays there
		for (const Source *s : picked)
			if (s->lane != lane)
				return false;
		return !picked.isEmpty();
	};
	auto add = [&](const QString &text, const QString &value, bool enabled) {
		QAction *a = menu_->addAction(text);
		a->setEnabled(enabled);
		const QStringList list = uuids;
		connect(a, &QAction::triggered, this, [this, list, value] { moveSources(list, value); });
		return a;
	};
	QVector<int> locked;
	for (int i = 0; i < snap_.faders.size(); i++) {
		const Fader &f = snap_.faders[i];
		if (f.locked) {
			locked << i;
			continue;
		}
		const QString num = QString::number(i + 1);
		const int count = snap_.countIn(i);
		if (snap_.split.lane == i && !snap_.split.fader.isEmpty()) {
			bool onlyTw = picked.size() == 1 && picked[0]->uuid == snap_.split.twitch;
			bool onlyYt = picked.size() == 1 && picked[0]->uuid == snap_.split.youtube;
			const bool several = picked.size() > 1; // a slot holds one source
			const QString one = several ? QStringLiteral(" (one source per platform)") : QString();
			add(QStringLiteral("%1  %2 · Twitch%3%4").arg(num, esc(f.name), onlyTw ? QStringLiteral(" (it's here)") : QString(), one), QStringLiteral("tw:") + f.name, !onlyTw && !several);
			add(QStringLiteral("%1  %2 · YouTube%3%4").arg(num, esc(f.name), onlyYt ? QStringLiteral(" (it's here)") : QString(), one), QStringLiteral("yt:") + f.name, !onlyYt && !several);
			continue;
		}
		const bool here = allIn(i);
		const QString suffix = here ? (picked.size() == 1 ? QStringLiteral(" (it's here)") : QStringLiteral(" (they're here)")) : QString();
		add(QStringLiteral("%1  %2%3\t%4").arg(num, esc(f.name), suffix).arg(count), QStringLiteral("f:") + f.name, !here);
	}
	menu_->addSeparator();
	const bool allRest = allIn(-1);
	const QString restHere = picked.size() == 1 ? QStringLiteral(" (it's here)") : QStringLiteral(" (they're here)");
	add(QStringLiteral("0  Everything else%1\t%2").arg(allRest ? restHere : QString()).arg(snap_.countIn(-1)), QStringLiteral("x:rest"), !allRest);
	if (!locked.isEmpty()) {
		menu_->addSeparator();
		for (int i : locked) {
			const Fader &f = snap_.faders[i];
			QAction *a = add(QStringLiteral("%1  %2 · locked: needs %3").arg(QString::number(i + 1), esc(f.name), f.unlockPlan.isEmpty() ? QStringLiteral("a bigger plan") : f.unlockPlan),
					 QStringLiteral("f:") + f.name, false);
			a->setToolTip(QStringLiteral("Not in your plan, so it would play in Everything else."));
		}
	}
	menu_->setToolTipsVisible(true);
	menu_->setActiveAction(nullptr);
	return menu_;
}

QString Window::describe(const QStringList &uuids, const QString &value, const QStringList &previous) const
{
	QString who;
	if (uuids.size() > 1 && uuids[0].startsWith(QLatin1String("track:"))) { // tracks move only with tracks
		QStringList nums;
		for (const auto &u : uuids)
			nums << u.mid(6);
		const QString tracks = QStringLiteral("Tracks %1 and %2").arg(nums.mid(0, nums.size() - 1).join(QStringLiteral(", ")), nums.last());
		if (value == QLatin1String("x:rest"))
			return QStringLiteral("Took %1 off their faders. Their sources are now in Everything else.").arg(tracks);
		return QStringLiteral("Put %1 on %2.").arg(tracks, faderOf(value));
	}
	if (uuids.size() == 1 && uuids[0].startsWith(QLatin1String("track:"))) {
		const QString track = QStringLiteral("Track %1").arg(uuids[0].mid(6));
		if (value == QLatin1String("x:rest"))
			return QStringLiteral("Took %1 off %2. Its sources are now in Everything else.").arg(track, faderOf(previous.value(0)));
		return QStringLiteral("Put %1 on %2.").arg(track, faderOf(value));
	} else if (uuids.size() == 1) {
		const Source *s = snap_.find(uuids[0]);
		who = s ? QStringLiteral("\"%1\"").arg(s->name) : QStringLiteral("1 source");
	} else {
		who = QStringLiteral("%1 sources").arg(uuids.size());
	}
	if (value == QLatin1String("x:rest"))
		return QStringLiteral("Moved %1 to Everything else.").arg(who);
	if (value.startsWith(QLatin1String("tw:")))
		return QStringLiteral("Moved %1 to %2 · Twitch.").arg(who, faderOf(value));
	if (value.startsWith(QLatin1String("yt:")))
		return QStringLiteral("Moved %1 to %2 · YouTube.").arg(who, faderOf(value));
	return QStringLiteral("Moved %1 to %2.").arg(who, faderOf(value));
}

// Putting a track on a fader takes every source ticked for it (placement.h): when some are on
// another fader now, say which and ask first.
bool Window::confirmTracksOn(const Snapshot &now, const QVector<int> &tracks, const QString &value)
{
	const int lane = now.laneOf(faderOf(value));
	int mask = 0;
	for (int t : tracks)
		if (t >= 1 && t <= 6)
			mask |= 1 << (t - 1);
	for (const Source &s : now.sources) {
		const int bits = mask & s.tracks;
		if (bits & (bits - 1)) {
			showFeedback(QStringLiteral("These tracks share %1. Choose one track so it can move as a whole.").arg(s.name));
			return false;
		}
	}
	const QVector<Snapshot::Taken> taken = now.tracksWouldTake(tracks, lane);
	if (taken.isEmpty())
		return true;
	QStringList nums;
	for (int t : tracks)
		nums << QString::number(t);
	const QString track = tracks.size() == 1 ? QStringLiteral("Track %1").arg(tracks[0])
						 : QStringLiteral("Tracks %1 and %2").arg(nums.mid(0, nums.size() - 1).join(QStringLiteral(", ")), nums.last());
	constexpr int listed = 8; // a handful by name, then how many more
	QStringList lines;
	for (int i = 0; i < taken.size() && i < listed; i++)
		lines << QStringLiteral("• %1 (%2)").arg(taken[i].source->name, taken[i].from);
	if (taken.size() > listed)
		lines << QStringLiteral("…and %1 more").arg(taken.size() - listed);
	for (const auto &tf : now.trackFaders) {
		if (tracks.contains(tf.track))
			continue;
		for (const Source &s : now.sources)
			if (s.viaTrack == tf.track && (mask & s.tracks)) {
				lines << QStringLiteral("\nTrack %1 comes off %2. Its other sources stay on %2.").arg(tf.track).arg(tf.fader);
				break;
			}
	}
	QPointer<QMessageBox> box = new QMessageBox(this);
	box->setTextFormat(Qt::PlainText);
	box->setIcon(QMessageBox::Question);
	box->setWindowTitle(QStringLiteral("Put %1 on %2?").arg(track, faderOf(value)));
	box->setText(QStringLiteral("Move %1 to %2? %3 will move from other faders.")
			    .arg(track, faderOf(value), taken.size() == 1 ? QStringLiteral("One source") : QStringLiteral("%1 sources").arg(taken.size())));
	box->setInformativeText(lines.join(QLatin1Char('\n')));
	QPushButton *move = box->addButton(QStringLiteral("Move"), QMessageBox::AcceptRole);
	box->addButton(QMessageBox::Cancel);
	box->setDefaultButton(move);
	box->exec();
	if (!box) // OBS shut down during the nested event loop.
		return false;
	box->deleteLater();
	if (box->clickedButton() != move)
		return false;
	// OBS keeps running inside exec(). Never take a different set than the one confirmed.
	const Snapshot check = backend_->snapshot();
	auto membership = [mask](const Snapshot &snap) {
		QHash<QString, QStringList> members;
		for (const auto &s : snap.sources)
			if (mask & s.tracks)
				members.insert(s.uuid, {s.name, QString::number(s.tracks & mask), QString::number(s.viaTrack),
							snap.faders.value(s.lane).name, snap.placementValue(s.uuid)});
		return members;
	};
	if (membership(now) != membership(check) || check.laneOf(faderOf(value)) != lane) {
		showFeedback(QStringLiteral("The tracks changed while you were choosing. Try the move again."));
		return false;
	}
	return true;
}

bool Window::moveSources(const QStringList &requested, const QString &value)
{
	Move m;
	QStringList errors, moved, previous;
	// A split fader's slot holds one source: several can't all go there (the last would win).
	const bool toSlot = value.startsWith(QLatin1String("tw:")) || value.startsWith(QLatin1String("yt:"));
	if (toSlot && requested.size() > 1) {
		showFeedback(QStringLiteral("%1 takes one source per platform: move one at a time.").arg(faderOf(value)));
		return false;
	}
	// Tracks and sources move apart: a track goes on a fader as itself, a source by itself (a
	// select-all over both mustn't put six tracks somewhere unannounced).
	const int tracks = int(std::count_if(requested.begin(), requested.end(), [](const QString &u) { return u.startsWith(QLatin1String("track:")); }));
	if (tracks > 0 && tracks < requested.size()) {
		showFeedback(QStringLiteral("Move tracks and sources separately: pick only tracks, or only sources."));
		return false;
	}
	const Snapshot beforeMove = backend_->snapshot();
	const QString toFader = value.startsWith(QLatin1String("f:")) ? faderOf(value) : QString();
	QStringList uuids;
	for (const auto &u : requested) {
		// A track on no fader taken off one: nothing to do.
		if (u.startsWith(QLatin1String("track:")) && value == QLatin1String("x:rest") && !beforeMove.trackFader(u.mid(6).toInt()))
			continue;
		const Source *s = beforeMove.find(u);
		// Already in Everything else: nothing to do. Writing "Everything else" over a source whose
		// fader is gone would forget that fader, so it couldn't come back.
		if (value == QLatin1String("x:rest") && s && s->lane < 0)
			continue;
		// In a track's box, onto the box's own fader: it's there (the box stays).
		if (s && s->viaTrack > 0 && s->lane >= 0 && s->lane < beforeMove.faders.size() && sameFader(beforeMove.faders[s->lane].name, toFader))
			continue;
		// Already there (a number key on its own fader, a drop on its own lane): not a move, no Undo.
		if (s && s->viaTrack == 0 && value != QLatin1String("x:rest") && beforeMove.placementValue(u) == value)
			continue;
		if (!s && u.startsWith(QLatin1String("track:")) && value != QLatin1String("x:rest") && beforeMove.placementValue(u) == value)
			continue;
		uuids << u;
	}
	if (uuids.isEmpty())
		return true;
	// A track onto a fader takes every source ticked for it: ask first when that moves some off
	// another fader.
	const bool tracksOn = uuids[0].startsWith(QLatin1String("track:")) && value.startsWith(QLatin1String("f:"));
	const bool trackOn = tracksOn && uuids.size() == 1;
	if (tracksOn) {
		QVector<int> nums;
		for (const auto &u : uuids)
			nums << u.mid(6).toInt();
		if (!confirmTracksOn(beforeMove, nums, value))
			return false;
	}
	QHash<QString, int> laneBefore;
	if (trackOn)
		for (const auto &s : beforeMove.sources)
			laneBefore.insert(s.uuid, s.lane);
	// Undo puts back what each move changed, as the plugin journals it (a box's other sources and
	// its track, a split slot's source sent to Everything else): exactly, in reverse.
	for (const auto &uuid : uuids) {
		const QString before = beforeMove.placementValue(uuid);
		QString error;
		QByteArray undo;
		if (backend_->move(uuid, value, &error, &undo)) {
			if (undo.isEmpty())
				continue; // nothing changed (in its box on that fader already): not said, no Undo
			m.undo.push_back(undo);
			moved << uuid;
			previous << before;
		} else {
			errors << (error.isEmpty() ? QStringLiteral("That move didn't happen.") : error);
		}
	}
	const Snapshot after = moved.isEmpty() ? Snapshot() : backend_->snapshot();
	if (!moved.isEmpty()) {
		m.text = describe(moved, value, previous);
		if (trackOn) {
			// "Put Track 2 on Game: its box has 3 sources (1 from Music)." Counted from what it
			// holds now.
			const int t = uuids[0].mid(6).toInt();
			int brings = 0, taken = 0;
			QStringList from;
			for (const auto &s : after.sources) {
				if (s.viaTrack != t)
					continue;
				brings++;
				const int was = laneBefore.value(s.uuid, -1);
				if (was >= 0 && was != s.lane) {
					taken++;
					if (was < beforeMove.faders.size() && !from.contains(beforeMove.faders[was].name))
						from << beforeMove.faders[was].name;
				}
			}
			m.text = QStringLiteral("Put Track %1 on %2: its box has %3").arg(t).arg(faderOf(value), brings == 1 ? QStringLiteral("1 source") : QStringLiteral("%1 sources").arg(brings));
			if (taken)
				m.text += QStringLiteral(" (%1 from %2)").arg(taken).arg(from.join(QStringLiteral(", ")));
			m.text += QLatin1Char('.');
		}
		for (const auto &tf : beforeMove.trackFaders)
			if (!after.trackFader(tf.track) && !moved.contains(QStringLiteral("track:%1").arg(tf.track)))
				m.text += QStringLiteral(" Track %1 is off %2. Its other sources stay on %2.").arg(tf.track).arg(tf.fader);
	}
	return finishMove(m, errors);
}

void Window::clearFader(const QString &name)
{
	QString error;
	QByteArray undo;
	if (!backend_->clearFader(name, &error, &undo)) {
		showFeedback(error);
		return;
	}
	if (undo.isEmpty()) {
		refresh();
		return;
	}
	finishMove({{undo}, QStringLiteral("Cleared %1.").arg(name)}, {});
}

bool Window::finishMove(const Move &m, const QStringList &errors)
{
	if (!m.undo.isEmpty()) {
		history_.push_back(m);
		if (history_.size() > 100)
			history_.removeFirst();
		lastMove_->setText(QStringLiteral("✓ ") + m.text);
		updateUndo();
		// A button that becomes disabled mustn't send focus into an unrelated lane.
		if (selectionMove_->hasFocus() || selectionRest_->hasFocus() || deselect_->hasFocus())
			lanesUndo_->setFocus(Qt::OtherFocusReason);
		selected_.clear(); // a move is done with what was selected
		anchor_.clear();
	}
	const QString refused = errors.isEmpty() ? QString() : errors.size() == 1 ? errors[0] : QStringLiteral("%1 (and %2 more)").arg(errors[0]).arg(errors.size() - 1);
	feedback_->setText(refused.isEmpty() || m.undo.isEmpty() ? refused : QStringLiteral("%1 Not moved: %2").arg(lastMove_->text(), refused));
	refresh();
	// Said once, after focus has moved with the source (a focus change would cut it short): what
	// moved and what didn't, together, so a refusal doesn't drown out the part that worked.
	if (!refused.isEmpty())
		announce(feedback_->text(), true);
	else if (!m.undo.isEmpty())
		announce(lastMove_->text());
	return errors.isEmpty();
}

bool Window::undo()
{
	if (history_.isEmpty())
		return false;
	const Move m = history_.takeLast();
	bool ok = true;
	QString why;
	for (int i = int(m.undo.size()) - 1; i >= 0; i--) { // the last move's first
		QString error;
		const bool one = backend_->restore(m.undo[i], &error);
		if (!one && why.isEmpty())
			why = error;
		ok = one && ok;
	}
	const QString undone = ok ? QStringLiteral("Undone: %1").arg(m.text) : QStringLiteral("Couldn't undo all of that. %1").arg(why.isEmpty() ? QStringLiteral("A fader may be gone.") : why);
	lastMove_->setText(ok ? undone : QString());
	feedback_->setText(ok ? QString() : undone);
	updateUndo();
	refresh();
	announce(undone, !ok);
	return ok;
}

void Window::updateUndo()
{
	const bool available = !history_.isEmpty();
	const QString shortcut = QKeySequence(QKeySequence::Undo).toString(QKeySequence::NativeText);
	const QString what = available ? QStringLiteral("Undo: %1").arg(history_.last().text) : QStringLiteral("Nothing to undo");
	lanesUndo_->setAccessibleDescription(what);
	lanesUndo_->setToolTip(available ? QStringLiteral("%1 (%2)").arg(what, shortcut) : what);
	lanesUndo_->setEnabled(available);
}

void Window::updateActionLine()
{
	// Selection and history can coexist. A refusal gets the whole line to explain
	// what went wrong, without changing the selection or moving any controls.
	const bool picked = !selected_.isEmpty();
	selectionText_->setVisible(picked && feedback_->text().isEmpty());
	hint_->setText(picked ? QString() : QStringLiteral("Drag a source here, or select it and press a fader number."));
	QLabel *result = lastMove_->text().isEmpty() ? hint_ : lastMove_;
	actionLine_->setCurrentWidget(feedback_->text().isEmpty() ? result : feedback_);
}

void Window::showFeedback(const QString &text)
{
	feedback_->setText(text);
	updateActionLine();
	if (!text.isEmpty())
		announce(text, true);
}

void Window::announce(const QString &text, bool urgent)
{
	// Said as the bar shows it: a screen reader hears every move, undo and refusal without
	// having to find the bar (c-refined: "every move is confirmed in words").
	QAccessibleAnnouncementEvent ev(this, text);
	ev.setPoliteness(urgent ? QAccessible::AnnouncementPoliteness::Assertive : QAccessible::AnnouncementPoliteness::Polite);
	QAccessible::updateAccessibility(&ev);
}

static bool accessibilityInstalled = false;

void Window::installAccessibility()
{
	if (accessibilityInstalled)
		return;
	QAccessible::installFactory(chipAccessible);
	QAccessible::installFactory(laneHeaderAccessible);
	accessibilityInstalled = true;
}

void Window::uninstallAccessibility()
{
	// The factories are this plugin's code: gone with it, not left for Qt to call after unload.
	if (!accessibilityInstalled)
		return;
	QAccessible::removeFactory(chipAccessible);
	QAccessible::removeFactory(laneHeaderAccessible);
	accessibilityInstalled = false;
}

void Window::themeChanged()
{
	inThemeChange_ = true;
	applyTheme();
	inThemeChange_ = false;
	if (backend_)
		refreshTimer_->start(); // chips and glyphs repaint in the new colours
}

// Where it is and how big, and Show's Sources, Tracks or All: {"geometry": base64, "show": …}.
QByteArray Window::saveState() const
{
	QJsonObject o;
	o.insert(QStringLiteral("geometry"), QString::fromLatin1(saveGeometry().toBase64()));
	o.insert(QStringLiteral("show"), palette_->showKind());
	return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

bool Window::restoreState(const QByteArray &state)
{
	const QJsonObject o = QJsonDocument::fromJson(state).object();
	palette_->setShowKind(o.value(QStringLiteral("show")).toString());
	// restoreGeometry moves a window whose screen is gone onto one that's there.
	const QByteArray geometry = QByteArray::fromBase64(o.value(QStringLiteral("geometry")).toString().toLatin1());
	if (geometry.isEmpty() || !restoreGeometry(geometry))
		return false;
	if (width() < minimumWidth() || height() < minimumHeight())
		resize(std::max(width(), minimumWidth()), std::max(height(), minimumHeight()));
	keepOnScreen();
	return true;
}

// restoreGeometry only makes sure some of the window is on a screen; put all of it (title bar
// first) on the screen it's mostly on, so a monitor layout change never leaves it out of reach.
void Window::keepOnScreen()
{
	const QRect frame = frameGeometry();
	QScreen *best = QGuiApplication::screenAt(frame.center());
	if (!best)
		best = QGuiApplication::primaryScreen();
	if (!best)
		return;
	const QRect avail = best->availableGeometry();
	const QSize extra = frame.size() - geometry().size(); // the title bar and borders
	QRect g = geometry();
	g.setWidth(std::min(g.width(), std::max(minimumWidth(), avail.width() - extra.width())));
	g.setHeight(std::min(g.height(), std::max(minimumHeight(), avail.height() - extra.height())));
	const int top = avail.top() + (frame.top() < geometry().top() ? geometry().top() - frame.top() : 0);
	const int left = avail.left() + (geometry().left() - frame.left());
	g.moveLeft(std::clamp(g.left(), left, std::max(left, avail.right() - g.width() - (frame.right() - geometry().right()) + 1)));
	g.moveTop(std::clamp(g.top(), top, std::max(top, avail.bottom() - g.height() - (frame.bottom() - geometry().bottom()) + 1)));
	if (g != geometry())
		setGeometry(g);
}

void Window::openDebugInfo()
{
	if (!debug_)
		debug_ = new DebugDialog(backend_, this);
	else
		debug_->rebuild(); // what's true now
	debug_->show();
	debug_->raise();
	debug_->activateWindow();
}

// Focus a source's chip (after a move, wherever it is now), opening its lane if it's folded.
void Window::focusChip(const QString &uuid)
{
	for (int i = -1; i < int(lanes_.size()); i++) {
		Lane *l = lane(i);
		Chip *c = l ? l->chip(uuid) : nullptr;
		if (!c)
			continue;
		if (!l->expanded())
			l->setExpanded(true);
		l->reveal(c);
		if (l->isLocked()) {
			lockedBody_->show();
			lockedToggle_->setText(QStringLiteral("▾"));
		}
		c->setFocus(Qt::OtherFocusReason);
		watchTimer_->start();
		return;
	}
}

// Tab goes through the window in reading order: the settings, then each lane's header
// followed by its chips, Everything else, the locked faders, and Close.
void Window::fixTabOrder()
{
	QVector<QWidget *> order{settingsToggle_, enabled_, key_, onlyLive_, selectionMove_, selectionRest_, deselect_, lanesUndo_};
	auto addLane = [&](Lane *l) {
		order << l->header();
		for (Chip *c : l->tabChips())
			order << c;
	};
	for (Lane *l : lanes_)
		if (!l->isLocked())
			addLane(l);
	order << addFader_;
	addLane(rest_);
	order << lockedToggle_;
	for (Lane *l : lanes_)
		if (l->isLocked())
			addLane(l);
	order << close_;
	for (int i = 1; i < order.size(); i++)
		QWidget::setTabOrder(order[i - 1], order[i]);
}

// ── Selecting, keys, dragging ──────────────────────────────────────────────────────────────

Lane *Window::laneOf(const QString &uuid) const
{
	for (int i = -1; i < int(lanes_.size()); i++)
		if (Lane *l = lane(i); l && l->chip(uuid))
			return l;
	return nullptr;
}

void Window::setSelection(const QStringList &uuids)
{
	if (selected_ != uuids)
		feedback_->clear();
	if (uuids.isEmpty() && !selected_.isEmpty() && (deselect_->hasFocus() || selectionMove_->hasFocus() || selectionRest_->hasFocus()))
		focusChip(selected_.first());
	selected_ = uuids;
	for (auto it = chips_.cbegin(); it != chips_.cend(); ++it)
		if (it.value())
			it.value()->setSelected(selected_.contains(it.key()));
	const bool picked = !selected_.isEmpty();
	selectionMove_->setEnabled(picked);
	deselect_->setEnabled(picked);
	// Both a whole track and individual sources can go to Everything else.
	bool onFader = false, tracks = false, sources = false;
	Lane *common = picked ? laneOf(selected_.first()) : nullptr;
	for (const auto &u : selected_) {
		Lane *lane = laneOf(u);
		const bool track = u.startsWith(QLatin1String("track:"));
		tracks |= track;
		sources |= !track;
		onFader |= lane && lane->index() >= 0;
		if (lane != common)
			common = nullptr;
	}
	selectionRest_->setEnabled(onFader && !(tracks && sources));
	selectionRest_->setToolTip(tracks && sources ? QStringLiteral("Move tracks and individual sources separately.")
				   : tracks ? QStringLiteral("Take the selected tracks off their faders and move their sources to Everything else (0)")
					    : QStringLiteral("Move the selected sources to Everything else (0)"));
	updateActionLine();
	if (!picked)
		return;
	QString where;
	if (common)
		where = common->index() < 0 ? QStringLiteral(" in Everything else") : QStringLiteral(" in %1").arg(snap_.faders.value(common->index()).name);
	selectionText_->setText(QStringLiteral("%1 selected%2").arg(selected_.size()).arg(where));
}

void Window::clearSelection()
{
	anchor_.clear();
	setSelection({});
}

// A click: alone selects it; Ctrl/⌘ adds or removes it; Shift selects from the last plain pick to
// it, along its lane.
void Window::selectChip(const QString &uuid, Qt::KeyboardModifiers mods)
{
	if (mods & Qt::ShiftModifier) {
		Lane *l = laneOf(uuid);
		if (l && !anchor_.isEmpty() && laneOf(anchor_) == l) {
			const auto chips = l->tabChips();
			int a = -1, b = -1;
			for (int i = 0; i < chips.size(); i++) {
				if (chips[i]->uuid() == anchor_)
					a = i;
				if (chips[i]->uuid() == uuid)
					b = i;
			}
			QStringList range;
			for (int i = std::min(a, b); i <= std::max(a, b); i++)
				if (!chips[i]->isHidden())
					range << chips[i]->uuid();
			setSelection(range);
			return;
		}
	}
	if (mods & (Qt::ControlModifier | Qt::MetaModifier)) {
		QStringList s = selected_;
		if (!s.removeOne(uuid))
			s << uuid;
		anchor_ = uuid;
		setSelection(s);
		return;
	}
	anchor_ = uuid;
	setSelection({uuid});
}

// Arrows: along the lane (Left/Right), between rows (Up/Down; Up from the first row is the header,
// Down from the last the next lane). Shift extends the selection.
void Window::navigateFrom(const QString &uuid, int dx, int dy, bool extend)
{
	Lane *l = laneOf(uuid);
	if (!l)
		return;
	QVector<Chip *> chips;
	for (Chip *c : l->tabChips())
		if (!c->isHidden())
			chips << c;
	int at = -1;
	for (int i = 0; i < chips.size(); i++)
		if (chips[i]->uuid() == uuid)
			at = i;
	if (at < 0)
		return;
	QWidget *target = nullptr;
	if (dx) {
		const int to = at + dx;
		if (to >= 0 && to < chips.size())
			target = chips[to];
	} else {
		// Chips in a track's box sit in the box's own layout: compare them where the lane has them.
		auto inLane = [l](const Chip *c) { return QRect(c->mapTo(l, QPoint()), c->size()); };
		const QRect here = inLane(chips[at]);
		Chip *best = nullptr;
		int bestDist = INT_MAX;
		for (Chip *c : chips) {
			const QRect r = inLane(c);
			const bool otherRow = dy < 0 ? r.bottom() < here.top() : r.top() > here.bottom();
			if (!otherRow)
				continue;
			const int dist = std::abs(r.center().y() - here.center().y()) * 4 + std::abs(r.center().x() - here.center().x());
			if (dist < bestDist)
				bestDist = dist, best = c;
		}
		target = best;
		if (!target && dy < 0)
			target = l->header();
		if (!target && dy > 0 && l != rest_) {
			for (int next = l->index() + 1; next <= int(lanes_.size()) && !target; next++) {
				Lane *n = next < lanes_.size() ? lanes_[next] : rest_;
				if (n->isVisibleTo(this) && n->header()->isVisibleTo(this))
					target = n->header();
			}
		}
	}
	if (!target)
		return;
	if (extend) {
		QStringList s = selected_;
		if (!s.contains(uuid))
			s << uuid;
		if (auto *c = qobject_cast<Chip *>(target); c && !s.contains(c->uuid()))
			s << c->uuid();
		setSelection(s);
	}
	target->setFocus(Qt::TabFocusReason);
}

QStringList Window::keyTargets(bool fromPalette) const
{
	if (fromPalette)
		return palette_->selectedUuids();
	if (!selected_.isEmpty())
		return selected_;
	if (auto *c = qobject_cast<Chip *>(QApplication::focusWidget()))
		return {c->uuid()};
	return {};
}

// A number key: that fader, if it can take them; a locked or split fader says why instead.
void Window::moveToNumber(const QStringList &uuids, int number)
{
	if (uuids.isEmpty())
		return;
	if (number == 0) {
		moveSources(uuids, QStringLiteral("x:rest"));
		return;
	}
	const int i = number - 1;
	if (i >= snap_.faders.size()) {
		showFeedback(QStringLiteral("There's no fader %1.").arg(number));
		return;
	}
	const Fader &f = snap_.faders[i];
	if (f.locked) {
		showFeedback(f.unlockPlan.isEmpty() ? QStringLiteral("\"%1\" is locked: it isn't in your plan.").arg(f.name)
						    : QStringLiteral("\"%1\" is locked: it needs %2. Its sources play in Everything else.").arg(f.name, f.unlockPlan));
		return;
	}
	if (snap_.split.lane == i && !snap_.split.fader.isEmpty()) {
		showFeedback(QStringLiteral("\"%1\" takes one Twitch source and one YouTube source: use Move to… (M) to pick which.").arg(f.name));
		return;
	}
	moveSources(uuids, QStringLiteral("f:") + f.name);
}

bool Window::handleKey(QKeyEvent *e, bool fromPalette)
{
	// Never while typing (a search, a filter, a rename, the key).
	QWidget *focus = QApplication::focusWidget();
	if (qobject_cast<QLineEdit *>(focus) || (qobject_cast<QComboBox *>(focus) && static_cast<QComboBox *>(focus)->isEditable()))
		return false;
	// The move keys are for the lanes and the Sources list: not a checkbox in the settings.
	const bool inLanes = lanesScroll_->isAncestorOf(focus);
	const bool inActions = focus == lanesUndo_ || focus == selectionMove_ || focus == selectionRest_ || focus == deselect_;
	if (!fromPalette && !inLanes && !e->matches(QKeySequence::Find) && e->key() != Qt::Key_Escape && !(inActions && e->matches(QKeySequence::Undo)))
		return false;
	const auto mods = e->modifiers() & ~Qt::KeypadModifier;
	const int key = e->key();
	// A held key repeats: one move per press, not one per repeat (each would be an Undo step).
	const bool moveKey = (key >= Qt::Key_0 && key <= Qt::Key_9) || key == Qt::Key_Delete || key == Qt::Key_Backspace;
	if (e->isAutoRepeat() && (moveKey || e->matches(QKeySequence::Undo)))
		return true;
	if (mods == Qt::NoModifier || mods == Qt::ShiftModifier) {
		if (key >= Qt::Key_1 && key <= Qt::Key_9 && mods == Qt::NoModifier) {
			moveToNumber(keyTargets(fromPalette), key - Qt::Key_0);
			return true;
		}
		// Delete, and Backspace: the key labelled "delete" on a Mac.
		if ((key == Qt::Key_0 || key == Qt::Key_Delete || key == Qt::Key_Backspace) && mods == Qt::NoModifier) {
			moveToNumber(keyTargets(fromPalette), 0);
			return true;
		}
		if (key == Qt::Key_M && fromPalette && mods == Qt::NoModifier) {
			const QStringList t = keyTargets(true);
			if (!t.isEmpty())
				moveMenu(t)->popup(palette_->view()->mapToGlobal(palette_->view()->visualRect(palette_->view()->currentIndex()).bottomLeft()));
			return true;
		}
		if (key == Qt::Key_Plus || key == Qt::Key_Equal || key == Qt::Key_Minus) {
			const bool open = key != Qt::Key_Minus;
			for (int i = -1; i < int(lanes_.size()); i++)
				lane(i)->setExpanded(open);
			return true;
		}
		if (key == Qt::Key_Slash) {
			palette_->searchField()->setFocus(Qt::ShortcutFocusReason);
			return true;
		}
		if (key == Qt::Key_Escape && (!selected_.isEmpty() || !palette_->selectedUuids().isEmpty())) {
			clearSelection();
			palette_->clearSelection();
			return true;
		}
	}
	if (e->matches(QKeySequence::Undo)) {
		undo();
		return true;
	}
	if (e->matches(QKeySequence::Find)) {
		// In a lane with a filter, its filter; otherwise the Sources search.
		for (int i = -1; i < int(lanes_.size()); i++)
			if (Lane *l = lane(i); l->isAncestorOf(focus) && l->filterField()) {
				l->setExpanded(true); // its filter is in its body
				l->filterField()->setFocus(Qt::ShortcutFocusReason);
				return true;
			}
		palette_->searchField()->setFocus(Qt::ShortcutFocusReason);
		return true;
	}
	return false;
}

void Window::keyPressEvent(QKeyEvent *event)
{
	if (handleKey(event, false))
		return;
	QWidget::keyPressEvent(event);
}

// Move to… for a track: the faders it can go on, and taking it off.
QMenu *Window::trackMenu(const QString &id)
{
	const int t = id.mid(6).toInt();
	const TrackFader *now = snap_.trackFader(t);
	auto esc = [](QString s) { return s.replace(QLatin1Char('&'), QStringLiteral("&&")); };
	menu_->addAction(QStringLiteral("Put Track %1 on").arg(t))->setEnabled(false);
	auto add = [&](const QString &text, const QString &value, bool enabled) {
		QAction *a = menu_->addAction(text);
		a->setEnabled(enabled);
		connect(a, &QAction::triggered, this, [this, id, value] { moveSources({id}, value); });
		return a;
	};
	for (int i = 0; i < snap_.faders.size(); i++) {
		const Fader &f = snap_.faders[i];
		const bool here = now && now->lane == i;
		if (f.locked) {
			add(QStringLiteral("%1  %2 · locked: needs %3").arg(QString::number(i + 1), esc(f.name), f.unlockPlan.isEmpty() ? QStringLiteral("a bigger plan") : f.unlockPlan), QString(), false);
		} else if (snap_.split.lane == i && !snap_.split.fader.isEmpty()) {
			add(QStringLiteral("%1  %2 (takes one source per platform)").arg(QString::number(i + 1), esc(f.name)), QString(), false);
		} else {
			add(QStringLiteral("%1  %2%3").arg(QString::number(i + 1), esc(f.name), here ? QStringLiteral(" (it's here)") : QString()), QStringLiteral("f:") + f.name, !here);
		}
	}
	menu_->addSeparator();
	add(now ? QStringLiteral("0  Take it off %1").arg(esc(now->fader)) : QStringLiteral("0  Not on a fader"), QStringLiteral("x:rest"), now != nullptr);
	menu_->setToolTipsVisible(true);
	menu_->setActiveAction(nullptr);
	return menu_;
}

void Window::startDrag(const QStringList &uuids)
{
	if (uuids.isEmpty())
		return;
	auto *drag = new QDrag(this);
	drag->setMimeData(sourcesMimeData(uuids));
	// The ghost: the first name, or how many.
	const QString label = uuids.size() == 1 && uuids[0].startsWith(QLatin1String("track:")) ? QStringLiteral("Track %1").arg(uuids[0].mid(6))
			      : uuids.size() == 1 && snap_.find(uuids[0])                  ? snap_.find(uuids[0])->name
											     : QStringLiteral("%1 sources").arg(uuids.size());
	const QFontMetrics fm(font());
	const qreal dpr = devicePixelRatioF();
	QPixmap ghost(QSize(fm.horizontalAdvance(label) + 20, fm.height() + 10) * dpr);
	ghost.setDevicePixelRatio(dpr);
	ghost.fill(Qt::transparent);
	{
		QPainter p(&ghost);
		p.setRenderHint(QPainter::Antialiasing);
		p.setBrush(theme_.hi);
		p.setPen(theme_.hi.lighter(150));
		p.drawRoundedRect(QRectF(0.5, 0.5, ghost.width() / dpr - 1, ghost.height() / dpr - 1), 3, 3);
		p.setPen(theme_.hiText);
		p.drawText(QRect(0, 0, int(ghost.width() / dpr), int(ghost.height() / dpr)), Qt::AlignCenter, label);
	}
	drag->setPixmap(ghost);
	beginDrag();
	drag->exec(Qt::MoveAction | Qt::CopyAction, Qt::MoveAction); // Esc cancels
	endDrag();
}

void Window::beginDrag()
{
	dragging_ = true;
	movedUnderDrag_ = false;
}

void Window::endDrag()
{
	dragging_ = false;
	movedUnderDrag_ = false;
	stopAutoScroll();
	if (refreshPending_) {
		refreshPending_ = false;
		refresh();
	}
}

void Window::dropOnLane(int reportedIndex, const QStringList &uuids, const QString &reportedPlatform)
{
	int index = reportedIndex;
	QString platform = reportedPlatform;
	// The lanes moved under a still pointer (auto-scroll, a lane springing open): Qt hands the drop
	// to the widget under it at the last move, which may no longer be. Go by what's under it now.
	if (movedUnderDrag_) {
		for (QWidget *w = QApplication::widgetAt(QCursor::pos()); w; w = w->parentWidget()) {
			if (w->property("platform").isValid() && platform.isEmpty())
				platform = w->property("platform").toString();
			if (auto *l = qobject_cast<Lane *>(w)) {
				index = l->index();
				if (index != reportedIndex && !w->property("platform").isValid())
					platform = reportedIndex == index ? reportedPlatform : platform;
				break;
			}
			if (w == lockedGroup_) // the folded locked row: refused
				return;
		}
		if (Lane *l = lane(index); !l || (l->isLocked()))
			return;
	}
	movedUnderDrag_ = false;
	stopAutoScroll();
	if (index >= snap_.faders.size())
		return;
	const QString name = index < 0 ? QString() : snap_.faders[index].name;
	const QString value = index < 0 ? QStringLiteral("x:rest")
			      : platform == QLatin1String("twitch")  ? QStringLiteral("tw:") + name
			      : platform == QLatin1String("youtube") ? QStringLiteral("yt:") + name
								     : QStringLiteral("f:") + name;
	// The move runs once the drag is over: it may ask first (a track taking sources), and a
	// dialog inside a drop runs while the drag still holds the mouse.
	// The label might disappear while dragging. A stale drop must never put the entire
	// OBS track back and reclaim a source just moved out of its box.
	QVector<TrackFader> origins;
	for (const auto &id : uuids)
		if (id.startsWith(QLatin1String("track:")))
			if (const auto *tf = snap_.trackFader(id.mid(6).toInt()))
				origins.push_back(*tf);
	QTimer::singleShot(0, this, [this, uuids, value, origins] {
		if (!origins.isEmpty()) {
			const Snapshot now = backend_->snapshot();
			for (const auto &origin : origins) {
				const auto *tf = now.trackFader(origin.track);
				if (!tf || tf->fader != origin.fader) {
					showFeedback(QStringLiteral("Track %1 is no longer on %2.").arg(origin.track).arg(origin.fader));
					return;
				}
			}
		}
		moveSources(uuids, value);
	});
}

void Window::autoScrollAt(const QPoint &viewportPos)
{
	autoScrollY_ = viewportPos.y();
	if (autoScrollSpeed(autoScrollY_, lanesScroll_->viewport()->height()) && !autoScroll_->isActive())
		autoScroll_->start();
}

void Window::stopAutoScroll()
{
	autoScrollY_ = -1;
	autoScroll_->stop();
}

bool Window::eventFilter(QObject *watched, QEvent *event)
{
	// Large system fonts and OBS themes can need more than the design minimum.
	// The result line ignores text width, so only the controls determine this bound.
	if ((event->type() == QEvent::Show || event->type() == QEvent::LayoutRequest) && lanesScroll_ && watched == lanesScroll_->parentWidget()) {
		const int needed = palette_->width() + lanesScroll_->parentWidget()->minimumSizeHint().width();
		setMinimumWidth(std::max(DESIGN_WIDTH, needed));
	}
	// The collapsed locked row: a drop there is refused, and it says why.
	if (watched == lockedGroup_ && (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove)) {
		auto *e = static_cast<QDragMoveEvent *>(event);
		if (sourcesFromMime(e->mimeData()).isEmpty())
			return false;
		if (event->type() == QEvent::DragEnter) {
			e->accept();
			lockedWhy_->setText(QStringLiteral("Can't drop here: %1").arg(lockedWhy_->text()));
		} else {
			e->ignore();
		}
		autoScrollAt(lanesScroll_->viewport()->mapFrom(lockedGroup_, e->position().toPoint()));
		return true;
	}
	if (watched == lockedGroup_ && (event->type() == QEvent::DragLeave || event->type() == QEvent::Drop)) {
		lockedWhy_->setText(lockedWhy_->text().remove(QStringLiteral("Can't drop here: ")));
		if (event->type() == QEvent::Drop)
			static_cast<QDropEvent *>(event)->ignore();
		stopAutoScroll();
		return true;
	}
	if (watched == palette_->view() && event->type() == QEvent::KeyPress) {
		// Type-ahead in the list ("track 3"): a digit typed right after letters is part of it, not
		// a move to fader 3.
		auto *k = static_cast<QKeyEvent *>(event);
		const QString text = k->text();
		const bool plain = !(k->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier));
		const bool digit = text.size() == 1 && text[0].isDigit();
		const bool typing = typeAhead_.isValid() && typeAhead_.elapsed() < QApplication::keyboardInputInterval();
		// Two letters or more ("tr…"): a search under way. One letter then a digit is a jump, then
		// a move ("c" to Cam mic, "3").
		if (plain && digit && typing && typed_ >= 2) {
			typeAhead_.start();
			return false;
		}
		if (plain && !digit && text.size() == 1 && text[0].isPrint()) {
			typed_ = typing ? typed_ + 1 : 1;
			typeAhead_.start();
		} else {
			typeAhead_.invalidate();
			typed_ = 0;
		}
		if (handleKey(k, true))
			return true;
	}
	if (lanesScroll_ && watched == lanesScroll_->viewport()) {
		switch (event->type()) {
		case QEvent::DragEnter:
		case QEvent::DragMove: {
			auto *e = static_cast<QDragMoveEvent *>(event);
			if (sourcesFromMime(e->mimeData()).isEmpty())
				break;
			// Taken (so it keeps arriving, for auto-scroll), but between lanes nothing is dropped.
			if (event->type() == QEvent::DragEnter)
				e->accept();
			else
				e->ignore();
			autoScrollAt(e->position().toPoint());
			return true;
		}
		case QEvent::DragLeave:
		case QEvent::Drop:
			stopAutoScroll();
			break;
		default:
			break;
		}
	}
	if ((watched == lockedTitle_ || watched == lockedWhy_) && event->type() == QEvent::MouseButtonRelease) {
		lockedToggle_->click();
		return true;
	}
	return QWidget::eventFilter(watched, event);
}

void Window::moveEvent(QMoveEvent *event)
{
	QWidget::moveEvent(event);
	emit stateChanged();
}

void Window::resizeEvent(QResizeEvent *event)
{
	QWidget::resizeEvent(event);
	if (watchTimer_)
		watchTimer_->start(); // more or fewer chips fit
	emit stateChanged();
}

void Window::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	meterTimer_->start();
	watchTimer_->start();
	emit stateChanged();
}

void Window::hideEvent(QHideEvent *event)
{
	QWidget::hideEvent(event);
	stopMeters();
	emit stateChanged();
}

// Hidden or minimized: no polling and no source meters (each volmeter costs a little audio-thread
// work), and no old levels when it comes back.
void Window::stopMeters()
{
	meterTimer_->stop();
	watchTimer_->stop();
	if (!watched_.isEmpty()) {
		watched_.clear();
		backend_->watchSources({});
	}
	for (int i = -1; i < int(lanes_.size()); i++)
		lane(i)->setMeterLevel(0);
	for (auto it = chips_.cbegin(); it != chips_.cend(); ++it)
		if (it.value())
			it.value()->setMeterLevel(0);
}

Window::~Window()
{
	if (!watched_.isEmpty())
		backend_->watchSources({});
}

void Window::pollMeters()
{
	const QVector<float> lv = backend_->laneLevels();
	const int n = int(lanes_.size());
	// Faders first, then Everything else; nothing (not sending) lets every meter fall.
	const bool have = lv.size() == n + 1;
	for (int i = 0; i < n; i++) {
		const bool shown = have && i < snap_.faders.size() && !snap_.faders[i].locked;
		lanes_[i]->setMeterShown(shown);
		if (shown)
			lanes_[i]->setMeterLevel(meterStep(lanes_[i]->meterLevel(), lv[i]));
	}
	rest_->setMeterShown(have);
	if (have)
		rest_->setMeterLevel(meterStep(rest_->meterLevel(), lv[n]));
	if (watched_.isEmpty())
		return;
	const QHash<QString, float> peaks = backend_->sourceLevels();
	for (const auto &u : watched_)
		if (Chip *c = chips_.value(u))
			c->setMeterLevel(meterStep(c->meterLevel(), peaks.value(u, 0.0f)));
}

// The chips a person can see now: in an open lane (and an open locked group), not hidden by Show
// all or a filter, and inside the scrolled view.
void Window::updateWatched()
{
	if (!isVisible())
		return;
	QWidget *vp = lanesScroll_->viewport();
	const QRect view = vp->rect();
	QStringList now;
	for (auto it = chips_.cbegin(); !isMinimized() && it != chips_.cend(); ++it) {
		Chip *c = it.value();
		if (!c || !c->isVisibleTo(this))
			continue;
		const QRect r(c->mapTo(vp, QPoint(0, 0)), c->size());
		if (view.intersects(r))
			now << it.key();
	}
	now.sort();
	if (now == watched_)
		return;
	// Chips leaving the view stop showing a level.
	for (const auto &u : watched_)
		if (!now.contains(u))
			if (Chip *c = chips_.value(u))
				c->setMeterLevel(0);
	watched_ = now;
	backend_->watchSources(watched_);
}

} // namespace fdr
