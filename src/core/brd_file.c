#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "brd_oom.h"
#include "brd_file.h"
#include "brd_sesc.h"

/* ── encoding / BOM detection ─────────────────────────────────────── */

BrdEncoding brd_file_detect_bom(const uint8_t *buf, size_t size,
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

/* UTF-16 text and binary both contain NUL halves or exotic units, so the
 * raw NUL heuristic cannot be used. Judge the decoded text instead: real
 * U+0000 bytes, controls outside common whitespace, and a substantial
 * run of escapes all point at binary content. Thresholds are tuned on
 * synthetic text/binary pairs; a single broken byte stays non-binary. */
#define BRD_BIN16_ESCAPE_MIN 8u    /* absolute floor, escapes           */
#define BRD_BIN16_ESCAPE_DEN 30u   /* escape bytes >= 1/DEN of the body */
#define BRD_BIN16_CTRL_DEN   5u    /* control bytes >= 1/DEN of scan    */

static bool detect_binary_utf16(const uint8_t *text, size_t len,
                                uint32_t escape_count)
{
    size_t scan = len < BRD_BINARY_SCAN_SZ ? len : BRD_BINARY_SCAN_SZ;
    if (detect_binary(BRD_ENC_UTF8, text, scan)) return true;

    size_t ctrl = 0;
    for (size_t i = 0; i < scan; i++) {
        uint8_t b = text[i];
        if (b < 0x20 && b != '\t' && b != '\r' && b != '\n') ctrl++;
    }
    if (scan && ctrl * BRD_BIN16_CTRL_DEN >= scan) return true;
    if (escape_count >= BRD_BIN16_ESCAPE_MIN
        && (size_t)escape_count * BRD_BIN16_ESCAPE_DEN >= len)
        return true;
    return false;
}

/* ── line index ────────────────────────────────────────────────────── */

typedef struct {
    BrdFileLine *lines;
    int         count;
    int         cap;
} LineIdx;

static bool idx_push(LineIdx *idx, uint32_t off, uint32_t len, BrdEol eol)
{
    if (idx->count == idx->cap) {
        idx->cap *= 2;
        BrdFileLine *r = (BrdFileLine *)realloc(
            idx->lines, (size_t)idx->cap * sizeof(BrdFileLine));
        if (!r) {
            brd_oom_report("malloc", "brd_file.idx_push",
                           (size_t)idx->cap * sizeof(BrdFileLine), NULL);
            return false;
        }
        idx->lines = r;
    }
    idx->lines[idx->count++] = (BrdFileLine){ .off = off, .len = len, .eol = eol };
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
    idx.lines = (BrdFileLine *)malloc((size_t)idx.cap * sizeof(BrdFileLine));
    if (!idx.lines) {
        brd_oom_report("malloc", "brd_file.line_index",
                       (size_t)idx.cap * sizeof(BrdFileLine), NULL);
        return false;
    }

    bool ok = scan_lines_8bit(f->text_buf, (uint32_t)f->text_len, 0, &idx);

    if (!ok || idx.count == 0) {
        /* Empty input still yields one empty line. */
        if (!ok || !idx_push(&idx, 0, 0, BRD_EOL_NONE)) {
            free(idx.lines);
            return false;
        }
    }

    f->line_index   = idx.lines;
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

    f->text_buf  = raw_buf;   /* takes ownership */
    f->text_len = raw_size;
    f->encoding = enc;
    f->bom_len  = bom_len;
    size_t body_size = raw_size - bom_len;
    bool utf16 = enc == BRD_ENC_UTF16_LE || enc == BRD_ENC_UTF16_BE;
    f->odd_tail = utf16 && (body_size & 1) != 0;
    f->is_binary = utf16 ? false : detect_binary(enc, raw_buf, raw_size);

    /* raw_buf becomes the internal text: one whole-file decode into
     * UTF-8 + byte escapes (a BOM is stripped when bom_len says so).
     * Every reader — renderer, edits, save — sees internal bytes. */
    size_t dec_len = 0;
    uint32_t escapes = 0;
    uint8_t *dec = brd_sesc_decode(enc, raw_buf + bom_len, body_size,
                                   &dec_len, &escapes);
#ifdef _DEBUG
    if (dec) {
        BrdTextAudit audit;
        if (!brd_sesc_audit(dec, dec_len, &audit)) {
            fprintf(stderr, "bred4: decoder produced invalid text: %s at %zu\n",
                    audit.why ? audit.why : "?", audit.bad_off);
            abort();
        }
    }
    /* Byte-exact proof for every encoding; skip only huge debug loads. */
    if (dec && body_size <= (16u << 20)) {
        size_t back_len = 0;
        uint8_t *back = brd_sesc_encode(enc, dec, dec_len, &back_len);
        if (!back || back_len != body_size
            || (body_size && memcmp(back, raw_buf + bom_len, body_size) != 0)) {
            fprintf(stderr, "bred4: decode round-trip failed (enc %d, %zu bytes)\n",
                    (int)enc, body_size);
            abort();
        }
        free(back);
    }
#endif
    free(raw_buf);
    if (!dec) {
        free(f);
        return NULL;
    }
    f->text_buf  = dec;
    f->text_len = dec_len;
    f->escape_count = escapes;
    if (utf16) f->is_binary = detect_binary_utf16(dec, dec_len, escapes);

    /* a binary file still gets its line index: it opens as text (NULs
     * become <xx> escapes, byte-exact round-trip) with a warning toast */
    if (!build_line_index(f)) {
        free(f->line_index);
        free(f->text_buf);
        free(f);
        return NULL;
    }
    return f;
}

BrdFile *brd_file_from_mem_enc(uint8_t *raw_buf, size_t raw_size,
                               BrdEncoding enc_no_bom)
{
    uint8_t bom_len = 0;
    BrdEncoding enc = brd_file_detect_bom(raw_buf, raw_size, &bom_len);
    if (!bom_len) enc = enc_no_bom;
    return file_from_decoded(raw_buf, raw_size, enc, bom_len);
}

BrdFile *brd_file_from_mem_force(uint8_t *raw_buf, size_t raw_size,
                                 BrdEncoding enc)
{
    /* explicit user choice: a BOM matching enc is still a BOM (consume
     * it); a foreign one is plain data for enc */
    uint8_t bom_len = 0;
    BrdEncoding det = brd_file_detect_bom(raw_buf, raw_size, &bom_len);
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
    free(file->line_index);
    free(file->text_buf);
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

size_t brd_enc_count(void)
{
    const BrdEncoding *list;
    size_t n = 0;
    brd_enc_list(&list, &n);
    return n;
}

bool brd_enc_is_valid(int enc)
{
    const BrdEncoding *list;
    size_t n = 0;
    brd_enc_list(&list, &n);
    for (size_t i = 0; i < n; i++)
        if ((int)list[i] == enc) return true;
    return false;
}

size_t brd_file_slice_complete_len(BrdEncoding enc, const uint8_t *raw,
                                   size_t len)
{
    if (!raw || !len) return 0;

    if (enc == BRD_ENC_UTF16_LE || enc == BRD_ENC_UTF16_BE) {
        if (len & 1) len--;
        if (len >= 2) {
            uint32_t u = enc == BRD_ENC_UTF16_BE
                ? ((uint32_t)raw[len - 2] << 8) | raw[len - 1]
                : ((uint32_t)raw[len - 1] << 8) | raw[len - 2];
            if (u >= 0xD800 && u <= 0xDBFF) len -= 2;
        }
        return len;
    }
    if (enc != BRD_ENC_UTF8) return len;

    size_t i = 0;
    while (i < len) {
        uint8_t b = raw[i];
        size_t need;
        if (b < 0x80) need = 1;
        else if ((b & 0xE0) == 0xC0) need = 2;
        else if ((b & 0xF0) == 0xE0) need = 3;
        else if ((b & 0xF8) == 0xF0) need = 4;
        else { i++; continue; }

        if (i + need > len) {
            bool cut = true;
            for (size_t k = 1; i + k < len; k++) {
                if ((raw[i + k] & 0xC0) != 0x80) {
                    cut = false;
                    break;
                }
            }
            if (cut) return i;
            i++;
            continue;
        }
        bool ok = true;
        for (size_t k = 1; k < need; k++) {
            if ((raw[i + k] & 0xC0) != 0x80) {
                ok = false;
                break;
            }
        }
        i += ok ? need : 1;
    }
    return len;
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

static int line_of_internal(const BrdFile *f, size_t off)
{
    int lo = 0, hi = f->line_count - 1;
    while (lo < hi) {
        int mid = lo + (hi - lo + 1) / 2;
        if ((size_t)f->line_index[mid].off <= off) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

static bool source_internal_off(const BrdFile *f, size_t src_off,
                                size_t *out_internal)
{
    if (!f || !f->line_index || f->line_count <= 0 || !out_internal)
        return false;
    if (src_off < f->bom_len) {
        *out_internal = 0;
        return true;
    }
    return brd_sesc_source_to_text(f->encoding, f->text_buf, f->text_len,
                                   src_off - f->bom_len, out_internal);
}

bool brd_file_source_point(const BrdFile *f, size_t src_off,
                           int *out_line, uint32_t *out_col,
                           bool *out_at_content_end)
{
    size_t internal = 0;
    if (!out_line || !out_col || !source_internal_off(f, src_off, &internal))
        return false;

    int r = line_of_internal(f, internal);
    const BrdFileLine *ln = &f->line_index[r];
    size_t end = (size_t)ln->off + (size_t)ln->len;
    *out_line = r;
    if (internal <= end) {
        *out_col = (uint32_t)(internal - ln->off);
        if (out_at_content_end) *out_at_content_end = internal == end;
    } else {
        *out_col = ln->len;
        if (out_at_content_end) *out_at_content_end = true;
    }
    return true;
}

bool brd_file_source_line_start(const BrdFile *f, size_t src_off,
                                int *out_line)
{
    size_t internal = 0;
    if (!out_line || !source_internal_off(f, src_off, &internal))
        return false;

    int r = line_of_internal(f, internal);
    size_t end = (size_t)f->line_index[r].off + (size_t)f->line_index[r].len;
    if (internal > end && r + 1 < f->line_count) r++;
    *out_line = r;
    return true;
}
