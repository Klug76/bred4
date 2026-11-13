/*
 * tests/test_brd_diag.c — structural JSON diagnostics: parser rules,
 * modes, error ranges, incremental resume and the public query API.
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/diag/brd_diag.h"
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

static bool open_text(struct DiagFixture *fx, const char *text,
                      BrdDiagJsonMode mode)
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
    return brd_diag_attach(d, BRD_DIAG_JSON, mode);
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
    ASSERT_FALSE(brd_diag_supports(BRD_DIAG_NONE));
    ASSERT_FALSE(brd_diag_supports((BrdDiagLang)99));

    ASSERT_TRUE(open_text(utest_fixture, "{}\n", BRD_DIAG_JSON_STRICT));
    brd_diag_detach(utest_fixture->doc);
    ASSERT_FALSE(brd_diag_attach(utest_fixture->doc, (BrdDiagLang)99, 0));
    ASSERT_TRUE(utest_fixture->doc->diag == NULL);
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
}

UTEST_MAIN();
