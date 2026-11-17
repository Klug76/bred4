#ifndef BRED4_BRIDGING_CORE_UMBRELLA_H
#define BRED4_BRIDGING_CORE_UMBRELLA_H

#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_width.h"

/* tests/posix_vmem.c — mmap-backed VMemOps until the production mac_vmem lands */
const VMemOps *posix_vmem_ops(void);

#endif
