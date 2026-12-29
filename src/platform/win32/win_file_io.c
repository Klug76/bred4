#define _CRT_SECURE_NO_WARNINGS
#include "win_file_io.h"
#include "win_log.h"
#include <aclapi.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <winver.h>

bool win_open_url(const WCHAR *url)
{
    if (!url) return false;
    size_t len = wcslen(url);
    if (len < 9 || len >= 2048) return false;
    if (wcsncmp(url, L"https://", 8) != 0) return false;
    for (size_t i = 0; i < len; i++) {
        WCHAR c = url[i];
        if (c < 0x20 || c == 0x7F) return false;
    }
    HINSTANCE r = ShellExecuteW(NULL, L"open", url, NULL, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)r <= 32) {
        win_log(WIN_LOG_WARN, "open_url: ShellExecuteW failed (%d)",
                (int)(INT_PTR)r);
        return false;
    }
    return true;
}

static uint64_t filetime_u64(const FILETIME *ft)
{
    ULARGE_INTEGER u;
    u.LowPart  = ft->dwLowDateTime;
    u.HighPart = ft->dwHighDateTime;
    return u.QuadPart;
}

static void replace_suffix(WCHAR *out, size_t cap)
{
    ULONGLONG t = GetTickCount64();
    swprintf_s(out, cap, L"%08lx%04x", (unsigned long)(t & 0xFFFFFFFFu),
               (unsigned)(GetCurrentProcessId() & 0xFFFFu));
}

static WinFileVersionHook s_version_hook;
static WinFileMoveHook s_move_hook;
static WinFileRebootDeleteHook s_reboot_delete_hook;
static DWORD s_old_delete_fail;

void win_file_debug_set_version_hook(WinFileVersionHook hook)
{
    s_version_hook = hook;
}

void win_file_debug_set_move_hook(WinFileMoveHook hook)
{
    s_move_hook = hook;
}

void win_file_debug_set_reboot_delete_hook(WinFileRebootDeleteHook hook)
{
    s_reboot_delete_hook = hook;
}

void win_file_debug_set_old_delete_fail(DWORD err)
{
    s_old_delete_fail = err;
}

bool win_file_version(const WCHAR *path, BrdUpdateVersion *out)
{
    if (!path || !out) return false;
    if (s_version_hook) return s_version_hook(path, out);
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

static void update_move(const WCHAR *from, const WCHAR *to, bool *ok)
{
    if (s_move_hook) {
        DWORD err = 0;
        *ok = s_move_hook(from, to, &err) != FALSE;
        if (!*ok) SetLastError(err ? err : ERROR_GEN_FAILURE);
        return;
    }
    *ok = MoveFileExW(from, to, 0) != FALSE;
}

static bool target_present(const WCHAR *path)
{
    const DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES
        && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static void sweep_kind(const WCHAR *path, const WCHAR *kind, bool age_gate)
{
    if (!path || !target_present(path)) return;
    WCHAR pattern[MAX_PATH];
    if (swprintf_s(pattern, ARRAYSIZE(pattern), L"%ls.%ls-*", path, kind) < 0)
        return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    WCHAR dir[MAX_PATH];
    WCHAR *slash = wcsrchr(path, L'\\');
    if (!slash || swprintf_s(dir, ARRAYSIZE(dir), L"%.*ls",
                             (int)(slash - path), path) < 0) {
        FindClose(h);
        return;
    }
    FILETIME now_ft;
    GetSystemTimeAsFileTime(&now_ft);
    const uint64_t now = filetime_u64(&now_ft);
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (age_gate
            && filetime_u64(&fd.ftLastWriteTime) + 36000000000ull > now)
            continue;
        WCHAR full[MAX_PATH];
        if (swprintf_s(full, ARRAYSIZE(full), L"%ls\\%ls", dir, fd.cFileName)
            > 0)
            DeleteFileW(full);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

/* Caller holds "<path>.update.lock": no other install can be mid-swap. The
 * target must still exist, or the sibling may be the only copy of the image. */
static void update_sweep_unlocked(const WCHAR *path)
{
    sweep_kind(path, L"old", false);
    sweep_kind(path, L"new", true);
}

void win_file_cleanup_update_files(const WCHAR *path)
{
    if (!path || !path[0]) return;
    WCHAR lock_path[MAX_PATH];
    if (swprintf_s(lock_path, ARRAYSIZE(lock_path), L"%ls.update.lock", path)
        < 0)
        return;
    HANDLE lock = CreateFileW(lock_path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                              FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
                              NULL);
    if (lock == INVALID_HANDLE_VALUE) return;
    update_sweep_unlocked(path);
    CloseHandle(lock);
}

static bool schedule_reboot_delete(const WCHAR *path, DWORD *out_err)
{
    DWORD err = 0;
    BOOL ok;
    if (s_reboot_delete_hook) {
        ok = s_reboot_delete_hook(path, MOVEFILE_DELAY_UNTIL_REBOOT, &err);
    } else {
        SetLastError(0);
        ok = MoveFileExW(path, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
        if (!ok) err = GetLastError();
    }
    if (ok) err = 0;
    else if (!err) err = ERROR_GEN_FAILURE;
    if (out_err) *out_err = err;
    return ok != FALSE;
}

bool win_file_replace_exe(const WCHAR *path, const uint8_t *bytes, size_t len,
                          const BrdUpdateVersion *expected, DWORD *out_err)
{
    if (out_err) *out_err = 0;
    if (!path || (!bytes && len != 0)) return false;

    WCHAR lock_path[MAX_PATH];
    WCHAR new_path[MAX_PATH];
    WCHAR old_path[MAX_PATH];
    WCHAR suffix[16];
    HANDLE lock = INVALID_HANDLE_VALUE;
    bool new_written = false;
    bool keep_new = false;
    DWORD err = ERROR_SUCCESS;

    if (swprintf_s(lock_path, ARRAYSIZE(lock_path), L"%ls.update.lock", path) < 0)
        goto too_long;

    ULONGLONG deadline = GetTickCount64() + 5000;
    for (;;) {
        lock = CreateFileW(lock_path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
                           NULL);
        if (lock != INVALID_HANDLE_VALUE) break;
        err = GetLastError();
        if (err != ERROR_FILE_EXISTS && err != ERROR_ALREADY_EXISTS) goto fail;
        if (GetTickCount64() >= deadline) {
            err = ERROR_BUSY;
            goto fail;
        }
        Sleep(100);
    }
    update_sweep_unlocked(path);

    replace_suffix(suffix, ARRAYSIZE(suffix));
    if (swprintf_s(new_path, ARRAYSIZE(new_path), L"%ls.new-%ls", path, suffix)
        < 0)
        goto too_long;
    HANDLE nf = CreateFileW(new_path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL, NULL);
    if (nf == INVALID_HANDLE_VALUE) {
        err = GetLastError();
        goto fail;
    }
    size_t off = 0;
    while (off < len) {
        size_t left = len - off;
        DWORD chunk = left > 0x100000u ? 0x100000u : (DWORD)left;
        DWORD written = 0;
        if (!WriteFile(nf, bytes + off, chunk, &written, NULL)) {
            err = GetLastError();
            break;
        }
        if (written == 0) {
            err = ERROR_WRITE_FAULT;
            break;
        }
        off += written;
    }
    if (err == ERROR_SUCCESS && !FlushFileBuffers(nf)) err = GetLastError();
    CloseHandle(nf);
    if (err != ERROR_SUCCESS) {
        DeleteFileW(new_path);
        goto fail;
    }
    new_written = true;

    if (expected) {
        BrdUpdateVersion got;
        if (expected->suffix || !win_file_version(new_path, &got)
            || got.major != expected->major
            || got.minor != expected->minor
            || got.patch != expected->patch) {
            err = ERROR_INVALID_DATA;
            goto fail;
        }
        /* another window may have installed a newer version while this one
         * was downloading; re-check the target under the install lock */
        if (target_present(path)) {
            BrdUpdateVersion cur;
            if (!win_file_version(path, &cur)
                || brd_update_version_compare(*expected, cur) <= 0) {
                win_log(WIN_LOG_WARN,
                        "update: target is newer or has no readable version: "
                        "%ls", path);
                err = WIN_FILE_E_NOT_NEWER;
                goto fail;
            }
        }
    }

    replace_suffix(suffix, ARRAYSIZE(suffix));
    if (swprintf_s(old_path, ARRAYSIZE(old_path), L"%ls.old-%ls", path, suffix)
        < 0)
        goto too_long;
    bool moved = false;
    update_move(path, old_path, &moved);
    if (!moved) {
        err = GetLastError();
        goto fail;
    }
    update_move(new_path, path, &moved);
    if (!moved) {
        const DWORD move_err = GetLastError();
        bool rolled_back = false;
        update_move(old_path, path, &rolled_back);
        if (!rolled_back) {
            keep_new = true;
            err = WIN_FILE_E_ROLLBACK_KEPT;
            win_log(WIN_LOG_ERROR,
                    "update: swap failed (move %lu) and rollback failed "
                    "(%lu); verified copy kept: %ls",
                    (unsigned long)move_err, (unsigned long)GetLastError(),
                    new_path);
            goto fail;
        }
        err = move_err;
        goto fail;
    }
    new_written = false;
    BOOL old_deleted = FALSE;
    DWORD reason = 0;
    if (s_old_delete_fail) {
        reason = s_old_delete_fail;
    } else {
        old_deleted = DeleteFileW(old_path);
        if (!old_deleted) reason = GetLastError();
    }
    if (!old_deleted) {
        DWORD sched_err = 0;
        if (schedule_reboot_delete(old_path, &sched_err)) {
            win_log(WIN_LOG_INFO, "update: scheduled reboot delete: %ls",
                    old_path);
        } else {
            win_log(WIN_LOG_DEBUG,
                    "update: reboot delete schedule failed (%lu, delete %lu): %ls",
                    (unsigned long)sched_err, (unsigned long)reason, old_path);
        }
    }
    CloseHandle(lock);
    return true;

too_long:
    err = ERROR_INSUFFICIENT_BUFFER;
fail:
    if (new_written && !keep_new) DeleteFileW(new_path);
    if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
    if (out_err) *out_err = err;
    return false;
}

bool win_file_read_bytes_capped(const WCHAR *path, size_t max_len,
                                uint8_t **out, size_t *out_len,
                                WinFileStat *out_stat, DWORD *out_err)
{
    *out = NULL;
    *out_len = 0;
    if (out_stat) *out_stat = (WinFileStat){ false, 0, { 0, 0 } };
    if (out_err) *out_err = 0;

    HANDLE f = CreateFileW(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL,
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
        || (unsigned long long)sz.QuadPart > (unsigned long long)max_len
        || (uint64_t)sz.QuadPart > UINT32_MAX
        || (uint64_t)sz.QuadPart > SIZE_MAX - 2u) {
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
            out_stat->exists   = true;
            out_stat->size     = (size_t)sz.QuadPart;
            out_stat->mtime    = fi.ftLastWriteTime;
            out_stat->volume   = fi.dwVolumeSerialNumber;
            out_stat->index    = ((uint64_t)fi.nFileIndexHigh << 32)
                               | (uint64_t)fi.nFileIndexLow;
            out_stat->identity = true;
            const WinPathMedia media = win_path_media_class(path);
            out_stat->strict_ok = media == WIN_PATH_MEDIA_FIXED
                               || media == WIN_PATH_MEDIA_RAMDISK;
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

bool win_file_read_bytes(const WCHAR *path, uint8_t **out, size_t *out_len,
                         WinFileStat *out_stat, DWORD *out_err)
{
    return win_file_read_bytes_capped(path, BRD_MAX_FILE_SIZE, out, out_len,
                                      out_stat, out_err);
}

static bool file_dir_exists(const WCHAR *path)
{
    DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES
           && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static size_t file_path_root_len(const WCHAR *p)
{
    if ((p[0] == L'\\' || p[0] == L'/') && p[1] == p[0]) {
        if (p[2] == L'?' && (p[3] == L'\\' || p[3] == L'/')) {
            const WCHAR *q = p + 4;
            if (wcsncmp(q, L"UNC\\", 4) == 0) q += 4;
            else if (((q[0] >= L'A' && q[0] <= L'Z')
                      || (q[0] >= L'a' && q[0] <= L'z'))
                     && q[1] == L':'
                     && (q[2] == L'\\' || q[2] == L'/'))
                return (size_t)(q + 3 - p);
            else
                return (size_t)(q - p);
            while (*q && *q != L'\\' && *q != L'/') q++;
            if (*q) q++;
            while (*q && *q != L'\\' && *q != L'/') q++;
            return *q ? (size_t)(q + 1 - p) : (size_t)(q - p);
        }
        const WCHAR *q = p + 2;
        while (*q && *q != L'\\' && *q != L'/') q++;
        if (*q) q++;
        while (*q && *q != L'\\' && *q != L'/') q++;
        return *q ? (size_t)(q + 1 - p) : (size_t)(q - p);
    }
    if (((p[0] >= L'A' && p[0] <= L'Z')
         || (p[0] >= L'a' && p[0] <= L'z'))
        && p[1] == L':')
        return (p[2] == L'\\' || p[2] == L'/') ? 3 : 2;
    if (p[0] == L'\\' || p[0] == L'/') return 1;
    return 0;
}

static bool file_make_dir_tree(WCHAR *path, size_t root_len)
{
    if (file_dir_exists(path)) return true;
    if (CreateDirectoryW(path, NULL)) return true;
    DWORD err = GetLastError();
    if (err == ERROR_ALREADY_EXISTS) return file_dir_exists(path);
    if (err != ERROR_PATH_NOT_FOUND) return false;
    WCHAR *cut = NULL;
    for (WCHAR *p = path + root_len; *p; p++)
        if (*p == L'\\' || *p == L'/') cut = p;
    if (!cut || cut == path) return false;
    WCHAR sep = *cut;
    *cut = 0;
    bool ok = file_make_dir_tree(path, root_len);
    *cut = sep;
    if (!ok) return false;
    if (CreateDirectoryW(path, NULL)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS && file_dir_exists(path);
}

bool win_file_dir_ensure(const WCHAR *dir)
{
    if (!dir || !dir[0]) return false;
    size_t len = wcslen(dir);
    if (len >= MAX_PATH) return false;
    WCHAR tmp[MAX_PATH];
    memcpy(tmp, dir, (len + 1) * sizeof(WCHAR));
    while (len > 1 && (tmp[len - 1] == L'\\' || tmp[len - 1] == L'/')) {
        size_t root = file_path_root_len(tmp);
        if (len <= root) break;
        tmp[--len] = 0;
    }
    size_t root = file_path_root_len(tmp);
    if (root > len) return false;
    return file_make_dir_tree(tmp, root);
}

static void file_err_set(DWORD *out_err, DWORD err)
{
    if (out_err && *out_err == 0)
        *out_err = err ? err : ERROR_GEN_FAILURE;
}

/* ── temp names and the stale-temp sweep ───────────────────────────── */

static int join_dir_name(WCHAR *out, size_t cap, const WCHAR *dir,
                         const WCHAR *name)
{
    const size_t n = wcslen(dir);
    const WCHAR *sep = (n && (dir[n - 1] == L'\\' || dir[n - 1] == L'/'))
                     ? L"" : L"\\";
    /* swprintf_s would trip the invalid-parameter handler on truncation */
    return swprintf(out, cap, L"%ls%ls%ls", dir, sep, name);
}

static bool file_parent_dir(const WCHAR *path, WCHAR out[MAX_PATH])
{
    if (!path || !path[0]) return false;
    const size_t len = wcslen(path);
    if (len >= MAX_PATH) return false;
    memcpy(out, path, (len + 1) * sizeof(WCHAR));
    WCHAR *slash = NULL;
    for (WCHAR *p = out; *p; p++)
        if (*p == L'\\' || *p == L'/') slash = p;
    if (!slash) return false;
    const size_t root = file_path_root_len(out);
    const size_t cut = (size_t)(slash - out);
    if (cut + 1 == root) {
        out[root] = 0;
    } else if (cut < root) {
        return false;
    } else {
        *slash = 0;
    }
    return out[0] != 0;
}

static const WCHAR *file_leaf(const WCHAR *path)
{
    const WCHAR *leaf = path;
    for (const WCHAR *p = path; *p; p++)
        if (*p == L'\\' || *p == L'/') leaf = p + 1;
    return leaf;
}

/* "<path>.<pid>.<tick>.<attempt>.tmp" is unique per attempt; near MAX_PATH a
 * deterministic "<dir>\\.b4<leaf>.tmp" sibling keeps the save atomic (it fits
 * while the target path stays within MAX_PATH - 7). False when neither fits:
 * the caller then writes in place (document save) or refuses (print/verified
 * save). */
static bool temp_name_build(const WCHAR *path, unsigned attempt,
                            WCHAR out[MAX_PATH], bool *out_fixed)
{
    if (out_fixed) *out_fixed = false;
    const DWORD pid = GetCurrentProcessId();
    const ULONGLONG tick = GetTickCount64();
    int k = swprintf(out, MAX_PATH, L"%ls.%lu.%I64u.%u.tmp", path,
                     (unsigned long)pid, tick, attempt);
    if (k > 0 && k < MAX_PATH)
        return true;

    WCHAR dir[MAX_PATH];
    if (!file_parent_dir(path, dir)) return false;
    const WCHAR *leaf = file_leaf(path);
    if (!leaf[0]) return false;
    WCHAR name[MAX_PATH];
    k = swprintf(name, MAX_PATH, L".b4%ls.tmp", leaf);
    if (k <= 0 || k >= MAX_PATH) return false;
    k = join_dir_name(out, MAX_PATH, dir, name);
    if (k <= 0 || k >= MAX_PATH) return false;
    if (out_fixed) *out_fixed = true;
    return true;
}

bool win_file_temp_name_debug(const WCHAR *path, unsigned attempt,
                              WCHAR out[MAX_PATH], bool *out_fixed)
{
    if (!path || !out) return false;
    out[0] = 0;
    return temp_name_build(path, attempt, out, out_fixed);
}

#define TEMP_AGE_100NS (24ull * 60ull * 60ull * 10ull * 1000000ull)
#define TEMP_SWEEP_MAX_MATCHES 128u
#define TEMP_SWEEP_CACHE 8u

/* Called from the UI thread only: the memo keeps repeated saves of the same
 * document from rescanning its directory. A full cache stops remembering. */
static WCHAR g_temp_swept[TEMP_SWEEP_CACHE][MAX_PATH];
static size_t g_temp_swept_count;

static bool temp_sweep_first_time(const WCHAR *path)
{
    for (size_t i = 0; i < g_temp_swept_count; i++)
        if (_wcsicmp(g_temp_swept[i], path) == 0) return false;
    if (g_temp_swept_count < TEMP_SWEEP_CACHE) {
        wcscpy_s(g_temp_swept[g_temp_swept_count], MAX_PATH, path);
        g_temp_swept_count++;
    }
    return true;
}

static bool temp_name_digits(const WCHAR **p, size_t minn, size_t maxn)
{
    const WCHAR *s = *p;
    size_t n = 0;
    while (s[n] >= L'0' && s[n] <= L'9') n++;
    if (n < minn || n > maxn) return false;
    *p = s + n;
    return true;
}

/* The generated long name: <leaf>.<digits>.<digits>.<digits>.tmp */
static bool temp_name_is_long(const WCHAR *name, const WCHAR *leaf)
{
    const size_t leaf_len = wcslen(leaf);
    if (!leaf_len || _wcsnicmp(name, leaf, leaf_len) != 0) return false;
    const WCHAR *p = name + leaf_len;
    if (*p != L'.') return false;
    p++;
    if (!temp_name_digits(&p, 1, 10) || *p++ != L'.') return false;
    if (!temp_name_digits(&p, 1, 20) || *p++ != L'.') return false;
    if (!temp_name_digits(&p, 1, 2)) return false;
    return _wcsicmp(p, L".tmp") == 0;
}

static bool temp_name_is_fixed(const WCHAR *name, const WCHAR *leaf)
{
    WCHAR want[MAX_PATH];
    int k = swprintf(want, MAX_PATH, L".b4%ls.tmp", leaf);
    if (k <= 0 || k >= MAX_PATH) return false;
    return _wcsicmp(name, want) == 0;
}

enum { TEMP_NAME_LONG = 0, TEMP_NAME_FIXED = 1 };

static void temp_sweep_mask(const WCHAR *pattern, const WCHAR *dir,
                            const WCHAR *leaf, int kind, uint64_t now)
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    unsigned seen = 0;
    unsigned deleted = 0;
    do {
        if (++seen > TEMP_SWEEP_MAX_MATCHES) break;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const bool known = kind == TEMP_NAME_LONG
            ? temp_name_is_long(fd.cFileName, leaf)
            : temp_name_is_fixed(fd.cFileName, leaf);
        if (!known) continue;
        if (filetime_u64(&fd.ftLastWriteTime) + TEMP_AGE_100NS > now) continue;
        WCHAR full[MAX_PATH];
        if (join_dir_name(full, MAX_PATH, dir, fd.cFileName) > 0
            && DeleteFileW(full))
            deleted++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (deleted)
        win_log(WIN_LOG_INFO, "save: removed %u stale temp file(s) in %ls",
                deleted, dir);
}

static void backup_sweep_mask(const WCHAR *pattern, const WCHAR *dir,
                              const WCHAR *leaf, uint64_t now);

void win_file_cleanup_temps(const WCHAR *path)
{
    if (!path || !path[0]) return;
    const WinPathMedia media = win_path_media_class(path);
    if (media != WIN_PATH_MEDIA_FIXED && media != WIN_PATH_MEDIA_RAMDISK)
        return;

    WCHAR dir[MAX_PATH];
    if (!file_parent_dir(path, dir)) return;
    const DWORD attrs = GetFileAttributesW(dir);
    if (attrs == INVALID_FILE_ATTRIBUTES
        || (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0
        || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
        return;

    const WCHAR *leaf = file_leaf(path);
    if (!leaf[0]) return;
    if (!temp_sweep_first_time(path)) return;

    FILETIME now_ft;
    GetSystemTimeAsFileTime(&now_ft);
    const uint64_t now = filetime_u64(&now_ft);

    WCHAR pattern[MAX_PATH];
    int k = swprintf(pattern, MAX_PATH, L"%ls.*.tmp", path);
    if (k > 0 && k < MAX_PATH)
        temp_sweep_mask(pattern, dir, leaf, TEMP_NAME_LONG, now);
    WCHAR fixed_name[MAX_PATH];
    k = swprintf(fixed_name, MAX_PATH, L".b4%ls.tmp", leaf);
    if (k > 0 && k < MAX_PATH
        && join_dir_name(pattern, MAX_PATH, dir, fixed_name) > 0)
        temp_sweep_mask(pattern, dir, leaf, TEMP_NAME_FIXED, now);

    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
        k = swprintf(pattern, MAX_PATH, L"%ls.bk????????", path);
        if (k > 0 && k < MAX_PATH)
            backup_sweep_mask(pattern, dir, leaf, now);
    }
}

/* ── in-place save safety copy ─────────────────────────────────────── */

#define BACKUP_AGE_100NS (36000000000ull)

/* A self-relative copy of the target's DACL for the replacement object. */
static PSECURITY_DESCRIPTOR target_dacl_sa(const WCHAR *path,
                                           SECURITY_ATTRIBUTES *sa)
{
    if (!path || !sa) return NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    if (GetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT,
                              DACL_SECURITY_INFORMATION, NULL, NULL, NULL,
                              NULL, &sd) != ERROR_SUCCESS || !sd)
        return NULL;
    sa->nLength = sizeof *sa;
    sa->lpSecurityDescriptor = sd;
    sa->bInheritHandle = FALSE;
    return sd;
}

static bool copy_handle_contents(HANDLE src, HANDLE dst, DWORD *out_err)
{
    uint8_t buf[65536];
    for (;;) {
        DWORD rd = 0;
        if (!ReadFile(src, buf, (DWORD)sizeof buf, &rd, NULL)
            || rd > sizeof buf) {
            if (out_err) *out_err = GetLastError() ? GetLastError()
                                                   : ERROR_READ_FAULT;
            return false;
        }
        if (rd == 0) return true;
        DWORD off = 0;
        while (off < rd) {
            DWORD wr = 0;
            if (!WriteFile(dst, buf + off, rd - off, &wr, NULL) || wr == 0) {
                if (out_err)
                    *out_err = GetLastError() ? GetLastError()
                                              : ERROR_WRITE_FAULT;
                return false;
            }
            off += wr;
        }
    }
}

static bool backup_path_for(const WCHAR *path, unsigned attempt,
                            WCHAR out[MAX_PATH])
{
    static const WCHAR hex[] = L"0123456789abcdef";
    ULONGLONG t = GetTickCount64()
                ^ ((ULONGLONG)GetCurrentProcessId() << 24) ^ attempt;
    for (int i = 0; i < 8; i++)
        t = t * 6364136223846793005ull + 1442695040888963407ull;
    WCHAR suffix[9];
    ULONGLONG v = t;
    for (int i = 0; i < 8; i++) {
        suffix[i] = hex[v & 0xF];
        v >>= 4;
    }
    suffix[8] = 0;
    int k = swprintf(out, MAX_PATH, L"%ls.bk%ls", path, suffix);
    return k > 0 && k < MAX_PATH;
}

static bool backup_name_is(const WCHAR *name, const WCHAR *leaf)
{
    const size_t ll = wcslen(leaf);
    if (!ll || _wcsnicmp(name, leaf, ll) != 0) return false;
    const WCHAR *p = name + ll;
    if (_wcsnicmp(p, L".bk", 3) != 0) return false;
    p += 3;
    if (wcslen(p) != 8) return false;
    for (int i = 0; i < 8; i++)
        if (!((p[i] >= L'0' && p[i] <= L'9')
              || (p[i] >= L'a' && p[i] <= L'f')))
            return false;
    return true;
}

static void backup_sweep_mask(const WCHAR *pattern, const WCHAR *dir,
                              const WCHAR *leaf, uint64_t now)
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    unsigned seen = 0;
    unsigned deleted = 0;
    do {
        if (++seen > TEMP_SWEEP_MAX_MATCHES) break;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (!backup_name_is(fd.cFileName, leaf)) continue;
        if (filetime_u64(&fd.ftLastWriteTime) + BACKUP_AGE_100NS > now)
            continue;
        WCHAR full[MAX_PATH];
        if (join_dir_name(full, MAX_PATH, dir, fd.cFileName) > 0
            && DeleteFileW(full))
            deleted++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (deleted)
        win_log(WIN_LOG_INFO,
                "save: removed %u stale safety copy(ies) in %ls", deleted,
                dir);
}

typedef struct {
    bool     created;
    WCHAR    path[MAX_PATH];
    FILETIME mtime;
    FILETIME ctime;
} InPlaceBackup;

static bool backup_capture(const WCHAR *path, InPlaceBackup *bk)
{
    memset(bk, 0, sizeof *bk);
    HANDLE src = CreateFileW(path, GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE
                             | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, NULL);
    if (src == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION fi;
    if (GetFileInformationByHandle(src, &fi)) {
        bk->mtime = fi.ftLastWriteTime;
        bk->ctime = fi.ftCreationTime;
    }

    HANDLE dst = INVALID_HANDLE_VALUE;
    for (unsigned attempt = 0; attempt < 8 && dst == INVALID_HANDLE_VALUE;
         attempt++) {
        WCHAR cand[MAX_PATH];
        if (!backup_path_for(path, attempt, cand)) break;
        SECURITY_ATTRIBUTES sa;
        PSECURITY_DESCRIPTOR sd = target_dacl_sa(path, &sa);
        dst = CreateFileW(cand, GENERIC_WRITE, 0, sd ? &sa : NULL, CREATE_NEW,
                          FILE_ATTRIBUTE_NORMAL, NULL);
        if (sd) LocalFree(sd);
        if (dst != INVALID_HANDLE_VALUE)
            wcscpy_s(bk->path, ARRAYSIZE(bk->path), cand);
    }
    if (dst == INVALID_HANDLE_VALUE) {
        CloseHandle(src);
        return false;
    }

    DWORD err = 0;
    bool ok = copy_handle_contents(src, dst, &err);
    if (ok && !FlushFileBuffers(dst)) ok = false;
    CloseHandle(dst);
    CloseHandle(src);
    if (!ok) {
        DeleteFileW(bk->path);
        bk->path[0] = 0;
        return false;
    }
    bk->created = true;
    return true;
}

static bool backup_restore(const WCHAR *path, InPlaceBackup *bk,
                           DWORD *out_err)
{
    if (out_err) *out_err = 0;
    HANDLE src = CreateFileW(bk->path, GENERIC_READ, FILE_SHARE_READ, NULL,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (src == INVALID_HANDLE_VALUE) {
        if (out_err) *out_err = GetLastError();
        return false;
    }
    HANDLE dst = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (dst == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        CloseHandle(src);
        if (out_err) *out_err = err;
        return false;
    }
    DWORD err = 0;
    bool ok = copy_handle_contents(src, dst, &err);
    if (ok && !SetEndOfFile(dst)) {
        err = GetLastError();
        ok = false;
    }
    if (ok && !FlushFileBuffers(dst)) {
        err = GetLastError();
        ok = false;
    }
    CloseHandle(dst);
    CloseHandle(src);
    if (ok) {
        HANDLE ah = CreateFileW(path, FILE_WRITE_ATTRIBUTES,
                                FILE_SHARE_READ | FILE_SHARE_WRITE
                                | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, NULL);
        if (ah != INVALID_HANDLE_VALUE) {
            SetFileTime(ah, &bk->ctime, NULL, &bk->mtime);
            CloseHandle(ah);
        }
    }
    if (!ok) {
        if (out_err) *out_err = err ? err : ERROR_WRITE_FAULT;
        return false;
    }
    return true;
}

static void inplace_backup_begin(const WCHAR *path, InPlaceBackup *bk)
{
    memset(bk, 0, sizeof *bk);
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return;
    if (!backup_capture(path, bk))
        win_log(WIN_LOG_WARN,
                "write: no safety copy for in-place save: %ls", path);
}

static void inplace_backup_finish(const WCHAR *path, InPlaceBackup *bk,
                                  bool ok)
{
    if (!bk->created) return;
    if (ok) {
        DeleteFileW(bk->path);
        return;
    }
    DWORD rerr = 0;
    if (backup_restore(path, bk, &rerr))
        DeleteFileW(bk->path);
    else
        win_log(WIN_LOG_ERROR,
                "write: restore failed (err %lu), safety copy kept: %ls",
                (unsigned long)rerr, bk->path);
}

static int s_write_fail_after = -1;

void win_file_debug_set_write_fail_after(int writes)
{
    s_write_fail_after = writes;
}

static bool write_parts_handle(HANDLE f, const WCHAR *path,
                               const WinFilePart *parts, size_t count,
                               DWORD *out_err)
{
    BOOL ok = TRUE;
    DWORD err = 0;
    for (size_t i = 0; ok && i < count; i++) {
        const uint8_t *p = parts[i].bytes;
        size_t left = parts[i].len;
        if (left && !p) {
            err = ERROR_INVALID_PARAMETER;
            win_log(WIN_LOG_ERROR, "write failed: %ls (err %lu)",
                    path, (unsigned long)err);
            ok = FALSE;
            break;
        }
        while (ok && left) {
            DWORD chunk = left > 0x40000000u ? 0x40000000u : (DWORD)left;
            if (s_write_fail_after == 0) {
                ok = FALSE;
                err = ERROR_WRITE_FAULT;
                win_log(WIN_LOG_ERROR, "write failed: %ls (err %lu)",
                        path, (unsigned long)err);
                break;
            }
            DWORD written = 0;
            ok = WriteFile(f, p, chunk, &written, NULL);
            if (!ok) {
                err = GetLastError();
                win_log(WIN_LOG_ERROR, "write failed: %ls (err %lu)",
                        path, (unsigned long)err);
                break;
            }
            if (written == 0) {
                ok = FALSE;
                err = ERROR_WRITE_FAULT;
                win_log(WIN_LOG_ERROR, "write failed: %ls (err %lu)",
                        path, (unsigned long)err);
                break;
            }
            if (s_write_fail_after > 0) s_write_fail_after--;
            p += written;
            left -= written;
        }
    }
    if (ok && !FlushFileBuffers(f)) {
        err = GetLastError();
        win_log(WIN_LOG_ERROR, "flush failed: %ls (err %lu)",
                path, (unsigned long)err);
        ok = FALSE;
    }
    if (!ok && err == 0) {
        err = ERROR_GEN_FAILURE;
        win_log(WIN_LOG_ERROR, "write failed: %ls (err %lu)",
                path, (unsigned long)err);
    }
    if (!ok) file_err_set(out_err, err);
    return ok != FALSE;
}

bool win_file_write_parts_direct(const WCHAR *path, const WinFilePart *parts,
                                 size_t count, DWORD *out_err)
{
    if (out_err) *out_err = 0;
    if (!path || !path[0] || (!parts && count)) {
        file_err_set(out_err, ERROR_INVALID_PARAMETER);
        return false;
    }

    InPlaceBackup bk;
    inplace_backup_begin(path, &bk);

    /* TRUNCATE_EXISTING keeps the file object, so NTFS streams/MOTW of an
     * existing file survive; a NEW name has nothing to truncate — create it */
    HANDLE f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND)
        f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        file_err_set(out_err, err);
        win_log(WIN_LOG_ERROR, "write open failed: %ls (err %lu)",
                path, (unsigned long)err);
        if (bk.created) DeleteFileW(bk.path);
        return false;
    }
    bool ok = write_parts_handle(f, path, parts, count, out_err);
    CloseHandle(f);
    inplace_backup_finish(path, &bk, ok);
    return ok;
}

bool win_file_write_bytes_direct(const WCHAR *path, const uint8_t *bytes,
                                 size_t len, DWORD *out_err)
{
    WinFilePart part = { bytes, len };
    return win_file_write_parts_direct(path, &part, 1, out_err);
}

static BOOL commit_replace(const WCHAR *target, const WCHAR *temp,
                           DWORD flags)
{
    return ReplaceFileW(target, temp, NULL, flags, NULL, NULL);
}

static BOOL commit_move(const WCHAR *temp, const WCHAR *target, DWORD flags)
{
    return MoveFileExW(temp, target, flags);
}

static const WinFileCommitOps k_commit_ops = {
    commit_replace,
    commit_move,
};

bool win_file_commit_temp(const WCHAR *tmp, const WCHAR *path,
                          const WinFileCommitOps *ops, bool prefer_replace_err,
                          DWORD *out_err)
{
    if (out_err) *out_err = 0;
    if (!tmp || !tmp[0] || !path || !path[0] || !ops
        || !ops->replace || !ops->move) {
        file_err_set(out_err, ERROR_INVALID_PARAMETER);
        return false;
    }
    const DWORD attrs = GetFileAttributesW(path);
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        if (ops->replace(path, tmp, REPLACEFILE_IGNORE_MERGE_ERRORS))
            return true;
        const DWORD replace_err = GetLastError();
        if (ops->move(tmp, path, MOVEFILE_REPLACE_EXISTING
                                   | MOVEFILE_WRITE_THROUGH)) {
            win_log(WIN_LOG_WARN,
                    "commit: replace unsupported, moved: %ls (err %lu)",
                    path, (unsigned long)replace_err);
            return true;
        }
        const DWORD move_err = GetLastError();
        /* ERROR_UNABLE_TO_MOVE_REPLACEMENT without a backup name leaves the
         * target gone and the replacement under its temp name. If both ops
         * report failure, the temp may still be the only copy: keep it when
         * the target is missing, and treat a vanished temp with a present
         * target as a landed replacement. */
        if (GetFileAttributesW(tmp) == INVALID_FILE_ATTRIBUTES
            && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
            return true;
        DWORD final_err = prefer_replace_err && replace_err
            ? replace_err : (move_err ? move_err : replace_err);
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
            win_log(WIN_LOG_ERROR,
                    "commit: target is gone, temp kept: %ls (replace %lu, "
                    "move %lu)", tmp, (unsigned long)replace_err,
                    (unsigned long)move_err);
        } else {
            DeleteFileW(tmp);
            win_log(WIN_LOG_ERROR,
                    "commit failed: %ls (replace %lu, move %lu)",
                    path, (unsigned long)replace_err, (unsigned long)move_err);
        }
        file_err_set(out_err, final_err);
        return false;
    }
    if (!ops->move(tmp, path, MOVEFILE_REPLACE_EXISTING
                               | MOVEFILE_WRITE_THROUGH)) {
        DWORD err = GetLastError();
        DeleteFileW(tmp);
        file_err_set(out_err, err);
        win_log(WIN_LOG_ERROR, "commit move failed: %ls (err %lu)",
                path, (unsigned long)err);
        return false;
    }
    return true;
}

static HANDLE create_temp_with_target_sd(const WCHAR *tmp, const WCHAR *path,
                                         DWORD *err)
{
    SECURITY_ATTRIBUTES sa;
    PSECURITY_DESCRIPTOR sd = target_dacl_sa(path, &sa);
    HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, sd ? &sa : NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (err) *err = f == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    if (sd) LocalFree(sd);
    return f;
}

bool win_file_write_atomic(const WCHAR *path, const uint8_t *bytes,
                           size_t len, DWORD *out_err)
{
    if (out_err) *out_err = 0;
    if (!path || !path[0]) {
        file_err_set(out_err, ERROR_INVALID_PARAMETER);
        return false;
    }
    win_file_cleanup_temps(path);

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
            return win_file_write_bytes_direct(path, bytes, len, out_err);
        }
    }

    WCHAR tmp[MAX_PATH];
    DWORD tmp_err = 0;
    HANDLE f = INVALID_HANDLE_VALUE;
    bool fixed_name = false;
    /* A predictable "<path>.tmp" can be a real user file: CREATE_ALWAYS
     * would truncate it and the replace/move would consume it. The long name
     * is unique per attempt and CREATE_NEW never touches an existing file;
     * near MAX_PATH the deterministic compact name keeps the save atomic. */
    for (unsigned attempt = 0; attempt < 16; attempt++) {
        if (!temp_name_build(path, attempt, tmp, &fixed_name)) {
            win_log(WIN_LOG_WARN, "save: no room for a temp name, in place: %ls",
                    path);
            return win_file_write_bytes_direct(path, bytes, len, out_err);
        }
        f = create_temp_with_target_sd(tmp, path, &tmp_err);
        if (f != INVALID_HANDLE_VALUE) break;
        if (tmp_err != ERROR_FILE_EXISTS && tmp_err != ERROR_ALREADY_EXISTS)
            break;
        if (fixed_name) {
            /* a stale or concurrently written compact temp: keep saving */
            win_log(WIN_LOG_WARN,
                    "save: compact temp busy, writing in place: %ls", tmp);
            return win_file_write_bytes_direct(path, bytes, len, out_err);
        }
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
            return win_file_write_bytes_direct(path, bytes, len, out_err);
        }
        win_log(WIN_LOG_ERROR, "save: temp open failed: %ls (err %lu)",
                tmp, (unsigned long)tmp_err);
        file_err_set(out_err, tmp_err);
        return false;
    }
    WinFilePart part = { bytes, len };
    bool ok = write_parts_handle(f, tmp, &part, 1, out_err);
    CloseHandle(f);
    if (!ok) {
        DeleteFileW(tmp);
        return false;
    }

    return win_file_commit_temp(tmp, path, &k_commit_ops, true, out_err);
}

bool win_file_temp_reserve(const WCHAR *path, WCHAR out[MAX_PATH],
                           DWORD *out_err)
{
    if (out_err) *out_err = 0;
    if (!path || !path[0] || !out) {
        file_err_set(out_err, ERROR_INVALID_PARAMETER);
        return false;
    }
    win_file_cleanup_temps(path);
    for (unsigned attempt = 0; attempt < 16; attempt++) {
        bool fixed_name = false;
        if (!temp_name_build(path, attempt, out, &fixed_name)) {
            file_err_set(out_err, ERROR_FILENAME_EXCED_RANGE);
            return false;
        }
        HANDLE f = CreateFileW(out, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                               CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            CloseHandle(f);
            return true;
        }
        DWORD err = GetLastError();
        if (err != ERROR_FILE_EXISTS && err != ERROR_ALREADY_EXISTS) {
            file_err_set(out_err, err);
            return false;
        }
        if (fixed_name) {
            file_err_set(out_err, err);
            return false;
        }
    }
    file_err_set(out_err, ERROR_FILE_EXISTS);
    return false;
}

bool win_file_temp_commit(const WCHAR *tmp, const WCHAR *path,
                          DWORD *out_err)
{
    return win_file_commit_temp(tmp, path, &k_commit_ops, false, out_err);
}

void win_file_temp_discard(const WCHAR *tmp)
{
    if (!tmp || !tmp[0]) return;
    if (DeleteFileW(tmp)) return;
    DWORD err = GetLastError();
    if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND)
        win_log(WIN_LOG_WARN, "temp discard failed: %ls (err %lu)",
                tmp, (unsigned long)err);
}

BrdFileErrorKind win_file_error_kind(DWORD err)
{
    switch (err) {
    case 0: return BRD_FILE_ERR_NONE;
    case ERROR_FILE_NOT_FOUND: return BRD_FILE_ERR_NOT_FOUND;
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_DRIVE: return BRD_FILE_ERR_PATH_NOT_FOUND;
    case ERROR_ACCESS_DENIED:
    case ERROR_NETWORK_ACCESS_DENIED: return BRD_FILE_ERR_ACCESS_DENIED;
    case ERROR_CANNOT_MAKE: return BRD_FILE_ERR_CANNOT_CREATE;
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_SHARING_BUFFER_EXCEEDED: return BRD_FILE_ERR_IN_USE;
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL: return BRD_FILE_ERR_DISK_FULL;
    case ERROR_WRITE_PROTECT: return BRD_FILE_ERR_READ_ONLY;
    case ERROR_FILE_TOO_LARGE: return BRD_FILE_ERR_TOO_LARGE;
    case ERROR_INVALID_NAME:
    case ERROR_BAD_PATHNAME:
    case ERROR_INVALID_PARAMETER: return BRD_FILE_ERR_BAD_NAME;
    case ERROR_FILENAME_EXCED_RANGE: return BRD_FILE_ERR_NAME_TOO_LONG;
    case ERROR_READ_FAULT:
    case ERROR_CRC:
    case ERROR_SECTOR_NOT_FOUND: return BRD_FILE_ERR_READ_FAILED;
    case ERROR_WRITE_FAULT: return BRD_FILE_ERR_WRITE_FAILED;
    case ERROR_NOT_READY:
    case ERROR_DEVICE_NOT_CONNECTED: return BRD_FILE_ERR_DEVICE_NOT_READY;
    case ERROR_BAD_NETPATH:
    case ERROR_BAD_NET_NAME:
    case ERROR_UNEXP_NET_ERR:
    case ERROR_NETNAME_DELETED:
    case ERROR_NETWORK_UNREACHABLE:
    case ERROR_HOST_UNREACHABLE: return BRD_FILE_ERR_NETWORK;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_NO_SYSTEM_RESOURCES: return BRD_FILE_ERR_OUT_OF_MEMORY;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS: return BRD_FILE_ERR_EXISTS;
    case ERROR_DIRECTORY: return BRD_FILE_ERR_IS_DIRECTORY;
    default: return BRD_FILE_ERR_OTHER;
    }
}

static const WCHAR *file_error_kind_text(BrdFileErrorKind kind)
{
    switch (kind) {
    case BRD_FILE_ERR_NONE:            return L"no error";
    case BRD_FILE_ERR_NOT_FOUND:       return L"file not found";
    case BRD_FILE_ERR_PATH_NOT_FOUND:  return L"path not found";
    case BRD_FILE_ERR_ACCESS_DENIED:   return L"access is denied";
    case BRD_FILE_ERR_CANNOT_CREATE:   return L"the file could not be created";
    case BRD_FILE_ERR_IN_USE:          return L"the file is in use by another program";
    case BRD_FILE_ERR_DISK_FULL:       return L"the disk is full";
    case BRD_FILE_ERR_READ_ONLY:       return L"the disk or file is write-protected";
    case BRD_FILE_ERR_TOO_LARGE:       return L"the file is too large";
    case BRD_FILE_ERR_BAD_NAME:        return L"the file name or path is not valid";
    case BRD_FILE_ERR_NAME_TOO_LONG:   return L"the file name or path is too long";
    case BRD_FILE_ERR_READ_FAILED:     return L"the file could not be read";
    case BRD_FILE_ERR_WRITE_FAILED:    return L"the file could not be written";
    case BRD_FILE_ERR_DEVICE_NOT_READY:return L"the drive is not ready";
    case BRD_FILE_ERR_NETWORK:         return L"the network path is unavailable";
    case BRD_FILE_ERR_OUT_OF_MEMORY:   return L"not enough memory";
    case BRD_FILE_ERR_EXISTS:          return L"a file with this name already exists";
    case BRD_FILE_ERR_IS_DIRECTORY:    return L"the path is a directory";
    case BRD_FILE_ERR_OTHER:
    default:                           return NULL;
    }
}

static const char *file_error_kind_tag(BrdFileErrorKind kind)
{
    switch (kind) {
    case BRD_FILE_ERR_NONE:            return "none";
    case BRD_FILE_ERR_NOT_FOUND:       return "not_found";
    case BRD_FILE_ERR_PATH_NOT_FOUND:  return "path_not_found";
    case BRD_FILE_ERR_ACCESS_DENIED:   return "access_denied";
    case BRD_FILE_ERR_CANNOT_CREATE:   return "cannot_create";
    case BRD_FILE_ERR_IN_USE:          return "in_use";
    case BRD_FILE_ERR_DISK_FULL:       return "disk_full";
    case BRD_FILE_ERR_READ_ONLY:       return "read_only";
    case BRD_FILE_ERR_TOO_LARGE:       return "too_large";
    case BRD_FILE_ERR_BAD_NAME:        return "bad_name";
    case BRD_FILE_ERR_NAME_TOO_LONG:   return "name_too_long";
    case BRD_FILE_ERR_READ_FAILED:     return "read_failed";
    case BRD_FILE_ERR_WRITE_FAILED:    return "write_failed";
    case BRD_FILE_ERR_DEVICE_NOT_READY:return "device_not_ready";
    case BRD_FILE_ERR_NETWORK:         return "network";
    case BRD_FILE_ERR_OUT_OF_MEMORY:   return "out_of_memory";
    case BRD_FILE_ERR_EXISTS:          return "exists";
    case BRD_FILE_ERR_IS_DIRECTORY:    return "is_directory";
    case BRD_FILE_ERR_OTHER:
    default:                           return NULL;
    }
}

void win_file_error_text(DWORD err, WCHAR *out, size_t cap)
{
    if (!out || cap == 0) return;
    const WCHAR *text = file_error_kind_text(win_file_error_kind(err));
    if (text) {
        wcsncpy(out, text, cap - 1);
        out[cap - 1] = 0;
        return;
    }
    swprintf(out, cap, L"system error %lu", (unsigned long)err);
    out[cap - 1] = 0;
}

const char *win_file_error_tag(DWORD err)
{
    return file_error_kind_tag(win_file_error_kind(err));
}

static void w_append(WCHAR *dst, size_t cap, size_t *pos, const WCHAR *src)
{
    while (src && *src && *pos + 1 < cap) dst[(*pos)++] = *src++;
    dst[*pos] = 0;
}

void win_file_error_message(const WCHAR *lead, const WCHAR *path,
                            DWORD err, WCHAR *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    WCHAR reason[96];
    win_file_error_text(err, reason, sizeof reason / sizeof reason[0]);
    size_t o = 0;
    w_append(out, cap, &o, lead && lead[0] ? lead : L"File error");
    w_append(out, cap, &o, L" (");
    w_append(out, cap, &o, reason);
    w_append(out, cap, &o, L")");
    if (path && path[0]) {
        w_append(out, cap, &o, L": ");
        size_t room = cap > o + 1 ? cap - o - 1 : 0;
        if (room > 0) {
            WCHAR brief[MAX_PATH];
            win_path_brief(path, room, brief);
            w_append(out, cap, &o, brief);
        }
    }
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
        BY_HANDLE_FILE_INFORMATION fi;
        if (GetFileInformationByHandle(f, &fi)) {
            s.volume   = fi.dwVolumeSerialNumber;
            s.index    = ((uint64_t)fi.nFileIndexHigh << 32)
                       | (uint64_t)fi.nFileIndexLow;
            s.identity = true;
        }
        s.identity = true;
        const WinPathMedia media = win_path_media_class(path);
        s.strict_ok = media == WIN_PATH_MEDIA_FIXED
                   || media == WIN_PATH_MEDIA_RAMDISK;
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
    if (a->exists != b->exists || a->size != b->size
        || a->mtime.dwLowDateTime != b->mtime.dwLowDateTime
        || a->mtime.dwHighDateTime != b->mtime.dwHighDateTime)
        return false;
    /* The persisted baseline (recovery container) only carries size+mtime:
     * the file identity compares only when both sides were captured on local
     * media and both report one. */
    if (!a->exists || !a->strict_ok || !b->strict_ok) return true;
    if (a->identity && b->identity && a->index && b->index
        && (a->volume != b->volume || a->index != b->index))
        return false;
    return true;
}

bool win_path_is_directory(const WCHAR *path)
{
    if (!path || !path[0]) return false;
    DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES) return false;
    return (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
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

WinPathMedia win_path_media_class(const WCHAR *path)
{
    if (!path || !path[0]) return WIN_PATH_MEDIA_OTHER;
    if ((path[0] == L'\\' || path[0] == L'/')
        && path[1] == path[0])
        return WIN_PATH_MEDIA_REMOTE;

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

bool win_file_stat_worth_checking(const WCHAR *path)
{
    if (!path || !path[0]) return false;
    if (wcsncmp(path, L"\\\\?\\UNC\\", 8) == 0) return false;
    const WCHAR *p = path;
    if (wcsncmp(p, L"\\\\?\\", 4) == 0) p += 4;
    return win_path_media_class(p) != WIN_PATH_MEDIA_REMOTE;
}

bool win_file_identity_get(const WCHAR *path, WinFileIdentity *out,
                           DWORD *out_err)
{
    if (out) memset(out, 0, sizeof *out);
    if (out_err) *out_err = 0;
    if (!path || !path[0] || !out) {
        if (out_err) *out_err = ERROR_INVALID_PARAMETER;
        return false;
    }
    HANDLE h = CreateFileW(path, FILE_READ_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
            return true;
        if (out_err) *out_err = err;
        return false;
    }
    BY_HANDLE_FILE_INFORMATION fi;
    if (!GetFileInformationByHandle(h, &fi)) {
        DWORD err = GetLastError();
        CloseHandle(h);
        if (out_err) *out_err = err;
        return false;
    }
    CloseHandle(h);
    out->exists = true;
    out->size = ((uint64_t)fi.nFileSizeHigh << 32) | fi.nFileSizeLow;
    out->mtime = ((uint64_t)fi.ftLastWriteTime.dwHighDateTime << 32)
               | fi.ftLastWriteTime.dwLowDateTime;
    out->volume = fi.dwVolumeSerialNumber;
    out->index = ((uint64_t)fi.nFileIndexHigh << 32) | fi.nFileIndexLow;
    out->attrs = fi.dwFileAttributes;
    return true;
}

bool win_file_identity_equal(const WinFileIdentity *a,
                             const WinFileIdentity *b)
{
    if (!a || !b) return false;
    if (a->exists != b->exists) return false;
    if (!a->exists) return true;
    return a->size == b->size && a->mtime == b->mtime
        && a->volume == b->volume && a->index == b->index;
}

static bool verified_write_all(HANDLE h, const uint8_t *bytes, size_t len,
                               DWORD *out_err)
{
    size_t off = 0;
    while (off < len) {
        DWORD chunk = len - off > 0x40000000u
                          ? 0x40000000u
                          : (DWORD)(len - off);
        DWORD wr = 0;
        if (!WriteFile(h, bytes + off, chunk, &wr, NULL)) {
            if (out_err)
                *out_err = GetLastError() ? GetLastError()
                                          : ERROR_WRITE_FAULT;
            return false;
        }
        if (wr == 0) {
            if (out_err) *out_err = ERROR_WRITE_FAULT;
            return false;
        }
        off += wr;
    }
    return true;
}

static bool verified_parent_dir(const WCHAR *path, WCHAR out[MAX_PATH])
{
    const WCHAR *slash = NULL;
    for (const WCHAR *p = path; *p; p++)
        if (*p == L'\\' || *p == L'/') slash = p;
    if (!slash) return false;
    size_t n = (size_t)(slash - path);
    if (n == 0) return false;
    if (n == 2 && path[1] == L':') {
        out[0] = path[0];
        out[1] = L':';
        out[2] = L'\\';
        out[3] = 0;
        return true;
    }
    if (n >= MAX_PATH) return false;
    memcpy(out, path, n * sizeof(WCHAR));
    out[n] = 0;
    return true;
}

static WinFileVerifiedWriteResult verified_finish(
    const WCHAR *path, WinFileIdentity *out_final, DWORD *out_err)
{
    if (!out_final) return WIN_FILE_WRITE_OK;
    DWORD err = 0;
    if (!win_file_identity_get(path, out_final, &err)) {
        if (out_err) *out_err = err;
        return WIN_FILE_WRITE_FAILED;
    }
    if (!out_final->exists) {
        if (out_err) *out_err = ERROR_FILE_NOT_FOUND;
        return WIN_FILE_WRITE_FAILED;
    }
    return WIN_FILE_WRITE_OK;
}

WinFileVerifiedWriteResult win_file_write_verified(
    const WCHAR *path, const uint8_t *bytes, size_t len,
    bool target_existed, const WinFileIdentity *baseline,
    DWORD *out_err, WinFileIdentity *out_final)
{
    if (out_err) *out_err = 0;
    if (out_final) memset(out_final, 0, sizeof *out_final);
    if (!path || !path[0] || (!bytes && len)) {
        if (out_err) *out_err = ERROR_INVALID_PARAMETER;
        return WIN_FILE_WRITE_FAILED;
    }
    win_file_cleanup_temps(path);

    if (!target_existed) {
        HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                               CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            DWORD err = GetLastError();
            if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS)
                return WIN_FILE_WRITE_CHANGED;
            if (out_err) *out_err = err;
            return WIN_FILE_WRITE_FAILED;
        }
        DWORD err = 0;
        bool ok = verified_write_all(h, bytes, len, &err);
        if (ok && !FlushFileBuffers(h)) {
            err = GetLastError();
            ok = false;
        }
        CloseHandle(h);
        if (!ok) {
            DeleteFileW(path);
            if (out_err) *out_err = err ? err : ERROR_WRITE_FAULT;
            return WIN_FILE_WRITE_FAILED;
        }
        return verified_finish(path, out_final, out_err);
    }

    HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
            return WIN_FILE_WRITE_CHANGED;
        if (err == ERROR_ACCESS_DENIED) {
            WinFileIdentity id;
            DWORD ierr = 0;
            if (win_file_identity_get(path, &id, &ierr) && id.exists
                && (id.attrs & FILE_ATTRIBUTE_READONLY)) {
                if (out_err) *out_err = ERROR_ACCESS_DENIED;
                return WIN_FILE_WRITE_READ_ONLY;
            }
        }
        if (out_err) *out_err = err;
        return WIN_FILE_WRITE_FAILED;
    }

    BY_HANDLE_FILE_INFORMATION fi;
    if (!GetFileInformationByHandle(h, &fi)) {
        DWORD err = GetLastError();
        CloseHandle(h);
        if (out_err) *out_err = err;
        return WIN_FILE_WRITE_FAILED;
    }
    if (fi.dwFileAttributes & FILE_ATTRIBUTE_READONLY) {
        CloseHandle(h);
        if (out_err) *out_err = ERROR_ACCESS_DENIED;
        return WIN_FILE_WRITE_READ_ONLY;
    }
    WinFileIdentity cur;
    memset(&cur, 0, sizeof cur);
    cur.exists = true;
    cur.size = ((uint64_t)fi.nFileSizeHigh << 32) | fi.nFileSizeLow;
    cur.mtime = ((uint64_t)fi.ftLastWriteTime.dwHighDateTime << 32)
              | fi.ftLastWriteTime.dwLowDateTime;
    cur.volume = fi.dwVolumeSerialNumber;
    cur.index = ((uint64_t)fi.nFileIndexHigh << 32) | fi.nFileIndexLow;
    cur.attrs = fi.dwFileAttributes;
    if (!baseline || !baseline->exists
        || !win_file_identity_equal(&cur, baseline)) {
        CloseHandle(h);
        return WIN_FILE_WRITE_CHANGED;
    }

    DWORD path_attrs = GetFileAttributesW(path);
    bool path_reparse = path_attrs != INVALID_FILE_ATTRIBUTES
                     && (path_attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    bool in_place = fi.nNumberOfLinks > 1 || path_reparse;

    if (in_place) {
        InPlaceBackup bk;
        inplace_backup_begin(path, &bk);
        LARGE_INTEGER zero;
        zero.QuadPart = 0;
        DWORD err = 0;
        bool ok = SetFilePointerEx(h, zero, NULL, FILE_BEGIN) != FALSE;
        if (ok) ok = verified_write_all(h, bytes, len, &err);
        if (ok) {
            LARGE_INTEGER endpos;
            endpos.QuadPart = (LONGLONG)len;
            ok = SetFilePointerEx(h, endpos, NULL, FILE_BEGIN) != FALSE
              && SetEndOfFile(h) != FALSE;
            if (!ok) err = GetLastError();
        }
        if (ok && !FlushFileBuffers(h)) {
            err = GetLastError();
            ok = false;
        }
        CloseHandle(h);
        inplace_backup_finish(path, &bk, ok);
        if (!ok) {
            if (out_err) *out_err = err ? err : ERROR_WRITE_FAULT;
            return WIN_FILE_WRITE_FAILED;
        }
        return verified_finish(path, out_final, out_err);
    }

    WCHAR dir[MAX_PATH];
    if (!verified_parent_dir(path, dir)) {
        CloseHandle(h);
        if (out_err) *out_err = ERROR_INVALID_NAME;
        return WIN_FILE_WRITE_FAILED;
    }
    HANDLE hd = CreateFileW(dir, FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (hd == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        CloseHandle(h);
        if (out_err) *out_err = err;
        return WIN_FILE_WRITE_FAILED;
    }

    WCHAR tmp[MAX_PATH];
    DWORD tmp_err = 0;
    HANDLE tf = INVALID_HANDLE_VALUE;
    bool fixed_name = false;
    for (unsigned attempt = 0; attempt < 16; attempt++) {
        if (!temp_name_build(path, attempt, tmp, &fixed_name)) break;
        tf = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                         FILE_ATTRIBUTE_NORMAL, NULL);
        if (tf != INVALID_HANDLE_VALUE) break;
        tmp_err = GetLastError();
        if (tmp_err != ERROR_FILE_EXISTS && tmp_err != ERROR_ALREADY_EXISTS)
            break;
        if (fixed_name) break;
    }
    if (tf == INVALID_HANDLE_VALUE) {
        CloseHandle(hd);
        CloseHandle(h);
        if (out_err)
            *out_err = tmp_err ? tmp_err : ERROR_FILENAME_EXCED_RANGE;
        return WIN_FILE_WRITE_FAILED;
    }
    DWORD err = 0;
    bool wrote = verified_write_all(tf, bytes, len, &err);
    if (wrote && !FlushFileBuffers(tf)) {
        err = GetLastError();
        wrote = false;
    }
    CloseHandle(tf);
    if (!wrote) {
        DeleteFileW(tmp);
        CloseHandle(hd);
        CloseHandle(h);
        if (out_err) *out_err = err ? err : ERROR_WRITE_FAULT;
        return WIN_FILE_WRITE_FAILED;
    }

    bool committed = win_file_commit_temp(tmp, path, &k_commit_ops, true,
                                          &err);
    CloseHandle(hd);
    CloseHandle(h);
    if (!committed) {
        if (out_err) *out_err = err;
        return WIN_FILE_WRITE_FAILED;
    }
    return verified_finish(path, out_final, out_err);
}
