#pragma once
#include "core/flo_pool.h"

/*
 * win_vmem.h — Win32 implementation of VMemOps.
 *
 * Uses VirtualAlloc / VirtualFree directly (current process).
 * Pass win_vmem_ops() to flo_pool_create():
 *
 *   FloPool *pool = flo_pool_create(64, win_vmem_ops());
 */

#ifdef __cplusplus
extern "C" {
#endif

const VMemOps *win_vmem_ops(void);

#ifdef __cplusplus
}
#endif
