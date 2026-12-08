#include "win_print.h"
#include "win_print_gdi.h"
#include "win_log.h"
#include <wchar.h>

bool win_print_forced_backend(const WCHAR *setting, WinPrintBackend *out)
{
    if (!out)
        return false;
    if (setting && _wcsicmp(setting, L"gdi") == 0) {
        *out = WIN_PRINT_BACKEND_GDI;
        return true;
    }
    if (setting && _wcsicmp(setting, L"winrt") == 0) {
        *out = WIN_PRINT_BACKEND_WINRT;
        return true;
    }
    return false;
}

/* -1 until the first print call: the backend is chosen once per process. */
static LONG g_backend = -1;

static WinPrintBackend backend(void)
{
    LONG b = InterlockedCompareExchange(&g_backend, -1, -1);
    if (b >= 0)
        return (WinPrintBackend)b;
    WCHAR setting[16];
    const DWORD n = GetEnvironmentVariableW(L"BRED4_PRINT_BACKEND", setting,
                                            16);
    WinPrintBackend picked;
    /* a forced backend leaves the other one untouched */
    if (!win_print_forced_backend(n > 0 && n < 16 ? setting : NULL, &picked))
        picked = win_print_winrt_available() ? WIN_PRINT_BACKEND_WINRT
                                             : WIN_PRINT_BACKEND_GDI;
    b = (LONG)picked;
    if (InterlockedCompareExchange(&g_backend, b, -1) == -1)
        win_log(WIN_LOG_INFO, "print: backend %ls",
                b == (LONG)WIN_PRINT_BACKEND_GDI ? L"gdi" : L"winrt");
    return (WinPrintBackend)b;
}

void win_print_debug_reset_backend(void)
{
    InterlockedExchange(&g_backend, -1);
}

bool win_print_available(void)
{
    /* The GDI backend is compiled in and shows its own window. */
    return backend() == WIN_PRINT_BACKEND_GDI || win_print_winrt_available();
}

bool win_print_dialog_message(MSG *msg)
{
    if (backend() == WIN_PRINT_BACKEND_GDI)
        return win_print_gdi_dialog_message(msg);
    return false;
}

bool win_print_show(HWND owner, BrdDoc *doc, const WCHAR *doc_name,
                    const BrdPrintColors *colors, float font_px,
                    const BrdPrintStyle *style,
                    void (*style_changed)(void *ud, const BrdPrintStyle *s),
                    void *ud)
{
    if (backend() == WIN_PRINT_BACKEND_GDI)
        return win_print_gdi_show(owner, doc, doc_name, colors, font_px,
                                  style, style_changed, ud);
    return win_print_winrt_show(owner, doc, doc_name, colors, font_px, style,
                                style_changed, ud);
}

void win_print_session_abort(void)
{
    win_print_winrt_session_abort();
    win_print_gdi_session_abort();
}

void win_print_shutdown(void)
{
    win_print_winrt_shutdown();
    win_print_gdi_shutdown();
}

bool win_print_direct(BrdDoc *doc, const WCHAR *doc_name,
                      const BrdPrintColors *colors, float font_px,
                      const BrdPrintStyle *style, const WCHAR *printer,
                      const WCHAR *out_path,
                      const BrdPrintPageRange *range)
{
    if (backend() == WIN_PRINT_BACKEND_GDI)
        return win_print_gdi_direct(doc, doc_name, colors, font_px, style,
                                    printer, out_path, range);
    return win_print_winrt_direct(doc, doc_name, colors, font_px, style,
                                  printer, out_path, range);
}
