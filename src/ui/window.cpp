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

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace fdr {

// c-refined-1: an 880 px wide window holds the Sources palette (about 310 px) beside the lanes.
static constexpr int DESIGN_WIDTH = 880;
static constexpr int DESIGN_HEIGHT = 600;

QSize Window::designSize()
{
	return QSize(DESIGN_WIDTH, DESIGN_HEIGHT);
}

Window::Window(QWidget *parent) : QWidget(parent, Qt::Window)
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

	// The body: lanes and the Sources palette arrive with the next change (PR 4); until then this
	// window only proves Qt runs inside OBS, and the settings stay in the classic window.
	auto *body = new QWidget(this);
	auto *bodyLayout = new QVBoxLayout(body);
	bodyLayout->setContentsMargins(24, 24, 24, 24);
	bodyLayout->addStretch(1);
	auto *title = new QLabel(QStringLiteral("Faders"), body);
	QFont big = title->font();
	big.setPointSizeF(big.pointSizeF() * 1.4);
	big.setWeight(QFont::DemiBold);
	title->setFont(big);
	title->setAlignment(Qt::AlignHCenter);
	bodyLayout->addWidget(title);
	auto *text = new QLabel(QStringLiteral("Your faders and settings are in the settings window for now."), body);
	text->setAlignment(Qt::AlignHCenter);
	text->setWordWrap(true);
	bodyLayout->addWidget(text);
	auto *classic = new QPushButton(QStringLiteral("Open settings…"), body);
	classic->setAutoDefault(false);
	auto *classicRow = new QHBoxLayout;
	classicRow->addStretch(1);
	classicRow->addWidget(classic);
	classicRow->addStretch(1);
	bodyLayout->addSpacing(8);
	bodyLayout->addLayout(classicRow);
	bodyLayout->addStretch(2);
	root->addWidget(body, 1);
	connect(classic, &QPushButton::clicked, this, &Window::classicSettingsRequested);

	// The footer: Close, and nothing that could look like it undoes a change.
	auto *rule = new QFrame(this);
	rule->setFrameShape(QFrame::HLine);
	rule->setFrameShadow(QFrame::Sunken);
	root->addWidget(rule);
	auto *footer = new QHBoxLayout;
	footer->setContentsMargins(16, 10, 16, 12);
	footer->addStretch(1);
	close_ = new QPushButton(QStringLiteral("Close"), this);
	close_->setAutoDefault(false);
	footer->addWidget(close_);
	root->addLayout(footer);
	connect(close_, &QPushButton::clicked, this, &QWidget::close);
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
	return true;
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
