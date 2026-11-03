#include <stdlib.h>
#include <string.h>
#include "brd_save.h"
#include "brd_codepages.h"
#include "brd_oom.h"

static uint8_t *put_cp_utf16(uint8_t *d, uint32_t cp, bool be)
{
    if (cp < 0x10000) {
        if (be) { d[0] = (uint8_t)(cp >> 8); d[1] = (uint8_t)cp; }
        else    { d[0] = (uint8_t)cp; d[1] = (uint8_t)(cp >> 8); }
        return d + 2;
    }
    uint32_t c2 = cp - 0x10000;
    uint32_t hi = 0xD800 | (c2 >> 10);
    uint32_t lo = 0xDC00 | (c2 & 0x3FF);
    if (be) {
        d[0] = (uint8_t)(hi >> 8); d[1] = (uint8_t)hi;
        d[2] = (uint8_t)(lo >> 8); d[3] = (uint8_t)lo;
    } else {
        d[0] = (uint8_t)hi; d[1] = (uint8_t)(hi >> 8);
        d[2] = (uint8_t)lo; d[3] = (uint8_t)(lo >> 8);
    }
    return d + 4;
}

/* Terminator of line `row` under the options: a forced EOL applies to
 * every line but the last, whose own EOL is NONE by the document model;
 * as-is keeps whatever the line carries. */
static BrdEol line_term(BrdDoc *doc, int row, const BrdSaveOpts *o)
{
    BrdEol own = (BrdEol)brd_doc_line(doc, row)->eol;
    if (o->eol_override == BRD_EOL_NONE) return own;
    return row == doc->line_count - 1 ? BRD_EOL_NONE : o->eol_override;
}

/* Emit (dst != NULL) or just size (dst == NULL) the line's bytes plus
 * its terminator. One walk serves both; stats fill only in count mode
 * (the fill pass must not double-count, so it runs stats-free). */
static size_t emit_line(BrdDoc *doc, int row, const BrdSaveOpts *o,
                        bool raw_escapes, uint8_t *dst, BrdSaveStats *st)
{
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    size_t n = 0;

    BrdEol term = line_term(doc, row, o);

    bool u16_raw = raw_escapes
                && (o->encoding == BRD_ENC_UTF16_LE
                    || o->encoding == BRD_ENC_UTF16_BE);
    bool escape_pending = false;

    uint32_t off = 0;
    while (off < lb.len) {
        uint32_t seq = brd_sesc_seq_len(lb.ptr + off, lb.len - off);
        uint32_t cp = brd_sesc_cp_at(lb.ptr + off, seq);
        if (brd_sesc_is_escape_cp(cp)) {
            if (raw_escapes) {
                if (dst) dst[n] = BRD_ESC_BYTE(cp);
                if (st) st->has_escapes = true;
                if (u16_raw) escape_pending = !escape_pending;
                n += 1;
            } else if (o->encoding == BRD_ENC_UTF16_LE
                       || o->encoding == BRD_ENC_UTF16_BE) {
                if (st) st->escape_count++;
                if (dst) {
                    (void)put_cp_utf16(dst + n, '?',
                                       o->encoding == BRD_ENC_UTF16_BE);
                }
                n += 2;
            } else {
                if (st) st->escape_count++;
                if (dst) dst[n] = '?';
                n += 1;
            }
            off += seq;
            continue;
        }
        if (u16_raw && escape_pending) {
            if (st) st->odd_tail_shifted = true;
            escape_pending = false;
        }
        switch (o->encoding) {
        case BRD_ENC_UTF8:
            if (dst) memcpy(dst + n, lb.ptr + off, seq);
            n += seq;
            break;
        case BRD_ENC_UTF16_LE:
        case BRD_ENC_UTF16_BE:
            if (dst) {
                (void)put_cp_utf16(dst + n, cp,
                                   o->encoding == BRD_ENC_UTF16_BE);
            }
            n += cp < 0x10000 ? 2 : 4;
            break;
        default:
            {
                int byte = brd_cp_cp_to_byte(o->encoding, cp);
                if (byte < 0) {
                    byte = '?';
                    if (st) {
                        if (st->unrepr_row0 < 0) st->unrepr_row0 = row;
                        st->unrepr_count++;
                    }
                }
                if (dst) dst[n] = (uint8_t)byte;
                n += 1;
            }
            break;
        }
        off += seq;
    }

    if (term == BRD_EOL_NONE) return n;
    if (u16_raw && escape_pending && st) st->odd_tail_shifted = true;

    bool u16 = o->encoding == BRD_ENC_UTF16_LE
            || o->encoding == BRD_ENC_UTF16_BE;
    bool be = o->encoding == BRD_ENC_UTF16_BE;
    uint32_t units[2];
    int nu = 0;
    if (term == BRD_EOL_CR || term == BRD_EOL_CRLF) units[nu++] = 0x0D;
    if (term == BRD_EOL_LF || term == BRD_EOL_CRLF) units[nu++] = 0x0A;
    for (int k = 0; k < nu; k++) {
        if (dst) {
            if (u16) put_cp_utf16(dst + n, units[k], be);
            else dst[n] = (uint8_t)units[k];
        }
        n += u16 ? 2 : 1;
    }
    return n;
}

static bool is_utf16(BrdEncoding enc)
{
    return enc == BRD_ENC_UTF16_LE || enc == BRD_ENC_UTF16_BE;
}

static size_t emitted_cp_len(BrdEncoding enc, bool raw_escapes,
                             uint32_t cp, uint32_t seq)
{
    if (brd_sesc_is_escape_cp(cp)) {
        if (raw_escapes) return 1;
        return is_utf16(enc) ? 2u : 1u;
    }
    switch (enc) {
    case BRD_ENC_UTF8:
        return seq;
    case BRD_ENC_UTF16_LE:
    case BRD_ENC_UTF16_BE:
        return cp < 0x10000 ? 2u : 4u;
    default:
        return 1;
    }
}

static size_t eol_source_len(BrdEncoding enc, BrdEol eol)
{
    if (eol == BRD_EOL_NONE) return 0;
    size_t units = eol == BRD_EOL_CRLF ? 2u : 1u;
    return units * (is_utf16(enc) ? 2u : 1u);
}

static size_t bom_source_len(const BrdSaveOpts *o)
{
    if (!o->bom) return 0;
    if (o->encoding == BRD_ENC_UTF8) return 3;
    if (is_utf16(o->encoding)) return 2;
    return 0;
}

bool brd_doc_source_offsets(const BrdDoc *doc, const BrdSaveOpts *opts,
                            int row, uint32_t col, BrdSourceOffsets *out)
{
    if (!doc || !opts || !out || row < 0 || row >= doc->line_count)
        return false;

    BrdDoc *d = (BrdDoc *)doc;
    BrdEncoding src = d->file ? d->file->encoding : BRD_ENC_UTF8;
    bool raw_escapes = (opts->encoding == src);
    size_t pos = bom_source_len(opts);

    for (int r = 0; r < row; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(d, r);
        for (uint32_t off = 0; off < lb.len; ) {
            uint32_t seq = brd_sesc_seq_len(lb.ptr + off, lb.len - off);
            uint32_t cp = brd_sesc_cp_at(lb.ptr + off, seq);
            pos += emitted_cp_len(opts->encoding, raw_escapes, cp, seq);
            off += seq;
        }
        pos += eol_source_len(opts->encoding, line_term(d, r, opts));
    }

    out->line = pos;
    BrdLineBytes lb = brd_doc_line_bytes(d, row);
    if (col > lb.len) col = lb.len;
    for (uint32_t off = 0; off < col; ) {
        uint32_t seq = brd_sesc_seq_len(lb.ptr + off, lb.len - off);
        uint32_t cp = brd_sesc_cp_at(lb.ptr + off, seq);
        pos += emitted_cp_len(opts->encoding, raw_escapes, cp, seq);
        off += seq;
    }
    out->caret = pos;
    return true;
}

uint8_t *brd_doc_serialize(const BrdDoc *doc, const BrdSaveOpts *opts,
                           size_t *out_len, BrdSaveStats *stats)
{
    /* line views may fill the doc's scratch cache (const-in-name only) */
    BrdDoc *d = (BrdDoc *)doc;
    brd_doc_verify(d, "save");
    BrdSaveStats st = { .unrepr_row0 = -1 };

    BrdEncoding src = d->file ? d->file->encoding : BRD_ENC_UTF8;
    bool raw_escapes = (opts->encoding == src);

    size_t total = 0;
    if (opts->bom) total += opts->encoding == BRD_ENC_UTF8 ? 3 : 2;
    for (int r = 0; r < d->line_count; r++) {
        size_t part = emit_line(d, r, opts, raw_escapes, NULL, &st);
        if (part == (size_t)-1) {
            *out_len = 0;
            return NULL;
        }
        total += part;
    }
    if (stats) *stats = st;

    uint8_t *buf = (uint8_t *)malloc(total ? total : 1);
    if (!buf) {
        brd_oom_report("malloc", "brd_save.serialize",
                       total ? total : 1, NULL);
        *out_len = 0;
        return NULL;
    }

    size_t pos = 0;
    if (total) {
        if (opts->bom) {
            if (opts->encoding == BRD_ENC_UTF8) {
                buf[0] = 0xEF; buf[1] = 0xBB; buf[2] = 0xBF;
                pos = 3;
            } else if (opts->encoding == BRD_ENC_UTF16_LE) {
                buf[pos++] = 0xFF;
                buf[pos++] = 0xFE;
            } else if (opts->encoding == BRD_ENC_UTF16_BE) {
                buf[pos++] = 0xFE;
                buf[pos++] = 0xFF;
            }
        }
        for (int r = 0; r < d->line_count; r++) {
            size_t part = emit_line(d, r, opts, raw_escapes, buf + pos, NULL);
            if (part == (size_t)-1) {
                free(buf);
                *out_len = 0;
                return NULL;
            }
            pos += part;
        }
    }
    *out_len = pos;
    return buf;
}