/*
 * tests/test_brd_bracket.c — bracket pair search under the caret.
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/brd_bracket.h"
#include "test_vmem.h"
#include <stdlib.h>
#include <string.h>

struct BracketFixture { FloPool *pool; BrdDoc *doc; BrdFile *file; };

UTEST_F_SETUP(BracketFixture)
{
    utest_fixture->pool = flo_pool_create(16, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
    utest_fixture->doc = NULL;
    utest_fixture->file = NULL;
}

UTEST_F_TEARDOWN(BracketFixture)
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

static bool open_text(struct BracketFixture *fx, const char *text, size_t len)
{
    if (fx->doc) brd_doc_close(fx->doc);
    if (fx->file) brd_file_close(fx->file);
    fx->doc = NULL;
    fx->file = NULL;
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
    brd_cells_recompute_max(d);
    fx->file = f;
    fx->doc = d;
    return true;
}

static bool open_cstr(struct BracketFixture *fx, const char *text)
{
    return open_text(fx, text, strlen(text));
}

static BrdBracketMatch match(BrdDoc *doc, int row, uint32_t col, BrdLang lang)
{
    BrdBracketOpts opts = { .lang = lang };
    BrdBracketMatch m;
    (void)brd_bracket_match(doc, row, col, &opts, &m);
    return m;
}

UTEST_F(BracketFixture, open_forward)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "(a)\n"));
    BrdDoc *doc = utest_fixture->doc;
    BrdBracketMatch m = match(doc, 0, 0, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0, m.row0);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(0, m.row1);
    EXPECT_EQ(2u, m.col1);

    m = match(doc, 0, 2, BRD_LANG_JS);   /* on the closing bracket */
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(2u, m.col1);

    m = match(doc, 0, 1, BRD_LANG_JS);   /* caret after '(' */
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0u, m.col0);

    m = match(doc, 0, 3, BRD_LANG_JS);   /* after ')' */
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(2u, m.col1);

    m = match(doc, 0, 4, BRD_LANG_JS);   /* on the EOL byte */
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(2u, m.col1);
}

UTEST_F(BracketFixture, nested)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "([{}])\n"));
    BrdDoc *doc = utest_fixture->doc;
    BrdBracketMatch m = match(doc, 0, 0, BRD_LANG_JS);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(5u, m.col1);

    m = match(doc, 0, 1, BRD_LANG_JS);
    EXPECT_EQ(1u, m.col0);
    EXPECT_EQ(4u, m.col1);

    m = match(doc, 0, 2, BRD_LANG_JS);
    EXPECT_EQ(2u, m.col0);
    EXPECT_EQ(3u, m.col1);
}

UTEST_F(BracketFixture, same_type_nesting)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "((x))\n"));
    BrdDoc *doc = utest_fixture->doc;
    BrdBracketMatch m = match(doc, 0, 0, BRD_LANG_JS);
    EXPECT_EQ(4u, m.col1);
    m = match(doc, 0, 1, BRD_LANG_JS);
    EXPECT_EQ(1u, m.col0);
    EXPECT_EQ(3u, m.col1);
}

UTEST_F(BracketFixture, multiline)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "(a\nb)\n"));
    BrdDoc *doc = utest_fixture->doc;
    BrdBracketMatch m = match(doc, 0, 0, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0, m.row0);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(1, m.row1);
    EXPECT_EQ(1u, m.col1);

    m = match(doc, 1, 1, BRD_LANG_JS);
    EXPECT_EQ(0, m.row0);
    EXPECT_EQ(1, m.row1);
}

UTEST_F(BracketFixture, no_pair)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "(a\nb\n"));
    EXPECT_EQ(BRD_BRACKET_UNMATCHED, match(utest_fixture->doc, 0, 0,
                                           BRD_LANG_JS).kind);
    EXPECT_EQ(BRD_BRACKET_UNMATCHED, match(utest_fixture->doc, 0, 1,
                                           BRD_LANG_JS).kind);
}

UTEST_F(BracketFixture, unmatched_sides)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "a)\n"));
    BrdBracketMatch m = match(utest_fixture->doc, 0, 1, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_UNMATCHED, m.kind);
    EXPECT_EQ(-1, m.row0);
    EXPECT_EQ(0, m.row1);
    EXPECT_EQ(1u, m.col1);
    EXPECT_EQ(1u, m.len1);

    ASSERT_TRUE(open_cstr(utest_fixture, "(a\n"));
    m = match(utest_fixture->doc, 0, 1, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_UNMATCHED, m.kind);
    EXPECT_EQ(0, m.row0);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(-1, m.row1);
}

UTEST_F(BracketFixture, enclosing_pair)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "f(g(xyz), y)\n"));
    BrdDoc *doc = utest_fixture->doc;

    BrdBracketMatch m = match(doc, 0, 5, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(3u, m.col0);
    EXPECT_EQ(7u, m.col1);

    m = match(doc, 0, 10, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(1u, m.col0);
    EXPECT_EQ(11u, m.col1);
}

UTEST_F(BracketFixture, enclosing_unmatched)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "f(g(x), y\n"));
    BrdDoc *doc = utest_fixture->doc;
    BrdBracketMatch m = match(doc, 0, 8, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_UNMATCHED, m.kind);
    EXPECT_EQ(0, m.row0);
    EXPECT_EQ(1u, m.col0);
    EXPECT_EQ(-1, m.row1);

    ASSERT_TRUE(open_cstr(utest_fixture, "f(\n  x\n"));
    m = match(utest_fixture->doc, 1, 2, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_UNMATCHED, m.kind);
    EXPECT_EQ(0, m.row0);
    EXPECT_EQ(1u, m.col0);
}

UTEST_F(BracketFixture, enclosing_respects_language)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "(a)\n"));
    EXPECT_EQ(BRD_BRACKET_NONE, match(utest_fixture->doc, 0, 1,
                                      BRD_LANG_JSON).kind);
    EXPECT_EQ(BRD_BRACKET_NONE, match(utest_fixture->doc, 0, 1,
                                      BRD_LANG_NONE).kind);
}

UTEST_F(BracketFixture, enclosing_limit)
{
    uint32_t n = BRD_BRACKET_MAX_BYTES + 64u;
    char *text = (char *)malloc((size_t)n + 3u);
    ASSERT_TRUE(text != NULL);
    text[0] = '(';
    memset(text + 1, 'a', n);
    text[n + 1] = 0;

    ASSERT_TRUE(open_text(utest_fixture, text, (size_t)n + 1u));
    free(text);
    /* caret deep inside the unclosed opener: the backward scan exceeds
     * the byte cap, so this is a limit, not an unmatched marker */
    EXPECT_EQ(BRD_BRACKET_NONE,
              match(utest_fixture->doc, 0, n / 2u, BRD_LANG_JS).kind);
}

UTEST_F(BracketFixture, language_sets)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "()\n{}\n"));
    BrdDoc *doc = utest_fixture->doc;
    EXPECT_EQ(BRD_BRACKET_MATCH, match(doc, 0, 0, BRD_LANG_JS).kind);
    EXPECT_EQ(BRD_BRACKET_MATCH, match(doc, 1, 0, BRD_LANG_JSON).kind);
    EXPECT_EQ(BRD_BRACKET_NONE, match(doc, 0, 0, BRD_LANG_JSON).kind);
    EXPECT_EQ(BRD_BRACKET_NONE, match(doc, 1, 0, BRD_LANG_CSV).kind);
    EXPECT_EQ(BRD_BRACKET_NONE, match(doc, 1, 0, BRD_LANG_NONE).kind);
}

UTEST_F(BracketFixture, utf8_bytes)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "\xC3\xA9(x)\n"));
    BrdDoc *doc = utest_fixture->doc;
    BrdBracketMatch m = match(doc, 0, 2, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(2u, m.col0);
    EXPECT_EQ(4u, m.col1);
    m = match(doc, 0, 5, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(4u, m.col1);
}

UTEST_F(BracketFixture, byte_limit)
{
    uint32_t n = BRD_BRACKET_MAX_BYTES + 64u;
    char *text = (char *)malloc((size_t)n + 3u);
    ASSERT_TRUE(text != NULL);
    text[0] = '(';
    memset(text + 1, 'a', n);
    text[n + 1] = ')';
    text[n + 2] = 0;

    ASSERT_TRUE(open_text(utest_fixture, text, (size_t)n + 2u));
    free(text);
    EXPECT_EQ(BRD_BRACKET_NONE, match(utest_fixture->doc, 0, 0,
                                      BRD_LANG_JS).kind);
}

UTEST_F(BracketFixture, row_limit)
{
    enum { ROWS = 5000 };
    static const char open[] = "(\n";
    static const char close[] = ")\n";
    size_t len = sizeof(open) - 1 + (size_t)(ROWS - 2) + sizeof(close) - 1;
    char *text = (char *)malloc(len + 1);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    memcpy(text + n, open, sizeof(open) - 1);
    n += sizeof(open) - 1;
    for (int i = 1; i < ROWS - 1; i++) text[n++] = '\n';
    memcpy(text + n, close, sizeof(close) - 1);
    n += sizeof(close) - 1;
    text[n] = 0;

    ASSERT_TRUE(open_text(utest_fixture, text, n));
    free(text);

    EXPECT_EQ(BRD_BRACKET_NONE,
              match(utest_fixture->doc, 0, 0, BRD_LANG_JS).kind);

    BrdBracketOpts opts = { .lang = BRD_LANG_JS, .max_rows = ROWS + 8 };
    BrdBracketMatch m;
    EXPECT_TRUE(brd_bracket_match(utest_fixture->doc, 0, 0, &opts, &m));
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(ROWS - 1, m.row1);
}

UTEST_F(BracketFixture, rows_cap_small)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "(a\nb\nc)\n"));
    BrdBracketOpts opts = { .lang = BRD_LANG_JS, .max_rows = 2 };
    BrdBracketMatch m;
    EXPECT_FALSE(brd_bracket_match(utest_fixture->doc, 0, 0, &opts, &m));
    EXPECT_EQ(0u, m.kind);
    opts.max_rows = 3;
    EXPECT_TRUE(brd_bracket_match(utest_fixture->doc, 0, 0, &opts, &m));
    EXPECT_EQ(2, m.row1);
}

UTEST_F(BracketFixture, bounds)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "(a)\n"));
    BrdBracketOpts opts = { .lang = BRD_LANG_JS };
    BrdBracketMatch m;
    EXPECT_FALSE(brd_bracket_match(NULL, 0, 0, &opts, &m));
    EXPECT_FALSE(brd_bracket_match(utest_fixture->doc, -1, 0, &opts, &m));
    EXPECT_FALSE(brd_bracket_match(utest_fixture->doc, 99, 0, &opts, &m));
    EXPECT_FALSE(brd_bracket_match(utest_fixture->doc, 0, 0, &opts, NULL));
    EXPECT_FALSE(brd_bracket_match(utest_fixture->doc, 0, 0, NULL, &m));
}

typedef struct {
    int32_t row;
    uint32_t start, end;
    BrdBracketLexKind kind;
    bool has;
} FakeLex;

static bool fake_kind_at(void *ctx, int32_t row, uint32_t col,
                         BrdBracketLexKind *kind)
{
    FakeLex *f = (FakeLex *)ctx;
    if (!f->has || row != f->row) return false;
    if (col < f->start || col >= f->end) {
        *kind = BRD_BRACKET_LEX_PLAIN;
        return true;
    }
    *kind = f->kind;
    return true;
}

static BrdBracketMatch match_lex(BrdDoc *doc, int row, uint32_t col,
                                 BrdLang lang, FakeLex *f)
{
    BrdBracketLex lex = { fake_kind_at, f };
    BrdBracketOpts opts = { .lang = lang, .lex = &lex };
    BrdBracketMatch m;
    (void)brd_bracket_match(doc, row, col, &opts, &m);
    return m;
}

UTEST_F(BracketFixture, string_filters_nesting)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "f(\")\")\n"));
    FakeLex f = { 0, 2, 5, BRD_BRACKET_LEX_STRING, true };
    BrdBracketMatch m = match_lex(utest_fixture->doc, 0, 1,
                                  BRD_LANG_JS, &f);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(1u, m.col0);
    EXPECT_EQ(5u, m.col1);
}

UTEST_F(BracketFixture, caret_inside_string)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "f(\")\")\n"));
    FakeLex f = { 0, 2, 5, BRD_BRACKET_LEX_STRING, true };
    EXPECT_EQ(BRD_BRACKET_NONE,
              match_lex(utest_fixture->doc, 0, 3, BRD_LANG_JS, &f).kind);
}

UTEST_F(BracketFixture, comment_filters_nesting)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "f(/* ) */ x)\n"));
    FakeLex f = { 0, 2, 9, BRD_BRACKET_LEX_COMMENT, true };
    BrdBracketMatch m = match_lex(utest_fixture->doc, 0, 1,
                                  BRD_LANG_JS, &f);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(1u, m.col0);
    EXPECT_EQ(11u, m.col1);
}

UTEST_F(BracketFixture, no_lex_falls_back)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "f(\")\")\n"));
    BrdBracketMatch m = match(utest_fixture->doc, 0, 1, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(3u, m.col1);
}

UTEST_F(BracketFixture, multibyte_comment)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "<!-- x -->\n"));
    BrdDoc *doc = utest_fixture->doc;

    BrdBracketMatch m = match(doc, 0, 0, BRD_LANG_HTML);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(4u, (unsigned)m.len0);
    EXPECT_EQ(7u, m.col1);
    EXPECT_EQ(3u, (unsigned)m.len1);

    m = match(doc, 0, 2, BRD_LANG_HTML);   /* inside the open literal */
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(4u, (unsigned)m.len0);

    m = match(doc, 0, 4, BRD_LANG_HTML);   /* caret right after it */
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0u, m.col0);

    m = match(doc, 0, 9, BRD_LANG_HTML);   /* on the closing '>' */
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(7u, m.col1);
    EXPECT_EQ(3u, (unsigned)m.len1);
}

UTEST_F(BracketFixture, multibyte_prefers_longest)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "<!-- x -->\n"));
    BrdBracketMatch m = match(utest_fixture->doc, 0, 0, BRD_LANG_XML);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(4u, (unsigned)m.len0);
    EXPECT_EQ(7u, m.col1);
    EXPECT_EQ(3u, (unsigned)m.len1);
}

UTEST_F(BracketFixture, comment_delim_pairs_with_lex)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "<!-- x -->\n"));
    BrdDoc *doc = utest_fixture->doc;
    FakeLex f = { 0, 0, 10, BRD_BRACKET_LEX_COMMENT, true };
    BrdBracketMatch m = match_lex(doc, 0, 0, BRD_LANG_HTML, &f);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(4u, (unsigned)m.len0);
    EXPECT_EQ(7u, m.col1);
    EXPECT_EQ(3u, (unsigned)m.len1);

    f.kind = BRD_BRACKET_LEX_STRING;
    m = match_lex(doc, 0, 0, BRD_LANG_HTML, &f);
    EXPECT_EQ(BRD_BRACKET_NONE, m.kind);
}

UTEST_F(BracketFixture, brace_in_comment_no_pair)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "{x}\n"));
    FakeLex f = { 0, 0, 3, BRD_BRACKET_LEX_COMMENT, true };
    BrdBracketMatch m = match_lex(utest_fixture->doc, 0, 0,
                                  BRD_LANG_HTML, &f);
    EXPECT_EQ(BRD_BRACKET_NONE, m.kind);
}

UTEST_F(BracketFixture, xml_angle_pair)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "<a>\n"));
    BrdDoc *doc = utest_fixture->doc;
    BrdBracketMatch m = match(doc, 0, 0, BRD_LANG_XML);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(2u, m.col1);

    m = match(doc, 0, 2, BRD_LANG_XML);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(2u, m.col1);
}

UTEST_F(BracketFixture, js_template_expression)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "${x}\n"));
    BrdDoc *doc = utest_fixture->doc;
    BrdBracketMatch m = match(doc, 0, 0, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(2u, (unsigned)m.len0);
    EXPECT_EQ(3u, m.col1);
    EXPECT_EQ(1u, (unsigned)m.len1);

    m = match(doc, 0, 3, BRD_LANG_JS);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(3u, m.col1);
}

UTEST_F(BracketFixture, template_close_backward)
{
    /* The final `}` closes the object, not the template expression; the
     * backward scan must try `{` after the ambiguous `${` candidate. */
    ASSERT_TRUE(open_cstr(utest_fixture, "{a: `${x}`}\n"));
    BrdDoc *doc = utest_fixture->doc;

    BrdBracketMatch m = match(doc, 0, 10, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(10u, m.col1);

    m = match(doc, 0, 0, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(10u, m.col1);

    m = match(doc, 0, 8, BRD_LANG_JS);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(5u, m.col0);
    EXPECT_EQ(8u, m.col1);
}

UTEST_F(BracketFixture, sv_keyword_blocks)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
        "module m;\nbegin\nend\nendmodule\n"));
    BrdDoc *doc = utest_fixture->doc;

    BrdBracketMatch m = match(doc, 0, 0, BRD_LANG_SYSTEMVERILOG);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0, m.row0);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(3, m.row1);
    EXPECT_EQ(0u, m.col1);
    EXPECT_EQ(9u, (unsigned)m.len1);

    m = match(doc, 1, 0, BRD_LANG_SYSTEMVERILOG);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(1, m.row0);
    EXPECT_EQ(2, m.row1);
    EXPECT_EQ(0u, m.col1);
    EXPECT_EQ(3u, (unsigned)m.len1);

    m = match(doc, 3, 0, BRD_LANG_SYSTEMVERILOG);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0, m.row0);
    EXPECT_EQ(0u, m.col0);

    /* Caret inside `endmodule` still belongs to the closing literal. */
    m = match(doc, 3, 3, BRD_LANG_SYSTEMVERILOG);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0, m.row0);
    EXPECT_EQ(0u, m.col0);
}

UTEST_F(BracketFixture, sv_keyword_word_boundaries)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "module_x;\nmodule m;\nendmodule\n"));
    BrdDoc *doc = utest_fixture->doc;

    /* `module` inside `module_x` is not an opening keyword. */
    BrdBracketMatch m = match(doc, 0, 0, BRD_LANG_SYSTEMVERILOG);
    EXPECT_EQ(BRD_BRACKET_NONE, m.kind);

    m = match(doc, 1, 0, BRD_LANG_SYSTEMVERILOG);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(2, m.row1);
}

UTEST_F(BracketFixture, sv_keyword_boundaries)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
        "function f;\nendfunction\nfork\njoin_any\n"));
    BrdDoc *doc = utest_fixture->doc;

    BrdBracketMatch m = match(doc, 0, 0, BRD_LANG_SYSTEMVERILOG);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(1, m.row1);
    EXPECT_EQ(0u, m.col1);
    EXPECT_EQ(11u, (unsigned)m.len1);

    /* Caret inside `endfunction` belongs to the closing literal. */
    m = match(doc, 1, 3, BRD_LANG_SYSTEMVERILOG);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0, m.row0);
    EXPECT_EQ(0u, m.col0);

    m = match(doc, 2, 0, BRD_LANG_SYSTEMVERILOG);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(3, m.row1);
    EXPECT_EQ(8u, (unsigned)m.len1);

    m = match(doc, 3, 0, BRD_LANG_SYSTEMVERILOG);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(2, m.row0);
}

UTEST_F(BracketFixture, latex_left_right)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "\\left( x \\right)\n"));
    BrdDoc *doc = utest_fixture->doc;

    /* Caret right after `\left(`: the col-1 lookup must match the
     * multi-byte literal, not the bare `(`. */
    BrdBracketMatch m = match(doc, 0, 6, BRD_LANG_LATEX);
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0, m.row0);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(6u, (unsigned)m.len0);
    EXPECT_EQ(0, m.row1);
    EXPECT_EQ(9u, m.col1);
    EXPECT_EQ(7u, (unsigned)m.len1);

    m = match(doc, 0, 9, BRD_LANG_LATEX);    /* on the closing literal */
    EXPECT_EQ(BRD_BRACKET_MATCH, m.kind);
    EXPECT_EQ(0u, m.col0);
    EXPECT_EQ(9u, m.col1);
}

UTEST_MAIN();
