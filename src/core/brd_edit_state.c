#include "brd_edit_state.h"
#include "brd_bracket.h"
#include "brd_cluster.h"
#include "brd_grid.h"
#include "brd_oom.h"
#include "brd_word.h"
#include "lex/brd_lex.h"

#include <stdlib.h>
#include <string.h>

/* Portable editing state machine, ported from the Win32 layer
 * (win_edit_move.c, caret/goal/scroll/reveal of win_edit_view.c). The
 * renderer-vtable seams are replaced: cluster steps go through
 * brd_doc_col_step / the deriv map, viewport sizes arrive as arguments,
 * the platform notifications become the BrdEditEnv callbacks. */

#define ES_V_SCROLL_MARGIN_ROWS 3
#define ES_H_SCROLL_MARGIN_CELLS 4
#define ES_UNDO_SEAL_US (1500u * 1000u)   /* win UNDO_SEAL_MS */
#define ES_ENTER_INDENT_COPY_MAX 4096u

/* ── small helpers ──────────────────────────────────────────────────── */

static bool wrap_on(BrdEditState *st)
{
    return st->view.wrap && st->view.wrap_state != NULL;
}

static int line_len_of(BrdEditState *st, int row)
{
    BrdView *v = &st->view;
    if (row < 0 || row >= v->doc->line_count) return 0;
    return (int)brd_doc_line_len(v->doc, row);
}

static uint32_t edit_cell_of_col(BrdEditState *st, int row, uint32_t col)
{
    BrdView *v = &st->view;
    uint32_t cell = 0;
    if (wrap_on(st)
        && brd_wrap_byte_cell(v->wrap_state, v->doc, row, col, &cell))
        return cell;
    return brd_grid_cell_of_col(v->doc, row, col);
}

static uint32_t wrap_caret_cell(BrdEditState *st)
{
    BrdView *v = &st->view;
    return v->sel_mode == BRD_SEL_BLOCK
        ? (v->caret_cell > 0 ? (uint32_t)v->caret_cell : 0u)
        : edit_cell_of_col(st, v->caret_row, (uint32_t)v->caret_col);
}

static uint64_t wrap_caret_visual(BrdEditState *st)
{
    BrdView *v = &st->view;
    BrdWrapAffinity aff = v->caret_affinity == BRD_WRAP_AFFINITY_END
        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
    return brd_wrap_cell_to_visual(v->wrap_state, v->doc, v->caret_row,
                                   wrap_caret_cell(st), aff);
}

/* Visual cell -> byte column of the goal on row `row`; -1 on conversion
 * failure keeps the caller's column in place. */
static int col_of_cell(BrdEditState *st, int row, int32_t cell)
{
    BrdView *v = &st->view;
    uint32_t col = UINT32_MAX;
    if (!(wrap_on(st) && cell > 0
          && brd_wrap_cell_col(v->wrap_state, v->doc, row,
                               (uint32_t)cell, &col)))
        col = brd_grid_col_of_cell(v->doc, row, cell);
    return col == UINT32_MAX ? -1 : (int)col;
}

/* brd_grid_col_step over the deriv entries of a wrap-row window (the
 * renderer copies the entries into pixel spans; a byte step does not
 * need the pixel fields). Mirrors span_le: last entry at or before col. */
static uint32_t es_entry_step(const BrdCmapEntry *c, uint32_t count,
                              uint32_t line_len, uint32_t col, int dir)
{
    if (count == 0) return col;
    uint32_t lo = 0, hi = count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (c[mid].byte_off <= col) lo = mid + 1;
        else                        hi = mid;
    }
    if (dir > 0) {
        if (col >= line_len) return line_len;
        if (lo == 0) return col;
        uint32_t end = c[lo - 1].byte_off + c[lo - 1].byte_len;
        return end > col ? end : col;
    }
    if (col == 0) return 0;
    if (col >= line_len) return c[count - 1].byte_off;
    if (c[lo - 1].byte_off == col)
        return lo > 1 ? c[lo - 2].byte_off : 0;
    return c[lo - 1].byte_off;
}

/* One cluster step from `col`; doc-level under no wrap, wrap-row slice
 * under wrap (port of the d2d renderer seam). */
static uint32_t col_step_portable(BrdEditState *st, int row, uint32_t col,
                                  int dir)
{
    BrdView *v = &st->view;
    if (!wrap_on(st))
        return brd_doc_col_step(v->doc, row, col, dir);

    /* resolve the row the caret is DISPLAYED on: at a break with END
     * affinity that is the row above (the wrap point is its end) */
    uint32_t cell = edit_cell_of_col(st, row, col);
    BrdWrapAffinity aff = v->caret_affinity == BRD_WRAP_AFFINITY_END
        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
    uint32_t rrow = brd_wrap_row_of_cell(v->wrap_state, v->doc, row,
                                         cell, aff);
    uint64_t vrow = brd_wrap_line_first_row(v->wrap_state, row) + rrow;
    BrdWrapRow wr;
    if (!brd_wrap_visual_to_row(v->wrap_state, v->doc, (int64_t)vrow, &wr))
        return col;
    /* a step left from a continuation row's first cluster belongs to the
     * previous row: the row slice alone cannot see it */
    if (dir < 0 && col == wr.start_byte && wr.start_cell > 0) {
        BrdDeriv *d = brd_grid_ensure_map(v->doc, row,
                                          wr.start_cell - 1u, 1u);
        uint32_t b = d ? brd_grid_cell_to_byte(d, wr.start_cell - 1u)
                       : UINT32_MAX;
        if (b != UINT32_MAX) return b;
    }
    BrdDeriv *d = brd_grid_ensure_map(v->doc, row, wr.start_cell,
                                      wr.end_cell - wr.start_cell);
    if (!d || d->count == 0) return col;
    /* short lines keep a whole-line map: reduce the entries to the
     * wrap-row window before stepping */
    uint32_t lo = 0, hi = d->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (d->clusters[mid].first_cell < wr.start_cell) lo = mid + 1;
        else                                            hi = mid;
    }
    uint32_t first = lo;
    hi = d->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (d->clusters[mid].first_cell < wr.end_cell) lo = mid + 1;
        else                                           hi = mid;
    }
    return es_entry_step(d->clusters + first, lo - first, wr.end_byte,
                         col, dir);
}

/* ── bracket pairs (T7) ─────────────────────────────────────────────── */

static bool es_bracket_lex_kind(void *ctx, int32_t row, uint32_t col,
                                BrdBracketLexKind *kind)
{
    uint8_t k = BRD_LEX_K_PLAIN;
    if (!brd_lex_span_kind_best((BrdDoc *)ctx, row, col, &k)) return false;
    switch (k) {
    case BRD_LEX_K_STRING:  *kind = BRD_BRACKET_LEX_STRING; break;
    case BRD_LEX_K_COMMENT: *kind = BRD_BRACKET_LEX_COMMENT; break;
    default:                *kind = BRD_BRACKET_LEX_PLAIN; break;
    }
    return true;
}

static void bracket_refresh(BrdEditState *st)
{
    BrdView *v = &st->view;
    if (!v->doc) {
        v->brk_kind = 0;
        return;
    }
    uint32_t lex_gen = brd_lex_gen(v->doc);
    if (st->brk_doc_id == v->doc->doc_id
        && st->brk_version == v->doc->content_version
        && st->brk_lex_gen == lex_gen
        && st->brk_row == v->caret_row
        && st->brk_col == v->caret_col)
        return;
    v->brk_kind = 0;
    st->brk_doc_id  = v->doc->doc_id;
    st->brk_version = v->doc->content_version;
    st->brk_row     = v->caret_row;
    st->brk_col     = v->caret_col;

    BrdBracketLex lex = { es_bracket_lex_kind, v->doc };
    BrdBracketOpts opts = { .lang = brd_lex_lang(v->doc), .lex = &lex };
    BrdBracketMatch m;
    if (brd_bracket_match(v->doc, v->caret_row, (uint32_t)v->caret_col,
                          &opts, &m)) {
        v->brk_kind = m.kind;
        v->brk_row0 = m.row0;
        v->brk_col0 = (int32_t)m.col0;
        v->brk_len0 = m.len0;
        v->brk_row1 = m.row1;
        v->brk_col1 = (int32_t)m.col1;
        v->brk_len1 = m.len1;
    }
    st->brk_lex_gen = brd_lex_gen(v->doc);
}

/* ── caret / goal ───────────────────────────────────────────────────── */

static void goal_of_caret(BrdEditState *st);

static void goal_of_caret_impl(BrdEditState *st)
{
    BrdView *v = &st->view;
    if (v->sel_mode == BRD_SEL_BLOCK) {
        st->goal_cell = v->caret_cell;
        return;
    }
    if (!v->doc) return;

    if (!wrap_on(st) && v->caret_cell >= 0) {
        st->goal_cell = v->caret_cell;
        return;
    }
    uint32_t cell = edit_cell_of_col(st, v->caret_row,
                                     (uint32_t)v->caret_col);
    if (wrap_on(st)) {
        /* the sticky goal is a screen column (offset from the visual
         * row start), so Up/Down keep it across continuation rows */
        BrdWrapAffinity aff = v->caret_affinity == BRD_WRAP_AFFINITY_END
            ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
        uint32_t rrow = brd_wrap_row_of_cell(v->wrap_state, v->doc,
                                             v->caret_row, cell, aff);
        uint64_t vrow = brd_wrap_line_first_row(v->wrap_state,
                                                v->caret_row) + rrow;
        BrdWrapRow wr;
        if (brd_wrap_visual_to_row(v->wrap_state, v->doc, (int64_t)vrow,
                                   &wr)) {
            st->goal_cell = (int32_t)cell - (int32_t)wr.start_cell;
            st->goal_width = brd_wrap_width(v->wrap_state);
            return;
        }
    }
    st->goal_cell = (int32_t)cell;
}

static void goal_of_caret(BrdEditState *st)
{
    goal_of_caret_impl(st);
}

/* The wrap goal is a screen column of the row layout, and a width change
 * moves every row start: re-derive it on the first vertical move after
 * the change instead of measuring the caret line on every resize step. */
static void goal_sync_layout(BrdEditState *st)
{
    BrdView *v = &st->view;
    if (!wrap_on(st) || !v->wrap_state) return;
    if (st->goal_width == brd_wrap_width(v->wrap_state)) return;
    goal_of_caret(st);
}

void brd_edit_set_caret(BrdEditState *st, int row, int col, bool update_goal)
{
    BrdView *v = &st->view;
    if (!v->doc) return;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    if (row < 0) row = 0;
    int len = (int)brd_doc_line_len(v->doc, row);
    if (col < 0) col = 0;
    if (col > len) col = len;
    /* an edit can leave a joining codepoint right after the caret: the
     * byte position is no longer a cluster boundary, move past the
     * merged cluster */
    if (col > 0 && col < len)
        col = (int)brd_doc_join_col(v->doc, row, (uint32_t)col);
    v->caret_row  = row;
    v->caret_col  = col;
    v->caret_cell = -1;
    v->caret_voff = 0;
    if (update_goal) goal_of_caret(st);
    bracket_refresh(st);
}

/* Position the caret by CELL, allowing positions past EOL: the byte
 * column stays clamped to the line, and caret_voff remembers how far
 * the cell sits beyond the line's own cells. A cell inside the text
 * resolves back to a byte column through col_of_cell (unless the
 * caller supplies one). */
void brd_edit_set_caret_cell(BrdEditState *st, int row, int32_t cell,
                             int byte_col, bool update_goal)
{
    BrdView *v = &st->view;
    if (!v->doc) return;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    if (row < 0) row = 0;
    int len = (int)brd_doc_line_len(v->doc, row);
    if (cell < 0) cell = 0;

    uint32_t cells_u = 0;
    int32_t cells = 0;
    if (brd_grid_line_cells_bounded(v->doc, row, BRD_GRID_MARK_CELLS,
                                    &cells_u))
        cells = (int32_t)cells_u;
    else if (row == v->caret_row && v->caret_cell >= 0)
        cells = v->caret_cell - v->caret_voff;
    else if (byte_col >= 0 && byte_col < len)
        cells = cell + 1;
    else
        cells = cell;

    bool keep_cell = v->vspace && !wrap_on(st);
    if (cell < cells) {
        if (!keep_cell) {
            int col = byte_col;
            if (col < 0 || col > len) col = col_of_cell(st, row, cell);
            brd_edit_set_caret(st, row, col < 0 ? len : col, update_goal);
            return;
        }
        if (byte_col < 0 || byte_col > len)
            byte_col = col_of_cell(st, row, cell);
        if (byte_col < 0) byte_col = len;
    } else if (byte_col < 0 || byte_col > len) {
        byte_col = len;
    }
    v->caret_row  = row;
    v->caret_col  = byte_col;
    v->caret_cell = cell;
    v->caret_voff = cell > cells ? cell - cells : 0;
    v->caret_affinity = BRD_WRAP_AFFINITY_START;
    if (update_goal) goal_of_caret(st);
    bracket_refresh(st);
}

/* ── scroll ─────────────────────────────────────────────────────────── */

static int32_t max_scroll_v(BrdEditState *st, const BrdEditViewport *vp)
{
    int64_t max_v;
    if (wrap_on(st)) {
        max_v = (int64_t)brd_wrap_total_rows(st->view.wrap_state)
              - vp->rows;
    } else {
        max_v = (int64_t)st->view.doc->line_count - vp->rows;
    }
    if (max_v > 0) max_v += ES_V_SCROLL_MARGIN_ROWS;
    if (max_v > INT32_MAX) max_v = INT32_MAX;
    return max_v < 0 ? 0 : (int32_t)max_v;
}

static int32_t max_scroll_h(BrdEditState *st, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    int32_t content = wrap_on(st)
        ? (int32_t)brd_wrap_width(v->wrap_state)
        : (int32_t)v->doc->max_cells;
    if (!wrap_on(st) && v->vspace && v->caret_cell >= 0
        && content < v->caret_cell + 1)
        content = v->caret_cell + 1;
    int32_t max_h = content - vp->cells;
    if (max_h > 0) max_h += ES_H_SCROLL_MARGIN_CELLS;
    return max_h < 0 ? 0 : max_h;
}

static void clamp_scroll(BrdEditState *st, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (!v->doc) return;
    if (v->h_scroll < 0) v->h_scroll = 0;
    if (v->h_scroll > max_scroll_h(st, vp))
        v->h_scroll = max_scroll_h(st, vp);
    if (v->v_scroll < 0) v->v_scroll = 0;
    if (v->v_scroll > max_scroll_v(st, vp))
        v->v_scroll = max_scroll_v(st, vp);
}

static void scroll_to_rows(BrdEditState *st, int32_t val,
                           const BrdEditViewport *vp)
{
    if (val < 0) val = 0;
    if (val > max_scroll_v(st, vp)) val = max_scroll_v(st, vp);
    st->view.v_scroll = val;
}

static void scroll_to_cells(BrdEditState *st, int32_t val,
                            const BrdEditViewport *vp)
{
    if (val < 0) val = 0;
    if (val > max_scroll_h(st, vp)) val = max_scroll_h(st, vp);
    st->view.h_scroll = val;
}

/* ── reveal ─────────────────────────────────────────────────────────── */

/* Caret column in scroll coordinates: a screen cell inside the wrapped
 * row, a grid cell otherwise. False when the wrapped row is not
 * resolvable yet. */
static bool caret_scroll_cell(BrdEditState *st, int64_t vrow, int32_t *cell)
{
    BrdView *v = &st->view;
    if (wrap_on(st)) {
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(v->wrap_state, v->doc, vrow, &wr))
            return false;
        *cell = (int32_t)wrap_caret_cell(st) - (int32_t)wr.start_cell;
        return true;
    }
    *cell = (v->sel_mode == BRD_SEL_BLOCK
             || (v->vspace && v->caret_cell >= 0))
        ? v->caret_cell
        : (int32_t)brd_grid_cell_of_col(v->doc, v->caret_row,
                                        (uint32_t)v->caret_col);
    return true;
}

static void ensure_caret_visible(BrdEditState *st,
                                 const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (!v->doc) return;
    int64_t vr = wrap_on(st) ? (int64_t)wrap_caret_visual(st)
                             : (int64_t)v->caret_row;

    if (vr < v->v_scroll)
        scroll_to_rows(st, (int32_t)vr, vp);
    else if (vr >= (int64_t)v->v_scroll + vp->rows)
        scroll_to_rows(st, (int32_t)(vr - vp->rows + 1), vp);

    int32_t cell;
    if (!caret_scroll_cell(st, vr, &cell)) return;
    if (cell < v->h_scroll)
        scroll_to_cells(st, cell, vp);
    else if (cell >= v->h_scroll + vp->cells - 1)
        /* settle one column short of the last one: the rightmost column
         * borders the EOL-marker pad, where the caret bar clips off */
        scroll_to_cells(st, cell - vp->cells + 2, vp);
}

static void seal_arm(BrdEditState *st, uint64_t now_us)
{
    st->seal_armed = true;
    st->seal_deadline = now_us + ES_UNDO_SEAL_US;
}

static void caret_changed(BrdEditState *st, const BrdEditViewport *vp,
                          uint64_t now_us)
{
    ensure_caret_visible(st, vp);
    seal_arm(st, now_us);
    if (st->env.on_caret) st->env.on_caret(st->env.ud);
}

void brd_edit_finish_caret(BrdEditState *st, const BrdEditViewport *vp,
                           uint64_t now_us)
{
    clamp_scroll(st, vp);
    caret_changed(st, vp, now_us);
}

/* Any edit drops a BLOCK selection to its caret (§10); block ops — T1.3. */
static void drop_block(BrdEditState *st)
{
    BrdView *v = &st->view;
    if (v->sel_mode != BRD_SEL_BLOCK) return;
    brd_view_clear_selection(v);
    v->caret_cell = -1;
    v->caret_voff = 0;
}

/* ── movement ───────────────────────────────────────────────────────── */

/* Word run boundaries need the line's bytes fresh off the doc. */
static void word_move(BrdEditState *st, int dir, int *row, int *col)
{
    BrdView *v = &st->view;
    BrdLineBytes lb = brd_doc_line_bytes(v->doc, *row);
    if (dir < 0) {
        if (*col == 0 && *row > 0) {
            (*row)--;
            *col = line_len_of(st, *row);
            return;
        }
        *col = *col > 0
            ? (int)brd_word_prev(lb.ptr, lb.len, (uint32_t)*col) : 0;
    } else {
        if (*col >= (int)lb.len && *row < v->doc->line_count - 1) {
            (*row)++;
            *col = 0;
            return;
        }
        *col = (int)brd_word_next(lb.ptr, lb.len, (uint32_t)*col);
    }
}

/* One horizontal step in wrap mode. A wrap break is one arrow position
 * seen from two sides: the END of the upper row and the START of the
 * lower one. A step onto the break lands on the side it came from; the
 * next step of the same direction crosses to the other side without
 * moving the logical position. Both directions therefore retrace each
 * other exactly, and the row end reached by End or a click is a position
 * arrows can stop at. */
static void wrap_step_horiz(BrdEditState *st, int *row, int *col, int dir)
{
    BrdView *v = &st->view;
    int64_t vr = (int64_t)wrap_caret_visual(st);
    BrdWrapRow wr;
    if (!brd_wrap_visual_to_row(v->wrap_state, v->doc, vr, &wr)) {
        *col = (int)col_step_portable(st, *row, (uint32_t)*col, dir);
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

    *col = (int)col_step_portable(st, *row, (uint32_t)*col, dir);

    /* the step stays inside the row above; landing on its end is a break
     * seen from the left */
    v->caret_affinity = (dir > 0 && wr.end_byte > wr.start_byte
                         && (uint32_t)*col == wr.end_byte)
                        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
}

/* Move the caret to visual row `target` of the wrapped layout. The goal
 * is a screen column, so the caret keeps its offset across continuation
 * rows and clamps to the row ends; the affinity follows the clamp. */
static bool wrap_move_to_visual(BrdEditState *st, int64_t target,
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

static int32_t caret_cell_now(BrdEditState *st, int row, int col)
{
    BrdView *v = &st->view;
    if (v->caret_cell >= 0) return v->caret_cell;
    return (int32_t)edit_cell_of_col(st, row, (uint32_t)col);
}

bool brd_edit_move(BrdEditState *st, BrdEditMove cmd, bool extend,
                   uint64_t now_us, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return false;

    switch (cmd) {
    case BRD_EDIT_MOVE_SELECT_ALL: {
        drop_block(st);
        st->anchor_row = 0;
        st->anchor_col = 0;
        /* everything including the file's final EOL: the trailing empty
         * line is part of the document (as in VS Code) */
        int last = doc->line_count - 1;
        brd_view_set_stream(v, 0, 0, last, line_len_of(st, last));
        brd_edit_set_caret(st, last, line_len_of(st, last), true);
        brd_edit_finish_caret(st, vp, now_us);
        return true;
    }
    case BRD_EDIT_MOVE_CLEAR_SELECTION:
        brd_view_clear_selection(v);
        if (st->env.on_caret) st->env.on_caret(st->env.ud);
        return true;
    default:
        break;
    }

    /* plain navigation with an active selection: collapse to an edge
     * first (VS Code/Notepad convention); for LEFT/RIGHT the collapse
     * is the whole move; any edit resets BLOCK → STREAM (§10). The
     * Home/End BLOCK collapse into the caret axis arrives with the
     * block commands (T1.3) — unreachable until then. */
    bool collapse_only = false;
    if (!extend && v->sel_mode == BRD_SEL_BLOCK) {
        drop_block(st);
    } else if (!extend && v->has_selection
               && v->sel_mode == BRD_SEL_STREAM) {
        bool to_start =
            cmd == BRD_EDIT_MOVE_CHAR_LEFT || cmd == BRD_EDIT_MOVE_WORD_LEFT
         || cmd == BRD_EDIT_MOVE_LINE_UP || cmd == BRD_EDIT_MOVE_PAGE_UP
         || cmd == BRD_EDIT_MOVE_SCREEN_TOP
         || cmd == BRD_EDIT_MOVE_LINE_START || cmd == BRD_EDIT_MOVE_DOC_START;
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        brd_edit_set_caret(st, to_start ? v->sel_row0 : v->sel_row1,
                           to_start ? v->sel_col0 : v->sel_col1, true);
        brd_view_clear_selection(v);
        collapse_only = cmd == BRD_EDIT_MOVE_CHAR_LEFT
                     || cmd == BRD_EDIT_MOVE_CHAR_RIGHT;
    }

    if (collapse_only) {
        brd_edit_finish_caret(st, vp, now_us);
        return true;
    }

    /* a shift-extend over an active BLOCK starts a fresh stream span at
     * the current caret */
    if (extend && v->sel_mode == BRD_SEL_BLOCK) drop_block(st);

    if (extend && !v->has_selection) {
        st->anchor_row = v->caret_row;
        st->anchor_col = v->caret_col;
    }

    int row = v->caret_row, col = v->caret_col;
    int32_t vcell = -1;
    bool vertical = false, bound_jump = false;
    bool moved = false;

    switch (cmd) {
    case BRD_EDIT_MOVE_CHAR_LEFT:
        if (!wrap_on(st) && v->vspace) {
            int32_t cell = caret_cell_now(st, row, col);
            if (cell > 0) {
                vcell = cell - 1;
            } else if (row > 0) {
                row--;
                col = line_len_of(st, row);
                vcell = (int32_t)brd_grid_line_cells(doc, row);
            }
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        } else if (wrap_on(st) && col > 0) {
            wrap_step_horiz(st, &row, &col, -1);
        } else if (col > 0) {
            col = (int)col_step_portable(st, row, (uint32_t)col, -1);
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        } else if (row > 0) {
            row--; col = line_len_of(st, row);
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        }
        moved = true;
        break;
    case BRD_EDIT_MOVE_CHAR_RIGHT: {
        int len = line_len_of(st, row);
        if (!wrap_on(st) && v->vspace) {
            vcell = caret_cell_now(st, row, col) + 1;
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        } else if (col < len && wrap_on(st)) {
            wrap_step_horiz(st, &row, &col, +1);
        } else if (col < len) {
            col = (int)col_step_portable(st, row, (uint32_t)col, +1);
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
    case BRD_EDIT_MOVE_WORD_LEFT:
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        word_move(st, -1, &row, &col);
        moved = true;
        break;
    case BRD_EDIT_MOVE_WORD_RIGHT:
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        word_move(st, +1, &row, &col);
        moved = true;
        break;
    case BRD_EDIT_MOVE_LINE_UP:
        vertical = true;
        if (wrap_on(st)) {
            int64_t cur = (int64_t)wrap_caret_visual(st);
            wrap_move_to_visual(st, cur - 1, &row, &col, &bound_jump);
        } else if (row > 0) {
            row--;
            int c = col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != 0) {
            if (!wrap_on(st) && v->vspace && v->caret_cell >= 0)
                vcell = caret_cell_now(st, row, col);
            else
                col = 0;
            bound_jump = true;
        }
        moved = true;
        break;
    case BRD_EDIT_MOVE_LINE_DOWN:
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
            if (!wrap_on(st) && v->vspace && v->caret_cell >= 0)
                vcell = caret_cell_now(st, row, col);
            else
                col = line_len_of(st, row);
            bound_jump = true;
        }
        moved = true;
        break;
    case BRD_EDIT_MOVE_PAGE_UP:
        vertical = true;
        if (wrap_on(st)) {
            int64_t cur = (int64_t)wrap_caret_visual(st);
            wrap_move_to_visual(st, cur - vp->rows, &row, &col,
                                &bound_jump);
        } else if (row > 0) {
            int c;
            row -= vp->rows;
            if (row < 0) row = 0;
            c = col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != 0) {
            if (!wrap_on(st) && v->vspace && v->caret_cell >= 0)
                vcell = caret_cell_now(st, row, col);
            else
                col = 0;
            bound_jump = true;
        }
        moved = true;
        break;
    case BRD_EDIT_MOVE_PAGE_DOWN:
        vertical = true;
        if (wrap_on(st)) {
            int64_t cur = (int64_t)wrap_caret_visual(st);
            wrap_move_to_visual(st, cur + vp->rows, &row, &col,
                                &bound_jump);
        } else if (row < doc->line_count - 1) {
            int c;
            row += vp->rows;
            if (row > doc->line_count - 1) row = doc->line_count - 1;
            c = col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != line_len_of(st, row)) {
            if (!wrap_on(st) && v->vspace && v->caret_cell >= 0)
                vcell = caret_cell_now(st, row, col);
            else
                col = line_len_of(st, row);
            bound_jump = true;
        }
        moved = true;
        break;
    case BRD_EDIT_MOVE_SCREEN_TOP:
    case BRD_EDIT_MOVE_SCREEN_BOTTOM: {
        vertical = true;
        if (wrap_on(st)) {
            int64_t target = cmd == BRD_EDIT_MOVE_SCREEN_TOP
                ? (int64_t)v->v_scroll
                : (int64_t)v->v_scroll + vp->rows - 1;
            wrap_move_to_visual(st, target, &row, &col, &bound_jump);
        } else {
            row = cmd == BRD_EDIT_MOVE_SCREEN_TOP
                ? v->v_scroll
                : v->v_scroll + vp->rows - 1;
            if (row >= doc->line_count) row = doc->line_count - 1;
            int c = col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        }
        moved = true;
        break;
    }
    case BRD_EDIT_MOVE_LINE_START:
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
    case BRD_EDIT_MOVE_LINE_END:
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
    case BRD_EDIT_MOVE_DOC_START:
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        row = 0;
        col = 0;
        moved = true;
        break;
    case BRD_EDIT_MOVE_DOC_END:
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        row = doc->line_count - 1;
        col = line_len_of(st, row);
        moved = true;
        break;
    default:
        return false;
    }

    if (!moved) return false;

    /* a vertical move keeps the exact goal cell (inside a tab/wide
     * cluster or past EOL): the caret does not collapse to a cluster
     * boundary */
    if (vertical && !bound_jump && !wrap_on(st) && v->vspace)
        vcell = st->goal_cell < 0 ? 0 : st->goal_cell;

    if (vcell >= 0)
        brd_edit_set_caret_cell(st, row, vcell, -1, !vertical);
    else
        brd_edit_set_caret(st, row, col, !vertical);
    if (extend)
        brd_view_set_stream(v, st->anchor_row, st->anchor_col,
                            row, v->caret_col);
    brd_edit_finish_caret(st, vp, now_us);
    return true;
}

/* ── undo-selection snapshot (T1.2) ─────────────────────────────────── */

/* Explicit little-endian codec: byte 0 — bit0 has_sel, bit1 is_block;
 * byte 1 — caret affinity; 11 LE int32 at offset 4: stream sel r0/c0/
 * r1/c1, block r0/c0/r1/c1, caret row/col/cell. Win (memcpy struct) and
 * mac (its own LE layout) re-encode onto this in T5. */

static void es_snap_put32(uint8_t *p, int32_t val)
{
    uint32_t u = (uint32_t)val;
    p[0] = (uint8_t)u;
    p[1] = (uint8_t)(u >> 8);
    p[2] = (uint8_t)(u >> 16);
    p[3] = (uint8_t)(u >> 24);
}

static int32_t es_snap_get32(const uint8_t *p)
{
    return (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8)
                     | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
}

/* Snapshot of the pane's selection+caret for the undo record; taken
 * BEFORE any clear/delete along the edit path. */
static BrdOpSelSnap sel_snap_of(const BrdEditState *st)
{
    const BrdView *v = &st->view;
    BrdOpSelSnap s;
    memset(&s, 0, sizeof s);
    s.data[0] = (uint8_t)((v->has_selection ? 1 : 0)
                          | (v->sel_mode == BRD_SEL_BLOCK ? 2 : 0));
    s.data[1] = v->caret_affinity;
    const int32_t f[11] = {
        v->sel_row0, v->sel_col0, v->sel_row1, v->sel_col1,
        v->blk_r0, v->blk_c0, v->blk_r1, v->blk_c1,
        v->caret_row, v->caret_col, v->caret_cell,
    };
    for (int i = 0; i < 11; i++)
        es_snap_put32(s.data + 4 + (size_t)i * 4, f[i]);
    return s;
}

static bool es_snap_has_sel(const BrdOpSelSnap *s)
{
    return s && (s->data[0] & 1) != 0;
}

/* Put a recorded selection snapshot back on the pane; the platform
 * anchor becomes the corner opposite the caret so a following
 * shift-move extends from the right end. */
static void restore_sel_state(BrdEditState *st, const BrdOpSelSnap *src)
{
    BrdView *v = &st->view;
    bool is_block = (src->data[0] & 2) != 0;
    uint8_t aff = src->data[1];
    int32_t f[11];
    for (int i = 0; i < 11; i++)
        f[i] = es_snap_get32(src->data + 4 + (size_t)i * 4);

    v->has_selection = true;
    if (is_block) {
        /* BLOCK cannot exist under wrap: keep the caret, drop the block */
        if (v->wrap) {
            v->has_selection = false;
            brd_edit_set_caret(st, f[8], f[9], true);
            v->caret_affinity = aff == BRD_WRAP_AFFINITY_END
                ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
            return;
        }
        bool caret_at_tl = f[8] == f[4] && f[10] == f[5];
        bool caret_at_tr = f[8] == f[4] && f[10] == f[7];
        bool caret_at_bl = f[8] == f[6] && f[10] == f[5];
        /* anchor = the diagonal corner opposite the caret corner */
        int ar = f[4], ac = f[5];
        if (caret_at_tl)      { ar = f[6]; ac = f[7]; }
        else if (caret_at_tr) { ar = f[6]; ac = f[5]; }
        else if (caret_at_bl) { ar = f[4]; ac = f[7]; }
        st->banchor_row  = ar;
        st->banchor_cell = ac;
        v->blk_r0 = f[4];  v->blk_c0 = f[5];
        v->blk_r1 = f[6];  v->blk_c1 = f[7];
        v->sel_mode      = BRD_SEL_BLOCK;
        v->caret_row  = f[8];
        v->caret_col  = f[9];
        v->caret_cell = f[10];
        v->caret_voff = 0;
        v->caret_affinity = aff == BRD_WRAP_AFFINITY_END
            ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
        return;
    }

    bool caret_at_end = f[8] == f[2] && f[9] == f[3];
    st->anchor_row = caret_at_end ? f[0] : f[2];
    st->anchor_col = caret_at_end ? f[1] : f[3];
    v->sel_row0 = f[0];  v->sel_col0 = f[1];
    v->sel_row1 = f[2];  v->sel_col1 = f[3];
    v->sel_mode      = BRD_SEL_STREAM;
    brd_edit_set_caret(st, f[8], f[9], true);
    v->caret_affinity = aff == BRD_WRAP_AFFINITY_END
        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
}

/* ── notifications ──────────────────────────────────────────────────── */

static void notify_doc_note(BrdEditState *st, const BrdEditInfo *steps,
                            const BrdEditInfo *wrap)
{
    if (!st->env.on_doc_note || !steps) return;
    BrdEditNote note;
    note.steps = steps;
    note.wrap = wrap ? wrap : steps;
    st->env.on_doc_note(st->env.ud, &note);
}

static void notify_doc_changed(BrdEditState *st, const BrdEditInfo *ei)
{
    notify_doc_note(st, ei, ei);
}

static void es_after_edit(BrdEditState *st, int new_row, int new_col,
                          uint64_t now_us, const BrdEditViewport *vp)
{
    brd_edit_set_caret(st, new_row, new_col, true);
    brd_edit_finish_caret(st, vp, now_us);
}

/* ── range-shaped notes ─────────────────────────────────────────────── */

/* One range-shaped notification for a whole range multi-step edit. On a
 * zero-row range the sign of delta_cols carries the direction (delete
 * keeps it negative, insert never negative) because delta_rows carries
 * nothing; brd_view_apply_edit reads it as the discriminator. Byte
 * lengths travel in range_* only — never in delta_cols. */
static BrdEditInfo es_range_ei(int r0, int c0, int r1, int c1, bool is_insert)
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

static BrdEditInfo es_range_ei_len(int r0, int c0, int r1, int c1,
                                   bool is_insert, uint32_t old_len,
                                   uint32_t new_len)
{
    BrdEditInfo ei = es_range_ei(r0, c0, r1, c1, is_insert);
    ei.range_len_known = true;
    ei.range_old_len   = old_len;
    ei.range_new_len   = new_len;
    return ei;
}

/* Byte length of a same-row delete reported by brd_doc_delete_range;
 * false when the edit spanned rows (structural notification). */
static bool es_range_delete_bytes(const BrdEditInfo *del_ei, uint32_t *out_len)
{
    if (del_ei->delta_rows != 0 || del_ei->delta_cols >= 0) return false;
    *out_len = (uint32_t)(-del_ei->delta_cols);
    return true;
}

/* Same for a bulk insert: single-piece blobs stay on one row. Used by
 * the paste engine (T1.3). */

static BrdEditInfo es_range_delete_ei(int r0, int c0, int r1, int c1,
                                      const BrdEditInfo *del_ei)
{
    uint32_t old_len = 0;
    if (es_range_delete_bytes(del_ei, &old_len))
        return es_range_ei_len(r0, c0, r1, c1, false, old_len, 0);
    return es_range_ei(r0, c0, r1, c1, false);
}

/* Net effect of a group that stopped midway: only the rows that actually
 * moved. A delete leaves its tail at col 0; an insert tail sits on the
 * last successful caret column. */
static BrdEditInfo es_applied_group_ei(int r0, int c0, int before, int after,
                                       bool planned_insert, int tail_col)
{
    int actual = after - before;
    if (actual < 0)
        return es_range_ei(r0, c0, r0 - actual, 0, false);
    if (actual > 0)
        return es_range_ei(r0, c0, r0 + actual, tail_col, true);
    return es_range_ei(r0, c0, r0, c0, planned_insert);
}

/* ── edit transaction ───────────────────────────────────────────────── */

/* Common prologue/epilogue of a multi-step command: one history group,
 * one delete note, one insert note, one notification batch. The caller
 * keeps its own prologue (drop_block, row validation) and the edit. */

typedef struct {
    BrdEditState *st;
    BrdDoc *doc;
    BrdOpSelSnap pre;
    BrdEditInfo del_ei;
    int r0, c0, r1, c1;
    bool had_sel;
    bool group_open;
    bool del_note_valid;
} EsTxn;

static bool es_delete_selection_ops(BrdEditState *st, BrdEditInfo *out_ei)
{
    BrdView *v = &st->view;
    int r0 = v->sel_row0, c0 = v->sel_col0;
    int r1 = v->sel_row1, c1 = v->sel_col1;

    BrdEditInfo ei;
    if (!brd_doc_delete_range(v->doc, r0, c0, r1, c1, &ei)) return false;
    if (out_ei) *out_ei = ei;
    v->caret_row  = r0;
    v->caret_col  = c0;
    v->caret_cell = -1;
    brd_view_clear_selection(v);
    return true;
}

static void es_txn_begin(EsTxn *tx, BrdEditState *st, BrdOpSelSnap pre,
                         bool range_group, bool open_group)
{
    memset(tx, 0, sizeof(*tx));
    tx->st = st;
    tx->doc = st->view.doc;
    tx->pre = pre;
    BrdView *v = &st->view;
    tx->had_sel = v->has_selection;
    if (tx->had_sel) {
        tx->r0 = v->sel_row0;  tx->c0 = v->sel_col0;
        tx->r1 = v->sel_row1;  tx->c1 = v->sel_col1;
    } else {
        tx->r0 = tx->r1 = v->caret_row;
        tx->c0 = tx->c1 = v->caret_col;
    }
    if (open_group) {
        if (range_group)
            brd_doc_begin_group_range(tx->doc, tx->r0, tx->c0, tx->r1,
                                      tx->c1, true, &tx->pre);
        else
            brd_doc_begin_group_pre(tx->doc, &tx->pre);
        tx->group_open = true;
    }
}

static bool es_txn_delete(EsTxn *tx)
{
    return !tx->had_sel || es_delete_selection_ops(tx->st, &tx->del_ei);
}

static void es_txn_end(EsTxn *tx)
{
    if (!tx->group_open) return;
    brd_doc_end_group(tx->doc);
    tx->group_open = false;
}

static void es_txn_note_delete(EsTxn *tx)
{
    if (!tx->had_sel) return;
    tx->del_ei = es_range_delete_ei(tx->r0, tx->c0, tx->r1, tx->c1,
                                    &tx->del_ei);
    tx->del_note_valid = true;
}

static void es_txn_finish(EsTxn *tx, const BrdEditInfo *ins_note,
                          int nr, int nc, bool post_sel, uint64_t now_us,
                          const BrdEditViewport *vp)
{
    es_after_edit(tx->st, nr, nc, now_us, vp);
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
            tx->del_ei.next = ins_note;
            note = &tx->del_ei;
        }
    } else if (tx->del_note_valid) {
        note = &tx->del_ei;
    }
    if (note) notify_doc_note(tx->st, note, NULL);
}

static bool es_delete_selection(BrdEditState *st, const BrdEditViewport *vp,
                                uint64_t now_us)
{
    BrdDoc *doc = st->view.doc;
    int r0 = st->view.sel_row0, c0 = st->view.sel_col0;
    int r1 = st->view.sel_row1, c1 = st->view.sel_col1;
    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_range(doc, r0, c0, r1, c1, false, &pre);
    BrdEditInfo del_ei;
    bool ok = es_delete_selection_ops(st, &del_ei);
    brd_doc_end_group(doc);
    if (!ok) return false;
    BrdEditInfo rei = es_range_delete_ei(r0, c0, r1, c1, &del_ei);
    notify_doc_changed(st, &rei);
    (void)vp; (void)now_us;
    return true;
}

/* ── typing ─────────────────────────────────────────────────────────── */

static bool caret_is_virtual(BrdEditState *st)
{
    BrdView *v = &st->view;
    return !wrap_on(st) && v->vspace && v->doc
        && v->sel_mode != BRD_SEL_BLOCK && v->caret_cell >= 0
        && v->caret_voff > 0;
}

/* Cluster strictly under the caret cell (not at its left edge): a cell
 * inside a tab or a wide cluster. Requires the E4 cell-first caret. */
static bool caret_cluster_strict(BrdEditState *st, int row,
                                 BrdGridCluster *out)
{
    BrdView *v = &st->view;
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
static void es_replace_tab_edit(BrdEditState *st, int row,
                                const BrdGridCluster *cl,
                                uint32_t prefix, const uint8_t *payload,
                                uint32_t payload_len, uint32_t suffix,
                                uint64_t now_us, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if ((uint64_t)payload_len + prefix + suffix > UINT32_MAX) return;
    size_t total = (size_t)prefix + payload_len + suffix;
    uint8_t *buf = (uint8_t *)malloc(total ? total : 1);
    if (!buf) {
        brd_oom_report("malloc", "brd_edit.tab.split", total, NULL);
        return;
    }
    memset(buf, ' ', (size_t)prefix);
    if (payload_len) memcpy(buf + prefix, payload, payload_len);
    memset(buf + prefix + payload_len, ' ', (size_t)suffix);

    EsTxn tx;
    es_txn_begin(&tx, st, sel_snap_of(st), false, true);
    BrdEditInfo del;
    bool del_ok = brd_doc_delete_fwd(doc, row, (int)cl->byte_off,
                                     (int)cl->byte_len, &del);
    BrdEditInfo ins;
    int nr = row, nc = (int)cl->byte_off;
    bool ins_ok = false;
    if (del_ok)
        ins_ok = brd_doc_insert_bytes(doc, row, (int)cl->byte_off, buf,
                                      (uint32_t)total, &ins, &nr, &nc);
    es_txn_end(&tx);
    free(buf);
    if (!ins_ok) {
        if (del_ok) {
            notify_doc_changed(st, &del);
            es_after_edit(st, row, (int)cl->byte_off, now_us, vp);
        }
        return;
    }
    del.next = &ins;
    nc -= (int)suffix;
    if (nc < (int)cl->byte_off) nc = (int)cl->byte_off;
    es_txn_finish(&tx, &del, nr, nc, false, now_us, vp);
}

static bool es_type_cp(BrdEditState *st, uint32_t cp, uint64_t now_us,
                       const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return false;

    if (v->sel_mode == BRD_SEL_BLOCK)
        return false;   /* T1.3: axis insert / rectangle replace */

    drop_block(st);

    int row = v->caret_row, col = v->caret_col;
    BrdEditInfo ei;
    int nr = row, nc = col;
    bool ok;

    /* Virtual space: typing inserts the padding up to the caret cell and
     * the character as one doc edit, so history keeps one undo step and
     * sibling panes get one exact mapping. Overwrite has nothing to
     * replace there. */
    if (!v->has_selection && caret_is_virtual(st)) {
        int32_t pad = v->caret_voff;
        uint8_t cp_bytes[8];
        int cp_len = brd_sesc_put_cp(cp_bytes, cp);
        if (cp_len <= 0) cp_len = brd_sesc_put_cp(cp_bytes, 0xFFFDu);
        size_t total = (size_t)pad + (size_t)cp_len;
        uint8_t *buf = (uint8_t *)malloc(total);
        if (!buf) {
            brd_oom_report("malloc", "brd_edit.type.pad", total, NULL);
            return false;
        }
        memset(buf, ' ', (size_t)pad);
        memcpy(buf + pad, cp_bytes, (size_t)cp_len);
        EsTxn vtx;
        es_txn_begin(&vtx, st, sel_snap_of(st), true, false);
        BrdEditInfo vei;
        int vnr = row, vnc = col;
        bool vok = brd_doc_insert_bytes(doc, row, (uint32_t)col, buf,
                                        (uint32_t)total, &vei, &vnr, &vnc);
        es_txn_end(&vtx);
        free(buf);
        if (!vok) return false;
        es_txn_finish(&vtx, &vei, vnr, vnc, false, now_us, vp);
        return true;
    }

    /* E4: inside a multi-cell cluster. A tab is split at the caret cell;
     * a wide glyph is replaced whole in overwrite mode and inserted at
     * its nearest byte edge otherwise (col_of_cell already snapped it). */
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
            es_replace_tab_edit(st, row, &cl, (uint32_t)off, cp_bytes,
                                (uint32_t)cp_len, (uint32_t)suffix,
                                now_us, vp);
            return true;
        }
        if (v->overwrite) {
            EsTxn vtx;
            es_txn_begin(&vtx, st, sel_snap_of(st), true, false);
            BrdEditInfo vei;
            int vnr = row, vnc = col;
            bool vok = brd_doc_overwrite_cp(doc, row, (int)cl.byte_off, cp,
                                            &vei, &vnr, &vnc);
            es_txn_end(&vtx);
            if (!vok) return false;
            es_txn_finish(&vtx, &vei, vnr, vnc, false, now_us, vp);
            return true;
        }
    }

    EsTxn tx;
    es_txn_begin(&tx, st, sel_snap_of(st), true, v->has_selection);
    if (tx.had_sel) {
        bool del_ok = es_txn_delete(&tx);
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
        es_txn_end(&tx);
        if (!del_ok) return false;
    } else if (v->overwrite) {
        ok = brd_doc_overwrite_cp(doc, row, col, cp, &ei, &nr, &nc);
    } else {
        ok = brd_doc_insert_cp(doc, row, col, cp, &ei, &nr, &nc);
    }
    if (!ok) {
        if (tx.had_sel) {
            /* the selection delete landed, the insert did not: report
             * what really changed (multi-step rollback is out of scope) */
            es_txn_note_delete(&tx);
            es_txn_finish(&tx, NULL, v->caret_row, v->caret_col, false,
                          now_us, vp);
        }
        return false;
    }
    es_txn_note_delete(&tx);
    es_txn_finish(&tx, &ei, nr, nc, false, now_us, vp);
    return true;
}

/* Leading run to copy on Enter. Cell-first carets compare in cells: a snap
 * inside a tab can leave caret_col at the line end while the caret cell is
 * still inside the tab. */
static uint32_t es_enter_indent_copy(BrdEditState *st, int row, int col,
                                     uint8_t *buf, bool *copy)
{
    BrdView *v = &st->view;
    uint32_t cells = 0;
    uint32_t run = brd_doc_leading_ws(v->doc, row, buf,
                                      ES_ENTER_INDENT_COPY_MAX, &cells);
    bool inside = v->caret_cell >= 0 && !wrap_on(st)
        ? (uint32_t)v->caret_cell < cells
        : (uint32_t)col < run;
    *copy = !inside && run > 0;
    return run < ES_ENTER_INDENT_COPY_MAX ? run : ES_ENTER_INDENT_COPY_MAX;
}

static bool es_type_enter(BrdEditState *st, uint64_t now_us,
                          const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return false;
    if (v->sel_mode == BRD_SEL_BLOCK)
        return false;   /* T1.3: axis enter (E6/Т14) */
    drop_block(st);

    int row = v->caret_row, col = v->caret_col;
    BrdEditInfo ei;
    int nr = row, nc = col;
    bool ok;

    uint8_t *prefix = (uint8_t *)malloc(ES_ENTER_INDENT_COPY_MAX);
    if (!prefix) {
        brd_oom_report("malloc", "brd_edit.enter.indent",
                       ES_ENTER_INDENT_COPY_MAX, NULL);
        return false;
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
            brd_oom_report("malloc", "brd_edit.enter.tab", nsp, NULL);
            free(prefix);
            return false;
        }
        memset(spaces, ' ', nsp);
        bool icopy = false;
        uint32_t ilen = es_enter_indent_copy(st, row, col, prefix, &icopy);

        EsTxn tx;
        es_txn_begin(&tx, st, sel_snap_of(st), false, true);
        BrdEditInfo del, ins, ent = { 0 }, ind;
        bool del_ok = brd_doc_delete_fwd(doc, row, (int)cl.byte_off,
                                         (int)cl.byte_len, &del);
        int ir = row, ic = (int)cl.byte_off;
        bool ins_ok = del_ok
            && brd_doc_insert_bytes(doc, row, (int)cl.byte_off, spaces,
                                    (uint32_t)nsp, &ins, &ir, &ic);
        bool ent_ok = ins_ok
            && brd_doc_enter(doc, row, (int)cl.byte_off + (int)off,
                             &ent, &nr, &nc);
        bool ind_ok = true;
        if (ent_ok && icopy) {
            ind_ok = brd_doc_insert_bytes(doc, nr, 0, prefix, ilen,
                                          &ind, &ir, &ic);
            if (ind_ok) nc = ic;
        }
        es_txn_end(&tx);
        free(spaces);
        free(prefix);
        if (!ent_ok) {
            if (ins_ok) {
                del.next = &ins;
                notify_doc_changed(st, &del);
                es_after_edit(st, ir, ic, now_us, vp);
            } else if (del_ok) {
                notify_doc_changed(st, &del);
                es_after_edit(st, row, (int)cl.byte_off, now_us, vp);
            }
            return false;
        }
        del.next = &ins;
        ins.next = &ent;
        if (icopy) {
            if (ind_ok)
                ent.next = &ind;
        }
        es_txn_finish(&tx, &del, nr, nc, false, now_us, vp);
        return true;
    }

    EsTxn tx;
    es_txn_begin(&tx, st, sel_snap_of(st), true, true);
    if (tx.had_sel) {
        if (!es_txn_delete(&tx)) {
            es_txn_end(&tx);
            free(prefix);
            return false;
        }
        row = v->caret_row;
        col = v->caret_col;
    }
    bool icopy = false;
    uint32_t ilen = es_enter_indent_copy(st, row, col, prefix, &icopy);
    ok = brd_doc_enter(doc, row, col, &ei, &nr, &nc);
    BrdEditInfo ind;
    bool ind_ok = true;
    if (ok && icopy) {
        int ir = nr, ic = nc;
        ind_ok = brd_doc_insert_bytes(doc, nr, 0, prefix, ilen,
                                      &ind, &ir, &ic);
        if (ind_ok) nc = ic;
    }
    es_txn_end(&tx);
    free(prefix);
    if (!ok) {
        if (tx.had_sel) {
            es_txn_note_delete(&tx);
            es_txn_finish(&tx, NULL, v->caret_row, v->caret_col, false,
                          now_us, vp);
        }
        return false;
    }
    if (icopy) {
        if (ind_ok)
            ei.next = &ind;
    }
    es_txn_note_delete(&tx);
    es_txn_finish(&tx, &ei, nr, nc, false, now_us, vp);
    return true;
}

/* ── line-oriented commands ─────────────────────────────────────────── */

/* A stream selection that ends at col 0 covers whole rows but not the row
 * holding the caret. */
static void es_stream_selected_rows(const BrdView *v, int *r0, int *r1)
{
    *r0 = v->sel_row0;
    *r1 = (v->sel_col1 > 0) ? v->sel_row1 : v->sel_row1 - 1;
    if (*r1 < *r0) *r1 = *r0;
}

/* Tab over a multi-line selection indent every touched row; Shift+Tab
 * outdents them. One bulk doc op, one history entry, one notification. */
static bool es_indent_lines(BrdEditState *st, bool outdent, uint64_t now_us,
                            const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return false;
    drop_block(st);

    int r0, r1;
    if (v->has_selection && v->sel_mode == BRD_SEL_STREAM) {
        es_stream_selected_rows(v, &r0, &r1);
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
        if (!any) return true;
    }

    int n = r1 - r0 + 1;
    int8_t *deltas = (int8_t *)malloc((size_t)n);
    if (!deltas) {
        brd_oom_report("malloc", "brd_edit.indent.deltas", (size_t)n, NULL);
        return false;
    }

    int caret_row = v->caret_row, caret_col = v->caret_col;
    bool top_at_line_start = v->has_selection
                          && v->sel_mode == BRD_SEL_STREAM
                          && v->sel_row0 == r0 && v->sel_col0 == 0;
    bool caret_at_line_start = v->caret_row == r0 && v->caret_col == 0;
    bool anchor_at_line_start = st->anchor_row == r0 && st->anchor_col == 0;
    BrdEditInfo ei;
    EsTxn tx;
    es_txn_begin(&tx, st, sel_snap_of(st), false, true);
    bool ok = brd_doc_indent_range(doc, r0, r1, outdent,
                                   caret_row, caret_col, deltas, &ei);
    es_txn_end(&tx);
    if (!ok) {
        free(deltas);
        return false;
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
    /* An endpoint that sat at the line start keeps that place: the new
     * indent becomes part of the selection instead of sticking out. */
    if (top_at_line_start) v->sel_col0 = 0;
    if (caret_at_line_start) v->caret_col = 0;
    if (anchor_at_line_start) st->anchor_col = 0;
    es_txn_finish(&tx, &ei, v->caret_row, v->caret_col, true, now_us, vp);
    free(deltas);
    return true;
}

/* Rows a line-oriented command applies to: the rows of a BLOCK rectangle, a
 * stream selection (a selection ending at col 0 does not include its last
 * row), or the whole document without a selection. */
static void es_line_command_rows(const BrdView *v, int line_count,
                                 int *r0, int *r1)
{
    if (v->has_selection && v->sel_mode == BRD_SEL_BLOCK) {
        *r0 = v->blk_r0;
        *r1 = v->blk_r1;
    } else if (v->has_selection && v->sel_mode == BRD_SEL_STREAM) {
        es_stream_selected_rows(v, r0, r1);
    } else {
        *r0 = 0;
        *r1 = line_count - 1;
    }
    if (*r0 < 0) *r0 = 0;
    if (*r1 >= line_count) *r1 = line_count - 1;
}

/* Active corner (row, cell) → byte offset for edits/status. */
static void es_block_set_active(BrdEditState *st, int row, int32_t cell)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (row < 0) row = 0;
    if (row >= doc->line_count) row = doc->line_count - 1;
    if (cell < 0) cell = 0;

    v->caret_row  = row;
    v->caret_cell = cell;
    v->caret_voff = 0;
    BrdDeriv *d = brd_grid_ensure_map(doc, row,
        cell > 0 ? (uint32_t)cell - 1u : 0u, 2u);
    uint32_t byte = d ? brd_grid_cell_to_byte(d, (uint32_t)cell) : UINT32_MAX;
    int len = (int)brd_doc_line_len(doc, row);
    v->caret_col = (byte == UINT32_MAX || (int)byte > len) ? len : (int)byte;
    goal_of_caret(st);
}

/* Common tail of a line-oriented series command: point mapping, the
 * post-edit selection snapshot and one notification. A BLOCK rectangle is
 * kept: its cell coordinates stay valid (wrap realignment — T1.4). */
static void es_line_series_commit(BrdEditState *st, const BrdEditInfo *ei,
                                  bool block, uint64_t now_us,
                                  const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (block) {
        if (v->caret_cell >= 0)
            es_block_set_active(st, v->caret_row, v->caret_cell);
        else
            brd_edit_set_caret(st, v->caret_row, v->caret_col, true);
    } else {
        brd_view_apply_edit(v, ei);
        brd_view_apply_edit_point(v, ei, &st->anchor_row, &st->anchor_col);
        if (v->caret_cell >= 0)
            brd_edit_set_caret_cell(st, v->caret_row, v->caret_cell,
                                    v->caret_col, true);
        else
            brd_edit_set_caret(st, v->caret_row, v->caret_col, true);
    }
    brd_edit_finish_caret(st, vp, now_us);
    BrdOpSelSnap post = sel_snap_of(st);
    brd_doc_group_post_sel(v->doc, &post);
    notify_doc_changed(st, ei);
}

/* Convert the leading run of the selected rows. The block cells stay valid
 * because conversion preserves the visual width of the leading run, so the
 * rectangle is kept as is. */
static bool es_convert_indent_lines(BrdEditState *st, bool to_spaces,
                                    uint64_t now_us,
                                    const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc || doc->line_count <= 0) return false;

    bool block = v->has_selection && v->sel_mode == BRD_SEL_BLOCK;
    int r0, r1;
    es_line_command_rows(v, doc->line_count, &r0, &r1);
    if (r0 > r1) return false;

    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);
    BrdEditInfo ei;
    bool ok = brd_doc_convert_indent(doc, r0, r1, to_spaces, true,
                                     v->caret_row, v->caret_col, &ei);
    brd_doc_end_group(doc);
    if (!ok) return false;
    if (!ei.is_series) return true;   /* already in the target style */

    es_line_series_commit(st, &ei, block, now_us, vp);
    return true;
}

/* Trim trailing spaces/tabs of the selected rows (whole document without a
 * selection). A whitespace-only line becomes empty; the rectangle of a
 * BLOCK selection is kept, its cells may now sit past the trimmed EOL. */
static bool es_trim_trailing_ws(BrdEditState *st, uint64_t now_us,
                                const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc || doc->line_count <= 0) return false;

    bool block = v->has_selection && v->sel_mode == BRD_SEL_BLOCK;
    int r0, r1;
    es_line_command_rows(v, doc->line_count, &r0, &r1);
    if (r0 > r1) return false;

    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);
    BrdEditInfo ei;
    bool ok = brd_doc_trim_trailing_ws(doc, r0, r1,
                                       v->caret_row, v->caret_col, &ei);
    brd_doc_end_group(doc);
    if (!ok) return false;
    if (!ei.is_series) return true;   /* every tail is already clean */

    es_line_series_commit(st, &ei, block, now_us, vp);
    return true;
}

static bool es_tab_insert_spaces(BrdEditState *st, uint64_t now_us,
                                 const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return false;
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
        es_replace_tab_edit(st, row, &cl, (uint32_t)off, spaces,
                            (uint32_t)n, (uint32_t)suffix, now_us, vp);
        return true;
    }

    /* Virtual space: the padding up to the caret cell is materialized
     * first, then the tab stop is counted from that cell; both go in one
     * doc edit (one undo step). Padding is always spaces, like typing and
     * paste. */
    int32_t pad = 0;
    if (!v->has_selection && v->vspace && !wrap_on(st))
        pad = v->caret_voff;
    uint8_t stack_spaces[16];
    uint8_t *heap_spaces = NULL;
    uint8_t *spaces = stack_spaces;
    if (pad > 0) {
        heap_spaces = (uint8_t *)malloc((size_t)pad + sizeof stack_spaces);
        if (!heap_spaces) {
            brd_oom_report("malloc", "brd_edit.tab.pad",
                           (size_t)pad + sizeof stack_spaces, NULL);
            return false;
        }
        spaces = heap_spaces;
    }

    EsTxn tx;
    es_txn_begin(&tx, st, sel_snap_of(st), true, v->has_selection);
    if (tx.had_sel) {
        if (!es_txn_delete(&tx)) {
            es_txn_end(&tx);
            free(heap_spaces);
            return false;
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
    es_txn_end(&tx);
    free(heap_spaces);
    if (!ok) {
        if (tx.had_sel) {
            es_txn_note_delete(&tx);
            es_txn_finish(&tx, NULL, v->caret_row, v->caret_col, false,
                          now_us, vp);
        }
        return false;
    }
    es_txn_note_delete(&tx);
    es_txn_finish(&tx, &ei, nr, nc, false, now_us, vp);
    return true;
}

static bool es_handle_tab(BrdEditState *st, bool shift, uint64_t now_us,
                          const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (v->sel_mode == BRD_SEL_BLOCK && v->has_selection)
        return false;   /* T1.3: block tab (indent zone / replace) */
    if (shift)
        return es_indent_lines(st, true, now_us, vp);
    if (v->has_selection && v->sel_mode == BRD_SEL_STREAM
        && v->sel_row0 != v->sel_row1)
        return es_indent_lines(st, false, now_us, vp);
    if (v->doc && brd_doc_indent_spaces(v->doc, v->caret_row))
        return es_tab_insert_spaces(st, now_us, vp);
    return es_type_cp(st, 0x09, now_us, vp);
}

/* ── backspace / delete ─────────────────────────────────────────────── */

static bool es_backspace(BrdEditState *st, uint64_t now_us,
                         const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return false;

    if (v->sel_mode == BRD_SEL_BLOCK) drop_block(st);

    if (v->has_selection) {
        if (!es_delete_selection(st, vp, now_us)) return false;
        es_after_edit(st, v->caret_row, v->caret_col, now_us, vp);
        return true;
    }

    int row = v->caret_row, col = v->caret_col;
    if (caret_is_virtual(st)) {
        int32_t nc = v->caret_cell - 1;
        int len = (int)brd_doc_line_len(doc, row);
        if (v->caret_voff > 1)
            brd_edit_set_caret_cell(st, row, nc, len, true);
        else
            brd_edit_set_caret(st, row, len, true);
        brd_edit_finish_caret(st, vp, now_us);
        return true;
    }
    if (row == 0 && col == 0) return true;

    int count;
    if (col == 0) {
        count = 1;                     /* brd_doc_backspace merges at col 0 */
    } else {
        int prev = (int)col_step_portable(st, row, (uint32_t)col, -1);
        if (prev >= col) return true;
        count = col - prev;
    }

    BrdEditInfo ei;
    int nr, nc;
    if (!brd_doc_backspace(doc, row, col, count, &ei, &nr, &nc)) return false;
    es_after_edit(st, nr, nc, now_us, vp);
    notify_doc_changed(st, &ei);
    return true;
}

static bool es_delete_fwd(BrdEditState *st, uint64_t now_us,
                          const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return false;

    if (v->sel_mode == BRD_SEL_BLOCK) drop_block(st);

    if (v->has_selection) {
        if (!es_delete_selection(st, vp, now_us)) return false;
        es_after_edit(st, v->caret_row, v->caret_col, now_us, vp);
        return true;
    }

    int row = v->caret_row, col = v->caret_col;

    /* E4: Delete removes the whole cluster under the caret (tab or wide
     * glyph) — the glyph is never cut. */
    BrdGridCluster cl;
    if (caret_cluster_strict(st, row, &cl)) {
        BrdEditInfo del;
        if (!brd_doc_delete_fwd(doc, row, (int)cl.byte_off,
                                (int)cl.byte_len, &del))
            return false;
        es_after_edit(st, row, (int)cl.byte_off, now_us, vp);
        notify_doc_changed(st, &del);
        return true;
    }
    if (col >= (int)brd_doc_line_len(doc, row)
        && row >= v->doc->line_count - 1)
        return true;

    int count;
    if (col >= (int)brd_doc_line_len(doc, row)) {
        count = 1;                     /* delete_fwd at EOL merges */
    } else {
        int next = (int)col_step_portable(st, row, (uint32_t)col, +1);
        if (next <= col) return true;
        count = next - col;
    }

    BrdEditInfo ei;
    if (!brd_doc_delete_fwd(doc, row, col, count, &ei)) return false;
    es_after_edit(st, row, col, now_us, vp);
    notify_doc_changed(st, &ei);
    return true;
}

/* Ctrl+Backspace / Ctrl+Del: remove what ONE word-move press crosses
 * (byte-run boundary of brd_word); a selection wins like plain Del. */
static bool es_delete_word(BrdEditState *st, bool fwd, uint64_t now_us,
                           const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return false;

    if (v->sel_mode == BRD_SEL_BLOCK) drop_block(st);

    if (v->has_selection) {
        if (!es_delete_selection(st, vp, now_us)) return false;
        es_after_edit(st, v->caret_row, v->caret_col, now_us, vp);
        return true;
    }

    int row = v->caret_row, col = v->caret_col;
    int trow = row, tcol = col;
    word_move(st, fwd ? +1 : -1, &trow, &tcol);

    BrdEditInfo ei;
    int nr, nc;
    bool ok;
    if (trow == row) {
        int count = fwd ? tcol - col : col - tcol;
        if (count < 1) return true;
        if (fwd) {
            ok = brd_doc_delete_fwd(doc, row, col, count, &ei);
            if (!ok) return false;
            es_after_edit(st, row, col, now_us, vp);
        } else {
            ok = brd_doc_backspace(doc, row, col, count, &ei, &nr, &nc);
            if (!ok) return false;
            es_after_edit(st, nr, nc, now_us, vp);
        }
    } else if (fwd) {
        ok = brd_doc_delete_fwd(doc, row, col, 1, &ei);
        if (!ok) return false;
        es_after_edit(st, row, col, now_us, vp);
    } else {
        ok = brd_doc_backspace(doc, row, 0, 1, &ei, &nr, &nc);
        if (!ok) return false;
        es_after_edit(st, nr, nc, now_us, vp);
    }
    notify_doc_changed(st, &ei);
    return true;
}

/* Ctrl+Y: delete whole lines. STREAM selection → its rows; last line of
 * the document only clears (its EOL has no successor to merge with). */
static bool es_delete_line(BrdEditState *st, uint64_t now_us,
                           const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return false;

    BrdOpSelSnap pre = sel_snap_of(st);   /* before any drop/clear */

    int r0, r1;
    if (v->sel_mode == BRD_SEL_BLOCK) {
        drop_block(st);
        r0 = r1 = v->caret_row;
    } else if (v->has_selection) {
        es_stream_selected_rows(v, &r0, &r1);
        brd_view_clear_selection(v);
    } else {
        r0 = r1 = v->caret_row;
    }

    int clears = r1 - r0 + 1;
    int last_len = (int)brd_doc_line_len(doc, r1);
    /* Clearing a non-final row also removes the EOL after it and pulls
     * the next line into r0: the range that really changes is [r0, r1+1]
     * (join at col 0). */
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

    int after = doc->line_count;
    int removed = before - after;
    BrdEditInfo rei;
    if (ok && removed == merges) {
        if (removed > 0)
            rei = es_range_ei(r0, 0, r0 + removed, 0, false);
        else
            rei = es_range_ei_len(r0, 0, r0, last_len, false,
                                  (uint32_t)last_len, 0);
    } else {
        rei = es_applied_group_ei(r0, 0, before, after, false, 0);
    }
    es_after_edit(st, r0, 0, now_us, vp);
    notify_doc_changed(st, &rei);
    return true;
}

/* ── undo / redo ────────────────────────────────────────────────────── */

/* Add one undo/redo step to the group total; false when the step is not a
 * same-row in-place edit with a known length. The accumulated row/col is
 * the group's net replacement span: the minimum column on one row. */
static bool es_acc_step_note(const BrdEditInfo *ei, int *row, int *col,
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
} EsNoteChain;

static void es_note_chain_init(EsNoteChain *c)
{
    c->v   = c->inline_buf;
    c->n   = 0;
    c->cap = (int)(sizeof c->inline_buf / sizeof c->inline_buf[0]);
    c->oom = false;
}

static void es_note_chain_push(EsNoteChain *c, const BrdEditInfo *ei)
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

static void es_note_chain_free(EsNoteChain *c)
{
    if (c->v != c->inline_buf) free(c->v);
}

static bool es_undo_redo(BrdEditState *st, bool redo, uint64_t now_us,
                         const BrdEditViewport *vp)
{
    BrdDoc *doc = st->view.doc;
    if (!doc) return false;

    typedef bool (*StepFn)(BrdDoc *, BrdEditInfo *, int *, int *,
                           bool *, BrdGroupRange *, BrdOpSelSnap *);
    StepFn step = redo ? brd_doc_redo : brd_doc_undo;

    BrdEditInfo ei = { 0 };
    int nr = 0, nc = 0;
    bool more = false;
    BrdGroupRange range;
    memset(&range, 0, sizeof(range));
    BrdOpSelSnap snap;
    memset(&snap, 0, sizeof(snap));  /* surviving value = completing op's */
    int before_lines = doc->line_count;
    uint32_t acc_old = 0, acc_new = 0;
    bool acc_ok = true;
    int acc_row = -1, acc_col = 0;
    EsNoteChain chain;
    es_note_chain_init(&chain);
    if (!step(doc, &ei, &nr, &nc, &more, &range, &snap)) return false;
    es_note_chain_push(&chain, &ei);
    acc_ok = es_acc_step_note(&ei, &acc_row, &acc_col, &acc_old, &acc_new)
             && acc_ok;
    while (more) {
        if (!step(doc, &ei, &nr, &nc, &more, &range, &snap)) break;
        es_note_chain_push(&chain, &ei);
        acc_ok = es_acc_step_note(&ei, &acc_row, &acc_col, &acc_old,
                                  &acc_new) && acc_ok;
    }
    brd_doc_undo_seal(doc);

    /* The wrap layout needs the NET effect: a step chain cannot be
     * applied step by step against the final document (an intermediate
     * row may no longer exist). Point mapping, on the other hand, is
     * exact only with the step chain. The wrap record rides along in the
     * note (consumed by the platform wrap layer, T1.4). */
    int after_lines = doc->line_count;
    int actual = after_lines - before_lines;
    BrdEditInfo wrap_ei;
    if (range.has_range) {
        bool is_insert = redo ? range.is_insert : !range.is_insert;
        int planned = is_insert ? (range.row1 - range.row0)
                                : -(range.row1 - range.row0);
        if (actual != planned) {
            wrap_ei = es_applied_group_ei(range.row0, range.col0,
                                          before_lines, after_lines,
                                          is_insert, nc);
        } else {
            wrap_ei = (acc_ok && range.row0 == range.row1)
                ? es_range_ei_len(range.row0, range.col0, range.row1,
                                  range.col1, is_insert, acc_old, acc_new)
                : es_range_ei(range.row0, range.col0, range.row1,
                              range.col1, is_insert);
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
            wrap_ei = es_applied_group_ei(wrap_ei.row, wrap_ei.col,
                                          before_lines, after_lines,
                                          actual > 0, wrap_ei.col);
    }

    /* Notify before the local restore: a line-prefix op's line_deltas
     * may point into the history payload, and restore/finish can touch
     * the pool. */
    if (chain.n > 0 && !chain.oom) {
        for (int i = 0; i + 1 < chain.n; i++)
            chain.v[i].next = &chain.v[i + 1];
        notify_doc_note(st, chain.v, &wrap_ei);
    } else {
        notify_doc_note(st, &ei, &wrap_ei);   /* OOM: last step only */
    }
    es_note_chain_free(&chain);

    /* The recorded pane state wins; without one (snapshot-less push
     * paths, commands that dropped the selection) fall back to the
     * group pivot and no selection — the old behavior. */
    if (es_snap_has_sel(&snap)) {
        restore_sel_state(st, &snap);
        brd_edit_finish_caret(st, vp, now_us);
    } else {
        if (range.has_range && !range.is_insert) {
            nr = range.row0;
            nc = range.col0;
        }
        brd_view_clear_selection(&st->view);
        es_after_edit(st, nr, nc, now_us, vp);
        st->anchor_row = st->view.caret_row;
        st->anchor_col = st->view.caret_col;
    }
    goal_of_caret(st);
    return true;
}

/* ── navigation to undecodable bytes ────────────────────────────────── */

static bool es_find_escape(BrdEditState *st, int dir, uint64_t now_us,
                           const BrdEditViewport *vp)
{
    if (!st->view.doc) return false;
    int out_row = 0;
    uint32_t out_col = 0;
    if (!brd_doc_find_escape(st->view.doc, st->view.caret_row,
                             (uint32_t)st->view.caret_col, dir,
                             &out_row, &out_col))
        return false;

    drop_block(st);
    brd_view_clear_selection(&st->view);
    st->anchor_row = out_row;
    st->anchor_col = (int)out_col;
    st->banchor_row = out_row;
    st->banchor_cell = (int32_t)brd_grid_cell_of_col(st->view.doc, out_row,
                                                     out_col);
    brd_edit_set_caret(st, out_row, (int)out_col, true);
    brd_edit_finish_caret(st, vp, now_us);
    return true;
}

/* ── command dispatcher ─────────────────────────────────────────────── */

bool brd_edit_cmd(BrdEditState *st, BrdEditCmd cmd, uint64_t now_us,
                  const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (!v->doc) return false;

    switch (cmd) {
    case BRD_EDIT_CMD_DELETE_BACK:
    case BRD_EDIT_CMD_DELETE_FWD:
        if (v->sel_mode == BRD_SEL_BLOCK)
            return false;   /* T1.3: axis delete / rectangle delete */
        return cmd == BRD_EDIT_CMD_DELETE_BACK
            ? es_backspace(st, now_us, vp)
            : es_delete_fwd(st, now_us, vp);
    case BRD_EDIT_CMD_DELETE_LINE:
        return es_delete_line(st, now_us, vp);
    case BRD_EDIT_CMD_DELETE_WORD_BACK:
        return es_delete_word(st, false, now_us, vp);
    case BRD_EDIT_CMD_DELETE_WORD_FWD:
        return es_delete_word(st, true, now_us, vp);
    case BRD_EDIT_CMD_UNDO:
        return es_undo_redo(st, false, now_us, vp);
    case BRD_EDIT_CMD_REDO:
        return es_undo_redo(st, true, now_us, vp);
    case BRD_EDIT_CMD_OUTDENT:
        return es_indent_lines(st, true, now_us, vp);
    case BRD_EDIT_CMD_CONVERT_SPACES:
        return es_convert_indent_lines(st, true, now_us, vp);
    case BRD_EDIT_CMD_CONVERT_TABS:
        return es_convert_indent_lines(st, false, now_us, vp);
    case BRD_EDIT_CMD_TRIM_TRAILING:
        return es_trim_trailing_ws(st, now_us, vp);
    case BRD_EDIT_CMD_TOGGLE_OVERWRITE:
        v->overwrite = !v->overwrite;
        brd_doc_undo_seal(v->doc);
        st->seal_armed = false;
        if (st->env.on_caret) st->env.on_caret(st->env.ud);
        return true;
    case BRD_EDIT_CMD_NEXT_UNDECODABLE:
        return es_find_escape(st, +1, now_us, vp);
    case BRD_EDIT_CMD_PREV_UNDECODABLE:
        return es_find_escape(st, -1, now_us, vp);
    default:
        return false;
    }
}

bool brd_edit_text(BrdEditState *st, const uint8_t *utf8, uint32_t len,
                   uint64_t now_us, const BrdEditViewport *vp)
{
    if (!st->view.doc || !utf8) return false;
    uint32_t i = 0;
    while (i < len) {
        uint8_t b = utf8[i];
        bool ok = true;
        if (b == '\r') {
            if (i + 1 < len && utf8[i + 1] == '\n') i++;
            ok = es_type_enter(st, now_us, vp);
        } else if (b == '\n') {
            ok = es_type_enter(st, now_us, vp);
        } else if (b == '\t') {
            ok = es_handle_tab(st, false, now_us, vp);
        } else if (b < 0x20 || b == 0x7F) {
            /* control characters and DEL are dropped */
        } else {
            uint32_t cp = brd_sesc_cp_at(utf8 + i, len - i);
            uint32_t sl = brd_sesc_seq_len(utf8 + i, len - i);
            if (sl > 4) sl = 1;
            if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFDu;
            ok = es_type_cp(st, cp, now_us, vp);
            i += sl;
            if (!ok) return false;
            continue;
        }
        if (!ok) return false;
        i++;
    }
    return true;
}

/* ── seal timer / dirty / sibling apply ─────────────────────────────── */

void brd_edit_tick(BrdEditState *st, uint64_t now_us)
{
    if (!st->seal_armed || now_us < st->seal_deadline) return;
    st->seal_armed = false;
    if (st->view.doc) brd_doc_undo_seal(st->view.doc);
}

bool brd_edit_dirty(const BrdDoc *doc, bool saved_once)
{
    return saved_once || (doc && doc->hist.pos > 0);
}

void brd_edit_apply_foreign(BrdEditState *st, const BrdEditNote *note,
                            const BrdEditViewport *vp)
{
    if (!note || !note->steps || !st->view.doc) return;
    brd_view_apply_edit(&st->view, note->steps);
    brd_view_apply_edit_point(&st->view, note->steps,
                              &st->anchor_row, &st->anchor_col);
    goal_of_caret(st);
    bracket_refresh(st);
    clamp_scroll(st, vp);
}

/* ── lifecycle ──────────────────────────────────────────────────────── */

void brd_edit_state_init(BrdEditState *st, BrdDoc *doc,
                         const BrdEditEnv *env)
{
    memset(st, 0, sizeof *st);
    st->view.doc = doc;
    if (env) st->env = *env;
    st->wrap_layout = brd_wrap_create();
    st->view.wrap_state = st->wrap_layout;   /* borrowed; wrap_on() still
                                              * requires view.wrap */
    st->view.caret_cell = -1;
    if (doc) goal_of_caret(st);
    bracket_refresh(st);
}

void brd_edit_state_close(BrdEditState *st)
{
    if (st->wrap_layout) {
        brd_wrap_destroy(st->wrap_layout);
        st->wrap_layout = NULL;
    }
    st->view.wrap_state = NULL;
}

BrdWrap *brd_edit_wrap(BrdEditState *st)
{
    return st->wrap_layout;
}

int32_t brd_edit_goal(const BrdEditState *st)
{
    return st->goal_cell;
}
