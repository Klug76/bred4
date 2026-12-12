#include "brd_edit_state_internal.h"

#include "brd_grid.h"

#define ES_SCAN_STEP_ROWS 64              /* win SCAN_STEP_ROWS */
#define ES_WRAP_SCAN_CLUSTER_CAP 8192     /* win WRAP_SCAN_CLUSTER_CAP */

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

bool es_wrap_ensure_layout(BrdEditState *st,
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
void es_wrap_measure_viewport(BrdEditState *st,
                                     const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (!es_wrap_on(st) || !v->doc) return;
    for (int32_t k = 0; k < vp->rows; k++) {
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(v->wrap_state, v->doc,
                                    (int64_t)v->v_scroll + k, &wr))
            break;
    }
}

void es_wrap_anchor_clear(BrdEditState *st)
{
    st->wrap_anchor = false;
}

/* Pin whatever the viewport shows now: the anchor follows viewport moves
 * made while the layout is still converging. */
void es_wrap_anchor_reseat(BrdEditState *st)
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
int es_col_of_cell(BrdEditState *st, int row, int32_t cell)
{
    BrdView *v = &st->view;
    uint32_t col = UINT32_MAX;
    if (!(es_wrap_on(st) && cell > 0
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
uint32_t es_col_step_portable(BrdEditState *st, int row, uint32_t col,
                                  int dir)
{
    BrdView *v = &st->view;
    if (!es_wrap_on(st))
        return brd_doc_col_step(v->doc, row, col, dir);

    /* resolve the row the caret is DISPLAYED on: at a break with END
     * affinity that is the row above (the wrap point is its end) */
    uint32_t cell = es_edit_cell_of_col(st, row, col);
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

/* ── wrap management: public entry points ───────────────────────────── */

bool brd_edit_set_wrap(BrdEditState *st, bool on, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (!v->doc) return false;
    if (on == es_wrap_on(st)) return true;
    /* an off-screen caret must not pull the viewport back */
    bool caret_visible = brd_edit_caret_in_viewport(st, vp);
    es_wrap_anchor_clear(st);

    if (on) {
        if (!es_wrap_ensure_layout(st, vp)) return false;
        /* a STREAM selection is logical (byte columns), so it survives the
         * toggle; BLOCK is unavailable under wrap and has to go */
        if (v->sel_mode == BRD_SEL_BLOCK) es_drop_block(st);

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
         * it from estimates into real counts; es_scroll_to_rows reseats the
         * anchor when the reveal below moves the viewport. */
        st->wrap_anchor      = true;
        st->wrap_anchor_line = top;
        st->wrap_anchor_row  = 0;
        st->wrap_anchor_vrow = v->v_scroll;
        /* h_scroll survives as a screen offset; es_clamp_scroll below puts it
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
    es_clamp_scroll(st, vp);
    if (caret_visible) es_ensure_caret_visible(st, vp);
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
    if (!es_wrap_on(st) || !v->doc) return 0;

    BrdWrap *w = v->wrap_state;
    uint32_t width = es_wrap_width(st, vp);
    bool tab_changed = brd_wrap_tab_size(w) != v->doc->tab_size;
    bool shape_before = st->wrap_doc_id != v->doc->doc_id
        || brd_wrap_line_count(w) != v->doc->line_count
        || (!tab_changed
            && brd_wrap_content_version(w) != v->doc->content_version);

    /* "Was the caret visible" describes the layout the user saw, so it
     * must be read before a tab/shape reset turns every line into an
     * estimate. A layout from another document (or a shifted line
     * count) cannot answer it. */
    bool caret_visible = false;
    if (st->focused && st->wrap_doc_id == v->doc->doc_id
        && brd_wrap_line_count(w) == v->doc->line_count) {
        int64_t vr = (int64_t)es_wrap_caret_visual(st);
        caret_visible = vr >= v->v_scroll
                     && vr < (int64_t)v->v_scroll + vp->rows;
    }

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
    if (caret_visible) flags |= BRD_EDIT_WRAP_SYNC_CARET_VISIBLE;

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
            es_clamp_scroll(st, vp);   /* the pass published exact max_cells */
    }
    if (!es_wrap_on(st) || st->wrap_scan_idle) return any;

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
    es_clamp_scroll(st, vp);
    if (st->wrap_scan_idle) es_wrap_anchor_clear(st);
    return any;
}

bool brd_edit_wrap_scan_pending(const BrdEditState *st)
{
    return st && es_wrap_on(st) && !st->wrap_scan_idle;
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
    if (!es_wrap_on(st) || !ei || !v->doc) return;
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
            uint32_t edit_cell = es_edit_cell_of_col(st, ei->row, edit_byte);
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
    uint32_t edit_cell = es_edit_cell_of_col(st, ei->row, edit_byte);
    brd_wrap_line_edited(w, doc, ei->row, edit_cell, edit_byte,
                         old_len, new_len);
}

/* Apply the edit's row delta, then reconcile the layout with the actual
 * line count: a group note describes one range (say, the selection part
 * of a paste), while the group may also insert or remove rows. Fixing the
 * difference at the edit point keeps every other line's breaks. */
void es_wrap_note_edit(BrdEditState *st, const BrdEditInfo *ei)
{
    for (const BrdEditInfo *e = ei; e; e = e->next)
        es_wrap_note_edit_one(st, e);
    if (es_wrap_on(st) && st->view.wrap_state && st->view.doc) {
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
    if (es_wrap_on(st) && st->wrap_anchor) es_wrap_anchor_reseat(st);
}

void brd_edit_wrap_note(BrdEditState *st, const BrdEditInfo *ei)
{
    if (!st || !ei || !st->view.doc) return;
    es_wrap_note_edit(st, ei);
}

