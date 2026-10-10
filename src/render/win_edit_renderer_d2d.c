#include "win_edit_renderer.h"
#include "wrap/win_d2d_wrap.h"
#include "platform/win32/win_log.h"
#include "core/brd_grid.h"
#include "core/brd_eaw.h"
#include "core/brd_wtf8.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

/*
 * win_edit_renderer_d2d.c — HwndRenderTarget backend (D2D 1.0 / DWrite
 * 1.0, Windows 7 base).
 *
 * Frame: Clear -> [gutter fill: reserved, width 0] -> [row/column/
 * selection fills: reserved] -> glyphs -> EOL markers -> caret.
 *
 * Per-row span cache keyed (row, h_scroll, viewport, content_version,
 * font_version, invisibles). Simple rows (every cluster one cell, no
 * tabs/escapes) skip DirectWrite metrics entirely; complex rows are
 * measured per font segment and coerced: cells = max(1, round(w/cell_w)),
 * tab cells come from grid arithmetic, never from a measurement.
 *
 * Cell coordinates anchor to the EAW estimate at the slice start;
 * coerced widths accumulate inside the slice (off-screen prefixes are
 * not measured — divergence is possible only where EAW disagrees with
 * the rendered width, i.e. rare VS16-style cases).
 */

#define FONT_PT            12.0f
#define PAD_LEFT_PX        4.0f
#define PAD_TOP_PX         2.0f
#define PAD_RIGHT_CELLS    2.0f    /* room for the EOL markers      */
#define SLICE_MARGIN_CELLS 4
#define CACHE_SLOTS        128

enum { FONT_BASE = 0, FONT_CJK = 1, FONT_SYMBOL = 2, FONT_COUNT = 3 };

static const WCHAR *k_font_families[FONT_COUNT] = {
    L"Consolas", L"Meiryo", L"Segoe UI Symbol"
};

static const BrdColor COL_BG    = { 1.0f, 1.0f, 1.0f, 1.0f };
static const BrdColor COL_TEXT  = { 0.0f, 0.0f, 0.0f, 1.0f };
static const BrdColor COL_CARET = { 0.0f, 0.0f, 0.0f, 1.0f };
static const BrdColor COL_DIM   = { 0.55f, 0.55f, 0.55f, 1.0f };

typedef struct {
    uint32_t u16_off;    /* segment text inside the row's UTF-16 buffer */
    uint32_t u16_len;
    uint32_t first_cl;   /* index of the first slice cluster            */
    uint32_t cl_count;
    uint8_t  slot;
} RowSegment;

typedef struct {
    int      row;
    bool     valid;
    bool     invis;
    int32_t  h_scroll;
    uint32_t span_cells;
    uint32_t version;
    uint32_t font_version;
    uint32_t line_len;
    const BrdDoc *doc;

    BrdSpan         *spans;
    uint32_t         span_count, span_cap;
    BrdSliceCluster *slice_cl;
    uint32_t         cl_count, cl_cap;
    uint16_t        *u16;
    uint32_t         u16_len, u16_cap;
    RowSegment      *segs;
    uint32_t         seg_count, seg_cap;
} RowCache;

struct EditRenderer {
    BrdD2DFactory  *d2d;
    BrdDWFactory    *dw;
    BrdRenderParams *rp;
    BrdTextFormat   *fmt[FONT_COUNT];
    BrdRenderTarget *rt;
    BrdBrush        *brush_text, *brush_bg, *brush_caret, *brush_dim;

    UINT     dpi;
    float    font_px;
    float    cell_w, line_h, ascent;
    uint32_t font_version;
    HWND     hwnd;
    UINT     width, height;

    RowCache         rows[CACHE_SLOTS];
    BrdGlyphCluster  *draw_cl;
    uint32_t          draw_cl_cap;
    BrdClusterMetrics *mets;
    uint32_t          mets_cap;
};

/* ── small helpers ─────────────────────────────────────────────────── */

static bool grow(void **p, uint32_t *cap, uint32_t need, size_t elem)
{
    if (need <= *cap) return true;
    uint32_t ncap = *cap ? *cap : 64;
    while (ncap < need) ncap *= 2;
    void *q = realloc(*p, (size_t)ncap * elem);
    if (!q) return false;
    *p   = q;
    *cap = ncap;
    return true;
}

static uint32_t viewport_cells(const EditRenderer *r)
{
    float w = (float)r->width - PAD_LEFT_PX - PAD_RIGHT_CELLS * r->cell_w;
    if (w <= 0.0f || r->cell_w <= 0.0f) return 1;
    return (uint32_t)(w / r->cell_w) + 1u;
}

static uint32_t viewport_rows(const EditRenderer *r)
{
    float h = (float)r->height - PAD_TOP_PX;
    if (h <= 0.0f || r->line_h <= 0.0f) return 1;
    return (uint32_t)(h / r->line_h) + 1u;
}

static uint8_t cluster_font_slot(const uint8_t *text, uint32_t len,
                                 uint32_t byte_off)
{
    uint32_t cp = brd_wtf8_cp_at(text + byte_off, len - byte_off);
    if (cp >= 0x2E80u) {
        if ((cp >= 0x1F000u && cp <= 0x1FAFFu)
            || (cp >= 0x2600u && cp <= 0x27BFu))
            return FONT_SYMBOL;
        if (brd_eaw_cells(cp) == 2u)
            return FONT_CJK;
    }
    return FONT_BASE;
}

static uint32_t cmap_index_of_byte(const BrdDeriv *d, uint32_t byte_off)
{
    uint32_t lo = 0, hi = d->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (d->clusters[mid].byte_off <= byte_off) lo = mid + 1;
        else                                      hi = mid;
    }
    return lo == 0 ? 0 : lo - 1;
}

/* ── device resources ──────────────────────────────────────────────── */

static void release_device_resources(EditRenderer *r)
{
    brd_d2d_brush_release(r->brush_text);   r->brush_text  = NULL;
    brd_d2d_brush_release(r->brush_bg);    r->brush_bg    = NULL;
    brd_d2d_brush_release(r->brush_caret); r->brush_caret = NULL;
    brd_d2d_brush_release(r->brush_dim);   r->brush_dim   = NULL;
    brd_d2d_target_release(r->rt);
    r->rt = NULL;
}

static bool create_device_resources(EditRenderer *r)
{
    RECT rc;
    GetClientRect(r->hwnd, &rc);
    HRESULT hr = brd_d2d_create_hwnd_target(
        r->d2d, r->hwnd, (UINT32)rc.right, (UINT32)rc.bottom, r->rp, &r->rt);
    if (FAILED(hr)) return false;
    if (FAILED(brd_d2d_target_create_brush(r->rt, COL_TEXT, &r->brush_text))
        || FAILED(brd_d2d_target_create_brush(r->rt, COL_BG, &r->brush_bg))
        || FAILED(brd_d2d_target_create_brush(r->rt, COL_CARET, &r->brush_caret))
        || FAILED(brd_d2d_target_create_brush(r->rt, COL_DIM, &r->brush_dim))) {
        release_device_resources(r);
        return false;
    }
    return true;
}

static void rebuild_fonts(EditRenderer *r)
{
    for (int i = 0; i < FONT_COUNT; i++) {
        brd_dw_text_format_release(r->fmt[i]);
        r->fmt[i] = NULL;
        brd_dw_create_text_format(r->dw, k_font_families[i],
                                  r->font_px, &r->fmt[i]);
    }
    brd_dw_measure_cell(r->dw, r->fmt[FONT_BASE],
                        &r->cell_w, &r->line_h, &r->ascent);
    r->font_version++;

    for (int i = 0; i < CACHE_SLOTS; i++)
        r->rows[i].valid = false;
}

/* ── row cache: spans with coerced cells ───────────────────────────── */

static void coerce_segment(EditRenderer *r, RowCache *c, RowSegment *seg,
                           const BrdCmapEntry *ents, uint32_t ent_base)
{
    BrdTextLayout *layout = NULL;
    if (FAILED(brd_dw_create_text_layout(r->dw, c->u16 + seg->u16_off,
                                         seg->u16_len, r->fmt[seg->slot],
                                         (float)r->width, r->line_h,
                                         &layout)))
        return;

    if (!grow((void **)&r->mets, &r->mets_cap, seg->u16_len,
              sizeof(BrdClusterMetrics))) {
        brd_dw_text_layout_release(layout);
        return;
    }
    uint32_t met_count = brd_dw_text_layout_cluster_metrics(
        layout, r->mets, seg->u16_len);

    /* walk DW cluster metrics and our slice clusters together */
    uint32_t dw_i = 0, dw_pos = 0;
    uint32_t wide_count = 0;
    float left = c->spans[seg->first_cl].left;

    for (uint32_t k = 0; k < seg->cl_count; k++) {
        uint32_t i = seg->first_cl + k;
        uint32_t cl_start = c->slice_cl[i].u16_off;
        uint32_t cl_end   = cl_start + c->slice_cl[i].u16_len;

        float w = 0.0f;
        bool covered = false;
        while (dw_i < met_count && dw_pos < cl_end) {
            if (dw_pos + r->mets[dw_i].length > cl_start) {
                w += r->mets[dw_i].width;
                covered = true;
            }
            dw_pos += r->mets[dw_i].length;
            dw_i++;
        }

        uint32_t cells;
        if (c->slice_cl[i].kind == BRD_CLUSTER_TAB)
            cells = ents[ent_base + k].cells;          /* grid arithmetic */
        else if (c->slice_cl[i].kind == BRD_CLUSTER_ESCAPE)
            cells = 1;   /* D6: escapes are one cell, font disagrees */
        else if (covered)
            cells = (uint32_t)lroundf(w / r->cell_w);
        else
            cells = ents[ent_base + k].cells;           /* defensive */
        if (cells == 0) cells = 1;

        c->spans[i].byte_off  = c->slice_cl[i].byte_off;
        c->spans[i].byte_len  = ents[ent_base + k].byte_len;
        c->spans[i].left      = left;
        c->spans[i].width     = (float)cells * r->cell_w;
        c->spans[i].cells     = (uint16_t)cells;
        c->spans[i].pad       = 0;
        left += c->spans[i].width;
        if (cells >= 2u) wide_count++;
    }

    if (wide_count && win_log_get_level() >= WIN_LOG_DEBUG)
        win_log(WIN_LOG_DEBUG, "row %d: %u wide clusters coerced",
                c->row, wide_count);

    brd_dw_text_layout_release(layout);
}

static RowCache *ensure_row_cache(EditRenderer *r, const BrdView *view, int row)
{
    if (row < 0 || row >= view->doc->line_count) return NULL;
    RowCache *c = &r->rows[(uint32_t)row % CACHE_SLOTS];
    if (c->valid && c->row == row && c->invis == view->show_invisibles
        && c->doc == view->doc
        && c->h_scroll == view->h_scroll
        && c->span_cells == viewport_cells(r)
        && c->version == view->doc->content_version
        && c->font_version == r->font_version)
        return c;

    uint32_t first     = view->h_scroll > 0 ? (uint32_t)view->h_scroll : 0;
    uint32_t span      = viewport_cells(r);

    BrdDeriv *d = brd_grid_ensure_map(view->doc, row, first, span);
    if (!d) return NULL;

    BrdLineBytes lb = brd_doc_line_bytes(view->doc, row);
    uint32_t off = 0, len = 0;
    brd_grid_slice(d, first, span, SLICE_MARGIN_CELLS, &off, &len);

    c->row          = row;
    c->invis        = view->show_invisibles;
    c->doc          = view->doc;
    c->h_scroll     = view->h_scroll;
    c->span_cells   = span;
    c->version      = view->doc->content_version;
    c->font_version = r->font_version;
    c->line_len     = lb.len;
    c->valid        = false;

    if (len == 0 || d->count == 0) {
        c->span_count = 0;
        c->cl_count   = 0;
        c->seg_count  = 0;
        c->u16_len    = 0;
        c->valid      = true;
        return c;
    }

    uint32_t lo = cmap_index_of_byte(d, off);
    uint32_t hi = lo;
    while (hi + 1 < d->count && d->clusters[hi + 1].byte_off < off + len)
        hi++;
    uint32_t n_cl = hi - lo + 1;

    if (!grow((void **)&c->spans, &c->span_cap, n_cl, sizeof(BrdSpan))
        || !grow((void **)&c->slice_cl, &c->cl_cap, n_cl,
                 sizeof(BrdSliceCluster))
        || !grow((void **)&c->u16, &c->u16_cap, len + 2u, sizeof(uint16_t))
        || !grow((void **)&c->segs, &c->seg_cap, n_cl, sizeof(RowSegment)))
        return NULL;

    uint32_t n = brd_grid_slice_to_utf16(
        lb.ptr + off, len, d->clusters[lo].first_cell, c->invis,
        c->u16, c->slice_cl, n_cl);
    if (n != n_cl) return NULL;
    c->cl_count   = n;
    c->span_count = n;
    c->u16_len    = c->slice_cl[n - 1].u16_off + c->slice_cl[n - 1].u16_len;

    const BrdCmapEntry *ents = d->clusters + lo;

    if (d->all_simple) {
        for (uint32_t i = 0; i < n; i++) {
            c->spans[i].byte_off = c->slice_cl[i].byte_off;
            c->spans[i].byte_len = ents[i].byte_len;
            c->spans[i].left     = (float)ents[i].first_cell * r->cell_w;
            c->spans[i].width    = (float)ents[i].cells * r->cell_w;
            c->spans[i].cells    = ents[i].cells;
            c->spans[i].pad      = 0;
        }
        c->seg_count = 1;
        c->segs[0].u16_off  = 0;
        c->segs[0].u16_len  = c->u16_len;
        c->segs[0].first_cl = 0;
        c->segs[0].cl_count = n;
        c->segs[0].slot     = FONT_BASE;
    } else {
        /* segments: contiguous runs of clusters in the same font */
        c->seg_count = 0;
        for (uint32_t i = 0; i < n; ) {
            uint8_t slot = cluster_font_slot(lb.ptr + off, len,
                                             c->slice_cl[i].byte_off - off);
            uint32_t j = i;
            while (j + 1 < n
                   && cluster_font_slot(lb.ptr + off, len,
                                        c->slice_cl[j + 1].byte_off - off)
                      == slot)
                j++;

            RowSegment *seg = &c->segs[c->seg_count++];
            seg->u16_off  = c->slice_cl[i].u16_off;
            seg->u16_len  = c->slice_cl[j].u16_off
                          + c->slice_cl[j].u16_len - seg->u16_off;
            seg->first_cl = i;
            seg->cl_count = j - i + 1;
            seg->slot     = slot;

            /* anchor the first coerced span at the EAW estimate */
            c->spans[i].left = (float)ents[i].first_cell * r->cell_w;
            coerce_segment(r, c, seg, ents, i);
            i = j + 1;
        }
    }

    /* acceptance counter: a layout must never exceed the slice        */
    uint32_t slice_cells = (ents[n_cl - 1].first_cell + ents[n_cl - 1].cells)
                         - ents[0].first_cell;
    if (slice_cells > span + 2u * SLICE_MARGIN_CELLS + 8u)
        win_log(WIN_LOG_DEBUG,
                "row %d: layout %u cells exceeds slice (span %u)",
                row, slice_cells, span);

    c->valid = true;
    return c;
}

/* ── frame ─────────────────────────────────────────────────────────── */

static void draw_row(EditRenderer *r, const BrdView *view, RowCache *c,
                     float baseline_y)
{
    float origin_x = PAD_LEFT_PX - (float)view->h_scroll * r->cell_w;

    for (uint32_t s = 0; s < c->seg_count; s++) {
        RowSegment *seg = &c->segs[s];
        if (seg->cl_count == 0) continue;
        if (!grow((void **)&r->draw_cl, &r->draw_cl_cap, seg->cl_count,
                  sizeof(BrdGlyphCluster)))
            continue;
        for (uint32_t k = 0; k < seg->cl_count; k++) {
            uint32_t i = seg->first_cl + k;
            r->draw_cl[k].text_pos = c->slice_cl[i].u16_off - seg->u16_off;
            r->draw_cl[k].left     = c->spans[i].left;
            r->draw_cl[k].cols     = c->spans[i].cells;
        }
        BrdTextLayout *layout = NULL;
        if (FAILED(brd_dw_create_text_layout(
                r->dw, c->u16 + seg->u16_off, seg->u16_len,
                r->fmt[seg->slot], (float)r->width, r->line_h, &layout)))
            continue;
        brd_dw_draw_grid_text(r->rt, layout, origin_x, baseline_y,
                              r->brush_text, r->draw_cl, seg->cl_count,
                              r->cell_w);
        brd_dw_text_layout_release(layout);
    }
}

static void draw_eol_markers(EditRenderer *r, const BrdView *view,
                             RowCache *c, int row, float baseline_y)
{
    BrdLine *line = brd_doc_line(view->doc, row);
    uint16_t marks[2];
    uint32_t n = 0;
    if (line->eol == BRD_EOL_LF || line->eol == BRD_EOL_CRLF)
        marks[n++] = 0x2193;                       /* downwards arrow  */
    if (line->eol == BRD_EOL_CR || line->eol == BRD_EOL_CRLF)
        marks[n++] = 0x2190;                       /* leftwards arrow   */
    if (n == 0) return;

    float line_end = brd_grid_col_to_x(c->spans, c->span_count,
                                       c->line_len, c->line_len);
    float x = PAD_LEFT_PX + line_end - (float)view->h_scroll * r->cell_w;
    if (x > (float)r->width) return;

    BrdTextLayout *layout = NULL;
    if (FAILED(brd_dw_create_text_layout(r->dw, marks, n,
                                         r->fmt[FONT_BASE],
                                         (float)r->width, r->line_h,
                                         &layout)))
        return;
    BrdGlyphCluster cl[2];
    for (uint32_t i = 0; i < n; i++) {
        cl[i].text_pos = i;
        cl[i].left    = (float)i * r->cell_w;
        cl[i].cols    = 1;
    }
    brd_dw_draw_grid_text(r->rt, layout, x, baseline_y,
                          r->brush_dim, cl, n, r->cell_w);
    brd_dw_text_layout_release(layout);
}

static void d2d_draw(EditRenderer *r, HWND hwnd, const BrdView *view)
{
    (void)hwnd;
    if (!r->rt && !create_device_resources(r)) return;

    uint32_t vrows = viewport_rows(r);
    int first_row = view->v_scroll;
    int last_row  = first_row + (int)vrows;
    if (last_row > view->doc->line_count)
        last_row = view->doc->line_count;

    brd_d2d_target_begin_draw(r->rt);
    brd_d2d_target_clear(r->rt, COL_BG);

    /* gutter fill / row fill / column fill / selection: reserved */

    for (int row = first_row; row < last_row; row++) {
        RowCache *c = ensure_row_cache(r, view, row);
        if (!c) continue;
        float baseline_y = PAD_TOP_PX
                         + (float)(row - view->v_scroll) * r->line_h
                         + r->ascent;
        draw_row(r, view, c, baseline_y);
        if (view->show_invisibles)
            draw_eol_markers(r, view, c, row, baseline_y);
    }

    if (view->caret_row >= first_row && view->caret_row < last_row) {
        RowCache *c = ensure_row_cache(r, view, view->caret_row);
        if (c) {
            float x = PAD_LEFT_PX
                    + brd_grid_col_to_x(c->spans, c->span_count,
                                        (uint32_t)view->caret_col, c->line_len)
                    - (float)view->h_scroll * r->cell_w;
            if (x >= PAD_LEFT_PX - 1.0f && x < (float)r->width) {
                float y = PAD_TOP_PX
                        + (float)(view->caret_row - view->v_scroll) * r->line_h;
                brd_d2d_target_fill_rect(r->rt, x, y + 1.0f,
                                         2.0f, r->line_h - 2.0f,
                                         r->brush_caret);
            }
        }
    }

    HRESULT hr = brd_d2d_target_end_draw(r->rt);
    if (hr == D2DERR_RECREATE_TARGET)
        release_device_resources(r);
}

/* ── cursor primitives ─────────────────────────────────────────────── */

static int d2d_pixel_to_col(EditRenderer *r, const BrdView *view,
                            int row, float client_x)
{
    RowCache *c = ensure_row_cache(r, view, row);
    if (!c) return 0;
    float x = client_x - PAD_LEFT_PX + (float)view->h_scroll * r->cell_w;
    return (int)brd_grid_pixel_to_col(c->spans, c->span_count, x, c->line_len);
}

static int d2d_col_step(EditRenderer *r, const BrdView *view,
                        int row, int col, int dir)
{
    RowCache *c = ensure_row_cache(r, view, row);
    if (!c) return col;
    return (int)brd_grid_col_step(c->spans, c->span_count, c->line_len,
                                  (uint32_t)col, dir);
}

static float d2d_col_to_x(EditRenderer *r, const BrdView *view,
                          int row, int col)
{
    RowCache *c = ensure_row_cache(r, view, row);
    if (!c) return 0.0f;
    return PAD_LEFT_PX
         + brd_grid_col_to_x(c->spans, c->span_count, (uint32_t)col, c->line_len)
         - (float)view->h_scroll * r->cell_w;
}

/* ── vtable plumbing ───────────────────────────────────────────────── */

static void d2d_destroy(EditRenderer *r)
{
    if (!r) return;
    release_device_resources(r);
    for (int i = 0; i < FONT_COUNT; i++)
        brd_dw_text_format_release(r->fmt[i]);
    brd_dw_render_params_release(r->rp);
    brd_dw_factory_release(r->dw);
    brd_d2d_factory_release(r->d2d);
    for (int i = 0; i < CACHE_SLOTS; i++) {
        free(r->rows[i].spans);
        free(r->rows[i].slice_cl);
        free(r->rows[i].u16);
        free(r->rows[i].segs);
    }
    free(r->draw_cl);
    free(r->mets);
    free(r);
}

static EditRenderer *d2d_create(HWND hwnd, UINT dpi)
{
    EditRenderer *r = (EditRenderer *)calloc(1, sizeof(EditRenderer));
    if (!r) return NULL;
    r->hwnd = hwnd;
    r->dpi  = dpi;

    if (FAILED(brd_d2d_factory_create(&r->d2d))
        || FAILED(brd_dw_factory_create(&r->dw)))
        goto fail;
    r->rp = brd_dw_build_render_params(r->dw);

    r->font_px = FONT_PT * (float)dpi / 72.0f;
    rebuild_fonts(r);
    if (!r->fmt[FONT_BASE] || r->cell_w <= 0.0f)
        goto fail;

    RECT rc;
    GetClientRect(hwnd, &rc);
    r->width  = (UINT)rc.right;
    r->height = (UINT)rc.bottom;
    if (!create_device_resources(r))
        goto fail;
    return r;

fail:
    d2d_destroy(r);
    return NULL;
}

static void d2d_resize(EditRenderer *r, UINT width, UINT height)
{
    r->width  = width;
    r->height = height;
    if (r->rt)
        brd_d2d_target_resize(r->rt, width, height);
    for (int i = 0; i < CACHE_SLOTS; i++)
        r->rows[i].valid = false;
}

static void d2d_set_dpi(EditRenderer *r, UINT dpi)
{
    if (r->dpi == dpi) return;
    r->dpi    = dpi;
    r->font_px = FONT_PT * (float)dpi / 72.0f;
    rebuild_fonts(r);
    win_log(WIN_LOG_INFO, "dpi changed: %u, font %.1f px, cell %.3f",
            dpi, r->font_px, r->cell_w);
}

static void d2d_get_geometry(EditRenderer *r, float *out_cw, float *out_ch,
                             float *out_pad_left, float *out_pad_top,
                             float *out_pad_right)
{
    *out_cw       = r ? r->cell_w  : 8.0f;
    *out_ch       = r ? r->line_h : 16.0f;
    *out_pad_left = PAD_LEFT_PX;
    *out_pad_top  = PAD_TOP_PX;
    *out_pad_right = r ? PAD_RIGHT_CELLS * r->cell_w : 16.0f;
}

static const EditRendererVtbl k_vtbl = {
    d2d_create,
    d2d_destroy,
    d2d_resize,
    d2d_set_dpi,
    d2d_draw,
    d2d_get_geometry,
    d2d_pixel_to_col,
    d2d_col_step,
    d2d_col_to_x,
};

const EditRendererVtbl *win_edit_renderer_d2d(void)
{
    return &k_vtbl;
}