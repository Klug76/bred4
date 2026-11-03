#pragma once
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include "win_file_io.h"
#include "core/brd_doc.h"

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
 * Policy lives in win_main: this module only stores, finds and restores.
 */

#define BRED4_RECOVERY_ENV         L"BRED4_RECOVER_FILE"
#define BRED4_RECOVERY_DIR_ENV     L"BRED4_RECOVERY_DIR"
#define BRED4_RECOVERY_PARENT_ENV  L"BRED4_RECOVER_PARENT"

typedef struct {
    WCHAR          path[MAX_PATH];   /* canonical; empty = NoName */
    BrdEncoding    save_encoding;
    bool           save_bom;
    BrdEol         eol_policy;
    WinFileStat    disk;             /* base stat captured with the buffer */
    int32_t        caret_row;
    int32_t        caret_col;
    int32_t        caret_cell;
    uint8_t        caret_affinity;
    int32_t        h_scroll;
    int32_t        v_scroll;
    WINDOWPLACEMENT placement;
} RecoveryInfo;

/* Writes (or atomically replaces) the recovery file. When *inout_file is
 * empty a new name is generated and stored there; otherwise that tracked
 * file is replaced. */
bool win_recovery_write(BrdDoc *doc, const RecoveryInfo *info,
                        WCHAR inout_file[MAX_PATH]);

/* Claims the newest valid recovery, or the newest one whose path matches
 * only_path (NULL/empty = any). Paths are compared as stored canonical
 * strings; only the requested path may be canonicalized as a fallback. */
bool win_recovery_claim_next(const WCHAR *only_path,
                             WCHAR out_claim[MAX_PATH]);

/* Header only; does not claim or modify the file. */
bool win_recovery_peek(const WCHAR *file, RecoveryInfo *info);

/* Renames a claim back to its .brd name and returns that path. */
bool win_recovery_unclaim(const WCHAR *claim, WCHAR out_file[MAX_PATH]);

/* Reads and clears BRED4_RECOVER_FILE. */
bool win_recovery_child_file(WCHAR out[MAX_PATH]);

/* Reads and clears BRED4_RECOVER_PARENT; 0 when absent. */
DWORD win_recovery_child_parent(void);

/* Loads a claimed recovery into a document + its backing BrdFile. */
BrdDoc *win_recovery_load(const WCHAR *file, FloPool *pool,
                          RecoveryInfo *info, BrdFile **out_file);

typedef enum {
    WIN_RECOVERY_LOAD_OK = 0,
    WIN_RECOVERY_LOAD_INVALID,   /* container or snapshot rejected */
    WIN_RECOVERY_LOAD_NO_POOL,   /* valid snapshot, line index over budget */
} WinRecoveryLoadStatus;

/* Same as win_recovery_load, with the failure reason for the caller's
 * keep-or-drop policy. */
BrdDoc *win_recovery_load_ex(const WCHAR *file, FloPool *pool,
                             RecoveryInfo *info, BrdFile **out_file,
                             WinRecoveryLoadStatus *out_status);

/* Starts a child process restoring one claim; on failure unclaims it. */
bool win_recovery_spawn(const WCHAR *claim);

/* Claim consumer for the fan-out (production: win_recovery_spawn). It owns
 * the claim — releases it on success by handing it to the child, or puts it
 * back on failure. */
typedef bool (*WinRecoverySpawnFn)(const WCHAR *claim);

/* Starts one child per remaining claim. A failed spawn ends the fan-out:
 * its claim went back to the .brd name, so retrying in this process would
 * re-claim the same file forever. Returns the number of children started. */
int win_recovery_spawn_all(WinRecoverySpawnFn spawn);

/* Delete a snapshot; true when the file is gone (an already missing file
 * counts as success). A failure to delete is logged. */
bool win_recovery_delete(const WCHAR *file);

/* Moves a file out of the recovery namespace by renaming it to
 * <file>.<tag> (or <file>.<tag>.<n> when that name is taken). Never
 * deletes: an unreadable or unrestorable snapshot stays on disk. */
bool win_recovery_quarantine(const WCHAR *file, const WCHAR *tag,
                             WCHAR out_quarantined[MAX_PATH]);

/* Drops stale .tmp files, quarantines invalid .brd files as .bad, keeps
 * snapshots written by another format version, and reclaims stale claims
 * only when their owner process is gone. Valid recovery files are never
 * removed by age. */
void win_recovery_cleanup(void);
