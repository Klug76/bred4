/* This TU alone is compiled against Win10 headers: the optional D3D11
 * target needs DeviceContext4/DWrite4 declarations. The app keeps its
 * Win7 base everywhere else and reaches these interfaces only through
 * runtime QI, so the Win7 path never touches them. */
#ifdef _WIN32_WINNT
#undef _WIN32_WINNT
#endif
#define _WIN32_WINNT 0x0A00
#ifdef NTDDI_VERSION
#undef NTDDI_VERSION
#endif
#define NTDDI_VERSION 0x0A000007   /* NTDDI_WIN10_RS2 */

#include "win_d2d_wrap.h"
#include "platform/win32/win_log.h"

#include <d2d1.h>
#include <d2d1_3.h>
#include <dwrite.h>
#include <dwrite_3.h>
#include <d3d11.h>
#include <dxgi1_2.h>

#include <atomic>
#include <mutex>
#include <vector>
#include <limits>
#include <cmath>
#include <cstdlib>
#include <new>

#define BRD_IID(T) __uuidof(T)

static D2D1_COLOR_F as_color(BrdColor c)
{
    D2D1_COLOR_F out = { c.r, c.g, c.b, c.a };
    return out;
}

/* ── target object ──────────────────────────────────────────────────── */

enum class TargetKind { Hwnd, Wic, D3D, CmdList };

struct BrdRenderTarget {
    TargetKind kind;
    ID2D1RenderTarget *base;   /* every paint call goes through this */
    bool owns_base;
    ID2D1HwndRenderTarget *hwnd;   /* borrowed view of base */

    /* CmdList kind only: the recording device context (in d2d_ctx) and
     * its command list; d2d_device is borrowed (the machine owns it). */
    ID2D1CommandList *cmdlist;

    /* D3D kind only. */
    ID3D11Device        *d3d_device;
    ID3D11DeviceContext *d3d_ctx;
    IDXGISwapChain1     *swap;
    ID2D1Device         *d2d_device;
    ID2D1DeviceContext  *d2d_ctx;   /* owns base */
    ID2D1DeviceContext4 *dc4;       /* QI view of d2d_ctx, may be NULL */
    IDWriteFactory4     *dw4;       /* QI view, may be NULL */
    ID2D1Bitmap1        *target_bitmap;
    DXGI_FORMAT          format;
    UINT32               width;
    UINT32               height;
    UINT32               max_dim;   /* D3D feature-level side limit */
};

static int g_backend = BRD_RENDER_BACKEND_D2D;

void brd_render_set_backend(int backend)
{
    if (backend >= BRD_RENDER_BACKEND_D2D && backend <= BRD_RENDER_BACKEND_AUTO)
        g_backend = backend;
}

int brd_render_backend(void)
{
    return g_backend;
}

/* ── the grid renderer ────────────────────────────────────────────────
 *
 * IDWriteTextLayout::Draw walks the layout and calls DrawGlyphRun per
 * glyph run. Here the run's natural advances/offsets are replaced so
 * that every cluster lands exactly on our grid: the first glyph of a
 * cluster takes cols*cell_w minus the cluster's tail advance sum (the
 * tail keeps its natural advances so intra-cluster shaping — combining
 * marks, joining — survives), all offsets are zeroed, and the run
 * origin moves to the first cluster's left edge, snapped to 1/3 px.
 *
 * clusterMap[i] is RELATIVE TO THE RUN START: glyphRunDescription->
 * textPosition must be added before looking the cluster up (the demo
 * that forgot this piled every run at the left margin).
 */

/* Natural x of a character inside the segment layout, sampled at
 * DWrite cluster boundaries. nat[n-1] is the sentinel past the last
 * cluster (start == total char count). */
struct ClusterNat {
    UINT32 start;
    float  x;
};

static void fill_nat_metrics(IDWriteTextLayout *layout,
                             std::vector<ClusterNat> *out)
{
    /* a segment can exceed any fixed cap at small zoom (a viewport is
     * hundreds of cells wide): take the exact count from the truncation
     * report instead of failing closed */
    DWRITE_CLUSTER_METRICS stack_mets[64];
    UINT32 got = 0;
    HRESULT hr = layout->GetClusterMetrics(stack_mets, 64, &got);
    std::vector<DWRITE_CLUSTER_METRICS> heap;
    const DWRITE_CLUSTER_METRICS *mets = stack_mets;
    if (hr == E_NOT_SUFFICIENT_BUFFER && got > 64) {
        heap.resize(got);
        UINT32 got2 = 0;
        if (FAILED(layout->GetClusterMetrics(heap.data(), got, &got2)))
            return;
        got  = got2;
        mets = heap.data();
    } else if (FAILED(hr) || !got) {
        return;
    }
    UINT32 start = 0;
    float x = 0.0f;
    for (UINT32 i = 0; i < got; i++) {
        out->push_back({start, x});
        start += mets[i].length;
        x += mets[i].width;
    }
    out->push_back({start, x});
}

static float nat_x_at(const ClusterNat *v, UINT32 n, UINT32 k)
{
    /* first entry whose cluster starts past k; the previous one holds x */
    UINT32 lo = 0, hi = n;
    while (lo < hi) {
        UINT32 mid = lo + (hi - lo) / 2;
        if (v[mid].start <= k) lo = mid + 1;
        else                   hi = mid;
    }
    if (lo == 0) return v[0].x;
    if (lo >= n) return v[n - 1].x;
    return v[lo - 1].x;
}

/* Handle behind BrdTextLayout: the COM layout plus its DWrite cluster
 * metrics. GetClusterMetrics is a COM round-trip; a row cache reuses one
 * layout across frames, so the metrics are computed once per layout. */
struct BrdLayoutImpl {
    IDWriteTextLayout       *tl;
    std::vector<ClusterNat>  nat;
    bool                     nat_ready;
};

static inline IDWriteTextLayout *li_tl(BrdTextLayout *p)
{
    return p->tl;
}

static const ClusterNat *layout_nat(BrdTextLayout *layout, UINT32 *out_count)
{
    BrdLayoutImpl *li = layout;
    if (!li->nat_ready) {
        fill_nat_metrics(li->tl, &li->nat);
        li->nat_ready = true;
    }
    *out_count = (UINT32)li->nat.size();
    return li->nat.empty() ? NULL : li->nat.data();
}

struct GridContext {
    const BrdGlyphCluster *clusters;
    UINT32 count;
    float origin_x;
    float base_baseline;   /* absolute y every sub-run is painted on */
    float cell_w;
    bool  all_simple;      /* every cluster: one cell, one glyph, one char */
    ID2D1SolidColorBrush *brush;
    ID2D1SolidColorBrush *dim_brush;
    ID2D1SolidColorBrush *const *syntax;   /* style 2..N palette */
    int syntax_count;
    BrdGlyphPos *record;    /* NULL: draw; else: collect, paint nothing */
    UINT32 record_cap;
    UINT32 record_len;
    UINT32 drawn;           /* glyphs handed to D2D in draw mode */
    UINT32 nat_chars;       /* layout string length (== nat_count's sentinel) */
    const ClusterNat *nat;  /* NULL: no piece anchoring */
    UINT32 nat_count;
    BrdRenderTarget *color_rt;  /* target with DeviceContext4, or NULL */
    bool  color_possible;       /* any cluster is a color candidate */
    float clip_top;             /* cluster clip rect for color layers */
    float clip_h;
};

static const DWRITE_GLYPH_OFFSET k_zero_offset = { 0.0f, 0.0f };

static ID2D1SolidColorBrush *cluster_brush(const GridContext *g,
                                           const BrdGlyphCluster *ci)
{
    if (ci && ci->dim && g->dim_brush) return g->dim_brush;
    if (ci && ci->style >= 2 && g->syntax) {
        int slot = (int)ci->style - 2;
        if (slot < g->syntax_count && g->syntax[slot]) return g->syntax[slot];
    }
    return g->brush;
}

static const BrdGlyphCluster *find_cluster(const GridContext *g, UINT32 pos)
{
    UINT32 lo = 0, hi = g->count;
    while (lo < hi) {
        UINT32 mid = lo + (hi - lo) / 2;
        if (g->clusters[mid].text_pos <= pos) lo = mid + 1;
        else                                  hi = mid;
    }
    if (lo == 0) return NULL;
    return &g->clusters[lo - 1];
}

/* Component of `ci` covering the UTF-16 offset `off` (relative to the
 * cluster start); ci->comp_count when off lies past the table. */
static UINT32 comp_index_of(const BrdGlyphCluster *ci, UINT32 off)
{
    UINT32 acc = 0;
    for (UINT32 k = 0; k < ci->comp_count; k++) {
        if (off < acc + ci->comp_u16[k]) return k;
        acc += ci->comp_u16[k];
    }
    return ci->comp_count;
}

/* Component cells come from the core width table and sum to the span
 * cells; the ratio stays for defensive mismatches (overflow clusters
 * carry no component table at all). */
static float comp_scale(const BrdGlyphCluster *ci)
{
    UINT32 sum = 0;
    for (UINT32 k = 0; k < ci->comp_count; k++) sum += ci->comp_cells[k];
    return sum ? (float)ci->cols / (float)sum : 0.0f;
}

/* Cells of the components before index k, in px. */
static float comp_left(const BrdGlyphCluster *ci, UINT32 k, float cell_w)
{
    float scale = comp_scale(ci);
    float sum = 0.0f;
    for (UINT32 t = 0; t < k && t < ci->comp_count; t++)
        sum += (float)ci->comp_cells[t] * scale * cell_w;
    return sum;
}

static float snap_to_third(float x)
{
    return std::round(x * 3.0f) / 3.0f;
}

class GridGlyphRenderer : public IDWriteTextRenderer {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
    {
        if (riid == BRD_IID(IUnknown)
            || riid == BRD_IID(IDWritePixelSnapping)
            || riid == BRD_IID(IDWriteTextRenderer)) {
            *ppv = this;
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef(void) override  { return 1; }
    ULONG STDMETHODCALLTYPE Release(void) override { return 1; }

    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void *, BOOL *out) override
    {
        *out = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void *, DWRITE_MATRIX *out) override
    {
        if (!g_target) {
            out->m11 = 1.0f;  out->m12 = 0.0f;
            out->m21 = 0.0f;  out->m22 = 1.0f;
            out->dx  = 0.0f;  out->dy  = 0.0f;
            return S_OK;
        }
        g_target->GetTransform(reinterpret_cast<D2D1_MATRIX_3X2_F *>(out));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void *, FLOAT *out) override
    {
        if (!g_target) { *out = 1.0f; return S_OK; }
        FLOAT dpi_x, dpi_y;
        g_target->GetDpi(&dpi_x, &dpi_y);
        *out = dpi_x / 96.0f;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawGlyphRun(
        void *ctx, FLOAT, FLOAT baseline_y, DWRITE_MEASURING_MODE mode,
        DWRITE_GLYPH_RUN const *run,
        DWRITE_GLYPH_RUN_DESCRIPTION const *desc,
        IUnknown *) override;

    HRESULT STDMETHODCALLTYPE DrawUnderline(void *, FLOAT, FLOAT,
                                            DWRITE_UNDERLINE const *, IUnknown *) override
    {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void *, FLOAT, FLOAT,
                                                DWRITE_STRIKETHROUGH const *, IUnknown *) override
    {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void *, FLOAT, FLOAT,
                                               IDWriteInlineObject *, BOOL, BOOL,
                                               IUnknown *) override
    {
        return E_NOTIMPL;
    }

    static thread_local ID2D1RenderTarget *g_target;
};

thread_local ID2D1RenderTarget *GridGlyphRenderer::g_target = NULL;
static GridGlyphRenderer g_grid_renderer;

static float glyph_natural_advance(IDWriteFontFace *face, UINT16 gid,
                                    float em)
{
    if (!face || em <= 0.0f) return 0.0f;
    DWRITE_FONT_METRICS fm;
    DWRITE_GLYPH_METRICS gm;
    face->GetMetrics(&fm);
    if (!fm.designUnitsPerEm) return 0.0f;
    if (FAILED(face->GetDesignGlyphMetrics(&gid, 1, &gm, FALSE)))
        return 0.0f;
    return (float)gm.advanceWidth * em / (float)fm.designUnitsPerEm;
}

/* Placement of a color run inside its grid box: a narrower run is centered
 * (a ligature such as the rainbow flag sits in the middle of its reserved
 * span), a wider one is scaled down until it fits, so the whole glyph stays
 * visible instead of losing its right edge. The grid itself is unchanged. */
static void color_run_fit(float box_x, float box_w, float total,
                          float *origin_x, float *scale)
{
    *origin_x = box_x;
    *scale = 1.0f;
    if (total <= 0.5f || box_w <= 0.0f) return;
    if (total <= box_w)
        *origin_x = box_x + (box_w - total) * 0.5f;
    else
        *scale = box_w / total;
}

static float run_natural_total(const DWRITE_GLYPH_RUN *run)
{
    float total = 0.0f;
    for (UINT32 i = 0; i < run->glyphCount; i++)
        total += run->glyphAdvances
               ? run->glyphAdvances[i]
               : glyph_natural_advance(run->fontFace, run->glyphIndices[i],
                                       run->fontEmSize);
    return total;
}

static void color_log_fit_once(float total, float box_w, float scale)
{
    if (!(scale < 1.0f)) return;
    static std::atomic<bool> fit_logged{ false };
    if (!fit_logged.exchange(true))
        win_log(WIN_LOG_INFO, "color: run %.2f -> %.2f px (scale %.3f)",
                total, box_w, scale);
}

/* Color layer path: the cluster sub-run is handed to DWrite as a color
 * glyph run and painted inside the run's grid box with its natural
 * advances. The clip keeps the run from bleeding into the neighbours;
 * a run wider than the box (Segoe UI Emoji advances 1.37 em against the
 * 1.1 em of two cells) is fitted into it by a uniform transform, so the
 * glyph stays whole and the top stops overflowing the row as well.
 * Returns false when the run has no color data, so the caller paints the
 * coerced monochrome run. */
static bool draw_color_cluster(GridContext *g, const DWRITE_GLYPH_RUN *sub,
                               float box_x, float box_w,
                               ID2D1SolidColorBrush *ink, float baseline,
                               DWRITE_MEASURING_MODE mode)
{
    BrdRenderTarget *rt = g->color_rt;
    if (!rt || !rt->dc4 || !rt->dw4) return false;
    if (!(box_w > 0.0f) || sub->glyphCount == 0) return false;

    const DWRITE_GLYPH_IMAGE_FORMATS wanted =
        DWRITE_GLYPH_IMAGE_FORMATS_TRUETYPE |
        DWRITE_GLYPH_IMAGE_FORMATS_CFF |
        DWRITE_GLYPH_IMAGE_FORMATS_COLR |
        DWRITE_GLYPH_IMAGE_FORMATS_SVG |
        DWRITE_GLYPH_IMAGE_FORMATS_PNG |
        DWRITE_GLYPH_IMAGE_FORMATS_JPEG |
        DWRITE_GLYPH_IMAGE_FORMATS_TIFF |
        DWRITE_GLYPH_IMAGE_FORMATS_PREMULTIPLIED_B8G8R8A8;

    const float total = run_natural_total(sub);
    float origin_x = 0.0f;
    float scale = 1.0f;
    color_run_fit(box_x, box_w, total, &origin_x, &scale);

    IDWriteColorGlyphRunEnumerator1 *layers = NULL;
    HRESULT hr = rt->dw4->TranslateColorGlyphRun(
        D2D1::Point2F(origin_x, baseline), sub, NULL, wanted, mode,
        NULL, 0, &layers);
    if (FAILED(hr) || !layers) return false;

    D2D1_RECT_F clip = {
        box_x,
        g->clip_top,
        box_x + box_w,
        g->clip_top + g->clip_h,
    };
    rt->base->PushAxisAlignedClip(&clip, D2D1_ANTIALIAS_MODE_ALIASED);

    /* The clip is already frozen in device space: the transform below must
     * not change it. Compose with the current matrix instead of replacing
     * it, so an outer transform (print replay, a future zoom) survives. */
    D2D1_MATRIX_3X2_F prev = {};
    const bool scaled = scale < 1.0f;
    if (scaled) {
        rt->base->GetTransform(&prev);
        const D2D1_MATRIX_3X2_F fit = D2D1::Matrix3x2F::Scale(
            scale, scale, D2D1::Point2F(origin_x, baseline));
        rt->base->SetTransform(fit * prev);
    }

    bool drew = false;
    for (;;) {
        BOOL has = FALSE;
        if (FAILED(layers->MoveNext(&has)) || !has) break;
        DWRITE_COLOR_GLYPH_RUN1 const *layer = NULL;
        if (FAILED(layers->GetCurrentRun(&layer)) || !layer) break;
        D2D1_POINT_2F origin = D2D1::Point2F(layer->baselineOriginX,
                                            layer->baselineOriginY);
        const DWRITE_GLYPH_IMAGE_FORMATS fmt = layer->glyphImageFormat;
        const DWRITE_GLYPH_IMAGE_FORMATS bitmap =
            DWRITE_GLYPH_IMAGE_FORMATS_PNG |
            DWRITE_GLYPH_IMAGE_FORMATS_JPEG |
            DWRITE_GLYPH_IMAGE_FORMATS_TIFF |
            DWRITE_GLYPH_IMAGE_FORMATS_PREMULTIPLIED_B8G8R8A8;
        if (fmt & bitmap) {
            /* DEFAULT snaps only when the strike resolution matches the
             * target; under the fit transform the strike may move the glyph
             * by a fraction of a pixel, so snapping is off there. */
            rt->dc4->DrawColorBitmapGlyphRun(
                fmt, origin, &layer->glyphRun, layer->measuringMode,
                scaled ? D2D1_COLOR_BITMAP_GLYPH_SNAP_OPTION_DISABLE
                       : D2D1_COLOR_BITMAP_GLYPH_SNAP_OPTION_DEFAULT);
            drew = true;
        } else if ((fmt & DWRITE_GLYPH_IMAGE_FORMATS_SVG)
                   && !(fmt & (DWRITE_GLYPH_IMAGE_FORMATS_COLR
                               | DWRITE_GLYPH_IMAGE_FORMATS_TRUETYPE
                               | DWRITE_GLYPH_IMAGE_FORMATS_CFF))) {
            /* SVG needs DeviceContext6 (Win10 20H1); the outline still
             * occupies the cluster's grid slot. */
            if (ink)
                rt->base->DrawGlyphRun(origin, &layer->glyphRun, ink,
                                        layer->measuringMode);
            drew = true;
        } else {
            /* COLR layers (possibly tagged TRUETYPE|COLR by the
             * enumerator), or a run with no color data: draw the layer
             * with its own palette color, or the ink brush. */
            ID2D1SolidColorBrush *brush = ink;
            ID2D1SolidColorBrush *palette = NULL;
            if (layer->paletteIndex != 0xFFFF) {
                D2D1_COLOR_F c = { layer->runColor.r, layer->runColor.g,
                                   layer->runColor.b, layer->runColor.a };
                if (SUCCEEDED(rt->base->CreateSolidColorBrush(c, &palette)))
                    brush = palette;
            }
            if (brush)
                rt->base->DrawGlyphRun(origin, &layer->glyphRun, brush,
                                        layer->measuringMode);
            if (palette) palette->Release();
            drew = true;
        }
    }
    if (scaled) rt->base->SetTransform(prev);
    rt->base->PopAxisAlignedClip();
    layers->Release();
    if (drew) {
        static std::atomic<bool> logged{ false };
        if (!logged.exchange(true))
            win_log(WIN_LOG_INFO, "color: color glyph layers drawn");
    }
    if (scaled) color_log_fit_once(total, box_w, scale);
    return drew;
}

/* The monochrome fallback of a color-slot cluster on a target without
 * color layers (HwndRT, Win7, the PNG canvas): the same fit-to-box
 * placement, painted with the plain glyph run, so the emoji no longer
 * overruns the neighbouring cell. */
static void draw_mono_fitted(GridContext *g, const DWRITE_GLYPH_RUN *run,
                             float box_x, float box_w,
                             ID2D1SolidColorBrush *ink,
                             DWRITE_MEASURING_MODE mode)
{
    ID2D1RenderTarget *rt = GridGlyphRenderer::g_target;
    if (!rt || !ink || run->glyphCount == 0) return;

    const float total = run_natural_total(run);
    float origin_x = 0.0f;
    float scale = 1.0f;
    color_run_fit(box_x, box_w, total, &origin_x, &scale);

    D2D1_RECT_F clip = { box_x, g->clip_top, box_x + box_w,
                         g->clip_top + g->clip_h };
    rt->PushAxisAlignedClip(&clip, D2D1_ANTIALIAS_MODE_ALIASED);
    D2D1_MATRIX_3X2_F prev = {};
    if (scale < 1.0f) {
        rt->GetTransform(&prev);
        const D2D1_MATRIX_3X2_F fit = D2D1::Matrix3x2F::Scale(
            scale, scale, D2D1::Point2F(origin_x, g->base_baseline));
        rt->SetTransform(fit * prev);
    }
    rt->DrawGlyphRun(D2D1::Point2F(origin_x, g->base_baseline), run, ink, mode);
    if (scale < 1.0f) rt->SetTransform(prev);
    rt->PopAxisAlignedClip();
    color_log_fit_once(total, box_w, scale);
}

HRESULT STDMETHODCALLTYPE GridGlyphRenderer::DrawGlyphRun(
    void *client_ctx, FLOAT, FLOAT baseline_y, DWRITE_MEASURING_MODE mode,
    DWRITE_GLYPH_RUN const *glyph_run,
    DWRITE_GLYPH_RUN_DESCRIPTION const *desc,
    IUnknown *)
{
    GridContext *g = static_cast<GridContext *>(client_ctx);
    if (!g || !g->clusters || g->count == 0 || !glyph_run || glyph_run->glyphCount == 0) {
        static std::atomic<bool> logged{ false };
        if (!logged.exchange(true))
            win_log(WIN_LOG_WARN,
                    "DrawGlyphRun rejected: ctx=%d clusters=%d count=%u "
                    "run=%d glyphs=%u (further rejections not logged)",
                    g != NULL, g ? g->clusters != NULL : 0,
                    g ? g->count : 0u, glyph_run != NULL,
                    glyph_run ? glyph_run->glyphCount : 0u);
        return E_INVALIDARG;
    }

    DWRITE_GLYPH_RUN run = *glyph_run;

    /* Simple row (every cluster one cell, one glyph, one char, one run):
     * the grid advance is exactly cell_w and the offsets are zero, so the
     * whole per-glyph rewrite below is skipped. Repainting a whole
     * viewport on every caret move used to pay it for every visible row.
     * The diagnostic recorder walks the same path, so the numeric glyph
     * tests cover it. */
    if (g->all_simple && !g->color_possible && desc && desc->textPosition == 0
        && desc->stringLength == glyph_run->glyphCount
        && g->count == glyph_run->glyphCount
        && glyph_run->glyphOffsets == NULL) {
        UINT32 n = glyph_run->glyphCount;
        static thread_local std::vector<FLOAT> adv;
        if (!g->record) adv.assign(n, g->cell_w);
        UINT32 s = 0;
        while (s < n) {
            ID2D1SolidColorBrush *ink = cluster_brush(g, &g->clusters[s]);
            UINT32 j = s + 1;
            while (j < n && cluster_brush(g, &g->clusters[j]) == ink) j++;
            if (g->record) {
                for (UINT32 k = s; k < j && g->record_len < g->record_cap; k++) {
                    BrdGlyphPos *rp = &g->record[g->record_len++];
                    rp->x      = g->clusters[k].left;
                    rp->y      = baseline_y;
                    rp->adv    = g->cell_w;
                    rp->text_pos = g->clusters[k].text_pos;
                    rp->style  = g->clusters[k].style;
                    rp->valid_left  = g->clusters[k].left;
                    rp->valid_right = g->clusters[k].left + g->cell_w;
                }
                s = j;
                continue;
            }
            DWRITE_GLYPH_RUN sub = run;
            sub.glyphIndices  = run.glyphIndices + s;
            sub.glyphAdvances = adv.data() + s;
            sub.glyphOffsets  = NULL;
            sub.glyphCount    = j - s;
            float origin = snap_to_third(g->origin_x + g->clusters[s].left);
            GridGlyphRenderer::g_target->DrawGlyphRun(
                D2D1::Point2F(origin, g->base_baseline), &sub, ink, mode);
            g->drawn += j - s;
            s = j;
        }
        return S_OK;
    }

    /* Per-thread scratch: screen painting and print page recording may
     * run on different threads at the same time. */
    static thread_local std::vector<FLOAT> new_advances;
    static thread_local std::vector<DWRITE_GLYPH_OFFSET> new_offsets;
    static thread_local std::vector<UINT32> glyph_pos;
    static thread_local std::vector<FLOAT> piece_anchor;
    new_advances.assign(run.glyphCount, 0.0f);
    new_offsets.assign(run.glyphCount, k_zero_offset);
    /* keep DWrite's offsets: zero-advance marks carry their placement
     * over the base in them; zeroing draws each mark a cell right */
    if (glyph_run->glyphOffsets)
        for (UINT32 k = 0; k < run.glyphCount; k++)
            new_offsets[k] = glyph_run->glyphOffsets[k];

    UINT32 run_text_base = desc ? desc->textPosition : 0;

    /* desc->clusterMap is indexed by character: clusterMap[c] = first
     * glyph of the cluster holding char c. The walk needs the inverse
     * (per-glyph cluster start); reading it per glyph scrambles every
     * composed cluster (Cyrillic short i = two chars -> one glyph shifts
     * all later
     * mapping left). Values repeat within a cluster and step at cluster
     * boundaries, so equal runs of entries share the glyph range up to
     * the next distinct value. */
    glyph_pos.resize(run.glyphCount);
    for (UINT32 q = 0; q < run.glyphCount; q++)
        glyph_pos[q] = q;
    if (desc && desc->clusterMap && desc->stringLength) {
        UINT32 c = 0;
        while (c < desc->stringLength) {
            UINT32 g_first = desc->clusterMap[c];
            UINT32 c2 = c + 1;
            while (c2 < desc->stringLength
                   && desc->clusterMap[c2] == g_first)
                c2++;
            UINT32 g_next = (c2 < desc->stringLength)
                          ? desc->clusterMap[c2] : run.glyphCount;
            for (UINT32 q = g_first;
                 q < g_next && q < run.glyphCount; q++)
                glyph_pos[q] = c;
            c = c2;
        }
    }
    FLOAT const *orig_adv = run.glyphAdvances;
    DWRITE_GLYPH_OFFSET const *orig_off = run.glyphOffsets;

    /* NaN: the glyph is not a split piece (full-run path below); the
     * anchors are free to be slightly negative after ink clamping */
    piece_anchor.assign(run.glyphCount,
                        std::numeric_limits<FLOAT>::quiet_NaN());

    const bool debug_checks = win_log_get_level() >= WIN_LOG_DEBUG;
    const bool warn_checks  = win_log_get_level() >= WIN_LOG_WARN;
    const UINT32 record_base = g->record_len;

    UINT32 i = 0;
    const BrdGlyphCluster *prev_ci = NULL;
    UINT32 prev_comp = 0;
    while (i < run.glyphCount) {
        UINT32 cluster_pos = run_text_base + glyph_pos[i];
        const BrdGlyphCluster *ci = find_cluster(g, cluster_pos);
        if (!ci) {
            new_advances[i] = orig_adv ? orig_adv[i] : 0.0f;
            new_offsets[i]  = orig_off ? orig_off[i] : k_zero_offset;
            i++;
            continue;
        }

        UINT32 j = i + 1;
        while (j < run.glyphCount && glyph_pos[j] == glyph_pos[i]) j++;

        /* A fallback font switch can split one cluster across runs and
         * this run covers only part of its characters. Pieces are
         * anchored from the layout's own metrics (sequential,
         * proportionally to their natural widths); the full-run path
         * below would re-anchor each piece at the cluster's left
         * (stacking them) or stretch one piece over the whole slot. */
        UINT32 ci_index = (UINT32)(ci - g->clusters);
        UINT32 cluster_end = ci_index + 1 < g->count
                           ? g->clusters[ci_index + 1].text_pos
                           : g->nat_chars;
        UINT32 run_end = run_text_base + (desc ? desc->stringLength : 0);
        UINT32 piece_end = run_end < cluster_end ? run_end : cluster_end;
        if (j < run.glyphCount) {
            UINT32 next_gpos = run_text_base + glyph_pos[j];
            if (next_gpos < piece_end) piece_end = next_gpos;
        }
        bool piece = desc && g->nat && g->nat_count
                     && (cluster_pos > ci->text_pos
                         || piece_end < cluster_end);

        UINT32 comp_first = comp_index_of(ci, cluster_pos - ci->text_pos);
        UINT32 comp_last = comp_index_of(ci, run_text_base + glyph_pos[j - 1]
                                         - ci->text_pos);

        if (piece) {
            UINT32 piece_start = cluster_pos;
            float slot = (float)ci->cols * g->cell_w;
            float x0 = nat_x_at(g->nat, g->nat_count, ci->text_pos);
            float nat_off = nat_x_at(g->nat, g->nat_count, piece_start) - x0;
            float nat_piece = nat_x_at(g->nat, g->nat_count, piece_end)
                            - nat_x_at(g->nat, g->nat_count, piece_start);
            float nat_total = nat_x_at(g->nat, g->nat_count, cluster_end) - x0;
            /* pieces must tile the slot exactly: the sub-run's pen walks
             * the advances, so shares summing to anything else drift
             * every later piece off its own cluster's slot */
            float off = 0.0f, width = 0.0f;
            if (nat_total >= 0.01f) {
                off   = slot * (nat_off / nat_total);
                width = slot * (nat_piece / nat_total);
            }

            float nat_sum = 0.0f;
            for (UINT32 k = i; k < j; k++)
                nat_sum += orig_adv ? orig_adv[k] : 0.0f;
            for (UINT32 k = i; k < j; k++) {
                if (orig_adv && nat_sum > 0.01f)
                    new_advances[k] = width * (orig_adv[k] / nat_sum);
                else
                    new_advances[k] = (k == i) ? width : 0.0f;
                piece_anchor[k] = off;
            }
            /* The ink of a zero-advance piece glyph (keycap plate) hangs
             * around its pen by its own design extents, poking past the
             * cluster's slot edge (into the EOL). Clamp the pen so the
             * single glyph's ink stays inside [0, slot]. */
            if (j == i + 1 && run.fontEmSize > 0.0f) {
                DWRITE_FONT_METRICS fm;
                run.fontFace->GetMetrics(&fm);
                DWRITE_GLYPH_METRICS gm;
                if (fm.designUnitsPerEm
                    && SUCCEEDED(run.fontFace->GetDesignGlyphMetrics(
                        run.glyphIndices + i, 1, &gm, FALSE))) {
                float q = run.fontEmSize
                        / (float)fm.designUnitsPerEm;
                float ink_l = (float)gm.leftSideBearing * q;
                float ink_r = ((float)gm.advanceWidth
                             - (float)gm.rightSideBearing) * q;
                float pen = off;
                if (pen + ink_l < 0.0f)
                    pen = -ink_l;
                else if (pen + ink_r > slot)
                    pen = slot - ink_r;
                /* keep pen and its advance inside the slot; the piece
                 * ink just never fits (mark over the zone, like a
                 * combining accent) keeps its natural pen */
                if (pen >= 0.0f && pen + width <= slot)
                    piece_anchor[i] = pen;
                }
            }
            if (g->record) {
                for (UINT32 k = i; k < j; k++) {
                    if (record_base + k >= g->record_cap) break;
                    g->record[record_base + k].valid_left  = ci->left;
                    g->record[record_base + k].valid_right =
                        ci->left + (float)ci->cols * g->cell_w;
                }
            }
            if (debug_checks)
                win_log(WIN_LOG_TRACE,
                        "piece: pos=%u range=[%u,%u) width=%.2f "
                        "nat=%.2f total=%.2f off=%.2f",
                        ci->text_pos, piece_start, piece_end, width,
                        nat_piece, nat_total, off);

            prev_ci = ci;
            prev_comp = comp_first;
            i = j;
            continue;
        }

        /* sole: no other glyph of this cluster follows in this run —
         * DWrite shaped the whole (rest of the) cluster into this
         * group; the group's glyphs tile its remaining width */
        bool sole = prev_ci != ci;
        /* glyph_pos is non-decreasing: the run's last group's cluster
         * decides whether this cluster reappears later */
        if (sole && j < run.glyphCount)
            sole = find_cluster(g, run_text_base
                                   + glyph_pos[run.glyphCount - 1]) != ci;

        /* extent: consecutive groups of the same component split one
         * width together (ｶ+ﾞ, RI pairs shaped apart) */
        UINT32 extent_end = j;
        while (extent_end < run.glyphCount && ci->comp_count && !sole) {
            UINT32 p2 = run_text_base + glyph_pos[extent_end];
            if (find_cluster(g, p2) != ci) break;
            UINT32 c2 = comp_index_of(ci, p2 - ci->text_pos);
            if (c2 < comp_first || c2 > comp_last || c2 >= ci->comp_count)
                break;
            UINT32 j2 = extent_end + 1;
            while (j2 < run.glyphCount
                   && glyph_pos[j2] == glyph_pos[extent_end])
                j2++;
            extent_end = j2;
        }

        float width = 0.0f;
        if (!ci->comp_count || sole)
            width = (float)ci->cols * g->cell_w
                  - comp_left(ci, comp_first, g->cell_w);
        else
            width = (float)ci->comp_cells[comp_first] * comp_scale(ci)
                  * g->cell_w;

        bool allocated = (ci == prev_ci && comp_first == prev_comp);
        if (!allocated) {
            float nat_sum = 0.0f;
            for (UINT32 k = i; k < extent_end; k++)
                nat_sum += orig_adv ? orig_adv[k] : 0.0f;

            /* the width tiles proportionally to the natural advances:
             * zero-advance glyphs (combining marks, ZWJ) stay glued to
             * the base instead of drifting a cell right; spacing
             * glyphs (halfwidth marks, RI pairs) split the slot and
             * never poke out of it */
            for (UINT32 k = i; k < extent_end; k++) {
                if (nat_sum > 0.01f && orig_adv)
                    new_advances[k] = width * (orig_adv[k] / nat_sum);
                else
                    new_advances[k] = (k == i) ? width : 0.0f;
            }

            /* the slot each glyph must stay in: with a fine DW split
             * the strict component cell run; when DWrite merged the
             * cluster into one group the glyph-to-component mapping is
             * not observable — slot by the whole cluster span */
            if (g->record) {
                float vl, vr;
                if (!ci->comp_count || sole) {
                    vl = ci->left;
                    vr = ci->left + (float)ci->cols * g->cell_w;
                } else {
                    vl = ci->left + comp_left(ci, comp_first, g->cell_w);
                    vr = vl + (float)ci->comp_cells[comp_first]
                             * comp_scale(ci) * g->cell_w;
                }
                for (UINT32 k = i; k < extent_end; k++) {
                    if (record_base + k >= g->record_cap) break;
                    g->record[record_base + k].valid_left  = vl;
                    g->record[record_base + k].valid_right = vr;
                }
            }

            if (warn_checks) {
                float sum = 0.0f;
                for (UINT32 k = i; k < extent_end; k++)
                    sum += new_advances[k];
                if (std::fabs(sum - width) > 0.05f) {
                    static std::atomic<bool> sum_logged{ false };
                    if (!sum_logged.exchange(true))
                        win_log(WIN_LOG_WARN,
                                "grid: cluster sum %.3f != width %.3f (cols=%u)"
                                " (further mismatches not logged)",
                                sum, width, ci->cols);
                }
            }
            if (debug_checks)
                win_log(WIN_LOG_TRACE,
                        "alloc: pos=%u comp=%u/%u sole=%d width=%.2f "
                        "extent=%u nat=%.2f",
                        cluster_pos, comp_first, ci->comp_count, sole ? 1 : 0,
                        width, extent_end - i, nat_sum);
        }

        prev_ci = ci;
        prev_comp = comp_first;
        i = j;
    }

    run.glyphAdvances = new_advances.data();
    run.glyphOffsets  = new_offsets.data();

    /* one DrawGlyphRun per maximal sub-run of one cluster; ink brush
     * follows the cluster's dim/style, grid positions stay untouched */
    UINT32 s = 0;
    while (s < run.glyphCount) {
        const BrdGlyphCluster *ci = find_cluster(g, run_text_base + glyph_pos[s]);
        ID2D1SolidColorBrush *ink = cluster_brush(g, ci);

        UINT32 j = s + 1;
        while (j < run.glyphCount) {
            const BrdGlyphCluster *cj = find_cluster(g, run_text_base + glyph_pos[j]);
            if (cj != ci) break;   /* each cluster starts at its own slot */
            j++;
        }

        DWRITE_GLYPH_RUN sub = run;
        sub.glyphIndices  = run.glyphIndices + s;
        sub.glyphAdvances = new_advances.data() + s;
        sub.glyphOffsets  = new_offsets.data() + s;
        sub.glyphCount    = j - s;

        float intra = 0.0f;
        if (ci && ci->comp_count)
            intra = comp_left(ci, comp_index_of(ci,
                              run_text_base + glyph_pos[s] - ci->text_pos),
                              g->cell_w);
        if (ci && !std::isnan(piece_anchor[s]))
            intra = piece_anchor[s];
        float origin_x = snap_to_third(g->origin_x + (ci ? ci->left : 0.0f)
                                       + intra);
        /* The box the monochrome path tiles with these advances. It never
         * grows past the cluster's slot: a ZWJ chain can hand the first
         * DWrite group the whole slot and allocate its components again. */
        float box_w = 0.0f;
        for (UINT32 k2 = s; k2 < j; k2++) box_w += new_advances[k2];
        if (ci) {
            const float slot_right = g->origin_x + ci->left
                                   + (float)ci->cols * g->cell_w;
            if (origin_x + box_w > slot_right)
                box_w = slot_right - origin_x;
            if (box_w < 0.0f) box_w = 0.0f;
        }

        if (g->record) {
            float x = origin_x - g->origin_x;
            for (UINT32 k2 = s; k2 < j; k2++) {
                if (g->record_len >= g->record_cap) return S_OK;
                BrdGlyphPos *rp = &g->record[g->record_len++];
                rp->x        = x;
                rp->y        = baseline_y;
                rp->adv      = new_advances[k2];
                rp->text_pos = run_text_base + glyph_pos[k2];
                rp->style    = ci ? ci->style : 0;
                x += rp->adv;
            }
        } else {
            bool color = false;
            const bool color_slot = ci && ci->color;
            if (color_slot && g->color_rt) {
                DWRITE_GLYPH_RUN nat = sub;
                if (std::isnan(piece_anchor[s])) {
                    /* color layers take the natural shape and advances;
                     * the helper centers or fits the run in its box */
                    nat.glyphAdvances = orig_adv ? orig_adv + s : NULL;
                    nat.glyphOffsets  = orig_off ? orig_off + s : NULL;
                }
                color = draw_color_cluster(g, &nat, origin_x, box_w, ink,
                                           g->base_baseline, mode);
            }
            if (!color) {
                if (color_slot && !g->color_rt
                    && std::isnan(piece_anchor[s])) {
                    /* No color layers: the emoji font's own glyph still
                     * keeps its natural shape, and the fit keeps it inside
                     * the grid box instead of overrunning the neighbour. */
                    DWRITE_GLYPH_RUN nat = sub;
                    nat.glyphAdvances = orig_adv ? orig_adv + s : NULL;
                    nat.glyphOffsets  = orig_off ? orig_off + s : NULL;
                    draw_mono_fitted(g, &nat, origin_x, box_w, ink, mode);
                } else {
                    GridGlyphRenderer::g_target->DrawGlyphRun(
                        D2D1::Point2F(origin_x, g->base_baseline), &sub, ink,
                        mode);
                }
                g->drawn += sub.glyphCount;
            }
        }
        s = j;
    }
    return S_OK;
}

/* ── public surface ────────────────────────────────────────────────── */

extern "C" {

static ID2D1Factory   *s_d2d_factory      = NULL;
static int             s_d2d_factory_refs = 0;
static IDWriteFactory *s_dw_factory       = NULL;
static int             s_dw_factory_refs  = 0;
/* The print machine may release its DWrite factory on a pool thread
 * (teardown), while the UI creates or drops the screen renderer. The D2D
 * factory is UI-only today, but its refcount follows the same rule. */
static std::mutex      s_dw_mutex;
static std::mutex      s_d2d_mutex;

HRESULT brd_d2d_factory_create(BrdD2DFactory **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    std::lock_guard<std::mutex> g(s_d2d_mutex);
    if (!s_d2d_factory) {
        ID2D1Factory *f = NULL;
        HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &f);
        if (FAILED(hr)) return hr;
        s_d2d_factory = f;
    }
    s_d2d_factory_refs++;
    *out = s_d2d_factory;
    return S_OK;
}

void brd_d2d_factory_release(BrdD2DFactory *f)
{
    if (!f) return;
    std::lock_guard<std::mutex> g(s_d2d_mutex);
    if (f != s_d2d_factory) { f->Release(); return; }
    if (s_d2d_factory_refs > 0 && --s_d2d_factory_refs == 0) {
        f->Release();
        s_d2d_factory = NULL;
    }
}

HRESULT brd_dw_factory_create(BrdDWFactory **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    std::lock_guard<std::mutex> g(s_dw_mutex);
    if (!s_dw_factory) {
        LARGE_INTEGER ptc;
        QueryPerformanceCounter(&ptc);
        IDWriteFactory *f = NULL;
        HRESULT hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                                         BRD_IID(IDWriteFactory),
                                         reinterpret_cast<IUnknown **>(&f));
        if (FAILED(hr)) return hr;
        s_dw_factory = f;
        if (win_log_prof())
            win_log(WIN_LOG_INFO, "prof: dwrite factory %.1f ms",
                    win_log_prof_ms(ptc));
    }
    s_dw_factory_refs++;
    *out = s_dw_factory;
    return S_OK;
}

void brd_dw_factory_release(BrdDWFactory *f)
{
    if (!f) return;
    std::lock_guard<std::mutex> g(s_dw_mutex);
    if (f != s_dw_factory) { f->Release(); return; }
    if (s_dw_factory_refs > 0 && --s_dw_factory_refs == 0) {
        f->Release();
        s_dw_factory = NULL;
    }
}

BrdRenderParams *brd_dw_build_render_params(BrdDWFactory *f)
{
    IDWriteRenderingParams *defaults = NULL;
    if (FAILED(f->CreateRenderingParams(&defaults)) || !defaults) {
        win_log(WIN_LOG_WARN, "render params: system defaults unavailable");
        return NULL;
    }

    FLOAT gamma    = defaults->GetGamma();
    FLOAT contrast = defaults->GetEnhancedContrast();
    FLOAT ct       = defaults->GetClearTypeLevel();
    defaults->Release();

    IDWriteRenderingParams *custom = NULL;
    HRESULT hr = f->CreateCustomRenderingParams(
        gamma, contrast, ct,
        DWRITE_PIXEL_GEOMETRY_RGB,
        DWRITE_RENDERING_MODE_CLEARTYPE_NATURAL,
        &custom);
    if (FAILED(hr) || !custom) {
        win_log(WIN_LOG_WARN, "render params: custom set failed: hr=0x%08lX",
                (unsigned long)hr);
        return NULL;
    }
    return custom;
}

void brd_dw_render_params_release(BrdRenderParams *rp)
{
    if (rp) rp->Release();
}

HRESULT brd_dw_create_text_format(BrdDWFactory *f, const WCHAR *family,
                                  float size_px, BrdTextFormat **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!f) return E_INVALIDARG;
    IDWriteTextFormat *fmt = NULL;
    HRESULT hr = f->CreateTextFormat(
        family, NULL,
        DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, size_px, L"", &fmt);
    if (SUCCEEDED(hr)) {
        HR_CHECK_ASSERT(fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP),
                        "SetWordWrapping");
        /* DWrite rejects SetIncrementalTabStop(0) with E_INVALIDARG. The
         * default zero stop is the state this renderer wants: tabs are
         * laid out by the cell map, never by DWrite. */
    }
    *out = fmt;
    return hr;
}

void brd_dw_text_format_release(BrdTextFormat *fmt)
{
    if (fmt) fmt->Release();
}

int brd_dw_pick_font_family(BrdDWFactory *f,
                            const WCHAR *const *candidates, UINT32 count)
{
    LARGE_INTEGER ptc;
    QueryPerformanceCounter(&ptc);
    IDWriteFontCollection *coll = NULL;
    /* FALSE: the family set is fixed and picked once at startup; skip
     * the per-call update check (slowest on a cold OS font cache) */
    if (FAILED(f->GetSystemFontCollection(&coll, FALSE)) || !coll)
        return -1;
    if (win_log_prof())
        win_log(WIN_LOG_INFO, "prof: font collection %.1f ms",
                win_log_prof_ms(ptc));

    int found = -1;
    for (UINT32 i = 0; i < count; i++) {
        UINT32 index = 0;
        BOOL exists = FALSE;
        if (SUCCEEDED(coll->FindFamilyName(candidates[i], &index, &exists))
            && exists) {
            found = (int)i;
            break;
        }
    }
    coll->Release();
    return found;
}

void brd_dw_measure_cell(BrdDWFactory *f, BrdTextFormat *fmt,
                         float *out_cell_w, float *out_line_h,
                         float *out_ascent)
{
    if (!f || !fmt || !out_cell_w || !out_line_h || !out_ascent) return;
    *out_cell_w = 0.0f;
    *out_line_h = 0.0f;
    *out_ascent = 0.0f;

    const WCHAR k_probe[] = L"MMMMMMMMMMMM";
    IDWriteTextLayout *tmp = NULL;
    if (FAILED(f->CreateTextLayout(k_probe, 12, fmt,
                                          1000.0f, 100.0f, &tmp)))
        return;
    DWRITE_TEXT_METRICS m = { 0 };
    HR_CHECK(tmp->GetMetrics(&m), "cell metrics");
    tmp->Release();

    float w = m.widthIncludingTrailingWhitespace / 12.0f;
    *out_cell_w = snap_to_third(w);

    const WCHAR k_line[] = L"Mg";
    if (FAILED(f->CreateTextLayout(k_line, 2, fmt,
                                          100.0f, 100.0f, &tmp)))
        return;
    DWRITE_TEXT_METRICS lm_metrics = { 0 };
    HR_CHECK(tmp->GetMetrics(&lm_metrics), "line metrics");
    *out_line_h = lm_metrics.height;

    DWRITE_LINE_METRICS lm = { 0 };
    UINT32 lm_count = 0;
    HRESULT hr = tmp->GetLineMetrics(&lm, 1, &lm_count);
    if (SUCCEEDED(hr) && lm_count >= 1)
        *out_ascent = lm.baseline;
    else if (FAILED(hr))
        win_log(WIN_LOG_WARN, "line ascent: hr=0x%08lX", (unsigned long)hr);
    tmp->Release();

    win_log(WIN_LOG_INFO, "cell: w=%.3f h=%.3f ascent=%.3f",
            *out_cell_w, *out_line_h, *out_ascent);
}

void brd_dw_measure_ascent(BrdDWFactory *f, BrdTextFormat *fmt,
                           float *out_ascent)
{
    if (!f || !fmt || !out_ascent) return;
    *out_ascent = 0.0f;
    const WCHAR k_line[] = L"Mg";
    IDWriteTextLayout *tmp = NULL;
    if (FAILED(f->CreateTextLayout(k_line, 2, fmt,
                                          100.0f, 100.0f, &tmp)))
        return;
    DWRITE_LINE_METRICS lm = { 0 };
    UINT32 count = 0;
    HRESULT hr = tmp->GetLineMetrics(&lm, 1, &count);
    if (SUCCEEDED(hr) && count >= 1)
        *out_ascent = lm.baseline;
    else if (FAILED(hr))
        win_log(WIN_LOG_WARN, "font ascent: hr=0x%08lX", (unsigned long)hr);
    tmp->Release();
}

HRESULT brd_dw_create_text_layout(BrdDWFactory *f, const WCHAR *str,
                                  UINT32 len, BrdTextFormat *fmt,
                                  float max_w, float max_h,
                                  BrdTextLayout **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!f || !fmt) return E_INVALIDARG;
    IDWriteTextLayout *layout = NULL;
    HRESULT hr = f->CreateTextLayout(str, len, fmt,
                                            max_w, max_h, &layout);
    if (FAILED(hr) || !layout) return FAILED(hr) ? hr : E_FAIL;

    BrdLayoutImpl *li = new (std::nothrow) BrdLayoutImpl;
    if (!li) {
        layout->Release();
        return E_OUTOFMEMORY;
    }
    li->tl        = layout;
    li->nat_ready = false;
    *out = li;
    return S_OK;
}

void brd_dw_text_layout_release(BrdTextLayout *layout)
{
    if (!layout) return;
    BrdLayoutImpl *li = layout;
    li->tl->Release();
    delete li;
}

static void target_free(BrdRenderTarget *t)
{
    if (!t) return;
    if (t->kind == TargetKind::D3D) {
        if (t->dc4) t->dc4->Release();
        if (t->dw4) t->dw4->Release();
        if (t->target_bitmap) t->target_bitmap->Release();
        if (t->d2d_ctx) t->d2d_ctx->Release();
        if (t->d2d_device) t->d2d_device->Release();
        if (t->swap) t->swap->Release();
        if (t->d3d_ctx) t->d3d_ctx->Release();
        if (t->d3d_device) t->d3d_device->Release();
    } else if (t->kind == TargetKind::CmdList) {
        if (t->d2d_ctx) t->d2d_ctx->SetTarget(NULL);
        if (t->cmdlist) t->cmdlist->Release();
        if (t->d2d_ctx) t->d2d_ctx->Release();
        /* d2d_device is the print machine's, never released here */
    } else if (t->owns_base && t->base) {
        t->base->Release();
    }
    delete t;
}

static HRESULT d3d_make_bitmap(ID2D1DeviceContext *ctx, IDXGISwapChain1 *swap,
                               DXGI_FORMAT format, ID2D1Bitmap1 **out)
{
    *out = NULL;
    if (!ctx || !swap) return E_POINTER;
    IDXGISurface *surface = NULL;
    HRESULT hr = swap->GetBuffer(0, BRD_IID(IDXGISurface),
                                 reinterpret_cast<void **>(&surface));
    if (FAILED(hr) || !surface) return FAILED(hr) ? hr : E_FAIL;
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(format, D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f);
    hr = ctx->CreateBitmapFromDxgiSurface(surface, &bp, out);
    surface->Release();
    return hr;
}

static HRESULT d3d_bind_target(BrdRenderTarget *t)
{
    if (!t || !t->d2d_ctx || !t->swap) return E_POINTER;
    if (t->target_bitmap) {
        t->d2d_ctx->SetTarget(NULL);
        t->target_bitmap->Release();
        t->target_bitmap = NULL;
    }
    ID2D1Bitmap1 *bitmap = NULL;
    HRESULT hr = d3d_make_bitmap(t->d2d_ctx, t->swap, t->format, &bitmap);
    if (FAILED(hr) || !bitmap) return FAILED(hr) ? hr : E_FAIL;
    t->target_bitmap = bitmap;
    t->d2d_ctx->SetTarget(bitmap);
    return S_OK;
}

static HRESULT create_d3d_device(UINT32 flags, ID3D11Device **out_dev,
                                  ID3D11DeviceContext **out_ctx,
                                  D3D_FEATURE_LEVEL *out_level)
{
    static const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0,
        D3D_FEATURE_LEVEL_9_3,  D3D_FEATURE_LEVEL_9_2,
        D3D_FEATURE_LEVEL_9_1,
    };
    const UINT count = (UINT)(sizeof levels / sizeof levels[0]);
    D3D_FEATURE_LEVEL got = D3D_FEATURE_LEVEL_9_1;
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL,
                                   flags, levels, count, D3D11_SDK_VERSION,
                                   out_dev, &got, out_ctx);
    if (hr == E_INVALIDARG) {
        /* 11_1 is rejected on pre-Win8 runtimes: retry without it */
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, flags,
                               levels + 1, count - 1, D3D11_SDK_VERSION,
                               out_dev, &got, out_ctx);
    }
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, flags,
                               levels + 1, count - 1, D3D11_SDK_VERSION,
                               out_dev, &got, out_ctx);
    }
    if (out_level) *out_level = got;
    return hr;
}

static UINT32 d3d_max_dim(D3D_FEATURE_LEVEL level)
{
    switch (level) {
    case D3D_FEATURE_LEVEL_11_1:
    case D3D_FEATURE_LEVEL_11_0:
        return 16384;
    case D3D_FEATURE_LEVEL_10_1:
    case D3D_FEATURE_LEVEL_10_0:
        return 8192;
    case D3D_FEATURE_LEVEL_9_3:
        return 4096;
    default:
        return 2048;
    }
}

static HRESULT create_d3d_target(BrdD2DFactory *f, BrdDWFactory *dw,
                                 HWND hwnd, UINT32 w, UINT32 h,
                                 BrdRenderParams *rp, BrdRenderTarget **out)
{
    *out = NULL;
    ID2D1Factory1 *factory1 = NULL;
    IDWriteFactory4 *dw4 = NULL;
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *d3d_ctx = NULL;
    IDXGIDevice *dxgi = NULL;
    IDXGIAdapter *adapter = NULL;
    IDXGIFactory2 *factory2 = NULL;
    IDXGISwapChain1 *swap = NULL;
    ID2D1Device *d2d_device = NULL;
    ID2D1DeviceContext *d2d_ctx = NULL;
    ID2D1DeviceContext4 *dc4 = NULL;
    ID2D1Bitmap1 *bitmap = NULL;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_9_1;

    HRESULT hr = f->QueryInterface(BRD_IID(ID2D1Factory1),
                                    reinterpret_cast<void **>(&factory1));
    if (FAILED(hr) || !factory1) {
        if (factory1) factory1->Release();
        return FAILED(hr) ? hr : E_NOINTERFACE;
    }
    hr = dw->QueryInterface(BRD_IID(IDWriteFactory4),
                            reinterpret_cast<void **>(&dw4));
    if (FAILED(hr) || !dw4) {
        if (dw4) dw4->Release();
        factory1->Release();
        return FAILED(hr) ? hr : E_NOINTERFACE;
    }

    hr = create_d3d_device(D3D11_CREATE_DEVICE_BGRA_SUPPORT, &device,
                            &d3d_ctx, &fl);
    if (FAILED(hr) || !device) goto fail;

    const UINT32 max_dim = d3d_max_dim(fl);
    if (w > max_dim) {
        win_log(WIN_LOG_WARN,
                "d2d: target width %lu clamped to %lu (feature limit)",
                (unsigned long)w, (unsigned long)max_dim);
        w = max_dim;
    }
    if (h > max_dim) {
        win_log(WIN_LOG_WARN,
                "d2d: target height %lu clamped to %lu (feature limit)",
                (unsigned long)h, (unsigned long)max_dim);
        h = max_dim;
    }
    if (!w) w = 1;
    if (!h) h = 1;
    hr = device->QueryInterface(BRD_IID(IDXGIDevice),
                                reinterpret_cast<void **>(&dxgi));
    if (FAILED(hr) || !dxgi) goto fail;
    hr = dxgi->GetAdapter(&adapter);
    if (FAILED(hr) || !adapter) goto fail;
    hr = adapter->GetParent(BRD_IID(IDXGIFactory2),
                            reinterpret_cast<void **>(&factory2));
    if (FAILED(hr) || !factory2) goto fail;

    {
        DXGI_SWAP_CHAIN_DESC1 sd = {};
        sd.Width        = w ? w : 1;
        sd.Height       = h ? h : 1;
        sd.Format       = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage  = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount  = 2;
        sd.SwapEffect   = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        sd.AlphaMode    = DXGI_ALPHA_MODE_IGNORE;
        hr = factory2->CreateSwapChainForHwnd(device, hwnd, &sd, NULL, NULL,
                                              &swap);
        if (hr == E_INVALIDARG) {
            sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            hr = factory2->CreateSwapChainForHwnd(device, hwnd, &sd, NULL,
                                                  NULL, &swap);
        }
        if (FAILED(hr) || !swap) goto fail;
        factory2->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    }

    hr = factory1->CreateDevice(dxgi, &d2d_device);
    if (FAILED(hr) || !d2d_device) goto fail;
    hr = d2d_device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
                                         &d2d_ctx);
    if (FAILED(hr) || !d2d_ctx) goto fail;
    if (FAILED(d2d_ctx->QueryInterface(BRD_IID(ID2D1DeviceContext4),
                                       reinterpret_cast<void **>(&dc4))))
        dc4 = NULL;
    d2d_ctx->SetDpi(96.0f, 96.0f);
    d2d_ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    if (rp) d2d_ctx->SetTextRenderingParams(rp);

    hr = d3d_make_bitmap(d2d_ctx, swap, DXGI_FORMAT_B8G8R8A8_UNORM, &bitmap);
    if (FAILED(hr) || !bitmap) goto fail;
    d2d_ctx->SetTarget(bitmap);

    {
        BrdRenderTarget *t = new (std::nothrow) BrdRenderTarget();
        if (!t) { hr = E_OUTOFMEMORY; goto fail; }
        t->kind = TargetKind::D3D;
        t->base = d2d_ctx;
        t->owns_base = true;
        t->hwnd = NULL;
        t->d3d_device = device;
        t->d3d_ctx = d3d_ctx;
        t->swap = swap;
        t->d2d_device = d2d_device;
        t->d2d_ctx = d2d_ctx;
        t->dc4 = dc4;
        t->dw4 = dw4;
        t->target_bitmap = bitmap;
        t->format = DXGI_FORMAT_B8G8R8A8_UNORM;
        t->width = w;
        t->height = h;
        t->max_dim = max_dim;
        *out = t;
    }
    factory1->Release();
    adapter->Release();
    factory2->Release();
    dxgi->Release();
    return S_OK;

fail:
    if (bitmap) bitmap->Release();
    if (dc4) dc4->Release();
    if (d2d_ctx) d2d_ctx->Release();
    if (d2d_device) d2d_device->Release();
    if (swap) swap->Release();
    if (factory2) factory2->Release();
    if (adapter) adapter->Release();
    if (dxgi) dxgi->Release();
    if (d3d_ctx) d3d_ctx->Release();
    if (device) device->Release();
    if (dw4) dw4->Release();
    if (factory1) factory1->Release();
    return FAILED(hr) ? hr : E_FAIL;
}

HRESULT brd_d2d_create_target(BrdD2DFactory *f, BrdDWFactory *dw, HWND hwnd,
                              UINT32 w, UINT32 h, BrdRenderParams *rp,
                              BrdRenderTarget **out)
{
    if (!out) return E_POINTER;
    if (g_backend != BRD_RENDER_BACKEND_D2D) {
        HRESULT hr = create_d3d_target(f, dw, hwnd, w, h, rp, out);
        if (SUCCEEDED(hr)) return hr;
        win_log(WIN_LOG_WARN,
                "render: d3d unavailable hr=0x%08lX, falling back to d2d",
                (unsigned long)hr);
    }
    return brd_d2d_create_hwnd_target(f, hwnd, w, h, rp, out);
}

int brd_d2d_target_color(BrdRenderTarget *rt)
{
    return rt && rt->kind == TargetKind::D3D && rt->dc4 != NULL;
}

HRESULT brd_d2d_create_hwnd_target(BrdD2DFactory *f, HWND hwnd,
                                   UINT32 w, UINT32 h, BrdRenderParams *rp,
                                   BrdRenderTarget **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    ID2D1HwndRenderTarget *target = NULL;
    HRESULT hr = f->CreateHwndRenderTarget(
        D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(),
            96.0f, 96.0f),           /* identity: 1 DIP == 1 px */
        D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(w, h)),
        &target);
    if (FAILED(hr) || !target) return FAILED(hr) ? hr : E_FAIL;

    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    if (rp) target->SetTextRenderingParams(rp);

    BrdRenderTarget *t = new (std::nothrow) BrdRenderTarget();
    if (!t) {
        target->Release();
        return E_OUTOFMEMORY;
    }
    t->kind = TargetKind::Hwnd;
    t->base = target;
    t->owns_base = true;
    t->hwnd = target;
    *out = t;
    return S_OK;
}

HRESULT brd_d2d_cmdlist_target_create(BrdD2DDevice *dev,
                                      BrdRenderTarget **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!dev) return E_POINTER;
    ID2D1DeviceContext *ctx = NULL;
    HRESULT hr = dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
                                          &ctx);
    if (FAILED(hr))
        return hr;
    ID2D1CommandList *cl = NULL;
    hr = ctx->CreateCommandList(&cl);
    if (FAILED(hr)) {
        ctx->Release();
        return hr;
    }
    ctx->SetTarget(cl);
    /* print pages must be AA-neutral: ClearType fringes would be baked
     * into every recorded glyph run (same rule as the WIC canvas) */
    ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    ctx->SetTextRenderingParams(NULL);

    BrdRenderTarget *t = new (std::nothrow) BrdRenderTarget();
    if (!t) {
        cl->Release();
        ctx->Release();
        return E_OUTOFMEMORY;
    }
    t->kind        = TargetKind::CmdList;
    t->base        = ctx;    /* ID2D1RenderTarget view of the context */
    t->d2d_ctx     = ctx;
    t->cmdlist     = cl;
    t->d2d_device  = dev;    /* borrowed: owned by the print machine */
    t->owns_base   = false;
    *out = t;
    return S_OK;
}

HRESULT brd_d2d_cmdlist_target_close(BrdRenderTarget *rt, BrdDCmdList **out)
{
    if (out) *out = NULL;
    if (!rt || !out) return E_POINTER;
    if (rt->kind != TargetKind::CmdList || !rt->cmdlist)
        return E_INVALIDARG;
    HRESULT hr = rt->cmdlist->Close();
    if (SUCCEEDED(hr)) {
        *out = rt->cmdlist;   /* ownership moves to the caller */
        rt->cmdlist = NULL;
    }
    brd_d2d_target_release(rt);
    return hr;
}

#ifdef BRED4_RENDER_DIAGNOSTICS
static HRESULT g_fail_next_resize;

void brd_d2d_test_fail_next_resize(HRESULT hr)
{
    g_fail_next_resize = hr;
}

bool brd_d2d_debug_target_alive(BrdRenderTarget *rt)
{
    return rt && rt->kind == TargetKind::D3D && rt->target_bitmap != NULL;
}
#endif

HRESULT brd_d2d_target_resize(BrdRenderTarget *rt, UINT32 w, UINT32 h)
{
    if (!rt) return E_POINTER;
    if (rt->kind == TargetKind::D3D) {
        if (!w || !h) return S_OK;      /* minimized: keep buffers */
        if (rt->max_dim && (w > rt->max_dim || h > rt->max_dim)) {
            const UINT32 rw = w, rh = h;
            if (w > rt->max_dim) w = rt->max_dim;
            if (h > rt->max_dim) h = rt->max_dim;
            static ULONGLONG last_clamp_log;
            const ULONGLONG now = GetTickCount64();
            if (now - last_clamp_log > 1000) {
                last_clamp_log = now;
                win_log(WIN_LOG_WARN,
                        "d2d: resize %lux%lu clamped to %lux%lu "
                        "(feature limit)",
                        (unsigned long)rw, (unsigned long)rh,
                        (unsigned long)w, (unsigned long)h);
            }
        }
        ID2D1Bitmap1 *old = rt->target_bitmap;
        if (old) {
            rt->d2d_ctx->SetTarget(NULL);
            old->Release();
            rt->target_bitmap = NULL;
        }
        HRESULT hr;
#ifdef BRED4_RENDER_DIAGNOSTICS
        if (g_fail_next_resize != S_OK) {
            hr = g_fail_next_resize;
            g_fail_next_resize = S_OK;
        } else
#endif
        {
            hr = rt->swap->ResizeBuffers(0, w, h, rt->format, 0);
        }
        if (FAILED(hr)) return hr;
        rt->width  = w;
        rt->height = h;
        return d3d_bind_target(rt);
    }
    if (rt->kind == TargetKind::Wic) return E_NOTIMPL;
    if (!rt->hwnd) return E_FAIL;
    /* a minimized window keeps its buffers, like the D3D target */
    if (!w || !h) return S_OK;
    return rt->hwnd->Resize(D2D1::SizeU(w, h));
}

void brd_d2d_target_release(BrdRenderTarget *rt)
{
    /* A WIC target is a value owned by its canvas; the renderer only
     * borrows it while dumping a PNG. */
    if (rt && rt->kind == TargetKind::Wic) return;
    target_free(rt);
}

void brd_d2d_target_size(const BrdRenderTarget *rt, UINT32 *out_w,
                         UINT32 *out_h)
{
    if (out_w) *out_w = rt ? rt->width : 0;
    if (out_h) *out_h = rt ? rt->height : 0;
}

void brd_d2d_target_begin_draw(BrdRenderTarget *rt)
{
    if (rt && rt->base) rt->base->BeginDraw();
}

HRESULT brd_d2d_target_end_draw(BrdRenderTarget *rt)
{
    if (!rt || !rt->base) return E_POINTER;
    HRESULT hr = rt->base->EndDraw();
    if (FAILED(hr)) return hr;
    if (rt->kind == TargetKind::D3D && rt->swap) {
        HRESULT ph = rt->swap->Present(0, 0);
        if (ph == DXGI_STATUS_OCCLUDED) return S_OK;
        if (FAILED(ph)) return ph;
    }
    return S_OK;
}

int brd_d2d_hresult_is_recreate(HRESULT hr)
{
    static_assert((unsigned long)D2DERR_RECREATE_TARGET == 0x8899000CL,
                  "D2DERR_RECREATE_TARGET moved: device-loss recovery is "
                  "keyed to 0x8899000C");
    return hr == D2DERR_RECREATE_TARGET
        || hr == DXGI_ERROR_DEVICE_REMOVED
        || hr == DXGI_ERROR_DEVICE_RESET
        || hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

void brd_d2d_target_clear(BrdRenderTarget *rt, BrdColor color)
{
    if (!rt || !rt->base) return;
    D2D1_COLOR_F c = as_color(color);
    rt->base->Clear(&c);
}

HRESULT brd_d2d_target_create_brush(BrdRenderTarget *rt, BrdColor color,
                                    BrdBrush **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!rt || !rt->base) return E_POINTER;
    ID2D1SolidColorBrush *brush = NULL;
    HRESULT hr = rt->base->CreateSolidColorBrush(as_color(color), &brush);
    *out = brush;
    return hr;
}

void brd_d2d_brush_release(BrdBrush *brush)
{
    if (brush) brush->Release();
}

void brd_d2d_target_fill_rect(BrdRenderTarget *rt, float x, float y,
                              float w, float h, BrdBrush *brush)
{
    if (!rt || !rt->base || w <= 0.0f || h <= 0.0f) return;
    D2D1_RECT_F rect = { x, y, x + w, y + h };
    rt->base->FillRectangle(&rect, brush);
}

void brd_d2d_target_stroke_rect(BrdRenderTarget *rt, float x, float y,
                                float w, float h, float width,
                                BrdBrush *brush)
{
    if (!rt || !rt->base || !brush || w <= 0.0f || h <= 0.0f || width <= 0.0f)
        return;
    D2D1_RECT_F rect = { x, y, x + w, y + h };
    rt->base->DrawRectangle(&rect, brush, width, NULL);
}

void brd_d2d_target_fill_round_rect(BrdRenderTarget *rt, float x, float y,
                                    float w, float h, float rx, float ry,
                                    BrdBrush *brush)
{
    if (!rt || !rt->base || !brush || w <= 0.0f || h <= 0.0f) return;
    if (rx < 0.0f) rx = 0.0f;
    if (ry < 0.0f) ry = 0.0f;
    if (rx > w * 0.5f) rx = w * 0.5f;
    if (ry > h * 0.5f) ry = h * 0.5f;
    D2D1_ROUNDED_RECT rr = { { x, y, x + w, y + h }, rx, ry };
    rt->base->FillRoundedRectangle(&rr, brush);
}

void brd_d2d_target_fill_ellipse(BrdRenderTarget *rt, float cx, float cy,
                                 float rx, float ry, BrdBrush *brush)
{
    if (!rt || !rt->base || !brush || rx <= 0.0f || ry <= 0.0f) return;
    D2D1_ELLIPSE e = { { cx, cy }, rx, ry };
    rt->base->FillEllipse(&e, brush);
}

void brd_d2d_target_draw_line(BrdRenderTarget *rt, float x0, float y0,
                              float x1, float y1, BrdBrush *brush,
                              float width)
{
    if (!rt || !rt->base || !brush || width <= 0.0f) return;
    D2D1_POINT_2F a = { x0, y0 };
    D2D1_POINT_2F b = { x1, y1 };
    rt->base->DrawLine(a, b, brush, width, NULL);
}

void brd_dw_draw_grid_text(BrdRenderTarget *rt, BrdTextLayout *layout,
                           float origin_x, float row_baseline, BrdBrush *brush,
                           BrdBrush *dim_brush, BrdBrush *const *syntax,
                           int syntax_count,
                           const BrdGlyphCluster *clusters, UINT32 count,
                           float cell_w, bool all_simple,
                           float clip_top, float clip_h)
{
    if (!rt || !layout || !clusters || count == 0) return;
    GridContext ctx;
    ctx.drawn = 0;
    GridGlyphRenderer::g_target = rt->base;
    ctx.color_rt   = brd_d2d_target_color(rt) ? rt : NULL;
    ctx.clip_top   = clip_top;
    ctx.clip_h     = clip_h;
    ctx.color_possible = false;
    for (UINT32 i = 0; i < count; i++)
        if (clusters[i].color) { ctx.color_possible = true; break; }
    HRESULT hr = E_FAIL;
    try {
        /* layout_nat and the callback's vector scratch can throw
         * bad_alloc; nothing may unwind through the C frames above */
        UINT32 nat_count = 0;
        const ClusterNat *nat = layout_nat(layout, &nat_count);
        ctx.clusters   = clusters;
        ctx.count      = count;
        ctx.origin_x   = origin_x;
        ctx.base_baseline = row_baseline;
        ctx.cell_w     = cell_w;
        ctx.all_simple = all_simple;
        ctx.brush      = brush;
        ctx.dim_brush  = dim_brush;
        ctx.syntax     = syntax;
        ctx.syntax_count = syntax_count;
        ctx.record     = NULL;
        ctx.record_cap = 0;
        ctx.record_len = 0;
        ctx.nat        = nat;
        ctx.nat_count  = nat_count;
        ctx.nat_chars  = nat_count ? nat[nat_count - 1].start : 0;
        hr = li_tl(layout)->Draw(&ctx, &g_grid_renderer, 0.0f, 0.0f);
    } catch (...) {
        win_log(WIN_LOG_ERROR, "grid text draw: C++ exception");
        hr = E_FAIL;
    }
    GridGlyphRenderer::g_target = NULL;
    if (FAILED(hr) || win_log_get_level() >= WIN_LOG_TRACE)
        win_log(WIN_LOG_TRACE, "grid text draw: glyphs=%u hr=0x%08lX",
                (unsigned)ctx.drawn, (unsigned long)hr);
}

#ifdef BRED4_RENDER_DIAGNOSTICS
void brd_dw_debug_color_run_fit(float box_x, float box_w, float total,
                                float *origin_x, float *scale)
{
    if (!origin_x || !scale) return;
    color_run_fit(box_x, box_w, total, origin_x, scale);
}

UINT32 brd_dw_draw_grid_text_recorded(BrdRenderTarget *rt,
                                      BrdTextLayout *layout, float origin_x,
                                      const BrdGlyphCluster *clusters,
                                      UINT32 count, float cell_w,
                                      bool all_simple,
                                      BrdGlyphPos *out, UINT32 max)
{
    if (!layout || !out || max == 0) return 0;
    GridContext ctx;
    ctx.record_len = 0;
    ctx.drawn      = 0;
    ID2D1RenderTarget *save_target = GridGlyphRenderer::g_target;
    GridGlyphRenderer::g_target = rt ? rt->base : NULL;
    HRESULT hr = E_FAIL;
    try {
        /* layout_nat and the callback's vector scratch can throw
         * bad_alloc; nothing may unwind through the C frames above */
        UINT32 nat_count = 0;
        const ClusterNat *nat = layout_nat(layout, &nat_count);
        ctx.clusters   = clusters;
        ctx.count      = count;
        ctx.origin_x   = origin_x;
        ctx.cell_w     = cell_w;
        ctx.all_simple = all_simple;
        ctx.brush      = NULL;
        ctx.dim_brush  = NULL;
        ctx.syntax     = NULL;
        ctx.syntax_count = 0;
        ctx.record     = out;
        ctx.record_cap = max;
        ctx.base_baseline = 0.0f;
        ctx.color_rt   = NULL;
        ctx.color_possible = false;
        ctx.clip_top   = 0.0f;
        ctx.clip_h     = 0.0f;
        ctx.nat        = nat;
        ctx.nat_count  = nat_count;
        ctx.nat_chars  = nat_count ? nat[nat_count - 1].start : 0;
        hr = li_tl(layout)->Draw(&ctx, &g_grid_renderer, 0.0f, 0.0f);
    } catch (...) {
        win_log(WIN_LOG_ERROR, "recorded draw: C++ exception");
        hr = E_FAIL;
    }
    GridGlyphRenderer::g_target = save_target;
    win_log(WIN_LOG_TRACE, "recorded draw: hr=0x%08lX glyphs=%u",
            (unsigned long)hr, ctx.record_len);
    return ctx.record_len;
}

/* ── offscreen PNG canvas (WIC) ────────────────────────────────────── */

#include <wincodec.h>
#include <ole2.h>

struct BrdPNGCanvasImpl {
    IWICImagingFactory *wic;
    IWICBitmap         *bitmap;
    ID2D1RenderTarget  *rt;
    BrdRenderTarget     target;   /* borrowed wrapper around rt */
};

static IWICImagingFactory *g_wic;

static HRESULT ensure_wic(void)
{
    if (g_wic) return S_OK;
    HRESULT hr = CoInitializeEx(
        NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE && hr != S_FALSE)
        return hr;
    hr = CoCreateInstance(CLSID_WICImagingFactory, NULL,
                          CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_wic));
    return hr;
}

HRESULT brd_png_canvas_create(BrdD2DFactory *d2d, UINT32 width, UINT32 height,
                              BrdPNGCanvas **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!d2d || !width || !height) return E_INVALIDARG;
    HRESULT hr = ensure_wic();
    if (!g_wic) {
        win_log(WIN_LOG_ERROR, "png: WIC init failed hr=0x%08lX",
                (unsigned long)hr);
        return E_FAIL;
    }

    BrdPNGCanvasImpl *c = new (std::nothrow) BrdPNGCanvasImpl();
    if (!c) return E_OUTOFMEMORY;
    c->wic    = g_wic;
    c->bitmap = NULL;
    c->rt     = NULL;
    c->target = BrdRenderTarget();

    hr = g_wic->CreateBitmap(width, height,
                             GUID_WICPixelFormat32bppPBGRA,
                             WICBitmapCacheOnDemand, &c->bitmap);
    if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR, "png: bitmap w%u h%u hr=0x%08lX",
                width, height, (unsigned long)hr);
        delete c; return hr;
    }

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED));
    hr = d2d->CreateWicBitmapRenderTarget(c->bitmap, &props, &c->rt);
    if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR, "png: wic target hr=0x%08lX",
                (unsigned long)hr);
        c->bitmap->Release(); delete c; return hr;
    }
    c->rt->SetDpi(96.0f, 96.0f);
    /* ClearType text silently drops on non-GDI-compatible targets; the
     * default text rendering params still request ClearType, so reset
     * them to match the AA mode we set */
    c->rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    c->rt->SetTextRenderingParams(NULL);
    c->target.kind = TargetKind::Wic;
    c->target.base = c->rt;
    c->target.owns_base = false;

    *out = c;
    return S_OK;
}

BrdRenderTarget *brd_png_canvas_target(BrdPNGCanvas *p)
{
    if (!p) return NULL;
    return &p->target;
}

HRESULT brd_png_canvas_save(BrdPNGCanvas *p, const WCHAR *path)
{
    BrdPNGCanvasImpl *c = p;
    if (!c || !path || !c->rt) return E_POINTER;

    IWICBitmapEncoder *enc = NULL;
    HRESULT hr = c->wic->CreateEncoder(GUID_ContainerFormatPng, NULL, &enc);
    if (SUCCEEDED(hr) && !enc) hr = E_FAIL;

    IWICStream *stream = NULL;
    bool file_touched = false;
    if (SUCCEEDED(hr)) {
        hr = c->wic->CreateStream(&stream);
        if (SUCCEEDED(hr) && !stream) hr = E_FAIL;
    }
    if (SUCCEEDED(hr)) {
        hr = stream->InitializeFromFilename(path, GENERIC_WRITE);
        if (SUCCEEDED(hr)) file_touched = true;
    }
    if (SUCCEEDED(hr))
        hr = enc->Initialize(stream, WICBitmapEncoderNoCache);

    if (SUCCEEDED(hr)) {
        IWICBitmapFrameEncode *frame = NULL;
        IPropertyBag2 *props = NULL;
        hr = enc->CreateNewFrame(&frame, &props);
        if (SUCCEEDED(hr) && !frame) hr = E_FAIL;
        if (SUCCEEDED(hr)) hr = frame->Initialize(props);
        if (SUCCEEDED(hr)) hr = frame->WriteSource(c->bitmap, NULL);
        if (SUCCEEDED(hr)) hr = frame->Commit();
        if (frame) frame->Release();
        if (props) props->Release();
    }
    if (SUCCEEDED(hr)) hr = enc->Commit();

    if (stream) stream->Release();
    if (enc) enc->Release();

    if (FAILED(hr)) {
        /* only the target file may be removed: a failure before the stream
         * opened it must not delete an unrelated pre-existing file */
        if (file_touched) DeleteFileW(path);
        win_log(WIN_LOG_ERROR, "png: save failed hr=0x%08lX",
                (unsigned long)hr);
    }
    return hr;
}

void brd_png_canvas_release(BrdPNGCanvas *p)
{
    if (!p) return;
    BrdPNGCanvasImpl *c = p;
    if (c->rt) c->rt->Release();
    if (c->bitmap) c->bitmap->Release();
    delete c;
}
#endif /* BRED4_RENDER_DIAGNOSTICS */

} /* extern "C" */
