/*
 * tests/test_brd_codepages.c — single-byte codepage tables and codec
 * branches. Load-bearing: byte-exact round-trip of ALL 256 bytes in each
 * codepage (cp1251 0x98 goes through an escape), and the spot anchors
 * that pin the tables to the Unicode consortium mappings.
 */

#include "utest.h"
#include "core/brd_sesc.h"
#include "core/brd_codepages.h"
#include <string.h>
#include <stdlib.h>

/* ── table anchors ──────────────────────────────────────────────────── */

UTEST(codepages, Anchors1251)
{
    ASSERT_EQ(0x0410u, brd_cp_byte_to_cp(BRD_ENC_CP1251, 0xC0));  /* A (capital) */
    ASSERT_EQ(0x044Fu, brd_cp_byte_to_cp(BRD_ENC_CP1251, 0xFF));  /* ya (lower) */
    ASSERT_EQ(0x0401u, brd_cp_byte_to_cp(BRD_ENC_CP1251, 0xA8));  /* YO (capital) */
    ASSERT_EQ(0x0451u, brd_cp_byte_to_cp(BRD_ENC_CP1251, 0xB8));  /* yo (lower) */
    ASSERT_EQ(0x2026u, brd_cp_byte_to_cp(BRD_ENC_CP1251, 0x85));  /* … */
    ASSERT_EQ(0x2014u, brd_cp_byte_to_cp(BRD_ENC_CP1251, 0x97));  /* — */
    ASSERT_EQ(0x00ABu, brd_cp_byte_to_cp(BRD_ENC_CP1251, 0xAB));  /* « */
    ASSERT_EQ(0u,      brd_cp_byte_to_cp(BRD_ENC_CP1251, 0x98));  /* undefined */
    ASSERT_EQ('z',     brd_cp_byte_to_cp(BRD_ENC_CP1251, 'z'));

    ASSERT_EQ(0xE0, brd_cp_cp_to_byte(BRD_ENC_CP1251, 0x0430));   /* a (lower) */
    ASSERT_EQ(0x88, brd_cp_cp_to_byte(BRD_ENC_CP1251, 0x20AC));   /* € */
    ASSERT_EQ(-1,   brd_cp_cp_to_byte(BRD_ENC_CP1251, 0x4E2D));   /* 中 */
    ASSERT_EQ(-1,   brd_cp_cp_to_byte(BRD_ENC_CP1251, 0x0098));
}

UTEST(codepages, Anchors866)
{
    ASSERT_EQ(0x0410u, brd_cp_byte_to_cp(BRD_ENC_CP866, 0x80));   /* A (capital) */
    ASSERT_EQ(0x043Fu, brd_cp_byte_to_cp(BRD_ENC_CP866, 0xAF));   /* pe (lower) */
    ASSERT_EQ(0x0440u, brd_cp_byte_to_cp(BRD_ENC_CP866, 0xE0));   /* er (lower) */
    ASSERT_EQ(0x044Fu, brd_cp_byte_to_cp(BRD_ENC_CP866, 0xEF));   /* ya (lower) */
    ASSERT_EQ(0x0401u, brd_cp_byte_to_cp(BRD_ENC_CP866, 0xF0));   /* YO (capital) */
    ASSERT_EQ(0x0451u, brd_cp_byte_to_cp(BRD_ENC_CP866, 0xF1));   /* yo (lower) */
    ASSERT_EQ(0x2591u, brd_cp_byte_to_cp(BRD_ENC_CP866, 0xB0));   /* ░ */
    ASSERT_EQ(0x2588u, brd_cp_byte_to_cp(BRD_ENC_CP866, 0xDB));   /* █ */

    for (int b = 0x80; b <= 0xFF; b++)
        ASSERT_NE(0u, brd_cp_byte_to_cp(BRD_ENC_CP866, (uint8_t)b));

    ASSERT_EQ(0xC4, brd_cp_cp_to_byte(BRD_ENC_CP866, 0x2500));    /* ─ */
    ASSERT_EQ(-1,   brd_cp_cp_to_byte(BRD_ENC_CP866, 0x0459));    /* lje absent */
}

UTEST(codepages, AnchorsKoi8R)
{
    /* koi8 places letters by latin keyboard rows: yu/Yu at 0xC0/0xE0. */
    ASSERT_EQ(0x044Eu, brd_cp_byte_to_cp(BRD_ENC_KOI8_R, 0xC0));  /* yu (lower) */
    ASSERT_EQ(0x0430u, brd_cp_byte_to_cp(BRD_ENC_KOI8_R, 0xC1));  /* a (lower) */
    ASSERT_EQ(0x042Eu, brd_cp_byte_to_cp(BRD_ENC_KOI8_R, 0xE0));  /* YU (capital) */
    ASSERT_EQ(0x042Fu, brd_cp_byte_to_cp(BRD_ENC_KOI8_R, 0xF1));  /* YA (capital) */
    ASSERT_EQ(0x042Au, brd_cp_byte_to_cp(BRD_ENC_KOI8_R, 0xFF));  /* HARD SIGN (capital) */
    ASSERT_EQ(0x0451u, brd_cp_byte_to_cp(BRD_ENC_KOI8_R, 0xA3));  /* yo (lower) */
    ASSERT_EQ(0x0401u, brd_cp_byte_to_cp(BRD_ENC_KOI8_R, 0xB3));  /* YO (capital) */
    ASSERT_EQ(0x2500u, brd_cp_byte_to_cp(BRD_ENC_KOI8_R, 0x80));  /* ─ */
    ASSERT_EQ(0x2264u, brd_cp_byte_to_cp(BRD_ENC_KOI8_R, 0x98));  /* ≤ */
    ASSERT_EQ(0x00A0u, brd_cp_byte_to_cp(BRD_ENC_KOI8_R, 0x9A));  /* nbsp */

    for (int b = 0x80; b <= 0xFF; b++)
        ASSERT_NE(0u, brd_cp_byte_to_cp(BRD_ENC_KOI8_R, (uint8_t)b));
}

/* ── codec round-trips ──────────────────────────────────────────────── */

UTEST(codepages, RoundTripAllBytes1251)
{
    uint8_t raw[256], rev[256];
    for (int i = 0; i < 256; i++) raw[i] = (uint8_t)i;

    size_t dl = 0, el = 0;
    uint8_t *d = brd_sesc_decode(BRD_ENC_CP1251, raw, 256, &dl, NULL);
    ASSERT_NE(NULL, d);
    uint8_t *e = brd_sesc_encode(BRD_ENC_CP1251, d, dl, &el);
    free(d);
    ASSERT_NE(NULL, e);
    ASSERT_EQ(256u, el);
    memcpy(rev, e, 256);
    free(e);

    for (int i = 0; i < 256; i++) {
        if (i == 0x98) continue;   /* undefined: escape keeps it verbatim */
        ASSERT_EQ(i, rev[i]);
    }
    ASSERT_EQ(0x98, rev[0x98]);
}

UTEST(codepages, RoundTripAllBytes866)
{
    uint8_t raw[256];
    for (int i = 0; i < 256; i++) raw[i] = (uint8_t)i;

    size_t dl = 0, el = 0;
    uint8_t *d = brd_sesc_decode(BRD_ENC_CP866, raw, 256, &dl, NULL);
    ASSERT_NE(NULL, d);
    uint8_t *e = brd_sesc_encode(BRD_ENC_CP866, d, dl, &el);
    free(d);
    ASSERT_NE(NULL, e);
    ASSERT_EQ(256u, el);
    ASSERT_EQ(0, memcmp(e, raw, 256));
    free(e);
}

UTEST(codepages, RoundTripAllBytesKoi8R)
{
    uint8_t raw[256];
    for (int i = 0; i < 256; i++) raw[i] = (uint8_t)i;

    size_t dl = 0, el = 0;
    uint8_t *d = brd_sesc_decode(BRD_ENC_KOI8_R, raw, 256, &dl, NULL);
    ASSERT_NE(NULL, d);
    uint8_t *e = brd_sesc_encode(BRD_ENC_KOI8_R, d, dl, &el);
    free(d);
    ASSERT_NE(NULL, e);
    ASSERT_EQ(256u, el);
    ASSERT_EQ(0, memcmp(e, raw, 256));
    free(e);
}

UTEST(codepages, CyrillicSampleDecodes)
{
    /* Russian "Privet, mir!" in cp1251 */
    const uint8_t raw[] = {
        0xCF, 0xF0, 0xE8, 0xE2, 0xE5, 0xF2, ',', ' ',
        0xEC, 0xE8, 0xF0, '!'
    };
    size_t dl = 0;
    uint8_t *d = brd_sesc_decode(BRD_ENC_CP1251, raw, sizeof raw, &dl, NULL);
    ASSERT_NE(NULL, d);
    /* UTF-8 of "Privet, mir!" — each Cyrillic letter is D0/D1 + byte */
    const uint8_t want[] = {
        0xD0, 0x9F, 0xD1, 0x80, 0xD0, 0xB8, 0xD0, 0xB2, 0xD0, 0xB5,
        0xD1, 0x82, ',', ' ',
        0xD0, 0xBC, 0xD0, 0xB8, 0xD1, 0x80, '!'
    };
    ASSERT_EQ(sizeof want, dl);
    ASSERT_EQ(0, memcmp(d, want, sizeof want));
    free(d);
}

UTEST(codepages, UndefinedByteBecomesEscape)
{
    const uint8_t raw[] = { 'a', 0x98, 'b' };
    size_t dl = 0;
    uint8_t *d = brd_sesc_decode(BRD_ENC_CP1251, raw, 3, &dl, NULL);
    ASSERT_NE(NULL, d);
    /* escape U+DC98 = ED B2 98 */
    const uint8_t want[] = { 'a', 0xED, 0xB2, 0x98, 'b' };
    ASSERT_EQ(5u, dl);
    ASSERT_EQ(0, memcmp(d, want, 5));
    free(d);
}

UTEST(codepages, UnrepresentableCpBecomesQuestionMark)
{
    /* 中 U+4E2D exists in none of the three codepages */
    const uint8_t text[] = { 0xE4, 0xB8, 0xAD };
    size_t el = 0;
    uint8_t *e = brd_sesc_encode(BRD_ENC_CP1251, text, 3, &el);
    ASSERT_NE(NULL, e);
    ASSERT_EQ(1u, el);
    ASSERT_EQ('?', e[0]);
    free(e);

    el = 0;
    e = brd_sesc_encode(BRD_ENC_CP866, text, 3, &el);
    ASSERT_NE(NULL, e);
    ASSERT_EQ(1u, el);
    ASSERT_EQ('?', e[0]);
    free(e);
}

UTEST(codepages, PseudoGraphicsSurvive866)
{
    /* box-drawing bytes from Codepages.txt-style art */
    const uint8_t raw[] = { 0xC4, 0xB3, 0xDB, 0xB0 };
    size_t dl = 0, el = 0;
    uint8_t *d = brd_sesc_decode(BRD_ENC_CP866, raw, 4, &dl, NULL);
    ASSERT_NE(NULL, d);
    uint8_t *e = brd_sesc_encode(BRD_ENC_CP866, d, dl, &el);
    free(d);
    ASSERT_NE(NULL, e);
    ASSERT_EQ(4u, el);
    ASSERT_EQ(0, memcmp(e, raw, 4));
    free(e);
}

UTEST_MAIN()
