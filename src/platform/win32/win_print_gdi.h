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
#include "platform/win32/d2d_com/win_d2d_print.h"   /* BrdPrintColors */

/*
 * win_print_gdi.h — Win7 print backend on GDI: the job loop shared by
 * the CLI direct print and the print window's worker, and the session
 * entry points the dispatcher (win_print.c) routes to. Each
 * win_print_gdi_* function has the contract of the public win_print_*
 * function in win_print.h.
 */

bool win_print_gdi_show(HWND owner, BrdDoc *doc, const WCHAR *doc_name,
                        const BrdPrintColors *colors, float font_px,
                        const BrdPrintStyle *style,
                        void (*style_changed)(void *ud, const BrdPrintStyle *s),
                        void *ud);
void win_print_gdi_session_abort(void);
bool win_print_gdi_direct(BrdDoc *doc, const WCHAR *doc_name,
                          const BrdPrintColors *colors, float font_px,
                          const BrdPrintStyle *style, const WCHAR *printer,
                          const WCHAR *out_path,
                          const BrdPrintPageRange *range);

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

#ifdef __cplusplus
}
#endif

#endif
