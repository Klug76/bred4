#include "win_edit_internal.h"
#include "core/brd_word.h"

/* Caret movement: arrows, Home/End, page jumps and block motion. */

int line_len_of(EditState *st, int row)
{
    BrdView *v = &st->core.view;
    if (row < 0 || row >= v->doc->line_count) return 0;
    return (int)brd_doc_line_len(v->doc, row);
}

/* Exact caret cell; vspace keeps intra-cluster cells in the view. */
static int32_t caret_cell_now(EditState *st, int row, int col)
{
    BrdView *v = &st->core.view;
    if (v->caret_cell >= 0) return v->caret_cell;
    return (int32_t)edit_cell_of_col(st, row, (uint32_t)col);
}

/* Word run boundaries need the line's bytes fresh off the doc. */
void word_move(EditState *st, int dir, int *row, int *col)
{
    BrdView *v = &st->core.view;
    BrdLineBytes lb = brd_doc_line_bytes(v->doc, *row);
    int len = (int)lb.len;
    if (dir < 0) {
        if (*col == 0 && *row > 0) {
            (*row)--;
            *col = line_len_of(st, *row);
            return;
        }
        *col = *col > 0 ? (int)brd_word_prev(lb.ptr, lb.len, (uint32_t)*col) : 0;
        (void)len;
    } else {
        if (*col >= len && *row < v->doc->line_count - 1) {
            (*row)++;
            *col = 0;
            return;
        }
        *col = (int)brd_word_next(lb.ptr, lb.len, (uint32_t)*col);
    }
}

void exec_block_move(EditState *st, WinEditCmd cmd, bool extend);

/* One horizontal step in wrap mode. A wrap break is one arrow position
 * seen from two sides: the END of the upper row and the START of the
 * lower one. A step onto the break lands on the side it came from; the
 * next step of the same direction crosses to the other side without
 * moving the logical position. Both directions therefore retrace each
 * other exactly, and the row end reached by End or a click is a position
 * arrows can stop at (a Left from a row's start used to jump one cluster
 * past the row end, so End→Right→Left lost a position). */
static void wrap_step_horiz(EditState *st, int *row, int *col, int dir)
{
    BrdView *v = &st->core.view;
    int64_t vr = (int64_t)wrap_caret_visual(st);
    BrdWrapRow wr;
    if (!brd_wrap_visual_to_row(v->wrap_state, v->doc, vr, &wr)) {
        *col = st->vt->col_step(st->renderer, v, *row, *col, dir);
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

    *col = st->vt->col_step(st->renderer, v, *row, *col, dir);

    /* the step stays inside the row above; landing on its end is a break
     * seen from the left */
    v->caret_affinity = (dir > 0 && wr.end_byte > wr.start_byte
                         && (uint32_t)*col == wr.end_byte)
                        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
}

/* Move the caret to visual row `target` of the wrapped layout. The goal
 * is a screen column, so the caret keeps its offset across continuation
 * rows and clamps to the row ends; the affinity follows the clamp. */
static bool wrap_move_to_visual(EditState *st, int64_t target,
                                int *row, int *col, bool *bound_jump)
{
    BrdView *v = &st->core.view;
    if (!wrap_on(st)) return false;
    goal_sync_layout(st);
    int64_t total = (int64_t)brd_wrap_total_rows(v->wrap_state);
    if (total <= 0) return false;
    if (target < 0)       { target = 0;         *bound_jump = true; }
    if (target >= total) { target = total - 1; *bound_jump = true; }

    BrdWrapRow wr;
    if (!brd_wrap_visual_to_row(v->wrap_state, v->doc, target, &wr))
        return false;

    int32_t cell = (int32_t)wr.start_cell + st->core.goal_cell;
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

static int32_t first_nonspace_cell(BrdDoc *doc, int row)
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

void exec_move(EditState *st, WinEditCmd cmd, bool extend)
{
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    switch (cmd) {
    case BRED4CMD_BLOCK_CHAR_LEFT:
    case BRED4CMD_BLOCK_CHAR_RIGHT:
    case BRED4CMD_BLOCK_LINE_UP:
    case BRED4CMD_BLOCK_LINE_DOWN:
        exec_block_move(st, cmd, extend);
        return;
    default:
        break;
    }

    /* End/Home with a BLOCK collapse it into the aligned caret axis: the
     * shared cell follows the active row, short rows stay virtual. */
    if (!extend && v->sel_mode == BRD_SEL_BLOCK
        && (cmd == BRED4CMD_LINE_START || cmd == BRED4CMD_LINE_END)) {
        int32_t target;
        if (cmd == BRED4CMD_LINE_END) {
            target = (int32_t)brd_grid_line_cells(doc, v->caret_row);
        } else {
            target = first_nonspace_cell(doc, v->caret_row);
            if (v->caret_cell == target) target = 0;
        }
        if (win_block_collapse_to_cell(st, target)) return;
    }

    /* plain navigation with an active selection: collapse to an edge
     * first (VS Code/Notepad convention); for LEFT/RIGHT the collapse
     * is the whole move; any edit resets BLOCK → STREAM (§10) */
    bool collapse_only = false;
    if (!extend && v->sel_mode == BRD_SEL_BLOCK) {
        drop_block(st);
    } else if (!extend && v->has_selection
               && v->sel_mode == BRD_SEL_STREAM) {
        bool to_start =
            cmd == BRED4CMD_CHAR_LEFT || cmd == BRED4CMD_WORD_LEFT
         || cmd == BRED4CMD_LINE_UP || cmd == BRED4CMD_PAGE_UP
         || cmd == BRED4CMD_SCREEN_TOP
         || cmd == BRED4CMD_LINE_START || cmd == BRED4CMD_DOC_START;
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        set_caret(st, to_start ? v->sel_row0 : v->sel_row1,
                  to_start ? v->sel_col0 : v->sel_col1, true);
        brd_view_clear_selection(v);
        collapse_only = cmd == BRED4CMD_CHAR_LEFT
                     || cmd == BRED4CMD_CHAR_RIGHT;
    }

    if (collapse_only) {
        finish_caret(st);
        return;
    }

    /* A block corner is a CELL position that may sit past EOL; the stale
     * STREAM anchor kept from before the block is not valid either. A
     * shift-extend starts a fresh stream span at the current caret. */
    if (extend && v->sel_mode == BRD_SEL_BLOCK) drop_block(st);

    if (extend && !v->has_selection) {
        st->core.anchor_row = v->caret_row;
        st->core.anchor_col = v->caret_col;
    }

    int row = v->caret_row, col = v->caret_col;
    int32_t vcell = -1;
    bool vertical = false, bound_jump = false;
    bool moved = false;

    switch (cmd) {
    case BRED4CMD_CHAR_LEFT:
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
            col = st->vt->col_step(st->renderer, v, row, col, -1);
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        } else if (row > 0) {
            row--; col = line_len_of(st, row);
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        }
        moved = true;
        break;
    case BRED4CMD_CHAR_RIGHT: {
        int len = line_len_of(st, row);
        if (!wrap_on(st) && v->vspace) {
            vcell = caret_cell_now(st, row, col) + 1;
            v->caret_affinity = BRD_WRAP_AFFINITY_START;
        } else if (col < len && wrap_on(st)) {
            wrap_step_horiz(st, &row, &col, +1);
        } else if (col < len) {
            col = st->vt->col_step(st->renderer, v, row, col, +1);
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
    case BRED4CMD_WORD_LEFT:
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        word_move(st, -1, &row, &col);
        moved = true;
        break;
    case BRED4CMD_WORD_RIGHT:
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        word_move(st, +1, &row, &col);
        moved = true;
        break;
    case BRED4CMD_LINE_UP:
        vertical = true;
        if (wrap_on(st)) {
            int64_t cur = (int64_t)wrap_caret_visual(st);
            wrap_move_to_visual(st, cur - 1, &row, &col, &bound_jump);
        } else if (row > 0) {
            row--;
            int c = col_of_cell(st, row, st->core.goal_cell);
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
    case BRED4CMD_LINE_DOWN:
        vertical = true;
        if (wrap_on(st)) {
            int64_t cur = (int64_t)wrap_caret_visual(st);
            wrap_move_to_visual(st, cur + 1, &row, &col, &bound_jump);
        } else if (row < doc->line_count - 1) {
            int c;
            row++;
            c = col_of_cell(st, row, st->core.goal_cell);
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
    case BRED4CMD_PAGE_UP:
        vertical = true;
        if (wrap_on(st)) {
            int64_t cur = (int64_t)wrap_caret_visual(st);
            wrap_move_to_visual(st, cur - visible_rows(st), &row, &col,
                                &bound_jump);
        } else if (row > 0) {
            int c;
            row -= visible_rows(st);
            if (row < 0) row = 0;
            c = col_of_cell(st, row, st->core.goal_cell);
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
    case BRED4CMD_PAGE_DOWN:
        vertical = true;
        if (wrap_on(st)) {
            int64_t cur = (int64_t)wrap_caret_visual(st);
            wrap_move_to_visual(st, cur + visible_rows(st), &row, &col,
                                &bound_jump);
        } else if (row < doc->line_count - 1) {
            int c;
            row += visible_rows(st);
            if (row > doc->line_count - 1) row = doc->line_count - 1;
            c = col_of_cell(st, row, st->core.goal_cell);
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
    case BRED4CMD_SCREEN_TOP:
    case BRED4CMD_SCREEN_BOTTOM: {
        vertical = true;
        if (wrap_on(st)) {
            int64_t target = cmd == BRED4CMD_SCREEN_TOP
                ? (int64_t)v->v_scroll
                : (int64_t)v->v_scroll + visible_rows(st) - 1;
            wrap_move_to_visual(st, target, &row, &col, &bound_jump);
        } else {
            row = cmd == BRED4CMD_SCREEN_TOP
                ? v->v_scroll
                : v->v_scroll + visible_rows(st) - 1;
            if (row >= doc->line_count) row = doc->line_count - 1;
            int c = col_of_cell(st, row, st->core.goal_cell);
            if (c >= 0) col = c;
        }
        moved = true;
        break;
    }
    case BRED4CMD_LINE_START:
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
    case BRED4CMD_LINE_END:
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
    case BRED4CMD_DOC_START:
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        row = 0;
        col = 0;
        moved = true;
        break;
    case BRED4CMD_DOC_END:
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        row = doc->line_count - 1;
        col = line_len_of(st, row);
        moved = true;
        break;
    default:
        return;
    }

    if (!moved) return;

    /* A vertical move keeps the exact goal cell (inside a tab/wide cluster
     * or past EOL): the caret does not collapse to a cluster boundary. */
    if (vertical && !bound_jump && !wrap_on(st) && v->vspace)
        vcell = st->core.goal_cell < 0 ? 0 : st->core.goal_cell;

    if (vcell >= 0)
        set_caret_cell(st, row, vcell, -1, !vertical);
    else
        set_caret(st, row, col, !vertical);
    if (extend)
        brd_view_set_stream(v, st->core.anchor_row, st->core.anchor_col,
                            row, v->caret_col);
    finish_caret(st);
}

/* ── block commands (Shift+Alt+arrows, Alt+drag) ───────────────────── */

void exec_block_move(EditState *st, WinEditCmd cmd, bool extend)
{
    BrdView *v = &st->core.view;
    (void)extend;
    if (!v->doc) return;
    if (wrap_on(st)) return;   /* block selection is unavailable under wrap */

    int row = v->caret_row;
    int32_t cell = v->caret_cell >= 0
        ? v->caret_cell
        : (int32_t)brd_grid_cell_of_col(v->doc, row, (uint32_t)v->caret_col);

    if (v->sel_mode != BRD_SEL_BLOCK) {
        st->core.banchor_row  = row;
        st->core.banchor_cell = cell;
        v->sel_mode      = BRD_SEL_BLOCK;
        v->has_selection = false;
    }

    switch (cmd) {
    case BRED4CMD_BLOCK_CHAR_LEFT:  cell--; break;
    case BRED4CMD_BLOCK_CHAR_RIGHT: cell++; break;
    case BRED4CMD_BLOCK_LINE_UP:    row--; break;
    case BRED4CMD_BLOCK_LINE_DOWN:  row++; break;
    default: return;
    }

    if (row < 0) row = 0;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    if (cell < 0) cell = 0;
    brd_view_set_block(v, st->core.banchor_row, st->core.banchor_cell, row, cell);
    block_set_active(st, row, cell);
    finish_caret(st);
}

/* ── command execution ─────────────────────────────────────────────── */

