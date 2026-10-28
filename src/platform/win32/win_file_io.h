#pragma once
#include <windows.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "core/brd_file.h"

/*
 * win_file_io.h — file reads, faithful writes and staleness checks.
 *
 * The write path opens with TRUNCATE_EXISTING (not CREATE_ALWAYS): the
 * file object survives, so NTFS ADS (Mark-of-the-Web), hard links and
 * permissions all survive saving.
 */

/* Reads the whole file; *out is malloc'd with 2 null-pad bytes. Returns
 * false on any error, including BRD_MAX_FILE_SIZE overflow. out_err (may
 * be NULL) receives the Win32 error that caused a failure. */
bool win_file_read_bytes(const WCHAR *path, uint8_t **out, size_t *out_len,
                         DWORD *out_err);

/* Writes the buffer over the existing path (TRUNCATE_EXISTING),
 * share-mode read-only so readers are fine. */
bool win_file_write_bytes(const WCHAR *path, const uint8_t *bytes,
                          size_t len);

/* Same, but the payload is a sequence of buffers — recovery writes its
 * header and the document blob without joining them in memory. */
typedef struct {
    const uint8_t *bytes;
    size_t         len;
} WinFilePart;

bool win_file_write_parts(const WCHAR *path, const WinFilePart *parts,
                          size_t count);

/* Stat snapshot for "file changed on disk". */
typedef struct {
    bool        exists;
    size_t      size;
    FILETIME    mtime;
} WinFileStat;

WinFileStat win_file_stat(const WCHAR *path);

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