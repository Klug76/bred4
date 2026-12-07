#include "flo_pool.h"
#include "brd_oom.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>

/*
 * flo_pool.c — relocatable memory pool implementation.
 *
 * Ported from C++ (amemory.cpp / amemory.h, 2005).
 * No platform headers — only VMemOps vtable.
 *
 * Pool exhaustion is FATAL: after the brd_oom_report hook (app log) the
 * process aborts in every configuration. An exhausted pool cannot serve
 * an allocation, and half of the codebase relies on flo_realloc/flo_alloc
 * never failing — silent continuation would corrupt memory.
 */

/* ══════════════════════════════════════════════════════════════════════
 * Constants
 * ══════════════════════════════════════════════════════════════════════ */

/* Every block starts on a FloHeader: the grid must satisfy the header's
 * own alignment (it holds size_t and pointers), not just 4 bytes. */
#define FLO_GRANULARITY       ((size_t)_Alignof(FloHeader))
/* A flo page is the commit/decommit unit AND the guard-page unit, so it must
 * equal the OS page size: on a larger OS page a sub-page decommit would free
 * a page shared with live data, and a 4 KiB guard would sit in the same OS
 * page as the following area. Apple Silicon (macOS arm64) uses 16 KiB pages;
 * x86 hosts use 4 KiB. */
#if defined(__APPLE__) && defined(__aarch64__)
#define FLO_PAGE_SIZE         16384u
#else
#define FLO_PAGE_SIZE         4096u
#endif

/* Number of void* slots per static-area page */
#define FLO_PP_PAGE_SIZE      ((int)(FLO_PAGE_SIZE / sizeof(void *)))

/* Minimum solid free tail after current_header.
 * During defragmentation, try to free at least this much. */
#define FLO_MIN_SOLID         (16u * FLO_PAGE_SIZE)

/* Maximum static area pages. One page = FLO_PP_PAGE_SIZE slots, so the
 * cap is the hard limit on SIMULTANEOUS live allocations. 16384 pages =
 * 64 MB of VA at 4 KiB pages (256 MB at 16 KiB), committed page-by-page
 * as slots fill; that covers per-line gap buffers + undo payloads on
 * multi-million-line documents. The prototype shipped 128 (65k slots),
 * which mass edits (replace-all) on large files could exhaust. */
#define FLO_MAX_STATIC_CAP    16384

#define FLO_MAGIC             0xbeafc0c0u

/* ══════════════════════════════════════════════════════════════════════
 * Helper macros
 * ══════════════════════════════════════════════════════════════════════ */

/* Round x up to a multiple of align (align must be a power of two) */
#define FLO_ROUND2(x, align) \
    (((size_t)(x) + (size_t)(align) - 1u) & ~((size_t)(align) - 1u))

#if FLO_DEBUG_MODE > 0
#  define FLO_VERIFY(expr) \
    do { if (!(expr)) { \
        fprintf(stderr, "FloPool assert: %s  (%s:%d)\n", #expr, __FILE__, __LINE__); \
        abort(); \
    }} while(0)
#else
#  define FLO_VERIFY(expr) ((void)(expr))
#endif

#define CHECK_MAGIC(h) \
    FLO_VERIFY(FLO_MAGIC == (h)->magic && FLO_MAGIC == (h)->magic2)

/* ══════════════════════════════════════════════════════════════════════
 * FloHeader — internal header before each data block
 * ══════════════════════════════════════════════════════════════════════ */

typedef struct FloHeader {
    unsigned    magic;        /* = FLO_MAGIC */
    size_t      prev_offset;  /* bytes to previous FloHeader */
    void      **back_ptr;     /* → slot in static area storing *this+1 */
    size_t      block_size;   /* total block size (used + reserved) */
    size_t      data_size;    /* size requested by user */
    unsigned    magic2;       /* = FLO_MAGIC */
} FloHeader;

/* FloHeader size must be a multiple of FLO_GRANULARITY */
_Static_assert(sizeof(FloHeader) % FLO_GRANULARITY == 0,
    "FloHeader size must be a multiple of FLO_GRANULARITY");

/* ══════════════════════════════════════════════════════════════════════
 * FloPool — pool state (opaque externally)
 * ══════════════════════════════════════════════════════════════════════ */

struct FloPool {
    const VMemOps *vmem;

    /* Virtual address space */
    char      *virt_mem;          /* base of entire reserved range */
    size_t     max_flo_pages;     /* max flo area pages */
    size_t     max_static_pages;  /* max static area pages */
    size_t     static_size;       /* = max_static_pages * FLO_PAGE_SIZE */

    /* Static area: array of void* slots */
    int        current_pp;              /* index for next search */
    int        static_page_count;       /* how many pages already committed */
    void     **pp_array;                /* entry into static area (in virt_mem) */
    int       *avail_in_static_page;    /* malloc: [max_static_pages], free slot count */

    /* Flo area */
    size_t     total_avail_size;  /* total free bytes */
    size_t     left_avail_size;   /* free to the left of current_header */
    size_t     right_avail_size;  /* free to the right */

    FloHeader *first_header;      /* first sentinel (data_size=0) */
    FloHeader *current_header;    /* left/right boundary */
    FloHeader *last_header;       /* last sentinel (block_size=0) */

    size_t     reserve_in_header; /* reserve for next allocation */

    /* Statistics */
    int64_t    allocs_in_whole;
    int64_t    alloc_sum;
    int64_t    reallocs_in_whole;
    int64_t    movreallocs_count;
    int64_t    defragments_in_whole;
    int64_t    defragment_moves;
    int64_t    realloc_moves;
};

/* ══════════════════════════════════════════════════════════════════════
 * FloHeader — inline helpers (replacing C++ methods)
 * ══════════════════════════════════════════════════════════════════════ */

/* Used size: header + data, rounded up */
static inline size_t fhdr_used_size(const FloHeader *h)
{
    return FLO_ROUND2(h->data_size + sizeof(FloHeader), FLO_GRANULARITY);
}

/* Available tail inside the block (room for growth) */
static inline size_t fhdr_avail_size(const FloHeader *h)
{
    return h->block_size - FLO_ROUND2(h->data_size + sizeof(FloHeader), FLO_GRANULARITY);
}

static inline FloHeader *fhdr_prev(const FloHeader *h)
{
    return (FloHeader *)((char *)h - h->prev_offset);
}

static inline void fhdr_set_prev(FloHeader *h, const FloHeader *prev)
{
    h->prev_offset = (size_t)((char *)h - (const char *)prev);
}

static inline FloHeader *fhdr_next(const FloHeader *h)
{
    return (FloHeader *)((char *)h + h->block_size);
}

/* ══════════════════════════════════════════════════════════════════════
 * Static area: slot management
 * ══════════════════════════════════════════════════════════════════════ */

/* Commit one more static area page */
static void pool_grow_static(FloPool *pool)
{
    if ((size_t)pool->static_page_count >= pool->max_static_pages) {
        brd_oom_report("flo", "static_slots", 0, "static area full");
        abort();
    }

    void *page = (char *)pool->pp_array
               + (size_t)pool->static_page_count * FLO_PAGE_SIZE;
    if (!pool->vmem->commit(page, FLO_PAGE_SIZE)) {
        brd_oom_report("flo", "commit_static_page", FLO_PAGE_SIZE, NULL);
        abort();
    }

    pool->avail_in_static_page[pool->static_page_count] = FLO_PP_PAGE_SIZE;
    ++pool->static_page_count;
}

/* Find a free slot, write flo_ptr into it, return the slot address */
static void **pool_alloc_slot(FloPool *pool, void *flo_ptr)
{
    int n_page = pool->current_pp / FLO_PP_PAGE_SIZE;

    /* Fast path: current slot is free */
    if (!pool->pp_array[pool->current_pp]) {
        --pool->avail_in_static_page[n_page];
        void **ret = &pool->pp_array[pool->current_pp];
        *ret = flo_ptr;
        if (++pool->current_pp >= pool->static_page_count * FLO_PP_PAGE_SIZE)
            pool->current_pp = 0;
        return ret;
    }

    /* Slow path: scan pages */
    for (int start_page = n_page;;) {
        if (!pool->avail_in_static_page[n_page]) {
            if (++n_page >= pool->static_page_count) n_page = 0;
            if (n_page == start_page) {
                pool_grow_static(pool);
                n_page = pool->static_page_count - 1;
                pool->current_pp = n_page * FLO_PP_PAGE_SIZE;
            } else {
                pool->current_pp = n_page * FLO_PP_PAGE_SIZE;
                continue;
            }
        }
        for (;;) {
            if (!pool->pp_array[pool->current_pp]) {
                --pool->avail_in_static_page[n_page];
                void **ret = &pool->pp_array[pool->current_pp];
                *ret = flo_ptr;
                if (++pool->current_pp >= pool->static_page_count * FLO_PP_PAGE_SIZE)
                    pool->current_pp = 0;
                return ret;
            }
            if (++pool->current_pp % FLO_PP_PAGE_SIZE == 0) {
                if (++n_page >= pool->static_page_count) n_page = 0;
                pool->current_pp = n_page * FLO_PP_PAGE_SIZE;
                break;
            }
        }
    }
}

/* Free a slot */
static void pool_free_slot(FloPool *pool, void **slot)
{
    FLO_VERIFY(slot && *slot);
    *slot = NULL;

    int pos = (int)(slot - pool->pp_array);
    int next = pos + 1;
    if (next >= pool->static_page_count * FLO_PP_PAGE_SIZE) next = 0;
    if (pool->current_pp == next) pool->current_pp = pos;

    int n_page = pos / FLO_PP_PAGE_SIZE;
    FLO_VERIFY(n_page >= 0 && n_page < pool->static_page_count);
    ++pool->avail_in_static_page[n_page];
}

/* ══════════════════════════════════════════════════════════════════════
 * Page commit/decommit for the flo area
 * ══════════════════════════════════════════════════════════════════════ */

/* Compute the page range [p1, p2) that needs to be touched.
 * The range is bounded below by the end of prev_used and above by next_block. */
static void pool_page_range(const FloPool *pool,
                             const void *prev_used, const void *from,
                             size_t cb, const void *next_block,
                             int *p1_out, int *p2_out)
{
    const char *base = (const char *)pool->first_header;

    /* Lower bound: first fully free page after prev_used */
    char *apu = (char *)FLO_ROUND2((size_t)prev_used, FLO_PAGE_SIZE);
    int p0 = (int)((apu - base) / (int)FLO_PAGE_SIZE);
    int p1 = (int)(((const char *)from - base) / (int)FLO_PAGE_SIZE);
    if (p1 < p0) p1 = p0;

    /* Upper bound: last page still touched by [from, from+cb) */
    char *ato = (char *)FLO_ROUND2((size_t)from + cb, FLO_PAGE_SIZE);
    int p2 = (int)((ato - base) / (int)FLO_PAGE_SIZE);
    int p3 = (int)(((const char *)next_block - base) / (int)FLO_PAGE_SIZE);
    if (p2 > p3) p2 = p3;

    *p1_out = p1;
    *p2_out = p2;
}

static void pool_commit_pages(FloPool *pool,
                               const void *prev_used, const void *from,
                               size_t cb, const void *next_block)
{
    if ((const char *)prev_used + FLO_PAGE_SIZE > (const char *)next_block) return;
    int p1, p2;
    pool_page_range(pool, prev_used, from, cb, next_block, &p1, &p2);
    if (p1 < p2) {
        char *addr = (char *)pool->first_header + (size_t)p1 * FLO_PAGE_SIZE;
        size_t cc  = (size_t)(p2 - p1) * FLO_PAGE_SIZE;
        if (!pool->vmem->commit(addr, cc)) {
            brd_oom_report("flo", "commit_flo_pages", cc, NULL);
            abort();
        }
    }
}

static void pool_decommit_pages(FloPool *pool,
                                 const void *prev_used, const void *from,
                                 size_t cb, const void *next_block)
{
    if ((const char *)prev_used + FLO_PAGE_SIZE > (const char *)next_block) return;
    int p1, p2;
    pool_page_range(pool, prev_used, from, cb, next_block, &p1, &p2);
    if (p1 < p2) {
        char *addr = (char *)pool->first_header + (size_t)p1 * FLO_PAGE_SIZE;
        pool->vmem->decommit(addr, (size_t)(p2 - p1) * FLO_PAGE_SIZE);
    }
}

/* ══════════════════════════════════════════════════════════════════════
 * Defragmentation (declared forward for DEBUG_MODE 2 self_test)
 * ══════════════════════════════════════════════════════════════════════ */

void flo_self_test(FloPool *pool, bool detailed);   /* defined below */

/*
 * pool_defragment — compact the chain of blocks after current_header so
 * that a free tail >= solid_size bytes is formed.
 *
 * Mechanism (key porting detail):
 *   Before the physical memmove, update *back_ptr of each moved block to
 *   the new address. This works because back_ptr points into the static
 *   area, which never moves.
 *
 * next_inout / avail_size_inout — updated in-place.
 */
static void pool_defragment(FloPool *pool,
                             FloHeader **next_inout,
                             size_t *avail_size_inout,
                             size_t solid_size)
{
#if FLO_DEBUG_MODE > 1
    flo_self_test(pool, false);
#endif

    ++pool->defragments_in_whole;
    pool->reserve_in_header = 0;

    FloHeader *next       = *next_inout;
    size_t     avail_size = *avail_size_inout;

    /* Skip blocks without a free tail until we find one with a tail */
    while (!avail_size) {
        pool->current_header = next;
        next       = fhdr_next(next);
        avail_size = fhdr_avail_size(pool->current_header);
    }

    int64_t moved_bytes = 0;

    while (solid_size > avail_size) {
        /* Trim current_header to the minimum */
        pool->current_header->block_size = fhdr_used_size(pool->current_header);

        /* Chain destination */
        FloHeader *head = fhdr_next(pool->current_header);

        /* Fix prev_offset of the first block in the chain */
        next->prev_offset = (size_t)((char *)head - (char *)pool->current_header);

        /* Collect a tightly-packed chain of blocks */
        FloHeader *chain           = next;
        size_t     chain_used_size = fhdr_used_size(next);

        for (;;) {
            /* Update back_ptr early: new address = current - avail_size */
            *(next->back_ptr) = (char *)(next + 1) - avail_size;

            if (fhdr_avail_size(next) != 0)
                break;   /* end of tight chain */

            next = fhdr_next(next);
            chain_used_size += fhdr_used_size(next);
        }

        FloHeader *next_next = fhdr_next(next);

        /* Last block in the chain absorbs the gap */
        next->block_size += avail_size;

        /* Commit destination pages and move */
        size_t move_now = avail_size < chain_used_size ? avail_size : chain_used_size;
        pool_commit_pages(pool, head, head, move_now, chain);
        memmove(head, chain, chain_used_size);
        moved_bytes += (int64_t)chain_used_size;

        pool->current_header = (FloHeader *)((char *)next - avail_size);
        next       = next_next;
        avail_size = fhdr_avail_size(pool->current_header);
    }

    fhdr_set_prev(next, pool->current_header);
    pool->defragment_moves += moved_bytes;

    *next_inout       = next;
    *avail_size_inout = avail_size;

#if FLO_DEBUG_MODE > 1
    flo_self_test(pool, false);
#endif
}

/* ══════════════════════════════════════════════════════════════════════
 * Create / delete a flo header (internal)
 * ══════════════════════════════════════════════════════════════════════ */

static FloHeader *pool_make_flo_header(FloPool *pool,
                                        size_t size,
                                        size_t new_used_size,
                                        size_t reserved)
{
    if (new_used_size > pool->total_avail_size) {
        char detail[96];
        snprintf(detail, sizeof detail, " — pool avail %zu (left %zu, right %zu)",
                 pool->total_avail_size, pool->left_avail_size,
                 pool->right_avail_size);
        brd_oom_report("flo", "make_flo_header", new_used_size, detail);
        fprintf(stderr, "FloPool: OOM — requested %zu, available %zu\n",
                new_used_size, pool->total_avail_size);
        flo_report(pool, false);
        abort();
    }

    size_t solid_size = new_used_size > FLO_MIN_SOLID ? new_used_size : FLO_MIN_SOLID;

    /* If there is not enough space on the right, reset current_header to the beginning */
    if (pool->right_avail_size < new_used_size ||
        (pool->right_avail_size < solid_size &&
         pool->left_avail_size  >= FLO_MIN_SOLID))
    {
        pool->left_avail_size  = 0;
        pool->right_avail_size = pool->total_avail_size;
        pool->current_header   = pool->first_header;
    }

    size_t     avail_size = fhdr_avail_size(pool->current_header);
    FloHeader *next       = fhdr_next(pool->current_header);

    if (solid_size > pool->right_avail_size)
        solid_size = pool->right_avail_size;

    if (solid_size > avail_size)
        pool_defragment(pool, &next, &avail_size, solid_size);

    /* Deduct from available */
    pool->total_avail_size -= new_used_size;
    pool->right_avail_size -= new_used_size;

    size_t cur_used = fhdr_used_size(pool->current_header);

    /* Keep a reserve in current_header if it fits */
    if (pool->reserve_in_header &&
        avail_size >= pool->reserve_in_header + new_used_size)
    {
        pool->current_header->block_size = pool->reserve_in_header + cur_used;
        pool->left_avail_size  += pool->reserve_in_header;
        pool->right_avail_size -= pool->reserve_in_header;
        avail_size             -= pool->reserve_in_header;
    } else {
        pool->current_header->block_size = cur_used;
    }

    FloHeader *new_hdr = fhdr_next(pool->current_header);

    pool_commit_pages(pool,
                      (char *)pool->current_header + cur_used,
                      new_hdr, new_used_size, next);

    fhdr_set_prev(new_hdr, pool->current_header);
    pool->current_header = new_hdr;

    /* Reserve for the next allocation */
    pool->reserve_in_header = (reserved > size)
        ? FLO_ROUND2(reserved - size, FLO_GRANULARITY) : 0;

    fhdr_set_prev(next, new_hdr);

    new_hdr->block_size = avail_size;
    new_hdr->magic      = FLO_MAGIC;
    new_hdr->magic2     = FLO_MAGIC;
    new_hdr->data_size  = size;

    return new_hdr;
}

static void pool_free_flo_header(FloPool *pool, FloHeader *hdr)
{
    FloHeader *prev  = fhdr_prev(hdr);
    size_t     trash = fhdr_used_size(hdr);

    pool->total_avail_size += trash;

    if (hdr < pool->current_header) {
        pool->left_avail_size += trash;
    } else if (hdr == pool->current_header) {
        size_t prev_avail       = fhdr_avail_size(prev);
        pool->left_avail_size  -= prev_avail;
        pool->right_avail_size += prev_avail + trash;
        pool->current_header    = prev;
        pool->reserve_in_header = (prev == pool->first_header) ? 0 : prev_avail;
    } else {
        pool->right_avail_size += trash;
    }

    prev->block_size += hdr->block_size;

    FloHeader *next = fhdr_next(hdr);
    fhdr_set_prev(next, prev);

#if FLO_DEBUG_MODE > 0
    memset(hdr, 0xfe, trash);   /* poison freed memory */
#endif

    if (pool->current_header != prev)
        pool_decommit_pages(pool,
                            (char *)prev + fhdr_used_size(prev),
                            hdr, trash, next);
}

/* ══════════════════════════════════════════════════════════════════════
 * Realloc — common implementation
 * ══════════════════════════════════════════════════════════════════════ */

static void pool_realloc_down(FloPool *pool, FloHeader *hdr, size_t size)
{
    size_t old_used = fhdr_used_size(hdr);
    hdr->data_size  = size;
    size_t new_used = fhdr_used_size(hdr);
    size_t trash    = old_used - new_used;

    if (trash) {
        pool->total_avail_size += trash;
        if (hdr < pool->current_header) pool->left_avail_size  += trash;
        else                            pool->right_avail_size += trash;

        char *ptr = (char *)hdr + new_used;
        pool_decommit_pages(pool, ptr, ptr, trash, fhdr_next(hdr));
    }
}

static void pool_realloc_up_inplace(FloPool *pool, FloHeader *hdr,
                                     size_t size, size_t add_used, bool zero)
{
    pool->total_avail_size -= add_used;
    if (hdr < pool->current_header) pool->left_avail_size  -= add_used;
    else                            pool->right_avail_size -= add_used;

    size_t old_data  = hdr->data_size;
    hdr->data_size   = size;
    size_t add_data  = size - old_data;
    char  *tail      = (char *)(hdr + 1) + old_data;
    pool_commit_pages(pool, tail, tail, add_data, fhdr_next(hdr));
    if (zero) memset(tail, 0, add_data);
}

static void pool_realloc_impl(FloPool *pool, void *ptr,
                               size_t size, size_t reserved, bool zero)
{
    ++pool->reallocs_in_whole;

    FloHeader *hdr = (FloHeader *)ptr - 1;
#if FLO_DEBUG_MODE > 0
    CHECK_MAGIC(pool->current_header);
    CHECK_MAGIC(hdr);
#endif

    if (size == hdr->data_size) return;

    if (size < hdr->data_size) {
        pool_realloc_down(pool, hdr, size);
        return;
    }

    /* Growing */
    size_t new_used = FLO_ROUND2(size + sizeof(FloHeader), FLO_GRANULARITY);
    size_t add_used = new_used - fhdr_used_size(hdr);

    if (new_used <= hdr->block_size) {
        pool_realloc_up_inplace(pool, hdr, size, add_used, zero);
        return;
    }

    /* Need to move.
     * Save back_ptr BEFORE calling make_flo_header: it may trigger
     * defragmentation, which moves the current block and updates *back_ptr.
     * After that we get the actual old_header via *back_ptr. */
    void  **back_ptr     = hdr->back_ptr;
    size_t  old_data_sz  = hdr->data_size;

    FloHeader *new_hdr = pool_make_flo_header(pool, size, new_used, reserved);

    /* back_ptr may have been updated by defragmentation — get the actual old_header */
    FloHeader *old_hdr = (FloHeader *)(*back_ptr) - 1;

    void *new_data = new_hdr + 1;
    memcpy(new_data, old_hdr + 1, old_data_sz);
    if (zero) memset((char *)new_data + old_data_sz, 0, size - old_data_sz);

    pool->realloc_moves += (int64_t)old_data_sz;
    ++pool->movreallocs_count;

    pool_free_flo_header(pool, old_hdr);

    new_hdr->back_ptr = back_ptr;
    *back_ptr = new_data;
}

/* ══════════════════════════════════════════════════════════════════════
 * Public API
 * ══════════════════════════════════════════════════════════════════════ */

FloPool *flo_pool_create(size_t max_flo_mb, const VMemOps *vmem)
{
    /* Compute layout */
    size_t max_flo_pages = (max_flo_mb * 1024u * 1024u) / FLO_PAGE_SIZE;

    size_t max_allocs_theor = (max_flo_pages * FLO_PAGE_SIZE) / sizeof(FloHeader);
    size_t static_needed    = FLO_ROUND2(max_allocs_theor, (size_t)FLO_PP_PAGE_SIZE)
                              / (size_t)FLO_PP_PAGE_SIZE;
    size_t max_static_pages = static_needed < FLO_MAX_STATIC_CAP
                              ? static_needed : FLO_MAX_STATIC_CAP;
    size_t static_size      = max_static_pages * FLO_PAGE_SIZE;

    /* [guard][static][guard][flo][guard] */
    size_t total_reserve = FLO_PAGE_SIZE
                         + static_size
                         + FLO_PAGE_SIZE
                         + max_flo_pages * FLO_PAGE_SIZE
                         + FLO_PAGE_SIZE;

    char *virt_mem = (char *)vmem->reserve(total_reserve);
    if (!virt_mem) return NULL;

    FloPool *pool = (FloPool *)calloc(1, sizeof(FloPool));
    if (!pool) { vmem->release(virt_mem, total_reserve); return NULL; }

    pool->avail_in_static_page = (int *)calloc(max_static_pages, sizeof(int));
    if (!pool->avail_in_static_page) {
        free(pool);
        vmem->release(virt_mem, total_reserve);
        return NULL;
    }

    pool->vmem             = vmem;
    pool->virt_mem         = virt_mem;
    pool->max_flo_pages    = max_flo_pages;
    pool->max_static_pages = max_static_pages;
    pool->static_size      = static_size;

    /* pp_array right after the first guard page */
    pool->pp_array = (void **)(virt_mem + FLO_PAGE_SIZE);

    /* flo area starts after [guard][static][guard] */
    size_t flo_offset   = FLO_PAGE_SIZE + static_size + FLO_PAGE_SIZE;
    size_t max_blk_size = max_flo_pages * FLO_PAGE_SIZE - sizeof(FloHeader);

    pool->first_header   = (FloHeader *)(virt_mem + flo_offset);
    pool->current_header = pool->first_header;
    pool->last_header    = (FloHeader *)(virt_mem + flo_offset + max_blk_size);

    /* Commit the two sentinel headers */
    bool ok1 = vmem->commit(pool->first_header, sizeof(FloHeader));
    bool ok2 = ok1 && vmem->commit(pool->last_header, sizeof(FloHeader));
    if (!ok2) {
        brd_oom_report("flo", "create_commit", 2 * sizeof(FloHeader), NULL);
        vmem->release(virt_mem, total_reserve);
        free(pool->avail_in_static_page);
        free(pool);
        return NULL;
    }

    /* first_header: dummy block covering the entire flo area */
    pool->first_header->magic      = FLO_MAGIC;
    pool->first_header->magic2     = FLO_MAGIC;
    pool->first_header->block_size = max_blk_size;
    pool->first_header->prev_offset = 0;
    pool->first_header->data_size   = 0;
    pool->first_header->back_ptr    = NULL;

    /* last_header: end sentinel */
    pool->last_header->magic       = FLO_MAGIC;
    pool->last_header->magic2      = FLO_MAGIC;
    pool->last_header->block_size  = 0;
    pool->last_header->data_size   = 0;
    pool->last_header->back_ptr    = NULL;
    fhdr_set_prev(pool->last_header, pool->first_header);

    pool->total_avail_size =
    pool->right_avail_size = fhdr_avail_size(pool->first_header);

    /* Commit the first static area page */
    pool_grow_static(pool);

    return pool;
}

void flo_pool_destroy(FloPool *pool)
{
    if (!pool) return;

    size_t total = FLO_PAGE_SIZE
                 + pool->static_size
                 + FLO_PAGE_SIZE
                 + pool->max_flo_pages * FLO_PAGE_SIZE
                 + FLO_PAGE_SIZE;

    pool->vmem->release(pool->virt_mem, total);
    free(pool->avail_in_static_page);
    free(pool);
}

void **flo_alloc(FloPool *pool, size_t size, size_t reserved)
{
    pool->alloc_sum += (int64_t)size;
    ++pool->allocs_in_whole;

    size_t new_used = FLO_ROUND2(size + sizeof(FloHeader), FLO_GRANULARITY);
    FloHeader *hdr  = pool_make_flo_header(pool, size, new_used, reserved);

    void **slot = pool_alloc_slot(pool, hdr + 1);
    hdr->back_ptr = slot;
    return slot;
}

void **flo_alloc_static(FloPool *pool)
{
    return pool_alloc_slot(pool, NULL);
}

void flo_alloc_dynamic(FloPool *pool, void **back_ptr, size_t size, size_t reserved)
{
    pool->alloc_sum += (int64_t)size;
    ++pool->allocs_in_whole;

    size_t new_used = FLO_ROUND2(size + sizeof(FloHeader), FLO_GRANULARITY);
    FloHeader *hdr  = pool_make_flo_header(pool, size, new_used, reserved);

    hdr->back_ptr = back_ptr;
    *back_ptr     = hdr + 1;
}

void flo_free(FloPool *pool, void *ptr)
{
    FloHeader *hdr = (FloHeader *)ptr - 1;
#if FLO_DEBUG_MODE > 0
    CHECK_MAGIC(pool->current_header);
    CHECK_MAGIC(hdr);
#endif
    pool_free_slot(pool, hdr->back_ptr);
    pool_free_flo_header(pool, hdr);
}

void flo_realloc(FloPool *pool, void *ptr, size_t size, size_t reserved)
{
    pool_realloc_impl(pool, ptr, size, reserved, false);
}

void flo_recalloc(FloPool *pool, void *ptr, size_t size, size_t reserved)
{
    pool_realloc_impl(pool, ptr, size, reserved, true);
}

size_t flo_avail(FloPool *pool)
{
    return pool->total_avail_size;
}

void flo_squeeze(FloPool *pool)
{
    /* If there is fragmentation on the left, defragment everything first */
    if (pool->total_avail_size > fhdr_avail_size(pool->current_header)) {
        pool->left_avail_size  = 0;
        pool->right_avail_size = pool->total_avail_size;
        pool->current_header   = pool->first_header;

        size_t     avail = fhdr_avail_size(pool->first_header);
        FloHeader *next  = fhdr_next(pool->first_header);
        pool_defragment(pool, &next, &avail, pool->total_avail_size);
    }

    /* Decommit the free tail (leave one page as a buffer) */
    size_t avail = fhdr_avail_size(pool->current_header);
    if (avail > FLO_PAGE_SIZE) {
        char *start = (char *)pool->current_header + fhdr_used_size(pool->current_header);
        pool_decommit_pages(pool, start, start + FLO_PAGE_SIZE,
                            avail - FLO_PAGE_SIZE, pool->last_header);
    }
}

void flo_check_magic(void *ptr)
{
    FloHeader *hdr = (FloHeader *)ptr - 1;
    CHECK_MAGIC(hdr);
}

bool flo_is_ptr_in_area(FloPool *pool, const void *ptr)
{
    return (const char *)pool->first_header + sizeof(FloHeader) <= (const char *)ptr
        && (const char *)ptr < (const char *)pool->last_header;
}

/* ══════════════════════════════════════════════════════════════════════
 * Self-test
 * ══════════════════════════════════════════════════════════════════════ */

void flo_self_test(FloPool *pool, bool detailed)
{
    CHECK_MAGIC(pool->current_header);
    FLO_VERIFY(0 == pool->first_header->prev_offset);
    FLO_VERIFY(0 == pool->first_header->data_size);

    size_t total_avail = 0;
    size_t left_avail  = 0;
    size_t total_block = 0;

    FloHeader *hdr = pool->first_header;
    while (hdr <= pool->last_header) {
        CHECK_MAGIC(hdr);
        FLO_VERIFY(FLO_ROUND2((size_t)hdr, FLO_GRANULARITY) == (size_t)hdr);

        if (hdr == pool->last_header) {
            FLO_VERIFY(0 == hdr->block_size);
            FLO_VERIFY(0 == hdr->data_size);
            FLO_VERIFY(0 != hdr->prev_offset);
            break;
        }

        FLO_VERIFY(hdr->block_size > 0);
        if (hdr != pool->first_header)
            FLO_VERIFY(*hdr->back_ptr == (void *)(hdr + 1));

        size_t a = fhdr_avail_size(hdr);
        total_avail += a;
        total_block += hdr->block_size;

        if (hdr < pool->current_header) left_avail += a;

        if (detailed)
            fprintf(stderr, "  [%p]  block=%zu  data=%zu  avail=%zu\n",
                    (void *)hdr, hdr->block_size, hdr->data_size, a);

        FloHeader *n = fhdr_next(hdr);
        FLO_VERIFY(fhdr_prev(n) == hdr);
        hdr = n;
    }

    size_t max_block = pool->max_flo_pages * FLO_PAGE_SIZE - sizeof(FloHeader);
    FLO_VERIFY(total_block  == max_block);
    FLO_VERIFY(total_avail  == pool->total_avail_size);
    FLO_VERIFY(left_avail   == pool->left_avail_size);
    FLO_VERIFY(pool->right_avail_size == pool->total_avail_size - pool->left_avail_size);
}

/* ══════════════════════════════════════════════════════════════════════
 * Report
 * ══════════════════════════════════════════════════════════════════════ */

void flo_live_state(const FloPool *pool, size_t *live_blocks, size_t *live_bytes)
{
    size_t blocks = 0, bytes = 0;
    if (pool)
        for (int i = 0; i < pool->static_page_count * FLO_PP_PAGE_SIZE; ++i)
            if (pool->pp_array[i]) {
                blocks++;
                bytes += fhdr_used_size((FloHeader *)pool->pp_array[i] - 1);
            }
    if (live_blocks) *live_blocks = blocks;
    if (live_bytes)  *live_bytes  = bytes;
}

void flo_report(FloPool *pool, bool detailed)
{
#if FLO_DEBUG_MODE > 0
    flo_self_test(pool, detailed);
#else
    (void)detailed;
#endif

    size_t live = 0, used_size = 0;
    flo_live_state(pool, &live, &used_size);

    size_t flo_size = pool->max_flo_pages * FLO_PAGE_SIZE - 2 * sizeof(FloHeader);

    fprintf(stderr,
        "__ FloPool report ________________________________\n"
        "  live allocs:     %zu\n"
        "  used:            %zu bytes  (%zu%%)\n"
        "  avail:           %zu bytes  (%zu%%)\n"
        "  avail left:      %zu\n"
        "  avail right:     %zu\n"
        "  static pages:    %d / %zu\n"
        "  total allocs:    %" PRId64 "  (%" PRId64 " bytes)\n"
        "  total reallocs:  %" PRId64 "  (%" PRId64 " moves, %" PRId64 " bytes moved)\n"
        "  defrag runs:     %" PRId64 "  (%" PRId64 " bytes moved)\n"
        "__________________________________________________\n",
        live,
        used_size, flo_size ? used_size * 100 / flo_size : 0,
        pool->total_avail_size, flo_size ? pool->total_avail_size * 100 / flo_size : 0,
        pool->left_avail_size,
        pool->right_avail_size,
        pool->static_page_count, pool->max_static_pages,
        pool->allocs_in_whole, pool->alloc_sum,
        pool->reallocs_in_whole, pool->movreallocs_count, pool->realloc_moves,
        pool->defragments_in_whole, pool->defragment_moves
    );
}
