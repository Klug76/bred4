#include <windows.h>
#include "win_edit.h"
#include "win_log.h"
#include "win_toast.h"
#include "render/win_edit_renderer.h"
#include "core/brd_grid.h"
#include "core/brd_cluster.h"
#include "core/brd_sesc.h"
#include "core/brd_word.h"
#include "core/brd_oom.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>

#define EDIT_WND_CLASS       L"Bred4EditCtrl"
#define WHEEL_CELLS          3
#define WHEEL_LINES          3
#define V_SCROLL_MARGIN_ROWS 3
#define H_SCROLL_MARGIN_CELLS 4
/* Word wrap never packs rows tighter than this: an arbitrarily narrow pane
 * would otherwise turn a mega line into one row per cell (millions of
 * break points, long measurements). Below the floor the layout keeps this
 * width and horizontal scrolling comes back (bred3 had the same 16). */
#define WRAP_MIN_WIDTH_CELLS 16
#define UNDO_SEAL_MS         1500
#define SCAN_INTERVAL_MS     15
#define SCAN_BUDGET_MS       2.0
#define SCAN_STEP_ROWS       64
#define AUTOSCROLL_MS        50
#define AUTOSCROLL_RATE_BASE 20.0   /* rows or cells per second at the edge */
#define AUTOSCROLL_RATE_MAX  160.0  /* cap, reached after the ramp */
#define AUTOSCROLL_RAMP_MS   800.0

enum {
    TIMER_BLINK      = 1,
    TIMER_UNDO_SEAL  = 2,
    TIMER_SCAN       = 3,
    TIMER_AUTOSCROLL = 4,
};

enum { HKMOD_CTRL = 1, HKMOD_ALT = 2, HKMOD_SHIFT = 4 };

typedef struct {
    const EditRendererVtbl *vt;
    EditRenderer           *renderer;
    BrdView                 view;
    BrdWrap                *wrap_layout; /* owned; view.wrap_state borrows */
    HWND                    self;
    bool    has_focus;
    bool    app_active;
    bool    headless;                   /* no real mouse capture (tests) */
    bool    preview;                   /* preview pane: no bars/gutter   */
    bool    preview_saved_crosshair;
    bool    preview_saved_invisibles;
    int     pane;                       /* index set by win_main (log)   */
    int32_t goal_cell;                  /* no-wrap cells; wrap screen col */
    uint32_t goal_width;                /* wrap width the goal belongs to */
    int32_t anchor_row, anchor_col;     /* stream anchor, bytes          */
    int32_t banchor_row, banchor_cell;  /* block anchor corner, cells    */
    bool    dragging;
    bool    drag_block;
    bool    word_drag;
    POINT   last_cursor;
    int     autoscroll_dir;
    double  autoscroll_frac;
    LARGE_INTEGER autoscroll_last;    /* last drive time (QPC)        */
    LARGE_INTEGER autoscroll_since;   /* current direction start      */
    int     autoscroll_dir_x;
    double  autoscroll_frac_x;
    LARGE_INTEGER autoscroll_last_x;
    LARGE_INTEGER autoscroll_since_x;
    WCHAR   pending_high;               /* WM_CHAR high surrogate        */
    int     wheel_zoom_acc;
    int     wheel_lines_acc;
    int     wheel_cells_acc;
    bool    wrap_scan_idle;             /* no estimates left to refine     */
    uint32_t wrap_doc_id;               /* document the layout belongs to  */
    /* Top visual row pinned across a width reflow: v_scroll indexes rows
     * the new width invalidated, so it is recomputed from this anchor
     * while the scan makes the rows above exact. */
    bool     wrap_anchor;
    int      wrap_anchor_line;
    uint32_t wrap_anchor_row;
    int32_t  wrap_anchor_vrow;          /* v_scroll currently showing it   */
    DWORD   last_dblclk;
} EditState;

static UINT window_dpi(HWND wnd)
{
    HDC dc = GetDC(wnd);
    UINT dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(wnd, dc);
    return dpi ? dpi : 96;
}

static void kill_seal(EditState *st);
static void word_move(EditState *st, int dir, int *row, int *col);
static uint64_t wrap_caret_visual(EditState *st);
static void wrap_anchor_clear(EditState *st);

/* ── geometry / scroll ─────────────────────────────────────────────── */

static void get_geo(EditState *st, float *cw, float *lh,
                    float *pl, float *pt, float *pr)
{
    st->vt->get_geometry(st->renderer, st->view.doc, cw, lh, pl, pt, pr);
}

static float text_area_x(EditState *st, float x)
{
    float cw, lh, pl, pt, pr;
    RECT rc;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);
    GetClientRect(st->self, &rc);
    if (x < pl) x = pl;
    if (x > (float)rc.right - pr) x = (float)rc.right - pr;
    return x;
}

static int32_t visible_rows(EditState *st)
{
    float cw, lh, pl, pt, pr;
    RECT rc;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);
    GetClientRect(st->self, &rc);
    int32_t vp = lh > 0.0f ? (int32_t)(((float)rc.bottom - pt) / lh) : 1;
    return vp < 1 ? 1 : vp;
}

static int32_t visible_cells(EditState *st)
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

static bool wrap_on(EditState *st)
{
    return st->view.wrap && st->view.wrap_state != NULL;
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

static bool wrap_ensure_layout(EditState *st)
{
    BrdView *v = &st->view;
    if (!v->doc) return false;
    if (!st->wrap_layout) {
        st->wrap_layout = brd_wrap_create();
        if (!st->wrap_layout) return false;
    }
    if (st->wrap_doc_id != v->doc->doc_id
        || brd_wrap_line_count(st->wrap_layout) != v->doc->line_count) {
        if (!brd_wrap_reset(st->wrap_layout, v->doc->line_count)) return false;
        st->wrap_doc_id    = v->doc->doc_id;
        st->wrap_scan_idle = false;
    }
    uint32_t w = wrap_width_cells(st);
    if (brd_wrap_width(st->wrap_layout) != w) {
        if (!brd_wrap_set_width(st->wrap_layout, v->doc->line_count, w))
            return false;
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
static void wrap_measure_viewport(EditState *st)
{
    BrdView *v = &st->view;
    if (!wrap_on(st) || !v->doc) return;
    int32_t vis = visible_rows(st);
    for (int32_t k = 0; k < vis; k++) {
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(v->wrap_state, v->doc,
                                    (int64_t)v->v_scroll + k, &wr))
            break;
    }
}

enum {
    WRAP_SYNC_WIDTH_CHANGED = 1u,
    WRAP_SYNC_CARET_VISIBLE = 2u,
};

/* Pane width or document shape changed: re-measure when wrap is on.
 * A width change invalidates every break, so v_scroll -- a visual row
 * index -- would keep its number but change its content. The top row is
 * captured before the commit and remapped at the new width; it stays
 * pinned until the scan has made the rows above it exact. */
static uint32_t wrap_sync_layout(EditState *st)
{
    BrdView *v = &st->view;
    if (!wrap_on(st) || !v->doc) return 0;

    bool shape_changed = false;
    if (st->wrap_doc_id != v->doc->doc_id) {
        if (brd_wrap_reset(v->wrap_state, v->doc->line_count)) {
            st->wrap_doc_id    = v->doc->doc_id;
            st->wrap_scan_idle = false;
            shape_changed = true;
        }
    } else if (brd_wrap_line_count(v->wrap_state) != v->doc->line_count) {
        if (brd_wrap_reset(v->wrap_state, v->doc->line_count)) {
            st->wrap_scan_idle = false;
            shape_changed = true;
        }
    }
    if (shape_changed) wrap_anchor_clear(st);

    uint32_t w = wrap_width_cells(st);
    if (brd_wrap_width(v->wrap_state) == w) return 0;

    uint32_t flags = 0;
    BrdWrapRow top = { 0 };
    bool have_top = false;
    if (!shape_changed && v->v_scroll > 0) {
        /* capture before anything measures a line: the visible content is
         * defined by the old breaks and the old sums */
        have_top = brd_wrap_visual_to_row(v->wrap_state, v->doc,
                                          v->v_scroll, &top);
    }
    if (st->has_focus) {
        int64_t vr = (int64_t)wrap_caret_visual(st);
        if (vr >= v->v_scroll
            && vr < (int64_t)v->v_scroll + visible_rows(st))
            flags |= WRAP_SYNC_CARET_VISIBLE;
    }

    if (!brd_wrap_set_width(v->wrap_state, v->doc->line_count, w))
        return 0;
    st->wrap_scan_idle = false;
    flags |= WRAP_SYNC_WIDTH_CHANGED;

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
    wrap_measure_viewport(st);
    return flags;
}

static uint32_t wrap_caret_cell(EditState *st)
{
    BrdView *v = &st->view;
    if (v->sel_mode == BRD_SEL_BLOCK)
        return v->caret_cell > 0 ? (uint32_t)v->caret_cell : 0u;
    return brd_grid_cell_of_col(v->doc, v->caret_row, (uint32_t)v->caret_col);
}

static uint64_t wrap_caret_visual(EditState *st)
{
    BrdView *v = &st->view;
    BrdWrapAffinity aff = v->caret_affinity == BRD_WRAP_AFFINITY_END
        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
    return brd_wrap_cell_to_visual(v->wrap_state, v->doc, v->caret_row,
                                   wrap_caret_cell(st), aff);
}

static void wrap_anchor_clear(EditState *st)
{
    st->wrap_anchor = false;
}

/* Pin whatever the viewport shows now: the anchor follows viewport moves
 * made while the layout is still converging. */
static void wrap_anchor_reseat(EditState *st)
{
    BrdView *v = &st->view;
    BrdWrapRow wr;
    if (!v->doc || !v->wrap_state
        || !brd_wrap_visual_to_row(v->wrap_state, v->doc, v->v_scroll, &wr)) {
        wrap_anchor_clear(st);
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
static void wrap_anchor_apply(EditState *st)
{
    BrdView *v = &st->view;
    if (!st->wrap_anchor) return;
    if (!v->doc || !v->wrap_state
        || st->wrap_anchor_line < 0
        || st->wrap_anchor_line >= v->doc->line_count) {
        wrap_anchor_clear(st);
        return;
    }
    if (v->v_scroll != st->wrap_anchor_vrow) {
        wrap_anchor_reseat(st);
        return;
    }
    int64_t vr = (int64_t)brd_wrap_line_first_row(v->wrap_state,
                                                 st->wrap_anchor_line)
               + st->wrap_anchor_row;
    if (vr > INT32_MAX) vr = INT32_MAX;
    v->v_scroll = (int32_t)vr;
    st->wrap_anchor_vrow = (int32_t)vr;
}

/* Scroll margins ("past end" room) only appear once scrolling is
 * already possible — a fitting document stays non-scrollable. */
static int32_t max_scroll_v(EditState *st)
{
    int64_t max_v;
    if (wrap_on(st)) {
        max_v = (int64_t)brd_wrap_total_rows(st->view.wrap_state)
              - visible_rows(st);
    } else {
        max_v = (int64_t)st->view.doc->line_count - visible_rows(st);
    }
    if (max_v > 0) max_v += V_SCROLL_MARGIN_ROWS;
    /* the anchor names a row in a layout whose rows above are estimates:
     * their undercounted total would clamp the pinned content away */
    if (st->wrap_anchor && max_v < (int64_t)st->view.v_scroll)
        max_v = st->view.v_scroll;
    if (max_v > INT32_MAX) max_v = INT32_MAX;
    return max_v < 0 ? 0 : (int32_t)max_v;
}

/* Content width in cells: the wrapped row width under wrap (which is at
 * least WRAP_MIN_WIDTH_CELLS, so the range is positive only while the
 * pane is narrower than the floor), the widest line otherwise. */
static int32_t max_scroll_h(EditState *st)
{
    int32_t content = wrap_on(st)
        ? (int32_t)brd_wrap_width(st->view.wrap_state)
        : (int32_t)st->view.doc->max_cells;
    int32_t max_h = content - visible_cells(st);
    if (max_h > 0) max_h += H_SCROLL_MARGIN_CELLS;
    return max_h < 0 ? 0 : max_h;
}

static void clamp_scroll(EditState *st)
{
    BrdView *v = &st->view;
    if (!v->doc || !st->renderer) return;
    if (v->h_scroll < 0) v->h_scroll = 0;
    if (v->h_scroll > max_scroll_h(st)) v->h_scroll = max_scroll_h(st);
    if (v->v_scroll < 0) v->v_scroll = 0;
    if (v->v_scroll > max_scroll_v(st)) v->v_scroll = max_scroll_v(st);
}

static void update_scrollbar(EditState *st)
{
    if (!st->view.doc) return;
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
        si.nPos   = st->view.h_scroll;
    }
    si.nTrackPos = 0;
    SetScrollInfo(st->self, SB_HORZ, &si, TRUE);

    si.nMax   = max_v + rows - 1;
    si.nPage  = (UINT)rows;
    si.nPos   = st->view.v_scroll;
    SetScrollInfo(st->self, SB_VERT, &si, TRUE);
}

static void scroll_changed(EditState *st)
{
    update_scrollbar(st);
    InvalidateRect(st->self, NULL, FALSE);
}

static void scroll_to_rows(EditState *st, int32_t v)
{
    if (v < 0) v = 0;
    if (v > max_scroll_v(st)) v = max_scroll_v(st);
    if (st->view.v_scroll == v) return;
    st->view.v_scroll = v;
    if (st->wrap_anchor) wrap_anchor_reseat(st);
    wrap_measure_viewport(st);
    scroll_changed(st);
}

static void scroll_to_cells(EditState *st, int32_t h)
{
    if (h < 0) h = 0;
    if (h > max_scroll_h(st)) h = max_scroll_h(st);
    if (st->view.h_scroll == h) return;
    st->view.h_scroll = h;
    scroll_changed(st);
}

/* ── caret / goal ──────────────────────────────────────────────────── */

/* Visual cell -> byte column of the goal on row `row`; -1 on conversion
 * failure keeps the caller's column in place. */
static int col_of_cell(EditState *st, int row, int32_t cell)
{
    uint32_t col = brd_grid_col_of_cell(st->view.doc, row, cell);
    return col == UINT32_MAX ? -1 : (int)col;
}

static float cell_of_client_x(EditState *st, float client_x)
{
    float cw, lh, pl, pt, pr;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);
    client_x = text_area_x(st, client_x);
    return (client_x - pl) / cw + (float)st->view.h_scroll;
}

static void goal_of_caret(EditState *st)
{
    BrdView *v = &st->view;
    if (v->sel_mode == BRD_SEL_BLOCK) {
        st->goal_cell = v->caret_cell;
        return;
    }
    if (!v->doc) return;

    uint32_t cell = brd_grid_cell_of_col(v->doc, v->caret_row,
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
            st->goal_cell = (int32_t)cell - (int32_t)wr.start_cell;
            st->goal_width = brd_wrap_width(v->wrap_state);
            return;
        }
    }
    st->goal_cell = (int32_t)cell;
}

/* The wrap goal is a screen column of the row layout, and a width change
 * moves every row start. Re-derive it on the first vertical move after
 * the change instead of measuring the caret line on every resize step;
 * the same width means the same breaks, so a resize back keeps it. */
static void goal_sync_layout(EditState *st)
{
    BrdView *v = &st->view;
    if (!wrap_on(st) || !v->wrap_state) return;
    if (st->goal_width == brd_wrap_width(v->wrap_state)) return;
    goal_of_caret(st);
}

static uint32_t caret_line_len(EditState *st)
{
    BrdView *v = &st->view;
    if (!v->doc || v->caret_row < 0 || v->caret_row >= v->doc->line_count)
        return 0;
    return brd_doc_line_len(v->doc, v->caret_row);
}

static void set_caret(EditState *st, int row, int col, bool update_goal)
{
    BrdView *v = &st->view;
    if (!v->doc) return;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    if (row < 0) row = 0;
    int len = (int)brd_doc_line_len(v->doc, row);
    if (col < 0) col = 0;
    if (col > len) col = len;
    /* An edit that leaves a joining codepoint (Extend/ZWJ/RI) right after
     * the caret merges it into the preceding cluster: the byte position is
     * no longer a cluster boundary. Move past the merged cluster. */
    if (col > 0 && col < len) {
        BrdLineBytes lb = brd_doc_line_bytes(v->doc, row);
        uint32_t cp = brd_sesc_cp_at(lb.ptr + col, lb.len - (uint32_t)col);
        if (brd_cluster_cp_joins_left(cp)) {
            uint32_t off = 0, cell = 0;
            while (off < lb.len) {
                BrdCluster c;
                if (!brd_cluster_next(lb.ptr, lb.len, off, BRD_TAB_SIZE,
                                      cell, &c))
                    break;
                if (off + c.byte_len > (uint32_t)col) {
                    col = (int)(off + c.byte_len);
                    break;
                }
                off += c.byte_len;
                cell += c.cells;
            }
        }
    }
    v->caret_row  = row;
    v->caret_col  = col;
    v->caret_cell = -1;
    if (update_goal) goal_of_caret(st);
}

static void ensure_caret_visible(EditState *st)
{
    BrdView *v = &st->view;
    if (!v->doc || !st->renderer) return;
    int32_t rows = visible_rows(st);
    int32_t cells = visible_cells(st);

    if (wrap_on(st)) {
        int64_t vr = (int64_t)wrap_caret_visual(st);
        if (vr < v->v_scroll)
            scroll_to_rows(st, (int32_t)vr);
        else if (vr >= (int64_t)v->v_scroll + rows)
            scroll_to_rows(st, (int32_t)(vr - rows + 1));

        /* the horizontal offset is a screen column inside the visual row;
         * it only exists while the pane is below the wrap width floor */
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(v->wrap_state, v->doc, vr, &wr)) return;
        int32_t screen = (int32_t)wrap_caret_cell(st) - (int32_t)wr.start_cell;
        if (screen < v->h_scroll)
            scroll_to_cells(st, screen);
        else if (screen >= v->h_scroll + cells - 1)
            scroll_to_cells(st, screen - cells + 2);
        return;
    }

    if (v->caret_row < v->v_scroll)
        scroll_to_rows(st, v->caret_row);
    else if (v->caret_row >= v->v_scroll + rows)
        scroll_to_rows(st, v->caret_row - rows + 1);

    int32_t cell;
    if (v->sel_mode == BRD_SEL_BLOCK)
        cell = v->caret_cell;
    else
        cell = (int32_t)brd_grid_cell_of_col(v->doc, v->caret_row,
                                             (uint32_t)v->caret_col);
    if (cell < v->h_scroll)
        scroll_to_cells(st, cell);
    else if (cell >= v->h_scroll + cells - 1)
        /* settle one column short of the last one: the rightmost column
         * borders the EOL-marker pad, where the caret bar clips off */
        scroll_to_cells(st, cell - cells + 2);
}

static void restart_blink(EditState *st)
{
    st->view.caret_visible = true;
    KillTimer(st->self, TIMER_BLINK);
    UINT ms = GetCaretBlinkTime();
    if (!ms || ms == (UINT)-1) return;   /* accessibility: solid caret */
    SetTimer(st->self, TIMER_BLINK, ms, NULL);
}

static void log_focus(const char *what, HWND other)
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

static void caret_changed(EditState *st)
{
    restart_blink(st);
    restart_seal_timer(st);
    ensure_caret_visible(st);
    InvalidateRect(st->self, NULL, FALSE);
    SendMessageW(GetParent(st->self), BRED4WM_CARET,
                 (WPARAM)st->self, 0);
}

/* Tail shared by every caret-affecting action. */
static void finish_caret(EditState *st)
{
    clamp_scroll(st);
    update_scrollbar(st);
    caret_changed(st);
}

/* ── selection helpers ─────────────────────────────────────────────── */

/* Any edit drops a BLOCK selection to its caret (§10); block ops are M7. */
static void drop_block(EditState *st)
{
    BrdView *v = &st->view;
    if (v->sel_mode != BRD_SEL_BLOCK) return;
    brd_view_clear_selection(v);
    v->caret_cell = -1;
}

/* Active corner (row, cell) → byte offset for edits/status. */
static void block_set_active(EditState *st, int row, int32_t cell)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (row < 0) row = 0;
    if (row >= doc->line_count) row = doc->line_count - 1;
    if (cell < 0) cell = 0;

    v->caret_row  = row;
    v->caret_cell = cell;
    BrdDeriv *d = brd_grid_ensure_map(doc, row,
        cell > 0 ? (uint32_t)cell - 1u : 0u, 2u);
    uint32_t byte = d ? brd_grid_cell_to_byte(d, (uint32_t)cell) : UINT32_MAX;
    int len = (int)brd_doc_line_len(doc, row);
    v->caret_col = (byte == UINT32_MAX || (int)byte > len) ? len : (int)byte;
    goal_of_caret(st);
}

/* Snapshot of the pane's selection+caret for the undo record; taken
 * BEFORE any clear/delete along the edit path. */
static BrdOpSelSnap sel_snap_of(const EditState *st)
{
    const BrdView *v = &st->view;
    BrdOpSelSnap s = {0};
    s.has_sel  = v->has_selection;
    s.is_block = (v->sel_mode == BRD_SEL_BLOCK);
    s.sel_r0 = v->sel_row0;  s.sel_c0 = v->sel_col0;
    s.sel_r1 = v->sel_row1;  s.sel_c1 = v->sel_col1;
    s.blk_r0 = v->blk_r0;    s.blk_c0 = v->blk_c0;
    s.blk_r1 = v->blk_r1;    s.blk_c1 = v->blk_c1;
    s.caret_row  = v->caret_row;
    s.caret_col  = v->caret_col;
    s.caret_cell = v->caret_cell;
    return s;
}

/* Put a recorded selection snapshot back on the pane. The platform
 * anchor becomes the corner opposite the caret so a following
 * shift-move extends from the right end. */
static void restore_sel_state(EditState *st, const BrdOpSelSnap *s)
{
    BrdView *v = &st->view;
    v->has_selection = true;
    if (s->is_block) {
        bool caret_at_tl = s->caret_row == s->blk_r0 &&
                           s->caret_cell == s->blk_c0;
        bool caret_at_tr = s->caret_row == s->blk_r0 &&
                           s->caret_cell == s->blk_c1;
        bool caret_at_bl = s->caret_row == s->blk_r1 &&
                           s->caret_cell == s->blk_c0;
        /* anchor = the diagonal corner opposite the caret corner */
        int ar = s->blk_r0, ac = s->blk_c0;
        if (caret_at_tl)      { ar = s->blk_r1; ac = s->blk_c1; }
        else if (caret_at_tr) { ar = s->blk_r1; ac = s->blk_c0; }
        else if (caret_at_bl) { ar = s->blk_r0; ac = s->blk_c1; }
        st->banchor_row  = ar;
        st->banchor_cell = ac;
        v->blk_r0 = s->blk_r0;  v->blk_c0 = s->blk_c0;
        v->blk_r1 = s->blk_r1;  v->blk_c1 = s->blk_c1;
        v->sel_mode      = BRD_SEL_BLOCK;
        v->caret_row  = s->caret_row;
        v->caret_col  = s->caret_col;
        v->caret_cell = s->caret_cell;
        return;
    }

    bool caret_at_end = s->caret_row == s->sel_r1 &&
                        s->caret_col == s->sel_c1;
    st->anchor_row = caret_at_end ? s->sel_r0 : s->sel_r1;
    st->anchor_col = caret_at_end ? s->sel_c0 : s->sel_c1;
    v->sel_row0 = s->sel_r0;  v->sel_col0 = s->sel_c0;
    v->sel_row1 = s->sel_r1;  v->sel_col1 = s->sel_c1;
    v->sel_mode      = BRD_SEL_STREAM;
    set_caret(st, s->caret_row, s->caret_col, true);
}

/* ── wrap invalidation after an edit ────────────────────────────────── */

/* Apply one edit notification to the pane's wrap layout: a single-line
 * edit realigns its breaks in place; structural and range edits shift
 * the layout and re-measure the surviving lines. Runs in the editing
 * pane before the caret reveal and in every sibling on DOC_APPLY. */
static void wrap_note_edit_apply(EditState *st, const BrdEditInfo *ei)
{
    BrdView *v = &st->view;
    if (!wrap_on(st) || !ei || !v->doc) return;
    BrdWrap *w   = v->wrap_state;
    BrdDoc  *doc = v->doc;
    st->wrap_scan_idle = false;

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
    if (ei->delta_cols > 0)      new_len = (uint32_t)ei->delta_cols;
    else if (ei->delta_cols < 0) old_len = (uint32_t)(-ei->delta_cols);
    else {
        /* equal-length replacement (overwrite): lengths unknown */
        brd_wrap_line_invalidate(w, ei->row);
        return;
    }
    if (!brd_wrap_line_exact(w, ei->row)) return;
    uint32_t edit_byte = ei->col > 0 ? (uint32_t)ei->col : 0u;
    uint32_t edit_cell = brd_grid_cell_of_col(doc, ei->row, edit_byte);
    brd_wrap_line_edited(w, doc, ei->row, edit_cell, edit_byte,
                         old_len, new_len);
}

/* The edit shifted rows and breaks: re-pin the viewport content so the
 * convergence of the new estimates does not move it. */
/* Apply the edit's row delta, then reconcile the layout with the actual
 * line count: a group note describes one range (say, the selection part
 * of a paste), while the group may also insert or remove rows. Fixing the
 * difference at the edit point keeps every other line's breaks. */
static void wrap_note_edit(EditState *st, const BrdEditInfo *ei)
{
    wrap_note_edit_apply(st, ei);
    if (wrap_on(st) && st->view.wrap_state) {
        BrdWrap *w = st->view.wrap_state;
        int diff = st->view.doc->line_count - brd_wrap_line_count(w);
        int at = ei->row + 1;
        if (at >= brd_wrap_line_count(w)) at = brd_wrap_line_count(w) - 1;
        if (at < 0) at = 0;
        if (diff > 0)
            brd_wrap_lines_inserted(w, at, diff);
        else if (diff < 0)
            brd_wrap_lines_removed(w, at, -diff);
    }
    if (wrap_on(st) && st->wrap_anchor) wrap_anchor_reseat(st);
}

/* ── deletion of a stream selection (assume an outer undo group) ───── */

/* notify helpers are defined after after_edit; declared here because
 * delete_selection notifies first */
static void notify_doc_changed(EditState *st, const BrdEditInfo *ei);
static void notify_range_changed(EditState *st, int r0, int c0, int r1,
                                 int c1, bool is_insert);
static BrdEditInfo range_ei(int r0, int c0, int r1, int c1, bool is_insert);

/* The merged end column must be snapshotted BEFORE the merge loop —
 * line lengths change under it (prototype trap #8). */
static void delete_selection_ops(EditState *st)
{
    BrdView *v = &st->view;
    int r0 = v->sel_row0, c0 = v->sel_col0;
    int r1 = v->sel_row1, c1 = v->sel_col1;

    BrdEditInfo ei;
    if (brd_doc_delete_range(v->doc, r0, c0, r1, c1, &ei)) {
        v->caret_row  = r0;
        v->caret_col  = c0;
        v->caret_cell = -1;
    }
    brd_view_clear_selection(v);
}

static void stream_sel_to_range(BrdView *v, int *r0, int *c0, int *r1, int *c1)
{
    *r0 = v->sel_row0; *c0 = v->sel_col0;
    *r1 = v->sel_row1; *c1 = v->sel_col1;
}

static void delete_selection(EditState *st)
{
    LARGE_INTEGER ptc = { 0 };
    int prof = win_log_prof();
    if (prof) QueryPerformanceCounter(&ptc);
    BrdDoc *doc = st->view.doc;
    int r0, c0, r1, c1;
    stream_sel_to_range(&st->view, &r0, &c0, &r1, &c1);
    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_range(doc, r0, c0, r1, c1, false, &pre);
    delete_selection_ops(st);
    brd_doc_end_group(doc);
    BrdEditInfo rei = range_ei(r0, c0, r1, c1, false);
    wrap_note_edit(st, &rei);
    notify_range_changed(st, r0, c0, r1, c1, false);
    if (prof)
        win_log(WIN_LOG_INFO, "prof: delete_selection %.1f ms",
                win_log_prof_ms(ptc));
}

/* ── tail of an edit ───────────────────────────────────────────────── */

static void after_edit(EditState *st, int new_row, int new_col)
{
    LARGE_INTEGER ptc = { 0 };
    int prof = win_log_prof();
    if (prof) QueryPerformanceCounter(&ptc);
    set_caret(st, new_row, new_col, true);
    finish_caret(st);
    if (prof)
        win_log(WIN_LOG_INFO, "prof: after_edit %.1f ms",
                win_log_prof_ms(ptc));
}

/* ── cross-pane doc-change notification (split) ─────────────────────── */

/* SYNCHRONOUS: the parent forwards the stack pointer to the sibling
 * panes; PostMessage would be use-after-free. */
static void notify_doc_changed(EditState *st, const BrdEditInfo *ei)
{
    SendMessageW(GetParent(st->self), BRED4WM_DOC_CHANGED,
                 (WPARAM)st->self, (LPARAM)ei);
}

/* One range-shaped notification for a whole range multi-step edit. On a
 * zero-row range the sign of delta_cols carries the direction (delete
 * keeps it negative, insert never negative) because delta_rows carries
 * nothing; brd_view_apply_edit reads it as the discriminator. */
static BrdEditInfo range_ei(int r0, int c0, int r1, int c1, bool is_insert)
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

static void notify_range_changed(EditState *st, int r0, int c0, int r1,
                                 int c1, bool is_insert)
{
    BrdEditInfo ei = range_ei(r0, c0, r1, c1, is_insert);
    notify_doc_changed(st, &ei);
}

/* ── typing ────────────────────────────────────────────────────────── */

static void type_cp(EditState *st, uint32_t cp)
{
    LARGE_INTEGER ptc = { 0 };
    int prof = win_log_prof();
    if (prof) QueryPerformanceCounter(&ptc);
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;
    drop_block(st);

    int row = v->caret_row, col = v->caret_col;
    BrdEditInfo ei;
    int nr, nc;
    bool had_sel = v->has_selection;
    int r0 = 0, c0 = 0, r1 = 0, c1 = 0;

    if (had_sel) {
        stream_sel_to_range(v, &r0, &c0, &r1, &c1);
        BrdOpSelSnap pre = sel_snap_of(st);
        brd_doc_begin_group_range(doc, r0, c0, r1, c1, true, &pre);
        delete_selection_ops(st);
        row = v->caret_row;
        col = v->caret_col;
        if (v->overwrite)
            brd_doc_overwrite_cp(doc, row, col, cp, &ei, &nr, &nc);
        else
            brd_doc_insert_cp(doc, row, col, cp, &ei, &nr, &nc);
        brd_doc_end_group(doc);
    } else if (v->overwrite) {
        brd_doc_overwrite_cp(doc, row, col, cp, &ei, &nr, &nc);
    } else {
        brd_doc_insert_cp(doc, row, col, cp, &ei, &nr, &nc);
    }
    if (had_sel) {
        BrdEditInfo rei = range_ei(r0, c0, r1, c1, false);
        wrap_note_edit(st, &rei);
    }
    wrap_note_edit(st, &ei);
    after_edit(st, nr, nc);
    if (had_sel)
        notify_range_changed(st, r0, c0, r1, c1, false);
    notify_doc_changed(st, &ei);
    if (prof)
        win_log(WIN_LOG_INFO, "prof: type_cp %.1f ms", win_log_prof_ms(ptc));
}

static void type_enter(EditState *st)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;
    drop_block(st);

    int row = v->caret_row, col = v->caret_col;
    BrdEditInfo ei;
    int nr, nc;
    bool had_sel = v->has_selection;
    int r0 = 0, c0 = 0, r1 = 0, c1 = 0;

    if (had_sel) {
        stream_sel_to_range(v, &r0, &c0, &r1, &c1);
        BrdOpSelSnap pre = sel_snap_of(st);
        brd_doc_begin_group_range(doc, r0, c0, r1, c1, true, &pre);
        delete_selection_ops(st);
        brd_doc_enter(doc, v->caret_row, v->caret_col, &ei, &nr, &nc);
        brd_doc_end_group(doc);
    } else {
        brd_doc_enter(doc, row, col, &ei, &nr, &nc);
    }
    if (had_sel) {
        BrdEditInfo rei = range_ei(r0, c0, r1, c1, false);
        wrap_note_edit(st, &rei);
    }
    wrap_note_edit(st, &ei);
    after_edit(st, nr, nc);
    if (had_sel)
        notify_range_changed(st, r0, c0, r1, c1, false);
    notify_doc_changed(st, &ei);
}

/* Tab over a multi-line selection indent every touched row; Shift+Tab
 * outdents them. One bulk doc op, one history entry, one notification. */
static void indent_lines(EditState *st, bool outdent)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;
    drop_block(st);

    int r0, r1;
    if (v->has_selection && v->sel_mode == BRD_SEL_STREAM) {
        r0 = v->sel_row0;
        r1 = (v->sel_col1 > 0) ? v->sel_row1 : v->sel_row1 - 1;
        if (r1 < r0) r1 = r0;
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
        if (!any) return;
    }

    int n = r1 - r0 + 1;
    int8_t *deltas = (int8_t *)malloc((size_t)n);
    if (!deltas) {
        brd_oom_report("malloc", "win_edit.indent.deltas", (size_t)n, NULL);
        return;
    }

    int caret_row = v->caret_row, caret_col = v->caret_col;
    BrdOpSelSnap pre = sel_snap_of(st);
    BrdEditInfo ei;
    brd_doc_begin_group_pre(doc, &pre);
    bool ok = brd_doc_indent_range(doc, r0, r1, outdent,
                                   caret_row, caret_col, deltas, &ei);
    brd_doc_end_group(doc);
    if (!ok) {
        free(deltas);
        return;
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
    wrap_note_edit(st, &ei);
    after_edit(st, v->caret_row, v->caret_col);

    BrdOpSelSnap post = sel_snap_of(st);
    brd_doc_group_post_sel(doc, &post);

    notify_doc_changed(st, &ei);
    free(deltas);
}

static void handle_tab(EditState *st, bool shift)
{
    BrdView *v = &st->view;
    if (shift) {
        indent_lines(st, true);
        return;
    }
    if (v->has_selection && v->sel_mode == BRD_SEL_STREAM
        && v->sel_row0 != v->sel_row1) {
        indent_lines(st, false);
        return;
    }
    type_cp(st, 0x09);
}

/* ── backspace / delete ────────────────────────────────────────────── */

static void backspace(EditState *st)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    if (v->sel_mode == BRD_SEL_BLOCK) drop_block(st);

    if (v->has_selection) {
        delete_selection(st);
        after_edit(st, v->caret_row, v->caret_col);
        return;
    }

    int row = v->caret_row, col = v->caret_col;
    if (row == 0 && col == 0) return;

    int count;
    if (col == 0) {
        count = 1;                     /* brd_doc_backspace merges at col 0 */
    } else {
        count = col - st->vt->col_step(st->renderer, v, row, col, -1);
        if (count < 1) count = 1;
    }

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_backspace(doc, row, col, count, &ei, &nr, &nc);
    wrap_note_edit(st, &ei);
    after_edit(st, nr, nc);
    notify_doc_changed(st, &ei);
}

static void delete_fwd(EditState *st)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    if (v->sel_mode == BRD_SEL_BLOCK) drop_block(st);

    if (v->has_selection) {
        delete_selection(st);
        after_edit(st, v->caret_row, v->caret_col);
        return;
    }

    int row = v->caret_row, col = v->caret_col;
    if (col >= (int)caret_line_len(st) && row >= v->doc->line_count - 1)
        return;

    int count;
    if (col >= (int)brd_doc_line_len(doc, row)) {
        count = 1;                     /* delete_fwd at EOL merges */
    } else {
        count = st->vt->col_step(st->renderer, v, row, col, +1) - col;
        if (count < 1 && wrap_on(st)) {
            /* the caret sits at a visual row end: the next cluster starts
             * at the same byte, invisible to a within-row step */
            uint32_t cell = brd_grid_cell_of_col(doc, row, (uint32_t)col);
            BrdLineBytes lb = brd_doc_line_bytes(doc, row);
            BrdCluster cl;
            if (lb.ptr && brd_cluster_next(lb.ptr, lb.len, (uint32_t)col,
                                           BRD_TAB_SIZE, cell, &cl))
                count = (int)cl.byte_len;
        }
        if (count < 1) count = 1;
    }

    BrdEditInfo ei;
    brd_doc_delete_fwd(doc, row, col, count, &ei);
    wrap_note_edit(st, &ei);
    after_edit(st, row, col);
    notify_doc_changed(st, &ei);
}

/* Ctrl+Backspace / Ctrl+Del: remove what ONE word-move press crosses
 * (byte-run boundary of brd_word); a selection wins like plain Del. */
static void delete_word(EditState *st, bool fwd)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    if (v->sel_mode == BRD_SEL_BLOCK) drop_block(st);

    if (v->has_selection) {
        delete_selection(st);
        after_edit(st, v->caret_row, v->caret_col);
        return;
    }

    int row = v->caret_row, col = v->caret_col;
    int trow = row, tcol = col;
    word_move(st, fwd ? +1 : -1, &trow, &tcol);

    BrdEditInfo ei;
    int nr, nc;
    if (trow == row) {
        int count = fwd ? tcol - col : col - tcol;
        if (count < 1) return;
        if (fwd) {
            brd_doc_delete_fwd(doc, row, col, count, &ei);
            wrap_note_edit(st, &ei);
            after_edit(st, row, col);
            notify_doc_changed(st, &ei);
        } else {
            brd_doc_backspace(doc, row, col, count, &ei, &nr, &nc);
            wrap_note_edit(st, &ei);
            after_edit(st, nr, nc);
            notify_doc_changed(st, &ei);
        }
    } else if (fwd) {
        brd_doc_delete_fwd(doc, row, col, 1, &ei);
        wrap_note_edit(st, &ei);
        after_edit(st, row, col);
        notify_doc_changed(st, &ei);
    } else {
        brd_doc_backspace(doc, row, 0, 1, &ei, &nr, &nc);
        wrap_note_edit(st, &ei);
        after_edit(st, nr, nc);
        notify_doc_changed(st, &ei);
    }
}

/* Ctrl+Y: delete whole lines. STREAM selection → its rows; last line of
 * the document only clears (its EOL has no successor to merge with). */
static void delete_line(EditState *st)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    BrdOpSelSnap pre = sel_snap_of(st);   /* before any drop/clear */

    int r0, r1;
    if (v->sel_mode == BRD_SEL_BLOCK) {
        drop_block(st);
        r0 = r1 = v->caret_row;
    } else if (v->has_selection) {
        r0 = v->sel_row0;
        r1 = v->sel_row1;
        brd_view_clear_selection(v);
    } else {
        r0 = r1 = v->caret_row;
    }

    int clears = r1 - r0 + 1;
    int last_len = (int)brd_doc_line_len(doc, r1);
    /* Clearing a non-final row also removes the EOL after it and pulls
     * the next line into r0: the range that really changes is [r0, r1+1]
     * (join at col 0). Reporting r0..r1 desynced the wrap layout and a
     * later vertical move then took a stale row's byte position. */
    bool has_tail = r1 + 1 < doc->line_count;
    int far_row = has_tail ? r1 + 1 : r1;
    int far_col = has_tail ? 0 : last_len;
    int before = doc->line_count;
    BrdEditInfo ei;
    brd_doc_begin_group_range(doc, r0, 0, far_row, far_col, false, &pre);
    for (int r = r1; r >= r0; r--) {
        int len = (int)brd_doc_line_len(doc, r);
        if (len > 0) brd_doc_delete_fwd(doc, r, 0, len, &ei);
    }
    for (int i = 0; i < clears; i++)
        brd_doc_delete_fwd(doc, r0, 0, 1, &ei);
    brd_doc_end_group(doc);

    int removed = before - doc->line_count;
    BrdEditInfo rei = removed > 0
        ? range_ei(r0, 0, far_row, far_col, false)
        : range_ei(r0, 0, r1, last_len, false);
    wrap_note_edit(st, &rei);
    after_edit(st, r0, 0);
    notify_doc_changed(st, &rei);
}

/* ── undo / redo ───────────────────────────────────────────────────── */

static void undo_redo(EditState *st, bool redo)
{
    BrdDoc *doc = st->view.doc;
    if (!doc) return;

    typedef bool (*StepFn)(BrdDoc *, BrdEditInfo *, int *, int *,
                           bool *, BrdGroupRange *, BrdOpSelSnap *);
    StepFn step = redo ? brd_doc_redo : brd_doc_undo;

    BrdEditInfo ei = { 0 };
    int nr = 0, nc = 0;
    bool more = false;
    BrdGroupRange range;
    memset(&range, 0, sizeof(range));
    BrdOpSelSnap snap = {0};   /* surviving value = the completing op's */
    if (!step(doc, &ei, &nr, &nc, &more, &range, &snap)) return;
    while (more)
        step(doc, &ei, &nr, &nc, &more, &range, &snap);
    brd_doc_undo_seal(doc);

    /* Notify before the local restore: a line-prefix op's line_deltas
     * may point into the history payload, and restore/finish can touch
     * the pool. One notification for the whole group; undo runs the
     * group's store direction backwards, redo runs it forwards. */
    BrdEditInfo note = range.has_range
        ? range_ei(range.row0, range.col0, range.row1, range.col1,
                   redo ? range.is_insert : !range.is_insert)
        : ei;
    wrap_note_edit(st, &note);
    notify_doc_changed(st, &note);

    /* The recorded pane state wins; without one (snapshot-less push
     * paths, commands that dropped the selection) fall back to the
     * group pivot and no selection — the old behavior. */
    if (snap.has_sel) {
        restore_sel_state(st, &snap);
        finish_caret(st);
    } else {
        /* No snapshot: the old behavior. On undo the completing op is
         * the group-start, which carries the range — deletes land on the
         * pivot. Insert groups (the single-op paste) complete on the op
         * itself: its caret_after, the end of the inserted block. */
        if (range.has_range && !range.is_insert) {
            nr = range.row0;
            nc = range.col0;
        }
        brd_view_clear_selection(&st->view);
        after_edit(st, nr, nc);
        st->anchor_row = st->view.caret_row;
        st->anchor_col = st->view.caret_col;
    }
    goal_of_caret(st);
}

/* ── clipboard ─────────────────────────────────────────────────────── */

/* Internal bytes -> UTF-16 with CRLF terminators (the CF_UNICODETEXT
 * convention); a lone LF or CR also becomes a pair. Sizes when w is
 * NULL, fills otherwise (w must hold the sized count). Byte escapes
 * have no Unicode representation: they become U+FFFD (valid to other
 * apps); the raw bytes survive only in the document/save path. */
static size_t clip_units_of(const uint8_t *bytes, uint32_t len, WCHAR *w)
{
    size_t units = 0;
    uint32_t off = 0;
    while (off < len) {
        uint32_t cp = brd_sesc_cp_at(bytes + off, len - off);
        uint32_t n  = brd_sesc_seq_len(bytes + off, len - off);
        if (!n) n = 1;
        if (cp == 0x0Du || cp == 0x0Au) {
            /* a CRLF pair in the stream is one terminator: skip both */
            if (cp == 0x0Du && off + n < len && bytes[off + n] == 0x0A)
                n += brd_sesc_seq_len(bytes + off + n, len - off - n);
            off += n;
            if (w) {
                w[units]     = 0x0Du;
                w[units + 1] = 0x0Au;
            }
            units += 2;
            continue;
        }
        off += n;
        if (cp >= 0xD800u && cp <= 0xDFFFu) cp = 0xFFFDu;
        if (cp > 0xFFFFu) {
            cp -= 0x10000u;
            if (w) {
                w[units]     = (WCHAR)(0xD800u + (cp >> 10));
                w[units + 1] = (WCHAR)(0xDC00u + (cp & 0x3FFu));
            }
            units += 2;
        } else {
            if (w) w[units] = (WCHAR)cp;
            units += 1;
        }
    }
    return units;
}

size_t win_edit_debug_clip_units(const uint8_t *bytes, uint32_t len,
                                 WCHAR *out, size_t cap)
{
    size_t need = clip_units_of(bytes, len, NULL);
    if (out && cap >= need) clip_units_of(bytes, len, out);
    return need;
}

static void clip_preview(const WCHAR *text, size_t units, char out[200])
{
    size_t n = 0;
    bool truncated = false;
    for (size_t i = 0; i < units; i++) {
        uint32_t cp = text[i];
        if (cp >= 0xD800u && cp <= 0xDBFFu && i + 1 < units
            && text[i + 1] >= 0xDC00u && text[i + 1] <= 0xDFFFu)
            cp = 0x10000u + ((cp - 0xD800u) << 10)
               + (uint32_t)text[++i] - 0xDC00u;
        else if (cp >= 0xD800u && cp <= 0xDFFFu)
            cp = 0xFFFDu;
        if (n + 8 > 196) {
            truncated = true;
            break;
        }
        switch (cp) {
        case '\r': out[n++] = '\\'; out[n++] = 'r'; break;
        case '\n': out[n++] = '\\'; out[n++] = 'n'; break;
        case '\t': out[n++] = '\\'; out[n++] = 't'; break;
        default:
            if (cp < 0x20u || cp == 0x7Fu) {
                out[n++] = '?';
            } else if (cp < 0x80u) {
                out[n++] = (char)cp;
            } else if (cp < 0x800u) {
                out[n++] = (char)(0xC0u | (cp >> 6));
                out[n++] = (char)(0x80u | (cp & 0x3Fu));
            } else if (cp < 0x10000u) {
                out[n++] = (char)(0xE0u | (cp >> 12));
                out[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
                out[n++] = (char)(0x80u | (cp & 0x3Fu));
            } else {
                out[n++] = (char)(0xF0u | (cp >> 18));
                out[n++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
                out[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
                out[n++] = (char)(0x80u | (cp & 0x3Fu));
            }
        }
    }
    if (truncated) {
        out[n++] = '.';
        out[n++] = '.';
        out[n++] = '.';
    }
    out[n] = '\0';
}

static const char *pos_suffix(EditState *st, char *buf, size_t cap)
{
    BrdView *v = &st->view;
    if (v->has_selection) {
        if (v->sel_mode == BRD_SEL_BLOCK)
            snprintf(buf, cap,
                     " (pane %d, caret %d:%d c%d goal %d"
                     " scroll %d:%d, blk %d:%d-%d:%d)",
                     st->pane, v->caret_row, v->caret_col, v->caret_cell,
                     st->goal_cell, v->h_scroll, v->v_scroll,
                     v->blk_r0, v->blk_c0, v->blk_r1, v->blk_c1);
        else
            snprintf(buf, cap,
                     " (pane %d, caret %d:%d goal %d scroll %d:%d,"
                     " sel %d:%d-%d:%d)",
                     st->pane, v->caret_row, v->caret_col, st->goal_cell,
                     v->h_scroll, v->v_scroll,
                     v->sel_row0, v->sel_col0, v->sel_row1, v->sel_col1);
    } else {
        snprintf(buf, cap,
                 " (pane %d, caret %d:%d goal %d scroll %d:%d)",
                 st->pane, v->caret_row, v->caret_col, st->goal_cell,
                 v->h_scroll, v->v_scroll);
    }
    return buf;
}

/* ── fake clipboard (headless tests) ────────────────────────────────── */

/* While the fake is on, copy/paste bypass the Win32 clipboard entirely —
 * every test run otherwise wipes the user's real clipboard with its
 * own EmptyClipboard calls. The fake stores the text as internal bytes;
 * NULL bytes in win_edit_use_fake_clipboard switches back to the
 * system clipboard. */
static bool     g_clip_fake      = false;
static uint8_t *g_clip_fake_text = NULL;
static uint32_t g_clip_fake_len  = 0;

void win_edit_use_fake_clipboard(const uint8_t *bytes, uint32_t len)
{
    g_clip_fake      = bytes != NULL;
    free(g_clip_fake_text);
    g_clip_fake_text = NULL;
    g_clip_fake_len  = 0;
    if (g_clip_fake && len) {
        g_clip_fake_text = (uint8_t *)malloc((size_t)len);
        if (g_clip_fake_text) {
            memcpy(g_clip_fake_text, bytes, (size_t)len);
            g_clip_fake_len = len;
        }
    }
}

uint8_t *win_edit_fake_clipboard_copy(uint32_t *out_len)
{
    *out_len = 0;
    if (!g_clip_fake || !g_clip_fake_len) return NULL;
    uint8_t *copy = (uint8_t *)malloc((size_t)g_clip_fake_len);
    if (!copy) return NULL;
    memcpy(copy, g_clip_fake_text, (size_t)g_clip_fake_len);
    *out_len = g_clip_fake_len;
    return copy;
}

/* Copies the stream selection to the clipboard. True when the text really
 * reached the buffer (or there was nothing to copy), so a cut can delete
 * the selection only after the copy succeeded. */
static bool copy_selection(EditState *st, bool cut)
{
    BrdDoc *doc = st->view.doc;
    if (!doc || !st->view.has_selection) return false;
    if (st->view.sel_mode != BRD_SEL_STREAM) {
        /* block operations are M7 (T12) — say so instead of a silent
         * no-op */
        win_toast_show(L"Block selection: copy/cut arrive in M7.");
        return false;
    }
    if (st->view.sel_row0 == st->view.sel_row1
        && st->view.sel_col0 == st->view.sel_col1)
        return true;   /* empty selection: nothing to copy or lose */

    uint32_t len = 0;
    uint8_t *bytes = brd_doc_get_text_range(doc,
        st->view.sel_row0, st->view.sel_col0,
        st->view.sel_row1, st->view.sel_col1, &len);
    if (!bytes) {
        win_log(WIN_LOG_ERROR, "clipboard: cannot read the selection");
        return false;
    }

    if (g_clip_fake) {
        free(g_clip_fake_text);
        g_clip_fake_text = NULL;
        g_clip_fake_len  = 0;
        if (len) {
            g_clip_fake_text = (uint8_t *)malloc((size_t)len);
            if (!g_clip_fake_text) {
                brd_oom_report("malloc", "win_edit.copy.fake", len, NULL);
                free(bytes);
                return false;
            }
            memcpy(g_clip_fake_text, bytes, (size_t)len);
            g_clip_fake_len = len;
        }
        free(bytes);
        return true;
    }

    size_t units = clip_units_of(bytes, len, NULL);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (units + 1) * sizeof(WCHAR));
    if (!g) {
        brd_oom_report("malloc", "win_edit.copy.GlobalAlloc",
                       (units + 1) * sizeof(WCHAR), NULL);
        free(bytes);
        return false;
    }
    WCHAR *w = (WCHAR *)GlobalLock(g);
    if (!w) {
        win_log(WIN_LOG_ERROR, "clipboard: GlobalLock failed (err %lu)",
                GetLastError());
        GlobalFree(g);
        free(bytes);
        return false;
    }
    size_t n = clip_units_of(bytes, len, w);
    w[n] = 0;
    char prev[200];
    clip_preview(w, n, prev);
    GlobalUnlock(g);
    if (!OpenClipboard(st->self)) {
        win_log(WIN_LOG_ERROR, "clipboard: open failed (err %lu)",
                GetLastError());
        GlobalFree(g);
        free(bytes);
        return false;
    }
    EmptyClipboard();
    bool placed = SetClipboardData(CF_UNICODETEXT, g) != NULL;
    if (!placed) {
        win_log(WIN_LOG_ERROR, "clipboard: SetClipboardData failed (err %lu)",
                GetLastError());
        GlobalFree(g);
    }
    CloseClipboard();
    if (placed && !st->headless) {
        char sbuf[160];
        win_log(WIN_LOG_INFO, "clipboard: %s %Iu chars%s: \"%s\"",
                cut ? "cut" : "copy", n,
                pos_suffix(st, sbuf, sizeof sbuf), prev);
    }
    free(bytes);
    return placed;
}

static void cmd_copy(EditState *st, bool cut)
{
    bool stream_sel = st->view.has_selection
                   && st->view.sel_mode == BRD_SEL_STREAM;
    if (!copy_selection(st, cut)) {
        if (stream_sel)
            win_toast_show(L"Clipboard unavailable: the selection was not "
                           L"copied.");
        return;
    }
    if (!cut || !stream_sel) return;
    delete_selection(st);
    after_edit(st, st->view.caret_row, st->view.caret_col);
}

/* ── paste: source, segmentation, blob ─────────────────────────────── */

struct PasteSeg { uint32_t off, len; };

/* Clip source as internal bytes (malloc'd, caller frees). Returns false
 * when there is nothing to paste at all (no format, OOM); an EMPTY clip
 * is true with *out_bytes == NULL / *out_len == 0 — the paste still runs
 * (an empty clip pasted over a selection yields one undoable delete). */
static bool paste_source_bytes(EditState *st, uint8_t **out_bytes,
                               uint32_t *out_len)
{
    *out_bytes = NULL;
    *out_len   = 0;

    if (g_clip_fake) {
        if (!g_clip_fake_len) return true;
        uint8_t *bytes = (uint8_t *)malloc((size_t)g_clip_fake_len);
        if (!bytes) {
            brd_oom_report("malloc", "win_edit.paste.fake",
                           (size_t)g_clip_fake_len, NULL);
            return false;
        }
        memcpy(bytes, g_clip_fake_text, (size_t)g_clip_fake_len);
        *out_bytes = bytes;
        *out_len   = g_clip_fake_len;
        return true;
    }

    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return false;
    if (!OpenClipboard(st->self)) return false;

    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (!h) { CloseClipboard(); return false; }
    SIZE_T sz = GlobalSize(h);
    WCHAR *src = (WCHAR *)GlobalLock(h);
    if (!src) { CloseClipboard(); return false; }

    /* own copy: the clipboard block dies at CloseClipboard. A malformed
     * source may hand out an odd byte count — round down to whole units
     * and force a terminator so wcslen stays inside */
    size_t cap = sz / sizeof(WCHAR);
    if (cap == 0) cap = 1;
    WCHAR *text = (WCHAR *)malloc(cap * sizeof(WCHAR));
    if (!text) {
        brd_oom_report("malloc", "win_edit.paste.clip_copy",
                       cap * sizeof(WCHAR), NULL);
        GlobalUnlock(h);
        CloseClipboard();
        return false;
    }
    memcpy(text, src, cap * sizeof(WCHAR));
    GlobalUnlock(h);
    CloseClipboard();
    text[cap - 1] = 0;
    size_t wlen = wcslen(text);
    if (!st->headless) {
        char prev[200];
        char sbuf[160];
        clip_preview(text, wlen, prev);
        win_log(WIN_LOG_INFO, "clipboard: paste %Iu chars%s: \"%s\"",
                wlen, pos_suffix(st, sbuf, sizeof sbuf), prev);
    }

    /* UTF-16 -> internal bytes; lone surrogates (incl. the escape range)
     * become U+FFFD */
    uint8_t *bytes = (uint8_t *)malloc(wlen * 4u + 4u);
    if (!bytes) {
        brd_oom_report("malloc", "win_edit.paste.utf8", wlen * 4u + 4u, NULL);
        free(text);
        return false;
    }
    uint32_t n = 0;
    for (size_t k = 0; k < wlen; k++) {
        uint32_t cp = (uint32_t)text[k];
        if (cp >= 0xD800u && cp <= 0xDBFFu) {
            if (k + 1 < wlen && text[k + 1] >= 0xDC00u
                             && text[k + 1] <= 0xDFFFu) {
                cp = 0x10000u + ((cp - 0xD800u) << 10)
                   + (uint32_t)(text[k + 1] - 0xDC00u);
                k++;
            } else {
                cp = 0xFFFDu;
            }
        } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
            cp = 0xFFFDu;
        }
        int nw = brd_sesc_put_cp(bytes + n, cp);
        n += nw > 0 ? (uint32_t)nw
                    : (uint32_t)brd_sesc_put_cp(bytes + n, 0xFFFDu);
    }
    free(text);
    *out_bytes = bytes;
    *out_len   = n;
    return true;
}

/* Split internal bytes into paste lines: a plain CR/LF byte scan (UTF-8
 * keeps 0x0D/0x0A bytes only inside line breaks). Returns the segment
 * count; fills seg when non-NULL (must hold the counted number). */
static uint32_t paste_segments(const uint8_t *bytes, uint32_t n,
                               struct PasteSeg *seg)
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
 * own EOL marker, the last one BRD_EOL_NONE. NULL on OOM. */
static uint8_t *paste_blob_build(const struct PasteSeg *seg, uint32_t nseg,
                                 const uint8_t *bytes, BrdEol eol,
                                 uint32_t *out_len)
{
    uint32_t len = 4;
    for (uint32_t s = 0; s < nseg; s++)
        len += 5 + seg[s].len;
    uint8_t *blob = (uint8_t *)malloc(len);
    if (!blob) {
        brd_oom_report("malloc", "win_edit.paste.blob", len, NULL);
        return NULL;
    }
    uint8_t *p = blob;
    *p++ = (uint8_t)nseg;
    *p++ = (uint8_t)(nseg >> 8);
    *p++ = (uint8_t)(nseg >> 16);
    *p++ = (uint8_t)(nseg >> 24);
    for (uint32_t s = 0; s < nseg; s++) {
        uint32_t sl = seg[s].len;
        *p++ = (uint8_t)sl;
        *p++ = (uint8_t)(sl >> 8);
        *p++ = (uint8_t)(sl >> 16);
        *p++ = (uint8_t)(sl >> 24);
        if (sl) memcpy(p, bytes + seg[s].off, sl);
        p += sl;
        *p++ = (s + 1 < nseg) ? (uint8_t)eol : (uint8_t)BRD_EOL_NONE;
    }
    *out_len = len;
    return blob;
}

static void cmd_paste(EditState *st)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    uint8_t *bytes = NULL;
    uint32_t n = 0;
    if (!paste_source_bytes(st, &bytes, &n)) return;

    /* An empty clip with nothing selected has nothing to paste; a bulk
     * insert of zero bytes would leave a zero-length undo op behind. */
    if (n == 0 && !v->has_selection) {
        free(bytes);
        return;
    }

    uint32_t nseg = 0;
    struct PasteSeg *seg = NULL;
    if (n > 0) {
        nseg = paste_segments(bytes, n, NULL);
        seg = (struct PasteSeg *)malloc((size_t)nseg * sizeof *seg);
        if (!seg) {
            brd_oom_report("malloc", "win_edit.paste.segments",
                           (size_t)nseg * sizeof *seg, NULL);
            free(bytes);
            return;
        }
        paste_segments(bytes, n, seg);
    }

    BrdOpSelSnap pre = sel_snap_of(st);   /* before drop_block */
    drop_block(st);

    int row = v->caret_row, col = v->caret_col;
    int sr0, sc0, sr1, sc1;
    bool had_sel = v->has_selection;
    if (had_sel) stream_sel_to_range(v, &sr0, &sc0, &sr1, &sc1);
    else         sr0 = row, sc0 = col, sr1 = row, sc1 = col;

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_begin_group_range(doc, sr0, sc0, sr1, sc1, true, &pre);
    if (had_sel) delete_selection_ops(st);
    row = v->caret_row;
    col = v->caret_col;
    nr = row;
    nc = col;

    /* One bulk insert op: a split per clip line copied the whole remaining
     * tail of a huge line into a fresh pool block every time (a 26 KB
     * paste into a 2.3 MB line was enough to exhaust the pool). */
    bool inserted = false;
    if (n > 0) {
        uint32_t blob_len = 0;
        uint8_t *blob = paste_blob_build(seg, nseg, bytes, doc->paste_eol,
                                         &blob_len);
        if (blob) {
            inserted = brd_doc_insert_block(doc, row, (uint32_t)col, blob,
                                            blob_len, &ei, &nr, &nc);
            if (!inserted) nr = row, nc = col;
            free(blob);
        }
    }
    brd_doc_end_group(doc);

    free(seg);
    free(bytes);
    if (had_sel) {
        BrdEditInfo rdel = range_ei(sr0, sc0, sr1, sc1, false);
        wrap_note_edit(st, &rdel);
    }
    if (inserted) {
        BrdEditInfo rins = range_ei(row, col, nr, nc, true);
        wrap_note_edit(st, &rins);
    }
    after_edit(st, nr, nc);
    if (had_sel) notify_range_changed(st, sr0, sc0, sr1, sc1, false);
    if (inserted)
        notify_range_changed(st, row, col, nr, nc, true);
}

/* ── movement ──────────────────────────────────────────────────────── */

static int line_len_of(EditState *st, int row)
{
    BrdView *v = &st->view;
    if (row < 0 || row >= v->doc->line_count) return 0;
    return (int)brd_doc_line_len(v->doc, row);
}

/* Word run boundaries need the line's bytes fresh off the doc. */
static void word_move(EditState *st, int dir, int *row, int *col)
{
    BrdView *v = &st->view;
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

static void exec_block_move(EditState *st, WinEditCmd cmd, bool extend);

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
    BrdView *v = &st->view;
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

static void exec_move(EditState *st, WinEditCmd cmd, bool extend)
{
    BrdView *v = &st->view;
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

    if (extend && !v->has_selection) {
        st->anchor_row = v->caret_row;
        st->anchor_col = v->caret_col;
    }

    int row = v->caret_row, col = v->caret_col;
    bool vertical = false, bound_jump = false;
    bool moved = false;

    switch (cmd) {
    case BRED4CMD_CHAR_LEFT:
        if (wrap_on(st) && col > 0) {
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
        if (col < len && wrap_on(st)) {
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
            int c = col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != 0) { col = 0; bound_jump = true; }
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
            c = col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != line_len_of(st, row)) {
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
            c = col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != 0) { col = 0; bound_jump = true; }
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
            c = col_of_cell(st, row, st->goal_cell);
            if (c >= 0) col = c;
        } else if (col != line_len_of(st, row)) {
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
            int c = col_of_cell(st, row, st->goal_cell);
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

    if (extend) {
        brd_view_set_stream(v, st->anchor_row, st->anchor_col, row, col);
        if (!vertical || bound_jump) goal_of_caret(st);
    }
    set_caret(st, row, col, !vertical || bound_jump);
    finish_caret(st);
}

/* ── block commands (Shift+Alt+arrows, Alt+drag) ───────────────────── */

static void exec_block_move(EditState *st, WinEditCmd cmd, bool extend)
{
    BrdView *v = &st->view;
    (void)extend;
    if (!v->doc) return;
    if (wrap_on(st)) return;   /* block selection is unavailable under wrap */

    int row = v->caret_row;
    int32_t cell = v->caret_cell >= 0
        ? v->caret_cell
        : (int32_t)brd_grid_cell_of_col(v->doc, row, (uint32_t)v->caret_col);

    if (v->sel_mode != BRD_SEL_BLOCK) {
        st->banchor_row  = row;
        st->banchor_cell = cell;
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
    if (cell < 0) cell = 0;
    brd_view_set_block(v, st->banchor_row, st->banchor_cell, row, cell);
    block_set_active(st, row, cell);
    finish_caret(st);
}

/* ── command execution ─────────────────────────────────────────────── */

static void exec_find_escape(EditState *st, int dir)
{
    if (!st->view.doc) return;
    int out_row = 0;
    uint32_t out_col = 0;
    if (!brd_doc_find_escape(st->view.doc, st->view.caret_row,
                             (uint32_t)st->view.caret_col, dir,
                             &out_row, &out_col)) {
        win_toast_show(L"No undecodable byte found.");
        return;
    }

    drop_block(st);
    brd_view_clear_selection(&st->view);
    st->anchor_row = out_row;
    st->anchor_col = (int)out_col;
    st->banchor_row = out_row;
    st->banchor_cell = brd_grid_cell_of_col(st->view.doc, out_row, out_col);
    set_caret(st, out_row, (int)out_col, true);
    finish_caret(st);
}

static void edit_exec(EditState *st, WinEditCmd cmd, bool extend)
{
    switch (cmd) {
    case BRED4CMD_CHAR_LEFT:
    case BRED4CMD_CHAR_RIGHT:
    case BRED4CMD_WORD_LEFT:
    case BRED4CMD_WORD_RIGHT:
    case BRED4CMD_LINE_UP:
    case BRED4CMD_LINE_DOWN:
    case BRED4CMD_PAGE_UP:
    case BRED4CMD_PAGE_DOWN:
    case BRED4CMD_LINE_START:
    case BRED4CMD_LINE_END:
    case BRED4CMD_DOC_START:
    case BRED4CMD_DOC_END:
    case BRED4CMD_SCREEN_TOP:
    case BRED4CMD_SCREEN_BOTTOM:
        exec_move(st, cmd, extend);
        return;
    case BRED4CMD_NEXT_UNDECODABLE:
        exec_find_escape(st, +1);
        return;
    case BRED4CMD_PREV_UNDECODABLE:
        exec_find_escape(st, -1);
        return;
    case BRED4CMD_BLOCK_CHAR_LEFT:
    case BRED4CMD_BLOCK_CHAR_RIGHT:
    case BRED4CMD_BLOCK_LINE_UP:
    case BRED4CMD_BLOCK_LINE_DOWN:
        exec_block_move(st, cmd, extend);
        return;
    case BRED4CMD_DELETE_BACK:
        backspace(st);
        return;
    case BRED4CMD_DELETE_FWD:
        delete_fwd(st);
        return;
    case BRED4CMD_DELETE_LINE:
        delete_line(st);
        return;
    case BRED4CMD_DELETE_WORD_BACK:
        delete_word(st, false);
        return;
    case BRED4CMD_DELETE_WORD_FWD:
        delete_word(st, true);
        return;
    case BRED4CMD_UNDO:
        undo_redo(st, false);
        return;
    case BRED4CMD_REDO:
        undo_redo(st, true);
        return;
    case BRED4CMD_SELECT_ALL: {
        BrdView *v = &st->view;
        if (!v->doc) return;
        drop_block(st);
        st->anchor_row = 0;
        st->anchor_col = 0;
        /* everything including the file's final EOL: the trailing empty
         * line is part of the document (as in VS Code) */
        int last = v->doc->line_count - 1;
        brd_view_set_stream(v, 0, 0, last, line_len_of(st, last));
        set_caret(st, last, line_len_of(st, last), true);
        finish_caret(st);
        return;
    }
    case BRED4CMD_CLEAR_SELECTION:
        brd_view_clear_selection(&st->view);
        InvalidateRect(st->self, NULL, FALSE);
        return;
    case BRED4CMD_OUTDENT:
        indent_lines(st, true);
        return;
    case BRED4CMD_TOGGLE_OVERWRITE:
        st->view.overwrite = !st->view.overwrite;
        brd_doc_undo_seal(st->view.doc);
        kill_seal(st);
        restart_blink(st);
        InvalidateRect(st->self, NULL, FALSE);
        win_log(WIN_LOG_INFO, "overwrite: %d", (int)st->view.overwrite);
        return;
    case BRED4CMD_TOGGLE_INVISIBLES:
        /* window-wide like wrap: the parent applies it to every pane */
        SendMessageW(GetParent(st->self), BRED4WM_SET_INVIS,
                     (WPARAM)(st->view.show_invisibles ? FALSE : TRUE), 0);
        return;
    case BRED4CMD_TOGGLE_CROSSHAIR:
        st->view.show_crosshair = !st->view.show_crosshair;
        InvalidateRect(st->self, NULL, FALSE);
        win_log(WIN_LOG_INFO, "crosshair: %d", (int)st->view.show_crosshair);
        return;
    case BRED4CMD_TOGGLE_WRAP:
        /* the toggle is window-wide: the parent applies the new state to
         * every pane, each keeping its own width-dependent layout */
        SendMessageW(GetParent(st->self), BRED4WM_SET_WRAP,
                     (WPARAM)(wrap_on(st) ? FALSE : TRUE), 0);
        return;
    case BRED4CMD_TOGGLE_SPLIT:
        SendMessageW(GetParent(st->self), BRED4WM_TOGGLE_SPLIT, 0, 0);
        return;
    case BRED4CMD_FOCUS_NEXT_PANE:
        SendMessageW(GetParent(st->self), BRED4WM_FOCUS_NEXT_PANE, 0, 0);
        return;
    case BRED4CMD_COPY:
        cmd_copy(st, false);
        return;
    case BRED4CMD_CUT:
        cmd_copy(st, true);
        return;
    case BRED4CMD_PASTE:
        cmd_paste(st);
        return;
    case BRED4CMD_SCROLL_LINE_UP:
        scroll_to_rows(st, st->view.v_scroll - 1);
        return;
    case BRED4CMD_SCROLL_LINE_DOWN:
        scroll_to_rows(st, st->view.v_scroll + 1);
        return;
    case BRED4CMD_SCROLL_PAGE_UP:
        scroll_to_rows(st, st->view.v_scroll - visible_rows(st));
        return;
    case BRED4CMD_SCROLL_PAGE_DOWN:
        scroll_to_rows(st, st->view.v_scroll + visible_rows(st));
        return;
    case BRED4CMD_SCROLL_CHAR_LEFT:
        scroll_to_cells(st, st->view.h_scroll - 1);
        return;
    case BRED4CMD_SCROLL_CHAR_RIGHT:
        scroll_to_cells(st, st->view.h_scroll + 1);
        return;
    default:
        return;
    }
}

static const struct { UINT vk; WORD mods; WinEditCmd cmd; } k_hotkeys[] = {
    { 'Z', HKMOD_CTRL | HKMOD_SHIFT, BRED4CMD_REDO },
    { 'Z', HKMOD_CTRL,               BRED4CMD_UNDO },
    { VK_BACK, HKMOD_ALT | HKMOD_SHIFT, BRED4CMD_REDO },
    { VK_BACK, HKMOD_ALT,               BRED4CMD_UNDO },
    { 'Y', HKMOD_CTRL,               BRED4CMD_DELETE_LINE },
    { 'A', HKMOD_CTRL,               BRED4CMD_SELECT_ALL },
    { 'C', HKMOD_CTRL,               BRED4CMD_COPY },
    { 'X', HKMOD_CTRL,               BRED4CMD_CUT },
    { 'V', HKMOD_CTRL,               BRED4CMD_PASTE },
    { VK_DELETE, HKMOD_SHIFT,        BRED4CMD_CUT },
    { VK_INSERT, HKMOD_CTRL,         BRED4CMD_COPY },
    { VK_INSERT, HKMOD_SHIFT,        BRED4CMD_PASTE },
    { VK_ESCAPE, 0,                  BRED4CMD_CLEAR_SELECTION },
    { VK_INSERT, 0,                  BRED4CMD_TOGGLE_OVERWRITE },
    { '8', HKMOD_CTRL,               BRED4CMD_TOGGLE_INVISIBLES },
    { '9', HKMOD_CTRL,               BRED4CMD_TOGGLE_CROSSHAIR },
    { 'Z', HKMOD_ALT,                BRED4CMD_TOGGLE_WRAP },
    { VK_BACK, 0,                    BRED4CMD_DELETE_BACK },
    { VK_BACK, HKMOD_CTRL,           BRED4CMD_DELETE_WORD_BACK },
    { VK_DELETE, HKMOD_CTRL,         BRED4CMD_DELETE_WORD_FWD },
    { VK_DELETE, 0,                  BRED4CMD_DELETE_FWD },
    { VK_LEFT,  HKMOD_ALT,           BRED4CMD_SCROLL_CHAR_LEFT },
    { VK_RIGHT, HKMOD_ALT,           BRED4CMD_SCROLL_CHAR_RIGHT },
    { VK_UP,    HKMOD_ALT,           BRED4CMD_SCROLL_LINE_UP },
    { VK_DOWN,  HKMOD_ALT,           BRED4CMD_SCROLL_LINE_DOWN },
    { VK_UP,    HKMOD_ALT | HKMOD_SHIFT, BRED4CMD_BLOCK_LINE_UP },
    { VK_DOWN,  HKMOD_ALT | HKMOD_SHIFT, BRED4CMD_BLOCK_LINE_DOWN },
    { VK_LEFT,  HKMOD_ALT | HKMOD_SHIFT, BRED4CMD_BLOCK_CHAR_LEFT },
    { VK_RIGHT, HKMOD_ALT | HKMOD_SHIFT, BRED4CMD_BLOCK_CHAR_RIGHT },
    { VK_UP,    HKMOD_CTRL,          BRED4CMD_SCROLL_LINE_UP },
    { VK_DOWN,  HKMOD_CTRL,          BRED4CMD_SCROLL_LINE_DOWN },
    { VK_PRIOR, HKMOD_ALT,           BRED4CMD_SCROLL_PAGE_UP },
    { VK_NEXT,  HKMOD_ALT,           BRED4CMD_SCROLL_PAGE_DOWN },
    { VK_PRIOR, HKMOD_CTRL,          BRED4CMD_SCREEN_TOP },
    { VK_NEXT,  HKMOD_CTRL,          BRED4CMD_SCREEN_BOTTOM },
    { VK_LEFT,  HKMOD_CTRL,          BRED4CMD_WORD_LEFT },
    { VK_RIGHT, HKMOD_CTRL,          BRED4CMD_WORD_RIGHT },
    { VK_LEFT,  0,                   BRED4CMD_CHAR_LEFT },
    { VK_RIGHT, 0,                   BRED4CMD_CHAR_RIGHT },
    { VK_UP,    0,                   BRED4CMD_LINE_UP },
    { VK_DOWN,  0,                   BRED4CMD_LINE_DOWN },
    { VK_PRIOR, 0,                   BRED4CMD_PAGE_UP },
    { VK_NEXT,  0,                   BRED4CMD_PAGE_DOWN },
    { VK_HOME,  HKMOD_CTRL,          BRED4CMD_DOC_START },
    { VK_HOME,  0,                   BRED4CMD_LINE_START },
    { VK_END,   HKMOD_CTRL,          BRED4CMD_DOC_END },
    { VK_END,   0,                   BRED4CMD_LINE_END },
    { VK_DIVIDE, HKMOD_CTRL,         BRED4CMD_TOGGLE_SPLIT },
    { VK_F6, 0,                      BRED4CMD_FOCUS_NEXT_PANE },
};

static const char *hotkey_name(UINT vk)
{
    static char buf[5] = "vk";
    switch (vk) {
    case VK_BACK:   return "Back";
    case VK_TAB:    return "Tab";
    case VK_RETURN: return "Enter";
    case VK_ESCAPE: return "Esc";
    case VK_INSERT: return "Ins";
    case VK_DELETE: return "Del";
    case VK_LEFT:   return "Left";
    case VK_RIGHT:  return "Right";
    case VK_UP:     return "Up";
    case VK_DOWN:   return "Down";
    case VK_PRIOR:  return "PgUp";
    case VK_NEXT:   return "PgDn";
    case VK_HOME:   return "Home";
    case VK_END:    return "End";
    default:
        if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) {
            buf[2] = (char)vk;
            buf[3] = '\0';
            return buf;
        }
        buf[2] = "0123456789ABCDEF"[(vk >> 4) & 15];
        buf[3] = "0123456789ABCDEF"[vk & 15];
        buf[4] = '\0';
        return buf;
    }
}

static bool exec_hotkey(EditState *st, UINT vk, bool ctrl, bool alt, bool shift)
{
    /* exact pass (Alt+Shift+Backspace), then a shift-blind pass so
     * Shift-only stays the uniform "extend" modifier */
    WORD with_shift = (WORD)((ctrl ? HKMOD_CTRL : 0)
                           | (alt ? HKMOD_ALT : 0)
                           | (shift ? HKMOD_SHIFT : 0));
    WORD no_shift   = with_shift & (WORD)~HKMOD_SHIFT;
    for (int pass = 0; pass < 2; pass++) {
        WORD want = pass == 0 ? with_shift : no_shift;
        for (size_t i = 0; i < sizeof(k_hotkeys) / sizeof(k_hotkeys[0]); i++)
            if (k_hotkeys[i].vk == vk && k_hotkeys[i].mods == want) {
                edit_exec(st, k_hotkeys[i].cmd, shift && pass == 1);
                if (!st->headless) {
                    char sbuf[160];
                    win_log(WIN_LOG_INFO, "key: %s%s%s%s%s",
                            ctrl ? "Ctrl+" : "", alt ? "Alt+" : "",
                            shift ? "Shift+" : "", hotkey_name(vk),
                            pos_suffix(st, sbuf, sizeof sbuf));
                }
                return true;
            }
        if (!shift) break;
    }
    return false;
}

/* ── mouse ─────────────────────────────────────────────────────────── */

static void pixel_to_point(EditState *st, int x, int y, int *row, int *col)
{
    BrdView *v = &st->view;
    float cw, lh, pl, pt, pr;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);

    if (wrap_on(st)) {
        int64_t total = (int64_t)brd_wrap_total_rows(v->wrap_state);
        int64_t vr = (int64_t)v->v_scroll
                   + (int64_t)(((float)y - pt) / lh);
        int64_t rmax = (int64_t)v->v_scroll + visible_rows(st) - 1;
        if (vr > rmax) vr = rmax;
        if (vr < v->v_scroll) vr = v->v_scroll;
        if (total > 0 && vr >= total) vr = total - 1;

        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(v->wrap_state, v->doc, vr, &wr)) {
            *row = v->caret_row;
            *col = v->caret_col;
            return;
        }
        int c = st->vt->pixel_to_col_slice(st->renderer, v, wr.line,
                                           vr < 0 ? 0u : (uint32_t)vr,
                                           wr.start_cell,
                                           wr.end_cell - wr.start_cell,
                                           wr.start_byte, wr.end_byte,
                                           text_area_x(st, (float)x));
        uint32_t cc = c > 0 ? (uint32_t)c : 0u;
        if (cc < wr.start_byte) cc = wr.start_byte;
        if (cc > wr.end_byte)   cc = wr.end_byte;
        /* a click past the row's content means "the end of this row" */
        float local = text_area_x(st, (float)x) - pl;
        float row_w = (float)(wr.end_cell - wr.start_cell) * cw;
        v->caret_affinity = local >= row_w - 0.5f
            ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
        *row = wr.line;
        *col = (int)cc;
        return;
    }

    int r = v->v_scroll + (int)(((float)y - pt) / lh);
    int rmax = v->v_scroll + visible_rows(st) - 1;
    if (r > rmax) r = rmax;
    if (r < v->v_scroll) r = v->v_scroll;
    if (r >= v->doc->line_count)
        r = v->doc->line_count - 1;   /* below the document: the trailing line */
    *row = r;
    *col = st->vt->pixel_to_col(st->renderer, v, r, text_area_x(st, (float)x));
}

static void drag_update(EditState *st, int x, int y)
{
    BrdView *v = &st->view;
    if (!v->doc) return;

    int row, col;
    pixel_to_point(st, x, y, &row, &col);

    if (st->drag_block) {
        block_set_active(st, row, (int32_t)cell_of_client_x(st, (float)x));
        brd_view_set_block(v, st->banchor_row, st->banchor_cell,
                           row, v->caret_cell);
    } else {
        if (st->word_drag) {
            int len = line_len_of(st, row);
            int arow = st->anchor_row;
            uint32_t a_col = (uint32_t)st->anchor_col;
            BrdLineBytes lb = brd_doc_line_bytes(v->doc, row);
            if (row == arow && lb.ptr) {
                uint32_t lo = st->anchor_col <= col
                    ? a_col : (uint32_t)col;
                uint32_t s, e;
                brd_word_expand(lb.ptr, lb.len, lo, &s, &e);
                if (st->anchor_col <= col) col = (int)e;
                else                       col = (int)s;
                (void)len;
            }
        }
        v->caret_row = row;
        v->caret_col = col;
        v->caret_cell = -1;
        goal_of_caret(st);
        brd_view_set_stream(v, st->anchor_row, st->anchor_col, row, col);
    }
    restart_blink(st);
    InvalidateRect(st->self, NULL, FALSE);
    SendMessageW(GetParent(st->self), BRED4WM_CARET,
                 (WPARAM)st->self, 0);
}

static void autoscroll_arm(EditState *st, int x, int y)
{
    float cw, lh, pl, pt, pr;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);
    RECT rc;
    GetClientRect(st->self, &rc);
    bool was_active = st->autoscroll_dir || st->autoscroll_dir_x;

    int dir = 0;
    if (y < (int)pt) dir = -1;
    else if (y > (int)(pt + (float)visible_rows(st) * lh)) dir = +1;
    if (st->autoscroll_dir != dir) {
        st->autoscroll_dir = dir;
        st->autoscroll_frac = 0.0;
        QueryPerformanceCounter(&st->autoscroll_last);
        st->autoscroll_since = st->autoscroll_last;
    }

    int dir_x = 0;
    if (x < (int)pl) dir_x = -1;
    else if (x > (int)((float)rc.right - pr)) dir_x = +1;
    /* wrap has a horizontal range only below the width floor */
    if (wrap_on(st) && max_scroll_h(st) == 0) dir_x = 0;
    if (st->autoscroll_dir_x != dir_x) {
        st->autoscroll_dir_x = dir_x;
        st->autoscroll_frac_x = 0.0;
        QueryPerformanceCounter(&st->autoscroll_last_x);
        st->autoscroll_since_x = st->autoscroll_last_x;
    }

    if (!was_active && (dir || dir_x))
        SetTimer(st->self, TIMER_AUTOSCROLL, AUTOSCROLL_MS, NULL);
    else if (was_active && !dir && !dir_x)
        KillTimer(st->self, TIMER_AUTOSCROLL);
}

static double autoscroll_frac_step(double frac, const LARGE_INTEGER *last,
                                   const LARGE_INTEGER *since,
                                   const LARGE_INTEGER *now,
                                   const LARGE_INTEGER *freq)
{
    double dt   = (double)(now->QuadPart - last->QuadPart)
                / (double)freq->QuadPart;
    double hold = (double)(now->QuadPart - since->QuadPart)
                / (double)freq->QuadPart;
    double ramp = hold < AUTOSCROLL_RAMP_MS / 1000.0
                ? hold / (AUTOSCROLL_RAMP_MS / 1000.0) : 1.0;
    return frac + (AUTOSCROLL_RATE_BASE
                 + (AUTOSCROLL_RATE_MAX - AUTOSCROLL_RATE_BASE) * ramp) * dt;
}

static void autoscroll_drive(EditState *st)
{
    if (!st->dragging || !st->view.doc
        || (!st->autoscroll_dir && !st->autoscroll_dir_x)) {
        KillTimer(st->self, TIMER_AUTOSCROLL);
        st->autoscroll_dir = 0;
        st->autoscroll_dir_x = 0;
        return;
    }
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    bool moved = false;

    if (st->autoscroll_dir) {
        st->autoscroll_frac = autoscroll_frac_step(st->autoscroll_frac,
            &st->autoscroll_last, &st->autoscroll_since, &now, &freq);
        if (st->autoscroll_frac >= 1.0) {
            int32_t rows = (int32_t)st->autoscroll_frac;
            st->autoscroll_frac -= (double)rows;
            scroll_to_rows(st, st->view.v_scroll + st->autoscroll_dir * rows);
            st->autoscroll_last = now;
            moved = true;
        }
    }

    if (st->autoscroll_dir_x) {
        st->autoscroll_frac_x = autoscroll_frac_step(st->autoscroll_frac_x,
            &st->autoscroll_last_x, &st->autoscroll_since_x, &now, &freq);
        if (st->autoscroll_frac_x >= 1.0) {
            int32_t cells = (int32_t)st->autoscroll_frac_x;
            st->autoscroll_frac_x -= (double)cells;
            scroll_to_cells(st, st->view.h_scroll + st->autoscroll_dir_x * cells);
            st->autoscroll_last_x = now;
            moved = true;
        }
    }

    /* the same cursor position maps to a new point after scrolling */
    if (moved)
        drag_update(st, st->last_cursor.x, st->last_cursor.y);
}

static void drag_end(EditState *st)
{
    st->dragging       = false;
    st->word_drag      = false;
    st->drag_block     = false;
    st->autoscroll_dir = 0;
    st->autoscroll_dir_x = 0;
    KillTimer(st->self, TIMER_AUTOSCROLL);
}

/* ── timers ────────────────────────────────────────────────────────── */

static void scan_step_timer(EditState *st)
{
    BrdDoc *doc = st->view.doc;
    if (!doc) return;

    LARGE_INTEGER f0, t0;
    QueryPerformanceCounter(&t0);
    QueryPerformanceFrequency(&f0);

    if (doc->max_scan_active) {
        bool done = false;
        while (!done) {
            brd_doc_max_cells_scan_step(doc, SCAN_STEP_ROWS, &done);
            LARGE_INTEGER t1;
            QueryPerformanceCounter(&t1);
            if ((double)(t1.QuadPart - t0.QuadPart) / (double)f0.QuadPart
                > SCAN_BUDGET_MS)
                break;
        }
        if (!doc->max_scan_active) {   /* pass published */
            clamp_scroll(st);
            update_scrollbar(st);
            SendMessageW(GetParent(st->self), BRED4WM_SCAN_PUBLISHED,
                         (WPARAM)st->self, 0);
            InvalidateRect(st->self, NULL, FALSE);
        }
    }

    if (!wrap_on(st) || st->wrap_scan_idle) return;

    /* a viewport move outside the reflow makes the old anchor stale;
     * re-pin before the sums change under it */
    if (st->wrap_anchor && st->view.v_scroll != st->wrap_anchor_vrow)
        wrap_anchor_reseat(st);

    int32_t v_before = st->view.v_scroll;
    bool any = false;
    for (;;) {
        bool done = false;
        if (!brd_wrap_scan_step(st->view.wrap_state, doc, SCAN_STEP_ROWS,
                                &done))
            break;
        any = true;
        if (done) {
            /* a full pass converted every estimate: totals are honest */
            st->wrap_scan_idle = true;
            break;
        }
        LARGE_INTEGER t1;
        QueryPerformanceCounter(&t1);
        if ((double)(t1.QuadPart - t0.QuadPart) / (double)f0.QuadPart
            > SCAN_BUDGET_MS)
            break;
    }
    if (any) {
        /* the totals moved: the thumb converges to the honest share;
         * visible rows are measured synchronously, so repaint only when
         * the clamp moved the view. A moving anchor keeps the same
         * content at a new row number and needs no repaint. */
        bool anchored = st->wrap_anchor;
        if (anchored) wrap_anchor_apply(st);
        int32_t v_set = st->view.v_scroll;
        clamp_scroll(st);
        update_scrollbar(st);
        if (st->view.v_scroll != v_set
            || (!anchored && st->view.v_scroll != v_before))
            InvalidateRect(st->self, NULL, FALSE);
        if (st->wrap_scan_idle) wrap_anchor_clear(st);
    }
}

static int row_from_cursor(EditState *st, int y)
{
    float cw, lh, pl, pt, pr;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);
    int r = st->view.v_scroll + (int)(((float)y - pt) / lh);
    if (r < 0) r = 0;
    if (r >= st->view.doc->line_count) r = st->view.doc->line_count - 1;
    return r;
}

static LRESULT CALLBACK edit_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    EditState *st = (EditState *)GetWindowLongPtrW(wnd, GWLP_USERDATA);
    if (st && st->preview) {
        /* preview pane: render only — the open dialog shows a static
         * page, no input of any kind reaches the document */
        switch (msg) {
        case WM_CHAR: case WM_UNICHAR: case WM_IME_CHAR:
        case WM_KEYDOWN: case WM_KEYUP:
        case WM_SYSKEYDOWN: case WM_SYSKEYUP: case WM_SYSCHAR:
        case WM_LBUTTONDOWN: case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK: case WM_MOUSEMOVE:
        case WM_CAPTURECHANGED:
        case WM_MOUSEWHEEL: case WM_VSCROLL: case WM_HSCROLL:
            return 0;
        case WM_SETFOCUS:
            st->has_focus = true;
            InvalidateRect(wnd, NULL, FALSE);
            return 0;
        case WM_KILLFOCUS:
            st->has_focus = false;
            return 0;
        case WM_TIMER:
            if (wp == TIMER_SCAN) scan_step_timer(st);
            return 0;   /* blink/autoscroll timers are never armed */
        }
        /* paint, size, dpi, doc-apply run through the main switch */
    }
    switch (msg) {
    case WM_NCCREATE:
        st = (EditState *)calloc(1, sizeof(EditState));
        if (!st) return FALSE;
        st->vt   = win_edit_renderer_d2d();
        st->self = wnd;
#ifdef _DEBUG
        st->view.show_invisibles = true;
        st->view.show_crosshair  = true;
#endif
        SetWindowLongPtrW(wnd, GWLP_USERDATA, (LONG_PTR)st);
        return TRUE;

    case WM_NCDESTROY:
        if (st) {
            if (st->renderer) st->vt->destroy(st->renderer);
            brd_wrap_destroy(st->wrap_layout);
            free(st);
        }
        SetWindowLongPtrW(wnd, GWLP_USERDATA, 0);
        return 0;

    case WM_CREATE:
        st->renderer = st->vt->create(wnd, window_dpi(wnd));
        if (!st->renderer) return -1;
        SetTimer(wnd, TIMER_SCAN, SCAN_INTERVAL_MS, NULL);
        return 0;

    case WM_DESTROY:
        KillTimer(wnd, TIMER_BLINK);
        KillTimer(wnd, TIMER_UNDO_SEAL);
        KillTimer(wnd, TIMER_SCAN);
        KillTimer(wnd, TIMER_AUTOSCROLL);
        return 0;

    case WM_DROPFILES:
        /* the top-level window owns the open flow and DragFinish */
        return SendMessageW(GetParent(wnd), WM_DROPFILES, wp, lp);

    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(wnd, &ps);
        if (st->renderer && st->view.doc)
            st->vt->draw(st->renderer, wnd, &st->view);
        EndPaint(wnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE: {
        if (st->renderer)
            st->vt->resize(st->renderer, LOWORD(lp), HIWORD(lp));
        uint32_t sync = wrap_sync_layout(st);
        clamp_scroll(st);
        /* a reflow keeps the viewport content; do not yank it back to a
         * caret the user had scrolled out of view. The same-width WM_SIZE
         * that follows the reflow must not reveal either: the layout is
         * still converging and the reveal would be estimate-based. */
        bool width_changed = (sync & WRAP_SYNC_WIDTH_CHANGED) != 0;
        bool may_reveal = width_changed
            ? (sync & WRAP_SYNC_CARET_VISIBLE) != 0
            : !st->wrap_anchor;
        if (st->has_focus && may_reveal)
            ensure_caret_visible(st);
        update_scrollbar(st);
        InvalidateRect(wnd, NULL, FALSE);
        return 0;
    }

    case WM_VSCROLL: {
        if (!st->view.doc) break;
        int32_t vp = visible_rows(st);
        int32_t target = st->view.v_scroll;
        switch (LOWORD(wp)) {
        case SB_LINEUP:      target--; break;
        case SB_LINEDOWN:    target++; break;
        case SB_PAGEUP:      target -= vp; break;
        case SB_PAGEDOWN:    target += vp; break;
        case SB_TOP:         target = 0; break;
        case SB_BOTTOM:      target = wrap_on(st) ? INT32_MAX
                                                   : st->view.doc->line_count;
                             break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: {
            /* HIWORD(lp) is 16-bit — thumb tracking must go through
             * GetScrollInfo(SIF_TRACKPOS) */
            SCROLLINFO si = { .cbSize = sizeof(si), .fMask = SIF_TRACKPOS };
            GetScrollInfo(wnd, SB_VERT, &si);
            target = si.nTrackPos;
            break;
        }
        default:
            return 0;
        }
        scroll_to_rows(st, target);
        return 0;
    }

    case WM_HSCROLL: {
        if (!st->view.doc) break;
        int32_t vp = visible_cells(st);
        int32_t target = st->view.h_scroll;
        switch (LOWORD(wp)) {
        case SB_LINELEFT:    target--; break;
        case SB_LINERIGHT:   target++; break;
        case SB_PAGELEFT:    target -= vp; break;
        case SB_PAGERIGHT:   target += vp; break;
        case SB_LEFT:        target = 0; break;
        case SB_RIGHT:       target = wrap_on(st)
                                    ? (int32_t)brd_wrap_width(st->view.wrap_state)
                                    : (int32_t)st->view.doc->max_cells;
                             break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: {
            SCROLLINFO si = { .cbSize = sizeof(si), .fMask = SIF_TRACKPOS };
            GetScrollInfo(wnd, SB_HORZ, &si);
            target = si.nTrackPos;
            break;
        }
        default:
            return 0;
        }
        scroll_to_cells(st, target);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        if (!st->view.doc) break;
        int delta = (int)(short)HIWORD(wp);
        /* wheel messages carry their modifier flags in wParam */
        if (wp & MK_CONTROL) {
            st->wheel_zoom_acc += delta;
            int steps = st->wheel_zoom_acc / WHEEL_DELTA;
            st->wheel_zoom_acc -= steps * WHEEL_DELTA;
            if (steps && st->renderer) {
                st->vt->set_zoom(st->renderer, steps);
                wrap_sync_layout(st);
                clamp_scroll(st);
                update_scrollbar(st);
                ensure_caret_visible(st);
                InvalidateRect(wnd, NULL, FALSE);
            }
            return 0;
        }
        if ((wp & MK_SHIFT) && !(wp & MK_CONTROL)) {
            st->wheel_cells_acc += delta;
            int steps = st->wheel_cells_acc / WHEEL_DELTA;
            st->wheel_cells_acc -= steps * WHEEL_DELTA;
            if (steps) scroll_to_cells(st, st->view.h_scroll
                                         - steps * WHEEL_CELLS);
            return 0;
        }
        st->wheel_lines_acc += delta;
        int steps = st->wheel_lines_acc / WHEEL_DELTA;
        st->wheel_lines_acc -= steps * WHEEL_DELTA;
        if (!steps) return 0;
        UINT lines = WHEEL_LINES;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        if (lines == WHEEL_PAGESCROLL)
            scroll_to_rows(st, st->view.v_scroll - steps * visible_rows(st));
        else if (lines)
            scroll_to_rows(st, st->view.v_scroll
                             - steps * (int32_t)lines);
        return 0;
    }

    case WM_MOUSEACTIVATE:
        if (!st->app_active && st->view.has_selection) {
            /* VS Code rule: with a selection the activating click only
             * gives focus; without one the caret may follow the click */
            SetFocus(wnd);
            return MA_ACTIVATEANDEAT;
        }
        break;

    case WM_LBUTTONDOWN: {
        if (!st->view.doc || !st->renderer) break;
        SetFocus(wnd);
        int x = (int)(short)LOWORD(lp);
        int y = (int)(short)HIWORD(lp);
        bool shift = (wp & MK_SHIFT) != 0;
        bool alt   = GetKeyState(VK_MENU) < 0;   /* wParam carries no Alt */

        int row, col;
        pixel_to_point(st, x, y, &row, &col);
        BrdView *v = &st->view;

        if (shift) {
            if (!v->has_selection && v->sel_mode != BRD_SEL_BLOCK) {
                st->anchor_row = v->caret_row;
                st->anchor_col = v->caret_col;
            }
            st->dragging    = true;
            st->drag_block  = false;
            st->word_drag   = false;
            st->last_cursor.x = x;
            st->last_cursor.y = y;
            if (v->sel_mode == BRD_SEL_BLOCK) {
                block_set_active(st, row,
                                 (int32_t)cell_of_client_x(st, (float)x));
                brd_view_set_block(v, st->banchor_row, st->banchor_cell,
                                   row, v->caret_cell);
            } else {
                drag_update(st, x, y);
            }
        } else if (alt && !wrap_on(st)) {
            /* block selection under wrap is unavailable (Т12): Alt+click
             * falls through to a plain click */
            st->dragging      = true;
            st->drag_block    = true;
            st->word_drag     = false;
            st->last_cursor.x = x;
            st->last_cursor.y = y;
            brd_view_clear_selection(v);
            st->banchor_row  = row;
            st->banchor_cell = (int32_t)cell_of_client_x(st, (float)x);
            block_set_active(st, row, st->banchor_cell);
            brd_view_set_block(v, st->banchor_row, st->banchor_cell,
                               row, v->caret_cell);
        } else {
            brd_view_clear_selection(v);
            set_caret(st, row, col, true);
            st->anchor_row  = row;
            st->anchor_col  = col;
            st->banchor_row  = row;
            st->banchor_cell = (int32_t)cell_of_client_x(st, (float)x);
            st->dragging      = true;
            st->drag_block    = false;
            st->word_drag     = false;
            st->last_cursor.x = x;
            st->last_cursor.y = y;
        }
        if (st->dragging && !st->headless) SetCapture(wnd);
        autoscroll_arm(st, x, y);
        caret_changed(st);
        return 0;
    }

    case WM_MOUSEMOVE: {
        if (!st->dragging || !st->view.doc) break;
        int x = (int)(short)LOWORD(lp);
        int y = (int)(short)HIWORD(lp);
        st->last_cursor.x = x;
        st->last_cursor.y = y;
        autoscroll_arm(st, x, y);
        drag_update(st, x, y);
        autoscroll_drive(st);
        return 0;
    }

    case WM_LBUTTONUP:
        if (st->dragging) {
            st->dragging = false;      /* before ReleaseCapture: the
                                        * resulting WM_CAPTURECHANGED
                                        * must see no active drag */
            drag_end(st);
            if (!st->headless) ReleaseCapture();
        }
        return 0;

    case WM_CAPTURECHANGED:
        /* capture lost without a button-up (Alt+Tab, another window,
         * a dialog): abort the drag, keep the selection as-is */
        if (st->dragging) drag_end(st);
        return 0;

    case WM_LBUTTONDBLCLK: {
        if (!st->view.doc || !st->renderer) break;
        SetFocus(wnd);
        DWORD now = GetMessageTime();
        int x = (int)(short)LOWORD(lp);
        int y = (int)(short)HIWORD(lp);
        int row, col;
        pixel_to_point(st, x, y, &row, &col);
        BrdView *v = &st->view;

        if (st->last_dblclk
            && now - st->last_dblclk <= GetDoubleClickTime()
            && row == v->caret_row) {
            /* triple click: the whole logical row */
            brd_view_set_stream(v, row, 0, row, line_len_of(st, row));
            st->anchor_row = row;
            st->anchor_col = 0;
            st->word_drag  = false;
            st->dragging   = true;
            if (!st->headless) SetCapture(wnd);
            caret_changed(st);
            st->last_dblclk = now;
            return 0;
        }
        st->last_dblclk = now;

        BrdLineBytes lb = brd_doc_line_bytes(v->doc, row);
        uint32_t s = (uint32_t)col, e = (uint32_t)col;
        if (lb.ptr) brd_word_expand(lb.ptr, lb.len, (uint32_t)col, &s, &e);
        brd_view_set_stream(v, row, (int)s, row, (int)e);
        st->anchor_row = row;
        st->anchor_col = (int)s;
        st->dragging   = true;
        st->word_drag  = true;
        st->drag_block = false;
        if (!st->headless) SetCapture(wnd);

        set_caret(st, row, (int)e, true);
        caret_changed(st);
        return 0;
    }

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        if (!st->view.doc) break;
        UINT vk = (UINT)wp;
        bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool alt   = (GetKeyState(VK_MENU) & 0x8000) != 0
                   || (lp & KF_ALTDOWN) != 0;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (exec_hotkey(st, vk, ctrl, alt, shift)) return 0;
        break;
    }

    case WM_SYSCHAR:
        /* Alt-letter/Alt+Backspace combos must not leak into WM_CHAR;
         * Alt+Space keeps its system-menu semantics */
        if ((WCHAR)wp != L' ') return 0;
        break;

    case WM_CHAR: {
        if (!st->view.doc) break;
        WCHAR ch = (WCHAR)wp;
        if (ch == 0x0D) {
            type_enter(st);
            if (!st->headless) {
                char sbuf[160];
                win_log(WIN_LOG_INFO, "key: Enter%s",
                        pos_suffix(st, sbuf, sizeof sbuf));
            }
            return 0;
        }
        if (ch == 0x09) {
            bool outdent = GetKeyState(VK_SHIFT) < 0;
            handle_tab(st, outdent);
            if (!st->headless) {
                char sbuf[160];
                win_log(WIN_LOG_INFO, "key: %sTab%s",
                        outdent ? "Shift+" : "",
                        pos_suffix(st, sbuf, sizeof sbuf));
            }
            return 0;
        }
        if (ch == 0x08 || ch == 0x1B || ch == 0x7F || ch < 0x20) return 0;
        if (ch >= 0xD800u && ch <= 0xDBFFu) {
            st->pending_high = ch;
            return 0;
        }
        if (ch >= 0xDC00u && ch <= 0xDFFFu) {
            if (st->pending_high) {
                uint32_t cp = 0x10000u
                    + ((uint32_t)(st->pending_high - 0xD800u) << 10)
                    + (uint32_t)(ch - 0xDC00u);
                st->pending_high = 0;
                type_cp(st, cp);
            }
            return 0;
        }
        st->pending_high = 0;
        type_cp(st, (uint32_t)ch);
        return 0;
    }

    case BRED4WM_DOC_APPLY:
        if (st->view.doc) {
            /* another pane edited the shared document: correct this
             * pane's caret/selection; scroll only clamps in place */
            const BrdEditInfo *ei = (const BrdEditInfo *)lp;
            wrap_note_edit(st, ei);
            int32_t ar = st->anchor_row, ac = st->anchor_col;
            brd_view_apply_edit(&st->view, ei);
            brd_view_apply_edit_point(&st->view, ei, &ar, &ac);
            st->anchor_row = ar;
            st->anchor_col = ac;
            goal_of_caret(st);
            clamp_scroll(st);
            update_scrollbar(st);
            InvalidateRect(wnd, NULL, FALSE);
        }
        return 0;

    case BRED4WM_SCAN_PUBLISHED:
        /* max_cells became exact: scroll limits may have grown and a
         * caret parked short of the old max_scroll_h must come back */
        clamp_scroll(st);
        if (st->has_focus) ensure_caret_visible(st);
        update_scrollbar(st);
        InvalidateRect(wnd, NULL, FALSE);
        return 0;

    case WM_SETFOCUS:
        st->has_focus = true;
        log_focus("edit set", (HWND)wp);
        restart_blink(st);
        /* keyboard activation (F6) must reveal a caret that a sibling's
         * edits may have moved out of this pane's viewport */
        ensure_caret_visible(st);
        SendMessageW(GetParent(st->self), BRED4WM_PANE_FOCUSED,
                     (WPARAM)st->self, 0);
        InvalidateRect(wnd, NULL, FALSE);
        return 0;

    case WM_KILLFOCUS:
        log_focus("edit kill", (HWND)wp);
        st->has_focus = false;
        KillTimer(wnd, TIMER_BLINK);
        st->view.caret_visible = false;
        InvalidateRect(wnd, NULL, FALSE);
        return 0;

    case WM_TIMER:
        switch (wp) {
        case TIMER_BLINK:
            st->view.caret_visible = !st->view.caret_visible;
            InvalidateRect(wnd, NULL, FALSE);
            return 0;
        case TIMER_UNDO_SEAL:
            if (st->view.doc) brd_doc_undo_seal(st->view.doc);
            KillTimer(wnd, TIMER_UNDO_SEAL);
            return 0;
        case TIMER_SCAN:
            scan_step_timer(st);
            return 0;
        case TIMER_AUTOSCROLL:
            autoscroll_drive(st);
            return 0;
        }
        break;

    case WM_DPICHANGED:
        break;   /* handled through win_edit_set_dpi from the top level */
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

static void kill_seal(EditState *st)
{
    KillTimer(st->self, TIMER_UNDO_SEAL);
}

BOOL win_edit_register(HINSTANCE inst)
{
    WNDCLASSEXW wc = { 0 };
    wc.cbSize      = sizeof(wc);
    wc.style        = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc  = edit_proc;
    wc.hInstance    = inst;
    wc.hCursor      = LoadCursorW(NULL, IDC_IBEAM);
    wc.hbrBackground = NULL;
    wc.lpszClassName = EDIT_WND_CLASS;
    return RegisterClassExW(&wc) != 0;
}

HWND win_edit_create(HWND parent, HINSTANCE inst)
{
    return CreateWindowExW(0, EDIT_WND_CLASS, NULL,
                           WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL,
                           0, 0, 0, 0, parent, NULL, inst, NULL);
}

void win_edit_set_doc(HWND edit, BrdDoc *doc)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st) return;
    BrdView *v = &st->view;
    wrap_anchor_clear(st);
    v->doc       = doc;
    v->caret_affinity = BRD_WRAP_AFFINITY_START;
    if (v->wrap && !wrap_ensure_layout(st)) {
        v->wrap       = false;
        v->wrap_state = NULL;
    }
    v->h_scroll  = 0;
    v->v_scroll  = 0;
    v->caret_row = 0;
    v->caret_col = 0;
    v->caret_cell = -1;
    goal_of_caret(st);
    v->overwrite = false;
    brd_view_clear_selection(v);
    /* per-document input state: nothing may leak into the next file */
    st->pending_high  = 0;
    st->last_dblclk   = 0;
    st->wheel_zoom_acc  = 0;
    st->wheel_lines_acc = 0;
    st->wheel_cells_acc = 0;
    st->anchor_row    = 0;
    st->anchor_col    = 0;
    st->banchor_row   = 0;
    st->banchor_cell  = 0;
    clamp_scroll(st);
    update_scrollbar(st);
    InvalidateRect(edit, NULL, FALSE);
    SendMessageW(GetParent(edit), BRED4WM_CARET, (WPARAM)edit, 0);
}

void win_edit_set_wrap(HWND edit, bool on)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->view.doc || st->preview) return;
    BrdView *v = &st->view;
    if (on == wrap_on(st)) return;
    wrap_anchor_clear(st);

    if (on) {
        if (!wrap_ensure_layout(st)) return;
        /* a STREAM selection is logical (byte columns), so it survives the
         * toggle; BLOCK is unavailable under wrap and has to go */
        if (v->sel_mode == BRD_SEL_BLOCK) drop_block(st);

        /* the top logical line becomes the top visual row */
        int32_t top = v->v_scroll;
        if (top < 0) top = 0;
        if (top >= v->doc->line_count) top = v->doc->line_count - 1;
        int32_t rows = visible_rows(st);
        bool caret_in_view = v->caret_row >= top
                          && v->caret_row < top + rows;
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
        set_caret(st, v->caret_row, v->caret_col, true);
    } else {
        BrdWrapRow wr;
        if (v->wrap_state
            && brd_wrap_visual_to_row(v->wrap_state, v->doc,
                                      v->v_scroll, &wr))
            v->v_scroll = wr.line;
        v->wrap       = false;
        v->wrap_state = NULL;
        v->caret_affinity = BRD_WRAP_AFFINITY_START;
        set_caret(st, v->caret_row, v->caret_col, true);
    }
    clamp_scroll(st);
    ensure_caret_visible(st);
    update_scrollbar(st);
    InvalidateRect(edit, NULL, FALSE);
    win_log(WIN_LOG_INFO, "wrap: %d", (int)on);
}

bool win_edit_get_wrap(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    return st && wrap_on(st);
}

void win_edit_set_invisibles(HWND edit, bool on)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->view.doc || st->preview) return;
    if (st->view.show_invisibles == on) return;
    st->view.show_invisibles = on;
    InvalidateRect(edit, NULL, FALSE);
    win_log(WIN_LOG_INFO, "invisibles: %d", (int)on);
}

bool win_edit_get_invisibles(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    return st && st->view.show_invisibles;
}

void win_edit_set_preview(HWND edit, bool on)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || st->preview == on) return;
    st->preview = on;
    if (st->renderer) st->vt->set_gutter(st->renderer, !on);
    if (on) {
        st->preview_saved_crosshair = st->view.show_crosshair;
        st->preview_saved_invisibles = st->view.show_invisibles;
        st->view.show_crosshair = false;
        st->view.show_invisibles = false;
        KillTimer(edit, TIMER_BLINK);
        st->view.caret_visible = false;
        st->dragging = false;
        st->view.h_scroll = 0;
        ShowScrollBar(edit, SB_BOTH, FALSE);
    } else {
        st->view.show_crosshair = st->preview_saved_crosshair;
        st->view.show_invisibles = st->preview_saved_invisibles;
        update_scrollbar(st);
    }
    InvalidateRect(edit, NULL, TRUE);
}

void win_edit_copy_view(HWND dst, HWND src)
{
    if (!dst || dst == src) return;
    EditState *s = (EditState *)GetWindowLongPtrW(src, GWLP_USERDATA);
    EditState *d = (EditState *)GetWindowLongPtrW(dst, GWLP_USERDATA);
    if (!s || !d || !d->view.doc || d->view.doc != s->view.doc) return;

    BrdView *v = &d->view;
    BrdDoc *doc      = v->doc;
    bool show_inv    = v->show_invisibles;
    bool blink       = v->caret_visible;
    bool overwrite   = v->overwrite;
    bool crosshair   = v->show_crosshair;
    bool wrap        = v->wrap;
    BrdWrap *wstate  = v->wrap_state;
    *v = s->view;
    v->doc             = doc;
    v->show_invisibles = show_inv;
    v->caret_visible   = blink;
    v->overwrite       = overwrite;
    v->show_crosshair  = crosshair;
    v->wrap            = wrap;
    v->wrap_state      = wstate;
    d->anchor_row   = s->anchor_row;
    d->anchor_col   = s->anchor_col;
    d->banchor_row  = s->banchor_row;
    d->banchor_cell = s->banchor_cell;
    wrap_anchor_clear(d);
    goal_of_caret(d);
    clamp_scroll(d);
    if (wrap && wstate) ensure_caret_visible(d);
    update_scrollbar(d);
    InvalidateRect(dst, NULL, FALSE);
}

/* Reload As: bring back the pane's view against the reloaded document —
 * scroll/caret/selection are clamped to the new geometry. Display
 * settings and timers of the pane stay as they were. */
void win_edit_restore_view(HWND edit, const BrdView *snapshot)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !snapshot || !st->view.doc) return;
    wrap_anchor_clear(st);

    BrdView *v = &st->view;
    BrdDoc *doc      = v->doc;
    bool show_inv    = v->show_invisibles;
    bool blink       = v->caret_visible;
    bool overwrite   = v->overwrite;
    bool crosshair   = v->show_crosshair;
    bool wrap        = v->wrap;
    BrdWrap *wstate  = v->wrap_state;

    int row = snapshot->caret_row;
    if (row < 0) row = 0;
    if (row >= doc->line_count) row = doc->line_count - 1;
    int col = snapshot->caret_col < 0
        ? 0
        : (int)brd_doc_snap_col(doc, row, (uint32_t)snapshot->caret_col);

    *v = *snapshot;
    v->doc             = doc;
    v->show_invisibles = show_inv;
    v->caret_visible   = blink;
    v->overwrite       = overwrite;
    v->show_crosshair  = crosshair;
    v->wrap            = wrap;
    v->wrap_state      = wstate;
    v->caret_affinity  = BRD_WRAP_AFFINITY_START;
    if (wrap) {
        /* the snapshot's v_scroll is logical (it comes from get_view):
         * in a wrapped pane the caret drives the view instead */
        v->h_scroll = 0;
        v->v_scroll = 0;
        wrap_sync_layout(st);
    }
    brd_view_clear_selection(v);
    set_caret(st, row, col, true);

    st->anchor_row  = v->caret_row;
    st->anchor_col  = v->caret_col;
    st->banchor_row = v->caret_row;
    st->banchor_cell = (int32_t)brd_grid_cell_of_col(
        doc, v->caret_row, (unsigned)v->caret_col);
    goal_of_caret(st);
    if (wrap_on(st)) {
        /* Rows above the caret are estimates (one row each) until the
         * scan measures them, so the usual reveal can park the viewport
         * short and leave the caret off screen. Pin the caret's row as
         * the viewport top and keep it anchored while the scan refines. */
        uint32_t cell = wrap_caret_cell(st);
        uint32_t rrow = brd_wrap_row_of_cell(v->wrap_state, doc, v->caret_row,
                                             cell, BRD_WRAP_AFFINITY_START);
        int64_t vr = (int64_t)brd_wrap_line_first_row(v->wrap_state,
                                                     v->caret_row) + rrow;
        if (vr < 0) vr = 0;
        if (vr > INT32_MAX) vr = INT32_MAX;
        v->v_scroll = (int32_t)vr;
        wrap_measure_viewport(st);
        clamp_scroll(st);
        wrap_anchor_reseat(st);
    } else {
        clamp_scroll(st);
    }
    if (st->has_focus || wrap_on(st)) ensure_caret_visible(st);
    update_scrollbar(st);
    InvalidateRect(st->self, NULL, FALSE);
}

void win_edit_restore_view_at_cell(HWND edit, const BrdView *snapshot,
                                   int32_t caret_cell)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !snapshot || !st->view.doc) return;

    BrdView snap = *snapshot;
    int row = snap.caret_row;
    if (row < 0) row = 0;
    if (row >= st->view.doc->line_count) row = st->view.doc->line_count - 1;
    if (caret_cell >= 0) {
        uint32_t col = brd_grid_col_of_cell(st->view.doc, row, caret_cell);
        if (col != UINT32_MAX) snap.caret_col = (int32_t)col;
    }
    win_edit_restore_view(edit, &snap);
}

void win_edit_get_caret(HWND edit, int *out_line, int *out_col)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    int row = 0, col = 0;
    if (st && st->view.doc) {
        row = st->view.caret_row;
        col = st->view.caret_col;
        BrdDeriv *d = brd_grid_ensure_map_whole(st->view.doc, row);
        if (d) col = (int)brd_grid_char_col(d, (uint32_t)col);
    }
    *out_line = row + 1;
    *out_col  = col + 1;
}

void win_edit_get_char_at_caret(HWND edit, WCHAR *out, int out_cap)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (out_cap > 0) out[0] = 0;
    if (!st || !st->view.doc || out_cap < 3) return;
    int row = st->view.caret_row, col = st->view.caret_col;
    if (row < 0 || row >= st->view.doc->line_count || col < 0) return;

    BrdLineBytes lb = brd_doc_line_bytes(st->view.doc, row);
    if ((uint32_t)col >= lb.len) return;

    uint32_t off = (uint32_t)col;
    uint32_t end = off + brd_sesc_seq_len(lb.ptr + off, lb.len - off);
    BrdCluster c;
    if (brd_cluster_next(lb.ptr, lb.len, off, BRD_TAB_SIZE, 0, &c))
        end = off + c.byte_len;

    int n = 0;
    while (off < end && n + 2 < out_cap) {
        uint32_t cp = brd_sesc_cp_at(lb.ptr + off, lb.len - off);
        off += brd_sesc_seq_len(lb.ptr + off, lb.len - off);
        /* byte escapes keep their raw value; real surrogates are invalid
         * in internal bytes and were already mapped to U+FFFD on load */
        if (cp >= 0xD800u && cp <= 0xDFFFu
            && !(cp >= 0xDC00u && cp <= 0xDCFFu))
            cp = 0xFFFDu;
        if (cp <= 0xFFFFu) {
            out[n++] = (WCHAR)cp;
        } else {
            cp -= 0x10000u;
            out[n++] = (WCHAR)(0xD800u + (cp >> 10));
            out[n++] = (WCHAR)(0xDC00u + (cp & 0x3FFu));
        }
    }
    out[n] = 0;
}

void win_edit_set_headless(HWND edit, bool headless)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st) return;
    st->headless = headless;
}

void win_edit_set_pane_index(HWND edit, int pane)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st) st->pane = pane;
}

void win_edit_set_dpi(HWND edit, UINT dpi)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->renderer) return;
    st->vt->set_dpi(st->renderer, dpi);
    wrap_sync_layout(st);
    clamp_scroll(st);
    /* grown metrics can park a focused caret outside the viewport
     * (last visible row, deep h) — reveal it like the scan publish */
    if (st->has_focus) ensure_caret_visible(st);
    update_scrollbar(st);
    InvalidateRect(edit, NULL, FALSE);
}

void win_edit_exec_command(HWND edit, WinEditCmd cmd, bool extend)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st) edit_exec(st, cmd, extend);
}

void win_edit_get_view(HWND edit, BrdView *out)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !out) return;
    *out = st->view;
    /* the saved view is always logical: a wrapped pane stores its top
     * visual row, so convert it here (MRU/recovery formats stay v2) */
    if (out->wrap && out->wrap_state && out->doc) {
        BrdWrapRow wr;
        if (brd_wrap_visual_to_row(out->wrap_state, out->doc,
                                   out->v_scroll, &wr))
            out->v_scroll = wr.line;
        /* a wrap h offset only exists below the width floor, and it means
         * cells inside a row: meaningless at another pane width */
        out->h_scroll = 0;
    }
    out->wrap       = false;
    out->wrap_state = NULL;
}

void win_edit_debug_view(HWND edit, BrdView *out)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st && out) *out = st->view;   /* raw state, wrap fields included */
}

void win_edit_debug_set_selection(HWND edit, int anchor_row, int anchor_col,
                                  int caret_row, int caret_col)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->view.doc) return;
    BrdDoc *doc = st->view.doc;

    if (anchor_row < 0) anchor_row = 0;
    if (anchor_row >= doc->line_count) anchor_row = doc->line_count - 1;
    int alen = (int)brd_doc_line_len(doc, anchor_row);
    if (anchor_col < 0) anchor_col = 0;
    if (anchor_col > alen) anchor_col = alen;
    anchor_col = (int)brd_doc_snap_col(doc, anchor_row,
                                       (uint32_t)anchor_col);

    if (caret_row < 0) caret_row = 0;
    if (caret_row >= doc->line_count) caret_row = doc->line_count - 1;
    int clen = (int)brd_doc_line_len(doc, caret_row);
    if (caret_col < 0) caret_col = 0;
    if (caret_col > clen) caret_col = clen;
    caret_col = (int)brd_doc_snap_col(doc, caret_row, (uint32_t)caret_col);

    st->anchor_row = anchor_row;
    st->anchor_col = anchor_col;
    brd_view_set_stream(&st->view, anchor_row, anchor_col,
                        caret_row, caret_col);
    set_caret(st, caret_row, caret_col, true);
    goal_of_caret(st);
    clamp_scroll(st);
    update_scrollbar(st);
    InvalidateRect(edit, NULL, FALSE);
}

void win_edit_debug_set_block(HWND edit, int anchor_row, int anchor_cell,
                              int caret_row, int caret_cell)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->view.doc) return;
    BrdDoc *doc = st->view.doc;

    if (anchor_row < 0) anchor_row = 0;
    if (anchor_row >= doc->line_count) anchor_row = doc->line_count - 1;
    if (anchor_cell < 0) anchor_cell = 0;
    if (caret_row < 0) caret_row = 0;
    if (caret_row >= doc->line_count) caret_row = doc->line_count - 1;
    if (caret_cell < 0) caret_cell = 0;

    st->banchor_row  = anchor_row;
    st->banchor_cell = anchor_cell;
    brd_view_set_block(&st->view, anchor_row, anchor_cell,
                       caret_row, caret_cell);
    block_set_active(st, caret_row, caret_cell);
    clamp_scroll(st);
    update_scrollbar(st);
    InvalidateRect(edit, NULL, FALSE);
}

void win_edit_debug_selection(HWND edit, BrdView *out_view,
                              int *out_anchor_row, int *out_anchor_col,
                              int *out_banchor_row, int *out_banchor_cell)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st) return;
    if (out_view)       *out_view = st->view;
    if (out_anchor_row) *out_anchor_row = st->anchor_row;
    if (out_anchor_col) *out_anchor_col = st->anchor_col;
    if (out_banchor_row)  *out_banchor_row = st->banchor_row;
    if (out_banchor_cell) *out_banchor_cell = st->banchor_cell;
}

void win_edit_debug_hotkey(HWND edit, UINT vk, bool ctrl, bool alt, bool shift)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st) exec_hotkey(st, vk, ctrl, alt, shift);
}

void win_edit_debug_tab(HWND edit, bool shift)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st) handle_tab(st, shift);
}

int32_t win_edit_debug_goal(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    return st ? st->goal_cell : 0;
}

void win_edit_debug_set_affinity(HWND edit, bool at_row_end)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st) return;
    st->view.caret_affinity = at_row_end ? BRD_WRAP_AFFINITY_END
                                         : BRD_WRAP_AFFINITY_START;
}

void win_edit_debug_wrap(HWND edit, uint32_t *out_width,
                         uint64_t *out_total_rows, int64_t *out_caret_vrow)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    bool on = st && wrap_on(st);
    if (out_width)
        *out_width = on ? brd_wrap_width(st->view.wrap_state) : 0u;
    if (out_total_rows)
        *out_total_rows = on ? brd_wrap_total_rows(st->view.wrap_state) : 0u;
    if (out_caret_vrow)
        *out_caret_vrow = on ? (int64_t)wrap_caret_visual(st) : -1;
}

int win_edit_debug_wrap_lines(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !wrap_on(st)) return -1;
    return brd_wrap_line_count(st->view.wrap_state);
}

void win_edit_debug_geometry(HWND edit, BrdDoc *doc,
                             float *out_cw, float *out_lh,
                             float *out_pl, float *out_pt,
                             float *out_pr)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st && st->renderer)
        st->vt->get_geometry(st->renderer, doc, out_cw, out_lh,
                             out_pl, out_pt, out_pr);
}

void win_edit_notify_app_active(HWND edit, bool active)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st) return;
    st->app_active = active;
    if (active) {
        if (st->has_focus && st->view.doc) restart_blink(st);
    } else {
        KillTimer(st->self, TIMER_BLINK);
        st->view.caret_visible = false;
        InvalidateRect(st->self, NULL, FALSE);
    }
}

void win_edit_notify_settings_changed(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->has_focus || !st->view.doc) return;
    restart_blink(st);
}