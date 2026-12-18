#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_brd_lex_vm_doc.c — tier-A document integration: persistent
 * context stacks, pad watermark, incremental scan == full rescan.
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/brd_grid.h"
#include "core/lex/brd_lex.h"
#include "core/lex/brd_lang.h"
#include "core/brd_bracket.h"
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
    brd_lex_debug_fail_a_buf(false);
    utest_fixture->pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
    utest_fixture->doc = NULL;
    utest_fixture->file = NULL;
}

UTEST_F_TEARDOWN(DocFixture)
{
    (void)utest_result;
    brd_lex_debug_fail_a_buf(false);
    brd_lex_debug_set_doc_max(BRD_LEX_DOC_MAX);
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

static bool bracket_lex_kind(void *ctx, int32_t row, uint32_t col,
                             BrdBracketLexKind *kind)
{
    uint8_t k = BRD_LEX_K_PLAIN;
    if (!brd_lex_span_kind_best((BrdDoc *)ctx, row, col, &k)) return false;
    switch (k) {
    case BRD_LEX_K_STRING:  *kind = BRD_BRACKET_LEX_STRING; break;
    case BRD_LEX_K_COMMENT: *kind = BRD_BRACKET_LEX_COMMENT; break;
    default:                *kind = BRD_BRACKET_LEX_PLAIN; break;
    }
    return true;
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

UTEST_F(DocFixture, incremental_reg)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "Windows Registry Editor Version 5.00\n"
                          "[HKEY_CURRENT_USER\\Software]\n"
                          "\"Enabled\"=dword:00000001\n"
                          "; comment\n",
                          BRD_LANG_REG));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_REG, "=");
}

UTEST_F(DocFixture, incremental_cmake)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "cmake_minimum_required(VERSION 3.20)\n"
                          "set(SRC ${CMAKE_SOURCE_DIR}/src)\n"
                          "if(TRUE)\n"
                          "  add_executable(app ${SRC})\n"
                          "endif()\n",
                          BRD_LANG_CMAKE));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_CMAKE, "set");
}

UTEST_F(DocFixture, incremental_sh)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "#!/bin/bash\n"
                          "count=0\n"
                          "if [ -f \"$HOME/x\" ]; then\n"
                          "  count=$((count + 1))\n"
                          "fi\n"
                          "# done\n",
                          BRD_LANG_SH));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_SH, "if");
}

UTEST_F(DocFixture, sh_comment_vs_string)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "# note\n"
                          "echo \"# not a comment\"\n",
                          BRD_LANG_SH));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 2, &kind));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 7, &kind));
    EXPECT_EQ(BRD_LEX_K_STRING, kind);
}

UTEST_F(DocFixture, incremental_swift)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "import Foundation\n"
                          "@MainActor\n"
                          "func greet(_ name: String) -> String {\n"
                          "    let text = \"Hi\"\n"
                          "    return text\n"
                          "}\n",
                          BRD_LANG_SWIFT));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_SWIFT, "func");
}

UTEST_F(DocFixture, swift_string_vs_comment)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "// note\n"
                          "let path = \"a // b\"\n",
                          BRD_LANG_SWIFT));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 3, &kind));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 12, &kind));
    EXPECT_EQ(BRD_LEX_K_STRING, kind);
}

UTEST_F(DocFixture, incremental_yaml)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "key: value\n"
                          "list:\n"
                          "  - one\n"
                          "  - two\n"
                          "block: |\n"
                          "  text\n"
                          "flag: true\n", BRD_LANG_YAML));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_YAML, "key");
}

UTEST_F(DocFixture, yaml_comment_vs_string)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "# note\n"
                          "a: \"x # y\"\n"
                          "b: 'z'\n", BRD_LANG_YAML));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 2, &kind));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 7, &kind));
    EXPECT_EQ(BRD_LEX_K_STRING, kind);
}

UTEST_F(DocFixture, yaml_block_scalar)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "literal: |\n"
                          "  line one\n"
                          "  # not a comment\n"
                          "folded: >\n"
                          "  two\n"
                          "next: true\n", BRD_LANG_YAML));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 4, &kind));
    EXPECT_EQ(BRD_LEX_K_STRING, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 2, 4, &kind));
    EXPECT_EQ(BRD_LEX_K_STRING, kind);
}

UTEST_F(DocFixture, yaml_unity_header)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "%YAML 1.1\n"
                          "--- !u!1 &1\n"
                          "GameObject:\n"
                          "  m_Name: Cube\n", BRD_LANG_YAML));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 2, 1, &kind));
    EXPECT_EQ(BRD_LEX_K_TAG, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 3, 11, &kind));
    EXPECT_EQ(BRD_LEX_K_STRING, kind);
}

UTEST_F(DocFixture, incremental_shaderlab)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "Shader \"S\" {\n"
                          "  Properties { _C (\"C\", Color) = (1,1,1,1) }\n"
                          "  SubShader { Pass { CGPROGRAM\n"
                          "  float4 frag() : SV_Target { return 0; }\n"
                          "  ENDCG } }\n"
                          "}\n", BRD_LANG_SHADERLAB));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_SHADERLAB,
                    "Shader");
}

UTEST_F(DocFixture, incremental_hlsl)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "cbuffer C : register(b0) {\n"
                          "  float4 tint;\n"
                          "};\n"
                          "float4 PS() : SV_Target { return tint; }\n",
                          BRD_LANG_HLSL));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_HLSL,
                    "float4");
}

UTEST_F(DocFixture, shaderlab_cgprogram)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "Shader \"S\" {\n"
                          "    Pass {\n"
                          "        CGPROGRAM\n"
                          "        float4 frag() : SV_Target { return 0; }\n"
                          "        ENDCG\n"
                          "    }\n"
                          "}\n", BRD_LANG_SHADERLAB));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 2, 8, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
}

UTEST_F(DocFixture, hlsl_cbuffer)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "cbuffer C : register(b0) {\n"
                          "    float4 tint;\n"
                          "};\n"
                          "// note\n"
                          "float4 PS() : SV_Target { return tint; }\n",
                          BRD_LANG_HLSL));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 1, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 3, 3, &kind));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 4, 26, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
}

UTEST_F(DocFixture, incremental_haxe)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "package p;\n"
                          "class A {\n"
                          "  static function main() {\n"
                          "#if js\n"
                          "    trace(\"js\");\n"
                          "#end\n"
                          "  }\n"
                          "}\n", BRD_LANG_HAXE));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_HAXE,
                    "class");
}

UTEST_F(DocFixture, incremental_as3)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "package p {\n"
                          "  public class A {\n"
                          "    private var x:int = 1;\n"
                          "    public function f():void {\n"
                          "      // note\n"
                          "      trace(x);\n"
                          "    }\n"
                          "  }\n"
                          "}\n", BRD_LANG_AS3));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_AS3,
                    "class");
}

UTEST_F(DocFixture, incremental_cpp)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "#include <string>\n"
                          "#define N 3\n"
                          "template <typename T>\n"
                          "class Box {\n"
                          "public:\n"
                          "    T value;\n"
                          "    const char *s = R\"(abc)\";\n"
                          "    int n = N;\n"
                          "};\n", BRD_LANG_CPP));
    run_incremental(utest_result, utest_fixture->doc, BRD_LANG_CPP,
                    "class");
}

UTEST_F(DocFixture, haxe_key_constructs)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "package p;\n"
                          "class A {\n"
                          "  static function f() {\n"
                          "    var re = ~/^[a-z]+$/;\n"
                          "    return re.match(\"x\");\n"
                          "  }\n"
                          "}\n", BRD_LANG_HAXE));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);      /* package */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 1, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);      /* class */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 3, 13, &kind));
    EXPECT_EQ(BRD_LEX_K_PUNCT, kind);        /* ~/ regex delimiter */
}

UTEST_F(DocFixture, as3_key_constructs)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "package p {\n"
                          "    public class A {\n"
                          "        // note\n"
                          "        private var x:int = 1;\n"
                          "    }\n"
                          "}\n", BRD_LANG_AS3));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);      /* package */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 2, 8, &kind));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 3, 8, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);      /* private */
}

UTEST_F(DocFixture, cpp_key_constructs)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "#include <string>\n"
                          "#define N 3\n"
                          "namespace demo {\n"
                          "// note\n"
                          "template <typename T>\n"
                          "class Box {\n"
                          "public:\n"
                          "    T value;\n"
                          "    int n = 42;\n"
                          "};\n"
                          "}\n"
                          "const char *raw = R\"(a\"b)\";\n", BRD_LANG_CPP));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_PUNCT, kind);        /* # */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 3, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 5, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);      /* class */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 6, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);      /* public */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 8, 12, &kind));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind);       /* 42 */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 11, 21, &kind));
    EXPECT_EQ(BRD_LEX_K_STRING, kind);       /* R"(a"b)" */
}

/* The documentation-comment rule ends on `(?<=\n)(?<!\\\n)`: the newline
 * is the end, so the next line must start in the root context. */
UTEST_F(DocFixture, cpp_documentation_comment_end)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "/////// VARIABLES\n"
                          "int x;\n"
                          "//! doxygen\n"
                          "int y;\n", BRD_LANG_CPP));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_TYPE, kind);         /* int: not part of comment */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 2, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 3, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_TYPE, kind);
}

/* A trailing backslash is a line continuation: the comment keeps going. */
UTEST_F(DocFixture, cpp_documentation_comment_continuation)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "//! first \\\n"
                          "second line\n"
                          "int z;\n", BRD_LANG_CPP));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 2, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_TYPE, kind);
}

/* Scoped injection: `%%F` is a repeat parameter inside the for block. */
UTEST_F(DocFixture, batch_repeat_parameter)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "for %%F in (*.bat) do (\n"
                          "    echo Found file: %%F\n"
                          ")\n", BRD_LANG_BAT));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 6, &kind));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 23, &kind));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind);
}

/* CRLF: a `$`-anchored end must close at the line end like TextMate, which
 * tokenizes content plus a single '\n'. */
UTEST_F(DocFixture, batch_crlf_line_end)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "@echo off\r\n"
                          "@title %~n0\r\n"
                          "set X=1\r\n"
                          "@rem note\r\n"
                          "echo done\r\n", BRD_LANG_BAT));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 1, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 2, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 3, 1, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);      /* rem */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 4, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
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

/* A tier-A lookup on the scan head extends the watermark without touching
 * the global lex generation: render caches key on the row's span
 * generation, and a bump here invalidated tier-B/bracket caches per
 * lookup (the bracket path reaches the block through convergence). */
UTEST_F(DocFixture, span_kind_at_keeps_lex_gen)
{
    ASSERT_TRUE(open_text(utest_fixture, "int x;\nint y;\n", BRD_LANG_CPP));
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_EQ(1u, brd_lex_valid_to(doc));

    uint32_t gen = brd_lex_gen(doc);
    uint8_t kind = 0xFF;
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 0, &kind));
    ASSERT_EQ(BRD_LEX_K_TYPE, kind);
    ASSERT_EQ(gen, brd_lex_gen(doc));
    /* the head really moved: the lookup published the head row */
    ASSERT_EQ(2u, brd_lex_valid_to(doc));
}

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
    /* The jump stops on the last written pad, so the final row still
     * needs its own step before the watermark covers the document. */
    ASSERT_FALSE(brd_lex_scan_step(doc, 1u << 20));
    ASSERT_EQ(old, brd_lex_valid_to(doc));
    ASSERT_TRUE(brd_lex_scan_step(doc, 1u << 20));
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

/* Alternating keywords and types make a one-row shift visible in the spans. */
static char *make_shift_source(int lines, int close_row, bool cr)
{
    size_t cap = (size_t)lines * 16 + 16;
    char *text = (char *)malloc(cap);
    if (!text) return NULL;
    size_t off = 0;
    for (int i = 0; i < lines; i++) {
        const char *s = i == close_row ? "*/"
                       : ((i & 1) ? "int x;" : "return x;");
        off += (size_t)snprintf(text + off, cap - off, "%s%s", s,
                                cr ? "\r" : "\n");
    }
    return text;
}

/* Enter below the scan head shifts the span store while a replay is armed:
 * the jump must not resurrect the shifted rows nor reuse their old pads. */
UTEST_F(DocFixture, convergence_second_edit_below_head)
{
    char *text = make_shift_source(200, 70, false);
    ASSERT_TRUE(text != NULL);
    bool opened = open_text(utest_fixture, text, BRD_LANG_CPP);
    free(text);
    ASSERT_TRUE(opened);
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 50, 0, (const uint8_t *)"/*", 2,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(brd_lex_scan_to(doc, 52, 1u << 20));
    ASSERT_TRUE(brd_lex_scan_next_row(doc) == 53);

    ASSERT_TRUE(brd_doc_enter(doc, 60, 0, &ei, &nr, &nc));
    check_against_fresh(utest_result, doc, BRD_LANG_CPP);
}

/* The jump target must be a pad written by the interrupted pass: resuming
 * at lex_valid_to reads a slot the pass never filled. */
UTEST_F(DocFixture, convergence_jump_written_pad)
{
    char *text = make_shift_source(200, 40, false);
    ASSERT_TRUE(text != NULL);
    bool opened = open_text(utest_fixture, text, BRD_LANG_CPP);
    free(text);
    ASSERT_TRUE(opened);
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 10, 0, (const uint8_t *)"/*", 2,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(brd_lex_scan_to(doc, 20, 1u << 20));
    ASSERT_EQ(22u, brd_lex_valid_to(doc));

    ASSERT_TRUE(brd_doc_insert_cp(doc, 12, 0, 'x', &ei, &nr, &nc));
    check_against_fresh(utest_result, doc, BRD_LANG_CPP);
}

UTEST_F(DocFixture, convergence_jump_cr_only)
{
    char *text = make_shift_source(200, 40, true);
    ASSERT_TRUE(text != NULL);
    bool opened = open_text(utest_fixture, text, BRD_LANG_CPP);
    free(text);
    ASSERT_TRUE(opened);
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 10, 0, (const uint8_t *)"/*", 2,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(brd_lex_scan_to(doc, 20, 1u << 20));

    ASSERT_TRUE(brd_doc_insert_cp(doc, 12, 0, 'x', &ei, &nr, &nc));
    check_against_fresh(utest_result, doc, BRD_LANG_CPP);
}

UTEST_F(DocFixture, convergence_jump_undo)
{
    char *text = make_shift_source(200, 40, false);
    ASSERT_TRUE(text != NULL);
    bool opened = open_text(utest_fixture, text, BRD_LANG_CPP);
    free(text);
    ASSERT_TRUE(opened);
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 10, 0, (const uint8_t *)"/*", 2,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(brd_lex_scan_to(doc, 20, 1u << 20));
    ASSERT_TRUE(brd_doc_insert_cp(doc, 12, 0, 'x', &ei, &nr, &nc));
    check_against_fresh(utest_result, doc, BRD_LANG_CPP);

    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    check_against_fresh(utest_result, doc, BRD_LANG_CPP);
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    check_against_fresh(utest_result, doc, BRD_LANG_CPP);

    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    check_against_fresh(utest_result, doc, BRD_LANG_CPP);
    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    check_against_fresh(utest_result, doc, BRD_LANG_CPP);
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

/* ── A6.2: long rows and the document cap ─────────────────────────────── */

UTEST_F(DocFixture, long_row_keeps_context)
{
    enum { LONG_LEN = BRD_LEX_LINE_MAX + 4096 };
    char *text = (char *)malloc(LONG_LEN + 64);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    memcpy(text, "/* start\n", 9);
    off += 9;
    memset(text + off, 'x', LONG_LEN);
    off += LONG_LEN;
    memcpy(text + off, "\nend */\nvar x = 1;\n", 20);
    off += 20;
    text[off] = 0;

    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_JS));
    free(text);
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));
    ASSERT_EQ((uint32_t)doc->line_count, brd_lex_valid_to(doc));

    enum { CAP = 64 };
    BrdLexSpan sp[CAP];
    BrdLexTier tier = BRD_LEX_TIER_NONE;

    /* The oversized row itself is tier B, but the comment opened above it
     * survives: the closing row is still scanned in the comment context. */
    row_spans(doc, 1, sp, CAP, &tier);
    ASSERT_EQ(BRD_LEX_TIER_B, tier);
    ASSERT_TRUE(brd_doc_line(doc, 1)->pad != 0xFFFF);

    int n = row_spans(doc, 2, sp, CAP, &tier);
    ASSERT_EQ(BRD_LEX_TIER_A, tier);
    ASSERT_TRUE(n > 0);
    ASSERT_EQ(BRD_LEX_K_COMMENT, (int)sp[0].kind);

    n = row_spans(doc, 3, sp, CAP, &tier);
    ASSERT_EQ(BRD_LEX_TIER_A, tier);
    ASSERT_TRUE(n > 0);
    ASSERT_TRUE(sp[0].kind == BRD_LEX_K_KEYWORD
                || sp[0].kind == BRD_LEX_K_TYPE);
}

UTEST_F(DocFixture, doc_cap_disables_and_recovers)
{
    const char *text = "{\"a\": 1}\n{\"b\": 2}\n";
    size_t len = strlen(text);
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    ASSERT_TRUE(buf != NULL);
    memcpy(buf, text, len);
    buf[len] = 0;
    buf[len + 1] = 0;
    utest_fixture->file = brd_file_from_mem(buf, len);
    ASSERT_TRUE(utest_fixture->file != NULL);
    utest_fixture->doc = brd_doc_from_file(utest_fixture->file,
                                           utest_fixture->pool);
    ASSERT_TRUE(utest_fixture->doc != NULL);
    BrdDoc *doc = utest_fixture->doc;

    brd_lex_debug_set_doc_max(8);
    ASSERT_EQ(BRD_LEX_ATTACH_TOO_LARGE, brd_lex_attach_ex(doc, BRD_LANG_JSON));
    ASSERT_TRUE(doc->lex == NULL);
    ASSERT_EQ(BRD_LEX_ATTACH_TOO_LARGE, brd_lex_off_reason(doc));
    ASSERT_EQ(0u, brd_doc_line(doc, 0)->pad);
    ASSERT_EQ(0u, brd_doc_line(doc, 1)->pad);

    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_A;
    ASSERT_EQ(0, brd_lex_line(doc, 0, 0, brd_doc_line_len(doc, 0),
                              &spans, &tier));
    ASSERT_EQ(BRD_LEX_TIER_NONE, tier);

    brd_lex_debug_set_doc_max(BRD_LEX_DOC_MAX);
    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_JSON));
    ASSERT_EQ(BRD_LEX_ATTACH_OK, brd_lex_off_reason(doc));
    ASSERT_TRUE(scan_all(doc));
    ASSERT_EQ((uint32_t)doc->line_count, brd_lex_valid_to(doc));
}

UTEST_F(DocFixture, doc_cap_after_large_insert)
{
    brd_lex_debug_set_doc_max(2048);
    ASSERT_TRUE(open_text(utest_fixture, "{\"a\": 1}\n", BRD_LANG_JSON));
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_EQ(BRD_LEX_ATTACH_OK, brd_lex_off_reason(doc));
    ASSERT_TRUE(doc->lex != NULL);

    static uint8_t big[4096];
    memset(big, 'x', sizeof(big));
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, brd_doc_line_len(doc, 0),
                                     big, sizeof(big), &ei, &nr, &nc));
    ASSERT_TRUE(doc->lex == NULL);
    ASSERT_EQ(BRD_LEX_ATTACH_TOO_LARGE, brd_lex_off_reason(doc));
    ASSERT_EQ(0u, brd_doc_line(doc, 0)->pad);
}

UTEST_F(DocFixture, scan_version_guard_resumes)
{
    char text[800];
    size_t off = 0;
    for (int i = 0; i < 100; i++)
        off += (size_t)snprintf(text + off, sizeof(text) - off, "k%d=1\n", i);
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_INI));
    BrdDoc *doc = utest_fixture->doc;

    ASSERT_TRUE(brd_lex_scan_to(doc, 10, 1u << 20));
    uint32_t mark = brd_lex_valid_to(doc);
    ASSERT_TRUE(mark > 1u && mark < (uint32_t)doc->line_count);

    /* Simulate a mutation that bypassed brd_doc_touch_content(): the scan
     * snapshot now describes a stale content_version. */
    doc->content_version++;
    ASSERT_TRUE(brd_lex_scan_to(doc, -1, 1u << 20));
    ASSERT_EQ((uint32_t)doc->line_count, brd_lex_valid_to(doc));
    ASSERT_EQ(doc->line_count, brd_lex_scan_next_row(doc));
}

UTEST_F(DocFixture, scan_to_middle_stops_at_target)
{
    enum { LINES = 20000, TARGET = 15000 };
    size_t cap = (size_t)LINES * 12 + 1;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    for (int i = 0; i < LINES; i++)
        off += (size_t)snprintf(text + off, cap - off, "k%d=1\n", i);
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_INI));
    free(text);
    BrdDoc *doc = utest_fixture->doc;

    int steps = 0;
    while (!brd_lex_scan_to(doc, TARGET, 4096) && steps < 100000)
        steps++;
    ASSERT_TRUE(steps < 100000);
    ASSERT_EQ(TARGET + 1, brd_lex_scan_next_row(doc));
    ASSERT_TRUE(brd_lex_valid_to(doc) >= (uint32_t)(TARGET + 1));
    ASSERT_TRUE(brd_lex_scan_pending(doc));   /* the tail is untouched */
}

UTEST_F(DocFixture, approx_b_keeps_pad_and_geometry)
{
    enum { LINES = 3000, FIRST = 100, ROW = 2500 };
    size_t cap = (size_t)LINES * 12 + 1;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    for (int i = 0; i < LINES; i++)
        off += (size_t)snprintf(text + off, cap - off, "k%d=1\n", i);
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_INI));
    free(text);
    BrdDoc *doc = utest_fixture->doc;

    ASSERT_TRUE(brd_lex_scan_to(doc, FIRST, 1u << 20));
    ASSERT_EQ(0xFFFF, (int)brd_doc_line(doc, ROW)->pad);

    uint32_t len_before = brd_doc_line_len(doc, ROW);
    uint32_t cells_before = brd_grid_line_cells(doc, ROW);
    BrdLexSpan sp[64];
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    row_spans(doc, ROW, sp, 64, &tier);
    ASSERT_EQ(BRD_LEX_TIER_B, tier);
    ASSERT_EQ(0xFFFF, (int)brd_doc_line(doc, ROW)->pad);

    ASSERT_TRUE(scan_all(doc));
    row_spans(doc, ROW, sp, 64, &tier);
    ASSERT_EQ(BRD_LEX_TIER_A, tier);
    ASSERT_TRUE(brd_doc_line(doc, ROW)->pad != 0xFFFF);
    ASSERT_EQ(len_before, brd_doc_line_len(doc, ROW));
    ASSERT_EQ(cells_before, brd_grid_line_cells(doc, ROW));
}

UTEST_F(DocFixture, span_kind_at_authoritative)
{
    ASSERT_TRUE(open_text(utest_fixture, "{\"a\": \"b\"}\n", BRD_LANG_JSON));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 7, &kind));
    EXPECT_EQ(BRD_LEX_K_STRING, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 2, &kind));
    EXPECT_NE(BRD_LEX_K_COMMENT, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 0, &kind));
    EXPECT_NE(BRD_LEX_K_STRING, kind);
    EXPECT_NE(BRD_LEX_K_COMMENT, kind);
}

UTEST_F(DocFixture, span_kind_a_then_b_fallback)
{
    ASSERT_TRUE(open_text(utest_fixture, "// (x)\n(a)\n(b)\n", BRD_LANG_JS));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 3, &kind));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind);

    EXPECT_FALSE(brd_lex_span_kind_at(doc, 2, 0, &kind));
    ASSERT_TRUE(brd_lex_span_kind_best(doc, 2, 0, &kind));
    EXPECT_NE(BRD_LEX_K_COMMENT, kind);
}

UTEST_F(DocFixture, span_kind_a_for_ts)
{
    ASSERT_TRUE(open_text(utest_fixture, "// (x)\n", BRD_LANG_TS));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 3, &kind));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind);
}

/* (?<!\.\s*)\b(await)\b is line-bounded: a dot on the previous line does
 * not suppress the keyword, a dot plus spaces on the same line does.
 * `obj.await` is a valid member access outside an async method. */
UTEST_F(DocFixture, cs_await_context)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "class P {\n"
                          "  async Task M() {\n"
                          "    var a = await F();\n"
                          "    var d = 1 + await G();\n"
                          "  }\n"
                          "  void N() {\n"
                          "    var b = obj.await;\n"
                          "    var c = obj.   await;\n"
                          "    var e = foo.\n"
                          "await;\n"
                          "  }\n"
                          "}\n", BRD_LANG_CS));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 2, 12, &kind));
    EXPECT_EQ(BRD_LEX_K_OPERATOR, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 6, 16, &kind));
    EXPECT_NE(BRD_LEX_K_KEYWORD, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 7, 19, &kind));
    EXPECT_NE(BRD_LEX_K_KEYWORD, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 3, 16, &kind));
    EXPECT_EQ(BRD_LEX_K_OPERATOR, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 9, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_OPERATOR, kind);
}

/* Capture entries with `patterns` are re-tokenized: builtin/user types,
 * nested type arguments and the assignment operator get oracle scopes. */
UTEST_F(DocFixture, cs_capture_patterns)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "class C {\n"
                          "  string s;\n"
                          "  List<List<int>> xs;\n"
                          "  void M() { var q = new Exception(); x = 1; }\n"
                          "}\n", BRD_LANG_CS));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 2, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);          /* string */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 2, 2, &kind));
    EXPECT_EQ(BRD_LEX_K_TYPE, kind);             /* List */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 2, 6, &kind));
    EXPECT_EQ(BRD_LEX_K_PUNCT, kind);            /* < */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 2, 12, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);          /* int */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 3, 25, &kind));
    EXPECT_EQ(BRD_LEX_K_TYPE, kind);             /* Exception */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 3, 19, &kind));
    EXPECT_EQ(BRD_LEX_K_OPERATOR, kind);         /* = */
}

/* `contentName` paints the content only: the begin/end delimiters of a
 * `new` expression get no function scope.  A capture with `patterns` is
 * painted by its nested state, not by the first nested rule's class. */
UTEST_F(DocFixture, php_new_content_delimiters)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "<?php\n$obj = new \\DateTime('now');\n?>\n",
                          BRD_LANG_PHP));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 10, &kind));
    EXPECT_EQ(BRD_LEX_K_PLAIN, kind);              /* space after new */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 11, &kind));
    EXPECT_EQ(BRD_LEX_K_PUNCT, kind);              /* \ */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 12, &kind));
    EXPECT_EQ(BRD_LEX_K_TYPE, kind);               /* support.class.builtin.php */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 26, &kind));
    EXPECT_EQ(BRD_LEX_K_PUNCT, kind);              /* ) */
}

UTEST_F(DocFixture, php_class_name_kinds)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "<?php\n$u = new User();\n"
                          "try { } catch (Exception $e) { }\n?>\n",
                          BRD_LANG_PHP));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 9, &kind));
    EXPECT_EQ(BRD_LEX_K_TYPE, kind);               /* support.class.php */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 2, 15, &kind));
    EXPECT_EQ(BRD_LEX_K_TYPE, kind);               /* support.class.exception.php */
}

UTEST_F(DocFixture, js_template_expr_is_code)
{
    ASSERT_TRUE(open_text(utest_fixture, "const t = `${(a + b)}`;\n",
                          BRD_LANG_JS));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 13, &kind));
    EXPECT_EQ(BRD_LEX_K_PLAIN, kind);              /* ( inside ${} */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 14, &kind));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind);           /* a */

    BrdBracketLex lex = { bracket_lex_kind, doc };
    BrdBracketOpts opts = { .lang = BRD_LANG_JS, .lex = &lex };
    BrdBracketMatch m;
    ASSERT_TRUE(brd_bracket_match(doc, 0, 13, &opts, &m));
    EXPECT_EQ(13u, m.col0);
    EXPECT_EQ(19u, m.col1);
}

UTEST_F(DocFixture, ts_template_expr_is_code)
{
    ASSERT_TRUE(open_text(utest_fixture, "const t = `${(a + b)}`;\n",
                          BRD_LANG_TS));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 13, &kind));
    EXPECT_EQ(BRD_LEX_K_PLAIN, kind);              /* ( inside ${} */
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 14, &kind));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind);           /* a */

    BrdBracketLex lex = { bracket_lex_kind, doc };
    BrdBracketOpts opts = { .lang = BRD_LANG_TS, .lex = &lex };
    BrdBracketMatch m;
    ASSERT_TRUE(brd_bracket_match(doc, 0, 13, &opts, &m));
    EXPECT_EQ(13u, m.col0);
    EXPECT_EQ(19u, m.col1);
}

/* The parent class after `extends` carries entity.other.inherited-class and
 * must use the type colour, not stay plain. */
UTEST_F(DocFixture, php_inherited_class_kind)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "<?php\nfinal class Button extends BaseComponent {}\n",
                          BRD_LANG_PHP));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 27, &kind));
    EXPECT_EQ(BRD_LEX_K_TYPE, kind);               /* BaseComponent */
}

/* The blade injection adds HTML rules inside a meta.embedded.php.blade
 * state (heredoc content). */
UTEST_F(DocFixture, php_blade_injection)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "<?php\n$x = <<<BLADE\n<b>Hello</b>\nBLADE;\n",
                          BRD_LANG_PHP));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 2, 1, &kind));
    EXPECT_EQ(BRD_LEX_K_TAG, kind);
}

/* A scanner failure (caps pool exhaustion) is reported once and the
 * document drops to tier B instead of keeping stale A spans. */
UTEST_F(DocFixture, scan_failed_falls_back_to_b)
{
    ASSERT_TRUE(open_text(utest_fixture, "let a = \"x\";\n", BRD_LANG_JS));
    BrdDoc *doc = utest_fixture->doc;
    brd_lex_debug_set_cap_limit(doc, 1);
    (void)brd_lex_scan_to(doc, -1, UINT32_MAX);
    EXPECT_TRUE(brd_lex_scan_failed(doc));
    EXPECT_EQ(0u, brd_lex_valid_to(doc));

    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    uint32_t len = brd_doc_line_len(doc, 0);
    ASSERT_TRUE(brd_lex_line(doc, 0, 0, len, &spans, &tier) > 0);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
}

/* An empty last row has no EOL bytes and no scan buffer: it must advance
 * the watermark, not be reported as a scanner failure. */
UTEST_F(DocFixture, trailing_empty_line_without_eol)
{
    ASSERT_TRUE(open_text(utest_fixture, "a\n", BRD_LANG_JS));
    BrdDoc *doc = utest_fixture->doc;
    (void)brd_lex_scan_to(doc, -1, UINT32_MAX);
    EXPECT_FALSE(brd_lex_scan_failed(doc));
    EXPECT_EQ((uint32_t)doc->line_count, brd_lex_valid_to(doc));
}

/* JS slices: the same replay handles quotes and line comments, so a window
 * that starts inside them continues the right construct. */
UTEST_F(DocFixture, js_slice_inside_string_and_comment)
{
    static const struct {
        const char *text;
        uint32_t start;
        uint32_t end;
        uint32_t at;
        uint8_t kind;
    } cases[] = {
        /* 0         1         2
         * 0123456789012345678 */
        { "var s=\"abcd\",n=42;\n", 9, 18, 9, BRD_LEX_K_STRING },
        { "var s=\"abcd\",n=42;\n", 9, 18, 15, BRD_LEX_K_NUMBER },
        { "var a=1;// tail comment\n", 11, 23, 11, BRD_LEX_K_COMMENT },
        { "var a=1;// tail comment\n", 11, 23, 20, BRD_LEX_K_COMMENT },
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        ASSERT_TRUE(open_text(utest_fixture, cases[c].text, BRD_LANG_JS));
        BrdDoc *doc = utest_fixture->doc;
        const BrdLexSpan *spans = NULL;
        BrdLexTier tier = BRD_LEX_TIER_NONE;
        int n = brd_lex_line(doc, 0, cases[c].start, cases[c].end, &spans,
                             &tier);
        ASSERT_TRUE(n > 0);
        EXPECT_EQ(BRD_LEX_TIER_B, tier);
        uint8_t kind = 0xFF;
        for (int i = 0; i < n; i++)
            if (spans[i].start <= cases[c].at && cases[c].at < spans[i].end)
                kind = spans[i].kind;
        EXPECT_EQ(cases[c].kind, kind);
        brd_doc_close(doc);
        brd_file_close(utest_fixture->file);
        utest_fixture->doc = NULL;
        utest_fixture->file = NULL;
    }
}

/* A JSON slice that starts inside a string: the quote parity from the line
 * start supplies the "in string" state, so keys after it stay TYPE. */
UTEST_F(DocFixture, json_slice_inside_string)
{
    ASSERT_TRUE(open_text(utest_fixture, "{\"a\":\"bcd\",\"key\":42}\n",
                          BRD_LANG_JSON));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    int n = brd_lex_line(doc, 0, 7, 19, &spans, &tier);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);

    uint8_t k7 = 0, k12 = 0;
    for (int i = 0; i < n; i++) {
        if (spans[i].start <= 7 && 7 < spans[i].end) k7 = spans[i].kind;
        if (spans[i].start <= 12 && 12 < spans[i].end) k12 = spans[i].kind;
    }
    EXPECT_EQ(BRD_LEX_K_STRING, k7);   /* the rest of the value string */
    EXPECT_EQ(BRD_LEX_K_TYPE, k12);    /* "key" */
}

/* A window beyond 32 KB is served by the same tier-B cache entry; the
 * per-position kind lookup must stay inside that window. */
UTEST_F(DocFixture, span_kind_long_line_window)
{
    enum { N = 40000 };
    char *text = (char *)malloc((size_t)N + 16);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    text[n++] = '"';
    for (int i = 0; i < N; i++) text[n++] = 'a';
    text[n++] = '"';
    text[n++] = '\n';
    text[n] = 0;
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_JSON));
    free(text);
    BrdDoc *doc = utest_fixture->doc;

    uint8_t kind = 0xFF;
    ASSERT_TRUE(brd_lex_span_kind_best(doc, 0, 100, &kind));
    EXPECT_EQ(BRD_LEX_K_STRING, kind);
    ASSERT_TRUE(brd_lex_span_kind_best(doc, 0, N + 2, &kind));
    EXPECT_EQ(BRD_LEX_K_PLAIN, kind);
}

/* Kind at `at` for a tier-B slice [start,end) of `row` in a text document;
 * PLAIN when no span covers the byte. */
static uint8_t slice_kind_at_row(const char *text, BrdLang lang, int row,
                                 uint32_t start, uint32_t end, uint32_t at)
{
    FreshDoc fd;
    uint8_t kind = BRD_LEX_K_PLAIN;
    if (!fresh_open(&fd, text, lang)) return 0xFF;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    int n = brd_lex_line(fd.doc, row, start, end, &spans, &tier);
    for (int i = 0; i < n; i++)
        if (spans[i].start <= at && at < spans[i].end) kind = spans[i].kind;
    fresh_close(&fd);
    return kind;
}

static uint8_t slice_kind_at(const char *text, BrdLang lang, uint32_t start,
                             uint32_t end, uint32_t at)
{
    return slice_kind_at_row(text, lang, 0, start, end, at);
}

static uint8_t spans_kind(const BrdLexSpan *spans, int count, uint32_t at)
{
    uint8_t kind = BRD_LEX_K_PLAIN;
    for (int i = 0; i < count; i++)
        if (spans[i].start <= at && at < spans[i].end) kind = spans[i].kind;
    return kind;
}

/* The seed replays the prefix, so a window that starts right after an
 * escaped quote, after a lone opening quote or inside a block comment
 * continues the construct instead of starting neutral. */
UTEST_F(DocFixture, slice_seed_boundary_states)
{
    (void)utest_fixture;
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at("var s=\"a\\\"bc\",n=1;\n", BRD_LANG_JS,
                            10, 14, 10));
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at("var s=\"abcd\",n=1;\n", BRD_LANG_JS, 7, 9, 7));
    EXPECT_EQ(BRD_LEX_K_COMMENT,
              slice_kind_at("var a=1; /* x\n", BRD_LANG_JS, 12, 13, 12));
    EXPECT_EQ(BRD_LEX_K_COMMENT,
              slice_kind_at("var a=1;// tail\n", BRD_LANG_JS, 11, 15, 11));
}

/* Doubled delimiters are content, not a close: a CSV field keeps its column
 * class across the slice boundary, and C# verbatim strings stay STRING. */
UTEST_F(DocFixture, slice_seed_doubled_quotes)
{
    (void)utest_fixture;
    const char *csv = "x,\"aa\"\"bb cc\",y\n";
    EXPECT_EQ(BRD_LEX_K_PUNCT,  slice_kind_at(csv, BRD_LANG_CSV, 0, 15, 0));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, slice_kind_at(csv, BRD_LANG_CSV, 7, 15, 7));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, slice_kind_at(csv, BRD_LANG_CSV, 7, 15, 10));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, slice_kind_at(csv, BRD_LANG_CSV, 6, 15, 6));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, slice_kind_at(csv, BRD_LANG_CSV, 0, 15, 13));
    EXPECT_EQ(BRD_LEX_K_FUNCTION, slice_kind_at(csv, BRD_LANG_CSV, 0, 15, 14));
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at("var s=@\"ab\"\"cd\";\n", BRD_LANG_CS, 12, 16, 12));
}

/* BAT comments are table data now: REM takes part in the seed, so a slice
 * inside its tail stays COMMENT. */
UTEST_F(DocFixture, slice_seed_bat_rem)
{
    (void)utest_fixture;
    EXPECT_EQ(BRD_LEX_K_COMMENT,
              slice_kind_at("  REM hello there\n", BRD_LANG_BAT, 6, 11, 6));
    EXPECT_EQ(BRD_LEX_K_COMMENT,
              slice_kind_at("@rem tail\n", BRD_LANG_BAT, 5, 9, 5));
}

/* An edit bumps content_version: the seed must not be reused across it.
 * The first slice ends with an open string at seed_pos; after deleting
 * the opening quote the second slice starts past that position. */
UTEST_F(DocFixture, slice_seed_invalidated_by_edit)
{
    ASSERT_TRUE(open_text(utest_fixture, "var s=\"abcd\",n=1;\n", BRD_LANG_JS));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;

    int n = brd_lex_line(doc, 0, 8, 11, &spans, &tier);
    uint8_t kind = BRD_LEX_K_PLAIN;
    for (int i = 0; i < n; i++)
        if (spans[i].start <= 8 && 8 < spans[i].end) kind = spans[i].kind;
    EXPECT_EQ(BRD_LEX_K_STRING, kind);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_fwd(doc, 0, 6, 1, &ei));

    n = brd_lex_line(doc, 0, 9, 10, &spans, &tier);
    kind = BRD_LEX_K_PLAIN;
    for (int i = 0; i < n; i++)
        if (spans[i].start <= 9 && 9 < spans[i].end) kind = spans[i].kind;
    EXPECT_EQ(BRD_LEX_K_PLAIN, kind);
}

/* A slice must not trust a row-start state from an older content version.
 * The edit closes a block comment opened on the previous line, and no
 * whole-line request refreshes the state before the slice. */
UTEST_F(DocFixture, slice_seed_refreshes_row_state)
{
    ASSERT_TRUE(open_text(utest_fixture, "/*\nabcd\n", BRD_LANG_JS));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;

    int n = brd_lex_line(doc, 1, 0, 4, &spans, &tier);
    uint8_t kind = BRD_LEX_K_PLAIN;
    for (int i = 0; i < n; i++)
        if (spans[i].start <= 1 && 1 < spans[i].end) kind = spans[i].kind;
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_fwd(doc, 0, 0, 1, &ei));

    n = brd_lex_line(doc, 1, 1, 3, &spans, &tier);
    kind = BRD_LEX_K_PLAIN;
    for (int i = 0; i < n; i++)
        if (spans[i].start <= 1 && 1 < spans[i].end) kind = spans[i].kind;
    EXPECT_EQ(BRD_LEX_K_PLAIN, kind);
}

/* A line comment inside a Markdown fence is emitted by the nested
 * language scanner; the seed must carry that across the slice. */
UTEST_F(DocFixture, slice_seed_md_fence_comment)
{
    (void)utest_fixture;
    const char *md = "```js\n// tail comment\n```\n";
    EXPECT_EQ(BRD_LEX_K_COMMENT,
              slice_kind_at_row(md, BRD_LANG_MD, 1, 3, 9, 3));
    EXPECT_EQ(BRD_LEX_K_COMMENT,
              slice_kind_at_row(md, BRD_LANG_MD, 1, 3, 9, 8));
}

/* PowerShell strings: a backslash is literal, single quotes double, and a
 * backtick escapes inside double quotes; the seed keeps the window inside
 * the string across all three. */
UTEST_F(DocFixture, slice_seed_ps_strings)
{
    (void)utest_fixture;
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at("$s = 'a\\''b'\n", BRD_LANG_PS, 10, 11, 10));
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at("$s = \"a`\"bc\"\n", BRD_LANG_PS, 8, 11, 8));
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at("$s = \"a`\"bc\"\n", BRD_LANG_PS, 9, 12, 9));
}

/* Multi-line strings live in the cross-row state: C# verbatim (@"...")
 * and PowerShell here-strings (@"..."@/@'...'@). A body slice is STRING
 * until the closing mark at column 0 clears the state. */
UTEST_F(DocFixture, slice_seed_multiline_strings)
{
    (void)utest_fixture;
    const char *cs = "var s = @\"ab\ncd\"\"ef\";\nvar x = 1;\n";
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at_row(cs, BRD_LANG_CS, 0, 10, 12, 10));
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at_row(cs, BRD_LANG_CS, 1, 1, 7, 1));
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at_row(cs, BRD_LANG_CS, 1, 1, 7, 5));
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at_row(cs, BRD_LANG_CS, 1, 1, 8, 5));
    EXPECT_EQ(BRD_LEX_K_PLAIN,
              slice_kind_at_row(cs, BRD_LANG_CS, 1, 1, 8, 7));
    EXPECT_EQ(BRD_LEX_K_PLAIN,
              slice_kind_at_row(cs, BRD_LANG_CS, 1, 7, 8, 7));
    EXPECT_EQ(BRD_LEX_K_PLAIN,
              slice_kind_at_row(cs, BRD_LANG_CS, 2, 1, 4, 1));

    const char *ps = "$s = @\"\nbody # x\n\"@\n$y = 1\n";
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at_row(ps, BRD_LANG_PS, 1, 1, 6, 1));
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at_row(ps, BRD_LANG_PS, 1, 1, 6, 5));
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at_row(ps, BRD_LANG_PS, 2, 1, 2, 1));
    EXPECT_EQ(BRD_LEX_K_PLAIN,
              slice_kind_at_row(ps, BRD_LANG_PS, 3, 1, 4, 1));

    const char *psq = "$s = @'\nbody\n'@\n";
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at_row(psq, BRD_LANG_PS, 1, 1, 3, 1));

    /* Only the mark at column 0 closes the here-string. */
    const char *mid = "$s = @\"\nbody \"@ x\nx\n";
    EXPECT_EQ(BRD_LEX_K_STRING,
              slice_kind_at_row(mid, BRD_LANG_PS, 1, 6, 8, 6));
}

/* A backward jump inside a mega-line resumes from the 64 KB checkpoint
 * grid (not from byte 0), and the grid survives jumps both ways. */
UTEST_F(DocFixture, slice_seed_backward_jump_uses_checkpoints)
{
    enum { A = 100000, SP = 50000, CM = 50000 };
    size_t n = 1u + A + 1u + SP + 2u + CM;
    char *text = (char *)malloc(n + 2);
    ASSERT_TRUE(text != NULL);
    size_t at = 0;
    text[at++] = '"';
    memset(text + at, 'a', A); at += A;
    text[at++] = '"';
    memset(text + at, ' ', SP); at += SP;
    text[at++] = '/';
    text[at++] = '/';
    memset(text + at, 'b', CM); at += CM;
    text[at] = 0;
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_JS));
    free(text);
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    int count;

    count = brd_lex_line(doc, 0, 199000, 199010, &spans, &tier);
    EXPECT_EQ(BRD_LEX_K_COMMENT, spans_kind(spans, count, 199000));

    count = brd_lex_line(doc, 0, 70000, 70010, &spans, &tier);
    EXPECT_EQ(BRD_LEX_K_STRING, spans_kind(spans, count, 70000));
    EXPECT_LT(brd_lex_debug_slice_replay(doc), 10000u);

    count = brd_lex_line(doc, 0, 40000, 40010, &spans, &tier);
    EXPECT_EQ(BRD_LEX_K_STRING, spans_kind(spans, count, 40000));
    EXPECT_LT(brd_lex_debug_slice_replay(doc), 50000u);

    count = brd_lex_line(doc, 0, 100000, 100010, &spans, &tier);
    EXPECT_EQ(BRD_LEX_K_STRING, spans_kind(spans, count, 100000));
    EXPECT_LT(brd_lex_debug_slice_replay(doc), 40000u);
}

/* The bracket filter asks for a byte in a mega-line tail: the 32 KB block
 * around the query is seeded from the checkpoint grid and classified by
 * the same scanner, so string/comment brackets stop looking plain. */
UTEST_F(DocFixture, span_kind_mega_line_tail)
{
    enum { A = 100000, C = 100000, D = 1000 };
    size_t cap = (size_t)A + C + D + 32u;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t at = 0;
    text[at++] = '"';
    memset(text + at, 'a', A); at += A;
    text[at++] = '"';
    text[at++] = ' ';
    text[at++] = '(';          /* 100003: code in the tail */
    text[at++] = '"';
    memset(text + at, 'c', C); at += C;
    text[at++] = '(';          /* 200005: inside the second string */
    text[at++] = '"';
    text[at++] = ' ';
    text[at++] = '/';
    text[at++] = '/';
    text[at++] = '(';          /* 200010: inside the line comment */
    memset(text + at, 'd', D); at += D;
    text[at] = 0;
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_JS));
    free(text);
    BrdDoc *doc = utest_fixture->doc;

    uint8_t kind = 0xFF;
    ASSERT_TRUE(brd_lex_span_kind_best(doc, 0, 100003, &kind));
    EXPECT_EQ(BRD_LEX_K_PLAIN, kind);
    ASSERT_TRUE(brd_lex_span_kind_best(doc, 0, 200005, &kind));
    EXPECT_EQ(BRD_LEX_K_STRING, kind);
    ASSERT_TRUE(brd_lex_span_kind_best(doc, 0, 200010, &kind));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind);
}

static bool view_matches_exact(BrdDoc *doc)
{
    enum { CAP = 1024 };
    static BrdLexSpan sv[CAP], se[CAP];
    for (int r = 0; r < doc->line_count; r++) {
        uint32_t len = brd_doc_line_len(doc, r);
        const BrdLexSpan *pv = NULL, *pe = NULL;
        BrdLexTier tv = BRD_LEX_TIER_NONE;
        int nv = brd_lex_line_view(doc, r, 0, len, &pv, &tv);
        int ne = brd_lex_line(doc, r, 0, len, &pe, NULL);
        if (tv != BRD_LEX_TIER_A || nv != ne) {
            printf("view row %d tier %d count %d/%d\n", r, (int)tv, nv, ne);
            return false;
        }
        if (nv > CAP) nv = CAP;
        if (nv > 0 && pv) memcpy(sv, pv, sizeof(*sv) * (size_t)nv);
        if (nv > 0 && pe) memcpy(se, pe, sizeof(*se) * (size_t)nv);
        for (int i = 0; i < nv; i++)
            if (sv[i].start != se[i].start || sv[i].end != se[i].end
                || sv[i].kind != se[i].kind) {
                printf("view row %d span %d: %u-%u:%u vs %u-%u:%u\n", r, i,
                       sv[i].start, sv[i].end, sv[i].kind,
                       se[i].start, se[i].end, se[i].kind);
                return false;
            }
    }
    return true;
}

UTEST_F(DocFixture, cpp_delete_tilde_keeps_spans)
{
    static const char text[] =
        "void con2_set_name(void)\n"
        "{\n"
        " TConName *cn;\n"
        " int v;\n"
        " char *t;\n"
        "\n"
        " t=Str_Form(NULL,\"\");\n"
        " cn=Con_PrefName_To_Ptr(&Con2_Global,nam,0);\n"
        " if(cn)\n"
        "  {\n"
        "   v=cn->get_int(cn,&t,0);\n"
        "   Con2_Reset_Name(cn,CN_INT);\n"
        "   if(cn->status&CN_MALLOC_NAME)\n"
        "    {\n"
        "     chk_free(cn->name);\n"
        "     cn->status&=~CN_MALLOC_NAME;\n"
        "     cn->name=nam;\n"
        "    }\n"
        "   t=NULL;\n"
        "  }\n"
        " else\n"
        "  cn=Con2_Add_Name(nam,CN_INT);\n"
        "}\n";
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_CPP));
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_fwd(doc, 15, 17, 1, &ei));
    check_against_fresh(utest_result, doc, BRD_LANG_CPP);
    ASSERT_TRUE(view_matches_exact(doc));
}

UTEST_F(DocFixture, republish_evicted_row)
{
    enum { ROWS = 1200 };
    char *text = (char *)malloc((size_t)ROWS * 8 + 1);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    for (int i = 0; i < ROWS; i++)
        off += (size_t)snprintf(text + off, (size_t)ROWS * 8 + 1 - off,
                                "k%d=1\n", i);
    text[off] = 0;
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_INI));
    free(text);
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));
    ASSERT_EQ((uint32_t)doc->line_count, brd_lex_valid_to(doc));
    ASSERT_FALSE(brd_lex_row_spans_ready(doc, 0));

    EXPECT_EQ(1, brd_lex_republish_rows(doc, 0, 0, 1));
    ASSERT_TRUE(brd_lex_row_spans_ready(doc, 0));

    uint32_t len = brd_doc_line_len(doc, 0);
    const BrdLexSpan *view = NULL, *exact = NULL;
    BrdLexTier tv = BRD_LEX_TIER_NONE;
    int nv = brd_lex_line_view(doc, 0, 0, len, &view, &tv);
    int ne = brd_lex_line(doc, 0, 0, len, &exact, NULL);
    ASSERT_EQ(BRD_LEX_TIER_A, tv);
    ASSERT_EQ(ne, nv);
    for (int i = 0; i < nv; i++) {
        ASSERT_EQ(exact[i].start, view[i].start);
        ASSERT_EQ(exact[i].end, view[i].end);
        ASSERT_EQ(exact[i].kind, view[i].kind);
    }
}

UTEST_F(DocFixture, span_gen_tracks_publish)
{
    ASSERT_TRUE(open_text(utest_fixture, "a=1\nb=2\nc=3\n", BRD_LANG_INI));
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));
    uint32_t g0 = brd_lex_row_span_gen(doc, 0);
    uint32_t g1 = brd_lex_row_span_gen(doc, 1);
    uint32_t g2 = brd_lex_row_span_gen(doc, 2);
    ASSERT_TRUE(g0 > 0 && g1 > 0 && g2 > 0);
    ASSERT_TRUE(g0 != g1 && g1 != g2);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_fwd(doc, 1, 0, 1, &ei));
    EXPECT_EQ(g0, brd_lex_row_span_gen(doc, 0));
    EXPECT_EQ(0u, brd_lex_row_span_gen(doc, 1));
    /* Row 2 text did not change: its published spans keep painting (and the
     * paint cache keeps its entry) until the scan confirms the row. */
    EXPECT_EQ(g2, brd_lex_row_span_gen(doc, 2));

    ASSERT_TRUE(scan_all(doc));
    EXPECT_EQ(g0, brd_lex_row_span_gen(doc, 0));
    uint32_t n1 = brd_lex_row_span_gen(doc, 1);
    ASSERT_TRUE(n1 > 0);
    ASSERT_TRUE(n1 != g1);
    /* Convergence proved row 2 unchanged: its publish generation survives. */
    EXPECT_EQ(g2, brd_lex_row_span_gen(doc, 2));
}

/* An in-line edit above a row leaves that row's text intact: its published
 * spans keep painting (same generation, tier A) until the scan confirms the
 * row, and the edited row itself falls back to tier B. */
UTEST_F(DocFixture, old_spans_paint_until_scan_confirms)
{
    ASSERT_TRUE(open_text(utest_fixture, "int a;\nint b;\n", BRD_LANG_CPP));
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));
    uint32_t g1 = brd_lex_row_span_gen(doc, 1);
    ASSERT_TRUE(g1 > 0);

    uint32_t len = brd_doc_line_len(doc, 1);
    const BrdLexSpan *before = NULL;
    BrdLexTier tb = BRD_LEX_TIER_NONE;
    int nb = brd_lex_line_view(doc, 1, 0, len, &before, &tb);
    ASSERT_EQ(BRD_LEX_TIER_A, tb);
    enum { CAP = 64 };
    BrdLexSpan old[CAP];
    ASSERT_TRUE(nb <= CAP);
    if (nb) memcpy(old, before, sizeof(*old) * (size_t)nb);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"/*", 2,
                                     &ei, &nr, &nc));
    EXPECT_EQ(0u, brd_lex_row_span_gen(doc, 0));
    EXPECT_EQ(g1, brd_lex_row_span_gen(doc, 1));

    const BrdLexSpan *after = NULL;
    BrdLexTier ta = BRD_LEX_TIER_NONE;
    int na = brd_lex_line_view(doc, 1, 0, len, &after, &ta);
    EXPECT_EQ(BRD_LEX_TIER_A, ta);
    EXPECT_EQ(nb, na);
    for (int i = 0; i < na; i++) {
        EXPECT_EQ(old[i].start, after[i].start);
        EXPECT_EQ(old[i].end, after[i].end);
        EXPECT_EQ(old[i].kind, after[i].kind);
    }

    /* The scan sees the opened comment and republishes the row. */
    ASSERT_TRUE(scan_all(doc));
    uint32_t n1 = brd_lex_row_span_gen(doc, 1);
    ASSERT_TRUE(n1 > 0 && n1 != g1);
    int nc2 = brd_lex_line_view(doc, 1, 0, len, &after, &ta);
    ASSERT_EQ(BRD_LEX_TIER_A, ta);
    ASSERT_TRUE(nc2 > 0);
    EXPECT_NE(BRD_LEX_K_PLAIN, after[0].kind);
}

/* A line-count change renumbers the rows below the edit: their old spans
 * belong to different text and must not be served by the paint path. */
UTEST_F(DocFixture, line_shift_does_not_serve_old_spans)
{
    ASSERT_TRUE(open_text(utest_fixture, "a=1\nb=2\nc=3\n", BRD_LANG_INI));
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(scan_all(doc));
    uint32_t len = brd_doc_line_len(doc, 2);
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    ASSERT_TRUE(brd_lex_line_view(doc, 2, 0, len, &spans, &tier));
    ASSERT_EQ(BRD_LEX_TIER_A, tier);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    int lines = doc->line_count;
    ASSERT_TRUE(brd_doc_enter(doc, 0, 0, &ei, &nr, &nc));
    ASSERT_EQ(lines + 1, doc->line_count);
    for (int r = 0; r < doc->line_count; r++) {
        if (brd_doc_line_len(doc, r) > BRD_LEX_LINE_MAX) continue;
        EXPECT_EQ(0u, brd_lex_row_span_gen(doc, r));
        if (r == 2) {
            uint32_t len2 = brd_doc_line_len(doc, 2);
            int n2 = brd_lex_line_view(doc, 2, 0, len2, &spans, &tier);
            EXPECT_EQ(BRD_LEX_TIER_B, tier);
            (void)n2;
        }
    }
}

UTEST_F(DocFixture, pin_keeps_viewport_rows)
{
    enum { ROWS = 1200 };
    char *text = (char *)malloc((size_t)ROWS * 8 + 1);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    for (int i = 0; i < ROWS; i++)
        off += (size_t)snprintf(text + off, (size_t)ROWS * 8 + 1 - off,
                                "k%d=1\n", i);
    text[off] = 0;
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_INI));
    free(text);
    BrdDoc *doc = utest_fixture->doc;
    brd_lex_pin_rows(doc, 10, 19);
    ASSERT_TRUE(scan_all(doc));

    for (int r = 10; r < 20; r++)
        ASSERT_TRUE(brd_lex_row_spans_ready(doc, r));
    ASSERT_FALSE(brd_lex_row_spans_ready(doc, 0));
}

/* Two split panes pin two distant bands: the full sweep must not evict
 * either band even where its rows collide with their slots (rows 1034-1043
 * map to the same slots as 10-19). */
UTEST_F(DocFixture, pin_two_ranges_protect_both)
{
    enum { ROWS = 2200 };
    char *text = (char *)malloc((size_t)ROWS * 8 + 1);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    for (int i = 0; i < ROWS; i++)
        off += (size_t)snprintf(text + off, (size_t)ROWS * 8 + 1 - off,
                                "k%d=1\n", i);
    text[off] = 0;
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_INI));
    free(text);
    BrdDoc *doc = utest_fixture->doc;
    brd_lex_pin_rows_for(doc, 7, 10, 19);
    brd_lex_pin_rows_for(doc, 9, 1100, 1119);
    ASSERT_TRUE(scan_all(doc));

    for (int r = 10; r < 20; r++)
        ASSERT_TRUE(brd_lex_row_spans_ready(doc, r));
    for (int r = 1100; r < 1120; r++)
        ASSERT_TRUE(brd_lex_row_spans_ready(doc, r));
    /* The sweep rows colliding with the pinned slots were skipped. */
    for (int r = 1034; r < 1044; r++)
        EXPECT_FALSE(brd_lex_row_spans_ready(doc, r));
    EXPECT_FALSE(brd_lex_row_spans_ready(doc, 0));
}

/* Clearing a pin returns its rows to normal eviction; the other owner's
 * band stays protected. */
UTEST_F(DocFixture, pin_clear_restores_eviction)
{
    enum { ROWS = 2200 };
    char *text = (char *)malloc((size_t)ROWS * 8 + 1);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    for (int i = 0; i < ROWS; i++)
        off += (size_t)snprintf(text + off, (size_t)ROWS * 8 + 1 - off,
                                "k%d=1\n", i);
    text[off] = 0;
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_INI));
    free(text);
    BrdDoc *doc = utest_fixture->doc;
    brd_lex_pin_rows_for(doc, 7, 10, 19);
    brd_lex_pin_rows_for(doc, 9, 1100, 1119);
    ASSERT_TRUE(scan_all(doc));

    brd_lex_pin_clear(doc, 9);
    /* Rows 76-95 republished into the slots of the unpinned band evict it. */
    ASSERT_TRUE(brd_lex_republish_rows(doc, 76, 95, 32) > 0);
    EXPECT_FALSE(brd_lex_row_spans_ready(doc, 1100));
    EXPECT_FALSE(brd_lex_row_spans_ready(doc, 1118));
    /* Publishing rows colliding with the still-pinned band is refused:
     * republish runs the VM, but the store keeps the pinned spans. */
    (void)brd_lex_republish_rows(doc, 1034, 1043, 16);
    for (int r = 1034; r < 1044; r++)
        EXPECT_FALSE(brd_lex_row_spans_ready(doc, r));
    for (int r = 10; r < 20; r++)
        EXPECT_TRUE(brd_lex_row_spans_ready(doc, r));
}

/* More live owners than slots: the least recently pinned owner loses its
 * band, not whichever owner happens to sit in slot 0. */
UTEST_F(DocFixture, pin_fifth_owner_evicts_oldest)
{
    enum { ROWS = 3000 };
    char *text = (char *)malloc((size_t)ROWS * 8 + 1);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    for (int i = 0; i < ROWS; i++)
        off += (size_t)snprintf(text + off, (size_t)ROWS * 8 + 1 - off,
                                "k%d=1\n", i);
    text[off] = 0;
    ASSERT_TRUE(open_text(utest_fixture, text, BRD_LANG_INI));
    free(text);
    BrdDoc *doc = utest_fixture->doc;
    brd_lex_pin_rows_for(doc, 0, 10, 19);
    brd_lex_pin_rows_for(doc, 1, 300, 309);
    brd_lex_pin_rows_for(doc, 2, 600, 609);
    brd_lex_pin_rows_for(doc, 3, 900, 909);
    brd_lex_pin_rows_for(doc, 4, 1200, 1209);
    brd_lex_pin_rows_for(doc, 0, 10, 19);

    ASSERT_TRUE(scan_all(doc));
    ASSERT_FALSE(brd_lex_scan_failed(doc));
    ASSERT_TRUE(brd_lex_valid_to(doc) >= (uint32_t)ROWS);
    EXPECT_FALSE(brd_lex_row_spans_ready(doc, 300));
    EXPECT_FALSE(brd_lex_row_spans_ready(doc, 309));
    EXPECT_TRUE(brd_lex_row_spans_ready(doc, 10));
    EXPECT_TRUE(brd_lex_row_spans_ready(doc, 19));
    EXPECT_TRUE(brd_lex_row_spans_ready(doc, 600));
    EXPECT_TRUE(brd_lex_row_spans_ready(doc, 900));
    EXPECT_TRUE(brd_lex_row_spans_ready(doc, 1200));
    EXPECT_TRUE(brd_lex_row_spans_ready(doc, 1209));
}

/* A line-buffer allocation failure is transient: the next content change
 * retries the scan instead of leaving tier A off for the document. */
UTEST_F(DocFixture, a_oom_retry_after_edit)
{
    ASSERT_TRUE(open_text(utest_fixture, "k1=1\nk2=2\n", BRD_LANG_INI));
    BrdDoc *doc = utest_fixture->doc;
    brd_lex_debug_fail_a_buf(true);
    (void)brd_lex_scan_to(doc, -1, UINT32_MAX);
    brd_lex_debug_fail_a_buf(false);
    ASSERT_TRUE(brd_lex_scan_failed(doc));
    ASSERT_FALSE(brd_lex_scan_pending(doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_cp(doc, 0, 0, 'x', &ei, &nr, &nc));
    ASSERT_FALSE(brd_lex_scan_failed(doc));
    ASSERT_TRUE(brd_lex_scan_pending(doc));
    ASSERT_TRUE(scan_all(doc));
    ASSERT_FALSE(brd_lex_scan_failed(doc));
    ASSERT_TRUE(brd_lex_row_spans_ready(doc, 0));
    ASSERT_EQ((uint32_t)doc->line_count, brd_lex_valid_to(doc));
}

/* `@(*)` is an event control, not an attribute: the negative lookbehind
 * `(?<!@[ \t\r\n]?)` has a zero-repetition alternative, so the attribute
 * rule must not start on the `(*` and swallow the block body. */
UTEST_F(DocFixture, systemverilog_event_control_is_not_attribute)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "always @(*) begin\n"
                          "  q = d;\n"
                          "end\n"
                          "always @ (*) begin\n"
                          "  e = f;\n"
                          "end\n"
                          "(* keep *) wire k;\n",
                          BRD_LANG_SYSTEMVERILOG));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 2, &kind));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 6, &kind));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 4, 2, &kind));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 4, 6, &kind));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 6, 3, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
}

UTEST_F(DocFixture, systemverilog_sva_and_modern_keywords)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "assert property (@(posedge clk) a |-> b);\n"
                          "assert (x == 1);\n"
                          "checker c1; endchecker\n"
                          "let max_w = 8;\n"
                          "accept_on (a) b;\n"
                          "pkg::func(x);\n"
                          "obj.method(y);\n"
                          "  lbl: assert property (p);\n",
                          BRD_LANG_SYSTEMVERILOG));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 7, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 2, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 3, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 4, 0, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 5, 5, &kind));
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 6, 4, &kind));
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 7, 2, &kind));
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 7, 7, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
}

UTEST_F(DocFixture, systemverilog_inline_instance_and_import)
{
    ASSERT_TRUE(open_text(utest_fixture,
                          "if (GEN) my_mod #(.W(8)) u_inst (.a(din));\n"
                          "module imported import pkg::*; #(parameter int W = 16) (input logic clk);\n"
                          "endmodule\n"
                          "module imported_no_ports import pkg::*;\n"
                          "endmodule\n",
                          BRD_LANG_SYSTEMVERILOG));
    BrdDoc *doc = utest_fixture->doc;
    uint8_t kind = 0xFF;
    ASSERT_TRUE(scan_all(doc));

    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 9, &kind));
    EXPECT_EQ(BRD_LEX_K_TYPE, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 0, 25, &kind));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 16, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 23, &kind));
    EXPECT_EQ(BRD_LEX_K_TYPE, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 1, 26, &kind));
    EXPECT_EQ(BRD_LEX_K_OPERATOR, kind);
    ASSERT_TRUE(brd_lex_span_kind_at(doc, 3, 25, &kind));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind);
}

UTEST_MAIN();
