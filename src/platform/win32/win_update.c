#include "win_update.h"
#include "win_chrome.h"
#include "win_dark.h"
#include "win_file_io.h"
#include "win_log.h"
#include "win_main_internal.h"
#include "dlg_ids.h"
#include "core/brd_update.h"
#include <winhttp.h>
#include <process.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef BRED4_PRODUCT_VERSION
#define BRED4_PRODUCT_VERSION "dev"
#endif

#define WIN_UPDATE_JSON_MAX (1024u * 1024u)
#define WIN_UPDATE_DEADLINE_MS 15000u
#define WIN_UPDATE_TIMER 1
#define WIN_UPDATE_BTN_RELEASE 101

static const WCHAR k_releases_url[] =
    L"https://api.github.com/repos/Klug76/bred4/releases?per_page=20";
static const WCHAR k_releases_page[] =
    L"https://github.com/Klug76/bred4/releases";

static bool dev_enabled(void)
{
    WCHAR v[4];
    DWORD n = GetEnvironmentVariableW(L"BRED4_UPDATE_ENABLE", v,
                                      (DWORD)ARRAYSIZE(v));
    return n == 1 && v[0] == L'1';
}

bool win_update_available(void)
{
#ifdef BRED4_UPDATE_ENABLED
    return true;
#else
    return dev_enabled();
#endif
}

static void api_url(WCHAR *out, size_t cap)
{
#ifndef BRED4_UPDATE_ENABLED
    if (dev_enabled()) {
        DWORD n = GetEnvironmentVariableW(L"BRED4_UPDATE_API", out, (DWORD)cap);
        if (n > 0 && (size_t)n < cap) return;
    }
#endif
    wcscpy_s(out, cap, k_releases_url);
}

static bool cancel_requested(volatile LONG *flag)
{
    return flag && InterlockedCompareExchange(flag, 0, 0) != 0;
}

static DWORD http_get(const WCHAR *url, char **out, size_t *out_len,
                      DWORD *status, volatile LONG *cancel)
{
    *out = NULL;
    *out_len = 0;
    *status = 0;

    WCHAR host[256];
    WCHAR path[2048];
    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host;
    uc.dwHostNameLength = (DWORD)ARRAYSIZE(host);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = (DWORD)ARRAYSIZE(path);
    if (!WinHttpCrackUrl(url, 0, 0, &uc)) return GetLastError();
    if (uc.dwHostNameLength >= ARRAYSIZE(host)
        || uc.dwUrlPathLength >= ARRAYSIZE(path))
        return ERROR_INSUFFICIENT_BUFFER;
    host[uc.dwHostNameLength] = L'\0';
    path[uc.dwUrlPathLength] = L'\0';

    DWORD err = ERROR_SUCCESS;
    HINTERNET ses = NULL;
    HINTERNET con = NULL;
    HINTERNET req = NULL;
    char *buf = NULL;

    WCHAR ua[128];
    swprintf_s(ua, ARRAYSIZE(ua),
               L"Bred4/%hs (+https://github.com/Klug76/bred4)",
               BRED4_PRODUCT_VERSION);

#ifdef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
    ses = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses && GetLastError() == ERROR_INVALID_PARAMETER) {
        ses = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                          WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
#else
    ses = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
#endif
    if (!ses) {
        err = GetLastError();
        goto done;
    }
    WinHttpSetTimeouts(ses, 5000, 5000, 5000, 2000);

    con = WinHttpConnect(ses, host, uc.nPort, 0);
    if (!con) {
        err = GetLastError();
        goto done;
    }

    req = WinHttpOpenRequest(
        con, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!req) {
        err = GetLastError();
        goto done;
    }

    if (uc.nScheme == INTERNET_SCHEME_HTTPS) {
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
        protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
        WinHttpSetOption(req, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols,
                         sizeof(protocols));
    }
    WinHttpAddRequestHeaders(
        req, L"Accept: application/vnd.github+json", (DWORD)-1L,
        WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);

    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        || !WinHttpReceiveResponse(req, NULL)) {
        err = GetLastError();
        goto done;
    }

    DWORD code = 0;
    DWORD code_len = sizeof(code);
    if (WinHttpQueryHeaders(req,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &code, &code_len,
                            WINHTTP_NO_HEADER_INDEX)) {
        *status = code;
    }

    buf = (char *)malloc(WIN_UPDATE_JSON_MAX);
    if (!buf) {
        err = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }
    size_t used = 0;
    ULONGLONG deadline = GetTickCount64() + WIN_UPDATE_DEADLINE_MS;
    for (;;) {
        if (cancel_requested(cancel)) {
            err = ERROR_WINHTTP_OPERATION_CANCELLED;
            break;
        }
        if (GetTickCount64() >= deadline) {
            err = ERROR_WINHTTP_TIMEOUT;
            break;
        }
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req, &avail)) {
            err = GetLastError();
            break;
        }
        if (avail == 0) break;
        if (used + avail > WIN_UPDATE_JSON_MAX) {
            err = ERROR_BUFFER_OVERFLOW;
            break;
        }
        DWORD got = 0;
        if (!WinHttpReadData(req, buf + used, avail, &got)) {
            err = GetLastError();
            break;
        }
        used += got;
    }
    if (err == ERROR_SUCCESS) {
        *out = buf;
        *out_len = used;
        buf = NULL;
    }

done:
    free(buf);
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    if (ses) WinHttpCloseHandle(ses);
    return err;
}

typedef struct {
    HWND           owner;
    HANDLE         done;
    volatile LONG  cancel;
    char          *json;
    size_t         json_len;
    DWORD          error;
    DWORD          status;
} WinUpdateJob;

static unsigned __stdcall check_worker(void *arg)
{
    WinUpdateJob *job = (WinUpdateJob *)arg;
    WCHAR url[1024];
    api_url(url, ARRAYSIZE(url));
    job->error = http_get(url, &job->json, &job->json_len, &job->status,
                          &job->cancel);
    SetEvent(job->done);
    return 0;
}

static INT_PTR CALLBACK progress_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    WinUpdateJob *job = (WinUpdateJob *)GetWindowLongPtrW(dlg, GWLP_USERDATA);
    switch (msg) {
    case WM_INITDIALOG:
        SetWindowLongPtrW(dlg, GWLP_USERDATA, lp);
        win_chrome_theme_window(dlg);
        SetTimer(dlg, WIN_UPDATE_TIMER, 100, NULL);
        return TRUE;
    case WM_TIMER:
        if (job && WaitForSingleObject(job->done, 0) == WAIT_OBJECT_0) {
            KillTimer(dlg, WIN_UPDATE_TIMER);
            EndDialog(dlg, 1);
        }
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp) == IDCANCEL && job) {
            InterlockedExchange(&job->cancel, 1);
            EnableWindow(GetDlgItem(dlg, IDCANCEL), FALSE);
            SetDlgItemTextW(dlg, IDC_UPDATE_STATUS, L"Cancelling...");
        }
        return TRUE;
    case WM_CLOSE:
        if (job) InterlockedExchange(&job->cancel, 1);
        return TRUE;
    default:
        break;
    }
    return FALSE;
}

static int show_task(HWND owner, PCWSTR icon, PCWSTR content,
                     const TASKDIALOG_BUTTON *btns, UINT n, int def)
{
    TASKDIALOGCONFIG cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.cbSize = sizeof(cfg);
    cfg.hwndParent = owner;
    cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION
        | TDF_POSITION_RELATIVE_TO_WINDOW;
    cfg.pszWindowTitle = L"Bred4 Update";
    cfg.pszMainIcon = icon;
    cfg.pszContent = content;
    cfg.pButtons = btns;
    cfg.cButtons = n;
    cfg.nDefaultButton = def;
    int button = 0;
    if (FAILED(win_dark_task_dialog(&cfg, &button, NULL, NULL))) return 0;
    return button;
}

static void show_error(HWND owner, const WCHAR *reason)
{
    WCHAR text[512];
    swprintf_s(text, ARRAYSIZE(text), L"Could not check for updates: %ls.",
               reason);
    TASKDIALOG_BUTTON btns[] = {
        { WIN_UPDATE_BTN_RELEASE, L"Release page" },
        { IDCANCEL, L"Close" },
    };
    int r = show_task(owner, TD_ERROR_ICON, text, btns, 2, IDCANCEL);
    if (r == WIN_UPDATE_BTN_RELEASE) win_open_url(k_releases_page);
}

static void show_http_error(HWND owner, DWORD status, DWORD code)
{
    WCHAR reason[256];
    if (status != 0) {
        if (status == 403) {
            wcscpy_s(reason, ARRAYSIZE(reason),
                     L"GitHub rate limit reached, try again later");
        } else if (status == 404) {
            wcscpy_s(reason, ARRAYSIZE(reason),
                     L"the release list was not found");
        } else {
            swprintf_s(reason, ARRAYSIZE(reason),
                       L"GitHub returned HTTP %lu", (unsigned long)status);
        }
        show_error(owner, reason);
        return;
    }

    const WCHAR *what = L"a network error occurred";
    switch (code) {
    case ERROR_WINHTTP_TIMEOUT:
        what = L"the connection timed out";
        break;
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        what = L"the server name could not be resolved";
        break;
    case ERROR_WINHTTP_CANNOT_CONNECT:
        what = L"could not connect to GitHub";
        break;
    case ERROR_WINHTTP_SECURE_FAILURE:
        what = L"the secure connection failed";
        break;
    case ERROR_BUFFER_OVERFLOW:
        what = L"the response was too large";
        break;
    case ERROR_NOT_ENOUGH_MEMORY:
        what = L"not enough memory";
        break;
    default:
        swprintf_s(reason, ARRAYSIZE(reason), L"%ls (error %lu)", what,
                   (unsigned long)code);
        show_error(owner, reason);
        return;
    }
    show_error(owner, what);
}

static void show_available(HWND owner, const BrdUpdateCandidate *c)
{
    WCHAR content[256];
    swprintf_s(content, ARRAYSIZE(content),
               L"Bred4 %u.%u.%u is available. You have %hs.", c->version.major,
               c->version.minor, c->version.patch, BRED4_PRODUCT_VERSION);
    TASKDIALOG_BUTTON btns[] = {
        { WIN_UPDATE_BTN_RELEASE, L"Release page" },
        { IDCANCEL, L"Close" },
    };
    int r = show_task(owner, TD_INFORMATION_ICON, content, btns, 2, IDCANCEL);
    if (r == WIN_UPDATE_BTN_RELEASE) win_open_url(k_releases_page);
}

static void show_latest(HWND owner)
{
    WCHAR content[256];
    swprintf_s(content, ARRAYSIZE(content),
               L"You have the latest version (%hs).", BRED4_PRODUCT_VERSION);
    TASKDIALOG_BUTTON btns[] = {
        { IDCANCEL, L"Close" },
    };
    show_task(owner, TD_INFORMATION_ICON, content, btns, 1, IDCANCEL);
}

void win_update_check_flow(HWND owner)
{
    if (!win_update_available()) return;

    WinUpdateJob job;
    memset(&job, 0, sizeof(job));
    job.owner = owner;
    job.done = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!job.done) {
        win_log(WIN_LOG_ERROR, "update: create event failed");
        return;
    }

    uintptr_t thread = _beginthreadex(NULL, 0, check_worker, &job, 0, NULL);
    if (!thread) {
        win_log(WIN_LOG_ERROR, "update: worker failed");
        CloseHandle(job.done);
        return;
    }

    win_log(WIN_LOG_INFO, "update: check started");
    DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_UPDATE_PROGRESS), owner,
                    progress_proc, (LPARAM)&job);
    WaitForSingleObject((HANDLE)thread, INFINITE);
    CloseHandle((HANDLE)thread);
    CloseHandle(job.done);

    if (job.error == ERROR_WINHTTP_OPERATION_CANCELLED) {
        win_log(WIN_LOG_INFO, "update: check cancelled");
    } else if (job.error != ERROR_SUCCESS) {
        win_log(WIN_LOG_WARN, "update: check failed (%lu)",
                (unsigned long)job.error);
        show_http_error(owner, 0, job.error);
    } else if (job.status != 0 && job.status != 200) {
        win_log(WIN_LOG_WARN, "update: HTTP %lu", (unsigned long)job.status);
        show_http_error(owner, job.status, 0);
    } else {
        BrdUpdateCandidates cands;
        if (!brd_update_releases_select(job.json, job.json_len,
                                        BRED4_PRODUCT_VERSION, &cands)) {
            win_log(WIN_LOG_ERROR, "update: releases JSON rejected");
            show_error(owner, L"unexpected response from GitHub");
        } else if (cands.count == 0) {
            win_log(WIN_LOG_INFO, "update: up to date");
            show_latest(owner);
        } else {
            win_log(WIN_LOG_INFO, "update: %s available", cands.items[0].tag);
            show_available(owner, &cands.items[0]);
        }
    }
    free(job.json);
}
