#pragma once
#include <windows.h>
#include <stdbool.h>
#include "core/brd_mru.h"
#include "core/brd_view.h"

/*
 * win_mru.h — MRU persistence in %LOCALAPPDATA%\Bred4\settings.ini.
 *
 * The module touches only its own settings file. Paths listed in the MRU
 * are never opened, stat'ed or canonicalized here: callers pass an
 * already-known path, and it is normalized lexically.
 */

#define BRED4_SETTINGS_DIR_ENV L"BRED4_SETTINGS_DIR"
#define WIN_MRU_PATH_UTF8_MAX  (MAX_PATH * 3)

/* (Re)initialize m from the settings file. A missing or unusable file
 * yields an empty list and false. m must be zeroed or initialized.
 * Call this once before the first mutation of the list. */
bool win_mru_load(BrdMru *m);

/* Merge the on-disk list into m and rewrite the file atomically. */
bool win_mru_save(BrdMru *m);

/* Write m as-is; used when entries were removed intentionally. */
bool win_mru_save_exact(BrdMru *m);

/* Add/refresh path. Network, removable and unknown media are refused,
 * and a stale entry for the same path is dropped and persisted. encoding
 * is BRD_MRU_ENC_AUTO or a BrdEncoding value. */
bool win_mru_touch(BrdMru *m, const WCHAR *path, const BrdView *view,
                   int encoding, uint64_t src_off, uint64_t src_line_off,
                   bool src_at_eol, uint8_t src_affinity);

/* Refresh an entry that is already present; never inserts. */
bool win_mru_capture_entry(BrdMru *m, const WCHAR *path, const BrdView *view,
                           int encoding, uint64_t src_off, uint64_t src_line_off,
                           bool src_at_eol, uint8_t src_affinity);

bool win_mru_path_to_wide(const char *utf8, WCHAR out[MAX_PATH]);

/* Menu label form: the root and the leaf are kept and the middle is
 * replaced with "...", so the result is at most WIN_MRU_BRIEF_CHARS. */
#define WIN_MRU_BRIEF_CHARS 64
void win_mru_brief_path(const WCHAR *path, WCHAR out[MAX_PATH]);

/* True for errors that mean the path is gone for good rather than
 * temporarily unavailable. */
bool win_mru_error_is_gone(DWORD err);
