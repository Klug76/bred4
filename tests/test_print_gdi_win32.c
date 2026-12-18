/*
 * tests/test_print_gdi_win32.c — Win7 GDI print backend.
 *
 * Memory DCs over small DIB sections: no windows, printers, focus or
 * user settings. Checks pin the text sanitizer, the canvas cell
 * formula, the brush cache, the lpDx cell grid of drawn runs, the
 * ExtTextOutW split of long runs, the page geometry and the page
 * painter; one document goes through both backends and is compared.
 * The job loop runs on counting document calls, the dispatcher routes
 * to counting backends.
 * Font metrics differ between Windows versions, so no absolute pixel
 * constant is asserted: a run is placed against one glyph of the same
 * canvas. Ink edges get a one pixel tolerance because ClearType fringes
 * follow the pixel phase.
 */

#include <windows.h>
#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/brd_print.h"
#include "core/brd_print_spans.h"
#include "core/brd_wrap.h"
#include "core/brd_glyphs.h"
#include "core/lex/brd_lex.h"
#include "platform/win32/win_gdi_page.h"
#include "platform/win32/win_print.h"
#include "platform/win32/win_print_gdi.h"
#include "platform/win32/win_print_gdi_handoff.h"
#include "test_vmem.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* A machine without the D2D cross-check stack skips one case; the process
 * then exits 77 so a release gate can see it (SKIP_RETURN_CODE in CMake). */
static bool g_skip;

/* ── 32bpp top-down DIB as a drawing surface ───────────────────────── */

typedef struct {
    HDC hdc;
    HBITMAP bmp;
    HGDIOBJ old_bmp;
    uint8_t *px;      /* BGRA, stride w * 4 */
    int w, h;
} Dib;

static bool dib_open(Dib *d, int w, int h)
{
    memset(d, 0, sizeof *d);
    d->hdc = CreateCompatibleDC(NULL);
    if (!d->hdc) return false;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    d->bmp = CreateDIBSection(d->hdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!d->bmp) {
        DeleteDC(d->hdc);
        d->hdc = NULL;
        return false;
    }
    d->old_bmp = SelectObject(d->hdc, d->bmp);
    d->px = (uint8_t *)bits;
    d->w = w;
    d->h = h;
    memset(d->px, 0xFF, (size_t)w * (size_t)h * 4u);   /* white */
    return true;
}

static void dib_close(Dib *d)
{
    SelectObject(d->hdc, d->old_bmp);
    DeleteObject(d->bmp);
    DeleteDC(d->hdc);
    d->hdc = NULL;
}

static void dib_clear(Dib *d)
{
    memset(d->px, 0xFF, (size_t)d->w * (size_t)d->h * 4u);
}

static bool px_is(const Dib *d, int x, int y, COLORREF c)
{
    const uint8_t *p = d->px + ((size_t)y * (size_t)d->w + (size_t)x) * 4u;
    return p[0] == GetBValue(c) && p[1] == GetGValue(c) && p[2] == GetRValue(c);
}

static bool px_ink(const Dib *d, int x, int y)
{
    const uint8_t *p = d->px + ((size_t)y * (size_t)d->w + (size_t)x) * 4u;
    return p[0] != 0xFF || p[1] != 0xFF || p[2] != 0xFF;
}

/* Ink bounds inside a clamped rectangle; x1/y1 exclusive. */
typedef struct { int x0, y0, x1, y1; uint32_t count; } Box;

static Box ink_box(const Dib *d, int x0, int y0, int x1, int y1)
{
    Box b = { 0, 0, 0, 0, 0 };
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > d->w) x1 = d->w;
    if (y1 > d->h) y1 = d->h;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            if (!px_ink(d, x, y)) continue;
            if (!b.count) {
                b.x0 = b.x1 = x;
                b.y0 = b.y1 = y;
            }
            if (x < b.x0) b.x0 = x;
            if (x + 1 > b.x1) b.x1 = x + 1;
            if (y + 1 > b.y1) b.y1 = y + 1;
            b.count++;
        }
    }
    return b;
}

/* A canvas on the DIB with the 10 pt base font, page begun. */
static WinGdiCanvas *font_canvas(const Dib *d)
{
    WinGdiCanvas *c = win_gdi_canvas_create(d->hdc, NULL);
    if (!c) return NULL;
    if (!win_gdi_canvas_set_font(c, 100, NULL)) {
        win_gdi_canvas_destroy(c);
        return NULL;
    }
    win_gdi_canvas_begin_page(c);
    return c;
}

/* The ASSERTs need the test scope, hence a macro. */
#define LIVE_ZERO()                                                         \
    do {                                                                    \
        int fonts_ = 1, brushes_ = 1;                                       \
        win_gdi_canvas_debug_live(&fonts_, &brushes_);                      \
        ASSERT_EQ(0, fonts_);                                               \
        ASSERT_EQ(0, brushes_);                                             \
    } while (0)

static bool within(int value, int center, int tolerance)
{
    return value >= center - tolerance && value <= center + tolerance;
}

/* ── text preparation ──────────────────────────────────────────────── */

UTEST(Sanitize, NonBmpClusterBecomesBoxOfItsWidth)
{
    uint16_t out_text[8], out_adv[8];
    memset(out_text, 0xAA, sizeof out_text);
    memset(out_adv, 0xAA, sizeof out_adv);

    /* the rocket (2 cells) and a letter of its own */
    const uint16_t text[] = { 0xD83D, 0xDE80, 0x41 };
    const uint16_t adv[] = { 0, 2, 1 };
    ASSERT_EQ(2u, win_gdi_sanitize(text, adv, 3, out_text, out_adv));
    ASSERT_EQ(0x25A1, out_text[0]);
    ASSERT_EQ(2, out_adv[0]);
    ASSERT_EQ(0x41, out_text[1]);
    ASSERT_EQ(1, out_adv[1]);

    /* the ZWJ family: one box, the cluster keeps its two cells */
    const uint16_t fam[] = { 0xD83D, 0xDC68, 0x200D, 0xD83D, 0xDC69,
                             0x200D, 0xD83D, 0xDC67 };
    const uint16_t fam_adv[] = { 0, 0, 0, 0, 0, 0, 0, 2 };
    ASSERT_EQ(1u, win_gdi_sanitize(fam, fam_adv, 8, out_text, out_adv));
    ASSERT_EQ(0x25A1, out_text[0]);
    ASSERT_EQ(2, out_adv[0]);

    /* a lone surrogate is a box too; the next cluster stays its own */
    const uint16_t lone[] = { 0xD83D, 0x41 };
    const uint16_t lone_adv[] = { 1, 1 };
    ASSERT_EQ(2u, win_gdi_sanitize(lone, lone_adv, 2, out_text, out_adv));
    ASSERT_EQ(0x25A1, out_text[0]);
    ASSERT_EQ(1, out_adv[0]);
    ASSERT_EQ(0x41, out_text[1]);
    ASSERT_EQ(1, out_adv[1]);
}

UTEST(Sanitize, DropsJoinersAndSelectors)
{
    uint16_t out_text[8], out_adv[8];

    /* warning sign + VS16: the selector carried the width, the base
     * takes it back */
    const uint16_t vs[] = { 0x26A0, 0xFE0F };
    const uint16_t vs_adv[] = { 0, 1 };
    ASSERT_EQ(1u, win_gdi_sanitize(vs, vs_adv, 2, out_text, out_adv));
    ASSERT_EQ(0x26A0, out_text[0]);
    ASSERT_EQ(1, out_adv[0]);

    /* a ZWNJ ahead of a letter: dropped, the letter keeps its cell */
    const uint16_t zwnj[] = { 0x61, 0x200C, 0x62 };
    const uint16_t zwnj_adv[] = { 1, 0, 1 };
    ASSERT_EQ(2u, win_gdi_sanitize(zwnj, zwnj_adv, 3, out_text, out_adv));
    ASSERT_EQ(0x61, out_text[0]);
    ASSERT_EQ(1, out_adv[0]);
    ASSERT_EQ(0x62, out_text[1]);
    ASSERT_EQ(1, out_adv[1]);

    /* a cluster made of a selector alone: a blank keeps the cell */
    const uint16_t only[] = { 0xFE0F };
    const uint16_t only_adv[] = { 1 };
    ASSERT_EQ(1u, win_gdi_sanitize(only, only_adv, 1, out_text, out_adv));
    ASSERT_EQ(0x20, out_text[0]);
    ASSERT_EQ(1, out_adv[0]);
}

UTEST(Sanitize, KeepsCombiningMarksOverTheirBase)
{
    uint16_t out_text[8], out_adv[8];

    /* e + U+0301: both units keep one origin, the mark still carries
     * the width */
    const uint16_t acc[] = { 0x65, 0x0301 };
    const uint16_t acc_adv[] = { 0, 1 };
    ASSERT_EQ(2u, win_gdi_sanitize(acc, acc_adv, 2, out_text, out_adv));
    ASSERT_EQ(0x65, out_text[0]);
    ASSERT_EQ(0, out_adv[0]);
    ASSERT_EQ(0x0301, out_text[1]);
    ASSERT_EQ(1, out_adv[1]);

    /* keycap: 1 + VS16 + U+20E3 keeps the digit and the enclosing mark
     * with the two cells */
    const uint16_t key[] = { 0x31, 0xFE0F, 0x20E3 };
    const uint16_t key_adv[] = { 0, 0, 2 };
    ASSERT_EQ(2u, win_gdi_sanitize(key, key_adv, 3, out_text, out_adv));
    ASSERT_EQ(0x31, out_text[0]);
    ASSERT_EQ(0, out_adv[0]);
    ASSERT_EQ(0x20E3, out_text[1]);
    ASSERT_EQ(2, out_adv[1]);
}

UTEST(Sanitize, BmpSymbolsStay)
{
    /* check mark, cross mark, radioactive, CJK, Cyrillic */
    const uint16_t text[] = { 0x2705, 0x274C, 0x2622, 0x4E2D, 0x6587, 0x0442 };
    const uint16_t adv[] = { 2, 2, 1, 2, 2, 1 };
    uint16_t out_text[8], out_adv[8];
    ASSERT_EQ(6u, win_gdi_sanitize(text, adv, 6, out_text, out_adv));
    ASSERT_EQ(0, memcmp(text, out_text, sizeof text[0] * 6));
    ASSERT_EQ(0, memcmp(adv, out_adv, sizeof adv[0] * 6));
}

UTEST(Sanitize, CellSumPreservedOnMixedRun)
{
    /* a  b  rocket  warning+VS16  e+acute  man ZWJ woman  ZWNJ c */
    const uint16_t text[] = {
        0x61, 0x62, 0xD83D, 0xDE80, 0x26A0, 0xFE0F, 0x65, 0x0301,
        0xD83D, 0xDC68, 0x200D, 0xD83D, 0xDC69, 0x200D, 0x63 };
    const uint16_t adv[] = {
        1, 1, 0, 2, 0, 1, 0, 1, 0, 0, 0, 0, 2, 0, 1 };
    uint16_t out_text[16], out_adv[16];
    const uint32_t n = win_gdi_sanitize(text, adv, 15, out_text, out_adv);
    ASSERT_EQ(8u, n);        /* a b box sign e acute box c */
    uint32_t sum = 0;
    bool surrogate = false;
    for (uint32_t i = 0; i < n; i++) {
        sum += out_adv[i];
        surrogate = surrogate
            || (out_text[i] >= 0xD800 && out_text[i] <= 0xDFFF);
    }
    ASSERT_FALSE(surrogate);
    ASSERT_EQ(9u, sum);
}

UTEST(Sanitize, EmptyRun)
{
    ASSERT_EQ(0u, win_gdi_sanitize(NULL, NULL, 0, NULL, NULL));
}

UTEST(Sanitize, CountsOnlyReplacedNonBmpClusters)
{
    uint16_t out_text[16], out_adv[16];
    uint32_t boxes = 7;
    /* rocket, literal U+25A1, ZWJ family, e+acute, warning+VS16 */
    const uint16_t text[] = {
        0xD83D, 0xDE80, 0x25A1, 0xD83D, 0xDC68, 0x200D, 0xD83D, 0xDC69,
        0x65, 0x0301, 0x26A0, 0xFE0F };
    const uint16_t adv[] = { 0, 2, 2, 0, 0, 0, 0, 2, 0, 1, 0, 1 };
    const uint32_t n = win_gdi_sanitize_ex(text, adv, 12, out_text, out_adv,
                                           &boxes);
    ASSERT_EQ(6u, n);
    ASSERT_EQ(2u, boxes);          /* the rocket and the joined family */
    ASSERT_EQ(0x25A1, out_text[0]);
    ASSERT_EQ(0x25A1, out_text[1]);   /* the literal box stays a literal */
    ASSERT_EQ(0x25A1, out_text[2]);
    boxes = 7;
    ASSERT_EQ(6u, win_gdi_sanitize_ex(text, adv, 12, out_text, out_adv,
                                      NULL));
    ASSERT_EQ(7u, boxes);             /* no counter requested: untouched */
}

UTEST(Canvas, counts_emoji_boxes_drawn)
{
    LIVE_ZERO();
    Dib d;
    ASSERT_TRUE(dib_open(&d, 64, 64));
    WinGdiCanvas *c = font_canvas(&d);
    ASSERT_TRUE(c != NULL);
    const COLORREF black = RGB(0, 0, 0);
    const uint16_t rocket[] = { 0xD83D, 0xDE80 };
    const uint16_t radv[] = { 0, 2 };
    win_gdi_canvas_draw_run(c, 0, 0, rocket, 2, radv, black);
    ASSERT_EQ(1u, win_gdi_canvas_emoji_boxes(c));
    const uint16_t box[] = { 0x25A1 };
    const uint16_t two[] = { 2 };
    win_gdi_canvas_draw_run(c, 0, 0, box, 1, two, black);
    ASSERT_EQ(1u, win_gdi_canvas_emoji_boxes(c));   /* a literal box is not one */
    win_gdi_canvas_draw_run(c, 0, 0, rocket, 2, radv, black);
    ASSERT_EQ(2u, win_gdi_canvas_emoji_boxes(c));
    ASSERT_EQ(0u, win_gdi_canvas_emoji_boxes(NULL));
    win_gdi_canvas_destroy(c);
    dib_close(&d);
    LIVE_ZERO();
}

/* A code point the grid face lacks (U+26A0 in Consolas) is drawn by the
 * symbol fallback face; the cell grid stays the base font's through lpDx. */
UTEST(Canvas, missing_symbol_uses_the_fallback_face)
{
    LIVE_ZERO();
    Dib d;
    ASSERT_TRUE(dib_open(&d, 64, 64));
    WinGdiCanvas *c = font_canvas(&d);
    ASSERT_TRUE(c != NULL);
    const uint16_t warn[] = { 0x26A0 };
    const uint16_t one[] = { 1 };
    const WCHAR unit[2] = { 0x26A0, 0 };
    WORD g = 0;
    GetGlyphIndicesW(d.hdc, unit, 1, &g, GGI_MARK_NONEXISTING_GLYPHS);
    const bool own_glyph = g != 0xFFFF;
    if (!own_glyph) {
        HDC probe = CreateCompatibleDC(NULL);
        HFONT fb = CreateFontW(-18, 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET,
                               0, 0, 0, 0, L"Segoe UI Symbol");
        WORD fg = 0xFFFF;
        if (probe && fb) {
            HGDIOBJ old = SelectObject(probe, fb);
            GetGlyphIndicesW(probe, unit, 1, &fg,
                             GGI_MARK_NONEXISTING_GLYPHS);
            SelectObject(probe, old);
        }
        if (fb) DeleteObject(fb);
        if (probe) DeleteDC(probe);
        if (fg == 0xFFFF) {
            win_gdi_canvas_destroy(c);
            dib_close(&d);
            LIVE_ZERO();
            UTEST_SKIP("no symbol fallback face on this machine");
        }
    }
    dib_clear(&d);
    win_gdi_canvas_draw_run(c, 8, 8, warn, 1, one, RGB(0, 0, 0));
    const Box ink = ink_box(&d, 0, 0, d.w, d.h);
    ASSERT_TRUE(ink.count > 0);
    ASSERT_EQ(own_glyph ? 0 : 1,
              win_gdi_canvas_debug_fallback(c) ? 1 : 0);
    ASSERT_EQ(1u, win_gdi_canvas_debug_textout_calls(c));
    win_gdi_canvas_destroy(c);
    dib_close(&d);
    LIVE_ZERO();
}

/* ── canvas ────────────────────────────────────────────────────────── */

struct CanvasFx { Dib dib; WinGdiCanvas *c; };

UTEST_F_SETUP(CanvasFx)
{
    LIVE_ZERO();
    utest_fixture->c = NULL;
    ASSERT_TRUE(dib_open(&utest_fixture->dib, 64, 64));
    utest_fixture->c = font_canvas(&utest_fixture->dib);
    ASSERT_TRUE(utest_fixture->c != NULL);
}

UTEST_F_TEARDOWN(CanvasFx)
{
    win_gdi_canvas_destroy(utest_fixture->c);
    if (utest_fixture->dib.hdc) dib_close(&utest_fixture->dib);
    LIVE_ZERO();
}

/* The canvas font is selected in the DC: the probe formula measured
 * again must give the same cell. */
UTEST_F(CanvasFx, cell_matches_probe_formula)
{
    Dib *d = &utest_fixture->dib;
    WCHAR face[LF_FACESIZE];
    ASSERT_TRUE(win_gdi_canvas_set_font(utest_fixture->c, 100, face));
    const WinGdiCell cell = win_gdi_canvas_cell(utest_fixture->c);

    uint16_t probe[64];
    for (int i = 0; i < 64; i++) probe[i] = L'M';
    SIZE sz = { 0, 0 };
    ASSERT_TRUE(GetTextExtentPoint32W(d->hdc, (LPCWSTR)probe, 64, &sz));
    TEXTMETRICW tm;
    memset(&tm, 0, sizeof tm);
    ASSERT_TRUE(GetTextMetricsW(d->hdc, &tm));
    ASSERT_EQ((int)((sz.cx + 32) / 64), cell.cell_w);
    ASSERT_EQ((int)(tm.tmHeight + tm.tmExternalLeading), cell.line_h);
    ASSERT_EQ((int)tm.tmAscent, cell.ascent);
    ASSERT_TRUE(cell.cell_w > 0 && cell.line_h >= cell.ascent
                && cell.ascent > 0);
    /* a TrueType monospace face: GDI sets TMPF_FIXED_PITCH for
     * proportional fonts */
    ASSERT_EQ(0, (int)(tm.tmPitchAndFamily & TMPF_FIXED_PITCH));
    ASSERT_TRUE((tm.tmPitchAndFamily & TMPF_TRUETYPE) != 0);
    ASSERT_TRUE(face[0] != 0);
    printf("gdi canvas: face %ls cell %dx%d ascent %d\n",
           face, cell.cell_w, cell.line_h, cell.ascent);
}

/* The no-printer fallback measures a 600 dpi nominal page on a memory
 * DC: the cell must be scaled to the page dpi, not to the DC's. */
UTEST(Canvas, page_dpi_scales_the_cell)
{
    LIVE_ZERO();
    Dib d;
    ASSERT_TRUE(dib_open(&d, 64, 64));
    const int dpi = GetDeviceCaps(d.hdc, LOGPIXELSY);
    WinGdiCanvas *plain = font_canvas(&d);
    ASSERT_TRUE(plain != NULL);
    const WinGdiCanvasOpts opts = { 600, 600, 0, 0 };
    WinGdiCanvas *page = win_gdi_canvas_create(d.hdc, &opts);
    ASSERT_TRUE(page != NULL);
    ASSERT_TRUE(win_gdi_canvas_set_font(page, 100, NULL));
    const WinGdiCell a = win_gdi_canvas_cell(plain);
    const WinGdiCell b = win_gdi_canvas_cell(page);
    const double scale = 600.0 / (double)dpi;
    ASSERT_TRUE(b.cell_w > a.cell_w);
    ASSERT_TRUE(b.line_h > a.line_h);
    ASSERT_TRUE((double)b.line_h >= scale * (double)a.line_h * 0.8);
    ASSERT_TRUE((double)b.line_h <= scale * (double)a.line_h * 1.2);
    win_gdi_canvas_destroy(page);
    win_gdi_canvas_destroy(plain);
    dib_close(&d);
    LIVE_ZERO();
}

UTEST_F(CanvasFx, fill_rects_and_frame)
{
    Dib *d = &utest_fixture->dib;
    WinGdiCanvas *c = utest_fixture->c;
    const COLORREF red = RGB(200, 10, 20), blue = RGB(10, 20, 200),
                   black = RGB(0, 0, 0), white = RGB(255, 255, 255);
    win_gdi_canvas_fill_rect(c, 2, 3, 10, 6, red);
    win_gdi_canvas_fill_rect(c, 20, 3, 10, 6, blue);
    /* frame around the bitmap */
    win_gdi_canvas_fill_rect(c, 0, 0, 64, 1, black);
    win_gdi_canvas_fill_rect(c, 0, 63, 64, 1, black);
    win_gdi_canvas_fill_rect(c, 0, 0, 1, 64, black);
    win_gdi_canvas_fill_rect(c, 63, 0, 1, 64, black);
    /* an empty rect paints nothing */
    win_gdi_canvas_fill_rect(c, 40, 40, 0, 8, black);
    win_gdi_canvas_fill_rect(c, 40, 40, 8, 0, black);
    win_gdi_canvas_fill_rect(c, 40, 40, -3, 8, black);

    ASSERT_TRUE(px_is(d, 2, 3, red));      /* inclusive top left      */
    ASSERT_TRUE(px_is(d, 11, 8, red));     /* inclusive bottom right */
    ASSERT_TRUE(px_is(d, 12, 3, white));   /* right edge exclusive    */
    ASSERT_TRUE(px_is(d, 2, 9, white));    /* bottom edge exclusive   */
    ASSERT_TRUE(px_is(d, 25, 5, blue));
    ASSERT_TRUE(px_is(d, 15, 5, white));   /* the gap keeps the paper */

    ASSERT_TRUE(px_is(d, 0, 0, black));
    ASSERT_TRUE(px_is(d, 63, 0, black));
    ASSERT_TRUE(px_is(d, 0, 63, black));
    ASSERT_TRUE(px_is(d, 63, 63, black));
    ASSERT_TRUE(px_is(d, 32, 0, black));
    ASSERT_TRUE(px_is(d, 63, 32, black));
    ASSERT_TRUE(px_is(d, 1, 1, white));
    ASSERT_TRUE(px_is(d, 44, 44, white));
}

UTEST_F(CanvasFx, brush_cache)
{
    WinGdiCanvas *c = utest_fixture->c;
    const COLORREF red = RGB(200, 0, 0), blue = RGB(0, 0, 200),
                   green = RGB(0, 200, 0);
    ASSERT_TRUE(win_gdi_canvas_debug_brush(c, red) == NULL);
    win_gdi_canvas_fill_rect(c, 0, 0, 4, 4, red);
    const HBRUSH red_brush = win_gdi_canvas_debug_brush(c, red);
    ASSERT_TRUE(red_brush != NULL);
    win_gdi_canvas_fill_rect(c, 8, 0, 4, 4, blue);
    win_gdi_canvas_fill_rect(c, 16, 0, 4, 4, red);
    /* the same color is the same brush, whatever came in between */
    ASSERT_TRUE(win_gdi_canvas_debug_brush(c, red) == red_brush);
    ASSERT_TRUE(win_gdi_canvas_debug_brush(c, green) == NULL);

    /* the cache holds 16 colors; the oldest leaves first and the live
     * counter follows it */
    for (int i = 0; i < 17; i++)
        win_gdi_canvas_fill_rect(c, 0, 0, 1, 1, RGB(1, 2, (BYTE)(i + 1)));
    ASSERT_TRUE(win_gdi_canvas_debug_brush(c, red) == NULL);
    int fonts = 0, brushes = 0;
    win_gdi_canvas_debug_live(&fonts, &brushes);
    ASSERT_EQ(1, fonts);
    ASSERT_EQ(16, brushes);
}

UTEST(Canvas, forced_cell_is_taken_as_is)
{
    LIVE_ZERO();
    Dib d;
    ASSERT_TRUE(dib_open(&d, 32, 32));
    WinGdiCanvasOpts o = { 0, 0, 37, 51 };
    WinGdiCanvas *c = win_gdi_canvas_create(d.hdc, &o);
    ASSERT_TRUE(c != NULL);
    ASSERT_TRUE(win_gdi_canvas_set_font(c, 100, NULL));
    const WinGdiCell cell = win_gdi_canvas_cell(c);
    TEXTMETRICW tm;
    memset(&tm, 0, sizeof tm);
    ASSERT_TRUE(GetTextMetricsW(d.hdc, &tm));
    ASSERT_EQ(37, cell.cell_w);
    ASSERT_EQ(51, cell.line_h);
    ASSERT_EQ((int)tm.tmAscent, cell.ascent);   /* the ascent stays the font's */
    win_gdi_canvas_destroy(c);
    dib_close(&d);
    LIVE_ZERO();
}

/* Cluster units share one origin: a combining mark lands on its base,
 * a non-BMP cluster prints the box the sanitizer puts in. */
UTEST(Canvas, cluster_units_share_one_origin)
{
    LIVE_ZERO();
    Dib d;
    ASSERT_TRUE(dib_open(&d, 160, 64));
    WinGdiCanvas *c = font_canvas(&d);
    ASSERT_TRUE(c != NULL);
    const COLORREF black = RGB(0, 0, 0);

    const uint16_t e[] = { 0x65 };
    const uint16_t one[] = { 1 };
    win_gdi_canvas_draw_run(c, 8, 8, e, 1, one, black);
    const Box base = ink_box(&d, 0, 0, d.w, d.h);
    ASSERT_TRUE(base.count > 0);

    dib_clear(&d);
    const uint16_t acc[] = { 0x65, 0x0301 };
    const uint16_t acc_adv[] = { 0, 1 };
    win_gdi_canvas_draw_run(c, 8, 8, acc, 2, acc_adv, black);
    const Box with_accent = ink_box(&d, 0, 0, d.w, d.h);
    ASSERT_TRUE(with_accent.count > base.count);   /* the accent adds ink */
    ASSERT_TRUE(within(with_accent.x0, base.x0, 1));   /* over, not beside */
    ASSERT_TRUE(with_accent.y0 <= base.y0);            /* and above */
    ASSERT_TRUE(with_accent.x1 <= base.x1 + 1);

    const uint16_t box[] = { 0x25A1 };
    const uint16_t two[] = { 2 };
    dib_clear(&d);
    win_gdi_canvas_draw_run(c, 8, 8, box, 1, two, black);
    const Box ref = ink_box(&d, 0, 0, d.w, d.h);
    dib_clear(&d);
    const uint16_t rocket[] = { 0xD83D, 0xDE80 };
    const uint16_t rocket_adv[] = { 0, 2 };
    win_gdi_canvas_draw_run(c, 8, 8, rocket, 2, rocket_adv, black);
    const Box got = ink_box(&d, 0, 0, d.w, d.h);
    ASSERT_TRUE(ref.count > 0);
    ASSERT_TRUE(within(got.x0, ref.x0, 1));
    ASSERT_TRUE(within(got.x1, ref.x1, 1));
    ASSERT_EQ(ref.y0, got.y0);
    ASSERT_EQ(ref.y1, got.y1);

    win_gdi_canvas_destroy(c);
    dib_close(&d);
    LIVE_ZERO();
}

enum { kCols = 110, kPad = 4 };

/* One glyph alone gives the ink offset inside a cell; a run of kCols of
 * them goes through a canvas built with opts. loose is the same run
 * drawn without lpDx: the natural advance next to the cell grid. */
typedef struct {
    int cw, lh;               /* cell of the run canvas                   */
    int gx0, gx1, gy0, gy1;   /* ink offset of one glyph in its cell      */
    Box grid, loose;          /* ink of the lpDx run, then of the control */
    bool aligned;             /* every glyph at its cell origin           */
} GridRun;

static GridRun grid_run(const WinGdiCanvasOpts *opts)
{
    GridRun r;
    memset(&r, 0, sizeof r);
    const COLORREF black = RGB(0, 0, 0);
    const uint16_t glyph[] = { L'H' };
    const uint16_t one_adv[] = { 1 };

    Dib ref;
    if (!dib_open(&ref, 128, 64)) return r;
    WinGdiCanvas *c = font_canvas(&ref);
    if (!c) {
        dib_close(&ref);
        return r;
    }
    const WinGdiCell own = win_gdi_canvas_cell(c);
    win_gdi_canvas_draw_run(c, kPad, kPad, glyph, 1, one_adv, black);
    const Box g = ink_box(&ref, 0, 0, ref.w, ref.h);
    win_gdi_canvas_destroy(c);
    dib_close(&ref);
    if (!g.count) return r;
    r.gx0 = g.x0 - kPad;
    r.gx1 = g.x1 - kPad;
    r.gy0 = g.y0 - kPad;
    r.gy1 = g.y1 - kPad;

    Dib run;
    /* four pixels of slack a column: a forced cell may exceed the
     * measured one */
    if (!dib_open(&run, kCols * (own.cell_w + 4) + 2 * kPad,
                  own.line_h + 2 * kPad))
        return r;
    c = win_gdi_canvas_create(run.hdc, opts);
    if (!c || !win_gdi_canvas_set_font(c, 100, NULL)) {
        win_gdi_canvas_destroy(c);
        dib_close(&run);
        return r;
    }
    win_gdi_canvas_begin_page(c);
    r.cw = win_gdi_canvas_cell(c).cell_w;
    r.lh = win_gdi_canvas_cell(c).line_h;

    static uint16_t text[kCols], adv[kCols];
    for (int i = 0; i < kCols; i++) {
        text[i] = L'H';
        adv[i] = 1;
    }
    win_gdi_canvas_draw_run(c, kPad, kPad, text, kCols, adv, black);
    r.grid = ink_box(&run, 0, 0, run.w, run.h);
    /* the whole run: first glyph at its origin, ink ending inside the
     * kCols cells, top aligned, nothing outside the line band */
    r.aligned = r.grid.count > 0
        && within(r.grid.x0, kPad + r.gx0, 1)
        && r.grid.x1 <= kPad + kCols * r.cw
        && within(r.grid.x1, kPad + (kCols - 1) * r.cw + r.gx1, 1)
        && r.grid.y0 == kPad + r.gy0 && r.grid.y1 == kPad + r.gy1
        && r.gy0 >= 0 && r.gy1 <= r.lh;
    /* the cell-wide window at every glyph's ink offset: the glyph, and
     * only the glyph */
    for (int k = 0; k < kCols && r.aligned; k++) {
        const int origin = kPad + k * r.cw;
        const Box b = ink_box(&run, origin + r.gx0 - 1, 0,
                              origin + r.gx0 - 1 + r.cw, run.h);
        r.aligned = b.count > 0
            && within(b.x0, origin + r.gx0, 1)
            && within(b.x1, origin + r.gx1, 1)
            && b.y0 == kPad + r.gy0 && b.y1 == kPad + r.gy1;
    }

    dib_clear(&run);
    ExtTextOutW(run.hdc, kPad, kPad, 0, NULL, text, kCols, NULL);
    r.loose = ink_box(&run, 0, 0, run.w, run.h);
    win_gdi_canvas_destroy(c);
    dib_close(&run);
    return r;
}

/* lpDx puts every glyph on the measured cell grid: each at
 * k * cell_w plus the single glyph's ink offset, the ink ending inside
 * the 110th cell. */
UTEST(Canvas, run_grid_no_drift)
{
    LIVE_ZERO();
    const GridRun r = grid_run(NULL);
    ASSERT_TRUE(r.grid.count > 0);
    ASSERT_TRUE(r.cw >= 4 && r.lh > r.cw);
    ASSERT_TRUE(r.aligned);
    /* On a memory DC GDI rounds each glyph advance to whole pixels, so
     * the natural run may sit on the very grid; where it leaves it, the
     * alignment check above is able to tell. */
    const int drift = r.loose.x1 - r.grid.x1;
    if (drift >= 2 || drift <= -2)
        ASSERT_FALSE(within(r.loose.x1, kPad + (kCols - 1) * r.cw + r.gx1, 1));
    printf("gdi canvas: cell %dx%d, %d columns on the grid; without lpDx "
           "the run drifts %d px\n", r.cw, r.lh, kCols, drift);
}

/* The preview draws with the printer cell forced onto a screen DC: the
 * run must follow that cell, not the font's own advance. */
UTEST(Canvas, forced_cell_holds_the_grid)
{
    LIVE_ZERO();
    const GridRun own = grid_run(NULL);
    ASSERT_TRUE(own.grid.count > 0);
    WinGdiCanvasOpts o = { 0, 0, own.cw + 3, own.lh };
    const GridRun r = grid_run(&o);
    ASSERT_EQ(own.cw + 3, r.cw);
    ASSERT_EQ(own.lh, r.lh);
    ASSERT_TRUE(r.aligned);
    /* teeth: the natural advance cannot land on the forced grid */
    const int drift = r.loose.x1 - r.grid.x1;
    ASSERT_TRUE(drift >= 2 || drift <= -2);
}

/* A run over the ExtTextOutW limit splits at a cluster end: the call
 * before the limit stops short of the cluster that straddles it. */
UTEST(Canvas, long_run_splits_at_cluster_ends)
{
    LIVE_ZERO();
    enum { kLimit = 8192, kUnits = 8194 };
    Dib d;
    ASSERT_TRUE(dib_open(&d, 64, 64));   /* clipped: only the call pattern matters */
    WinGdiCanvas *c = font_canvas(&d);
    ASSERT_TRUE(c != NULL);
    static uint16_t text[kUnits], adv[kUnits];
    for (int i = 0; i < kLimit - 1; i++) {
        text[i] = L'a';
        adv[i] = 1;
    }
    /* one cluster straddles the limit: e + two combining marks */
    text[kLimit - 1] = L'e';  adv[kLimit - 1] = 0;
    text[kLimit] = 0x0301;    adv[kLimit] = 0;
    text[kLimit + 1] = 0x0300; adv[kLimit + 1] = 1;
    win_gdi_canvas_draw_run(c, 0, 0, text, kUnits, adv, RGB(0, 0, 0));
    ASSERT_EQ(2u, win_gdi_canvas_debug_textout_calls(c));
    ASSERT_EQ(3u, win_gdi_canvas_debug_last_textout_len(c));
    /* a short run is one call */
    win_gdi_canvas_draw_run(c, 0, 0, text, 10, adv, RGB(0, 0, 0));
    ASSERT_EQ(3u, win_gdi_canvas_debug_textout_calls(c));
    ASSERT_EQ(10u, win_gdi_canvas_debug_last_textout_len(c));
    win_gdi_canvas_destroy(c);
    dib_close(&d);
    LIVE_ZERO();
}

UTEST(Canvas, null_arguments_are_noops)
{
    LIVE_ZERO();
    ASSERT_TRUE(win_gdi_canvas_create(NULL, NULL) == NULL);
    win_gdi_canvas_destroy(NULL);
    win_gdi_canvas_begin_page(NULL);
    win_gdi_canvas_fill_rect(NULL, 0, 0, 1, 1, RGB(0, 0, 0));
    win_gdi_canvas_draw_run(NULL, 0, 0, NULL, 0, NULL, RGB(0, 0, 0));
    ASSERT_FALSE(win_gdi_canvas_set_font(NULL, 100, NULL));
    ASSERT_EQ(0, win_gdi_canvas_cell(NULL).cell_w);
    ASSERT_EQ(0u, win_gdi_canvas_debug_textout_calls(NULL));
    ASSERT_EQ(0u, win_gdi_canvas_debug_last_textout_len(NULL));
    ASSERT_TRUE(win_gdi_canvas_debug_brush(NULL, RGB(0, 0, 0)) == NULL);

    Dib d;
    ASSERT_TRUE(dib_open(&d, 16, 16));
    WinGdiCanvas *c = win_gdi_canvas_create(d.hdc, NULL);
    ASSERT_TRUE(c != NULL);
    WCHAR face[LF_FACESIZE] = L"x";
    ASSERT_FALSE(win_gdi_canvas_set_font(c, 0, face));
    ASSERT_EQ(0, face[0]);                      /* cleared on failure */
    /* drawing before a font is set does nothing */
    const uint16_t t[] = { L'a' }, a[] = { 1 };
    win_gdi_canvas_draw_run(c, 0, 0, t, 1, a, RGB(0, 0, 0));
    ASSERT_EQ(0u, win_gdi_canvas_debug_textout_calls(c));
    win_gdi_canvas_destroy(c);
    dib_close(&d);
    LIVE_ZERO();
}

/* Soft check only: the process-wide count may move with GDI's own
 * caches; the canvas counters above are the strict ones. */
UTEST(Canvas, gdi_objects_returned)
{
    const DWORD before = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    Dib d;
    ASSERT_TRUE(dib_open(&d, 64, 64));
    WinGdiCanvas *c = font_canvas(&d);
    ASSERT_TRUE(c != NULL);
    for (int i = 0; i < 20; i++)
        win_gdi_canvas_fill_rect(c, 0, 0, 4, 4, RGB((BYTE)i, 0, 0));
    win_gdi_canvas_destroy(c);
    dib_close(&d);
    const DWORD after = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    printf("gdi canvas: process GDI objects %lu -> %lu\n",
           (unsigned long)before, (unsigned long)after);
    LIVE_ZERO();
}

/* ── page geometry ─────────────────────────────────────────────────── */

UTEST(Geom, FromCapsAppliesTheProbeRules)
{
    /* a PDF writer: the whole sheet is printable, no margins */
    WinGdiPageGeom caps = { 600, 600, 5100, 6600, 0, 0, 5100, 6600 };
    WinGdiPageGeom g;
    ASSERT_TRUE(win_gdi_geom_from_caps(&caps, &g));
    ASSERT_EQ(600, g.dpi_x);
    ASSERT_EQ(5100, g.area_w);
    ASSERT_EQ(5100, g.phys_w);
    ASSERT_EQ(0, g.off_x);

    /* a negative offset reads as none */
    caps.off_x = -20;
    caps.off_y = -5;
    ASSERT_TRUE(win_gdi_geom_from_caps(&caps, &g));
    ASSERT_EQ(0, g.off_x);
    ASSERT_EQ(0, g.off_y);
    ASSERT_EQ(5100, g.phys_w);

    /* an unknown sheet is the printable area plus both margins */
    WinGdiPageGeom unknown = { 600, 600, 0, -1, 100, 80, 4761, 6816 };
    ASSERT_TRUE(win_gdi_geom_from_caps(&unknown, &g));
    ASSERT_EQ(4961, g.phys_w);
    ASSERT_EQ(6976, g.phys_h);

    /* a sheet too small for its printable area grows to hold it */
    WinGdiPageGeom tight = { 600, 600, 4000, 5000, 100, 80, 4761, 6816 };
    ASSERT_TRUE(win_gdi_geom_from_caps(&tight, &g));
    ASSERT_EQ(4861, g.phys_w);
    ASSERT_EQ(6896, g.phys_h);

    /* in place: the caps become the geometry */
    WinGdiPageGeom alias = { 600, 600, -1, 0, -3, 40, 1000, 2000 };
    ASSERT_TRUE(win_gdi_geom_from_caps(&alias, &alias));
    ASSERT_EQ(1000, alias.phys_w);
    ASSERT_EQ(2080, alias.phys_h);
    ASSERT_EQ(0, alias.off_x);
}

UTEST(Geom, InvalidCapsAreRejectedAndLeftAlone)
{
    WinGdiPageGeom g = { 1, 2, 3, 4, 5, 6, 7, 8 };
    WinGdiPageGeom bad = { 600, 600, 5100, 6600, 0, 0, 5100, 6600 };
    bad.dpi_x = 0;
    ASSERT_FALSE(win_gdi_geom_from_caps(&bad, &g));
    bad.dpi_x = 600;
    bad.area_h = 0;
    ASSERT_FALSE(win_gdi_geom_from_caps(&bad, &g));
    ASSERT_FALSE(win_gdi_geom_from_caps(NULL, &g));
    ASSERT_FALSE(win_gdi_geom_from_caps(&bad, NULL));
    ASSERT_EQ(8, g.area_h);                     /* untouched */
    ASSERT_FALSE(win_gdi_geom_from_hdc(NULL, &g));
}

UTEST(Geom, PortraitAndLandscapeSheets)
{
    WinGdiPageGeom a4 = { 600, 600, 4961, 7016, 100, 100, 4761, 6816 };
    WinGdiPageGeom letter = { 600, 600, 6600, 5100, 0, 0, 6600, 5100 };
    WinGdiPageGeom g;
    ASSERT_TRUE(win_gdi_geom_from_caps(&a4, &g));
    ASSERT_TRUE(g.area_h > g.area_w);
    ASSERT_TRUE(g.phys_w >= g.area_w + g.off_x);
    ASSERT_TRUE(g.phys_h >= g.area_h + g.off_y);
    ASSERT_TRUE(win_gdi_geom_from_caps(&letter, &g));
    ASSERT_TRUE(g.area_w > g.area_h);

    WinGdiPageGeom d;
    win_gdi_geom_default(&d);
    ASSERT_EQ(600, d.dpi_x);
    ASSERT_TRUE(d.area_h > d.area_w);
    ASSERT_TRUE(win_gdi_geom_from_caps(&d, &g));
    ASSERT_EQ(d.area_w, g.area_w);      /* the default is normalized already */
    ASSERT_EQ(d.phys_h, g.phys_h);
}

/* A memory DC reports its device: the screen metrics, whatever bitmap
 * is selected. The wrapper reads them raw and normalizes like
 * win_gdi_geom_from_caps. */
UTEST(Geom, FromHdcReadsTheDeviceCaps)
{
    HDC hdc = CreateCompatibleDC(NULL);
    ASSERT_TRUE(hdc != NULL);
    WinGdiPageGeom g = { 0, 0, 0, 0, 0, 0, 0, 0 };
    ASSERT_TRUE(win_gdi_geom_from_hdc(hdc, &g));
    ASSERT_EQ(GetDeviceCaps(hdc, LOGPIXELSX), g.dpi_x);
    ASSERT_EQ(GetDeviceCaps(hdc, LOGPIXELSY), g.dpi_y);
    ASSERT_EQ(GetDeviceCaps(hdc, HORZRES), g.area_w);
    ASSERT_EQ(GetDeviceCaps(hdc, VERTRES), g.area_h);
    ASSERT_TRUE(g.off_x >= 0 && g.off_y >= 0);
    ASSERT_TRUE(g.phys_w >= g.area_w && g.phys_h >= g.area_h);
    ASSERT_FALSE(win_gdi_geom_from_hdc(NULL, &g));
    DeleteDC(hdc);
}

UTEST(Geom, SetupFitsGridAndReservesTheFooter)
{
    /* Letter at 600 dpi with the cell of the print probe, 46 x 97 */
    const WinGdiPageGeom page = { 600, 600, 5100, 6600, 0, 0, 5100, 6600 };
    const WinGdiCell cell = { 46, 97, 76 };
    WinGdiPageSetup s;
    ASSERT_TRUE(win_gdi_page_setup(&page, cell, 4u, win_gdi_margins_none(),
                                   &s));
    ASSERT_EQ(0, s.inset_x);
    ASSERT_EQ(0, s.inset_y);
    ASSERT_EQ(50, s.footer_gap);          /* 8 DIP at 600 dpi */
    ASSERT_EQ(110u, s.grid.columns);      /* the probe's grid */
    ASSERT_EQ(66u, s.grid.rows_per_page);
    ASSERT_EQ(4u, s.grid.tab_size);
    ASSERT_EQ(46, s.cell.cell_w);
    ASSERT_EQ(76, s.cell.ascent);
    ASSERT_EQ(5100, s.page.area_w);
    /* the body, its footer line and the gap fit; one row more does not */
    const int body = (int)s.grid.rows_per_page * cell.line_h;
    ASSERT_TRUE(body + cell.line_h + s.footer_gap <= page.area_h);
    ASSERT_TRUE(body + cell.line_h + s.footer_gap + cell.line_h
                > page.area_h);
}

UTEST(Geom, SetupAppliesMargins)
{
    const WinGdiPageGeom page = { 600, 600, 5100, 6600, 0, 0, 5100, 6600 };
    const WinGdiCell cell = { 46, 97, 76 };
    const WinGdiMargins margins = { 20, 15 };
    WinGdiPageSetup s;
    ASSERT_TRUE(win_gdi_page_setup(&page, cell, 4u, margins, &s));
    /* 20 mm = 472.4 px, 15 mm = 354.3 px at 600 dpi, rounded */
    ASSERT_EQ(472, s.inset_x);
    ASSERT_EQ(354, s.inset_y);
    ASSERT_EQ(90u, s.grid.columns);        /* (5100 - 944) / 46 */
    ASSERT_EQ(59u, s.grid.rows_per_page);  /* (6600-708-97-50)/97 */
    ASSERT_EQ(50, s.footer_gap);
    ASSERT_EQ(5100, s.page.area_w);        /* the printable area is intact */
    ASSERT_EQ(6600, s.page.area_h);
}

UTEST(Geom, MarginsClampToOneCell)
{
    /* a 60 x 250 px area cannot hold 50 mm of margins */
    const WinGdiPageGeom page = { 600, 600, 60, 250, 0, 0, 60, 250 };
    const WinGdiCell cell = { 46, 97, 76 };
    const WinGdiMargins margins = { 50, 50 };
    WinGdiPageSetup s;
    ASSERT_TRUE(win_gdi_page_setup(&page, cell, 4u, margins, &s));
    ASSERT_EQ((60 - 46) / 2, s.inset_x);
    ASSERT_EQ((250 - 2 * 97 - 50) / 2, s.inset_y);
    ASSERT_EQ(1u, s.grid.columns);
    ASSERT_EQ(1u, s.grid.rows_per_page);
}

UTEST(Geom, SetupRejectsUnusableInput)
{
    const WinGdiPageGeom page = { 600, 600, 5100, 6600, 0, 0, 5100, 6600 };
    const WinGdiCell cell = { 46, 97, 76 };
    const WinGdiMargins none = win_gdi_margins_none();
    WinGdiPageSetup s;
    ASSERT_FALSE(win_gdi_page_setup(&page, cell, 0u, none, &s));
    ASSERT_FALSE(win_gdi_page_setup(&page, (WinGdiCell){ 0, 97, 76 }, 4u,
                                    none, &s));
    ASSERT_FALSE(win_gdi_page_setup(&page, (WinGdiCell){ 46, 0, 76 }, 4u,
                                    none, &s));
    ASSERT_FALSE(win_gdi_page_setup(NULL, cell, 4u, none, &s));
    ASSERT_FALSE(win_gdi_page_setup(&page, cell, 4u, none, NULL));
    WinGdiPageGeom bad = page;
    bad.area_w = 0;
    ASSERT_FALSE(win_gdi_page_setup(&bad, cell, 4u, none, &s));
}

/* The geometry key after the print dialog: a new printer, cell or user
 * margin asks for a new layout; the document's tab size does not. */
UTEST(Geom, KeyChangedOnlyByPrinterCellOrMargins)
{
    const WinGdiPageGeom page = { 600, 600, 5100, 6600, 0, 0, 5100, 6600 };
    const WinGdiCell cell = { 46, 97, 76 };
    const WinGdiMargins none = win_gdi_margins_none();
    WinGdiPageSetup a, b;
    ASSERT_TRUE(win_gdi_page_setup(&page, cell, 4u, none, &a));
    ASSERT_TRUE(win_gdi_page_setup(&page, cell, 4u, none, &b));
    ASSERT_FALSE(win_gdi_page_setup_changed(&a, &b));   /* the same printer */
    ASSERT_FALSE(win_gdi_page_setup_changed(&a, &a));
    ASSERT_TRUE(win_gdi_page_setup(&page, cell, 8u, none, &b));
    ASSERT_FALSE(win_gdi_page_setup_changed(&a, &b));   /* the tab size is the document's */

    WinGdiPageGeom other = page;
    other.dpi_y = 300;                                  /* another resolution */
    ASSERT_TRUE(win_gdi_page_setup(&other, cell, 4u, none, &b));
    ASSERT_TRUE(win_gdi_page_setup_changed(&a, &b));
    other = page;
    other.area_w -= 1;                                  /* another printable area */
    ASSERT_TRUE(win_gdi_page_setup(&other, cell, 4u, none, &b));
    ASSERT_TRUE(win_gdi_page_setup_changed(&a, &b));
    other = page;
    other.phys_w += 1;                                  /* another sheet */
    ASSERT_TRUE(win_gdi_page_setup(&other, cell, 4u, none, &b));
    ASSERT_TRUE(win_gdi_page_setup_changed(&a, &b));
    other = page;
    other.off_x = 12;                                   /* another margin */
    ASSERT_TRUE(win_gdi_page_setup(&other, cell, 4u, none, &b));
    ASSERT_TRUE(win_gdi_page_setup_changed(&a, &b));
    ASSERT_TRUE(win_gdi_page_setup(&page, (WinGdiCell){ 46, 98, 76 }, 4u,
                                   none, &b));
    ASSERT_TRUE(win_gdi_page_setup_changed(&a, &b));    /* another line height */
    ASSERT_TRUE(win_gdi_page_setup(&page, (WinGdiCell){ 46, 97, 75 }, 4u,
                                   none, &b));
    ASSERT_TRUE(win_gdi_page_setup_changed(&a, &b));    /* another ascent */

    const WinGdiMargins user = { 10, 10 };
    ASSERT_TRUE(win_gdi_page_setup(&page, cell, 4u, user, &b));
    ASSERT_TRUE(win_gdi_page_setup_changed(&a, &b));    /* user margins */
    WinGdiPageSetup c;
    ASSERT_TRUE(win_gdi_page_setup(&page, cell, 4u, user, &c));
    ASSERT_FALSE(win_gdi_page_setup_changed(&b, &c));

    ASSERT_TRUE(win_gdi_page_setup_changed(&a, NULL));
    ASSERT_FALSE(win_gdi_page_setup_changed(NULL, NULL));
}

/* Field text to a 0..50 mm value; empty or bad text keeps the fallback. */
UTEST(Margins, ParseAndClampTheFieldText)
{
    ASSERT_EQ(24, win_gdi_margin_mm_from_text(L"24", 20));
    ASSERT_EQ(7, win_gdi_margin_mm_from_text(L" 7 ", 20));
    ASSERT_EQ(0, win_gdi_margin_mm_from_text(L"0", 20));
    ASSERT_EQ(50, win_gdi_margin_mm_from_text(L"50", 20));
    ASSERT_EQ(50, win_gdi_margin_mm_from_text(L"51", 20));
    ASSERT_EQ(50, win_gdi_margin_mm_from_text(L"999999", 20));
    ASSERT_EQ(20, win_gdi_margin_mm_from_text(L"", 20));
    ASSERT_EQ(20, win_gdi_margin_mm_from_text(NULL, 20));
    ASSERT_EQ(20, win_gdi_margin_mm_from_text(L"abc", 20));
    ASSERT_EQ(20, win_gdi_margin_mm_from_text(L"12x", 20));
}

/* ── page painter ──────────────────────────────────────────────────── */

static BrdDoc *doc_from_text(FloPool *pool, const char *text)
{
    const size_t len = strlen(text);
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

static BrdPrintColors page_colors(void)
{
    BrdPrintColors c;
    c.ink = (BrdColor){ 0.0f, 0.0f, 0.0f, 1.0f };
    c.dim = (BrdColor){ 0.5f, 0.5f, 0.5f, 1.0f };
    c.footer = (BrdColor){ 0.0f, 0.0f, 0.0f, 1.0f };
    c.syntax = NULL;
    c.syntax_count = 0;
    return c;
}

typedef struct PageFx {
    Dib dib;
    WinGdiCanvas *canvas;
    WinGdiPagePainter *painter;
    FloPool *pool;
    BrdDoc *doc;
    BrdPrintLayout *layout;
    WinGdiPageSetup setup;
    BrdPrintColors colors;
} PageFx;

static bool measure_cell(WinGdiCell *cell, int *dpi)
{
    Dib d;
    if (!dib_open(&d, 64, 64)) return false;
    WinGdiCanvas *c = font_canvas(&d);
    *dpi = GetDeviceCaps(d.hdc, LOGPIXELSY);
    if (c) *cell = win_gdi_canvas_cell(c);
    win_gdi_canvas_destroy(c);
    dib_close(&d);
    return c != NULL && *dpi > 0 && cell->cell_w > 0 && cell->line_h > 0;
}

/* A page of w x h device units on a DIB, a layout of the document on
 * it. The lexer lang is attached to the document before the layout. */
static bool page_open_px_margins(PageFx *f, int w, int h, const char *text,
                                 BrdLang lang, WinGdiMargins margins)
{
    memset(f, 0, sizeof *f);
    f->pool = flo_pool_create(4, test_vmem_ops());
    f->painter = win_gdi_page_painter_create();
    if (!f->pool || !f->painter) return false;
    f->doc = doc_from_text(f->pool, text);
    if (!f->doc) return false;
    if (lang != BRD_LANG_NONE
        && brd_lex_attach_ex(f->doc, lang) != BRD_LEX_ATTACH_OK)
        return false;
    if (!dib_open(&f->dib, w, h)) return false;
    f->canvas = font_canvas(&f->dib);
    if (!f->canvas) return false;
    const int dpi = GetDeviceCaps(f->dib.hdc, LOGPIXELSY);
    const WinGdiPageGeom page = { dpi, dpi, w, h, 0, 0, w, h };
    if (dpi <= 0
        || !win_gdi_page_setup(&page, win_gdi_canvas_cell(f->canvas), 4u,
                               margins, &f->setup))
        return false;
    f->layout = brd_print_layout_create(f->doc, &f->setup.grid, NULL,
                                        test_vmem_ops());
    if (!f->layout) return false;
    f->colors = page_colors();
    return true;
}

static bool page_open_px(PageFx *f, int w, int h, const char *text,
                         BrdLang lang)
{
    return page_open_px_margins(f, w, h, text, lang,
                                win_gdi_margins_none());
}

/* A page of `columns` cells by `rows` body lines plus the footer band. */
static bool page_open(PageFx *f, int columns, int rows, const char *text,
                      BrdLang lang)
{
    WinGdiCell cell = { 0, 0, 0 };
    int dpi = 0;
    if (!measure_cell(&cell, &dpi)) return false;
    const int h = (rows + 1) * cell.line_h + (dpi * 8 + 48) / 96;
    if (!page_open_px(f, columns * cell.cell_w, h, text, lang))
        return false;
    return f->setup.cell.cell_w == cell.cell_w
        && f->setup.cell.line_h == cell.line_h;
}

static bool paint_page(PageFx *f, uint64_t page, bool mono, bool numbers,
                       const BrdPrintSpanStyle *spans, uint32_t count)
{
    BrdPrintStyle style = { !mono, numbers };
    return win_gdi_page_paint(f->painter, f->canvas, f->layout, page,
                              &f->setup, &style, &f->colors, spans, count);
}

/* The ASSERTs need the test scope, hence a macro. PAGE_FREE leaves the
 * live check to the caller: a test with two fixtures closes both first. */
#define PAGE_FREE(f)                                                         \
    do {                                                                     \
        brd_print_layout_destroy((f)->layout);                               \
        win_gdi_canvas_destroy((f)->canvas);                                 \
        win_gdi_page_painter_destroy((f)->painter);                          \
        if ((f)->dib.hdc) dib_close(&(f)->dib);                              \
        close_doc((f)->doc);                                                 \
        if ((f)->pool) {                                                     \
            size_t live_ = 0, bytes_ = 0;                                    \
            flo_live_state((f)->pool, &live_, &bytes_);                      \
            ASSERT_EQ(0u, (unsigned)live_);                                  \
            ASSERT_EQ(0u, (unsigned)bytes_);                                 \
            flo_pool_destroy((f)->pool);                                     \
        }                                                                    \
    } while (0)

#define PAGE_CLOSE(f)                                                        \
    do {                                                                     \
        PAGE_FREE(f);                                                        \
        LIVE_ZERO();                                                         \
    } while (0)

/* Pixels of rows [y0, y0 + height) that differ from a snapshot of the
 * same bitmap. */
static uint32_t diff_pixels(const Dib *d, const uint8_t *snap, int y0,
                            int height)
{
    uint32_t n = 0;
    for (int y = y0; y < y0 + height; y++) {
        const uint8_t *a = d->px + (size_t)y * (size_t)d->w * 4u;
        const uint8_t *b = snap + (size_t)y * (size_t)d->w * 4u;
        for (int x = 0; x < d->w; x++)
            if (a[x * 4] != b[x * 4] || a[x * 4 + 1] != b[x * 4 + 1]
                || a[x * 4 + 2] != b[x * 4 + 2])
                n++;
    }
    return n;
}

UTEST_F_SETUP(PageFx)
{
    LIVE_ZERO();
    ASSERT_TRUE(page_open(utest_fixture, 34, 6, "alpha\nbravo\n\ncharlie\ndelta",
                          BRD_LANG_NONE));
}

UTEST_F_TEARDOWN(PageFx)
{
    PAGE_CLOSE(utest_fixture);
}

/* Ink lies exactly on the rows that hold text, inside their line bands
 * and their cells; an empty line leaves its band blank. */
UTEST_F(PageFx, ink_bands_follow_layout_rows)
{
    PageFx *f = utest_fixture;
    const WinGdiCell cell = f->setup.cell;
    const BrdPrintGeom grid = brd_print_layout_geom(f->layout);
    ASSERT_EQ(34u, grid.columns);
    ASSERT_EQ(6u, grid.rows_per_page);
    ASSERT_TRUE(paint_page(f, 1, true, false, NULL, 0));
    uint32_t inked = 0;
    for (uint32_t index = 0; index < grid.rows_per_page; index++) {
        BrdWrapRow row;
        const bool have = brd_print_row_at(f->layout, 1, index, &row)
            && row.end_byte > row.start_byte;
        const int top = (int)index * cell.line_h;
        const Box b = ink_box(&f->dib, 0, top, f->dib.w, top + cell.line_h);
        if (!have) {
            ASSERT_EQ(0u, b.count);           /* the empty lines */
            continue;
        }
        ASSERT_TRUE(b.count > 0);
        ASSERT_TRUE(b.x0 < cell.cell_w);      /* the row starts at the origin */
        ASSERT_TRUE(b.x1 <= (int)(row.end_cell - row.start_cell) * cell.cell_w);
        inked++;
    }
    ASSERT_EQ(4u, inked);                     /* alpha bravo charlie delta */
    const Box below = ink_box(&f->dib, 0, 5 * cell.line_h, f->dib.w, f->dib.h);
    ASSERT_EQ(0u, below.count);               /* no page numbers in this paint */
}

/* The footer "N / M" sits in the last line band, right aligned, only
 * when page numbers are on; the body never reaches it. */
UTEST(Page, footer_right_aligned_and_optional)
{
    LIVE_ZERO();
    char text[256];
    size_t off = 0;
    for (int i = 0; i < 40; i++)
        off += (size_t)snprintf(text + off, sizeof text - off, "r%02d\n", i);
    PageFx f;
    ASSERT_TRUE(page_open(&f, 20, 3, text, BRD_LANG_NONE));   /* three rows a page */
    const WinGdiCell cell = f.setup.cell;
    const int cw = cell.cell_w, lh = cell.line_h;
    const int area_w = f.setup.page.area_w, area_h = f.setup.page.area_h;
    const uint64_t pages = brd_print_page_count(f.layout);
    ASSERT_EQ(3u, f.setup.grid.rows_per_page);
    ASSERT_EQ(14u, (unsigned)pages);
    const int foot_top = area_h - lh;

    for (uint64_t page = 1; page <= pages; page++) {
        /* "N / 14": the digits of N, space, slash, space, then 14 */
        const uint32_t units = (page >= 10 ? 2u : 1u) + 5u;
        const int start = area_w - (int)units * cw;

        dib_clear(&f.dib);
        ASSERT_TRUE(paint_page(&f, page, true, false, NULL, 0));
        /* no page numbers: everything under the body stays blank */
        ASSERT_TRUE(ink_box(&f.dib, 0, 0, f.dib.w, 3 * lh).count > 0);
        ASSERT_EQ(0u, ink_box(&f.dib, 0, 3 * lh, f.dib.w, f.dib.h).count);

        dib_clear(&f.dib);
        ASSERT_TRUE(paint_page(&f, page, true, true, NULL, 0));
        const Box body = ink_box(&f.dib, 0, 0, f.dib.w, 3 * lh);
        const Box gap = ink_box(&f.dib, 0, 3 * lh, f.dib.w, foot_top);
        const Box foot = ink_box(&f.dib, 0, foot_top, f.dib.w, f.dib.h);
        ASSERT_TRUE(body.count > 0);
        ASSERT_EQ(0u, gap.count);             /* the body never reaches the footer */
        ASSERT_TRUE(foot.count > 0);
        ASSERT_TRUE(foot.y0 >= foot_top);
        ASSERT_TRUE(foot.x1 <= area_w);       /* ends at the right edge */
        ASSERT_TRUE(foot.x1 > area_w - cw);
        ASSERT_TRUE(within(foot.x0, start, cw));
    }
    PAGE_CLOSE(&f);
}

/* The user margins move the body and the footer inside the printable
 * area: nothing is drawn in the margin, the first row starts at the
 * inset and the footer keeps the last line_h of the text area. */
UTEST(Page, margins_shift_the_body_and_footer)
{
    LIVE_ZERO();
    WinGdiCell cell = { 0, 0, 0 };
    int dpi = 0;
    ASSERT_TRUE(measure_cell(&cell, &dpi));
    const int gap = (dpi * 8 + 48) / 96;
    PageFx f;
    const WinGdiMargins margins = { 5, 5 };
    ASSERT_TRUE(page_open_px_margins(&f, 20 * cell.cell_w,
                                     8 * cell.line_h + gap,
                                     "alpha\nbravo\ncharlie\ndelta",
                                     BRD_LANG_NONE, margins));
    ASSERT_TRUE(f.setup.inset_x > 0);
    ASSERT_TRUE(f.setup.inset_y > 0);
    const int inset_x = f.setup.inset_x, inset_y = f.setup.inset_y;
    const int cw = cell.cell_w, lh = cell.line_h;
    const int text_w = f.setup.page.area_w - 2 * inset_x;
    const int text_h = f.setup.page.area_h - 2 * inset_y;

    dib_clear(&f.dib);
    ASSERT_TRUE(paint_page(&f, 1, true, true, NULL, 0));

    /* the margins stay blank on all four sides */
    ASSERT_EQ(0u, ink_box(&f.dib, 0, 0, f.dib.w, inset_y).count);
    ASSERT_EQ(0u, ink_box(&f.dib, 0, 0, inset_x, f.dib.h).count);
    ASSERT_EQ(0u, ink_box(&f.dib, inset_x + text_w, 0, f.dib.w,
                          f.dib.h).count);
    ASSERT_EQ(0u, ink_box(&f.dib, 0, inset_y + text_h, f.dib.w,
                          f.dib.h).count);

    /* the first body row starts at the inset */
    const Box first = ink_box(&f.dib, 0, inset_y, f.dib.w, inset_y + lh);
    ASSERT_TRUE(first.count > 0);
    ASSERT_TRUE(first.x0 >= inset_x);
    ASSERT_TRUE(first.x0 < inset_x + cw);

    /* the footer is right aligned to the text area, not the sheet */
    const Box foot = ink_box(&f.dib, 0, inset_y + text_h - lh, f.dib.w,
                             inset_y + text_h);
    ASSERT_TRUE(foot.count > 0);
    ASSERT_TRUE(foot.x1 <= inset_x + text_w);
    ASSERT_TRUE(foot.x1 > inset_x + text_w - cw);
    PAGE_CLOSE(&f);
}

/* Zero margins keep the old picture: the same setup and pixels. */
UTEST(Page, zero_margins_match_the_old_picture)
{
    LIVE_ZERO();
    PageFx a, b;
    ASSERT_TRUE(page_open(&a, 20, 3, "r0\nr1\nr2\nr3", BRD_LANG_NONE));
    ASSERT_TRUE(page_open_px_margins(&b, a.dib.w, a.dib.h,
                                     "r0\nr1\nr2\nr3", BRD_LANG_NONE,
                                     win_gdi_margins_none()));
    ASSERT_EQ(0, a.setup.inset_x);
    ASSERT_EQ(a.setup.grid.columns, b.setup.grid.columns);
    ASSERT_EQ(a.setup.grid.rows_per_page, b.setup.grid.rows_per_page);
    dib_clear(&a.dib);
    dib_clear(&b.dib);
    ASSERT_TRUE(paint_page(&a, 1, true, true, NULL, 0));
    ASSERT_TRUE(paint_page(&b, 1, true, true, NULL, 0));
    ASSERT_EQ(0, memcmp(a.dib.px, b.dib.px,
                        (size_t)a.dib.w * a.dib.h * 4u));
    PAGE_FREE(&a);
    PAGE_FREE(&b);
    LIVE_ZERO();
}

/* A footer wider than the text area is skipped, not drawn into a
 * margin: the last line_h stays blank. */
UTEST(Page, footer_skipped_when_wider_than_the_text_area)
{
    LIVE_ZERO();
    PageFx f;
    ASSERT_TRUE(page_open(&f, 3, 1, "x\n", BRD_LANG_NONE));
    ASSERT_EQ(3u, f.setup.grid.columns);
    ASSERT_EQ(1u, (unsigned)brd_print_page_count(f.layout));
    dib_clear(&f.dib);
    ASSERT_TRUE(paint_page(&f, 1, true, true, NULL, 0));
    const int top = f.setup.page.area_h - f.setup.cell.line_h;
    ASSERT_TRUE(ink_box(&f.dib, 0, 0, f.dib.w, top).count > 0);
    ASSERT_EQ(0u, ink_box(&f.dib, 0, top, f.dib.w, f.dib.h).count);
    PAGE_CLOSE(&f);
}

/* With syntax colors off the palette folds into ink;
 * a dim cluster takes the dim color in both modes. Images are compared
 * pixel by pixel, so antialiasing does not matter. */
UTEST(Page, syntax_colors_off_drops_syntax)
{
    LIVE_ZERO();
    PageFx f;
    ASSERT_TRUE(page_open(&f, 40, 4, "int a = 42; // k\nabc\xFF" "def\n",
                          BRD_LANG_CS));
    const int w = f.dib.w, h = f.dib.h, lh = f.setup.cell.line_h;
    BrdPrintSpanStyle *spans = NULL;
    uint32_t count = 0;
    ASSERT_EQ((int)BRD_PRINT_SPANS_OK,
              (int)brd_print_page_spans(f.layout, 1, &spans, &count));
    ASSERT_TRUE(spans != NULL && count > 0);

    BrdColor syn[2];
    syn[0] = (BrdColor){ 0.86f, 0.04f, 0.08f, 1.0f };      /* comment */
    syn[1] = (BrdColor){ 0.0f, 0.0f, 0.86f, 1.0f };
    f.colors.syntax = syn;
    f.colors.syntax_count = 2;

    const size_t bytes = (size_t)w * (size_t)h * 4u;
    uint8_t *color_img = (uint8_t *)malloc(bytes);
    uint8_t *mono_img = (uint8_t *)malloc(bytes);
    ASSERT_TRUE(color_img != NULL && mono_img != NULL);

    dib_clear(&f.dib);
    ASSERT_TRUE(paint_page(&f, 1, false, false, spans, count));
    memcpy(color_img, f.dib.px, bytes);
    dib_clear(&f.dib);
    ASSERT_TRUE(paint_page(&f, 1, true, false, spans, count));
    memcpy(mono_img, f.dib.px, bytes);
    ASSERT_TRUE(ink_box(&f.dib, 0, 0, w, h).count > 0);
    ASSERT_TRUE(diff_pixels(&f.dib, color_img, 0, h) > 0);  /* syntax got its color */

    BrdColor ink_syn[2];
    ink_syn[0] = f.colors.ink;
    ink_syn[1] = f.colors.ink;
    f.colors.syntax = ink_syn;
    dib_clear(&f.dib);
    ASSERT_TRUE(paint_page(&f, 1, false, false, spans, count));
    ASSERT_EQ(0u, diff_pixels(&f.dib, mono_img, 0, h));     /* the same picture */

    f.colors.dim = syn[0];                                   /* the escape is dim */
    dib_clear(&f.dib);
    ASSERT_TRUE(paint_page(&f, 1, true, false, spans, count));
    ASSERT_TRUE(diff_pixels(&f.dib, mono_img, lh, lh) > 0);
    ASSERT_EQ(0u, diff_pixels(&f.dib, mono_img, 0, lh));
    ASSERT_EQ(0u, diff_pixels(&f.dib, mono_img, 2 * lh, h - 2 * lh));

    free(color_img);
    free(mono_img);
    free(spans);
    PAGE_CLOSE(&f);
}

/* A wrapped row starts at the origin again and keeps inside its cells;
 * a tab is a blank run of its width. */
UTEST(Page, wrapped_rows_start_at_the_origin_and_tabs_are_blank)
{
    LIVE_ZERO();
    PageFx f;
    ASSERT_TRUE(page_open(&f, 34, 5,
                          "0123456789012345678901234567890123456789\na\tb\n",
                          BRD_LANG_NONE));
    const WinGdiCell cell = f.setup.cell;
    const int cw = cell.cell_w, lh = cell.line_h;
    ASSERT_TRUE(paint_page(&f, 1, true, false, NULL, 0));

    const Box second = ink_box(&f.dib, 0, lh, f.dib.w, 2 * lh);
    ASSERT_TRUE(second.count > 0);
    ASSERT_TRUE(second.x0 < cw);                 /* at the origin, not at cell 34 */
    ASSERT_TRUE(second.x1 <= 6 * cw + 1);        /* the wrapped "456789" */

    ASSERT_TRUE(ink_box(&f.dib, 0, 2 * lh, cw, 3 * lh).count > 0);              /* a */
    ASSERT_EQ(0u, ink_box(&f.dib, cw + 1, 2 * lh, 4 * cw - 1, 3 * lh).count);  /* the tab */
    ASSERT_TRUE(ink_box(&f.dib, 4 * cw - 1, 2 * lh, 5 * cw, 3 * lh).count > 0); /* b */
    PAGE_CLOSE(&f);
}

/* A non-BMP cluster keeps its cells and prints the sanitizer's box. */
UTEST(Page, non_bmp_cluster_prints_a_box_in_its_cells)
{
    LIVE_ZERO();
    PageFx f;
    ASSERT_TRUE(page_open(&f, 20, 3, "ab\xF0\x9F\x9A\x80" "cd\n", BRD_LANG_NONE));
    const int cw = f.setup.cell.cell_w, lh = f.setup.cell.line_h;
    BrdWrapRow row;
    ASSERT_TRUE(brd_print_row_at(f.layout, 1, 0, &row));
    ASSERT_EQ(6u, row.end_cell);                /* the rocket takes two cells */
    ASSERT_TRUE(paint_page(&f, 1, true, false, NULL, 0));
    const Box r = ink_box(&f.dib, 0, 0, f.dib.w, lh);
    ASSERT_TRUE(r.count > 0);
    ASSERT_TRUE(within(r.x1, 6 * cw, 2));       /* ink ends after "cd" */
    ASSERT_TRUE(ink_box(&f.dib, 2 * cw, 0, 4 * cw, lh).count > 0);   /* the box */
    PAGE_CLOSE(&f);
}

UTEST_F(PageFx, invalid_pages_and_foreign_cells_are_refused)
{
    PageFx *f = utest_fixture;
    const uint64_t pages = brd_print_page_count(f->layout);
    ASSERT_FALSE(paint_page(f, 0, true, true, NULL, 0));
    ASSERT_FALSE(paint_page(f, pages + 1, true, true, NULL, 0));
    ASSERT_EQ(0u, ink_box(&f->dib, 0, 0, f->dib.w, f->dib.h).count);
    f->setup.cell.cell_w += 1;                  /* not the canvas cell any more */
    ASSERT_FALSE(paint_page(f, 1, true, true, NULL, 0));
    ASSERT_EQ(0u, ink_box(&f->dib, 0, 0, f->dib.w, f->dib.h).count);
}

/* The cross-check document: a 16 unit line, six lines of 163 digits, a
 * 21 unit line. The layout wraps at word ends, so every long line is
 * one word: on a grid of at least 82 columns it is cut into two rows
 * and the page starts with 14 inked rows. */
#define CROSS_UNIT40 "0123456789012345678901234567890123456789"
#define CROSS_LONG_BODY CROSS_UNIT40 CROSS_UNIT40 CROSS_UNIT40 CROSS_UNIT40
enum {
    kCrossHead = sizeof("alpha beta gamma") - 1,
    kCrossLong = 3 + sizeof(CROSS_LONG_BODY) - 1,
    kCrossTail = sizeof("last line of the page") - 1,
    kCrossRows = 14
};

/* Units of row `index` of the cross-check document on a grid. */
static int cross_row_units(int index, uint32_t columns)
{
    if (index == 0) return kCrossHead;
    if (index == kCrossRows - 1) return kCrossTail;
    return index % 2 == 1 ? (int)columns : kCrossLong - (int)columns;
}

/* One document through both backends: the D2D page in DIPs and the GDI
 * page of the same size in pixels (96 dpi). The font engines round the
 * cell their own way, so the grids differ; the picture in cells must
 * not: every row is inked in its own line band, starts at the printable
 * origin, ends where its cells end, and nothing follows. Skips when no
 * D2D machine is available. */
UTEST(Page, cross_check_d2d)
{
    LIVE_ZERO();
    enum { kMargin = 50, kImgW = 694, kImgH = 1023 };
    char text[2048];
    size_t off = (size_t)snprintf(text, sizeof text, "alpha beta gamma\n");
    for (int i = 0; i < 6; i++)
        off += (size_t)snprintf(text + off, sizeof text - off,
                                "%03d" CROSS_LONG_BODY "\n", i);
    snprintf(text + off, sizeof text - off, "last line of the page\n");

    const HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED
                                      | COINIT_DISABLE_OLE1DDE);
    BrdPrintMachine *m = brd_print_machine_create();
    if (!m) {
        if (SUCCEEDED(co)) CoUninitialize();
        g_skip = true;
        UTEST_SKIP("D2D machine unavailable");
    }
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    BrdDoc *doc = doc_from_text(pool, text);
    ASSERT_TRUE(pool != NULL && doc != NULL);
    float cw2 = 0.0f, lh2 = 0.0f, asc2 = 0.0f;
    ASSERT_TRUE(brd_print_machine_set_font(m, 40.0f / 3.0f, &cw2, &lh2, &asc2));

    /* A4 in DIPs with 50 DIP margins, as the D2D path pages */
    const BrdPrintGeom g2 = brd_print_geom_fit(693.7, 1022.5, cw2, lh2,
                                               8.0, 4u);
    BrdPrintLayout *l2 = brd_print_layout_create(doc, &g2, NULL,
                                                 test_vmem_ops());
    ASSERT_TRUE(l2 != NULL);

    BrdPrintPage p;
    memset(&p, 0, sizeof p);
    p.img_l = 50.0f;
    p.img_t = 50.0f;
    p.img_r = 50.0f + 693.7f;
    p.img_b = 50.0f + 1022.5f;
    p.page_w = 794.0f;
    p.page_h = 1123.0f;
    p.style = (BrdPrintStyle){ false, false };
    p.colors = page_colors();
    BrdDCmdList *cmd = NULL;
    ASSERT_EQ((HRESULT)S_OK, brd_print_machine_paint_page(m, l2, 1, &p, &cmd));
    BrdPrintBitmap bmp;
    memset(&bmp, 0, sizeof bmp);
    ASSERT_EQ((HRESULT)S_OK,
              brd_print_machine_replay_page(m, cmd, p.page_w, p.page_h, 1,
                                            &bmp));
    ASSERT_TRUE(bmp.data != NULL);
    ASSERT_EQ(bmp.w * 4u, bmp.stride);
    Dib view = { NULL, NULL, NULL, bmp.data, (int)bmp.w, (int)bmp.h };

    PageFx f;
    ASSERT_TRUE(page_open_px(&f, kImgW, kImgH, text, BRD_LANG_NONE));
    ASSERT_TRUE(paint_page(&f, 1, true, false, NULL, 0));
    const WinGdiCell cell = f.setup.cell;
    const BrdPrintGeom g1 = f.setup.grid;
    ASSERT_TRUE(g1.columns > kCrossLong / 2 && g1.columns < kCrossLong);
    ASSERT_TRUE(g2.columns > kCrossLong / 2 && g2.columns < kCrossLong);
    ASSERT_LE(kCrossRows, (int)g1.rows_per_page);
    ASSERT_LE(kCrossRows, (int)g2.rows_per_page);

    for (int index = 0; index < kCrossRows; index++) {
        const int top1 = index * cell.line_h;
        const int top2 = (int)(index * lh2);
        const Box a = ink_box(&f.dib, 0, top1, f.dib.w, top1 + cell.line_h);
        const Box b = ink_box(&view, kMargin, kMargin + top2,
                              kMargin + kImgW, kMargin + top2 + (int)lh2);
        ASSERT_TRUE(a.count > 0 && b.count > 0);       /* the row is inked */
        ASSERT_LE(a.x0, 2);                            /* at the origin */
        ASSERT_LE(b.x0 - kMargin, 2);
        const int units1 = cross_row_units(index, g1.columns);
        const int units2 = cross_row_units(index, g2.columns);
        ASSERT_TRUE(within(a.x1, units1 * cell.cell_w, 2));
        ASSERT_TRUE(within(b.x1 - kMargin, (int)(units2 * cw2), 3));
        ASSERT_LE(abs((a.y0 - top1) - (b.y0 - kMargin - top2)), 2);
    }
    /* nothing else on the page */
    ASSERT_EQ(0u, ink_box(&f.dib, 0, kCrossRows * cell.line_h, f.dib.w,
                          f.dib.h).count);
    ASSERT_EQ(0u, ink_box(&view, kMargin, kMargin + (int)(kCrossRows * lh2),
                          kMargin + kImgW, kMargin + kImgH).count);
    printf("cross-check: D2D cell %.2fx%.2f grid %ux%u; GDI cell %dx%d grid "
           "%ux%u\n", cw2, lh2, (unsigned)g2.columns,
           (unsigned)g2.rows_per_page, cell.cell_w, cell.line_h,
           (unsigned)g1.columns, (unsigned)g1.rows_per_page);

    PAGE_CLOSE(&f);
    brd_print_bitmap_free(&bmp);
    brd_print_page_release(cmd);
    brd_print_layout_destroy(l2);
    close_doc(doc);
    flo_pool_destroy(pool);
    brd_print_machine_destroy(m);
    if (SUCCEEDED(co)) CoUninitialize();
}

/* ── job loop ──────────────────────────────────────────────────────── */

/* The document calls of a job on counters. A zero fail_* never fails. */
typedef struct {
    int start_doc, start_page, end_page, end_doc, abort_doc;
    int painted[16], painted_count;
    int fail_start_doc, fail_start_page, fail_end_page, fail_end_doc;
    uint64_t fail_paint;         /* page whose paint fails                 */
    uint64_t cancel_at;          /* page whose paint raises the cancel flag */
    volatile LONG cancel;
    WCHAR doc_name[32], output[32];
} JobCounters;

static bool job_start_doc(void *ud, const WCHAR *doc_name, const WCHAR *output)
{
    JobCounters *c = (JobCounters *)ud;
    c->start_doc++;
    swprintf(c->doc_name, 32, L"%ls", doc_name ? doc_name : L"(null)");
    swprintf(c->output, 32, L"%ls", output ? output : L"(null)");
    return c->fail_start_doc == 0;
}

static bool job_start_page(void *ud)
{
    JobCounters *c = (JobCounters *)ud;
    c->start_page++;
    return c->fail_start_page != c->start_page;
}

static bool job_paint(void *ud, uint64_t page)
{
    JobCounters *c = (JobCounters *)ud;
    c->painted[c->painted_count < 16 ? c->painted_count : 15] = (int)page;
    c->painted_count++;
    if (c->cancel_at == page)
        InterlockedExchange(&c->cancel, 1);
    return c->fail_paint != page;
}

static bool job_end_page(void *ud)
{
    JobCounters *c = (JobCounters *)ud;
    c->end_page++;
    return c->fail_end_page != c->end_page;
}

static bool job_end_doc(void *ud)
{
    JobCounters *c = (JobCounters *)ud;
    c->end_doc++;
    return c->fail_end_doc == 0;
}

static void job_abort_doc(void *ud)
{
    ((JobCounters *)ud)->abort_doc++;
}

static WinPrintJob job_of(JobCounters *c)
{
    static const WinPrintJobOps ops = { job_start_doc, job_start_page,
                                        job_end_page, job_end_doc,
                                        job_abort_doc };
    WinPrintJob job = { &ops, c, job_paint, c, &c->cancel };
    return job;
}

static int job_run(WinPrintJob *job, uint64_t first, uint64_t last)
{
    return (int)win_print_job_run(job, L"name", L"out.pdf", first, last);
}

UTEST(Job, success_closes_the_document)
{
    JobCounters c;
    memset(&c, 0, sizeof c);
    WinPrintJob job = job_of(&c);
    ASSERT_EQ((int)WIN_PRINT_JOB_DONE, job_run(&job, 2, 5));
    ASSERT_EQ(1, c.start_doc);
    ASSERT_EQ(4, c.start_page);
    ASSERT_EQ(4, c.end_page);
    ASSERT_EQ(1, c.end_doc);
    ASSERT_EQ(0, c.abort_doc);
    ASSERT_EQ(4, c.painted_count);          /* only the requested pages */
    ASSERT_EQ(2, c.painted[0]);
    ASSERT_EQ(3, c.painted[1]);
    ASSERT_EQ(4, c.painted[2]);
    ASSERT_EQ(5, c.painted[3]);
    ASSERT_TRUE(wcscmp(c.doc_name, L"name") == 0);
    ASSERT_TRUE(wcscmp(c.output, L"out.pdf") == 0);
}

/* The flag raised while page 2 prints: page 2 is finished, page 3 never
 * starts, the document is aborted instead of closed. */
UTEST(Job, cancel_between_pages_aborts_once)
{
    JobCounters c;
    memset(&c, 0, sizeof c);
    c.cancel_at = 2;
    WinPrintJob job = job_of(&c);
    ASSERT_EQ((int)WIN_PRINT_JOB_CANCELED, job_run(&job, 1, 5));
    ASSERT_EQ(1, c.abort_doc);
    ASSERT_EQ(0, c.end_doc);
    ASSERT_EQ(2, c.start_page);
    ASSERT_EQ(2, c.end_page);
    ASSERT_EQ(2, c.painted_count);
    ASSERT_EQ(1, c.painted[0]);
    ASSERT_EQ(2, c.painted[1]);
}

UTEST(Job, cancel_before_the_first_page_aborts_once)
{
    JobCounters c;
    memset(&c, 0, sizeof c);
    c.cancel = 1;
    WinPrintJob job = job_of(&c);
    ASSERT_EQ((int)WIN_PRINT_JOB_CANCELED, job_run(&job, 1, 3));
    ASSERT_EQ(1, c.start_doc);              /* started, so it is aborted */
    ASSERT_EQ(1, c.abort_doc);
    ASSERT_EQ(0, c.start_page);
    ASSERT_EQ(0, c.end_doc);
    ASSERT_EQ(0, c.painted_count);
}

UTEST(Job, failed_page_call_aborts_once)
{
    JobCounters c;
    WinPrintJob job = job_of(&c);

    memset(&c, 0, sizeof c);                /* the third StartPage fails */
    c.fail_start_page = 3;
    ASSERT_EQ((int)WIN_PRINT_JOB_FAILED, job_run(&job, 1, 5));
    ASSERT_EQ(1, c.abort_doc);
    ASSERT_EQ(0, c.end_doc);
    ASSERT_EQ(3, c.start_page);
    ASSERT_EQ(2, c.end_page);
    ASSERT_EQ(2, c.painted_count);          /* the page never started is not painted */

    memset(&c, 0, sizeof c);                /* the fourth EndPage fails */
    c.fail_end_page = 4;
    ASSERT_EQ((int)WIN_PRINT_JOB_FAILED, job_run(&job, 1, 5));
    ASSERT_EQ(1, c.abort_doc);
    ASSERT_EQ(0, c.end_doc);
    ASSERT_EQ(4, c.end_page);
    ASSERT_EQ(4, c.painted_count);

    memset(&c, 0, sizeof c);                /* painting page 3 fails */
    c.fail_paint = 3;
    ASSERT_EQ((int)WIN_PRINT_JOB_FAILED, job_run(&job, 1, 5));
    ASSERT_EQ(1, c.abort_doc);
    ASSERT_EQ(0, c.end_doc);
    ASSERT_EQ(3, c.start_page);
    ASSERT_EQ(2, c.end_page);               /* a failed page is not ended */
}

UTEST(Job, failed_end_doc_aborts_once)
{
    JobCounters c;
    memset(&c, 0, sizeof c);
    c.fail_end_doc = 1;
    WinPrintJob job = job_of(&c);
    ASSERT_EQ((int)WIN_PRINT_JOB_FAILED, job_run(&job, 1, 2));
    ASSERT_EQ(2, c.end_page);
    ASSERT_EQ(1, c.end_doc);
    ASSERT_EQ(1, c.abort_doc);
}

UTEST(Job, failed_start_doc_calls_nothing_else)
{
    JobCounters c;
    memset(&c, 0, sizeof c);
    c.fail_start_doc = 1;
    WinPrintJob job = job_of(&c);
    ASSERT_EQ((int)WIN_PRINT_JOB_FAILED, job_run(&job, 1, 3));
    ASSERT_EQ(1, c.start_doc);
    ASSERT_EQ(0, c.abort_doc);              /* nothing to abort */
    ASSERT_EQ(0, c.start_page);
    ASSERT_EQ(0, c.end_doc);
    ASSERT_EQ(0, c.painted_count);
}

/* A failed StartDoc under an already raised cancel is a cancel: the
 * document never opened, so there is nothing to abort. */
UTEST(Job, failed_start_doc_under_cancel_reads_as_canceled)
{
    JobCounters c;
    memset(&c, 0, sizeof c);
    c.fail_start_doc = 1;
    c.cancel = 1;
    WinPrintJob job = job_of(&c);
    ASSERT_EQ((int)WIN_PRINT_JOB_CANCELED, job_run(&job, 1, 3));
    ASSERT_EQ(1, c.start_doc);
    ASSERT_EQ(0, c.abort_doc);
    ASSERT_EQ(0, c.start_page);
    ASSERT_EQ(0, c.end_doc);
    ASSERT_EQ(0, c.painted_count);
}

/* The last page raises the cancel flag; EndDoc then fails because the
 * spooler stopped the job. The failure reads as canceled. */
UTEST(Job, failed_end_doc_under_cancel_reads_as_canceled)
{
    JobCounters c;
    memset(&c, 0, sizeof c);
    c.cancel_at = 2;
    c.fail_end_doc = 1;
    WinPrintJob job = job_of(&c);
    ASSERT_EQ((int)WIN_PRINT_JOB_CANCELED, job_run(&job, 1, 2));
    ASSERT_EQ(2, c.end_page);
    ASSERT_EQ(1, c.end_doc);
    ASSERT_EQ(1, c.abort_doc);
}

/* The spooler fails the calls of a job its abort proc has stopped. */
UTEST(Job, failure_under_cancel_reads_as_canceled)
{
    JobCounters c;
    memset(&c, 0, sizeof c);
    c.cancel_at = 2;
    c.fail_end_page = 2;
    WinPrintJob job = job_of(&c);
    ASSERT_EQ((int)WIN_PRINT_JOB_CANCELED, job_run(&job, 1, 5));
    ASSERT_EQ(1, c.abort_doc);
    ASSERT_EQ(0, c.end_doc);
}

UTEST(Job, bad_arguments_call_nothing)
{
    JobCounters c;
    memset(&c, 0, sizeof c);
    WinPrintJob job = job_of(&c);
    ASSERT_EQ((int)WIN_PRINT_JOB_FAILED, job_run(NULL, 1, 3));
    ASSERT_EQ((int)WIN_PRINT_JOB_FAILED, job_run(&job, 0, 3));   /* page 0 */
    ASSERT_EQ((int)WIN_PRINT_JOB_FAILED, job_run(&job, 4, 3));   /* empty range */

    WinPrintJobOps ops = { NULL, NULL, NULL, NULL, NULL };
    WinPrintJob broken = job;
    broken.ops = &ops;
    for (int i = 0; i < 5; i++) {           /* each document call missing */
        ops = *job.ops;
        if (i == 0) ops.start_doc = NULL;
        if (i == 1) ops.start_page = NULL;
        if (i == 2) ops.end_page = NULL;
        if (i == 3) ops.end_doc = NULL;
        if (i == 4) ops.abort_doc = NULL;
        ASSERT_EQ((int)WIN_PRINT_JOB_FAILED, job_run(&broken, 1, 3));
    }
    broken = job;
    broken.paint_page = NULL;
    ASSERT_EQ((int)WIN_PRINT_JOB_FAILED, job_run(&broken, 1, 3));

    ASSERT_EQ(0, c.start_doc);
    ASSERT_EQ(0, c.abort_doc);
    ASSERT_EQ(0, c.painted_count);
}

/* ── dispatcher ────────────────────────────────────────────────────── */

/* The backends behind win_print.c, on counters: nothing is printed. */
static int g_winrt_calls, g_gdi_calls, g_winrt_gate;
static const WCHAR *g_winrt_printer, *g_gdi_printer;

bool win_print_winrt_available(void)
{
    g_winrt_calls++;
    return g_winrt_gate != 0;
}

bool win_print_winrt_show(HWND owner, BrdDoc *doc, const WCHAR *doc_name,
                          const WinPrintParams *params,
                          WinPrintChangedFn changed, void *ud)
{
    (void)owner; (void)doc; (void)doc_name; (void)params; (void)changed;
    (void)ud;
    g_winrt_calls++;
    return true;
}

void win_print_winrt_session_abort(void)
{
    g_winrt_calls++;
}

void win_print_winrt_shutdown(void)
{
    g_winrt_calls++;
}

bool win_print_winrt_direct(BrdDoc *doc, const WCHAR *doc_name,
                            const WinPrintParams *params, const WCHAR *printer,
                            const WCHAR *out_path,
                            const BrdPrintPageRange *range)
{
    (void)doc; (void)doc_name; (void)params; (void)out_path; (void)range;
    g_winrt_calls++;
    g_winrt_printer = printer;
    return true;
}

bool win_print_gdi_show(HWND owner, BrdDoc *doc, const WCHAR *doc_name,
                        const WinPrintParams *params,
                        WinPrintChangedFn changed, void *ud)
{
    (void)owner; (void)doc; (void)doc_name; (void)params; (void)changed;
    (void)ud;
    g_gdi_calls++;
    return true;
}

bool win_print_gdi_dialog_message(MSG *msg)
{
    (void)msg;
    g_gdi_calls++;
    return true;
}

void win_print_gdi_session_abort(void)
{
    g_gdi_calls++;
}

void win_print_gdi_shutdown(void)
{
    g_gdi_calls++;
}

bool win_print_gdi_direct(BrdDoc *doc, const WCHAR *doc_name,
                          const WinPrintParams *params, const WCHAR *printer,
                          const WCHAR *out_path,
                          const BrdPrintPageRange *range)
{
    (void)doc; (void)doc_name; (void)params; (void)out_path; (void)range;
    g_gdi_calls++;
    g_gdi_printer = printer;
    return true;
}

/* The public names once each: show, direct, abort, dialog message. */
static void dispatch_all(const WCHAR *printer)
{
    MSG msg;
    memset(&msg, 0, sizeof msg);
    win_print_show(NULL, NULL, NULL, NULL, NULL, NULL);
    win_print_direct(NULL, NULL, NULL, printer, NULL, NULL);
    win_print_dialog_message(&msg);
    win_print_session_abort();
}

/* Sets the override, forgets the chosen backend, zeroes the counters. */
static bool dispatch_reset(const WCHAR *setting, int winrt_gate)
{
    if (!SetEnvironmentVariableW(L"BRED4_PRINT_BACKEND", setting))
        return false;
    win_print_debug_reset_backend();
    g_winrt_calls = g_gdi_calls = 0;
    g_winrt_printer = g_gdi_printer = NULL;
    g_winrt_gate = winrt_gate;
    return true;
}

UTEST(Dispatch, forced_backend_reads_the_setting)
{
    WinPrintBackend b = WIN_PRINT_BACKEND_WINRT;
    ASSERT_TRUE(win_print_forced_backend(L"gdi", &b));
    ASSERT_EQ((int)WIN_PRINT_BACKEND_GDI, (int)b);
    ASSERT_TRUE(win_print_forced_backend(L"GDI", &b));        /* any case */
    ASSERT_EQ((int)WIN_PRINT_BACKEND_GDI, (int)b);
    ASSERT_TRUE(win_print_forced_backend(L"WinRt", &b));
    ASSERT_EQ((int)WIN_PRINT_BACKEND_WINRT, (int)b);
    ASSERT_FALSE(win_print_forced_backend(NULL, &b));
    ASSERT_FALSE(win_print_forced_backend(L"", &b));
    ASSERT_FALSE(win_print_forced_backend(L"auto", &b));
    ASSERT_FALSE(win_print_forced_backend(L"gdi2", &b));
    ASSERT_FALSE(win_print_forced_backend(L"gdi", NULL));
}

/* Calls per backend: show, direct, abort; winrt also counts the gate. */
UTEST(Dispatch, gdi_override_routes_the_public_names)
{
    ASSERT_TRUE(dispatch_reset(L"gdi", 1));
    ASSERT_TRUE(win_print_available());        /* the GDI backend always */
    ASSERT_EQ(0, g_winrt_calls);               /* the forced backend leaves the flyout untouched */

    dispatch_all(L"printer gdi");
    ASSERT_EQ(4, g_gdi_calls);                 /* show, direct, dialog message, abort */
    ASSERT_EQ(1, g_winrt_calls);               /* the idle flyout is told to abort too */
    ASSERT_TRUE(g_gdi_printer != NULL && wcscmp(g_gdi_printer, L"printer gdi") == 0);
    ASSERT_TRUE(g_winrt_printer == NULL);
}

UTEST(Dispatch, winrt_override_routes_the_public_names)
{
    ASSERT_TRUE(dispatch_reset(L"winrt", 0));  /* forced, though the gate says no */
    ASSERT_EQ(0, g_winrt_calls);               /* the choice itself asks nothing */
    ASSERT_FALSE(win_print_available());
    ASSERT_EQ(1, g_winrt_calls);               /* the gate, once */

    dispatch_all(L"printer winrt");
    ASSERT_EQ(4, g_winrt_calls);               /* show, direct, abort; the dialog message is WinRT's no */
    ASSERT_EQ(1, g_gdi_calls);                 /* the idle GDI session is told to abort */
    ASSERT_TRUE(g_winrt_printer != NULL && wcscmp(g_winrt_printer, L"printer winrt") == 0);
    ASSERT_TRUE(g_gdi_printer == NULL);
}

UTEST(Dispatch, without_a_setting_the_flyout_is_taken_when_available)
{
    ASSERT_TRUE(dispatch_reset(NULL, 1));
    ASSERT_TRUE(win_print_available());
    ASSERT_EQ(2, g_winrt_calls);               /* the choice and the gate each asked once */

    dispatch_all(L"p");
    ASSERT_EQ(5, g_winrt_calls);
    ASSERT_EQ(1, g_gdi_calls);
    ASSERT_TRUE(g_winrt_printer != NULL && wcscmp(g_winrt_printer, L"p") == 0);
}

UTEST(Dispatch, without_the_flyout_the_gdi_backend_is_taken)
{
    ASSERT_TRUE(dispatch_reset(L"auto", 0));   /* an unknown value is no override */
    ASSERT_TRUE(win_print_available());        /* the GDI backend needs no gate */
    ASSERT_EQ(1, g_winrt_calls);               /* the gate said no at the choice */

    dispatch_all(L"p");
    ASSERT_EQ(4, g_gdi_calls);
    ASSERT_EQ(2, g_winrt_calls);
    ASSERT_TRUE(g_gdi_printer != NULL && wcscmp(g_gdi_printer, L"p") == 0);
}

UTEST(Dispatch, the_choice_is_made_once)
{
    ASSERT_TRUE(dispatch_reset(L"gdi", 1));
    dispatch_all(L"p");
    SetEnvironmentVariableW(L"BRED4_PRINT_BACKEND", L"winrt");
    dispatch_all(L"p");
    ASSERT_EQ(8, g_gdi_calls);                 /* a later change does not re-choose */
    ASSERT_EQ(2, g_winrt_calls);               /* only the aborts */
    SetEnvironmentVariableW(L"BRED4_PRINT_BACKEND", NULL);
    win_print_debug_reset_backend();
}

/* The orphan path frees the session on the worker: the thread handle and
 * the printer DC must go with it, exactly once. */
UTEST(Res, orphan_release_closes_thread_and_dc)
{
    HANDLE thread = CreateEventW(NULL, FALSE, FALSE, NULL);
    HDC dc = CreateCompatibleDC(NULL);
    ASSERT_TRUE(thread != NULL && thread != INVALID_HANDLE_VALUE);
    ASSERT_TRUE(dc != NULL);

    HANDLE closed_thread = thread;
    HDC closed_dc = dc;
    win_print_gdi_session_res_release(&thread, &dc);
    ASSERT_TRUE(thread == NULL);
    ASSERT_TRUE(dc == NULL);
    ASSERT_EQ((DWORD)WAIT_FAILED, WaitForSingleObject(closed_thread, 0));
    ASSERT_EQ((DWORD)ERROR_INVALID_HANDLE, GetLastError());
    ASSERT_FALSE(DeleteDC(closed_dc));   /* the helper already deleted it */

    win_print_gdi_session_res_release(&thread, &dc);
    win_print_gdi_session_res_release(NULL, NULL);
}

typedef struct {
    WinPrintGdiHandoff *h;
    int calls;
    LONG state_at_release;
} HandoffFake;

static void handoff_release(void *ud)
{
    HandoffFake *f = (HandoffFake *)ud;
    f->calls++;
    f->state_at_release = f->h->state;
}

/* The UI releases its COM apartment before publishing the handoff: the
 * worker can free the session only after that release has returned. */
UTEST(Handoff, ui_releases_before_publish)
{
    WinPrintGdiHandoff h = { 0 };
    HandoffFake f = { &h, 0, -1 };
    ASSERT_EQ(WIN_PRINT_GDI_HANDOFF_WORKER_FREE,
              win_print_gdi_handoff_ui(&h, handoff_release, &f));
    ASSERT_EQ(1, f.calls);
    ASSERT_EQ(0, (int)f.state_at_release);
    ASSERT_EQ(1, (int)h.state);
    ASSERT_EQ(WIN_PRINT_GDI_HANDOFF_WORKER_FREE,
              win_print_gdi_handoff_worker(&h));
}

UTEST(Handoff, worker_done_first_makes_ui_free)
{
    WinPrintGdiHandoff h = { 0 };
    HandoffFake f = { &h, 0, -1 };
    ASSERT_EQ(WIN_PRINT_GDI_HANDOFF_NONE, win_print_gdi_handoff_worker(&h));
    ASSERT_EQ(WIN_PRINT_GDI_HANDOFF_UI_FREE,
              win_print_gdi_handoff_ui(&h, handoff_release, &f));
    ASSERT_EQ(1, f.calls);
    ASSERT_EQ(2, (int)f.state_at_release);
}

UTEST(Handoff, reset_allows_next_job)
{
    WinPrintGdiHandoff h = { 0 };
    win_print_gdi_handoff_worker(&h);
    win_print_gdi_handoff_reset(&h);
    ASSERT_EQ(0, (int)h.state);
    ASSERT_EQ(WIN_PRINT_GDI_HANDOFF_WORKER_FREE,
              win_print_gdi_handoff_ui(&h, NULL, NULL));
}

UTEST(Handoff, msg_generation_matches)
{
    ASSERT_TRUE(win_print_gdi_msg_matches(7, (LPARAM)7));
    ASSERT_FALSE(win_print_gdi_msg_matches(7, (LPARAM)6));
    ASSERT_FALSE(win_print_gdi_msg_matches(7, (LPARAM)0));
    ASSERT_FALSE(win_print_gdi_msg_matches(0, (LPARAM)0));
}

static DWORD WINAPI orphan_thread(void *param)
{
    WaitForSingleObject((HANDLE)param, INFINITE);
    return 0;
}

UTEST(Handoff, orphan_track_waits_and_prunes)
{
    HANDLE ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    ASSERT_TRUE(ev != NULL);
    HANDLE th = CreateThread(NULL, 0, orphan_thread, ev, 0, NULL);
    ASSERT_TRUE(th != NULL);
    ASSERT_TRUE(win_print_gdi_orphan_track(th));
    ASSERT_EQ(1u, win_print_gdi_orphan_count());

    SetEvent(ev);
    WaitForSingleObject(th, 2000);
    CloseHandle(th);
    CloseHandle(ev);

    win_print_gdi_orphan_prune();
    ASSERT_EQ(0u, win_print_gdi_orphan_count());
}

UTEST(Handoff, orphan_wait_honours_the_budget)
{
    HANDLE ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    ASSERT_TRUE(ev != NULL);
    HANDLE th = CreateThread(NULL, 0, orphan_thread, ev, 0, NULL);
    ASSERT_TRUE(th != NULL);
    ASSERT_TRUE(win_print_gdi_orphan_track(th));

    ASSERT_EQ(1u, win_print_gdi_orphan_wait_all(10));

    SetEvent(ev);
    WaitForSingleObject(th, 2000);
    CloseHandle(th);
    CloseHandle(ev);
}

UTEST(Handoff, orphan_list_is_bounded)
{
    win_print_gdi_orphan_wait_all(0);
    for (int i = 0; i < WIN_PRINT_GDI_ORPHAN_MAX; i++)
        ASSERT_TRUE(win_print_gdi_orphan_track(GetCurrentThread()));
    ASSERT_FALSE(win_print_gdi_orphan_track(GetCurrentThread()));
    ASSERT_EQ((size_t)WIN_PRINT_GDI_ORPHAN_MAX,
              win_print_gdi_orphan_count());
    ASSERT_EQ((size_t)WIN_PRINT_GDI_ORPHAN_MAX,
              win_print_gdi_orphan_wait_all(0));
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
    int rc = utest_main(argc, argv);
    return (rc == 0 && g_skip) ? 77 : rc;
}
