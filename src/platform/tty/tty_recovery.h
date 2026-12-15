#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "core/brd_doc.h"
#include "core/brd_view_persist.h"
#include "platform/tty/tty_decode.h"
#include "platform/tty/tty_file_io.h"

/*
 * tty_recovery.h — the TTY recovery store: a TCR4 container wraps the
 * core document snapshot (BDR4 v2) with the session metadata (path,
 * encoding/BOM/EOL policy, language, pane view, disk baseline). Every
 * container is claimed by <container>.lock, a flock held for the whole
 * life of the owning process; a scanner skips live ones with LOCK_NB.
 * The store owns no BrdTtyApp state — scheduling and the restore UI live
 * in the app layer of the same module.
 */

#define TTY_REC_MAGIC        0x34524354u   /* 'TCR4' */
#define TTY_REC_VERSION      1u
#define TTY_REC_HEADER_MAX   8192u
#define TTY_REC_MAX_LIST     256

/* The largest payload a reader accepts: a document up to BRD_MAX_FILE_SIZE
 * plus the snapshot's per-line index. The 16/64 MiB thresholds only limit
 * *when* a periodic/suspend snapshot is taken, never what can be read. */
#define TTY_REC_MAX_CONTAINER (2ull * (uint64_t)BRD_MAX_FILE_SIZE + 64ull * 1024ull)

#define TTY_REC_FLAG_PATH_ABS     0x1u
#define TTY_REC_FLAG_BOM          0x2u
#define TTY_REC_FLAG_LANG_MANUAL  0x4u
#define TTY_REC_FLAG_BASELINE     0x8u

typedef struct {
    uint64_t timestamp;      /* unix seconds of the snapshot */
    uint64_t session_start;  /* unix seconds when the owner started */
    uint32_t pid;
    uint32_t flags;
    uint32_t encoding;
    uint32_t lang;
    uint8_t  eol_policy;
    BrdViewPersist view;
    TtyFileStat baseline;
    char     path[4096];     /* absolute UTF-8, or empty for untitled */
    bool     has_path;
    bool     bom;
    bool     lang_manual;
    uint64_t snapshot_len;
} TtyRecoveryHeader;

typedef enum {
    TTY_REC_OK = 0,
    TTY_REC_INVALID,       /* magic/CRC/shape — quarantine as .bad */
    TTY_REC_UNSUPPORTED,   /* TCR4 with another version — .unsupported */
    TTY_REC_IO,            /* open/read failed — keep and retry */
    TTY_REC_NO_POOL,       /* line index over the pool budget — keep */
    TTY_REC_OOM            /* allocation failed — keep */
} TtyRecStatus;

/* One recovery container owned by this process for its whole life. */
typedef struct {
    char        dir[1024];
    char        path[1200];
    char        lock_path[1210];
    TtyFileLock lock;
    bool        have_lock;
    uint64_t    session_start;
} TtyRecoveryClaim;

/* Ensures the store directory and claims a fresh container name; the lock
 * is held until tty_recovery_release. False = recovery is unavailable for
 * this session (no HOME/XDG, mkdir or lock failure). */
bool tty_recovery_claim(TtyRecoveryClaim *c, uint64_t now_unix);
void tty_recovery_release(TtyRecoveryClaim *c);

/* Snapshot `doc` into the claimed container (header fields come from `h`,
 * the timestamp from the caller). Writes atomically; false + *out_errno on
 * failure (the previous container stays intact). out_len (may be NULL)
 * receives the snapshot payload length. */
bool tty_recovery_write(const TtyRecoveryClaim *c, BrdDoc *doc,
                        const TtyRecoveryHeader *h, uint64_t timestamp,
                        uint32_t *out_errno, size_t *out_len);

/* Header-only validation; does not touch the payload. */
TtyRecStatus tty_recovery_peek(const char *container, TtyRecoveryHeader *h);

/* Full load: the returned document and its file belong to the caller. */
TtyRecStatus tty_recovery_load(const char *container, FloPool *pool,
                               TtyRecoveryHeader *h, BrdDoc **out_doc);

bool tty_recovery_delete(const char *container);

/* Renames the container to <container>.<tag> (or .<tag>.<n> when taken);
 * never deletes, so unreadable data stays on disk. */
bool tty_recovery_retire(const char *container, const char *tag);

/* Valid, unlocked containers of version 1, newest first by
 * (timestamp, session_start, name). A malloc'd array of at most
 * TTY_REC_MAX_LIST entries; *out_seen gets the total number found. */
typedef struct {
    TtyRecoveryHeader hdr;
    char container[1200];
} TtyRecoveryItem;

TtyRecoveryItem *tty_recovery_scan(int *out_count, int *out_seen);
void tty_recovery_scan_free(TtyRecoveryItem *items);

/* Startup housekeeping: .done swept, .tmp older than 24 h and .bad older
 * than 30 days removed, orphan .lock files dropped, broken containers
 * quarantined (.bad/.unsupported). Valid containers are never removed. */
void tty_recovery_cleanup(uint64_t now_unix);

/* Temporary LOCK_NB claim on a foreign container before restore/delete.
 * False = a live process holds it. Always release with
 * tty_file_lock_release. */
bool tty_recovery_claim_source(const char *container, TtyFileLock *lock);

/* ── app layer (tty_recovery.c) ─────────────────────────────────────── */

struct BrdTtyApp;

typedef enum {
    TTY_REC_FLUSH_PERIODIC = 0,  /* debounce/hard deadline, 16 MiB cap */
    TTY_REC_FLUSH_SUSPEND,       /* SIGTSTP, 64 MiB cap, no blocking   */
    TTY_REC_FLUSH_SIGNAL,        /* INT/TERM/HUP, unlimited            */
    TTY_REC_FLUSH_EOF,           /* stdin closed, unlimited            */
    TTY_REC_FLUSH_RESTORE        /* adopt a restored buffer, unlimited */
} TtyRecFlushReason;

/* ensure dir → cleanup → claim; false leaves recovery off for the session */
bool tty_recovery_begin(struct BrdTtyApp *a);
void tty_recovery_end(struct BrdTtyApp *a);

/* An edit happened: arm the 3 s debounce and the 15 s continuous cap. */
void tty_recovery_note_edit(struct BrdTtyApp *a);

/* One loop tick: write a due periodic snapshot, drop a clean container. */
void tty_recovery_tick(struct BrdTtyApp *a);

/* Write now under the reason's size policy. False = not written (policy
 * or error); the caller decides whether that blocks anything. */
bool tty_recovery_flush(struct BrdTtyApp *a, TtyRecFlushReason reason);

/* Delete the session's own container (save/discard/reload/new). */
void tty_recovery_drop(struct BrdTtyApp *a);

/* Tests: shrink the periodic/suspend write thresholds in bytes. */
void tty_recovery_debug_set_limits(size_t periodic, size_t suspend);
/* Tests: a fixed container timestamp (0 = the wall clock). */
void tty_recovery_debug_set_timestamp(uint64_t timestamp);

/* SIGTSTP flush outcome, shown once the terminal is back. */
void tty_recovery_after_resume(struct BrdTtyApp *a);

/* Signal-flush failure to stderr, called after the alt-screen is left. */
void tty_recovery_print_signal_error(struct BrdTtyApp *a);

/* ── restore and its two overlays ───────────────────────────────────── */

typedef enum {
    TTY_REC_START_NONE = 0,   /* no prompt: load the disk path / empty doc */
    TTY_REC_START_PROMPT,     /* one matching or single container */
    TTY_REC_START_LIST        /* several containers, newest first */
} TtyRecStartup;

/* Before the alt-screen: scan, match the requested path (canonicalized)
 * and record what the startup overlay must show. No UI, no disk open. */
TtyRecStartup tty_recovery_startup_prepare(struct BrdTtyApp *a,
                                           const char *requested);
/* After enter_screen: switch to the recorded prompt/list mode. */
void tty_recovery_startup_begin(struct BrdTtyApp *a);

/* In-app Open/Open Recent: offer a matching container before reading the
 * disk. Without a container it opens the file exactly as before. */
void tty_recovery_open_request(struct BrdTtyApp *a, const char *path,
                               int encoding);

/* The 3-button prompt (TTY_MODE_REC_PROMPT). */
void tty_recovery_prompt_key(struct BrdTtyApp *a, const BrdTtyEvent *ev);
void tty_recovery_prompt_click(struct BrdTtyApp *a, int32_t row,
                               int32_t col);
void tty_recovery_prompt_render(struct BrdTtyApp *a);

/* The container list (TTY_MODE_REC_LIST). begin frees any previous list. */
void tty_recovery_list_begin(struct BrdTtyApp *a, bool from_startup);void tty_recovery_list_key(struct BrdTtyApp *a, const BrdTtyEvent *ev);
void tty_recovery_list_click(struct BrdTtyApp *a, int32_t row, int32_t col);
void tty_recovery_list_render(struct BrdTtyApp *a);
void tty_recovery_list_free(struct BrdTtyApp *a);

/* `d` in the list: arm/apply TTY_CONFIRM_RECOVERY_DELETE. */
void tty_recovery_list_delete_begin(struct BrdTtyApp *a);
void tty_recovery_list_delete_apply(struct BrdTtyApp *a);

/* Refresh rec_avail for the File → Recovery... enable state (menu open). */
void tty_recovery_menu_probe(struct BrdTtyApp *a);

