#include "win_gdi_page.h"
#include "win_log.h"
#include "core/brd_cluster.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

_Static_assert(sizeof(WinGdiPageGeom) == 8 * sizeof(int),
               "win_gdi_page_setup_changed compares the struct bytes");
_Static_assert(sizeof(WinGdiCell) == 3 * sizeof(int),
               "win_gdi_page_setup_changed compares the struct bytes");

bool win_gdi_geom_from_caps(const WinGdiPageGeom *caps, WinGdiPageGeom *geom)
{
    if (!caps || !geom) return false;
    if (caps->dpi_x <= 0 || caps->dpi_y <= 0
        || caps->area_w <= 0 || caps->area_h <= 0)
        return false;
    /* every field is read before geom is written: it may alias caps */
    const int dpi_x = caps->dpi_x, dpi_y = caps->dpi_y;
    const int area_w = caps->area_w, area_h = caps->area_h;
    const int off_x = caps->off_x > 0 ? caps->off_x : 0;
    const int off_y = caps->off_y > 0 ? caps->off_y : 0;
    int phys_w = caps->phys_w, phys_h = caps->phys_h;
    if (phys_w <= 0) phys_w = area_w + 2 * off_x;
    if (phys_h <= 0) phys_h = area_h + 2 * off_y;
    if (phys_w < area_w + off_x) phys_w = area_w + off_x;
    if (phys_h < area_h + off_y) phys_h = area_h + off_y;
    geom->dpi_x = dpi_x;
    geom->dpi_y = dpi_y;
    geom->phys_w = phys_w;
    geom->phys_h = phys_h;
    geom->off_x = off_x;
    geom->off_y = off_y;
    geom->area_w = area_w;
    geom->area_h = area_h;
    return true;
}

bool win_gdi_geom_from_hdc(HDC hdc, WinGdiPageGeom *geom)
{
    if (!hdc) return false;
    WinGdiPageGeom caps;
    caps.dpi_x = GetDeviceCaps(hdc, LOGPIXELSX);
    caps.dpi_y = GetDeviceCaps(hdc, LOGPIXELSY);
    caps.phys_w = GetDeviceCaps(hdc, PHYSICALWIDTH);
    caps.phys_h = GetDeviceCaps(hdc, PHYSICALHEIGHT);
    caps.off_x = GetDeviceCaps(hdc, PHYSICALOFFSETX);
    caps.off_y = GetDeviceCaps(hdc, PHYSICALOFFSETY);
    caps.area_w = GetDeviceCaps(hdc, HORZRES);
    caps.area_h = GetDeviceCaps(hdc, VERTRES);
    return win_gdi_geom_from_caps(&caps, geom);
}

void win_gdi_geom_default(WinGdiPageGeom *geom)
{
    if (!geom) return;
    geom->dpi_x = geom->dpi_y = 600;
    geom->phys_w = 4961;
    geom->phys_h = 7016;
    geom->off_x = geom->off_y = 100;
    geom->area_w = geom->phys_w - 2 * geom->off_x;
    geom->area_h = geom->phys_h - 2 * geom->off_y;
}

int win_gdi_margin_mm_from_text(const WCHAR *text, int fallback)
{
    if (!text) return fallback;
    while (*text == L' ' || *text == L'\t') text++;
    if (*text < L'0' || *text > L'9') return fallback;
    int v = 0;
    while (*text >= L'0' && *text <= L'9') {
        v = v * 10 + (int)(*text - L'0');
        if (v > WIN_GDI_MARGIN_MAX_MM) v = WIN_GDI_MARGIN_MAX_MM;
        text++;
    }
    while (*text == L' ' || *text == L'\t') text++;
    return *text ? fallback : v;
}

static double margin_px(int mm, int dpi)
{
    return mm > 0 ? floor((double)mm * (double)dpi / 25.4 + 0.5) : 0.0;
}

bool win_gdi_page_setup(const WinGdiPageGeom *page, WinGdiCell cell,
                        uint32_t tab_size, WinGdiMargins margins,
                        WinGdiPageSetup *setup)
{
    if (!setup) return false;
    if (!page || !tab_size || cell.cell_w <= 0 || cell.line_h <= 0
        || page->dpi_x <= 0 || page->dpi_y <= 0
        || page->area_w <= 0 || page->area_h <= 0)
        return false;
    WinGdiPageSetup s;
    s.page = *page;
    s.cell = cell;
    /* DIP are 1/96 inch */
    s.footer_gap = (int)(((int64_t)page->dpi_y * 8 + 48) / 96);
    const BrdPrintInsets insets = brd_print_margins_fit(
        (double)page->area_w, (double)page->area_h, (double)cell.cell_w,
        (double)cell.line_h, (double)s.footer_gap,
        margin_px(margins.x_mm, page->dpi_x),
        margin_px(margins.y_mm, page->dpi_y));
    s.inset_x = (int)insets.x;
    s.inset_y = (int)insets.y;
    s.grid = brd_print_geom_fit((double)(page->area_w - 2 * s.inset_x),
                                (double)(page->area_h - 2 * s.inset_y),
                                cell.cell_w, cell.line_h, s.footer_gap,
                                tab_size);
    *setup = s;
    return true;
}

bool win_gdi_page_setup_changed(const WinGdiPageSetup *a,
                                const WinGdiPageSetup *b)
{
    if (!a || !b) return a != b;
    return memcmp(&a->page, &b->page, sizeof a->page) != 0
        || memcmp(&a->cell, &b->cell, sizeof a->cell) != 0
        || a->inset_x != b->inset_x || a->inset_y != b->inset_y;
}

void win_gdi_page_log_setup(const WinGdiPageSetup *setup, WinGdiMargins margins)
{
    if (!setup) return;
    const WinGdiPageGeom *p = &setup->page;
    int hw_l = p->off_x > 0 ? p->off_x : 0;
    int hw_t = p->off_y > 0 ? p->off_y : 0;
    int hw_r = p->phys_w - p->off_x - p->area_w;
    int hw_b = p->phys_h - p->off_y - p->area_h;
    if (hw_r < 0) hw_r = 0;
    if (hw_b < 0) hw_b = 0;
    const bool synth = p->phys_w < p->area_w + p->off_x
                    || p->phys_h < p->area_h + p->off_y;
    win_log(WIN_LOG_INFO,
            "print: gdi: margins x=%d y=%d mm, dpi %dx%d, hw l=%.1f t=%.1f "
            "r=%.1f b=%.1f mm, insets %dx%d px, text area %dx%d%s",
            (int)margins.x_mm, (int)margins.y_mm, p->dpi_x, p->dpi_y,
            (double)hw_l * 25.4 / (double)p->dpi_x,
            (double)hw_t * 25.4 / (double)p->dpi_y,
            (double)hw_r * 25.4 / (double)p->dpi_x,
            (double)hw_b * 25.4 / (double)p->dpi_y, setup->inset_x,
            setup->inset_y, p->area_w - 2 * setup->inset_x,
            p->area_h - 2 * setup->inset_y,
            synth ? " (sheet synthesized)" : "");
}

/* ── painter ───────────────────────────────────────────────────────── */

struct WinGdiPagePainter {
    void *u16_buf;         /* row text from the layout            */
    uint32_t u16_cap;
    void *cl_buf;          /* its display clusters                */
    uint32_t cl_cap;
    void *text_buf;        /* drawn text then its advances: 4 bytes a unit */
    uint32_t text_cap;
    void *ones_buf;        /* the footer: one cell a unit         */
    uint32_t ones_cap;
    void *syn_buf;         /* syntax palette as COLORREF          */
    uint32_t syn_cap;
    uint32_t syn_count;
    bool footer_skip_logged;
    COLORREF ink, dim, footer;
};

static bool grow(void **buf, uint32_t *cap, uint32_t need, size_t elem)
{
    if (*cap >= need) return true;
    const uint32_t want = need > 256u ? need : 256u;
    void *p = realloc(*buf, (size_t)want * elem);
    if (!p) return false;
    *buf = p;
    *cap = want;
    return true;
}

WinGdiPagePainter *win_gdi_page_painter_create(void)
{
    return (WinGdiPagePainter *)calloc(1, sizeof(WinGdiPagePainter));
}

void win_gdi_page_painter_destroy(WinGdiPagePainter *p)
{
    if (!p) return;
    free(p->u16_buf);
    free(p->cl_buf);
    free(p->text_buf);
    free(p->ones_buf);
    free(p->syn_buf);
    free(p);
}

static BYTE channel(float v)
{
    if (v <= 0.0f) return 0;
    if (v >= 1.0f) return 255;
    return (BYTE)(v * 255.0f + 0.5f);
}

static COLORREF to_colorref(const BrdColor *c)
{
    return RGB(channel(c->r), channel(c->g), channel(c->b));
}

static COLORREF cluster_color(const WinGdiPagePainter *p,
                              const BrdDisplayCluster *c)
{
    if (c->dim)
        return p->dim;
    if (c->style >= 2 && (uint32_t)(c->style - 2) < p->syn_count)
        return ((const COLORREF *)p->syn_buf)[c->style - 2];
    return p->ink;
}

bool win_gdi_page_paint(WinGdiPagePainter *p, WinGdiCanvas *canvas,
                        BrdPrintLayout *layout, uint64_t page,
                        const WinGdiPageSetup *setup,
                        const BrdPrintStyle *style,
                        const BrdPrintColors *colors,
                        const BrdPrintSpanStyle *spans, uint32_t span_count)
{
    if (!p || !canvas || !layout || !setup || !style || !colors)
        return false;
    const uint64_t total = brd_print_page_count(layout);
    if (page == 0 || page > total)
        return false;
    const WinGdiCell cell = win_gdi_canvas_cell(canvas);
    if (cell.cell_w != setup->cell.cell_w
        || cell.line_h != setup->cell.line_h)
        return false;   /* the layout and the canvas must share the cell */
    const int text_w = setup->page.area_w - 2 * setup->inset_x;
    const int text_h = setup->page.area_h - 2 * setup->inset_y;

    p->ink = to_colorref(&colors->ink);
    p->dim = to_colorref(&colors->dim);
    p->footer = to_colorref(&colors->footer);
    p->syn_count = 0;
    if (style->syntax_colors && colors->syntax && colors->syntax_count > 0) {
        if (!grow(&p->syn_buf, &p->syn_cap, (uint32_t)colors->syntax_count,
                  sizeof(COLORREF)))
            return false;
        COLORREF *syn = (COLORREF *)p->syn_buf;
        for (int i = 0; i < colors->syntax_count; i++)
            syn[i] = to_colorref(&colors->syntax[i]);
        p->syn_count = (uint32_t)colors->syntax_count;
    }

    const BrdPrintGeom grid = brd_print_layout_geom(layout);
    for (uint32_t index = 0; index < grid.rows_per_page; index++) {
        BrdWrapRow row;
        if (!brd_print_row_at(layout, page, index, &row))
            break;
        const uint32_t slice_len = row.end_byte < row.start_byte
            ? 0 : row.end_byte - row.start_byte;
        if (!slice_len)
            continue;
        if (!grow(&p->u16_buf, &p->u16_cap, slice_len + 16u, sizeof(uint16_t))
            || !grow(&p->cl_buf, &p->cl_cap, slice_len,
                     sizeof(BrdDisplayCluster)))
            return false;
        const uint32_t n = brd_print_row_clusters(
            layout, page, index, spans, span_count,
            (uint16_t *)p->u16_buf, p->u16_cap,
            (BrdDisplayCluster *)p->cl_buf, p->cl_cap);
        if (!n)
            continue;

        /* one drawn unit per layout unit: tabs become blanks, every
         * unit of a cluster but its last shares the cluster origin */
        const BrdDisplayCluster *cl = (const BrdDisplayCluster *)p->cl_buf;
        const uint32_t units = cl[n - 1].u16_off + cl[n - 1].u16_len;
        if (!grow(&p->text_buf, &p->text_cap, units, 4u))
            return false;
        const uint16_t *u16 = (const uint16_t *)p->u16_buf;
        uint16_t *text = (uint16_t *)p->text_buf;
        uint16_t *adv = text + p->text_cap;
        for (uint32_t k = 0; k < n; k++) {
            const uint32_t first = cl[k].u16_off;
            const uint32_t last = first + cl[k].u16_len - 1;
            for (uint32_t u = first; u <= last; u++) {
                text[u] = cl[k].kind == BRD_CLUSTER_TAB ? 0x20 : u16[u];
                adv[u] = u == last ? (uint16_t)cl[k].cells : 0;
            }
        }

        const int y = setup->inset_y + (int)index * cell.line_h;
        uint32_t k = 0;
        while (k < n) {
            const COLORREF color = cluster_color(p, &cl[k]);
            uint32_t end = k + 1;
            while (end < n && cluster_color(p, &cl[end]) == color)
                end++;
            const uint32_t first = cl[k].u16_off;
            const uint32_t stop = cl[end - 1].u16_off + cl[end - 1].u16_len;
            const int x = setup->inset_x
                + (int)(cl[k].first_cell - row.start_cell) * cell.cell_w;
            win_gdi_canvas_draw_run(canvas, x, y, text + first, stop - first,
                                    adv + first, color);
            k = end;
        }
    }

    if (style->page_numbers) {
        wchar_t num[40];
        const int len = swprintf(num, 40, L"%llu / %llu",
                                 (unsigned long long)page,
                                 (unsigned long long)total);
        if (len <= 0)
            return true;
        if (len * cell.cell_w > text_w) {
            if (!p->footer_skip_logged) {
                p->footer_skip_logged = true;
                win_log(WIN_LOG_WARN,
                        "print: gdi: footer needs %d cells, the text area "
                        "has %d", len,
                        text_w > 0 ? text_w / cell.cell_w : 0);
            }
            return true;
        }
        if (!grow(&p->ones_buf, &p->ones_cap, (uint32_t)len, sizeof(uint16_t)))
            return false;
        uint16_t *ones = (uint16_t *)p->ones_buf;
        for (int i = 0; i < len; i++)
            ones[i] = 1;
        const int x = setup->inset_x + text_w - len * cell.cell_w;
        win_gdi_canvas_draw_run(canvas, x,
                                setup->inset_y + text_h - cell.line_h,
                                (const uint16_t *)num, (uint32_t)len, ones,
                                p->footer);
    }
    return true;
}
