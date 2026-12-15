#ifndef WIN_PRINT_GDI_H
#define WIN_PRINT_GDI_H

#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "core/brd_doc.h"
#include "core/brd_print.h"
/* BrdPrintColors, the canvas, the page setup and painter: one set of
 * print types for both backends. */
#include "platform/win32/win_gdi_page.h"

/*
 * win_print_gdi.h — Win7 print backend on GDI: the job loop shared by
 * the CLI direct print and the print window's worker, the pieces both
 * paths share, and the session entry points the dispatcher
 * (win_print.c) routes to. Each win_print_gdi_* function has the
 * contract of the public win_print_* function in win_print.h.
 */

bool win_print_gdi_show(HWND owner, BrdDoc *doc, const WCHAR *doc_name,
                        const BrdPrintColors *colors, float font_px,
                        const BrdPrintStyle *style,
                        void (*style_changed)(void *ud, const BrdPrintStyle *s),
                        void *ud);
void win_print_gdi_session_abort(void);
void win_print_gdi_shutdown(void);
bool win_print_gdi_direct(BrdDoc *doc, const WCHAR *doc_name,
                          const BrdPrintColors *colors, float font_px,
                          const BrdPrintStyle *style, const WCHAR *printer,
                          const WCHAR *out_path,
                          const BrdPrintPageRange *range);
/* The print window's keyboard: the page keys, then Tab/Enter/Esc
 * through IsDialogMessageW. False when the window does not own the
 * focus. */
bool win_print_gdi_dialog_message(MSG *msg);

/* ── job loop ─────────────────────────────────────────────────────── */

/* The document calls of a job, on whatever prints: GDI in production
 * (StartDocW, StartPage, EndPage, EndDoc, AbortDoc), counters in tests. */
typedef struct {
    bool (*start_doc)(void *ud, const WCHAR *doc_name, const WCHAR *output);
    bool (*start_page)(void *ud);
    bool (*end_page)(void *ud);
    bool (*end_doc)(void *ud);
    void (*abort_doc)(void *ud);
} WinPrintJobOps;

typedef enum {
    WIN_PRINT_JOB_FAILED = 0,
    WIN_PRINT_JOB_CANCELED,
    WIN_PRINT_JOB_DONE,
} WinPrintJobResult;

typedef struct {
    const WinPrintJobOps *ops;
    void *ops_ud;
    bool (*paint_page)(void *ud, uint64_t page);   /* one page, after start_page */
    void *paint_ud;
    const volatile LONG *cancel;                   /* read between pages; may be NULL */
} WinPrintJob;

/* Prints pages first_page..last_page (1-based, inclusive) of the job.
 * Once start_doc has succeeded, anything but a full success — the cancel
 * flag between pages, a failed page call or paint — ends in exactly one
 * abort_doc; end_doc closes only a job whose last end_page succeeded.
 * A failure while the cancel flag is set reads as canceled: the spooler
 * fails the calls of a job its abort proc has stopped. */
WinPrintJobResult win_print_job_run(const WinPrintJob *job,
                                    const WCHAR *doc_name,
                                    const WCHAR *output,
                                    uint64_t first_page, uint64_t last_page);

/* The document calls on a printer DC: StartDocW, StartPage, EndPage,
 * EndDoc, AbortDoc, each failure logged; ops_ud is the HDC. */
void win_print_gdi_dc_ops(WinPrintJobOps *ops);
bool win_print_gdi_dc_start_doc(HDC hdc, const WCHAR *doc_name,
                                const WCHAR *output);

/* Releases the worker resources of a print session and clears the
 * fields; idempotent, NULL fields are ignored. The last holder of a
 * session may be the worker itself. */
void win_print_gdi_session_res_release(HANDLE *thread, HDC *dc);

/* The DC of an installed printer with its default DEVMODE; NULL when
 * the printer cannot be opened or has no driver. */
HDC win_print_gdi_printer_dc(const WCHAR *printer);

/* ── pieces both print paths share ─────────────────────────────────── */

/* The font size in points times ten: 96 DIP are an inch. */
int win_print_gdi_pt_x10(float font_px);

/* The document tab size, at least 1. */
uint32_t win_print_gdi_tab_size(const BrdDoc *doc);

/* The printable-area setup measured on hdc itself: only the DC the
 * pages print on has the metrics they print with. */
bool win_print_gdi_setup_from_hdc(HDC hdc, float font_px, uint32_t tab_size,
                                  WinGdiMargins margins,
                                  WinGdiPageSetup *setup);

/* The layout of the document for the setup, with progress reporting. */
BrdPrintLayout *win_print_gdi_layout_open(BrdDoc *doc,
                                          const WinGdiPageSetup *setup);

/* The layout over a shared snapshot for the setup, with progress
 * reporting; relayouts reuse the session's one clone. */
BrdPrintLayout *win_print_gdi_layout_measure(BrdPrintSnapshot *snapshot,
                                             const WinGdiPageSetup *setup);

/* Paints page (1-based): fetches the lex spans of the page, begins the
 * page and paints it through the canvas, whose cell must be the
 * setup's. */
bool win_print_gdi_paint_page(WinGdiCanvas *canvas, WinGdiPagePainter *painter,
                              BrdPrintLayout *layout, uint64_t page,
                              const WinGdiPageSetup *setup,
                              const BrdPrintStyle *style,
                              const BrdPrintColors *colors);

/* The arguments of win_print_gdi_paint_page as a job paint_page. */
typedef struct {
    WinGdiCanvas *canvas;
    WinGdiPagePainter *painter;
    BrdPrintLayout *layout;
    const WinGdiPageSetup *setup;
    const BrdPrintStyle *style;
    const BrdPrintColors *colors;
} WinPrintGdiPaint;

bool win_print_gdi_paint_thunk(void *ud, uint64_t page);

/* "Bred4 - " plus the file name part of the title; malloc'd, NULL when
 * out of memory. */
WCHAR *win_print_gdi_job_name_new(const WCHAR *doc_name);

#ifdef __cplusplus
}
#endif

#endif
