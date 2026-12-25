#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <shlobj.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <stdint.h>
#include <limits.h>
#include "win_recovery.h"
#include "win_file_io.h"
#include "win_log.h"
#include "core/brd_file.h"
#include "core/brd_snapshot.h"

/*
 * Header layout (little-endian, written field by field):
 *
 *   u32 magic; u16 version; u16 reserved; u32 header_size;
 *   u32 snapshot_len; u64 time; u32 path_chars; WCHAR path[path_chars];
 *   u32 save_encoding; u32 save_bom; u32 eol_policy; char lang[16];
 *   u32 disk_exists; u64 disk_size; u64 disk_mtime;
 *   u32 view_flags; i32 caret_row, caret_col, caret_cell;
 *   u64 src_off, src_line_off; u32 src_at_eol, caret_affinity;
 *   i32 h_scroll, v_scroll;
 *   u32 wp_length, wp_flags, wp_show;
 *   i32 ptmin_x, ptmin_y, ptmax_x, ptmax_y;
 *   i32 normal_left, normal_top, normal_right, normal_bottom;
 *   core snapshot blob
 *
 * header_size spans everything up to the blob.
 */

#define REC_MAGIC    0x34524452u
#define REC_VERSION  4u
#define REC_PRE      28u    /* through path_chars */
#define REC_POST     140u   /* after the variable path */
#define REC_FIXED   (REC_PRE + REC_POST)

#define REC_STALE_SECS  86400ull
#define REC_CLAIM_GRACE_SECS 300ull

/* The internal form may be up to 3x the raw file (every byte an escape). */
#define REC_MAX_BYTES  (3u * BRD_MAX_FILE_SIZE + 4096u)

/* One owned container per process (one document per process). The mutex
 * is an existence marker, not a wait lock: the object dies with the last
 * handle, i.e. with the process. */
static HANDLE g_lock;
static WCHAR  g_lock_path[MAX_PATH];

typedef struct {
    uint8_t *p;
    size_t   off;
    size_t   cap;
    bool     ok;
} Wr;

typedef struct {
    const uint8_t *p;
    size_t         off;
    size_t         len;
    bool           ok;
} Rd;

static void wr_u8(Wr *w, uint8_t v)
{
    if (!w->ok || w->off + 1 > w->cap) { w->ok = false; return; }
    w->p[w->off++] = v;
}

static void wr_u16(Wr *w, uint16_t v)
{
    wr_u8(w, (uint8_t)(v & 0xFFu));
    wr_u8(w, (uint8_t)(v >> 8));
}

static void wr_u32(Wr *w, uint32_t v)
{
    wr_u8(w, (uint8_t)(v & 0xFFu));
    wr_u8(w, (uint8_t)((v >> 8) & 0xFFu));
    wr_u8(w, (uint8_t)((v >> 16) & 0xFFu));
    wr_u8(w, (uint8_t)(v >> 24));
}

static void wr_u64(Wr *w, uint64_t v)
{
    wr_u32(w, (uint32_t)(v & 0xFFFFFFFFu));
    wr_u32(w, (uint32_t)(v >> 32));
}

static void wr_i32(Wr *w, int32_t v)
{
    wr_u32(w, (uint32_t)v);
}

static uint8_t rd_u8(Rd *r)
{
    if (!r->ok || r->off + 1 > r->len) { r->ok = false; return 0; }
    return r->p[r->off++];
}

static uint16_t rd_u16(Rd *r)
{
    uint8_t a = rd_u8(r);
    uint8_t b = rd_u8(r);
    return (uint16_t)(a | ((uint16_t)b << 8));
}

static uint32_t rd_u32(Rd *r)
{
    uint32_t a = rd_u8(r);
    uint32_t b = rd_u8(r);
    uint32_t c = rd_u8(r);
    uint32_t d = rd_u8(r);
    return a | (b << 8) | (c << 16) | (d << 24);
}

static uint64_t rd_u64(Rd *r)
{
    uint64_t lo = rd_u32(r);
    uint64_t hi = rd_u32(r);
    return lo | (hi << 32);
}

static int32_t rd_i32(Rd *r)
{
    return (int32_t)rd_u32(r);
}

static uint64_t ft_to_u64(const FILETIME *ft)
{
    return ((uint64_t)ft->dwHighDateTime << 32) | ft->dwLowDateTime;
}

static void u64_to_ft(uint64_t v, FILETIME *ft)
{
    ft->dwLowDateTime  = (DWORD)(v & 0xFFFFFFFFu);
    ft->dwHighDateTime = (DWORD)(v >> 32);
}

static uint64_t now_ft(void)
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ft_to_u64(&ft);
}

static bool recovery_dir(WCHAR out[MAX_PATH])
{
    DWORD n = GetEnvironmentVariableW(BRED4_RECOVERY_DIR_ENV, out, MAX_PATH);
    if (n > 0) {
        if (n >= MAX_PATH) return false;
        return win_file_dir_ensure(out);
    }

    WCHAR base[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL,
                                CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE,
                                NULL, SHGFP_TYPE_CURRENT, base)))
        return false;

    WCHAR bred[MAX_PATH];
    int k = swprintf(bred, MAX_PATH, L"%ls\\Bred4", base);
    if (k <= 0 || k >= MAX_PATH || !win_file_dir_ensure(bred)) return false;
    k = swprintf(out, MAX_PATH, L"%ls\\Recovery", bred);
    if (k <= 0 || k >= MAX_PATH) return false;
    return win_file_dir_ensure(out);
}

static bool claim_base(const WCHAR *claim, WCHAR out[MAX_PATH], DWORD *out_pid)
{
    size_t n = wcslen(claim);
    const size_t suffix = 6;             /* ".claim" */
    if (n <= suffix) return false;
    if (_wcsicmp(claim + n - suffix, L".claim") != 0) return false;

    size_t i = n - suffix;               /* dot before the pid */
    size_t j = i;
    while (j > 0 && claim[j - 1] >= L'0' && claim[j - 1] <= L'9') j--;
    if (j == i || j == 0 || claim[j - 1] != L'.') return false;

    if (out_pid) {
        uint64_t pid = 0;
        for (size_t k = j; k < i; k++) {
            pid = pid * 10 + (uint64_t)(claim[k] - L'0');
            if (pid > 0xFFFFFFFFull) return false;
        }
        *out_pid = (DWORD)pid;
    }

    size_t base = j - 1;
    if (base == 0 || base >= MAX_PATH) return false;
    memcpy(out, claim, base * sizeof(WCHAR));
    out[base] = 0;
    return true;
}

bool win_recovery_claim_path_valid(const WCHAR *path)
{
    if (!path || !path[0]) return false;
    if (!win_path_is_absolute_lexical(path)) return false;
    WCHAR norm[MAX_PATH];
    if (!win_path_lexical(path, norm)) return false;

    WCHAR base[MAX_PATH];
    if (!claim_base(norm, base, NULL)) return false;
    const size_t blen = wcslen(base);
    if (blen < 5 || _wcsicmp(base + blen - 4, L".brd") != 0) return false;

    WCHAR dir[MAX_PATH];
    if (!recovery_dir(dir)) return false;
    size_t dlen = wcslen(dir);
    while (dlen > 1 && (dir[dlen - 1] == L'\\' || dir[dlen - 1] == L'/')) dlen--;
    if (dlen == 0 || _wcsnicmp(norm, dir, dlen) != 0) return false;
    if (norm[dlen] != L'\\' && norm[dlen] != L'/') return false;

    const WCHAR *leaf = norm + dlen + 1;
    return leaf[0] != 0 && !wcschr(leaf, L'\\') && !wcschr(leaf, L'/');
}

static uint64_t lock_hash(const WCHAR *s)
{
    uint64_t h = 1469598103934665603ull;
    for (; s && *s; s++) {
        h ^= (uint64_t)(uint16_t)towlower(*s);
        h *= 1099511628211ull;
    }
    return h;
}

/* The mutex is keyed by the base name, so a claim and its .brd share it. */
static bool lock_base_path(const WCHAR *file, WCHAR out[MAX_PATH])
{
    if (!file || !file[0]) return false;
    WCHAR base[MAX_PATH];
    const WCHAR *use = file;
    if (claim_base(file, base, NULL)) use = base;
    wcsncpy(out, use, MAX_PATH - 1);
    out[MAX_PATH - 1] = 0;
    return true;
}

static bool lock_name(const WCHAR *path, WCHAR out[64])
{
    int k = swprintf(out, 64, L"Global\\Bred4Recovery-%016I64x",
                     (ULONGLONG)lock_hash(path));
    return k > 0 && k < 64;
}

static bool lock_live(const WCHAR *path)
{
    WCHAR base[MAX_PATH], name[64];
    if (!lock_base_path(path, base) || !lock_name(base, name)) return false;
    if (g_lock && _wcsicmp(g_lock_path, base) == 0) return true;
    HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, name);
    if (h) {
        CloseHandle(h);
        return true;
    }
    return GetLastError() == ERROR_ACCESS_DENIED;
}

static bool lock_acquire(const WCHAR *path)
{
    WCHAR base[MAX_PATH], name[64];
    if (!lock_base_path(path, base) || !lock_name(base, name)) return false;
    if (g_lock && _wcsicmp(g_lock_path, base) == 0) return true;

    HANDLE h = CreateMutexW(NULL, FALSE, name);
    if (!h) {
        win_log(WIN_LOG_ERROR, "recovery: lock create failed (err %lu): %ls",
                GetLastError(), base);
        return false;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(h);
        win_log(WIN_LOG_WARN, "recovery: container is in use: %ls", base);
        return false;
    }
    if (g_lock) CloseHandle(g_lock);
    g_lock = h;
    wcsncpy(g_lock_path, base, MAX_PATH - 1);
    g_lock_path[MAX_PATH - 1] = 0;
    return true;
}

static void lock_release_for(const WCHAR *path)
{
    if (!g_lock || !g_lock_path[0]) return;
    WCHAR base[MAX_PATH];
    if (!lock_base_path(path, base)) return;
    if (_wcsicmp(g_lock_path, base) == 0)
        win_recovery_lock_release();
}

void win_recovery_lock_release(void)
{
    if (g_lock) CloseHandle(g_lock);
    g_lock = NULL;
    g_lock_path[0] = 0;
}

/* Rename preserves the recovery file's mtime; the claim's age must start
 * at claim time or cleanup would reclaim a fresh claim cut from an old
 * recovery. */
static void touch_now(const WCHAR *file)
{
    HANDLE h = CreateFileW(file, FILE_WRITE_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    SetFileTime(h, NULL, NULL, &now);
    CloseHandle(h);
}

/* Parses the header from an open handle and leaves the file pointer at
 * header_size, the start of the snapshot body. */
static bool read_header_handle(HANDLE h, RecoveryInfo *info,
                               uint32_t *out_header_size,
                               uint32_t *out_snapshot_len,
                               uint64_t *out_time)
{
    LARGE_INTEGER zero;
    zero.QuadPart = 0;
    if (!SetFilePointerEx(h, zero, NULL, FILE_BEGIN)) return false;

    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < (LONGLONG)REC_PRE)
        return false;

    uint8_t hdr[REC_FIXED + MAX_PATH * 2];
    DWORD got = 0;
    if (!ReadFile(h, hdr, REC_PRE, &got, NULL) || got != REC_PRE)
        return false;

    Rd pre = { hdr, 0, REC_PRE, true };
    uint32_t magic       = rd_u32(&pre);
    uint16_t version     = rd_u16(&pre);
    (void)rd_u16(&pre);                  /* reserved */
    uint32_t header_size = rd_u32(&pre);
    uint32_t snap_len    = rd_u32(&pre);
    uint64_t time_ft     = rd_u64(&pre);
    uint32_t path_chars  = rd_u32(&pre);
    if (!pre.ok || magic != REC_MAGIC || version != REC_VERSION)
        return false;
    if (path_chars >= MAX_PATH) return false;

    uint64_t expected = (uint64_t)REC_FIXED + (uint64_t)path_chars * 2;
    if ((uint64_t)header_size != expected || expected > sizeof(hdr))
        return false;
    if ((uint64_t)sz.QuadPart < expected
        || (uint64_t)snap_len > (uint64_t)sz.QuadPart - expected)
        return false;

    DWORD rest = (DWORD)(expected - REC_PRE);
    if (rest && (!ReadFile(h, hdr + REC_PRE, rest, &got, NULL)
                 || got != rest))
        return false;

    size_t post_off = (size_t)REC_PRE + (size_t)path_chars * 2;
    Rd p = { hdr, post_off, (size_t)expected, true };
    uint32_t enc        = rd_u32(&p);
    uint32_t bom        = rd_u32(&p);
    uint32_t eol        = rd_u32(&p);
    char lang[16];
    for (int i = 0; i < 16; i++) lang[i] = (char)rd_u8(&p);
    lang[15] = 0;
    uint32_t exists     = rd_u32(&p);
    uint64_t disk_size  = rd_u64(&p);
    uint64_t disk_mtime = rd_u64(&p);
    uint32_t view_flags = rd_u32(&p);
    int32_t caret_row   = rd_i32(&p);
    int32_t caret_col   = rd_i32(&p);
    int32_t caret_cell  = rd_i32(&p);
    uint64_t src_off    = rd_u64(&p);
    uint64_t src_line_off = rd_u64(&p);
    uint32_t src_at_eol = rd_u32(&p);
    uint32_t caret_affinity = rd_u32(&p);
    int32_t h_scroll    = rd_i32(&p);
    int32_t v_scroll    = rd_i32(&p);
    (void)rd_u32(&p);                    /* placement length */
    uint32_t wp_flags   = rd_u32(&p);
    uint32_t wp_show    = rd_u32(&p);
    int32_t ptmin_x     = rd_i32(&p);
    int32_t ptmin_y     = rd_i32(&p);
    int32_t ptmax_x     = rd_i32(&p);
    int32_t ptmax_y     = rd_i32(&p);
    int32_t norm_left   = rd_i32(&p);
    int32_t norm_top    = rd_i32(&p);
    int32_t norm_right  = rd_i32(&p);
    int32_t norm_bottom = rd_i32(&p);

    BrdViewPersist view;
    brd_view_persist_init(&view);
    view.flags = view_flags;
    view.caret_row = caret_row;
    view.caret_col = caret_col;
    view.caret_cell = caret_cell;
    view.src_off = src_off;
    view.src_line_off = src_line_off;
    view.src_at_eol = (uint8_t)(src_at_eol != 0);
    view.caret_affinity = (uint8_t)caret_affinity;
    view.h_scroll = h_scroll;
    view.v_scroll = v_scroll;
    if (!p.ok || !brd_enc_is_valid((int)enc) || bom > 1
        || eol > (uint32_t)BRD_EOL_CRLF || exists > 1
        || src_at_eol > 1 || caret_affinity > 1
        || !brd_view_persist_valid(&view))
        return false;
#if SIZE_MAX < UINT64_MAX
    if (disk_size > (uint64_t)SIZE_MAX) return false;
#endif
    if (wp_show > SW_MAX) wp_show = SW_SHOWNORMAL;

    memset(info, 0, sizeof(*info));
    memcpy(info->path, hdr + REC_PRE, (size_t)path_chars * sizeof(WCHAR));
    info->path[path_chars] = 0;
    if (info->path[0]) {
        WCHAR norm[MAX_PATH];
        if (!win_path_is_absolute_lexical(info->path)
            || !win_path_lexical(info->path, norm)) {
            info->path[0] = 0;
        } else {
            wcsncpy(info->path, norm, MAX_PATH - 1);
            info->path[MAX_PATH - 1] = 0;
        }
    }
    info->save_encoding    = (BrdEncoding)enc;
    info->save_bom         = bom != 0;
    info->eol_policy       = (BrdEol)eol;
    memcpy(info->lang, lang, sizeof(info->lang));
    info->lang[sizeof(info->lang) - 1] = 0;
    info->disk.exists      = exists != 0;
    info->disk.size        = (size_t)disk_size;
    u64_to_ft(disk_mtime, &info->disk.mtime);
    info->view = view;
    info->placement.length = sizeof(WINDOWPLACEMENT);
    info->placement.flags  = wp_flags;
    info->placement.showCmd = wp_show;
    info->placement.ptMinPosition.x = ptmin_x;
    info->placement.ptMinPosition.y = ptmin_y;
    info->placement.ptMaxPosition.x = ptmax_x;
    info->placement.ptMaxPosition.y = ptmax_y;
    info->placement.rcNormalPosition.left   = norm_left;
    info->placement.rcNormalPosition.top    = norm_top;
    info->placement.rcNormalPosition.right  = norm_right;
    info->placement.rcNormalPosition.bottom = norm_bottom;

    if (out_header_size) *out_header_size = header_size;
    if (out_snapshot_len) *out_snapshot_len = snap_len;
    if (out_time) *out_time = time_ft;
    return true;
}

static bool recovery_read_header(const WCHAR *file, RecoveryInfo *info,
                                 uint32_t *out_header_size,
                                 uint32_t *out_snapshot_len,
                                 uint64_t *out_time)
{
    HANDLE h = CreateFileW(file, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = read_header_handle(h, info, out_header_size, out_snapshot_len,
                                 out_time);
    CloseHandle(h);
    return ok;
}

typedef enum {
    REC_PROBE_NOT_OURS = 0,
    REC_PROBE_CURRENT,
    REC_PROBE_FOREIGN,
} RecProbe;

/* Magic and version only: cleanup must not destroy a snapshot written by
 * another Bred4 format version. */
static RecProbe recovery_probe(const WCHAR *file, uint16_t *out_version)
{
    HANDLE h = CreateFileW(file, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return REC_PROBE_NOT_OURS;

    uint8_t pre[REC_PRE];
    DWORD got = 0;
    bool ok = ReadFile(h, pre, REC_PRE, &got, NULL) && got == REC_PRE;
    CloseHandle(h);
    if (!ok) return REC_PROBE_NOT_OURS;

    Rd r = { pre, 0, REC_PRE, true };
    uint32_t magic   = rd_u32(&r);
    uint16_t version = rd_u16(&r);
    if (!r.ok || magic != REC_MAGIC) return REC_PROBE_NOT_OURS;
    if (out_version) *out_version = version;
    return version == REC_VERSION ? REC_PROBE_CURRENT : REC_PROBE_FOREIGN;
}

static bool rec_write(BrdDoc *doc, const RecoveryInfo *info,
                      WCHAR inout_file[MAX_PATH], bool force)
{
    if (!doc || !info || !inout_file) return false;

    RecoveryInfo safe = *info;
    if (!brd_view_persist_valid(&safe.view)) {
        brd_view_persist_init(&safe.view);
        safe.view.flags = BRD_VIEW_HAS_CARET;
    }
    info = &safe;

    WCHAR dir[MAX_PATH] = L"";

    size_t snap_len = 0;
    uint8_t *snap = brd_doc_snapshot(doc, &snap_len);
    if (!snap) {
        win_log(WIN_LOG_ERROR, "recovery: snapshot failed");
        return false;
    }
    if (snap_len > UINT32_MAX) {
        free(snap);
        return false;
    }

    /* A claim left tracked from a failed unclaim is put back first, so the
     * next launch can find it by the regular .brd scan. */
    if (inout_file[0]) {
        WCHAR base[MAX_PATH];
        if (win_recovery_unclaim(inout_file, base))
            wcscpy(inout_file, base);
    }

    WCHAR final[MAX_PATH];
    if (inout_file[0]) {
        wcscpy(final, inout_file);
    } else {
        if (!recovery_dir(dir)) {
            free(snap);
            win_log(WIN_LOG_ERROR, "recovery: cannot prepare directory");
            return false;
        }
        bool made = false;
        for (unsigned attempt = 0; attempt < 64 && !made; attempt++) {
            ULONGLONG tick = GetTickCount64();
            int k = swprintf(final, MAX_PATH, L"%ls\\rec-%lu-%I64u-%u.brd",
                             dir, (unsigned long)GetCurrentProcessId(),
                             tick, attempt);
            if (k > 0 && k < MAX_PATH
                && GetFileAttributesW(final) == INVALID_FILE_ATTRIBUTES)
                made = true;
        }
        if (!made) {
            free(snap);
            win_log(WIN_LOG_ERROR, "recovery: cannot pick a file name");
            return false;
        }
    }

    if (!force && !lock_acquire(final)) {
        free(snap);
        return false;
    }

    WCHAR tmp[MAX_PATH];
    int t = swprintf(tmp, MAX_PATH, L"%ls.tmp", final);
    if (t <= 0 || t >= MAX_PATH) {
        free(snap);
        return false;
    }

    size_t path_chars = wcslen(info->path);
    if (path_chars >= MAX_PATH) {
        free(snap);
        return false;
    }
    size_t header_size = (size_t)REC_FIXED + path_chars * sizeof(WCHAR);
    uint8_t hdr[REC_FIXED + MAX_PATH * 2];
    if (header_size > sizeof(hdr)) {
        free(snap);
        return false;
    }

    Wr w = { hdr, 0, header_size, true };
    wr_u32(&w, REC_MAGIC);
    wr_u16(&w, REC_VERSION);
    wr_u16(&w, 0);
    wr_u32(&w, (uint32_t)header_size);
    wr_u32(&w, (uint32_t)snap_len);
    wr_u64(&w, now_ft());
    wr_u32(&w, (uint32_t)path_chars);
    for (size_t i = 0; i < path_chars; i++)
        wr_u16(&w, (uint16_t)info->path[i]);
    wr_u32(&w, (uint32_t)info->save_encoding);
    wr_u32(&w, info->save_bom ? 1u : 0u);
    wr_u32(&w, (uint32_t)info->eol_policy);
    for (size_t i = 0; i < 16; i++)
        wr_u8(&w, i < sizeof(info->lang) ? (uint8_t)info->lang[i] : 0);
    wr_u32(&w, info->disk.exists ? 1u : 0u);
    wr_u64(&w, (uint64_t)info->disk.size);
    wr_u64(&w, ft_to_u64(&info->disk.mtime));
    wr_u32(&w, info->view.flags);
    wr_i32(&w, info->view.caret_row);
    wr_i32(&w, info->view.caret_col);
    wr_i32(&w, info->view.caret_cell);
    wr_u64(&w, info->view.src_off);
    wr_u64(&w, info->view.src_line_off);
    wr_u32(&w, info->view.src_at_eol ? 1u : 0u);
    wr_u32(&w, info->view.caret_affinity ? 1u : 0u);
    wr_i32(&w, info->view.h_scroll);
    wr_i32(&w, info->view.v_scroll);
    wr_u32(&w, (uint32_t)sizeof(WINDOWPLACEMENT));
    wr_u32(&w, info->placement.flags);
    wr_u32(&w, info->placement.showCmd);
    wr_i32(&w, info->placement.ptMinPosition.x);
    wr_i32(&w, info->placement.ptMinPosition.y);
    wr_i32(&w, info->placement.ptMaxPosition.x);
    wr_i32(&w, info->placement.ptMaxPosition.y);
    wr_i32(&w, info->placement.rcNormalPosition.left);
    wr_i32(&w, info->placement.rcNormalPosition.top);
    wr_i32(&w, info->placement.rcNormalPosition.right);
    wr_i32(&w, info->placement.rcNormalPosition.bottom);
    if (!w.ok || w.off != header_size) {
        free(snap);
        return false;
    }

    WinFilePart parts[2] = {
        { hdr, header_size },
        { snap, snap_len },
    };
    DWORD werr = 0;
    bool ok = win_file_write_parts_direct(tmp, parts, 2, &werr);
    free(snap);
    if (!ok) {
        const char *tag = win_file_error_tag(werr);
        win_log(WIN_LOG_ERROR, "recovery: write failed: %ls (err %lu/%s)",
                tmp, (unsigned long)werr, tag ? tag : "other");
        DeleteFileW(tmp);
        return false;
    }
    if (!MoveFileExW(tmp, final,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        win_log(WIN_LOG_ERROR, "recovery: replace failed: %ls (err %lu)",
                final, GetLastError());
        DeleteFileW(tmp);
        return false;
    }

    if (!inout_file[0]) wcscpy(inout_file, final);
    win_log(WIN_LOG_INFO, "recovery: wrote %ls (%Iu bytes)", final, snap_len);
    return true;
}

bool win_recovery_write(BrdDoc *doc, const RecoveryInfo *info,
                        WCHAR inout_file[MAX_PATH])
{
    return rec_write(doc, info, inout_file, false);
}

bool win_recovery_write_forced(BrdDoc *doc, const RecoveryInfo *info,
                               WCHAR inout_file[MAX_PATH])
{
    return rec_write(doc, info, inout_file, true);
}

bool win_recovery_peek(const WCHAR *file, RecoveryInfo *info)
{
    RecoveryInfo tmp;
    if (!info || !recovery_read_header(file, &tmp, NULL, NULL, NULL))
        return false;
    *info = tmp;
    return true;
}

bool win_recovery_unclaim(const WCHAR *claim, WCHAR out_file[MAX_PATH])
{
    WCHAR base[MAX_PATH];
    if (!claim || !out_file || !claim_base(claim, base, NULL)) return false;
    if (!MoveFileExW(claim, base, MOVEFILE_WRITE_THROUGH)) {
        win_log(WIN_LOG_WARN, "recovery: unclaim failed: %ls (err %lu)",
                claim, GetLastError());
        return false;
    }
    wcscpy(out_file, base);
    return true;
}

BrdDoc *win_recovery_load(const WCHAR *file, FloPool *pool,
                          RecoveryInfo *info, BrdFile **out_file)
{
    return win_recovery_load_ex(file, pool, info, out_file, NULL);
}

static const char *recovery_status_name(WinRecoveryLoadStatus s)
{
    switch (s) {
    case WIN_RECOVERY_LOAD_NO_POOL:   return "pool budget";
    case WIN_RECOVERY_LOAD_NO_MEMORY: return "out of memory";
    case WIN_RECOVERY_LOAD_IO:        return "I/O error";
    case WIN_RECOVERY_LOAD_OK:        return "ok";
    default:                          return "invalid";
    }
}

BrdDoc *win_recovery_load_ex(const WCHAR *file, FloPool *pool,
                             RecoveryInfo *info, BrdFile **out_file,
                             WinRecoveryLoadStatus *out_status)
{
    if (out_status) *out_status = WIN_RECOVERY_LOAD_INVALID;
    if (out_file) *out_file = NULL;

    HANDLE h = CreateFileW(file, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        if (out_status) {
            DWORD e = GetLastError();
            *out_status = (e == ERROR_FILE_NOT_FOUND
                           || e == ERROR_PATH_NOT_FOUND)
                ? WIN_RECOVERY_LOAD_INVALID : WIN_RECOVERY_LOAD_IO;
        }
        return NULL;
    }

    RecoveryInfo tmp;
    uint32_t header_size = 0, snap_len = 0;
    if (!read_header_handle(h, &tmp, &header_size, &snap_len, &tmp.time_ft)
        || snap_len < 32 || snap_len > REC_MAX_BYTES) {
        CloseHandle(h);
        return NULL;
    }

    uint8_t *snap = (uint8_t *)malloc(snap_len);
    if (!snap) {
        if (out_status) *out_status = WIN_RECOVERY_LOAD_NO_MEMORY;
        CloseHandle(h);
        return NULL;
    }
    LARGE_INTEGER off;
    off.QuadPart = (LONGLONG)header_size;
    bool ok = SetFilePointerEx(h, off, NULL, FILE_BEGIN) != 0;
    DWORD got = 0;
    if (ok) ok = ReadFile(h, snap, snap_len, &got, NULL) && got == snap_len;
    CloseHandle(h);
    if (!ok) {
        if (out_status) *out_status = WIN_RECOVERY_LOAD_IO;
        free(snap);
        return NULL;
    }

    BrdDocLoadStatus core = BRD_DOC_LOAD_INVALID;
    BrdDoc *doc = brd_doc_from_snapshot_ex(snap, snap_len, pool, &core);
    if (!doc) {
        if (out_status) {
            *out_status = core == BRD_DOC_LOAD_POOL
                ? WIN_RECOVERY_LOAD_NO_POOL
                : core == BRD_DOC_LOAD_OOM
                    ? WIN_RECOVERY_LOAD_NO_MEMORY
                    : WIN_RECOVERY_LOAD_INVALID;
        }
        free(snap);
        win_log(WIN_LOG_ERROR, "recovery: snapshot rejected by core (%s)",
                recovery_status_name(out_status ? *out_status
                                                : WIN_RECOVERY_LOAD_INVALID));
        return NULL;
    }
    free(snap);
    if (!lock_acquire(file)) {
        if (out_status) *out_status = WIN_RECOVERY_LOAD_IO;
        if (doc->file) brd_file_close(doc->file);
        brd_doc_close(doc);
        return NULL;
    }
    if (out_status) *out_status = WIN_RECOVERY_LOAD_OK;
    if (info) *info = tmp;
    if (out_file) *out_file = doc->file;
    return doc;
}

bool win_recovery_delete(const WCHAR *file)
{
    if (!file || !file[0]) return true;
    if (DeleteFileW(file)) {
        lock_release_for(file);
        return true;
    }
    DWORD e = GetLastError();
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return true;
    win_log(WIN_LOG_WARN, "recovery: delete failed: %ls (err %lu)", file, e);
    return false;
}

bool win_recovery_quarantine(const WCHAR *file, const WCHAR *tag,
                             WCHAR out_quarantined[MAX_PATH])
{
    if (out_quarantined) out_quarantined[0] = 0;
    if (!file || !file[0] || !tag || !tag[0]) return false;

    for (unsigned attempt = 0; attempt < 64; attempt++) {
        WCHAR dst[MAX_PATH];
        int k = attempt
            ? swprintf(dst, MAX_PATH, L"%ls.%ls.%u", file, tag, attempt)
            : swprintf(dst, MAX_PATH, L"%ls.%ls", file, tag);
        if (k <= 0 || k >= MAX_PATH) return false;
        if (GetFileAttributesW(dst) != INVALID_FILE_ATTRIBUTES) continue;
        if (!MoveFileExW(file, dst, MOVEFILE_WRITE_THROUGH)) {
            win_log(WIN_LOG_WARN, "recovery: quarantine failed: %ls (err %lu)",
                    file, GetLastError());
            return false;
        }
        win_log(WIN_LOG_WARN, "recovery: quarantined %ls as %ls", file, dst);
        lock_release_for(file);
        if (out_quarantined) wcscpy(out_quarantined, dst);
        return true;
    }
    win_log(WIN_LOG_WARN, "recovery: no free quarantine name for %ls", file);
    return false;
}

typedef struct {
    WCHAR    path[MAX_PATH];
    WCHAR    orig[MAX_PATH];
    uint64_t time;
} RecCand;

static int cand_cmp(const void *pa, const void *pb)
{
    const RecCand *a = (const RecCand *)pa;
    const RecCand *b = (const RecCand *)pb;
    if (a->time < b->time) return 1;
    if (a->time > b->time) return -1;
    return 0;
}

bool win_recovery_claim_next(const WCHAR *only_path, WCHAR out_claim[MAX_PATH])
{
    if (!out_claim) return false;
    out_claim[0] = 0;

    WCHAR dir[MAX_PATH];
    if (!recovery_dir(dir)) return false;

    WCHAR pattern[MAX_PATH];
    if (swprintf(pattern, MAX_PATH, L"%ls\\*.brd", dir) <= 0) return false;

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return false;

    RecCand *cands = NULL;
    size_t count = 0, cap = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        WCHAR path[MAX_PATH];
        if (swprintf(path, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName) <= 0)
            continue;
        if (lock_live(path)) {
            win_log(WIN_LOG_INFO, "recovery: skipped live container: %ls",
                    path);
            continue;
        }

        RecoveryInfo info;
        uint64_t time_ft = 0;
        if (!recovery_read_header(path, &info, NULL, NULL, &time_ft))
            continue;

        if (count == cap) {
            size_t ncap = cap ? cap * 2 : 8;
            RecCand *nc = (RecCand *)realloc(cands, ncap * sizeof(*nc));
            if (!nc) {
                free(cands);
                FindClose(h);
                return false;
            }
            cands = nc;
            cap = ncap;
        }
        wcscpy(cands[count].path, path);
        wcsncpy(cands[count].orig, info.path, MAX_PATH - 1);
        cands[count].orig[MAX_PATH - 1] = 0;
        cands[count].time = time_ft;
        count++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    if (!count) {
        free(cands);
        return false;
    }

    if (only_path && only_path[0]) {
        WCHAR want[MAX_PATH];
        if (!win_path_lexical(only_path, want) || !want[0]) {
            free(cands);
            return false;
        }
        size_t kept = 0;
        for (size_t i = 0; i < count; i++) {
            if (CompareStringOrdinal(cands[i].orig, -1, want, -1, TRUE)
                == CSTR_EQUAL)
                cands[kept++] = cands[i];
        }
        if (kept == 0) {
            if (!win_path_canonical(only_path, want) || !want[0]) {
                free(cands);
                return false;
            }
            for (size_t i = 0; i < count; i++) {
                if (CompareStringOrdinal(cands[i].orig, -1, want, -1, TRUE)
                    == CSTR_EQUAL)
                    cands[kept++] = cands[i];
            }
        }
        count = kept;
        if (!count) {
            free(cands);
            return false;
        }
    }
    qsort(cands, count, sizeof(*cands), cand_cmp);

    bool found = false;
    for (size_t i = 0; i < count && !found; i++) {
        WCHAR claim[MAX_PATH];
        int k = swprintf(claim, MAX_PATH, L"%ls.%lu.claim", cands[i].path,
                         (unsigned long)GetCurrentProcessId());
        if (k <= 0 || k >= MAX_PATH) continue;
        /* A leftover claim under our own pid may come from a previous
         * process whose pid was recycled: preserve it. */
        if (GetFileAttributesW(claim) != INVALID_FILE_ATTRIBUTES)
            win_recovery_quarantine(claim, L"orphan", NULL);
        if (MoveFileExW(cands[i].path, claim, 0)) {
            touch_now(claim);
            wcscpy(out_claim, claim);
            win_log(WIN_LOG_INFO, "recovery: claimed %ls", claim);
            found = true;
        }
    }
    free(cands);
    return found;
}

static bool older_than(const FILETIME *ft, uint64_t secs)
{
    ULARGE_INTEGER a, now;
    FILETIME nf;
    a.LowPart  = ft->dwLowDateTime;
    a.HighPart = ft->dwHighDateTime;
    GetSystemTimeAsFileTime(&nf);
    now.LowPart  = nf.dwLowDateTime;
    now.HighPart = nf.dwHighDateTime;
    if (now.QuadPart <= a.QuadPart) return false;
    return now.QuadPart - a.QuadPart > secs * 10000000ull;
}

/* Collects file names first: deleting during FindFirstFile enumeration
 * may skip entries depending on the file system. */
static WCHAR *scan_files(const WCHAR *dir, const WCHAR *spec, size_t *count,
                         FILETIME **times)
{
    *count = 0;
    *times = NULL;
    WCHAR pattern[MAX_PATH];
    if (swprintf(pattern, MAX_PATH, L"%ls\\%ls", dir, spec) <= 0)
        return NULL;

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return NULL;

    WCHAR *paths = NULL;
    FILETIME *ts = NULL;
    size_t cap = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (*count == cap) {
            size_t ncap = cap ? cap * 2 : 16;
            WCHAR *np = (WCHAR *)realloc(paths, ncap * MAX_PATH * sizeof(WCHAR));
            FILETIME *nt = (FILETIME *)realloc(ts, ncap * sizeof(*nt));
            if (!np || !nt) {
                free(np ? np : paths);
                free(nt ? nt : ts);
                FindClose(h);
                *count = 0;
                return NULL;
            }
            paths = np;
            ts = nt;
            cap = ncap;
        }
        if (swprintf(paths + *count * MAX_PATH, MAX_PATH, L"%ls\\%ls",
                     dir, fd.cFileName) > 0) {
            ts[*count] = fd.ftLastWriteTime;
            (*count)++;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    *times = ts;
    return paths;
}

static bool claim_owner_alive(DWORD pid)
{
    if (pid == 0) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,
                           FALSE, pid);
    if (!h) return false;
    DWORD code = 0;
    bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
}

void win_recovery_cleanup(void)
{
    WCHAR dir[MAX_PATH];
    if (!recovery_dir(dir)) return;

    size_t count = 0;
    FILETIME *times = NULL;
    WCHAR *paths = scan_files(dir, L"*.brd", &count, &times);
    for (size_t i = 0; i < count; i++) {
        WCHAR *path = paths + i * MAX_PATH;
        if (lock_live(path)) continue;
        RecoveryInfo info;
        if (recovery_read_header(path, &info, NULL, NULL, NULL))
            continue;
        uint16_t version = 0;
        if (recovery_probe(path, &version) == REC_PROBE_FOREIGN) {
            win_log(WIN_LOG_WARN,
                    "recovery: keeping snapshot of version %u: %ls",
                    (unsigned)version, path);
            continue;
        }
        win_log(WIN_LOG_WARN, "recovery: quarantining invalid %ls", path);
        win_recovery_quarantine(path, L"bad", NULL);
    }
    free(paths);
    free(times);

    paths = scan_files(dir, L"*.tmp", &count, &times);
    for (size_t i = 0; i < count; i++) {
        if (!older_than(&times[i], REC_STALE_SECS)) continue;
        win_log(WIN_LOG_INFO, "recovery: dropping stale %ls",
                paths + i * MAX_PATH);
        DeleteFileW(paths + i * MAX_PATH);
    }
    free(paths);
    free(times);

    paths = scan_files(dir, L"*.claim", &count, &times);
    for (size_t i = 0; i < count; i++) {
        WCHAR *path = paths + i * MAX_PATH;
        WCHAR base[MAX_PATH];
        DWORD pid = 0;
        if (!claim_base(path, base, &pid)) continue;
        if (claim_owner_alive(pid)) {
            win_log(WIN_LOG_INFO, "recovery: keeping live claim %ls", path);
            continue;
        }
        /* A fresh dead claim may belong to the parent->child handoff:
         * the claim keeps the parent's pid while the child starts. */
        if (!older_than(&times[i], REC_CLAIM_GRACE_SECS)) {
            win_log(WIN_LOG_INFO, "recovery: keeping young dead claim %ls",
                    path);
            continue;
        }
        if (win_recovery_unclaim(path, base))
            win_log(WIN_LOG_INFO, "recovery: reclaimed stale %ls", path);
    }
    free(paths);
    free(times);
}

bool win_recovery_status_retryable(WinRecoveryLoadStatus status)
{
    return status == WIN_RECOVERY_LOAD_NO_POOL
        || status == WIN_RECOVERY_LOAD_NO_MEMORY
        || status == WIN_RECOVERY_LOAD_IO;
}

int win_recovery_restore_loop(const WinRecoveryRestoreOps *ops)
{
    if (!ops || !ops->claim || !ops->install) return 0;
    WCHAR claim[MAX_PATH];
    while (ops->claim(ops->ud, claim)) {
        WinRecoveryLoadStatus status = WIN_RECOVERY_LOAD_INVALID;
        if (ops->install(ops->ud, claim, &status)) return 1;
        if (ops->fail) ops->fail(ops->ud, claim, status);
        if (win_recovery_status_retryable(status)) return 0;
    }
    return 0;
}
