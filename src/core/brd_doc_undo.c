#include <stdlib.h>
#include <string.h>
#include "brd_alloc.h"
#include "brd_oom.h"
#include "brd_doc.h"
#include "brd_doc_internal.h"
#include "brd_series.h"
#include "brd_grid.h"
#include "brd_history.h"

/* ── undo / redo ───────────────────────────────────────────────────── */

bool brd_doc_can_undo(const BrdDoc *doc)
{
    return doc && doc->hist.pos > 0;
}

bool brd_doc_can_redo(const BrdDoc *doc)
{
    return doc && doc->hist.pos < doc->hist.count;
}

void brd_doc_undo_seal(BrdDoc *doc)  { brd_history_seal(&doc->hist); }
void brd_doc_begin_group(BrdDoc *doc){ brd_history_begin_group(&doc->hist); }
void brd_doc_begin_group_pre(BrdDoc *doc, const BrdOpSelSnap *pre)
{
    brd_history_begin_group_pre(&doc->hist, pre);
}
void brd_doc_end_group(BrdDoc *doc)  { brd_history_end_group(&doc->hist); }

int brd_doc_history_pos(const BrdDoc *doc)
{
    return doc ? doc->hist.pos : 0;
}

uint64_t brd_doc_state_id(const BrdDoc *doc)
{
    if (!doc) return 0;
    if (doc->hist.pos == 0) return doc->hist.base_state_id;
    return brd_history_op_const(&doc->hist, doc->hist.pos - 1)->state_id;
}

void brd_doc_discard_redo(BrdDoc *doc)
{
    if (doc) brd_history_discard_redo(doc->pool, &doc->hist);
}
void brd_doc_begin_group_range(BrdDoc *doc, int r0, int c0, int r1, int c1,
                               bool is_insert, const BrdOpSelSnap *pre)
{
    brd_history_begin_group_range(&doc->hist, r0, c0, r1, c1, is_insert, pre);
}

void brd_doc_group_post_sel(BrdDoc *doc, const BrdOpSelSnap *post)
{
    brd_history_set_group_post(&doc->hist, post);
}

void fill_range_out(const BrdUndoOp *op, BrdGroupRange *out_range)
{
    if (!out_range || !op->has_range) return;
    out_range->has_range = true;
    out_range->row0 = op->range_row0;
    out_range->col0 = op->range_col0;
    out_range->row1 = op->range_row1;
    out_range->col1 = op->range_col1;
    out_range->is_insert = op->range_is_insert;
}

/* Payload texts live in the pool; an insert into a line gap can move
 * them, so undo/redo copies the payload out before touching the gap. */
static uint8_t *payload_copy(const BrdUndoOp *op, uint32_t *out_len)
{
    *out_len = op->text_len;
    if (!op->text_len || !op->text_handle) return NULL;
    uint8_t *buf = (uint8_t *)brd_malloc(op->text_len);
    if (!buf)
        brd_oom_report("malloc", "brd_doc.undo.payload_copy", op->text_len, NULL);
    else
        memcpy(buf, *op->text_handle, op->text_len);
    return buf;
}

/* Apply one popped entry in `dir` (-1 undo, +1 redo). Returns false only
 * when nothing was changed: every fallible step runs before the first
 * document mutation. */
static bool apply_op(BrdDoc *doc, const BrdUndoOp *op, int dir,
                     BrdEditInfo *ei, int *new_row, int *new_col)
{
    if (op->row < 0 || op->row >= doc->line_count) return false;
    bool forward = dir > 0;

    switch (op->type) {
    case BRD_OP_ENTER: {
        if (!forward) {
            BrdLineBytes nb = brd_doc_line_bytes(doc, op->row + 1);
            uint32_t added  = nb.ptr
                            ? cells_walk(nb.ptr, nb.len, doc->tab_size) : 0;
            if (!merge_lines_at(doc, op->row)) return false;
            brd_doc_touch_content(doc, op->row);
            cells_bump(doc, op->row, added);
            *new_row = op->caret_row_before;
            *new_col = op->caret_col_before;
            *ei = brd_ei_single(op->row, op->col, -1, 0, op->col);
        } else {
            BrdEol head_eol = op->head_eol != BRD_EOL_NONE
                            ? op->head_eol : doc->paste_eol;
            if (!split_line_at(doc, op->row, op->col, head_eol)) return false;
            brd_doc_touch_content(doc, op->row);
            cells_bump(doc, op->row, 0);
            cells_bump(doc, op->row + 1, 0);
            *new_row = op->caret_row_after;
            *new_col = op->caret_col_after;
            *ei = brd_ei_single(op->row, op->col, +1, 0, op->col);
        }
        return true;
    }
    case BRD_OP_MERGE: {
        if (!forward) {
            if (!split_line_at(doc, op->row, op->col, op->head_eol))
                return false;
            brd_doc_touch_content(doc, op->row);
            cells_bump(doc, op->row, 0);
            cells_bump(doc, op->row + 1, 0);
            *new_row = op->caret_row_before;
            *new_col = op->caret_col_before;
            *ei = brd_ei_single(op->row, op->col, +1, 0, op->col);
        } else {
            BrdLineBytes nb = brd_doc_line_bytes(doc, op->row + 1);
            uint32_t added  = nb.ptr
                            ? cells_walk(nb.ptr, nb.len, doc->tab_size) : 0;
            if (!merge_lines_at(doc, op->row)) return false;
            brd_doc_touch_content(doc, op->row);
            cells_bump(doc, op->row, added);
            *new_row = op->caret_row_after;
            *new_col = op->caret_col_after;
            *ei = brd_ei_single(op->row, op->col, -1, 0, op->col);
        }
        return true;
    }
    case BRD_OP_DELETE_RANGE: {
        if (!forward) {
            uint32_t plen = 0;
            int rows = 0, end_col = 0;
            uint8_t *txt = payload_copy(op, &plen);
            bool ok = txt && insert_range_content(doc, op->row,
                                                  (uint32_t)op->col,
                                                  txt, plen, &rows, &end_col);
            free(txt);
            if (!ok) return false;
            *new_row = op->caret_row_before;
            *new_col = op->caret_col_before;
            *ei = brd_ei_range(op->row, op->col, op->row + rows, end_col, true);
            /* a same-line insert reports the exact byte delta */
            ei->delta_cols = (rows == 0) ? end_col - op->col : 0;
        } else {
            uint32_t plen = 0, n = 0, last_len = 0;
            uint8_t *txt = payload_copy(op, &plen);
            if (!txt || !blob_last_piece(txt, plen, &n, &last_len)) {
                free(txt);
                return false;
            }
            uint32_t c1 = (n == 1) ? (uint32_t)op->col + last_len : last_len;
            bool ok = delete_range_content(doc, op->row, (uint32_t)op->col,
                                           op->row + (int)n - 1, c1);
            free(txt);
            if (!ok) return false;
            *new_row = op->caret_row_after;
            *new_col = op->caret_col_after;
            *ei = brd_ei_range(op->row, op->col, op->row + (int)n - 1, (int)c1, false);
            /* a same-line delete reports the exact byte delta */
            ei->delta_cols = (n == 1) ? -(int)last_len : 0;
        }
        return true;
    }
    case BRD_OP_INSERT_RANGE: {
        if (!forward) {
            uint32_t plen = 0, n = 0, last_len = 0;
            uint8_t *txt = payload_copy(op, &plen);
            if (!txt || !blob_last_piece(txt, plen, &n, &last_len)) {
                free(txt);
                return false;
            }
            uint32_t c1 = (n == 1) ? (uint32_t)op->col + last_len : last_len;
            bool ok = delete_range_content(doc, op->row, (uint32_t)op->col,
                                           op->row + (int)n - 1, c1);
            free(txt);
            if (!ok) return false;
            *new_row = op->caret_row_before;
            *new_col = op->caret_col_before;
            *ei = brd_ei_range(op->row, op->col, op->row + (int)n - 1, (int)c1, false);
            /* a same-line delete reports the exact byte delta */
            ei->delta_cols = (n == 1) ? -(int)last_len : 0;
        } else {
            uint32_t plen = 0;
            int rows = 0, end_col = 0;
            uint8_t *txt = payload_copy(op, &plen);
            bool ok = txt && insert_range_content(doc, op->row,
                                                  (uint32_t)op->col,
                                                  txt, plen, &rows, &end_col);
            free(txt);
            if (!ok) return false;
            *new_row = op->caret_row_after;
            *new_col = op->caret_col_after;
            *ei = brd_ei_range(op->row, op->col, op->row + rows, end_col, true);
            /* a same-line insert reports the exact byte delta */
            ei->delta_cols = (rows == 0) ? end_col - op->col : 0;
        }
        return true;
    }
    case BRD_OP_PREFIX_RANGE: {
        int n = op->row1 - op->row + 1;
        uint32_t plen = 0;
        uint8_t *txt = payload_copy(op, &plen);
        if (op->prefix_insert
            ? (!op->prefix_len || !txt || plen < op->prefix_len)
            : (!txt || plen < (uint32_t)(2 * n))) {
            free(txt);
            return false;
        }
        for (int r = op->row; r <= op->row1; r++) {
            if (!activate_line(doc, r)) {
                free(txt);
                return false;
            }
        }

        /* Reserve every insert capacity before the first mutation. */
        if ((forward && op->prefix_insert)
            || (!forward && !op->prefix_insert)) {
            for (int i = 0; i < n; i++) {
                uint32_t cnt = op->prefix_insert ? op->prefix_len : txt[i];
                if (cnt) {
                    BrdLine *line = brd_doc_line(doc, op->row + i);
                    if (!brd_gap_reserve(doc->pool, line->gap, cnt)) {
                        free(txt);
                        return false;
                    }
                }
            }
        }

        doc_commit_begin(doc);
        if (!forward) {
            if (op->prefix_insert) {
                for (int r = op->row; r <= op->row1; r++) {
                    BrdLine *line = brd_doc_line(doc, r);
                    brd_gap_delete(line->gap, 0, op->prefix_len);
                    brd_gap_shrink(doc->pool, line->gap);
                    touch_active_line(brd_doc_line(doc, r));
                }
            } else {
                uint32_t pos = (uint32_t)(2 * n);
                for (int i = 0; i < n; i++) {
                    uint8_t cnt = txt[i];
                    if (cnt) {
                        int r = op->row + i;
                        BrdLine *line = brd_doc_line(doc, r);
                        brd_gap_insert_bytes(doc->pool, line->gap, 0,
                                             txt + pos, cnt);
                        touch_active_line(brd_doc_line(doc, r));
                    }
                    pos += cnt;
                }
            }
        } else {
            if (op->prefix_insert) {
                for (int r = op->row; r <= op->row1; r++) {
                    BrdLine *line = brd_doc_line(doc, r);
                    brd_gap_insert_bytes(doc->pool, line->gap, 0,
                                         txt, op->prefix_len);
                    touch_active_line(brd_doc_line(doc, r));
                }
            } else {
                for (int i = 0; i < n; i++) {
                    uint8_t cnt = txt[i];
                    if (cnt) {
                        int r = op->row + i;
                        BrdLine *line = brd_doc_line(doc, r);
                        brd_gap_delete(line->gap, 0, cnt);
                        brd_gap_shrink(doc->pool, line->gap);
                        touch_active_line(brd_doc_line(doc, r));
                    }
                }
            }
        }

        brd_doc_touch_content_range(doc, op->row, op->row1);
        for (int i = 0; i < n; i++) {
            uint8_t cnt = op->prefix_insert ? 1 : txt[i];
            if (cnt) cells_bump(doc, op->row + i, 0);
        }
        doc_commit_end(doc);
        free(txt);
        *new_row = forward ? op->caret_row_after : op->caret_row_before;
        *new_col = forward ? op->caret_col_after : op->caret_col_before;
        *ei = brd_ei_prefix(op->row, n - 1,
                            op->prefix_insert
                                ? (forward ? (int)op->prefix_len
                                           : -(int)op->prefix_len)
                                : 0,
                            NULL);
        if (!op->prefix_insert) {
            const uint8_t *p = (const uint8_t *)*op->text_handle;
            ei->line_deltas = (const int8_t *)(forward ? p + n : p);
        }
        return true;
    }
    case BRD_OP_REPLACE_SERIES:
    case BRD_OP_REPLACE_SPANS: {
        uint32_t plen = 0;
        uint8_t *txt = payload_copy(op, &plen);
        bool ok = txt && (op->type == BRD_OP_REPLACE_SPANS
                          ? apply_replace_spans(doc, txt, plen, forward)
                          : apply_replace_series(doc, txt, plen, forward));
        free(txt);
        if (!ok) return false;
        const uint8_t *pp = op->text_handle
                          ? (const uint8_t *)*op->text_handle : NULL;
        *new_row = forward ? op->caret_row_after : op->caret_row_before;
        *new_col = forward ? op->caret_col_after : op->caret_col_before;
        *ei = brd_ei_series(op->row, op->col,
                            pp ? (int)brd_series_u32(pp) : 0,
                            pp ? pp + 8 : NULL, !forward);
        return true;
    }
    case BRD_OP_REPLACE_BLOCK: {
        uint32_t plen = 0;
        uint8_t *txt = payload_copy(op, &plen);
        bool ok = txt && apply_replace_block(doc, txt, plen, forward);
        free(txt);
        if (!ok) return false;
        const uint8_t *pp = op->text_handle
                          ? (const uint8_t *)*op->text_handle : NULL;
        int run_count = 0;
        int32_t delta = 0;
        if (pp) {
            run_count = (int)brd_series_u32(pp);
            const uint8_t *q = pp + BLOCK_HEADER_BYTES;
            for (int i = 0; i < run_count; i++, q += BLOCK_RUN_BYTES) {
                int32_t old_n = (int32_t)brd_series_u32(q + BLOCK_F_OLD_COUNT);
                int32_t new_n = (int32_t)brd_series_u32(q + BLOCK_F_NEW_COUNT);
                delta += forward ? new_n - old_n : old_n - new_n;
            }
        }
        *new_row = forward ? op->caret_row_after : op->caret_row_before;
        *new_col = forward ? op->caret_col_after : op->caret_col_before;
        *ei = brd_ei_block(op->row, op->col, delta, run_count,
                           pp ? pp + BLOCK_HEADER_BYTES : NULL,
                           !forward);
        return true;
    }
    case BRD_OP_INSERT:
    case BRD_OP_DELETE_FWD:
    case BRD_OP_DELETE_BACK: {
        uint32_t plen = 0;
        uint8_t *txt = payload_copy(op, &plen);
        bool inserts = forward ? (op->type == BRD_OP_INSERT)
                               : (op->type == BRD_OP_DELETE_FWD
                                  || op->type == BRD_OP_DELETE_BACK);
        if (op->text_len && !txt) {
            /* without the payload neither the text nor its escape count can
             * be replayed: keep the op, leave the document alone */
            return false;
        }
        if (!activate_line(doc, op->row)) {
            free(txt);
            return false;
        }
        if (inserts && plen > 0) {
            BrdLine *l = brd_doc_line(doc, op->row);
            if (!brd_gap_reserve(doc->pool, l->gap, plen)) {
                free(txt);
                return false;
            }
        }
        uint32_t cells_before = 0;
        bool cells_known = brd_grid_line_cells_bounded(
            doc, op->row, BRD_GRID_MARK_CELLS, &cells_before);
        BrdLine *line = brd_doc_line(doc, op->row);

        doc_commit_begin(doc);
        if (forward) {
            if (op->type == BRD_OP_INSERT) {
                if (txt) brd_gap_insert_bytes(doc->pool, line->gap,
                                              (uint32_t)op->col, txt, plen);
                escapes_add(doc, count_escapes_in(txt, plen));
            } else {
                brd_gap_delete(line->gap, (uint32_t)op->col, op->text_len);
                brd_gap_shrink(doc->pool, line->gap);
                escapes_sub(doc, count_escapes_in(txt, plen));
            }
        } else {
            if (op->type == BRD_OP_INSERT) {
                brd_gap_delete(line->gap, (uint32_t)op->col, op->text_len);
                brd_gap_shrink(doc->pool, line->gap);
                escapes_sub(doc, count_escapes_in(txt, plen));
            } else {
                if (txt) brd_gap_insert_bytes(doc->pool, line->gap,
                                              (uint32_t)op->col, txt, plen);
                escapes_add(doc, count_escapes_in(txt, plen));
            }
        }
        brd_doc_touch_content_at(doc, op->row, (int32_t)op->col,
                                 inserts ? (int32_t)op->col
                                         : (int32_t)(op->col + op->text_len));
        uint32_t old_len = inserts ? 0 : op->text_len;
        uint32_t new_len = inserts ? plen : 0;
        bool exact = cells_known && txt != NULL
                  && (op->text_len == 0 || plen == op->text_len);
        if (exact) {
            uint32_t stable = 0;
            bool recount = false;
            int64_t delta = cells_after_edit(doc, op->row, cells_before,
                                             (uint32_t)op->col,
                                             old_len ? txt : NULL, old_len,
                                             new_len, &stable, &recount);
            cells_apply_edit(doc, op->row, cells_before, delta, recount,
                             (uint32_t)op->col, old_len, new_len, stable);
        } else {
            line = brd_doc_line(doc, op->row);
            touch_active_line(line);
            cells_bump(doc, op->row, 0);
        }
        doc_commit_end(doc);
        free(txt);
        *new_row = forward ? op->caret_row_after : op->caret_row_before;
        *new_col = forward ? op->caret_col_after : op->caret_col_before;
        *ei = brd_ei_single(op->row, op->col, 0,
                            inserts ? (int)op->text_len
                                    : -(int)op->text_len, 0);
        return true;
    }
    default:
        return false;
    }
}

bool brd_doc_undo(BrdDoc *doc, BrdEditInfo *ei, int *new_row, int *new_col,
                  bool *out_more, BrdGroupRange *out_range, BrdOpSelSnap *out_pre)
{
    BrdUndoOp op;
    if (!brd_history_undo(&doc->hist, &op)) return false;
    if (!apply_op(doc, &op, -1, ei, new_row, new_col)) {
        /* the apply did not modify the document: the op stays undoable */
        brd_history_undo_restore(&doc->hist);
        return false;
    }
    if (out_pre) *out_pre = op.pre_sel;
    if (out_more) *out_more = !op.group_start;
    /* has_range only ever lives on the group_start op — for undo walking
     * backward that is exactly the LAST op popped, which lines up with
     * *out_more turning false. */
    fill_range_out(&op, out_range);
    return true;
}

bool brd_doc_redo(BrdDoc *doc, BrdEditInfo *ei, int *new_row, int *new_col,
                  bool *out_more, BrdGroupRange *out_range, BrdOpSelSnap *out_post)
{
    BrdUndoOp op;
    if (!brd_history_redo(&doc->hist, &op)) return false;
    if (!apply_op(doc, &op, +1, ei, new_row, new_col)) {
        /* as in undo: a failed apply returns the op to the redo stack */
        brd_history_redo_restore(&doc->hist);
        return false;
    }
    if (out_post) *out_post = op.post_sel;
    if (out_more) *out_more = !brd_history_redo_group_boundary(&doc->hist);
    fill_range_out(&op, out_range);
    return true;
}

