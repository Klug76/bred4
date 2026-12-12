#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_doc.h"
#include "brd_wrap.h"
#include "brd_series.h"

/*
 * brd_view.h — snapshot of one pane's state. The pane (Bred4EditCtrl)
 * owns a BrdView and hands it to the renderer; sibling panes of the
 * same document each carry their own view.
 */

typedef enum {
    BRD_SEL_NONE = 0,
    BRD_SEL_STREAM,        /* byte span over rows                 */
    BRD_SEL_BLOCK,         /* rectangle in CELL coords; the block
                            * OPERATIONS arrive in M7 (T12)      */
} BrdSelMode;

typedef struct {
    BrdDoc *doc;           /* borrowed */
    int32_t h_scroll;      /* cells                                     */
    int32_t v_scroll;      /* logical rows; visual rows when wrap is on */
    int32_t caret_row;
    int32_t caret_col;     /* byte offset in the line (cluster boundary) */

    BrdSelMode sel_mode;
    bool    has_selection;
    int32_t sel_row0, sel_col0;  /* stream span in bytes, normalized */
    int32_t sel_row1, sel_col1;
    int32_t blk_r0, blk_c0;      /* block rect in cells, normalized;
                                    may sit past EOL of short rows   */
    int32_t blk_r1, blk_c1;
    /* Dual caret (T13 hook): in BLOCK mode the caret is the active
     * corner's CELL (may sit past EOL of short rows) while caret_col
     * stays its byte projection for edits; in STREAM mode the renderer
     * derives the cell from caret_col through the cluster map. Virtual
     * space past EOL also uses caret_cell; caret_voff keeps the offset
     * for sibling-pane edits, where the old cells are gone. */
    int32_t caret_cell;
    int32_t caret_voff;    /* caret_cell - line_cells; 0 = not virtual */

    /* Bracket pair under the caret (T7); stale fields are ignored while
     * brk_kind is 0. Computed on caret moves, not in the frame. */
    uint8_t brk_kind;        /* BrdBracketKind                         */
    int32_t brk_row0, brk_col0;
    int32_t brk_row1, brk_col1;
    uint8_t brk_len0, brk_len1;  /* literal byte lengths               */

    bool    show_invisibles;
    bool    caret_visible;   /* blink phase; renderer draws when set */
    bool    overwrite;
    bool    show_crosshair;  /* T15: row + column behind the caret   */

    /* Soft wrap (M6): the layout lives per view (pane width in cells)
     * and is borrowed by the renderer for the duration of a call.
     * v_scroll and goal_cell switch to visual-row/screen-column units
     * while wrap is on. */
    bool     wrap;
    BrdWrap *wrap_state;     /* borrowed; NULL when wrap is off      */
    bool     vspace;         /* policy: caret may sit past EOL       */
    uint8_t  caret_affinity; /* BrdWrapAffinity at a break point     */
} BrdView;

/* Lexicographic (row,col) ordering. */
bool brd_view_point_le(int r0, int c0, int r1, int c1);

void brd_view_clear_selection(BrdView *v);

/* Copy src into dst. keep_display preserves dst's doc, display flags and
 * wrap state: the copy then only moves caret, selection and scroll. */
void brd_view_assign(BrdView *dst, const BrdView *src, bool keep_display);

/* anchor (a*) → caret (b*), byte coords; an empty span clears. */
void brd_view_set_stream(BrdView *v, int arow, int acol, int brow, int bcol);

/* two corners in cell coords; a degenerate point clears. */
void brd_view_set_block(BrdView *v, int r0, int c0, int r1, int c1);

/* Shift the caret and both stream-selection corners on rows [r0, r1] by
 * the per-row signed byte delta (clamped to the line). A block selection
 * must be dropped by the caller first. */
void brd_view_shift_rows(BrdView *v, int r0, int r1, const int8_t *deltas);

/* Sibling-pane sync (M4): apply to this non-active view an edit performed
 * in another pane of the same document. Pure byte-coordinate arithmetic
 * over the caret and the stream selection span (a block selection is
 * dropped on any edit); scroll is NOT touched here — its limits are
 * platform-owned. Undo restores the editing pane's own state from
 * history; a sibling corrected by this function is not restored, it just
 * stays consistent with the document. */
void brd_view_apply_edit(BrdView *v, const BrdEditInfo *ei);

/* Debug contract check for a step chain: one interpretation flag family,
 * bounded next-chain, and consistent payload pointers. */
bool brd_edit_info_valid(const BrdEditInfo *ei);

/* Map one document point through the same edit as brd_view_apply_edit
 * (caret/span math + post-edit clamp). The platform uses it for
 * EditState.anchor_*, which is not part of BrdView. */
void brd_view_apply_edit_point(BrdView *v, const BrdEditInfo *ei,
                               int32_t *row, int32_t *col);

/* Replace-series notification accessor (see BrdEditInfo): field is
 * 0 = row, 1 = col_before, 2 = old_len, 3 = new_len, 4 = col_after.
 * Quads are 20 bytes of little-endian u32. */
static inline uint32_t brd_edit_series_u32(const BrdEditInfo *ei, int span,
                                           int field)
{
    const uint8_t *p = ei->series + (size_t)span * SERIES_QUAD_BYTES
                     + (size_t)field * SERIES_FIELD_BYTES;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Replace-block run accessor (see BrdEditInfo): field is
 * 0 = row, 1 = old_count, 2 = new_count, 3 = first_col.
 * Quads are 16 bytes of little-endian u32. */
static inline uint32_t brd_edit_block_u32(const BrdEditInfo *ei, int run,
                                          int field)
{
    const uint8_t *p = ei->block_runs + (size_t)run * BLOCK_RUN_BYTES
                     + (size_t)field * BLOCK_FIELD_BYTES;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* The payload pointers above live in the document pool, which moves on a
 * later doc call. A chain that defers its notification pins every step:
 * the arena copies all pool-backed parts into one owned buffer. */
typedef struct {
    uint8_t *buf;
    size_t   cap;
    size_t   used;
} BrdEiArena;

bool brd_ei_arena_init(BrdEiArena *a, size_t bytes);
bool brd_ei_arena_pin(BrdEiArena *a, BrdEditInfo *ei);
void brd_ei_arena_free(BrdEiArena *a);

/* Single-step form for chains of unknown length (undo/redo). */
bool brd_ei_pin(BrdEditInfo *ei, uint8_t **owned);
void brd_ei_unpin(uint8_t *owned);
