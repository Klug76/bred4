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
 * Allocation failures split by entry point: flo_try_* reports through
 * brd_oom_report and returns NULL/false with the pool left valid; the
 * fatal wrappers (flo_alloc/flo_realloc/flo_alloc_dynamic) abort after
 * the report. flo_alloc_static and flo_pool_create return NULL instead
 * of aborting. Half of the codebase relies on the fatal wrappers never
 * failing — silent continuation would corrupt memory.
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
 * page as the following area. Apple Silicon (macOS arm64) and Linux arm64
 * kernels commonly use 16 KiB pages; x86 hosts use 4 KiB. A kernel page
 * larger than this is refused at flo_pool_create. */
#if (defined(__APPLE__) && defined(__aarch64__)) \
    || (defined(__linux__) && (defined(__aarch64__) || defined(__arm__)))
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
#ifndef FLO_MAX_STATIC_CAP
#define FLO_MAX_STATIC_CAP    16384

/* A slot reserved by flo_alloc_static without a block yet. The value is
 * never dereferenced: slot consumers either overwrite it (flo_alloc_dynamic)
 * or skip it (live census); flo_free_handle releases it. */
#define FLO_SLOT_RESERVED     ((void *)(uintptr_t)1)
#endif

#define FLO_MAGIC             0xbeafc0c0u

/* ══════════════════════════════════════════════════════════════════════
 * Helper macros
 * ══════════════════════════════════════════════════════════════════════ */

/* Round x up to a multiple of align (align must be a power of two) */
#define FLO_ROUND2(x, align) \
    (((size_t)(x) + (size_t)(align) - 1u) & ~((size_t)(align) - 1u))

/* Unconditional invariants: cheap checks that must hold in Release too,
 * because a failed allocation must never leave a corrupt chain (the
 * fatal OOM path used to be the only way out). */
#define FLO_CHECK(expr) \
    do { if (!(expr)) { \
        fprintf(stderr, "FloPool invariant: %s  (%s:%d)\n", \
                #expr, __FILE__, __LINE__); \
        abort(); \
    }} while(0)

#if FLO_DEBUG_MODE > 0
#  define FLO_VERIFY(expr) FLO_CHECK(expr)
#else
#  define FLO_VERIFY(expr) ((void)(expr))
#endif

#define CHECK_MAGIC(h) \
    FLO_CHECK((h) != NULL && FLO_MAGIC == (h)->magic \
              && FLO_MAGIC == (h)->magic2)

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
    uint16_t    kind;         /* FloBlockKind; lives in the padding */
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

#if FLO_DEBUG_MODE > 0
    unsigned   debug_fail_at;
    bool       debug_noalloc;
#endif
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

/* size + header + rounding must not wrap: otherwise the block would be
 * smaller than the request and the caller would write past its end. */
static bool size_within_limit(size_t size)
{
    return size <= SIZE_MAX - sizeof(FloHeader) - (FLO_GRANULARITY - 1);
}

/* O(1) invariants, checked in every configuration. */
static void pool_basic_check(FloPool *pool)
{
    FLO_CHECK(pool != NULL);
    FLO_CHECK(pool->current_header >= pool->first_header);
    FLO_CHECK(pool->current_header <= pool->last_header);
    FLO_CHECK(pool->left_avail_size + pool->right_avail_size
              == pool->total_avail_size);
    CHECK_MAGIC(pool->current_header);
}

/* One allocation point for the test seams: try-alloc/grow and static
 * slots call this; free and down-size never do. */
static bool pool_debug_alloc_point(FloPool *pool)
{
#if FLO_DEBUG_MODE > 0
    if (pool->debug_noalloc) {
        fprintf(stderr, "FloPool: allocation in a noalloc region\n");
        abort();
    }
    if (pool->debug_fail_at) {
        if (--pool->debug_fail_at == 0) return false;
    }
#else
    (void)pool;
#endif
    return true;
}

/* ══════════════════════════════════════════════════════════════════════
 * Static area: slot management
 * ══════════════════════════════════════════════════════════════════════ */

/* Commit one more static area page. False means no slot can be served. */
static bool pool_grow_static(FloPool *pool)
{
    if ((size_t)pool->static_page_count >= pool->max_static_pages) {
        brd_oom_report("flo", "static_slots", 0, "static area full");
        return false;
    }

    void *page = (char *)pool->pp_array
               + (size_t)pool->static_page_count * FLO_PAGE_SIZE;
    if (!pool->vmem->commit(page, FLO_PAGE_SIZE)) {
        brd_oom_report("flo", "commit_static_page", FLO_PAGE_SIZE, NULL);
        return false;
    }

    pool->avail_in_static_page[pool->static_page_count] = FLO_PP_PAGE_SIZE;
    ++pool->static_page_count;
    return true;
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
                if (!pool_grow_static(pool)) return NULL;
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
    FLO_CHECK(slot != NULL);
    uintptr_t s  = (uintptr_t)slot;
    uintptr_t lo = (uintptr_t)pool->pp_array;
    size_t    span = (size_t)pool->static_page_count * FLO_PAGE_SIZE;
    FLO_CHECK(s >= lo && s < lo + span);
    FLO_CHECK((s - lo) % sizeof(void *) == 0);
    FLO_CHECK(*slot != NULL);   /* double free */
    *slot = NULL;

    int pos  = (int)((s - lo) / sizeof(void *));
    int next = pos + 1;
    if (next >= pool->static_page_count * FLO_PP_PAGE_SIZE) next = 0;
    if (pool->current_pp == next) pool->current_pp = pos;

    int n_page = pos / FLO_PP_PAGE_SIZE;
    FLO_CHECK(n_page >= 0 && n_page < pool->static_page_count);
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

static bool pool_commit_pages(FloPool *pool,
                              const void *prev_used, const void *from,
                              size_t cb, const void *next_block)
{
    if ((const char *)prev_used + FLO_PAGE_SIZE > (const char *)next_block)
        return true;
    int p1, p2;
    pool_page_range(pool, prev_used, from, cb, next_block, &p1, &p2);
    if (p1 < p2) {
        char *addr = (char *)pool->first_header + (size_t)p1 * FLO_PAGE_SIZE;
        size_t cc  = (size_t)(p2 - p1) * FLO_PAGE_SIZE;
        if (!pool->vmem->commit(addr, cc)) {
            brd_oom_report("flo", "commit_flo_pages", cc, NULL);
            return false;
        }
    }
    return true;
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
 *   area, which never moves. The destination pages are committed first;
 *   a refused commit returns false before any chain/back_ptr mutation.
 *
 * next_inout / avail_size_inout — updated in-place.
 */
static bool pool_defragment(FloPool *pool,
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
        size_t cur_used = fhdr_used_size(pool->current_header);
        FloHeader *head = (FloHeader *)((char *)pool->current_header + cur_used);

        /* First pass: find the chain end and its used size without
         * touching the chain. */
        FloHeader *last = next;
        size_t chain_used_size = fhdr_used_size(last);
        while (fhdr_avail_size(last) == 0) {
            last = fhdr_next(last);
            chain_used_size += fhdr_used_size(last);
        }
        FloHeader *next_next = fhdr_next(last);

        /* Commit the destination pages; on failure nothing has been
         * mutated yet, so the caller can refuse the allocation. */
        size_t move_now = avail_size < chain_used_size
                        ? avail_size : chain_used_size;
        if (!pool_commit_pages(pool, head, head, move_now, next)) {
            /* A previous step may have moved the prefix; restore the
             * chain link before reporting the failure. */
            fhdr_set_prev(next, pool->current_header);
            return false;
        }

        /* Second pass: mutate the chain; nothing below can fail. */
        pool->current_header->block_size = cur_used;
        next->prev_offset =
            (size_t)((char *)head - (char *)pool->current_header);

        FloHeader *p = next;
        for (;;) {
            *(p->back_ptr) = (char *)(p + 1) - avail_size;
            if (fhdr_avail_size(p) != 0)
                break;   /* end of tight chain */
            p = fhdr_next(p);
        }

        /* Last block in the chain absorbs the gap */
        last->block_size += avail_size;

        memmove(head, next, chain_used_size);
        moved_bytes += (int64_t)chain_used_size;

        pool->current_header = (FloHeader *)((char *)last - avail_size);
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
    return true;
}

/* ══════════════════════════════════════════════════════════════════════
 * Create / delete a flo header (internal)
 * ══════════════════════════════════════════════════════════════════════ */

static FloHeader *pool_make_flo_header(FloPool *pool,
                                        size_t size,
                                        size_t new_used_size,
                                        size_t reserved,
                                        FloBlockKind kind)
{
    if (new_used_size > pool->total_avail_size) {
        char detail[96];
        snprintf(detail, sizeof detail, " — pool avail %zu (left %zu, right %zu)",
                 pool->total_avail_size, pool->left_avail_size,
                 pool->right_avail_size);
        brd_oom_report("flo", "make_flo_header", new_used_size, detail);
        return NULL;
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

    if (solid_size > avail_size) {
        if (!pool_defragment(pool, &next, &avail_size, solid_size))
            return NULL;
    }

    bool   keep_reserve = pool->reserve_in_header
                       && avail_size >= pool->reserve_in_header + new_used_size;
    size_t cur_used     = fhdr_used_size(pool->current_header);
    size_t gap          = keep_reserve ? pool->reserve_in_header : 0;
    FloHeader *new_hdr  = (FloHeader *)((char *)pool->current_header
                                        + cur_used + gap);

    if (!pool_commit_pages(pool,
                           (char *)pool->current_header + cur_used,
                           new_hdr, new_used_size, next))
        return NULL;

    /* Commit succeeded: mutate the accounting and the chain. */
    pool->total_avail_size -= new_used_size;
    pool->right_avail_size -= new_used_size;

    if (keep_reserve) {
        pool->current_header->block_size = gap + cur_used;
        pool->left_avail_size  += gap;
        pool->right_avail_size -= gap;
        avail_size             -= gap;
    } else {
        pool->current_header->block_size = cur_used;
    }

    FLO_CHECK(new_hdr == fhdr_next(pool->current_header));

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
    new_hdr->kind       = (uint16_t)kind;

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

    /* Every configuration: a stale pointer must fail CHECK_MAGIC, not
     * silently merge a freed block twice. */
    hdr->magic  = 0;
    hdr->magic2 = 0;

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

static bool pool_realloc_up_inplace(FloPool *pool, FloHeader *hdr,
                                    size_t size, size_t add_used, bool zero)
{
    size_t old_data = hdr->data_size;
    size_t add_data = size - old_data;
    char  *tail     = (char *)(hdr + 1) + old_data;

    if (!pool_commit_pages(pool, tail, tail, add_data, fhdr_next(hdr)))
        return false;

    pool->total_avail_size -= add_used;
    if (hdr < pool->current_header) pool->left_avail_size  -= add_used;
    else                            pool->right_avail_size -= add_used;

    hdr->data_size = size;
    if (zero) memset(tail, 0, add_data);
    return true;
}

static bool pool_realloc_impl(FloPool *pool, void *ptr,
                              size_t size, size_t reserved, bool zero)
{
    ++pool->reallocs_in_whole;

    FLO_CHECK(ptr != NULL && flo_is_ptr_in_area(pool, ptr));
    FloHeader *hdr = (FloHeader *)ptr - 1;
    CHECK_MAGIC(pool->current_header);
    CHECK_MAGIC(hdr);

    if (size == hdr->data_size) return true;

    if (size < hdr->data_size) {
        pool_realloc_down(pool, hdr, size);
        return true;
    }

    if (!pool_debug_alloc_point(pool)) return false;

    if (!size_within_limit(size)) {
        brd_oom_report("flo", "size_overflow", size, NULL);
        return false;
    }

    /* Growing */
    size_t new_used = FLO_ROUND2(size + sizeof(FloHeader), FLO_GRANULARITY);
    size_t add_used = new_used - fhdr_used_size(hdr);

    if (new_used <= hdr->block_size)
        return pool_realloc_up_inplace(pool, hdr, size, add_used, zero);

    /* Need to move.
     * Save back_ptr BEFORE calling make_flo_header: it may trigger
     * defragmentation, which moves the current block and updates *back_ptr.
     * After that we get the actual old_header via *back_ptr. */
    void  **back_ptr     = hdr->back_ptr;
    size_t  old_data_sz  = hdr->data_size;

    FloHeader *new_hdr = pool_make_flo_header(pool, size, new_used, reserved,
                                              (FloBlockKind)hdr->kind);
    if (!new_hdr) return false;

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
    return true;
}

/* ══════════════════════════════════════════════════════════════════════
 * Public API
 * ══════════════════════════════════════════════════════════════════════ */

FloPool *flo_pool_create(size_t max_flo_mb, const VMemOps *vmem)
{
    if (!vmem) return NULL;
    /* The layout below assumes every reserved/committed range stays inside
     * one flo page; a larger kernel page would make commit/decommit round
     * onto live neighbours. Refuse cleanly instead of corrupting memory. */
    if (vmem->page_size) {
        size_t os_page = vmem->page_size();
        if (os_page > FLO_PAGE_SIZE) {
            brd_oom_report("flo", "page_size_unsupported", os_page, NULL);
            return NULL;
        }
    }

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
    if (!pool_grow_static(pool)) {
        vmem->release(virt_mem, total_reserve);
        free(pool->avail_in_static_page);
        free(pool);
        return NULL;
    }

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

static void pool_fatal_alloc(void)
{
    fprintf(stderr, "FloPool: fatal allocation failure\n");
    abort();
}

void **flo_try_alloc_kind(FloPool *pool, size_t size, size_t reserved,
                          FloBlockKind kind)
{
    if (!pool_debug_alloc_point(pool)) return NULL;

    pool->alloc_sum += (int64_t)size;
    ++pool->allocs_in_whole;

    if (!size_within_limit(size)) {
        brd_oom_report("flo", "size_overflow", size, NULL);
        return NULL;
    }

    size_t new_used = FLO_ROUND2(size + sizeof(FloHeader), FLO_GRANULARITY);
    FloHeader *hdr  = pool_make_flo_header(pool, size, new_used, reserved,
                                           kind);
    if (!hdr) {
        pool_basic_check(pool);
        return NULL;
    }

    void **slot = pool_alloc_slot(pool, hdr + 1);
    if (!slot) {
        pool_free_flo_header(pool, hdr);
        pool_basic_check(pool);
        return NULL;
    }

    hdr->back_ptr = slot;
    pool_basic_check(pool);
    return slot;
}

void **flo_try_alloc(FloPool *pool, size_t size, size_t reserved)
{
    return flo_try_alloc_kind(pool, size, reserved, FLO_KIND_OTHER);
}

void **flo_alloc_kind(FloPool *pool, size_t size, size_t reserved,
                      FloBlockKind kind)
{
    void **slot = flo_try_alloc_kind(pool, size, reserved, kind);
    if (!slot) pool_fatal_alloc();
    return slot;
}

void **flo_alloc(FloPool *pool, size_t size, size_t reserved)
{
    return flo_alloc_kind(pool, size, reserved, FLO_KIND_OTHER);
}

void **flo_alloc_static(FloPool *pool)
{
    if (!pool_debug_alloc_point(pool)) return NULL;
    return pool_alloc_slot(pool, FLO_SLOT_RESERVED);
}

bool flo_try_alloc_dynamic(FloPool *pool, void **back_ptr,
                           size_t size, size_t reserved)
{
    if (!pool_debug_alloc_point(pool)) return false;

    pool->alloc_sum += (int64_t)size;
    ++pool->allocs_in_whole;

    if (!size_within_limit(size)) {
        brd_oom_report("flo", "size_overflow", size, NULL);
        return false;
    }

    size_t new_used = FLO_ROUND2(size + sizeof(FloHeader), FLO_GRANULARITY);
    FloHeader *hdr  = pool_make_flo_header(pool, size, new_used, reserved,
                                           FLO_KIND_OTHER);
    if (!hdr) {
        pool_basic_check(pool);
        return false;
    }

    hdr->back_ptr = back_ptr;
    *back_ptr     = hdr + 1;
    pool_basic_check(pool);
    return true;
}

void flo_alloc_dynamic(FloPool *pool, void **back_ptr,
                       size_t size, size_t reserved)
{
    if (!flo_try_alloc_dynamic(pool, back_ptr, size, reserved))
        pool_fatal_alloc();
}

void flo_free_handle(FloPool *pool, void **handle)
{
    FLO_CHECK(handle != NULL);
    if (*handle == FLO_SLOT_RESERVED) {
        pool_free_slot(pool, handle);
        return;
    }
    flo_free(pool, *handle);
}

void flo_free(FloPool *pool, void *ptr)
{
    FLO_CHECK(ptr != NULL && flo_is_ptr_in_area(pool, ptr));
    FloHeader *hdr = (FloHeader *)ptr - 1;
    CHECK_MAGIC(pool->current_header);
    CHECK_MAGIC(hdr);
    pool_free_slot(pool, hdr->back_ptr);
    pool_free_flo_header(pool, hdr);
    pool_basic_check(pool);
}

bool flo_try_realloc(FloPool *pool, void *ptr, size_t size, size_t reserved)
{
    bool ok = pool_realloc_impl(pool, ptr, size, reserved, false);
    if (!ok) pool_basic_check(pool);
    return ok;
}

void flo_realloc(FloPool *pool, void *ptr, size_t size, size_t reserved)
{
    if (!flo_try_realloc(pool, ptr, size, reserved)) pool_fatal_alloc();
}

size_t flo_avail(FloPool *pool)
{
    return pool->total_avail_size;
}

size_t flo_block_overhead(size_t size)
{
    if (size > SIZE_MAX - sizeof(FloHeader) - (FLO_GRANULARITY - 1u))
        return SIZE_MAX;
    size_t used = FLO_ROUND2(size + sizeof(FloHeader), FLO_GRANULARITY);
    return used - size;
}

bool flo_squeeze(FloPool *pool)
{
    pool_basic_check(pool);
    /* If there is fragmentation on the left, defragment everything first */
    if (pool->total_avail_size > fhdr_avail_size(pool->current_header)) {
        pool->left_avail_size  = 0;
        pool->right_avail_size = pool->total_avail_size;
        pool->current_header   = pool->first_header;

        size_t     avail = fhdr_avail_size(pool->first_header);
        FloHeader *next  = fhdr_next(pool->first_header);
        if (!pool_defragment(pool, &next, &avail, pool->total_avail_size))
            return false;
    }

    /* Decommit the free tail (leave one page as a buffer) */
    size_t avail = fhdr_avail_size(pool->current_header);
    if (avail > FLO_PAGE_SIZE) {
        char *start = (char *)pool->current_header + fhdr_used_size(pool->current_header);
        pool_decommit_pages(pool, start, start + FLO_PAGE_SIZE,
                            avail - FLO_PAGE_SIZE, pool->last_header);
    }
    return true;
}

bool flo_is_ptr_in_area(FloPool *pool, const void *ptr)
{
    return (const char *)pool->first_header + sizeof(FloHeader) <= (const char *)ptr
        && (const char *)ptr < (const char *)pool->last_header;
}

void flo_debug_fail_at(FloPool *pool, unsigned ordinal)
{
#if FLO_DEBUG_MODE > 0
    pool->debug_fail_at = ordinal;
#else
    (void)pool;
    (void)ordinal;
#endif
}

void flo_debug_noalloc(FloPool *pool, bool on)
{
#if FLO_DEBUG_MODE > 0
    pool->debug_noalloc = on;
#else
    (void)pool;
    (void)on;
#endif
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

void flo_live_state_kind(const FloPool *pool,
                         size_t blocks[FLO_KIND_COUNT],
                         size_t bytes[FLO_KIND_COUNT])
{
    for (int k = 0; k < FLO_KIND_COUNT; k++) {
        if (blocks) blocks[k] = 0;
        if (bytes)  bytes[k]  = 0;
    }
    if (!pool) return;
    for (int i = 0; i < pool->static_page_count * FLO_PP_PAGE_SIZE; ++i) {
        if (!pool->pp_array[i] || pool->pp_array[i] == FLO_SLOT_RESERVED)
            continue;
        FloHeader *hdr = (FloHeader *)pool->pp_array[i] - 1;
        int k = hdr->kind < FLO_KIND_COUNT ? hdr->kind : FLO_KIND_OTHER;
        if (blocks) blocks[k]++;
        if (bytes)  bytes[k] += fhdr_used_size(hdr);
    }
}

void flo_live_state(const FloPool *pool, size_t *live_blocks, size_t *live_bytes)
{
    size_t blocks[FLO_KIND_COUNT], bytes[FLO_KIND_COUNT];
    flo_live_state_kind(pool, blocks, bytes);
    size_t nblocks = 0, nbytes = 0;
    for (int k = 0; k < FLO_KIND_COUNT; k++) {
        nblocks += blocks[k];
        nbytes  += bytes[k];
    }
    if (live_blocks) *live_blocks = nblocks;
    if (live_bytes)  *live_bytes  = nbytes;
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
    size_t kblocks[FLO_KIND_COUNT], kbytes[FLO_KIND_COUNT];
    flo_live_state_kind(pool, kblocks, kbytes);

    size_t flo_size = pool->max_flo_pages * FLO_PAGE_SIZE - 2 * sizeof(FloHeader);

    fprintf(stderr,
        "__ FloPool report ________________________________\n"
        "  live allocs:     %zu\n"
        "  live by kind:    lines %zu (%zu B), gap %zu (%zu B), "
            "undo %zu (%zu B), other %zu (%zu B)\n"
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
        kblocks[FLO_KIND_LINES], kbytes[FLO_KIND_LINES],
        kblocks[FLO_KIND_GAP],   kbytes[FLO_KIND_GAP],
        kblocks[FLO_KIND_UNDO],  kbytes[FLO_KIND_UNDO],
        kblocks[FLO_KIND_OTHER], kbytes[FLO_KIND_OTHER],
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
