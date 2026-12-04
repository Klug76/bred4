/*
 * tests/test_print_gdi_win32.c — Win7 GDI print backend.
 *
 * Memory DCs over small DIB sections: no windows, printers, focus or
 * user settings. Checks pin the text sanitizer, the canvas cell
 * formula, the brush cache, the lpDx cell grid of drawn runs and the
 * ExtTextOutW split of long runs. Font metrics differ between Windows
 * versions, so no absolute pixel constant is asserted: a run is placed
 * against one glyph of the same canvas. Ink edges get a one pixel
 * tolerance because ClearType fringes follow the pixel phase.
 */

#include <windows.h>
#include "utest.h"
#include "platform/win32/win_gdi_canvas.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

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

UTEST_MAIN();
