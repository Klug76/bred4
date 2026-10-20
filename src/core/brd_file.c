#include <stdlib.h>
#include <string.h>
#include "brd_oom.h"
#include "brd_file.h"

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
    return BRD_ENC_UTF8;   /* no BOM: assume UTF-8 / ASCII (M5: heuristics) */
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

static uint32_t unit_at(const uint8_t *p, bool be)
{
    return be ? ((uint32_t)p[0] << 8) | p[1]
              : ((uint32_t)p[1] << 8) | p[0];
}

/* UTF-16: iterate 16-bit units. A stray byte at an odd offset can never
 * form a unit, so it is never mistaken for a line break. The final line
 * may end with one odd byte (kept in its span; the codec escapes it). */
static bool scan_lines_utf16(const uint8_t *buf, uint32_t sz,
                             uint32_t base, LineIdx *idx, bool be)
{
    uint32_t ls = 0;
    uint32_t i = 0;

    for (;;) {
        BrdEol   eol  = BRD_EOL_NONE;
        uint32_t skip = 0;
        bool     have_eol = false;

        if (i + 2 <= sz) {
            uint32_t u = unit_at(buf + i, be);
            if (u == 0x000D) {
                eol = (i + 4 <= sz && unit_at(buf + i + 2, be) == 0x000A)
                      ? BRD_EOL_CRLF : BRD_EOL_CR;
                skip = (eol == BRD_EOL_CRLF) ? 4u : 2u;
                have_eol = true;
            } else if (u == 0x000A) {
                eol  = BRD_EOL_LF;
                skip = 2;
                have_eol = true;
            }
        }

        if (!have_eol && i >= sz) {
            if (!idx_push(idx, base + ls, sz - ls, BRD_EOL_NONE)) return false;
            break;
        }

        if (have_eol) {
            if (!idx_push(idx, base + ls, i - ls, eol)) return false;
            ls = i + skip;
            i += skip;
            if (ls >= sz) {   /* the file ends with an EOL: close the index
                               * with the empty unterminated line */
                if (!idx_push(idx, base + ls, 0, BRD_EOL_NONE)) return false;
                break;
            }
        } else {
            i += 2;
        }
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

    const uint8_t *buf = f->raw_buf + f->bom_len;
    uint32_t       sz  = (uint32_t)(f->raw_size - f->bom_len);
    uint32_t       base = f->bom_len;

    bool ok;
    switch (f->encoding) {
    case BRD_ENC_UTF16_LE: ok = scan_lines_utf16(buf, sz, base, &idx, false); break;
    case BRD_ENC_UTF16_BE: ok = scan_lines_utf16(buf, sz, base, &idx, true);  break;
    default:               ok = scan_lines_8bit(buf, sz, base, &idx);         break;
    }

    if (!ok || idx.count == 0) {
        /* Empty input still yields one empty line. */
        if (!ok || !idx_push(&idx, base, 0, BRD_EOL_NONE)) {
            free(idx.lines);
            return false;
        }
    }

    f->raw_lines   = idx.lines;
    f->line_count  = idx.count;
    return true;
}

/* ── public API ────────────────────────────────────────────────────── */

BrdFile *brd_file_from_mem(uint8_t *raw_buf, size_t raw_size)
{
    BrdFile *f = (BrdFile *)calloc(1, sizeof(*f));
    if (!f) {
        brd_oom_report("malloc", "brd_file.from_mem", sizeof(*f), NULL);
        free(raw_buf);
        return NULL;
    }

    f->raw_buf  = raw_buf;   /* takes ownership */
    f->raw_size = raw_size;

    f->encoding  = detect_encoding(raw_buf, raw_size, &f->bom_len);
    f->is_binary = detect_binary(f->encoding, raw_buf, raw_size);

    if (!f->is_binary && !build_line_index(f)) {
        free(f->raw_lines);
        free(f->raw_buf);
        free(f);
        return NULL;
    }

    return f;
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
        default:               return "Unknown";
    }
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
