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

bool win_print_gdi_msg_matches(uint32_t session_gen, LPARAM msg_gen)
{
    return msg_gen != 0 && (uint32_t)msg_gen == session_gen;
}

static HANDLE g_orphans[WIN_PRINT_GDI_ORPHAN_MAX];
static size_t g_orphan_count;

void win_print_gdi_orphan_prune(void)
{
    size_t out = 0;
    for (size_t i = 0; i < g_orphan_count; i++) {
        HANDLE h = g_orphans[i];
        if (h && WaitForSingleObject(h, 0) == WAIT_OBJECT_0) {
            CloseHandle(h);
            continue;
        }
        g_orphans[out++] = h;
    }
    g_orphan_count = out;
}

bool win_print_gdi_orphan_track(HANDLE thread)
{
    if (!thread) return false;
    win_print_gdi_orphan_prune();
    if (g_orphan_count >= WIN_PRINT_GDI_ORPHAN_MAX) return false;
    HANDLE dup = NULL;
    if (!DuplicateHandle(GetCurrentProcess(), thread, GetCurrentProcess(),
                         &dup, SYNCHRONIZE, FALSE, 0))
        return false;
    g_orphans[g_orphan_count++] = dup;
    return true;
}

size_t win_print_gdi_orphan_count(void)
{
    win_print_gdi_orphan_prune();
    return g_orphan_count;
}

size_t win_print_gdi_orphan_wait_all(DWORD ms)
{
    const ULONGLONG deadline = GetTickCount64() + ms;
    size_t alive = 0;
    for (size_t i = 0; i < g_orphan_count; i++) {
        HANDLE h = g_orphans[i];
        if (!h) continue;
        ULONGLONG now = GetTickCount64();
        DWORD left = now >= deadline ? 0 : (DWORD)(deadline - now);
        if (WaitForSingleObject(h, left) != WAIT_OBJECT_0) alive++;
        CloseHandle(h);
    }
    g_orphan_count = 0;
    return alive;
}
