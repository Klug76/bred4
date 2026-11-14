/*
 * tests/test_brd_diag.c — structural JSON diagnostics: parser rules,
 * modes, error ranges, incremental resume and the public query API.
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/brd_save.h"
#include "core/diag/brd_diag.h"
#include "core/diag/brd_diag_internal.h"
#include "test_vmem.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef BRED4_ACCEPTANCE_DIR
#define BRED4_ACCEPTANCE_DIR "assets/acceptance"
#endif

struct DiagFixture { FloPool *pool; BrdDoc *doc; BrdFile *file; };

UTEST_F_SETUP(DiagFixture)
{
    utest_fixture->pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
    utest_fixture->doc = NULL;
    utest_fixture->file = NULL;
}

UTEST_F_TEARDOWN(DiagFixture)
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

static void close_text(struct DiagFixture *fx)
{
    if (fx->doc) brd_doc_close(fx->doc);
    if (fx->file) brd_file_close(fx->file);
    fx->doc = NULL;
    fx->file = NULL;
}

static bool open_text_lang(struct DiagFixture *fx, const char *text,
                           BrdDiagLang lang, uint32_t mode)
{
    close_text(fx);
    size_t len = strlen(text);
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) return false;
    memcpy(buf, text, len);
    buf[len] = 0;
    buf[len + 1] = 0;
    BrdFile *f = brd_file_from_mem(buf, len);
    if (!f) return false;
    BrdDoc *d = brd_doc_from_file(f, fx->pool);
    if (!d) {
        brd_file_close(f);
        return false;
    }
    fx->file = f;
    fx->doc = d;
    return brd_diag_attach(d, lang, mode);
}

static bool open_text(struct DiagFixture *fx, const char *text,
                      BrdDiagJsonMode mode)
{
    return open_text_lang(fx, text, BRD_DIAG_JSON, mode);
}

static bool scan_all_budget(BrdDoc *doc, uint32_t budget)
{
    for (int i = 0; i < 200000 && brd_diag_pending(doc); i++)
        brd_diag_scan_step(doc, budget);
    return !brd_diag_pending(doc);
}

static bool scan_all(BrdDoc *doc)
{
    return scan_all_budget(doc, 4096);
}

static const BrdDiagSpan *first_span(BrdDoc *doc)
{
    for (int r = 0; r < doc->line_count; r++) {
        const BrdDiagSpan *s = NULL;
        uint32_t n = 0;
        if (brd_diag_line_view(doc, r, &s, &n) > 0) return s;
    }
    return NULL;
}

static int count_code(BrdDoc *doc, uint16_t code)
{
    int n = 0;
    for (int r = 0; r < doc->line_count; r++) {
        const BrdDiagSpan *s = NULL;
        uint32_t c = 0;
        if (brd_diag_line_view(doc, r, &s, &c) <= 0) continue;
        for (uint32_t i = 0; i < c; i++)
            if (s[i].code == code) n++;
    }
    return n;
}

static int count_row(BrdDoc *doc, int row, uint16_t code)
{
    const BrdDiagSpan *s = NULL;
    uint32_t n = 0;
    if (brd_diag_line_view(doc, row, &s, &n) <= 0) return 0;
    int k = 0;
    for (uint32_t i = 0; i < n; i++)
        if (s[i].code == code) k++;
    return k;
}

static char *build_numbered_object(int rows, const int *error_rows,
                                   int error_count, size_t *out_len)
{
    size_t cap = 64u + (size_t)rows * 32u;
    char *text = (char *)malloc(cap);
    if (!text) return NULL;
    size_t n = 0;
    n += (size_t)snprintf(text + n, cap - n, "{\n");
    for (int i = 1; i < rows - 1; i++) {
        bool bad = false;
        for (int k = 0; k < error_count; k++)
            if (error_rows[k] == i) bad = true;
        if (bad)
            n += (size_t)snprintf(text + n, cap - n, "  \"bad\" 1,\n");
        else
            n += (size_t)snprintf(text + n, cap - n, "  \"k%d\": %d,\n", i, i);
    }
    n += (size_t)snprintf(text + n, cap - n, "  \"last\": 0\n}\n");
    text[n] = 0;
    if (out_len) *out_len = n;
    return text;
}

static char *build_html_probe(size_t *out_len)
{
    enum { ROWS = 400 };
    size_t cap = 512u + (size_t)ROWS * 8u;
    char *text = (char *)malloc(cap);
    if (!text) return NULL;
    size_t n = 0;
    n += (size_t)snprintf(text + n, cap - n, "<div>\n");
    for (int i = 1; i < ROWS - 1; i++) {
        if (i == 150)
            n += (size_t)snprintf(text + n, cap - n, "</span>\n");
        else
            n += (size_t)snprintf(text + n, cap - n, "x\n");
    }
    n += (size_t)snprintf(text + n, cap - n, "x\n");
    text[n] = 0;
    if (out_len) *out_len = n;
    return text;
}

static const char *const k_valid =
    "{\n"
    "  \"s\": \"a \\\" b \\\\ c \\/ d \\b\\f\\n\\r\\t \\u00e9\",\n"
    "  \"n\": [0, -1, 1.5, 1e10, -2.5E-3],\n"
    "  \"x\": {\"a\": [true, false, null, {}]}\n"
    "}\n";

UTEST_F(DiagFixture, valid_json)
{
    ASSERT_TRUE(open_text(utest_fixture, k_valid, BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ((uint32_t)utest_fixture->doc->line_count,
              brd_diag_valid_to(utest_fixture->doc));
}

UTEST_F(DiagFixture, strict_trailing_comma)
{
    ASSERT_TRUE(open_text(utest_fixture, "{\"a\": 1,}\n",
                          BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    const BrdDiagSpan *s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(BRD_DIAG_JSON_TRAILING_COMMA, s->code);
    ASSERT_EQ(0u, s->row);
    ASSERT_EQ(7u, s->start);
    ASSERT_EQ(8u, s->end);
}

UTEST_F(DiagFixture, strict_comment_is_error)
{
    const char *text = "{\n  // c\n  \"a\": 1\n}\n";
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_JSON_INVALID_COMMENT));
}

UTEST_F(DiagFixture, strict_missing_colon)
{
    ASSERT_TRUE(open_text(utest_fixture, "{\"a\" 1}\n",
                          BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    const BrdDiagSpan *s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(BRD_DIAG_JSON_EXPECT_COLON, s->code);
    ASSERT_EQ(5u, s->start);
    ASSERT_EQ(6u, s->end);
}

UTEST_F(DiagFixture, strict_missing_comma_array)
{
    ASSERT_TRUE(open_text(utest_fixture, "[1 2]\n", BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    const BrdDiagSpan *s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(BRD_DIAG_JSON_EXPECT_COMMA, s->code);
    ASSERT_EQ(3u, s->start);
}

UTEST_F(DiagFixture, strict_mismatched_bracket)
{
    ASSERT_TRUE(open_text(utest_fixture, "{\"a\": [1, 2}\n",
                          BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    const BrdDiagSpan *s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(BRD_DIAG_JSON_MISMATCHED_BRACKET, s->code);
    ASSERT_EQ(11u, s->start);
    ASSERT_EQ(12u, s->end);
}

UTEST_F(DiagFixture, strict_unclosed)
{
    ASSERT_TRUE(open_text(utest_fixture, "{\"a\": [1, 2\n",
                          BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    const BrdDiagSpan *s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(BRD_DIAG_JSON_UNCLOSED, s->code);
    ASSERT_EQ(6u, s->start);
}

UTEST_F(DiagFixture, strict_second_top_level)
{
    ASSERT_TRUE(open_text(utest_fixture, "{\"a\": 1} {\"b\": 2}\n",
                          BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_JSON_UNEXPECTED_CONTENT));
}

UTEST_F(DiagFixture, strict_invalid_escape)
{
    ASSERT_TRUE(open_text(utest_fixture, "{\"a\": \"\\q\"}\n",
                          BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    const BrdDiagSpan *s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(BRD_DIAG_JSON_INVALID_ESCAPE, s->code);
    ASSERT_EQ(7u, s->start);
    ASSERT_EQ(9u, s->end);
}

UTEST_F(DiagFixture, strict_invalid_number)
{
    ASSERT_TRUE(open_text(utest_fixture, "{\"a\": 01}\n",
                          BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    const BrdDiagSpan *s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(BRD_DIAG_JSON_INVALID_NUMBER, s->code);
    ASSERT_EQ(6u, s->start);
    ASSERT_EQ(8u, s->end);
}

UTEST_F(DiagFixture, jsonc_comments_and_trailing)
{
    const char *text =
        "{\n"
        "  // line\n"
        "  /* block\n     comment */\n"
        "  \"a\": [1, 2,],\n"
        "  \"b\": 1,\n"
        "}\n";
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSONC));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, jsonc_real_error)
{
    const char *text = "{\n  // c\n  \"bad\" 3,\n}\n";
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSONC));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    const BrdDiagSpan *s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(BRD_DIAG_JSON_EXPECT_COLON, s->code);
}

UTEST_F(DiagFixture, jsonc_block_comment_checkpoint_resume)
{
    size_t cap = 4096 + 100u * 16u;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    n += (size_t)snprintf(text + n, cap - n, "{\n/*\n");
    for (int i = 0; i < 100; i++)
        n += (size_t)snprintf(text + n, cap - n, "x line %d\n", i);
    n += (size_t)snprintf(text + n, cap - n, "*/\n\"a\": 1\n}\n");
    text[n] = 0;

    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSONC));
    free(text);
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 80, 0,
                                     (const uint8_t *)" ", 1, &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, jsonl_valid)
{
    const char *text = "{\"a\": 1}\n42\n\"x\"\n\n";
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSONL));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, jsonl_missing_comma)
{
    const char *text = "{\"a\": 1}\n{\"b\": [1 2]}\n";
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSONL));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    const BrdDiagSpan *s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(1u, s->row);
    ASSERT_EQ(BRD_DIAG_JSON_EXPECT_COMMA, s->code);
}

UTEST_F(DiagFixture, jsonl_multiline_value)
{
    const char *text = "{\n  \"a\": 1\n}\n";
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSONL));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_TRUE(first_span(utest_fixture->doc) != NULL);
    ASSERT_EQ(BRD_DIAG_JSON_UNCLOSED, first_span(utest_fixture->doc)->code);
}

static bool spans_equal(BrdDoc *a, BrdDoc *b)
{
    if (brd_diag_count(a) != brd_diag_count(b)) return false;
    const BrdDiagSpan *sa = NULL, *sb = NULL;
    for (int r = 0; r < a->line_count; r++) {
        uint32_t na = 0, nb = 0;
        brd_diag_line_view(a, r, &sa, &na);
        brd_diag_line_view(b, r, &sb, &nb);
        if (na != nb) return false;
        if (na && memcmp(sa, sb, na * sizeof(*sa)) != 0) return false;
    }
    return true;
}

static uint32_t diag_rng_next(uint32_t *state)
{
    *state = *state * 1664525u + 1013904223u;
    return *state;
}

static bool randomized_diag_case(struct DiagFixture *fx, BrdDiagLang lang,
                                 uint32_t mode, const char *base,
                                 uint32_t seed)
{
    if (!open_text_lang(fx, base, lang, mode)) return false;
    BrdDoc *doc = fx->doc;
    brd_diag_detach(doc);
    if (!brd_diag_attach_limit(doc, lang, mode, 100000)) return false;

    uint32_t rng = seed ? seed : 1u;
    static const char alphabet[] = "x<>/!\"'[]{}, \n";
    for (int step = 0; step < 160; step++) {
        uint32_t r = diag_rng_next(&rng);
        if ((r & 1u) == 0) {
            uint32_t rows = (uint32_t)doc->line_count;
            int row = (int)(diag_rng_next(&rng) % rows);
            uint32_t len = brd_doc_line_len(doc, row);
            int col = (int)(diag_rng_next(&rng) % (len + 1u));
            BrdEditInfo ei;
            int nr = 0, nc = 0;
            switch ((r >> 1) % 5) {
            case 0: {
                char c = alphabet[diag_rng_next(&rng)
                                   % (sizeof(alphabet) - 1u)];
                (void)brd_doc_insert_bytes(doc, row, col,
                                           (const uint8_t *)&c, 1, &ei, &nr,
                                           &nc);
                break;
            }
            case 1:
                (void)brd_doc_insert_bytes(doc, row, col,
                                           (const uint8_t *)"\n", 1, &ei,
                                           &nr, &nc);
                break;
            case 2:
                if (col > 0 || row > 0)
                    (void)brd_doc_backspace(doc, row, col, 1, &ei, &nr, &nc);
                break;
            case 3:
                if ((uint32_t)col < len)
                    (void)brd_doc_delete_fwd(doc, row, col, 1, &ei);
                break;
            case 4:
                (void)brd_doc_enter(doc, row, col, &ei, &nr, &nc);
                break;
            }
        } else {
            brd_diag_scan_step(doc, 1u + (diag_rng_next(&rng) % 32u));
        }
    }
    if (!scan_all(doc)) return false;

    BrdSaveOpts opts = { BRD_ENC_UTF8, BRD_EOL_NONE, false };
    BrdSaveStats stats = { .unrepr_row0 = -1 };
    size_t bytes_len = 0;
    uint8_t *bytes = brd_doc_serialize(doc, &opts, &bytes_len, &stats);
    if (!bytes) return false;

    FloPool *pool2 = flo_pool_create(4, test_vmem_ops());
    if (!pool2) {
        free(bytes);
        return false;
    }
    BrdFile *f2 = brd_file_from_mem(bytes, bytes_len);   /* owns bytes */
    if (!f2) {
        flo_pool_destroy(pool2);
        return false;
    }
    BrdDoc *fresh = brd_doc_from_file(f2, pool2);
    if (!fresh) {
        brd_file_close(f2);
        flo_pool_destroy(pool2);
        return false;
    }
    bool ok = brd_diag_attach_limit(fresh, lang, mode, 100000)
           && scan_all(fresh)
           && fresh->line_count == doc->line_count
           && spans_equal(doc, fresh);
    brd_doc_close(fresh);
    brd_file_close(f2);
    flo_pool_destroy(pool2);
    return ok;
}

static BrdDiagSpan *collect_spans(BrdDoc *doc, uint32_t *out_count)
{
    uint32_t total = brd_diag_count(doc);
    BrdDiagSpan *all = (BrdDiagSpan *)malloc((size_t)total * sizeof(*all));
    uint32_t n = 0;
    if (!all) {
        *out_count = 0;
        return NULL;
    }
    for (int r = 0; r < doc->line_count; r++) {
        const BrdDiagSpan *s = NULL;
        uint32_t c = 0;
        if (brd_diag_line_view(doc, r, &s, &c) <= 0) continue;
        memcpy(&all[n], s, (size_t)c * sizeof(*s));
        n += c;
    }
    *out_count = n;
    return all;
}

UTEST_F(DiagFixture, budget_deterministic)
{
    const char *text =
        "{\n  \"a\" 1,\n  \"b\": [1 2],\n  \"c\": [1, 2}\n}\n";
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL && n1 > 0);

    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 4096));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
}

UTEST_F(DiagFixture, incremental_insert_backspace)
{
    ASSERT_TRUE(open_text(utest_fixture, "{\"a\": 1}\n",
                          BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 0, 6,
                                     (const uint8_t *)"x", 1, &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_TRUE(brd_diag_count(utest_fixture->doc) > 0);

    ASSERT_TRUE(brd_doc_backspace(utest_fixture->doc, 0, 7, 1, &ei, &nr,
                                  &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, incremental_matches_fresh)
{
    ASSERT_TRUE(open_text(utest_fixture, "{\"a\": 1, \"b\": 2}\n",
                          BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 0, 6,
                                     (const uint8_t *)"\n", 1, &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));

    BrdDoc *edited = utest_fixture->doc;
    FloPool *pool2 = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool2 != NULL);
    const char *fresh_text = "{\"a\": 1\n, \"b\": 2}\n";
    size_t len = strlen(fresh_text);
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    ASSERT_TRUE(buf != NULL);
    memcpy(buf, fresh_text, len);
    buf[len] = 0;
    buf[len + 1] = 0;
    BrdFile *f2 = brd_file_from_mem(buf, len);
    ASSERT_TRUE(f2 != NULL);
    BrdDoc *fresh = brd_doc_from_file(f2, pool2);
    ASSERT_TRUE(fresh != NULL);
    ASSERT_TRUE(brd_diag_attach(fresh, BRD_DIAG_JSON, BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(fresh));
    ASSERT_TRUE(spans_equal(edited, fresh));
    brd_doc_close(fresh);
    brd_file_close(f2);
    size_t live = 0, bytes = 0;
    flo_live_state(pool2, &live, &bytes);
    ASSERT_EQ(0u, live);
    flo_pool_destroy(pool2);
}

UTEST_F(DiagFixture, randomized_edits_match_fresh_scan)
{
    int error_rows[] = { 50, 150, 250, 350 };
    size_t len = 0;
    char *json = build_numbered_object(400, error_rows, 4, &len);
    ASSERT_TRUE(json != NULL);
    bool ok = true;
    for (uint32_t seed = 1; seed <= 16 && ok; seed++)
        ok = randomized_diag_case(utest_fixture, BRD_DIAG_JSON,
                                  BRD_DIAG_JSON_STRICT, json, seed);
    free(json);
    ASSERT_TRUE(ok);

    char *html = build_html_probe(&len);
    ASSERT_TRUE(html != NULL);
    ok = true;
    for (uint32_t seed = 1; seed <= 10 && ok; seed++)
        ok = randomized_diag_case(utest_fixture, BRD_DIAG_HTML, 0, html, seed);
    free(html);
    ASSERT_TRUE(ok);
}

UTEST_F(DiagFixture, edit_ahead_of_scan_head_keeps_prefix)
{
    int error_rows[] = { 50 };
    size_t len = 0;
    char *text = build_numbered_object(300, error_rows, 1, &len);
    ASSERT_TRUE(text != NULL);
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    free(text);
    BrdDoc *doc = utest_fixture->doc;

    int guard = 0;
    while (brd_diag_valid_to(doc) < 10 && guard++ < 100000)
        brd_diag_scan_step(doc, 1);
    ASSERT_TRUE(brd_diag_valid_to(doc) >= 10);
    ASSERT_TRUE(brd_diag_valid_to(doc) < 50);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 200, 0, (const uint8_t *)" ", 1,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(doc));
    ASSERT_EQ(1, count_code(doc, BRD_DIAG_JSON_EXPECT_COLON));
    ASSERT_EQ(1, count_row(doc, 50, BRD_DIAG_JSON_EXPECT_COLON));
    ASSERT_EQ((uint32_t)doc->line_count, brd_diag_valid_to(doc));
}

UTEST_F(DiagFixture, second_edit_during_rescan_keeps_spans)
{
    int error_rows[] = { 150, 250, 280 };
    size_t len = 0;
    char *text = build_numbered_object(320, error_rows, 3, &len);
    ASSERT_TRUE(text != NULL);
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    free(text);
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));
    ASSERT_EQ(3, count_code(doc, BRD_DIAG_JSON_EXPECT_COLON));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 100, 0, (const uint8_t *)" ", 1,
                                     &ei, &nr, &nc));
    for (int i = 0; i < 30; i++) brd_diag_scan_step(doc, 1);
    ASSERT_TRUE(brd_diag_pending(doc));

    ASSERT_TRUE(brd_doc_insert_bytes(doc, 250, 0, (const uint8_t *)" ", 1,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(doc));
    ASSERT_EQ(3, count_code(doc, BRD_DIAG_JSON_EXPECT_COLON));
    ASSERT_EQ(1, count_row(doc, 150, BRD_DIAG_JSON_EXPECT_COLON));
    ASSERT_EQ(1, count_row(doc, 250, BRD_DIAG_JSON_EXPECT_COLON));
    ASSERT_EQ(1, count_row(doc, 280, BRD_DIAG_JSON_EXPECT_COLON));
}

UTEST_F(DiagFixture, convergence_keeps_tail)
{
    enum { ROWS = 200 };
    size_t cap = (size_t)ROWS * 40 + 64;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    n += (size_t)snprintf(text + n, cap - n, "{\n");
    for (int i = 1; i < ROWS; i++) {
        if (i == 150)
            n += (size_t)snprintf(text + n, cap - n, "  \"bad\" 1,\n");
        else if (i == ROWS - 1)
            n += (size_t)snprintf(text + n, cap - n, "  \"k%d\": %d\n", i, i);
        else
            n += (size_t)snprintf(text + n, cap - n, "  \"k%d\": %d,\n", i, i);
    }
    n += (size_t)snprintf(text + n, cap - n, "}\n");
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    const BrdDiagSpan *s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(150u, s->row);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 1, 2,
                                     (const uint8_t *)"x", 1, &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2u, brd_diag_count(utest_fixture->doc));

    ASSERT_TRUE(brd_doc_backspace(utest_fixture->doc, 1, 3, 1, &ei, &nr,
                                  &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(150u, s->row);
    free(text);
}

UTEST_F(DiagFixture, eof_error_cleared_on_later_line)
{
    ASSERT_TRUE(open_text(utest_fixture, "  [\n1,\n1,\n1\n",
                          BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    const BrdDiagSpan *s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(0u, s->row);
    ASSERT_EQ(2u, s->start);
    ASSERT_EQ(BRD_DIAG_JSON_UNCLOSED, s->code);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 3, 1,
                                     (const uint8_t *)"]", 1, &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, eof_error_not_duplicated_on_edit)
{
    ASSERT_TRUE(open_text(utest_fixture, "  [\n1,\n1,\n1\n",
                          BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 1, 2,
                                     (const uint8_t *)" ", 1, &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    const BrdDiagSpan *s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(0u, s->row);
    ASSERT_EQ(2u, s->start);
    ASSERT_EQ(BRD_DIAG_JSON_UNCLOSED, s->code);
}

UTEST_F(DiagFixture, checkpoint_state_is_row_start)
{
    enum { LAST = 122 };
    size_t cap = 256u + (size_t)LAST * 40u;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    n += (size_t)snprintf(text + n, cap - n, "  [\n");
    for (int i = 1; i < 64; i++)
        n += (size_t)snprintf(text + n, cap - n, "1,\n");
    n += (size_t)snprintf(text + n, cap - n, "{\"a\":1\n");
    n += (size_t)snprintf(text + n, cap - n, "},\n");
    for (int i = 66; i < LAST - 1; i++)
        n += (size_t)snprintf(text + n, cap - n, "1,\n");
    n += (size_t)snprintf(text + n, cap - n, "1\n");

    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    const BrdDiagSpan *s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(0u, s->row);
    ASSERT_EQ(2u, s->start);
    ASSERT_EQ(BRD_DIAG_JSON_UNCLOSED, s->code);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, LAST - 1, 1,
                                     (const uint8_t *)"]", 1, &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
    free(text);
}

UTEST_F(DiagFixture, eof_error_survives_convergence)
{
    enum { LAST = 200 };
    size_t cap = 256u + (size_t)LAST * 40u;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    n += (size_t)snprintf(text + n, cap - n, "  [\n");
    for (int i = 1; i < LAST - 1; i++) {
        if (i == 150)
            n += (size_t)snprintf(text + n, cap - n, "1 2,\n");
        else
            n += (size_t)snprintf(text + n, cap - n, "1,\n");
    }
    n += (size_t)snprintf(text + n, cap - n, "1\n");

    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2u, brd_diag_count(utest_fixture->doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 100, 2,
                                     (const uint8_t *)" ", 1, &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2u, brd_diag_count(utest_fixture->doc));

    const BrdDiagSpan *row0 = NULL;
    uint32_t n0 = 0;
    ASSERT_EQ(1, brd_diag_line_view(utest_fixture->doc, 0, &row0, &n0));
    ASSERT_EQ(2u, row0[0].start);
    ASSERT_EQ(BRD_DIAG_JSON_UNCLOSED, row0[0].code);

    const BrdDiagSpan *row150 = NULL;
    uint32_t n150 = 0;
    ASSERT_TRUE(brd_diag_line_view(utest_fixture->doc, 150, &row150, &n150) > 0);
    ASSERT_EQ(BRD_DIAG_JSON_EXPECT_COMMA, row150[0].code);
    free(text);
}

UTEST_F(DiagFixture, next_prev_wrap)
{
    ASSERT_TRUE(open_text(utest_fixture, "}\n1\n}\n", BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2u, brd_diag_count(utest_fixture->doc));
    BrdDiagSpan s;
    ASSERT_TRUE(brd_diag_next(utest_fixture->doc, 0, 0, 1, &s));
    ASSERT_EQ(2u, s.row);
    ASSERT_TRUE(brd_diag_next(utest_fixture->doc, 2, 0, 1, &s));
    ASSERT_EQ(0u, s.row);
    ASSERT_TRUE(brd_diag_next(utest_fixture->doc, 0, 0, -1, &s));
    ASSERT_EQ(2u, s.row);
    ASSERT_TRUE(brd_diag_next(utest_fixture->doc, 2, 0, -1, &s));
    ASSERT_EQ(0u, s.row);
}

UTEST_F(DiagFixture, deep_nesting)
{
    enum { N = 600 };
    char *text = (char *)malloc((size_t)N * 2 + 2);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    for (int i = 0; i < N; i++) text[n++] = '[';
    for (int i = 0; i < N; i++) text[n++] = ']';
    text[n++] = '\n';
    text[n] = 0;
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    free(text);
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_TRUE(count_code(utest_fixture->doc,
                           BRD_DIAG_JSON_NESTING_TOO_DEEP) >= 1);
}

UTEST_F(DiagFixture, error_cap_default)
{
    enum { N = 150 };
    char *text = (char *)malloc((size_t)N * 2 + 1);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    for (int i = 0; i < N; i++) {
        text[n++] = '}';
        text[n++] = '\n';
    }
    text[n] = 0;
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    free(text);
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(BRD_DIAG_MAX_SPANS_DEFAULT,
              brd_diag_count(utest_fixture->doc));
    ASSERT_TRUE(brd_diag_truncated(utest_fixture->doc));
}

UTEST_F(DiagFixture, error_cap_exact)
{
    enum { N = 100 };
    char *text = (char *)malloc((size_t)N * 2 + 1);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    for (int i = 0; i < N; i++) {
        text[n++] = '}';
        text[n++] = '\n';
    }
    text[n] = 0;
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    free(text);
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ((uint32_t)N, brd_diag_count(utest_fixture->doc));
    ASSERT_FALSE(brd_diag_truncated(utest_fixture->doc));
}

UTEST_F(DiagFixture, unlimited_cap_keeps_all_errors)
{
    enum { N = 300 };
    char *text = (char *)malloc((size_t)N * 2 + 1);
    ASSERT_TRUE(text != NULL);
    for (int i = 0; i < N; i++) {
        text[i * 2] = '}';
        text[i * 2 + 1] = '\n';
    }
    text[N * 2] = 0;
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    free(text);
    brd_diag_detach(utest_fixture->doc);
    ASSERT_TRUE(brd_diag_attach_limit(utest_fixture->doc, BRD_DIAG_JSON,
                                      BRD_DIAG_JSON_STRICT, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ((uint32_t)N, brd_diag_count(utest_fixture->doc));
    ASSERT_FALSE(brd_diag_truncated(utest_fixture->doc));
}

UTEST_F(DiagFixture, error_cap_custom)
{
    ASSERT_TRUE(open_text(utest_fixture, "}\n}\n}\n",
                          BRD_DIAG_JSON_STRICT));
    brd_diag_detach(utest_fixture->doc);
    ASSERT_TRUE(brd_diag_attach_limit(utest_fixture->doc, BRD_DIAG_JSON,
                                      BRD_DIAG_JSON_STRICT, 2));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2u, brd_diag_count(utest_fixture->doc));
    ASSERT_TRUE(brd_diag_truncated(utest_fixture->doc));
}

UTEST_F(DiagFixture, supports_languages)
{
    ASSERT_TRUE(brd_diag_supports(BRD_DIAG_JSON));
    ASSERT_TRUE(brd_diag_supports(BRD_DIAG_HTML));
    ASSERT_TRUE(brd_diag_supports(BRD_DIAG_XML));
    ASSERT_FALSE(brd_diag_supports(BRD_DIAG_NONE));
    ASSERT_FALSE(brd_diag_supports((BrdDiagLang)99));

    ASSERT_TRUE(open_text(utest_fixture, "{}\n", BRD_DIAG_JSON_STRICT));
    brd_diag_detach(utest_fixture->doc);
    ASSERT_FALSE(brd_diag_attach(utest_fixture->doc, (BrdDiagLang)99, 0));
    ASSERT_TRUE(utest_fixture->doc->diag == NULL);
}

UTEST_F(DiagFixture, markup_tag_table_sorted)
{
    (void)utest_fixture;
    ASSERT_TRUE(brd_diag_markup_tags_sorted());
}

UTEST_F(DiagFixture, messages)
{
    (void)utest_fixture;
    for (uint16_t code = 1; code <= BRD_DIAG_JSON_NESTING_TOO_DEEP; code++) {
        const char *m = brd_diag_message(code);
        ASSERT_TRUE(m != NULL && m[0] != 0);
    }
    ASSERT_EQ(0, strcmp(brd_diag_message(BRD_DIAG_JSON_TRAILING_COMMA),
                        "Trailing comma"));
    ASSERT_TRUE(brd_diag_message(0xFFFFu)[0] != 0);
}

UTEST_F(DiagFixture, detach_clears)
{
    ASSERT_TRUE(open_text(utest_fixture, "{\"a\": 1,}\n",
                          BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_TRUE(brd_diag_count(utest_fixture->doc) > 0);
    brd_diag_detach(utest_fixture->doc);
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
    ASSERT_FALSE(brd_diag_pending(utest_fixture->doc));
    ASSERT_TRUE(brd_diag_attach(utest_fixture->doc, BRD_DIAG_JSON,
                                BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, html_valid)
{
    const char *text =
        "<!DOCTYPE html>\n"
        "<html><head><meta charset=\"utf-8\"><title>Probe</title></head>\n"
        "<body>\n"
        "<!-- comment -->\n"
        "<UL><LI>one<LI>two</UL>\n"
        "<p>para<p>next\n"
        "<script>if (a < b) { document.write(\"</div>\"); }</script>\n"
        "<style>a { color: red; }</style>\n"
        "<my-widget data-x=1 hidden></my-widget>\n"
        "<br><img src=\"a.png\">\n"
        "</body></html>\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, html_unclosed_and_mismatch)
{
    ASSERT_TRUE(open_text_lang(utest_fixture, "<div><span>\n",
                               BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(2, count_code(utest_fixture->doc,
                            BRD_DIAG_MARKUP_UNCLOSED_TAG));

    ASSERT_TRUE(open_text_lang(utest_fixture, "<div><span></div>\n",
                               BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MARKUP_MISMATCHED_CLOSE));

    ASSERT_TRUE(open_text_lang(utest_fixture, "</div>\n", BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MARKUP_STRAY_CLOSE));
}

UTEST_F(DiagFixture, html_optional_tags_and_raw_text)
{
    const char *text =
        "<html><head><title>t</title><body>\n"
        "<ul><li>a<li>b</ul><p>x<p>y\n"
        "<table><tr><td>a<td>b<tr><td>c</table>\n"
        "<script>if (a < b) { x(\"</div>\"); }</script>\n"
        "<style>a { content: \"</div>\"; }</style>\n"
        "<textarea></div></textarea>\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, html_implicit_head_close)
{
    const char *text =
        "<html><head><title>t</title>"
        "<div>x</div></head><body></body></html>\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, html_multiline_tag_and_comment)
{
    const char *text =
        "<div\n"
        "  class=\"x\"\n"
        "  hidden\n"
        ">\n"
        "</div>\n"
        "<!-- ok -->\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    ASSERT_TRUE(open_text_lang(utest_fixture, "<!-- x\n", BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MARKUP_UNTERMINATED_COMMENT));
}

UTEST_F(DiagFixture, html_incremental_close)
{
    ASSERT_TRUE(open_text_lang(utest_fixture, "<div><span>\n\n\n",
                               BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2u, brd_diag_count(utest_fixture->doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 2, 0,
                                     (const uint8_t *)"</span></div>", 13,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, html_budget_deterministic)
{
    const char *text = "<div\n  class=\"x\"\n>\n<span\n>\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL && n1 > 0);

    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 4096));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
}

UTEST_F(DiagFixture, html_checkpoint_state_is_row_start)
{
    enum { LAST = 122 };
    size_t cap = 256u + (size_t)LAST * 16u;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    n += (size_t)snprintf(text + n, cap - n, "<section>\n");
    for (int i = 1; i < 64; i++)
        n += (size_t)snprintf(text + n, cap - n, "x\n");
    n += (size_t)snprintf(text + n, cap - n, "<div>\n");
    n += (size_t)snprintf(text + n, cap - n, "</div>\n");
    for (int i = 66; i < LAST - 1; i++)
        n += (size_t)snprintf(text + n, cap - n, "x\n");
    n += (size_t)snprintf(text + n, cap - n, "</section>\n");

    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, LAST - 1, 10,
                                     (const uint8_t *)" ", 1, &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
    free(text);
}

UTEST_F(DiagFixture, html_convergence_reuses_state)
{
    enum { ROWS = 400 };
    size_t cap = 512u + (size_t)ROWS * 8u;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    n += (size_t)snprintf(text + n, cap - n, "<div>\n");
    for (int i = 1; i < ROWS - 1; i++) {
        if (i == 150)
            n += (size_t)snprintf(text + n, cap - n, "</span>\n");
        else
            n += (size_t)snprintf(text + n, cap - n, "x\n");
    }
    n += (size_t)snprintf(text + n, cap - n, "x\n");
    text[n] = 0;

    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_HTML, 0));
    free(text);
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2u, brd_diag_count(utest_fixture->doc));
    BrdDoc *doc = utest_fixture->doc;

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 100, 0, (const uint8_t *)" ", 1,
                                     &ei, &nr, &nc));
    for (int i = 0; i < ROWS && brd_diag_pending(doc); i++)
        brd_diag_scan_step(doc, 1);
    ASSERT_FALSE(brd_diag_pending(doc));
    ASSERT_EQ((uint32_t)doc->line_count, brd_diag_valid_to(doc));
    ASSERT_EQ(2u, brd_diag_count(doc));
}

UTEST_F(DiagFixture, xml_valid)
{
    const char *text =
        "<?xml version=\"1.0\"?>\n"
        "<!DOCTYPE root [ <!ENTITY e \"x>y\"> ]>\n"
        "<root xmlns:p=\"urn:x\" p:a=\"1\">\n"
        "  <!-- comment -->\n"
        "  <?pi data?>\n"
        "  <p:item><![CDATA[a < b && c]]></p:item>\n"
        "  <empty/>\n"
        "  <a>&amp;&#65;&#x42;</a>\n"
        "</root>\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, xml_structure_errors)
{
    ASSERT_TRUE(open_text_lang(utest_fixture, "<a><b></a>\n",
                               BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MARKUP_MISMATCHED_CLOSE));

    ASSERT_TRUE(open_text_lang(utest_fixture, "<a><b>\n", BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(2, count_code(utest_fixture->doc,
                            BRD_DIAG_MARKUP_UNCLOSED_TAG));

    ASSERT_TRUE(open_text_lang(utest_fixture, "</a>\n", BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MARKUP_STRAY_CLOSE));
}

UTEST_F(DiagFixture, xml_attrs_entities_comments)
{
    ASSERT_TRUE(open_text_lang(utest_fixture, "<a b=c d></a>\n",
                               BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_XML_UNQUOTED_ATTR));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MARKUP_INVALID_ATTR));

    ASSERT_TRUE(open_text_lang(utest_fixture, "<a>&</a>\n",
                               BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_XML_INVALID_ENTITY));

    ASSERT_TRUE(open_text_lang(utest_fixture, "<a><!-- x -- y --></a>\n",
                               BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_XML_INVALID_COMMENT));
}

UTEST_F(DiagFixture, xml_names_and_roots)
{
    ASSERT_TRUE(open_text_lang(utest_fixture, "<a:b:c/>\n", BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_XML_INVALID_NAME));

    ASSERT_TRUE(open_text_lang(utest_fixture, "<a/><b/>\n", BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_XML_MULTIPLE_ROOTS));

    ASSERT_TRUE(open_text_lang(utest_fixture, "x<a/>\n", BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_XML_TEXT_OUTSIDE_ROOT));

    ASSERT_TRUE(open_text_lang(utest_fixture, "<a/>x\n", BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_XML_TEXT_OUTSIDE_ROOT));
}

UTEST_F(DiagFixture, xml_text_outside_root_is_one_run)
{
    ASSERT_TRUE(open_text_lang(utest_fixture, "<a/>\nhello world\n",
                               BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_XML_TEXT_OUTSIDE_ROOT));
}

UTEST_F(DiagFixture, xml_incremental_close)
{
    ASSERT_TRUE(open_text_lang(utest_fixture, "<a><b>\n\n", BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2u, brd_diag_count(utest_fixture->doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 2, 0,
                                     (const uint8_t *)"</b></a>", 8, &ei, &nr,
                                     &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, xml_budget_deterministic)
{
    const char *text = "<a\n  b=\"c\"\n>\n<b\n>\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL && n1 > 0);

    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 4096));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
}

static char *read_asset(const char *name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", BRED4_ACCEPTANCE_DIR, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)n + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = 0;
    return buf;
}

UTEST_F(DiagFixture, acceptance_assets)
{
    struct {
        const char *name;
        BrdDiagJsonMode mode;
        uint32_t count;
        uint16_t code;
    } cases[] = {
        { "valid.json", BRD_DIAG_JSON_STRICT, 0, 0 },
        { "invalid_unclosed.json", BRD_DIAG_JSON_STRICT, 1,
          BRD_DIAG_JSON_UNCLOSED },
        { "invalid_tokens.jsonc", BRD_DIAG_JSONC, 1,
          BRD_DIAG_JSON_EXPECT_COLON },
        { "invalid_tokens.jsonl", BRD_DIAG_JSONL, 1,
          BRD_DIAG_JSON_EXPECT_COMMA },
        { "invalid_wrap.json", BRD_DIAG_JSON_STRICT, 2,
          BRD_DIAG_JSON_EXPECT_COLON },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char *text = read_asset(cases[i].name);
        ASSERT_TRUE_MSG(text != NULL, cases[i].name);
        ASSERT_TRUE(open_text(utest_fixture, text, cases[i].mode));
        free(text);
        ASSERT_TRUE(scan_all(utest_fixture->doc));
        ASSERT_EQ_MSG(cases[i].count, brd_diag_count(utest_fixture->doc),
                      cases[i].name);
        if (cases[i].code)
            ASSERT_TRUE_MSG(count_code(utest_fixture->doc, cases[i].code) > 0,
                            cases[i].name);
    }

    char *text = read_asset("invalid_tokens.json");
    ASSERT_TRUE(text != NULL);
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    free(text);
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_TRUE(brd_diag_count(utest_fixture->doc) >= 6);
    ASSERT_TRUE(count_code(utest_fixture->doc,
                           BRD_DIAG_JSON_TRAILING_COMMA) > 0);
    ASSERT_TRUE(count_code(utest_fixture->doc,
                           BRD_DIAG_JSON_MISMATCHED_BRACKET) > 0);
    ASSERT_TRUE(count_code(utest_fixture->doc,
                           BRD_DIAG_JSON_INVALID_ESCAPE) > 0);

    struct {
        const char *name;
        BrdDiagLang lang;
        uint32_t count;
        uint16_t code;
    } mcases[] = {
        { "valid.html", BRD_DIAG_HTML, 0, 0 },
        { "invalid_unclosed.html", BRD_DIAG_HTML, 2,
          BRD_DIAG_MARKUP_UNCLOSED_TAG },
        { "invalid_tags.html", BRD_DIAG_HTML, 1,
          BRD_DIAG_MARKUP_MISMATCHED_CLOSE },
        { "invalid_stray.html", BRD_DIAG_HTML, 1,
          BRD_DIAG_MARKUP_STRAY_CLOSE },
        { "invalid_tokens.html", BRD_DIAG_HTML, 1,
          BRD_DIAG_MARKUP_MISMATCHED_CLOSE },
        { "valid.xml", BRD_DIAG_XML, 0, 0 },
        { "invalid_unclosed.xml", BRD_DIAG_XML, 2,
          BRD_DIAG_MARKUP_UNCLOSED_TAG },
        { "invalid_tags.xml", BRD_DIAG_XML, 1,
          BRD_DIAG_MARKUP_MISMATCHED_CLOSE },
        { "invalid_attrs.xml", BRD_DIAG_XML, 2,
          BRD_DIAG_XML_UNQUOTED_ATTR },
        { "invalid_entity.xml", BRD_DIAG_XML, 1,
          BRD_DIAG_XML_INVALID_ENTITY },
        { "invalid_roots.xml", BRD_DIAG_XML, 1,
          BRD_DIAG_XML_MULTIPLE_ROOTS },
        { "invalid_tokens.xml", BRD_DIAG_XML, 3,
          BRD_DIAG_XML_INVALID_ENTITY },
    };
    for (size_t i = 0; i < sizeof(mcases) / sizeof(mcases[0]); i++) {
        char *mtext = read_asset(mcases[i].name);
        ASSERT_TRUE_MSG(mtext != NULL, mcases[i].name);
        ASSERT_TRUE(open_text_lang(utest_fixture, mtext, mcases[i].lang, 0));
        free(mtext);
        ASSERT_TRUE(scan_all(utest_fixture->doc));
        ASSERT_EQ_MSG(mcases[i].count, brd_diag_count(utest_fixture->doc),
                      mcases[i].name);
        if (mcases[i].code)
            ASSERT_TRUE_MSG(count_code(utest_fixture->doc,
                                       mcases[i].code) > 0,
                            mcases[i].name);
    }
}

UTEST_MAIN();
