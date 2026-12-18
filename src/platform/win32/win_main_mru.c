#include "win_main_internal.h"
#include "win_prefs.h"

/* ── MRU ────────────────────────────────────────────────────────────── */

void mru_ensure_loaded(void)
{
    if (g_mru_loaded) return;
    g_mru_loaded = true;
    win_mru_load(&g_mru);
}

static bool mru_capture_persist(BrdViewPersist *out)
{
    HWND pane = g_active_pane ? g_active_pane : g_panes[0];
    if (!pane || !g_session.doc) return false;

    BrdView v;
    win_edit_get_view(pane, &v);
    if (v.doc != g_session.doc) return false;

    BrdSaveOpts o = {
        .encoding     = g_session.meta.encoding,
        .eol_override = g_session.meta.eol_policy,
        .bom          = g_session.meta.bom,
    };
    return win_edit_capture_persist(pane, &o, out);
}

void mru_capture_view(void)
{
    if (!g_session.meta.path[0] || !g_session.doc) return;
    BrdViewPersist p;
    if (!mru_capture_persist(&p)) return;
    mru_ensure_loaded();
    bool ok = win_mru_capture_entry(&g_mru, g_session.meta.path,
                                    win_session_mru_encoding(&g_session),
                                    g_session.meta.lang, &p);
    win_log(WIN_LOG_INFO,
            "mru: capture %ls enc %d source=%d src=%llu line=%llu eol=%d "
            "aff=%d caret=%d:%d ok=%d",
            g_session.meta.path, win_session_mru_encoding(&g_session),
            (p.flags & BRD_VIEW_HAS_SOURCE) != 0,
            (unsigned long long)p.src_off, (unsigned long long)p.src_line_off,
            (int)p.src_at_eol, (int)p.caret_affinity,
            p.caret_row, p.caret_col, ok);
    if (ok)
        win_mru_save(&g_mru);
}

void mru_touch_current(void)
{
    if (!g_session.meta.path[0]) return;
    mru_ensure_loaded();
    BrdViewPersist p;
    brd_view_persist_init(&p);
    bool has_view = mru_capture_persist(&p);
    bool ok = win_mru_touch(&g_mru, g_session.meta.path,
                            win_session_mru_encoding(&g_session),
                            g_session.meta.lang, has_view ? &p : NULL);
    win_log(WIN_LOG_INFO,
            "mru: touch %ls enc %d view=%d source=%d src=%llu line=%llu "
            "eol=%d aff=%d caret=%d:%d ok=%d",
            g_session.meta.path, win_session_mru_encoding(&g_session),
            has_view, has_view && (p.flags & BRD_VIEW_HAS_SOURCE) != 0,
            (unsigned long long)p.src_off, (unsigned long long)p.src_line_off,
            (int)p.src_at_eol, (int)p.caret_affinity,
            has_view ? p.caret_row : -1, has_view ? p.caret_col : -1, ok);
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
        win_path_brief(path, MRU_MENU_PATH_CHARS, brief);
        WCHAR label = win_mru_slot_label(g_mru_cmd_count);
        int k = swprintf(text, MAX_PATH + 16, L"%lc  %ls", label, brief);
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
    int open_enc = e.encoding == BRD_ENC_AUTO
                 ? BRD_ENC_AUTO : (int)e.encoding;
    if (open_enc != BRD_ENC_AUTO && !brd_enc_is_valid(open_enc))
        open_enc = BRD_ENC_AUTO;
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
    if (!doc_open_with_recovery(path, open_enc, e.lang, &from_recovery,
                                &err)) {
        if (win_mru_error_is_gone(err))
            win_mru_forget(&g_mru, want);
        free(want);
        return;
    }

    if (!from_recovery) {
        HWND pane = g_active_pane ? g_active_pane : g_panes[0];
        if (pane && g_session.doc) {
            win_edit_restore_view_persist(pane, &e.view);
            BrdView after;
            win_edit_get_view(pane, &after);
            win_log(WIN_LOG_INFO,
                    "mru: open %ls enc %d source=%d src=%llu line=%llu "
                    "eol=%d aff=%d entry=%d:%d -> %d:%d",
                    path, open_enc,
                    (e.view.flags & BRD_VIEW_HAS_SOURCE) != 0,
                    (unsigned long long)e.view.src_off,
                    (unsigned long long)e.view.src_line_off,
                    (int)e.view.src_at_eol, (int)e.view.caret_affinity,
                    e.view.caret_row, e.view.caret_col,
                    after.caret_row, after.caret_col);
            SendMessageW(g_main, BRED4WM_CARET, (WPARAM)pane, 0);
        }
    }

    mru_touch_current();
    free(want);
}

/* The notice snapshot is recorded before any UI: TaskDialog pumps messages
 * and can deliver another WM_ACTIVATE, and a prompt must not re-enter
 * itself. A return to the baseline clears the notice inside the session. */
void activate_disk_check(void)
{
    if (!g_session.meta.path[0] || g_dlg_depth > 0)
        return;
    if (!win_file_stat_worth_checking(g_session.meta.path))
        return;

    WinFileStat cur = win_file_stat(g_session.meta.path);
    bool had_pending = win_session_disk_pending(&g_session);
    WinActivateAction act = win_session_activate_action(
        &g_session, &cur, win_prefs_get()->reload_on_activate, false);
    if (act != WIN_ACT_NONE)
        win_session_note_disk_notice(&g_session, &cur);
    if (act != WIN_ACT_NONE
        || had_pending != win_session_disk_pending(&g_session))
        doc_ui_refresh();
    if (act == WIN_ACT_NONE) return;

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

