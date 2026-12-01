/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Force-included in clang-cl builds (cmake/clang-cl-xwin.cmake): libobs's util/util_uint64.h
// calls MSVC's _udiv128 intrinsic, which clang-cl doesn't have. A real MSVC build never sees this.
#pragma once
#if defined(__clang__) && defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>
#if !__has_builtin(_udiv128)
static inline unsigned __int64 _udiv128(unsigned __int64 high, unsigned __int64 low, unsigned __int64 div, unsigned __int64 *rem)
{
	unsigned __int128 n = ((unsigned __int128)high << 64) | low;
	*rem = (unsigned __int64)(n % div);
	return (unsigned __int64)(n / div);
}
#endif
#endif
