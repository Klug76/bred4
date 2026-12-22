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
    brd_schema_release_all();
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

static int count_sev(BrdDoc *doc, uint8_t severity)
{
    int n = 0;
    for (int r = 0; r < doc->line_count; r++) {
        const BrdDiagSpan *s = NULL;
        uint32_t c = 0;
        if (brd_diag_line_view(doc, r, &s, &c) <= 0) continue;
        for (uint32_t i = 0; i < c; i++)
            if (s[i].severity == severity) n++;
    }
    return n;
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
        else if (i == 100)
            n += (size_t)snprintf(text + n, cap - n, "<td>cell</td>\n");
        else if (i == 300)
            n += (size_t)snprintf(text + n, cap - n, "<li>item</li>\n");
        else
            n += (size_t)snprintf(text + n, cap - n, "x\n");
    }
    n += (size_t)snprintf(text + n, cap - n, "x\n");
    text[n] = 0;
    if (out_len) *out_len = n;
    return text;
}

/* A single minified-JSON row (~300 KB) with two missing-colon errors
 * planted at deep offsets; long enough for several intra-row
 * checkpoints (64 KiB interval). */
static char *build_mega_row_json(size_t *out_len)
{
    enum { PAIRS = 30000, ERR1_AT = 8000, ERR2_AT = 22000 };
    size_t cap = (size_t)PAIRS * 16u + 64u;
    char *text = (char *)malloc(cap);
    if (!text) return NULL;
    size_t n = 0;
    n += (size_t)snprintf(text + n, cap - n, "{");
    for (int i = 0; i < PAIRS; i++) {
        if (i == ERR1_AT || i == ERR2_AT)
            n += (size_t)snprintf(text + n, cap - n, "\"k%d\" 1,", i);
        else
            n += (size_t)snprintf(text + n, cap - n, "\"k%d\":1,", i);
    }
    n += (size_t)snprintf(text + n, cap - n, "}");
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

    char *mega = build_mega_row_json(&len);
    ASSERT_TRUE(mega != NULL);
    ok = true;
    for (uint32_t seed = 1; seed <= 8 && ok; seed++)
        ok = randomized_diag_case(utest_fixture, BRD_DIAG_JSON,
                                  BRD_DIAG_JSON_STRICT, mega, seed);
    free(mega);
    ASSERT_TRUE(ok);
}

UTEST_F(DiagFixture, intra_row_checkpoint_resume)
{
    size_t len = 0;
    char *text = build_mega_row_json(&len);
    ASSERT_TRUE(text != NULL);
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    free(text);
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, utest_fixture->doc->line_count);
    ASSERT_TRUE(brd_diag_count(utest_fixture->doc) >= 2);

    /* Edit deep inside the row; the rescan must resume from an intra-row
     * checkpoint (byte 131072 here), not from byte 0. */
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    int col = 150000;
    ASSERT_TRUE((uint32_t)col < brd_doc_line_len(doc, 0));
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, col, (const uint8_t *)"x", 1,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(brd_diag_pending(doc));
    brd_diag_scan_step(doc, 1);
    ASSERT_TRUE(doc->diag->scan_off > 1);
    ASSERT_TRUE(scan_all(doc));

    BrdSaveOpts opts = { BRD_ENC_UTF8, BRD_EOL_NONE, false };
    BrdSaveStats stats = { .unrepr_row0 = -1 };
    size_t bytes_len = 0;
    uint8_t *bytes = brd_doc_serialize(doc, &opts, &bytes_len, &stats);
    ASSERT_TRUE(bytes != NULL);
    FloPool *pool2 = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool2 != NULL);
    BrdFile *f2 = brd_file_from_mem(bytes, bytes_len);
    ASSERT_TRUE(f2 != NULL);
    BrdDoc *fresh = brd_doc_from_file(f2, pool2);
    ASSERT_TRUE(fresh != NULL);
    ASSERT_TRUE(brd_diag_attach_limit(fresh, BRD_DIAG_JSON,
                                      BRD_DIAG_JSON_STRICT, 100000));
    ASSERT_TRUE(scan_all(fresh));
    ASSERT_TRUE(spans_equal(doc, fresh));
    brd_doc_close(fresh);
    brd_file_close(f2);
    size_t live = 0, bytes_live = 0;
    flo_live_state(pool2, &live, &bytes_live);
    ASSERT_EQ(0u, live);
    ASSERT_EQ(0u, bytes_live);
    flo_pool_destroy(pool2);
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
    ASSERT_TRUE(brd_diag_supports(BRD_DIAG_CSS));
    ASSERT_TRUE(brd_diag_supports(BRD_DIAG_CSV));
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

UTEST_F(DiagFixture, markup_content_table_sorted)
{
    (void)utest_fixture;
    ASSERT_TRUE(brd_diag_markup_content_sorted());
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

UTEST_F(DiagFixture, html_content_model_errors)
{
    const char *text =
        "<table><td>x</td></table>\n"
        "<p><li>item</li></p>\n"
        "<div><option>x</option></div>\n"
        "<table><thead><td>x</td></thead></table>\n"
        "<ul><li>one</li></ul>\n"
        "<table><tbody><tr><td>ok</td></tr></tbody></table>\n"
        "<my-list><li>custom</li></my-list>\n"
        "<select><option>a</option></select>\n"
        "<dl><dt>t<dd>d</dl>\n"
        "<table><caption>c<tbody><tr><td>x</td></tr></tbody></table>\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(4u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(4, count_code(utest_fixture->doc,
                            BRD_DIAG_MARKUP_UNEXPECTED_TAG));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 0,
                           BRD_DIAG_MARKUP_UNEXPECTED_TAG));
}

UTEST_F(DiagFixture, html_content_model_incremental_matches_fresh)
{
    const char *text =
        "<ul>\n"
        "<li>a</li>\n"
        "<td>stray</td>\n"
        "<li>b</li>\n"
        "</ul>\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL && n1 > 0);

    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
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

/* An entity opened at EOL must not publish a span past the row. */
UTEST_F(DiagFixture, xml_entity_eol_span_clamped)
{
    ASSERT_TRUE(open_text_lang(utest_fixture, "<a>&\n</a>\n",
                               BRD_DIAG_XML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    uint32_t n = 0;
    BrdDiagSpan *s = collect_spans(utest_fixture->doc, &n);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(1u, n);
    ASSERT_EQ((uint32_t)BRD_DIAG_XML_INVALID_ENTITY, (uint32_t)s->code);
    ASSERT_EQ(0u, s->row);
    ASSERT_EQ(3u, s->start);
    ASSERT_EQ(4u, s->end);          /* "<a>&" is four bytes */
    free(s);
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

UTEST_F(DiagFixture, css_valid)
{
    const char *text =
        "/* header comment */\n"
        "body, .cls > #id:hover {\n"
        "  color: #f00; /* inline */\n"
        "  font-family: \"Times New Roman\", serif;\n"
        "}\n"
        "@media (max-width: 600px) {\n"
        "  .a { content: 'it\\'s'; }\n"
        "}\n"
        "div { /* cross-row\ncomment */ background: url(x.png); }\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_CSS, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ((uint32_t)utest_fixture->doc->line_count,
              brd_diag_valid_to(utest_fixture->doc));
}

/* Only "/" + "*" opens a CSS comment; a lone slash is a delimiter. */
UTEST_F(DiagFixture, css_slash_is_not_comment)
{
    const char *calc = "a { width: calc(100% / 2); }\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, calc, BRD_DIAG_CSS, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    ASSERT_TRUE(open_text_lang(utest_fixture, calc, BRD_DIAG_CSS, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    ASSERT_TRUE(open_text_lang(utest_fixture,
                               "a { background: url(//example.com/x.png); }\n",
                               BRD_DIAG_CSS, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    /* the pair split across lines: the newline breaks the slash pair */
    ASSERT_TRUE(open_text_lang(utest_fixture, "a { width: calc(100% /\n2); }\n",
                               BRD_DIAG_CSS, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    /* the byte after a lone slash must be reprocessed as code */
    ASSERT_TRUE(open_text_lang(utest_fixture, "a{color:red/}\n",
                               BRD_DIAG_CSS, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, css_errors)
{
    const char *text =
        "x { color: red }\n"
        "}\n"
        "a {\n"
        "/* comment\n"
        "still */\n"
        "b { c: \"unterminated\n"
        "more }\n"
        "c { /* comment\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_CSS, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(5u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_CSS_STRAY_CLOSE));
    ASSERT_EQ(2, count_code(utest_fixture->doc, BRD_DIAG_CSS_UNCLOSED));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_CSS_INVALID_STRING));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_CSS_UNTERMINATED_COMMENT));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1, BRD_DIAG_CSS_STRAY_CLOSE));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 2, BRD_DIAG_CSS_UNCLOSED));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 5, BRD_DIAG_CSS_INVALID_STRING));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 7,
                           BRD_DIAG_CSS_UNTERMINATED_COMMENT));
}

UTEST_F(DiagFixture, css_budget_deterministic)
{
    const char *text =
        ".a {\n"
        "  content: \"multi\n"
        "line? no */ x\";\n"
        "/* comment\n"
        "spans */ }\n"
        "b { c: d }\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_CSS, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL);

    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_CSS, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 4096));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
}

UTEST_F(DiagFixture, css_incremental_matches_fresh)
{
    const char *text =
        ".a {\n"
        "  color: red;\n"
        "}\n"
        "/* comment\n"
        "tail */\n"
        "b { c: d }\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_CSS, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 1, 10,
                                     (const uint8_t *)"x", 1, &ei, &nr,
                                     &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
}

UTEST_F(DiagFixture, csv_valid)
{
    const char *text =
        "name,qty,note\n"
        "alpha,1,\"x,y\"\n"
        "beta,2,\"multi\nline\"\n"
        "\n"
        ",3,\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_CSV,
                               BRD_DIAG_CSV_COMMA));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ((uint32_t)utest_fixture->doc->line_count,
              brd_diag_valid_to(utest_fixture->doc));
}

UTEST_F(DiagFixture, csv_errors)
{
    const char *text =
        "a,b,c\n"
        "x,y\n"
        "1,2,3,4\n"
        "\"ok\",5,6\n"
        "q,\"unterminated\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_CSV,
                               BRD_DIAG_CSV_COMMA));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(3u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(2, count_code(utest_fixture->doc, BRD_DIAG_CSV_COLUMN_MISMATCH));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_CSV_UNCLOSED_QUOTE));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1, BRD_DIAG_CSV_COLUMN_MISMATCH));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 2, BRD_DIAG_CSV_COLUMN_MISMATCH));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 4, BRD_DIAG_CSV_UNCLOSED_QUOTE));
}

UTEST_F(DiagFixture, csv_dialects)
{
    ASSERT_TRUE(open_text_lang(utest_fixture, "a;b;c\nx;y\n",
                               BRD_DIAG_CSV, BRD_DIAG_CSV_SEMICOLON));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_CSV_COLUMN_MISMATCH));

    ASSERT_TRUE(open_text_lang(utest_fixture, "a\tb\nx\tc\td\n",
                               BRD_DIAG_CSV, BRD_DIAG_CSV_TAB));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_CSV_COLUMN_MISMATCH));

    ASSERT_TRUE(open_text_lang(utest_fixture, "a;b\nx,y\n",
                               BRD_DIAG_CSV, BRD_DIAG_CSV_SEMICOLON));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, csv_incremental_matches_fresh)
{
    const char *text =
        "a,b,c\n"
        "1,2,3\n"
        "\"m\nulti\",4,5\n"
        "x,y\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_CSV,
                               BRD_DIAG_CSV_COMMA));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL && n1 > 0);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 1, 2,
                                     (const uint8_t *)"9", 1, &ei, &nr,
                                     &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
}

/* ── JSON schema ───────────────────────────────────────────────────── */

static bool open_text_schema(struct DiagFixture *fx, const char *text,
                             BrdDiagJsonMode mode, const char *key)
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
    return brd_diag_attach_json_schema(d, mode, key, 0);
}

static const char k_test_schema[] =
    "{\"type\":\"object\","
    "\"properties\":{"
    "\"name\":{\"type\":\"string\",\"enum\":[\"a\",\"b\"]},"
    "\"count\":{\"type\":\"number\",\"minimum\":1,\"maximum\":10},"
    "\"tags\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},"
    "\"maxItems\":2},"
    "\"req\":{\"type\":\"string\"},"
    "\"nested\":{\"type\":\"object\",\"properties\":{\"x\":"
    "{\"type\":\"number\"}},\"required\":[\"x\"],"
    "\"additionalProperties\":false}"
    "},"
    "\"required\":[\"name\",\"req\"],"
    "\"additionalProperties\":false}";

UTEST_F(DiagFixture, json_dom_parse)
{
    (void)utest_fixture;
    BrdJsonDom *dom = NULL;
    const char *text =
        "{\"a\": [1, -2.5e2], \"b\": \"x\\ny\", \"c\": true, \"d\": null}";
    ASSERT_TRUE(brd_json_dom_parse(text, strlen(text), &dom));
    ASSERT_EQ(BRD_JSON_OBJECT, brd_json_type(dom, 0));
    ASSERT_EQ(4, brd_json_members(dom, 0));
    BrdJsonNode a = brd_json_member(dom, 0, "a");
    ASSERT_EQ(BRD_JSON_ARRAY, brd_json_type(dom, a));
    ASSERT_EQ(2u, brd_json_array_len(dom, a));
    ASSERT_EQ(1.0, brd_json_num(dom, brd_json_at(dom, a, 0)));
    ASSERT_EQ(-250.0, brd_json_num(dom, brd_json_at(dom, a, 1)));
    BrdJsonNode b = brd_json_member(dom, 0, "b");
    uint32_t l = 0;
    const char *sv = brd_json_str(dom, b, &l);
    ASSERT_EQ(3u, l);
    ASSERT_EQ(0, memcmp(sv, "x\ny", 3));
    ASSERT_EQ(BRD_JSON_BOOL,
              brd_json_type(dom, brd_json_member(dom, 0, "c")));
    ASSERT_TRUE(brd_json_bool(dom, brd_json_member(dom, 0, "c")));
    ASSERT_EQ(BRD_JSON_NULL,
              brd_json_type(dom, brd_json_member(dom, 0, "d")));
    brd_json_dom_free(dom);

    ASSERT_FALSE(brd_json_dom_parse("{\"a\":}", 6, &dom));
    ASSERT_FALSE(brd_json_dom_parse("{\"a\": 1,}", 9, &dom));
    ASSERT_FALSE(brd_json_dom_parse("[1, 2", 5, &dom));
    ASSERT_FALSE(brd_json_dom_parse("{\"a\" 1}", 7, &dom));
}

UTEST_F(DiagFixture, schema_builtin_registry)
{
    (void)utest_fixture;
    brd_schema_register_builtins();
    const char *key = brd_schema_builtin_for_basename("package.json");
    ASSERT_TRUE(key != NULL);
    ASSERT_TRUE(brd_schema_get(key) != NULL);
    ASSERT_TRUE(brd_schema_get("builtin:tsconfig.json") != NULL);
    ASSERT_TRUE(brd_schema_get("builtin:jsconfig.json") != NULL);
    ASSERT_TRUE(brd_schema_builtin_for_basename("nope.json") == NULL);
    /* the DOM must parse for every builtin, not just return the entry */
    ASSERT_TRUE(brd_schema_root(brd_schema_get(key)) >= 0);
    ASSERT_TRUE(brd_schema_root(brd_schema_get(
        "builtin:tsconfig.json")) >= 0);
    ASSERT_TRUE(brd_schema_root(brd_schema_get(
        "builtin:jsconfig.json")) >= 0);
    const BrdSchema *sch = brd_schema_get(key);
    ASSERT_TRUE(brd_schema_type_ok(sch, brd_schema_root(sch), BRD_SCH_OBJ));
    ASSERT_FALSE(brd_schema_type_ok(sch, brd_schema_root(sch),
                                    BRD_SCH_ARR));
}

UTEST_F(DiagFixture, schema_checks)
{
    ASSERT_TRUE(brd_schema_register("test:s", k_test_schema,
                                    strlen(k_test_schema)));

    ASSERT_TRUE(open_text_schema(utest_fixture,
        "{\"name\":\"a\",\"req\":\"x\",\"count\":5,\"tags\":[\"t\"]}\n",
        BRD_DIAG_JSON_STRICT, "test:s"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    struct {
        const char *json;
        uint16_t code;
    } cases[] = {
        { "{\"name\":5,\"req\":\"x\"}", BRD_DIAG_JSON_SCHEMA_TYPE },
        { "{\"name\":\"c\",\"req\":\"x\"}", BRD_DIAG_JSON_SCHEMA_ENUM },
        { "{\"name\":\"a\"}", BRD_DIAG_JSON_SCHEMA_REQUIRED },
        { "{\"name\":\"a\",\"req\":\"x\",\"extra\":1}",
          BRD_DIAG_JSON_SCHEMA_UNKNOWN_PROP },
        { "{\"name\":\"a\",\"req\":\"x\",\"count\":0}",
          BRD_DIAG_JSON_SCHEMA_RANGE },
        { "{\"name\":\"a\",\"req\":\"x\",\"count\":11}",
          BRD_DIAG_JSON_SCHEMA_RANGE },
        { "{\"name\":\"a\",\"req\":\"x\",\"tags\":[1]}",
          BRD_DIAG_JSON_SCHEMA_TYPE },
        { "{\"name\":\"a\",\"req\":\"x\",\"tags\":[\"a\",\"b\",\"c\"]}",
          BRD_DIAG_JSON_SCHEMA_RANGE },
        { "{\"name\":\"a\",\"req\":\"x\",\"nested\":{\"y\":1}}",
          BRD_DIAG_JSON_SCHEMA_UNKNOWN_PROP },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char buf[256];
        snprintf(buf, sizeof(buf), "%s\n", cases[i].json);
        ASSERT_TRUE(open_text_schema(utest_fixture, buf, BRD_DIAG_JSON_STRICT,
                                     "test:s"));
        ASSERT_TRUE(scan_all(utest_fixture->doc));
        ASSERT_TRUE_MSG(brd_diag_count(utest_fixture->doc) > 0,
                        cases[i].json);
        ASSERT_TRUE_MSG(count_code(utest_fixture->doc,
                                   cases[i].code) > 0, cases[i].json);
    }

    /* nested: unknown key + missing required, both on row 0 */
    ASSERT_TRUE(open_text_schema(utest_fixture,
        "{\"name\":\"a\",\"req\":\"x\",\"nested\":{\"y\":1}}\n",
        BRD_DIAG_JSON_STRICT, "test:s"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_JSON_SCHEMA_REQUIRED));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_JSON_SCHEMA_UNKNOWN_PROP));
}

UTEST_F(DiagFixture, schema_oneof_and_ref)
{
    const char *one =
        "{\"oneOf\":[{\"type\":\"string\"},{\"type\":\"object\","
        "\"properties\":{\"x\":{\"type\":\"number\"}},"
        "\"additionalProperties\":false}]}";
    ASSERT_TRUE(brd_schema_register("test:one", one, strlen(one)));
    ASSERT_TRUE(open_text_schema(utest_fixture, "\"str\"\n",
                                 BRD_DIAG_JSON_STRICT, "test:one"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
    ASSERT_TRUE(open_text_schema(utest_fixture, "5\n", BRD_DIAG_JSON_STRICT,
                                 "test:one"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_JSON_SCHEMA_COMBINED));
    ASSERT_TRUE(open_text_schema(utest_fixture, "{\"x\":\"y\"}\n",
                                 BRD_DIAG_JSON_STRICT, "test:one"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_JSON_SCHEMA_TYPE));
    ASSERT_TRUE(open_text_schema(utest_fixture, "{\"x\":1}\n",
                                 BRD_DIAG_JSON_STRICT, "test:one"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    const char *ref =
        "{\"allOf\":[{\"$ref\":\"#/definitions/base\"},"
        "{\"properties\":{\"extra\":{\"type\":\"number\"}}}],"
        "\"definitions\":{\"base\":{\"type\":\"object\","
        "\"properties\":{\"name\":{\"type\":\"string\"}},"
        "\"required\":[\"name\"]}}}";
    ASSERT_TRUE(brd_schema_register("test:ref", ref, strlen(ref)));
    ASSERT_TRUE(open_text_schema(utest_fixture, "{\"name\":5}\n",
                                 BRD_DIAG_JSON_STRICT, "test:ref"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_JSON_SCHEMA_TYPE));
    ASSERT_TRUE(open_text_schema(utest_fixture, "{\"extra\":\"x\"}\n",
                                 BRD_DIAG_JSON_STRICT, "test:ref"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_JSON_SCHEMA_TYPE));
    ASSERT_TRUE(open_text_schema(utest_fixture, "{\"name\":\"a\"}\n",
                                 BRD_DIAG_JSON_STRICT, "test:ref"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

/* Property bits must be injective across allOf members: the ordinal is
 * global to the effective union, not local to the declaring member. */
UTEST_F(DiagFixture, schema_allof_required_bits)
{
    const char *sch =
        "{\"allOf\":["
        "{\"type\":\"object\",\"properties\":{\"a\":{}},"
        "\"required\":[\"a\"]},"
        "{\"type\":\"object\",\"properties\":{\"b\":{}},"
        "\"required\":[\"b\"]}]}";
    ASSERT_TRUE(brd_schema_register("test:allof", sch, strlen(sch)));

    ASSERT_TRUE(open_text_schema(utest_fixture, "{\"a\":1}\n",
                                 BRD_DIAG_JSON_STRICT, "test:allof"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_JSON_SCHEMA_REQUIRED));

    ASSERT_TRUE(open_text_schema(utest_fixture, "{\"b\":1}\n",
                                 BRD_DIAG_JSON_STRICT, "test:allof"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_JSON_SCHEMA_REQUIRED));

    ASSERT_TRUE(open_text_schema(utest_fixture, "{\"a\":1,\"b\":2}\n",
                                 BRD_DIAG_JSON_STRICT, "test:allof"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

/* A capture longer than 64 bytes is a prefix: content checks must be
 * skipped instead of reporting on the truncated text. */
UTEST_F(DiagFixture, schema_overlong_capture)
{
    char val[71], key[71], sch[512], doc[512];
    memset(val, 'e', 70);
    val[70] = 0;
    memset(key, 'k', 70);
    key[70] = 0;

    snprintf(sch, sizeof sch,
             "{\"type\":\"object\",\"properties\":{\"val\":{\"enum\":[\"%s\"]}},"
             "\"additionalProperties\":false}", val);
    ASSERT_TRUE(brd_schema_register("test:long-enum", sch, strlen(sch)));
    snprintf(doc, sizeof doc, "{\"val\":\"%s\"}\n", val);
    ASSERT_TRUE(open_text_schema(utest_fixture, doc, BRD_DIAG_JSON_STRICT,
                                 "test:long-enum"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    snprintf(sch, sizeof sch,
             "{\"type\":\"object\",\"properties\":{\"len\":{\"type\":\"string\","
             "\"minLength\":80}},\"additionalProperties\":false}");
    ASSERT_TRUE(brd_schema_register("test:long-len", sch, strlen(sch)));
    snprintf(doc, sizeof doc, "{\"len\":\"%s\"}\n", val);
    ASSERT_TRUE(open_text_schema(utest_fixture, doc, BRD_DIAG_JSON_STRICT,
                                 "test:long-len"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    snprintf(sch, sizeof sch,
             "{\"type\":\"object\",\"properties\":{\"%s\":{\"type\":\"string\"}},"
             "\"required\":[\"%s\"],\"additionalProperties\":false}", key, key);
    ASSERT_TRUE(brd_schema_register("test:long-key", sch, strlen(sch)));
    snprintf(doc, sizeof doc, "{\"%s\":\"x\"}\n", key);
    ASSERT_TRUE(open_text_schema(utest_fixture, doc, BRD_DIAG_JSON_STRICT,
                                 "test:long-key"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    /* an overlong key suppresses only the names it could hide */
    snprintf(sch, sizeof sch,
             "{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}},"
             "\"required\":[\"name\"],\"additionalProperties\":false}");
    ASSERT_TRUE(brd_schema_register("test:short-req", sch, strlen(sch)));
    snprintf(doc, sizeof doc, "{\"%s\":1}\n", key);
    ASSERT_TRUE(open_text_schema(utest_fixture, doc, BRD_DIAG_JSON_STRICT,
                                 "test:short-req"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_JSON_SCHEMA_REQUIRED));
    ASSERT_EQ(0, count_code(utest_fixture->doc,
                            BRD_DIAG_JSON_SCHEMA_UNKNOWN_PROP));
}

/* An intra-row checkpoint inside an overlong capture must restore the
 * "prefix, not the value" flag. */
UTEST_F(DiagFixture, schema_overlong_checkpoint)
{
    const char *sch =
        "{\"type\":\"object\",\"properties\":{\"val\":{\"type\":\"string\","
        "\"minLength\":65}},\"required\":[\"val\"]}";
    ASSERT_TRUE(brd_schema_register("test:ckpt", sch, strlen(sch)));

    enum { VAL = 70000 };
    char *text = (char *)malloc(VAL + 16);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    memcpy(text + off, "{\"val\":\"", 8);
    off += 8;
    memset(text + off, 'a', VAL);
    off += VAL;
    text[off++] = '"';
    text[off++] = '}';
    text[off++] = '\n';
    text[off] = 0;
    ASSERT_TRUE(open_text_schema(utest_fixture, text, BRD_DIAG_JSON_STRICT,
                                 "test:ckpt"));
    free(text);
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));
    ASSERT_EQ(0u, brd_diag_count(doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 66000, (const uint8_t *)"b", 1,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(brd_diag_pending(doc));
    brd_diag_scan_step(doc, 1);
    ASSERT_TRUE(doc->diag->scan_off > 1);
    ASSERT_TRUE(scan_all(doc));
    ASSERT_EQ(0u, brd_diag_count(doc));
}

UTEST_F(DiagFixture, schema_incremental_matches_fresh)
{
    ASSERT_TRUE(brd_schema_register("test:s", k_test_schema,
                                    strlen(k_test_schema)));
    const char *text =
        "{\n\"name\":\"a\",\n\"req\":\"x\",\n\"count\":5\n}\n";
    ASSERT_TRUE(open_text_schema(utest_fixture, text, BRD_DIAG_JSON_STRICT,
                                 "test:s"));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 3, 9,
                                     (const uint8_t *)"1", 1, &ei, &nr,
                                     &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);

    /* the edited document violates the range; compare against a fresh
     * scan of the same bytes */
    BrdSaveOpts opts = { BRD_ENC_UTF8, BRD_EOL_NONE, false };
    BrdSaveStats stats = { .unrepr_row0 = -1 };
    size_t bytes_len = 0;
    uint8_t *bytes = brd_doc_serialize(utest_fixture->doc, &opts, &bytes_len,
                                       &stats);
    ASSERT_TRUE(bytes != NULL);
    FloPool *pool2 = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool2 != NULL);
    BrdFile *f2 = brd_file_from_mem(bytes, bytes_len);
    ASSERT_TRUE(f2 != NULL);
    BrdDoc *fresh = brd_doc_from_file(f2, pool2);
    ASSERT_TRUE(fresh != NULL);
    ASSERT_TRUE(brd_diag_attach_json_schema(fresh, BRD_DIAG_JSON_STRICT,
                                            "test:s", 0));
    ASSERT_TRUE(scan_all(fresh));
    ASSERT_TRUE(spans_equal(utest_fixture->doc, fresh));
    brd_doc_close(fresh);
    brd_file_close(f2);
    size_t live = 0, bytes_live = 0;
    flo_live_state(pool2, &live, &bytes_live);
    ASSERT_EQ(0u, live);
    ASSERT_EQ(0u, bytes_live);
    flo_pool_destroy(pool2);

    (void)n1;
    (void)n2;
    free(s1);
    free(s2);
}

UTEST_F(DiagFixture, schema_structural_errors_unaffected)
{
    ASSERT_TRUE(brd_schema_register("test:s", k_test_schema,
                                    strlen(k_test_schema)));
    ASSERT_TRUE(open_text_schema(utest_fixture, "{\"name\":\"a\",}\n",
                                 BRD_DIAG_JSON_STRICT, "test:s"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_JSON_TRAILING_COMMA));
    ASSERT_EQ(0, count_code(utest_fixture->doc,
                            BRD_DIAG_JSON_SCHEMA_UNKNOWN_PROP));
}

UTEST_F(DiagFixture, typing_leaves_no_stale_spans)
{
    /* Reproduces typing `,` <Enter> `"bad": 0` into a tsconfig-like doc:
     * while the key string is open, every row end legitimately reports
     * INVALID_STRING; closing the quote must drop those spans — they
     * depend on how the row ended, not just on the bytes before the
     * edit. */
    const char *text = "{\n  \"k\": \"v\"\n}\n";
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_DIAG_JSON_STRICT));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
    BrdDoc *doc = utest_fixture->doc;

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 1, 10, (const uint8_t *)",", 1,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(doc));
    ASSERT_TRUE(brd_doc_enter(doc, 1, 11, &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(doc));

    const uint8_t *keys[] = { (const uint8_t *)"\"", (const uint8_t *)"b",
                              (const uint8_t *)"a", (const uint8_t *)"d",
                              (const uint8_t *)"\"", (const uint8_t *)":",
                              (const uint8_t *)"0" };
    uint32_t cols[] = { 0, 1, 2, 3, 4, 5, 6 };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        ASSERT_TRUE(brd_doc_insert_bytes(doc, 2, cols[i], keys[i], 1,
                                         &ei, &nr, &nc));
        ASSERT_TRUE(scan_all(doc));
    }

    /* the key string is closed: nothing may remain unterminated */
    ASSERT_EQ(0, count_code(doc, BRD_DIAG_JSON_INVALID_STRING));
    ASSERT_TRUE(scan_all(doc));

    BrdSaveOpts opts = { BRD_ENC_UTF8, BRD_EOL_NONE, false };
    BrdSaveStats stats = { .unrepr_row0 = -1 };
    size_t bytes_len = 0;
    uint8_t *bytes = brd_doc_serialize(doc, &opts, &bytes_len, &stats);
    ASSERT_TRUE(bytes != NULL);
    FloPool *pool2 = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool2 != NULL);
    BrdFile *f2 = brd_file_from_mem(bytes, bytes_len);
    ASSERT_TRUE(f2 != NULL);
    BrdDoc *fresh = brd_doc_from_file(f2, pool2);
    ASSERT_TRUE(fresh != NULL);
    ASSERT_TRUE(brd_diag_attach_limit(fresh, BRD_DIAG_JSON,
                                      BRD_DIAG_JSON_STRICT, 0));
    ASSERT_TRUE(scan_all(fresh));
    ASSERT_TRUE(spans_equal(doc, fresh));
    brd_doc_close(fresh);
    brd_file_close(f2);
    size_t live = 0, bytes_live = 0;
    flo_live_state(pool2, &live, &bytes_live);
    ASSERT_EQ(0u, live);
    ASSERT_EQ(0u, bytes_live);
    flo_pool_destroy(pool2);
}

UTEST_F(DiagFixture, schema_tsconfig_smoke)
{
    (void)utest_fixture;
    brd_schema_register_builtins();
    /* compilerOptions.strict is anyOf [boolean, null]: a string matches
     * no branch -> COMBINED. Unknown options and unknown root keys are
     * not constrained by the schema (no false positives). */
    ASSERT_TRUE(open_text_schema(utest_fixture,
        "{\"compilerOptions\":{\"strict\":true}}\n",
        BRD_DIAG_JSONC, "builtin:tsconfig.json"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    ASSERT_TRUE(open_text_schema(utest_fixture,
        "{\"compilerOptions\":{\"strict\":\"abc\"}}\n",
        BRD_DIAG_JSONC, "builtin:tsconfig.json"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_TRUE(count_code(utest_fixture->doc,
                           BRD_DIAG_JSON_SCHEMA_COMBINED) > 0);

    ASSERT_TRUE(open_text_schema(utest_fixture,
        "{\"unknownRoot\":true,\"compilerOptions\":{\"unknownOption\":1}}\n",
        BRD_DIAG_JSONC, "builtin:tsconfig.json"));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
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
        { "invalid_content.html", BRD_DIAG_HTML, 3,
          BRD_DIAG_MARKUP_UNEXPECTED_TAG },
        { "invalid_css.css", BRD_DIAG_CSS, 3,
          BRD_DIAG_CSS_STRAY_CLOSE },
        { "invalid_csv.csv", BRD_DIAG_CSV, 2,
          BRD_DIAG_CSV_COLUMN_MISMATCH },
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
        { "valid.bat", BRD_DIAG_BAT, 0, 0 },
        { "invalid_tokens.bat", BRD_DIAG_BAT, 7,
          BRD_DIAG_BAT_UNCLOSED_BLOCK },
        { "valid.reg", BRD_DIAG_REG, 0, 0 },
        { "invalid_tokens.reg", BRD_DIAG_REG, 6,
          BRD_DIAG_REG_UNCLOSED_STRING },
        { "invalid_tokens.ini", BRD_DIAG_INI, 4,
          BRD_DIAG_INI_UNCLOSED_SECTION },
        { "invalid_tokens.service", BRD_DIAG_INI, 3,
          BRD_DIAG_INI_UNCLOSED_SECTION },
        { "diag_configs/nginx/nginx.conf", BRD_DIAG_NGINX, 3,
          BRD_DIAG_NGINX_MISSING_SEMICOLON },
        { "diag_configs/apache/httpd.conf", BRD_DIAG_APACHE, 2,
          BRD_DIAG_APACHE_STRAY_CLOSE },
        { "diag_configs/ssh/sshd_config", BRD_DIAG_SSH, 3,
          BRD_DIAG_SSH_EMPTY_BLOCK },
        { "invalid_tokens.cmake", BRD_DIAG_CMAKE, 2,
          BRD_DIAG_CMAKE_UNCLOSED_PAREN },
        { "diag_build/Dockerfile", BRD_DIAG_DOCKER, 2,
          BRD_DIAG_DOCKER_FROM_NOT_FIRST },
        { "invalid_tokens.mk", BRD_DIAG_MAKE, 2,
          BRD_DIAG_MAKE_UNCLOSED_CONDITIONAL },
        { "invalid_tokens.yaml", BRD_DIAG_YAML, 3,
          BRD_DIAG_YAML_TAB_INDENT },
        { "invalid_tokens.md", BRD_DIAG_MD, 1,
          BRD_DIAG_MD_UNCLOSED_FENCE },
        { "invalid_tokens.tex", BRD_DIAG_LATEX, 3,
          BRD_DIAG_LATEX_UNCLOSED_ENV },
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

    /* JSON schema: the builtin package.json schema against violations */
    brd_schema_register_builtins();
    char *stext = read_asset("schema_violation.json");
    ASSERT_TRUE(stext != NULL);
    ASSERT_TRUE(open_text_schema(utest_fixture, stext, BRD_DIAG_JSON_STRICT,
                                 "builtin:package.json"));
    free(stext);
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(2, count_code(utest_fixture->doc, BRD_DIAG_JSON_SCHEMA_TYPE));

    /* JSONC: garbage box-drawing characters — three multi-byte glyphs
     * coalesce into ONE expect-key run (byte machine, glyph count) */
    char *btext = read_asset("invalid_tokens2.jsonc");
    ASSERT_TRUE(btext != NULL);
    ASSERT_TRUE(open_text(utest_fixture, btext, BRD_DIAG_JSONC));
    free(btext);
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_JSON_EXPECT_COLON));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_JSON_EXPECT_KEY));
}

UTEST_F(DiagFixture, sv_valid)
{
    const char *text =
        "`define WIDTH 8\n"
        "module top;\n"
        "  logic [`WIDTH-1:0] a;\n"
        "  logic \\begin ;\n"
        "  initial begin\n"
        "    fork\n"
        "      #1 $display(\"a=%0d\", a);\n"
        "    join\n"
        "  end\n"
        "  generate\n"
        "    if (1) begin : g\n"
        "      assign a = '0;\n"
        "    end\n"
        "  endgenerate\n"
        "  case (a)\n"
        "    0: a = 0;\n"
        "    default: a = 1;\n"
        "  endcase\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ((uint32_t)utest_fixture->doc->line_count,
              brd_diag_valid_to(utest_fixture->doc));
}

UTEST_F(DiagFixture, sv_errors)
{
    const char *text =
        "}\n"
        "begin\n"
        "endcase\n"
        "end\n"
        "module m;\n"
        "  x = (1;\n"
        "endmodule\n"
        "\"unterminated\n"
        "/* open\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(5u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_SV_STRAY_CLOSE));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_MISMATCHED_BLOCK_END));
    ASSERT_EQ(0, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_UNEXPECTED_BLOCK_END));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_UNTERMINATED_STRING));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_UNTERMINATED_COMMENT));
    ASSERT_EQ(0, count_code(utest_fixture->doc, BRD_DIAG_SV_UNCLOSED_BLOCK));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_SV_UNCLOSED_BRACKET));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 0, BRD_DIAG_SV_STRAY_CLOSE));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 2,
                           BRD_DIAG_SV_MISMATCHED_BLOCK_END));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 5,
                           BRD_DIAG_SV_UNCLOSED_BRACKET));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 7,
                           BRD_DIAG_SV_UNTERMINATED_STRING));
}

UTEST_F(DiagFixture, sv_checker_blocks)
{
    const char *text =
        "module m;\n"
        "  checker chk;\n"
        "    assert property (p);\n"
        "  endchecker\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, sv_checker_unclosed)
{
    const char *text =
        "module m;\n"
        "  checker chk;\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(3u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_MISMATCHED_BLOCK_END));
    ASSERT_EQ(2, count_code(utest_fixture->doc, BRD_DIAG_SV_UNCLOSED_BLOCK));
}

UTEST_F(DiagFixture, sv_missing_backtick)
{
    const char *text =
        "module m;\n"
        "  ifdef FOO\n"
        "  wire x;\n"
        "  `ifdef BAR\n"
        "  wire y;\n"
        "  `endif\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_MISSING_BACKTICK));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1,
                           BRD_DIAG_SV_MISSING_BACKTICK));
}

UTEST_F(DiagFixture, sv_trailing_comma)
{
    const char *bad =
        "module m #(\n"
        "  parameter int A = 1,\n"
        ") (\n"
        "  input logic c,\n"
        ");\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, bad, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(2, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_TRAILING_COMMA));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1,
                           BRD_DIAG_SV_TRAILING_COMMA));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 3,
                           BRD_DIAG_SV_TRAILING_COMMA));

    const char *good =
        "module m #(\n"
        "  parameter int A = 1\n"
        ") (\n"
        "  input logic c\n"
        ");\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, good, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, sv_parameter_missing_comma)
{
    const char *text =
        "module m #(\n"
        "  parameter int A = f(1)\n"
        "  parameter int B = 2\n"
        ") ();\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_MISSING_COMMA));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1,
                           BRD_DIAG_SV_MISSING_COMMA));
}

UTEST_F(DiagFixture, sv_parameter_comma_valid)
{
    const char *text =
        "module m #(\n"
        "  parameter int A = f(1),\n"
        "  parameter logic [W-1:0] B = '0,\n"
        "  parameter type T = logic,\n"
        "  parameter my_type P = 1,\n"
        "  parameter pkg::my_type Q = 2,\n"
        "  parameter time K = 1ns,\n"
        "  parameter int N = 1_000,\n"
        "  parameter int E = 1e3\n"
        ") ();\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, sv_parameter_missing_comma_budget_matches)
{
    const char *text =
        "module m #(\n"
        "  parameter w_x = $clog2 ( 800 ),\n"
        "  parameter w_y = $clog2 ( 480 )\n"
        "  parameter w_sound = 16\n"
        ") ();\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_MISSING_COMMA));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL);

    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 4096));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_MISSING_COMMA));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
}

UTEST_F(DiagFixture, sv_port_list_missing_comma)
{
    const char *text =
        "module inmp441_mic_i2s_receiver_alt_alt\n"
        "# (\n"
        "    parameter clk_mhz = 50\n"
        ")\n"
        "(\n"
        "    input               clk,\n"
        "    input               rst,\n"
        "    output logic        ws,\n"
        "    output              sck\n"
        "    input               sd,\n"
        "    output logic [23:0] left,\n"
        "    output logic [23:0] right\n"
        ");\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_SV_MISSING_COMMA));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 8,
                           BRD_DIAG_SV_MISSING_COMMA));
    const BrdDiagSpan *s = first_span(utest_fixture->doc);
    ASSERT_TRUE(s != NULL);
    ASSERT_EQ(8u, s->row);
    ASSERT_EQ(BRD_DIAG_SEV_ERROR, s->severity);
    ASSERT_EQ(3u, s->end - s->start);
}

UTEST_F(DiagFixture, sv_port_list_valid)
{
    const char *text =
        "module m import pkg::*; #(\n"
        "  parameter int A = 1\n"
        ") (\n"
        "  (* keep *) input logic a,\n"
        "  input logic [3:0] b = 4'd0,\n"
        "  output logic c\n"
        ");\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, sv_port_list_missing_comma_variants)
{
    const char *inline_bad =
        "module m (input logic a output logic b);\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, inline_bad,
                               BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 0,
                           BRD_DIAG_SV_MISSING_COMMA));

    const char *attr_bad =
        "module m (\n"
        "  (* keep *) input logic a\n"
        "  output logic b\n"
        ");\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, attr_bad,
                               BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1,
                           BRD_DIAG_SV_MISSING_COMMA));

    const char *non_ansi =
        "module m (a, b);\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, non_ansi,
                               BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    const char *non_ansi_bad =
        "module m (a b);\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, non_ansi_bad,
                               BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, sv_single_slash_comment)
{
    const char *text =
        "/ comment\n"
        "module m;\n"
        "  assign x = a / b;\n"
        "  assign y = a\n"
        "    / b;\n"
        "  assign z = a /= b;\n"
        "  assign q = / b;\n"
        "  initial begin\n"
        "  / comment\n"
        "  end\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(3u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(3, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_POSSIBLE_COMMENT));
    ASSERT_EQ(3, count_sev(utest_fixture->doc, BRD_DIAG_SEV_WARN));
    ASSERT_EQ(0, count_sev(utest_fixture->doc, BRD_DIAG_SEV_ERROR));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 0,
                           BRD_DIAG_SV_POSSIBLE_COMMENT));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 6,
                           BRD_DIAG_SV_POSSIBLE_COMMENT));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 8,
                           BRD_DIAG_SV_POSSIBLE_COMMENT));
    uint32_t errors = 99, warnings = 99;
    brd_diag_counts(utest_fixture->doc, &errors, &warnings);
    ASSERT_EQ(0u, errors);
    ASSERT_EQ(3u, warnings);
}

UTEST_F(DiagFixture, sv_new_diags_budget_matches)
{
    const char *text =
        "module m (\n"
        "  input logic a\n"
        "  output logic b\n"
        ");\n"
        "endmodule\n"
        "/ note\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL);

    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 4096));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
}

UTEST_F(DiagFixture, diag_warn_severity)
{
    ASSERT_TRUE(open_text_lang(utest_fixture, "a,b,c\nx,y\n",
                               BRD_DIAG_CSV, BRD_DIAG_CSV_COMMA));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_CSV_COLUMN_MISMATCH));
    ASSERT_EQ(1, count_sev(utest_fixture->doc, BRD_DIAG_SEV_WARN));
    uint32_t errors = 99, warnings = 99;
    brd_diag_counts(utest_fixture->doc, &errors, &warnings);
    ASSERT_EQ(0u, errors);
    ASSERT_EQ(1u, warnings);

    ASSERT_TRUE(open_text_lang(utest_fixture,
                               "<table><td>x</td></table>\n",
                               BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MARKUP_UNEXPECTED_TAG));
    ASSERT_EQ(1, count_sev(utest_fixture->doc, BRD_DIAG_SEV_WARN));

    ASSERT_TRUE(open_text_lang(utest_fixture, "```\ncode\n",
                               BRD_DIAG_MD, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MD_UNCLOSED_FENCE));
    ASSERT_EQ(1, count_sev(utest_fixture->doc, BRD_DIAG_SEV_WARN));

    ASSERT_TRUE(open_text_lang(utest_fixture, "foo\n",
                               BRD_DIAG_INI, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_INI_INVALID_LINE));
    ASSERT_EQ(1, count_sev(utest_fixture->doc, BRD_DIAG_SEV_WARN));

    const char *sv = "module m;\n  ifdef FOO\n  wire x;\nendmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, sv,
                               BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_MISSING_BACKTICK));
    ASSERT_EQ(1, count_sev(utest_fixture->doc, BRD_DIAG_SEV_WARN));

    ASSERT_TRUE(open_text_lang(utest_fixture, "<div><legend>x\n",
                               BRD_DIAG_HTML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    errors = 0; warnings = 0;
    brd_diag_counts(utest_fixture->doc, &errors, &warnings);
    ASSERT_TRUE(errors > 0);
    ASSERT_TRUE(warnings > 0);
    ASSERT_EQ(brd_diag_count(utest_fixture->doc), errors + warnings);
}

UTEST_F(DiagFixture, sv_bracket_resync)
{
    const char *text =
        "module m;\n"
        "  assign x = f(y[0 );\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_UNCLOSED_BRACKET));
    ASSERT_EQ(0, count_code(utest_fixture->doc, BRD_DIAG_SV_STRAY_CLOSE));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1,
                           BRD_DIAG_SV_UNCLOSED_BRACKET));
}

UTEST_F(DiagFixture, sv_block_end_resync)
{
    const char *text =
        "module m;\n"
        "  always @(*) begin\n"
        "    if ((a == 1) && (b > 2)\n"
        "      q <= d;\n"
        "  end\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_UNCLOSED_BRACKET));
    ASSERT_EQ(0, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_UNEXPECTED_BLOCK_END));
    ASSERT_EQ(0, count_code(utest_fixture->doc, BRD_DIAG_SV_UNCLOSED_BLOCK));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 2,
                           BRD_DIAG_SV_UNCLOSED_BRACKET));
}

UTEST_F(DiagFixture, sv_valid_lists_and_directives)
{
    const char *text =
        "module m #(\n"
        "  parameter int A = 1,\n"
        "  parameter int B = 2\n"
        ") (\n"
        "  input logic c,\n"
        "  input logic d\n"
        ");\n"
        "  always @(*) begin\n"
        "    if ((a == 1) && (b > 2))\n"
        "      q <= d;\n"
        "  end\n"
        "  ifdef = 1;\n"
        "  `ifdef FOO\n"
        "  `endif\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, sv_budget_deterministic)
{
    const char *text =
        "module m;\n"
        "  initial begin\n"
        "    fork\n"
        "      $display(\"x\");\n"
        "  end\n"
        "  x = (1;\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL);

    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 4096));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
}

UTEST_F(DiagFixture, sv_trailing_comma_budget_matches)
{
    const char *text =
        "module m #(\n"
        "  parameter int A = 1,\n"
        ") (\n"
        "  input logic c,\n"
        ");\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL);

    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 4096));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
}

UTEST_F(DiagFixture, sv_missing_semicolon_decl)
{
    const char *text =
        "module m;\n"
        "  wire [3:0] sound\n"
        "  assign x = sound;\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_MISSING_SEMICOLON));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1,
                           BRD_DIAG_SV_MISSING_SEMICOLON));
}

UTEST_F(DiagFixture, sv_missing_semicolon_assign)
{
    const char *text =
        "module m;\n"
        "  assign q = d\n"
        "  assign r = q;\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1,
                           BRD_DIAG_SV_MISSING_SEMICOLON));
}

UTEST_F(DiagFixture, sv_missing_semicolon_localparam)
{
    const char *text =
        "module m;\n"
        "  localparam A = 1,\n"
        "             B = 2\n"
        "  wire x;\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_MISSING_SEMICOLON));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 2,
                           BRD_DIAG_SV_MISSING_SEMICOLON));
}

UTEST_F(DiagFixture, sv_missing_semicolon_before_localparam)
{
    const char *text =
        "module m;\n"
        "  localparam A = 1\n"
        "  localparam B = 2;\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_MISSING_SEMICOLON));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1,
                           BRD_DIAG_SV_MISSING_SEMICOLON));
}

UTEST_F(DiagFixture, sv_missing_semicolon_before_endmodule)
{
    const char *text =
        "module m;\n"
        "  wire x\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1,
                           BRD_DIAG_SV_MISSING_SEMICOLON));
}

UTEST_F(DiagFixture, sv_localparam_missing_separator)
{
    const char *text =
        "module m;\n"
        "  localparam A = 1\n"
        "             B = 2,\n"
        "             C = 3;\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SV_MISSING_SEPARATOR));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 2,
                           BRD_DIAG_SV_MISSING_SEPARATOR));
}

UTEST_F(DiagFixture, sv_statement_valid)
{
    const char *text =
        "module m;\n"
        "  localparam int A = 1, B = 2;\n"
        "  localparam logic [3:0] C = '0;\n"
        "  wire [3:0] x, y;\n"
        "  assign x = y + 1;\n"
        "  assign #(1) x = y;\n"
        "  assign q = f(x);\n"
        "  typedef enum logic [1:0] { IDLE, RUN } state_t;\n"
        "  wire [3:0] a = '{default: 0};\n"
        "  `ifdef FOO\n"
        "  assign z = x;\n"
        "  `endif\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, sv_missing_semicolon_budget_matches)
{
    const char *text =
        "module m;\n"
        "  assign q = d\n"
        "  assign r = q;\n"
        "endmodule\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL);

    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_SYSTEMVERILOG, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 4096));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
}

UTEST_F(DiagFixture, tcl_valid)
{
    const char *text =
        "#!/usr/bin/env tclsh\n"
        "namespace eval demo {\n"
        "    variable count 0\n"
        "}\n"
        "proc bump {name {step 1}} {\n"
        "    upvar 1 $name value\n"
        "    incr value $step\n"
        "    return $value\n"
        "}\n"
        "set all_signals [list]\n"
        "lappend all_signals tb.bus\\[7:0\\]\n"
        "foreach sig $all_signals {\n"
        "    puts \"signal: $sig\"\n"
        "}\n"
        "if {[llength $all_signals] > 2} {\n"
        "    puts many\n"
        "} else {\n"
        "    puts \"x [string length tb.clk]\"\n"
        "}\n"
        "switch -- $sig {\n"
        "    0 { puts zero }\n"
        "    default { puts many }\n"
        "}\n"
        "# comment with { and [\n"
        "set pattern {^tb\\.[a-z0-9_]+$}\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_TCL, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, tcl_errors)
{
    const char *text =
        "set a {one {two} three}\n"
        "set d \"open [\n"
        "list {x\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_TCL, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(3u, brd_diag_count(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_TCL_UNCLOSED_BRACE));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_TCL_UNCLOSED_BRACKET));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_TCL_UNTERMINATED_STRING));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1,
                           BRD_DIAG_TCL_UNTERMINATED_STRING));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1,
                           BRD_DIAG_TCL_UNCLOSED_BRACKET));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 2,
                           BRD_DIAG_TCL_UNCLOSED_BRACE));
}

UTEST_F(DiagFixture, tcl_escapes_and_comments)
{
    const char *text =
        "# { [ \" ignored in a comment\n"
        "set x tb.bus\\[7:0\\]\n"
        "set y \"a [list b] c\"\n"
        "set z {a \\} b}\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_TCL, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, tcl_budget_deterministic)
{
    const char *text =
        "set a {x}\n"
        "set b [list one two]\n"
        "puts \"a [string length $a]\"\n"
        "set c {\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_TCL, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL);

    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_TCL, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 4096));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
}

UTEST_F(DiagFixture, bat_valid)
{
    const char *text =
        "@echo off\n"
        "if exist \"file.txt\" (\n"
        "  echo found\n"
        ") else (\n"
        "  echo missing\n"
        ")\n"
        "for %%i in (a b) do echo %%i\n"
        "for /l %%i in (1 1 3) do (\n"
        "  echo %%i\n"
        ")\n"
        "if 1==1 (echo one) & echo two\n"
        "if 1==1 (echo (nested)) else (echo other)\n"
        ":done\n"
        "goto done\n"
        "goto :eof\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_BAT, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, bat_blocks)
{
    const char *text =
        ")\n"
        "if exist x (\n"
        "  echo open\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_BAT, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_BAT_STRAY_CLOSE));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_BAT_UNCLOSED_BLOCK));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 0, BRD_DIAG_BAT_STRAY_CLOSE));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1,
                           BRD_DIAG_BAT_UNCLOSED_BLOCK));
}

UTEST_F(DiagFixture, bat_else_and_for)
{
    const char *text =
        "else echo bad\n"
        "if 1==1 (echo a)\n"
        "else echo bad\n"
        "for %%i in (a b) do echo ok\n"
        "for %i in (a) do echo %i\n"
        "for %%i in (a b)\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_BAT, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2, count_code(utest_fixture->doc,
                            BRD_DIAG_BAT_ELSE_WITHOUT_IF));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_BAT_FOR_SINGLE_PERCENT));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_BAT_FOR_WITHOUT_DO));
}

UTEST_F(DiagFixture, bat_caret_continuation_joins_block_syntax)
{
    /* cmd escapes the line break, so "^" + ") else (" closes the if
     * block and opens the else branch; the whole thing used to be
     * skipped and then mis-parsed row by row */
    const char *text =
        "if 1==1 (\n"
        "  echo a ^\n"
        ") else (\n"
        "  echo b\n"
        ")\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_BAT, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, bat_caret_continuation_reports_unclosed_block)
{
    const char *text =
        "for %%a in (x) do (\n"
        "  echo a ^\n"
        "  echo b\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_BAT, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_BAT_UNCLOSED_BLOCK));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 0,
                           BRD_DIAG_BAT_UNCLOSED_BLOCK));
}

UTEST_F(DiagFixture, bat_caret_continuation_in_for_header)
{
    /* a FOR header split by a caret is now parsed as one line; spans of
     * a joined line land on its last physical row */
    const char *text =
        "for %i ^\n"
        "in (a b) do echo ok\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_BAT, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_BAT_FOR_SINGLE_PERCENT));
    ASSERT_EQ(1, count_row(utest_fixture->doc, 1,
                           BRD_DIAG_BAT_FOR_SINGLE_PERCENT));
}

UTEST_F(DiagFixture, bat_caret_continuation_pending_at_eof)
{
    const char *text =
        "echo a ^\n"
        "echo b ^\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_BAT, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, bat_if_without_command)
{
    const char *text =
        "if exist x\n"
        "if 1==1\n"
        "if exist y echo ok\n"
        "if 1==1 echo ok\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_BAT, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2, count_code(utest_fixture->doc,
                            BRD_DIAG_BAT_IF_WITHOUT_COMMAND));
}

UTEST_F(DiagFixture, bat_labels)
{
    const char *text =
        "@echo off\n"
        ":one\n"
        "goto two\n"
        "call :three\n"
        "goto :eof\n"
        "goto %dynamic%\n"
        "if 1==1 echo goto ignored\n"
        ":four\n"
        "goto one\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_BAT, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_BAT_GOTO_MISSING_LABEL));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_BAT_CALL_MISSING_LABEL));
}

UTEST_F(DiagFixture, bat_incremental_matches_fresh)
{
    const char *text = ":one\ngoto one\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_BAT, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 0, 4,
                                     (const uint8_t *)"x", 1, &ei, &nr,
                                     &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_BAT_GOTO_MISSING_LABEL));

    ASSERT_TRUE(open_text_lang(utest_fixture, ":onex\ngoto one\n",
                               BRD_DIAG_BAT, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_BAT_GOTO_MISSING_LABEL));
}

UTEST_F(DiagFixture, bat_budget_deterministic)
{
    const char *text =
        "if exist x (\n"
        "  goto missing\n"
        ")\n"
        "for %i in (a) do echo %i\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_BAT, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL);

    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_BAT, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 4096));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
}

UTEST_F(DiagFixture, reg_valid)
{
    const char *text =
        "Windows Registry Editor Version 5.00\n"
        "\n"
        "; comment\n"
        "[HKEY_CURRENT_USER\\Software\\Bred4]\n"
        "\"name\"=\"value\"\n"
        "\"path\"=\"C:\\\\Temp\"\n"
        "\"num\"=dword:00000001\n"
        "\"short\"=dword:1\n"
        "\"bin\"=hex:01,02,03\n"
        "\"exp\"=hex(2):41,00,42,00\n"
        "\"qword\"=hex(b):01,00,00,00,00,00,00,00\n"
        "@=\"default\"\n"
        "\"delete\"=-\n"
        "\"long\"=hex:01,02,\\\n"
        "  03,04\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_REG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, reg_header_and_section)
{
    const char *text =
        "[HKEY_CURRENT_USER\\X]\n"
        "\"a\"=\"b\"\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_REG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_REG_MISSING_HEADER));

    const char *open = "Windows Registry Editor Version 5.00\n"
                       "[HKEY_CURRENT_USER\\X\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, open, BRD_DIAG_REG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_REG_UNCLOSED_SECTION));
}

UTEST_F(DiagFixture, reg_values)
{
    const char *text =
        "Windows Registry Editor Version 5.00\n"
        "[HKEY_CURRENT_USER\\X]\n"
        "\"unclosed\"=\"abc\n"
        "\"noseparator\"\n"
        "\"badtype\"=foo\n"
        "\"baddword\"=dword:xyz\n"
        "\"longdword\"=dword:123456789\n"
        "\"badhex\"=hex:0g\n"
        "\"badhex2\"=hex:1\n"
        "\"badtype2\"=hex(99):01\n"
        "\"valuelinewithout\"\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_REG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_REG_UNCLOSED_STRING));
    ASSERT_EQ(2, count_code(utest_fixture->doc,
                            BRD_DIAG_REG_INVALID_LINE));
    ASSERT_EQ(2, count_code(utest_fixture->doc,
                            BRD_DIAG_REG_INVALID_TYPE));
    ASSERT_EQ(2, count_code(utest_fixture->doc,
                            BRD_DIAG_REG_INVALID_DWORD));
    ASSERT_EQ(2, count_code(utest_fixture->doc,
                            BRD_DIAG_REG_INVALID_HEX));
}

UTEST_F(DiagFixture, reg_continuation_eof)
{
    const char *text =
        "Windows Registry Editor Version 5.00\n"
        "[HKEY_CURRENT_USER\\X]\n"
        "\"x\"=hex:01,\\\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_REG, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_REG_CONTINUATION_EOF));
}

UTEST_F(DiagFixture, reg_budget_deterministic)
{
    const char *text =
        "Windows Registry Editor Version 5.00\n"
        "[HKEY_CURRENT_USER\\X]\n"
        "\"a\"=dword:xyz\n"
        "\"b\"=hex:01,\\\n"
        "  02\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_REG, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 1));
    uint32_t n1 = 0;
    BrdDiagSpan *s1 = collect_spans(utest_fixture->doc, &n1);
    ASSERT_TRUE(s1 != NULL);

    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_REG, 0));
    ASSERT_TRUE(scan_all_budget(utest_fixture->doc, 4096));
    uint32_t n2 = 0;
    BrdDiagSpan *s2 = collect_spans(utest_fixture->doc, &n2);
    ASSERT_TRUE(s2 != NULL);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(0, memcmp(s1, s2, (size_t)n1 * sizeof(*s1)));
    free(s1);
    free(s2);
}

UTEST_F(DiagFixture, ini_valid_and_errors)
{
    const char *valid =
        "root = true\n"
        "[core]\n"
        "\trepositoryformatversion = 0\n"
        "[remote \"origin\"]\n"
        "\turl = https://example.com/x\n"
        "\tkey = one \\\n"
        "\t two\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, valid, BRD_DIAG_INI, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    const char *bad =
        "[unclosed\n"
        "key without value\n"
        "key=\"unterminated\n"
        "key = value \\\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, bad, BRD_DIAG_INI, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_INI_UNCLOSED_SECTION));
    ASSERT_EQ(1, count_code(utest_fixture->doc, BRD_DIAG_INI_INVALID_LINE));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_INI_UNTERMINATED_STRING));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_INI_CONTINUATION_EOF));
}

UTEST_F(DiagFixture, nginx_valid_and_errors)
{
    const char *valid =
        "worker_processes 1;\n"
        "events {\n"
        "}\n"
        "http {\n"
        "    server {\n"
        "        listen 80;\n"
        "        server_name example.com;\n"
        "        location / {\n"
        "            root /var/www;\n"
        "        }\n"
        "    }\n"
        "}\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, valid, BRD_DIAG_NGINX, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    const char *bad =
        "server {\n"
        "  listen 80\n"
        "}\n"
        "}\n"
        "http {\n"
        "  server_name \"unterminated;\n"
        "worker_processes 1\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, bad, BRD_DIAG_NGINX, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_NGINX_MISSING_SEMICOLON));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_NGINX_STRAY_CLOSE));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_NGINX_UNTERMINATED_STRING));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_NGINX_UNCLOSED_BLOCK));
}

UTEST_F(DiagFixture, apache_valid_and_errors)
{
    const char *valid =
        "<VirtualHost *:80>\n"
        "    ServerName example.com\n"
        "    <Directory \"/var/www\">\n"
        "        Require all granted\n"
        "    </Directory>\n"
        "</VirtualHost>\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, valid, BRD_DIAG_APACHE, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    const char *bad =
        "</VirtualHost>\n"
        "<VirtualHost *:80>\n"
        "<Directory \"/var/www\">\n"
        "</VirtualHost>\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, bad, BRD_DIAG_APACHE, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_APACHE_STRAY_CLOSE));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_APACHE_MISMATCHED_TAG));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_APACHE_UNCLOSED_TAG));
}

/* httpd has no self-closing sections: a trailing slash is the argument. */
UTEST_F(DiagFixture, apache_directory_slash)
{
    const char *text =
        "<Directory />\n"
        "    Require all denied\n"
        "</Directory>\n"
        "<Directory/>\n"
        "    Require all denied\n"
        "</Directory>\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, text, BRD_DIAG_APACHE, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));
}

UTEST_F(DiagFixture, ssh_valid_and_errors)
{
    const char *valid =
        "Host example\n"
        "    HostName example.com\n"
        "    User demo\n"
        "Match host example.com\n"
        "    Port 2222\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, valid, BRD_DIAG_SSH, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    const char *bad =
        "Host\n"
        "Match\n"
        "HostName \"unterminated\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, bad, BRD_DIAG_SSH, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(2, count_code(utest_fixture->doc, BRD_DIAG_SSH_EMPTY_BLOCK));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_SSH_UNTERMINATED_STRING));
}

UTEST(diag, lang_mapping)
{
    EXPECT_EQ(BRD_DIAG_JSON, brd_diag_lang_for(BRD_LANG_JSON));
    EXPECT_EQ(BRD_DIAG_CSV, brd_diag_lang_for(BRD_LANG_SCSV));
    EXPECT_EQ(BRD_DIAG_BAT, brd_diag_lang_for(BRD_LANG_BAT));
    EXPECT_EQ(BRD_DIAG_REG, brd_diag_lang_for(BRD_LANG_REG));
    EXPECT_EQ(BRD_DIAG_INI, brd_diag_lang_for(BRD_LANG_INI));
    EXPECT_EQ(BRD_DIAG_INI, brd_diag_lang_for(BRD_LANG_SAMBA));
    EXPECT_EQ(BRD_DIAG_INI, brd_diag_lang_for(BRD_LANG_SYSTEMD));
    EXPECT_EQ(BRD_DIAG_NGINX, brd_diag_lang_for(BRD_LANG_NGINX));
    EXPECT_EQ(BRD_DIAG_APACHE, brd_diag_lang_for(BRD_LANG_APACHE));
    EXPECT_EQ(BRD_DIAG_SSH, brd_diag_lang_for(BRD_LANG_SSH));
    EXPECT_EQ(BRD_DIAG_CMAKE, brd_diag_lang_for(BRD_LANG_CMAKE));
    EXPECT_EQ(BRD_DIAG_DOCKER, brd_diag_lang_for(BRD_LANG_DOCKER));
    EXPECT_EQ(BRD_DIAG_MAKE, brd_diag_lang_for(BRD_LANG_MAKE));
    EXPECT_EQ(BRD_DIAG_YAML, brd_diag_lang_for(BRD_LANG_YAML));
    EXPECT_EQ(BRD_DIAG_MD, brd_diag_lang_for(BRD_LANG_MD));
    EXPECT_EQ(BRD_DIAG_LATEX, brd_diag_lang_for(BRD_LANG_LATEX));
    EXPECT_EQ(BRD_DIAG_NONE, brd_diag_lang_for(BRD_LANG_CPP));
}

UTEST_F(DiagFixture, cmake_valid_and_errors)
{
    const char *valid =
        "cmake_minimum_required(VERSION 3.20)\n"
        "project(demo LANGUAGES C)\n"
        "set(SRC \"a.c;b.c\")\n"
        "if(WIN32)\n"
        "  add_definitions(-DWIN)\n"
        "else()\n"
        "  add_definitions(-DUNIX)\n"
        "endif()\n"
        "foreach(f IN LISTS SRC)\n"
        "  message(STATUS \"${f}\")\n"
        "endforeach()\n"
        "function(my_func arg)\n"
        "  if(arg)\n"
        "    message(STATUS \"x\")\n"
        "  endif()\n"
        "endfunction()\n"
        "my_func(1)\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, valid, BRD_DIAG_CMAKE, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    const char *blocks =
        "endif()\n"
        "if(1)\n"
        "endforeach()\n"
        "if(1)\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, blocks, BRD_DIAG_CMAKE, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_CMAKE_UNEXPECTED_BLOCK_END));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_CMAKE_MISMATCHED_BLOCK_END));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_CMAKE_UNCLOSED_BLOCK));

    const char *syntax =
        "message(STATUS \"x\"\n"
        ")\n"
        ")\n"
        "set(x \"unterminated\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, syntax, BRD_DIAG_CMAKE, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_CMAKE_STRAY_CLOSE));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_CMAKE_UNTERMINATED_STRING));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_CMAKE_UNCLOSED_PAREN));

    ASSERT_TRUE(open_text_lang(utest_fixture, "set(x [=[abc\n",
                               BRD_DIAG_CMAKE, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_CMAKE_UNCLOSED_BRACKET));
}

UTEST_F(DiagFixture, docker_valid_and_errors)
{
    const char *valid =
        "FROM alpine:3.19 AS build\n"
        "ARG VERSION=1\n"
        "RUN echo \"$VERSION\" \\\n"
        "    && echo done\n"
        "COPY . /src\n"
        "CMD [\"sh\", \"-c\", \"echo ok\"]\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, valid, BRD_DIAG_DOCKER, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    const char *bad =
        "RUN echo hi\n"
        "FROM alpine\n"
        "RUNN echo hi\n"
        "CMD [\"a\",\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, bad, BRD_DIAG_DOCKER, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_DOCKER_FROM_NOT_FIRST));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_DOCKER_UNKNOWN_INSTRUCTION));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_DOCKER_INVALID_JSON));

    ASSERT_TRUE(open_text_lang(utest_fixture,
        "FROM alpine\nRUN <<EOF\necho hi\nEOF\n", BRD_DIAG_DOCKER, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    ASSERT_TRUE(open_text_lang(utest_fixture,
        "FROM alpine\nRUN <<EOF\necho hi\n", BRD_DIAG_DOCKER, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_DOCKER_UNCLOSED_HEREDOC));

    ASSERT_TRUE(open_text_lang(utest_fixture,
        "FROM alpine\nRUN echo hi \\\n", BRD_DIAG_DOCKER, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_DOCKER_CONTINUATION_EOF));

    ASSERT_TRUE(open_text_lang(utest_fixture, "FROM\n", BRD_DIAG_DOCKER, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_DOCKER_MISSING_ARGUMENT));
}

UTEST_F(DiagFixture, make_valid_and_errors)
{
    const char *valid =
        "CC = gcc\n"
        "SRC = $(wildcard *.c)\n"
        "ifeq ($(CC),gcc)\n"
        "CFLAGS += -O2\n"
        "else\n"
        "CFLAGS += -O0\n"
        "endif\n"
        "define greet\n"
        "\t@echo hi\n"
        "endef\n"
        "all:\n"
        "\t$(CC) $(CFLAGS) -o app $(SRC)\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, valid, BRD_DIAG_MAKE, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    const char *bad =
        "else\n"
        "endif\n"
        "define X\n"
        "X = $(CC\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, bad, BRD_DIAG_MAKE, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MAKE_ELSE_WITHOUT_IF));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MAKE_UNEXPECTED_ENDIF));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MAKE_UNCLOSED_DEFINE));
}

/* Continuation rows belong to the logical line: variables opened and
 * closed there must be scanned, comment continuations must not be. */
UTEST_F(DiagFixture, make_continuation_variables)
{
    ASSERT_TRUE(open_text_lang(utest_fixture,
                               "SRC = $(wildcard \\\n\tsrc/*.c)\n",
                               BRD_DIAG_MAKE, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    ASSERT_TRUE(open_text_lang(utest_fixture, "A = 1 # c \\\n$(unclosed\n",
                               BRD_DIAG_MAKE, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    ASSERT_TRUE(open_text_lang(utest_fixture, "X = a \\\n\t$(b\n",
                               BRD_DIAG_MAKE, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MAKE_UNCLOSED_VARIABLE));
}

UTEST_F(DiagFixture, make_unclosed_variable)
{
    ASSERT_TRUE(open_text_lang(utest_fixture, "X = $(CC\n",
                               BRD_DIAG_MAKE, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MAKE_UNCLOSED_VARIABLE));

    ASSERT_TRUE(open_text_lang(utest_fixture,
                               "ifeq ($(CC),gcc)\nCFLAGS = -O2\n",
                               BRD_DIAG_MAKE, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MAKE_UNCLOSED_CONDITIONAL));
}

UTEST_F(DiagFixture, yaml_valid_and_errors)
{
    const char *valid =
        "key: value\n"
        "list:\n"
        "  - one\n"
        "  - two\n"
        "flow: [a, b, {c: d}]\n"
        "quoted: \"a # b\"\n"
        "block: |\n"
        "  plain text\n"
        "next: ok\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, valid, BRD_DIAG_YAML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    ASSERT_TRUE(open_text_lang(utest_fixture, "\tkey: value\n",
                               BRD_DIAG_YAML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_YAML_TAB_INDENT));

    ASSERT_TRUE(open_text_lang(utest_fixture, "key: [a, b\n",
                               BRD_DIAG_YAML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_YAML_UNCLOSED_FLOW));

    ASSERT_TRUE(open_text_lang(utest_fixture, "key: [a}\n",
                               BRD_DIAG_YAML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_YAML_MISMATCHED_FLOW));

    ASSERT_TRUE(open_text_lang(utest_fixture, "key: \"unterminated\n",
                               BRD_DIAG_YAML, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_YAML_UNTERMINATED_STRING));
}

UTEST_F(DiagFixture, md_fence)
{
    const char *valid =
        "# Title\n"
        "```c\n"
        "int x;\n"
        "```\n"
        "text\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, valid, BRD_DIAG_MD, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    ASSERT_TRUE(open_text_lang(utest_fixture, "```c\nint x;\n",
                               BRD_DIAG_MD, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_MD_UNCLOSED_FENCE));
}

UTEST_F(DiagFixture, latex_valid_and_errors)
{
    const char *valid =
        "\\documentclass{article}\n"
        "\\begin{document}\n"
        "\\section{Test}\n"
        "Text with $a^2 + b^2$ and \\[ x = y \\].\n"
        "\\begin{itemize}\n"
        "  \\item One\n"
        "\\end{itemize}\n"
        "\\begin{verbatim}\n"
        "$ not math { not brace \\begin{itemize}\n"
        "\\end{verbatim}\n"
        "\\verb|{ $ %|\n"
        "\\end{document}\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, valid, BRD_DIAG_LATEX, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(0u, brd_diag_count(utest_fixture->doc));

    const char *envs =
        "\\begin{itemize}\n"
        "\\begin{center}\n"
        "\\end{itemize}\n";
    ASSERT_TRUE(open_text_lang(utest_fixture, envs, BRD_DIAG_LATEX, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_LATEX_MISMATCHED_ENV));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_LATEX_UNCLOSED_ENV));

    ASSERT_TRUE(open_text_lang(utest_fixture, "\\section{Unclosed\n$ x\n",
                               BRD_DIAG_LATEX, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_LATEX_UNCLOSED_BRACE));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_LATEX_UNCLOSED_MATH));

    ASSERT_TRUE(open_text_lang(utest_fixture, "}\n\\end{foo}\n",
                               BRD_DIAG_LATEX, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_LATEX_STRAY_BRACE));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_LATEX_UNEXPECTED_ENV_END));

    ASSERT_TRUE(open_text_lang(utest_fixture,
        "\\begin{verbatim}\n$ { \\end{itemize}\n", BRD_DIAG_LATEX, 0));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_EQ(1, count_code(utest_fixture->doc,
                            BRD_DIAG_LATEX_UNCLOSED_ENV));
    ASSERT_EQ(0, count_code(utest_fixture->doc,
                            BRD_DIAG_LATEX_UNCLOSED_BRACE));
}

/* A resume from a checkpoint above 65535 must keep the 32-bit row/offset
 * of the EOF diagnostics. The row split clears the saved tail, so the
 * diagnostic is re-emitted from the restored state (a silent fallback to
 * block 0 would re-parse the marker and hide a 16-bit truncation). */
static void resume_row_case(int *utest_result, struct DiagFixture *fx,
                            BrdDiagLang lang, const char *marker,
                            uint16_t code)
{
    enum { ROWS = 70000, MARKER_ROW = 65600, EDIT_ROW = 69000 };
    size_t marker_len = strlen(marker);
    char *text = (char *)malloc((size_t)ROWS + marker_len + 1);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    for (int r = 0; r < ROWS; r++) {
        if (r == MARKER_ROW) {
            memcpy(text + n, marker, marker_len);
            n += marker_len;
        }
        text[n++] = '\n';
    }
    text[n] = 0;
    bool opened = open_text_lang(fx, text, lang, 0);
    free(text);
    ASSERT_TRUE(opened);
    ASSERT_TRUE(fx->doc->line_count >= ROWS);
    ASSERT_TRUE(scan_all(fx->doc));
    ASSERT_EQ(1, count_code(fx->doc, code));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_enter(fx->doc, EDIT_ROW, 0, &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(fx->doc));

    ASSERT_EQ(68992, fx->doc->diag->debug_resume_block);
    ASSERT_EQ(0, count_row(fx->doc, 64, code));
    ASSERT_GE(count_row(fx->doc, MARKER_ROW, code), 1);
}

/* The offset half: a continuation column above 65535 survives the resume. */
static void resume_off_case(int *utest_result, struct DiagFixture *fx)
{
    enum { ROWS = 70000, MARKER_ROW = 65600, EDIT_ROW = 69000, PAD = 70000 };
    char *text = (char *)malloc((size_t)ROWS + PAD + 8);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    for (int r = 0; r < ROWS; r++) {
        if (r == MARKER_ROW) {
            memcpy(text + n, "a = ", 4);
            n += 4;
            memset(text + n, 'x', PAD);
            n += PAD;
            text[n++] = '\\';
        }
        text[n++] = '\n';
    }
    text[n] = 0;
    bool opened = open_text_lang(fx, text, BRD_DIAG_INI, 0);
    free(text);
    ASSERT_TRUE(opened);
    ASSERT_TRUE(scan_all(fx->doc));

    const BrdDiagSpan *s = NULL;
    uint32_t cnt = 0;
    ASSERT_EQ(1, brd_diag_line_view(fx->doc, MARKER_ROW, &s, &cnt));
    ASSERT_EQ(BRD_DIAG_INI_CONTINUATION_EOF, s[0].code);
    ASSERT_GE(s[0].start, (uint32_t)PAD);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_enter(fx->doc, EDIT_ROW, 0, &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(fx->doc));

    ASSERT_EQ(68992, fx->doc->diag->debug_resume_block);
    ASSERT_EQ(1, brd_diag_line_view(fx->doc, MARKER_ROW, &s, &cnt));
    ASSERT_EQ(BRD_DIAG_INI_CONTINUATION_EOF, s[0].code);
    ASSERT_GE(s[0].start, (uint32_t)PAD);
}

UTEST_F(DiagFixture, resume_keeps_docker_heredoc_row_past_16_bits)
{
    resume_row_case(utest_result, utest_fixture, BRD_DIAG_DOCKER, "RUN <<EOF",
                    BRD_DIAG_DOCKER_UNCLOSED_HEREDOC);
}

UTEST_F(DiagFixture, resume_keeps_ini_continuation_row_past_16_bits)
{
    resume_row_case(utest_result, utest_fixture, BRD_DIAG_INI, "a = b\\",
                    BRD_DIAG_INI_CONTINUATION_EOF);
}

UTEST_F(DiagFixture, resume_keeps_md_fence_row_past_16_bits)
{
    resume_row_case(utest_result, utest_fixture, BRD_DIAG_MD, "```",
                    BRD_DIAG_MD_UNCLOSED_FENCE);
}

UTEST_F(DiagFixture, resume_keeps_ini_continuation_col_past_16_bits)
{
    resume_off_case(utest_result, utest_fixture);
}

/* A checkpoint whose parser state is too large for a blob must be skipped,
 * not latch checkpointing off; the old blob at that index belongs to a
 * different prefix and must be invalidated. */
UTEST_F(DiagFixture, json_deep_state_skips_checkpoint_without_latching)
{
    enum { ROWS = 200, DEEP = 200 };
    char *text = (char *)malloc((size_t)ROWS + DEEP + 2);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    for (int r = 0; r < ROWS; r++) {
        if (r == 64) {
            text[n++] = '1';
        } else if (r == 65) {
            memset(text + n, ']', DEEP);
            n += DEEP;
        }
        text[n++] = '\n';
    }
    text[n] = 0;
    bool opened = open_text_lang(utest_fixture, text, BRD_DIAG_JSON, 0);
    free(text);
    ASSERT_TRUE(opened);
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_FALSE(utest_fixture->doc->diag->ckpt_full);
    ASSERT_TRUE(utest_fixture->doc->diag->ckpts[1].valid);

    /* the same document becomes deeply nested at the row-64 checkpoint */
    uint8_t opens[200];
    memset(opens, '[', sizeof opens);
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 63, 0, opens,
                                     (uint32_t)sizeof opens, &ei, &nr, &nc));
    ASSERT_TRUE(scan_all(utest_fixture->doc));
    ASSERT_FALSE(utest_fixture->doc->diag->ckpt_full);
    ASSERT_FALSE(utest_fixture->doc->diag->ckpts[1].valid);
    ASSERT_TRUE(utest_fixture->doc->diag->ckpts[2].valid);
}

UTEST_MAIN();
