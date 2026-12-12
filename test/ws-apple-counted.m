// SPDX-License-Identifier: GPL-2.0-or-later
// Count only the transport's C allocations. An owner can safely stop receiving
// callbacks while its socket is still retained by a late NSURLSession completion.
#import <Foundation/Foundation.h>
#include <stdatomic.h>
#include <stdlib.h>

static atomic_int outstanding;
int test_outstanding_sockets(void)
{
	return atomic_load(&outstanding);
}

static void *counted_calloc(size_t count, size_t size)
{
	void *p = calloc(count, size);
	if (p)
		atomic_fetch_add(&outstanding, 1);
	return p;
}

static void counted_free(void *p)
{
	if (p)
		atomic_fetch_sub(&outstanding, 1);
	free(p);
}

#define calloc counted_calloc
#define free counted_free
#include "../src/ws-apple.m"
#undef free
#undef calloc
