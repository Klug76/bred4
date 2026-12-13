#pragma once
#include "core/flo_pool.h"

/*
 * posix_vmem.h — POSIX (mmap-based) implementation of VMemOps.
 *
 * TEST-ONLY. Shipped builds link the platform implementation: win_vmem.c
 * (VirtualAlloc), tty_vmem.c or mac_vmem.c (mmap). This file exists purely
 * so that flo_pool-dependent unit tests (gap buffer, undo history,
 * document editing) can actually EXECUTE on Linux during development, not
 * just cross-compile-check via mingw. Without this, the only way to verify
 * these tests pass would be running the mingw .exe under Wine (unavailable)
 * or on a real Windows machine.
 *
 * Semantics mirror win_vmem.c exactly:
 *   reserve  → mmap(PROT_NONE, MAP_ANONYMOUS)      == VirtualAlloc(MEM_RESERVE)
 *   release  → munmap                              == VirtualFree(MEM_RELEASE)
 *   commit   → mprotect(PROT_READ|PROT_WRITE)       == VirtualAlloc(MEM_COMMIT)
 *   decommit → madvise(MADV_DONTNEED) + PROT_NONE  == VirtualFree(MEM_DECOMMIT)
 *
 * Anonymous mmap pages are zero-filled by the kernel on first touch, so
 * commit's "guarantees zero-init" contract holds without an explicit
 * memset, exactly as VirtualAlloc(MEM_COMMIT) guarantees on Windows.
 */
const VMemOps *posix_vmem_ops(void);
