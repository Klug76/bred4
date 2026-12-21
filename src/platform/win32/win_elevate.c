#define _CRT_SECURE_NO_WARNINGS
#include "win_elevate.h"
#include "win_log.h"
#include <bcrypt.h>
#include <commctrl.h>
#include <objbase.h>
#include <process.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define WIN_ELEVATE_CONNECT_TIMEOUT_MS 30000u
#define WIN_ELEVATE_IO_TIMEOUT_MS 120000u
#define WIN_ELEVATE_PROCESS_WAIT_MS 30000u
#define WIN_ELEVATE_RES_FLAG_FINAL_ID 1u

static const uint8_t k_req_magic[8] = { 'B','R','D','4','P','I','P','1' };
static const uint8_t k_res_magic[8] = { 'B','R','D','4','R','E','S','1' };

_Static_assert(WIN_ELEVATE_REQ_FIXED == 116u, "request header size");
_Static_assert(WIN_ELEVATE_RES_FIXED == 144u, "response header size");

static uint64_t ft_u64(FILETIME ft)
{
    return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put64(uint8_t *p, uint64_t v)
{
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t get64(const uint8_t *p)
{
    return (uint64_t)get32(p) | ((uint64_t)get32(p + 4) << 32);
}

uint32_t win_elevate_proto_exit_code(WinElevateProtoStatus status)
{
    switch (status) {
    case WIN_ELEVATE_PROTO_OK: return 0;
    case WIN_ELEVATE_PROTO_CHANGED: return 10;
    case WIN_ELEVATE_PROTO_WRITE_FAILED: return 11;
    case WIN_ELEVATE_PROTO_CANCELLED: return 12;
    case WIN_ELEVATE_PROTO_BAD_REQUEST: return 13;
    case WIN_ELEVATE_PROTO_NOT_ELEVATED: return 14;
    case WIN_ELEVATE_PROTO_VERIFY_FAILED: return 15;
    default: return 13;
    }
}

bool win_elevate_proto_from_exit_code(DWORD code, WinElevateProtoStatus *out)
{
    if (!out) return false;
    switch (code) {
    case 0: *out = WIN_ELEVATE_PROTO_OK; return true;
    case 10: *out = WIN_ELEVATE_PROTO_CHANGED; return true;
    case 11: *out = WIN_ELEVATE_PROTO_WRITE_FAILED; return true;
    case 12: *out = WIN_ELEVATE_PROTO_CANCELLED; return true;
    case 13: *out = WIN_ELEVATE_PROTO_BAD_REQUEST; return true;
    case 14: *out = WIN_ELEVATE_PROTO_NOT_ELEVATED; return true;
    case 15: *out = WIN_ELEVATE_PROTO_VERIFY_FAILED; return true;
    default: return false;
    }
}

bool win_elevate_encode_request_header(const WinElevateRequestHeader *req,
                                       uint8_t out[WIN_ELEVATE_REQ_FIXED])
{
    if (!req || !out) return false;
    uint8_t *p = out;
    memcpy(p, k_req_magic, 8); p += 8;
    put32(p, WIN_ELEVATE_PROTOCOL_VERSION); p += 4;
    put32(p, req->flags); p += 4;
    put32(p, req->target_chars); p += 4;
    memcpy(p, req->nonce, 16); p += 16;
    put32(p, req->parent_pid); p += 4;
    put64(p, req->parent_creation_time); p += 8;
    put64(p, req->baseline_size); p += 8;
    put64(p, req->baseline_mtime); p += 8;
    put32(p, req->baseline_volume); p += 4;
    put64(p, req->baseline_index); p += 8;
    put64(p, req->payload_size); p += 8;
    memcpy(p, req->payload_sha256, 32);
    return true;
}

bool win_elevate_decode_request_header(
    const uint8_t in[WIN_ELEVATE_REQ_FIXED], WinElevateRequestHeader *out)
{
    if (!in || !out) return false;
    memset(out, 0, sizeof *out);
    if (memcmp(in, k_req_magic, 8) != 0) return false;
    const uint8_t *p = in + 8;
    uint32_t ver = get32(p); p += 4;
    if (ver != WIN_ELEVATE_PROTOCOL_VERSION) return false;
    out->flags = get32(p); p += 4;
    if (out->flags & ~1u) return false;
    out->target_chars = get32(p); p += 4;
    memcpy(out->nonce, p, 16); p += 16;
    out->parent_pid = get32(p); p += 4;
    out->parent_creation_time = get64(p); p += 8;
    out->baseline_size = get64(p); p += 8;
    out->baseline_mtime = get64(p); p += 8;
    out->baseline_volume = get32(p); p += 4;
    out->baseline_index = get64(p); p += 8;
    out->payload_size = get64(p); p += 8;
    memcpy(out->payload_sha256, p, 32);
    return true;
}

bool win_elevate_encode_response_header(
    const WinElevateResponseHeader *res, uint8_t out[WIN_ELEVATE_RES_FIXED])
{
    if (!res || !out) return false;
    uint8_t *p = out;
    memcpy(p, k_res_magic, 8); p += 8;
    put32(p, WIN_ELEVATE_PROTOCOL_VERSION); p += 4;
    put32(p, res->status); p += 4;
    put32(p, res->winerr); p += 4;
    put32(p, res->flags); p += 4;
    memcpy(p, res->nonce, 16); p += 16;
    put64(p, res->payload_size); p += 8;
    memcpy(p, res->payload_sha256, 32); p += 32;
    put64(p, res->final_size); p += 8;
    memcpy(p, res->final_sha256, 32); p += 32;
    put32(p, res->final_volume); p += 4;
    put64(p, res->final_index); p += 8;
    put64(p, res->final_mtime); p += 8;
    put32(p, res->final_attrs); p += 4;
    return true;
}

bool win_elevate_decode_response_header(
    const uint8_t in[WIN_ELEVATE_RES_FIXED], WinElevateResponseHeader *out)
{
    if (!in || !out) return false;
    memset(out, 0, sizeof *out);
    if (memcmp(in, k_res_magic, 8) != 0) return false;
    const uint8_t *p = in + 8;
    uint32_t ver = get32(p); p += 4;
    if (ver != WIN_ELEVATE_PROTOCOL_VERSION) return false;
    out->status = get32(p); p += 4;
    out->winerr = get32(p); p += 4;
    out->flags = get32(p); p += 4;
    memcpy(out->nonce, p, 16); p += 16;
    out->payload_size = get64(p); p += 8;
    memcpy(out->payload_sha256, p, 32); p += 32;
    out->final_size = get64(p); p += 8;
    memcpy(out->final_sha256, p, 32); p += 32;
    out->final_volume = get32(p); p += 4;
    out->final_index = get64(p); p += 8;
    out->final_mtime = get64(p); p += 8;
    out->final_attrs = get32(p); p += 4;
    return true;
}

typedef struct {
    BCRYPT_ALG_HANDLE  alg;
    BCRYPT_HASH_HANDLE hash;
    uint8_t           *obj;
} ShaCtx;

static void sha_abort(ShaCtx *c)
{
    if (!c) return;
    if (c->hash) BCryptDestroyHash(c->hash);
    if (c->alg) BCryptCloseAlgorithmProvider(c->alg, 0);
    if (c->obj) free(c->obj);
    memset(c, 0, sizeof *c);
}

static bool sha_start(ShaCtx *c)
{
    if (!c) return false;
    memset(c, 0, sizeof *c);
    BCRYPT_ALG_HANDLE alg = NULL;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0)
        != 0)
        return false;
    DWORD obj_len = 0, got = 0;
    if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&obj_len,
                          sizeof obj_len, &got, 0) != 0) {
        BCryptCloseAlgorithmProvider(alg, 0);
        return false;
    }
    uint8_t *obj = (uint8_t *)malloc(obj_len);
    if (!obj) {
        BCryptCloseAlgorithmProvider(alg, 0);
        return false;
    }
    BCRYPT_HASH_HANDLE hash = NULL;
    if (BCryptCreateHash(alg, &hash, obj, obj_len, NULL, 0, 0) != 0) {
        free(obj);
        BCryptCloseAlgorithmProvider(alg, 0);
        return false;
    }
    c->alg = alg;
    c->hash = hash;
    c->obj = obj;
    return true;
}

static bool sha_update(ShaCtx *c, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t off = 0;
    while (off < len) {
        size_t left = len - off;
        ULONG chunk = left > 0x7FFFFFFFu ? 0x7FFFFFFFu : (ULONG)left;
        if (BCryptHashData(c->hash, (PUCHAR)(uintptr_t)(p + off), chunk, 0)
            != 0)
            return false;
        off += chunk;
    }
    return true;
}

static bool sha_finish(ShaCtx *c, uint8_t out[32])
{
    bool ok = BCryptFinishHash(c->hash, out, 32, 0) == 0;
    sha_abort(c);
    return ok;
}

bool win_elevate_sha256(const uint8_t *data, size_t len, uint8_t out[32])
{
    if (!out || (!data && len)) return false;
    ShaCtx c;
    if (!sha_start(&c)) return false;
    bool ok = sha_update(&c, data, len);
    if (ok && !sha_finish(&c, out)) return false;
    if (!ok) sha_abort(&c);
    return ok;
}

static bool sha_file(const WCHAR *path, uint8_t out[32], uint64_t *out_size,
                     DWORD *out_err)
{
    if (out_size) *out_size = 0;
    if (out_err) *out_err = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        if (out_err) *out_err = GetLastError();
        return false;
    }
    ShaCtx c;
    if (!sha_start(&c)) {
        CloseHandle(h);
        if (out_err) *out_err = ERROR_NOT_ENOUGH_MEMORY;
        return false;
    }
    uint8_t buf[65536];
    uint64_t total = 0;
    bool ok = true;
    for (;;) {
        DWORD rd = 0;
        if (!ReadFile(h, buf, sizeof buf, &rd, NULL)) {
            if (out_err) *out_err = GetLastError();
            ok = false;
            break;
        }
        if (rd == 0) break;
        if (!sha_update(&c, buf, rd)) {
            if (out_err) *out_err = ERROR_NOT_ENOUGH_MEMORY;
            ok = false;
            break;
        }
        total += rd;
    }
    CloseHandle(h);
    if (!ok) {
        sha_abort(&c);
        return false;
    }
    if (!sha_finish(&c, out)) {
        if (out_err) *out_err = ERROR_NOT_ENOUGH_MEMORY;
        return false;
    }
    if (out_size) *out_size = total;
    return true;
}

static bool token_elevated(bool *out_elevated, DWORD *out_err)
{
    if (out_elevated) *out_elevated = false;
    if (out_err) *out_err = 0;
    HANDLE tok = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        if (out_err) *out_err = GetLastError();
        return false;
    }
    TOKEN_ELEVATION te;
    DWORD got = 0;
    bool ok = GetTokenInformation(tok, TokenElevation, &te, sizeof te, &got)
           != FALSE;
    DWORD err = ok ? 0 : GetLastError();
    CloseHandle(tok);
    if (!ok) {
        if (out_err) *out_err = err;
        return false;
    }
    if (out_elevated) *out_elevated = te.TokenIsElevated != 0;
    return true;
}

static bool process_creation_time(HANDLE proc, uint64_t *out)
{
    FILETIME creation, exit_t, kernel, user;
    if (!GetProcessTimes(proc, &creation, &exit_t, &kernel, &user))
        return false;
    if (out) *out = ft_u64(creation);
    return true;
}

static bool current_user_sid(WCHAR out[128])
{
    if (!out || !out[0]) return false;
    HANDLE tok = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
        return false;
    DWORD need = 0;
    GetTokenInformation(tok, TokenUser, NULL, 0, &need);
    if (need == 0) {
        CloseHandle(tok);
        return false;
    }
    uint8_t *buf = (uint8_t *)malloc(need);
    if (!buf) {
        CloseHandle(tok);
        return false;
    }
    bool ok = GetTokenInformation(tok, TokenUser, buf, need, &need) != FALSE;
    CloseHandle(tok);
    if (!ok) {
        free(buf);
        return false;
    }
    TOKEN_USER *tu = (TOKEN_USER *)buf;
    LPWSTR s = NULL;
    ok = ConvertSidToStringSidW(tu->User.Sid, &s) != FALSE;
    if (ok && s) {
        if (wcslen(s) >= 128) ok = false;
        else wcscpy(out, s);
        LocalFree(s);
    }
    free(buf);
    return ok;
}

static bool validate_target_path_ex(const WCHAR *path, WCHAR norm[MAX_PATH],
                                    WinElevateGuard *reason)
{
    if (reason) *reason = WIN_ELEVATE_GUARD_BAD_PATH;
    if (!path || !path[0]) return false;
    if (!win_path_is_absolute_lexical(path)) {
        if (reason) *reason = WIN_ELEVATE_GUARD_BAD_PATH;
        return false;
    }
    WCHAR n[MAX_PATH];
    if (!win_path_lexical(path, n) || !n[0]) return false;
    if (!win_path_is_absolute_lexical(n)) return false;
    WinPathMedia media = win_path_media_class(n);
    if (media == WIN_PATH_MEDIA_REMOTE) {
        if (reason) *reason = WIN_ELEVATE_GUARD_REMOTE;
        return false;
    }
    if (media != WIN_PATH_MEDIA_FIXED && media != WIN_PATH_MEDIA_RAMDISK)
        return false;
    if (!(n[1] == L':' && n[2] == L'\\')) return false;
    for (const WCHAR *p = n + 2; *p; p++)
        if (*p == L':') return false;
    if (norm) wcscpy(norm, n);
    if (reason) *reason = WIN_ELEVATE_GUARD_OK;
    return true;
}

bool win_elevate_validate_target_path(const WCHAR *path,
                                      WCHAR norm[MAX_PATH])
{
    return validate_target_path_ex(path, norm, NULL);
}

bool win_elevate_display_path(const WCHAR *path, WCHAR *out, size_t cap)
{
    if (!out || cap == 0) return false;
    out[0] = 0;
    if (!path) return false;
    const WCHAR *src = path;
    if (wcsncmp(src, L"\\\\?\\UNC\\", 8) == 0) {
        if (cap < 3) return false;
        out[0] = L'\\';
        out[1] = L'\\';
        size_t o = 2;
        src += 8;
        while (*src && o + 1 < cap) out[o++] = *src++;
        out[o] = 0;
        return true;
    }
    if (wcsncmp(src, L"\\\\?\\", 4) == 0) src += 4;
    size_t o = 0;
    for (; *src && o + 1 < cap; src++) {
        WCHAR c = *src;
        bool bad = c < 0x20 || c == 0x7F
                || (c >= 0x202A && c <= 0x202E)
                || (c >= 0x2066 && c <= 0x2069)
                || c == 0x200E || c == 0x200F || c == 0x061C
                || (c >= 0x200B && c <= 0x200D) || c == 0xFEFF;
        out[o++] = bad ? L'?' : c;
    }
    out[o] = 0;
    return true;
}

static bool resolve_final_path(const WCHAR *path, bool target_existed,
                               WCHAR out[MAX_PATH * 2], size_t cap)
{
    if (!out || cap == 0) return false;
    out[0] = 0;
    WCHAR raw[MAX_PATH * 2];
    raw[0] = 0;
    if (target_existed) {
        HANDLE h = CreateFileW(path, FILE_READ_ATTRIBUTES,
                               FILE_SHARE_READ | FILE_SHARE_WRITE
                               | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD n = GetFinalPathNameByHandleW(h, raw,
                                                (DWORD)(sizeof(raw)
                                                        / sizeof(raw[0])),
                                                VOLUME_NAME_DOS);
            CloseHandle(h);
            if (n == 0 || n >= sizeof(raw) / sizeof(raw[0])) raw[0] = 0;
        }
    } else {
        const WCHAR *slash = NULL;
        for (const WCHAR *p = path; *p; p++)
            if (*p == L'\\' || *p == L'/') slash = p;
        if (slash && slash > path) {
            WCHAR dir[MAX_PATH];
            size_t dn = (size_t)(slash - path);
            if (dn < MAX_PATH) {
                memcpy(dir, path, dn * sizeof(WCHAR));
                dir[dn] = 0;
                const WCHAR *leaf = slash + 1;
                HANDLE h = CreateFileW(dir, FILE_READ_ATTRIBUTES,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       NULL, OPEN_EXISTING,
                                       FILE_FLAG_BACKUP_SEMANTICS, NULL);
                if (h != INVALID_HANDLE_VALUE) {
                    WCHAR rdir[MAX_PATH * 2];
                    DWORD n = GetFinalPathNameByHandleW(
                        h, rdir, (DWORD)(sizeof(rdir) / sizeof(rdir[0])),
                        VOLUME_NAME_DOS);
                    CloseHandle(h);
                    if (n > 0 && n < sizeof(rdir) / sizeof(rdir[0])) {
                        const WCHAR *r = rdir;
                        if (wcsncmp(r, L"\\\\?\\", 4) == 0) r += 4;
                        swprintf(raw, sizeof(raw) / sizeof(raw[0]),
                                 L"%ls\\%ls", r, leaf);
                    }
                }
            }
        }
    }
    if (!raw[0]) wcsncpy(raw, path, sizeof(raw) / sizeof(raw[0]) - 1);
    raw[sizeof(raw) / sizeof(raw[0]) - 1] = 0;
    return win_elevate_display_path(raw, out, cap);
}

WinElevateGuard win_elevate_guard(const WCHAR *path, WinElevateGuardInfo *out,
                                  DWORD *out_err)
{
    if (out) memset(out, 0, sizeof *out);
    if (out_err) *out_err = 0;
    if (!out) return WIN_ELEVATE_GUARD_BAD_PATH;

    bool elevated = false;
    DWORD err = 0;
    if (!token_elevated(&elevated, &err)) {
        if (out_err) *out_err = err;
        return WIN_ELEVATE_GUARD_TOKEN_ERROR;
    }
    if (elevated) return WIN_ELEVATE_GUARD_ELEVATED;

    WinElevateGuard reason = WIN_ELEVATE_GUARD_BAD_PATH;
    WCHAR norm[MAX_PATH];
    if (!validate_target_path_ex(path, norm, &reason))
        return reason;
    if (win_path_is_directory(norm)) return WIN_ELEVATE_GUARD_DIRECTORY;

    WinFileIdentity id;
    memset(&id, 0, sizeof id);
    if (!win_file_identity_get(norm, &id, &err)) {
        if (out_err) *out_err = err;
        return WIN_ELEVATE_GUARD_IDENTITY_ERROR;
    }
    if (id.exists && (id.attrs & FILE_ATTRIBUTE_READONLY))
        return WIN_ELEVATE_GUARD_READONLY;
    if (id.exists) {
        HANDLE h = CreateFileW(norm, GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE
                               | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            DWORD e = GetLastError();
            if (out_err) *out_err = e;
            if (e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION)
                return WIN_ELEVATE_GUARD_UNREADABLE;
            return WIN_ELEVATE_GUARD_IDENTITY_ERROR;
        }
        CloseHandle(h);
    }
    wcscpy(out->path, norm);
    out->baseline = id;
    out->target_existed = id.exists;
    return WIN_ELEVATE_GUARD_OK;
}

static WCHAR s_seen_path[MAX_PATH];
static bool s_seen_valid;
static WinFileIdentity s_seen_id;

void win_elevate_seen_reset(void)
{
    s_seen_path[0] = 0;
    s_seen_valid = false;
    memset(&s_seen_id, 0, sizeof s_seen_id);
}

void win_elevate_seen_set(const WCHAR *path, const WinFileIdentity *id)
{
    if (!path || !path[0] || !id || !id->exists) {
        win_elevate_seen_reset();
        return;
    }
    wcsncpy(s_seen_path, path, MAX_PATH - 1);
    s_seen_path[MAX_PATH - 1] = 0;
    s_seen_id = *id;
    s_seen_valid = true;
}

bool win_elevate_seen_matches(const WCHAR *path,
                              const WinFileIdentity *baseline,
                              bool target_existed)
{
    if (!s_seen_valid || !path || !baseline) return false;
    if (_wcsicmp(s_seen_path, path) != 0) return false;
    if (target_existed != s_seen_id.exists) return false;
    if (!target_existed) return true;
    return baseline->exists && win_file_identity_equal(baseline, &s_seen_id);
}

typedef struct {
    HANDLE pipe;
    HANDLE event;
} ElevPipe;

static bool pipe_wait(ElevPipe *io, OVERLAPPED *ov, DWORD timeout_ms,
                      DWORD *got, DWORD *out_err)
{
    DWORD w = WaitForSingleObject(io->event, timeout_ms);
    if (w != WAIT_OBJECT_0) {
        CancelIoEx(io->pipe, ov);
        if (out_err) *out_err = ERROR_TIMEOUT;
        return false;
    }
    DWORD bytes = 0;
    if (!GetOverlappedResult(io->pipe, ov, &bytes, FALSE)) {
        if (out_err) *out_err = GetLastError();
        return false;
    }
    if (got) *got = bytes;
    return true;
}

static bool pipe_write_all(ElevPipe *io, const void *data, size_t len,
                           DWORD timeout_ms, DWORD *out_err)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t off = 0;
    while (off < len) {
        DWORD chunk = len - off > 65536u ? 65536u : (DWORD)(len - off);
        OVERLAPPED ov;
        memset(&ov, 0, sizeof ov);
        ResetEvent(io->event);
        ov.hEvent = io->event;
        DWORD wr = 0;
        BOOL ok = WriteFile(io->pipe, p + off, chunk, &wr, &ov);
        DWORD e = ok ? 0 : GetLastError();
        if (!ok && e != ERROR_IO_PENDING) {
            if (out_err) *out_err = e;
            return false;
        }
        DWORD got = 0;
        if (ok) {
            if (!GetOverlappedResult(io->pipe, &ov, &got, FALSE))
                got = wr;
        } else if (!pipe_wait(io, &ov, timeout_ms, &got, out_err)) {
            return false;
        }
        if (got == 0) got = wr;
        if (got == 0) {
            if (out_err) *out_err = ERROR_BROKEN_PIPE;
            return false;
        }
        off += got;
    }
    return true;
}

static bool pipe_read_all(ElevPipe *io, void *data, size_t len,
                          DWORD timeout_ms, DWORD *out_err)
{
    uint8_t *p = (uint8_t *)data;
    size_t off = 0;
    while (off < len) {
        DWORD chunk = len - off > 65536u ? 65536u : (DWORD)(len - off);
        OVERLAPPED ov;
        memset(&ov, 0, sizeof ov);
        ResetEvent(io->event);
        ov.hEvent = io->event;
        DWORD rd = 0;
        BOOL ok = ReadFile(io->pipe, p + off, chunk, &rd, &ov);
        DWORD e = ok ? 0 : GetLastError();
        if (!ok && e != ERROR_IO_PENDING) {
            if (out_err) *out_err = e;
            return false;
        }
        DWORD got = 0;
        if (ok) {
            if (!GetOverlappedResult(io->pipe, &ov, &got, FALSE))
                got = rd;
        } else if (!pipe_wait(io, &ov, timeout_ms, &got, out_err)) {
            return false;
        }
        if (got == 0) got = rd;
        if (got == 0) {
            if (out_err) *out_err = ERROR_BROKEN_PIPE;
            return false;
        }
        off += got;
    }
    return true;
}

static bool pipe_connect(HANDLE pipe, HANDLE ev, DWORD timeout_ms,
                         DWORD *out_err)
{
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    ResetEvent(ev);
    ov.hEvent = ev;
    BOOL c = ConnectNamedPipe(pipe, &ov);
    DWORD e = c ? 0 : GetLastError();
    if (c || e == ERROR_PIPE_CONNECTED) return true;
    if (e != ERROR_IO_PENDING) {
        if (out_err) *out_err = e;
        return false;
    }
    DWORD w = WaitForSingleObject(ev, timeout_ms);
    if (w != WAIT_OBJECT_0) {
        CancelIoEx(pipe, &ov);
        if (out_err) *out_err = ERROR_TIMEOUT;
        return false;
    }
    DWORD bytes = 0;
    if (!GetOverlappedResult(pipe, &ov, &bytes, FALSE)) {
        if (out_err) *out_err = GetLastError();
        return false;
    }
    return true;
}

static bool create_pipe(WCHAR pipe_name[256], uint8_t nonce[16],
                        HANDLE *out_pipe, DWORD *out_err)
{
    WCHAR sid[128];
    if (!current_user_sid(sid)) {
        if (out_err) *out_err = ERROR_NO_TOKEN;
        return false;
    }
    WCHAR sddl[256];
    int sn = swprintf(sddl, 256,
                      L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;%ls)", sid);
    if (sn <= 0 || sn >= 256) {
        if (out_err) *out_err = ERROR_INSUFFICIENT_BUFFER;
        return false;
    }
    for (int attempt = 0; attempt < 8; attempt++) {
        NTSTATUS bs = BCryptGenRandom(NULL, nonce, 16,
                                      BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        if (bs != 0) {
            if (out_err) *out_err = ERROR_GEN_FAILURE;
            return false;
        }
        const WCHAR hex[] = L"0123456789ABCDEF";
        WCHAR *pp = pipe_name
            + swprintf(pipe_name, 256, L"\\\\.\\pipe\\bred4-elevate-");
        for (int i = 0; i < 16; i++) {
            *pp++ = hex[nonce[i] >> 4];
            *pp++ = hex[nonce[i] & 0x0F];
        }
        *pp = 0;
        PSECURITY_DESCRIPTOR sd = NULL;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                sddl, SDDL_REVISION_1, &sd, NULL)) {
            if (out_err) *out_err = GetLastError();
            return false;
        }
        SECURITY_ATTRIBUTES sa;
        memset(&sa, 0, sizeof sa);
        sa.nLength = sizeof sa;
        sa.lpSecurityDescriptor = sd;
        HANDLE h = CreateNamedPipeW(
            pipe_name,
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED
            | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 65536,
            65536, 0, &sa);
        LocalFree(sd);
        if (h != INVALID_HANDLE_VALUE) {
            *out_pipe = h;
            return true;
        }
        DWORD e = GetLastError();
        if (e != ERROR_ACCESS_DENIED && e != ERROR_ALREADY_EXISTS
            && e != ERROR_PIPE_BUSY) {
            if (out_err) *out_err = e;
            return false;
        }
        if (out_err) *out_err = e;
    }
    return false;
}

static WinElevateStatus proto_to_parent(WinElevateProtoStatus ps)
{
    switch (ps) {
    case WIN_ELEVATE_PROTO_CHANGED: return WIN_ELEVATE_CHANGED;
    case WIN_ELEVATE_PROTO_WRITE_FAILED: return WIN_ELEVATE_WRITE_FAILED;
    case WIN_ELEVATE_PROTO_CANCELLED: return WIN_ELEVATE_CANCELLED_CHILD;
    case WIN_ELEVATE_PROTO_BAD_REQUEST: return WIN_ELEVATE_BAD_REQUEST;
    case WIN_ELEVATE_PROTO_NOT_ELEVATED: return WIN_ELEVATE_NOT_ELEVATED;
    case WIN_ELEVATE_PROTO_VERIFY_FAILED: return WIN_ELEVATE_VERIFY_FAILED;
    case WIN_ELEVATE_PROTO_OK: return WIN_ELEVATE_OK;
    default: return WIN_ELEVATE_PROTOCOL_ERROR;
    }
}

typedef struct {
    const WCHAR      *path;
    const uint8_t    *bytes;
    size_t            len;
    WinFileIdentity   baseline;
    bool              target_existed;
    WinElevateResult  result;
    HANDLE            done;
} ElevJob;

static bool launch_elevated_child(const WCHAR *pipe_name,
                                  PROCESS_INFORMATION *pi, DWORD *out_err)
{
    WCHAR exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        if (out_err) *out_err = ERROR_FILENAME_EXCED_RANGE;
        return false;
    }
    WCHAR params[2 * MAX_PATH];
    int pn = swprintf(params, ARRAYSIZE(params),
                      L"--elevated-save \"%ls\"", pipe_name);
    if (pn <= 0 || pn >= (int)ARRAYSIZE(params)) {
        if (out_err) *out_err = ERROR_INSUFFICIENT_BUFFER;
        return false;
    }
    SHELLEXECUTEINFOW si;
    memset(&si, 0, sizeof si);
    si.cbSize = sizeof si;
    si.fMask = SEE_MASK_NOCLOSEPROCESS;
    si.lpVerb = L"runas";
    si.lpFile = exe;
    si.lpParameters = params;
    si.lpDirectory = L"C:\\Windows\\System32";
    si.nShow = SW_SHOWNORMAL;
    BOOL ok = ShellExecuteExW(&si);
    if (!ok) {
        if (out_err) *out_err = GetLastError();
        return false;
    }
    if (!si.hProcess) {
        if (out_err) *out_err = ERROR_INVALID_HANDLE;
        return false;
    }
    memset(pi, 0, sizeof *pi);
    pi->hProcess = si.hProcess;
    return true;
}

static void verify_target_result(ElevJob *job, const uint8_t payload_sha[32],
                                 const WinElevateResponseHeader *resp,
                                 bool response_valid)
{
    HANDLE h = CreateFileW(job->path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        ShaCtx c;
        bool ok = sha_start(&c);
        uint8_t buf[65536];
        uint64_t total = 0;
        while (ok) {
            DWORD rd = 0;
            if (!ReadFile(h, buf, sizeof buf, &rd, NULL)) {
                ok = false;
                break;
            }
            if (rd == 0) break;
            if (!sha_update(&c, buf, rd)) {
                ok = false;
                break;
            }
            total += rd;
        }
        CloseHandle(h);
        uint8_t digest[32];
        if (ok) {
            ok = sha_finish(&c, digest);
        } else {
            sha_abort(&c);
        }
        if (ok && total == job->len
            && memcmp(digest, payload_sha, 32) == 0) {
            job->result.status = WIN_ELEVATE_OK;
            job->result.tier = 1;
            DWORD ierr = 0;
            (void)win_file_identity_get(job->path,
                                        &job->result.final_identity, &ierr);
            return;
        }
        job->result.status = WIN_ELEVATE_VERIFY_FAILED;
        job->result.winerr = ok ? ERROR_CRC : GetLastError();
        return;
    }
    DWORD open_err = GetLastError();
    bool result_ok = response_valid
        && resp->status == WIN_ELEVATE_PROTO_OK
        && (resp->flags & WIN_ELEVATE_RES_FLAG_FINAL_ID) != 0
        && resp->payload_size == job->len
        && memcmp(resp->payload_sha256, payload_sha, 32) == 0
        && resp->final_size == job->len
        && memcmp(resp->final_sha256, payload_sha, 32) == 0;
    if (!result_ok) {
        job->result.status = WIN_ELEVATE_VERIFY_FAILED;
        job->result.winerr = open_err;
        return;
    }
    WinFileIdentity fid;
    DWORD ierr = 0;
    if (!win_file_identity_get(job->path, &fid, &ierr) || !fid.exists) {
        job->result.status = WIN_ELEVATE_VERIFY_FAILED;
        job->result.winerr = open_err ? open_err : ierr;
        return;
    }
    bool match = fid.volume == resp->final_volume
              && fid.index == resp->final_index
              && fid.size == resp->final_size
              && fid.mtime == resp->final_mtime;
    if (job->target_existed)
        match = match
             && !win_file_identity_equal(&fid, &job->baseline);
    if (!match) {
        job->result.status = WIN_ELEVATE_VERIFY_FAILED;
        job->result.winerr = open_err;
        return;
    }
    job->result.status = WIN_ELEVATE_OK;
    job->result.tier = 2;
    job->result.final_identity = fid;
}

static void execute_elevation(ElevJob *job)
{
    memset(&job->result, 0, sizeof job->result);
    job->result.status = WIN_ELEVATE_PROTOCOL_ERROR;
    if (!job->path || job->len > WIN_ELEVATE_MAX_PAYLOAD) {
        job->result.status = WIN_ELEVATE_BAD_REQUEST;
        return;
    }
    uint8_t payload_sha[32];
    if (!win_elevate_sha256(job->bytes, job->len, payload_sha)) {
        job->result.winerr = ERROR_NOT_ENOUGH_MEMORY;
        return;
    }

    WCHAR pipe_name[256];
    uint8_t nonce[16];
    HANDLE pipe = INVALID_HANDLE_VALUE;
    DWORD err = 0;
    if (!create_pipe(pipe_name, nonce, &pipe, &err)) {
        job->result.winerr = err;
        return;
    }
    HANDLE ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!ev) {
        job->result.winerr = GetLastError();
        CloseHandle(pipe);
        return;
    }
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    if (!launch_elevated_child(pipe_name, &pi, &err)) {
        if (err == ERROR_CANCELLED)
            job->result.status = WIN_ELEVATE_CANCELLED_UAC;
        else {
            job->result.status = WIN_ELEVATE_LAUNCH_FAILED;
            job->result.winerr = err;
        }
        CloseHandle(ev);
        CloseHandle(pipe);
        return;
    }
    DWORD child_pid = GetProcessId(pi.hProcess);
    if (child_pid == 0) {
        job->result.status = WIN_ELEVATE_LAUNCH_FAILED;
        job->result.winerr = GetLastError();
        CloseHandle(pi.hProcess);
        CloseHandle(ev);
        CloseHandle(pipe);
        return;
    }

    ULONGLONG deadline = GetTickCount64() + WIN_ELEVATE_CONNECT_TIMEOUT_MS;
    bool connected = false;
    while (GetTickCount64() < deadline) {
        DWORD left = (DWORD)(deadline - GetTickCount64());
        if (left == 0) break;
        DWORD ce = 0;
        if (!pipe_connect(pipe, ev, left, &ce)) break;
        ULONG cpid = 0;
        BOOL gp = GetNamedPipeClientProcessId(pipe, &cpid);
        if (gp && (DWORD)cpid == child_pid) {
            connected = true;
            break;
        }
        DisconnectNamedPipe(pipe);
    }
    if (!connected) {
        job->result.status = WIN_ELEVATE_PROTOCOL_ERROR;
        job->result.winerr = ERROR_TIMEOUT;
        WaitForSingleObject(pi.hProcess, 1000);
        CloseHandle(pi.hProcess);
        CloseHandle(ev);
        CloseHandle(pipe);
        return;
    }

    WinElevateRequestHeader req;
    memset(&req, 0, sizeof req);
    req.flags = job->target_existed ? 1u : 0u;
    size_t chars = wcslen(job->path) + 1;
    req.target_chars = (uint32_t)chars;
    memcpy(req.nonce, nonce, 16);
    req.parent_pid = GetCurrentProcessId();
    uint64_t pct = 0;
    (void)process_creation_time(GetCurrentProcess(), &pct);
    req.parent_creation_time = pct;
    if (job->baseline.exists) {
        req.baseline_size = job->baseline.size;
        req.baseline_mtime = job->baseline.mtime;
        req.baseline_volume = job->baseline.volume;
        req.baseline_index = job->baseline.index;
    }
    req.payload_size = job->len;
    memcpy(req.payload_sha256, payload_sha, 32);
    uint8_t hdr[WIN_ELEVATE_REQ_FIXED];
    win_elevate_encode_request_header(&req, hdr);
    ElevPipe io = { pipe, ev };
    DWORD io_err = 0;
    bool sent = pipe_write_all(&io, hdr, sizeof hdr,
                               WIN_ELEVATE_IO_TIMEOUT_MS, &io_err);
    if (sent)
        sent = pipe_write_all(&io, job->path, chars * sizeof(WCHAR),
                              WIN_ELEVATE_IO_TIMEOUT_MS, &io_err);
    if (sent && job->len)
        sent = pipe_write_all(&io, job->bytes, job->len,
                              WIN_ELEVATE_IO_TIMEOUT_MS, &io_err);
    if (!sent) {
        job->result.status = WIN_ELEVATE_PROTOCOL_ERROR;
        job->result.winerr = io_err;
        WaitForSingleObject(pi.hProcess, 3000);
        CloseHandle(pi.hProcess);
        CloseHandle(ev);
        CloseHandle(pipe);
        return;
    }

    uint8_t res_buf[WIN_ELEVATE_RES_FIXED];
    memset(res_buf, 0, sizeof res_buf);
    DWORD res_err = 0;
    bool got_res = pipe_read_all(&io, res_buf, sizeof res_buf,
                                 WIN_ELEVATE_RESULT_TIMEOUT_MS, &res_err);
    WinElevateResponseHeader resp;
    memset(&resp, 0, sizeof resp);
    bool response_valid = false;
    if (got_res
        && win_elevate_decode_response_header(res_buf, &resp)
        && memcmp(resp.nonce, nonce, 16) == 0)
        response_valid = true;

    DWORD wait = WaitForSingleObject(pi.hProcess, WIN_ELEVATE_PROCESS_WAIT_MS);
    DWORD exit_code = 0;
    if (wait == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(ev);
    CloseHandle(pipe);
    if (wait != WAIT_OBJECT_0) {
        job->result.status = WIN_ELEVATE_PROTOCOL_ERROR;
        job->result.winerr = ERROR_TIMEOUT;
        return;
    }
    WinElevateProtoStatus ps;
    if (!win_elevate_proto_from_exit_code(exit_code, &ps)) {
        job->result.status = WIN_ELEVATE_PROTOCOL_ERROR;
        job->result.winerr = ERROR_INVALID_DATA;
        return;
    }
    if (ps != WIN_ELEVATE_PROTO_OK) {
        job->result.status = proto_to_parent(ps);
        job->result.winerr = response_valid ? resp.winerr : 0;
        return;
    }
    verify_target_result(job, payload_sha, &resp, response_valid);
}

static unsigned __stdcall elevate_worker(void *ud)
{
    ElevJob *job = (ElevJob *)ud;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED
                                     | COINIT_DISABLE_OLE1DDE);
    execute_elevation(job);
    if (SUCCEEDED(hr)) CoUninitialize();
    SetEvent(job->done);
    return 0;
}

static void restore_owner_foreground(HWND owner)
{
    if (!owner || GetForegroundWindow() == owner) return;
    if (IsIconic(owner)) ShowWindow(owner, SW_RESTORE);
    if (SetForegroundWindow(owner)) return;
    HWND fg = GetForegroundWindow();
    DWORD fg_tid = fg ? GetWindowThreadProcessId(fg, NULL) : 0;
    DWORD tid = GetCurrentThreadId();
    if (fg_tid && fg_tid != tid && AttachThreadInput(tid, fg_tid, TRUE)) {
        SetForegroundWindow(owner);
        AttachThreadInput(tid, fg_tid, FALSE);
    }
}

bool win_elevate_run_modal(HWND owner, const WCHAR *path,
                           const uint8_t *bytes, size_t len,
                           const WinFileIdentity *baseline,
                           bool target_existed, WinElevateResult *out)
{
    if (!out) return false;
    memset(out, 0, sizeof *out);
    out->status = WIN_ELEVATE_PROTOCOL_ERROR;
    ElevJob job;
    memset(&job, 0, sizeof job);
    job.path = path ? path : L"";
    job.bytes = bytes;
    job.len = len;
    if (baseline) job.baseline = *baseline;
    job.target_existed = target_existed;
    job.done = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!job.done) return false;
    BOOL was_enabled = owner && IsWindowEnabled(owner);
    if (owner && was_enabled) EnableWindow(owner, FALSE);
    HCURSOR prev_cursor = GetCursor();
    HCURSOR wait_cursor = LoadCursorW(NULL, IDC_WAIT);
    if (wait_cursor) SetCursor(wait_cursor);
    uintptr_t th = _beginthreadex(NULL, 0, elevate_worker, &job, 0, NULL);
    if (!th) {
        if (owner && was_enabled) EnableWindow(owner, TRUE);
        SetCursor(prev_cursor ? prev_cursor : LoadCursorW(NULL, IDC_ARROW));
        CloseHandle(job.done);
        return false;
    }
    for (;;) {
        DWORD w = MsgWaitForMultipleObjectsEx(1, &job.done, INFINITE,
                                              QS_ALLINPUT,
                                              MWMO_INPUTAVAILABLE);
        if (w == WAIT_OBJECT_0) break;
        if (w == WAIT_OBJECT_0 + 1) {
            MSG msg;
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (wait_cursor) SetCursor(wait_cursor);
            continue;
        }
        break;
    }
    WaitForSingleObject((HANDLE)th, INFINITE);
    CloseHandle((HANDLE)th);
    if (owner && was_enabled) {
        EnableWindow(owner, TRUE);
        restore_owner_foreground(owner);
    }
    SetCursor(prev_cursor ? prev_cursor : LoadCursorW(NULL, IDC_ARROW));
    CloseHandle(job.done);
    *out = job.result;
    return true;
}

typedef struct {
    HANDLE   pipe;
    HANDLE   parent_proc;
    DWORD    parent_pid;
    ULONGLONG start_ms;
    DWORD    timeout_ms;
} ConfirmCtx;

static HRESULT CALLBACK confirm_cb(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                   LONG_PTR data)
{
    (void)lp;
    ConfirmCtx *ctx = (ConfirmCtx *)data;
    switch (msg) {
    case TDN_CREATED:
        SetForegroundWindow(hwnd);
        BringWindowToTop(hwnd);
        return S_OK;
    case TDN_TIMER:
        if (!ctx) return S_OK;
        if (GetTickCount64() - ctx->start_ms >= ctx->timeout_ms) {
            SendMessageW(hwnd, TDM_CLICK_BUTTON, IDCANCEL, 0);
            return S_OK;
        }
        if (ctx->parent_proc
            && WaitForSingleObject(ctx->parent_proc, 0) == WAIT_OBJECT_0) {
            SendMessageW(hwnd, TDM_CLICK_BUTTON, IDCANCEL, 0);
            return S_OK;
        }
        if (ctx->pipe && ctx->pipe != INVALID_HANDLE_VALUE) {
            DWORD avail = 0;
            if (!PeekNamedPipe(ctx->pipe, NULL, 0, NULL, &avail, NULL)) {
                DWORD e = GetLastError();
                if (e == ERROR_BROKEN_PIPE || e == ERROR_NO_DATA
                    || e == ERROR_PIPE_NOT_CONNECTED)
                    SendMessageW(hwnd, TDM_CLICK_BUTTON, IDCANCEL, 0);
            }
        }
        return S_OK;
    case TDN_BUTTON_CLICKED:
        (void)wp;
        if (ctx && ctx->parent_pid)
            AllowSetForegroundWindow(ctx->parent_pid);
        return S_OK;
    default:
        return S_OK;
    }
}

static bool pipe_alive(HANDLE pipe)
{
    DWORD avail = 0;
    if (PeekNamedPipe(pipe, NULL, 0, NULL, &avail, NULL)) return true;
    DWORD e = GetLastError();
    return !(e == ERROR_BROKEN_PIPE || e == ERROR_NO_DATA
             || e == ERROR_PIPE_NOT_CONNECTED);
}

static int child_send_result(ElevPipe *io, const WinElevateResponseHeader *res)
{
    uint8_t buf[WIN_ELEVATE_RES_FIXED];
    win_elevate_encode_response_header(res, buf);
    DWORD err = 0;
    (void)pipe_write_all(io, buf, sizeof buf, WIN_ELEVATE_IO_TIMEOUT_MS,
                         &err);
    return win_elevate_proto_exit_code((WinElevateProtoStatus)res->status);
}

static int child_fail(ElevPipe *io, const uint8_t nonce[16],
                      WinElevateProtoStatus status, DWORD winerr,
                      uint64_t payload_size, const uint8_t payload_sha[32])
{
    WinElevateResponseHeader res;
    memset(&res, 0, sizeof res);
    res.status = (uint32_t)status;
    res.winerr = winerr;
    res.payload_size = payload_size;
    if (payload_sha) memcpy(res.payload_sha256, payload_sha, 32);
    if (nonce) memcpy(res.nonce, nonce, 16);
    return child_send_result(io, &res);
}

static HRESULT show_task_dialog(const TASKDIALOGCONFIG *cfg, int *button)
{
    HMODULE mod = GetModuleHandleW(L"comctl32.dll");
    if (!mod) mod = LoadLibraryW(L"comctl32.dll");
    if (!mod) return E_FAIL;
    typedef HRESULT (WINAPI *TaskDialogIndirectProc)(
        const TASKDIALOGCONFIG *, int *, int *, BOOL *);
    TaskDialogIndirectProc fn = (TaskDialogIndirectProc)GetProcAddress(
        mod, "TaskDialogIndirect");
    if (!fn) return E_FAIL;
    return fn(cfg, button, NULL, NULL);
}

static HANDLE connect_child_pipe(const WCHAR *pipe_name, DWORD timeout_ms)
{
    ULONGLONG deadline = GetTickCount64() + timeout_ms;
    for (;;) {
        HANDLE h = CreateFileW(pipe_name, GENERIC_READ | GENERIC_WRITE, 0,
                               NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED,
                               NULL);
        if (h != INVALID_HANDLE_VALUE) return h;
        DWORD e = GetLastError();
        if (e != ERROR_PIPE_BUSY && e != ERROR_FILE_NOT_FOUND
            && e != ERROR_PIPE_NOT_CONNECTED)
            return INVALID_HANDLE_VALUE;
        if (GetTickCount64() >= deadline) return INVALID_HANDLE_VALUE;
        if (e == ERROR_PIPE_BUSY) {
            DWORD left = (DWORD)(deadline - GetTickCount64());
            WaitNamedPipeW(pipe_name, left > 5000 ? 5000 : left);
        } else {
            Sleep(50);
        }
    }
}

int win_elevate_child_main(const WCHAR *pipe_name)
{
    if (!pipe_name || !pipe_name[0]) return 13;
    bool elevated = false;
    DWORD terr = 0;
    if (!token_elevated(&elevated, &terr) || !elevated)
        return (int)win_elevate_proto_exit_code(
            WIN_ELEVATE_PROTO_NOT_ELEVATED);

    HANDLE pipe = connect_child_pipe(pipe_name, 15000);
    if (pipe == INVALID_HANDLE_VALUE) return 13;
    HANDLE ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!ev) {
        CloseHandle(pipe);
        return 13;
    }
    ElevPipe io = { pipe, ev };
    uint8_t hdr_buf[WIN_ELEVATE_REQ_FIXED];
    DWORD io_err = 0;
    if (!pipe_read_all(&io, hdr_buf, sizeof hdr_buf, 30000, &io_err)) {
        CloseHandle(ev);
        CloseHandle(pipe);
        return 13;
    }
    WinElevateRequestHeader req;
    if (!win_elevate_decode_request_header(hdr_buf, &req)
        || req.target_chars == 0 || req.target_chars > MAX_PATH
        || req.payload_size > WIN_ELEVATE_MAX_PAYLOAD) {
        CloseHandle(ev);
        CloseHandle(pipe);
        return 13;
    }
    WCHAR target[MAX_PATH];
    if (req.target_chars * sizeof(WCHAR) > sizeof target
        || !pipe_read_all(&io, target, req.target_chars * sizeof(WCHAR),
                          30000, &io_err)) {
        CloseHandle(ev);
        CloseHandle(pipe);
        return 13;
    }
    if (target[req.target_chars - 1] != 0
        || wcslen(target) + 1 != req.target_chars) {
        int rc = child_fail(&io, req.nonce, WIN_ELEVATE_PROTO_BAD_REQUEST,
                            ERROR_INVALID_NAME, 0, req.payload_sha256);
        CloseHandle(ev);
        CloseHandle(pipe);
        return rc;
    }
    WCHAR norm[MAX_PATH];
    if (!win_elevate_validate_target_path(target, norm)) {
        int rc = child_fail(&io, req.nonce, WIN_ELEVATE_PROTO_BAD_REQUEST,
                            ERROR_INVALID_NAME, 0, req.payload_sha256);
        CloseHandle(ev);
        CloseHandle(pipe);
        return rc;
    }
    wcscpy(target, norm);
    uint8_t *payload = NULL;
    if (req.payload_size > 0) {
        payload = (uint8_t *)malloc((size_t)req.payload_size);
        if (!payload) {
            int rc = child_fail(&io, req.nonce,
                                WIN_ELEVATE_PROTO_WRITE_FAILED,
                                ERROR_NOT_ENOUGH_MEMORY, 0,
                                req.payload_sha256);
            CloseHandle(ev);
            CloseHandle(pipe);
            return rc;
        }
        bool rok = pipe_read_all(&io, payload, (size_t)req.payload_size,
                                 WIN_ELEVATE_IO_TIMEOUT_MS, &io_err);
        if (!rok) {
            free(payload);
            CloseHandle(ev);
            CloseHandle(pipe);
            return 13;
        }
    }
    uint8_t payload_sha[32];
    if (!win_elevate_sha256(payload, (size_t)req.payload_size, payload_sha)
        || memcmp(payload_sha, req.payload_sha256, 32) != 0) {
        int rc = child_fail(&io, req.nonce, WIN_ELEVATE_PROTO_BAD_REQUEST,
                            ERROR_CRC, req.payload_size, req.payload_sha256);
        free(payload);
        CloseHandle(ev);
        CloseHandle(pipe);
        return rc;
    }

    bool target_existed = (req.flags & 1u) != 0;
    WinFileIdentity baseline;
    memset(&baseline, 0, sizeof baseline);
    baseline.exists = target_existed;
    baseline.size = req.baseline_size;
    baseline.mtime = req.baseline_mtime;
    baseline.volume = req.baseline_volume;
    baseline.index = req.baseline_index;

    WinFileIdentity cur;
    DWORD cerr = 0;
    if (!win_file_identity_get(target, &cur, &cerr)) {
        int rc = child_fail(&io, req.nonce, WIN_ELEVATE_PROTO_WRITE_FAILED,
                            cerr, req.payload_size, payload_sha);
        free(payload);
        CloseHandle(ev);
        CloseHandle(pipe);
        return rc;
    }
    if (target_existed) {
        if (!cur.exists) {
            int rc = child_fail(&io, req.nonce, WIN_ELEVATE_PROTO_CHANGED,
                                ERROR_FILE_NOT_FOUND, req.payload_size,
                                payload_sha);
            free(payload);
            CloseHandle(ev);
            CloseHandle(pipe);
            return rc;
        }
        if (cur.attrs & FILE_ATTRIBUTE_DIRECTORY) {
            int rc = child_fail(&io, req.nonce, WIN_ELEVATE_PROTO_BAD_REQUEST,
                                ERROR_DIRECTORY, req.payload_size,
                                payload_sha);
            free(payload);
            CloseHandle(ev);
            CloseHandle(pipe);
            return rc;
        }
        if (!win_file_identity_equal(&cur, &baseline)) {
            int rc = child_fail(&io, req.nonce, WIN_ELEVATE_PROTO_CHANGED,
                                ERROR_FILE_INVALID, req.payload_size,
                                payload_sha);
            free(payload);
            CloseHandle(ev);
            CloseHandle(pipe);
            return rc;
        }
        if (cur.attrs & FILE_ATTRIBUTE_READONLY) {
            int rc = child_fail(&io, req.nonce, WIN_ELEVATE_PROTO_WRITE_FAILED,
                                ERROR_ACCESS_DENIED, req.payload_size,
                                payload_sha);
            free(payload);
            CloseHandle(ev);
            CloseHandle(pipe);
            return rc;
        }
    } else {
        if (cur.exists) {
            int rc = child_fail(&io, req.nonce, WIN_ELEVATE_PROTO_CHANGED,
                                ERROR_FILE_EXISTS, req.payload_size,
                                payload_sha);
            free(payload);
            CloseHandle(ev);
            CloseHandle(pipe);
            return rc;
        }
    }

    HANDLE parent_proc = NULL;
    bool parent_dead = false;
    if (req.parent_pid) {
        HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                               FALSE, req.parent_pid);
        if (h) {
            uint64_t ct = 0;
            if (process_creation_time(h, &ct)
                && ct != req.parent_creation_time) {
                parent_dead = true;
                CloseHandle(h);
            } else {
                parent_proc = h;
                if (WaitForSingleObject(parent_proc, 0) == WAIT_OBJECT_0)
                    parent_dead = true;
            }
        }
    }
    if (parent_dead || !pipe_alive(pipe)) {
        int rc = child_fail(&io, req.nonce, WIN_ELEVATE_PROTO_CANCELLED,
                            ERROR_CANCELLED, req.payload_size, payload_sha);
        if (parent_proc) CloseHandle(parent_proc);
        free(payload);
        CloseHandle(ev);
        CloseHandle(pipe);
        return rc;
    }

    WCHAR final_disp[MAX_PATH * 2];
    WCHAR req_disp[MAX_PATH * 2];
    resolve_final_path(target, target_existed, final_disp,
                       sizeof(final_disp) / sizeof(final_disp[0]));
    win_elevate_display_path(target, req_disp,
                             sizeof(req_disp) / sizeof(req_disp[0]));
    WCHAR content[4096];
    if (_wcsicmp(final_disp, req_disp) == 0) {
        swprintf(content, ARRAYSIZE(content),
                 L"Full path: %ls\nSize: %llu bytes\nAction: %ls",
                 final_disp, (unsigned long long)req.payload_size,
                 target_existed ? L"replacing existing file"
                                : L"creating new file");
    } else {
        swprintf(content, ARRAYSIZE(content),
                 L"Full path: %ls\nRequested path: %ls\n"
                 L"Size: %llu bytes\nAction: %ls",
                 final_disp, req_disp,
                 (unsigned long long)req.payload_size,
                 target_existed ? L"replacing existing file"
                                : L"creating new file");
    }
    ConfirmCtx ctx;
    ctx.pipe = pipe;
    ctx.parent_proc = parent_proc;
    ctx.parent_pid = req.parent_pid;
    ctx.start_ms = GetTickCount64();
    ctx.timeout_ms = WIN_ELEVATE_CONFIRM_TIMEOUT_MS;
    static const TASKDIALOG_BUTTON k_btns[] = {
        { 100, L"Continue" },
        { IDCANCEL, L"Cancel" },
    };
    TASKDIALOGCONFIG cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.cbSize = sizeof cfg;
    cfg.hwndParent = NULL;
    cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_CALLBACK_TIMER;
    cfg.pszWindowTitle = L"Bred4";
    cfg.pszMainIcon = TD_WARNING_ICON;
    cfg.pszMainInstruction =
        L"Bred4 will save this file with administrator rights.";
    cfg.pszContent = content;
    cfg.pButtons = k_btns;
    cfg.cButtons = 2;
    cfg.nDefaultButton = IDCANCEL;
    cfg.pfCallback = confirm_cb;
    cfg.lpCallbackData = (LONG_PTR)&ctx;
    int button = IDCANCEL;
    HRESULT hr = show_task_dialog(&cfg, &button);
    if (FAILED(hr) || button != 100) {
        WinElevateProtoStatus st = FAILED(hr) ? WIN_ELEVATE_PROTO_BAD_REQUEST
                                              : WIN_ELEVATE_PROTO_CANCELLED;
        int rc = child_fail(&io, req.nonce, st,
                            FAILED(hr) ? ERROR_GEN_FAILURE : ERROR_CANCELLED,
                            req.payload_size, payload_sha);
        if (parent_proc) CloseHandle(parent_proc);
        free(payload);
        CloseHandle(ev);
        CloseHandle(pipe);
        return rc;
    }
    if (parent_dead || (parent_proc
                        && WaitForSingleObject(parent_proc, 0) == WAIT_OBJECT_0)
        || !pipe_alive(pipe)) {
        int rc = child_fail(&io, req.nonce, WIN_ELEVATE_PROTO_CANCELLED,
                            ERROR_CANCELLED, req.payload_size, payload_sha);
        if (parent_proc) CloseHandle(parent_proc);
        free(payload);
        CloseHandle(ev);
        CloseHandle(pipe);
        return rc;
    }

    DWORD werr = 0;
    WinFileIdentity final_id;
    memset(&final_id, 0, sizeof final_id);
    WinFileVerifiedWriteResult wr = win_file_write_verified(
        target, payload, (size_t)req.payload_size, target_existed, &baseline,
        &werr, &final_id);
    if (parent_proc) CloseHandle(parent_proc);

    WinElevateResponseHeader res;
    memset(&res, 0, sizeof res);
    memcpy(res.nonce, req.nonce, 16);
    res.payload_size = req.payload_size;
    memcpy(res.payload_sha256, payload_sha, 32);
    int rc = 11;
    if (wr == WIN_FILE_WRITE_OK) {
        uint8_t final_sha[32];
        uint64_t final_size = 0;
        DWORD herr = 0;
        if (sha_file(target, final_sha, &final_size, &herr)
            && final_size == req.payload_size) {
            res.status = WIN_ELEVATE_PROTO_OK;
            res.flags = WIN_ELEVATE_RES_FLAG_FINAL_ID;
            res.final_size = final_size;
            memcpy(res.final_sha256, final_sha, 32);
            res.final_volume = final_id.volume;
            res.final_index = final_id.index;
            res.final_mtime = final_id.mtime;
            res.final_attrs = final_id.attrs;
            rc = 0;
        } else {
            res.status = WIN_ELEVATE_PROTO_VERIFY_FAILED;
            res.winerr = herr ? herr : ERROR_CRC;
            rc = 15;
        }
    } else if (wr == WIN_FILE_WRITE_CHANGED) {
        res.status = WIN_ELEVATE_PROTO_CHANGED;
        rc = 10;
    } else if (wr == WIN_FILE_WRITE_READ_ONLY) {
        res.status = WIN_ELEVATE_PROTO_WRITE_FAILED;
        res.winerr = ERROR_ACCESS_DENIED;
        rc = 11;
    } else {
        res.status = WIN_ELEVATE_PROTO_WRITE_FAILED;
        res.winerr = werr ? werr : ERROR_WRITE_FAULT;
        rc = 11;
    }
    child_send_result(&io, &res);
    free(payload);
    CloseHandle(ev);
    CloseHandle(pipe);
    return rc;
}
