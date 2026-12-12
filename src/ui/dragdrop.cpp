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
#include "dragdrop.hpp"

#include <QMimeData>

namespace fdr {

QMimeData *sourcesMimeData(const QStringList &uuids)
{
	auto *m = new QMimeData;
	m->setData(QString::fromLatin1(SOURCES_MIME), uuids.join(QLatin1Char('\n')).toUtf8());
	return m;
}

QStringList sourcesFromMime(const QMimeData *mime)
{
	if (!mime || !mime->hasFormat(QString::fromLatin1(SOURCES_MIME)))
		return {};
	return QString::fromUtf8(mime->data(QString::fromLatin1(SOURCES_MIME))).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

int autoScrollSpeed(int y, int h)
{
	if (y < AUTOSCROLL_ZONE)
		return -(2 + (AUTOSCROLL_ZONE - std::max(0, y)) * 2 / 3);
	if (y > h - AUTOSCROLL_ZONE)
		return 2 + (AUTOSCROLL_ZONE - std::max(0, h - y)) * 2 / 3;
	return 0;
}

} // namespace fdr
