#include "win_edit_internal.h"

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
    win_edit_tip_hide(st);
    /* wrap layout width follows win's floor (visible_cells = floor + 1) */
    BrdEditViewport vp = { visible_rows(st), visible_cells(st) - 1 };
    brd_edit_swap_doc(&st->core, doc, &vp);
    /* per-document input state: nothing may leak into the next file */
    win_edit_lex_quiet_reset();
    st->pending_high  = 0;
    st->dragging      = false;
    st->drag_block    = false;
    st->word_drag     = false;
    st->autoscroll_dir   = 0;
    st->autoscroll_dir_x = 0;
    st->autoscroll_frac  = 0.0;
    st->autoscroll_frac_x = 0.0;
    KillTimer(edit, TIMER_AUTOSCROLL);
    KillTimer(edit, TIMER_MARK);
    st->lex_mark_done_t0.QuadPart = 0;
    if (st->vt && st->renderer)
        st->vt->set_scan_mark(st->renderer, -1.0f);
    st->last_dblclk   = 0;
    st->wheel_zoom_acc  = 0;
    st->wheel_lines_acc = 0;
    st->wheel_cells_acc = 0;
    clamp_scroll(st);
    update_scrollbar(st);
    lex_prime(st);
    diag_prime(st);
    scan_timer_sync(st);
    InvalidateRect(edit, NULL, FALSE);
    SendMessageW(GetParent(edit), BRED4WM_CARET, (WPARAM)edit, 0);
}

void win_edit_set_theme(HWND edit, const BrdTheme *theme)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->vt || !theme) return;
    if (st->theme_valid && memcmp(&st->theme, theme, sizeof *theme) == 0)
        return;
    st->theme = *theme;
    st->theme_valid = true;
    st->vt->set_theme(st->renderer, theme);
    InvalidateRect(edit, NULL, FALSE);
}

void win_edit_lex_refresh(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st) return;
    win_edit_tip_hide(st);
    win_edit_lex_quiet_reset();
    st->lex_chunk = 0;
    KillTimer(edit, TIMER_MARK);
    st->lex_mark_done_t0.QuadPart = 0;
    if (st->vt && st->renderer)
        st->vt->set_scan_mark(st->renderer, -1.0f);
    lex_prime(st);
    diag_prime(st);
    bracket_refresh(st);
    scan_timer_sync(st);
    InvalidateRect(edit, NULL, FALSE);
}

void win_edit_diag_refresh(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st) return;
    win_edit_tip_hide(st);
    diag_prime(st);
    scan_timer_sync(st);
    InvalidateRect(edit, NULL, FALSE);
}

void win_edit_set_diag_tooltips(HWND edit, bool on)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || st->diag_tooltips == on) return;
    st->diag_tooltips = on;
    if (!on) win_edit_tip_hide(st);
}

void win_edit_debug_lex_stats(HWND edit, unsigned *out_ticks,
                              unsigned *out_invalidations)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (out_ticks) *out_ticks = st ? st->lex_ticks : 0;
    if (out_invalidations)
        *out_invalidations = st ? st->lex_invalidations : 0;
}

bool win_edit_debug_scan_timer(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    return st && st->scan_timer_on;
}

float win_edit_debug_scan_mark(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    return st ? scan_mark_progress(st) : -1.0f;
}

void win_edit_debug_metrics(HWND edit, int *out_cells, int *out_rows)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (out_cells) *out_cells = st ? visible_cells(st) : 0;
    if (out_rows)  *out_rows  = st ? visible_rows(st) : 0;
}

void win_edit_set_find_open(HWND edit, bool open)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st) st->find_open = open;
}

void win_edit_set_wrap(HWND edit, bool on)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->core.view.doc || st->preview) return;
    BrdView *v = &st->core.view;
    if (on == wrap_on(st)) return;
    wrap_anchor_clear(st);

    if (on) {
        if (!wrap_ensure_layout(st)) return;
        /* a block drag cannot survive into wrap mode */
        st->drag_block = false;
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
        st->core.wrap_anchor      = true;
        st->core.wrap_anchor_line = top;
        st->core.wrap_anchor_row  = 0;
        st->core.wrap_anchor_vrow = v->v_scroll;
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
    scan_timer_sync(st);
    InvalidateRect(edit, NULL, FALSE);
    win_log(WIN_LOG_INFO, "wrap: %d", (int)on);
}

bool win_edit_get_wrap(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    return st && wrap_on(st);
}

void win_edit_set_vspace(HWND edit, bool on)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->core.view.doc || st->preview) return;
    BrdView *v = &st->core.view;
    if (v->vspace == on) return;
    v->vspace = on;
    if (!on && v->caret_cell >= 0 && v->sel_mode != BRD_SEL_BLOCK)
        set_caret(st, v->caret_row, v->caret_col, true);
    clamp_scroll(st);
    if (st->core.focused) ensure_caret_visible(st);
    update_scrollbar(st);
    InvalidateRect(edit, NULL, FALSE);
    win_log(WIN_LOG_INFO, "vspace: %d", (int)on);
}

void win_edit_set_invisibles(HWND edit, bool on)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->core.view.doc || st->preview) return;
    if (st->core.view.show_invisibles == on) return;
    st->core.view.show_invisibles = on;
    InvalidateRect(edit, NULL, FALSE);
    win_log(WIN_LOG_INFO, "invisibles: %d", (int)on);
}

bool win_edit_get_invisibles(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    return st && st->core.view.show_invisibles;
}

void win_edit_set_crosshair(HWND edit, bool on)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || st->core.view.show_crosshair == on) return;
    st->core.view.show_crosshair = on;
    InvalidateRect(edit, NULL, FALSE);
}

void win_edit_set_line_numbers(HWND edit, bool on)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || st->show_line_numbers == on) return;
    st->show_line_numbers = on;
    if (st->preview) return;
    if (st->renderer) st->vt->set_gutter(st->renderer, on);
    if (!st->core.view.doc) return;

    wrap_sync_layout(st);
    clamp_scroll(st);
    if (st->core.focused) ensure_caret_visible(st);
    update_scrollbar(st);
    scan_timer_sync(st);
    InvalidateRect(edit, NULL, FALSE);
    win_log(WIN_LOG_INFO, "line numbers: %d", (int)on);
}

bool win_edit_get_line_numbers(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    return st && st->show_line_numbers;
}

void win_edit_set_highlight_brackets(HWND edit, bool on)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || st->core.brackets_enabled == on) return;
    brd_edit_set_highlight_brackets(&st->core, on);
    st->core.brk_doc_id  = 0;
    st->core.brk_version = 0;
    bracket_refresh(st);
    InvalidateRect(edit, NULL, FALSE);
    win_log(WIN_LOG_INFO, "bracket highlight: %d", (int)on);
}

bool win_edit_get_highlight_brackets(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    return st && st->core.brackets_enabled;
}

void win_edit_set_preview(HWND edit, bool on)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || st->preview == on) return;
    st->preview = on;
    if (st->renderer)
        st->vt->set_gutter(st->renderer, st->show_line_numbers && !on);
    if (on) {
        st->preview_saved_crosshair = st->core.view.show_crosshair;
        st->preview_saved_invisibles = st->core.view.show_invisibles;
        st->core.view.show_crosshair = false;
        st->core.view.show_invisibles = false;
        KillTimer(edit, TIMER_BLINK);
        st->core.view.caret_visible = false;
        st->dragging = false;
        st->core.view.h_scroll = 0;
        ShowScrollBar(edit, SB_BOTH, FALSE);
    } else {
        st->core.view.show_crosshair = st->preview_saved_crosshair;
        st->core.view.show_invisibles = st->preview_saved_invisibles;
        wrap_sync_layout(st);
        clamp_scroll(st);
        if (st->core.focused) ensure_caret_visible(st);
        update_scrollbar(st);
        scan_timer_sync(st);
    }
    InvalidateRect(edit, NULL, TRUE);
}

void win_edit_copy_view(HWND dst, HWND src)
{
    if (!dst || dst == src) return;
    EditState *s = (EditState *)GetWindowLongPtrW(src, GWLP_USERDATA);
    EditState *d = (EditState *)GetWindowLongPtrW(dst, GWLP_USERDATA);
    if (!s || !d || !d->core.view.doc || d->core.view.doc != s->core.view.doc) return;

    BrdView *v = &d->core.view;
    brd_view_assign(v, &s->core.view, true);
    if (v->sel_mode == BRD_SEL_BLOCK) {
        v->caret_voff = 0;          /* block corners are plain cells */
    } else if (v->caret_cell >= 0) {
        if (!v->vspace || v->wrap) {
            set_caret(d, v->caret_row, v->caret_col, true);
        } else {
            int32_t cells = (int32_t)brd_grid_line_cells(v->doc,
                                                         v->caret_row);
            v->caret_voff = v->caret_cell > cells
                ? v->caret_cell - cells : 0;
        }
    }
    d->core.anchor_row   = s->core.anchor_row;
    d->core.anchor_col   = s->core.anchor_col;
    d->core.banchor_row  = s->core.banchor_row;
    d->core.banchor_cell = s->core.banchor_cell;
    d->core.reload_valid    = s->core.reload_valid;
    d->core.reload_off      = s->core.reload_off;
    d->core.reload_line_off = s->core.reload_line_off;
    d->core.reload_at_eol   = s->core.reload_at_eol;
    d->core.reload_affinity = s->core.reload_affinity;
    d->core.reload_doc_id   = s->core.reload_doc_id;
    d->core.reload_version  = s->core.reload_version;
    d->core.reload_row      = s->core.reload_row;
    d->core.reload_col      = s->core.reload_col;
    wrap_anchor_clear(d);
    goal_of_caret(d);
    clamp_scroll(d);
    if (v->wrap && v->wrap_state) ensure_caret_visible(d);
    update_scrollbar(d);
    InvalidateRect(dst, NULL, FALSE);
}

/* Reload As: bring back the pane's view against the reloaded document —
 * scroll/caret/selection are clamped to the new geometry. Display
 * settings and timers of the pane stay as they were. */
static int snap_col_here(EditState *st, int row, uint32_t col)
{
    BrdView *v = &st->core.view;
    if (!v->doc || row < 0 || row >= v->doc->line_count) return 0;
    if (v->wrap && wrap_ensure_layout(st)
        && brd_wrap_ensure_line(v->wrap_state, v->doc, row)) {
        uint32_t sb, sc;
        if (brd_wrap_snap_byte(v->wrap_state, v->doc, row, col, &sb, &sc)) {
            brd_deriv_note_cell(v->doc, row, sb, sc);
            return (int)sb;
        }
    }
    return (int)brd_doc_snap_col(v->doc, row, col);
}

void win_edit_restore_view(HWND edit, const BrdView *snapshot)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !snapshot || !st->core.view.doc) return;
    wrap_anchor_clear(st);

    BrdView *v = &st->core.view;
    BrdDoc *doc      = v->doc;

    int row = snapshot->caret_row;
    if (row < 0) row = 0;
    if (row >= doc->line_count) row = doc->line_count - 1;
    int col = snapshot->caret_col < 0
        ? 0
        : snap_col_here(st, row, (uint32_t)snapshot->caret_col);

    brd_view_assign(v, snapshot, true);
    v->caret_affinity  = snapshot->caret_affinity == BRD_WRAP_AFFINITY_END
        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
    if (v->wrap) {
        /* the snapshot's v_scroll is logical (it comes from get_view):
         * in a wrapped pane the caret drives the view instead */
        v->h_scroll = 0;
        v->v_scroll = 0;
        wrap_sync_layout(st);
    }
    brd_view_clear_selection(v);
    set_caret(st, row, col, true);
    if (snapshot->caret_cell >= 0 && !wrap_on(st) && v->vspace)
        set_caret_cell(st, row, snapshot->caret_cell, -1, true);

    st->core.anchor_row  = v->caret_row;
    st->core.anchor_col  = v->caret_col;
    st->core.banchor_row = v->caret_row;
    st->core.banchor_cell = (int32_t)edit_cell_of_col(st, v->caret_row,
                                                 (uint32_t)v->caret_col);
    goal_of_caret(st);
    if (wrap_on(st)) {
        /* Rows above the caret are estimates (one row each) until the
         * scan measures them, so the usual reveal can park the viewport
         * short and leave the caret off screen. Pin the caret's row as
         * the viewport top and keep it anchored while the scan refines. */
        uint32_t cell = wrap_caret_cell(st);
        BrdWrapAffinity aff = v->caret_affinity == BRD_WRAP_AFFINITY_END
            ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
        uint32_t rrow = brd_wrap_row_of_cell(v->wrap_state, doc, v->caret_row,
                                             cell, aff);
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
    if (st->core.focused || wrap_on(st)) ensure_caret_visible(st);
    update_scrollbar(st);
    InvalidateRect(st->self, NULL, FALSE);
}

void win_edit_restore_view_at_cell(HWND edit, const BrdView *snapshot,
                                   int32_t caret_cell)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !snapshot || !st->core.view.doc) return;

    BrdView snap = *snapshot;
    int row = snap.caret_row;
    if (row < 0) row = 0;
    if (row >= st->core.view.doc->line_count) row = st->core.view.doc->line_count - 1;
    if (caret_cell >= 0) {
        uint32_t col = UINT32_MAX;
        BrdView *v = &st->core.view;
        if (v->wrap && wrap_ensure_layout(st)
            && brd_wrap_ensure_line(v->wrap_state, v->doc, row)
            && brd_wrap_cell_col(v->wrap_state, v->doc, row,
                                 (uint32_t)caret_cell, &col)) {
            uint32_t note_cell;
            if (brd_wrap_byte_cell(v->wrap_state, v->doc, row, col,
                                   &note_cell))
                brd_deriv_note_cell(v->doc, row, col, note_cell);
        } else {
            col = brd_grid_col_of_cell(st->core.view.doc, row, caret_cell);
        }
        if (col != UINT32_MAX) snap.caret_col = (int32_t)col;
    }
    win_edit_restore_view(edit, &snap);
}

static uint8_t affinity_of(uint8_t a)
{
    return a == BRD_WRAP_AFFINITY_END ? BRD_WRAP_AFFINITY_END
                                      : BRD_WRAP_AFFINITY_START;
}

static bool restore_source_impl(EditState *st, HWND edit,
                                const BrdView *snapshot,
                                size_t src_off, size_t line_off,
                                bool at_eol, uint8_t affinity)
{
    BrdDoc *doc = st->core.view.doc;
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
    snap.caret_affinity = affinity_of(affinity);
    win_edit_restore_view(edit, &snap);
    return true;
}

void win_edit_restore_view_at_source(HWND edit, const BrdView *snapshot,
                                     size_t src_off, size_t line_off,
                                     bool at_eol, uint8_t affinity)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !snapshot || !st->core.view.doc) return;
    if (!restore_source_impl(st, edit, snapshot, src_off, line_off,
                              at_eol, affinity))
        win_edit_restore_view(edit, snapshot);
}

bool win_edit_capture_persist(HWND edit, const BrdSaveOpts *disk_opts,
                              BrdViewPersist *out)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->core.view.doc || !out) return false;

    BrdView v;
    win_edit_get_view(edit, &v);

    brd_view_persist_init(out);
    out->flags = BRD_VIEW_HAS_CARET | BRD_VIEW_HAS_SCROLL;
    out->caret_row = v.caret_row;
    out->caret_col = v.caret_col;
    out->caret_cell = v.caret_cell;
    if (out->caret_cell < 0) {
        out->caret_cell = edit_cell_of_col(st, v.caret_row,
                                           v.caret_col < 0
                                               ? 0 : (uint32_t)v.caret_col);
    }
    if (out->caret_cell >= 0) out->flags |= BRD_VIEW_HAS_CELL;
    out->caret_affinity = affinity_of(v.caret_affinity);
    out->h_scroll = v.h_scroll;
    out->v_scroll = v.v_scroll;

    int row = v.caret_row;
    if (row < 0) row = 0;
    if (row >= v.doc->line_count) row = v.doc->line_count - 1;
    uint32_t col = v.caret_col < 0 ? 0 : (uint32_t)v.caret_col;
    uint32_t len = brd_doc_line_len(v.doc, row);
    if (col > len) col = len;
    out->src_at_eol = col == len;

    if (!disk_opts || !v.doc->file) return true;

    BrdSourceOffsets so;
    if (!brd_doc_source_offsets(v.doc, disk_opts, row, col, &so))
        return true;
    out->flags |= BRD_VIEW_HAS_SOURCE;
    out->src_off = (uint64_t)so.caret;
    out->src_line_off = (uint64_t)so.line;
    return true;
}

void win_edit_restore_view_persist(HWND edit, const BrdViewPersist *p)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !p || !st->core.view.doc) return;

    BrdView v;
    memset(&v, 0, sizeof v);
    v.doc = st->core.view.doc;
    v.caret_row = p->caret_row;
    v.caret_col = p->caret_col;
    v.caret_cell = p->caret_cell;
    v.caret_affinity = affinity_of(p->caret_affinity);
    v.h_scroll = p->h_scroll;
    v.v_scroll = p->v_scroll;
    if (!(p->flags & BRD_VIEW_HAS_SOURCE) && p->src_at_eol) {
        int row = v.caret_row;
        if (row < 0) row = 0;
        if (row >= v.doc->line_count) row = v.doc->line_count - 1;
        v.caret_row = row;
        v.caret_col = (int32_t)brd_doc_line_len(v.doc, row);
    }

    if (p->flags & BRD_VIEW_HAS_SOURCE) {
        if (restore_source_impl(st, edit, &v, (size_t)p->src_off,
                                (size_t)p->src_line_off,
                                p->src_at_eol != 0, p->caret_affinity)) {
            /* The source anchor wins over the byte caret, but a matching
             * restored position still carries the virtual/intra cell. */
            BrdView *cur = &st->core.view;
            if ((p->flags & BRD_VIEW_HAS_CELL) && p->caret_cell >= 0
                && !wrap_on(st) && cur->vspace
                && cur->caret_row == p->caret_row
                && cur->caret_col == p->caret_col) {
                set_caret_cell(st, cur->caret_row, p->caret_cell, -1, true);
                clamp_scroll(st);
                if (st->core.focused) ensure_caret_visible(st);
                update_scrollbar(st);
                InvalidateRect(edit, NULL, FALSE);
            }
            return;
        }
    }
    if ((p->flags & BRD_VIEW_HAS_CELL) && p->caret_cell >= 0) {
        win_edit_restore_view_at_cell(edit, &v, p->caret_cell);
    } else {
        win_edit_restore_view(edit, &v);
    }
}

bool win_edit_capture_reload_anchor(HWND edit, const BrdSaveOpts *disk_opts,
                                    WinEditReloadAnchor *out)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !out) return false;
    memset(out, 0, sizeof *out);
    brd_view_persist_init(&out->view);
    if (!st->core.view.doc) return false;
    if (!win_edit_capture_persist(edit, disk_opts, &out->view))
        return false;

    BrdView *v = &st->core.view;
    if (disk_opts && v->doc->file
        && st->core.reload_valid
        && v->doc->doc_id == st->core.reload_doc_id
        && v->doc->content_version == st->core.reload_version
        && v->caret_row == st->core.reload_row
        && v->caret_col == st->core.reload_col) {
        out->view.flags |= BRD_VIEW_HAS_SOURCE;
        out->view.src_off = st->core.reload_off;
        out->view.src_line_off = st->core.reload_line_off;
        out->view.src_at_eol = st->core.reload_at_eol ? 1 : 0;
        out->view.caret_affinity = affinity_of(st->core.reload_affinity);
        out->sticky = true;
        return true;
    }
    st->core.reload_valid = false;
    return true;
}

void win_edit_restore_reload_anchor(HWND edit, const BrdView *snapshot,
                                    const WinEditReloadAnchor *anchor)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !anchor || !st->core.view.doc) return;
    (void)snapshot;
    BrdDoc *doc = st->core.view.doc;
    const BrdViewPersist *p = &anchor->view;

    if (p->flags & BRD_VIEW_HAS_SOURCE) {
        BrdView snap;
        memset(&snap, 0, sizeof snap);
        snap.doc = doc;
        snap.caret_row = p->caret_row;
        snap.caret_col = p->caret_col;
        snap.caret_cell = -1;
        snap.caret_voff = 0;
        snap.caret_affinity = affinity_of(p->caret_affinity);
        snap.h_scroll = p->h_scroll;
        snap.v_scroll = p->v_scroll;
        if (restore_source_impl(st, edit, &snap, (size_t)p->src_off,
                                (size_t)p->src_line_off,
                                p->src_at_eol != 0, p->caret_affinity)) {
            st->core.reload_valid    = true;
            st->core.reload_off      = (uint64_t)p->src_off;
            st->core.reload_line_off = (uint64_t)p->src_line_off;
            st->core.reload_at_eol   = p->src_at_eol != 0;
            st->core.reload_affinity = affinity_of(p->caret_affinity);
            st->core.reload_doc_id   = doc->doc_id;
            st->core.reload_version  = doc->content_version;
            st->core.reload_row      = st->core.view.caret_row;
            st->core.reload_col      = st->core.view.caret_col;
            return;
        }
    }

    st->core.reload_valid = false;
    BrdViewPersist fallback = *p;
    fallback.flags &= ~BRD_VIEW_HAS_SOURCE;
    win_edit_restore_view_persist(edit, &fallback);
}

void win_edit_reload_anchor_clear(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st) st->core.reload_valid = false;
}

void win_edit_get_caret(HWND edit, int *out_line, int *out_col)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    int row = 0, col = 0;
    if (st && st->core.view.doc) {
        row = st->core.view.caret_row;
        col = st->core.view.caret_col;
        if (st->core.view.caret_cell >= 0 && !wrap_on(st)) {
            /* cell-first caret: the visual column is the truth */
            col = (int)st->core.view.caret_cell;
        } else {
            BrdDeriv *d = brd_grid_ensure_map_whole(st->core.view.doc, row);
            if (d) col = (int)brd_grid_char_col(d, (uint32_t)col);
        }
    }
    *out_line = row + 1;
    *out_col  = col + 1;
}

void win_edit_goto_line(HWND edit, int line)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->core.view.doc) return;
    BrdDoc *doc = st->core.view.doc;

    int row = line > 0 ? line - 1 : 0;
    if (row >= doc->line_count) row = doc->line_count - 1;

    drop_block(st);
    brd_view_clear_selection(&st->core.view);
    st->core.view.caret_affinity = BRD_WRAP_AFFINITY_START;
    set_caret(st, row, 0, true);
    st->core.anchor_row   = st->core.view.caret_row;
    st->core.anchor_col   = st->core.view.caret_col;
    st->core.banchor_row  = st->core.view.caret_row;
    st->core.banchor_cell = 0;
    finish_caret(st);
}

void win_edit_get_char_at_caret(HWND edit, WCHAR *out, int out_cap)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (out_cap > 0) out[0] = 0;
    if (!st || !st->core.view.doc || out_cap < 3) return;
    int row = st->core.view.caret_row, col = st->core.view.caret_col;
    if (row < 0 || row >= st->core.view.doc->line_count || col < 0) return;

    BrdLineBytes lb = brd_doc_line_bytes(st->core.view.doc, row);
    if ((uint32_t)col >= lb.len) return;

    uint32_t off = (uint32_t)col;
    uint32_t end = off + brd_sesc_seq_len(lb.ptr + off, lb.len - off);
    BrdCluster c;
    if (brd_cluster_next(lb.ptr, lb.len, off, st->core.view.doc->tab_size, 0, &c))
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
    if (st->core.focused) ensure_caret_visible(st);
    update_scrollbar(st);
    InvalidateRect(edit, NULL, FALSE);
}

void win_edit_set_font_pt(HWND edit, int pt)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->vt || !st->renderer) return;
    bool reveal = caret_in_viewport(st);
    st->vt->set_font_pt(st->renderer, pt);
    wrap_sync_layout(st);
    clamp_scroll(st);
    update_scrollbar(st);
    if (reveal) ensure_caret_visible(st);
    InvalidateRect(edit, NULL, FALSE);
}

void win_edit_set_tab_size(HWND edit, int tab_size)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->core.view.doc) return;
    BrdView *v = &st->core.view;
    brd_doc_set_tab_size(v->doc, tab_size);
    if (v->sel_mode == BRD_SEL_BLOCK && v->caret_cell >= 0) {
        int col = col_of_cell(st, v->caret_row, v->caret_cell);
        if (col >= 0) v->caret_col = col;
    } else if (v->caret_cell >= 0) {
        /* a wider tab stop can move the line end past a virtual cell */
        uint32_t cells = 0;
        if (brd_grid_line_cells_bounded(v->doc, v->caret_row,
                                        BRD_GRID_MARK_CELLS, &cells)
            && v->caret_cell > (int32_t)cells)
            v->caret_voff = v->caret_cell - (int32_t)cells;
        else
            set_caret(st, v->caret_row, v->caret_col, false);
    }
    uint32_t goal_cells = 0;
    if (v->caret_cell >= 0
        || brd_grid_line_cells_bounded(v->doc, v->caret_row,
                                       BRD_GRID_MARK_CELLS, &goal_cells))
        goal_of_caret(st);
    if (wrap_on(st)) wrap_sync_layout(st);
    clamp_scroll(st);
    update_scrollbar(st);
    if (st->core.focused) ensure_caret_visible(st);
    InvalidateRect(edit, NULL, FALSE);
}

void win_edit_set_indent_mode(HWND edit, BrdIndentMode mode)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->core.view.doc) return;
    brd_doc_set_indent_mode(st->core.view.doc, mode);
}

void win_edit_exec_command(HWND edit, WinEditCmd cmd, bool extend)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st) {
        st->pending_high = 0;
        edit_exec(st, cmd, extend);
    }
}

bool win_edit_can_copy(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->core.view.doc) return false;
    const BrdView *v = &st->core.view;
    if (!v->has_selection) return false;
    if (v->sel_mode == BRD_SEL_BLOCK) return v->blk_c1 > v->blk_c0;
    if (v->sel_mode != BRD_SEL_STREAM) return false;
    return v->sel_row0 != v->sel_row1 || v->sel_col0 != v->sel_col1;
}

void win_edit_get_view(HWND edit, BrdView *out)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !out) return;
    *out = st->core.view;
    /* the saved view is always logical: a wrapped pane stores its top
     * visual row, so convert it here (persisted formats stay logical) */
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
    if (st && out) *out = st->core.view;   /* raw state, wrap fields included */
}

void win_edit_debug_set_selection(HWND edit, int anchor_row, int anchor_col,
                                  int caret_row, int caret_col)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->core.view.doc) return;
    BrdDoc *doc = st->core.view.doc;

    if (anchor_row < 0) anchor_row = 0;
    if (anchor_row >= doc->line_count) anchor_row = doc->line_count - 1;
    int alen = (int)brd_doc_line_len(doc, anchor_row);
    if (anchor_col < 0) anchor_col = 0;
    if (anchor_col > alen) anchor_col = alen;
    anchor_col = snap_col_here(st, anchor_row, (uint32_t)anchor_col);

    if (caret_row < 0) caret_row = 0;
    if (caret_row >= doc->line_count) caret_row = doc->line_count - 1;
    int clen = (int)brd_doc_line_len(doc, caret_row);
    if (caret_col < 0) caret_col = 0;
    if (caret_col > clen) caret_col = clen;
    caret_col = snap_col_here(st, caret_row, (uint32_t)caret_col);

    st->core.anchor_row = anchor_row;
    st->core.anchor_col = anchor_col;
    brd_view_set_stream(&st->core.view, anchor_row, anchor_col,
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
    if (!st || !st->core.view.doc) return;
    BrdDoc *doc = st->core.view.doc;

    if (anchor_row < 0) anchor_row = 0;
    if (anchor_row >= doc->line_count) anchor_row = doc->line_count - 1;
    if (anchor_cell < 0) anchor_cell = 0;
    if (caret_row < 0) caret_row = 0;
    if (caret_row >= doc->line_count) caret_row = doc->line_count - 1;
    if (caret_cell < 0) caret_cell = 0;

    st->core.banchor_row  = anchor_row;
    st->core.banchor_cell = anchor_cell;
    brd_view_set_block(&st->core.view, anchor_row, anchor_cell,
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
    if (out_view)       *out_view = st->core.view;
    if (out_anchor_row) *out_anchor_row = st->core.anchor_row;
    if (out_anchor_col) *out_anchor_col = st->core.anchor_col;
    if (out_banchor_row)  *out_banchor_row = st->core.banchor_row;
    if (out_banchor_cell) *out_banchor_cell = st->core.banchor_cell;
}

void win_edit_debug_hotkey(HWND edit, UINT vk, bool ctrl, bool alt, bool shift)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st) exec_hotkey(st, vk, ctrl, alt, shift);
}

void win_edit_debug_tab(HWND edit, bool shift)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st) {
        BrdEditViewport vp = win_edit_viewport(st);
        brd_edit_tab(&st->core, shift, win_edit_now_us(st), &vp);
    }
}

int32_t win_edit_debug_goal(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    return st ? st->core.goal_cell : 0;
}

void win_edit_debug_set_affinity(HWND edit, bool at_row_end)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st) return;
    st->core.view.caret_affinity = at_row_end ? BRD_WRAP_AFFINITY_END
                                         : BRD_WRAP_AFFINITY_START;
}

void win_edit_debug_wrap(HWND edit, uint32_t *out_width,
                         uint64_t *out_total_rows, int64_t *out_caret_vrow)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    bool on = st && wrap_on(st);
    if (out_width)
        *out_width = on ? brd_wrap_width(st->core.view.wrap_state) : 0u;
    if (out_total_rows)
        *out_total_rows = on ? brd_wrap_total_rows(st->core.view.wrap_state) : 0u;
    if (out_caret_vrow)
        *out_caret_vrow = on ? (int64_t)wrap_caret_visual(st) : -1;
}

int win_edit_debug_wrap_lines(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !wrap_on(st)) return -1;
    return brd_wrap_line_count(st->core.view.wrap_state);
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
        if (st->core.focused && st->core.view.doc) restart_blink(st);
    } else {
        KillTimer(st->self, TIMER_BLINK);
        st->core.view.caret_visible = false;
        InvalidateRect(st->self, NULL, FALSE);
    }
}

void win_edit_notify_settings_changed(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->core.focused || !st->core.view.doc) return;
    restart_blink(st);
}