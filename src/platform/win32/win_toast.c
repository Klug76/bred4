#define _CRT_SECURE_NO_WARNINGS
#include "win_toast.h"
#include <commctrl.h>
#include <stdlib.h>
#include <wchar.h>

#define TOAST_CLASS  L"Bred4ToastWnd"
#define TOAST_TIMER  7     /* app-unique id */
#define TOAST_QUEUE  3

static HWND   g_wnd;
static HFONT  g_font;
static int    g_h = 24;

static WCHAR  g_queue[TOAST_QUEUE][192];
static int    g_count;      /* queued entries (index 0 is on screen) */

static void paint(HWND wnd, HDC dc)
{
    RECT rc;
    GetClientRect(wnd, &rc);
    FillRect(dc, &rc, (HBRUSH)(COLOR_INFOBK + 1));
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, g_font);
    SetTextColor(dc, GetSysColor(COLOR_INFOTEXT));
    RECT pad = rc;
    pad.left += 6;
    DrawTextW(dc, g_queue[0], -1, &pad, DT_SINGLELINE | DT_VCENTER);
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
        KillTimer(wnd, TOAST_TIMER);
        if (g_count > 0) {
            memmove(g_queue, g_queue + 1,
                    (size_t)(g_count - 1) * sizeof g_queue[0]);
            g_count--;
        }
        if (g_count > 0) {
            SetTimer(wnd, TOAST_TIMER, BRED4_TOAST_MS, NULL);
            InvalidateRect(wnd, NULL, FALSE);
        } else {
            ShowWindow(wnd, SW_HIDE);
        }
        return 0;
    /* not ours to steal: focusless, click-through */
    case WM_NCHITTEST:
        return HTTRANSPARENT;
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

    g_wnd = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                            TOAST_CLASS, L"", WS_CHILD, 0, 0, 10, g_h,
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
    SetWindowPos(g_wnd, HWND_TOP, 0, y_above_status - g_h, width, g_h,
                 SWP_NOACTIVATE);
}

void win_toast_show(const WCHAR *text)
{
    if (!g_wnd || !text || !text[0]) return;
    if (g_count < TOAST_QUEUE) {
        wcsncpy(g_queue[g_count], text, 191);
        g_queue[g_count][191] = 0;
        g_count++;
    } else {
        /* replace the pending tail with the freshest one */
        wcsncpy(g_queue[TOAST_QUEUE - 1], text, 191);
        g_queue[TOAST_QUEUE - 1][191] = 0;
        return;
    }
    if (g_count == 1) {
        ShowWindow(g_wnd, SW_SHOWNOACTIVATE);
        SetTimer(g_wnd, TOAST_TIMER, BRED4_TOAST_MS, NULL);
        InvalidateRect(g_wnd, NULL, FALSE);
    }
}