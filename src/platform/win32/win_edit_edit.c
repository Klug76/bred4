#include "win_edit_internal.h"
#include "core/diag/brd_diag.h"
#include "core/brd_search.h"
#include <limits.h>

/* ── deletion of a stream selection (assume an outer undo group) ───── */

/* notify helpers are defined after after_edit; declared here because
 * delete_selection notifies first */
static void notify_doc_changed(EditState *st, const BrdEditInfo *ei);
static bool range_delete_bytes(const BrdEditInfo *del_ei, uint32_t *out_len);
static BrdEditInfo range_delete_ei(int r0, int c0, int r1, int c1,
                                   const BrdEditInfo *del_ei);
static bool acc_step_delta(const BrdEditInfo *ei, uint32_t *old_len,
                           uint32_t *new_len);

/* The merged end column must be snapshotted BEFORE the merge loop —
 * line lengths change under it (prototype trap #8). Returns false when
 * the document edit was refused; the selection then stays as it was. */
static bool delete_selection_ops(EditState *st, BrdEditInfo *out_ei)
{
    BrdView *v = &st->core.view;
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
    BrdDoc *doc = st->core.view.doc;
    int r0, c0, r1, c1;
    stream_sel_to_range(&st->core.view, &r0, &c0, &r1, &c1);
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

/* Rows one edit step touched. A line-count change moves every row below to
 * a new row number, so their old cache keys are stale as well. */
static void edit_step_rows(const BrdEditInfo *e, int *first, int *last)
{
    int f = e->row < 0 ? 0 : e->row;
    int l = f;
    if (e->is_line_prefix) {
        if (e->delta_rows > 0) l = f + e->delta_rows;
    } else if (e->is_series && e->series && e->series_count > 0) {
        const uint8_t *p = e->series;
        int mn = INT_MAX, mx = -1;
        for (int i = 0; i < e->series_count; i++) {
            uint32_t row;
            memcpy(&row, p, sizeof(row));
            if ((int)row < mn) mn = (int)row;
            if ((int)row > mx) mx = (int)row;
            p += 5 * sizeof(uint32_t);
        }
        if (mx >= 0) {
            f = mn;
            l = mx;
        }
    } else if (e->delta_rows != 0) {
        l = INT_MAX;
    }
    if (f < *first) *first = f;
    if (l > *last) *last = l;
}

void win_edit_edit_rows_range(const BrdEditInfo *ei, int *first, int *last)
{
    int f = INT_MAX, l = -1;
    for (const BrdEditInfo *e = ei; e; e = e->next)
        edit_step_rows(e, &f, &l);
    *first = f;
    *last = l;
}

void win_edit_invalidate_edit_rows(EditState *st, const BrdEditInfo *ei)
{
    if (!st || !ei || !st->renderer || !st->vt || !st->vt->invalidate_rows)
        return;
    int first = 0, last = 0;
    win_edit_edit_rows_range(ei, &first, &last);
    if (last < first) return;
    st->vt->invalidate_rows(st->renderer, first, last);
}

/* SYNCHRONOUS: the parent forwards the stack pointer to the sibling
 * panes; PostMessage would be use-after-free. */
static void notify_doc_note(EditState *st, const BrdEditInfo *steps,
                            const BrdEditInfo *wrap)
{
    win_edit_invalidate_edit_rows(st, steps);
    if (wrap && wrap != steps) win_edit_invalidate_edit_rows(st, wrap);
    BrdEditNote note = { steps, wrap ? wrap : steps };
    SendMessageW(GetParent(st->self), BRED4WM_DOC_CHANGED,
                 (WPARAM)st->self, (LPARAM)&note);
}

static void notify_doc_changed(EditState *st, const BrdEditInfo *ei)
{
    notify_doc_note(st, ei, ei);
}

bool win_edit_delete_selection(EditState *st)
{
    return delete_selection(st);
}

void win_edit_after_edit(EditState *st, int new_row, int new_col)
{
    after_edit(st, new_row, new_col);
}

void win_edit_notify_doc_changed(EditState *st, const BrdEditInfo *ei)
{
    notify_doc_changed(st, ei);
}

/* One range-shaped notification for a whole range multi-step edit. On a
 * zero-row range the sign of delta_cols carries the direction (delete
 * keeps it negative, insert never negative) because delta_rows carries
 * nothing; brd_view_apply_edit reads it as the discriminator. Byte
 * lengths travel in range_* only — never in delta_cols. */
BrdEditInfo range_ei(int r0, int c0, int r1, int c1, bool is_insert)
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

BrdEditInfo range_ei_len(int r0, int c0, int r1, int c1,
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
bool range_insert_bytes(const BrdEditInfo *ins_ei, uint32_t *out_len)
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

void edit_txn_begin(EditTxn *tx, EditState *st, BrdOpSelSnap pre,
                           bool range_group, bool open_group)
{
    memset(tx, 0, sizeof(*tx));
    tx->st = st;
    tx->doc = st->core.view.doc;
    tx->pre = pre;
    BrdView *v = &st->core.view;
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

bool edit_txn_delete(EditTxn *tx)
{
    return !tx->had_sel || delete_selection_ops(tx->st, &tx->del_ei);
}

void edit_txn_end(EditTxn *tx)
{
    if (!tx->group_open) return;
    brd_doc_end_group(tx->doc);
    tx->group_open = false;
}

void edit_txn_note_delete(EditTxn *tx)
{
    if (!tx->had_sel) return;
    tx->del_note = range_delete_ei(tx->r0, tx->c0, tx->r1, tx->c1,
                                   &tx->del_ei);
    wrap_note_edit(tx->st, &tx->del_note);
    tx->del_note_valid = true;
}

void edit_txn_finish(EditTxn *tx, const BrdEditInfo *ins_note,
                            int nr, int nc, bool post_sel)
{
    const BrdEditInfo *wrap = tx->wrap_note ? tx->wrap_note : ins_note;
    if (wrap) wrap_note_edit(tx->st, wrap);
    after_edit(tx->st, nr, nc);
    if (post_sel) {
        BrdOpSelSnap post = sel_snap_of(tx->st);
        brd_doc_group_post_sel(tx->doc, &post);
    }
    const BrdEditInfo *note = NULL;
    if (ins_note) {
        note = ins_note;
        if (tx->del_note_valid) {
            /* one message for the whole transaction: the selection delete
             * and the insert must map sibling points as one composition */
            tx->del_note.next = ins_note;
            note = &tx->del_note;
        }
    } else if (tx->del_note_valid) {
        note = &tx->del_note;
    }
    if (note)
        notify_doc_note(tx->st, note, tx->wrap_note ? tx->wrap_note : note);
}

/* ── typing ────────────────────────────────────────────────────────── */

/* Cluster strictly under the caret cell (not at its left edge): a cell
 * inside a tab or a wide cluster. Requires the E4 cell-first caret. */
bool caret_cluster_strict(EditState *st, int row, BrdGridCluster *out)
{
    BrdView *v = &st->core.view;
    if (!v->vspace || wrap_on(st) || v->caret_cell < 0
        || v->sel_mode == BRD_SEL_BLOCK)
        return false;
    BrdGridCluster cl;
    if (!brd_grid_cluster_at_cell(v->doc, row, v->caret_cell, &cl))
        return false;
    if (v->caret_cell <= (int32_t)cl.first_cell) return false;
    if (out) *out = cl;
    return true;
}

/* Replace a tab cluster with prefix spaces, `payload` and suffix spaces in
 * ONE undo step; the caret lands right after the payload. Typing, Tab and
 * overwrite inside a tab all use it (Delphi splits the tab to keep the
 * alignment). */
static void replace_tab_edit(EditState *st, int row,
                             const BrdGridCluster *cl,
                             uint32_t prefix, const uint8_t *payload,
                             uint32_t payload_len, uint32_t suffix)
{
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    size_t total = (size_t)prefix + payload_len + suffix;
    if ((uint64_t)payload_len + prefix + suffix > UINT32_MAX) return;
    uint8_t *buf = (uint8_t *)malloc(total ? total : 1);
    if (!buf) {
        brd_oom_report("malloc", "win_edit.tab.split", total, NULL);
        return;
    }
    memset(buf, ' ', (size_t)prefix);
    if (payload_len) memcpy(buf + prefix, payload, payload_len);
    memset(buf + prefix + payload_len, ' ', (size_t)suffix);

    EditTxn tx;
    edit_txn_begin(&tx, st, sel_snap_of(st), false, true);
    BrdEditInfo del;
    bool del_ok = brd_doc_delete_fwd(doc, row, (int)cl->byte_off,
                                     (int)cl->byte_len, &del);
    BrdEditInfo ins;
    int nr = row, nc = (int)cl->byte_off;
    bool ins_ok = false;
    if (del_ok)
        ins_ok = brd_doc_insert_bytes(doc, row, (int)cl->byte_off, buf,
                                      (uint32_t)total, &ins, &nr, &nc);
    edit_txn_end(&tx);
    free(buf);
    if (!ins_ok) {
        win_log(WIN_LOG_ERROR, "tab split: edit failed");
        if (del_ok) {
            notify_doc_changed(st, &del);
            after_edit(st, row, (int)cl->byte_off);
        }
        return;
    }
    del.next = &ins;
    nc -= (int)suffix;
    if (nc < (int)cl->byte_off) nc = (int)cl->byte_off;
    edit_txn_finish(&tx, &del, nr, nc, false);
}

void type_cp(EditState *st, uint32_t cp)
{
    LARGE_INTEGER ptc = { 0 };
    int prof = win_log_prof();
    if (prof) QueryPerformanceCounter(&ptc);
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    if (v->sel_mode == BRD_SEL_BLOCK) {
        uint8_t cp_bytes[8];
        int cp_len = brd_sesc_put_cp(cp_bytes, cp);
        if (cp_len <= 0) cp_len = brd_sesc_put_cp(cp_bytes, 0xFFFDu);
        bool ok = win_block_is_axis(st)
            ? win_block_axis_insert(st, cp_bytes, (uint32_t)cp_len)
            : win_block_replace(st, cp_bytes, (uint32_t)cp_len);
        if (!ok)
            win_log(WIN_LOG_ERROR, "type: block edit failed");
        if (prof)
            win_log(WIN_LOG_INFO, "prof: type_cp %.1f ms",
                    win_log_prof_ms(ptc));
        return;
    }
    drop_block(st);

    int row = v->caret_row, col = v->caret_col;
    BrdEditInfo ei;
    int nr = row, nc = col;
    bool ok;
    LARGE_INTEGER pins = { 0 };
    note_caret_cell(st);

    /* Virtual space: typing inserts the padding up to the caret cell and the
     * character as one doc edit, so history keeps one undo step and sibling
     * panes get one exact mapping. Overwrite has nothing to replace there. */
    if (!v->has_selection && caret_is_virtual(st)) {
        int32_t pad = v->caret_voff;
        uint8_t cp_bytes[8];
        int cp_len = brd_sesc_put_cp(cp_bytes, cp);
        if (cp_len <= 0) cp_len = brd_sesc_put_cp(cp_bytes, 0xFFFDu);
        size_t total = (size_t)pad + (size_t)cp_len;
        uint8_t *buf = (uint8_t *)malloc(total);
        if (!buf) {
            brd_oom_report("malloc", "win_edit.type.pad", total, NULL);
            return;
        }
        memset(buf, ' ', (size_t)pad);
        memcpy(buf + pad, cp_bytes, (size_t)cp_len);
        EditTxn vtx;
        edit_txn_begin(&vtx, st, sel_snap_of(st), true, false);
        BrdEditInfo vei;
        int vnr = row, vnc = col;
        bool vok = brd_doc_insert_bytes(doc, row, (uint32_t)col, buf,
                                        (uint32_t)total, &vei, &vnr, &vnc);
        edit_txn_end(&vtx);
        free(buf);
        if (!vok) {
            win_log(WIN_LOG_ERROR, "type: edit failed");
            return;
        }
        edit_txn_finish(&vtx, &vei, vnr, vnc, false);
        if (prof)
            win_log(WIN_LOG_INFO, "prof: type_cp %.1f ms",
                    win_log_prof_ms(ptc));
        return;
    }

    /* E4: inside a multi-cell cluster. A tab is split at the caret cell;
     * a wide glyph is replaced whole in overwrite mode and inserted at its
     * nearest byte edge otherwise (col_of_cell already snapped it). */
    BrdGridCluster cl;
    if (!v->has_selection && caret_cluster_strict(st, row, &cl)) {
        int32_t off = v->caret_cell - (int32_t)cl.first_cell;
        if (cl.kind == BRD_CLUSTER_TAB) {
            uint8_t cp_bytes[8];
            int cp_len = brd_sesc_put_cp(cp_bytes, cp);
            if (cp_len <= 0) cp_len = brd_sesc_put_cp(cp_bytes, 0xFFFDu);
            int32_t suffix = v->overwrite
                ? (int32_t)cl.cells - off - 1
                : (int32_t)cl.cells - off;
            if (suffix < 0) suffix = 0;
            replace_tab_edit(st, row, &cl, (uint32_t)off, cp_bytes,
                             (uint32_t)cp_len, (uint32_t)suffix);
            return;
        }
        if (v->overwrite) {
            EditTxn vtx;
            edit_txn_begin(&vtx, st, sel_snap_of(st), true, false);
            BrdEditInfo vei;
            int vnr = row, vnc = col;
            bool vok = brd_doc_overwrite_cp(doc, row, (int)cl.byte_off, cp,
                                            &vei, &vnr, &vnc);
            edit_txn_end(&vtx);
            if (!vok) {
                win_log(WIN_LOG_ERROR, "type: edit failed");
                return;
            }
            edit_txn_finish(&vtx, &vei, vnr, vnc, false);
            return;
        }
    }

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

#define ENTER_INDENT_COPY_MAX 4096u

/* Leading run to copy on Enter. Cell-first carets compare in cells: a snap
 * inside a tab can leave caret_col at the line end while the caret cell is
 * still inside the tab. */
static uint32_t enter_indent_copy(EditState *st, int row, int col,
                                  uint8_t *buf, bool *copy)
{
    BrdView *v = &st->core.view;
    uint32_t cells = 0;
    uint32_t run = brd_doc_leading_ws(v->doc, row, buf,
                                      ENTER_INDENT_COPY_MAX, &cells);
    bool inside = v->caret_cell >= 0 && !wrap_on(st)
        ? (uint32_t)v->caret_cell < cells
        : (uint32_t)col < run;
    *copy = !inside && run > 0;
    return run < ENTER_INDENT_COPY_MAX ? run : ENTER_INDENT_COPY_MAX;
}

void type_enter(EditState *st)
{
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    if (!doc) return;
    if (win_block_is_axis(st)) {
        if (!win_block_axis_enter(st))
            win_log(WIN_LOG_ERROR, "enter: axis edit failed");
        return;
    }
    drop_block(st);

    int row = v->caret_row, col = v->caret_col;
    BrdEditInfo ei;
    int nr = row, nc = col;
    bool ok;
    note_caret_cell(st);

    uint8_t *prefix = (uint8_t *)malloc(ENTER_INDENT_COPY_MAX);
    if (!prefix) {
        brd_oom_report("malloc", "win_edit.enter.indent",
                       ENTER_INDENT_COPY_MAX, NULL);
        return;
    }

    /* E4: Enter inside a tab materializes the tab as spaces, then breaks
     * the line at the caret cell; one undo step. */
    BrdGridCluster cl;
    if (!v->has_selection && caret_cluster_strict(st, row, &cl)
        && cl.kind == BRD_CLUSTER_TAB) {
        int32_t off = v->caret_cell - (int32_t)cl.first_cell;
        size_t nsp = cl.cells;
        uint8_t *spaces = (uint8_t *)malloc(nsp ? nsp : 1);
        if (!spaces) {
            brd_oom_report("malloc", "win_edit.enter.tab", nsp, NULL);
            free(prefix);
            return;
        }
        memset(spaces, ' ', nsp);
        bool icopy = false;
        uint32_t ilen = enter_indent_copy(st, row, col, prefix, &icopy);

        EditTxn tx;
        edit_txn_begin(&tx, st, sel_snap_of(st), false, true);
        BrdEditInfo del, ins, ent = { 0 }, ind, ent_wrap;
        bool del_ok = brd_doc_delete_fwd(doc, row, (int)cl.byte_off,
                                         (int)cl.byte_len, &del);
        int ir = row, ic = (int)cl.byte_off;
        bool ins_ok = del_ok
            && brd_doc_insert_bytes(doc, row, (int)cl.byte_off, spaces,
                                    (uint32_t)nsp, &ins, &ir, &ic);
        bool ent_ok = ins_ok
            && brd_doc_enter(doc, row, (int)cl.byte_off + (int)off,
                             &ent, &nr, &nc);
        if (ent_ok) {
            ent_wrap = ent;
            ent_wrap.next = NULL;
            tx.wrap_note = &ent_wrap;
        }
        bool ind_ok = true;
        if (ent_ok && icopy) {
            ind_ok = brd_doc_insert_bytes(doc, nr, 0, prefix, ilen,
                                          &ind, &ir, &ic);
            if (ind_ok) nc = ic;
        }
        edit_txn_end(&tx);
        free(spaces);
        free(prefix);
        if (!ent_ok) {
            win_log(WIN_LOG_ERROR, "enter: edit failed");
            if (ins_ok) {
                del.next = &ins;
                notify_doc_changed(st, &del);
                after_edit(st, ir, ic);
            } else if (del_ok) {
                notify_doc_changed(st, &del);
                after_edit(st, row, (int)cl.byte_off);
            }
            return;
        }
        del.next = &ins;
        ins.next = &ent;
        if (icopy) {
            if (ind_ok)
                ent.next = &ind;
            else
                win_log(WIN_LOG_ERROR, "enter: indent failed");
        }
        edit_txn_finish(&tx, &del, nr, nc, false);
        return;
    }

    EditTxn tx;
    edit_txn_begin(&tx, st, sel_snap_of(st), true, true);
    if (tx.had_sel) {
        if (!edit_txn_delete(&tx)) {
            edit_txn_end(&tx);
            free(prefix);
            return;
        }
        row = v->caret_row;
        col = v->caret_col;
    }
    bool icopy = false;
    uint32_t ilen = enter_indent_copy(st, row, col, prefix, &icopy);
    ok = brd_doc_enter(doc, row, col, &ei, &nr, &nc);
    BrdEditInfo ind, ent_wrap;
    if (ok) {
        ent_wrap = ei;
        ent_wrap.next = NULL;
        tx.wrap_note = &ent_wrap;
    }
    bool ind_ok = true;
    if (ok && icopy) {
        int ir = nr, ic = nc;
        ind_ok = brd_doc_insert_bytes(doc, nr, 0, prefix, ilen,
                                      &ind, &ir, &ic);
        if (ind_ok) nc = ic;
    }
    edit_txn_end(&tx);
    free(prefix);
    if (!ok) {
        win_log(WIN_LOG_ERROR, "enter: edit failed");
        if (tx.had_sel) {
            edit_txn_note_delete(&tx);
            edit_txn_finish(&tx, NULL, v->caret_row, v->caret_col, false);
        }
        return;
    }
    if (icopy) {
        if (ind_ok)
            ei.next = &ind;
        else
            win_log(WIN_LOG_ERROR, "enter: indent failed");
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
    BrdView *v = &st->core.view;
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
    bool top_at_line_start = v->has_selection
                          && v->sel_mode == BRD_SEL_STREAM
                          && v->sel_row0 == r0 && v->sel_col0 == 0;
    bool caret_at_line_start = v->caret_row == r0 && v->caret_col == 0;
    bool anchor_at_line_start = st->core.anchor_row == r0 && st->core.anchor_col == 0;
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

    if (st->core.anchor_row >= r0 && st->core.anchor_row <= r1) {
        int arow = st->core.anchor_row;
        int acol = st->core.anchor_col + deltas[arow - r0];
        int len = (int)brd_doc_line_len(doc, arow);
        if (acol < 0) acol = 0;
        if (acol > len) acol = len;
        st->core.anchor_col = acol;
    }
    brd_view_shift_rows(v, r0, r1, deltas);
    /* An endpoint that sat at the line start keeps that place: the new
     * indent becomes part of the selection instead of sticking out. */
    if (top_at_line_start) v->sel_col0 = 0;
    if (caret_at_line_start) v->caret_col = 0;
    if (anchor_at_line_start) st->core.anchor_col = 0;
    edit_txn_finish(&tx, &ei, v->caret_row, v->caret_col, true);
    free(deltas);
}

/* Rows a line-oriented command applies to: the rows of a BLOCK rectangle, a
 * stream selection (a selection ending at col 0 does not include its last
 * row), or the whole document without a selection. */
static void line_command_rows(const BrdView *v, int line_count,
                              int *r0, int *r1)
{
    if (v->has_selection && v->sel_mode == BRD_SEL_BLOCK) {
        *r0 = v->blk_r0;
        *r1 = v->blk_r1;
    } else if (v->has_selection && v->sel_mode == BRD_SEL_STREAM) {
        stream_selected_rows(v, r0, r1);
    } else {
        *r0 = 0;
        *r1 = line_count - 1;
    }
    if (*r0 < 0) *r0 = 0;
    if (*r1 >= line_count) *r1 = line_count - 1;
}

/* Common tail of a line-oriented series command: wrap invalidation, point
 * mapping, the post-edit selection snapshot and one notification. A BLOCK
 * rectangle is kept: its cell coordinates stay valid. */
static void line_series_commit(EditState *st, const BrdEditInfo *ei,
                               bool block)
{
    BrdView *v = &st->core.view;
    wrap_note_edit(st, ei);
    if (block) {
        if (v->caret_cell >= 0)
            block_set_active(st, v->caret_row, v->caret_cell);
        else
            set_caret(st, v->caret_row, v->caret_col, true);
    } else {
        brd_view_apply_edit(v, ei);
        brd_view_apply_edit_point(v, ei, &st->core.anchor_row, &st->core.anchor_col);
        if (v->caret_cell >= 0)
            set_caret_cell(st, v->caret_row, v->caret_cell, v->caret_col, true);
        else
            set_caret(st, v->caret_row, v->caret_col, true);
    }
    finish_caret(st);
    BrdOpSelSnap post = sel_snap_of(st);
    brd_doc_group_post_sel(v->doc, &post);
    win_edit_notify_doc_changed(st, ei);
}

/* Convert the leading run of the selected rows. The block cells stay valid
 * because conversion preserves the visual width of the leading run, so the
 * rectangle is kept as is. */
static void convert_indent_lines(EditState *st, bool to_spaces)
{
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    if (!doc || doc->line_count <= 0) return;

    bool block = v->has_selection && v->sel_mode == BRD_SEL_BLOCK;
    int r0, r1;
    line_command_rows(v, doc->line_count, &r0, &r1);
    if (r0 > r1) return;

    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);
    BrdEditInfo ei;
    bool ok = brd_doc_convert_indent(doc, r0, r1, to_spaces, true,
                                     v->caret_row, v->caret_col, &ei);
    brd_doc_end_group(doc);
    if (!ok) {
        win_log(WIN_LOG_ERROR, "convert indent: edit failed");
        return;
    }
    if (!ei.is_series) return;   /* already in the target style: no record */

    line_series_commit(st, &ei, block);
}

/* Trim trailing spaces/tabs of the selected rows (whole document without a
 * selection). A whitespace-only line becomes empty; the rectangle of a
 * BLOCK selection is kept, its cells may now sit past the trimmed EOL. */
static void trim_trailing_ws(EditState *st)
{
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    if (!doc || doc->line_count <= 0) return;

    bool block = v->has_selection && v->sel_mode == BRD_SEL_BLOCK;
    int r0, r1;
    line_command_rows(v, doc->line_count, &r0, &r1);
    if (r0 > r1) return;

    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);
    BrdEditInfo ei;
    bool ok = brd_doc_trim_trailing_ws(doc, r0, r1,
                                       v->caret_row, v->caret_col, &ei);
    brd_doc_end_group(doc);
    if (!ok) {
        win_log(WIN_LOG_ERROR, "trim trailing whitespace: edit failed");
        return;
    }
    if (!ei.is_series) return;   /* every tail is already clean: no record */

    line_series_commit(st, &ei, block);
}

static void tab_insert_spaces(EditState *st)
{
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    if (!doc) return;
    drop_block(st);

    int row = v->caret_row, col = v->caret_col;
    int tab_size = doc->tab_size > 0 ? doc->tab_size : 1;

    /* E4: inside a tab the tab is split at the caret cell and the stop is
     * counted from that cell; one undo step, alignment preserved. */
    BrdGridCluster cl;
    if (!v->has_selection && caret_cluster_strict(st, row, &cl)
        && cl.kind == BRD_CLUSTER_TAB) {
        int32_t off = v->caret_cell - (int32_t)cl.first_cell;
        int32_t suffix = (int32_t)cl.cells - off;
        if (suffix < 0) suffix = 0;
        int n = tab_size - (int)(v->caret_cell % tab_size);
        if (n < 1) n = tab_size;
        uint8_t spaces[16];
        if (n > (int)sizeof spaces) n = (int)sizeof spaces;
        memset(spaces, ' ', (size_t)n);
        replace_tab_edit(st, row, &cl, (uint32_t)off, spaces,
                         (uint32_t)n, (uint32_t)suffix);
        return;
    }

    /* Virtual space: the padding up to the caret cell is materialized first,
     * then the tab stop is counted from that cell; both go in one doc edit
     * (one undo step). Padding is always spaces, like typing and paste. */
    int32_t pad = 0;
    if (!v->has_selection && v->vspace && !wrap_on(st))
        pad = v->caret_voff;
    uint8_t stack_spaces[16];
    uint8_t *heap_spaces = NULL;
    uint8_t *spaces = stack_spaces;
    if (pad > 0) {
        heap_spaces = (uint8_t *)malloc((size_t)pad + sizeof stack_spaces);
        if (!heap_spaces) {
            brd_oom_report("malloc", "win_edit.tab.pad",
                           (size_t)pad + sizeof stack_spaces, NULL);
            return;
        }
        spaces = heap_spaces;
    }

    EditTxn tx;
    edit_txn_begin(&tx, st, sel_snap_of(st), true, v->has_selection);
    if (tx.had_sel) {
        if (!edit_txn_delete(&tx)) {
            edit_txn_end(&tx);
            free(heap_spaces);
            return;
        }
        row = v->caret_row;
        col = v->caret_col;
    }
    uint32_t cell = pad > 0
        ? (uint32_t)v->caret_cell
        : brd_grid_cell_of_col(doc, row, (uint32_t)col);
    int n = tab_size - (int)(cell % (uint32_t)tab_size);
    if (n < 1) n = tab_size;
    if (n > (int)sizeof stack_spaces) n = (int)sizeof stack_spaces;
    int total = pad + n;
    memset(spaces, ' ', (size_t)total);

    BrdEditInfo ei;
    int nr = row, nc = col;
    bool ok = brd_doc_insert_bytes(doc, row, (uint32_t)col, spaces,
                                   (uint32_t)total, &ei, &nr, &nc);
    edit_txn_end(&tx);
    free(heap_spaces);
    if (!ok) {
        win_log(WIN_LOG_ERROR, "tab: edit failed");
        if (tx.had_sel) {
            edit_txn_note_delete(&tx);
            edit_txn_finish(&tx, NULL, v->caret_row, v->caret_col, false);
        }
        return;
    }
    edit_txn_note_delete(&tx);
    edit_txn_finish(&tx, &ei, nr, nc, false);
}

void handle_tab(EditState *st, bool shift)
{
    BrdView *v = &st->core.view;
    if (v->sel_mode == BRD_SEL_BLOCK && v->has_selection) {
        win_block_tab(st, shift);
        return;
    }
    if (shift) {
        indent_lines(st, true);
        return;
    }
    if (v->has_selection && v->sel_mode == BRD_SEL_STREAM
        && v->sel_row0 != v->sel_row1) {
        indent_lines(st, false);
        return;
    }
    if (v->doc && brd_doc_indent_spaces(v->doc, v->caret_row)) {
        tab_insert_spaces(st);
        return;
    }
    type_cp(st, 0x09);
}

/* ── backspace / delete ────────────────────────────────────────────── */

static void backspace(EditState *st)
{
    BrdView *v = &st->core.view;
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
    if (caret_is_virtual(st)) {
        int32_t nc = v->caret_cell - 1;
        int len = (int)brd_doc_line_len(doc, row);
        if (v->caret_voff > 1)
            set_caret_cell(st, row, nc, len, true);
        else
            set_caret(st, row, len, true);
        finish_caret(st);
        return;
    }
    if (row == 0 && col == 0) return;

    int count;
    if (col == 0) {
        count = 1;                     /* brd_doc_backspace merges at col 0 */
    } else {
        /* the renderer map is a viewport window: use it while it sees the
         * cluster, fall back to the document walk when it does not */
        int prev = st->vt->col_step(st->renderer, v, row, col, -1);
        if (prev >= col)
            prev = (int)brd_doc_col_step(doc, row, (uint32_t)col, -1);
        if (prev >= col) return;
        count = col - prev;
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
    BrdView *v = &st->core.view;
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

    /* E4: Delete removes the whole cluster under the caret (tab or wide
     * glyph) — the glyph is never cut. */
    BrdGridCluster cl;
    if (caret_cluster_strict(st, row, &cl)) {
        BrdEditInfo del;
        if (!brd_doc_delete_fwd(doc, row, (int)cl.byte_off,
                                (int)cl.byte_len, &del)) {
            win_log(WIN_LOG_ERROR, "delete: edit failed");
            return;
        }
        wrap_note_edit(st, &del);
        after_edit(st, row, (int)cl.byte_off);
        notify_doc_changed(st, &del);
        return;
    }
    if (col >= (int)caret_line_len(st) && row >= v->doc->line_count - 1)
        return;

    int count;
    if (col >= (int)brd_doc_line_len(doc, row)) {
        count = 1;                     /* delete_fwd at EOL merges */
    } else {
        int next = st->vt->col_step(st->renderer, v, row, col, +1);
        if (next <= col)
            next = (int)brd_doc_col_step(doc, row, (uint32_t)col, +1);
        if (next <= col) return;
        count = next - col;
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
    BrdView *v = &st->core.view;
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
    BrdView *v = &st->core.view;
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
        win_log(WIN_LOG_ERROR,
                "delete line: edit failed (r0=%d r1=%d len=%d tail=%d)",
                r0, r1, last_len, (int)has_tail);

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

/* Add one undo/redo step to the group total; false when the step is not a
 * same-row in-place edit with a known length. The accumulated row/col is
 * the group's net replacement span: the minimum column on one row. */
static bool acc_step_note(const BrdEditInfo *ei, int *row, int *col,
                          uint32_t *old_len, uint32_t *new_len)
{
    if (ei->is_series || ei->is_line_prefix
        || ei->delta_rows != 0 || ei->delta_cols == 0)
        return false;
    if (*row < 0) {
        *row = ei->row;
        *col = ei->col;
    } else if (ei->row != *row) {
        return false;
    } else if (ei->col < *col) {
        *col = ei->col;
    }
    if (ei->delta_cols < 0) *old_len += (uint32_t)(-ei->delta_cols);
    else                    *new_len += (uint32_t)ei->delta_cols;
    return true;
}

/* Collected per-step eis of one undo/redo group. The notification is the
 * exact sequence the document went through, so sibling panes map points
 * through the real edits instead of a guessed net range. */
typedef struct {
    BrdEditInfo  inline_buf[8];
    BrdEditInfo *v;
    int          n, cap;
    bool         oom;
} NoteChain;

static void note_chain_init(NoteChain *c)
{
    c->v   = c->inline_buf;
    c->n   = 0;
    c->cap = (int)(sizeof c->inline_buf / sizeof c->inline_buf[0]);
    c->oom = false;
}

static void note_chain_push(NoteChain *c, const BrdEditInfo *ei)
{
    if (c->oom) return;
    if (c->n == c->cap) {
        int nc = c->cap * 2;
        BrdEditInfo *nv = (BrdEditInfo *)malloc((size_t)nc * sizeof *nv);
        if (!nv) {
            c->oom = true;
            return;
        }
        memcpy(nv, c->v, (size_t)c->n * sizeof *nv);
        if (c->v != c->inline_buf) free(c->v);
        c->v   = nv;
        c->cap = nc;
    }
    c->v[c->n] = *ei;
    c->v[c->n].next = NULL;
    c->n++;
}

static void note_chain_free(NoteChain *c)
{
    if (c->v != c->inline_buf) free(c->v);
}

static void undo_redo(EditState *st, bool redo)
{
    BrdDoc *doc = st->core.view.doc;
    if (!doc) return;

    typedef bool (*StepFn)(BrdDoc *, BrdEditInfo *, int *, int *,
                           bool *, BrdGroupRange *, BrdOpSelSnap *);
    StepFn step = redo ? brd_doc_redo : brd_doc_undo;

    BrdEditInfo ei = { 0 };
    int nr = 0, nc = 0;
    bool more = false;
    BrdGroupRange range;
    memset(&range, 0, sizeof(range));
    BrdOpSelSnap snap = {0};   /* surviving value = the completing op's */
    int before_lines = doc->line_count;
    uint32_t acc_old = 0, acc_new = 0;
    bool acc_ok = true;
    int acc_row = -1, acc_col = 0;
    NoteChain chain;
    note_chain_init(&chain);
    if (!step(doc, &ei, &nr, &nc, &more, &range, &snap)) {
        bool nothing = redo ? !brd_doc_can_redo(doc) : !brd_doc_can_undo(doc);
        win_log(nothing ? WIN_LOG_DEBUG : WIN_LOG_ERROR, "%s: %s",
                redo ? "redo" : "undo",
                nothing ? "nothing to do" : "step failed");
        return;
    }
    note_chain_push(&chain, &ei);
    acc_ok = acc_step_note(&ei, &acc_row, &acc_col, &acc_old, &acc_new)
             && acc_ok;
    while (more) {
        if (!step(doc, &ei, &nr, &nc, &more, &range, &snap)) {
            win_log(WIN_LOG_ERROR, "%s: group stopped on a failed step",
                    redo ? "redo" : "undo");
            break;
        }
        note_chain_push(&chain, &ei);
        acc_ok = acc_step_note(&ei, &acc_row, &acc_col, &acc_old, &acc_new)
                 && acc_ok;
    }
    brd_doc_undo_seal(doc);

    /* The wrap layout needs the NET effect: a step chain cannot be applied
     * step by step against the final document (an intermediate row may no
     * longer exist). Point mapping, on the other hand, is exact only with
     * the step chain. */
    int after_lines = doc->line_count;
    int actual = after_lines - before_lines;
    BrdEditInfo wrap_ei;
    if (range.has_range) {
        bool is_insert = redo ? range.is_insert : !range.is_insert;
        int planned = is_insert ? (range.row1 - range.row0)
                                : -(range.row1 - range.row0);
        if (actual != planned) {
            wrap_ei = applied_group_ei(range.row0, range.col0, before_lines,
                                       after_lines, is_insert, nc);
        } else {
            wrap_ei = (acc_ok && range.row0 == range.row1)
                ? range_ei_len(range.row0, range.col0, range.row1, range.col1,
                               is_insert, acc_old, acc_new)
                : range_ei(range.row0, range.col0, range.row1, range.col1,
                           is_insert);
        }
    } else if (acc_ok && acc_row >= 0 && actual == 0) {
        wrap_ei = (BrdEditInfo){
            .row = acc_row, .col = acc_col,
            .delta_cols = (int)acc_new - (int)acc_old,
            .range_len_known = true,
            .range_old_len = acc_old, .range_new_len = acc_new,
        };
    } else {
        wrap_ei = ei;
        if (!wrap_ei.is_line_prefix && !wrap_ei.is_series
            && wrap_ei.delta_rows != actual)
            wrap_ei = applied_group_ei(wrap_ei.row, wrap_ei.col, before_lines,
                                       after_lines, actual > 0, wrap_ei.col);
    }

    /* Notify before the local restore: a line-prefix op's line_deltas
     * may point into the history payload, and restore/finish can touch
     * the pool. Undo runs the group's store direction backwards, redo
     * runs it forwards, so the chain is in the order the doc saw. */
    wrap_note_edit(st, &wrap_ei);
    if (chain.n > 0 && !chain.oom) {
        for (int i = 0; i + 1 < chain.n; i++)
            chain.v[i].next = &chain.v[i + 1];
        notify_doc_note(st, chain.v, &wrap_ei);
    } else {
        notify_doc_note(st, &ei, &wrap_ei);   /* OOM: last step only */
    }
    note_chain_free(&chain);

    /* The recorded pane state wins; without one (snapshot-less push
     * paths, commands that dropped the selection) fall back to the
     * group pivot and no selection — the old behavior. */
    if (win_sel_snap_has_sel(&snap)) {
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
        brd_view_clear_selection(&st->core.view);
        after_edit(st, nr, nc);
        st->core.anchor_row = st->core.view.caret_row;
        st->core.anchor_col = st->core.view.caret_col;
    }
    goal_of_caret(st);
}

/* ── clipboard ─────────────────────────────────────────────────────── */

/* Internal bytes -> UTF-16 with CRLF terminators (the CF_UNICODETEXT
 * convention); a lone LF or CR also becomes a pair. Sizes when w is
 * NULL, fills otherwise (w must hold the sized count). Byte escapes
 * have no Unicode representation: they become U+FFFD (valid to other
 * apps); the raw bytes survive only in the document/save path. */
/* ── movement ──────────────────────────────────────────────────────── */

static void exec_find_escape(EditState *st, int dir)
{
    if (!st->core.view.doc) return;
    int out_row = 0;
    uint32_t out_col = 0;
    if (!brd_doc_find_escape(st->core.view.doc, st->core.view.caret_row,
                             (uint32_t)st->core.view.caret_col, dir,
                             &out_row, &out_col)) {
        win_toast_show(L"No undecodable byte found.");
        return;
    }

    drop_block(st);
    brd_view_clear_selection(&st->core.view);
    st->core.anchor_row = out_row;
    st->core.anchor_col = (int)out_col;
    st->core.banchor_row = out_row;
    st->core.banchor_cell = brd_grid_cell_of_col(st->core.view.doc, out_row, out_col);
    set_caret(st, out_row, (int)out_col, true);
    finish_caret(st);
}

static void exec_find_error(EditState *st, int dir)
{
    BrdDoc *doc = st->core.view.doc;
    if (!doc) return;
    BrdDiagSpan s;
    if (!brd_diag_next(doc, st->core.view.caret_row,
                       (uint32_t)st->core.view.caret_col, dir, &s)) {
        win_toast_show(L"No errors found.");
        return;
    }
    drop_block(st);
    brd_view_clear_selection(&st->core.view);
    uint32_t len = brd_doc_line_len(doc, (int)s.row);
    uint32_t start = s.start < len ? s.start : len;
    uint32_t end = s.end > start ? s.end : start + 1;
    if (end > len) end = len;
    st->core.anchor_row = (int)s.row;
    st->core.anchor_col = (int)start;
    set_caret(st, (int)s.row, (int)end, true);
    brd_view_set_stream(&st->core.view, (int)s.row, (int)start,
                        st->core.view.caret_row, st->core.view.caret_col);
    st->core.banchor_row = st->core.view.caret_row;
    st->core.banchor_cell = brd_grid_cell_of_col(doc, st->core.view.caret_row,
                                            (uint32_t)st->core.view.caret_col);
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
    case BRED4CMD_NEXT_ERROR:
        exec_find_error(st, +1);
        return;
    case BRED4CMD_PREV_ERROR:
        exec_find_error(st, -1);
        return;
    case BRED4CMD_BLOCK_CHAR_LEFT:
    case BRED4CMD_BLOCK_CHAR_RIGHT:
    case BRED4CMD_BLOCK_LINE_UP:
    case BRED4CMD_BLOCK_LINE_DOWN:
        exec_block_move(st, cmd, extend);
        return;
    case BRED4CMD_DELETE_BACK:
        if (st->core.view.sel_mode == BRD_SEL_BLOCK) {
            if (win_block_is_axis(st)) {
                if (!win_block_axis_backspace(st))
                    win_log(WIN_LOG_ERROR, "backspace: axis edit failed");
            } else {
                win_block_delete(st);
            }
            return;
        }
        backspace(st);
        return;
    case BRED4CMD_DELETE_FWD:
        if (st->core.view.sel_mode == BRD_SEL_BLOCK) {
            if (win_block_is_axis(st)) {
                if (!win_block_axis_delete(st))
                    win_log(WIN_LOG_ERROR, "delete: axis edit failed");
            } else {
                win_block_delete(st);
            }
            return;
        }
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
        BrdView *v = &st->core.view;
        if (!v->doc) return;
        drop_block(st);
        st->core.anchor_row = 0;
        st->core.anchor_col = 0;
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
        if (!st->find_open && st->core.view.sel_mode != BRD_SEL_NONE) {
            brd_view_clear_selection(&st->core.view);
            InvalidateRect(st->self, NULL, FALSE);
            return;
        }
        SendMessageW(GetParent(st->self), BRED4WM_ESCAPE, 0, 0);
        return;
    case BRED4CMD_CLEAR_SELECTION:
        brd_view_clear_selection(&st->core.view);
        InvalidateRect(st->self, NULL, FALSE);
        return;
    case BRED4CMD_OUTDENT:
        indent_lines(st, true);
        return;
    case BRED4CMD_TOGGLE_OVERWRITE:
        st->core.view.overwrite = !st->core.view.overwrite;
        brd_doc_undo_seal(st->core.view.doc);
        kill_seal(st);
        restart_blink(st);
        InvalidateRect(st->self, NULL, FALSE);
        win_log(WIN_LOG_INFO, "overwrite: %d", (int)st->core.view.overwrite);
        return;
    case BRED4CMD_TOGGLE_INVISIBLES:
        /* window-wide like wrap: the parent applies it to every pane */
        SendMessageW(GetParent(st->self), BRED4WM_SET_INVIS,
                     (WPARAM)(st->core.view.show_invisibles ? FALSE : TRUE), 0);
        return;
    case BRED4CMD_TOGGLE_CROSSHAIR:
        st->core.view.show_crosshair = !st->core.view.show_crosshair;
        InvalidateRect(st->self, NULL, FALSE);
        win_log(WIN_LOG_INFO, "crosshair: %d", (int)st->core.view.show_crosshair);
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
        win_edit_cmd_copy(st, false);
        return;
    case BRED4CMD_CUT:
        win_edit_cmd_copy(st, true);
        return;
    case BRED4CMD_PASTE:
        win_edit_cmd_paste(st);
        return;
    case BRED4CMD_PASTE_PLAIN:
        win_edit_cmd_paste_ex(st, true);
        return;
    case BRED4CMD_CONVERT_SPACES:
        convert_indent_lines(st, true);
        return;
    case BRED4CMD_CONVERT_TABS:
        convert_indent_lines(st, false);
        return;
    case BRED4CMD_TRIM_TRAILING:
        trim_trailing_ws(st);
        return;
    case BRED4CMD_SCROLL_LINE_UP:
        scroll_to_rows(st, st->core.view.v_scroll - 1);
        return;
    case BRED4CMD_SCROLL_LINE_DOWN:
        scroll_to_rows(st, st->core.view.v_scroll + 1);
        return;
    case BRED4CMD_SCROLL_PAGE_UP:
        scroll_to_rows(st, st->core.view.v_scroll - visible_rows(st));
        return;
    case BRED4CMD_SCROLL_PAGE_DOWN:
        scroll_to_rows(st, st->core.view.v_scroll + visible_rows(st));
        return;
    case BRED4CMD_SCROLL_CHAR_LEFT:
        scroll_to_cells(st, st->core.view.h_scroll - 1);
        return;
    case BRED4CMD_SCROLL_CHAR_RIGHT:
        scroll_to_cells(st, st->core.view.h_scroll + 1);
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
    { 'V', HKMOD_CTRL | HKMOD_SHIFT, BRED4CMD_PASTE_PLAIN },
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
    { VK_F8, 0,                      BRED4CMD_NEXT_ERROR },
    { VK_F8, HKMOD_SHIFT,            BRED4CMD_PREV_ERROR },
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

/* Shared tail of the find entry points: search from an explicit point,
 * retry from the document edge when wrapping, and apply the hit. */
static bool find_run(EditState *st, const uint8_t *pat, uint32_t plen,
                     uint32_t flags, bool backward, bool wrap,
                     int32_t from_row, uint32_t from_col,
                     BrdFindOutcome *out)
{
    BrdDoc *doc = st->core.view.doc;
    BrdFindQuery q = { flags, pat, plen };
    BrdFindStats stats = { 0, 0 };
    BrdFindMatch hit = { 0, 0, 0 };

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
        return false;
    }

    drop_block(st);
    brd_view_clear_selection(&st->core.view);
    int anchor_row = hit.row;
    int anchor_col = backward ? (int)(hit.col + hit.len) : (int)hit.col;
    st->core.anchor_row  = anchor_row;
    st->core.anchor_col  = anchor_col;
    set_caret(st, hit.row,
              backward ? (int)hit.col : (int)(hit.col + hit.len), true);
    brd_view_set_stream(&st->core.view, anchor_row, anchor_col,
                        st->core.view.caret_row, st->core.view.caret_col);
    st->core.banchor_row  = st->core.view.caret_row;
    st->core.banchor_cell = brd_grid_cell_of_col(doc, st->core.view.caret_row,
                                            (uint32_t)st->core.view.caret_col);
    finish_caret(st);
    /* the caret is on the far edge of the direction: reveal the match
     * itself as well (whole when it fits, a peek next to the caret else) */
    ensure_match_visible(st);

    st->core.find_hit         = hit;
    st->core.find_hit_valid   = true;
    st->core.find_hit_version = doc->content_version;
    st->core.find_total       = stats.total;
    st->core.find_rank        = stats.rank;

    if (out) {
        out->found = true;
        out->total = stats.total;
        out->rank  = stats.rank;
    }
    return true;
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
    if (!st || !st->core.view.doc) return false;

    uint32_t plen = 0;
    uint8_t *pat = find_pattern(pattern, len, &plen);
    if (!pat) return false;

    BrdDoc *doc = st->core.view.doc;
    int32_t  from_row = st->core.view.caret_row;
    uint32_t from_col = (uint32_t)st->core.view.caret_col;
    bool fresh_hit = st->core.find_hit_valid
                  && st->core.find_hit_version == doc->content_version;
    if (fresh_hit && restart) {
        from_row = st->core.find_hit.row;
        from_col = st->core.find_hit.col;
    } else if (fresh_hit
               && st->core.find_hit.row == from_row
               && from_col >= st->core.find_hit.col
               && from_col <= st->core.find_hit.col + st->core.find_hit.len) {
        from_col = backward ? st->core.find_hit.col
                            : st->core.find_hit.col + st->core.find_hit.len;
    }

    bool found = find_run(st, pat, plen, flags, backward, wrap,
                          from_row, from_col, out);
    free(pat);
    return found;
}

bool win_edit_find_live(HWND hwnd, const uint8_t *pattern, uint32_t len,
                        uint32_t flags, bool wrap, int32_t anchor_row,
                        uint32_t anchor_col, BrdFindOutcome *out)
{
    EditState *st = (EditState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (out) {
        out->found = false;
        out->total = 0;
        out->rank  = 0;
    }
    if (!st || !st->core.view.doc) return false;

    uint32_t plen = 0;
    uint8_t *pat = find_pattern(pattern, len, &plen);
    if (!pat) return false;

    if (anchor_row < 0) {
        if (st->core.view.has_selection
            && st->core.view.sel_mode == BRD_SEL_STREAM) {
            anchor_row = st->core.view.sel_row0;
            anchor_col = (uint32_t)st->core.view.sel_col0;
        } else {
            anchor_row = st->core.view.caret_row;
            anchor_col = (uint32_t)st->core.view.caret_col;
        }
    }

    bool found = find_run(st, pat, plen, flags, false, wrap,
                          anchor_row, anchor_col, out);
    free(pat);
    return found;
}

bool win_edit_find_state(HWND edit, BrdFindOutcome *out)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    bool fresh = st && st->core.view.doc && st->core.find_hit_valid
              && st->core.find_hit_version == st->core.view.doc->content_version;
    if (out) {
        out->found = fresh;
        out->total = fresh ? st->core.find_total : 0;
        out->rank  = fresh ? st->core.find_rank : 0;
    }
    return fresh;
}

bool win_edit_find_count(HWND edit, const uint8_t *pattern, uint32_t len,
                         uint32_t flags, int32_t *out_count)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (out_count) *out_count = 0;
    if (!st || !st->core.view.doc) return false;

    uint32_t plen = 0;
    uint8_t *pat = find_pattern(pattern, len, &plen);
    if (!pat) return false;

    BrdFindQuery q = { flags, pat, plen };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    bool ok = brd_find_collect(st->core.view.doc, &q, &all, &count);
    free(all);
    free(pat);
    if (ok && out_count) *out_count = count;
    return ok;
}

size_t win_edit_find_prefill(HWND hwnd, WCHAR *out, size_t cap,
                             int32_t *out_row, uint32_t *out_col)
{
    EditState *st = (EditState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (out_row) *out_row = -1;
    if (out_col) *out_col = 0;
    if (!out || cap == 0) return 0;
    out[0] = 0;
    if (!st || !st->core.view.doc) return 0;
    BrdView *v = &st->core.view;

    const uint8_t *bytes = NULL;
    uint32_t len = 0;
    int32_t  src_row = -1;
    uint32_t src_col = 0;
    if (v->has_selection && v->sel_mode == BRD_SEL_STREAM
        && v->sel_row0 == v->sel_row1) {
        BrdLineBytes lb = brd_doc_line_bytes(v->doc, v->sel_row0);
        uint32_t from = (uint32_t)v->sel_col0;
        uint32_t n = (uint32_t)(v->sel_col1 - v->sel_col0);
        if (n > 0 && n <= 256 && from <= lb.len && n <= lb.len - from) {
            bytes = lb.ptr + from;
            len = n;
            src_row = v->sel_row0;
            src_col = from;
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
                src_row = v->caret_row;
                src_col = s;
            }
        }
    }
    if (!bytes || !len) return 0;
    if (out_row) *out_row = src_row;
    if (out_col) *out_col = src_col;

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
    if (!st || !st->core.view.doc) return false;
    BrdDoc *doc = st->core.view.doc;

    bool fresh = st->core.find_hit_valid
              && st->core.find_hit_version == doc->content_version;
    /* Always re-evaluate with the current pattern: a live query with no
     * matches leaves the older match selected, and Replace must not edit
     * text that no longer matches. */
    if (!win_edit_find(hwnd, pattern, len, flags, false, wrap, fresh, out))
        return false;

    BrdFindMatch hit = st->core.find_hit;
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
        st->core.find_hit_valid = false;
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
    st->core.find_hit_valid = false;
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
    if (!st || !st->core.view.doc) return false;
    BrdDoc *doc = st->core.view.doc;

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

    int caret_row = st->core.view.caret_row;
    int caret_col = st->core.view.caret_col;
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
    brd_view_clear_selection(&st->core.view);
    st->core.find_hit_valid = false;

    wrap_note_edit(st, &ei);
    int32_t cr = caret_row, cc = caret_col;
    brd_view_apply_edit_point(&st->core.view, &ei, &cr, &cc);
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

