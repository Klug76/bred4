#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "flo_pool.h"
#include "brd_file.h"   /* BrdEol — used by BRD_OP_MERGE undo restoration */
#include "brd_assert.h"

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
 *
 * Selection snapshots: begin_group_range() also carries the pane's
 * selection+caret BEFORE the edit; it lands on the group's first entry
 * (the one undo completes on). set_group_post() attaches the state AFTER
 * a group to its last entry (the one redo completes on) — only commands
 * that keep a selection alive call it. Both are value structs; history
 * stays write-only at edit time (unlike per-traversal relinking).
 *
 * State ids: every push assigns the entry an id of the content state
 * AFTER it (BrdUndoOp.state_id); coalescing refreshes the id of the entry
 * it merges into. Ids are never reused: a new edit after undo gets a fresh
 * one. The current state id is the entry at pos - 1 (0 at pos == 0), so
 * undo/redo move it without touching the entries. The dirty rule compares
 * it with the saved/loaded baseline; no content comparison or hashing.
 */

/* Opaque pane state snapshot. Core only copies and zeroes it; the
 * platform encodes/decodes its own view geometry. 52 bytes matches the
 * platform snapshot layout; the op carries two of them. */
#define BRD_SEL_SNAP_BYTES 52

typedef struct {
    uint8_t data[BRD_SEL_SNAP_BYTES];
} BrdOpSelSnap;

BRD_STATIC_ASSERT(sizeof(BrdOpSelSnap) == BRD_SEL_SNAP_BYTES,
                  "BrdOpSelSnap must stay the platform snapshot size");

typedef enum {
    BRD_OP_INSERT      = 0,
    BRD_OP_DELETE_FWD  = 1,
    BRD_OP_DELETE_BACK = 2,
    BRD_OP_ENTER       = 3,   /* line split. text_len == 0 — never
                               * coalesced; undo re-merges, redo re-splits
                               * with the recorded head_eol. */
    BRD_OP_MERGE       = 4,   /* line merge. text_len == 0. Mirror of
                               * ENTER: undo re-splits using (row, col,
                               * head_eol); redo re-merges. */
    BRD_OP_DELETE_RANGE = 5,  /* bulk delete of a stream range (possibly
                               * many lines). text_len = blob payload;
                               * undo re-inserts it, redo re-deletes. */
    BRD_OP_INSERT_RANGE = 6,  /* bulk insert of the same piece format at
                               * (row, col) — the paste fast path (one
                               * tail copy instead of a split per line).
                               * undo re-deletes the inserted range,
                               * redo re-inserts it. */
    BRD_OP_PREFIX_RANGE = 7,  /* bulk line-prefix edit over [row, row1]:
                               * prefix_insert=true  — a tab or the tab
                               *   width in spaces inserted at col 0 of
                               *   every row (payload: those bytes);
                               * prefix_insert=false — per-row leading
                               *   whitespace removed (payload: counts +
                               *   removed bytes).
                               * One undo action for the whole range. */
    BRD_OP_REPLACE_SERIES = 8,/* replace-all: sorted per-line span
                               * replacements, line count unchanged.
                               * Payload: u32 count, u32 rep_len,
                               * count quads {row, col_before, old_len,
                               * new_len, col_after}, rep bytes, old
                               * bytes concatenated. Undo restores the
                               * old spans; redo re-applies. One undo
                               * action, one content_version. */
    BRD_OP_REPLACE_SPANS  = 9,/* same payload layout, but rep_len is the
                               * TOTAL replacement length and every quad's
                               * new_len bytes are stored in span order.
                               * Block edits (delete/typing over a cell
                               * rectangle) use one such op. */
    BRD_OP_REPLACE_BLOCK = 10,/* multi-line replace-all: consecutive matched
                               * rows are rebuilt as whole lines in one
                               * bulk, so the line count changes per run.
                               * Payload: run quads + old/new line lists
                               * (see brd_series.h). Undo restores the old
                               * lines, redo the new ones. */
} BrdOpType;

typedef struct {
    BrdOpType  type;
    int        row, col;             /* logical start, col = byte offset */
    void     **text_handle;          /* flo_pool → uint8_t* payload      */
    uint32_t   text_len;             /* payload bytes                    */
    int        caret_row_before, caret_col_before;
    int        caret_row_after,  caret_col_after;
    bool       sealed;               /* next push starts a new group     */
    BrdEol     head_eol;             /* BRD_OP_MERGE: the head's EOL before
                                       * the merge; BRD_OP_ENTER: the EOL the
                                       * split applied. The one value
                                       * split_line_at cannot recover from
                                       * current state. */
    bool       group_start;          /* first op of an explicit group (or
                                       * a standalone 1-op group); undo
                                       * stops popping right after it. */
    bool       has_range;            /* group_start op created via
                                       * begin_group_range(); the range_*
                                       * fields below are valid then. */
    int        range_row0, range_col0, range_row1, range_col1;
    bool       range_is_insert;      /* group's forward direction; undo is
                                       * the OPPOSITE, redo matches. */
    BrdOpSelSnap pre_sel;            /* pane state before the edit;
                                       * undo restores it when has_sel */
    BrdOpSelSnap post_sel;           /* pane state after the edit (set by
                                       * set_group_post); redo restores it
                                       * when has_sel */
    int        row1;                 /* BRD_OP_PREFIX_RANGE: last row      */
    bool       prefix_insert;        /* BRD_OP_PREFIX_RANGE: indent vs
                                       * outdent                           */
    uint8_t    prefix_len;           /* BRD_OP_PREFIX_RANGE insert: bytes
                                       * put at col 0 of every row          */
    uint64_t   state_id;             /* content state AFTER this entry;
                                      * refreshed when a push coalesces     */
} BrdUndoOp;

/* Byte cap for the entry store (payloads live in the doc pool and are
 * bounded by its pressure trim; the table of chunk pointers is not
 * counted, which leaves under 1 KiB of slack). brd_history_init()
 * stamps it; the doc-level tests override it with
 * brd_doc_debug_set_history_cap(). */
#define BRD_HIST_BYTES_MAX (32u * 1024u * 1024u)

/* Entries live in fixed chunks reached through the pointer table.
 * Trimming from the bottom only advances `head` and releases whole
 * chunks, so entries are never copied and an entry pointer stays valid
 * until its chunk is released (trim, redo-tail release, free).
 * 1024 entries keep a fresh chunk near 200 KiB: Windows commits and
 * zeroes the whole chunk on the first push (memo/facts-windows.md),
 * macOS/Linux fault the pages in lazily. */
#define HIST_CHUNK_OPS 1024

typedef struct {
    BrdUndoOp op[HIST_CHUNK_OPS];
} BrdHistChunk;

typedef struct {
    BrdHistChunk **chunks;  /* malloc'd table of chunk pointers  */
    int        chunk_count;
    int        head;        /* logical 0 = chunks[0].op[head]     */
    int        count;       /* total entries (including redo)    */
    uint64_t   max_bytes;   /* cap for the chunk storage         */
    int        pos;         /* [0..pos-1] = undo; [pos..] = redo  */
    uint64_t   state_seq;   /* monotonic state id generator; 0 = none */
    uint64_t   base_state_id; /* content state at pos 0 after a trim */
    uint64_t   payload_bytes; /* live payload bytes in the pool     */
    uint32_t   trimmed_groups;
    int        last_row;
    int        last_col_end;  /* first col NOT covered by last op */
    BrdOpType  last_type;
    int        group_depth;
    bool       group_marked;
    bool       pending_range;
    int        pending_row0, pending_col0, pending_row1, pending_col1;
    bool       pending_is_insert;
    bool       pending_pre_set;
    BrdOpSelSnap pending_pre;
} BrdHistory;

void brd_history_init(BrdHistory *h);
void brd_history_free(FloPool *pool, BrdHistory *h);

/* Entry accessors: `i` is a logical index in [0, count); brd_history_top
 * is the entry at pos - 1. Pointers stay valid until the entry's whole
 * chunk is released. */
BrdUndoOp       *brd_history_op(BrdHistory *h, int i);
const BrdUndoOp *brd_history_op_const(const BrdHistory *h, int i);
BrdUndoOp       *brd_history_top(BrdHistory *h);

/* Would `extra` further entries fit under max_bytes? The doc-level budget
 * asks the store instead of knowing its geometry. */
bool brd_history_fits(const BrdHistory *h, int extra);

/* Minimal number of front entries to cut so that `extra` further entries
 * fit; zero when they already fit. The caller turns it into a
 * group-boundary cut. */
int  brd_history_trim_need(const BrdHistory *h, int extra);

/* Bytes held by the entry chunks: the budget unit, so the test
 * `heap_bytes <= max_bytes` is the same test the cap makes. The pointer
 * table is O(chunk_count) and stays outside the cap. */
uint64_t brd_history_heap_bytes(const BrdHistory *h);

/* Drop whole groups [0, cut) from the bottom. `cut` must be a group
 * boundary and must not pass `pos` or the open group; the caller owns
 * those rules. Frees their pool payloads and moves base_state_id to the
 * state after the last removed op. Returns the number of groups. */
int  brd_history_trim_to(FloPool *pool, BrdHistory *h, int cut);

/* Prevent the next push from merging with the previous entry. */
void brd_history_seal(BrdHistory *h);

void brd_history_begin_group(BrdHistory *h);
/* Same as begin_group, plus a pre-edit pane snapshot for undo restore.
 * Use when the group needs no compact range. */
void brd_history_begin_group_pre(BrdHistory *h, const BrdOpSelSnap *pre);
void brd_history_end_group(BrdHistory *h);

/* Drop the redo tail ([pos..count-1]), freeing its pool payloads. The
 * caller has already undone the entry it wants to forget (a canceled
 * transaction) and must not leave it redoable. Call with no open group. */
void brd_history_discard_redo(FloPool *pool, BrdHistory *h);

void brd_history_begin_group_range(BrdHistory *h, int r0, int c0, int r1, int c1,
                                   bool is_insert, const BrdOpSelSnap *pre);

/* Attach the pane state AFTER the just-closed group to its last entry
 * (call after end_group); redo restores it. NULL or has_sel == false:
 * redo keeps falling back to clear. */
void brd_history_set_group_post(BrdHistory *h, const BrdOpSelSnap *post);

/* Push an operation, coalescing if possible.
 * text is copied into the pool; it must not point into the pool.
 *
 * Production goes through brd_history_prepare_plan/brd_history_push_plan;
 * this unprepared entry point is a test seam. A caller here reserves
 * capacity first (brd_history_reserve) and pushes only after its document
 * change. A push without the reserved capacity is a contract violation —
 * the array growth failure reports OOM and aborts. */
void brd_history_push(FloPool     *pool,
                      BrdHistory  *h,
                      BrdOpType    type,
                      int row, int col,
                      const uint8_t *text, uint32_t text_len,
                      int caret_rb, int caret_cb,
                      int caret_ra, int caret_ca);

/* Make room for `n` further pushes without allocating. A mutating caller
 * reserves before its first change, so the trailing push cannot fail and
 * the edit never lands without its undo entry. */
bool brd_history_reserve(BrdHistory *h, int n);

/* ── Prepared pushes (prepare/commit edit paths) ──────────────────────
 * prepare_plan allocates/reserves everything a push sequence needs without
 * changing the history; push_plan only links and copies. A failed prepare
 * leaves the history untouched (prep_abort releases its resources).
 * `begin_group` mirrors a brd_history_begin_group() that will run before
 * the pushes: at depth 0 it seals the previous entry, so the first push
 * cannot coalesce with it. */

#define BRD_HIST_PLAN_MAX 2

typedef struct {
    BrdOpType      type;
    int            row, col;
    const uint8_t *text;
    uint32_t       text_len;
    int            caret_rb, caret_cb, caret_ra, caret_ca;
} BrdHistPush;

typedef struct {
    void    **handle;     /* new payload block; NULL when coalescing  */
    bool      coalesce;
    int       prev_index; /* entry the push coalesces into            */
    uint32_t  old_len;    /* prev->text_len before the reserve        */
} BrdHistPrep;

typedef struct {
    BrdHistPrep item[BRD_HIST_PLAN_MAX];
    int         count;
} BrdHistPlan;

bool brd_history_prepare_plan(FloPool *pool, BrdHistory *h,
                              const BrdHistPush *pushes, int n,
                              bool begin_group, BrdHistPlan *plan);
void brd_history_push_plan(FloPool *pool, BrdHistory *h,
                           const BrdHistPush *pushes, int n,
                           const BrdHistPlan *plan);
void brd_history_prep_abort(FloPool *pool, BrdHistory *h, BrdHistPlan *plan);

void brd_history_push_merge(FloPool *pool, BrdHistory *h,
                            int row, int col, BrdEol restore_head_eol,
                            int caret_rb, int caret_cb,
                            int caret_ra, int caret_ca);

void brd_history_push_enter(FloPool *pool, BrdHistory *h,
                            int row, int col, BrdEol head_eol,
                            int caret_rb, int caret_cb,
                            int caret_ra, int caret_ca);

/* Pop the last undoable entry into *out. Returns false when empty. */
bool brd_history_undo(BrdHistory *h, BrdUndoOp *out);

/* Restore the last redoable entry into *out. Returns false when empty. */
bool brd_history_redo(BrdHistory *h, BrdUndoOp *out);

/* Return the entry handed out by the last undo/redo back to the stack:
 * call when the APPLY failed after the pop, so the operation stays
 * reachable (the failed apply must not have modified the document). */
void brd_history_undo_restore(BrdHistory *h);
void brd_history_redo_restore(BrdHistory *h);

/* Call AFTER brd_history_redo(): true when the redone group is complete
 * (nothing left to redo, or the next op starts a new group). */
bool brd_history_redo_group_boundary(const BrdHistory *h);
