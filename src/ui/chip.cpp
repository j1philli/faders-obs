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
#include "chip.hpp"

#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>

namespace fdr {

namespace {
constexpr int PAD_X = 8, PAD_Y = 4, GAP = 6, REMOVE = 14;
QString newWord()
{
	return QStringLiteral("NEW");
}
QFont tagFont(const QFont &base)
{
	QFont f = base;
	if (f.pointSizeF() > 0)
		f.setPointSizeF(f.pointSizeF() * 0.8);
	else if (f.pixelSize() > 0)
		f.setPixelSize(std::max(8, int(f.pixelSize() * 0.8)));
	f.setBold(true);
	return f;
}
} // namespace

Chip::Chip(const QString &uuid, QWidget *parent) : QWidget(parent), uuid_(uuid)
{
	setObjectName(QStringLiteral("chip:") + uuid);
	setFocusPolicy(Qt::StrongFocus);
	setAttribute(Qt::WA_Hover);
	setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void Chip::set(const QString &text, bool isNew, bool removable, const QString &where)
{
	if (text == text_ && isNew == new_ && removable == removable_ && where == where_)
		return;
	text_ = text;
	new_ = isNew;
	removable_ = removable;
	where_ = where;
	setToolTip(removable_ ? QStringLiteral("%1\nRight-click or M: Move to…  ·  ✕: Everything else").arg(text_)
			      : QStringLiteral("%1\nRight-click or M: Move to…").arg(text_));
	updateAccessibleName();
	updateGeometry();
	update();
}

void Chip::setHighlight(const QString &match)
{
	if (match_ == match)
		return;
	match_ = match;
	update();
}

void Chip::updateAccessibleName()
{
	QString name = text_;
	if (new_)
		name += QStringLiteral(", NEW");
	if (!where_.isEmpty())
		name += QStringLiteral(", ") + where_;
	setAccessibleName(name);
}

QSize Chip::sizeHint() const
{
	const QFontMetrics fm(font());
	int w = PAD_X * 2 + fm.horizontalAdvance(text_) + 2; // + rounding slack
	if (new_)
		w += GAP + QFontMetrics(tagFont(font())).horizontalAdvance(newWord()) + 8;
	if (removable_)
		w += GAP + REMOVE;
	return QSize(std::min(w, 320), fm.height() + PAD_Y * 2 + 2);
}

QRect Chip::removeRect() const
{
	if (!removable_)
		return {};
	return QRect(width() - PAD_X - REMOVE, (height() - REMOVE) / 2, REMOVE, REMOVE);
}

void Chip::paintEvent(QPaintEvent *)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing);
	const QPalette &pal = palette();
	const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
	QColor fill = pal.color(QPalette::Button);
	if (hover_)
		fill = fill.lighter(115);
	p.setPen(QPen(pal.color(QPalette::Mid), 1));
	p.setBrush(fill);
	p.drawRoundedRect(r, 4, 4);
	if (hasFocus()) { // 2 px ring in the theme's highlight colour
		p.setPen(QPen(pal.color(QPalette::Highlight), 2));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(r.adjusted(1, 1, -1, -1), 4, 4);
	}
	int x = PAD_X;
	const QFontMetrics fm(font());
	const int right = removable_ ? removeRect().left() - GAP : width() - PAD_X;
	int tagWidth = 0;
	if (new_)
		tagWidth = QFontMetrics(tagFont(font())).horizontalAdvance(newWord()) + 8 + GAP;
	const QString shown = fm.elidedText(text_, Qt::ElideRight, std::max(10, right - x - tagWidth));
	const int baseline = (height() + fm.ascent() - fm.descent()) / 2;
	// A filter's match, marked behind the text.
	const int at = match_.isEmpty() ? -1 : shown.indexOf(match_, 0, Qt::CaseInsensitive);
	if (at >= 0) {
		const int mx = x + fm.horizontalAdvance(shown.left(at));
		const int mw = fm.horizontalAdvance(shown.mid(at, match_.size()));
		QColor hl = pal.color(QPalette::Highlight);
		hl.setAlpha(110);
		p.fillRect(QRect(mx, PAD_Y, mw, height() - PAD_Y * 2), hl);
	}
	p.setPen(pal.color(QPalette::ButtonText));
	p.setFont(font());
	p.drawText(x, baseline, shown);
	x += fm.horizontalAdvance(shown) + GAP;
	if (new_) {
		const QFont tf = tagFont(font());
		const QFontMetrics tfm(tf);
		const QRect tag(x, (height() - tfm.height()) / 2 - 1, tfm.horizontalAdvance(newWord()) + 8, tfm.height() + 2);
		p.setPen(QPen(pal.color(QPalette::Highlight), 1));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(QRectF(tag).adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
		p.setFont(tf);
		p.drawText(tag, Qt::AlignCenter, newWord());
		p.setFont(font());
	}
	if (removable_) {
		const QRect rr = removeRect().adjusted(3, 3, -3, -3);
		QColor c = pal.color(QPalette::ButtonText);
		c.setAlpha(hover_ ? 230 : 150);
		p.setPen(QPen(c, 1.4));
		p.drawLine(rr.topLeft(), rr.bottomRight());
		p.drawLine(rr.topRight(), rr.bottomLeft());
	}
}

void Chip::mousePressEvent(QMouseEvent *e)
{
	pressedRemove_ = e->button() == Qt::LeftButton && removeRect().contains(e->position().toPoint());
	setFocus(Qt::MouseFocusReason);
	QWidget::mousePressEvent(e);
}

void Chip::mouseReleaseEvent(QMouseEvent *e)
{
	if (pressedRemove_ && removeRect().contains(e->position().toPoint()))
		emit removeRequested(uuid_);
	pressedRemove_ = false;
	QWidget::mouseReleaseEvent(e);
}

void Chip::keyPressEvent(QKeyEvent *e)
{
	const bool menu = (e->key() == Qt::Key_M && !(e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) ||
			  e->key() == Qt::Key_Menu || (e->key() == Qt::Key_F10 && (e->modifiers() & Qt::ShiftModifier));
	if (menu) {
		emit menuRequested(uuid_, mapToGlobal(QPoint(0, height())));
		return;
	}
	if (removable_ && (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace)) {
		emit removeRequested(uuid_);
		return;
	}
	QWidget::keyPressEvent(e);
}

void Chip::contextMenuEvent(QContextMenuEvent *e)
{
	emit menuRequested(uuid_, e->globalPos());
}

void Chip::enterEvent(QEnterEvent *e)
{
	hover_ = true;
	update();
	QWidget::enterEvent(e);
}

// OBS's theme sets fonts after a chip is made: measure again then.
void Chip::changeEvent(QEvent *e)
{
	if (e->type() == QEvent::FontChange || e->type() == QEvent::StyleChange)
		updateGeometry();
	QWidget::changeEvent(e);
}

void Chip::leaveEvent(QEvent *e)
{
	hover_ = false;
	update();
	QWidget::leaveEvent(e);
}

} // namespace fdr
