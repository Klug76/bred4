#pragma once
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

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

/* WM_APP_PRINT_DONE/PROGRESS generation check: a message posted by an
 * orphaned worker must not drive a new session that reuses the HWND. */
bool win_print_gdi_msg_matches(uint32_t session_gen, LPARAM msg_gen);

/* Orphaned GDI workers: after a handoff the session may be gone, but the
 * thread still uses the pool and the log. The UI tracks their duplicated
 * handles so shutdown can wait for them (bounded). */
enum { WIN_PRINT_GDI_ORPHAN_MAX = 8 };

/* Duplicates `thread` into a free slot; false when the list is full. */
bool win_print_gdi_orphan_track(HANDLE thread);
/* Closes handles of threads that have already exited. */
void win_print_gdi_orphan_prune(void);
/* Live (not yet exited) tracked threads; prunes first. */
size_t win_print_gdi_orphan_count(void);
/* Waits up to ms for every tracked thread and closes all handles.
 * Returns the number of threads still running after the timeout. */
size_t win_print_gdi_orphan_wait_all(DWORD ms);
