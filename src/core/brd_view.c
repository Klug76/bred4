#include "brd_view.h"
#include "brd_alloc.h"
#include "brd_grid.h"
#include "brd_oom.h"
#include <stdlib.h>
#include <string.h>

BrdEditInfo brd_ei_single(int row, int col, int delta_rows, int delta_cols,
                          int split_col)
{
    BrdEditInfo ei = {
        .row = row, .col = col,
        .delta_rows = delta_rows, .delta_cols = delta_cols,
        .split_col = split_col,
        .kind = BRD_EI_SINGLE,
    };
    return ei;
}

BrdEditInfo brd_ei_single_len(int row, int col, int delta_rows,
                              int delta_cols, int split_col,
                              uint32_t old_len, uint32_t new_len)
{
    BrdEditInfo ei = brd_ei_single(row, col, delta_rows, delta_cols,
                                   split_col);
    ei.range_len_known = true;
    ei.range_old_len = old_len;
    ei.range_new_len = new_len;
    return ei;
}

BrdEditInfo brd_ei_range(int r0, int c0, int r1, int c1, bool is_insert)
{
    BrdEditInfo ei = {
        .row = r0, .col = c0,
        .delta_rows = is_insert ? (r1 - r0) : -(r1 - r0),
        .delta_cols = is_insert ? 1 : -1,
        .split_col = c1,
        .is_range = true,
        .kind = BRD_EI_RANGE,
    };
    return ei;
}

BrdEditInfo brd_ei_range_len(int r0, int c0, int r1, int c1,
                             bool is_insert, uint32_t old_len,
                             uint32_t new_len)
{
    BrdEditInfo ei = brd_ei_range(r0, c0, r1, c1, is_insert);
    ei.range_len_known = true;
    ei.range_old_len = old_len;
    ei.range_new_len = new_len;
    return ei;
}

BrdEditInfo brd_ei_prefix(int row, int span, int delta_cols,
                          const int8_t *line_deltas)
{
    BrdEditInfo ei = {
        .row = row, .col = 0,
        .delta_rows = span,
        .delta_cols = delta_cols,
        .is_line_prefix = true,
        .line_deltas = line_deltas,
        .kind = BRD_EI_PREFIX,
    };
    return ei;
}

BrdEditInfo brd_ei_series(int row, int col, int count,
                          const uint8_t *series, bool undo)
{
    BrdEditInfo ei = {
        .row = row, .col = col,
        .is_series = true, .series_undo = undo,
        .series = series, .series_count = count,
        .kind = BRD_EI_SERIES,
    };
    return ei;
}

BrdEditInfo brd_ei_block(int row, int col, int delta_rows, int count,
                         const uint8_t *runs, bool undo)
{
    BrdEditInfo ei = {
        .row = row, .col = col, .delta_rows = delta_rows,
        .is_block = true, .block_undo = undo,
        .block_runs = runs, .block_run_count = count,
        .kind = BRD_EI_BLOCK,
    };
    return ei;
}

/* Bytes of the pool-backed parts of `ei`; SIZE_MAX when the description is
 * inconsistent (the debug contract check rejects those separately). */
static size_t ei_pin_bytes(const BrdEditInfo *ei)
{
    uint64_t n = 0;
    if (ei->is_series) {
        if (ei->series_count < 0) return SIZE_MAX;
        if (ei->series_count > 0) {
            if (!ei->series) return SIZE_MAX;
            n += (uint64_t)ei->series_count * SERIES_QUAD_BYTES;
        }
    }
    if (ei->is_block) {
        if (ei->block_run_count < 0) return SIZE_MAX;
        if (ei->block_run_count > 0) {
            if (!ei->block_runs) return SIZE_MAX;
            n += (uint64_t)ei->block_run_count * BLOCK_RUN_BYTES;
        }
    }
    if (ei->is_line_prefix && ei->line_deltas) {
        if (ei->delta_rows < 0) return SIZE_MAX;
        n += (uint64_t)ei->delta_rows + 1;
    }
    return n > SIZE_MAX ? SIZE_MAX : (size_t)n;
}

static void ei_pin_copy(BrdEditInfo *ei, uint8_t *dst)
{
    if (ei->is_series && ei->series_count > 0) {
        size_t bytes = (size_t)ei->series_count * SERIES_QUAD_BYTES;
        memcpy(dst, ei->series, bytes);
        ei->series = dst;
        dst += bytes;
    }
    if (ei->is_block && ei->block_run_count > 0) {
        size_t bytes = (size_t)ei->block_run_count * BLOCK_RUN_BYTES;
        memcpy(dst, ei->block_runs, bytes);
        ei->block_runs = dst;
        dst += bytes;
    }
    if (ei->is_line_prefix && ei->line_deltas) {
        size_t bytes = (size_t)ei->delta_rows + 1;
        memcpy(dst, ei->line_deltas, bytes);
        ei->line_deltas = (const int8_t *)dst;
    }
}

bool brd_ei_arena_init(BrdEiArena *a, size_t bytes)
{
    if (!a) return false;
    memset(a, 0, sizeof *a);
    if (bytes == 0) return true;
    a->buf = (uint8_t *)brd_malloc(bytes);
    if (!a->buf) {
        brd_oom_report("malloc", "brd_view.ei_arena", bytes, NULL);
        return false;
    }
    a->cap = bytes;
    return true;
}

bool brd_ei_arena_pin(BrdEiArena *a, BrdEditInfo *ei)
{
    if (!a || !ei) return false;
    size_t bytes = ei_pin_bytes(ei);
    if (bytes == SIZE_MAX) return false;
    if (bytes == 0) return true;
    if (bytes > a->cap - a->used) return false;
    ei_pin_copy(ei, a->buf + a->used);
    a->used += bytes;
    return true;
}

void brd_ei_arena_free(BrdEiArena *a)
{
    if (!a) return;
    free(a->buf);
    memset(a, 0, sizeof *a);
}

bool brd_ei_pin(BrdEditInfo *ei, uint8_t **owned)
{
    if (!ei || !owned) return false;
    *owned = NULL;
    size_t bytes = ei_pin_bytes(ei);
    if (bytes == SIZE_MAX) return false;
    if (bytes == 0) return true;
    uint8_t *p = (uint8_t *)brd_malloc(bytes);
    if (!p) {
        brd_oom_report("malloc", "brd_view.ei_pin", bytes, NULL);
        return false;
    }
    ei_pin_copy(ei, p);
    *owned = p;
    return true;
}

void brd_ei_unpin(uint8_t *owned)
{
    free(owned);
}

static int ei_family(const BrdEditInfo *ei)
{
    return (ei->is_range ? 1 : 0)
         + (ei->is_line_prefix ? 1 : 0)
         + (ei->is_series ? 1 : 0)
         + (ei->is_block ? 1 : 0);
}

static bool ei_kind_matches(const BrdEditInfo *ei)
{
    switch (ei->kind) {
    case BRD_EI_LEGACY:
        return ei_family(ei) <= 1;
    case BRD_EI_SINGLE:
        return ei_family(ei) == 0;
    case BRD_EI_RANGE:
        return ei->is_range && ei_family(ei) == 1;
    case BRD_EI_PREFIX:
        return ei->is_line_prefix && ei_family(ei) == 1;
    case BRD_EI_SERIES:
        return ei->is_series && ei_family(ei) == 1;
    case BRD_EI_BLOCK:
        return ei->is_block && ei_family(ei) == 1;
    default:
        return false;
    }
}

bool brd_edit_info_valid(const BrdEditInfo *ei)
{
    int steps = 0;
    for (; ei; ei = ei->next) {
        if (++steps > 64) return false;
        if (!ei_kind_matches(ei)) return false;
        if (ei->range_len_known
            && (ei->is_line_prefix || ei->is_series || ei->is_block))
            return false;
        if (ei->line_deltas && !ei->is_line_prefix) return false;
        if (ei->is_series) {
            if (ei->series_count < 0) return false;
            if (ei->series_count > 0 && !ei->series) return false;
        }
        if (ei->is_block) {
            if (ei->block_run_count < 0) return false;
            if (ei->block_run_count > 0 && !ei->block_runs) return false;
        }
    }
    return steps > 0;
}

bool brd_view_point_le(int r0, int c0, int r1, int c1)
{
    return r0 < r1 || (r0 == r1 && c0 <= c1);
}

void brd_view_clear_selection(BrdView *v)
{
    v->sel_mode      = BRD_SEL_NONE;
    v->has_selection = false;
}

void brd_view_assign(BrdView *dst, const BrdView *src, bool keep_display)
{
    BrdDoc  *doc       = dst->doc;
    bool     show_inv  = dst->show_invisibles;
    bool     blink     = dst->caret_visible;
    bool     overwrite = dst->overwrite;
    bool     crosshair = dst->show_crosshair;
    bool     wrap      = dst->wrap;
    BrdWrap *wstate    = dst->wrap_state;
    bool     vspace    = dst->vspace;

    *dst = *src;
    if (!keep_display) return;
    dst->doc             = doc;
    dst->show_invisibles = show_inv;
    dst->caret_visible   = blink;
    dst->overwrite       = overwrite;
    dst->show_crosshair  = crosshair;
    dst->wrap            = wrap;
    dst->wrap_state      = wstate;
    dst->vspace          = vspace;
}

void brd_view_set_stream(BrdView *v, int arow, int acol, int brow, int bcol)
{
    if (arow == brow && acol == bcol) {
        brd_view_clear_selection(v);
        return;
    }
    if (brd_view_point_le(arow, acol, brow, bcol)) {
        v->sel_row0 = arow; v->sel_col0 = acol;
        v->sel_row1 = brow; v->sel_col1 = bcol;
    } else {
        v->sel_row0 = brow; v->sel_col0 = bcol;
        v->sel_row1 = arow; v->sel_col1 = acol;
    }
    v->sel_mode      = BRD_SEL_STREAM;
    v->has_selection = true;
}

void brd_view_set_block(BrdView *v, int r0, int c0, int r1, int c1)
{
    if (r0 == r1 && c0 == c1) {
        brd_view_clear_selection(v);
        return;
    }
    if (r0 > r1) { int t = r0; r0 = r1; r1 = t; }
    if (c0 > c1) { int t = c0; c0 = c1; c1 = t; }
    v->blk_r0 = r0; v->blk_c0 = c0;
    v->blk_r1 = r1; v->blk_c1 = c1;
    v->sel_mode      = BRD_SEL_BLOCK;
    v->has_selection = true;
}

void brd_view_shift_rows(BrdView *v, int r0, int r1, const int8_t *deltas)
{
    if (!v || !deltas || r0 > r1) return;
    int32_t  rows[3] = { v->caret_row, v->sel_row0, v->sel_row1 };
    int32_t *cols[3] = { &v->caret_col, &v->sel_col0, &v->sel_col1 };
    for (int i = 0; i < 3; i++) {
        if (rows[i] < r0 || rows[i] > r1) continue;
        int32_t c = *cols[i] + deltas[rows[i] - r0];
        if (c < 0) c = 0;
        if (v->doc) {
            int32_t len = (int32_t)brd_doc_line_len(v->doc, rows[i]);
            if (c > len) c = len;
        }
        *cols[i] = c;
    }
    v->caret_cell = -1;
}

/* Series quads are {row, col_before, old_len, new_len, col_after} u32 LE
 * values packed into a byte payload (see brd_series.h). */

static int series_row_lo(const BrdEditInfo *ei, int32_t r)
{
    int lo = 0, hi = ei->series_count;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if ((int32_t)brd_edit_series_u32(ei, mid, SERIES_I_ROW) < r)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static int series_row_hi(const BrdEditInfo *ei, int32_t r)
{
    int lo = 0, hi = ei->series_count;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if ((int32_t)brd_edit_series_u32(ei, mid, SERIES_I_ROW) <= r)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

/* Where a point (sr,sc) lands after the edit `ei` describes. Mirrors
 * edit_adjust_cursor of the split prototype: a single-line edit shifts
 * columns to the right of the edit point (clamping into the edit point,
 * which absorbs positions inside the deleted span); a split moves the
 * tail corner down, a merge folds it up; a range collapses its interior
 * onto the range start and shifts the far edge by the (row,split_col)
 * column. Delete and insert range formulas are exact inverses of each
 * other. */
static void apply_edit_point(int32_t sr, int32_t sc,
                             const BrdEditInfo *ei,
                             int32_t *nr, int32_t *nc)
{
    *nr = sr;
    *nc = sc;
    if (ei->is_block) {
        int32_t shift = 0;
        for (int i = 0; i < ei->block_run_count; i++) {
            int32_t row = (int32_t)brd_edit_block_u32(ei, i, BLOCK_I_ROW);
            int32_t old_n =
                (int32_t)brd_edit_block_u32(ei, i, BLOCK_I_OLD_COUNT);
            int32_t new_n =
                (int32_t)brd_edit_block_u32(ei, i, BLOCK_I_NEW_COUNT);
            int32_t col =
                (int32_t)brd_edit_block_u32(ei, i, BLOCK_I_FIRST_COL);
            int32_t start = row + shift;
            int32_t span  = ei->block_undo ? new_n : old_n;
            int32_t base  = ei->block_undo ? start : row;
            if (sr < base) {
                *nr = sr + (ei->block_undo ? -shift : shift);
                return;
            }
            if (sr < base + span) {
                *nr = start;
                *nc = col;
                return;
            }
            shift += new_n - old_n;
        }
        *nr = sr + (ei->block_undo ? -shift : shift);
        return;
    }
    if (ei->is_series) {
        int lo = series_row_lo(ei, sr);
        int hi = series_row_hi(ei, sr);
        int32_t delta = 0;
        for (int i = lo; i < hi; i++) {
            uint32_t old_len = brd_edit_series_u32(
                ei, i, ei->series_undo ? SERIES_I_NEW_LEN : SERIES_I_OLD_LEN);
            uint32_t new_len = brd_edit_series_u32(
                ei, i, ei->series_undo ? SERIES_I_OLD_LEN : SERIES_I_NEW_LEN);
            uint32_t at      = brd_edit_series_u32(
                ei, i, ei->series_undo ? SERIES_I_COL_AFTER : SERIES_I_COL);
            if (sc >= (int32_t)(at + old_len)) {
                delta += (int32_t)new_len - (int32_t)old_len;
                continue;
            }
            if (sc <= (int32_t)at) break;
            /* inside the replaced span: clamp into the replacement */
            uint32_t off = (uint32_t)sc - at;
            *nc = (int32_t)(at + (off < new_len ? off : new_len)) + delta;
            return;
        }
        *nc = sc + delta;
        return;
    }
    if (ei->is_line_prefix) {
        int far = ei->row + ei->delta_rows;
        if (sr >= ei->row && sr <= far) {
            int d = ei->line_deltas ? ei->line_deltas[sr - ei->row]
                                    : ei->delta_cols;
            *nc = sc + d;
        }
        return;
    }
    if (!ei->is_range && ei->delta_rows == 0) {
        if (sr == ei->row && sc > ei->col) {
            *nc = sc + ei->delta_cols;
            if (*nc < ei->col) *nc = ei->col;
        }
        return;
    }
    if (ei->is_range) {
        /* a zero-row range is a same-line replace; its direction is told
         * only by the sign of delta_cols (brd_doc_delete_range keeps it
         * negative on a same-line range, insert_block never makes it
         * negative) */
        if (ei->delta_rows < 0 || (ei->delta_rows == 0 && ei->delta_cols < 0)) {
            /* DELETE: (row,col)..(far_row,split_col) collapses onto
             * (row,col); far_row = row - delta_rows. */
            int far_row = ei->row - ei->delta_rows;
            if (sr < ei->row || (sr == ei->row && sc <= ei->col))
                return;
            if (sr > far_row) {
                *nr = sr + ei->delta_rows;
                return;
            }
            if (sr == far_row && sc >= ei->split_col) {
                *nr = ei->row;
                *nc = ei->col + (sc - ei->split_col);
                return;
            }
            *nr = ei->row;
            *nc = ei->col;
            return;
        }
        /* INSERT: content at (row,col) pushes the old tail of ei->row
         * out to (far_row,split_col); far_row = row + delta_rows. */
        int far_row = ei->row + ei->delta_rows;
        if (sr < ei->row || (sr == ei->row && sc < ei->col))
            return;
        if (sr == ei->row) {
            *nr = far_row;
            *nc = ei->split_col + (sc - ei->col);
            return;
        }
        *nr = sr + ei->delta_rows;
        return;
    }
    if (ei->delta_rows > 0) {
        /* Split (Enter): columns >= split_col move to row + delta_rows. */
        if (sr > ei->row) {
            *nr = sr + ei->delta_rows;
        } else if (sr == ei->row && sc >= ei->split_col) {
            *nr = ei->row + ei->delta_rows;
            *nc = sc - ei->split_col;
        }
        return;
    }
    /* Merge: line ei->row + 1 folded back into ei->row at split_col. */
    if (sr > ei->row + 1) {
        *nr = sr + ei->delta_rows;
    } else if (sr == ei->row + 1) {
        *nr = ei->row;
        *nc = sc + ei->split_col;
    }
}

static void clamp_point(BrdDoc *doc, int32_t *row, int32_t *col)
{
    if (*row < 0) *row = 0;
    if (*row >= doc->line_count) *row = doc->line_count - 1;
    int len = (int)brd_doc_line_len(doc, *row);
    if (*col < 0) *col = 0;
    if (*col > len) *col = len;
}

void brd_view_apply_edit_point(BrdView *v, const BrdEditInfo *ei,
                               int32_t *row, int32_t *col)
{
    if (!v || !ei || !row || !col) return;
#if FLO_DEBUG_MODE > 0
    if (!brd_edit_info_valid(ei)) abort();
#endif
    int32_t nr = *row, nc = *col;
    for (const BrdEditInfo *e = ei; e; e = e->next)
        apply_edit_point(nr, nc, e, &nr, &nc);
    if (v->doc) {
        clamp_point(v->doc, &nr, &nc);
        nc = (int32_t)brd_doc_join_col(v->doc, nr, (uint32_t)nc);
    }
    *row = nr;
    *col = nc;
}

/* Whether a step changes the content of `row` (a pure row shift does not). */
static bool edit_touches_row(const BrdEditInfo *e, int row)
{
    if (e->is_block) {
        int32_t shift = 0;
        for (int i = 0; i < e->block_run_count; i++) {
            int32_t r = (int32_t)brd_edit_block_u32(e, i, BLOCK_I_ROW);
            int32_t old_n =
                (int32_t)brd_edit_block_u32(e, i, BLOCK_I_OLD_COUNT);
            int32_t new_n =
                (int32_t)brd_edit_block_u32(e, i, BLOCK_I_NEW_COUNT);
            int32_t start = e->block_undo ? r + shift : r;
            int32_t span  = e->block_undo ? new_n : old_n;
            if (row >= start && row < start + span) return true;
            shift += new_n - old_n;
        }
        return false;
    }
    if (e->is_series) {
        for (int i = 0; i < e->series_count; i++)
            if ((int)brd_edit_series_u32(e, i, 0) == row) return true;
        return false;
    }
    if (e->is_line_prefix)
        return row >= e->row && row <= e->row + e->delta_rows;
    if (row == e->row) return true;
    return e->delta_rows < 0 && row > e->row
        && row <= e->row - e->delta_rows;
}

/* set_caret keeps every created caret inside the document; the sibling's
 * caret is never set_caret-ed though — the collapsed range start can sit
 * past a line_count that just shrank, so apply clamps the same way. A
 * transaction may arrive as a chain of steps (delete selection + insert);
 * points are mapped through every step and clamped only at the end, so an
 * intermediate step never trims a column against a row that the next
 * step is about to move. */
void brd_view_apply_edit(BrdView *v, const BrdEditInfo *ei)
{
    if (!v || !ei) return;   /* doc may be NULL: clamps are skipped then */
#if FLO_DEBUG_MODE > 0
    if (!brd_edit_info_valid(ei)) abort();
#endif

    bool cell_first = v->sel_mode != BRD_SEL_BLOCK
                   && v->vspace && !v->wrap && v->caret_cell >= 0;
    bool virtual_caret = cell_first && v->caret_voff > 0;
    int32_t voff = v->caret_voff;
    int32_t old_cell = v->caret_cell;
    bool row_touched = false;
    if (cell_first && !virtual_caret) {
        for (const BrdEditInfo *e = ei; e; e = e->next)
            if (edit_touches_row(e, v->caret_row)) {
                row_touched = true;
                break;
            }
    }

    int32_t nr = v->caret_row, nc = v->caret_col;
    for (const BrdEditInfo *e = ei; e; e = e->next)
        apply_edit_point(nr, nc, e, &nr, &nc);
    if (v->doc) {
        clamp_point(v->doc, &nr, &nc);
        nc = (int32_t)brd_doc_join_col(v->doc, nr, (uint32_t)nc);
    }
    v->caret_row = nr;
    v->caret_col = nc;
    if (virtual_caret && v->doc) {
        uint32_t cells = 0;
        v->caret_col = (int32_t)brd_doc_line_len(v->doc, nr);
        if (brd_grid_line_cells_bounded(v->doc, nr, BRD_GRID_MARK_CELLS,
                                        &cells))
            v->caret_cell = (int32_t)cells + voff;
        else
            v->caret_cell = old_cell;
        v->caret_voff = voff;
    } else if (cell_first && !row_touched) {
        v->caret_cell = old_cell;
        v->caret_voff = 0;
    } else {
        v->caret_cell = -1;
        v->caret_voff = 0;
    }

    if (v->sel_mode == BRD_SEL_BLOCK) {
        brd_view_clear_selection(v);
        v->caret_cell = -1;
        v->caret_voff = 0;
        return;
    }
    if (!v->has_selection) return;

    int32_t r0 = v->sel_row0, c0 = v->sel_col0;
    int32_t r1 = v->sel_row1, c1 = v->sel_col1;
    for (const BrdEditInfo *e = ei; e; e = e->next) {
        apply_edit_point(r0, c0, e, &r0, &c0);
        apply_edit_point(r1, c1, e, &r1, &c1);
    }
    if (v->doc) {
        clamp_point(v->doc, &r0, &c0);
        clamp_point(v->doc, &r1, &c1);
        c0 = (int32_t)brd_doc_join_col(v->doc, r0, (uint32_t)c0);
        c1 = (int32_t)brd_doc_join_col(v->doc, r1, (uint32_t)c1);
    }
    if (r0 == r1 && c0 == c1) {
        /* the span was eaten whole; a partially-eaten live flag is
         * forbidden (stale coordinates are an AV risk) */
        brd_view_clear_selection(v);
        return;
    }
    v->sel_row0 = r0;
    v->sel_col0 = c0;
    v->sel_row1 = r1;
    v->sel_col1 = c1;
}
