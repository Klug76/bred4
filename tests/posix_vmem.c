#define _DEFAULT_SOURCE   /* madvise/MADV_DONTNEED visibility on glibc */
#include <sys/mman.h>
#include <unistd.h>
#include <stdint.h>
#include <stdatomic.h>
#include "posix_vmem.h"

/*
 * Page-alignment note: unlike VirtualAlloc(MEM_COMMIT), which silently
 * rounds a mid-page address down to its containing page, mprotect()
 * requires an exactly page-aligned address and errors (EINVAL) otherwise.
 * flo_pool.c commits/decommits arbitrary sub-ranges of the reserved
 * region (e.g. a single FloHeader at a non-page-aligned offset), relying
 * on the Windows auto-alignment behavior. We reproduce that behavior
 * explicitly here by rounding the range out to whole pages before
 * calling mprotect/madvise.
 */

/* Pools are created from test threads too; a plain lazy static here is
 * a data race even though both threads would compute the same value. */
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

/* Round [addr, addr+size) out to whole-page boundaries. */
static void align_range(void *addr, size_t size, void **out_addr, size_t *out_size)
{
    size_t    ps      = page_size();
    uintptr_t a       = (uintptr_t)addr;
    uintptr_t aligned = a & ~(uintptr_t)(ps - 1);
    size_t    extra   = (size_t)(a - aligned);
    size_t    total   = size + extra;
    total = (total + ps - 1) & ~(ps - 1);   /* round up to page multiple */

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
    /* Anonymous pages are zero-filled by the kernel on first touch —
     * matches VirtualAlloc(MEM_COMMIT)'s zero-init guarantee. */
    return mprotect(a, s, PROT_READ | PROT_WRITE) == 0;
}

static void p_decommit(void *addr, size_t size)
{
    void  *a; size_t s;
    align_range(addr, size, &a, &s);
    madvise(a, s, MADV_DONTNEED);   /* return RAM to the OS       */
    mprotect(a, s, PROT_NONE);      /* re-arm the guard, VA stays */
}

static const VMemOps s_posix_vmem = {
    .reserve  = p_reserve,
    .release  = p_release,
    .commit   = p_commit,
    .decommit = p_decommit,
    .page_size = page_size,
};

const VMemOps *posix_vmem_ops(void)
{
    return &s_posix_vmem;
}
