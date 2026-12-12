/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

// Unique per-process config directories for the headless hosts.
#ifdef _WIN32
#include <process.h>
static inline int test_process_id(void) { return _getpid(); }
#else
#include <unistd.h>
static inline int test_process_id(void) { return (int)getpid(); }
#endif
