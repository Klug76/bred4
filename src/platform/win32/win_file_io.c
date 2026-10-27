#define _CRT_SECURE_NO_WARNINGS
#include "win_file_io.h"
#include "win_log.h"
#include <wchar.h>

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

bool win_file_write_parts(const WCHAR *path, const WinFilePart *parts,
                          size_t count)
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

    BOOL ok = TRUE;
    for (size_t i = 0; ok && i < count; i++) {
        const uint8_t *p = parts[i].bytes;
        size_t left = parts[i].len;
        if (left && !p) { ok = FALSE; break; }
        while (ok && left) {
            DWORD chunk = left > 0x40000000u ? 0x40000000u : (DWORD)left;
            DWORD written = 0;
            ok = WriteFile(f, p, chunk, &written, NULL);
            if (ok && written != chunk) ok = FALSE;
            p += chunk;
            left -= chunk;
        }
    }
    if (ok && !FlushFileBuffers(f)) {
        win_log(WIN_LOG_ERROR, "flush failed: %ls (err %lu)",
                path, GetLastError());
        ok = FALSE;
    }
    if (!ok)
        win_log(WIN_LOG_ERROR, "write failed: %ls (err %lu)",
                path, GetLastError());
    CloseHandle(f);
    return ok != FALSE;
}

bool win_file_write_bytes(const WCHAR *path, const uint8_t *bytes,
                          size_t len)
{
    WinFilePart part = { bytes, len };
    return win_file_write_parts(path, &part, 1);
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

bool win_path_canonical(const WCHAR *path, WCHAR out[MAX_PATH])
{
    out[0] = 0;
    if (!path || !path[0]) return true;

    WCHAR full[MAX_PATH];
    DWORD n = GetFullPathNameW(path, MAX_PATH, full, NULL);
    if (n == 0 || n >= MAX_PATH) return false;
    for (WCHAR *p = full; *p; p++)
        if (*p == L'/') *p = L'\\';

    HANDLE h = CreateFileW(full, 0,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        WCHAR fin[MAX_PATH];
        DWORD m = GetFinalPathNameByHandleW(h, fin, MAX_PATH,
                                            VOLUME_NAME_DOS);
        CloseHandle(h);
        if (m > 0 && m < MAX_PATH) {
            if (wcsncmp(fin, L"\\\\?\\UNC\\", 8) == 0) {
                int k = swprintf(out, MAX_PATH, L"\\\\%ls", fin + 8);
                if (k > 0 && k < MAX_PATH) return true;
            } else if (wcsncmp(fin, L"\\\\?\\", 4) == 0) {
                if (wcslen(fin + 4) < MAX_PATH) {
                    wcscpy(out, fin + 4);
                    return true;
                }
            } else if (wcslen(fin) < MAX_PATH) {
                wcscpy(out, fin);
                return true;
            }
        }
    }

    wcscpy(out, full);
    return true;
}

bool win_path_equal(const WCHAR *a, const WCHAR *b)
{
    WCHAR ca[MAX_PATH], cb[MAX_PATH];
    if (!win_path_canonical(a, ca) || !win_path_canonical(b, cb))
        return false;
    if (!ca[0] || !cb[0]) return ca[0] == cb[0];
    return CompareStringOrdinal(ca, -1, cb, -1, TRUE) == CSTR_EQUAL;
}
