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
// Dragging sources: what a drag carries, and how fast the lanes scroll when it nears an edge.
#pragma once
#include <QStringList>

class QMimeData;

namespace fdr {

inline constexpr const char *SOURCES_MIME = "application/x-faders-sources";
inline constexpr int AUTOSCROLL_ZONE = 32; // px from the top or bottom edge
inline constexpr int SPRING_OPEN_MS = 600; // a collapsed lane opens after this long under a drag

QMimeData *sourcesMimeData(const QStringList &uuids);
QStringList sourcesFromMime(const QMimeData *mime); // empty if it isn't a drag of sources
// Pixels per step for a drag at y in a view h tall: negative (up) near the top, positive (down)
// near the bottom, faster nearer the edge, 0 elsewhere.
int autoScrollSpeed(int y, int h);

} // namespace fdr
