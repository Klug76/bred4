#include "win_print_gdi.h"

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
        return WIN_PRINT_JOB_FAILED;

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
        result = WIN_PRINT_JOB_FAILED;
    /* EndDoc commits whatever reached the spooler. */
    if (result != WIN_PRINT_JOB_DONE)
        ops->abort_doc(job->ops_ud);
    return result;
}
