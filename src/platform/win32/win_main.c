#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include "win_edit.h"
#include "win_log.h"
#include "win_vmem.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/brd_grid.h"
#include "core/brd_oom.h"
#include "core/flo_pool.h"
#include <stdlib.h>
#include <stdio.h>

#define MAIN_WND_CLASS   L"Bred4MainWnd"
#define IDM_ASSET_FIRST  100

#ifndef BRED4_ASSETS_DIR
#define BRED4_ASSETS_DIR L"assets"
#endif

static HWND       g_toolbar, g_status, g_main;
static HWND       g_panes[2];
static HWND       g_active_pane;
static bool       g_split_on;
static UINT       g_dpi = 96;
static HINSTANCE  g_inst;
static FloPool   *g_pool;
static BrdFile   *g_file;
static BrdDoc     *g_doc;
static WCHAR    **g_asset_paths;
static int        g_asset_count;

static void panes_set_doc(BrdDoc *doc)
{
    for (int i = 0; i < 2; i++)
        if (g_panes[i]) win_edit_set_doc(g_panes[i], doc);
}

static void panes_set_dpi(UINT dpi)
{
    for (int i = 0; i < 2; i++)
        if (g_panes[i]) win_edit_set_dpi(g_panes[i], dpi);
}

static int pane_index(HWND pane)
{
    for (int i = 0; i < 2; i++)
        if (g_panes[i] == pane) return i;
    return -1;
}

static void free_doc(void)
{
    if (g_doc) {
        brd_doc_close(g_doc);
        g_doc = NULL;
    }
    if (g_file) {
        brd_file_close(g_file);
        g_file = NULL;
    }
}

static double qpc_ms(LARGE_INTEGER from, LARGE_INTEGER to)
{
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    return (double)(to.QuadPart - from.QuadPart) * 1000.0
         / (double)freq.QuadPart;
}

static bool read_file_bytes(const WCHAR *path, uint8_t **out, size_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart < 0
        || (unsigned long long)sz.QuadPart > BRD_MAX_FILE_SIZE) {
        CloseHandle(f);
        return false;
    }

    uint8_t *buf = (uint8_t *)malloc((size_t)sz.QuadPart + 2);
    if (!buf) {
        CloseHandle(f);
        return false;
    }
    DWORD got = 0;
    BOOL ok = ReadFile(f, buf, (DWORD)sz.QuadPart, &got, NULL);
    CloseHandle(f);
    if (!ok || got != (DWORD)sz.QuadPart) {
        free(buf);
        return false;
    }
    buf[sz.QuadPart]     = 0;
    buf[sz.QuadPart + 1] = 0;
    *out     = buf;
    *out_len = (size_t)sz.QuadPart;
    return true;
}

static void load_path(const WCHAR *path)
{
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);

    uint8_t *buf = NULL;
    size_t len = 0;
    if (!read_file_bytes(path, &buf, &len)) {
        win_log(WIN_LOG_ERROR, "open failed: %ls", path);
        return;
    }

    BrdFile *file = brd_file_from_mem(buf, len);
    if (!file) return;
    BrdDoc *doc = brd_doc_from_file(file, g_pool);
    if (!doc) {
        brd_file_close(file);
        return;
    }

    LARGE_INTEGER tscan;
    QueryPerformanceCounter(&tscan);
    brd_grid_recompute_max_cells(doc);

    QueryPerformanceCounter(&t1);
    win_log(WIN_LOG_INFO,
            "loaded %ls: %Iu bytes, %d lines, max_cells=%u, %.1f ms",
            path, len, doc->line_count, doc->max_cells,
            qpc_ms(t0, t1));
    if (win_log_prof())
        win_log(WIN_LOG_INFO, "prof: load doc %.1f ms / maxscan %.1f ms",
                qpc_ms(t0, tscan), qpc_ms(tscan, t1));

    free_doc();
    flo_squeeze(g_pool);   /* old doc's RAM back; the new doc already lives in the pool */
    g_file = file;
    g_doc  = doc;
    panes_set_doc(doc);
    SetWindowTextW(g_main, path);
}

/* ── Debug menu: every file under the assets directory ─────────────── */

static void append_asset(const WCHAR *dir, const WIN32_FIND_DATAW *fd)
{
    WCHAR **paths = (WCHAR **)realloc(
        g_asset_paths, (size_t)(g_asset_count + 1) * sizeof(WCHAR *));
    if (!paths) return;
    g_asset_paths = paths;

    size_t n = wcslen(dir) + wcslen(fd->cFileName) + 2;
    WCHAR *full = (WCHAR *)malloc(n * sizeof(WCHAR));
    if (!full) return;
    wcscpy(full, dir);
    wcscat(full, L"\\");
    wcscat(full, fd->cFileName);
    g_asset_paths[g_asset_count++] = full;
}

static void build_debug_menu(HINSTANCE inst)
{
    HMENU bar = CreateMenu();
    HMENU dbg = CreatePopupMenu();

    WCHAR pattern[MAX_PATH];
    wcscpy(pattern, BRED4_ASSETS_DIR);
    wcscat(pattern, L"\\*");

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            append_asset(BRED4_ASSETS_DIR, &fd);
            AppendMenuW(dbg, MF_STRING,
                        IDM_ASSET_FIRST + g_asset_count - 1,
                        fd.cFileName);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)dbg, L"Debug");
    SetMenu(g_main, bar);
    (void)inst;
}

/* ── layout ─────────────────────────────────────────────────────────── */

static void layout_children(void)
{
    RECT rc;
    GetClientRect(g_main, &rc);
    int w = rc.right;
    int h = rc.bottom;

    SendMessageW(g_toolbar, WM_SIZE, 0, 0);
    SendMessageW(g_status, WM_SIZE, 0, 0);

    /* status parts: [Ln/Col][char at caret][rest] */
    int edges[2];
    edges[0] = w >= 300 ? 150 : w / 2;
    edges[1] = w;
    SendMessageW(g_status, SB_SETPARTS, 2, (LPARAM)edges);

    RECT rt = { 0 }, rs = { 0 };
    GetWindowRect(g_toolbar, &rt);
    GetWindowRect(g_status, &rs);
    int th = rt.bottom - rt.top;
    int sh = rs.bottom - rs.top;
    if (!g_panes[0]) return;
    if (!g_split_on) {
        MoveWindow(g_panes[0], 0, th, w, h - th - sh, TRUE);
        return;
    }
    /* stacked 50/50 with a thin dpi-scaled divider gap between the panes */
    int div = MulDiv(4, (int)g_dpi, 96);
    int half = (h - th - sh - div) / 2;
    MoveWindow(g_panes[0], 0, th, w, half, TRUE);
    MoveWindow(g_panes[1], 0, th + half + div, w,
               h - th - sh - half - div, TRUE);
}

/* ── main window ────────────────────────────────────────────────────── */

static void statusbar_from_pane(HWND pane)
{
    if (!pane || !g_status) return;
    int ln, col;
    win_edit_get_caret(pane, &ln, &col);
    WCHAR buf[64];
    swprintf(buf, 64, L"Ln %d, Col %d", ln, col);
    SendMessageW(g_status, SB_SETTEXTW, 0, (LPARAM)buf);

    WCHAR ch[4];
    win_edit_get_char_at_caret(pane, ch, 4);
    WCHAR hex[16] = L"";
    if (ch[0]) {
        uint32_t cp = ch[0];
        if (cp >= 0xD800u && cp <= 0xDBFFu
            && ch[1] >= 0xDC00u && ch[1] <= 0xDFFFu)
            cp = 0x10000u + ((cp - 0xD800u) << 10) + (ch[1] - 0xDC00u);
        swprintf(hex, 16, L"U+%04X", cp);
    }
    SendMessageW(g_status, SB_SETTEXTW, 1, (LPARAM)hex);
}

/* Reveal the hidden pane with the active pane's view state handed over;
 * the caller owns focus — it may move only after layout_children(). */
static void split_reveal_pane(void)
{
    if (!g_panes[1]) return;
    /* size the sibling before the hand-over: the copy's clamp must see
     * the final stack geometry, and a later WM_SIZE cannot undo a
     * shrink done against stale (pre-layout) metrics */
    layout_children();
    win_edit_copy_view(g_panes[1],
                       g_panes[1] == g_active_pane ? g_panes[0]
                                                   : g_active_pane);
    ShowWindow(g_panes[1], SW_SHOWNOACTIVATE);
}

static LRESULT CALLBACK main_wnd_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_SIZE:
        layout_children();
        return 0;

    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id >= IDM_ASSET_FIRST && id < IDM_ASSET_FIRST + g_asset_count) {
            if (win_log_prof())
                win_log(WIN_LOG_INFO, "prof: menu cmd %d", id);
            load_path(g_asset_paths[id - IDM_ASSET_FIRST]);
        }
        return 0;
    }

    case BRED4WM_CARET:
        statusbar_from_pane((HWND)wp);
        return 0;

    case BRED4WM_PANE_FOCUSED:
        g_active_pane = (HWND)wp;
        statusbar_from_pane(g_active_pane);
        return 0;

    case BRED4WM_DOC_CHANGED: {
        /* synchronous fan-out: lp points to a stack BrdEditInfo of the
         * sending pane and must reach every sibling before the sender's
         * call frame unwinds */
        HWND src = (HWND)wp;
        if (!src) src = g_active_pane;
        for (int i = 0; i < 2; i++)
            if (g_panes[i] && g_panes[i] != src)
                SendMessageW(g_panes[i], BRED4WM_DOC_APPLY, 0, lp);
        return 0;
    }

    case BRED4WM_SCAN_PUBLISHED:
        for (int i = 0; i < 2; i++)
            if (g_panes[i])
                SendMessageW(g_panes[i], BRED4WM_SCAN_PUBLISHED, 0, 0);
        return 0;

    case BRED4WM_TOGGLE_SPLIT:
        g_split_on = !g_split_on;
        if (g_split_on) {
            split_reveal_pane();
            if (g_panes[1]) SetFocus(g_panes[1]);
        } else {
            /* unsplit keeps the active pane's state: if it was the lower
             * one, hand its view to the pane that stays on screen */
            bool lower = g_panes[1] && g_active_pane == g_panes[1];
            if (lower) win_edit_copy_view(g_panes[0], g_panes[1]);
            if (g_panes[1]) ShowWindow(g_panes[1], SW_HIDE);
            if (lower) SetFocus(g_panes[0]);
            layout_children();
        }
        win_log(WIN_LOG_INFO, "split: %d (pane %d)",
                (int)g_split_on, pane_index(g_active_pane));
        return 0;

    case BRED4WM_FOCUS_NEXT_PANE:
        if (!g_split_on) {
            g_split_on = true;
            split_reveal_pane();
            win_log(WIN_LOG_INFO, "split: %d (pane %d)",
                    (int)g_split_on, pane_index(g_active_pane));
        }
        SetFocus(g_active_pane == g_panes[0] ? g_panes[1] : g_panes[0]);
        return 0;

    case WM_DPICHANGED: {
        UINT dpi = LOWORD(wp);
        const RECT *sug = (const RECT *)lp;
        SetWindowPos(wnd, NULL, sug->left, sug->top,
                     sug->right - sug->left, sug->bottom - sug->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        g_dpi = dpi;
        panes_set_dpi(dpi);
        return 0;
    }

    case WM_ACTIVATE:
        win_log(WIN_LOG_DEBUG, "main activate: state=%u min=%d",
                (unsigned)LOWORD(wp), (int)(short)HIWORD(wp));
        break;

    case WM_SETFOCUS:
        win_log(WIN_LOG_DEBUG, "focus: main set");
        if (g_active_pane) SetFocus(g_active_pane);
        return 0;

    case WM_ACTIVATEAPP:
        win_log(WIN_LOG_DEBUG, "main activateapp: %d", (int)wp);
        for (int i = 0; i < 2; i++)
            if (g_panes[i])
                win_edit_notify_app_active(g_panes[i], wp != 0);
        return 0;

    case WM_SETTINGCHANGE:
        for (int i = 0; i < 2; i++)
            if (g_panes[i])
                win_edit_notify_settings_changed(g_panes[i]);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

static ATOM register_main_class(HINSTANCE inst)
{
    WNDCLASSEXW wc = { 0 };
    wc.cbSize        = sizeof(wc);
    wc.style          = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc    = main_wnd_proc;
    wc.hInstance      = inst;
    wc.hIcon          = LoadIconW(NULL, IDI_APPLICATION);
    wc.hIconSm        = wc.hIcon;
    wc.hCursor        = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground  = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName  = MAIN_WND_CLASS;
    return RegisterClassExW(&wc);
}

static HWND create_toolbar(HWND parent)
{
    HWND tb = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL,
        WS_CHILD | WS_VISIBLE | TBSTYLE_FLAT | TBSTYLE_TOOLTIPS,
        0, 0, 0, 0, parent, NULL, GetModuleHandleW(NULL), NULL);
    if (tb)
        SendMessageW(tb, TB_BUTTONSTRUCTSIZE, (WPARAM)sizeof(TBBUTTON), 0);
    return tb;
}

static HWND create_statusbar(HWND parent)
{
    return CreateWindowExW(0, STATUSCLASSNAMEW, NULL,
        WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
        0, 0, 0, 0, parent, NULL, GetModuleHandleW(NULL), NULL);
}

static void app_oom_report(const char *source, const char *site,
                           size_t bytes, const char *detail)
{
    win_log(WIN_LOG_ERROR, "OOM: %s %s %Iu bytes%s",
            source, site, bytes, detail ? detail : "");
}

int APIENTRY wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show)
{
    (void)prev;
    (void)cmdline;

    win_log_init();
    brd_oom_set_hook(app_oom_report);
    LARGE_INTEGER pt0;
    QueryPerformanceCounter(&pt0);
#define PROF_TMARK(name)                                                  \
    do { if (win_log_prof())                                              \
             win_log(WIN_LOG_INFO, "prof: t+%7.0f ms %s",                 \
                     win_log_prof_ms(pt0), name); } while (0)

    INITCOMMONCONTROLSEX icc = {
        sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES
    };
    InitCommonControlsEx(&icc);

    if (!register_main_class(inst) || !win_edit_register(inst))
        return 1;
    PROF_TMARK("classes");

    g_pool = flo_pool_create(512, win_vmem_ops());
    if (!g_pool) return 1;

    g_main = CreateWindowExW(0, MAIN_WND_CLASS, L"Bred4",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1000, 700,
        NULL, NULL, inst, NULL);
    if (!g_main) return 1;
    g_inst = inst;

    PROF_TMARK("main window");

    g_toolbar = create_toolbar(g_main);
    g_status  = create_statusbar(g_main);
    {
        HDC hdc = GetDC(g_main);
        g_dpi = (UINT)GetDeviceCaps(hdc, LOGPIXELSX);
        ReleaseDC(g_main, hdc);
    }

    /* both panes exist from the start; the sibling only shows on
     * Ctrl+Divide (in Debug it is on immediately, like invisibles) */
    g_panes[0] = win_edit_create(g_main, inst);
    g_panes[1] = win_edit_create(g_main, inst);
    if (g_panes[0]) win_edit_set_pane_index(g_panes[0], 0);
    if (g_panes[1]) win_edit_set_pane_index(g_panes[1], 1);
    g_active_pane = g_panes[0];
#ifdef _DEBUG
    g_split_on = true;
#endif
    if (g_panes[1])
        ShowWindow(g_panes[1], g_split_on ? SW_SHOWNOACTIVATE : SW_HIDE);
    PROF_TMARK("edit (fonts, 2 panes)");

    build_debug_menu(inst);
    PROF_TMARK("menu");

    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        if (argc >= 2)
            load_path(argv[1]);
        LocalFree(argv);
    }
    if (!g_doc && g_asset_count > 0)
        load_path(g_asset_paths[0]);
    PROF_TMARK("autoload");

    RECT rc;
    GetClientRect(g_main, &rc);
    SendMessageW(g_main, WM_SIZE, SIZE_RESTORED,
                 MAKELPARAM(rc.right, rc.bottom));

    ShowWindow(g_main, show);
    UpdateWindow(g_main);
    PROF_TMARK("shown");
#undef PROF_TMARK
    SetFocus(g_active_pane);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    free_doc();

    size_t live_blocks = 0, live_bytes = 0;
    flo_live_state(g_pool, &live_blocks, &live_bytes);
    win_log_set_level(WIN_LOG_INFO);
    win_log(live_blocks ? WIN_LOG_ERROR : WIN_LOG_INFO,
            "flo exit: %Iu live blocks, %Iu bytes%s",
            live_blocks, live_bytes, live_blocks ? " - LEAK" : "");

    for (int i = 0; i < g_asset_count; i++)
        free(g_asset_paths[i]);
    free(g_asset_paths);
    flo_pool_destroy(g_pool);
    win_log_shutdown();
    return (int)msg.wParam;
}