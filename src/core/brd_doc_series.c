#include <stdlib.h>
#include <string.h>
#include "brd_alloc.h"
#include "brd_oom.h"
#include "brd_doc.h"
#include "brd_doc_internal.h"
#include "brd_series.h"
#include "brd_gap.h"
#include "brd_grid.h"
#include "brd_history.h"
#include "brd_view.h"

/* ── replace-all series ─────────────────────────────────────────────── */
/*
 * Payload (BRD_OP_REPLACE_SERIES / BRD_OP_REPLACE_SPANS): u32 count,
 * u32 rep_len, then count quads of 5 u32 {row, col_before, old_len,
 * new_len, col_after}, then replacement bytes, then the replaced old
 * bytes concatenated in span order. REPLACE_SERIES stores one shared
 * replacement (rep_len on every quad); REPLACE_SPANS stores per-span
 * new_len bytes in span order. col_after is the span position in the
 * post-edit line; undo works on that space, redo on col_before. Line
 * count never changes (single-line replacements), so only per-line
 * content is rebuilt.
 */

static void series_put_u32(uint8_t **p, uint32_t v){
    (*p)[0] = (uint8_t)v;
    (*p)[1] = (uint8_t)(v >> 8);
    (*p)[2] = (uint8_t)(v >> 16);
    (*p)[3] = (uint8_t)(v >> 24);
    *p += 4;
}

static uint32_t series_get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool series_parse(const uint8_t *b, uint32_t len, uint32_t *out_count,
                         uint32_t *out_rep_len, const uint8_t **out_rep,
                         const uint8_t **out_old)
{
    if (!b || len < SERIES_HEADER_BYTES) return false;
    uint32_t n  = series_get_u32(b);
    uint32_t rl = series_get_u32(b + SERIES_F_REP_LEN);
    if (n == 0) return false;
    if ((size_t)n > ((size_t)len - SERIES_HEADER_BYTES) / SERIES_QUAD_BYTES) return false;
    size_t rep_off = SERIES_HEADER_BYTES + (size_t)n * SERIES_QUAD_BYTES;
    if (rep_off > len || (size_t)rl > (size_t)len - rep_off) return false;
    *out_count   = n;
    *out_rep_len = rl;
    *out_rep     = b + rep_off;
    *out_old     = b + rep_off + rl;
    return true;
}

/* Validate the payload against the current document for the direction
 * being applied: spans sorted, non-overlapping, in range, and every
 * current line holding the expected bytes at every span. */
static bool series_validate(BrdDoc *doc, const uint8_t *b, uint32_t len,
                            bool forward, bool per_span_rep,
                            uint32_t *out_count,
                            uint32_t *out_rep_len, const uint8_t **out_rep,
                            const uint8_t **out_old)
{
    uint32_t n, rep_len;
    const uint8_t *rep, *old;
    if (!series_parse(b, len, &n, &rep_len, &rep, &old)) return false;

    size_t old_total = (size_t)(b + len - old);
    size_t old_off = 0;
    uint64_t new_total = 0;
    int32_t  prev_row = -1;
    uint32_t prev_end = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *q = b + SERIES_HEADER_BYTES + (size_t)i * SERIES_QUAD_BYTES;
        int32_t  row       = (int32_t)series_get_u32(q);
        uint32_t col       = series_get_u32(q + SERIES_F_COL);
        uint32_t old_len   = series_get_u32(q + SERIES_F_OLD_LEN);
        uint32_t new_len   = series_get_u32(q + SERIES_F_NEW_LEN);
        uint32_t col_after = series_get_u32(q + SERIES_F_COL_AFTER);

        if (!per_span_rep && new_len != rep_len) return false;
        new_total += new_len;
        if (new_total > UINT32_MAX) return false;
        if (row < prev_row) return false;
        if (row < 0 || row >= doc->line_count) return false;

        uint32_t at  = forward ? col : col_after;
        uint32_t rem = forward ? old_len : new_len;
        if (row == prev_row && at < prev_end) return false;

        uint32_t cur = brd_doc_line_len(doc, row);
        if (at > cur || cur - at < rem) return false;

        if (old_off > old_total || old_total - old_off < old_len) return false;
        old_off += old_len;

        prev_row = row;
        prev_end = at + rem;
    }
    if (per_span_rep && new_total != rep_len) return false;
    *out_count   = n;
    *out_rep_len = rep_len;
    *out_rep     = rep;
    *out_old     = old;
    return true;
}

/* Apply the series in one direction. Every allocation happens before the
 * first document change; the structural phase cannot fail. */
static bool apply_series_common(BrdDoc *doc, const uint8_t *b, uint32_t len,
                                bool forward, bool per_span_rep)
{
    uint32_t n, rep_len;
    const uint8_t *rep, *old_b;
    if (!series_validate(doc, b, len, forward, per_span_rep,
                         &n, &rep_len, &rep, &old_b))
        return false;

    uint32_t row_cap = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (i == 0
            || series_get_u32(b + SERIES_HEADER_BYTES + (size_t)i * SERIES_QUAD_BYTES)
             != series_get_u32(b + SERIES_HEADER_BYTES + (size_t)(i - 1) * SERIES_QUAD_BYTES))
            row_cap++;
    }
    int32_t *rows = (int32_t *)brd_malloc((size_t)row_cap * sizeof(int32_t));
    BrdGap **gaps = (BrdGap **)brd_calloc(row_cap, sizeof(BrdGap *));
    if (!rows || !gaps) {
        brd_oom_report("malloc", "brd_doc.replace_series.rows",
                       (size_t)row_cap * sizeof(int32_t), NULL);
        free(rows);
        free(gaps);
        return false;
    }

    uint32_t ri = 0;
    size_t old_off = 0;
    size_t rep_off = 0;
    uint32_t esc_removed = 0, esc_added = 0;
    bool ok = true;

    for (uint32_t i = 0; i < n && ok; ) {
        int32_t row = (int32_t)series_get_u32(
            b + SERIES_HEADER_BYTES + (size_t)i * SERIES_QUAD_BYTES);
        uint32_t j = i + 1;
        while (j < n
               && (int32_t)series_get_u32(
                      b + SERIES_HEADER_BYTES + (size_t)j * SERIES_QUAD_BYTES) == row)
            j++;

        BrdLineBytes lb = brd_doc_line_bytes(doc, row);
        const uint8_t *cur = lb.ptr;
        uint32_t cur_len = lb.len;

        uint64_t removed = 0, added = 0;
        for (uint32_t k = i; k < j; k++) {
            const uint8_t *q = b + SERIES_HEADER_BYTES + (size_t)k * SERIES_QUAD_BYTES;
            uint32_t old_len = series_get_u32(q + SERIES_F_OLD_LEN);
            uint32_t new_len = series_get_u32(q + SERIES_F_NEW_LEN);
            removed += forward ? old_len : new_len;
            added   += forward ? new_len : old_len;
        }
        if (removed > cur_len) {
            ok = false;
            break;
        }
        uint64_t out_len = (uint64_t)cur_len - removed + added;
        if (out_len > UINT32_MAX || !doc_budget_exact(doc, out_len)) {
            ok = false;
            break;
        }

        uint8_t *nb = (uint8_t *)brd_malloc(out_len ? (size_t)out_len : 1);
        if (!nb) {
            brd_oom_report("malloc", "brd_doc.replace_series.line",
                           (size_t)out_len, NULL);
            ok = false;
            break;
        }

        uint32_t w = 0, from = 0;
        for (uint32_t k = i; k < j; k++) {
            const uint8_t *q = b + SERIES_HEADER_BYTES + (size_t)k * SERIES_QUAD_BYTES;
            uint32_t old_len = series_get_u32(q + SERIES_F_OLD_LEN);
            uint32_t new_len = series_get_u32(q + SERIES_F_NEW_LEN);
            uint32_t at      = forward ? series_get_u32(q + SERIES_F_COL)
                                       : series_get_u32(q + SERIES_F_COL_AFTER);
            uint32_t rem     = forward ? old_len : new_len;
            const uint8_t *src;
            uint32_t       src_len;
            if (forward) {
                src = per_span_rep ? rep + rep_off : rep;
                src_len = new_len;
                rep_off += new_len;
            } else {
                src = old_b + old_off;
                src_len = old_len;
            }

            uint32_t copy = at - from;
            if (copy) memcpy(nb + w, cur + from, copy);
            w += copy;
            if (src_len) memcpy(nb + w, src, src_len);
            w += src_len;
            if (forward) esc_removed += count_escapes_in(cur + at, rem);
            else         esc_added   += count_escapes_in(src, src_len);

            from = at + rem;
            old_off += old_len;
        }
        if (cur_len > from) memcpy(nb + w, cur + from, cur_len - from);
        w += cur_len - from;

        BrdGap *g = brd_gap_create(doc->pool, &doc->gap_slab, w ? nb : NULL, w);
        free(nb);
        if (!g) {
            brd_oom_report("flo", "brd_doc.replace_series.gap", w, NULL);
            ok = false;
            break;
        }
        rows[ri] = row;
        gaps[ri] = g;
        ri++;
        i = j;
    }

    if (!ok) {
        for (uint32_t r = 0; r < ri; r++) brd_gap_destroy(doc->pool, &doc->gap_slab, gaps[r]);
        free(rows);
        free(gaps);
        return false;
    }

    doc_commit_begin(doc);
    for (uint32_t r = 0; r < ri; r++) {
        BrdLine *line = brd_doc_line(doc, rows[r]);
        if ((line->flags & BRD_LF_ACTIVE) && line->gap)
            brd_gap_destroy(doc->pool, &doc->gap_slab, line->gap);
        line = brd_doc_line(doc, rows[r]);
        line->gap    = gaps[r];
        line->flags |= BRD_LF_ACTIVE | BRD_LF_CELLS_STALE
                     | BRD_LF_DERIV_STALE;
        line->cells   = BRD_CELLS_UNKNOWN;
        brd_deriv_forget_cell(doc, rows[r]);
    }

    if (forward) escapes_sub(doc, esc_removed);
    else         escapes_add(doc, esc_added);
    brd_doc_touch_content_range(doc, ri ? rows[0] : 0,
                                ri ? rows[ri - 1] : 0);
    for (uint32_t r = 0; r < ri; r++) cells_bump(doc, rows[r], 0);
    doc_commit_end(doc);

    free(rows);
    free(gaps);
    return true;
}

bool apply_replace_series(BrdDoc *doc, const uint8_t *b, uint32_t len,
                          bool forward)
{
    return apply_series_common(doc, b, len, forward, false);
}

bool apply_replace_spans(BrdDoc *doc, const uint8_t *b, uint32_t len,
                         bool forward)
{
    return apply_series_common(doc, b, len, forward, true);
}

bool brd_doc_replace_matches(BrdDoc *doc,
                             const BrdFindMatch *matches, int32_t count,
                             const uint8_t *rep, uint32_t rep_len,
                             int caret_row, int caret_col,
                             BrdEditInfo *ei)
{
    *ei = (BrdEditInfo){0};
    if (!doc || !matches || count <= 0) return false;
    if (!rep && rep_len) return false;
    if (rep_len && (memchr(rep, '\n', rep_len) || memchr(rep, '\r', rep_len)))
        return false;
#if FLO_DEBUG_MODE > 0
    if (rep_len) text_verify(rep, rep_len, "replace series");
#endif

    uint64_t payload_len = SERIES_HEADER_BYTES
                         + (uint64_t)count * SERIES_QUAD_BYTES
                         + (uint64_t)rep_len;
    uint64_t old_total = 0;
    int32_t  prev_row = -1;
    uint32_t prev_end = 0;
    for (int32_t i = 0; i < count; i++) {
        const BrdFindMatch *m = &matches[i];
        if (m->row < 0 || m->row >= doc->line_count) return false;
        if (m->end_row != m->row || m->end_col != m->col + m->len)
            return false;
        if (m->row < prev_row) return false;
        if (m->row == prev_row && m->col < prev_end) return false;
        BrdLineBytes lb = brd_doc_line_bytes(doc, m->row);
        if (m->col > lb.len || lb.len - m->col < m->len) return false;
        payload_len += m->len;
        old_total += m->len;
        prev_row = m->row;
        prev_end = m->col + m->len;
    }
    if (payload_len > UINT32_MAX) return false;

    /* Replacing spans never changes the line count, so the EOL bytes do
     * not move: the result size is the current text size minus the
     * removed bytes plus one replacement per match. */
    uint64_t text_before = brd_doc_text_bytes(doc);
    if (text_before < old_total) return false;
    uint64_t result_bytes = text_before - old_total
                          + (uint64_t)count * (uint64_t)rep_len;
    if (!doc_budget_exact(doc, result_bytes)) return false;
    uint64_t pool_need = payload_len + (uint64_t)count * 256u;
    if (!doc_budget_pool(doc, pool_need)) return false;

    uint8_t *payload = (uint8_t *)brd_malloc((size_t)payload_len);
    if (!payload) {
        brd_oom_report("malloc", "brd_doc.replace_series.payload",
                       (size_t)payload_len, NULL);
        return false;
    }

    uint8_t *p = payload;
    series_put_u32(&p, (uint32_t)count);
    series_put_u32(&p, rep_len);
    int32_t cur_row = -1;
    int64_t row_delta = 0;
    for (int32_t i = 0; i < count; i++) {
        const BrdFindMatch *m = &matches[i];
        if (m->row != cur_row) {
            cur_row = m->row;
            row_delta = 0;
        }
        int64_t col_after = (int64_t)m->col + row_delta;
        if (col_after < 0 || col_after > UINT32_MAX) {
            free(payload);
            return false;
        }
        series_put_u32(&p, (uint32_t)m->row);
        series_put_u32(&p, m->col);
        series_put_u32(&p, m->len);
        series_put_u32(&p, rep_len);
        series_put_u32(&p, (uint32_t)col_after);
        row_delta += (int64_t)rep_len - (int64_t)m->len;
    }
    if (rep_len) memcpy(p, rep, rep_len);
    p += rep_len;
    for (int32_t i = 0; i < count; i++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, matches[i].row);
        memcpy(p, lb.ptr + matches[i].col, matches[i].len);
        p += matches[i].len;
    }

    BrdHistPush push = {
        .type = BRD_OP_REPLACE_SERIES,
        .row = matches[0].row, .col = (int)matches[0].col,
        .text = payload, .text_len = (uint32_t)payload_len,
        .caret_rb = caret_row, .caret_cb = caret_col,
        .caret_ra = caret_row, .caret_ca = caret_col,
    };
    BrdHistPlan plan;
    if (!doc_hist_prepare_plan(doc, &push, 1, false, &plan)) {
        free(payload);
        return false;
    }
    uint64_t retry_mark = brd_oom_mark();
    if (!apply_replace_series(doc, payload, (uint32_t)payload_len, true)) {
        if (!doc_pool_retry(doc, pool_need)
            || !apply_replace_series(doc, payload, (uint32_t)payload_len,
                                     true)) {
            brd_history_prep_abort(doc->pool, &doc->hist, &plan);
            free(payload);
            return false;
        }
        brd_oom_recover_since(retry_mark);
    }

    brd_history_push_plan(doc->pool, &doc->hist, &push, 1, &plan);
    brd_history_seal(&doc->hist);
    free(payload);

    BrdUndoOp *op = brd_history_top(&doc->hist);
    const uint8_t *pool_payload =
        op->text_handle ? (const uint8_t *)*op->text_handle : NULL;
    *ei = brd_ei_series(matches[0].row, (int)matches[0].col, count,
                        pool_payload ? pool_payload + 8 : NULL, false);
    if (pool_payload) {
        BrdView tmp = { 0 };
        tmp.doc = doc;
        int32_t cr = caret_row, cc = caret_col;
        brd_view_apply_edit_point(&tmp, ei, &cr, &cc);
        op->caret_row_after = (int)cr;
        op->caret_col_after = (int)cc;
    }
    return true;
}

bool brd_doc_replace_spans(BrdDoc *doc,
                           const BrdReplaceSpan *spans, int32_t count,
                           int caret_row, int caret_col,
                           BrdEditInfo *ei)
{
    *ei = (BrdEditInfo){0};
    if (!doc || !spans || count <= 0) return false;

    uint64_t payload_len = SERIES_HEADER_BYTES
                         + (uint64_t)count * SERIES_QUAD_BYTES;
    uint64_t rep_len = 0;
    uint64_t old_total = 0;
    int32_t  prev_row = -1;
    uint32_t prev_end = 0;
    for (int32_t i = 0; i < count; i++) {
        const BrdReplaceSpan *s = &spans[i];
        if (s->row < 0 || s->row >= doc->line_count) return false;
        if (s->row < prev_row) return false;
        if (s->row == prev_row && s->col < prev_end) return false;
        if (!s->new_bytes && s->new_len) return false;
        if (s->new_len
            && (memchr(s->new_bytes, '\n', s->new_len)
                || memchr(s->new_bytes, '\r', s->new_len)))
            return false;
        BrdLineBytes lb = brd_doc_line_bytes(doc, s->row);
        if (s->col > lb.len || lb.len - s->col < s->old_len) return false;
        payload_len += (uint64_t)s->old_len + (uint64_t)s->new_len;
        rep_len     += (uint64_t)s->new_len;
        old_total   += (uint64_t)s->old_len;
        prev_row = s->row;
        prev_end = s->col + s->old_len;
    }
    if (payload_len > UINT32_MAX || rep_len > UINT32_MAX) return false;

    uint64_t text_before = brd_doc_text_bytes(doc);
    if (text_before < old_total) return false;
    uint64_t result_bytes = text_before - old_total + rep_len;
    if (!doc_budget_exact(doc, result_bytes)) return false;
    uint64_t pool_need = payload_len + (uint64_t)count * 256u;
    if (!doc_budget_pool(doc, pool_need)) return false;
#if FLO_DEBUG_MODE > 0
    for (int32_t i = 0; i < count; i++)
        if (spans[i].new_len)
            text_verify(spans[i].new_bytes, spans[i].new_len,
                        "replace spans");
#endif

    uint8_t *payload = (uint8_t *)brd_malloc((size_t)payload_len);
    if (!payload) {
        brd_oom_report("malloc", "brd_doc.replace_spans.payload",
                       (size_t)payload_len, NULL);
        return false;
    }

    uint8_t *p = payload;
    series_put_u32(&p, (uint32_t)count);
    series_put_u32(&p, (uint32_t)rep_len);
    int32_t cur_row = -1;
    int64_t row_delta = 0;
    for (int32_t i = 0; i < count; i++) {
        const BrdReplaceSpan *s = &spans[i];
        if (s->row != cur_row) {
            cur_row = s->row;
            row_delta = 0;
        }
        int64_t col_after = (int64_t)s->col + row_delta;
        if (col_after < 0 || col_after > UINT32_MAX) {
            free(payload);
            return false;
        }
        series_put_u32(&p, (uint32_t)s->row);
        series_put_u32(&p, s->col);
        series_put_u32(&p, s->old_len);
        series_put_u32(&p, s->new_len);
        series_put_u32(&p, (uint32_t)col_after);
        row_delta += (int64_t)s->new_len - (int64_t)s->old_len;
    }
    for (int32_t i = 0; i < count; i++) {
        if (spans[i].new_len)
            memcpy(p, spans[i].new_bytes, spans[i].new_len);
        p += spans[i].new_len;
    }
    for (int32_t i = 0; i < count; i++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, spans[i].row);
        if (spans[i].old_len)
            memcpy(p, lb.ptr + spans[i].col, spans[i].old_len);
        p += spans[i].old_len;
    }

    BrdHistPush push = {
        .type = BRD_OP_REPLACE_SPANS,
        .row = spans[0].row, .col = (int)spans[0].col,
        .text = payload, .text_len = (uint32_t)payload_len,
        .caret_rb = caret_row, .caret_cb = caret_col,
        .caret_ra = caret_row, .caret_ca = caret_col,
    };
    BrdHistPlan plan;
    if (!doc_hist_prepare_plan(doc, &push, 1, false, &plan)) {
        free(payload);
        return false;
    }
    uint64_t retry_mark = brd_oom_mark();
    if (!apply_replace_spans(doc, payload, (uint32_t)payload_len, true)) {
        if (!doc_pool_retry(doc, pool_need)
            || !apply_replace_spans(doc, payload, (uint32_t)payload_len,
                                    true)) {
            brd_history_prep_abort(doc->pool, &doc->hist, &plan);
            free(payload);
            return false;
        }
        brd_oom_recover_since(retry_mark);
    }

    brd_history_push_plan(doc->pool, &doc->hist, &push, 1, &plan);
    brd_history_seal(&doc->hist);
    free(payload);

    BrdUndoOp *op = brd_history_top(&doc->hist);
    const uint8_t *pool_payload =
        op->text_handle ? (const uint8_t *)*op->text_handle : NULL;
    *ei = brd_ei_series(spans[0].row, (int)spans[0].col, count,
                        pool_payload ? pool_payload + 8 : NULL, false);
    if (pool_payload) {
        BrdView tmp = { 0 };
        tmp.doc = doc;
        int32_t cr = caret_row, cc = caret_col;
        brd_view_apply_edit_point(&tmp, ei, &cr, &cc);
        op->caret_row_after = (int)cr;
        op->caret_col_after = (int)cc;
    }
    return true;
}

bool brd_doc_convert_indent(BrdDoc *doc, int r0, int r1, bool to_spaces,
                            bool include_ws_only,
                            int caret_row, int caret_col,
                            BrdEditInfo *ei)
{
    *ei = (BrdEditInfo){0};
    if (!doc || r0 < 0 || r1 < r0 || r1 >= doc->line_count) return false;

    int count = r1 - r0 + 1;
    BrdReplaceSpan *spans = (BrdReplaceSpan *)calloc(
        (size_t)count, sizeof *spans);
    if (!spans) {
        brd_oom_report("malloc", "brd_doc.convert_indent.spans",
                       (size_t)count * sizeof *spans, NULL);
        return false;
    }
    int tab = doc->tab_size > 0 ? doc->tab_size : BRD_TAB_SIZE;
    int n = 0;
    for (int r = r0; r <= r1; r++) {
        uint32_t cells = 0;
        uint32_t run = brd_doc_leading_ws(doc, r, NULL, 0, &cells);
        if (run == 0 || cells == 0) continue;
        if (!include_ws_only && run == brd_doc_line_len(doc, r)) continue;

        uint32_t out_len = to_spaces
            ? cells
            : (uint32_t)(cells / (uint32_t)tab + cells % (uint32_t)tab);
        uint8_t *out = (uint8_t *)malloc(out_len ? out_len : 1);
        if (!out) {
            brd_oom_report("malloc", "brd_doc.convert_indent.bytes",
                           out_len, NULL);
            for (int i = 0; i < n; i++) free((void *)spans[i].new_bytes);
            free(spans);
            return false;
        }
        if (to_spaces) {
            memset(out, ' ', out_len);
        } else {
            uint32_t full = cells / (uint32_t)tab;
            uint32_t rem  = cells % (uint32_t)tab;
            memset(out, 0x09, full);
            memset(out + full, ' ', rem);
        }

        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        if (out_len == run && lb.ptr && memcmp(lb.ptr, out, run) == 0) {
            free(out);
            continue;
        }
        spans[n++] = (BrdReplaceSpan){
            .row = r,
            .col = 0,
            .old_len = run,
            .new_bytes = out,
            .new_len = out_len,
        };
    }

    bool ok = true;
    if (n > 0)
        ok = brd_doc_replace_spans(doc, spans, n,
                                   caret_row, caret_col, ei);
    for (int i = 0; i < n; i++) free((void *)spans[i].new_bytes);
    free(spans);
    return ok;
}

bool brd_doc_trim_trailing_ws(BrdDoc *doc, int r0, int r1,
                              int caret_row, int caret_col,
                              BrdEditInfo *ei)
{
    *ei = (BrdEditInfo){0};
    if (!doc || r0 < 0 || r1 < r0 || r1 >= doc->line_count) return false;

    int count = r1 - r0 + 1;
    BrdReplaceSpan *spans = (BrdReplaceSpan *)calloc(
        (size_t)count, sizeof *spans);
    if (!spans) {
        brd_oom_report("malloc", "brd_doc.trim_trailing.spans",
                       (size_t)count * sizeof *spans, NULL);
        return false;
    }
    int n = 0;
    for (int r = r0; r <= r1; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        if (!lb.ptr || !lb.len) continue;
        uint32_t end = lb.len;
        while (end > 0
               && (lb.ptr[end - 1] == 0x20 || lb.ptr[end - 1] == 0x09))
            end--;
        if (end == lb.len) continue;
        spans[n++] = (BrdReplaceSpan){
            .row = r,
            .col = end,
            .old_len = lb.len - end,
            .new_bytes = NULL,
            .new_len = 0,
        };
    }

    bool ok = true;
    if (n > 0)
        ok = brd_doc_replace_spans(doc, spans, n,
                                   caret_row, caret_col, ei);
    free(spans);
    return ok;
}

