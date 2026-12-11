/*
 * tests/test_brd_file.c — line index tests (text_buf is the file already
 * decoded into internal bytes; offsets/lengths below are internal).
 */

#include "utest.h"
#include "core/brd_file.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

UTEST(file, EncListStableOrderAndNames)
{
    const BrdEncoding *list;
    size_t n = 0;
    brd_enc_list(&list, &n);
    ASSERT_EQ(6u, n);
    ASSERT_EQ(BRD_ENC_UTF8, list[0]);
    ASSERT_EQ(BRD_ENC_UTF16_LE, list[1]);
    ASSERT_EQ(BRD_ENC_UTF16_BE, list[2]);
    ASSERT_EQ(BRD_ENC_CP1251, list[3]);
    ASSERT_EQ(BRD_ENC_CP866, list[4]);
    ASSERT_EQ(BRD_ENC_KOI8_R, list[5]);
    ASSERT_EQ(6u, brd_enc_count());
    for (size_t i = 0; i < n; i++) {
        ASSERT_STRNE("Unknown", brd_enc_name(list[i]));
        ASSERT_TRUE(brd_enc_is_valid((int)list[i]));
    }
    ASSERT_FALSE(brd_enc_is_valid(BRD_ENC_AUTO));
    ASSERT_FALSE(brd_enc_is_valid(99));
}

static BrdFile *make_file_n(const uint8_t *bytes, size_t n)
{
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    memcpy(buf, bytes, n);
    buf[n]     = 0;
    buf[n + 1] = 0;
    return brd_file_from_mem(buf, n);
}

static BrdFile *force_file(const uint8_t *bytes, size_t n, BrdEncoding enc)
{
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    memcpy(buf, bytes, n);
    buf[n]     = 0;
    buf[n + 1] = 0;
    return brd_file_from_mem_force(buf, n, enc);
}

/* ── UTF-8 / 8-bit ───────────────────────────────────────────────────── */

UTEST(file, MixedEolUtf8)
{
    const uint8_t raw[] = "a\r\nb\rc\nd";
    BrdFile *f = make_file_n(raw, sizeof raw - 1);
    ASSERT_TRUE(f != NULL);
    ASSERT_FALSE(f->is_binary);
    ASSERT_EQ(BRD_ENC_UTF8, f->encoding);
    ASSERT_EQ(0, f->bom_len);
    ASSERT_EQ(4, f->line_count);

    ASSERT_EQ(0u, f->line_index[0].off);
    ASSERT_EQ(1u, f->line_index[0].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->line_index[0].eol);

    ASSERT_EQ(3u, f->line_index[1].off);
    ASSERT_EQ(1u, f->line_index[1].len);
    ASSERT_EQ(BRD_EOL_CR, f->line_index[1].eol);

    ASSERT_EQ(5u, f->line_index[2].off);
    ASSERT_EQ(1u, f->line_index[2].len);
    ASSERT_EQ(BRD_EOL_LF, f->line_index[2].eol);

    ASSERT_EQ(7u, f->line_index[3].off);
    ASSERT_EQ(1u, f->line_index[3].len);
    ASSERT_EQ(BRD_EOL_NONE, f->line_index[3].eol);

    brd_file_close(f);
}

UTEST(file, FileEndingWithEolGetsTrailingEmptyLine)
{
    const uint8_t raw[] = "a\r\n";
    BrdFile *f = make_file_n(raw, 3);
    ASSERT_EQ(2, f->line_count);
    ASSERT_EQ(0u, f->line_index[0].off);
    ASSERT_EQ(1u, f->line_index[0].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->line_index[0].eol);
    /* the index closes with the empty unterminated line (len 0, 0 bytes
     * on save) */
    ASSERT_EQ(3u, f->line_index[1].off);
    ASSERT_EQ(0u, f->line_index[1].len);
    ASSERT_EQ(BRD_EOL_NONE, f->line_index[1].eol);
    brd_file_close(f);
}

UTEST(file, AdjacentCrlfEolsKeepEmptyLines)
{
    /* \r\n immediately followed by \r\n: the second terminator must
     * start a new empty CRLF line, not leak into line content */
    const uint8_t raw[] = "\r\na\r\n\r\nb";
    BrdFile *f = make_file_n(raw, sizeof raw - 1);
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(4, f->line_count);

    ASSERT_EQ(0u, f->line_index[0].off);
    ASSERT_EQ(0u, f->line_index[0].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->line_index[0].eol);

    ASSERT_EQ(2u, f->line_index[1].off);
    ASSERT_EQ(1u, f->line_index[1].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->line_index[1].eol);

    ASSERT_EQ(5u, f->line_index[2].off);
    ASSERT_EQ(0u, f->line_index[2].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->line_index[2].eol);

    ASSERT_EQ(7u, f->line_index[3].off);
    ASSERT_EQ(1u, f->line_index[3].len);
    ASSERT_EQ(BRD_EOL_NONE, f->line_index[3].eol);

    brd_file_close(f);
}

UTEST(file, AdjacentLfEolsKeepEmptyLines)
{
    const uint8_t raw[] = "x\n\ny";
    BrdFile *f = make_file_n(raw, sizeof raw - 1);
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(3, f->line_count);

    ASSERT_EQ(0u, f->line_index[0].off);
    ASSERT_EQ(1u, f->line_index[0].len);
    ASSERT_EQ(BRD_EOL_LF, f->line_index[0].eol);

    ASSERT_EQ(2u, f->line_index[1].off);
    ASSERT_EQ(0u, f->line_index[1].len);
    ASSERT_EQ(BRD_EOL_LF, f->line_index[1].eol);

    ASSERT_EQ(3u, f->line_index[2].off);
    ASSERT_EQ(1u, f->line_index[2].len);
    ASSERT_EQ(BRD_EOL_NONE, f->line_index[2].eol);

    brd_file_close(f);
}

UTEST(file, EmptyFileYieldsOneEmptyLine)
{
    BrdFile *f = make_file_n((const uint8_t *)"", 0);
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(1, f->line_count);
    ASSERT_EQ(0u, f->line_index[0].len);
    brd_file_close(f);
}

UTEST(file, Utf8BomSkipped)
{
    const uint8_t raw[] = "\xEF\xBB\xBF" "a\nb\n";
    BrdFile *f = make_file_n(raw, sizeof raw - 1);
    ASSERT_EQ(BRD_ENC_UTF8, f->encoding);
    ASSERT_EQ(3, f->bom_len);
    ASSERT_EQ(3, f->line_count);          /* trailing empty line */
    ASSERT_EQ(0u, f->line_index[0].off);   /* the BOM is decoded away */
    ASSERT_EQ(1u, f->line_index[0].len);
    ASSERT_EQ(2u, f->line_index[1].off);
    ASSERT_EQ(1u, f->line_index[1].len);
    ASSERT_EQ(4u, f->line_index[2].off);
    ASSERT_EQ(0u, f->line_index[2].len);
    ASSERT_EQ(BRD_EOL_NONE, f->line_index[2].eol);
    brd_file_close(f);
}

UTEST(file, HighBytesAreNotEol)
{
    /* High bytes (e.g. 1251 text or broken UTF-8) never act as EOL for
     * the 8-bit scan; each broken byte decodes into a 3-byte escape. */
    const uint8_t raw[] = { 0xF1, '\r', '\n', 0xE2 };
    BrdFile *f = make_file_n(raw, 4);
    ASSERT_EQ(2, f->line_count);
    ASSERT_EQ(3u, f->line_index[0].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->line_index[0].eol);
    ASSERT_EQ(3u, f->line_index[1].len);
    ASSERT_EQ(BRD_EOL_NONE, f->line_index[1].eol);
    brd_file_close(f);
}

UTEST(file, NulInPrefixMeansBinaryButStillIndexed)
{
    uint8_t raw[16];
    memset(raw, 'x', sizeof raw);
    raw[3] = 0x00;
    BrdFile *f = make_file_n(raw, sizeof raw);
    ASSERT_TRUE(f->is_binary);
    /* opened as text: NUL is a valid codepoint and stays a single 0x00
     * byte internally — same length as the raw span, round-trip intact */
    ASSERT_EQ(1, f->line_count);
    ASSERT_TRUE(f->line_index != NULL);
    ASSERT_EQ(16u, f->line_index[0].len);
    brd_file_close(f);
}

/* ── UTF-16 ──────────────────────────────────────────────────────────── */

static void put16(uint8_t *p, uint32_t u, bool be)
{
    if (be) { p[0] = (uint8_t)(u >> 8); p[1] = (uint8_t)u; }
    else    { p[0] = (uint8_t)u; p[1] = (uint8_t)(u >> 8); }
}

UTEST(file, Utf16LeBomAndScan)
{
    uint8_t raw[64];
    size_t n = 0;
    put16(raw + n, 0xFEFF, false); n += 2;   /* BOM as FF FE */
    put16(raw + n, 'A', false);    n += 2;
    put16(raw + n, 0x000D, false); n += 2;
    put16(raw + n, 0x000A, false); n += 2;
    put16(raw + n, 'B', false);    n += 2;
    put16(raw + n, 0x000A, false); n += 2;

    BrdFile *f = make_file_n(raw, n);
    ASSERT_EQ(BRD_ENC_UTF16_LE, f->encoding);
    ASSERT_EQ(2, f->bom_len);
    ASSERT_FALSE(f->is_binary);   /* NULs in UTF-16 are normal */
    ASSERT_EQ(3, f->line_count);  /* trailing empty line */

    /* decoded to "A\r\nB\n": offsets are internal-UTF-8 */
    ASSERT_EQ(0u, f->line_index[0].off);
    ASSERT_EQ(1u, f->line_index[0].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->line_index[0].eol);

    ASSERT_EQ(3u, f->line_index[1].off);
    ASSERT_EQ(1u, f->line_index[1].len);
    ASSERT_EQ(BRD_EOL_LF, f->line_index[1].eol);

    ASSERT_EQ(5u, f->line_index[2].off);
    ASSERT_EQ(0u, f->line_index[2].len);
    ASSERT_EQ(BRD_EOL_NONE, f->line_index[2].eol);
    brd_file_close(f);
}

UTEST(file, Utf16BeBomScan)
{
    uint8_t raw[16];
    size_t n = 0;
    put16(raw + n, 0xFEFF, true); n += 2;   /* BOM as FE FF */
    put16(raw + n, 'A', true);    n += 2;
    put16(raw + n, 0x000D, true); n += 2;
    put16(raw + n, 0x000A, true); n += 2;
    put16(raw + n, 'B', true);    n += 2;

    BrdFile *f = make_file_n(raw, n);
    ASSERT_EQ(BRD_ENC_UTF16_BE, f->encoding);
    ASSERT_EQ(2, f->bom_len);
    ASSERT_EQ(2, f->line_count);

    ASSERT_EQ(0u, f->line_index[0].off);
    ASSERT_EQ(1u, f->line_index[0].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->line_index[0].eol);

    ASSERT_EQ(3u, f->line_index[1].off);
    ASSERT_EQ(1u, f->line_index[1].len);
    ASSERT_EQ(BRD_EOL_NONE, f->line_index[1].eol);
    brd_file_close(f);
}

UTEST(file, Utf16OddTailByteIsNotAnEol)
{
    /* 'A' + one stray 0x0D byte: the stray byte decodes into a 3-byte
     * escape inside the final line's span — it is never a line break */
    uint8_t raw[8];
    size_t n = 0;
    put16(raw + n, 0xFEFF, false); n += 2;
    put16(raw + n, 'A', false);    n += 2;
    raw[n++] = 0x0D;   /* odd tail */

    BrdFile *f = make_file_n(raw, n);
    ASSERT_EQ(BRD_ENC_UTF16_LE, f->encoding);
    ASSERT_EQ(1, f->line_count);
    ASSERT_EQ(4u, f->line_index[0].len);   /* 'A' (1) + escape (3) */
    ASSERT_EQ(BRD_EOL_NONE, f->line_index[0].eol);
    brd_file_close(f);
}

UTEST(file, Utf16Lone0AByteAtOddOffsetIsNotLf)
{
    uint8_t raw[8];
    size_t n = 0;
    put16(raw + n, 0xFEFF, false); n += 2;
    put16(raw + n, 'A', false);    n += 2;
    raw[n++] = 0x0A;   /* odd stray LF byte */

    BrdFile *f = make_file_n(raw, n);
    ASSERT_EQ(1, f->line_count);
    ASSERT_EQ(BRD_EOL_NONE, f->line_index[0].eol);
    brd_file_close(f);
}

UTEST(file, Utf16BeBomDetected)
{
    const uint8_t bom[] = { 0xFE, 0xFF };
    BrdFile *f = make_file_n(bom, 2);
    ASSERT_EQ(BRD_ENC_UTF16_BE, f->encoding);
    ASSERT_EQ(2, f->bom_len);
    ASSERT_EQ(1, f->line_count);   /* BOM only -> one empty line */
    ASSERT_EQ(0u, f->line_index[0].off);
    ASSERT_EQ(0u, f->line_index[0].len);
    brd_file_close(f);
}

UTEST(file, ForcedEncodingBomRules)
{
    /* force never lets a BOM choose the encoding; a BOM matching the
     * forced enc is consumed, a foreign one is plain data */
    const uint8_t le_bom[] = { 0xFF, 0xFE, 'A', 0x00 };

    BrdFile *f = make_file_n(le_bom, sizeof le_bom);
    ASSERT_EQ(BRD_ENC_UTF16_LE, f->encoding);   /* auto: BOM wins */
    ASSERT_EQ(2, f->bom_len);
    brd_file_close(f);

    f = force_file(le_bom, sizeof le_bom, BRD_ENC_UTF16_LE);
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(BRD_ENC_UTF16_LE, f->encoding);
    ASSERT_EQ(2, f->bom_len);                   /* matching BOM consumed */
    ASSERT_EQ(1u, f->line_index[0].len);         /* unit 'A', no U+FFFE */
    brd_file_close(f);

    f = force_file(le_bom, sizeof le_bom, BRD_ENC_CP1251);
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(BRD_ENC_CP1251, f->encoding);
    ASSERT_EQ(0, f->bom_len);                   /* foreign BOM is data */
    /* FF/FE become two 1251 letters (2 internal bytes each) + 'A' + NUL */
    ASSERT_EQ(6u, f->line_index[0].len);
    brd_file_close(f);

    const uint8_t u8_bom[] = { 0xEF, 0xBB, 0xBF, 'a' };
    f = force_file(u8_bom, sizeof u8_bom, BRD_ENC_UTF8);
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(BRD_ENC_UTF8, f->encoding);
    ASSERT_EQ(3, f->bom_len);                   /* matching BOM consumed */
    ASSERT_EQ(1u, f->line_index[0].len);
    brd_file_close(f);
}

UTEST(file, LoadDiagnosticsUtf16)
{
    const uint8_t odd[] = { 0x41, 0x00, 0x41 };
    BrdFile *f = force_file(odd, sizeof odd, BRD_ENC_UTF16_LE);
    ASSERT_TRUE(f != NULL);
    ASSERT_TRUE(f->odd_tail);
    ASSERT_EQ(1u, f->escape_count);
    ASSERT_FALSE(f->is_binary);
    ASSERT_EQ(4u, f->line_index[0].len);   /* 'A' + one 3-byte escape */
    brd_file_close(f);

    const uint8_t lone[] = { 0x41, 0x00, 0x00, 0xD8 };
    f = force_file(lone, sizeof lone, BRD_ENC_UTF16_LE);
    ASSERT_TRUE(f != NULL);
    ASSERT_FALSE(f->odd_tail);
    ASSERT_EQ(2u, f->escape_count);
    ASSERT_FALSE(f->is_binary);
    brd_file_close(f);
}

UTEST(file, LoadDiagnosticsOtherEncodings)
{
    const uint8_t bad_utf8[] = { 0xE4, 0x41 };
    BrdFile *f = force_file(bad_utf8, sizeof bad_utf8, BRD_ENC_UTF8);
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(1u, f->escape_count);
    ASSERT_FALSE(f->odd_tail);
    brd_file_close(f);

    const uint8_t bad_1251[] = { 0x98 };
    f = force_file(bad_1251, sizeof bad_1251, BRD_ENC_CP1251);
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(1u, f->escape_count);
    ASSERT_FALSE(f->odd_tail);
    brd_file_close(f);
}

UTEST(file, Utf16BinaryDetection)
{
    const uint8_t text[] = { 'H', 0, 'e', 0, 'l', 0, 'l', 0, 'o', 0 };
    BrdFile *f = force_file(text, sizeof text, BRD_ENC_UTF16_LE);
    ASSERT_TRUE(f != NULL);
    ASSERT_FALSE(f->is_binary);
    brd_file_close(f);

    const uint8_t cyr[] = { 0x1F, 0x04, 0x40, 0x04 };   /* Cyrillic PE, ER */
    f = force_file(cyr, sizeof cyr, BRD_ENC_UTF16_LE);
    ASSERT_TRUE(f != NULL);
    ASSERT_FALSE(f->is_binary);
    brd_file_close(f);

    uint8_t bin[64];
    for (int i = 0; i < 32; i++) {
        bin[2 * i]     = (uint8_t)i;
        bin[2 * i + 1] = 0;
    }
    f = force_file(bin, sizeof bin, BRD_ENC_UTF16_LE);
    ASSERT_TRUE(f != NULL);
    ASSERT_TRUE(f->is_binary);
    brd_file_close(f);
}

UTEST(file, SliceCompleteLen)
{
    const uint8_t u2[] = { 'A', 0xC3, 0xA9 };
    ASSERT_EQ(1u, brd_file_slice_complete_len(BRD_ENC_UTF8, u2, 2));
    ASSERT_EQ(3u, brd_file_slice_complete_len(BRD_ENC_UTF8, u2, 3));

    const uint8_t u3[] = { 0xE4, 0xBD, 0xA0 };
    ASSERT_EQ(0u, brd_file_slice_complete_len(BRD_ENC_UTF8, u3, 1));
    ASSERT_EQ(0u, brd_file_slice_complete_len(BRD_ENC_UTF8, u3, 2));
    ASSERT_EQ(3u, brd_file_slice_complete_len(BRD_ENC_UTF8, u3, 3));

    const uint8_t u4[] = { 0xF0, 0x9F, 0x9A, 0x80 };
    ASSERT_EQ(0u, brd_file_slice_complete_len(BRD_ENC_UTF8, u4, 1));
    ASSERT_EQ(0u, brd_file_slice_complete_len(BRD_ENC_UTF8, u4, 2));
    ASSERT_EQ(0u, brd_file_slice_complete_len(BRD_ENC_UTF8, u4, 3));
    ASSERT_EQ(4u, brd_file_slice_complete_len(BRD_ENC_UTF8, u4, 4));

    /* an invalid sequence is data, not a cut */
    const uint8_t bad[] = { 0xE4, 'A' };
    ASSERT_EQ(2u, brd_file_slice_complete_len(BRD_ENC_UTF8, bad, 2));

    const uint8_t le[] = { 0x41, 0x00, 0x3D, 0xD8, 0x00, 0xDE };
    ASSERT_EQ(2u, brd_file_slice_complete_len(BRD_ENC_UTF16_LE, le, 4));
    ASSERT_EQ(2u, brd_file_slice_complete_len(BRD_ENC_UTF16_LE, le, 5));
    ASSERT_EQ(6u, brd_file_slice_complete_len(BRD_ENC_UTF16_LE, le, 6));
    ASSERT_EQ(2u, brd_file_slice_complete_len(BRD_ENC_UTF16_LE, le, 3));

    const uint8_t be[] = { 0x00, 0x41, 0xD8, 0x3D, 0xDE, 0x00 };
    ASSERT_EQ(2u, brd_file_slice_complete_len(BRD_ENC_UTF16_BE, be, 4));
    ASSERT_EQ(6u, brd_file_slice_complete_len(BRD_ENC_UTF16_BE, be, 6));

    ASSERT_EQ(3u, brd_file_slice_complete_len(BRD_ENC_CP1251, u2, 3));
    ASSERT_EQ(3u, brd_file_slice_complete_len(BRD_ENC_UTF8, u3, 3));
}

UTEST(file, Utf16BinaryProbe)
{
    /* read a real PE image; never execute it */
    FILE *fp = fopen("test_core.exe", "rb");
    if (!fp) return;
    uint8_t buf[65536];
    size_t n = fread(buf, 1, sizeof buf, fp);
    fclose(fp);
    if (n < 4096) return;

    uint8_t *raw = (uint8_t *)malloc(n + 2);
    ASSERT_TRUE(raw != NULL);
    memcpy(raw, buf, n);
    raw[n]     = 0;
    raw[n + 1] = 0;

    BrdFile *f = brd_file_from_mem_force(raw, n, BRD_ENC_UTF16_LE);
    ASSERT_TRUE(f != NULL);
    ASSERT_TRUE(f->is_binary);
    brd_file_close(f);
}

UTEST(file, SourcePointBomEol)
{
    /* UTF-16 LE BOM; the body is A, LF, B */
    const uint8_t raw[] = { 0xFF, 0xFE, 0x41, 0x00, 0x0A, 0x00, 0x42, 0x00 };
    BrdFile *f = make_file_n(raw, sizeof raw);
    ASSERT_TRUE(f != NULL);

    int line = -1;
    uint32_t col = 99;
    bool end = true;
    ASSERT_TRUE(brd_file_source_point(f, 0, &line, &col, &end));
    ASSERT_EQ(0, line); ASSERT_EQ(0u, col);     /* BOM prefix */
    ASSERT_TRUE(brd_file_source_point(f, 2, &line, &col, &end));
    ASSERT_EQ(0, line); ASSERT_EQ(0u, col); ASSERT_FALSE(end);
    ASSERT_TRUE(brd_file_source_point(f, 4, &line, &col, &end));
    ASSERT_EQ(0, line); ASSERT_EQ(1u, col); ASSERT_TRUE(end);   /* LF start */
    ASSERT_TRUE(brd_file_source_point(f, 5, &line, &col, &end));
    ASSERT_EQ(0, line); ASSERT_EQ(1u, col); ASSERT_TRUE(end);   /* second byte */
    ASSERT_TRUE(brd_file_source_point(f, 6, &line, &col, &end));
    ASSERT_EQ(1, line); ASSERT_EQ(0u, col); ASSERT_FALSE(end);
    ASSERT_TRUE(brd_file_source_point(f, 8, &line, &col, &end));
    ASSERT_EQ(1, line); ASSERT_EQ(1u, col); ASSERT_TRUE(end);   /* body end */
    brd_file_close(f);
}

UTEST(file, SourceLineStartEmptyLine)
{
    const uint8_t empty_last[] = "a\n";
    BrdFile *f = make_file_n(empty_last, sizeof empty_last - 1);
    ASSERT_TRUE(f != NULL);
    int line = -1;
    ASSERT_TRUE(brd_file_source_line_start(f, 2, &line));
    ASSERT_EQ(1, line);                         /* the trailing empty line */
    uint32_t col = 99;
    bool end = false;
    ASSERT_TRUE(brd_file_source_point(f, 2, &line, &col, &end));
    ASSERT_EQ(1, line); ASSERT_EQ(0u, col); ASSERT_TRUE(end);
    brd_file_close(f);

    const uint8_t crlf[] = "a\r\nb";
    f = make_file_n(crlf, sizeof crlf - 1);
    ASSERT_TRUE(f != NULL);
    ASSERT_TRUE(brd_file_source_line_start(f, 1, &line));
    ASSERT_EQ(0, line);                         /* CR starts the EOL */
    ASSERT_TRUE(brd_file_source_line_start(f, 2, &line));
    ASSERT_EQ(1, line);                         /* LF inside the gap */
    ASSERT_TRUE(brd_file_source_line_start(f, 3, &line));
    ASSERT_EQ(1, line);                         /* next content byte */
    brd_file_close(f);
}

UTEST_MAIN()
