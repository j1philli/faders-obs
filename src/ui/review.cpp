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
#include "review.hpp"

#include <QApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMap>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

namespace fdr {

namespace {
QLabel *mutedLabel(const QString &text, QWidget *parent)
{
	auto *l = new QLabel(text, parent);
	l->setProperty("muted", true); // coloured by the window's style sheet (theme.cpp)
	l->setWordWrap(true);
	return l;
}
} // namespace

Review::Review(QWidget *parent) : QWidget(parent)
{
	setObjectName(QStringLiteral("review"));
	auto *v = new QVBoxLayout(this);
	v->setContentsMargins(16, 12, 16, 12);
	v->setSpacing(8);

	auto *head = new QHBoxLayout;
	auto *back = new QPushButton(QStringLiteral("‹ Faders"), this);
	back->setObjectName(QStringLiteral("back"));
	back->setFlat(true);
	back->setAutoDefault(false);
	connect(back, &QPushButton::clicked, this, &Review::doneRequested);
	head->addWidget(back);
	auto *title = new QLabel(QStringLiteral("Place your sources"), this);
	QFont f = title->font();
	f.setBold(true);
	if (f.pointSizeF() > 0)
		f.setPointSizeF(f.pointSizeF() * 1.25);
	title->setFont(f);
	head->addWidget(title);
	newTag_ = new QLabel(this);
	newTag_->setProperty("tag", QStringLiteral("new"));
	QFont tagFont = newTag_->font();
	if (tagFont.pointSizeF() > 0)
		tagFont.setPointSizeF(tagFont.pointSizeF() * 0.8);
	tagFont.setBold(true);
	newTag_->setFont(tagFont);
	head->addWidget(newTag_);
	head->addStretch(1);
	auto *done = new QPushButton(QStringLiteral("Done"), this);
	done->setObjectName(QStringLiteral("done"));
	done->setAutoDefault(false);
	connect(done, &QPushButton::clicked, this, &Review::doneRequested);
	head->addWidget(done);
	v->addLayout(head);
	v->addWidget(mutedLabel(QStringLiteral("Not placed by you yet. They play in Everything else, or on the fader a track you put there brought them to, until you move or keep them."), this));

	confirmBar_ = new QFrame(this);
	auto *cb = new QHBoxLayout(confirmBar_);
	cb->setContentsMargins(8, 4, 8, 4);
	confirmation_ = new QLabel(confirmBar_);
	confirmation_->setObjectName(QStringLiteral("confirmation"));
	confirmation_->setTextFormat(Qt::PlainText);
	confirmation_->setAccessibleName(QStringLiteral("Last move"));
	cb->addWidget(confirmation_, 1);
	undo_ = new QPushButton(QStringLiteral("Undo"), confirmBar_);
	undo_->setObjectName(QStringLiteral("undo"));
	undo_->setAutoDefault(false);
	connect(undo_, &QPushButton::clicked, this, &Review::undoRequested);
	cb->addWidget(undo_);
	confirmBar_->hide();
	v->addWidget(confirmBar_);

	auto *bar = new QHBoxLayout;
	bar->addStretch(1);
	keepAll_ = new QPushButton(this);
	keepAll_->setObjectName(QStringLiteral("keepAll"));
	keepAll_->setAutoDefault(false);
	keepAll_->setToolTip(QStringLiteral("Keep all of them where they play now. They stop being NEW."));
	connect(keepAll_, &QPushButton::clicked, this, &Review::keepAllRequested);
	bar->addWidget(keepAll_);
	v->addLayout(bar);

	auto *scroll = new QScrollArea(this);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	list_ = new QWidget(scroll);
	listLayout_ = new QVBoxLayout(list_);
	listLayout_->setContentsMargins(0, 0, 0, 0);
	listLayout_->setSpacing(4);
	scroll->setWidget(list_);
	v->addWidget(scroll, 1);
	empty_ = mutedLabel(QStringLiteral("Nothing new: every source has a place. New sources you add in OBS show up here."), this);
	v->addWidget(empty_);
	v->addWidget(mutedLabel(QStringLiteral("Sorted by OBS source type. The type sets the order, nothing else."), this));
}

void Review::setSources(const Snapshot &s)
{
	// Rebuilt only when the NEW sources change (the status refreshes while live would otherwise
	// move focus and swallow clicks).
	QString signature;
	for (const auto &src : s.sources)
		if (src.isNew())
			signature += src.uuid + QLatin1Char('\x1f') + src.name + QLatin1Char('\x1f') + src.kindName + QLatin1Char('\x1f') + src.scenes.join(QLatin1Char(',')) + QLatin1Char('\x1e');
	if (signature == signature_ && rows_ > 0)
		return;
	signature_ = signature;

	// Keep keyboard focus on the same button (or the same row's, if its row went away).
	int focusRow = -1;
	QString focusName;
	QWidget *focused = QApplication::focusWidget();
	if (focused && list_->isAncestorOf(focused)) {
		focusRow = focused->property("row").toInt();
		focusName = focused->objectName();
	}

	while (QLayoutItem *item = listLayout_->takeAt(0)) {
		if (QWidget *w = item->widget()) {
			w->hide();
			w->deleteLater(); // a click on one of its buttons may still be on its way out
		}
		delete item;
	}
	QMap<QString, QVector<const Source *>> byKind;
	for (const auto &src : s.sources)
		if (src.isNew())
			byKind[src.kindName.isEmpty() ? src.kind : src.kindName].push_back(&src);
	rows_ = 0;
	groups_.clear();
	QVector<QPushButton *> firstButtons;
	for (auto it = byKind.cbegin(); it != byKind.cend(); ++it) {
		groups_ << it.key();
		auto *heading = new QLabel(QStringLiteral("%1  %2").arg(it.key().toUpper()).arg(it.value().size()), list_);
		QFont f = heading->font();
		f.setBold(true);
		heading->setFont(f);
		heading->setAccessibleName(QStringLiteral("%1, %2").arg(it.key()).arg(it.value().size()));
		listLayout_->addWidget(heading);
		for (const Source *src : it.value()) {
			auto *row = new QFrame(list_);
			row->setObjectName(QStringLiteral("row:") + src->uuid);
			row->setProperty("reviewRow", true);
			auto *h = new QHBoxLayout(row);
			h->setContentsMargins(8, 4, 8, 4);
			auto *text = new QVBoxLayout;
			auto *nameRow = new QHBoxLayout;
			nameRow->setSpacing(6);
			auto *name = new QLabel(src->name, row);
			name->setTextFormat(Qt::PlainText);
			QFont nf = name->font();
			nf.setWeight(QFont::DemiBold);
			name->setFont(nf);
			nameRow->addWidget(name);
			auto *tag = new QLabel(QStringLiteral("NEW"), row);
			tag->setProperty("tag", QStringLiteral("new"));
			QFont tf = tag->font();
			if (tf.pointSizeF() > 0)
				tf.setPointSizeF(tf.pointSizeF() * 0.8);
			tf.setBold(true);
			tag->setFont(tf);
			nameRow->addWidget(tag);
			nameRow->addStretch(1);
			text->addLayout(nameRow);
			QString where = src->kindName;
			// Where it plays now: a track on a fader may have brought it there (it's still NEW).
			if (src->viaTrack > 0 && src->lane >= 0 && src->lane < s.faders.size())
				where = QStringLiteral("Plays on %1 through Track %2 · ").arg(s.faders[src->lane].name).arg(src->viaTrack) + where;
			if (!src->scenes.isEmpty())
				where += QStringLiteral(" · in ") + src->scenes.mid(0, 3).join(QStringLiteral(", ")) +
					 (src->scenes.size() > 3 ? QStringLiteral(" and %1 more").arg(src->scenes.size() - 3) : QString());
			text->addWidget(mutedLabel(where, row));
			h->addLayout(text, 1);
			auto *move = new QPushButton(QStringLiteral("Move to…"), row);
			move->setObjectName(QStringLiteral("moveTo:") + src->uuid);
			move->setProperty("primary", true);
			move->setAutoDefault(false);
			move->setAccessibleName(QStringLiteral("Move %1 to…").arg(src->name));
			move->setProperty("row", rows_);
			const QString uuid = src->uuid;
			connect(move, &QPushButton::clicked, this, [this, move, uuid] { emit moveRequested(uuid, move->mapToGlobal(QPoint(0, move->height()))); });
			h->addWidget(move);
			auto *keep = new QPushButton(QStringLiteral("Keep here"), row);
			keep->setObjectName(QStringLiteral("keep:") + src->uuid);
			keep->setAutoDefault(false);
			const bool onFader = src->viaTrack > 0 && src->lane >= 0 && src->lane < s.faders.size() && src->state == QLatin1String("track");
			keep->setAccessibleName(onFader ? QStringLiteral("Keep %1 on %2").arg(src->name, s.faders[src->lane].name) : QStringLiteral("Keep %1 in Everything else").arg(src->name));
			keep->setProperty("row", rows_);
			connect(keep, &QPushButton::clicked, this, [this, uuid] { emit keepRequested(uuid); });
			h->addWidget(keep);
			listLayout_->addWidget(row);
			firstButtons << move;
			rows_++;
		}
	}
	listLayout_->addStretch(1);
	newTag_->setText(QStringLiteral("%1 NEW").arg(rows_));
	newTag_->setVisible(rows_ > 0);
	keepAll_->setText(QStringLiteral("Keep all %1 here").arg(rows_));
	keepAll_->setVisible(rows_ > 0);
	empty_->setVisible(rows_ == 0);
	if (focusRow >= 0 && !firstButtons.isEmpty()) {
		auto *same = list_->findChild<QPushButton *>(focusName);
		QPushButton *target = same && !same->isHidden() ? same : firstButtons[std::min(focusRow, int(firstButtons.size()) - 1)];
		if (!same && focusName.startsWith(QLatin1String("keep:"))) // same row number, same kind of button
			if (auto *k = list_->findChild<QPushButton *>(QStringLiteral("keep:") + target->objectName().mid(7)))
				target = k;
		target->setFocus(Qt::OtherFocusReason);
	}
}

void Review::setConfirmation(const QString &text, bool canUndo)
{
	confirmation_->setText(text);
	confirmBar_->setVisible(!text.isEmpty());
	undo_->setVisible(canUndo);
}

} // namespace fdr
