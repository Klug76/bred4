#include "brd_edit_state_internal.h"

#include "brd_grid.h"
#include "brd_word.h"

#define ES_V_SCROLL_MARGIN_ROWS 3
#define ES_H_SCROLL_MARGIN_CELLS 4
#define ES_UNDO_SEAL_US (1500u * 1000u)   /* win UNDO_SEAL_MS */

/* ── small helpers ──────────────────────────────────────────────────── */

bool es_wrap_on(const BrdEditState *st)
{
    return st->view.wrap && st->view.wrap_state != NULL;
}

static int line_len_of(BrdEditState *st, int row)
{
    BrdView *v = &st->view;
    if (row < 0 || row >= v->doc->line_count) return 0;
    return (int)brd_doc_line_len(v->doc, row);
}

uint32_t es_edit_cell_of_col(const BrdEditState *st, int row, uint32_t col)
{
    const BrdView *v = &st->view;
    uint32_t cell = 0;
    if (es_wrap_on(st)
        && brd_wrap_byte_cell(v->wrap_state, v->doc, row, col, &cell))
        return cell;
    return brd_grid_cell_of_col(v->doc, row, col);
}

uint32_t es_wrap_caret_cell(const BrdEditState *st)
{
    const BrdView *v = &st->view;
    return v->sel_mode == BRD_SEL_BLOCK
        ? (v->caret_cell > 0 ? (uint32_t)v->caret_cell : 0u)
        : es_edit_cell_of_col(st, v->caret_row, (uint32_t)v->caret_col);
}

uint64_t es_wrap_caret_visual(const BrdEditState *st)
{
    const BrdView *v = &st->view;
    BrdWrapAffinity aff = v->caret_affinity == BRD_WRAP_AFFINITY_END
        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
    return brd_wrap_cell_to_visual(v->wrap_state, v->doc, v->caret_row,
                                   es_wrap_caret_cell(st), aff);
}

/* ── caret / goal ───────────────────────────────────────────────────── */


static void goal_of_caret_impl(BrdEditState *st)
{
    BrdView *v = &st->view;
    if (v->sel_mode == BRD_SEL_BLOCK) {
        st->goal_cell = v->caret_cell;
        return;
    }
    if (!v->doc) return;

    if (!es_wrap_on(st) && v->caret_cell >= 0) {
        st->goal_cell = v->caret_cell;
        return;
    }
    uint32_t cell = es_edit_cell_of_col(st, v->caret_row,
                                     (uint32_t)v->caret_col);
    if (es_wrap_on(st)) {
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

void es_goal_of_caret(BrdEditState *st)
{
    goal_of_caret_impl(st);
}

/* The wrap goal is a screen column of the row layout, and a width change
 * moves every row start: re-derive it on the first vertical move after
 * the change instead of measuring the caret line on every resize step. */
static void goal_sync_layout(BrdEditState *st)
{
    BrdView *v = &st->view;
    if (!es_wrap_on(st) || !v->wrap_state) return;
    if (st->goal_width == brd_wrap_width(v->wrap_state)) return;
    es_goal_of_caret(st);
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
    st->line_end_armed = false;
    st->line_start_armed = false;
    if (update_goal) es_goal_of_caret(st);
    es_bracket_refresh(st);
}

/* Position the caret by CELL, allowing positions past EOL: the byte
 * column stays clamped to the line, and caret_voff remembers how far
 * the cell sits beyond the line's own cells. A cell inside the text
 * resolves back to a byte column through es_col_of_cell (unless the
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
    bool keep_cell = v->vspace && !es_wrap_on(st);

    if (known && cell >= cells) {
        /* past EOL, proven by the exact count */
        if (!byte_known) byte_col = len;
    } else {
        /* inside the line, or the count is unknown: the byte column or
         * the goal window must resolve the cell */
        if (!byte_known) {
            byte_col = es_col_of_cell(st, row, cell);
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
    if (update_goal) es_goal_of_caret(st);
    es_bracket_refresh(st);
    return true;
}

/* ── scroll ─────────────────────────────────────────────────────────── */

static int32_t max_scroll_v(const BrdEditState *st,
                            const BrdEditViewport *vp)
{
    int64_t max_v;
    if (es_wrap_on(st)) {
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
    int32_t content = es_wrap_on(st)
        ? (int32_t)brd_wrap_width(v->wrap_state)
        : (int32_t)v->doc->max_cells;
    if (!es_wrap_on(st) && v->caret_cell >= 0
        && (v->vspace || v->sel_mode == BRD_SEL_BLOCK)
        && content < v->caret_cell + 1)
        content = v->caret_cell + 1;
    int32_t max_h = content - vp->cells;
    if (max_h > 0) max_h += ES_H_SCROLL_MARGIN_CELLS;
    return max_h < 0 ? 0 : max_h;
}

void es_clamp_scroll(BrdEditState *st, const BrdEditViewport *vp)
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

void es_scroll_to_rows(BrdEditState *st, int32_t val,
                           const BrdEditViewport *vp)
{
    if (val < 0) val = 0;
    if (val > max_scroll_v(st, vp)) val = max_scroll_v(st, vp);
    if (st->view.v_scroll == val) return;
    st->view.v_scroll = val;
    if (st->wrap_anchor) es_wrap_anchor_reseat(st);
    es_wrap_measure_viewport(st, vp);
}

void es_scroll_to_cells(BrdEditState *st, int32_t val,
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
    if (es_wrap_on(st)) {
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(v->wrap_state, v->doc, vrow, &wr))
            return false;
        *cell = (int32_t)es_wrap_caret_cell(st) - (int32_t)wr.start_cell;
        return true;
    }
    *cell = (v->sel_mode == BRD_SEL_BLOCK
             || (v->vspace && v->caret_cell >= 0))
        ? v->caret_cell
        : (int32_t)brd_grid_cell_of_col(v->doc, v->caret_row,
                                        (uint32_t)v->caret_col);
    return true;
}

void es_ensure_caret_visible(BrdEditState *st,
                                 const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (!v->doc) return;
    int64_t vr = es_wrap_on(st) ? (int64_t)es_wrap_caret_visual(st)
                             : (int64_t)v->caret_row;

    if (vr < v->v_scroll)
        es_scroll_to_rows(st, (int32_t)vr, vp);
    else if (vr >= (int64_t)v->v_scroll + vp->rows)
        es_scroll_to_rows(st, (int32_t)(vr - vp->rows + 1), vp);

    int32_t cell;
    if (!caret_scroll_cell(st, vr, &cell)) return;
    if (cell < v->h_scroll)
        es_scroll_to_cells(st, cell, vp);
    else if (cell >= v->h_scroll + vp->cells - 1)
        /* settle one column short of the last one: the rightmost column
         * borders the EOL-marker pad, where the caret bar clips off */
        es_scroll_to_cells(st, cell - vp->cells + 2, vp);
}

void brd_edit_reveal_caret(BrdEditState *st, const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc) return;
    es_clamp_scroll(st, vp);
    es_ensure_caret_visible(st, vp);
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
    es_clamp_scroll(st, vp);
}

void brd_edit_scroll_to_rows(BrdEditState *st, int32_t rows,
                             const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc) return;
    es_scroll_to_rows(st, rows, vp);
}

void brd_edit_scroll_to_cells(BrdEditState *st, int32_t cells,
                              const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc) return;
    es_scroll_to_cells(st, cells, vp);
}

void brd_edit_set_scroll(BrdEditState *st, int32_t rows, int32_t cells,
                         const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc) return;
    es_scroll_to_rows(st, rows, vp);
    es_scroll_to_cells(st, cells, vp);
    es_clamp_scroll(st, vp);
}

void brd_edit_ensure_caret_visible(BrdEditState *st,
                                   const BrdEditViewport *vp)
{
    if (!st || !vp) return;
    es_ensure_caret_visible(st, vp);
}

bool brd_edit_caret_in_viewport(const BrdEditState *st,
                                const BrdEditViewport *vp)
{
    if (!st || !vp) return false;
    const BrdView *v = &st->view;
    if (!v->doc) return false;
    int64_t vr = es_wrap_on(st) ? (int64_t)es_wrap_caret_visual(st)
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
    es_ensure_caret_visible(st, vp);
    seal_arm(st, now_us);
    if (st->env.on_caret) st->env.on_caret(st->env.ud);
}

void brd_edit_finish_caret(BrdEditState *st, const BrdEditViewport *vp,
                           uint64_t now_us)
{
    es_clamp_scroll(st, vp);
    caret_changed(st, vp, now_us);
}

/* Any edit drops a BLOCK selection to its caret (§10); block ops — T1.3. */
void es_drop_block(BrdEditState *st)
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
    es_drop_block(st);
    brd_view_clear_selection(v);
    v->caret_affinity = BRD_WRAP_AFFINITY_START;
    brd_edit_set_caret(st, row, 0, true);
    st->anchor_row   = v->caret_row;
    st->anchor_col   = v->caret_col;
    st->banchor_row  = v->caret_row;
    st->banchor_cell = 0;
    brd_edit_finish_caret(st, vp, now_us);
}

/* ── movement ───────────────────────────────────────────────────────── */

/* Word run boundaries need the line's bytes fresh off the doc. */
void es_word_move(BrdEditState *st, int dir, int *row, int *col)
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
    int64_t vr = (int64_t)es_wrap_caret_visual(st);
    BrdWrapRow wr;
    if (!brd_wrap_visual_to_row(v->wrap_state, v->doc, vr, &wr)) {
        *col = (int)es_col_step_portable(st, *row, (uint32_t)*col, dir);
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

    *col = (int)es_col_step_portable(st, *row, (uint32_t)*col, dir);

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
    if (!es_wrap_on(st)) return false;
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
    int c = es_col_of_cell(st, wr.line, cell);
    *row = wr.line;
    *col = c >= 0 ? c : (int)wr.end_byte;
    return true;
}

static int32_t caret_cell_now(BrdEditState *st, int row, int col)
{
    BrdView *v = &st->view;
    if (v->caret_cell >= 0) return v->caret_cell;
    return (int32_t)es_edit_cell_of_col(st, row, (uint32_t)col);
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
    bool end_stage = false, home_stage = false;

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
        es_drop_block(st);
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
        es_drop_block(st);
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
    if (extend && v->sel_mode == BRD_SEL_BLOCK) es_drop_block(st);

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
        if (!es_wrap_on(st) && v->vspace) {
            int32_t cell = caret_cell_now(st, row, col);
            if (cell > 0) {
                vcell = cell - 1;
            } else if (row > 0) {
                row--;
                col = line_len_of(st, row);
                vcell = (int32_t)brd_grid_line_cells(doc, row);
            }
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        } else if (es_wrap_on(st) && col > 0) {
            wrap_step_horiz(st, &row, &col, -1);
        } else if (col > 0) {
            col = (int)es_col_step_portable(st, row, (uint32_t)col, -1);
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        } else if (row > 0) {
            row--; col = line_len_of(st, row);
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        }
        moved = true;
        break;
    case BRD_EDIT_MOVE_CHAR_RIGHT: {
        int len = line_len_of(st, row);
        if (!es_wrap_on(st) && v->vspace) {
            vcell = caret_cell_now(st, row, col) + 1;
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        } else if (col < len && es_wrap_on(st)) {
            wrap_step_horiz(st, &row, &col, +1);
        } else if (col < len) {
            col = (int)es_col_step_portable(st, row, (uint32_t)col, +1);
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
        es_word_move(st, -1, &row, &col);
        moved = true;
        break;
    case BRD_EDIT_MOVE_WORD_RIGHT:
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        es_word_move(st, +1, &row, &col);
        moved = true;
        break;
    case BRD_EDIT_MOVE_LINE_UP:
        vertical = true;
        if (es_wrap_on(st)) {
            int64_t cur = (int64_t)es_wrap_caret_visual(st);
            wrap_move_to_visual(st, cur - 1, &row, &col, &bound_jump);
        } else if (row > 0) {
            row--;
            int c = es_col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != 0) {
            if (!es_wrap_on(st) && v->vspace && v->caret_cell >= 0)
                vcell = caret_cell_now(st, row, col);
            else
                col = 0;
            bound_jump = true;
        }
        moved = true;
        break;
    case BRD_EDIT_MOVE_LINE_DOWN:
        vertical = true;
        if (es_wrap_on(st)) {
            int64_t cur = (int64_t)es_wrap_caret_visual(st);
            wrap_move_to_visual(st, cur + 1, &row, &col, &bound_jump);
        } else if (row < doc->line_count - 1) {
            int c;
            row++;
            c = es_col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != line_len_of(st, row)) {
            if (!es_wrap_on(st) && v->vspace && v->caret_cell >= 0)
                vcell = caret_cell_now(st, row, col);
            else
                col = line_len_of(st, row);
            bound_jump = true;
        }
        moved = true;
        break;
    case BRD_EDIT_MOVE_PAGE_UP:
        vertical = true;
        if (es_wrap_on(st)) {
            int64_t cur = (int64_t)es_wrap_caret_visual(st);
            wrap_move_to_visual(st, cur - vp->rows, &row, &col,
                                &bound_jump);
        } else if (row > 0) {
            int c;
            row -= vp->rows;
            if (row < 0) row = 0;
            c = es_col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != 0) {
            if (!es_wrap_on(st) && v->vspace && v->caret_cell >= 0)
                vcell = caret_cell_now(st, row, col);
            else
                col = 0;
            bound_jump = true;
        }
        moved = true;
        break;
    case BRD_EDIT_MOVE_PAGE_DOWN:
        vertical = true;
        if (es_wrap_on(st)) {
            int64_t cur = (int64_t)es_wrap_caret_visual(st);
            wrap_move_to_visual(st, cur + vp->rows, &row, &col,
                                &bound_jump);
        } else if (row < doc->line_count - 1) {
            int c;
            row += vp->rows;
            if (row > doc->line_count - 1) row = doc->line_count - 1;
            c = es_col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != line_len_of(st, row)) {
            if (!es_wrap_on(st) && v->vspace && v->caret_cell >= 0)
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
        if (es_wrap_on(st)) {
            int64_t target = cmd == BRD_EDIT_MOVE_SCREEN_TOP
                ? (int64_t)v->v_scroll
                : (int64_t)v->v_scroll + vp->rows - 1;
            wrap_move_to_visual(st, target, &row, &col, &bound_jump);
        } else {
            row = cmd == BRD_EDIT_MOVE_SCREEN_TOP
                ? v->v_scroll
                : v->v_scroll + vp->rows - 1;
            if (row >= doc->line_count) row = doc->line_count - 1;
            int c = es_col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        }
        moved = true;
        break;
    }
    case BRD_EDIT_MOVE_LINE_START:
        if (es_wrap_on(st)) {
            /* the row is the one the caret is displayed on: with END
             * affinity at a break that is the row above, so Home goes to
             * that row's start rather than to the next row's */
            int64_t vr = (int64_t)es_wrap_caret_visual(st);
            BrdWrapRow wr;
            if (brd_wrap_visual_to_row(v->wrap_state, v->doc, vr, &wr)) {
                int c = es_col_of_cell(st, wr.line, (int32_t)wr.start_cell);
                if (c < 0) c = (int)wr.start_byte;
                if (st->line_start_armed || c == 0) {
                    /* second Home (or the visual start is the real one):
                     * the real line start */
                    row = wr.line;
                    col = 0;
                    home_stage = false;
                } else {
                    row = wr.line;
                    col = c;
                    home_stage = true;
                }
            }
        } else {
            col = 0;
        }
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        moved = true;
        break;
    case BRD_EDIT_MOVE_LINE_END:
        if (es_wrap_on(st)) {
            int64_t vr = (int64_t)es_wrap_caret_visual(st);
            BrdWrapRow wr;
            if (brd_wrap_visual_to_row(v->wrap_state, v->doc, vr, &wr)) {
                int c = es_col_of_cell(st, wr.line, (int32_t)wr.end_cell);
                if (c < 0) c = (int)wr.end_byte;
                int len = line_len_of(st, wr.line);
                if (st->line_end_armed || c >= len) {
                    /* second End (or the visual end is the real one):
                     * the real line end */
                    row = wr.line;
                    col = len;
                    end_stage = false;
                } else {
                    row = wr.line;
                    col = c;
                    end_stage = true;
                }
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
    if (vertical && !bound_jump && !es_wrap_on(st) && v->vspace)
        vcell = st->goal_cell < 0 ? 0 : st->goal_cell;

    if (vcell >= 0) {
        /* a cell the stale line refuses drops the exact cell but keeps
         * the arm's resolved column */
        if (!brd_edit_set_caret_cell(st, row, vcell, -1, !vertical))
            brd_edit_set_caret(st, row, col, !vertical);
    } else {
        brd_edit_set_caret(st, row, col, !vertical);
    }
    st->line_end_armed = cmd == BRD_EDIT_MOVE_LINE_END && end_stage;
    st->line_start_armed = cmd == BRD_EDIT_MOVE_LINE_START && home_stage;
    if (extend)
        brd_view_set_stream(v, st->anchor_row, st->anchor_col,
                            row, v->caret_col);
    brd_edit_finish_caret(st, vp, now_us);
    return true;
}

