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
// How a meter moves: a peak (linear) shown on a −60…0 dB scale, rising at once and falling back
// smoothly (1 s from full to nothing: 0.06 of the scale per 60 ms poll, 60 dB/s).
#pragma once
#include <QString>
#include <algorithm>
#include <cmath>

namespace fdr {

inline constexpr int METER_INTERVAL_MS = 60; // ~16.7 Hz: never per audio callback
inline constexpr double METER_FLOOR_DB = -60.0;
inline constexpr double METER_FALL = 0.06; // of the scale per poll

inline double meterScale(float peak)
{
	if (!(peak > 0.0f))
		return 0.0;
	const double db = 20.0 * std::log10(double(peak));
	return std::clamp((db - METER_FLOOR_DB) / -METER_FLOOR_DB, 0.0, 1.0);
}
// The shown value after one poll.
inline double meterStep(double shown, float peak)
{
	return std::max(meterScale(peak), shown - METER_FALL);
}
// What a screen reader is told: coarse (6 dB steps), so it doesn't change 16 times a second.
inline QString meterWords(double shown)
{
	if (shown <= 0.0)
		return QStringLiteral("silent");
	const int db = int(std::lround(METER_FLOOR_DB * (1.0 - shown) / 6.0)) * 6;
	return QStringLiteral("about %1 dB").arg(db);
}
inline QString meterText(double shown)
{
	if (shown <= 0.0)
		return QStringLiteral("silent");
	return QStringLiteral("%1 dB").arg(int(std::lround(METER_FLOOR_DB * (1.0 - shown))));
}

} // namespace fdr
