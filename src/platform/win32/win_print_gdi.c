#include "win_print_gdi.h"
#include "win_gdi_canvas.h"
#include "win_gdi_page.h"
#include "win_file_io.h"
#include "win_log.h"
#include "win_toast.h"
#include "win_vmem.h"
#include <math.h>
#include <stdlib.h>
#include <wchar.h>

/* ── page setup and layout ─────────────────────────────────────────── */

/* The font size in points times ten: 96 DIP are an inch. */
static int pt_x10(float font_px)
{
    return font_px > 0.0f ? (int)floorf(font_px * 7.5f + 0.5f) : 0;
}

static uint32_t tab_size_of(const BrdDoc *doc)
{
    return doc->tab_size > 0 ? (uint32_t)doc->tab_size : 4u;
}

/* The font cell is measured on hdc itself: only the DC the pages are
 * printed on has the metrics they are printed with. */
static bool setup_from_hdc(HDC hdc, float font_px, uint32_t tab_size,
                           WinGdiPageSetup *setup)
{
    WinGdiPageGeom geom;
    WinGdiCanvas *canvas = win_gdi_canvas_create(hdc, NULL);
    bool ok = canvas && win_gdi_canvas_set_font(canvas, pt_x10(font_px), NULL);
    if (ok)
        ok = win_gdi_geom_from_hdc(hdc, &geom)
             && win_gdi_page_setup(&geom, win_gdi_canvas_cell(canvas),
                                   tab_size, setup);
    win_gdi_canvas_destroy(canvas);
    return ok;
}

typedef struct {
    LARGE_INTEGER t0, freq;
    bool toast_shown;
    uint64_t last_logged;
} LayoutHook;

static void layout_progress(void *ud, uint64_t rows)
{
    LayoutHook *h = (LayoutHook *)ud;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const double ms = h->freq.QuadPart
        ? (double)(now.QuadPart - h->t0.QuadPart) * 1000.0
          / (double)h->freq.QuadPart
        : 0.0;
    if (!h->toast_shown && ms > 300.0) {
        win_toast_show(L"Print: preparing the layout...");
        win_log(WIN_LOG_INFO, "print: layout slower than 300 ms (%.0f ms)",
                ms);
        h->toast_shown = true;
    }
    if (rows - h->last_logged >= 200000ull) {
        h->last_logged = rows;
        win_log(WIN_LOG_INFO, "print: layout at %llu rows",
                (unsigned long long)rows);
    }
}

static BrdPrintLayout *layout_open(BrdDoc *doc,
                                   const WinGdiPageSetup *setup)
{
    LayoutHook hook;
    QueryPerformanceCounter(&hook.t0);
    QueryPerformanceFrequency(&hook.freq);
    hook.toast_shown = false;
    hook.last_logged = 0;
    const BrdPrintHooks hooks = { &hook, layout_progress, NULL };
    return brd_print_layout_create(doc, &setup->grid, &hooks,
                                   win_vmem_ops());
}

/* ── painting and document calls of a job ──────────────────────────── */

typedef struct {
    WinGdiCanvas *canvas;
    WinGdiPagePainter *painter;
    BrdPrintLayout *layout;
    const WinGdiPageSetup *setup;
    const BrdPrintStyle *style;
    const BrdPrintColors *colors;
} GdiPainter;

static bool paint_page(void *ud, uint64_t page)
{
    GdiPainter *gp = (GdiPainter *)ud;
    BrdPrintSpanStyle *spans = NULL;
    uint32_t span_count = 0;
    if (brd_print_page_spans(gp->layout, page, &spans, &span_count)
        == BRD_PRINT_SPANS_ERROR) {
        win_log(WIN_LOG_ERROR, "print: gdi: spans page %llu",
                (unsigned long long)page);
        spans = NULL;
        span_count = 0;
    }
    win_gdi_canvas_begin_page(gp->canvas);
    const bool ok = win_gdi_page_paint(gp->painter, gp->canvas, gp->layout,
                                       page, gp->setup, gp->style,
                                       gp->colors, spans, span_count);
    free(spans);
    if (!ok)
        win_log(WIN_LOG_ERROR, "print: gdi: paint page %llu failed",
                (unsigned long long)page);
    return ok;
}

static bool op_start_doc(void *ud, const WCHAR *doc_name, const WCHAR *output)
{
    DOCINFOW di;
    memset(&di, 0, sizeof di);
    di.cbSize = sizeof di;
    di.lpszDocName = doc_name;
    di.lpszOutput = output && output[0] ? output : NULL;
    if (StartDocW((HDC)ud, &di) > 0)
        return true;
    win_log(WIN_LOG_ERROR, "print: gdi: StartDoc failed (err %lu)",
            (unsigned long)GetLastError());
    return false;
}

static bool op_start_page(void *ud)
{
    if (StartPage((HDC)ud) > 0)
        return true;
    win_log(WIN_LOG_ERROR, "print: gdi: StartPage failed (err %lu)",
            (unsigned long)GetLastError());
    return false;
}

static bool op_end_page(void *ud)
{
    if (EndPage((HDC)ud) > 0)
        return true;
    win_log(WIN_LOG_ERROR, "print: gdi: EndPage failed (err %lu)",
            (unsigned long)GetLastError());
    return false;
}

static bool op_end_doc(void *ud)
{
    if (EndDoc((HDC)ud) > 0)
        return true;
    win_log(WIN_LOG_ERROR, "print: gdi: EndDoc failed (err %lu)",
            (unsigned long)GetLastError());
    return false;
}

static void op_abort_doc(void *ud)
{
    if (AbortDoc((HDC)ud) <= 0)
        win_log(WIN_LOG_WARN, "print: gdi: AbortDoc failed (err %lu)",
                (unsigned long)GetLastError());
}

/* ── direct ────────────────────────────────────────────────────────── */

/* The DC of an installed printer with its default DEVMODE; NULL when
 * the printer cannot be opened or has no driver. */
static HDC printer_dc(const WCHAR *printer)
{
    HANDLE hprinter = NULL;
    if (!OpenPrinterW((LPWSTR)printer, &hprinter, NULL)) {
        win_log(WIN_LOG_ERROR, "print: gdi: OpenPrinter %ls failed (err %lu)",
                printer, (unsigned long)GetLastError());
        return NULL;
    }
    HDC hdc = NULL;
    const LONG size = DocumentPropertiesW(NULL, hprinter, (LPWSTR)printer,
                                          NULL, NULL, 0);
    DEVMODEW *dm = size > 0 ? (DEVMODEW *)malloc((size_t)size) : NULL;
    if (dm && DocumentPropertiesW(NULL, hprinter, (LPWSTR)printer, dm, NULL,
                                  DM_OUT_BUFFER) > 0)
        hdc = CreateDCW(L"WINSPOOL", printer, NULL, dm);
    if (!hdc)
        win_log(WIN_LOG_ERROR, "print: gdi: no dc for %ls (err %lu)", printer,
                (unsigned long)GetLastError());
    free(dm);
    ClosePrinter(hprinter);
    return hdc;
}

/* "Bred4 - " and the file name part of the title. */
static WCHAR *job_name_new(const WCHAR *doc_name)
{
    const WCHAR *last = doc_name ? doc_name : L"";
    for (const WCHAR *p = doc_name; p && *p; p++)
        if (*p == L'\\' || *p == L'/')
            last = p + 1;
    WCHAR *name = (WCHAR *)malloc((wcslen(last) + 16) * sizeof(WCHAR));
    if (name)
        swprintf(name, wcslen(last) + 16, L"Bred4 - %ls", last);
    return name;
}

static bool direct_on_dc(HDC hdc, BrdDoc *doc, const WCHAR *doc_name,
                         const BrdPrintColors *colors, float font_px,
                         const BrdPrintStyle *style, const WCHAR *out_path,
                         const BrdPrintPageRange *range)
{
    bool ok = false;
    WinGdiPageSetup setup;
    BrdPrintLayout *layout = NULL;
    WinGdiCanvas *canvas = NULL;
    WinGdiPagePainter *painter = NULL;
    WCHAR *job_name = NULL;
    uint64_t count = 0, first_page = 1, last_page = 0;
    WinPrintJobResult result = WIN_PRINT_JOB_FAILED;

    if (!setup_from_hdc(hdc, font_px, tab_size_of(doc), &setup)) {
        win_log(WIN_LOG_ERROR, "print: gdi: page setup failed");
        goto done;
    }
    layout = layout_open(doc, &setup);
    if (!layout) {
        win_toast_show(L"Print layout failed.");
        goto done;
    }
    count = brd_print_page_count(layout);
    if (count == 0) {
        win_toast_show(L"Nothing to print.");
        goto done;
    }
    last_page = count;
    if (!brd_print_resolve_range(count, range, &first_page, &last_page)) {
        win_toast_show(L"Nothing to print for the page range.");
        win_log(WIN_LOG_WARN, "print: page range %u-%u empty (%llu pages)",
                range ? range->first : 0u, range ? range->last : 0u,
                (unsigned long long)count);
        goto done;
    }

    canvas = win_gdi_canvas_create(hdc, NULL);
    painter = win_gdi_page_painter_create();
    job_name = job_name_new(doc_name);
    if (!canvas || !painter || !job_name
        || !win_gdi_canvas_set_font(canvas, pt_x10(font_px), NULL)) {
        win_log(WIN_LOG_ERROR, "print: gdi: job resources failed");
        goto done;
    }
    {
        GdiPainter gp = { canvas, painter, layout, &setup, style, colors };
        const WinPrintJobOps ops = { op_start_doc, op_start_page,
                                     op_end_page, op_end_doc, op_abort_doc };
        const WinPrintJob job = { &ops, hdc, paint_page, &gp, NULL };
        result = win_print_job_run(&job, job_name, out_path, first_page,
                                   last_page);
        if (result != WIN_PRINT_JOB_DONE)
            win_toast_show(L"Printing failed (see bred4_dbg.log).");
    }
    ok = result == WIN_PRINT_JOB_DONE;
    if (ok && out_path && out_path[0]) {
        const WinFileStat st = win_file_stat(out_path);
        if (!st.exists || st.size == 0) {
            win_log(WIN_LOG_ERROR, "print: gdi: %ls was not written",
                    out_path);
            win_toast_show(L"Printing failed (see bred4_dbg.log).");
            ok = false;
        }
    }

done:
    free(job_name);
    win_gdi_page_painter_destroy(painter);
    win_gdi_canvas_destroy(canvas);
    brd_print_layout_destroy(layout);
    return ok;
}

bool win_print_gdi_direct(BrdDoc *doc, const WCHAR *doc_name,
                          const BrdPrintColors *colors, float font_px,
                          const BrdPrintStyle *style, const WCHAR *printer,
                          const WCHAR *out_path,
                          const BrdPrintPageRange *range)
{
    if (!doc || !colors || !style || !printer || !printer[0]) return false;

    HDC hdc = printer_dc(printer);
    bool ok = false;
    if (hdc) {
        ok = direct_on_dc(hdc, doc, doc_name, colors, font_px, style,
                          out_path, range);
        DeleteDC(hdc);
    } else {
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
    }
    win_log(WIN_LOG_INFO, "print: gdi direct %ls -> %ls ok=%d", printer,
            out_path && out_path[0] ? out_path : L"(printer)", ok ? 1 : 0);
    return ok;
}

bool win_print_gdi_show(HWND owner, BrdDoc *doc, const WCHAR *doc_name,
                        const BrdPrintColors *colors, float font_px,
                        const BrdPrintStyle *style,
                        void (*style_changed)(void *ud, const BrdPrintStyle *s),
                        void *ud)
{
    (void)doc;
    (void)doc_name;
    (void)colors;
    (void)font_px;
    (void)style;
    (void)style_changed;
    (void)ud;
    (void)owner;
    win_log(WIN_LOG_INFO, "print: gdi: the print window is not built yet");
    return false;
}

void win_print_gdi_session_abort(void)
{
}
