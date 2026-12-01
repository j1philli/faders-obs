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
// x64's divq, exactly what MSVC's intrinsic compiles to (so the quotient must fit in 64 bits, as in
// MSVC builds of OBS itself).
// Written out rather than as an __int128 division, which an unoptimized build would turn into a
// call to compiler-rt's __udivti3, a library the MSVC link doesn't have.
static inline unsigned __int64 _udiv128(unsigned __int64 high, unsigned __int64 low, unsigned __int64 div, unsigned __int64 *rem)
{
	unsigned __int64 q, r;
	__asm__("divq %4" : "=a"(q), "=d"(r) : "a"(low), "d"(high), "r"(div));
	*rem = r;
	return q;
}
#endif
#endif
