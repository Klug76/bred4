#pragma once
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include "win_file_io.h"
#include "core/brd_doc.h"
#include "core/brd_view_persist.h"

/*
 * win_recovery.h — session-end recovery container.
 *
 * A recovery file is the core snapshot (brd_snapshot.h) wrapped in win
 * metadata: the original path, save encoding/BOM/EOL policy, the base
 * disk stat, the pane view scalars and WINDOWPLACEMENT. Files live in
 * %LOCALAPPDATA%\Bred4\Recovery (override: BRED4_RECOVERY_DIR) and are
 * written atomically (.tmp + MoveFileExW). A file is claimed by renaming
 * it to "<name>.<pid>.claim" before loading; unclaim renames it back.
 *
 * A live process holds a named mutex ("Global\Bred4Recovery-<hash>") for
 * the container it owns: the scan and cleanup skip containers whose
 * mutex still exists, so a second instance cannot claim a live snapshot.
 * Process death closes the handle and drops the protection.
 *
 * Policy lives in win_main; process spawning and the child environment
 * protocol live in win_recovery_spawn.h. This module stores, finds,
 * loads and releases recovery containers and owns the liveness mutex.
 */

#define BRED4_RECOVERY_DIR_ENV     L"BRED4_RECOVERY_DIR"

typedef struct {
    WCHAR          path[MAX_PATH];   /* canonical; empty = NoName */
    BrdEncoding    save_encoding;
    bool           save_bom;
    BrdEol         eol_policy;
    char           lang[16];         /* per-file syntax or "" = auto */
    WinFileStat    disk;             /* base stat captured with the buffer */
    BrdViewPersist view;             /* caret, anchor and scroll */
    WINDOWPLACEMENT placement;
    uint64_t       time_ft;          /* container timestamp (FILETIME) */
} RecoveryInfo;

/* Writes (or atomically replaces) the recovery file. When *inout_file is
 * empty a new name is generated and stored there; otherwise that tracked
 * file is replaced. Acquires the liveness mutex and refuses the write when
 * another process owns the name. */
bool win_recovery_write(BrdDoc *doc, const RecoveryInfo *info,
                        WCHAR inout_file[MAX_PATH]);

/* Session-end variant: writes even when the mutex cannot be acquired.
 * Shutdown must not be blocked by a liveness conflict. */
bool win_recovery_write_forced(BrdDoc *doc, const RecoveryInfo *info,
                               WCHAR inout_file[MAX_PATH]);

/* Releases the process-wide liveness mutex. The OS does this on exit;
 * tests use it to simulate a dead owner. */
void win_recovery_lock_release(void);

/* Claims the newest valid recovery, or the newest one whose path matches
 * only_path (NULL/empty = any). Paths are compared as stored canonical
 * strings; only the requested path may be canonicalized as a fallback. */
bool win_recovery_claim_next(const WCHAR *only_path,
                             WCHAR out_claim[MAX_PATH]);

/* Header only; does not claim or modify the file. */
bool win_recovery_peek(const WCHAR *file, RecoveryInfo *info);

/* Renames a claim back to its .brd name and returns that path. */
bool win_recovery_unclaim(const WCHAR *claim, WCHAR out_file[MAX_PATH]);

/* True for a claim this application could have created:
 * "<name>.brd.<pid>.claim" directly inside the recovery directory. */
bool win_recovery_claim_path_valid(const WCHAR *path);

/* Loads a claimed recovery into a document + its backing BrdFile. */
BrdDoc *win_recovery_load(const WCHAR *file, FloPool *pool,
                          RecoveryInfo *info, BrdFile **out_file);

typedef enum {
    WIN_RECOVERY_LOAD_OK = 0,
    WIN_RECOVERY_LOAD_INVALID,   /* container or snapshot rejected */
    WIN_RECOVERY_LOAD_NO_POOL,   /* valid snapshot, line index over budget */
    WIN_RECOVERY_LOAD_NO_MEMORY, /* allocation failed */
    WIN_RECOVERY_LOAD_IO,        /* open/read failed; retry later */
} WinRecoveryLoadStatus;

/* True for failures that must keep the snapshot in the recovery
 * namespace instead of quarantining it as .bad. */
bool win_recovery_status_retryable(WinRecoveryLoadStatus status);

/* Same as win_recovery_load, with the failure reason for the caller's
 * keep-or-drop policy. */
BrdDoc *win_recovery_load_ex(const WCHAR *file, FloPool *pool,
                             RecoveryInfo *info, BrdFile **out_file,
                             WinRecoveryLoadStatus *out_status);

/* Startup restore loop: claim, install, report failures. Stops after a
 * successful install or a NO_POOL refusal (the snapshot stays for a
 * later launch); other failures are reported and the next claim is
 * tried. Returns 1 when a snapshot was installed. */
typedef bool (*WinRecoveryClaimFn)(void *ud, WCHAR out_claim[MAX_PATH]);
typedef bool (*WinRecoveryInstallFn)(void *ud, const WCHAR *claim,
                                     WinRecoveryLoadStatus *out_status);
typedef void (*WinRecoveryFailFn)(void *ud, const WCHAR *claim,
                                  WinRecoveryLoadStatus status);

typedef struct {
    WinRecoveryClaimFn   claim;
    WinRecoveryInstallFn install;
    WinRecoveryFailFn    fail;
    void                *ud;
} WinRecoveryRestoreOps;

int win_recovery_restore_loop(const WinRecoveryRestoreOps *ops);

/* Delete a snapshot; true when the file is gone (an already missing file
 * counts as success). A failure to delete is logged. */
bool win_recovery_delete(const WCHAR *file);

/* Moves a file out of the recovery namespace by renaming it to
 * <file>.<tag> (or <file>.<tag>.<n> when that name is taken). Never
 * deletes: an unreadable or unrestorable snapshot stays on disk. */
bool win_recovery_quarantine(const WCHAR *file, const WCHAR *tag,
                             WCHAR out_quarantined[MAX_PATH]);

/* Drops stale .tmp files, quarantines invalid .brd files as .bad, keeps
 * snapshots written by another format version, and reclaims .claim files
 * once their owner process is gone (after a short handoff grace). Valid
 * recovery files are never removed by age. */
void win_recovery_cleanup(void);
