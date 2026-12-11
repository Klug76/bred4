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

/* ── multi-line replace-all (BRD_OP_REPLACE_BLOCK) ────────────────────
 * Matches are sorted and non-overlapping. A run is a maximal stretch of
 * consecutive rows that each hold at least one match: rows between runs
 * are not touched at all. Every run is rebuilt in one piece — its old
 * lines are stored for undo, its new lines (the replacement may contain
 * LF) are installed as fresh gap blocks. Line counts change per run, so
 * the array is filled backwards from the last run to the first.
 */

typedef struct {
    int32_t  row;
    int32_t  old_count;
    int32_t  new_count;
    uint32_t first_col;
    int32_t  mi_begin, mi_end;
    int32_t  shift;       /* forward row delta of all earlier runs */
    int32_t  dst_row;     /* run start in the direction's result space */
    uint32_t old_off;     /* payload offset of the old line list */
    uint32_t new_off;     /* payload offset of the new line list */
    int32_t  gap_base;    /* index of the first target gap */
} BlockRun;

static uint32_t block_get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void block_put_u32(uint8_t **p, uint32_t v)
{
    (*p)[0] = (uint8_t)v;
    (*p)[1] = (uint8_t)(v >> 8);
    (*p)[2] = (uint8_t)(v >> 16);
    (*p)[3] = (uint8_t)(v >> 24);
    *p += 4;
}

static bool block_line_at(const uint8_t *b, uint32_t len, uint32_t *pos,
                          const uint8_t **out_text, uint32_t *out_len,
                          uint8_t *out_eol)
{
    if (*pos > len || len - *pos < 5) return false;
    uint32_t n = block_get_u32(b + *pos);
    *pos += 4;
    if (n > len - *pos || len - *pos - n < 1) return false;
    *out_text = b + *pos;
    *out_len = n;
    *pos += n;
    *out_eol = b[*pos];
    *pos += 1;
    return *out_eol <= BRD_EOL_CRLF;
}

static bool block_parse(const uint8_t *b, uint32_t len, BlockRun **out_runs,
                        uint32_t *out_count)
{
    *out_runs = NULL;
    *out_count = 0;
    if (!b || len < BLOCK_HEADER_BYTES) return false;
    uint32_t n = block_get_u32(b);
    if (n == 0 || (size_t)n > (len - BLOCK_HEADER_BYTES) / BLOCK_RUN_BYTES)
        return false;
    BlockRun *runs = (BlockRun *)brd_calloc(n, sizeof *runs);
    if (!runs) {
        brd_oom_report("malloc", "brd_doc.block.runs",
                       (size_t)n * sizeof *runs, NULL);
        return false;
    }
    uint32_t pos = BLOCK_HEADER_BYTES + n * BLOCK_RUN_BYTES;
    int32_t prev_end = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *q = b + BLOCK_HEADER_BYTES + (size_t)i * BLOCK_RUN_BYTES;
        int32_t  row     = (int32_t)block_get_u32(q + BLOCK_F_ROW);
        int32_t  old_n   = (int32_t)block_get_u32(q + BLOCK_F_OLD_COUNT);
        int32_t  new_n   = (int32_t)block_get_u32(q + BLOCK_F_NEW_COUNT);
        uint32_t first   = block_get_u32(q + BLOCK_F_FIRST_COL);
        if (row < 0 || old_n <= 0 || new_n <= 0) goto fail;
        if (i > 0 && row < prev_end) goto fail;
        prev_end = row + old_n;

        runs[i].row       = row;
        runs[i].old_count = old_n;
        runs[i].new_count = new_n;
        runs[i].first_col = first;
        runs[i].old_off   = pos;
        for (int32_t k = 0; k < old_n; k++) {
            const uint8_t *text;
            uint32_t tlen;
            uint8_t eol;
            if (!block_line_at(b, len, &pos, &text, &tlen, &eol)) goto fail;
        }
        runs[i].new_off = pos;
        for (int32_t k = 0; k < new_n; k++) {
            const uint8_t *text;
            uint32_t tlen;
            uint8_t eol;
            if (!block_line_at(b, len, &pos, &text, &tlen, &eol)) goto fail;
        }
    }
    if (pos != len) goto fail;
    *out_runs = runs;
    *out_count = n;
    return true;
fail:
    free(runs);
    return false;
}

static int32_t block_net_delta(const uint8_t *b)
{
    uint32_t n = block_get_u32(b);
    int32_t delta = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *q = b + BLOCK_HEADER_BYTES + (size_t)i * BLOCK_RUN_BYTES;
        delta += (int32_t)block_get_u32(q + BLOCK_F_NEW_COUNT)
               - (int32_t)block_get_u32(q + BLOCK_F_OLD_COUNT);
    }
    return delta;
}

bool apply_replace_block(BrdDoc *doc, const uint8_t *b, uint32_t len,
                         bool forward)
{
    BlockRun *runs = NULL;
    uint32_t n = 0;
    if (!doc || !block_parse(b, len, &runs, &n)) return false;

    int32_t old_total = doc->line_count;
    int64_t src_lines = 0, dst_lines = 0;
    uint32_t esc_src = 0, esc_dst = 0;
    bool ok = false;

    for (uint32_t i = 0; i < n; i++) {
        src_lines += forward ? runs[i].old_count : runs[i].new_count;
        dst_lines += forward ? runs[i].new_count : runs[i].old_count;
    }
    int64_t target = (int64_t)old_total - src_lines + dst_lines;
    if (target < 1 || target > INT32_MAX) goto done;

    /* Validate the source side against the live document and pre-count the
     * escape traffic; nothing is mutated until every allocation is done. */
    int64_t shift = 0;
    for (uint32_t i = 0; i < n; i++) {
        BlockRun *r = &runs[i];
        r->shift = (int32_t)shift;
        r->dst_row = forward ? (int32_t)(r->row + shift) : r->row;
        int32_t src_start = forward ? r->row : (int32_t)(r->row + shift);
        int32_t src_span = forward ? r->old_count : r->new_count;
        int32_t dst_span = forward ? r->new_count : r->old_count;
        if (src_start < 0 || src_start > old_total - src_span) goto done;

        uint32_t pos = forward ? r->old_off : r->new_off;
        for (int32_t k = 0; k < src_span; k++) {
            const uint8_t *text;
            uint32_t tlen;
            uint8_t eol;
            if (!block_line_at(b, len, &pos, &text, &tlen, &eol)) goto done;
            int32_t row = src_start + k;
            BrdLineBytes lb = brd_doc_line_bytes(doc, row);
            if (lb.len != tlen) goto done;
            if (tlen && (!lb.ptr || memcmp(lb.ptr, text, tlen) != 0)) goto done;
            if (brd_doc_line(doc, row)->eol != eol) goto done;
            esc_src += count_escapes_in(text, tlen);
        }
        pos = forward ? r->new_off : r->old_off;
        for (int32_t k = 0; k < dst_span; k++) {
            const uint8_t *text;
            uint32_t tlen;
            uint8_t eol;
            if (!block_line_at(b, len, &pos, &text, &tlen, &eol)) goto done;
            esc_dst += count_escapes_in(text, tlen);
        }
        shift += r->new_count - r->old_count;
    }
    if (target != old_total + (forward ? shift : -shift)) goto done;

    int32_t target_total = (int32_t)dst_lines;
    BrdGap **gaps = (BrdGap **)brd_calloc((size_t)target_total,
                                          sizeof *gaps);
    uint8_t *eols = (uint8_t *)brd_malloc((size_t)target_total);
    if (!gaps || !eols) {
        brd_oom_report("malloc", "brd_doc.block.gaps",
                       (size_t)target_total * sizeof *gaps, NULL);
        free(gaps);
        free(eols);
        goto done;
    }

    int32_t gi = 0;
    for (uint32_t i = 0; i < n; i++) {
        BlockRun *r = &runs[i];
        int32_t dst_span = forward ? r->new_count : r->old_count;
        r->gap_base = gi;
        uint32_t pos = forward ? r->new_off : r->old_off;
        for (int32_t k = 0; k < dst_span; k++) {
            const uint8_t *text;
            uint32_t tlen;
            uint8_t eol;
            if (!block_line_at(b, len, &pos, &text, &tlen, &eol)) {
                ok = false;
                goto cleanup_gaps;
            }
            gaps[gi] = brd_gap_create(doc->pool, &doc->gap_slab, tlen ? text : NULL, tlen);
            if (!gaps[gi]) {
                brd_oom_report("flo", "brd_doc.block.gap", tlen, NULL);
                ok = false;
                goto cleanup_gaps;
            }
            eols[gi] = eol;
            gi++;
        }
    }

    /* Structural phase: every fallible allocation is behind us. A forward
     * run never shrinks (each replaced row keeps at least one line), so
     * forward fills right-to-left and undo left-to-right; either way the
     * destination never overtakes a row that is still a source. */
    if ((int32_t)target > old_total
        && !doc_lines_reserve(doc, (int32_t)target)) {
        ok = false;
        goto cleanup_gaps;
    }
    doc_commit_begin(doc);

    if (forward) {
        int32_t src_end = old_total;
        int32_t dst_end = (int32_t)target;
        for (int32_t i = (int32_t)n - 1; i >= 0; i--) {
            BlockRun *r = &runs[i];
            int32_t src_start = r->row;
            int32_t dst_start = r->row + r->shift;
            int32_t src_span = r->old_count;
            int32_t dst_span = r->new_count;

            for (int32_t k = 0; k < src_span; k++) {
                BrdLine *ln = &((BrdLine *)*doc->lines_handle)[src_start + k];
                doc_drop_line_deriv(doc, ln);
                BrdGap *g = ln->gap;
                ln->gap = NULL;
                if (g) brd_gap_destroy(doc->pool, &doc->gap_slab, g);
            }

            BrdLine *lines = &((BrdLine *)*doc->lines_handle)[0];
            int32_t tail = src_end - (src_start + src_span);
            if (tail > 0)
                memmove(lines + (dst_end - tail),
                        lines + src_start + src_span,
                        (size_t)tail * sizeof(BrdLine));

            lines = &((BrdLine *)*doc->lines_handle)[0];
            for (int32_t k = 0; k < dst_span; k++) {
                lines[dst_start + k] = (BrdLine){
                    .gap   = gaps[r->gap_base + k],
                    .eol   = eols[r->gap_base + k],
                    .flags = BRD_LF_ACTIVE | BRD_LF_CELLS_STALE
                           | BRD_LF_DERIV_STALE,
                    .cells = BRD_CELLS_UNKNOWN,
                };
            }
            src_end = src_start;
            dst_end = dst_start;
        }
    } else {
        int32_t src_pos = 0, dst_pos = 0;
        for (uint32_t i = 0; i < n; i++) {
            BlockRun *r = &runs[i];
            int32_t src_start = r->row + r->shift;
            int32_t gap = src_start - src_pos;
            if (gap > 0) {
                BrdLine *lines = &((BrdLine *)*doc->lines_handle)[0];
                memmove(lines + dst_pos, lines + src_pos,
                        (size_t)gap * sizeof(BrdLine));
                dst_pos += gap;
            }
            for (int32_t k = 0; k < r->new_count; k++) {
                BrdLine *ln = &((BrdLine *)*doc->lines_handle)[src_start + k];
                doc_drop_line_deriv(doc, ln);
                BrdGap *g = ln->gap;
                ln->gap = NULL;
                if (g) brd_gap_destroy(doc->pool, &doc->gap_slab, g);
            }
            BrdLine *lines = &((BrdLine *)*doc->lines_handle)[0];
            for (int32_t k = 0; k < r->old_count; k++) {
                lines[dst_pos + k] = (BrdLine){
                    .gap   = gaps[r->gap_base + k],
                    .eol   = eols[r->gap_base + k],
                    .flags = BRD_LF_ACTIVE | BRD_LF_CELLS_STALE
                           | BRD_LF_DERIV_STALE,
                    .cells = BRD_CELLS_UNKNOWN,
                };
            }
            dst_pos += r->old_count;
            src_pos = src_start + r->new_count;
        }
        if (old_total > src_pos) {
            BrdLine *lines = &((BrdLine *)*doc->lines_handle)[0];
            memmove(lines + dst_pos, lines + src_pos,
                    (size_t)(old_total - src_pos) * sizeof(BrdLine));
        }
    }

    doc->line_count = (int32_t)target;
    if ((int32_t)target < old_total) doc_lines_shrink(doc, (int32_t)target);

    for (int32_t i = (int32_t)n - 1; i >= 0; i--) {
        BlockRun *r = &runs[i];
        int32_t dst_start = forward ? r->row + r->shift : r->row;
        int32_t delta = forward ? r->new_count - r->old_count
                                : r->old_count - r->new_count;
        doc_max_cells_rows_shift(doc, dst_start + 1, delta);
    }
    for (uint32_t i = 0; i < n; i++) {
        BlockRun *r = &runs[i];
        int32_t dst_start = forward ? r->row + r->shift : r->row;
        int32_t dst_span = forward ? r->new_count : r->old_count;
        for (int32_t k = 0; k < dst_span; k++)
            cells_bump(doc, dst_start + k, 0);
    }

    escapes_sub(doc, esc_src);
    escapes_add(doc, esc_dst);
    {
        BlockRun *last = &runs[n - 1];
        int32_t last_row = last->dst_row
                         + (forward ? last->new_count : last->old_count) - 1;
        if (last_row >= doc->line_count) last_row = doc->line_count - 1;
        brd_doc_touch_content_range(doc, runs[0].dst_row, last_row);
    }
    ok = true;
    doc_commit_end(doc);

cleanup_gaps:
    if (!ok) {
        for (int32_t k = 0; k < target_total; k++)
            if (gaps[k]) brd_gap_destroy(doc->pool, &doc->gap_slab, gaps[k]);
    }
    free(gaps);
    free(eols);
done:
    free(runs);
    return ok;
}

/* ── build + apply ─────────────────────────────────────────────────── */

static bool block_matches_valid(BrdDoc *doc, const BrdFindMatch *matches,
                                int32_t count)
{
    int32_t prev_row = -1;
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
        prev_row = m->row;
        prev_end = m->col + m->len;
    }
    return true;
}

bool brd_doc_replace_block(BrdDoc *doc, const BrdFindMatch *matches,
                           int32_t count, const uint8_t *rep,
                           uint32_t rep_len, int caret_row, int caret_col,
                           BrdEditInfo *ei)
{
    *ei = (BrdEditInfo){0};
    if (!doc || !matches || count <= 0) return false;
    if (!rep && rep_len) return false;
    if (rep_len && memchr(rep, '\r', rep_len)) return false;
    if (!block_matches_valid(doc, matches, count)) return false;

    uint32_t lf = 0;
    for (uint32_t i = 0; i < rep_len; i++)
        if (rep[i] == '\n') lf++;

    BlockRun *runs = (BlockRun *)brd_calloc((size_t)count, sizeof *runs);
    if (!runs) {
        brd_oom_report("malloc", "brd_doc.block.runs",
                       (size_t)count * sizeof *runs, NULL);
        return false;
    }
    uint32_t nrun = 0;
    for (int32_t i = 0; i < count; ) {
        int32_t row = matches[i].row;
        int32_t j = i;
        while (j < count && matches[j].row == row) j++;
        if (nrun == 0 || row != runs[nrun - 1].row
                                + runs[nrun - 1].old_count) {
            BlockRun *r = &runs[nrun++];
            r->row       = row;
            r->old_count = 1;
            r->new_count = 1;
            r->first_col = matches[i].col;
            r->mi_begin  = i;
            r->mi_end    = j;
        } else {
            BlockRun *r = &runs[nrun - 1];
            r->old_count++;
            r->new_count += 1;
            r->mi_end = j;
        }
        i = j;
    }

    size_t need = BLOCK_HEADER_BYTES + (size_t)nrun * BLOCK_RUN_BYTES;
    uint64_t old_total = 0, new_total = 0;
    uint64_t text_before = brd_doc_text_bytes(doc);
    for (uint32_t i = 0; i < nrun; i++) {
        BlockRun *r = &runs[i];
        int32_t k = r->mi_begin;
        for (int32_t row = r->row; row < r->row + r->old_count; row++) {
            BrdLineBytes lb = brd_doc_line_bytes(doc, row);
            old_total += lb.len + eol_units(
                (BrdEol)brd_doc_line(doc, row)->eol);
            need += 4 + (size_t)lb.len + 1;
            int32_t j = k;
            while (j < r->mi_end && matches[j].row == row) j++;
            uint32_t removed = 0;
            uint32_t lf_removed = 0;
            for (int32_t m = k; m < j; m++) {
                removed += matches[m].len;
                const uint8_t *ms = lb.ptr + matches[m].col;
                for (uint32_t b = 0; b < matches[m].len; b++)
                    if (ms[b] == '\n') lf_removed++;
            }
            uint32_t nm = (uint32_t)(j - k);
            k = j;
            uint64_t out_len = (uint64_t)lb.len - removed
                             + (uint64_t)nm * rep_len;
            uint32_t lf_line = 0;
            for (uint32_t b = 0; b < lb.len; b++)
                if (lb.ptr[b] == '\n') lf_line++;
            /* The build pass splits `out` at every LF it holds: line bytes
             * not removed, plus one per replacement. A raw LF inside a
             * line body is legal API state (insert_bytes does not split);
             * missing it here under-counts the payload and writes past
             * its end. */
            uint64_t lf_out = (uint64_t)lf_line - lf_removed
                            + (uint64_t)nm * lf;
            need += out_len - lf_out + (1 + lf_out) * 5;
            r->new_count += (int32_t)lf_out;
            if (need > UINT32_MAX) { free(runs); return false; }
        }
    }
    if (need > UINT32_MAX) { free(runs); return false; }
    uint64_t new_lines = 0;
    for (uint32_t i = 0; i < nrun; i++)
        new_lines += (uint64_t)runs[i].new_count;
    uint64_t pool_need = (uint64_t)need + new_lines * 256u;
    if (!doc_budget_pool(doc, pool_need)) {
        free(runs);
        return false;
    }

    uint8_t *payload = (uint8_t *)brd_malloc(need);
    if (!payload) {
        brd_oom_report("malloc", "brd_doc.block.payload", need, NULL);
        free(runs);
        return false;
    }
    uint8_t *p = payload;
    block_put_u32(&p, nrun);
    for (uint32_t i = 0; i < nrun; i++) {
        BlockRun *r = &runs[i];
        block_put_u32(&p, (uint32_t)r->row);
        block_put_u32(&p, (uint32_t)r->old_count);
        block_put_u32(&p, (uint32_t)r->new_count);
        block_put_u32(&p, r->first_col);
    }
    for (uint32_t i = 0; i < nrun; i++) {
        BlockRun *r = &runs[i];
        for (int32_t row = r->row; row < r->row + r->old_count; row++) {
            BrdLineBytes lb = brd_doc_line_bytes(doc, row);
            block_put_u32(&p, lb.len);
            if (lb.len) memcpy(p, lb.ptr, lb.len);
            p += lb.len;
            *p++ = brd_doc_line(doc, row)->eol;
        }
        int32_t k = r->mi_begin;
        for (int32_t row = r->row; row < r->row + r->old_count; row++) {
            BrdLineBytes lb = brd_doc_line_bytes(doc, row);
            int32_t j = k;
            while (j < r->mi_end && matches[j].row == row) j++;
            uint32_t removed = 0;
            for (int32_t m = k; m < j; m++) removed += matches[m].len;
            uint32_t nm = (uint32_t)(j - k);
            uint32_t out_len = lb.len - removed + nm * rep_len;
            uint8_t *out = (uint8_t *)brd_malloc(out_len ? out_len : 1);
            if (!out) {
                brd_oom_report("malloc", "brd_doc.block.row", out_len, NULL);
                free(payload);
                free(runs);
                return false;
            }
            uint32_t at = 0, w = 0;
            for (int32_t m = k; m < j; m++) {
                const BrdFindMatch *mm = &matches[m];
                if (mm->col > at) {
                    memcpy(out + w, lb.ptr + at, mm->col - at);
                    w += mm->col - at;
                }
                if (rep_len) memcpy(out + w, rep, rep_len);
                w += rep_len;
                at = mm->col + mm->len;
            }
            k = j;
            if (lb.len > at) {
                memcpy(out + w, lb.ptr + at, lb.len - at);
                w += lb.len - at;
            }
            uint8_t eol = brd_doc_line(doc, row)->eol;
            BrdEol split_eol = doc->paste_eol != BRD_EOL_NONE
                             ? doc->paste_eol : BRD_EOL_LF;
            uint32_t from = 0, nlf = 0;
            for (uint32_t q = 0; q < w; q++) {
                if (out[q] != '\n') continue;
                nlf++;
                block_put_u32(&p, q - from);
                if (q > from) memcpy(p, out + from, q - from);
                p += q - from;
                *p++ = (uint8_t)split_eol;
                from = q + 1;
            }
            block_put_u32(&p, w - from);
            if (w > from) memcpy(p, out + from, w - from);
            p += w - from;
            *p++ = eol;
            new_total += (uint64_t)(w - nlf)
                       + (uint64_t)nlf * eol_units(split_eol)
                       + eol_units((BrdEol)eol);
            free(out);
        }
    }
    free(runs);
    if ((size_t)(p - payload) != need) { free(payload); return false; }
    if (text_before < old_total) { free(payload); return false; }
    if (!doc_budget_exact(doc, text_before - old_total + new_total)) {
        free(payload);
        return false;
    }

    BrdHistPush push = {
        .type = BRD_OP_REPLACE_BLOCK,
        .row = matches[0].row, .col = (int)matches[0].col,
        .text = payload, .text_len = (uint32_t)need,
        .caret_rb = caret_row, .caret_cb = caret_col,
        .caret_ra = caret_row, .caret_ca = caret_col,
    };
    BrdHistPlan plan;
    if (!doc_hist_prepare_plan(doc, &push, 1, false, &plan)) {
        free(payload);
        return false;
    }
    uint64_t retry_mark = brd_oom_mark();
    if (!apply_replace_block(doc, payload, (uint32_t)need, true)) {
        if (!doc_pool_retry(doc, pool_need)
            || !apply_replace_block(doc, payload, (uint32_t)need, true)) {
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
    const uint8_t *pp = op->text_handle
                      ? (const uint8_t *)*op->text_handle : NULL;
    *ei = brd_ei_block(matches[0].row, (int)matches[0].col,
                       pp ? block_net_delta(pp) : 0,
                       pp ? (int)block_get_u32(pp) : 0,
                       pp ? pp + BLOCK_HEADER_BYTES : NULL, false);
    if (pp) {
        BrdView tmp = { 0 };
        tmp.doc = doc;
        int32_t cr = caret_row, cc = caret_col;
        brd_view_apply_edit_point(&tmp, ei, &cr, &cc);
        op->caret_row_after = (int)cr;
        op->caret_col_after = (int)cc;
    }
    return true;
}
