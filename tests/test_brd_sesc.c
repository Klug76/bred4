/*
 * tests/test_brd_sesc.c — internal codec tests.
 *
 * The load-bearing property is BYTE-EXACT round-trip: decode followed by
 * encode must reproduce the input bytes for arbitrary broken input —
 * invalid UTF-8 sequences (including surrogate forms), unpaired
 * UTF-16 surrogate units, odd UTF-16 tails. That is what makes faithful
 * save structural instead of a special case.
 */

#include "utest.h"
#include "core/brd_sesc.h"
#include <string.h>
#include <stdlib.h>
#ifdef _DEBUG
#include <crtdbg.h>
#endif

/* ── helpers ─────────────────────────────────────────────────────────── */

static bool dec_roundtrip_utf8(const uint8_t *raw, size_t n)
{
    size_t dl = 1;
    uint8_t *d = brd_sesc_decode(BRD_ENC_UTF8, raw, n, &dl, NULL);
    if (!d && n > 0) return false;
    size_t el = 1;
    uint8_t *e = brd_sesc_encode(BRD_ENC_UTF8, d, dl, &el);
    free(d);
    if (!e) return false;
    bool ok = (el == n) && (n == 0 || memcmp(e, raw, n) == 0);
    free(e);
    return ok;
}

static bool dec_roundtrip_utf16(const uint8_t *raw, size_t n, bool be)
{
    size_t dl = 1;
    uint8_t *d = brd_sesc_decode(be ? BRD_ENC_UTF16_BE : BRD_ENC_UTF16_LE,
                                 raw, n, &dl, NULL);
    if (!d && n > 0) return false;
    size_t el = 1;
    uint8_t *e = brd_sesc_encode(be ? BRD_ENC_UTF16_BE : BRD_ENC_UTF16_LE,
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
    uint8_t *d = brd_sesc_decode(enc, raw, n, &dl, NULL);
    if (!d) return (size_t)-1;
    if (dl > out_cap) { free(d); return (size_t)-1; }
    memcpy(out, d, dl);
    free(d);
    return dl;
}

/* ══════════════════════════════════════════════════════════════════════
 * UTF-8 decode
 * ══════════════════════════════════════════════════════════════════════ */

UTEST(sesc, AsciiPassthrough)
{
    const uint8_t raw[] = "hello world";
    uint8_t out[64];
    size_t n = decode_to(BRD_ENC_UTF8, raw, 11, out, sizeof out);
    ASSERT_EQ(11u, n);
    ASSERT_EQ(0, memcmp(out, raw, 11));
}

UTEST(sesc, ValidUtf8Passthrough)
{
    /* Cyrillic + CJK + emoji: valid sequences must copy verbatim. */
    const uint8_t raw[] = "\xd0\xbf\xd1\x80\xe4\xb8\xad\xf0\x9f\x98\x80";
    uint8_t out[64];
    size_t n = decode_to(BRD_ENC_UTF8, raw, sizeof(raw) - 1, out, sizeof out);
    ASSERT_EQ(sizeof(raw) - 1, n);
    ASSERT_EQ(0, memcmp(out, raw, sizeof(raw) - 1));
}

UTEST(sesc, SingleInvalidByteBecomesEscape)
{
    const uint8_t raw[] = { 'a', 0x80, 'b' };
    uint8_t out[16];
    size_t n = decode_to(BRD_ENC_UTF8, raw, 3, out, sizeof out);
    /* escape U+DC80 = ED B2 80 */
    const uint8_t want[] = { 'a', 0xED, 0xB2, 0x80, 'b' };
    ASSERT_EQ(5u, n);
    ASSERT_EQ(0, memcmp(out, want, 5));
}

UTEST(sesc, SurrogateSequenceIsInvalidUtf8)
{
    /* ED B2 80 is a surrogate form of U+DC80 — invalid in strict UTF-8, so
     * it decodes per-byte into three escapes and re-encodes to the same
     * three bytes. Treating it as a codepoint would collide with the
     * escape space. */
    const uint8_t raw[] = { 0xED, 0xB2, 0x80 };
    uint8_t out[16];
    size_t n = decode_to(BRD_ENC_UTF8, raw, 3, out, sizeof out);
    ASSERT_EQ(9u, n);
    ASSERT_EQ(0xDCEDu, brd_sesc_cp_at(out, n));
    ASSERT_EQ(0xDCB2u, brd_sesc_cp_at(out + 3, n - 3));
    ASSERT_EQ(0xDC80u, brd_sesc_cp_at(out + 6, n - 6));
}

UTEST(sesc, OverlongFormIsInvalid)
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

UTEST(sesc, TruncatedSequenceAtEnd)
{
    const uint8_t raw[] = { 'a', 0xE2, 0x82 };   /* Euro lead + 1 continuation */
    uint8_t out[16];
    size_t n = decode_to(BRD_ENC_UTF8, raw, 3, out, sizeof out);
    /* lead escapes, each continuation byte escapes on its own */
    ASSERT_EQ(7u, n);
    ASSERT_EQ('a', out[0]);
    ASSERT_TRUE(dec_roundtrip_utf8(raw, 3));
}

UTEST(sesc, BadContinuationSplitsPerByte)
{
    const uint8_t raw[] = { 0xE2, 'x', 0x82, 0xAC };   /* E2 then ASCII then conts */
    ASSERT_TRUE(dec_roundtrip_utf8(raw, 4));
}

UTEST(sesc, AboveMaxCodepointInvalid)
{
    const uint8_t raw[] = { 0xF4, 0x90, 0x80, 0x80 };   /* U+110000 */
    ASSERT_TRUE(dec_roundtrip_utf8(raw, 4));
}

/* Deterministic pseudo-random corpus: every byte pattern must round-trip
 * byte-exactly, whatever it happens to decode to. */
UTEST(sesc, RandomCorpusRoundTripsUtf8)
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

UTEST(sesc, Utf16leBmpUnitDecodes)
{
    const uint8_t raw[] = { 0x41, 0x00, 0x10, 0x04 };   /* 'A', U+0410 */
    uint8_t out[16];
    size_t n = decode_to(BRD_ENC_UTF16_LE, raw, 4, out, sizeof out);
    ASSERT_EQ(3u, n);
    ASSERT_EQ('A', out[0]);
    ASSERT_EQ(0xD0, out[1]);
    ASSERT_EQ(0x90, out[2]);   /* U+0410 = D0 90 */
}

UTEST(sesc, Utf16beBmpUnitDecodes)
{
    const uint8_t raw[] = { 0x00, 0x41, 0x04, 0x10 };
    uint8_t out[16];
    size_t n = decode_to(BRD_ENC_UTF16_BE, raw, 4, out, sizeof out);
    ASSERT_EQ(3u, n);
    ASSERT_EQ('A', out[0]);
    ASSERT_EQ(0xD0, out[1]);
    ASSERT_EQ(0x90, out[2]);
}

UTEST(sesc, Utf16SurrogatePairBecomesCodepoint)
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
    uint8_t *e = brd_sesc_encode(BRD_ENC_UTF16_LE, out, n, &el);
    ASSERT_TRUE(e != NULL);
    ASSERT_EQ(4u, el);
    ASSERT_EQ(0, memcmp(e, le, 4));
    free(e);
}

UTEST(sesc, UnpairedHighSurrogateEscapesItsBytes)
{
    const uint8_t le[] = { 0x00, 0xD8 };   /* lone D800 */
    uint8_t out[8];
    size_t n = decode_to(BRD_ENC_UTF16_LE, le, 2, out, sizeof out);
    ASSERT_EQ(6u, n);                      /* two escapes: DC00, DCD8 */
    ASSERT_EQ(0xDC00u, brd_sesc_cp_at(out, n));
    ASSERT_EQ(0xDCD8u, brd_sesc_cp_at(out + 3, n - 3));
    ASSERT_TRUE(dec_roundtrip_utf16(le, 2, false));
}

/* THE collision case that forced full-range escapes (U+DC00..U+DCFF,
 * not U+DC80+): an unpaired LOW surrogate whose unit value falls inside
 * the escape range must still round-trip its two raw bytes. */
UTEST(sesc, UnpairedLowSurrogateInEscapeRangeRoundTrips)
{
    const uint8_t le[] = { 0x80, 0xDC };   /* lone U+DC80 */
    ASSERT_TRUE(dec_roundtrip_utf16(le, 2, false));

    const uint8_t be[] = { 0xDC, 0x00 };   /* lone U+DC00, big-endian */
    ASSERT_TRUE(dec_roundtrip_utf16(be, 2, true));
}

UTEST(sesc, HighSurrogateFollowedByNormalUnitEscapesOnlyTheSurrogate)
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

UTEST(sesc, OddTailByteEscapesEvenBelow0x80)
{
    /* A trailing odd byte below 0x80 must become an escape too: decoding
     * it as a real ASCII codepoint would re-encode to a full 2-byte
     * unit and change the file's length on save. */
    const uint8_t le[] = { 0x41, 0x00, 0x41 };   /* 'A' + stray 0x41 */
    uint8_t out[8];
    size_t n = decode_to(BRD_ENC_UTF16_LE, le, 3, out, sizeof out);
    ASSERT_EQ(4u, n);   /* 'A' + one escape */
    ASSERT_EQ(0xDC41u, brd_sesc_cp_at(out + 1, n - 1));
    ASSERT_TRUE(dec_roundtrip_utf16(le, 3, false));
}

UTEST(sesc, RandomCorpusRoundTripsUtf16BothEndians)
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

UTEST(sesc, SingleByteCyrillicRoundTrips)
{
    /* Russian "test" in cp1251: 4 bytes -> 4 letters -> 8 internal bytes */
    const uint8_t raw[] = { 0xF2, 0xE5, 0xF1, 0xF2 };
    const uint8_t utf8[] = "\xd1\x82\xd0\xb5\xd1\x81\xd1\x82";
    size_t dl = 0;
    uint8_t *d = brd_sesc_decode(BRD_ENC_CP1251, raw, sizeof raw, &dl, NULL);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(sizeof utf8 - 1, dl);
    ASSERT_EQ(0, memcmp(d, utf8, dl));
    size_t el = 0;
    uint8_t *e = brd_sesc_encode(BRD_ENC_CP1251, d, dl, &el);
    free(d);
    ASSERT_TRUE(e != NULL);
    ASSERT_EQ(sizeof raw, el);
    ASSERT_EQ(0, memcmp(e, raw, el));
    free(e);

    /* KOI8-R: TE is D4, A is C1 (transliteration layout) */
    const uint8_t koi[] = { 0xD4, 0xC5, 0xD3, 0xD4 };
    size_t kl = 0;
    d = brd_sesc_decode(BRD_ENC_KOI8_R, koi, sizeof koi, &kl, NULL);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(sizeof utf8 - 1, kl);
    ASSERT_EQ(0, memcmp(d, utf8, kl));
    free(d);
}

/* ══════════════════════════════════════════════════════════════════════
 * Walkers and put_cp
 * ══════════════════════════════════════════════════════════════════════ */

UTEST(sesc, SeqLenAndCpAt)
{
    const uint8_t s[] = "a\xd0\xb0\xf0\x9f\x98\x80";
    ASSERT_EQ(1u, brd_sesc_seq_len(s, 7));
    ASSERT_EQ('a', brd_sesc_cp_at(s, 7));
    ASSERT_EQ(2u, brd_sesc_seq_len(s + 1, 6));
    ASSERT_EQ(0x430u, brd_sesc_cp_at(s + 1, 6));       /* U+0430 */
    ASSERT_EQ(4u, brd_sesc_seq_len(s + 3, 4));
    ASSERT_EQ(0x1F600u, brd_sesc_cp_at(s + 3, 4));
}

UTEST(sesc, PrevOffLandsOnSequenceStarts)
{
    const uint8_t s[] = "a\xd0\xb0\xf0\x9f\x98\x80";   /* lengths 1,2,4 */
    ASSERT_EQ(0u, brd_sesc_prev_off(s, 1));
    ASSERT_EQ(1u, brd_sesc_prev_off(s, 3));
    ASSERT_EQ(3u, brd_sesc_prev_off(s, 7));
    ASSERT_EQ(0u, brd_sesc_prev_off(s, 0));
}

UTEST(sesc, PutCpRejectsSurrogatesAndOutOfRange)
{
    uint8_t tmp[4];
    ASSERT_EQ(0, brd_sesc_put_cp(tmp, 0xD800));
    ASSERT_EQ(0, brd_sesc_put_cp(tmp, 0xDFFF));
    ASSERT_EQ(0, brd_sesc_put_cp(tmp, 0x110000));
    ASSERT_EQ(1, brd_sesc_put_cp(tmp, 'z'));
    ASSERT_EQ(2, brd_sesc_put_cp(tmp, 0x430));
    ASSERT_EQ(3, brd_sesc_put_cp(tmp, 0x9878));
    ASSERT_EQ(4, brd_sesc_put_cp(tmp, 0x1F600));
}

UTEST(sesc, DecodeEmptySpanGivesOwnedEmptyBuffer)
{
    size_t dl = 99;
    uint8_t *d = brd_sesc_decode(BRD_ENC_UTF8, NULL, 0, &dl, NULL);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(0u, dl);
    ASSERT_EQ(0, d[0]);
    ASSERT_EQ(0, d[1]);
    free(d);
}

UTEST(sesc, DecodeExactSizes)
{
    size_t dl = 0;
    uint32_t esc = 0;

    /* UTF-8: every invalid byte expands to a 3-byte escape. */
    uint8_t bad[4];
    memset(bad, 0xFF, sizeof bad);
    uint8_t *d = brd_sesc_decode(BRD_ENC_UTF8, bad, sizeof bad, &dl, &esc);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(12u, dl);
    ASSERT_EQ(4u, esc);
    free(d);

    /* UTF-16: an unpaired low surrogate escapes both raw bytes. */
    const uint8_t low[] = { 0x80, 0xDC };
    d = brd_sesc_decode(BRD_ENC_UTF16_LE, low, sizeof low, &dl, &esc);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(6u, dl);
    ASSERT_EQ(2u, esc);
    free(d);

    /* CP1251: 0x82 maps to U+201A (3 bytes), 0x98 is undefined. */
    const uint8_t cp_defined[] = { 0x82 };
    d = brd_sesc_decode(BRD_ENC_CP1251, cp_defined, sizeof cp_defined,
                        &dl, &esc);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(3u, dl);
    ASSERT_EQ(0u, esc);
    free(d);
    const uint8_t cp_undefined[] = { 0x98 };
    d = brd_sesc_decode(BRD_ENC_CP1251, cp_undefined, sizeof cp_undefined,
                        &dl, &esc);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(3u, dl);
    ASSERT_EQ(1u, esc);
    free(d);

    /* CP866/KOI8-R box-drawing bytes are 3-byte UTF-8, not escapes. */
    const uint8_t cp866[] = { 0xB0 };
    d = brd_sesc_decode(BRD_ENC_CP866, cp866, sizeof cp866, &dl, &esc);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(3u, dl);
    ASSERT_EQ(0u, esc);
    free(d);
    const uint8_t koi8[] = { 0x80 };
    d = brd_sesc_decode(BRD_ENC_KOI8_R, koi8, sizeof koi8, &dl, &esc);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(3u, dl);
    ASSERT_EQ(0u, esc);
    free(d);
}

UTEST(sesc, DecodedBufferIsExactSize)
{
    const size_t n = 1u << 20;   /* 1 MiB of pure ASCII */
    uint8_t *raw = (uint8_t *)malloc(n);
    ASSERT_TRUE(raw != NULL);
    memset(raw, 'a', n);

    size_t dl = 0;
    uint32_t esc = 0;
#ifdef _DEBUG
    _CrtMemState s0, s1, diff;
    _CrtMemCheckpoint(&s0);
#endif
    uint8_t *d = brd_sesc_decode(BRD_ENC_UTF8, raw, n, &dl, &esc);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(n, dl);
    ASSERT_EQ(0u, esc);
    ASSERT_EQ(0, d[dl]);
    ASSERT_EQ(0, d[dl + 1]);
#ifdef _DEBUG
    _CrtMemCheckpoint(&s1);
    _CrtMemDifference(&diff, &s0, &s1);
    /* Exact is ~n; the old 3x reserve would be ~3n. */
    ASSERT_TRUE(diff.lSizes[_NORMAL_BLOCK] < 2 * n);
#endif
    free(d);
    free(raw);
}

UTEST(sesc, AuditAcceptsOnlyCanonicalAndEscapes)
{
    BrdTextAudit a;
    const uint8_t good[] = "a\xd0\xb0\xed\xb2\x80";   /* U+0430 + escape DC80 */
    ASSERT_TRUE(brd_sesc_audit(good, sizeof good - 1, &a));
    ASSERT_EQ(1u, a.escapes);
    ASSERT_EQ((size_t)-1, a.bad_off);
    ASSERT_TRUE(a.why == NULL);

    const uint8_t esc_end[] = { 0xED, 0xB3, 0xBF };    /* U+DCFF */
    ASSERT_TRUE(brd_sesc_audit(esc_end, sizeof esc_end, &a));
    ASSERT_EQ(1u, a.escapes);

    const uint8_t high[] = { 0xED, 0xA0, 0x80 };       /* U+D800 */
    ASSERT_FALSE(brd_sesc_audit(high, sizeof high, &a));
    const uint8_t low[] = { 0xED, 0xB4, 0x80 };        /* U+DD00 */
    ASSERT_FALSE(brd_sesc_audit(low, sizeof low, &a));
    const uint8_t low_end[] = { 0xED, 0xBF, 0xBF };    /* U+DFFF */
    ASSERT_FALSE(brd_sesc_audit(low_end, sizeof low_end, &a));
    const uint8_t overlong[] = { 0xC0, 0x80 };
    ASSERT_FALSE(brd_sesc_audit(overlong, sizeof overlong, &a));
    const uint8_t truncated[] = { 0xE2, 0x82 };
    ASSERT_FALSE(brd_sesc_audit(truncated, sizeof truncated, &a));
    const uint8_t too_high[] = { 0xF4, 0x90, 0x80, 0x80 };
    ASSERT_FALSE(brd_sesc_audit(too_high, sizeof too_high, &a));
    const uint8_t bad_cont[] = { 0xE2, 'x', 0x82 };
    ASSERT_FALSE(brd_sesc_audit(bad_cont, sizeof bad_cont, &a));
    const uint8_t stray[] = { 0x80 };
    ASSERT_FALSE(brd_sesc_audit(stray, sizeof stray, &a));
}

static size_t source_len_of(BrdEncoding enc, const uint8_t *raw, size_t n)
{
    size_t dl = 0;
    uint8_t *d = brd_sesc_decode(enc, raw, n, &dl, NULL);
    if (!d && n) return (size_t)-1;
    size_t sl = brd_sesc_source_len(enc, d, dl);
    free(d);
    return sl;
}

UTEST(sesc, SourceLenMatchesEncode)
{
    const uint8_t u8[] = "\xd0\xbf" "A";
    ASSERT_EQ(3u, source_len_of(BRD_ENC_UTF8, u8, sizeof u8 - 1));

    const uint8_t broken[] = { 0xE4, 0xBD };    /* truncated -> escapes */
    ASSERT_EQ(2u, source_len_of(BRD_ENC_UTF8, broken, sizeof broken));

    const uint8_t u16[] = { 0x41, 0x00, 0x90, 0x04 };   /* A, U+0410 */
    ASSERT_EQ(4u, source_len_of(BRD_ENC_UTF16_LE, u16, sizeof u16));

    const uint8_t pair[] = { 0x3D, 0xD8, 0x00, 0xDE };  /* U+1F600 */
    ASSERT_EQ(4u, source_len_of(BRD_ENC_UTF16_LE, pair, sizeof pair));

    const uint8_t lone[] = { 0x00, 0xD8 };      /* unpaired surrogate */
    ASSERT_EQ(2u, source_len_of(BRD_ENC_UTF16_LE, lone, sizeof lone));

    const uint8_t sb[] = { 0xC0, 0xFF };
    ASSERT_EQ(2u, source_len_of(BRD_ENC_CP1251, sb, sizeof sb));
}

UTEST(sesc, SourceToTextFloorsUnit)
{
    const uint8_t u16[] = { 0x41, 0x00 };
    size_t dl = 0;
    uint8_t *d = brd_sesc_decode(BRD_ENC_UTF16_LE, u16, sizeof u16,
                                 &dl, NULL);
    ASSERT_TRUE(d != NULL);
    size_t t = (size_t)-1;
    ASSERT_TRUE(brd_sesc_source_to_text(BRD_ENC_UTF16_LE, d, dl, 0, &t));
    ASSERT_EQ(0u, t);
    ASSERT_TRUE(brd_sesc_source_to_text(BRD_ENC_UTF16_LE, d, dl, 1, &t));
    ASSERT_EQ(0u, t);                           /* second byte of the unit */
    ASSERT_TRUE(brd_sesc_source_to_text(BRD_ENC_UTF16_LE, d, dl, 2, &t));
    ASSERT_EQ(dl, t);                           /* past the last unit */
    free(d);

    const uint8_t pair[] = { 0x3D, 0xD8, 0x00, 0xDE };
    dl = 0;
    d = brd_sesc_decode(BRD_ENC_UTF16_LE, pair, sizeof pair, &dl, NULL);
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(brd_sesc_source_to_text(BRD_ENC_UTF16_LE, d, dl, 2, &t));
    ASSERT_EQ(0u, t);                           /* middle of the pair */
    ASSERT_TRUE(brd_sesc_source_to_text(BRD_ENC_UTF16_LE, d, dl, 4, &t));
    ASSERT_EQ(dl, t);
    free(d);

    const uint8_t u8[] = { 0xD0, 0xBF };
    dl = 0;
    d = brd_sesc_decode(BRD_ENC_UTF8, u8, sizeof u8, &dl, NULL);
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(brd_sesc_source_to_text(BRD_ENC_UTF8, d, dl, 1, &t));
    ASSERT_EQ(0u, t);                           /* continuation byte */
    ASSERT_TRUE(brd_sesc_source_to_text(BRD_ENC_UTF8, d, dl, 2, &t));
    ASSERT_EQ(dl, t);
    free(d);

    const uint8_t lone[] = { 0x00, 0xD8 };
    dl = 0;
    d = brd_sesc_decode(BRD_ENC_UTF16_LE, lone, sizeof lone, &dl, NULL);
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(brd_sesc_source_to_text(BRD_ENC_UTF16_LE, d, dl, 1, &t));
    ASSERT_EQ(3u, t);                           /* second escape */
    ASSERT_TRUE(brd_sesc_source_to_text(BRD_ENC_UTF16_LE, d, dl, 2, &t));
    ASSERT_EQ(dl, t);
    free(d);
}

UTEST(sesc, UnescapeUiPanelConvention)
{
    size_t n = 0;
    uint8_t *out = brd_sesc_unescape_ui((const uint8_t *)"a\\nb\\\\c\\x", 9, &n);
    ASSERT_TRUE(out != NULL);
    const uint8_t want[] = { 'a', '\n', 'b', '\\', 'c', '\\', 'x' };
    ASSERT_EQ(sizeof want, n);
    ASSERT_EQ(0, memcmp(out, want, n));
    free(out);

    out = brd_sesc_unescape_ui((const uint8_t *)"x\ry", 3, &n);
    ASSERT_TRUE(out == NULL);
    ASSERT_EQ(0u, n);

    out = brd_sesc_unescape_ui(NULL, 0, &n);
    ASSERT_TRUE(out != NULL);
    ASSERT_EQ(0u, n);
    free(out);
}

UTEST_MAIN()
