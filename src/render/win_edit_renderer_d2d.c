#define _CRT_SECURE_NO_WARNINGS
#include "win_edit_renderer.h"
#include "wrap/win_d2d_wrap.h"
#include "platform/win32/win_log.h"
#include "core/brd_grid.h"
#include "core/brd_eaw.h"
#include "core/brd_wtf8.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

/*
 * win_edit_renderer_d2d.c — HwndRenderTarget backend (D2D 1.0 / DWrite
 * 1.0, Windows 7 base).
 *
 * Frame: Clear -> [gutter fill: reserved, width 0] -> [row/column/
 * selection fills: reserved] -> glyphs -> EOL markers -> caret.
 *
 * Per-row span cache keyed (row, doc_id, h_scroll, viewport, content_version,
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
#define GUTTER_MIN_DIGITS  5       /* 4-digit line numbers + 1 reserve */
#define SLICE_MARGIN_CELLS 4
#define CACHE_SLOTS        256

enum { FONT_BASE = 0, FONT_CJK = 1, FONT_SYMBOL = 2, FONT_COUNT = 3 };

static const WCHAR *k_font_candidates[FONT_COUNT][5] = {
    { L"Consolas", L"Cascadia Code", L"Courier New", NULL },
    { L"Meiryo", L"Yu Gothic", L"MS Gothic", L"Segoe UI", NULL },
    { L"Segoe UI Symbol", L"Segoe UI", NULL },
};

static WCHAR g_font_families[FONT_COUNT][64];

static const BrdColor COL_BG       = { 1.0f, 1.0f, 1.0f, 1.0f };
static const BrdColor COL_TEXT     = { 0.0f, 0.0f, 0.0f, 1.0f };
static const BrdColor COL_CARET    = { 0.0f, 0.0f, 0.0f, 1.0f };
static const BrdColor COL_DIM      = { 0.55f, 0.55f, 0.55f, 1.0f };
static const BrdColor COL_GUTTER   = { 0.94f, 0.94f, 0.94f, 1.0f };
static const BrdColor COL_SEL      = { 0.678f, 0.839f, 1.0f, 1.0f };
static const BrdColor COL_XHAIR    = { 0.937f, 0.937f, 0.937f, 0.5f };
static const BrdColor COL_CARET_BLK = { 0.0f, 0.0f, 0.0f, 0.45f };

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
    uint32_t line_cells;
    bool     covers_end;   /* the slice includes the line's last cluster */
    uint32_t doc_id;    /* not the pointer: malloc recycles addresses */
    const BrdDoc *doc;

    BrdSpan         *spans;
    uint32_t         span_count, span_cap;
    BrdSliceCluster *slice_cl;
    uint32_t         cl_count, cl_cap;
    uint16_t        *u16;
    uint32_t         u16_len, u16_cap;
    RowSegment      *segs;
    uint32_t         seg_count, seg_cap;

    uint32_t         far_col;   /* last out-of-slice column looked up    */
    float            far_x;     /* its exact line-relative px            */
} RowCache;

struct EditRenderer {
    BrdD2DFactory  *d2d;
    BrdDWFactory    *dw;
    BrdRenderParams *rp;
    BrdTextFormat   *fmt[FONT_COUNT];
    BrdRenderTarget *rt;
    BrdBrush        *brush_text, *brush_bg, *brush_caret, *brush_dim;
    BrdBrush        *brush_gutter;
    BrdBrush        *brush_sel, *brush_xhair, *brush_caret_blk;

    UINT     dpi;
    float    font_pt;
    float    font_px;
    float    cell_w, line_h, ascent;
    float    font_ascent[FONT_COUNT];   /* baseline per font slot      */
    uint32_t font_version;
    bool     show_gutter;
    HWND     hwnd;
    UINT     width, height;

    RowCache         rows[CACHE_SLOTS];
    BrdGlyphCluster  *draw_cl;
    uint32_t          draw_cl_cap;
    BrdClusterMetrics *mets;
    uint32_t          mets_cap;
    uint32_t          slice_overflows;
    int32_t   caretclip_row, caretclip_col, caretclip_scroll;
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

/* Gutter width in px: line-number digits (>= GUTTER_MIN_DIGITS) plus
 * one cell of padding on each side. */
static float gutter_w(const EditRenderer *r, const BrdDoc *doc)
{
    int lines = doc ? doc->line_count : 1;
    int digits = GUTTER_MIN_DIGITS;
    while (lines >= 100) {
        lines /= 10;
        digits++;
    }
    return (float)(digits + 2) * r->cell_w;
}

/* Gutter width as used by layout: 0 when the gutter is off (preview). */
static float gutter_w_on(const EditRenderer *r, const BrdDoc *doc)
{
    return r->show_gutter ? gutter_w(r, doc) : 0.0f;
}

/* Client x where span coordinates (cells from the line start) begin. */
static float origin_x(const EditRenderer *r, const BrdView *view)
{
    return gutter_w_on(r, view->doc) + PAD_LEFT_PX
         - (float)view->h_scroll * r->cell_w;
}

static uint32_t viewport_cells(const EditRenderer *r, const BrdDoc *doc)
{
    float w = (float)r->width - gutter_w_on(r, doc) - PAD_LEFT_PX
            - PAD_RIGHT_CELLS * r->cell_w;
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
    /* BMP symbols/emoji (2600–27BF: ✅❤⌨…) astral emoji: Segoe UI
     * Symbol slot, BEFORE the 2E80 gate — the gate must not swallow
     * them into the base font: a fallback raised inside a Consolas
     * layout lifts the whole segment's line baseline */
    if ((cp >= 0x1F000u && cp <= 0x1FAFFu)
        || (cp >= 0x2600u && cp <= 0x27BFu))
        return FONT_SYMBOL;
    if (cp >= 0x2E80u && brd_eaw_cells(cp) == 2u)
        return FONT_CJK;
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
    brd_d2d_brush_release(r->brush_gutter); r->brush_gutter = NULL;
    brd_d2d_brush_release(r->brush_sel);        r->brush_sel        = NULL;
    brd_d2d_brush_release(r->brush_xhair);      r->brush_xhair      = NULL;
    brd_d2d_brush_release(r->brush_caret_blk);  r->brush_caret_blk  = NULL;
    brd_d2d_target_release(r->rt);
    r->rt = NULL;
}

static bool create_standard_brushes(EditRenderer *r)
{
    return SUCCEEDED(brd_d2d_target_create_brush(r->rt, COL_TEXT,
                                                 &r->brush_text))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, COL_BG,
                                                 &r->brush_bg))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, COL_CARET,
                                                 &r->brush_caret))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, COL_DIM,
                                                 &r->brush_dim))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, COL_GUTTER,
                                                 &r->brush_gutter))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, COL_SEL,
                                                 &r->brush_sel))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, COL_XHAIR,
                                                 &r->brush_xhair))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, COL_CARET_BLK,
                                                 &r->brush_caret_blk));
}

static bool create_device_resources(EditRenderer *r)
{
    RECT rc;
    GetClientRect(r->hwnd, &rc);
    HRESULT hr = brd_d2d_create_hwnd_target(
        r->d2d, r->hwnd, (UINT32)rc.right, (UINT32)rc.bottom, r->rp, &r->rt);
    if (FAILED(hr)) return false;
    if (!create_standard_brushes(r)) {
        release_device_resources(r);
        return false;
    }
    return true;
}

static void pick_font_families(EditRenderer *r)
{
    for (int i = 0; i < FONT_COUNT; i++) {
        UINT32 n = 0;
        while (k_font_candidates[i][n] != NULL) n++;
        int pick = brd_dw_pick_font_family(r->dw, k_font_candidates[i], n);
        const WCHAR *name = pick >= 0
            ? k_font_candidates[i][pick] : k_font_candidates[i][0];
        wcsncpy(g_font_families[i], name, 63);
        g_font_families[i][63] = 0;
        win_log(WIN_LOG_INFO, "font slot %d: '%ls'%s", i,
                g_font_families[i], pick < 0 ? " (not found, default)" : "");
    }
}

static void rebuild_fonts(EditRenderer *r)
{
    LARGE_INTEGER ptc;
    QueryPerformanceCounter(&ptc);
    for (int i = 0; i < FONT_COUNT; i++) {
        brd_dw_text_format_release(r->fmt[i]);
        r->fmt[i] = NULL;
        brd_dw_create_text_format(r->dw, g_font_families[i],
                                  r->font_px, &r->fmt[i]);
        brd_dw_measure_ascent(r->dw, r->fmt[i], &r->font_ascent[i]);
    }
    brd_dw_measure_cell(r->dw, r->fmt[FONT_BASE],
                        &r->cell_w, &r->line_h, &r->ascent);
    win_log(WIN_LOG_INFO, "ascent: %.2f / %.2f / %.2f",
            r->font_ascent[0], r->font_ascent[1], r->font_ascent[2]);
    if (win_log_prof())
        win_log(WIN_LOG_INFO, "prof: rebuild fonts %.1f ms",
                win_log_prof_ms(ptc));
    r->font_version++;

    for (int i = 0; i < CACHE_SLOTS; i++)
        r->rows[i].valid = false;
}

/* ── row cache: spans with coerced cells ───────────────────────────── */

static bool cp_is_format(uint32_t cp)
{
    return cp == 0x200Bu || cp == 0x200Cu || cp == 0x200Du
        || cp == 0xFEFFu
        || (cp >= 0xFE00u && cp <= 0xFE0Fu)
        || (cp >= 0x2060u && cp <= 0x206Fu)
        || (cp >= 0xE0000u && cp <= 0xE007Fu);
}

BrdCoerceCells brd_render_coerce_cells(uint32_t map_cells, float measured_px,
                                       float cell_w, uint32_t cp,
                                       bool single_unit)
{
    BrdCoerceCells r = { map_cells, false };
    if (map_cells >= 2u) return r;

    float need = cell_w > 0.0f ? measured_px / cell_w : 1.0f;
    bool can = single_unit && cp >= 0x20u
            && !(cp >= 0xD800u && cp <= 0xDFFFu)   /* lone surrogate unit */
            && !cp_is_format(cp);
    if (can && need >= 1.5f) {
        r.cells = 1;
        r.substitute = true;
        return r;
    }

    uint32_t cells = (uint32_t)lroundf(need);
    if (cells > 2u) cells = 2u;
    if (cells == 0u) cells = 1u;
    r.cells = cells;
    return r;
}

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

    /* walk DW cluster metrics and our slice clusters together; the
     * metrics are SEGMENT-relative (the layout was built from the
     * segment text), so are the cluster positions below */
    uint32_t dw_i = 0, dw_pos = 0;
    uint32_t wide_count = 0;
    float left = c->spans[seg->first_cl].left;

    for (uint32_t k = 0; k < seg->cl_count; k++) {
        uint32_t i = seg->first_cl + k;
        uint32_t cl_start = c->slice_cl[i].u16_off - seg->u16_off;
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
        else {
            uint32_t off = c->slice_cl[i].u16_off;
            uint32_t len = c->slice_cl[i].u16_len;
            BrdCoerceCells cc = brd_render_coerce_cells(
                ents[ent_base + k].cells, w, r->cell_w,
                len > 0 ? c->u16[off] : 0u,
                len == 1 && c->slice_cl[i].marker == 0);
            cells = cc.cells;
            if (cc.substitute) {
                /* shaped fallback cluster wider than the mono grid:
                 * draw one dim marker instead of overlapping the next
                 * cluster; the unit count stays, so all offsets hold */
                if (len > 0) {
                    c->u16[off] = 0x00D7;              /* × */
                    for (uint32_t u = 1; u < len; u++)
                        c->u16[off + u] = 0x200B;      /* ZWSP */
                }
                c->slice_cl[i].marker = 4;
            }
        }

        c->spans[i].byte_off  = ents[ent_base + k].byte_off;
        c->spans[i].byte_len  = ents[ent_base + k].byte_len;
        c->spans[i].left      = left;
        c->spans[i].width     = (float)cells * r->cell_w;
        c->spans[i].cells     = (uint16_t)cells;
        c->spans[i].pad       = 0;
        left += c->spans[i].width;
        if (cells >= 2u) wide_count++;
        if (win_log_get_level() >= WIN_LOG_TRACE)
            win_log(WIN_LOG_TRACE,
                    "  seg cl %u: measured %.2f covered=%d -> cells %u",
                    i, w, (int)covered, cells);
    }

    if (wide_count && win_log_get_level() >= WIN_LOG_DEBUG)
        win_log(WIN_LOG_TRACE, "row %d: %u wide clusters coerced",
                c->row, wide_count);

    brd_dw_text_layout_release(layout);
}

/* prof (BRED4_PROFILE): per-frame row-rebuild accumulators, reset by paint */
static uint32_t prof_rows_built;
static double   prof_rows_ms;

static RowCache *ensure_row_cache(EditRenderer *r, const BrdView *view, int row)
{
    if (row < 0 || row >= view->doc->line_count) return NULL;
    RowCache *c = &r->rows[(uint32_t)row % CACHE_SLOTS];
    if (c->valid && c->row == row && c->invis == view->show_invisibles
        && c->doc == view->doc
        && c->doc_id == view->doc->doc_id
        && c->h_scroll == view->h_scroll
        && c->span_cells == viewport_cells(r, view->doc)
        && c->version == view->doc->content_version
        && c->font_version == r->font_version)
        return c;

    LARGE_INTEGER ptc = { 0 };
    bool prof = win_log_prof() != 0;
    if (prof) QueryPerformanceCounter(&ptc);

    uint32_t first     = view->h_scroll > 0 ? (uint32_t)view->h_scroll : 0;
    uint32_t span      = viewport_cells(r, view->doc);

    BrdDeriv *d = brd_grid_ensure_map(view->doc, row, first, span);
    if (!d) return NULL;

    BrdLineBytes lb = brd_doc_line_bytes(view->doc, row);
    uint32_t off = 0, len = 0;
    brd_grid_slice(d, first, span, SLICE_MARGIN_CELLS, &off, &len);

    c->row          = row;
    c->invis        = view->show_invisibles;
    c->doc          = view->doc;
    c->doc_id       = view->doc->doc_id;
    c->h_scroll     = view->h_scroll;
    c->span_cells   = span;
    c->version      = view->doc->content_version;
    c->font_version = r->font_version;
    c->line_len     = lb.len;
    c->line_cells   = brd_grid_line_cells(view->doc, row);
    c->covers_end   = off + len == lb.len;
    c->valid        = false;

    if (len == 0 || d->count == 0) {
        c->span_count = 0;
        c->cl_count   = 0;
        c->seg_count  = 0;
        c->u16_len    = 0;
        c->far_col    = UINT32_MAX;
        c->valid      = true;
        if (prof) {
            prof_rows_ms += win_log_prof_ms(ptc);
            prof_rows_built++;
        }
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
    if (n != n_cl) {
        win_log(WIN_LOG_DEBUG,
                "row %d: utf16 clusters %u != map %u (off %u len %u)",
                row, n, n_cl, off, len);
        return NULL;
    }
    c->cl_count   = n;
    c->span_count = n;
    c->u16_len    = c->slice_cl[n - 1].u16_off + c->slice_cl[n - 1].u16_len;
    c->far_col    = UINT32_MAX;

    const BrdCmapEntry *ents = d->clusters + lo;

    if (d->all_simple) {
        for (uint32_t i = 0; i < n; i++) {
            c->spans[i].byte_off = ents[i].byte_off;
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
        /* segments: contiguous runs of clusters in the same font; spans
         * chain cumulatively from the first segment's EAW anchor so a
         * mid-slice coercion divergence can never open a gap or overlap
         * between segments */
        float cursor = (float)ents[0].first_cell * r->cell_w;
        c->seg_count = 0;
        for (uint32_t i = 0; i < n; ) {
            uint8_t slot = cluster_font_slot(lb.ptr + off, len,
                                             c->slice_cl[i].byte_off);
            uint32_t j = i;
            while (j + 1 < n
                   && cluster_font_slot(lb.ptr + off, len,
                                        c->slice_cl[j + 1].byte_off)
                      == slot)
                j++;

            RowSegment *seg = &c->segs[c->seg_count++];
            seg->u16_off  = c->slice_cl[i].u16_off;
            seg->u16_len  = c->slice_cl[j].u16_off
                          + c->slice_cl[j].u16_len - seg->u16_off;
            seg->first_cl = i;
            seg->cl_count = j - i + 1;
            seg->slot     = slot;

            c->spans[i].left = cursor;
            coerce_segment(r, c, seg, ents, i);
            cursor = c->spans[j].left + c->spans[j].width;
            i = j + 1;
        }
    }

    /* acceptance counter: a layout must never exceed the slice        */
    uint32_t slice_cells = (ents[n_cl - 1].first_cell + ents[n_cl - 1].cells)
                         - ents[0].first_cell;
    if (slice_cells > span + 2u * SLICE_MARGIN_CELLS + 8u) {
        r->slice_overflows++;
        win_log(WIN_LOG_DEBUG,
                "row %d: layout %u cells exceeds slice (span %u)",
                row, slice_cells, span);
    }

    win_log(WIN_LOG_TRACE,
            "row %d built: spans %u clusters %u segs %u len %u first_left %.1f last_right %.1f",
            row, c->span_count, c->cl_count, c->seg_count, c->line_len,
            c->spans[0].left,
            c->spans[c->span_count - 1].left + c->spans[c->span_count - 1].width);

    if (win_log_get_level() >= WIN_LOG_TRACE) {
        for (uint32_t i = 0; i < c->span_count; i++)
            win_log(WIN_LOG_TRACE,
                    "row %d span[%u]: off=%u cells=%u left=%.1f w=%.1f",
                    row, i, c->spans[i].byte_off, c->spans[i].cells,
                    c->spans[i].left, c->spans[i].width);
    }

    c->valid = true;
    if (prof) {
        prof_rows_ms += win_log_prof_ms(ptc);
        prof_rows_built++;
    }
    return c;
}

/* ── frame ─────────────────────────────────────────────────────────── */

static void fill_draw_cl(EditRenderer *r, RowCache *c, RowSegment *s)
{
    if (!grow((void **)&r->draw_cl, &r->draw_cl_cap, s->cl_count,
              sizeof(BrdGlyphCluster)))
        return;
    for (uint32_t k = 0; k < s->cl_count; k++) {
        uint32_t i = s->first_cl + k;
        r->draw_cl[k].text_pos = c->slice_cl[i].u16_off - s->u16_off;
        r->draw_cl[k].left     = c->spans[i].left;
        r->draw_cl[k].cols     = c->spans[i].cells;
        r->draw_cl[k].dim      = c->slice_cl[i].marker != 0;
        r->draw_cl[k].comp_cells = c->slice_cl[i].comp_count
                               ? c->slice_cl[i].comp_cells : NULL;
        r->draw_cl[k].comp_u16   = c->slice_cl[i].comp_count
                               ? c->slice_cl[i].comp_u16 : NULL;
        r->draw_cl[k].comp_count = c->slice_cl[i].comp_count;
    }
}

static BrdTextLayout *make_seg_layout(EditRenderer *r, RowCache *c,
                                      RowSegment *seg)
{
    BrdTextLayout *layout = NULL;
    if (FAILED(brd_dw_create_text_layout(
            r->dw, c->u16 + seg->u16_off, seg->u16_len,
            r->fmt[seg->slot], (float)r->width, r->line_h, &layout)))
        return NULL;
    return layout;
}

static void draw_row(EditRenderer *r, const BrdView *view, RowCache *c,
                     float top_y)
{
    float x0 = origin_x(r, view);
    /* the paint anchor is the row's base-font baseline; per-run, not
     * per-segment: DWrite fallback fonts inflating a segment layout's
     * line ascent must not shift that segment down */
    float row_baseline = top_y + r->font_ascent[FONT_BASE];

    for (uint32_t s = 0; s < c->seg_count; s++) {
        RowSegment *seg = &c->segs[s];
        if (seg->cl_count == 0) continue;
        fill_draw_cl(r, c, seg);
        BrdTextLayout *layout = make_seg_layout(r, c, seg);
        if (!layout) continue;
        brd_dw_draw_grid_text(r->rt, layout, x0, row_baseline,
                              r->brush_text, r->brush_dim,
                              r->draw_cl, seg->cl_count, r->cell_w);
        brd_dw_text_layout_release(layout);
    }
}

/* Line-relative px of a byte column. In-span columns resolve from the
 * drawn (coerced) spans; beyond the line end, the drawn span end wins
 * when the slice reaches the line's last cluster, else the whole-line
 * cell count stands in (the map only covers a viewport window there). */
static float line_end_x(const EditRenderer *r, const RowCache *c)
{
    /* the drawn (coerced) span end is the truth when the slice reaches
     * the line's last cluster: the doc cell count can lag it (a
     * halfwidth voicing mark keeps its own mono-cell advance), and the
     * EOL markers must never sit inside drawn content */
    if (c->covers_end && c->span_count > 0)
        return c->spans[c->span_count - 1].left
             + c->spans[c->span_count - 1].width;
    return (float)c->line_cells * r->cell_w;
}

static float row_col_x(EditRenderer *r, const BrdView *view, int row,
                       RowCache *c, uint32_t col)
{
    if (col == 0) return 0.0f;
    if (col >= c->line_len)
        return line_end_x(r, c);
    if (c->span_count == 0)
        return line_end_x(r, c);

    uint32_t last     = c->span_count - 1;
    uint32_t slice_hi = c->spans[last].byte_off + c->spans[last].byte_len;
    if (col >= c->spans[0].byte_off && col < slice_hi)
        return brd_grid_col_to_x(c->spans, c->span_count, col, c->line_len);

    /* column outside the slice: exact cell via the line's landmarks so
     * caret/selection geometry holds before the scroll catches up */
    if (c->far_col == col) return c->far_x;
    uint32_t cell = brd_grid_cell_of_col(view->doc, row, col);
    c->far_col = col;
    c->far_x   = (float)cell * r->cell_w;
    return c->far_x;
}

static void draw_eol_markers(EditRenderer *r, const BrdView *view,
                             RowCache *c, int row, float top_y)
{
    BrdLine *line = brd_doc_line(view->doc, row);
    uint16_t marks[2];
    uint32_t n = 0;
    if (line->eol == BRD_EOL_LF || line->eol == BRD_EOL_CRLF)
        marks[n++] = 0x2193;                       /* downwards arrow  */
    if (line->eol == BRD_EOL_CR || line->eol == BRD_EOL_CRLF)
        marks[n++] = 0x2190;                       /* leftwards arrow   */
    if (n == 0) return;

    float line_end = row_col_x(r, view, row, c, c->line_len);
    float x = origin_x(r, view) + line_end;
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
        cl[i].comp_cells = NULL;
        cl[i].comp_u16   = NULL;
        cl[i].comp_count = 0;
    }
    brd_dw_draw_grid_text(r->rt, layout, x,
                          top_y + r->font_ascent[FONT_BASE],
                          r->brush_dim, NULL, cl, n, r->cell_w);
    brd_dw_text_layout_release(layout);
}

/* Gutter: filled band + right-aligned 1-based line numbers. Painted
 * after the text so glyphs scrolled under it stay covered. */
static void draw_gutter(EditRenderer *r, const BrdView *view,
                        int first_row, int last_row)
{
    float gw = gutter_w_on(r, view->doc);
    if (gw <= 0.0f) return;
    brd_d2d_target_fill_rect(r->rt, 0.0f, 0.0f, gw, (float)r->height,
                             r->brush_gutter);

    WCHAR num[16];
    BrdGlyphCluster cl[16];
    for (int row = first_row; row < last_row; row++) {
        int len = swprintf(num, 16, L"%d", row + 1);
        if (len <= 0) continue;
        for (int i = 0; i < len; i++) {
            cl[i].text_pos = (uint32_t)i;
            cl[i].left     = (float)i * r->cell_w;
            cl[i].cols     = 1;
            cl[i].comp_cells = NULL;
            cl[i].comp_u16   = NULL;
            cl[i].comp_count = 0;
        }
        BrdTextLayout *layout = NULL;
        if (FAILED(brd_dw_create_text_layout(r->dw, num, (uint32_t)len,
                                             r->fmt[FONT_BASE], gw,
                                             r->line_h, &layout)))
            continue;
        float top_y = PAD_TOP_PX
                    + (float)(row - view->v_scroll) * r->line_h;
        brd_dw_draw_grid_text(r->rt, layout,
                              gw - ((float)len + 1.0f) * r->cell_w,
                              top_y + r->font_ascent[FONT_BASE],
                              r->brush_dim, NULL, cl, (uint32_t)len,
                              r->cell_w);
        brd_dw_text_layout_release(layout);
    }
}

/* ── frame fills ────────────────────────────────────────────────────── */
/*
 * Selection highlight, crosshair bands and the caret are computed once
 * per frame here; paint() draws them in layer order (crosshair below
 * everything, selection below glyphs, caret on top) and the diagnostics
 * method hands the same geometry to tests.
 */

#define MAX_FRAME_FILLS 256

static float row_top_y(const EditRenderer *r, const BrdView *view, int row)
{
    return PAD_TOP_PX + (float)(row - view->v_scroll) * r->line_h;
}

/* Caret placement in client px: x and the width of the cluster under
 * it. STREAM derives from the row cache (col_step gives the next
 * boundary); BLOCK uses the caret CELL directly. width 0 = past the
 * line end. */
static void caret_geom(EditRenderer *r, const BrdView *view,
                       float *out_x, float *out_w)
{
    if (view->sel_mode == BRD_SEL_BLOCK) {
        *out_x = origin_x(r, view) + (float)view->caret_cell * r->cell_w;
        *out_w = r->cell_w;
        return;
    }
    RowCache *c = ensure_row_cache(r, view, view->caret_row);
    if (!c) { *out_x = 0.0f; *out_w = 0.0f; return; }
    float x = origin_x(r, view) + row_col_x(r, view, view->caret_row, c,
                                           (uint32_t)view->caret_col);
    uint32_t next = brd_grid_col_step(c->spans, c->span_count, c->line_len,
                                      (uint32_t)view->caret_col, +1);
    *out_x = x;
    *out_w = next > (uint32_t)view->caret_col
        ? origin_x(r, view) + row_col_x(r, view, view->caret_row, c, next) - x
        : 0.0f;
}

static void push_fill(BrdFillRect *out, uint32_t cap, uint32_t *n,
                      uint8_t kind, int row, float x, float y,
                      float w, float h)
{
    if (*n >= cap) return;
    out[*n].kind = kind;
    out[*n].row  = row;
    out[*n].x = x;  out[*n].y = y;
    out[*n].w = w;  out[*n].h = h;
    (*n)++;
}

static uint32_t compute_fills(EditRenderer *r, const BrdView *view,
                              BrdFillRect *out, uint32_t cap)
{
    uint32_t n = 0;
    int first_row = view->v_scroll;
    int last_row  = first_row + (int)viewport_rows(r);
    if (last_row > view->doc->line_count)
        last_row = view->doc->line_count;
    float gw = gutter_w_on(r, view->doc);
    bool caret_on = view->caret_row >= first_row
                 && view->caret_row <= first_row + (int)viewport_rows(r);

    float cx = 0.0f, cwd = 0.0f;
    bool caret_x_on = false;
    if (caret_on) {
        caret_geom(r, view, &cx, &cwd);
        caret_x_on = cx >= gw + PAD_LEFT_PX;
        if (caret_x_on && cx + cwd > (float)r->width) {
            caret_x_on = false;
            if (r->caretclip_row != view->caret_row
                || r->caretclip_col != view->caret_col
                || r->caretclip_scroll != view->h_scroll) {
                r->caretclip_row    = view->caret_row;
                r->caretclip_col    = view->caret_col;
                r->caretclip_scroll = view->h_scroll;
                win_log(WIN_LOG_DEBUG,
                        "hwnd %p: caret %d:%d out of clip (x %.0f w %.0f"
                        " scroll %d cells %u width %u)",
                        (void *)r->hwnd, view->caret_row, view->caret_col,
                        cx, cwd, view->h_scroll,
                        viewport_cells(r, view->doc), r->width);
            }
        }
    }

    if (view->show_crosshair && caret_on) {
        push_fill(out, cap, &n, BRD_FILL_XHAIR_ROW, view->caret_row,
                  gw, row_top_y(r, view, view->caret_row),
                  (float)r->width - gw, r->line_h);
        if (caret_x_on)
            push_fill(out, cap, &n, BRD_FILL_XHAIR_COL, view->caret_row,
                      cx, 0.0f, r->cell_w, (float)r->height);
    }

    if (view->has_selection && view->sel_mode == BRD_SEL_STREAM) {
        /* per-row: the covered columns of each row plus its EOL zone,
         * not to the viewport edge (VS Code style) */
        int r0 = view->sel_row0 >= first_row ? view->sel_row0 : first_row;
        int r1 = view->sel_row1 < last_row ? view->sel_row1 : last_row - 1;
        for (int row = r0; row <= r1; row++) {
            RowCache *c = ensure_row_cache(r, view, row);
            if (!c) continue;
            uint32_t c0 = row == view->sel_row0
                        ? (uint32_t)view->sel_col0 : 0u;
            uint32_t c1 = row == view->sel_row1
                        ? (uint32_t)view->sel_col1 : c->line_len;
            bool eol_included = row < view->sel_row1;
            float xa = origin_x(r, view) + row_col_x(r, view, row, c, c0);
            float xb = origin_x(r, view) + row_col_x(r, view, row, c, c1);
            if (view->show_invisibles && eol_included) {
                BrdLine *line = brd_doc_line(view->doc, row);
                uint32_t marks = 0;
                if (line->eol == BRD_EOL_LF || line->eol == BRD_EOL_CRLF)
                    marks++;
                if (line->eol == BRD_EOL_CR || line->eol == BRD_EOL_CRLF)
                    marks++;
                xb += (float)marks * r->cell_w;
            }
            if (xb > xa)
                push_fill(out, cap, &n, BRD_FILL_SEL, row, xa,
                          row_top_y(r, view, row), xb - xa, r->line_h);
        }
    } else if (view->has_selection && view->sel_mode == BRD_SEL_BLOCK) {
        int r0 = view->blk_r0 >= first_row ? view->blk_r0 : first_row;
        int r1 = view->blk_r1 < last_row ? view->blk_r1 : last_row - 1;
        float xa = origin_x(r, view) + (float)view->blk_c0 * r->cell_w;
        float w  = (float)(view->blk_c1 - view->blk_c0) * r->cell_w;
        for (int row = r0; row <= r1; row++)
            push_fill(out, cap, &n, BRD_FILL_SEL, row, xa,
                      row_top_y(r, view, row), w, r->line_h);
    }

    if (caret_on && caret_x_on) {
        bool block = view->sel_mode == BRD_SEL_BLOCK
                  || (view->overwrite && cwd > 0.0f);
        if (block)
            push_fill(out, cap, &n, BRD_FILL_CARET, view->caret_row,
                      cx, row_top_y(r, view, view->caret_row),
                      cwd, r->line_h);
        else
            push_fill(out, cap, &n, BRD_FILL_CARET, view->caret_row,
                      cx, row_top_y(r, view, view->caret_row) + 1.0f,
                      2.0f, r->line_h - 2.0f);
    }
    return n;
}

static void d2d_paint_rows(EditRenderer *r, const BrdView *view)
{
    static bool prof_first_frame = true;
    LARGE_INTEGER ptc = { 0 };
    bool prof_frame = win_log_prof() != 0;
    if (prof_frame) {
        QueryPerformanceCounter(&ptc);
        prof_rows_built = 0;
        prof_rows_ms = 0.0;
    }

    uint32_t vrows = viewport_rows(r);
    int first_row = view->v_scroll;
    int last_row  = first_row + (int)vrows;
    if (last_row > view->doc->line_count)
        last_row = view->doc->line_count;

    brd_d2d_target_begin_draw(r->rt);
    brd_d2d_target_clear(r->rt, COL_BG);

    BrdFillRect fills[MAX_FRAME_FILLS];
    uint32_t nf = compute_fills(r, view, fills, MAX_FRAME_FILLS);

    /* selection highlight below, crosshair bands above it — the bands
     * stay readable over the selection; caret is painted topmost */
    for (uint32_t i = 0; i < nf; i++) {
        const BrdFillRect *f = &fills[i];
        if (f->kind != BRD_FILL_SEL) continue;
        brd_d2d_target_fill_rect(r->rt, f->x, f->y, f->w, f->h,
                                 r->brush_sel);
    }
    for (uint32_t i = 0; i < nf; i++) {
        const BrdFillRect *f = &fills[i];
        if (f->kind != BRD_FILL_XHAIR_ROW && f->kind != BRD_FILL_XHAIR_COL)
            continue;
        brd_d2d_target_fill_rect(r->rt, f->x, f->y, f->w, f->h,
                                 r->brush_xhair);
    }

    for (int row = first_row; row < last_row; row++) {
        RowCache *c = ensure_row_cache(r, view, row);
        if (!c) continue;
        /* layout->Draw takes the row top; DWrite adds the line
         * baseline itself (ascent) before DrawGlyphRun */
        float top_y = PAD_TOP_PX
                    + (float)(row - view->v_scroll) * r->line_h;
        draw_row(r, view, c, top_y);
        if (view->show_invisibles)
            draw_eol_markers(r, view, c, row, top_y);
    }

    draw_gutter(r, view, first_row, last_row);

    /* end-of-document marker: dim hollow-square glyph on the row after
     * the last line's content and its EOL arrows (the trailing empty
     * line: at the row start). */
    if (view->show_invisibles && view->doc->line_count > 0) {
        int last = view->doc->line_count - 1;
        if (last >= first_row && last <= last_row + 1) {
            float x = origin_x(r, view);
            {
                BrdLine *line = brd_doc_line(view->doc, last);
                RowCache *c = ensure_row_cache(r, view, last);
                uint32_t marks = 0;
                if (c && line) {
                    if (line->eol == BRD_EOL_LF
                        || line->eol == BRD_EOL_CRLF) marks++;
                    if (line->eol == BRD_EOL_CR
                        || line->eol == BRD_EOL_CRLF) marks++;
                    x += row_col_x(r, view, last, c, c->line_len)
                       + (float)marks * r->cell_w;
                }
            }
            if (x < (float)r->width) {
                static const WCHAR k_eof_cp = 0x25A1;    /* WHITE SQUARE */
                BrdTextLayout *layout = NULL;
                if (SUCCEEDED(brd_dw_create_text_layout(
                        r->dw, &k_eof_cp, 1, r->fmt[FONT_SYMBOL],
                        (float)r->width, r->line_h, &layout))) {
                    BrdGlyphCluster cl;
                    cl.text_pos = 0;
                    cl.left     = 0.0f;
                    cl.cols     = 1;
                    cl.dim      = 0;
                    cl.pad[0] = cl.pad[1] = cl.pad[2] = 0;
                    cl.comp_cells = NULL;
                    cl.comp_u16   = NULL;
                    cl.comp_count = 0;
                    float top_y = PAD_TOP_PX
                                + (float)(last - view->v_scroll) * r->line_h
                                + r->font_ascent[FONT_BASE];
                    brd_dw_draw_grid_text(r->rt, layout, x, top_y,
                                          r->brush_dim, NULL, &cl, 1,
                                          r->cell_w);
                    brd_dw_text_layout_release(layout);
                }
            }
        }
    }

    if (view->caret_visible) {
        for (uint32_t i = 0; i < nf; i++) {
            const BrdFillRect *f = &fills[i];
            if (f->kind != BRD_FILL_CARET) continue;
            bool block = f->h >= r->line_h;
            brd_d2d_target_fill_rect(r->rt, f->x, f->y, f->w, f->h,
                                     block ? r->brush_caret_blk
                                           : r->brush_caret);
            if (win_log_get_level() >= WIN_LOG_TRACE)
                win_log(WIN_LOG_TRACE,
                        "caret draw: row=%d col=%d x=%.1f y=%.1f block=%d",
                        view->caret_row, view->caret_col, f->x, f->y,
                        (int)block);
        }
    }

    HRESULT hr = brd_d2d_target_end_draw(r->rt);
    if (hr == D2DERR_RECREATE_TARGET)
        release_device_resources(r);
    if (prof_frame) {
        if (prof_first_frame) {
            prof_first_frame = false;
            win_log(WIN_LOG_INFO, "prof: first frame %.1f ms",
                    win_log_prof_ms(ptc));
        }
        win_log(WIN_LOG_INFO, "prof: frame %.1f ms, rows +%u in %.1f ms",
                win_log_prof_ms(ptc), prof_rows_built, prof_rows_ms);
    }
}

static void d2d_draw(EditRenderer *r, HWND hwnd, const BrdView *view)
{
    (void)hwnd;
    if (!r->rt && !create_device_resources(r)) return;
    d2d_paint_rows(r, view);
}

static void d2d_render_png(EditRenderer *r, const BrdView *view,
                           int first_row, int row_count, const WCHAR *path)
{
    if (!r->rt && !create_device_resources(r)) return;
    if (first_row < 0 || first_row >= view->doc->line_count) return;
    if (row_count <= 0
        || first_row + row_count > view->doc->line_count)
        row_count = view->doc->line_count - first_row;

    UINT32 height = (UINT32)(PAD_TOP_PX + (float)row_count * r->line_h) + 2;
    BrdPNGCanvas *png = NULL;
    if (FAILED(brd_png_canvas_create(r->d2d, r->width, height, &png))) {
        win_log(WIN_LOG_ERROR, "png: canvas create failed");
        return;
    }
    BrdRenderTarget *target = brd_png_canvas_target(png);
    BrdBrush *bt = NULL, *bb = NULL, *bc = NULL, *bd = NULL, *bg = NULL;
    BrdBrush *bs = NULL, *bx = NULL, *bcb = NULL;
    bool brushes_ok =
        SUCCEEDED(brd_d2d_target_create_brush(target, COL_TEXT, &bt))
        && SUCCEEDED(brd_d2d_target_create_brush(target, COL_BG, &bb))
        && SUCCEEDED(brd_d2d_target_create_brush(target, COL_CARET, &bc))
        && SUCCEEDED(brd_d2d_target_create_brush(target, COL_DIM, &bd))
        && SUCCEEDED(brd_d2d_target_create_brush(target, COL_GUTTER, &bg))
        && SUCCEEDED(brd_d2d_target_create_brush(target, COL_SEL, &bs))
        && SUCCEEDED(brd_d2d_target_create_brush(target, COL_XHAIR, &bx))
        && SUCCEEDED(brd_d2d_target_create_brush(target, COL_CARET_BLK, &bcb));

    if (brushes_ok) {
        BrdRenderTarget *rt_save = r->rt;
        BrdBrush *bts = r->brush_text, *bbs = r->brush_bg;
        BrdBrush *bcs = r->brush_caret, *bds = r->brush_dim;
        BrdBrush *bgs = r->brush_gutter;
        BrdBrush *bss = r->brush_sel, *bxs = r->brush_xhair;
        BrdBrush *bcbs = r->brush_caret_blk;
        UINT height_save = r->height;
        r->rt            = target;
        r->brush_text    = bt;
        r->brush_bg      = bb;
        r->brush_caret   = bc;
        r->brush_dim     = bd;
        r->brush_gutter  = bg;
        r->brush_sel     = bs;
        r->brush_xhair   = bx;
        r->brush_caret_blk = bcb;
        r->height        = height;
        BrdView v = *view;
        v.v_scroll = first_row;
        d2d_paint_rows(r, &v);
        r->height = height_save;
        r->rt = rt_save;
        r->brush_text = bts; r->brush_bg = bbs; r->brush_caret  = bcs;
        r->brush_dim  = bds; r->brush_gutter = bgs;
        r->brush_sel  = bss; r->brush_xhair  = bxs;
        r->brush_caret_blk = bcbs;

        if (FAILED(brd_png_canvas_save(png, path)))
            win_log(WIN_LOG_ERROR, "png: save failed");
    }

    brd_d2d_brush_release(bt);
    brd_d2d_brush_release(bb);
    brd_d2d_brush_release(bc);
    brd_d2d_brush_release(bd);
    brd_d2d_brush_release(bg);
    brd_d2d_brush_release(bs);
    brd_d2d_brush_release(bx);
    brd_d2d_brush_release(bcb);
    brd_png_canvas_release(png);
}

static UINT32 d2d_record_row_glyphs(EditRenderer *r, const BrdView *view,
                                    int row, BrdGlyphPos *out, UINT32 max)
{
    RowCache *c = ensure_row_cache(r, view, row);
    if (!c || !out || max == 0) {
        win_log(WIN_LOG_DEBUG, "record row %d: no cache", row);
        return 0;
    }
    if (win_log_get_level() >= WIN_LOG_TRACE)
        win_log(WIN_LOG_TRACE,
                "record row %d: segs=%u spans=%u line_len=%u",
                row, c->seg_count, c->span_count, c->line_len);
    for (UINT32 i = 0; i < max; i++) {
        out[i].valid_left  = -1e6f;
        out[i].valid_right = 1e6f;
    }
    float x0 = origin_x(r, view);
    UINT32 n = 0;
    for (uint32_t s = 0; s < c->seg_count && n < max; s++) {
        RowSegment *seg = &c->segs[s];
        if (seg->cl_count == 0) continue;
        fill_draw_cl(r, c, seg);
        BrdTextLayout *layout = make_seg_layout(r, c, seg);
        if (!layout) {
            win_log(WIN_LOG_DEBUG, "record row %d: seg %u no layout", row, s);
            continue;
        }
        n += brd_dw_draw_grid_text_recorded(r->rt, layout, x0,
                                            r->draw_cl, seg->cl_count,
                                            r->cell_w, out + n, max - n);
        brd_dw_text_layout_release(layout);
    }
    return n;
}

/* ── cursor primitives ─────────────────────────────────────────────── */

static int d2d_pixel_to_col(EditRenderer *r, const BrdView *view,
                            int row, float client_x)
{
    RowCache *c = ensure_row_cache(r, view, row);
    if (!c) {
        win_log(WIN_LOG_DEBUG, "p2c row %d: no cache", row);
        return 0;
    }
    float x = client_x - origin_x(r, view);
    uint32_t col = brd_grid_pixel_to_col(c->spans, c->span_count, x,
                                         c->line_len);
    if (col == 0 && x > 1.0f && c->span_count > 0
        && win_log_get_level() >= WIN_LOG_DEBUG)
        win_log(WIN_LOG_DEBUG,
                "p2c row %d: x=%.1f origin=%.1f last.right=%.1f len=%u",
                row, x, origin_x(r, view),
                c->spans[c->span_count - 1].left
                    + c->spans[c->span_count - 1].width,
                c->line_len);
    return (int)col;
}

static int d2d_col_step(EditRenderer *r, const BrdView *view,
                        int row, int col, int dir)
{
    RowCache *c = ensure_row_cache(r, view, row);
    if (!c) return col;
    if (dir < 0 && (uint32_t)col >= c->line_len && c->span_count > 0) {
        /* col >= line_len: for a windowed map the drawn spans' last
         * cluster is the window edge, not the true line end; the
         * previous boundary is the cluster holding the last cell, so
         * anchor the map window at the line end */
        if (c->covers_end)
            return (int)c->spans[c->span_count - 1].byte_off;
        if (c->line_cells > 0) {
            uint32_t span  = c->span_cells;
            uint32_t first = c->line_cells > span ? c->line_cells - span : 0;
            BrdDeriv *d = brd_grid_ensure_map(view->doc, row, first, span);
            uint32_t b = d ? brd_grid_cell_to_byte(d, c->line_cells - 1)
                           : UINT32_MAX;
            if (b != UINT32_MAX) return (int)b;
        }
        return 0;
    }
    return (int)brd_grid_col_step(c->spans, c->span_count, c->line_len,
                                  (uint32_t)col, dir);
}

static float d2d_col_to_x(EditRenderer *r, const BrdView *view,
                          int row, int col)
{
    if (row >= view->doc->line_count)
        return origin_x(r, view);   /* defensive: rows are clamped upstream */
    RowCache *c = ensure_row_cache(r, view, row);
    if (!c) return 0.0f;
    return origin_x(r, view) + row_col_x(r, view, row, c, (uint32_t)col);
}

static uint32_t d2d_record_frame_fills(EditRenderer *r, const BrdView *view,
                                       BrdFillRect *out, uint32_t max)
{
    return compute_fills(r, view, out, max);
}

static uint32_t d2d_debug_slice_overflows(EditRenderer *r)
{
    return r ? r->slice_overflows : 0;
}

static void d2d_debug_slice_overflows_reset(EditRenderer *r)
{
    if (r) r->slice_overflows = 0;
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
    LARGE_INTEGER ptc;
    QueryPerformanceCounter(&ptc);
    EditRenderer *r = (EditRenderer *)calloc(1, sizeof(EditRenderer));
    if (!r) return NULL;
    r->hwnd = hwnd;
    r->dpi  = dpi;
    r->caretclip_row = INT32_MIN;
    r->show_gutter = true;

    if (FAILED(brd_d2d_factory_create(&r->d2d))
        || FAILED(brd_dw_factory_create(&r->dw)))
        goto fail;
    r->rp = brd_dw_build_render_params(r->dw);

    pick_font_families(r);
    r->font_pt = FONT_PT;
    r->font_px = r->font_pt * (float)dpi / 72.0f;
    rebuild_fonts(r);
    if (!r->fmt[FONT_BASE] || r->cell_w <= 0.0f)
        goto fail;

    RECT rc;
    GetClientRect(hwnd, &rc);
    r->width  = (UINT)rc.right;
    r->height = (UINT)rc.bottom;
    if (!create_device_resources(r))
        goto fail;
    if (win_log_prof())
        win_log(WIN_LOG_INFO, "prof: d2d_create %.1f ms",
                win_log_prof_ms(ptc));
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
    r->dpi     = dpi;
    r->font_px = r->font_pt * (float)dpi / 72.0f;
    rebuild_fonts(r);
    win_log(WIN_LOG_INFO, "dpi changed: %u, font %.1f px, cell %.3f",
            dpi, r->font_px, r->cell_w);
}

static void d2d_set_zoom(EditRenderer *r, int delta_pt)
{
    if (!r || delta_pt == 0) return;
    float pt = r->font_pt + (float)delta_pt;
    if (pt < 6.0f)  pt = 6.0f;
    if (pt > 72.0f) pt = 72.0f;
    if (pt == r->font_pt) return;
    r->font_pt = pt;
    r->font_px = pt * (float)r->dpi / 72.0f;
    rebuild_fonts(r);
    win_log(WIN_LOG_INFO, "zoom: %.0f pt, cell %.3f px, line %.3f px",
            pt, r->cell_w, r->line_h);
}

static void d2d_set_gutter(EditRenderer *r, bool on)
{
    if (r) r->show_gutter = on;
}

static void d2d_get_geometry(EditRenderer *r, const BrdDoc *doc,
                             float *out_cw, float *out_ch,
                             float *out_pad_left, float *out_pad_top,
                             float *out_pad_right)
{
    *out_cw       = r ? r->cell_w  : 8.0f;
    *out_ch       = r ? r->line_h : 16.0f;
    *out_pad_left = r ? gutter_w_on(r, doc) + PAD_LEFT_PX : PAD_LEFT_PX;
    *out_pad_top  = PAD_TOP_PX;
    *out_pad_right = r ? PAD_RIGHT_CELLS * r->cell_w : 16.0f;
}

static const EditRendererVtbl k_vtbl = {
    d2d_create,
    d2d_destroy,
    d2d_resize,
    d2d_set_dpi,
    d2d_set_zoom,
    d2d_set_gutter,
    d2d_draw,
    d2d_get_geometry,
    d2d_pixel_to_col,
    d2d_col_step,
    d2d_col_to_x,
    d2d_record_row_glyphs,
    d2d_render_png,
    d2d_debug_slice_overflows,
    d2d_debug_slice_overflows_reset,
    d2d_record_frame_fills,
};

const EditRendererVtbl *win_edit_renderer_d2d(void)
{
    return &k_vtbl;
}