#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "win_vmem.h"

#ifdef _DEBUG
#include <crtdbg.h>
#include <stdlib.h>
#include <stdio.h>

/* Every binary links this TU (the app and all tests): the CRT startup
 * section runs before main and routes the exit-time malloc leak dump to
 * stderr. Report only — nothing fails on leaks. BRED4_BREAK_ALLOC=<n>
 * int3's on allocation #n (run under a debugger to get its stack). */
/* Every binary links this TU (the app and all tests): the CRT startup
 * section runs before main and routes the exit-time malloc leak dump to
 * stderr. Report only — nothing fails on leaks. BRED4_BREAK_ALLOC=<n>
 * int3's on allocation #n (run under a debugger to get its stack). */
static void brd_crt_leak_report_init(void)
{
    _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF);
    _CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
    _CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
    WCHAR buf[16] = L"";
    if (GetEnvironmentVariableW(L"BRED4_BREAK_ALLOC", buf, 16) > 0)
        _CrtSetBreakAlloc((long)wcstoul(buf, NULL, 10));
}

#pragma section(".CRT$XCU", read)
__declspec(allocate(".CRT$XCU"))
static void (*const brd_crt_leak_report_p)(void) = brd_crt_leak_report_init;
#endif

/*
 * win_vmem.c — Win32 implementation of VMemOps for flo_pool.
 *
 * reserve  → VirtualAlloc(MEM_RESERVE | MEM_TOP_DOWN, PAGE_NOACCESS)
 * release  → VirtualFree(MEM_RELEASE)
 * commit   → VirtualAlloc(MEM_COMMIT, PAGE_READWRITE)
 * decommit → VirtualFree(MEM_DECOMMIT)
 *
 * MEM_TOP_DOWN: reserve from the top of the address space — reduces the
 * chance of conflict with the heap on 32-bit processes.
 *
 * When porting to another platform — write a similar file with the same
 * win_vmem_ops() signature (or e.g. posix_vmem_ops()).
 */

static void *w_reserve(size_t size)
{
    return VirtualAlloc(NULL, size,
                        MEM_RESERVE | MEM_TOP_DOWN,
                        PAGE_NOACCESS);
}

static void w_release(void *base, size_t size)
{
    (void)size;   /* VirtualFree(MEM_RELEASE) does not need size */
    VirtualFree(base, 0, MEM_RELEASE);
}

static bool w_commit(void *addr, size_t size)
{
    return VirtualAlloc(addr, size, MEM_COMMIT, PAGE_READWRITE) != NULL;
}

static void w_decommit(void *addr, size_t size)
{
    VirtualFree(addr, size, MEM_DECOMMIT);
}

static const VMemOps s_win_vmem = {
    .reserve  = w_reserve,
    .release  = w_release,
    .commit   = w_commit,
    .decommit = w_decommit,
};

const VMemOps *win_vmem_ops(void)
{
    return &s_win_vmem;
}
