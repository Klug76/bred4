#include "win_gdi_canvas.h"
#include "platform/win32/render/win_edit_fonts.h"
#include <stdlib.h>
#include <string.h>

#define WIN_GDI_BRUSH_CACHE    16u
#define WIN_GDI_EXTTEXTOUT_MAX 8192u

struct WinGdiCanvas {
    HDC hdc;
    int dpi_x, dpi_y;
    int force_cell_w, force_line_h;
    HFONT font;
    HGDIOBJ saved_font;   /* the DC object to put back before the font dies */
    WinGdiCell cell;
    bool color_valid;
    COLORREF color;
    HBRUSH brushes[WIN_GDI_BRUSH_CACHE];
    COLORREF brush_colors[WIN_GDI_BRUSH_CACHE];
    uint32_t brush_count, brush_next;
    void *run_buf;        /* sanitized text, its adv, then lpDx: 8 bytes a unit */
    uint16_t *run_text, *run_adv;
    int *run_dx;
    uint32_t run_cap;
    uint32_t textout_calls, textout_last_len;   /* debug seams */
};

/* Canvases live on several threads (preview on the UI thread, a job on
 * its worker); the seams only read the counters. */
static volatile LONG g_live_fonts;
static volatile LONG g_live_brushes;

WinGdiCanvas *win_gdi_canvas_create(HDC hdc, const WinGdiCanvasOpts *opts)
{
    if (!hdc) return NULL;
    WinGdiCanvas *c = (WinGdiCanvas *)calloc(1, sizeof *c);
    if (!c) return NULL;
    c->hdc = hdc;
    c->dpi_x = opts && opts->dpi_x ? opts->dpi_x : GetDeviceCaps(hdc, LOGPIXELSX);
    c->dpi_y = opts && opts->dpi_y ? opts->dpi_y : GetDeviceCaps(hdc, LOGPIXELSY);
    if (opts) {
        c->force_cell_w = opts->force_cell_w;
        c->force_line_h = opts->force_line_h;
    }
    return c;
}

static void release_font(WinGdiCanvas *c)
{
    if (!c->font) return;
    if (c->saved_font && c->saved_font != HGDI_ERROR)
        SelectObject(c->hdc, c->saved_font);
    c->saved_font = NULL;
    DeleteObject(c->font);
    c->font = NULL;
    InterlockedDecrement(&g_live_fonts);
}

static HFONT create_font(const WCHAR *face, int pt_x10, int dpi_y)
{
    LOGFONTW lf;
    memset(&lf, 0, sizeof lf);
    /* Cell height of an em size: pt / 72 * dpi, rounded to the pixel. */
    lf.lfHeight = -((pt_x10 * dpi_y + 360) / 720);
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfOutPrecision = OUT_TT_ONLY_PRECIS;   /* TrueType only: metrics as on screen */
    lf.lfClipPrecision = CLIP_DEFAULT_PRECIS;
    lf.lfQuality = PROOF_QUALITY;
    lf.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
    for (int i = 0; i < LF_FACESIZE - 1 && face[i]; i++)
        lf.lfFaceName[i] = face[i];
    return CreateFontIndirectW(&lf);
}

/* Selects the font into the DC when the family is installed. */
static bool adopt_if_installed(WinGdiCanvas *c, const WCHAR *face,
                               int pt_x10)
{
    HFONT font = create_font(face, pt_x10, c->dpi_y);
    if (!font) return false;
    HGDIOBJ old = SelectObject(c->hdc, font);
    WCHAR actual[LF_FACESIZE];
    actual[0] = 0;
    GetTextFaceW(c->hdc, LF_FACESIZE, actual);
    if (_wcsicmp(actual, face) != 0) {
        if (old && old != HGDI_ERROR) SelectObject(c->hdc, old);
        DeleteObject(font);
        return false;
    }
    c->font = font;
    c->saved_font = (old == HGDI_ERROR) ? NULL : old;
    return true;
}

bool win_gdi_canvas_set_font(WinGdiCanvas *c, int pt_x10, WCHAR *actual)
{
    if (actual) actual[0] = 0;
    if (!c || pt_x10 <= 0) return false;
    release_font(c);
    c->color_valid = false;

    int i = 0;
    while (k_base_fonts[i] && !adopt_if_installed(c, k_base_fonts[i], pt_x10))
        i++;
    if (!c->font) {
        /* GDI mapped every family onto another face (none installed):
         * the first mapping is still a monospace TrueType font. */
        for (i = 0; k_base_fonts[i] && !c->font; i++) {
            c->font = create_font(k_base_fonts[i], pt_x10, c->dpi_y);
            if (c->font) {
                HGDIOBJ old = SelectObject(c->hdc, c->font);
                c->saved_font = (old == HGDI_ERROR) ? NULL : old;
            }
        }
        if (!c->font) return false;
    }
    InterlockedIncrement(&g_live_fonts);

    TEXTMETRICW tm;
    SIZE sz = { 0, 0 };
    wchar_t probe[64];
    for (i = 0; i < 64; i++) probe[i] = L'M';
    GetTextExtentPoint32W(c->hdc, probe, 64, &sz);
    memset(&tm, 0, sizeof tm);
    GetTextMetricsW(c->hdc, &tm);
    /* The rounded width of 64 "M" is the cell: a single glyph rounds its
     * own advance, and tmAveCharWidth is another grid. */
    c->cell.cell_w = c->force_cell_w
        ? c->force_cell_w : (int)((sz.cx + 32) / 64);
    c->cell.line_h = c->force_line_h
        ? c->force_line_h : (int)(tm.tmHeight + tm.tmExternalLeading);
    c->cell.ascent = (int)tm.tmAscent;
    if (actual) GetTextFaceW(c->hdc, LF_FACESIZE, actual);
    return c->cell.cell_w > 0 && c->cell.line_h > 0;
}

WinGdiCell win_gdi_canvas_cell(const WinGdiCanvas *c)
{
    WinGdiCell none = { 0, 0, 0 };
    return c ? c->cell : none;
}

void win_gdi_canvas_begin_page(WinGdiCanvas *c)
{
    if (!c) return;
    SetBkMode(c->hdc, TRANSPARENT);
    SetTextAlign(c->hdc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
    if (c->font) SelectObject(c->hdc, c->font);
    c->color_valid = false;
}

/* Real brushes only: printer drivers may resolve a stock DC brush late
 * and paint every fill with the last color set. */
static HBRUSH brush_for(WinGdiCanvas *c, COLORREF color)
{
    for (uint32_t i = 0; i < c->brush_count; i++)
        if (c->brush_colors[i] == color)
            return c->brushes[i];
    HBRUSH brush = CreateSolidBrush(color);
    if (!brush) return NULL;
    uint32_t slot;
    if (c->brush_count < WIN_GDI_BRUSH_CACHE) {
        slot = c->brush_count++;
    } else {
        slot = c->brush_next++ % WIN_GDI_BRUSH_CACHE;
        DeleteObject(c->brushes[slot]);
        InterlockedDecrement(&g_live_brushes);
    }
    c->brushes[slot] = brush;
    c->brush_colors[slot] = color;
    InterlockedIncrement(&g_live_brushes);
    return brush;
}

void win_gdi_canvas_fill_rect(WinGdiCanvas *c, int x, int y, int w, int h,
                              COLORREF color)
{
    if (!c || w <= 0 || h <= 0) return;
    HBRUSH brush = brush_for(c, color);
    if (!brush) return;
    RECT rc = { x, y, x + w, y + h };
    FillRect(c->hdc, &rc, brush);
}

uint32_t win_gdi_sanitize(const uint16_t *text, const uint16_t *adv,
                          uint32_t len, uint16_t *out_text,
                          uint16_t *out_adv)
{
    uint32_t i = 0, n = 0;
    while (i < len) {
        uint32_t end = i;   /* the unit that carries the cluster width */
        while (end + 1 < len && adv[end] == 0) end++;
        uint32_t cells = 0;
        bool surrogate = false;
        for (uint32_t k = i; k <= end; k++) {
            cells += adv[k];
            surrogate = surrogate
                || (text[k] >= 0xD800 && text[k] <= 0xDFFF);
        }
        if (surrogate) {
            out_text[n] = 0x25A1;
            out_adv[n] = (uint16_t)cells;
            n++;
        } else {
            const uint32_t first = n;
            for (uint32_t k = i; k <= end; k++) {
                const uint16_t u = text[k];
                if (u == 0x200C || u == 0x200D
                    || (u >= 0xFE00 && u <= 0xFE0F))
                    continue;
                out_text[n] = u;
                out_adv[n] = 0;
                n++;
            }
            if (n == first) {   /* nothing drawable: a blank of the same width */
                out_text[n] = 0x20;
                out_adv[n] = 0;
                n++;
            }
            out_adv[n - 1] = (uint16_t)cells;
        }
        i = end + 1;
    }
    return n;
}

static bool run_reserve(WinGdiCanvas *c, uint32_t cap)
{
    if (c->run_cap >= cap) return true;
    const uint32_t want = cap > 1024u ? cap : 1024u;
    void *buf = realloc(c->run_buf, (size_t)want * 8u);
    if (!buf) return false;
    c->run_buf = buf;
    c->run_text = (uint16_t *)buf;
    c->run_adv = c->run_text + want;
    c->run_dx = (int *)(c->run_adv + want);
    c->run_cap = want;
    return true;
}

void win_gdi_canvas_draw_run(WinGdiCanvas *c, int x, int y,
                             const uint16_t *text, uint32_t len,
                             const uint16_t *adv, COLORREF color)
{
    if (!c || !c->font || !text || !adv || !len) return;
    if (!run_reserve(c, len)) return;
    const uint32_t n = win_gdi_sanitize(text, adv, len,
                                        c->run_text, c->run_adv);
    if (!n) return;
    if (!c->color_valid || c->color != color) {
        SetTextColor(c->hdc, color);
        c->color = color;
        c->color_valid = true;
    }
    uint32_t done = 0;
    while (done < n) {
        uint32_t take = n - done;
        if (take > WIN_GDI_EXTTEXTOUT_MAX) {
            take = WIN_GDI_EXTTEXTOUT_MAX;
            while (take > 0 && c->run_adv[done + take - 1] == 0) take--;
            if (!take) take = WIN_GDI_EXTTEXTOUT_MAX;   /* one cluster over the limit */
        }
        int total = 0;
        for (uint32_t i = 0; i < take; i++) {
            c->run_dx[i] = c->run_adv[done + i] * c->cell.cell_w;
            total += c->run_dx[i];
        }
        /* lpDx keeps the grid step whatever the driver rounds the
         * natural advance to. */
        ExtTextOutW(c->hdc, x, y, 0, NULL, c->run_text + done,
                    (UINT)take, c->run_dx);
        c->textout_calls++;
        c->textout_last_len = take;
        x += total;
        done += take;
    }
}

void win_gdi_canvas_destroy(WinGdiCanvas *c)
{
    if (!c) return;
    release_font(c);
    for (uint32_t i = 0; i < c->brush_count; i++) {
        DeleteObject(c->brushes[i]);
        InterlockedDecrement(&g_live_brushes);
    }
    free(c->run_buf);
    free(c);
}

void win_gdi_canvas_debug_live(int *fonts, int *brushes)
{
    if (fonts) *fonts = (int)g_live_fonts;
    if (brushes) *brushes = (int)g_live_brushes;
}

HBRUSH win_gdi_canvas_debug_brush(WinGdiCanvas *c, COLORREF color)
{
    if (!c) return NULL;
    for (uint32_t i = 0; i < c->brush_count; i++)
        if (c->brush_colors[i] == color)
            return c->brushes[i];
    return NULL;
}

uint32_t win_gdi_canvas_debug_textout_calls(const WinGdiCanvas *c)
{
    return c ? c->textout_calls : 0;
}

uint32_t win_gdi_canvas_debug_last_textout_len(const WinGdiCanvas *c)
{
    return c ? c->textout_last_len : 0;
}
