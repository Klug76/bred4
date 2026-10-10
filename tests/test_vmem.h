#pragma once
#include "core/flo_pool.h"

/*
 * test_vmem.h — picks the VMemOps backend for the build platform.
 *
 *   Windows → win_vmem_ops()   (VirtualAlloc — matches the shipped product)
 *   else    → posix_vmem_ops() (mmap — lets the core tests actually run
 *                               natively on Linux)
 *
 * CMakeLists.txt links the matching .c into every test target.
 */

#ifdef _WIN32
#include "platform/win32/win_vmem.h"
static inline const VMemOps *test_vmem_ops(void) { return win_vmem_ops(); }
#else
#include "posix_vmem.h"
static inline const VMemOps *test_vmem_ops(void) { return posix_vmem_ops(); }
#endif
