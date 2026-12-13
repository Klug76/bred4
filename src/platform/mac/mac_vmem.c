#define _DEFAULT_SOURCE   /* madvise/MADV_DONTNEED visibility */
#include <stdatomic.h>
#include <sys/mman.h>
#include <unistd.h>
#include <stdint.h>
#include "mac_vmem.h"

/*
 * flo_pool commits/decommits arbitrary sub-ranges of the reserved region
 * (e.g. a single FloHeader at a non-page-aligned offset) and relies on
 * VirtualAlloc's silent mid-page rounding; mprotect requires an exactly
 * page-aligned address, so ranges are rounded out to whole pages here.
 */

static _Atomic long g_page_size;

static size_t page_size(void)
{
    long sz = atomic_load_explicit(&g_page_size, memory_order_relaxed);
    if (sz <= 0) {
        sz = sysconf(_SC_PAGESIZE);
        if (sz <= 0) {
#if defined(__APPLE__) && defined(__aarch64__)
            sz = 16384;
#else
            sz = 4096;
#endif
        }
        atomic_store_explicit(&g_page_size, sz, memory_order_relaxed);
    }
    return (size_t)sz;
}

static void align_range(void *addr, size_t size, void **out_addr,
                        size_t *out_size)
{
    size_t    ps      = page_size();
    uintptr_t a       = (uintptr_t)addr;
    uintptr_t aligned = a & ~(uintptr_t)(ps - 1);
    size_t    extra   = (size_t)(a - aligned);
    size_t    total   = size + extra;
    total = (total + ps - 1) & ~(ps - 1);

    *out_addr = (void *)aligned;
    *out_size = total;
}

static void *p_reserve(size_t size)
{
    void *p = mmap(NULL, size, PROT_NONE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return (p == MAP_FAILED) ? NULL : p;
}

static void p_release(void *base, size_t size)
{
    munmap(base, size);
}

static bool p_commit(void *addr, size_t size)
{
    void  *a; size_t s;
    align_range(addr, size, &a, &s);
    return mprotect(a, s, PROT_READ | PROT_WRITE) == 0;
}

static void p_decommit(void *addr, size_t size)
{
    void  *a; size_t s;
    align_range(addr, size, &a, &s);
    madvise(a, s, MADV_DONTNEED);
    mprotect(a, s, PROT_NONE);
}

static const VMemOps s_mac_vmem = {
    .reserve  = p_reserve,
    .release  = p_release,
    .commit   = p_commit,
    .decommit = p_decommit,
    .page_size = page_size,
};

const VMemOps *mac_vmem_ops(void)
{
    return &s_mac_vmem;
}
