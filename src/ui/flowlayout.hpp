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
// Lays chips out left to right, wrapping to the next line, like text.
#pragma once
#include <QLayout>
#include <QList>

namespace fdr {

class FlowLayout : public QLayout {
public:
	explicit FlowLayout(QWidget *parent = nullptr, int spacing = 6);
	~FlowLayout() override;

	void addItem(QLayoutItem *item) override;
	void insertWidget(int index, QWidget *w);
	int count() const override;
	QLayoutItem *itemAt(int index) const override;
	QLayoutItem *takeAt(int index) override;
	Qt::Orientations expandingDirections() const override;
	bool hasHeightForWidth() const override;
	int heightForWidth(int width) const override;
	QSize minimumSize() const override;
	QSize sizeHint() const override;
	void setGeometry(const QRect &rect) override;

private:
	int doLayout(const QRect &rect, bool testOnly) const;
	QList<QLayoutItem *> items_;
	int spacing_;
};

} // namespace fdr
