#define _CRT_SECURE_NO_WARNINGS
#include "win_drop.h"
#include "win_main_internal.h"
#include "win_drop_policy.h"
#include "win_dlg_drop.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef struct {
    int count;
    WCHAR **paths;
} WinDropPayload;

static WinDropPayload *g_pending;
static bool g_busy;

static void win_drop_run(WinDropPayload *p);

static void payload_free(WinDropPayload *p)
{
    if (!p) return;
    for (int i = 0; i < p->count; i++) free(p->paths[i]);
    free(p->paths);
    free(p);
}

bool win_drop_child_mode(void)
{
    WCHAR buf[8];
    DWORD n = GetEnvironmentVariableW(BRED4_DROP_CHILD_ENV, buf,
                                      ARRAYSIZE(buf));
    SetEnvironmentVariableW(BRED4_DROP_CHILD_ENV, NULL);
    return n > 0 && n < ARRAYSIZE(buf) && buf[0] == L'1';
}

DWORD win_drop_child_parent(void)
{
    WCHAR buf[32];
    DWORD n = GetEnvironmentVariableW(BRED4_DROP_PARENT_ENV, buf,
                                      ARRAYSIZE(buf));
    SetEnvironmentVariableW(BRED4_DROP_PARENT_ENV, NULL);
    if (n == 0 || n >= ARRAYSIZE(buf)) return 0;

    WCHAR *end = NULL;
    unsigned long pid = wcstoul(buf, &end, 10);
    if (!end || *end || pid == 0) return 0;
    return (DWORD)pid;
}

void win_drop_begin(HDROP hdrop)
{
    if (!hdrop) return;

    if (g_busy || g_dlg_depth > 0) {
        DragFinish(hdrop);
        win_toast_show(L"Finish the current dialog first.");
        return;
    }

    UINT total = DragQueryFileW(hdrop, 0xFFFFFFFFu, NULL, 0);
    if (total == 0) {
        DragFinish(hdrop);
        return;
    }
    if (total > WIN_DROP_COLLECT_MAX) {
        DragFinish(hdrop);
        WCHAR text[128];
        swprintf(text, ARRAYSIZE(text),
                 L"Too many items: %u dropped, at most %d can be listed.",
                 total, WIN_DROP_COLLECT_MAX);
        win_toast_show(text);
        return;
    }

    WinDropPayload *p = calloc(1, sizeof *p);
    WCHAR **paths = calloc(total, sizeof *paths);
    if (!p || !paths) {
        free(p);
        free(paths);
        DragFinish(hdrop);
        win_toast_show(L"Cannot open files: out of memory.");
        return;
    }
    p->paths = paths;

    for (UINT i = 0; i < total; i++) {
        UINT need = DragQueryFileW(hdrop, i, NULL, 0);
        if (need == 0 || need >= MAX_PATH) {
            win_log(WIN_LOG_WARN, "drop: path skipped (len %u)", need);
            continue;
        }
        WCHAR *path = malloc(((size_t)need + 1) * sizeof(WCHAR));
        if (!path) break;
        if (DragQueryFileW(hdrop, i, path, need + 1) != need) {
            free(path);
            continue;
        }
        path[need] = 0;
        p->paths[p->count++] = path;
    }
    DragFinish(hdrop);

    if (p->count == 0) {
        payload_free(p);
        win_toast_show(L"No files to open.");
        return;
    }

    g_pending = p;
    g_busy = true;
    if (!PostMessageW(g_main, BRED4WM_DROP, 0, 0)) {
        g_pending = NULL;
        g_busy = false;
        payload_free(p);
        win_log(WIN_LOG_WARN, "drop: post failed (err %lu)", GetLastError());
    }
}

void win_drop_shutdown(void)
{
    WinDropPayload *p = g_pending;
    g_pending = NULL;
    g_busy = false;
    payload_free(p);
}

void win_drop_dispatch(void)
{
    WinDropPayload *p = g_pending;
    g_pending = NULL;
    if (!p) {
        g_busy = false;
        return;
    }
    if (g_dlg_depth > 0)
        win_toast_show(L"Finish the current dialog first.");
    else
        win_drop_run(p);
    payload_free(p);
    g_busy = false;
}

static bool path_is_dir(const WCHAR *lex)
{
    WinPathMedia media = win_path_media_class(lex);
    if (media != WIN_PATH_MEDIA_FIXED && media != WIN_PATH_MEDIA_RAMDISK)
        return false;
    return win_path_is_directory(lex);
}

/* A file already shown by this window: the leaf prefilter keeps the
 * canonical open (CreateFileW) limited to the rare same-name case. */
static bool same_file(const WCHAR *path)
{
    WCHAR cur[MAX_PATH];
    if (!win_path_lexical(g_session.meta.path, cur) || !cur[0]) return false;
    if (CompareStringOrdinal(file_name_only(path), -1,
                             file_name_only(cur), -1, TRUE) != CSTR_EQUAL)
        return false;
    if (win_drop_path_eq(path, cur)) return true;

    WCHAR canon[MAX_PATH];
    if (!win_path_canonical(path, canon) || !canon[0]) return false;
    if (win_drop_path_eq(canon, cur)) return true;

    WCHAR cur_canon[MAX_PATH];
    if (!win_path_canonical(cur, cur_canon) || !cur_canon[0]) return false;
    return win_drop_path_eq(canon, cur_canon);
}

static void same_file_alert(void)
{
    WinFileStat cur = win_file_stat(g_session.meta.path);
    bool changed = !win_session_disk_matches(&g_session, &cur);
    bool dirty = win_session_dirty(&g_session);

    static const TASKDIALOG_BUTTON ok_btn[] = { { IDOK, L"OK" } };
    static const TASKDIALOG_BUTTON reload_btn[] = {
        { DLG_BTN_RELOAD_NOW, L"Reload" },
        { IDCANCEL, L"Keep Current" },
    };
    static const TASKDIALOG_BUTTON discard_btn[] = {
        { DLG_BTN_RELOAD_NOW, L"Reload and Discard" },
        { IDCANCEL, L"Keep Current" },
    };

    if (!changed) {
        dlg_buttons(TD_INFORMATION_ICON,
                    dirty ? L"This file is already open with unsaved changes."
                          : L"This file is already open.",
                    dirty ? L"The disk copy is unchanged; your edits are kept."
                          : L"The disk copy is unchanged.",
                    ok_btn, 1, IDOK, IDOK);
        return;
    }

    /* Record the notice before any UI: the dialog's nested loop can
     * deliver WM_ACTIVATE, and a second disk dialog must not stack. */
    win_session_note_disk_notice(&g_session, &cur);
    doc_ui_refresh();

    int rc = dlg_buttons(dirty ? TD_WARNING_ICON : TD_INFORMATION_ICON,
                         L"The file has changed on disk.",
                         dirty ? L"Reload and discard your unsaved changes?"
                               : L"Reload it now?",
                         dirty ? discard_btn : reload_btn, 2,
                         IDCANCEL, IDCANCEL);
    if (rc == DLG_BTN_RELOAD_NOW) {
        if (doc_reload_preserve_view((int)g_session.meta.encoding))
            win_log(WIN_LOG_INFO, "drop: same file reloaded: %ls",
                    g_session.meta.path);
        else
            win_log(WIN_LOG_WARN, "drop: same file reload failed: %ls",
                    g_session.meta.path);
    }
}

static bool append_quoted(WCHAR *out, size_t cap, size_t *off,
                          const WCHAR *text)
{
    size_t len = wcslen(text);
    size_t trailing = 0;
    while (trailing < len && text[len - 1 - trailing] == L'\\') trailing++;

    size_t need = *off + 1 + len + trailing + 1 + 1;
    if (need > cap) return false;

    out[(*off)++] = L'"';
    for (size_t i = 0; i < len; i++) {
        if (text[i] == L'"') out[(*off)++] = L'\\';
        out[(*off)++] = text[i];
    }
    for (size_t i = 0; i < trailing; i++) out[(*off)++] = L'\\';
    out[(*off)++] = L'"';
    return true;
}

static bool spawn_one(const WCHAR *path)
{
    WCHAR exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        win_log(WIN_LOG_ERROR, "drop: exe path unavailable");
        return false;
    }

    WCHAR cmd[2 * MAX_PATH + 16];
    size_t off = 0;
    if (!append_quoted(cmd, ARRAYSIZE(cmd), &off, exe)
        || off + 1 >= ARRAYSIZE(cmd))
        return false;
    cmd[off++] = L' ';
    if (!append_quoted(cmd, ARRAYSIZE(cmd), &off, path)
        || off >= ARRAYSIZE(cmd))
        return false;
    cmd[off] = 0;

    STARTUPINFOW si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNOACTIVATE;

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL,
                        &si, &pi)) {
        win_log(WIN_LOG_WARN, "drop: spawn failed (err %lu): %ls",
                GetLastError(), path);
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

static void spawn_all(const WCHAR *const *paths, int n)
{
    if (n <= 0) return;

    WCHAR pid[32];
    swprintf(pid, ARRAYSIZE(pid), L"%lu",
             (unsigned long)GetCurrentProcessId());
    if (!SetEnvironmentVariableW(BRED4_DROP_CHILD_ENV, L"1")
        || !SetEnvironmentVariableW(BRED4_DROP_PARENT_ENV, pid))
        win_log(WIN_LOG_WARN, "drop: child env failed (err %lu)",
                GetLastError());

    int failed = 0;
    for (int i = 0; i < n; i++)
        if (!spawn_one(paths[i])) failed++;
    SetEnvironmentVariableW(BRED4_DROP_CHILD_ENV, NULL);
    SetEnvironmentVariableW(BRED4_DROP_PARENT_ENV, NULL);

    if (failed > 0) {
        WCHAR text[128];
        swprintf(text, ARRAYSIZE(text),
                 L"Could not open %d file(s) in new windows.", failed);
        win_toast_show(text);
    }
}

static void open_in_current(const WCHAR *path)
{
    WCHAR copy[MAX_PATH];
    wcsncpy(copy, path, MAX_PATH - 1);
    copy[MAX_PATH - 1] = 0;

    if (!prompt_save_changes()) return;
    mru_capture_view();
    if (doc_open_with_recovery(copy, BRD_ENC_AUTO, NULL, NULL, NULL))
        mru_touch_current();
}

static void win_drop_run(WinDropPayload *p)
{
    WCHAR *norm = calloc((size_t)p->count, MAX_PATH * sizeof(WCHAR));
    WinDropItem *items = calloc((size_t)p->count, sizeof *items);
    bool *checked = NULL;
    int *sel = NULL;

    if (!norm || !items) {
        win_toast_show(L"Cannot open files: out of memory.");
        goto done;
    }

    int n = 0;
    for (int i = 0; i < p->count; i++) {
        WCHAR lex[MAX_PATH];
        if (!win_path_lexical(p->paths[i], lex) || !lex[0]) {
            win_log(WIN_LOG_WARN, "drop: bad path skipped");
            continue;
        }
        WCHAR *slot = norm + (size_t)n * MAX_PATH;
        wcsncpy(slot, lex, MAX_PATH - 1);
        slot[MAX_PATH - 1] = 0;
        items[n].path = slot;
        items[n].is_dir = path_is_dir(slot);
        n++;
    }
    n = win_drop_dedupe(items, n);

    int folders = 0;
    for (int i = 0; i < n; i++)
        if (items[i].is_dir) folders++;
    if (folders > 0) {
        WCHAR text[96];
        swprintf(text, ARRAYSIZE(text), L"%d folder(s) skipped.", folders);
        win_toast_show(text);
    }

    WinDropDecision decision = win_drop_decide(items, n);
    if (decision.mode == WIN_DROP_MODE_NONE) {
        win_toast_show(L"No files to open.");
        goto done;
    }

    checked = calloc((size_t)n, sizeof *checked);
    sel = calloc((size_t)n, sizeof *sel);
    if (!checked || !sel) {
        win_toast_show(L"Cannot open files: out of memory.");
        goto done;
    }

    if (decision.mode == WIN_DROP_MODE_DIALOG) {
        win_drop_default_checked(items, n, checked);
        int picked = 0;
        win_modal_enter();
        bool ok = win_dlg_drop(g_main, g_inst, items, n, checked, &picked);
        win_modal_leave();
        if (!ok) goto done;
    } else {
        for (int i = 0; i < n; i++) checked[i] = !items[i].is_dir;
    }

    int sc = 0;
    for (int i = 0; i < n; i++)
        if (checked[i] && !items[i].is_dir) sel[sc++] = i;
    if (sc == 0) goto done;

    bool single = sc == 1;

    int same = -1;
    for (int k = 0; k < sc; k++)
        if (same_file(items[sel[k]].path)) {
            same = k;
            break;
        }
    if (same >= 0) {
        same_file_alert();
        for (int k = same; k + 1 < sc; k++) sel[k] = sel[k + 1];
        sc--;
        if (sc == 0) goto done;
    }

    bool blank = !g_session.meta.path[0]
              && !win_session_dirty(&g_session)
              && !win_session_has_text(&g_session);

    int first = -1;
    if (blank) {
        first = sel[0];
        for (int k = 0; k + 1 < sc; k++) sel[k] = sel[k + 1];
        sc--;
    } else if (single && same < 0) {
        open_in_current(items[sel[0]].path);
        goto done;
    }

    mru_ensure_loaded();
    for (int k = sc - 1; k >= 0; k--) {
        const WCHAR *path = items[sel[k]].path;
        if (win_path_media_store_allowed(path))
            win_mru_touch(&g_mru, path, BRD_ENC_AUTO, NULL, NULL);
    }

    if (first >= 0) {
        WCHAR copy[MAX_PATH];
        wcsncpy(copy, items[first].path, MAX_PATH - 1);
        copy[MAX_PATH - 1] = 0;
        if (doc_open_with_recovery(copy, BRD_ENC_AUTO, NULL, NULL, NULL))
            mru_touch_current();
        else
            win_mru_save(&g_mru);
    } else {
        win_mru_save(&g_mru);
    }

    if (sc > 0) {
        const WCHAR **spawn = calloc((size_t)sc, sizeof *spawn);
        if (!spawn) {
            win_toast_show(L"Cannot open files: out of memory.");
            goto done;
        }
        for (int k = 0; k < sc; k++) spawn[k] = items[sel[k]].path;
        spawn_all(spawn, sc);
        free(spawn);
    }

done:
    free(norm);
    free(items);
    free(checked);
    free(sel);
}
