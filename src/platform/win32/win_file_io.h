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
 * false on any error, including BRD_MAX_FILE_SIZE overflow. */
bool win_file_read_bytes(const WCHAR *path, uint8_t **out, size_t *out_len);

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

/* Canonical, case-insensitive comparison (CompareStringOrdinal). */
bool win_path_equal(const WCHAR *a, const WCHAR *b);