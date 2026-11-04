#include "win_main_internal.h"

/* ── MRU ────────────────────────────────────────────────────────────── */

void mru_ensure_loaded(void)
{
    if (g_mru_loaded) return;
    g_mru_loaded = true;
    /* a fresh or rejected settings file starts with loop on */
    if (!win_mru_load(&g_mru))
        g_mru.find.flags |= BRD_FIND_PREF_WRAP;
}

static bool mru_current_view(BrdView *out)
{
    HWND pane = g_active_pane ? g_active_pane : g_panes[0];
    if (!pane || !g_session.doc) return false;
    win_edit_get_view(pane, out);
    return out->doc == g_session.doc;
}

static void mru_source_anchor(const BrdView *v, uint64_t *src_off,
                              uint64_t *line_off, bool *at_eol,
                              uint8_t *affinity)
{
    *src_off = UINT64_MAX;
    *line_off = 0;
    *at_eol = false;
    *affinity = 0;
    if (!v || !v->doc || !v->doc->file || v->caret_col < 0) return;

    int row = v->caret_row;
    if (row < 0) row = 0;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    uint32_t col = (uint32_t)v->caret_col;
    uint32_t len = brd_doc_line_len(v->doc, row);
    if (col > len) col = len;

    BrdSaveOpts o = {
        .encoding     = g_session.meta.encoding,
        .eol_override = g_session.meta.eol_policy,
        .bom          = g_session.meta.bom,
    };
    BrdSourceOffsets so;
    if (!brd_doc_source_offsets(v->doc, &o, row, col, &so)) return;
    *src_off = (uint64_t)so.caret;
    *line_off = (uint64_t)so.line;
    *at_eol = (col == len);
    *affinity = v->caret_affinity == BRD_WRAP_AFFINITY_END
        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
}

void mru_capture_view(void)
{
    if (!g_session.meta.path[0] || !g_session.doc) return;
    BrdView v;
    if (!mru_current_view(&v)) return;
    uint64_t src_off, line_off;
    bool at_eol;
    uint8_t affinity;
    mru_source_anchor(&v, &src_off, &line_off, &at_eol, &affinity);
    mru_ensure_loaded();
    bool ok = win_mru_capture_entry(&g_mru, g_session.meta.path, &v,
                                    win_session_mru_encoding(&g_session),
                                    src_off, line_off, at_eol, affinity);
    win_log(WIN_LOG_INFO,
            "mru: capture %ls enc %d source=%d src=%llu line=%llu eol=%d "
            "aff=%d caret=%d:%d ok=%d",
            g_session.meta.path, win_session_mru_encoding(&g_session),
            src_off != UINT64_MAX, (unsigned long long)src_off,
            (unsigned long long)line_off, (int)at_eol, (int)affinity,
            v.caret_row, v.caret_col, ok);
    if (ok)
        win_mru_save(&g_mru);
}

void mru_touch_current(void)
{
    if (!g_session.meta.path[0]) return;
    mru_ensure_loaded();
    BrdView v;
    bool has_view = mru_current_view(&v);
    uint64_t src_off = UINT64_MAX, line_off = 0;
    bool at_eol = false;
    uint8_t affinity = 0;
    if (has_view)
        mru_source_anchor(&v, &src_off, &line_off, &at_eol, &affinity);
    bool ok = win_mru_touch(&g_mru, g_session.meta.path,
                            has_view ? &v : NULL,
                            win_session_mru_encoding(&g_session),
                            src_off, line_off, at_eol, affinity);
    win_log(WIN_LOG_INFO,
            "mru: touch %ls enc %d view=%d source=%d src=%llu line=%llu "
            "eol=%d aff=%d caret=%d:%d ok=%d",
            g_session.meta.path, win_session_mru_encoding(&g_session),
            has_view, src_off != UINT64_MAX, (unsigned long long)src_off,
            (unsigned long long)line_off, (int)at_eol, (int)affinity,
            has_view ? v.caret_row : -1, has_view ? v.caret_col : -1, ok);
    if (!ok)
        return;
    win_mru_save(&g_mru);
}

void mru_fill_menu(HMENU menu)
{
    if (!menu) return;
    while (GetMenuItemCount(menu) > 0)
        DeleteMenu(menu, 0, MF_BYPOSITION);
    g_mru_cmd_count = 0;

    mru_ensure_loaded();

    for (size_t i = 0; i < g_mru.count; i++) {
        WCHAR path[MAX_PATH], brief[MAX_PATH], text[MAX_PATH + 16];
        if (!win_mru_path_to_wide(g_mru.items[i].path, path)) continue;
        win_mru_brief_path(path, brief);
        WCHAR label[2];
        label[0] = i < 10 ? (WCHAR)(L'0' + i) : (WCHAR)(L'a' + (i - 10));
        label[1] = 0;
        int k = swprintf(text, MAX_PATH + 16, L"%ls  %ls", label, brief);
        if (k <= 0 || k >= MAX_PATH + 16) continue;
        UINT id = IDM_FILE_MRU_FIRST + (UINT)g_mru_cmd_count;
        AppendMenuW(menu, MF_STRING, id, text);
        g_mru_cmd_entry[g_mru_cmd_count++] = i;
    }

    if (g_mru_cmd_count == 0)
        AppendMenuW(menu, MF_STRING | MF_GRAYED,
                    IDM_FILE_MRU_EMPTY, L"(empty)");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu,
                MF_STRING | (g_mru_cmd_count ? 0 : MF_GRAYED),
                IDM_FILE_MRU_CLEAR, L"Clear List");
}

/* The Open toolbar button's arrow: a throwaway popup under the button,
 * rebuilt from the MRU on every drop. */
void mru_show_dropdown(const NMTOOLBARW *nmtb)
{
    if (!g_toolbar || !nmtb || !IsWindow(g_toolbar)) return;

    POINT pt;
    RECT rc;
    if (SendMessageW(g_toolbar, TB_GETRECT, (WPARAM)nmtb->iItem,
                     (LPARAM)&rc)) {
        pt.x = rc.left;
        pt.y = rc.bottom;
        MapWindowPoints(g_toolbar, HWND_DESKTOP, &pt, 1);
    } else {
        GetWindowRect(g_toolbar, &rc);
        pt.x = rc.left + MulDiv(8, (int)g_dpi, 96);
        pt.y = rc.bottom;
    }

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    mru_fill_menu(menu);
    UINT cmd = (UINT)TrackPopupMenuEx(menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
        pt.x, pt.y, g_main, NULL);
    DestroyMenu(menu);
    if (cmd) SendMessageW(g_main, WM_COMMAND, cmd, 0);
}

void mru_open_entry(size_t idx)
{
    if (idx >= g_mru.count || !g_mru.items[idx].path) return;

    BrdMruEntry e = g_mru.items[idx];
    int open_enc = e.encoding == BRD_MRU_ENC_AUTO
                 ? BRD_DET_AUTO : (int)e.encoding;
    if (open_enc != BRD_DET_AUTO
        && (open_enc < 0 || open_enc > (int)BRD_ENC_KOI8_R))
        open_enc = BRD_DET_AUTO;
    size_t n = strlen(e.path) + 1;
    char *want = (char *)malloc(n);
    if (!want) return;
    memcpy(want, e.path, n);

    WCHAR path[MAX_PATH];
    bool converted = win_mru_path_to_wide(want, path);
    if (!converted || !prompt_save_changes()) {
        free(want);
        return;
    }

    mru_capture_view();

    bool from_recovery = false;
    DWORD err = 0;
    if (!doc_open_with_recovery(path, open_enc, &from_recovery, &err)) {
        if (win_mru_error_is_gone(err)) {
            brd_mru_remove(&g_mru, want);
            win_mru_save_exact(&g_mru);
        }
        free(want);
        return;
    }

    if (!from_recovery) {
        BrdView v;
        memset(&v, 0, sizeof v);
        v.doc        = g_session.doc;
        v.caret_row  = e.caret_row;
        v.caret_col  = e.caret_col;
        v.caret_affinity = e.src_affinity == BRD_WRAP_AFFINITY_END
            ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
        v.h_scroll   = e.h_scroll;
        v.v_scroll   = e.v_scroll;
        HWND pane = g_active_pane ? g_active_pane : g_panes[0];
        if (pane && g_session.doc) {
            if (e.src_off != UINT64_MAX)
                win_edit_restore_view_at_source(pane, &v, (size_t)e.src_off,
                                                (size_t)e.src_line_off,
                                                e.src_at_eol,
                                                e.src_affinity);
            else
                win_edit_restore_view(pane, &v);
            BrdView after;
            win_edit_get_view(pane, &after);
            win_log(WIN_LOG_INFO,
                    "mru: open %ls enc %d source=%d src=%llu line=%llu "
                    "eol=%d aff=%d entry=%d:%d -> %d:%d",
                    path, open_enc, e.src_off != UINT64_MAX,
                    (unsigned long long)e.src_off,
                    (unsigned long long)e.src_line_off,
                    (int)e.src_at_eol, (int)e.src_affinity,
                    e.caret_row, e.caret_col,
                    after.caret_row, after.caret_col);
            SendMessageW(g_main, BRED4WM_CARET, (WPARAM)pane, 0);
        }
    }

    mru_touch_current();
    free(want);
}

/* notified_changed is set before any UI: TaskDialog pumps messages and can
 * deliver another WM_ACTIVATE, and a prompt must not re-enter itself. */
void activate_disk_check(void)
{
    if (!g_session.meta.path[0] || g_session.meta.notified_changed
        || g_dlg_depth > 0)
        return;

    WinFileStat cur = win_file_stat(g_session.meta.path);
    WinActivateAction act = win_session_activate_action(
        &g_session, &cur, g_opt.reload_on_activate, false);
    if (act == WIN_ACT_NONE) return;

    g_session.meta.notified_changed = true;
    win_log(WIN_LOG_INFO, "mtime: changed on disk: %ls", g_session.meta.path);

    if (act == WIN_ACT_AUTO_RELOAD) {
        if (doc_reload_preserve_view((int)g_session.meta.encoding)) {
            win_log(WIN_LOG_INFO, "mtime: reloaded: %ls",
                    g_session.meta.path);
            win_toast_show_path(L"Reloaded: ", g_session.meta.path);
        } else {
            win_log(WIN_LOG_WARN, "mtime: auto-reload failed: %ls",
                    g_session.meta.path);
        }
        return;
    }

    if (act == WIN_ACT_ASK_CLEAN || act == WIN_ACT_ASK_DIRTY) {
        static const TASKDIALOG_BUTTON clean_btns[] = {
            { DLG_BTN_RELOAD_NOW, L"Reload" },
            { IDCANCEL, L"Not Now" },
        };
        static const TASKDIALOG_BUTTON dirty_btns[] = {
            { DLG_BTN_RELOAD_NOW, L"Reload and Discard" },
            { IDCANCEL, L"Keep Changes" },
        };
        bool dirty = act == WIN_ACT_ASK_DIRTY;
        int rc = dirty
            ? dlg_buttons(TD_WARNING_ICON,
                          L"The file has changed on disk.",
                          L"Reload and discard your unsaved changes?",
                          dirty_btns, (UINT)ARRAYSIZE(dirty_btns),
                          IDCANCEL, IDCANCEL)
            : dlg_buttons(TD_INFORMATION_ICON,
                          L"The file has changed on disk.",
                          L"Reload it now? The editor has no unsaved changes.",
                          clean_btns, (UINT)ARRAYSIZE(clean_btns),
                          DLG_BTN_RELOAD_NOW, IDCANCEL);
        if (rc == DLG_BTN_RELOAD_NOW) {
            if (doc_reload_preserve_view((int)g_session.meta.encoding))
                win_log(WIN_LOG_INFO, "mtime: reloaded: %ls",
                        g_session.meta.path);
            return;
        }
    }

    win_toast_show(L"The file has changed on disk.");
}

