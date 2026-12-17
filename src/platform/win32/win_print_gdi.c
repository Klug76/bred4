#include "win_print_gdi.h"
#include "win_file_io.h"
#include "win_log.h"
#include "win_toast.h"
#include "win_vmem.h"
#include <math.h>
#include <stdlib.h>
#include <wchar.h>

/* ── pieces both print paths share ─────────────────────────────────── */

int win_print_gdi_pt_x10(float font_px)
{
    return font_px > 0.0f ? (int)floorf(font_px * 7.5f + 0.5f) : 0;
}

uint32_t win_print_gdi_tab_size(const BrdDoc *doc)
{
    return doc && doc->tab_size > 0 ? (uint32_t)doc->tab_size : 4u;
}

bool win_print_gdi_setup_from_hdc(HDC hdc, float font_px, uint32_t tab_size,
                                  WinGdiMargins margins,
                                  WinGdiPageSetup *setup)
{
    if (!hdc || !setup || font_px <= 0.0f) return false;
    WinGdiPageGeom geom;
    WCHAR face[LF_FACESIZE];
    face[0] = 0;
    WinGdiCanvas *canvas = win_gdi_canvas_create(hdc, NULL);
    const bool ok = canvas
        && win_gdi_canvas_set_font(canvas, win_print_gdi_pt_x10(font_px),
                                   face)
        && win_gdi_geom_from_hdc(hdc, &geom)
        && win_gdi_page_setup(&geom, win_gdi_canvas_cell(canvas), tab_size,
                              margins, setup);
    win_gdi_canvas_destroy(canvas);
    if (ok) win_log(WIN_LOG_INFO, "print: gdi: font %ls", face);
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

static BrdPrintHooks layout_hooks(LayoutHook *hook)
{
    QueryPerformanceCounter(&hook->t0);
    QueryPerformanceFrequency(&hook->freq);
    hook->toast_shown = false;
    hook->last_logged = 0;
    const BrdPrintHooks hooks = { hook, layout_progress, NULL };
    return hooks;
}

/* The layout of the document for the setup, with progress reporting. */
BrdPrintLayout *win_print_gdi_layout_open(BrdDoc *doc,
                                          const WinGdiPageSetup *setup)
{
    LayoutHook hook;
    const BrdPrintHooks hooks = layout_hooks(&hook);
    return brd_print_layout_create(doc, &setup->grid, &hooks,
                                   win_vmem_ops());
}

BrdPrintLayout *win_print_gdi_layout_measure(BrdPrintSnapshot *snapshot,
                                             const WinGdiPageSetup *setup)
{
    if (!snapshot || !setup) return NULL;
    LayoutHook hook;
    const BrdPrintHooks hooks = layout_hooks(&hook);
    return brd_print_layout_measure(snapshot, &setup->grid, &hooks);
}

bool win_print_gdi_paint_page(WinGdiCanvas *canvas, WinGdiPagePainter *painter,
                              BrdPrintLayout *layout, uint64_t page,
                              const WinGdiPageSetup *setup,
                              const BrdPrintStyle *style,
                              const BrdPrintColors *colors)
{
    BrdPrintSpanStyle *spans = NULL;
    uint32_t span_count = 0;
    if (brd_print_page_spans(layout, page, &spans, &span_count)
        == BRD_PRINT_SPANS_ERROR) {
        win_log(WIN_LOG_ERROR, "print: gdi: spans page %llu failed",
                (unsigned long long)page);
        spans = NULL;
        span_count = 0;
    }
    win_gdi_canvas_begin_page(canvas);
    const bool ok = win_gdi_page_paint(painter, canvas, layout, page, setup,
                                       style, colors, spans, span_count);
    free(spans);
    if (!ok)
        win_log(WIN_LOG_ERROR, "print: gdi: paint page %llu failed",
                (unsigned long long)page);
    return ok;
}

bool win_print_gdi_paint_thunk(void *ud, uint64_t page)
{
    const WinPrintGdiPaint *x = (const WinPrintGdiPaint *)ud;
    return win_print_gdi_paint_page(x->canvas, x->painter, x->layout, page,
                                    x->setup, x->style, x->colors);
}

/* "Bred4 - " and the file name part of the title. */
WCHAR *win_print_gdi_job_name_new(const WCHAR *doc_name)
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

/* ── direct ────────────────────────────────────────────────────────── */

/* The DC of an installed printer with its default DEVMODE; NULL when
 * the printer cannot be opened or has no driver. */
HDC win_print_gdi_printer_dc(const WCHAR *printer)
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

typedef struct {
    WinPrintGdiPaint base;
    uint64_t painted;
} DirectPaint;

static bool direct_paint_thunk(void *ud, uint64_t page)
{
    DirectPaint *d = (DirectPaint *)ud;
    if (!win_print_gdi_paint_page(d->base.canvas, d->base.painter,
                                  d->base.layout, page, d->base.setup,
                                  d->base.style, d->base.colors))
        return false;
    d->painted++;
    return true;
}

static bool direct_on_dc(HDC hdc, BrdDoc *doc, const WCHAR *doc_name,
                         const WinPrintParams *params, const WCHAR *out_path,
                         const BrdPrintPageRange *range)
{
    bool ok = false;
    WinGdiPageSetup setup;
    BrdPrintLayout *layout = NULL;
    WinGdiCanvas *canvas = NULL;
    WinGdiPagePainter *painter = NULL;
    WCHAR *job_name = NULL;
    WCHAR face[LF_FACESIZE];
    face[0] = 0;
    WinPrintJobResult result = WIN_PRINT_JOB_FAILED;
    const WinGdiMargins margins = { params->margins.x_mm,
                                    params->margins.y_mm };

    if (!win_print_gdi_setup_from_hdc(hdc, params->font_px,
                                      win_print_gdi_tab_size(doc), margins,
                                      &setup)) {
        win_log(WIN_LOG_ERROR, "print: gdi: page setup failed");
        goto done;
    }
    win_gdi_page_log_setup(&setup, margins);
    layout = win_print_gdi_layout_open(doc, &setup);
    if (!layout) {
        win_toast_show(L"Print layout failed.");
        goto done;
    }
    const uint64_t count = brd_print_page_count(layout);
    if (count == 0) {
        win_toast_show(L"Nothing to print.");
        goto done;
    }
    uint64_t first_page = 1, last_page = count;
    if (!brd_print_resolve_range(count, range, &first_page, &last_page)) {
        win_toast_show(L"Nothing to print for the page range.");
        win_log(WIN_LOG_WARN, "print: page range %u-%u empty (%llu pages)",
                range ? range->first : 0u, range ? range->last : 0u,
                (unsigned long long)count);
        goto done;
    }

    canvas = win_gdi_canvas_create(hdc, NULL);
    painter = win_gdi_page_painter_create();
    job_name = win_print_gdi_job_name_new(doc_name);
    if (!canvas || !painter || !job_name
        || !win_gdi_canvas_set_font(canvas,
                                    win_print_gdi_pt_x10(params->font_px),
                                    face)) {
        win_log(WIN_LOG_ERROR, "print: gdi: job resources failed");
        goto done;
    }
    {
        DirectPaint paint = { { canvas, painter, layout, &setup,
                                &params->style, &params->colors }, 0 };
        WinPrintJobOps ops;
        win_print_gdi_dc_ops(&ops);
        WinPrintJob job = { &ops, hdc, direct_paint_thunk,
                            &paint, NULL };
        result = win_print_job_run(&job, job_name, out_path, first_page,
                                   last_page);
        win_log(WIN_LOG_INFO,
                "print: gdi: job pages %llu-%llu printed=%llu result=%ls "
                "boxes=%u font=%ls",
                (unsigned long long)first_page,
                (unsigned long long)last_page,
                (unsigned long long)paint.painted,
                win_print_gdi_job_result_name(result),
                win_gdi_canvas_emoji_boxes(canvas), face);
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
                          const WinPrintParams *params, const WCHAR *printer,
                          const WCHAR *out_path,
                          const BrdPrintPageRange *range)
{
    if (!doc || !params || !printer || !printer[0]) return false;

    HDC hdc = win_print_gdi_printer_dc(printer);
    if (!hdc) {
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
        return false;
    }

    const bool has_target = out_path && out_path[0];
    WCHAR tmp[MAX_PATH];
    const WCHAR *target = out_path;
    if (has_target) {
        DWORD terr = 0;
        if (!win_file_temp_reserve(out_path, tmp, &terr)) {
            win_log(WIN_LOG_ERROR, "print: gdi: no temp for %ls (err %lu)",
                    out_path, (unsigned long)terr);
            win_toast_show(L"Printing failed (see bred4_dbg.log).");
            DeleteDC(hdc);
            return false;
        }
        target = tmp;
    }
    bool ok = direct_on_dc(hdc, doc, doc_name, params, target, range);
    DeleteDC(hdc);
    if (has_target) {
        if (ok) {
            DWORD cerr = 0;
            if (!win_file_temp_commit(tmp, out_path, &cerr)) {
                win_log(WIN_LOG_ERROR,
                        "print: gdi: commit %ls failed (err %lu)",
                        out_path, (unsigned long)cerr);
                win_toast_show(L"Printing failed (see bred4_dbg.log).");
                ok = false;
            }
        } else {
            /* the job path already reported its own failure */
            win_file_temp_discard(tmp);
        }
    }
    win_log(WIN_LOG_INFO, "print: gdi direct %ls -> %ls ok=%d", printer,
            out_path && out_path[0] ? out_path : L"(printer)", ok ? 1 : 0);
    return ok;
}
