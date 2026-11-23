#include "win_edit_internal.h"
#include "core/brd_bracket.h"
#include "core/lex/brd_lex.h"

/* ── bracket pairs (T7/T7.1) ───────────────────────────────────────── */

static bool bracket_lex_kind(void *ctx, int32_t row, uint32_t col,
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

void bracket_refresh(EditState *st)
{
    BrdView *v = &st->core.view;
    if (!st->core.brackets_enabled || !v->doc) {
        v->brk_kind = 0;
        return;
    }
    if (!st->core.focused) {
        /* A pair belongs to the focused pane; the key is rebuilt when
         * focus returns so a search that moved the caret still counts. */
        v->brk_kind = 0;
        st->core.brk_row = -1;
        return;
    }
    uint32_t lex_gen = brd_lex_gen(v->doc);
    if (st->core.brk_doc_id == v->doc->doc_id
        && st->core.brk_version == v->doc->content_version
        && st->core.brk_lex_gen == lex_gen
        && st->core.brk_row == v->caret_row
        && st->core.brk_col == v->caret_col)
        return;
    v->brk_kind = 0;
    st->core.brk_doc_id  = v->doc->doc_id;
    st->core.brk_version = v->doc->content_version;
    st->core.brk_row     = v->caret_row;
    st->core.brk_col     = v->caret_col;

    BrdBracketLex lex = { bracket_lex_kind, v->doc };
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
    st->core.brk_lex_gen = brd_lex_gen(v->doc);
}

/* ── profiling probes (BRED4_PROFILE) ──────────────────────────────── */

bool prof_probe_begin(LARGE_INTEGER *t0)
{
    if (!win_log_prof()) return false;
    QueryPerformanceCounter(t0);
    return true;
}

void prof_probe_add(bool on, LARGE_INTEGER t0, double *ms, unsigned *n)
{
    if (!on) return;
    *ms += win_log_prof_ms(t0);
    (*n)++;
}

bool prof_begin(EditState *st)
{
    if (!win_log_prof()) return false;
    if (st->prof.depth++ > 0) return true;
    QueryPerformanceCounter(&st->prof.t0);
    st->prof.caret_cell_ms = 0.0;
    st->prof.goal_ms       = 0.0;
    st->prof.col_ms        = 0.0;
    st->prof.visual_ms     = 0.0;
    st->prof.reveal_ms     = 0.0;
    st->prof.measure_ms    = 0.0;
    st->prof.caret_cell_n  = 0;
    st->prof.goal_n        = 0;
    st->prof.col_n         = 0;
    st->prof.visual_n      = 0;
    st->prof.reveal_n      = 0;
    st->prof.measure_n     = 0;
    brd_grid_debug_walk_stats(&st->prof.grid0);
    brd_wrap_debug_walk_stats(&st->prof.wrap0);
    return true;
}

void prof_end(EditState *st, const char *what, double min_ms)
{
    if (!win_log_prof() || st->prof.depth <= 0) return;
    if (--st->prof.depth > 0) return;
    double total = win_log_prof_ms(st->prof.t0);
    if (total < min_ms) return;

    BrdGridWalkStats g;
    BrdWrapWalkStats w;
    brd_grid_debug_walk_stats(&g);
    brd_wrap_debug_walk_stats(&w);
    win_log(WIN_LOG_INFO,
            "prof: %s %.1f ms [cell %.1f x%u, goal %.1f x%u, col %.1f x%u,"
            " visual %.1f x%u, reveal %.1f x%u, measure %.1f x%u]"
            " walks: cellofcol %llu cl (%llu cold), rebuild %llu cl"
            " (%llu from0), linecells %llu cl, snap %llu cl / %llu calls;"
            " wrap %llu cl / %llu walks / %llu measures",
            what, total,
            st->prof.caret_cell_ms, st->prof.caret_cell_n,
            st->prof.goal_ms, st->prof.goal_n,
            st->prof.col_ms, st->prof.col_n,
            st->prof.visual_ms, st->prof.visual_n,
            st->prof.reveal_ms, st->prof.reveal_n,
            st->prof.measure_ms, st->prof.measure_n,
            (unsigned long long)(g.cell_of_col_clusters
                                 - st->prof.grid0.cell_of_col_clusters),
            (unsigned long long)(g.cell_of_col_clusters_cold
                                 - st->prof.grid0.cell_of_col_clusters_cold),
            (unsigned long long)(g.rebuild_clusters
                                 - st->prof.grid0.rebuild_clusters),
            (unsigned long long)(g.rebuild_clusters_from_zero
                                 - st->prof.grid0.rebuild_clusters_from_zero),
            (unsigned long long)(g.line_cells_clusters
                                 - st->prof.grid0.line_cells_clusters),
            (unsigned long long)(g.snap_clusters
                                 - st->prof.grid0.snap_clusters),
            (unsigned long long)(g.snap_calls - st->prof.grid0.snap_calls),
            (unsigned long long)(w.walk_clusters
                                 - st->prof.wrap0.walk_clusters),
            (unsigned long long)(w.walks - st->prof.wrap0.walks),
            (unsigned long long)(w.ensure_line_measures
                                 - st->prof.wrap0.ensure_line_measures));
}

/* ── geometry / scroll ─────────────────────────────────────────────── */

void get_geo(EditState *st, float *cw, float *lh,
                    float *pl, float *pt, float *pr)
{
    st->vt->get_geometry(st->renderer, st->core.view.doc, cw, lh, pl, pt, pr);
}

float text_area_x(EditState *st, float x)
{
    float cw, lh, pl, pt, pr;
    RECT rc;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);
    GetClientRect(st->self, &rc);
    if (x < pl) x = pl;
    if (x > (float)rc.right - pr) x = (float)rc.right - pr;
    return x;
}

int32_t visible_rows(EditState *st)
{
    float cw, lh, pl, pt, pr;
    RECT rc;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);
    GetClientRect(st->self, &rc);
    int32_t vp = lh > 0.0f ? (int32_t)(((float)rc.bottom - pt) / lh) : 1;
    return vp < 1 ? 1 : vp;
}

int32_t visible_cells(EditState *st)
{
    float cw, lh, pl, pt, pr;
    RECT rc;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);
    GetClientRect(st->self, &rc);
    float area = (float)rc.right - pl - pr;
    int32_t vp = area > 0.0f && cw > 0.0f ? (int32_t)(area / cw) + 1 : 1;
    return vp < 1 ? 1 : vp;
}

/* ── word wrap ──────────────────────────────────────────────────────── */

bool wrap_on(EditState *st)
{
    return st->core.view.wrap && st->core.view.wrap_state != NULL;
}

/* Full cells that fit in the text area, floored at the wrap minimum: a
 * wrapped row is never narrower than WRAP_MIN_WIDTH_CELLS. */
static uint32_t wrap_width_cells(EditState *st)
{
    float cw, lh, pl, pt, pr;
    RECT rc;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);
    GetClientRect(st->self, &rc);
    float area = (float)rc.right - pl - pr;
    if (area <= 0.0f || cw <= 0.0f) return WRAP_MIN_WIDTH_CELLS;
    int32_t w = (int32_t)(area / cw);
    return w < WRAP_MIN_WIDTH_CELLS ? WRAP_MIN_WIDTH_CELLS : (uint32_t)w;
}

bool wrap_ensure_layout(EditState *st)
{
    BrdView *v = &st->core.view;
    if (!v->doc) return false;
    BrdWrap *layout = brd_edit_wrap(&st->core);
    if (!layout) return false;
    if (st->core.wrap_doc_id != v->doc->doc_id
        || brd_wrap_line_count(layout) != v->doc->line_count
        || brd_wrap_content_version(layout) != v->doc->content_version) {
        if (!brd_wrap_reset(layout, v->doc->line_count)) return false;
        brd_wrap_note_version(layout, v->doc->content_version);
        st->core.wrap_doc_id    = v->doc->doc_id;
        st->core.wrap_scan_idle = false;
    }
    if (brd_wrap_tab_size(layout) != v->doc->tab_size) {
        if (!brd_wrap_set_tab_size(layout, v->doc->line_count,
                                   v->doc->tab_size))
            return false;
        brd_wrap_note_version(layout, v->doc->content_version);
        st->core.wrap_scan_idle = false;
    }
    uint32_t w = wrap_width_cells(st);
    if (brd_wrap_width(layout) != w) {
        if (!brd_wrap_set_width(layout, v->doc->line_count, w))
            return false;
        brd_wrap_note_version(layout, v->doc->content_version);
        st->core.wrap_scan_idle = false;
    }
    v->wrap       = true;
    v->wrap_state = layout;
    return true;
}

/* Measure the rows the viewport covers. The paint would measure them
 * anyway, but the reflow reveal and the first frame must see exact rows:
 * otherwise the rows between the anchor and the caret keep growing as
 * the scan refines them and the caret drifts out of the view. */
static void wrap_measure_viewport_impl(EditState *st)
{
    BrdView *v = &st->core.view;
    if (!wrap_on(st) || !v->doc) return;
    int32_t vis = visible_rows(st);
    for (int32_t k = 0; k < vis; k++) {
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(v->wrap_state, v->doc,
                                    (int64_t)v->v_scroll + k, &wr))
            break;
    }
}

void wrap_measure_viewport(EditState *st)
{
    LARGE_INTEGER t0;
    bool prof = prof_probe_begin(&t0);
    wrap_measure_viewport_impl(st);
    if (!prof) return;
    double ms = win_log_prof_ms(t0);
    st->prof.measure_ms += ms;
    st->prof.measure_n++;
    if (st->prof.depth == 0 && ms >= 5.0)
        win_log(WIN_LOG_INFO, "prof: wrap viewport %.1f ms", ms);
}

/* Pane width or document shape changed: re-measure when wrap is on.
 * A width change invalidates every break, so v_scroll -- a visual row
 * index -- would keep its number but change its content. The top row is
 * captured before the commit and remapped at the new width; it stays
 * pinned until the scan has made the rows above it exact. */
uint32_t wrap_sync_layout(EditState *st)
{
    BrdView *v = &st->core.view;
    if (!wrap_on(st) || !v->doc) return 0;

    BrdWrap *w = v->wrap_state;
    uint32_t width = wrap_width_cells(st);
    bool tab_changed = brd_wrap_tab_size(w) != v->doc->tab_size;
    bool shape_before = st->core.wrap_doc_id != v->doc->doc_id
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
        st->core.wrap_scan_idle = false;
        wrap_anchor_clear(st);
    }

    bool shape_changed = false;
    if (st->core.wrap_doc_id != v->doc->doc_id
        || brd_wrap_line_count(w) != v->doc->line_count
        || brd_wrap_content_version(w) != v->doc->content_version) {
        if (brd_wrap_reset(w, v->doc->line_count)) {
            brd_wrap_note_version(w, v->doc->content_version);
            st->core.wrap_doc_id    = v->doc->doc_id;
            st->core.wrap_scan_idle = false;
            shape_changed = true;
        }
    }
    if (shape_changed) wrap_anchor_clear(st);

    if (brd_wrap_width(w) == width && !tab_changed) return 0;

    uint32_t flags = 0;
    if (st->core.focused) {
        int64_t vr = (int64_t)wrap_caret_visual(st);
        if (vr >= v->v_scroll
            && vr < (int64_t)v->v_scroll + visible_rows(st))
            flags |= WRAP_SYNC_CARET_VISIBLE;
    }

    if (!brd_wrap_set_width(w, v->doc->line_count, width))
        return 0;
    brd_wrap_note_version(v->wrap_state, v->doc->content_version);
    st->core.wrap_scan_idle = false;
    flags |= WRAP_SYNC_WIDTH_CHANGED;

    if (have_top) {
        uint32_t row = brd_wrap_row_of_cell(v->wrap_state, v->doc, top.line,
                                            top.start_cell,
                                            BRD_WRAP_AFFINITY_START);
        int64_t vr = (int64_t)brd_wrap_line_first_row(v->wrap_state, top.line)
                   + row;
        if (vr > INT32_MAX) vr = INT32_MAX;
        v->v_scroll = (int32_t)vr;
        st->core.wrap_anchor      = true;
        st->core.wrap_anchor_line = top.line;
        st->core.wrap_anchor_row  = row;
        st->core.wrap_anchor_vrow = (int32_t)vr;
    }
    wrap_measure_viewport(st);
    return flags;
}

/* Byte column -> cell coordinate: the wrap layout resolves it inside the
 * target visual row, so a megabyte-deep column costs one row walk instead
 * of a prefix scan; no wrap / estimate / single-row lines keep the grid
 * path. */
uint32_t edit_cell_of_col(EditState *st, int row, uint32_t col)
{
    BrdView *v = &st->core.view;
    uint32_t cell = 0;
    if (wrap_on(st)
        && brd_wrap_byte_cell(v->wrap_state, v->doc, row, col, &cell))
        return cell;
    return brd_grid_cell_of_col(v->doc, row, col);
}

/* The platform already knows positions the doc core would otherwise walk
 * to: let it record the boundary so a tab edit does not rescan the line.
 * Only cluster boundaries are passed here (caret/selection columns). */
void note_cell_at(EditState *st, int row, uint32_t col)
{
    BrdView *v = &st->core.view;
    if (!wrap_on(st) || !v->doc) return;
    if (row < 0 || row >= v->doc->line_count) return;
    /* never measure a line just to record a seed; the caret line is
     * already exact, and offscreen selection ends are not worth it */
    if (!brd_wrap_line_exact(v->wrap_state, row)) return;
    uint32_t sb, sc;
    if (brd_wrap_snap_byte(v->wrap_state, v->doc, row, col, &sb, &sc))
        brd_deriv_note_cell(v->doc, row, sb, sc);
}

void note_caret_cell(EditState *st)
{
    note_cell_at(st, st->core.view.caret_row, (uint32_t)st->core.view.caret_col);
}

uint32_t win_edit_cell_of_col(HWND edit, int row, uint32_t col)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->core.view.doc) return 0;
    return edit_cell_of_col(st, row, col);
}

void win_edit_visible_band(HWND edit, BrdDoc **out_doc, int *out_first,
                           int *out_last)
{
    if (out_doc) *out_doc = NULL;
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->core.view.doc) return;

    int first = st->core.view.v_scroll;
    int last = first + visible_rows(st) - 1;
    if (st->core.view.wrap && st->core.view.wrap_state) {
        BrdWrapRow wr;
        if (brd_wrap_visual_to_row(st->core.view.wrap_state, st->core.view.doc,
                                   first, &wr))
            first = wr.line;
        if (brd_wrap_visual_to_row(st->core.view.wrap_state, st->core.view.doc,
                                   last, &wr))
            last = wr.line;
    }
    if (last >= st->core.view.doc->line_count)
        last = st->core.view.doc->line_count - 1;
    if (out_doc) *out_doc = st->core.view.doc;
    if (out_first) *out_first = first;
    if (out_last) *out_last = last;
}

uint32_t wrap_caret_cell(EditState *st)
{
    LARGE_INTEGER t0;
    bool prof = prof_probe_begin(&t0);
    BrdView *v = &st->core.view;
    uint32_t cell = v->sel_mode == BRD_SEL_BLOCK
        ? (v->caret_cell > 0 ? (uint32_t)v->caret_cell : 0u)
        : edit_cell_of_col(st, v->caret_row, (uint32_t)v->caret_col);
    prof_probe_add(prof, t0, &st->prof.caret_cell_ms,
                   &st->prof.caret_cell_n);
    return cell;
}

uint64_t wrap_caret_visual(EditState *st)
{
    BrdView *v = &st->core.view;
    BrdWrapAffinity aff = v->caret_affinity == BRD_WRAP_AFFINITY_END
        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
    LARGE_INTEGER t0;
    bool prof = prof_probe_begin(&t0);
    uint64_t vr = brd_wrap_cell_to_visual(v->wrap_state, v->doc,
                                          v->caret_row,
                                          wrap_caret_cell(st), aff);
    prof_probe_add(prof, t0, &st->prof.visual_ms, &st->prof.visual_n);
    return vr;
}

void wrap_anchor_clear(EditState *st)
{
    st->core.wrap_anchor = false;
}

/* Pin whatever the viewport shows now: the anchor follows viewport moves
 * made while the layout is still converging. */
void wrap_anchor_reseat(EditState *st)
{
    BrdView *v = &st->core.view;
    BrdWrapRow wr;
    if (!v->doc || !v->wrap_state
        || !brd_wrap_visual_to_row(v->wrap_state, v->doc, v->v_scroll, &wr)) {
        wrap_anchor_clear(st);
        return;
    }
    st->core.wrap_anchor      = true;
    st->core.wrap_anchor_line = wr.line;
    st->core.wrap_anchor_row  = wr.row;
    st->core.wrap_anchor_vrow = v->v_scroll;
}

/* Rows above the anchor are estimates until the scan reaches them, so
 * line_first_row undercounts: move v_scroll by the same amount to keep
 * the viewport content in place. */
void wrap_anchor_apply(EditState *st)
{
    BrdView *v = &st->core.view;
    if (!st->core.wrap_anchor) return;
    if (!v->doc || !v->wrap_state
        || st->core.wrap_anchor_line < 0
        || st->core.wrap_anchor_line >= v->doc->line_count) {
        wrap_anchor_clear(st);
        return;
    }
    if (v->v_scroll != st->core.wrap_anchor_vrow) {
        wrap_anchor_reseat(st);
        return;
    }
    int64_t vr = (int64_t)brd_wrap_line_first_row(v->wrap_state,
                                                 st->core.wrap_anchor_line)
               + st->core.wrap_anchor_row;
    if (vr > INT32_MAX) vr = INT32_MAX;
    v->v_scroll = (int32_t)vr;
    st->core.wrap_anchor_vrow = (int32_t)vr;
}

/* Scroll margins ("past end" room) only appear once scrolling is
 * already possible — a fitting document stays non-scrollable. */
static int32_t max_scroll_v(EditState *st)
{
    int64_t max_v;
    if (wrap_on(st)) {
        max_v = (int64_t)brd_wrap_total_rows(st->core.view.wrap_state)
              - visible_rows(st);
    } else {
        max_v = (int64_t)st->core.view.doc->line_count - visible_rows(st);
    }
    if (max_v > 0) max_v += V_SCROLL_MARGIN_ROWS;
    /* the anchor names a row in a layout whose rows above are estimates:
     * their undercounted total would clamp the pinned content away */
    if (st->core.wrap_anchor && max_v < (int64_t)st->core.view.v_scroll)
        max_v = st->core.view.v_scroll;
    if (max_v > INT32_MAX) max_v = INT32_MAX;
    return max_v < 0 ? 0 : (int32_t)max_v;
}

/* Content width in cells: the wrapped row width under wrap (which is at
 * least WRAP_MIN_WIDTH_CELLS, so the range is positive only while the
 * pane is narrower than the floor), the widest line otherwise. */
int32_t max_scroll_h(EditState *st)
{
    int32_t content = wrap_on(st)
        ? (int32_t)brd_wrap_width(st->core.view.wrap_state)
        : (int32_t)st->core.view.doc->max_cells;
    if (!wrap_on(st) && st->core.view.vspace && st->core.view.caret_cell >= 0
        && content < st->core.view.caret_cell + 1)
        content = st->core.view.caret_cell + 1;
    int32_t max_h = content - visible_cells(st);
    if (max_h > 0) max_h += H_SCROLL_MARGIN_CELLS;
    return max_h < 0 ? 0 : max_h;
}

void clamp_scroll(EditState *st)
{
    BrdView *v = &st->core.view;
    if (!v->doc || !st->renderer) return;
    if (v->h_scroll < 0) v->h_scroll = 0;
    if (v->h_scroll > max_scroll_h(st)) v->h_scroll = max_scroll_h(st);
    if (v->v_scroll < 0) v->v_scroll = 0;
    if (v->v_scroll > max_scroll_v(st)) v->v_scroll = max_scroll_v(st);
}

void update_scrollbar(EditState *st)
{
    if (!st->core.view.doc) return;
    if (st->preview) {
        ShowScrollBar(st->self, SB_BOTH, FALSE);
        return;
    }
    SCROLLINFO si;
    int32_t cells = visible_cells(st), rows = visible_rows(st);
    int32_t max_h = max_scroll_h(st), max_v = max_scroll_v(st);

    si.cbSize = sizeof(si);
    si.fMask  = SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL;
    si.nMin   = 0;
    if (wrap_on(st) && max_h == 0) {
        /* the wrapped rows fit the pane: no horizontal scrolling at all */
        si.nMax   = 0;
        si.nPage  = 1;
        si.nPos   = 0;
    } else {
        si.nMax   = max_h + cells - 1;
        si.nPage  = (UINT)cells;
        si.nPos   = st->core.view.h_scroll;
    }
    si.nTrackPos = 0;
    SetScrollInfo(st->self, SB_HORZ, &si, TRUE);

    si.nMax   = max_v + rows - 1;
    si.nPage  = (UINT)rows;
    si.nPos   = st->core.view.v_scroll;
    SetScrollInfo(st->self, SB_VERT, &si, TRUE);
}

static void scroll_changed(EditState *st)
{
    update_scrollbar(st);
    InvalidateRect(st->self, NULL, FALSE);
}

void scroll_to_rows(EditState *st, int32_t v)
{
    if (v < 0) v = 0;
    if (v > max_scroll_v(st)) v = max_scroll_v(st);
    if (st->core.view.v_scroll == v) return;
    st->core.view.v_scroll = v;
    if (st->core.wrap_anchor) wrap_anchor_reseat(st);
    wrap_measure_viewport(st);
    scroll_changed(st);
}

void scroll_to_cells(EditState *st, int32_t h)
{
    if (h < 0) h = 0;
    if (h > max_scroll_h(st)) h = max_scroll_h(st);
    if (st->core.view.h_scroll == h) return;
    st->core.view.h_scroll = h;
    scroll_changed(st);
}

/* ── caret / goal ──────────────────────────────────────────────────── */

/* Visual cell -> byte column of the goal on row `row`; -1 on conversion
 * failure keeps the caller's column in place. */
int col_of_cell(EditState *st, int row, int32_t cell)
{
    LARGE_INTEGER t0;
    bool prof = prof_probe_begin(&t0);
    uint32_t col = UINT32_MAX;
    if (!(wrap_on(st) && cell > 0
          && brd_wrap_cell_col(st->core.view.wrap_state, st->core.view.doc, row,
                               (uint32_t)cell, &col)))
        col = brd_grid_col_of_cell(st->core.view.doc, row, cell);
    prof_probe_add(prof, t0, &st->prof.col_ms, &st->prof.col_n);
    return col == UINT32_MAX ? -1 : (int)col;
}

float cell_of_client_x(EditState *st, float client_x)
{
    float cw, lh, pl, pt, pr;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);
    client_x = text_area_x(st, client_x);
    return (client_x - pl) / cw + (float)st->core.view.h_scroll;
}

static void goal_of_caret_impl(EditState *st)
{
    BrdView *v = &st->core.view;
    if (v->sel_mode == BRD_SEL_BLOCK) {
        st->core.goal_cell = v->caret_cell;
        return;
    }
    if (!v->doc) return;

    if (!wrap_on(st) && v->caret_cell >= 0) {
        st->core.goal_cell = v->caret_cell;
        return;
    }
    uint32_t cell = edit_cell_of_col(st, v->caret_row,
                                     (uint32_t)v->caret_col);
    if (wrap_on(st)) {
        /* wrap: the sticky goal is a screen column (offset from the
         * visual row start), so Up/Down keep it across continuation rows */
        BrdWrapAffinity aff = v->caret_affinity == BRD_WRAP_AFFINITY_END
            ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
        uint32_t rrow = brd_wrap_row_of_cell(v->wrap_state, v->doc,
                                             v->caret_row, cell, aff);
        uint64_t vrow = brd_wrap_line_first_row(v->wrap_state, v->caret_row)
                      + rrow;
        BrdWrapRow wr;
        if (brd_wrap_visual_to_row(v->wrap_state, v->doc, (int64_t)vrow,
                                   &wr)) {
            st->core.goal_cell = (int32_t)cell - (int32_t)wr.start_cell;
            st->core.goal_width = brd_wrap_width(v->wrap_state);
            return;
        }
    }
    st->core.goal_cell = (int32_t)cell;
}

void goal_of_caret(EditState *st)
{
    LARGE_INTEGER t0;
    bool prof = prof_probe_begin(&t0);
    goal_of_caret_impl(st);
    prof_probe_add(prof, t0, &st->prof.goal_ms, &st->prof.goal_n);
}

/* The wrap goal is a screen column of the row layout, and a width change
 * moves every row start. Re-derive it on the first vertical move after
 * the change instead of measuring the caret line on every resize step;
 * the same width means the same breaks, so a resize back keeps it. */
void goal_sync_layout(EditState *st)
{
    BrdView *v = &st->core.view;
    if (!wrap_on(st) || !v->wrap_state) return;
    if (st->core.goal_width == brd_wrap_width(v->wrap_state)) return;
    goal_of_caret(st);
}

uint32_t caret_line_len(EditState *st)
{
    BrdView *v = &st->core.view;
    if (!v->doc || v->caret_row < 0 || v->caret_row >= v->doc->line_count)
        return 0;
    return brd_doc_line_len(v->doc, v->caret_row);
}

void set_caret(EditState *st, int row, int col, bool update_goal)
{
    BrdView *v = &st->core.view;
    if (!v->doc) return;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    if (row < 0) row = 0;
    int len = (int)brd_doc_line_len(v->doc, row);
    if (col < 0) col = 0;
    if (col > len) col = len;
    /* An edit that leaves a joining codepoint (Extend/ZWJ/RI) right after
     * the caret merges it into the preceding cluster: the byte position is
     * no longer a cluster boundary. Move past the merged cluster. */
    if (col > 0 && col < len)
        col = (int)brd_doc_join_col(v->doc, row, (uint32_t)col);
    v->caret_row  = row;
    v->caret_col  = col;
    v->caret_cell = -1;
    v->caret_voff = 0;
    if (update_goal) goal_of_caret(st);
    bracket_refresh(st);
}

/* Position the caret by CELL, allowing positions past EOL: the byte column
 * stays clamped to the line, and caret_voff remembers how far the cell sits
 * beyond the line's own cells. A cell inside the text resolves back to a
 * byte column through col_of_cell (unless the caller supplies one). */
void set_caret_cell(EditState *st, int row, int32_t cell, int byte_col,
                    bool update_goal)
{
    BrdView *v = &st->core.view;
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
            set_caret(st, row, col < 0 ? len : col, update_goal);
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

bool caret_is_virtual(EditState *st)
{
    BrdView *v = &st->core.view;
    return !wrap_on(st) && v->vspace && v->doc
        && v->sel_mode != BRD_SEL_BLOCK && v->caret_cell >= 0
        && v->caret_voff > 0;
}

/* Caret column in scroll coordinates: a screen cell inside the wrapped
 * row (only meaningful below the wrap width floor), a grid cell otherwise.
 * False when the wrapped row is not resolvable yet. */
static bool caret_scroll_cell(EditState *st, int64_t vrow, int32_t *cell)
{
    BrdView *v = &st->core.view;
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

static void ensure_caret_visible_impl(EditState *st)
{
    BrdView *v = &st->core.view;
    if (!v->doc || !st->renderer) return;
    int32_t rows = visible_rows(st);
    int32_t cells = visible_cells(st);
    int64_t vr = wrap_on(st) ? (int64_t)wrap_caret_visual(st)
                             : (int64_t)v->caret_row;

    if (vr < v->v_scroll)
        scroll_to_rows(st, (int32_t)vr);
    else if (vr >= (int64_t)v->v_scroll + rows)
        scroll_to_rows(st, (int32_t)(vr - rows + 1));

    int32_t cell;
    if (!caret_scroll_cell(st, vr, &cell)) return;
    if (cell < v->h_scroll)
        scroll_to_cells(st, cell);
    else if (cell >= v->h_scroll + cells - 1)
        /* settle one column short of the last one: the rightmost column
         * borders the EOL-marker pad, where the caret bar clips off */
        scroll_to_cells(st, cell - cells + 2);
}

/* Whether the caret lies inside the viewport with the current metrics.
 * Zoom samples this before changing them: an off-screen caret must not
 * pull the viewport back. */
bool caret_in_viewport(EditState *st)
{
    BrdView *v = &st->core.view;
    if (!v->doc || !st->renderer) return false;
    int64_t vr = wrap_on(st) ? (int64_t)wrap_caret_visual(st)
                             : (int64_t)v->caret_row;
    if (vr < v->v_scroll || vr >= (int64_t)v->v_scroll + visible_rows(st))
        return false;
    int32_t cell;
    if (!caret_scroll_cell(st, vr, &cell))
        return true;
    return cell >= v->h_scroll
        && cell < v->h_scroll + visible_cells(st) - 1;
}

void ensure_caret_visible(EditState *st)
{
    LARGE_INTEGER t0;
    bool prof = prof_probe_begin(&t0);
    ensure_caret_visible_impl(st);
    prof_probe_add(prof, t0, &st->prof.reveal_ms, &st->prof.reveal_n);
}

/* Find reveal: the caret sits on the far edge of the search direction, so
 * the caret-only reveal above can leave the match itself outside the
 * viewport (a long line scrolled right: caret at the right edge, the word
 * left of h_scroll). Show the whole match when it fits; otherwise keep
 * the caret visible and about MATCH_PEEK_CELLS cells of the match next to
 * it. Called after finish_caret, so the caret is already on screen and
 * this pass only adjusts the scroll. */
#define MATCH_PEEK_CELLS 8

/* Cells of the pane's current single-line match. Reveal and the occlusion
 * query must agree on the span, so both start here. */
static bool match_cells(EditState *st, int32_t *out_s, int32_t *out_e,
                        bool *out_caret_at_end)
{
    BrdView *v = &st->core.view;
    if (!v->doc || v->sel_mode != BRD_SEL_STREAM) return false;
    if (!v->has_selection || v->sel_row0 != v->sel_row1) return false;
    *out_s = (int32_t)edit_cell_of_col(st, v->sel_row0, (uint32_t)v->sel_col0);
    *out_e = (int32_t)edit_cell_of_col(st, v->sel_row1, (uint32_t)v->sel_col1);
    *out_caret_at_end = v->caret_row == v->sel_row1
                     && v->caret_col == v->sel_col1;
    return true;
}

static void match_visible_cells(EditState *st, int32_t S, int32_t E,
                                bool caret_at_end)
{
    BrdView *v = &st->core.view;
    int32_t cells = visible_cells(st);
    if (cells < 3) return;
    int32_t room = cells - 2;                 /* last cell is the EOL pad */
    int32_t peek = MATCH_PEEK_CELLS < room ? MATCH_PEEK_CELLS : room;
    int32_t h = v->h_scroll;
    int32_t len = E - S;

    if (len <= room) {
        if (S >= h && E <= h + room) return;
        if (S < h) h = S;
        if (E > h + room) h = E - cells + 2;
    } else if (caret_at_end) {
        if (E > h + room) h = E - cells + 2;
        if (E - peek < h) h = E - peek;
    } else {
        if (S < h) h = S;
        if (S + peek > h + room) h = S + peek - cells + 2;
        if (h > S) h = S;
    }
    scroll_to_cells(st, h);
}

void ensure_match_visible(EditState *st)
{
    BrdView *v = &st->core.view;
    int32_t S, E;
    bool caret_at_end;
    if (!match_cells(st, &S, &E, &caret_at_end)) return;

    if (!wrap_on(st)) {
        match_visible_cells(st, S, E, caret_at_end);
        return;
    }

    int32_t cells = visible_cells(st);
    int32_t room = cells - 2;
    if (cells < 3) return;
    int32_t peek = MATCH_PEEK_CELLS < room ? MATCH_PEEK_CELLS : room;

    BrdWrap *w = v->wrap_state;
    int32_t last = E > S ? E - 1 : E;
    uint64_t vS = brd_wrap_cell_to_visual(w, v->doc, v->sel_row0,
                                         (uint32_t)S,
                                         BRD_WRAP_AFFINITY_START);
    uint64_t vE = brd_wrap_cell_to_visual(w, v->doc, v->sel_row1,
                                         (uint32_t)last,
                                         BRD_WRAP_AFFINITY_START);

    if (vS == vE) {
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(w, v->doc, (int64_t)vS, &wr)) return;
        int32_t base = (int32_t)wr.start_cell;
        match_visible_cells(st, S - base, E - base, caret_at_end);
        return;
    }

    /* the match crosses a soft break: show both rows when they fit */
    int32_t rows = visible_rows(st);
    if ((int64_t)vE - (int64_t)vS + 1 <= rows) {
        int32_t lo = (int32_t)(vE - (uint64_t)rows + 1);
        if (lo < 0) lo = 0;
        int32_t vtop = v->v_scroll;
        if (vtop > (int32_t)vS) vtop = (int32_t)vS;
        if (vtop < lo) vtop = lo;
        scroll_to_rows(st, vtop);
    }

    /* horizontal follow-up in the caret's own visual row */
    int64_t caret_vrow = caret_at_end ? (int64_t)vE : (int64_t)vS;
    BrdWrapRow wr;
    if (!brd_wrap_visual_to_row(w, v->doc, caret_vrow, &wr)) return;
    int32_t base = (int32_t)wr.start_cell;
    int32_t cs = (caret_at_end ? E : S) - base;
    int32_t h = v->h_scroll;
    if (caret_at_end) {
        if (cs - peek < h) h = cs - peek;
    } else {
        if (cs + peek > h + room) h = cs + peek - cells + 2;
    }
    scroll_to_cells(st, h);
}

/* Client-pixel box of the pane's current single-line match. A match that
 * wraps over several visual rows is expanded to the full width of the
 * intermediate rows: that is where its text is, and the caller only needs
 * a conservative overlap test. */
bool win_edit_match_rect(HWND hwnd, RECT *out)
{
    EditState *st = (EditState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!st || !out) return false;
    int32_t a, b;
    bool caret_at_end;
    if (!match_cells(st, &a, &b, &caret_at_end)) return false;
    (void)caret_at_end;

    /* a backward search puts the anchor at the match end: the box covers
     * the span between the two selection edges, not the anchor/caret */
    int32_t S = a < b ? a : b;
    int32_t E = a < b ? b : a;

    float cw, lh, pl, pt, pr;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);
    if (cw <= 0.0f || lh <= 0.0f) return false;

    BrdView *v = &st->core.view;
    RECT rc;
    GetClientRect(st->self, &rc);

    float x0, x1, y0, y1;
    if (!wrap_on(st)) {
        x0 = pl + (float)(S - v->h_scroll) * cw;
        x1 = pl + (float)(E - v->h_scroll) * cw;
        y0 = pt + (float)(v->sel_row0 - v->v_scroll) * lh;
        y1 = y0 + lh;
    } else {
        int32_t last = E > S ? E - 1 : E;
        uint64_t vS = brd_wrap_cell_to_visual(v->wrap_state, v->doc,
                                             v->sel_row0, (uint32_t)S,
                                             BRD_WRAP_AFFINITY_START);
        uint64_t vE = brd_wrap_cell_to_visual(v->wrap_state, v->doc,
                                             v->sel_row1, (uint32_t)last,
                                             BRD_WRAP_AFFINITY_START);
        BrdWrapRow ws, we;
        if (!brd_wrap_visual_to_row(v->wrap_state, v->doc, (int64_t)vS, &ws)
            || !brd_wrap_visual_to_row(v->wrap_state, v->doc, (int64_t)vE,
                                       &we))
            return false;
        x0 = pl + (float)(S - (int32_t)ws.start_cell - v->h_scroll) * cw;
        x1 = pl + (float)(E - (int32_t)we.start_cell - v->h_scroll) * cw;
        if (vS != vE) {
            float right = (float)rc.right - pr;
            if (x0 > pl) x0 = pl;
            if (x1 < right) x1 = right;
        }
        y0 = pt + (float)((int64_t)vS - v->v_scroll) * lh;
        y1 = pt + (float)((int64_t)vE - v->v_scroll + 1) * lh;
    }

    out->left   = (LONG)(x0 + 0.5f);
    out->top    = (LONG)(y0 + 0.5f);
    out->right  = (LONG)(x1 + 0.5f);
    out->bottom = (LONG)(y1 + 0.5f);
    if (out->right <= out->left) out->right = out->left + 1;
    if (out->bottom <= out->top) out->bottom = out->top + 1;
    return true;
}

void restart_blink(EditState *st)
{
    KillTimer(st->self, TIMER_BLINK);
    /* edits and find actions run in an unfocused pane too (the focus is
     * in the find widget): a caret must never blink on a pane that does
     * not have the focus */
    if (!st->core.focused) {
        if (st->core.view.caret_visible) {
            st->core.view.caret_visible = false;
            InvalidateRect(st->self, NULL, FALSE);
        }
        return;
    }
    st->core.view.caret_visible = true;
    UINT ms = GetCaretBlinkTime();
    if (!ms || ms == (UINT)-1) return;   /* accessibility: solid caret */
    SetTimer(st->self, TIMER_BLINK, ms, NULL);
}

void log_focus(const char *what, HWND other)
{
    WCHAR cls[64];
    cls[0] = 0;
    if (other) GetClassNameW(other, cls, 64);
    win_log(WIN_LOG_DEBUG, "focus: %s, other=%p (%ls)",
            what, (void *)other, other ? cls : L"");
}

static void restart_seal_timer(EditState *st)
{
    KillTimer(st->self, TIMER_UNDO_SEAL);
    SetTimer(st->self, TIMER_UNDO_SEAL, UNDO_SEAL_MS, NULL);
}

void caret_changed(EditState *st)
{
    restart_blink(st);
    restart_seal_timer(st);
    ensure_caret_visible(st);
    InvalidateRect(st->self, NULL, FALSE);
    SendMessageW(GetParent(st->self), BRED4WM_CARET,
                 (WPARAM)st->self, 0);
}

/* Tail shared by every caret-affecting action. */
void finish_caret(EditState *st)
{
    clamp_scroll(st);
    update_scrollbar(st);
    caret_changed(st);
}

/* ── selection helpers ─────────────────────────────────────────────── */

/* Any edit drops a BLOCK selection to its caret (§10); block ops are M7. */
void drop_block(EditState *st)
{
    BrdView *v = &st->core.view;
    if (v->sel_mode != BRD_SEL_BLOCK) return;
    brd_view_clear_selection(v);
    v->caret_cell = -1;
    v->caret_voff = 0;
}

/* Active corner (row, cell) → byte offset for edits/status. */
void block_set_active(EditState *st, int row, int32_t cell)
{
    BrdView *v = &st->core.view;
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

typedef struct {
    bool    has_sel;
    bool    is_block;
    int32_t sel_r0, sel_c0, sel_r1, sel_c1;  /* stream span, bytes  */
    int32_t blk_r0, blk_c0, blk_r1, blk_c1;  /* block rect, cells   */
    int32_t caret_row, caret_col, caret_cell;
    uint8_t caret_affinity;
} WinSelSnap;

_Static_assert(sizeof(WinSelSnap) <= BRD_SEL_SNAP_BYTES,
               "WinSelSnap must fit the opaque core payload");

static BrdOpSelSnap snap_encode(const WinSelSnap *w)
{
    BrdOpSelSnap s;
    memset(&s, 0, sizeof s);
    memcpy(s.data, w, sizeof *w);
    return s;
}

static WinSelSnap snap_decode(const BrdOpSelSnap *s)
{
    WinSelSnap w;
    memset(&w, 0, sizeof w);
    if (s) memcpy(&w, s->data, sizeof w);
    return w;
}

bool win_sel_snap_has_sel(const BrdOpSelSnap *s)
{
    return s && snap_decode(s).has_sel;
}

/* Snapshot of the pane's selection+caret for the undo record; taken
 * BEFORE any clear/delete along the edit path. */
BrdOpSelSnap sel_snap_of(const EditState *st)
{
    const BrdView *v = &st->core.view;
    WinSelSnap s = {0};
    s.has_sel  = v->has_selection;
    s.is_block = (v->sel_mode == BRD_SEL_BLOCK);
    s.sel_r0 = v->sel_row0;  s.sel_c0 = v->sel_col0;
    s.sel_r1 = v->sel_row1;  s.sel_c1 = v->sel_col1;
    s.blk_r0 = v->blk_r0;    s.blk_c0 = v->blk_c0;
    s.blk_r1 = v->blk_r1;    s.blk_c1 = v->blk_c1;
    s.caret_row  = v->caret_row;
    s.caret_col  = v->caret_col;
    s.caret_cell = v->caret_cell;
    s.caret_affinity = v->caret_affinity;
    return snap_encode(&s);
}

/* Put a recorded selection snapshot back on the pane. The platform
 * anchor becomes the corner opposite the caret so a following
 * shift-move extends from the right end. */
void restore_sel_state(EditState *st, const BrdOpSelSnap *src)
{
    BrdView *v = &st->core.view;
    WinSelSnap s = snap_decode(src);
    v->has_selection = true;
    if (s.is_block) {
        /* BLOCK cannot exist under wrap: keep the caret, drop the block */
        if (v->wrap) {
            v->has_selection = false;
            set_caret(st, s.caret_row, s.caret_col, true);
            v->caret_affinity = s.caret_affinity == BRD_WRAP_AFFINITY_END
                ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
            return;
        }
        bool caret_at_tl = s.caret_row == s.blk_r0 &&
                           s.caret_cell == s.blk_c0;
        bool caret_at_tr = s.caret_row == s.blk_r0 &&
                           s.caret_cell == s.blk_c1;
        bool caret_at_bl = s.caret_row == s.blk_r1 &&
                           s.caret_cell == s.blk_c0;
        /* anchor = the diagonal corner opposite the caret corner */
        int ar = s.blk_r0, ac = s.blk_c0;
        if (caret_at_tl)      { ar = s.blk_r1; ac = s.blk_c1; }
        else if (caret_at_tr) { ar = s.blk_r1; ac = s.blk_c0; }
        else if (caret_at_bl) { ar = s.blk_r0; ac = s.blk_c1; }
        st->core.banchor_row  = ar;
        st->core.banchor_cell = ac;
        v->blk_r0 = s.blk_r0;  v->blk_c0 = s.blk_c0;
        v->blk_r1 = s.blk_r1;  v->blk_c1 = s.blk_c1;
        v->sel_mode      = BRD_SEL_BLOCK;
        v->caret_row  = s.caret_row;
        v->caret_col  = s.caret_col;
        v->caret_cell = s.caret_cell;
        v->caret_voff = 0;
        v->caret_affinity = s.caret_affinity == BRD_WRAP_AFFINITY_END
            ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
        return;
    }

    bool caret_at_end = s.caret_row == s.sel_r1 &&
                        s.caret_col == s.sel_c1;
    st->core.anchor_row = caret_at_end ? s.sel_r0 : s.sel_r1;
    st->core.anchor_col = caret_at_end ? s.sel_c0 : s.sel_c1;
    v->sel_row0 = s.sel_r0;  v->sel_col0 = s.sel_c0;
    v->sel_row1 = s.sel_r1;  v->sel_col1 = s.sel_c1;
    v->sel_mode      = BRD_SEL_STREAM;
    set_caret(st, s.caret_row, s.caret_col, true);
    v->caret_affinity = s.caret_affinity == BRD_WRAP_AFFINITY_END
        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
}

/* ── wrap invalidation after an edit ────────────────────────────────── */

/* Apply one edit notification to the pane's wrap layout: a single-line
 * edit realigns its breaks in place; structural and range edits shift
 * the layout and re-measure the surviving lines. Runs in the editing
 * pane before the caret reveal and in every sibling on DOC_APPLY.
 * Range notifications carry only the SIGN of delta_cols (brd_view.c);
 * their real byte lengths travel in range_* and, when known, a
 * same-row range realigns precisely instead of re-measuring. */
static void wrap_note_edit_apply_one(EditState *st, const BrdEditInfo *ei)
{
    BrdView *v = &st->core.view;
    if (!wrap_on(st) || !ei || !v->doc) return;
    BrdWrap *w   = v->wrap_state;
    BrdDoc  *doc = v->doc;
    st->core.wrap_scan_idle = false;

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

/* The edit shifted rows and breaks: re-pin the viewport content so the
 * convergence of the new estimates does not move it. */
/* Apply the edit's row delta, then reconcile the layout with the actual
 * line count: a group note describes one range (say, the selection part
 * of a paste), while the group may also insert or remove rows. Fixing the
 * difference at the edit point keeps every other line's breaks. */
void wrap_note_edit(EditState *st, const BrdEditInfo *ei)
{
    LARGE_INTEGER t0 = { 0 };
    bool prof = win_log_prof() != 0;
    if (prof) QueryPerformanceCounter(&t0);
    for (const BrdEditInfo *e = ei; e; e = e->next)
        wrap_note_edit_apply_one(st, e);
    if (wrap_on(st) && st->core.view.wrap_state) {
        BrdWrap *w = st->core.view.wrap_state;
        int diff = st->core.view.doc->line_count - brd_wrap_line_count(w);
        int at = ei->row + 1;
        if (at >= brd_wrap_line_count(w)) at = brd_wrap_line_count(w) - 1;
        if (at < 0) at = 0;
        if (diff > 0)
            brd_wrap_lines_inserted(w, at, diff);
        else if (diff < 0)
            brd_wrap_lines_removed(w, at, -diff);
    }
    if (wrap_on(st) && st->core.view.wrap_state)
        brd_wrap_note_version(st->core.view.wrap_state, st->core.view.doc->content_version);
    if (wrap_on(st) && st->core.wrap_anchor) wrap_anchor_reseat(st);
    scan_timer_sync(st);
    if (prof)
        win_log(WIN_LOG_INFO, "prof: wrap_note %.1f ms",
                win_log_prof_ms(t0));
}

