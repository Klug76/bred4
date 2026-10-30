#pragma once
#include <stdint.h>
#include <stddef.h>
#include "brd_doc.h"

/*
 * brd_snapshot.h — lossless snapshot of the document's internal state.
 *
 * A snapshot is NOT a file image: every line keeps its internal bytes
 * (UTF-8 plus escapes) exactly as the editor holds them, so escapes and
 * per-line EOLs survive without re-encoding. The platform wraps this
 * blob with path/encoding/window metadata for crash recovery.
 *
 * The format is little-endian and written field by field (no struct
 * dumping). Restore validates the whole index before allocating; the
 * returned document is clean (lines reference the rebuilt BrdFile raw
 * buffer) and its file carries the original encoding/BOM/line index.
 */

#define BRD_SNAPSHOT_MAGIC   0x34524442u
#define BRD_SNAPSHOT_VERSION 2u

/* malloc'd blob; *out_len receives its size. NULL on failure. */
uint8_t *brd_doc_snapshot(BrdDoc *doc, size_t *out_len);

/* Rebuilds a document from a snapshot; NULL for truncated/corrupt input.
 * The caller owns the returned doc (and doc->file). */
BrdDoc *brd_doc_from_snapshot(const uint8_t *buf, size_t len, FloPool *pool);

/* Line count from a recognizable snapshot header; 0 when the input is not
 * a snapshot of the current format version. */
uint32_t brd_snapshot_line_count(const uint8_t *buf, size_t len);
