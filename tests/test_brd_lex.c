/*
 * tests/test_brd_lex.c — tier-B lexer.
 *
 * Covers extension mapping, token kinds on representative lines, cross
 * line state (block comments, MD fences), the neutral fallback for far
 * jumps, the span cache and its content/language invalidation, and the
 * pad invariant (tier B must never touch BrdLine.pad).
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/lex/brd_lang.h"
#include "core/lex/brd_lex.h"
#include "core/lex/brd_lex_vm.h"
#include "test_vmem.h"
#include <stdlib.h>
#include <string.h>

struct LexFixture { FloPool *pool; BrdDoc *doc; BrdFile *file; };

UTEST_F_SETUP(LexFixture)
{
    utest_fixture->pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
    utest_fixture->doc = NULL;
    utest_fixture->file = NULL;
}

UTEST_F_TEARDOWN(LexFixture)
{
    (void)utest_result;
    /* before the asserts: a failed case must not leave the differential
     * toggles off for the rest of the binary */
#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
    brd_lex_vm_debug_set_rev(true);
    brd_lex_vm_debug_set_ws_run(true);
#endif
    if (utest_fixture->doc) brd_doc_close(utest_fixture->doc);
    if (utest_fixture->file) brd_file_close(utest_fixture->file);
    size_t live = 0, bytes = 0;
    flo_live_state(utest_fixture->pool, &live, &bytes);
    ASSERT_EQ(0u, live);
    ASSERT_EQ(0u, bytes);
    flo_self_test(utest_fixture->pool, false);
    flo_pool_destroy(utest_fixture->pool);
}

/* ── helpers ──────────────────────────────────────────────────────────── */

static bool open_text(struct LexFixture *fx, const char *text, size_t len,
                      BrdLang lang)
{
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
    return brd_lex_attach(d, lang);
}

static bool open_cstr(struct LexFixture *fx, const char *text, BrdLang lang)
{
    return open_text(fx, text, strlen(text), lang);
}

static void close_open(struct LexFixture *fx)
{
    if (fx->doc) brd_doc_close(fx->doc);
    if (fx->file) brd_file_close(fx->file);
    fx->doc = NULL;
    fx->file = NULL;
}

static int lex_row(BrdDoc *doc, int row, uint32_t start, uint32_t end,
                   const BrdLexSpan **out, BrdLexTier *tier)
{
    return brd_lex_line(doc, row, start, end, out, tier);
}

static int lex_whole(BrdDoc *doc, int row, const BrdLexSpan **out)
{
    uint32_t len = brd_doc_line_len(doc, row);
    return brd_lex_line(doc, row, 0, len, out, NULL);
}

/* Paint path: never triggers the tier-A scan, so the spans are tier B. */
static int lex_whole_view(BrdDoc *doc, int row, const BrdLexSpan **out)
{
    uint32_t len = brd_doc_line_len(doc, row);
    return brd_lex_line_view(doc, row, 0, len, out, NULL);
}

static int kind_at(const BrdLexSpan *spans, int count, uint32_t off)
{
    int kind = 0;
    for (int i = 0; i < count; i++)
        if (off >= spans[i].start && off < spans[i].end)
            kind = (int)spans[i].kind;
    return kind;
}

/* Fresh doc in the same pool; returns the span count of line 0 or -1. */
static int lex_sample(FloPool *pool, const char *text, BrdLang lang)
{
    size_t len = strlen(text);
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) return -1;
    memcpy(buf, text, len);
    buf[len] = 0;
    buf[len + 1] = 0;

    BrdFile *f = brd_file_from_mem(buf, len);
    if (!f) return -1;
    BrdDoc *d = brd_doc_from_file(f, pool);
    if (!d) {
        brd_file_close(f);
        return -1;
    }
    brd_cells_recompute_max(d);
    if (!brd_lex_attach(d, lang)) {
        brd_doc_close(d);
        brd_file_close(f);
        return -1;
    }
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(d, 0, &spans);
    brd_doc_close(d);
    brd_file_close(f);
    return n;
}

/* ══════════════════════════════════════════════════════════════════════
 * Tests
 * ══════════════════════════════════════════════════════════════════════ */

UTEST(lex, lang_from_path)
{
    EXPECT_EQ(BRD_LANG_JSON, brd_lang_from_path("a.json"));
    EXPECT_EQ(BRD_LANG_JSON, brd_lang_from_path("A.JSON"));
    EXPECT_EQ(BRD_LANG_JS,   brd_lang_from_path("C:\\tmp\\app.JS"));
    EXPECT_EQ(BRD_LANG_JS,   brd_lang_from_path("dir/x.mjs"));
    EXPECT_EQ(BRD_LANG_TS,   brd_lang_from_path("x.ts"));
    EXPECT_EQ(BRD_LANG_TS,   brd_lang_from_path("x.tsx"));
    EXPECT_EQ(BRD_LANG_CSS,  brd_lang_from_path("x.css"));
    EXPECT_EQ(BRD_LANG_MD,   brd_lang_from_path("README.md"));
    EXPECT_EQ(BRD_LANG_CS,   brd_lang_from_path("x.cs"));
    EXPECT_EQ(BRD_LANG_PS,   brd_lang_from_path("x.ps1"));
    EXPECT_EQ(BRD_LANG_HTML, brd_lang_from_path("x.html"));
    EXPECT_EQ(BRD_LANG_XML,  brd_lang_from_path("x.xml"));
    EXPECT_EQ(BRD_LANG_INI,  brd_lang_from_path("x.ini"));
    EXPECT_EQ(BRD_LANG_INI,  brd_lang_from_path("x.conf"));
    EXPECT_EQ(BRD_LANG_BAT,  brd_lang_from_path("x.bat"));
    EXPECT_EQ(BRD_LANG_BAT,  brd_lang_from_path("x.cmd"));
    EXPECT_EQ(BRD_LANG_CSV,  brd_lang_from_path("x.csv"));
    EXPECT_EQ(BRD_LANG_SCSV, brd_lang_from_path("x.scsv"));
    EXPECT_EQ(BRD_LANG_TSV,  brd_lang_from_path("x.tsv"));
    EXPECT_EQ(BRD_LANG_TSV,  brd_lang_from_path("x.tab"));
    EXPECT_EQ(BRD_LANG_PHP,  brd_lang_from_path("x.php"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("x.yaml"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("a.YML"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("Assets/scene.unity"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("Assets/x.prefab"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("Assets/x.asset"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("Assets/x.meta"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("script.cs.meta"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("x.mat"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("x.anim"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("x.controller"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("x.overrideController"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("x.physicMaterial"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("x.physicsMaterial2D"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("x.guiskin"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("x.fontsettings"));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_from_path("x.spriteatlas"));
    EXPECT_EQ(BRD_LANG_JSON, brd_lang_from_path("x.asmdef"));
    EXPECT_EQ(BRD_LANG_JSON, brd_lang_from_path("x.asmref"));
    EXPECT_EQ(BRD_LANG_JSON, brd_lang_from_path("x.shadergraph"));
    EXPECT_EQ(BRD_LANG_JSON, brd_lang_from_path("x.shadersubgraph"));
    EXPECT_EQ(BRD_LANG_SHADERLAB, brd_lang_from_path("x.shader"));
    EXPECT_EQ(BRD_LANG_SHADERLAB, brd_lang_from_path("Assets/S.shader"));
    EXPECT_EQ(BRD_LANG_HLSL, brd_lang_from_path("x.hlsl"));
    EXPECT_EQ(BRD_LANG_HLSL, brd_lang_from_path("x.hlsli"));
    EXPECT_EQ(BRD_LANG_HLSL, brd_lang_from_path("x.fx"));
    EXPECT_EQ(BRD_LANG_HLSL, brd_lang_from_path("x.fxh"));
    EXPECT_EQ(BRD_LANG_HLSL, brd_lang_from_path("x.vsh"));
    EXPECT_EQ(BRD_LANG_HLSL, brd_lang_from_path("x.psh"));
    EXPECT_EQ(BRD_LANG_HLSL, brd_lang_from_path("x.cginc"));
    EXPECT_EQ(BRD_LANG_HLSL, brd_lang_from_path("x.compute"));
    EXPECT_EQ(BRD_LANG_HAXE, brd_lang_from_path("x.hx"));
    EXPECT_EQ(BRD_LANG_HAXE, brd_lang_from_path("Source/Main.HX"));
    EXPECT_EQ(BRD_LANG_AS3, brd_lang_from_path("x.as"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.c"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("Source/Main.C"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.i"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.cpp"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.cppm"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.cc"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.ccm"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.cxx"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.cxxm"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.c++"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.c++m"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.hpp"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.hh"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.hxx"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.h++"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.h"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.ii"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.ino"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.inl"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.ipp"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.ixx"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.mpp"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.mxx"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.tpp"));
    EXPECT_EQ(BRD_LANG_CPP, brd_lang_from_path("x.txx"));
    EXPECT_EQ(BRD_LANG_PYTHON, brd_lang_from_path("x.py"));
    EXPECT_EQ(BRD_LANG_PYTHON, brd_lang_from_path("x.PY"));
    EXPECT_EQ(BRD_LANG_PYTHON, brd_lang_from_path("x.pyw"));
    EXPECT_EQ(BRD_LANG_PYTHON, brd_lang_from_path("x.pyi"));
    EXPECT_EQ(BRD_LANG_PYTHON, brd_lang_from_path("dir/SConstruct"));
    EXPECT_EQ(BRD_LANG_PYTHON, brd_lang_from_path("SConscript"));
    EXPECT_EQ(BRD_LANG_REG,   brd_lang_from_path("tweak.reg"));
    EXPECT_EQ(BRD_LANG_REG,   brd_lang_from_path("dir/TWEAK.REG"));
    EXPECT_EQ(BRD_LANG_CMAKE, brd_lang_from_path("x.cmake"));
    EXPECT_EQ(BRD_LANG_CMAKE, brd_lang_from_path("dir/CMakeLists.txt"));
    EXPECT_EQ(BRD_LANG_CMAKE, brd_lang_from_path("cmakelists.TXT"));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_from_path("deploy.sh"));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_from_path("Script.SH"));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_from_path("x.bash"));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_from_path("x.zsh"));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_from_path("x.ksh"));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_from_path("dir/.bashrc"));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_from_path(".zshrc"));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_from_path(".profile"));
    EXPECT_EQ(BRD_LANG_GIT_COMMIT, brd_lang_from_path("COMMIT_EDITMSG"));
    EXPECT_EQ(BRD_LANG_GIT_COMMIT, brd_lang_from_path("dir/MERGE_MSG"));
    EXPECT_EQ(BRD_LANG_GIT_REBASE, brd_lang_from_path("git-rebase-todo"));
    EXPECT_EQ(BRD_LANG_DOCKER, brd_lang_from_path("Dockerfile"));
    EXPECT_EQ(BRD_LANG_MAKE, brd_lang_from_path("Makefile"));
    EXPECT_EQ(BRD_LANG_MAKE, brd_lang_from_path("GNUmakefile"));
    EXPECT_EQ(BRD_LANG_SWIFT, brd_lang_from_path("App.swift"));
    EXPECT_EQ(BRD_LANG_SWIFT, brd_lang_from_path("dir/Model.SWIFT"));
    EXPECT_EQ(BRD_LANG_DIFF, brd_lang_from_path("x.diff"));
    EXPECT_EQ(BRD_LANG_DIFF, brd_lang_from_path("PATCH.PATCH"));
    EXPECT_EQ(BRD_LANG_DOCKER, brd_lang_from_path("svc.dockerfile"));
    EXPECT_EQ(BRD_LANG_MAKE, brd_lang_from_path("x.mk"));
    EXPECT_EQ(BRD_LANG_MAKE, brd_lang_from_path("x.MAK"));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_from_path(".bash_profile"));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_from_path(".zshenv"));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_from_path(".zprofile"));
    EXPECT_EQ(BRD_LANG_INI,  brd_lang_from_path("my.cnf"));
    EXPECT_EQ(BRD_LANG_INI,  brd_lang_from_path("app.desktop"));
    EXPECT_EQ(BRD_LANG_INI,  brd_lang_from_path(".gitconfig"));
    EXPECT_EQ(BRD_LANG_INI,  brd_lang_from_path(".npmrc"));
    EXPECT_EQ(BRD_LANG_NGINX, brd_lang_from_path("nginx.conf"));
    EXPECT_EQ(BRD_LANG_NGINX, brd_lang_from_path("/etc/nginx/nginx.conf"));
    EXPECT_EQ(BRD_LANG_NGINX,
              brd_lang_from_path("/etc/nginx/sites-available/default"));
    EXPECT_EQ(BRD_LANG_NGINX, brd_lang_from_path("/etc/nginx/conf.d/app.conf"));
    EXPECT_EQ(BRD_LANG_NGINX, brd_lang_from_path("deploy/nginx/site.conf"));
    EXPECT_EQ(BRD_LANG_NGINX, brd_lang_from_path("C:\\nginx\\conf\\app.conf"));
    EXPECT_EQ(BRD_LANG_APACHE, brd_lang_from_path("httpd.conf"));
    EXPECT_EQ(BRD_LANG_APACHE, brd_lang_from_path("dir/apache2.conf"));
    EXPECT_EQ(BRD_LANG_APACHE, brd_lang_from_path("dir/.htaccess"));
    EXPECT_EQ(BRD_LANG_APACHE,
              brd_lang_from_path("/etc/apache2/sites-available/000-default.conf"));
    EXPECT_EQ(BRD_LANG_APACHE, brd_lang_from_path("/etc/httpd/conf.d/ssl.conf"));
    EXPECT_EQ(BRD_LANG_APACHE,
              brd_lang_from_path("C:\\Apache24\\conf\\extra\\httpd-ssl.conf"));
    EXPECT_EQ(BRD_LANG_SAMBA, brd_lang_from_path("smb.conf"));
    EXPECT_EQ(BRD_LANG_SAMBA, brd_lang_from_path("/etc/samba/smb.conf"));
    EXPECT_EQ(BRD_LANG_SYSTEMD,
              brd_lang_from_path("/etc/systemd/system/app.service"));
    EXPECT_EQ(BRD_LANG_SYSTEMD,
              brd_lang_from_path("/home/u/.config/systemd/user/x.timer"));
    EXPECT_EQ(BRD_LANG_SYSTEMD, brd_lang_from_path("x.socket"));
    EXPECT_EQ(BRD_LANG_SYSTEMD, brd_lang_from_path("systemd/app.mount"));
    EXPECT_EQ(BRD_LANG_SSH, brd_lang_from_path("/etc/ssh/sshd_config"));
    EXPECT_EQ(BRD_LANG_SSH, brd_lang_from_path("ssh_config"));
    EXPECT_EQ(BRD_LANG_SSH, brd_lang_from_path("/home/u/.ssh/config"));
    EXPECT_EQ(BRD_LANG_SSH,
              brd_lang_from_path("/etc/ssh/sshd_config.d/10-x.conf"));
    EXPECT_EQ(BRD_LANG_INI, brd_lang_from_path("mynginx/site.conf"));
    EXPECT_EQ(BRD_LANG_HTML, brd_lang_from_path("/etc/nginx/html/index.html"));
    EXPECT_EQ(BRD_LANG_CSV, brd_lang_from_path("/etc/nginx/x.csv"));
    EXPECT_EQ(BRD_LANG_SYSTEMVERILOG, brd_lang_from_path("x.sv"));
    EXPECT_EQ(BRD_LANG_SYSTEMVERILOG, brd_lang_from_path("x.SVH"));
    EXPECT_EQ(BRD_LANG_SYSTEMVERILOG, brd_lang_from_path("x.v"));
    EXPECT_EQ(BRD_LANG_SYSTEMVERILOG, brd_lang_from_path("dir/x.vh"));
    EXPECT_EQ(BRD_LANG_TCL, brd_lang_from_path("x.tcl"));
    EXPECT_EQ(BRD_LANG_TCL, brd_lang_from_path("x.TK"));
    EXPECT_EQ(BRD_LANG_TCL, brd_lang_from_path("x.tm"));
    EXPECT_EQ(BRD_LANG_SURFER, brd_lang_from_path("x.sucl"));
    EXPECT_EQ(BRD_LANG_SURFER, brd_lang_from_path("surfer.scr"));
    EXPECT_EQ(BRD_LANG_LSDYNA, brd_lang_from_path("x.k"));
    EXPECT_EQ(BRD_LANG_LSDYNA, brd_lang_from_path("x.K"));
    EXPECT_EQ(BRD_LANG_LSDYNA, brd_lang_from_path("x.dyn"));
    EXPECT_EQ(BRD_LANG_LSDYNA, brd_lang_from_path("x.DYN"));
    EXPECT_EQ(BRD_LANG_LSDYNA, brd_lang_from_path("x.dyna"));
    EXPECT_EQ(BRD_LANG_LSPREPOST, brd_lang_from_path("x.cfile"));
    EXPECT_EQ(BRD_LANG_LSPREPOST, brd_lang_from_path("x.CFILE"));
    EXPECT_EQ(BRD_LANG_LATEX, brd_lang_from_path("x.tex"));
    EXPECT_EQ(BRD_LANG_LATEX, brd_lang_from_path("x.TEX"));
    EXPECT_EQ(BRD_LANG_LATEX, brd_lang_from_path("x.ltx"));
    EXPECT_EQ(BRD_LANG_LATEX, brd_lang_from_path("x.sty"));
    EXPECT_EQ(BRD_LANG_LATEX, brd_lang_from_path("x.cls"));
    EXPECT_EQ(BRD_LANG_LATEX, brd_lang_from_path("x.bbx"));
    EXPECT_EQ(BRD_LANG_LATEX, brd_lang_from_path("x.cbx"));
    EXPECT_EQ(BRD_LANG_LATEX, brd_lang_from_path("x.ctx"));
    EXPECT_EQ(BRD_LANG_NONE,  brd_lang_from_path("notes.txt"));
    EXPECT_EQ(BRD_LANG_MAKE, brd_lang_from_path("Makefile"));
    EXPECT_EQ(BRD_LANG_NONE, brd_lang_from_path("x."));
    EXPECT_EQ(BRD_LANG_NONE, brd_lang_from_path(NULL));

    EXPECT_STREQ("json", brd_lang_name(BRD_LANG_JSON));
    EXPECT_STREQ("none", brd_lang_name(BRD_LANG_NONE));
}

UTEST(lex, lang_from_name_and_files)
{
    EXPECT_EQ(BRD_LANG_JSON, brd_lang_from_path("package.json"));
    EXPECT_EQ(BRD_LANG_JSON, brd_lang_from_path("dir/tsconfig.json"));
    EXPECT_EQ(BRD_LANG_INI,  brd_lang_from_path(".editorconfig"));
    EXPECT_EQ(BRD_LANG_XML,  brd_lang_from_path("pom.xml"));
    EXPECT_EQ(BRD_LANG_XML,  brd_lang_from_path("web.config"));
    EXPECT_EQ(BRD_LANG_XML,  brd_lang_from_path("logo.SVG"));
    EXPECT_EQ(BRD_LANG_XML,  brd_lang_from_path("app.csproj"));
    EXPECT_EQ(BRD_LANG_INI,  brd_lang_from_path("app.cfg"));
    EXPECT_EQ(BRD_LANG_MD,   brd_lang_from_path("notes.mkd"));
    EXPECT_EQ(BRD_LANG_JS,   brd_lang_from_path("legacy.es6"));

    for (int lang = 1; lang < BRD_LANG_COUNT; lang++) {
        const char *name = brd_lang_name((BrdLang)lang);
        EXPECT_EQ(lang, (int)brd_lang_from_name(name));
    }
    EXPECT_EQ(BRD_LANG_JSON, brd_lang_from_name("JSON"));
    EXPECT_EQ(BRD_LANG_NONE, brd_lang_from_name("none"));
    EXPECT_EQ(BRD_LANG_NONE, brd_lang_from_name(""));
    EXPECT_EQ(BRD_LANG_NONE, brd_lang_from_name(NULL));
    EXPECT_EQ(BRD_LANG_NONE, brd_lang_from_name("klingon"));
    EXPECT_STREQ("JavaScript", brd_lang_display_name(BRD_LANG_JS));
    EXPECT_STREQ("C#", brd_lang_display_name(BRD_LANG_CS));
    EXPECT_STREQ("YAML", brd_lang_display_name(BRD_LANG_YAML));
    EXPECT_STREQ("ShaderLab", brd_lang_display_name(BRD_LANG_SHADERLAB));
    EXPECT_STREQ("HLSL", brd_lang_display_name(BRD_LANG_HLSL));
    EXPECT_STREQ("Haxe", brd_lang_display_name(BRD_LANG_HAXE));
    EXPECT_STREQ("ActionScript 3", brd_lang_display_name(BRD_LANG_AS3));
    EXPECT_STREQ("C/C++", brd_lang_display_name(BRD_LANG_CPP));
    EXPECT_STREQ("Python", brd_lang_display_name(BRD_LANG_PYTHON));
    EXPECT_STREQ("Semicolon CSV", brd_lang_display_name(BRD_LANG_SCSV));
    EXPECT_STREQ("TSV", brd_lang_display_name(BRD_LANG_TSV));
    EXPECT_STREQ("Registry", brd_lang_display_name(BRD_LANG_REG));
    EXPECT_STREQ("CMake", brd_lang_display_name(BRD_LANG_CMAKE));
    EXPECT_STREQ("WinSCP", brd_lang_display_name(BRD_LANG_WINSCP));
    EXPECT_STREQ("Shell Script", brd_lang_display_name(BRD_LANG_SH));
    EXPECT_STREQ("Swift", brd_lang_display_name(BRD_LANG_SWIFT));
    EXPECT_STREQ("Diff", brd_lang_display_name(BRD_LANG_DIFF));
    EXPECT_STREQ("Git Commit", brd_lang_display_name(BRD_LANG_GIT_COMMIT));
    EXPECT_STREQ("Git Rebase", brd_lang_display_name(BRD_LANG_GIT_REBASE));
    EXPECT_STREQ("Docker", brd_lang_display_name(BRD_LANG_DOCKER));
    EXPECT_STREQ("Makefile", brd_lang_display_name(BRD_LANG_MAKE));
    EXPECT_STREQ("Nginx", brd_lang_display_name(BRD_LANG_NGINX));
    EXPECT_STREQ("Apache", brd_lang_display_name(BRD_LANG_APACHE));
    EXPECT_STREQ("Samba", brd_lang_display_name(BRD_LANG_SAMBA));
    EXPECT_STREQ("systemd", brd_lang_display_name(BRD_LANG_SYSTEMD));
    EXPECT_STREQ("SSH Config", brd_lang_display_name(BRD_LANG_SSH));
    EXPECT_STREQ("SystemVerilog",
                 brd_lang_display_name(BRD_LANG_SYSTEMVERILOG));
    EXPECT_STREQ("Tcl", brd_lang_display_name(BRD_LANG_TCL));
    EXPECT_STREQ("Surfer Script", brd_lang_display_name(BRD_LANG_SURFER));
    EXPECT_STREQ("LS-DYNA", brd_lang_display_name(BRD_LANG_LSDYNA));
    EXPECT_STREQ("LS-PrePost", brd_lang_display_name(BRD_LANG_LSPREPOST));
    EXPECT_STREQ("LaTeX", brd_lang_display_name(BRD_LANG_LATEX));
    EXPECT_STREQ("Plain Text", brd_lang_display_name(BRD_LANG_NONE));
}

UTEST(lex, lang_exts)
{
    const char *const *json = brd_lang_exts(BRD_LANG_JSON);
    ASSERT_TRUE(json != NULL);
    int has_json = 0, has_md = 0;
    for (size_t i = 0; json[i]; i++) {
        ASSERT_TRUE(json[i][0] != '.');
        if (strcmp(json[i], "json") == 0) has_json = 1;
        if (strcmp(json[i], "md") == 0) has_md = 1;
    }
    ASSERT_TRUE(has_json);
    ASSERT_TRUE(!has_md);
    const char *const *cpp = brd_lang_exts(BRD_LANG_CPP);
    ASSERT_TRUE(cpp != NULL);
    ASSERT_STREQ("c", cpp[0]);
    ASSERT_TRUE(brd_lang_exts(BRD_LANG_WINSCP) == NULL);
    ASSERT_TRUE(brd_lang_exts(BRD_LANG_NONE) == NULL);
}

UTEST(lex, lang_menu_groups)
{
    size_t total = 0;
    for (size_t g = 0; g < brd_lang_group_count(); g++) {
        const BrdLangGroupEntry *grp = brd_lang_group_at(g);
        ASSERT_TRUE(grp != NULL);
        ASSERT_TRUE(grp->name && grp->name[0]);
        ASSERT_TRUE(grp->display && grp->display[0]);
        ASSERT_TRUE(grp->langs != NULL);
        ASSERT_TRUE(grp->count > 0);
        for (size_t h = 0; h < g; h++) {
            const BrdLangGroupEntry *prev = brd_lang_group_at(h);
            ASSERT_TRUE(prev != NULL);
            ASSERT_STRNE(grp->name, prev->name);
            ASSERT_STRNE(grp->display, prev->display);
        }
        for (int i = 0; i < grp->count; i++) {
            int lang = (int)grp->langs[i];
            ASSERT_TRUE(lang > 0 && lang < BRD_LANG_COUNT);
            for (size_t h = 0; h < g; h++) {
                const BrdLangGroupEntry *prev = brd_lang_group_at(h);
                for (int j = 0; j < prev->count; j++)
                    ASSERT_NE(lang, (int)prev->langs[j]);
            }
            total++;
        }
    }
    ASSERT_EQ((size_t)BRD_LANG_COUNT - 1, total);
    ASSERT_TRUE(brd_lang_group_at(brd_lang_group_count()) == NULL);
}

UTEST(lex, lang_sniff)
{
    EXPECT_EQ(BRD_LANG_PHP,  brd_lang_sniff("  <?php echo 1;", 15));
    EXPECT_EQ(BRD_LANG_PHP,  brd_lang_sniff("<?= $x ?>", 9));
    EXPECT_EQ(BRD_LANG_XML,  brd_lang_sniff("<?xml version=\"1.0\"?>", 21));
    EXPECT_EQ(BRD_LANG_HTML, brd_lang_sniff("<!DOCTYPE html>", 15));
    EXPECT_EQ(BRD_LANG_HTML, brd_lang_sniff("<html lang=\"en\">", 16));
    EXPECT_EQ(BRD_LANG_JSON, brd_lang_sniff("{\"a\": 1}", 8));
    EXPECT_EQ(BRD_LANG_JSON, brd_lang_sniff("[1, 2, 3]", 9));
    EXPECT_EQ(BRD_LANG_MD,   brd_lang_sniff("# Title", 7));
    EXPECT_EQ(BRD_LANG_MD,   brd_lang_sniff("```json", 7));
    EXPECT_EQ(BRD_LANG_BAT,  brd_lang_sniff("@echo off", 9));
    EXPECT_EQ(BRD_LANG_BAT,  brd_lang_sniff(":: comment", 10));
    EXPECT_EQ(BRD_LANG_JS,   brd_lang_sniff("\"use strict\";", 13));
    EXPECT_EQ(BRD_LANG_CS,   brd_lang_sniff("using System;", 13));
    EXPECT_EQ(BRD_LANG_PS,   brd_lang_sniff("param($x)", 9));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_sniff("%YAML 1.1", 8));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_sniff("%TAG !e! tag:example.com,2000:", 30));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_sniff("fileFormatVersion: 2", 18));
    EXPECT_EQ(BRD_LANG_YAML, brd_lang_sniff("--- !u!1 &123", 12));
    EXPECT_EQ(BRD_LANG_HAXE, brd_lang_sniff("package sample;", 15));
    EXPECT_EQ(BRD_LANG_HAXE, brd_lang_sniff("class Main {", 11));
    EXPECT_EQ(BRD_LANG_HAXE, brd_lang_sniff("typedef Point = {", 17));
    EXPECT_EQ(BRD_LANG_HAXE, brd_lang_sniff("import haxe.ds.Map;", 18));
    EXPECT_EQ(BRD_LANG_HAXE, brd_lang_sniff("using StringTools;", 19));
    EXPECT_EQ(BRD_LANG_AS3, brd_lang_sniff("interface IFoo {", 16));
    EXPECT_EQ(BRD_LANG_PYTHON, brd_lang_sniff("#!/usr/bin/env python3", 23));
    EXPECT_EQ(BRD_LANG_PYTHON, brd_lang_sniff("#!/usr/bin/python", 18));
    EXPECT_EQ(BRD_LANG_REG,   brd_lang_sniff("Windows Registry Editor Version 5.00", 36));
    EXPECT_EQ(BRD_LANG_REG,   brd_lang_sniff("REGEDIT4", 8));
    EXPECT_EQ(BRD_LANG_WINSCP, brd_lang_sniff("option batch abort", 18));
    EXPECT_EQ(BRD_LANG_WINSCP, brd_lang_sniff("  option confirm off", 20));
    EXPECT_EQ(BRD_LANG_WINSCP, brd_lang_sniff("open sftp://host", 16));
    EXPECT_EQ(BRD_LANG_WINSCP,
              brd_lang_sniff("# note\noption batch abort\n", 26));
    EXPECT_EQ(BRD_LANG_MD,
              brd_lang_sniff("# Title\nplain prose\n", 20));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_sniff("#!/bin/sh", 9));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_sniff("#!/bin/bash", 11));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_sniff("#!/usr/bin/env sh", 17));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_sniff("#!/usr/bin/env bash", 19));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_sniff("#!/bin/zsh", 10));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_sniff("#!/usr/bin/env zsh", 18));
    EXPECT_EQ(BRD_LANG_SH,   brd_lang_sniff("#!/bin/ksh", 10));
    EXPECT_EQ(BRD_LANG_DIFF, brd_lang_sniff("diff --git a/x b/x", 17));
    EXPECT_EQ(BRD_LANG_MAKE, brd_lang_sniff("#!/usr/bin/make -f", 18));
    EXPECT_EQ(BRD_LANG_TCL, brd_lang_sniff("#!/usr/bin/env tclsh", 21));
    EXPECT_EQ(BRD_LANG_TCL, brd_lang_sniff("#!/usr/bin/tclsh", 17));
    EXPECT_EQ(BRD_LANG_TCL, brd_lang_sniff("#!/bin/tclsh", 13));
    EXPECT_EQ(BRD_LANG_SURFER, brd_lang_sniff("variable_add tb.sig\n", 20));
    EXPECT_EQ(BRD_LANG_SURFER, brd_lang_sniff("item_focus a\n", 13));
    EXPECT_EQ(BRD_LANG_LSDYNA,
              brd_lang_sniff("*KEYWORD\n", sizeof("*KEYWORD\n") - 1));
    EXPECT_EQ(BRD_LANG_LSDYNA,
              brd_lang_sniff("$ note\n*KEYWORD\n",
                             sizeof("$ note\n*KEYWORD\n") - 1));
    EXPECT_EQ(BRD_LANG_LSPREPOST,
              brd_lang_sniff("$# LS-PrePost command file\n",
                             sizeof("$# LS-PrePost command file\n") - 1));
    EXPECT_EQ(BRD_LANG_LATEX,
              brd_lang_sniff("\\documentclass{article}\n",
                             sizeof("\\documentclass{article}\n") - 1));
    EXPECT_EQ(BRD_LANG_LATEX,
              brd_lang_sniff("\\usepackage{amsmath}\n",
                             sizeof("\\usepackage{amsmath}\n") - 1));
    EXPECT_EQ(BRD_LANG_LATEX,
              brd_lang_sniff("% !TEX TS-program = xelatex\n",
                             sizeof("% !TEX TS-program = xelatex\n") - 1));
    EXPECT_EQ(BRD_LANG_LATEX,
              brd_lang_sniff("%!TEX root = main.tex\n",
                             sizeof("%!TEX root = main.tex\n") - 1));
    EXPECT_EQ(BRD_LANG_NONE, brd_lang_sniff("plain prose", 11));
    EXPECT_EQ(BRD_LANG_NONE, brd_lang_sniff("", 0));
    EXPECT_EQ(BRD_LANG_NONE, brd_lang_sniff(NULL, 0));

    /* The name wins; the first line is only a fallback. */
    EXPECT_EQ(BRD_LANG_INI,  brd_lang_detect("x.ini", "<?php", 5));
    EXPECT_EQ(BRD_LANG_PHP,  brd_lang_detect("notes.txt", "<?php", 5));
    EXPECT_EQ(BRD_LANG_MD,   brd_lang_detect(NULL, "# Title", 7));
    EXPECT_EQ(BRD_LANG_CPP,  brd_lang_detect("x.c", "package p;", 10));
    EXPECT_EQ(BRD_LANG_MAKE, brd_lang_detect("Makefile", "all:", 4));

    const char *reg = "Windows Registry Editor Version 5.00\n";
    EXPECT_EQ(BRD_LANG_REG, brd_lang_detect("notes.txt", reg,
                                            (size_t)strlen(reg)));
    const char *winscp = "# comment\noption batch abort\n";
    EXPECT_EQ(BRD_LANG_WINSCP, brd_lang_detect("upload.txt", winscp,
                                               (size_t)strlen(winscp)));
    EXPECT_EQ(BRD_LANG_CMAKE, brd_lang_detect("CMakeLists.txt", "x", 1));
    EXPECT_EQ(BRD_LANG_SH, brd_lang_detect("run.sh", "<?php", 5));
    EXPECT_EQ(BRD_LANG_SWIFT, brd_lang_detect("Main.swift", "# Title", 7));
    EXPECT_EQ(BRD_LANG_SH, brd_lang_detect("notes.txt", "#!/bin/sh", 9));
    EXPECT_EQ(BRD_LANG_DIFF, brd_lang_detect("notes.diff", "<?php", 5));
    const char *diffhead = "diff --git a/x b/x\n";
    EXPECT_EQ(BRD_LANG_DIFF, brd_lang_detect("notes.txt", diffhead,
                                             (size_t)strlen(diffhead)));
    EXPECT_EQ(BRD_LANG_REG, brd_lang_detect("x.reg", "plain", 5));
}

UTEST(lex, lang_detect_csv)
{
    EXPECT_EQ(BRD_LANG_CSV,  brd_lang_detect("x.csv", "a,b,c", 5));
    EXPECT_EQ(BRD_LANG_SCSV, brd_lang_detect("x.csv", "a;b;c", 5));
    EXPECT_EQ(BRD_LANG_TSV,  brd_lang_detect("x.csv", "a\tb\tc", 5));
    EXPECT_EQ(BRD_LANG_CSV,  brd_lang_detect("x.csv", "\"a;b\",c,d", 9));
    EXPECT_EQ(BRD_LANG_CSV,  brd_lang_detect("x.csv", "a;b,c", 5));
    EXPECT_EQ(BRD_LANG_SCSV, brd_lang_detect("x.scsv", "a,b", 3));
    EXPECT_EQ(BRD_LANG_TSV,  brd_lang_detect("x.tsv", "a,b", 3));
    EXPECT_EQ(BRD_LANG_TSV,  brd_lang_detect("x.tab", "a,b", 3));
    EXPECT_EQ(BRD_LANG_NONE, brd_lang_detect("notes.txt", "a;b", 3));
    EXPECT_EQ(BRD_LANG_NONE, brd_lang_detect(NULL, "a;b", 3));
    const char *multi = "a,b\nc;d;e;f";
    EXPECT_EQ(BRD_LANG_CSV, brd_lang_detect("x.csv", multi,
                                            (size_t)strlen(multi)));
}

UTEST_F(LexFixture, json_kinds)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
                          "{\"key\": 42, \"s\": \"v\"} // c\ntrue\n",
                          BRD_LANG_JSON));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(utest_fixture->doc, 0, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 1));  /* " of "key" */
    EXPECT_EQ(BRD_LEX_K_TYPE, kind_at(spans, n, 2));   /* key        */
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 8)); /* 42    */
    EXPECT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 12)); /* " of "s"   */
    EXPECT_EQ(BRD_LEX_K_TYPE, kind_at(spans, n, 13));  /* s          */
    EXPECT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 17)); /* " of "v"   */
    EXPECT_EQ(BRD_LEX_K_STRING, kind_at(spans, n, 18));/* v          */
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 22));/* // of "// c" */
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 24));/* // c */

    n = lex_whole(utest_fixture->doc, 1, &spans);
    EXPECT_EQ(BRD_LEX_K_CONST, kind_at(spans, n, 0));  /* true  */
    EXPECT_EQ(0, lex_whole(utest_fixture->doc, 2, &spans));
}

UTEST_F(LexFixture, js_kinds)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
                          "const re = /ab+c/gi;\nfunction foo() {}\n",
                          BRD_LANG_JS));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(utest_fixture->doc, 0, &spans);
    EXPECT_EQ(BRD_LEX_K_TYPE, kind_at(spans, n, 0));      /* const */
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 6));  /* re    */
    EXPECT_EQ(BRD_LEX_K_STRING, kind_at(spans, n, 12));   /* regex */

    n = lex_whole(utest_fixture->doc, 1, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));   /* function */
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 9));  /* foo      */
}

UTEST_F(LexFixture, multiline_comment)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "/* open\nstill\n*/ x\n",
                          BRD_LANG_JSON));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(utest_fixture->doc, 0, &spans);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));   /* slash */
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 6));

    n = lex_whole(utest_fixture->doc, 1, &spans);
    ASSERT_EQ(1, n);
    EXPECT_EQ(0u, spans[0].start);
    EXPECT_EQ(5u, spans[0].end);
    EXPECT_EQ(BRD_LEX_K_COMMENT, spans[0].kind);

    n = lex_whole(utest_fixture->doc, 2, &spans);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));   /* star */
    EXPECT_EQ(0, kind_at(spans, n, 3));   /* x after the close */
}

UTEST_F(LexFixture, python_triple_quote)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
                          "def f():\n    \"\"\"doc\n    body\n    \"\"\"\n"
                          "    return 1\n",
                          BRD_LANG_PYTHON));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole_view(utest_fixture->doc, 1, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_STRING, kind_at(spans, n, 4));
    EXPECT_EQ(BRD_LEX_K_STRING, kind_at(spans, n, 7));

    n = lex_whole_view(utest_fixture->doc, 2, &spans);
    ASSERT_EQ(1, n);
    EXPECT_EQ(0u, spans[0].start);
    EXPECT_EQ(8u, spans[0].end);
    EXPECT_EQ(BRD_LEX_K_STRING, spans[0].kind);

    n = lex_whole_view(utest_fixture->doc, 3, &spans);
    ASSERT_EQ(1, n);
    EXPECT_EQ(0u, spans[0].start);
    EXPECT_EQ(7u, spans[0].end);
    EXPECT_EQ(BRD_LEX_K_STRING, spans[0].kind);

    n = lex_whole_view(utest_fixture->doc, 4, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 4));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 11));
}

UTEST_F(LexFixture, md_fence)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "```js\nconst x = 1;\n```\n",
                          BRD_LANG_MD));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(utest_fixture->doc, 0, &spans);
    EXPECT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 0));    /* ``` */
    EXPECT_EQ(BRD_LEX_K_MARKUP, kind_at(spans, n, 3));   /* js  */

    n = lex_whole(utest_fixture->doc, 1, &spans);
    EXPECT_EQ(BRD_LEX_K_TYPE, kind_at(spans, n, 0));     /* const */
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 6)); /* x     */
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 10));  /* 1     */

    n = lex_whole(utest_fixture->doc, 2, &spans);
    EXPECT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 0));    /* ``` */
}

/* The first B request for a row must replay the rows above it, not start
 * from an unknown state. */
UTEST_F(LexFixture, md_fence_scrolled_first)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "```js\nconst x = 1;\n```\n",
                          BRD_LANG_MD));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(utest_fixture->doc, 1, &spans);
    EXPECT_EQ(BRD_LEX_K_TYPE, kind_at(spans, n, 0));     /* const */
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 6)); /* x     */
}

/* Inline constructs keep their spans on the tier-B paint path. */
UTEST_F(LexFixture, md_inline_spans)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "[a](b) *c* `d`\n", BRD_LANG_MD));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole_view(utest_fixture->doc, 0, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_MARKUP, kind_at(spans, n, 0));   /* [a](b) */
    EXPECT_EQ(BRD_LEX_K_MARKUP, kind_at(spans, n, 7));   /* *c*    */
    EXPECT_EQ(BRD_LEX_K_MARKUP, kind_at(spans, n, 11));  /* `d`    */
}

/* A line of unmatched brackets used to rescan its suffix per `[`
 * (~2.6e8 byte ops at 32 KB). The forward-search budget bounds the work
 * and leaves such a line plain. */
UTEST_F(LexFixture, md_bracket_line_scan_is_bounded)
{
    enum { LEN = 32768 };
    char *text = (char *)malloc(LEN + 2);
    ASSERT_TRUE(text != NULL);
    for (int i = 0; i < LEN; i += 2) {
        text[i] = '[';
        text[i + 1] = 'x';
    }
    text[LEN] = '\n';
    text[LEN + 1] = 0;
    ASSERT_TRUE(open_text(utest_fixture, text, LEN + 1, BRD_LANG_MD));
    free(text);

    uint64_t before = brd_lex_debug_md_scan_bytes();
    const BrdLexSpan *spans = NULL;
    int n = lex_whole_view(utest_fixture->doc, 0, &spans);
    uint64_t spent = brd_lex_debug_md_scan_bytes() - before;
    EXPECT_EQ(0, n);
    EXPECT_TRUE(spent <= BRD_LEX_MD_SCAN_BUDGET);
}

/* Painting must never scan: the view API serves rows past the watermark as
 * tier B and leaves the watermark untouched. */
UTEST_F(LexFixture, paint_path_never_scans)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "```js\nconst x = 1;\n```\n",
                          BRD_LANG_MD));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    uint32_t before = brd_lex_valid_to(doc);
    uint32_t len = brd_doc_line_len(doc, 1);
    (void)brd_lex_line_view(doc, 1, 0, len, &spans, &tier);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
    EXPECT_EQ(before, brd_lex_valid_to(doc));
}

/* Once the background scan has published a row, the paint path serves it
 * as tier A with the same spans the exact API returns. */
UTEST_F(LexFixture, view_serves_published_row)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "```js\nconst x = 1;\n```\n",
                          BRD_LANG_MD));
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(brd_lex_scan_to(doc, 1, UINT32_MAX));
    uint32_t before = brd_lex_valid_to(doc);
    uint32_t len = brd_doc_line_len(doc, 1);

    const BrdLexSpan *view_spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    int nv = brd_lex_line_view(doc, 1, 0, len, &view_spans, &tier);
    EXPECT_EQ(BRD_LEX_TIER_A, tier);
    EXPECT_TRUE(nv > 0);
    EXPECT_EQ(before, brd_lex_valid_to(doc));

    BrdLexSpan saved[64];
    ASSERT_TRUE(nv <= (int)(sizeof(saved) / sizeof(saved[0])));
    memcpy(saved, view_spans, sizeof(saved[0]) * (size_t)nv);

    const BrdLexSpan *exact = NULL;
    int ne = brd_lex_line(doc, 1, 0, len, &exact, NULL);
    ASSERT_EQ(ne, nv);
    for (int i = 0; i < nv; i++) {
        EXPECT_EQ(saved[i].start, exact[i].start);
        EXPECT_EQ(saved[i].end, exact[i].end);
        EXPECT_EQ(saved[i].kind, exact[i].kind);
    }
}

UTEST_F(LexFixture, pad_invariant)
{
    /* A owns pad; a tier-B slice must never write it. */
    ASSERT_TRUE(open_cstr(utest_fixture, "{\n// c\n\"a\": 1\n}\n",
                          BRD_LANG_TS));
    BrdDoc *doc = utest_fixture->doc;
    uint16_t pads[8];
    for (int r = 0; r < doc->line_count; r++) {
        const BrdLexSpan *spans = NULL;
        (void)lex_whole(doc, r, &spans);
        pads[r] = brd_doc_line(doc, r)->pad;
    }
    for (int r = 0; r < doc->line_count; r++) {
        const BrdLexSpan *spans = NULL;
        BrdLexTier tier = BRD_LEX_TIER_NONE;
        uint32_t len = brd_doc_line_len(doc, r);
        if (len == 0) continue;
        (void)lex_row(doc, r, 1, len, &spans, &tier);
        EXPECT_EQ(BRD_LEX_TIER_B, tier);
        EXPECT_EQ(pads[r], brd_doc_line(doc, r)->pad);
    }
}

UTEST_F(LexFixture, cache_and_gen)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "1\n", BRD_LANG_JSON));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *a = NULL, *b = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;

    int na = lex_row(doc, 0, 0, 1, &a, &tier);
    EXPECT_EQ(BRD_LEX_TIER_A, tier);
    int nb = lex_row(doc, 0, 0, 1, &b, &tier);
    EXPECT_EQ(na, nb);
    EXPECT_TRUE(a == b);
    ASSERT_EQ(1, na);
    EXPECT_EQ(BRD_LEX_K_NUMBER, a[0].kind);

    uint32_t version = doc->content_version;
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_cp(doc, 0, 1, '2', &ei, &nr, &nc));
    EXPECT_NE(version, doc->content_version);

    int n = lex_row(doc, 0, 0, 2, &a, &tier);
    ASSERT_EQ(1, n);
    EXPECT_EQ(0u, a[0].start);
    EXPECT_EQ(2u, a[0].end);

    uint32_t gen = brd_lex_gen(doc);
    EXPECT_TRUE(brd_lex_attach(doc, BRD_LANG_JSON));
    EXPECT_EQ(gen + 1u, brd_lex_gen(doc));

    brd_lex_detach(doc);
    EXPECT_EQ(gen + 2u, brd_lex_gen(doc));
    EXPECT_EQ(BRD_LANG_NONE, brd_lex_lang(doc));
    a = (const BrdLexSpan *)1;
    tier = BRD_LEX_TIER_B;
    EXPECT_EQ(0, lex_row(doc, 0, 0, 2, &a, &tier));
    EXPECT_TRUE(a == NULL);
    EXPECT_EQ(BRD_LEX_TIER_NONE, tier);
}

UTEST_F(LexFixture, language_switch)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "{\"key\": 42}\n", BRD_LANG_JSON));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(doc, 0, &spans);
    EXPECT_EQ(BRD_LEX_K_TYPE, kind_at(spans, n, 2));     /* json key */
    EXPECT_EQ(BRD_LANG_JSON, brd_lex_lang(doc));

    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_JS));
    EXPECT_EQ(BRD_LANG_JS, brd_lex_lang(doc));
    n = lex_whole(doc, 0, &spans);
    EXPECT_EQ(BRD_LEX_K_STRING, kind_at(spans, n, 2));   /* js string */
}

UTEST_F(LexFixture, far_jump_neutral)
{
    enum { ROWS = 2500 };
    static const char first[] = "/* open\n";
    static const char last[] = "still comment */ x\n";
    size_t len = sizeof(first) - 1 + (size_t)(ROWS - 2) + sizeof(last) - 1;
    char *text = (char *)malloc(len + 1);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    memcpy(text + n, first, sizeof(first) - 1);
    n += sizeof(first) - 1;
    for (int i = 1; i < ROWS - 1; i++) text[n++] = '\n';
    memcpy(text + n, last, sizeof(last) - 1);
    n += sizeof(last) - 1;
    text[n] = 0;

    ASSERT_TRUE(open_text(utest_fixture, text, n, BRD_LANG_JSON));
    free(text);

    BrdDoc *doc = utest_fixture->doc;
    ASSERT_EQ(ROWS + 1, doc->line_count);
    const BrdLexSpan *spans = NULL;
    int count = lex_whole(doc, ROWS - 1, &spans);
    EXPECT_EQ(0, kind_at(spans, count, 0));   /* neutral state, no comment */
}

UTEST_F(LexFixture, slice)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "abc 12345 xyz\n", BRD_LANG_JSON));
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    int n = lex_row(utest_fixture->doc, 0, 4, 9, &spans, &tier);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
    ASSERT_EQ(1, n);
    EXPECT_EQ(4u, spans[0].start);
    EXPECT_EQ(9u, spans[0].end);
    EXPECT_EQ(BRD_LEX_K_NUMBER, spans[0].kind);
}

UTEST_F(LexFixture, csv_columns_cycle)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "a,b,c,d,e,f,g,h,i,j,k,l\n",
                          BRD_LANG_CSV));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(utest_fixture->doc, 0, &spans);
    ASSERT_EQ(12, n);
    static const uint8_t want[12] = {
        BRD_LEX_K_PUNCT, BRD_LEX_K_KEYWORD, BRD_LEX_K_FUNCTION,
        BRD_LEX_K_COMMENT, BRD_LEX_K_STRING, BRD_LEX_K_VARIABLE,
        BRD_LEX_K_NUMBER, BRD_LEX_K_TYPE, BRD_LEX_K_MARKUP,
        BRD_LEX_K_CONST, BRD_LEX_K_PUNCT, BRD_LEX_K_KEYWORD,
    };
    for (int i = 0; i < 12; i++) {
        EXPECT_EQ(want[i], spans[i].kind);
        EXPECT_EQ((uint32_t)i * 2u, spans[i].start);
    }
    EXPECT_EQ(23u, spans[11].end);
}

UTEST_F(LexFixture, scsv_columns)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "a;b;c\n", BRD_LANG_SCSV));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(utest_fixture->doc, 0, &spans);
    ASSERT_EQ(3, n);
    EXPECT_EQ(BRD_LEX_K_PUNCT, spans[0].kind);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, spans[1].kind);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, spans[2].kind);
    EXPECT_EQ(0u, spans[0].start);
    EXPECT_EQ(2u, spans[0].end);
    EXPECT_EQ(5u, spans[2].end);
}

UTEST_F(LexFixture, tsv_columns)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "a\tb\tc\n", BRD_LANG_TSV));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(utest_fixture->doc, 0, &spans);
    ASSERT_EQ(3, n);
    EXPECT_EQ(BRD_LEX_K_PUNCT, spans[0].kind);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, spans[1].kind);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, spans[2].kind);
    EXPECT_EQ(0u, spans[0].start);
    EXPECT_EQ(2u, spans[0].end);
    EXPECT_EQ(5u, spans[2].end);
}

UTEST_F(LexFixture, csv_quotes)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "x,\"aa\"\"bb cc\",y\n",
                          BRD_LANG_CSV));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(utest_fixture->doc, 0, &spans);
    ASSERT_EQ(3, n);
    EXPECT_EQ(2u, spans[1].start);
    EXPECT_EQ(14u, spans[1].end);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 7));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 13));
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 14));
}

UTEST_F(LexFixture, csv_empty_fields)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "a,,c\n", BRD_LANG_CSV));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(utest_fixture->doc, 0, &spans);
    ASSERT_EQ(3, n);
    EXPECT_EQ(0u, spans[0].start);
    EXPECT_EQ(2u, spans[0].end);
    EXPECT_EQ(2u, spans[1].start);
    EXPECT_EQ(3u, spans[1].end);
    EXPECT_EQ(3u, spans[2].start);
    EXPECT_EQ(4u, spans[2].end);
    EXPECT_EQ(BRD_LEX_K_PUNCT, spans[0].kind);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, spans[1].kind);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, spans[2].kind);
}

UTEST_F(LexFixture, scsv_decimal_comma){
    ASSERT_TRUE(open_cstr(utest_fixture, "2;1,47;0\n", BRD_LANG_SCSV));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(utest_fixture->doc, 0, &spans);
    ASSERT_EQ(3, n);
    EXPECT_EQ(2u, spans[1].start);
    EXPECT_EQ(7u, spans[1].end);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 4));
}

UTEST_F(LexFixture, csv_slice_columns)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "a,b,c,d,e,f,g,h,i,j,k,l\n",
                          BRD_LANG_CSV));
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    int n = lex_row(utest_fixture->doc, 0, 10, 23, &spans, &tier);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(10u, spans[0].start);
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 10));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 22));
}

UTEST_F(LexFixture, empty_line)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "\n", BRD_LANG_JSON));
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    int n = lex_row(utest_fixture->doc, 0, 0, 0, &spans, &tier);
    EXPECT_EQ(0, n);
    EXPECT_EQ(BRD_LEX_TIER_A, tier);
    EXPECT_TRUE(spans != NULL);
}

UTEST_F(LexFixture, all_languages_smoke)
{
    struct Sample { BrdLang lang; const char *text; };
    static const struct Sample samples[] = {
        { BRD_LANG_JSON, "{\"a\": 1}\n" },
        { BRD_LANG_JS,   "let a = 1;\n" },
        { BRD_LANG_TS,   "let a: number = 1;\n" },
        { BRD_LANG_CSS,  ".a { color: red; }\n" },
        { BRD_LANG_MD,   "# Title\n" },
        { BRD_LANG_CS,   "class A { int x; }\n" },
        { BRD_LANG_PS,   "function Get-X { }\n" },
        { BRD_LANG_HTML, "<p class=\"a\">x</p>\n" },
        { BRD_LANG_XML,  "<a b=\"c\"/>\n" },
        { BRD_LANG_INI,  "key=value\n" },
        { BRD_LANG_BAT,  "if exist x echo ok\n" },
        { BRD_LANG_CSV,  "a,\"b\",1\n" },
        { BRD_LANG_SCSV, "a;\"b\";1\n" },
        { BRD_LANG_TSV,  "a\tb\t1\n" },
        { BRD_LANG_PHP,  "<?php $x = 1;\n" },
        { BRD_LANG_YAML, "key: true\n# comment\n" },
        { BRD_LANG_SHADERLAB, "Shader \"S\" {\n    SubShader {}\n}\n" },
        { BRD_LANG_HLSL, "float4 tint;\n" },
        { BRD_LANG_HAXE, "class A { static function f() {} }\n" },
        { BRD_LANG_AS3, "package p { public class A {} }\n" },
        { BRD_LANG_CPP, "#include <string>\nint main() { return 0; }\n" },
        { BRD_LANG_REG, "Windows Registry Editor Version 5.00\n"
                        "[HKEY_CURRENT_USER\\Software]\n\"a\"=dword:1\n" },
        { BRD_LANG_CMAKE, "cmake_minimum_required(VERSION 3.20)\n"
                          "add_executable(app ${SRC})\n" },
        { BRD_LANG_WINSCP, "# comment\noption batch abort\nclose\nexit\n" },
        { BRD_LANG_SH,   "#!/bin/sh\nif [ -f x ]; then echo $HOME; fi\n" },
        { BRD_LANG_SWIFT, "@MainActor func f() -> Int { let s = \"x\"; return 1 }\n" },
        { BRD_LANG_DIFF, "@@ -1 +1 @@\n-old\n+new\n ctx\ndiff --git a/x b/x\n" },
        { BRD_LANG_GIT_COMMIT, "# subject\nlsh: flip legacy flag\n\nbody\n" },
        { BRD_LANG_GIT_REBASE, "pick abc123 msg\nexec echo hi\n# note\n" },
        { BRD_LANG_DOCKER, "FROM alpine:3.19\nRUN echo ${HOME}\nCMD [\"app\"]\n" },
        { BRD_LANG_MAKE, "all: app\n\t$(CC) -o $@ app\nifeq ($(DEBUG),1)\nCFLAGS += -g\nendif\n" },
        { BRD_LANG_NGINX, "worker_processes auto;\n" },
        { BRD_LANG_APACHE, "ServerName example.com\n" },
        { BRD_LANG_SAMBA, "[global]\nworkgroup = WORKGROUP\n" },
        { BRD_LANG_SYSTEMD, "[Service]\nExecStart=/bin/true\n" },
        { BRD_LANG_SSH, "Host *\n    User git\n" },
        { BRD_LANG_SYSTEMVERILOG, "module m;\n  logic a;\nendmodule\n" },
        { BRD_LANG_TCL, "set x 1\nputs $x\n" },
        { BRD_LANG_SURFER, "variable_add tb.sig\nitem_focus a\n" },
        { BRD_LANG_LSDYNA, "*KEYWORD\n*END\n" },
        { BRD_LANG_LSPREPOST, "genselect target geomobject\n" },
        { BRD_LANG_LATEX,
          "\\documentclass{article}\n\\begin{document}\n\\end{document}\n" },
    };
    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
        EXPECT_TRUE(lex_sample(utest_fixture->pool, samples[i].text,
                               samples[i].lang) > 0);
    }
}

UTEST_F(LexFixture, attach_none)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "1\n", BRD_LANG_JSON));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_B;
    EXPECT_EQ(1, lex_row(doc, 0, 0, 1, &spans, &tier));
    EXPECT_EQ(BRD_LEX_TIER_A, tier);

    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_NONE));
    EXPECT_TRUE(doc->lex == NULL);
    EXPECT_EQ(BRD_LANG_NONE, brd_lex_lang(doc));
    EXPECT_EQ(0, lex_row(doc, 0, 0, 1, &spans, &tier));
    EXPECT_EQ(BRD_LEX_TIER_NONE, tier);
    EXPECT_TRUE(spans == NULL);
}

/* A line above BRD_LEX_LINE_MAX goes to tier B; Haxe's preprocessor flag
 * colours `#if` as a directive there. */
UTEST_F(LexFixture, haxe_preproc_b_tier)
{
    static char line[33010];
    const char head[] = "#if js ";
    size_t hlen = sizeof(head) - 1;
    memcpy(line, head, hlen);
    memset(line + hlen, 'x', sizeof(line) - hlen - 1);
    line[sizeof(line) - 1] = 0;
    ASSERT_TRUE(open_cstr(utest_fixture, line, BRD_LANG_HAXE));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;

    int n = lex_row(doc, 0, 0, 1, &spans, &tier);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
    EXPECT_EQ(BRD_LEX_K_PREPROC, kind_at(spans, n, 0));
}

/* The same fallback for C/C++; `#include` keeps the directive colour. */
UTEST_F(LexFixture, cpp_preproc_b_tier)
{
    static char line[33010];
    const char head[] = "#include <string>";
    size_t hlen = sizeof(head) - 1;
    memcpy(line, head, hlen);
    memset(line + hlen, ' ', sizeof(line) - hlen - 1);
    line[sizeof(line) - 1] = 0;
    ASSERT_TRUE(open_cstr(utest_fixture, line, BRD_LANG_CPP));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;

    int n = lex_row(doc, 0, 0, 1, &spans, &tier);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
    EXPECT_EQ(BRD_LEX_K_PREPROC, kind_at(spans, n, 0));
}

/* Tier-B fallback: shell variables and Swift attributes survive the
 * mega-line limit. */
UTEST_F(LexFixture, sh_variable_b_tier)
{
    static char line[33010];
    const char head[] = "echo $HOME # note ";
    size_t hlen = sizeof(head) - 1;
    memcpy(line, head, hlen);
    memset(line + hlen, ' ', sizeof(line) - hlen - 1);
    line[sizeof(line) - 1] = 0;
    ASSERT_TRUE(open_cstr(utest_fixture, line, BRD_LANG_SH));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;

    int n = lex_row(doc, 0, 0, 64, &spans, &tier);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 5));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 11));
}

UTEST_F(LexFixture, swift_attribute_b_tier)
{
    static char line[33010];
    const char head[] = "@MainActor func f() { let s = \"x\" } ";
    size_t hlen = sizeof(head) - 1;
    memcpy(line, head, hlen);
    memset(line + hlen, ' ', sizeof(line) - hlen - 1);
    line[sizeof(line) - 1] = 0;
    ASSERT_TRUE(open_cstr(utest_fixture, line, BRD_LANG_SWIFT));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;

    int n = lex_row(doc, 0, 0, 64, &spans, &tier);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
    EXPECT_EQ(BRD_LEX_K_ATTR, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 11));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 22));
    EXPECT_EQ(BRD_LEX_K_STRING, kind_at(spans, n, 30));
}

/* Tier-B fallback: docker reuses the shell mode, so variables and
 * comments survive the mega-line limit. */
UTEST_F(LexFixture, docker_variable_b_tier)
{
    static char line[33010];
    const char head[] = "RUN echo $HOME # note ";
    size_t hlen = sizeof(head) - 1;
    memcpy(line, head, hlen);
    memset(line + hlen, ' ', sizeof(line) - hlen - 1);
    line[sizeof(line) - 1] = 0;
    ASSERT_TRUE(open_cstr(utest_fixture, line, BRD_LANG_DOCKER));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;

    int n = lex_row(doc, 0, 0, 64, &spans, &tier);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 9));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 15));
}

UTEST_F(LexFixture, systemverilog_b_tier)
{
    static char line[33010];
    const char head[] = "module m; // note ";
    size_t hlen = sizeof(head) - 1;
    memcpy(line, head, hlen);
    memset(line + hlen, ' ', sizeof(line) - hlen - 1);
    line[sizeof(line) - 1] = 0;
    ASSERT_TRUE(open_cstr(utest_fixture, line, BRD_LANG_SYSTEMVERILOG));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;

    int n = lex_row(doc, 0, 0, 64, &spans, &tier);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 10));
}

UTEST_F(LexFixture, tcl_b_tier)
{
    static char line[33010];
    const char head[] = "set x 1 $v # note ";
    size_t hlen = sizeof(head) - 1;
    memcpy(line, head, hlen);
    memset(line + hlen, ' ', sizeof(line) - hlen - 1);
    line[sizeof(line) - 1] = 0;
    ASSERT_TRUE(open_cstr(utest_fixture, line, BRD_LANG_TCL));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;

    int n = lex_row(doc, 0, 0, 64, &spans, &tier);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 8));
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 11));
}

UTEST_F(LexFixture, latex_b_tier)
{
    static char line[33010];
    const char head[] = "% note \\documentclass{article} ";
    size_t hlen = sizeof(head) - 1;
    memcpy(line, head, hlen);
    memset(line + hlen, ' ', sizeof(line) - hlen - 1);
    line[sizeof(line) - 1] = 0;
    ASSERT_TRUE(open_cstr(utest_fixture, line, BRD_LANG_LATEX));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;

    int n = lex_row(doc, 0, 0, 64, &spans, &tier);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));
}

UTEST_F(LexFixture, surfer_commands)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
        "variable_add tb.sig\n"
        "item_set_format Signed\n"
        "# note\n",
        BRD_LANG_SURFER));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;

    int n = lex_row(doc, 0, 0, 64, &spans, &tier);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));

    n = lex_row(doc, 1, 0, 64, &spans, &tier);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_CONST, kind_at(spans, n, 16));

    n = lex_row(doc, 2, 0, 64, &spans, &tier);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));
}

UTEST_F(LexFixture, lsdyna_deck)
{
    const char *text =
        "$ synthetic deck\n"
        "*KEYWORD I10=Y\n"
        "*TITLE\n"
        "Demo plate\n"
        "*PARAMETER\n"
        "r  thick,2.0\n"
        "*CONTROL_TERMINATION\n"
        " 2.00000-3\n"
        "*mat_add_erosion\n"
        " 3,888\n"
        "*DATABASE_GLSTAT\n"
        "&dt,,,1\n"
        "*SET_NODE_LIST\n"
        "1,2,3,4\n"
        "*END\n";
    ASSERT_TRUE(open_cstr(utest_fixture, text, BRD_LANG_LSDYNA));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;

    int n = lex_whole(doc, 0, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));

    n = lex_whole(doc, 1, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(0, kind_at(spans, n, 9));

    n = lex_whole(doc, 3, &spans);
    EXPECT_EQ(0, kind_at(spans, n, 0));

    n = lex_whole(doc, 5, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(0, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 9));

    n = lex_whole(doc, 7, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 1));

    n = lex_whole(doc, 8, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));

    n = lex_whole(doc, 11, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 0));

    n = lex_whole(doc, 13, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 2));

    n = lex_whole(doc, 14, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
}

UTEST_F(LexFixture, lsprepost_commands)
{
    const char *text =
        "$# synthetic command file\n"
        "c comment line\n"
        "genselect target geomobject\n"
        "Message 1\n"
        "message 1\n"
        "closewin 1\n"
        "line param 0 0 0 2.0 0 0\n"
        "geomag savemodel visibleiges \".\\demo\\plate.iges\"\n"
        "KEYWORD INPUT 1\n"
        "*PART\n"
        "$# card title\n"
        "Synthetic plate\n"
        "1 1 1\n"
        "*END\n"
        "keyword updatekind\n"
        "PART_PART\n"
        "&ref 1\n"
        "state +2\n";
    ASSERT_TRUE(open_cstr(utest_fixture, text, BRD_LANG_LSPREPOST));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;

    int n = lex_whole(doc, 0, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));

    n = lex_whole(doc, 1, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));

    n = lex_whole(doc, 2, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 0));

    n = lex_whole(doc, 3, &spans);
    EXPECT_EQ(0, kind_at(spans, n, 0));

    n = lex_whole(doc, 4, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 8));

    n = lex_whole(doc, 5, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 0));

    n = lex_whole(doc, 6, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 11));

    n = lex_whole(doc, 7, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_STRING, kind_at(spans, n, 29));

    n = lex_whole(doc, 8, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 14));

    n = lex_whole(doc, 9, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));

    n = lex_whole(doc, 10, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));

    n = lex_whole(doc, 11, &spans);
    EXPECT_EQ(0, kind_at(spans, n, 0));

    n = lex_whole(doc, 12, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 0));

    n = lex_whole(doc, 13, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));

    n = lex_whole(doc, 14, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 0));

    n = lex_whole(doc, 15, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 0));

    n = lex_whole(doc, 16, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 5));

    n = lex_whole(doc, 17, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 6));
}

UTEST_F(LexFixture, deck_comment_scope)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
        "Demo $5 plate\n"
        "*KEYWORD\n",
        BRD_LANG_LSDYNA));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;

    int n = lex_whole(doc, 0, &spans);
    EXPECT_EQ(0, kind_at(spans, n, 5));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 6));

    n = lex_whole(doc, 1, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));

    close_open(utest_fixture);
    ASSERT_TRUE(open_cstr(utest_fixture,
        "save keyword x $ y\n",
        BRD_LANG_LSPREPOST));
    n = lex_whole(utest_fixture->doc, 0, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 0));
    EXPECT_EQ(0, kind_at(spans, n, 15));

    close_open(utest_fixture);
    ASSERT_TRUE(open_cstr(utest_fixture,
        "C upper comment\n"
        "closewin 1\n"
        "KEYWORD INPUT 1\n"
        "*PART\n"
        "c data line\n"
        "*END\n",
        BRD_LANG_LSPREPOST));
    doc = utest_fixture->doc;
    n = lex_whole(doc, 0, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));

    n = lex_whole(doc, 1, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 0));

    n = lex_whole(doc, 2, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 0));

    n = lex_whole(doc, 3, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));

    n = lex_whole(doc, 4, &spans);
    EXPECT_EQ(0, kind_at(spans, n, 0));

    n = lex_whole(doc, 5, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
}

UTEST_F(LexFixture, deck_slice_start)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
        "*KEYWORD\n"
        "genselect target geomobject\n",
        BRD_LANG_LSDYNA));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;

    int n = lex_row(doc, 0, 1, 8, &spans, &tier);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
    EXPECT_EQ(0, kind_at(spans, n, 1));

    close_open(utest_fixture);
    ASSERT_TRUE(open_cstr(utest_fixture,
        "genselect target geomobject\n",
        BRD_LANG_LSPREPOST));
    doc = utest_fixture->doc;
    n = lex_row(doc, 0, 10, 16, &spans, &tier);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
    EXPECT_EQ(0, kind_at(spans, n, 10));
}

UTEST_F(LexFixture, deck_ident_numbers)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
        "save keywordbyi10fmt 0\n",
        BRD_LANG_LSPREPOST));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(utest_fixture->doc, 0, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 0));
    EXPECT_EQ(0, kind_at(spans, n, 15));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 21));
}

UTEST_F(LexFixture, reg_kinds)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
        "Windows Registry Editor Version 5.00\n"
        "[HKEY_CURRENT_USER\\Software]\n"
        "\"name\"=dword:00000001\n"
        "; comment\n"
        "@=\"value\"\n"
        "\"bin\"=hex:01,02\n",
        BRD_LANG_REG));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole_view(utest_fixture->doc, 0, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));

    n = lex_whole_view(utest_fixture->doc, 1, &spans);
    EXPECT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_TAG, kind_at(spans, n, 1));
    EXPECT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 27));

    n = lex_whole_view(utest_fixture->doc, 2, &spans);
    EXPECT_EQ(BRD_LEX_K_ATTR, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 6));
    EXPECT_EQ(BRD_LEX_K_TYPE, kind_at(spans, n, 7));
    EXPECT_EQ(BRD_LEX_K_OPERATOR, kind_at(spans, n, 12));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 13));

    n = lex_whole_view(utest_fixture->doc, 3, &spans);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));

    n = lex_whole_view(utest_fixture->doc, 4, &spans);
    EXPECT_EQ(BRD_LEX_K_ATTR, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 1));
    EXPECT_EQ(BRD_LEX_K_STRING, kind_at(spans, n, 2));

    n = lex_whole_view(utest_fixture->doc, 5, &spans);
    EXPECT_EQ(BRD_LEX_K_ATTR, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_TYPE, kind_at(spans, n, 6));
    EXPECT_EQ(BRD_LEX_K_OPERATOR, kind_at(spans, n, 9));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 10));
    EXPECT_EQ(BRD_LEX_K_OPERATOR, kind_at(spans, n, 12));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 13));
}

UTEST_F(LexFixture, cmake_kinds)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
        "cmake_minimum_required(VERSION 3.20)\n"
        "set(SRC ${CMAKE_SOURCE_DIR}/src)\n"
        "if(TRUE)\n"
        "add_executable(app ${SRC})\n"
        "# comment\n"
        "$<CONFIG:Debug>\n",
        BRD_LANG_CMAKE));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole_view(utest_fixture->doc, 0, &spans);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 31));

    n = lex_whole_view(utest_fixture->doc, 1, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 8));

    n = lex_whole_view(utest_fixture->doc, 2, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_CONST, kind_at(spans, n, 3));

    n = lex_whole_view(utest_fixture->doc, 3, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 19));

    n = lex_whole_view(utest_fixture->doc, 4, &spans);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));

    n = lex_whole_view(utest_fixture->doc, 5, &spans);
    EXPECT_EQ(BRD_LEX_K_CONST, kind_at(spans, n, 0));
}

UTEST_F(LexFixture, winscp_kinds)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
        "# comment\n"
        "option batch abort\n"
        "synchronize remote -mirror -nopreservetime\n"
        "put \"file name\" /tmp/\n",
        BRD_LANG_WINSCP));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole_view(utest_fixture->doc, 0, &spans);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));

    n = lex_whole_view(utest_fixture->doc, 1, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 7));
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 13));

    n = lex_whole_view(utest_fixture->doc, 2, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_CONST, kind_at(spans, n, 12));
    EXPECT_EQ(BRD_LEX_K_ATTR, kind_at(spans, n, 19));
    EXPECT_EQ(BRD_LEX_K_ATTR, kind_at(spans, n, 27));

    n = lex_whole_view(utest_fixture->doc, 3, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_STRING, kind_at(spans, n, 4));
}

UTEST_F(LexFixture, nginx_kinds)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
        "user www-data;\n"
        "worker_processes auto;\n"
        "http {\n"
        "    root /var/www;\n"
        "    try_files $uri =404;\n"
        "    # note\n"
        "}\n",
        BRD_LANG_NGINX));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole_view(utest_fixture->doc, 0, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));

    n = lex_whole_view(utest_fixture->doc, 1, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_CONST, kind_at(spans, n, 17));

    n = lex_whole_view(utest_fixture->doc, 2, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));

    n = lex_whole_view(utest_fixture->doc, 3, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 4));

    n = lex_whole_view(utest_fixture->doc, 4, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 4));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 14));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 20));

    n = lex_whole_view(utest_fixture->doc, 5, &spans);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 4));
}

UTEST_F(LexFixture, apache_kinds)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
        "<VirtualHost *:80>\n"
        "    ServerName example.com\n"
        "    Require all granted\n"
        "    ErrorLog ${APACHE_LOG_DIR}/error.log\n"
        "</VirtualHost>\n",
        BRD_LANG_APACHE));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole_view(utest_fixture->doc, 0, &spans);
    EXPECT_EQ(BRD_LEX_K_TAG, kind_at(spans, n, 1));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 15));

    n = lex_whole_view(utest_fixture->doc, 1, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 4));

    n = lex_whole_view(utest_fixture->doc, 2, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 4));
    EXPECT_EQ(BRD_LEX_K_CONST, kind_at(spans, n, 12));
    EXPECT_EQ(BRD_LEX_K_CONST, kind_at(spans, n, 16));

    n = lex_whole_view(utest_fixture->doc, 3, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 4));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 13));

    n = lex_whole_view(utest_fixture->doc, 4, &spans);
    EXPECT_EQ(BRD_LEX_K_TAG, kind_at(spans, n, 2));
}

UTEST_F(LexFixture, ssh_kinds)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
        "Host bastion\n"
        "    HostName 10.0.0.5\n"
        "    StrictHostKeyChecking ask\n"
        "    ProxyCommand ssh -W %h:%p jump\n"
        "# comment\n"
        "    User git\n",
        BRD_LANG_SSH));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole_view(utest_fixture->doc, 0, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));

    n = lex_whole_view(utest_fixture->doc, 1, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 4));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 13));

    n = lex_whole_view(utest_fixture->doc, 2, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 4));
    EXPECT_EQ(BRD_LEX_K_CONST, kind_at(spans, n, 26));

    n = lex_whole_view(utest_fixture->doc, 3, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 4));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 24));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 27));

    n = lex_whole_view(utest_fixture->doc, 4, &spans);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));

    n = lex_whole_view(utest_fixture->doc, 5, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 4));
}

UTEST_F(LexFixture, systemd_kinds)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
        "[Unit]\n"
        "Description=Demo %i\n"
        "[Service]\n"
        "ExecStart=/usr/bin/app --flag\n"
        "Restart=on-failure\n"
        "TimeoutSec=10\n"
        "# comment\n"
        "ExecReload=/bin/kill -HUP $MAINPID\n",
        BRD_LANG_SYSTEMD));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole_view(utest_fixture->doc, 0, &spans);
    EXPECT_EQ(BRD_LEX_K_TAG, kind_at(spans, n, 1));

    n = lex_whole_view(utest_fixture->doc, 1, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 17));

    n = lex_whole_view(utest_fixture->doc, 2, &spans);
    EXPECT_EQ(BRD_LEX_K_TAG, kind_at(spans, n, 1));

    n = lex_whole_view(utest_fixture->doc, 3, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));

    n = lex_whole_view(utest_fixture->doc, 4, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(0, kind_at(spans, n, 8));   /* on-failure stays plain */

    n = lex_whole_view(utest_fixture->doc, 5, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 11));

    n = lex_whole_view(utest_fixture->doc, 6, &spans);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));

    n = lex_whole_view(utest_fixture->doc, 7, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 0));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 26));
}

UTEST_F(LexFixture, samba_kinds)
{
    ASSERT_TRUE(open_cstr(utest_fixture,
        "[global]\n"
        "; comment\n"
        "   workgroup = WORKGROUP\n"
        "   log file = /var/log/samba/log.%m\n"
        "   read only = no\n"
        "   max log size = 1000\n",
        BRD_LANG_SAMBA));
    const BrdLexSpan *spans = NULL;
    int n = lex_whole_view(utest_fixture->doc, 0, &spans);
    EXPECT_EQ(BRD_LEX_K_TAG, kind_at(spans, n, 1));

    n = lex_whole_view(utest_fixture->doc, 1, &spans);
    EXPECT_EQ(BRD_LEX_K_COMMENT, kind_at(spans, n, 0));

    n = lex_whole_view(utest_fixture->doc, 2, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 3));

    n = lex_whole_view(utest_fixture->doc, 3, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 3));
    EXPECT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 33));

    n = lex_whole_view(utest_fixture->doc, 4, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 3));
    EXPECT_EQ(BRD_LEX_K_CONST, kind_at(spans, n, 15));

    n = lex_whole_view(utest_fixture->doc, 5, &spans);
    EXPECT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 3));
    EXPECT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 18));
}

UTEST_F(LexFixture, bounds)
{
    ASSERT_TRUE(open_cstr(utest_fixture, "1\n", BRD_LANG_JSON));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = (const BrdLexSpan *)1;
    BrdLexTier tier = BRD_LEX_TIER_B;
    EXPECT_EQ(0, lex_row(doc, -1, 0, 0, &spans, &tier));
    EXPECT_EQ(BRD_LEX_TIER_NONE, tier);
    EXPECT_TRUE(spans == NULL);
    EXPECT_EQ(0, lex_row(doc, doc->line_count, 0, 0, &spans, &tier));

    uint32_t len = brd_doc_line_len(doc, 0);
    int n = lex_row(doc, 0, len + 5, len + 9, &spans, &tier);
    EXPECT_EQ(0, n);
    EXPECT_EQ(BRD_LEX_TIER_B, tier);
}

UTEST(lex, lang_brackets_and_auto_pairs)
{
    int count = -1;
    const BrdLangBracketPair *br = brd_lang_brackets(BRD_LANG_JSON, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(2, count);
    EXPECT_STREQ("{", br[0].open);
    EXPECT_STREQ("}", br[0].close);
    EXPECT_EQ(1u, (unsigned)br[0].open_len);
    EXPECT_EQ(1u, (unsigned)br[0].close_len);
    EXPECT_STREQ("[", br[1].open);

    br = brd_lang_brackets(BRD_LANG_HTML, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(3, count);
    EXPECT_STREQ("<!--", br[0].open);
    EXPECT_STREQ("-->", br[0].close);
    EXPECT_EQ(4u, (unsigned)br[0].open_len);
    EXPECT_EQ(3u, (unsigned)br[0].close_len);

    br = brd_lang_brackets(BRD_LANG_XML, &count);
    ASSERT_TRUE(br != NULL);
    int angle = -1;
    for (int i = 0; i < count; i++)
        if (br[i].open_len == 1 && br[i].open[0] == '<') angle = i;
    ASSERT_TRUE(angle >= 0);
    EXPECT_STREQ(">", br[angle].close);

    br = brd_lang_brackets(BRD_LANG_JS, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_STREQ("${", br[0].open);
    EXPECT_EQ(2u, (unsigned)br[0].open_len);

    EXPECT_TRUE(brd_lang_brackets(BRD_LANG_CSV, &count) == NULL);
    EXPECT_EQ(0, count);
    EXPECT_TRUE(brd_lang_brackets(BRD_LANG_NONE, &count) == NULL);
    EXPECT_EQ(0, count);
    br = brd_lang_brackets(BRD_LANG_INI, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(3, count);
    br = brd_lang_brackets(BRD_LANG_BAT, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(3, count);

    const BrdLangAutoPair *au = brd_lang_auto_pairs(BRD_LANG_CSS, &count);
    ASSERT_TRUE(au != NULL);
    EXPECT_EQ(5, count);
    int quote = -1;
    for (int i = 0; i < count; i++)
        if (au[i].open[0] == '"') quote = i;
    ASSERT_TRUE(quote >= 0);
    EXPECT_EQ(3u, (unsigned)au[quote].not_in);

    au = brd_lang_auto_pairs(BRD_LANG_PS, &count);
    ASSERT_TRUE(au != NULL);
    int heredoc = -1;
    for (int i = 0; i < count; i++)
        if (au[i].open[0] == '@' && au[i].open[1] == '\'') heredoc = i;
    ASSERT_TRUE(heredoc >= 0);
    EXPECT_STREQ("\n'@", au[heredoc].close);
    EXPECT_EQ(3u, (unsigned)au[heredoc].not_in);

    EXPECT_TRUE(brd_lang_auto_pairs(BRD_LANG_INI, &count) == NULL);
    EXPECT_EQ(0, count);

    br = brd_lang_brackets(BRD_LANG_YAML, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(3, count);
    EXPECT_STREQ("{", br[0].open);
    au = brd_lang_auto_pairs(BRD_LANG_YAML, &count);
    ASSERT_TRUE(au != NULL);
    EXPECT_EQ(6, count);

    br = brd_lang_brackets(BRD_LANG_SHADERLAB, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(3, count);
    au = brd_lang_auto_pairs(BRD_LANG_HLSL, &count);
    ASSERT_TRUE(au != NULL);
    EXPECT_EQ(4, count);
    au = brd_lang_auto_pairs(BRD_LANG_HAXE, &count);
    ASSERT_TRUE(au != NULL);
    EXPECT_EQ(5, count);
    br = brd_lang_brackets(BRD_LANG_AS3, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(3, count);

    br = brd_lang_brackets(BRD_LANG_REG, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(3, count);
    EXPECT_STREQ("[", br[0].open);
    au = brd_lang_auto_pairs(BRD_LANG_REG, &count);
    ASSERT_TRUE(au != NULL);
    EXPECT_EQ(4, count);

    br = brd_lang_brackets(BRD_LANG_CMAKE, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(7, count);
    EXPECT_STREQ("${", br[0].open);
    EXPECT_EQ(2u, (unsigned)br[0].open_len);
    au = brd_lang_auto_pairs(BRD_LANG_CMAKE, &count);
    ASSERT_TRUE(au != NULL);
    EXPECT_EQ(8, count);

    br = brd_lang_brackets(BRD_LANG_WINSCP, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(3, count);
    au = brd_lang_auto_pairs(BRD_LANG_WINSCP, &count);
    ASSERT_TRUE(au != NULL);
    EXPECT_EQ(5, count);

    br = brd_lang_brackets(BRD_LANG_NGINX, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(3, count);
    br = brd_lang_brackets(BRD_LANG_APACHE, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(3, count);
    br = brd_lang_brackets(BRD_LANG_SAMBA, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(1, count);
    EXPECT_STREQ("[", br[0].open);
    br = brd_lang_brackets(BRD_LANG_SYSTEMD, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(1, count);
    EXPECT_STREQ("[", br[0].open);
    EXPECT_TRUE(brd_lang_brackets(BRD_LANG_SSH, &count) == NULL);
    EXPECT_EQ(0, count);
    au = brd_lang_auto_pairs(BRD_LANG_SSH, &count);
    ASSERT_TRUE(au != NULL);
    EXPECT_EQ(1, count);

    br = brd_lang_brackets(BRD_LANG_CPP, &count);
    ASSERT_TRUE(br != NULL);
    EXPECT_EQ(3, count);
    EXPECT_STREQ("{", br[0].open);
    au = brd_lang_auto_pairs(BRD_LANG_CPP, &count);
    ASSERT_TRUE(au != NULL);
    EXPECT_EQ(7, count);
    int block_comment = -1, doc_comment = -1;
    for (int i = 0; i < count; i++) {
        if (au[i].open_len == 2 && au[i].open[0] == '/'
            && au[i].open[1] == '*')
            block_comment = i;
        if (au[i].open_len == 3 && au[i].open[2] == '*')
            doc_comment = i;
    }
    ASSERT_TRUE(block_comment >= 0);
    EXPECT_STREQ("*/", au[block_comment].close);
    EXPECT_EQ(3u, (unsigned)au[block_comment].not_in);
    ASSERT_TRUE(doc_comment >= 0);
    EXPECT_STREQ(" */", au[doc_comment].close);
    EXPECT_EQ(1u, (unsigned)au[doc_comment].not_in);
}

#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
UTEST_F(LexFixture, reverse_lookbehind_matches_forward)
{
    static const char text[] =
        "#include <vector>\n"
        "namespace ns {\n"
        "template <typename T>\n"
        "class Box : public Base<T> {\n"
        "public:\n"
        "    std::vector<T> values;\n"
        "    int f(const T &v) { return v->x; }\n"
        "};\n"
        "static const char *s = \"text\";\n"
        "}\n";
    brd_lex_vm_debug_set_rev(true);
    ASSERT_TRUE(open_cstr(utest_fixture, text, BRD_LANG_CPP));
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(brd_lex_scan_to(doc, doc->line_count - 1, UINT32_MAX));
    ASSERT_TRUE(brd_lex_vm_debug_rev_matches() > 0);

    int rows = doc->line_count;
    int *counts = (int *)calloc((size_t)rows, sizeof(*counts));
    BrdLexSpan **spans = (BrdLexSpan **)calloc((size_t)rows, sizeof(*spans));
    ASSERT_TRUE(counts != NULL && spans != NULL);
    for (int r = 0; r < rows; r++) {
        const BrdLexSpan *sp = NULL;
        int n = lex_whole(doc, r, &sp);
        ASSERT_TRUE(n >= 0);
        counts[r] = n;
        if (n > 0) {
            spans[r] = (BrdLexSpan *)malloc(sizeof(*sp) * (size_t)n);
            ASSERT_TRUE(spans[r] != NULL);
            memcpy(spans[r], sp, sizeof(*sp) * (size_t)n);
        }
    }

    brd_lex_vm_debug_set_rev(false);
    brd_lex_detach(doc);
    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_CPP));
    ASSERT_TRUE(brd_lex_scan_to(doc, doc->line_count - 1, UINT32_MAX));
    int bad = 0;
    for (int r = 0; r < rows; r++) {
        const BrdLexSpan *sp = NULL;
        int n = lex_whole(doc, r, &sp);
        if (n != counts[r]) {
            bad++;
            continue;
        }
        for (int i = 0; i < n; i++) {
            if (sp[i].start != spans[r][i].start
                || sp[i].end != spans[r][i].end
                || sp[i].kind != spans[r][i].kind) {
                bad++;
                break;
            }
        }
    }
    brd_lex_vm_debug_set_rev(true);
    for (int r = 0; r < rows; r++) free(spans[r]);
    free(spans);
    free(counts);
    EXPECT_EQ(0, bad);
}

UTEST_F(LexFixture, ws_run_memo_preserves_spans)
{
    static const char text[] =
        "void f()\n"
        "{\n"
        "                                        x = 1;\n"
        "}\n";
    brd_lex_vm_debug_set_ws_run(true);
    ASSERT_TRUE(open_cstr(utest_fixture, text, BRD_LANG_CPP));
    BrdDoc *doc = utest_fixture->doc;
    const BrdLexSpan *spans = NULL;
    int n = lex_whole(doc, 2, &spans);
    ASSERT_TRUE(n > 0);
    ASSERT_TRUE(spans != NULL);
    BrdLexSpan *want = (BrdLexSpan *)malloc(sizeof(*want) * (size_t)n);
    ASSERT_TRUE(want != NULL);
    memcpy(want, spans, sizeof(*want) * (size_t)n);
    ASSERT_TRUE(brd_lex_vm_debug_ws_run_skips() > 0);

    brd_lex_vm_debug_set_ws_run(false);
    brd_lex_detach(doc);
    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_CPP));
    const BrdLexSpan *plain = NULL;
    int np = lex_whole(doc, 2, &plain);
    brd_lex_vm_debug_set_ws_run(true);

    ASSERT_EQ(n, np);
    for (int i = 0; i < n; i++) {
        ASSERT_EQ(want[i].start, plain[i].start);
        ASSERT_EQ(want[i].end, plain[i].end);
        ASSERT_EQ(want[i].kind, plain[i].kind);
    }
    free(want);
}
#endif

UTEST_MAIN();
