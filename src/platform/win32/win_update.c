#include "win_update.h"
#include "win_update_key.h"
#include "win_chrome.h"
#include "win_dark.h"
#include "win_file_io.h"
#include "win_log.h"
#include "win_main_internal.h"
#include "dlg_ids.h"
#include "core/brd_update.h"
#include <bcrypt.h>
#include <commctrl.h>
#include <winhttp.h>
#include <process.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef BRED4_PRODUCT_VERSION
#define BRED4_PRODUCT_VERSION "dev"
#endif

#define WIN_UPDATE_JSON_MAX (1024u * 1024u)
#define WIN_UPDATE_MANIFEST_MAX (64u * 1024u)
#define WIN_UPDATE_SIG_MAX 1024u
#define WIN_UPDATE_DEADLINE_MS 15000u
#define WIN_UPDATE_DOWNLOAD_DEADLINE_MS (5u * 60u * 1000u)
#define WIN_UPDATE_TIMER 1
#define WIN_UPDATE_BTN_RELEASE 101
#define WIN_UPDATE_CANDIDATE_MAX 5u
#define WIN_UPDATE_LOCK_WAIT_MS 5000u

#define WIN_UPDATE_E_HTTP ((DWORD)0x20000001u)
#define WIN_UPDATE_E_BUSY ((DWORD)0x20000002u)
#define WIN_UPDATE_E_VERIFY ((DWORD)0x20000003u)
#define WIN_UPDATE_E_ACCESS ((DWORD)0x20000004u)
#define WIN_UPDATE_E_NOT_NEWER ((DWORD)0x20000005u)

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

static void release_asset_url(WCHAR *out, size_t cap, const char *tag,
                              const char *asset)
{
    swprintf_s(out, cap,
               L"https://github.com/Klug76/bred4/releases/download/%hs/%hs",
               tag, asset);
}

static bool cancel_requested(volatile LONG *flag)
{
    return flag && InterlockedCompareExchange(flag, 0, 0) != 0;
}

static DWORD http_get(const WCHAR *url, size_t max_bytes, size_t deadline_ms,
                      char **out, size_t *out_len, DWORD *status,
                      volatile LONG *cancel, volatile LONG *progress_kb)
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

    buf = (char *)malloc(max_bytes);
    if (!buf) {
        err = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }
    size_t used = 0;
    ULONGLONG deadline = GetTickCount64() + deadline_ms;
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
        if (used + avail > max_bytes) {
            err = ERROR_BUFFER_OVERFLOW;
            break;
        }
        DWORD got = 0;
        if (!WinHttpReadData(req, buf + used, avail, &got)) {
            err = GetLastError();
            break;
        }
        used += got;
        if (progress_kb) {
            InterlockedExchange(progress_kb, (LONG)(used >> 10));
        }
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

static bool verify_manifest(const uint8_t *data, size_t len,
                            const uint8_t *sig, size_t sig_len)
{
    if (!data || !sig || sig_len != 64) return false;

    BCRYPT_ALG_HANDLE  ecdsa = NULL;
    BCRYPT_ALG_HANDLE  sha = NULL;
    BCRYPT_KEY_HANDLE  key = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    uint8_t digest[32];
    bool ok = false;

    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(
            &ecdsa, BCRYPT_ECDSA_P256_ALGORITHM, NULL, 0)))
        goto done;
    if (!BCRYPT_SUCCESS(BCryptImportKeyPair(
            ecdsa, NULL, BCRYPT_ECCPUBLIC_BLOB, &key, (PUCHAR)k_update_pubkey,
            (ULONG)sizeof(k_update_pubkey), 0)))
        goto done;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(
            &sha, BCRYPT_SHA256_ALGORITHM, NULL, 0)))
        goto done;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(sha, &hash, NULL, 0, NULL, 0, 0)))
        goto done;
    if (!BCRYPT_SUCCESS(BCryptHashData(hash, (PUCHAR)data, (ULONG)len, 0)))
        goto done;
    if (!BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0)))
        goto done;
    ok = BCRYPT_SUCCESS(BCryptVerifySignature(key, NULL, digest,
                                              sizeof(digest), (PUCHAR)sig,
                                              (ULONG)sig_len, 0));

done:
    if (hash) BCryptDestroyHash(hash);
    if (sha) BCryptCloseAlgorithmProvider(sha, 0);
    if (key) BCryptDestroyKey(key);
    if (ecdsa) BCryptCloseAlgorithmProvider(ecdsa, 0);
    return ok;
}

static bool sha256_buffer(const uint8_t *data, size_t len, uint8_t out[32])
{
    BCRYPT_ALG_HANDLE  sha = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    bool ok = false;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(
            &sha, BCRYPT_SHA256_ALGORITHM, NULL, 0)))
        goto done;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(sha, &hash, NULL, 0, NULL, 0, 0)))
        goto done;
    if (!BCRYPT_SUCCESS(BCryptHashData(hash, (PUCHAR)data, (ULONG)len, 0)))
        goto done;
    ok = BCRYPT_SUCCESS(BCryptFinishHash(hash, out, 32, 0));
done:
    if (hash) BCryptDestroyHash(hash);
    if (sha) BCryptCloseAlgorithmProvider(sha, 0);
    return ok;
}

static bool pe_is_x64_exe(const uint8_t *data, size_t len)
{
    if (!data || len < 0x40) return false;
    if (data[0] != 'M' || data[1] != 'Z') return false;
    uint32_t pe_off = 0;
    memcpy(&pe_off, data + 0x3C, sizeof(pe_off));
    if ((size_t)pe_off + 24 > len) return false;
    const uint8_t *pe = data + pe_off;
    if (pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) return false;
    uint16_t machine = 0;
    uint16_t chars = 0;
    memcpy(&machine, pe + 4, sizeof(machine));
    memcpy(&chars, pe + 22, sizeof(chars));
    return machine == 0x8664u && (chars & 0x2000u) == 0;
}

static bool file_version(const WCHAR *path, BrdUpdateVersion *out)
{
    DWORD size = GetFileVersionInfoSizeW(path, NULL);
    if (size == 0) return false;
    void *block = malloc(size);
    if (!block) return false;
    bool ok = false;
    if (GetFileVersionInfoW(path, 0, size, block)) {
        VS_FIXEDFILEINFO *info = NULL;
        UINT info_len = 0;
        if (VerQueryValueW(block, L"\\", (LPVOID *)&info, &info_len)
            && info && info_len >= sizeof(*info)) {
            out->major = HIWORD(info->dwFileVersionMS);
            out->minor = LOWORD(info->dwFileVersionMS);
            out->patch = HIWORD(info->dwFileVersionLS);
            out->suffix = false;
            ok = true;
        }
    }
    free(block);
    return ok;
}

static void random_hex(WCHAR *out, size_t hex_len)
{
    uint8_t bytes[8];
    ULONG want = (ULONG)((hex_len + 1) / 2);
    if (want > sizeof(bytes)) want = sizeof(bytes);
    if (!BCRYPT_SUCCESS(BCryptGenRandom(NULL, bytes, want,
                                        BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
        memset(bytes, 0x5a, sizeof(bytes));
    }
    for (size_t i = 0; i < hex_len; i++) {
        unsigned v = (i & 1u) ? (bytes[i / 2] & 0x0Fu) : (bytes[i / 2] >> 4);
        out[i] = (WCHAR)(v < 10 ? L'0' + v : L'a' + (v - 10));
    }
    out[hex_len] = L'\0';
}

typedef struct {
    HANDLE         done;
    volatile LONG *cancel;
    volatile LONG *progress_kb;
    size_t         total;
} WinUpdateWait;

static INT_PTR CALLBACK progress_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    WinUpdateWait *w = (WinUpdateWait *)GetWindowLongPtrW(dlg, GWLP_USERDATA);
    switch (msg) {
    case WM_INITDIALOG: {
        WinUpdateWait *init = (WinUpdateWait *)lp;
        SetWindowLongPtrW(dlg, GWLP_USERDATA, lp);
        win_chrome_theme_window(dlg);
        if (!init || init->total == 0) {
            ShowWindow(GetDlgItem(dlg, IDC_UPDATE_BAR), SW_HIDE);
        } else {
            SendDlgItemMessageW(dlg, IDC_UPDATE_BAR, PBM_SETRANGE32, 0, 1000);
            SetDlgItemTextW(dlg, IDC_UPDATE_STATUS, L"Downloading...");
        }
        SetTimer(dlg, WIN_UPDATE_TIMER, 100, NULL);
        return TRUE;
    }
    case WM_TIMER:
        if (w) {
            if (w->progress_kb && w->total) {
                LONG kb = InterlockedCompareExchange(w->progress_kb, 0, 0);
                size_t total_kb = w->total >> 10;
                if (total_kb == 0) total_kb = 1;
                LONGLONG pos = (LONGLONG)kb * 1000 / (LONGLONG)total_kb;
                if (pos > 1000) pos = 1000;
                if (pos < 0) pos = 0;
                SendDlgItemMessageW(dlg, IDC_UPDATE_BAR, PBM_SETPOS,
                                    (WPARAM)pos, 0);
                WCHAR text[96];
                swprintf_s(text, ARRAYSIZE(text), L"Downloading... %d%%",
                           (int)(pos / 10));
                SetDlgItemTextW(dlg, IDC_UPDATE_STATUS, text);
            }
            if (WaitForSingleObject(w->done, 0) == WAIT_OBJECT_0) {
                KillTimer(dlg, WIN_UPDATE_TIMER);
                EndDialog(dlg, 1);
            }
        }
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp) == IDCANCEL && w && w->cancel) {
            InterlockedExchange(w->cancel, 1);
            EnableWindow(GetDlgItem(dlg, IDCANCEL), FALSE);
            SetDlgItemTextW(dlg, IDC_UPDATE_STATUS, L"Cancelling...");
        }
        return TRUE;
    case WM_CLOSE:
        if (w && w->cancel) InterlockedExchange(w->cancel, 1);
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

static void show_problem(HWND owner, const WCHAR *text)
{
    TASKDIALOG_BUTTON btns[] = {
        { WIN_UPDATE_BTN_RELEASE, L"Release page" },
        { IDCANCEL, L"Close" },
    };
    int r = show_task(owner, TD_ERROR_ICON, text, btns, 2, IDCANCEL);
    if (r == WIN_UPDATE_BTN_RELEASE) win_open_url(k_releases_page);
}

static void show_error(HWND owner, const WCHAR *reason)
{
    WCHAR text[512];
    swprintf_s(text, ARRAYSIZE(text), L"Could not check for updates: %ls.",
               reason);
    show_problem(owner, text);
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

typedef struct {
    WCHAR       versions[192];
    const char *notes;
} WinUpdateDlg;

static INT_PTR CALLBACK update_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    WinUpdateDlg *d = (WinUpdateDlg *)GetWindowLongPtrW(dlg, GWLP_USERDATA);
    switch (msg) {
    case WM_INITDIALOG: {
        d = (WinUpdateDlg *)lp;
        SetWindowLongPtrW(dlg, GWLP_USERDATA, lp);
        win_chrome_theme_window(dlg);
        SetDlgItemTextW(dlg, IDC_UPDATE_VERSIONS, d->versions);
        if (d->notes && d->notes[0]) {
            int need = MultiByteToWideChar(CP_UTF8, 0, d->notes, -1, NULL, 0);
            if (need > 1) {
                WCHAR *wide = (WCHAR *)malloc((size_t)need * sizeof(WCHAR));
                if (wide) {
                    MultiByteToWideChar(CP_UTF8, 0, d->notes, -1, wide, need);
                    SetDlgItemTextW(dlg, IDC_UPDATE_NOTES, wide);
                    free(wide);
                }
            }
        }
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDOK:
            EndDialog(dlg, IDOK);
            return TRUE;
        case IDCANCEL:
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        case IDC_UPDATE_RELEASE:
            win_open_url(k_releases_page);
            return TRUE;
        default:
            break;
        }
        break;
    case WM_CLOSE:
        EndDialog(dlg, IDCANCEL);
        return TRUE;
    default:
        break;
    }
    return FALSE;
}

static int show_update_dialog(HWND owner, BrdUpdateVersion v,
                               const char *notes)
{
    WinUpdateDlg d;
    memset(&d, 0, sizeof(d));
    swprintf_s(d.versions, ARRAYSIZE(d.versions),
               L"You have %hs. Version %u.%u.%u is available.",
               BRED4_PRODUCT_VERSION, v.major, v.minor, v.patch);
    d.notes = notes;
    return (int)DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_UPDATE), owner,
                                update_proc, (LPARAM)&d);
}

typedef struct {
    HWND          owner;
    HANDLE        done;
    volatile LONG cancel;
    char         *json;
    size_t        json_len;
    DWORD         error;
    DWORD         status;
    bool          parse_failed;
    bool          verify_failed;
    bool          has_update;
    char          tag[BRD_UPDATE_TAG_MAX];
    char          bad_tag[BRD_UPDATE_TAG_MAX];
    BrdUpdateManifest manifest;
} WinUpdateCheck;

static int fetch_manifest(WinUpdateCheck *job, const char *tag,
                          BrdUpdateManifest *out)
{
    WCHAR url[1024];
    char *man = NULL;
    char *sig = NULL;
    size_t man_len = 0;
    size_t sig_len = 0;
    DWORD status = 0;
    int rc = -1;

    release_asset_url(url, ARRAYSIZE(url), tag, "bred4-win64.manifest");
    DWORD err = http_get(url, WIN_UPDATE_MANIFEST_MAX, WIN_UPDATE_DEADLINE_MS,
                         &man, &man_len, &status, &job->cancel, NULL);
    if (err == ERROR_SUCCESS && status == 404) {
        rc = 0;
        goto done;
    }
    if (err != ERROR_SUCCESS) {
        job->error = err;
        goto done;
    }
    if (status != 200) {
        job->error = WIN_UPDATE_E_HTTP;
        job->status = status;
        goto done;
    }

    release_asset_url(url, ARRAYSIZE(url), tag, "bred4-win64.manifest.sig");
    err = http_get(url, WIN_UPDATE_SIG_MAX, WIN_UPDATE_DEADLINE_MS, &sig,
                   &sig_len, &status, &job->cancel, NULL);
    if (err == ERROR_SUCCESS && status == 404) {
        rc = 0;
        goto done;
    }
    if (err != ERROR_SUCCESS) {
        job->error = err;
        goto done;
    }
    if (status != 200) {
        job->error = WIN_UPDATE_E_HTTP;
        job->status = status;
        goto done;
    }

    if (!verify_manifest((const uint8_t *)man, man_len, (const uint8_t *)sig,
                         sig_len)) {
        job->verify_failed = true;
        strncpy_s(job->bad_tag, sizeof(job->bad_tag), tag, _TRUNCATE);
        goto done;
    }
    BrdUpdateManifestStatus st = brd_update_manifest_parse(man, man_len, out);
    if (st != BRD_UPDATE_MANIFEST_OK) {
        job->verify_failed = true;
        strncpy_s(job->bad_tag, sizeof(job->bad_tag), tag, _TRUNCATE);
        goto done;
    }
    rc = 1;

done:
    free(man);
    free(sig);
    return rc;
}

static unsigned __stdcall check_worker(void *arg)
{
    WinUpdateCheck *job = (WinUpdateCheck *)arg;
    WCHAR url[1024];
    api_url(url, ARRAYSIZE(url));
    job->error = http_get(url, WIN_UPDATE_JSON_MAX, WIN_UPDATE_DEADLINE_MS,
                          &job->json, &job->json_len, &job->status, &job->cancel,
                          NULL);
    if (job->error == ERROR_SUCCESS && job->status != 0 && job->status != 200) {
        job->error = WIN_UPDATE_E_HTTP;
    }
    if (job->error != ERROR_SUCCESS) goto done;

    BrdUpdateCandidates cands;
    BrdUpdateVersion current;
    if (!brd_update_version_parse(BRED4_PRODUCT_VERSION,
                                  strlen(BRED4_PRODUCT_VERSION), &current)
        || !brd_update_releases_select(job->json, job->json_len,
                                       BRED4_PRODUCT_VERSION, &cands)) {
        job->parse_failed = true;
        goto done;
    }

    uint32_t attempts = 0;
    for (uint32_t i = 0; i < cands.count && attempts < WIN_UPDATE_CANDIDATE_MAX;
         i++) {
        const char *tag = cands.items[i].tag;
        if (!brd_update_release_signed(job->json, job->json_len, tag))
            continue;
        attempts++;

        BrdUpdateManifest manifest;
        int rc = fetch_manifest(job, tag, &manifest);
        if (rc < 0) goto done;
        if (rc == 0) continue;
        if (brd_update_version_compare(manifest.version, current) > 0) {
            job->has_update = true;
            job->manifest = manifest;
            strncpy_s(job->tag, sizeof(job->tag), tag, _TRUNCATE);
            win_log(WIN_LOG_INFO, "update: manifest %s verified", tag);
            goto done;
        }
    }

done:
    SetEvent(job->done);
    return 0;
}

static void install_flow(HWND owner, const char *tag,
                          const BrdUpdateManifest *manifest);

void win_update_check_flow(HWND owner)
{
    if (!win_update_available()) return;

    WinUpdateCheck job;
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
    WinUpdateWait wait;
    memset(&wait, 0, sizeof(wait));
    wait.done = job.done;
    wait.cancel = &job.cancel;
    DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_UPDATE_PROGRESS), owner,
                    progress_proc, (LPARAM)&wait);
    WaitForSingleObject((HANDLE)thread, INFINITE);
    CloseHandle((HANDLE)thread);
    CloseHandle(job.done);

    if (job.error == ERROR_WINHTTP_OPERATION_CANCELLED) {
        win_log(WIN_LOG_INFO, "update: check cancelled");
    } else if (job.error == WIN_UPDATE_E_HTTP) {
        win_log(WIN_LOG_WARN, "update: HTTP %lu", (unsigned long)job.status);
        show_http_error(owner, job.status, 0);
    } else if (job.error != ERROR_SUCCESS) {
        win_log(WIN_LOG_WARN, "update: check failed (%lu)",
                (unsigned long)job.error);
        show_http_error(owner, 0, job.error);
    } else if (job.parse_failed) {
        win_log(WIN_LOG_ERROR, "update: releases JSON rejected");
        show_error(owner, L"unexpected response from GitHub");
    } else if (job.verify_failed) {
        WCHAR reason[256];
        win_log(WIN_LOG_ERROR, "update: manifest rejected (%s)", job.bad_tag);
        swprintf_s(reason, ARRAYSIZE(reason),
                   L"the update %hs failed verification", job.bad_tag);
        show_error(owner, reason);
    } else if (job.has_update) {
        char notes[BRD_UPDATE_NOTES_MAX];
        notes[0] = '\0';
        brd_update_notes_for_tag(job.json, job.json_len, job.tag, notes,
                                 sizeof(notes));
        win_log(WIN_LOG_INFO, "update: %s available", job.tag);
        if (show_update_dialog(owner, job.manifest.version, notes) == IDOK)
            install_flow(owner, job.tag, &job.manifest);
    } else {
        win_log(WIN_LOG_INFO, "update: up to date");
        show_latest(owner);
    }
    free(job.json);
}

typedef struct {
    HANDLE          done;
    volatile LONG   cancel;
    volatile LONG   progress_kb;
    char            tag[BRD_UPDATE_TAG_MAX];
    BrdUpdateManifest manifest;
    DWORD           error;
    DWORD           status;
    WCHAR           exe_path[MAX_PATH];
} WinUpdateInstall;

static DWORD write_all(HANDLE f, const uint8_t *data, size_t len)
{
    size_t off = 0;
    while (off < len) {
        size_t left = len - off;
        DWORD chunk = left > 0x100000u ? 0x100000u : (DWORD)left;
        DWORD written = 0;
        if (!WriteFile(f, data + off, chunk, &written, NULL))
            return GetLastError();
        if (written == 0) return ERROR_WRITE_FAULT;
        off += written;
    }
    return ERROR_SUCCESS;
}

static unsigned __stdcall install_worker(void *arg)
{
    WinUpdateInstall *j = (WinUpdateInstall *)arg;
    WCHAR url[1024];
    WCHAR lock_path[MAX_PATH];
    WCHAR new_path[MAX_PATH];
    WCHAR old_path[MAX_PATH];
    WCHAR suffix[16];
    char *data = NULL;
    HANDLE lock = INVALID_HANDLE_VALUE;
    bool new_written = false;

    DWORD n = GetModuleFileNameW(NULL, j->exe_path,
                                 (DWORD)ARRAYSIZE(j->exe_path));
    if (n == 0 || n >= ARRAYSIZE(j->exe_path)) {
        j->error = GetLastError();
        if (j->error == ERROR_SUCCESS) j->error = ERROR_INSUFFICIENT_BUFFER;
        goto done;
    }

    BrdUpdateVersion disk;
    if (!file_version(j->exe_path, &disk)) {
        j->error = WIN_UPDATE_E_VERIFY;
        goto done;
    }
    if (brd_update_version_compare(j->manifest.version, disk) <= 0) {
        j->error = WIN_UPDATE_E_NOT_NEWER;
        goto done;
    }

    release_asset_url(url, ARRAYSIZE(url), j->tag, j->manifest.asset);
    size_t len = 0;
    DWORD status = 0;
    DWORD err = http_get(url, (size_t)j->manifest.size,
                         WIN_UPDATE_DOWNLOAD_DEADLINE_MS, &data, &len, &status,
                         &j->cancel, &j->progress_kb);
    if (err == ERROR_SUCCESS && status != 200) {
        j->error = WIN_UPDATE_E_HTTP;
        j->status = status;
        goto done;
    }
    if (err != ERROR_SUCCESS) {
        j->error = err;
        goto done;
    }
    if (len != (size_t)j->manifest.size) {
        j->error = WIN_UPDATE_E_VERIFY;
        goto done;
    }

    uint8_t digest[32];
    if (!sha256_buffer((const uint8_t *)data, len, digest)
        || memcmp(digest, j->manifest.sha256, sizeof(digest)) != 0
        || !pe_is_x64_exe((const uint8_t *)data, len)) {
        j->error = WIN_UPDATE_E_VERIFY;
        goto done;
    }

    if (swprintf_s(lock_path, ARRAYSIZE(lock_path), L"%ls.update.lock",
                    j->exe_path) < 0) {
        j->error = ERROR_INSUFFICIENT_BUFFER;
        goto done;
    }
    ULONGLONG lock_deadline = GetTickCount64() + WIN_UPDATE_LOCK_WAIT_MS;
    for (;;) {
        lock = CreateFileW(lock_path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
                           NULL);
        if (lock != INVALID_HANDLE_VALUE) break;
        err = GetLastError();
        if (err != ERROR_FILE_EXISTS && err != ERROR_ALREADY_EXISTS) break;
        if (GetTickCount64() >= lock_deadline) {
            err = WIN_UPDATE_E_BUSY;
            break;
        }
        Sleep(100);
    }
    if (lock == INVALID_HANDLE_VALUE) {
        j->error = err == WIN_UPDATE_E_BUSY ? err : WIN_UPDATE_E_ACCESS;
        goto done;
    }

    random_hex(suffix, 8);
    if (swprintf_s(new_path, ARRAYSIZE(new_path), L"%ls.new-%ls", j->exe_path,
                    suffix) < 0) {
        j->error = ERROR_INSUFFICIENT_BUFFER;
        goto done;
    }
    HANDLE nf = CreateFileW(new_path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL, NULL);
    if (nf == INVALID_HANDLE_VALUE) {
        err = GetLastError();
        j->error = err == ERROR_ACCESS_DENIED ? WIN_UPDATE_E_ACCESS : err;
        goto done;
    }
    err = write_all(nf, (const uint8_t *)data, len);
    if (err == ERROR_SUCCESS && !FlushFileBuffers(nf)) err = GetLastError();
    CloseHandle(nf);
    if (err != ERROR_SUCCESS) {
        DeleteFileW(new_path);
        j->error = err;
        goto done;
    }
    new_written = true;

    BrdUpdateVersion installed;
    if (!file_version(new_path, &installed)
        || brd_update_version_compare(installed, j->manifest.version) != 0) {
        j->error = WIN_UPDATE_E_VERIFY;
        goto done;
    }

    random_hex(suffix, 8);
    if (swprintf_s(old_path, ARRAYSIZE(old_path), L"%ls.old-%ls", j->exe_path,
                    suffix) < 0) {
        j->error = ERROR_INSUFFICIENT_BUFFER;
        goto done;
    }
    if (!MoveFileExW(j->exe_path, old_path, 0)) {
        err = GetLastError();
        j->error = (err == ERROR_ACCESS_DENIED || err == ERROR_SHARING_VIOLATION)
            ? WIN_UPDATE_E_ACCESS
            : err;
        goto done;
    }
    if (!MoveFileExW(new_path, j->exe_path, 0)) {
        err = GetLastError();
        MoveFileExW(old_path, j->exe_path, 0);
        j->error = (err == ERROR_ACCESS_DENIED || err == ERROR_SHARING_VIOLATION)
            ? WIN_UPDATE_E_ACCESS
            : err;
        goto done;
    }
    new_written = false;
    win_log(WIN_LOG_INFO, "update: installed %s", j->tag);

done:
    if (new_written) DeleteFileW(new_path);
    if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
    free(data);
    SetEvent(j->done);
    return 0;
}

static void show_installed(HWND owner, BrdUpdateVersion v)
{
    WCHAR text[320];
    swprintf_s(text, ARRAYSIZE(text),
               L"Bred4 %u.%u.%u is installed. Restart Bred4 to use it. "
               L"If several Bred4 windows are open, close them all first.",
               v.major, v.minor, v.patch);
    TASKDIALOG_BUTTON btns[] = {
        { IDCANCEL, L"Close" },
    };
    show_task(owner, TD_INFORMATION_ICON, text, btns, 1, IDCANCEL);
}

static void install_flow(HWND owner, const char *tag,
                          const BrdUpdateManifest *manifest)
{
    WinUpdateInstall job;
    memset(&job, 0, sizeof(job));
    job.done = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!job.done) {
        win_log(WIN_LOG_ERROR, "update: create event failed");
        return;
    }
    job.manifest = *manifest;
    strncpy_s(job.tag, sizeof(job.tag), tag, _TRUNCATE);

    uintptr_t thread = _beginthreadex(NULL, 0, install_worker, &job, 0, NULL);
    if (!thread) {
        win_log(WIN_LOG_ERROR, "update: install worker failed");
        CloseHandle(job.done);
        return;
    }

    WinUpdateWait wait;
    memset(&wait, 0, sizeof(wait));
    wait.done = job.done;
    wait.cancel = &job.cancel;
    wait.progress_kb = &job.progress_kb;
    wait.total = (size_t)job.manifest.size;
    DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_UPDATE_PROGRESS), owner,
                    progress_proc, (LPARAM)&wait);
    WaitForSingleObject((HANDLE)thread, INFINITE);
    CloseHandle((HANDLE)thread);
    CloseHandle(job.done);

    if (job.error == ERROR_WINHTTP_OPERATION_CANCELLED) {
        win_log(WIN_LOG_INFO, "update: install cancelled");
        show_problem(owner, L"The update was cancelled. Nothing was changed.");
    } else if (job.error == WIN_UPDATE_E_ACCESS) {
        win_log(WIN_LOG_WARN, "update: access denied");
        show_problem(owner,
                     L"Administrator permission is required to update this "
                     L"copy. Move Bred4 to a writable folder or run it as "
                     L"administrator.");
    } else if (job.error == WIN_UPDATE_E_BUSY) {
        win_log(WIN_LOG_WARN, "update: another install in progress");
        show_problem(owner, L"Another Bred4 window is installing an update.");
    } else if (job.error == WIN_UPDATE_E_NOT_NEWER) {
        win_log(WIN_LOG_INFO, "update: already installed");
        WCHAR text[256];
        swprintf_s(text, ARRAYSIZE(text),
                   L"Bred4 %u.%u.%u is already installed. Restart Bred4 to "
                   L"use it.",
                   job.manifest.version.major, job.manifest.version.minor,
                   job.manifest.version.patch);
        TASKDIALOG_BUTTON btns[] = {
            { IDCANCEL, L"Close" },
        };
        show_task(owner, TD_INFORMATION_ICON, text, btns, 1, IDCANCEL);
    } else if (job.error == WIN_UPDATE_E_VERIFY) {
        win_log(WIN_LOG_ERROR, "update: install verification failed");
        show_problem(owner,
                     L"The update failed verification and was not installed.");
    } else if (job.error == WIN_UPDATE_E_HTTP) {
        win_log(WIN_LOG_WARN, "update: HTTP %lu", (unsigned long)job.status);
        show_http_error(owner, job.status, 0);
    } else if (job.error != ERROR_SUCCESS) {
        win_log(WIN_LOG_WARN, "update: install failed (%lu)",
                (unsigned long)job.error);
        show_http_error(owner, 0, job.error);
    } else {
        win_log(WIN_LOG_INFO, "update: install complete");
        show_installed(owner, job.manifest.version);
    }
}
