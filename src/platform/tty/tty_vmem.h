#pragma once
#include "core/flo_pool.h"

/*
 * tty_vmem.h — production POSIX VMemOps for the TTY target.
 *
 * The test build keeps using tests/posix_vmem.c; this module carries the
 * same mmap/mprotect contract for the bred4_tty binary (T3). The pool
 * commits arbitrary sub-ranges, so every commit/decommit range is rounded
 * out to whole pages first — mprotect() rejects mid-page addresses the
 * way VirtualAlloc silently absorbs them.
 */

const VMemOps *tty_vmem_ops(void);
