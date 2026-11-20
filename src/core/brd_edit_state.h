#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_doc.h"
#include "brd_view.h"
#include "brd_wrap.h"

/*
 * brd_edit_state.h — portable editing state machine over BrdDoc/BrdView:
 * caret placement (bytes and cells), movement, stream selection, the
 * sticky goal column, reveal/clamp scroll math. One module for every
 * platform layer (Win32, macOS, TTY); ported from win_edit_move.c /
 * win_edit_view.c with the renderer-vtable seams replaced by the doc's
 * deriv map and viewport sizes passed in as arguments. The platform
 * keeps key tables, IME, timers, the OS clipboard, file IO and render.
 * Design: docs/notes/design_edit_state_core_2026-11-20.md.
 */

typedef struct {
    int32_t rows;   /* visible rows (win visible_rows convention)      */
    int32_t cells;  /* visible cells (win visible_cells = floor+1)     */
} BrdEditViewport;

typedef struct {
    void *ud;
    void (*on_caret)(void *ud);  /* status bar / repaint; NULL = silent */
} BrdEditEnv;

typedef struct {
    BrdView view;              /* portable core state (brd_view.h)     */
    BrdWrap *wrap_layout;      /* owned; view.wrap_state borrows it    */
    int32_t  goal_cell;        /* sticky vertical goal, in cells       */
    uint32_t goal_width;       /* wrap width the goal was derived at   */
    int32_t  anchor_row, anchor_col;     /* stream anchor, bytes       */
    int32_t  banchor_row, banchor_cell;  /* block anchor (T12; T1.3)   */
    int32_t  drag_row, drag_cell;        /* mouse drag (mac port)      */
    /* Bracket pair cache (T7): rebuilt on caret moves; the highlight
     * gate (enabled, focused) stays platform-side. */
    uint32_t brk_doc_id, brk_version, brk_lex_gen;
    int32_t  brk_row, brk_col;
    BrdEditEnv env;
} BrdEditState;

typedef enum {
    BRD_EDIT_MOVE_NONE = 0,
    BRD_EDIT_MOVE_CHAR_LEFT, BRD_EDIT_MOVE_CHAR_RIGHT,
    BRD_EDIT_MOVE_WORD_LEFT, BRD_EDIT_MOVE_WORD_RIGHT,
    BRD_EDIT_MOVE_LINE_UP, BRD_EDIT_MOVE_LINE_DOWN,
    BRD_EDIT_MOVE_PAGE_UP, BRD_EDIT_MOVE_PAGE_DOWN,
    BRD_EDIT_MOVE_LINE_START, BRD_EDIT_MOVE_LINE_END,
    BRD_EDIT_MOVE_DOC_START, BRD_EDIT_MOVE_DOC_END,
    BRD_EDIT_MOVE_SCREEN_TOP, BRD_EDIT_MOVE_SCREEN_BOTTOM,
    BRD_EDIT_MOVE_SELECT_ALL, BRD_EDIT_MOVE_CLEAR_SELECTION
} BrdEditMove;

/* init zeroes the state, resets scroll/caret, derives the goal and
 * refreshes the bracket cache; env may be NULL (no notify). */
void brd_edit_state_init(BrdEditState *st, BrdDoc *doc,
                         const BrdEditEnv *env);
/* destroys the owned wrap layout; the borrowed BrdDoc stays untouched. */
void brd_edit_state_close(BrdEditState *st);

/* One movement command; false when cmd is not a movement. extend grows
 * the stream selection from the anchor instead of collapsing it. */
bool brd_edit_move(BrdEditState *st, BrdEditMove cmd, bool extend,
                   const BrdEditViewport *vp);

void brd_edit_set_caret(BrdEditState *st, int row, int col,
                        bool update_goal);
/* Position by CELL (may sit past EOL with vspace); byte_col >= 0 pins a
 * known byte and skips the cell→byte walk. */
void brd_edit_set_caret_cell(BrdEditState *st, int row, int32_t cell,
                             int byte_col, bool update_goal);

/* clamp + reveal + the on_caret notify; the platform adds its own
 * scrollbar/blink handling on top. */
void brd_edit_finish_caret(BrdEditState *st, const BrdEditViewport *vp);

/* The owned wrap layout: tests (and T1.4 wrap management) configure the
 * width through brd_wrap_* directly. */
BrdWrap *brd_edit_wrap(BrdEditState *st);

int32_t brd_edit_goal(const BrdEditState *st);
