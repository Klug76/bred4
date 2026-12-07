#include "brd_edit_state.h"
#include "brd_bracket.h"
#include "brd_cluster.h"
#include "brd_eaw.h"
#include "brd_grid.h"
#include "brd_oom.h"
#include "brd_word.h"
#include "diag/brd_diag.h"
#include "lex/brd_lex.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* Portable editing state machine, ported from the Win32 layer
 * (movement, editing, caret/goal/scroll/reveal). The
 * renderer-vtable seams are replaced: cluster steps go through
 * brd_doc_col_step / the deriv map, viewport sizes arrive as arguments,
 * the platform notifications become the BrdEditEnv callbacks. */

#define ES_V_SCROLL_MARGIN_ROWS 3
#define ES_H_SCROLL_MARGIN_CELLS 4
#define ES_UNDO_SEAL_US (1500u * 1000u)   /* win UNDO_SEAL_MS */
#define ES_ENTER_INDENT_COPY_MAX 4096u
#define ES_SCAN_STEP_ROWS 64              /* win SCAN_STEP_ROWS */
#define ES_WRAP_SCAN_CLUSTER_CAP 8192     /* win WRAP_SCAN_CLUSTER_CAP */
#define ES_MATCH_PEEK_CELLS 8             /* win MATCH_PEEK_CELLS */

/* ── block selection (T1.3) — forward declarations ──────────────────── */

static bool es_block_is_axis(const BrdEditState *st);
static bool es_block_axis_insert(BrdEditState *st, const uint8_t *payload,
                                 uint32_t len, uint64_t now_us,
                                 const BrdEditViewport *vp);
static bool es_block_axis_enter(BrdEditState *st, uint64_t now_us,
                                const BrdEditViewport *vp);
static bool es_block_axis_backspace(BrdEditState *st, uint64_t now_us,
                                    const BrdEditViewport *vp);
static bool es_block_axis_delete(BrdEditState *st, uint64_t now_us,
                                 const BrdEditViewport *vp);
static bool es_block_replace(BrdEditState *st, const uint8_t *payload,
                             uint32_t len, uint64_t now_us,
                             const BrdEditViewport *vp);
static bool es_block_delete(BrdEditState *st, uint64_t now_us,
                            const BrdEditViewport *vp);
static bool es_block_tab(BrdEditState *st, bool outdent, uint64_t now_us,
                         const BrdEditViewport *vp);
static bool es_block_collapse_to_cell(BrdEditState *st, int32_t cell,
                                      uint64_t now_us,
                                      const BrdEditViewport *vp);
static bool es_block_move(BrdEditState *st, BrdEditMove cmd, bool extend,
                          uint64_t now_us, const BrdEditViewport *vp);

/* ── small helpers ──────────────────────────────────────────────────── */

static bool wrap_on(const BrdEditState *st)
{
    return st->view.wrap && st->view.wrap_state != NULL;
}

static int line_len_of(BrdEditState *st, int row)
{
    BrdView *v = &st->view;
    if (row < 0 || row >= v->doc->line_count) return 0;
    return (int)brd_doc_line_len(v->doc, row);
}

static uint32_t edit_cell_of_col(const BrdEditState *st, int row, uint32_t col)
{
    const BrdView *v = &st->view;
    uint32_t cell = 0;
    if (wrap_on(st)
        && brd_wrap_byte_cell(v->wrap_state, v->doc, row, col, &cell))
        return cell;
    return brd_grid_cell_of_col(v->doc, row, col);
}

static uint32_t wrap_caret_cell(const BrdEditState *st)
{
    const BrdView *v = &st->view;
    return v->sel_mode == BRD_SEL_BLOCK
        ? (v->caret_cell > 0 ? (uint32_t)v->caret_cell : 0u)
        : edit_cell_of_col(st, v->caret_row, (uint32_t)v->caret_col);
}

static uint64_t wrap_caret_visual(const BrdEditState *st)
{
    const BrdView *v = &st->view;
    BrdWrapAffinity aff = v->caret_affinity == BRD_WRAP_AFFINITY_END
        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
    return brd_wrap_cell_to_visual(v->wrap_state, v->doc, v->caret_row,
                                   wrap_caret_cell(st), aff);
}

/* ── wrap management (T1.4, port of win_edit_view.c) ────────────────── */

/* Full cells that fit the viewport, floored at the wrap minimum: a
 * wrapped row is never narrower than BRD_EDIT_WRAP_MIN_WIDTH_CELLS. */
static uint32_t es_wrap_width(const BrdEditState *st,
                              const BrdEditViewport *vp)
{
    (void)st;
    int32_t w = vp ? vp->cells : 0;
    return w < BRD_EDIT_WRAP_MIN_WIDTH_CELLS ? BRD_EDIT_WRAP_MIN_WIDTH_CELLS
                                             : (uint32_t)w;
}

static bool es_wrap_ensure_layout(BrdEditState *st,
                                  const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (!v->doc) return false;
    if (!st->wrap_layout) {
        st->wrap_layout = brd_wrap_create();
        if (!st->wrap_layout) return false;
    }
    if (st->wrap_doc_id != v->doc->doc_id
        || brd_wrap_line_count(st->wrap_layout) != v->doc->line_count
        || brd_wrap_content_version(st->wrap_layout)
               != v->doc->content_version) {
        if (!brd_wrap_reset(st->wrap_layout, v->doc->line_count))
            return false;
        brd_wrap_note_version(st->wrap_layout, v->doc->content_version);
        st->wrap_doc_id    = v->doc->doc_id;
        st->wrap_scan_idle = false;
    }
    if (brd_wrap_tab_size(st->wrap_layout) != v->doc->tab_size) {
        if (!brd_wrap_set_tab_size(st->wrap_layout, v->doc->line_count,
                                   v->doc->tab_size))
            return false;
        brd_wrap_note_version(st->wrap_layout, v->doc->content_version);
        st->wrap_scan_idle = false;
    }
    uint32_t w = es_wrap_width(st, vp);
    if (brd_wrap_width(st->wrap_layout) != w) {
        if (!brd_wrap_set_width(st->wrap_layout, v->doc->line_count, w))
            return false;
        brd_wrap_note_version(st->wrap_layout, v->doc->content_version);
        st->wrap_scan_idle = false;
    }
    v->wrap       = true;
    v->wrap_state = st->wrap_layout;
    return true;
}

/* Measure the rows the viewport covers. The paint would measure them
 * anyway, but the reflow reveal and the first frame must see exact rows:
 * otherwise the rows between the anchor and the caret keep growing as
 * the scan refines them and the caret drifts out of the view. */
static void es_wrap_measure_viewport(BrdEditState *st,
                                     const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (!wrap_on(st) || !v->doc) return;
    for (int32_t k = 0; k < vp->rows; k++) {
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(v->wrap_state, v->doc,
                                    (int64_t)v->v_scroll + k, &wr))
            break;
    }
}

static void es_wrap_anchor_clear(BrdEditState *st)
{
    st->wrap_anchor = false;
}

/* Pin whatever the viewport shows now: the anchor follows viewport moves
 * made while the layout is still converging. */
static void es_wrap_anchor_reseat(BrdEditState *st)
{
    BrdView *v = &st->view;
    BrdWrapRow wr;
    if (!v->doc || !v->wrap_state
        || !brd_wrap_visual_to_row(v->wrap_state, v->doc, v->v_scroll, &wr)) {
        es_wrap_anchor_clear(st);
        return;
    }
    st->wrap_anchor      = true;
    st->wrap_anchor_line = wr.line;
    st->wrap_anchor_row  = wr.row;
    st->wrap_anchor_vrow = v->v_scroll;
}

/* Rows above the anchor are estimates until the scan reaches them, so
 * line_first_row undercounts: move v_scroll by the same amount to keep
 * the viewport content in place. */
static void es_wrap_anchor_apply(BrdEditState *st)
{
    BrdView *v = &st->view;
    if (!st->wrap_anchor) return;
    if (!v->doc || !v->wrap_state
        || st->wrap_anchor_line < 0
        || st->wrap_anchor_line >= v->doc->line_count) {
        es_wrap_anchor_clear(st);
        return;
    }
    if (v->v_scroll != st->wrap_anchor_vrow) {
        es_wrap_anchor_reseat(st);
        return;
    }
    int64_t vr = (int64_t)brd_wrap_line_first_row(v->wrap_state,
                                                 st->wrap_anchor_line)
               + st->wrap_anchor_row;
    if (vr > INT32_MAX) vr = INT32_MAX;
    v->v_scroll = (int32_t)vr;
    st->wrap_anchor_vrow = (int32_t)vr;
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
    if (!st->brackets_enabled) {
        v->brk_kind = 0;
        return;
    }
    if (!st->focused) {
        /* a pair belongs to the focused pane; the cache is rebuilt when
         * focus returns so a search that moved the caret still counts */
        v->brk_kind = 0;
        st->brk_row = -1;
        return;
    }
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
 * caller supplies one). A stale mega-line count is "unknown", not
 * "past EOL": a cell the grid cannot resolve refuses the placement
 * (false, the caret is untouched) instead of parking at the line end;
 * a known byte column or the goal window still place it. */
bool brd_edit_set_caret_cell(BrdEditState *st, int row, int32_t cell,
                             int byte_col, bool update_goal)
{
    BrdView *v = &st->view;
    if (!v->doc) return false;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    if (row < 0) row = 0;
    int len = (int)brd_doc_line_len(v->doc, row);
    if (cell < 0) cell = 0;

    uint32_t cells_u = 0;
    int32_t cells = 0;
    bool known = brd_grid_line_cells_bounded(v->doc, row,
                                             BRD_GRID_MARK_CELLS, &cells_u);
    if (known)
        cells = (int32_t)cells_u;
    bool byte_known = byte_col >= 0 && byte_col <= len;
    bool keep_cell = v->vspace && !wrap_on(st);

    if (known && cell >= cells) {
        /* past EOL, proven by the exact count */
        if (!byte_known) byte_col = len;
    } else {
        /* inside the line, or the count is unknown: the byte column or
         * the goal window must resolve the cell */
        if (!byte_known) {
            byte_col = col_of_cell(st, row, cell);
            if (byte_col < 0) return false;
        }
        if (!keep_cell) {
            brd_edit_set_caret(st, row, byte_col, update_goal);
            return true;
        }
    }
    v->caret_row  = row;
    v->caret_col  = byte_col;
    v->caret_cell = cell;
    v->caret_voff = known && cell > cells ? cell - cells : 0;
    v->caret_affinity = BRD_WRAP_AFFINITY_START;
    if (update_goal) goal_of_caret(st);
    bracket_refresh(st);
    return true;
}

/* ── scroll ─────────────────────────────────────────────────────────── */

static int32_t max_scroll_v(const BrdEditState *st,
                            const BrdEditViewport *vp)
{
    int64_t max_v;
    if (wrap_on(st)) {
        max_v = (int64_t)brd_wrap_total_rows(st->view.wrap_state)
              - vp->rows;
    } else {
        max_v = (int64_t)st->view.doc->line_count - vp->rows;
    }
    if (max_v > 0) max_v += ES_V_SCROLL_MARGIN_ROWS;
    /* the anchor names a row in a layout whose rows above are estimates:
     * their undercounted total would clamp the pinned content away */
    if (st->wrap_anchor && max_v < (int64_t)st->view.v_scroll)
        max_v = st->view.v_scroll;
    if (max_v > INT32_MAX) max_v = INT32_MAX;
    return max_v < 0 ? 0 : (int32_t)max_v;
}

static int32_t max_scroll_h(const BrdEditState *st,
                            const BrdEditViewport *vp)
{
    const BrdView *v = &st->view;
    int32_t content = wrap_on(st)
        ? (int32_t)brd_wrap_width(v->wrap_state)
        : (int32_t)v->doc->max_cells;
    if (!wrap_on(st) && v->caret_cell >= 0
        && (v->vspace || v->sel_mode == BRD_SEL_BLOCK)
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
    if (st->view.v_scroll == val) return;
    st->view.v_scroll = val;
    if (st->wrap_anchor) es_wrap_anchor_reseat(st);
    es_wrap_measure_viewport(st, vp);
}

static void scroll_to_cells(BrdEditState *st, int32_t val,
                            const BrdEditViewport *vp)
{
    if (val < 0) val = 0;
    if (val > max_scroll_h(st, vp)) val = max_scroll_h(st, vp);
    if (st->view.h_scroll == val) return;
    st->view.h_scroll = val;
}

/* ── reveal ─────────────────────────────────────────────────────────── */

/* Caret column in scroll coordinates: a screen cell inside the wrapped
 * row, a grid cell otherwise. False when the wrapped row is not
 * resolvable yet. */
static bool caret_scroll_cell(const BrdEditState *st, int64_t vrow,
                              int32_t *cell)
{
    const BrdView *v = &st->view;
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

void brd_edit_reveal_caret(BrdEditState *st, const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc) return;
    clamp_scroll(st, vp);
    ensure_caret_visible(st, vp);
}

int32_t brd_edit_max_scroll_v(const BrdEditState *st,
                              const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc) return 0;
    return max_scroll_v(st, vp);
}

int32_t brd_edit_max_scroll_h(const BrdEditState *st,
                              const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc) return 0;
    return max_scroll_h(st, vp);
}

void brd_edit_clamp_scroll(BrdEditState *st, const BrdEditViewport *vp)
{
    if (!st || !vp) return;
    clamp_scroll(st, vp);
}

void brd_edit_scroll_to_rows(BrdEditState *st, int32_t rows,
                             const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc) return;
    scroll_to_rows(st, rows, vp);
}

void brd_edit_scroll_to_cells(BrdEditState *st, int32_t cells,
                              const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc) return;
    scroll_to_cells(st, cells, vp);
}

void brd_edit_set_scroll(BrdEditState *st, int32_t rows, int32_t cells,
                         const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc) return;
    scroll_to_rows(st, rows, vp);
    scroll_to_cells(st, cells, vp);
    clamp_scroll(st, vp);
}

void brd_edit_ensure_caret_visible(BrdEditState *st,
                                   const BrdEditViewport *vp)
{
    if (!st || !vp) return;
    ensure_caret_visible(st, vp);
}

bool brd_edit_caret_in_viewport(const BrdEditState *st,
                                const BrdEditViewport *vp)
{
    if (!st || !vp) return false;
    const BrdView *v = &st->view;
    if (!v->doc) return false;
    int64_t vr = wrap_on(st) ? (int64_t)wrap_caret_visual(st)
                             : (int64_t)v->caret_row;
    if (vr < v->v_scroll || vr >= (int64_t)v->v_scroll + vp->rows)
        return false;
    int32_t cell;
    if (!caret_scroll_cell(st, vr, &cell)) return true;
    return cell >= v->h_scroll
        && cell < v->h_scroll + vp->cells - 1;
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

void brd_edit_goto_line(BrdEditState *st, int line, uint64_t now_us,
                        const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (!v->doc) return;
    int row = line > 0 ? line - 1 : 0;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    drop_block(st);
    brd_view_clear_selection(v);
    v->caret_affinity = BRD_WRAP_AFFINITY_START;
    brd_edit_set_caret(st, row, 0, true);
    st->anchor_row   = v->caret_row;
    st->anchor_col   = v->caret_col;
    st->banchor_row  = v->caret_row;
    st->banchor_cell = 0;
    brd_edit_finish_caret(st, vp, now_us);
}

/* ── wrap management: public entry points ───────────────────────────── */

bool brd_edit_set_wrap(BrdEditState *st, bool on, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (!v->doc) return false;
    if (on == wrap_on(st)) return true;
    /* an off-screen caret must not pull the viewport back */
    bool caret_visible = brd_edit_caret_in_viewport(st, vp);
    es_wrap_anchor_clear(st);

    if (on) {
        if (!es_wrap_ensure_layout(st, vp)) return false;
        /* a STREAM selection is logical (byte columns), so it survives the
         * toggle; BLOCK is unavailable under wrap and has to go */
        if (v->sel_mode == BRD_SEL_BLOCK) drop_block(st);

        /* the top logical line becomes the top visual row */
        int32_t top = v->v_scroll;
        if (top < 0) top = 0;
        if (top >= v->doc->line_count) top = v->doc->line_count - 1;
        bool caret_in_view = v->caret_row >= top
                          && v->caret_row < top + vp->rows;
        int64_t vr = (int64_t)brd_wrap_line_first_row(v->wrap_state, top);
        v->v_scroll = vr > INT32_MAX ? INT32_MAX : (int32_t)vr;

        /* Unmeasured lines read as one row: measure the ones the reveal
         * decision depends on first, or the first paint reflows them and
         * the caret drops below the viewport. */
        if (caret_in_view) {
            for (int line = top; line <= v->caret_row; line++)
                brd_wrap_ensure_line(v->wrap_state, v->doc, line);
        }

        /* Pin the top line while the background scan turns the rows above
         * it from estimates into real counts; scroll_to_rows reseats the
         * anchor when the reveal below moves the viewport. */
        st->wrap_anchor      = true;
        st->wrap_anchor_line = top;
        st->wrap_anchor_row  = 0;
        st->wrap_anchor_vrow = v->v_scroll;
        /* h_scroll survives as a screen offset; clamp_scroll below puts it
         * into the wrap range (0 unless the pane is below the width floor) */
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        brd_edit_set_caret(st, v->caret_row, v->caret_col, true);
    } else {
        BrdWrapRow wr;
        if (v->wrap_state
            && brd_wrap_visual_to_row(v->wrap_state, v->doc,
                                      v->v_scroll, &wr))
            v->v_scroll = wr.line;
        v->wrap       = false;
        v->wrap_state = NULL;
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        brd_edit_set_caret(st, v->caret_row, v->caret_col, true);
    }
    clamp_scroll(st, vp);
    if (caret_visible) ensure_caret_visible(st, vp);
    return true;
}

/* Pane width or document shape changed: re-measure when wrap is on.
 * A width change invalidates every break, so v_scroll -- a visual row
 * index -- would keep its number but change its content. The top row is
 * captured before the commit and remapped at the new width; it stays
 * pinned until the scan has made the rows above it exact. */
uint32_t brd_edit_wrap_sync(BrdEditState *st, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (!wrap_on(st) || !v->doc) return 0;

    BrdWrap *w = v->wrap_state;
    uint32_t width = es_wrap_width(st, vp);
    bool tab_changed = brd_wrap_tab_size(w) != v->doc->tab_size;
    bool shape_before = st->wrap_doc_id != v->doc->doc_id
        || brd_wrap_line_count(w) != v->doc->line_count
        || (!tab_changed
            && brd_wrap_content_version(w) != v->doc->content_version);

    BrdWrapRow top = { 0 };
    bool have_top = false;
    if (!shape_before && v->v_scroll > 0
        && (tab_changed || brd_wrap_width(w) != width)) {
        /* capture before the tab-size reset drops every break: the old
         * breaks define what the viewport shows now */
        have_top = brd_wrap_visual_to_row(w, v->doc, v->v_scroll, &top);
    }

    if (tab_changed) {
        if (!brd_wrap_set_tab_size(w, v->doc->line_count,
                                   v->doc->tab_size))
            return 0;
        brd_wrap_note_version(w, v->doc->content_version);
        st->wrap_scan_idle = false;
        es_wrap_anchor_clear(st);
    }

    bool shape_changed = false;
    if (st->wrap_doc_id != v->doc->doc_id
        || brd_wrap_line_count(w) != v->doc->line_count
        || brd_wrap_content_version(w) != v->doc->content_version) {
        if (brd_wrap_reset(w, v->doc->line_count)) {
            brd_wrap_note_version(w, v->doc->content_version);
            st->wrap_doc_id    = v->doc->doc_id;
            st->wrap_scan_idle = false;
            shape_changed = true;
        }
    }
    if (shape_changed) es_wrap_anchor_clear(st);

    if (brd_wrap_width(w) == width && !tab_changed) return 0;

    uint32_t flags = 0;
    if (st->focused) {
        int64_t vr = (int64_t)wrap_caret_visual(st);
        if (vr >= v->v_scroll
            && vr < (int64_t)v->v_scroll + vp->rows)
            flags |= BRD_EDIT_WRAP_SYNC_CARET_VISIBLE;
    }

    if (!brd_wrap_set_width(w, v->doc->line_count, width))
        return 0;
    brd_wrap_note_version(v->wrap_state, v->doc->content_version);
    st->wrap_scan_idle = false;
    flags |= BRD_EDIT_WRAP_SYNC_WIDTH_CHANGED;

    if (have_top) {
        uint32_t row = brd_wrap_row_of_cell(v->wrap_state, v->doc, top.line,
                                            top.start_cell,
                                            BRD_WRAP_AFFINITY_START);
        int64_t vr = (int64_t)brd_wrap_line_first_row(v->wrap_state, top.line)
                   + row;
        if (vr > INT32_MAX) vr = INT32_MAX;
        v->v_scroll = (int32_t)vr;
        st->wrap_anchor      = true;
        st->wrap_anchor_line = top.line;
        st->wrap_anchor_row  = row;
        st->wrap_anchor_vrow = (int32_t)vr;
    }
    es_wrap_measure_viewport(st, vp);
    return flags;
}

/* One background scan quantum (the wrap part of the win scan tick); the
 * platform loops the call inside its own time budget. */
bool brd_edit_scan_step(BrdEditState *st, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return false;

    bool any = false;
    if (doc->max_scan_active) {
        bool done = false;
        brd_doc_max_cells_scan_step(doc, ES_SCAN_STEP_ROWS, &done);
        any = true;
        if (!doc->max_scan_active)
            clamp_scroll(st, vp);   /* the pass published exact max_cells */
    }
    if (!wrap_on(st) || st->wrap_scan_idle) return any;

    /* a viewport move outside the reflow makes the old anchor stale;
     * re-pin before the sums change under it */
    if (st->wrap_anchor && v->v_scroll != st->wrap_anchor_vrow)
        es_wrap_anchor_reseat(st);

    bool done = false;
    if (!brd_wrap_scan_step(v->wrap_state, doc, ES_SCAN_STEP_ROWS,
                            ES_WRAP_SCAN_CLUSTER_CAP, &done))
        return any;
    any = true;
    if (done) {
        /* a full pass converted every estimate: totals are honest */
        st->wrap_scan_idle = true;
    }
    if (st->wrap_anchor) es_wrap_anchor_apply(st);
    clamp_scroll(st, vp);
    if (st->wrap_scan_idle) es_wrap_anchor_clear(st);
    return any;
}

bool brd_edit_wrap_scan_pending(const BrdEditState *st)
{
    return st && wrap_on(st) && !st->wrap_scan_idle;
}

/* ── env setters (T5.2a) ────────────────────────────────────────────── */

void brd_edit_set_clip_eol(BrdEditState *st, BrdEol eol)
{
    if (st) st->clip_eol = eol;
}

void brd_edit_set_vspace(BrdEditState *st, bool on,
                         const BrdEditViewport *vp)
{
    if (!st || !st->view.doc) return;
    BrdView *v = &st->view;
    if (v->vspace == on) return;
    bool caret_visible = vp ? brd_edit_caret_in_viewport(st, vp) : false;
    v->vspace = on;
    if (!on && v->caret_cell >= 0 && v->sel_mode != BRD_SEL_BLOCK)
        brd_edit_set_caret(st, v->caret_row, v->caret_col, true);
    if (vp) clamp_scroll(st, vp);
    if (st->focused && vp && caret_visible) ensure_caret_visible(st, vp);
}

void brd_edit_set_focus(BrdEditState *st, bool focused)
{
    if (!st || st->focused == focused) return;
    st->focused = focused;
    bracket_refresh(st);
}

void brd_edit_set_highlight_brackets(BrdEditState *st, bool on)
{
    if (!st || st->brackets_enabled == on) return;
    st->brackets_enabled = on;
    if (on) st->brk_row = -1;
    bracket_refresh(st);
}

void brd_edit_refresh_brackets(BrdEditState *st)
{
    if (st) bracket_refresh(st);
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

/* Home target for a plain caret: the first non-space cell (tabs count as
 * tab stops); a second Home goes to cell 0. */
static int32_t es_first_nonspace_cell(BrdDoc *doc, int row)
{
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    int tab = doc->tab_size > 0 ? doc->tab_size : 1;
    int32_t cell = 0;
    for (uint32_t i = 0; i < lb.len; i++) {
        uint8_t b = lb.ptr[i];
        if (b == ' ') {
            cell++;
        } else if (b == '\t') {
            cell += tab - cell % tab;
        } else {
            break;
        }
    }
    return cell;
}

bool brd_edit_move(BrdEditState *st, BrdEditMove cmd, bool extend,
                   uint64_t now_us, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return false;

    switch (cmd) {
    case BRD_EDIT_MOVE_BLOCK_CHAR_LEFT:
    case BRD_EDIT_MOVE_BLOCK_CHAR_RIGHT:
    case BRD_EDIT_MOVE_BLOCK_LINE_UP:
    case BRD_EDIT_MOVE_BLOCK_LINE_DOWN:
    case BRD_EDIT_MOVE_BLOCK_PAGE_UP:
    case BRD_EDIT_MOVE_BLOCK_PAGE_DOWN:
        return es_block_move(st, cmd, extend, now_us, vp);
    default:
        break;
    }

    /* End/Home with a BLOCK collapse it into the aligned caret axis: the
     * shared cell follows the active row, short rows stay virtual. */
    if (!extend && v->sel_mode == BRD_SEL_BLOCK
        && (cmd == BRD_EDIT_MOVE_LINE_START
            || cmd == BRD_EDIT_MOVE_LINE_END)) {
        int32_t target;
        if (cmd == BRD_EDIT_MOVE_LINE_END) {
            target = (int32_t)brd_grid_line_cells(doc, v->caret_row);
        } else {
            target = es_first_nonspace_cell(doc, v->caret_row);
            if (v->caret_cell == target) target = 0;
        }
        if (es_block_collapse_to_cell(st, target, now_us, vp)) return true;
    }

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

    if (vcell >= 0) {
        /* a cell the stale line refuses drops the exact cell but keeps
         * the arm's resolved column */
        if (!brd_edit_set_caret_cell(st, row, vcell, -1, !vertical))
            brd_edit_set_caret(st, row, col, !vertical);
    } else {
        brd_edit_set_caret(st, row, col, !vertical);
    }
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

void brd_edit_sel_snap(const BrdEditState *st, BrdOpSelSnap *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (st) *out = sel_snap_of(st);
}

bool brd_edit_sel_restore(BrdEditState *st, const BrdOpSelSnap *snap)
{
    if (!st || !es_snap_has_sel(snap)) return false;
    restore_sel_state(st, snap);
    return true;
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

/* ── wrap invalidation after an edit (T1.4, port of win_edit_view.c) ── */

/* Apply one edit notification to the pane's wrap layout: a single-line
 * edit realigns its breaks in place; structural and range edits shift
 * the layout and re-measure the surviving lines. Runs in the editing
 * pane before the caret reveal and in every sibling on DOC_APPLY.
 * Range notifications carry only the SIGN of delta_cols (brd_view.c);
 * their real byte lengths travel in range_* and, when known, a
 * same-row range realigns precisely instead of re-measuring. */
static void es_wrap_note_edit_one(BrdEditState *st, const BrdEditInfo *ei)
{
    BrdView *v = &st->view;
    if (!wrap_on(st) || !ei || !v->doc) return;
    BrdWrap *w   = v->wrap_state;
    BrdDoc  *doc = v->doc;
    st->wrap_scan_idle = false;

    if (ei->is_block) {
        /* multi-line replace: the line count changes per run, so the
         * breaks are re-measured lazily from a clean layout */
        (void)brd_wrap_reset(w, doc->line_count);
        return;
    }

    if (ei->is_series) {
        /* replace-all: same line count, per-row in-line spans */
        for (int i = 0; i < ei->series_count; i++) {
            int r = (int)brd_edit_series_u32(ei, i, 0);
            if (r >= 0 && r < doc->line_count)
                brd_wrap_line_invalidate(w, r);
        }
        return;
    }

    if (ei->is_line_prefix) {
        /* indent/outdent: prefixes changed, the line count did not */
        int r1 = ei->row + (ei->delta_rows > 0 ? ei->delta_rows : 0);
        if (r1 >= doc->line_count) r1 = doc->line_count - 1;
        for (int r = ei->row; r <= r1; r++)
            brd_wrap_line_invalidate(w, r);
        return;
    }

    if (ei->is_range) {
        if (ei->delta_rows > 0) {
            brd_wrap_lines_inserted(w, ei->row + 1, ei->delta_rows);
            int r1 = ei->row + ei->delta_rows;
            if (r1 >= doc->line_count) r1 = doc->line_count - 1;
            for (int r = ei->row; r <= r1; r++)
                brd_wrap_line_invalidate(w, r);
        } else if (ei->delta_rows < 0) {
            brd_wrap_lines_removed(w, ei->row + 1, -ei->delta_rows);
            brd_wrap_line_invalidate(w, ei->row);
        } else if (ei->range_len_known && brd_wrap_line_exact(w, ei->row)) {
            /* same-row range with real byte lengths: realign in place */
            uint32_t edit_byte = ei->col > 0 ? (uint32_t)ei->col : 0u;
            uint32_t edit_cell = edit_cell_of_col(st, ei->row, edit_byte);
            brd_wrap_line_edited(w, doc, ei->row, edit_cell, edit_byte,
                                 ei->range_old_len, ei->range_new_len);
        } else {
            brd_wrap_line_invalidate(w, ei->row);
        }
        return;
    }

    if (ei->delta_rows > 0) {          /* Enter: `row` was split */
        brd_wrap_line_split(w, doc, ei->row, (uint32_t)ei->col);
        return;
    }
    if (ei->delta_rows < 0) {          /* merge: row+1 folded into row */
        brd_wrap_line_merge(w, doc, ei->row, (uint32_t)ei->col);
        return;
    }

    /* same-line edit: keep the exact breaks and realign from the edit */
    uint32_t old_len = 0, new_len = 0;
    if (ei->range_len_known) {
        old_len = ei->range_old_len;
        new_len = ei->range_new_len;
    } else if (ei->delta_cols > 0) {
        new_len = (uint32_t)ei->delta_cols;
    } else if (ei->delta_cols < 0) {
        old_len = (uint32_t)(-ei->delta_cols);
    } else {
        /* equal-length replacement (overwrite): lengths unknown */
        brd_wrap_line_invalidate(w, ei->row);
        return;
    }
    if (!brd_wrap_line_exact(w, ei->row)) return;
    uint32_t edit_byte = ei->col > 0 ? (uint32_t)ei->col : 0u;
    uint32_t edit_cell = edit_cell_of_col(st, ei->row, edit_byte);
    brd_wrap_line_edited(w, doc, ei->row, edit_cell, edit_byte,
                         old_len, new_len);
}

/* Apply the edit's row delta, then reconcile the layout with the actual
 * line count: a group note describes one range (say, the selection part
 * of a paste), while the group may also insert or remove rows. Fixing the
 * difference at the edit point keeps every other line's breaks. */
static void es_wrap_note_edit(BrdEditState *st, const BrdEditInfo *ei)
{
    for (const BrdEditInfo *e = ei; e; e = e->next)
        es_wrap_note_edit_one(st, e);
    if (wrap_on(st) && st->view.wrap_state && st->view.doc) {
        BrdWrap *w = st->view.wrap_state;
        int diff = st->view.doc->line_count
                 - (int)brd_wrap_line_count(w);
        int at = ei->row + 1;
        if (at >= (int)brd_wrap_line_count(w))
            at = (int)brd_wrap_line_count(w) - 1;
        if (at < 0) at = 0;
        if (diff > 0)
            brd_wrap_lines_inserted(w, at, diff);
        else if (diff < 0)
            brd_wrap_lines_removed(w, at, -diff);
        brd_wrap_note_version(w, st->view.doc->content_version);
    }
    if (wrap_on(st) && st->wrap_anchor) es_wrap_anchor_reseat(st);
}

void brd_edit_wrap_note(BrdEditState *st, const BrdEditInfo *ei)
{
    if (!st || !ei || !st->view.doc) return;
    es_wrap_note_edit(st, ei);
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

/* Same for a bulk insert: single-piece blobs stay on one row. */
static bool es_range_insert_bytes(const BrdEditInfo *ins_ei, uint32_t *out_len)
{
    if (ins_ei->delta_rows != 0 || ins_ei->delta_cols <= 0) return false;
    *out_len = (uint32_t)ins_ei->delta_cols;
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

/* Net wrap record of a multi-row group: the row mapping of a group whose
 * line count did not move as planned cannot be expressed as one precise
 * range, but every row the group could have touched is known. The layout
 * only needs those rows re-measured; es_wrap_note_edit reconciles the
 * line count afterwards. */
static BrdEditInfo es_wrap_rows_ei(int r0, int span)
{
    BrdEditInfo ei = { 0 };
    ei.row = r0;
    ei.is_line_prefix = true;
    ei.delta_rows = span > 0 ? span : 0;
    return ei;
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
    /* wrap note override: an Enter's split rides alone (the indent
     * insert lands inside the split's re-measured halves) */
    const BrdEditInfo *wrap_note;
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
    es_wrap_note_edit(tx->st, &tx->del_ei);
    tx->del_note_valid = true;
}

static void es_txn_finish(EsTxn *tx, const BrdEditInfo *ins_note,
                          int nr, int nc, bool post_sel, uint64_t now_us,
                          const BrdEditViewport *vp)
{
    const BrdEditInfo *wrap = tx->wrap_note ? tx->wrap_note : ins_note;
    if (wrap) es_wrap_note_edit(tx->st, wrap);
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
    if (note) {
        /* The note's wrap record is the step chain itself: a sibling's
         * layout starts at the pre-transaction state and must see the
         * selection delete as well as the insert (the editing pane
         * already applied the delete in es_txn_note_delete). */
        notify_doc_note(tx->st, note, note);
    }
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
    es_wrap_note_edit(st, &rei);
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

    if (v->sel_mode == BRD_SEL_BLOCK) {
        uint8_t cp_bytes[8];
        int cp_len = brd_sesc_put_cp(cp_bytes, cp);
        if (cp_len <= 0) cp_len = brd_sesc_put_cp(cp_bytes, 0xFFFDu);
        return es_block_is_axis(st)
            ? es_block_axis_insert(st, cp_bytes, (uint32_t)cp_len,
                                   now_us, vp)
            : es_block_replace(st, cp_bytes, (uint32_t)cp_len, now_us, vp);
    }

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
    if (es_block_is_axis(st))
        return es_block_axis_enter(st, now_us, vp);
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

/* ── mouse selection (T5.2a, port of win_edit_input.c / mac EditView) ─ */

enum {
    ES_DRAG_NONE = 0,
    ES_DRAG_STREAM,
    ES_DRAG_BLOCK,
    ES_DRAG_WORD
};

static void es_notify_caret(BrdEditState *st)
{
    if (st->env.on_caret) st->env.on_caret(st->env.ud);
}

static void es_clamp_hit(const BrdEditState *st, const BrdEditHit *hit,
                         int *out_row, uint32_t *out_col)
{
    const BrdView *v = &st->view;
    int row = hit->row;
    if (row < 0) row = 0;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    int32_t col = hit->col < 0 ? 0 : hit->col;
    uint32_t len = brd_doc_line_len(v->doc, row);
    if ((uint32_t)col > len) col = (int32_t)len;
    *out_row = row;
    *out_col = (uint32_t)col;
}

/* Place the caret from a platform hit: the vspace path keeps the clicked
 * cell, the wrap path keeps the row edge affinity. A cell the stale line
 * refuses falls back to the hit's byte column. */
static void es_place_hit(BrdEditState *st, const BrdEditHit *hit)
{
    BrdView *v = &st->view;
    if (!wrap_on(st) && v->vspace && hit->cell >= 0) {
        if (!brd_edit_set_caret_cell(st, hit->row, hit->cell, -1, true))
            brd_edit_set_caret(st, hit->row, hit->col, true);
    } else {
        brd_edit_set_caret(st, hit->row, hit->col, true);
    }
    if (wrap_on(st))
        v->caret_affinity = hit->affinity == BRD_WRAP_AFFINITY_END
            ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
}

static int32_t es_hit_cell(const BrdEditState *st, const BrdEditHit *hit)
{
    if (hit->cell >= 0) return hit->cell;
    int row;
    uint32_t col;
    es_clamp_hit(st, hit, &row, &col);
    return (int32_t)edit_cell_of_col(st, row, col);
}

static bool es_click_block(BrdEditState *st, const BrdEditHit *hit)
{
    BrdView *v = &st->view;
    if (wrap_on(st)) return false;
    int row;
    uint32_t col;
    es_clamp_hit(st, hit, &row, &col);
    int32_t cell = hit->cell >= 0 ? hit->cell
                                  : (int32_t)edit_cell_of_col(st, row, col);
    if (cell < 0) cell = 0;
    brd_view_clear_selection(v);
    st->banchor_row  = row;
    st->banchor_cell = cell;
    es_block_set_active(st, row, cell);
    brd_view_set_block(v, row, cell, v->caret_row, v->caret_cell);
    st->drag_mode = ES_DRAG_BLOCK;
    return true;
}

bool brd_edit_click(BrdEditState *st, BrdEditClick kind,
                    const BrdEditHit *hit, uint64_t now_us,
                    const BrdEditViewport *vp)
{
    if (!st || !hit || !vp || !st->view.doc) return false;
    BrdView *v = &st->view;

    switch (kind) {
    case BRD_EDIT_CLICK_BLOCK:
        if (!es_click_block(st, hit)) return false;
        brd_edit_finish_caret(st, vp, now_us);
        return true;

    case BRD_EDIT_CLICK_EXTEND:
        if (v->sel_mode == BRD_SEL_BLOCK && v->has_selection) {
            if (wrap_on(st)) return false;
            if (!brd_edit_extend_block(st, hit->row, es_hit_cell(st, hit)))
                return false;
        } else {
            if (!v->has_selection) {
                st->anchor_row = v->caret_row;
                st->anchor_col = v->caret_col;
            }
            es_place_hit(st, hit);
            brd_view_set_stream(v, st->anchor_row, st->anchor_col,
                                v->caret_row, v->caret_col);
            st->drag_mode = ES_DRAG_STREAM;
        }
        brd_edit_finish_caret(st, vp, now_us);
        return true;

    case BRD_EDIT_CLICK_WORD: {
        int row;
        uint32_t col;
        es_clamp_hit(st, hit, &row, &col);
        BrdLineBytes lb = brd_doc_line_bytes(v->doc, row);
        uint32_t s = col, e = col;
        if (lb.ptr) brd_word_expand(lb.ptr, lb.len, col, &s, &e);
        st->anchor_row = row;
        st->anchor_col = (int)s;
        brd_view_set_stream(v, row, (int)s, row, (int)e);
        st->drag_mode = ES_DRAG_WORD;
        brd_edit_set_caret(st, row, (int)e, true);
        if (wrap_on(st))
            v->caret_affinity = hit->affinity == BRD_WRAP_AFFINITY_END
                ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
        brd_edit_finish_caret(st, vp, now_us);
        return true;
    }

    case BRD_EDIT_CLICK_LINE: {
        int row;
        uint32_t col;
        es_clamp_hit(st, hit, &row, &col);
        uint32_t len = brd_doc_line_len(v->doc, row);
        st->anchor_row = row;
        st->anchor_col = 0;
        brd_view_set_stream(v, row, 0, row, (int)len);
        st->drag_mode = ES_DRAG_STREAM;
        brd_edit_finish_caret(st, vp, now_us);
        return true;
    }

    case BRD_EDIT_CLICK:
    default:
        drop_block(st);
        brd_view_clear_selection(v);
        es_place_hit(st, hit);
        st->anchor_row   = v->caret_row;
        st->anchor_col   = v->caret_col;
        st->banchor_row  = v->caret_row;
        st->banchor_cell = (int32_t)edit_cell_of_col(
            st, v->caret_row, (uint32_t)v->caret_col);
        st->drag_mode = ES_DRAG_STREAM;
        brd_edit_finish_caret(st, vp, now_us);
        return true;
    }
}

void brd_edit_drag_to(BrdEditState *st, const BrdEditHit *hit,
                      uint64_t now_us, const BrdEditViewport *vp)
{
    (void)now_us;
    (void)vp;
    if (!st || !hit || !st->view.doc || st->drag_mode == ES_DRAG_NONE) return;
    BrdView *v = &st->view;

    if (st->drag_mode == ES_DRAG_BLOCK) {
        if (wrap_on(st)) {
            /* a block rectangle cannot survive into wrap mode */
            st->drag_mode = ES_DRAG_STREAM;
        } else {
            int32_t cell = es_hit_cell(st, hit);
            es_block_set_active(st, hit->row, cell);
            brd_view_set_block(v, st->banchor_row, st->banchor_cell,
                               v->caret_row, v->caret_cell);
            es_notify_caret(st);
            return;
        }
    }

    if (st->drag_mode == ES_DRAG_WORD) {
        int row;
        uint32_t col;
        es_clamp_hit(st, hit, &row, &col);
        BrdLineBytes lb = brd_doc_line_bytes(v->doc, row);
        if (row == st->anchor_row && lb.ptr) {
            /* expand the word under the pointer and extend from the
             * anchor word: forward takes its end, backward its start */
            uint32_t s, e;
            brd_word_expand(lb.ptr, lb.len, col, &s, &e);
            col = (uint32_t)st->anchor_col <= col ? e : s;
        }
        brd_edit_set_caret(st, row, (int)col, true);
        if (wrap_on(st))
            v->caret_affinity = hit->affinity == BRD_WRAP_AFFINITY_END
                ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
        brd_view_set_stream(v, st->anchor_row, st->anchor_col,
                            v->caret_row, v->caret_col);
    } else {
        es_place_hit(st, hit);
        brd_view_set_stream(v, st->anchor_row, st->anchor_col,
                            v->caret_row, v->caret_col);
    }
    es_notify_caret(st);
}

void brd_edit_drag_end(BrdEditState *st)
{
    if (st) st->drag_mode = ES_DRAG_NONE;
}

bool brd_edit_drag_active(const BrdEditState *st)
{
    return st && st->drag_mode != ES_DRAG_NONE;
}

bool brd_edit_begin_block(BrdEditState *st, int row, int32_t cell)
{
    if (!st || !st->view.doc || wrap_on(st)) return false;
    BrdView *v = &st->view;
    if (row < 0) row = 0;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    if (cell < 0) cell = 0;
    brd_view_clear_selection(v);
    st->banchor_row  = row;
    st->banchor_cell = cell;
    es_block_set_active(st, row, cell);
    brd_view_set_block(v, row, cell, v->caret_row, v->caret_cell);
    st->drag_mode = ES_DRAG_BLOCK;
    return true;
}

bool brd_edit_extend_block(BrdEditState *st, int row, int32_t cell)
{
    if (!st || !st->view.doc) return false;
    if (st->drag_mode != ES_DRAG_BLOCK
        && st->view.sel_mode != BRD_SEL_BLOCK)
        return false;
    BrdView *v = &st->view;
    es_block_set_active(st, row, cell);
    brd_view_set_block(v, st->banchor_row, st->banchor_cell,
                       v->caret_row, v->caret_cell);
    return true;
}

void brd_edit_drop_block(BrdEditState *st)
{
    if (st) drop_block(st);
}

bool brd_edit_block_is_axis(const BrdEditState *st)
{
    return st && es_block_is_axis(st);
}

/* Common tail of a line-oriented series command: wrap invalidation, point
 * mapping, the post-edit selection snapshot and one notification. A BLOCK
 * rectangle is kept: its cell coordinates stay valid (conversion
 * preserves the visual width of the leading run). */
static void es_line_series_commit(BrdEditState *st, const BrdEditInfo *ei,
                                  bool block, uint64_t now_us,
                                  const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    es_wrap_note_edit(st, ei);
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
        return es_block_tab(st, shift, now_us, vp);
    if (shift)
        return es_indent_lines(st, true, now_us, vp);
    if (v->has_selection && v->sel_mode == BRD_SEL_STREAM
        && v->sel_row0 != v->sel_row1)
        return es_indent_lines(st, false, now_us, vp);
    if (v->doc && brd_doc_indent_spaces(v->doc, v->caret_row))
        return es_tab_insert_spaces(st, now_us, vp);
    return es_type_cp(st, 0x09, now_us, vp);
}

bool brd_edit_tab(BrdEditState *st, bool shift, uint64_t now_us,
                  const BrdEditViewport *vp)
{
    return es_handle_tab(st, shift, now_us, vp);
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
        if (prev >= col)
            prev = (int)brd_doc_col_step(doc, row, (uint32_t)col, -1);
        if (prev >= col) return true;
        count = col - prev;
    }

    BrdEditInfo ei;
    int nr, nc;
    if (!brd_doc_backspace(doc, row, col, count, &ei, &nr, &nc)) return false;
    es_wrap_note_edit(st, &ei);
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
        es_wrap_note_edit(st, &del);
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
        if (next <= col)
            next = (int)brd_doc_col_step(doc, row, (uint32_t)col, +1);
        if (next <= col) return true;
        count = next - col;
    }

    BrdEditInfo ei;
    if (!brd_doc_delete_fwd(doc, row, col, count, &ei)) return false;
    es_wrap_note_edit(st, &ei);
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
            es_wrap_note_edit(st, &ei);
            es_after_edit(st, row, col, now_us, vp);
        } else {
            ok = brd_doc_backspace(doc, row, col, count, &ei, &nr, &nc);
            if (!ok) return false;
            es_wrap_note_edit(st, &ei);
            es_after_edit(st, nr, nc, now_us, vp);
        }
    } else if (fwd) {
        ok = brd_doc_delete_fwd(doc, row, col, 1, &ei);
        if (!ok) return false;
        es_wrap_note_edit(st, &ei);
        es_after_edit(st, row, col, now_us, vp);
    } else {
        ok = brd_doc_backspace(doc, row, 0, 1, &ei, &nr, &nc);
        if (!ok) return false;
        es_wrap_note_edit(st, &ei);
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
    es_wrap_note_edit(st, &rei);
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
        if (range.row0 != range.row1) {
            /* A multi-row group: the rows that survived the group also
             * changed, so the net record must cover the whole affected
             * span; the line count is reconciled afterwards. */
            int last = range.row0 + (range.row1 - range.row0) + actual;
            if (last > after_lines - 1) last = after_lines - 1;
            if (last < range.row0) last = range.row0;
            wrap_ei = es_wrap_rows_ei(range.row0, last - range.row0);
        } else if (actual != planned) {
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
    es_wrap_note_edit(st, &wrap_ei);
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

/* Search menu: jump to the next/previous diagnostic span and select it
 * (port of win exec_find_error; the "no errors" toast stays platform). */
static bool es_find_error(BrdEditState *st, int dir, uint64_t now_us,
                          const BrdEditViewport *vp)
{
    BrdDoc *doc = st->view.doc;
    if (!doc) return false;
    BrdDiagSpan s;
    if (!brd_diag_next(doc, st->view.caret_row,
                       (uint32_t)st->view.caret_col, dir, &s))
        return false;
    drop_block(st);
    brd_view_clear_selection(&st->view);
    uint32_t len = brd_doc_line_len(doc, (int)s.row);
    uint32_t start = s.start < len ? s.start : len;
    uint32_t end = s.end > start ? s.end : start + 1;
    if (end > len) end = len;
    st->anchor_row = (int)s.row;
    st->anchor_col = (int)start;
    brd_edit_set_caret(st, (int)s.row, (int)end, true);
    brd_view_set_stream(&st->view, (int)s.row, (int)start,
                        st->view.caret_row, st->view.caret_col);
    st->banchor_row = st->view.caret_row;
    st->banchor_cell = (int32_t)brd_grid_cell_of_col(
        doc, st->view.caret_row, (uint32_t)st->view.caret_col);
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
        if (v->sel_mode == BRD_SEL_BLOCK) {
            if (es_block_is_axis(st))
                return cmd == BRD_EDIT_CMD_DELETE_BACK
                    ? es_block_axis_backspace(st, now_us, vp)
                    : es_block_axis_delete(st, now_us, vp);
            return es_block_delete(st, now_us, vp);
        }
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
    case BRD_EDIT_CMD_INDENT:
        return es_indent_lines(st, false, now_us, vp);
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
    case BRD_EDIT_CMD_NEXT_ERROR:
        return es_find_error(st, +1, now_us, vp);
    case BRD_EDIT_CMD_PREV_ERROR:
        return es_find_error(st, -1, now_us, vp);
    case BRD_EDIT_CMD_SCROLL_LINE_UP:
        scroll_to_rows(st, v->v_scroll - 1, vp);
        return true;
    case BRD_EDIT_CMD_SCROLL_LINE_DOWN:
        scroll_to_rows(st, v->v_scroll + 1, vp);
        return true;
    case BRD_EDIT_CMD_SCROLL_PAGE_UP:
        scroll_to_rows(st, v->v_scroll - vp->rows, vp);
        return true;
    case BRD_EDIT_CMD_SCROLL_PAGE_DOWN:
        scroll_to_rows(st, v->v_scroll + vp->rows, vp);
        return true;
    case BRD_EDIT_CMD_SCROLL_CHAR_LEFT:
        scroll_to_cells(st, v->h_scroll - 1, vp);
        return true;
    case BRD_EDIT_CMD_SCROLL_CHAR_RIGHT:
        scroll_to_cells(st, v->h_scroll + 1, vp);
        return true;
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

bool brd_edit_codepoint(BrdEditState *st, uint32_t cp, uint64_t now_us,
                        const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc) return false;
    return es_type_cp(st, cp, now_us, vp);
}

bool brd_edit_enter(BrdEditState *st, uint64_t now_us,
                    const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc) return false;
    return es_type_enter(st, now_us, vp);
}

/* ── seal timer / dirty / sibling apply ─────────────────────────────── */

void brd_edit_tick(BrdEditState *st, uint64_t now_us)
{
    if (!st->seal_armed || now_us < st->seal_deadline) return;
    st->seal_armed = false;
    if (st->view.doc) brd_doc_undo_seal(st->view.doc);
}

/* Dirty is state identity, not a content comparison: after a save/load a
 * clean document stays clean until the history state id differs from the
 * baseline; undo/redo back to it is clean again. Before the first
 * save/load (untitled, recovery) the sticky content_version rule stays. */
bool brd_edit_dirty(const BrdDoc *doc, bool saved_once)
{
    if (!doc) return false;
    if (doc->has_saved)
        return brd_doc_state_id(doc) != doc->saved_state_id;
    return saved_once || doc->content_version > 0;
}

void brd_doc_mark_saved(BrdDoc *doc)
{
    if (!doc) return;
    doc->saved_state_id = brd_doc_state_id(doc);
    doc->has_saved = true;
    brd_doc_undo_seal(doc);
}

void brd_doc_mark_loaded(BrdDoc *doc)
{
    if (!doc) return;
    doc->saved_state_id = brd_doc_state_id(doc);
    doc->has_saved = true;
}

void brd_edit_apply_foreign(BrdEditState *st, const BrdEditNote *note,
                            const BrdEditViewport *vp)
{
    if (!note || !note->steps || !st->view.doc) return;
    if (note->wrap) es_wrap_note_edit(st, note->wrap);
    brd_view_apply_edit(&st->view, note->steps);
    brd_view_apply_edit_point(&st->view, note->steps,
                              &st->anchor_row, &st->anchor_col);
    goal_of_caret(st);
    bracket_refresh(st);
    clamp_scroll(st, vp);
}

/* ── block selection (T1.3) ─────────────────────────────────────────── */

/* BLOCK (cell-rectangle) geometry and edits. A rectangle is only cells in
 * BrdView.blk_*; byte spans are derived per row on demand, so tabs and
 * wide clusters keep the E4 rules: tabs are split into spaces at the
 * rectangle edge and a partially selected wide glyph is excluded whole. */

typedef struct {
    uint8_t *p;
    size_t   len, cap;
} EsByteBuf;

static bool es_bb_reserve(EsByteBuf *b, size_t extra)
{
    if (b->len + extra <= b->cap) return true;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < b->len + extra) cap *= 2;
    uint8_t *p = (uint8_t *)realloc(b->p, cap);
    if (!p) {
        brd_oom_report("malloc", "brd_block.buf", cap, NULL);
        return false;
    }
    b->p = p;
    b->cap = cap;
    return true;
}

static bool es_bb_add(EsByteBuf *b, const uint8_t *p, size_t n)
{
    if (n == 0) return true;
    if (!es_bb_reserve(b, n)) return false;
    memcpy(b->p + b->len, p, n);
    b->len += n;
    return true;
}

static bool es_bb_spaces(EsByteBuf *b, size_t n)
{
    if (n == 0) return true;
    if (!es_bb_reserve(b, n)) return false;
    memset(b->p + b->len, ' ', n);
    b->len += n;
    return true;
}

static bool es_bb_eol(EsByteBuf *b, BrdEol eol)
{
    static const uint8_t crlf[2] = { 0x0D, 0x0A };
    if (eol == BRD_EOL_CRLF || eol == BRD_EOL_NONE)
        return es_bb_add(b, crlf, 2);
    return es_bb_add(b,
                     (const uint8_t *)(eol == BRD_EOL_CR ? "\r" : "\n"), 1);
}

typedef struct {
    int32_t  row;
    uint32_t col, old_len, new_len;
    size_t   new_off;
} EsPendingSpan;

typedef struct {
    EsPendingSpan *v;
    int            count, cap;
    uint8_t       *arena;
    size_t         arena_len, arena_cap;
} EsSpanSet;

static void es_span_set_free(EsSpanSet *s)
{
    free(s->v);
    free(s->arena);
    memset(s, 0, sizeof *s);
}

static bool es_span_set_add(EsSpanSet *s, int row, uint32_t col,
                            uint32_t old_len, const uint8_t *new_bytes,
                            uint32_t new_len)
{
    if (new_len) {
        if (s->arena_len + new_len > s->arena_cap) {
            size_t cap = s->arena_cap ? s->arena_cap : 256;
            while (cap < s->arena_len + new_len) cap *= 2;
            uint8_t *p = (uint8_t *)realloc(s->arena, cap);
            if (!p) {
                brd_oom_report("malloc", "brd_block.spans", cap, NULL);
                return false;
            }
            s->arena = p;
            s->arena_cap = cap;
        }
        memcpy(s->arena + s->arena_len, new_bytes, new_len);
    }
    if (s->count == s->cap) {
        int cap = s->cap ? s->cap * 2 : 8;
        EsPendingSpan *v = (EsPendingSpan *)realloc(
            s->v, (size_t)cap * sizeof *v);
        if (!v) {
            brd_oom_report("malloc", "brd_block.spans",
                           (size_t)cap * sizeof *v, NULL);
            return false;
        }
        s->v = v;
        s->cap = cap;
    }
    EsPendingSpan *ps = &s->v[s->count++];
    ps->row = row;
    ps->col = col;
    ps->old_len = old_len;
    ps->new_len = new_len;
    ps->new_off = s->arena_len;
    s->arena_len += new_len;
    return true;
}

static bool es_row_cells(BrdDoc *doc, int row, uint32_t *out)
{
    return brd_grid_line_cells_bounded(doc, row, BRD_GRID_MARK_CELLS, out);
}

/* Window of clusters covering the rectangle part of the row. False when
 * the row ends before c0 or the map cannot be built. */
static bool es_row_clusters_open(BrdDoc *doc, int row, uint32_t c0,
                                 uint32_t c1, bool cells_known,
                                 uint32_t cells, BrdDeriv **out_d,
                                 uint32_t *out_i)
{
    if (cells_known && c0 >= cells) return false;
    uint32_t end = c1;
    if (cells_known && end > cells) end = cells;
    uint32_t span = end > c0 ? end - c0 : 1;
    BrdDeriv *d = brd_grid_ensure_map(doc, row, c0, span);
    if (!d || d->count == 0) return false;
    uint32_t i = 0;
    while (i < d->count
           && (uint64_t)d->clusters[i].first_cell
              + d->clusters[i].cells <= c0)
        i++;
    if (i >= d->count) return false;
    *out_d = d;
    *out_i = i;
    return true;
}

static bool es_row_in_range(BrdDoc *doc, int row, uint32_t c0, uint32_t c1,
                            bool cells_known, uint32_t cells)
{
    if (cells_known && c0 >= cells) return false;
    BrdDeriv *d = NULL;
    uint32_t i = 0;
    if (!es_row_clusters_open(doc, row, c0, c1, cells_known, cells, &d, &i))
        return false;
    for (; i < d->count; i++) {
        const BrdCmapEntry *cl = &d->clusters[i];
        uint32_t cl_end = cl->first_cell + cl->cells;
        if (cl->first_cell >= c1) break;
        if (cells_known && cl->first_cell >= cells) break;
        uint32_t cs = cl->first_cell > c0 ? cl->first_cell : c0;
        uint32_t ce = cl_end < c1 ? cl_end : c1;
        if (cells_known && ce > cells) ce = cells;
        if (ce <= cs) continue;
        if (cl->kind == BRD_CLUSTER_TAB) continue;
        BrdLineBytes lb = brd_doc_line_bytes(doc, row);
        for (uint32_t b = cl->byte_off; b < cl->byte_off + cl->byte_len; b++)
            if (lb.ptr[b] != ' ') return false;
    }
    return true;
}

/* True when cells [0, c1) of the row are leading spaces/tabs (virtual
 * cells past EOL count as whitespace). */
static bool es_row_leading_ws_until(BrdDoc *doc, int row, uint32_t c1)
{
    uint32_t cells = 0;
    bool known = es_row_cells(doc, row, &cells);
    uint32_t end = c1;
    if (known && end > cells) end = cells;
    if (end == 0) return true;

    BrdDeriv *d = NULL;
    uint32_t i = 0;
    if (!es_row_clusters_open(doc, row, 0, end, known, cells, &d, &i))
        return false;
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    for (; i < d->count; i++) {
        const BrdCmapEntry *cl = &d->clusters[i];
        uint32_t cl_end = cl->first_cell + cl->cells;
        if (cl->first_cell >= end) break;
        if (cl->kind == BRD_CLUSTER_TAB) continue;
        if (cl_end > end) return false;
        for (uint32_t b = cl->byte_off; b < cl->byte_off + cl->byte_len; b++)
            if (lb.ptr[b] != ' ') return false;
    }
    return true;
}

static bool es_block_rows_in_indent_zone(BrdEditState *st)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    uint32_t c1 = (uint32_t)v->blk_c1;
    for (int r = v->blk_r0; r <= v->blk_r1; r++)
        if (!es_row_leading_ws_until(doc, r, c1)) return false;
    return true;
}

static bool es_axis_row_insert_span(BrdEditState *st, int row, uint32_t cell,
                                    const uint8_t *payload,
                                    uint32_t payload_len, EsSpanSet *set);
static uint32_t es_paste_cells_from(uint32_t start_cell, const uint8_t *p,
                                    uint32_t len, int tab_size);

/* Build the byte span of one row for a delete/replace. The replacement
 * keeps bytes outside the rectangle, splits an intersecting tab into
 * spaces around the selected cells, and preserves a partially selected
 * wide glyph. */
static bool es_block_row_span(BrdEditState *st, int row, uint32_t c0,
                              uint32_t c1, bool replace,
                              const uint8_t *payload, uint32_t payload_len,
                              EsSpanSet *set)
{
    BrdDoc *doc = st->view.doc;
    uint32_t cells = 0;
    bool known = es_row_cells(doc, row, &cells);
    uint32_t line_len = brd_doc_line_len(doc, row);

    if (replace && c0 == c1 && payload_len)
        return es_axis_row_insert_span(st, row, c0, payload, payload_len,
                                       set);

    EsByteBuf nb = { 0 };
    bool have_span = false, payload_done = false;
    uint32_t span_start = 0, span_end = 0;
    uint32_t last_cell_end = 0;

    if (known && c0 >= cells) {
        if (!replace || payload_len == 0) return true;
        uint32_t pad = c0 - cells;
        bool ok = es_bb_spaces(&nb, pad)
               && es_bb_add(&nb, payload, payload_len)
               && es_span_set_add(set, row, line_len, 0, nb.p,
                                  (uint32_t)nb.len);
        free(nb.p);
        return ok;
    }

    BrdDeriv *d = NULL;
    uint32_t i = 0;
    if (!es_row_clusters_open(doc, row, c0, c1, known, cells, &d, &i)) {
        /* A short row was handled above; this is an allocation/map
         * failure, not a virtual tail. */
        free(nb.p);
        return false;
    }

    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    for (; i < d->count; i++) {
        const BrdCmapEntry *cl = &d->clusters[i];
        uint32_t cl_start = cl->first_cell;
        uint32_t cl_end   = cl_start + cl->cells;
        if (cl_start >= c1) break;
        if (known && cl_start >= cells) break;
        uint32_t cs = cl_start > c0 ? cl_start : c0;
        uint32_t ce = cl_end < c1 ? cl_end : c1;
        if (known && ce > cells) ce = cells;
        if (ce <= cs) break;
        bool full = cs == cl_start && ce == cl_end;
        bool tab  = cl->kind == BRD_CLUSTER_TAB;

        if (!have_span) {
            span_start = cl->byte_off;
            have_span = true;
        }
        span_end = cl->byte_off + cl->byte_len;
        last_cell_end = ce;

        if (tab) {
            if (!es_bb_spaces(&nb, cs - cl_start)) goto oom;
            if (replace && !payload_done) {
                if (!es_bb_add(&nb, payload, payload_len)) goto oom;
                payload_done = true;
            }
            if (!es_bb_spaces(&nb, cl_end - ce)) goto oom;
        } else if (cl->cells > 1 && !full) {
            if (!es_bb_add(&nb, lb.ptr + cl->byte_off, cl->byte_len))
                goto oom;
        } else if (replace && !payload_done) {
            if (!es_bb_add(&nb, payload, payload_len)) goto oom;
            payload_done = true;
        }
    }

    if (replace && !payload_done) {
        bool past_eol = known ? c1 > cells
                              : (have_span && span_end == lb.len
                                 && c1 > last_cell_end);
        if (past_eol) {
            if (!es_bb_add(&nb, payload, payload_len)) goto oom;
            payload_done = true;
        }
    }

    if (!have_span) {
        free(nb.p);
        return true;
    }
    uint32_t old_len = span_end - span_start;
    bool same = nb.len == old_len
             && (old_len == 0
                 || (nb.p && memcmp(nb.p, lb.ptr + span_start, old_len)
                     == 0));
    bool ok = same || es_span_set_add(set, row, span_start, old_len,
                                      nb.p, (uint32_t)nb.len);
    free(nb.p);
    return ok;

oom:
    free(nb.p);
    return false;
}

typedef struct {
    bool        changed;
    BrdEditInfo ei;
} EsBlockEdit;

static bool es_block_build_spans(BrdEditState *st, int r0, int r1,
                                 uint32_t c0, uint32_t c1, bool replace,
                                 const uint8_t *payload, uint32_t payload_len,
                                 const uint8_t *const *row_payload,
                                 const uint32_t *row_lens,
                                 const bool *row_mask, EsSpanSet *set)
{
    for (int r = r0; r <= r1; r++) {
        if (row_mask && !row_mask[r - r0]) continue;
        const uint8_t *pl = row_payload ? row_payload[r - r0] : payload;
        uint32_t pl_len = row_lens ? row_lens[r - r0] : payload_len;
        if (!es_block_row_span(st, r, c0, c1, replace, pl, pl_len, set))
            return false;
    }
    return true;
}

static bool es_span_set_apply(BrdEditState *st, EsSpanSet *set,
                              EsBlockEdit *out)
{
    memset(out, 0, sizeof *out);
    if (set->count == 0) {
        es_span_set_free(set);
        return true;
    }

    BrdReplaceSpan *spans = (BrdReplaceSpan *)malloc(
        (size_t)set->count * sizeof *spans);
    if (!spans) {
        brd_oom_report("malloc", "brd_block.spans.out",
                       (size_t)set->count * sizeof *spans, NULL);
        es_span_set_free(set);
        return false;
    }
    for (int i = 0; i < set->count; i++) {
        EsPendingSpan *ps = &set->v[i];
        spans[i] = (BrdReplaceSpan){
            .row = ps->row,
            .col = ps->col,
            .old_len = ps->old_len,
            .new_bytes = ps->new_len ? set->arena + ps->new_off : NULL,
            .new_len = ps->new_len,
        };
    }

    BrdView *v = &st->view;
    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_pre(v->doc, &pre);
    bool ok = brd_doc_replace_spans(v->doc, spans, set->count,
                                    v->caret_row, v->caret_col, &out->ei);
    brd_doc_end_group(v->doc);
    free(spans);
    es_span_set_free(set);
    if (!ok) return false;
    out->changed = true;
    return true;
}

static bool es_block_apply(BrdEditState *st, int r0, int r1,
                           uint32_t c0, uint32_t c1, bool replace,
                           const uint8_t *payload, uint32_t payload_len,
                           const uint8_t *const *row_payload,
                           const uint32_t *row_lens, const bool *row_mask,
                           EsBlockEdit *out)
{
    EsSpanSet set = { 0 };
    BrdDoc *doc = st->view.doc;
    if (!doc) {
        memset(out, 0, sizeof *out);
        return false;
    }
    if (!es_block_build_spans(st, r0, r1, c0, c1, replace, payload,
                              payload_len, row_payload, row_lens,
                              row_mask, &set)) {
        es_span_set_free(&set);
        memset(out, 0, sizeof *out);
        return false;
    }
    return es_span_set_apply(st, &set, out);
}

/* Cell -> byte column without a whole-line cells walk: the bounded scalar
 * decides the past-EOL case, the cluster map resolves the boundary. */
static int es_block_col_of_cell(BrdDoc *doc, int row, int32_t cell)
{
    if (cell <= 0) return 0;
    uint32_t cells = 0;
    if (brd_grid_line_cells_bounded(doc, row, BRD_GRID_MARK_CELLS, &cells)
        && (uint32_t)cell >= cells)
        return (int)brd_doc_line_len(doc, row);
    BrdGridCluster cl;
    if (!brd_grid_cluster_at_cell(doc, row, cell, &cl))
        return (int)brd_doc_line_len(doc, row);
    return 2u * ((uint32_t)cell - cl.first_cell) < cl.cells
         ? (int)cl.byte_off
         : (int)(cl.byte_off + cl.byte_len);
}

/* Insert payload at a zero-width axis cell on one row. A tab is split
 * around the insertion point, a wide glyph is never cut (the insertion
 * snaps to its nearest byte edge), and cells past EOL are padded. */
static bool es_axis_row_insert_span(BrdEditState *st, int row, uint32_t cell,
                                    const uint8_t *payload,
                                    uint32_t payload_len, EsSpanSet *set)
{
    BrdDoc *doc = st->view.doc;
    uint32_t cells = 0;
    bool known = es_row_cells(doc, row, &cells);
    uint32_t line_len = brd_doc_line_len(doc, row);

    if (known && cell >= cells) {
        EsByteBuf nb = { 0 };
        bool ok = es_bb_spaces(&nb, cell - cells)
               && es_bb_add(&nb, payload, payload_len)
               && es_span_set_add(set, row, line_len, 0,
                                  nb.p, (uint32_t)nb.len);
        free(nb.p);
        return ok;
    }

    BrdGridCluster cl;
    if (brd_grid_cluster_at_cell(doc, row, (int32_t)cell, &cl)) {
        uint32_t first = cl.first_cell;
        uint32_t end   = first + cl.cells;
        if (cl.kind == BRD_CLUSTER_TAB && cell > first && cell < end) {
            EsByteBuf nb = { 0 };
            bool ok = es_bb_spaces(&nb, cell - first)
                   && es_bb_add(&nb, payload, payload_len)
                   && es_bb_spaces(&nb, end - cell)
                   && es_span_set_add(set, row, cl.byte_off, cl.byte_len,
                                      nb.p, (uint32_t)nb.len);
            free(nb.p);
            return ok;
        }
        uint32_t col;
        if (cell <= first)
            col = cl.byte_off;
        else if (cell >= end)
            col = cl.byte_off + cl.byte_len;
        else
            col = 2u * (cell - first) < cl.cells
                ? cl.byte_off : cl.byte_off + cl.byte_len;
        return es_span_set_add(set, row, col, 0, payload, payload_len);
    }

    uint32_t col = brd_grid_col_of_cell(doc, row, (int32_t)cell);
    if (col == UINT32_MAX) col = line_len;
    return es_span_set_add(set, row, col, 0, payload, payload_len);
}

static void es_block_finish(BrdEditState *st, int row, int32_t cell,
                            uint64_t now_us, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    brd_view_clear_selection(v);
    v->caret_cell = -1;
    v->caret_voff = 0;
    if (!wrap_on(st) && v->vspace) {
        /* a cell the stale line refuses lands on the block helper's
         * clamp (line_len), like the non-vspace branch */
        if (!brd_edit_set_caret_cell(st, row, cell, -1, true))
            brd_edit_set_caret(st, row,
                               es_block_col_of_cell(v->doc, row, cell), true);
    } else {
        brd_edit_set_caret(st, row,
                           es_block_col_of_cell(v->doc, row, cell), true);
    }
    brd_edit_finish_caret(st, vp, now_us);
}

static void es_block_commit(BrdEditState *st, const EsBlockEdit *be,
                            int row, int32_t cell, uint64_t now_us,
                            const BrdEditViewport *vp)
{
    es_block_finish(st, row, cell, now_us, vp);
    if (be->changed) {
        BrdOpSelSnap post = sel_snap_of(st);
        brd_doc_group_post_sel(st->view.doc, &post);
        notify_doc_changed(st, &be->ei);
    }
}

static bool es_block_is_axis(const BrdEditState *st)
{
    const BrdView *v = &st->view;
    return v->doc && v->sel_mode == BRD_SEL_BLOCK && v->has_selection
        && v->blk_c0 == v->blk_c1 && v->blk_r0 < v->blk_r1;
}

/* Keep the zero-width rectangle as the caret axis after an edit. */
static void es_axis_commit(BrdEditState *st, int32_t cell, int active_row,
                           const EsBlockEdit *be, uint64_t now_us,
                           const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (cell < 0) cell = 0;
    v->blk_c0 = v->blk_c1 = cell;
    st->banchor_cell = cell;
    v->sel_mode = BRD_SEL_BLOCK;
    v->has_selection = true;
    es_block_set_active(st, active_row, cell);
    if (be && be->changed) {
        BrdOpSelSnap post = sel_snap_of(st);
        brd_doc_group_post_sel(v->doc, &post);
        notify_doc_changed(st, &be->ei);
    }
    brd_edit_finish_caret(st, vp, now_us);
}

static void es_axis_map_point(BrdEditState *st, const BrdEditInfo *chain,
                              int32_t *row, int32_t *col)
{
    for (const BrdEditInfo *e = chain; e; e = e->next)
        brd_view_apply_edit_point(&st->view, e, row, col);
}

/* A structural edit (join/split/full paste) cannot stay a contiguous
 * rectangle: keep the text edits and collapse the axis to one caret. */
static void es_axis_collapse(BrdEditState *st, const BrdEditInfo *chain,
                             int32_t row, int32_t col, uint64_t now_us,
                             const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    drop_block(st);
    brd_edit_set_caret(st, row, col, true);
    if (chain) {
        BrdOpSelSnap post = sel_snap_of(st);
        brd_doc_group_post_sel(v->doc, &post);
        notify_doc_changed(st, chain);
    }
    brd_edit_finish_caret(st, vp, now_us);
}

/* One-cell delete for the axis at `cell`: tab loses one cell and becomes
 * spaces, a wide cluster disappears whole. Past EOL is a no-op. */
static bool es_axis_delete_row_span(BrdEditState *st, int row, uint32_t cell,
                                    bool left, EsSpanSet *set)
{
    BrdDoc *doc = st->view.doc;
    if (left && cell == 0) return true;
    uint32_t target = left ? cell - 1 : cell;
    uint32_t cells = 0;
    if (es_row_cells(doc, row, &cells) && target >= cells) return true;
    BrdGridCluster cl;
    if (!brd_grid_cluster_at_cell(doc, row, (int32_t)target, &cl))
        return true;
    if (cl.kind == BRD_CLUSTER_TAB && cl.cells > 1) {
        EsByteBuf nb = { 0 };
        bool ok = es_bb_spaces(&nb, cl.cells - 1)
               && es_span_set_add(set, row, cl.byte_off, cl.byte_len,
                                  nb.p, (uint32_t)nb.len);
        free(nb.p);
        return ok;
    }
    return es_span_set_add(set, row, cl.byte_off, cl.byte_len, NULL, 0);
}

static bool es_axis_apply_row_delete(BrdEditState *st, int row,
                                     uint32_t cell, bool left,
                                     BrdEditInfo *out, bool *changed)
{
    EsSpanSet set = { 0 };
    *changed = false;
    if (!es_axis_delete_row_span(st, row, cell, left, &set)) {
        es_span_set_free(&set);
        return false;
    }
    if (set.count == 0) {
        es_span_set_free(&set);
        return true;
    }
    EsPendingSpan *ps = &set.v[0];
    BrdReplaceSpan sp = {
        .row = ps->row,
        .col = ps->col,
        .old_len = ps->old_len,
        .new_bytes = ps->new_len ? set.arena + ps->new_off : NULL,
        .new_len = ps->new_len,
    };
    BrdView *v = &st->view;
    bool ok = brd_doc_replace_spans(v->doc, &sp, 1,
                                    v->caret_row, v->caret_col, out);
    es_span_set_free(&set);
    if (ok) *changed = true;
    return ok;
}

static bool es_block_axis_insert(BrdEditState *st, const uint8_t *payload,
                                 uint32_t len, uint64_t now_us,
                                 const BrdEditViewport *vp)
{
    if (!es_block_is_axis(st) || !payload || !len) return false;
    BrdView *v = &st->view;
    int32_t cell = v->blk_c0;
    int active = v->caret_row;
    uint32_t out_cell = es_paste_cells_from((uint32_t)cell, payload, len,
                                            v->doc->tab_size);
    EsBlockEdit be;
    if (!es_block_apply(st, v->blk_r0, v->blk_r1, (uint32_t)cell,
                        (uint32_t)cell, true, payload, len,
                        NULL, NULL, NULL, &be))
        return false;
    if (!be.changed) return true;
    es_axis_commit(st, (int32_t)out_cell, active, &be, now_us, vp);
    return true;
}

static bool es_axis_backspace_join(BrdEditState *st, uint64_t now_us,
                                   const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    int active = v->caret_row;
    int32_t mrow = active, mcol = v->caret_col;

    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);
    int n = r1 - r0 + 1;
    BrdEditInfo *steps = (BrdEditInfo *)calloc((size_t)n, sizeof *steps);
    if (!steps) {
        brd_oom_report("malloc", "brd_block.axis.join",
                       (size_t)n * sizeof *steps, NULL);
        brd_doc_end_group(doc);
        return false;
    }
    int count = 0;
    for (int r = r1; r >= r0; r--) {
        if (r == 0) continue;
        BrdEditInfo ei;
        int nr = r, nc = 0;
        if (brd_doc_backspace(doc, r, 0, 1, &ei, &nr, &nc))
            steps[count++] = ei;
    }
    brd_doc_end_group(doc);

    if (!count) {
        free(steps);
        return true;
    }
    for (int i = 0; i + 1 < count; i++)
        steps[i].next = &steps[i + 1];
    es_axis_map_point(st, &steps[0], &mrow, &mcol);
    es_axis_collapse(st, &steps[0], mrow, mcol, now_us, vp);
    free(steps);
    return true;
}

static bool es_block_axis_backspace(BrdEditState *st, uint64_t now_us,
                                    const BrdEditViewport *vp)
{
    if (!es_block_is_axis(st)) return false;
    BrdView *v = &st->view;
    int32_t cell = v->blk_c0;
    int active = v->caret_row;
    if (cell <= 0) return es_axis_backspace_join(st, now_us, vp);

    EsSpanSet set = { 0 };
    for (int r = v->blk_r0; r <= v->blk_r1; r++) {
        if (!es_axis_delete_row_span(st, r, (uint32_t)cell, true, &set)) {
            es_span_set_free(&set);
            return false;
        }
    }
    EsBlockEdit be;
    if (!es_span_set_apply(st, &set, &be)) return false;
    es_axis_commit(st, cell - 1, active, &be, now_us, vp);
    return true;
}

static bool es_block_axis_delete(BrdEditState *st, uint64_t now_us,
                                 const BrdEditViewport *vp)
{
    if (!es_block_is_axis(st)) return false;
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t cell = (uint32_t)v->blk_c0;
    int active = v->caret_row;

    bool structural = false;
    for (int r = r0; r <= r1; r++)
        if (cell >= brd_grid_line_cells(doc, r)) {
            structural = true;
            break;
        }

    if (!structural) {
        EsSpanSet set = { 0 };
        for (int r = r0; r <= r1; r++) {
            if (!es_axis_delete_row_span(st, r, cell, false, &set)) {
                es_span_set_free(&set);
                return false;
            }
        }
        EsBlockEdit be;
        if (!es_span_set_apply(st, &set, &be)) return false;
        es_axis_commit(st, (int32_t)cell, active, &be, now_us, vp);
        return true;
    }

    int32_t mrow = active, mcol = v->caret_col;
    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);
    int n = r1 - r0 + 1;
    BrdEditInfo *steps = (BrdEditInfo *)calloc((size_t)n, sizeof *steps);
    if (!steps) {
        brd_oom_report("malloc", "brd_block.axis.delete",
                       (size_t)n * sizeof *steps, NULL);
        brd_doc_end_group(doc);
        return false;
    }
    int count = 0;
    bool failed = false;
    for (int r = r1; r >= r0 && !failed; r--) {
        uint32_t cells = brd_grid_line_cells(doc, r);
        if (cell < cells) {
            BrdEditInfo ei;
            bool changed = false;
            if (!es_axis_apply_row_delete(st, r, cell, false, &ei,
                                          &changed)) {
                failed = true;
                break;
            }
            if (changed) steps[count++] = ei;
        } else {
            BrdEditInfo ei;
            if (brd_doc_delete_fwd(doc, r,
                                   (int)brd_doc_line_len(doc, r), 1, &ei))
                steps[count++] = ei;
        }
    }
    brd_doc_end_group(doc);
    if (failed && !count) {
        free(steps);
        return false;
    }
    if (!count) {
        free(steps);
        return true;
    }
    for (int i = 0; i + 1 < count; i++)
        steps[i].next = &steps[i + 1];
    es_axis_map_point(st, &steps[0], &mrow, &mcol);
    es_axis_collapse(st, &steps[0], mrow, mcol, now_us, vp);
    free(steps);
    return true;
}

/* Split a tab at the zero-width axis cell before a multi-line insert, so
 * the block paste keeps the same cell geometry as row-wise insertion. */
static bool es_axis_split_tab_at(BrdEditState *st, int row, uint32_t cell,
                                 BrdEditInfo *out, bool *changed,
                                 uint32_t *byte_col)
{
    BrdDoc *doc = st->view.doc;
    *changed = false;
    BrdGridCluster cl;
    if (!brd_grid_cluster_at_cell(doc, row, (int32_t)cell, &cl)
        || cl.kind != BRD_CLUSTER_TAB
        || cell <= cl.first_cell
        || cell >= cl.first_cell + cl.cells) {
        uint32_t col = brd_grid_col_of_cell(doc, row, (int32_t)cell);
        *byte_col = col == UINT32_MAX ? brd_doc_line_len(doc, row) : col;
        return true;
    }
    uint8_t *sp = (uint8_t *)malloc(cl.cells ? cl.cells : 1);
    if (!sp) {
        brd_oom_report("malloc", "brd_block.axis.tab", cl.cells, NULL);
        return false;
    }
    memset(sp, ' ', cl.cells);
    EsSpanSet set = { 0 };
    bool ok = es_span_set_add(&set, row, cl.byte_off, cl.byte_len,
                              sp, cl.cells);
    free(sp);
    if (!ok) {
        es_span_set_free(&set);
        return false;
    }
    EsPendingSpan *ps = &set.v[0];
    BrdReplaceSpan ssp = {
        .row = ps->row,
        .col = ps->col,
        .old_len = ps->old_len,
        .new_bytes = ps->new_len ? set.arena + ps->new_off : NULL,
        .new_len = ps->new_len,
    };
    BrdView *v = &st->view;
    ok = brd_doc_replace_spans(doc, &ssp, 1,
                               v->caret_row, v->caret_col, out);
    es_span_set_free(&set);
    if (!ok) return false;
    *byte_col = cl.byte_off + (cell - cl.first_cell);
    *changed = true;
    return true;
}

static bool es_block_axis_enter(BrdEditState *st, uint64_t now_us,
                                const BrdEditViewport *vp)
{
    if (!es_block_is_axis(st)) return false;
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t cell = (uint32_t)v->blk_c0;
    int active = v->caret_row;
    int32_t mrow = active, mcol = v->caret_col;

    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);
    int cap = 2 * (r1 - r0 + 1);
    BrdEditInfo *steps = (BrdEditInfo *)calloc((size_t)cap, sizeof *steps);
    if (!steps) {
        brd_oom_report("malloc", "brd_block.axis.enter",
                       (size_t)cap * sizeof *steps, NULL);
        brd_doc_end_group(doc);
        return false;
    }
    int count = 0;
    bool failed = false;
    for (int r = r1; r >= r0 && !failed; r--) {
        uint32_t col;
        BrdEditInfo split_ei;
        bool split = false;
        if (!es_axis_split_tab_at(st, r, cell, &split_ei, &split, &col)) {
            failed = true;
            break;
        }
        if (split) steps[count++] = split_ei;
        BrdEditInfo ei;
        int nr = r, nc = (int)col;
        if (!brd_doc_enter(doc, r, (int)col, &ei, &nr, &nc)) {
            failed = true;
            break;
        }
        steps[count++] = ei;
    }
    brd_doc_end_group(doc);
    if (failed && !count) {
        free(steps);
        return false;
    }
    for (int i = 0; i + 1 < count; i++)
        steps[i].next = &steps[i + 1];
    es_axis_map_point(st, &steps[0], &mrow, &mcol);
    es_axis_collapse(st, &steps[0], mrow, mcol, now_us, vp);
    free(steps);
    return true;
}

static bool es_block_collapse_to_cell(BrdEditState *st, int32_t cell,
                                      uint64_t now_us,
                                      const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (v->sel_mode != BRD_SEL_BLOCK || !v->has_selection
        || v->blk_r0 >= v->blk_r1)
        return false;
    if (cell < 0) cell = 0;
    v->blk_c0 = v->blk_c1 = cell;
    st->banchor_cell = cell;
    v->sel_mode = BRD_SEL_BLOCK;
    v->has_selection = true;
    es_block_set_active(st, v->caret_row, cell);
    brd_edit_finish_caret(st, vp, now_us);
    return true;
}

/* Block copy text: per row, walk clusters — a full tab stays a tab, a tab
 * or wide glyph cut by the rectangle turns into spaces; short rows pad
 * only with vspace. Rows join with clip_eol (win CRLF / mac LF). */
static bool es_block_copy_text(BrdEditState *st, uint8_t **out,
                               uint32_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc || v->sel_mode != BRD_SEL_BLOCK || !v->has_selection)
        return false;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t c0 = (uint32_t)v->blk_c0, c1 = (uint32_t)v->blk_c1;
    if (r0 < 0) r0 = 0;
    if (r1 >= doc->line_count) r1 = doc->line_count - 1;
    if (r0 > r1 || c1 <= c0) return false;

    EsByteBuf b = { 0 };
    for (int r = r0; r <= r1; r++) {
        uint32_t cells = 0;
        bool known = es_row_cells(doc, r, &cells);
        uint32_t pos = c0;
        if (!known || pos < cells) {
            BrdDeriv *d = NULL;
            uint32_t i = 0;
            if (!es_row_clusters_open(doc, r, c0, c1, known, cells,
                                      &d, &i)) {
                free(b.p);
                return false;
            }
            BrdLineBytes lb = brd_doc_line_bytes(doc, r);
            for (; i < d->count; i++) {
                const BrdCmapEntry *cl = &d->clusters[i];
                uint32_t cl_start = cl->first_cell;
                uint32_t cl_end = cl_start + cl->cells;
                if (cl_start >= c1) break;
                if (known && cl_start >= cells) break;
                uint32_t cs = cl_start > pos ? cl_start : pos;
                uint32_t ce = cl_end < c1 ? cl_end : c1;
                if (known && ce > cells) ce = cells;
                if (ce <= cs) break;
                bool full = cs == cl_start && ce == cl_end;
                bool spaces = !full
                           && (cl->kind == BRD_CLUSTER_TAB || cl->cells > 1);
                if (spaces) {
                    if (!es_bb_spaces(&b, ce - cs)) goto oom;
                } else if (!es_bb_add(&b, lb.ptr + cl->byte_off,
                                      cl->byte_len)) {
                    goto oom;
                }
                pos = ce;
                if (ce >= c1) break;
            }
        }
        if (pos < c1 && st->view.vspace && !es_bb_spaces(&b, c1 - pos))
            goto oom;
        if (r < r1 && !es_bb_eol(&b, st->clip_eol)) goto oom;
    }
    if (b.len > UINT32_MAX) {
        free(b.p);
        return false;
    }
    *out = b.p;
    *out_len = (uint32_t)b.len;
    return true;

oom:
    free(b.p);
    return false;
}

static bool es_block_delete(BrdEditState *st, uint64_t now_us,
                            const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (v->sel_mode != BRD_SEL_BLOCK || !v->has_selection) return false;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t c0 = (uint32_t)v->blk_c0, c1 = (uint32_t)v->blk_c1;
    int active = v->caret_row;
    if (active < r0) active = r0;
    if (active > r1) active = r1;
    EsBlockEdit be;
    if (!es_block_apply(st, r0, r1, c0, c1, false, NULL, 0,
                        NULL, NULL, NULL, &be))
        return false;
    es_block_commit(st, &be, active, (int32_t)c0, now_us, vp);
    return true;
}

static bool es_block_replace(BrdEditState *st, const uint8_t *payload,
                             uint32_t len, uint64_t now_us,
                             const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (v->sel_mode != BRD_SEL_BLOCK || !v->has_selection) return false;
    if (!payload && len) return false;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t c0 = (uint32_t)v->blk_c0, c1 = (uint32_t)v->blk_c1;
    int active = v->caret_row;
    if (active < r0) active = r0;
    if (active > r1) active = r1;
    EsBlockEdit be;
    if (!es_block_apply(st, r0, r1, c0, c1, true, payload, len,
                        NULL, NULL, NULL, &be))
        return false;
    /* The caret continues after the payload on the ACTIVE row: the next
     * keystroke must extend the replacement there, not jump to the top
     * row's left edge. */
    int32_t out_cell = (int32_t)es_paste_cells_from(
        c0, payload, len, v->doc ? v->doc->tab_size : 4);
    es_block_commit(st, &be, active, out_cell, now_us, vp);
    return true;
}

/* A whole UTF-8 payload into a BLOCK: one edit per row, so an IME or
 * dictation chunk replaces the rectangle as a whole instead of typing
 * the first codepoint into it and the rest as stream text. */
bool brd_edit_block_insert(BrdEditState *st, const uint8_t *utf8, uint32_t len,
                           uint64_t now_us, const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc || !utf8 || len == 0) return false;
    if (st->view.sel_mode != BRD_SEL_BLOCK || !st->view.has_selection)
        return false;
    if (es_block_is_axis(st))
        return es_block_axis_insert(st, utf8, len, now_us, vp);
    return es_block_replace(st, utf8, len, now_us, vp);
}

/* Indent/outdent the block rows in the leading-whitespace zone, keeping
 * the rectangle selected and shifting it with the text. */
static bool es_block_indent_zone(BrdEditState *st, bool outdent,
                                 uint64_t now_us, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    int n = r1 - r0 + 1;
    int8_t *deltas = (int8_t *)malloc((size_t)n);
    if (!deltas) {
        brd_oom_report("malloc", "brd_block.indent.deltas", (size_t)n, NULL);
        return false;
    }

    int active_row = v->caret_row;
    int32_t active_cell = v->caret_cell;
    uint32_t cells_before = 0;
    bool cells_known = es_row_cells(doc, active_row, &cells_before);

    BrdOpSelSnap pre = sel_snap_of(st);
    BrdEditInfo ei;
    brd_doc_begin_group_pre(doc, &pre);
    bool ok = brd_doc_indent_range(doc, r0, r1, outdent,
                                   v->caret_row, v->caret_col, deltas, &ei);
    brd_doc_end_group(doc);
    if (!ok) {
        free(deltas);
        return false;
    }

    int32_t cell_delta = 0;
    if (!outdent) {
        uint32_t tab = doc->tab_size > 0 ? (uint32_t)doc->tab_size : 1u;
        cell_delta = (int32_t)tab;
    } else if (cells_known) {
        uint32_t cells_after = 0;
        if (es_row_cells(doc, active_row, &cells_after))
            cell_delta = (int32_t)cells_after - (int32_t)cells_before;
    }
    free(deltas);

    int32_t c0 = v->blk_c0 + cell_delta;
    int32_t c1 = v->blk_c1 + cell_delta;
    int32_t anchor = st->banchor_cell + cell_delta;
    if (c0 < 0) c0 = 0;
    if (c1 < c0) c1 = c0;
    if (anchor < 0) anchor = 0;
    active_cell += cell_delta;
    if (active_cell < 0) active_cell = 0;

    st->banchor_cell = anchor;
    es_block_set_active(st, active_row, active_cell);
    brd_view_set_block(v, st->banchor_row, st->banchor_cell,
                       active_row, v->caret_cell);
    if (v->sel_mode != BRD_SEL_BLOCK) {
        /* the rectangle collapsed */
        es_block_finish(st, active_row, active_cell, now_us, vp);
    } else {
        BrdOpSelSnap post = sel_snap_of(st);
        brd_doc_group_post_sel(doc, &post);
    }
    notify_doc_changed(st, &ei);
    brd_edit_finish_caret(st, vp, now_us);
    return true;
}

/* Delete up to one indent step of whitespace immediately left of c0 on
 * every row that has whitespace there; other rows stay untouched. */
static bool es_block_outdent_left(BrdEditState *st, uint32_t c0, int r0,
                                  int r1, uint64_t now_us,
                                  const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    uint32_t tab = doc->tab_size > 0 ? (uint32_t)doc->tab_size : 1u;
    uint32_t step = c0 % tab;
    if (step == 0) step = tab;
    if (step > c0) step = c0;
    if (step == 0) return false;
    uint32_t target = c0 - step;

    int n = r1 - r0 + 1;
    bool *mask = (bool *)calloc((size_t)n, sizeof *mask);
    if (!mask) {
        brd_oom_report("malloc", "brd_block.outdent.mask", (size_t)n, NULL);
        return false;
    }
    bool any = false;
    for (int r = r0; r <= r1; r++) {
        uint32_t cells = 0;
        bool known = es_row_cells(doc, r, &cells);
        if (es_row_in_range(doc, r, target, c0, known, cells)) {
            mask[r - r0] = true;
            any = true;
        }
    }
    if (!any) {
        free(mask);
        return false;
    }

    EsBlockEdit be;
    bool ok = es_block_apply(st, r0, r1, target, c0, false, NULL, 0,
                             NULL, NULL, mask, &be);
    free(mask);
    if (!ok) return false;
    if (!be.changed) return false;

    int32_t c0n = (int32_t)c0 - (int32_t)step;
    int32_t c1n = v->blk_c1 - (int32_t)step;
    int32_t anchor = st->banchor_cell - (int32_t)step;
    int32_t active = v->caret_cell - (int32_t)step;
    if (c0n < 0) c0n = 0;
    if (c1n < c0n) c1n = c0n;
    if (anchor < 0) anchor = 0;
    if (active < 0) active = 0;
    st->banchor_cell = anchor;
    es_block_set_active(st, v->caret_row, active);
    brd_view_set_block(v, st->banchor_row, st->banchor_cell,
                       v->caret_row, v->caret_cell);
    if (v->sel_mode != BRD_SEL_BLOCK) {
        es_block_finish(st, v->caret_row, active, now_us, vp);
    } else {
        BrdOpSelSnap post = sel_snap_of(st);
        brd_doc_group_post_sel(doc, &post);
    }
    notify_doc_changed(st, &be.ei);
    brd_edit_finish_caret(st, vp, now_us);
    return true;
}

static bool es_block_tab(BrdEditState *st, bool outdent, uint64_t now_us,
                         const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc || v->sel_mode != BRD_SEL_BLOCK || !v->has_selection)
        return false;
    if (wrap_on(st)) return false;

    if (v->blk_c0 == 0 && es_block_rows_in_indent_zone(st))
        return es_block_indent_zone(st, outdent, now_us, vp);
    if (outdent) return es_block_outdent_left(st, (uint32_t)v->blk_c0,
                                              v->blk_r0, v->blk_r1,
                                              now_us, vp);

    if (es_block_is_axis(st)) {
        uint32_t tab = doc->tab_size > 0 ? (uint32_t)doc->tab_size : 1u;
        uint8_t stack_spaces[32];
        uint8_t *spaces = stack_spaces;
        uint32_t n = 0;
        if (brd_doc_indent_spaces(doc, v->blk_r0)) {
            n = tab - (uint32_t)v->blk_c0 % tab;
            if (n == 0) n = tab;
            if (n > sizeof stack_spaces) {
                spaces = (uint8_t *)malloc(n);
                if (!spaces) {
                    brd_oom_report("malloc", "brd_block.axis.tab", n, NULL);
                    return false;
                }
            }
            memset(spaces, ' ', n);
            bool ok = es_block_axis_insert(st, spaces, n, now_us, vp);
            if (spaces != stack_spaces) free(spaces);
            return ok;
        }
        return es_block_axis_insert(st, (const uint8_t *)"\t", 1,
                                    now_us, vp);
    }

    uint32_t tab = doc->tab_size > 0 ? (uint32_t)doc->tab_size : 1u;
    uint8_t stack_spaces[32];
    uint8_t *spaces = stack_spaces;
    uint32_t n = 0;
    if (brd_doc_indent_spaces(doc, v->blk_r0)) {
        n = tab - (uint32_t)v->blk_c0 % tab;
        if (n == 0) n = tab;
        if (n > sizeof stack_spaces) {
            spaces = (uint8_t *)malloc(n);
            if (!spaces) {
                brd_oom_report("malloc", "brd_block.tab.spaces", n, NULL);
                return false;
            }
        }
        memset(spaces, ' ', n);
        bool ok = es_block_replace(st, spaces, n, now_us, vp);
        if (spaces != stack_spaces) free(spaces);
        return ok;
    }
    return es_block_replace(st, (const uint8_t *)"\t", 1, now_us, vp);
}

/* Cells taken by `len` payload bytes starting at `start_cell` (tab stops
 * are relative to the insertion column). */
static uint32_t es_paste_cells_from(uint32_t start_cell, const uint8_t *p,
                                    uint32_t len, int tab_size)
{
    if (tab_size < 1) tab_size = 1;
    uint32_t cell = start_cell;
    uint32_t off = 0;
    while (off < len) {
        uint32_t cp = brd_sesc_cp_at(p + off, len - off);
        uint32_t n  = brd_sesc_seq_len(p + off, len - off);
        if (!n) n = 1;
        off += n;
        if (cp == '\t')
            cell += (uint32_t)tab_size - cell % (uint32_t)tab_size;
        else
            cell += brd_eaw_cells(cp);
    }
    return cell;
}

/* brd_doc_insert_block blob for nrows clip lines with pad_first spaces on
 * the first one; the last piece has no EOL (the receiver keeps its tail). */
static uint8_t *es_paste_rows_blob(const uint8_t *const *rows,
                                   const uint32_t *lens, int nrows,
                                   BrdEol eol, uint32_t pad_first,
                                   uint32_t *out_len)
{
    uint64_t total = 4 + pad_first;
    for (int i = 0; i < nrows; i++) total += 5 + lens[i];
    if (total > UINT32_MAX) return NULL;
    uint8_t *blob = (uint8_t *)malloc((size_t)total);
    if (!blob) {
        brd_oom_report("malloc", "brd_edit.paste.rows", (size_t)total, NULL);
        return NULL;
    }
    uint8_t *p = blob;
    uint32_t count = (uint32_t)nrows;
    *p++ = (uint8_t)count;
    *p++ = (uint8_t)(count >> 8);
    *p++ = (uint8_t)(count >> 16);
    *p++ = (uint8_t)(count >> 24);
    for (int i = 0; i < nrows; i++) {
        uint32_t add = i == 0 ? pad_first : 0;
        uint32_t sl = lens[i] + add;
        *p++ = (uint8_t)sl;
        *p++ = (uint8_t)(sl >> 8);
        *p++ = (uint8_t)(sl >> 16);
        *p++ = (uint8_t)(sl >> 24);
        if (add) {
            memset(p, ' ', add);
            p += add;
        }
        if (lens[i]) memcpy(p, rows[i], lens[i]);
        p += lens[i];
        *p++ = i + 1 < nrows ? (uint8_t)eol : (uint8_t)BRD_EOL_NONE;
    }
    *out_len = (uint32_t)(p - blob);
    return blob;
}

/* Paste clip lines over a BLOCK rectangle.
 *
 * nrows == M (or nrows == 1) replaces the rectangle row by row. Otherwise
 * (or force_full) every one of the M rectangle rows receives the whole
 * fragment, growing the document by (nrows-1)*M lines — the VS Code
 * multi-cursor behavior; the classic rectangle model is backlog. */
static bool es_block_paste_rows(BrdEditState *st, const uint8_t *const *rows,
                                const uint32_t *row_lens, int nrows,
                                bool force_full, uint64_t now_us,
                                const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc || v->sel_mode != BRD_SEL_BLOCK || !v->has_selection)
        return false;
    if (nrows < 1 || !rows || !row_lens) return false;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t c0 = (uint32_t)v->blk_c0, c1 = (uint32_t)v->blk_c1;
    if (r0 < 0) r0 = 0;
    if (r1 >= doc->line_count) r1 = doc->line_count - 1;
    if (r0 > r1 || c1 < c0) return false;
    bool zero = c1 == c0;

    int m = r1 - r0 + 1;
    int active_row = v->caret_row;
    if (active_row < r0) active_row = r0;
    if (active_row > r1) active_row = r1;

    bool dup = force_full || (nrows > 1 && nrows != m);
    if (!dup) {
        const uint8_t *payload = NULL;
        uint32_t payload_len = 0;
        const uint8_t *const *row_payload = NULL;
        const uint32_t *row_lens_src = NULL;
        if (nrows == m) {
            row_payload = rows;
            row_lens_src = row_lens;
        } else {
            payload = rows[0];
            payload_len = row_lens[0];
        }
        EsBlockEdit be;
        if (!es_block_apply(st, r0, r1, c0, c1, true, payload, payload_len,
                            row_payload, row_lens_src, NULL, &be))
            return false;

        const uint8_t *pl = row_payload ? row_payload[active_row - r0]
                                        : payload;
        uint32_t pl_len = row_lens_src ? row_lens_src[active_row - r0]
                                       : payload_len;
        uint32_t end_cell = es_paste_cells_from(c0, pl, pl_len,
                                                doc->tab_size);
        if (zero) {
            bool same = true;
            for (int r = r0; r <= r1 && same; r++) {
                const uint8_t *p = row_payload
                    ? row_payload[r - r0] : payload;
                uint32_t l = row_lens_src ? row_lens_src[r - r0]
                                          : payload_len;
                if (es_paste_cells_from(c0, p, l, doc->tab_size) != end_cell)
                    same = false;
            }
            if (!be.changed) return true;
            if (same) {
                es_axis_commit(st, (int32_t)end_cell, active_row, &be,
                               now_us, vp);
            } else {
                es_axis_collapse(st, &be.ei, active_row,
                                 es_block_col_of_cell(doc, active_row,
                                                      (int32_t)end_cell),
                                 now_us, vp);
            }
            return true;
        }
        es_block_finish(st, active_row, (int32_t)end_cell, now_us, vp);
        if (be.changed) {
            BrdOpSelSnap post = sel_snap_of(st);
            brd_doc_group_post_sel(doc, &post);
            notify_doc_changed(st, &be.ei);
        }
        return true;
    }

    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);

    EsBlockEdit be;
    memset(&be, 0, sizeof be);
    if (!zero
        && !es_block_apply(st, r0, r1, c0, c1, false, NULL, 0,
                           NULL, NULL, NULL, &be)) {
        brd_doc_end_group(doc);
        return false;
    }

    BrdEditInfo *ins = (BrdEditInfo *)calloc((size_t)2 * m, sizeof *ins);
    if (!ins) {
        brd_oom_report("malloc", "brd_block.paste.ins",
                       (size_t)2 * m * sizeof *ins, NULL);
        brd_doc_end_group(doc);
        return false;
    }

    int ins_count = 0;
    int caret_col = 0;
    bool caret_set = false;
    for (int r = r1; r >= r0; r--) {
        uint32_t cells = 0;
        es_row_cells(doc, r, &cells);
        uint32_t pad = c0 > cells ? c0 - cells : 0;
        uint32_t ins_col;
        if (zero) {
            BrdEditInfo split_ei;
            bool split = false;
            if (!es_axis_split_tab_at(st, r, c0, &split_ei, &split,
                                      &ins_col)) {
                brd_doc_end_group(doc);
                free(ins);
                return false;
            }
            if (split) ins[ins_count++] = split_ei;
        } else {
            ins_col = brd_grid_col_of_cell(doc, r, (int32_t)c0);
        }
        uint32_t blob_len = 0;
        uint8_t *blob = es_paste_rows_blob(rows, row_lens, nrows,
                                           doc->paste_eol, pad, &blob_len);
        if (!blob) {
            brd_doc_end_group(doc);
            free(ins);
            return false;
        }
        BrdEditInfo ei;
        int nr = r, nc = (int)ins_col;
        bool ok = brd_doc_insert_block(doc, r, ins_col, blob, blob_len,
                                       &ei, &nr, &nc);
        free(blob);
        if (!ok) {
            brd_doc_end_group(doc);
            free(ins);
            return false;
        }
        ins[ins_count++] = ei;
        if (r == active_row) {
            caret_col = nrows > 1 ? (int)row_lens[nrows - 1]
                                  : (int)(ins_col + pad + row_lens[0]);
            caret_set = true;
        }
    }
    brd_doc_end_group(doc);

    for (int i = 0; i + 1 < ins_count; i++) ins[i].next = &ins[i + 1];
    const BrdEditInfo *chain = NULL;
    if (be.changed) {
        be.ei.next = ins_count ? &ins[0] : NULL;
        chain = &be.ei;
    } else if (ins_count) {
        chain = &ins[0];
    }

    drop_block(st);
    if (caret_set) {
        int cr = active_row + (active_row - r0 + 1) * (nrows - 1);
        brd_edit_set_caret(st, cr, caret_col, true);
        brd_edit_finish_caret(st, vp, now_us);
    }
    {
        BrdOpSelSnap post = sel_snap_of(st);
        brd_doc_group_post_sel(doc, &post);
    }
    if (chain) notify_doc_changed(st, chain);
    free(ins);
    return true;
}

static bool es_block_move(BrdEditState *st, BrdEditMove cmd, bool extend,
                          uint64_t now_us, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    (void)extend;
    if (!v->doc) return false;
    if (wrap_on(st)) return false;   /* block selection is unavailable */

    int row = v->caret_row;
    int32_t cell = v->caret_cell >= 0
        ? v->caret_cell
        : (int32_t)brd_grid_cell_of_col(v->doc, row,
                                        (uint32_t)v->caret_col);

    if (v->sel_mode != BRD_SEL_BLOCK) {
        st->banchor_row  = row;
        st->banchor_cell = cell;
        v->sel_mode      = BRD_SEL_BLOCK;
        v->has_selection = false;
    }

    switch (cmd) {
    case BRD_EDIT_MOVE_BLOCK_CHAR_LEFT:  cell--; break;
    case BRD_EDIT_MOVE_BLOCK_CHAR_RIGHT: cell++; break;
    case BRD_EDIT_MOVE_BLOCK_LINE_UP:    row--; break;
    case BRD_EDIT_MOVE_BLOCK_LINE_DOWN:  row++; break;
    case BRD_EDIT_MOVE_BLOCK_PAGE_UP:
        row -= vp->rows;
        break;
    case BRD_EDIT_MOVE_BLOCK_PAGE_DOWN:
        row += vp->rows;
        break;
    default: return false;
    }

    if (row < 0) row = 0;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    if (cell < 0) cell = 0;
    brd_view_set_block(v, st->banchor_row, st->banchor_cell, row, cell);
    es_block_set_active(st, row, cell);
    brd_edit_finish_caret(st, vp, now_us);
    return true;
}

/* ── clipboard engine (T1.3) ────────────────────────────────────────── */

typedef struct {
    uint32_t off, len;
} EsPasteSeg;

/* Copy the active selection: block → the cell-rectangle text; stream →
 * each line keeps its own EOL. An empty stream selection is a no-op. */
static bool es_copy_selection(BrdEditState *st, uint8_t **out_bytes,
                              uint32_t *out_len, bool *out_column)
{
    BrdDoc *doc = st->view.doc;
    *out_bytes = NULL;
    *out_len = 0;
    *out_column = false;
    if (!doc || !st->view.has_selection) return false;

    bool is_block = st->view.sel_mode == BRD_SEL_BLOCK;
    uint32_t len = 0;
    uint8_t *bytes = NULL;
    if (is_block) {
        if (!es_block_copy_text(st, &bytes, &len)) return false;
    } else {
        if (st->view.sel_mode != BRD_SEL_STREAM) return false;
        if (st->view.sel_row0 == st->view.sel_row1
            && st->view.sel_col0 == st->view.sel_col1)
            return true;   /* empty selection: nothing to copy or lose */

        bytes = brd_doc_get_text_range(doc,
            st->view.sel_row0, st->view.sel_col0,
            st->view.sel_row1, st->view.sel_col1, &len);
        if (!bytes) return false;
    }
    *out_bytes = bytes;
    *out_len = len;
    *out_column = is_block;
    return true;
}

bool brd_edit_can_copy(const BrdEditState *st)
{
    if (!st->view.has_selection) return false;
    if (st->view.sel_mode == BRD_SEL_BLOCK)
        return st->view.blk_c1 > st->view.blk_c0;
    return true;
}

bool brd_edit_copy(BrdEditState *st, uint8_t **out_bytes, uint32_t *out_len,
                   bool *out_column)
{
    uint8_t *bytes = NULL;
    uint32_t len = 0;
    bool column = false;
    if (!es_copy_selection(st, &bytes, &len, &column)) return false;
    bool packed = true;
    if (st->env.clip_set)
        packed = st->env.clip_set(st->env.ud, bytes, len, column);
    if (out_bytes) {
        *out_bytes = bytes;
    } else {
        free(bytes);
    }
    if (out_len) *out_len = len;
    if (out_column) *out_column = column;
    /* a caller that asked for the bytes still gets them; a clipboard-only
     * call reports the pack failure so the platform can surface it */
    return packed || out_bytes != NULL;
}

bool brd_edit_cut(BrdEditState *st, uint64_t now_us,
                  const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    bool has_sel = v->has_selection;
    bool stream_sel = has_sel && v->sel_mode == BRD_SEL_STREAM;
    bool block_sel  = has_sel && v->sel_mode == BRD_SEL_BLOCK;
    uint8_t *bytes = NULL;
    uint32_t len = 0;
    bool column = false;
    if (!es_copy_selection(st, &bytes, &len, &column)) return false;
    bool packed = true;
    if (st->env.clip_set)
        packed = st->env.clip_set(st->env.ud, bytes, len, column);
    free(bytes);
    /* never delete text that did not reach the clipboard */
    if (!packed) return false;
    if (!has_sel) return true;
    if (block_sel) return es_block_delete(st, now_us, vp);
    if (!stream_sel) return true;
    if (!es_delete_selection(st, vp, now_us)) return false;
    es_after_edit(st, v->caret_row, v->caret_col, now_us, vp);
    return true;
}

/* Split internal bytes into paste lines: a plain CR/LF byte scan (UTF-8
 * keeps 0x0D/0x0A bytes only inside line breaks). Returns the segment
 * count; fills seg when non-NULL (must hold the counted number). */
static uint32_t es_paste_segments(const uint8_t *bytes, uint32_t n,
                                  EsPasteSeg *seg)
{
    uint32_t count = 0, i = 0;
    for (;;) {
        uint32_t end = i;
        while (end < n && bytes[end] != 0x0D && bytes[end] != 0x0A)
            end++;
        if (seg) {
            seg[count].off = i;
            seg[count].len = end - i;
        }
        count++;
        if (end >= n) break;
        i = end + ((bytes[end] == 0x0D && end + 1 < n
                    && bytes[end + 1] == 0x0A) ? 2u : 1u);
    }
    return count;
}

/* Piece-format blob (see brd_doc.h insert_block): every segment with its
 * own EOL marker, the last one BRD_EOL_NONE; pad_first spaces are
 * prepended to the first segment and pad_last appended to the last
 * (virtual-space / split-tab materialization in one undo step). */
static uint8_t *es_paste_blob_build(const EsPasteSeg *seg, uint32_t nseg,
                                    const uint8_t *bytes, BrdEol eol,
                                    uint32_t pad_first, uint32_t pad_last,
                                    uint32_t *out_len)
{
    uint32_t len = 4 + pad_first + pad_last;
    for (uint32_t s = 0; s < nseg; s++)
        len += 5 + seg[s].len;
    uint8_t *blob = (uint8_t *)malloc(len);
    if (!blob) {
        brd_oom_report("malloc", "brd_edit.paste.blob", len, NULL);
        return NULL;
    }
    uint8_t *p = blob;
    *p++ = (uint8_t)nseg;
    *p++ = (uint8_t)(nseg >> 8);
    *p++ = (uint8_t)(nseg >> 16);
    *p++ = (uint8_t)(nseg >> 24);
    for (uint32_t s = 0; s < nseg; s++) {
        uint32_t seg_len = seg[s].len;
        uint32_t first = s == 0 ? pad_first : 0;
        uint32_t last  = s + 1 == nseg ? pad_last : 0;
        uint32_t sl = seg_len + first + last;
        *p++ = (uint8_t)sl;
        *p++ = (uint8_t)(sl >> 8);
        *p++ = (uint8_t)(sl >> 16);
        *p++ = (uint8_t)(sl >> 24);
        if (first) {
            memset(p, ' ', first);
            p += first;
        }
        if (seg_len) memcpy(p, bytes + seg[s].off, seg_len);
        p += seg_len;
        if (last) {
            memset(p, ' ', last);
            p += last;
        }
        *p++ = (s + 1 < nseg) ? (uint8_t)eol : (uint8_t)BRD_EOL_NONE;
    }
    *out_len = len;
    return blob;
}

static uint32_t es_clip_cells_from(uint32_t start_cell, const uint8_t *p,
                                   uint32_t len, int tab_size)
{
    return es_paste_cells_from(start_cell, p, len, tab_size);
}

static uint32_t es_clip_clusters(const uint8_t *p, uint32_t len)
{
    uint32_t count = 0, off = 0;
    while (off < len) {
        uint32_t n = brd_sesc_seq_len(p + off, len - off);
        if (!n) n = 1;
        off += n;
        count++;
    }
    return count;
}

/* Byte column after `count` clusters from byte column col (line end as
 * the cap: an overwrite never eats the EOL). */
static uint32_t es_clip_advance_clusters(BrdDoc *doc, int row, uint32_t col,
                                         uint32_t count)
{
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    uint32_t off = col;
    while (count-- && off < lb.len) {
        uint32_t n = brd_sesc_seq_len(lb.ptr + off, lb.len - off);
        if (!n) n = 1;
        off += n;
    }
    return off;
}

/* 1 = split, 0 = no tab edge at the cell, -1 = allocation/edit failure. */
static int es_split_tab_at(BrdEditState *st, int row, uint32_t cell,
                           BrdEditInfo *out)
{
    BrdDoc *doc = st->view.doc;
    BrdGridCluster cl;
    if (!brd_grid_cluster_at_cell(doc, row, (int32_t)cell, &cl)) return 0;
    if (cl.kind != BRD_CLUSTER_TAB) return 0;
    if (cell <= cl.first_cell
        || cell >= cl.first_cell + cl.cells) return 0;
    uint8_t *sp = (uint8_t *)malloc(cl.cells ? cl.cells : 1);
    if (!sp) {
        brd_oom_report("malloc", "brd_edit.paste.tabsplit", cl.cells, NULL);
        return -1;
    }
    memset(sp, ' ', cl.cells);
    BrdReplaceSpan span = {
        .row = row,
        .col = cl.byte_off,
        .old_len = cl.byte_len,
        .new_bytes = sp,
        .new_len = cl.cells,
    };
    bool ok = brd_doc_replace_spans(doc, &span, 1,
                                    st->view.caret_row,
                                    st->view.caret_col, out);
    free(sp);
    return ok ? 1 : -1;
}

/* Append `need` empty lines at EOF as one insert_block op. */
static bool es_paste_extend_eof(BrdDoc *doc, int need, BrdEditInfo *out)
{
    if (need <= 0) return true;
    int last = doc->line_count - 1;
    uint32_t tail = brd_doc_line_len(doc, last);
    uint32_t count = (uint32_t)need + 1;
    uint32_t len = 4 + count * 5;
    uint8_t *blob = (uint8_t *)malloc(len);
    if (!blob) {
        brd_oom_report("malloc", "brd_edit.paste.eof", len, NULL);
        return false;
    }
    uint8_t *p = blob;
    *p++ = (uint8_t)count;
    *p++ = (uint8_t)(count >> 8);
    *p++ = (uint8_t)(count >> 16);
    *p++ = (uint8_t)(count >> 24);
    for (uint32_t i = 0; i < count; i++) {
        *p++ = 0;
        *p++ = 0;
        *p++ = 0;
        *p++ = 0;
        *p++ = i + 1 < count ? (uint8_t)doc->paste_eol
                             : (uint8_t)BRD_EOL_NONE;
    }
    int nr = last, nc = (int)tail;
    bool ok = brd_doc_insert_block(doc, last, tail, blob, len, out,
                                   &nr, &nc);
    free(blob);
    return ok;
}

/* Column insert at the caret (or at the start of a deleted stream
 * selection): one line per clip row, left padding to the caret cell,
 * right padding to the widest row, EOF grown as needed. */
static bool es_paste_column(BrdEditState *st, const uint8_t *bytes,
                            const EsPasteSeg *seg, uint32_t nseg,
                            BrdOpSelSnap pre, uint64_t now_us,
                            const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!nseg) return false;

    EsTxn tx;
    es_txn_begin(&tx, st, pre, true, true);
    if (!es_txn_delete(&tx)) {
        es_txn_end(&tx);
        return false;
    }

    int row = v->caret_row, col = v->caret_col;
    uint32_t c0 = (!wrap_on(st) && v->caret_cell >= 0)
                ? (uint32_t)v->caret_cell
                : edit_cell_of_col(st, row, (uint32_t)col);

    BrdEditInfo *steps = (BrdEditInfo *)calloc((size_t)nseg * 3 + 2,
                                               sizeof *steps);
    if (!steps) {
        brd_oom_report("malloc", "brd_edit.paste.colsteps",
                       ((size_t)nseg * 3 + 2) * sizeof *steps, NULL);
        es_txn_end(&tx);
        return false;
    }
    int nsteps = 0;
    bool failed = false;

    int need = (int)nseg - (doc->line_count - row);
    if (need > 0) {
        if (es_paste_extend_eof(doc, need, &steps[nsteps])) {
            nsteps++;
        } else {
            failed = true;
        }
    }

    uint32_t max_end = c0;
    if (!failed) {
        for (uint32_t i = 0; i < nseg; i++) {
            uint32_t end = es_clip_cells_from(c0, bytes + seg[i].off,
                                              seg[i].len, doc->tab_size);
            if (end > max_end) max_end = end;
        }
    }

    int fin_row = row + (int)nseg - 1;
    int fin_col = col;
    for (uint32_t i = 0; !failed && i < nseg; i++) {
        int r = row + (int)i;
        uint32_t cells = brd_grid_line_cells(doc, r);
        uint32_t pad_left = c0 > cells ? c0 - cells : 0;
        uint32_t end_cell = es_clip_cells_from(c0, bytes + seg[i].off,
                                               seg[i].len, doc->tab_size);
        uint32_t pad_right = max_end > end_cell ? max_end - end_cell : 0;

        BrdEditInfo sp_ei;
        int sp = es_split_tab_at(st, r, c0, &sp_ei);
        if (sp < 0) {
            failed = true;
            break;
        }
        if (sp) steps[nsteps++] = sp_ei;
        uint32_t ins_pos = brd_grid_col_of_cell(doc, r, (int32_t)c0);

        if (v->overwrite && !tx.had_sel) {
            uint32_t ncl = es_clip_clusters(bytes + seg[i].off, seg[i].len);
            uint32_t end_pos = es_clip_advance_clusters(doc, r, ins_pos,
                                                        ncl);
            if (end_pos > ins_pos) {
                BrdEditInfo de;
                if (!brd_doc_delete_range(doc, r, (int)ins_pos,
                                          r, (int)end_pos, &de)) {
                    failed = true;
                    break;
                }
                steps[nsteps++] = de;
            }
        }
        if (failed) break;

        uint32_t total = pad_left + seg[i].len + pad_right;
        uint8_t *buf = (uint8_t *)malloc(total ? total : 1);
        if (!buf) {
            brd_oom_report("malloc", "brd_edit.paste.colrow",
                           total ? total : 1, NULL);
            failed = true;
            break;
        }
        uint8_t *p = buf;
        if (pad_left) {
            memset(p, ' ', pad_left);
            p += pad_left;
        }
        if (seg[i].len) {
            memcpy(p, bytes + seg[i].off, seg[i].len);
            p += seg[i].len;
        }
        if (pad_right) {
            memset(p, ' ', pad_right);
            p += pad_right;
        }
        if (total) {
            BrdEditInfo ie;
            int nr = r, nc = (int)ins_pos;
            bool ok = brd_doc_insert_bytes(doc, r, ins_pos, buf, total,
                                           &ie, &nr, &nc);
            free(buf);
            if (!ok) {
                failed = true;
                break;
            }
            steps[nsteps++] = ie;
        } else {
            free(buf);
        }
        if (r == fin_row) fin_col = (int)(ins_pos + total);
    }
    es_txn_end(&tx);

    for (int i = 0; i + 1 < nsteps; i++) steps[i].next = &steps[i + 1];
    const BrdEditInfo *chain = nsteps ? &steps[0] : NULL;
    es_txn_note_delete(&tx);
    es_txn_finish(&tx, chain, fin_row, fin_col, false, now_us, vp);
    free(steps);
    return !failed;
}

/* ── paste dispatch (T1.3) ──────────────────────────────────────────── */

static bool es_paste_ex(BrdEditState *st, const uint8_t *bytes, uint32_t n,
                        bool column, bool plain, uint64_t now_us,
                        const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return false;
    if (plain) column = false;

    /* An empty clip with nothing selected has nothing to paste; a bulk
     * insert of zero bytes would leave a zero-length undo op behind. */
    if (n == 0 && !v->has_selection) return true;

    uint32_t nseg = 0;
    EsPasteSeg *seg = NULL;
    if (n > 0) {
        nseg = es_paste_segments(bytes, n, NULL);
        seg = (EsPasteSeg *)malloc((size_t)nseg * sizeof *seg);
        if (!seg) {
            brd_oom_report("malloc", "brd_edit.paste.segments",
                           (size_t)nseg * sizeof *seg, NULL);
            return false;
        }
        es_paste_segments(bytes, n, seg);
    }

    BrdOpSelSnap pre = sel_snap_of(st);
    bool block = v->has_selection && v->sel_mode == BRD_SEL_BLOCK;
    if (block) {
        /* External clips almost always end with an EOL; a marked clip
         * does not, so its trailing empty line is intentional. */
        if (!column && nseg > 1 && seg[nseg - 1].len == 0) nseg--;
        if (n == 0) nseg = 1;
        static const uint8_t empty_row = 0;
        const uint8_t **rows = (const uint8_t **)calloc(
            (size_t)nseg, sizeof *rows);
        uint32_t *lens = (uint32_t *)calloc((size_t)nseg, sizeof *lens);
        if (!rows || !lens) {
            brd_oom_report("malloc", "brd_edit.paste.rows",
                           (size_t)nseg * (sizeof *rows + sizeof *lens),
                           NULL);
            free(rows);
            free(lens);
            free(seg);
            return false;
        }
        for (uint32_t i = 0; i < nseg; i++) {
            rows[i] = n ? bytes + seg[i].off : &empty_row;
            lens[i] = n ? seg[i].len : 0;
        }
        bool ok = es_block_paste_rows(st, rows, lens, (int)nseg, plain,
                                      now_us, vp);
        free(rows);
        free(lens);
        free(seg);
        return ok;
    }

    if (column && nseg > 0) {
        bool ok = es_paste_column(st, bytes, seg, nseg, pre, now_us, vp);
        free(seg);
        return ok;
    }

    drop_block(st);

    int row = v->caret_row, col = v->caret_col;
    BrdEditInfo ei;
    int nr, nc;
    EsTxn tx;
    es_txn_begin(&tx, st, pre, true, true);
    bool del_ok = es_txn_delete(&tx);
    if (!del_ok) {
        es_txn_end(&tx);
        free(seg);
        return false;
    }
    row = v->caret_row;
    col = v->caret_col;
    nr = row;
    nc = col;

    /* The target indent style is fixed before any inserted bytes exist:
     * AUTO that finds no non-empty sample must not guess. */
    bool conv_spaces = false;
    bool conv_style = brd_doc_indent_style(doc, row, &conv_spaces);

    uint32_t pad_first = 0, pad_last = 0;
    BrdGridCluster tabcl;
    bool tab_split = caret_cluster_strict(st, row, &tabcl)
                  && tabcl.kind == BRD_CLUSTER_TAB;
    if (tab_split) {
        pad_first = (uint32_t)(v->caret_cell - (int32_t)tabcl.first_cell);
        pad_last  = tabcl.cells - pad_first;
    } else if (!v->has_selection && v->vspace && !wrap_on(st)
               && v->caret_cell
                  > (int32_t)brd_grid_line_cells(doc, row)) {
        pad_first = (uint32_t)(v->caret_cell
                    - (int32_t)brd_grid_line_cells(doc, row));
    }

    BrdEditInfo tab_del;
    bool have_tab_del = false;
    uint32_t ins_col = (uint32_t)col;
    if (tab_split) {
        if (brd_doc_delete_fwd(doc, row, (int)tabcl.byte_off,
                               (int)tabcl.byte_len, &tab_del)) {
            have_tab_del = true;
            ins_col = tabcl.byte_off;
        } else {
            tab_split = false;
            pad_first = pad_last = 0;
        }
    }

    /* Overwrite: replace as many clusters as the first clip line carries,
     * never past the EOL. A selection was already deleted above (selection
     * wins over overtype), and the tab-split branch above is itself an
     * overwrite of the tab. */
    BrdEditInfo ovr_del;
    bool have_ovr_del = false;
    if (v->overwrite && !tx.had_sel && !tab_split && nseg > 0) {
        uint32_t ncl = es_clip_clusters(bytes + seg[0].off, seg[0].len);
        uint32_t end = es_clip_advance_clusters(doc, row, ins_col, ncl);
        if (end > ins_col
            && brd_doc_delete_range(doc, row, (int)ins_col, row, (int)end,
                                    &ovr_del))
            have_ovr_del = true;
    }

    /* One bulk insert op: a split per clip line copied the whole remaining
     * tail of a huge line into a fresh pool block every time (a 26 KB
     * paste into a 2.3 MB line was enough to exhaust the pool). */
    bool inserted = false;
    if (n > 0) {
        uint32_t blob_len = 0;
        uint8_t *blob = es_paste_blob_build(seg, nseg, bytes,
                                            doc->paste_eol,
                                            pad_first, pad_last, &blob_len);
        if (blob) {
            inserted = brd_doc_insert_block(doc, row, ins_col, blob,
                                            blob_len, &ei, &nr, &nc);
            if (!inserted) {
                /* the selection/tab delete above may have landed already;
                 * multi-step rollback is out of scope */
                nr = row, nc = (int)ins_col;
            } else if (pad_last) {
                nc -= (int)pad_last;
                if (nc < 0) nc = 0;
            }
            free(blob);
        } else {
            nr = row, nc = (int)ins_col;
        }
    }
    bool clip_ends_with_eol = nseg > 1 && seg[nseg - 1].len == 0;
    es_txn_end(&tx);

    free(seg);
    es_txn_note_delete(&tx);
    BrdEditInfo rins;
    bool have_rins = false;
    if (inserted) {
        uint32_t new_len = 0;
        rins = es_range_insert_bytes(&ei, &new_len)
            ? es_range_ei_len(row, (int)ins_col, nr, nc, true, 0, new_len)
            : es_range_ei(row, (int)ins_col, nr, nc, true);
        have_rins = true;
    }
    const BrdEditInfo *ins_note = NULL;
    if (have_tab_del) {
        if (have_rins) tab_del.next = &rins;
        ins_note = &tab_del;
    } else if (have_ovr_del) {
        if (have_rins) ovr_del.next = &rins;
        ins_note = &ovr_del;
    } else if (have_rins) {
        ins_note = &rins;
    }
    es_txn_finish(&tx, ins_note, nr, nc, false, now_us, vp);

    /* Second undo record: normalize the leading run of the inserted lines.
     * The first line only counts when the paste itself started at col 0;
     * every following inserted line starts at col 0 by construction. A
     * clip ending with an EOL leaves its last segment empty: the last
     * line keeps the receiver's tail and got no pasted bytes at col 0, so
     * it is not converted (the tab-split padding appended to it is a
     * separate case). */
    if (inserted && conv_style && nseg > 0
        && nseg <= (uint32_t)(INT_MAX - row)) {
        bool tail_is_receiver = clip_ends_with_eol && pad_last == 0;
        int conv_r1 = row + (int)nseg - 1 - (tail_is_receiver ? 1 : 0);
        if (conv_r1 >= doc->line_count) conv_r1 = doc->line_count - 1;
        int conv_r0 = row + (ins_col == 0 ? 0 : 1);
        if (conv_r0 <= conv_r1) {
            BrdOpSelSnap cpre = sel_snap_of(st);
            brd_doc_begin_group_pre(doc, &cpre);
            BrdEditInfo cei;
            bool conv_ok = brd_doc_convert_indent(doc, conv_r0, conv_r1,
                                                  conv_spaces, false,
                                                  v->caret_row, v->caret_col,
                                                  &cei);
            brd_doc_end_group(doc);
            if (conv_ok && cei.is_series) {
                /* the insert note measured the pasted rows under the clip's
                 * own byte lengths; conversion moved them, so realign the
                 * local wrap layout before the caret tail */
                es_wrap_note_edit(st, &cei);
                int cr = v->caret_row, cc = v->caret_col;
                BrdView tmp = { 0 };
                tmp.doc = doc;
                brd_view_apply_edit_point(&tmp, &cei, &cr, &cc);
                es_after_edit(st, cr, cc, now_us, vp);
                BrdOpSelSnap cpost = sel_snap_of(st);
                brd_doc_group_post_sel(doc, &cpost);
                notify_doc_changed(st, &cei);
            }
        }
    }
    return true;
}

bool brd_edit_paste_bytes(BrdEditState *st, const uint8_t *bytes,
                          uint32_t len, bool column, bool plain,
                          uint64_t now_us, const BrdEditViewport *vp)
{
    if (!st->view.doc) return false;
    uint8_t *clean = NULL;
    const uint8_t *src = bytes;
    if (bytes && len) {
        size_t clen = 0;
        clean = brd_sesc_sanitize_external(bytes, len, &clen);
        if (!clean) return false;
        src = clean;
        len = (uint32_t)clen;
    }
    bool ok = es_paste_ex(st, src, len, column, plain, now_us, vp);
    free(clean);
    return ok;
}

bool brd_edit_paste(BrdEditState *st, bool plain, uint64_t now_us,
                    const BrdEditViewport *vp)
{
    if (!st->env.clip_get) return false;
    uint8_t *bytes = NULL;
    uint32_t len = 0;
    bool column = false;
    if (!st->env.clip_get(st->env.ud, &bytes, &len, &column)) return false;
    bool ok = brd_edit_paste_bytes(st, bytes, len, column, plain,
                                   now_us, vp);
    free(bytes);
    return ok;
}

/* ── find / match reveal (T5.2a, port of win_edit_edit.c) ───────────── */

static bool find_fresh(const BrdEditState *st)
{
    return st->view.doc && st->find_hit_valid
        && st->find_hit_doc_id == st->view.doc->doc_id
        && st->find_hit_version == st->view.doc->content_version;
}

static bool find_total_fresh(const BrdEditState *st)
{
    return st->view.doc && st->find_total_valid
        && st->find_total_doc_id == st->view.doc->doc_id
        && st->find_total_version == st->view.doc->content_version;
}

/* Start point of a navigation search: the caret, moved past the current
 * hit when the caret sits inside it (restart = from its start). */
static void find_start_point(const BrdEditState *st, bool backward,
                             bool restart, int32_t *from_row,
                             uint32_t *from_col)
{
    const BrdView *v = &st->view;
    int32_t row = v->caret_row;
    uint32_t col = (uint32_t)(v->caret_col < 0 ? 0 : v->caret_col);
    bool fresh = find_fresh(st);
    if (fresh && restart) {
        row = st->find_hit.row;
        col = st->find_hit.col;
    } else if (fresh
               && (row > st->find_hit.row
                   || (row == st->find_hit.row
                       && col >= st->find_hit.col))
               && (row < st->find_hit.end_row
                   || (row == st->find_hit.end_row
                       && col <= st->find_hit.end_col))) {
        row = backward ? st->find_hit.row : st->find_hit.end_row;
        col = backward ? st->find_hit.col : st->find_hit.end_col;
    }
    *from_row = row;
    *from_col = col;
}

/* Cells of the current single-line stream selection; reveal and the
 * platform occlusion query agree on this span. */
static bool es_match_cells(const BrdEditState *st, int32_t *out_s,
                           int32_t *out_e, bool *out_caret_at_end)
{
    const BrdView *v = &st->view;
    if (!v->doc || !v->has_selection || v->sel_mode != BRD_SEL_STREAM
        || v->sel_row0 != v->sel_row1)
        return false;
    *out_s = (int32_t)edit_cell_of_col(st, v->sel_row0,
                                       (uint32_t)v->sel_col0);
    *out_e = (int32_t)edit_cell_of_col(st, v->sel_row1,
                                       (uint32_t)v->sel_col1);
    *out_caret_at_end = v->caret_row == v->sel_row1
                     && v->caret_col == v->sel_col1;
    return true;
}

static void es_match_visible_cells(BrdEditState *st, int32_t s, int32_t e,
                                   bool caret_at_end,
                                   const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    int32_t cells = vp->cells;
    if (cells < 3) return;
    int32_t room = cells - 2;                 /* last cell is the EOL pad */
    int32_t peek = ES_MATCH_PEEK_CELLS < room ? ES_MATCH_PEEK_CELLS : room;
    int32_t h = v->h_scroll;
    int32_t len = e - s;

    if (len <= room) {
        if (s >= h && e <= h + room) return;
        if (s < h) h = s;
        if (e > h + room) h = e - cells + 2;
    } else if (caret_at_end) {
        if (e > h + room) h = e - cells + 2;
        if (e - peek < h) h = e - peek;
    } else {
        if (s < h) h = s;
        if (s + peek > h + room) h = s + peek - cells + 2;
        if (h > s) h = s;
    }
    scroll_to_cells(st, h, vp);
}

void brd_edit_reveal_match(BrdEditState *st, const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc) return;
    BrdView *v = &st->view;
    int32_t s, e;
    bool caret_at_end;
    if (!es_match_cells(st, &s, &e, &caret_at_end)) return;

    if (!wrap_on(st)) {
        es_match_visible_cells(st, s, e, caret_at_end, vp);
        return;
    }

    int32_t cells = vp->cells;
    if (cells < 3) return;
    int32_t room = cells - 2;
    int32_t peek = ES_MATCH_PEEK_CELLS < room ? ES_MATCH_PEEK_CELLS : room;

    BrdWrap *w = v->wrap_state;
    int32_t last = e > s ? e - 1 : e;
    uint64_t vs = brd_wrap_cell_to_visual(w, v->doc, v->sel_row0,
                                          (uint32_t)s,
                                          BRD_WRAP_AFFINITY_START);
    uint64_t ve = brd_wrap_cell_to_visual(w, v->doc, v->sel_row1,
                                          (uint32_t)last,
                                          BRD_WRAP_AFFINITY_START);

    if (vs == ve) {
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(w, v->doc, (int64_t)vs, &wr)) return;
        int32_t base = (int32_t)wr.start_cell;
        es_match_visible_cells(st, s - base, e - base, caret_at_end, vp);
        return;
    }

    /* the match crosses a soft break: show both rows when they fit */
    if ((int64_t)ve - (int64_t)vs + 1 <= vp->rows) {
        int32_t lo = (int32_t)(ve - (uint64_t)vp->rows + 1);
        if (lo < 0) lo = 0;
        int32_t vtop = v->v_scroll;
        if (vtop > (int32_t)vs) vtop = (int32_t)vs;
        if (vtop < lo) vtop = lo;
        scroll_to_rows(st, vtop, vp);
    }

    /* horizontal follow-up in the caret's own visual row */
    int64_t caret_vrow = caret_at_end ? (int64_t)ve : (int64_t)vs;
    BrdWrapRow wr;
    if (!brd_wrap_visual_to_row(w, v->doc, caret_vrow, &wr)) return;
    int32_t base = (int32_t)wr.start_cell;
    int32_t cs = (caret_at_end ? e : s) - base;
    int32_t h = v->h_scroll;
    if (caret_at_end) {
        if (cs - peek < h) h = cs - peek;
    } else {
        if (cs + peek > h + room) h = cs + peek - cells + 2;
    }
    scroll_to_cells(st, h, vp);
}

void brd_edit_select_match(BrdEditState *st, const BrdFindMatch *hit,
                           bool backward, uint64_t now_us,
                           const BrdEditViewport *vp)
{
    if (!st || !hit || !vp || !st->view.doc) return;
    BrdView *v = &st->view;
    drop_block(st);
    brd_view_clear_selection(v);

    int row = hit->row;
    if (row < 0) row = 0;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    int32_t len = (int32_t)brd_doc_line_len(v->doc, row);
    int32_t start = hit->col > (uint32_t)len ? len : (int32_t)hit->col;

    int end_row = hit->end_row;
    if (end_row < row) end_row = row;
    if (end_row >= v->doc->line_count) end_row = v->doc->line_count - 1;
    int32_t end_len = (int32_t)brd_doc_line_len(v->doc, end_row);
    int32_t end = hit->end_col > (uint32_t)end_len
                ? end_len : (int32_t)hit->end_col;
    if (end_row == row && end < start) end = start;

    st->anchor_row = backward ? end_row : row;
    st->anchor_col = backward ? end : start;
    brd_edit_set_caret(st, backward ? row : end_row,
                       backward ? start : end, true);
    brd_view_set_stream(v, st->anchor_row, st->anchor_col,
                        v->caret_row, v->caret_col);
    st->banchor_row  = v->caret_row;
    st->banchor_cell = (int32_t)edit_cell_of_col(
        st, v->caret_row, (uint32_t)v->caret_col);
    brd_edit_finish_caret(st, vp, now_us);
    brd_edit_reveal_match(st, vp);
}

/* Shared search+apply tail: retry from the document edge when wrapping,
 * then select the hit and remember it. */
static bool es_find_run(BrdEditState *st, const BrdFindQuery *q,
                        bool backward, bool wrap, int32_t from_row,
                        uint32_t from_col, uint64_t now_us,
                        const BrdEditViewport *vp, BrdEditFind *out)
{
    BrdDoc *doc = st->view.doc;
    BrdFindStats stats = { 0, 0 };
    BrdFindMatch hit;
    memset(&hit, 0, sizeof hit);

    bool found = brd_find_search(doc, q, from_row, from_col, backward,
                                 &hit, &stats);
    if (!found && wrap) {
        int32_t wrap_row;
        uint32_t wrap_col = 0;
        if (q->range.active) {
            /* wrap stays inside the selection range */
            wrap_row = backward ? q->range.row1 : q->range.row0;
            wrap_col = backward ? q->range.col1 : q->range.col0;
        } else {
            wrap_row = backward ? doc->line_count : 0;
        }
        found = brd_find_search(doc, q, wrap_row, wrap_col, backward, &hit,
                                &stats);
    }
    if (out) {
        out->found = found;
        out->total = stats.total;
        out->rank  = found ? stats.rank : 0;
    }
    /* The pass saw every match in the range: seed the counter cache even
     * on a miss (the total is then 0). */
    brd_find_count_cache_store(doc, q, &st->find_count_cache, stats.total);
    if (!found) return false;

    brd_edit_select_match(st, &hit, backward, now_us, vp);
    st->find_hit         = hit;
    st->find_hit_valid   = true;
    st->find_hit_version = doc->content_version;
    st->find_hit_doc_id  = doc->doc_id;
    st->find_total       = stats.total;
    st->find_rank        = stats.rank;
    st->find_total_version = doc->content_version;
    st->find_total_doc_id  = doc->doc_id;
    st->find_total_valid   = true;
    return true;
}

bool brd_edit_find(BrdEditState *st, const BrdFindQuery *q, bool backward,
                   bool wrap, bool restart, uint64_t now_us,
                   const BrdEditViewport *vp, BrdEditFind *out)
{
    if (out) {
        out->found = false;
        out->total = 0;
        out->rank  = 0;
    }
    if (!st || !q || !q->bytes || !q->len || !vp || !st->view.doc)
        return false;

    int32_t from_row;
    uint32_t from_col;
    find_start_point(st, backward, restart, &from_row, &from_col);
    return es_find_run(st, q, backward, wrap, from_row, from_col,
                       now_us, vp, out);
}

bool brd_edit_find_next(BrdEditState *st, const BrdFindQuery *q, bool backward,
                        bool wrap, bool restart, uint64_t now_us,
                        const BrdEditViewport *vp, BrdEditFind *out)
{
    if (out) {
        out->found = false;
        out->total = BRD_FIND_TOTAL_UNKNOWN;
        out->rank  = 0;
    }
    if (!st || !q || !q->bytes || !q->len || !vp || !st->view.doc)
        return false;

    BrdDoc *doc = st->view.doc;
    int32_t from_row;
    uint32_t from_col;
    find_start_point(st, backward, restart, &from_row, &from_col);

    BrdFindMatch hit;
    memset(&hit, 0, sizeof hit);
    int32_t rank = 0;
    int32_t exact = -1;   /* set by a scan that ran to the range end */
    bool found = brd_find_next(doc, q, from_row, from_col, backward, &hit,
                               &rank, &exact);
    if (!found && wrap) {
        int32_t wrap_row;
        uint32_t wrap_col = 0;
        if (q->range.active) {
            wrap_row = backward ? q->range.row1 : q->range.row0;
            wrap_col = backward ? q->range.col1 : q->range.col0;
        } else {
            wrap_row = backward ? doc->line_count : 0;
        }
        found = brd_find_next(doc, q, wrap_row, wrap_col, backward, &hit,
                              &rank, NULL);
    }
    if (!found) {
        if (wrap) {
            /* Both passes covered the whole range: there is no match left. */
            st->find_hit_valid     = false;
            st->find_total         = 0;
            st->find_total_version = doc->content_version;
            st->find_total_doc_id  = doc->doc_id;
            st->find_total_valid   = true;
            brd_find_count_cache_store(doc, q, &st->find_count_cache, 0);
        } else if (exact >= 0) {
            /* the forward miss ran to the range end: the total is exact */
            st->find_total         = exact;
            st->find_total_version = doc->content_version;
            st->find_total_doc_id  = doc->doc_id;
            st->find_total_valid   = true;
            brd_find_count_cache_store(doc, q, &st->find_count_cache, exact);
        }
        if (out) {
            out->found = false;
            out->rank  = 0;
            out->total = wrap ? 0
                              : (find_total_fresh(st) ? st->find_total
                                                      : BRD_FIND_TOTAL_UNKNOWN);
        }
        return false;
    }

    brd_edit_select_match(st, &hit, backward, now_us, vp);
    st->find_hit         = hit;
    st->find_hit_valid   = true;
    st->find_hit_version = doc->content_version;
    st->find_hit_doc_id  = doc->doc_id;
    st->find_rank        = rank;
    if (out) {
        int32_t cached = 0;
        out->found = true;
        out->rank  = rank;
        out->total = find_total_fresh(st) ? st->find_total
                   : (brd_find_count_cache_get(doc, q, &st->find_count_cache,
                                               &cached)
                          ? cached
                          : BRD_FIND_TOTAL_UNKNOWN);
    }
    return true;
}

bool brd_edit_find_total(BrdEditState *st, const BrdFindQuery *q,
                         int32_t *out_total)
{
    if (out_total) *out_total = 0;
    if (!st || !q || !q->bytes || !q->len || !st->view.doc || !out_total)
        return false;

    int32_t total = 0;
    if (!brd_find_count_cached(st->view.doc, q, &st->find_count_cache,
                               &total))
        return false;
    if (find_fresh(st)) {
        st->find_total         = total;
        st->find_total_version = st->view.doc->content_version;
        st->find_total_doc_id  = st->view.doc->doc_id;
        st->find_total_valid   = true;
    }
    *out_total = total;
    return true;
}

bool brd_edit_find_collect(BrdEditState *st, const BrdFindQuery *q,
                           int32_t cap, BrdFindMatch **out_matches,
                           int32_t *out_count, int32_t *out_total)
{
    if (out_total) *out_total = 0;
    if (!st || !q || !st->view.doc) return false;
    int32_t total = 0;
    if (!brd_find_collect_capped(st->view.doc, q, cap, out_matches,
                                 out_count, &total))
        return false;
    brd_find_count_cache_store(st->view.doc, q, &st->find_count_cache, total);
    if (out_total) *out_total = total;
    return true;
}

bool brd_edit_find_live(BrdEditState *st, const BrdFindQuery *q, bool wrap,
                        int32_t anchor_row, uint32_t anchor_col,
                        uint64_t now_us, const BrdEditViewport *vp,
                        BrdEditFind *out)
{
    if (out) {
        out->found = false;
        out->total = 0;
        out->rank  = 0;
    }
    if (!st || !q || !q->bytes || !q->len || !vp || !st->view.doc)
        return false;

    BrdView *v = &st->view;
    if (q->range.active) {
        /* live search inside a selection always starts at its beginning */
        anchor_row = q->range.row0;
        anchor_col = q->range.col0;
    } else if (anchor_row < 0) {
        if (v->has_selection && v->sel_mode == BRD_SEL_STREAM) {
            anchor_row = v->sel_row0;
            anchor_col = (uint32_t)v->sel_col0;
        } else {
            anchor_row = v->caret_row;
            anchor_col = (uint32_t)(v->caret_col < 0 ? 0 : v->caret_col);
        }
    }
    return es_find_run(st, q, false, wrap, anchor_row, anchor_col,
                       now_us, vp, out);
}

bool brd_edit_find_state(const BrdEditState *st, BrdEditFind *out)
{
    bool fresh = find_fresh(st);
    if (out) {
        out->found = fresh;
        out->total = fresh
                   ? (find_total_fresh(st) ? st->find_total
                                           : BRD_FIND_TOTAL_UNKNOWN)
                   : 0;
        out->rank  = fresh ? st->find_rank : 0;
    }
    return fresh;
}

const BrdFindMatch *brd_edit_find_hit(const BrdEditState *st)
{
    return find_fresh(st) ? &st->find_hit : NULL;
}

void brd_edit_find_clear(BrdEditState *st)
{
    if (st) {
        st->find_hit_valid   = false;
        st->find_total_valid = false;
        brd_find_count_cache_clear(&st->find_count_cache);
    }
}

void brd_edit_find_total_clear(BrdEditState *st)
{
    if (st) {
        st->find_total_valid = false;
        brd_find_count_cache_clear(&st->find_count_cache);
    }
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
    st->clip_eol = BRD_EOL_CRLF;
    st->focused = true;
    st->brackets_enabled = true;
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
    brd_find_count_cache_clear(&st->find_count_cache);
}

BrdWrap *brd_edit_wrap(BrdEditState *st)
{
    return st->wrap_layout;
}

int32_t brd_edit_goal(const BrdEditState *st)
{
    return st->goal_cell;
}

void brd_edit_goal_sync(BrdEditState *st)
{
    if (st) goal_of_caret(st);
}

/* ── view persist (T1.4, port of win_edit_ctl.c) ────────────────────── */

static uint8_t es_persist_affinity(uint8_t a)
{
    return a == BRD_WRAP_AFFINITY_END ? BRD_WRAP_AFFINITY_END
                                      : BRD_WRAP_AFFINITY_START;
}

/* Snap a persisted byte column to a cluster boundary: the wrap layout
 * resolves it inside the target visual row (and seeds the deriv cell),
 * the doc walk keeps the no-wrap path. */
static int es_snap_col(BrdEditState *st, const BrdEditViewport *vp,
                       int row, uint32_t col)
{
    BrdView *v = &st->view;
    if (!v->doc || row < 0 || row >= v->doc->line_count) return 0;
    if (v->wrap && es_wrap_ensure_layout(st, vp)
        && brd_wrap_ensure_line(v->wrap_state, v->doc, row)) {
        uint32_t sb, sc;
        if (brd_wrap_snap_byte(v->wrap_state, v->doc, row, col, &sb, &sc)) {
            brd_deriv_note_cell(v->doc, row, sb, sc);
            return (int)sb;
        }
    }
    return (int)brd_doc_snap_col(v->doc, row, col);
}

/* Common restore tail: assign the snapshot onto the view, keep the
 * display flags, drop the selection, place the caret. Under wrap the
 * caret drives the viewport: rows above it are estimates until the scan
 * measures them, so the caret's row is pinned as the viewport top. */
static void es_restore_view(BrdEditState *st, const BrdEditViewport *vp,
                            const BrdView *snapshot)
{
    es_wrap_anchor_clear(st);

    BrdView *v = &st->view;
    BrdDoc *doc      = v->doc;

    int row = snapshot->caret_row;
    if (row < 0) row = 0;
    if (row >= doc->line_count) row = doc->line_count - 1;
    int col = snapshot->caret_col < 0
        ? 0
        : es_snap_col(st, vp, row, (uint32_t)snapshot->caret_col);

    brd_view_assign(v, snapshot, true);
    v->caret_affinity = es_persist_affinity(snapshot->caret_affinity);
    if (v->wrap) {
        /* the snapshot's v_scroll is logical (it comes from the persist
         * capture): in a wrapped pane the caret drives the view instead */
        v->h_scroll = 0;
        v->v_scroll = 0;
        brd_edit_wrap_sync(st, vp);
    }
    brd_view_clear_selection(v);
    brd_edit_set_caret(st, row, col, true);
    if (snapshot->caret_cell >= 0 && !wrap_on(st) && v->vspace)
        brd_edit_set_caret_cell(st, row, snapshot->caret_cell, -1, true);

    st->anchor_row  = v->caret_row;
    st->anchor_col  = v->caret_col;
    st->banchor_row = v->caret_row;
    st->banchor_cell = (int32_t)edit_cell_of_col(st, v->caret_row,
                                                 (uint32_t)v->caret_col);
    if (wrap_on(st)) {
        uint32_t cell = wrap_caret_cell(st);
        BrdWrapAffinity aff = v->caret_affinity == BRD_WRAP_AFFINITY_END
            ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
        uint32_t rrow = brd_wrap_row_of_cell(v->wrap_state, doc,
                                             v->caret_row, cell, aff);
        int64_t vr = (int64_t)brd_wrap_line_first_row(v->wrap_state,
                                                     v->caret_row) + rrow;
        if (vr < 0) vr = 0;
        if (vr > INT32_MAX) vr = INT32_MAX;
        v->v_scroll = (int32_t)vr;
        es_wrap_measure_viewport(st, vp);
        clamp_scroll(st, vp);
        es_wrap_anchor_reseat(st);
    } else {
        clamp_scroll(st, vp);
    }
    /* win restore reveals the caret only for the focused pane (the
     * inactive pane keeps its persisted scroll); a wrapped pane always
     * reveals because the caret drives the viewport */
    if (st->focused || wrap_on(st)) ensure_caret_visible(st, vp);
}

static void es_restore_view_at_cell(BrdEditState *st,
                                    const BrdEditViewport *vp,
                                    const BrdView *snapshot,
                                    int32_t caret_cell)
{
    BrdView snap = *snapshot;
    int row = snap.caret_row;
    if (row < 0) row = 0;
    if (row >= st->view.doc->line_count) row = st->view.doc->line_count - 1;
    if (caret_cell >= 0) {
        uint32_t col = UINT32_MAX;
        BrdView *v = &st->view;
        if (v->wrap && es_wrap_ensure_layout(st, vp)
            && brd_wrap_ensure_line(v->wrap_state, v->doc, row)
            && brd_wrap_cell_col(v->wrap_state, v->doc, row,
                                 (uint32_t)caret_cell, &col)) {
            uint32_t note_cell;
            if (brd_wrap_byte_cell(v->wrap_state, v->doc, row, col,
                                   &note_cell))
                brd_deriv_note_cell(v->doc, row, col, note_cell);
        } else {
            col = brd_grid_col_of_cell(st->view.doc, row, caret_cell);
        }
        if (col != UINT32_MAX) snap.caret_col = (int32_t)col;
    }
    es_restore_view(st, vp, &snap);
}

static bool es_restore_source(BrdEditState *st, const BrdEditViewport *vp,
                              const BrdView *snapshot,
                              size_t src_off, size_t line_off,
                              bool at_eol, uint8_t affinity)
{
    BrdDoc *doc = st->view.doc;
    if (!doc || !doc->file || !snapshot) return false;

    int row = 0;
    uint32_t col = 0;
    if (at_eol) {
        if (!brd_file_source_line_start(doc->file, line_off, &row))
            return false;
        if (row < 0) row = 0;
        if (row >= doc->line_count) row = doc->line_count - 1;
        col = brd_doc_line_len(doc, row);
    } else {
        if (!brd_file_source_point(doc->file, src_off, &row, &col, NULL))
            return false;
        if (row < 0) row = 0;
        if (row >= doc->line_count) row = doc->line_count - 1;
        uint32_t len = brd_doc_line_len(doc, row);
        if (col > len) col = len;
    }

    BrdView snap = *snapshot;
    snap.caret_row = row;
    snap.caret_col = (int32_t)col;
    snap.caret_cell = -1;
    snap.caret_voff = 0;
    snap.caret_affinity = es_persist_affinity(affinity);
    es_restore_view(st, vp, &snap);
    return true;
}

bool brd_edit_capture_persist(BrdEditState *st, const BrdSaveOpts *disk_opts,
                              BrdViewPersist *out)
{
    if (!st || !st->view.doc || !out) return false;
    BrdView *v = &st->view;

    brd_view_persist_init(out);
    out->flags = BRD_VIEW_HAS_CARET | BRD_VIEW_HAS_SCROLL;
    out->caret_row = v->caret_row;
    out->caret_col = v->caret_col;
    out->caret_cell = v->caret_cell;
    if (out->caret_cell < 0) {
        out->caret_cell = (int32_t)edit_cell_of_col(
            st, v->caret_row,
            v->caret_col < 0 ? 0u : (uint32_t)v->caret_col);
    }
    if (out->caret_cell >= 0) out->flags |= BRD_VIEW_HAS_CELL;
    out->caret_affinity = es_persist_affinity((uint8_t)v->caret_affinity);
    if (v->wrap && v->wrap_state) {
        /* the persist contract is logical rows: under wrap the runtime
         * value is a visual row, so store the top row's logical line. An
         * h offset there only exists below the width floor and means
         * cells inside a row: meaningless at another pane width. */
        out->h_scroll = 0;
        BrdWrapRow top;
        if (brd_wrap_visual_to_row(v->wrap_state, v->doc, v->v_scroll,
                                   &top))
            out->v_scroll = top.line;
        else
            out->v_scroll = v->caret_row;
    } else {
        out->h_scroll = v->h_scroll;
        out->v_scroll = v->v_scroll;
    }

    int row = v->caret_row;
    if (row < 0) row = 0;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    uint32_t col = v->caret_col < 0 ? 0 : (uint32_t)v->caret_col;
    uint32_t len = brd_doc_line_len(v->doc, row);
    if (col > len) col = len;
    out->src_at_eol = col == len;

    if (!disk_opts || !v->doc->file) return true;

    BrdSourceOffsets so;
    if (!brd_doc_source_offsets(v->doc, disk_opts, row, col, &so))
        return true;
    out->flags |= BRD_VIEW_HAS_SOURCE;
    out->src_off = (uint64_t)so.caret;
    out->src_line_off = (uint64_t)so.line;
    return true;
}

bool brd_edit_restore_persist(BrdEditState *st, const BrdViewPersist *p,
                              const BrdEditViewport *vp)
{
    if (!st || !p || !st->view.doc) return false;

    BrdView snap;
    memset(&snap, 0, sizeof snap);
    snap.doc = st->view.doc;
    snap.caret_row = p->caret_row;
    snap.caret_col = p->caret_col;
    snap.caret_cell = p->caret_cell;
    snap.caret_affinity = es_persist_affinity(p->caret_affinity);
    snap.h_scroll = p->h_scroll;
    snap.v_scroll = p->v_scroll;
    if (!(p->flags & BRD_VIEW_HAS_SOURCE) && p->src_at_eol) {
        int row = snap.caret_row;
        if (row < 0) row = 0;
        if (row >= st->view.doc->line_count)
            row = st->view.doc->line_count - 1;
        snap.caret_row = row;
        snap.caret_col = (int32_t)brd_doc_line_len(st->view.doc, row);
    }

    if (p->flags & BRD_VIEW_HAS_SOURCE) {
        if (es_restore_source(st, vp, &snap, (size_t)p->src_off,
                              (size_t)p->src_line_off,
                              p->src_at_eol != 0, p->caret_affinity)) {
            /* The source anchor wins over the byte caret, but a matching
             * restored position still carries the virtual/intra cell. */
            BrdView *cur = &st->view;
            if ((p->flags & BRD_VIEW_HAS_CELL) && p->caret_cell >= 0
                && !wrap_on(st) && cur->vspace
                && cur->caret_row == p->caret_row
                && cur->caret_col == p->caret_col) {
                brd_edit_set_caret_cell(st, cur->caret_row, p->caret_cell,
                                        -1, true);
                clamp_scroll(st, vp);
                if (st->focused) ensure_caret_visible(st, vp);
            }
            return true;
        }
    }
    if ((p->flags & BRD_VIEW_HAS_CELL) && p->caret_cell >= 0) {
        es_restore_view_at_cell(st, vp, &snap, p->caret_cell);
    } else {
        es_restore_view(st, vp, &snap);
    }
    return true;
}

/* ── view entry (T5.2a, port of win_edit_ctl.c) ─────────────────────── */

void brd_edit_restore_view(BrdEditState *st, const BrdView *snapshot,
                           const BrdEditViewport *vp)
{
    if (!st || !snapshot || !vp || !st->view.doc) return;
    es_restore_view(st, vp, snapshot);
}

void brd_edit_restore_view_at_cell(BrdEditState *st,
                                   const BrdView *snapshot,
                                   int32_t caret_cell,
                                   const BrdEditViewport *vp)
{
    if (!st || !snapshot || !vp || !st->view.doc) return;
    es_restore_view_at_cell(st, vp, snapshot, caret_cell);
}

int brd_edit_snap_col(BrdEditState *st, const BrdEditViewport *vp,
                      int row, uint32_t col)
{
    if (!st || !vp || !st->view.doc) return 0;
    return es_snap_col(st, vp, row, col);
}

bool brd_edit_copy_view_from(BrdEditState *dst, const BrdEditState *src,
                             const BrdEditViewport *vp)
{
    if (!dst || !src || !vp) return false;
    BrdDoc *doc = dst->view.doc;
    if (!doc || doc != src->view.doc) return false;

    BrdView *v = &dst->view;
    brd_view_assign(v, &src->view, true);
    if (v->sel_mode == BRD_SEL_BLOCK) {
        v->caret_voff = 0;          /* block corners are plain cells */
    } else if (v->caret_cell >= 0) {
        if (!v->vspace || wrap_on(dst)) {
            brd_edit_set_caret(dst, v->caret_row, v->caret_col, true);
        } else {
            int32_t cells = (int32_t)brd_grid_line_cells(v->doc,
                                                         v->caret_row);
            v->caret_voff = v->caret_cell > cells
                ? v->caret_cell - cells : 0;
        }
    }
    dst->anchor_row  = src->anchor_row;
    dst->anchor_col  = src->anchor_col;
    dst->banchor_row = src->banchor_row;
    dst->banchor_cell = src->banchor_cell;
    /* the reload anchor is pane state, not view state: split-copy must
     * carry it or the copied pane loses the sticky source position */
    dst->reload_valid      = src->reload_valid;
    dst->reload_off        = src->reload_off;
    dst->reload_line_off   = src->reload_line_off;
    dst->reload_at_eol     = src->reload_at_eol;
    dst->reload_affinity   = src->reload_affinity;
    dst->reload_doc_id     = src->reload_doc_id;
    dst->reload_version    = src->reload_version;
    dst->reload_row        = src->reload_row;
    dst->reload_col        = src->reload_col;
    es_wrap_anchor_clear(dst);
    goal_of_caret(dst);
    /* the copied view carries the source pane's bracket fields; rebuild
     * them for this pane's own cache */
    dst->brk_doc_id = 0;
    dst->brk_version = 0;
    bracket_refresh(dst);
    clamp_scroll(dst, vp);
    if (wrap_on(dst)) ensure_caret_visible(dst, vp);
    return true;
}

void brd_edit_swap_doc(BrdEditState *st, BrdDoc *doc,
                       const BrdEditViewport *vp)
{
    if (!st) return;
    BrdView *v = &st->view;
    es_wrap_anchor_clear(st);
    v->doc = doc;
    v->caret_affinity = BRD_WRAP_AFFINITY_START;
    if (!doc) {
        /* keep the display flag; the layout re-attaches on the next doc */
        v->wrap_state = NULL;
    } else if (v->wrap && vp && !es_wrap_ensure_layout(st, vp)) {
        v->wrap       = false;
        v->wrap_state = NULL;
    }
    v->h_scroll   = 0;
    v->v_scroll   = 0;
    v->caret_row  = 0;
    v->caret_col  = 0;
    v->caret_cell = -1;
    v->caret_voff = 0;
    if (doc) goal_of_caret(st);
    st->brk_doc_id  = 0;
    st->brk_version = 0;
    bracket_refresh(st);
    v->overwrite = false;
    brd_view_clear_selection(v);
    st->anchor_row   = 0;
    st->anchor_col   = 0;
    st->banchor_row  = 0;
    st->banchor_cell = 0;
    st->find_hit_valid = false;
    st->find_total_valid = false;
    brd_find_count_cache_clear(&st->find_count_cache);
    st->reload_valid   = false;
    if (vp) clamp_scroll(st, vp);
}

/* ── reload anchors (T5.2a, port of win_edit_ctl.c) ─────────────────── */

bool brd_edit_capture_reload(BrdEditState *st, const BrdSaveOpts *disk_opts,
                             BrdViewPersist *out, bool *out_sticky)
{
    if (out_sticky) *out_sticky = false;
    if (!st || !out || !st->view.doc) return false;
    if (!brd_edit_capture_persist(st, disk_opts, out)) return false;

    BrdView *v = &st->view;
    if (disk_opts && v->doc->file && st->reload_valid
        && v->doc->doc_id == st->reload_doc_id
        && v->doc->content_version == st->reload_version
        && v->caret_row == st->reload_row
        && v->caret_col == st->reload_col) {
        out->flags |= BRD_VIEW_HAS_SOURCE;
        out->src_off = st->reload_off;
        out->src_line_off = st->reload_line_off;
        out->src_at_eol = st->reload_at_eol ? 1 : 0;
        out->caret_affinity = st->reload_affinity == BRD_WRAP_AFFINITY_END
            ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
        if (out_sticky) *out_sticky = true;
        return true;
    }
    st->reload_valid = false;
    return true;
}

void brd_edit_restore_reload(BrdEditState *st, const BrdViewPersist *p,
                             const BrdEditViewport *vp)
{
    if (!st || !p || !vp || !st->view.doc) return;
    BrdDoc *doc = st->view.doc;

    if (p->flags & BRD_VIEW_HAS_SOURCE) {
        BrdView snap;
        memset(&snap, 0, sizeof snap);
        snap.doc = doc;
        snap.caret_row = p->caret_row;
        snap.caret_col = p->caret_col;
        snap.caret_cell = -1;
        snap.caret_affinity = es_persist_affinity(p->caret_affinity);
        snap.h_scroll = p->h_scroll;
        snap.v_scroll = p->v_scroll;
        if (es_restore_source(st, vp, &snap, (size_t)p->src_off,
                              (size_t)p->src_line_off,
                              p->src_at_eol != 0, p->caret_affinity)) {
            st->reload_valid      = true;
            st->reload_off        = p->src_off;
            st->reload_line_off   = p->src_line_off;
            st->reload_at_eol     = p->src_at_eol != 0;
            st->reload_affinity   = es_persist_affinity(p->caret_affinity);
            st->reload_doc_id     = doc->doc_id;
            st->reload_version    = doc->content_version;
            st->reload_row        = st->view.caret_row;
            st->reload_col        = st->view.caret_col;
            return;
        }
    }

    st->reload_valid = false;
    BrdViewPersist fallback = *p;
    fallback.flags &= ~BRD_VIEW_HAS_SOURCE;
    brd_edit_restore_persist(st, &fallback, vp);
}

void brd_edit_reload_anchor_clear(BrdEditState *st)
{
    if (st) st->reload_valid = false;
}
