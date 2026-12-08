#include "win_print_gdi.h"
#include "win_chrome.h"
#include "win_log.h"
#include "win_toast.h"
#include "dlg_ids.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/*
 * win_print_gdi_window.c — the Win7 print window: a modeless dialog
 * (IDD_PRINT) with a preview of one page, the style check boxes and the
 * classic print dialog. The preview scales the printable area of the
 * default printer; the job runs on a worker thread that owns the
 * printer DC and the layout, reports through PostMessage only, and is
 * joined on the UI thread before anything it touches is freed.
 */

#define WM_APP_PRINT_PROGRESS (WM_APP + 0)
#define WM_APP_PRINT_DONE     (WM_APP + 1)

typedef struct {
    HWND dlg;
    volatile LONG cancel;      /* stops the job; closing reuses it      */
    volatile LONG job_active;
    bool closing;              /* the window dies after the job stops   */
    HANDLE job_thread;
    HDC job_hdc;               /* deleted on the UI thread after a join */
    BrdPrintLayout *layout;
    WinGdiPageSetup setup;
    WinGdiPagePainter *painter;    /* preview scratch, UI thread only   */
    BrdPrintColors colors;
    BrdColor *palette;             /* colors.syntax points here         */
    BrdPrintStyle style;
    float font_px;
    void (*style_changed)(void *ud, const BrdPrintStyle *s);
    void *ud;
    WCHAR *job_name;
    uint64_t page;
    bool ui_quiet;             /* the programmatic control updates      */
    bool in_dialog;            /* the classic print dialog is up        */
} PrintSession;

static PrintSession *g_sess;

/* ── controls ──────────────────────────────────────────────────────── */

static void update_ui(PrintSession *s)
{
    s->ui_quiet = true;
    const bool busy = s->job_active != 0;
    const uint64_t count = brd_print_page_count(s->layout);
    SetDlgItemInt(s->dlg, IDC_PRINT_PAGE,
                  s->page > 0xFFFFFFFFu ? 0xFFFFFFFFu : (UINT)s->page, FALSE);
    WCHAR label[64];
    swprintf(label, 64, L"of %llu", (unsigned long long)count);
    SetDlgItemTextW(s->dlg, IDC_PRINT_TOTAL, label);
    EnableWindow(GetDlgItem(s->dlg, IDC_PRINT_FIRST), !busy && s->page > 1);
    EnableWindow(GetDlgItem(s->dlg, IDC_PRINT_PREV), !busy && s->page > 1);
    EnableWindow(GetDlgItem(s->dlg, IDC_PRINT_NEXT), !busy && s->page < count);
    EnableWindow(GetDlgItem(s->dlg, IDC_PRINT_LAST), !busy && s->page < count);
    EnableWindow(GetDlgItem(s->dlg, IDC_PRINT_PAGE), !busy);
    EnableWindow(GetDlgItem(s->dlg, IDC_PRINT_BW), !busy);
    EnableWindow(GetDlgItem(s->dlg, IDC_PRINT_NUMS), !busy);
    /* IDOK is the Cancel button while a job runs: restore it after the
     * manual disable on "Cancelling...", never disable it here. */
    if (!busy)
        EnableWindow(GetDlgItem(s->dlg, IDOK), TRUE);
    CheckDlgButton(s->dlg, IDC_PRINT_BW,
                   s->style.monochrome ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(s->dlg, IDC_PRINT_NUMS,
                   s->style.page_numbers ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemTextW(s->dlg, IDOK, busy ? L"Cancel" : L"Print...");
    s->ui_quiet = false;
}

static void show_page(PrintSession *s, uint64_t page)
{
    if (!s || s->job_active) return;
    const uint64_t count = brd_print_page_count(s->layout);
    if (page == 0) page = 1;
    if (page > count) page = count;
    s->page = page;
    update_ui(s);
    InvalidateRect(GetDlgItem(s->dlg, IDC_PRINT_PREVIEW), NULL, FALSE);
}

static void page_from_edit(PrintSession *s)
{
    BOOL ok = FALSE;
    const UINT v = GetDlgItemInt(s->dlg, IDC_PRINT_PAGE, &ok, FALSE);
    if (ok) show_page(s, v);
}

/* ── preview ───────────────────────────────────────────────────────── */

static ATOM g_preview_atom;

static void paint_preview(PrintSession *s, HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    /* the mat around the sheet follows the chrome; the sheet is paper */
    const COLORREF mat = win_chrome_is_dark()
        ? win_chrome_colors()->background
        : RGB(110, 110, 110);
    HBRUSH bg = CreateSolidBrush(mat);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    const int margin = 24;
    const int avail_w = rc.right - rc.left - 2 * margin;
    const int avail_h = rc.bottom - rc.top - 2 * margin;
    const WinGdiPageGeom *g = &s->setup.page;
    if (avail_w > 50 && avail_h > 50 && s->layout && g->phys_w > 0
        && g->phys_h > 0) {
        const double sx = (double)avail_w / (double)g->phys_w;
        const double sy = (double)avail_h / (double)g->phys_h;
        const double scale = sx < sy ? sx : sy;
        const int pw = (int)(g->phys_w * scale);
        const int ph = (int)(g->phys_h * scale);
        const int px = rc.left + margin + (avail_w - pw) / 2;
        const int py = rc.top + margin + (avail_h - ph) / 2;
        RECT paper = { px, py, px + pw, py + ph };
        HBRUSH white = CreateSolidBrush(RGB(255, 255, 255));
        FillRect(hdc, &paper, white);
        DeleteObject(white);

        /* the printer page, shrunk into the preview rectangle */
        const int saved = SaveDC(hdc);
        SetMapMode(hdc, MM_ANISOTROPIC);
        SetWindowOrgEx(hdc, 0, 0, NULL);
        SetWindowExtEx(hdc, g->area_w, g->area_h, NULL);
        SetViewportOrgEx(hdc, px + (int)(g->off_x * scale),
                         py + (int)(g->off_y * scale), NULL);
        SetViewportExtEx(hdc, (int)(g->area_w * scale),
                         (int)(g->area_h * scale), NULL);
        IntersectClipRect(hdc, 0, 0, g->area_w, g->area_h);

        /* The worker owns the layout while a job runs: the preview may
         * paint only the sheet (setup is UI-owned), never the page. */
        if (!s->job_active) {
            WinGdiCanvasOpts opts = { g->dpi_x, g->dpi_y,
                                      s->setup.cell.cell_w,
                                      s->setup.cell.line_h };
            WinGdiCanvas *canvas = win_gdi_canvas_create(hdc, &opts);
            if (canvas
                && win_gdi_canvas_set_font(canvas,
                                           win_print_gdi_pt_x10(s->font_px),
                                           NULL))
                win_print_gdi_paint_page(canvas, s->painter, s->layout,
                                         s->page, &s->setup, &s->style,
                                         &s->colors);
            win_gdi_canvas_destroy(canvas);
        }
        RestoreDC(hdc, saved);
    }
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK preview_proc(HWND hwnd, UINT msg, WPARAM wp,
                                     LPARAM lp)
{
    switch (msg) {
    case WM_PAINT:
        if (g_sess) paint_preview(g_sess, hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void register_preview_class(void)
{
    if (g_preview_atom) return;
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = preview_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = L"Bred4PrintPreview";
    g_preview_atom = RegisterClassExW(&wc);
}

/* ── job ───────────────────────────────────────────────────────────── */

static BOOL CALLBACK job_abort_proc(HDC hdc, int code)
{
    (void)hdc;
    if (code == SP_OUTOFDISK) return FALSE;
    const PrintSession *s = g_sess;
    return s && !s->cancel ? TRUE : FALSE;
}

/* The loop's start_doc plus the spooler's way out. */
static bool job_start_doc(void *ud, const WCHAR *doc_name, const WCHAR *output)
{
    if (!SetAbortProc((HDC)ud, job_abort_proc)) {
        win_log(WIN_LOG_ERROR, "print: gdi: SetAbortProc failed (err %lu)",
                (unsigned long)GetLastError());
        return false;
    }
    return win_print_gdi_dc_start_doc((HDC)ud, doc_name, output);
}

typedef struct {
    PrintSession *s;
    HWND dlg;
    HDC hdc;
    BrdPrintLayout *layout;
    WinGdiPageSetup setup;
    uint64_t first, last;
} GdiJobArg;

/* Owns the printer DC, the layout and all GDI scratch until it has
 * posted the result; talks to the window only through PostMessage. */
static DWORD WINAPI job_thread(LPVOID param)
{
    GdiJobArg *a = (GdiJobArg *)param;
    PrintSession *s = a->s;
    DWORD_PTR result = WIN_PRINT_JOB_FAILED;
    WinGdiCanvas *canvas = win_gdi_canvas_create(a->hdc, NULL);
    WinGdiPagePainter *painter = win_gdi_page_painter_create();
    if (canvas && painter
        && win_gdi_canvas_set_font(canvas, win_print_gdi_pt_x10(s->font_px),
                                   NULL)) {
        WinPrintGdiPaint paint = { canvas, painter, a->layout,
                                   &a->setup, &s->style, &s->colors };
        WinPrintJobOps ops;
        win_print_gdi_dc_ops(&ops);
        ops.start_doc = job_start_doc;
        WinPrintJob job = { &ops, a->hdc, win_print_gdi_paint_thunk,
                            &paint, &s->cancel };
        result = win_print_job_run(&job, s->job_name, NULL, a->first,
                                   a->last);
    } else {
        win_log(WIN_LOG_ERROR, "print: gdi: job resources failed");
    }
    win_gdi_page_painter_destroy(painter);
    win_gdi_canvas_destroy(canvas);
    PostMessageW(a->dlg, WM_APP_PRINT_DONE, result, 0);
    free(a);
    return 0;
}

static void join_worker(PrintSession *s, const char *where)
{
    if (!s->job_thread) return;
    const ULONGLONG t0 = GetTickCount64();
    WaitForSingleObject(s->job_thread, INFINITE);
    const ULONGLONG ms = GetTickCount64() - t0;
    if (ms > 2000)
        win_log(WIN_LOG_WARN, "print: gdi: the worker joined in %llu ms (%s)",
                (unsigned long long)ms, where);
    CloseHandle(s->job_thread);
    s->job_thread = NULL;
    InterlockedExchange(&s->job_active, 0);
    if (s->job_hdc) {
        DeleteDC(s->job_hdc);
        s->job_hdc = NULL;
    }
}

static void job_finished(PrintSession *s, DWORD_PTR result)
{
    join_worker(s, "done");
    if (!s->closing)
        InterlockedExchange(&s->cancel, 0);   /* the session is reusable */
    update_ui(s);
    InvalidateRect(GetDlgItem(s->dlg, IDC_PRINT_PREVIEW), NULL, FALSE);
    if (s->closing) {
        DestroyWindow(s->dlg);
        return;
    }
    if ((WinPrintJobResult)result == WIN_PRINT_JOB_DONE) {
        DestroyWindow(s->dlg);              /* the job is the session's end */
        return;
    }
    if ((WinPrintJobResult)result == WIN_PRINT_JOB_FAILED)
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
}

static bool start_job(PrintSession *s, HDC hdc, BrdPrintLayout *layout,
                      const WinGdiPageSetup *setup, uint64_t first,
                      uint64_t last)
{
    GdiJobArg *a = (GdiJobArg *)malloc(sizeof *a);
    if (!a) return false;
    a->s = s;
    a->dlg = s->dlg;
    a->hdc = hdc;
    a->layout = layout;
    a->setup = *setup;
    a->first = first;
    a->last = last;
    s->job_hdc = hdc;
    InterlockedExchange(&s->cancel, 0);
    InterlockedExchange(&s->job_active, 1);
    /* suspended: the handle is stored before the worker can post */
    s->job_thread = CreateThread(NULL, 0, job_thread, a, CREATE_SUSPENDED,
                                 NULL);
    if (!s->job_thread) {
        InterlockedExchange(&s->job_active, 0);
        s->job_hdc = NULL;
        free(a);
        return false;
    }
    ResumeThread(s->job_thread);
    return true;
}

/* ── print command ─────────────────────────────────────────────────── */

/* The job over the DC the dialog returned: the same printer keeps the
 * preview layout, another geometry is laid out again. */
static void print_command(PrintSession *s)
{
    if (s->in_dialog) return;
    s->in_dialog = true;
    const uint64_t count = brd_print_page_count(s->layout);
    PRINTDLGEXW pd;
    memset(&pd, 0, sizeof pd);
    PRINTPAGERANGE range;
    range.nFromPage = 1;
    range.nToPage = (DWORD)count > 0xFFFFFFFFu ? 0xFFFFFFFFu : (DWORD)count;
    pd.lStructSize = sizeof pd;
    pd.hwndOwner = GetParent(s->dlg);              /* the main window */
    pd.Flags = PD_RETURNDC | PD_USEDEVMODECOPIESANDCOLLATE | PD_NOSELECTION
               | PD_NOCURRENTPAGE | PD_HIDEPRINTTOFILE;
    pd.nMaxPageRanges = 1;
    pd.lpPageRanges = &range;
    pd.nMinPage = 1;
    pd.nMaxPage = range.nToPage;
    pd.nCopies = 1;
    pd.nStartPage = START_PAGE_GENERAL;

    const HRESULT hr = PrintDlgExW(&pd);
    /* The print window is an owned window of the disabled owner, so it
     * stays active while PrintDlgExW runs: a close or a session abort
     * may have freed s. Liveness comes before the first touch of s; the
     * members are freed only on success (undefined on failure). */
    if (g_sess != s) {
        if (SUCCEEDED(hr)) {
            if (pd.hDevMode) GlobalFree(pd.hDevMode);
            if (pd.hDevNames) GlobalFree(pd.hDevNames);
            if (pd.hDC) DeleteDC(pd.hDC);
        }
        return;
    }
    s->in_dialog = false;
    win_log(WIN_LOG_DEBUG,
            "print: gdi: PrintDlgEx hr=0x%08lX action=%lu hdc=%d flags=0x%lx",
            (unsigned long)hr, (unsigned long)pd.dwResultAction,
            pd.hDC ? 1 : 0, (unsigned long)pd.Flags);
    if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR, "print: gdi: PrintDlgEx hr=0x%08lX",
                (unsigned long)hr);
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
        return;
    }
    const bool proceed = pd.dwResultAction == PD_RESULT_PRINT;
    if (pd.hDevMode) GlobalFree(pd.hDevMode);
    if (pd.hDevNames) GlobalFree(pd.hDevNames);
    if (!proceed || !pd.hDC) {                 /* back to the preview */
        if (pd.hDC) DeleteDC(pd.hDC);
        return;
    }
    /* a replace while the dialog was up cannot happen on this thread;
     * the flag is the belt the plan asks for */
    if (s->closing || s->cancel) {
        DeleteDC(pd.hDC);
        DestroyWindow(s->dlg);
        return;
    }

    WinGdiPageSetup job_setup;
    if (!win_print_gdi_setup_from_hdc(
            pd.hDC, s->font_px,
            win_print_gdi_tab_size(brd_print_layout_doc(s->layout)),
            &job_setup)) {
        win_log(WIN_LOG_ERROR, "print: gdi: page setup failed");
        DeleteDC(pd.hDC);
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
        return;
    }
    BrdPrintLayout *layout = s->layout;
    if (win_gdi_page_setup_changed(&job_setup, &s->setup)) {
        win_toast_show(L"Print: preparing the layout...");
        win_log(WIN_LOG_INFO, "print: gdi: relayout for the chosen printer");
        layout = win_print_gdi_layout_open(brd_print_layout_doc(s->layout),
                                           &job_setup);
        if (!layout) {
            DeleteDC(pd.hDC);
            win_toast_show(L"Print layout failed.");
            return;
        }
    }

    uint64_t first = 1, last = brd_print_page_count(layout);
    if (pd.Flags & PD_PAGENUMS) {
        const BrdPrintPageRange want = { pd.lpPageRanges[0].nFromPage,
                                         pd.lpPageRanges[0].nToPage };
        if (!brd_print_resolve_range(brd_print_page_count(layout), &want,
                                     &first, &last)) {
            win_toast_show(L"Nothing to print for the page range.");
            win_log(WIN_LOG_WARN, "print: page range %u-%u empty (%llu pages)",
                    want.first, want.last,
                    (unsigned long long)brd_print_page_count(layout));
            if (layout != s->layout) brd_print_layout_destroy(layout);
            DeleteDC(pd.hDC);
            return;
        }
    }

    if (layout != s->layout) {
        brd_print_layout_destroy(s->layout);
        s->layout = layout;
        s->setup = job_setup;
        s->page = 1;
    }
    if (!start_job(s, pd.hDC, s->layout, &s->setup, first, last)) {
        win_log(WIN_LOG_ERROR, "print: gdi: the worker did not start");
        DeleteDC(pd.hDC);
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
        update_ui(s);
        return;
    }
    update_ui(s);
}

/* ── session plumbing ──────────────────────────────────────────────── */

/* Frees everything, joining the worker first. */
static void session_teardown(PrintSession *s)
{
    if (!s) return;
    s->closing = true;
    InterlockedExchange(&s->cancel, 1);
    join_worker(s, "teardown");
    if (s->layout) brd_print_layout_destroy(s->layout);
    win_gdi_page_painter_destroy(s->painter);
    free(s->palette);
    free(s->job_name);
    free(s);
    if (g_sess == s) g_sess = NULL;
}

static INT_PTR close_request(PrintSession *s)
{
    if (s->in_dialog)
        return TRUE;   /* PrintDlgExW owns the flow; print_command re-checks */
    if (!s->job_active) {
        DestroyWindow(s->dlg);
        return TRUE;
    }
    s->closing = true;
    InterlockedExchange(&s->cancel, 1);
    EnableWindow(GetDlgItem(s->dlg, IDOK), FALSE);
    SetDlgItemTextW(s->dlg, IDC_PRINT_TOTAL, L"Cancelling...");
    return TRUE;
}

static INT_PTR CALLBACK dlg_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    PrintSession *s = (PrintSession *)GetWindowLongPtrW(dlg, DWLP_USER);
    switch (msg) {
    case WM_INITDIALOG:
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        win_chrome_theme_window(dlg);
        return FALSE;   /* the system sets the first tab stop */

    case WM_COMMAND:
        if (!s) return FALSE;
        switch (LOWORD(wp)) {
        case IDC_PRINT_FIRST:
            show_page(s, 1);
            return TRUE;
        case IDC_PRINT_LAST:
            show_page(s, brd_print_page_count(s->layout));
            return TRUE;
        case IDC_PRINT_PREV:
            show_page(s, s->page - 1);
            return TRUE;
        case IDC_PRINT_NEXT:
            show_page(s, s->page + 1);
            return TRUE;
        case IDC_PRINT_PAGE:
            if (HIWORD(wp) == EN_CHANGE && !s->ui_quiet) page_from_edit(s);
            return FALSE;
        case IDC_PRINT_BW:
        case IDC_PRINT_NUMS:
            if (!s->ui_quiet) {
                s->style.monochrome
                    = IsDlgButtonChecked(dlg, IDC_PRINT_BW) == BST_CHECKED;
                s->style.page_numbers
                    = IsDlgButtonChecked(dlg, IDC_PRINT_NUMS) == BST_CHECKED;
                if (s->style_changed)
                    s->style_changed(s->ud, &s->style);
                InvalidateRect(GetDlgItem(dlg, IDC_PRINT_PREVIEW), NULL,
                               FALSE);
            }
            return FALSE;
        case IDOK:
            win_log(WIN_LOG_DEBUG, "print: gdi: IDOK, active=%d",
                    s->job_active ? 1 : 0);
            if (s->job_active) {
                InterlockedExchange(&s->cancel, 1);
                EnableWindow(GetDlgItem(dlg, IDOK), FALSE);
                SetDlgItemTextW(s->dlg, IDC_PRINT_TOTAL, L"Cancelling...");
            } else {
                print_command(s);
            }
            return TRUE;
        case IDCANCEL:
            return close_request(s);
        }
        return FALSE;

    case WM_CLOSE:
        return close_request(s);

    case WM_APP_PRINT_PROGRESS: {
        WCHAR label[64];
        swprintf(label, 64, L"Printing page %lu of %lu", (unsigned long)wp,
                 (unsigned long)lp);
        SetDlgItemTextW(dlg, IDC_PRINT_TOTAL, label);
        return TRUE;
    }

    case WM_APP_PRINT_DONE:
        if (s) job_finished(s, wp);
        return TRUE;

    case WM_DESTROY:
        session_teardown(s);
        return FALSE;

    case WM_SETTINGCHANGE:
        win_chrome_theme_window(dlg);
        InvalidateRect(dlg, NULL, TRUE);
        return FALSE;
    }
    return FALSE;
}

/* ── entry points ──────────────────────────────────────────────────── */

/* Measures the setup on dc and logs the geometry it found. */
static bool setup_from(PrintSession *s, HDC dc, uint32_t tab, const char *how)
{
    const bool ok = win_print_gdi_setup_from_hdc(dc, s->font_px, tab,
                                                 &s->setup);
    if (ok)
        win_log(WIN_LOG_INFO,
                "print: gdi: %s: dpi %dx%d, sheet %dx%d, area %dx%d", how,
                s->setup.page.dpi_x, s->setup.page.dpi_y,
                s->setup.page.phys_w, s->setup.page.phys_h,
                s->setup.page.area_w, s->setup.page.area_h);
    return ok;
}

/* The default printer's page as the print dialog would leave it; the
 * nominal A4 page with a memory-DC cell when no printer answers. */
static bool measure_default(PrintSession *s, uint32_t tab)
{
    PRINTDLGEXW pd;
    memset(&pd, 0, sizeof pd);
    pd.lStructSize = sizeof pd;
    pd.Flags = PD_RETURNDEFAULT;
    pd.nStartPage = START_PAGE_GENERAL;
    const HRESULT hr = PrintDlgExW(&pd);
    if (SUCCEEDED(hr) && pd.hDevMode && pd.hDevNames) {
        const DEVNAMES *dn = (const DEVNAMES *)GlobalLock(pd.hDevNames);
        const DEVMODEW *dm = (const DEVMODEW *)GlobalLock(pd.hDevMode);
        HDC dc = dn && dm
            ? CreateDCW((LPCWSTR)dn + dn->wDriverOffset,
                        (LPCWSTR)dn + dn->wDeviceOffset, NULL, dm)
            : NULL;
        if (dn) GlobalUnlock(pd.hDevNames);
        if (dm) GlobalUnlock(pd.hDevMode);
        bool ok = false;
        if (dc) {
            ok = setup_from(s, dc, tab, "default printer (DEVMODE)");
            DeleteDC(dc);
        } else {
            win_log(WIN_LOG_WARN,
                    "print: gdi: CreateDC for the default printer failed "
                    "(err %lu)",
                    (unsigned long)GetLastError());
        }
        GlobalFree(pd.hDevMode);
        GlobalFree(pd.hDevNames);
        if (ok) return true;
    } else {
        win_log(WIN_LOG_WARN,
                "print: gdi: PD_RETURNDEFAULT hr=0x%08lX devmode=%d "
                "devnames=%d",
                (unsigned long)hr, pd.hDevMode ? 1 : 0,
                pd.hDevNames ? 1 : 0);
        if (pd.hDevMode) GlobalFree(pd.hDevMode);
        if (pd.hDevNames) GlobalFree(pd.hDevNames);
    }

    /* the default printer by name: the chain of the direct path */
    WCHAR name[256];
    DWORD size = (DWORD)ARRAYSIZE(name);
    if (GetDefaultPrinterW(name, &size)) {
        HDC dc = win_print_gdi_printer_dc(name);
        if (dc) {
            win_log(WIN_LOG_INFO, "print: gdi: default printer %ls", name);
            const bool ok = setup_from(s, dc, tab, "default printer (name)");
            DeleteDC(dc);
            if (ok) return true;
        }
    } else {
        win_log(WIN_LOG_WARN,
                "print: gdi: no default printer name (err %lu)",
                (unsigned long)GetLastError());
    }

    win_log(WIN_LOG_WARN, "print: gdi: the nominal page is shown");
    WinGdiPageGeom geom;
    win_gdi_geom_default(&geom);
    HDC dc = CreateCompatibleDC(NULL);
    bool ok = false;
    if (dc) {
        WinGdiCanvas *canvas = win_gdi_canvas_create(dc, NULL);
        if (canvas
            && win_gdi_canvas_set_font(canvas,
                                       win_print_gdi_pt_x10(s->font_px),
                                       NULL))
            ok = win_gdi_page_setup(&geom, win_gdi_canvas_cell(canvas), tab,
                                    &s->setup);
        win_gdi_canvas_destroy(canvas);
        DeleteDC(dc);
    }
    return ok;
}

static void free_before_window(PrintSession *s)
{
    win_gdi_page_painter_destroy(s->painter);
    if (s->layout) brd_print_layout_destroy(s->layout);
    free(s->palette);
    free(s->job_name);
    free(s);
}

bool win_print_gdi_show(HWND owner, BrdDoc *doc, const WCHAR *doc_name,
                        const BrdPrintColors *colors, float font_px,
                        const BrdPrintStyle *style,
                        void (*style_changed)(void *ud, const BrdPrintStyle *s),
                        void *ud)
{
    if (!owner || !doc || !colors || !style) return false;
    if (g_sess) {
        win_log(WIN_LOG_INFO, "print: session already active");
        SetForegroundWindow(g_sess->dlg);
        return false;
    }
    /* PrintDlgExW needs an apartment; never uninitialized, matching the
     * other COM consumers */
    const HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED
                                      | COINIT_DISABLE_OLE1DDE);
    if (co == RPC_E_CHANGED_MODE) {
        win_log(WIN_LOG_ERROR, "print: gdi: the apartment is not STA");
        return false;
    }
    if (FAILED(co)) {
        win_log(WIN_LOG_ERROR, "print: gdi: CoInitializeEx hr=0x%08lX",
                (unsigned long)co);
        return false;
    }

    PrintSession *s = (PrintSession *)calloc(1, sizeof *s);
    if (!s) return false;
    s->font_px = font_px;
    s->style = *style;
    s->style_changed = style_changed;
    s->ud = ud;
    s->colors = *colors;
    if (colors->syntax && colors->syntax_count > 0) {
        /* the palette outlives the caller's frame */
        const size_t n = colors->syntax_count;
        s->palette = (BrdColor *)malloc(n * sizeof(BrdColor));
        if (!s->palette) {
            free(s);
            return false;
        }
        memcpy(s->palette, colors->syntax, n * sizeof(BrdColor));
        s->colors.syntax = s->palette;
        s->colors.syntax_count = (uint32_t)n;
    }
    s->job_name = win_print_gdi_job_name_new(doc_name);
    s->painter = win_gdi_page_painter_create();

    if (!measure_default(s, win_print_gdi_tab_size(doc)) || !s->painter
        || !s->job_name) {
        win_log(WIN_LOG_ERROR, "print: gdi: the session did not start");
        free_before_window(s);
        return false;
    }
    s->layout = win_print_gdi_layout_open(doc, &s->setup);
    if (!s->layout) {
        win_toast_show(L"Print layout failed.");
        free_before_window(s);
        return false;
    }
    if (brd_print_page_count(s->layout) == 0) {
        win_toast_show(L"Nothing to print.");
        free_before_window(s);
        return false;
    }

    register_preview_class();
    s->page = 1;
    g_sess = s;
    s->dlg = CreateDialogParamW(GetModuleHandleW(NULL),
                                MAKEINTRESOURCEW(IDD_PRINT), owner, dlg_proc,
                                (LPARAM)s);
    if (!s->dlg) {
        win_log(WIN_LOG_ERROR, "print: gdi: no window (err %lu)",
                (unsigned long)GetLastError());
        g_sess = NULL;
        free_before_window(s);
        return false;
    }
    update_ui(s);
    ShowWindow(s->dlg, SW_SHOW);
    SetForegroundWindow(s->dlg);
    SetFocus(GetDlgItem(s->dlg, IDC_PRINT_PAGE));
    win_log(WIN_LOG_INFO,
            "print: gdi: session of %llu pages, cell %dx%d, area %dx%d",
            (unsigned long long)brd_print_page_count(s->layout),
            s->setup.cell.cell_w, s->setup.cell.line_h, s->setup.page.area_w,
            s->setup.page.area_h);
    return true;
}

void win_print_gdi_session_abort(void)
{
    PrintSession *s = g_sess;
    if (!s) return;
    if (s->job_active) {
        s->closing = true;
        InterlockedExchange(&s->cancel, 1);
        return;   /* the done message closes the window */
    }
    DestroyWindow(s->dlg);
}

bool win_print_gdi_dialog_message(MSG *msg)
{
    PrintSession *s = g_sess;
    if (!s || !s->dlg || !msg) return false;
    const HWND f = GetFocus();
    if (!f || (f != s->dlg && !IsChild(s->dlg, f))) return false;

    if (!s->job_active && msg->message == WM_KEYDOWN
        && f != GetDlgItem(s->dlg, IDC_PRINT_PAGE)) {
        switch (msg->wParam) {
        case VK_PRIOR: show_page(s, s->page - 1); return true;
        case VK_NEXT:  show_page(s, s->page + 1); return true;
        case VK_HOME:  show_page(s, 1); return true;
        case VK_END:   show_page(s, brd_print_page_count(s->layout));
                       return true;
        }
    }
    return IsDialogMessageW(s->dlg, msg) != 0;
}
