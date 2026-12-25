#include "win_print_gdi.h"
#include "win_print_gdi_handoff.h"
#include "win_chrome.h"
#include "win_log.h"
#include "win_toast.h"
#include "win_vmem.h"
#include "dlg_ids.h"
#include <errno.h>
#include <process.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/*
 * win_print_gdi_window.c — the Win7 print window: a modeless dialog
 * (IDD_PRINT) with a preview of one page, the style check boxes and the
 * classic print dialog. The preview scales the printable area of the
 * default printer. The job runs on a worker thread with an immutable
 * snapshot of everything it needs; the printer DC and the layout stay
 * owned by the session, which outlives the worker (bounded wait or the
 * last-holder handshake). The worker talks to the window through
 * PostMessage only.
 */

#define WM_APP_PRINT_PROGRESS (WM_APP + 0)
#define WM_APP_PRINT_DONE     (WM_APP + 1)

typedef struct {
    HWND dlg;
    volatile LONG cancel;      /* stops the job; closing reuses it      */
    volatile LONG job_active;
    WinPrintGdiHandoff handoff;
    bool closing;              /* the window dies after the job stops   */
    HANDLE job_thread;
    HDC job_hdc;               /* deleted on the UI thread after a join */
    BrdPrintSnapshot *frozen;  /* one clone for every layout of the session */
    BrdPrintLayout *layout;
    WinGdiPageSetup setup;
    WinGdiPagePainter *painter;    /* preview scratch, UI thread only   */
    BrdPrintColors colors;
    BrdColor *palette;             /* colors.syntax points here         */
    BrdPrintStyle style;
    WinPrintMargins margins;
    float font_px;
    WinPrintChangedFn changed;
    void *ud;
    WCHAR *job_name;
    HGLOBAL dev_mode;          /* last dialog selection, session-owned */
    HGLOBAL dev_names;
    bool co_init;              /* this session owns a COM apartment ref */
    uint64_t page;
    uint32_t gen;              /* stale worker messages are matched by it */
    uint64_t job_last;         /* last page of the running job (progress) */
    bool ui_quiet;             /* the programmatic control updates      */
    bool in_dialog;            /* the classic print dialog is up        */
} PrintSession;

static PrintSession *g_sess;

/* Session generation for WM_APP_PRINT_*: a reused HWND may receive a
 * message from an orphaned worker, so both sides compare it. */
static volatile LONG g_print_gen;

/* SetAbortProc has no user data: the abort callback reads this pointer
 * to the session's cancel flag. start_job publishes it, the worker
 * clears it with a CAS after the job loop (never a later job's flag). */
static volatile LONG *g_job_cancel;

static void session_free(PrintSession *s);
static void commit_margin_edits(PrintSession *s);
static bool measure_setup(PrintSession *s, HDC dc, uint32_t tab,
                          const char *how, WinGdiPageSetup *out);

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
    EnableWindow(GetDlgItem(s->dlg, IDC_PRINT_SYNTAX), !busy);
    EnableWindow(GetDlgItem(s->dlg, IDC_PRINT_NUMS), !busy);
    EnableWindow(GetDlgItem(s->dlg, IDC_PRINT_MARGIN_LR), !busy);
    EnableWindow(GetDlgItem(s->dlg, IDC_PRINT_MARGIN_TB), !busy);
    /* IDOK is the Cancel button while a job runs: restore it after the
     * manual disable on "Cancelling...", never disable it here. */
    if (!busy)
        EnableWindow(GetDlgItem(s->dlg, IDOK), TRUE);
    CheckDlgButton(s->dlg, IDC_PRINT_SYNTAX,
                   s->style.syntax_colors ? BST_CHECKED : BST_UNCHECKED);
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
        if (g_sess) {
            paint_preview(g_sess, hwnd);
        } else {
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
        }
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
    volatile LONG *cancel = (volatile LONG *)InterlockedCompareExchangePointer(
        (PVOID volatile *)&g_job_cancel, NULL, NULL);
    return cancel && *cancel ? FALSE : TRUE;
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
    PrintSession *s;       /* cancel flag, orphan handshake, DONE target */
    HWND dlg;
    HDC hdc;
    BrdPrintLayout *layout;   /* borrowed: the session outlives the job */
    WinGdiPageSetup setup;
    BrdPrintStyle style;      /* immutable copies, owned by the job     */
    BrdPrintColors colors;
    BrdColor *palette;
    float font_px;
    WCHAR *job_name;
    uint64_t first, last;
} GdiJobArg;

typedef struct {
    WinGdiCanvas *canvas;
    WinGdiPagePainter *painter;
    BrdPrintLayout *layout;
    const WinGdiPageSetup *setup;
    const BrdPrintStyle *style;
    const BrdPrintColors *colors;
    HWND dlg;
    uint64_t first, last;
    uint32_t gen;
    uint64_t *painted;
} GdiJobPaint;

/* Paints one page and throttles the progress message: the queue must
 * not fill with one message per page. */
static bool job_paint(void *ud, uint64_t page)
{
    GdiJobPaint *p = (GdiJobPaint *)ud;
    const bool ok = win_print_gdi_paint_page(p->canvas, p->painter,
                                             p->layout, page, p->setup,
                                             p->style, p->colors);
    if (!ok) return false;
    if (p->painted) (*p->painted)++;
    if (p->dlg && p->last >= p->first
        && (page == p->last || ((page - p->first) & 15) == 0))
        PostMessageW(p->dlg, WM_APP_PRINT_PROGRESS, (WPARAM)page,
                     (LPARAM)p->gen);
    return true;
}

static void job_arg_free(GdiJobArg *a)
{
    if (!a) return;
    free(a->job_name);
    free(a->palette);
    free(a);
}

/* Owns the snapshot copies and all GDI scratch; never reads the session
 * except through its atomics. The last-holder handshake frees a session
 * whose window went away while the job ran. */
static unsigned __stdcall job_thread(void *param)
{
    GdiJobArg *a = (GdiJobArg *)param;
    PrintSession *s = a->s;
    DWORD_PTR result = WIN_PRINT_JOB_FAILED;
    WCHAR face[LF_FACESIZE];
    face[0] = 0;
    uint64_t painted = 0;
    WinGdiCanvas *canvas = win_gdi_canvas_create(a->hdc, NULL);
    WinGdiPagePainter *painter = win_gdi_page_painter_create();
    if (canvas && painter
        && win_gdi_canvas_set_font(canvas, win_print_gdi_pt_x10(a->font_px),
                                   face)) {
        GdiJobPaint paint = { canvas, painter, a->layout, &a->setup,
                              &a->style, &a->colors, a->dlg, a->first,
                              a->last, s->gen, &painted };
        WinPrintJobOps ops;
        win_print_gdi_dc_ops(&ops);
        ops.start_doc = job_start_doc;
        WinPrintJob job = { &ops, a->hdc, job_paint, &paint, &s->cancel };
        result = win_print_job_run(&job, a->job_name, NULL, a->first,
                                   a->last);
        win_log(WIN_LOG_INFO,
                "print: gdi: job pages %llu-%llu printed=%llu result=%ls "
                "boxes=%u font=%ls",
                (unsigned long long)a->first,
                (unsigned long long)a->last,
                (unsigned long long)painted,
                win_print_gdi_job_result_name((WinPrintJobResult)result),
                win_gdi_canvas_emoji_boxes(canvas), face);
    } else {
        win_log(WIN_LOG_ERROR, "print: gdi: job resources failed");
    }
    win_gdi_page_painter_destroy(painter);
    win_gdi_canvas_destroy(canvas);
    /* No abort callback can fire after the job loop: clear only our own
     * flag so a later job's pointer is never clobbered. */
    InterlockedCompareExchangePointer((PVOID volatile *)&g_job_cancel, NULL,
                                      (PVOID)(LONG *)&s->cancel);
    for (int i = 0; i < 3; i++) {
        if (PostMessageW(a->dlg, WM_APP_PRINT_DONE, result, (LPARAM)s->gen))
            break;
        Sleep(10);
    }
    job_arg_free(a);
    if (win_print_gdi_handoff_worker(&s->handoff)
        == WIN_PRINT_GDI_HANDOFF_WORKER_FREE)
        session_free(s);
    _endthreadex(0);
    return 0;
}

/* Waits for the worker up to ms and releases the resources it used.
 * False means the worker is still running: nothing is freed. */
static bool worker_finish(PrintSession *s, DWORD ms)
{
    if (s->job_thread) {
        const DWORD w = WaitForSingleObject(s->job_thread, ms);
        if (w == WAIT_FAILED)
            win_log(WIN_LOG_ERROR, "print: gdi: worker wait failed (err %lu)",
                    (unsigned long)GetLastError());
        if (w != WAIT_OBJECT_0)
            return false;
    }
    InterlockedExchange(&s->job_active, 0);
    win_print_gdi_session_res_release(&s->job_thread, &s->job_hdc);
    return true;
}

static void session_free(PrintSession *s)
{
    if (!s) return;
    /* On the orphan path the worker is the last holder and frees the DC
     * it finished with; a joined worker left both fields NULL. */
    win_print_gdi_session_res_release(&s->job_thread, &s->job_hdc);
    if (s->layout) brd_print_layout_destroy(s->layout);
    if (s->frozen) brd_print_snapshot_release(s->frozen);
    win_gdi_page_painter_destroy(s->painter);
    free(s->palette);
    free(s->job_name);
    if (s->dev_mode) GlobalFree(s->dev_mode);
    if (s->dev_names) GlobalFree(s->dev_names);
    if (s->co_init) CoUninitialize();
    if (g_sess == s) g_sess = NULL;
    free(s);
}

static void job_finished(PrintSession *s, DWORD_PTR result)
{
    if (!worker_finish(s, 2000)) {
        win_log(WIN_LOG_WARN,
                "print: gdi: the worker outlived the done message");
        s->closing = true;
        DestroyWindow(s->dlg);   /* teardown takes the last-holder path */
        return;
    }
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
    GdiJobArg *a = (GdiJobArg *)calloc(1, sizeof *a);
    if (!a) return false;
    a->s = s;
    a->dlg = s->dlg;
    a->hdc = hdc;
    a->layout = layout;
    a->setup = *setup;
    a->first = first;
    a->last = last;
    a->font_px = s->font_px;
    a->style = s->style;
    a->colors = s->colors;
    if (s->colors.syntax && s->colors.syntax_count > 0) {
        const size_t n = s->colors.syntax_count;
        a->palette = (BrdColor *)malloc(n * sizeof(BrdColor));
        if (!a->palette) {
            job_arg_free(a);
            return false;
        }
        memcpy(a->palette, s->colors.syntax, n * sizeof(BrdColor));
        a->colors.syntax = a->palette;
        a->colors.syntax_count = (uint32_t)n;
    } else {
        a->colors.syntax = NULL;
        a->colors.syntax_count = 0;
    }
    if (s->job_name) {
        const size_t n = wcslen(s->job_name) + 1;
        a->job_name = (WCHAR *)malloc(n * sizeof(WCHAR));
        if (!a->job_name) {
            job_arg_free(a);
            return false;
        }
        memcpy(a->job_name, s->job_name, n * sizeof(WCHAR));
    }
    InterlockedExchange(&s->cancel, 0);
    s->job_last = last;
    win_print_gdi_handoff_reset(&s->handoff);
    /* One job per process: an orphaned worker keeps the abort hook until
     * it exits, and a second publisher would make the old abort proc
     * read the new session's flag. */
    if (InterlockedCompareExchangePointer((PVOID volatile *)&g_job_cancel,
                                          (PVOID)(LONG *)&s->cancel,
                                          NULL) != NULL) {
        win_log(WIN_LOG_WARN,
                "print: gdi: a previous job still owns the abort hook");
        job_arg_free(a);
        return false;
    }
    s->job_hdc = hdc;
    InterlockedExchange(&s->job_active, 1);
    s->job_thread = (HANDLE)_beginthreadex(NULL, 0, job_thread, a, 0, NULL);
    if (!s->job_thread) {
        win_log(WIN_LOG_ERROR, "print: gdi: _beginthreadex failed (errno %d)",
                errno);
        InterlockedCompareExchangePointer((PVOID volatile *)&g_job_cancel,
                                          NULL, (PVOID)(LONG *)&s->cancel);
        InterlockedExchange(&s->job_active, 0);
        s->job_hdc = NULL;
        job_arg_free(a);
        return false;
    }
    return true;
}

/* ── print command ─────────────────────────────────────────────────── */

/* A movable copy of a dialog memory handle (PRINTDLGEX expects movable
 * blocks); NULL on failure or an empty source. */
static HGLOBAL hglobal_dup(HGLOBAL src)
{
    if (!src) return NULL;
    const SIZE_T n = GlobalSize(src);
    if (!n) return NULL;
    HGLOBAL dst = GlobalAlloc(GHND, n);
    if (!dst) return NULL;
    const void *sp = GlobalLock(src);
    void *dp = GlobalLock(dst);
    if (sp && dp)
        memcpy(dp, sp, n);
    if (dp) GlobalUnlock(dst);
    if (sp) GlobalUnlock(src);
    if (!sp || !dp) {
        GlobalFree(dst);
        return NULL;
    }
    return dst;
}

/* Takes the dialog's returned structures into the session. A NULL
 * returned handle keeps the old one; the pd fields are nulled. */
static void take_dev_handles(PrintSession *s, PRINTDLGEXW *pd)
{
    if (pd->hDevMode) {
        if (s->dev_mode) GlobalFree(s->dev_mode);
        s->dev_mode = pd->hDevMode;
        pd->hDevMode = NULL;
    }
    if (pd->hDevNames) {
        if (s->dev_names) GlobalFree(s->dev_names);
        s->dev_names = pd->hDevNames;
        pd->hDevNames = NULL;
    }
}

/* Applies a measured setup to the preview. The layout is rebuilt from
 * the frozen clone only when the page or the cell changed; the session
 * keeps a consistent layout+setup pair on every path. */
static bool apply_setup(PrintSession *s, const WinGdiPageSetup *measured)
{
    if (!win_gdi_page_setup_changed(measured, &s->setup))
        return true;
    win_toast_show(L"Print: preparing the layout...");
    win_log(WIN_LOG_INFO, "print: gdi: relayout for the chosen printer");
    if (!s->frozen)
        return false;
    BrdPrintLayout *layout = win_print_gdi_layout_measure(s->frozen,
                                                          measured);
    if (!layout) {
        win_toast_show(L"Print layout failed.");
        return false;
    }
    brd_print_layout_destroy(s->layout);
    s->layout = layout;
    s->setup = *measured;
    s->page = 1;
    return true;
}

/* Field text back into the edits under ui_quiet. */
static void show_margin_fields(PrintSession *s)
{
    if (!s || !s->dlg) return;
    const bool quiet = s->ui_quiet;
    s->ui_quiet = true;
    WCHAR buf[16];
    swprintf(buf, 16, L"%d", (int)s->margins.x_mm);
    SetDlgItemTextW(s->dlg, IDC_PRINT_MARGIN_LR, buf);
    swprintf(buf, 16, L"%d", (int)s->margins.y_mm);
    SetDlgItemTextW(s->dlg, IDC_PRINT_MARGIN_TB, buf);
    s->ui_quiet = quiet;
}

/* Commits the margin fields (focus loss or Enter): each field is parsed
 * and clamped, the layout is rebuilt from the frozen snapshot and the
 * value is persisted. Bad text reverts to the current margin; the
 * requested value is kept, the effective insets go to the log. */
static void commit_margin_edits(PrintSession *s)
{
    if (!s || !s->dlg || !s->layout || s->job_active || s->closing
        || s->in_dialog)
        return;
    WCHAR buf[16];
    GetDlgItemTextW(s->dlg, IDC_PRINT_MARGIN_LR, buf, 16);
    const int x = win_gdi_margin_mm_from_text(buf, (int)s->margins.x_mm);
    GetDlgItemTextW(s->dlg, IDC_PRINT_MARGIN_TB, buf, 16);
    const int y = win_gdi_margin_mm_from_text(buf, (int)s->margins.y_mm);
    if (x == s->margins.x_mm && y == s->margins.y_mm) {
        show_margin_fields(s);
        return;
    }
    const WinGdiMargins margins = { x, y };
    WinGdiPageSetup next;
    if (!win_gdi_page_setup(&s->setup.page, s->setup.cell,
                            win_print_gdi_tab_size(
                                brd_print_layout_doc(s->layout)),
                            margins, &next)) {
        show_margin_fields(s);
        return;
    }
    const WinPrintMargins saved = s->margins;
    s->margins.x_mm = x;
    s->margins.y_mm = y;
    if (!apply_setup(s, &next)) {
        s->margins = saved;
        show_margin_fields(s);
        return;
    }
    win_gdi_page_log_setup(&s->setup, margins);
    if (s->changed)
        s->changed(s->ud, &s->style, &s->margins);
    update_ui(s);
    show_margin_fields(s);
    InvalidateRect(GetDlgItem(s->dlg, IDC_PRINT_PREVIEW), NULL, FALSE);
}

/* PD_RESULT_APPLY: adopt the dialog's geometry without starting a job. */
static void adopt_apply(PrintSession *s, HDC dialog_dc, HGLOBAL dev_mode,
                        HGLOBAL dev_names)
{
    HDC dc = dialog_dc;
    bool created = false;
    if (!dc && dev_mode && dev_names) {
        const DEVNAMES *dn = (const DEVNAMES *)GlobalLock(dev_names);
        const DEVMODEW *dm = (const DEVMODEW *)GlobalLock(dev_mode);
        if (dn && dm)
            dc = CreateDCW((LPCWSTR)dn + dn->wDriverOffset,
                           (LPCWSTR)dn + dn->wDeviceOffset, NULL, dm);
        if (dn) GlobalUnlock(dev_names);
        if (dm) GlobalUnlock(dev_mode);
        created = dc != NULL;
    }
    if (!dc) {
        win_log(WIN_LOG_ERROR, "print: gdi: apply without a device context");
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
        return;
    }
    WinGdiPageSetup measured;
    const uint32_t tab =
        win_print_gdi_tab_size(brd_print_layout_doc(s->layout));
    const bool measured_ok = measure_setup(s, dc, tab, "apply", &measured);
    const bool applied = measured_ok && apply_setup(s, &measured);
    if (created) DeleteDC(dc);
    if (!measured_ok) {
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
        return;
    }
    if (!applied)
        return;
    update_ui(s);
    InvalidateRect(GetDlgItem(s->dlg, IDC_PRINT_PREVIEW), NULL, FALSE);
}

/* PD_RESULT_PRINT: the job over the DC the dialog returned; the same
 * printer keeps the preview layout, another geometry is laid out again. */
static void print_job_from_dialog(PrintSession *s, PRINTDLGEXW *pd)
{
    HDC hdc = pd->hDC;
    pd->hDC = NULL;
    if (!hdc) {
        /* PD_RETURNDC promises a DC; a broken driver returning PRINT
         * without one must not look like a successful job */
        win_log(WIN_LOG_ERROR, "print: gdi: PRINT without a device context");
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
        return;
    }
    /* a replace while the dialog was up cannot happen on this thread;
     * the flag is the belt the plan asks for */
    if (s->closing || s->cancel) {
        DeleteDC(hdc);
        DestroyWindow(s->dlg);
        return;
    }

    WinGdiPageSetup job_setup;
    const WinGdiMargins margins = { s->margins.x_mm, s->margins.y_mm };
    if (!win_print_gdi_setup_from_hdc(
            hdc, s->font_px,
            win_print_gdi_tab_size(brd_print_layout_doc(s->layout)),
            margins, &job_setup)) {
        win_log(WIN_LOG_ERROR, "print: gdi: page setup failed");
        DeleteDC(hdc);
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
        return;
    }
    BrdPrintLayout *layout = s->layout;
    if (win_gdi_page_setup_changed(&job_setup, &s->setup)) {
        win_toast_show(L"Print: preparing the layout...");
        win_log(WIN_LOG_INFO, "print: gdi: relayout for the chosen printer");
        layout = s->frozen
            ? win_print_gdi_layout_measure(s->frozen, &job_setup) : NULL;
        if (!layout) {
            DeleteDC(hdc);
            win_toast_show(L"Print layout failed.");
            return;
        }
    }

    uint64_t first = 1, last = brd_print_page_count(layout);
    if (pd->Flags & PD_PAGENUMS) {
        const BrdPrintPageRange want = { pd->lpPageRanges[0].nFromPage,
                                         pd->lpPageRanges[0].nToPage };
        if (!brd_print_resolve_range(brd_print_page_count(layout), &want,
                                     &first, &last)) {
            win_toast_show(L"Nothing to print for the page range.");
            win_log(WIN_LOG_WARN, "print: page range %u-%u empty (%llu pages)",
                    want.first, want.last,
                    (unsigned long long)brd_print_page_count(layout));
            if (layout != s->layout) brd_print_layout_destroy(layout);
            DeleteDC(hdc);
            return;
        }
    }

    if (layout != s->layout) {
        brd_print_layout_destroy(s->layout);
        s->layout = layout;
        s->setup = job_setup;
        s->page = 1;
    }
    if (!start_job(s, hdc, s->layout, &s->setup, first, last)) {
        win_log(WIN_LOG_ERROR, "print: gdi: the worker did not start");
        DeleteDC(hdc);
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
        update_ui(s);
        return;
    }
    update_ui(s);
}

static void print_command(PrintSession *s)
{
    if (s->in_dialog) return;
    s->in_dialog = true;
    const uint64_t count = brd_print_page_count(s->layout);
    /* PRINTDLGEXW must be dynamically allocated (MSDN). */
    PRINTDLGEXW *pd = (PRINTDLGEXW *)calloc(1, sizeof *pd);
    if (!pd) {
        s->in_dialog = false;
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
        return;
    }
    PRINTPAGERANGE range;
    range.nFromPage = 1;
    range.nToPage = (DWORD)count > 0xFFFFFFFFu ? 0xFFFFFFFFu : (DWORD)count;
    pd->lStructSize = sizeof *pd;
    pd->hwndOwner = GetParent(s->dlg);              /* the main window */
    pd->Flags = PD_RETURNDC | PD_USEDEVMODECOPIESANDCOLLATE | PD_NOSELECTION
                | PD_NOCURRENTPAGE | PD_HIDEPRINTTOFILE;
    pd->nMaxPageRanges = 1;
    pd->lpPageRanges = &range;
    pd->nMinPage = 1;
    pd->nMaxPage = range.nToPage;
    pd->nCopies = 1;
    pd->nStartPage = START_PAGE_GENERAL;
    /* Seed the dialog from the last selection; the session keeps its
     * own copy, so a failed dialog cannot destroy it. */
    pd->hDevMode = hglobal_dup(s->dev_mode);
    pd->hDevNames = hglobal_dup(s->dev_names);

    const HRESULT hr = PrintDlgExW(pd);
    /* The print window is an owned window of the disabled owner, so it
     * stays active while PrintDlgExW runs: a close or a session abort
     * may have freed s. Liveness comes before the first touch of s; the
     * members are freed only on success (undefined on failure). */
    if (g_sess != s) {
        if (SUCCEEDED(hr)) {
            if (pd->hDevMode) GlobalFree(pd->hDevMode);
            if (pd->hDevNames) GlobalFree(pd->hDevNames);
            if (pd->hDC) DeleteDC(pd->hDC);
        }
        free(pd);
        return;
    }
    s->in_dialog = false;
    if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR, "print: gdi: PrintDlgEx hr=0x%08lX",
                (unsigned long)hr);
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
        free(pd);   /* the handles are undefined on failure */
        return;
    }
    const DWORD action = pd->dwResultAction;
    win_log(WIN_LOG_DEBUG,
            "print: gdi: PrintDlgEx hr=0x%08lX action=%lu hdc=%d flags=0x%lx",
            (unsigned long)hr, (unsigned long)action,
            pd->hDC ? 1 : 0, (unsigned long)pd->Flags);
    /* PRINT, APPLY and CANCEL all return the current selection. */
    take_dev_handles(s, pd);
    if (action == PD_RESULT_APPLY) {
        adopt_apply(s, pd->hDC, s->dev_mode, s->dev_names);
        if (pd->hDC) DeleteDC(pd->hDC);
    } else if (action == PD_RESULT_PRINT) {
        print_job_from_dialog(s, pd);
    } else if (pd->hDC) {
        DeleteDC(pd->hDC);
    }
    free(pd);
}

/* ── session plumbing ──────────────────────────────────────────────── */

/* Bounded wait; a worker that outlives the window releases the session
 * through the last-holder handshake instead of blocking the UI. */
static void session_release_com(void *ud)
{
    PrintSession *s = (PrintSession *)ud;
    if (s->co_init) {
        CoUninitialize();
        s->co_init = false;
    }
}

static void session_teardown(PrintSession *s)
{
    if (!s) return;
    s->closing = true;
    InterlockedExchange(&s->cancel, 1);
    if (g_sess == s) g_sess = NULL;
    if (!worker_finish(s, 2000)) {
        if (!win_print_gdi_orphan_track(s->job_thread))
            win_log(WIN_LOG_WARN, "print: gdi: orphan tracking is full");
        WinPrintGdiHandoffResult r =
            win_print_gdi_handoff_ui(&s->handoff, session_release_com, s);
        if (r == WIN_PRINT_GDI_HANDOFF_UI_FREE) {
            session_free(s);   /* the worker finished after the wait */
            return;
        }
        win_log(WIN_LOG_WARN,
                "print: gdi: the worker outlived the window; the last "
                "holder releases the session");
        return;
    }
    session_free(s);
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
    case WM_INITDIALOG: {
        PrintSession *ps = (PrintSession *)lp;
        SetWindowLongPtrW(dlg, DWLP_USER, (LONG_PTR)ps);
        ps->ui_quiet = true;
        WCHAR buf[16];
        swprintf(buf, 16, L"%d", (int)ps->margins.x_mm);
        SetDlgItemTextW(dlg, IDC_PRINT_MARGIN_LR, buf);
        swprintf(buf, 16, L"%d", (int)ps->margins.y_mm);
        SetDlgItemTextW(dlg, IDC_PRINT_MARGIN_TB, buf);
        ps->ui_quiet = false;
        win_chrome_theme_window(dlg);
        return FALSE;   /* the system sets the first tab stop */
    }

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
        case IDC_PRINT_SYNTAX:
        case IDC_PRINT_NUMS:
            if (!s->ui_quiet) {
                s->style.syntax_colors
                    = IsDlgButtonChecked(dlg, IDC_PRINT_SYNTAX) == BST_CHECKED;
                s->style.page_numbers
                    = IsDlgButtonChecked(dlg, IDC_PRINT_NUMS) == BST_CHECKED;
                if (s->changed)
                    s->changed(s->ud, &s->style, NULL);
                InvalidateRect(GetDlgItem(dlg, IDC_PRINT_PREVIEW), NULL,
                               FALSE);
            }
            return FALSE;
        case IDC_PRINT_MARGIN_LR:
        case IDC_PRINT_MARGIN_TB:
            if (HIWORD(wp) == EN_KILLFOCUS && !s->ui_quiet)
                commit_margin_edits(s);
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
        if (!s) {
            win_log(WIN_LOG_WARN, "print: gdi: stale progress (no session)");
            return TRUE;
        }
        if (!win_print_gdi_msg_matches(s->gen, lp)) {
            win_log(WIN_LOG_WARN,
                    "print: gdi: stale progress (gen %ld, want %lu)",
                    (long)lp, (unsigned long)s->gen);
            return TRUE;
        }
        WCHAR label[64];
        swprintf(label, 64, L"Printing page %lu of %lu", (unsigned long)wp,
                 (unsigned long)s->job_last);
        SetDlgItemTextW(dlg, IDC_PRINT_TOTAL, label);
        return TRUE;
    }

    case WM_APP_PRINT_DONE:
        if (!s) {
            win_log(WIN_LOG_WARN, "print: gdi: stale done (no session)");
            return TRUE;
        }
        if (!win_print_gdi_msg_matches(s->gen, lp)) {
            win_log(WIN_LOG_WARN, "print: gdi: stale done (gen %ld, want %lu)",
                    (long)lp, (unsigned long)s->gen);
            return TRUE;
        }
        job_finished(s, wp);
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

/* Measures the setup on dc into out and logs the geometry it found. */
static bool measure_setup(PrintSession *s, HDC dc, uint32_t tab,
                          const char *how, WinGdiPageSetup *out)
{
    const WinGdiMargins margins = { s->margins.x_mm, s->margins.y_mm };
    const bool ok = win_print_gdi_setup_from_hdc(dc, s->font_px, tab,
                                                  margins, out);
    if (ok) {
        win_log(WIN_LOG_INFO,
                "print: gdi: %s: dpi %dx%d, sheet %dx%d, area %dx%d", how,
                out->page.dpi_x, out->page.dpi_y,
                out->page.phys_w, out->page.phys_h,
                out->page.area_w, out->page.area_h);
        win_gdi_page_log_setup(out, margins);
    }
    return ok;
}

static bool setup_from(PrintSession *s, HDC dc, uint32_t tab, const char *how)
{
    return measure_setup(s, dc, tab, how, &s->setup);
}

/* The name is stable for the process, and each lookup goes through the
 * spooler's network-profile path, so one lookup serves every print
 * window. */
static const WCHAR *default_printer_name(void)
{
    static WCHAR name[256];
    static int known;   /* 0 = not looked up, 1 = present, -1 = absent */
    if (!known) {
        DWORD size = (DWORD)ARRAYSIZE(name);
        if (GetDefaultPrinterW(name, &size)) {
            win_log(WIN_LOG_INFO, "print: gdi: default printer %ls", name);
            known = 1;
        } else {
            win_log(WIN_LOG_WARN,
                    "print: gdi: no default printer name (err %lu)",
                    (unsigned long)GetLastError());
            known = -1;
        }
    }
    return known > 0 ? name : NULL;
}

/* The default printer's page as the print dialog would leave it; the
 * nominal A4 page with a memory-DC cell when no printer answers. */
static bool measure_default(HWND owner, PrintSession *s, uint32_t tab)
{
    const WCHAR *def = default_printer_name();
    bool measured = false;
    if (def) {
        PRINTDLGEXW *pd = (PRINTDLGEXW *)calloc(1, sizeof *pd);
        if (!pd) return false;
        pd->lStructSize = sizeof *pd;
        pd->hwndOwner = owner;
        pd->Flags = PD_RETURNDEFAULT;
        pd->nStartPage = START_PAGE_GENERAL;
        const HRESULT hr = PrintDlgExW(pd);
        if (SUCCEEDED(hr) && pd->hDevMode && pd->hDevNames) {
            const DEVNAMES *dn = (const DEVNAMES *)GlobalLock(pd->hDevNames);
            const DEVMODEW *dm = (const DEVMODEW *)GlobalLock(pd->hDevMode);
            HDC dc = dn && dm
                ? CreateDCW((LPCWSTR)dn + dn->wDriverOffset,
                            (LPCWSTR)dn + dn->wDeviceOffset, NULL, dm)
                : NULL;
            if (dn) GlobalUnlock(pd->hDevNames);
            if (dm) GlobalUnlock(pd->hDevMode);
            if (dc) {
                measured = setup_from(s, dc, tab,
                                      "default printer (DEVMODE)");
                DeleteDC(dc);
            } else {
                win_log(WIN_LOG_WARN,
                        "print: gdi: CreateDC for the default printer failed "
                        "(err %lu)",
                        (unsigned long)GetLastError());
            }
        } else {
            win_log(WIN_LOG_WARN,
                    "print: gdi: PD_RETURNDEFAULT hr=0x%08lX devmode=%d "
                    "devnames=%d",
                    (unsigned long)hr, pd->hDevMode ? 1 : 0,
                    pd->hDevNames ? 1 : 0);
        }
        /* On failure PrintDlgExW leaves hDevMode/hDevNames undefined:
         * freeing them would be free(garbage). */
        if (SUCCEEDED(hr)) {
            if (pd->hDevMode) GlobalFree(pd->hDevMode);
            if (pd->hDevNames) GlobalFree(pd->hDevNames);
        }
        free(pd);
        if (measured) return true;

        /* the same printer by name: the chain of the direct path */
        HDC dc = win_print_gdi_printer_dc(def);
        if (dc) {
            const bool ok = setup_from(s, dc, tab, "default printer (name)");
            DeleteDC(dc);
            if (ok) return true;
        }
    }

    win_log(WIN_LOG_WARN, "print: gdi: the nominal page is shown");
    WinGdiPageGeom geom;
    win_gdi_geom_default(&geom);
    HDC dc = CreateCompatibleDC(NULL);
    bool ok = false;
    if (dc) {
        /* the nominal page is 600 dpi: the cell must be measured in the
         * same units, not in the memory DC's 96 dpi */
        const WinGdiCanvasOpts opts = { geom.dpi_x, geom.dpi_y, 0, 0 };
        WinGdiCanvas *canvas = win_gdi_canvas_create(dc, &opts);
        if (canvas
            && win_gdi_canvas_set_font(canvas,
                                       win_print_gdi_pt_x10(s->font_px),
                                       NULL)) {
            const WinGdiMargins margins = { s->margins.x_mm,
                                            s->margins.y_mm };
            ok = win_gdi_page_setup(&geom, win_gdi_canvas_cell(canvas), tab,
                                    margins, &s->setup);
        }
        win_gdi_canvas_destroy(canvas);
        DeleteDC(dc);
    }
    return ok;
}

bool win_print_gdi_show(HWND owner, BrdDoc *doc, const WCHAR *doc_name,
                        const WinPrintParams *params,
                        WinPrintChangedFn changed, void *ud)
{
    if (!owner || !doc || !params) return false;
    if (g_sess) {
        win_log(WIN_LOG_INFO, "print: session already active");
        SetForegroundWindow(g_sess->dlg);
        return false;
    }
    win_print_gdi_orphan_prune();
    if (win_print_gdi_orphan_count() >= WIN_PRINT_GDI_ORPHAN_MAX) {
        win_log(WIN_LOG_WARN,
                "print: gdi: an earlier job is still finishing");
        win_toast_show(L"An earlier print job is still finishing.");
        return false;
    }
    /* PrintDlgExW needs an apartment; never uninitialized, matching the
     * other COM consumers */
    const HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED
                                      | COINIT_DISABLE_OLE1DDE);
    if (co == RPC_E_CHANGED_MODE) {
        win_log(WIN_LOG_ERROR, "print: gdi: the apartment is not STA");
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return false;
    }
    if (FAILED(co)) {
        win_log(WIN_LOG_ERROR, "print: gdi: CoInitializeEx hr=0x%08lX",
                (unsigned long)co);
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return false;
    }

    PrintSession *s = (PrintSession *)calloc(1, sizeof *s);
    if (!s) {
        CoUninitialize();
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return false;
    }
    s->co_init = true;
    s->gen = (uint32_t)InterlockedIncrement(&g_print_gen);
    s->font_px = params->font_px;
    s->style = params->style;
    s->margins = params->margins;
    s->changed = changed;
    s->ud = ud;
    s->colors = params->colors;
    if (params->colors.syntax && params->colors.syntax_count > 0) {
        /* the palette outlives the caller's frame */
        const size_t n = params->colors.syntax_count;
        s->palette = (BrdColor *)malloc(n * sizeof(BrdColor));
        if (!s->palette) {
            session_free(s);
            win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
            return false;
        }
        memcpy(s->palette, params->colors.syntax, n * sizeof(BrdColor));
        s->colors.syntax = s->palette;
        s->colors.syntax_count = (uint32_t)n;
    }
    s->job_name = win_print_gdi_job_name_new(doc_name);
    s->painter = win_gdi_page_painter_create();

    if (!measure_default(owner, s, win_print_gdi_tab_size(doc))
        || !s->painter || !s->job_name) {
        win_log(WIN_LOG_ERROR, "print: gdi: the session did not start");
        session_free(s);
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return false;
    }
    s->frozen = brd_print_layout_create_snapshot(doc, win_vmem_ops());
    if (!s->frozen) {
        win_toast_show(L"Print layout failed.");
        session_free(s);
        return false;
    }
    s->layout = win_print_gdi_layout_measure(s->frozen, &s->setup);
    if (!s->layout) {
        win_toast_show(L"Print layout failed.");
        session_free(s);
        return false;
    }
    if (brd_print_page_count(s->layout) == 0) {
        win_toast_show(L"Nothing to print.");
        session_free(s);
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
        session_free(s);
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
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

void win_print_gdi_shutdown(void)
{
    /* The window teardown already waits bounded for the worker and the
     * last-holder handshake frees the session; orphaned workers (the
     * window is gone) are tracked separately and must not outlive the
     * pool and the log that app_shutdown destroys next. */
    win_print_gdi_session_abort();
    if (win_print_gdi_orphan_wait_all(5000))
        win_log(WIN_LOG_WARN,
                "print: gdi: orphan worker still running at shutdown");
}

static bool is_margin_edit(PrintSession *s, HWND f)
{
    return s && f
        && (f == GetDlgItem(s->dlg, IDC_PRINT_MARGIN_LR)
            || f == GetDlgItem(s->dlg, IDC_PRINT_MARGIN_TB));
}

static bool is_edit_control(PrintSession *s, HWND f)
{
    return (s && f && f == GetDlgItem(s->dlg, IDC_PRINT_PAGE))
        || is_margin_edit(s, f);
}

bool win_print_gdi_dialog_message(MSG *msg)
{
    PrintSession *s = g_sess;
    if (!s || !s->dlg || !msg) return false;
    const HWND f = GetFocus();
    if (!f || (f != s->dlg && !IsChild(s->dlg, f))) return false;

    if (!s->job_active && msg->message == WM_KEYDOWN) {
        if (msg->wParam == VK_RETURN && is_margin_edit(s, f)) {
            commit_margin_edits(s);
            return true;
        }
        if (!is_edit_control(s, f)) {
            switch (msg->wParam) {
            case VK_PRIOR: show_page(s, s->page - 1); return true;
            case VK_NEXT:  show_page(s, s->page + 1); return true;
            case VK_HOME:  show_page(s, 1); return true;
            case VK_END:   show_page(s, brd_print_page_count(s->layout));
                           return true;
            }
        }
    }
    return IsDialogMessageW(s->dlg, msg) != 0;
}
