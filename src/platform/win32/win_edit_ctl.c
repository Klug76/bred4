#include "win_edit_internal.h"

void kill_seal(EditState *st)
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
    st->dragging      = false;
    st->drag_block    = false;
    st->word_drag     = false;
    st->autoscroll_dir   = 0;
    st->autoscroll_dir_x = 0;
    st->autoscroll_frac  = 0.0;
    st->autoscroll_frac_x = 0.0;
    KillTimer(edit, TIMER_AUTOSCROLL);
    st->last_dblclk   = 0;
    st->wheel_zoom_acc  = 0;
    st->wheel_lines_acc = 0;
    st->wheel_cells_acc = 0;
    st->anchor_row    = 0;
    st->anchor_col    = 0;
    st->banchor_row   = 0;
    st->banchor_cell  = 0;
    st->reload_src_valid = false;
    st->find_hit_valid = false;
    clamp_scroll(st);
    update_scrollbar(st);
    scan_timer_sync(st);
    InvalidateRect(edit, NULL, FALSE);
    SendMessageW(GetParent(edit), BRED4WM_CARET, (WPARAM)edit, 0);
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
    if (!st || !st->view.doc || st->preview) return;
    BrdView *v = &st->view;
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
    scan_timer_sync(st);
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
    d->reload_src_valid = s->reload_src_valid;
    d->reload_src_off = s->reload_src_off;
    d->reload_src_line_off = s->reload_src_line_off;
    d->reload_src_at_eol = s->reload_src_at_eol;
    d->reload_src_affinity = s->reload_src_affinity;
    d->reload_src_doc_id = s->reload_src_doc_id;
    d->reload_src_version = s->reload_src_version;
    d->reload_src_row = s->reload_src_row;
    d->reload_src_col = s->reload_src_col;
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
static int snap_col_here(EditState *st, int row, uint32_t col)
{
    BrdView *v = &st->view;
    if (!v->doc || row < 0 || row >= v->doc->line_count) return 0;
    if (v->wrap && wrap_ensure_layout(st)
        && brd_wrap_ensure_line(v->wrap_state, v->doc, row)) {
        uint32_t sb, sc;
        if (brd_wrap_snap_byte(v->wrap_state, v->doc, row, col, &sb, &sc)) {
            brd_grid_note_cell(v->doc, row, sb, sc);
            return (int)sb;
        }
    }
    return (int)brd_doc_snap_col(v->doc, row, col);
}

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
        : snap_col_here(st, row, (uint32_t)snapshot->caret_col);

    *v = *snapshot;
    v->doc             = doc;
    v->show_invisibles = show_inv;
    v->caret_visible   = blink;
    v->overwrite       = overwrite;
    v->show_crosshair  = crosshair;
    v->wrap            = wrap;
    v->wrap_state      = wstate;
    v->caret_affinity  = snapshot->caret_affinity == BRD_WRAP_AFFINITY_END
        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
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
    st->banchor_cell = (int32_t)edit_cell_of_col(st, v->caret_row,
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
        uint32_t col = UINT32_MAX;
        BrdView *v = &st->view;
        if (v->wrap && wrap_ensure_layout(st)
            && brd_wrap_ensure_line(v->wrap_state, v->doc, row)
            && brd_wrap_cell_col(v->wrap_state, v->doc, row,
                                 (uint32_t)caret_cell, &col)) {
            uint32_t note_cell;
            if (brd_wrap_byte_cell(v->wrap_state, v->doc, row, col,
                                   &note_cell))
                brd_grid_note_cell(v->doc, row, col, note_cell);
        } else {
            col = brd_grid_col_of_cell(st->view.doc, row, caret_cell);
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

bool win_edit_capture_reload_anchor(HWND edit, const BrdSaveOpts *disk_opts,
                                    WinEditReloadAnchor *out)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !out) return false;
    memset(out, 0, sizeof *out);
    out->cell = -1;

    BrdView *v = &st->view;
    if (!v->doc) return false;

    int row = v->caret_row;
    if (row < 0) row = 0;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    uint32_t len = brd_doc_line_len(v->doc, row);
    uint32_t col = v->caret_col < 0 ? 0 : (uint32_t)v->caret_col;
    if (col > len) col = len;

    out->affinity = affinity_of(v->caret_affinity);
    out->at_eol = (col == len);

    if (disk_opts && v->doc->file) {
        if (st->reload_src_valid
            && v->doc->doc_id == st->reload_src_doc_id
            && v->doc->content_version == st->reload_src_version
            && v->caret_row == st->reload_src_row
            && v->caret_col == st->reload_src_col) {
            out->source = true;
            out->sticky = true;
            out->src_off = st->reload_src_off;
            out->line_off = st->reload_src_line_off;
            out->at_eol = st->reload_src_at_eol;
            out->affinity = affinity_of(st->reload_src_affinity);
            return true;
        }
        BrdSourceOffsets so;
        if (brd_doc_source_offsets(v->doc, disk_opts, row, col, &so)) {
            st->reload_src_valid = false;
            out->source = true;
            out->src_off = so.caret;
            out->line_off = so.line;
            return true;
        }
    }

    st->reload_src_valid = false;
    out->source = false;
    out->cell = out->at_eol ? 0 : (int32_t)edit_cell_of_col(st, row, col);
    return true;
}

static bool restore_source_impl(EditState *st, HWND edit,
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
    snap.caret_affinity = affinity_of(affinity);
    win_edit_restore_view(edit, &snap);
    return true;
}

void win_edit_restore_view_at_source(HWND edit, const BrdView *snapshot,
                                     size_t src_off, size_t line_off,
                                     bool at_eol, uint8_t affinity)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !snapshot || !st->view.doc) return;
    if (!restore_source_impl(st, edit, snapshot, src_off, line_off,
                              at_eol, affinity))
        win_edit_restore_view(edit, snapshot);
}

void win_edit_restore_reload_anchor(HWND edit, const BrdView *snapshot,
                                    const WinEditReloadAnchor *anchor)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !snapshot || !anchor || !st->view.doc) return;
    BrdDoc *doc = st->view.doc;

    if (anchor->source
        && restore_source_impl(st, edit, snapshot, anchor->src_off,
                               anchor->line_off, anchor->at_eol,
                               anchor->affinity)) {
        st->reload_src_valid = true;
        st->reload_src_off = anchor->src_off;
        st->reload_src_line_off = anchor->line_off;
        st->reload_src_at_eol = anchor->at_eol;
        st->reload_src_affinity = affinity_of(anchor->affinity);
        st->reload_src_doc_id = doc->doc_id;
        st->reload_src_version = doc->content_version;
        st->reload_src_row = st->view.caret_row;
        st->reload_src_col = st->view.caret_col;
        return;
    }

    st->reload_src_valid = false;
    BrdView snap = *snapshot;
    snap.caret_affinity = affinity_of(anchor->affinity);
    if (anchor->at_eol) {
        int row = snap.caret_row;
        if (row < 0) row = 0;
        if (row >= doc->line_count) row = doc->line_count - 1;
        snap.caret_row = row;
        snap.caret_col = (int32_t)brd_doc_line_len(doc, row);
        win_edit_restore_view(edit, &snap);
    } else if (anchor->cell >= 0) {
        win_edit_restore_view_at_cell(edit, &snap, anchor->cell);
    } else {
        win_edit_restore_view(edit, &snap);
    }
}

void win_edit_reload_anchor_clear(HWND edit)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (st) st->reload_src_valid = false;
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
    if (st) {
        st->pending_high = 0;
        edit_exec(st, cmd, extend);
    }
}

void win_edit_get_view(HWND edit, BrdView *out)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !out) return;
    *out = st->view;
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
    anchor_col = snap_col_here(st, anchor_row, (uint32_t)anchor_col);

    if (caret_row < 0) caret_row = 0;
    if (caret_row >= doc->line_count) caret_row = doc->line_count - 1;
    int clen = (int)brd_doc_line_len(doc, caret_row);
    if (caret_col < 0) caret_col = 0;
    if (caret_col > clen) caret_col = clen;
    caret_col = snap_col_here(st, caret_row, (uint32_t)caret_col);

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