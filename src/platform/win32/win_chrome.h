#pragma once
#include <windows.h>
#include <stdbool.h>

/*
 * win_chrome.h — UI-chrome colors shared by custom-painted C code
 * (find widget, toast) and by the darkmodelib shim.
 *
 * Pure C, no darkmodelib: test targets link this module with the hook
 * unset and stay on light system colors. The d2d editor palette lives
 * in render/win_theme.h and is applied separately.
 */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    COLORREF background;    /* frame background behind panes */
    COLORREF ctrl;          /* edit/list backgrounds */
    COLORREF dlg;           /* dialog background */
    COLORREF text;
    COLORREF dim;           /* secondary text */
    COLORREF disabled;
    COLORREF edge;
    COLORREF hot;           /* hover fill */
    COLORREF hot_edge;
    COLORREF highlight;     /* selected-item fill */
    COLORREF error;
} WinChromeColors;

bool win_chrome_is_dark(void);
const WinChromeColors *win_chrome_colors(void);
HBRUSH win_chrome_ctrl_brush(void);
HBRUSH win_chrome_dlg_brush(void);
HBRUSH win_chrome_hot_brush(void);
HBRUSH win_chrome_edge_brush(void);

/* Recomputes the palette and brushes for the given chrome theme. */
void win_chrome_set(bool dark);

/* Lets the app hook custom windows (dialogs, popups) to darkmodelib. */
typedef void (*WinChromeThemeWindowFn)(HWND wnd);
void win_chrome_set_theme_hook(WinChromeThemeWindowFn fn);
void win_chrome_theme_window(HWND wnd);

#ifdef __cplusplus
} /* extern "C" */
#endif
