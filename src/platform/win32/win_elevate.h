#pragma once
#include <windows.h>
#include <stdint.h>
#include <stdbool.h>
#include "win_file_io.h"

#define WIN_ELEVATE_PROTOCOL_VERSION_SAVE 3u
#define WIN_ELEVATE_PROTOCOL_VERSION_UPDATE 4u
#define WIN_ELEVATE_MAX_PAYLOAD (600ull * 1024ull * 1024ull)
#define WIN_ELEVATE_REQ_FIXED 140u
#define WIN_ELEVATE_REQ_UPDATE_FIXED (WIN_ELEVATE_REQ_FIXED + 4u)
#define WIN_ELEVATE_RES_FIXED 144u

typedef enum {
    WIN_ELEVATE_KIND_SAVE = 0,
    WIN_ELEVATE_KIND_UPDATE = 1,
} WinElevateKind;
#define WIN_ELEVATE_REQ_FLAG_TARGET_EXISTED 1u
#define WIN_ELEVATE_REQ_FLAG_PARENT_RECT 2u
#define WIN_ELEVATE_CONFIRM_TIMEOUT_MS (10u * 60u * 1000u)
#define WIN_ELEVATE_RESULT_TIMEOUT_MS (15u * 60u * 1000u)

typedef enum {
    WIN_ELEVATE_PROTO_OK = 0,
    WIN_ELEVATE_PROTO_CHANGED = 1,
    WIN_ELEVATE_PROTO_WRITE_FAILED = 2,
    WIN_ELEVATE_PROTO_CANCELLED = 3,
    WIN_ELEVATE_PROTO_BAD_REQUEST = 4,
    WIN_ELEVATE_PROTO_NOT_ELEVATED = 5,
    WIN_ELEVATE_PROTO_VERIFY_FAILED = 6,
    WIN_ELEVATE_PROTO_NOT_NEWER = 7,
} WinElevateProtoStatus;

typedef enum {
    WIN_ELEVATE_OK = 0,
    WIN_ELEVATE_CANCELLED_UAC,
    WIN_ELEVATE_CANCELLED_CHILD,
    WIN_ELEVATE_CHANGED,
    WIN_ELEVATE_WRITE_FAILED,
    WIN_ELEVATE_BAD_REQUEST,
    WIN_ELEVATE_NOT_ELEVATED,
    WIN_ELEVATE_VERIFY_FAILED,
    WIN_ELEVATE_INSTALLED_UNVERIFIED,
    WIN_ELEVATE_NOT_NEWER,
    WIN_ELEVATE_PROTOCOL_ERROR,
    WIN_ELEVATE_LAUNCH_FAILED,
} WinElevateStatus;

typedef enum {
    WIN_ELEVATE_GUARD_OK = 0,
    WIN_ELEVATE_GUARD_ELEVATED,
    WIN_ELEVATE_GUARD_TOKEN_ERROR,
    WIN_ELEVATE_GUARD_BAD_PATH,
    WIN_ELEVATE_GUARD_REMOTE,
    WIN_ELEVATE_GUARD_DIRECTORY,
    WIN_ELEVATE_GUARD_READONLY,
    WIN_ELEVATE_GUARD_UNREADABLE,
    WIN_ELEVATE_GUARD_IDENTITY_ERROR,
} WinElevateGuard;

typedef struct {
    uint32_t flags;
    uint32_t target_chars;
    uint8_t  nonce[16];
    uint32_t parent_pid;
    uint64_t parent_creation_time;
    uint64_t baseline_size;
    uint64_t baseline_mtime;
    uint32_t baseline_volume;
    uint64_t baseline_index;
    int32_t  parent_left;
    int32_t  parent_top;
    int32_t  parent_right;
    int32_t  parent_bottom;
    uint64_t wait_hwnd;
    uint64_t payload_size;
    uint8_t  payload_sha256[32];
} WinElevateRequestHeader;

typedef struct {
    uint32_t status;
    uint32_t winerr;
    uint32_t flags;
    uint8_t  nonce[16];
    uint64_t payload_size;
    uint8_t  payload_sha256[32];
    uint64_t final_size;
    uint8_t  final_sha256[32];
    uint32_t final_volume;
    uint64_t final_index;
    uint64_t final_mtime;
    uint32_t final_attrs;
} WinElevateResponseHeader;

typedef struct {
    WCHAR          path[MAX_PATH];
    WinFileIdentity baseline;
    bool           target_existed;
} WinElevateGuardInfo;

typedef struct {
    WinElevateStatus status;
    DWORD            winerr;
    int              tier;
    WinFileIdentity  final_identity;
} WinElevateResult;

uint32_t win_elevate_proto_exit_code(WinElevateProtoStatus status);
bool win_elevate_proto_from_exit_code(DWORD code, WinElevateProtoStatus *out);

bool win_elevate_encode_request_header(const WinElevateRequestHeader *req,
                                       uint8_t out[WIN_ELEVATE_REQ_FIXED]);
bool win_elevate_decode_request_header(
    const uint8_t in[WIN_ELEVATE_REQ_FIXED], WinElevateRequestHeader *out);
bool win_elevate_encode_response_header(
    const WinElevateResponseHeader *res, uint32_t version,
    uint8_t out[WIN_ELEVATE_RES_FIXED]);
bool win_elevate_decode_response_header(
    const uint8_t in[WIN_ELEVATE_RES_FIXED], uint32_t version,
    WinElevateResponseHeader *out);

/* v4 update request: the v3 layout plus a kind word. The child replies with
 * the request version, so v3 save stays byte-compatible in both directions. */
bool win_elevate_encode_update_request(
    const WinElevateRequestHeader *req, uint32_t kind,
    uint8_t out[WIN_ELEVATE_REQ_UPDATE_FIXED]);
bool win_elevate_decode_update_request(
    const uint8_t in[WIN_ELEVATE_REQ_UPDATE_FIXED], uint32_t *kind,
    WinElevateRequestHeader *out);

bool win_elevate_sha256(const uint8_t *data, size_t len, uint8_t out[32]);

/* Test seams: parent-side pipe read with an optional cancel event, and the
 * hand-built wait dialog template. */
DWORD win_elevate_debug_pipe_read(HANDLE pipe, HANDLE cancel, DWORD timeout_ms,
                                  uint8_t *out, size_t len);
bool win_elevate_debug_wait_template(uint8_t *buf, size_t cap,
                                     const WCHAR *text, size_t *out_len);

/* True when the payload bytes are exactly the ones the signed manifest
 * describes (size and sha256). The elevated update child uses it before it
 * offers to replace its own image. */
bool win_elevate_payload_matches(const BrdUpdateManifest *m,
                                 const uint8_t *exe, size_t exe_len);

bool win_elevate_validate_target_path(const WCHAR *path,
                                      WCHAR norm[MAX_PATH]);
bool win_elevate_display_path(const WCHAR *path, WCHAR *out, size_t cap);

WinElevateGuard win_elevate_guard(const WCHAR *path, WinElevateGuardInfo *out,
                                  DWORD *out_err);
typedef void (*WinElevateThemeHook)(HWND wnd);
void win_elevate_set_theme_hook(WinElevateThemeHook hook);

bool win_elevate_run_modal(HWND owner, const WCHAR *path,
                           const uint8_t *bytes, size_t len,
                           const WinFileIdentity *baseline,
                           bool target_existed, WinElevateResult *out);

/* Elevated self-update: `blob` is `u32 manifest_len | manifest | sig | exe`.
 * The child verifies the manifest signature and the exe, replaces its own
 * image and reports; the parent then checks the on-disk hash. */
bool win_elevate_run_update_modal(HWND owner, const uint8_t *blob, size_t len,
                                  const uint8_t expected_sha256[32],
                                  WinElevateResult *out);
int win_elevate_child_main(const WCHAR *pipe_name);

void win_elevate_seen_reset(void);
void win_elevate_seen_set(const WCHAR *path, const WinFileIdentity *id);
bool win_elevate_seen_matches(const WCHAR *path,
                              const WinFileIdentity *baseline,
                              bool target_existed);
