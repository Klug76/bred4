#pragma once
#include <windows.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "core/brd_file.h"

/*
 * win_file_io.h — file reads, faithful writes and staleness checks.
 *
 * Document saves go through win_file_write_atomic(): the bytes land in
 * "<path>.tmp" beside the target, are flushed, and ReplaceFileW swaps the
 * file object in. A failed save leaves the original intact, and everything
 * the old object carried — NTFS ADS (Mark-of-the-Web), ACLs, creation
 * time — is merged onto the new contents. A target with several hard links
 * or a reparse point is written in place instead: replacing it would break
 * the other names.
 */

/* Stat snapshot for "file changed on disk". */
typedef struct {
    bool        exists;
    size_t      size;
    FILETIME    mtime;
} WinFileStat;

/* Reads the whole file; *out is malloc'd with 2 null-pad bytes. Returns
 * false on any error, including BRD_MAX_FILE_SIZE overflow. out_stat (may
 * be NULL) receives the stat captured from the same handle, so the
 * baseline describes the bytes actually read. out_err (may be NULL)
 * receives the Win32 error that caused a failure. */
bool win_file_read_bytes(const WCHAR *path, uint8_t **out, size_t *out_len,
                         WinFileStat *out_stat, DWORD *out_err);

/* Atomic replace of `path`. On any failure the original file is untouched
 * and the temp file is removed. Targets that cannot be replaced (hard
 * links, reparse points) and directories that refuse a temp file fall back
 * to a direct write: the save still happens, atomicity does not. */
bool win_file_write_atomic(const WCHAR *path, const uint8_t *bytes,
                           size_t len);

/* Direct single-buffer write into the path's own file object
 * (TRUNCATE_EXISTING, share read-only). NOT atomic: for callers that write
 * their own temp and rename it (recovery, MRU settings). */
bool win_file_write_bytes_direct(const WCHAR *path, const uint8_t *bytes,
                                 size_t len);

/* Same, but the payload is a sequence of buffers — recovery writes its
 * header and the document blob without joining them in memory. */
typedef struct {
    const uint8_t *bytes;
    size_t         len;
} WinFilePart;

bool win_file_write_parts_direct(const WCHAR *path, const WinFilePart *parts,
                                 size_t count);

WinFileStat win_file_stat(const WCHAR *path);

/* Stat that tells a missing file apart from a failed stat: returns false
 * when the file exists but could not be queried (sharing violation,
 * access denied); *out then keeps the "not present" baseline. */
bool win_file_stat_ex(const WCHAR *path, WinFileStat *out);

bool win_file_stat_equal(const WinFileStat *a, const WinFileStat *b);

/* Canonical absolute path: GetFullPathNameW, then the final name through
 * the open handle (8.3 names, symlinks, junctions); the \\?\ prefix is
 * stripped. A missing file falls back to the lexical path. Empty input
 * yields an empty canonical string (NoName). */
bool win_path_canonical(const WCHAR *path, WCHAR out[MAX_PATH]);

/* Absolute path with slashes normalized and the \\?\ prefix stripped.
 * Purely lexical: does not open the file, so it is safe on sleeping or
 * disconnected media. Empty input yields an empty string. */
bool win_path_lexical(const WCHAR *path, WCHAR out[MAX_PATH]);

/* True for a drive-absolute (C:\dir) or UNC (\\server\share\...) path.
 * Rejects drive-relative (C:dir), root-relative (\dir) and device paths
 * (\\.\, \\?\). Purely lexical. */
bool win_path_is_absolute_lexical(const WCHAR *path);

/* Display form for menus and the window title. Paths up to max_chars are
 * returned unchanged; longer ones keep the head and the tail with the
 * middle replaced by "...", e.g. "e:\work\WebGLTem...\site\index.html":
 * the tail starts at a component boundary and always contains the leaf,
 * the head ends inside a dropped directory when the budget allows. */
void win_path_brief(const WCHAR *path, size_t max_chars, WCHAR out[MAX_PATH]);

/* Canonical, case-insensitive comparison. Opens BOTH paths; never call
 * it on paths that may live on sleeping or disconnected media. Hot-path
 * callers compare stored/canonical strings with CompareStringOrdinal. */
bool win_path_equal_canonical(const WCHAR *a, const WCHAR *b);

/* Media class of an absolute lexical path. UNC paths are recognized
 * without touching the network; drive letters go through GetDriveTypeW,
 * which reads the mount manager, not the media. Callers use this only
 * when a file has just been opened or saved. */
typedef enum {
    WIN_PATH_MEDIA_FIXED = 0,
    WIN_PATH_MEDIA_REMOVABLE,
    WIN_PATH_MEDIA_REMOTE,
    WIN_PATH_MEDIA_RAMDISK,
    WIN_PATH_MEDIA_OTHER,
} WinPathMedia;

WinPathMedia win_path_media_class(const WCHAR *path);

/* True for media where an MRU entry is allowed (fixed/ramdisk). */
bool win_path_media_store_allowed(const WCHAR *path);