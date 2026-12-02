/*
 * tests/test_print_win32.c — print machine integration (slice 2).
 *
 * Real D2D/D3D11/DWrite without windows or dialogs: pages are recorded
 * as command lists through the shared glyph engine (win_edit_glyphs +
 * brd_dw_draw_grid_text), jobs run against the in-memory package
 * target. Checks pin the row build identity with the screen-side
 * builder, the page/footer/pixel smoke, mono vs color ink and the
 * begin/add/close/cancel job contract. Skips (exit 77) when no print
 * device stack is available.
 */

#include <windows.h>
#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/brd_print.h"
#include "core/brd_wrap.h"
#include "core/lex/brd_lex.h"
#include "platform/win32/d2d_com/win_d2d_print.h"
#include "platform/win32/win_print_spans.h"
#include "platform/win32/render/win_edit_glyphs.h"
#include "platform/win32/win_log.h"
#include "test_vmem.h"
#include <dxgi.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static BrdPrintMachine *g_m;
static float g_cw, g_lh, g_asc;
static bool g_print_skip;

static bool ensure_machine(void)
{
    if (g_m) return true;
    g_m = brd_print_machine_create();
    if (!g_m) {
        printf("print machine unavailable (no D2D/D3D11), skipping\n");
        g_print_skip = true;
        return false;
    }
    if (!brd_print_machine_set_font(g_m, 15.0f, &g_cw, &g_lh, &g_asc)) {
        printf("print font metrics unavailable, skipping\n");
        g_print_skip = true;
        brd_print_machine_destroy(g_m);
        g_m = NULL;
        return false;
    }
    return true;
}

static int print_exit_code(int rc)
{
    return (rc == 0 && g_print_skip) ? 77 : rc;
}

/* ── documents ──────────────────────────────────────────────────────── */

static BrdDoc *doc_from_text(FloPool *pool, const char *text)
{
    size_t len = strlen(text);
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) return NULL;
    memcpy(buf, text, len);
    buf[len] = 0;
    buf[len + 1] = 0;
    BrdFile *file = brd_file_from_mem_enc(buf, (uint32_t)len, BRD_ENC_UTF8);
    if (!file) return NULL;   /* from_mem_enc frees buf on failure */
    BrdDoc *doc = brd_doc_from_file(file, pool);
    if (!doc) {
        brd_file_close(file);
        return NULL;
    }
    return doc;
}

static void close_doc(BrdDoc *doc)
{
    if (!doc) return;
    brd_file_close(doc->file);
    doc->file = NULL;
    brd_doc_close(doc);
}

/* Pool leak check at teardown; the ASSERT needs the test scope, so this
 * is a macro rather than a helper function. */
#define POOL_LEAK_CHECK(pool, where)                                    \
    do {                                                                \
        size_t live_ = 0, bytes_ = 0;                                   \
        flo_live_state((pool), &live_, &bytes_);                        \
        if (live_ || bytes_)                                            \
            printf("%s: pool leaks: %zu objects, %zu bytes\n",          \
                   (where), live_, bytes_);                             \
        ASSERT_EQ_MSG(0u, (unsigned)live_, "pool live objects leaked"); \
        ASSERT_EQ_MSG(0u, (unsigned)bytes_, "pool live bytes leaked");  \
        flo_pool_destroy(pool);                                         \
    } while (0)

/* ── page geometry helpers ──────────────────────────────────────────── */

/* Body of `rpp * line_h` under a 10 DIP top margin, footer band under
 * the body, 10 DIP bottom margin, 10 DIP side margins. */
static BrdPrintPage make_page(uint32_t columns, uint32_t rpp,
                              BrdPrintStyle style, BrdPrintColors colors,
                              const BrdPrintSpanStyle *spans,
                              uint32_t span_count)
{
    BrdPrintPage p;
    memset(&p, 0, sizeof p);
    p.img_l = 10.0f;
    p.img_t = 10.0f;
    p.img_r = 10.0f + (float)columns * g_cw;
    p.img_b = 10.0f + (float)rpp * g_lh + (g_lh + 8.0f);
    /* integer page dims: the white sheet fill must cover the replay
     * bitmap exactly, no fractional-pixel edges at the bitmap border */
    p.page_w = (float)ceilf(p.img_r) + 10.0f;
    p.page_h = (float)ceilf(p.img_b) + 10.0f;
    p.style = style;
    p.colors = colors;
    p.spans = spans;
    p.span_count = span_count;
    return p;
}

static BrdPrintColors default_colors(void)
{
    BrdPrintColors c;
    c.ink   = (BrdColor){ 0.0f, 0.0f, 0.0f, 1.0f };
    c.dim   = (BrdColor){ 0.45f, 0.45f, 0.45f, 1.0f };
    c.footer = (BrdColor){ 0.1f, 0.1f, 0.1f, 1.0f };
    c.syntax = NULL;
    c.syntax_count = 0;
    return c;
}

static BrdPrintLayout *layout_of(BrdDoc *doc, uint32_t columns, uint32_t rpp)
{
    BrdPrintGeom g = { columns, rpp, 4 };
    return brd_print_layout_create(doc, &g, NULL, test_vmem_ops());
}

static BrdDCmdList *paint_page(BrdPrintLayout *l, uint64_t page,
                               const BrdPrintPage *p)
{
    BrdDCmdList *page_cl = NULL;
    HRESULT hr = brd_print_machine_paint_page(g_m, l, page, p, &page_cl);
    if (FAILED(hr))
        return NULL;
    return page_cl;
}

/* First body row, above the footer band. */
static float footer_band_top(const BrdPrintPage *p)
{
    return (float)((int)(p->img_b - (g_lh + 8.0f)));
}

static bool pixel_ink(const BrdPrintBitmap *b, uint32_t x, uint32_t y)
{
    const uint8_t *px = b->data + (size_t)y * b->stride + (size_t)x * 4;
    return !(px[0] == 255 && px[1] == 255 && px[2] == 255 && px[3] == 255);
}

static uint32_t ink_bands(const BrdPrintBitmap *b, float y0, float y1,
                          float x0, float x1)
{
    uint32_t bands = 0;
    bool in_band = false;
    for (uint32_t y = (uint32_t)y0; y < (uint32_t)y1; y++) {
        bool has_ink = false;
        for (uint32_t x = (uint32_t)x0; x < (uint32_t)x1 && !has_ink; x++)
            has_ink = pixel_ink(b, x, y);
        if (has_ink && !in_band)
            bands++;
        in_band = has_ink;
    }
    return bands;
}

/* ── tests ──────────────────────────────────────────────────────────── */

UTEST(print, metrics_after_set_font)
{
    if (!ensure_machine()) return;
    float cw = 0.0f, lh = 0.0f, asc = 0.0f;
    ASSERT_EQ(1, brd_print_machine_set_font(g_m, 15.0f, &cw, &lh, &asc));
    float cw2 = 0.0f, lh2 = 0.0f, asc2 = 0.0f;
    ASSERT_EQ(1, brd_print_machine_set_font(g_m, 15.0f, &cw2, &lh2, &asc2));
    ASSERT_EQ(cw, cw2);
    ASSERT_EQ(lh, lh2);
    ASSERT_EQ(asc, asc2);
    ASSERT_TRUE(cw > 0.0f);
    ASSERT_TRUE(lh >= cw);
    ASSERT_TRUE(asc > 0.0f && asc <= lh);
}

UTEST(print, build_row_matches_glyphs_build)
{
    if (!ensure_machine()) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = doc_from_text(pool,
        "alpha beta gamma\ttab\n"
        "\xE4\xBD\xA0\xE5\xA5\xBD wide cjk\n"
        "cyrillic \xD1\x82\xD0\xB5\xD0\xBA\xD1\x81\xD1\x82 row\n"
        "escape \xC3\xA9 tail\n"
        "last\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintLayout *l = layout_of(doc, 24, 4);
    ASSERT_TRUE(l != NULL);

    const BrdPrintGeom geom = brd_print_layout_geom(l);
    ASSERT_EQ(24u, (unsigned)geom.columns);
    ASSERT_EQ(4u, (unsigned)geom.rows_per_page);
    ASSERT_EQ(4u, (unsigned)geom.tab_size);

    const uint64_t pages = brd_print_page_count(l);
    ASSERT_TRUE(pages >= 1);
    for (uint64_t page = 1; page <= pages; page++) {
        for (uint32_t index = 0; index < geom.rows_per_page; index++) {
            BrdWrapRow row;
            if (!brd_print_row_at(l, page, index, &row)) continue;

            BrdLineBytes lb = brd_print_layout_line_bytes(l, row.line);
            if (lb.len == 0) continue;   /* empty line row: no paint */
            ASSERT_TRUE(lb.ptr != NULL);
            ASSERT_TRUE(row.end_byte >= row.start_byte);
            ASSERT_TRUE(row.end_byte <= lb.len);
            const uint32_t len = row.end_byte - row.start_byte;
            if (len == 0) continue;

            uint16_t u16_ref[288], u16_out[288];
            BrdDisplayCluster cl_ref[256], cl_out[256];
            /* the byte comparison below covers the whole struct: zero
             * the stack buffers so the padding bytes compare equal
             * (release builds reuse stack garbage between the calls) */
            memset(cl_ref, 0, sizeof cl_ref);
            memset(cl_out, 0, sizeof cl_out);
            const uint32_t n_ref = brd_print_build_row(
                l, page, index, NULL, 0, u16_ref, 288, cl_ref, 256);
            const uint32_t n_out = win_edit_glyphs_build(
                lb.ptr + row.start_byte, len, (int)geom.tab_size,
                row.start_cell, false, u16_out, 288, cl_out, 256);
            ASSERT_EQ_MSG(n_out, n_ref, "cluster count mismatch");
            if (n_ref == 0) continue;
            ASSERT_EQ(0, memcmp(u16_ref, u16_out,
                                sizeof(u16_ref[0]) * (size_t)n_ref));
            ASSERT_EQ(0, memcmp(cl_ref, cl_out, sizeof(cl_ref[0])));

            /* the cluster walk keeps monotone absolute cell columns */
            for (uint32_t i = 0; i + 1 < n_ref; i++)
                ASSERT_EQ(cl_ref[i].first_cell + cl_ref[i].cells,
                          cl_ref[i + 1].first_cell);
        }
    }
    brd_print_layout_destroy(l);
    close_doc(doc);
    POOL_LEAK_CHECK(pool, "build_row_matches_glyphs_build");
}

UTEST(print, build_row_strict_bounds)
{
    if (!ensure_machine()) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = doc_from_text(pool, "l1\nl2\nl3\nl4\nl5\nl6\nl7\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintLayout *l = layout_of(doc, 40, 3);
    ASSERT_TRUE(l != NULL);
    /* the trailing EOL makes an eighth, empty line: it still wraps
     * into one printed row (slice-1 empty-content rule only zeroes a
     * document whose EVERY line is empty) */
    ASSERT_EQ((uint64_t)8, brd_print_layout_rows(l));
    ASSERT_EQ((uint64_t)3, brd_print_page_count(l));

    uint16_t u16[64];
    BrdDisplayCluster cl[64];
    ASSERT_TRUE(brd_print_build_row(l, 3, 0, NULL, 0, u16, 64, cl, 64) > 0);
    ASSERT_EQ(0u, brd_print_build_row(l, 3, 1, NULL, 0, u16, 64, cl, 64));
    ASSERT_EQ(0u, brd_print_build_row(l, 4, 0, NULL, 0, u16, 64, cl, 64));
    ASSERT_EQ(0u, brd_print_build_row(l, 0, 0, NULL, 0, u16, 64, cl, 64));

    /* the last document line is page 3 row 0; its slice ends at the
     * line length through the accessor */
    BrdWrapRow row;
    ASSERT_TRUE(brd_print_row_at(l, 3, 0, &row));
    ASSERT_EQ(6, row.line);
    BrdLineBytes lb = brd_print_layout_line_bytes(l, row.line);
    ASSERT_TRUE(lb.ptr != NULL);
    ASSERT_EQ(2u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "l7", 2));
    ASSERT_EQ(row.end_byte, lb.len);

    brd_print_layout_destroy(l);
    close_doc(doc);
    POOL_LEAK_CHECK(pool, "build_row_strict_bounds");
}

UTEST(print, escape_dim_policy)
{
    if (!ensure_machine()) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = doc_from_text(pool, "abc\xFF" "def\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintLayout *l = layout_of(doc, 40, 2);
    ASSERT_TRUE(l != NULL);
    uint16_t u16[64];
    BrdDisplayCluster cl[64];
    const uint32_t n = brd_print_build_row(l, 1, 0, NULL, 0, u16, 64, cl, 64);
    ASSERT_TRUE(n >= 2);
    uint32_t esc = UINT32_MAX;
    for (uint32_t i = 0; i < n; i++)
        if (cl[i].kind == BRD_CLUSTER_ESCAPE) { esc = i; break; }
    ASSERT_TRUE(esc != UINT32_MAX);
    ASSERT_EQ(1u, (unsigned)cl[esc].dim);
    ASSERT_EQ(0x00D7, (int)u16[cl[esc].u16_off]);
    ASSERT_EQ(1u, (unsigned)cl[esc].cells);
    ASSERT_EQ(3u, (unsigned)cl[esc].first_cell);   /* after "abc" */
    brd_print_layout_destroy(l);
    close_doc(doc);
    POOL_LEAK_CHECK(pool, "escape_dim_policy");
}

UTEST(print, paint_page_smoke)
{
    if (!ensure_machine()) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = doc_from_text(pool, "alpha\nbravo\ncharlie\ndelta");
    ASSERT_TRUE(doc != NULL);
    BrdPrintLayout *l = layout_of(doc, 20, 4);
    ASSERT_TRUE(l != NULL);
    ASSERT_EQ((uint64_t)4, brd_print_layout_rows(l));

    BrdPrintStyle style = { true, true };
    BrdPrintPage p = make_page(20, 4, style, default_colors(), NULL, 0);
    BrdDCmdList *page_cl = paint_page(l, 1, &p);
    ASSERT_TRUE(page_cl != NULL);

    BrdPrintBitmap bmp;
    memset(&bmp, 0, sizeof bmp);
    HRESULT hr = brd_print_machine_replay_page(g_m, page_cl, p.page_w,
                                               p.page_h, 1, &bmp);
    ASSERT_EQ_MSG(S_OK, hr, "replay");
    ASSERT_TRUE(bmp.data != NULL);
    ASSERT_TRUE((int)bmp.w >= (int)p.page_w && (int)bmp.w <= (int)p.page_w + 2);
    ASSERT_EQ(bmp.stride, bmp.w * 4u);

    /* margins are pure white; body and the footer band have ink */
    uint32_t ink_body = 0, ink_footer = 0, ink_outside = 0;
    uint32_t out_min_x = 0xffffffff, out_min_y = 0xffffffff;
    uint32_t out_max_x = 0, out_max_y = 0;
    for (uint32_t y = 0; y < bmp.h; y++)
        for (uint32_t x = 0; x < bmp.w; x++) {
            if (!pixel_ink(&bmp, x, y)) continue;
            if (x < (uint32_t)p.img_l || x >= (uint32_t)p.img_r
                || y < (uint32_t)p.img_t || y >= (uint32_t)p.img_b) {
                ink_outside++;
                if (x < out_min_x) out_min_x = x;
                if (y < out_min_y) out_min_y = y;
                if (x > out_max_x) out_max_x = x;
                if (y > out_max_y) out_max_y = y;
            }
            else if (y > (uint32_t)footer_band_top(&p) + 1)
                ink_footer++;
            else
                ink_body++;
        }
    if (ink_outside)
        printf("print smoke: outside ink %u px, x [%u..%u] y [%u..%u], "
               "img l%.1f t%.1f r%.1f b%.1f\n",
               ink_outside, out_min_x, out_max_x, out_min_y, out_max_y,
               p.img_l, p.img_t, p.img_r, p.img_b);
    ASSERT_TRUE(ink_body > 0);
    ASSERT_TRUE(ink_footer > 0);
    ASSERT_EQ(0u, ink_outside);

    brd_print_bitmap_free(&bmp);
    brd_print_page_release(page_cl);
    brd_print_layout_destroy(l);
    close_doc(doc);
    POOL_LEAK_CHECK(pool, "paint_page_smoke");
}

UTEST(print, paint_page_footer_toggle)
{
    if (!ensure_machine()) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = doc_from_text(pool, "one\ntwo\nthree\nfour\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintLayout *l = layout_of(doc, 20, 4);
    ASSERT_TRUE(l != NULL);

    BrdPrintStyle style = { true, false };   /* page numbers off */
    BrdPrintPage p = make_page(20, 4, style, default_colors(), NULL, 0);
    BrdDCmdList *page_cl = paint_page(l, 1, &p);
    ASSERT_TRUE(page_cl != NULL);
    BrdPrintBitmap bmp;
    memset(&bmp, 0, sizeof bmp);
    HRESULT hr = brd_print_machine_replay_page(g_m, page_cl, p.page_w,
                                               p.page_h, 1, &bmp);
    ASSERT_EQ_MSG(S_OK, hr, "replay");
    uint32_t ink_footer = 0;
    for (uint32_t y = (uint32_t)footer_band_top(&p) + 2;
         y < (uint32_t)p.img_b; y++)
        for (uint32_t x = 0; x < (uint32_t)p.img_r; x++)
            if (pixel_ink(&bmp, x, y)) ink_footer++;
    ASSERT_EQ(0u, ink_footer);

    brd_print_bitmap_free(&bmp);
    brd_print_page_release(page_cl);
    brd_print_layout_destroy(l);
    close_doc(doc);
    POOL_LEAK_CHECK(pool, "paint_page_footer_toggle");
}

UTEST(print, paint_page_partial_last)
{
    if (!ensure_machine()) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = doc_from_text(pool, "r1\nr2\nr3\nr4\nr5\nr6\nr7");
    ASSERT_TRUE(doc != NULL);
    BrdPrintLayout *l = layout_of(doc, 40, 4);
    ASSERT_TRUE(l != NULL);
    ASSERT_EQ((uint64_t)7, brd_print_layout_rows(l));
    ASSERT_EQ((uint64_t)2, brd_print_page_count(l));

    BrdPrintStyle style = { true, false };
    BrdPrintPage p = make_page(40, 4, style, default_colors(), NULL, 0);
    BrdDCmdList *page1 = paint_page(l, 1, &p);
    BrdDCmdList *page2 = paint_page(l, 2, &p);
    ASSERT_TRUE(page1 != NULL);
    ASSERT_TRUE(page2 != NULL);

    BrdPrintBitmap b1, b2;
    memset(&b1, 0, sizeof b1);
    memset(&b2, 0, sizeof b2);
    HRESULT hr = brd_print_machine_replay_page(g_m, page1, p.page_w,
                                               p.page_h, 1, &b1);
    ASSERT_EQ_MSG(S_OK, hr, "replay 1");
    hr = brd_print_machine_replay_page(g_m, page2, p.page_w, p.page_h, 1, &b2);
    ASSERT_EQ_MSG(S_OK, hr, "replay 2");

    ASSERT_EQ(4u, ink_bands(&b1, p.img_t, p.img_b - g_lh - 8.0f,
                            p.img_l, p.img_r));
    ASSERT_EQ(3u, ink_bands(&b2, p.img_t, p.img_b - g_lh - 8.0f,
                            p.img_l, p.img_r));

    brd_print_bitmap_free(&b1);
    brd_print_bitmap_free(&b2);
    brd_print_page_release(page1);
    brd_print_page_release(page2);
    brd_print_layout_destroy(l);
    close_doc(doc);
    POOL_LEAK_CHECK(pool, "paint_page_partial_last");
}

UTEST(print, replay_deterministic)
{
    if (!ensure_machine()) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = doc_from_text(pool, "determinism\ncheck\nthird row\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintLayout *l = layout_of(doc, 40, 3);
    ASSERT_TRUE(l != NULL);
    BrdPrintStyle style = { true, true };
    BrdPrintPage p = make_page(40, 3, style, default_colors(), NULL, 0);
    BrdDCmdList *page_cl = paint_page(l, 1, &p);
    ASSERT_TRUE(page_cl != NULL);

    BrdPrintBitmap a, b;
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    HRESULT hr = brd_print_machine_replay_page(g_m, page_cl, p.page_w,
                                               p.page_h, 1, &a);
    ASSERT_EQ_MSG(S_OK, hr, "replay a");
    hr = brd_print_machine_replay_page(g_m, page_cl, p.page_w, p.page_h, 1, &b);
    ASSERT_EQ_MSG(S_OK, hr, "replay b");
    ASSERT_TRUE(a.data != NULL && b.data != NULL);
    ASSERT_EQ(a.w * a.stride, b.w * b.stride);
    ASSERT_EQ(0, memcmp(a.data, b.data, (size_t)a.w * a.h * 4u));

    brd_print_bitmap_free(&a);
    brd_print_bitmap_free(&b);
    brd_print_page_release(page_cl);
    brd_print_layout_destroy(l);
    close_doc(doc);
    POOL_LEAK_CHECK(pool, "replay_deterministic");
}

UTEST(print, mono_vs_color)
{
    if (!ensure_machine()) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = doc_from_text(pool, "colored ink\nplain row\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintLayout *l = layout_of(doc, 40, 2);
    ASSERT_TRUE(l != NULL);

    BrdPrintSpanStyle spans[1] = { { 0, 7, 2, -1, { 0, 0 } } };
    BrdPrintColors colors = default_colors();
    BrdColor syn[1] = { { 0.1f, 0.3f, 0.9f, 1.0f } };
    colors.syntax = syn;
    colors.syntax_count = 1;

    for (int pass = 0; pass < 2; pass++) {
        const BrdPrintStyle style = { pass == 0, false };   /* mono first */
        BrdPrintPage p = make_page(40, 2, style, colors, spans, 1);
        BrdDCmdList *page_cl = paint_page(l, 1, &p);
        ASSERT_TRUE(page_cl != NULL);
        BrdPrintBitmap bmp;
        memset(&bmp, 0, sizeof bmp);
        HRESULT hr = brd_print_machine_replay_page(g_m, page_cl, p.page_w,
                                                   p.page_h, 1, &bmp);
        ASSERT_EQ_MSG(S_OK, hr, "replay");

        uint32_t blue_px = 0, ink_px = 0;
        for (uint32_t y = (uint32_t)p.img_t; y < (uint32_t)(p.img_t + g_lh); y++)
            for (uint32_t x = (uint32_t)p.img_l; x < (uint32_t)p.img_r; x++) {
                if (!pixel_ink(&bmp, x, y)) continue;
                const uint8_t *px =
                    bmp.data + (size_t)y * bmp.stride + (size_t)x * 4;
                const uint8_t b8 = px[0], g8 = px[1], r8 = px[2];
                if (b8 > r8 + 60 && b8 > g8 + 60 && b8 > 180) blue_px++;
                ink_px++;
            }
        if (pass == 0) {   /* monochrome: no syntax color in the row */
            if (blue_px) printf("mono pass: blue_px=%u\n", blue_px);
            ASSERT_EQ(0u, blue_px);
            ASSERT_TRUE(ink_px > 100);
        } else {           /* color pass paints the span blue        */
            if (blue_px == 0) printf("color pass: no blue px\n");
            ASSERT_TRUE_MSG(blue_px > 50, "color pass: syntax color");
            ASSERT_TRUE(ink_px > 100);
        }

        brd_print_bitmap_free(&bmp);
        brd_print_page_release(page_cl);
    }
    brd_print_layout_destroy(l);
    close_doc(doc);
    POOL_LEAK_CHECK(pool, "mono_vs_color");
}

UTEST(print, job_close_produces_bytes)
{
    if (!ensure_machine()) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = doc_from_text(pool,
        "one\ntwo\nthree\nfour\nfive\nsix\nseven\neight\nnine");
    ASSERT_TRUE(doc != NULL);
    BrdPrintLayout *l = layout_of(doc, 40, 4);
    ASSERT_TRUE(l != NULL);
    ASSERT_EQ((uint64_t)3, brd_print_page_count(l));

    BrdPrintStyle style = { true, true };
    BrdPrintPage p = make_page(40, 4, style, default_colors(), NULL, 0);
    BrdDCmdList *pages[3];
    for (int i = 0; i < 3; i++) {
        pages[i] = paint_page(l, (uint64_t)(i + 1), &p);
        ASSERT_TRUE(pages[i] != NULL);
    }

    IUnknown *mem = NULL;
    HRESULT hr = brd_print_mem_target_create(&mem);
    ASSERT_EQ_MSG(S_OK, hr, "mem target");
    hr = brd_print_job_begin(g_m, mem, 300.0f);
    ASSERT_EQ_MSG(S_OK, hr, "begin");
    for (int i = 0; i < 3; i++) {
        hr = brd_print_job_add_page(g_m, pages[i], p.page_w, p.page_h);
        ASSERT_EQ_MSG(S_OK, hr, "add page");
    }
    LARGE_INTEGER t0, t1, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    hr = brd_print_job_close(g_m);
    ASSERT_EQ_MSG(S_OK, hr, "close");
    QueryPerformanceCounter(&t1);
    printf("print: job add+close(3 pages) %.1f ms\n",
           (double)(t1.QuadPart - t0.QuadPart) * 1000.0
           / (double)freq.QuadPart);

    const uint8_t *bytes = NULL;
    size_t len = 0;
    hr = brd_print_mem_target_data(mem, &bytes, &len);
    ASSERT_EQ_MSG(S_OK, hr, "capture");
    ASSERT_TRUE(len > 0);
    printf("print: captured %zu bytes, head '%.2s'\n", len, (char *)bytes);
    ASSERT_FALSE(brd_print_mem_target_cancelled(mem));

    for (int i = 0; i < 3; i++)
        brd_print_page_release(pages[i]);
    mem->lpVtbl->Release(mem);
    brd_print_layout_destroy(l);
    close_doc(doc);
    POOL_LEAK_CHECK(pool, "job_close_produces_bytes");
}

UTEST(print, job_cancel_and_reuse)
{
    if (!ensure_machine()) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = doc_from_text(pool, "cancel\nme\nplease\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintLayout *l = layout_of(doc, 40, 2);
    ASSERT_TRUE(l != NULL);
    BrdPrintStyle style = { true, true };
    BrdPrintPage p = make_page(40, 2, style, default_colors(), NULL, 0);
    BrdDCmdList *page_cl = paint_page(l, 1, &p);
    ASSERT_TRUE(page_cl != NULL);

    IUnknown *mem = NULL;
    HRESULT hr = brd_print_mem_target_create(&mem);
    ASSERT_EQ_MSG(S_OK, hr, "mem target");
    hr = brd_print_job_begin(g_m, mem, 300.0f);
    ASSERT_EQ_MSG(S_OK, hr, "begin");
    hr = brd_print_job_add_page(g_m, page_cl, p.page_w, p.page_h);
    ASSERT_EQ_MSG(S_OK, hr, "add");

    brd_print_job_cancel(g_m);
    hr = brd_print_job_close(g_m);
    ASSERT_TRUE_MSG(FAILED(hr), "close after cancel fails");
    ASSERT_TRUE(brd_print_mem_target_cancelled(mem));
    hr = brd_print_mem_target_data(mem, NULL, NULL);
    ASSERT_EQ(E_POINTER, hr);   /* NULL args, not a cancel side effect */

    /* the machine takes a fresh job right after a cancelled one */
    IUnknown *mem2 = NULL;
    hr = brd_print_mem_target_create(&mem2);
    ASSERT_EQ_MSG(S_OK, hr, "mem again");
    hr = brd_print_job_begin(g_m, mem2, 300.0f);
    ASSERT_EQ_MSG(S_OK, hr, "begin 2");
    hr = brd_print_job_add_page(g_m, page_cl, p.page_w, p.page_h);
    ASSERT_EQ_MSG(S_OK, hr, "add 2");
    hr = brd_print_job_close(g_m);
    ASSERT_EQ_MSG(S_OK, hr, "close 2");
    const uint8_t *bytes = NULL;
    size_t len = 0;
    hr = brd_print_mem_target_data(mem2, &bytes, &len);
    ASSERT_EQ_MSG(S_OK, hr, "capture 2");
    ASSERT_TRUE(len > 0);

    brd_print_page_release(page_cl);
    mem->lpVtbl->Release(mem);
    mem2->lpVtbl->Release(mem2);
    brd_print_layout_destroy(l);
    close_doc(doc);
    POOL_LEAK_CHECK(pool, "job_cancel_and_reuse");
}

UTEST(print, invalid_args_null)
{
    if (!ensure_machine()) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = doc_from_text(pool, "args\nnull\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintLayout *l = layout_of(doc, 40, 2);
    ASSERT_TRUE(l != NULL);
    BrdPrintStyle style = { true, true };
    BrdPrintPage p = make_page(40, 2, style, default_colors(), NULL, 0);

    BrdDCmdList *page = NULL;
    ASSERT_EQ((HRESULT)E_POINTER,
              brd_print_machine_paint_page(NULL, l, 1, &p, &page));
    ASSERT_EQ((HRESULT)E_POINTER,
              brd_print_machine_paint_page(g_m, NULL, 1, &p, &page));
    ASSERT_EQ((HRESULT)E_POINTER,
              brd_print_machine_paint_page(g_m, l, 1, NULL, &page));
    ASSERT_EQ((HRESULT)E_POINTER,
              brd_print_machine_paint_page(g_m, l, 1, &p, NULL));
    ASSERT_EQ((HRESULT)E_INVALIDARG,
              brd_print_machine_paint_page(g_m, l, 0, &p, &page));
    ASSERT_EQ((HRESULT)E_INVALIDARG,
              brd_print_machine_paint_page(g_m, l, 99, &p, &page));

    uint16_t u16[16];
    BrdDisplayCluster cl[16];
    ASSERT_EQ(0u, brd_print_build_row(NULL, 1, 0, NULL, 0, u16, 16, cl, 16));
    ASSERT_EQ(0u, brd_print_build_row(l, 2, 0, NULL, 0, u16, 16, cl, 16));

    ASSERT_EQ((HRESULT)E_POINTER, brd_print_mem_target_create(NULL));
    ASSERT_EQ((HRESULT)E_POINTER, brd_print_mem_target_data(NULL, NULL, NULL));
    ASSERT_EQ((HRESULT)E_POINTER, brd_print_job_begin(g_m, NULL, 300.0f));
    ASSERT_EQ((HRESULT)E_POINTER, brd_print_job_begin_named(
        g_m, L"no such printer", L"job", NULL, NULL, 300.0f));
    ASSERT_EQ((HRESULT)E_POINTER, brd_print_job_add_page(g_m, NULL, 1, 1));

    brd_print_page_release(NULL);
    BrdPrintBitmap bmp;
    memset(&bmp, 0, sizeof bmp);
    brd_print_bitmap_free(&bmp);
    brd_print_bitmap_free(NULL);
    brd_print_machine_destroy(NULL);

    brd_print_layout_destroy(l);
    close_doc(doc);
    POOL_LEAK_CHECK(pool, "invalid_args_null");
}

/* ── slice 3: lex spans on the clone, preview seam ─────────────────── */

/* Pixel whose dominant channel matches `want` (mono_vs_color uses the
 * same dominance rule). */
static bool span_pixel_colored(const BrdPrintBitmap *b, uint32_t x,
                               uint32_t y, const BrdColor *want)
{
    const uint8_t *px = b->data + (size_t)y * b->stride + (size_t)x * 4;
    const float chans[3] = { want->b, want->g, want->r };
    const int dom = chans[0] >= chans[1] && chans[0] >= chans[2]
        ? 0 : (chans[1] >= chans[2] ? 1 : 2);
    const int o1 = (dom + 1) % 3, o2 = (dom + 2) % 3;
    return px[dom] > 180 && px[dom] > px[o1] + 60 && px[dom] > px[o2] + 60;
}

UTEST(print, page_spans_from_lex)
{
    if (!ensure_machine()) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = doc_from_text(pool, "int a = 42; // k\nplain text\n");
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(BRD_LEX_ATTACH_OK, brd_lex_attach_ex(doc, BRD_LANG_CS));

    BrdPrintLayout *l = layout_of(doc, 40, 4);
    ASSERT_TRUE(l != NULL);
    BrdDoc *clone = brd_print_layout_doc(l);
    ASSERT_TRUE(clone != NULL);
    ASSERT_TRUE(brd_lex_state_id(clone) != 0);
    ASSERT_EQ(doc->line_count, clone->line_count);

    BrdPrintSpanStyle *spans = NULL;
    uint32_t n = 0;
    ASSERT_EQ((int)BRD_PRINT_SPANS_OK, (int)win_print_page_spans(l, 1,
                                                                &spans, &n));
    ASSERT_TRUE(n >= 3);   /* keyword/number/comment around `int a = 42;` */
    bool comment_found = false;
    uint32_t comment_off = 0, comment_len = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (spans[i].style == 2   /* BRD_LEX_K_COMMENT + 1 */
            && spans[i].line == 0) {
            comment_found = true;
            comment_off = spans[i].byte_off;
            comment_len = spans[i].byte_len;
        }
        ASSERT_TRUE(spans[i].style >= 1);
        ASSERT_TRUE(spans[i].line >= 0);
    }
    ASSERT_TRUE(comment_found);

    /* Identity with a direct line_view against the clone. */
    const BrdLexSpan *raw = NULL;
    int rn = brd_lex_line_view(clone, 0, 0,
                               (uint32_t)brd_doc_line_len(clone, 0), &raw,
                               NULL);
    bool raw_match = false;
    for (int i = 0; i < rn; i++)
        if (raw[i].kind + 1u == 2 && raw[i].start == comment_off
            && raw[i].end - raw[i].start == comment_len)
            raw_match = true;
    ASSERT_TRUE(raw_match);
    free(spans);

    /* Without a lexer: no spans, plain ink. */
    FloPool *pool2 = flo_pool_create(4, test_vmem_ops());
    BrdDoc *plain = doc_from_text(pool2, "x\n");
    ASSERT_TRUE(plain != NULL);
    BrdPrintLayout *l2 = layout_of(plain, 40, 4);
    ASSERT_TRUE(l2 != NULL);
    spans = NULL;
    n = 0;
    ASSERT_EQ((int)BRD_PRINT_SPANS_NO_LEXER,
              (int)win_print_page_spans(l2, 1, &spans, &n));
    ASSERT_TRUE(spans == NULL);
    ASSERT_EQ(0u, n);
    ASSERT_TRUE(brd_print_layout_doc(l2) != NULL);
    brd_print_layout_destroy(l2);
    close_doc(plain);
    POOL_LEAK_CHECK(pool2, "page_spans_empty");

    /* Out of range pages report failure. */
    spans = NULL;
    n = 123u;
    ASSERT_EQ((int)BRD_PRINT_SPANS_ERROR,
              (int)win_print_page_spans(l, 99, &spans, &n));
    ASSERT_TRUE(spans == NULL);
    ASSERT_EQ(0u, n);

    /* An empty lex span set on a plain/whitespace line is OK, not an
     * error; tabs and plain text are the regression here. */
    FloPool *pool3 = flo_pool_create(4, test_vmem_ops());
    BrdDoc *plain_lex = doc_from_text(pool3, "plain text\n   \n\t\n");
    ASSERT_TRUE(plain_lex != NULL);
    ASSERT_EQ(BRD_LEX_ATTACH_OK, brd_lex_attach_ex(plain_lex, BRD_LANG_CS));
    BrdPrintLayout *l3 = layout_of(plain_lex, 40, 4);
    ASSERT_TRUE(l3 != NULL);
    spans = NULL;
    n = 123u;
    ASSERT_EQ((int)BRD_PRINT_SPANS_OK,
              (int)win_print_page_spans(l3, 1, &spans, &n));
    ASSERT_TRUE(spans == NULL);
    ASSERT_EQ(0u, n);

    /* NULL out parameters are an error, not a crash. */
    uint32_t keep = 123u;
    ASSERT_EQ((int)BRD_PRINT_SPANS_ERROR,
              (int)win_print_page_spans(l, 1, NULL, &keep));
    ASSERT_EQ(123u, keep);
    ASSERT_EQ((int)BRD_PRINT_SPANS_ERROR,
              (int)win_print_page_spans(l, 1, &spans, NULL));
    brd_print_layout_destroy(l3);
    close_doc(plain_lex);
    POOL_LEAK_CHECK(pool3, "page_spans_plain");

    brd_print_layout_destroy(l);
    close_doc(doc);
    POOL_LEAK_CHECK(pool, "page_spans_from_lex");
}

UTEST(print, page_spans_wrapped_row_paint)
{
    if (!ensure_machine()) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    /* one long comment wrapping into several rows at columns 24 */
    BrdDoc *doc = doc_from_text(pool,
        "// aaaa bbbb cccc dddd eeee ffff gggg hhhh iiii\n");
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(BRD_LEX_ATTACH_OK, brd_lex_attach_ex(doc, BRD_LANG_CS));

    BrdPrintLayout *l = layout_of(doc, 24, 4);
    ASSERT_TRUE(l != NULL);
    BrdPrintSpanStyle *spans = NULL;
    uint32_t n = 0;
    ASSERT_EQ((int)BRD_PRINT_SPANS_OK, (int)win_print_page_spans(l, 1,
                                                                &spans, &n));

    /* Whole-line lexing once: no duplicate spans from the wrap rows. */
    BrdDoc *clone = brd_print_layout_doc(l);
    const BrdLexSpan *raw = NULL;
    int rn = brd_lex_line_view(clone, 0, 0,
                               (uint32_t)brd_doc_line_len(clone, 0), &raw,
                               NULL);
    ASSERT_EQ_MSG((uint32_t)rn, n, "wrapped line lexed once");
    free(spans);

    /* Both wrap rows paint the comment color. */
    BrdPrintColors colors = default_colors();
    BrdColor syn[2] = {
        { 0.1f, 0.3f, 0.9f, 1.0f },   /* comment -> blue  */
        { 0.9f, 0.2f, 0.2f, 1.0f },   /* the rest        */
    };
    colors.syntax = syn;
    colors.syntax_count = 2;
    BrdPrintStyle style = { false, false };
    BrdPrintPage p = make_page(24, 4, style, colors, NULL, 0);
    spans = NULL;
    n = 0;
    ASSERT_EQ((int)BRD_PRINT_SPANS_OK, (int)win_print_page_spans(l, 1,
                                                                &spans, &n));
    p.spans = spans;
    p.span_count = n;
    BrdDCmdList *cl = paint_page(l, 1, &p);
    ASSERT_TRUE(cl != NULL);
    BrdPrintBitmap bmp;
    memset(&bmp, 0, sizeof bmp);
    HRESULT hr = brd_print_machine_replay_page(g_m, cl, p.page_w, p.page_h,
                                               1, &bmp);
    ASSERT_EQ_MSG(S_OK, hr, "replay");
    const float x0 = p.img_l, x1 = p.img_r;
    /* every printed wrap row of the comment line carries the color; the
     * trailing empty line's row paints nothing and is not counted */
    uint32_t printed_rows = 0, rows_with_blue = 0;
    for (uint32_t row = 0; row < 4; row++) {
        BrdWrapRow probe;
        if (!brd_print_row_at(l, 1, row, &probe))
            break;
        if (probe.end_byte <= probe.start_byte)
            continue;
        printed_rows++;
        const float y0 = p.img_t + (float)row * g_lh;
        uint32_t blue = 0;
        for (uint32_t y = (uint32_t)y0; y < (uint32_t)(y0 + g_lh); y++)
            for (uint32_t x = (uint32_t)x0; x < (uint32_t)x1; x++)
                if (span_pixel_colored(&bmp, x, y, &syn[0]))
                    blue++;
        if (blue > 10)
            rows_with_blue++;
    }
    ASSERT_TRUE_MSG(printed_rows >= 2, "the sample wraps at columns 24");
    ASSERT_EQ_MSG(printed_rows, rows_with_blue,
                  "comment color on every wrap row");
    brd_print_bitmap_free(&bmp);
    brd_print_page_release(cl);
    free(spans);
    brd_print_layout_destroy(l);
    close_doc(doc);
    POOL_LEAK_CHECK(pool, "page_spans_wrapped_row_paint");
}

UTEST(print, preview_texture_smoke)
{
    if (!ensure_machine()) return;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = doc_from_text(pool, "one\ntwo\nthree\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintLayout *l = layout_of(doc, 40, 4);
    ASSERT_TRUE(l != NULL);
    BrdPrintStyle style = { false, false };
    BrdPrintPage p = make_page(40, 4, style, default_colors(), NULL, 0);
    BrdDCmdList *cl = paint_page(l, 1, &p);
    ASSERT_TRUE(cl != NULL);

    IUnknown *surface = NULL;
    ASSERT_EQ(S_OK, brd_print_machine_preview_texture(g_m, 120, 160,
                                                      &surface));
    ASSERT_TRUE(surface != NULL);
    IDXGISurface *dxgi = NULL;
    ASSERT_EQ_MSG(S_OK,
                  surface->lpVtbl->QueryInterface(
                      surface, &IID_IDXGISurface, (void **)&dxgi),
                  "preview target must be a DXGI surface");
    if (dxgi) dxgi->lpVtbl->Release(dxgi);

    ASSERT_EQ(S_OK, brd_print_machine_draw_preview(g_m, cl, surface,
                                                   p.page_w, p.page_h));
    /* a second draw on the same surface (dialog redraws previews) */
    ASSERT_EQ(S_OK, brd_print_machine_draw_preview(g_m, cl, surface,
                                                   p.page_w, p.page_h));

    ASSERT_EQ((HRESULT)E_POINTER, brd_print_machine_preview_texture(
        NULL, 10, 10, &surface));
    ASSERT_EQ((HRESULT)E_POINTER, brd_print_machine_preview_texture(
        g_m, 0, 10, &surface));
    ASSERT_EQ((HRESULT)E_POINTER, brd_print_machine_draw_preview(
        g_m, NULL, surface, 10, 10));
    ASSERT_EQ((HRESULT)E_POINTER, brd_print_machine_draw_preview(
        g_m, cl, NULL, 10, 10));
    ASSERT_EQ((HRESULT)E_INVALIDARG, brd_print_machine_draw_preview(
        g_m, cl, surface, 0, 0));

    surface->lpVtbl->Release(surface);
    brd_print_page_release(cl);
    brd_print_layout_destroy(l);
    close_doc(doc);
    POOL_LEAK_CHECK(pool, "preview_texture_smoke");
}

/* ── slice fix: screen and print share the glyph engine ────────────── */

static bool replay_ref(BrdPrintMachine *m, BrdPrintLayout *l,
                       const BrdPrintPage *p, BrdPrintBitmap *out)
{
    BrdDCmdList *cl = NULL;
    if (FAILED(brd_print_machine_paint_page(m, l, 1, p, &cl)) || !cl)
        return false;
    memset(out, 0, sizeof *out);
    HRESULT hr = brd_print_machine_replay_page(m, cl, p->page_w, p->page_h,
                                               1, out);
    brd_print_page_release(cl);
    return SUCCEEDED(hr) && out->data != NULL;
}

struct GlyphWorker {
    BrdPrintMachine *m;
    BrdPrintLayout  *l;
    BrdPrintPage     p;
    BrdPrintBitmap   ref;
    int              iterations;
    int              ok;
    HANDLE           start;
};

static DWORD WINAPI glyph_worker(LPVOID arg)
{
    struct GlyphWorker *w = (struct GlyphWorker *)arg;
    HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED
                                      | COINIT_DISABLE_OLE1DDE);
    WaitForSingleObject(w->start, INFINITE);
    w->ok = 1;
    for (int i = 0; i < w->iterations && w->ok; i++) {
        BrdDCmdList *cl = NULL;
        if (FAILED(brd_print_machine_paint_page(w->m, w->l, 1, &w->p, &cl))
            || !cl) {
            w->ok = 0;
            break;
        }
        BrdPrintBitmap bmp;
        memset(&bmp, 0, sizeof bmp);
        HRESULT hr = brd_print_machine_replay_page(w->m, cl, w->p.page_w,
                                                   w->p.page_h, 1, &bmp);
        brd_print_page_release(cl);
        if (FAILED(hr) || !bmp.data || bmp.w != w->ref.w
            || bmp.h != w->ref.h
            || memcmp(bmp.data, w->ref.data,
                      (size_t)bmp.w * bmp.h * 4u) != 0)
            w->ok = 0;
        brd_print_bitmap_free(&bmp);
    }
    if (SUCCEEDED(co))
        CoUninitialize();
    return 0;
}

UTEST(print, glyph_renderer_threads_isolated)
{
    if (!ensure_machine()) return;
    BrdPrintMachine *m2 = brd_print_machine_create();
    if (!m2) {
        printf("second print machine unavailable, skipping\n");
        return;
    }
    float cw = 0, lh = 0, asc = 0;
    ASSERT_TRUE(brd_print_machine_set_font(m2, 15.0f, &cw, &lh, &asc));

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc1 = doc_from_text(pool, "alpha thread one\nrow two\nrow three\n"
                                       "row four\n");
    BrdDoc *doc2 = doc_from_text(pool, "bravo thread two\nrow two\nrow three\n"
                                       "row four\n");
    ASSERT_TRUE(doc1 != NULL && doc2 != NULL);
    BrdPrintLayout *l1 = layout_of(doc1, 24, 4);
    BrdPrintLayout *l2 = layout_of(doc2, 24, 4);
    ASSERT_TRUE(l1 != NULL && l2 != NULL);

    const BrdPrintStyle style = { true, true };
    const BrdPrintColors colors = default_colors();
    struct GlyphWorker w1;
    struct GlyphWorker w2;
    memset(&w1, 0, sizeof w1);
    memset(&w2, 0, sizeof w2);
    w1.m = g_m;
    w1.l = l1;
    w1.p = make_page(24, 4, style, colors, NULL, 0);
    w1.iterations = 24;
    w2.m = m2;
    w2.l = l2;
    w2.p = make_page(24, 4, style, colors, NULL, 0);
    w2.iterations = 24;

    ASSERT_TRUE(replay_ref(g_m, l1, &w1.p, &w1.ref));
    ASSERT_TRUE(replay_ref(m2, l2, &w2.p, &w2.ref));

    HANDLE ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    ASSERT_TRUE(ev != NULL);
    w1.start = ev;
    w2.start = ev;
    HANDLE t1 = CreateThread(NULL, 0, glyph_worker, &w1, 0, NULL);
    HANDLE t2 = CreateThread(NULL, 0, glyph_worker, &w2, 0, NULL);
    SetEvent(ev);
    if (t1) WaitForSingleObject(t1, INFINITE);
    if (t2) WaitForSingleObject(t2, INFINITE);
    if (t1) CloseHandle(t1);
    if (t2) CloseHandle(t2);
    CloseHandle(ev);
    ASSERT_TRUE(t1 != NULL && t2 != NULL);
    ASSERT_TRUE_MSG(w1.ok && w2.ok, "concurrent glyph rendering mismatch");

    brd_print_bitmap_free(&w1.ref);
    brd_print_bitmap_free(&w2.ref);
    brd_print_machine_destroy(m2);
    brd_print_layout_destroy(l1);
    brd_print_layout_destroy(l2);
    close_doc(doc1);
    close_doc(doc2);
    POOL_LEAK_CHECK(pool, "glyph_renderer_threads_isolated");
}

UTEST_STATE();

int main(int argc, const char *const argv[])
{
    win_log_init();
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    int rc = utest_main(argc, argv);
    if (g_m) {
        brd_print_machine_destroy(g_m);
        g_m = NULL;
    }
    CoUninitialize();
    return print_exit_code(rc);
}
