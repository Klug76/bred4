#include "win_main_internal.h"
#include "win_enc_ui.h"
#include "win_elevate.h"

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
    FloPool *load_pool = win_pool_create();
    if (!load_pool) {
        win_log(WIN_LOG_ERROR, "new doc: pool create failed");
        win_toast_show(L"Cannot create a new document: out of memory.");
        return;
    }
    BrdDoc *nd = brd_doc_new(load_pool);
    if (!nd) {
        win_log(WIN_LOG_ERROR, "new doc: create failed");
        win_toast_show(L"Cannot create a new document: out of memory.");
        flo_pool_destroy(load_pool);
        return;
    }

    panes_detach_doc();
    recovery_forget();
    win_session_install_new(&g_session, nd);
    win_elevate_seen_reset();
    win_pool_replace(load_pool);
    flo_squeeze(g_pool);
    panes_set_doc(g_session.doc);
    doc_ui_refresh();
    win_log(WIN_LOG_INFO, "new doc: UTF-8, no BOM, CRLF");
}

/* Reload the current path keeping the caret/scroll of each visible pane. */
bool doc_reload_preserve_view(int enc)
{
    BrdSaveOpts opts = {
        .encoding     = g_session.meta.encoding,
        .eol_override = g_session.meta.eol_policy,
        .bom          = g_session.meta.bom,
    };
    BrdView snap[2];
    WinEditReloadAnchor anc[2];
    bool snap_ok[2] = { false, false };

    for (int i = 0; i < 2; i++) {
        if (!g_panes[i]) continue;
        if (i == 1 && !g_split_on) continue;
        win_edit_get_view(g_panes[i], &snap[i]);
        if (!g_session.doc) continue;
        snap_ok[i] = win_edit_capture_reload_anchor(g_panes[i], &opts,
                                                    &anc[i]);
    }

    if (!doc_load_enc_lang(g_session.meta.path, enc, g_session.meta.lang))
        return false;
    for (int i = 0; i < 2; i++)
        if (snap_ok[i])
            win_edit_restore_reload_anchor(g_panes[i], &snap[i], &anc[i]);
    for (int i = 0; i < 2; i++) {
        if (!snap_ok[i]) continue;
        BrdView after;
        win_edit_get_view(g_panes[i], &after);
        win_log(WIN_LOG_INFO,
                "reload: pane %d old %d:%d anchor src=%Iu line=%Iu "
                "eol=%d aff=%d source=%d sticky=%d cell=%d -> new %d:%d",
                i, snap[i].caret_row, snap[i].caret_col,
                anc[i].view.src_off, anc[i].view.src_line_off,
                (int)anc[i].view.src_at_eol,
                (int)anc[i].view.caret_affinity,
                (anc[i].view.flags & BRD_VIEW_HAS_SOURCE) != 0,
                anc[i].sticky, (int)anc[i].view.caret_cell,
                after.caret_row, after.caret_col);
    }
    if (g_active_pane)
        SendMessageW(g_main, BRED4WM_CARET, (WPARAM)g_active_pane, 0);
    return true;
}

static void disk_changed_reload(void)
{
    doc_reload_preserve_view((int)g_session.meta.encoding);
}

/* Soft warnings for the ext table; toasts, never blocking. A pure-ASCII
 * body has the same bytes in every 8-bit encoding, so a label mismatch
 * is not a real deviation from what the type expects. */
static void save_ext_warnings(const WCHAR *path, BrdEncoding enc, bool bom,
                              bool ascii_bytes)
{
    const WinFileType *type = win_file_type(path);
    if (type->encoding_name && enc != type->encoding && !ascii_bytes) {
        WCHAR t[160];
        swprintf(t, 160, L"Saved under a different encoding than the type "
                 L"expects (%ls).", type->encoding_name);
        win_toast_show(t);
    }
    if (type->bom == WIN_TYPE_BOM_UNUSUAL && enc == type->encoding && bom)
        win_toast_show(L"BOM is unusual for this file type.");
}

static bool offer_save_as_after_denial(const WCHAR *path,
                                       const WCHAR *reason)
{
    WCHAR brief[MAX_PATH];
    win_path_brief(path, 120, brief);
    WCHAR content[MAX_PATH + 256];
    swprintf(content, ARRAYSIZE(content), L"%ls\n%ls", brief, reason);
    static const TASKDIALOG_BUTTON btns[] = {
        { DLG_BTN_ELEVATE_SAVE_AS, L"Save As..." },
        { IDCANCEL, L"Cancel" },
    };
    int rc = dlg_buttons(TD_WARNING_ICON, L"Cannot save file", content,
                         btns, (UINT)ARRAYSIZE(btns), IDCANCEL, IDCANCEL);
    return rc == DLG_BTN_ELEVATE_SAVE_AS;
}

static void elevate_failure_toast(const WCHAR *path,
                                  const WinElevateResult *er)
{
    WCHAR msg[WIN_TOAST_TEXT_MAX];
    WCHAR brief[MAX_PATH];
    win_path_brief(path, 120, brief);
    switch (er->status) {
    case WIN_ELEVATE_WRITE_FAILED:
        win_file_error_message(L"Cannot save file", path,
                               er->winerr ? er->winerr : ERROR_WRITE_FAULT,
                               msg, sizeof msg / sizeof msg[0]);
        break;
    case WIN_ELEVATE_VERIFY_FAILED:
        swprintf(msg, ARRAYSIZE(msg),
                 L"Cannot verify the saved file: %ls", brief);
        break;
    case WIN_ELEVATE_LAUNCH_FAILED:
        win_file_error_message(L"Cannot start elevated save", path,
                               er->winerr, msg, sizeof msg / sizeof msg[0]);
        break;
    case WIN_ELEVATE_NOT_ELEVATED:
        swprintf(msg, ARRAYSIZE(msg), L"Cannot save file: %ls", brief);
        break;
    case WIN_ELEVATE_BAD_REQUEST:
        swprintf(msg, ARRAYSIZE(msg),
                 L"Cannot save file (invalid elevated save request): %ls",
                 brief);
        break;
    default:
        swprintf(msg, ARRAYSIZE(msg),
                 L"Cannot save file (elevated save failed): %ls", brief);
        break;
    }
    win_toast_show(msg);
}

static void restore_elevation_focus(HWND prev_focus)
{
    HWND target = prev_focus;
    if (!target || !IsWindow(target) || target == g_main
        || !IsChild(g_main, target)) {
        target = g_active_pane;
    }
    if (target && IsWindow(target) && !IsIconic(g_main)
        && GetForegroundWindow() == g_main)
        SetFocus(target);
}

static bool handle_elevate_result(const WCHAR *path, const WCHAR *seen_target,
                                  const char *what, bool ran,
                                  const WinElevateResult *er,
                                  uint64_t snap_state,
                                  WCHAR seen_path[MAX_PATH],
                                  WinFileIdentity *seen_id)
{
    if (!ran) {
        win_toast_show(L"Cannot start the elevated save.");
        return false;
    }
    if (er->status == WIN_ELEVATE_OK) {
        if (g_session.doc && brd_doc_state_id(g_session.doc) != snap_state) {
            win_log(WIN_LOG_WARN, "%s: document changed while saving: %ls",
                    what, path);
            win_toast_show(L"The document changed while saving; "
                           L"the file was not marked as saved.");
            return false;
        }
        if (er->final_identity.exists) {
            wcsncpy(seen_path, seen_target, MAX_PATH - 1);
            seen_path[MAX_PATH - 1] = 0;
            *seen_id = er->final_identity;
        }
        win_log(WIN_LOG_INFO, "%s elevated ok: %ls (tier %d)",
                what, path, er->tier);
        return true;
    }
    if (er->status == WIN_ELEVATE_CANCELLED_UAC
        || er->status == WIN_ELEVATE_CANCELLED_CHILD) {
        win_log(WIN_LOG_INFO, "%s elevated cancelled: %ls", what, path);
        return false;
    }
    if (er->status == WIN_ELEVATE_CHANGED) {
        win_log(WIN_LOG_WARN, "%s elevated changed on disk: %ls",
                what, path);
        WinFileStat cur;
        if (win_file_stat_ex(path, &cur))
            win_session_note_disk_notice(&g_session, &cur);
        doc_ui_refresh();
        win_toast_show(L"The file changed on disk and was not saved. "
                       L"Press Ctrl+S again to resolve.");
        return false;
    }
    win_log(WIN_LOG_WARN,
            "%s elevated failed: status %d winerr %lu: %ls",
            what, (int)er->status, (unsigned long)er->winerr, path);
    elevate_failure_toast(path, er);
    return false;
}

/* Serialize, write and commit the document metadata for one save
 * operation (both Ctrl+S and Save As converge here). Toasts on failure
 * and on unrepresentable characters. */
static bool write_and_commit_meta(const WCHAR *path, BrdEncoding enc,
                                  BrdEol eol, bool bom, const char *what)
{
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    /* a changed target rewrites the raw bytes; the per-pane reload
     * anchor is expressed in those bytes and must not survive it */
    BrdEncoding old_enc = g_session.meta.encoding;
    BrdEol old_eol = g_session.meta.eol_policy;
    bool old_bom = g_session.meta.bom;
    bool target_changed = enc != old_enc
                       || eol != old_eol
                       || bom != old_bom;
    BrdSaveOpts o = { enc, eol, bom };
    size_t len = 0;
    BrdSaveStats st = { .unrepr_row0 = -1 };
    uint8_t *bytes = g_session.doc ? brd_doc_serialize(g_session.doc, &o, &len, &st) : NULL;
    if (!bytes) {
        /* OOM already went through brd_oom_report; the toast is the user's
         * only signal for any serialize failure */
        win_log(WIN_LOG_ERROR, "%s: serialize failed: %ls", what, path);
        WCHAR msg[WIN_TOAST_TEXT_MAX];
        win_file_error_message(L"Cannot save file", path,
                               ERROR_NOT_ENOUGH_MEMORY, msg,
                               sizeof msg / sizeof msg[0]);
        win_toast_show(msg);
        return false;
    }
    bool ascii_bytes = !bom
        && enc != BRD_ENC_UTF16_LE && enc != BRD_ENC_UTF16_BE;
    for (size_t i = 0; ascii_bytes && i < len; i++)
        if (bytes[i] >= 0x80) ascii_bytes = false;
    uint64_t snap_state = g_session.doc ? brd_doc_state_id(g_session.doc) : 0;
    DWORD werr = 0;
    bool ok = win_file_write_atomic(path, bytes, len, &werr);
    bool elevate_modal = false;
    HWND prev_focus = NULL;
    WCHAR seen_path[MAX_PATH] = L"";
    WinFileIdentity seen_id;
    memset(&seen_id, 0, sizeof seen_id);
    if (!ok && win_file_error_kind(werr) == BRD_FILE_ERR_ACCESS_DENIED) {
        WinElevateGuardInfo gi;
        DWORD gerr = 0;
        WinElevateGuard guard = win_elevate_guard(path, &gi, &gerr);
        if (guard == WIN_ELEVATE_GUARD_READONLY) {
            free(bytes);
            win_log(WIN_LOG_INFO, "%s: read-only target: %ls", what, path);
            if (offer_save_as_after_denial(path,
                    L"The file is read-only. Save under a different name?"))
                return save_as_flow_at(path);
            return false;
        }
        if (guard == WIN_ELEVATE_GUARD_UNREADABLE) {
            free(bytes);
            win_log(WIN_LOG_INFO,
                    "%s: target unreadable for verification: %ls", what,
                    path);
            if (offer_save_as_after_denial(path,
                    L"The file cannot be read to verify the save. "
                    L"Save under a different name?"))
                return save_as_flow_at(path);
            return false;
        }
        if (guard == WIN_ELEVATE_GUARD_OK) {
            bool seen = win_elevate_seen_matches(gi.path, &gi.baseline,
                                                 gi.target_existed);
            if (!seen) {
                WCHAR brief[MAX_PATH];
                win_path_brief(gi.path, 120, brief);
                WCHAR content[MAX_PATH + 64];
                swprintf(content, ARRAYSIZE(content),
                         L"%ls: access is denied.", brief);
                static const TASKDIALOG_BUTTON btns[] = {
                    { DLG_BTN_ELEVATE, L"Save with administrator rights" },
                    { DLG_BTN_ELEVATE_SAVE_AS, L"Save As..." },
                    { IDCANCEL, L"Cancel" },
                };
                int rc = dlg_buttons(TD_WARNING_ICON, L"Cannot save file",
                                     content, btns, (UINT)ARRAYSIZE(btns),
                                     IDCANCEL, IDCANCEL);
                if (rc == DLG_BTN_ELEVATE_SAVE_AS) {
                    free(bytes);
                    return save_as_flow_at(path);
                }
                if (rc != DLG_BTN_ELEVATE) {
                    free(bytes);
                    return false;
                }
            }
            WinElevateResult er;
            memset(&er, 0, sizeof er);
            prev_focus = GetFocus();
            win_modal_enter();
            elevate_modal = true;
            bool ran = win_elevate_run_modal(g_main, gi.path, bytes, len,
                                             &gi.baseline, gi.target_existed,
                                             &er);
            bool cont = handle_elevate_result(path, gi.path, what, ran, &er,
                                              snap_state, seen_path, &seen_id);
            if (!cont) {
                free(bytes);
                restore_elevation_focus(prev_focus);
                win_modal_leave();
                return false;
            }
            ok = true;
        }
    }
    if (!ok) {
        free(bytes);
        const char *tag = win_file_error_tag(werr);
        win_log(WIN_LOG_ERROR, "%s failed: %ls (err %lu/%s)", what, path,
                (unsigned long)werr, tag ? tag : "other");
        WCHAR msg[WIN_TOAST_TEXT_MAX];
        win_file_error_message(L"Cannot save file", path, werr, msg,
                               sizeof msg / sizeof msg[0]);
        win_toast_show(msg);
        return false;
    }
    free(bytes);
    LARGE_INTEGER t1;
    QueryPerformanceCounter(&t1);

    WCHAR old_path[MAX_PATH];
    wcsncpy(old_path, g_session.meta.path, MAX_PATH - 1);
    old_path[MAX_PATH - 1] = 0;
    win_session_save_committed(&g_session, path, enc, bom, eol);
    if (wcscmp(old_path, path) != 0)
        win_main_apply_language_policy();
    if (target_changed) {
        win_log(WIN_LOG_INFO,
                "reload anchor: cleared (save target enc %d->%d eol %d->%d "
                "bom %d->%d)",
                (int)old_enc, (int)enc, (int)old_eol, (int)eol,
                (int)old_bom, (int)bom);
        for (int i = 0; i < 2; i++)
            if (g_panes[i]) win_edit_reload_anchor_clear(g_panes[i]);
    }
    recovery_forget();
    doc_ui_refresh();
    if (elevate_modal) {
        restore_elevation_focus(prev_focus);
        win_modal_leave();
    }
    mru_touch_current();
    if (seen_path[0]) win_elevate_seen_set(seen_path, &seen_id);
    save_ext_warnings(g_session.meta.path, enc, bom, ascii_bytes);
    win_log(WIN_LOG_INFO,
            "%s %ls: %Iu bytes, enc %d, eol %d, bom %d, %.1f ms",
            what, g_session.meta.path, len, (int)enc, (int)eol, (int)bom,
            qpc_ms(t0, t1));
    if (st.unrepr_count > 0 || st.escape_count > 0) {
        WCHAR nm[24];
        win_enc_name_w(enc, nm, ARRAYSIZE(nm));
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
    WinFileStat cur;
    bool known = win_file_stat_ex(g_session.meta.path, &cur);
    /* a failed stat is not proof the file is gone: keep the changed dialog */
    WinSaveConflict conflict = known
        ? win_session_save_conflict(&g_session, &cur)
        : WIN_SAVE_CHANGED;
    if (conflict == WIN_SAVE_REMOVED) {
        win_log(WIN_LOG_INFO, "save conflict: deleted on disk: %ls",
                g_session.meta.path);
        static const TASKDIALOG_BUTTON btns[] = {
            { DLG_BTN_OVERWRITE, L"Save Over" },
            { IDCANCEL, L"Cancel" },
        };
        int rc = dlg_buttons(TD_WARNING_ICON,
                             L"The file was deleted on disk.",
                             L"Save over to recreate it?",
                             btns, (UINT)ARRAYSIZE(btns), IDCANCEL, IDCANCEL);
        if (rc != DLG_BTN_OVERWRITE) return false;
    } else if (conflict == WIN_SAVE_CHANGED) {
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

static bool save_as_flow_initial(const WCHAR *initial_path)
{
    WCHAR path[MAX_PATH] = L"";
    const WCHAR *src = (initial_path && initial_path[0])
                         ? initial_path : g_session.meta.path;
    if (src && src[0]) {
        wcsncpy(path, src, MAX_PATH - 1);
        path[MAX_PATH - 1] = 0;
    }

    BrdEncoding old_enc = g_session.meta.encoding;
    win_dlg_save_context(old_enc, g_session.meta.bom);
    win_log(WIN_LOG_DEBUG, "save-as: opening dialog (cur enc %d)",
            (int)old_enc);
    BrdEncoding enc = old_enc;
    BrdEol eol = BRD_EOL_NONE;
    bool bom = g_session.meta.bom;
    win_modal_enter();
    bool chosen = win_dlg_save_as(g_main, path, &enc, &eol, &bom,
                                  win_prefs_get()->system_file_dialogs);
    win_modal_leave();
    if (!chosen) return false;

    return write_and_commit_meta(path, enc, eol, bom, "save-as");
}

bool save_as_flow(void)
{
    return save_as_flow_initial(NULL);
}

bool save_as_flow_at(const WCHAR *initial_path)
{
    return save_as_flow_initial(initial_path);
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

