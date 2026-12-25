#pragma once
#include <windows.h>
#include <stdbool.h>
#include "win_recovery.h"

/*
 * win_recovery_spawn.h — process handoff for recovery claims.
 *
 * Owns the CreateProcessW call, the environment protocol used by the
 * child, and the claim fan-out. Storage and claim semantics stay in
 * win_recovery.h.
 */

#define BRED4_RECOVERY_ENV         L"BRED4_RECOVER_FILE"
#define BRED4_RECOVERY_PARENT_ENV  L"BRED4_RECOVER_PARENT"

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

/* Reads and clears BRED4_RECOVER_FILE: 1 with a valid claim, 0 when the
 * variable is absent, -1 when it names something else (the caller exits
 * instead of opening a stray window). */
int win_recovery_child_file(WCHAR out[MAX_PATH]);

/* Reads and clears BRED4_RECOVER_PARENT; 0 when absent. */
DWORD win_recovery_child_parent(void);
