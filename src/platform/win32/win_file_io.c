#define _CRT_SECURE_NO_WARNINGS
#include "win_file_io.h"
#include "win_log.h"
#include <wchar.h>

bool win_file_read_bytes(const WCHAR *path, uint8_t **out, size_t *out_len,
                         WinFileStat *out_stat, DWORD *out_err)
{
    *out = NULL;
    *out_len = 0;
    if (out_stat) *out_stat = (WinFileStat){ false, 0, { 0, 0 } };
    if (out_err) *out_err = 0;

    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        if (out_err) *out_err = GetLastError();
        return false;
    }

    LARGE_INTEGER sz = { 0 };
    if (!GetFileSizeEx(f, &sz)) {
        if (out_err) *out_err = GetLastError();
        CloseHandle(f);
        return false;
    }
    if (sz.QuadPart < 0
        || (unsigned long long)sz.QuadPart > BRD_MAX_FILE_SIZE) {
        if (out_err) *out_err = ERROR_FILE_TOO_LARGE;
        CloseHandle(f);
        return false;
    }

    uint8_t *buf = (uint8_t *)malloc((size_t)sz.QuadPart + 2);
    if (!buf) {
        if (out_err) *out_err = ERROR_NOT_ENOUGH_MEMORY;
        CloseHandle(f);
        return false;
    }
    DWORD got = 0;
    BOOL ok = ReadFile(f, buf, (DWORD)sz.QuadPart, &got, NULL);
    if (ok && got != (DWORD)sz.QuadPart) {
        ok = FALSE;
        SetLastError(ERROR_READ_FAULT);
    }
    if (!ok && out_err) *out_err = GetLastError();
    if (out_stat) {
        BY_HANDLE_FILE_INFORMATION fi;
        if (GetFileInformationByHandle(f, &fi)) {
            out_stat->exists = true;
            out_stat->size   = (size_t)sz.QuadPart;
            out_stat->mtime  = fi.ftLastWriteTime;
        }
    }
    CloseHandle(f);
    if (!ok) {
        free(buf);
        return false;
    }
    buf[sz.QuadPart]     = 0;
    buf[sz.QuadPart + 1] = 0;
    *out     = buf;
    *out_len = (size_t)sz.QuadPart;
    return true;
}

static bool write_parts_handle(HANDLE f, const WCHAR *path,
                               const WinFilePart *parts, size_t count)
{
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
    return ok != FALSE;
}

bool win_file_write_parts_direct(const WCHAR *path, const WinFilePart *parts,
                                 size_t count)
{
    /* TRUNCATE_EXISTING keeps the file object, so NTFS streams/MOTW of an
     * existing file survive; a NEW name has nothing to truncate — create it */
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
    bool ok = write_parts_handle(f, path, parts, count);
    CloseHandle(f);
    return ok;
}

bool win_file_write_bytes_direct(const WCHAR *path, const uint8_t *bytes,
                                 size_t len)
{
    WinFilePart part = { bytes, len };
    return win_file_write_parts_direct(path, &part, 1);
}

bool win_file_write_atomic(const WCHAR *path, const uint8_t *bytes,
                           size_t len)
{
    if (!path || !path[0]) return false;

    DWORD attrs = GetFileAttributesW(path);
    bool exists = attrs != INVALID_FILE_ATTRIBUTES;
    if (exists) {
        bool in_place = (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        if (!in_place) {
            HANDLE h = CreateFileW(path, 0,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE
                                   | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, NULL);
            if (h != INVALID_HANDLE_VALUE) {
                BY_HANDLE_FILE_INFORMATION fi;
                if (GetFileInformationByHandle(h, &fi)
                    && fi.nNumberOfLinks > 1)
                    in_place = true;
                CloseHandle(h);
            }
        }
        if (in_place) {
            /* a replacement is a new file object: the other names would
             * keep the old contents, a symlink would be replaced itself */
            win_log(WIN_LOG_INFO, "save: linked target, writing in place: %ls",
                    path);
            return win_file_write_bytes_direct(path, bytes, len);
        }
    }

    WCHAR tmp[MAX_PATH];
    DWORD tmp_err = 0;
    HANDLE f = INVALID_HANDLE_VALUE;
    DWORD pid = GetCurrentProcessId();
    ULONGLONG tick = GetTickCount64();
    /* A predictable "<path>.tmp" can be a real user file: CREATE_ALWAYS
     * would truncate it and the replace/move would consume it. The name
     * is unique per process/attempt and CREATE_NEW never touches an
     * existing file. */
    for (unsigned attempt = 0; attempt < 16; attempt++) {
        int k = swprintf(tmp, MAX_PATH, L"%ls.%lu.%I64u.%u.tmp", path,
                         (unsigned long)pid, tick, attempt);
        if (k <= 0 || k >= MAX_PATH) {
            win_log(WIN_LOG_WARN, "save: no room for a temp name, in place: %ls",
                    path);
            return win_file_write_bytes_direct(path, bytes, len);
        }
        f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                        FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) break;
        tmp_err = GetLastError();
        if (tmp_err != ERROR_FILE_EXISTS && tmp_err != ERROR_ALREADY_EXISTS)
            break;
    }
    if (f == INVALID_HANDLE_VALUE) {
        /* directory ACLs may forbid a sibling while the file itself is
         * writable: keep saving, just without the atomic swap. Any other
         * failure (sharing violation, disk full) must not fall back to a
         * non-atomic truncate of the target. */
        if (tmp_err == ERROR_ACCESS_DENIED) {
            win_log(WIN_LOG_WARN,
                    "save: temp open failed: %ls (err %lu), writing in place",
                    tmp, tmp_err);
            return win_file_write_bytes_direct(path, bytes, len);
        }
        win_log(WIN_LOG_ERROR, "save: temp open failed: %ls (err %lu)",
                tmp, tmp_err);
        return false;
    }
    WinFilePart part = { bytes, len };
    bool ok = write_parts_handle(f, tmp, &part, 1);
    CloseHandle(f);
    if (!ok) {
        DeleteFileW(tmp);
        return false;
    }

    if (exists) {
        /* metadata merge errors (ACLs, streams) must not fail the save;
         * the data is already on disk and the old contents are gone only
         * once the swap succeeds */
        if (!ReplaceFileW(path, tmp, NULL, REPLACEFILE_IGNORE_MERGE_ERRORS,
                          NULL, NULL)) {
            DWORD err = GetLastError();
            DeleteFileW(tmp);
            win_log(WIN_LOG_ERROR, "replace failed: %ls (err %lu)",
                    path, err);
            return false;
        }
        return true;
    }

    if (!MoveFileExW(tmp, path,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DWORD err = GetLastError();
        DeleteFileW(tmp);
        win_log(WIN_LOG_ERROR, "write move failed: %ls (err %lu)",
                path, err);
        return false;
    }
    return true;
}

bool win_file_stat_ex(const WCHAR *path, WinFileStat *out)
{
    WinFileStat s = { false, 0, { 0, 0 } };
    HANDLE f = CreateFileW(path, 0 /* attributes only */,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        *out = s;
        /* a missing file is a valid "does not exist" baseline; any other
         * error (sharing violation, access denied) is a failed stat */
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
    }

    bool ok = false;
    LARGE_INTEGER sz;
    if (GetFileSizeEx(f, &sz) && sz.QuadPart >= 0
        && GetFileTime(f, NULL, NULL, &s.mtime)) {
        s.exists = true;
        s.size = (size_t)sz.QuadPart;
        ok = true;
    }
    CloseHandle(f);
    *out = s;
    return ok;
}

WinFileStat win_file_stat(const WCHAR *path)
{
    WinFileStat s;
    win_file_stat_ex(path, &s);
    return s;
}

bool win_file_stat_equal(const WinFileStat *a, const WinFileStat *b)
{
    return a->exists == b->exists && a->size == b->size
        && a->mtime.dwLowDateTime == b->mtime.dwLowDateTime
        && a->mtime.dwHighDateTime == b->mtime.dwHighDateTime;
}

bool win_path_is_absolute_lexical(const WCHAR *path)
{
    if (!path || !path[0]) return false;

    if (path[0] == L'\\' && path[1] == L'\\') {
        if (path[2] == L'.' || path[2] == L'?') return false;
        const WCHAR *srv = path + 2;
        if (!*srv) return false;
        const WCHAR *share = wcschr(srv, L'\\');
        if (!share || share == srv) return false;
        return share[1] != 0 && share[1] != L'\\';
    }

    WCHAR c = path[0];
    bool letter = (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
    return letter && path[1] == L':'
        && (path[2] == L'\\' || path[2] == L'/');
}

bool win_path_lexical(const WCHAR *path, WCHAR out[MAX_PATH])
{
    out[0] = 0;
    if (!path || !path[0]) return true;

    WCHAR full[MAX_PATH];
    DWORD n = GetFullPathNameW(path, MAX_PATH, full, NULL);
    if (n == 0 || n >= MAX_PATH) return false;

    const WCHAR *src = full;
    size_t prefix = 0;
    if (wcsncmp(full, L"\\\\?\\UNC\\", 8) == 0) {
        src = full + 8;
        prefix = 2;
    } else if (wcsncmp(full, L"\\\\?\\", 4) == 0) {
        src = full + 4;
    }

    size_t o = 0;
    for (size_t i = 0; i < prefix; i++) out[o++] = L'\\';
    for (; *src; src++) {
        if (o + 1 >= MAX_PATH) return false;
        out[o++] = *src == L'/' ? L'\\' : *src;
    }
    out[o] = 0;
    return true;
}

static bool w_is_high_surrogate(WCHAR c)
{
    return c >= 0xD800 && c <= 0xDBFF;
}

static bool w_is_low_surrogate(WCHAR c)
{
    return c >= 0xDC00 && c <= 0xDFFF;
}

/* Root prefix: "X:\" or "\\server\share\". */
static size_t path_root_len(const WCHAR *path)
{
    size_t n = wcslen(path);
    if (n >= 3 && path[1] == L':' && path[2] == L'\\') return 3;
    if (n >= 2 && path[0] == L'\\' && path[1] == L'\\') {
        unsigned seps = 0;
        for (size_t i = 2; i < n; i++) {
            if (path[i] != L'\\') continue;
            if (++seps == 2) return i + 1;
        }
    }
    return 0;
}

void win_path_brief(const WCHAR *path, size_t max_chars, WCHAR out[MAX_PATH])
{
    out[0] = 0;
    if (!path || !path[0] || max_chars == 0) return;

    size_t n = wcslen(path);
    if (max_chars >= MAX_PATH) max_chars = MAX_PATH - 1;
    if (n <= max_chars) {
        wcscpy(out, path);
        return;
    }
    if (max_chars <= 3) {
        wmemcpy(out, path + (n - max_chars), max_chars);
        out[max_chars] = 0;
        return;
    }

    size_t root = path_root_len(path);

    const WCHAR *leaf = NULL;
    for (size_t i = n; i > root; i--) {
        if (path[i - 1] == L'\\') {
            leaf = path + i;
            break;
        }
    }
    if (!leaf && root < n) leaf = path + root;
    size_t leaf_len = leaf ? wcslen(leaf) : 0;

    size_t avail = max_chars - 4;
    size_t tail_start = leaf ? (size_t)(leaf - path) : n;
    size_t tail_len = n - tail_start;

    if (leaf_len > 0 && tail_len <= avail) {
        /* The tail may grow up to 60% of the budget, never below the
         * leaf; the rest goes to the head, which ends inside a dropped
         * directory when the budget does not reach its start. */
        size_t tail_target = avail * 3 / 5;
        if (tail_target > tail_len) {
            for (size_t i = tail_start; i > root; i--) {
                if (path[i - 1] != L'\\') continue;
                size_t start = i;
                if (n - start > tail_target) break;
                tail_start = start;
                tail_len = n - start;
            }
        }
        size_t head = avail - tail_len;
        if (head > 0 && head < n && w_is_low_surrogate(path[head])
            && w_is_high_surrogate(path[head - 1]))
            head--;
        wmemcpy(out, path, head);
        out[head] = L'.';
        out[head + 1] = L'.';
        out[head + 2] = L'.';
        out[head + 3] = L'\\';
        wmemcpy(out + head + 4, path + tail_start, tail_len + 1);
        return;
    }

    /* The leaf alone does not fit: keep the root and the end of the
     * leaf, so the extension survives. */
    if (root > 0 && root + 4 < max_chars && leaf && leaf_len > 0) {
        size_t keep = max_chars - root - 4;
        size_t cut = leaf_len - keep;
        if (cut > 0 && cut < leaf_len && w_is_low_surrogate(leaf[cut])
            && w_is_high_surrogate(leaf[cut - 1]))
            cut++;
        wmemcpy(out, path, root);
        out[root] = L'.';
        out[root + 1] = L'.';
        out[root + 2] = L'.';
        out[root + 3] = L'\\';
        wmemcpy(out + root + 4, leaf + cut, leaf_len - cut + 1);
        return;
    }

    size_t keep = max_chars - 3;
    size_t cut = n - keep;
    if (cut > 0 && cut < n && w_is_low_surrogate(path[cut])
        && w_is_high_surrogate(path[cut - 1]))
        cut++;
    wmemcpy(out, L"...", 3);
    wmemcpy(out + 3, path + cut, n - cut + 1);
}

bool win_path_canonical(const WCHAR *path, WCHAR out[MAX_PATH])
{
    out[0] = 0;
    if (!path || !path[0]) return true;

    WCHAR full[MAX_PATH];
    if (!win_path_lexical(path, full)) return false;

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

bool win_path_equal_canonical(const WCHAR *a, const WCHAR *b)
{
    WCHAR ca[MAX_PATH], cb[MAX_PATH];
    if (!win_path_canonical(a, ca) || !win_path_canonical(b, cb))
        return false;
    if (!ca[0] || !cb[0]) return ca[0] == cb[0];
    return CompareStringOrdinal(ca, -1, cb, -1, TRUE) == CSTR_EQUAL;
}

WinPathMedia win_path_media_class(const WCHAR *path)
{
    if (!path || !path[0]) return WIN_PATH_MEDIA_OTHER;
    if (path[0] == L'\\' && path[1] == L'\\') return WIN_PATH_MEDIA_REMOTE;

    bool letter = (path[0] >= L'A' && path[0] <= L'Z')
               || (path[0] >= L'a' && path[0] <= L'z');
    if (!letter || path[1] != L':') return WIN_PATH_MEDIA_OTHER;

    WCHAR root[4] = { path[0], L':', L'\\', 0 };
    switch (GetDriveTypeW(root)) {
    case DRIVE_FIXED:     return WIN_PATH_MEDIA_FIXED;
    case DRIVE_REMOVABLE: return WIN_PATH_MEDIA_REMOVABLE;
    case DRIVE_REMOTE:    return WIN_PATH_MEDIA_REMOTE;
    case DRIVE_RAMDISK:   return WIN_PATH_MEDIA_RAMDISK;
    default:              return WIN_PATH_MEDIA_OTHER;
    }
}

bool win_path_media_store_allowed(const WCHAR *path)
{
    WinPathMedia media = win_path_media_class(path);
    return media == WIN_PATH_MEDIA_FIXED || media == WIN_PATH_MEDIA_RAMDISK;
}
