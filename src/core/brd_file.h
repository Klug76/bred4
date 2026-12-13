#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * brd_file.h — the loaded file as internal text plus the line index.
 *
 * text_buf holds the file body already DECODED into the internal form
 * (UTF-8 + byte escapes for undecodable bytes), BOM excluded; every
 * consumer — renderer, edits, save — reads internal bytes only. The
 * line index records per-line byte spans in that buffer and the exact
 * EOL type, so mixed-ending files round-trip identically (save encodes
 * internal bytes back through brd_save). The constructor parameters
 * raw_buf/raw_size really are the pre-decode source bytes.
 *
 * The index always closes with an unterminated line: a file whose bytes
 * end with an EOL gets one empty line after it (off = end, len = 0,
 * EOL = NONE — it contributes 0 bytes on save). The document model holds
 * "the last line always has EOL=NONE" on top of this.
 *
 * Limit: 256 MB. Binary detection for byte encodings: a 0x00 byte in the
 * first 8 KB. UTF-16 decodes first, then runs the same scan on decoded
 * bytes, plus controls outside TAB/CR/LF (>=1/5 of the scan) and byte
 * escapes (>=8 and >=1/30 of the whole decoded body).
 */

#define BRD_MAX_FILE_SIZE  (256u * 1024u * 1024u)
#define BRD_BINARY_SCAN_SZ  8192u

typedef enum {
    BRD_ENC_UTF8     = 0,  /* default when there is no BOM; includes ASCII */
    BRD_ENC_UTF16_LE = 1,  /* BOM FF FE */
    BRD_ENC_UTF16_BE = 2,  /* BOM FE FF */
    BRD_ENC_CP1251   = 3,  /* windows-1251 */
    BRD_ENC_CP866    = 4,  /* OEM-866 (dos) */
    BRD_ENC_KOI8_R   = 5,  /* KOI8-R */
} BrdEncoding;

#define BRD_ENC_AUTO (-1)

typedef enum {
    BRD_EOL_NONE = 0,   /* the last line of the index always has this */
    BRD_EOL_LF   = 1,   /* \n      */
    BRD_EOL_CR   = 2,   /* \r      */
    BRD_EOL_CRLF = 3,   /* \r\n    */
} BrdEol;

typedef struct {
    uint32_t off;   /* byte offset in text_buf                     */
    uint32_t len;   /* internal byte count, NOT including the EOL   */
    BrdEol   eol;
} BrdFileLine;

typedef struct {
    uint8_t    *text_buf;       /* malloc'd internal text (UTF-8 + escapes) */
    size_t      text_len;       /* byte count of text_buf                   */
    BrdEncoding encoding;       /* the FILE's encoding (save target default) */
    uint8_t     bom_len;        /* BOM of the original file, 0/2/3 (flag;
                                 * text_buf starts after it)                 */
    bool        is_binary;
    bool        odd_tail;       /* UTF-16 body had an odd byte count at load */
    uint32_t    escape_count;   /* byte escapes in text_buf (load time)      */
    BrdFileLine *line_index;    /* malloc'd index array                      */
    int         line_count;
} BrdFile;

/* Create a BrdFile from an already-read buffer.
 * Takes OWNERSHIP of raw_buf (must be malloc'd; it is consumed by the
 * whole-file decode). On failure raw_buf is freed and NULL is returned.
 * Encoding detection is BOM-based here and a BOM wins over anything else;
 * without a BOM enc_no_bom is used (the detector's verdict from the same
 * leading slice). */
BrdFile    *brd_file_from_mem_enc(uint8_t *raw_buf, size_t raw_size,
                                  BrdEncoding enc_no_bom);
void        brd_file_close(BrdFile *file);

/* Same as from_mem_enc with the UTF-8 default for a no-BOM file. */
BrdFile    *brd_file_from_mem(uint8_t *raw_buf, size_t raw_size);

/* Force the encoding: an explicit user choice (Reload As / manual pick)
 * decodes the raw stream through `enc`, never letting a BOM choose the
 * encoding. A BOM matching enc is consumed (bom_len set); a foreign BOM
 * is plain data. Ownership rules as above. */
BrdFile    *brd_file_from_mem_force(uint8_t *raw_buf, size_t raw_size,
                                    BrdEncoding enc);

const char *brd_enc_name(BrdEncoding enc);
const char *brd_eol_name(BrdEol eol);

/* Encoding selected by a BOM at the start of `raw`; *bom_len is 0 when
 * there is none, otherwise 3 (UTF-8) or 2 (UTF-16). */
BrdEncoding brd_file_detect_bom(const uint8_t *raw, size_t len,
                                uint8_t *bom_len);

/* Longest prefix of a raw slice that ends on a complete encoding unit:
 * a truncated UTF-8 sequence or a UTF-16 high surrogate without its low
 * half is dropped. For a slice known to be a prefix of a longer stream;
 * an invalid sequence whose available bytes do not form a continuation
 * prefix is data, not a cut, and stays. Previews use it so the 64-KB cut
 * does not render a phantom escape; SBCS has no incomplete units. */
size_t brd_file_slice_complete_len(BrdEncoding enc, const uint8_t *raw,
                                   size_t len);

/* Raw byte offset -> internal point. The offset is absolute in the file
 * (BOM included); a mid-unit offset resolves to the start of the decoded
 * unit containing it. An offset inside a line terminator maps to the end
 * of that line; an offset past the body clamps to the last line end. */
bool brd_file_source_point(const BrdFile *f, size_t src_off,
                           int *out_line, uint32_t *out_col,
                           bool *out_at_content_end);

/* Raw offset -> the line whose content starts at or after it: an offset
 * inside a line terminator advances to the next line. */
bool brd_file_source_line_start(const BrdFile *f, size_t src_off,
                                int *out_line);

/* Supported encodings in a stable UI order (UTF-8 first). */
void brd_enc_list(const BrdEncoding **list, size_t *count);
size_t brd_enc_count(void);
/* True only for an explicit encoding; BRD_ENC_AUTO is not valid here. */
bool brd_enc_is_valid(int enc);
