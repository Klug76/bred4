#include "win_edit_internal.h"
#include "core/diag/brd_diag.h"
#include "core/brd_search.h"
#include <limits.h>

static void notify_doc_note(EditState *st, const BrdEditInfo *steps,
                            const BrdEditInfo *wrap);

uint64_t win_edit_now_us(EditState *st)
{
    if (st->headless) return st->headless_us;
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    if (freq.QuadPart <= 0) return 0;
    return (uint64_t)((double)now.QuadPart * 1000000.0
                      / (double)freq.QuadPart);
}

BrdEditViewport win_edit_viewport(EditState *st)
{
    BrdEditViewport vp = { visible_rows(st), visible_cells(st) };
    return vp;
}

/* Wrap layout width is win's floor: the +1 in win_edit_viewport is the
 * EOL pad of the reveal/scroll math, not a cell the layout may use. */
BrdEditViewport win_edit_wrap_viewport(EditState *st)
{
    BrdEditViewport vp = { visible_rows(st), visible_cells(st) - 1 };
    return vp;
}

/* Core caret tail: the core already clamped, revealed the caret and armed
 * the undo seal; the platform adds blink/scrollbar/scan/status. */
static void edit_env_caret(void *ud)
{
    EditState *st = (EditState *)ud;
    restart_blink(st);
    if (st->core.seal_armed) restart_seal_timer(st);
    update_scrollbar(st);
    scan_timer_sync(st);
    InvalidateRect(st->self, NULL, FALSE);
    SendMessageW(GetParent(st->self), BRED4WM_CARET, (WPARAM)st->self, 0);
}

static void edit_env_note(void *ud, const BrdEditNote *note)
{
    EditState *st = (EditState *)ud;
    notify_doc_note(st, note->steps, note->wrap);
}

void win_edit_state_init(EditState *st)
{
    BrdEditEnv env = { 0 };
    env.ud = st;
    env.on_caret = edit_env_caret;
    env.on_doc_note = edit_env_note;
    brd_edit_state_init(&st->core, NULL, &env);
    /* win defaults: focus and bracket highlight arrive from WM_SETFOCUS
     * and the settings dialog, not from the state init */
    brd_edit_set_focus(&st->core, false);
    brd_edit_set_highlight_brackets(&st->core, false);
}

/* ── deletion of a stream selection (assume an outer undo group) ───── */

/* notify helpers are defined after after_edit; declared here because
 * delete_selection notifies first */
static void notify_doc_changed(EditState *st, const BrdEditInfo *ei);
static bool range_delete_bytes(const BrdEditInfo *del_ei, uint32_t *out_len);
static BrdEditInfo range_delete_ei(int r0, int c0, int r1, int c1,
                                   const BrdEditInfo *del_ei);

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
    brd_edit_set_caret(&st->core, new_row, new_col, true);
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

static bool edit_core_cmd(EditState *st, BrdEditCmd cmd)
{
    BrdEditViewport vp = win_edit_viewport(st);
    return brd_edit_cmd(&st->core, cmd, win_edit_now_us(st), &vp);
}

static BrdEditMove edit_move_of(WinEditCmd cmd)
{
    switch (cmd) {
    case BRED4CMD_CHAR_LEFT:        return BRD_EDIT_MOVE_CHAR_LEFT;
    case BRED4CMD_CHAR_RIGHT:       return BRD_EDIT_MOVE_CHAR_RIGHT;
    case BRED4CMD_WORD_LEFT:        return BRD_EDIT_MOVE_WORD_LEFT;
    case BRED4CMD_WORD_RIGHT:       return BRD_EDIT_MOVE_WORD_RIGHT;
    case BRED4CMD_LINE_UP:          return BRD_EDIT_MOVE_LINE_UP;
    case BRED4CMD_LINE_DOWN:        return BRD_EDIT_MOVE_LINE_DOWN;
    case BRED4CMD_PAGE_UP:          return BRD_EDIT_MOVE_PAGE_UP;
    case BRED4CMD_PAGE_DOWN:        return BRD_EDIT_MOVE_PAGE_DOWN;
    case BRED4CMD_LINE_START:       return BRD_EDIT_MOVE_LINE_START;
    case BRED4CMD_LINE_END:         return BRD_EDIT_MOVE_LINE_END;
    case BRED4CMD_DOC_START:        return BRD_EDIT_MOVE_DOC_START;
    case BRED4CMD_DOC_END:          return BRD_EDIT_MOVE_DOC_END;
    case BRED4CMD_SCREEN_TOP:       return BRD_EDIT_MOVE_SCREEN_TOP;
    case BRED4CMD_SCREEN_BOTTOM:    return BRD_EDIT_MOVE_SCREEN_BOTTOM;
    case BRED4CMD_BLOCK_CHAR_LEFT:  return BRD_EDIT_MOVE_BLOCK_CHAR_LEFT;
    case BRED4CMD_BLOCK_CHAR_RIGHT: return BRD_EDIT_MOVE_BLOCK_CHAR_RIGHT;
    case BRED4CMD_BLOCK_LINE_UP:    return BRD_EDIT_MOVE_BLOCK_LINE_UP;
    case BRED4CMD_BLOCK_LINE_DOWN:  return BRD_EDIT_MOVE_BLOCK_LINE_DOWN;
    case BRED4CMD_SELECT_ALL:       return BRD_EDIT_MOVE_SELECT_ALL;
    case BRED4CMD_CLEAR_SELECTION:  return BRD_EDIT_MOVE_CLEAR_SELECTION;
    default:                        return BRD_EDIT_MOVE_NONE;
    }
}

static void edit_move_cmd(EditState *st, WinEditCmd cmd, bool extend)
{
    BrdEditViewport vp = win_edit_viewport(st);
    brd_edit_move(&st->core, edit_move_of(cmd), extend,
                  win_edit_now_us(st), &vp);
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
    case BRED4CMD_BLOCK_CHAR_LEFT:
    case BRED4CMD_BLOCK_CHAR_RIGHT:
    case BRED4CMD_BLOCK_LINE_UP:
    case BRED4CMD_BLOCK_LINE_DOWN:
    case BRED4CMD_SELECT_ALL:
    case BRED4CMD_CLEAR_SELECTION:
        edit_move_cmd(st, cmd, extend);
        return;
    case BRED4CMD_NEXT_UNDECODABLE:
    case BRED4CMD_PREV_UNDECODABLE:
        if (!st->core.view.doc) return;
        if (!edit_core_cmd(st, cmd == BRED4CMD_NEXT_UNDECODABLE
                              ? BRD_EDIT_CMD_NEXT_UNDECODABLE
                              : BRD_EDIT_CMD_PREV_UNDECODABLE))
            win_toast_show(L"No undecodable byte found.");
        return;
    case BRED4CMD_NEXT_ERROR:
    case BRED4CMD_PREV_ERROR:
        if (!st->core.view.doc) return;
        if (!edit_core_cmd(st, cmd == BRED4CMD_NEXT_ERROR
                              ? BRD_EDIT_CMD_NEXT_ERROR
                              : BRD_EDIT_CMD_PREV_ERROR))
            win_toast_show(L"No errors found.");
        return;
    case BRED4CMD_DELETE_BACK:
        if (!edit_core_cmd(st, BRD_EDIT_CMD_DELETE_BACK))
            win_log(WIN_LOG_ERROR, "backspace: edit failed");
        return;
    case BRED4CMD_DELETE_FWD:
        if (!edit_core_cmd(st, BRD_EDIT_CMD_DELETE_FWD))
            win_log(WIN_LOG_ERROR, "delete: edit failed");
        return;
    case BRED4CMD_DELETE_LINE:
        if (!edit_core_cmd(st, BRD_EDIT_CMD_DELETE_LINE))
            win_log(WIN_LOG_ERROR, "delete line: edit failed");
        return;
    case BRED4CMD_DELETE_WORD_BACK:
        if (!edit_core_cmd(st, BRD_EDIT_CMD_DELETE_WORD_BACK))
            win_log(WIN_LOG_ERROR, "delete word: edit failed");
        return;
    case BRED4CMD_DELETE_WORD_FWD:
        if (!edit_core_cmd(st, BRD_EDIT_CMD_DELETE_WORD_FWD))
            win_log(WIN_LOG_ERROR, "delete word: edit failed");
        return;
    case BRED4CMD_UNDO:
    case BRED4CMD_REDO: {
        BrdDoc *doc = st->core.view.doc;
        if (!doc) return;
        bool redo = cmd == BRED4CMD_REDO;
        if (!edit_core_cmd(st, redo ? BRD_EDIT_CMD_REDO : BRD_EDIT_CMD_UNDO)) {
            bool nothing = redo ? !brd_doc_can_redo(doc)
                                : !brd_doc_can_undo(doc);
            win_log(nothing ? WIN_LOG_DEBUG : WIN_LOG_ERROR, "%s: %s",
                    redo ? "redo" : "undo",
                    nothing ? "nothing to do" : "step failed");
        }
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
    case BRED4CMD_OUTDENT:
        if (!edit_core_cmd(st, BRD_EDIT_CMD_OUTDENT))
            win_log(WIN_LOG_ERROR, "outdent: edit failed");
        return;
    case BRED4CMD_TOGGLE_OVERWRITE:
        if (!edit_core_cmd(st, BRD_EDIT_CMD_TOGGLE_OVERWRITE))
            win_log(WIN_LOG_ERROR, "overwrite: edit failed");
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
        if (!edit_core_cmd(st, BRD_EDIT_CMD_CONVERT_SPACES))
            win_log(WIN_LOG_ERROR, "convert indent: edit failed");
        return;
    case BRED4CMD_CONVERT_TABS:
        if (!edit_core_cmd(st, BRD_EDIT_CMD_CONVERT_TABS))
            win_log(WIN_LOG_ERROR, "convert indent: edit failed");
        return;
    case BRED4CMD_TRIM_TRAILING:
        if (!edit_core_cmd(st, BRD_EDIT_CMD_TRIM_TRAILING))
            win_log(WIN_LOG_ERROR, "trim trailing whitespace: edit failed");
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

    brd_edit_drop_block(&st->core);
    brd_view_clear_selection(&st->core.view);
    int anchor_row = hit.row;
    int anchor_col = backward ? (int)(hit.col + hit.len) : (int)hit.col;
    st->core.anchor_row  = anchor_row;
    st->core.anchor_col  = anchor_col;
    brd_edit_set_caret(&st->core, hit.row,
                       backward ? (int)hit.col : (int)(hit.col + hit.len),
                       true);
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

    brd_edit_drop_block(&st->core);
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

