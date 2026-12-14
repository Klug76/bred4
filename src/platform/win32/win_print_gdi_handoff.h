#pragma once
#include <windows.h>
#include <stdbool.h>

/*
 * Last-holder handshake for the GDI print session. The UI releases its
 * thread-affine resources (the COM apartment) before publishing the
 * handoff, so a worker that decides to free the session can never race
 * the UI's last accesses to it.
 */

typedef struct {
    volatile LONG state;   /* 0 = UI owns, 1 = UI abandoned, 2 = worker done */
} WinPrintGdiHandoff;

typedef void (*WinPrintGdiReleaseFn)(void *ud);

typedef enum {
    WIN_PRINT_GDI_HANDOFF_NONE = 0,
    WIN_PRINT_GDI_HANDOFF_UI_FREE,     /* the UI must free the session    */
    WIN_PRINT_GDI_HANDOFF_WORKER_FREE, /* the worker owns the free        */
} WinPrintGdiHandoffResult;

/* Runs release() first, then publishes the UI handoff. The worker can
 * free the session only after release() has returned. */
WinPrintGdiHandoffResult win_print_gdi_handoff_ui(WinPrintGdiHandoff *h,
                                                  WinPrintGdiReleaseFn release,
                                                  void *ud);

/* Marks the worker done and tells whether it owns the free. */
WinPrintGdiHandoffResult win_print_gdi_handoff_worker(WinPrintGdiHandoff *h);

/* Prepares the handshake for the next job of a reusable session. */
void win_print_gdi_handoff_reset(WinPrintGdiHandoff *h);
