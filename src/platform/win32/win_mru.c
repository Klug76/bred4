#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <shlobj.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <wchar.h>
#include "win_mru.h"
#include "win_file_io.h"
#include "win_log.h"
#include "core/brd_file.h"

#define SETTINGS_FILE_MAX  (64u * 1024u)
#define TMP_MAX_AGE_100NS  (24ull * 3600ull * 10000000ull)

static const WCHAR k_mutex_name[] = L"Local\\Bred4Mru";
static HANDLE g_mutex;
static bool   g_cleanup_done;

static bool dir_ensure(const WCHAR *dir)
{
    if (CreateDirectoryW(dir, NULL)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

static bool settings_dir(WCHAR out[MAX_PATH])
{
    DWORD n = GetEnvironmentVariableW(BRED4_SETTINGS_DIR_ENV, out, MAX_PATH);
    if (n > 0) {
        if (n >= MAX_PATH) return false;
        return dir_ensure(out);
    }

    WCHAR base[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL,
                                CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE,
                                NULL, SHGFP_TYPE_CURRENT, base)))
        return false;

    int k = swprintf(out, MAX_PATH, L"%ls\\Bred4", base);
    if (k <= 0 || k >= MAX_PATH) return false;
    return dir_ensure(out);
}

static bool settings_paths(WCHAR dir[MAX_PATH], WCHAR file[MAX_PATH],
                           WCHAR tmp[MAX_PATH])
{
    if (!settings_dir(dir)) return false;

    int k = swprintf(file, MAX_PATH, L"%ls\\settings.ini", dir);
    if (k <= 0 || k >= MAX_PATH) return false;

    k = swprintf(tmp, MAX_PATH, L"%ls\\settings.ini.%lu.tmp", dir,
                 (unsigned long)GetCurrentProcessId());
    return k > 0 && k < MAX_PATH;
}

static void cleanup_stale_tmp(const WCHAR *dir)
{
    WCHAR pattern[MAX_PATH];
    if (swprintf(pattern, MAX_PATH, L"%ls\\settings.ini.*.tmp", dir) <= 0)
        return;

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;

    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER n;
    n.LowPart  = now.dwLowDateTime;
    n.HighPart = now.dwHighDateTime;

    do {
        ULARGE_INTEGER m;
        m.LowPart  = fd.ftLastWriteTime.dwLowDateTime;
        m.HighPart = fd.ftLastWriteTime.dwHighDateTime;
        if (n.QuadPart <= m.QuadPart + TMP_MAX_AGE_100NS) continue;

        WCHAR path[MAX_PATH];
        if (swprintf(path, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName) > 0)
            DeleteFileW(path);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static bool read_text(const WCHAR *file, char **out, size_t *out_len)
{
    *out = NULL;
    *out_len = 0;

    HANDLE h = CreateFileW(file, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER sz = { 0 };
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0
        || (unsigned long long)sz.QuadPart > SETTINGS_FILE_MAX) {
        CloseHandle(h);
        return false;
    }

    size_t len = (size_t)sz.QuadPart;
    char *buf = (char *)malloc(len + 1);
    if (!buf) {
        CloseHandle(h);
        return false;
    }

    size_t off = 0;
    bool ok = true;
    while (off < len) {
        size_t left = len - off;
        DWORD chunk = left > 0x10000u ? 0x10000u : (DWORD)left;
        DWORD got = 0;
        if (!ReadFile(h, buf + off, chunk, &got, NULL) || got == 0) {
            ok = false;
            break;
        }
        off += got;
    }
    CloseHandle(h);
    if (!ok) {
        free(buf);
        return false;
    }
    buf[len] = 0;
    *out = buf;
    *out_len = len;
    return true;
}

static bool mutex_acquire(void)
{
    if (!g_mutex) g_mutex = CreateMutexW(NULL, FALSE, k_mutex_name);
    if (!g_mutex) return false;
    DWORD r = WaitForSingleObject(g_mutex, 250);
    return r == WAIT_OBJECT_0 || r == WAIT_ABANDONED;
}

static void mutex_release(bool held)
{
    if (held) ReleaseMutex(g_mutex);
}

static bool replace_retry(const WCHAR *tmp, const WCHAR *file)
{
    DWORD err = 0;
    for (int i = 0; i < 3; i++) {
        if (MoveFileExW(tmp, file, MOVEFILE_REPLACE_EXISTING
                                  | MOVEFILE_WRITE_THROUGH))
            return true;
        err = GetLastError();
        if (err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED)
            break;
        Sleep(30);
    }
    win_log(WIN_LOG_WARN, "mru: replace failed: %ls (err %lu)", file, err);
    return false;
}

static bool save_internal(BrdMru *m, bool merge)
{
    if (!m) return false;

    WCHAR dir[MAX_PATH], file[MAX_PATH], tmp[MAX_PATH];
    if (!settings_paths(dir, file, tmp)) return false;

    bool locked = mutex_acquire();
    if (!locked) {
        /* another instance holds the lock: an unlocked read-modify-write
         * would drop its entries, so leave the file alone and retry on
         * the next save */
        win_log(WIN_LOG_WARN, "mru: lock not acquired, save skipped: %ls",
                file);
        return false;
    }

    if (merge) {
        BrdMru disk;
        brd_mru_init(&disk);
        char *text = NULL;
        size_t len = 0;
        if (read_text(file, &text, &len)) {
            if (!brd_mru_parse(&disk, text, len)) brd_mru_clear(&disk);
        }
        free(text);
        if (disk.count) brd_mru_merge(m, &disk);
        brd_mru_free(&disk);
    }

    size_t out_len = 0;
    char *out = brd_mru_serialize(m, &out_len);
    if (!out) {
        mutex_release(locked);
        return false;
    }

    bool ok = win_file_write_bytes_direct(tmp, (const uint8_t *)out, out_len);
    free(out);
    if (ok) ok = replace_retry(tmp, file);
    if (ok) m->settings_dirty = false;
    if (!ok) DeleteFileW(tmp);

    mutex_release(locked);
    return ok;
}

bool win_mru_load(BrdMru *m)
{
    if (!m) return false;
    brd_mru_free(m);
    brd_mru_init(m);

    WCHAR dir[MAX_PATH], file[MAX_PATH], tmp[MAX_PATH];
    if (!settings_paths(dir, file, tmp)) return false;

    if (!g_cleanup_done) {
        g_cleanup_done = true;
        cleanup_stale_tmp(dir);
    }

    char *text = NULL;
    size_t len = 0;
    if (!read_text(file, &text, &len)) return false;

    bool ok = brd_mru_parse(m, text, len);
    free(text);
    if (!ok) win_log(WIN_LOG_WARN, "mru: settings file rejected");
    return ok;
}

bool win_mru_save(BrdMru *m)
{
    return save_internal(m, true);
}

bool win_mru_save_exact(BrdMru *m)
{
    return save_internal(m, false);
}

static uint64_t now_ft(void)
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart  = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return u.QuadPart;
}

static bool wide_to_utf8(const WCHAR *w, char out[WIN_MRU_PATH_UTF8_MAX])
{
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, out,
                               WIN_MRU_PATH_UTF8_MAX, NULL, NULL) > 0;
}

bool win_mru_path_to_wide(const char *utf8, WCHAR out[MAX_PATH])
{
    out[0] = 0;
    if (!utf8 || !utf8[0]) return false;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1,
                               out, MAX_PATH) > 0;
}

void win_mru_brief_path(const WCHAR *path, WCHAR out[MAX_PATH])
{
    out[0] = 0;
    if (!path || !path[0]) return;

    size_t n = wcslen(path);
    if (n <= WIN_MRU_BRIEF_CHARS) {
        wcscpy(out, path);
        return;
    }

    size_t root = 0;
    if (n >= 3 && path[1] == L':' && path[2] == L'\\') {
        root = 3;
    } else if (n >= 2 && path[0] == L'\\' && path[1] == L'\\') {
        unsigned seps = 0;
        for (size_t i = 2; i < n; i++) {
            if (path[i] != L'\\') continue;
            if (++seps == 2) {
                root = i + 1;
                break;
            }
        }
    }

    const WCHAR *leaf = NULL;
    for (size_t i = n; i > root; i--) {
        if (path[i - 1] == L'\\') {
            leaf = path + i;
            break;
        }
    }
    if (!leaf && root < n) leaf = path + root;

    if (root > 0 && root + 4 < WIN_MRU_BRIEF_CHARS && leaf && leaf[0]) {
        size_t leaf_len = wcslen(leaf);
        size_t tail = WIN_MRU_BRIEF_CHARS - root - 4;
        wmemcpy(out, path, root);
        out[root]     = L'.';
        out[root + 1] = L'.';
        out[root + 2] = L'.';
        out[root + 3] = L'\\';
        if (leaf_len <= tail) {
            wmemcpy(out + root + 4, leaf, leaf_len + 1);
        } else {
            wmemcpy(out + root + 4, leaf + leaf_len - tail, tail);
            out[root + 4 + tail] = 0;
        }
        return;
    }

    size_t keep = WIN_MRU_BRIEF_CHARS - 3;
    if (keep >= n) keep = n - 1;
    swprintf(out, MAX_PATH, L"...%ls", path + (n - keep));
}

static int32_t enc_normalize(int encoding)
{
    if (encoding <= BRD_MRU_ENC_AUTO) return BRD_MRU_ENC_AUTO;
    if (encoding > BRD_ENC_KOI8_R) return BRD_MRU_ENC_AUTO;
    return encoding;
}

bool win_mru_touch(BrdMru *m, const WCHAR *path, const BrdView *view,
                   int encoding, uint64_t src_off, uint64_t src_line_off,
                   bool src_at_eol, uint8_t src_affinity)
{
    if (!m || !path || !path[0]) return false;

    WCHAR lex[MAX_PATH];
    if (!win_path_lexical(path, lex) || !lex[0]) return false;

    char utf8[WIN_MRU_PATH_UTF8_MAX];
    bool convertible = wide_to_utf8(lex, utf8);

    if (!win_path_media_store_allowed(lex)) {
        if (convertible && brd_mru_remove(m, utf8))
            win_mru_save_exact(m);
        return false;
    }
    if (!convertible) return false;

    BrdMruEntry e;
    memset(&e, 0, sizeof e);
    e.path     = utf8;
    e.encoding = enc_normalize(encoding);
    e.used_ft  = now_ft();
    e.src_off  = UINT64_MAX;
    if (view) {
        e.caret_row     = view->caret_row;
        e.caret_col     = view->caret_col;
        e.src_off       = src_off;
        e.src_line_off  = src_line_off;
        e.src_at_eol    = src_at_eol;
        e.src_affinity  = src_affinity;
        e.h_scroll      = view->h_scroll;
        e.v_scroll      = view->v_scroll;
    }
    return brd_mru_touch(m, utf8, &e);
}

bool win_mru_capture_entry(BrdMru *m, const WCHAR *path, const BrdView *view,
                           int encoding, uint64_t src_off, uint64_t src_line_off,
                           bool src_at_eol, uint8_t src_affinity)
{
    if (!m || !path || !path[0]) return false;

    WCHAR lex[MAX_PATH];
    if (!win_path_lexical(path, lex) || !lex[0]) return false;

    char utf8[WIN_MRU_PATH_UTF8_MAX];
    if (!wide_to_utf8(lex, utf8)) return false;

    BrdMruEntry e;
    memset(&e, 0, sizeof e);
    e.path     = utf8;
    e.encoding = enc_normalize(encoding);
    e.used_ft  = now_ft();
    e.src_off  = UINT64_MAX;
    if (view) {
        e.caret_row     = view->caret_row;
        e.caret_col     = view->caret_col;
        e.src_off       = src_off;
        e.src_line_off  = src_line_off;
        e.src_at_eol    = src_at_eol;
        e.src_affinity  = src_affinity;
        e.h_scroll      = view->h_scroll;
        e.v_scroll      = view->v_scroll;
    }
    return brd_mru_update_view(m, utf8, &e);
}

bool win_mru_error_is_gone(DWORD err)
{
    switch (err) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_DRIVE:
    case ERROR_BAD_NETPATH:
    case ERROR_BAD_NET_NAME:
        return true;
    default:
        return false;
    }
}
