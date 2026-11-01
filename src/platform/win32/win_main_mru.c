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

void mru_capture_view(void)
{
    if (!g_session.meta.path[0] || !g_session.doc) return;
    BrdView v;
    if (!mru_current_view(&v)) return;
    mru_ensure_loaded();
    if (win_mru_capture_entry(&g_mru, g_session.meta.path, &v,
                              win_session_mru_encoding(&g_session)))
        win_mru_save(&g_mru);
}

void mru_touch_current(void)
{
    if (!g_session.meta.path[0]) return;
    mru_ensure_loaded();
    BrdView v;
    bool has_view = mru_current_view(&v);
    if (!win_mru_touch(&g_mru, g_session.meta.path, has_view ? &v : NULL,
                       win_session_mru_encoding(&g_session)))
        return;
    win_mru_save(&g_mru);
}

void mru_fill_menu(void)
{
    while (GetMenuItemCount(g_recent_menu) > 0)
        DeleteMenu(g_recent_menu, 0, MF_BYPOSITION);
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
        AppendMenuW(g_recent_menu, MF_STRING, id, text);
        g_mru_cmd_entry[g_mru_cmd_count++] = i;
    }

    if (g_mru_cmd_count == 0)
        AppendMenuW(g_recent_menu, MF_STRING | MF_GRAYED,
                    IDM_FILE_MRU_EMPTY, L"(empty)");
    AppendMenuW(g_recent_menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(g_recent_menu,
                MF_STRING | (g_mru_cmd_count ? 0 : MF_GRAYED),
                IDM_FILE_MRU_CLEAR, L"Clear List");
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
        v.caret_cell = e.caret_cell;
        v.h_scroll   = e.h_scroll;
        v.v_scroll   = e.v_scroll;
        HWND pane = g_active_pane ? g_active_pane : g_panes[0];
        if (pane && g_session.doc) {
            win_edit_restore_view_at_cell(pane, &v, e.caret_cell);
            SendMessageW(g_main, BRED4WM_CARET, (WPARAM)pane, 0);
        }
    }

    mru_touch_current();
    free(want);
}

/* A clean buffer asks before replacing its contents; a dirty one only
 * gets the toast (a reload would lose edits). notified_changed is set
 * before the dialog: TaskDialog pumps messages and can deliver another
 * WM_ACTIVATE, and a prompt must not re-enter itself. */
void activate_disk_check(void)
{
    if (!g_session.meta.path[0] || g_session.meta.notified_changed || g_dlg_depth > 0)
        return;

    WinFileStat cur = win_file_stat(g_session.meta.path);
    if (win_session_disk_matches(&g_session, &cur)) return;

    g_session.meta.notified_changed = true;
    win_log(WIN_LOG_INFO, "mtime: changed on disk: %ls", g_session.meta.path);

    if (g_opt.prompt_reload_on_activate && !win_session_dirty(&g_session)) {
        static const TASKDIALOG_BUTTON btns[] = {
            { DLG_BTN_RELOAD_NOW, L"Reload" },
            { IDCANCEL, L"Not Now" },
        };
        int rc = dlg_buttons(TD_INFORMATION_ICON,
                             L"The file has changed on disk.",
                             L"Reload it now? The editor has no unsaved changes.",
                             btns, (UINT)ARRAYSIZE(btns),
                             DLG_BTN_RELOAD_NOW, IDCANCEL);
        if (rc == DLG_BTN_RELOAD_NOW) {
            if (doc_reload_preserve_view((int)g_session.meta.encoding))
                win_log(WIN_LOG_INFO, "mtime: reloaded: %ls", g_session.meta.path);
            return;
        }
    }
    win_toast_show(L"The file has changed on disk.");
}

