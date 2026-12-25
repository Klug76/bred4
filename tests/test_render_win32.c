/*
 * tests/test_render_win32.c — grid-width integration test through the
 * real renderer seam (real DWrite fonts, spans driven by the core map).
 * Verifies the M2 acceptance: CJK/emoji occupy exactly 2 cells, escapes
 * exactly 1, on constructed lines and on the foo.txt/frames.txt assets.
 */

#include <windows.h>
#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/brd_grid.h"
#include "core/brd_bracket.h"
#include "core/lex/brd_lex.h"
#include "core/diag/brd_diag.h"
#include "platform/win32/render/win_edit_renderer.h"
#include "platform/win32/d2d_com/win_d2d_wrap.h"
#include "platform/win32/win_log.h"
#include "test_vmem.h"
#include "test_assets.h"
#include "test_timing.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

static HWND g_wnd;
static const EditRendererVtbl *g_vt;
static EditRenderer *g_ren;

static int hit_col(EditRenderer *r, const BrdView *view, int row, float x)
{
    return g_vt->pixel_to_col(r, view, row, x, NULL);
}

static float col_x(EditRenderer *r, const BrdView *view, int row, int col)
{
    return g_vt->col_to_x(r, view, row, col, NULL);
}

static int hit_col_slice(EditRenderer *r, const BrdView *view, int row,
                         uint32_t vrow, uint32_t first, uint32_t span,
                         uint32_t start_byte, uint32_t end_byte, float x)
{
    return g_vt->pixel_to_col_slice(r, view, row, vrow, first, span,
                                    start_byte, end_byte, x, NULL);
}

static BrdDoc *wrapped_doc(FloPool **out_pool, uint32_t cells);
static BrdDoc *mem_doc(const char *text, FloPool *pool, BrdFile **file_out);

#ifdef _DEBUG
#include <crtdbg.h>
static void crt_reports_to_stderr(void)
{
    /* unattended runs: CRT debug checks pop a dialog and abort; route
     * them to stderr instead */
    for (int kind = _CRT_WARN; kind <= _CRT_ASSERT; kind++) {
        _CrtSetReportMode(kind, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR);
    }
}
#endif

/* Several cases raise the log level to force the debug-gated renderer
 * diagnostics; the fixture restores it even when an assert returns early.
 * The set name stays "render" so the full test names, and the ctest
 * --filter prefixes built on them, do not change. */
struct render { WinLogLevel level; };

UTEST_F_SETUP(render)
{
    (void)utest_result;
    utest_fixture->level = win_log_get_level();
}

UTEST_F_TEARDOWN(render)
{
    (void)utest_result;
    win_log_set_level(utest_fixture->level);
}

static bool ensure_renderer(void)
{
    if (g_ren) return true;
#ifdef _DEBUG
    crt_reports_to_stderr();
#endif
    win_log_init();
    /* BRED4_RENDERER=d3d runs the whole suite on the flip target; the
     * default keeps the D2D HWND target so the suite is machine-neutral. */
    const char *backend = getenv("BRED4_RENDERER");
    if (backend && backend[0]) {
        if (_stricmp(backend, "d3d") == 0)
            brd_render_set_backend(BRD_RENDER_BACKEND_D3D);
        else if (_stricmp(backend, "auto") == 0)
            brd_render_set_backend(BRD_RENDER_BACKEND_AUTO);
    }
    g_vt = win_edit_renderer_d2d();

    WNDCLASSEXW wc = { 0 };
    wc.cbSize       = sizeof(wc);
    wc.lpfnWndProc  = DefWindowProcW;
    wc.hInstance    = GetModuleHandleW(NULL);
    wc.lpszClassName = L"Bred4RenderTest";
    RegisterClassExW(&wc);

    g_wnd = CreateWindowExW(0, L"Bred4RenderTest", NULL,
                            WS_OVERLAPPEDWINDOW, 0, 0, 1200, 400,
                            NULL, NULL, wc.hInstance, NULL);
    if (!g_wnd) return false;
    g_ren = g_vt->create(g_wnd, 96);
    return g_ren != NULL;
}

/* Append a line built from internal bytes, then split it off. */
static void add_line(BrdDoc *doc, const uint8_t *bytes, uint32_t len)
{
    int row = doc->line_count - 1;
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, row, 0, bytes, len, &ei, &nr, &nc);
    brd_doc_enter(doc, row, (int)len, &ei, &nr, &nc);
}

/* `rows` identical LF-terminated lines. The caller closes doc, then
 * doc->file, then the returned pool. */
static BrdDoc *uniform_doc(const char *line, int rows, FloPool **out_pool)
{
    size_t ll = strlen(line);
    size_t n  = (ll + 1) * (size_t)rows;
    uint8_t *raw = (uint8_t *)malloc(n + 2);
    if (!raw) return NULL;
    for (int i = 0; i < rows; i++) {
        memcpy(raw + (ll + 1) * (size_t)i, line, ll);
        raw[(ll + 1) * (size_t)i + ll] = '\n';
    }
    raw[n] = raw[n + 1] = 0;

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(raw, (uint32_t)n);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    if (!doc) {
        brd_file_close(file);
        flo_pool_destroy(pool);
        return NULL;
    }
    *out_pool = pool;
    return doc;
}

static float step_width(BrdView *view, int row, uint32_t col, uint32_t next)
{
    float a = col_x(g_ren, view, row, (int)col);
    float b = col_x(g_ren, view, row, (int)next);
    return b - a;
}

static float cell_w(void)
{
    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, NULL, &cw, &lh, &pl, &pt, &pr);
    return cw;
}

/* Text-area origin in client px (gutter + left pad). */
static float origin_x(const BrdView *view)
{
    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, view->doc, &cw, &lh, &pl, &pt, &pr);
    return pl;
}

static EditRenderer *extra_renderer(UINT dpi, HWND *wnd_out)
{
    HWND w = CreateWindowExW(0, L"Bred4RenderTest", NULL,
                             WS_OVERLAPPEDWINDOW, 0, 0, 600, 200,
                             NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!w) return NULL;
    EditRenderer *r = g_vt->create(w, dpi);
    if (!r) {
        DestroyWindow(w);
        return NULL;
    }
    *wnd_out = w;
    return r;
}

/* Mixed EOL in the assets means a physical line is not a doc row. */
static int find_row(BrdDoc *doc, const char *needle)
{
    size_t nlen = strlen(needle);
    for (int row = 0; row < doc->line_count; row++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, row);
        for (uint32_t i = 0; i + nlen <= lb.len; i++)
            if (memcmp(lb.ptr + i, needle, nlen) == 0)
                return row;
    }
    return -1;
}

UTEST(render, map_widths)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = brd_doc_new(pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(1, doc->line_count);

    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = false };

    /* CJK: one cluster, 3 bytes, 2 cells */
    static const uint8_t cjk[] = { 0xE4, 0xBD, 0xA0, 'a' };       /* 你a */
    add_line(doc, cjk, sizeof(cjk));
    ASSERT_EQ(3, g_vt->col_step(g_ren, &view, 0, 0, +1));
    ASSERT_EQ(4, g_vt->col_step(g_ren, &view, 0, 3, +1));
    ASSERT_LT(fabsf(step_width(&view, 0, 0, 3) - 2.0f * cell_w()), 0.2f);

    /* astral emoji: one cluster, 4 bytes, 2 cells */
    static const uint8_t emoji[] = { 0xF0, 0x9F, 0x9A, 0x80, 'x' }; /* 🚀x */
    add_line(doc, emoji, sizeof(emoji));
    ASSERT_EQ(4, g_vt->col_step(g_ren, &view, 1, 0, +1));
    ASSERT_EQ(5, g_vt->col_step(g_ren, &view, 1, 4, +1));
    ASSERT_LT(fabsf(step_width(&view, 1, 0, 4) - 2.0f * cell_w()), 0.2f);

    /* byte escape: one cluster, 3 bytes, exactly 1 cell */
    static const uint8_t esc[] = { 0xED, 0xB3, 0xBF, 'x' };
    add_line(doc, esc, sizeof(esc));
    ASSERT_EQ(3, g_vt->col_step(g_ren, &view, 2, 0, +1));
    ASSERT_LT(fabsf(step_width(&view, 2, 0, 3) - cell_w()), 0.2f);

    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

/* An unlisted-script letter in a line that would otherwise take the
 * all-simple fast path: the core map must reserve two cells, and the
 * glyph must stay inside its slot instead of overrunning "b". */
UTEST(render, malayalam_letter_two_cells)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = brd_doc_new(pool);
    ASSERT_TRUE(doc != NULL);

    /* a + MALAYALAM LETTER UU (U+0D0A) + b; the literal split keeps the
     * hex escape from swallowing the following 'b' */
    static const uint8_t line[] = "a\xE0\xB4\x8A" "b";
    add_line(doc, line, sizeof(line) - 1);

    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = false };
    float cw = cell_w();
    float origin = origin_x(&view);

    ASSERT_EQ(1, g_vt->col_step(g_ren, &view, 0, 0, +1));
    ASSERT_EQ(4, g_vt->col_step(g_ren, &view, 0, 1, +1));
    ASSERT_EQ(5, g_vt->col_step(g_ren, &view, 0, 4, +1));
    ASSERT_LT(fabsf(step_width(&view, 0, 0, 1) - cw), 0.1f);
    ASSERT_LT(fabsf(step_width(&view, 0, 1, 4) - 2.0f * cw), 0.3f);
    ASSERT_LT(fabsf(step_width(&view, 0, 4, 5) - cw), 0.1f);

    BrdGlyphPos pos[32];
    uint32_t n = g_vt->record_row_glyphs(g_ren, &view, 0, pos, 32);
    ASSERT_TRUE(n > 0);
    bool found = false;
    for (uint32_t i = 0; i < n; i++) {
        ASSERT_TRUE(pos[i].valid_right > pos[i].valid_left);
        ASSERT_GE(pos[i].x, pos[i].valid_left - 0.65f);
        ASSERT_LE(pos[i].x + pos[i].adv, pos[i].valid_right + 0.65f);
        if (pos[i].text_pos == 1) {
            found = true;
            ASSERT_GE(pos[i].valid_right - pos[i].valid_left, 1.9f * cw);
        }
    }
    ASSERT_TRUE(found);

    ASSERT_EQ(4u, brd_grid_line_cells(doc, 0));
    brd_cells_recompute_max(doc);
    ASSERT_EQ(4u, doc->max_cells);
    ASSERT_EQ(3u, brd_grid_cell_of_col(doc, 0, 4));

    ASSERT_EQ(1, hit_col(g_ren, &view, 0, origin + 1.5f * cw));
    ASSERT_EQ(4, hit_col(g_ren, &view, 0, origin + 2.5f * cw));
    ASSERT_EQ(5, hit_col(g_ren, &view, 0, origin + 3.75f * cw));
    ASSERT_LT(fabsf(col_x(g_ren, &view, 0, 4)
                    - (origin + 3.0f * cw)), 0.3f);

    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

/* A failed row cache must be distinguishable from a valid line start. */
UTEST(render, hit_test_status_reports_cache_failure)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = brd_doc_new(pool);
    ASSERT_TRUE(doc != NULL);
    add_line(doc, (const uint8_t *)"abc", 3);

    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = false };
    float origin = origin_x(&view);

    bool ok = true;
    int col = g_vt->pixel_to_col(g_ren, &view, 2, origin + 1.0f, &ok);
    ASSERT_FALSE(ok);
    ASSERT_EQ(0, col);

    ok = true;
    float x = g_vt->col_to_x(g_ren, &view, 2, 0, &ok);
    ASSERT_FALSE(ok);
    ASSERT_LT(fabsf(x - origin), 0.01f);

    ok = false;
    col = g_vt->pixel_to_col(g_ren, &view, 0, origin + 1.0f, &ok);
    ASSERT_TRUE(ok);
    ASSERT_EQ(0, col);

    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

/* Reported regressions: foo3's baseless invisibles and foo4's number
 * forms. Both used to rely on measured widths; the map must reserve the
 * same cells the fallback glyphs need. */
UTEST(render, width_regressions)
{
    ASSERT_TRUE(ensure_renderer());

    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("foo3.txt", &len);
    if (!raw) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(raw, len);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);

    float cw = cell_w();
    int row3 = find_row(doc, "invis: a");
    ASSERT_GE(row3, 0);
    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = true };
    ASSERT_EQ(16u, brd_grid_line_cells(doc, row3));
    ASSERT_LT(fabsf(step_width(&view, row3, 0, 3) - 2.0f * cw), 0.2f);
    ASSERT_LT(fabsf(step_width(&view, row3, 11, 14) - 2.0f * cw), 0.2f);
    ASSERT_LT(fabsf(step_width(&view, row3, 15, 18) - 2.0f * cw), 0.2f);

    BrdGlyphPos pos[64];
    uint32_t n = g_vt->record_row_glyphs(g_ren, &view, row3, pos, 64);
    ASSERT_TRUE(n > 0);
    bool zwnj = false, bom = false, zwj = false;
    for (uint32_t i = 0; i < n; i++) {
        if (pos[i].text_pos == 0) {
            zwnj = true;
            ASSERT_GE(pos[i].valid_right - pos[i].valid_left, 1.9f * cw);
        }
        if (pos[i].text_pos == 9) {
            bom = true;
            ASSERT_GE(pos[i].valid_right - pos[i].valid_left, 1.9f * cw);
        }
        if (pos[i].text_pos == 11) {
            zwj = true;
            ASSERT_GE(pos[i].valid_right - pos[i].valid_left, 1.9f * cw);
        }
    }
    ASSERT_TRUE(zwnj);
    ASSERT_TRUE(bom);
    ASSERT_TRUE(zwj);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);

    raw = asset_open_or_skip("foo4.txt", &len);
    if (!raw) return;
    pool = flo_pool_create(4, test_vmem_ops());
    file = brd_file_from_mem(raw, len);
    doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);

    int row4 = find_row(doc, "Line 16: Numbers:");
    ASSERT_GE(row4, 0);
    view = (BrdView){ .doc = doc, .h_scroll = 0, .show_invisibles = false };
    ASSERT_EQ(57u, brd_grid_line_cells(doc, row4));
    ASSERT_LT(fabsf(step_width(&view, row4, 18, 21) - cw), 0.2f);
    ASSERT_LT(fabsf(step_width(&view, row4, 49, 52) - 2.0f * cw), 0.2f);
    ASSERT_LT(fabsf(step_width(&view, row4, 59, 62) - 2.0f * cw), 0.2f);
    ASSERT_LT(fabsf(step_width(&view, row4, 75, 78) - 2.0f * cw), 0.2f);

    ASSERT_EQ(29u, brd_grid_cell_of_col(doc, row4, 49));
    ASSERT_EQ(49u, brd_grid_col_of_cell(doc, row4, 29));
    ASSERT_EQ(36u, brd_grid_cell_of_col(doc, row4, 59));
    ASSERT_EQ(59u, brd_grid_col_of_cell(doc, row4, 36));

    n = g_vt->record_row_glyphs(g_ren, &view, row4, pos, 64);
    ASSERT_TRUE(n > 0);
    bool circled = false, paren = false, roman = false;
    for (uint32_t i = 0; i < n; i++) {
        if (pos[i].text_pos == 18) {
            circled = true;
            ASSERT_LT(fabsf((pos[i].valid_right - pos[i].valid_left) - cw),
                      0.1f);
        }
        if (pos[i].text_pos == 29) {
            paren = true;
            ASSERT_GE(pos[i].valid_right - pos[i].valid_left, 1.9f * cw);
        }
        if (pos[i].text_pos == 33) {
            roman = true;
            ASSERT_GE(pos[i].valid_right - pos[i].valid_left, 1.9f * cw);
        }
    }
    ASSERT_TRUE(circled);
    ASSERT_TRUE(paren);
    ASSERT_TRUE(roman);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* Left/Right at the far end of a windowed (>8000-byte) line: the caret
 * col is past the map window, so the step must resolve the true
 * previous cluster, not the drawn window's edge cluster. */
UTEST(render, col_step_line_end_windowed)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = brd_doc_new(pool);
    ASSERT_TRUE(doc != NULL);

    const uint32_t n = 12000;
    uint8_t *buf = (uint8_t *)malloc(n);
    ASSERT_TRUE(buf != NULL);
    memset(buf, 'a', n);
    add_line(doc, buf, n);
    free(buf);

    BrdView view = { .doc = doc, .h_scroll = 11000, .show_invisibles = false };
    ASSERT_EQ((int)n, g_vt->col_step(g_ren, &view, 0, (int)n, +1));
    ASSERT_EQ((int)(n - 1), g_vt->col_step(g_ren, &view, 0, (int)n, -1));
    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

UTEST_F(render, foo_asset_clusters)
{
    (void)utest_fixture;
    ASSERT_TRUE(ensure_renderer());
    win_log_set_level(WIN_LOG_TRACE);

    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("foo.txt", &len);
    if (!raw) {
        printf("foo.txt not found (missing checked-in asset)\n");
        return;
    }

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(raw, len);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = false };

    /* row 1: "你 🚀" -> 你(2 cells) + space(1) + rocket(2 cells) */
    ASSERT_EQ(3, g_vt->col_step(g_ren, &view, 1, 0, +1));
    ASSERT_EQ(4, g_vt->col_step(g_ren, &view, 1, 3, +1));
    ASSERT_EQ(8, g_vt->col_step(g_ren, &view, 1, 4, +1));
    ASSERT_LT(fabsf(step_width(&view, 1, 0, 8) - 5.0f * cell_w()), 0.3f);

    /* row 2: "🇯🇵 好" -> the flag pair is ONE cluster of 2 cells */
    ASSERT_EQ(8, g_vt->col_step(g_ren, &view, 2, 0, +1));
    ASSERT_LT(fabsf(step_width(&view, 2, 0, 8) - 2.0f * cell_w()), 0.2f);

    /* row 3: ZWJ family 👩‍💻 is one cluster, one cell run per
     * component emoji (legacy path draws them separately) */
    ASSERT_EQ(11, g_vt->col_step(g_ren, &view, 3, 0, +1));
    ASSERT_LT(fabsf(step_width(&view, 3, 0, 11) - 4.0f * cell_w()), 0.3f);

    /* paint the row: the wrap debug log exposes how the ZWJ chain was
     * shaped (merged into one group vs component groups) and that the
     * drawn advances fill the whole 4-cell span */
    g_vt->draw(g_ren, g_wnd, &view);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

UTEST(render, emoji_sandwich_row)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = brd_doc_new(pool);
    ASSERT_TRUE(doc != NULL);

    /* Cyrillic A + JP flag + Cyrillic BE + CJK cat + Cyrillic VE + fire + Cyrillic GHE: the sandwich
     * case — narrow and 2-cell clusters must strictly alternate */
    static const uint8_t line[] =
        "\xD0\x90" "\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5" "\xD0\x91"
        "\xE7\x8C\xAB" "\xD0\x92" "\xF0\x9F\x94\xA5" "\xD0\x93";
    add_line(doc, line, sizeof(line) - 1);

    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = false };
    static const uint32_t want_step[] = { 2, 8, 2, 3, 2, 4, 2 };
    static const uint16_t want_cells[] = { 1, 2, 1, 2, 1, 2, 1 };
    uint32_t col = 0;
    for (size_t i = 0; i < 7; i++) {
        uint32_t next = (uint32_t)g_vt->col_step(g_ren, &view, 0, (int)col, +1);
        ASSERT_EQ((int)(col + want_step[i]), (int)next);
        ASSERT_LT(fabsf(step_width(&view, 0, col, next)
                        - (float)want_cells[i] * cell_w()), 0.3f);
        col = next;
    }

    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

/* Placement of a color run inside its grid box: the reported emoji case
 * (Segoe UI Emoji advances 2.54 cells against a 2-cell slot) must be
 * scaled, a narrower run centered, an equal one left alone. */
UTEST(render, color_cluster_fit)
{
    const float box = 17.333f;
    const float nat = 21.969f;   /* one emoji glyph at 12 pt / 96 dpi */
    float x = 0.0f, scale = 0.0f;

    brd_dw_debug_color_run_fit(72.0f, box, nat, &x, &scale);
    ASSERT_LT(fabsf(x - 72.0f), 1e-4f);
    ASSERT_LT(fabsf(scale - box / nat), 1e-4f);
    /* the fitted run fills the box exactly */
    ASSERT_LT(fabsf(x + nat * scale - (72.0f + box)), 0.01f);

    brd_dw_debug_color_run_fit(72.0f, box, 8.0f, &x, &scale);
    ASSERT_EQ(1.0f, scale);
    ASSERT_LT(fabsf(x - (72.0f + (box - 8.0f) * 0.5f)), 1e-4f);

    brd_dw_debug_color_run_fit(72.0f, box, box, &x, &scale);
    ASSERT_EQ(1.0f, scale);
    ASSERT_LT(fabsf(x - 72.0f), 1e-4f);

    brd_dw_debug_color_run_fit(72.0f, box, box + 0.25f, &x, &scale);
    ASSERT_LT(scale, 1.0f);
    ASSERT_LT(fabsf(scale - box / (box + 0.25f)), 1e-4f);

    brd_dw_debug_color_run_fit(72.0f, box, 0.0f, &x, &scale);
    ASSERT_EQ(1.0f, scale);
    ASSERT_LT(fabsf(x - 72.0f), 1e-4f);

    brd_dw_debug_color_run_fit(72.0f, 0.0f, nat, &x, &scale);
    ASSERT_EQ(1.0f, scale);
    ASSERT_LT(fabsf(x - 72.0f), 1e-4f);
}

UTEST(render, skin_tone_row)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = brd_doc_new(pool);
    ASSERT_TRUE(doc != NULL);

    /* thumbs up + medium skin tone: GB9 Extend pair, one cluster of
     * exactly 2 cells — the modifier must not occupy its own cells */
    static const uint8_t line[] = "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD" "x";
    add_line(doc, line, sizeof(line) - 1);

    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = false };
    ASSERT_EQ(8, g_vt->col_step(g_ren, &view, 0, 0, +1));
    ASSERT_EQ(9, g_vt->col_step(g_ren, &view, 0, 8, +1));
    ASSERT_LT(fabsf(step_width(&view, 0, 0, 8) - 2.0f * cell_w()), 0.3f);

    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

UTEST(render, invisible_clusters_hold_cells)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = brd_doc_new(pool);
    ASSERT_TRUE(doc != NULL);

    /* "a" + FEFF + "b" + ZWJ + "c": baseless invisibles are drawn as the
     * wide U+FFFD substitute, so each takes two cells */
    static const uint8_t line[] = "a\xEF\xBB\xBF" "b\xE2\x80\x8D" "c";
    add_line(doc, line, sizeof(line) - 1);

    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = false };
    static const uint32_t want_step[] = { 1, 3, 1, 3, 1 };
    static const uint16_t want_cells[] = { 1, 2, 1, 2, 1 };
    float prev_x = -1.0f;
    uint32_t col = 0;
    for (size_t i = 0; i < 5; i++) {
        uint32_t next = (uint32_t)g_vt->col_step(g_ren, &view, 0, (int)col, +1);
        ASSERT_EQ((int)(col + want_step[i]), (int)next);
        float left = col_x(g_ren, &view, 0, (int)col);
        ASSERT_LT(fabsf(col_x(g_ren, &view, 0, (int)next) - left
                        - (float)want_cells[i] * cell_w()), 0.2f);
        ASSERT_TRUE(left > prev_x);
        prev_x = left;
        col = next;
    }

    /* every boundary round-trips through x -> col -> x */
    col = 0;
    while (col < sizeof(line) - 1) {
        float x = col_x(g_ren, &view, 0, (int)col);
        ASSERT_EQ((int)col, (int)hit_col(g_ren, &view, 0, x));
        col = (uint32_t)g_vt->col_step(g_ren, &view, 0, (int)col, +1);
    }

    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

UTEST_F(render, combining_not_widened)
{
    (void)utest_fixture;
    ASSERT_TRUE(ensure_renderer());
    win_log_set_level(WIN_LOG_TRACE);

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = brd_doc_new(pool);
    ASSERT_TRUE(doc != NULL);

    /* Cyrillic short i, i + breve, e + acute, yo: combining marks are zero-width, every cluster must
     * stay exactly 1 cell (the screenshot showed a gap before the EOL
     * arrows — a pair suspected of coercing to 2) */
    static const uint8_t line[] =
        "\xD0\xB9 \xD0\xB8\xCC\x86 \xD0\xB5\xCC\x81 \xD1\x91";
    add_line(doc, line, sizeof(line) - 1);

    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = false };
    static const uint32_t want_step[] = { 2, 1, 4, 1, 4, 1, 2 };
    uint32_t col = 0;
    for (size_t i = 0; i < 7; i++) {
        uint32_t next = (uint32_t)g_vt->col_step(g_ren, &view, 0, (int)col, +1);
        ASSERT_EQ((int)(col + want_step[i]), (int)next);
        ASSERT_LT(fabsf(step_width(&view, 0, col, next) - cell_w()), 0.2f);
        col = next;
    }

    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

UTEST_F(render, foo3_asset_rows)
{
    (void)utest_fixture;
    ASSERT_TRUE(ensure_renderer());
    win_log_set_level(WIN_LOG_TRACE);

    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("foo3.txt", &len);
    if (!raw) {
        printf("foo3.txt not found (missing checked-in asset)\n");
        return;
    }

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(raw, len);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = false };
    float cw = cell_w();
    float origin = origin_x(&view);

    /* row 7 "family: ...": a click anywhere in the line must resolve to
     * a cluster boundary — never into the middle of a ZWJ family run */
    uint32_t boundary[64], n_bound = 0;
    uint32_t col = 0;
    uint32_t line_len = brd_doc_line(doc, 7)->text_len;
    while (col < line_len && n_bound < 64) {
        boundary[n_bound++] = col;
        col = (uint32_t)g_vt->col_step(g_ren, &view, 7, (int)col, +1);
    }
    boundary[n_bound++] = line_len;

    for (float x = origin; x < origin + 60.0f * cw; x += 2.0f) {
        uint32_t hit = (uint32_t)hit_col(g_ren, &view, 7, x);
        bool is_boundary = false;
        for (uint32_t i = 0; i < n_bound; i++)
            if (boundary[i] == hit) { is_boundary = true; break; }
        if (!is_boundary)
            win_log(WIN_LOG_ERROR, "p2c row 7: x=%.1f -> col %u (mid-cluster)",
                    x - origin, hit);
        ASSERT_TRUE(is_boundary);
    }

    /* paint rows 4 (halfwidth), 7 (family), 11 (combining): the wrap
     * debug log exposes every drawn run origin/advance for inspection */
    int rows[] = { 4, 7, 11 };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        view.v_scroll = rows[i];
        view.caret_row = rows[i];
        view.caret_col = 0;
        g_vt->draw(g_ren, g_wnd, &view);
    }
    view.v_scroll = 0;

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* The EOL marker anchor must sit at the map content end, never inside
 * it: halfwidth voicing pairs take two cells in the core map, matching
 * the mono font (regression: ｸﾞ rendered right of the ↓ marker on foo3
 * row 4). */
UTEST_F(render, eol_marker_follows_content)
{
    (void)utest_fixture;
    ASSERT_TRUE(ensure_renderer());
    win_log_set_level(WIN_LOG_OFF);

    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("foo3.txt", &len);
    if (!raw) {
        printf("foo3.txt not found (missing checked-in asset)\n");
        return;
    }

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(raw, len);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = true };

    static const int rows[] = { 1, 4, 7, 11, 12, 14 };
    for (uint32_t t = 0; t < sizeof(rows) / sizeof(rows[0]); t++) {
        BrdGlyphPos pos[512];
        uint32_t n = g_vt->record_row_glyphs(g_ren, &view, rows[t],
                                             pos, 512);
        if (n == 0) continue;
        float right = pos[0].valid_right;
        for (uint32_t i = 1; i < n; i++)
            if (pos[i].valid_right > right) right = pos[i].valid_right;

        BrdLineBytes lb = brd_doc_line_bytes(doc, rows[t]);
        float end_x = col_x(g_ren, &view, rows[t], (int)lb.len)
                    - origin_x(&view);
        ASSERT_LE(right, end_x + 0.65f);
        ASSERT_GE(end_x, right - 0.65f);
    }

    /* mid-line slice (h_scroll > 0): the end must still anchor at the
     * drawn spans' right */
    view.h_scroll = 3;
    BrdGlyphPos pos[512];
    uint32_t n = g_vt->record_row_glyphs(g_ren, &view, 4, pos, 512);
    ASSERT_TRUE(n > 0);
    float right = pos[0].valid_right;
    for (uint32_t i = 1; i < n; i++)
        if (pos[i].valid_right > right) right = pos[i].valid_right;
    BrdLineBytes lb = brd_doc_line_bytes(doc, 4);
    float end_x = col_x(g_ren, &view, 4, (int)lb.len)
                - origin_x(&view);
    ASSERT_GE(end_x, right - 0.65f);
    view.h_scroll = 0;

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

UTEST(render, glyph_slots_foo3_rows)
{
    ASSERT_TRUE(ensure_renderer());

    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("foo3.txt", &len);
    if (!raw) {
        printf("foo3.txt not found (missing checked-in asset)\n");
        return;
    }

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(raw, len);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    /* invisibles ON: the Debug default and the harder case (markers) */
    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = true };

    static const int rows[] = { 1, 4, 7, 11 };   /* sandwich, halfwidth,
                                                    family, combining */
    int log_slots = getenv("BRED4_SLOTS_LOG") != NULL;
    for (size_t t = 0; t < sizeof(rows) / sizeof(rows[0]); t++) {
        BrdGlyphPos pos[512];
        uint32_t n = g_vt->record_row_glyphs(g_ren, &view, rows[t],
                                             pos, 512);
        printf("record row %d: %u glyphs\n", rows[t], n);
        if (log_slots)
            for (uint32_t i = 0; i < n; i++)
                printf("  g%02u text_pos=%3u x=%8.2f y=%7.2f adv=%7.2f "
                       "slot=[%8.2f, %8.2f]\n",
                       i, pos[i].text_pos, pos[i].x, pos[i].y, pos[i].adv,
                       pos[i].valid_left, pos[i].valid_right);
        ASSERT_TRUE(n > 0);
        for (uint32_t i = 0; i < n; i++) {
            ASSERT_TRUE(pos[i].valid_right > pos[i].valid_left);
            if (pos[i].x < pos[i].valid_left - 0.65f
                || pos[i].x + pos[i].adv > pos[i].valid_right + 0.65f)
                win_log(WIN_LOG_ERROR,
                        "row %d glyph %u (textpos %u): x %.2f..%.2f "
                        "outside slot %.2f..%.2f",
                        rows[t], i, pos[i].text_pos, pos[i].x,
                        pos[i].x + pos[i].adv,
                        pos[i].valid_left, pos[i].valid_right);
            ASSERT_GE(pos[i].x, pos[i].valid_left - 0.65f);
            ASSERT_LE(pos[i].x + pos[i].adv, pos[i].valid_right + 0.65f);
        }
    }

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* Split-piece clusters of the fallback shaping, moved off the visual
 * assets: keycap emoji (VS16 → 2 cells) and the non-canonical skin
 * pattern (modifier behind its ZWJ). Asserted through the record. */
UTEST(render, stress_noncanonical_sequences)
{
    ASSERT_TRUE(ensure_renderer());

    static const uint8_t lines_ro[] =
        "    1\xEF\xB8\x8F\xE2\x83\xA3\n"
        "    \xF0\x9F\xA7\x91\xE2\x80\x8D\xF0\x9F\x8F\xBE"
        "\xE2\x80\x8D\xF0\x9F\x92\xBB\n";
    /* brd_file_from_mem takes ownership and frees at close */
    uint8_t *lines = (uint8_t *)malloc(sizeof(lines_ro));
    ASSERT_TRUE(lines != NULL);
    memcpy(lines, lines_ro, sizeof(lines_ro));
    size_t len = sizeof(lines_ro) - 1;

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(lines, (uint32_t)len);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_GE(doc->line_count, 2);
    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = true };

    float cw = cell_w();
    for (int row = 0; row < 2; row++) {
        BrdGlyphPos pos[64];
        uint32_t n = g_vt->record_row_glyphs(g_ren, &view, row, pos, 64);
        printf("stress row %d: %u glyphs\n", row, n);
        ASSERT_TRUE(n >= 5);
        for (uint32_t i = 0; i < n; i++) {
            ASSERT_TRUE(pos[i].valid_right > pos[i].valid_left);
            ASSERT_GE(pos[i].x, pos[i].valid_left - 0.65f);
            ASSERT_LE(pos[i].x + pos[i].adv, pos[i].valid_right + 0.65f);
        }
    }

    /* 4 dim markers, then the pieces of the two symbols; the color slot
     * shapes the keycap into one glyph, the base font falls back to
     * digit + plate (both inside the same 2-cell slot) */
    BrdGlyphPos pos[64];
    uint32_t n0 = g_vt->record_row_glyphs(g_ren, &view, 0, pos, 64);
    BrdGlyphPos *tail = pos + 4;
    if (n0 >= 6)
        ASSERT_TRUE(tail[1].x - tail[0].x >= 0.9f * cw);   /* plate after digit */
    ASSERT_TRUE(tail[0].valid_right - tail[0].valid_left >= 1.9f * cw);

    g_vt->record_row_glyphs(g_ren, &view, 1, pos, 64);
    tail = pos + 4;
    ASSERT_TRUE(tail[0].valid_right - tail[0].valid_left >= 1.9f * cw);
    /* the {ZWJ modifier} cluster holds both fallback pieces, in order */
    ASSERT_NEAR(tail[2].valid_left, tail[1].valid_left, 0.01f);
    /* no stacking: the two pieces are not drawn at the same x (the
     * mark-style re-anchor of the modifier may sit left of the marker) */
    ASSERT_TRUE(tail[1].x - tail[2].x >= 0.1f * cw
                || tail[2].x - tail[1].x >= 0.1f * cw);
    ASSERT_LE(tail[2].x, tail[1].valid_right + 0.65f);
    /* the baseless ZWJ is drawn as the wide U+FFFD substitute: 2 cells */
    ASSERT_TRUE(tail[3].valid_right - tail[3].valid_left >= 1.9f * cw);
    ASSERT_TRUE(tail[4].valid_right - tail[4].valid_left >= 1.9f * cw);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* The keyed cache must keep every visible row of a viewport taller than
 * the old fixed 256 slots: a second pass over 320 rows is all hits. */
UTEST(render, cache_keeps_many_visual_rows)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc("a", 320, &pool);
    ASSERT_TRUE(doc != NULL);
    BrdFile *file = doc->file;
    BrdView view = { .doc = doc };

    g_vt->set_zoom(g_ren, -6);                  /* 12 → 6 pt */
    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, NULL, &cw, &lh, &pl, &pt, &pr);
    ASSERT_TRUE(lh > 0.0f);
    UINT tall = (UINT)(lh * 270.0f) + 8;        /* > 256 viewport rows */
    g_vt->resize(g_ren, 1184, tall);

    g_vt->debug_cache_stats_reset(g_ren);
    g_vt->debug_slice_overflows_reset(g_ren);

    for (int pass = 0; pass < 2; pass++)
        for (int row = 0; row < 320; row++)
            col_x(g_ren, &view, row, 0);

    uint32_t hits, misses, evictions, cap, used;
    g_vt->debug_cache_stats(g_ren, &hits, &misses, &evictions, &cap, &used);
    ASSERT_EQ(320u, hits);
    ASSERT_EQ(320u, misses);
    ASSERT_EQ(0u, evictions);
    ASSERT_EQ(320u, used);
    ASSERT_GE(cap, 320u);
    ASSERT_EQ(0u, g_vt->debug_slice_overflows(g_ren));

    g_vt->set_zoom(g_ren, 6);
    RECT rc;
    GetClientRect(g_wnd, &rc);
    g_vt->resize(g_ren, (UINT)rc.right, (UINT)rc.bottom);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* The settings font size is absolute; the wheel zoom stays a delta. */
UTEST(render, font_pt_setting_changes_metrics)
{
    ASSERT_TRUE(ensure_renderer());
    float cw0 = 0.0f, lh0 = 0.0f, pl = 0.0f, pt = 0.0f, pr = 0.0f;
    g_vt->get_geometry(g_ren, NULL, &cw0, &lh0, &pl, &pt, &pr);
    ASSERT_TRUE(cw0 > 0.0f && lh0 > 0.0f);

    g_vt->set_font_pt(g_ren, 18);
    float cw1 = 0.0f, lh1 = 0.0f;
    g_vt->get_geometry(g_ren, NULL, &cw1, &lh1, &pl, &pt, &pr);
    ASSERT_TRUE(cw1 > cw0);
    ASSERT_TRUE(lh1 > lh0);

    g_vt->set_font_pt(g_ren, 12);
    float cw2 = 0.0f, lh2 = 0.0f;
    g_vt->get_geometry(g_ren, NULL, &cw2, &lh2, &pl, &pt, &pr);
    ASSERT_NEAR(cw0, cw2, 0.05f);
    ASSERT_NEAR(lh0, lh2, 0.05f);
}

/* Color lives in brushes only: a theme swap must not invalidate the row
 * cache (the key has no palette field). */
UTEST(render, theme_change_keeps_row_cache)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc("ab", 40, &pool);
    ASSERT_TRUE(doc != NULL);
    BrdFile *file = doc->file;
    BrdView view = { .doc = doc };

    g_vt->debug_cache_stats_reset(g_ren);
    for (int row = 0; row < 40; row++)
        col_x(g_ren, &view, row, 0);

    uint32_t hits, misses, evictions, cap, used;
    g_vt->debug_cache_stats(g_ren, &hits, &misses, &evictions, &cap, &used);
    ASSERT_EQ(40u, misses);
    ASSERT_EQ(40u, used);

    BrdTheme theme;
    win_theme_init(&theme, WIN_THEME_DARK);
    g_vt->set_theme(g_ren, &theme);

    g_vt->debug_cache_stats_reset(g_ren);
    for (int row = 0; row < 40; row++)
        col_x(g_ren, &view, row, 0);
    g_vt->debug_cache_stats(g_ren, &hits, &misses, &evictions, &cap, &used);
    ASSERT_EQ(40u, hits);
    ASSERT_EQ(0u, misses);
    ASSERT_EQ(40u, used);

    win_theme_init(&theme, WIN_THEME_LIGHT);
    g_vt->set_theme(g_ren, &theme);
    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* High contrast: the palette is built from the system colours and the
 * syntax colours collapse to the window text, so custom art cannot fight
 * the user's contrast scheme. */
UTEST(render, system_theme_uses_system_colors)
{
    BrdTheme t;
    win_theme_init(&t, WIN_THEME_SYSTEM);

    COLORREF bg = GetSysColor(COLOR_WINDOW);
    COLORREF fg = GetSysColor(COLOR_WINDOWTEXT);
    COLORREF gutter = GetSysColor(COLOR_BTNFACE);
    ASSERT_NEAR(GetRValue(bg) / 255.0f, t.bg.r, 0.01f);
    ASSERT_NEAR(GetGValue(bg) / 255.0f, t.bg.g, 0.01f);
    ASSERT_NEAR(GetBValue(bg) / 255.0f, t.bg.b, 0.01f);
    ASSERT_NEAR(GetRValue(fg) / 255.0f, t.text.r, 0.01f);
    ASSERT_NEAR(GetRValue(gutter) / 255.0f, t.gutter.r, 0.01f);
    ASSERT_NEAR(1.0f, t.sel.a, 0.01f);
    ASSERT_NEAR(1.0f, t.error.a, 0.01f);

    for (int i = 0; i < BRD_LEX_SYNTAX_COUNT; i++) {
        ASSERT_NEAR(GetRValue(fg) / 255.0f, t.syntax[i].r, 0.01f);
        ASSERT_NEAR(GetGValue(fg) / 255.0f, t.syntax[i].g, 0.01f);
        ASSERT_NEAR(GetBValue(fg) / 255.0f, t.syntax[i].b, 0.01f);
    }
}

/* Comment delimiters use the comment colour (VS Code behaviour): the
 * grammar's punctuation.definition.comment capture must not repaint them
 * as punctuation. */
UTEST(render, comment_delimiters_use_comment_style)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("/* x */\n// y\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_CPP));
    ASSERT_TRUE(brd_lex_scan_to(doc, 1, UINT32_MAX));
    BrdView view = { .doc = doc };

    BrdGlyphPos pos[64];
    uint32_t n = g_vt->record_row_glyphs(g_ren, &view, 0, pos, 64);
    ASSERT_EQ(7u, n);
    ASSERT_EQ(BRD_LEX_K_COMMENT + 1u, pos[0].style);   /* / */
    ASSERT_EQ(BRD_LEX_K_COMMENT + 1u, pos[1].style);   /* * */
    ASSERT_EQ(BRD_LEX_K_COMMENT + 1u, pos[5].style);   /* closing star */
    ASSERT_EQ(BRD_LEX_K_COMMENT + 1u, pos[6].style);   /* closing slash */

    n = g_vt->record_row_glyphs(g_ren, &view, 1, pos, 64);
    ASSERT_EQ(4u, n);
    ASSERT_EQ(BRD_LEX_K_COMMENT + 1u, pos[0].style);
    ASSERT_EQ(BRD_LEX_K_COMMENT + 1u, pos[1].style);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* Per-row invalidation drops exactly the edited rows: every other cached
 * layout survives the edit. */
UTEST(render, invalidate_rows_drops_only_its_rows)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc("ab", 40, &pool);
    ASSERT_TRUE(doc != NULL);
    BrdFile *file = doc->file;
    BrdView view = { .doc = doc };

    uint32_t hits, misses, evictions, cap, used;
    g_vt->debug_cache_stats_reset(g_ren);
    for (int row = 0; row < 40; row++)
        col_x(g_ren, &view, row, 0);
    g_vt->debug_cache_stats(g_ren, &hits, &misses, &evictions, &cap, &used);
    ASSERT_EQ(40u, misses);

    g_vt->debug_cache_stats_reset(g_ren);
    g_vt->invalidate_rows(g_ren, 5, 7);
    for (int row = 0; row < 40; row++)
        col_x(g_ren, &view, row, 0);
    g_vt->debug_cache_stats(g_ren, &hits, &misses, &evictions, &cap, &used);
    ASSERT_EQ(37u, hits);
    ASSERT_EQ(3u, misses);

    g_vt->debug_cache_stats_reset(g_ren);
    g_vt->invalidate_rows(g_ren, 0, 0x7FFFFFFF);
    for (int row = 0; row < 40; row++)
        col_x(g_ren, &view, row, 0);
    g_vt->debug_cache_stats(g_ren, &hits, &misses, &evictions, &cap, &used);
    ASSERT_EQ(0u, hits);
    ASSERT_EQ(40u, misses);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* A row republished by the scan gets a new span generation, so the paint
 * path rebuilds it once even without an explicit invalidation. */
UTEST(render, span_gen_rebuilds_published_row)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("\"key\": 42\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_JSON));
    BrdView view = { .doc = doc };
    uint32_t hits, misses, evictions, cap, used;

    g_vt->debug_cache_stats_reset(g_ren);
    col_x(g_ren, &view, 0, 0);   /* tier B build */
    col_x(g_ren, &view, 0, 0);
    g_vt->debug_cache_stats(g_ren, &hits, &misses, &evictions, &cap, &used);
    ASSERT_EQ(1u, misses);
    ASSERT_EQ(1u, hits);

    g_vt->debug_cache_stats_reset(g_ren);
    ASSERT_TRUE(brd_lex_scan_to(doc, 0, UINT32_MAX));
    col_x(g_ren, &view, 0, 0);   /* B -> A: generation changed */
    col_x(g_ren, &view, 0, 0);
    g_vt->debug_cache_stats(g_ren, &hits, &misses, &evictions, &cap, &used);
    ASSERT_EQ(1u, misses);
    ASSERT_EQ(1u, hits);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* Deleting `/*` turns the following lines from comment into code. The scan
 * republishes rows up to the old comment end; the row after it keeps its
 * cache entry and styling. */
UTEST(render, comment_edit_rebuilds_affected_rows)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("/*\nmid\n*/\nint x;\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_CPP));
    ASSERT_TRUE(brd_lex_scan_to(doc, 3, UINT32_MAX));
    BrdView view = { .doc = doc };

    BrdGlyphPos pos[64];
    uint32_t n1 = g_vt->record_row_glyphs(g_ren, &view, 1, pos, 64);
    ASSERT_TRUE(n1 > 0);
    uint32_t mid_style = pos[0].style;
    ASSERT_EQ(BRD_LEX_K_COMMENT + 1u, mid_style);
    uint32_t n3 = g_vt->record_row_glyphs(g_ren, &view, 3, pos, 64);
    ASSERT_TRUE(n3 > 0);
    uint32_t int_style = pos[0].style;
    col_x(g_ren, &view, 0, 0);
    col_x(g_ren, &view, 2, 0);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_fwd(doc, 0, 0, 2, &ei));
    g_vt->invalidate_rows(g_ren, 0, 0);
    ASSERT_TRUE(brd_lex_scan_to(doc, 3, UINT32_MAX));

    uint32_t hits, misses, evictions, cap, used;
    g_vt->debug_cache_stats_reset(g_ren);
    for (int row = 0; row < 4; row++)
        col_x(g_ren, &view, row, 0);
    g_vt->debug_cache_stats(g_ren, &hits, &misses, &evictions, &cap, &used);
    ASSERT_EQ(3u, misses);   /* rows 0..2 republished with new spans */
    ASSERT_EQ(1u, hits);     /* row 3 converged: same span generation */

    uint32_t n2 = g_vt->record_row_glyphs(g_ren, &view, 1, pos, 64);
    ASSERT_TRUE(n2 > 0);
    ASSERT_TRUE(pos[0].style != BRD_LEX_K_COMMENT + 1u);
    n3 = g_vt->record_row_glyphs(g_ren, &view, 3, pos, 64);
    ASSERT_TRUE(n3 > 0);
    ASSERT_EQ(int_style, pos[0].style);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* The same contract for a preprocessor conditional block. */
UTEST(render, ifdef_edit_rebuilds_affected_rows)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("#if 0\nint hidden;\n#endif\nint x;\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_CPP));
    ASSERT_TRUE(brd_lex_scan_to(doc, 3, UINT32_MAX));
    BrdView view = { .doc = doc };

    BrdGlyphPos pos[64];
    uint32_t n3 = g_vt->record_row_glyphs(g_ren, &view, 3, pos, 64);
    ASSERT_TRUE(n3 > 0);
    uint32_t int_style = pos[0].style;
    col_x(g_ren, &view, 0, 0);
    col_x(g_ren, &view, 1, 0);
    col_x(g_ren, &view, 2, 0);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_fwd(doc, 0, 0, 5, &ei));
    g_vt->invalidate_rows(g_ren, 0, 0);
    ASSERT_TRUE(brd_lex_scan_to(doc, 3, UINT32_MAX));

    uint32_t hits, misses, evictions, cap, used;
    g_vt->debug_cache_stats_reset(g_ren);
    for (int row = 0; row < 4; row++)
        col_x(g_ren, &view, row, 0);
    g_vt->debug_cache_stats(g_ren, &hits, &misses, &evictions, &cap, &used);
    ASSERT_LE(misses, 3u);   /* row 3 converges at #endif */
    ASSERT_GE(hits, 1u);

    n3 = g_vt->record_row_glyphs(g_ren, &view, 3, pos, 64);
    ASSERT_TRUE(n3 > 0);
    ASSERT_EQ(int_style, pos[0].style);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* A row below an in-line edit keeps its text, so its cached layout and A
 * styling must survive the edit: repainting it in tier B before the scan
 * confirms the row only flickers an approximation over exact colours. */
UTEST(render, edit_above_keeps_cached_rows)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("#if 0\nint hidden;\n#endif\nint x;\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_CPP));
    ASSERT_TRUE(brd_lex_scan_to(doc, 3, UINT32_MAX));
    BrdView view = { .doc = doc };

    BrdGlyphPos pos[64];
    uint32_t n1 = g_vt->record_row_glyphs(g_ren, &view, 1, pos, 64);
    ASSERT_TRUE(n1 > 0);
    uint32_t hidden_style = pos[0].style;
    col_x(g_ren, &view, 0, 0);
    col_x(g_ren, &view, 2, 0);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"x", 1,
                                     &ei, &nr, &nc));
    g_vt->invalidate_rows(g_ren, 0, 0);

    uint32_t hits, misses, evictions, cap, used;
    g_vt->debug_cache_stats_reset(g_ren);
    uint32_t n2 = g_vt->record_row_glyphs(g_ren, &view, 1, pos, 64);
    g_vt->debug_cache_stats(g_ren, &hits, &misses, &evictions, &cap, &used);
    ASSERT_EQ(1u, hits);
    ASSERT_EQ(0u, misses);
    ASSERT_EQ(n1, n2);
    ASSERT_EQ(hidden_style, pos[0].style);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* No bracket cells in this view, so the caret is the first fill pushed:
 * a small cap truncates selection/crosshair fills, never the caret. */
UTEST(render, caret_fill_wins_over_selection_truncation)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc("aa", 300, &pool);
    ASSERT_TRUE(doc != NULL);
    BrdFile *file = doc->file;

    BrdView view = { .doc = doc };
    view.has_selection = true;
    view.sel_mode      = BRD_SEL_STREAM;
    view.sel_row0      = 0;
    view.sel_col0      = 0;
    view.sel_row1      = 299;
    view.sel_col1      = 2;
    view.caret_row     = 0;
    view.caret_col     = 0;
    view.caret_visible = true;
    view.show_crosshair = true;

    BrdFillRect fills[8];

    uint32_t n = g_vt->record_frame_fills(g_ren, &view, fills, 1);
    ASSERT_EQ(1u, n);
    ASSERT_EQ(BRD_FILL_CARET, fills[0].kind);

    n = g_vt->record_frame_fills(g_ren, &view, fills, 3);
    ASSERT_EQ(3u, n);
    ASSERT_EQ(BRD_FILL_CARET, fills[0].kind);
    ASSERT_EQ(BRD_FILL_XHAIR_ROW, fills[1].kind);
    ASSERT_EQ(BRD_FILL_XHAIR_COL, fills[2].kind);

    n = g_vt->record_frame_fills(g_ren, &view, fills, 4);
    ASSERT_EQ(4u, n);
    ASSERT_EQ(BRD_FILL_CARET, fills[0].kind);
    ASSERT_EQ(BRD_FILL_XHAIR_ROW, fills[1].kind);
    ASSERT_EQ(BRD_FILL_XHAIR_COL, fills[2].kind);
    ASSERT_EQ(BRD_FILL_SEL, fills[3].kind);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* A tall viewport keeps every block-selection fill: the old fixed
 * 256-slot stack array dropped the rectangle of rows past 128. */
UTEST(render, frame_fills_capacity_covers_tall_block)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc("a", 400, &pool);
    ASSERT_TRUE(doc != NULL);
    BrdFile *file = doc->file;

    EditRenderer *ren = g_vt->create(g_wnd, 96);
    uint32_t dropped = 0;
    uint32_t n = 0;
    if (ren) {
        float cw = 0.0f, lh = 0.0f, pl = 0.0f, pt = 0.0f, pr = 0.0f;
        g_vt->get_geometry(ren, doc, &cw, &lh, &pl, &pt, &pr);
        g_vt->resize(ren, 1200, (UINT)(pt + 300.0f * lh));

        BrdView view = { .doc = doc };
        view.has_selection = true;
        view.sel_mode      = BRD_SEL_BLOCK;
        view.blk_r0        = 0;
        view.blk_r1        = 399;
        view.blk_c0        = 0;
        view.blk_c1        = 10;
        view.caret_row     = 0;
        view.caret_cell    = 0;

        n = g_vt->record_frame_fills_auto(ren, &view, &dropped);
        g_vt->destroy(ren);
    }

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);

    ASSERT_TRUE(ren != NULL);
    ASSERT_EQ(0u, dropped);
    ASSERT_TRUE(n >= 600u);
}

UTEST(render, zero_width_block_emits_caret_per_row)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc("aa", 3, &pool);
    ASSERT_TRUE(doc != NULL);
    BrdFile *file = doc->file;

    BrdView view = { .doc = doc };
    view.has_selection = true;
    view.sel_mode      = BRD_SEL_BLOCK;
    view.blk_r0        = 0;
    view.blk_r1        = 2;
    view.blk_c0        = 2;
    view.blk_c1        = 2;
    view.caret_row     = 2;
    view.caret_col     = 2;
    view.caret_cell    = 2;
    view.caret_visible = true;

    BrdFillRect fills[64];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, fills, 64);
    ASSERT_EQ(3u, n);
    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, NULL, &cw, &lh, &pl, &pt, &pr);
    ASSERT_TRUE(lh > 0.0f);
    uint32_t carets = 0, sel = 0;
    bool row_seen[3] = { false, false, false };
    for (uint32_t i = 0; i < n; i++) {
        if (fills[i].kind == BRD_FILL_CARET) {
            /* every row, the active one included, gets a thin bar */
            ASSERT_TRUE(fills[i].h < lh);
            ASSERT_NEAR(2.0f, fills[i].w, 0.01f);
            if (fills[i].row >= 0 && fills[i].row < 3)
                row_seen[fills[i].row] = true;
            carets++;
        }
        if (fills[i].kind == BRD_FILL_SEL) sel++;
    }
    ASSERT_EQ(3u, carets);
    ASSERT_EQ(0u, sel);
    ASSERT_TRUE(row_seen[0] && row_seen[1] && row_seen[2]);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

UTEST(render, wide_block_marks_active_edge_with_caret_bars)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc("aa", 3, &pool);
    ASSERT_TRUE(doc != NULL);
    BrdFile *file = doc->file;

    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, NULL, &cw, &lh, &pl, &pt, &pr);
    ASSERT_TRUE(cw > 0.0f && lh > 0.0f);

    BrdView view = { .doc = doc };
    view.has_selection = true;
    view.sel_mode      = BRD_SEL_BLOCK;
    view.blk_r0        = 0;
    view.blk_r1        = 2;
    view.blk_c0        = 0;
    view.blk_c1        = 2;
    view.caret_row     = 2;
    view.caret_col     = 2;
    view.caret_cell    = 2;
    view.caret_visible = true;

    BrdFillRect fills[64];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, fills, 64);
    ASSERT_EQ(6u, n);

    uint32_t carets = 0, sel = 0;
    float sel_right = -1.0f;
    for (uint32_t i = 0; i < n; i++) {
        if (fills[i].kind == BRD_FILL_CARET) {
            ASSERT_TRUE(fills[i].h < lh);
            ASSERT_NEAR(2.0f, fills[i].w, 0.01f);
            carets++;
        } else if (fills[i].kind == BRD_FILL_SEL) {
            if (sel == 0) sel_right = fills[i].x + fills[i].w;
            sel++;
        }
    }
    ASSERT_EQ(3u, carets);
    ASSERT_EQ(3u, sel);
    for (uint32_t i = 0; i < n; i++)
        if (fills[i].kind == BRD_FILL_CARET)
            ASSERT_NEAR(sel_right, fills[i].x, 0.01f);

    /* the marked edge follows the caret: anchor on the right, caret left */
    view.caret_col  = 0;
    view.caret_cell = 0;
    n = g_vt->record_frame_fills(g_ren, &view, fills, 64);
    ASSERT_EQ(6u, n);
    float sel_left = 1e9f;
    for (uint32_t i = 0; i < n; i++)
        if (fills[i].kind == BRD_FILL_SEL && fills[i].x < sel_left)
            sel_left = fills[i].x;
    for (uint32_t i = 0; i < n; i++)
        if (fills[i].kind == BRD_FILL_CARET)
            ASSERT_NEAR(sel_left, fills[i].x, 0.01f);

    /* a one-row block still gets its bar */
    view.blk_r0     = 1;
    view.blk_r1     = 1;
    view.caret_row  = 1;
    view.caret_col  = 2;
    view.caret_cell = 2;
    n = g_vt->record_frame_fills(g_ren, &view, fills, 64);
    ASSERT_EQ(2u, n);
    carets = sel = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (fills[i].kind == BRD_FILL_CARET) {
            ASSERT_TRUE(fills[i].h < lh);
            carets++;
        }
        if (fills[i].kind == BRD_FILL_SEL) sel++;
    }
    ASSERT_EQ(1u, carets);
    ASSERT_EQ(1u, sel);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

UTEST(render, png_reports_success)
{
    ASSERT_TRUE(ensure_renderer());
    static const char text[] = "hello\nworld";
    size_t n = sizeof text - 1;
    uint8_t *raw = (uint8_t *)malloc(n + 2);
    ASSERT_TRUE(raw != NULL);
    memcpy(raw, text, n);
    raw[n] = raw[n + 1] = 0;

    FloPool *pool = flo_pool_create(1, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(raw, (uint32_t)n);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = false };

    WCHAR tmp[MAX_PATH];
    DWORD dirlen = GetTempPathW(MAX_PATH, tmp);
    ASSERT_TRUE(dirlen > 0 && dirlen < MAX_PATH);
    WCHAR path[MAX_PATH];
    int k = swprintf(path, MAX_PATH, L"%lsbred4-png-%lu.png", tmp,
                     (unsigned long)GetCurrentProcessId());
    ASSERT_TRUE(k > 0 && k < MAX_PATH);

    ASSERT_TRUE(g_vt->render_png(g_ren, &view, 0, doc->line_count, path));
    ASSERT_TRUE(GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES);
    DeleteFileW(path);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

UTEST_F(render, png_dump_when_requested)
{
    (void)utest_fixture;
    const char *out = getenv("BRED4_PNG");
    if (!out) return;
    const char *asset = getenv("BRED4_PNG_ASSET");
    if (!asset) asset = "foo3.txt";
    float png_pt = 36.0f;
    const char *pt_env = getenv("BRED4_PNG_PT");
    if (pt_env) {
        float v = (float)atof(pt_env);
        if (v >= 1.0f) png_pt = v;
    }
    if (png_pt > 72.0f) png_pt = 72.0f;
    if (png_pt < 6.0f)  png_pt = 6.0f;
    ASSERT_TRUE(ensure_renderer());
    win_log_set_level(WIN_LOG_TRACE);

    size_t len = 0;
    uint8_t *raw = asset_open_or_skip(asset, &len);
    if (!raw) return;

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(raw, len);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = true };

    int first_row = 0;
    const char *row_env = getenv("BRED4_PNG_ROW");
    if (row_env) first_row = atoi(row_env);
    if (first_row < 0) first_row = 0;
    if (first_row > doc->line_count) first_row = doc->line_count;
    view.v_scroll = first_row;

    WCHAR path[MAX_PATH];
    size_t wlen = MultiByteToWideChar(CP_UTF8, 0, out, -1, NULL, 0);
    MultiByteToWideChar(CP_UTF8, 0, out, -1, path, (int)wlen);
    int delta = (int)png_pt - 12;   /* 12 = FONT_PT in win_edit_renderer_d2d.c; the
                                     * 6..72 clamp above keeps -delta restore unclamped */
    if (delta) g_vt->set_zoom(g_ren, delta);
    g_vt->render_png(g_ren, &view, first_row, doc->line_count, path);
    if (delta) g_vt->set_zoom(g_ren, -delta);
    printf("png written: %s (font %d pt)\n", out, 12 + delta);

    for (uint32_t row = 0; row < (uint32_t)doc->line_count; row++) {
        BrdGlyphPos pos[512];
        uint32_t n = g_vt->record_row_glyphs(g_ren, &view, (int)row,
                                             pos, 512);
        printf("record row %u: %u glyphs\n", row, n);
        for (uint32_t i = 0; i < n; i++)
            printf("  g%02u text_pos=%3u x=%8.2f y=%7.2f adv=%7.2f "
                   "slot=[%8.2f, %8.2f]\n",
                   i, pos[i].text_pos, pos[i].x, pos[i].y, pos[i].adv,
                   pos[i].valid_left, pos[i].valid_right);
    }

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

UTEST(render, frames_asset_box_chars_single_cell)
{
    ASSERT_TRUE(ensure_renderer());

    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("frames.txt", &len);
    if (!raw) {
        printf("frames.txt not found (missing checked-in asset)\n");
        return;
    }

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(raw, len);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = false };

    /* row 0 starts with 9 box glyphs ("┌" + 8 "─"), 3 bytes each:
     * every step is one cluster of exactly one cell */
    uint32_t col = 0;
    for (int i = 0; i < 9; i++) {
        uint32_t next = (uint32_t)g_vt->col_step(g_ren, &view, 0, (int)col, +1);
        ASSERT_EQ((int)col + 3, (int)next);
        ASSERT_LT(fabsf(step_width(&view, 0, col, next) - cell_w()), 0.1f);
        col = next;
    }

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

UTEST_F(render, lang_jp_line_click_mapping)
{
    (void)utest_fixture;
    ASSERT_TRUE(ensure_renderer());
    win_log_set_level(WIN_LOG_TRACE);

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = brd_doc_new(pool);
    ASSERT_TRUE(doc != NULL);

    /* the exact reported line: tabs at the start AND in the middle,
     * a CJK run, then more ASCII */
    static const uint8_t line[] =
        "\t\td[\"yes for all\"]\t\t\t= \"\xE3\x81\x99\xE3\x81\xB9\xE3\x81"
        "\xA6\xE3\x81\xAE\xE9\xAD\x9A\xE3\x81\xAB\xE5\xAF\xBE\xE3\x81\x97"
        "\xE3\x81\xA6\xE9\x81\xA9\xE7\x94\xA8<br>{0}\";";
    add_line(doc, line, sizeof(line) - 1);

    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = false };
    float cw = cell_w();
    float origin = origin_x(&view);
    uint32_t line_len = (uint32_t)sizeof(line) - 1;

    /* click-simulate across the whole line: col must be monotonic and
     * the caret x must never overshoot the click by more than one wide
     * cluster (leading-edge rule) */
    uint32_t prev_col = 0;
    float prev_x = 0.0f;
    for (float x = origin; x < origin + 90.0f * cw; x += 3.0f) {
        uint32_t col = (uint32_t)hit_col(g_ren, &view, 0, x);
        ASSERT_TRUE(col <= line_len);
        ASSERT_TRUE(col >= prev_col);
        float caret_x = col_x(g_ren, &view, 0, (int)col) - origin;
        ASSERT_TRUE(caret_x >= prev_x - 0.6f);
        ASSERT_TRUE(caret_x <= (x - origin) + 2.0f * cw + 0.6f);
        prev_col = col;
        prev_x = caret_x;
    }

    /* boundary symmetry on a tab+CJK line: every cluster boundary maps
     * to itself through x -> col -> x */
    win_log_set_level(WIN_LOG_TRACE);
    uint32_t col = 0;
    while (col < line_len) {
        float x = col_x(g_ren, &view, 0, (int)col);
        uint32_t back = (uint32_t)hit_col(g_ren, &view, 0, x);
        if ((int)col != (int)back)
            win_log(WIN_LOG_ERROR,
                    "symmetry break: col %u -> x %.2f -> col %u",
                    col, x, (float)back);
        ASSERT_EQ((int)col, (int)back);
        uint32_t next = (uint32_t)g_vt->col_step(g_ren, &view, 0, (int)col, +1);
        ASSERT_TRUE(next > col);
        col = next;
    }

    /* tab cells: with the two leading tabs, 'd' must start at cell 8 */
    float d_x = col_x(g_ren, &view, 0, 2) - origin;
    ASSERT_LT(fabsf(d_x - 8.0f * cw), 0.3f);

    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

/* h_scroll > 0 exercise of the sliced row: the segmented (CJK) path
 * must not crash, and click/caret columns stay line-absolute —
 * pixel_to_col and col_to_x round-trip through the scrolled window. */
UTEST(render, h_scroll_cjk_click_mapping)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = brd_doc_new(pool);
    ASSERT_TRUE(doc != NULL);

    uint8_t buf[128];
    uint32_t len = 0;
    buf[len++] = 'a';
    buf[len++] = 'b';
    for (int i = 0; i < 24; i++) {   /* U+6F22 + 'a': 4 bytes, 3 cells */
        buf[len++] = 0xE6; buf[len++] = 0xBC; buf[len++] = 0xA2;
        buf[len++] = 'a';
    }
    buf[len++] = 'c';
    buf[len++] = 'd';
    add_line(doc, buf, len);

    BrdView view = { .doc = doc, .h_scroll = 9, .show_invisibles = false };
    float cw = cell_w();
    float origin = origin_x(&view);

    g_vt->debug_slice_overflows_reset(g_ren);
    g_vt->draw(g_ren, g_wnd, &view);
    ASSERT_EQ(0u, g_vt->debug_slice_overflows(g_ren));

    /* click sweep: the caret lands within one wide cluster of the click
     * and never moves backwards */
    float prev_x = 0.0f;
    for (float x = origin; x < origin + 60.0f * cw; x += 2.0f) {
        uint32_t col = (uint32_t)hit_col(g_ren, &view, 0, x);
        ASSERT_TRUE(col <= len);
        float back_x = col_x(g_ren, &view, 0, (int)col) - origin;
        ASSERT_TRUE(back_x >= (x - origin) - 2.0f * cw - 0.6f);
        ASSERT_TRUE(back_x <= (x - origin) + 2.0f * cw + 0.6f);
        ASSERT_TRUE(back_x >= prev_x - 0.6f);
        prev_x = back_x;
    }

    /* boundary symmetry: every cluster boundary maps to itself through
     * x -> col -> x at the scrolled position */
    uint32_t col = (uint32_t)hit_col(g_ren, &view, 0,
                                               origin + 0.5f * cw);
    uint32_t prev_col = 0;
    while (col < len) {
        float x = col_x(g_ren, &view, 0, (int)col);
        uint32_t back = (uint32_t)hit_col(g_ren, &view, 0, x);
        if ((int)col != (int)back)
            win_log(WIN_LOG_ERROR,
                    "h_scroll symmetry: col %u -> x %.2f -> col %u",
                    col, x, (float)back);
        ASSERT_EQ((int)col, (int)back);
        ASSERT_TRUE(col > prev_col);
        prev_col = col;
        col = (uint32_t)g_vt->col_step(g_ren, &view, 0, (int)col, +1);
    }

    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

UTEST(render, zoom_rescales_cell)
{
    ASSERT_TRUE(ensure_renderer());

    float cw0    = cell_w();
    g_vt->set_zoom(g_ren, +6);
    float cw_big = cell_w();
    ASSERT_TRUE(cw_big > cw0 * 1.2f);

    g_vt->set_zoom(g_ren, -6);
    ASSERT_LT(fabsf(cell_w() - cw0), 0.01f);

    g_vt->set_zoom(g_ren, -1000);          /* clamps at the 6pt floor   */
    ASSERT_TRUE(cell_w() < cw0);
    g_vt->set_zoom(g_ren, +1000);          /* clamps at the 72pt ceiling */
    ASSERT_TRUE(cell_w() > cw_big);

    g_vt->set_zoom(g_ren, 12 - 72);        /* back to the default 12pt  */
    ASSERT_LT(fabsf(cell_w() - cw0), 0.01f);
}

/* Median of N frame times: a full-draw budget must tolerate a one-frame
 * spike (ASan full-suite runs push single frames past any per-frame
 * line) while still catching a sustained slowdown. */
static double frames_median(double *ms, size_t n)
{
    for (size_t i = 1; i < n; i++) {
        double v = ms[i];
        size_t j = i;
        while (j > 0 && ms[j - 1] > v) { ms[j] = ms[j - 1]; j--; }
        ms[j] = v;
    }
    return (n % 2) ? ms[n / 2]
                   : ms[n / 2 - 1] / 2.0 + ms[n / 2] / 2.0;
}

/* M2 acceptance: frames of the 2.3-MB line render from slices only —
 * the slice-overflow counter stays zero through an h_scroll sweep and
 * the frames fit the time budget (median; ASan full-suite runs spike
 * single frames past any per-frame line). */
UTEST_F(render, sample_minified_h_scroll_frames)
{
    (void)utest_fixture;
    ASSERT_TRUE(ensure_renderer());

    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("sample_minified.js", &len);
    if (!raw) {
        printf("sample_minified.js not found (missing checked-in asset)\n");
        return;
    }
    ASSERT_TRUE(len > 100000u);

    FloPool *pool = flo_pool_create(64, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdFile *file = brd_file_from_mem(raw, len);
    ASSERT_TRUE(file != NULL);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(1, doc->line_count);

    uint32_t cells = brd_grid_line_cells(doc, 0);
    ASSERT_TRUE(cells > 2000000u);

    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = false };

    /* the wrap's per-cluster advance-sum check (the newAdvance
     * multiplicity criterion) runs only with the log at DEBUG */
    win_log_set_level(WIN_LOG_DEBUG);
    view.h_scroll = 0;
    g_vt->draw(g_ren, g_wnd, &view);              /* warm-up, untimed   */
    g_vt->debug_slice_overflows_reset(g_ren);
    ASSERT_EQ(0u, g_vt->debug_slice_overflows(g_ren));

    float cw = cell_w();
    uint32_t sweep[] = {
        123457u,
        250000u, 500000u, 750000u, 1000000u, 1250000u,
        1500000u, 1750000u, 2000000u,
        cells - 300u, cells - 100u, cells - 1u
    };
    double frame_ms[sizeof(sweep) / sizeof(sweep[0])];
    double worst_ms = 0.0;
    for (size_t i = 0; i < sizeof(sweep) / sizeof(sweep[0]); i++) {
        view.h_scroll = (int32_t)sweep[i];
        double t0 = test_now_ms();
        g_vt->draw(g_ren, g_wnd, &view);
        double ms = test_now_ms() - t0;
        printf("sample_minified h_scroll %u: %.2f ms\n", sweep[i], ms);
        frame_ms[i] = ms;
        if (ms > worst_ms) worst_ms = ms;
        ASSERT_EQ(0u, g_vt->debug_slice_overflows(g_ren));

        /* the all-simple row keeps line-absolute columns at any
         * scroll position */
        float ox = origin_x(&view);
        uint32_t c0 = (uint32_t)hit_col(g_ren, &view, 0,
                                                  ox + 10.0f * cw);
        float cx = col_x(g_ren, &view, 0, (int)c0);
        ASSERT_EQ((int)c0, (int)hit_col(g_ren, &view, 0, cx));
    }
    size_t nframes = sizeof(sweep) / sizeof(sweep[0]);
    printf("sample_minified h_scroll sweep: %u frames, worst %.2f ms, median %.2f ms\n",
           (unsigned)nframes, worst_ms, frames_median(frame_ms, nframes));
    TIMING_ASSERT(frames_median(frame_ms, nframes) < 100.0);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* M4 profiling: both split panes watch the same 2.3-MB line; every
 * keystroke bumps content_version and both renderers reformat their
 * visible rows in one frame. Budget tracks the baseline: one two-pane
 * frame (two draws) must stay well below two full h_scroll frames. */
UTEST(render, sample_minified_two_pane_keystroke_frames)
{
    ASSERT_TRUE(ensure_renderer());

    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("sample_minified.js", &len);
    if (!raw) {
        printf("sample_minified.js not found (missing checked-in asset)\n");
        return;
    }
    ASSERT_TRUE(len > 100000u);

    FloPool *pool = flo_pool_create(64, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdFile *file = brd_file_from_mem(raw, len);
    ASSERT_TRUE(file != NULL);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(1, doc->line_count);

    EditRenderer *ren2 = g_vt->create(g_wnd, 96);
    ASSERT_TRUE(ren2 != NULL);

    BrdView view = { .doc = doc, .h_scroll = 0 };
    BrdView view2 = { .doc = doc, .h_scroll = 1234567 };  /* the sibling
                                                             peers elsewhere */

    g_vt->draw(g_ren, g_wnd, &view);                      /* warm-up    */
    g_vt->draw(ren2, g_wnd, &view2);

    double worst_ms = 0.0;
    BrdEditInfo ei;
    int nr, nc;
    for (int k = 0; k < 6; k++) {
        brd_doc_insert_cp(doc, 0, 100000 + k * 7, 'Q', &ei, &nr, &nc);
        double t0 = test_now_ms();
        g_vt->draw(g_ren, g_wnd, &view);                  /* editor pane */
        double t1 = test_now_ms();
        g_vt->draw(ren2, g_wnd, &view2);                  /* sibling pane */
        double ms_a = t1 - t0;
        double ms_b = test_now_ms() - t1;
        printf("sample_minified two-pane keystroke %d: editor %.2f, sibling %.2f\n",
               k, ms_a, ms_b);
        if (ms_a + ms_b > worst_ms) worst_ms = ms_a + ms_b;
    }
    printf("sample_minified two-pane keystroke: 6 frames, worst %.2f ms\n", worst_ms);
    /* diagnostics, not an acceptance bar: the mega-line keystroke frame
     * is dominated by the shared row re-derive after every edit (M6+),
     * not by the split bookkeeping; only the order of magnitude matters */
    TIMING_ASSERT(worst_ms < 500.0);

    g_vt->destroy(ren2);
    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* ── M3: frame fills (selection / crosshair / caret) ─────────────── */

static BrdDoc *mem_doc(const char *rows_utf8, FloPool *pool, BrdFile **out_file)
{
    size_t n = strlen(rows_utf8);
    uint8_t *buf = (uint8_t *)malloc(n + 1);
    if (!buf) return NULL;
    memcpy(buf, rows_utf8, n);
    *out_file = brd_file_from_mem(buf, (uint32_t)n);
    return *out_file ? brd_doc_from_file(*out_file, pool) : NULL;
}

static void close_mem_doc(BrdFile *file, BrdDoc *doc, FloPool *pool)
{
    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

static uint32_t find_fill(const BrdFillRect *f, uint32_t n, uint8_t kind,
                          int32_t row)
{
    for (uint32_t i = 0; i < n; i++)
        if (f[i].kind == kind && f[i].row == row) return i;
    return UINT32_MAX;
}

UTEST(render, selection_stream_fills)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("abc\xE4\xBD\xA0x\r\n\xE6\x97\xA5\xE6\x9C\xAC",
                          pool, &file);
    ASSERT_TRUE(doc != NULL);

    BrdView view = { .doc = doc, .show_invisibles = false };

    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);

    BrdFillRect f[32];
    uint32_t n;

    /* single-row selection: [x(c0), x(c1)) over the cluster grid */
    brd_view_set_stream(&view, 0, 2, 0, 7);
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    uint32_t i0 = find_fill(f, n, BRD_FILL_SEL, 0);
    ASSERT_TRUE(i0 != UINT32_MAX);
    ASSERT_NEAR(f[i0].x, pl + 2.0f * cw, 0.05f);
    ASSERT_NEAR(f[i0].w, 4.0f * cw, 0.05f);      /* c 你 x, cells 2..6 */

    /* multi-row: every row runs to its own content end (VS Code style);
     * the end row keeps EOL markers and the EOF square covered when
     * invisibles are drawn */
    brd_view_set_stream(&view, 0, 0, 1, 6);
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    i0 = find_fill(f, n, BRD_FILL_SEL, 0);
    uint32_t i1 = find_fill(f, n, BRD_FILL_SEL, 1);
    ASSERT_TRUE(i0 != UINT32_MAX && i1 != UINT32_MAX);
    ASSERT_NEAR(f[i0].x, pl, 0.05f);
    ASSERT_NEAR(f[i0].w, 6.0f * cw, 0.05f);      /* the row's 6 cells     */
    ASSERT_NEAR(f[i1].w, 4.0f * cw, 0.1f);
    ASSERT_NEAR(f[i1].y, f[i0].y + lh, 0.05f);

    close_mem_doc(file, doc, pool);
}

/* Select-all on a document ending with an empty EOL-only line: the
 * line's visible EOL markers (and the EOF square) must be highlighted
 * like any other selected row's EOL zone. */
UTEST(render, selection_empty_last_line_eol_zone)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("ab\r\n\r\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(3, doc->line_count);   /* trailing empty line */

    BrdView view = { .doc = doc, .show_invisibles = true };
    /* select all: to the start of the trailing empty line */
    brd_view_set_stream(&view, 0, 0, doc->line_count - 1, 0);

    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);

    BrdFillRect f[32];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    uint32_t i0 = find_fill(f, n, BRD_FILL_SEL, 0);
    uint32_t i1 = find_fill(f, n, BRD_FILL_SEL, 1);
    ASSERT_TRUE(i0 != UINT32_MAX && i1 != UINT32_MAX);
    /* row 0: ab (2 cells) + CRLF markers (2 cells) */
    ASSERT_NEAR(f[i0].w, 4.0f * cw, 0.05f);
    /* row 1: empty content, CRLF markers at 0; starts at the text origin
     * (the leading pad is not selected); the EOF square is not covered */
    ASSERT_NEAR(f[i1].x, pl, 0.05f);
    ASSERT_NEAR(f[i1].w, 2.0f * cw, 0.05f);

    /* a middle row selected to its own line end (EOL not in the range):
     * its markers stay outside the fill */
    brd_view_set_stream(&view, 0, 0, 0, 2);
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    i0 = find_fill(f, n, BRD_FILL_SEL, 0);
    ASSERT_TRUE(i0 != UINT32_MAX);
    ASSERT_NEAR(f[i0].x, pl, 0.05f);
    ASSERT_NEAR(f[i0].w, 2.0f * cw, 0.05f);

    close_mem_doc(file, doc, pool);
}

UTEST(render, selection_block_fills)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("ab\r\nab", pool, &file);
    ASSERT_TRUE(doc != NULL);

    /* block columns 2..5 sit past the (2-cell) row end on purpose */
    BrdView view = { .doc = doc, .show_invisibles = false };
    brd_view_set_block(&view, 0, 2, 1, 5);

    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);

    BrdFillRect f[32];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    for (int row = 0; row < 2; row++) {
        uint32_t i = find_fill(f, n, BRD_FILL_SEL, row);
        ASSERT_TRUE(i != UINT32_MAX);
        ASSERT_NEAR(f[i].x, pl + 2.0f * cw, 0.05f);
        ASSERT_NEAR(f[i].w, 3.0f * cw, 0.05f);
        ASSERT_NEAR(f[i].h, lh, 0.05f);
    }

    close_mem_doc(file, doc, pool);
}

/* Cell indices past 2^24 lose whole cells when the start coordinate is
 * built from separate float conversions. */
UTEST(render, selection_block_far_cells)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("ab\r\nab", pool, &file);
    ASSERT_TRUE(doc != NULL);

    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);

    BrdView view = { .doc = doc, .show_invisibles = false };
    brd_view_set_block(&view, 0, 2, 1, 5);
    const int32_t base = 16777216;   /* 2^24: float spacing is 2 */
    view.blk_c0 = base + 3;
    view.blk_c1 = view.blk_c0 + 2;
    view.h_scroll = base - 2;
    view.caret_cell = view.h_scroll + 7;
    view.caret_row = 0;

    BrdFillRect f[32];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    for (int row = 0; row < 2; row++) {
        uint32_t i = find_fill(f, n, BRD_FILL_SEL, row);
        ASSERT_TRUE(i != UINT32_MAX);
        ASSERT_NEAR(f[i].x, pl + 5.0f * cw, 0.05f);
        ASSERT_NEAR(f[i].w, 2.0f * cw, 0.05f);
    }
    uint32_t c = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(c != UINT32_MAX);
    ASSERT_NEAR(f[c].x, pl + 7.0f * cw, 0.05f);

    close_mem_doc(file, doc, pool);
}

/* Block rectangles are client-clipped: an off-screen block publishes no
 * fill, a partially visible one starts/ends at the client edge. */
UTEST(render, selection_block_clips_to_viewport)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("abcdef\r\nabcdef", pool, &file);
    ASSERT_TRUE(doc != NULL);

    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);

    BrdView view = { .doc = doc, .show_invisibles = false };
    brd_view_set_block(&view, 0, 0, 0, 10);
    view.caret_cell = -1;

    BrdFillRect f[32];
    uint32_t n;

    /* entirely left of the viewport */
    view.h_scroll = 100;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    ASSERT_TRUE(find_fill(f, n, BRD_FILL_SEL, 0) == UINT32_MAX);

    /* entirely right of the viewport */
    view.h_scroll = 0;
    view.blk_c0 = 1000;
    view.blk_c1 = 1010;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    ASSERT_TRUE(find_fill(f, n, BRD_FILL_SEL, 0) == UINT32_MAX);

    /* crossing the left edge: clipped to the client origin */
    view.h_scroll = 10;
    view.blk_c0 = 0;
    view.blk_c1 = 10;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    uint32_t i = find_fill(f, n, BRD_FILL_SEL, 0);
    ASSERT_TRUE(i != UINT32_MAX);
    ASSERT_NEAR(f[i].x, 0.0f, 0.05f);
    ASSERT_NEAR(f[i].w, pl, 0.05f);

    close_mem_doc(file, doc, pool);
}

/* A failed cluster-buffer grow must skip its segment: recording with a
 * stale short buffer reads past it. */
UTEST(render, record_glyphs_skips_failed_fill)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("WWW \xF0\x9F\x8E\x89 WWW\xE2\x9C\x85", pool, &file);
    ASSERT_TRUE(doc != NULL);
    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = true };

    BrdGlyphPos pos[32];
    g_vt->debug_fail_fill_draw(g_ren, -1);
    const uint32_t full = g_vt->record_row_glyphs(g_ren, &view, 0, pos, 32);
    ASSERT_TRUE(full > 1);

    g_vt->debug_fail_fill_draw(g_ren, 1);
    const uint32_t first = g_vt->record_row_glyphs(g_ren, &view, 0, pos, 32);
    ASSERT_TRUE(first > 0);
    ASSERT_TRUE(first < full);

    g_vt->debug_fail_fill_draw(g_ren, 0);
    ASSERT_EQ(0u, g_vt->record_row_glyphs(g_ren, &view, 0, pos, 32));

    g_vt->debug_fail_fill_draw(g_ren, -1);
    ASSERT_EQ(full, g_vt->record_row_glyphs(g_ren, &view, 0, pos, 32));

    close_mem_doc(file, doc, pool);
}

/* bug.txt regression: two WWW words on one row must share the Consolas
 * baseline. The ✅ (U+2705 < 0x2E80) used to fall through the symbol-slot
 * gate into the base segment, its fallback run lifted the segment's
 * line baseline and dragged the second WWW down ~0.5em. */
UTEST(render, bug_www_one_baseline)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("WWW \xF0\x9F\x8E\x89 WWW\xE2\x9C\x85", pool, &file);
    ASSERT_TRUE(doc != NULL);
    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = true };

    float cw = cell_w();
    BrdGlyphPos pos[32];
    uint32_t n = g_vt->record_row_glyphs(g_ren, &view, 0, pos, 32);
    printf("record bug row: %u glyphs\n", n);
    for (uint32_t i = 0; i < n; i++)
        printf("  g%02u text_pos=%3u x=%8.2f y=%7.2f slot=[%8.2f, %8.2f]\n",
               i, pos[i].text_pos, pos[i].x, pos[i].y,
               pos[i].valid_left, pos[i].valid_right);
    ASSERT_EQ(10u, n);

    /* both WWW runs keep the base-font baseline (consolas segments) */
    ASSERT_NEAR(pos[0].y, pos[5].y, 0.25f);
    ASSERT_NEAR(pos[0].y, pos[8].y, 0.25f);

    /* grid: WWW 0..3, emoji 4..6, space 6..7, WWW 7..10, ✅ 10..12 */
    ASSERT_NEAR(pos[4].x, 4.0f * cw, 0.3f);
    ASSERT_NEAR(pos[5].x, 6.0f * cw, 0.3f);
    ASSERT_NEAR(pos[6].x, 7.0f * cw, 0.3f);
    ASSERT_NEAR(pos[9].x, 10.0f * cw, 0.3f);
    ASSERT_NEAR(pos[9].valid_right - pos[9].valid_left, 2.0f * cw, 0.3f);

    close_mem_doc(file, doc, pool);
}

UTEST(render, style_recording)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("\"key\": 42 // c\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_JSON));
    /* painting serves tier A only once the scan publishes the row */
    ASSERT_TRUE(brd_lex_scan_to(doc, 0, UINT32_MAX));

    BrdView view = { .doc = doc, .show_invisibles = false };
    BrdGlyphPos pos[64];
    uint32_t n = g_vt->record_row_glyphs(g_ren, &view, 0, pos, 64);
    ASSERT_EQ(14u, n);
    ASSERT_EQ(10u, pos[0].style);   /* quote: punct capture wins (kind 9) */
    ASSERT_EQ(3u, pos[1].style);    /* "key" body -> STRING (tier A) */
    ASSERT_EQ(0u, pos[5].style);    /* ':' stays plain */
    ASSERT_EQ(5u, pos[7].style);    /* 42 -> BRD_LEX_K_NUMBER */
    ASSERT_EQ(BRD_LEX_K_COMMENT + 1u, pos[10].style); /* //: comment colour */

    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_JS));
    ASSERT_TRUE(brd_lex_scan_to(doc, 0, UINT32_MAX));
    n = g_vt->record_row_glyphs(g_ren, &view, 0, pos, 64);
    ASSERT_EQ(14u, n);
    ASSERT_EQ(10u, pos[0].style);   /* JS: quote punct wins */
    ASSERT_EQ(3u, pos[1].style);    /* JS treats "key" body as a string */

    close_mem_doc(file, doc, pool);
}

UTEST(render, invalid_token_style)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("{\"a\": 1 x}\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_JSON));
    ASSERT_TRUE(brd_lex_scan_to(doc, 0, UINT32_MAX));

    BrdView view = { .doc = doc, .show_invisibles = false };
    BrdGlyphPos pos[64];
    uint32_t n = g_vt->record_row_glyphs(g_ren, &view, 0, pos, 64);
    ASSERT_TRUE(n > 0);
    int found = 0;
    for (uint32_t i = 0; i < n; i++)
        if (pos[i].style == BRD_LEX_K_INVALID + 1u) found = 1;
    ASSERT_TRUE(found);
    close_mem_doc(file, doc, pool);
}

UTEST(render, diag_underline_runs)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("{\"a\": 1,}\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_diag_attach(doc, BRD_DIAG_JSON, BRD_DIAG_JSON_STRICT));
    for (int i = 0; i < 100 && brd_diag_pending(doc); i++)
        brd_diag_scan_step(doc, 4096);
    ASSERT_EQ(1u, brd_diag_count(doc));

    BrdView view = { .doc = doc, .show_invisibles = false };
    BrdDiagRun runs[8];
    uint32_t n = g_vt->record_diag_runs(g_ren, &view, 0, runs, 8);
    ASSERT_EQ(1u, n);
    ASSERT_EQ((UINT8)BRD_DIAG_SEV_ERROR, runs[0].severity);
    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);
    ASSERT_NEAR(runs[0].x0, pl + 7.0f * cw, 0.5f);
    ASSERT_NEAR(runs[0].x1, pl + 8.0f * cw, 0.5f);
    ASSERT_NEAR(runs[0].y, pt + lh - 1.0f, 0.01f);
    ASSERT_NEAR(runs[0].amp, 1.5f, 0.01f);
    ASSERT_NEAR(runs[0].step, 3.0f, 0.01f);
    ASSERT_NEAR(runs[0].width, 1.5f, 0.01f);

    HWND hi_wnd = NULL;
    EditRenderer *hi = extra_renderer(192, &hi_wnd);
    ASSERT_TRUE(hi != NULL);
    BrdDiagRun hruns[8];
    uint32_t hn = g_vt->record_diag_runs(hi, &view, 0, hruns, 8);
    ASSERT_EQ(1u, hn);
    float hcw, hlh, hpl, hpt, hpr;
    g_vt->get_geometry(hi, doc, &hcw, &hlh, &hpl, &hpt, &hpr);
    ASSERT_NEAR(hruns[0].y, hpt + hlh - 2.0f, 0.01f);
    ASSERT_NEAR(hruns[0].amp, 3.0f, 0.01f);
    ASSERT_NEAR(hruns[0].step, 6.0f, 0.01f);
    ASSERT_NEAR(hruns[0].width, 3.0f, 0.01f);
    g_vt->destroy(hi);
    DestroyWindow(hi_wnd);
    close_mem_doc(file, doc, pool);
}

UTEST(render, diag_gutter_marks)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("{\"a\": 1,}\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_diag_attach(doc, BRD_DIAG_JSON, BRD_DIAG_JSON_STRICT));
    for (int i = 0; i < 100 && brd_diag_pending(doc); i++)
        brd_diag_scan_step(doc, 4096);
    ASSERT_EQ(1u, brd_diag_count(doc));

    BrdView view = { .doc = doc, .show_invisibles = false };
    BrdGutterMark marks[8];
    uint32_t n = g_vt->record_gutter_marks(g_ren, &view, marks, 8);
    ASSERT_EQ(1u, n);
    ASSERT_EQ(0u, marks[0].row);
    ASSERT_EQ((UINT8)BRD_DIAG_SEV_ERROR, marks[0].severity);
    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);
    float gw = g_vt->gutter_width(g_ren, doc);
    float pad_x = cw - 1.0f;
    if (pad_x < 1.0f) pad_x = 1.0f;
    if (pad_x > 2.0f) pad_x = 2.0f;
    ASSERT_NEAR(marks[0].x, gw - cw - cw - pad_x, 0.05f);
    ASSERT_NEAR(marks[0].y, pt + 1.0f, 0.05f);
    ASSERT_NEAR(marks[0].w, cw + 2.0f * pad_x, 0.05f);
    ASSERT_NEAR(marks[0].h, lh - 2.0f, 0.05f);
    ASSERT_TRUE(marks[0].x > cw);
    ASSERT_TRUE(marks[0].x + marks[0].w < gw);
    ASSERT_TRUE(marks[0].y + marks[0].h < pt + lh);

    HWND hi_wnd = NULL;
    EditRenderer *hi = extra_renderer(192, &hi_wnd);
    ASSERT_TRUE(hi != NULL);
    BrdGutterMark hmarks[8];
    uint32_t hn = g_vt->record_gutter_marks(hi, &view, hmarks, 8);
    ASSERT_EQ(1u, hn);
    float hcw, hlh, hpl, hpt, hpr;
    g_vt->get_geometry(hi, doc, &hcw, &hlh, &hpl, &hpt, &hpr);
    float hgw = g_vt->gutter_width(hi, doc);
    float hpad = hcw - 2.0f;
    if (hpad < 1.0f) hpad = 1.0f;
    if (hpad > 4.0f) hpad = 4.0f;
    ASSERT_NEAR(hmarks[0].x, hgw - hcw - hcw - hpad, 0.05f);
    ASSERT_NEAR(hmarks[0].y, hpt + 2.0f, 0.05f);
    ASSERT_NEAR(hmarks[0].w, hcw + 2.0f * hpad, 0.05f);
    ASSERT_NEAR(hmarks[0].h, hlh - 4.0f, 0.05f);
    g_vt->destroy(hi);
    DestroyWindow(hi_wnd);

    g_vt->set_gutter(g_ren, false);
    n = g_vt->record_gutter_marks(g_ren, &view, marks, 8);
    ASSERT_EQ(0u, n);
    g_vt->set_gutter(g_ren, true);
    close_mem_doc(file, doc, pool);
}

UTEST(render, diag_warn_runs_and_gutter)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("a,b,c\nx,y\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_diag_attach(doc, BRD_DIAG_CSV, BRD_DIAG_CSV_COMMA));
    for (int i = 0; i < 100 && brd_diag_pending(doc); i++)
        brd_diag_scan_step(doc, 4096);
    ASSERT_EQ(1u, brd_diag_count(doc));

    BrdView view = { .doc = doc, .show_invisibles = false };
    BrdDiagRun runs[8];
    uint32_t n = g_vt->record_diag_runs(g_ren, &view, 1, runs, 8);
    ASSERT_EQ(1u, n);
    ASSERT_EQ((UINT8)BRD_DIAG_SEV_WARN, runs[0].severity);
    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);
    ASSERT_NEAR(runs[0].x0, pl, 0.5f);
    ASSERT_NEAR(runs[0].x1, pl + cw, 0.5f);

    BrdGutterMark marks[8];
    uint32_t mn = g_vt->record_gutter_marks(g_ren, &view, marks, 8);
    ASSERT_EQ(1u, mn);
    ASSERT_EQ(1u, marks[0].row);
    ASSERT_EQ((UINT8)BRD_DIAG_SEV_WARN, marks[0].severity);
    close_mem_doc(file, doc, pool);
}

UTEST(render, diag_error_wins_over_warning)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("<div><legend>x\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_diag_attach(doc, BRD_DIAG_HTML, 0));
    for (int i = 0; i < 100 && brd_diag_pending(doc); i++)
        brd_diag_scan_step(doc, 4096);
    uint32_t errors = 0, warnings = 0;
    brd_diag_counts(doc, &errors, &warnings);
    ASSERT_EQ(2u, errors);
    ASSERT_EQ(1u, warnings);

    BrdView view = { .doc = doc, .show_invisibles = false };
    BrdDiagRun runs[8];
    uint32_t n = g_vt->record_diag_runs(g_ren, &view, 0, runs, 8);
    ASSERT_EQ(2u, n);
    for (uint32_t i = 0; i < n; i++)
        ASSERT_EQ((UINT8)BRD_DIAG_SEV_ERROR, runs[i].severity);

    BrdGutterMark marks[8];
    uint32_t mn = g_vt->record_gutter_marks(g_ren, &view, marks, 8);
    ASSERT_EQ(1u, mn);
    ASSERT_EQ((UINT8)BRD_DIAG_SEV_ERROR, marks[0].severity);
    close_mem_doc(file, doc, pool);
}

UTEST(render, diag_gutter_badge_multidigit)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    char text[64];
    memset(text, '\n', 11);
    memcpy(text + 11, "{\"a\": 1,}\n", 10);
    text[21] = 0;
    BrdDoc *doc = mem_doc(text, pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_diag_attach(doc, BRD_DIAG_JSON, BRD_DIAG_JSON_STRICT));
    for (int i = 0; i < 100 && brd_diag_pending(doc); i++)
        brd_diag_scan_step(doc, 4096);
    ASSERT_EQ(1u, brd_diag_count(doc));
    const BrdDiagSpan *spans = NULL;
    uint32_t sc = 0;
    ASSERT_TRUE(brd_diag_line_view(doc, 11, &spans, &sc) > 0);

    BrdView view = { .doc = doc, .show_invisibles = false };
    BrdGutterMark marks[8];
    uint32_t n = g_vt->record_gutter_marks(g_ren, &view, marks, 8);
    ASSERT_EQ(1u, n);
    ASSERT_EQ(11u, marks[0].row);
    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);
    float gw = g_vt->gutter_width(g_ren, doc);
    float pad_x = cw - 1.0f;
    if (pad_x < 1.0f) pad_x = 1.0f;
    if (pad_x > 2.0f) pad_x = 2.0f;
    ASSERT_NEAR(marks[0].x, gw - cw - 2.0f * cw - pad_x, 0.05f);
    ASSERT_NEAR(marks[0].w, 2.0f * cw + 2.0f * pad_x, 0.05f);
    close_mem_doc(file, doc, pool);
}

/* Exactly `lines` rows: LFs between rows, no trailing empty line. */
static BrdDoc *lines_doc(int lines, FloPool *pool, BrdFile **file_out)
{
    if (lines < 1) lines = 1;
    size_t n = (size_t)lines;
    uint8_t *buf = (uint8_t *)malloc(n + 1);
    if (!buf) return NULL;
    memset(buf, '\n', n - 1);
    buf[n - 1] = 'x';
    buf[n] = 0;
    *file_out = brd_file_from_mem(buf, (uint32_t)n);
    return *file_out ? brd_doc_from_file(*file_out, pool) : NULL;
}

/* Band width: line-number digits plus one spare digit cell and one
 * padding cell per side, all riding on cell_w (DPI and font size). */
UTEST(render, gutter_width_rule)
{
    ASSERT_TRUE(ensure_renderer());
    float cw96 = cell_w();
    ASSERT_TRUE(cw96 > 0.0f);

    static const int counts[] = { 1, 9, 10, 99, 100, 999, 1000, 9999 };
    int prev_cells = 0;
    float prev_gw = 0.0f;
    for (size_t i = 0; i < sizeof counts / sizeof counts[0]; i++) {
        int lines = counts[i];
        FloPool *pool = flo_pool_create(4, test_vmem_ops());
        ASSERT_TRUE(pool != NULL);
        BrdFile *file = NULL;
        BrdDoc *doc = lines_doc(lines, pool, &file);
        ASSERT_TRUE(doc != NULL);
        ASSERT_EQ((int32_t)lines, doc->line_count);

        int digits = 1;
        for (int v = lines; v >= 10; v /= 10) digits++;
        int cells = digits + 3;
        float gw = g_vt->gutter_width(g_ren, doc);
        ASSERT_NEAR(gw, (float)cells * cw96, 0.01f);
        BrdView view = { .doc = doc };
        ASSERT_NEAR(origin_x(&view), gw + 4.0f, 0.01f);
        if (i > 0)
            ASSERT_NEAR(gw - prev_gw, (float)(cells - prev_cells) * cw96,
                        0.01f);
        prev_cells = cells;
        prev_gw = gw;
        close_mem_doc(file, doc, pool);
    }

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdFile *file = NULL;
    BrdDoc *doc = lines_doc(1000, pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_NEAR(g_vt->gutter_width(g_ren, doc), 7.0f * cw96, 0.01f);

    BrdView view = { .doc = doc };
    g_vt->set_gutter(g_ren, false);
    ASSERT_NEAR(g_vt->gutter_width(g_ren, doc), 0.0f, 0.001f);
    ASSERT_NEAR(origin_x(&view), 1.0f, 0.01f);
    g_vt->set_gutter(g_ren, true);

    HWND hi_wnd = NULL;
    EditRenderer *hi = extra_renderer(192, &hi_wnd);
    ASSERT_TRUE(hi != NULL);
    float cw192 = 0.0f, lh, pl, pt, pr;
    g_vt->get_geometry(hi, doc, &cw192, &lh, &pl, &pt, &pr);
    ASSERT_NEAR(cw192, 2.0f * cw96, 0.5f);
    ASSERT_NEAR(g_vt->gutter_width(hi, doc), 7.0f * cw192, 0.01f);
    g_vt->destroy(hi);
    DestroyWindow(hi_wnd);
    close_mem_doc(file, doc, pool);
}

UTEST(render, theme_invalid_color)
{
    BrdTheme light, dark;
    win_theme_init(&light, WIN_THEME_LIGHT);
    win_theme_init(&dark, WIN_THEME_DARK);
    const BrdThemeColor *li = &light.syntax[BRD_LEX_K_INVALID - 1];
    const BrdThemeColor *di = &dark.syntax[BRD_LEX_K_INVALID - 1];
    ASSERT_NEAR(li->r, 0.804f, 0.002f);
    ASSERT_NEAR(li->g, 0.192f, 0.002f);
    ASSERT_NEAR(li->b, 0.192f, 0.002f);
    ASSERT_NEAR(li->a, 1.0f, 0.001f);
    ASSERT_NEAR(di->r, 0.957f, 0.002f);
    ASSERT_NEAR(di->g, 0.278f, 0.002f);
    ASSERT_NEAR(di->b, 0.278f, 0.002f);
    ASSERT_NEAR(di->a, 1.0f, 0.001f);
}

UTEST(render, lex_off_drops_cached_styles)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("\"key\": 42 // c\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_JSON));

    BrdView view = { .doc = doc };
    BrdGlyphPos pos[64];
    uint32_t n = g_vt->record_row_glyphs(g_ren, &view, 0, pos, 64);
    ASSERT_TRUE(n > 0);
    int styled = 0;
    for (uint32_t i = 0; i < n; i++)
        if (pos[i].style != 0) styled++;
    ASSERT_TRUE(styled > 0);   /* tier-B colours are cached before Off */

    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_NONE));
    n = g_vt->record_row_glyphs(g_ren, &view, 0, pos, 64);
    ASSERT_TRUE(n > 0);
    for (uint32_t i = 0; i < n; i++)
        EXPECT_EQ(0u, pos[i].style);
    close_mem_doc(file, doc, pool);
}

/* A8: nested spans. The JS grammar wraps the declaration in
 * meta.function.js (kind 7) and emits its capture sub-spans after it; the
 * later, innermost span must win. The renderer used to keep the first
 * covering span, so async/function shared the function-name colour. */
UTEST(render, nested_span_styles)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("async function fetchWithTimeout() {}\n", pool,
                          &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_JS));
    ASSERT_TRUE(brd_lex_scan_to(doc, 0, UINT32_MAX));

    BrdView view = { .doc = doc, .show_invisibles = false };
    BrdGlyphPos pos[64];
    uint32_t n = g_vt->record_row_glyphs(g_ren, &view, 0, pos, 64);
    ASSERT_EQ(36u, n);
    ASSERT_EQ(4u, pos[0].style);    /* async -> storage.modifier (kind 3) */
    ASSERT_EQ(8u, pos[5].style);    /* space under meta.function (kind 7) */
    ASSERT_EQ(4u, pos[6].style);    /* function -> storage.type (kind 3) */
    ASSERT_EQ(8u, pos[15].style);   /* name -> entity.name.function (7) */
    ASSERT_EQ(10u, pos[31].style);  /* '(' -> punctuation (kind 9) */

    close_mem_doc(file, doc, pool);
}

/* Mega line (> 32 KB): the renderer has to lex the visible byte window,
 * so the tail of the line is styled even though tier A skips the row. */
UTEST(render, mega_line_tail_styles)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    enum { N = 4000 };
    size_t cap = (size_t)N * 24 + 64;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    text[n++] = '{';
    for (int i = 0; i < N; i++)
        n += (size_t)snprintf(text + n, cap - n, "\"key%d\":%d,", i, i * 7);
    text[n++] = '}';
    text[n++] = '\n';
    text[n] = 0;

    BrdFile *file;
    BrdDoc *doc = mem_doc(text, pool, &file);
    free(text);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_JSON));

    BrdView view = { .doc = doc, .show_invisibles = false,
                     .h_scroll = (int)n - 120 };
    BrdGlyphPos pos[64];
    uint32_t got = g_vt->record_row_glyphs(g_ren, &view, 0, pos, 64);
    ASSERT_TRUE(got > 0);
    int has_key = 0, has_num = 0;
    for (uint32_t i = 0; i < got; i++) {
        if (pos[i].style == BRD_LEX_K_TYPE + 1u) has_key = 1;
        if (pos[i].style == BRD_LEX_K_NUMBER + 1u) has_num = 1;
    }
    ASSERT_TRUE(has_key);
    ASSERT_TRUE(has_num);

    close_mem_doc(file, doc, pool);
}

UTEST(render, bracket_fills)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("(a)\n", pool, &file);
    ASSERT_TRUE(doc != NULL);

    BrdView view = { .doc = doc, .caret_row = 0, .caret_col = 0,
                     .brk_kind = 1, .brk_row0 = 0, .brk_col0 = 0,
                     .brk_row1 = 0, .brk_col1 = 2 };
    BrdFillRect f[64];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 64);
    float xs[2];
    uint32_t got = 0;
    for (uint32_t i = 0; i < n && got < 2; i++)
        if (f[i].kind == BRD_FILL_BRACKET && f[i].row == 0)
            xs[got++] = f[i].x;
    ASSERT_EQ(2u, got);
    float cw = cell_w();
    ASSERT_NEAR(xs[0], origin_x(&view), 0.1f);
    ASSERT_NEAR(xs[1], origin_x(&view) + 2.0f * cw, 0.1f);

    /* an active selection hides the pair, like VS Code */
    view.has_selection = true;
    view.sel_mode = BRD_SEL_STREAM;
    view.sel_row0 = 0; view.sel_col0 = 0;
    view.sel_row1 = 0; view.sel_col1 = 1;
    n = g_vt->record_frame_fills(g_ren, &view, f, 64);
    ASSERT_EQ(UINT32_MAX, find_fill(f, n, BRD_FILL_BRACKET, 0));

    view.has_selection = false;
    n = g_vt->record_frame_fills(g_ren, &view, f, 64);
    ASSERT_TRUE(find_fill(f, n, BRD_FILL_BRACKET, 0) != UINT32_MAX);

    /* unmatched opener: one error-colored cell, no normal bracket fill */
    BrdView un = { .doc = doc, .caret_row = 0, .caret_col = 0,
                   .brk_kind = BRD_BRACKET_UNMATCHED,
                   .brk_row0 = 0, .brk_col0 = 0, .brk_len0 = 1,
                   .brk_row1 = -1 };
    n = g_vt->record_frame_fills(g_ren, &un, f, 64);
    ASSERT_TRUE(find_fill(f, n, BRD_FILL_BRACKET_ERR, 0) != UINT32_MAX);
    ASSERT_EQ(UINT32_MAX, find_fill(f, n, BRD_FILL_BRACKET, 0));
    close_mem_doc(file, doc, pool);

    /* wrap: the closing bracket is ten cells into the second visual row */
    pool = flo_pool_create(4, test_vmem_ops());
    doc = mem_doc("(abcdefghij)\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    BrdWrap *w = brd_wrap_create();
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_reset(w, 1));
    ASSERT_TRUE(brd_wrap_set_width(w, 1, 8));

    view = (BrdView){ .doc = doc, .wrap = true, .wrap_state = w,
                      .caret_row = 0, .caret_col = 0,
                      .brk_kind = 1, .brk_row0 = 0, .brk_col0 = 0,
                      .brk_row1 = 0, .brk_col1 = 11 };
    n = g_vt->record_frame_fills(g_ren, &view, f, 64);
    got = 0;
    float ys[2] = { 0.0f, 0.0f };
    for (uint32_t i = 0; i < n && got < 2; i++)
        if (f[i].kind == BRD_FILL_BRACKET) {
            xs[got] = f[i].x;
            ys[got] = f[i].y;
            got++;
        }
    ASSERT_EQ(2u, got);
    float lh = 0.0f, pl = 0.0f, pt = 0.0f, pr = 0.0f;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);
    ASSERT_NEAR(ys[1] - ys[0], lh, 0.5f);
    ASSERT_NEAR(xs[1], origin_x(&view) + 3.0f * cw, 0.6f);

    /* wrap, bracket line starts at visual row 3: the line's first row is
     * part of the bracket's visual row (Y and row window both follow) */
    brd_wrap_destroy(w);
    close_mem_doc(file, doc, pool);
    pool = flo_pool_create(4, test_vmem_ops());
    doc = mem_doc("aaaaaaaaaaaaaaaaaaaaaaaaa\n"
                  "(bcdefghijklmnopqrstuvwx)\n", pool, &file);
    ASSERT_TRUE(doc != NULL);
    w = brd_wrap_create();
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_reset(w, 2));
    ASSERT_TRUE(brd_wrap_set_width(w, 2, 10));
    ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));
    ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 1));

    view = (BrdView){ .doc = doc, .wrap = true, .wrap_state = w,
                      .brk_kind = 1, .brk_row0 = 1, .brk_col0 = 0,
                      .brk_row1 = 1, .brk_col1 = 24 };
    n = g_vt->record_frame_fills(g_ren, &view, f, 64);
    got = 0;
    for (uint32_t i = 0; i < n && got < 2; i++)
        if (f[i].kind == BRD_FILL_BRACKET && f[i].row == 1) {
            xs[got] = f[i].x;
            ys[got] = f[i].y;
            got++;
        }
    ASSERT_EQ(2u, got);
    ASSERT_NEAR(ys[0], pt + 3.0f * lh, 0.5f);
    ASSERT_NEAR(ys[1], pt + 5.0f * lh, 0.5f);
    ASSERT_NEAR(xs[0], origin_x(&view), 0.1f);
    ASSERT_NEAR(xs[1], origin_x(&view) + 4.0f * cw, 0.6f);

    /* scrolled past the first visual rows: the logical row index must not
     * be clipped against the visual range */
    view.v_scroll = 2;
    n = g_vt->record_frame_fills(g_ren, &view, f, 64);
    got = 0;
    for (uint32_t i = 0; i < n && got < 2; i++)
        if (f[i].kind == BRD_FILL_BRACKET && f[i].row == 1) {
            ys[got] = f[i].y;
            got++;
        }
    ASSERT_EQ(2u, got);
    ASSERT_NEAR(ys[0], pt + 1.0f * lh, 0.5f);
    ASSERT_NEAR(ys[1], pt + 3.0f * lh, 0.5f);

    brd_wrap_destroy(w);
    close_mem_doc(file, doc, pool);
}

/* The tier-A scan mark is a narrow segment at the client's right edge,
 * growing from the top; the platform drives it via set_scan_mark. */
UTEST(render, scan_progress_fill)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc("a", 320, &pool);
    ASSERT_TRUE(doc != NULL);
    BrdFile *file = doc->file;

    RECT rc;
    ASSERT_TRUE(GetClientRect(g_wnd, &rc));
    g_vt->resize(g_ren, (UINT)rc.right, (UINT)rc.bottom);
    float W = (float)rc.right, H = (float)rc.bottom;
    BrdView view = { .doc = doc };

    BrdFillRect f[64];
    g_vt->set_scan_mark(g_ren, 0.5f);
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    uint32_t i = find_fill(f, n, BRD_FILL_SCAN_PROGRESS, -1);
    ASSERT_TRUE(i != UINT32_MAX);
    /* 4 DIP at the test renderer's 96 DPI. */
    ASSERT_NEAR(f[i].x, W - 4.0f, 0.05f);
    ASSERT_NEAR(f[i].y, 0.0f, 0.05f);
    ASSERT_NEAR(f[i].w, 4.0f, 0.05f);
    ASSERT_NEAR(f[i].h, H * 0.5f, 0.05f);

    g_vt->set_scan_mark(g_ren, 1.0f);
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    i = find_fill(f, n, BRD_FILL_SCAN_PROGRESS, -1);
    ASSERT_TRUE(i != UINT32_MAX);
    ASSERT_NEAR(f[i].h, H, 0.05f);

    g_vt->set_scan_mark(g_ren, -1.0f);
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    ASSERT_EQ(UINT32_MAX, find_fill(f, n, BRD_FILL_SCAN_PROGRESS, -1));

    /* the mark does not depend on the line-number gutter */
    g_vt->set_scan_mark(g_ren, 0.25f);
    g_vt->set_gutter(g_ren, false);
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    i = find_fill(f, n, BRD_FILL_SCAN_PROGRESS, -1);
    ASSERT_TRUE(i != UINT32_MAX);
    ASSERT_NEAR(f[i].x, W - 4.0f, 0.05f);
    g_vt->set_gutter(g_ren, true);
    g_vt->set_scan_mark(g_ren, -1.0f);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

UTEST(render, crosshair_and_block_caret)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("\xE6\xBC\xA2\xE5\xAD\x97\r\nab", pool, &file);
    ASSERT_TRUE(doc != NULL);

    BrdView view = { .doc = doc, .show_invisibles = false,
                     .show_crosshair = true, .caret_visible = true,
                     .overwrite = true, .caret_row = 0, .caret_col = 3 };

    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);
    float gw = pl - 4.0f;

    BrdFillRect f[32];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 32);

    uint32_t ir = find_fill(f, n, BRD_FILL_XHAIR_ROW, 0);
    ASSERT_TRUE(ir != UINT32_MAX);
    ASSERT_NEAR(f[ir].x, gw, 0.05f);
    ASSERT_NEAR(f[ir].h, lh, 0.05f);
    ASSERT_TRUE(f[ir].w > 100.0f);

    /* caret on 字 (cell 2, 2 cells wide): column band is one cell wide
     * regardless of the cluster under the caret */
    uint32_t icol = find_fill(f, n, BRD_FILL_XHAIR_COL, 0);
    uint32_t icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icol != UINT32_MAX && icar != UINT32_MAX);
    ASSERT_NEAR(f[icol].x, pl + 2.0f * cw, 0.05f);
    ASSERT_NEAR(f[icol].w, cw, 0.05f);
    ASSERT_NEAR(f[icar].x, pl + 2.0f * cw, 0.05f);
    ASSERT_NEAR(f[icar].w, 2.0f * cw, 0.05f);
    ASSERT_NEAR(f[icar].h, lh, 0.05f);

    close_mem_doc(file, doc, pool);
}

UTEST(render, caret_past_eol_shape)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("\xE6\xBC\xA2\xE5\xAD\x97", pool, &file);
    ASSERT_TRUE(doc != NULL);

    BrdView view = { .doc = doc, .show_invisibles = false,
                     .caret_visible = true,
                     .caret_row = 0, .caret_col = 6 };

    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);

    BrdFillRect f[32];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    uint32_t icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl + 4.0f * cw, 0.05f);
    ASSERT_NEAR(f[icar].h, lh - 2.0f, 0.05f);   /* insert: bar, not a block */

    /* overwrite stays a block: one cell past the last cluster */
    view.overwrite = true;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl + 4.0f * cw, 0.05f);
    ASSERT_NEAR(f[icar].w, cw, 0.05f);
    ASSERT_NEAR(f[icar].h, lh, 0.05f);

    /* the window start lives in the spans, not in the text origin */
    view.h_scroll = 2;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl + 2.0f * cw, 0.05f);
    ASSERT_NEAR(f[icar].w, cw, 0.05f);

    /* a BLOCK caret past the line end is the same thin bar */
    view.overwrite = false;
    view.h_scroll = 0;
    (void)brd_view_set_block(&view, 0, 6, 0, 7);
    view.caret_cell = 6;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl + 6.0f * cw, 0.05f);
    ASSERT_NEAR(f[icar].w, 2.0f, 0.05f);
    ASSERT_NEAR(f[icar].h, lh - 2.0f, 0.05f);

    view.h_scroll = 2;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl + 4.0f * cw, 0.05f);

    close_mem_doc(file, doc, pool);
}

UTEST(render, vspace_caret_shape)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("ab", pool, &file);
    ASSERT_TRUE(doc != NULL);

    BrdView view = { .doc = doc, .caret_visible = true, .vspace = true,
                     .caret_row = 0, .caret_col = 2, .caret_cell = 4,
                     .caret_voff = 2 };

    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);

    BrdFillRect f[32];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    uint32_t icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl + 4.0f * cw, 0.05f);
    ASSERT_NEAR(f[icar].h, lh - 2.0f, 0.05f);   /* insert: bar */

    view.overwrite = true;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl + 4.0f * cw, 0.05f);
    ASSERT_NEAR(f[icar].w, cw, 0.05f);
    ASSERT_NEAR(f[icar].h, lh, 0.05f);

    close_mem_doc(file, doc, pool);
}

UTEST(render, vspace_intra_tab_caret_shape)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("\tab", pool, &file);
    ASSERT_TRUE(doc != NULL);

    BrdView view = { .doc = doc, .caret_visible = true, .vspace = true,
                     .overwrite = true, .caret_row = 0, .caret_col = 1,
                     .caret_cell = 3 };

    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);

    BrdFillRect f[32];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    uint32_t icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl + 3.0f * cw, 0.05f); /* intra-tab cell */
    ASSERT_NEAR(f[icar].w, cw, 0.05f);

    view.caret_cell = 0;
    view.caret_col = 0;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl, 0.05f);             /* whole tab block */
    ASSERT_NEAR(f[icar].w, 4.0f * cw, 0.05f);

    close_mem_doc(file, doc, pool);
}

UTEST(render, vspace_intra_wide_overwrite_caret)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("\xE5\xAD\x97\xE5\xAD\x97", pool, &file); /* 字字 */
    ASSERT_TRUE(doc != NULL);

    BrdView view = { .doc = doc, .caret_visible = true, .vspace = true,
                     .overwrite = true, .caret_row = 0, .caret_col = 3,
                     .caret_cell = 1 };

    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);

    BrdFillRect f[32];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    uint32_t icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl + cw, 0.05f);   /* one cell inside the glyph */
    ASSERT_NEAR(f[icar].w, cw, 0.05f);
    ASSERT_NEAR(f[icar].h, lh, 0.05f);

    view.caret_cell = 0;
    view.caret_col = 0;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl, 0.05f);        /* boundary: whole glyph */
    ASSERT_NEAR(f[icar].w, 2.0f * cw, 0.05f);

    view.caret_cell = 2;
    view.caret_col = 3;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl + 2.0f * cw, 0.05f);
    ASSERT_NEAR(f[icar].w, 2.0f * cw, 0.05f);

    close_mem_doc(file, doc, pool);
}

/* Overwrite keeps the block on both sides of a wrap break: the END side
 * is the upper row's right pad, the START side the lower row's first
 * cluster. Insert mode stays a thin bar. */
UTEST(render, wrap_overwrite_caret_at_row_ends)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = NULL;
    BrdDoc *doc = wrapped_doc(&pool, 25);
    ASSERT_TRUE(doc != NULL);

    BrdWrap *w = brd_wrap_create();
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_reset(w, 1));
    ASSERT_TRUE(brd_wrap_set_width(w, 1, 10));

    BrdView view = { .doc = doc, .wrap = true, .wrap_state = w,
                     .caret_visible = true, .overwrite = true,
                     .caret_row = 0, .caret_col = 10,
                     .caret_affinity = BRD_WRAP_AFFINITY_END };
    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);

    BrdFillRect f[32];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    uint32_t icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl + 10.0f * cw, 0.65f);
    ASSERT_NEAR(f[icar].y, pt, 0.5f);
    ASSERT_NEAR(f[icar].w, cw, 0.65f);
    ASSERT_NEAR(f[icar].h, lh, 0.5f);

    /* START: the same byte is the lower row's first cluster */
    view.caret_affinity = BRD_WRAP_AFFINITY_START;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl, 0.65f);
    ASSERT_NEAR(f[icar].y, pt + lh, 0.5f);
    ASSERT_NEAR(f[icar].w, cw, 0.65f);
    ASSERT_NEAR(f[icar].h, lh, 0.5f);

    /* insert at the same break: the bar on the END side */
    view.overwrite = false;
    view.caret_affinity = BRD_WRAP_AFFINITY_END;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl + 10.0f * cw, 0.65f);
    ASSERT_NEAR(f[icar].y, pt + 1.0f, 0.5f);
    ASSERT_NEAR(f[icar].w, 2.0f, 0.05f);
    ASSERT_NEAR(f[icar].h, lh - 2.0f, 0.05f);

    /* h_scroll shifts the row: the block follows the row end */
    view.overwrite = true;
    view.h_scroll = 3;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl + 7.0f * cw, 0.65f);
    ASSERT_NEAR(f[icar].w, cw, 0.65f);

    brd_wrap_destroy(w);
    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

/* A caret whose column is scrolled out to the left must not paint over
 * the gutter (it is drawn topmost); the crosshair column band follows
 * the caret, the row band only follows the row. */
UTEST(render, caret_scrolled_out_left_is_not_drawn)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    BrdDoc *doc = mem_doc("abcdef", pool, &file);
    ASSERT_TRUE(doc != NULL);

    BrdView view = { .doc = doc, .caret_visible = true,
                     .show_crosshair = true, .caret_row = 0, .caret_col = 3 };

    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);

    BrdFillRect f[32];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    uint32_t icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_TRUE(f[icar].x >= pl - 0.05f);

    view.h_scroll = 20;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    icar = find_fill(f, n, BRD_FILL_CARET, 0);
    uint32_t icol = find_fill(f, n, BRD_FILL_XHAIR_COL, 0);
    ASSERT_TRUE(icar == UINT32_MAX && icol == UINT32_MAX);
    ASSERT_TRUE(find_fill(f, n, BRD_FILL_XHAIR_ROW, 0) != UINT32_MAX);

    /* inside the window the caret sits at cell minus the window start */
    view.h_scroll = 2;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    icar = find_fill(f, n, BRD_FILL_CARET, 0);
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_NEAR(f[icar].x, pl + 1.0f * cw, 0.05f);   /* caret col 3 = cell 3 */

    close_mem_doc(file, doc, pool);
}

/* ── M3: scrollbar-driven thumb jumps on the 2.3 MB line ───────────── */

UTEST(render, sample_minified_thumb_jump_cpu_cost)
{
    ASSERT_TRUE(ensure_renderer());

    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("sample_minified.js", &len);
    if (!raw) {
        printf("sample_minified.js not found (missing checked-in asset)\n");
        return;
    }
    FloPool *pool = flo_pool_create(64, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(raw, len);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    uint32_t cells = brd_grid_line_cells(doc, 0);

    BrdView view = { .doc = doc, .h_scroll = 0, .show_invisibles = false };

    /* CPU cost of a frame (no paint/present): map rebuild + span build
     * for the single huge row. A COLD jump far past the landmarks
     * rescans its whole prefix once (M2 acceptance budget); a thumb
     * DRAG (monotonic positions) is bounded by the landmark spacing. */
    double ms = 0.0;
    BrdGlyphPos glyphs[512];
    double t0 = 0.0, t1 = 0.0;

    /* cold jump 0 -> 1M cells: the one full-prefix rescan */
    g_vt->debug_slice_overflows_reset(g_ren);
    view.h_scroll = (int32_t)1000000u;
    t0 = test_now_ms();
    g_vt->record_row_glyphs(g_ren, &view, 0, glyphs, 512);
    t1 = test_now_ms();
    ms = t1 - t0;
    printf("sample_minified thumb COLD jump 1M: %.2f ms\n", ms);
    ASSERT_EQ(0u, g_vt->debug_slice_overflows(g_ren));
    TIMING_ASSERT(ms < 250.0);

    /* thumb drag: monotonic coarse positions, landmark-bounded */
    double drag_worst = 0.0;
    for (uint32_t pos = 0; pos <= 2200000u; pos += 200000u) {
        if (pos >= cells - 300u) break;
        view.h_scroll = (int32_t)pos;
        g_vt->debug_slice_overflows_reset(g_ren);
        t0 = test_now_ms();
        g_vt->record_row_glyphs(g_ren, &view, 0, glyphs, 512);
        t1 = test_now_ms();
        ms = t1 - t0;
        printf("sample_minified thumb-drag %u: %.2f ms\n", pos, ms);
        if (ms > drag_worst) drag_worst = ms;
        ASSERT_EQ(0u, g_vt->debug_slice_overflows(g_ren));
    }
    printf("sample_minified thumb-drag CPU: worst %.2f ms\n", drag_worst);
    TIMING_ASSERT(drag_worst < 50.0);

    /* big jump BACK is landmark-served */
    view.h_scroll = (int32_t)200000u;
    t0 = test_now_ms();
    g_vt->record_row_glyphs(g_ren, &view, 0, glyphs, 512);
    t1 = test_now_ms();
    ms = t1 - t0;
    printf("sample_minified thumb back-jump 200k: %.2f ms\n", ms);
    TIMING_ASSERT(ms < 50.0);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* ── M3: vertical scroll of a 10+ MB multi-line document ───────────── */

UTEST(render, big_file_vscroll_frames)
{
    ASSERT_TRUE(ensure_renderer());

    const uint32_t lines = 900000;               /* ~10.8 MB */
    const uint32_t wline = 11;
    size_t n = (size_t)lines * (wline + 1);
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    ASSERT_TRUE(buf != NULL);
    for (uint32_t i = 0; i < lines; i++) {
        memset(buf + (size_t)i * (wline + 1), 'a', wline);
        buf[(size_t)i * (wline + 1) + wline] = '\n';
    }
    buf[n] = 0; buf[n + 1] = 0;

    FloPool *pool = flo_pool_create(64, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(buf, (uint32_t)n);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ((int)lines + 1, doc->line_count);   /* trailing empty line */
    brd_cells_recompute_max(doc);

    BrdView view = { .doc = doc, .show_invisibles = false };

    const uint32_t sweep[] = {
        0u, 50000u, 150000u, 300000u, 450000u, 600000u,
        750000u, 899000u, 880000u, 100000u
    };
    double worst_ms = 0.0;
    for (size_t i = 0; i < sizeof(sweep) / sizeof(sweep[0]); i++) {
        view.v_scroll = (int32_t)sweep[i];
        g_vt->debug_slice_overflows_reset(g_ren);
        double t0 = test_now_ms();
        BrdGlyphPos glyphs[512];
        int last = (int)(sweep[i] + 19);
        if (last >= doc->line_count) last = doc->line_count - 1;
        for (int row = (int)sweep[i]; row <= last; row++)
            g_vt->record_row_glyphs(g_ren, &view, row, glyphs, 512);
        double ms = test_now_ms() - t0;
        if (ms > worst_ms) worst_ms = ms;
        ASSERT_EQ(0u, g_vt->debug_slice_overflows(g_ren));
    }
    printf("big-file v_scroll sweep: %u frames, worst %.2f ms\n",
           (unsigned)(sizeof(sweep) / sizeof(sweep[0])), worst_ms);
    TIMING_ASSERT(worst_ms < 100.0);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* ── word wrap (M6) ─────────────────────────────────────────────────── */

/* One active line of `cells` ASCII 'a' (byte columns equal cell columns). */
static BrdDoc *wrapped_doc(FloPool **out_pool, uint32_t cells)
{
    FloPool *pool = flo_pool_create(8, test_vmem_ops());
    if (!pool) return NULL;
    BrdDoc *doc = brd_doc_new(pool);
    if (!doc) { flo_pool_destroy(pool); return NULL; }
    uint8_t *text = (uint8_t *)malloc(cells);
    if (!text) { brd_doc_close(doc); flo_pool_destroy(pool); return NULL; }
    memset(text, 'a', cells);
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 0, 0, text, cells, &ei, &nr, &nc);
    free(text);
    *out_pool = pool;
    return doc;
}

/* A wrapped visual row renders exactly its cell window, and the row
 * origin shifts by the window start (not by h_scroll). */
UTEST(render, wrap_row_slice_and_origin)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = NULL;
    BrdDoc *doc = wrapped_doc(&pool, 35);
    ASSERT_TRUE(doc != NULL);

    BrdWrap *w = brd_wrap_create();
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_reset(w, 1));
    ASSERT_TRUE(brd_wrap_set_width(w, 1, 10));

    BrdView view = { .doc = doc, .wrap = true, .wrap_state = w };
    float cw = cell_w();
    float pl = origin_x(&view);

    BrdWrapRow wr;
    ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));
    ASSERT_TRUE(brd_wrap_visual_to_row(w, doc, 1, &wr));
    ASSERT_EQ(0, wr.line);              /* the pane's only logical line */
    ASSERT_EQ(10u, wr.start_cell);
    ASSERT_EQ(20u, wr.end_cell);

    BrdGlyphPos pos[64];
    UINT32 n = g_vt->record_row_glyphs_at(g_ren, &view, wr.line,
                                          wr.start_cell,
                                          wr.end_cell - wr.start_cell,
                                          0, pos, 64);
    ASSERT_EQ(10u, n);
    /* recorded glyphs are window-relative: the row's window starts at
     * cell 10, so the first glyph sits at 0 */
    ASSERT_LT(fabsf(pos[0].x), 0.65f);
    for (UINT32 i = 1; i < n; i++)
        ASSERT_LT(fabsf(pos[i].x - ((float)i * cw)), 0.65f);

    /* pixel_to_col_slice works inside the row window */
    int c = hit_col_slice(g_ren, &view, wr.line, 1,
                                     wr.start_cell,
                                     wr.end_cell - wr.start_cell,
                                     wr.start_byte, wr.end_byte,
                                     pl + 4.5f * cw);
    ASSERT_EQ(15, c);
    c = hit_col_slice(g_ren, &view, wr.line, 1,
                                 wr.start_cell,
                                 wr.end_cell - wr.start_cell,
                                 wr.start_byte, wr.end_byte,
                                 pl + 40.0f * cw);
    ASSERT_EQ(20, c);                    /* past the row: its end byte */

    brd_wrap_destroy(w);
    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

/* Below the wrap width floor the pane scrolls horizontally: the row keeps
 * its full window (no row-cache rebuild on scroll) and the drawing origin
 * shifts by h_scroll cells. */
UTEST(render, wrap_row_h_scrolled_geometry)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = NULL;
    BrdDoc *doc = wrapped_doc(&pool, 40);
    ASSERT_TRUE(doc != NULL);

    BrdWrap *w = brd_wrap_create();
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_reset(w, 1));
    ASSERT_TRUE(brd_wrap_set_width(w, 1, 16));

    const int32_t k = 5;                 /* h_scroll cells */
    BrdView view = { .doc = doc, .wrap = true, .wrap_state = w,
                     .h_scroll = k, .caret_visible = true,
                     .caret_row = 0, .caret_col = 16 + k };
    float cw = cell_w();
    float pl = origin_x(&view);
    float lh = 0.0f, pt = 0.0f;
    {
        float c = 0.0f, pr = 0.0f;
        g_vt->get_geometry(g_ren, view.doc, &c, &lh, &pl, &pt, &pr);
    }
    g_vt->debug_slice_overflows_reset(g_ren);

    BrdWrapRow wr;
    ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));
    ASSERT_TRUE(brd_wrap_visual_to_row(w, doc, 1, &wr));
    ASSERT_EQ(16u, wr.start_cell);
    ASSERT_EQ(32u, wr.end_cell);

    /* every cell of the row sits h_scroll cells left of the pane origin */
    for (uint32_t j = 0; j <= 8; j++) {
        float x = col_x(g_ren, &view, wr.line,
                                 (int)(wr.start_byte + j));
        ASSERT_LT(fabsf(x - (pl - (float)k * cw + (float)j * cw)), 0.05f);
    }

    /* a click at the row's screen column j lands on that cell */
    for (uint32_t j = 0; j <= 8; j++) {
        float x = pl - (float)k * cw + ((float)j + 0.1f) * cw;
        int c = hit_col_slice(g_ren, &view, wr.line, 1,
                                         wr.start_cell,
                                         wr.end_cell - wr.start_cell,
                                         wr.start_byte, wr.end_byte, x);
        ASSERT_EQ((int)(wr.start_byte + j), c);
    }

    /* the caret at screen column k is exactly at the pane origin */
    BrdFillRect f[32];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    uint32_t icar = UINT32_MAX;
    for (uint32_t i = 0; i < n; i++)
        if (f[i].kind == BRD_FILL_CARET) { icar = i; break; }
    ASSERT_TRUE(icar != UINT32_MAX);
    ASSERT_LT(fabsf(f[icar].x - pl), 0.05f);
    ASSERT_LT(fabsf(f[icar].y - (pt + 1.0f * lh + 1.0f)), 0.5f);

    ASSERT_EQ(0u, g_vt->debug_slice_overflows(g_ren));

    brd_wrap_destroy(w);
    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

/* Every x of a wrapped row is computed from window-relative positions:
 * an absolute line-relative float at a few million pixels loses whole
 * pixels, so re-breaking the line (a tab edit moves the row starts)
 * made glyphs of the same row jitter by one pixel. */
UTEST(render, wrap_row_positions_exact_far_into_line)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = NULL;
    BrdDoc *doc = wrapped_doc(&pool, 1000000);
    ASSERT_TRUE(doc != NULL);

    BrdWrap *w = brd_wrap_create();
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_reset(w, 1));
    ASSERT_TRUE(brd_wrap_set_width(w, 1, 40));

    BrdView view = { .doc = doc, .wrap = true, .wrap_state = w };

    BrdWrapRow wr;
    ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));
    ASSERT_TRUE(brd_wrap_visual_to_row(w, doc, 20000, &wr));
    ASSERT_TRUE(wr.start_cell > 700000u);   /* deep in the line */

    float cw = cell_w();
    float pl = origin_x(&view);

    /* caret/selection geometry: cell k of the row sits at pl + k*cell_w */
    for (uint32_t k = 0; k <= 8; k++) {
        float x = col_x(g_ren, &view, wr.line,
                                 (int)(wr.start_byte + k));
        ASSERT_LT(fabsf(x - (pl + (float)k * cw)), 0.05f);
    }

    /* drawn glyphs of the same row: relative to the window start */
    BrdGlyphPos pos[64];
    UINT32 n = g_vt->record_row_glyphs_at(g_ren, &view, wr.line,
                                          wr.start_cell,
                                          wr.end_cell - wr.start_cell,
                                          0, pos, 64);
    ASSERT_TRUE(n >= 8);
    for (UINT32 i = 0; i < 8; i++)
        ASSERT_LT(fabsf(pos[i].x - (float)i * cw), 0.02f);

    brd_wrap_destroy(w);
    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

/* STREAM selection and the caret in wrap mode: every visible visual row
 * gets its own fill, the caret lands on the row of its cell. */
UTEST(render, wrap_selection_fills_across_rows)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = NULL;
    BrdDoc *doc = wrapped_doc(&pool, 35);
    ASSERT_TRUE(doc != NULL);

    BrdWrap *w = brd_wrap_create();
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_reset(w, 1));
    ASSERT_TRUE(brd_wrap_set_width(w, 1, 10));

    BrdView view = {
        .doc = doc, .wrap = true, .wrap_state = w,
        .caret_row = 0, .caret_col = 25, .caret_affinity = 0,
        .has_selection = true, .sel_mode = BRD_SEL_STREAM,
        .sel_row0 = 0, .sel_col0 = 12, .sel_row1 = 0, .sel_col1 = 25,
    };
    float cw = cell_w();
    float pl = origin_x(&view);
    float lh = 0.0f, pt = 0.0f;
    {
        float c = 0.0f, pr = 0.0f;
        g_vt->get_geometry(g_ren, view.doc, &c, &lh, &pl, &pt, &pr);
    }

    BrdFillRect fills[32];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, fills, 32);
    ASSERT_TRUE(n >= 3);

    int sel_seen = 0, caret_seen = 0;
    for (uint32_t i = 0; i < n; i++) {
        const BrdFillRect *f = &fills[i];
        if (f->kind == BRD_FILL_SEL) {
            sel_seen++;
            if (sel_seen == 1) {
                /* row 1 [10,20): selection starts at byte 12 */
                ASSERT_LT(fabsf(f->y - (pt + 1.0f * lh)), 0.5f);
                ASSERT_LT(fabsf(f->x - (pl + 2.0f * cw)), 0.65f);
                ASSERT_LT(fabsf(f->w - 8.0f * cw), 0.65f);
            } else if (sel_seen == 2) {
                /* row 2 [20,30): selection ends at byte 25 */
                ASSERT_LT(fabsf(f->y - (pt + 2.0f * lh)), 0.5f);
                ASSERT_LT(fabsf(f->x - pl), 0.65f);
                ASSERT_LT(fabsf(f->w - 5.0f * cw), 0.65f);
            }
        } else if (f->kind == BRD_FILL_CARET) {
            caret_seen++;
            /* the non-block caret is a 2px bar one pixel below the row top */
            ASSERT_LT(fabsf(f->y - (pt + 2.0f * lh + 1.0f)), 0.5f);
            ASSERT_LT(fabsf(f->x - (pl + 5.0f * cw)), 0.65f);
        }
    }
    ASSERT_EQ(2, sel_seen);
    ASSERT_EQ(1, caret_seen);

    /* a caret exactly on a break belongs to the upper row's end with END
     * affinity and to the lower row's start with START affinity */
    view.caret_col = 20;
    view.caret_affinity = 1;            /* BRD_WRAP_AFFINITY_END */
    n = g_vt->record_frame_fills(g_ren, &view, fills, 32);
    caret_seen = 0;
    for (uint32_t i = 0; i < n && caret_seen < 2; i++) {
        if (fills[i].kind != BRD_FILL_CARET) continue;
        caret_seen++;
        ASSERT_LT(fabsf(fills[i].y - (pt + 1.0f * lh + 1.0f)), 0.5f);
        ASSERT_LT(fabsf(fills[i].x - (pl + 10.0f * cw)), 0.65f);
    }
    ASSERT_EQ(1, caret_seen);

    view.caret_affinity = 0;            /* BRD_WRAP_AFFINITY_START */
    n = g_vt->record_frame_fills(g_ren, &view, fills, 32);
    caret_seen = 0;
    for (uint32_t i = 0; i < n && caret_seen < 2; i++) {
        if (fills[i].kind != BRD_FILL_CARET) continue;
        caret_seen++;
        ASSERT_LT(fabsf(fills[i].y - (pt + 2.0f * lh + 1.0f)), 0.5f);
        ASSERT_LT(fabsf(fills[i].x - pl), 0.65f);
    }
    ASSERT_EQ(1, caret_seen);

    brd_wrap_destroy(w);
    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

/* A selection in a horizontally scrolled wrapped row keeps its widths and
 * shifts with the row origin by -h_scroll*cell_w. */
UTEST(render, wrap_selection_fills_h_scrolled)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = NULL;
    BrdDoc *doc = wrapped_doc(&pool, 35);
    ASSERT_TRUE(doc != NULL);

    BrdWrap *w = brd_wrap_create();
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_reset(w, 1));
    ASSERT_TRUE(brd_wrap_set_width(w, 1, 10));

    BrdView view = {
        .doc = doc, .wrap = true, .wrap_state = w,
        .caret_row = 0, .caret_col = 25, .caret_affinity = 0,
        .has_selection = true, .sel_mode = BRD_SEL_STREAM,
        .sel_row0 = 0, .sel_col0 = 12, .sel_row1 = 0, .sel_col1 = 25,
    };
    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);

    float sx[4], sw[4], sy[4];
    uint32_t sn = 0;
    BrdFillRect f[32];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    for (uint32_t i = 0; i < n && sn < 4; i++) {
        if (f[i].kind != BRD_FILL_SEL) continue;
        sx[sn] = f[i].x; sw[sn] = f[i].w; sy[sn] = f[i].y; sn++;
    }
    ASSERT_EQ(2u, sn);
    ASSERT_NEAR(sx[0], pl + 2.0f * cw, 0.65f);
    ASSERT_NEAR(sw[0], 8.0f * cw, 0.65f);
    ASSERT_NEAR(sy[0], pt + 1.0f * lh, 0.5f);
    ASSERT_NEAR(sx[1], pl, 0.65f);
    ASSERT_NEAR(sw[1], 5.0f * cw, 0.65f);
    ASSERT_NEAR(sy[1], pt + 2.0f * lh, 0.5f);

    /* one cell of horizontal scroll: both fills move left by one cell */
    view.h_scroll = 1;
    sn = 0;
    n = g_vt->record_frame_fills(g_ren, &view, f, 32);
    for (uint32_t i = 0; i < n && sn < 4; i++) {
        if (f[i].kind != BRD_FILL_SEL) continue;
        sx[sn] = f[i].x; sw[sn] = f[i].w; sy[sn] = f[i].y; sn++;
    }
    ASSERT_EQ(2u, sn);
    ASSERT_NEAR(sx[0], pl + 1.0f * cw, 0.65f);
    ASSERT_NEAR(sw[0], 8.0f * cw, 0.65f);
    ASSERT_NEAR(sx[1], pl - 1.0f * cw, 0.65f);
    ASSERT_NEAR(sw[1], 5.0f * cw, 0.65f);
    ASSERT_NEAR(sy[0], pt + 1.0f * lh, 0.5f);
    ASSERT_NEAR(sy[1], pt + 2.0f * lh, 0.5f);

    brd_wrap_destroy(w);
    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

/* The EOL zone belongs to the logical line's last visual row: the
 * selection fill there is widened by the CRLF cells, continuation rows
 * are not. The arrows themselves are painted through a non-recording
 * path, so this pins the predicate and the zone width, not the glyphs. */
UTEST(render, wrap_eol_zone_only_on_last_row)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file;
    char text[35 + 2 + 4 + 1];
    memset(text, 'a', 35);
    memcpy(text + 35, "\r\ntail", 7);
    BrdDoc *doc = mem_doc(text, pool, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(2, doc->line_count);

    BrdWrap *w = brd_wrap_create();
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_reset(w, doc->line_count));
    ASSERT_TRUE(brd_wrap_set_width(w, doc->line_count, 10));

    BrdView view = {
        .doc = doc, .wrap = true, .wrap_state = w,
        .show_invisibles = true,
        .caret_row = 0, .caret_col = 5, .caret_affinity = 0,
        .has_selection = true, .sel_mode = BRD_SEL_STREAM,
        .sel_row0 = 0, .sel_col0 = 5, .sel_row1 = 1, .sel_col1 = 2,
    };
    float cw, lh, pl, pt, pr;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);

    /* rows [0,10) [10,20) [20,30) [30,35) then the "tail" line */
    static const float want_cells[] = { 5.0f, 10.0f, 10.0f, 7.0f, 2.0f };
    static const float want_x[] = { 5.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    uint32_t sel = 0;
    BrdFillRect f[64];
    uint32_t n = g_vt->record_frame_fills(g_ren, &view, f, 64);
    for (uint32_t i = 0; i < n && sel < 5; i++) {
        if (f[i].kind != BRD_FILL_SEL) continue;
        ASSERT_NEAR(f[i].x, pl + want_x[sel] * cw, 0.65f);
        ASSERT_NEAR(f[i].w, want_cells[sel] * cw, 0.65f);
        ASSERT_NEAR(f[i].y, pt + (float)sel * lh, 0.5f);
        sel++;
    }
    ASSERT_EQ(5u, sel);

    brd_wrap_destroy(w);
    close_mem_doc(file, doc, pool);
}

/* M6 acceptance: the 2.3-MB single line in wrap mode renders from its
 * cached breaks — the cold frame measures the line once, a thumb jump
 * into its middle does not re-walk and stays within the frame budget. */
UTEST_F(render, sample_minified_wrap_frames)
{
    (void)utest_fixture;
    ASSERT_TRUE(ensure_renderer());

    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("sample_minified.js", &len);
    if (!raw) {
        printf("sample_minified.js not found (missing checked-in asset)\n");
        return;
    }

    FloPool *pool = flo_pool_create(64, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdFile *file = brd_file_from_mem(raw, len);
    ASSERT_TRUE(file != NULL);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);

    uint32_t cells = brd_grid_line_cells(doc, 0);
    ASSERT_TRUE(cells > 2000000u);

    BrdWrap *w = brd_wrap_create();
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_reset(w, 1));
    /* the pane's real width in cells: a wrapped row never exceeds it */
    {
        float cw = 0.0f, lh = 0.0f, pl = 0.0f, pt = 0.0f, pr = 0.0f;
        RECT rc;
        GetClientRect(g_wnd, &rc);
        g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);
        uint32_t pane_cells = cw > 0.0f
            ? (uint32_t)(((float)rc.right - pl - pr) / cw) : 100u;
        ASSERT_TRUE(pane_cells > 20u);
        ASSERT_TRUE(brd_wrap_set_width(w, 1, pane_cells));
    }

    BrdView view = { .doc = doc, .wrap = true, .wrap_state = w };
    win_log_set_level(WIN_LOG_DEBUG);
    g_vt->debug_slice_overflows_reset(g_ren);

    double t0 = 0.0, t1 = 0.0;

    /* cold: the visible rows measure the line once */
    t0 = test_now_ms();
    g_vt->draw(g_ren, g_wnd, &view);
    t1 = test_now_ms();
    double cold = t1 - t0;
    printf("sample_minified wrap cold frame: %.2f ms\n", cold);
    TIMING_ASSERT(cold < 1000.0);
    ASSERT_EQ(0u, g_vt->debug_slice_overflows(g_ren));

    /* thumb jumps into the middle of the mega line: cached breaks */
    int64_t total = (int64_t)brd_wrap_total_rows(w);
    ASSERT_TRUE(total > 1000);
    int64_t jumps[] = { total / 4, total / 2, total - 40, 100, 0 };
    double jump_ms[sizeof(jumps) / sizeof(jumps[0])];
    double worst = 0.0;
    for (size_t i = 0; i < sizeof(jumps) / sizeof(jumps[0]); i++) {
        view.v_scroll = (int32_t)jumps[i];
        t0 = test_now_ms();
        g_vt->draw(g_ren, g_wnd, &view);
        t1 = test_now_ms();
        double ms = t1 - t0;
        printf("sample_minified wrap v_scroll %lld: %.2f ms\n",
               (long long)jumps[i], ms);
        jump_ms[i] = ms;
        if (ms > worst) worst = ms;
        ASSERT_EQ(0u, g_vt->debug_slice_overflows(g_ren));
    }
    printf("sample_minified wrap v_scroll jumps: worst %.2f ms, median %.2f ms\n",
           worst, frames_median(jump_ms, sizeof(jump_ms) / sizeof(jump_ms[0])));
    TIMING_ASSERT(frames_median(jump_ms, sizeof(jump_ms) / sizeof(jump_ms[0]))
                  < 100.0);          /* cached breaks: no line re-walk */

    /* caret at a visual row end near the end of the line: the row-end
     * fallback used to resolve the far column with the landmark walk on
     * every repaint (caret blink), which froze the frame */
    BrdWrapRow caret_row;
    ASSERT_TRUE(brd_wrap_visual_to_row(w, doc, total - 5, &caret_row));
    BrdView cview = view;
    cview.v_scroll       = (int32_t)(total > 20 ? total - 20 : 0);
    cview.caret_row      = caret_row.line;
    cview.caret_col      = (int32_t)caret_row.end_byte;
    cview.caret_affinity = BRD_WRAP_AFFINITY_END;
    double worst_caret = 0.0;
    for (int i = 0; i < 6; i++) {
        t0 = test_now_ms();
        g_vt->draw(g_ren, g_wnd, &cview);
        t1 = test_now_ms();
        double ms = t1 - t0;
        printf("sample_minified wrap row-end caret frame %d: %.2f ms\n", i, ms);
        if (ms > worst_caret) worst_caret = ms;
        ASSERT_EQ(0u, g_vt->debug_slice_overflows(g_ren));
    }
    printf("sample_minified wrap row-end caret frames worst: %.2f ms\n", worst_caret);

    /* range edit near the end of the mega line: the layout realigns in
     * place from the real byte lengths (the platform's precise range
     * note) — frames after it stay on cached breaks */
    uint32_t edit_byte = (uint32_t)(brd_doc_line_len(doc, 0) - 900);
    uint32_t edit_old = 500;
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_range(doc, 0, edit_byte,
                                     0, edit_byte + edit_old, &ei));
    uint32_t edit_cell = 0;
    ASSERT_TRUE(brd_wrap_byte_cell(w, doc, 0, edit_byte, &edit_cell));
    brd_wrap_line_edited(w, doc, 0, edit_cell, edit_byte, edit_old, 0);

    int64_t total2 = (int64_t)brd_wrap_total_rows(w);
    BrdView eview = view;
    eview.v_scroll = (int32_t)(total2 > 30 ? total2 - 30 : 0);
    double edit_ms[6];
    for (int i = 0; i < 6; i++) {
        t0 = test_now_ms();
        g_vt->draw(g_ren, g_wnd, &eview);
        t1 = test_now_ms();
        edit_ms[i] = t1 - t0;
        printf("sample_minified wrap range-edit frame %d: %.2f ms\n", i, edit_ms[i]);
        ASSERT_EQ(0u, g_vt->debug_slice_overflows(g_ren));
    }
    printf("sample_minified wrap range-edit frames median: %.2f ms\n",
           frames_median(edit_ms, sizeof(edit_ms) / sizeof(edit_ms[0])));
    TIMING_ASSERT(frames_median(edit_ms, sizeof(edit_ms) / sizeof(edit_ms[0]))
                  < 100.0);

    brd_wrap_destroy(w);
    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* Regression (29.10): Home lands the caret at a continuation row's
 * start; the float round-trip through the slice origin pushed x a hair
 * left of the text origin (pl - 1.5e-5) and the caret was not painted at
 * all. Every visual-row start must produce a CARET fill at x == pl. */
UTEST(render, wrap_caret_painted_at_row_starts)
{
    ASSERT_TRUE(ensure_renderer());
    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("1.hx", &len);
    if (!raw) {
        printf("1.hx not found (missing checked-in asset)\n");
        return;
    }
    FloPool *pool = flo_pool_create(8, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(raw, len);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);

    float cw = 0.0f, lh = 0.0f, pl = 0.0f, pt = 0.0f, pr = 0.0f;
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);

    int painted = 0, missing = 0, off_x = 0;
    for (uint32_t width = 10; width <= 60; width++) {
        BrdWrap *w = brd_wrap_create();
        ASSERT_TRUE(w != NULL);
        ASSERT_TRUE(brd_wrap_reset(w, doc->line_count));
        ASSERT_TRUE(brd_wrap_set_width(w, doc->line_count, width));
        for (int line = 0; line < doc->line_count; line++) {
            ASSERT_TRUE(brd_wrap_ensure_line(w, doc, line));
            uint32_t rows = brd_wrap_line_rows(w, line);
            uint64_t base = brd_wrap_line_first_row(w, line);
            for (uint32_t r = 0; r < rows; r++) {
                BrdWrapRow wr;
                ASSERT_TRUE(brd_wrap_visual_to_row(w, doc,
                                                   (int64_t)(base + r), &wr));
                BrdView view = {
                    .doc = doc, .wrap = true, .wrap_state = w,
                    .caret_row = wr.line,
                    .caret_col = (int32_t)wr.start_byte,
                    .caret_affinity = 0, .v_scroll = 0,
                };
                BrdFillRect fills[64];
                uint32_t n = g_vt->record_frame_fills(g_ren, &view, fills, 64);
                bool caret = false;
                for (uint32_t i = 0; i < n; i++) {
                    if (fills[i].kind != BRD_FILL_CARET) continue;
                    caret = true;
                    if (r > 0 && fabsf(fills[i].x - pl) > 0.65f)
                        off_x++;
                }
                if (caret) painted++;
                else       missing++;
            }
        }
        brd_wrap_destroy(w);
    }
    ASSERT_TRUE(painted > 100);
    ASSERT_EQ(0, missing);
    ASSERT_EQ(0, off_x);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* CPU side of a wrapped repaint: 20 visible visual rows of the 1-MB
 * single-line sample_mega.json. A caret move repaints the whole client, so the
 * per-row glyph pipeline runs on every arrow press; a full-screen of
 * text used to recreate layouts and rewrite every advance per frame.
 * The rows are ASCII (all_simple), i.e. the fast path, and the row
 * caches/layouts/metrics must be reused across frames. */
UTEST(render, mega_wrap_glyph_pipeline_cost)
{
    ASSERT_TRUE(ensure_renderer());
    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("sample_mega.json", &len);
    if (!raw) {
        printf("sample_mega.json not found (missing checked-in asset)\n");
        return;
    }
    FloPool *pool = flo_pool_create(64, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(raw, len);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);

    float cw = 0.0f, lh = 0.0f, pl = 0.0f, pt = 0.0f, pr = 0.0f;
    RECT rc;
    GetClientRect(g_wnd, &rc);
    g_vt->get_geometry(g_ren, doc, &cw, &lh, &pl, &pt, &pr);
    uint32_t pane_cells = (uint32_t)(((float)rc.right - pl - pr) / cw);
    ASSERT_TRUE(pane_cells > 20);

    BrdWrap *w = brd_wrap_create();
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_reset(w, doc->line_count));
    ASSERT_TRUE(brd_wrap_set_width(w, doc->line_count, pane_cells));

    BrdView view = { .doc = doc, .wrap = true, .wrap_state = w,
                     .caret_row = 0, .caret_col = 500000 };
    g_vt->draw(g_ren, g_wnd, &view);             /* warm-up */

    BrdGlyphPos *pos = (BrdGlyphPos *)malloc(4096 * sizeof *pos);
    ASSERT_TRUE(pos != NULL);
    double sum = 0.0;
    const int N = 20;
    for (int it = 0; it < N; it++) {
        view.caret_col = 500001 + it;            /* an arrow press */
        double t0 = test_now_ms();
        for (int r = 0; r < 20; r++) {
            BrdWrapRow wr;
            if (!brd_wrap_visual_to_row(w, doc, r, &wr)) break;
            g_vt->record_row_glyphs_at(g_ren, &view, wr.line,
                                       wr.start_cell,
                                       wr.end_cell - wr.start_cell, 0,
                                       pos, 4096);
        }
        sum += test_now_ms() - t0;
    }
    double per_pass = sum / N;
    printf("mega wrap glyph pipeline: %.2f ms / 20 rows\n", per_pass);
    TIMING_ASSERT(per_pass < 20.0);              /* Debug; was 6-12 slow */

    free(pos);
    brd_wrap_destroy(w);
    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* Real device loss cannot be provoked in a test; the classifier and the
 * SDK constant pinned by static_assert in the wrapper are the seam. */
UTEST(render, d2d_device_loss_classifier)
{
    ASSERT_TRUE(brd_d2d_hresult_is_recreate((HRESULT)0x8899000CL));
    ASSERT_FALSE(brd_d2d_hresult_is_recreate((HRESULT)0x88990001L));
    ASSERT_FALSE(brd_d2d_hresult_is_recreate(S_OK));
    ASSERT_FALSE(brd_d2d_hresult_is_recreate(E_POINTER));
}

/* Backend plumbing: the D2D request always yields the HWND target; Auto
 * yields a target on every system and the D3D one when its Win10
 * interfaces are present (color-capable and able to present a frame). */
UTEST(render, backend_targets_and_color_capability)
{
    ASSERT_TRUE(ensure_renderer());

    BrdD2DFactory *d2d = NULL;
    BrdDWFactory *dw = NULL;
    ASSERT_TRUE(SUCCEEDED(brd_d2d_factory_create(&d2d)));
    ASSERT_TRUE(SUCCEEDED(brd_dw_factory_create(&dw)));
    BrdRenderParams *rp = brd_dw_build_render_params(dw);

    BrdRenderTarget *t = NULL;
    /* The editor creates its renderer on a child window, not on a
     * top-level one: the flip swap chain must work there too. */
    HWND child = CreateWindowExW(0, L"Bred4RenderTest", NULL,
                                 WS_CHILD | WS_VISIBLE, 0, 0, 200, 100,
                                 g_wnd, NULL, GetModuleHandleW(NULL), NULL);
    ASSERT_TRUE(child != NULL);

    brd_render_set_backend(BRD_RENDER_BACKEND_D2D);
    HRESULT hr = brd_d2d_create_target(d2d, dw, child, 200, 100, rp, &t);
    ASSERT_TRUE(SUCCEEDED(hr));
    ASSERT_TRUE(t != NULL);
    ASSERT_FALSE(brd_d2d_target_color(t));
    ASSERT_TRUE(SUCCEEDED(brd_d2d_target_resize(t, 240, 120)));
    brd_d2d_target_begin_draw(t);
    ASSERT_TRUE(SUCCEEDED(brd_d2d_target_end_draw(t)));
    brd_d2d_target_release(t);
    t = NULL;

    brd_render_set_backend(BRD_RENDER_BACKEND_AUTO);
    hr = brd_d2d_create_target(d2d, dw, child, 200, 100, rp, &t);
    ASSERT_TRUE(SUCCEEDED(hr));
    ASSERT_TRUE(t != NULL);
    int color = brd_d2d_target_color(t);
    /* The suite runs on machines without the Win10 interfaces too; the
     * env check pins the D3D path on a stand known to support it. */
    const char *expect = getenv("BRED4_EXPECT_D3D");
    if (expect && expect[0] && expect[0] != '0')
        ASSERT_TRUE(color);
    if (color) {
        ASSERT_TRUE(SUCCEEDED(brd_d2d_target_resize(t, 240, 120)));
        brd_d2d_target_begin_draw(t);
        BrdColor bg = { 0.0f, 0.0f, 0.0f, 1.0f };
        brd_d2d_target_clear(t, bg);
        ASSERT_TRUE(SUCCEEDED(brd_d2d_target_end_draw(t)));
    }
    brd_d2d_target_release(t);

    brd_render_set_backend(BRD_RENDER_BACKEND_D2D);   /* suite default */
    DestroyWindow(child);
    brd_dw_render_params_release(rp);
    brd_dw_factory_release(dw);
    brd_d2d_factory_release(d2d);
}

UTEST(render, d3d_resize_failure_recreates_and_clamps)
{
    ASSERT_TRUE(ensure_renderer());

    BrdD2DFactory *d2d = NULL;
    BrdDWFactory *dw = NULL;
    ASSERT_TRUE(SUCCEEDED(brd_d2d_factory_create(&d2d)));
    ASSERT_TRUE(SUCCEEDED(brd_dw_factory_create(&dw)));
    BrdRenderParams *rp = brd_dw_build_render_params(dw);

    HWND child = CreateWindowExW(0, L"Bred4RenderTest", NULL,
                                 WS_CHILD | WS_VISIBLE, 0, 0, 200, 100,
                                 g_wnd, NULL, GetModuleHandleW(NULL), NULL);
    ASSERT_TRUE(child != NULL);

    brd_render_set_backend(BRD_RENDER_BACKEND_D3D);
    BrdRenderTarget *t = NULL;
    HRESULT hr = brd_d2d_create_target(d2d, dw, child, 200, 100, rp, &t);
    if (FAILED(hr) || !t) {
        /* no D3D target on this machine: the case is covered only there */
        brd_render_set_backend(BRD_RENDER_BACKEND_D2D);
        DestroyWindow(child);
        brd_dw_render_params_release(rp);
        brd_dw_factory_release(dw);
        brd_d2d_factory_release(d2d);
        return;
    }

    UINT32 cw = 0, ch = 0;
    brd_d2d_target_size(t, &cw, &ch);
    ASSERT_TRUE(cw == 200 && ch == 100);
    ASSERT_TRUE(brd_d2d_debug_target_alive(t));

    brd_d2d_test_fail_next_resize(E_OUTOFMEMORY);
    hr = brd_d2d_target_resize(t, 240, 120);
    ASSERT_TRUE(FAILED(hr));
    ASSERT_FALSE(brd_d2d_debug_target_alive(t));

    ASSERT_TRUE(SUCCEEDED(brd_d2d_target_resize(t, 240, 120)));
    ASSERT_TRUE(brd_d2d_debug_target_alive(t));
    brd_d2d_target_size(t, &cw, &ch);
    ASSERT_TRUE(cw == 240 && ch == 120);

    /* an oversized request is clamped to the feature limit */
    ASSERT_TRUE(SUCCEEDED(brd_d2d_target_resize(t, 50000, 100)));
    brd_d2d_target_size(t, &cw, &ch);
    ASSERT_TRUE(cw >= 2048 && cw <= 16384);
    ASSERT_TRUE(ch == 100);
    ASSERT_TRUE(brd_d2d_debug_target_alive(t));

    brd_d2d_target_release(t);
    brd_render_set_backend(BRD_RENDER_BACKEND_D2D);
    DestroyWindow(child);
    brd_dw_render_params_release(rp);
    brd_dw_factory_release(dw);
    brd_d2d_factory_release(d2d);
}

UTEST(render, PngDimsClamp)
{
    uint32_t w = 0, h = 0;
    ASSERT_FALSE(win_edit_png_dims_debug(0, 10, 20.0f, &w, &h));
    ASSERT_FALSE(win_edit_png_dims_debug(100, 0, 20.0f, &w, &h));
    ASSERT_FALSE(win_edit_png_dims_debug(100, 10, 0.0f, &w, &h));
    ASSERT_FALSE(win_edit_png_dims_debug(16385, 10, 20.0f, &w, &h));
    ASSERT_FALSE(win_edit_png_dims_debug(100, 1000, 20.0f, &w, &h));
    ASSERT_FALSE(win_edit_png_dims_debug(100, 10, 20.0f, NULL, &h));
    ASSERT_TRUE(win_edit_png_dims_debug(100, 10, 20.0f, &w, &h));
    ASSERT_EQ(100u, w);
    ASSERT_EQ(203u, h);
}

UTEST(render, NullOutParams)
{
    ASSERT_TRUE(brd_d2d_factory_create(NULL) == E_POINTER);
    ASSERT_TRUE(brd_dw_factory_create(NULL) == E_POINTER);
    ASSERT_TRUE(brd_d2d_cmdlist_target_create(NULL, NULL) == E_POINTER);
    ASSERT_TRUE(brd_d2d_target_create_brush(NULL, (BrdColor){ 0 }, NULL)
                == E_POINTER);
    ASSERT_TRUE(brd_png_canvas_create(NULL, 1, 1, NULL) == E_POINTER);
    ASSERT_TRUE(brd_dw_create_text_format(NULL, L"x", 12.0f, NULL)
                == E_POINTER);
    ASSERT_TRUE(brd_dw_create_text_layout(NULL, L"x", 1, NULL, 10.0f, 10.0f,
                                          NULL) == E_POINTER);
    brd_dw_measure_cell(NULL, NULL, NULL, NULL, NULL);
    brd_dw_measure_ascent(NULL, NULL, NULL);
    ASSERT_TRUE(brd_d2d_target_resize(NULL, 0, 0) == E_POINTER);
}

UTEST(render, HwndTargetResizeZero)
{
    if (!g_wnd && !ensure_renderer()) ASSERT_TRUE(0);
    BrdD2DFactory *f = NULL;
    ASSERT_TRUE(SUCCEEDED(brd_d2d_factory_create(&f)));
    BrdRenderTarget *rt = NULL;
    ASSERT_TRUE(SUCCEEDED(brd_d2d_create_hwnd_target(f, g_wnd, 64, 32, NULL,
                                                     &rt)));
    ASSERT_TRUE(rt != NULL);
    ASSERT_TRUE(SUCCEEDED(brd_d2d_target_resize(rt, 0, 0)));
    ASSERT_TRUE(SUCCEEDED(brd_d2d_target_resize(rt, 80, 40)));
    brd_d2d_target_release(rt);
    brd_d2d_factory_release(f);
}

/* ── find overlay ──────────────────────────────────────────────────── */

static BrdFindMatch find_match(int32_t row, uint32_t col, uint32_t len)
{
    BrdFindMatch m;
    m.row = row;
    m.col = col;
    m.len = len;
    m.end_row = row;
    m.end_col = col + len;
    return m;
}

static uint32_t count_fill_kind(const BrdFillRect *f, uint32_t n, uint8_t kind)
{
    uint32_t c = 0;
    for (uint32_t i = 0; i < n; i++)
        if (f[i].kind == kind) c++;
    return c;
}

static EditRenderer *fresh_renderer(BrdDoc *doc, uint32_t rows)
{
    EditRenderer *ren = g_vt->create(g_wnd, 96);
    if (!ren) return NULL;
    float cw = 0.0f, lh = 0.0f, pl = 0.0f, pt = 0.0f, pr = 0.0f;
    g_vt->get_geometry(ren, doc, &cw, &lh, &pl, &pt, &pr);
    (void)cw;
    (void)pl;
    (void)pr;
    g_vt->resize(ren, 1200, (UINT)(pt + (float)rows * lh + 4.0f));
    return ren;
}

static void free_doc_bundle(BrdDoc *doc, FloPool *pool)
{
    BrdFile *file = doc->file;
    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

UTEST(render, find_matches_paint)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc("aaaa", 5, &pool);
    ASSERT_TRUE(doc != NULL);
    EditRenderer *ren = fresh_renderer(doc, 5);
    ASSERT_TRUE(ren != NULL);

    BrdFindMatch *m = (BrdFindMatch *)calloc(3, sizeof *m);
    ASSERT_TRUE(m != NULL);
    m[0] = find_match(0, 0, 2);
    m[1] = find_match(1, 0, 2);
    m[2] = find_match(4, 2, 2);
    g_vt->set_find_matches(ren, m, 3, &m[1]);

    BrdView view = { .doc = doc };
    BrdFillRect *fills = (BrdFillRect *)calloc(4096, sizeof *fills);
    ASSERT_TRUE(fills != NULL);
    uint32_t n = g_vt->record_frame_fills(ren, &view, fills, 4096);
    ASSERT_EQ(2u, count_fill_kind(fills, n, BRD_FILL_FIND_MATCH));
    ASSERT_EQ(1u, count_fill_kind(fills, n, BRD_FILL_FIND_CURRENT));
    ASSERT_EQ(1u, count_fill_kind(fills, n, BRD_FILL_FIND_CURRENT_EDGE));
    ASSERT_EQ(0u, count_fill_kind(fills, n, BRD_FILL_FIND_OTHER_EDGE));
    for (uint32_t i = 0; i < n; i++)
        if (fills[i].kind == BRD_FILL_FIND_CURRENT)
            ASSERT_EQ(1, fills[i].row);

    g_vt->set_find_matches(ren, NULL, 0, NULL);
    n = g_vt->record_frame_fills(ren, &view, fills, 4096);
    ASSERT_EQ(0u, count_fill_kind(fills, n, BRD_FILL_FIND_MATCH));
    ASSERT_EQ(0u, count_fill_kind(fills, n, BRD_FILL_FIND_CURRENT));

    /* the current match may be outside the collected list (rank > cap) */
    BrdFindMatch *two = (BrdFindMatch *)calloc(2, sizeof *two);
    ASSERT_TRUE(two != NULL);
    two[0] = find_match(0, 0, 1);
    two[1] = find_match(1, 0, 1);
    const BrdFindMatch cur = find_match(3, 0, 1);
    g_vt->set_find_matches(ren, two, 2, &cur);
    n = g_vt->record_frame_fills(ren, &view, fills, 4096);
    ASSERT_EQ(2u, count_fill_kind(fills, n, BRD_FILL_FIND_MATCH));
    ASSERT_EQ(1u, count_fill_kind(fills, n, BRD_FILL_FIND_CURRENT));

    free(fills);
    g_vt->destroy(ren);
    free_doc_bundle(doc, pool);
}

UTEST(render, find_matches_self_clear)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc("aaaa", 5, &pool);
    ASSERT_TRUE(doc != NULL);
    EditRenderer *ren = fresh_renderer(doc, 5);
    ASSERT_TRUE(ren != NULL);

    BrdFindMatch *m = (BrdFindMatch *)calloc(2, sizeof *m);
    ASSERT_TRUE(m != NULL);
    m[0] = find_match(0, 0, 2);
    m[1] = find_match(1, 0, 2);
    g_vt->set_find_matches(ren, m, 2, &m[0]);
    /* the same pointer handed back with count 0: the renderer owns it */
    g_vt->set_find_matches(ren, m, 0, NULL);

    BrdView view = { .doc = doc };
    BrdFillRect *fills = (BrdFillRect *)calloc(64, sizeof *fills);
    ASSERT_TRUE(fills != NULL);
    uint32_t n = g_vt->record_frame_fills(ren, &view, fills, 64);
    ASSERT_EQ(0u, count_fill_kind(fills, n, BRD_FILL_FIND_MATCH));
    ASSERT_EQ(0u, count_fill_kind(fills, n, BRD_FILL_FIND_CURRENT));
    free(fills);
    g_vt->destroy(ren);
    free_doc_bundle(doc, pool);
}

UTEST(render, find_matches_multiline)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc("aa", 3, &pool);
    ASSERT_TRUE(doc != NULL);
    EditRenderer *ren = fresh_renderer(doc, 3);
    ASSERT_TRUE(ren != NULL);

    BrdFindMatch *m = (BrdFindMatch *)calloc(1, sizeof *m);
    ASSERT_TRUE(m != NULL);
    m[0].row = 0;
    m[0].col = 1;
    m[0].len = 1;
    m[0].end_row = 1;
    m[0].end_col = 1;
    g_vt->set_find_matches(ren, m, 1, NULL);

    BrdView view = { .doc = doc };
    BrdFillRect *fills = (BrdFillRect *)calloc(64, sizeof *fills);
    ASSERT_TRUE(fills != NULL);
    uint32_t n = g_vt->record_frame_fills(ren, &view, fills, 64);
    ASSERT_EQ(2u, count_fill_kind(fills, n, BRD_FILL_FIND_MATCH));
    bool row0 = false, row1 = false;
    for (uint32_t i = 0; i < n; i++) {
        if (fills[i].kind != BRD_FILL_FIND_MATCH) continue;
        if (fills[i].row == 0) row0 = true;
        if (fills[i].row == 1) row1 = true;
    }
    ASSERT_TRUE(row0 && row1);

    free(fills);
    g_vt->destroy(ren);
    free_doc_bundle(doc, pool);
}

UTEST(render, find_matches_wrap)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = NULL;
    BrdDoc *doc = wrapped_doc(&pool, 35);
    ASSERT_TRUE(doc != NULL);
    BrdWrap *w = brd_wrap_create();
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_reset(w, 1));
    ASSERT_TRUE(brd_wrap_set_width(w, 1, 10));
    EditRenderer *ren = fresh_renderer(doc, 4);
    ASSERT_TRUE(ren != NULL);

    BrdFindMatch *m = (BrdFindMatch *)calloc(1, sizeof *m);
    ASSERT_TRUE(m != NULL);
    m[0] = find_match(0, 8, 6);          /* cells 8..14: crosses row 0/1 */
    g_vt->set_find_matches(ren, m, 1, NULL);

    BrdView view = { .doc = doc, .wrap = true, .wrap_state = w };
    BrdFillRect *fills = (BrdFillRect *)calloc(64, sizeof *fills);
    ASSERT_TRUE(fills != NULL);
    uint32_t n = g_vt->record_frame_fills(ren, &view, fills, 64);
    ASSERT_EQ(2u, count_fill_kind(fills, n, BRD_FILL_FIND_MATCH));
    float y0 = -1.0f, y1 = -1.0f;
    for (uint32_t i = 0; i < n; i++) {
        if (fills[i].kind != BRD_FILL_FIND_MATCH) continue;
        if (y0 < 0.0f) y0 = fills[i].y;
        else y1 = fills[i].y;
    }
    ASSERT_TRUE(y0 >= 0.0f && y1 > y0);

    free(fills);
    brd_wrap_destroy(w);
    g_vt->destroy(ren);
    free_doc_bundle(doc, pool);
}

UTEST(render, find_matches_cap)
{
    ASSERT_TRUE(ensure_renderer());
    char line[31];
    memset(line, 'a', 30);
    line[30] = 0;
    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc(line, 100, &pool);
    ASSERT_TRUE(doc != NULL);
    EditRenderer *ren = fresh_renderer(doc, 100);
    ASSERT_TRUE(ren != NULL);

    BrdFindMatch *m = (BrdFindMatch *)calloc(3000, sizeof *m);
    ASSERT_TRUE(m != NULL);
    int32_t k = 0;
    for (int32_t r = 0; r < 100; r++)
        for (uint32_t c = 0; c < 30; c++)
            m[k++] = find_match(r, c, 1);
    g_vt->set_find_matches(ren, m, k, NULL);

    BrdView view = { .doc = doc };
    BrdFillRect *fills = (BrdFillRect *)calloc(8192, sizeof *fills);
    ASSERT_TRUE(fills != NULL);
    uint32_t n = g_vt->record_frame_fills(ren, &view, fills, 8192);
    uint32_t drawn = count_fill_kind(fills, n, BRD_FILL_FIND_MATCH);
    ASSERT_TRUE(drawn > 0);
    ASSERT_TRUE(drawn <= 2048u);

    free(fills);
    g_vt->destroy(ren);
    free_doc_bundle(doc, pool);
}

UTEST(render, find_matches_short_buffer)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc("aaaa", 5, &pool);
    ASSERT_TRUE(doc != NULL);
    EditRenderer *ren = fresh_renderer(doc, 5);
    ASSERT_TRUE(ren != NULL);

    BrdFindMatch *m = (BrdFindMatch *)calloc(3, sizeof *m);
    ASSERT_TRUE(m != NULL);
    m[0] = find_match(0, 0, 2);
    m[1] = find_match(1, 0, 2);
    m[2] = find_match(4, 0, 2);
    g_vt->set_find_matches(ren, m, 3, NULL);

    BrdView view = { .doc = doc };
    view.has_selection = true;
    view.sel_mode = BRD_SEL_STREAM;
    view.sel_row0 = 0;
    view.sel_col0 = 0;
    view.sel_row1 = 0;
    view.sel_col1 = 2;
    view.caret_row = 0;
    view.caret_col = 0;
    view.caret_visible = true;
    view.show_crosshair = true;

    BrdFillRect fills[8];
    uint32_t n = g_vt->record_frame_fills(ren, &view, fills, 4);
    ASSERT_EQ(4u, n);
    ASSERT_EQ(BRD_FILL_CARET, fills[0].kind);
    ASSERT_EQ(0u, count_fill_kind(fills, n, BRD_FILL_FIND_MATCH));

    n = g_vt->record_frame_fills(ren, &view, fills, 8);
    ASSERT_TRUE(count_fill_kind(fills, n, BRD_FILL_FIND_MATCH) > 0);

    g_vt->destroy(ren);
    free_doc_bundle(doc, pool);
}

UTEST(render, find_matches_hc)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc("aaaa", 5, &pool);
    ASSERT_TRUE(doc != NULL);
    EditRenderer *ren = fresh_renderer(doc, 5);
    ASSERT_TRUE(ren != NULL);
    BrdTheme sys;
    win_theme_init(&sys, WIN_THEME_SYSTEM);
    g_vt->set_theme(ren, &sys);

    BrdFindMatch *m = (BrdFindMatch *)calloc(3, sizeof *m);
    ASSERT_TRUE(m != NULL);
    m[0] = find_match(0, 0, 2);
    m[1] = find_match(1, 0, 2);
    m[2] = find_match(4, 0, 2);
    g_vt->set_find_matches(ren, m, 3, &m[1]);

    BrdView view = { .doc = doc };
    BrdFillRect *fills = (BrdFillRect *)calloc(64, sizeof *fills);
    ASSERT_TRUE(fills != NULL);
    uint32_t n = g_vt->record_frame_fills(ren, &view, fills, 64);
    ASSERT_EQ(0u, count_fill_kind(fills, n, BRD_FILL_FIND_MATCH));
    ASSERT_EQ(2u, count_fill_kind(fills, n, BRD_FILL_FIND_OTHER_EDGE));
    ASSERT_EQ(1u, count_fill_kind(fills, n, BRD_FILL_FIND_CURRENT));
    ASSERT_EQ(1u, count_fill_kind(fills, n, BRD_FILL_FIND_CURRENT_EDGE));

    free(fills);
    g_vt->destroy(ren);
    free_doc_bundle(doc, pool);
}

UTEST(render, find_matches_png)
{
    ASSERT_TRUE(ensure_renderer());
    FloPool *pool = NULL;
    BrdDoc *doc = uniform_doc("aaaa", 3, &pool);
    ASSERT_TRUE(doc != NULL);
    BrdFindMatch *m = (BrdFindMatch *)calloc(1, sizeof *m);
    ASSERT_TRUE(m != NULL);
    m[0] = find_match(0, 0, 2);
    g_vt->set_find_matches(g_ren, m, 1, NULL);

    BrdView view = { .doc = doc };
    WCHAR tmp[MAX_PATH];
    DWORD dirlen = GetTempPathW(MAX_PATH, tmp);
    ASSERT_TRUE(dirlen > 0 && dirlen < MAX_PATH);
    WCHAR path[MAX_PATH];
    int k = swprintf(path, MAX_PATH, L"%lsbred4-find-png-%lu.png", tmp,
                     (unsigned long)GetCurrentProcessId());
    ASSERT_TRUE(k > 0 && k < MAX_PATH);
    ASSERT_TRUE(g_vt->render_png(g_ren, &view, 0, doc->line_count, path));
    ASSERT_TRUE(GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES);
    DeleteFileW(path);

    g_vt->set_find_matches(g_ren, NULL, 0, NULL);
    free_doc_bundle(doc, pool);
}

static double srgb_lin(double c)
{
    return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

static double theme_lum(BrdThemeColor c)
{
    return 0.2126 * srgb_lin(c.r) + 0.7152 * srgb_lin(c.g)
         + 0.0722 * srgb_lin(c.b);
}

static double theme_contrast(BrdThemeColor a, BrdThemeColor b)
{
    double la = theme_lum(a);
    double lb = theme_lum(b);
    if (la < lb) { double t = la; la = lb; lb = t; }
    return (la + 0.05) / (lb + 0.05);
}

UTEST(render, theme_find_contrast)
{
    for (int kind = WIN_THEME_LIGHT; kind <= WIN_THEME_DARK; kind++) {
        BrdTheme t;
        win_theme_init(&t, kind);
        ASSERT_TRUE(theme_contrast(t.text, t.find) >= 4.5);
        ASSERT_TRUE(theme_contrast(t.text, t.find_current) >= 4.5);
        ASSERT_TRUE(theme_contrast(t.syntax[0], t.find) >= 3.0);
        ASSERT_TRUE(theme_contrast(t.find_edge, t.find_current) >= 3.0);
        double min_syn = 1000.0;
        for (int i = 0; i < BRD_LEX_SYNTAX_COUNT; i++) {
            double c = theme_contrast(t.syntax[i], t.find);
            if (c < min_syn) min_syn = c;
        }
        UTEST_PRINTF("theme %d: syntax-on-find min %.2f, dim-on-current %.2f, "
                     "find/selection %.2f, find/bracket %.2f\n",
                     kind, min_syn,
                     theme_contrast(t.dim, t.find_current),
                     theme_contrast(t.find, t.sel),
                     theme_contrast(t.find, t.bracket));
    }
}

UTEST(render, theme_system_find_roles)
{
    BrdTheme t;
    win_theme_init(&t, WIN_THEME_SYSTEM);
    ASSERT_TRUE(t.find.a == 0.0f);
    ASSERT_TRUE(t.find_current.a > 0.0f);
    ASSERT_TRUE(t.find_edge.a > 0.0f);
    ASSERT_TRUE(t.find_other_edge.a > 0.0f);
    ASSERT_TRUE(t.find_edge_inset > 0.0f);
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
    win_log_init();
    int rc = utest_main(argc, argv);
    if (g_ren) {
        g_vt->destroy(g_ren);
        g_ren = NULL;
    }
    if (g_wnd)
        DestroyWindow(g_wnd);
    return asset_exit_code(rc);
}