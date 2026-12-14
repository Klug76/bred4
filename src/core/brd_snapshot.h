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
 * dumping). Version 2 headers carry a CRC32 in their reserved trailer;
 * a zero flag means a pre-checksum v2 (and version 1 is the older
 * 24-byte header), both read through the legacy validation path.
 * Restore validates the whole index and every line boundary before
 * allocating; the returned document is clean (lines reference the
 * rebuilt BrdFile raw buffer) and its file carries the original
 * encoding/BOM/line index.
 */

#define BRD_SNAPSHOT_MAGIC   0x34524442u
#define BRD_SNAPSHOT_VERSION 2u

/* CRC32 (IEEE, reflected) shared by the snapshot trailer and platform
 * containers: start with BRD_CRC32_INIT, feed ranges, finish with
 * brd_crc32_final. */
#define BRD_CRC32_INIT 0xFFFFFFFFu
uint32_t brd_crc32_update(uint32_t crc, const void *data, size_t len);
uint32_t brd_crc32_final(uint32_t crc);

/* malloc'd blob; *out_len receives its size. NULL on failure. */
uint8_t *brd_doc_snapshot(BrdDoc *doc, size_t *out_len);

/* Rebuilds a document from a snapshot; NULL for truncated/corrupt input.
 * The caller owns the returned doc (and doc->file). */
BrdDoc *brd_doc_from_snapshot(const uint8_t *buf, size_t len, FloPool *pool);

/* Same, with the failure reason: INVALID (shape/CRC/line audit), POOL
 * (line array over budget) or OOM (allocation). */
BrdDoc *brd_doc_from_snapshot_ex(const uint8_t *buf, size_t len, FloPool *pool,
                                 BrdDocLoadStatus *out_status);

/* Materializes the live document's internal text as a private clone with
 * clean lines: no blob and no whole-body audit (the source is trusted
 * internal bytes), one O(T) copy pass. escape_count is carried from the
 * live counter; content_version/paste_eol/is_mixed_eol/tab_size are
 * copied as document state. Used by print; the blob stays the
 * recovery/session format. The caller owns the returned doc AND
 * doc->file (brd_doc_close never frees file); pool receives the line
 * array only. NULL on invalid args, a size overflow, OOM or a source
 * that violates the document invariants. */
BrdDoc *brd_doc_clone_internal(BrdDoc *doc, FloPool *pool);

/* Tests: number of successful brd_doc_snapshot writes so far. The print
 * fixture uses it to prove a layout build took the direct clone path. */
uint64_t brd_snapshot_debug_write_count(void);

/* Line count from a recognizable v1/v2 snapshot header; 0 when the input
 * is not a snapshot this build can consider. */
uint32_t brd_snapshot_line_count(const uint8_t *buf, size_t len);
