#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "flo_pool.h"

/*
 * brd_gap.h — per-line gap buffer of internal bytes, stored in flo_pool.
 *
 * Memory layout: [ LEFT_TEXT | .... GAP .... | RIGHT_TEXT ]
 *                  0..gap_start-1              gap_end..capacity-1
 *
 * Logical length  = capacity - (gap_end - gap_start)
 * Logical byte[i] = buf[i < gap_start ? i : gap_end + (i - gap_start)]
 *
 * The buffer lives in flo_pool so flo_realloc updates *handle
 * automatically when the block moves. The BrdGap struct itself is
 * slab-allocated (BrdGapSlab) and never moves.
 *
 * CLIENT RULES:
 *   • Never hold a raw uint8_t* into the buffer across any pool
 *     operation — re-read (uint8_t *)*g->handle afterwards.
 *   • The 'src' passed to brd_gap_insert_bytes must NOT point into the
 *     pool: the insert may grow (realloc → defragmentation) and move the
 *     very block src points at. Callers copy pool-resident sources to
 *     malloc/stack first (brd_doc does).
 */

#define BRD_GAP_INITIAL  64u    /* initial gap reserve in bytes */
#define BRD_GAP_GROW    256u    /* minimum additional reserve on expand */

typedef struct {
    void    **handle;     /* flo_pool handle → byte buffer */
    uint32_t  gap_start;
    uint32_t  gap_end;
    uint32_t  capacity;   /* total bytes allocated */
} BrdGap;

/* A free slot links the slab free list through its own storage, so the
 * control struct keeps its size. */
typedef union BrdGapSlot BrdGapSlot;
union BrdGapSlot {
    BrdGap      gap;
    BrdGapSlot *next;
};

#define BRD_GAP_SLAB_BYTES 4096u
#define BRD_GAP_SLAB_SLOTS \
    ((BRD_GAP_SLAB_BYTES - sizeof(void *)) / sizeof(BrdGapSlot))

typedef struct BrdGapSlabPage {
    struct BrdGapSlabPage *next;
    BrdGapSlot slots[BRD_GAP_SLAB_SLOTS];
} BrdGapSlabPage;

/* Fixed-size slab of gap control structs: one page per
 * BRD_GAP_SLAB_SLOTS activations, slots reused in LIFO order. Pages live
 * until brd_gap_slab_release (document close). */
typedef struct {
    BrdGapSlabPage *pages;
    BrdGapSlot     *free_list;
    uint64_t        bytes;   /* page memory held             */
    uint32_t        live;    /* slots handed out             */
} BrdGapSlab;

void     brd_gap_slab_init(BrdGapSlab *slab);
void     brd_gap_slab_release(BrdGapSlab *slab);
uint64_t brd_gap_slab_bytes(const BrdGapSlab *slab);
uint32_t brd_gap_slab_live(const BrdGapSlab *slab);

static inline uint32_t brd_gap_len(const BrdGap *g)
{
    return g->capacity - (g->gap_end - g->gap_start);
}

static inline uint8_t brd_gap_byte_at(const BrdGap *g, uint32_t i)
{
    const uint8_t *buf = (const uint8_t *)*g->handle;
    return (i < g->gap_start) ? buf[i] : buf[g->gap_end + (i - g->gap_start)];
}

/* Create a gap buffer pre-loaded with text[0..len-1]. text may be NULL.
 * The control struct comes from `slab`. NULL on pool or slab exhaustion;
 * the slot is returned and no buffer is left behind. */
BrdGap   *brd_gap_create(FloPool *pool, BrdGapSlab *slab,
                         const uint8_t *text, uint32_t len);

/* Create a gap buffer holding a then b; each part may be NULL/empty.
 * NULL on pool or slab exhaustion. */
BrdGap   *brd_gap_create_parts(FloPool *pool, BrdGapSlab *slab,
                               const uint8_t *a, uint32_t alen,
                               const uint8_t *b, uint32_t blen);

/* Fallible capacity reserve: ensure the gap has room for `add` more bytes
 * at any position. Content is unchanged; a failure leaves the gap as it
 * was. After a successful reserve, brd_gap_insert_bytes of <= add bytes
 * does not allocate. */
bool      brd_gap_reserve(FloPool *pool, BrdGap *g, uint32_t add);

/* Bytes brd_gap_reserve would add for `add` more bytes; 0 when the
 * current gap already has room. */
uint32_t  brd_gap_grow_bytes(const BrdGap *g, uint32_t add);

void      brd_gap_destroy(FloPool *pool, BrdGapSlab *slab, BrdGap *g);

/* Insert len bytes at logical position pos (see CLIENT RULES for src).
 * The caller must have reserved room (brd_gap_reserve) in the prepare
 * phase: a missed reserve is an API violation, reported and aborted, not
 * an OOM path. Growth itself happens in brd_gap_reserve. */
void      brd_gap_insert_bytes(FloPool *pool, BrdGap *g,
                               uint32_t pos, const uint8_t *src, uint32_t len);

/* Delete count bytes starting at logical pos. */
void      brd_gap_delete(BrdGap *g, uint32_t pos, uint32_t count);

/* Collapse a block whose capacity far exceeds its content (a split-off
 * head of a huge line would otherwise keep the removed tail's block
 * size forever): compact the gap to the end and flo_realloc down to
 * len + BRD_GAP_INITIAL. No-op for small blocks; a down-shrink never
 * moves the block, so the BrdGap struct and *handle stay valid. */
void      brd_gap_shrink(FloPool *pool, BrdGap *g);

/* Write logical content to dst (must hold >= brd_gap_len(g) bytes).
 * Returns byte count written. Reads only — no pool operations. */
uint32_t  brd_gap_flatten_to(const BrdGap *g, uint8_t *dst);

/* Move the gap to the end in place: the logical bytes become one run at
 * *handle, ready to be borrowed. No allocation, no pool operation. */
void      brd_gap_park(BrdGap *g);

/* Return a malloc'd copy of logical range [from, to). Caller frees. */
uint8_t  *brd_gap_extract(const BrdGap *g,
                          uint32_t from, uint32_t to, uint32_t *out_len);
