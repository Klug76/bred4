/*
 * tests/test_brd_wtf8.c — internal codec tests.
 *
 * The load-bearing property is BYTE-EXACT round-trip: decode followed by
 * encode must reproduce the input bytes for arbitrary broken input —
 * invalid UTF-8 sequences (including WTF-8 surrogate forms), unpaired
 * UTF-16 surrogate units, odd UTF-16 tails. That is what makes faithful
 * save structural instead of a special case.
 */

#include "utest.h"
#include "core/brd_wtf8.h"
#include <string.h>
#include <stdlib.h>

/* ── helpers ─────────────────────────────────────────────────────────── */

static bool dec_roundtrip_utf8(const uint8_t *raw, size_t n)
{
    size_t dl = 1;
    uint8_t *d = brd_wtf8_decode(BRD_ENC_UTF8, raw, n, &dl, NULL);
    if (!d && n > 0) return false;
    size_t el = 1;
    uint8_t *e = brd_wtf8_encode(BRD_ENC_UTF8, d, dl, &el);
    free(d);
    if (!e) return false;
    bool ok = (el == n) && (n == 0 || memcmp(e, raw, n) == 0);
    free(e);
    return ok;
}

static bool dec_roundtrip_utf16(const uint8_t *raw, size_t n, bool be)
{
    size_t dl = 1;
    uint8_t *d = brd_wtf8_decode(be ? BRD_ENC_UTF16_BE : BRD_ENC_UTF16_LE,
                                 raw, n, &dl, NULL);
    if (!d && n > 0) return false;
    size_t el = 1;
    uint8_t *e = brd_wtf8_encode(be ? BRD_ENC_UTF16_BE : BRD_ENC_UTF16_LE,
                                 d, dl, &el);
    free(d);
    if (!e) return false;
    bool ok = (el == n) && (n == 0 || memcmp(e, raw, n) == 0);
    free(e);
    return ok;
}

static size_t decode_to(BrdEncoding enc, const uint8_t *raw, size_t n,
                        uint8_t *out, size_t out_cap)
{
    size_t dl = 0;
    uint8_t *d = brd_wtf8_decode(enc, raw, n, &dl, NULL);
    if (!d) return (size_t)-1;
    if (dl > out_cap) { free(d); return (size_t)-1; }
    memcpy(out, d, dl);
    free(d);
    return dl;
}

/* ══════════════════════════════════════════════════════════════════════
 * UTF-8 decode
 * ══════════════════════════════════════════════════════════════════════ */

UTEST(wtf8, AsciiPassthrough)
{
    const uint8_t raw[] = "hello world";
    uint8_t out[64];
    size_t n = decode_to(BRD_ENC_UTF8, raw, 11, out, sizeof out);
    ASSERT_EQ(11u, n);
    ASSERT_EQ(0, memcmp(out, raw, 11));
}

UTEST(wtf8, ValidUtf8Passthrough)
{
    /* Cyrillic + CJK + emoji: valid sequences must copy verbatim. */
    const uint8_t raw[] = "\xd0\xbf\xd1\x80\xe4\xb8\xad\xf0\x9f\x98\x80";
    uint8_t out[64];
    size_t n = decode_to(BRD_ENC_UTF8, raw, sizeof(raw) - 1, out, sizeof out);
    ASSERT_EQ(sizeof(raw) - 1, n);
    ASSERT_EQ(0, memcmp(out, raw, sizeof(raw) - 1));
}

UTEST(wtf8, SingleInvalidByteBecomesEscape)
{
    const uint8_t raw[] = { 'a', 0x80, 'b' };
    uint8_t out[16];
    size_t n = decode_to(BRD_ENC_UTF8, raw, 3, out, sizeof out);
    /* escape U+DC80 = ED B2 80 */
    const uint8_t want[] = { 'a', 0xED, 0xB2, 0x80, 'b' };
    ASSERT_EQ(5u, n);
    ASSERT_EQ(0, memcmp(out, want, 5));
}

UTEST(wtf8, SurrogateSequenceIsInvalidUtf8)
{
    /* ED B2 80 is the WTF-8 form of U+DC80 — invalid in strict UTF-8, so
     * it decodes per-byte into three escapes and re-encodes to the same
     * three bytes. Treating it as a codepoint would collide with the
     * escape space. */
    const uint8_t raw[] = { 0xED, 0xB2, 0x80 };
    uint8_t out[16];
    size_t n = decode_to(BRD_ENC_UTF8, raw, 3, out, sizeof out);
    ASSERT_EQ(9u, n);
    ASSERT_EQ(0xDCEDu, brd_wtf8_cp_at(out, n));
    ASSERT_EQ(0xDCB2u, brd_wtf8_cp_at(out + 3, n - 3));
    ASSERT_EQ(0xDC80u, brd_wtf8_cp_at(out + 6, n - 6));
}

UTEST(wtf8, OverlongFormIsInvalid)
{
    const uint8_t raw[] = { 0xC0, 0x80, 'a' };   /* overlong NUL */
    uint8_t out[16];
    size_t n = decode_to(BRD_ENC_UTF8, raw, 3, out, sizeof out);
    const uint8_t want[] = { 0xED, 0xB3, 0x80,   /* escape 0xC0 -> U+DCC0 */
                             0xED, 0xB2, 0x80,   /* escape 0x80 -> U+DC80 */
                             'a' };
    ASSERT_EQ(7u, n);
    ASSERT_EQ(0, memcmp(out, want, 7));
}

UTEST(wtf8, TruncatedSequenceAtEnd)
{
    const uint8_t raw[] = { 'a', 0xE2, 0x82 };   /* Euro lead + 1 continuation */
    uint8_t out[16];
    size_t n = decode_to(BRD_ENC_UTF8, raw, 3, out, sizeof out);
    /* lead escapes, each continuation byte escapes on its own */
    ASSERT_EQ(7u, n);
    ASSERT_EQ('a', out[0]);
    ASSERT_TRUE(dec_roundtrip_utf8(raw, 3));
}

UTEST(wtf8, BadContinuationSplitsPerByte)
{
    const uint8_t raw[] = { 0xE2, 'x', 0x82, 0xAC };   /* E2 then ASCII then conts */
    ASSERT_TRUE(dec_roundtrip_utf8(raw, 4));
}

UTEST(wtf8, AboveMaxCodepointInvalid)
{
    const uint8_t raw[] = { 0xF4, 0x90, 0x80, 0x80 };   /* U+110000 */
    ASSERT_TRUE(dec_roundtrip_utf8(raw, 4));
}

/* Deterministic pseudo-random corpus: every byte pattern must round-trip
 * byte-exactly, whatever it happens to decode to. */
UTEST(wtf8, RandomCorpusRoundTripsUtf8)
{
    uint32_t seed = 0x12345678u;
    uint8_t buf[97];
    for (int iter = 0; iter < 200; iter++) {
        seed = seed * 1664525u + 1013904223u;
        size_t n = (seed >> 13) % (sizeof buf) + 1;
        for (size_t i = 0; i < n; i++) {
            seed = seed * 1664525u + 1013904223u;
            buf[i] = (uint8_t)(seed >> 24);
        }
        ASSERT_TRUE(dec_roundtrip_utf8(buf, n));
    }
}

/* ══════════════════════════════════════════════════════════════════════
 * UTF-16 decode
 * ══════════════════════════════════════════════════════════════════════ */

UTEST(wtf8, Utf16leBmpUnitDecodes)
{
    const uint8_t raw[] = { 0x41, 0x00, 0x10, 0x04 };   /* 'A', U+0410 */
    uint8_t out[16];
    size_t n = decode_to(BRD_ENC_UTF16_LE, raw, 4, out, sizeof out);
    ASSERT_EQ(3u, n);
    ASSERT_EQ('A', out[0]);
    ASSERT_EQ(0xD0, out[1]);
    ASSERT_EQ(0x90, out[2]);   /* U+0410 = D0 90 */
}

UTEST(wtf8, Utf16beBmpUnitDecodes)
{
    const uint8_t raw[] = { 0x00, 0x41, 0x04, 0x10 };
    uint8_t out[16];
    size_t n = decode_to(BRD_ENC_UTF16_BE, raw, 4, out, sizeof out);
    ASSERT_EQ(3u, n);
    ASSERT_EQ('A', out[0]);
    ASSERT_EQ(0xD0, out[1]);
    ASSERT_EQ(0x90, out[2]);
}

UTEST(wtf8, Utf16SurrogatePairBecomesCodepoint)
{
    const uint8_t le[] = { 0x3D, 0xD8, 0x00, 0xDE };   /* U+1F600 */
    uint8_t out[8];
    size_t n = decode_to(BRD_ENC_UTF16_LE, le, 4, out, sizeof out);
    ASSERT_EQ(4u, n);
    ASSERT_EQ(0xF0, out[0]);
    ASSERT_EQ(0x9F, out[1]);
    ASSERT_EQ(0x98, out[2]);
    ASSERT_EQ(0x80, out[3]);

    /* encode back: a real codepoint becomes a proper pair again */
    size_t el = 0;
    uint8_t *e = brd_wtf8_encode(BRD_ENC_UTF16_LE, out, n, &el);
    ASSERT_TRUE(e != NULL);
    ASSERT_EQ(4u, el);
    ASSERT_EQ(0, memcmp(e, le, 4));
    free(e);
}

UTEST(wtf8, UnpairedHighSurrogateEscapesItsBytes)
{
    const uint8_t le[] = { 0x00, 0xD8 };   /* lone D800 */
    uint8_t out[8];
    size_t n = decode_to(BRD_ENC_UTF16_LE, le, 2, out, sizeof out);
    ASSERT_EQ(6u, n);                      /* two escapes: DC00, DCD8 */
    ASSERT_EQ(0xDC00u, brd_wtf8_cp_at(out, n));
    ASSERT_EQ(0xDCD8u, brd_wtf8_cp_at(out + 3, n - 3));
    ASSERT_TRUE(dec_roundtrip_utf16(le, 2, false));
}

/* THE collision case that forced full-range escapes (U+DC00..U+DCFF,
 * not U+DC80+): an unpaired LOW surrogate whose unit value falls inside
 * the escape range must still round-trip its two raw bytes. */
UTEST(wtf8, UnpairedLowSurrogateInEscapeRangeRoundTrips)
{
    const uint8_t le[] = { 0x80, 0xDC };   /* lone U+DC80 */
    ASSERT_TRUE(dec_roundtrip_utf16(le, 2, false));

    const uint8_t be[] = { 0xDC, 0x00 };   /* lone U+DC00, big-endian */
    ASSERT_TRUE(dec_roundtrip_utf16(be, 2, true));
}

UTEST(wtf8, HighSurrogateFollowedByNormalUnitEscapesOnlyTheSurrogate)
{
    /* D800 followed by 'A': pair is invalid, so D800's two bytes escape
     * and 'A' decodes normally. */
    const uint8_t le[] = { 0x00, 0xD8, 0x41, 0x00 };
    ASSERT_TRUE(dec_roundtrip_utf16(le, 4, false));

    uint8_t out[16];
    size_t n = decode_to(BRD_ENC_UTF16_LE, le, 4, out, sizeof out);
    ASSERT_EQ(7u, n);   /* 2 escapes (6 bytes) + 'A' */
    ASSERT_EQ('A', out[6]);
}

UTEST(wtf8, OddTailByteEscapesEvenBelow0x80)
{
    /* A trailing odd byte below 0x80 must become an escape too: decoding
     * it as a real ASCII codepoint would re-encode to a full 2-byte
     * unit and change the file's length on save. */
    const uint8_t le[] = { 0x41, 0x00, 0x41 };   /* 'A' + stray 0x41 */
    uint8_t out[8];
    size_t n = decode_to(BRD_ENC_UTF16_LE, le, 3, out, sizeof out);
    ASSERT_EQ(4u, n);   /* 'A' + one escape */
    ASSERT_EQ(0xDC41u, brd_wtf8_cp_at(out + 1, n - 1));
    ASSERT_TRUE(dec_roundtrip_utf16(le, 3, false));
}

UTEST(wtf8, RandomCorpusRoundTripsUtf16BothEndians)
{
    uint32_t seed = 0xC0FFEEu;
    uint8_t buf[130];   /* even sizes + possible odd tail */
    for (int iter = 0; iter < 200; iter++) {
        seed = seed * 1664525u + 1013904223u;
        size_t n = (seed >> 13) % sizeof buf + 1;
        for (size_t i = 0; i < n; i++) {
            seed = seed * 1664525u + 1013904223u;
            buf[i] = (uint8_t)(seed >> 24);
        }
        ASSERT_TRUE(dec_roundtrip_utf16(buf, n, false));
        ASSERT_TRUE(dec_roundtrip_utf16(buf, n, true));
    }
}

/* ══════════════════════════════════════════════════════════════════════
 * Single-byte codepages (1251/866/koi8-r, tables from brd_codepages)
 * ══════════════════════════════════════════════════════════════════════ */

UTEST(wtf8, SingleByteCyrillicRoundTrips)
{
    /* "тест" in cp1251: 4 bytes -> 4 letters -> 8 internal bytes */
    const uint8_t raw[] = { 0xF2, 0xE5, 0xF1, 0xF2 };
    const uint8_t utf8[] = "\xd1\x82\xd0\xb5\xd1\x81\xd1\x82";
    size_t dl = 0;
    uint8_t *d = brd_wtf8_decode(BRD_ENC_CP1251, raw, sizeof raw, &dl, NULL);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(sizeof utf8 - 1, dl);
    ASSERT_EQ(0, memcmp(d, utf8, dl));
    size_t el = 0;
    uint8_t *e = brd_wtf8_encode(BRD_ENC_CP1251, d, dl, &el);
    free(d);
    ASSERT_TRUE(e != NULL);
    ASSERT_EQ(sizeof raw, el);
    ASSERT_EQ(0, memcmp(e, raw, el));
    free(e);

    /* KOI8-R: "т" is D4, "а" is C1 (transliteration layout) */
    const uint8_t koi[] = { 0xD4, 0xC5, 0xD3, 0xD4 };
    size_t kl = 0;
    d = brd_wtf8_decode(BRD_ENC_KOI8_R, koi, sizeof koi, &kl, NULL);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(sizeof utf8 - 1, kl);
    ASSERT_EQ(0, memcmp(d, utf8, kl));
    free(d);
}

/* ══════════════════════════════════════════════════════════════════════
 * Walkers and put_cp
 * ══════════════════════════════════════════════════════════════════════ */

UTEST(wtf8, SeqLenAndCpAt)
{
    const uint8_t s[] = "a\xd0\xb0\xf0\x9f\x98\x80";
    ASSERT_EQ(1u, brd_wtf8_seq_len(s, 7));
    ASSERT_EQ('a', brd_wtf8_cp_at(s, 7));
    ASSERT_EQ(2u, brd_wtf8_seq_len(s + 1, 6));
    ASSERT_EQ(0x430u, brd_wtf8_cp_at(s + 1, 6));       /* U+0430 */
    ASSERT_EQ(4u, brd_wtf8_seq_len(s + 3, 4));
    ASSERT_EQ(0x1F600u, brd_wtf8_cp_at(s + 3, 4));
}

UTEST(wtf8, PrevOffLandsOnSequenceStarts)
{
    const uint8_t s[] = "a\xd0\xb0\xf0\x9f\x98\x80";   /* lengths 1,2,4 */
    ASSERT_EQ(0u, brd_wtf8_prev_off(s, 1));
    ASSERT_EQ(1u, brd_wtf8_prev_off(s, 3));
    ASSERT_EQ(3u, brd_wtf8_prev_off(s, 7));
    ASSERT_EQ(0u, brd_wtf8_prev_off(s, 0));
}

UTEST(wtf8, PutCpRejectsSurrogatesAndOutOfRange)
{
    uint8_t tmp[4];
    ASSERT_EQ(0, brd_wtf8_put_cp(tmp, 0xD800));
    ASSERT_EQ(0, brd_wtf8_put_cp(tmp, 0xDFFF));
    ASSERT_EQ(0, brd_wtf8_put_cp(tmp, 0x110000));
    ASSERT_EQ(1, brd_wtf8_put_cp(tmp, 'z'));
    ASSERT_EQ(2, brd_wtf8_put_cp(tmp, 0x430));
    ASSERT_EQ(3, brd_wtf8_put_cp(tmp, 0x9878));
    ASSERT_EQ(4, brd_wtf8_put_cp(tmp, 0x1F600));
}

UTEST(wtf8, DecodeEmptySpanGivesOwnedEmptyBuffer)
{
    size_t dl = 99;
    uint8_t *d = brd_wtf8_decode(BRD_ENC_UTF8, NULL, 0, &dl, NULL);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(0u, dl);
    free(d);
}

UTEST_MAIN()
