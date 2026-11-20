#define _DEFAULT_SOURCE   /* madvise/MADV_DONTNEED visibility on glibc */
#include "tty_vmem.h"

#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>

static size_t page_size(void)
{
    static long sz = 0;
    if (sz == 0) sz = sysconf(_SC_PAGESIZE);
    return (size_t)sz;
}

/* Round [addr, addr+size) out to whole-page boundaries. */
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
    void  *a;
    size_t s;
    align_range(addr, size, &a, &s);
    /* Anonymous pages are zero-filled by the kernel on first touch —
     * matches VirtualAlloc(MEM_COMMIT)'s zero-init guarantee. */
    return mprotect(a, s, PROT_READ | PROT_WRITE) == 0;
}

static void p_decommit(void *addr, size_t size)
{
    void  *a;
    size_t s;
    align_range(addr, size, &a, &s);
    madvise(a, s, MADV_DONTNEED);   /* return RAM to the OS       */
    mprotect(a, s, PROT_NONE);      /* re-arm the guard, VA stays */
}

static const VMemOps s_tty_vmem = {
    .reserve  = p_reserve,
    .release  = p_release,
    .commit   = p_commit,
    .decommit = p_decommit,
};

const VMemOps *tty_vmem_ops(void)
{
    return &s_tty_vmem;
}
