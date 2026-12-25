#pragma once
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * win_state_file.h — app-state files under %LOCALAPPDATA%\Bred4.
 *
 * Each store owns one WinState value: the file name, its named mutex and the
 * lazily created mutex handle. Atomic writes are temp + replace with a
 * sharing-violation retry; reads are capped at WIN_STATE_MAX_BYTES. The
 * directory is re-resolved on every call so BRED4_SETTINGS_DIR remains a
 * usable test override.
 */

#define BRED4_SETTINGS_DIR_ENV L"BRED4_SETTINGS_DIR"
#define WIN_STATE_MAX_BYTES    (64u * 1024u)

typedef struct {
    const WCHAR *file_name;
    const WCHAR *mutex_name;
    HANDLE       mutex;
} WinState;

typedef enum {
    WIN_STATE_READ_OK = 0,
    WIN_STATE_READ_MISSING,     /* no file, or empty */
    WIN_STATE_READ_UNREADABLE,  /* I/O or memory failure: content unknown */
    WIN_STATE_READ_OVERSIZE,    /* larger than WIN_STATE_MAX_BYTES */
} WinStateReadStatus;

bool win_state_paths(const WinState *st, WCHAR file[MAX_PATH],
                     WCHAR tmp[MAX_PATH]);
WinStateReadStatus win_state_read_ex(const WCHAR *file, char **out,
                                     size_t *out_len);
bool win_state_read(const WCHAR *file, char **out, size_t *out_len);
bool win_state_lock(WinState *st, bool *held);
void win_state_unlock(WinState *st, bool held);
/* Writes text to tmp and replaces file. Requires the lock to be held. */
bool win_state_commit(const WinState *st, const WCHAR *tmp, const WCHAR *file,
                      const char *text, size_t len);
/* Deletes <file_name>.*.tmp older than 24 h; runs once per *done. */
void win_state_cleanup_tmp(const WinState *st, bool *done);

/* Moves a rejected state file aside as "<file>.bad" (replacing an older one)
 * so the next write starts clean without destroying the user's data.
 * Returns the quarantine path in `out` when it succeeds. */
bool win_state_quarantine(const WCHAR *file, WCHAR out[MAX_PATH]);
