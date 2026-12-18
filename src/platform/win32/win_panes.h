#pragma once
#include <windows.h>

/* Startup policy for the two editor panes: a missing pane 0 is promoted from
 * pane 1 so the window always has an editor; both missing is fatal. */

typedef enum {
    WIN_PANES_OK = 0,
    WIN_PANES_PROMOTED,
    WIN_PANES_NONE,
} WinPanesResolve;

WinPanesResolve win_panes_resolve(HWND *panes);
