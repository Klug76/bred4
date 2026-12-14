#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdatomic.h>
#include "brd_alloc.h"
#include "brd_oom.h"
#include "brd_doc.h"
#include "brd_doc_internal.h"
#include "brd_grid.h"
#include "brd_cluster.h"
#include "core/lex/brd_lex.h"
#include "core/diag/brd_diag.h"

/* ── escape counter ────────────────────────────────────────────────── */

/* Escape codepoints U+DC00..U+DCFF are exactly ED B0..B3 80..BF in the
 * internal bytes; real surrogates never reach the internal form. */
uint32_t count_escapes_in(const uint8_t *p, size_t len)
{
    uint32_t n = 0;
    if (!p) return 0;
    for (size_t i = 0; i + 2 < len; i++) {
        if (p[i] == 0xED && p[i + 1] >= 0xB0 && p[i + 1] <= 0xB3
            && (p[i + 2] & 0xC0) == 0x80) {
            n++;
            i += 2;
        }
    }
    return n;
}

void escapes_add(BrdDoc *doc, uint32_t n)
{
    doc->escape_count += n;
}

void escapes_sub(BrdDoc *doc, uint32_t n)
{
    if (n > doc->escape_count) n = doc->escape_count;
    doc->escape_count -= n;
}

uint32_t eol_units(BrdEol eol)
{
    switch (eol) {
    case BRD_EOL_LF:
    case BRD_EOL_CR:    return 1;
    case BRD_EOL_CRLF:  return 2;
    default:            return 0;
    }
}

static void budget_init(BrdDoc *doc)
{
    doc->max_bytes = BRD_MAX_DOC_BYTES;
    uint64_t free_bytes = doc->pool ? (uint64_t)flo_avail(doc->pool) : 0;
    uint64_t floor = free_bytes / 64u;
    if (floor < 64u * 1024u) floor = 64u * 1024u;
    if (floor > 16u * 1024u * 1024u) floor = 16u * 1024u * 1024u;
    doc->pool_floor = floor;
}

void brd_doc_debug_set_budget(BrdDoc *doc, uint64_t max_bytes,
                              uint64_t pool_floor)
{
    if (!doc) return;
    doc->max_bytes = max_bytes;
    doc->pool_floor = pool_floor;
}

void brd_doc_debug_set_history_cap(BrdDoc *doc, uint64_t bytes)
{
    if (doc) doc->hist.max_bytes = bytes;
}

bool doc_budget_exact(BrdDoc *doc, uint64_t result_bytes)
{
    if (!doc) return false;
    if (result_bytes > doc->max_bytes) {
        brd_oom_report("limit", "brd_doc.budget.exact",
                       (size_t)result_bytes, NULL);
        return false;
    }
    return true;
}

/* Largest cut (a whole-group boundary, never past the open group) the
 * policy allows; with respect_saved it also stops at the saved baseline.
 * Returns 0 when nothing may be cut. */
static int hist_cut_limit(BrdDoc *doc, bool respect_saved)
{
    BrdHistory *h = &doc->hist;

    /* The open group's first op is the latest group_start before pos;
     * a group with no pushes yet keeps the whole undo tail. */
    int max_cut = h->pos;
    if (h->group_depth > 0 && h->group_marked) {
        int i = h->pos - 1;
        while (i >= 0 && !brd_history_op(h, i)->group_start) i--;
        if (i >= 0) max_cut = i;
    }

    if (respect_saved && doc->has_saved) {
        int saved_pos = 0;
        if (doc->saved_state_id != 0
            && h->base_state_id != doc->saved_state_id) {
            for (int i = 0; i < h->pos; i++) {
                if (brd_history_op(h, i)->state_id == doc->saved_state_id) {
                    saved_pos = i + 1;
                    break;
                }
            }
        }
        if (saved_pos == 0) return 0;
        if (max_cut > saved_pos) max_cut = saved_pos;
    }
    if (max_cut <= 0) return 0;

    /* Only a group boundary may be cut. */
    while (max_cut > 0 && max_cut < h->count
           && !brd_history_op(h, max_cut)->group_start)
        max_cut--;
    return max_cut > 0 ? max_cut : 0;
}

/* Free old undo groups until `target_free` bytes are available. The cut
 * stays before the open group, before the current position and before
 * the saved baseline; only whole groups are removed. Returns the number
 * of trimmed groups. */
int brd_doc_trim_history(BrdDoc *doc, uint64_t target_free)
{
    if (!doc || !doc->pool) return 0;
    BrdHistory *h = &doc->hist;
    uint64_t free_bytes = (uint64_t)flo_avail(doc->pool);
    if (free_bytes >= target_free) return 0;

    int max_cut = hist_cut_limit(doc, true);
    if (max_cut <= 0) return 0;

    uint64_t need = target_free - free_bytes;
    uint64_t acc = 0;
    int cut = 0;
    for (int i = 0; i < max_cut; i++) {
        if (i > 0 && brd_history_op(h, i)->group_start && acc >= need) {
            cut = i;
            break;
        }
        acc += brd_history_op(h, i)->text_len;
    }
    if (cut == 0) cut = max_cut;
    return brd_history_trim_to(doc->pool, h, cut);
}

/* The cap path: make room for `n` entries, cutting the oldest groups even
 * across the saved baseline (dirty stays true: state ids never repeat).
 * Nothing is trimmed when the open group alone blocks the cut. */
static bool doc_hist_budget(BrdDoc *doc, int n)
{
    BrdHistory *h = &doc->hist;
    int need_cut = brd_history_trim_need(h, n);
    if (need_cut <= 0) return true;

    int max_cut = hist_cut_limit(doc, false);
    if (max_cut < need_cut) {
        brd_oom_report("history", "brd_doc.history.cap",
                       (size_t)need_cut * sizeof(BrdUndoOp), NULL);
        return false;
    }

    int cut = 0;
    for (int i = need_cut; i < max_cut; i++) {
        if (i > 0 && brd_history_op(h, i)->group_start) { cut = i; break; }
    }
    if (cut == 0) cut = max_cut;
    brd_history_trim_to(doc->pool, h, cut);
    return true;
}

#if FLO_DEBUG_MODE > 0
/* The insert source must never point into the pool: a gap resize or a
 * defragmentation can move it while the bytes are being copied. */
static void verify_insert_source(BrdDoc *doc, const void *src, size_t len,
                                 const char *site)
{
    if (!src || !len || !doc || !doc->pool) return;
    if (flo_is_ptr_in_area(doc->pool, src)) {
        brd_oom_report("api", site, len, NULL);
        abort();
    }
}
#endif

bool doc_budget_pool(BrdDoc *doc, uint64_t extra_bytes)
{
    if (!doc || !doc->pool) return false;
    uint64_t target_free = doc->pool_floor > UINT64_MAX - extra_bytes
                         ? UINT64_MAX : doc->pool_floor + extra_bytes;
    uint64_t free_bytes = (uint64_t)flo_avail(doc->pool);
    if (free_bytes < target_free) {
        brd_doc_trim_history(doc, target_free);
        free_bytes = (uint64_t)flo_avail(doc->pool);
    }
    if (free_bytes >= extra_bytes
        && free_bytes - extra_bytes >= doc->pool_floor)
        return true;

    uint64_t text = brd_doc_text_bytes(doc);
    if (text > doc->max_bytes || extra_bytes > doc->max_bytes - text) {
        brd_oom_report("limit", "brd_doc.budget.pool_size",
                       (size_t)extra_bytes, NULL);
        return false;
    }
    if (free_bytes < extra_bytes
        || free_bytes - extra_bytes < doc->pool_floor) {
        brd_oom_report("pressure", "brd_doc.budget.pool_floor",
                       (size_t)free_bytes, NULL);
        return false;
    }
    return true;
}

bool doc_pool_retry(BrdDoc *doc, uint64_t need)
{
    if (!doc || !doc->pool) return false;
    uint64_t target = doc->pool_floor > UINT64_MAX - need
                    ? UINT64_MAX : doc->pool_floor + need;
    return brd_doc_trim_history(doc, target) > 0;
}

#if FLO_DEBUG_MODE > 0
void text_verify(const uint8_t *p, size_t len, const char *where)
{
    BrdTextAudit a;
    if (!brd_sesc_audit(p, len, &a)) {
        fprintf(stderr, "bred4: invalid internal text in %s: %s at %zu\n",
                where, a.why ? a.why : "?", a.bad_off);
        abort();
    }
}
#endif

/* ── lines array growth ────────────────────────────────────────────── *//*
 * The BrdLine[] block is grown with headroom (flo_pool 'reserved' is the
 * TOTAL block size): per-line gap buffers get allocated after it, so the
 * array is rarely the last block in the chain and without headroom every
 * exhausted grow would relocate up to the whole array. headroom = 1/8 of
 * the array (min 64 rows) amortizes moves to a handful per thousands of
 * Enters even on multi-million-line files.
 */
/* Debug guard around a commit phase: pool allocation/growth is a missed
 * reserve. Free and down-size stay allowed. No-op in release. */
#if FLO_DEBUG_MODE > 0
#  define DOC_COMMIT_BEGIN(doc) flo_debug_noalloc((doc)->pool, true)
#  define DOC_COMMIT_END(doc)   flo_debug_noalloc((doc)->pool, false)
#else
#  define DOC_COMMIT_BEGIN(doc) ((void)(doc))
#  define DOC_COMMIT_END(doc)   ((void)(doc))
#endif

static bool lines_reserve(BrdDoc *doc, int rows)
{
    size_t need = (size_t)rows * sizeof(BrdLine);
    size_t hr   = (rows / 8 >= 64 ? (size_t)(rows / 8) : 64u) * sizeof(BrdLine);
    return flo_try_realloc(doc->pool, *doc->lines_handle, need, need + hr);
}


/* ── activate_line: make a clean line editable ─────────────────────── */

bool activate_line(BrdDoc *doc, int row)
{
    BrdLine *line = brd_doc_line(doc, row);
    if (line->flags & BRD_LF_ACTIVE) return true;

    /* raw spans are internal bytes already (the load decoded the file);
     * activation is a plain copy into a gap */
    BrdGap *gap = brd_gap_create(doc->pool, &doc->gap_slab,
                                 line->text_len
                                     ? doc->file->text_buf + line->text_off
                                     : NULL,
                                 line->text_len);
    if (!gap) return false;
    line = brd_doc_line(doc, row);   /* create allocates: array may move */
    line->gap = gap;

    /* the copy leaves the content unchanged: a known cell count stays
     * valid, and the map window is merely rebuilt lazily */
    line->flags |= BRD_LF_ACTIVE | BRD_LF_DERIV_STALE;
    return true;
}

bool doc_activate_line(BrdDoc *doc, int row)
{
    uint64_t mark = brd_oom_mark();
    if (activate_line(doc, row)) return true;
    uint64_t need = (uint64_t)brd_doc_line(doc, row)->text_len
                  + BRD_GAP_INITIAL + 256u;
    if (!doc_pool_retry(doc, need)) return false;
    if (!activate_line(doc, row)) return false;
    brd_oom_recover_since(mark);
    return true;
}

bool doc_gap_reserve(BrdDoc *doc, int row, uint32_t add)
{
    uint64_t mark = brd_oom_mark();
    BrdLine *line = brd_doc_line(doc, row);
    if (!line->gap) return false;
    if (brd_gap_reserve(doc->pool, line->gap, add)) return true;

    /* A failed allocation may have moved the lines block. */
    line = brd_doc_line(doc, row);
    if (!line->gap) return false;
    uint64_t need = (uint64_t)brd_gap_grow_bytes(line->gap, add) + 256u;
    if (!doc_pool_retry(doc, need)) return false;
    line = brd_doc_line(doc, row);
    if (!line->gap || !brd_gap_reserve(doc->pool, line->gap, add))
        return false;
    brd_oom_recover_since(mark);
    return true;
}

bool doc_hist_prepare_plan(BrdDoc *doc, const BrdHistPush *pushes, int n,
                           bool begin_group, BrdHistPlan *plan)
{
    if (!pushes || n <= 0 || n > BRD_HIST_PLAN_MAX) return false;
    if (!doc_hist_budget(doc, n)) return false;
    uint64_t mark = brd_oom_mark();
    if (brd_history_prepare_plan(doc->pool, &doc->hist, pushes, n,
                                 begin_group, plan))
        return true;
    uint64_t need = 256u + (uint64_t)n * sizeof(BrdUndoOp);
    for (int i = 0; i < n; i++) need += pushes[i].text_len;
    if (!doc_pool_retry(doc, need)) return false;
    if (!brd_history_prepare_plan(doc->pool, &doc->hist, pushes, n,
                                  begin_group, plan))
        return false;
    brd_oom_recover_since(mark);
    return true;
}

void touch_active_line(BrdLine *line)
{
    line->flags |= BRD_LF_CELLS_STALE | BRD_LF_DERIV_STALE;
    line->cells  = BRD_CELLS_UNKNOWN;
}

static void free_deriv(BrdDoc *doc, BrdLine *line)
{
    if (line->deriv) {
        doc->deriv_count--;
        doc->deriv_bytes -= brd_deriv_bytes(line->deriv);
    }
    brd_deriv_destroy(line->deriv);
    line->deriv = NULL;
}

/* ── max_cells upkeep ──────────────────────────────────────────────── */
/*
 * Growth is synchronous: every mutation re-derives the edited row's
 * cells. Exact recompute is a cluster walk O(line) — cheap for typical
 * lines. Long lines (minified) skip it: they get a conservative grow
 * bound from the inserted bytes, and ANY edit of the argmax row arms
 * the background pass below (it errs only in the generous direction,
 * so it publishes on full passes only).
 */
#define MAX_CELLS_EXACT_LIMIT (64u * 1024u)

uint32_t cells_walk(const uint8_t *text, uint32_t len, int tab_size)
{
    uint32_t off = 0, cell = 0;
    BrdCluster c;
    while (off < len
           && brd_cluster_next(text, len, off, tab_size, cell, &c)) {
        off  += c.byte_len;
        cell += c.cells;
    }
    return cell;
}

void cells_bump(BrdDoc *doc, int row, uint32_t added_cells)
{
    BrdLine *line = brd_doc_line(doc, row);
    bool is_argmax = doc->max_cells_row == row && doc->max_cells > 0;
    uint32_t len = (line->flags & BRD_LF_ACTIVE)
        ? brd_gap_len(line->gap) : line->text_len;

    if (len > MAX_CELLS_EXACT_LIMIT) {
        /* cells are stale for >64K rows: added_cells may undercount
         * the row, so every change there needs a verifying pass */
        if (added_cells > doc->max_cells && !is_argmax) {
            doc->max_cells     = added_cells;
            doc->max_cells_row = row;
        }
        brd_doc_max_cells_scan_begin(doc);
        return;
    }

    uint32_t c = brd_grid_line_cells(doc, row);
    if (c > doc->max_cells) {
        doc->max_cells     = c;
        doc->max_cells_row = row;
    } else if (is_argmax && c < doc->max_cells) {
        brd_doc_max_cells_scan_begin(doc);
    } else if (doc->max_cells_row < 0 && doc->max_cells > 0) {
        brd_doc_max_cells_scan_begin(doc);
    }
}

/* ── incremental cell accounting ────────────────────────────────────── */
/*
 * Single-line edits keep line->cells exact instead of invalidating it:
 * the first frame after a keystroke no longer walks the whole line (a
 * 2.3M-cell minified line cost tens of ms per typed character). Only
 * tab widths depend on the position, so the delta of the edited region
 * suffices plus the tab run after it, scanned until the accumulated
 * cell shift is a multiple of the tab size (from there on every tab
 * keeps its width) or the text ends.
 */

/* Cells of text[0..len) when the first cluster starts at `start`. */
static bool cells_before_edit(BrdDoc *doc, int row, uint32_t *out)
{
    return brd_grid_line_cells_bounded(doc, row, BRD_GRID_MARK_CELLS, out);
}

static uint32_t cells_from(const uint8_t *text, uint32_t len,
                           uint32_t start, int tab_size)
{
    uint32_t off = 0, cell = start;
    BrdCluster c;
    while (off < len
           && brd_cluster_next(text, len, off, tab_size, cell, &c)) {
        off  += c.byte_len;
        cell += c.cells;
    }
    return cell - start;
}

/* Last codepoint of a byte range (0 when empty). */
static uint32_t last_cp_at(const uint8_t *text, uint32_t len)
{
    uint32_t off = 0, cp = 0;
    while (off < len) {
        cp   = brd_sesc_cp_at(text + off, len - off);
        off += brd_sesc_seq_len(text + off, len - off);
    }
    return cp;
}

static bool cp_joins_left_at(const uint8_t *text, uint32_t len)
{
    return text && len
        && brd_cluster_cp_joins_left(brd_sesc_cp_at(text, len));
}

/* Whole-line cell delta of replacing [edit_byte, edit_byte+old_len) with
 * new_len bytes at cell `edit_cell`. cells_before is the line total the
 * caller read before the edit. out_stable_byte receives the first byte
 * after which every cluster moves by that one cell delta; before it the
 * shift depends on tab stops. The absolute cell of the edit is resolved
 * lazily: tab-free text has a phase-free delta.
 *
 * A >64K line whose cell at the edit cannot be resolved within the
 * landmark window reports *out_unresolved: the caller then leaves the
 * cell scalar stale (the background pass recomputes it) instead of
 * walking the line from byte 0. */
int64_t cells_after_edit(BrdDoc *doc, int row, uint32_t cells_before,
                                uint32_t edit_byte,
                                const uint8_t *old_text, uint32_t old_len,
                                uint32_t new_len, uint32_t *out_stable_byte,
                                bool *out_unresolved)
{
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    bool big = lb.len > MAX_CELLS_EXACT_LIMIT;
    if (out_unresolved) *out_unresolved = false;

    /* An extend/ZWJ/RI at either side of the junction can merge clusters,
     * so the byte-local delta below would count the neighbours wrong. */
    bool junction = false;
    if (new_len && lb.ptr) {
        junction = cp_joins_left_at(lb.ptr + edit_byte, new_len)
                || last_cp_at(lb.ptr + edit_byte, new_len) == BRD_CP_ZWJ;
    }
    if (!junction && lb.ptr && edit_byte + new_len < lb.len)
        junction = cp_joins_left_at(lb.ptr + edit_byte + new_len,
                                    lb.len - edit_byte - new_len);
    if (!junction && old_text && old_len) {
        junction = cp_joins_left_at(old_text, old_len)
                || last_cp_at(old_text, old_len) == BRD_CP_ZWJ;
        if (!junction && lb.ptr && edit_byte < lb.len)
            junction = cp_joins_left_at(lb.ptr + edit_byte,
                                        lb.len - edit_byte);
    }
    if (junction) {
        BrdLine *line = brd_doc_line(doc, row);
        line->flags |= BRD_LF_CELLS_STALE;
        *out_stable_byte = UINT32_MAX;   /* merged clusters: no uniform point */
        if (big && out_unresolved) {
            *out_unresolved = true;      /* no synchronous whole-line walk */
            return 0;
        }
        uint32_t total = brd_grid_line_cells(doc, row);
        return (int64_t)total - (int64_t)cells_before;
    }

    const uint8_t *new_text = (new_len && lb.ptr) ? lb.ptr + edit_byte : NULL;
    bool new_has_tab = new_text && memchr(new_text, 0x09, new_len) != NULL;
    bool old_has_tab = old_text && old_len
                    && memchr(old_text, 0x09, old_len) != NULL;

    uint32_t edit_cell = 0;
    if (new_has_tab || old_has_tab) {
        if (edit_byte >= lb.len) {
            /* the edit sits at the current line end: the cached line
             * scalar still describes the pre-edit text */
            if (big && out_unresolved) {
                BrdLine *line = brd_doc_line(doc, row);
                line->flags |= BRD_LF_CELLS_STALE;
                *out_stable_byte = UINT32_MAX;
                *out_unresolved = true;
                return 0;
            }
            edit_cell = cells_walk(lb.ptr, lb.len, doc->tab_size);
        } else if (big && !brd_grid_cell_of_col_bounded(doc, row, edit_byte,
                                                        BRD_GRID_MARK_CELLS,
                                                        &edit_cell)) {
            BrdLine *line = brd_doc_line(doc, row);
            line->flags |= BRD_LF_CELLS_STALE;
            *out_stable_byte = UINT32_MAX;
            if (out_unresolved) {
                *out_unresolved = true;  /* cold tab phase: background pass */
                return 0;
            }
            edit_cell = brd_grid_cell_of_col(doc, row, edit_byte);
        } else if (!big) {
            edit_cell = brd_grid_cell_of_col(doc, row, edit_byte);
        }
    }

    uint32_t new_cells = new_text
        ? cells_from(new_text, new_len, edit_cell, doc->tab_size) : 0;
    uint32_t old_cells = (old_text && old_len)
        ? cells_from(old_text, old_len, edit_cell, doc->tab_size) : 0;

    int64_t  shift = (int64_t)new_cells - (int64_t)old_cells;
    uint32_t off   = edit_byte + new_len;
    uint32_t cell  = edit_cell + new_cells;

    if (off < lb.len && shift % doc->tab_size != 0
        && !memchr(lb.ptr + off, 0x09, lb.len - off)) {
        *out_stable_byte = off;   /* no tab downstream: widths are fixed */
        return shift;
    }

    /* a tab downstream needs the running shift's absolute cell; with no
     * downstream bytes the resolved cell is unused */
    if (off < lb.len && shift % doc->tab_size != 0
        && !new_has_tab && !old_has_tab)
        cell = brd_grid_cell_of_col(doc, row, edit_byte) + new_cells;

    while (off < lb.len && shift % doc->tab_size != 0) {
        BrdCluster c;
        if (!brd_cluster_next(lb.ptr, lb.len, off, doc->tab_size, cell, &c))
            break;
        if (c.kind == BRD_CLUSTER_TAB) {
            uint32_t old_start = (uint32_t)((int64_t)cell - shift);
            uint32_t old_w = (uint32_t)doc->tab_size
                           - old_start % (uint32_t)doc->tab_size;
            shift += (int64_t)c.cells - (int64_t)old_w;
        }
        off  += c.byte_len;
        cell += c.cells;
    }
    *out_stable_byte = off;
    return shift;
}

/* max_cells upkeep after an exact cells update. */
void brd_cells_publish(BrdDoc *doc, int row, uint32_t cells)
{
    BrdLine *line = brd_doc_line(doc, row);
    line->cells = cells;
    line->flags &= (uint8_t)~BRD_LF_CELLS_STALE;
    bool is_argmax = doc->max_cells_row == row && doc->max_cells > 0;
    if (cells > doc->max_cells) {
        doc->max_cells     = cells;
        doc->max_cells_row = row;
    } else if (is_argmax && cells < doc->max_cells) {
        brd_doc_max_cells_scan_begin(doc);
    } else if (doc->max_cells_row < 0 && doc->max_cells > 0) {
        brd_doc_max_cells_scan_begin(doc);
    }
}

void brd_cells_recompute_max(BrdDoc *doc)
{
    uint32_t c, m = 0;
    int arg = -1;
    for (int row = 0; row < doc->line_count; row++) {
        c = brd_grid_line_cells(doc, row);
        if (c > m) { m = c; arg = row; }
    }
    doc->max_cells       = m;
    doc->max_cells_row   = arg;
    doc->max_scan_active = false;   /* fresh document state */
    doc->max_scan_restart = false;
}

/* Load-time shortcut: cells <= bytes + tab slack (a tab is one byte but
 * advances at most tab_size cells; every other byte yields <= 1 cell).
 * The exact pass then shrinks the seed through the normal timer steps. */
void brd_cells_max_prime(BrdDoc *doc)
{
    uint32_t best = 0;
    int best_row = -1;
    for (int row = 0; row < doc->line_count; row++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, row);
        uint32_t tabs = 0;
        const uint8_t *p = lb.ptr;
        uint32_t left = lb.len;
        while (p && left) {
            const uint8_t *t = (const uint8_t *)memchr(p, '\t', left);
            if (!t) break;
            tabs++;
            left -= (uint32_t)(t + 1 - p);
            p = t + 1;
        }
        uint64_t ub = (uint64_t)lb.len
                    + (uint64_t)(doc->tab_size - 1) * tabs;
        if (ub > UINT32_MAX) ub = UINT32_MAX;
        if ((uint32_t)ub > best) {
            best = (uint32_t)ub;
            best_row = row;
        }
    }
    doc->max_cells     = best;
    doc->max_cells_row = best_row;
    brd_doc_max_cells_scan_begin(doc);
}

void brd_doc_set_tab_size(BrdDoc *doc, int tab_size)
{
    if (!doc) return;
    if (tab_size < 1) tab_size = 1;
    if (tab_size > BRD_INDENT_TAB_SIZE_MAX)
        tab_size = BRD_INDENT_TAB_SIZE_MAX;
    if (doc->tab_size == tab_size) return;
    doc->tab_size = tab_size;
    for (int row = 0; row < doc->line_count; row++) {
        BrdLine *line = brd_doc_line(doc, row);
        line->flags |= BRD_LF_CELLS_STALE | BRD_LF_DERIV_STALE;
        line->cells  = BRD_CELLS_UNKNOWN;
        brd_deriv_forget_cell(doc, row);
        brd_deriv_forget_marks(doc, row);
    }
    brd_cells_max_prime(doc);
}

void brd_doc_set_indent_mode(BrdDoc *doc, BrdIndentMode mode)
{
    if (!doc) return;
    if ((int)mode < BRD_INDENT_AUTO || (int)mode > BRD_INDENT_TABS) return;
    doc->indent_mode = (uint8_t)mode;
}

bool brd_doc_set_paste_eol(BrdDoc *doc, BrdEol eol)
{
    if (!doc || eol < BRD_EOL_LF || eol > BRD_EOL_CRLF) return false;
    doc->paste_eol = eol;
    return true;
}

static int leading_indent_kind(const uint8_t *p, uint32_t len)
{
    uint32_t lim = len < 64u ? len : 64u;
    uint32_t i = 0;
    while (i < lim && p[i] == 0x20) i++;
    if (i == 0)
        return (len && p[0] == 0x09) ? 2 : 0;
    if (i < lim && p[i] == 0x09) return 2;
    return 1;
}

bool brd_doc_indent_style(BrdDoc *doc, int row, bool *out_spaces)
{
    if (out_spaces) *out_spaces = false;
    if (!doc) return false;
    if (doc->indent_mode == BRD_INDENT_SPACES) {
        if (out_spaces) *out_spaces = true;
        return true;
    }
    if (doc->indent_mode == BRD_INDENT_TABS) return true;
    if (row < 0 || row >= doc->line_count) return false;
    int spaces = 0, tabs = 0;
    for (int r = row - 1; r <= row + 1; r++) {
        if (r < 0 || r >= doc->line_count) continue;
        BrdLine *line = brd_doc_line(doc, r);
        uint32_t len = (line->flags & BRD_LF_ACTIVE)
            ? (line->gap ? brd_gap_len(line->gap) : 0) : line->text_len;
        /* mega lines are never indent samples: flattening one here
         * would cost a whole-line copy per Tab */
        if (len == 0 || len > MAX_CELLS_EXACT_LIMIT) continue;
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        if (!lb.ptr) continue;
        int kind = leading_indent_kind(lb.ptr, lb.len);
        if (kind == 1) spaces++;
        else if (kind == 2) tabs++;
    }
    if (spaces == 0 && tabs == 0) return false;
    if (out_spaces) *out_spaces = spaces > tabs;
    return true;
}

bool brd_doc_indent_spaces(BrdDoc *doc, int row)
{
    bool spaces = false;
    if (!brd_doc_indent_style(doc, row, &spaces)) return false;
    return spaces;
}

/* Rebase row indices that point into the line array after a structural
 * edit. delta > 0: delta rows inserted at `at`; delta < 0: -delta rows
 * removed from `at`. A scan frontier at `at` is kept there so the new
 * rows are covered by the running pass. */
static void max_cells_rows_shift(BrdDoc *doc, int at, int delta)
{
    int end = at - delta;

    if (doc->max_cells_row >= at) {
        if (delta < 0 && doc->max_cells_row < end)
            doc->max_cells_row = -1;
        else
            doc->max_cells_row += delta;
    }
    if (doc->max_scan_arg >= at) {
        if (delta < 0 && doc->max_scan_arg < end)
            doc->max_scan_arg = -1;
        else
            doc->max_scan_arg += delta;
    }
    if (delta < 0) {
        if (doc->max_scan_row >= at) {
            if (doc->max_scan_row <= end)
                doc->max_scan_row = at;
            else
                doc->max_scan_row += delta;
        }
    } else if (doc->max_scan_row > at) {
        doc->max_scan_row += delta;
    }
    if (doc->max_scan_row > doc->line_count)
        doc->max_scan_row = doc->line_count;
}

/* Replace-block TU entry points (see brd_doc_internal.h). */
bool doc_lines_reserve(BrdDoc *doc, int rows)
{
    return lines_reserve(doc, rows);
}

void doc_lines_shrink(BrdDoc *doc, int rows)
{
    size_t need = (size_t)rows * sizeof(BrdLine);
    flo_realloc(doc->pool, *doc->lines_handle, need, 0);
}

void doc_commit_begin(BrdDoc *doc) { DOC_COMMIT_BEGIN(doc); }
void doc_commit_end(BrdDoc *doc)   { DOC_COMMIT_END(doc); }

void doc_drop_line_deriv(BrdDoc *doc, BrdLine *line)
{
    free_deriv(doc, line);
}

void doc_max_cells_rows_shift(BrdDoc *doc, int at, int delta)
{
    max_cells_rows_shift(doc, at, delta);
}

/* Apply a cells_after_edit result to the row. An unresolved mega-line
 * edit (see cells_after_edit) drops the row-local checkpoint and leaves
 * the scalar stale: cells_bump arms the background pass instead of
 * walking the line here. */
void cells_apply_edit(BrdDoc *doc, int row, uint32_t cells_before,
                             int64_t delta, bool unresolved,
                             uint32_t edit_byte, uint32_t old_len,
                             uint32_t new_len, uint32_t stable)
{
    BrdLine *line = brd_doc_line(doc, row);
    if (unresolved) {
        brd_deriv_forget_cell(doc, row);
        touch_active_line(line);
        cells_bump(doc, row, 0);
        return;
    }
    uint32_t new_cells = (uint32_t)((int64_t)cells_before + delta);
    brd_deriv_note_edit(doc, row, edit_byte, old_len, new_len, delta, stable);
    brd_cells_publish(doc, row, new_cells);
}

static void max_scan_restart_pass(BrdDoc *doc)
{
    doc->max_scan_row     = 0;
    doc->max_scan_max     = 0;
    doc->max_scan_arg     = -1;
    doc->max_scan_version = doc->content_version;
    doc->max_scan_restart = false;
}

void brd_doc_max_cells_scan_begin(BrdDoc *doc)
{
    if (doc->max_scan_active) {
        /* The pass has already covered rows whose value just changed: it
         * can no longer prove a lower maximum, so it must start over. */
        doc->max_scan_restart = true;
        return;
    }
    doc->max_scan_active = true;
    max_scan_restart_pass(doc);
}

bool brd_doc_max_cells_scan_step(BrdDoc *doc, uint32_t rows_cap, bool *done)
{
    if (done) *done = false;
    if (!doc->max_scan_active) {
        if (done) *done = true;
        return true;
    }
    if (doc->max_scan_restart) max_scan_restart_pass(doc);

    int end = doc->max_scan_row + (int)rows_cap;
    if (end > doc->line_count) end = doc->line_count;
    for (int r = doc->max_scan_row; r < end; r++) {
        uint32_t c = brd_grid_line_cells(doc, r);
        if (c > doc->max_scan_max) {
            doc->max_scan_max = c;
            doc->max_scan_arg = r;
        }
    }
    doc->max_scan_row = end;

    if (doc->max_scan_row < doc->line_count) return true;

    /* Publish only full passes: a partial maximum may be smaller than
     * the true one — the forbidden direction. Edits during the pass grow
     * the max synchronously, so a stale-high max is kept generously
     * unless the pass covered one exact content_version. A dirty pass
     * that would lower the max restarts instead of disarming. */
    bool clean_pass = doc->content_version == doc->max_scan_version;
    if (!clean_pass && doc->max_scan_max < doc->max_cells) {
        max_scan_restart_pass(doc);
        return true;
    }
    if (doc->max_scan_max >= doc->max_cells || clean_pass) {
        doc->max_cells     = doc->max_scan_max;
        doc->max_cells_row = doc->max_scan_arg;
    }
    doc->max_scan_active = false;
    doc->max_scan_restart = false;
    if (done) *done = true;
    return true;
}

/* ── structural helpers: split / merge lines (Enter and its undo) ──── */

typedef struct {
    int      row, col;
    BrdEol   new_head_eol;
    int      old_count;
    BrdGap  *new_gap;
} BrdSplitPrep;

static bool split_line_prepare(BrdDoc *doc, int row, int col,
                               BrdEol new_head_eol, BrdSplitPrep *prep)
{
    memset(prep, 0, sizeof *prep);
    if (!activate_line(doc, row)) return false;

    BrdLine *line = brd_doc_line(doc, row);
    uint32_t len  = brd_gap_len(line->gap);
    uint32_t at   = (col < 0) ? 0 : (uint32_t)col;
    if (at > len) at = len;

    uint32_t ck_byte, ck_cell;
    if (brd_deriv_known_cell(doc, row, &ck_byte, &ck_cell) && ck_byte >= at)
        brd_deriv_forget_cell(doc, row);

    uint32_t tail_len = 0;
    uint8_t *tail = brd_gap_extract(line->gap, at, len, &tail_len);
    if (!tail) return false;

    BrdGap *new_gap = brd_gap_create(doc->pool, &doc->gap_slab, tail, tail_len);
    free(tail);
    if (!new_gap) return false;

    int old_count = doc->line_count;
    if (!lines_reserve(doc, old_count + 1)) {
        brd_gap_destroy(doc->pool, &doc->gap_slab, new_gap);
        return false;
    }

    prep->row           = row;
    prep->col           = (int)at;
    prep->new_head_eol  = new_head_eol;
    prep->old_count     = old_count;
    prep->new_gap       = new_gap;
    return true;
}

static void split_line_abort(BrdDoc *doc, BrdSplitPrep *prep)
{
    if (prep->new_gap)
        brd_gap_destroy(doc->pool, &doc->gap_slab, prep->new_gap);
    prep->new_gap = NULL;
}

/* Capacity is reserved; nothing below can fail. */
static void split_line_commit(BrdDoc *doc, BrdSplitPrep *prep)
{
    int row = prep->row;
    uint32_t at = (uint32_t)prep->col;
    BrdLine *line = brd_doc_line(doc, row);
    uint32_t len = brd_gap_len(line->gap);
    BrdEol old_eol = (BrdEol)line->eol;

    brd_gap_delete(line->gap, at, len - at);
    brd_gap_shrink(doc->pool, line->gap);
    line = brd_doc_line(doc, row);
    touch_active_line(line);
    line->eol = (uint8_t)prep->new_head_eol;

    BrdLine new_line = {
        .eol   = (uint8_t)old_eol,
        .flags = BRD_LF_ACTIVE | BRD_LF_CELLS_STALE | BRD_LF_DERIV_STALE,
        .cells = BRD_CELLS_UNKNOWN,
        .gap   = prep->new_gap,
    };

    int old_count = prep->old_count;
    BrdLine *lines = brd_doc_line(doc, 0);
    memmove(lines + row + 2, lines + row + 1,
            (size_t)(old_count - row - 1) * sizeof(BrdLine));
    lines[row + 1] = new_line;
    doc->line_count = old_count + 1;
    prep->new_gap = NULL;
    max_cells_rows_shift(doc, row + 1, 1);
}

bool split_line_at(BrdDoc *doc, int row, int col, BrdEol new_head_eol)
{
    BrdSplitPrep prep;
    if (!split_line_prepare(doc, row, col, new_head_eol, &prep)) return false;
    split_line_commit(doc, &prep);
    return true;
}

typedef struct {
    int       row;
    uint8_t  *next_copy;
    uint32_t  next_len;
} BrdMergePrep;

static bool merge_lines_prepare(BrdDoc *doc, int row, BrdMergePrep *prep)
{
    memset(prep, 0, sizeof *prep);
    if (row < 0 || row + 1 >= doc->line_count) return false;
    if (!activate_line(doc, row)) return false;
    if (!activate_line(doc, row + 1)) return false;
    prep->row = row;

    uint32_t join_col = brd_doc_line_len(doc, row);
    uint32_t ck_byte, ck_cell;
    if (brd_deriv_known_cell(doc, row, &ck_byte, &ck_cell)
        && ck_byte >= join_col)
        brd_deriv_forget_cell(doc, row);

    /* The next line's bytes are copied OUT of the pool before any pool
     * operation: the reserve/insert can move the block it points at. */
    BrdLine *next = brd_doc_line(doc, row + 1);
    uint32_t next_len = brd_gap_len(next->gap);
    uint8_t *copy = (uint8_t *)brd_malloc(next_len ? next_len : 1);
    if (!copy) {
        brd_oom_report("malloc", "brd_doc.merge_lines.copy_next",
                       next_len ? next_len : 1, NULL);
        return false;
    }
    brd_gap_flatten_to(next->gap, copy);
    prep->next_len  = next_len;
    prep->next_copy = copy;

    BrdLine *cur = brd_doc_line(doc, row);
    if (!brd_gap_reserve(doc->pool, cur->gap, next_len)) {
        free(copy);
        prep->next_copy = NULL;
        return false;
    }
    return true;
}

static void merge_lines_abort(BrdMergePrep *prep)
{
    free(prep->next_copy);
    prep->next_copy = NULL;
}

/* Capacity is reserved; nothing below can fail. */
static void merge_lines_commit(BrdDoc *doc, BrdMergePrep *prep)
{
    int row = prep->row;
    BrdLine *cur = brd_doc_line(doc, row);
    uint32_t cur_len = brd_gap_len(cur->gap);
    if (prep->next_len > 0)
        brd_gap_insert_bytes(doc->pool, cur->gap, cur_len,
                             prep->next_copy, prep->next_len);
    free(prep->next_copy);
    prep->next_copy = NULL;

    cur  = brd_doc_line(doc, row);
    BrdLine *next = brd_doc_line(doc, row + 1);
    touch_active_line(cur);
    cur->eol = next->eol;

    free_deriv(doc, next);
    brd_gap_destroy(doc->pool, &doc->gap_slab, next->gap);

    BrdLine *lines = brd_doc_line(doc, 0);
    memmove(lines + row + 1, lines + row + 2,
            (size_t)(doc->line_count - row - 2) * sizeof(BrdLine));
    doc->line_count--;
    doc_lines_shrink(doc, doc->line_count);
    max_cells_rows_shift(doc, row + 1, -1);
}

bool merge_lines_at(BrdDoc *doc, int row)
{
    BrdMergePrep prep;
    if (!merge_lines_prepare(doc, row, &prep)) return false;
    merge_lines_commit(doc, &prep);
    return true;
}

/* ── lifecycle ─────────────────────────────────────────────────────── */

/* Process-wide id counter for every BrdDoc, including print clones.
 * Atomic so a platform that creates a clone on a worker thread cannot
 * duplicate ids. */
static _Atomic uint32_t g_doc_id;

static uint32_t next_doc_id(void)
{
    return atomic_fetch_add_explicit(&g_doc_id, 1u, memory_order_relaxed) + 1u;
}

BrdDoc *brd_doc_new(FloPool *pool)
{
    BrdDoc *doc = (BrdDoc *)brd_calloc(1, sizeof(*doc));
    if (!doc) return NULL;

    doc->doc_id    = next_doc_id();
    doc->pool      = pool;
    brd_gap_slab_init(&doc->gap_slab);
    doc->tab_size  = BRD_TAB_SIZE;
    doc->indent_mode = BRD_INDENT_AUTO;
    doc->paste_eol = BRD_EOL_CRLF;
    doc->max_cells_row = -1;
    doc->scratch_row = UINT32_MAX;
    brd_history_init(&doc->hist);

    size_t need = sizeof(BrdLine);
    doc->lines_handle = flo_try_alloc_kind(pool, need,
                                           need + 64 * sizeof(BrdLine),
                                           FLO_KIND_LINES);
    if (!doc->lines_handle) {
        free(doc);
        return NULL;
    }

    *(BrdLine *)*doc->lines_handle =
        (BrdLine){ .eol = BRD_EOL_NONE, .cells = BRD_CELLS_UNKNOWN };
    doc->line_count = 1;
    budget_init(doc);
    return doc;
}

size_t brd_doc_line_array_bytes(int line_count)
{
    if (line_count < 1) line_count = 1;
    size_t n  = (size_t)line_count;
    size_t hr = (n / 8 >= 64 ? n / 8 : 64u);
    return (n + hr) * sizeof(BrdLine);
}

BrdDoc *brd_doc_from_file(BrdFile *file, FloPool *pool)
{
    return brd_doc_from_file_ex(file, pool, NULL);
}

BrdDoc *brd_doc_from_file_ex(BrdFile *file, FloPool *pool,
                             BrdDocLoadStatus *out_status)
{
    if (out_status) *out_status = BRD_DOC_LOAD_INVALID;
    if (!file || !pool || file->line_count < 1 || !file->line_index)
        return NULL;
    if (file->text_len > 0 && !file->text_buf) return NULL;

    BrdDoc *doc = (BrdDoc *)brd_calloc(1, sizeof(*doc));
    if (!doc) {
        if (out_status) *out_status = BRD_DOC_LOAD_OOM;
        return NULL;
    }

    /* text_len of a decoded file already includes the EOLs; a snapshot
     * rebuild does not, so the sum over the index is the one right
     * measure for both. */
    uint64_t text_bytes = 0;
    uint64_t last_end = 0;
    for (int i = 0; i < file->line_count; i++) {
        BrdFileLine *fl = &file->line_index[i];
        if (fl->off < last_end) {
            free(doc);
            return NULL;
        }
        if ((uint64_t)fl->off + fl->len > (uint64_t)file->text_len) {
            free(doc);
            return NULL;
        }
        last_end = (uint64_t)fl->off + fl->len;
        if (i + 1 == file->line_count && fl->eol != BRD_EOL_NONE) {
            free(doc);
            return NULL;
        }
        text_bytes += (uint64_t)fl->len + eol_units(fl->eol);
    }

    doc->doc_id     = next_doc_id();
    doc->file       = file;
    doc->pool       = pool;
    brd_gap_slab_init(&doc->gap_slab);
    doc->tab_size   = BRD_TAB_SIZE;
    doc->indent_mode = BRD_INDENT_AUTO;
    doc->line_count = file->line_count;
    doc->escape_count = file->escape_count;
    doc->max_cells_row = -1;
    doc->scratch_row = UINT32_MAX;
    brd_history_init(&doc->hist);
    doc->text_bytes = text_bytes;

    doc->paste_eol = BRD_EOL_CRLF;
    BrdEol first_eol = BRD_EOL_NONE;
    bool saw_any_eol = false;
    for (int i = 0; i < file->line_count; i++) {
        BrdEol e = file->line_index[i].eol;
        if (e != BRD_EOL_NONE) {
            if (!saw_any_eol) { first_eol = e; saw_any_eol = true; doc->paste_eol = e; }
            else if (e != first_eol) doc->is_mixed_eol = true;
        }
    }

    uint64_t need64 = (uint64_t)doc->line_count * sizeof(BrdLine);
    if (need64 > SIZE_MAX) {
        free(doc);
        return NULL;
    }
    size_t need     = (size_t)need64;
    size_t overhead = flo_block_overhead(need);
    size_t reserved = brd_doc_line_array_bytes(doc->line_count);
    size_t avail    = flo_avail(pool);
    if (need > avail || overhead > avail - need) {
        /* a document whose line array cannot fit at all is refused here
         * so the caller can tell the user; the try-alloc below still
         * handles a race with the remaining pool. Headroom (reserved) is
         * not a condition. */
        char detail[80];
        snprintf(detail, sizeof detail, "pool avail %zu need %zu",
                 avail, need);
        brd_oom_report("flo", "brd_doc.from_file.guard", need, detail);
        if (out_status) *out_status = BRD_DOC_LOAD_POOL;
        free(doc);
        return NULL;
    }
    doc->lines_handle = flo_try_alloc_kind(pool, need, reserved,
                                           FLO_KIND_LINES);
    if (!doc->lines_handle) {
        if (out_status) *out_status = BRD_DOC_LOAD_OOM;
        free(doc);
        return NULL;
    }

    BrdLine *lines = (BrdLine *)*doc->lines_handle;
    for (int i = 0; i < doc->line_count; i++) {
        lines[i] = (BrdLine){
            .text_off = file->line_index[i].off,
            .text_len = file->line_index[i].len,
            .eol     = (uint8_t)file->line_index[i].eol,
            .cells   = BRD_CELLS_UNKNOWN,
        };
    }
    budget_init(doc);
    brd_doc_verify(doc, "load");
    if (out_status) *out_status = BRD_DOC_LOAD_OK;
    return doc;
}

void brd_doc_close(BrdDoc *doc)
{
    if (!doc) return;
    for (int i = 0; i < doc->line_count; i++) {
        BrdLine *line = brd_doc_line(doc, i);
        free_deriv(doc, line);
        if (line->gap) brd_gap_destroy(doc->pool, &doc->gap_slab, line->gap);
    }
    brd_gap_slab_release(&doc->gap_slab);
    if (doc->lines_handle && *doc->lines_handle)
        flo_free_handle(doc->pool, doc->lines_handle);
    brd_history_free(doc->pool, &doc->hist);
    brd_lex_free(doc->lex);
    brd_diag_free(doc->diag);
    free(doc->scratch);
    free(doc);
}

void brd_doc_touch_content_range(BrdDoc *doc, int min_row, int max_row)
{
    doc->content_version++;
    if (min_row < 0) min_row = 0;
    if (max_row < min_row) max_row = min_row;
    brd_lex_note_content_change_range(doc, min_row, max_row);
    brd_diag_note_content_change_range(doc, min_row, max_row, -1, -1);
}

void brd_doc_touch_content(BrdDoc *doc, int min_row)
{
    brd_doc_touch_content_range(doc, min_row, min_row);
}

void brd_doc_touch_content_at(BrdDoc *doc, int row, int32_t col_min,
                              int32_t col_max)
{
    doc->content_version++;
    if (row < 0) row = 0;
    if (col_min < 0 || col_max < col_min) col_min = col_max = -1;
    brd_lex_note_content_change_range(doc, row, row);
    brd_diag_note_content_change_range(doc, row, row, col_min, col_max);
}

/* ── content access ────────────────────────────────────────────────── */

/* The flatten buffer is shared by the active line: grow with a gap-style
 * reserve (typing used to realloc per byte) and shrink lazily when a
 * mega-line flatten left a huge cap behind. */
#define BRD_SCRATCH_SHRINK_MIN (64u * 1024u)

static bool scratch_fit(BrdDoc *doc, uint32_t len)
{
    uint32_t want = len + (len >= 4096u ? len / 8u : 0u) + 1u;
    if (want < 256u) want = 256u;
    if (doc->scratch_cap < len) {
        uint8_t *ns = (uint8_t *)brd_realloc(doc->scratch, want);
        if (!ns) return false;
        doc->scratch     = ns;
        doc->scratch_cap = want;
        return true;
    }
    if (doc->scratch_cap > 2u * want + BRD_SCRATCH_SHRINK_MIN) {
        uint8_t *ns = (uint8_t *)brd_realloc(doc->scratch, want);
        if (ns) {   /* a failed shrink keeps the oversized block */
            doc->scratch     = ns;
            doc->scratch_cap = want;
        }
    }
    return true;
}

BrdLineBytes brd_doc_line_bytes(BrdDoc *doc, int row)
{
    BrdLineBytes b = { NULL, 0 };
    if (!doc || row < 0 || row >= doc->line_count) return b;

    BrdLine *line = brd_doc_line(doc, row);
    if (line->flags & BRD_LF_ACTIVE) {
        if (!line->gap) return b;
        b.len = brd_gap_len(line->gap);
        if (!b.len) {
            scratch_fit(doc, 0);
            return b;
        }

        /* The pool block is [LEFT|GAP|RIGHT]; it is a valid logical view
         * only when the gap is parked at the end. Otherwise flatten into
         * the doc scratch buffer. The flatten is cached per (row,
         * content_version): a wrapped line asks for the same row once per
         * visual row, and every call used to copy the whole line. */
        uint8_t *buf = (uint8_t *)*line->gap->handle;
        if (line->gap->gap_end == line->gap->capacity) {
            /* reads that never touch the scratch still shrink it: a cap
             * left behind by an old mega flatten would outlive the doc
             * otherwise (the shrink itself preserves the cache content) */
            scratch_fit(doc, 0);
            b.ptr = buf;
            return b;
        }
        if (doc->scratch_row == (uint32_t)row
            && doc->scratch_version == doc->content_version
            && doc->scratch_gap_start == line->gap->gap_start
            && doc->scratch_gap_end == line->gap->gap_end
            && doc->scratch_cap >= b.len) {
            scratch_fit(doc, b.len);   /* lazy shrink; content survives */
            b.ptr = doc->scratch;
            return b;
        }
        if (!scratch_fit(doc, b.len)) {
            /* reads must not fail: park the gap and lend the pool block
             * instead (callers cannot tell an empty line from a failed
             * flatten) */
            brd_oom_report("malloc", "brd_doc.line_bytes.scratch", b.len, NULL);
            brd_gap_park(line->gap);
            b.ptr = (uint8_t *)*line->gap->handle;
            return b;
        }
        brd_gap_flatten_to(line->gap, doc->scratch);
        b.ptr = doc->scratch;
        doc->scratch_row       = (uint32_t)row;
        doc->scratch_version   = doc->content_version;
        doc->scratch_gap_start = line->gap->gap_start;
        doc->scratch_gap_end   = line->gap->gap_end;
    } else {
        /* inactive row: the file text lends directly, the scratch is idle */
        scratch_fit(doc, 0);
        b.len = line->text_len;
        b.ptr = b.len ? doc->file->text_buf + line->text_off : NULL;
    }
    return b;
}

uint32_t brd_doc_line_len(BrdDoc *doc, int row)
{
    if (!doc || row < 0 || row >= doc->line_count) return 0;
    BrdLine *line = brd_doc_line(doc, row);
    if (line->flags & BRD_LF_ACTIVE)
        return line->gap ? brd_gap_len(line->gap) : 0;
    return line->text_len;
}

bool brd_doc_has_text(BrdDoc *doc)
{
    if (!doc) return false;
    return doc->line_count > 1 || brd_doc_line_len(doc, 0) > 0;
}

uint32_t brd_doc_leading_ws(BrdDoc *doc, int row, uint8_t *dst, uint32_t cap,
                            uint32_t *out_cells)
{
    if (out_cells) *out_cells = 0;
    if (!doc || row < 0 || row >= doc->line_count) return 0;

    BrdLine *line = brd_doc_line(doc, row);
    uint32_t len = (line->flags & BRD_LF_ACTIVE)
        ? (line->gap ? brd_gap_len(line->gap) : 0) : line->text_len;
    uint32_t tab = doc->tab_size > 0 ? (uint32_t)doc->tab_size
                                     : (uint32_t)BRD_TAB_SIZE;
    uint32_t cell = 0, i = 0;
    for (; i < len; i++) {
        uint8_t c = (line->flags & BRD_LF_ACTIVE)
            ? brd_gap_byte_at(line->gap, i)
            : doc->file->text_buf[line->text_off + i];
        if (c != 0x20 && c != 0x09) break;
        if (dst && i < cap) dst[i] = c;
        cell = (c == 0x09) ? (cell / tab + 1) * tab : cell + 1;
    }
    if (out_cells) *out_cells = cell;
    return i;
}

uint32_t brd_doc_recount_escapes(BrdDoc *doc)
{
    if (!doc) return 0;
    uint32_t n = 0;
    for (int i = 0; i < doc->line_count; i++) {
        BrdLineBytes b = brd_doc_line_bytes(doc, i);
        n += count_escapes_in(b.ptr, b.len);
    }
    return n;
}

bool brd_doc_validate(BrdDoc *doc, BrdDocAudit *out)
{
    BrdDocAudit a = { 0, -1, 0, 0, NULL, false };
    if (!doc) {
        a.why = "null document";
        if (out) *out = a;
        return false;
    }

    uint32_t sum = 0;
    for (int r = 0; r < doc->line_count; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        BrdTextAudit ta;
        if (!brd_sesc_audit(lb.ptr, lb.len, &ta)) {
            a.escapes = sum + ta.escapes;
            a.bad_row = r;
            a.bad_col = ta.bad_off > UINT32_MAX ? UINT32_MAX
                                                : (uint32_t)ta.bad_off;
            a.bad_byte = ta.bad_byte;
            a.why = ta.why;
            if (out) *out = a;
            return false;
        }
        sum += ta.escapes;
    }

    a.escapes = sum;
    a.counter_mismatch = (sum != doc->escape_count);
    if (out) *out = a;
    return !a.counter_mismatch;
}

void brd_doc_verify(BrdDoc *doc, const char *where)
{
#if FLO_DEBUG_MODE > 0
    BrdDocAudit a;
    if (!brd_doc_validate(doc, &a)) {
        fprintf(stderr,
                "bred4: text invariant failed in %s: row %d col %u "
                "byte 0x%02X (%s), escapes %u, counter %u\n",
                where ? where : "?", a.bad_row, a.bad_col, a.bad_byte,
                a.why ? a.why : "escape counter mismatch",
                a.escapes, doc ? doc->escape_count : 0);
        abort();
    }

    /* incremental accounting keeps the scalar exact: unknown or stale
     * rows are skipped, a published one must match a full walk */
    for (int r = 0; r < doc->line_count; r++) {
        BrdLine *line = brd_doc_line(doc, r);
        if ((line->flags & BRD_LF_CELLS_STALE)
            || line->cells == BRD_CELLS_UNKNOWN)
            continue;
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        uint32_t walk = cells_walk(lb.ptr, lb.len, doc->tab_size);
        if (walk != line->cells) {
            fprintf(stderr,
                    "bred4: cells invariant failed in %s: row %d cached %u "
                    "walked %u\n",
                    where ? where : "?", r, line->cells, walk);
            abort();
        }
    }
#else
    (void)doc;
    (void)where;
#endif
}

bool brd_doc_find_escape(BrdDoc *doc, int from_row, uint32_t from_col,
                         int dir, int *out_row, uint32_t *out_col)
{
    if (!doc || !out_row || !out_col || dir == 0) return false;
    if (from_row < 0 || from_row >= doc->line_count) return false;

    if (dir > 0) {
        for (int r = from_row; r < doc->line_count; r++) {
            BrdLineBytes b = brd_doc_line_bytes(doc, r);
            if (!b.ptr || b.len == 0) continue;
            uint32_t off = (r == from_row) ? from_col : 0;
            if (off > b.len) off = b.len;

            if (r == from_row && off < b.len) {
                uint32_t n = brd_sesc_seq_len(b.ptr + off, b.len - off);
                if (brd_sesc_is_escape_cp(
                        brd_sesc_cp_at(b.ptr + off, b.len - off)))
                    off += n;
            }
            while (off < b.len) {
                uint32_t cp = brd_sesc_cp_at(b.ptr + off, b.len - off);
                uint32_t n  = brd_sesc_seq_len(b.ptr + off, b.len - off);
                if (brd_sesc_is_escape_cp(cp)) {
                    *out_row = r;
                    *out_col = off;
                    return true;
                }
                off += n ? n : 1;
            }
        }
        return false;
    }

    for (int r = from_row; r >= 0; r--) {
        BrdLineBytes b = brd_doc_line_bytes(doc, r);
        if (!b.ptr || b.len == 0) continue;
        uint32_t limit = (r == from_row) ? from_col : b.len;
        if (limit > b.len) limit = b.len;

        uint32_t off = 0, last = UINT32_MAX;
        while (off < limit) {
            uint32_t cp = brd_sesc_cp_at(b.ptr + off, b.len - off);
            uint32_t n  = brd_sesc_seq_len(b.ptr + off, b.len - off);
            if (brd_sesc_is_escape_cp(cp)) last = off;
            off += n ? n : 1;
        }
        if (last != UINT32_MAX) {
            *out_row = r;
            *out_col = last;
            return true;
        }
    }
    return false;
}

/* Nearest cluster boundary in `dir` (+1/-1) from a byte column; line end
 * when the step would run past it. Works on the document, not on a
 * renderer window. */
uint32_t brd_doc_col_step(BrdDoc *doc, int row, uint32_t col, int dir)
{    if (!doc || row < 0 || row >= doc->line_count) return col;
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (!lb.ptr || lb.len == 0) return 0;
    if (col > lb.len) col = lb.len;

    if (dir > 0) {
        if (col >= lb.len) return lb.len;
        uint32_t off = brd_doc_snap_col(doc, row, col);
        BrdCluster c;
        if (!brd_cluster_next(lb.ptr, lb.len, off, doc->tab_size, 0, &c))
            return lb.len;
        return off + c.byte_len;
    }
    if (col == 0) return 0;
    uint32_t off = brd_doc_snap_col(doc, row, col);
    return off < col ? off : brd_doc_snap_col(doc, row, col - 1);
}

/* An edit can leave a point just before a codepoint that joins left
 * (Extend/ZWJ/RI): the position stops being a cluster boundary. Move
 * past the cluster that absorbed it. */
uint32_t brd_doc_join_col(BrdDoc *doc, int row, uint32_t col)
{
    if (!doc || row < 0 || row >= doc->line_count) return col;
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (!lb.ptr || col == 0 || col >= lb.len) return col;
    uint32_t cp = brd_sesc_cp_at(lb.ptr + col, lb.len - col);
    if (!brd_cluster_cp_joins_left(cp)) return col;
    /* The class predicate is context-free: the FIRST regional indicator of
     * a flag (and a mark at the line start) joins left by class but still
     * starts its own cluster. Keep a caret that already sits on a cluster
     * boundary; only a point inside a cluster moves to its end. */
    uint32_t snap = brd_doc_snap_col(doc, row, col);
    if (snap == col) return col;
    BrdCluster c;
    if (!brd_cluster_next(lb.ptr, lb.len, snap, doc->tab_size, 0, &c))
        return lb.len;
    return snap + c.byte_len;
}

uint32_t brd_doc_snap_col(BrdDoc *doc, int row, uint32_t col)
{
    if (!doc || row < 0 || row >= doc->line_count) return 0;
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (!lb.ptr || lb.len == 0) return 0;
    if (col > lb.len) col = lb.len;

    brd_grid_debug_note_snap(1, 0);
    uint32_t off, cell;
    brd_deriv_seed(doc, row, col, &off, &cell);

    BrdClusterHit hit;
    uint32_t walked = 0;
    if (!brd_cluster_walk(&lb, off, cell, col, UINT32_MAX, doc->tab_size,
                          doc, NULL, &hit, &walked)) {
        brd_grid_debug_note_snap(0, walked);
        return 0;
    }
    brd_grid_debug_note_snap(0, walked);
    brd_deriv_note_cell(doc, row, hit.byte, hit.cell);
    return hit.byte;
}

/* ── single-line editing ───────────────────────────────────────────── */

bool brd_doc_insert_bytes(BrdDoc *doc, int row, int col,
                          const uint8_t *src, uint32_t len,
                          BrdEditInfo *ei, int *new_row, int *new_col)
{
    *ei = (BrdEditInfo){0};
    *new_row = row;
    *new_col = col;

    if (row < 0 || row >= doc->line_count) return false;
    if (col < 0) col = 0;
    uint32_t line_len = brd_doc_line_len(doc, row);
    if ((uint32_t)col > line_len) col = (int)line_len;
    *new_col = col;
    if (len == 0) return true;
#if FLO_DEBUG_MODE > 0
    text_verify(src, len, "insert");
    verify_insert_source(doc, src, len, "brd_doc.insert_bytes.pool_src");
#endif
    uint64_t pool_need = (uint64_t)len + 256u;
    if (!doc_budget_pool(doc, pool_need)) return false;
    if (len >= 4096u
        && !doc_budget_exact(doc, brd_doc_text_bytes(doc) + (uint64_t)len))
        return false;

    if (!doc_activate_line(doc, row)) return false;
    if (!doc_gap_reserve(doc, row, len)) return false;

    /* exact cells before the edit: the delta below is relative to them */
    uint32_t cells_before = 0;
    bool cells_known = cells_before_edit(doc, row, &cells_before);

    int nc = col + (int)len;
    BrdHistPush push = {
        .type = BRD_OP_INSERT, .row = row, .col = col,
        .text = src, .text_len = len,
        .caret_rb = row, .caret_cb = col,
        .caret_ra = row, .caret_ca = nc,
    };
    BrdHistPlan plan;
    if (!doc_hist_prepare_plan(doc, &push, 1, false, &plan))
        return false;

    DOC_COMMIT_BEGIN(doc);
    BrdLine *line = brd_doc_line(doc, row);
    brd_gap_insert_bytes(doc->pool, line->gap, (uint32_t)col, src, len);
    line = brd_doc_line(doc, row);   /* pool may have moved the array */
    escapes_add(doc, count_escapes_in(src, len));

    brd_doc_touch_content_at(doc, row, col, col);
    if (len >= 4096u)
        brd_lex_doc_cap_check(doc);
    uint32_t stable = 0;
    bool recount = !cells_known;
    int64_t delta = 0;
    if (cells_known)
        delta = cells_after_edit(doc, row, cells_before, (uint32_t)col,
                                 NULL, 0, len, &stable, &recount);
    cells_apply_edit(doc, row, cells_before, delta, recount,
                     (uint32_t)col, 0, len, stable);

    brd_history_push_plan(doc->pool, &doc->hist, &push, 1, &plan);
    DOC_COMMIT_END(doc);

    *new_col = nc;
    *ei = (BrdEditInfo){ .row = row, .col = col, .delta_rows = 0,
                         .delta_cols = (int)len };
    return true;
}

bool brd_doc_insert_external_bytes(BrdDoc *doc, int row, int col,
                                   const uint8_t *src, uint32_t len,
                                   BrdEditInfo *ei, int *new_row, int *new_col)
{
    *ei = (BrdEditInfo){0};
    *new_row = row;
    *new_col = col;

    size_t clean_len = 0;
    uint8_t *clean = brd_sesc_sanitize_external(src, len, &clean_len);
    if ((!clean && len) || clean_len > UINT32_MAX) {
        free(clean);
        return false;
    }
    bool ok = brd_doc_insert_bytes(doc, row, col, clean,
                                   (uint32_t)clean_len, ei, new_row, new_col);
    free(clean);
    return ok;
}

bool brd_doc_insert_cp(BrdDoc *doc, int row, int col, uint32_t cp,
                       BrdEditInfo *ei, int *new_row, int *new_col)
{
    uint8_t tmp[4];
    int n = brd_sesc_put_cp(tmp, cp);
    if (n == 0) {
        /* Unassignable input (lone surrogate / out of range) — typed
         * characters are real codepoints; the platform layer maps them
         * to U+FFFD before reaching here. */
        n = brd_sesc_put_cp(tmp, 0xFFFD);
    }
    return brd_doc_insert_bytes(doc, row, col, tmp, (uint32_t)n,
                                ei, new_row, new_col);
}

bool brd_doc_overwrite_cp(BrdDoc *doc, int row, int col, uint32_t cp,
                          BrdEditInfo *ei, int *new_row, int *new_col)
{
    *ei = (BrdEditInfo){0};
    *new_row = row;
    *new_col = col;

    if (row < 0 || row >= doc->line_count) return false;
    uint8_t new_seq[4];
    int new_len = brd_sesc_put_cp(new_seq, cp);
    if (new_len == 0)
        new_len = brd_sesc_put_cp(new_seq, 0xFFFD);

    /* the replacement group pushes two ops and the insert path pushes one:
     * reserve before the first mutation so no push can fail after it */
    uint32_t len = brd_doc_line_len(doc, row);
    if (col >= (int)len)
        return brd_doc_insert_bytes(doc, row, col, new_seq, (uint32_t)new_len,
                                    ei, new_row, new_col);

    uint64_t pool_need = (uint64_t)new_len + 256u;
    if (!doc_budget_pool(doc, pool_need)) return false;
    if (!doc_activate_line(doc, row)) return false;

    /* Snapshot the old sequence before any pool operation. */
    uint8_t old_seq[4];
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    uint32_t old_len = brd_sesc_seq_len(lb.ptr + col, lb.len - (uint32_t)col);
    if (old_len == 0 || old_len > sizeof old_seq) return false;
    memcpy(old_seq, lb.ptr + col, old_len);

    if (!doc_gap_reserve(doc, row, (uint32_t)new_len)) return false;

    uint32_t cells_before = 0;
    bool cells_known = cells_before_edit(doc, row, &cells_before);
    int nc = col + new_len;

    /* DELETE old + INSERT new as one atomic group — a single Ctrl+Z must
     * restore the overwritten character, not need two presses. */
    BrdHistPush ps[2] = {
        { .type = BRD_OP_DELETE_FWD, .row = row, .col = col,
          .text = old_seq, .text_len = old_len,
          .caret_rb = row, .caret_cb = col,
          .caret_ra = row, .caret_ca = col },
        { .type = BRD_OP_INSERT, .row = row, .col = col,
          .text = new_seq, .text_len = (uint32_t)new_len,
          .caret_rb = row, .caret_cb = col,
          .caret_ra = row, .caret_ca = nc },
    };
    BrdHistPlan plan;
    if (!doc_hist_prepare_plan(doc, ps, 2, true, &plan)) return false;

    DOC_COMMIT_BEGIN(doc);
    BrdLine *line = brd_doc_line(doc, row);
    brd_gap_delete(line->gap, (uint32_t)col, old_len);
    brd_gap_insert_bytes(doc->pool, line->gap, (uint32_t)col,
                         new_seq, (uint32_t)new_len);
    line = brd_doc_line(doc, row);
    escapes_sub(doc, count_escapes_in(old_seq, old_len));
    escapes_add(doc, count_escapes_in(new_seq, (size_t)new_len));
    brd_doc_touch_content_at(doc, row, (int32_t)col,
                             (int32_t)(col + old_len));
    uint32_t stable = 0;
    bool recount = !cells_known;
    int64_t delta = 0;
    if (cells_known)
        delta = cells_after_edit(doc, row, cells_before, (uint32_t)col,
                                 old_seq, old_len,
                                 (uint32_t)new_len, &stable, &recount);
    cells_apply_edit(doc, row, cells_before, delta, recount,
                     (uint32_t)col, old_len, (uint32_t)new_len, stable);

    brd_history_begin_group(&doc->hist);
    brd_history_push_plan(doc->pool, &doc->hist, ps, 2, &plan);
    brd_history_end_group(&doc->hist);
    DOC_COMMIT_END(doc);

    *new_col = nc;
    *ei = (BrdEditInfo){ .row = row, .col = col, .delta_rows = 0,
                         .delta_cols = new_len - (int)old_len,
                         .range_len_known = true,
                         .range_old_len = old_len,
                         .range_new_len = (uint32_t)new_len };
    return true;
}

bool brd_doc_backspace(BrdDoc *doc, int row, int col, int count,
                       BrdEditInfo *ei, int *new_row, int *new_col)
{
    *ei = (BrdEditInfo){0};
    *new_row = row;
    *new_col = col;

    if (row < 0 || row >= doc->line_count) return false;

    if (col <= 0) {
        if (row <= 0) return false;   /* nothing before the very first line */
        uint64_t pool_need = (uint64_t)brd_doc_line_len(doc, row) + 256u;
        if (!doc_budget_pool(doc, pool_need)) return false;

        /* Merge THIS line into the PREVIOUS one; the join point (and the
         * column the undo-split restores to) is the previous line's
         * length before the merge. */
        int    prev            = row - 1;
        int    join_col        = (int)brd_doc_line_len(doc, prev);
        BrdEol prev_eol_before = (BrdEol)brd_doc_line(doc, prev)->eol;
        BrdLineBytes rb   = brd_doc_line_bytes(doc, row);
        uint32_t added    = rb.ptr
                          ? cells_walk(rb.ptr, rb.len, doc->tab_size) : 0;

        BrdMergePrep mprep;
        uint64_t retry_mark = brd_oom_mark();
        if (!merge_lines_prepare(doc, prev, &mprep)) {
            if (!doc_pool_retry(doc,
                                pool_need + (uint64_t)join_col + 4096u))
                return false;
            if (!merge_lines_prepare(doc, prev, &mprep)) return false;
            brd_oom_recover_since(retry_mark);
        }

        BrdHistPush push = {
            .type = BRD_OP_MERGE, .row = prev, .col = join_col,
            .text = NULL, .text_len = 0,
            .caret_rb = row, .caret_cb = col,   /* caret before: (row, 0) */
            .caret_ra = prev, .caret_ca = join_col,
        };
        BrdHistPlan plan;
        if (!doc_hist_prepare_plan(doc, &push, 1, false, &plan)) {
            merge_lines_abort(&mprep);
            return false;
        }

        DOC_COMMIT_BEGIN(doc);
        merge_lines_commit(doc, &mprep);
        brd_doc_touch_content(doc, prev);
        cells_bump(doc, prev, added);

        brd_history_push_plan(doc->pool, &doc->hist, &push, 1, &plan);
        brd_history_top(&doc->hist)->head_eol = prev_eol_before;
        brd_history_seal(&doc->hist);
        DOC_COMMIT_END(doc);

        *new_row = prev;
        *new_col = join_col;
        *ei = (BrdEditInfo){
            .row = prev, .col = join_col,
            .delta_rows = -1, .split_col = join_col,
        };
        return true;
    }

    if (count < 1) count = 1;
    if (count > col) count = col;

    if (!doc_activate_line(doc, row)) return false;

    uint32_t cells_before = 0;
    bool cells_known = cells_before_edit(doc, row, &cells_before);
    uint32_t del_pos = (uint32_t)(col - count);

    BrdLine *line = brd_doc_line(doc, row);

    uint32_t del_len = 0;
    uint8_t *del_text = brd_gap_extract(line->gap, del_pos, (uint32_t)col, &del_len);
    if (!del_text) return false;   /* heap exhausted: nothing deleted */

    BrdHistPush push = {
        .type = BRD_OP_DELETE_BACK, .row = row, .col = col - count,
        .text = del_text, .text_len = del_len,
        .caret_rb = row, .caret_cb = col,
        .caret_ra = row, .caret_ca = col - count,
    };
    BrdHistPlan plan;
    if (!doc_hist_prepare_plan(doc, &push, 1, false, &plan)) {
        free(del_text);
        return false;
    }

    DOC_COMMIT_BEGIN(doc);
    line = brd_doc_line(doc, row);
    brd_gap_delete(line->gap, del_pos, (uint32_t)count);
    brd_gap_shrink(doc->pool, line->gap);
    line = brd_doc_line(doc, row);
    escapes_sub(doc, count_escapes_in(del_text, del_len));
    brd_doc_touch_content_at(doc, row, (int32_t)del_pos, (int32_t)col);
    uint32_t stable = 0;
    bool recount = !cells_known;
    int64_t delta = 0;
    if (cells_known)
        delta = cells_after_edit(doc, row, cells_before, del_pos,
                                 del_text, del_len, 0, &stable, &recount);
    cells_apply_edit(doc, row, cells_before, delta, recount,
                     del_pos, del_len, 0, stable);

    brd_history_push_plan(doc->pool, &doc->hist, &push, 1, &plan);
    DOC_COMMIT_END(doc);
    free(del_text);

    *new_col = col - count;
    *ei = (BrdEditInfo){ .row = row, .col = col - count, .delta_rows = 0,
                         .delta_cols = -count };
    return true;
}

bool brd_doc_delete_fwd(BrdDoc *doc, int row, int col, int count,
                        BrdEditInfo *ei)
{
    *ei = (BrdEditInfo){0};
    if (row < 0 || row >= doc->line_count) return false;

    uint32_t len = brd_doc_line_len(doc, row);
    if (col >= (int)len) {
        /* End of line: merge the NEXT line into this one, if any.
         * Delete never moves the caret — even across the merge. */
        if (row >= doc->line_count - 1) return false;
        uint64_t pool_need = (uint64_t)brd_doc_line_len(doc, row + 1) + 256u;
        if (!doc_budget_pool(doc, pool_need)) return false;

        BrdEol head_eol_before = (BrdEol)brd_doc_line(doc, row)->eol;
        BrdLineBytes nb = brd_doc_line_bytes(doc, row + 1);
        uint32_t added = nb.ptr
                       ? cells_walk(nb.ptr, nb.len, doc->tab_size) : 0;

        BrdMergePrep mprep;
        uint64_t retry_mark = brd_oom_mark();
        if (!merge_lines_prepare(doc, row, &mprep)) {
            if (!doc_pool_retry(doc, pool_need + (uint64_t)len + 4096u))
                return false;
            if (!merge_lines_prepare(doc, row, &mprep)) return false;
            brd_oom_recover_since(retry_mark);
        }

        BrdHistPush push = {
            .type = BRD_OP_MERGE, .row = row, .col = col,
            .text = NULL, .text_len = 0,
            .caret_rb = row, .caret_cb = col,
            .caret_ra = row, .caret_ca = col,
        };
        BrdHistPlan plan;
        if (!doc_hist_prepare_plan(doc, &push, 1, false, &plan)) {
            merge_lines_abort(&mprep);
            return false;
        }

        DOC_COMMIT_BEGIN(doc);
        merge_lines_commit(doc, &mprep);
        brd_doc_touch_content(doc, row);
        cells_bump(doc, row, added);

        brd_history_push_plan(doc->pool, &doc->hist, &push, 1, &plan);
        brd_history_top(&doc->hist)->head_eol = head_eol_before;
        brd_history_seal(&doc->hist);
        DOC_COMMIT_END(doc);

        *ei = (BrdEditInfo){
            .row = row, .col = col,
            .delta_rows = -1, .split_col = col,
        };
        return true;
    }

    if (count < 1) count = 1;
    if (col + count > (int)len) count = (int)len - col;

    if (!doc_activate_line(doc, row)) return false;

    BrdLine *line = brd_doc_line(doc, row);
    uint32_t cells_before = 0;
    bool cells_known = cells_before_edit(doc, row, &cells_before);

    uint32_t del_len = 0;
    uint8_t *del_text = brd_gap_extract(line->gap, (uint32_t)col,
                                        (uint32_t)(col + count), &del_len);
    if (!del_text) return false;   /* heap exhausted: nothing deleted */

    BrdHistPush push = {
        .type = BRD_OP_DELETE_FWD, .row = row, .col = col,
        .text = del_text, .text_len = del_len,
        .caret_rb = row, .caret_cb = col,
        .caret_ra = row, .caret_ca = col,
    };
    BrdHistPlan plan;
    if (!doc_hist_prepare_plan(doc, &push, 1, false, &plan)) {
        free(del_text);
        return false;
    }

    DOC_COMMIT_BEGIN(doc);
    line = brd_doc_line(doc, row);
    brd_gap_delete(line->gap, (uint32_t)col, (uint32_t)count);
    brd_gap_shrink(doc->pool, line->gap);
    line = brd_doc_line(doc, row);
    escapes_sub(doc, count_escapes_in(del_text, del_len));
    brd_doc_touch_content_at(doc, row, (int32_t)col, (int32_t)(col + count));
    uint32_t stable = 0;
    bool recount = !cells_known;
    int64_t delta = 0;
    if (cells_known)
        delta = cells_after_edit(doc, row, cells_before, (uint32_t)col,
                                 del_text, del_len, 0, &stable, &recount);
    cells_apply_edit(doc, row, cells_before, delta, recount,
                     (uint32_t)col, del_len, 0, stable);

    brd_history_push_plan(doc->pool, &doc->hist, &push, 1, &plan);
    DOC_COMMIT_END(doc);
    free(del_text);

    *ei = (BrdEditInfo){ .row = row, .col = col, .delta_rows = 0,
                         .delta_cols = -count };
    return true;
}

/* ── bulk range delete (one history op; may span rows) ─────────────── */
/*
 * Payload blob: u32 piece count n, then n pieces — line r0's bytes from
 * c0, full bytes of lines r0+1..r1-1, line r1's bytes up to c1 — each
 * piece as u32 byte length + bytes + u8 EOL marker (the terminator that
 * followed that piece's line in the deleted text; the last piece is
 * BRD_EOL_NONE: line r1's terminator was never deleted). Undo replays
 * the pieces as inserts and splits; redo rebuilds the range from the
 * last piece's length. Binary-safe: pieces are length-delimited.
 */

static void put_u32_le(uint8_t **p, uint32_t v)
{
    (*p)[0] = (uint8_t)v;
    (*p)[1] = (uint8_t)(v >> 8);
    (*p)[2] = (uint8_t)(v >> 16);
    (*p)[3] = (uint8_t)(v >> 24);
    *p += 4;
}

/* Walk one piece of a blob; *pos advances past it. */
static bool blob_piece_at(const uint8_t *b, uint32_t len, uint32_t *pos,
                          const uint8_t **out_text, uint32_t *out_text_len,
                          uint8_t *out_eol)
{
    size_t have = (size_t)len - *pos;
    if (have < 4 + 1) return false;
    const uint8_t *p = b + *pos;
    uint32_t tlen = (uint32_t)p[0] | ((uint32_t)p[1] << 8)
                  | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    p += 4;
    if (have < 4 + (size_t)tlen + 1) return false;
    *out_text     = p;
    *out_text_len = tlen;
    *out_eol      = p[tlen];
    *pos = *pos + 4 + tlen + 1;
    return true;
}

static bool blob_build(BrdDoc *doc, int r0, uint32_t c0, int r1, uint32_t c1,
                       uint8_t **out, uint32_t *out_len)
{
    size_t size = 4;
    for (int r = r0; r <= r1; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        uint32_t from = (r == r0) ? c0 : 0;
        uint32_t to   = (r == r1) ? c1 : lb.len;
        size += 5 + (size_t)(to > from ? to - from : 0);
    }
    uint8_t *b = (uint8_t *)brd_malloc(size);
    if (!b) {
        brd_oom_report("malloc", "brd_doc.blob_build", size, NULL);
        return false;
    }

    uint8_t *p = b;
    put_u32_le(&p, (uint32_t)(r1 - r0 + 1));
    for (int r = r0; r <= r1; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        uint32_t from = (r == r0) ? c0 : 0;
        uint32_t to   = (r == r1) ? c1 : lb.len;
        uint32_t plen = to > from ? to - from : 0;
        put_u32_le(&p, plen);
        if (plen) memcpy(p, lb.ptr + from, plen);
        p += plen;
        *p++ = (r < r1) ? (uint8_t)brd_doc_line(doc, r)->eol
                        : (uint8_t)BRD_EOL_NONE;
    }
    *out     = b;
    *out_len = (uint32_t)(p - b);
    return true;
}

/* Content surgery of a range delete: line r0 keeps [0, c0), line r1's
 * tail [c1, end) lands at r0's cut, lines r0+1..r1 vanish; the result
 * takes r1's EOL. No history pushes here (undo/redo replay through
 * this too). */
typedef struct {
    int      r0, r1;
    uint32_t c0, c1;
    uint32_t del_len;
    uint8_t *del_text;
    uint32_t cells_before;
    bool     cells_known;
    uint32_t removed;
    uint8_t *tail;
    uint32_t tail_len;
    uint32_t tail_cells;
    bool     empty;
} BrdRangeDelPrep;

static bool delete_range_prepare(BrdDoc *doc, int r0, uint32_t c0,
                                 int r1, uint32_t c1, BrdRangeDelPrep *prep)
{
    memset(prep, 0, sizeof *prep);
    if (r0 < 0 || r1 < r0 || r1 >= doc->line_count) return false;
    prep->r0 = r0;
    prep->r1 = r1;
    prep->c0 = c0;
    prep->c1 = c1;
    if (r0 == r1 && c1 <= c0) {   /* empty range: no op */
        prep->empty = true;
        return true;
    }
    if (!activate_line(doc, r0)) return false;
    if (!activate_line(doc, r1)) return false;

    if (r0 == r1) {
        BrdLineBytes b = brd_doc_line_bytes(doc, r0);
        if (c0 > b.len || c1 > b.len) return false;
        uint32_t ck_byte, ck_cell;
        if (brd_deriv_known_cell(doc, r0, &ck_byte, &ck_cell) && ck_byte >= c0)
            brd_deriv_forget_cell(doc, r0);

        BrdLine *line = brd_doc_line(doc, r0);
        bool cells_known = !(line->flags & BRD_LF_CELLS_STALE)
                        && line->cells != BRD_CELLS_UNKNOWN;
        prep->cells_known = cells_known;
        prep->cells_before = cells_known ? line->cells : 0;
        uint32_t del_len = c1 - c0;
        if (cells_known) {
            prep->del_text = brd_gap_extract(line->gap, c0, c1, &del_len);
            if (!prep->del_text) return false;
        }
        prep->del_len = del_len;
        prep->removed = count_escapes_in(b.ptr + c0, del_len);
        return true;
    }

    BrdLineBytes b0 = brd_doc_line_bytes(doc, r0);
    if (c0 > b0.len) return false;
    uint32_t removed = count_escapes_in(b0.ptr + c0, b0.len - c0);
    for (int r = r0 + 1; r < r1; r++) {
        BrdLineBytes b = brd_doc_line_bytes(doc, r);
        removed += count_escapes_in(b.ptr, b.len);
    }
    BrdLineBytes r1b = brd_doc_line_bytes(doc, r1);
    if (c1 > r1b.len) return false;
    removed += count_escapes_in(r1b.ptr, c1);
    prep->removed = removed;

    if (c1 < r1b.len) {
        uint32_t tlen = r1b.len - c1;
        prep->tail = (uint8_t *)brd_malloc(tlen);   /* pool-safe copy */
        if (!prep->tail) {
            brd_oom_report("malloc", "brd_doc.delete_range.tail", tlen, NULL);
            return false;
        }
        memcpy(prep->tail, r1b.ptr + c1, tlen);
        prep->tail_len = tlen;
        prep->tail_cells = cells_walk(prep->tail, tlen, doc->tab_size);
    }

    BrdLine *head = brd_doc_line(doc, r0);
    uint32_t ck_byte, ck_cell;
    if (brd_deriv_known_cell(doc, r0, &ck_byte, &ck_cell) && ck_byte >= c0)
        brd_deriv_forget_cell(doc, r0);
    if (prep->tail_len > 0
        && !brd_gap_reserve(doc->pool, head->gap, prep->tail_len)) {
        free(prep->tail);
        prep->tail = NULL;
        return false;
    }
    return true;
}

static void delete_range_abort(BrdRangeDelPrep *prep)
{
    free(prep->tail);
    free(prep->del_text);
    prep->tail = NULL;
    prep->del_text = NULL;
}

/* Capacity is reserved; nothing below can fail. */
static void delete_range_commit(BrdDoc *doc, BrdRangeDelPrep *prep)
{
    int r0 = prep->r0, r1 = prep->r1;
    if (prep->empty) return;

    if (r0 == r1) {
        uint32_t c0 = prep->c0;
        uint32_t del_len = prep->del_len;
        BrdLine *line = brd_doc_line(doc, r0);
        brd_gap_delete(line->gap, c0, del_len);
        brd_gap_shrink(doc->pool, line->gap);
        line = brd_doc_line(doc, r0);
        touch_active_line(line);
        escapes_sub(doc, prep->removed);
        brd_doc_touch_content_at(doc, r0, (int32_t)c0, (int32_t)(c0 + del_len));
        if (prep->cells_known) {
            uint32_t stable = 0;
            bool recount = false;
            int64_t delta = cells_after_edit(doc, r0, prep->cells_before, c0,
                                             prep->del_text, del_len, 0,
                                             &stable, &recount);
            cells_apply_edit(doc, r0, prep->cells_before, delta, recount,
                             c0, del_len, 0, stable);
        } else if ((line->flags & BRD_LF_ACTIVE ? brd_gap_len(line->gap)
                                                : line->text_len)
                   <= MAX_CELLS_EXACT_LIMIT) {
            cells_bump(doc, r0, 0);
        }
        free(prep->del_text);
        prep->del_text = NULL;
        return;
    }

    uint32_t c0 = prep->c0;
    BrdLine *head = brd_doc_line(doc, r0);
    uint32_t hlen = brd_gap_len(head->gap);
    brd_gap_delete(head->gap, c0, hlen - c0);
    head = brd_doc_line(doc, r0);   /* pool may have moved it */
    if (prep->tail) {
        brd_gap_insert_bytes(doc->pool, head->gap, c0,
                             prep->tail, prep->tail_len);
        free(prep->tail);
        prep->tail = NULL;
    }
    head = brd_doc_line(doc, r0);
    brd_gap_shrink(doc->pool, head->gap);
    touch_active_line(head);
    head->eol = (uint8_t)brd_doc_line(doc, r1)->eol;

    for (int r = r0 + 1; r <= r1; r++) {
        BrdLine *m = brd_doc_line(doc, r);
        free_deriv(doc, m);   /* clean lines may carry a rendered cluster map */
        if (m->gap) brd_gap_destroy(doc->pool, &doc->gap_slab, m->gap);
    }
    BrdLine *lines = brd_doc_line(doc, 0);
    memmove(lines + r0 + 1, lines + r1 + 1,
            (size_t)(doc->line_count - r1 - 1) * sizeof(BrdLine));
    doc->line_count -= (r1 - r0);
    doc_lines_shrink(doc, doc->line_count);
    max_cells_rows_shift(doc, r0 + 1, -(r1 - r0));

    brd_doc_touch_content(doc, r0);
    escapes_sub(doc, prep->removed);
    cells_bump(doc, r0, prep->tail_cells);
}

bool delete_range_content(BrdDoc *doc, int r0, uint32_t c0,
                          int r1, uint32_t c1)
{
    BrdRangeDelPrep prep;
    if (!delete_range_prepare(doc, r0, c0, r1, c1, &prep)) return false;
    delete_range_commit(doc, &prep);
    return true;
}

/* Bulk application of an insert blob (the piece format blob_build
 * produces) at (row, col): piece 0 lands in the target line, pieces
 * 1..n-1 become new lines with their own small gap blocks, and the
 * original tail moves into the last new line — ONE tail-sized pool
 * block instead of one per piece. The former split-per-piece replay
 * copied the full remaining tail for every line of the clip (a 26 KB
 * paste into a 2.35 MB line demanded ~1.2 GB of pool). */
typedef struct {
    const uint8_t *text;
    uint32_t       len;
    uint8_t        eol;
} BrdPiece;

typedef struct {
    BrdPiece *pieces;
    uint32_t  n;
    int       row;
    uint32_t  col;
    uint32_t  lilen;
    BrdEol    orig_eol;
    uint8_t  *tail;
    uint32_t  tail_len;
    uint32_t  tail_cells;
    BrdGap  **gaps;
    uint32_t  added;
    int       old_count;
    int       out_rows;
    int       out_end_col;
} BrdRangeInsPrep;

static void insert_range_abort(BrdDoc *doc, BrdRangeInsPrep *prep)
{
    if (prep->gaps) {
        for (uint32_t i = 0; i + 1 < prep->n; i++)
            if (prep->gaps[i])
                brd_gap_destroy(doc->pool, &doc->gap_slab, prep->gaps[i]);
        free(prep->gaps);
    }
    free(prep->tail);
    free(prep->pieces);
    memset(prep, 0, sizeof *prep);
}

static bool insert_range_prepare(BrdDoc *doc, int row, uint32_t col,
                                 const uint8_t *b, uint32_t len,
                                 BrdRangeInsPrep *prep)
{
    memset(prep, 0, sizeof *prep);
    if (row < 0 || row >= doc->line_count) return false;
    if (len < 4) return false;
    uint32_t n = (uint32_t)b[0] | ((uint32_t)b[1] << 8)
               | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    if (n == 0 || n > len - 4) return false;
    prep->n = n;

    prep->pieces = (BrdPiece *)brd_malloc((size_t)n * sizeof *prep->pieces);
    if (!prep->pieces) {
        brd_oom_report("malloc", "brd_doc.insert_range.pieces",
                       (size_t)n * sizeof *prep->pieces, NULL);
        return false;
    }
    uint32_t pos = 4;
    for (uint32_t i = 0; i < n; i++) {
        if (!blob_piece_at(b, len, &pos, &prep->pieces[i].text,
                           &prep->pieces[i].len, &prep->pieces[i].eol))
            goto fail;
#if FLO_DEBUG_MODE > 0
        text_verify(prep->pieces[i].text, prep->pieces[i].len, "range insert");
#endif
        if (i + 1 < n && (BrdEol)prep->pieces[i].eol == BRD_EOL_NONE)
            goto fail;
    }

    if (!activate_line(doc, row)) goto fail;
    BrdGap *row_gap = brd_doc_line(doc, row)->gap;
    if (!row_gap) goto fail;
    prep->row      = row;
    prep->col      = col;
    prep->lilen    = brd_gap_len(row_gap);
    if (col > prep->lilen) goto fail;
    prep->orig_eol = (BrdEol)brd_doc_line(doc, row)->eol;

    uint32_t ck_byte, ck_cell;
    if (brd_deriv_known_cell(doc, row, &ck_byte, &ck_cell) && ck_byte >= col)
        brd_deriv_forget_cell(doc, row);

    for (uint32_t i = 0; i < n; i++)
        prep->added += count_escapes_in(prep->pieces[i].text,
                                        prep->pieces[i].len);
    prep->out_rows    = (int)n - 1;
    prep->out_end_col = (n == 1) ? (int)(col + prep->pieces[0].len)
                                 : (int)prep->pieces[n - 1].len;

    if (n > 1) {
        prep->tail = brd_gap_extract(row_gap, col, prep->lilen,
                                     &prep->tail_len);
        if (!prep->tail) goto fail;
        prep->tail_cells = cells_walk(prep->tail, prep->tail_len,
                                      doc->tab_size);

        prep->gaps = (BrdGap **)brd_calloc(n - 1, sizeof *prep->gaps);
        if (!prep->gaps) {
            brd_oom_report("malloc", "brd_doc.insert_range.gaps",
                           (size_t)(n - 1) * sizeof *prep->gaps, NULL);
            goto fail;
        }
        for (uint32_t i = 1; i < n; i++) {
            prep->gaps[i - 1] = brd_gap_create(
                doc->pool, &doc->gap_slab,
                prep->pieces[i].len ? prep->pieces[i].text : NULL,
                prep->pieces[i].len);
            if (!prep->gaps[i - 1]) goto fail;
        }
        if (prep->tail_len > 0) {
            if (!brd_gap_reserve(doc->pool, prep->gaps[n - 2],
                                 prep->tail_len))
                goto fail;
            brd_gap_insert_bytes(doc->pool, prep->gaps[n - 2],
                                 prep->pieces[n - 1].len,
                                 prep->tail, prep->tail_len);
        }

        prep->old_count = doc->line_count;
        if (!lines_reserve(doc, prep->old_count + (int)n - 1)) goto fail;
    }

    if (prep->pieces[0].len
        && !brd_gap_reserve(doc->pool, row_gap, prep->pieces[0].len))
        goto fail;
    return true;

fail:
    insert_range_abort(doc, prep);
    return false;
}

/* Capacity is reserved; nothing below can fail. */
static void insert_range_commit(BrdDoc *doc, BrdRangeInsPrep *prep)
{
    int row = prep->row;
    uint32_t col = prep->col;
    uint32_t n = prep->n;
    BrdGap *row_gap = brd_doc_line(doc, row)->gap;

    if (n > 1) {
        brd_gap_delete(row_gap, col, prep->lilen - col);
        if (prep->pieces[0].len)
            brd_gap_insert_bytes(doc->pool, row_gap, col,
                                 prep->pieces[0].text, prep->pieces[0].len);
        /* Shrink only after the insert: an earlier shrink would cut the
         * capacity reserved for pieces[0]. */
        brd_gap_shrink(doc->pool, row_gap);

        int old_count = prep->old_count;
        BrdLine *lines = brd_doc_line(doc, 0);
        memmove(lines + row + (int)n, lines + row + 1,
                (size_t)(old_count - row - 1) * sizeof(BrdLine));
        memset(lines + row + 1, 0, (size_t)(n - 1) * sizeof(BrdLine));
        for (uint32_t i = 1; i < n; i++) {
            lines[row + (int)i] = (BrdLine){
                .gap   = prep->gaps[i - 1],
                .eol   = (i + 1 < n) ? prep->pieces[i].eol
                                     : (uint8_t)prep->orig_eol,
                .flags = BRD_LF_ACTIVE | BRD_LF_CELLS_STALE
                       | BRD_LF_DERIV_STALE,
                .cells = BRD_CELLS_UNKNOWN,
            };
        }
        doc->line_count = old_count + (int)n - 1;
        max_cells_rows_shift(doc, row + 1, (int)n - 1);
    } else if (prep->pieces[0].len) {
        brd_gap_insert_bytes(doc->pool, row_gap, col,
                             prep->pieces[0].text, prep->pieces[0].len);
    }

    BrdLine *line = brd_doc_line(doc, row);   /* re-read: pool may move */
    touch_active_line(line);
    if (n > 1) line->eol = prep->pieces[0].eol;
    escapes_add(doc, prep->added);
    brd_doc_touch_content_at(doc, row, (int32_t)col, (int32_t)col);
    cells_bump(doc, row,
               cells_walk(prep->pieces[0].text, prep->pieces[0].len,
                          doc->tab_size));
    for (uint32_t i = 1; i < n; i++)
        cells_bump(doc, row + (int)i,
                   cells_walk(prep->pieces[i].text, prep->pieces[i].len,
                              doc->tab_size)
                       + (i + 1 == n ? prep->tail_cells : 0));

    free(prep->gaps);
    free(prep->tail);
    free(prep->pieces);
    prep->gaps = NULL;
    prep->tail = NULL;
    prep->pieces = NULL;
}

bool insert_range_content(BrdDoc *doc, int row, uint32_t col,
                          const uint8_t *b, uint32_t len,
                          int *out_rows, int *out_end_col)
{
    *out_rows = 0;
    BrdRangeInsPrep prep;
    if (!insert_range_prepare(doc, row, col, b, len, &prep)) return false;
    insert_range_commit(doc, &prep);
    *out_rows    = prep.out_rows;
    *out_end_col = prep.out_end_col;
    return true;
}

/* Redo support: piece count and byte length of the last piece. */
bool blob_last_piece(const uint8_t *b, uint32_t len,
                            uint32_t *out_n, uint32_t *out_last_len)
{
    if (len < 4) return false;
    uint32_t n = (uint32_t)b[0] | ((uint32_t)b[1] << 8)
               | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    if (n == 0 || n > len - 4) return false;
    uint32_t pos = 4, plen = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *text;
        uint8_t eol;
        if (!blob_piece_at(b, len, &pos, &text, &plen, &eol)) return false;
    }
    *out_n        = n;
    *out_last_len = plen;
    return true;
}

bool brd_doc_delete_range(BrdDoc *doc, int r0, int c0, int r1, int c1,
                          BrdEditInfo *ei)
{
    *ei = (BrdEditInfo){0};
    if (r0 < 0 || r1 < r0 || r1 >= doc->line_count) return false;
    if (r0 == r1 && c1 <= c0) return true;   /* empty range: no op */

    BrdLineBytes r0b = brd_doc_line_bytes(doc, r0);
    if ((uint32_t)c0 > r0b.len) return false;
    BrdLineBytes r1b = brd_doc_line_bytes(doc, r1);
    if ((uint32_t)c1 > r1b.len) return false;

    uint8_t *blob = NULL;
    uint32_t blen = 0;
    if (!blob_build(doc, r0, c0, r1, c1, &blob, &blen)) return false;
    uint64_t pool_need = (uint64_t)blen + 256u;
    if (!doc_budget_pool(doc, pool_need)) {
        free(blob);
        return false;
    }

    BrdRangeDelPrep prep;
    uint64_t retry_mark = brd_oom_mark();
    if (!delete_range_prepare(doc, r0, (uint32_t)c0, r1, (uint32_t)c1,
                              &prep)) {
        if (!doc_pool_retry(doc, pool_need + r0b.len + r1b.len + 4096u)
            || !delete_range_prepare(doc, r0, (uint32_t)c0, r1,
                                     (uint32_t)c1, &prep)) {
            free(blob);
            return false;
        }
        brd_oom_recover_since(retry_mark);
    }

    BrdHistPush push = {
        .type = BRD_OP_DELETE_RANGE, .row = r0, .col = c0,
        .text = blob, .text_len = blen,
        .caret_rb = r0, .caret_cb = c0,
        .caret_ra = r0, .caret_ca = c0,
    };
    BrdHistPlan plan;
    if (!doc_hist_prepare_plan(doc, &push, 1, false, &plan)) {
        delete_range_abort(&prep);
        free(blob);
        return false;
    }

    DOC_COMMIT_BEGIN(doc);
    delete_range_commit(doc, &prep);
    brd_history_push_plan(doc->pool, &doc->hist, &push, 1, &plan);
    brd_history_seal(&doc->hist);
    DOC_COMMIT_END(doc);
    free(blob);

    *ei = (BrdEditInfo){ .row = r0, .col = c0,
                         .delta_rows = -(r1 - r0),
                         .delta_cols = -(int)(c1 - c0) };
    return true;
}

/* Text growth of inserting a piece blob at `row`: the piece bytes plus
 * the EOLs of the new lines. The displaced tail and the last line's EOL
 * stay, so they cancel out of the delta. */
static bool blob_result_extra(BrdDoc *doc, int row, const uint8_t *b,
                              uint32_t len, uint64_t *out_extra)
{
    *out_extra = 0;
    if (row < 0 || row >= doc->line_count) return false;
    if (len < 4) return false;
    uint32_t n = (uint32_t)b[0] | ((uint32_t)b[1] << 8)
               | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    if (n == 0 || n > len - 4) return false;

    uint32_t pos = 4;
    uint64_t extra = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *text;
        uint32_t tlen;
        uint8_t eol;
        if (!blob_piece_at(b, len, &pos, &text, &tlen, &eol)) return false;
        extra += tlen;
        if (i + 1 < n) {
            if ((BrdEol)eol == BRD_EOL_NONE) return false;
            extra += eol_units((BrdEol)eol);
        }
    }
    *out_extra = extra;
    return true;
}

/* Bulk insert of a pre-built blob (the piece format blob_build
 * produces) at (row, col) as ONE history entry. The fast path behind
 * cmd_paste: one tail copy instead of a split per clip line. */
bool brd_doc_insert_block(BrdDoc *doc, int row, uint32_t col,
                          const uint8_t *blob, uint32_t blob_len,
                          BrdEditInfo *ei, int *new_row, int *new_col)
{
    *ei = (BrdEditInfo){0};
#if FLO_DEBUG_MODE > 0
    verify_insert_source(doc, blob, blob_len,
                         "brd_doc.insert_block.pool_src");
#endif
    uint64_t extra = 0;
    if (!blob_result_extra(doc, row, blob, blob_len, &extra)) return false;
    if (!doc_budget_exact(doc, brd_doc_text_bytes(doc) + extra)) return false;
    uint64_t pool_need = extra + (uint64_t)blob_len + 256u;
    if (!doc_budget_pool(doc, pool_need)) return false;

    BrdRangeInsPrep prep;
    uint64_t retry_mark = brd_oom_mark();
    if (!insert_range_prepare(doc, row, col, blob, blob_len, &prep)) {
        if (!doc_pool_retry(doc, pool_need + 4096u)
            || !insert_range_prepare(doc, row, col, blob, blob_len, &prep))
            return false;
        brd_oom_recover_since(retry_mark);
    }
    int rows = prep.out_rows;
    int end_col = prep.out_end_col;

    BrdHistPush push = {
        .type = BRD_OP_INSERT_RANGE, .row = row, .col = (int)col,
        .text = blob, .text_len = blob_len,
        .caret_rb = row, .caret_cb = (int)col,
        .caret_ra = row + rows, .caret_ca = end_col,
    };
    BrdHistPlan plan;
    if (!doc_hist_prepare_plan(doc, &push, 1, false, &plan)) {
        insert_range_abort(doc, &prep);
        return false;
    }

    DOC_COMMIT_BEGIN(doc);
    insert_range_commit(doc, &prep);
    brd_history_push_plan(doc->pool, &doc->hist, &push, 1, &plan);
    brd_history_seal(&doc->hist);
    DOC_COMMIT_END(doc);

    if (blob_len >= 4096u)
        brd_lex_doc_cap_check(doc);

    *ei = (BrdEditInfo){ .row = row, .col = (int)col,
                         .delta_rows = rows,
                         .delta_cols = end_col - (int)col };
    if (new_row) *new_row = row + rows;
    if (new_col) *new_col = end_col;
    return true;
}

/* Indent/outdent over a row range as ONE history op. The final line
 * contents are built in fresh gap blocks before the first mutation, so a
 * failed allocation leaves the document untouched. Rows whose delta is 0
 * stay clean (outdent of a non-indented line). */
bool brd_doc_indent_range(BrdDoc *doc, int r0, int r1, bool outdent,
                          int caret_row, int caret_col,
                          int8_t *deltas, BrdEditInfo *ei)
{
    if (!doc || !deltas || !ei) return false;
    *ei = (BrdEditInfo){0};
    if (r0 < 0) r0 = 0;
    if (r1 >= doc->line_count) r1 = doc->line_count - 1;
    if (r0 > r1) return false;

    int n = r1 - r0 + 1;
    uint8_t prefix[BRD_INDENT_TAB_SIZE_MAX];
    uint32_t prefix_len = 1;
    if (brd_doc_indent_spaces(doc, r0)) {
        prefix_len = doc->tab_size > 0 ? (uint32_t)doc->tab_size : 1;
        if (prefix_len > sizeof prefix) prefix_len = (uint32_t)sizeof prefix;
        memset(prefix, ' ', prefix_len);
    } else {
        prefix[0] = 0x09;
    }

    if (!outdent) {
        uint64_t extra = (uint64_t)n * prefix_len;
        if (!doc_budget_exact(doc, brd_doc_text_bytes(doc) + extra))
            return false;
    }
    uint64_t pool_need = (uint64_t)n * 256u
                       + (outdent ? 0 : (uint64_t)n * prefix_len);
    if (!doc_budget_pool(doc, pool_need)) return false;

    BrdGap **gaps = (BrdGap **)brd_calloc((size_t)n, sizeof(*gaps));
    if (!gaps) {
        brd_oom_report("calloc", "brd_doc.indent.gaps",
                       (size_t)n * sizeof(*gaps), NULL);
        return false;
    }

    uint8_t *removed = NULL;
    uint8_t *payload = NULL;
    uint32_t payload_len = 0;

    if (outdent) {
        removed = (uint8_t *)brd_calloc((size_t)n, 1);
        if (!removed) {
            brd_oom_report("calloc", "brd_doc.indent.removed", (size_t)n, NULL);
            free(gaps);
            return false;
        }
        uint32_t total = 0;
        for (int i = 0; i < n; i++) {
            BrdLineBytes lb = brd_doc_line_bytes(doc, r0 + i);
            uint32_t cnt = 0;
            if (lb.len > 0) {
                if (lb.ptr[0] == 0x09) {
                    cnt = 1;
                } else {
                    while (cnt < lb.len && cnt < (uint32_t)doc->tab_size
                           && lb.ptr[cnt] == 0x20)
                        cnt++;
                }
            }
            removed[i] = (uint8_t)cnt;
            total += cnt;
        }
        if (total == 0) {
            free(removed);
            free(gaps);
            return false;
        }

        payload_len = (uint32_t)(2 * n) + total;
        payload = (uint8_t *)brd_malloc(payload_len);
        if (!payload) {
            brd_oom_report("malloc", "brd_doc.indent.payload", payload_len, NULL);
            free(removed);
            free(gaps);
            return false;
        }
        uint32_t pos = (uint32_t)(2 * n);
        for (int i = 0; i < n; i++) {
            uint8_t cnt = removed[i];
            payload[i] = cnt;
            payload[(uint32_t)n + i] = (uint8_t)(int8_t)(-(int)cnt);
            if (cnt) {
                BrdLineBytes lb = brd_doc_line_bytes(doc, r0 + i);
                memcpy(payload + pos, lb.ptr, cnt);
                pos += cnt;
            }
        }
    }

    uint64_t retry_need = pool_need + 4096u;
    for (int i = 0; i < n; i++)
        retry_need += (uint64_t)brd_doc_line_len(doc, r0 + i) + prefix_len;

    uint64_t retry_mark = brd_oom_mark();
    bool ok = true;
retry_gaps:
    ok = true;
    for (int i = 0; i < n && ok; i++) {
        int r = r0 + i;
        uint32_t skip = outdent ? removed[i] : 0;
        if (outdent && skip == 0) {
            deltas[i] = 0;
            continue;
        }
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        const uint8_t *src = lb.ptr ? lb.ptr + skip : NULL;
        uint32_t src_len = lb.len - skip;
        uint8_t *tmp = NULL;

        /* An active line's bytes may live in the pool; brd_gap_create_parts
         * allocates there and can move them. Clean lines point into the
         * file's malloc'd raw buffer and need no copy. */
        if ((brd_doc_line(doc, r)->flags & BRD_LF_ACTIVE) && src_len) {
            tmp = (uint8_t *)brd_malloc(src_len);
            if (!tmp) {
                brd_oom_report("malloc", "brd_doc.indent.src", src_len, NULL);
                ok = false;
                break;
            }
            memcpy(tmp, src, src_len);
            src = tmp;
        }

        if (outdent) {
            deltas[i] = (int8_t)-(int)skip;
            gaps[i] = brd_gap_create_parts(doc->pool, &doc->gap_slab, NULL, 0,
                                           src, src_len);
        } else {
            deltas[i] = (int8_t)prefix_len;
            gaps[i] = brd_gap_create_parts(doc->pool, &doc->gap_slab, prefix, prefix_len,
                                           src, src_len);
        }
        free(tmp);
        if (!gaps[i]) ok = false;
    }

    if (!ok) {
        for (int i = 0; i < n; i++) {
            if (gaps[i]) brd_gap_destroy(doc->pool, &doc->gap_slab, gaps[i]);
            gaps[i] = NULL;
        }
        if (doc_pool_retry(doc, retry_need)) goto retry_gaps;
        free(gaps);
        free(removed);
        free(payload);
        return false;
    }
    brd_oom_recover_since(retry_mark);

    /* The post-edit caret is known from deltas; compute it before the
     * commit so the history plan can carry it. */
    int cr = caret_row, cc = caret_col;
    if (cr >= r0 && cr <= r1) {
        cc += deltas[cr - r0];
        int new_len = (int)brd_doc_line_len(doc, cr) + deltas[cr - r0];
        if (cc < 0) cc = 0;
        if (cc > new_len) cc = new_len;
    }

    BrdHistPush push = {
        .type = BRD_OP_PREFIX_RANGE, .row = r0, .col = 0,
        .text = outdent ? payload : prefix,
        .text_len = outdent ? payload_len : prefix_len,
        .caret_rb = caret_row, .caret_cb = caret_col,
        .caret_ra = cr, .caret_ca = cc,
    };
    BrdHistPlan plan;
    if (!doc_hist_prepare_plan(doc, &push, 1, false, &plan)) {
        for (int i = 0; i < n; i++)
            if (gaps[i]) brd_gap_destroy(doc->pool, &doc->gap_slab, gaps[i]);
        free(gaps);
        free(removed);
        free(payload);
        return false;
    }

    DOC_COMMIT_BEGIN(doc);
    for (int i = 0; i < n; i++) {
        if (!gaps[i]) continue;
        int r = r0 + i;
        BrdLine *line = brd_doc_line(doc, r);
        if (line->flags & BRD_LF_ACTIVE)
            brd_gap_destroy(doc->pool, &doc->gap_slab, line->gap);
        line = brd_doc_line(doc, r);
        line->gap = gaps[i];
        line->flags |= BRD_LF_ACTIVE | BRD_LF_CELLS_STALE | BRD_LF_DERIV_STALE;
        line->cells = BRD_CELLS_UNKNOWN;
        brd_deriv_forget_cell(doc, r);
    }

    brd_doc_touch_content_range(doc, r0, r1);
    for (int i = 0; i < n; i++) {
        if (deltas[i] == 0) continue;
        cells_bump(doc, r0 + i,
                   outdent ? 0u : (uint32_t)doc->tab_size);
    }

    *ei = brd_ei_prefix(r0, n - 1, outdent ? 0 : (int)prefix_len,
                        deltas);

    brd_history_push_plan(doc->pool, &doc->hist, &push, 1, &plan);
    {
        BrdUndoOp *op = brd_history_top(&doc->hist);
        op->row1          = r1;
        op->prefix_insert = !outdent;
        op->prefix_len    = outdent ? 0 : (uint8_t)prefix_len;
    }
    brd_history_seal(&doc->hist);
    DOC_COMMIT_END(doc);
    free(gaps);
    free(removed);
    free(payload);
    return true;
}

bool brd_doc_enter(BrdDoc *doc, int row, int col,
                   BrdEditInfo *ei, int *new_row, int *new_col)
{
    *ei = (BrdEditInfo){0};
    *new_row = row;
    *new_col = col;

    if (row < 0 || row >= doc->line_count) return false;
    uint32_t line_len = brd_doc_line_len(doc, row);
    uint32_t tail = (uint32_t)col < line_len ? line_len - (uint32_t)col : 0;
    uint64_t pool_need = (uint64_t)tail + 256u;
    if (!doc_budget_pool(doc, pool_need)) return false;

    BrdSplitPrep sprep;
    uint64_t retry_mark = brd_oom_mark();
    if (!split_line_prepare(doc, row, col, doc->paste_eol, &sprep)) {
        if (!doc_pool_retry(doc, pool_need + (uint64_t)line_len + 4096u))
            return false;
        if (!split_line_prepare(doc, row, col, doc->paste_eol, &sprep))
            return false;
        brd_oom_recover_since(retry_mark);
    }

    /* text_len == 0 → the push always starts a new entry (coalescing
     * requires text_len > 0), so Enter never merges with surrounding
     * inserts. Sealing anyway documents the boundary. */
    BrdHistPush push = {
        .type = BRD_OP_ENTER, .row = row, .col = col,
        .text = NULL, .text_len = 0,
        .caret_rb = row, .caret_cb = col,
        .caret_ra = row + 1, .caret_ca = 0,
    };
    BrdHistPlan plan;
    if (!doc_hist_prepare_plan(doc, &push, 1, false, &plan)) {
        split_line_abort(doc, &sprep);
        return false;
    }

    DOC_COMMIT_BEGIN(doc);
    split_line_commit(doc, &sprep);
    brd_doc_touch_content(doc, row);
    cells_bump(doc, row, 0);
    cells_bump(doc, row + 1, 0);

    brd_history_push_plan(doc->pool, &doc->hist, &push, 1, &plan);
    brd_history_top(&doc->hist)->head_eol = doc->paste_eol;
    brd_history_seal(&doc->hist);
    DOC_COMMIT_END(doc);

    *ei = (BrdEditInfo){
        .row = row, .col = col,
        .delta_rows = +1, .delta_cols = 0,
        .split_col  = col,
    };
    *new_row = row + 1;
    *new_col = 0;
    return true;
}

/* ── text extraction ───────────────────────────────────────────────── */

uint64_t brd_doc_text_bytes(BrdDoc *doc)
{
    if (!doc) return 0;
    if (doc->text_bytes_version != doc->content_version) {
        uint64_t sum = 0;
        for (int r = 0; r < doc->line_count; r++) {
            sum += brd_doc_line_len(doc, r);
            sum += eol_units((BrdEol)brd_doc_line(doc, r)->eol);
        }
        doc->text_bytes = sum;
        doc->text_bytes_version = doc->content_version;
    }
    return doc->text_bytes;
}

uint8_t *brd_doc_get_text_range(BrdDoc *doc,
                                int r0, int c0, int r1, int c1,
                                uint32_t *out_len)
{
    if (!out_len) return NULL;
    *out_len = 0;
    if (!doc || r0 < 0 || r0 > r1 || r1 >= doc->line_count) return NULL;
    if (r0 == r1 && c0 >= c1) return NULL;

    size_t total = 0;
    for (int r = r0; r <= r1; r++) {
        uint32_t len = brd_doc_line_len(doc, r);
        int from = (r == r0) ? c0 : 0;
        int to   = (r == r1) ? c1 : (int)len;
        if (from < 0) from = 0;
        if (to > (int)len) to = (int)len;
        if (to > from) total += (size_t)(to - from);
        if (r < r1) total += eol_units((BrdEol)brd_doc_line(doc, r)->eol);
    }
    if (total > UINT32_MAX) return NULL;

    uint8_t *buf = (uint8_t *)brd_malloc(total ? total : 1);
    if (!buf) {
        brd_oom_report("malloc", "brd_doc.get_text_range", total ? total : 1, NULL);
        return NULL;
    }

    size_t pos = 0;
    for (int r = r0; r <= r1; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        int from = (r == r0) ? c0 : 0;
        int to   = (r == r1) ? c1 : (int)lb.len;
        if (from < 0) from = 0;
        if (to > (int)lb.len) to = (int)lb.len;
        if (lb.ptr && to > from) {
            memcpy(buf + pos, lb.ptr + from, (size_t)(to - from));
            pos += (size_t)(to - from);
        }
        if (r < r1) {
            BrdEol e = (BrdEol)brd_doc_line(doc, r)->eol;
            if (e == BRD_EOL_CR || e == BRD_EOL_CRLF) buf[pos++] = '\r';
            if (e == BRD_EOL_LF || e == BRD_EOL_CRLF) buf[pos++] = '\n';
        }
    }
    *out_len = (uint32_t)pos;
    return buf;
}
