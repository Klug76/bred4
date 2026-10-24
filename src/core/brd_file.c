#include <stdlib.h>
#include <string.h>
#include "brd_oom.h"
#include "brd_file.h"
#include "brd_wtf8.h"

/* ── encoding / BOM detection ─────────────────────────────────────── */

static BrdEncoding detect_encoding(const uint8_t *buf, size_t size,
                                   uint8_t *bom_len_out)
{
    *bom_len_out = 0;

    if (size >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF) {
        *bom_len_out = 3; return BRD_ENC_UTF8;
    }
    if (size >= 2 && buf[0] == 0xFF && buf[1] == 0xFE) {
        *bom_len_out = 2; return BRD_ENC_UTF16_LE;
    }
    if (size >= 2 && buf[0] == 0xFE && buf[1] == 0xFF) {
        *bom_len_out = 2; return BRD_ENC_UTF16_BE;
    }
    return BRD_ENC_UTF8;   /* no BOM: enc_no_bom from the caller decides */
}

/* ── binary detection ─────────────────────────────────────────────── */

static bool detect_binary(BrdEncoding enc, const uint8_t *buf, size_t size)
{
    if (enc == BRD_ENC_UTF16_LE || enc == BRD_ENC_UTF16_BE)
        return false;   /* NUL bytes are normal in UTF-16 text */

    size_t scan = size < BRD_BINARY_SCAN_SZ ? size : BRD_BINARY_SCAN_SZ;
    for (size_t i = 0; i < scan; i++)
        if (buf[i] == 0x00) return true;
    return false;
}

/* ── line index ────────────────────────────────────────────────────── */

typedef struct {
    BrdRawLine *lines;
    int         count;
    int         cap;
} LineIdx;

static bool idx_push(LineIdx *idx, uint32_t off, uint32_t len, BrdEol eol)
{
    if (idx->count == idx->cap) {
        idx->cap *= 2;
        BrdRawLine *r = (BrdRawLine *)realloc(
            idx->lines, (size_t)idx->cap * sizeof(BrdRawLine));
        if (!r) {
            brd_oom_report("malloc", "brd_file.idx_push",
                           (size_t)idx->cap * sizeof(BrdRawLine), NULL);
            return false;
        }
        idx->lines = r;
    }
    idx->lines[idx->count++] = (BrdRawLine){ .off = off, .len = len, .eol = eol };
    return true;
}

/* UTF-8 and the single-byte codepages: CR/LF are never part of another
 * character, so a plain byte scan is exact. */
static bool scan_lines_8bit(const uint8_t *buf, uint32_t sz,
                            uint32_t base, LineIdx *idx)
{
    uint32_t ls = 0;

    for (uint32_t i = 0; i <= sz; i++) {
        BrdEol   eol  = BRD_EOL_NONE;
        uint32_t skip = 0;

        if (i < sz) {
            if (buf[i] == '\r') {
                eol  = (i + 1 < sz && buf[i + 1] == '\n')
                       ? BRD_EOL_CRLF : BRD_EOL_CR;
                skip = (eol == BRD_EOL_CRLF) ? 2u : 1u;
            } else if (buf[i] == '\n') {
                eol  = BRD_EOL_LF;
                skip = 1;
            } else {
                continue;
            }
        } else if (i == ls) {
            /* the file ends with an EOL: the index closes with the
             * empty unterminated line (the doc invariant) */
            if (!idx_push(idx, base + ls, 0, BRD_EOL_NONE)) return false;
            break;
        }

        if (!idx_push(idx, base + ls, i - ls, eol)) return false;
        ls = i + skip;
        if (skip) i += skip - 1;   /* the header ++ lands on i + skip */
    }
    return true;
}

static bool build_line_index(BrdFile *f)
{
    LineIdx idx = { NULL, 0, 256 };
    idx.lines = (BrdRawLine *)malloc((size_t)idx.cap * sizeof(BrdRawLine));
    if (!idx.lines) {
        brd_oom_report("malloc", "brd_file.line_index",
                       (size_t)idx.cap * sizeof(BrdRawLine), NULL);
        return false;
    }

    bool ok = scan_lines_8bit(f->raw_buf, (uint32_t)f->raw_size, 0, &idx);

    if (!ok || idx.count == 0) {
        /* Empty input still yields one empty line. */
        if (!ok || !idx_push(&idx, 0, 0, BRD_EOL_NONE)) {
            free(idx.lines);
            return false;
        }
    }

    f->raw_lines   = idx.lines;
    f->line_count  = idx.count;
    return true;
}

/* ── public API ────────────────────────────────────────────────────── */

/* Shared body: `enc` is already final, `bom_len` was decided by the
 * caller (0 = the whole raw stream decodes, BOM bytes included). */
static BrdFile *file_from_decoded(uint8_t *raw_buf, size_t raw_size,
                                  BrdEncoding enc, uint8_t bom_len)
{
    BrdFile *f = (BrdFile *)calloc(1, sizeof(*f));
    if (!f) {
        brd_oom_report("malloc", "brd_file.from_mem", sizeof(*f), NULL);
        free(raw_buf);
        return NULL;
    }

    f->raw_buf  = raw_buf;   /* takes ownership */
    f->raw_size = raw_size;
    f->encoding = enc;
    f->bom_len  = bom_len;
    f->is_binary = detect_binary(enc, raw_buf, raw_size);

    /* raw_buf becomes the internal text: one whole-file decode into
     * UTF-8 + byte escapes (a BOM is stripped when bom_len says so).
     * Every reader — renderer, edits, save — sees internal bytes. */
    size_t dec_len = 0;
    uint8_t *dec = brd_wtf8_decode(enc, raw_buf + bom_len,
                                   raw_size - bom_len, &dec_len);
    free(raw_buf);
    if (!dec) {
        free(f);
        return NULL;
    }
    f->raw_buf  = dec;
    f->raw_size = dec_len;

    /* a binary file still gets its line index: it opens as text (NULs
     * become <xx> escapes, byte-exact round-trip) with a warning toast */
    if (!build_line_index(f)) {
        free(f->raw_lines);
        free(f->raw_buf);
        free(f);
        return NULL;
    }
    return f;
}

BrdFile *brd_file_from_mem_enc(uint8_t *raw_buf, size_t raw_size,
                               BrdEncoding enc_no_bom)
{
    uint8_t bom_len = 0;
    BrdEncoding enc = detect_encoding(raw_buf, raw_size, &bom_len);
    if (!bom_len) enc = enc_no_bom;
    return file_from_decoded(raw_buf, raw_size, enc, bom_len);
}

BrdFile *brd_file_from_mem_force(uint8_t *raw_buf, size_t raw_size,
                                 BrdEncoding enc)
{
    /* explicit user choice: a BOM matching enc is still a BOM (consume
     * it); a foreign one is plain data for enc */
    uint8_t bom_len = 0;
    BrdEncoding det = detect_encoding(raw_buf, raw_size, &bom_len);
    if (bom_len && det != enc) bom_len = 0;
    return file_from_decoded(raw_buf, raw_size, enc, bom_len);
}

BrdFile *brd_file_from_mem(uint8_t *raw_buf, size_t raw_size)
{
    return brd_file_from_mem_enc(raw_buf, raw_size, BRD_ENC_UTF8);
}

void brd_file_close(BrdFile *file)
{
    if (!file) return;
    free(file->raw_lines);
    free(file->raw_buf);
    free(file);
}

const char *brd_enc_name(BrdEncoding enc)
{
    switch (enc) {
        case BRD_ENC_UTF8:     return "UTF-8";
        case BRD_ENC_UTF16_LE: return "UTF-16 LE";
        case BRD_ENC_UTF16_BE: return "UTF-16 BE";
        case BRD_ENC_CP1251:   return "windows-1251";
        case BRD_ENC_CP866:    return "OEM-866";
        case BRD_ENC_KOI8_R:   return "KOI8-R";
        default:               return "Unknown";
    }
}

void brd_enc_list(const BrdEncoding **list, size_t *count)
{
    static const BrdEncoding k_list[] = {
        BRD_ENC_UTF8, BRD_ENC_UTF16_LE, BRD_ENC_UTF16_BE,
        BRD_ENC_CP1251, BRD_ENC_CP866, BRD_ENC_KOI8_R,
    };
    *list  = k_list;
    *count = sizeof k_list / sizeof *k_list;
}

const char *brd_eol_name(BrdEol eol)
{
    switch (eol) {
        case BRD_EOL_LF:   return "LF";
        case BRD_EOL_CR:   return "CR";
        case BRD_EOL_CRLF: return "CRLF";
        default:           return "\xe2\x80\x94";   /* — */
    }
}
