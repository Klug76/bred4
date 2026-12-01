#ifndef WIN_PRINT_H
#define WIN_PRINT_H

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif
#include "core/brd_doc.h"
#include "platform/win32/d2d_com/win_d2d_print.h"
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * win_print.h — WinRT print UI frontend (system flyout), pure C ABI.
 *
 * The only C++ TU owning WinRT headers is win_print.cpp (per-TU Win10
 * defines, like win_d2d_print.cpp). Every combase entry point is
 * resolved at runtime (no api-ms-win-core-winrt-* static imports), so
 * Win7 keeps loading the exe and the print menu items just grey out.
 *
 * Threading: the frontend implements the print threading contract
 * (docs/notes/design_print_threading_2026-12-01.md): UI control plane,
 * pool callbacks read only the job context (shared_ptr copy on entry),
 * the document is snapshotted before the system UI opens.
 */

/* One-shot runtime gate: combase reachable and the PrintManager factory
 * activatable. Cached after the first attempt; false on Win7 / broken
 * WinRT (the File menu greys its print items). */
bool win_print_available(void);

/* Open the system print UI for `owner`; snapshots the document first on
 * the UI thread (the flyout lives in the system UI afterwards). No-op
 * (logged) when unavailable, busy or nothing printable; the caller
 * checks has_text for the menu, the empty-document guard happens
 * inside. doc_name is the window title (a plain file name); colors and
 * style come from the caller (current theme + [print] prefs). The
 * style_changed callback fires with the final published style on every
 * teardown door (task completion, owner close, timeout + mismatch) so
 * toggled options persist. */
void win_print_show(HWND owner, BrdDoc *doc, const WCHAR *doc_name,
                    const BrdPrintColors *colors, float font_px,
                    const BrdPrintStyle *style,
                    void (*style_changed)(void *ud, const BrdPrintStyle *s),
                    void *ud);

#ifdef __cplusplus
}
#endif

#endif
