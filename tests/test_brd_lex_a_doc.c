#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_brd_lex_a_doc.c — tier-A document integration: persistent
 * context stacks, pad watermark, incremental scan == full rescan.
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/brd_lex.h"
#include "core/brd_lang.h"
#include "core/brd_search.h"
#include "test_vmem.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef BRED4_TEST_ASSETS_DIR
#define BRED4_TEST_ASSETS_DIR "assets"
#endif

struct DocFixture { FloPool *pool; BrdDoc *doc; BrdFile *file; };

UTEST_F_SETUP(DocFixture)
{
    utest_fixture->pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
    utest_fixture->doc = NULL;
    utest_fixture->file = NULL;
}

UTEST_F_TEARDOWN(DocFixture)
{
    (void)utest_result;
    if (utest_fixture->doc) brd_doc_close(utest_fixture->doc);
    if (utest_fixture->file) brd_file_close(utest_fixture->file);
    size_t live = 0, bytes = 0;
    flo_live_state(utest_fixture->pool, &live, &bytes);
    ASSERT_EQ(0u, live);
    ASSERT_EQ(0u, bytes);
    flo_self_test(utest_fixture->pool, false);
    flo_pool_destroy(utest_fixture->pool);
}

typedef struct {
    FloPool *pool;
    BrdDoc  *doc;
    BrdFile *file;
} FreshDoc;

static BrdDoc *build_doc(FloPool *pool, const char *text, BrdLang lang,
                         BrdFile **file_out)
{
    size_t len = strlen(text);
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) return NULL;
    memcpy(buf, text, len);
    buf[len] = 0;
    buf[len + 1] = 0;
    BrdFile *f = brd_file_from_mem(buf, len);
    if (!f) {
        free(buf);
        return NULL;
    }
    BrdDoc *d = brd_doc_from_file(f, pool);
    if (!d) {
        brd_file_close(f);
        return NULL;
    }
    if (!brd_lex_attach(d, lang)) {
        brd_doc_close(d);
        brd_file_close(f);
        return NULL;
    }
    *file_out = f;
    return d;
}

static bool open_text(struct DocFixture *fx, const char *text, BrdLang lang)
{
    fx->doc = build_doc(fx->pool, text, lang, &fx->file);
    return fx->doc != NULL;
}

static bool fresh_open(FreshDoc *fd, const char *text, BrdLang lang)
{
    fd->pool = flo_pool_create(8, test_vmem_ops());
    if (!fd->pool) return false;
    fd->doc = build_doc(fd->pool, text, lang, &fd->file);
    if (!fd->doc) {
        flo_pool_destroy(fd->pool);
        return false;
    }
    return true;
}

static void fresh_close(FreshDoc *fd)
{
    if (fd->doc) brd_doc_close(fd->doc);
    if (fd->file) brd_file_close(fd->file);
    if (fd->pool) flo_pool_destroy(fd->pool);
    memset(fd, 0, sizeof(*fd));
}

static int eol_bytes(BrdEol e, uint8_t out[2])
{
    switch (e) {
    case BRD_EOL_LF: out[0] = '\n'; return 1;
    case BRD_EOL_CR: out[0] = '\r'; return 1;
    case BRD_EOL_CRLF: out[0] = '\r'; out[1] = '\n'; return 2;
    default: return 0;
    }
}

static char *doc_to_text(BrdDoc *doc)
{
    size_t total = 0;
    for (int r = 0; r < doc->line_count; r++) {
        uint8_t eol[2];
        total += brd_doc_line_len(doc, r);
        total += (size_t)eol_bytes((BrdEol)brd_doc_line(doc, r)->eol, eol);
    }
    char *buf = (char *)malloc(total + 1);
    if (!buf) return NULL;
    size_t off = 0;
    for (int r = 0; r < doc->line_count; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        if (lb.len) memcpy(buf + off, lb.ptr, lb.len);
        off += lb.len;
        uint8_t eol[2];
        int n = eol_bytes((BrdEol)brd_doc_line(doc, r)->eol, eol);
        if (n) memcpy(buf + off, eol, (size_t)n);
        off += (size_t)n;
    }
    buf[off] = 0;
    return buf;
}

/* Rebuild UTF-8 text from the hex column of a checked-in `.gold` fixture. */
static char *gold_to_text(const char *fixture)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/lex_a/%s.gold",
             BRED4_TEST_ASSETS_DIR, fixture);
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    size_t cap = 4096, len = 0;
    char *out = (char *)malloc(cap);
    static char line[1 << 20];
    while (out && fgets(line, sizeof(line), f)) {
        size_t ln = strlen(line);
        while (ln && (line[ln - 1] == '\n' || line[ln - 1] == '\r'))
            line[--ln] = 0;
        char *tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = 0;
        size_t n = strlen(line) / 2;
        if (len + n + 2 > cap) {
            while (len + n + 2 > cap) cap *= 2;
            char *nb = (char *)realloc(out, cap);
            if (!nb) {
                free(out);
                out = NULL;
                break;
            }
            out = nb;
        }
        for (size_t i = 0; i < n; i++) {
            int hi = line[2 * i];
            int lo = line[2 * i + 1];
            hi = hi <= '9' ? hi - '0' : (hi | 32) - 'a' + 10;
            lo = lo <= '9' ? lo - '0' : (lo | 32) - 'a' + 10;
            out[len++] = (char)((hi << 4) | lo);
        }
        out[len++] = '\n';
    }
    fclose(f);
    if (out) out[len] = 0;
    return out;
}

static bool scan_all(BrdDoc *doc)
{
    for (int i = 0; i < 4096; i++)
        if (brd_lex_scan_step(doc, 1u << 20)) return true;
    return false;
}

static int row_spans(BrdDoc *doc, int row, BrdLexSpan *dst, int cap,
                     BrdLexTier *tier)
{
    const BrdLexSpan *spans = NULL;
    uint32_t len = brd_doc_line_len(doc, row);
    BrdLexTier t = BRD_LEX_TIER_NONE;
    int n = brd_lex_line(doc, row, 0, len, &spans, &t);
    if (tier) *tier = t;
    if (n > cap) n = cap;
    if (n > 0 && spans) memcpy(dst, spans, sizeof(*dst) * (size_t)n);
    return n;
}

static bool docs_equal(BrdDoc *a, BrdDoc *b)
{
    if (a->line_count != b->line_count) return false;
    enum { CAP = 1024 };
    static BrdLexSpan sa[CAP], sb[CAP];
    for (int r = 0; r < a->line_count; r++) {
        BrdLexTier ta = BRD_LEX_TIER_NONE, tb = BRD_LEX_TIER_NONE;
        int na = row_spans(a, r, sa, CAP, &ta);
        int nb = row_spans(b, r, sb, CAP, &tb);
        if (ta != BRD_LEX_TIER_A || tb != BRD_LEX_TIER_A) {
            printf("row %d tier %d/%d\n", r, (int)ta, (int)tb);
            return false;
        }
        if (na != nb) {
            printf("row %d count %d/%d\n", r, na, nb);
            return false;
        }
        for (int i = 0; i < na; i++)
            if (sa[i].start != sb[i].start || sa[i].end != sb[i].end
                || sa[i].kind != sb[i].kind) {
                printf("row %d span %d: %u-%u:%u vs %u-%u:%u\n", r, i,
                       sa[i].start, sa[i].end, sa[i].kind,
                       sb[i].start, sb[i].end, sb[i].kind);
                return false;
            }
    }
    return true;
}

static void check_against_fresh(int *utest_result, BrdDoc *doc, BrdLang lang)
{
    ASSERT_TRUE(scan_all(doc));
    ASSERT_EQ(doc->line_count, (int)brd_lex_valid_to(doc));
    char *text = doc_to_text(doc);
    ASSERT_TRUE(text != NULL);
    FreshDoc fd;
    ASSERT_TRUE(fresh_open(&fd, text, lang));
    free(text);
    ASSERT_TRUE(scan_all(fd.doc));
    ASSERT_TRUE(docs_equal(doc, fd.doc));
    fresh_close(&fd);
}

/* ── incremental == full rescan ───────────────────────────────────────── */

static void run_incremental(int *utest_result, BrdDoc *doc, BrdLang lang,
                             const char *needle)
{
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    check_against_fresh(utest_result, doc, lang);

    ASSERT_TRUE(brd_doc_insert_cp(doc, 1, 0, 'x', &ei, &nr, &nc));
    check_against_fresh(utest_result, doc, lang);

    ASSERT_TRUE(brd_doc_backspace(doc, 1, 1, 1, &ei, &nr, &nc));
    check_against_fresh(utest_result, doc, lang);

    ASSERT_TRUE(brd_doc_enter(doc, 2, 0, &ei, &nr, &nc));
    check_against_fresh(utest_result, doc, lang);

    ASSERT_TRUE(brd_doc_backspace(doc, 3, 0, 1, &ei, &nr, &nc));
    check_against_fresh(utest_result, doc, lang);

    ASSERT_TRUE(brd_doc_delete_fwd(doc, 1, 0, 1, &ei));
    check_against_fresh(utest_result, doc, lang);

    int8_t deltas[64];
    ASSERT_TRUE(brd_doc_indent_range(doc, 1, 2, false, 0, 0, deltas, &ei));
    check_against_fresh(utest_result, doc, lang);
    ASSERT_TRUE(brd_doc_indent_range(doc, 1, 2, true, 0, 0, deltas, &ei));
    check_against_fresh(utest_result, doc, lang);

    BrdFindQuery q = {
        .flags = BRD_FIND_MATCH_CASE,
        .bytes = (const uint8_t *)needle,
        .len = (uint32_t)strlen(needle),
    };
    BrdFindMatch *matches = NULL;
    int32_t count = 0;
    ASSERT_TRUE(brd_find_collect(doc, &q, &matches, &count));
    if (count > 0) {
        ASSERT_TRUE(brd_doc_replace_matches(doc, matches, count,
                                            (const uint8_t *)"Z", 1,
                                            0, 0, &ei));
        check_against_fresh(utest_result, doc, lang);
    }
    free(matches);

    while (brd_doc_can_undo(doc)) {
        ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    }
    check_against_fresh(utest_result, doc, lang);
    while (brd_doc_can_redo(doc)) {
        ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    }
    check_against_fresh(utest_result, doc, lang);
}

UTEST_F(DocFixture, incremental_json)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "{\n  \"a\": 1,\n  \"b\": [true, false],\n"
                          "  \"c\": \"text\"\n}\n",
                          BRD_LANG_JSON));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_JSON, "a");
}

UTEST_F(DocFixture, incremental_ini)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "# c\n[one]\na=1\nb=two\n[two]\nc=3\n",
                          BRD_LANG_INI));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_INI, "=");
}

UTEST_F(DocFixture, incremental_bat)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "@echo off\nset X=1\nif exist x (\n  echo ok\n)\n",
                          BRD_LANG_BAT));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_BAT, "e");
}

UTEST_F(DocFixture, incremental_csv)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "a,b,c\n1,2,3\n\"x\",y,z\n",
                          BRD_LANG_CSV));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_CSV, "a");
}

UTEST_F(DocFixture, incremental_html)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "<div>\n  <p>x</p>\n</div>\n",
                          BRD_LANG_HTML));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_HTML, "p");
}

UTEST_F(DocFixture, incremental_markdown)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "```json\n{\"a\": 1}\n```\n",
                          BRD_LANG_MD));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_MD, "a");
}

UTEST_F(DocFixture, incremental_php)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "<?php\n$x = 1;\n?>\n",
                          BRD_LANG_PHP));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_PHP, "x");
}

UTEST_F(DocFixture, asset_incremental_html)
{
    char *text = gold_to_text("html");
    ASSERT_TRUE(text != NULL);
    utest_fixture->doc = build_doc(utest_fixture->pool, text, BRD_LANG_HTML,
                                   &utest_fixture->file);
    free(text);
    ASSERT_TRUE(utest_fixture->doc != NULL);
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_HTML, "div");
}

/* ── convergence / watermark ──────────────────────────────────────────── */

UTEST_F(DocFixture, convergence_small_edit)
{
    char text[800];
    size_t off = 0;
    for (int i = 0; i < 100; i++)
        off += (size_t)snprintf(text + off, sizeof(text) - off, "k%d=1\n", i);
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_INI));
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));
    uint32_t old = brd_lex_valid_to(doc);
    ASSERT_EQ((uint32_t)doc->line_count, old);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_cp(doc, 50, 0, 'x', &ei, &nr, &nc));
    ASSERT_TRUE(brd_lex_valid_to(doc) <= 50u);
    ASSERT_TRUE(brd_lex_scan_step(doc, 1u << 20));
    ASSERT_EQ(old, brd_lex_valid_to(doc));
    check_against_fresh(utest_result, doc, BRD_LANG_INI);
}

UTEST_F(DocFixture, comment_blocks_convergence)
{
    char text[400];
    size_t off = 0;
    for (int i = 0; i < 100; i++)
        off += (size_t)snprintf(text + off, sizeof(text) - off, "1\n");
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_JSON));
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 50, 0, (const uint8_t *)"/*", 2,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(brd_lex_valid_to(doc) <= 50u);
    ASSERT_FALSE(brd_lex_scan_step(doc, 1));
    check_against_fresh(utest_result, doc, BRD_LANG_JSON);
}

UTEST_F(DocFixture, language_switch_resets)
{
    ASSERT_TRUE(open_text(utest_fixture, "{\"a\": 1}\n", BRD_LANG_JSON));
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));
    uint32_t gen = brd_lex_gen(doc);

    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_INI));
    ASSERT_TRUE(brd_lex_valid_to(doc) == 1u);
    ASSERT_TRUE(brd_lex_gen(doc) > gen);
    ASSERT_EQ(0u, brd_doc_line(doc, 0)->pad);

    ASSERT_TRUE(scan_all(doc));
    ASSERT_EQ((uint32_t)doc->line_count, brd_lex_valid_to(doc));
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    ASSERT_TRUE(brd_lex_line(doc, 0, 0, brd_doc_line_len(doc, 0),
                             &spans, &tier) >= 0);
    ASSERT_TRUE(tier == BRD_LEX_TIER_A);

    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_NONE));
    ASSERT_TRUE(doc->lex == NULL);
    ASSERT_EQ(0u, brd_lex_valid_to(doc));
}

UTEST_F(DocFixture, scan_step_budget_deterministic)
{
    char text[800];
    size_t off = 0;
    for (int i = 0; i < 50; i++)
        off += (size_t)snprintf(text + off, sizeof(text) - off, "k%d=1\n", i);
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_INI));
    BrdDoc *doc = utest_fixture->doc;

    uint32_t seq1[64];
    int n1 = 0;
    while (!brd_lex_scan_step(doc, 9) && n1 < 64)
        seq1[n1++] = brd_lex_valid_to(doc);

    FreshDoc fd;
    ASSERT_TRUE(fresh_open(&fd, text, BRD_LANG_INI));
    uint32_t seq2[64];
    int n2 = 0;
    while (!brd_lex_scan_step(fd.doc, 9) && n2 < 64)
        seq2[n2++] = brd_lex_valid_to(fd.doc);
    ASSERT_EQ(n1, n2);
    for (int i = 0; i < n1; i++)
        ASSERT_EQ(seq1[i], seq2[i]);
    fresh_close(&fd);
}

UTEST_F(DocFixture, scan_to_target)
{
    char text[800];
    size_t off = 0;
    for (int i = 0; i < 100; i++)
        off += (size_t)snprintf(text + off, sizeof(text) - off, "k%d=1\n", i);
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_INI));
    BrdDoc *doc = utest_fixture->doc;
    int line_count = doc->line_count;

    ASSERT_EQ(0, brd_lex_scan_next_row(doc));
    ASSERT_TRUE(brd_lex_scan_to(doc, 10, 1u << 20));
    ASSERT_EQ(11, brd_lex_scan_next_row(doc));
    ASSERT_TRUE(brd_lex_valid_to(doc) >= 11u);
    ASSERT_TRUE(brd_lex_scan_active(doc));

    ASSERT_FALSE(brd_lex_scan_to(doc, 50, 1));
    ASSERT_EQ(12, brd_lex_scan_next_row(doc));
    ASSERT_TRUE(brd_lex_valid_to(doc) >= 12u);

    ASSERT_TRUE(brd_lex_scan_to(doc, -1, 1u << 20));
    ASSERT_EQ(line_count, brd_lex_scan_next_row(doc));
    ASSERT_EQ((uint32_t)line_count, brd_lex_valid_to(doc));
    ASSERT_FALSE(brd_lex_scan_active(doc));
}

UTEST_MAIN();
