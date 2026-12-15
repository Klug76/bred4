#ifndef WIN_PRINT_H
#define WIN_PRINT_H

#include <windows.h>
#include <stdint.h>

/* User margins in millimetres: left/right and top/bottom, 0..50. They
 * inset the text area inside the printable area; the printer's hardware
 * margin is added on top, never subtracted. */
typedef struct {
    int32_t x_mm, y_mm;
} WinPrintMargins;

#define WIN_PRINT_MARGIN_MAX_MM 50
#define WIN_PRINT_MARGIN_X_DEFAULT 20
#define WIN_PRINT_MARGIN_Y_DEFAULT 15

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

typedef struct {
    BrdPrintColors  colors;
    BrdPrintStyle   style;
    float           font_px;
    WinPrintMargins margins;
} WinPrintParams;

/* margins == NULL: only the style changed (the WinRT teardown always
 * passes NULL); the pointers are valid for the call only. */
typedef void (*WinPrintChangedFn)(void *ud, const BrdPrintStyle *style,
                                  const WinPrintMargins *margins);

/*
 * win_print.h — print entry points, pure C ABI.
 *
 * win_print.c routes the public names to one backend per process: the
 * WinRT flyout (win_print.cpp, Win10+) or the Win7 GDI backend
 * (win_print_gdi.h).
 */

/* Whether the chosen backend can print: the GDI backend always, the
 * WinRT flyout through its one-shot runtime gate (combase reachable,
 * the PrintManager factory activatable; cached after the first
 * attempt). False on Win7 with the WinRT override — the File menu
 * greys its print items then. */
bool win_print_available(void);

/* Open the system print UI for `owner`; snapshots the document first on
 * the UI thread (the flyout lives in the system UI afterwards). Returns
 * false (logged) when the session did not start: unavailable, busy,
 * machine/font failure or nothing printable. doc_name is the window
 * title (a plain file name); colors, style and margins come from the
 * caller (light palette + [print] prefs). changed fires with the final
 * published style on every teardown door (task completion, owner close,
 * session timeout, document replacement, pre-start content change) so
 * toggled options persist; margins are non-NULL only when the GDI window
 * changed them. A change after MakeDocument has started the job prints
 * the frozen snapshot and does not tear down. ud is passed to it. */
bool win_print_show(HWND owner, BrdDoc *doc, const WCHAR *doc_name,
                    const WinPrintParams *params, WinPrintChangedFn changed,
                    void *ud);

/* Close the active session (UI thread) before the document it
 * snapshotted is replaced; no-op when idle. Wired to the app's session
 * replace hook so src_doc is never read after its document is freed. */
void win_print_session_abort(void);

/* App shutdown: stops the active session and waits (bounded, 5 s) for
 * in-flight print callbacks before the process tears COM/CRT down. */
void win_print_shutdown(void);

/* Silent direct print to a named installed printer (CLI/automation;
 * probe A mechanics — no flyout, no dialogs). Same painter: light
 * palette, lex spans, footer per style (N / M with absolute N, M the
 * whole document). range (may be NULL = all pages; 1-based inclusive,
 * clamped to the document). out_path (may be NULL) captures the job
 * output into the file — Microsoft Print to PDF writes a real PDF
 * there. Returns false on failure (logged; the process-wide toast is
 * shown when available). */
bool win_print_direct(BrdDoc *doc, const WCHAR *doc_name,
                      const WinPrintParams *params, const WCHAR *printer,
                      const WCHAR *out_path,
                      const BrdPrintPageRange *range);

/* ── backend choice ───────────────────────────────────────────────── */

typedef enum { WIN_PRINT_BACKEND_WINRT = 0, WIN_PRINT_BACKEND_GDI = 1 } WinPrintBackend;

/* The backend a BRED4_PRINT_BACKEND value forces: "gdi" or "winrt", any
 * case. False for any other value: the flyout is taken then when it is
 * available, the GDI backend otherwise. */
bool win_print_forced_backend(const WCHAR *setting, WinPrintBackend *out);

/* Tests: forget the backend chosen for the process. */
void win_print_debug_reset_backend(void);

/* Lets the print window (the GDI backend) consume Tab/Enter/Esc and the
 * page keys before the main loop translates the message; call it
 * before win_find_dialog_message. False when the window does not own
 * the focus. */
bool win_print_dialog_message(MSG *msg);

/* ── WinRT flyout backend (win_print.cpp) ────────────────────────────
 *
 * The only C++ TU owning WinRT headers (per-TU Win10 defines, like
 * win_d2d_print.cpp). Every combase entry point is resolved at runtime
 * (no api-ms-win-core-winrt-* static imports), so Win7 keeps loading
 * the exe. Each function has the contract of the public one; the
 * threading contract of the flyout is spelled out in
 * docs/notes/design_print_threading_2026-12-01.md: UI control plane,
 * pool callbacks read only the job context (shared_ptr copy on entry),
 * the document is snapshotted before the system UI opens. */

bool win_print_winrt_available(void);
bool win_print_winrt_show(HWND owner, BrdDoc *doc, const WCHAR *doc_name,
                          const WinPrintParams *params,
                          WinPrintChangedFn changed, void *ud);
void win_print_winrt_session_abort(void);
void win_print_winrt_shutdown(void);
bool win_print_winrt_direct(BrdDoc *doc, const WCHAR *doc_name,
                            const WinPrintParams *params, const WCHAR *printer,
                            const WCHAR *out_path,
                            const BrdPrintPageRange *range);

#ifdef __cplusplus
}
#endif

#endif
