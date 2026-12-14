#include "win_print_gdi_handoff.h"

WinPrintGdiHandoffResult win_print_gdi_handoff_ui(WinPrintGdiHandoff *h,
                                                  WinPrintGdiReleaseFn release,
                                                  void *ud)
{
    if (!h) return WIN_PRINT_GDI_HANDOFF_NONE;
    if (release) release(ud);
    if (InterlockedCompareExchange(&h->state, 1, 0) == 2)
        return WIN_PRINT_GDI_HANDOFF_UI_FREE;
    return WIN_PRINT_GDI_HANDOFF_WORKER_FREE;
}

WinPrintGdiHandoffResult win_print_gdi_handoff_worker(WinPrintGdiHandoff *h)
{
    if (!h) return WIN_PRINT_GDI_HANDOFF_NONE;
    if (InterlockedExchange(&h->state, 2) == 1)
        return WIN_PRINT_GDI_HANDOFF_WORKER_FREE;
    return WIN_PRINT_GDI_HANDOFF_NONE;
}

void win_print_gdi_handoff_reset(WinPrintGdiHandoff *h)
{
    if (h) InterlockedExchange(&h->state, 0);
}
