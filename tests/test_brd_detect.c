/*
 * tests/test_brd_detect.c — no-BOM encoding detection. Synthetic corpus
 * built through brd_sesc_encode (so expected bytes match the codec) plus
 * the real asset files the author calibrated on.
 */

#include "utest.h"
#include "core/brd_detect.h"
#include "core/brd_sesc.h"
#include "core/brd_file.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef BRED4_TEST_ASSETS_DIR
#define BRED4_TEST_ASSETS_DIR ""
#endif

#include "test_asset_paths.h"

/* Encode a UTF-8 text into a raw form whose bytes the detector must
 * recognize as `enc` (the codec's '?' replacement is not hit by the
 * corpus texts). */
struct Raw { uint8_t *bytes; size_t len; };

static struct Raw enc_text(BrdEncoding enc, const char *utf8)
{
    struct Raw r = { NULL, 0 };
    r.bytes = brd_sesc_encode(enc, (const uint8_t *)utf8,
                              strlen(utf8), &r.len);
    return r;
}

static BrdEncoding detect(const struct Raw *r, BrdEncHint hint)
{
    return brd_detect_no_bom(r->bytes, r->len, hint);
}

/* ── UTF-8 family ───────────────────────────────────────────────────── */

UTEST(detect, PureAsciiIsUtf8)
{
    BrdEncoding e = brd_detect_no_bom((const uint8_t *)"hello world\n",
                                      12, BRD_HINT_NONE);
    ASSERT_EQ(BRD_ENC_UTF8, e);
}

UTEST(detect, PureAsciiBatHintPicks866)
{
    static const char text[] = "@echo off\r\nrem hello\r\n";
    ASSERT_EQ(BRD_ENC_CP866, brd_detect_no_bom(
        (const uint8_t *)text, sizeof text - 1, BRD_HINT_CP866));
}

UTEST(detect, PureAsciiMarkdownHintStaysUtf8)
{
    static const char text[] = "# Title\n\nbody\n";
    ASSERT_EQ(BRD_ENC_UTF8, brd_detect_no_bom(
        (const uint8_t *)text, sizeof text - 1, BRD_HINT_UTF8));
}

UTEST(detect, EmptyBatFileIs866)
{
    ASSERT_EQ(BRD_ENC_CP866, brd_detect_no_bom(NULL, 0, BRD_HINT_CP866));
}

UTEST(detect, BatHintDoesNotOverrideUtf8Content)
{
    struct Raw r = enc_text(BRD_ENC_UTF8, "Привет, мир");
    ASSERT_TRUE(r.bytes);
    ASSERT_EQ(BRD_ENC_UTF8, detect(&r, BRD_HINT_CP866));
    free(r.bytes);
}

UTEST(detect, ValidUtf8Cyrillic)
{
    struct Raw r = enc_text(BRD_ENC_UTF8, "Привет, мир — utf-8!");
    ASSERT_TRUE(r.bytes);
    ASSERT_EQ(BRD_ENC_UTF8, detect(&r, BRD_HINT_NONE));
    free(r.bytes);
}

UTEST(detect, SlightlyBrokenUtf8StillUtf8)
{
    /* real text + two stray bytes: bad <= h/20 keeps UTF-8 the max-weight
     * verdict; the broken bytes become <xx> escapes on decode */
    uint8_t buf[512];
    size_t n = 0;
    struct Raw r = enc_text(BRD_ENC_UTF8, "Съешь ещё этих мягких булок");
    ASSERT_TRUE(r.bytes);
    memcpy((uint8_t *)buf, r.bytes, 4);
    n = 4;
    buf[n++] = 0x8A;                                /* lone bad byte */
    memcpy((uint8_t *)buf + n, r.bytes + 4, r.len - 8);
    n += r.len - 8;
    buf[n++] = 0xC1;                                /* lead, cut tail */
    ASSERT_EQ(BRD_ENC_UTF8, brd_detect_no_bom(buf, n, BRD_HINT_NONE));
    free(r.bytes);
}

UTEST(detect, HeavilyBrokenIsNotUtf8)
{
    uint8_t buf[512];
    size_t n = 0;
    /* 1251 bytes of Russian text (they are broken as UTF-8 lead soup) */
    struct Raw r = enc_text(BRD_ENC_CP1251, "тут много битых байт");
    ASSERT_TRUE(r.bytes);
    memcpy(buf, r.bytes, r.len);
    n = r.len;
    ASSERT_NE(BRD_ENC_UTF8, brd_detect_no_bom(buf, n, BRD_HINT_NONE));
    free(r.bytes);
}

/* ── UTF-16 without BOM ─────────────────────────────────────────────── */

UTEST(detect, Utf16LeWithoutBom)
{
    const char *ascii = "Log: startup complete; 12 items OK\n";
    size_t n = strlen(ascii);
    uint8_t buf[256];
    for (size_t i = 0; i < n; i++) {
        buf[2 * i] = (uint8_t)ascii[i];
        buf[2 * i + 1] = 0x00;                       /* LE high half */
    }
    ASSERT_EQ(BRD_ENC_UTF16_LE, brd_detect_no_bom(buf, 2 * n, BRD_HINT_NONE));
}

UTEST(detect, Utf16BeWithoutBom)
{
    const char *ascii = "Log: startup complete; 12 items OK\n";
    size_t n = strlen(ascii);
    uint8_t buf[256];
    for (size_t i = 0; i < n; i++) {
        buf[2 * i] = 0x00;                           /* BE high half */
        buf[2 * i + 1] = (uint8_t)ascii[i];
    }
    ASSERT_EQ(BRD_ENC_UTF16_BE, brd_detect_no_bom(buf, 2 * n, BRD_HINT_NONE));
}

/* ── UTF-16 without BOM, Cyrillic (no zero half) ────────────────────── */

UTEST(detect, Utf16CyrillicWithoutBomLe)
{
    struct Raw r = enc_text(BRD_ENC_UTF16_LE, "Привет\r\nМир\r\nТест");
    ASSERT_TRUE(r.bytes);
    ASSERT_EQ(BRD_ENC_UTF16_LE, detect(&r, BRD_HINT_NONE));
    free(r.bytes);
}

UTEST(detect, Utf16CyrillicWithoutBomBe)
{
    struct Raw r = enc_text(BRD_ENC_UTF16_BE, "Привет\r\nМир\r\nТест");
    ASSERT_TRUE(r.bytes);
    ASSERT_EQ(BRD_ENC_UTF16_BE, detect(&r, BRD_HINT_NONE));
    free(r.bytes);
}

UTEST(detect, Utf16CyrillicNoWhitespaceAtAll)
{
    struct Raw r = enc_text(BRD_ENC_UTF16_LE, "ПриветМирТест");
    ASSERT_TRUE(r.bytes);
    ASSERT_EQ(BRD_ENC_UTF16_LE, detect(&r, BRD_HINT_NONE));
    free(r.bytes);
}

UTEST(detect, Utf16CyrillicWithEmoji)
{
    struct Raw r = enc_text(BRD_ENC_UTF16_LE, "Привет \xF0\x9F\x98\x80 мир");
    ASSERT_TRUE(r.bytes);
    ASSERT_EQ(BRD_ENC_UTF16_LE, detect(&r, BRD_HINT_NONE));
    free(r.bytes);
}

UTEST(detect, SingleByteCyrillicIsNotUtf16)
{
    static const BrdEncoding encs[] = {
        BRD_ENC_CP1251, BRD_ENC_CP866, BRD_ENC_KOI8_R,
    };
    for (size_t i = 0; i < sizeof encs / sizeof *encs; i++) {
        struct Raw r = enc_text(encs[i], "тест тест");
        ASSERT_TRUE(r.bytes);
        BrdEncoding got = detect(&r, BRD_HINT_NONE);
        ASSERT_TRUE(got != BRD_ENC_UTF16_LE && got != BRD_ENC_UTF16_BE);
        free(r.bytes);
    }
}

/* ── single-byte scoring ────────────────────────────────────────────── */

UTEST(detect, Cyrillic1251WithTypography)
{
    struct Raw r = enc_text(BRD_ENC_CP1251,
        "Файл «отчёт» подготовлен — все проверки пройдены, ошибки не "
        "обнаружены. Сумма составляет 1234 рубля.");
    ASSERT_TRUE(r.bytes);
    ASSERT_EQ(BRD_ENC_CP1251, detect(&r, BRD_HINT_NONE));
    free(r.bytes);
}

UTEST(detect, CyrillicKoi8)
{
    struct Raw r = enc_text(BRD_ENC_KOI8_R,
        "Программа вычисляет сумму чисел и выводит результат в файл. "
        "При ошибке следует повторить ввод и проверить данные ещё раз.");
    ASSERT_TRUE(r.bytes);
    ASSERT_EQ(BRD_ENC_KOI8_R, detect(&r, BRD_HINT_NONE));
    free(r.bytes);
}

UTEST(detect, PseudoGraphics866)
{
    /* a frame + shading strip like Codepages.txt/PSEWDO1.TXT */
    const uint8_t art[] = {
        0xC9, 0xCD, 0xBB, 0xC8, 0xCA, 0xCD, 0xCE, 0xD4, '\r', '\n',
        0xB2, 0xB2, 0xB0, 0xB0, 0xB3, 0xB3, 0xB4, 0xB4, ' ', 'X',
        0xC4, 0xB3, 0xDB, 0xB0, '\r', '\n',
        0xD9, 0xCD, 0xBC, ' ', 'a', 'b', 'c', 'd', 'e', 'f', '\r', '\n',
    };
    ASSERT_EQ(BRD_ENC_CP866, brd_detect_no_bom(art, sizeof art,
                                               BRD_HINT_NONE));
}

UTEST(detect, CyrillicShort1251Wins)
{
    struct Raw r = enc_text(BRD_ENC_CP1251, "тест тест");
    ASSERT_TRUE(r.bytes);
    ASSERT_EQ(BRD_ENC_CP1251, detect(&r, BRD_HINT_NONE));
    free(r.bytes);
}

UTEST(detect, ExtHintBreaksTheTie)
{
    /* byte E5 scores identically under 1251 (Cyrillic e) and koi8 (Cyrillic E) = 85, while
     * 866 reads it as Cyrillic ha = 9; three of them (lead-3, lead-3, cut) form a
     * real tie the ext hint must decide */
    const uint8_t buf[] = { 0xE5, 0xE5, 0xE5 };
    ASSERT_EQ(BRD_ENC_CP1251, brd_detect_no_bom(buf, sizeof buf,
                                                BRD_HINT_NONE));
    ASSERT_EQ(BRD_ENC_CP866, brd_detect_no_bom(buf, sizeof buf,
                                               BRD_HINT_CP866));
}

/* ── real assets ────────────────────────────────────────────────────── */

static uint8_t *load_asset(const char *name, size_t *out_len)
{
    char path[512];
    if (!asset_find_path(name, path, sizeof path)) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 2);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return NULL; }
    buf[sz] = 0; buf[sz + 1] = 0;
    *out_len = got;
    return buf;
}

UTEST(detect, AssetKoi8Txt)
{
    size_t n = 0;
    uint8_t *buf = load_asset("KOI8.TXT", &n);
    ASSERT_TRUE(buf != NULL);   /* synthetic koi8-r text (tools/gen_encoding_samples.py) */
    ASSERT_EQ(BRD_ENC_KOI8_R, brd_detect_no_bom(buf, n, BRD_HINT_NONE));
    free(buf);
}

UTEST(detect, AssetOem866)
{
    size_t n = 0;
    uint8_t *buf = load_asset("oem866.txt", &n);
    ASSERT_TRUE(buf != NULL);
    ASSERT_EQ(BRD_ENC_CP866, brd_detect_no_bom(buf, n, BRD_HINT_NONE));
    free(buf);
}

UTEST(detect, AssetWin1251)
{
    size_t n = 0;
    uint8_t *buf = load_asset("win1251.txt", &n);
    ASSERT_TRUE(buf != NULL);
    ASSERT_EQ(BRD_ENC_CP1251, brd_detect_no_bom(buf, n, BRD_HINT_NONE));
    free(buf);
}

UTEST(detect, AssetPseudoGraph866)
{
    size_t n = 0;
    uint8_t *buf = load_asset("PSEWDO1.TXT", &n);
    ASSERT_TRUE(buf != NULL);
    ASSERT_EQ(BRD_ENC_CP866, brd_detect_no_bom(buf, n, BRD_HINT_NONE));
    free(buf);
}

UTEST(detect, AssetCodepagesMixedMajor866)
{
    size_t n = 0;
    uint8_t *buf = load_asset("Codepages.txt", &n);
    ASSERT_TRUE(buf != NULL);
    ASSERT_EQ(BRD_ENC_CP866, brd_detect_no_bom(buf, n, BRD_HINT_NONE));
    free(buf);
}

UTEST(detect, AssetUtf8MinifiedJs)
{
    size_t n = 0;
    uint8_t *buf = load_asset("sample_minified.js", &n);
    ASSERT_TRUE(buf != NULL);
    ASSERT_EQ(BRD_ENC_UTF8, brd_detect_no_bom(buf, n, BRD_HINT_NONE));
    free(buf);
}

UTEST(detect, AssetUtf16NoBomCyrillic)
{
    size_t n = 0;
    uint8_t *buf = load_asset("utf16_no_bom.txt", &n);
    ASSERT_TRUE(buf != NULL);
    ASSERT_EQ(BRD_ENC_UTF16_LE, brd_detect_no_bom(buf, n, BRD_HINT_NONE));
    free(buf);
}

UTEST(detect, AssetF2e5IsCp1251)
{
    size_t n = 0;
    uint8_t *buf = load_asset("f2e5.txt", &n);
    ASSERT_TRUE(buf != NULL);
    ASSERT_EQ(5, n);   /* F2 E5 F1 F2 98: 1251 has a 0x98 escape */
    ASSERT_EQ(BRD_ENC_CP1251, brd_detect_no_bom(buf, n, BRD_HINT_NONE));
    free(buf);
}

UTEST_MAIN()