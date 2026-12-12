#include <stdlib.h>
#include <string.h>
#include "brd_alloc.h"
#include "brd_oom.h"
#include "brd_sesc.h"
#include "brd_codepages.h"

/* ── walking internal bytes ─────────────────────────────────────────── */

uint32_t brd_sesc_seq_len(const uint8_t *p, size_t avail)
{
    uint8_t b = p[0];
    uint32_t n;
    if (b < 0x80)  return 1;
    if ((b & 0xE0) == 0xC0) n = 2;
    else if ((b & 0xF0) == 0xE0) n = 3;
    else if ((b & 0xF8) == 0xF0) n = 4;
    else return 1;
    if (n > avail) return 1;
    for (uint32_t i = 1; i < n; i++)
        if ((p[i] & 0xC0) != 0x80) return 1;
    return n;
}

uint32_t brd_sesc_cp_at(const uint8_t *p, size_t avail)
{
    uint32_t n = brd_sesc_seq_len(p, avail);
    uint32_t cp = (uint32_t)p[0];
    if (n >= 2) cp &= (uint32_t)(0xFF >> (n + 1));
    for (uint32_t i = 1; i < n; i++)
        cp = (cp << 6) | (p[i] & 0x3F);
    return cp;
}

size_t brd_sesc_prev_off(const uint8_t *start, size_t off)
{
    if (off == 0) return 0;
    size_t i = off - 1;
    size_t back = 1;
    while (i > 0 && (start[i] & 0xC0) == 0x80 && back < 4) {
        i--;
        back++;
    }
    return i;
}

int brd_sesc_put_cp(uint8_t *dst, uint32_t cp)
{
    if (cp >= 0xD800 && cp <= 0xDFFF) return 0;
    if (cp > 0x10FFFF) return 0;
    if (cp < 0x80) {
        dst[0] = (uint8_t)cp;
        return 1;
    }
    if (cp < 0x800) {
        dst[0] = (uint8_t)(0xC0 | (cp >> 6));
        dst[1] = (uint8_t)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        dst[0] = (uint8_t)(0xE0 | (cp >> 12));
        dst[1] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
        dst[2] = (uint8_t)(0x80 | (cp & 0x3F));
        return 3;
    }
    dst[0] = (uint8_t)(0xF0 | (cp >> 18));
    dst[1] = (uint8_t)(0x80 | ((cp >> 12) & 0x3F));
    dst[2] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
    dst[3] = (uint8_t)(0x80 | (cp & 0x3F));
    return 4;
}

static bool emit_escape(uint8_t *dst, size_t cap, size_t *pos,
                        uint8_t byte, uint32_t *count)
{
    if (dst) {
        if (*pos + 3 > cap) return false;
        uint32_t cp = BRD_ESC_CP(byte);
        dst[*pos]     = (uint8_t)(0xE0 | (cp >> 12));
        dst[*pos + 1] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
        dst[*pos + 2] = (uint8_t)(0x80 | (cp & 0x3F));
    }
    *pos += 3;
    if (count) (*count)++;
    return true;
}

bool brd_sesc_audit(const uint8_t *p, size_t len, BrdTextAudit *out)
{
    BrdTextAudit a = { 0, (size_t)-1, 0, NULL };
    size_t i = 0;
    bool ok = true;

    if (!p && len) {
        a.bad_off = 0;
        a.why = "null text";
        ok = false;
        goto done;
    }

    while (i < len) {
        uint8_t b = p[i];
        if (b < 0x80) {
            i++;
            continue;
        }

        uint32_t n;
        if      ((b & 0xE0) == 0xC0) n = 2;
        else if ((b & 0xF0) == 0xE0) n = 3;
        else if ((b & 0xF8) == 0xF0) n = 4;
        else {
            a.bad_off = i; a.bad_byte = b; a.why = "bad lead byte";
            ok = false;
            break;
        }

        if (len - i < n) {
            a.bad_off = i; a.bad_byte = b; a.why = "truncated sequence";
            ok = false;
            break;
        }

        uint32_t cp = (uint32_t)(b & (0xFF >> (n + 1)));
        for (uint32_t k = 1; k < n; k++) {
            uint8_t cb = p[i + k];
            if ((cb & 0xC0) != 0x80) {
                a.bad_off = i; a.bad_byte = cb; a.why = "bad continuation";
                ok = false;
                break;
            }
            cp = (cp << 6) | (cb & 0x3F);
        }
        if (!ok) break;

        if ((n == 2 && cp < 0x80)  ||
            (n == 3 && cp < 0x800) ||
            (n == 4 && cp < 0x10000)) {
            a.bad_off = i; a.bad_byte = b; a.why = "overlong sequence";
            ok = false;
            break;
        }
        if (cp > 0x10FFFF) {
            a.bad_off = i; a.bad_byte = b; a.why = "out of range";
            ok = false;
            break;
        }
        if (cp >= 0xD800 && cp <= 0xDFFF) {
            if (cp >= 0xDC00 && cp <= 0xDCFF) {
                a.escapes++;
                i += n;
                continue;
            }
            a.bad_off = i;
            a.bad_byte = b;
            a.why = cp < 0xDC00 ? "high surrogate" : "low surrogate outside escape range";
            ok = false;
            break;
        }
        i += n;
    }

done:
    if (out) *out = a;
    return ok;
}

/* One step of external-text scanning: bytes consumed and whether the
 * sequence is a copyable scalar. Surrogate/escape sequences are consumed
 * whole but invalid; malformed bytes fall back to one byte per U+FFFD. */
uint32_t brd_sesc_utf8_next(const uint8_t *p, size_t avail, bool *valid)
{
    uint8_t b = p[0];
    *valid = false;
    if (b < 0x80) {
        *valid = true;
        return 1;
    }

    uint32_t n;
    if      ((b & 0xE0) == 0xC0) n = 2;
    else if ((b & 0xF0) == 0xE0) n = 3;
    else if ((b & 0xF8) == 0xF0) n = 4;
    else return 1;

    if (avail < n) return 1;

    uint32_t cp = (uint32_t)(b & (0xFF >> (n + 1)));
    for (uint32_t k = 1; k < n; k++) {
        uint8_t cb = p[k];
        if ((cb & 0xC0) != 0x80) return 1;
        cp = (cp << 6) | (cb & 0x3F);
    }

    if ((n == 2 && cp < 0x80)  ||
        (n == 3 && cp < 0x800) ||
        (n == 4 && cp < 0x10000) ||
        cp > 0x10FFFF)
        return 1;
    if (cp >= 0xD800 && cp <= 0xDFFF)
        return 3;                /* surrogate or escape-looking text */
    *valid = true;
    return n;
}

uint8_t *brd_sesc_sanitize_external(const uint8_t *src, size_t len,
                                    size_t *out_len)
{
    *out_len = 0;
    if (!src && len) return NULL;

    size_t need = 0, pos = 0;
    while (pos < len) {
        bool valid;
        uint32_t n = brd_sesc_utf8_next(src + pos, len - pos, &valid);
        need += valid ? n : 3;
        pos += n;
    }
    if (need > (size_t)-1 - 2) return NULL;

    uint8_t *dst = (uint8_t *)brd_malloc(need + 2);
    if (!dst) {
        brd_oom_report("malloc", "brd_sesc.sanitize", need + 2, NULL);
        return NULL;
    }

    size_t o = 0;
    pos = 0;
    while (pos < len) {
        bool valid;
        uint32_t n = brd_sesc_utf8_next(src + pos, len - pos, &valid);
        if (valid) {
            memcpy(dst + o, src + pos, n);
            o += n;
        } else {
            dst[o]     = 0xEF;
            dst[o + 1] = 0xBF;
            dst[o + 2] = 0xBD;   /* U+FFFD */
            o += 3;
        }
        pos += n;
    }
    dst[need]     = 0;
    dst[need + 1] = 0;
    *out_len = need;
    return dst;
}

uint8_t *brd_sesc_unescape_ui(const uint8_t *src, size_t len,
                              size_t *out_len)
{
    *out_len = 0;
    if (!src && len) return NULL;
    if (len && memchr(src, '\r', len)) return NULL;

    uint8_t *dst = (uint8_t *)brd_malloc(len + 2);
    if (!dst) {
        brd_oom_report("malloc", "brd_sesc.unescape_ui", len + 2, NULL);
        return NULL;
    }
    size_t o = 0;
    for (size_t i = 0; i < len; ) {
        if (src[i] == '\\' && i + 1 < len) {
            if (src[i + 1] == 'n') {
                dst[o++] = '\n';
                i += 2;
                continue;
            }
            if (src[i + 1] == '\\') {
                dst[o++] = '\\';
                i += 2;
                continue;
            }
        }
        dst[o++] = src[i++];
    }
    dst[o]     = 0;
    dst[o + 1] = 0;
    *out_len = o;
    return dst;
}

static uint32_t cp_utf8_len(uint32_t cp)
{
    if (cp < 0x80) return 1;
    if (cp < 0x800) return 2;
    if (cp < 0x10000) return 3;
    return 4;
}

static bool emit_cp(uint8_t *dst, size_t cap, size_t *pos, uint32_t cp)
{
    uint32_t n = cp_utf8_len(cp);
    if (dst) {
        if (*pos + n > cap) return false;
        brd_sesc_put_cp(dst + *pos, cp);
    }
    *pos += n;
    return true;
}

/* ── decode: UTF-8 ──────────────────────────────────────────────────── */
/*
 * Strict UTF-8 validation: anything invalid — bad lead byte, truncated
 * sequence, bad continuation, overlong form, surrogate range (ED A0..BF
 * is a surrogate form; treating it as valid would create codepoints
 * that collide with escapes), or above U+10FFFF — consumes ONLY the lead
 * byte as an escape and rescans from the next byte, so every subsequent
 * byte is judged independently. That per-byte fallback is what makes the
 * round-trip byte-exact for arbitrarily broken input.
 */
static bool decode_utf8(const uint8_t *raw, size_t raw_len,
                        uint8_t *dst, size_t cap,
                        uint32_t *count, size_t *out_len)
{
    const uint8_t *p = raw, *end = raw + raw_len;
    size_t pos = 0;

    while (p < end) {
        uint8_t b = p[0];
        if (b < 0x80) {
            if (dst) {
                if (pos + 1 > cap) return false;
                dst[pos] = b;
            }
            pos++;
            p++;
            continue;
        }

        uint32_t n;
        if      ((b & 0xE0) == 0xC0) n = 2;
        else if ((b & 0xF0) == 0xE0) n = 3;
        else if ((b & 0xF8) == 0xF0) n = 4;
        else {
            if (!emit_escape(dst, cap, &pos, b, count)) return false;
            p++;
            continue;
        }

        if ((size_t)(end - p) < n) {
            if (!emit_escape(dst, cap, &pos, b, count)) return false;
            p++;
            continue;
        }

        uint32_t cp = (uint32_t)(b & (0xFF >> (n + 1)));
        bool ok = true;
        for (uint32_t i = 1; i < n; i++) {
            uint8_t cb = p[i];
            if ((cb & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | (cb & 0x3F);
        }
        if (ok) {
            if ((n == 2 && cp < 0x80)  ||
                (n == 3 && cp < 0x800) ||
                (n == 4 && cp < 0x10000))
                ok = false;                          /* overlong */
            else if (cp >= 0xD800 && cp <= 0xDFFF)
                ok = false;                          /* surrogate */
            else if (cp > 0x10FFFF)
                ok = false;
        }
        if (!ok) {
            if (!emit_escape(dst, cap, &pos, b, count)) return false;
            p++;
            continue;
        }

        if (dst) {
            if (pos + n > cap) return false;
            memcpy(dst + pos, p, n);
        }
        pos += n;
        p += n;
    }
    *out_len = pos;
    return true;
}

/* ── decode: UTF-16 ─────────────────────────────────────────────────── */
/*
 * Valid units and surrogate pairs become codepoints. Everything broken
 * becomes per-BYTE escapes of the raw stream: an unpaired surrogate unit
 * (either half) and an odd trailing byte. A valid pair never splits.
 */
static uint32_t unit_at(const uint8_t *p, bool be)
{
    return be ? ((uint32_t)p[0] << 8) | p[1]
              : ((uint32_t)p[1] << 8) | p[0];
}

static bool decode_utf16(const uint8_t *raw, size_t raw_len, bool be,
                         uint8_t *dst, size_t cap,
                         uint32_t *count, size_t *out_len)
{
    const uint8_t *p = raw, *end = raw + raw_len;
    size_t pos = 0;

    while (p < end) {
        if (end - p < 2) {                     /* odd trailing byte */
            if (!emit_escape(dst, cap, &pos, p[0], count)) return false;
            p++;
            continue;
        }
        uint32_t u = unit_at(p, be);
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (end - p >= 4) {
                uint32_t u2 = unit_at(p + 2, be);
                if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                    uint32_t cp = 0x10000 + ((u - 0xD800) << 10) + (u2 - 0xDC00);
                    if (!emit_cp(dst, cap, &pos, cp)) return false;
                    p += 4;
                    continue;
                }
            }
            if (!emit_escape(dst, cap, &pos, p[0], count)) return false;
            if (!emit_escape(dst, cap, &pos, p[1], count)) return false;
            p += 2;
            continue;
        }
        if (u >= 0xDC00 && u <= 0xDFFF) {      /* unpaired low surrogate */
            if (!emit_escape(dst, cap, &pos, p[0], count)) return false;
            if (!emit_escape(dst, cap, &pos, p[1], count)) return false;
            p += 2;
            continue;
        }
        if (!emit_cp(dst, cap, &pos, u)) return false;
        p += 2;
    }
    *out_len = pos;
    return true;
}

/* ── decode: single-byte codepages ──────────────────────────────────── */
/*
 * Every byte maps through the codepage table; an undefined byte (cp1251
 * 0x98 is the only one) becomes an escape like any undecodable byte.
 */
static bool decode_sbcs(BrdEncoding enc, const uint8_t *raw,
                          size_t raw_len, uint8_t *dst, size_t cap,
                          uint32_t *count, size_t *out_len)
{
    const uint8_t *p = raw, *end = raw + raw_len;
    size_t pos = 0;

    while (p < end) {
        uint8_t b = *p++;
        if (b < 0x80) {
            if (dst) {
                if (pos + 1 > cap) return false;
                dst[pos] = b;
            }
            pos++;
            continue;
        }
        uint32_t cp = brd_cp_byte_to_cp(enc, b);
        if (!cp) {
            if (!emit_escape(dst, cap, &pos, b, count)) return false;
            continue;
        }
        if (!emit_cp(dst, cap, &pos, cp)) return false;
    }
    *out_len = pos;
    return true;
}

/* ── encode ─────────────────────────────────────────────────────────── */
/*
 * Universal: escape codepoint -> its single raw byte; real codepoint ->
 * the target encoding. For UTF-8 real codepoints copy through verbatim;
 * for UTF-16 they become units/pairs in the target byte order.
 */

static size_t encode_utf8(const uint8_t *text, size_t len, uint8_t *dst)
{
    const uint8_t *p = text, *end = text + len;
    uint8_t *d = dst;

    while (p < end) {
        uint32_t n = brd_sesc_seq_len(p, (size_t)(end - p));
        uint32_t cp = brd_sesc_cp_at(p, n);
        if (brd_sesc_is_escape_cp(cp)) {
            *d++ = BRD_ESC_BYTE(cp);
        } else {
            memcpy(d, p, n);
            d += n;
        }
        p += n;
    }
    return (size_t)(d - dst);
}

static size_t encode_utf16(const uint8_t *text, size_t len, uint8_t *dst,
                           bool be)
{
    const uint8_t *p = text, *end = text + len;
    uint8_t *d = dst;

    while (p < end) {
        uint32_t n = brd_sesc_seq_len(p, (size_t)(end - p));
        uint32_t cp = brd_sesc_cp_at(p, n);
        if (brd_sesc_is_escape_cp(cp)) {
            *d++ = BRD_ESC_BYTE(cp);
        } else if (cp < 0x10000) {
            if (be) { *d++ = (uint8_t)(cp >> 8); *d++ = (uint8_t)cp; }
            else    { *d++ = (uint8_t)cp; *d++ = (uint8_t)(cp >> 8); }
        } else {
            uint32_t c2 = cp - 0x10000;
            uint32_t hi = 0xD800 | (c2 >> 10);
            uint32_t lo = 0xDC00 | (c2 & 0x3FF);
            if (be) {
                *d++ = (uint8_t)(hi >> 8); *d++ = (uint8_t)hi;
                *d++ = (uint8_t)(lo >> 8); *d++ = (uint8_t)lo;
            } else {
                *d++ = (uint8_t)hi; *d++ = (uint8_t)(hi >> 8);
                *d++ = (uint8_t)lo; *d++ = (uint8_t)(lo >> 8);
            }
        }
        p += n;
    }
    return (size_t)(d - dst);
}

static size_t encode_sbcs(BrdEncoding enc, const uint8_t *text, size_t len,
                          uint8_t *dst)
{
    const uint8_t *p = text, *end = text + len;
    uint8_t *d = dst;

    while (p < end) {
        uint32_t n = brd_sesc_seq_len(p, (size_t)(end - p));
        uint32_t cp = brd_sesc_cp_at(p, n);
        if (brd_sesc_is_escape_cp(cp)) {
            *d++ = BRD_ESC_BYTE(cp);
        } else {
            int byte = brd_cp_cp_to_byte(enc, cp);
            *d++ = byte >= 0 ? (uint8_t)byte : '?';
        }
        p += n;
    }
    return (size_t)(d - dst);
}

/* ── public API ─────────────────────────────────────────────────────── */

uint8_t *brd_sesc_decode(BrdEncoding enc, const uint8_t *raw,
                         size_t raw_len, size_t *out_len,
                         uint32_t *escape_count)
{
    *out_len = 0;
    if (escape_count) *escape_count = 0;
    if (!raw_len) {
        /* Empty span decodes to an owned buffer with the two padding
         * bytes every internal line view expects. */
        uint8_t *empty = (uint8_t *)malloc(2);
        if (!empty) {
            brd_oom_report("malloc", "brd_sesc.decode", 2, NULL);
            return NULL;
        }
        empty[0] = empty[1] = 0;
        return empty;
    }
    if (!raw) return NULL;

    /* Pass 1: exact output size and escape count. */
    size_t need = 0;
    uint32_t escapes = 0;
    bool ok = false;
    switch (enc) {
    case BRD_ENC_UTF8:
        ok = decode_utf8(raw, raw_len, NULL, 0, &escapes, &need);
        break;
    case BRD_ENC_UTF16_LE:
        ok = decode_utf16(raw, raw_len, false, NULL, 0, &escapes, &need);
        break;
    case BRD_ENC_UTF16_BE:
        ok = decode_utf16(raw, raw_len, true, NULL, 0, &escapes, &need);
        break;
    case BRD_ENC_CP1251:
    case BRD_ENC_CP866:
    case BRD_ENC_KOI8_R:
        ok = decode_sbcs(enc, raw, raw_len, NULL, 0, &escapes, &need);
        break;
    default:
        return NULL;
    }
    if (!ok || need > (size_t)-1 - 2) return NULL;

    /* Pass 2: write into an exact allocation; the two padding bytes are
     * part of the internal line-view contract. */
    size_t cap = need + 2;
    uint8_t *dst = (uint8_t *)malloc(cap);
    if (!dst) {
        brd_oom_report("malloc", "brd_sesc.decode", cap, NULL);
        return NULL;
    }

    size_t wrote = 0;
    uint32_t escapes2 = 0;
    switch (enc) {
    case BRD_ENC_UTF8:
        ok = decode_utf8(raw, raw_len, dst, need, &escapes2, &wrote);
        break;
    case BRD_ENC_UTF16_LE:
        ok = decode_utf16(raw, raw_len, false, dst, need, &escapes2, &wrote);
        break;
    case BRD_ENC_UTF16_BE:
        ok = decode_utf16(raw, raw_len, true, dst, need, &escapes2, &wrote);
        break;
    case BRD_ENC_CP1251:
    case BRD_ENC_CP866:
    case BRD_ENC_KOI8_R:
        ok = decode_sbcs(enc, raw, raw_len, dst, need, &escapes2, &wrote);
        break;
    default:
        ok = false;
        break;
    }
    if (!ok || wrote != need || escapes2 != escapes) {
        free(dst);
        return NULL;
    }
    dst[need]     = 0;
    dst[need + 1] = 0;

    *out_len = need;
    if (escape_count) *escape_count = escapes;
    return dst;
}

uint8_t *brd_sesc_encode(BrdEncoding enc, const uint8_t *text,
                         size_t len, size_t *out_len)
{
    *out_len = 0;
    uint8_t *dst = (uint8_t *)malloc(len ? BRD_SESC_ENC_MAX(len) : 1);
    if (!dst) {
        brd_oom_report("malloc", "brd_sesc.encode",
                       len ? BRD_SESC_ENC_MAX(len) : 1, NULL);
        return NULL;
    }

    size_t n;
    switch (enc) {
    case BRD_ENC_UTF8:
        n = encode_utf8(text, len, dst);
        break;
    case BRD_ENC_UTF16_LE:
        n = encode_utf16(text, len, dst, false);
        break;
    case BRD_ENC_UTF16_BE:
        n = encode_utf16(text, len, dst, true);
        break;
    case BRD_ENC_CP1251:
    case BRD_ENC_CP866:
    case BRD_ENC_KOI8_R:
        n = encode_sbcs(enc, text, len, dst);
        break;
    default:
        free(dst);
        return NULL;
    }

    *out_len = n;
    return dst;
}

static size_t source_cp_len(BrdEncoding enc, uint32_t cp, uint32_t seq)
{
    if (brd_sesc_is_escape_cp(cp)) return 1;
    switch (enc) {
    case BRD_ENC_UTF8:
        return seq;
    case BRD_ENC_UTF16_LE:
    case BRD_ENC_UTF16_BE:
        return cp < 0x10000 ? 2u : 4u;
    case BRD_ENC_CP1251:
    case BRD_ENC_CP866:
    case BRD_ENC_KOI8_R:
        return 1;
    default:
        return 0;
    }
}

size_t brd_sesc_source_len(BrdEncoding enc, const uint8_t *text, size_t len)
{
    if (!text || !len) return 0;
    size_t total = 0;
    for (size_t off = 0; off < len; ) {
        uint32_t n = brd_sesc_seq_len(text + off, len - off);
        uint32_t cp = brd_sesc_cp_at(text + off, n);
        total += source_cp_len(enc, cp, n);
        off += n;
    }
    return total;
}

bool brd_sesc_source_to_text(BrdEncoding enc, const uint8_t *text, size_t len,
                             size_t src_off, size_t *out_text_off)
{
    if (!out_text_off) return false;
    *out_text_off = 0;
    if (!text || !len) return true;

    size_t acc = 0;
    for (size_t off = 0; off < len; ) {
        uint32_t n = brd_sesc_seq_len(text + off, len - off);
        uint32_t cp = brd_sesc_cp_at(text + off, n);
        size_t sl = source_cp_len(enc, cp, n);
        if (!sl) return false;
        if (src_off < acc + sl) {
            *out_text_off = off;
            return true;
        }
        acc += sl;
        off += n;
    }
    *out_text_off = len;
    return true;
}
