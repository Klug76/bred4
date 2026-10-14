/*
 * tests/test_brd_file.c — raw line index tests (encoding-aware scanner).
 */

#include "utest.h"
#include "core/brd_file.h"
#include <string.h>
#include <stdlib.h>

static BrdFile *make_file_n(const uint8_t *bytes, size_t n)
{
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    memcpy(buf, bytes, n);
    buf[n]     = 0;
    buf[n + 1] = 0;
    return brd_file_from_mem(buf, n);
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

    ASSERT_EQ(0u, f->raw_lines[0].off);
    ASSERT_EQ(1u, f->raw_lines[0].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->raw_lines[0].eol);

    ASSERT_EQ(3u, f->raw_lines[1].off);
    ASSERT_EQ(1u, f->raw_lines[1].len);
    ASSERT_EQ(BRD_EOL_CR, f->raw_lines[1].eol);

    ASSERT_EQ(5u, f->raw_lines[2].off);
    ASSERT_EQ(1u, f->raw_lines[2].len);
    ASSERT_EQ(BRD_EOL_LF, f->raw_lines[2].eol);

    ASSERT_EQ(7u, f->raw_lines[3].off);
    ASSERT_EQ(1u, f->raw_lines[3].len);
    ASSERT_EQ(BRD_EOL_NONE, f->raw_lines[3].eol);

    brd_file_close(f);
}

UTEST(file, FileEndingWithEolGetsTrailingEmptyLine)
{
    const uint8_t raw[] = "a\r\n";
    BrdFile *f = make_file_n(raw, 3);
    ASSERT_EQ(2, f->line_count);
    ASSERT_EQ(0u, f->raw_lines[0].off);
    ASSERT_EQ(1u, f->raw_lines[0].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->raw_lines[0].eol);
    /* the index closes with the empty unterminated line (len 0, 0 bytes
     * on save) */
    ASSERT_EQ(3u, f->raw_lines[1].off);
    ASSERT_EQ(0u, f->raw_lines[1].len);
    ASSERT_EQ(BRD_EOL_NONE, f->raw_lines[1].eol);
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

    ASSERT_EQ(0u, f->raw_lines[0].off);
    ASSERT_EQ(0u, f->raw_lines[0].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->raw_lines[0].eol);

    ASSERT_EQ(2u, f->raw_lines[1].off);
    ASSERT_EQ(1u, f->raw_lines[1].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->raw_lines[1].eol);

    ASSERT_EQ(5u, f->raw_lines[2].off);
    ASSERT_EQ(0u, f->raw_lines[2].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->raw_lines[2].eol);

    ASSERT_EQ(7u, f->raw_lines[3].off);
    ASSERT_EQ(1u, f->raw_lines[3].len);
    ASSERT_EQ(BRD_EOL_NONE, f->raw_lines[3].eol);

    brd_file_close(f);
}

UTEST(file, AdjacentLfEolsKeepEmptyLines)
{
    const uint8_t raw[] = "x\n\ny";
    BrdFile *f = make_file_n(raw, sizeof raw - 1);
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(3, f->line_count);

    ASSERT_EQ(0u, f->raw_lines[0].off);
    ASSERT_EQ(1u, f->raw_lines[0].len);
    ASSERT_EQ(BRD_EOL_LF, f->raw_lines[0].eol);

    ASSERT_EQ(2u, f->raw_lines[1].off);
    ASSERT_EQ(0u, f->raw_lines[1].len);
    ASSERT_EQ(BRD_EOL_LF, f->raw_lines[1].eol);

    ASSERT_EQ(3u, f->raw_lines[2].off);
    ASSERT_EQ(1u, f->raw_lines[2].len);
    ASSERT_EQ(BRD_EOL_NONE, f->raw_lines[2].eol);

    brd_file_close(f);
}

UTEST(file, EmptyFileYieldsOneEmptyLine)
{
    BrdFile *f = make_file_n((const uint8_t *)"", 0);
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(1, f->line_count);
    ASSERT_EQ(0u, f->raw_lines[0].len);
    brd_file_close(f);
}

UTEST(file, Utf8BomSkipped)
{
    const uint8_t raw[] = "\xEF\xBB\xBF" "a\nb\n";
    BrdFile *f = make_file_n(raw, sizeof raw - 1);
    ASSERT_EQ(BRD_ENC_UTF8, f->encoding);
    ASSERT_EQ(3, f->bom_len);
    ASSERT_EQ(3, f->line_count);          /* trailing empty line */
    ASSERT_EQ(3u, f->raw_lines[0].off);   /* after BOM */
    ASSERT_EQ(1u, f->raw_lines[0].len);
    ASSERT_EQ(5u, f->raw_lines[1].off);
    ASSERT_EQ(1u, f->raw_lines[1].len);
    ASSERT_EQ(7u, f->raw_lines[2].off);
    ASSERT_EQ(0u, f->raw_lines[2].len);
    ASSERT_EQ(BRD_EOL_NONE, f->raw_lines[2].eol);
    brd_file_close(f);
}

UTEST(file, HighBytesAreNotEol)
{
    /* High bytes (e.g. 1251 text or broken UTF-8) never act as EOL for
     * the 8-bit scan; CR/LF bytes are always single-byte chars there. */
    const uint8_t raw[] = { 0xF1, '\r', '\n', 0xE2 };
    BrdFile *f = make_file_n(raw, 4);
    ASSERT_EQ(2, f->line_count);
    ASSERT_EQ(1u, f->raw_lines[0].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->raw_lines[0].eol);
    ASSERT_EQ(1u, f->raw_lines[1].len);
    ASSERT_EQ(BRD_EOL_NONE, f->raw_lines[1].eol);
    brd_file_close(f);
}

UTEST(file, NulInPrefixMeansBinary)
{
    uint8_t raw[16];
    memset(raw, 'x', sizeof raw);
    raw[3] = 0x00;
    BrdFile *f = make_file_n(raw, sizeof raw);
    ASSERT_TRUE(f->is_binary);
    ASSERT_EQ(0, f->line_count);   /* no index built for binary */
    ASSERT_TRUE(f->raw_lines == NULL);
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

    ASSERT_EQ(2u, f->raw_lines[0].off);
    ASSERT_EQ(2u, f->raw_lines[0].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->raw_lines[0].eol);

    ASSERT_EQ(8u, f->raw_lines[1].off);
    ASSERT_EQ(2u, f->raw_lines[1].len);
    ASSERT_EQ(BRD_EOL_LF, f->raw_lines[1].eol);

    ASSERT_EQ(12u, f->raw_lines[2].off);   /* after BOM + the final LF */
    ASSERT_EQ(0u, f->raw_lines[2].len);
    ASSERT_EQ(BRD_EOL_NONE, f->raw_lines[2].eol);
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

    ASSERT_EQ(2u, f->raw_lines[0].off);
    ASSERT_EQ(2u, f->raw_lines[0].len);
    ASSERT_EQ(BRD_EOL_CRLF, f->raw_lines[0].eol);

    ASSERT_EQ(8u, f->raw_lines[1].off);
    ASSERT_EQ(2u, f->raw_lines[1].len);
    ASSERT_EQ(BRD_EOL_NONE, f->raw_lines[1].eol);
    brd_file_close(f);
}

UTEST(file, Utf16OddTailByteIsNotAnEol)
{
    /* 'A' + one stray 0x0D byte: unit scan must not see CR — the stray
     * byte stays inside the final line's span. */
    uint8_t raw[8];
    size_t n = 0;
    put16(raw + n, 0xFEFF, false); n += 2;
    put16(raw + n, 'A', false);    n += 2;
    raw[n++] = 0x0D;   /* odd tail */

    BrdFile *f = make_file_n(raw, n);
    ASSERT_EQ(BRD_ENC_UTF16_LE, f->encoding);
    ASSERT_EQ(1, f->line_count);
    ASSERT_EQ(3u, f->raw_lines[0].len);   /* 'A' (2) + stray byte (1) */
    ASSERT_EQ(BRD_EOL_NONE, f->raw_lines[0].eol);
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
    ASSERT_EQ(BRD_EOL_NONE, f->raw_lines[0].eol);
    brd_file_close(f);
}

UTEST(file, Utf16BeBomDetected)
{
    const uint8_t bom[] = { 0xFE, 0xFF };
    BrdFile *f = make_file_n(bom, 2);
    ASSERT_EQ(BRD_ENC_UTF16_BE, f->encoding);
    ASSERT_EQ(2, f->bom_len);
    ASSERT_EQ(1, f->line_count);   /* BOM only -> one empty line */
    ASSERT_EQ(2u, f->raw_lines[0].off);
    ASSERT_EQ(0u, f->raw_lines[0].len);
    brd_file_close(f);
}

UTEST_MAIN()
