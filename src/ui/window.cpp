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
#include "backend.hpp"
#include "chip.hpp"
#include "lane.hpp"
#include "review.hpp"

extern "C" {
#include "../names.h"
}

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDesktopServices>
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

namespace fdr {

// c-refined-1: an 880 px wide window holds the Sources palette (about 310 px) beside the lanes.
static constexpr int DESIGN_WIDTH = 880;
static constexpr int DESIGN_HEIGHT = 600;

namespace {
bool darkPalette(const QPalette &p)
{
	return p.color(QPalette::Window).lightness() < 128;
}
// The tone colours the status card and callouts use (the same as the plugin's status, per theme).
QColor edgeColor(Tone t, bool dark)
{
	static const char *const darkEdge[] = {"#8a91a3", "#3ccf7c", "#f0b232", "#ff5c6c", "#8f7bff"};
	static const char *const lightEdge[] = {"#8a91a3", "#1f9d55", "#c98a00", "#d6303c", "#6a4cff"};
	return QColor((dark ? darkEdge : lightEdge)[int(t)]);
}
QColor fillColor(Tone t, bool dark)
{
	static const char *const darkFill[] = {"#2a2d37", "#1d3329", "#3a3020", "#3e2026", "#272645"};
	static const char *const lightFill[] = {"#eef0f4", "#e5f5eb", "#fcf1d9", "#fde6e8", "#ece8ff"};
	return QColor((dark ? darkFill : lightFill)[int(t)]);
}
QLabel *mutedLabel(const QString &text, QWidget *parent)
{
	auto *l = new QLabel(text, parent);
	QPalette p = l->palette();
	p.setColor(QPalette::WindowText, p.color(QPalette::PlaceholderText));
	l->setPalette(p);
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
	setWindowModality(Qt::NonModal);
	setAttribute(Qt::WA_DeleteOnClose, false); // Close hides it; Tools → Faders shows it again
	setMinimumSize(designSize());
	resize(960, 720);

	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(0, 0, 0, 0);
	root->setSpacing(0);
	// ── Above both pages: the status, the stream's problems, the settings, a refused move ──
	auto *top = new QWidget(this);
	auto *pv = new QVBoxLayout(top);
	pv->setContentsMargins(16, 12, 16, 0);
	pv->setSpacing(8);
	root->addWidget(top);
	buildStatus(pv);
	callouts_ = new QWidget(top);
	calloutsLayout_ = new QVBoxLayout(callouts_);
	calloutsLayout_->setContentsMargins(0, 0, 0, 0);
	calloutsLayout_->setSpacing(6);
	pv->addWidget(callouts_);
	buildSettings(pv);
	QWidget *page = top; // the refused-move line goes here too, above both pages

	pages_ = new QStackedWidget(this);
	auto *lanesPage = new QWidget(pages_);
	auto *lp = new QVBoxLayout(lanesPage);
	lp->setContentsMargins(16, 8, 16, 8);
	lp->setSpacing(8);

	banner_ = new QFrame(lanesPage);
	banner_->setObjectName(QStringLiteral("banner"));
	banner_->setFrameShape(QFrame::StyledPanel);
	auto *bh = new QHBoxLayout(banner_);
	bh->setContentsMargins(10, 6, 10, 6);
	auto *newWord = new QLabel(QStringLiteral("NEW"), banner_);
	newWord->setStyleSheet(QStringLiteral("QLabel { border: 1px solid palette(highlight); border-radius: 3px; padding: 0 4px; font-weight: bold; }"));
	bh->addWidget(newWord);
	bannerText_ = new QLabel(banner_);
	bannerText_->setObjectName(QStringLiteral("bannerText"));
	bannerText_->setTextFormat(Qt::RichText);
	bannerText_->setWordWrap(true);
	bh->addWidget(bannerText_, 1);
	bannerReview_ = new QPushButton(banner_);
	bannerReview_->setObjectName(QStringLiteral("bannerReview"));
	bannerReview_->setAutoDefault(false);
	connect(bannerReview_, &QPushButton::clicked, this, &Window::showReview);
	bh->addWidget(bannerReview_);
	lp->addWidget(banner_);

	feedbackBar_ = new QFrame(page);
	feedbackBar_->setObjectName(QStringLiteral("feedbackBar"));
	feedbackBar_->setFrameShape(QFrame::StyledPanel);
	auto *fh = new QHBoxLayout(feedbackBar_);
	fh->setContentsMargins(10, 6, 10, 6);
	feedback_ = new QLabel(feedbackBar_);
	feedback_->setObjectName(QStringLiteral("feedback"));
	feedback_->setTextFormat(Qt::PlainText);
	feedback_->setWordWrap(true);
	fh->addWidget(feedback_, 1);
	auto *dismiss = new QToolButton(feedbackBar_);
	dismiss->setText(QStringLiteral("✕"));
	dismiss->setAutoRaise(true);
	dismiss->setAccessibleName(QStringLiteral("Dismiss"));
	connect(dismiss, &QToolButton::clicked, feedbackBar_, &QWidget::hide);
	fh->addWidget(dismiss);
	feedbackBar_->hide();
	pv->addWidget(feedbackBar_);
	root->addWidget(pages_, 1);

	auto *heading = new QHBoxLayout;
	auto *fadersTitle = new QLabel(QStringLiteral("Faders"), lanesPage);
	fadersTitle->setFont(scaled(fadersTitle->font(), 1.1, true));
	heading->addWidget(fadersTitle);
	heading->addWidget(mutedLabel(QStringLiteral("Right-click a source, or select it and press M, to move it."), lanesPage), 1);
	lp->addLayout(heading);

	auto *scroll = new QScrollArea(lanesPage);
	scroll->setObjectName(QStringLiteral("lanesScroll"));
	lanesScroll_ = scroll;
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	auto *lanesBox = new QWidget(scroll);
	auto *lv = new QVBoxLayout(lanesBox);
	lv->setContentsMargins(0, 0, 0, 0);
	lv->setSpacing(8);
	lanesLayout_ = new QVBoxLayout;
	lanesLayout_->setSpacing(8);
	lv->addLayout(lanesLayout_);
	addFader_ = new QPushButton(QStringLiteral("+ Add a fader"), lanesBox);
	addFader_->setObjectName(QStringLiteral("addFader"));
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
	rest_ = new Lane(-1, lanesBox);
	rest_->setEverythingElse();
	rest_->setExpanded(false);
	connect(rest_, &Lane::newTagClicked, this, &Window::showReview);
	lv->addWidget(rest_);

	lockedGroup_ = new QFrame(lanesBox);
	lockedGroup_->setObjectName(QStringLiteral("lockedGroup"));
	lockedGroup_->setFrameShape(QFrame::StyledPanel);
	lockedGroup_->setFrameShadow(QFrame::Sunken);
	auto *lg = new QVBoxLayout(lockedGroup_);
	lg->setContentsMargins(10, 6, 10, 6);
	auto *lgh = new QHBoxLayout;
	lockedToggle_ = new QToolButton(lockedGroup_);
	lockedToggle_->setObjectName(QStringLiteral("lockedToggle"));
	lockedToggle_->setAutoRaise(true);
	lockedToggle_->setArrowType(Qt::RightArrow);
	lockedToggle_->setAccessibleName(QStringLiteral("Show the locked faders"));
	lgh->addWidget(lockedToggle_);
	auto *glyph = new QLabel(lockedGroup_);
	glyph->setPixmap(lockPixmap(lockedGroup_->palette().color(QPalette::WindowText), lockedGroup_->devicePixelRatioF()));
	glyph->setAccessibleName(QStringLiteral("Locked"));
	lgh->addWidget(glyph);
	lockedTitle_ = new QLabel(lockedGroup_);
	lockedTitle_->setObjectName(QStringLiteral("lockedTitle"));
	lockedTitle_->setFont(scaled(lockedTitle_->font(), 1.0, true));
	lgh->addWidget(lockedTitle_);
	lockedWhy_ = mutedLabel(QString(), lockedGroup_);
	lockedWhy_->setObjectName(QStringLiteral("lockedWhy"));
	lockedWhy_->setWordWrap(true);
	lgh->addWidget(lockedWhy_, 1);
	auto *upgrade = new QPushButton(QStringLiteral("Upgrade…"), lockedGroup_);
	upgrade->setObjectName(QStringLiteral("upgrade"));
	upgrade->setAutoDefault(false);
	upgrade->setToolTip(QStringLiteral("Opens the Faders portal, where you can change your plan."));
	connect(upgrade, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl(QStringLiteral("https://faders.tv/portal/"))); });
	lgh->addWidget(upgrade);
	lg->addLayout(lgh);
	lockedBody_ = new QWidget(lockedGroup_);
	lockedLayout_ = new QVBoxLayout(lockedBody_);
	lockedLayout_->setContentsMargins(0, 0, 0, 0);
	lockedBody_->hide();
	lg->addWidget(lockedBody_);
	connect(lockedToggle_, &QToolButton::clicked, this, [this] {
		lockedBody_->setVisible(!lockedBody_->isVisible());
		lockedToggle_->setArrowType(lockedBody_->isVisible() ? Qt::DownArrow : Qt::RightArrow);
	});
	// The whole title row opens it, not just the arrow.
	lockedTitle_->installEventFilter(this);
	lockedWhy_->installEventFilter(this);
	lv->addWidget(lockedGroup_);
	lv->addStretch(1);
	scroll->setWidget(lanesBox);
	lp->addWidget(scroll, 1);
	pages_->addWidget(lanesPage);

	// ── Place your sources ──
	review_ = new Review(pages_);
	pages_->addWidget(review_);
	connect(review_, &Review::doneRequested, this, &Window::showLanes);
	connect(review_, &Review::keepRequested, this, [this](const QString &uuid) { moveSources({uuid}, QStringLiteral("x:rest")); });
	connect(review_, &Review::keepAllRequested, this, [this] {
		QStringList all;
		for (const auto &s : snap_.sources)
			if (s.isNew())
				all << s.uuid;
		moveSources(all, QStringLiteral("x:rest"));
	});
	connect(review_, &Review::undoRequested, this, &Window::undo);
	connect(review_, &Review::moveRequested, this, [this](const QString &uuid, const QPoint &at) { moveMenu({uuid})->popup(at); });

	// ── Footer: links and Close (no OK, Cancel or Apply: changes apply as they're made) ──
	auto *rule = new QFrame(this);
	rule->setFrameShape(QFrame::HLine);
	rule->setFrameShadow(QFrame::Sunken);
	root->addWidget(rule);
	auto *footer = new QHBoxLayout;
	footer->setContentsMargins(16, 8, 16, 10);
	footer_ = mutedLabel(QString(), this);
	footer_->setTextFormat(Qt::RichText);
	footer_->setOpenExternalLinks(true);
	footer->addWidget(footer_, 1);
	close_ = new QPushButton(QStringLiteral("Close"), this);
	close_->setAutoDefault(false);
	footer->addWidget(close_);
	root->addLayout(footer);
	connect(close_, &QPushButton::clicked, this, &QWidget::close);

	// The plugin says when something changed; many changes at once are read once.
	refreshTimer_ = new QTimer(this);
	refreshTimer_->setSingleShot(true);
	refreshTimer_->setInterval(16);
	connect(refreshTimer_, &QTimer::timeout, this, &Window::refresh);
	connect(backend_, &Backend::changed, refreshTimer_, qOverload<>(&QTimer::start));
	refresh();
}

void Window::buildStatus(QVBoxLayout *into)
{
	statusCard_ = new QFrame(this);
	statusCard_->setObjectName(QStringLiteral("statusCard"));
	statusCard_->setAutoFillBackground(true);
	auto *v = new QVBoxLayout(statusCard_);
	v->setContentsMargins(14, 10, 14, 10);
	v->setSpacing(2);
	auto *top = new QHBoxLayout;
	statusDot_ = new QLabel(QStringLiteral("●"), statusCard_);
	top->addWidget(statusDot_);
	statusTitle_ = new QLabel(statusCard_);
	statusTitle_->setObjectName(QStringLiteral("statusTitle"));
	statusTitle_->setTextFormat(Qt::PlainText);
	statusTitle_->setFont(scaled(statusTitle_->font(), 1.15, true));
	top->addWidget(statusTitle_);
	statusLive_ = new QLabel(QStringLiteral(" LIVE "), statusCard_);
	statusLive_->setStyleSheet(QStringLiteral("QLabel { background: #e0306f; color: white; font-weight: bold; border-radius: 3px; }"));
	top->addWidget(statusLive_);
	top->addStretch(1);
	v->addLayout(top);
	statusDetail_ = new QLabel(statusCard_);
	statusDetail_->setTextFormat(Qt::RichText);
	statusDetail_->setOpenExternalLinks(true);
	statusDetail_->setWordWrap(true);
	v->addWidget(statusDetail_);
	statusMeta_ = mutedLabel(QString(), statusCard_);
	statusMeta_->setTextFormat(Qt::RichText);
	v->addWidget(statusMeta_);
	statusFine_ = mutedLabel(QString(), statusCard_);
	statusFine_->setTextFormat(Qt::PlainText);
	statusFine_->setWordWrap(true);
	v->addWidget(statusFine_);
	into->addWidget(statusCard_);
}

void Window::buildSettings(QVBoxLayout *into)
{
	auto *box = new QFrame(this);
	box->setObjectName(QStringLiteral("settings"));
	box->setFrameShape(QFrame::StyledPanel);
	auto *v = new QVBoxLayout(box);
	v->setContentsMargins(10, 4, 10, 6);
	auto *head = new QHBoxLayout;
	settingsToggle_ = new QToolButton(box);
	settingsToggle_->setText(QStringLiteral("Settings"));
	settingsToggle_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	settingsToggle_->setArrowType(Qt::RightArrow);
	settingsToggle_->setAutoRaise(true);
	head->addWidget(settingsToggle_);
	settingsSummary_ = mutedLabel(QString(), box);
	head->addWidget(settingsSummary_, 1);
	v->addLayout(head);
	settingsBody_ = new QWidget(box);
	auto *b = new QVBoxLayout(settingsBody_);
	b->setContentsMargins(20, 0, 0, 0);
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
	keyRow->addWidget(key_, 1);
	auto *show = new QToolButton(settingsBody_);
	show->setText(QStringLiteral("Show"));
	show->setCheckable(true);
	connect(show, &QToolButton::toggled, this, [this, show](bool on) {
		key_->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
		show->setText(on ? QStringLiteral("Hide") : QStringLiteral("Show"));
	});
	keyRow->addWidget(show);
	b->addLayout(keyRow);
	auto *hint = mutedLabel(QStringLiteral("Manage your keys in the <a href=\"https://faders.tv/portal/#plugin-keys\">Faders portal</a>."), settingsBody_);
	hint->setTextFormat(Qt::RichText);
	hint->setOpenExternalLinks(true);
	b->addWidget(hint);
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
	v->addWidget(settingsBody_);
	connect(settingsToggle_, &QToolButton::clicked, this, [this] {
		settingsBody_->setVisible(!settingsBody_->isVisible());
		settingsToggle_->setArrowType(settingsBody_->isVisible() ? Qt::DownArrow : Qt::RightArrow);
	});
	into->addWidget(box);
}

void Window::refresh()
{
	refreshTimer_->stop();
	// Keep keyboard focus on the same source, wherever it moved to.
	QString focusedChip;
	if (auto *c = qobject_cast<Chip *>(QApplication::focusWidget()); c && isAncestorOf(c))
		focusedChip = c->uuid();
	snap_ = backend_->snapshot();
	applyStatus();
	applySettings();
	applyLanes();
	review_->setSources(snap_);
	if (!focusedChip.isEmpty())
		focusChip(focusedChip);
	fixTabOrder();
	const int n = snap_.newCount();
	banner_->setVisible(n > 0);
	bannerText_->setText(n == 1 ? QStringLiteral("<b>1 new source</b> is waiting in Everything else. Faders never places a source for you.")
				    : QStringLiteral("<b>%1 new sources</b> are waiting in Everything else. Faders never places a source for you.").arg(n));
	bannerReview_->setText(QStringLiteral("Review %1…").arg(n));
	footer_->setText(QStringLiteral("Faders %1 · <a href=\"https://faders.tv/docs/streamer-setup/\">Setup guide</a> · "
					"<a href=\"https://faders.tv/portal/\">Portal</a> · <a href=\"https://faders.tv/support/\">Help</a>")
				 .arg(snap_.version.toHtmlEscaped()));
	if (pendingRename_ >= 0) {
		if (Lane *l = lane(pendingRename_)) {
			if (l->isLocked()) { // past the plan: it's in the locked group, so open that first
				lockedBody_->show();
				lockedToggle_->setArrowType(Qt::DownArrow);
				showFeedback(QStringLiteral("Fader %1 is past your plan, so it's locked: its sources play in Everything else.").arg(pendingRename_ + 1));
			}
			l->startRename();
		}
		pendingRename_ = -1;
	}
}

void Window::applyStatus()
{
	const bool dark = darkPalette(palette());
	const Status &st = snap_.status;
	QPalette p = statusCard_->palette();
	p.setColor(QPalette::Window, fillColor(st.tone, dark));
	statusCard_->setPalette(p);
	statusDot_->setStyleSheet(QStringLiteral("QLabel { color: %1; }").arg(edgeColor(st.tone, dark).name()));
	statusTitle_->setText(st.title);
	statusTitle_->setAccessibleName(QStringLiteral("Status: %1").arg(st.title));
	statusLive_->setVisible(st.live);
	statusDetail_->setText(st.detailHtml);
	statusDetail_->setVisible(!st.detailHtml.isEmpty());
	statusMeta_->setText(st.metaHtml);
	statusMeta_->setVisible(!st.metaHtml.isEmpty());
	statusFine_->setText(st.fine);
	statusFine_->setVisible(!st.fine.isEmpty());

	while (QLayoutItem *item = calloutsLayout_->takeAt(0)) {
		if (QWidget *w = item->widget()) {
			w->hide();
			w->deleteLater(); // a link in it may be what was just clicked
		}
		delete item;
	}
	for (const auto &c : snap_.callouts) {
		auto *f = new QFrame(callouts_);
		f->setObjectName(QStringLiteral("callout:") + c.id);
		f->setStyleSheet(QStringLiteral("QFrame#%1 { border-left: 4px solid %2; background: %3; }")
					 .arg(f->objectName().replace(QLatin1Char(':'), QLatin1Char('_')), edgeColor(c.tone, dark).name(), fillColor(c.tone, dark).name()));
		f->setObjectName(f->objectName().replace(QLatin1Char(':'), QLatin1Char('_')));
		auto *v = new QVBoxLayout(f);
		v->setContentsMargins(12, 6, 12, 6);
		auto *t = new QLabel(QStringLiteral("<b>%1</b>").arg(c.titleHtml), f);
		t->setTextFormat(Qt::RichText);
		t->setWordWrap(true);
		v->addWidget(t);
		auto *body = new QLabel(c.bodyHtml, f);
		body->setTextFormat(Qt::RichText);
		body->setWordWrap(true);
		body->setOpenExternalLinks(true);
		v->addWidget(body);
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
	settingsSummary_->setText(summary);
	// Opened when something needs doing there: on the first read, or when the key goes missing.
	// After that it's the streamer's to open or close.
	const bool needs = snap_.key.isEmpty() || !snap_.enabled;
	if (!settingsShown_ || (needs && !settingsNeeded_)) {
		settingsBody_->setVisible(needs);
		settingsToggle_->setArrowType(needs ? Qt::DownArrow : Qt::RightArrow);
	}
	settingsNeeded_ = needs;
	settingsShown_ = true;
}

Chip *Window::chipFor(const Source &s)
{
	QPointer<Chip> &c = chips_[s.uuid];
	if (!c) {
		c = new Chip(s.uuid, this);
		connect(c, &Chip::menuRequested, this, [this](const QString &uuid, const QPoint &at) { moveMenu({uuid})->popup(at); });
		connect(c, &Chip::removeRequested, this, [this](const QString &uuid) { moveSources({uuid}, QStringLiteral("x:rest")); });
	}
	QString where;
	if (s.lane >= 0 && s.lane < snap_.faders.size())
		where = s.state == QLatin1String("locked") ? QStringLiteral("on %1, locked: plays in Everything else").arg(snap_.faders[s.lane].name)
							     : QStringLiteral("on %1").arg(snap_.faders[s.lane].name);
	else if (s.state == QLatin1String("deleted"))
		where = QStringLiteral("in Everything else (its fader \"%1\" is gone)").arg(s.saved);
	else
		where = QStringLiteral("in Everything else");
	c->set(s.name, s.isNew(), s.lane >= 0, where);
	QString tip = s.name;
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
	c->setToolTip(tip + (s.lane >= 0 ? QStringLiteral("\nRight-click or M: Move to…  ·  ✕ or Delete: Everything else") : QStringLiteral("\nRight-click or M: Move to…")));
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
			names[i] = text.trimmed();
			QString error;
			if (!backend_->setFaders(names, &error))
				return error.isEmpty() ? QStringLiteral("That name didn't work.") : error;
			refresh();
			return QString();
		};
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
		connect(l, &Lane::youtubeTrackPicked, this, [this](int track) { backend_->setYoutubeTrack(track); });
		lanes_.push_back(l);
	}

	// Chips: one per source, kept across refreshes (focus and selection stay put).
	QHash<QString, bool> seen;
	QVector<QVector<Chip *>> byLane(n);
	QVector<Chip *> rest;
	QVector<int> newIn(n, 0);
	int restNew = 0;
	QVector<const Source *> order;
	for (const auto &s : snap_.sources)
		order << &s;
	std::stable_sort(order.begin(), order.end(), [](const Source *a, const Source *b) { return a->name.compare(b->name, Qt::CaseInsensitive) < 0; });
	Chip *tw = nullptr, *yt = nullptr;
	for (const Source *s : order) {
		Chip *c = chipFor(*s);
		seen.insert(s->uuid, true);
		if (s->lane >= 0 && s->lane < n) {
			if (s->lane == snap_.split.lane && s->uuid == snap_.split.twitch)
				tw = c;
			else if (s->lane == snap_.split.lane && s->uuid == snap_.split.youtube)
				yt = c;
			else
				byLane[s->lane] << c; // on the split fader: anything else saved there (a locked split)
			newIn[s->lane] += s->isNew() ? 1 : 0;
		} else {
			rest << c;
			restNew += s->isNew() ? 1 : 0;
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
			l->setSlots(tw, yt, byLane[i]);
		} else {
			l->setChips(byLane[i], newIn[i]);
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
	rest_->setChips(rest, restNew);
	rest_->setNote(firstLocked >= 0 ? QStringLiteral("plus alerts, transitions and the locked faders' sources") : QStringLiteral("plus alerts and transitions"));
	lockedGroup_->setVisible(firstLocked >= 0);
	if (firstLocked >= 0) {
		lockedTitle_->setText(firstLocked == lastLocked ? QStringLiteral("Fader %1").arg(firstLocked + 1)
								: QStringLiteral("Faders %1–%2").arg(firstLocked + 1).arg(lastLocked + 1));
		const QString needs = unlock.isEmpty() ? QStringLiteral("no plan has this many faders") : QStringLiteral("needs %1").arg(unlock);
		lockedWhy_->setText(QStringLiteral("Locked · %1. Their audio plays in Everything else; your choices are kept.").arg(needs));
		lockedGroup_->setAccessibleName(lockedTitle_->text() + QStringLiteral(", ") + lockedWhy_->text());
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

void Window::setFaders(const QStringList &names)
{
	QString error;
	if (!backend_->setFaders(names, &error))
		showFeedback(error);
	// Not now: this runs inside a lane's own menu action, and the lane may be the one removed.
	refreshTimer_->start();
}

void Window::showReview()
{
	review_->setSources(snap_);
	review_->setConfirmation(QString(), false); // a confirmation from the lanes would be stale here
	pages_->setCurrentWidget(review_);
}

void Window::showLanes()
{
	pages_->setCurrentIndex(0);
}

QMenu *Window::moveMenu(const QStringList &uuids)
{
	delete menu_.data();
	menu_ = new QMenu(this);
	menu_->setObjectName(QStringLiteral("moveMenu"));
	QVector<const Source *> picked;
	for (const auto &u : uuids)
		if (const Source *s = snap_.find(u))
			picked << s;
	// Names go into menu texts, where & would underline the next letter instead of showing.
	auto esc = [](QString t) { return t.replace(QLatin1Char('&'), QStringLiteral("&&")); };
	const QString who = picked.size() == 1 ? esc(picked[0]->name) : QStringLiteral("%1 sources").arg(picked.size());
	auto *title = menu_->addAction(QStringLiteral("Move %1 to").arg(who));
	title->setEnabled(false);
	auto allIn = [&](int lane) {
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
			add(QStringLiteral("%1  %2 · Twitch%3").arg(num, esc(f.name), onlyTw ? QStringLiteral(" (it's here)") : QString()), QStringLiteral("tw:") + f.name, !onlyTw);
			add(QStringLiteral("%1  %2 · YouTube%3").arg(num, esc(f.name), onlyYt ? QStringLiteral(" (it's here)") : QString()), QStringLiteral("yt:") + f.name, !onlyYt);
			continue;
		}
		const bool here = allIn(i);
		const QString suffix = here ? (picked.size() == 1 ? QStringLiteral(" (it's here)") : QStringLiteral(" (they're here)")) : QString();
		add(QStringLiteral("%1  %2%3\t%4").arg(num, esc(f.name), suffix).arg(count), QStringLiteral("f:") + f.name, !here);
	}
	menu_->addSeparator();
	bool allNew = !picked.isEmpty();
	for (const Source *s : picked)
		allNew = allNew && s->isNew();
	bool allRest = !picked.isEmpty();
	for (const Source *s : picked)
		allRest = allRest && s->lane < 0 && !s->isNew();
	const QString restHere = picked.size() == 1 ? QStringLiteral(" (it's here)") : QStringLiteral(" (they're here)");
	add(allNew ? QStringLiteral("0  Keep in Everything else") : QStringLiteral("0  Everything else%1\t%2").arg(allRest ? restHere : QString()).arg(snap_.countIn(-1)),
	    QStringLiteral("x:rest"), !allRest);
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
	if (uuids.size() == 1) {
		const Source *s = snap_.find(uuids[0]);
		who = s ? QStringLiteral("\"%1\"").arg(s->name) : QStringLiteral("1 source");
	} else {
		who = QStringLiteral("%1 sources").arg(uuids.size());
	}
	if (value == QLatin1String("x:rest")) {
		const bool wereNew = std::all_of(previous.begin(), previous.end(), [](const QString &p) { return p == QLatin1String("x:new"); });
		return wereNew ? QStringLiteral("Kept %1 in Everything else.").arg(who) : QStringLiteral("Moved %1 to Everything else.").arg(who);
	}
	if (value == QLatin1String("x:new"))
		return QStringLiteral("%1 %2 NEW again.").arg(who, uuids.size() == 1 ? QStringLiteral("is") : QStringLiteral("are"));
	if (value.startsWith(QLatin1String("tw:")))
		return QStringLiteral("Moved %1 to %2 · Twitch.").arg(who, faderOf(value));
	if (value.startsWith(QLatin1String("yt:")))
		return QStringLiteral("Moved %1 to %2 · YouTube.").arg(who, faderOf(value));
	return QStringLiteral("Moved %1 to %2.").arg(who, faderOf(value));
}

bool Window::moveSources(const QStringList &uuids, const QString &value)
{
	Move m;
	QStringList errors, moved, previous;
	for (const auto &uuid : uuids) {
		const QString before = snap_.placementValue(uuid);
		QString error;
		if (backend_->move(uuid, value, &error)) {
			m.items.push_back({uuid, before});
			moved << uuid;
			previous << before;
		} else {
			errors << (error.isEmpty() ? QStringLiteral("That move didn't happen.") : error);
		}
	}
	if (!m.items.isEmpty()) {
		m.text = describe(moved, value, previous);
		history_.push_back(m);
		if (history_.size() > 100)
			history_.removeFirst();
		review_->setConfirmation(m.text, true);
	}
	if (!errors.isEmpty())
		showFeedback(errors.size() == 1 ? errors[0] : QStringLiteral("%1 (and %2 more)").arg(errors[0]).arg(errors.size() - 1));
	else
		feedbackBar_->hide();
	refresh();
	return errors.isEmpty();
}

bool Window::undo()
{
	if (history_.isEmpty())
		return false;
	const Move m = history_.takeLast();
	bool ok = true;
	for (const auto &item : m.items) {
		QString error;
		ok = backend_->move(item.first, item.second, &error) && ok;
	}
	review_->setConfirmation(ok ? QStringLiteral("Undone: %1").arg(m.text) : QStringLiteral("Couldn't undo all of that: a fader may be gone."), !history_.isEmpty());
	refresh();
	return ok;
}

void Window::showFeedback(const QString &text)
{
	feedback_->setText(text);
	feedbackBar_->setVisible(!text.isEmpty());
}

QByteArray Window::saveState() const
{
	return saveGeometry();
}

bool Window::restoreState(const QByteArray &state)
{
	// restoreGeometry moves a window whose screen is gone onto one that's there.
	if (state.isEmpty() || !restoreGeometry(state))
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
			lockedToggle_->setArrowType(Qt::DownArrow);
		}
		c->setFocus(Qt::OtherFocusReason);
		return;
	}
}

// Tab goes through the window in reading order: the settings, the banner, then each lane's header
// followed by its chips, Everything else, the locked faders, and Close.
void Window::fixTabOrder()
{
	QVector<QWidget *> order{settingsToggle_, enabled_, key_, onlyLive_, bannerReview_};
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

bool Window::eventFilter(QObject *watched, QEvent *event)
{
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
	emit stateChanged();
}

void Window::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	emit stateChanged();
}

void Window::hideEvent(QHideEvent *event)
{
	QWidget::hideEvent(event);
	emit stateChanged();
}

} // namespace fdr
