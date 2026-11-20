#include "brd_edit_state.h"
#include "brd_bracket.h"
#include "brd_grid.h"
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

static void caret_changed(BrdEditState *st, const BrdEditViewport *vp)
{
    ensure_caret_visible(st, vp);
    if (st->env.on_caret) st->env.on_caret(st->env.ud);
}

void brd_edit_finish_caret(BrdEditState *st, const BrdEditViewport *vp)
{
    clamp_scroll(st, vp);
    caret_changed(st, vp);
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
                   const BrdEditViewport *vp)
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
        brd_edit_finish_caret(st, vp);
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
        brd_edit_finish_caret(st, vp);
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
    brd_edit_finish_caret(st, vp);
    return true;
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
