#include <stdlib.h>
#include <string.h>
#include "brd_oom.h"
#include "brd_wtf8.h"
#include "brd_codepages.h"

/* ── walking internal bytes ─────────────────────────────────────────── */

uint32_t brd_wtf8_seq_len(const uint8_t *p, size_t avail)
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

uint32_t brd_wtf8_cp_at(const uint8_t *p, size_t avail)
{
    uint32_t n = brd_wtf8_seq_len(p, avail);
    uint32_t cp = (uint32_t)p[0];
    if (n >= 2) cp &= (uint32_t)(0xFF >> (n + 1));
    for (uint32_t i = 1; i < n; i++)
        cp = (cp << 6) | (p[i] & 0x3F);
    return cp;
}

size_t brd_wtf8_prev_off(const uint8_t *start, size_t off)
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

int brd_wtf8_put_cp(uint8_t *dst, uint32_t cp)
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

static void emit_escape(uint8_t **dst, uint8_t byte, uint32_t *count)
{
    uint32_t cp = BRD_ESC_CP(byte);
    (*dst)[0] = (uint8_t)(0xE0 | (cp >> 12));
    (*dst)[1] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
    (*dst)[2] = (uint8_t)(0x80 | (cp & 0x3F));
    *dst += 3;
    if (count) (*count)++;
}

/* ── decode: UTF-8 ──────────────────────────────────────────────────── */
/*
 * Strict UTF-8 validation: anything invalid — bad lead byte, truncated
 * sequence, bad continuation, overlong form, surrogate range (ED A0..BF
 * is exactly the WTF-8 form; treating it as valid would create codepoints
 * that collide with escapes), or above U+10FFFF — consumes ONLY the lead
 * byte as an escape and rescans from the next byte, so every subsequent
 * byte is judged independently. That per-byte fallback is what makes the
 * round-trip byte-exact for arbitrarily broken input.
 */
static size_t decode_utf8(const uint8_t *raw, size_t raw_len, uint8_t *dst,
                          uint32_t *count)
{
    const uint8_t *p = raw, *end = raw + raw_len;
    uint8_t *d = dst;

    while (p < end) {
        uint8_t b = p[0];
        if (b < 0x80) {
            *d++ = b;
            p++;
            continue;
        }

        uint32_t n;
        if      ((b & 0xE0) == 0xC0) n = 2;
        else if ((b & 0xF0) == 0xE0) n = 3;
        else if ((b & 0xF8) == 0xF0) n = 4;
        else { emit_escape(&d, b, count); p++; continue; }

        if ((size_t)(end - p) < n) { emit_escape(&d, b, count); p++; continue; }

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
                ok = false;                          /* surrogate = WTF-8 */
            else if (cp > 0x10FFFF)
                ok = false;
        }
        if (!ok) { emit_escape(&d, b, count); p++; continue; }

        memcpy(d, p, n);
        d += n;
        p += n;
    }
    return (size_t)(d - dst);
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

static size_t decode_utf16(const uint8_t *raw, size_t raw_len, bool be,
                           uint8_t *dst, uint32_t *count)
{
    const uint8_t *p = raw, *end = raw + raw_len;
    uint8_t *d = dst;

    while (p < end) {
        if (end - p < 2) {                     /* odd trailing byte */
            emit_escape(&d, p[0], count);
            p++;
            continue;
        }
        uint32_t u = unit_at(p, be);
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (end - p >= 4) {
                uint32_t u2 = unit_at(p + 2, be);
                if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                    uint32_t cp = 0x10000 + ((u - 0xD800) << 10) + (u2 - 0xDC00);
                    d += brd_wtf8_put_cp(d, cp);
                    p += 4;
                    continue;
                }
            }
            emit_escape(&d, p[0], count);      /* unpaired high surrogate */
            emit_escape(&d, p[1], count);
            p += 2;
            continue;
        }
        if (u >= 0xDC00 && u <= 0xDFFF) {      /* unpaired low surrogate */
            emit_escape(&d, p[0], count);
            emit_escape(&d, p[1], count);
            p += 2;
            continue;
        }
        d += brd_wtf8_put_cp(d, u);
        p += 2;
    }
    return (size_t)(d - dst);
}

/* ── decode: single-byte codepages ──────────────────────────────────── */
/*
 * Every byte maps through the codepage table; an undefined byte (cp1251
 * 0x98 is the only one) becomes an escape like any undecodable byte.
 */
static size_t decode_sbcs(BrdEncoding enc, const uint8_t *raw,
                          size_t raw_len, uint8_t *dst, uint32_t *count)
{
    const uint8_t *p = raw, *end = raw + raw_len;
    uint8_t *d = dst;

    while (p < end) {
        uint8_t b = *p++;
        if (b < 0x80) {
            *d++ = b;
            continue;
        }
        uint32_t cp = brd_cp_byte_to_cp(enc, b);
        if (!cp) {
            emit_escape(&d, b, count);
            continue;
        }
        d += brd_wtf8_put_cp(d, cp);
    }
    return (size_t)(d - dst);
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
        uint32_t n = brd_wtf8_seq_len(p, (size_t)(end - p));
        uint32_t cp = brd_wtf8_cp_at(p, n);
        if (brd_wtf8_is_escape_cp(cp)) {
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
        uint32_t n = brd_wtf8_seq_len(p, (size_t)(end - p));
        uint32_t cp = brd_wtf8_cp_at(p, n);
        if (brd_wtf8_is_escape_cp(cp)) {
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
        uint32_t n = brd_wtf8_seq_len(p, (size_t)(end - p));
        uint32_t cp = brd_wtf8_cp_at(p, n);
        if (brd_wtf8_is_escape_cp(cp)) {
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

uint8_t *brd_wtf8_decode(BrdEncoding enc, const uint8_t *raw,
                         size_t raw_len, size_t *out_len,
                         uint32_t *escape_count)
{
    *out_len = 0;
    if (escape_count) *escape_count = 0;
    if (!raw_len) {
        /* Empty span decodes to an empty owned buffer, not NULL, so the
         * caller does not need a separate empty case. */
        uint8_t *empty = (uint8_t *)malloc(1);
        if (!empty) brd_oom_report("malloc", "brd_wtf8.decode", 1, NULL);
        return empty;
    }
    if (!raw) return NULL;

    uint8_t *dst = (uint8_t *)malloc(BRD_WTF8_DEC_MAX(raw_len));
    if (!dst) {
        brd_oom_report("malloc", "brd_wtf8.decode",
                       BRD_WTF8_DEC_MAX(raw_len), NULL);
        return NULL;
    }

    size_t n;
    switch (enc) {
    case BRD_ENC_UTF8:
        n = decode_utf8(raw, raw_len, dst, escape_count);
        break;
    case BRD_ENC_UTF16_LE:
        n = decode_utf16(raw, raw_len, false, dst, escape_count);
        break;
    case BRD_ENC_UTF16_BE:
        n = decode_utf16(raw, raw_len, true, dst, escape_count);
        break;
    case BRD_ENC_CP1251:
    case BRD_ENC_CP866:
    case BRD_ENC_KOI8_R:
        n = decode_sbcs(enc, raw, raw_len, dst, escape_count);
        break;
    default:
        free(dst);
        return NULL;
    }

    *out_len = n;
    return dst;
}

uint8_t *brd_wtf8_encode(BrdEncoding enc, const uint8_t *text,
                         size_t len, size_t *out_len)
{
    *out_len = 0;
    uint8_t *dst = (uint8_t *)malloc(len ? BRD_WTF8_ENC_MAX(len) : 1);
    if (!dst) {
        brd_oom_report("malloc", "brd_wtf8.encode",
                       len ? BRD_WTF8_ENC_MAX(len) : 1, NULL);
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
