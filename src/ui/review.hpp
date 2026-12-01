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
// Place your sources: every NEW source (never placed, so playing in Everything else), grouped by
// OBS source type. Each offers Move to… and Keep here; nothing is guessed or suggested, and every
// move says what it did, with Undo. The first start opens the window here.
#pragma once
#include "model.hpp"

#include <QWidget>

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace fdr {

class Review : public QWidget {
	Q_OBJECT

public:
	explicit Review(QWidget *parent = nullptr);
	void setSources(const Snapshot &s);
	int rowCount() const { return rows_; }
	QStringList groupTitles() const { return groups_; }
	// What the last move did ("" hides the line), and whether Undo is offered.
	void setConfirmation(const QString &text, bool canUndo);

signals:
	void moveRequested(const QString &uuid, const QPoint &globalPos);
	void keepRequested(const QString &uuid);
	void keepAllRequested();
	void undoRequested();
	void doneRequested();

private:
	QLabel *newTag_, *confirmation_, *empty_;
	QWidget *confirmBar_, *list_;
	QPushButton *undo_, *keepAll_;
	QVBoxLayout *listLayout_;
	int rows_ = 0;
	QString signature_;
	QStringList groups_;
};

} // namespace fdr
