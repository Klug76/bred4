#include "win_main_internal.h"

/* ── save / new / reload ────────────────────────────────────────────── */

bool save_as_flow(void);
bool doc_save(void);

/* the single dirty prompt: Save / Don't save / Cancel. Only paths that
 * replace or close the document reach it. */
bool prompt_save_changes(void)
{
    if (!win_session_dirty(&g_session)) return true;
    const WCHAR *name = g_session.meta.path[0] ? file_name_only(g_session.meta.path)
                                       : L"NoName";
    WCHAR text[600];
    swprintf(text, 600, L"Do you want to save changes to %ls?", name);
    static const TASKDIALOG_BUTTON btns[] = {
        { DLG_BTN_SAVE, L"Save" },
        { DLG_BTN_DISCARD, L"Don't Save" },
        { IDCANCEL, L"Cancel" },
    };
    int rc = dlg_buttons(TD_WARNING_ICON, text, NULL,
                         btns, (UINT)ARRAYSIZE(btns),
                         DLG_BTN_SAVE, IDCANCEL);
    if (rc == DLG_BTN_DISCARD) return true;
    if (rc == IDCANCEL) return false;
    return doc_save();
}

/* Every close entry funnels here; WM_CLOSE owns the unsaved prompt. */
void app_close_request(void)
{
    PostMessageW(g_main, WM_CLOSE, 0, 0);
}

void doc_new(void)
{
    mru_capture_view();

    /* create first: on failure the current document, panes and recovery
     * tracker stay untouched (they used to be freed before this call) */
    BrdDoc *nd = brd_doc_new(g_pool);
    if (!nd) {
        win_log(WIN_LOG_ERROR, "new doc: create failed");
        win_toast_show(L"Cannot create a new document: out of memory.");
        return;
    }

    recovery_forget();
    win_session_install_new(&g_session, nd);
    flo_squeeze(g_pool);
    panes_set_doc(g_session.doc);
    doc_ui_refresh();
    win_log(WIN_LOG_INFO, "new doc: UTF-8, no BOM, CRLF");
}

/* Reload the current path keeping the caret/scroll of each visible pane. */
bool doc_reload_preserve_view(int enc)
{
    BrdView snap[2];
    int32_t snap_cell[2] = { 0, 0 };
    bool snap_ok[2] = { false, false };
    for (int i = 0; i < 2; i++) {
        if (!g_panes[i]) continue;
        if (i == 1 && !g_split_on) continue;
        win_edit_get_view(g_panes[i], &snap[i]);
        if (g_session.doc && snap[i].caret_col >= 0)
            snap_cell[i] = (int32_t)brd_grid_cell_of_col(
                g_session.doc, snap[i].caret_row, (uint32_t)snap[i].caret_col);
        snap_ok[i] = true;
    }

    if (!doc_load_enc(g_session.meta.path, enc)) return false;
    for (int i = 0; i < 2; i++)
        if (snap_ok[i])
            win_edit_restore_view_at_cell(g_panes[i], &snap[i], snap_cell[i]);
    if (g_active_pane)
        SendMessageW(g_main, BRED4WM_CARET, (WPARAM)g_active_pane, 0);
    return true;
}

static void disk_changed_reload(void)
{
    doc_reload_preserve_view((int)g_session.meta.encoding);
}

/* soft warnings for the ext table; toasts, never blocking */
static void save_ext_warnings(const WCHAR *path, BrdEncoding enc, bool bom)
{
    BrdEncHint hint = win_dlg_ext_hint(path);
    if (hint == BRD_HINT_UTF8 && enc != BRD_ENC_UTF8) {
        win_toast_show(L"Saved under a different encoding than the type "
                       L"expects (UTF-8).");
    }
    if (hint == BRD_HINT_UTF8 && enc == BRD_ENC_UTF8 && bom) {
        win_toast_show(L"BOM is unusual for this file type.");
    }
    if (hint == BRD_HINT_CP866 && enc != BRD_ENC_CP866) {
        win_toast_show(L"Saved under a different encoding than the type "
                       L"expects (OEM-866).");
    }
}

/* Serialize, write and commit the document metadata for one save
 * operation (both Ctrl+S and Save As converge here). Toasts on failure
 * and on unrepresentable characters. */
static bool write_and_commit_meta(const WCHAR *path, BrdEncoding enc,
                                  BrdEol eol, bool bom, const char *what)
{
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    BrdSaveOpts o = { enc, eol, bom };
    size_t len = 0;
    BrdSaveStats st = { .unrepr_row0 = -1 };
    uint8_t *bytes = g_session.doc ? brd_doc_serialize(g_session.doc, &o, &len, &st) : NULL;
    if (!bytes) {
        /* OOM already went through brd_oom_report; the toast is the user's
         * only signal for any serialize failure */
        win_log(WIN_LOG_ERROR, "%s: serialize failed: %ls", what, path);
        win_toast_show_path(L"Save failed: ", path);
        return false;
    }
    bool ok = win_file_write_atomic(path, bytes, len);
    free(bytes);
    if (!ok) {
        win_log(WIN_LOG_ERROR, "%s failed: %ls", what, path);
        win_toast_show_path(L"Write failed: ", path);
        return false;
    }
    LARGE_INTEGER t1;
    QueryPerformanceCounter(&t1);

    win_session_save_committed(&g_session, path, enc, bom, eol);
    recovery_forget();
    doc_ui_refresh();
    mru_touch_current();
    save_ext_warnings(g_session.meta.path, enc, bom);
    win_log(WIN_LOG_INFO,
            "%s %ls: %Iu bytes, enc %d, eol %d, bom %d, %.1f ms",
            what, g_session.meta.path, len, (int)enc, (int)eol, (int)bom,
            qpc_ms(t0, t1));
    if (st.unrepr_count > 0 || st.escape_count > 0) {
        WCHAR nm[24];
        win_dlg_enc_name_w(enc, nm, ARRAYSIZE(nm));
        if (st.unrepr_count > 0) {
            WCHAR t[160];
            swprintf(t, 160, L"%d character(s) do not exist in %ls and were "
                     L"saved as '?'.", st.unrepr_count, nm);
            win_toast_show(t);
        }
        if (st.escape_count > 0) {
            WCHAR t[160];
            swprintf(t, 160, L"%d undecodable byte(s) from the original "
                     L"encoding were saved as '?' in %ls.",
                     st.escape_count, nm);
            win_toast_show(t);
        }
    }
    if (st.odd_tail_shifted) {
        win_toast_show(L"The saved file has an undecodable byte inside a "
                       L"UTF-16 unit; the text after it will change when "
                       L"reopened.");
    }
    return true;
}

bool doc_save(void)
{
    if (!g_session.meta.path[0]) return save_as_flow();

    /* mtime conflict: the user decides with an explicit dialog */
    WinFileStat cur = win_file_stat(g_session.meta.path);
    if (!win_session_disk_matches(&g_session, &cur)) {
        static const TASKDIALOG_BUTTON btns[] = {
            { DLG_BTN_RELOAD, L"Reload from Disk" },
            { DLG_BTN_OVERWRITE, L"Save Over" },
            { IDCANCEL, L"Cancel" },
        };
        int rc = dlg_buttons(TD_WARNING_ICON,
                             L"The file has changed on disk.",
                             L"Choose which copy to keep.",
                             btns, (UINT)ARRAYSIZE(btns), IDCANCEL, IDCANCEL);
        if (rc == DLG_BTN_RELOAD) {
            disk_changed_reload();
            return false;    /* the save itself is abandoned */
        }
        if (rc != DLG_BTN_OVERWRITE) return false;
        /* DLG_BTN_OVERWRITE: overwrite the newer file as the user asked */
    }

    return write_and_commit_meta(g_session.meta.path, g_session.meta.encoding,
                                 g_session.meta.eol_policy, g_session.meta.bom, "saved");
}

bool save_as_flow(void)
{
    WCHAR path[MAX_PATH] = L"";
    if (g_session.meta.path[0]) {
        wcsncpy(path, g_session.meta.path, MAX_PATH - 1);
        path[MAX_PATH - 1] = 0;
    }

    BrdEncoding old_enc = g_session.meta.encoding;
    win_dlg_save_context(old_enc, g_session.meta.bom);
    win_log(WIN_LOG_DEBUG, "save-as: opening dialog (cur enc %d)",
            (int)old_enc);
    BrdEncoding enc = old_enc;
    BrdEol eol = BRD_EOL_NONE;
    bool bom = g_session.meta.bom;
    if (!win_dlg_save_as(g_main, path, &enc, &eol, &bom)) return false;

    return write_and_commit_meta(path, enc, eol, bom, "save-as");
}

/* Reload As: reload the same path under an explicit encoding (or auto),
 * dirty prompt first, caret/scroll position restored */
void reload_as_flow(int enc)
{
    if (!g_session.meta.path[0]) return;
    if (!prompt_save_changes()) return;
    if (!doc_reload_preserve_view(enc)) return;
    win_log(WIN_LOG_INFO, "reload-as: %ls enc %d", g_session.meta.path, enc);
}

