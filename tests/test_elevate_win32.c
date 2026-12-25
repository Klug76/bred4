#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include "utest.h"
#include "platform/win32/win_elevate.h"
#include "platform/win32/win_file_io.h"
#include "platform/win32/win_log.h"
#include "platform/win32/win_update_verify.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifdef _DEBUG
#include <crtdbg.h>
static void quiet_crt(void)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX
                 | SEM_NOOPENFILEERRORBOX);
    for (int kind = _CRT_WARN; kind <= _CRT_ASSERT; kind++) {
        _CrtSetReportMode(kind, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR);
    }
}
#endif

struct ElevFixture {
    WCHAR dir[MAX_PATH];
};

UTEST_F_SETUP(ElevFixture)
{
    WCHAR tmp[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    ASSERT_TRUE(n > 0 && n < MAX_PATH);
    static unsigned seq;
    int k = swprintf(utest_fixture->dir, MAX_PATH,
                     L"%lsbred4_elev_%lu_%u", tmp,
                     (unsigned long)GetCurrentProcessId(), ++seq);
    ASSERT_TRUE(k > 0 && k < MAX_PATH);
    if (!CreateDirectoryW(utest_fixture->dir, NULL))
        ASSERT_EQ((DWORD)ERROR_ALREADY_EXISTS, GetLastError());
}

UTEST_F_TEARDOWN(ElevFixture)
{
    (void)utest_result;
    WCHAR pattern[MAX_PATH];
    if (swprintf(pattern, MAX_PATH, L"%ls\\*", utest_fixture->dir) > 0) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pattern, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0
                    || wcscmp(fd.cFileName, L"..") == 0)
                    continue;
                WCHAR p[MAX_PATH];
                if (swprintf(p, MAX_PATH, L"%ls\\%ls", utest_fixture->dir,
                             fd.cFileName) > 0) {
                    SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL);
                    DeleteFileW(p);
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    RemoveDirectoryW(utest_fixture->dir);
}

static bool read_file(const WCHAR *path, uint8_t *buf, size_t cap,
                      size_t *out_len)
{
    *out_len = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    bool ok = ReadFile(h, buf, (DWORD)cap, &got, NULL) != FALSE;
    CloseHandle(h);
    *out_len = got;
    return ok;
}

UTEST(Elevate, Sha256Vector)
{
    uint8_t out[32];
    ASSERT_TRUE(win_elevate_sha256((const uint8_t *)"abc", 3, out));
    static const uint8_t want[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
        0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
        0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad,
    };
    ASSERT_TRUE(memcmp(out, want, 32) == 0);
    ASSERT_TRUE(win_elevate_sha256(NULL, 0, out));
}

UTEST(Elevate, RequestRoundtrip)
{
    ASSERT_EQ(140u, WIN_ELEVATE_REQ_FIXED);
    ASSERT_EQ(144u, WIN_ELEVATE_RES_FIXED);
    WinElevateRequestHeader req;
    memset(&req, 0, sizeof req);
    req.flags = WIN_ELEVATE_REQ_FLAG_TARGET_EXISTED
              | WIN_ELEVATE_REQ_FLAG_PARENT_RECT;
    req.target_chars = 7;
    for (int i = 0; i < 16; i++) req.nonce[i] = (uint8_t)(i + 1);
    req.parent_pid = 4242;
    req.parent_creation_time = 0x1122334455667788ull;
    req.baseline_size = 123456789ull;
    req.baseline_mtime = 987654321ull;
    req.baseline_volume = 0xABCDEF01u;
    req.baseline_index = 0x0102030405060708ull;
    req.parent_left = -1200;
    req.parent_top = 40;
    req.parent_right = -200;
    req.parent_bottom = 720;
    req.wait_hwnd = 0x123456789ABCull;
    req.payload_size = 0x10203040ull;
    for (int i = 0; i < 32; i++) req.payload_sha256[i] = (uint8_t)(255 - i);

    uint8_t buf[WIN_ELEVATE_REQ_FIXED];
    ASSERT_TRUE(win_elevate_encode_request_header(&req, buf));
    WinElevateRequestHeader got;
    ASSERT_TRUE(win_elevate_decode_request_header(buf, &got));
    ASSERT_EQ(req.flags, got.flags);
    ASSERT_EQ(req.target_chars, got.target_chars);
    ASSERT_EQ(req.parent_pid, got.parent_pid);
    ASSERT_EQ(req.parent_creation_time, got.parent_creation_time);
    ASSERT_EQ(req.baseline_size, got.baseline_size);
    ASSERT_EQ(req.baseline_mtime, got.baseline_mtime);
    ASSERT_EQ(req.baseline_volume, got.baseline_volume);
    ASSERT_EQ(req.baseline_index, got.baseline_index);
    ASSERT_EQ(req.parent_left, got.parent_left);
    ASSERT_EQ(req.parent_top, got.parent_top);
    ASSERT_EQ(req.parent_right, got.parent_right);
    ASSERT_EQ(req.parent_bottom, got.parent_bottom);
    ASSERT_EQ(req.wait_hwnd, got.wait_hwnd);
    ASSERT_EQ(req.payload_size, got.payload_size);
    ASSERT_TRUE(memcmp(req.nonce, got.nonce, 16) == 0);
    ASSERT_TRUE(memcmp(req.payload_sha256, got.payload_sha256, 32) == 0);

    buf[0] = 0;
    ASSERT_FALSE(win_elevate_decode_request_header(buf, &got));
    ASSERT_TRUE(win_elevate_encode_request_header(&req, buf));
    buf[8] = 2;
    ASSERT_FALSE(win_elevate_decode_request_header(buf, &got));
    ASSERT_TRUE(win_elevate_encode_request_header(&req, buf));
    buf[12] = 4;
    ASSERT_FALSE(win_elevate_decode_request_header(buf, &got));
}

UTEST(Elevate, ResponseRoundtrip)
{
    WinElevateResponseHeader res;
    memset(&res, 0, sizeof res);
    res.status = WIN_ELEVATE_PROTO_VERIFY_FAILED;
    res.winerr = ERROR_ACCESS_DENIED;
    res.flags = 1;
    for (int i = 0; i < 16; i++) res.nonce[i] = (uint8_t)i;
    res.payload_size = 4444;
    res.final_size = 5555;
    res.final_volume = 0x12345678u;
    res.final_index = 0xDEADBEEFCAFEBABEull;
    res.final_mtime = 0x0011223344556677ull;
    res.final_attrs = 0x20;
    for (int i = 0; i < 32; i++) {
        res.payload_sha256[i] = (uint8_t)(i * 3);
        res.final_sha256[i] = (uint8_t)(i * 5);
    }
    uint8_t buf[WIN_ELEVATE_RES_FIXED];
    ASSERT_TRUE(win_elevate_encode_response_header(
        &res, WIN_ELEVATE_PROTOCOL_VERSION_SAVE, buf));
    WinElevateResponseHeader got;
    ASSERT_TRUE(win_elevate_decode_response_header(
        buf, WIN_ELEVATE_PROTOCOL_VERSION_SAVE, &got));
    ASSERT_EQ(res.status, got.status);
    ASSERT_EQ(res.winerr, got.winerr);
    ASSERT_EQ(res.flags, got.flags);
    ASSERT_EQ(res.payload_size, got.payload_size);
    ASSERT_EQ(res.final_size, got.final_size);
    ASSERT_EQ(res.final_volume, got.final_volume);
    ASSERT_EQ(res.final_index, got.final_index);
    ASSERT_EQ(res.final_mtime, got.final_mtime);
    ASSERT_EQ(res.final_attrs, got.final_attrs);
    ASSERT_TRUE(memcmp(res.nonce, got.nonce, 16) == 0);
    ASSERT_TRUE(memcmp(res.payload_sha256, got.payload_sha256, 32) == 0);
    ASSERT_TRUE(memcmp(res.final_sha256, got.final_sha256, 32) == 0);
    buf[7] = 0;
    ASSERT_FALSE(win_elevate_decode_response_header(
        buf, WIN_ELEVATE_PROTOCOL_VERSION_SAVE, &got));
    ASSERT_TRUE(win_elevate_encode_response_header(
        &res, WIN_ELEVATE_PROTOCOL_VERSION_SAVE, buf));
    ASSERT_FALSE(win_elevate_decode_response_header(
        buf, WIN_ELEVATE_PROTOCOL_VERSION_UPDATE, &got));
    buf[8] = 2;
    ASSERT_FALSE(win_elevate_decode_response_header(
        buf, WIN_ELEVATE_PROTOCOL_VERSION_SAVE, &got));
}

UTEST(Elevate, ExitCodeMapping)
{
    ASSERT_EQ(0u, win_elevate_proto_exit_code(WIN_ELEVATE_PROTO_OK));
    ASSERT_EQ(10u, win_elevate_proto_exit_code(WIN_ELEVATE_PROTO_CHANGED));
    ASSERT_EQ(11u, win_elevate_proto_exit_code(WIN_ELEVATE_PROTO_WRITE_FAILED));
    ASSERT_EQ(12u, win_elevate_proto_exit_code(WIN_ELEVATE_PROTO_CANCELLED));
    ASSERT_EQ(13u, win_elevate_proto_exit_code(WIN_ELEVATE_PROTO_BAD_REQUEST));
    ASSERT_EQ(14u, win_elevate_proto_exit_code(WIN_ELEVATE_PROTO_NOT_ELEVATED));
    ASSERT_EQ(15u, win_elevate_proto_exit_code(WIN_ELEVATE_PROTO_VERIFY_FAILED));
    ASSERT_EQ(16u, win_elevate_proto_exit_code(WIN_ELEVATE_PROTO_NOT_NEWER));
    for (int i = (int)WIN_ELEVATE_PROTO_OK;
         i <= (int)WIN_ELEVATE_PROTO_NOT_NEWER; i++) {
        WinElevateProtoStatus s = (WinElevateProtoStatus)i;
        DWORD code = win_elevate_proto_exit_code(s);
        WinElevateProtoStatus back;
        ASSERT_TRUE(win_elevate_proto_from_exit_code(code, &back));
        ASSERT_EQ(s, back);
    }
    WinElevateProtoStatus bad;
    ASSERT_FALSE(win_elevate_proto_from_exit_code(99, &bad));
}

static uint32_t test_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)
        | ((uint32_t)p[3] << 24);
}

UTEST(Elevate, SaveRequestStaysV3)
{
    WinElevateRequestHeader req;
    memset(&req, 0, sizeof req);
    req.flags = WIN_ELEVATE_REQ_FLAG_TARGET_EXISTED;
    req.target_chars = 7;
    req.payload_size = 9;
    uint8_t buf[WIN_ELEVATE_REQ_FIXED];
    ASSERT_TRUE(win_elevate_encode_request_header(&req, buf));
    ASSERT_EQ((uint32_t)WIN_ELEVATE_REQ_FIXED, (uint32_t)sizeof buf);
    ASSERT_EQ(0, memcmp(buf, "BRD4PIP1", 8));
    ASSERT_EQ(3u, test_rd32(buf + 8));
    ASSERT_EQ((uint32_t)WIN_ELEVATE_REQ_FLAG_TARGET_EXISTED,
              test_rd32(buf + 12));
    ASSERT_EQ(7u, test_rd32(buf + 16));
    WinElevateRequestHeader got;
    ASSERT_TRUE(win_elevate_decode_request_header(buf, &got));
    ASSERT_EQ(req.target_chars, got.target_chars);
    ASSERT_EQ(req.payload_size, got.payload_size);
}

UTEST(Elevate, UpdateRequestRoundtrip)
{
    WinElevateRequestHeader req;
    memset(&req, 0, sizeof req);
    for (int i = 0; i < 16; i++) req.nonce[i] = (uint8_t)i;
    req.parent_pid = 4242;
    req.payload_size = 777;
    for (int i = 0; i < 32; i++) req.payload_sha256[i] = (uint8_t)(i + 1);

    uint8_t buf[WIN_ELEVATE_REQ_UPDATE_FIXED];
    ASSERT_TRUE(win_elevate_encode_update_request(
        &req, WIN_ELEVATE_KIND_UPDATE, buf));
    ASSERT_EQ((uint32_t)WIN_ELEVATE_REQ_UPDATE_FIXED, (uint32_t)sizeof buf);
    ASSERT_EQ(0, memcmp(buf, "BRD4PIP1", 8));
    ASSERT_EQ(4u, test_rd32(buf + 8));
    ASSERT_EQ(1u, test_rd32(buf + 12));
    ASSERT_EQ(0u, test_rd32(buf + 16));

    uint32_t kind = 0;
    WinElevateRequestHeader got;
    ASSERT_TRUE(win_elevate_decode_update_request(buf, &kind, &got));
    ASSERT_EQ(1u, kind);
    ASSERT_EQ(req.parent_pid, got.parent_pid);
    ASSERT_EQ(req.payload_size, got.payload_size);
    ASSERT_TRUE(memcmp(req.nonce, got.nonce, 16) == 0);
    ASSERT_TRUE(memcmp(req.payload_sha256, got.payload_sha256, 32) == 0);

    uint8_t wrong[WIN_ELEVATE_REQ_UPDATE_FIXED];
    memcpy(wrong, buf, sizeof wrong);
    wrong[12] = 2;
    ASSERT_FALSE(win_elevate_decode_update_request(wrong, &kind, &got));
    ASSERT_FALSE(win_elevate_decode_request_header(buf, &got));
}

UTEST(Elevate, TargetPathValidation)
{
    WCHAR norm[MAX_PATH];
    ASSERT_TRUE(win_elevate_validate_target_path(L"C:\\dir\\file.txt", norm));
    ASSERT_TRUE(_wcsicmp(norm, L"C:\\dir\\file.txt") == 0);
    ASSERT_FALSE(win_elevate_validate_target_path(L"relative.txt", norm));
    ASSERT_FALSE(win_elevate_validate_target_path(L"\\\\?\\C:\\x.txt", norm));
    ASSERT_FALSE(win_elevate_validate_target_path(L"\\\\.\\C:\\x.txt", norm));
    ASSERT_FALSE(win_elevate_validate_target_path(
        L"\\\\server\\share\\x.txt", norm));
    ASSERT_FALSE(win_elevate_validate_target_path(L"C:\\x:stream", norm));
    ASSERT_FALSE(win_elevate_validate_target_path(L"", norm));
}

UTEST(Elevate, DisplayPathSanitize)
{
    WCHAR out[MAX_PATH];
    ASSERT_TRUE(win_elevate_display_path(
        L"\\\\?\\C:\\dir\\a\u202Etxt.exe", out, ARRAYSIZE(out)));
    ASSERT_TRUE(wcscmp(out, L"C:\\dir\\a?txt.exe") == 0);
    ASSERT_TRUE(win_elevate_display_path(
        L"C:\\dir\\a\x01" L"b\ufeff.txt", out, ARRAYSIZE(out)));
    ASSERT_TRUE(wcscmp(out, L"C:\\dir\\a?b?.txt") == 0);
    ASSERT_TRUE(win_elevate_display_path(
        L"\\\\?\\UNC\\server\\share\\x", out, ARRAYSIZE(out)));
    ASSERT_TRUE(wcscmp(out, L"\\\\server\\share\\x") == 0);
}

UTEST(Elevate, SeenState)
{
    win_elevate_seen_reset();
    WinFileIdentity id;
    memset(&id, 0, sizeof id);
    id.exists = true;
    id.size = 10;
    id.mtime = 20;
    id.volume = 30;
    id.index = 40;
    ASSERT_FALSE(win_elevate_seen_matches(L"C:\\x", &id, true));
    win_elevate_seen_set(L"C:\\x", &id);
    ASSERT_TRUE(win_elevate_seen_matches(L"C:\\x", &id, true));
    ASSERT_FALSE(win_elevate_seen_matches(L"C:\\y", &id, true));
    WinFileIdentity id2 = id;
    id2.mtime = 21;
    ASSERT_FALSE(win_elevate_seen_matches(L"C:\\x", &id2, true));
    ASSERT_FALSE(win_elevate_seen_matches(L"C:\\x", &id, false));
    win_elevate_seen_reset();
    ASSERT_FALSE(win_elevate_seen_matches(L"C:\\x", &id, true));
}

UTEST_F(ElevFixture, IdentityAndVerifiedWrite)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(swprintf(p, MAX_PATH, L"%ls\\target.txt", utest_fixture->dir)
                > 0);
    const uint8_t first[] = "hello";
    WinFileIdentity id;
    DWORD err = 99;
    WinFileVerifiedWriteResult r = win_file_write_verified(
        p, first, 5, false, NULL, &err, &id);
    ASSERT_EQ(WIN_FILE_WRITE_OK, r);
    ASSERT_EQ(0u, err);
    ASSERT_TRUE(id.exists);
    ASSERT_EQ(5ull, id.size);

    WinFileIdentity got;
    ASSERT_TRUE(win_file_identity_get(p, &got, &err));
    ASSERT_TRUE(got.exists);
    ASSERT_TRUE(win_file_identity_equal(&id, &got));

    uint8_t buf[32];
    size_t len = 0;
    ASSERT_TRUE(read_file(p, buf, sizeof buf, &len));
    ASSERT_EQ(5u, len);
    ASSERT_TRUE(memcmp(buf, "hello", 5) == 0);

    r = win_file_write_verified(p, (const uint8_t *)"again", 5, false, NULL,
                                &err, &id);
    ASSERT_EQ(WIN_FILE_WRITE_CHANGED, r);

    r = win_file_write_verified(p, (const uint8_t *)"world!", 6, true, &got,
                                &err, &id);
    ASSERT_EQ(WIN_FILE_WRITE_OK, r);
    ASSERT_TRUE(id.exists);
    ASSERT_EQ(6ull, id.size);
    ASSERT_TRUE(read_file(p, buf, sizeof buf, &len));
    ASSERT_EQ(6u, len);
    ASSERT_TRUE(memcmp(buf, "world!", 6) == 0);

    WinFileIdentity stale = got;
    r = win_file_write_verified(p, (const uint8_t *)"stale", 5, true,
                                &stale, &err, &id);
    ASSERT_EQ(WIN_FILE_WRITE_CHANGED, r);
    ASSERT_TRUE(read_file(p, buf, sizeof buf, &len));
    ASSERT_EQ(6u, len);
    ASSERT_TRUE(memcmp(buf, "world!", 6) == 0);

    ASSERT_TRUE(SetFileAttributesW(p, FILE_ATTRIBUTE_READONLY));
    ASSERT_TRUE(win_file_identity_get(p, &got, &err));
    ASSERT_TRUE((got.attrs & FILE_ATTRIBUTE_READONLY) != 0);
    r = win_file_write_verified(p, (const uint8_t *)"x", 1, true, &got,
                                &err, &id);
    ASSERT_EQ(WIN_FILE_WRITE_READ_ONLY, r);
    ASSERT_TRUE(read_file(p, buf, sizeof buf, &len));
    ASSERT_EQ(6u, len);
    ASSERT_TRUE(memcmp(buf, "world!", 6) == 0);
    SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL);

    WCHAR missing[MAX_PATH];
    ASSERT_TRUE(swprintf(missing, MAX_PATH, L"%ls\\missing.txt",
                         utest_fixture->dir) > 0);
    WinFileIdentity mid;
    ASSERT_TRUE(win_file_identity_get(missing, &mid, &err));
    ASSERT_FALSE(mid.exists);
    ASSERT_EQ(0u, err);
}

UTEST(Elevate, VerifyPrimitives)
{
    const uint8_t abc[] = "abc";
    uint8_t digest[32];
    ASSERT_TRUE(win_update_sha256(abc, 3, digest));
    ASSERT_EQ(0xBA, (int)digest[0]);
    ASSERT_EQ(0x78, (int)digest[1]);
    ASSERT_EQ(0x16, (int)digest[2]);

    uint8_t pe[0x40 + 24];
    memset(pe, 0, sizeof pe);
    pe[0] = 'M';
    pe[1] = 'Z';
    pe[0x3C] = 0x40;
    pe[0x40] = 'P';
    pe[0x41] = 'E';
    pe[0x44] = 0x64;
    pe[0x45] = 0x86;
    ASSERT_TRUE(win_update_pe_is_x64(pe, sizeof pe));
    pe[0x45] = 0x14;
    ASSERT_FALSE(win_update_pe_is_x64(pe, sizeof pe));
    pe[0x45] = 0x86;
    pe[0x40] = 'X';
    ASSERT_FALSE(win_update_pe_is_x64(pe, sizeof pe));
}

UTEST(Elevate, ManifestSignatureRejected)
{
    static const char manifest[] =
        "{\"schema\":1,\"product\":\"bred4\",\"version\":\"0.3.4\","
        "\"arch\":\"x64\",\"asset\":\"bred4-0.3.4-windows-x64.exe\","
        "\"size\":1,\"sha256\":\"00\"}";
    uint8_t sig[64];
    memset(sig, 0, sizeof sig);
    ASSERT_FALSE(win_update_verify_manifest((const uint8_t *)manifest,
                                             strlen(manifest), sig, 64));
    ASSERT_FALSE(win_update_verify_manifest((const uint8_t *)manifest,
                                             strlen(manifest), sig, 63));
}

static bool manifest_for(const uint8_t *exe, size_t len,
                         uint64_t declared_size, BrdUpdateManifest *out)
{
    uint8_t digest[32];
    if (!win_update_sha256(exe, len, digest)) return false;
    static const char hex_digits[] = "0123456789abcdef";
    char hex[65];
    for (int i = 0; i < 32; i++) {
        hex[i * 2] = hex_digits[digest[i] >> 4];
        hex[i * 2 + 1] = hex_digits[digest[i] & 0x0F];
    }
    hex[64] = 0;

    char json[512];
    int n = snprintf(json, sizeof json,
                     "{\"schema\":1,\"product\":\"bred4\","
                     "\"version\":\"0.3.4\",\"arch\":\"x64\","
                     "\"asset\":\"bred4-0.3.4-windows-x64.exe\","
                     "\"size\":%llu,\"sha256\":\"%s\"}",
                     (unsigned long long)declared_size, hex);
    if (n <= 0 || (size_t)n >= sizeof json) return false;
    return brd_update_manifest_parse(json, (size_t)n, out)
        == BRD_UPDATE_MANIFEST_OK;
}

UTEST(Elevate, PayloadBindingMatchesSignedPayload)
{
    static const uint8_t payload[] = "payload bytes for the signed update";
    BrdUpdateManifest m;
    ASSERT_TRUE(manifest_for(payload, sizeof payload - 1, sizeof payload - 1,
                             &m));
    ASSERT_TRUE(win_elevate_payload_matches(&m, payload, sizeof payload - 1));
}

UTEST(Elevate, PayloadBindingRejectsOtherBytes)
{
    static const uint8_t payload[] = "payload bytes for the signed update";
    uint8_t other[sizeof payload - 1];
    memcpy(other, payload, sizeof other);
    BrdUpdateManifest m;
    ASSERT_TRUE(manifest_for(payload, sizeof payload - 1, sizeof payload - 1,
                             &m));
    ASSERT_TRUE(win_elevate_payload_matches(&m, other, sizeof other));

    other[0] ^= 0x40;
    ASSERT_FALSE(win_elevate_payload_matches(&m, other, sizeof other));
}

UTEST(Elevate, PayloadBindingRejectsSizeMismatch)
{
    static const uint8_t payload[] = "payload bytes for the signed update";
    BrdUpdateManifest m;
    ASSERT_TRUE(manifest_for(payload, sizeof payload - 1, sizeof payload, &m));
    ASSERT_FALSE(win_elevate_payload_matches(&m, payload, sizeof payload - 1));
    ASSERT_FALSE(win_elevate_payload_matches(NULL, payload,
                                             sizeof payload - 1));
}

static bool pipe_pair(HANDLE *server, HANDLE *client)
{
    WCHAR name[128];
    static unsigned seq;
    swprintf(name, ARRAYSIZE(name), L"\\\\.\\pipe\\bred4-elev-test-%lu-%u",
             (unsigned long)GetCurrentProcessId(), ++seq);
    *server = CreateNamedPipeW(name,
                               PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                               PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                               1, 4096, 4096, 0, NULL);
    if (*server == INVALID_HANDLE_VALUE) return false;
    *client = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                          OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (*client == INVALID_HANDLE_VALUE) {
        CloseHandle(*server);
        return false;
    }
    if (!ConnectNamedPipe(*server, NULL)
        && GetLastError() != ERROR_PIPE_CONNECTED) {
        CloseHandle(*client);
        CloseHandle(*server);
        return false;
    }
    return true;
}

static void CALLBACK cancel_later_cb(PVOID ctx, BOOLEAN fired)
{
    (void)fired;
    SetEvent((HANDLE)ctx);
}

UTEST(Elevate, PipeReadCancelAborts)
{
    HANDLE srv = NULL, cli = NULL;
    ASSERT_TRUE(pipe_pair(&srv, &cli));
    HANDLE cancel = CreateEventW(NULL, TRUE, FALSE, NULL);
    ASSERT_TRUE(cancel != NULL);
    HANDLE tq = NULL;
    ASSERT_TRUE(CreateTimerQueueTimer(&tq, NULL, cancel_later_cb, cancel, 50,
                                      0, WT_EXECUTEONLYONCE));

    uint8_t b = 0;
    DWORD rc = win_elevate_debug_pipe_read(srv, cancel, 5000, &b, 1);
    ASSERT_TRUE(DeleteTimerQueueTimer(NULL, tq, INVALID_HANDLE_VALUE));
    ASSERT_EQ((DWORD)ERROR_CANCELLED, rc);

    CloseHandle(cancel);
    CloseHandle(cli);
    CloseHandle(srv);
}

UTEST(Elevate, PipeReadCancelBeforeStart)
{
    HANDLE srv = NULL, cli = NULL;
    ASSERT_TRUE(pipe_pair(&srv, &cli));
    HANDLE cancel = CreateEventW(NULL, TRUE, FALSE, NULL);
    ASSERT_TRUE(cancel != NULL);
    ASSERT_TRUE(SetEvent(cancel));

    uint8_t b = 0;
    DWORD rc = win_elevate_debug_pipe_read(srv, cancel, 5000, &b, 1);
    ASSERT_EQ((DWORD)ERROR_CANCELLED, rc);

    CloseHandle(cancel);
    CloseHandle(cli);
    CloseHandle(srv);
}

UTEST(Elevate, PipeReadTimesOut)
{
    HANDLE srv = NULL, cli = NULL;
    ASSERT_TRUE(pipe_pair(&srv, &cli));
    uint8_t b = 0;
    DWORD rc = win_elevate_debug_pipe_read(srv, NULL, 30, &b, 1);
    ASSERT_EQ((DWORD)ERROR_TIMEOUT, rc);
    CloseHandle(cli);
    CloseHandle(srv);
}

UTEST(Elevate, WaitTemplateHasCancelButton)
{
    uint8_t tpl[512];
    size_t len = 0;
    ASSERT_TRUE(win_elevate_debug_wait_template(
        tpl, sizeof tpl, L"Waiting for administrator confirmation...", &len));
    ASSERT_TRUE(len > 32 && len <= sizeof tpl);
    ASSERT_EQ(2, (int)(tpl[8] | (tpl[9] << 8)));   /* DLGTEMPLATE.cdit */

    static const uint8_t cancel_w[] = { 'C', 0, 'a', 0, 'n', 0, 'c', 0,
                                        'e', 0, 'l', 0, 0, 0 };
    bool found = false;
    for (size_t i = 0; i + sizeof cancel_w <= len; i++) {
        if (memcmp(tpl + i, cancel_w, sizeof cancel_w) == 0) {
            found = true;
            break;
        }
    }
    ASSERT_TRUE(found);
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
#ifdef _DEBUG
    quiet_crt();
#endif
    win_log_init();
    setvbuf(stdout, NULL, _IONBF, 0);
    int rc = utest_main(argc, argv);
    win_log_shutdown();
    return rc;
}
