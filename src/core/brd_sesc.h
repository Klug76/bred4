#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "brd_file.h"

/*
 * brd_sesc.h — internal text codec: file encoding <-> internal bytes.
 *
 * Internal representation is UTF-8 for real codepoints plus BYTE ESCAPES:
 * the surrogate codepoints U+DC00..U+DCFF, encoded as their natural
 * 3-byte UTF-8 sequences (ED B0 80 .. ED B3 BF), each standing for ONE
 * raw byte 0x00..0xFF of the source encoding. Escapes can never collide
 * with real text because surrogate codepoints are not characters, and
 * the decoders below never produce them as codepoints (surrogate
 * sequences in UTF-8 input and unpaired surrogate units in UTF-16 input
 * are decoded per-BYTE into escapes instead). This gives byte-exact
 * round-trips for arbitrary binary-ish content:
 *
 *   UTF-8 file:   invalid sequence ED B2 80 -> escapes DCED,DCB2,DC80
 *                 -> encode back -> ED B2 80 (identical bytes)
 *   UTF-16 file:  unpaired surrogate unit D800 (LE: 00 D8) -> DC00,DCD8
 *                 -> encode back -> 00 D8 (identical bytes)
 *
 * decode = the whole file body becomes internal bytes at load time
 * (brd_file). encode = used when a line is saved (internal bytes ->
 * the file's encoding); escapes restore the original raw bytes.
 */

/* Escape codepoint range <-> raw byte. */
#define BRD_ESC_CP_FIRST  0xDC00u
#define BRD_ESC_CP_LAST   0xDCFFu
#define BRD_ESC_CP(b)     (0xDC00u + (uint32_t)(b))
#define BRD_ESC_BYTE(cp)  ((uint8_t)((cp) - 0xDC00u))

static inline bool brd_sesc_is_escape_cp(uint32_t cp)
{
    return cp >= BRD_ESC_CP_FIRST && cp <= BRD_ESC_CP_LAST;
}

/* ── decode / encode ─────────────────────────────────────────────────── */

/* Worst-case encoded (raw) size of an internal span of len bytes
 * (1-byte ASCII grows to a 2-byte UTF-16 unit). */
#define BRD_SESC_ENC_MAX(len)      (2u * (size_t)(len))

/* Decode a raw span in `enc` into internal bytes (malloc'd exact size
 * plus two zero padding bytes, *out_len). escape_count, when non-NULL,
 * receives the number of byte escapes the decode produced. Returns NULL
 * only on OOM. */
uint8_t *brd_sesc_decode(BrdEncoding enc, const uint8_t *raw,
                         size_t raw_len, size_t *out_len,
                         uint32_t *escape_count);

/* Encode internal bytes back into `enc` (malloc'd, *out_len).
 * Escapes become the raw bytes they stand for. In a single-byte target
 * a real codepoint the codepage cannot represent becomes '?'; counting
 * the replacements is the save layer's job, not the codec's. */
uint8_t *brd_sesc_encode(BrdEncoding enc, const uint8_t *text,
                         size_t len, size_t *out_len);

/* Source-image helpers: the raw byte layer behind an internal span.
 * source_len is the length the span takes in `enc`; source_to_text maps
 * a raw offset back to the start of the internal sequence containing it
 * (the inverse of encoding the prefix). Both follow brd_sesc_encode's
 * unit rules, so source_to_text(source_len(text)) == len. */
size_t brd_sesc_source_len(BrdEncoding enc, const uint8_t *text, size_t len);
bool brd_sesc_source_to_text(BrdEncoding enc, const uint8_t *text, size_t len,
                             size_t src_off, size_t *out_text_off);

/* Strict audit of internal text: canonical UTF-8 for real scalars, and
 * only ED B0 80..ED B3 BF for byte escapes. Rejects other surrogates,
 * overlong/truncated sequences and values above U+10FFFF. No allocation;
 * out (optional) receives the first violation and the escape count. */
typedef struct {
    uint32_t escapes;
    size_t   bad_off;      /* (size_t)-1 when the text is valid */
    uint8_t  bad_byte;
    const char *why;       /* static string; NULL when valid */
} BrdTextAudit;

bool brd_sesc_audit(const uint8_t *p, size_t len, BrdTextAudit *out);

/* Sanitize untrusted external UTF-8: valid scalar sequences pass through;
 * surrogates, escape-range sequences and malformed bytes become U+FFFD.
 * The result is valid internal text with no escapes (malloc'd, exact size
 * plus two zero padding bytes). */
uint8_t *brd_sesc_sanitize_external(const uint8_t *src, size_t len,
                                    size_t *out_len);

/* Decode the find/replace panel convention: "\n" becomes LF and "\\"
 * becomes one backslash; any other backslash stays literal. A CR anywhere
 * makes the text invalid. Returns malloc'd external bytes with two zero
 * padding bytes; NULL on OOM or a CR. */
uint8_t *brd_sesc_unescape_ui(const uint8_t *src, size_t len,
                              size_t *out_len);

/* ── walking internal bytes ──────────────────────────────────────────── */
/* The internal form is valid UTF-8 by construction, so these are plain
 * UTF-8 walkers; escape sequences are 3-byte sequences whose codepoint
 * value falls in the escape range. */

/* One step of external UTF-8: consumed bytes (1..4) and whether the
 * sequence is a valid copyable scalar. Surrogate/escape sequences are
 * consumed whole but invalid; malformed bytes fall back to one byte per
 * U+FFFD. */
uint32_t brd_sesc_utf8_next(const uint8_t *p, size_t avail, bool *valid);

/* Length of the sequence starting at p (1..4). avail = bytes readable at
 * p. A lead byte with no room / invalid continuations yields 1 (caller
 * treats that byte as standalone). */
uint32_t brd_sesc_seq_len(const uint8_t *p, size_t avail);

/* Codepoint of the sequence at p (escape sequences yield their escape
 * codepoint, i.e. a value in U+DC00..U+DCFF). avail as above. */
uint32_t brd_sesc_cp_at(const uint8_t *p, size_t avail);

/* Offset of the start of the sequence ENDING at offset `off`
 * (off is a sequence boundary). Walks back through continuation bytes. */
size_t brd_sesc_prev_off(const uint8_t *start, size_t off);

/* Encode one real codepoint into dst (>=4 bytes), returns length 1..4.
 * Returns 0 without writing for surrogates and cp > 0x10FFFF — escapes
 * are produced by decode only, never by callers. */
int brd_sesc_put_cp(uint8_t *dst, uint32_t cp);
