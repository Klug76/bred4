#include "win_main_internal.h"
#include "win_recovery_sched.h"
#include "win_elevate.h"
#include <limits.h>

#define RECOVERY_TIMER 3

static WinRecoverySched g_rec_sched;
static bool g_rec_shutdown;
static bool g_rec_write_failed;

static void recovery_periodic_tick(void);
static void recovery_set_status(bool paused, bool failed);

void recovery_session_end_unblock(void)
{
    if (!g_main || !IsWindow(g_main)) return;
    ShutdownBlockReasonDestroy(g_main);
    win_log(WIN_LOG_INFO, "endsession: unblocked");
}

/* Deletes the tracked container without touching the shutdown block
 * reason. Used by save/new/open, by the tick when the document returns
 * to clean, and by recovery_forget. */
void recovery_drop_current(void)
{
    win_recovery_sched_reset(&g_rec_sched);
    g_rec_write_failed = false;
    if (g_main) KillTimer(g_main, RECOVERY_TIMER);
    if (!g_recovery_file[0]) return;
    if (!win_recovery_delete(g_recovery_file)) {
        win_log(WIN_LOG_WARN, "recovery: delete failed, still tracking %ls",
                g_recovery_file);
        return;
    }
    win_log(WIN_LOG_INFO, "recovery: dropped %ls", g_recovery_file);
    g_recovery_file[0] = 0;
}

void recovery_forget(void)
{
    recovery_session_end_unblock();
    recovery_drop_current();
    recovery_set_status(false, false);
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
    panes_detach_doc();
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

static void recovery_status_refresh(void)
{
    if (g_status) win_statusbar_set_doc(g_status, &g_session);
}

static void recovery_set_status(bool paused, bool failed)
{
    if (g_session.meta.rec_paused == paused
        && g_session.meta.rec_failed == failed)
        return;
    g_session.meta.rec_paused = paused;
    g_session.meta.rec_failed = failed;
    recovery_status_refresh();
}

/* The snapshot bound needs the line count and the text bytes. When the
 * line index alone exceeds the cap, the O(lines) text walk is skipped and
 * zero bytes are passed; the bound is still over the cap. */
static void recovery_doc_size(uint64_t *text_bytes, uint64_t *line_count)
{
    *text_bytes = 0;
    *line_count = 0;
    if (!g_session.doc) return;
    *line_count = (uint64_t)g_session.doc->line_count;
    if (win_recovery_sched_snapshot_bound(0, *line_count)
        <= WIN_REC_PERIODIC_MAX)
        *text_bytes = brd_doc_text_bytes(g_session.doc);
}

static bool recovery_write_current(bool forced)
{
    if (!g_session.doc) return false;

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

    return forced
        ? win_recovery_write_forced(g_session.doc, &info, g_recovery_file)
        : win_recovery_write(g_session.doc, &info, g_recovery_file);
}

static void recovery_arm(void);

static void CALLBACK recovery_timer_proc(HWND wnd, UINT msg, UINT_PTR id,
                                         DWORD ticks)
{
    (void)msg;
    (void)id;
    (void)ticks;
    if (!wnd) return;
    KillTimer(wnd, RECOVERY_TIMER);
    recovery_periodic_tick();
    recovery_arm();
}

static void recovery_arm(void)
{
    if (!g_main || g_rec_shutdown) return;
    uint64_t now = GetTickCount64();
    uint64_t next = win_recovery_sched_next_ms(&g_rec_sched, now);
    if (!next) {
        KillTimer(g_main, RECOVERY_TIMER);
        return;
    }
    uint64_t delay = next > now ? next - now : 1;
    if (delay > INT_MAX) delay = INT_MAX;
    if (!SetTimer(g_main, RECOVERY_TIMER, (UINT)delay, recovery_timer_proc))
        win_log(WIN_LOG_WARN, "recovery: timer arm failed (err %lu)",
                GetLastError());
}

void recovery_note_edit(void)
{
    if (!g_session.doc || g_rec_shutdown) return;
    win_recovery_sched_note_edit(&g_rec_sched, GetTickCount64());
    recovery_arm();
}

static void recovery_write_result(bool ok, uint64_t now)
{
    if (ok) {
        win_recovery_sched_written(&g_rec_sched);
        g_rec_write_failed = false;
        recovery_set_status(false, false);
        return;
    }
    win_recovery_sched_failed(&g_rec_sched, now);
    if (!g_rec_write_failed) {
        win_log(WIN_LOG_WARN, "recovery: write failed");
        g_rec_write_failed = true;
    }
    recovery_set_status(false, true);
}

static void recovery_periodic_tick(void)
{
    if (!g_session.doc || g_rec_shutdown) return;

    uint64_t text_bytes = 0, line_count = 0;
    recovery_doc_size(&text_bytes, &line_count);
    bool dirty = win_session_dirty(&g_session);
    bool was_paused = g_rec_sched.paused;
    uint64_t now = GetTickCount64();

    switch (win_recovery_sched_tick(&g_rec_sched, dirty, text_bytes,
                                    line_count, now)) {
    case WIN_REC_DROP:
        recovery_drop_current();
        recovery_set_status(false, false);
        break;
    case WIN_REC_PAUSE:
        if (!was_paused)
            win_log(WIN_LOG_INFO,
                    "recovery: periodic paused: document >16 MiB");
        recovery_set_status(true, g_session.meta.rec_failed);
        break;
    case WIN_REC_WRITE:
        recovery_write_result(recovery_write_current(false), now);
        break;
    default:
        break;
    }
}

void recovery_flush_background(void)
{
    if (!g_session.doc || g_rec_shutdown) return;

    uint64_t text_bytes = 0, line_count = 0;
    recovery_doc_size(&text_bytes, &line_count);
    bool dirty = win_session_dirty(&g_session);
    bool was_paused = g_rec_sched.paused;
    uint64_t now = GetTickCount64();

    switch (win_recovery_sched_flush(&g_rec_sched, dirty, text_bytes,
                                     line_count)) {
    case WIN_REC_DROP:
        recovery_drop_current();
        recovery_set_status(false, false);
        break;
    case WIN_REC_PAUSE:
        if (!was_paused)
            win_log(WIN_LOG_INFO,
                    "recovery: background paused: document >16 MiB");
        recovery_set_status(true, g_session.meta.rec_failed);
        break;
    case WIN_REC_WRITE:
        recovery_write_result(recovery_write_current(false), now);
        recovery_arm();
        break;
    default:
        break;
    }
}

bool recovery_write_if_dirty(void)
{
    if (!g_session.doc || !win_session_dirty(&g_session)) {
        recovery_forget();
        return true;
    }

    uint64_t now = GetTickCount64();
    if (!recovery_write_current(true)) {
        win_log(WIN_LOG_ERROR, "recovery: write failed");
        return false;
    }
    recovery_write_result(true, now);
    return true;
}

void recovery_shutdown(void)
{
    g_rec_shutdown = true;
    win_recovery_sched_reset(&g_rec_sched);
    if (g_main) KillTimer(g_main, RECOVERY_TIMER);
    win_recovery_lock_release();
}

static void format_snap_time(uint64_t ft, WCHAR out[32])
{
    out[0] = 0;
    if (!ft) return;
    FILETIME f;
    f.dwLowDateTime  = (DWORD)ft;
    f.dwHighDateTime = (DWORD)(ft >> 32);
    FILETIME local;
    if (!FileTimeToLocalFileTime(&f, &local)) return;
    SYSTEMTIME st;
    if (!FileTimeToSystemTime(&local, &st)) return;
    if (!GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &st, NULL,
                        out, 32))
        out[0] = 0;
}

/* Restore a minimized window and ask the shell for the foreground.
 * Returns false when the request was refused. */
void recovery_toast(int restored, bool primary_restored, bool child)
{
    if (child || restored <= 0) return;
    WCHAR when[32];
    format_snap_time(g_session.meta.recovered_time_ft, when);
    if (restored == 1 && primary_restored) {
        WCHAR lead[64];
        if (when[0])
            swprintf(lead, ARRAYSIZE(lead),
                     L"Restored unsaved changes from %ls: ", when);
        else
            wcscpy(lead, L"Restored unsaved changes: ");
        if (g_session.meta.path[0]) {
            win_toast_show_path(lead, g_session.meta.path);
            return;
        }
        if (when[0]) {
            swprintf(lead, ARRAYSIZE(lead),
                     L"Restored unsaved changes from %ls.", when);
            win_toast_show(lead);
        } else {
            win_toast_show(L"Restored unsaved changes.");
        }
        return;
    }
    WCHAR text[96];
    swprintf(text, 96, L"Restored %d unsaved document(s).", restored);
    win_toast_show(text);
}
