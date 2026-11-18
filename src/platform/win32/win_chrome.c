#include "win_chrome.h"
#include "platform/win32/render/win_theme.h"
#include <string.h>

static bool s_dark;
static WinChromeColors s_colors;
static HBRUSH s_ctrl_brush;
static HBRUSH s_dlg_brush;
static HBRUSH s_hot_brush;
static HBRUSH s_edge_brush;
static WinChromeThemeWindowFn s_hook;

static COLORREF from_theme(const BrdThemeColor *c)
{
    return RGB((BYTE)(c->r * 255.0f + 0.5f),
               (BYTE)(c->g * 255.0f + 0.5f),
               (BYTE)(c->b * 255.0f + 0.5f));
}

static void set_brush(HBRUSH *brush, COLORREF color)
{
    HBRUSH next = CreateSolidBrush(color);
    if (!next) return;
    if (*brush) DeleteObject(*brush);
    *brush = next;
}

void win_chrome_set(bool dark)
{
    s_dark = dark;
    if (dark) {
        BrdTheme t;
        win_theme_init(&t, WIN_THEME_DARK);
        s_colors.background = from_theme(&t.bg);
        s_colors.ctrl = from_theme(&t.gutter);
        s_colors.dlg = from_theme(&t.bg);
        s_colors.text = from_theme(&t.text);
        s_colors.dim = from_theme(&t.dim);
        s_colors.disabled = RGB(110, 110, 110);
        s_colors.edge = RGB(63, 63, 63);
        s_colors.hot = RGB(45, 45, 48);
        s_colors.hot_edge = RGB(0, 120, 215);
        s_colors.highlight = from_theme(&t.sel);
        s_colors.error = from_theme(&t.error);
    } else {
        s_colors.background = GetSysColor(COLOR_BTNFACE);
        s_colors.ctrl = GetSysColor(COLOR_WINDOW);
        s_colors.dlg = GetSysColor(COLOR_BTNFACE);
        s_colors.text = GetSysColor(COLOR_BTNTEXT);
        s_colors.dim = GetSysColor(COLOR_GRAYTEXT);
        s_colors.disabled = GetSysColor(COLOR_GRAYTEXT);
        s_colors.edge = GetSysColor(COLOR_BTNSHADOW);
        s_colors.hot = GetSysColor(COLOR_HOTLIGHT);
        s_colors.hot_edge = GetSysColor(COLOR_HIGHLIGHT);
        s_colors.highlight = GetSysColor(COLOR_HIGHLIGHT);
        s_colors.error = GetSysColor(COLOR_BTNTEXT);
    }
    set_brush(&s_ctrl_brush, s_colors.ctrl);
    set_brush(&s_dlg_brush, s_colors.dlg);
    set_brush(&s_hot_brush, s_colors.hot);
    set_brush(&s_edge_brush, s_colors.edge);
}

bool win_chrome_is_dark(void)
{
    return s_dark;
}

const WinChromeColors *win_chrome_colors(void)
{
    return &s_colors;
}

HBRUSH win_chrome_ctrl_brush(void)
{
    return s_ctrl_brush;
}

HBRUSH win_chrome_dlg_brush(void)
{
    return s_dlg_brush;
}

HBRUSH win_chrome_hot_brush(void)
{
    return s_hot_brush;
}

HBRUSH win_chrome_edge_brush(void)
{
    return s_edge_brush;
}

void win_chrome_set_theme_hook(WinChromeThemeWindowFn fn)
{
    s_hook = fn;
}

void win_chrome_theme_window(HWND wnd)
{
    if (wnd && s_hook) s_hook(wnd);
}
