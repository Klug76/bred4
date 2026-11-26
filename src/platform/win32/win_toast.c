#define _CRT_SECURE_NO_WARNINGS
#include "win_toast.h"
#include "win_chrome.h"
#include <commctrl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <wchar.h>

#define TOAST_CLASS  L"Bred4ToastWnd"
#define TOAST_TIMER  7     /* app-unique id */
#define TOAST_QUEUE  3
/* ── toast strip window ───────────────────────────────────────────── */

static HWND   g_wnd;
static HFONT  g_font;
static int    g_h = 24;
static int    g_w;          /* last layout width, 0 until first layout */
static int    g_x;          /* last layout left, screen coords */
static int    g_y;          /* last layout top, screen coords */
static int    g_swipe_min = 64;
static bool   g_swipe_on;
static int    g_swipe_x0;

typedef struct {
    WCHAR text[WIN_TOAST_TEXT_MAX];
    int   path_off;         /* 0 = plain message */
} ToastMsg;

static ToastMsg g_queue[TOAST_QUEUE];
static int    g_count;      /* queued entries (index 0 is on screen) */
static bool   g_active;     /* the countdown runs only while the app is active */

#ifdef WIN_TOAST_TEST
static unsigned g_test_count;
static WCHAR    g_test_last[WIN_TOAST_TEXT_MAX];
static int      g_test_path_off;

void win_toast_test_reset(void)
{
    g_test_count = 0;
    g_test_last[0] = 0;
    g_test_path_off = 0;
}

unsigned win_toast_test_count(void)
{
    return g_test_count;
}

const WCHAR *win_toast_test_last_text(void)
{
    return g_test_last;
}

int win_toast_test_last_path_off(void)
{
    return g_test_path_off;
}

unsigned win_toast_test_duration_ms(void)
{
    return BRED4_TOAST_MS;
}
#endif

static void paint(HWND wnd, HDC dc)
{
    RECT rc;
    GetClientRect(wnd, &rc);
    if (win_chrome_is_dark()) {
        FillRect(dc, &rc, win_chrome_ctrl_brush());
        FrameRect(dc, &rc, win_chrome_edge_brush());
    } else {
        FillRect(dc, &rc, (HBRUSH)(COLOR_INFOBK + 1));
    }
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, g_font);
    SetTextColor(dc, win_chrome_is_dark()
        ? win_chrome_colors()->text
        : GetSysColor(COLOR_INFOTEXT));
    RECT pad = rc;
    pad.left += 6;

    const ToastMsg *m = &g_queue[0];
    if (m->path_off > 0 && m->path_off < (int)wcslen(m->text)) {
        SIZE lead;
        GetTextExtentPoint32W(dc, m->text, m->path_off, &lead);
        DrawTextW(dc, m->text, m->path_off, &pad,
                  DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        pad.left += lead.cx;
        DrawTextW(dc, m->text + m->path_off, -1, &pad,
                  DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX
                  | DT_PATH_ELLIPSIS);
    } else {
        DrawTextW(dc, m->text, -1, &pad, DT_SINGLELINE | DT_VCENTER);
    }
}

static void toast_timer_sync(HWND wnd)
{
    if (g_active && g_count > 0)
        SetTimer(wnd, TOAST_TIMER, BRED4_TOAST_MS, NULL);
    else
        KillTimer(wnd, TOAST_TIMER);
}

/* Drop the current message; show the next one or hide. */
static void toast_advance(HWND wnd)
{
    KillTimer(wnd, TOAST_TIMER);
    g_swipe_on = false;
    if (g_count > 0) {
        memmove(g_queue, g_queue + 1,
                (size_t)(g_count - 1) * sizeof g_queue[0]);
        g_count--;
    }
    if (g_count > 0) {
        toast_timer_sync(wnd);
        InvalidateRect(wnd, NULL, FALSE);
        UpdateWindow(wnd);
    } else {
        ShowWindow(wnd, SW_HIDE);
    }
}

static LRESULT CALLBACK toast_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(wnd, &ps);
        paint(wnd, ps.hdc);
        EndPaint(wnd, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wp == TOAST_TIMER) toast_advance(wnd);
        return 0;
    case WM_MOUSEMOVE: {
        int x = (int)(short)LOWORD(lp);
        if (!g_active) return 0;
        if (!g_swipe_on) {
            TRACKMOUSEEVENT tme;
            memset(&tme, 0, sizeof tme);
            tme.cbSize = sizeof tme;
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = wnd;
            TrackMouseEvent(&tme);
            g_swipe_on = true;
            g_swipe_x0 = x;
        } else if (abs(x - g_swipe_x0) >= g_swipe_min) {
            toast_advance(wnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_swipe_on = false;
        return 0;
    case WM_LBUTTONDOWN:
        /* a click is an intentional act, so it brings the app forward;
         * the toast itself stays non-activating */
        if (!g_active) SetForegroundWindow(GetParent(wnd));
        toast_advance(wnd);
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_NCCREATE:
        return TRUE;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

BOOL win_toast_init(HWND parent, HINSTANCE inst)
{
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = toast_proc;
    wc.hInstance     = inst;
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = TOAST_CLASS;
    if (!RegisterClassExW(&wc)) return FALSE;

    NONCLIENTMETRICSW ncm;
    memset(&ncm, 0, sizeof ncm);
    ncm.cbSize = sizeof ncm;
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);

    g_wnd = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                            TOAST_CLASS, L"", WS_POPUP, 0, 0, 10, g_h,
                            parent, NULL, inst, NULL);
    return g_wnd != NULL;
}

void win_toast_layout(HWND parent, int width, int y_above_status)
{
    if (!g_wnd || !parent) return;
    HDC hdc = GetDC(parent);
    UINT dpi = (UINT)GetDeviceCaps(hdc, LOGPIXELSX);
    ReleaseDC(parent, hdc);
    g_h = MulDiv(22, (int)dpi, 96);
    g_swipe_min = MulDiv(64, (int)dpi, 96);
    if (g_swipe_min < 16) g_swipe_min = 16;
    POINT pt = { 0, y_above_status - g_h };
    ClientToScreen(parent, &pt);
    g_w = width;
    g_x = pt.x;
    g_y = pt.y;
    SetWindowPos(g_wnd, NULL, g_x, g_y, width, g_h,
                 SWP_NOACTIVATE | SWP_NOZORDER);
}

static void toast_push(const WCHAR *text, int path_off)
{
    if (!text || !text[0]) return;
#ifdef WIN_TOAST_TEST
    g_test_count++;
    wcsncpy(g_test_last, text, WIN_TOAST_TEXT_MAX - 1);
    g_test_last[WIN_TOAST_TEXT_MAX - 1] = 0;
    g_test_path_off = path_off;
#endif
    if (!g_wnd) return;
    if (g_count >= TOAST_QUEUE) {
        /* room comes from the oldest pending message, not the newest */
        memmove(g_queue + 1, g_queue + 2,
                (size_t)(TOAST_QUEUE - 2) * sizeof g_queue[0]);
        g_count = TOAST_QUEUE - 1;
    }
    ToastMsg *m = &g_queue[g_count];
    wcsncpy(m->text, text, WIN_TOAST_TEXT_MAX - 1);
    m->text[WIN_TOAST_TEXT_MAX - 1] = 0;
    m->path_off = path_off;
    g_count++;
    if (g_count == 1) {
        g_swipe_on = false;
        if (g_w > 0)
            SetWindowPos(g_wnd, NULL, g_x, g_y, g_w, g_h,
                         SWP_NOACTIVATE | SWP_NOZORDER);
        ShowWindow(g_wnd, SW_SHOWNOACTIVATE);
        toast_timer_sync(g_wnd);
        InvalidateRect(g_wnd, NULL, FALSE);
        UpdateWindow(g_wnd);
    }
}

void win_toast_show_path(const WCHAR *lead, const WCHAR *path)
{
    if (!lead || !path || !path[0]) return;
    WCHAR text[WIN_TOAST_TEXT_MAX];
    size_t off = wcslen(lead);
    if (off > (size_t)WIN_TOAST_TEXT_MAX - 2)
        off = (size_t)WIN_TOAST_TEXT_MAX - 2;
    wmemcpy(text, lead, off);
    size_t room = (size_t)WIN_TOAST_TEXT_MAX - 1 - off;
    size_t len = wcslen(path);
    if (len > room) len = room;
    wmemcpy(text + off, path, len);
    text[off + len] = 0;
    toast_push(text, (int)off);
}

void win_toast_show(const WCHAR *text)
{
    toast_push(text, 0);
}

void win_toast_notify_app_active(bool active)
{
    if (active == g_active) return;
    g_active = active;
    if (!active) g_swipe_on = false;
    if (g_wnd) toast_timer_sync(g_wnd);
}

void win_toast_apply_theme(void)
{
    if (g_wnd && IsWindowVisible(g_wnd))
        InvalidateRect(g_wnd, NULL, TRUE);
}
