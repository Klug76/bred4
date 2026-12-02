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
 * the UI thread (the flyout lives in the system UI afterwards). Returns
 * false (logged) when the session did not start: unavailable, busy,
 * machine/font failure or nothing printable. doc_name is the window
 * title (a plain file name); colors and style come from the caller
 * (light palette + [print] prefs). style_changed fires with the final
 * published style on every teardown door (task completion, owner close,
 * session timeout, document replacement, pre-start content change) so
 * toggled options persist; a change after MakeDocument has started the
 * job prints the frozen snapshot and does not tear down. ud is passed
 * to it. */
bool win_print_show(HWND owner, BrdDoc *doc, const WCHAR *doc_name,
                    const BrdPrintColors *colors, float font_px,
                    const BrdPrintStyle *style,
                    void (*style_changed)(void *ud, const BrdPrintStyle *s),
                    void *ud);

/* Close the active session (UI thread) before the document it
 * snapshotted is replaced; no-op when idle. Wired to the app's session
 * replace hook so src_doc is never read after its document is freed. */
void win_print_session_abort(void);

/* Silent direct print to a named installed printer (CLI/automation;
 * probe A mechanics — no flyout, no dialogs). Same painter: light
 * palette, lex spans, footer per style (N / M with absolute N, M the
 * whole document). range (may be NULL = all pages; 1-based inclusive,
 * clamped to the document). out_path (may be NULL) captures the job
 * output into the file — Microsoft Print to PDF writes a real PDF
 * there. Returns false on failure (logged; the process-wide toast is
 * shown when available). */
bool win_print_direct(BrdDoc *doc, const WCHAR *doc_name,
                      const BrdPrintColors *colors, float font_px,
                      const BrdPrintStyle *style, const WCHAR *printer,
                      const WCHAR *out_path,
                      const BrdPrintPageRange *range);

#ifdef __cplusplus
}
#endif

#endif
