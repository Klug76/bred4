#include "win_edit_internal.h"
#include "core/diag/brd_diag.h"

void win_edit_tip_hide(EditState *st)
{
    if (!st) return;
    if (st->tip_active && st->tip)
        SendMessageW(st->tip, TTM_TRACKACTIVATE, FALSE,
                     (LPARAM)&st->tip_ti);
    st->tip_active = false;
    st->tip_row = -1;
    st->tip_start = 0;
}

static UINT window_dpi(HWND wnd)
{
    HDC dc = GetDC(wnd);
    UINT dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(wnd, dc);
    return dpi ? dpi : 96;
}

/* ── mouse ─────────────────────────────────────────────────────────── */

static void pixel_to_point(EditState *st, int x, int y, int *row, int *col,
                           bool *first_visual)
{
    BrdView *v = &st->core.view;
    float cw, lh, pl, pt, pr;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);
    bool ok = true;
    if (first_visual) *first_visual = true;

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
            if (first_visual) *first_visual = false;
            *row = v->caret_row;
            *col = v->caret_col;
            return;
        }
        if (first_visual) *first_visual = (wr.row == 0);
        int c = st->vt->pixel_to_col_slice(st->renderer, v, wr.line,
                                           vr < 0 ? 0u : (uint32_t)vr,
                                           wr.start_cell,
                                           wr.end_cell - wr.start_cell,
                                           wr.start_byte, wr.end_byte,
                                           text_area_x(st, (float)x), &ok);
        if (!ok)
            win_log(WIN_LOG_WARN, "hit-test failed: wrap row %d", wr.line);
        uint32_t cc = c > 0 ? (uint32_t)c : 0u;
        if (cc < wr.start_byte) cc = wr.start_byte;
        if (cc > wr.end_byte)   cc = wr.end_byte;
        /* a click past the row's content means "the end of this row" */
        float local = text_area_x(st, (float)x) - pl
                    + (float)v->h_scroll * cw;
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
    *col = st->vt->pixel_to_col(st->renderer, v, r, text_area_x(st, (float)x),
                                &ok);
    if (!ok)
        win_log(WIN_LOG_WARN, "hit-test failed: row %d", r);
}

static float pane_gutter_width(EditState *st)
{
    if (!st->vt || !st->renderer || !st->core.view.doc) return 0.0f;
    return st->vt->gutter_width(st->renderer, st->core.view.doc);
}

static bool diag_span_at(EditState *st, int row, uint32_t col,
                         const BrdDiagSpan **out)
{
    const BrdDiagSpan *spans = NULL;
    uint32_t n = 0;
    if (!st->core.view.doc
        || brd_diag_line_view(st->core.view.doc, row, &spans, &n) <= 0)
        return false;
    for (uint32_t i = 0; i < n; i++) {
        const BrdDiagSpan *s = &spans[i];
        if (s->end <= s->start) {
            if (col == s->start) {
                *out = s;
                return true;
            }
        } else if (col >= s->start && col < s->end) {
            *out = s;
            return true;
        }
    }
    return false;
}

static bool diag_span_first(EditState *st, int row, const BrdDiagSpan **out)
{
    const BrdDiagSpan *spans = NULL;
    uint32_t n = 0;
    if (!st->core.view.doc
        || brd_diag_line_view(st->core.view.doc, row, &spans, &n) <= 0)
        return false;
    *out = &spans[0];
    return true;
}

static bool diag_hover_target(EditState *st, int x, int y,
                              const BrdDiagSpan **out)
{
    if (!st->core.view.doc || !st->diag_tooltips) return false;
    float gw = pane_gutter_width(st);
    int row = 0, col = 0;
    uint8_t affinity = st->core.view.caret_affinity;
    bool hit;
    if (gw > 0.0f && x >= 0 && (float)x < gw) {
        bool first = true;
        pixel_to_point(st, x, y, &row, &col, &first);
        hit = first && diag_span_first(st, row, out);
    } else {
        pixel_to_point(st, x, y, &row, &col, NULL);
        hit = diag_span_at(st, row, (uint32_t)col, out);
    }
    st->core.view.caret_affinity = affinity;
    return hit;
}

static void tip_ensure(EditState *st)
{
    if (st->headless || st->tip) return;
    st->tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL,
                              WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                              0, 0, 0, 0, st->self, NULL,
                              (HINSTANCE)GetWindowLongPtrW(st->self,
                                                           GWLP_HINSTANCE),
                              NULL);
    if (!st->tip) return;
    memset(&st->tip_ti, 0, sizeof st->tip_ti);
    st->tip_ti.cbSize = sizeof st->tip_ti;
    st->tip_ti.uFlags = TTF_TRACK | TTF_ABSOLUTE;
    st->tip_ti.hwnd = st->self;
    st->tip_ti.uId = 1;
    st->tip_ti.lpszText = st->tip_text;
    SendMessageW(st->tip, TTM_ADDTOOLW, 0, (LPARAM)&st->tip_ti);
    SendMessageW(st->tip, TTM_SETMAXTIPWIDTH, 0, 400);
}

static void tip_show(EditState *st, int x, int y, const BrdDiagSpan *span)
{
    const char *msg = brd_diag_message(span->code);
    if (!msg || !msg[0]) msg = "Error";
    if (MultiByteToWideChar(CP_UTF8, 0, msg, -1, st->tip_text,
                            (int)ARRAYSIZE(st->tip_text)) <= 0)
        return;
    tip_ensure(st);
    if (!st->tip) return;

    POINT pt = { x, y };
    ClientToScreen(st->self, &pt);
    UINT dpi = window_dpi(st->self);
    pt.x += MulDiv(16, (int)dpi, 96);
    pt.y += MulDiv(20, (int)dpi, 96);
    MONITORINFO mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST),
                        &mi)) {
        int w = MulDiv(240, (int)dpi, 96);
        int h = MulDiv(48, (int)dpi, 96);
        if (pt.x + w > mi.rcWork.right) pt.x = mi.rcWork.right - w;
        if (pt.y + h > mi.rcWork.bottom)
            pt.y -= h + MulDiv(40, (int)dpi, 96);
        if (pt.x < mi.rcWork.left) pt.x = mi.rcWork.left;
        if (pt.y < mi.rcWork.top) pt.y = mi.rcWork.top;
    }
    SendMessageW(st->tip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&st->tip_ti);
    SendMessageW(st->tip, TTM_TRACKPOSITION, 0,
                 MAKELPARAM((short)pt.x, (short)pt.y));
    SendMessageW(st->tip, TTM_TRACKACTIVATE, TRUE, (LPARAM)&st->tip_ti);
    st->tip_active = true;
    st->tip_row = (int32_t)span->row;
    st->tip_start = span->start;
}

static void tip_update(EditState *st, int x, int y)
{
    const BrdDiagSpan *span = NULL;
    if (!diag_hover_target(st, x, y, &span)) {
        win_edit_tip_hide(st);
        return;
    }
    if (st->tip_active && st->tip_row == (int32_t)span->row
        && st->tip_start == span->start)
        return;
    tip_show(st, x, y, span);
}

static void drag_update(EditState *st, int x, int y)
{
    BrdView *v = &st->core.view;
    if (!v->doc) return;

    prof_begin(st);
    int row, col;
    pixel_to_point(st, x, y, &row, &col, NULL);

    if (st->drag_block && wrap_on(st))
        st->drag_block = false;
    if (st->drag_block) {
        block_set_active(st, row, (int32_t)cell_of_client_x(st, (float)x));
        brd_view_set_block(v, st->core.banchor_row, st->core.banchor_cell,
                           row, v->caret_cell);
    } else {
        if (st->word_drag) {
            int len = line_len_of(st, row);
            int arow = st->core.anchor_row;
            uint32_t a_col = (uint32_t)st->core.anchor_col;
            BrdLineBytes lb = brd_doc_line_bytes(v->doc, row);
            if (row == arow && lb.ptr) {
                uint32_t lo = st->core.anchor_col <= col
                    ? a_col : (uint32_t)col;
                uint32_t s, e;
                brd_word_expand(lb.ptr, lb.len, lo, &s, &e);
                if (st->core.anchor_col <= col) col = (int)e;
                else                       col = (int)s;
                (void)len;
            }
        }
        v->caret_row = row;
        v->caret_col = col;
        v->caret_cell = -1;
        goal_of_caret(st);
        brd_view_set_stream(v, st->core.anchor_row, st->core.anchor_col, row, col);
    }
    restart_blink(st);
    InvalidateRect(st->self, NULL, FALSE);
    SendMessageW(GetParent(st->self), BRED4WM_CARET,
                 (WPARAM)st->self, 0);
    prof_end(st, "drag", 2.0);
}

static void autoscroll_clock(const EditState *st, LARGE_INTEGER *now,
                             LARGE_INTEGER *freq)
{
    if (st->headless) {
        freq->QuadPart = 1000000;
        now->QuadPart = (LONGLONG)st->headless_us;
    } else {
        QueryPerformanceCounter(now);
        QueryPerformanceFrequency(freq);
    }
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
        LARGE_INTEGER now, freq;
        autoscroll_clock(st, &now, &freq);
        st->autoscroll_last = now;
        st->autoscroll_since = now;
    }

    int dir_x = 0;
    if (x < (int)pl) dir_x = -1;
    else if (x > (int)((float)rc.right - pr)) dir_x = +1;
    /* wrap has a horizontal range only below the width floor */
    if (wrap_on(st) && max_scroll_h(st) == 0) dir_x = 0;
    if (st->autoscroll_dir_x != dir_x) {
        st->autoscroll_dir_x = dir_x;
        st->autoscroll_frac_x = 0.0;
        LARGE_INTEGER now, freq;
        autoscroll_clock(st, &now, &freq);
        st->autoscroll_last_x = now;
        st->autoscroll_since_x = now;
    }

    if (!was_active && (dir || dir_x))
        SetTimer(st->self, TIMER_AUTOSCROLL, AUTOSCROLL_MS, NULL);
    else if (was_active && !dir && !dir_x)
        KillTimer(st->self, TIMER_AUTOSCROLL);
}

static double autoscroll_frac_step(double frac, double dt, double hold)
{
    double ramp = hold < AUTOSCROLL_RAMP_MS / 1000.0
                ? hold / (AUTOSCROLL_RAMP_MS / 1000.0) : 1.0;
    return frac + (AUTOSCROLL_RATE_BASE
                 + (AUTOSCROLL_RATE_MAX - AUTOSCROLL_RATE_BASE) * ramp) * dt;
}

static void autoscroll_drive(EditState *st)
{
    if (!st->dragging || !st->core.view.doc
        || (!st->autoscroll_dir && !st->autoscroll_dir_x)) {
        KillTimer(st->self, TIMER_AUTOSCROLL);
        st->autoscroll_dir = 0;
        st->autoscroll_dir_x = 0;
        return;
    }
    LARGE_INTEGER now, freq;
    autoscroll_clock(st, &now, &freq);
    double dt = 0.0, hold = 0.0, dt_x = 0.0, hold_x = 0.0;
    if (st->autoscroll_dir) {
        dt = (double)(now.QuadPart - st->autoscroll_last.QuadPart)
           / (double)freq.QuadPart;
        hold = (double)(now.QuadPart - st->autoscroll_since.QuadPart)
             / (double)freq.QuadPart;
    }
    if (st->autoscroll_dir_x) {
        dt_x = (double)(now.QuadPart - st->autoscroll_last_x.QuadPart)
             / (double)freq.QuadPart;
        hold_x = (double)(now.QuadPart - st->autoscroll_since_x.QuadPart)
               / (double)freq.QuadPart;
    }
    bool moved = false;

    if (st->autoscroll_dir) {
        st->autoscroll_frac = autoscroll_frac_step(st->autoscroll_frac,
                                                   dt, hold);
        if (st->autoscroll_frac >= 1.0) {
            int32_t rows = (int32_t)st->autoscroll_frac;
            st->autoscroll_frac -= (double)rows;
            scroll_to_rows(st, st->core.view.v_scroll + st->autoscroll_dir * rows);
            st->autoscroll_last = now;
            moved = true;
        }
    }

    if (st->autoscroll_dir_x) {
        st->autoscroll_frac_x = autoscroll_frac_step(st->autoscroll_frac_x,
                                                     dt_x, hold_x);
        if (st->autoscroll_frac_x >= 1.0) {
            int32_t cells = (int32_t)st->autoscroll_frac_x;
            st->autoscroll_frac_x -= (double)cells;
            scroll_to_cells(st, st->core.view.h_scroll + st->autoscroll_dir_x * cells);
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

static void scan_prof_log(LARGE_INTEGER t0, LARGE_INTEGER f0)
{
    if (!win_log_prof()) return;
    LARGE_INTEGER t1;
    QueryPerformanceCounter(&t1);
    double ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0
              / (double)f0.QuadPart;
    if (ms < 5.0) return;
    win_log(WIN_LOG_INFO, "prof: scan step %.1f ms (budget %.0f)",
            ms, (double)SCAN_BUDGET_MS);
}

/* The row store is a direct-mapped cache, so a long background scan evicts
 * the viewport. The paint path never runs the VM; republish the rows it is
 * missing from the background tick instead. */
static bool lex_row_repairable(const EditState *st, int row)
{
    BrdDoc *doc = st->core.view.doc;
    if (!doc || row < 0 || row >= doc->line_count) return false;
    if ((uint32_t)row >= brd_lex_valid_to(doc)) return false;
    if (brd_lex_row_spans_ready(doc, row)) return false;
    if (brd_doc_line_len(doc, row) > BRD_LEX_LINE_MAX) return false;
    return brd_doc_line(doc, row)->pad != 0xFFFF;
}

static bool lex_visible_missing(EditState *st)
{
    BrdDoc *doc = st->core.view.doc;
    if (!doc || !doc->lex || brd_lex_scan_failed(doc)) return false;
    int vtop = st->core.view.v_scroll > 0 ? st->core.view.v_scroll : 0;
    int rows = visible_rows(st);
    if (rows < 1) rows = 40;
    int last = vtop + rows + 1;
    if (last >= doc->line_count) last = doc->line_count - 1;
    for (int r = vtop; r <= last; r++)
        if (lex_row_repairable(st, r)) return true;
    return false;
}

static int lex_repair_visible(EditState *st, double budget_ms)
{
    BrdDoc *doc = st->core.view.doc;
    if (!doc) return 0;
    int vtop = st->core.view.v_scroll > 0 ? st->core.view.v_scroll : 0;
    int rows = visible_rows(st);
    if (rows < 1) rows = 40;
    int last = vtop + rows + 1;
    if (last >= doc->line_count) last = doc->line_count - 1;
    LARGE_INTEGER f0, t0;
    QueryPerformanceCounter(&t0);
    QueryPerformanceFrequency(&f0);
    int total = 0;
    for (;;) {
        int n = brd_lex_republish_rows(doc, vtop, last, 1);
        if (n < 1) break;
        total += n;
        LARGE_INTEGER t1;
        QueryPerformanceCounter(&t1);
        if ((double)(t1.QuadPart - t0.QuadPart) * 1000.0
            / (double)f0.QuadPart >= budget_ms)
            break;
    }
    return total;
}

static bool scan_pending(EditState *st)
{
    BrdDoc *doc = st->core.view.doc;
    if (!doc) return false;
    if (doc->max_scan_active) return true;
    if (brd_lex_scan_pending(doc)) return true;
    if (brd_diag_pending(doc)) return true;
    if (lex_visible_missing(st)) return true;
    return st->core.view.wrap && st->core.view.wrap_state && !st->core.wrap_scan_idle;
}

/* Input activity postpones tier-A steps in every pane: the scan is
 * CPU-heavy and its minimum quantum is a whole row, so a tick between two
 * Page Downs stalls the key. The panes share one document and one UI
 * thread, hence one deadline; a new document starts with a clean slate. */
static LARGE_INTEGER lex_quiet_until;

void win_edit_lex_quiet_reset(void)
{
    lex_quiet_until.QuadPart = 0;
}

static void lex_quiet_touch(void)
{
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    lex_quiet_until.QuadPart = now.QuadPart
        + (LONGLONG)(LEX_INPUT_QUIET_MS * (double)freq.QuadPart / 1000.0);
}

static bool lex_quiet_active(void)
{
    if (lex_quiet_until.QuadPart == 0) return false;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart < lex_quiet_until.QuadPart;
}

static double elapsed_ms(LARGE_INTEGER t0, LARGE_INTEGER f0)
{
    LARGE_INTEGER t1;
    QueryPerformanceCounter(&t1);
    return (double)(t1.QuadPart - t0.QuadPart) * 1000.0
         / (double)f0.QuadPart;
}

/* Viewport band used to pick the tier-A scan target. Rows below the band
 * are approximate; scanning towards the bottom first keeps the visible
 * text authoritative while the rest catches up sequentially. */
static int lex_target(EditState *st, int *out_vtop, int *out_vbot)
{
    int rows = visible_rows(st);
    if (rows < 1) rows = 40;
    int vtop = st->core.view.v_scroll > 0 ? st->core.view.v_scroll : 0;
    int vbot = vtop + rows;
    if (out_vtop) *out_vtop = vtop;
    if (out_vbot) *out_vbot = vbot;
    return brd_lex_valid_to(st->core.view.doc) < (uint32_t)vbot ? vbot + rows : -1;
}

/* A single brd_lex_scan_to() call is bounded by its byte budget, and the
 * core checks that budget only between rows.  A fixed 64 KB quantum is
 * fine for light grammars but can block this thread for seconds on a
 * heavy one (C/C++ in a Debug build).  Measure each call and keep it near
 * LEX_SCAN_CALL_TARGET_MS so the time budget around the loop stays honest. */
static void lex_scan_budget(EditState *st, int target, double budget_ms)
{
    LARGE_INTEGER t0, c0, f0;
    if (st->lex_chunk == 0 || st->lex_chunk_doc != (const void *)st->core.view.doc) {
        st->lex_chunk = LEX_SCAN_CHUNK_MIN;
        st->lex_chunk_doc = st->core.view.doc;
    }
    QueryPerformanceCounter(&t0);
    QueryPerformanceFrequency(&f0);
    for (;;) {
        QueryPerformanceCounter(&c0);
        bool done = brd_lex_scan_to(st->core.view.doc, target, st->lex_chunk);
        double dt = elapsed_ms(c0, f0);
        if (dt > LEX_SCAN_CALL_TARGET_MS * 2.0) {
            uint32_t half = st->lex_chunk / 2;
            st->lex_chunk = half < LEX_SCAN_CHUNK_MIN
                          ? LEX_SCAN_CHUNK_MIN : half;
        } else if (dt < LEX_SCAN_CALL_TARGET_MS * 0.5
                   && st->lex_chunk < LEX_SCAN_CHUNK_BYTES) {
            uint32_t twice = st->lex_chunk * 2;
            st->lex_chunk = twice > LEX_SCAN_CHUNK_BYTES
                          ? LEX_SCAN_CHUNK_BYTES : twice;
        }
        if (done) return;
        if (elapsed_ms(t0, f0) >= budget_ms) return;
    }
}

static void lex_mark_hold_start(EditState *st)
{
    BrdDoc *doc = st ? st->core.view.doc : NULL;
    if (!st || !st->self || !doc || !doc->lex) return;
    QueryPerformanceCounter(&st->lex_mark_done_t0);
    if (!SetTimer(st->self, TIMER_MARK, (UINT)LEX_MARK_HOLD_MS, NULL))
        st->lex_mark_done_t0.QuadPart = 0;
    InvalidateRect(st->self, NULL, FALSE);
}

static void lex_mark_complete(EditState *st)
{
    if (!st || !st->self) return;
    lex_mark_hold_start(st);
    SendMessageW(GetParent(st->self), BRED4WM_SCAN_DONE, (WPARAM)st->self, 0);
}

float scan_mark_progress(EditState *st)
{
    BrdDoc *doc = st ? st->core.view.doc : NULL;
    if (!doc || !doc->lex || doc->line_count <= 0
        || brd_lex_scan_failed(doc))
        return -1.0f;
    if (brd_lex_scan_pending(doc)) {
        uint32_t line_count = (uint32_t)doc->line_count;
        uint32_t rows = brd_lex_valid_to(doc);
        if (rows > line_count) rows = line_count;
        if (st->lex_mark_done_t0.QuadPart != 0) {
            st->lex_mark_done_t0.QuadPart = 0;
            KillTimer(st->self, TIMER_MARK);
        }
        return (float)rows / (float)line_count;
    }
    return st->lex_mark_done_t0.QuadPart != 0 ? 1.0f : -1.0f;
}

static void scan_mark_sync(EditState *st)
{
    if (st->vt && st->renderer)
        st->vt->set_scan_mark(st->renderer, scan_mark_progress(st));
}

void lex_prime(EditState *st)
{
    BrdDoc *doc = st ? st->core.view.doc : NULL;
    if (!doc || !doc->lex) return;
    if (!brd_lex_scan_pending(doc)) {
        int vtop = 0, vbot = 0;
        (void)lex_target(st, &vtop, &vbot);
        brd_lex_pin_rows_for(doc, (uintptr_t)st->pane, vtop, vbot + 1);
        (void)lex_repair_visible(st, LEX_REPAIR_BUDGET_MS);
        return;
    }

    int vtop = 0, vbot = 0;
    (void)lex_target(st, &vtop, &vbot);
    brd_lex_pin_rows_for(doc, (uintptr_t)st->pane, vtop, vbot + 1);
    int rows = visible_rows(st);
    if (rows < 1) rows = 40;
    lex_scan_budget(st, vbot + rows, LEX_PRIME_BUDGET_MS);
    if (!brd_lex_scan_pending(doc) && !brd_lex_scan_failed(doc))
        lex_mark_complete(st);
    /* A previous full scan may have evicted the viewport from the store. */
    (void)lex_repair_visible(st, LEX_REPAIR_BUDGET_MS);
}

static void diag_run(EditState *st, double budget_ms)
{
    BrdDoc *doc = st->core.view.doc;
    if (!doc || !brd_diag_pending(doc)) return;
    LARGE_INTEGER t0, f0;
    QueryPerformanceCounter(&t0);
    QueryPerformanceFrequency(&f0);
    uint32_t gen0 = brd_diag_gen(doc);
    for (;;) {
        brd_diag_scan_step(doc, DIAG_SCAN_CHUNK_BYTES);
        if (!brd_diag_pending(doc)) break;
        if (elapsed_ms(t0, f0) >= budget_ms) break;
    }
    if (brd_diag_gen(doc) != gen0) {
        InvalidateRect(st->self, NULL, FALSE);
        SendMessageW(GetParent(st->self), BRED4WM_DIAG_PUBLISHED,
                     (WPARAM)st->self, 0);
    }
}

void diag_prime(EditState *st)
{
    if (st) diag_run(st, DIAG_PRIME_BUDGET_MS);
}

static void lex_step(EditState *st, LARGE_INTEGER f0)
{
    BrdDoc *doc = st->core.view.doc;
    if (!doc) return;

    int vtop = 0, vbot = 0;
    int target = lex_target(st, &vtop, &vbot);
    brd_lex_pin_rows_for(doc, (uintptr_t)st->pane, vtop, vbot + 1);
    uint32_t before = brd_lex_valid_to(doc);
    bool mark_before = brd_lex_scan_pending(doc);

    if (mark_before)
        lex_scan_budget(st, target, LEX_SCAN_BUDGET_MS);
    /* The scan head evicts the viewport from the direct-mapped store; put
     * the visible rows back in the same tick, before any paint can fall
     * back to tier B. */
    int repaired = lex_repair_visible(st, LEX_REPAIR_BUDGET_MS);
    st->lex_ticks++;

    /* One repaint per tick at most: the watermark crossed visible rows, an
     * evicted row became exact again, or the scan mark moved/appeared/
     * disappeared. The mark is throttled; the whole target is repainted
     * anyway, so a faster cadence buys nothing. */
    uint32_t after = brd_lex_valid_to(doc);
    bool mark_after = brd_lex_scan_pending(doc);
    if (mark_before && !mark_after && !brd_lex_scan_failed(doc))
        lex_mark_complete(st);
    bool mark_due = false;
    if (mark_after && after != before) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        if (st->lex_mark_t0.QuadPart == 0
            || elapsed_ms(st->lex_mark_t0, f0) >= LEX_PROGRESS_REPAINT_MS) {
            st->lex_mark_t0 = now;
            mark_due = true;
        }
    }
    if (repaired > 0
        || (after > before && before < (uint32_t)vbot
            && after > (uint32_t)vtop)
        || mark_before != mark_after
        || mark_due) {
        st->lex_invalidations++;
        InvalidateRect(st->self, NULL, FALSE);
    }
}

void scan_timer_sync(EditState *st)
{
    if (!st || !st->self) return;
    if (scan_pending(st)) {
        if (!st->scan_timer_on) {
            if (SetTimer(st->self, TIMER_SCAN, SCAN_INTERVAL_MS, NULL))
                st->scan_timer_on = true;
        }
    } else if (st->scan_timer_on) {
        KillTimer(st->self, TIMER_SCAN);
        st->scan_timer_on = false;
    }
}

static void scan_step_timer(EditState *st)
{
    BrdDoc *doc = st->core.view.doc;
    if (!doc) {
        scan_timer_sync(st);
        return;
    }

    /* A hidden split pane keeps its document and view: without this gate
     * its timer would keep pinning the stale off-screen viewport — the pin
     * would shield those rows from the visible pane's sweep and every tick
     * would burn the repair budget on rows nobody paints. Hidden tests are
     * exempt (headless): they drive the timer through the debug seam. */
    if (!st->headless && !IsWindowVisible(st->self)) {
        brd_lex_pin_clear(doc, (uintptr_t)st->pane);
        KillTimer(st->self, TIMER_SCAN);
        st->scan_timer_on = false;
        return;
    }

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

    if (!lex_quiet_active()) {
        lex_step(st, f0);
        diag_run(st, DIAG_SCAN_BUDGET_MS);
    } else if (!brd_lex_scan_pending(doc)) {
        /* Quiet-window exists to keep the heavy scan out of typing. Repairing
         * a viewport scrolled into evicted rows is bounded and has no scan
         * step, so it can run now instead of after the quiet window. */
        if (lex_repair_visible(st, LEX_REPAIR_BUDGET_MS) > 0) {
            st->lex_ticks++;
            st->lex_invalidations++;
            InvalidateRect(st->self, NULL, FALSE);
        }
    }

    if (!wrap_on(st) || st->core.wrap_scan_idle) {
        scan_timer_sync(st);
        scan_prof_log(t0, f0);
        return;
    }

    /* a viewport move outside the reflow makes the old anchor stale;
     * re-pin before the sums change under it */
    if (st->core.wrap_anchor && st->core.view.v_scroll != st->core.wrap_anchor_vrow)
        wrap_anchor_reseat(st);

    int32_t v_before = st->core.view.v_scroll;
    bool any = false;
    for (;;) {
        bool done = false;
        if (!brd_wrap_scan_step(st->core.view.wrap_state, doc, SCAN_STEP_ROWS,
                                WRAP_SCAN_CLUSTER_CAP, &done))
            break;
        any = true;
        if (done) {
            /* a full pass converted every estimate: totals are honest */
            st->core.wrap_scan_idle = true;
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
        bool anchored = st->core.wrap_anchor;
        if (anchored) wrap_anchor_apply(st);
        int32_t v_set = st->core.view.v_scroll;
        clamp_scroll(st);
        update_scrollbar(st);
        if (st->core.view.v_scroll != v_set
            || (!anchored && st->core.view.v_scroll != v_before))
            InvalidateRect(st->self, NULL, FALSE);
        if (st->core.wrap_scan_idle) wrap_anchor_clear(st);
    }
    scan_timer_sync(st);
    scan_prof_log(t0, f0);
}

static int row_from_cursor(EditState *st, int y)
{
    float cw, lh, pl, pt, pr;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);
    int r = st->core.view.v_scroll + (int)(((float)y - pt) / lh);
    if (r < 0) r = 0;
    if (r >= st->core.view.doc->line_count) r = st->core.view.doc->line_count - 1;
    return r;
}

static bool point_in_selection(EditState *st, int row, int col, int x)
{
    const BrdView *v = &st->core.view;
    if (!v->has_selection) return false;
    if (v->sel_mode == BRD_SEL_BLOCK) {
        int32_t cell = (int32_t)cell_of_client_x(st, (float)x);
        return row >= v->blk_r0 && row <= v->blk_r1
            && cell >= v->blk_c0 && cell <= v->blk_c1;
    }
    if (v->sel_mode != BRD_SEL_STREAM) return false;
    return brd_view_point_le(v->sel_row0, v->sel_col0, row, col)
        && brd_view_point_le(row, col, v->sel_row1, v->sel_col1);
}

/* Caret rectangle in client pixels, for the keyboard context menu. */
static bool caret_client_rect(EditState *st, RECT *out)
{
    BrdView *v = &st->core.view;
    if (!v->doc) return false;
    float cw, lh, pl, pt, pr;
    get_geo(st, &cw, &lh, &pl, &pt, &pr);
    if (cw <= 0.0f || lh <= 0.0f) return false;

    float x, y;
    if (wrap_on(st)) {
        uint64_t vr = wrap_caret_visual(st);
        int32_t cell = (int32_t)wrap_caret_cell(st);
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(v->wrap_state, v->doc, (int64_t)vr,
                                    &wr))
            return false;
        x = pl + (float)(cell - (int32_t)wr.start_cell - v->h_scroll) * cw;
        y = pt + (float)((int64_t)vr - v->v_scroll) * lh;
    } else {
        int32_t cell = edit_cell_of_col(st, v->caret_row,
                                        (uint32_t)v->caret_col);
        x = pl + (float)(cell - v->h_scroll) * cw;
        y = pt + (float)(v->caret_row - v->v_scroll) * lh;
    }
    out->left   = (LONG)(x + 0.5f);
    out->top    = (LONG)(y + 0.5f);
    out->right  = out->left + (LONG)(cw + 0.5f);
    out->bottom = out->top + (LONG)(lh + 0.5f);
    return true;
}

static void send_context_menu(HWND wnd, EditState *st)
{
    RECT rc;
    POINT pt;
    if (caret_client_rect(st, &rc)) {
        pt.x = rc.left;
        pt.y = rc.bottom;
    } else {
        GetClientRect(wnd, &rc);
        pt.x = rc.left + 8;
        pt.y = rc.top + 8;
    }
    ClientToScreen(wnd, &pt);
    SendMessageW(GetParent(wnd), BRED4WM_CONTEXT_MENU,
                 (WPARAM)wnd, (LPARAM)&pt);
}

static bool edit_key_ctrl(const EditState *st)
{
    return st->headless ? st->headless_ctrl
                        : (GetKeyState(VK_CONTROL) & 0x8000) != 0;
}

static bool edit_key_shift(const EditState *st)
{
    return st->headless ? st->headless_shift
                        : (GetKeyState(VK_SHIFT) & 0x8000) != 0;
}

static bool edit_key_alt(const EditState *st, LPARAM lp)
{
    if (st->headless)
        return st->headless_alt || (lp & KF_ALTDOWN) != 0;
    return (GetKeyState(VK_MENU) & 0x8000) != 0 || (lp & KF_ALTDOWN) != 0;
}

static void edit_gain_focus(EditState *st, HWND other)
{
    if (st->core.focused) return;
    brd_edit_set_focus(&st->core, true);
    log_focus("edit set", other);
    restart_blink(st);
    /* keyboard activation (F6) must reveal a caret that a sibling's
     * edits may have moved out of this pane's viewport */
    ensure_caret_visible(st);
    bracket_refresh(st);
    SendMessageW(GetParent(st->self), BRED4WM_PANE_FOCUSED,
                 (WPARAM)st->self, 0);
    InvalidateRect(st->self, NULL, FALSE);
}

static void edit_lose_focus(EditState *st, HWND other)
{
    if (!st->core.focused) return;
    log_focus("edit kill", other);
    brd_edit_set_focus(&st->core, false);
    st->pending_high = 0;
    KillTimer(st->self, TIMER_BLINK);
    st->core.view.caret_visible = false;
    bracket_refresh(st);
    InvalidateRect(st->self, NULL, FALSE);
}

static void edit_focus_window(EditState *st)
{
    if (!st->headless) SetFocus(st->self);
}

static bool edit_char_input(EditState *st, WCHAR ch, bool shift)
{
    if (!st->core.view.doc) return false;
    if (ch == 0x0D) {
        type_enter(st);
        if (!st->headless) {
            char sbuf[160];
            win_log(WIN_LOG_INFO, "key: Enter%s",
                    pos_suffix(st, sbuf, sizeof sbuf));
        }
        return true;
    }
    if (ch == 0x09) {
        handle_tab(st, shift);
        if (!st->headless) {
            char sbuf[160];
            win_log(WIN_LOG_INFO, "key: %sTab%s",
                    shift ? "Shift+" : "",
                    pos_suffix(st, sbuf, sizeof sbuf));
        }
        return true;
    }
    if (ch == 0x08 || ch == 0x1B || ch == 0x7F || ch < 0x20) return true;
    if (ch >= 0xD800u && ch <= 0xDBFFu) {
        st->pending_high = ch;
        return true;
    }
    if (ch >= 0xDC00u && ch <= 0xDFFFu) {
        if (st->pending_high) {
            uint32_t cp = 0x10000u
                + ((uint32_t)(st->pending_high - 0xD800u) << 10)
                + (uint32_t)(ch - 0xDC00u);
            st->pending_high = 0;
            type_cp(st, cp);
        }
        return true;
    }
    st->pending_high = 0;
    type_cp(st, (uint32_t)ch);
    return true;
}

static bool edit_mouse_down(EditState *st, int x, int y, bool shift, bool alt)
{
    if (!st->core.view.doc || !st->renderer) return false;
    win_edit_tip_hide(st);
    prof_begin(st);
    edit_focus_window(st);
    st->pending_high = 0;

    int row, col;
    pixel_to_point(st, x, y, &row, &col, NULL);
    BrdView *v = &st->core.view;

    if (shift) {
        if (!v->has_selection && v->sel_mode != BRD_SEL_BLOCK) {
            st->core.anchor_row = v->caret_row;
            st->core.anchor_col = v->caret_col;
        }
        st->dragging    = true;
        st->drag_block  = false;
        st->word_drag   = false;
        st->last_cursor.x = x;
        st->last_cursor.y = y;
        if (v->sel_mode == BRD_SEL_BLOCK) {
            block_set_active(st, row,
                             (int32_t)cell_of_client_x(st, (float)x));
            brd_view_set_block(v, st->core.banchor_row, st->core.banchor_cell,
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
        st->core.banchor_row  = row;
        st->core.banchor_cell = (int32_t)cell_of_client_x(st, (float)x);
        block_set_active(st, row, st->core.banchor_cell);
        brd_view_set_block(v, st->core.banchor_row, st->core.banchor_cell,
                           row, v->caret_cell);
    } else {
        brd_view_clear_selection(v);
        int32_t cell = (int32_t)cell_of_client_x(st, (float)x);
        if (!wrap_on(st) && v->vspace) {
            set_caret_cell(st, row, cell, -1, true);
            col = v->caret_col;
        } else {
            set_caret(st, row, col, true);
        }
        st->core.anchor_row  = row;
        st->core.anchor_col  = col;
        st->core.banchor_row  = row;
        st->core.banchor_cell = cell;
        st->dragging      = true;
        st->drag_block    = false;
        st->word_drag     = false;
        st->last_cursor.x = x;
        st->last_cursor.y = y;
    }
    if (st->dragging && !st->headless) SetCapture(st->self);
    autoscroll_arm(st, x, y);
    caret_changed(st);
    prof_end(st, "click", 0.0);
    return true;
}

static void edit_mouse_up(EditState *st)
{
    if (st->dragging) {
        st->dragging = false;      /* before ReleaseCapture: the
                                    * resulting WM_CAPTURECHANGED
                                    * must see no active drag */
        drag_end(st);
        if (!st->headless) ReleaseCapture();
    }
}

static bool edit_wheel(EditState *st, UINT mods, int delta)
{
    if (!st->core.view.doc) return false;
    lex_quiet_touch();
    if (mods & MK_CONTROL) {
        st->wheel_zoom_acc += delta;
        int steps = st->wheel_zoom_acc / WHEEL_DELTA;
        st->wheel_zoom_acc -= steps * WHEEL_DELTA;
        if (steps && st->renderer) {
            /* sample before the metrics change: only a caret that was on
             * screen may be pulled back if the zoom pushes it out */
            bool reveal = caret_in_viewport(st);
            st->vt->set_zoom(st->renderer, steps);
            wrap_sync_layout(st);
            clamp_scroll(st);
            update_scrollbar(st);
            if (reveal)
                ensure_caret_visible(st);
            InvalidateRect(st->self, NULL, FALSE);
        }
        return true;
    }
    if ((mods & MK_SHIFT) && !(mods & MK_CONTROL)) {
        st->wheel_cells_acc += delta;
        int steps = st->wheel_cells_acc / WHEEL_DELTA;
        st->wheel_cells_acc -= steps * WHEEL_DELTA;
        if (steps) scroll_to_cells(st, st->core.view.h_scroll
                                     - steps * WHEEL_CELLS);
        return true;
    }
    st->wheel_lines_acc += delta;
    int steps = st->wheel_lines_acc / WHEEL_DELTA;
    st->wheel_lines_acc -= steps * WHEEL_DELTA;
    if (!steps) return true;
    UINT lines = WHEEL_LINES;
    if (!st->headless)
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    if (lines == WHEEL_PAGESCROLL)
        scroll_to_rows(st, st->core.view.v_scroll - steps * visible_rows(st));
    else if (lines)
        scroll_to_rows(st, st->core.view.v_scroll
                         - steps * (int32_t)lines);
    return true;
}

static void edit_resize(EditState *st, int w, int h)
{
    if (st->renderer)
        st->vt->resize(st->renderer, w, h);
    uint32_t sync = wrap_sync_layout(st);
    clamp_scroll(st);
    /* a reflow keeps the viewport content; do not yank it back to a
     * caret the user had scrolled out of view. The same-width WM_SIZE
     * that follows the reflow must not reveal either: the layout is
     * still converging and the reveal would be estimate-based. */
    bool width_changed = (sync & WRAP_SYNC_WIDTH_CHANGED) != 0;
    bool may_reveal = width_changed
        ? (sync & WRAP_SYNC_CARET_VISIBLE) != 0
        : !st->core.wrap_anchor;
    if (st->core.focused && may_reveal)
        ensure_caret_visible(st);
    update_scrollbar(st);
    scan_timer_sync(st);
    InvalidateRect(st->self, NULL, FALSE);
}

static bool edit_timer(EditState *st, UINT id)
{
    switch (id) {
    case TIMER_BLINK:
        st->core.view.caret_visible = !st->core.view.caret_visible;
        InvalidateRect(st->self, NULL, FALSE);
        return true;
    case TIMER_UNDO_SEAL:
        if (st->core.view.doc) brd_doc_undo_seal(st->core.view.doc);
        KillTimer(st->self, TIMER_UNDO_SEAL);
        return true;
    case TIMER_SCAN:
        scan_step_timer(st);
        return true;
    case TIMER_AUTOSCROLL:
        autoscroll_drive(st);
        return true;
    case TIMER_MARK:
        KillTimer(st->self, TIMER_MARK);
        st->lex_mark_done_t0.QuadPart = 0;
        InvalidateRect(st->self, NULL, FALSE);
        return true;
    }
    return false;
}

LRESULT CALLBACK edit_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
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
        case WM_RBUTTONDOWN: case WM_RBUTTONUP:
        case WM_RBUTTONDBLCLK: case WM_CONTEXTMENU:
        case WM_CAPTURECHANGED:
        case WM_MOUSEWHEEL: case WM_VSCROLL: case WM_HSCROLL:
            return 0;
        case WM_SETFOCUS:
            brd_edit_set_focus(&st->core, true);
            InvalidateRect(wnd, NULL, FALSE);
            return 0;
        case WM_KILLFOCUS:
            brd_edit_set_focus(&st->core, false);
            return 0;
        case WM_TIMER:
            if (wp == TIMER_SCAN) scan_step_timer(st);
            else if (wp == TIMER_MARK) edit_timer(st, TIMER_MARK);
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
        st->show_line_numbers = true;
        st->diag_tooltips = true;
        brd_edit_state_init(&st->core, NULL, NULL);
        /* win defaults: focus and bracket highlight arrive from
         * WM_SETFOCUS and the settings dialog, not from the state init */
        brd_edit_set_focus(&st->core, false);
        brd_edit_set_highlight_brackets(&st->core, false);
        SetWindowLongPtrW(wnd, GWLP_USERDATA, (LONG_PTR)st);
        return TRUE;

    case WM_NCDESTROY:
        if (st) {
            win_edit_tip_hide(st);
            if (st->tip) {
                DestroyWindow(st->tip);
                st->tip = NULL;
            }
            if (st->renderer) st->vt->destroy(st->renderer);
            brd_edit_state_close(&st->core);
            free(st);
        }
        SetWindowLongPtrW(wnd, GWLP_USERDATA, 0);
        return 0;

    case WM_CREATE:
        st->renderer = st->vt->create(wnd, window_dpi(wnd));
        if (!st->renderer) return -1;
        st->vt->set_gutter(st->renderer,
                           st->show_line_numbers && !st->preview);
        /* TIMER_SCAN is armed by scan_timer_sync() when work appears. */
        return 0;

    case WM_DESTROY:
        KillTimer(wnd, TIMER_BLINK);
        KillTimer(wnd, TIMER_UNDO_SEAL);
        KillTimer(wnd, TIMER_SCAN);
        KillTimer(wnd, TIMER_AUTOSCROLL);
        KillTimer(wnd, TIMER_MARK);
        st->scan_timer_on = false;
        return 0;

    case WM_DROPFILES:
        /* the top-level window owns the open flow and DragFinish */
        return SendMessageW(GetParent(wnd), WM_DROPFILES, wp, lp);

    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(wnd, &ps);
        if (st->renderer && st->core.view.doc) {
            scan_mark_sync(st);
            st->vt->draw(st->renderer, wnd, &st->core.view);
        } else {
            FillRect(ps.hdc, &ps.rcPaint,
                     (HBRUSH)GetStockObject(WHITE_BRUSH));
        }
        EndPaint(wnd, &ps);
        /* A frame just showed this viewport: if rows were evicted from the
         * store, arm the repair timer. Scrolling into an evicted area used
         * to stay on tier B until some unrelated event re-armed the scan. */
        scan_timer_sync(st);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE:
        edit_resize(st, LOWORD(lp), HIWORD(lp));
        return 0;

    case WM_SHOWWINDOW:
        /* Unsplit hides pane 1 without destroying it: drop its viewport pin
         * immediately, so the visible pane's sweep is not blocked by rows
         * of a pane nobody paints, and stop its scan timer (the next tick
         * would only reach the hidden-pane gate). Showing re-arms it. */
        if (wp) {
            scan_timer_sync(st);
        } else if (st->core.view.doc && !st->headless) {
            brd_lex_pin_clear(st->core.view.doc, (uintptr_t)st->pane);
            KillTimer(st->self, TIMER_SCAN);
            st->scan_timer_on = false;
        }
        return 0;

    case WM_VSCROLL: {
        if (!st->core.view.doc) break;
        win_edit_tip_hide(st);
        lex_quiet_touch();
        int32_t vp = visible_rows(st);
        int32_t target = st->core.view.v_scroll;
        switch (LOWORD(wp)) {
        case SB_LINEUP:      target--; break;
        case SB_LINEDOWN:    target++; break;
        case SB_PAGEUP:      target -= vp; break;
        case SB_PAGEDOWN:    target += vp; break;
        case SB_TOP:         target = 0; break;
        case SB_BOTTOM:      target = wrap_on(st) ? INT32_MAX
                                                   : st->core.view.doc->line_count;
                             break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: {
            /* HIWORD(lp) is 16-bit — thumb tracking must go through
             * GetScrollInfo(SIF_TRACKPOS); a failed query keeps the
             * current position instead of jumping to 0 */
            SCROLLINFO si = { .cbSize = sizeof(si), .fMask = SIF_TRACKPOS };
            if (!GetScrollInfo(wnd, SB_VERT, &si)) return 0;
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
        if (!st->core.view.doc) break;
        win_edit_tip_hide(st);
        lex_quiet_touch();
        int32_t vp = visible_cells(st);
        int32_t target = st->core.view.h_scroll;
        switch (LOWORD(wp)) {
        case SB_LINELEFT:    target--; break;
        case SB_LINERIGHT:   target++; break;
        case SB_PAGELEFT:    target -= vp; break;
        case SB_PAGERIGHT:   target += vp; break;
        case SB_LEFT:        target = 0; break;
        case SB_RIGHT:       target = wrap_on(st)
                                    ? (int32_t)brd_wrap_width(st->core.view.wrap_state)
                                    : (int32_t)st->core.view.doc->max_cells;
                             break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: {
            SCROLLINFO si = { .cbSize = sizeof(si), .fMask = SIF_TRACKPOS };
            if (!GetScrollInfo(wnd, SB_HORZ, &si)) return 0;
            target = si.nTrackPos;
            break;
        }
        default:
            return 0;
        }
        scroll_to_cells(st, target);
        return 0;
    }

    case WM_MOUSEWHEEL:
        win_edit_tip_hide(st);
        if (edit_wheel(st, LOWORD(wp), (int)(short)HIWORD(wp)))
            return 0;
        break;

    case WM_MOUSEACTIVATE:
        if (!st->app_active && st->core.view.has_selection) {
            /* VS Code rule: with a selection the activating click only
             * gives focus; without one the caret may follow the click */
            edit_focus_window(st);
            return MA_ACTIVATEANDEAT;
        }
        break;

    case WM_CONTEXTMENU: {
        if (!st->core.view.doc || !st->renderer) return 0;
        win_edit_tip_hide(st);
        if (lp == (LPARAM)-1) {
            if (!st->core.focused) edit_focus_window(st);
            send_context_menu(wnd, st);
            return 0;
        }
        POINT pt;
        pt.x = (int)(short)LOWORD(lp);
        pt.y = (int)(short)HIWORD(lp);
        POINT client = pt;
        ScreenToClient(wnd, &client);
        RECT cr;
        GetClientRect(wnd, &cr);
        if (PtInRect(&cr, client)) {
            int row, col;
            pixel_to_point(st, client.x, client.y, &row, &col, NULL);
            if (!point_in_selection(st, row, col, client.x)) {
                drop_block(st);
                brd_view_clear_selection(&st->core.view);
                set_caret(st, row, col, true);
                st->core.anchor_row = st->core.view.caret_row;
                st->core.anchor_col = st->core.view.caret_col;
                st->core.banchor_row = st->core.view.caret_row;
                st->core.banchor_cell =
                    (int32_t)cell_of_client_x(st, (float)client.x);
                finish_caret(st);
            }
        }
        if (!st->core.focused) edit_focus_window(st);
        SendMessageW(GetParent(wnd), BRED4WM_CONTEXT_MENU,
                     (WPARAM)wnd, (LPARAM)&pt);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        int x = (int)(short)LOWORD(lp);
        int y = (int)(short)HIWORD(lp);
        win_edit_tip_hide(st);
        lex_quiet_touch();
        if (edit_mouse_down(st, x, y, (wp & MK_SHIFT) != 0,
                            edit_key_alt(st, 0)))
            return 0;
        break;
    }

    case WM_MOUSEMOVE: {
        int x = (int)(short)LOWORD(lp);
        int y = (int)(short)HIWORD(lp);
        if (st->dragging) {
            win_edit_tip_hide(st);
            if (!st->core.view.doc) break;
            lex_quiet_touch();
            st->last_cursor.x = x;
            st->last_cursor.y = y;
            autoscroll_arm(st, x, y);
            drag_update(st, x, y);
            autoscroll_drive(st);
            return 0;
        }
        if (!st->core.view.doc) {
            win_edit_tip_hide(st);
            break;
        }
        if (!st->headless) {
            if (!st->tip_tracking) {
                TRACKMOUSEEVENT tme;
                memset(&tme, 0, sizeof tme);
                tme.cbSize = sizeof tme;
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = st->self;
                if (TrackMouseEvent(&tme)) st->tip_tracking = true;
            }
            tip_update(st, x, y);
        }
        break;
    }

    case WM_MOUSELEAVE:
        st->tip_tracking = false;
        win_edit_tip_hide(st);
        return 0;

    case WM_LBUTTONUP:
        edit_mouse_up(st);
        return 0;

    case WM_CAPTURECHANGED:
        /* capture lost without a button-up (Alt+Tab, another window,
         * a dialog): abort the drag, keep the selection as-is */
        if (st->dragging) drag_end(st);
        return 0;

    case WM_LBUTTONDBLCLK: {
        if (!st->core.view.doc || !st->renderer) break;
        win_edit_tip_hide(st);
        edit_focus_window(st);
        DWORD now = st->headless ? (st->headless_time += 1000)
                                 : GetMessageTime();
        DWORD dbl_ms = st->headless ? 500 : GetDoubleClickTime();
        int x = (int)(short)LOWORD(lp);
        int y = (int)(short)HIWORD(lp);
        int row, col;
        pixel_to_point(st, x, y, &row, &col, NULL);
        BrdView *v = &st->core.view;

        if (st->last_dblclk
            && now - st->last_dblclk <= dbl_ms
            && row == v->caret_row) {
            /* triple click: the whole logical row */
            brd_view_set_stream(v, row, 0, row, line_len_of(st, row));
            st->core.anchor_row = row;
            st->core.anchor_col = 0;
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
        st->core.anchor_row = row;
        st->core.anchor_col = (int)s;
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
        if (!st->core.view.doc) break;
        win_edit_tip_hide(st);
        lex_quiet_touch();
        UINT vk = (UINT)wp;
        bool ctrl  = edit_key_ctrl(st);
        bool alt   = edit_key_alt(st, lp);
        bool shift = edit_key_shift(st);
        if (vk == VK_APPS || (vk == VK_F10 && shift)) {
            send_context_menu(wnd, st);
            return 0;
        }
        if (exec_hotkey(st, vk, ctrl, alt, shift)) return 0;
        break;
    }

    case WM_SYSCHAR:
        /* Alt-letter/Alt+Backspace combos must not leak into WM_CHAR;
         * Alt+Space keeps its system-menu semantics */
        if ((WCHAR)wp != L' ') return 0;
        break;

    case WM_CHAR:
        win_edit_tip_hide(st);
        lex_quiet_touch();
        if (edit_char_input(st, (WCHAR)wp, edit_key_shift(st)))
            return 0;
        break;

    case BRED4WM_DOC_APPLY:
        win_edit_tip_hide(st);
        if (st->core.view.doc) {
            /* another pane edited the shared document: correct this
             * pane's caret/selection; scroll only clamps in place */
            const BrdEditNote *note = (const BrdEditNote *)lp;
            win_edit_invalidate_edit_rows(st, note->steps);
            if (note->wrap && note->wrap != note->steps)
                win_edit_invalidate_edit_rows(st, note->wrap);
            wrap_note_edit(st, note->wrap);
            int32_t ar = st->core.anchor_row, ac = st->core.anchor_col;
            brd_view_apply_edit(&st->core.view, note->steps);
            brd_view_apply_edit_point(&st->core.view, note->steps, &ar, &ac);
            st->core.anchor_row = ar;
            st->core.anchor_col = ac;
            goal_of_caret(st);
            bracket_refresh(st);
            clamp_scroll(st);
            update_scrollbar(st);
            scan_timer_sync(st);
            InvalidateRect(wnd, NULL, FALSE);
        }
        return 0;

    case BRED4WM_SCAN_PUBLISHED:
        /* max_cells became exact: scroll limits may have grown and a
         * caret parked short of the old max_scroll_h must come back */
        clamp_scroll(st);
        if (st->core.focused) ensure_caret_visible(st);
        update_scrollbar(st);
        InvalidateRect(wnd, NULL, FALSE);
        return 0;

    case BRED4WM_DIAG_PUBLISHED:
        win_edit_tip_hide(st);
        InvalidateRect(wnd, NULL, FALSE);
        return 0;

    case BRED4WM_SCAN_DONE:
        /* another pane's timer finished the shared scan: start this
         * pane's completion hold instead of freezing at its last value */
        lex_mark_hold_start(st);
        return 0;

    case WM_SETFOCUS:
        edit_gain_focus(st, (HWND)wp);
        return 0;

    case WM_KILLFOCUS:
        win_edit_tip_hide(st);
        edit_lose_focus(st, (HWND)wp);
        return 0;

    case WM_TIMER:
        if (edit_timer(st, (UINT)wp))
            return 0;
        break;

    case WM_DPICHANGED:
        break;   /* handled through win_edit_set_dpi from the top level */
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

void win_edit_debug_char(HWND edit, WCHAR ch, bool shift)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st) edit_char_input(st, ch, shift);
}

bool win_edit_debug_hover_text(HWND edit, int x, int y, WCHAR *out, int cap)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !out || cap <= 0) return false;
    out[0] = 0;
    const BrdDiagSpan *span = NULL;
    if (!diag_hover_target(st, x, y, &span)) return false;
    const char *msg = brd_diag_message(span->code);
    if (!msg || !msg[0]) return false;
    return MultiByteToWideChar(CP_UTF8, 0, msg, -1, out, cap) > 0;
}

void win_edit_debug_click(HWND edit, int x, int y, bool shift, bool alt)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st) return;
    if (edit_mouse_down(st, x, y, shift, alt))
        edit_mouse_up(st);
}

void win_edit_debug_wheel(HWND edit, UINT mods, int delta)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st) edit_wheel(st, mods, delta);
}

void win_edit_debug_resize(HWND edit, int w, int h)
{
    SetWindowPos(edit, NULL, 0, 0, w, h,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st) edit_resize(st, w, h);
}

void win_edit_debug_timer(HWND edit, UINT id)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st) edit_timer(st, id);
}

void win_edit_debug_focus(HWND edit, bool focused)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st) return;
    if (focused) {
        if (st->headless) edit_gain_focus(st, NULL);
        else SetFocus(st->self);
    } else if (st->headless) {
        edit_lose_focus(st, NULL);
    }
}

void win_edit_debug_modifiers(HWND edit, bool ctrl, bool alt, bool shift)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st) return;
    st->headless_ctrl  = ctrl;
    st->headless_alt   = alt;
    st->headless_shift = shift;
}

void win_edit_debug_advance_ms(HWND edit, int ms)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st && ms > 0) st->headless_us += (uint64_t)ms * 1000;
}
