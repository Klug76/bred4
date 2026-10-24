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

/* Stat snapshot for "file changed on disk". */
typedef struct {
    bool        exists;
    size_t      size;
    FILETIME    mtime;
} WinFileStat;

WinFileStat win_file_stat(const WCHAR *path);

bool win_file_stat_equal(const WinFileStat *a, const WinFileStat *b);