#pragma once
#include "core/flo_pool.h"

/* Production VMemOps for the mac app: mmap/mprotect/madvise with the
 * Win32 mid-page alignment behavior (see mac_vmem.c). Tests keep their
 * own posix_vmem copy. */
const VMemOps *mac_vmem_ops(void);
