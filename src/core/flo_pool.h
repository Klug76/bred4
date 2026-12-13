#pragma once
#include <stdbool.h>
#include <stddef.h>

/*
 * flo_pool.h — floating memory pool with relocatable blocks.
 *
 * Key idea:
 *   Instead of a single pointer (void*), the client stores a double pointer (void**).
 *   The pool keeps a back-pointer to the slot in the static area, so during
 *   defragmentation it can move the block and automatically update the client's
 *   void** without the client knowing.
 *
 *   Client rules:
 *     • Store void** (handle), not void*.
 *     • Access data only through *handle.
 *     • Never pass *handle to OS or platform-specific APIs.
 *
 * Virtual address space layout:
 *   [guard][static area: void* slots][guard][flo area: data blocks][guard]
 *
 * Pages are committed lazily and decommitted on flo_free/flo_squeeze.
 *
 * ─────────────────────────────────────────────────────────────────────
 * Debug modes (set before including the header or via CMake):
 *   0  — disabled
 *   1  — magic check + poison memory on free
 *   2  — + self_test before/after each defragmentation
 *   3  — (reserved: concrete mixer)
 */

#ifndef FLO_DEBUG_MODE
#  if defined(_DEBUG) || defined(DEBUG)
#    define FLO_DEBUG_MODE 1
#  else
#    define FLO_DEBUG_MODE 0
#  endif
#endif

/* Failure contract (every configuration):
 *   - exhaustion reports through brd_oom_report("flo", ...) and the
 *     failing try-call returns NULL/false with the pool left valid; the
 *     fatal wrappers abort right there;
 *   - a size request that would wrap is an allocation failure, not an
 *     invariant violation: it reports "size_overflow" and follows the
 *     same try/fatal split;
 *   - misuse aborts with "FloPool invariant": a NULL or foreign data
 *     pointer, a double free or a foreign slot. These checks are O(1) and
 *     stay on in Release (test_flo_pool_silent runs the shipped mode);
 *   - structural self-tests, freed-memory poisoning and the failure
 *     injection seams exist only at FLO_DEBUG_MODE > 0 (the ordinary
 *     test core builds with 2).
 * flo_free expects the block's back_ptr to be a slot in the static
 * area: a block from flo_try_alloc_dynamic is freed here only when its
 * back_ptr is such a slot. */

/* ── Platform hook: virtual memory operations ────────────────────────── */

typedef struct VMemOps {
    /* Reserve a VA range (without physical memory).
     * Returns a page-aligned address or NULL. */
    void *(*reserve)  (size_t size);

    /* Release a previously reserved range.
     * size is informational. */
    void  (*release)  (void *base, size_t size);

    /* Commit pages [addr, addr+size).
     * Guarantees zero-init. Returns false on OOM. */
    bool  (*commit)   (void *addr, size_t size);

    /* Decommit pages (return RAM to OS, VA stays). */
    void  (*decommit) (void *addr, size_t size);

    /* Native OS page size. The pool's flo page must be at least this
     * large: commit/decommit round out to whole OS pages, so a smaller
     * flo page could release a page shared with live data. 0 = unknown
     * (the pool skips the check). */
    size_t (*page_size)(void);
} VMemOps;

/* ── Block classes ────────────────────────────────────────────────────── */

/* Who allocated a block. Stored in a uint16_t in the header padding, so
 * the header stays 48 B; the live census and flo_report break down by it. */
typedef enum {
    FLO_KIND_OTHER = 0,
    FLO_KIND_LINES,   /* document line array  */
    FLO_KIND_GAP,     /* per-line gap buffer  */
    FLO_KIND_UNDO,    /* history payloads     */
    FLO_KIND_COUNT
} FloBlockKind;

/* ── Pool ─────────────────────────────────────────────────────────────── */

typedef struct FloPool FloPool;   /* opaque — defined in flo_pool.c */

/* Create a pool.
 *   max_flo_mb — maximum flo area size in megabytes.
 *   vmem       — platform virtual memory operations.
 * Returns NULL on error. */
FloPool *flo_pool_create (size_t max_flo_mb, const VMemOps *vmem);

/* Destroy the pool and release all virtual address space. */
void     flo_pool_destroy(FloPool *pool);

/* Pool exhaustion has two contracts:
 *   • flo_alloc/flo_realloc (fatal) report through the brd_oom hook and
 *     abort in every configuration — the pre-A' behavior, kept for the
 *     paths that are not converted yet;
 *   • flo_try_alloc/flo_try_realloc return NULL/false and leave the pool
 *     valid. A failed call never leaves a partial block: the caller may
 *     retry, trim, or refuse its operation. */

/* ── Allocation ───────────────────────────────────────────────────────── */

/* Allocate size bytes. 'reserved' is the TOTAL block size to plan for:
 * headroom for in-place growth = reserved - size (reserved <= size gives
 * NO headroom — the value is silently ignored). The headroom is applied
 * when the NEXT allocation is made: this block keeps that much slack so
 * later flo_realloc() calls within it stay in place (no move, no copy).
 * A freshly allocated block always absorbs the whole free tail until the
 * next allocation trims it, so headroom matters for blocks that are NOT
 * last in the chain (e.g. a document's line array with per-line gap
 * buffers allocated after it).
 * Returns void** — a stable handle in the static area. */
void   **flo_alloc        (FloPool *pool, size_t size, size_t reserved);

/* Fallible variant: NULL on exhaustion (flo area, slots, commit). */
void   **flo_try_alloc    (FloPool *pool, size_t size, size_t reserved);

/* Tagged variants: same contract; the block is attributed to `kind` in
 * the live census (the untagged calls are FLO_KIND_OTHER). */
void   **flo_try_alloc_kind(FloPool *pool, size_t size, size_t reserved,
                            FloBlockKind kind);
void   **flo_alloc_kind    (FloPool *pool, size_t size, size_t reserved,
                            FloBlockKind kind);

/* Test/bench seam: the shipped code allocates through flo_alloc /
 * flo_try_alloc; these variants exercise the bare-slot and dynamic-block
 * paths in test_flo_pool. */

/* Allocate only a slot in the static area (without a flo block) and mark
 * it reserved, so no other allocation can hand it out. Fill it with
 * flo_alloc_dynamic or release it with flo_free_handle. NULL on
 * exhaustion. */
void   **flo_alloc_static (FloPool *pool);

/* Allocate a flo block for an existing back_ptr slot.
 * Links slot ↔ block via back_ptr. The fatal variant aborts on failure. */
void     flo_alloc_dynamic(FloPool *pool, void **back_ptr, size_t size, size_t reserved);
bool     flo_try_alloc_dynamic(FloPool *pool, void **back_ptr,
                               size_t size, size_t reserved);

/* ── Freeing ──────────────────────────────────────────────────────────── */

/* Free a block by DATA pointer (i.e. by *handle — passing the handle
 * itself is the classic mistake; it corrupts the slot table). */
void     flo_free  (FloPool *pool, void *ptr);

/* Free by handle: `handle` is the void ** the pool handed out. Clears
 * *handle through the slot table (a second call hits the misuse guard).
 * A slot reserved by flo_alloc_static and never filled is released too. */
void     flo_free_handle(FloPool *pool, void **handle);

/* ── Reallocation ─────────────────────────────────────────────────────── */

/* Resize a block. Grows in place while the block's slack (block_size)
 * covers it; otherwise moves the block (memcpy + back_ptr update).
 * 'reserved' has the same TOTAL-size semantics as in flo_alloc(). */
void     flo_realloc (FloPool *pool, void *ptr, size_t size, size_t reserved);

/* Fallible variants: false on exhaustion; the old block and its
 * data_size are untouched (a down-size never fails). */
bool     flo_try_realloc (FloPool *pool, void *ptr, size_t size, size_t reserved);

/* ── Utilities ────────────────────────────────────────────────────────── */

/* How many bytes are available in the flo area. */
size_t   flo_avail  (FloPool *pool);

/* Bytes a flo allocation of `size` consumes beyond `size`: block header
 * plus alignment padding. SIZE_MAX when the size cannot be represented. */
size_t   flo_block_overhead(size_t size);

/* Defragment + decommit unused pages. False means the compaction stopped
 * early (commit refused); the pool stays valid, handles stay valid. */
bool     flo_squeeze(FloPool *pool);

/* Report to stderr: statistics + optional block dump. */
void     flo_report (FloPool *pool, bool detailed);

/* Live allocation census by the static slots (exit-time leak report). */
void     flo_live_state(const FloPool *pool,
                        size_t *live_blocks, size_t *live_bytes);

/* The same census split by FloBlockKind (arrays of FLO_KIND_COUNT). */
void     flo_live_state_kind(const FloPool *pool,
                             size_t blocks[FLO_KIND_COUNT],
                             size_t bytes[FLO_KIND_COUNT]);

/* ── Debug ────────────────────────────────────────────────────────────── */

bool     flo_is_ptr_in_area(FloPool *pool, const void *ptr);

/* Test seams (FLO_DEBUG_MODE > 0; no-ops otherwise).
 * flo_debug_fail_at: the ordinal-th allocation point (try alloc/grow or
 * static slot) fails once; down-size and free are not counted.
 * flo_debug_noalloc: allocation/growth calls abort until disabled; a
 * commit phase must only free, shrink, or write. */
void     flo_debug_fail_at (FloPool *pool, unsigned ordinal);
void     flo_debug_noalloc (FloPool *pool, bool on);

/* Full self-test of pool structure integrity.
 * detailed=true — additionally dumps each block to stderr. */
void     flo_self_test     (FloPool *pool, bool detailed);

/* ── Allocation macros ────────────────────────────────────────────────── */
/*
 * pp  — void*** (pointer to the handle to fill).
 *
 * Example:
 *   void **buf;
 *   FLO_ALLOC(pool, &buf, 256);
 *   memcpy(*buf, src, 256);
 */

#define FLO_ALLOC(pool, pp, size) \
    do { *(pp) = flo_alloc((pool), (size), 0); } while(0)

#define FLO_ALLOC_RESERVE(pool, pp, size, reserved) \
    do { *(pp) = flo_alloc((pool), (size), (reserved)); } while(0)
