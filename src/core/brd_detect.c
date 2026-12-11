#include "brd_detect.h"
#include "brd_codepages.h"

/*
 * Borrowed ideas, in their distilled form:
 *   uchardet's nsSBCharSetProber — table lookup to a codepoint, then a
 *   language model; here three fixed candidates score the same bytes in
 *   one pass, with letter frequencies instead of a bigram matrix.
 *   compact_enc_det — BOM first (in brd_file), valid multibyte runs are
 *   strong positive evidence while stray broken bytes are weak negative
 *   evidence, and a file-type hint as the context tie-breaker.
 */

/* UTF-8 weights: valid multibyte sequences against high-byte mass. */
#define BRD_DETECT_UTF8_MB_NUM   1
#define BRD_DETECT_UTF8_MB_DEN   2   /* mb*NUM >= h*DEN, i.e. mb >= h/2 */
#define BRD_DETECT_UTF8_BAD_DEN  20  /* bad*DEN <= h, i.e. bad <= h/20 */

/* UTF-16 without BOM: one byte-parity row is zero-heavy, the other is
 * nearly zero-free (raw logs, old exports: ASCII units + 00 half). */
#define BRD_DETECT_UTF16_ZERO_NUM      25
#define BRD_DETECT_UTF16_ZERO_DEN     100
#define BRD_DETECT_UTF16_CLEAN_DEN     64

/* Single-byte scoring: the winner must lead the runner-up by at least
 * 3% of its own score, otherwise the two split a tie. */
#define BRD_DETECT_SBCS_MARGIN_DEN     100
#define BRD_DETECT_SBCS_MARGIN_NUM       3

/* Russian letter frequency (relative weight x10), indexed by cp-0x410.
 * Uppercase positions carry the weight of their lowercase pairs; the
 * table is in the standard 32-letter order (a..ya, without yo). */
static const uint16_t k_ru_freq[32] = {
    85, 15, 44, 16, 29, 85,  8, 16, 75, 10, 35, 42, 32, 65, 110, 28,
    46, 56, 63, 26,  2,  9,  4, 14,  6,  3,  1, 19, 17,  3,  6, 22,
};

static uint16_t cp_weight(uint32_t cp)
{
    if (cp >= 0x2500 && cp <= 0x25FF) return 40;          /* box drawing */
    if (cp == 0x0401 || cp == 0x0451) return 2;           /* YO, upper/lower */
    if (cp >= 0x0410 && cp <= 0x044F)
        return k_ru_freq[(cp - 0x0410) & 31];   /* case-insensitive table */
    if ((cp >= 0x0402 && cp <= 0x045F) || cp == 0x0490
        || cp == 0x0491)
        return 1;                                         /* other Cyrillic */
    switch (cp) {                                         /* typography */
    case 0x2013: case 0x2014: case 0x2018: case 0x2019:
    case 0x201A: case 0x201C: case 0x201D: case 0x201E:
    case 0x2022: case 0x2026: case 0x2039: case 0x203A:
    case 0x2030: case 0x2122: case 0x20AC: case 0x00AB:
    case 0x00BB:
        return 25;
    default:
        return 0;
    }
}

/* UTF-8 pass: h = bytes >= 0x80, mb = valid multi-byte sequences, bad =
 * bytes breaking the structure. A sequence running past the slice end is
 * neither (the break may just be the cut); a broken lead consumes only
 * itself, so the continuation bytes are judged independently. */
static void utf8_pass(const uint8_t *raw, size_t n,
                      size_t *h_out, size_t *mb_out, size_t *bad_out)
{
    size_t h = 0, mb = 0, bad = 0;
    size_t i = 0;
    while (i < n) {
        uint8_t b = raw[i];
        if (b < 0x80) { i++; continue; }
        h++;
        uint32_t seq;
        if      ((b & 0xE0) == 0xC0) seq = 2;
        else if ((b & 0xF0) == 0xE0) seq = 3;
        else if ((b & 0xF8) == 0xF0) seq = 4;
        else { bad++; i++; continue; }

        if (n - i < seq) break;   /* open sequence at the cut */

        uint32_t cp = (uint32_t)(b & (0xFF >> (seq + 1)));
        bool ok = true;
        for (uint32_t k = 1; k < seq; k++) {
            uint8_t cb = raw[i + k];
            if ((cb & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | (cb & 0x3F);
        }
        if (ok) {
            if ((seq == 2 && cp < 0x80) ||
                (seq == 3 && cp < 0x800) ||
                (seq == 4 && cp < 0x10000))
                ok = false;                               /* overlong */
            else if (cp >= 0xD800 && cp <= 0xDFFF)
                ok = false;                               /* surrogate form */
            else if (cp > 0x10FFFF)
                ok = false;
        }
        if (ok) { mb++; i += seq; continue; }
        bad++;
        i++;
    }
    *h_out = h; *mb_out = mb; *bad_out = bad;
}

/* ASCII bytes are identical in every 8-bit encoding, so the content
 * carries no evidence; the file type decides. */
static BrdEncoding no_evidence_enc(BrdEncHint hint)
{
    return hint == BRD_HINT_CP866 ? BRD_ENC_CP866 : BRD_ENC_UTF8;
}

static BrdEncoding sbcs_winner(int64_t s1251, int64_t s866, int64_t skoi8,
                               BrdEncHint hint)
{
    int64_t best, second;
    BrdEncoding bec;
    if (s1251 >= s866 && s1251 >= skoi8) {
        best = s1251; second = s866 > skoi8 ? s866 : skoi8;
        bec = BRD_ENC_CP1251;
    } else if (s866 >= s1251 && s866 >= skoi8) {
        best = s866; second = s1251 > skoi8 ? s1251 : skoi8;
        bec = BRD_ENC_CP866;
    } else {
        best = skoi8; second = s1251 > s866 ? s1251 : s866;
        bec = BRD_ENC_KOI8_R;
    }
    if (best > 0 && (best - second) * BRD_DETECT_SBCS_MARGIN_DEN
                    >= best * BRD_DETECT_SBCS_MARGIN_NUM)
        return bec;
    return hint == BRD_HINT_CP866 ? BRD_ENC_CP866 : BRD_ENC_CP1251;
}

/* UTF-16 without BOM in Cyrillic: units are 0x04xx or ASCII, so no NUL
 * half exists and the zero-parity test above never fires. Decode both
 * parities and accept a wholly text-like stream with a Cyrillic share;
 * pairs of single-byte Cyrillic bytes land in PUA/Hangul/surrogate
 * ranges and fail the whitelist. */
static bool utf16_cyr_text(const uint8_t *raw, size_t pairs, bool le)
{
    size_t cyr = 0;
    for (size_t p = 0; p < pairs; p++) {
        uint32_t u = le
            ? (uint32_t)raw[2 * p] | ((uint32_t)raw[2 * p + 1] << 8)
            : ((uint32_t)raw[2 * p] << 8) | (uint32_t)raw[2 * p + 1];
        if (u >= 0xD800 && u <= 0xDBFF && p + 1 < pairs) {
            uint32_t lo = le
                ? (uint32_t)raw[2 * p + 2] | ((uint32_t)raw[2 * p + 3] << 8)
                : ((uint32_t)raw[2 * p + 2] << 8) | (uint32_t)raw[2 * p + 3];
            if (lo >= 0xDC00 && lo <= 0xDFFF) { p++; continue; }
        }
        if (u >= 0x0400 && u <= 0x04FF) { cyr++; continue; }
        if (u == '\t' || u == '\r' || u == '\n') continue;
        if (u >= 0x20 && u <= 0x7E) continue;
        if (u >= 0x00A0 && u <= 0x00FF) continue;
        if (u >= 0x2010 && u <= 0x203A) continue;
        if (u == 0x2116 || u == 0x2122 || u == 0x20AC) continue;
        if (u >= 0x2500 && u <= 0x259F) continue;
        return false;
    }
    return cyr > 0 && cyr * 8 >= pairs;
}

BrdEncoding brd_detect_no_bom(const uint8_t *raw, size_t len, BrdEncHint hint)
{
    if (!raw || len == 0) return no_evidence_enc(hint);
    if (len > BRD_DETECT_SLICE) len = BRD_DETECT_SLICE;

    /* UTF-16 without BOM: one parity row zero-heavy, the other clean. */
    {
        size_t pairs = len / 2;
        if (pairs > 0) {
            size_t ze = 0, zo = 0;
            for (size_t p = 0; p < pairs; p++) {
                if (raw[2 * p] == 0) ze++;
                if (raw[2 * p + 1] == 0) zo++;
            }
            if (zo * BRD_DETECT_UTF16_ZERO_DEN
                    >= pairs * BRD_DETECT_UTF16_ZERO_NUM
                && ze * BRD_DETECT_UTF16_CLEAN_DEN <= pairs)
                return BRD_ENC_UTF16_LE;   /* 'a'=61 00: zeros on odd */
            if (ze * BRD_DETECT_UTF16_ZERO_DEN
                    >= pairs * BRD_DETECT_UTF16_ZERO_NUM
                && zo * BRD_DETECT_UTF16_CLEAN_DEN <= pairs)
                return BRD_ENC_UTF16_BE;
        }
    }

    /* UTF-16 without BOM, Cyrillic units: the zero half is absent. */
    {
        size_t pairs = len / 2;
        if (pairs >= 4) {
            bool le = utf16_cyr_text(raw, pairs, true);
            bool be = utf16_cyr_text(raw, pairs, false);
            if (le != be) return le ? BRD_ENC_UTF16_LE : BRD_ENC_UTF16_BE;
        }
    }

    /* UTF-8 by weights; pure ASCII is left to the file type. */
    {
        size_t h, mb, bad;
        utf8_pass(raw, len, &h, &mb, &bad);
        if (h == 0) return no_evidence_enc(hint);
        if (bad == 0) return BRD_ENC_UTF8;
        if (mb * BRD_DETECT_UTF8_MB_DEN >= h * BRD_DETECT_UTF8_MB_NUM
            && bad * BRD_DETECT_UTF8_BAD_DEN <= h)
            return BRD_ENC_UTF8;
    }

    /* Single-byte scoring: the same bytes through three tables. */
    int64_t s1251 = 0, s866 = 0, skoi8 = 0;
    for (size_t i = 0; i < len; i++) {
        uint8_t b = raw[i];
        if (b < 0x80) continue;
        s1251 += cp_weight(brd_cp_byte_to_cp(BRD_ENC_CP1251, b));
        s866 += cp_weight(brd_cp_byte_to_cp(BRD_ENC_CP866, b));
        skoi8 += cp_weight(brd_cp_byte_to_cp(BRD_ENC_KOI8_R, b));
    }
    return sbcs_winner(s1251, s866, skoi8, hint);
}