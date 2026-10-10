#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "flo_pool.h"
#include "brd_file.h"   /* BrdEol — used by BRD_OP_MERGE undo restoration */

/*
 * brd_history.h — linear undo/redo with coalescing.
 *
 * Operations
 * ──────────
 *   BRD_OP_INSERT      — bytes inserted at (row, col)
 *   BRD_OP_DELETE_FWD  — bytes deleted at (row, col) via Delete key
 *   BRD_OP_DELETE_BACK — bytes deleted at (row, col) via Backspace
 *   BRD_OP_ENTER       — line split (Enter key)
 *   BRD_OP_MERGE       — line merge (Backspace at col 0, Delete at EOL)
 *
 * All columns are BYTE OFFSETS in the line's internal representation;
 * payload text is internal bytes (UTF-8 + escapes).
 *
 * ENTER and MERGE are exact mirror images of each other:
 *   ENTER: forward = split,  undo = merge,  redo = split
 *   MERGE: forward = merge,  undo = split,  redo = merge
 * Both carry text_len == 0 — see "Coalescing rules" below for why that
 * alone guarantees they're never merged into a surrounding group.
 *
 * Coalescing rules:
 *   • Sequential INSERT at the same row, adjacent columns → one entry.
 *     Grows FORWARD: each push's start col must equal the running
 *     h->last_col_end; new text is appended, start col never moves.
 *   • Sequential DELETE_FWD at the same (row, col) → one entry. Delete
 *     doesn't move the caret, so repeated presses hit the same col —
 *     also grows forward (appended), start col never moves.
 *   • Sequential DELETE_BACK (Backspace) at adjacent, DECREASING columns
 *     → one entry. Backspace moves the caret left each press, so this
 *     grows BACKWARD: a new push coalesces when its END (col + text_len)
 *     lands exactly on the recorded entry's current START (prev->col).
 *     The merge prepends (not appends) the new text and moves prev->col
 *     left to match; prev->caret_before keeps pointing at the caret
 *     position before the FIRST Backspace of the run.
 *   • ENTER / MERGE: never coalesced (text_len == 0 skips the whole
 *     coalescing check in brd_history_push).
 *
 * All three coalescing cases still respect `sealed` and only ever merge
 * with an entry on the SAME row.
 *
 * Sealing: brd_history_seal() marks the current top entry so the next
 * push starts a new group. The platform calls seal on cursor movement,
 * Insert/Overwrite toggle, and an inactivity timer.
 *
 * Explicit groups (begin_group/end_group): bracket a run of pushes (any
 * mix of types) so brd_doc_undo()/brd_doc_redo() walk the WHOLE run in
 * one logical undo/redo action while still applying each underlying op
 * with its own per-type logic. Groups nest; only the outermost pair
 * marks anything; end_group() also seals.
 *
 * Range-annotated groups (begin_group_range): begin_group() plus a range
 * [r0,c0)..(r1,c1] and the group's forward direction (is_insert),
 * stashed on the group's first entry. The platform uses it to send ONE
 * combined cross-pane notification for the whole group instead of one
 * per underlying step (a profiled O(n²) trap in the prototype when
 * Ctrl+A→Del notified a sibling pane 300 times).
 */

typedef enum {
    BRD_OP_INSERT      = 0,
    BRD_OP_DELETE_FWD  = 1,
    BRD_OP_DELETE_BACK = 2,
    BRD_OP_ENTER       = 3,   /* line split. text_len == 0 — never
                               * coalesced; undo/redo re-run split/merge
                               * from (row, col) alone. */
    BRD_OP_MERGE       = 4,   /* line merge. text_len == 0. Mirror of
                               * ENTER: undo re-splits using (row, col,
                               * merge_head_eol); redo re-merges. */
} BrdOpType;

typedef struct {
    BrdOpType  type;
    int        row, col;             /* logical start, col = byte offset */
    void     **text_handle;          /* flo_pool → uint8_t* payload      */
    uint32_t   text_len;             /* payload bytes                    */
    int        caret_row_before, caret_col_before;
    int        caret_row_after,  caret_col_after;
    bool       sealed;               /* next push starts a new group     */
    BrdEol     merge_head_eol;       /* BRD_OP_MERGE only: the head's EOL
                                       * before the merge — the one value
                                       * split_line_at cannot recover
                                       * from current state. */
    bool       group_start;          /* first op of an explicit group (or
                                       * a standalone 1-op group); undo
                                       * stops popping right after it. */
    bool       has_range;            /* group_start op created via
                                       * begin_group_range(); the range_*
                                       * fields below are valid then. */
    int        range_row0, range_col0, range_row1, range_col1;
    bool       range_is_insert;      /* group's forward direction; undo is
                                       * the OPPOSITE, redo matches. */
} BrdUndoOp;

typedef struct {
    BrdUndoOp *ops;         /* malloc'd array                    */
    int        count;       /* total entries (including redo)    */
    int        capacity;
    int        pos;         /* ops[0..pos-1] = undo; [pos..] = redo */
    int        last_row;
    int        last_col_end;  /* first col NOT covered by last op */
    BrdOpType  last_type;
    int        group_depth;
    bool       group_marked;
    bool       pending_range;
    int        pending_row0, pending_col0, pending_row1, pending_col1;
    bool       pending_is_insert;
} BrdHistory;

void brd_history_init(BrdHistory *h);
void brd_history_free(FloPool *pool, BrdHistory *h);

/* Prevent the next push from merging with the previous entry. */
void brd_history_seal(BrdHistory *h);

void brd_history_begin_group(BrdHistory *h);
void brd_history_end_group(BrdHistory *h);

void brd_history_begin_group_range(BrdHistory *h, int r0, int c0, int r1, int c1,
                                    bool is_insert);

/* Push an operation, coalescing if possible.
 * text is copied into the pool; it must not point into the pool. */
bool brd_history_push(FloPool     *pool,
                       BrdHistory  *h,
                       BrdOpType    type,
                       int row, int col,
                       const uint8_t *text, uint32_t text_len,
                       int caret_rb, int caret_cb,
                       int caret_ra, int caret_ca);

bool brd_history_push_merge(FloPool *pool, BrdHistory *h,
                             int row, int col, BrdEol restore_head_eol,
                             int caret_rb, int caret_cb,
                             int caret_ra, int caret_ca);

/* Pop the last undoable entry into *out. Returns false when empty. */
bool brd_history_undo(BrdHistory *h, BrdUndoOp *out);

/* Restore the last redoable entry into *out. Returns false when empty. */
bool brd_history_redo(BrdHistory *h, BrdUndoOp *out);

/* Call AFTER brd_history_redo(): true when the redone group is complete
 * (nothing left to redo, or the next op starts a new group). */
bool brd_history_redo_group_boundary(const BrdHistory *h);
