#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "brd_alloc.h"
#include "brd_oom.h"
#include "brd_doc.h"
#include "brd_grid.h"
#include "brd_cluster.h"
#include "brd_series.h"
#include "brd_view.h"

/* ── escape counter ────────────────────────────────────────────────── */

/* Escape codepoints U+DC00..U+DCFF are exactly ED B0..B3 80..BF in the
 * internal bytes; real surrogates never reach the internal form. */
static uint32_t count_escapes_in(const uint8_t *p, size_t len)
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

static void escapes_add(BrdDoc *doc, uint32_t n)
{
    doc->escape_count += n;
}

static void escapes_sub(BrdDoc *doc, uint32_t n)
{
    if (n > doc->escape_count) n = doc->escape_count;
    doc->escape_count -= n;
}

#if FLO_DEBUG_MODE > 0
static void text_verify(const uint8_t *p, size_t len, const char *where)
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
static void lines_resize(BrdDoc *doc, int rows)
{
    size_t need = (size_t)rows * sizeof(BrdLine);
    size_t hr   = (rows / 8 >= 64 ? (size_t)(rows / 8) : 64u) * sizeof(BrdLine);
    flo_realloc(doc->pool, *doc->lines_handle, need, need + hr);
}

/* ── activate_line: make a clean line editable ─────────────────────── */

static bool activate_line(BrdDoc *doc, int row)
{
    BrdLine *line = brd_doc_line(doc, row);
    if (line->flags & BRD_LF_ACTIVE) return true;

    /* raw spans are internal bytes already (the load decoded the file);
     * activation is a plain copy into a gap */
    BrdGap *gap = brd_gap_create(doc->pool,
                                 line->raw_len
                                     ? doc->file->raw_buf + line->raw_off
                                     : NULL,
                                 line->raw_len);
    if (!gap) return false;
    line = brd_doc_line(doc, row);   /* create allocates: array may move */
    line->gap = gap;

    /* the copy leaves the content unchanged: a known cell count stays
     * valid, and the map window is merely rebuilt lazily */
    line->flags |= BRD_LF_ACTIVE | BRD_LF_DERIV_STALE;
    return true;
}

static void touch_active_line(BrdLine *line)
{
    line->flags |= BRD_LF_CELLS_STALE | BRD_LF_DERIV_STALE;
    line->cells  = BRD_CELLS_UNKNOWN;
}

static void free_deriv(BrdLine *line)
{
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

static uint32_t cells_walk(const uint8_t *text, uint32_t len)
{
    uint32_t off = 0, cell = 0;
    BrdCluster c;
    while (off < len
           && brd_cluster_next(text, len, off, BRD_TAB_SIZE, cell, &c)) {
        off  += c.byte_len;
        cell += c.cells;
    }
    return cell;
}

static void cells_bump(BrdDoc *doc, int row, uint32_t added_cells)
{
    BrdLine *line = brd_doc_line(doc, row);
    bool is_argmax = doc->max_cells_row == row && doc->max_cells > 0;
    uint32_t len = (line->flags & BRD_LF_ACTIVE)
        ? brd_gap_len(line->gap) : line->raw_len;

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
static uint32_t cells_from(const uint8_t *text, uint32_t len, uint32_t start)
{
    uint32_t off = 0, cell = start;
    BrdCluster c;
    while (off < len
           && brd_cluster_next(text, len, off, BRD_TAB_SIZE, cell, &c)) {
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
static int64_t cells_after_edit(BrdDoc *doc, int row, uint32_t cells_before,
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
        if (big && !brd_grid_cell_of_col_bounded(doc, row, edit_byte,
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
        ? cells_from(new_text, new_len, edit_cell) : 0;
    uint32_t old_cells = (old_text && old_len)
        ? cells_from(old_text, old_len, edit_cell) : 0;

    int64_t  shift = (int64_t)new_cells - (int64_t)old_cells;
    uint32_t off   = edit_byte + new_len;
    uint32_t cell  = edit_cell + new_cells;

    if (off < lb.len && shift % BRD_TAB_SIZE != 0
        && !memchr(lb.ptr + off, 0x09, lb.len - off)) {
        *out_stable_byte = off;   /* no tab downstream: widths are fixed */
        return shift;
    }

    /* a tab downstream needs the running shift's absolute cell; with no
     * downstream bytes the resolved cell is unused */
    if (off < lb.len && shift % BRD_TAB_SIZE != 0
        && !new_has_tab && !old_has_tab)
        cell = brd_grid_cell_of_col(doc, row, edit_byte) + new_cells;

    while (off < lb.len && shift % BRD_TAB_SIZE != 0) {
        BrdCluster c;
        if (!brd_cluster_next(lb.ptr, lb.len, off, BRD_TAB_SIZE, cell, &c))
            break;
        if (c.kind == BRD_CLUSTER_TAB) {
            uint32_t old_start = (uint32_t)((int64_t)cell - shift);
            uint32_t old_w = (uint32_t)BRD_TAB_SIZE
                           - old_start % (uint32_t)BRD_TAB_SIZE;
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

/* Apply a cells_after_edit result to the row. An unresolved mega-line
 * edit (see cells_after_edit) drops the row-local checkpoint and leaves
 * the scalar stale: cells_bump arms the background pass instead of
 * walking the line here. */
static void cells_apply_edit(BrdDoc *doc, int row, uint32_t cells_before,
                             int64_t delta, bool unresolved,
                             uint32_t edit_byte, uint32_t old_len,
                             uint32_t new_len, uint32_t stable)
{
    BrdLine *line = brd_doc_line(doc, row);
    if (unresolved) {
        brd_grid_forget_cell(doc, row);
        touch_active_line(line);
        cells_bump(doc, row, 0);
        return;
    }
    uint32_t new_cells = (uint32_t)((int64_t)cells_before + delta);
    brd_grid_note_edit(doc, row, edit_byte, old_len, new_len, delta, stable);
    brd_cells_publish(doc, row, new_cells);
}

void brd_doc_max_cells_scan_begin(BrdDoc *doc)
{
    if (doc->max_scan_active) return;
    doc->max_scan_active  = true;
    doc->max_scan_row     = 0;
    doc->max_scan_max     = 0;
    doc->max_scan_arg     = -1;
    doc->max_scan_version = doc->content_version;
}

bool brd_doc_max_cells_scan_step(BrdDoc *doc, uint32_t rows_cap, bool *done)
{
    if (done) *done = false;
    if (!doc->max_scan_active) {
        if (done) *done = true;
        return true;
    }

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
     * unless the pass covered one exact content_version. */
    bool clean_pass = doc->content_version == doc->max_scan_version;
    if (doc->max_scan_max >= doc->max_cells || clean_pass) {
        doc->max_cells     = doc->max_scan_max;
        doc->max_cells_row = doc->max_scan_arg;
    }
    doc->max_scan_active = false;
    if (done) *done = true;
    return true;
}

/* ── structural helpers: split / merge lines (Enter and its undo) ──── */

/* Split line `row` at byte offset `col`. Line `row` keeps [0,col) and is
 * re-terminated with `new_head_eol`; a NEW line is inserted at `row+1`
 * holding [col,end) plus the ORIGINAL terminator of `row`.
 * line_count += 1. Activates `row` if it was clean. */
static bool split_line_at(BrdDoc *doc, int row, int col, BrdEol new_head_eol)
{
    if (!activate_line(doc, row)) return false;

    BrdLine *line = brd_doc_line(doc, row);
    uint32_t len  = brd_gap_len(line->gap);
    uint32_t at   = (col < 0) ? 0 : (uint32_t)col;
    if (at > len) at = len;

    uint32_t ck_byte, ck_cell;
    if (brd_grid_known_cell(doc, row, &ck_byte, &ck_cell) && ck_byte >= at)
        brd_grid_forget_cell(doc, row);

    uint32_t tail_len = 0;
    uint8_t *tail = brd_gap_extract(line->gap, at, len, &tail_len);
    if (!tail) return false;   /* heap exhausted: the line is untouched */

    /* The tail block is created before the split deletes anything: its
     * control struct comes from the heap and may fail, and a failure here
     * must leave the document as it was. */
    BrdGap *new_gap = brd_gap_create(doc->pool, tail, tail_len);
    free(tail);
    if (!new_gap) return false;

    line = brd_doc_line(doc, row);   /* pool ops above may have moved the array */
    BrdEol old_eol = (BrdEol)line->eol;
    brd_gap_delete(line->gap, at, len - at);
    brd_gap_shrink(doc->pool, line->gap);
    line = brd_doc_line(doc, row);
    touch_active_line(line);
    line->eol = (uint8_t)new_head_eol;

    int old_count = doc->line_count;
    lines_resize(doc, old_count + 1);   /* may move the array */

    BrdLine new_line = {
        .eol      = (uint8_t)old_eol,
        .flags    = BRD_LF_ACTIVE | BRD_LF_CELLS_STALE | BRD_LF_DERIV_STALE,
        .cells    = BRD_CELLS_UNKNOWN,
        .gap      = new_gap,
    };

    BrdLine *lines = brd_doc_line(doc, 0);
    memmove(lines + row + 2, lines + row + 1,
            (size_t)(old_count - row - 1) * sizeof(BrdLine));
    lines[row + 1] = new_line;
    doc->line_count = old_count + 1;
    max_cells_rows_shift(doc, row + 1, 1);
    return true;
}

/* Merge line `row+1` into line `row` (the inverse of split_line_at).
 * Line `row` absorbs row+1's content at its end and inherits row+1's
 * EOL; line `row+1` is removed. Activates both if clean. */
static bool merge_lines_at(BrdDoc *doc, int row)
{
    if (row < 0 || row + 1 >= doc->line_count) return false;
    if (!activate_line(doc, row)) return false;
    if (!activate_line(doc, row + 1)) return false;

    uint32_t join_col = brd_doc_line_len(doc, row);
    uint32_t ck_byte, ck_cell;
    if (brd_grid_known_cell(doc, row, &ck_byte, &ck_cell)
        && ck_byte >= join_col)
        brd_grid_forget_cell(doc, row);

    /* Copy the next line's bytes OUT of the pool before inserting into
     * this line's gap: the insert can grow the gap (flo_realloc →
     * defragmentation) and move the very block the source points at.
     * The prototype read the source pointer once and kept using it
     * across the pool call — a latent use-after-move. */
    BrdLine *next = brd_doc_line(doc, row + 1);
    uint32_t next_len = brd_gap_len(next->gap);
    uint8_t *next_copy = (uint8_t *)brd_malloc(next_len ? next_len : 1);
    if (!next_copy) {
        brd_oom_report("malloc", "brd_doc.merge_lines.copy_next",
                       next_len ? next_len : 1, NULL);
        return false;
    }
    brd_gap_flatten_to(next->gap, next_copy);

    BrdLine *cur = brd_doc_line(doc, row);
    uint32_t cur_len = brd_gap_len(cur->gap);
    if (next_len > 0)
        brd_gap_insert_bytes(doc->pool, cur->gap, cur_len,
                             next_copy, next_len);
    free(next_copy);

    cur = brd_doc_line(doc, row);   /* re-read: pool may have moved it */
    next = brd_doc_line(doc, row + 1);
    touch_active_line(cur);
    cur->eol = next->eol;

    free_deriv(next);
    brd_gap_destroy(doc->pool, next->gap);

    BrdLine *lines = brd_doc_line(doc, 0);
    memmove(lines + row + 1, lines + row + 2,
            (size_t)(doc->line_count - row - 2) * sizeof(BrdLine));
    doc->line_count--;

    lines_resize(doc, doc->line_count);
    max_cells_rows_shift(doc, row + 1, -1);
    return true;
}

/* ── lifecycle ─────────────────────────────────────────────────────── */

static uint32_t g_doc_id;

BrdDoc *brd_doc_new(FloPool *pool)
{
    BrdDoc *doc = (BrdDoc *)brd_calloc(1, sizeof(*doc));
    if (!doc) return NULL;

    doc->doc_id    = ++g_doc_id;
    doc->pool      = pool;
    doc->paste_eol = BRD_EOL_CRLF;
    doc->max_cells_row = -1;
    doc->scratch_row = UINT32_MAX;
    brd_history_init(&doc->hist);

    size_t need = sizeof(BrdLine);
    FLO_ALLOC_RESERVE(pool, &doc->lines_handle, need, need + 64 * sizeof(BrdLine));

    *(BrdLine *)*doc->lines_handle =
        (BrdLine){ .eol = BRD_EOL_NONE, .cells = BRD_CELLS_UNKNOWN };
    doc->line_count = 1;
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
    BrdDoc *doc = (BrdDoc *)brd_calloc(1, sizeof(*doc));
    if (!doc) return NULL;

    doc->doc_id     = ++g_doc_id;
    doc->file       = file;
    doc->pool       = pool;
    doc->line_count = file->line_count;
    doc->escape_count = file->escape_count;
    doc->max_cells_row = -1;
    doc->scratch_row = UINT32_MAX;
    brd_history_init(&doc->hist);

    doc->paste_eol = BRD_EOL_CRLF;
    BrdEol first_eol = BRD_EOL_NONE;
    bool saw_any_eol = false;
    for (int i = 0; i < file->line_count; i++) {
        BrdEol e = file->raw_lines[i].eol;
        if (e != BRD_EOL_NONE) {
            if (!saw_any_eol) { first_eol = e; saw_any_eol = true; doc->paste_eol = e; }
            else if (e != first_eol) doc->is_mixed_eol = true;
        }
    }

    size_t need     = (size_t)doc->line_count * sizeof(BrdLine);
    size_t reserved = brd_doc_line_array_bytes(doc->line_count);
    if (reserved > flo_avail(pool)) {
        /* the pool contract makes exhaustion fatal; a document that cannot
         * fit at all is refused here so the caller can tell the user */
        char detail[64];
        snprintf(detail, sizeof detail, "pool avail %zu", flo_avail(pool));
        brd_oom_report("flo", "brd_doc.from_file.guard", reserved, detail);
        free(doc);
        return NULL;
    }
    FLO_ALLOC_RESERVE(pool, &doc->lines_handle, need, reserved);

    BrdLine *lines = (BrdLine *)*doc->lines_handle;
    for (int i = 0; i < doc->line_count; i++) {
        lines[i] = (BrdLine){
            .raw_off = file->raw_lines[i].off,
            .raw_len = file->raw_lines[i].len,
            .eol     = (uint8_t)file->raw_lines[i].eol,
            .cells   = BRD_CELLS_UNKNOWN,
        };
    }
    brd_doc_verify(doc, "load");
    return doc;
}

void brd_doc_close(BrdDoc *doc)
{
    if (!doc) return;
    for (int i = 0; i < doc->line_count; i++) {
        BrdLine *line = brd_doc_line(doc, i);
        free_deriv(line);
        if (line->gap) brd_gap_destroy(doc->pool, line->gap);
    }
    if (doc->lines_handle && *doc->lines_handle)
        flo_free(doc->pool, *doc->lines_handle);
    brd_history_free(doc->pool, &doc->hist);
    free(doc->scratch);
    free(doc);
}

/* ── content access ────────────────────────────────────────────────── */

BrdLineBytes brd_doc_line_bytes(BrdDoc *doc, int row)
{
    BrdLineBytes b = { NULL, 0 };
    if (!doc || row < 0 || row >= doc->line_count) return b;

    BrdLine *line = brd_doc_line(doc, row);
    if (line->flags & BRD_LF_ACTIVE) {
        if (!line->gap) return b;
        b.len = brd_gap_len(line->gap);
        if (!b.len) return b;

        /* The pool block is [LEFT|GAP|RIGHT]; it is a valid logical view
         * only when the gap is parked at the end. Otherwise flatten into
         * the doc scratch buffer. The flatten is cached per (row,
         * content_version): a wrapped line asks for the same row once per
         * visual row, and every call used to copy the whole line. */
        uint8_t *buf = (uint8_t *)*line->gap->handle;
        if (line->gap->gap_end == line->gap->capacity) {
            b.ptr = buf;
            return b;
        }
        if (doc->scratch_row == (uint32_t)row
            && doc->scratch_version == doc->content_version
            && doc->scratch_gap_start == line->gap->gap_start
            && doc->scratch_gap_end == line->gap->gap_end
            && doc->scratch_cap >= b.len) {
            b.ptr = doc->scratch;
            return b;
        }
        if (doc->scratch_cap < b.len) {
            uint32_t cap = b.len < 256 ? 256 : b.len;
            uint8_t *ns = (uint8_t *)brd_realloc(doc->scratch, cap);
            if (!ns) {
                /* reads must not fail: park the gap and lend the pool block
                 * instead (callers cannot tell an empty line from a failed
                 * flatten) */
                brd_oom_report("malloc", "brd_doc.line_bytes.scratch", cap, NULL);
                brd_gap_park(line->gap);
                b.ptr = (uint8_t *)*line->gap->handle;
                return b;
            }
            doc->scratch    = ns;
            doc->scratch_cap = cap;
        }
        brd_gap_flatten_to(line->gap, doc->scratch);
        b.ptr = doc->scratch;
        doc->scratch_row       = (uint32_t)row;
        doc->scratch_version   = doc->content_version;
        doc->scratch_gap_start = line->gap->gap_start;
        doc->scratch_gap_end   = line->gap->gap_end;
    } else {
        b.len = line->raw_len;
        b.ptr = b.len ? doc->file->raw_buf + line->raw_off : NULL;
    }
    return b;
}

uint32_t brd_doc_line_len(BrdDoc *doc, int row)
{
    return brd_doc_line_bytes(doc, row).len;
}

uint32_t brd_doc_recount_escapes(const BrdDoc *doc)
{
    if (!doc) return 0;
    uint32_t n = 0;
    for (int i = 0; i < doc->line_count; i++) {
        BrdLineBytes b = brd_doc_line_bytes((BrdDoc *)doc, i);
        n += count_escapes_in(b.ptr, b.len);
    }
    return n;
}

bool brd_doc_validate(const BrdDoc *doc, BrdDocAudit *out)
{
    BrdDocAudit a = { 0, -1, 0, 0, NULL, false };
    if (!doc) {
        a.why = "null document";
        if (out) *out = a;
        return false;
    }

    uint32_t sum = 0;
    for (int r = 0; r < doc->line_count; r++) {
        BrdLineBytes lb = brd_doc_line_bytes((BrdDoc *)doc, r);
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

void brd_doc_verify(const BrdDoc *doc, const char *where)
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
        BrdLine *line = brd_doc_line((BrdDoc *)doc, r);
        if ((line->flags & BRD_LF_CELLS_STALE)
            || line->cells == BRD_CELLS_UNKNOWN)
            continue;
        BrdLineBytes lb = brd_doc_line_bytes((BrdDoc *)doc, r);
        uint32_t walk = cells_walk(lb.ptr, lb.len);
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

uint32_t brd_doc_snap_col(BrdDoc *doc, int row, uint32_t col)
{
    if (!doc || row < 0 || row >= doc->line_count) return 0;
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (!lb.ptr || lb.len == 0) return 0;
    if (col > lb.len) col = lb.len;

    brd_grid_debug_note_snap(1, 0);
    uint32_t off = 0, cell = 0;
    uint32_t ck_byte, ck_cell;
    if (brd_grid_known_cell(doc, row, &ck_byte, &ck_cell) && ck_byte <= col) {
        off  = ck_byte;
        cell = ck_cell;
    }

    uint32_t walked = 0;
    while (off < col) {
        BrdCluster c;
        if (!brd_cluster_next(lb.ptr, lb.len, off, BRD_TAB_SIZE, cell, &c))
            break;
        walked++;
        if (off + c.byte_len > col) {
            brd_grid_debug_note_snap(0, walked);
            brd_grid_note_cell(doc, row, off, cell);
            return off;
        }
        off += c.byte_len;
        cell += c.cells;
    }
    brd_grid_debug_note_snap(0, walked);
    brd_grid_note_cell(doc, row, off, cell);
    return off;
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
#endif

    if (!brd_history_reserve(&doc->hist, 1)) return false;
    if (!activate_line(doc, row)) return false;

    /* exact cells before the edit: the delta below is relative to them */
    uint32_t cells_before = brd_grid_line_cells(doc, row);

    BrdLine *line = brd_doc_line(doc, row);

    brd_gap_insert_bytes(doc->pool, line->gap, (uint32_t)col, src, len);
    line = brd_doc_line(doc, row);   /* pool may have moved the array */
    escapes_add(doc, count_escapes_in(src, len));

    int nc = col + (int)len;
    doc->content_version++;
    uint32_t stable = 0;
    bool recount = false;
    int64_t delta = cells_after_edit(doc, row, cells_before, (uint32_t)col,
                                     NULL, 0, len, &stable, &recount);
    cells_apply_edit(doc, row, cells_before, delta, recount,
                     (uint32_t)col, 0, len, stable);

    brd_history_push(doc->pool, &doc->hist,
                     BRD_OP_INSERT, row, col,
                     src, len,
                     row, col,
                     row, nc);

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

    if (!brd_history_reserve(&doc->hist, 2)) return false;
    if (!activate_line(doc, row)) return false;

    /* Snapshot the old sequence before any pool operation. */
    uint8_t old_seq[4];
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    uint32_t old_len = brd_sesc_seq_len(lb.ptr + col, lb.len - (uint32_t)col);
    memcpy(old_seq, lb.ptr + col, old_len);

    uint32_t cells_before = brd_grid_line_cells(doc, row);

    BrdLine *line = brd_doc_line(doc, row);
    brd_gap_delete(line->gap, (uint32_t)col, old_len);
    brd_gap_insert_bytes(doc->pool, line->gap, (uint32_t)col,
                         new_seq, (uint32_t)new_len);
    line = brd_doc_line(doc, row);
    int nc = col + new_len;
    escapes_sub(doc, count_escapes_in(old_seq, old_len));
    escapes_add(doc, count_escapes_in(new_seq, (size_t)new_len));
    doc->content_version++;
    uint32_t stable = 0;
    bool recount = false;
    int64_t delta = cells_after_edit(doc, row, cells_before, (uint32_t)col,
                                     old_seq, old_len,
                                     (uint32_t)new_len, &stable, &recount);
    cells_apply_edit(doc, row, cells_before, delta, recount,
                     (uint32_t)col, old_len, (uint32_t)new_len, stable);

    /* DELETE old + INSERT new as one atomic group — a single Ctrl+Z must
     * restore the overwritten character, not need two presses. */
    brd_history_begin_group(&doc->hist);
    brd_history_push(doc->pool, &doc->hist,
                     BRD_OP_DELETE_FWD, row, col,
                     old_seq, old_len,
                     row, col, row, col);
    brd_history_push(doc->pool, &doc->hist,
                     BRD_OP_INSERT, row, col,
                     new_seq, (uint32_t)new_len,
                     row, col, row, nc);
    brd_history_end_group(&doc->hist);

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

        /* Merge THIS line into the PREVIOUS one; the join point (and the
         * column the undo-split restores to) is the previous line's
         * length before the merge. */
        int    prev            = row - 1;
        int    join_col        = (int)brd_doc_line_len(doc, prev);
        BrdEol prev_eol_before = (BrdEol)brd_doc_line(doc, prev)->eol;
        BrdLineBytes rb   = brd_doc_line_bytes(doc, row);
        uint32_t added    = rb.ptr ? cells_walk(rb.ptr, rb.len) : 0;

        if (!brd_history_reserve(&doc->hist, 1)) return false;
        if (!merge_lines_at(doc, prev)) return false;
        doc->content_version++;
        cells_bump(doc, prev, added);

        brd_history_push_merge(doc->pool, &doc->hist,
                               prev, join_col, prev_eol_before,
                               row, col,          /* caret before: (row, 0) */
                               prev, join_col);
        brd_history_seal(&doc->hist);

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

    if (!brd_history_reserve(&doc->hist, 1)) return false;
    if (!activate_line(doc, row)) return false;

    uint32_t cells_before = brd_grid_line_cells(doc, row);
    uint32_t del_pos = (uint32_t)(col - count);

    BrdLine *line = brd_doc_line(doc, row);

    uint32_t del_len = 0;
    uint8_t *del_text = brd_gap_extract(line->gap, del_pos, (uint32_t)col, &del_len);
    if (!del_text) return false;   /* heap exhausted: nothing deleted */
    brd_gap_delete(line->gap, del_pos, (uint32_t)count);
    brd_gap_shrink(doc->pool, line->gap);
    line = brd_doc_line(doc, row);
    escapes_sub(doc, count_escapes_in(del_text, del_len));
    doc->content_version++;
    uint32_t stable = 0;
    bool recount = false;
    int64_t delta = cells_after_edit(doc, row, cells_before, del_pos,
                                     del_text, del_len, 0, &stable, &recount);
    cells_apply_edit(doc, row, cells_before, delta, recount,
                     del_pos, del_len, 0, stable);

    brd_history_push(doc->pool, &doc->hist,
                     BRD_OP_DELETE_BACK, row, col - count,
                     del_text, del_len,
                     row, col,
                     row, col - count);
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

        BrdEol head_eol_before = (BrdEol)brd_doc_line(doc, row)->eol;
        BrdLineBytes nb = brd_doc_line_bytes(doc, row + 1);
        uint32_t added = nb.ptr ? cells_walk(nb.ptr, nb.len) : 0;

        if (!brd_history_reserve(&doc->hist, 1)) return false;
        if (!merge_lines_at(doc, row)) return false;
        doc->content_version++;
        cells_bump(doc, row, added);

        brd_history_push_merge(doc->pool, &doc->hist,
                               row, col, head_eol_before,
                               row, col, row, col);
        brd_history_seal(&doc->hist);

        *ei = (BrdEditInfo){
            .row = row, .col = col,
            .delta_rows = -1, .split_col = col,
        };
        return true;
    }

    if (count < 1) count = 1;
    if (col + count > (int)len) count = (int)len - col;

    if (!brd_history_reserve(&doc->hist, 1)) return false;
    if (!activate_line(doc, row)) return false;

    BrdLine *line = brd_doc_line(doc, row);
    uint32_t cells_before = brd_grid_line_cells(doc, row);

    uint32_t del_len = 0;
    uint8_t *del_text = brd_gap_extract(line->gap, (uint32_t)col,
                                        (uint32_t)(col + count), &del_len);
    if (!del_text) return false;   /* heap exhausted: nothing deleted */
    brd_gap_delete(line->gap, (uint32_t)col, (uint32_t)count);
    brd_gap_shrink(doc->pool, line->gap);
    line = brd_doc_line(doc, row);
    escapes_sub(doc, count_escapes_in(del_text, del_len));
    doc->content_version++;
    uint32_t stable = 0;
    bool recount = false;
    int64_t delta = cells_after_edit(doc, row, cells_before, (uint32_t)col,
                                     del_text, del_len, 0, &stable, &recount);
    cells_apply_edit(doc, row, cells_before, delta, recount,
                     (uint32_t)col, del_len, 0, stable);

    brd_history_push(doc->pool, &doc->hist,
                     BRD_OP_DELETE_FWD, row, col,
                     del_text, del_len,
                     row, col, row, col);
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
static bool delete_range_content(BrdDoc *doc, int r0, uint32_t c0,
                                 int r1, uint32_t c1)
{
    if (r0 < 0 || r1 < r0 || r1 >= doc->line_count) return false;
    if (r0 == r1 && c1 <= c0) return true;   /* empty range: no op */
    if (!activate_line(doc, r0)) return false;
    if (!activate_line(doc, r1)) return false;

    if (r0 == r1) {
        BrdLineBytes b = brd_doc_line_bytes(doc, r0);
        if (c0 > b.len || c1 > b.len) return false;
        uint32_t ck_byte, ck_cell;
        if (brd_grid_known_cell(doc, r0, &ck_byte, &ck_cell) && ck_byte >= c0)
            brd_grid_forget_cell(doc, r0);

        /* Exact cells are kept incrementally from the removed span: a
         * full recount here is O(line) and the mega line under wrap pays
         * it on every Del and undo. */
        BrdLine *line = brd_doc_line(doc, r0);
        bool cells_known = !(line->flags & BRD_LF_CELLS_STALE)
                        && line->cells != BRD_CELLS_UNKNOWN;
        uint32_t cells_before = cells_known ? line->cells : 0;
        uint32_t del_len = c1 - c0;
        uint8_t *del_text = NULL;
        if (cells_known) {
            del_text = brd_gap_extract(line->gap, c0, c1, &del_len);
            if (!del_text) return false;   /* heap exhausted: nothing deleted */
        }
        uint32_t removed = count_escapes_in(b.ptr + c0, del_len);
        brd_gap_delete(line->gap, c0, del_len);
        brd_gap_shrink(doc->pool, line->gap);
        line = brd_doc_line(doc, r0);
        touch_active_line(line);
        escapes_sub(doc, removed);
        doc->content_version++;
        if (cells_known) {
            uint32_t stable = 0;
            bool recount = false;
            int64_t delta = cells_after_edit(doc, r0, cells_before, c0,
                                             del_text, del_len, 0, &stable,
                                             &recount);
            cells_apply_edit(doc, r0, cells_before, delta, recount,
                             c0, del_len, 0, stable);
        } else if ((line->flags & BRD_LF_ACTIVE ? brd_gap_len(line->gap)
                                                : line->raw_len)
                   <= MAX_CELLS_EXACT_LIMIT) {
            cells_bump(doc, r0, 0);
        }
        free(del_text);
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

    uint8_t *tail = NULL;
    uint32_t tail_cells = 0;
    if (c1 < r1b.len) {
        uint32_t tlen = r1b.len - c1;
        tail = (uint8_t *)brd_malloc(tlen);   /* pool-safe copy */
        if (!tail) {
            brd_oom_report("malloc", "brd_doc.delete_range.tail", tlen, NULL);
            return false;
        }
        memcpy(tail, r1b.ptr + c1, tlen);
        tail_cells = cells_walk(tail, tlen);
    }

    BrdLine *head = brd_doc_line(doc, r0);
    uint32_t hlen = brd_gap_len(head->gap);
    uint32_t ck_byte, ck_cell;
    if (brd_grid_known_cell(doc, r0, &ck_byte, &ck_cell) && ck_byte >= c0)
        brd_grid_forget_cell(doc, r0);
    brd_gap_delete(head->gap, c0, hlen - c0);
    head = brd_doc_line(doc, r0);   /* pool may have moved it */
    if (tail) {
        brd_gap_insert_bytes(doc->pool, head->gap, c0,
                             tail, r1b.len - c1);
        free(tail);
    }
    head = brd_doc_line(doc, r0);
    brd_gap_shrink(doc->pool, head->gap);
    touch_active_line(head);
    head->eol   = (uint8_t)brd_doc_line(doc, r1)->eol;

    for (int r = r0 + 1; r <= r1; r++) {
        BrdLine *m = brd_doc_line(doc, r);
        free_deriv(m);   /* clean lines may carry a rendered cluster map */
        if (m->gap) brd_gap_destroy(doc->pool, m->gap);
    }
    BrdLine *lines = brd_doc_line(doc, 0);
    memmove(lines + r0 + 1, lines + r1 + 1,
            (size_t)(doc->line_count - r1 - 1) * sizeof(BrdLine));
    doc->line_count -= (r1 - r0);
    lines_resize(doc, doc->line_count);
    max_cells_rows_shift(doc, r0 + 1, -(r1 - r0));

    doc->content_version++;
    escapes_sub(doc, removed);
    cells_bump(doc, r0, tail_cells);
    return true;
}

/* Bulk application of an insert blob (the piece format blob_build
 * produces) at (row, col): piece 0 lands in the target line, pieces
 * 1..n-1 become new lines with their own small gap blocks, and the
 * original tail moves into the last new line — ONE tail-sized pool
 * block instead of one per piece. The former split-per-piece replay
 * copied the full remaining tail for every line of the clip (a 26 KB
 * paste into a 2.35 MB line demanded ~1.2 GB of pool). */
static bool insert_range_content(BrdDoc *doc, int row, uint32_t col,
                                 const uint8_t *b, uint32_t len,
                                 int *out_rows, int *out_end_col)
{
    *out_rows = 0;
    if (row < 0 || row >= doc->line_count) return false;
    if (len < 4) return false;
    uint32_t n = (uint32_t)b[0] | ((uint32_t)b[1] << 8)
               | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    if (n == 0 || n > len - 4) return false;

    /* Parse and validate every piece up front, then run every fallible
     * allocation BEFORE the first structural change: a failure must
     * leave the document untouched, not half-inserted. */
    struct Piece { const uint8_t *text; uint32_t len; uint8_t eol; };
    struct Piece *pieces = (struct Piece *)brd_malloc((size_t)n * sizeof *pieces);
    if (!pieces) {
        brd_oom_report("malloc", "brd_doc.insert_range.pieces",
                       (size_t)n * sizeof *pieces, NULL);
        return false;
    }
    uint32_t pos = 4;
    for (uint32_t i = 0; i < n; i++) {
        if (!blob_piece_at(b, len, &pos, &pieces[i].text, &pieces[i].len,
                           &pieces[i].eol)) {
            free(pieces);
            return false;
        }
#if FLO_DEBUG_MODE > 0
        text_verify(pieces[i].text, pieces[i].len, "range insert");
#endif
        if (i + 1 < n && (BrdEol)pieces[i].eol == BRD_EOL_NONE) {
            free(pieces);
            return false;
        }
    }

    if (!activate_line(doc, row)) { free(pieces); return false; }
    BrdGap *row_gap = brd_doc_line(doc, row)->gap;   /* ctrl: stable across
                                                      * pool ops, unlike a
                                                      * BrdLine pointer */
    if (!row_gap) { free(pieces); return false; }
    uint32_t lilen = brd_gap_len(row_gap);
    if (col > lilen) { free(pieces); return false; }
    BrdEol orig_eol = (BrdEol)brd_doc_line(doc, row)->eol;

    /* The displaced tail moves once, into the last new line. Extract is
     * read-only — the gap keeps the tail until the structural phase. */
    uint32_t tlen = 0, tail_cells = 0;
    uint8_t *tail = NULL;
    if (n > 1) {
        tail = brd_gap_extract(row_gap, col, lilen, &tlen);
        if (!tail) { free(pieces); return false; }
        tail_cells = cells_walk(tail, tlen);
    }

    /* Pre-create the per-piece gap blocks (pool allocations may move the
     * lines array — no BrdLine pointer is held across this loop). */
    BrdGap **gaps = NULL;
    if (n > 1) {
        gaps = (BrdGap **)brd_calloc(n - 1, sizeof *gaps);
        if (!gaps) {
            brd_oom_report("malloc", "brd_doc.insert_range.gaps",
                           (size_t)(n - 1) * sizeof *gaps, NULL);
            free(tail);
            free(pieces);
            return false;
        }
        bool ok = true;
        for (uint32_t i = 1; i < n; i++) {
            gaps[i - 1] = brd_gap_create(doc->pool,
                                         pieces[i].len ? pieces[i].text : NULL,
                                         pieces[i].len);
            if (!gaps[i - 1]) { ok = false; break; }
        }
        if (ok && tlen > 0)
            brd_gap_insert_bytes(doc->pool, gaps[n - 2],
                                 pieces[n - 1].len, tail, tlen);
        if (!ok) {
            for (uint32_t i = 0; i < n - 1; i++)
                if (gaps[i]) brd_gap_destroy(doc->pool, gaps[i]);
            free(gaps);
            free(tail);
            free(pieces);
            return false;
        }
    }

    /* Structural phase — nothing below can fail. */
    uint32_t ck_byte, ck_cell;
    if (brd_grid_known_cell(doc, row, &ck_byte, &ck_cell) && ck_byte >= col)
        brd_grid_forget_cell(doc, row);
    uint32_t added = 0;
    for (uint32_t i = 0; i < n; i++)
        added += count_escapes_in(pieces[i].text, pieces[i].len);
    if (n > 1) {
        brd_gap_delete(row_gap, col, lilen - col);
        brd_gap_shrink(doc->pool, row_gap);

        int old_count = doc->line_count;
        lines_resize(doc, old_count + n - 1);
        BrdLine *lines = brd_doc_line(doc, 0);
        memmove(lines + row + n, lines + row + 1,
                (size_t)(old_count - row - 1) * sizeof(BrdLine));
        memset(lines + row + 1, 0, (size_t)(n - 1) * sizeof(BrdLine));
        for (uint32_t i = 1; i < n; i++) {
            lines[row + i] = (BrdLine){
                .gap   = gaps[i - 1],
                .eol   = (i + 1 < n) ? pieces[i].eol : (uint8_t)orig_eol,
                .flags = BRD_LF_ACTIVE | BRD_LF_CELLS_STALE
                       | BRD_LF_DERIV_STALE,
                .cells = BRD_CELLS_UNKNOWN,
            };
        }
        doc->line_count = old_count + n - 1;
        max_cells_rows_shift(doc, row + 1, (int)n - 1);
    }

    if (pieces[0].len)
        brd_gap_insert_bytes(doc->pool, row_gap, col,
                             pieces[0].text, pieces[0].len);
    BrdLine *line = brd_doc_line(doc, row);   /* re-read: pool may move */
    touch_active_line(line);
    if (n > 1) line->eol = pieces[0].eol;
    escapes_add(doc, added);
    doc->content_version++;
    cells_bump(doc, row, cells_walk(pieces[0].text, pieces[0].len));
    for (uint32_t i = 1; i < n; i++)
        cells_bump(doc, row + (int)i, cells_walk(pieces[i].text, pieces[i].len)
                                       + (i + 1 == n ? tail_cells : 0));

    free(gaps);
    free(tail);
    *out_rows    = n - 1;
    /* caret lands after the pasted text; the displaced tail trails it */
    *out_end_col = (n == 1) ? (int)(col + pieces[0].len)
                            : (int)pieces[n - 1].len;
    free(pieces);
    return true;
}

/* Redo support: piece count and byte length of the last piece. */
static bool blob_last_piece(const uint8_t *b, uint32_t len,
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
    if (!brd_history_reserve(&doc->hist, 1)) { free(blob); return false; }
    if (!delete_range_content(doc, r0, c0, r1, c1)) {
        free(blob);
        return false;
    }

    brd_history_push(doc->pool, &doc->hist,
                     BRD_OP_DELETE_RANGE, r0, c0,
                     blob, blen,
                     r0, c0, r0, c0);
    brd_history_seal(&doc->hist);
    free(blob);

    *ei = (BrdEditInfo){ .row = r0, .col = c0,
                         .delta_rows = -(r1 - r0),
                         .delta_cols = -(int)(c1 - c0) };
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
    if (!brd_history_reserve(&doc->hist, 1)) return false;
    int rows = 0, end_col = 0;
    if (!insert_range_content(doc, row, col, blob, blob_len, &rows, &end_col))
        return false;

    brd_history_push(doc->pool, &doc->hist,
                     BRD_OP_INSERT_RANGE, row, (int)col,
                     blob, blob_len,
                     row, (int)col, row + rows, end_col);
    brd_history_seal(&doc->hist);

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

    if (!brd_history_reserve(&doc->hist, 1)) return false;

    int n = r1 - r0 + 1;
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
                    while (cnt < lb.len && cnt < BRD_TAB_SIZE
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

    bool ok = true;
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
            gaps[i] = brd_gap_create_parts(doc->pool, NULL, 0,
                                           src, src_len);
        } else {
            deltas[i] = 1;
            gaps[i] = brd_gap_create_parts(doc->pool,
                                           (const uint8_t *)"\t", 1,
                                           src, src_len);
        }
        free(tmp);
        if (!gaps[i]) ok = false;
    }

    if (!ok) {
        for (int i = 0; i < n; i++)
            if (gaps[i]) brd_gap_destroy(doc->pool, gaps[i]);
        free(gaps);
        free(removed);
        free(payload);
        return false;
    }

    for (int i = 0; i < n; i++) {
        if (!gaps[i]) continue;
        int r = r0 + i;
        BrdLine *line = brd_doc_line(doc, r);
        if (line->flags & BRD_LF_ACTIVE)
            brd_gap_destroy(doc->pool, line->gap);
        line = brd_doc_line(doc, r);
        line->gap = gaps[i];
        line->flags |= BRD_LF_ACTIVE | BRD_LF_CELLS_STALE | BRD_LF_DERIV_STALE;
        line->cells = BRD_CELLS_UNKNOWN;
        brd_grid_forget_cell(doc, r);
    }

    doc->content_version++;
    for (int i = 0; i < n; i++) {
        if (deltas[i] == 0) continue;
        cells_bump(doc, r0 + i,
                   outdent ? 0u : (uint32_t)BRD_TAB_SIZE);
    }

    int cr = caret_row, cc = caret_col;
    if (cr >= r0 && cr <= r1) {
        cc += deltas[cr - r0];
        int len = (int)brd_doc_line_len(doc, cr);
        if (cc < 0) cc = 0;
        if (cc > len) cc = len;
    }

    *ei = (BrdEditInfo){
        .row = r0,
        .col = 0,
        .delta_rows = n - 1,
        .delta_cols = outdent ? 0 : 1,
        .is_line_prefix = true,
        .line_deltas = deltas,
    };

    brd_history_push_prefix(doc->pool, &doc->hist, r0, r1, !outdent,
                            payload, payload_len,
                            caret_row, caret_col, cr, cc);
    brd_history_seal(&doc->hist);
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
    if (!brd_history_reserve(&doc->hist, 1)) return false;
    if (!split_line_at(doc, row, col, doc->paste_eol)) return false;
    doc->content_version++;
    cells_bump(doc, row, 0);
    cells_bump(doc, row + 1, 0);

    /* text_len == 0 → the push always starts a new entry (coalescing
     * requires text_len > 0), so Enter never merges with surrounding
     * inserts. Sealing anyway documents the boundary. */
    brd_history_push_enter(doc->pool, &doc->hist,
                           row, col, doc->paste_eol,
                           row, col, row + 1, 0);
    brd_history_seal(&doc->hist);

    *ei = (BrdEditInfo){
        .row = row, .col = col,
        .delta_rows = +1, .delta_cols = 0,
        .split_col  = col,
    };
    *new_row = row + 1;
    *new_col = 0;
    return true;
}

/* ── replace-all series ─────────────────────────────────────────────── */
/*
 * Payload (BRD_OP_REPLACE_SERIES): u32 count, u32 rep_len, then count
 * quads of 5 u32 {row, col_before, old_len, new_len, col_after}, then the
 * replacement bytes once, then the replaced old bytes concatenated in
 * span order. col_after is the span position in the post-edit line; undo
 * works on that space, redo on col_before. Line count never changes
 * (v1 replacement is single-line), so only per-line content is rebuilt.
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
                            bool forward, uint32_t *out_count,
                            uint32_t *out_rep_len, const uint8_t **out_rep,
                            const uint8_t **out_old)
{
    uint32_t n, rep_len;
    const uint8_t *rep, *old;
    if (!series_parse(b, len, &n, &rep_len, &rep, &old)) return false;

    size_t old_total = (size_t)(b + len - old);
    size_t old_off = 0;
    int32_t  prev_row = -1;
    uint32_t prev_end = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *q = b + SERIES_HEADER_BYTES + (size_t)i * SERIES_QUAD_BYTES;
        int32_t  row       = (int32_t)series_get_u32(q);
        uint32_t col       = series_get_u32(q + SERIES_F_COL);
        uint32_t old_len   = series_get_u32(q + SERIES_F_OLD_LEN);
        uint32_t new_len   = series_get_u32(q + SERIES_F_NEW_LEN);
        uint32_t col_after = series_get_u32(q + SERIES_F_COL_AFTER);

        if (new_len != rep_len) return false;
        if (row < prev_row) return false;
        if (row < 0 || row >= doc->line_count) return false;

        uint32_t at  = forward ? col : col_after;
        uint32_t rem = forward ? old_len : new_len;
        if (row == prev_row && at < prev_end) return false;

        uint32_t cur = brd_doc_line_len(doc, row);
        if (at > cur || cur - at < rem) return false;

        if (old_total - old_off < old_len) return false;
        old_off += old_len;

        prev_row = row;
        prev_end = at + rem;
    }
    *out_count   = n;
    *out_rep_len = rep_len;
    *out_rep     = rep;
    *out_old     = old;
    return true;
}

/* Apply the series in one direction. Every allocation happens before the
 * first document change; the structural phase cannot fail. */
static bool apply_replace_series(BrdDoc *doc, const uint8_t *b, uint32_t len,
                                 bool forward)
{
    uint32_t n, rep_len;
    const uint8_t *rep, *old_b;
    if (!series_validate(doc, b, len, forward, &n, &rep_len, &rep, &old_b))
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

        uint32_t removed = 0, added = 0;
        for (uint32_t k = i; k < j; k++) {
            const uint8_t *q = b + SERIES_HEADER_BYTES + (size_t)k * SERIES_QUAD_BYTES;
            uint32_t old_len = series_get_u32(q + SERIES_F_OLD_LEN);
            uint32_t new_len = series_get_u32(q + SERIES_F_NEW_LEN);
            removed += forward ? old_len : new_len;
            added   += forward ? new_len : old_len;
        }
        uint32_t out_len = cur_len - removed + added;

        uint8_t *nb = (uint8_t *)brd_malloc(out_len ? out_len : 1);
        if (!nb) {
            brd_oom_report("malloc", "brd_doc.replace_series.line", out_len,
                           NULL);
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
            const uint8_t *src     = forward ? rep : old_b + old_off;
            uint32_t       src_len = forward ? new_len : old_len;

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

        BrdGap *g = brd_gap_create(doc->pool, w ? nb : NULL, w);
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
        for (uint32_t r = 0; r < ri; r++) brd_gap_destroy(doc->pool, gaps[r]);
        free(rows);
        free(gaps);
        return false;
    }

    for (uint32_t r = 0; r < ri; r++) {
        BrdLine *line = brd_doc_line(doc, rows[r]);
        if ((line->flags & BRD_LF_ACTIVE) && line->gap)
            brd_gap_destroy(doc->pool, line->gap);
        line = brd_doc_line(doc, rows[r]);
        line->gap    = gaps[r];
        line->flags |= BRD_LF_ACTIVE | BRD_LF_CELLS_STALE
                     | BRD_LF_DERIV_STALE;
        line->cells   = BRD_CELLS_UNKNOWN;
        brd_grid_forget_cell(doc, rows[r]);
    }

    if (forward) escapes_sub(doc, esc_removed);
    else         escapes_add(doc, esc_added);
    doc->content_version++;
    for (uint32_t r = 0; r < ri; r++) cells_bump(doc, rows[r], 0);

    free(rows);
    free(gaps);
    return true;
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
#if FLO_DEBUG_MODE > 0
    if (rep_len) text_verify(rep, rep_len, "replace series");
#endif

    size_t payload_len = SERIES_HEADER_BYTES + (size_t)count * SERIES_QUAD_BYTES
                       + (size_t)rep_len;
    int32_t  prev_row = -1;
    uint32_t prev_end = 0;
    for (int32_t i = 0; i < count; i++) {
        const BrdFindMatch *m = &matches[i];
        if (m->row < 0 || m->row >= doc->line_count) return false;
        if (m->row < prev_row) return false;
        if (m->row == prev_row && m->col < prev_end) return false;
        BrdLineBytes lb = brd_doc_line_bytes(doc, m->row);
        if (m->col > lb.len || lb.len - m->col < m->len) return false;
        payload_len += m->len;
        prev_row = m->row;
        prev_end = m->col + m->len;
    }

    if (!brd_history_reserve(&doc->hist, 1)) return false;

    uint8_t *payload = (uint8_t *)brd_malloc(payload_len);
    if (!payload) {
        brd_oom_report("malloc", "brd_doc.replace_series.payload",
                       payload_len, NULL);
        return false;
    }

    uint8_t *p = payload;
    series_put_u32(&p, (uint32_t)count);
    series_put_u32(&p, rep_len);
    int32_t cur_row = -1, row_delta = 0;
    for (int32_t i = 0; i < count; i++) {
        const BrdFindMatch *m = &matches[i];
        if (m->row != cur_row) {
            cur_row = m->row;
            row_delta = 0;
        }
        series_put_u32(&p, (uint32_t)m->row);
        series_put_u32(&p, m->col);
        series_put_u32(&p, m->len);
        series_put_u32(&p, rep_len);
        series_put_u32(&p, (uint32_t)((int32_t)m->col + row_delta));
        row_delta += (int32_t)rep_len - (int32_t)m->len;
    }
    if (rep_len) memcpy(p, rep, rep_len);
    p += rep_len;
    for (int32_t i = 0; i < count; i++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, matches[i].row);
        memcpy(p, lb.ptr + matches[i].col, matches[i].len);
        p += matches[i].len;
    }

    if (!apply_replace_series(doc, payload, (uint32_t)payload_len, true)) {
        free(payload);
        return false;
    }

    brd_history_push_replace_series(doc->pool, &doc->hist,
                                    matches[0].row, (int)matches[0].col,
                                    payload, (uint32_t)payload_len,
                                    caret_row, caret_col,
                                    caret_row, caret_col);
    brd_history_seal(&doc->hist);
    free(payload);

    BrdUndoOp *op = &doc->hist.ops[doc->hist.pos - 1];
    const uint8_t *pool_payload =
        op->text_handle ? (const uint8_t *)*op->text_handle : NULL;
    *ei = (BrdEditInfo){
        .row = matches[0].row, .col = (int)matches[0].col,
        .is_series = true,
        .series = pool_payload ? pool_payload + 8 : NULL,
        .series_count = count,
    };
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

/* ── undo / redo ───────────────────────────────────────────────────── */

void brd_doc_undo_seal(BrdDoc *doc)  { brd_history_seal(&doc->hist); }
void brd_doc_begin_group(BrdDoc *doc){ brd_history_begin_group(&doc->hist); }
void brd_doc_begin_group_pre(BrdDoc *doc, const BrdOpSelSnap *pre)
{
    brd_history_begin_group_pre(&doc->hist, pre);
}
void brd_doc_end_group(BrdDoc *doc)  { brd_history_end_group(&doc->hist); }
void brd_doc_begin_group_range(BrdDoc *doc, int r0, int c0, int r1, int c1,
                               bool is_insert, const BrdOpSelSnap *pre)
{
    brd_history_begin_group_range(&doc->hist, r0, c0, r1, c1, is_insert, pre);
}

void brd_doc_group_post_sel(BrdDoc *doc, const BrdOpSelSnap *post)
{
    brd_history_set_group_post(&doc->hist, post);
}

static void fill_range_out(const BrdUndoOp *op, BrdGroupRange *out_range)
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

/* Apply one popped undo entry. Returns false only when nothing was
 * changed: every fallible step runs before the first document mutation. */
static bool undo_apply(BrdDoc *doc, const BrdUndoOp *op,
                       BrdEditInfo *ei, int *new_row, int *new_col)
{
    if (op->row < 0 || op->row >= doc->line_count) return false;

    if (op->type == BRD_OP_ENTER) {
        /* Undo a split = merge row+1 back into row. By LIFO order every
         * op that touched row+1 after the split has already been undone,
         * so row+1's current content is exactly what the split produced. */
        BrdLineBytes nb = brd_doc_line_bytes(doc, op->row + 1);
        uint32_t added  = nb.ptr ? cells_walk(nb.ptr, nb.len) : 0;
        if (!merge_lines_at(doc, op->row)) return false;
        doc->content_version++;
        cells_bump(doc, op->row, added);
        *new_row = op->caret_row_before;
        *new_col = op->caret_col_before;
        *ei = (BrdEditInfo){
            .row = op->row, .col = op->col,
            .delta_rows = -1, .split_col = op->col,
        };
        return true;
    }

    if (op->type == BRD_OP_MERGE) {
        /* Undo a merge = re-split at (op->row, op->col), restoring the
         * head's original EOL (head_eol). */
        if (!split_line_at(doc, op->row, op->col, op->head_eol)) return false;
        doc->content_version++;
        cells_bump(doc, op->row, 0);
        cells_bump(doc, op->row + 1, 0);
        *new_row = op->caret_row_before;
        *new_col = op->caret_col_before;
        *ei = (BrdEditInfo){
            .row = op->row, .col = op->col,
            .delta_rows = +1, .split_col = op->col,
        };
        return true;
    }

    if (op->type == BRD_OP_DELETE_RANGE) {
        /* Undo = replay the deleted blob (pieces + per-line EOLs). */
        uint32_t plen = 0;
        int rows = 0, end_col = 0;
        uint8_t *txt = payload_copy(op, &plen);
        bool ok = txt && insert_range_content(doc, op->row, (uint32_t)op->col,
                                              txt, plen, &rows, &end_col);
        free(txt);
        if (!ok) return false;
        *new_row = op->caret_row_before;
        *new_col = op->caret_col_before;
        *ei = (BrdEditInfo){
            .row = op->row, .col = op->col, .delta_rows = rows,
            .delta_cols = (rows == 0) ? end_col - op->col : 0,
        };
        return true;
    }

    if (op->type == BRD_OP_INSERT_RANGE) {
        /* Undo of a bulk insert = delete the inserted range; its end is
         * reconstructed from the blob exactly like redo of a delete. */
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
        *ei = (BrdEditInfo){
            .row = op->row, .col = op->col, .delta_rows = -(int)n + 1,
            .delta_cols = (n == 1) ? -(int)last_len : 0,
        };
        return true;
    }

    if (op->type == BRD_OP_PREFIX_RANGE) {
        int n = op->row1 - op->row + 1;
        uint32_t plen = 0;
        uint8_t *txt = payload_copy(op, &plen);
        if (!op->prefix_insert && (!txt || plen < (uint32_t)(2 * n))) {
            free(txt);
            return false;
        }
        /* activate every row before the first change: gap creation is the
         * only fallible step and it must not interrupt a half-applied run */
        for (int r = op->row; r <= op->row1; r++) {
            if (!activate_line(doc, r)) {
                free(txt);
                return false;
            }
        }

        if (op->prefix_insert) {
            for (int r = op->row; r <= op->row1; r++) {
                BrdLine *line = brd_doc_line(doc, r);
                brd_gap_delete(line->gap, 0, 1);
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

        doc->content_version++;
        for (int i = 0; i < n; i++) {
            uint8_t cnt = op->prefix_insert ? 1 : txt[i];
            if (cnt) cells_bump(doc, op->row + i, 0);
        }
        free(txt);
        *new_row = op->caret_row_before;
        *new_col = op->caret_col_before;
        *ei = (BrdEditInfo){
            .row = op->row, .col = 0, .delta_rows = n - 1,
            .is_line_prefix = true,
        };
        if (op->prefix_insert) {
            ei->delta_cols = -1;
        } else {
            ei->line_deltas = (const int8_t *)*op->text_handle;
        }
        return true;
    }

    if (op->type == BRD_OP_REPLACE_SERIES) {
        uint32_t plen = 0;
        uint8_t *txt = payload_copy(op, &plen);
        bool ok = txt && apply_replace_series(doc, txt, plen, false);
        free(txt);
        if (!ok) return false;
        const uint8_t *pp = op->text_handle
                          ? (const uint8_t *)*op->text_handle : NULL;
        *new_row = op->caret_row_before;
        *new_col = op->caret_col_before;
        *ei = (BrdEditInfo){
            .row = op->row, .col = op->col,
            .is_series = true, .series_undo = true,
            .series = pp ? pp + 8 : NULL,
            .series_count = pp ? (int)series_get_u32(pp) : 0,
        };
        return true;
    }

    uint32_t plen = 0;
    uint8_t *txt = payload_copy(op, &plen);
    bool inserts = op->type == BRD_OP_DELETE_FWD
                || op->type == BRD_OP_DELETE_BACK;
    if (op->text_len && !txt) {
        /* without the payload neither the text nor its escape count can be
         * restored: keep the op, leave the document alone */
        return false;
    }

    if (!activate_line(doc, op->row)) {
        free(txt);
        return false;
    }

    uint32_t cells_before = brd_grid_line_cells(doc, op->row);

    BrdLine *line = brd_doc_line(doc, op->row);

    switch (op->type) {
    case BRD_OP_INSERT:
        brd_gap_delete(line->gap, (uint32_t)op->col, op->text_len);
        brd_gap_shrink(doc->pool, line->gap);
        escapes_sub(doc, count_escapes_in(txt, plen));
        break;
    case BRD_OP_DELETE_FWD:
    case BRD_OP_DELETE_BACK:
        if (txt) brd_gap_insert_bytes(doc->pool, line->gap,
                                      (uint32_t)op->col, txt, plen);
        escapes_add(doc, count_escapes_in(txt, plen));
        break;
    case BRD_OP_ENTER:
    case BRD_OP_MERGE:
    case BRD_OP_DELETE_RANGE:
    case BRD_OP_INSERT_RANGE:
    case BRD_OP_REPLACE_SERIES:
        break;   /* handled above; unreachable here */
    }
    doc->content_version++;
    uint32_t old_len = inserts ? 0 : op->text_len;
    uint32_t new_len = inserts ? plen : 0;
    bool exact = txt != NULL && (op->text_len == 0 || plen == op->text_len);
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
    free(txt);    *new_row = op->caret_row_before;
    *new_col = op->caret_col_before;

    *ei = (BrdEditInfo){
        .row        = op->row,
        .col        = op->col,
        .delta_rows = 0,
        .delta_cols = (op->type == BRD_OP_INSERT) ? -(int)op->text_len
                                                  : (int)op->text_len,
    };
    return true;
}

bool brd_doc_undo(BrdDoc *doc, BrdEditInfo *ei, int *new_row, int *new_col,
                  bool *out_more, BrdGroupRange *out_range, BrdOpSelSnap *out_pre)
{
    BrdUndoOp op;
    if (!brd_history_undo(&doc->hist, &op)) return false;
    if (!undo_apply(doc, &op, ei, new_row, new_col)) {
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

/* Apply one popped redo entry. Same contract as undo_apply. */
static bool redo_apply(BrdDoc *doc, const BrdUndoOp *op,
                       BrdEditInfo *ei, int *new_row, int *new_col)
{
    if (op->row < 0 || op->row >= doc->line_count) return false;

    if (op->type == BRD_OP_ENTER) {
        BrdEol head_eol = op->head_eol != BRD_EOL_NONE
                        ? op->head_eol : doc->paste_eol;
        if (!split_line_at(doc, op->row, op->col, head_eol)) return false;
        doc->content_version++;
        cells_bump(doc, op->row, 0);
        cells_bump(doc, op->row + 1, 0);
        *new_row = op->caret_row_after;
        *new_col = op->caret_col_after;
        *ei = (BrdEditInfo){
            .row = op->row, .col = op->col,
            .delta_rows = +1, .split_col = op->col,
        };
        return true;
    }

    if (op->type == BRD_OP_MERGE) {
        BrdLineBytes nb = brd_doc_line_bytes(doc, op->row + 1);
        uint32_t added  = nb.ptr ? cells_walk(nb.ptr, nb.len) : 0;
        if (!merge_lines_at(doc, op->row)) return false;
        doc->content_version++;
        cells_bump(doc, op->row, added);
        *new_row = op->caret_row_after;
        *new_col = op->caret_col_after;
        *ei = (BrdEditInfo){
            .row = op->row, .col = op->col,
            .delta_rows = -1, .split_col = op->col,
        };
        return true;
    }

    if (op->type == BRD_OP_INSERT_RANGE) {
        /* Redo = re-apply the blob in bulk. */
        uint32_t plen = 0;
        int rows = 0, end_col = 0;
        uint8_t *txt = payload_copy(op, &plen);
        bool ok = txt && insert_range_content(doc, op->row, (uint32_t)op->col,
                                              txt, plen, &rows, &end_col);
        free(txt);
        if (!ok) return false;
        *new_row = op->caret_row_after;
        *new_col = op->caret_col_after;
        *ei = (BrdEditInfo){
            .row = op->row, .col = op->col, .delta_rows = rows,
            .delta_cols = (rows == 0) ? end_col - op->col : 0,
        };
        return true;
    }

    if (op->type == BRD_OP_DELETE_RANGE) {
        /* Redo = re-delete the range reconstructed from the blob; a
         * single piece IS line r0's [c0, c1) — the end is col+len. */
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
        *ei = (BrdEditInfo){
            .row = op->row, .col = op->col, .delta_rows = -(int)n + 1,
            .delta_cols = (n == 1) ? -(int)last_len : 0,
        };
        return true;
    }

    if (op->type == BRD_OP_PREFIX_RANGE) {
        int n = op->row1 - op->row + 1;
        uint32_t plen = 0;
        uint8_t *txt = payload_copy(op, &plen);
        if (!op->prefix_insert && (!txt || plen < (uint32_t)(2 * n))) {
            free(txt);
            return false;
        }
        /* activate every row before the first change: gap creation is the
         * only fallible step and it must not interrupt a half-applied run */
        for (int r = op->row; r <= op->row1; r++) {
            if (!activate_line(doc, r)) {
                free(txt);
                return false;
            }
        }

        if (op->prefix_insert) {
            for (int r = op->row; r <= op->row1; r++) {
                BrdLine *line = brd_doc_line(doc, r);
                brd_gap_insert_bytes(doc->pool, line->gap, 0,
                                     (const uint8_t *)"\t", 1);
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

        doc->content_version++;
        for (int i = 0; i < n; i++) {
            uint8_t cnt = op->prefix_insert ? 1 : txt[i];
            if (cnt) cells_bump(doc, op->row + i, 0);
        }
        free(txt);
        *new_row = op->caret_row_after;
        *new_col = op->caret_col_after;
        *ei = (BrdEditInfo){
            .row = op->row, .col = 0, .delta_rows = n - 1,
            .is_line_prefix = true,
        };
        if (op->prefix_insert) {
            ei->delta_cols = 1;
        } else {
            const uint8_t *p = (const uint8_t *)*op->text_handle;
            ei->line_deltas = (const int8_t *)(p + n);
        }
        return true;
    }

    if (op->type == BRD_OP_REPLACE_SERIES) {
        uint32_t plen = 0;
        uint8_t *txt = payload_copy(op, &plen);
        bool ok = txt && apply_replace_series(doc, txt, plen, true);
        free(txt);
        if (!ok) return false;
        const uint8_t *pp = op->text_handle
                          ? (const uint8_t *)*op->text_handle : NULL;
        *new_row = op->caret_row_after;
        *new_col = op->caret_col_after;
        *ei = (BrdEditInfo){
            .row = op->row, .col = op->col,
            .is_series = true,
            .series = pp ? pp + 8 : NULL,
            .series_count = pp ? (int)series_get_u32(pp) : 0,
        };
        return true;
    }

    uint32_t plen = 0;
    uint8_t *txt = payload_copy(op, &plen);
    bool inserts = op->type == BRD_OP_INSERT;
    if (op->text_len && !txt) {
        /* without the payload neither the text nor its escape count can be
         * replayed: keep the op, leave the document alone */
        return false;
    }

    if (!activate_line(doc, op->row)) {
        free(txt);
        return false;
    }

    uint32_t cells_before = brd_grid_line_cells(doc, op->row);

    BrdLine *line = brd_doc_line(doc, op->row);

    switch (op->type) {
    case BRD_OP_INSERT:
        if (txt) brd_gap_insert_bytes(doc->pool, line->gap,
                                      (uint32_t)op->col, txt, plen);
        escapes_add(doc, count_escapes_in(txt, plen));
        break;
    case BRD_OP_DELETE_FWD:
    case BRD_OP_DELETE_BACK:
        brd_gap_delete(line->gap, (uint32_t)op->col, op->text_len);
        brd_gap_shrink(doc->pool, line->gap);
        escapes_sub(doc, count_escapes_in(txt, plen));
        break;
    case BRD_OP_ENTER:
    case BRD_OP_MERGE:
    case BRD_OP_DELETE_RANGE:
    case BRD_OP_INSERT_RANGE:
    case BRD_OP_REPLACE_SERIES:
        break;   /* handled above; unreachable here */
    }
    doc->content_version++;
    uint32_t old_len = inserts ? 0 : op->text_len;
    uint32_t new_len = inserts ? plen : 0;
    bool exact = txt != NULL && (op->text_len == 0 || plen == op->text_len);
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
    free(txt);    *new_row = op->caret_row_after;
    *new_col = op->caret_col_after;

    *ei = (BrdEditInfo){
        .row        = op->row,
        .col        = op->col,
        .delta_rows = 0,
        .delta_cols = (op->type == BRD_OP_INSERT) ? (int)op->text_len
                                                  : -(int)op->text_len,
    };
    return true;
}

bool brd_doc_redo(BrdDoc *doc, BrdEditInfo *ei, int *new_row, int *new_col,
                  bool *out_more, BrdGroupRange *out_range, BrdOpSelSnap *out_post)
{
    BrdUndoOp op;
    if (!brd_history_redo(&doc->hist, &op)) return false;
    if (!redo_apply(doc, &op, ei, new_row, new_col)) {
        /* as in undo: a failed apply returns the op to the redo stack */
        brd_history_redo_restore(&doc->hist);
        return false;
    }
    if (out_post) *out_post = op.post_sel;
    if (out_more) *out_more = !brd_history_redo_group_boundary(&doc->hist);
    fill_range_out(&op, out_range);
    return true;
}

/* ── text extraction ───────────────────────────────────────────────── */

static uint32_t eol_units(BrdEol eol)
{
    switch (eol) {
    case BRD_EOL_CRLF: return 2;
    case BRD_EOL_CR:
    case BRD_EOL_LF:   return 1;
    default:           return 0;
    }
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
