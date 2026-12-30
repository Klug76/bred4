#include "utest.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "core/brd_file.h"
#include "core/flo_pool.h"
#include "core/lex/brd_lex.h"
#include "platform/tty/tty_cli.h"
#include "platform/tty/tty_diag.h"
#include "platform/tty/tty_file_io.h"
#include "platform/tty/tty_print.h"
#include "platform/tty/tty_print_exec.h"
#include "platform/tty/tty_print_font.h"
#include "platform/tty/tty_print_font_blob.h"
#include "platform/tty/tty_print_pdf.h"
#include "test_print_tty_font_data.h"
#include "test_vmem.h"

/*
 * The TrueType reader and the PDF writer seen as bytes (synthetic fonts
 * from tools/gen_test_font.py plus the real embedded DejaVu blob), then
 * the job layer: real documents through brd_print, the lp seam faked at
 * tty_print_exec_set_backend, and the output checked as PDF bytes.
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

/* The footer is the last thing painted on a page: the last colour
 * operator of the PDF must be its explicit black. */
static bool last_color_is_black(const uint8_t *buf, uint32_t len)
{
    uint32_t last = UINT32_MAX;
    for (uint32_t i = 0; i + 3 <= len; i++) {
        if (!memcmp(buf + i, " rg", 3)) last = i;
    }
    if (last == UINT32_MAX || last < 5) return false;
    return memcmp(buf + last - 5, "0 0 0", 5) == 0;
}

static uint8_t *finish(TtyPrintPdf *p, uint32_t *len)
{
    uint8_t *out = tty_print_pdf_finish(p, len);
    tty_print_pdf_destroy(p);
    return out;
}

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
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

/* A format-4 glyphIdArray offset that points past the cmap table must
 * yield .notdef instead of reading a neighboring table (hmtx). */
UTEST(Font, Fmt4RejectsOutOfTableOffset)
{
    static uint8_t font[512];
    ASSERT_TRUE((size_t)test_font_fmt4_len <= sizeof font);
    memcpy(font, test_font_fmt4, test_font_fmt4_len);

    TtyPrintFont f;
    ASSERT_TRUE(tty_print_font_init(&f, font, test_font_fmt4_len));
    ASSERT_EQ(4u, f.cmap_fmt);
    ASSERT_EQ(2u, tty_print_font_gid(&f, 'A'));

    uint32_t seg2 = be16(font + f.cmap_sub + 6);
    uint32_t end = f.cmap_sub + 14;
    uint32_t start = end + seg2 + 2;
    uint32_t range = start + seg2 * 2;
    font[range + 2] = 0;    /* segment 1 is 'A'; aim its glyphIdArray */
    font[range + 3] = 126;  /* at the first hmtx advance (past cmap)  */
    ASSERT_EQ(0u, tty_print_font_gid(&f, 'A'));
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

/* Every in-use xref entry must point at its "<n> 0 obj" header. */
static bool pdf_xref_entries_ok(const uint8_t *buf, uint32_t len)
{
    uint32_t at = find(buf, len, "startxref\n");
    if (at == UINT32_MAX) return false;
    uint32_t xref = 0, p = at + 10;
    if (p >= len || buf[p] < '0' || buf[p] > '9') return false;
    while (p < len && buf[p] >= '0' && buf[p] <= '9')
        xref = xref * 10 + (uint32_t)(buf[p++] - '0');
    if (xref >= len || len - xref < 4 || memcmp(buf + xref, "xref", 4))
        return false;
    p = xref + 4;
    if (p >= len || buf[p] != '\n') return false;
    p++;
    if (p >= len || buf[p] != '0') return false;
    p++;
    if (p >= len || buf[p] != ' ') return false;
    p++;
    uint32_t count = 0;
    if (p >= len || buf[p] < '0' || buf[p] > '9') return false;
    while (p < len && buf[p] >= '0' && buf[p] <= '9')
        count = count * 10 + (uint32_t)(buf[p++] - '0');
    if (p >= len || buf[p] != '\n') return false;
    p++;
    if (count == 0 || (uint64_t)p + (uint64_t)count * 20 > len) return false;
    for (uint32_t k = 1; k < count; k++) {
        const uint8_t *e = buf + p + (size_t)k * 20;
        uint32_t off = 0;
        for (int d = 0; d < 10; d++) {
            if (e[d] < '0' || e[d] > '9') return false;
            off = off * 10 + (uint32_t)(e[d] - '0');
        }
        if (off == 0 || off >= len) return false;
        char want[24];
        int n = snprintf(want, sizeof want, "%u 0 obj", k);
        if (n <= 0 || (uint32_t)n > len - off) return false;
        if (memcmp(buf + off, want, (size_t)n) != 0) return false;
    }
    return true;
}

/* A failed ToUnicode build must fail the document, not leave an xref
 * entry at offset zero. Sweep every internal buffer growth. */
UTEST(Pdf, OomNeverEmitsInvalidXref)
{
    TtyPrintFont f;
    ASSERT_TRUE(tty_print_font_init(&f, test_font_fmt4, test_font_fmt4_len));

    TtyPrintPdf *p = tty_print_pdf_create(&f, "TestMono", 595.28, 841.89,
                                          10.0);
    ASSERT_TRUE(p != NULL);
    ASSERT_TRUE(tty_print_pdf_glyph(p, 56.69, 800.0, 2, 'A'));
    ASSERT_TRUE(tty_print_pdf_glyph(p, 56.69, 788.36, 8, 0x0410));
    tty_print_pdf_page_end(p);
    tty_print_pdf_debug_fail_alloc_at(0);
    uint32_t len = 0;
    uint8_t *out = tty_print_pdf_finish(p, &len);
    ASSERT_TRUE(out != NULL);
    ASSERT_TRUE(pdf_xref_entries_ok(out, len));
    free(out);
    tty_print_pdf_destroy(p);
    uint32_t total = tty_print_pdf_debug_alloc_count();
    ASSERT_TRUE(total > 0);

    bool all_valid = true, saw_null = false;
    for (uint32_t k = 1; k <= total && all_valid; k++) {
        p = tty_print_pdf_create(&f, "TestMono", 595.28, 841.89, 10.0);
        if (!p) {
            all_valid = false;
            break;
        }
        if (!tty_print_pdf_glyph(p, 56.69, 800.0, 2, 'A')
            || !tty_print_pdf_glyph(p, 56.69, 788.36, 8, 0x0410)) {
            all_valid = false;
        }
        tty_print_pdf_page_end(p);
        tty_print_pdf_debug_fail_alloc_at(k);
        out = tty_print_pdf_finish(p, &len);
        tty_print_pdf_debug_fail_alloc_at(0);
        if (out) {
            if (!pdf_xref_entries_ok(out, len)) all_valid = false;
            free(out);
        } else {
            saw_null = true;
        }
        tty_print_pdf_destroy(p);
    }
    tty_print_pdf_debug_fail_alloc_at(0);
    ASSERT_TRUE(all_valid);
    ASSERT_TRUE(saw_null);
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

/* ---------------- job layer ---------------- */

struct JobFixture { FloPool *pool; };

static void fake_reset(void);
static bool fake_exec(const char *const argv[], char *out, size_t cap,
                      int *exit_code);

UTEST_F_SETUP(JobFixture)
{
    utest_fixture->pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
    fake_reset();
    tty_print_exec_set_backend(fake_exec);
}

UTEST_F_TEARDOWN(JobFixture)
{
    (void)utest_result;
    tty_print_exec_set_backend(NULL);
    size_t live = 0, bytes = 0;
    flo_live_state(utest_fixture->pool, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);
    flo_pool_destroy(utest_fixture->pool);
}

static BrdDoc *doc_from_text(FloPool *pool, const char *text)
{
    size_t len = strlen(text);
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) return NULL;
    memcpy(buf, text, len);
    buf[len] = 0;
    buf[len + 1] = 0;
    BrdFile *file = brd_file_from_mem_enc(buf, len, BRD_ENC_UTF8);
    if (!file) return NULL;
    BrdDoc *doc = brd_doc_from_file(file, pool);
    if (!doc) brd_file_close(file);
    return doc;
}

static void doc_close(BrdDoc *doc)
{
    if (!doc) return;
    brd_file_close(doc->file);
    doc->file = NULL;
    brd_doc_close(doc);
}

static char g_argv[8][256];
static int g_argc;
static bool g_spool_pdf_ok;
static bool g_fake_spawn;
static int g_fake_exit;
static char g_fake_out[512];

static void fake_reset(void)
{
    g_argc = 0;
    g_spool_pdf_ok = false;
    g_fake_spawn = true;
    g_fake_exit = 0;
    g_fake_out[0] = 0;
}

static bool fake_exec(const char *const argv[], char *out, size_t cap,
                      int *exit_code)
{
    g_argc = 0;
    for (int i = 0; argv[i] && g_argc < 8; i++, g_argc++)
        snprintf(g_argv[g_argc], sizeof g_argv[0], "%s", argv[i]);
    if (!g_fake_spawn)
        return false;
    if (g_argc > 0) {
        FILE *f = fopen(argv[g_argc - 1], "rb");
        char head[9] = { 0 };
        g_spool_pdf_ok = f && fread(head, 1, 8, f) == 8
                      && !memcmp(head, "%PDF-1.4", 8);
        if (f)
            fclose(f);
    }
    snprintf(out, cap, "%s", g_fake_out);
    *exit_code = g_fake_exit;
    return true;
}

static void tmp_file(char *path, size_t cap, const char *tag)
{
    const char *dir = getenv("TMPDIR");
    if (!dir || !*dir) dir = "/tmp";
    snprintf(path, cap, "%s/bred4_print_%s_%ld.pdf", dir, tag, (long)getpid());
}

static uint8_t *slurp(const char *path, uint32_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    uint8_t *buf = malloc((size_t)n + 1);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *len = (uint32_t)n;
    return buf;
}

UTEST(TtyPrintOptions, DefaultsAndClamps)
{
    TtyPrintOptions o;
    tty_print_options_default(&o);
    ASSERT_FALSE(o.syntax_colors);
    ASSERT_TRUE(o.page_numbers);
    ASSERT_EQ(10u, o.font_pt);
    o.font_pt = 1;
    tty_print_options_sanitize(&o);
    ASSERT_EQ(6u, o.font_pt);
    o.font_pt = 99;
    tty_print_options_sanitize(&o);
    ASSERT_EQ(24u, o.font_pt);
}

UTEST(TtyPrintOptions, ParsePages)
{
    uint32_t first = 99, last = 99;
    ASSERT_TRUE(tty_print_parse_pages("", 0, &first, &last));
    ASSERT_EQ(0u, first);
    ASSERT_EQ(0u, last);
    ASSERT_TRUE(tty_print_parse_pages("  \t", 3, &first, &last));
    ASSERT_EQ(0u, first);
    ASSERT_TRUE(tty_print_parse_pages("3", 1, &first, &last));
    ASSERT_EQ(3u, first);
    ASSERT_EQ(3u, last);
    ASSERT_TRUE(tty_print_parse_pages("2-5", 3, &first, &last));
    ASSERT_EQ(2u, first);
    ASSERT_EQ(5u, last);
    ASSERT_TRUE(tty_print_parse_pages(" 4 - ", 5, &first, &last));
    ASSERT_EQ(4u, first);
    ASSERT_EQ(0u, last);
    ASSERT_FALSE(tty_print_parse_pages("0", 1, &first, &last));
    ASSERT_FALSE(tty_print_parse_pages("abc", 3, &first, &last));
    ASSERT_FALSE(tty_print_parse_pages("5-2", 3, &first, &last));
    ASSERT_FALSE(tty_print_parse_pages("2-5x", 4, &first, &last));
    ASSERT_FALSE(tty_print_parse_pages("2--5", 4, &first, &last));
    ASSERT_FALSE(tty_print_parse_pages("-5", 2, &first, &last));
}

UTEST_F(JobFixture, EmptyDoc)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "");
    ASSERT_TRUE(doc != NULL);
    TtyPrintOptions o;
    tty_print_options_default(&o);
    char msg[256], path[512];
    tmp_file(path, sizeof path, "empty");
    TtyPrintStatus st = tty_print_to_file(doc, &o, path, msg, sizeof msg);
    ASSERT_EQ(TTY_PRINT_EMPTY, st);
    ASSERT_EQ(0, strcmp(msg, "Nothing to print."));
    ASSERT_TRUE(access(path, F_OK) != 0);
    doc_close(doc);
}

UTEST_F(JobFixture, WritesPdfWithFooter)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "hello\n");
    ASSERT_TRUE(doc != NULL);
    TtyPrintOptions o;
    tty_print_options_default(&o);
    char msg[256], path[512];
    tmp_file(path, sizeof path, "file");
    TtyPrintStatus st = tty_print_to_file(doc, &o, path, msg, sizeof msg);
    ASSERT_EQ(TTY_PRINT_OK, st);
    ASSERT_TRUE(!strncmp(msg, "Print: saved", 12));

    uint32_t len = 0;
    uint8_t *buf = slurp(path, &len);
    ASSERT_TRUE(buf != NULL);
    ASSERT_TRUE(has(buf, len, "%PDF-1.4"));
    ASSERT_TRUE(has(buf, len, "/Count 1"));
    ASSERT_TRUE(has(buf, len, "/Subtype /Type0"));
    ASSERT_TRUE(has(buf, len, "<0031>"));      /* footer "1 / 1" */
    ASSERT_TRUE(!has(buf, len, " rg"));        /* plain ink: no color */
    free(buf);
    unlink(path);
    doc_close(doc);
}

UTEST_F(JobFixture, PrintNotDurableIsSuccessWithWarning)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "hello\n");
    ASSERT_TRUE(doc != NULL);
    TtyPrintOptions o;
    tty_print_options_default(&o);
    char msg[256], path[512];
    tmp_file(path, sizeof path, "not-durable");
    unlink(path);
    tty_file_debug_set_dir_sync_fail(EIO);
    TtyPrintStatus st = tty_print_to_file(doc, &o, path, msg, sizeof msg);
    tty_file_debug_set_dir_sync_fail(0);
    ASSERT_EQ(TTY_PRINT_OK, st);
    char want[600];
    snprintf(want, sizeof want, "Print: saved %s (durability unknown)", path);
    ASSERT_EQ(0, strcmp(msg, want));
    ASSERT_TRUE(access(path, F_OK) == 0);
    unlink(path);
    doc_close(doc);
}

UTEST_F(JobFixture, PageRange)
{
    char text[256];
    size_t n = 0;
    for (int i = 0; i < 70; i++)
        n += (size_t)snprintf(text + n, sizeof text - n, "x\n");
    BrdDoc *doc = doc_from_text(utest_fixture->pool, text);
    ASSERT_TRUE(doc != NULL);
    TtyPrintOptions o;
    tty_print_options_default(&o);
    char msg[256], path[512];
    uint32_t len = 0;
    uint8_t *buf;

    tmp_file(path, sizeof path, "all");
    ASSERT_EQ(TTY_PRINT_OK, tty_print_to_file(doc, &o, path, msg, sizeof msg));
    buf = slurp(path, &len);
    ASSERT_TRUE(buf != NULL);
    ASSERT_TRUE(has(buf, len, "/Count 2"));
    free(buf);
    unlink(path);

    o.first_page = 2;
    o.last_page = 2;
    tmp_file(path, sizeof path, "two");
    ASSERT_EQ(TTY_PRINT_OK, tty_print_to_file(doc, &o, path, msg, sizeof msg));
    buf = slurp(path, &len);
    ASSERT_TRUE(buf != NULL);
    ASSERT_TRUE(has(buf, len, "/Count 1"));
    ASSERT_TRUE(has(buf, len, "<0032>"));      /* footer "2 / 2" */
    free(buf);
    unlink(path);

    o.first_page = 3;
    o.last_page = 0;
    ASSERT_EQ(TTY_PRINT_RANGE,
              tty_print_to_file(doc, &o, path, msg, sizeof msg));
    doc_close(doc);
}

UTEST_F(JobFixture, EmptyRowsPageSurvivesWithoutFooter)
{
    char text[256];
    size_t n = 0;
    for (int i = 0; i < 80; i++)
        n += (size_t)snprintf(text + n, sizeof text - n, "\n");
    n += (size_t)snprintf(text + n, sizeof text - n, "X\n");
    BrdDoc *doc = doc_from_text(utest_fixture->pool, text);
    ASSERT_TRUE(doc != NULL);
    TtyPrintOptions o;
    tty_print_options_default(&o);
    o.page_numbers = false;   /* the footer must not open the page */
    char msg[256], path[512];
    uint32_t len = 0;
    tmp_file(path, sizeof path, "empty-page");
    ASSERT_EQ(TTY_PRINT_OK, tty_print_to_file(doc, &o, path, msg, sizeof msg));
    uint8_t *buf = slurp(path, &len);
    ASSERT_TRUE(buf != NULL);
    ASSERT_TRUE(has(buf, len, "/Count 2"));
    free(buf);
    unlink(path);
    doc_close(doc);
}

UTEST_F(JobFixture, TabOnlyPageSurvivesWithoutFooter)
{
    char text[512];
    size_t n = 0;
    for (int i = 0; i < 80; i++)
        n += (size_t)snprintf(text + n, sizeof text - n, "\t\n");
    n += (size_t)snprintf(text + n, sizeof text - n, "X\n");
    BrdDoc *doc = doc_from_text(utest_fixture->pool, text);
    ASSERT_TRUE(doc != NULL);
    TtyPrintOptions o;
    tty_print_options_default(&o);
    o.page_numbers = false;
    char msg[256], path[512];
    uint32_t len = 0;
    tmp_file(path, sizeof path, "tab-page");
    ASSERT_EQ(TTY_PRINT_OK, tty_print_to_file(doc, &o, path, msg, sizeof msg));
    uint8_t *buf = slurp(path, &len);
    ASSERT_TRUE(buf != NULL);
    ASSERT_TRUE(has(buf, len, "/Count 2"));
    free(buf);
    unlink(path);
    doc_close(doc);
}

UTEST_F(JobFixture, PrinterArgv)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "hi\n");
    ASSERT_TRUE(doc != NULL);
    TtyPrintOptions o;
    tty_print_options_default(&o);
    snprintf(g_fake_out, sizeof g_fake_out, "request id is Q-1 (1 file(s))\n");
    char msg[256];
    TtyPrintStatus st = tty_print_to_printer(doc, &o, "Office", "doc.txt",
                                             msg, sizeof msg);
    ASSERT_EQ(TTY_PRINT_OK, st);
    ASSERT_EQ(0, strcmp(msg, "request id is Q-1 (1 file(s))"));
    ASSERT_EQ(8, g_argc);
    ASSERT_EQ(0, strcmp(g_argv[0], "lp"));
    ASSERT_EQ(0, strcmp(g_argv[1], "-t"));
    ASSERT_EQ(0, strcmp(g_argv[2], "doc.txt"));
    ASSERT_EQ(0, strcmp(g_argv[3], "-d"));
    ASSERT_EQ(0, strcmp(g_argv[4], "Office"));
    ASSERT_EQ(0, strcmp(g_argv[5], "-o"));
    ASSERT_EQ(0, strcmp(g_argv[6], "media=A4"));
    ASSERT_TRUE(g_spool_pdf_ok);
    ASSERT_TRUE(access(g_argv[7], F_OK) != 0);   /* spool file removed */
    doc_close(doc);
}

UTEST_F(JobFixture, PrinterDefaultDestination)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "hi\n");
    ASSERT_TRUE(doc != NULL);
    TtyPrintOptions o;
    tty_print_options_default(&o);
    char msg[256];
    ASSERT_EQ(TTY_PRINT_OK, tty_print_to_printer(doc, &o, "", "br4", msg,
                                                 sizeof msg));
    ASSERT_EQ(6, g_argc);
    ASSERT_EQ(0, strcmp(g_argv[1], "-t"));
    ASSERT_EQ(0, strcmp(g_argv[2], "br4"));
    ASSERT_EQ(0, strcmp(g_argv[3], "-o"));
    ASSERT_EQ(0, strcmp(g_argv[4], "media=A4"));
    doc_close(doc);
}

UTEST_F(JobFixture, PrinterFailureAndSpawn)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "hi\n");
    ASSERT_TRUE(doc != NULL);
    TtyPrintOptions o;
    tty_print_options_default(&o);
    char msg[256];
    snprintf(g_fake_out, sizeof g_fake_out,
             "lp: The printer or class does not exist.\n");
    g_fake_exit = 1;
    ASSERT_EQ(TTY_PRINT_SUBMIT, tty_print_to_printer(doc, &o, "Nope", "t",
                                                     msg, sizeof msg));
    ASSERT_EQ(0, strcmp(msg, "print: lp: The printer or class does not exist."));
    g_fake_spawn = false;
    ASSERT_EQ(TTY_PRINT_SUBMIT, tty_print_to_printer(doc, &o, "Nope", "t",
                                                     msg, sizeof msg));
    ASSERT_EQ(0, strcmp(msg, "print: cannot run lp"));
    doc_close(doc);
}

UTEST(JobExec, DefaultPrinterParse)
{
    fake_reset();
    tty_print_exec_set_backend(fake_exec);
    char name[64];
    snprintf(g_fake_out, sizeof g_fake_out,
             "system default destination: Office\n");
    bool spawned = tty_print_default_printer(name, sizeof name);
    tty_print_exec_set_backend(NULL);
    ASSERT_TRUE(spawned);
    ASSERT_EQ(0, strcmp(name, "Office"));

    fake_reset();
    tty_print_exec_set_backend(fake_exec);
    snprintf(g_fake_out, sizeof g_fake_out, "no system default destination\n");
    name[0] = 'x';
    spawned = tty_print_default_printer(name, sizeof name);
    tty_print_exec_set_backend(NULL);
    ASSERT_TRUE(spawned);
    ASSERT_EQ(0, strcmp(name, ""));

    fake_reset();
    g_fake_spawn = false;
    tty_print_exec_set_backend(fake_exec);
    spawned = tty_print_default_printer(name, sizeof name);
    tty_print_exec_set_backend(NULL);
    ASSERT_FALSE(spawned);
}

UTEST_F(JobFixture, ColorFollowsSyntax)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "// hi\n");
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(BRD_LEX_ATTACH_OK, brd_lex_attach_ex(doc, BRD_LANG_CS));
    TtyPrintOptions o;
    tty_print_options_default(&o);
    o.syntax_colors = true;
    char msg[256], path[512];
    tmp_file(path, sizeof path, "color");
    ASSERT_EQ(TTY_PRINT_OK, tty_print_to_file(doc, &o, path, msg, sizeof msg));
    uint32_t len = 0;
    uint8_t *buf = slurp(path, &len);
    ASSERT_TRUE(buf != NULL);
    ASSERT_TRUE(has(buf, len, "0 128 0 rg"));   /* comment slot */
    ASSERT_TRUE(last_color_is_black(buf, len)); /* footer owns the last run */
    free(buf);
    unlink(path);
    o.syntax_colors = false;
    ASSERT_EQ(TTY_PRINT_OK, tty_print_to_file(doc, &o, path, msg, sizeof msg));
    buf = slurp(path, &len);
    ASSERT_TRUE(buf != NULL);
    ASSERT_TRUE(!has(buf, len, " rg"));
    free(buf);
    unlink(path);
    doc_close(doc);
}

UTEST(TtyPrintOptions, PaperNames)
{
    TtyPrintPaper p;
    ASSERT_TRUE(tty_print_paper_from_name("letter", 6, &p));
    ASSERT_EQ(TTY_PAPER_LETTER, p);
    ASSERT_TRUE(tty_print_paper_from_name(" A4 ", 4, &p));
    ASSERT_EQ(TTY_PAPER_A4, p);
    ASSERT_TRUE(tty_print_paper_from_name("LEGAL", 5, &p));
    ASSERT_EQ(TTY_PAPER_LEGAL, p);
    ASSERT_FALSE(tty_print_paper_from_name("B5", 2, &p));
    ASSERT_EQ(0, strcmp(tty_print_paper_name(TTY_PAPER_LETTER), "Letter"));
}

UTEST_F(JobFixture, PaperGeometry)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "x\n");
    ASSERT_TRUE(doc != NULL);
    TtyPrintOptions o;
    tty_print_options_default(&o);
    char msg[256], path[512];
    uint32_t len = 0;
    uint8_t *buf;

    tmp_file(path, sizeof path, "geo-a4");
    ASSERT_EQ(TTY_PRINT_OK, tty_print_to_file(doc, &o, path, msg, sizeof msg));
    buf = slurp(path, &len);
    ASSERT_TRUE(buf != NULL);
    ASSERT_TRUE(has(buf, len, "/MediaBox [0 0 595.28 841.89]"));
    free(buf);
    unlink(path);

    o.paper = TTY_PAPER_LETTER;
    tmp_file(path, sizeof path, "geo-letter");
    ASSERT_EQ(TTY_PRINT_OK, tty_print_to_file(doc, &o, path, msg, sizeof msg));
    buf = slurp(path, &len);
    ASSERT_TRUE(buf != NULL);
    ASSERT_TRUE(has(buf, len, "/MediaBox [0 0 612.00 792.00]"));
    free(buf);
    unlink(path);

    o.landscape = true;
    tmp_file(path, sizeof path, "geo-land");
    ASSERT_EQ(TTY_PRINT_OK, tty_print_to_file(doc, &o, path, msg, sizeof msg));
    buf = slurp(path, &len);
    ASSERT_TRUE(buf != NULL);
    ASSERT_TRUE(has(buf, len, "/MediaBox [0 0 792.00 612.00]"));
    free(buf);
    unlink(path);

    o.margin_x_mm = 0;
    o.margin_y_mm = 0;
    tmp_file(path, sizeof path, "geo-margin0");
    ASSERT_EQ(TTY_PRINT_OK, tty_print_to_file(doc, &o, path, msg, sizeof msg));
    buf = slurp(path, &len);
    ASSERT_TRUE(buf != NULL);
    ASSERT_TRUE(has(buf, len, "1 0 0 1 0.00 "));
    free(buf);
    unlink(path);

    doc_close(doc);
}

UTEST(TtyCli, ParseFull)
{
    char *argv[] = {
        "br4", "--print", "f.txt", "--printer", "P", "--out", "o.pdf",
        "--pages", "2-3", "--syntax-colors", "--no-page-numbers",
        "--encoding",
        "cp1251", "--paper", "letter", "--orientation", "landscape",
        "--font-pt", "12", "--margin-x-mm", "10", "--margin-y-mm", "5",
    };
    TtyCliPrint cl;
    char err[256];
    ASSERT_TRUE(tty_cli_parse((int)(sizeof argv / sizeof argv[0]), argv, &cl,
                              err, sizeof err));
    ASSERT_EQ(0, strcmp(cl.file, "f.txt"));
    ASSERT_EQ(0, strcmp(cl.printer, "P"));
    ASSERT_EQ(0, strcmp(cl.out, "o.pdf"));
    ASSERT_EQ(2u, cl.options.first_page);
    ASSERT_EQ(3u, cl.options.last_page);
    ASSERT_TRUE(cl.pages_set);
    ASSERT_TRUE(cl.options.syntax_colors);
    ASSERT_FALSE(cl.options.page_numbers);
    ASSERT_EQ(BRD_ENC_CP1251, cl.encoding);
    ASSERT_EQ(TTY_PAPER_LETTER, cl.options.paper);
    ASSERT_TRUE(cl.options.landscape);
    ASSERT_EQ(12u, cl.options.font_pt);
    ASSERT_EQ(10u, cl.options.margin_x_mm);
    ASSERT_EQ(5u, cl.options.margin_y_mm);
}

UTEST(TtyCli, HintForPath)
{
    ASSERT_EQ(BRD_HINT_CP866, tty_cli_hint_for_path("deploy.BAT"));
    ASSERT_EQ(BRD_HINT_CP866, tty_cli_hint_for_path("build.cmd"));
    ASSERT_EQ(BRD_HINT_UTF8, tty_cli_hint_for_path("module.psm1"));
    ASSERT_EQ(BRD_HINT_UTF8, tty_cli_hint_for_path("tweak.REG"));
    ASSERT_EQ(BRD_HINT_UTF8, tty_cli_hint_for_path("CMakeLists.cmake"));
    ASSERT_EQ(BRD_HINT_UTF8, tty_cli_hint_for_path("notes.md"));
    ASSERT_EQ(BRD_HINT_NONE, tty_cli_hint_for_path("notes.txt"));
    ASSERT_EQ(BRD_HINT_NONE, tty_cli_hint_for_path("no_extension"));
}

UTEST(TtyCli, ParseErrors)
{
    TtyCliPrint cl;
    char err[256];
    {
        char *argv[] = { "br4", "--syntax-colors", "f" };
        ASSERT_FALSE(tty_cli_parse(3, argv, &cl, err, sizeof err));
    }
    {
        char *argv[] = { "br4", "--print" };
        ASSERT_FALSE(tty_cli_parse(2, argv, &cl, err, sizeof err));
    }
    {
        char *argv[] = { "br4", "--print", "f", "--bogus" };
        ASSERT_FALSE(tty_cli_parse(4, argv, &cl, err, sizeof err));
    }
    {
        char *argv[] = { "br4", "--print", "f", "--printer" };
        ASSERT_FALSE(tty_cli_parse(4, argv, &cl, err, sizeof err));
    }
    {
        char *argv[] = { "br4", "--print", "f", "g" };
        ASSERT_FALSE(tty_cli_parse(4, argv, &cl, err, sizeof err));
    }
    {
        char *argv[] = { "br4", "--print", "f", "--pages", "x" };
        ASSERT_FALSE(tty_cli_parse(5, argv, &cl, err, sizeof err));
    }
    {
        char *argv[] = { "br4", "--print", "f", "--paper", "b5" };
        ASSERT_FALSE(tty_cli_parse(5, argv, &cl, err, sizeof err));
    }
    {
        char *argv[] = { "br4", "--print", "f", "--encoding", "latin1" };
        ASSERT_FALSE(tty_cli_parse(5, argv, &cl, err, sizeof err));
    }
    {
        char *argv[] = { "br4", "--print", "f", "--font-pt", "30" };
        ASSERT_FALSE(tty_cli_parse(5, argv, &cl, err, sizeof err));
    }
    {
        char *argv[] = { "br4", "--print", "f", "--margin-x-mm", "60" };
        ASSERT_FALSE(tty_cli_parse(5, argv, &cl, err, sizeof err));
    }
}

UTEST(TtyCli, RunOutOnly)
{
    const char *dir = getenv("TMPDIR");
    if (!dir || !*dir) dir = "/tmp";
    char doc[512], pdf[512];
    snprintf(doc, sizeof doc, "%s/br4_cli_doc_%ld.txt", dir, (long)getpid());
    snprintf(pdf, sizeof pdf, "%s/br4_cli_out_%ld.pdf", dir, (long)getpid());
    FILE *f = fopen(doc, "wb");
    ASSERT_TRUE(f != NULL);
    fputs("hello\n", f);
    fclose(f);
    unlink(pdf);

    TtyCliPrint cl;
    memset(&cl, 0, sizeof cl);
    cl.file = doc;
    cl.out = pdf;
    cl.encoding = BRD_ENC_AUTO;
    tty_print_options_default(&cl.options);
    ASSERT_EQ(0, tty_cli_run(&cl));

    uint32_t len = 0;
    uint8_t *buf = slurp(pdf, &len);
    ASSERT_TRUE(buf != NULL);
    ASSERT_TRUE(has(buf, len, "%PDF-1.4"));
    free(buf);
    unlink(pdf);
    unlink(doc);
}

UTEST(TtyCli, RunSyntaxColors)
{
    const char *dir = getenv("TMPDIR");
    if (!dir || !*dir) dir = "/tmp";
    char doc[512], pdf[512];
    snprintf(doc, sizeof doc, "%s/br4_cli_color_%ld.cs", dir, (long)getpid());
    snprintf(pdf, sizeof pdf, "%s/br4_cli_color_%ld.pdf", dir, (long)getpid());
    FILE *f = fopen(doc, "wb");
    ASSERT_TRUE(f != NULL);
    fputs("// hi\n", f);
    fclose(f);

    TtyCliPrint cl;
    memset(&cl, 0, sizeof cl);
    cl.file = doc;
    cl.out = pdf;
    cl.encoding = BRD_ENC_AUTO;
    tty_print_options_default(&cl.options);
    cl.options.syntax_colors = true;
    ASSERT_EQ(0, tty_cli_run(&cl));
    uint32_t len = 0;
    uint8_t *buf = slurp(pdf, &len);
    ASSERT_TRUE(buf != NULL);
    ASSERT_TRUE(has(buf, len, "0 128 0 rg"));   /* comment slot */
    free(buf);
    unlink(pdf);

    cl.options.syntax_colors = false;
    ASSERT_EQ(0, tty_cli_run(&cl));
    buf = slurp(pdf, &len);
    ASSERT_TRUE(buf != NULL);
    ASSERT_TRUE(!has(buf, len, " rg"));
    free(buf);
    unlink(pdf);
    unlink(doc);
}

UTEST(TtyCli, RunPrinterMedia)
{
    const char *dir = getenv("TMPDIR");
    if (!dir || !*dir) dir = "/tmp";
    char doc[512];
    snprintf(doc, sizeof doc, "%s/br4_cli_doc_%ld.txt", dir, (long)getpid());
    FILE *f = fopen(doc, "wb");
    ASSERT_TRUE(f != NULL);
    fputs("hello\n", f);
    fclose(f);

    fake_reset();
    tty_print_exec_set_backend(fake_exec);
    snprintf(g_fake_out, sizeof g_fake_out,
             "request id is Q-9 (1 file(s))\n");
    TtyCliPrint cl;
    memset(&cl, 0, sizeof cl);
    cl.file = doc;
    cl.printer = "Office";
    cl.encoding = BRD_ENC_AUTO;
    tty_print_options_default(&cl.options);
    cl.options.paper = TTY_PAPER_LEGAL;
    cl.options.landscape = true;
    int rc = tty_cli_run(&cl);
    tty_print_exec_set_backend(NULL);

    ASSERT_EQ(0, rc);
    ASSERT_EQ(8, g_argc);
    ASSERT_EQ(0, strcmp(g_argv[6], "media=Legal"));
    ASSERT_TRUE(g_spool_pdf_ok);
    unlink(doc);
}

static size_t tmp_read(FILE *f, char *buf, size_t cap)
{
    fflush(f);
    rewind(f);
    size_t n = fread(buf, 1, cap - 1, f);
    buf[n] = 0;
    return n;
}

static bool raw_controls(const char *s)
{
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '\n') continue;
        if (*p < 0x20u || *p == 0x7Fu) return true;
        if (*p >= 0x80u && *p <= 0x9Fu) return true;
    }
    return false;
}

UTEST(TtyDiag, SanitizeControlsAndBrokenUtf8)
{
    const uint8_t in[] = {
        'a', 0x1B, ']', '5', '2', 0x07, 0x7F, 0xC2, 0x9B,
        'b', '\n', 0xD0, 0xAF, 0x9B, 0x00, 'c'
    };
    uint8_t out[256];
    size_t n = tty_diag_sanitize(in, sizeof in, out, sizeof out);
    ASSERT_TRUE(n < sizeof out);
    out[n] = 0;
    ASSERT_TRUE(strstr((char *)out, "\\x1b") != NULL);
    ASSERT_TRUE(strstr((char *)out, "\\xc2\\x9b") != NULL);
    ASSERT_TRUE(strstr((char *)out, "\\x7f") != NULL);
    char keep[8] = { (char)0xD0, (char)0xAF, 0 };
    ASSERT_TRUE(strstr((char *)out, keep) != NULL);
    ASSERT_TRUE(strchr((char *)out, '\n') != NULL);
    ASSERT_FALSE(raw_controls((char *)out));
}

UTEST(TtyDiag, CliErrorAndSuccessAreSanitized)
{
    const char *base = getenv("TMPDIR");
    if (!base || !*base) base = "/tmp";
    char doc[512], pdf[512];
    snprintf(doc, sizeof doc, "%s/br4_diag_doc_%ld.txt", base,
             (long)getpid());
    snprintf(pdf, sizeof pdf, "%s/br4_diag_\x1b[2J_%ld.pdf", base,
             (long)getpid());
    FILE *f = fopen(doc, "wb");
    ASSERT_TRUE(f != NULL);
    fputs("hello\n", f);
    fclose(f);

    FILE *out = tmpfile();
    FILE *err = tmpfile();
    ASSERT_TRUE(out != NULL && err != NULL);
    tty_diag_set_streams(out, err);

    char bad[256];
    snprintf(bad, sizeof bad, "%s/absent-\x1b]52;c;eA==\x1b\\", base);
    TtyCliPrint cl;
    memset(&cl, 0, sizeof cl);
    cl.file = bad;
    cl.encoding = BRD_ENC_AUTO;
    tty_print_options_default(&cl.options);
    ASSERT_EQ(1, tty_cli_run(&cl));

    memset(&cl, 0, sizeof cl);
    cl.file = doc;
    cl.out = pdf;
    cl.encoding = BRD_ENC_AUTO;
    tty_print_options_default(&cl.options);
    ASSERT_EQ(0, tty_cli_run(&cl));

    char errbuf[2048], outbuf[2048];
    tmp_read(err, errbuf, sizeof errbuf);
    tmp_read(out, outbuf, sizeof outbuf);
    tty_diag_set_streams(NULL, NULL);
    fclose(out);
    fclose(err);

    ASSERT_TRUE(strstr(errbuf, "cannot open") != NULL);
    ASSERT_TRUE(strstr(errbuf, "\\x1b") != NULL);
    ASSERT_FALSE(raw_controls(errbuf));
    ASSERT_TRUE(strstr(outbuf, "Print: saved") != NULL);
    ASSERT_TRUE(strstr(outbuf, "\\x1b") != NULL);
    ASSERT_FALSE(raw_controls(outbuf));

    unlink(pdf);
    unlink(doc);
}

UTEST(TtyDiag, CliPrintNotDurableExitsZero)
{
    const char *base = getenv("TMPDIR");
    if (!base || !*base) base = "/tmp";
    char doc[512], pdf[512];
    snprintf(doc, sizeof doc, "%s/br4_diag_nd_%ld.txt", base,
             (long)getpid());
    snprintf(pdf, sizeof pdf, "%s/br4_diag_nd_%ld.pdf", base,
             (long)getpid());
    FILE *f = fopen(doc, "wb");
    ASSERT_TRUE(f != NULL);
    fputs("hello\n", f);
    fclose(f);
    FILE *out = tmpfile();
    FILE *err = tmpfile();
    ASSERT_TRUE(out != NULL && err != NULL);
    tty_diag_set_streams(out, err);
    TtyCliPrint cl;
    memset(&cl, 0, sizeof cl);
    cl.file = doc;
    cl.out = pdf;
    cl.encoding = BRD_ENC_AUTO;
    tty_print_options_default(&cl.options);
    tty_file_debug_set_dir_sync_fail(EIO);
    int rc = tty_cli_run(&cl);
    tty_file_debug_set_dir_sync_fail(0);
    char outbuf[2048];
    tmp_read(out, outbuf, sizeof outbuf);
    tty_diag_set_streams(NULL, NULL);
    fclose(out);
    fclose(err);
    ASSERT_EQ(0, rc);
    ASSERT_TRUE(strstr(outbuf, "(durability unknown)") != NULL);
    unlink(pdf);
    unlink(doc);
}

UTEST(TtyDiag, LpOutputIsSanitized)
{
    const char *base = getenv("TMPDIR");
    if (!base || !*base) base = "/tmp";
    char doc[512];
    snprintf(doc, sizeof doc, "%s/br4_diag_lp_%ld.txt", base,
             (long)getpid());
    FILE *f = fopen(doc, "wb");
    ASSERT_TRUE(f != NULL);
    fputs("hello\n", f);
    fclose(f);

    fake_reset();
    tty_print_exec_set_backend(fake_exec);
    g_fake_exit = 1;
    snprintf(g_fake_out, sizeof g_fake_out,
             "lp: bad \x1b[31m\xc2\x9b\x9b\ndetail\n");

    FILE *out = tmpfile();
    FILE *err = tmpfile();
    ASSERT_TRUE(out != NULL && err != NULL);
    tty_diag_set_streams(out, err);
    TtyCliPrint cl;
    memset(&cl, 0, sizeof cl);
    cl.file = doc;
    cl.printer = "Office";
    cl.encoding = BRD_ENC_AUTO;
    tty_print_options_default(&cl.options);
    int rc = tty_cli_run(&cl);
    char errbuf[2048];
    tmp_read(err, errbuf, sizeof errbuf);
    tty_diag_set_streams(NULL, NULL);
    tty_print_exec_set_backend(NULL);
    fclose(out);
    fclose(err);

    ASSERT_EQ(1, rc);
    ASSERT_TRUE(strstr(errbuf, "print:") != NULL);
    ASSERT_TRUE(strstr(errbuf, "\\x1b") != NULL);
    ASSERT_TRUE(strstr(errbuf, "\\xc2\\x9b") != NULL);
    ASSERT_FALSE(raw_controls(errbuf));
    unlink(doc);
}

UTEST_MAIN()
