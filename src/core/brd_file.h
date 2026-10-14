#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * brd_file.h — raw file bytes and the line index.
 *
 * BrdFile owns the raw bytes and nothing else. It is the ground truth
 * for faithful save: every byte of a line the user never touched is
 * written back verbatim, including the original line terminators.
 *
 * The line index (raw_lines[]) records per-line byte spans and the exact
 * EOL type so mixed-ending files round-trip identically. The scanner is
 * encoding-aware: UTF-8 and the single-byte codepages scan bytes, UTF-16
 * scans 16-bit units (so a stray 0x0A byte at an odd offset is never a
 * false line break, and CR/LR detection uses real units).
 *
 * The index always closes with an unterminated line: a file whose bytes
 * end with an EOL gets one empty line after it (off = end, len = 0,
 * EOL = NONE — it contributes 0 bytes on save). The document model holds
 * "the last line always has EOL=NONE" on top of this.
 *
 * Limit: 256 MB. Binary detection: a 0x00 byte in the first 8 KB
 * (skipped for UTF-16, where NUL bytes are normal).
 */

#define BRD_MAX_FILE_SIZE  (256u * 1024u * 1024u)
#define BRD_BINARY_SCAN_SZ  8192u

typedef enum {
    BRD_ENC_UTF8     = 0,  /* default when there is no BOM; includes ASCII */
    BRD_ENC_UTF16_LE = 1,  /* BOM FF FE */
    BRD_ENC_UTF16_BE = 2,  /* BOM FE FF */
    BRD_ENC_CP1251   = 3,  /* M5: windows-1251 */
    BRD_ENC_CP866    = 4,  /* M5: OEM-866 (dos) */
} BrdEncoding;

typedef enum {
    BRD_EOL_NONE = 0,   /* the last line of the index always has this */
    BRD_EOL_LF   = 1,   /* \n      */
    BRD_EOL_CR   = 2,   /* \r      */
    BRD_EOL_CRLF = 3,   /* \r\n    */
} BrdEol;

typedef struct {
    uint32_t off;   /* byte offset in raw_buf (includes BOM length)    */
    uint32_t len;   /* byte count, NOT including the EOL bytes; for
                     * UTF-16 always even except an odd trailing byte  */
    BrdEol   eol;
} BrdRawLine;

typedef struct {
    uint8_t    *raw_buf;        /* malloc'd; 2 null-pad bytes after end */
    size_t      raw_size;       /* actual file bytes, not counting pad   */
    BrdEncoding encoding;
    uint8_t     bom_len;        /* 0, 2, or 3                            */
    bool        is_binary;
    BrdRawLine *raw_lines;      /* malloc'd index array                  */
    int         line_count;
} BrdFile;

/* Create a BrdFile from an already-read buffer.
 * Takes OWNERSHIP of raw_buf (must be malloc'd, +2 null-pad bytes already
 * written). On failure raw_buf is freed and NULL is returned.
 * Encoding detection is BOM-based here; the no-BOM heuristic (1251/866
 * frequency analysis) belongs to the encodings milestone and will call
 * into this layer with an explicit encoding. */
BrdFile    *brd_file_from_mem(uint8_t *raw_buf, size_t raw_size);
void        brd_file_close(BrdFile *file);

const char *brd_enc_name(BrdEncoding enc);
const char *brd_eol_name(BrdEol eol);
