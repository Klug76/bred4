#include "utest.h"
#include <stdlib.h>
#include <string.h>

#include "platform/tty/tty_print_font.h"
#include "platform/tty/tty_print_font_blob.h"
#include "platform/tty/tty_print_pdf.h"
#include "test_print_tty_font_data.h"

/*
 * P1 scope: the TrueType reader and the PDF writer seen as bytes. No
 * platform I/O is involved; the fixtures are the synthetic fonts from
 * tools/gen_test_font.py plus the real embedded DejaVu blob.
 */

static bool has(const uint8_t *buf, uint32_t len, const char *needle)
{
    size_t n = strlen(needle);
    if (n > len) return false;
    for (uint32_t i = 0; i + n <= len; i++) {
        if (!memcmp(buf + i, needle, n)) return true;
    }
    return false;
}

static uint32_t find(const uint8_t *buf, uint32_t len, const char *needle)
{
    size_t n = strlen(needle);
    if (n > len) return UINT32_MAX;
    for (uint32_t i = 0; i + n <= len; i++) {
        if (!memcmp(buf + i, needle, n)) return i;
    }
    return UINT32_MAX;
}

static uint8_t *finish(TtyPrintPdf *p, uint32_t *len)
{
    uint8_t *out = tty_print_pdf_finish(p, len);
    tty_print_pdf_destroy(p);
    return out;
}

UTEST(Font, Fmt4Lookup)
{
    TtyPrintFont f;
    ASSERT_TRUE(tty_print_font_init(&f, test_font_fmt4, test_font_fmt4_len));
    ASSERT_EQ(2u, tty_print_font_gid(&f, 'A'));
    ASSERT_EQ(3u, tty_print_font_gid(&f, 'M'));
    ASSERT_EQ(6u, tty_print_font_gid(&f, 'W'));
    ASSERT_EQ(5u, tty_print_font_gid(&f, 0x0301));
    ASSERT_EQ(8u, tty_print_font_gid(&f, 0x0410));
    ASSERT_EQ(7u, tty_print_font_gid(&f, 0x25A1));
    ASSERT_EQ(0u, tty_print_font_gid(&f, 0x4F60));
    ASSERT_EQ(0u, tty_print_font_gid(&f, 0x1F600));
}

UTEST(Font, Fmt12Lookup)
{
    TtyPrintFont f;
    ASSERT_TRUE(tty_print_font_init(&f, test_font_fmt12, test_font_fmt12_len));
    ASSERT_EQ(2u, tty_print_font_gid(&f, 'A'));
    ASSERT_EQ(7u, tty_print_font_gid(&f, 0x1F600));
    ASSERT_EQ(0u, tty_print_font_gid(&f, 0x1F601));
}

UTEST(Font, MetricsAndAdvances)
{
    TtyPrintFont f;
    ASSERT_TRUE(tty_print_font_init(&f, test_font_fmt4, test_font_fmt4_len));
    ASSERT_EQ(2048u, f.units_per_em);
    ASSERT_EQ(1901, f.ascent);
    ASSERT_EQ(-483, f.descent);
    ASSERT_EQ(10u, f.num_glyphs);
    ASSERT_EQ(2466u, f.advance_max);
    ASSERT_EQ(1233u, tty_print_font_advance(&f, 2));
    ASSERT_EQ(0u, tty_print_font_advance(&f, 5));
    ASSERT_EQ(2466u, tty_print_font_advance(&f, 6));
    ASSERT_EQ(1233u, tty_print_font_advance(&f, 60000));
}

UTEST(Font, RejectsGarbage)
{
    TtyPrintFont f;
    uint8_t junk[64] = {0};
    ASSERT_FALSE(tty_print_font_init(&f, NULL, 0));
    ASSERT_FALSE(tty_print_font_init(&f, junk, sizeof junk));
    ASSERT_FALSE(tty_print_font_init(&f, test_font_fmt4, 32));
    uint8_t wrong[64];
    memcpy(wrong, test_font_fmt4, sizeof wrong);
    wrong[0] = 'O';
    wrong[1] = 'T';
    wrong[2] = 'T';
    wrong[3] = 'O';
    ASSERT_FALSE(tty_print_font_init(&f, wrong, sizeof wrong));
}

UTEST(Font, RealBlob)
{
    TtyPrintFont f;
    ASSERT_TRUE(tty_print_font_init(&f, tty_print_font_blob,
                                    tty_print_font_blob_len));
    ASSERT_EQ(2048u, f.units_per_em);
    ASSERT_EQ(1901, f.ascent);
    ASSERT_EQ(-483, f.descent);
    ASSERT_EQ(1233u, f.advance_max);
    ASSERT_NE(0u, tty_print_font_gid(&f, 'A'));
    ASSERT_NE(0u, tty_print_font_gid(&f, 0x0410));
    ASSERT_NE(0u, tty_print_font_gid(&f, 0x25A1));
    ASSERT_EQ(0u, tty_print_font_gid(&f, 0x4F60));
    ASSERT_EQ(1233u, tty_print_font_advance(&f, tty_print_font_gid(&f, 'A')));
    ASSERT_EQ(0u, tty_print_font_gid(&f, 0x10FFFF));
}

UTEST(Pdf, EmptyIsNull)
{
    TtyPrintFont f;
    ASSERT_TRUE(tty_print_font_init(&f, test_font_fmt4, test_font_fmt4_len));
    TtyPrintPdf *p = tty_print_pdf_create(&f, "TestMono", 595.28, 841.89, 10.0);
    ASSERT_TRUE(p != NULL);
    uint32_t len = 0;
    ASSERT_TRUE(tty_print_pdf_finish(p, &len) == NULL);
    tty_print_pdf_destroy(p);
}

UTEST(Pdf, CreateRejectsArguments)
{
    TtyPrintFont f;
    ASSERT_TRUE(tty_print_font_init(&f, test_font_fmt4, test_font_fmt4_len));
    ASSERT_TRUE(tty_print_pdf_create(NULL, "X", 1, 1, 10) == NULL);
    ASSERT_TRUE(tty_print_pdf_create(&f, NULL, 1, 1, 10) == NULL);
    ASSERT_TRUE(tty_print_pdf_create(&f, "", 1, 1, 10) == NULL);
    ASSERT_TRUE(tty_print_pdf_create(&f, "X", 0, 1, 10) == NULL);
    ASSERT_TRUE(tty_print_pdf_create(&f, "X", 1, 0, 10) == NULL);
    ASSERT_TRUE(tty_print_pdf_create(&f, "X", 1, 1, 0) == NULL);
}

UTEST(Pdf, DocumentStructure)
{
    TtyPrintFont f;
    ASSERT_TRUE(tty_print_font_init(&f, test_font_fmt4, test_font_fmt4_len));
    TtyPrintPdf *p = tty_print_pdf_create(&f, "TestMono", 595.28, 841.89, 10.0);
    ASSERT_TRUE(p != NULL);
    ASSERT_TRUE(tty_print_pdf_glyph(p, 56.69, 800.0, 2, 'A'));
    ASSERT_TRUE(tty_print_pdf_glyph(p, 62.71, 800.0, 6, 'W'));
    tty_print_pdf_page_end(p);
    ASSERT_TRUE(tty_print_pdf_glyph(p, 56.69, 788.36, 2, 'A'));
    tty_print_pdf_page_end(p);
    uint32_t len = 0;
    uint8_t *out = finish(p, &len);
    ASSERT_TRUE(out != NULL);
    ASSERT_TRUE(len > 1000);

    ASSERT_TRUE(has(out, len, "%PDF-1.4"));
    ASSERT_TRUE(has(out, len, "%%EOF"));
    ASSERT_TRUE(has(out, len, "/Type /Catalog"));
    ASSERT_TRUE(has(out, len, "/Count 2"));
    ASSERT_TRUE(has(out, len, "/MediaBox [0 0 595.28 841.89]"));
    ASSERT_TRUE(has(out, len, "/Subtype /Type0"));
    ASSERT_TRUE(has(out, len, "/Encoding /Identity-H"));
    ASSERT_TRUE(has(out, len, "/Subtype /CIDFontType2"));
    ASSERT_TRUE(has(out, len, "/CIDToGIDMap /Identity"));
    ASSERT_TRUE(has(out, len, "/DW 602"));
    ASSERT_TRUE(has(out, len, "6 [1204]"));
    ASSERT_TRUE(has(out, len, "/FontFile2"));
    ASSERT_TRUE(has(out, len, "/Length1 444"));
    ASSERT_TRUE(has(out, len, "/F1 10.00 Tf"));
    ASSERT_TRUE(has(out, len, "1 0 0 1 56.69 800.00 Tm <0002> Tj"));
    ASSERT_TRUE(has(out, len, "1 0 0 1 62.71 800.00 Tm <0006> Tj"));
    ASSERT_TRUE(has(out, len, "1 0 0 1 56.69 788.36 Tm <0002> Tj"));

    uint32_t xref = find(out, len, "startxref\n");
    ASSERT_NE(UINT32_MAX, xref);
    uint32_t off = 0;
    for (uint32_t i = xref + 10; out[i] >= '0' && out[i] <= '9'; i++)
        off = off * 10 + (uint32_t)(out[i] - '0');
    ASSERT_TRUE(off < len);
    ASSERT_TRUE(!memcmp(out + off, "xref", 4));

    free(out);
}

UTEST(Pdf, ToUnicode)
{
    TtyPrintPdf *p;
    {
        TtyPrintFont f;
    ASSERT_TRUE(tty_print_font_init(&f, test_font_fmt4, test_font_fmt4_len));
        p = tty_print_pdf_create(&f, "TestMono", 595.28, 841.89, 10.0);
        ASSERT_TRUE(p != NULL);
        ASSERT_TRUE(tty_print_pdf_glyph(p, 10, 10, 2, 'A'));
        ASSERT_TRUE(tty_print_pdf_glyph(p, 20, 10, 8, 0x0410));
        ASSERT_TRUE(tty_print_pdf_glyph(p, 30, 10, 7, 0x1F600));
        uint32_t len = 0;
        uint8_t *out = tty_print_pdf_finish(p, &len);
        ASSERT_TRUE(out != NULL);
        ASSERT_TRUE(has(out, len, "<0002> <0041>"));
        ASSERT_TRUE(has(out, len, "<0008> <0410>"));
        ASSERT_TRUE(has(out, len, "<0007> <D83DDE00>"));
        free(out);
    }
    tty_print_pdf_destroy(p);
}

UTEST(Pdf, ColorRuns)
{
    TtyPrintFont f;
    ASSERT_TRUE(tty_print_font_init(&f, test_font_fmt4, test_font_fmt4_len));
    TtyPrintPdf *p = tty_print_pdf_create(&f, "TestMono", 595.28, 841.89, 10.0);
    ASSERT_TRUE(p != NULL);
    ASSERT_TRUE(tty_print_pdf_set_color(p, 0xCD, 0x31, 0x31));
    ASSERT_TRUE(tty_print_pdf_glyph(p, 10, 10, 2, 'A'));
    ASSERT_TRUE(tty_print_pdf_set_color(p, 0, 0, 0));
    ASSERT_TRUE(tty_print_pdf_glyph(p, 20, 10, 3, 'M'));
    uint32_t len = 0;
    uint8_t *out = finish(p, &len);
    ASSERT_TRUE(out != NULL);
    ASSERT_TRUE(has(out, len, "205 49 49 rg"));
    ASSERT_TRUE(has(out, len, "0 0 0 rg"));
    free(out);
}

UTEST(Pdf, ImplicitPageBegin)
{
    TtyPrintFont f;
    ASSERT_TRUE(tty_print_font_init(&f, test_font_fmt4, test_font_fmt4_len));
    TtyPrintPdf *p = tty_print_pdf_create(&f, "TestMono", 595.28, 841.89, 10.0);
    ASSERT_TRUE(p != NULL);
    ASSERT_TRUE(tty_print_pdf_glyph(p, 10, 10, 2, 'A'));
    uint32_t len = 0;
    uint8_t *out = finish(p, &len);
    ASSERT_TRUE(out != NULL);
    ASSERT_TRUE(has(out, len, "/Count 1"));
    free(out);
}

UTEST_MAIN()
