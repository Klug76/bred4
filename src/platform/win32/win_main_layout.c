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
    SendMessageW(g_status, WM_SIZE, 0, 0);

    /* status parts: [Ln/Col][char at caret][encoding][EOL][diagnostics].
     * Edges are 96-dpi base sizes scaled up; on a narrow window the
     * weighted fallback keeps the two-codepoint cell readable. */
    static const int base[5] = { 170, 350, 500, 570, 640 };
    static const int pct[5]  = { 20, 28, 22, 15, 15 };   /* cumulative */
    int edges[5];
    for (int i = 0; i < 5; i++)
        edges[i] = MulDiv(base[i], (int)g_dpi, 96);
    if (w < edges[4]) {
        int acc = 0;
        for (int i = 0; i < 5; i++) {
            acc += pct[i];
            edges[i] = w * acc / 100;
        }
    }
    SendMessageW(g_status, SB_SETPARTS, 5, (LPARAM)edges);

    RECT rt = { 0 }, rs = { 0 };
    GetWindowRect(g_toolbar, &rt);
    GetWindowRect(g_status, &rs);
    int th = rt.bottom - rt.top;
    int sh = rs.bottom - rs.top;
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
    RECT rc = { 0 }, rt = { 0 }, rs = { 0 };
    GetClientRect(g_main, &rc);
    GetWindowRect(g_toolbar, &rt);
    GetWindowRect(g_status, &rs);
    int th = rt.bottom - rt.top;
    int sh = rs.bottom - rs.top;
    int vsb = MulDiv(GetSystemMetrics(SM_CXVSCROLL), (int)g_dpi, 96);
    int hsb = MulDiv(GetSystemMetrics(SM_CYHSCROLL), (int)g_dpi, 96);
    int w = rc.right - vsb;
    if (w < MulDiv(80, (int)g_dpi, 96)) w = rc.right;
    win_toast_layout(g_main, w, th + (rc.bottom - th - sh) - hsb);
}

