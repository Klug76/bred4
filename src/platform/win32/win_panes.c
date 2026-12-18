#include "win_panes.h"

WinPanesResolve win_panes_resolve(HWND *panes)
{
    if (!panes) return WIN_PANES_NONE;
    if (!panes[0]) {
        if (!panes[1]) return WIN_PANES_NONE;
        panes[0] = panes[1];
        panes[1] = NULL;
        return WIN_PANES_PROMOTED;
    }
    return WIN_PANES_OK;
}
