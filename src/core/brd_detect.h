#pragma once
#include <stdint.h>
#include <stddef.h>
#include "brd_file.h"

/*
 * brd_detect.h — no-BOM encoding detection over a leading slice of the
 * raw bytes. The slice size is shared with the open-dialog preview so a
 * file's "Detected: X" always matches what the eventual full load decodes.
 * BOM itself is handled by brd_file: a BOM always wins over this call.
 */

#define BRD_DETECT_SLICE  (64u * 1024u)

/* How the file extension leans the decision; the table lives in the
 * generated brd_file_types (md/json/yml/yaml/ps1/psm1/psd1/reg/cmake ->
 * UTF8, bat/cmd -> CP866), anything else -> NONE. */
typedef enum {
    BRD_HINT_NONE = 0,
    BRD_HINT_UTF8,
    BRD_HINT_CP866,
} BrdEncHint;

/* Single pass over min(len, BRD_DETECT_SLICE) bytes, no allocation:
 * UTF-16 by zero-byte parity (ASCII-heavy) or a Cyrillic unit stream
 * (no zero half at all), UTF-8 by weights (valid multibytes vs broken
 * bytes), then single-byte scoring {1251, 866, koi8-r}; a tie goes to
 * the ext hint, then windows-1251. Pure ASCII (and an empty file) has
 * no evidence either way: the hint picks bat/cmd -> CP866, else UTF-8. */
BrdEncoding brd_detect_no_bom(const uint8_t *raw, size_t len, BrdEncHint hint);