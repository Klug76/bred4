#include "win_main_internal.h"
#include "win_elevate.h"

void recovery_session_end_unblock(void)
{
    if (!g_main || !IsWindow(g_main)) return;
    ShutdownBlockReasonDestroy(g_main);
    win_log(WIN_LOG_INFO, "endsession: unblocked");
}

void recovery_forget(void)
{
    recovery_session_end_unblock();
    if (!g_recovery_file[0]) return;
    if (!win_recovery_delete(g_recovery_file)) {
        win_log(WIN_LOG_WARN, "recovery: delete failed, still tracking %ls",
                g_recovery_file);
        return;
    }
    win_log(WIN_LOG_INFO, "recovery: dropped %ls", g_recovery_file);
    g_recovery_file[0] = 0;
}

static void clamp_placement(WINDOWPLACEMENT *wp)
{
    RECT *r = &wp->rcNormalPosition;
    if (r->right <= r->left || r->bottom <= r->top) return;

    HMONITOR mon = MonitorFromRect(r, MONITOR_DEFAULTTONULL);
    if (!mon)
        mon = MonitorFromPoint((POINT){ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return;

    const RECT w = mi.rcWork;
    int width  = r->right - r->left;
    int height = r->bottom - r->top;
    if (width > w.right - w.left) width = w.right - w.left;
    if (height > w.bottom - w.top) height = w.bottom - w.top;

    if (r->left < w.left) r->left = w.left;
    if (r->top < w.top) r->top = w.top;
    r->right  = r->left + width;
    r->bottom = r->top + height;
    if (r->right > w.right) {
        r->right = w.right;
        r->left = r->right - width;
    }
    if (r->bottom > w.bottom) {
        r->bottom = w.bottom;
        r->top = r->bottom - height;
    }
}

void apply_pending_placement(void)
{
    if (!g_has_pending_placement) return;
    g_has_pending_placement = false;
    clamp_placement(&g_pending_placement);
    if (!SetWindowPlacement(g_main, &g_pending_placement))
        win_log(WIN_LOG_WARN, "placement: restore failed (err %lu)",
                GetLastError());
}

void apply_pending_view(void)
{
    if (!g_has_pending_view) return;
    g_has_pending_view = false;
    if (!g_active_pane) g_active_pane = g_panes[0];
    if (!g_active_pane) return;
    win_edit_restore_view_persist(g_active_pane, &g_pending_view);
    BrdView after;
    win_edit_get_view(g_active_pane, &after);
    win_log(WIN_LOG_INFO,
            "recovery: view stored %d:%d cell=%d aff=%d -> %d:%d aff=%d",
            g_pending_view.caret_row, g_pending_view.caret_col,
            (int)g_pending_view.caret_cell, (int)g_pending_view.caret_affinity,
            after.caret_row, after.caret_col, (int)after.caret_affinity);
    SendMessageW(g_main, BRED4WM_CARET, (WPARAM)g_active_pane, 0);
}

/* A primary restore keeps its claim until the fan-out is done: the claim
 * is invisible to the *.brd scan, so the same document cannot be spawned
 * into a second window. */
void recovery_unclaim_tracked(void)
{
    if (!g_recovery_file[0]) return;
    WCHAR base[MAX_PATH];
    if (win_recovery_unclaim(g_recovery_file, base)) {
        wcsncpy(g_recovery_file, base, MAX_PATH - 1);
        g_recovery_file[MAX_PATH - 1] = 0;
        win_log(WIN_LOG_INFO, "recovery: tracking %ls", g_recovery_file);
    }
}

/* Replaces the current document with a claimed recovery. use_placement
 * is true only for startup restores; Open/DnD keeps the window geometry.
 * The claim stays tracked until the caller finishes its startup work. */
bool recovery_install(const WCHAR *claim, bool use_placement,
                             WinRecoveryLoadStatus *out_status)
{
    RecoveryInfo info;
    BrdFile *file = NULL;
    FloPool *load_pool = win_pool_create();
    if (!load_pool) {
        if (out_status) *out_status = WIN_RECOVERY_LOAD_NO_MEMORY;
        win_log(WIN_LOG_ERROR, "recovery: pool create failed: %ls", claim);
        win_toast_show(L"A recovered document could not be restored.");
        return false;
    }
    BrdDoc *doc = win_recovery_load_ex(claim, load_pool, &info, &file,
                                       out_status);
    if (!doc) {
        win_log(WIN_LOG_ERROR, "recovery: load failed: %ls", claim);
        win_toast_show(L"A recovered document could not be restored.");
        flo_pool_destroy(load_pool);
        return false;
    }

    brd_cells_max_prime(doc);
    recovery_forget();
    win_session_install_recovery(&g_session, file, doc, &info);
    win_elevate_seen_reset();
    win_pool_replace(load_pool);
    flo_squeeze(g_pool);
    panes_set_doc(g_session.doc);

    g_pending_view = info.view;
    g_has_pending_view = true;

    g_has_pending_placement = false;
    if (use_placement && info.placement.length == sizeof(WINDOWPLACEMENT)
        && info.placement.showCmd >= SW_SHOWNORMAL
        && info.placement.showCmd <= SW_SHOWMAXIMIZED) {
        g_pending_placement = info.placement;
        g_has_pending_placement = true;
    }

    wcsncpy(g_recovery_file, claim, MAX_PATH - 1);
    g_recovery_file[MAX_PATH - 1] = 0;

    doc_ui_refresh();
    win_log(WIN_LOG_INFO, "recovery: restored %ls (%d lines, claim %ls)",
            info.path[0] ? info.path : L"NoName", g_session.doc->line_count,
            g_recovery_file);
    return true;
}

/* A failed restore must not destroy the snapshot: put the claim back under
 * its .brd name and move it out of the scan namespace. A pool-budget
 * refusal is kept as .oversize, any other failure as .bad. */
void recovery_quarantine_claim(const WCHAR *claim,
                                      WinRecoveryLoadStatus status)
{
    WCHAR file[MAX_PATH];
    if (win_recovery_status_retryable(status)) {
        /* A resource failure, not an invalid snapshot: return it to the
         * scan namespace instead of hiding it as .bad or .oversize.
         * A later launch (or a closed document) retries. */
        if (win_recovery_unclaim(claim, file))
            win_log(WIN_LOG_WARN, "recovery: kept for retry: %ls", file);
        else
            win_log(WIN_LOG_WARN, "recovery: unclaim failed: %ls", claim);
        return;
    }
    if (!win_recovery_unclaim(claim, file)) {
        win_recovery_quarantine(claim, L"bad", NULL);
        return;
    }
    win_recovery_quarantine(file, L"bad", NULL);
}

bool recovery_write_if_dirty(void)
{
    if (!g_session.doc || !win_session_dirty(&g_session)) {
        recovery_forget();
        return true;
    }

    RecoveryInfo info;
    memset(&info, 0, sizeof(info));
    win_session_fill_recovery_info(&g_session, &info);

    HWND pane = g_active_pane ? g_active_pane : g_panes[0];
    if (pane) {
        BrdSaveOpts o = {
            .encoding     = g_session.meta.encoding,
            .eol_override = g_session.meta.eol_policy,
            .bom          = g_session.meta.bom,
        };
        if (!win_edit_capture_persist(pane, &o, &info.view))
            brd_view_persist_init(&info.view);
    }
    if (g_main) {
        WINDOWPLACEMENT wp;
        memset(&wp, 0, sizeof(wp));
        wp.length = sizeof(wp);
        if (GetWindowPlacement(g_main, &wp))
            info.placement = wp;
        else
            win_log(WIN_LOG_WARN, "placement: save failed (err %lu)",
                    GetLastError());
    }

    if (!win_recovery_write(g_session.doc, &info, g_recovery_file)) {
        win_log(WIN_LOG_ERROR, "recovery: write failed");
        return false;
    }
    return true;
}

/* Restore a minimized window and ask the shell for the foreground.
 * Returns false when the request was refused. */
void recovery_toast(int restored, bool primary_restored, bool child)
{
    if (child || restored <= 0) return;
    if (restored == 1 && primary_restored) {
        if (g_session.meta.path[0])
            win_toast_show_path(L"Restored unsaved changes: ", g_session.meta.path);
        else
            win_toast_show(L"Restored unsaved changes.");
        return;
    }
    WCHAR text[96];
    swprintf(text, 96, L"Restored %d unsaved document(s).", restored);
    win_toast_show(text);
}

