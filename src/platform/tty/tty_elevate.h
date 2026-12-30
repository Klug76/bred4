#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

#include "platform/tty/tty_file_io.h"

/*
 * tty_elevate.h — the elevated-save protocol and process layer of the TTY
 * target (Linux-first; a stub on other POSIX systems). The parent asks the
 * user, suspends the TUI, spawns `sudo -- br4 --elevated-save <socket>`,
 * serves the framed payload over a private Unix socket and verifies the
 * child's result; the child confirms in /dev/tty and performs the
 * verified temp+rename write through tty_file_io.
 */

#define TTY_ELEV_REQ_MAGIC   0x34444542u  /* "BED4" */
#define TTY_ELEV_RESP_MAGIC  0x34534552u  /* "RES4" */
#define TTY_ELEV_VERSION     1u
#define TTY_ELEV_MAX_PAYLOAD (600ull * 1024ull * 1024ull)
#define TTY_ELEV_MAX_PATH    4096u
#define TTY_ELEV_SUN_PATH_MAX 107u

#define TTY_ELEV_STATUS_OK            0u
#define TTY_ELEV_STATUS_CHANGED       1u
#define TTY_ELEV_STATUS_WRITE_FAILED  2u
#define TTY_ELEV_STATUS_CANCELLED     3u
#define TTY_ELEV_STATUS_BAD_REQUEST   4u
#define TTY_ELEV_STATUS_NOT_ROOT      5u
#define TTY_ELEV_STATUS_VERIFY_FAILED 6u
#define TTY_ELEV_STATUS_NOT_DURABLE   7u

#define TTY_ELEV_EXIT_OK            0
#define TTY_ELEV_EXIT_CHANGED       10
#define TTY_ELEV_EXIT_WRITE_FAILED  11
#define TTY_ELEV_EXIT_CANCELLED     12
#define TTY_ELEV_EXIT_BAD_REQUEST   13
#define TTY_ELEV_EXIT_NOT_ROOT      14
#define TTY_ELEV_EXIT_VERIFY_FAILED 15

#if defined(__GNUC__)
#define TTY_ELEV_PACKED __attribute__((packed))
#else
#define TTY_ELEV_PACKED
#endif

typedef struct TTY_ELEV_PACKED {
    uint32_t magic;
    uint32_t version;
    uint32_t flags;
    uint32_t path_len;
    uint32_t requested_len;
    uint8_t  nonce[16];
    uint64_t payload_len;
    uint8_t  payload_sha[32];
    uint64_t dev;
    uint64_t ino;
    uint64_t size;
    int64_t  mtime_sec;
    int64_t  ctime_sec;
    uint32_t mtime_nsec;
    uint32_t ctime_nsec;
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
    uint32_t nlink;
} TtyElevReqHdr;

typedef struct TTY_ELEV_PACKED {
    uint32_t magic;
    uint32_t version;
    uint32_t status;
    uint32_t err_no;
    uint8_t  nonce[16];
    uint64_t payload_size;
    uint8_t  payload_sha[32];
    uint64_t final_size;
    uint8_t  final_sha[32];
    uint64_t dev;
    uint64_t ino;
    int64_t  mtime_sec;
    int64_t  ctime_sec;
    uint32_t mtime_nsec;
    uint32_t ctime_nsec;
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
    uint32_t nlink;
} TtyElevRespHdr;

typedef enum {
    TTY_ELEV_PRE_OK = 0,
    TTY_ELEV_PRE_NOT_ELIGIBLE,
    TTY_ELEV_PRE_HARDLINK,
    TTY_ELEV_PRE_SPECIAL,
    TTY_ELEV_PRE_READONLY_MODE,
    TTY_ELEV_PRE_READONLY_FS,
    TTY_ELEV_PRE_IMMUTABLE,
    TTY_ELEV_PRE_NOT_REGULAR,
    TTY_ELEV_PRE_UNTRUSTED_DIR,
    TTY_ELEV_PRE_NO_SUDO,
    TTY_ELEV_PRE_SELF_DELETED,
    TTY_ELEV_PRE_SELF_UNTRUSTED,
    TTY_ELEV_PRE_NO_TTY,
    TTY_ELEV_PRE_ERROR
} TtyElevPre;

typedef enum {
    TTY_ELEV_RES_OK = 0,
    TTY_ELEV_RES_UNVERIFIED,
    TTY_ELEV_RES_UNVERIFIED_NO_STAT,
    TTY_ELEV_RES_NOT_DURABLE,
    TTY_ELEV_RES_CHANGED,
    TTY_ELEV_RES_CANCELLED,
    TTY_ELEV_RES_SUDO_FAILED,
    TTY_ELEV_RES_UNKNOWN,
    TTY_ELEV_RES_CONFLICT,
    TTY_ELEV_RES_FAILED,
    TTY_ELEV_RES_REFUSED
} TtyElevResult;

typedef struct {
    TtyElevResult result;
    TtyElevPre    pre;
    uint32_t      err_no;
    TtyFileIdent  final_ident;
    int           child_exit;
} TtyElevOutcome;

/* Test seam: a backend replaces the real preflight and run paths in the
 * session state-machine tests. NULL restores the built-in implementation. */
typedef struct {
    TtyElevPre (*preflight)(void *ud, const char *path, char *canon,
                            size_t canon_cap);
    void (*run)(void *ud, const char *canonical, const char *requested,
                const uint8_t *bytes, size_t len, TtyElevOutcome *out);
    void *ud;
} TtyElevBackend;

void tty_elevate_set_backend(const TtyElevBackend *backend);

/* Guard decision before the TUI question. On OK out_canon receives the
 * resolved canonical path. */
TtyElevPre tty_elevate_preflight(const char *path, char *out_canon,
                                 size_t canon_cap);

/* Run the elevated save for a canonical path (fresh baseline is taken
 * inside). requested is the user-visible spelling for the child prompt. */
void tty_elevate_run(const char *canonical, const char *requested,
                     const uint8_t *bytes, size_t len, TtyElevOutcome *out);

const char *tty_elevate_pre_message(TtyElevPre pre);

/* The `br4 --elevated-save <socket>` entry point. */
int tty_elevate_child_main(const char *socket_path);

/* True when the connected Unix socket's peer runs with expected_uid
 * (SO_PEERCRED on Linux; false on other platforms). */
bool tty_elevate_peer_matches(int fd, uint32_t expected_uid);

/* Test seam: bounded reap with TERM/KILL escalation (Linux; false stub). */
bool tty_elevate_debug_reap(pid_t pid, int wait_ms, int *out_status);

/* Protocol wire codecs (little-endian, explicit field packing). */
void tty_elevate_req_hdr_encode(const TtyElevReqHdr *h, uint8_t *out);
bool tty_elevate_req_hdr_decode(const uint8_t *in, TtyElevReqHdr *h);
void tty_elevate_resp_hdr_encode(const TtyElevRespHdr *h, uint8_t *out);
bool tty_elevate_resp_hdr_decode(const uint8_t *in, TtyElevRespHdr *h);

bool tty_elevate_req_encode(const TtyElevReqHdr *h, const char *path,
                            const char *requested, const uint8_t *payload,
                            uint8_t **out, size_t *out_len,
                            uint32_t *out_errno);
bool tty_elevate_req_decode(const uint8_t *buf, size_t len, TtyElevReqHdr *h,
                            char **path, char **requested, uint8_t **payload,
                            size_t *payload_len, uint32_t *out_errno);
