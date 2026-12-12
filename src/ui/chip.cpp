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

#include <QAccessible>
#include <QAccessibleWidget>
#include <QApplication>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>
#include <cmath>

#include "theme.hpp"
#include "meter.hpp"

namespace fdr {

namespace {
// What a screen reader is told a chip is: an item in a list you can select (its state, not only
// words), with "toggle" (select it, as Space) and "show menu" (Move to…, as the Menu key).
class ChipAccessible : public QAccessibleWidget { // QAccessibleWidget is its own action interface
public:
	explicit ChipAccessible(Chip *c) : QAccessibleWidget(c, QAccessible::ListItem) {}
	Chip *chip() const { return static_cast<Chip *>(widget()); }
	QAccessible::State state() const override
	{
		QAccessible::State s = QAccessibleWidget::state();
		s.selectable = true;
		s.selected = chip()->isSelected();
		s.focusable = true;
		return s;
	}
	// press too: Windows' UIA Invoke (NVDA's "activate") calls it.
	QStringList actionNames() const override { return {pressAction(), toggleAction(), showMenuAction()}; }
	void doAction(const QString &name) override
	{
		if (name == toggleAction() || name == pressAction())
			emit chip()->toggleRequested(chip()->uuid());
		else if (name == showMenuAction())
			emit chip()->menuRequested(chip()->uuid(), chip()->mapToGlobal(QPoint(0, chip()->height())));
	}
	QStringList keyBindingsForAction(const QString &name) const override
	{
		return name == showMenuAction() ? QStringList{QStringLiteral("Menu")} : QStringList{QStringLiteral("Space")};
	}
};
} // namespace

QAccessibleInterface *chipAccessible(const QString &, QObject *object)
{
	if (auto *c = qobject_cast<Chip *>(object))
		return new ChipAccessible(c);
	return nullptr;
}

namespace {
constexpr int PAD_X = 8, PAD_Y = 3, GAP = 5, REMOVE = 14;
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
	updateAccessibleName();
	updateGeometry();
	update();
}

void Chip::setMeterLevel(double level)
{
	if (std::abs(level - meter_) < 0.01 && !(level == 0 && meter_ != 0))
		return; // nothing a pixel would show: no repaint
	meter_ = level;
	const QString words = meterWords(level);
	if (words != meterWords_) { // 6 dB steps: not spoken 16 times a second
		meterWords_ = words;
		setAccessibleDescription(QStringLiteral("level %1").arg(words));
	}
	if (isVisible())
		update(); // only chips on screen paint
}

void Chip::setSelected(bool on)
{
	if (selected_ == on)
		return;
	selected_ = on;
	updateAccessibleName();
	updateGeometry(); // the ✓ takes room
	update();
	QAccessible::State changed;
	changed.selected = true;
	QAccessibleStateChangeEvent ev(this, changed);
	QAccessible::updateAccessibility(&ev);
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
#ifdef Q_OS_MACOS
	// Selected is a state (ChipAccessible); VoiceOver doesn't always say it for a list item,
	// so on macOS the name says it too (NVDA would say it twice).
	if (selected_)
		name += QStringLiteral(", selected");
#endif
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
	if (selected_)
		w += fm.horizontalAdvance(QStringLiteral("✓")) + GAP;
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
	const Theme &t = Theme::cached(pal); // the c-refined chip: --chip fill, --chip-b border, 3 px corners
	const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
	// Selected: a ✓, a fill and an outline, never colour alone (c-refined-4).
	QColor fill = selected_ ? t.hi : t.chip;
	if (hover_ && !selected_)
		fill = t.dark ? fill.lighter(118) : fill.darker(104);
	p.setPen(QPen(selected_ ? (t.dark ? t.hi.lighter(160) : t.hi.darker(130)) : t.chipBorder, 1));
	p.setBrush(fill);
	p.drawRoundedRect(r, 3, 3);
	if (hasFocus()) { // 2 px ring in the theme's highlight colour
		p.setPen(QPen(selected_ ? t.text : t.focus, 2));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 3, 3);
	}
	int x = PAD_X;
	const QFontMetrics fm(font());
	const int right = removable_ ? removeRect().left() - GAP : width() - PAD_X;
	const int check = selected_ ? fm.horizontalAdvance(QStringLiteral("✓")) + GAP : 0;
	int tagWidth = 0;
	if (new_)
		tagWidth = QFontMetrics(tagFont(font())).horizontalAdvance(newWord()) + 8 + GAP;
	const QString shown = fm.elidedText(text_, Qt::ElideRight, std::max(10, right - x - tagWidth - check));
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
	if (selected_) {
		p.setPen(t.hiText);
		p.drawText(x, baseline, QStringLiteral("✓"));
		x += fm.horizontalAdvance(QStringLiteral("✓")) + GAP;
	}
	p.setPen(selected_ ? t.hiText : t.text);
	p.setFont(font());
	p.drawText(x, baseline, shown);
	x += fm.horizontalAdvance(shown) + GAP;
	if (new_) {
		const QFont tf = tagFont(font());
		const QFontMetrics tfm(tf);
		const QRect tag(x, (height() - tfm.height()) / 2 - 1, tfm.horizontalAdvance(newWord()) + 8, tfm.height() + 2);
		p.setPen(QPen(t.fresh, 1));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(QRectF(tag).adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
		p.setFont(tf);
		p.drawText(tag, Qt::AlignCenter, newWord());
		p.setFont(font());
	}
	if (meter_ > 0) { // the level: a 2 px line along the bottom edge, below the text
		const qreal w = (width() - 6) * meter_;
		p.setPen(Qt::NoPen);
		p.setBrush(selected_ ? t.hiText : t.ok);
		p.drawRoundedRect(QRectF(3, height() - 3, w, 2), 1, 1);
	}
	if (removable_) {
		const QRect rr = removeRect().adjusted(4, 4, -4, -4);
		QColor c = selected_ ? t.hiText : hover_ ? t.text2 : t.muted;
		p.setPen(QPen(c, 1.4));
		p.drawLine(rr.topLeft(), rr.bottomRight());
		p.drawLine(rr.topRight(), rr.bottomLeft());
	}
}

void Chip::mousePressEvent(QMouseEvent *e)
{
	pressedRemove_ = e->button() == Qt::LeftButton && removeRect().contains(e->position().toPoint());
	pressed_ = e->button() == Qt::LeftButton && !pressedRemove_;
	pressPos_ = e->position().toPoint();
	setFocus(Qt::MouseFocusReason);
	QWidget::mousePressEvent(e);
}

void Chip::mouseMoveEvent(QMouseEvent *e)
{
	if (pressed_ && (e->position().toPoint() - pressPos_).manhattanLength() >= QApplication::startDragDistance()) {
		pressed_ = false;
		emit dragRequested(uuid_);
		return;
	}
	QWidget::mouseMoveEvent(e);
}

void Chip::mouseReleaseEvent(QMouseEvent *e)
{
	if (pressedRemove_ && removeRect().contains(e->position().toPoint()))
		emit removeRequested(uuid_);
	else if (pressed_ && e->button() == Qt::LeftButton && rect().contains(e->position().toPoint()))
		emit clicked(uuid_, e->modifiers());
	pressedRemove_ = false;
	pressed_ = false;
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
	const bool shift = e->modifiers() & Qt::ShiftModifier;
	switch (e->key()) {
	case Qt::Key_Space:
		emit toggleRequested(uuid_);
		return;
	case Qt::Key_Left:
		emit navigate(uuid_, -1, 0, shift);
		return;
	case Qt::Key_Right:
		emit navigate(uuid_, 1, 0, shift);
		return;
	case Qt::Key_Up:
		emit navigate(uuid_, 0, -1, shift);
		return;
	case Qt::Key_Down:
		emit navigate(uuid_, 0, 1, shift);
		return;
	case Qt::Key_A:
		if (e->matches(QKeySequence::SelectAll)) { // Ctrl+A, ⌘A on macOS
			emit selectAllRequested(uuid_);
			return;
		}
		break;
	default:
		break;
	}
	// Numbers, 0 / Delete, N, + / −, Ctrl+Z and Esc are the window's (src/ui/window.cpp).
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
