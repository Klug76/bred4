#define _CRT_SECURE_NO_WARNINGS
#include "win_elevate.h"
#include "win_file_io.h"
#include "win_log.h"
#include "win_update_verify.h"
#include "core/brd_update.h"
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

static WinElevateThemeHook s_theme_hook;

void win_elevate_set_theme_hook(WinElevateThemeHook hook)
{
    s_theme_hook = hook;
}

_Static_assert(WIN_ELEVATE_REQ_FIXED == 140u, "request header size");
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
    case WIN_ELEVATE_PROTO_NOT_NEWER: return 16;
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
    case 16: *out = WIN_ELEVATE_PROTO_NOT_NEWER; return true;
    default: return false;
    }
}

bool win_elevate_encode_request_header(const WinElevateRequestHeader *req,
                                       uint8_t out[WIN_ELEVATE_REQ_FIXED])
{
    if (!req || !out) return false;
    uint8_t *p = out;
    memcpy(p, k_req_magic, 8); p += 8;
    put32(p, WIN_ELEVATE_PROTOCOL_VERSION_SAVE); p += 4;
    put32(p, req->flags); p += 4;
    put32(p, req->target_chars); p += 4;
    memcpy(p, req->nonce, 16); p += 16;
    put32(p, req->parent_pid); p += 4;
    put64(p, req->parent_creation_time); p += 8;
    put64(p, req->baseline_size); p += 8;
    put64(p, req->baseline_mtime); p += 8;
    put32(p, req->baseline_volume); p += 4;
    put64(p, req->baseline_index); p += 8;
    put32(p, (uint32_t)req->parent_left); p += 4;
    put32(p, (uint32_t)req->parent_top); p += 4;
    put32(p, (uint32_t)req->parent_right); p += 4;
    put32(p, (uint32_t)req->parent_bottom); p += 4;
    put64(p, req->wait_hwnd); p += 8;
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
    if (ver != WIN_ELEVATE_PROTOCOL_VERSION_SAVE) return false;
    out->flags = get32(p); p += 4;
    if (out->flags & ~(WIN_ELEVATE_REQ_FLAG_TARGET_EXISTED
                       | WIN_ELEVATE_REQ_FLAG_PARENT_RECT))
        return false;
    out->target_chars = get32(p); p += 4;
    memcpy(out->nonce, p, 16); p += 16;
    out->parent_pid = get32(p); p += 4;
    out->parent_creation_time = get64(p); p += 8;
    out->baseline_size = get64(p); p += 8;
    out->baseline_mtime = get64(p); p += 8;
    out->baseline_volume = get32(p); p += 4;
    out->baseline_index = get64(p); p += 8;
    out->parent_left = (int32_t)get32(p); p += 4;
    out->parent_top = (int32_t)get32(p); p += 4;
    out->parent_right = (int32_t)get32(p); p += 4;
    out->parent_bottom = (int32_t)get32(p); p += 4;
    out->wait_hwnd = get64(p); p += 8;
    out->payload_size = get64(p); p += 8;
    memcpy(out->payload_sha256, p, 32);
    return true;
}

bool win_elevate_encode_response_header(
    const WinElevateResponseHeader *res, uint32_t version,
    uint8_t out[WIN_ELEVATE_RES_FIXED])
{
    if (!res || !out) return false;
    uint8_t *p = out;
    memcpy(p, k_res_magic, 8); p += 8;
    put32(p, version); p += 4;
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
    const uint8_t in[WIN_ELEVATE_RES_FIXED], uint32_t version,
    WinElevateResponseHeader *out)
{
    if (!in || !out) return false;
    memset(out, 0, sizeof *out);
    if (memcmp(in, k_res_magic, 8) != 0) return false;
    const uint8_t *p = in + 8;
    uint32_t ver = get32(p); p += 4;
    if (ver != version) return false;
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

bool win_elevate_encode_update_request(
    const WinElevateRequestHeader *req, uint32_t kind,
    uint8_t out[WIN_ELEVATE_REQ_UPDATE_FIXED])
{
    if (!req || !out || kind != (uint32_t)WIN_ELEVATE_KIND_UPDATE)
        return false;
    uint8_t *p = out;
    memcpy(p, k_req_magic, 8); p += 8;
    put32(p, WIN_ELEVATE_PROTOCOL_VERSION_UPDATE); p += 4;
    put32(p, kind); p += 4;
    put32(p, req->flags); p += 4;
    put32(p, req->target_chars); p += 4;
    memcpy(p, req->nonce, 16); p += 16;
    put32(p, req->parent_pid); p += 4;
    put64(p, req->parent_creation_time); p += 8;
    put64(p, req->baseline_size); p += 8;
    put64(p, req->baseline_mtime); p += 8;
    put32(p, req->baseline_volume); p += 4;
    put64(p, req->baseline_index); p += 8;
    put32(p, (uint32_t)req->parent_left); p += 4;
    put32(p, (uint32_t)req->parent_top); p += 4;
    put32(p, (uint32_t)req->parent_right); p += 4;
    put32(p, (uint32_t)req->parent_bottom); p += 4;
    put64(p, req->wait_hwnd); p += 8;
    put64(p, req->payload_size); p += 8;
    memcpy(p, req->payload_sha256, 32);
    return true;
}

bool win_elevate_decode_update_request(
    const uint8_t in[WIN_ELEVATE_REQ_UPDATE_FIXED], uint32_t *kind,
    WinElevateRequestHeader *out)
{
    if (!in || !out) return false;
    memset(out, 0, sizeof *out);
    if (memcmp(in, k_req_magic, 8) != 0) return false;
    const uint8_t *p = in + 8;
    uint32_t ver = get32(p); p += 4;
    if (ver != WIN_ELEVATE_PROTOCOL_VERSION_UPDATE) return false;
    uint32_t k = get32(p); p += 4;
    if (k != (uint32_t)WIN_ELEVATE_KIND_UPDATE) return false;
    out->flags = get32(p); p += 4;
    if (out->flags & ~(WIN_ELEVATE_REQ_FLAG_TARGET_EXISTED
                       | WIN_ELEVATE_REQ_FLAG_PARENT_RECT))
        return false;
    out->target_chars = get32(p); p += 4;
    memcpy(out->nonce, p, 16); p += 16;
    out->parent_pid = get32(p); p += 4;
    out->parent_creation_time = get64(p); p += 8;
    out->baseline_size = get64(p); p += 8;
    out->baseline_mtime = get64(p); p += 8;
    out->baseline_volume = get32(p); p += 4;
    out->baseline_index = get64(p); p += 8;
    out->parent_left = (int32_t)get32(p); p += 4;
    out->parent_top = (int32_t)get32(p); p += 4;
    out->parent_right = (int32_t)get32(p); p += 4;
    out->parent_bottom = (int32_t)get32(p); p += 4;
    out->wait_hwnd = get64(p); p += 8;
    out->payload_size = get64(p); p += 8;
    memcpy(out->payload_sha256, p, 32);
    if (kind) *kind = k;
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

bool win_elevate_payload_matches(const BrdUpdateManifest *m,
                                 const uint8_t *exe, size_t exe_len)
{
    if (!m || !exe || exe_len == 0 || m->size != exe_len) return false;
    uint8_t digest[32];
    return win_elevate_sha256(exe, exe_len, digest)
        && memcmp(digest, m->sha256, sizeof digest) == 0;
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
    if (!out) return false;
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
    HANDLE cancel;   /* optional manual-reset event: NULL on the child side */
} ElevPipe;

/* CancelIoEx leaves an IRP pending for a moment; drain its completion before
 * the stack OVERLAPPED goes away. */
static void pipe_abort_pending(ElevPipe *io, OVERLAPPED *ov)
{
    CancelIoEx(io->pipe, ov);
    DWORD bytes = 0;
    (void)GetOverlappedResult(io->pipe, ov, &bytes, TRUE);
}

static bool pipe_cancelled(ElevPipe *io)
{
    return io->cancel
        && WaitForSingleObject(io->cancel, 0) == WAIT_OBJECT_0;
}

static bool pipe_wait(ElevPipe *io, OVERLAPPED *ov, DWORD timeout_ms,
                      DWORD *got, DWORD *out_err)
{
    if (pipe_cancelled(io)) {
        pipe_abort_pending(io, ov);
        if (out_err) *out_err = ERROR_CANCELLED;
        return false;
    }
    HANDLE waits[2] = { io->event, io->cancel };
    DWORD w = WaitForMultipleObjects(io->cancel ? 2 : 1, waits, FALSE,
                                     timeout_ms);
    if (w == WAIT_OBJECT_0 + 1) {
        pipe_abort_pending(io, ov);
        if (out_err) *out_err = ERROR_CANCELLED;
        return false;
    }
    if (w != WAIT_OBJECT_0) {
        pipe_abort_pending(io, ov);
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
        if (pipe_cancelled(io)) {
            if (out_err) *out_err = ERROR_CANCELLED;
            return false;
        }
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
        if (pipe_cancelled(io)) {
            if (out_err) *out_err = ERROR_CANCELLED;
            return false;
        }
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

static bool pipe_connect(HANDLE pipe, HANDLE ev, HANDLE cancel,
                         DWORD timeout_ms, DWORD *out_err)
{
    if (cancel && WaitForSingleObject(cancel, 0) == WAIT_OBJECT_0) {
        if (out_err) *out_err = ERROR_CANCELLED;
        return false;
    }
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
    HANDLE waits[2] = { ev, cancel };
    DWORD w = WaitForMultipleObjects(cancel ? 2 : 1, waits, FALSE, timeout_ms);
    if (w != WAIT_OBJECT_0) {
        CancelIoEx(pipe, &ov);
        DWORD bytes = 0;
        (void)GetOverlappedResult(pipe, &ov, &bytes, TRUE);
        if (out_err)
            *out_err = w == WAIT_OBJECT_0 + 1 ? ERROR_CANCELLED
                                              : ERROR_TIMEOUT;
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
    HWND              wait_hwnd;
    RECT              parent_rect;
    bool              has_parent_rect;
    DWORD             child_pid;
    WinElevateResult  result;
    HANDLE            done;
    HANDLE            cancel;   /* manual-reset: user pressed Cancel */
    uint32_t          kind;
    uint8_t           expected_sha[32];
    bool              verify_expected;
} ElevJob;

static bool launch_elevated_child(const WCHAR *pipe_name, HWND hwnd,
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
    si.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    si.hwnd = hwnd;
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
    if (job->kind == WIN_ELEVATE_KIND_UPDATE) {
        if (!job->bytes || job->len == 0
            || job->len > WIN_ELEVATE_MAX_PAYLOAD) {
            job->result.status = WIN_ELEVATE_BAD_REQUEST;
            return;
        }
    } else if (!job->path || job->len > WIN_ELEVATE_MAX_PAYLOAD) {
        job->result.status = WIN_ELEVATE_BAD_REQUEST;
        return;
    }
    uint8_t payload_sha[32];
    if (!win_elevate_sha256(job->bytes, job->len, payload_sha)) {
        job->result.winerr = ERROR_NOT_ENOUGH_MEMORY;
        return;
    }
    if (job->cancel
        && WaitForSingleObject(job->cancel, 0) == WAIT_OBJECT_0) {
        job->result.status = WIN_ELEVATE_CANCELLED_UAC;
        job->result.winerr = ERROR_CANCELLED;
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
    if (job->cancel
        && WaitForSingleObject(job->cancel, 0) == WAIT_OBJECT_0) {
        job->result.status = WIN_ELEVATE_CANCELLED_UAC;
        job->result.winerr = ERROR_CANCELLED;
        CloseHandle(ev);
        CloseHandle(pipe);
        return;
    }
    if (!launch_elevated_child(pipe_name, job->wait_hwnd, &pi, &err)) {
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
    job->child_pid = child_pid;

    ULONGLONG deadline = GetTickCount64() + WIN_ELEVATE_CONNECT_TIMEOUT_MS;
    bool connected = false;
    DWORD ce = 0;
    while (GetTickCount64() < deadline) {
        DWORD left = (DWORD)(deadline - GetTickCount64());
        if (left == 0) break;
        ce = 0;
        if (!pipe_connect(pipe, ev, job->cancel, left, &ce)) break;
        ULONG cpid = 0;
        BOOL gp = GetNamedPipeClientProcessId(pipe, &cpid);
        if (gp && (DWORD)cpid == child_pid) {
            connected = true;
            break;
        }
        DisconnectNamedPipe(pipe);
    }
    if (!connected) {
        job->result.status = ce == ERROR_CANCELLED
            ? WIN_ELEVATE_CANCELLED_UAC : WIN_ELEVATE_PROTOCOL_ERROR;
        job->result.winerr = ce == ERROR_CANCELLED ? ERROR_CANCELLED
                                                   : ERROR_TIMEOUT;
        WaitForSingleObject(pi.hProcess, 1000);
        CloseHandle(pi.hProcess);
        CloseHandle(ev);
        CloseHandle(pipe);
        return;
    }

    WinElevateRequestHeader req;
    memset(&req, 0, sizeof req);
    req.flags = job->target_existed ? WIN_ELEVATE_REQ_FLAG_TARGET_EXISTED : 0u;
    size_t chars = 0;
    if (job->kind != WIN_ELEVATE_KIND_UPDATE) {
        chars = wcslen(job->path) + 1;
        req.target_chars = (uint32_t)chars;
    }
    memcpy(req.nonce, nonce, 16);
    req.parent_pid = GetCurrentProcessId();
    uint64_t pct = 0;
    (void)process_creation_time(GetCurrentProcess(), &pct);
    req.parent_creation_time = pct;
    req.wait_hwnd = (uint64_t)(uintptr_t)job->wait_hwnd;
    if (job->has_parent_rect) {
        req.flags |= WIN_ELEVATE_REQ_FLAG_PARENT_RECT;
        req.parent_left = job->parent_rect.left;
        req.parent_top = job->parent_rect.top;
        req.parent_right = job->parent_rect.right;
        req.parent_bottom = job->parent_rect.bottom;
    }
    if (job->baseline.exists) {
        req.baseline_size = job->baseline.size;
        req.baseline_mtime = job->baseline.mtime;
        req.baseline_volume = job->baseline.volume;
        req.baseline_index = job->baseline.index;
    }
    req.payload_size = job->len;
    memcpy(req.payload_sha256, payload_sha, 32);
    const bool update = job->kind == WIN_ELEVATE_KIND_UPDATE;
    const uint32_t proto_ver = update ? WIN_ELEVATE_PROTOCOL_VERSION_UPDATE
                                      : WIN_ELEVATE_PROTOCOL_VERSION_SAVE;
    uint8_t hdr[WIN_ELEVATE_REQ_UPDATE_FIXED];
    size_t hdr_len = 0;
    if (update) {
        if (!win_elevate_encode_update_request(&req, WIN_ELEVATE_KIND_UPDATE,
                                               hdr)) {
            job->result.status = WIN_ELEVATE_BAD_REQUEST;
            return;
        }
        hdr_len = WIN_ELEVATE_REQ_UPDATE_FIXED;
    } else {
        if (!win_elevate_encode_request_header(&req, hdr)) {
            job->result.status = WIN_ELEVATE_BAD_REQUEST;
            return;
        }
        hdr_len = WIN_ELEVATE_REQ_FIXED;
    }
    ElevPipe io = { pipe, ev, job->cancel };
    DWORD io_err = 0;
    bool sent = pipe_write_all(&io, hdr, hdr_len,
                               WIN_ELEVATE_IO_TIMEOUT_MS, &io_err);
    if (sent && !update)
        sent = pipe_write_all(&io, job->path, chars * sizeof(WCHAR),
                              WIN_ELEVATE_IO_TIMEOUT_MS, &io_err);
    if (sent && job->len)
        sent = pipe_write_all(&io, job->bytes, job->len,
                              WIN_ELEVATE_IO_TIMEOUT_MS, &io_err);
    if (!sent) {
        const bool cancelled = io_err == ERROR_CANCELLED;
        job->result.status = cancelled ? WIN_ELEVATE_CANCELLED_UAC
                                       : WIN_ELEVATE_PROTOCOL_ERROR;
        job->result.winerr = io_err;
        if (cancelled) DisconnectNamedPipe(pipe);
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
    if (!got_res && res_err == ERROR_CANCELLED) {
        /* the child sees the dead pipe and dismisses its confirmation */
        DisconnectNamedPipe(pipe);
        WaitForSingleObject(pi.hProcess, 3000);
        CloseHandle(pi.hProcess);
        CloseHandle(ev);
        CloseHandle(pipe);
        job->result.status = WIN_ELEVATE_CANCELLED_UAC;
        job->result.winerr = ERROR_CANCELLED;
        return;
    }
    WinElevateResponseHeader resp;
    memset(&resp, 0, sizeof resp);
    bool response_valid = false;
    if (got_res
        && win_elevate_decode_response_header(res_buf, proto_ver, &resp)
        && memcmp(resp.nonce, nonce, 16) == 0)
        response_valid = true;

    DWORD wait = WaitForSingleObject(pi.hProcess, WIN_ELEVATE_PROCESS_WAIT_MS);
    DWORD exit_code = 0;
    BOOL got_exit = wait == WAIT_OBJECT_0
        ? GetExitCodeProcess(pi.hProcess, &exit_code) : FALSE;
    DWORD exit_err = got_exit ? 0 : GetLastError();
    CloseHandle(pi.hProcess);
    CloseHandle(ev);
    CloseHandle(pipe);
    if (wait != WAIT_OBJECT_0) {
        job->result.status = WIN_ELEVATE_PROTOCOL_ERROR;
        job->result.winerr = ERROR_TIMEOUT;
        return;
    }
    if (!got_exit) {
        job->result.status = WIN_ELEVATE_PROTOCOL_ERROR;
        job->result.winerr = exit_err ? exit_err : ERROR_INVALID_DATA;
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
    if (update) {
        if (job->verify_expected) {
            WCHAR self[MAX_PATH];
            DWORD n = GetModuleFileNameW(NULL, self, (DWORD)ARRAYSIZE(self));
            uint8_t got[32];
            if (n == 0 || n >= ARRAYSIZE(self)
                || !sha_file(self, got, NULL, NULL)
                || memcmp(got, job->expected_sha, 32) != 0) {
                job->result.status = WIN_ELEVATE_INSTALLED_UNVERIFIED;
                return;
            }
        }
        job->result.status = WIN_ELEVATE_OK;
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

#define WAIT_DLG_ID 1001
#define WAIT_DLG_START (WM_APP + 1)
#define WAIT_DLG_TIMER 7

typedef struct {
    ElevJob  *job;
    uintptr_t thread;
    bool      started;
    bool      thread_failed;
    bool      was_foreground;
    bool      cancelled;
    bool      ended;
    HFONT     font;
} WaitDlgCtx;

static uint8_t *dlg_put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    return p + 2;
}

static uint8_t *dlg_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
    return p + 4;
}

static uint8_t *dlg_put_wstr(uint8_t *p, const WCHAR *s)
{
    size_t n = (wcslen(s) + 1) * sizeof(WCHAR);
    memcpy(p, s, n);
    return p + n;
}

static uint8_t *dlg_align4(uint8_t *p, uint8_t *base)
{
    while (((size_t)(p - base) & 3u) != 0) *p++ = 0;
    return p;
}

static bool build_wait_dialog_template(uint8_t *buf, size_t cap,
                                       const WCHAR *text, size_t *out_len)
{
    if (!buf || !text || cap < 320) return false;
    uint8_t *p = buf;
    p = dlg_put32(p, (uint32_t)(WS_POPUP | WS_CAPTION | WS_VISIBLE
                                | DS_MODALFRAME));
    p = dlg_put32(p, (uint32_t)WS_EX_TOOLWINDOW);
    p = dlg_put16(p, 2);
    p = dlg_put16(p, 0);
    p = dlg_put16(p, 0);
    p = dlg_put16(p, 200);
    p = dlg_put16(p, 56);
    p = dlg_put16(p, 0);
    p = dlg_put16(p, 0);
    p = dlg_put_wstr(p, L"Bred4");
    p = dlg_align4(p, buf);
    p = dlg_put32(p, (uint32_t)(WS_CHILD | WS_VISIBLE | SS_CENTER
                                | SS_NOPREFIX));
    p = dlg_put32(p, 0);
    p = dlg_put16(p, 10);
    p = dlg_put16(p, 10);
    p = dlg_put16(p, 180);
    p = dlg_put16(p, 20);
    p = dlg_put16(p, WAIT_DLG_ID);
    p = dlg_put16(p, 0xFFFF);
    p = dlg_put16(p, 0x0082);
    p = dlg_put_wstr(p, text);
    p = dlg_put16(p, 0);
    p = dlg_align4(p, buf);
    p = dlg_put32(p, (uint32_t)(WS_CHILD | WS_VISIBLE | WS_TABSTOP));
    p = dlg_put32(p, 0);
    p = dlg_put16(p, 10);
    p = dlg_put16(p, 32);
    p = dlg_put16(p, 60);
    p = dlg_put16(p, 16);
    p = dlg_put16(p, IDCANCEL);
    p = dlg_put16(p, 0xFFFF);
    p = dlg_put16(p, 0x0080);
    p = dlg_put_wstr(p, L"Cancel");
    p = dlg_put16(p, 0);
    size_t used = (size_t)(p - buf);
    if (used > cap) return false;
    if (out_len) *out_len = used;
    return true;
}

bool win_elevate_debug_wait_template(uint8_t *buf, size_t cap,
                                     const WCHAR *text, size_t *out_len)
{
    return build_wait_dialog_template(buf, cap, text, out_len);
}

DWORD win_elevate_debug_pipe_read(HANDLE pipe, HANDLE cancel, DWORD timeout_ms,
                                  uint8_t *out, size_t len)
{
    if (!pipe || !out || len == 0) return ERROR_INVALID_PARAMETER;
    HANDLE ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!ev) return GetLastError();
    ElevPipe io = { pipe, ev, cancel };
    DWORD err = 0;
    bool ok = pipe_read_all(&io, out, len, timeout_ms, &err);
    CloseHandle(ev);
    return ok ? 0 : (err ? err : ERROR_GEN_FAILURE);
}

static UINT window_dpi(HWND hwnd)
{
    typedef UINT (WINAPI *GetDpiForWindowProc)(HWND);
    static GetDpiForWindowProc fn;
    static bool tried;
    if (!tried) {
        tried = true;
        HMODULE u = GetModuleHandleW(L"user32.dll");
        if (u) {
            fn = (GetDpiForWindowProc)(void *)GetProcAddress(
                u, "GetDpiForWindow");
        }
    }
    UINT dpi = fn && hwnd ? fn(hwnd) : 0;
    if (!dpi) {
        HDC dc = GetDC(NULL);
        if (dc) {
            dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSX);
            ReleaseDC(NULL, dc);
        }
    }
    return dpi ? dpi : 96;
}

static void wait_dlg_layout(HWND dlg, WaitDlgCtx *ctx)
{
    HWND owner = GetWindow(dlg, GW_OWNER);
    HWND st = GetDlgItem(dlg, WAIT_DLG_ID);
    if (!st) return;
    UINT dpi = window_dpi(owner ? owner : dlg);
    HFONT font = NULL;
    LOGFONTW lf;
    memset(&lf, 0, sizeof lf);
    lf.lfHeight = -MulDiv(9, (int)dpi, 72);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcsncpy(lf.lfFaceName, L"Segoe UI", LF_FACESIZE - 1);
    font = CreateFontIndirectW(&lf);
    HFONT use_font = font ? font : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    ctx->font = font;
    SendMessageW(dlg, WM_SETFONT, (WPARAM)use_font, FALSE);
    SendMessageW(st, WM_SETFONT, (WPARAM)use_font, FALSE);

    WCHAR text[128];
    text[0] = 0;
    GetWindowTextW(st, text, ARRAYSIZE(text));
    SIZE sz;
    sz.cx = 0;
    sz.cy = 0;
    HDC dc = GetDC(dlg);
    if (dc) {
        HGDIOBJ old = SelectObject(dc, use_font);
        GetTextExtentPoint32W(dc, text, (int)wcslen(text), &sz);
        SelectObject(dc, old);
        ReleaseDC(dlg, dc);
    }
    int pad_x = MulDiv(20, (int)dpi, 96);
    int pad_y = MulDiv(14, (int)dpi, 96);
    int btn_h = MulDiv(23, (int)dpi, 96);
    int btn_w = MulDiv(80, (int)dpi, 96);
    int gap = MulDiv(10, (int)dpi, 96);
    int st_h = sz.cy;
    int client_w = sz.cx + pad_x * 2;
    int client_h = st_h + pad_y * 2 + btn_h + gap;
    int min_w = MulDiv(200, (int)dpi, 96);
    if (min_w < btn_w + pad_x * 2) min_w = btn_w + pad_x * 2;
    if (client_w < min_w) client_w = min_w;
    RECT wr = { 0, 0, client_w, client_h };
    DWORD style = (DWORD)GetWindowLongPtrW(dlg, GWL_STYLE);
    DWORD ex = (DWORD)GetWindowLongPtrW(dlg, GWL_EXSTYLE);
    AdjustWindowRectEx(&wr, style, FALSE, ex);
    int ww = wr.right - wr.left;
    int wh = wr.bottom - wr.top;

    MONITORINFO mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    HMONITOR mon = NULL;
    if (owner && !IsIconic(owner)) {
        RECT orc;
        if (GetWindowRect(owner, &orc))
            mon = MonitorFromRect(&orc, MONITOR_DEFAULTTONEAREST);
    }
    if (!mon)
        mon = MonitorFromWindow(owner ? owner : dlg,
                                MONITOR_DEFAULTTONEAREST);
    RECT work;
    if (mon && GetMonitorInfoW(mon, &mi)) {
        work = mi.rcWork;
    } else {
        work.left = 0;
        work.top = 0;
        work.right = GetSystemMetrics(SM_CXSCREEN);
        work.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    int x = work.left + ((work.right - work.left) - ww) / 2;
    int y = work.top + ((work.bottom - work.top) - wh) / 2;
    if (x < work.left) x = work.left;
    if (y < work.top) y = work.top;
    if (x + ww > work.right) x = work.right - ww;
    if (y + wh > work.bottom) y = work.bottom - wh;
    SetWindowPos(dlg, NULL, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
    RECT cr;
    GetClientRect(dlg, &cr);
    if (cr.right > cr.left && cr.bottom > cr.top) {
        MoveWindow(st, pad_x, pad_y, cr.right - pad_x * 2, st_h, TRUE);
        HWND btn = GetDlgItem(dlg, IDCANCEL);
        if (btn) {
            SendMessageW(btn, WM_SETFONT, (WPARAM)use_font, FALSE);
            MoveWindow(btn, cr.right - pad_x - btn_w,
                       cr.bottom - pad_y - btn_h, btn_w, btn_h, TRUE);
        }
    }
    if (s_theme_hook) s_theme_hook(dlg);
}

static INT_PTR CALLBACK wait_dlg_proc(HWND dlg, UINT msg, WPARAM wp,
                                      LPARAM lp)
{
    WaitDlgCtx *ctx = (WaitDlgCtx *)(LONG_PTR)GetWindowLongPtrW(dlg,
                                                                DWLP_USER);
    switch (msg) {
    case WM_INITDIALOG:
        ctx = (WaitDlgCtx *)lp;
        SetWindowLongPtrW(dlg, DWLP_USER, (LONG_PTR)ctx);
        PostMessageW(dlg, WAIT_DLG_START, 0, 0);
        return TRUE;
    case WAIT_DLG_START:
        if (!ctx || ctx->started) return TRUE;
        ctx->started = true;
        wait_dlg_layout(dlg, ctx);
        if (GetForegroundWindow() != dlg) SetForegroundWindow(dlg);
        {
            HWND fg = GetForegroundWindow();
            DWORD fpid = 0;
            if (fg) GetWindowThreadProcessId(fg, &fpid);
            win_log(WIN_LOG_INFO,
                    "elevate: wait shown fg=%p pid=%lu self=%p", (void *)fg,
                    (unsigned long)fpid, (void *)dlg);
        }
        ctx->job->wait_hwnd = dlg;
        ctx->thread = _beginthreadex(NULL, 0, elevate_worker, ctx->job, 0,
                                     NULL);
        if (!ctx->thread) {
            ctx->thread_failed = true;
            SetEvent(ctx->job->done);
        }
        SetTimer(dlg, WAIT_DLG_TIMER, 100, NULL);
        return TRUE;
    case WM_TIMER:
        if (wp == WAIT_DLG_TIMER && ctx && ctx->job && !ctx->ended) {
            if (WaitForSingleObject(ctx->job->done, 0) == WAIT_OBJECT_0) {
                HWND fg = GetForegroundWindow();
                DWORD fpid = 0;
                if (fg) GetWindowThreadProcessId(fg, &fpid);
                ctx->was_foreground = fg == dlg;
                win_log(WIN_LOG_INFO,
                        "elevate: wait done fg=%p pid=%lu self=%p was=%d",
                        (void *)fg, (unsigned long)fpid, (void *)dlg,
                        (int)ctx->was_foreground);
                ctx->ended = true;
                KillTimer(dlg, WAIT_DLG_TIMER);
                EndDialog(dlg, 1);
            }
        }
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp) == IDCANCEL || LOWORD(wp) == IDCLOSE) {
            if (ctx && ctx->job && !ctx->ended) {
                ctx->ended = true;
                ctx->cancelled = true;
                if (ctx->job->cancel) SetEvent(ctx->job->cancel);
                KillTimer(dlg, WAIT_DLG_TIMER);
                EndDialog(dlg, 2);
            }
            return TRUE;
        }
        if (LOWORD(wp) == IDOK) return TRUE;
        return FALSE;
    case WM_CLOSE:
        return TRUE;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_CLOSE) return TRUE;
        return FALSE;
    case WM_DESTROY:
        KillTimer(dlg, WAIT_DLG_TIMER);
        return TRUE;
    default:
        return FALSE;
    }
}

static void flash_tray(HWND hwnd)
{
    if (!hwnd) return;
    FLASHWINFO fi;
    memset(&fi, 0, sizeof fi);
    fi.cbSize = (UINT)sizeof fi;
    fi.hwnd = hwnd;
    fi.dwFlags = FLASHW_TRAY | FLASHW_TIMERNOFG;
    fi.uCount = 3;
    FlashWindowEx(&fi);
}

static bool force_owner_foreground(HWND owner)
{
    if (!owner) return false;
    if (GetForegroundWindow() == owner) return true;
    SetForegroundWindow(owner);
    if (GetForegroundWindow() == owner) return true;
    HWND fg = GetForegroundWindow();
    DWORD fg_tid = fg ? GetWindowThreadProcessId(fg, NULL) : 0;
    DWORD tid = GetCurrentThreadId();
    if (fg_tid && fg_tid != tid && AttachThreadInput(tid, fg_tid, TRUE)) {
        SetForegroundWindow(owner);
        AttachThreadInput(tid, fg_tid, FALSE);
    }
    return GetForegroundWindow() == owner;
}

static bool run_job_modal(HWND owner, ElevJob *job, WinElevateResult *out)
{
    if (!out) return false;
    memset(out, 0, sizeof *out);
    out->status = WIN_ELEVATE_PROTOCOL_ERROR;

    static const WCHAR k_text[] =
        L"Waiting for administrator confirmation...";
    uint8_t tpl[512];
    if (!build_wait_dialog_template(tpl, sizeof tpl, k_text, NULL)) {
        CloseHandle(job->done);
        if (job->cancel) CloseHandle(job->cancel);
        return false;
    }
    HWND prev_fg = owner ? GetForegroundWindow() : NULL;
    bool owner_was_fg = owner && prev_fg == owner;
    bool owner_was_iconic = owner && IsIconic(owner);
    WaitDlgCtx ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.job = job;
    INT_PTR dret = DialogBoxIndirectParamW(
        GetModuleHandleW(NULL), (LPCDLGTEMPLATEW)tpl, owner, wait_dlg_proc,
        (LPARAM)&ctx);
    if (ctx.font) DeleteObject(ctx.font);
    if (ctx.thread) {
        if (ctx.cancelled || dret != 1) SetEvent(job->cancel);
        WaitForSingleObject((HANDLE)ctx.thread, INFINITE);
        CloseHandle((HANDLE)ctx.thread);
    }
    if (dret == -1 || ctx.thread_failed) {
        CloseHandle(job->done);
        if (job->cancel) CloseHandle(job->cancel);
        return false;
    }
    if (ctx.cancelled
        && job->result.status == WIN_ELEVATE_PROTOCOL_ERROR) {
        job->result.status = WIN_ELEVATE_CANCELLED_UAC;
        job->result.winerr = ERROR_CANCELLED;
    }
    if (owner) {
        HWND fg = GetForegroundWindow();
        bool minimized_during = !owner_was_iconic && IsIconic(owner);
        bool fg_is_child = false;
        DWORD fpid = 0;
        if (fg) {
            GetWindowThreadProcessId(fg, &fpid);
            if (job->child_pid) fg_is_child = fpid == job->child_pid;
        }
        win_log(WIN_LOG_INFO,
                "elevate: modal closed fg=%p pid=%lu owner=%p enabled=%d "
                "owner_was_fg=%d was_fg=%d child=%lu min=%d child_fg=%d",
                (void *)fg, (unsigned long)fpid, (void *)owner,
                (int)(owner && IsWindowEnabled(owner)), (int)owner_was_fg,
                (int)ctx.was_foreground, (unsigned long)job->child_pid,
                (int)minimized_during, (int)fg_is_child);
        bool cancelled_uac = job->result.status == WIN_ELEVATE_CANCELLED_UAC;
        bool may_restore = ctx.was_foreground || fg == NULL || fg_is_child
                        || (owner_was_fg && cancelled_uac);
        if (!minimized_during && fg != owner && may_restore) {
            bool ok = force_owner_foreground(owner);
            HWND fg2 = GetForegroundWindow();
            win_log(WIN_LOG_INFO,
                    "elevate: restore setfg=%d fg=%p cancelled_uac=%d",
                    (int)ok, (void *)fg2, (int)cancelled_uac);
            if (!ok) flash_tray(owner);
        } else if (owner_was_fg && fg != owner && !minimized_during) {
            win_log(WIN_LOG_INFO, "elevate: restore flash fg=%p",
                    (void *)fg);
            flash_tray(owner);
        } else {
            win_log(WIN_LOG_INFO, "elevate: restore skip fg=%p",
                    (void *)fg);
        }
    }
    CloseHandle(job->done);
    if (job->cancel) CloseHandle(job->cancel);
    *out = job->result;
    return true;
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
    job.cancel = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!job.cancel) {
        CloseHandle(job.done);
        return false;
    }
    if (owner) {
        RECT pr;
        if (!IsIconic(owner) && GetWindowRect(owner, &pr)
            && pr.right > pr.left && pr.bottom > pr.top) {
            job.parent_rect = pr;
            job.has_parent_rect = true;
        }
    }
    return run_job_modal(owner, &job, out);
}

bool win_elevate_run_update_modal(HWND owner, const uint8_t *blob, size_t len,
                                  const uint8_t expected_sha256[32],
                                  WinElevateResult *out)
{
    if (!out) return false;
    memset(out, 0, sizeof *out);
    out->status = WIN_ELEVATE_PROTOCOL_ERROR;
    if (!blob || len == 0 || !expected_sha256) return false;
    ElevJob job;
    memset(&job, 0, sizeof job);
    job.kind = WIN_ELEVATE_KIND_UPDATE;
    job.bytes = blob;
    job.len = len;
    memcpy(job.expected_sha, expected_sha256, 32);
    job.verify_expected = true;
    job.done = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!job.done) return false;
    job.cancel = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!job.cancel) {
        CloseHandle(job.done);
        return false;
    }
    if (owner) {
        RECT pr;
        if (!IsIconic(owner) && GetWindowRect(owner, &pr)
            && pr.right > pr.left && pr.bottom > pr.top) {
            job.parent_rect = pr;
            job.has_parent_rect = true;
        }
    }
    return run_job_modal(owner, &job, out);
}

typedef struct {
    HANDLE   pipe;
    HANDLE   parent_proc;
    DWORD    parent_pid;
    HWND     wait_hwnd;
    RECT     parent_rect;
    bool     has_parent_rect;
    ULONGLONG start_ms;
    DWORD    timeout_ms;
} ConfirmCtx;

static void position_confirm_dialog(HWND hwnd, const RECT *parent_rect,
                                    bool has_parent_rect)
{
    HMONITOR mon = NULL;
    if (has_parent_rect && parent_rect && parent_rect->right > parent_rect->left
        && parent_rect->bottom > parent_rect->top) {
        mon = MonitorFromRect(parent_rect, MONITOR_DEFAULTTONEAREST);
    }
    if (!mon) {
        POINT pt = { 0, 0 };
        mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    }
    MONITORINFO mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    RECT work;
    if (mon && GetMonitorInfoW(mon, &mi)) {
        work = mi.rcWork;
    } else if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        work.left = 0;
        work.top = 0;
        work.right = GetSystemMetrics(SM_CXSCREEN);
        work.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    RECT wr;
    if (!GetWindowRect(hwnd, &wr)) return;
    int w = wr.right - wr.left;
    int h = wr.bottom - wr.top;
    int work_w = work.right - work.left;
    int work_h = work.bottom - work.top;
    int x = work.left + (work_w - w) / 2;
    int y = work.top + (work_h - h) / 2;
    if (x < work.left) x = work.left;
    if (y < work.top) y = work.top;
    if (x + w > work.right) x = work.right - w;
    if (y + h > work.bottom) y = work.bottom - h;
    SetWindowPos(hwnd, HWND_TOPMOST, x, y, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE);
}

static HRESULT CALLBACK confirm_cb(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                   LONG_PTR data)
{
    (void)lp;
    ConfirmCtx *ctx = (ConfirmCtx *)data;
    switch (msg) {
    case TDN_CREATED:
        if (ctx)
            position_confirm_dialog(hwnd, &ctx->parent_rect,
                                    ctx->has_parent_rect);
        SetForegroundWindow(hwnd);
        BringWindowToTop(hwnd);
        if (GetForegroundWindow() != hwnd) flash_tray(hwnd);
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
        if (ctx) {
            if (ctx->wait_hwnd && GetForegroundWindow() == hwnd)
                SetForegroundWindow(ctx->wait_hwnd);
            if (ctx->parent_pid)
                AllowSetForegroundWindow(ctx->parent_pid);
        }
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

static int child_send_result(ElevPipe *io, const WinElevateResponseHeader *res,
                             uint32_t version)
{
    uint8_t buf[WIN_ELEVATE_RES_FIXED];
    win_elevate_encode_response_header(res, version, buf);
    DWORD err = 0;
    (void)pipe_write_all(io, buf, sizeof buf, WIN_ELEVATE_IO_TIMEOUT_MS,
                         &err);
    return win_elevate_proto_exit_code((WinElevateProtoStatus)res->status);
}

static int child_fail(ElevPipe *io, uint32_t version, const uint8_t nonce[16],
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
    return child_send_result(io, &res, version);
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

typedef struct {
    HANDLE    parent_proc;
    HANDLE    pipe;
    ULONGLONG deadline_ms;
} UpdateConfirmCtx;

static HRESULT CALLBACK update_confirm_cb(HWND hwnd, UINT msg, WPARAM wp,
                                          LPARAM lp, LONG_PTR data)
{
    (void)wp;
    (void)lp;
    if (msg == TDN_TIMER) {
        UpdateConfirmCtx *ctx = (UpdateConfirmCtx *)(uintptr_t)data;
        bool dead = false;
        if (ctx->parent_proc
            && WaitForSingleObject(ctx->parent_proc, 0) == WAIT_OBJECT_0)
            dead = true;
        if (ctx->pipe && !pipe_alive(ctx->pipe)) dead = true;
        if (ctx->deadline_ms && GetTickCount64() >= ctx->deadline_ms)
            dead = true;
        if (dead) {
            PostMessageW(hwnd, TDM_CLICK_BUTTON, IDCANCEL, 0);
        }
    }
    return S_OK;
}

static int child_update(ElevPipe *io, uint32_t version,
                        const WinElevateRequestHeader *req,
                        const uint8_t *blob, size_t blob_len,
                        HANDLE parent_proc)
{
    if (!blob || blob_len < 4u + 64u + 1u)
        return child_fail(io, version, req->nonce,
                          WIN_ELEVATE_PROTO_BAD_REQUEST, ERROR_INVALID_DATA,
                          req->payload_size, req->payload_sha256);

    uint32_t man_len = get32(blob);
    if (man_len == 0 || man_len > 64u * 1024u
        || blob_len < 4u + man_len + 64u)
        return child_fail(io, version, req->nonce,
                          WIN_ELEVATE_PROTO_BAD_REQUEST, ERROR_INVALID_DATA,
                          req->payload_size, req->payload_sha256);
    size_t exe_len = blob_len - 4u - man_len - 64u;
    if (exe_len == 0)
        return child_fail(io, version, req->nonce,
                          WIN_ELEVATE_PROTO_BAD_REQUEST, ERROR_INVALID_DATA,
                          req->payload_size, req->payload_sha256);

    const uint8_t *man = blob + 4;
    const uint8_t *sig = man + man_len;
    const uint8_t *exe = sig + 64;

    BrdUpdateManifest m;
    if (!win_update_verify_manifest(man, man_len, sig, 64)
        || brd_update_manifest_parse((const char *)man, man_len, &m)
               != BRD_UPDATE_MANIFEST_OK
        || !win_update_pe_is_x64(exe, exe_len)
        || !win_elevate_payload_matches(&m, exe, exe_len)) {
        return child_fail(io, version, req->nonce,
                          WIN_ELEVATE_PROTO_VERIFY_FAILED, ERROR_CRC,
                          req->payload_size, req->payload_sha256);
    }

    WCHAR self[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, self, (DWORD)ARRAYSIZE(self));
    if (n == 0 || n >= ARRAYSIZE(self))
        return child_fail(io, version, req->nonce,
                          WIN_ELEVATE_PROTO_VERIFY_FAILED,
                          ERROR_INSUFFICIENT_BUFFER, req->payload_size,
                          req->payload_sha256);
    BrdUpdateVersion disk;
    if (!win_file_version(self, &disk)
        || brd_update_version_compare(m.version, disk) <= 0)
        return child_fail(io, version, req->nonce,
                          WIN_ELEVATE_PROTO_NOT_NEWER, ERROR_SUCCESS,
                          req->payload_size, req->payload_sha256);

    WCHAR content[600];
    swprintf_s(content, ARRAYSIZE(content),
               L"Replace\n%ls\nwith Bred4 %u.%u.%u?", self, m.version.major,
               m.version.minor, m.version.patch);
    TASKDIALOGCONFIG cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.cbSize = sizeof cfg;
    cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_CALLBACK_TIMER;
    cfg.pszWindowTitle = L"Bred4 Update";
    cfg.pszMainIcon = TD_SHIELD_ICON;
    cfg.pszMainInstruction = L"Install the update?";
    cfg.pszContent = content;
    cfg.dwCommonButtons = TDCBF_YES_BUTTON | TDCBF_NO_BUTTON;
    cfg.nDefaultButton = IDNO;
    UpdateConfirmCtx ctx = { parent_proc, io->pipe,
                             GetTickCount64() + WIN_ELEVATE_CONFIRM_TIMEOUT_MS };
    cfg.pfCallback = update_confirm_cb;
    cfg.lpCallbackData = (LONG_PTR)&ctx;
    int button = IDNO;
    (void)show_task_dialog(&cfg, &button);
    if (button != IDYES)
        return child_fail(io, version, req->nonce,
                          WIN_ELEVATE_PROTO_CANCELLED, ERROR_CANCELLED,
                          req->payload_size, req->payload_sha256);
    if (!pipe_alive(io->pipe))
        return child_fail(io, version, req->nonce,
                          WIN_ELEVATE_PROTO_CANCELLED, ERROR_CANCELLED,
                          req->payload_size, req->payload_sha256);

    DWORD werr = 0;
    if (!win_file_replace_exe(self, exe, exe_len, &m.version, &werr))
        return child_fail(io, version, req->nonce,
                          werr == WIN_FILE_E_NOT_NEWER
                              ? WIN_ELEVATE_PROTO_NOT_NEWER
                              : WIN_ELEVATE_PROTO_WRITE_FAILED,
                          werr, req->payload_size, req->payload_sha256);

    uint8_t exe_sha[32];
    if (!win_update_sha256(exe, exe_len, exe_sha))
        memset(exe_sha, 0, sizeof exe_sha);
    WinElevateResponseHeader res;
    memset(&res, 0, sizeof res);
    res.status = WIN_ELEVATE_PROTO_OK;
    res.payload_size = req->payload_size;
    memcpy(res.payload_sha256, req->payload_sha256, 32);
    memcpy(res.nonce, req->nonce, 16);
    res.final_size = exe_len;
    memcpy(res.final_sha256, exe_sha, 32);
    return child_send_result(io, &res, version);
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
    ElevPipe io = { pipe, ev, NULL };
    uint8_t head[12];
    DWORD io_err = 0;
    if (!pipe_read_all(&io, head, sizeof head, 30000, &io_err)) {
        CloseHandle(ev);
        CloseHandle(pipe);
        return 13;
    }
    if (memcmp(head, k_req_magic, 8) != 0) {
        CloseHandle(ev);
        CloseHandle(pipe);
        return 13;
    }
    uint32_t proto_ver = get32(head + 8);
    WinElevateRequestHeader req;
    WinElevateKind kind = WIN_ELEVATE_KIND_SAVE;
    WCHAR target[MAX_PATH];
    if (proto_ver == WIN_ELEVATE_PROTOCOL_VERSION_SAVE) {
        uint8_t hdr_buf[WIN_ELEVATE_REQ_FIXED];
        memcpy(hdr_buf, head, sizeof head);
        if (!pipe_read_all(&io, hdr_buf + sizeof head,
                           sizeof hdr_buf - sizeof head, 30000, &io_err)
            || !win_elevate_decode_request_header(hdr_buf, &req)
            || req.target_chars == 0 || req.target_chars > MAX_PATH
            || req.payload_size > WIN_ELEVATE_MAX_PAYLOAD) {
            CloseHandle(ev);
            CloseHandle(pipe);
            return 13;
        }
    } else if (proto_ver == WIN_ELEVATE_PROTOCOL_VERSION_UPDATE) {
        uint8_t hdr_buf[WIN_ELEVATE_REQ_UPDATE_FIXED];
        memcpy(hdr_buf, head, sizeof head);
        uint32_t k = 0;
        if (!pipe_read_all(&io, hdr_buf + sizeof head,
                           sizeof hdr_buf - sizeof head, 30000, &io_err)
            || !win_elevate_decode_update_request(hdr_buf, &k, &req)
            || req.target_chars != 0 || req.payload_size == 0
            || req.payload_size > WIN_ELEVATE_MAX_PAYLOAD) {
            CloseHandle(ev);
            CloseHandle(pipe);
            return 13;
        }
        kind = (WinElevateKind)k;
    } else {
        TASKDIALOGCONFIG cfg;
        memset(&cfg, 0, sizeof cfg);
        cfg.cbSize = sizeof cfg;
        cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
        cfg.pszWindowTitle = L"Bred4";
        cfg.pszMainIcon = TD_INFORMATION_ICON;
        cfg.pszContent = L"Bred4 was updated. Restart the application.";
        int button = 0;
        show_task_dialog(&cfg, &button);
        CloseHandle(ev);
        CloseHandle(pipe);
        return (int)win_elevate_proto_exit_code(WIN_ELEVATE_PROTO_BAD_REQUEST);
    }

    if (kind == WIN_ELEVATE_KIND_SAVE) {
        if (req.target_chars * sizeof(WCHAR) > sizeof target
            || !pipe_read_all(&io, target, req.target_chars * sizeof(WCHAR),
                              30000, &io_err)) {
            CloseHandle(ev);
            CloseHandle(pipe);
            return 13;
        }
        if (target[req.target_chars - 1] != 0
            || wcslen(target) + 1 != req.target_chars) {
            int rc = child_fail(&io, proto_ver, req.nonce,
                                WIN_ELEVATE_PROTO_BAD_REQUEST,
                                ERROR_INVALID_NAME, 0, req.payload_sha256);
            CloseHandle(ev);
            CloseHandle(pipe);
            return rc;
        }
        WCHAR norm[MAX_PATH];
        if (!win_elevate_validate_target_path(target, norm)) {
            int rc = child_fail(&io, proto_ver, req.nonce,
                                WIN_ELEVATE_PROTO_BAD_REQUEST,
                                ERROR_INVALID_NAME, 0, req.payload_sha256);
            CloseHandle(ev);
            CloseHandle(pipe);
            return rc;
        }
        wcscpy(target, norm);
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
    uint8_t *payload = NULL;
    if (req.payload_size > 0) {
        payload = (uint8_t *)malloc((size_t)req.payload_size);
        if (!payload) {
            int rc = child_fail(&io, proto_ver, req.nonce,
                                WIN_ELEVATE_PROTO_WRITE_FAILED,
                                ERROR_NOT_ENOUGH_MEMORY, 0,
                                req.payload_sha256);
            if (parent_proc) CloseHandle(parent_proc);
            CloseHandle(ev);
            CloseHandle(pipe);
            return rc;
        }
        bool rok = pipe_read_all(&io, payload, (size_t)req.payload_size,
                                 WIN_ELEVATE_IO_TIMEOUT_MS, &io_err);
        if (!rok) {
            free(payload);
            if (parent_proc) CloseHandle(parent_proc);
            CloseHandle(ev);
            CloseHandle(pipe);
            return 13;
        }
    }
    uint8_t payload_sha[32];
    if (!win_elevate_sha256(payload, (size_t)req.payload_size, payload_sha)
        || memcmp(payload_sha, req.payload_sha256, 32) != 0) {
        int rc = child_fail(&io, proto_ver, req.nonce, WIN_ELEVATE_PROTO_BAD_REQUEST,
                            ERROR_CRC, req.payload_size, req.payload_sha256);
        free(payload);
        if (parent_proc) CloseHandle(parent_proc);
        CloseHandle(ev);
        CloseHandle(pipe);
        return rc;
    }

    if (kind == WIN_ELEVATE_KIND_UPDATE) {
        int rc = child_update(&io, proto_ver, &req, payload,
                              (size_t)req.payload_size, parent_proc);
        free(payload);
        if (parent_proc) CloseHandle(parent_proc);
        CloseHandle(ev);
        CloseHandle(pipe);
        return rc;
    }

    bool target_existed = (req.flags & WIN_ELEVATE_REQ_FLAG_TARGET_EXISTED) != 0;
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
        int rc = child_fail(&io, proto_ver, req.nonce, WIN_ELEVATE_PROTO_WRITE_FAILED,
                            cerr, req.payload_size, payload_sha);
        free(payload);
        if (parent_proc) CloseHandle(parent_proc);
        CloseHandle(ev);
        CloseHandle(pipe);
        return rc;
    }
    if (target_existed) {
        if (!cur.exists) {
            int rc = child_fail(&io, proto_ver, req.nonce, WIN_ELEVATE_PROTO_CHANGED,
                                ERROR_FILE_NOT_FOUND, req.payload_size,
                                payload_sha);
            free(payload);
            if (parent_proc) CloseHandle(parent_proc);
            CloseHandle(ev);
            CloseHandle(pipe);
            return rc;
        }
        if (cur.attrs & FILE_ATTRIBUTE_DIRECTORY) {
            int rc = child_fail(&io, proto_ver, req.nonce, WIN_ELEVATE_PROTO_BAD_REQUEST,
                                ERROR_DIRECTORY, req.payload_size,
                                payload_sha);
            free(payload);
            if (parent_proc) CloseHandle(parent_proc);
            CloseHandle(ev);
            CloseHandle(pipe);
            return rc;
        }
        if (!win_file_identity_equal(&cur, &baseline)) {
            int rc = child_fail(&io, proto_ver, req.nonce, WIN_ELEVATE_PROTO_CHANGED,
                                ERROR_FILE_INVALID, req.payload_size,
                                payload_sha);
            free(payload);
            if (parent_proc) CloseHandle(parent_proc);
            CloseHandle(ev);
            CloseHandle(pipe);
            return rc;
        }
        if (cur.attrs & FILE_ATTRIBUTE_READONLY) {
            int rc = child_fail(&io, proto_ver, req.nonce, WIN_ELEVATE_PROTO_WRITE_FAILED,
                                ERROR_ACCESS_DENIED, req.payload_size,
                                payload_sha);
            free(payload);
            if (parent_proc) CloseHandle(parent_proc);
            CloseHandle(ev);
            CloseHandle(pipe);
            return rc;
        }
    } else {
        if (cur.exists) {
            int rc = child_fail(&io, proto_ver, req.nonce, WIN_ELEVATE_PROTO_CHANGED,
                                ERROR_FILE_EXISTS, req.payload_size,
                                payload_sha);
            free(payload);
            if (parent_proc) CloseHandle(parent_proc);
            CloseHandle(ev);
            CloseHandle(pipe);
            return rc;
        }
    }

    if (parent_dead || !pipe_alive(pipe)) {
        int rc = child_fail(&io, proto_ver, req.nonce, WIN_ELEVATE_PROTO_CANCELLED,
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
    memset(&ctx, 0, sizeof ctx);
    ctx.pipe = pipe;
    ctx.parent_proc = parent_proc;
    ctx.parent_pid = req.parent_pid;
    if (req.wait_hwnd && req.parent_pid) {
        HWND h = (HWND)(uintptr_t)req.wait_hwnd;
        DWORD wpid = 0;
        if (IsWindow(h)) {
            GetWindowThreadProcessId(h, &wpid);
            if (wpid == req.parent_pid) ctx.wait_hwnd = h;
        }
    }
    if ((req.flags & WIN_ELEVATE_REQ_FLAG_PARENT_RECT)
        && req.parent_right > req.parent_left
        && req.parent_bottom > req.parent_top) {
        ctx.has_parent_rect = true;
        ctx.parent_rect.left = req.parent_left;
        ctx.parent_rect.top = req.parent_top;
        ctx.parent_rect.right = req.parent_right;
        ctx.parent_rect.bottom = req.parent_bottom;
    }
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
        int rc = child_fail(&io, proto_ver, req.nonce, st,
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
        int rc = child_fail(&io, proto_ver, req.nonce, WIN_ELEVATE_PROTO_CANCELLED,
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
    child_send_result(&io, &res, proto_ver);
    free(payload);
    CloseHandle(ev);
    CloseHandle(pipe);
    return rc;
}
