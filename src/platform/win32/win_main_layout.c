#include "win_main_internal.h"
#include "win_main_split.h"

/* Main-window layout: panes, toolbar/status metrics and toast strip. */

/* ── layout ─────────────────────────────────────────────────────────── */

void win_main_toast_relayout(void);

void win_main_layout(void)
{
    if (!g_main || !g_toolbar || !g_status) return;
    RECT rc = { 0 };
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

    int body = h - th - sh;
    if (body < 0) body = 0;
    if (!g_split_on) {
        MoveWindow(g_panes[0], 0, th, w, body, TRUE);
        win_find_layout(g_main);
        return;
    }

    WinSplitLayout sl;
    if (win_main_split_rects(w, h, th, sh, &sl)) {
        for (int i = 0; i < 2; i++) {
            if (!g_panes[i]) continue;
            MoveWindow(g_panes[i], sl.panes[i].left, sl.panes[i].top,
                       sl.panes[i].right - sl.panes[i].left,
                       sl.panes[i].bottom - sl.panes[i].top, TRUE);
        }
    }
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

