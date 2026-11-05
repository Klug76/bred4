#include "win_main_internal.h"

/* Main-window layout: panes, toolbar/status metrics and toast strip. */

/* ── layout ─────────────────────────────────────────────────────────── */

void win_main_toast_relayout(void);

void win_main_layout(void)
{
    RECT rc;
    GetClientRect(g_main, &rc);
    int w = rc.right;
    int h = rc.bottom;

    SendMessageW(g_toolbar, WM_SIZE, 0, 0);
    int sh = win_statusbar_layout(g_status, w, g_dpi);

    RECT rt = { 0 };
    GetWindowRect(g_toolbar, &rt);
    int th = rt.bottom - rt.top;
    win_main_toast_relayout();
    if (!g_panes[0]) return;
    if (!g_split_on) {
        MoveWindow(g_panes[0], 0, th, w, h - th - sh, TRUE);
        win_find_layout(g_main);
        return;
    }
    /* stacked 50/50 with a thin dpi-scaled divider gap between the panes */
    int div = MulDiv(4, (int)g_dpi, 96);
    int half = (h - th - sh - div) / 2;
    MoveWindow(g_panes[0], 0, th, w, half, TRUE);
    MoveWindow(g_panes[1], 0, th + half + div, w,
               h - th - sh - half - div, TRUE);
    win_find_layout(g_main);
}

/* The toast is an owned popup, so it does not follow the main window
 * automatically; WM_MOVE re-anchors it. Scroll bars are non-client: the
 * strip stops short of the vertical bar and sits above the horizontal one
 * so it never hides them. */
void win_main_toast_relayout(void)
{
    if (!g_main || !g_toolbar || !g_status) return;
    RECT rc = { 0 }, rt = { 0 };
    GetClientRect(g_main, &rc);
    GetWindowRect(g_toolbar, &rt);
    int th = rt.bottom - rt.top;
    int sh = win_statusbar_height(g_status);
    int vsb = MulDiv(GetSystemMetrics(SM_CXVSCROLL), (int)g_dpi, 96);
    int hsb = MulDiv(GetSystemMetrics(SM_CYHSCROLL), (int)g_dpi, 96);
    int w = rc.right - vsb;
    if (w < MulDiv(80, (int)g_dpi, 96)) w = rc.right;
    win_toast_layout(g_main, w, th + (rc.bottom - th - sh) - hsb);
}

