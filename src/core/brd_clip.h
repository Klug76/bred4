#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "brd_file.h"

/*
 * brd_clip.h — clipboard payload policy shared by the platform layers.
 *
 * BrdEditEnv.clip_set hands the internal UTF-8+escape bytes to the
 * platform; this module converts them for the OS clipboard and owns the
 * vscode-editor-data column marker (the MSDEVColumnSelect byte and the
 * NSPasteboard/OSC 52 plumbing stay platform-side).
 */

/* Internal bytes -> external UTF-8 (malloc'd, caller frees). Escapes and
 * lone surrogates become U+FFFD, a CRLF pair (or a lone CR/LF) becomes
 * ONE line separator emitted as `eol` (BRD_EOL_LF or BRD_EOL_CRLF; any
 * other value means LF). Returns false on OOM; *out is NULL when
 * *out_len is 0. */
bool brd_clip_external_bytes(const uint8_t *bytes, uint32_t len, BrdEol eol,
                             uint8_t **out, uint32_t *out_len);

/* The vscode-editor-data JSON payload for a column copy: the same rows
 * the external text carries, split by the line separators of the
 * internal stream, with escapes mapped to U+FFFD inside the rows.
 * Returns malloc'd JSON bytes, false on OOM. */
bool brd_clip_vscode_json(const uint8_t *bytes, uint32_t len,
                          uint8_t **out, uint32_t *out_len);

/* Column marker probe for an incoming vscode-editor-data payload: only
 * version 1 with isBlock true marks a column; payloads above 64 KiB are
 * refused (the marker is a small object, not a document). */
bool brd_clip_vscode_is_block(const uint8_t *json, uint32_t len);
