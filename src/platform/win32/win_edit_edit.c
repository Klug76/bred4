#include "win_edit_internal.h"
#include "core/brd_search.h"

static void word_move(EditState *st, int dir, int *row, int *col);

/* ── deletion of a stream selection (assume an outer undo group) ───── */

/* notify helpers are defined after after_edit; declared here because
 * delete_selection notifies first */
static void notify_doc_changed(EditState *st, const BrdEditInfo *ei);
static BrdEditInfo range_ei(int r0, int c0, int r1, int c1, bool is_insert);
static BrdEditInfo range_ei_len(int r0, int c0, int r1, int c1,
                                bool is_insert, uint32_t old_len,
                                uint32_t new_len);
static bool range_delete_bytes(const BrdEditInfo *del_ei, uint32_t *out_len);
static bool range_insert_bytes(const BrdEditInfo *ins_ei, uint32_t *out_len);
static BrdEditInfo range_delete_ei(int r0, int c0, int r1, int c1,
                                   const BrdEditInfo *del_ei);
static bool acc_step_delta(const BrdEditInfo *ei, uint32_t *old_len,
                           uint32_t *new_len);

/* The merged end column must be snapshotted BEFORE the merge loop —
 * line lengths change under it (prototype trap #8). Returns false when
 * the document edit was refused; the selection then stays as it was. */
static bool delete_selection_ops(EditState *st, BrdEditInfo *out_ei)
{
    BrdView *v = &st->view;
    int r0 = v->sel_row0, c0 = v->sel_col0;
    int r1 = v->sel_row1, c1 = v->sel_col1;

    BrdEditInfo ei;
    note_cell_at(st, r0, (uint32_t)c0);
    note_cell_at(st, r1, (uint32_t)c1);
    if (!brd_doc_delete_range(v->doc, r0, c0, r1, c1, &ei)) {
        win_log(WIN_LOG_ERROR, "delete selection: edit failed");
        return false;
    }
    if (out_ei) *out_ei = ei;
    v->caret_row  = r0;
    v->caret_col  = c0;
    v->caret_cell = -1;
    brd_view_clear_selection(v);
    return true;
}

static void stream_sel_to_range(BrdView *v, int *r0, int *c0, int *r1, int *c1)
{
    *r0 = v->sel_row0; *c0 = v->sel_col0;
    *r1 = v->sel_row1; *c1 = v->sel_col1;
}

static bool delete_selection(EditState *st)
{
    LARGE_INTEGER ptc = { 0 };
    int prof = win_log_prof();
    if (prof) QueryPerformanceCounter(&ptc);
    BrdDoc *doc = st->view.doc;
    int r0, c0, r1, c1;
    stream_sel_to_range(&st->view, &r0, &c0, &r1, &c1);
    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_range(doc, r0, c0, r1, c1, false, &pre);
    BrdEditInfo del_ei;
    bool ok = delete_selection_ops(st, &del_ei);
    brd_doc_end_group(doc);
    if (!ok) return false;
    BrdEditInfo rei = range_delete_ei(r0, c0, r1, c1, &del_ei);
    wrap_note_edit(st, &rei);
    notify_doc_changed(st, &rei);
    if (prof)
        win_log(WIN_LOG_INFO, "prof: delete_selection %.1f ms",
                win_log_prof_ms(ptc));
    return true;
}

/* ── tail of an edit ───────────────────────────────────────────────── */

static void after_edit(EditState *st, int new_row, int new_col)
{
    LARGE_INTEGER ptc = { 0 };
    int prof = win_log_prof();
    if (prof) QueryPerformanceCounter(&ptc);
    set_caret(st, new_row, new_col, true);
    finish_caret(st);
    if (prof)
        win_log(WIN_LOG_INFO, "prof: after_edit %.1f ms",
                win_log_prof_ms(ptc));
}

/* ── cross-pane doc-change notification (split) ─────────────────────── */

/* SYNCHRONOUS: the parent forwards the stack pointer to the sibling
 * panes; PostMessage would be use-after-free. */
static void notify_doc_changed(EditState *st, const BrdEditInfo *ei)
{
    SendMessageW(GetParent(st->self), BRED4WM_DOC_CHANGED,
                 (WPARAM)st->self, (LPARAM)ei);
}

/* One range-shaped notification for a whole range multi-step edit. On a
 * zero-row range the sign of delta_cols carries the direction (delete
 * keeps it negative, insert never negative) because delta_rows carries
 * nothing; brd_view_apply_edit reads it as the discriminator. Byte
 * lengths travel in range_* only — never in delta_cols. */
static BrdEditInfo range_ei(int r0, int c0, int r1, int c1, bool is_insert)
{
    BrdEditInfo ei = {
        .row        = r0,
        .col        = c0,
        .delta_rows = is_insert ? (r1 - r0) : -(r1 - r0),
        .delta_cols = is_insert ? 1 : -1,
        .split_col  = c1,
        .is_range   = true,
    };
    return ei;
}

static BrdEditInfo range_ei_len(int r0, int c0, int r1, int c1,
                                bool is_insert, uint32_t old_len,
                                uint32_t new_len)
{
    BrdEditInfo ei = range_ei(r0, c0, r1, c1, is_insert);
    ei.range_len_known = true;
    ei.range_old_len   = old_len;
    ei.range_new_len   = new_len;
    return ei;
}

/* Byte length of a same-row delete reported by brd_doc_delete_range;
 * false when the edit spanned rows (structural notification). */
static bool range_delete_bytes(const BrdEditInfo *del_ei, uint32_t *out_len)
{
    if (del_ei->delta_rows != 0 || del_ei->delta_cols >= 0) return false;
    *out_len = (uint32_t)(-del_ei->delta_cols);
    return true;
}

/* Same for a bulk insert: single-piece blobs stay on one row. */
static bool range_insert_bytes(const BrdEditInfo *ins_ei, uint32_t *out_len)
{
    if (ins_ei->delta_rows != 0 || ins_ei->delta_cols <= 0) return false;
    *out_len = (uint32_t)ins_ei->delta_cols;
    return true;
}

static BrdEditInfo range_delete_ei(int r0, int c0, int r1, int c1,
                                   const BrdEditInfo *del_ei)
{
    uint32_t old_len = 0;
    if (range_delete_bytes(del_ei, &old_len))
        return range_ei_len(r0, c0, r1, c1, false, old_len, 0);
    return range_ei(r0, c0, r1, c1, false);
}

/* Net effect of a group that stopped midway: only the rows that actually
 * moved. A delete leaves its tail at col 0; an insert tail sits on the
 * last successful caret column. */
static BrdEditInfo applied_group_ei(int r0, int c0, int before, int after,
                                    bool planned_insert, int tail_col)
{
    int actual = after - before;
    if (actual < 0)
        return range_ei(r0, c0, r0 - actual, 0, false);
    if (actual > 0)
        return range_ei(r0, c0, r0 + actual, tail_col, true);
    return range_ei(r0, c0, r0, c0, planned_insert);
}

/* ── edit transaction ──────────────────────────────────────────────── */

/* Common prologue/epilogue of a multi-step command: one history group,
 * one delete note, one insert note, one notification batch. The caller
 * keeps its own prologue (drop_block, row validation) and the edit itself. */
typedef struct {
    EditState   *st;
    BrdDoc      *doc;
    BrdOpSelSnap pre;
    BrdEditInfo  del_ei;
    BrdEditInfo  del_note;
    int          r0, c0, r1, c1;
    bool         had_sel;
    bool         group_open;
    bool         del_note_valid;
} EditTxn;

static void edit_txn_begin(EditTxn *tx, EditState *st, BrdOpSelSnap pre,
                           bool range_group, bool open_group)
{
    memset(tx, 0, sizeof(*tx));
    tx->st = st;
    tx->doc = st->view.doc;
    tx->pre = pre;
    BrdView *v = &st->view;
    tx->had_sel = v->has_selection;
    if (tx->had_sel) {
        stream_sel_to_range(v, &tx->r0, &tx->c0, &tx->r1, &tx->c1);
    } else {
        tx->r0 = tx->r1 = v->caret_row;
        tx->c0 = tx->c1 = v->caret_col;
    }
    if (open_group) {
        if (range_group)
            brd_doc_begin_group_range(tx->doc, tx->r0, tx->c0, tx->r1, tx->c1,
                                      true, &tx->pre);
        else
            brd_doc_begin_group_pre(tx->doc, &tx->pre);
        tx->group_open = true;
    }
}

static bool edit_txn_delete(EditTxn *tx)
{
    return !tx->had_sel || delete_selection_ops(tx->st, &tx->del_ei);
}

static void edit_txn_end(EditTxn *tx)
{
    if (!tx->group_open) return;
    brd_doc_end_group(tx->doc);
    tx->group_open = false;
}

static void edit_txn_note_delete(EditTxn *tx)
{
    if (!tx->had_sel) return;
    tx->del_note = range_delete_ei(tx->r0, tx->c0, tx->r1, tx->c1,
                                   &tx->del_ei);
    wrap_note_edit(tx->st, &tx->del_note);
    tx->del_note_valid = true;
}

static void edit_txn_finish(EditTxn *tx, const BrdEditInfo *ins_note,
                            int nr, int nc, bool post_sel)
{
    if (ins_note) wrap_note_edit(tx->st, ins_note);
    after_edit(tx->st, nr, nc);
    if (post_sel) {
        BrdOpSelSnap post = sel_snap_of(tx->st);
        brd_doc_group_post_sel(tx->doc, &post);
    }
    if (tx->del_note_valid) notify_doc_changed(tx->st, &tx->del_note);
    if (ins_note) notify_doc_changed(tx->st, ins_note);
}

/* ── typing ────────────────────────────────────────────────────────── */

void type_cp(EditState *st, uint32_t cp)
{
    LARGE_INTEGER ptc = { 0 };
    int prof = win_log_prof();
    if (prof) QueryPerformanceCounter(&ptc);
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;
    drop_block(st);

    int row = v->caret_row, col = v->caret_col;
    BrdEditInfo ei;
    int nr = row, nc = col;
    bool ok;
    LARGE_INTEGER pins = { 0 };
    note_caret_cell(st);

    EditTxn tx;
    edit_txn_begin(&tx, st, sel_snap_of(st), true, v->has_selection);
    if (tx.had_sel) {
        bool del_ok = edit_txn_delete(&tx);
        if (del_ok) {
            row = v->caret_row;
            col = v->caret_col;
            if (v->overwrite)
                ok = brd_doc_overwrite_cp(doc, row, col, cp, &ei, &nr, &nc);
            else
                ok = brd_doc_insert_cp(doc, row, col, cp, &ei, &nr, &nc);
        } else {
            ok = false;
        }
        edit_txn_end(&tx);
        if (!del_ok) return;
    } else if (v->overwrite) {
        if (prof) QueryPerformanceCounter(&pins);
        ok = brd_doc_overwrite_cp(doc, row, col, cp, &ei, &nr, &nc);
        if (prof)
            win_log(WIN_LOG_INFO, "prof: insert %.1f ms",
                    win_log_prof_ms(pins));
    } else {
        if (prof) QueryPerformanceCounter(&pins);
        ok = brd_doc_insert_cp(doc, row, col, cp, &ei, &nr, &nc);
        if (prof)
            win_log(WIN_LOG_INFO, "prof: insert %.1f ms",
                    win_log_prof_ms(pins));
    }
    if (!ok) {
        win_log(WIN_LOG_ERROR, "type: edit failed");
        if (tx.had_sel) {
            /* the selection delete landed, the insert did not: report
             * what really changed (multi-step rollback is out of scope) */
            edit_txn_note_delete(&tx);
            edit_txn_finish(&tx, NULL, v->caret_row, v->caret_col, false);
        }
        return;
    }
    edit_txn_note_delete(&tx);
    edit_txn_finish(&tx, &ei, nr, nc, false);
    if (prof)
        win_log(WIN_LOG_INFO, "prof: type_cp %.1f ms", win_log_prof_ms(ptc));
}

void type_enter(EditState *st)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;
    drop_block(st);

    int row = v->caret_row, col = v->caret_col;
    BrdEditInfo ei;
    int nr = row, nc = col;
    bool ok;
    note_caret_cell(st);

    EditTxn tx;
    edit_txn_begin(&tx, st, sel_snap_of(st), true, v->has_selection);
    if (tx.had_sel) {
        bool del_ok = edit_txn_delete(&tx);
        if (del_ok)
            ok = brd_doc_enter(doc, v->caret_row, v->caret_col, &ei, &nr, &nc);
        else
            ok = false;
        edit_txn_end(&tx);
        if (!del_ok) return;
    } else {
        ok = brd_doc_enter(doc, row, col, &ei, &nr, &nc);
    }
    if (!ok) {
        win_log(WIN_LOG_ERROR, "enter: edit failed");
        if (tx.had_sel) {
            edit_txn_note_delete(&tx);
            edit_txn_finish(&tx, NULL, v->caret_row, v->caret_col, false);
        }
        return;
    }
    edit_txn_note_delete(&tx);
    edit_txn_finish(&tx, &ei, nr, nc, false);
}

/* A stream selection that ends at col 0 covers whole rows but not the row
 * holding the caret. */
static void stream_selected_rows(const BrdView *v, int *r0, int *r1)
{
    *r0 = v->sel_row0;
    *r1 = (v->sel_col1 > 0) ? v->sel_row1 : v->sel_row1 - 1;
    if (*r1 < *r0) *r1 = *r0;
}

/* Tab over a multi-line selection indent every touched row; Shift+Tab
 * outdents them. One bulk doc op, one history entry, one notification. */
static void indent_lines(EditState *st, bool outdent)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;
    drop_block(st);

    int r0, r1;
    if (v->has_selection && v->sel_mode == BRD_SEL_STREAM) {
        stream_selected_rows(v, &r0, &r1);
    } else {
        r0 = r1 = v->caret_row;
    }

    if (outdent) {
        bool any = false;
        for (int r = r0; r <= r1 && !any; r++) {
            BrdLineBytes lb = brd_doc_line_bytes(doc, r);
            if (lb.len > 0 && (lb.ptr[0] == 0x09 || lb.ptr[0] == 0x20))
                any = true;
        }
        if (!any) return;
    }

    int n = r1 - r0 + 1;
    int8_t *deltas = (int8_t *)malloc((size_t)n);
    if (!deltas) {
        brd_oom_report("malloc", "win_edit.indent.deltas", (size_t)n, NULL);
        return;
    }

    int caret_row = v->caret_row, caret_col = v->caret_col;
    BrdEditInfo ei;
    EditTxn tx;
    edit_txn_begin(&tx, st, sel_snap_of(st), false, true);
    bool ok = brd_doc_indent_range(doc, r0, r1, outdent,
                                   caret_row, caret_col, deltas, &ei);
    edit_txn_end(&tx);
    if (!ok) {
        win_log(WIN_LOG_ERROR, "%s: edit failed", outdent ? "outdent" : "indent");
        free(deltas);
        return;
    }

    if (st->anchor_row >= r0 && st->anchor_row <= r1) {
        int arow = st->anchor_row;
        int acol = st->anchor_col + deltas[arow - r0];
        int len = (int)brd_doc_line_len(doc, arow);
        if (acol < 0) acol = 0;
        if (acol > len) acol = len;
        st->anchor_col = acol;
    }
    brd_view_shift_rows(v, r0, r1, deltas);
    edit_txn_finish(&tx, &ei, v->caret_row, v->caret_col, true);
    free(deltas);
}

void handle_tab(EditState *st, bool shift)
{
    BrdView *v = &st->view;
    if (shift) {
        indent_lines(st, true);
        return;
    }
    if (v->has_selection && v->sel_mode == BRD_SEL_STREAM
        && v->sel_row0 != v->sel_row1) {
        indent_lines(st, false);
        return;
    }
    type_cp(st, 0x09);
}

/* ── backspace / delete ────────────────────────────────────────────── */

static void backspace(EditState *st)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    if (v->sel_mode == BRD_SEL_BLOCK) drop_block(st);
    note_caret_cell(st);

    if (v->has_selection) {
        if (!delete_selection(st)) return;
        after_edit(st, v->caret_row, v->caret_col);
        return;
    }

    int row = v->caret_row, col = v->caret_col;
    if (row == 0 && col == 0) return;

    int count;
    if (col == 0) {
        count = 1;                     /* brd_doc_backspace merges at col 0 */
    } else {
        count = col - st->vt->col_step(st->renderer, v, row, col, -1);
        if (count < 1) count = 1;
    }

    BrdEditInfo ei;
    int nr, nc;
    if (!brd_doc_backspace(doc, row, col, count, &ei, &nr, &nc)) {
        win_log(WIN_LOG_ERROR, "backspace: edit failed");
        return;
    }
    wrap_note_edit(st, &ei);
    after_edit(st, nr, nc);
    notify_doc_changed(st, &ei);
}

static void delete_fwd(EditState *st)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    if (v->sel_mode == BRD_SEL_BLOCK) drop_block(st);
    note_caret_cell(st);

    if (v->has_selection) {
        if (!delete_selection(st)) return;
        after_edit(st, v->caret_row, v->caret_col);
        return;
    }

    int row = v->caret_row, col = v->caret_col;
    if (col >= (int)caret_line_len(st) && row >= v->doc->line_count - 1)
        return;

    int count;
    if (col >= (int)brd_doc_line_len(doc, row)) {
        count = 1;                     /* delete_fwd at EOL merges */
    } else {
        count = st->vt->col_step(st->renderer, v, row, col, +1) - col;
        if (count < 1 && wrap_on(st)) {
            /* the caret sits at a visual row end: the next cluster starts
             * at the same byte, invisible to a within-row step */
            uint32_t cell = brd_grid_cell_of_col(doc, row, (uint32_t)col);
            BrdLineBytes lb = brd_doc_line_bytes(doc, row);
            BrdCluster cl;
            if (lb.ptr && brd_cluster_next(lb.ptr, lb.len, (uint32_t)col,
                                           BRD_TAB_SIZE, cell, &cl))
                count = (int)cl.byte_len;
        }
        if (count < 1) count = 1;
    }

    BrdEditInfo ei;
    if (!brd_doc_delete_fwd(doc, row, col, count, &ei)) {
        win_log(WIN_LOG_ERROR, "delete: edit failed");
        return;
    }
    wrap_note_edit(st, &ei);
    after_edit(st, row, col);
    notify_doc_changed(st, &ei);
}

/* Ctrl+Backspace / Ctrl+Del: remove what ONE word-move press crosses
 * (byte-run boundary of brd_word); a selection wins like plain Del. */
static void delete_word(EditState *st, bool fwd)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    if (v->sel_mode == BRD_SEL_BLOCK) drop_block(st);
    note_caret_cell(st);

    if (v->has_selection) {
        if (!delete_selection(st)) return;
        after_edit(st, v->caret_row, v->caret_col);
        return;
    }

    int row = v->caret_row, col = v->caret_col;
    int trow = row, tcol = col;
    word_move(st, fwd ? +1 : -1, &trow, &tcol);

    BrdEditInfo ei;
    int nr, nc;
    bool ok;
    if (trow == row) {
        int count = fwd ? tcol - col : col - tcol;
        if (count < 1) return;
        if (fwd) {
            ok = brd_doc_delete_fwd(doc, row, col, count, &ei);
            if (!ok) {
                win_log(WIN_LOG_ERROR, "delete word: edit failed");
                return;
            }
            wrap_note_edit(st, &ei);
            after_edit(st, row, col);
            notify_doc_changed(st, &ei);
        } else {
            ok = brd_doc_backspace(doc, row, col, count, &ei, &nr, &nc);
            if (!ok) {
                win_log(WIN_LOG_ERROR, "delete word: edit failed");
                return;
            }
            wrap_note_edit(st, &ei);
            after_edit(st, nr, nc);
            notify_doc_changed(st, &ei);
        }
    } else if (fwd) {
        ok = brd_doc_delete_fwd(doc, row, col, 1, &ei);
        if (!ok) {
            win_log(WIN_LOG_ERROR, "delete word: edit failed");
            return;
        }
        wrap_note_edit(st, &ei);
        after_edit(st, row, col);
        notify_doc_changed(st, &ei);
    } else {
        ok = brd_doc_backspace(doc, row, 0, 1, &ei, &nr, &nc);
        if (!ok) {
            win_log(WIN_LOG_ERROR, "delete word: edit failed");
            return;
        }
        wrap_note_edit(st, &ei);
        after_edit(st, nr, nc);
        notify_doc_changed(st, &ei);
    }
}

/* Ctrl+Y: delete whole lines. STREAM selection → its rows; last line of
 * the document only clears (its EOL has no successor to merge with). */
static void delete_line(EditState *st)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    BrdOpSelSnap pre = sel_snap_of(st);   /* before any drop/clear */

    int r0, r1;
    if (v->sel_mode == BRD_SEL_BLOCK) {
        drop_block(st);
        r0 = r1 = v->caret_row;
    } else if (v->has_selection) {
        stream_selected_rows(v, &r0, &r1);
        brd_view_clear_selection(v);
    } else {
        r0 = r1 = v->caret_row;
    }

    int clears = r1 - r0 + 1;
    int last_len = (int)brd_doc_line_len(doc, r1);
    /* Clearing a non-final row also removes the EOL after it and pulls
     * the next line into r0: the range that really changes is [r0, r1+1]
     * (join at col 0). Reporting r0..r1 desynced the wrap layout and a
     * later vertical move then took a stale row's byte position. */
    bool has_tail = r1 + 1 < doc->line_count;
    int far_row = has_tail ? r1 + 1 : r1;
    int far_col = has_tail ? 0 : last_len;
    int before = doc->line_count;
    BrdEditInfo ei;
    bool ok = true;
    brd_doc_begin_group_range(doc, r0, 0, far_row, far_col, false, &pre);
    for (int r = r1; r >= r0 && ok; r--) {
        int len = (int)brd_doc_line_len(doc, r);
        if (len > 0) ok = brd_doc_delete_fwd(doc, r, 0, len, &ei);
    }
    /* A selection ending at the last document line has one EOL less to
     * remove: its last row is only cleared. */
    int merges = has_tail ? clears : clears - 1;
    for (int i = 0; i < merges && ok; i++)
        ok = brd_doc_delete_fwd(doc, r0, 0, 1, &ei);
    brd_doc_end_group(doc);
    if (!ok)
        win_log(WIN_LOG_ERROR, "delete line: edit failed, group stopped");

    int after = doc->line_count;
    int removed = before - after;
    BrdEditInfo rei;
    if (ok && removed == merges) {
        if (removed > 0)
            rei = range_ei(r0, 0, r0 + removed, 0, false);
        else
            rei = range_ei_len(r0, 0, r0, last_len, false,
                               (uint32_t)last_len, 0);
    } else {
        rei = applied_group_ei(r0, 0, before, after, false, 0);
    }
    wrap_note_edit(st, &rei);
    after_edit(st, r0, 0);
    notify_doc_changed(st, &rei);
}

/* ── undo / redo ───────────────────────────────────────────────────── */

/* Add one undo/redo step's byte delta to the group total; false when the
 * step is not a same-row in-place edit with a known length. */
static bool acc_step_delta(const BrdEditInfo *ei, uint32_t *old_len,
                           uint32_t *new_len)
{
    if (ei->is_range || ei->is_series || ei->is_line_prefix
        || ei->delta_rows != 0 || ei->delta_cols == 0)
        return false;
    if (ei->delta_cols < 0) *old_len += (uint32_t)(-ei->delta_cols);
    else                    *new_len += (uint32_t)ei->delta_cols;
    return true;
}

static void undo_redo(EditState *st, bool redo)
{
    BrdDoc *doc = st->view.doc;
    if (!doc) return;

    typedef bool (*StepFn)(BrdDoc *, BrdEditInfo *, int *, int *,
                           bool *, BrdGroupRange *, BrdOpSelSnap *);
    StepFn step = redo ? brd_doc_redo : brd_doc_undo;

    int before_lines = doc->line_count;
    BrdEditInfo ei = { 0 };
    int nr = 0, nc = 0;
    bool more = false;
    BrdGroupRange range;
    memset(&range, 0, sizeof(range));
    BrdOpSelSnap snap = {0};   /* surviving value = the completing op's */
    uint32_t acc_old = 0, acc_new = 0;
    bool acc_ok = true;
    if (!step(doc, &ei, &nr, &nc, &more, &range, &snap)) {
        win_log(WIN_LOG_ERROR, "%s: step failed", redo ? "redo" : "undo");
        return;
    }
    acc_ok = acc_step_delta(&ei, &acc_old, &acc_new) && acc_ok;
    while (more) {
        if (!step(doc, &ei, &nr, &nc, &more, &range, &snap)) {
            win_log(WIN_LOG_ERROR, "%s: group stopped on a failed step",
                    redo ? "redo" : "undo");
            break;
        }
        acc_ok = acc_step_delta(&ei, &acc_old, &acc_new) && acc_ok;
    }
    brd_doc_undo_seal(doc);

    /* Notify before the local restore: a line-prefix op's line_deltas
     * may point into the history payload, and restore/finish can touch
     * the pool. One notification for the whole group; undo runs the
     * group's store direction backwards, redo runs it forwards. */
    int after_lines = doc->line_count;
    int actual = after_lines - before_lines;
    BrdEditInfo note;
    if (range.has_range) {
        bool is_insert = redo ? range.is_insert : !range.is_insert;
        int planned = is_insert ? (range.row1 - range.row0)
                                : -(range.row1 - range.row0);
        if (actual != planned) {
            note = applied_group_ei(range.row0, range.col0, before_lines,
                                    after_lines, is_insert, nc);
        } else {
            note = (acc_ok && range.row0 == range.row1)
                ? range_ei_len(range.row0, range.col0, range.row1, range.col1,
                               is_insert, acc_old, acc_new)
                : range_ei(range.row0, range.col0, range.row1, range.col1,
                           is_insert);
        }
    } else {
        note = ei;
        /* A group stopped before its start op (which carries the range)
         * still reports only the rows that really moved. Prefix/series
         * notes use delta_rows for their own column bookkeeping. */
        if (!note.is_line_prefix && !note.is_series
            && note.delta_rows != actual)
            note = applied_group_ei(note.row, note.col, before_lines,
                                    after_lines, actual > 0, note.col);
    }
    wrap_note_edit(st, &note);
    notify_doc_changed(st, &note);

    /* The recorded pane state wins; without one (snapshot-less push
     * paths, commands that dropped the selection) fall back to the
     * group pivot and no selection — the old behavior. */
    if (snap.has_sel) {
        restore_sel_state(st, &snap);
        finish_caret(st);
    } else {
        /* No snapshot: the old behavior. On undo the completing op is
         * the group-start, which carries the range — deletes land on the
         * pivot. Insert groups (the single-op paste) complete on the op
         * itself: its caret_after, the end of the inserted block. */
        if (range.has_range && !range.is_insert) {
            nr = range.row0;
            nc = range.col0;
        }
        brd_view_clear_selection(&st->view);
        after_edit(st, nr, nc);
        st->anchor_row = st->view.caret_row;
        st->anchor_col = st->view.caret_col;
    }
    goal_of_caret(st);
}

/* ── clipboard ─────────────────────────────────────────────────────── */

/* Internal bytes -> UTF-16 with CRLF terminators (the CF_UNICODETEXT
 * convention); a lone LF or CR also becomes a pair. Sizes when w is
 * NULL, fills otherwise (w must hold the sized count). Byte escapes
 * have no Unicode representation: they become U+FFFD (valid to other
 * apps); the raw bytes survive only in the document/save path. */
static size_t clip_units_of(const uint8_t *bytes, uint32_t len, WCHAR *w)
{
    size_t units = 0;
    uint32_t off = 0;
    while (off < len) {
        uint32_t cp = brd_sesc_cp_at(bytes + off, len - off);
        uint32_t n  = brd_sesc_seq_len(bytes + off, len - off);
        if (!n) n = 1;
        if (cp == 0x0Du || cp == 0x0Au) {
            /* a CRLF pair in the stream is one terminator: skip both */
            if (cp == 0x0Du && off + n < len && bytes[off + n] == 0x0A)
                n += brd_sesc_seq_len(bytes + off + n, len - off - n);
            off += n;
            if (w) {
                w[units]     = 0x0Du;
                w[units + 1] = 0x0Au;
            }
            units += 2;
            continue;
        }
        off += n;
        if (cp >= 0xD800u && cp <= 0xDFFFu) cp = 0xFFFDu;
        if (cp > 0xFFFFu) {
            cp -= 0x10000u;
            if (w) {
                w[units]     = (WCHAR)(0xD800u + (cp >> 10));
                w[units + 1] = (WCHAR)(0xDC00u + (cp & 0x3FFu));
            }
            units += 2;
        } else {
            if (w) w[units] = (WCHAR)cp;
            units += 1;
        }
    }
    return units;
}

size_t win_edit_debug_clip_units(const uint8_t *bytes, uint32_t len,
                                 WCHAR *out, size_t cap)
{
    size_t need = clip_units_of(bytes, len, NULL);
    if (out && cap >= need) clip_units_of(bytes, len, out);
    return need;
}

static void clip_preview(const WCHAR *text, size_t units, char out[200])
{
    size_t n = 0;
    bool truncated = false;
    for (size_t i = 0; i < units; i++) {
        uint32_t cp = text[i];
        if (cp >= 0xD800u && cp <= 0xDBFFu && i + 1 < units
            && text[i + 1] >= 0xDC00u && text[i + 1] <= 0xDFFFu)
            cp = 0x10000u + ((cp - 0xD800u) << 10)
               + (uint32_t)text[++i] - 0xDC00u;
        else if (cp >= 0xD800u && cp <= 0xDFFFu)
            cp = 0xFFFDu;
        if (n + 8 > 196) {
            truncated = true;
            break;
        }
        switch (cp) {
        case '\r': out[n++] = '\\'; out[n++] = 'r'; break;
        case '\n': out[n++] = '\\'; out[n++] = 'n'; break;
        case '\t': out[n++] = '\\'; out[n++] = 't'; break;
        default:
            if (cp < 0x20u || cp == 0x7Fu) {
                out[n++] = '?';
            } else if (cp < 0x80u) {
                out[n++] = (char)cp;
            } else if (cp < 0x800u) {
                out[n++] = (char)(0xC0u | (cp >> 6));
                out[n++] = (char)(0x80u | (cp & 0x3Fu));
            } else if (cp < 0x10000u) {
                out[n++] = (char)(0xE0u | (cp >> 12));
                out[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
                out[n++] = (char)(0x80u | (cp & 0x3Fu));
            } else {
                out[n++] = (char)(0xF0u | (cp >> 18));
                out[n++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
                out[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
                out[n++] = (char)(0x80u | (cp & 0x3Fu));
            }
        }
    }
    if (truncated) {
        out[n++] = '.';
        out[n++] = '.';
        out[n++] = '.';
    }
    out[n] = '\0';
}

const char *pos_suffix(EditState *st, char *buf, size_t cap)
{
    BrdView *v = &st->view;
    if (v->has_selection) {
        if (v->sel_mode == BRD_SEL_BLOCK)
            snprintf(buf, cap,
                     " (pane %d, caret %d:%d c%d goal %d"
                     " scroll %d:%d, blk %d:%d-%d:%d)",
                     st->pane, v->caret_row, v->caret_col, v->caret_cell,
                     st->goal_cell, v->h_scroll, v->v_scroll,
                     v->blk_r0, v->blk_c0, v->blk_r1, v->blk_c1);
        else
            snprintf(buf, cap,
                     " (pane %d, caret %d:%d goal %d scroll %d:%d,"
                     " sel %d:%d-%d:%d)",
                     st->pane, v->caret_row, v->caret_col, st->goal_cell,
                     v->h_scroll, v->v_scroll,
                     v->sel_row0, v->sel_col0, v->sel_row1, v->sel_col1);
    } else {
        snprintf(buf, cap,
                 " (pane %d, caret %d:%d goal %d scroll %d:%d)",
                 st->pane, v->caret_row, v->caret_col, st->goal_cell,
                 v->h_scroll, v->v_scroll);
    }
    return buf;
}

/* ── fake clipboard (headless tests) ────────────────────────────────── */

/* While the fake is on, copy/paste bypass the Win32 clipboard entirely —
 * every test run otherwise wipes the user's real clipboard with its
 * own EmptyClipboard calls. The fake stores the text as internal bytes;
 * NULL bytes in win_edit_use_fake_clipboard switches back to the
 * system clipboard. */
static bool     g_clip_fake      = false;
static uint8_t *g_clip_fake_text = NULL;
static uint32_t g_clip_fake_len  = 0;

void win_edit_use_fake_clipboard(const uint8_t *bytes, uint32_t len)
{
    g_clip_fake      = bytes != NULL;
    free(g_clip_fake_text);
    g_clip_fake_text = NULL;
    g_clip_fake_len  = 0;
    if (g_clip_fake && len) {
        g_clip_fake_text = (uint8_t *)malloc((size_t)len);
        if (g_clip_fake_text) {
            memcpy(g_clip_fake_text, bytes, (size_t)len);
            g_clip_fake_len = len;
        }
    }
}

uint8_t *win_edit_fake_clipboard_copy(uint32_t *out_len)
{
    *out_len = 0;
    if (!g_clip_fake || !g_clip_fake_len) return NULL;
    uint8_t *copy = (uint8_t *)malloc((size_t)g_clip_fake_len);
    if (!copy) return NULL;
    memcpy(copy, g_clip_fake_text, (size_t)g_clip_fake_len);
    *out_len = g_clip_fake_len;
    return copy;
}

/* Copies the stream selection to the clipboard. True when the text really
 * reached the buffer (or there was nothing to copy), so a cut can delete
 * the selection only after the copy succeeded. */
static bool copy_selection(EditState *st, bool cut)
{
    BrdDoc *doc = st->view.doc;
    if (!doc || !st->view.has_selection) return false;
    if (st->view.sel_mode != BRD_SEL_STREAM) {
        /* block operations are M7 (T12) — say so instead of a silent
         * no-op */
        win_toast_show(L"Block selection: copy/cut arrive in M7.");
        return false;
    }
    if (st->view.sel_row0 == st->view.sel_row1
        && st->view.sel_col0 == st->view.sel_col1)
        return true;   /* empty selection: nothing to copy or lose */

    uint32_t len = 0;
    uint8_t *bytes = brd_doc_get_text_range(doc,
        st->view.sel_row0, st->view.sel_col0,
        st->view.sel_row1, st->view.sel_col1, &len);
    if (!bytes) {
        win_log(WIN_LOG_ERROR, "clipboard: cannot read the selection");
        return false;
    }

    if (g_clip_fake) {
        free(g_clip_fake_text);
        g_clip_fake_text = NULL;
        g_clip_fake_len  = 0;
        if (len) {
            g_clip_fake_text = (uint8_t *)malloc((size_t)len);
            if (!g_clip_fake_text) {
                brd_oom_report("malloc", "win_edit.copy.fake", len, NULL);
                free(bytes);
                return false;
            }
            memcpy(g_clip_fake_text, bytes, (size_t)len);
            g_clip_fake_len = len;
        }
        free(bytes);
        return true;
    }

    size_t units = clip_units_of(bytes, len, NULL);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (units + 1) * sizeof(WCHAR));
    if (!g) {
        brd_oom_report("malloc", "win_edit.copy.GlobalAlloc",
                       (units + 1) * sizeof(WCHAR), NULL);
        free(bytes);
        return false;
    }
    WCHAR *w = (WCHAR *)GlobalLock(g);
    if (!w) {
        win_log(WIN_LOG_ERROR, "clipboard: GlobalLock failed (err %lu)",
                GetLastError());
        GlobalFree(g);
        free(bytes);
        return false;
    }
    size_t n = clip_units_of(bytes, len, w);
    w[n] = 0;
    char prev[200];
    clip_preview(w, n, prev);
    GlobalUnlock(g);
    if (!OpenClipboard(st->self)) {
        win_log(WIN_LOG_ERROR, "clipboard: open failed (err %lu)",
                GetLastError());
        GlobalFree(g);
        free(bytes);
        return false;
    }
    EmptyClipboard();
    bool placed = SetClipboardData(CF_UNICODETEXT, g) != NULL;
    if (!placed) {
        win_log(WIN_LOG_ERROR, "clipboard: SetClipboardData failed (err %lu)",
                GetLastError());
        GlobalFree(g);
    }
    CloseClipboard();
    if (placed && !st->headless) {
        char sbuf[160];
        win_log(WIN_LOG_INFO, "clipboard: %s %Iu chars%s: \"%s\"",
                cut ? "cut" : "copy", n,
                pos_suffix(st, sbuf, sizeof sbuf), prev);
    }
    free(bytes);
    return placed;
}

static void cmd_copy(EditState *st, bool cut)
{
    bool stream_sel = st->view.has_selection
                   && st->view.sel_mode == BRD_SEL_STREAM;
    if (!copy_selection(st, cut)) {
        if (stream_sel)
            win_toast_show(L"Clipboard unavailable: the selection was not "
                           L"copied.");
        return;
    }
    if (!cut || !stream_sel) return;
    if (!delete_selection(st)) return;
    after_edit(st, st->view.caret_row, st->view.caret_col);
}

/* ── paste: source, segmentation, blob ─────────────────────────────── */

struct PasteSeg { uint32_t off, len; };

/* Clip source as internal bytes (malloc'd, caller frees). Returns false
 * when there is nothing to paste at all (no format, OOM); an EMPTY clip
 * is true with *out_bytes == NULL / *out_len == 0 — the paste still runs
 * (an empty clip pasted over a selection yields one undoable delete). */
static bool paste_source_bytes(EditState *st, uint8_t **out_bytes,
                               uint32_t *out_len)
{
    *out_bytes = NULL;
    *out_len   = 0;

    if (g_clip_fake) {
        if (!g_clip_fake_len) return true;
        uint8_t *bytes = (uint8_t *)malloc((size_t)g_clip_fake_len);
        if (!bytes) {
            brd_oom_report("malloc", "win_edit.paste.fake",
                           (size_t)g_clip_fake_len, NULL);
            return false;
        }
        memcpy(bytes, g_clip_fake_text, (size_t)g_clip_fake_len);
        *out_bytes = bytes;
        *out_len   = g_clip_fake_len;
        return true;
    }

    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return false;
    if (!OpenClipboard(st->self)) return false;

    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (!h) { CloseClipboard(); return false; }
    SIZE_T sz = GlobalSize(h);
    WCHAR *src = (WCHAR *)GlobalLock(h);
    if (!src) { CloseClipboard(); return false; }

    /* own copy: the clipboard block dies at CloseClipboard. A malformed
     * source may hand out an odd byte count — round down to whole units
     * and force a terminator so wcslen stays inside */
    size_t cap = sz / sizeof(WCHAR);
    if (cap == 0) cap = 1;
    WCHAR *text = (WCHAR *)malloc(cap * sizeof(WCHAR));
    if (!text) {
        brd_oom_report("malloc", "win_edit.paste.clip_copy",
                       cap * sizeof(WCHAR), NULL);
        GlobalUnlock(h);
        CloseClipboard();
        return false;
    }
    memcpy(text, src, cap * sizeof(WCHAR));
    GlobalUnlock(h);
    CloseClipboard();
    text[cap - 1] = 0;
    size_t wlen = wcslen(text);
    if (!st->headless) {
        char prev[200];
        char sbuf[160];
        clip_preview(text, wlen, prev);
        win_log(WIN_LOG_INFO, "clipboard: paste %Iu chars%s: \"%s\"",
                wlen, pos_suffix(st, sbuf, sizeof sbuf), prev);
    }

    /* UTF-16 -> internal bytes; lone surrogates (incl. the escape range)
     * become U+FFFD */
    uint8_t *bytes = (uint8_t *)malloc(wlen * 4u + 4u);
    if (!bytes) {
        brd_oom_report("malloc", "win_edit.paste.utf8", wlen * 4u + 4u, NULL);
        free(text);
        return false;
    }
    uint32_t n = 0;
    for (size_t k = 0; k < wlen; k++) {
        uint32_t cp = (uint32_t)text[k];
        if (cp >= 0xD800u && cp <= 0xDBFFu) {
            if (k + 1 < wlen && text[k + 1] >= 0xDC00u
                             && text[k + 1] <= 0xDFFFu) {
                cp = 0x10000u + ((cp - 0xD800u) << 10)
                   + (uint32_t)(text[k + 1] - 0xDC00u);
                k++;
            } else {
                cp = 0xFFFDu;
            }
        } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
            cp = 0xFFFDu;
        }
        int nw = brd_sesc_put_cp(bytes + n, cp);
        n += nw > 0 ? (uint32_t)nw
                    : (uint32_t)brd_sesc_put_cp(bytes + n, 0xFFFDu);
    }
    free(text);
    *out_bytes = bytes;
    *out_len   = n;
    return true;
}

/* Split internal bytes into paste lines: a plain CR/LF byte scan (UTF-8
 * keeps 0x0D/0x0A bytes only inside line breaks). Returns the segment
 * count; fills seg when non-NULL (must hold the counted number). */
static uint32_t paste_segments(const uint8_t *bytes, uint32_t n,
                               struct PasteSeg *seg)
{
    uint32_t count = 0, i = 0;
    for (;;) {
        uint32_t end = i;
        while (end < n && bytes[end] != 0x0D && bytes[end] != 0x0A)
            end++;
        if (seg) {
            seg[count].off = i;
            seg[count].len = end - i;
        }
        count++;
        if (end >= n) break;
        i = end + ((bytes[end] == 0x0D && end + 1 < n
                    && bytes[end + 1] == 0x0A) ? 2u : 1u);
    }
    return count;
}

/* Piece-format blob (see brd_doc.h insert_block): every segment with its
 * own EOL marker, the last one BRD_EOL_NONE. NULL on OOM. */
static uint8_t *paste_blob_build(const struct PasteSeg *seg, uint32_t nseg,
                                 const uint8_t *bytes, BrdEol eol,
                                 uint32_t *out_len)
{
    uint32_t len = 4;
    for (uint32_t s = 0; s < nseg; s++)
        len += 5 + seg[s].len;
    uint8_t *blob = (uint8_t *)malloc(len);
    if (!blob) {
        brd_oom_report("malloc", "win_edit.paste.blob", len, NULL);
        return NULL;
    }
    uint8_t *p = blob;
    *p++ = (uint8_t)nseg;
    *p++ = (uint8_t)(nseg >> 8);
    *p++ = (uint8_t)(nseg >> 16);
    *p++ = (uint8_t)(nseg >> 24);
    for (uint32_t s = 0; s < nseg; s++) {
        uint32_t sl = seg[s].len;
        *p++ = (uint8_t)sl;
        *p++ = (uint8_t)(sl >> 8);
        *p++ = (uint8_t)(sl >> 16);
        *p++ = (uint8_t)(sl >> 24);
        if (sl) memcpy(p, bytes + seg[s].off, sl);
        p += sl;
        *p++ = (s + 1 < nseg) ? (uint8_t)eol : (uint8_t)BRD_EOL_NONE;
    }
    *out_len = len;
    return blob;
}

static void cmd_paste(EditState *st)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    uint8_t *bytes = NULL;
    uint32_t n = 0;
    if (!paste_source_bytes(st, &bytes, &n)) return;

    /* An empty clip with nothing selected has nothing to paste; a bulk
     * insert of zero bytes would leave a zero-length undo op behind. */
    if (n == 0 && !v->has_selection) {
        free(bytes);
        return;
    }

    uint32_t nseg = 0;
    struct PasteSeg *seg = NULL;
    if (n > 0) {
        nseg = paste_segments(bytes, n, NULL);
        seg = (struct PasteSeg *)malloc((size_t)nseg * sizeof *seg);
        if (!seg) {
            brd_oom_report("malloc", "win_edit.paste.segments",
                           (size_t)nseg * sizeof *seg, NULL);
            free(bytes);
            return;
        }
        paste_segments(bytes, n, seg);
    }

    BrdOpSelSnap pre = sel_snap_of(st);   /* before drop_block */
    drop_block(st);

    int row = v->caret_row, col = v->caret_col;
    BrdEditInfo ei;
    int nr, nc;
    EditTxn tx;
    edit_txn_begin(&tx, st, pre, true, true);
    bool del_ok = edit_txn_delete(&tx);
    if (!del_ok) {
        edit_txn_end(&tx);
        free(seg);
        free(bytes);
        win_log(WIN_LOG_ERROR, "paste: selection delete failed");
        win_toast_show(L"Cannot paste: out of memory.");
        return;
    }
    row = v->caret_row;
    col = v->caret_col;
    nr = row;
    nc = col;
    note_caret_cell(st);

    /* One bulk insert op: a split per clip line copied the whole remaining
     * tail of a huge line into a fresh pool block every time (a 26 KB
     * paste into a 2.3 MB line was enough to exhaust the pool). */
    bool inserted = false;
    if (n > 0) {
        uint32_t blob_len = 0;
        uint8_t *blob = paste_blob_build(seg, nseg, bytes, doc->paste_eol,
                                         &blob_len);
        if (blob) {
            inserted = brd_doc_insert_block(doc, row, (uint32_t)col, blob,
                                            blob_len, &ei, &nr, &nc);
            if (!inserted) {
                /* the selection delete above may have landed already;
                 * multi-step rollback is out of scope */
                win_log(WIN_LOG_ERROR, "paste: edit failed");
                win_toast_show(L"Cannot paste: out of memory.");
                nr = row, nc = col;
            }
            free(blob);
        } else {
            win_log(WIN_LOG_ERROR, "paste: blob build failed");
            win_toast_show(L"Cannot paste: out of memory.");
        }
    }
    edit_txn_end(&tx);

    free(seg);
    free(bytes);
    edit_txn_note_delete(&tx);
    BrdEditInfo rins;
    bool have_rins = false;
    if (inserted) {
        uint32_t new_len = 0;
        rins = range_insert_bytes(&ei, &new_len)
            ? range_ei_len(row, col, nr, nc, true, 0, new_len)
            : range_ei(row, col, nr, nc, true);
        have_rins = true;
    }
    edit_txn_finish(&tx, have_rins ? &rins : NULL, nr, nc, false);
}

/* ── movement ──────────────────────────────────────────────────────── */

int line_len_of(EditState *st, int row)
{
    BrdView *v = &st->view;
    if (row < 0 || row >= v->doc->line_count) return 0;
    return (int)brd_doc_line_len(v->doc, row);
}

/* Word run boundaries need the line's bytes fresh off the doc. */
static void word_move(EditState *st, int dir, int *row, int *col)
{
    BrdView *v = &st->view;
    BrdLineBytes lb = brd_doc_line_bytes(v->doc, *row);
    int len = (int)lb.len;
    if (dir < 0) {
        if (*col == 0 && *row > 0) {
            (*row)--;
            *col = line_len_of(st, *row);
            return;
        }
        *col = *col > 0 ? (int)brd_word_prev(lb.ptr, lb.len, (uint32_t)*col) : 0;
        (void)len;
    } else {
        if (*col >= len && *row < v->doc->line_count - 1) {
            (*row)++;
            *col = 0;
            return;
        }
        *col = (int)brd_word_next(lb.ptr, lb.len, (uint32_t)*col);
    }
}

static void exec_block_move(EditState *st, WinEditCmd cmd, bool extend);

/* One horizontal step in wrap mode. A wrap break is one arrow position
 * seen from two sides: the END of the upper row and the START of the
 * lower one. A step onto the break lands on the side it came from; the
 * next step of the same direction crosses to the other side without
 * moving the logical position. Both directions therefore retrace each
 * other exactly, and the row end reached by End or a click is a position
 * arrows can stop at (a Left from a row's start used to jump one cluster
 * past the row end, so End→Right→Left lost a position). */
static void wrap_step_horiz(EditState *st, int *row, int *col, int dir)
{
    BrdView *v = &st->view;
    int64_t vr = (int64_t)wrap_caret_visual(st);
    BrdWrapRow wr;
    if (!brd_wrap_visual_to_row(v->wrap_state, v->doc, vr, &wr)) {
        *col = st->vt->col_step(st->renderer, v, *row, *col, dir);
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        return;
    }

    bool end_aff = v->caret_affinity == BRD_WRAP_AFFINITY_END;
    if (dir > 0 && end_aff && wr.end_byte > wr.start_byte
        && (uint32_t)*col == wr.end_byte) {
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        return;
    }
    if (dir < 0 && !end_aff && wr.start_cell > 0
        && (uint32_t)*col == wr.start_byte) {
        v->caret_affinity = BRD_WRAP_AFFINITY_END;
        return;
    }

    *col = st->vt->col_step(st->renderer, v, *row, *col, dir);

    /* the step stays inside the row above; landing on its end is a break
     * seen from the left */
    v->caret_affinity = (dir > 0 && wr.end_byte > wr.start_byte
                         && (uint32_t)*col == wr.end_byte)
                        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
}

/* Move the caret to visual row `target` of the wrapped layout. The goal
 * is a screen column, so the caret keeps its offset across continuation
 * rows and clamps to the row ends; the affinity follows the clamp. */
static bool wrap_move_to_visual(EditState *st, int64_t target,
                                int *row, int *col, bool *bound_jump)
{
    BrdView *v = &st->view;
    if (!wrap_on(st)) return false;
    goal_sync_layout(st);
    int64_t total = (int64_t)brd_wrap_total_rows(v->wrap_state);
    if (total <= 0) return false;
    if (target < 0)       { target = 0;         *bound_jump = true; }
    if (target >= total) { target = total - 1; *bound_jump = true; }

    BrdWrapRow wr;
    if (!brd_wrap_visual_to_row(v->wrap_state, v->doc, target, &wr))
        return false;

    int32_t cell = (int32_t)wr.start_cell + st->goal_cell;
    if (cell < (int32_t)wr.start_cell) cell = (int32_t)wr.start_cell;
    if (cell > (int32_t)wr.end_cell)   cell = (int32_t)wr.end_cell;
    v->caret_affinity = (uint8_t)((uint32_t)cell == wr.end_cell
                                  && wr.end_cell > wr.start_cell
                                  ? BRD_WRAP_AFFINITY_END
                                  : BRD_WRAP_AFFINITY_START);
    int c = col_of_cell(st, wr.line, cell);
    *row = wr.line;
    *col = c >= 0 ? c : (int)wr.end_byte;
    return true;
}

static void exec_move(EditState *st, WinEditCmd cmd, bool extend)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    switch (cmd) {
    case BRED4CMD_BLOCK_CHAR_LEFT:
    case BRED4CMD_BLOCK_CHAR_RIGHT:
    case BRED4CMD_BLOCK_LINE_UP:
    case BRED4CMD_BLOCK_LINE_DOWN:
        exec_block_move(st, cmd, extend);
        return;
    default:
        break;
    }

    /* plain navigation with an active selection: collapse to an edge
     * first (VS Code/Notepad convention); for LEFT/RIGHT the collapse
     * is the whole move; any edit resets BLOCK → STREAM (§10) */
    bool collapse_only = false;
    if (!extend && v->sel_mode == BRD_SEL_BLOCK) {
        drop_block(st);
    } else if (!extend && v->has_selection
               && v->sel_mode == BRD_SEL_STREAM) {
        bool to_start =
            cmd == BRED4CMD_CHAR_LEFT || cmd == BRED4CMD_WORD_LEFT
         || cmd == BRED4CMD_LINE_UP || cmd == BRED4CMD_PAGE_UP
         || cmd == BRED4CMD_SCREEN_TOP
         || cmd == BRED4CMD_LINE_START || cmd == BRED4CMD_DOC_START;
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        set_caret(st, to_start ? v->sel_row0 : v->sel_row1,
                  to_start ? v->sel_col0 : v->sel_col1, true);
        brd_view_clear_selection(v);
        collapse_only = cmd == BRED4CMD_CHAR_LEFT
                     || cmd == BRED4CMD_CHAR_RIGHT;
    }

    if (collapse_only) {
        finish_caret(st);
        return;
    }

    if (extend && !v->has_selection) {
        st->anchor_row = v->caret_row;
        st->anchor_col = v->caret_col;
    }

    int row = v->caret_row, col = v->caret_col;
    bool vertical = false, bound_jump = false;
    bool moved = false;

    switch (cmd) {
    case BRED4CMD_CHAR_LEFT:
        if (wrap_on(st) && col > 0) {
            wrap_step_horiz(st, &row, &col, -1);
        } else if (col > 0) {
            col = st->vt->col_step(st->renderer, v, row, col, -1);
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        } else if (row > 0) {
            row--; col = line_len_of(st, row);
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        }
        moved = true;
        break;
    case BRED4CMD_CHAR_RIGHT: {
        int len = line_len_of(st, row);
        if (col < len && wrap_on(st)) {
            wrap_step_horiz(st, &row, &col, +1);
        } else if (col < len) {
            col = st->vt->col_step(st->renderer, v, row, col, +1);
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        } else if (row < doc->line_count - 1) {
            row++; col = 0;
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        } else {
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        }
        moved = true;
        break;
    }
    case BRED4CMD_WORD_LEFT:
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        word_move(st, -1, &row, &col);
        moved = true;
        break;
    case BRED4CMD_WORD_RIGHT:
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        word_move(st, +1, &row, &col);
        moved = true;
        break;
    case BRED4CMD_LINE_UP:
        vertical = true;
        if (wrap_on(st)) {
            int64_t cur = (int64_t)wrap_caret_visual(st);
            wrap_move_to_visual(st, cur - 1, &row, &col, &bound_jump);
        } else if (row > 0) {
            row--;
            int c = col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != 0) { col = 0; bound_jump = true; }
        moved = true;
        break;
    case BRED4CMD_LINE_DOWN:
        vertical = true;
        if (wrap_on(st)) {
            int64_t cur = (int64_t)wrap_caret_visual(st);
            wrap_move_to_visual(st, cur + 1, &row, &col, &bound_jump);
        } else if (row < doc->line_count - 1) {
            int c;
            row++;
            c = col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != line_len_of(st, row)) {
            col = line_len_of(st, row);
            bound_jump = true;
        }
        moved = true;
        break;
    case BRED4CMD_PAGE_UP:
        vertical = true;
        if (wrap_on(st)) {
            int64_t cur = (int64_t)wrap_caret_visual(st);
            wrap_move_to_visual(st, cur - visible_rows(st), &row, &col,
                                &bound_jump);
        } else if (row > 0) {
            int c;
            row -= visible_rows(st);
            if (row < 0) row = 0;
            c = col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != 0) { col = 0; bound_jump = true; }
        moved = true;
        break;
    case BRED4CMD_PAGE_DOWN:
        vertical = true;
        if (wrap_on(st)) {
            int64_t cur = (int64_t)wrap_caret_visual(st);
            wrap_move_to_visual(st, cur + visible_rows(st), &row, &col,
                                &bound_jump);
        } else if (row < doc->line_count - 1) {
            int c;
            row += visible_rows(st);
            if (row > doc->line_count - 1) row = doc->line_count - 1;
            c = col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != line_len_of(st, row)) {
            col = line_len_of(st, row);
            bound_jump = true;
        }
        moved = true;
        break;
    case BRED4CMD_SCREEN_TOP:
    case BRED4CMD_SCREEN_BOTTOM: {
        vertical = true;
        if (wrap_on(st)) {
            int64_t target = cmd == BRED4CMD_SCREEN_TOP
                ? (int64_t)v->v_scroll
                : (int64_t)v->v_scroll + visible_rows(st) - 1;
            wrap_move_to_visual(st, target, &row, &col, &bound_jump);
        } else {
            row = cmd == BRED4CMD_SCREEN_TOP
                ? v->v_scroll
                : v->v_scroll + visible_rows(st) - 1;
            if (row >= doc->line_count) row = doc->line_count - 1;
            int c = col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        }
        moved = true;
        break;
    }
    case BRED4CMD_LINE_START:
        if (wrap_on(st)) {
            /* the row is the one the caret is displayed on: with END
             * affinity at a break that is the row above, so Home goes to
             * that row's start rather than to the next row's */
            int64_t vr = (int64_t)wrap_caret_visual(st);
            BrdWrapRow wr;
            if (brd_wrap_visual_to_row(v->wrap_state, v->doc, vr, &wr)) {
                int c = col_of_cell(st, wr.line, (int32_t)wr.start_cell);
                row = wr.line;
                col = c >= 0 ? c : (int)wr.start_byte;
            }
        } else {
            col = 0;
        }
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        moved = true;
        break;
    case BRED4CMD_LINE_END:
        if (wrap_on(st)) {
            int64_t vr = (int64_t)wrap_caret_visual(st);
            BrdWrapRow wr;
            if (brd_wrap_visual_to_row(v->wrap_state, v->doc, vr, &wr)) {
                int c = col_of_cell(st, wr.line, (int32_t)wr.end_cell);
                row = wr.line;
                col = c >= 0 ? c : (int)wr.end_byte;
                v->caret_affinity = (uint8_t)(wr.end_cell > wr.start_cell
                                              ? BRD_WRAP_AFFINITY_END
                                              : BRD_WRAP_AFFINITY_START);
            }
        } else {
            col = line_len_of(st, row);
        }
        moved = true;
        break;
    case BRED4CMD_DOC_START:
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        row = 0;
        col = 0;
        moved = true;
        break;
    case BRED4CMD_DOC_END:
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        row = doc->line_count - 1;
        col = line_len_of(st, row);
        moved = true;
        break;
    default:
        return;
    }

    if (!moved) return;

    if (extend) {
        brd_view_set_stream(v, st->anchor_row, st->anchor_col, row, col);
        if (!vertical || bound_jump) goal_of_caret(st);
    }
    set_caret(st, row, col, !vertical || bound_jump);
    finish_caret(st);
}

/* ── block commands (Shift+Alt+arrows, Alt+drag) ───────────────────── */

static void exec_block_move(EditState *st, WinEditCmd cmd, bool extend)
{
    BrdView *v = &st->view;
    (void)extend;
    if (!v->doc) return;
    if (wrap_on(st)) return;   /* block selection is unavailable under wrap */

    int row = v->caret_row;
    int32_t cell = v->caret_cell >= 0
        ? v->caret_cell
        : (int32_t)brd_grid_cell_of_col(v->doc, row, (uint32_t)v->caret_col);

    if (v->sel_mode != BRD_SEL_BLOCK) {
        st->banchor_row  = row;
        st->banchor_cell = cell;
        v->sel_mode      = BRD_SEL_BLOCK;
        v->has_selection = false;
    }

    switch (cmd) {
    case BRED4CMD_BLOCK_CHAR_LEFT:  cell--; break;
    case BRED4CMD_BLOCK_CHAR_RIGHT: cell++; break;
    case BRED4CMD_BLOCK_LINE_UP:    row--; break;
    case BRED4CMD_BLOCK_LINE_DOWN:  row++; break;
    default: return;
    }

    if (row < 0) row = 0;
    if (cell < 0) cell = 0;
    brd_view_set_block(v, st->banchor_row, st->banchor_cell, row, cell);
    block_set_active(st, row, cell);
    finish_caret(st);
}

/* ── command execution ─────────────────────────────────────────────── */

static void exec_find_escape(EditState *st, int dir)
{
    if (!st->view.doc) return;
    int out_row = 0;
    uint32_t out_col = 0;
    if (!brd_doc_find_escape(st->view.doc, st->view.caret_row,
                             (uint32_t)st->view.caret_col, dir,
                             &out_row, &out_col)) {
        win_toast_show(L"No undecodable byte found.");
        return;
    }

    drop_block(st);
    brd_view_clear_selection(&st->view);
    st->anchor_row = out_row;
    st->anchor_col = (int)out_col;
    st->banchor_row = out_row;
    st->banchor_cell = brd_grid_cell_of_col(st->view.doc, out_row, out_col);
    set_caret(st, out_row, (int)out_col, true);
    finish_caret(st);
}

void edit_exec(EditState *st, WinEditCmd cmd, bool extend)
{
    switch (cmd) {
    case BRED4CMD_CHAR_LEFT:
    case BRED4CMD_CHAR_RIGHT:
    case BRED4CMD_WORD_LEFT:
    case BRED4CMD_WORD_RIGHT:
    case BRED4CMD_LINE_UP:
    case BRED4CMD_LINE_DOWN:
    case BRED4CMD_PAGE_UP:
    case BRED4CMD_PAGE_DOWN:
    case BRED4CMD_LINE_START:
    case BRED4CMD_LINE_END:
    case BRED4CMD_DOC_START:
    case BRED4CMD_DOC_END:
    case BRED4CMD_SCREEN_TOP:
    case BRED4CMD_SCREEN_BOTTOM:
        exec_move(st, cmd, extend);
        return;
    case BRED4CMD_NEXT_UNDECODABLE:
        exec_find_escape(st, +1);
        return;
    case BRED4CMD_PREV_UNDECODABLE:
        exec_find_escape(st, -1);
        return;
    case BRED4CMD_BLOCK_CHAR_LEFT:
    case BRED4CMD_BLOCK_CHAR_RIGHT:
    case BRED4CMD_BLOCK_LINE_UP:
    case BRED4CMD_BLOCK_LINE_DOWN:
        exec_block_move(st, cmd, extend);
        return;
    case BRED4CMD_DELETE_BACK:
        backspace(st);
        return;
    case BRED4CMD_DELETE_FWD:
        delete_fwd(st);
        return;
    case BRED4CMD_DELETE_LINE:
        delete_line(st);
        return;
    case BRED4CMD_DELETE_WORD_BACK:
        delete_word(st, false);
        return;
    case BRED4CMD_DELETE_WORD_FWD:
        delete_word(st, true);
        return;
    case BRED4CMD_UNDO:
        undo_redo(st, false);
        return;
    case BRED4CMD_REDO:
        undo_redo(st, true);
        return;
    case BRED4CMD_SELECT_ALL: {
        BrdView *v = &st->view;
        if (!v->doc) return;
        drop_block(st);
        st->anchor_row = 0;
        st->anchor_col = 0;
        /* everything including the file's final EOL: the trailing empty
         * line is part of the document (as in VS Code) */
        int last = v->doc->line_count - 1;
        brd_view_set_stream(v, 0, 0, last, line_len_of(st, last));
        set_caret(st, last, line_len_of(st, last), true);
        finish_caret(st);
        return;
    }
    case BRED4CMD_ESCAPE:
        /* the find widget owns the first Esc level: while it is open a
         * match selection stays and the frame is asked to close the
         * widget instead of the window */
        if (!st->find_open && st->view.sel_mode != BRD_SEL_NONE) {
            brd_view_clear_selection(&st->view);
            InvalidateRect(st->self, NULL, FALSE);
            return;
        }
        SendMessageW(GetParent(st->self), BRED4WM_ESCAPE, 0, 0);
        return;
    case BRED4CMD_CLEAR_SELECTION:
        brd_view_clear_selection(&st->view);
        InvalidateRect(st->self, NULL, FALSE);
        return;
    case BRED4CMD_OUTDENT:
        indent_lines(st, true);
        return;
    case BRED4CMD_TOGGLE_OVERWRITE:
        st->view.overwrite = !st->view.overwrite;
        brd_doc_undo_seal(st->view.doc);
        kill_seal(st);
        restart_blink(st);
        InvalidateRect(st->self, NULL, FALSE);
        win_log(WIN_LOG_INFO, "overwrite: %d", (int)st->view.overwrite);
        return;
    case BRED4CMD_TOGGLE_INVISIBLES:
        /* window-wide like wrap: the parent applies it to every pane */
        SendMessageW(GetParent(st->self), BRED4WM_SET_INVIS,
                     (WPARAM)(st->view.show_invisibles ? FALSE : TRUE), 0);
        return;
    case BRED4CMD_TOGGLE_CROSSHAIR:
        st->view.show_crosshair = !st->view.show_crosshair;
        InvalidateRect(st->self, NULL, FALSE);
        win_log(WIN_LOG_INFO, "crosshair: %d", (int)st->view.show_crosshair);
        return;
    case BRED4CMD_TOGGLE_WRAP:
        /* the toggle is window-wide: the parent applies the new state to
         * every pane, each keeping its own width-dependent layout */
        SendMessageW(GetParent(st->self), BRED4WM_SET_WRAP,
                     (WPARAM)(wrap_on(st) ? FALSE : TRUE), 0);
        return;
    case BRED4CMD_TOGGLE_SPLIT:
        SendMessageW(GetParent(st->self), BRED4WM_TOGGLE_SPLIT, 0, 0);
        return;
    case BRED4CMD_FOCUS_NEXT_PANE:
        SendMessageW(GetParent(st->self), BRED4WM_FOCUS_NEXT_PANE, 0, 0);
        return;
    case BRED4CMD_COPY:
        cmd_copy(st, false);
        return;
    case BRED4CMD_CUT:
        cmd_copy(st, true);
        return;
    case BRED4CMD_PASTE:
        cmd_paste(st);
        return;
    case BRED4CMD_SCROLL_LINE_UP:
        scroll_to_rows(st, st->view.v_scroll - 1);
        return;
    case BRED4CMD_SCROLL_LINE_DOWN:
        scroll_to_rows(st, st->view.v_scroll + 1);
        return;
    case BRED4CMD_SCROLL_PAGE_UP:
        scroll_to_rows(st, st->view.v_scroll - visible_rows(st));
        return;
    case BRED4CMD_SCROLL_PAGE_DOWN:
        scroll_to_rows(st, st->view.v_scroll + visible_rows(st));
        return;
    case BRED4CMD_SCROLL_CHAR_LEFT:
        scroll_to_cells(st, st->view.h_scroll - 1);
        return;
    case BRED4CMD_SCROLL_CHAR_RIGHT:
        scroll_to_cells(st, st->view.h_scroll + 1);
        return;
    default:
        return;
    }
}

static const struct { UINT vk; WORD mods; WinEditCmd cmd; } k_hotkeys[] = {
    { 'Z', HKMOD_CTRL | HKMOD_SHIFT, BRED4CMD_REDO },
    { 'Z', HKMOD_CTRL,               BRED4CMD_UNDO },
    { VK_BACK, HKMOD_ALT | HKMOD_SHIFT, BRED4CMD_REDO },
    { VK_BACK, HKMOD_ALT,               BRED4CMD_UNDO },
    { 'Y', HKMOD_CTRL,               BRED4CMD_DELETE_LINE },
    { 'A', HKMOD_CTRL,               BRED4CMD_SELECT_ALL },
    { 'C', HKMOD_CTRL,               BRED4CMD_COPY },
    { 'X', HKMOD_CTRL,               BRED4CMD_CUT },
    { 'V', HKMOD_CTRL,               BRED4CMD_PASTE },
    { VK_DELETE, HKMOD_SHIFT,        BRED4CMD_CUT },
    { VK_INSERT, HKMOD_CTRL,         BRED4CMD_COPY },
    { VK_INSERT, HKMOD_SHIFT,        BRED4CMD_PASTE },
    { VK_ESCAPE, 0,                  BRED4CMD_ESCAPE },
    { VK_INSERT, 0,                  BRED4CMD_TOGGLE_OVERWRITE },
    { '8', HKMOD_CTRL,               BRED4CMD_TOGGLE_INVISIBLES },
    { '9', HKMOD_CTRL,               BRED4CMD_TOGGLE_CROSSHAIR },
    { 'Z', HKMOD_ALT,                BRED4CMD_TOGGLE_WRAP },
    { VK_BACK, 0,                    BRED4CMD_DELETE_BACK },
    { VK_BACK, HKMOD_CTRL,           BRED4CMD_DELETE_WORD_BACK },
    { VK_DELETE, HKMOD_CTRL,         BRED4CMD_DELETE_WORD_FWD },
    { VK_DELETE, 0,                  BRED4CMD_DELETE_FWD },
    { VK_LEFT,  HKMOD_ALT,           BRED4CMD_SCROLL_CHAR_LEFT },
    { VK_RIGHT, HKMOD_ALT,           BRED4CMD_SCROLL_CHAR_RIGHT },
    { VK_UP,    HKMOD_ALT,           BRED4CMD_SCROLL_LINE_UP },
    { VK_DOWN,  HKMOD_ALT,           BRED4CMD_SCROLL_LINE_DOWN },
    { VK_UP,    HKMOD_ALT | HKMOD_SHIFT, BRED4CMD_BLOCK_LINE_UP },
    { VK_DOWN,  HKMOD_ALT | HKMOD_SHIFT, BRED4CMD_BLOCK_LINE_DOWN },
    { VK_LEFT,  HKMOD_ALT | HKMOD_SHIFT, BRED4CMD_BLOCK_CHAR_LEFT },
    { VK_RIGHT, HKMOD_ALT | HKMOD_SHIFT, BRED4CMD_BLOCK_CHAR_RIGHT },
    { VK_UP,    HKMOD_CTRL,          BRED4CMD_SCROLL_LINE_UP },
    { VK_DOWN,  HKMOD_CTRL,          BRED4CMD_SCROLL_LINE_DOWN },
    { VK_PRIOR, HKMOD_ALT,           BRED4CMD_SCROLL_PAGE_UP },
    { VK_NEXT,  HKMOD_ALT,           BRED4CMD_SCROLL_PAGE_DOWN },
    { VK_PRIOR, HKMOD_CTRL,          BRED4CMD_SCREEN_TOP },
    { VK_NEXT,  HKMOD_CTRL,          BRED4CMD_SCREEN_BOTTOM },
    { VK_LEFT,  HKMOD_CTRL,          BRED4CMD_WORD_LEFT },
    { VK_RIGHT, HKMOD_CTRL,          BRED4CMD_WORD_RIGHT },
    { VK_LEFT,  0,                   BRED4CMD_CHAR_LEFT },
    { VK_RIGHT, 0,                   BRED4CMD_CHAR_RIGHT },
    { VK_UP,    0,                   BRED4CMD_LINE_UP },
    { VK_DOWN,  0,                   BRED4CMD_LINE_DOWN },
    { VK_PRIOR, 0,                   BRED4CMD_PAGE_UP },
    { VK_NEXT,  0,                   BRED4CMD_PAGE_DOWN },
    { VK_HOME,  HKMOD_CTRL,          BRED4CMD_DOC_START },
    { VK_HOME,  0,                   BRED4CMD_LINE_START },
    { VK_END,   HKMOD_CTRL,          BRED4CMD_DOC_END },
    { VK_END,   0,                   BRED4CMD_LINE_END },
    { VK_DIVIDE, HKMOD_CTRL,         BRED4CMD_TOGGLE_SPLIT },
    { VK_F6, 0,                      BRED4CMD_FOCUS_NEXT_PANE },
};

static const char *hotkey_name(UINT vk)
{
    static char buf[5] = "vk";
    switch (vk) {
    case VK_BACK:   return "Back";
    case VK_TAB:    return "Tab";
    case VK_RETURN: return "Enter";
    case VK_ESCAPE: return "Esc";
    case VK_INSERT: return "Ins";
    case VK_DELETE: return "Del";
    case VK_LEFT:   return "Left";
    case VK_RIGHT:  return "Right";
    case VK_UP:     return "Up";
    case VK_DOWN:   return "Down";
    case VK_PRIOR:  return "PgUp";
    case VK_NEXT:   return "PgDn";
    case VK_HOME:   return "Home";
    case VK_END:    return "End";
    default:
        if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) {
            buf[2] = (char)vk;
            buf[3] = '\0';
            return buf;
        }
        buf[2] = "0123456789ABCDEF"[(vk >> 4) & 15];
        buf[3] = "0123456789ABCDEF"[vk & 15];
        buf[4] = '\0';
        return buf;
    }
}

bool exec_hotkey(EditState *st, UINT vk, bool ctrl, bool alt, bool shift)
{
    /* exact pass (Alt+Shift+Backspace), then a shift-blind pass so
     * Shift-only stays the uniform "extend" modifier */
    WORD with_shift = (WORD)((ctrl ? HKMOD_CTRL : 0)
                           | (alt ? HKMOD_ALT : 0)
                           | (shift ? HKMOD_SHIFT : 0));
    WORD no_shift   = with_shift & (WORD)~HKMOD_SHIFT;
    for (int pass = 0; pass < 2; pass++) {
        WORD want = pass == 0 ? with_shift : no_shift;
        for (size_t i = 0; i < sizeof(k_hotkeys) / sizeof(k_hotkeys[0]); i++)
            if (k_hotkeys[i].vk == vk && k_hotkeys[i].mods == want) {
                prof_begin(st);
                edit_exec(st, k_hotkeys[i].cmd, shift && pass == 1);
                prof_end(st, hotkey_name(vk), 0.0);
                if (!st->headless) {
                    char sbuf[160];
                    win_log(WIN_LOG_INFO, "key: %s%s%s%s%s",
                            ctrl ? "Ctrl+" : "", alt ? "Alt+" : "",
                            shift ? "Shift+" : "", hotkey_name(vk),
                            pos_suffix(st, sbuf, sizeof sbuf));
                }
                return true;
            }
        if (!shift) break;
    }
    return false;
}

/* ── find / replace (M7) ────────────────────────────────────────────── */

static void log_find(EditState *st, const uint8_t *pat, uint32_t len,
                     uint32_t flags, bool backward, bool wrap,
                     const BrdFindMatch *hit, const BrdFindStats *stats)
{
    if (st->headless) return;
    char sbuf[160];
    win_log(WIN_LOG_INFO,
            "find: \"%.*s\"%s%s dir=%s wrap=%d hit r:%d c:%u len %u "
            "(total %d rank %d) (pane %d, %s)",
            (int)len, (const char *)pat,
            (flags & BRD_FIND_MATCH_CASE) ? " case" : "",
            (flags & BRD_FIND_WHOLE_WORD) ? " word" : "",
            backward ? "prev" : "next", wrap ? 1 : 0,
            hit ? hit->row : -1, hit ? hit->col : 0, hit ? hit->len : 0,
            stats->total, stats->rank, st->pane,
            pos_suffix(st, sbuf, sizeof sbuf));
}

/* Sanitize an external UTF-8 pattern into internal bytes. NULL when the
 * input does not produce a usable pattern. */
static uint8_t *find_pattern(const uint8_t *pattern, uint32_t len,
                             uint32_t *out_len)
{
    *out_len = 0;
    if (!pattern || !len) return NULL;
    size_t ilen = 0;
    uint8_t *pat = brd_sesc_sanitize_external(pattern, len, &ilen);
    if (!pat || ilen == 0) {
        free(pat);
        return NULL;
    }
    *out_len = (uint32_t)ilen;
    return pat;
}

bool win_edit_find(HWND hwnd, const uint8_t *pattern, uint32_t len,
                   uint32_t flags, bool backward, bool wrap, bool restart,
                   BrdFindOutcome *out)
{
    EditState *st = (EditState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (out) {
        out->found = false;
        out->total = 0;
        out->rank  = 0;
    }
    if (!st || !st->view.doc) return false;

    uint32_t plen = 0;
    uint8_t *pat = find_pattern(pattern, len, &plen);
    if (!pat) return false;

    BrdDoc *doc = st->view.doc;
    BrdFindQuery q = { flags, pat, plen };
    BrdFindStats stats = { 0, 0 };
    BrdFindMatch hit = { 0, 0, 0 };

    int32_t  from_row = st->view.caret_row;
    uint32_t from_col = (uint32_t)st->view.caret_col;
    bool fresh_hit = st->find_hit_valid
                  && st->find_hit_version == doc->content_version;
    if (fresh_hit && restart) {
        from_row = st->find_hit.row;
        from_col = st->find_hit.col;
    } else if (fresh_hit
               && st->find_hit.row == from_row
               && from_col >= st->find_hit.col
               && from_col <= st->find_hit.col + st->find_hit.len) {
        from_col = backward ? st->find_hit.col
                            : st->find_hit.col + st->find_hit.len;
    }

    bool found = brd_find_search(doc, &q, from_row, from_col, backward,
                                 &hit, &stats);
    if (!found && wrap) {
        int32_t wrap_row = backward ? doc->line_count : 0;
        found = brd_find_search(doc, &q, wrap_row, 0, backward, &hit,
                                &stats);
    }
    log_find(st, pat, plen, flags, backward, wrap,
             found ? &hit : NULL, &stats);

    if (!found) {
        if (out) {
            out->total = stats.total;
            out->rank  = stats.rank;
        }
        free(pat);
        return false;
    }

    drop_block(st);
    brd_view_clear_selection(&st->view);
    int anchor_row = hit.row;
    int anchor_col = backward ? (int)(hit.col + hit.len) : (int)hit.col;
    st->anchor_row  = anchor_row;
    st->anchor_col  = anchor_col;
    set_caret(st, hit.row,
              backward ? (int)hit.col : (int)(hit.col + hit.len), true);
    brd_view_set_stream(&st->view, anchor_row, anchor_col,
                        st->view.caret_row, st->view.caret_col);
    st->banchor_row  = st->view.caret_row;
    st->banchor_cell = brd_grid_cell_of_col(doc, st->view.caret_row,
                                            (uint32_t)st->view.caret_col);
    finish_caret(st);
    /* the caret is on the far edge of the direction: reveal the match
     * itself as well (whole when it fits, a peek next to the caret else) */
    ensure_match_visible(st);

    st->find_hit         = hit;
    st->find_hit_valid   = true;
    st->find_hit_version = doc->content_version;
    st->find_total       = stats.total;
    st->find_rank        = stats.rank;

    if (out) {
        out->found = true;
        out->total = stats.total;
        out->rank  = stats.rank;
    }
    free(pat);
    return true;
}

bool win_edit_find_state(HWND edit, BrdFindOutcome *out)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    bool fresh = st && st->view.doc && st->find_hit_valid
              && st->find_hit_version == st->view.doc->content_version;
    if (out) {
        out->found = fresh;
        out->total = fresh ? st->find_total : 0;
        out->rank  = fresh ? st->find_rank : 0;
    }
    return fresh;
}

bool win_edit_find_count(HWND edit, const uint8_t *pattern, uint32_t len,
                         uint32_t flags, int32_t *out_count)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (out_count) *out_count = 0;
    if (!st || !st->view.doc) return false;

    uint32_t plen = 0;
    uint8_t *pat = find_pattern(pattern, len, &plen);
    if (!pat) return false;

    BrdFindQuery q = { flags, pat, plen };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    bool ok = brd_find_collect(st->view.doc, &q, &all, &count);
    free(all);
    free(pat);
    if (ok && out_count) *out_count = count;
    return ok;
}

size_t win_edit_find_prefill(HWND hwnd, WCHAR *out, size_t cap)
{
    EditState *st = (EditState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!out || cap == 0) return 0;
    out[0] = 0;
    if (!st || !st->view.doc) return 0;
    BrdView *v = &st->view;

    const uint8_t *bytes = NULL;
    uint32_t len = 0;
    if (v->has_selection && v->sel_mode == BRD_SEL_STREAM
        && v->sel_row0 == v->sel_row1) {
        BrdLineBytes lb = brd_doc_line_bytes(v->doc, v->sel_row0);
        uint32_t from = (uint32_t)v->sel_col0;
        uint32_t n = (uint32_t)(v->sel_col1 - v->sel_col0);
        if (n > 0 && n <= 256 && from <= lb.len && n <= lb.len - from) {
            bytes = lb.ptr + from;
            len = n;
        }
    } else if (!v->has_selection) {
        BrdLineBytes lb = brd_doc_line_bytes(v->doc, v->caret_row);
        uint32_t col = (uint32_t)v->caret_col;
        if (lb.ptr && col <= lb.len) {
            uint32_t s = 0, e = 0;
            brd_word_expand(lb.ptr, lb.len, col, &s, &e);
            /* only a real word run prefills: punctuation runs do not */
            if (e > s && e - s <= 256
                && brd_word_cluster_is_word(lb.ptr, lb.len, s)) {
                bytes = lb.ptr + s;
                len = e - s;
            }
        }
    }
    if (!bytes || !len) return 0;

    size_t u = 0;
    for (uint32_t off = 0; off < len && u + 2 < cap; ) {
        uint32_t cp = brd_sesc_cp_at(bytes + off, len - off);
        uint32_t n  = brd_sesc_seq_len(bytes + off, len - off);
        off += n ? n : 1;
        if (cp >= 0xD800u && cp <= 0xDFFFu) cp = 0xFFFDu;  /* escapes */
        if (cp >= 0x10000u) {
            cp -= 0x10000u;
            out[u++] = (WCHAR)(0xD800u + (cp >> 10));
            out[u++] = (WCHAR)(0xDC00u + (cp & 0x3FFu));
        } else {
            out[u++] = (WCHAR)cp;
        }
    }
    out[u] = 0;
    return u;
}

bool win_edit_replace_one(HWND hwnd, const uint8_t *pattern, uint32_t len,
                          uint32_t flags, const uint8_t *rep,
                          uint32_t rep_len, bool wrap, BrdFindOutcome *out)
{
    if (out) {
        out->found = false;
        out->total = 0;
        out->rank  = 0;
    }
    EditState *st = (EditState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!st || !st->view.doc) return false;
    BrdDoc *doc = st->view.doc;

    bool fresh = st->find_hit_valid
              && st->find_hit_version == doc->content_version;
    if (!fresh
        && !win_edit_find(hwnd, pattern, len, flags, false, wrap, false, out))
        return false;

    BrdFindMatch hit = st->find_hit;
    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_range(doc, hit.row, (int)hit.col,
                              hit.row, (int)(hit.col + hit.len), true, &pre);

    BrdEditInfo dei;
    bool del_ok = brd_doc_delete_fwd(doc, hit.row, hit.col, hit.len, &dei);
    int nr = hit.row, nc = (int)hit.col;
    int inserted = 0;
    bool ok = del_ok;
    if (ok && rep_len > 0) {
        BrdEditInfo rie;
        ok = brd_doc_insert_external_bytes(doc, hit.row, hit.col, rep,
                                           rep_len, &rie, &nr, &nc);
        if (ok) inserted = rie.delta_cols;
    }
    brd_doc_end_group(doc);

    if (!ok) {
        win_log(WIN_LOG_ERROR, "replace: edit failed");
        if (del_ok) {
            /* the delete landed, the insert did not: report what changed */
            BrdEditInfo rei = range_delete_ei(hit.row, (int)hit.col, hit.row,
                                              (int)(hit.col + hit.len), &dei);
            wrap_note_edit(st, &rei);
            after_edit(st, hit.row, (int)hit.col);
            notify_doc_changed(st, &rei);
        }
        st->find_hit_valid = false;
        return false;
    }

    BrdEditInfo nei = {
        .row = hit.row, .col = (int)hit.col,
        .delta_rows = 0,
        .delta_cols = (int)inserted - (int)hit.len,
        .range_len_known = true,
        .range_old_len = hit.len,
        .range_new_len = (uint32_t)inserted,
    };
    wrap_note_edit(st, &nei);
    after_edit(st, nr, nc);
    BrdEditInfo rnet = range_ei_len(hit.row, (int)hit.col, hit.row,
                                    (int)(hit.col + hit.len), true,
                                    hit.len, (uint32_t)inserted);
    notify_doc_changed(st, &rnet);
    st->find_hit_valid = false;
    win_log(WIN_LOG_INFO, "replace: r:%d c:%u len %u -> %d byte(s) "
            "(pane %d)", hit.row, hit.col, hit.len, inserted,
            st->pane);

    /* advance to the next match; its selection becomes the group's
     * post state so Ctrl+Y restores it */
    bool found = win_edit_find(hwnd, pattern, len, flags, false, wrap, false, out);
    if (found) {
        BrdOpSelSnap post = sel_snap_of(st);
        brd_doc_group_post_sel(doc, &post);
    }
    return true;
}

bool win_edit_replace_all(HWND hwnd, const uint8_t *pattern, uint32_t len,
                          uint32_t flags, const uint8_t *rep,
                          uint32_t rep_len, int32_t *out_replaced)
{
    EditState *st = (EditState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (out_replaced) *out_replaced = 0;
    if (!st || !st->view.doc) return false;
    BrdDoc *doc = st->view.doc;

    uint32_t plen = 0;
    uint8_t *pat = find_pattern(pattern, len, &plen);
    if (!pat) return false;

    BrdFindQuery q = { flags, pat, plen };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    bool ok = brd_find_collect(doc, &q, &all, &count);
    if (!ok || count <= 0) {
        free(all);
        free(pat);
        return false;
    }

    uint8_t *rp = NULL;
    size_t rlen_sz = 0;
    if (rep_len > 0) {
        rp = brd_sesc_sanitize_external(rep, rep_len, &rlen_sz);
        if (!rp) {
            free(all);
            free(pat);
            return false;
        }
    }

    int caret_row = st->view.caret_row;
    int caret_col = st->view.caret_col;
    BrdEditInfo ei;
    bool done = brd_doc_replace_matches(doc, all, count, rp,
                                        (uint32_t)rlen_sz,
                                        caret_row, caret_col, &ei);
    if (!done) {
        free(rp);
        free(all);
        free(pat);
        return false;
    }

    drop_block(st);
    brd_view_clear_selection(&st->view);
    st->find_hit_valid = false;

    wrap_note_edit(st, &ei);
    int32_t cr = caret_row, cc = caret_col;
    brd_view_apply_edit_point(&st->view, &ei, &cr, &cc);
    after_edit(st, cr, cc);
    notify_doc_changed(st, &ei);

    win_log(WIN_LOG_INFO, "replace all: \"%.*s\" -> %d occurrence(s) "
            "(pane %d)", (int)plen, (const char *)pat, count, st->pane);

    free(rp);
    free(all);
    free(pat);
    if (out_replaced) *out_replaced = count;
    return true;
}

