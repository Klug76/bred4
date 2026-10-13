#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_doc.h"

/*
 * brd_view.h — snapshot of one pane's state. The pane (Bred4EditCtrl)
 * owns a BrdView and hands it to the renderer; sibling panes of the
 * same document each carry their own view.
 */

typedef enum {
    BRD_SEL_NONE = 0,
    BRD_SEL_STREAM,        /* byte span over rows                 */
    BRD_SEL_BLOCK,         /* rectangle in CELL coords; the block
                            * OPERATIONS arrive in M7 (Т12)      */
} BrdSelMode;

typedef struct {
    BrdDoc *doc;           /* borrowed */
    int32_t h_scroll;      /* cells                                     */
    int32_t v_scroll;      /* logical rows                              */
    int32_t caret_row;
    int32_t caret_col;     /* byte offset in the line (cluster boundary) */

    BrdSelMode sel_mode;
    bool    has_selection;
    int32_t sel_row0, sel_col0;  /* stream span in bytes, normalized */
    int32_t sel_row1, sel_col1;
    int32_t blk_r0, blk_c0;      /* block rect in cells, normalized;
                                    may sit past EOL of short rows   */
    int32_t blk_r1, blk_c1;
    /* Dual caret (Т13 hook): in BLOCK mode the caret is the active
     * corner's CELL (may sit past EOL of short rows) while caret_col
     * stays its byte projection for edits; in STREAM mode the renderer
     * derives the cell from caret_col through the cluster map. */
    int32_t caret_cell;

    bool    show_invisibles;
    bool    caret_visible;   /* blink phase; renderer draws when set */
    bool    overwrite;
    bool    show_crosshair;  /* Т15: row + column behind the caret   */
} BrdView;

/* Lexicographic (row,col) ordering. */
bool brd_view_point_le(int r0, int c0, int r1, int c1);

void brd_view_clear_selection(BrdView *v);

/* anchor (a*) → caret (b*), byte coords; an empty span clears. */
void brd_view_set_stream(BrdView *v, int arow, int acol, int brow, int bcol);

/* two corners in cell coords; a degenerate point clears. */
void brd_view_set_block(BrdView *v, int r0, int c0, int r1, int c1);