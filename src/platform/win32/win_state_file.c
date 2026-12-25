#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <shlobj.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <wchar.h>
#include "win_state_file.h"
#include "win_file_io.h"
#include "win_log.h"

#define TMP_MAX_AGE_100NS  (24ull * 3600ull * 10000000ull)

static bool settings_dir(WCHAR out[MAX_PATH])
{
    DWORD n = GetEnvironmentVariableW(BRED4_SETTINGS_DIR_ENV, out, MAX_PATH);
    if (n > 0) {
        if (n >= MAX_PATH) return false;
        return win_file_dir_ensure(out);
    }

    WCHAR base[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL,
                                CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE,
                                NULL, SHGFP_TYPE_CURRENT, base)))
        return false;

    int k = swprintf(out, MAX_PATH, L"%ls\\Bred4", base);
    if (k <= 0 || k >= MAX_PATH) return false;
    return win_file_dir_ensure(out);
}

bool win_state_paths(const WinState *st, WCHAR file[MAX_PATH],
                     WCHAR tmp[MAX_PATH])
{
    if (!st || !st->file_name) return false;
    WCHAR dir[MAX_PATH];
    if (!settings_dir(dir)) return false;

    int k = swprintf(file, MAX_PATH, L"%ls\\%ls", dir, st->file_name);
    if (k <= 0 || k >= MAX_PATH) return false;

    k = swprintf(tmp, MAX_PATH, L"%ls\\%ls.%lu.tmp", dir, st->file_name,
                 (unsigned long)GetCurrentProcessId());
    return k > 0 && k < MAX_PATH;
}

WinStateReadStatus win_state_read_ex(const WCHAR *file, char **out,
                                     size_t *out_len)
{
    if (!file || !out || !out_len) return WIN_STATE_READ_UNREADABLE;
    *out = NULL;
    *out_len = 0;

    HANDLE h = CreateFileW(file, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
            ? WIN_STATE_READ_MISSING : WIN_STATE_READ_UNREADABLE;
    }

    LARGE_INTEGER sz = { 0 };
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0) {
        CloseHandle(h);
        return WIN_STATE_READ_UNREADABLE;
    }
    if (sz.QuadPart == 0) {
        CloseHandle(h);
        return WIN_STATE_READ_MISSING;
    }
    if ((unsigned long long)sz.QuadPart > WIN_STATE_MAX_BYTES) {
        CloseHandle(h);
        return WIN_STATE_READ_OVERSIZE;
    }

    size_t len = (size_t)sz.QuadPart;
    char *buf = (char *)malloc(len + 1);
    if (!buf) {
        CloseHandle(h);
        return WIN_STATE_READ_UNREADABLE;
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
        return WIN_STATE_READ_UNREADABLE;
    }
    buf[len] = 0;
    *out = buf;
    *out_len = len;
    return WIN_STATE_READ_OK;
}

bool win_state_read(const WCHAR *file, char **out, size_t *out_len)
{
    return win_state_read_ex(file, out, out_len) == WIN_STATE_READ_OK;
}

bool win_state_lock(WinState *st, bool *held)
{
    if (!st || !held) return false;
    *held = false;
    if (!st->mutex) st->mutex = CreateMutexW(NULL, FALSE, st->mutex_name);
    if (!st->mutex) return false;
    DWORD r = WaitForSingleObject(st->mutex, 250);
    *held = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED;
    return *held;
}

void win_state_unlock(WinState *st, bool held)
{
    if (!st || !held || !st->mutex) return;
    ReleaseMutex(st->mutex);
}

bool win_state_commit(const WinState *st, const WCHAR *tmp, const WCHAR *file,
                      const char *text, size_t len)
{
    if (!st || !tmp || !file || !text) return false;
    DWORD werr = 0;
    if (!win_file_write_bytes_direct(tmp, (const uint8_t *)text, len, &werr)) {
        const char *tag = win_file_error_tag(werr);
        win_log(WIN_LOG_WARN, "state: write failed: %ls (err %lu/%s)", tmp,
                (unsigned long)werr, tag ? tag : "other");
        DeleteFileW(tmp);
        return false;
    }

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
    DeleteFileW(tmp);
    win_log(WIN_LOG_WARN, "state: replace failed: %ls (err %lu)", file, err);
    return false;
}

bool win_state_quarantine(const WCHAR *file, WCHAR out[MAX_PATH])
{
    if (!file || !file[0] || !out) return false;
    out[0] = 0;
    if (swprintf(out, MAX_PATH, L"%ls.bad", file) <= 0) {
        out[0] = 0;
        return false;
    }
    if (MoveFileExW(file, out, MOVEFILE_REPLACE_EXISTING)) return true;
    out[0] = 0;
    return false;
}

void win_state_cleanup_tmp(const WinState *st, bool *done)
{
    if (!st || !st->file_name || !done || *done) return;
    *done = true;

    WCHAR dir[MAX_PATH];
    if (!settings_dir(dir)) return;

    WCHAR pattern[MAX_PATH];
    int k = swprintf(pattern, MAX_PATH, L"%ls\\%ls.*.tmp", dir,
                     st->file_name);
    if (k <= 0 || k >= MAX_PATH) return;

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
