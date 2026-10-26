#include "win_file_io.h"
#include "win_log.h"

bool win_file_read_bytes(const WCHAR *path, uint8_t **out, size_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart < 0
        || (unsigned long long)sz.QuadPart > BRD_MAX_FILE_SIZE) {
        CloseHandle(f);
        return false;
    }

    uint8_t *buf = (uint8_t *)malloc((size_t)sz.QuadPart + 2);
    if (!buf) {
        CloseHandle(f);
        return false;
    }
    DWORD got = 0;
    BOOL ok = ReadFile(f, buf, (DWORD)sz.QuadPart, &got, NULL);
    CloseHandle(f);
    if (!ok || got != (DWORD)sz.QuadPart) {
        free(buf);
        return false;
    }
    buf[sz.QuadPart]     = 0;
    buf[sz.QuadPart + 1] = 0;
    *out     = buf;
    *out_len = (size_t)sz.QuadPart;
    return true;
}

bool win_file_write_bytes(const WCHAR *path, const uint8_t *bytes,
                          size_t len)
{
    /* TRUNCATE_EXISTING keeps NTFS streams/MOTW of an existing file;
     * a save into a NEW name has nothing to truncate — create it */
    HANDLE f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND)
        f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        win_log(WIN_LOG_ERROR, "write open failed: %ls (err %lu)",
                path, GetLastError());
        return false;
    }
    DWORD written = 0;
    BOOL ok = len ? WriteFile(f, bytes, (DWORD)len, &written, NULL) : TRUE;
    if (ok && (DWORD)len != written) ok = FALSE;
    if (ok && !FlushFileBuffers(f)) {
        win_log(WIN_LOG_ERROR, "flush failed: %ls (err %lu)",
                path, GetLastError());
        ok = FALSE;
    }
    if (!ok)
        win_log(WIN_LOG_ERROR, "write failed: %ls (err %lu)",
                path, GetLastError());
    CloseHandle(f);
    return ok;
}

WinFileStat win_file_stat(const WCHAR *path)
{
    WinFileStat s = { false, 0, { 0, 0 } };
    HANDLE f = CreateFileW(path, 0 /* attributes only */,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return s;

    LARGE_INTEGER sz;
    if (GetFileSizeEx(f, &sz) && sz.QuadPart >= 0
        && GetFileTime(f, NULL, NULL, &s.mtime)) {
        s.exists = true;
        s.size = (size_t)sz.QuadPart;
    }
    CloseHandle(f);
    return s;
}

bool win_file_stat_equal(const WinFileStat *a, const WinFileStat *b)
{
    return a->exists == b->exists && a->size == b->size
        && a->mtime.dwLowDateTime == b->mtime.dwLowDateTime
        && a->mtime.dwHighDateTime == b->mtime.dwHighDateTime;
}