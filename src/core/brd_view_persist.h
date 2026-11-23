#pragma once
#include <stdint.h>
#include <stdbool.h>

/*
 * brd_view_persist.h — the persisted projection of a pane view.
 *
 * The runtime BrdView carries document and wrap pointers; this value has only
 * what survives a restart: caret, an optional raw-file anchor, and scroll.
 * The same block is stored by the MRU list, recovery, and the reload anchor.
 */

#define BRD_VIEW_HAS_CARET   0x1u
#define BRD_VIEW_HAS_SOURCE  0x2u
#define BRD_VIEW_HAS_CELL    0x4u
#define BRD_VIEW_HAS_SCROLL  0x8u

#define BRD_VIEW_KNOWN_FLAGS (BRD_VIEW_HAS_CARET | BRD_VIEW_HAS_SOURCE \
                            | BRD_VIEW_HAS_CELL | BRD_VIEW_HAS_SCROLL)

typedef struct {
    uint32_t flags;
    int32_t  caret_row;
    int32_t  caret_col;       /* byte offset inside the line */
    int32_t  caret_cell;      /* visual cell; -1 when HAS_CELL is clear */
    uint64_t src_off;         /* raw-file offset; UINT64_MAX when absent */
    uint64_t src_line_off;    /* raw-file line start */
    uint8_t  src_at_eol;      /* caret is at the logical end of the line */
    uint8_t  caret_affinity;  /* BRD_WRAP_AFFINITY_* */
    int32_t  h_scroll;        /* cells */
    int32_t  v_scroll;        /* logical rows; under wrap, the logical
                               * line of the top visual row. A wrapped
                               * restore pins the viewport to the caret
                               * and ignores this value (win parity). */
} BrdViewPersist;

void brd_view_persist_init(BrdViewPersist *v);
bool brd_view_persist_equal(const BrdViewPersist *a, const BrdViewPersist *b);
bool brd_view_persist_valid(const BrdViewPersist *v);
