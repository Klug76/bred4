#include "win_print_gdi.h"
#include "win_log.h"
#include <string.h>

WinPrintJobResult win_print_job_run(const WinPrintJob *job,
                                    const WCHAR *doc_name,
                                    const WCHAR *output,
                                    uint64_t first_page, uint64_t last_page)
{
    const WinPrintJobOps *ops = job ? job->ops : NULL;
    if (!ops || !ops->start_doc || !ops->start_page || !ops->end_page
        || !ops->end_doc || !ops->abort_doc || !job->paint_page
        || first_page == 0 || last_page < first_page)
        return WIN_PRINT_JOB_FAILED;
    if (!ops->start_doc(job->ops_ud, doc_name, output))
        return job->cancel && *job->cancel ? WIN_PRINT_JOB_CANCELED
                                           : WIN_PRINT_JOB_FAILED;

    WinPrintJobResult result = WIN_PRINT_JOB_DONE;
    for (uint64_t page = first_page; page <= last_page; page++) {
        if (job->cancel && *job->cancel) {
            result = WIN_PRINT_JOB_CANCELED;
            break;
        }
        if (ops->start_page(job->ops_ud)
            && job->paint_page(job->paint_ud, page)
            && ops->end_page(job->ops_ud))
            continue;
        result = job->cancel && *job->cancel ? WIN_PRINT_JOB_CANCELED
                                             : WIN_PRINT_JOB_FAILED;
        break;
    }
    if (result == WIN_PRINT_JOB_DONE && !ops->end_doc(job->ops_ud))
        result = job->cancel && *job->cancel ? WIN_PRINT_JOB_CANCELED
                                             : WIN_PRINT_JOB_FAILED;
    /* EndDoc commits whatever reached the spooler. */
    if (result != WIN_PRINT_JOB_DONE)
        ops->abort_doc(job->ops_ud);
    return result;
}

const WCHAR *win_print_gdi_job_result_name(WinPrintJobResult result)
{
    switch (result) {
    case WIN_PRINT_JOB_DONE: return L"done";
    case WIN_PRINT_JOB_CANCELED: return L"canceled";
    default: return L"failed";
    }
}

/* ── the document calls of production ──────────────────────────────── */

bool win_print_gdi_dc_start_doc(HDC hdc, const WCHAR *doc_name,
                                const WCHAR *output)
{
    DOCINFOW di;
    memset(&di, 0, sizeof di);
    di.cbSize = sizeof di;
    di.lpszDocName = doc_name;
    di.lpszOutput = output && output[0] ? output : NULL;
    if (StartDocW(hdc, &di) > 0)
        return true;
    win_log(WIN_LOG_ERROR, "print: gdi: StartDoc failed (err %lu)",
            (unsigned long)GetLastError());
    return false;
}

static bool dc_start_doc(void *ud, const WCHAR *doc_name, const WCHAR *output)
{
    return win_print_gdi_dc_start_doc((HDC)ud, doc_name, output);
}

static bool dc_start_page(void *ud)
{
    if (StartPage((HDC)ud) > 0)
        return true;
    win_log(WIN_LOG_ERROR, "print: gdi: StartPage failed (err %lu)",
            (unsigned long)GetLastError());
    return false;
}

static bool dc_end_page(void *ud)
{
    if (EndPage((HDC)ud) > 0)
        return true;
    win_log(WIN_LOG_ERROR, "print: gdi: EndPage failed (err %lu)",
            (unsigned long)GetLastError());
    return false;
}

static bool dc_end_doc(void *ud)
{
    if (EndDoc((HDC)ud) > 0)
        return true;
    win_log(WIN_LOG_ERROR, "print: gdi: EndDoc failed (err %lu)",
            (unsigned long)GetLastError());
    return false;
}

static void dc_abort_doc(void *ud)
{
    if (AbortDoc((HDC)ud) <= 0)
        win_log(WIN_LOG_WARN, "print: gdi: AbortDoc failed (err %lu)",
                (unsigned long)GetLastError());
}

void win_print_gdi_session_res_release(HANDLE *thread, HDC *dc)
{
    if (thread && *thread) {
        CloseHandle(*thread);
        *thread = NULL;
    }
    if (dc && *dc) {
        DeleteDC(*dc);
        *dc = NULL;
    }
}

void win_print_gdi_dc_ops(WinPrintJobOps *ops)
{    if (!ops) return;
    ops->start_doc = dc_start_doc;
    ops->start_page = dc_start_page;
    ops->end_page = dc_end_page;
    ops->end_doc = dc_end_doc;
    ops->abort_doc = dc_abort_doc;
}
