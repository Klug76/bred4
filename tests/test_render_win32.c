/*
 * tests/test_render_win32.c — coerced-width integration test through the
 * real renderer seam (real DWrite fonts, real coercion). Verifies the
 * M2 acceptance: CJK/emoji occupy exactly 2 cells, escapes exactly 1,
 * on constructed lines and on the foo.txt/frames.txt assets.
 */

#include <windows.h>
#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "render/win_edit_renderer.h"
#include "platform/win32/win_log.h"
#include "test_vmem.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

static HWND g_wnd;
static const EditRendererVtbl *g_vt;
static EditRenderer *g_ren;

static bool ensure_renderer(void)
{
    if (g_ren) return true;
    win_log_init();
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

static float step_width(BrdView *view, int row, uint32_t col, uint32_t next)
{
    float a = g_vt->col_to_x(g_ren, view, row, (int)col);
    float b = g_vt->col_to_x(g_ren, view, row, (int)next);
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

static uint8_t *read_file(const char *name, size_t *out_len)
{
    static const char *tries[] = {
        "assets/", "../assets/", "../../assets/", "../../../assets/"
    };
    for (size_t i = 0; i < sizeof(tries) / sizeof(tries[0]); i++) {
        char full[512];
        snprintf(full, sizeof(full), "%s%s", tries[i], name);
        FILE *f = fopen(full, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz <= 0) { fclose(f); return NULL; }
        uint8_t *buf = (uint8_t *)malloc((size_t)sz + 2);
        if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
            free(buf); fclose(f); return NULL;
        }
        fclose(f);
        buf[sz] = buf[sz + 1] = 0;
        *out_len = (size_t)sz;
        return buf;
    }
    return NULL;
}

UTEST(render, coerced_widths)
{
    ASSERT_TRUE(ensure_renderer());

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = brd_doc_new(pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(1, doc->line_count);

    BrdView view = { doc, 0, 0, 0, 0, false };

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

UTEST(render, foo_asset_clusters)
{
    ASSERT_TRUE(ensure_renderer());
    win_log_set_level(WIN_LOG_TRACE);

    size_t len = 0;
    uint8_t *raw = read_file("foo.txt", &len);
    if (!raw) {
        printf("foo.txt not found, skipping\n");
        return;
    }

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(raw, len);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    BrdView view = { doc, 0, 0, 0, 0, false };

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

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

UTEST(render, frames_asset_box_chars_single_cell)
{
    ASSERT_TRUE(ensure_renderer());

    size_t len = 0;
    uint8_t *raw = read_file("frames.txt", &len);
    if (!raw) {
        printf("frames.txt not found, skipping\n");
        return;
    }

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(raw, len);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    BrdView view = { doc, 0, 0, 0, 0, false };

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

UTEST(render, lang_jp_line_click_mapping)
{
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

    BrdView view = { doc, 0, 0, 0, 0, false };
    float cw = cell_w();
    float origin = origin_x(&view);
    uint32_t line_len = (uint32_t)sizeof(line) - 1;

    /* click-simulate across the whole line: col must be monotonic and
     * the caret x must never overshoot the click by more than one wide
     * cluster (leading-edge rule) */
    uint32_t prev_col = 0;
    float prev_x = 0.0f;
    for (float x = origin; x < origin + 90.0f * cw; x += 3.0f) {
        uint32_t col = (uint32_t)g_vt->pixel_to_col(g_ren, &view, 0, x);
        ASSERT_TRUE(col <= line_len);
        ASSERT_TRUE(col >= prev_col);
        float caret_x = g_vt->col_to_x(g_ren, &view, 0, (int)col) - origin;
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
        float x = g_vt->col_to_x(g_ren, &view, 0, (int)col);
        uint32_t back = (uint32_t)g_vt->pixel_to_col(g_ren, &view, 0, x);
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
    float d_x = g_vt->col_to_x(g_ren, &view, 0, 2) - origin;
    ASSERT_LT(fabsf(d_x - 8.0f * cw), 0.3f);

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

UTEST_STATE();
int main(int argc, const char *const argv[])
{
    int rc = utest_main(argc, argv);
    if (g_ren) {
        g_vt->destroy(g_ren);
        g_ren = NULL;
    }
    if (g_wnd)
        DestroyWindow(g_wnd);
    return rc;
}