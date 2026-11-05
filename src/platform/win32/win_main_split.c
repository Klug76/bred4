#include "win_main_split.h"
#include "win_main_internal.h"
#include "win_split.h"

static bool s_drag;
static int  s_drag_offset;
static bool s_drag_moved;
static int  s_layout_permille;
static HWND s_preview;

#define SPLIT_RESIZE_TIMER    1
#define SPLIT_RESIZE_DELAY_MS 150

static void CALLBACK split_resize_timer(HWND wnd, UINT msg, UINT_PTR id,
                                        DWORD ticks)
{
    (void)wnd;
    (void)msg;
    (void)id;
    (void)ticks;
    if (!g_main) return;
    KillTimer(g_main, SPLIT_RESIZE_TIMER);
    if (s_drag) {
        win_main_layout();
        s_layout_permille = g_ui.split_permille;
    }
}

static LRESULT CALLBACK split_preview_proc(HWND wnd, UINT msg,
                                           WPARAM wp, LPARAM lp)
{
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(wnd, msg, wp, lp);
}

static void split_preview_ensure(void)
{
    if (s_preview) return;

    static bool registered;
    if (!registered) {
        WNDCLASSEXW wc = { 0 };
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = split_preview_proc;
        wc.hInstance = g_inst;
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_HIGHLIGHT + 1);
        wc.lpszClassName = L"Bred4SplitPreview";
        if (!RegisterClassExW(&wc)) return;
        registered = true;
    }

    s_preview = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"Bred4SplitPreview", L"", WS_POPUP,
        0, 0, 0, 0, g_main, NULL, g_inst, NULL);
    if (s_preview)
        SetLayeredWindowAttributes(s_preview, 0, 255, LWA_ALPHA);
}

static void split_preview_place(int top, int width)
{
    split_preview_ensure();
    if (!s_preview || !g_main) return;

    POINT pt = { 0, top };
    ClientToScreen(g_main, &pt);
    int h = MulDiv(2, (int)g_dpi, 96);
    if (h < 1) h = 1;
    SetWindowPos(s_preview, HWND_TOP, pt.x, pt.y, width, h,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    UpdateWindow(s_preview);
}

static void split_preview_hide(void)
{
    if (s_preview) ShowWindow(s_preview, SW_HIDE);
}

static int split_divider_px(void)
{
    int px = MulDiv(WIN_SPLIT_GRIP_DP, (int)g_dpi, 96);
    return px > 0 ? px : 1;
}

static int split_min_pane_px(void)
{
    int px = MulDiv(WIN_SPLIT_MIN_PANE_DP, (int)g_dpi, 96);
    return px > 0 ? px : 1;
}

bool win_main_split_rects(int client_w, int client_h, int toolbar_h,
                          int status_h, WinSplitLayout *out)
{
    if (!out || !g_split_on) return false;

    int div = split_divider_px();
    int avail = client_h - toolbar_h - status_h - div;
    if (avail < 0) avail = 0;

    int half = win_split_half(avail, g_ui.split_permille,
                              split_min_pane_px());
    out->panes[0] = (RECT){ 0, toolbar_h, client_w, toolbar_h + half };
    out->panes[1] = (RECT){ 0, toolbar_h + half + div, client_w,
                            toolbar_h + half + div + (avail - half) };
    out->divider = (RECT){ 0, toolbar_h + half, client_w,
                           toolbar_h + half + div };
    return true;
}

static bool split_client(int *out_w, int *out_h, int *out_toolbar,
                         int *out_status)
{
    if (!g_main) return false;

    RECT rc;
    if (!GetClientRect(g_main, &rc)) return false;

    int th = 0;
    if (g_toolbar) {
        RECT rt;
        if (GetWindowRect(g_toolbar, &rt)) th = rt.bottom - rt.top;
    }

    *out_w = rc.right;
    *out_h = rc.bottom;
    *out_toolbar = th;
    *out_status = win_statusbar_height(g_status);
    return true;
}

static bool split_layout_now(WinSplitLayout *out)
{
    int w, h, th, sh;
    if (!split_client(&w, &h, &th, &sh)) return false;
    return win_main_split_rects(w, h, th, sh, out);
}

bool win_main_split_hit(int y)
{
    if (!g_split_on || !g_panes[0] || !g_panes[1]) return false;

    WinSplitLayout sl;
    if (!split_layout_now(&sl)) return false;
    return y >= sl.divider.top && y < sl.divider.bottom;
}

bool win_main_split_drag_begin(int y)
{
    if (!win_main_split_hit(y)) return false;

    WinSplitLayout sl;
    if (!split_layout_now(&sl)) return false;

    s_drag_offset = y - sl.divider.top;
    s_drag = true;
    s_drag_moved = false;
    s_layout_permille = g_ui.split_permille;
    KillTimer(g_main, SPLIT_RESIZE_TIMER);
    split_preview_place(sl.divider.top, sl.divider.right - sl.divider.left);
    return true;
}

void win_main_split_drag_move(int y)
{
    if (!s_drag) return;

    int w, h, th, sh;
    if (!split_client(&w, &h, &th, &sh)) return;

    int div = split_divider_px();
    int avail = h - th - sh - div;
    if (avail <= 0) return;

    int half = y - th - s_drag_offset;
    int permille = win_split_permille_at_half(avail, half);
    if (permille == g_ui.split_permille) return;

    g_ui.split_permille = permille;
    s_drag_moved = true;
    int shown = win_split_half(avail, permille, split_min_pane_px());
    split_preview_place(th + shown, w);

    SetTimer(g_main, SPLIT_RESIZE_TIMER, SPLIT_RESIZE_DELAY_MS,
             split_resize_timer);
}

bool win_main_split_drag_end(bool relayout)
{
    if (!s_drag) return false;
    s_drag = false;
    if (g_main) KillTimer(g_main, SPLIT_RESIZE_TIMER);
    split_preview_hide();

    bool moved = s_drag_moved;
    if (relayout && moved && g_ui.split_permille != s_layout_permille) {
        win_main_layout();
        s_layout_permille = g_ui.split_permille;
    }
    return moved;
}

bool win_main_split_dragging(void)
{
    return s_drag;
}
