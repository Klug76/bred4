#include "win_d2d_wrap.h"
#include "platform/win32/win_log.h"

#include <d2d1.h>
#include <dwrite.h>

#include <vector>
#include <cmath>
#include <cstdlib>

#define BRD_IID(T) __uuidof(T)

static inline ID2D1Factory           *as_d2d(BrdD2DFactory  *p) { return static_cast<ID2D1Factory *>(p); }
static inline IDWriteFactory         *as_dw (BrdDWFactory   *p) { return static_cast<IDWriteFactory *>(p); }
static inline IDWriteRenderingParams *as_rp (BrdRenderParams *p) { return static_cast<IDWriteRenderingParams *>(p); }
static inline IDWriteTextFormat      *as_tf (BrdTextFormat *p) { return static_cast<IDWriteTextFormat *>(p); }
static inline IDWriteTextLayout      *as_tl (BrdTextLayout *p) { return static_cast<IDWriteTextLayout *>(p); }
static inline ID2D1HwndRenderTarget  *as_rt (BrdRenderTarget *p) { return static_cast<ID2D1HwndRenderTarget *>(p); }
static inline ID2D1SolidColorBrush    *as_br (BrdBrush       *p) { return static_cast<ID2D1SolidColorBrush *>(p); }

static D2D1_COLOR_F as_color(BrdColor c)
{
    D2D1_COLOR_F out = { c.r, c.g, c.b, c.a };
    return out;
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

struct GridContext {
    const BrdGlyphCluster *clusters;
    UINT32 count;
    float origin_x;
    float cell_w;
    ID2D1SolidColorBrush *brush;
    ID2D1SolidColorBrush *dim_brush;
};

static const DWRITE_GLYPH_OFFSET k_zero_offset = { 0.0f, 0.0f };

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
        as_rt(g_target)->GetTransform(reinterpret_cast<D2D1_MATRIX_3X2_F *>(out));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void *, FLOAT *out) override
    {
        FLOAT dpi_x, dpi_y;
        as_rt(g_target)->GetDpi(&dpi_x, &dpi_y);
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

    static ID2D1RenderTarget *g_target;
};

ID2D1RenderTarget *GridGlyphRenderer::g_target = NULL;
static GridGlyphRenderer g_grid_renderer;

HRESULT STDMETHODCALLTYPE GridGlyphRenderer::DrawGlyphRun(
    void *client_ctx, FLOAT, FLOAT baseline_y, DWRITE_MEASURING_MODE mode,
    DWRITE_GLYPH_RUN const *glyph_run,
    DWRITE_GLYPH_RUN_DESCRIPTION const *desc,
    IUnknown *)
{
    GridContext *g = static_cast<GridContext *>(client_ctx);
    if (!g || !g->clusters || g->count == 0 || !glyph_run || glyph_run->glyphCount == 0)
        return E_INVALIDARG;

    DWRITE_GLYPH_RUN run = *glyph_run;
    std::vector<FLOAT> new_advances(run.glyphCount);
    std::vector<DWRITE_GLYPH_OFFSET> new_offsets(run.glyphCount);

    UINT32 run_text_base = desc->textPosition;
    UINT16 const *cluster_map = desc->clusterMap;
    FLOAT const *orig_adv = run.glyphAdvances;
    DWRITE_GLYPH_OFFSET const *orig_off = run.glyphOffsets;

    const bool debug_checks = win_log_get_level() >= WIN_LOG_DEBUG;

    UINT32 i = 0;
    while (i < run.glyphCount) {
        UINT32 cluster_pos = run_text_base + cluster_map[i];
        const BrdGlyphCluster *ci = find_cluster(g, cluster_pos);
        if (!ci) {
            new_advances[i] = orig_adv ? orig_adv[i] : 0.0f;
            new_offsets[i]  = orig_off ? orig_off[i] : k_zero_offset;
            i++;
            continue;
        }

        UINT32 j = i + 1;
        while (j < run.glyphCount && cluster_map[j] == cluster_map[i]) j++;

        float tail = 0.0f;
        for (UINT32 k = i + 1; k < j; k++)
            tail += orig_adv ? orig_adv[k] : 0.0f;

        float width = ci->cols * g->cell_w;
        new_advances[i] = width - tail;
        new_offsets[i]  = DWRITE_GLYPH_OFFSET{ 0.0f, 0.0f };
        for (UINT32 k = i + 1; k < j; k++) {
            new_advances[k] = orig_adv ? orig_adv[k] : 0.0f;
            new_offsets[k]  = orig_off ? orig_off[k] : k_zero_offset;
        }

        if (debug_checks) {
            float sum = new_advances[i];
            for (UINT32 k = i + 1; k < j; k++) sum += new_advances[k];
            if (std::fabs(sum - width) > 0.05f)
                win_log(WIN_LOG_DEBUG,
                        "grid: cluster sum %.3f != cols*cell_w %.3f (cols=%u)",
                        sum, width, ci->cols);
        }
        i = j;
    }

    run.glyphAdvances = new_advances.data();
    run.glyphOffsets  = new_offsets.data();

    /* one DrawGlyphRun per maximal sub-run of equal dim-ness; ink brush
     * follows the sub-run's flag, grid positions stay untouched */
    UINT32 s = 0;
    while (s < run.glyphCount) {
        const BrdGlyphCluster *ci = find_cluster(g, run_text_base + cluster_map[s]);
        bool dim = ci ? ci->dim != 0 : false;

        UINT32 j = s + 1;
        while (j < run.glyphCount) {
            const BrdGlyphCluster *cj = find_cluster(g, run_text_base + cluster_map[j]);
            if ((cj ? cj->dim != 0 : false) != dim) break;
            j++;
        }

        DWRITE_GLYPH_RUN sub = run;
        sub.glyphIndices  = run.glyphIndices + s;
        sub.glyphAdvances = new_advances.data() + s;
        sub.glyphOffsets  = new_offsets.data() + s;
        sub.glyphCount    = j - s;

        float origin_x = snap_to_third(g->origin_x + (ci ? ci->left : 0.0f));
        GridGlyphRenderer::g_target->DrawGlyphRun(
            D2D1::Point2F(origin_x, baseline_y), &sub,
            dim && g->dim_brush ? g->dim_brush : g->brush, mode);
        s = j;
    }
    return S_OK;
}

/* ── public surface ────────────────────────────────────────────────── */

extern "C" {

HRESULT brd_d2d_factory_create(BrdD2DFactory **out)
{
    ID2D1Factory *f = NULL;
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &f);
    *out = f;
    return hr;
}

void brd_d2d_factory_release(BrdD2DFactory *f)
{
    if (f) as_d2d(f)->Release();
}

HRESULT brd_dw_factory_create(BrdDWFactory **out)
{
    return DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                               BRD_IID(IDWriteFactory),
                               reinterpret_cast<IUnknown **>(out));
}

void brd_dw_factory_release(BrdDWFactory *f)
{
    if (f) as_dw(f)->Release();
}

BrdRenderParams *brd_dw_build_render_params(BrdDWFactory *f)
{
    IDWriteRenderingParams *defaults = NULL;
    if (FAILED(as_dw(f)->CreateRenderingParams(&defaults)))
        return NULL;

    FLOAT gamma    = defaults->GetGamma();
    FLOAT contrast = defaults->GetEnhancedContrast();
    FLOAT ct       = defaults->GetClearTypeLevel();
    defaults->Release();

    IDWriteRenderingParams *custom = NULL;
    as_dw(f)->CreateCustomRenderingParams(
        gamma, contrast, ct,
        DWRITE_PIXEL_GEOMETRY_RGB,
        DWRITE_RENDERING_MODE_CLEARTYPE_NATURAL,
        &custom);
    return custom;
}

void brd_dw_render_params_release(BrdRenderParams *rp)
{
    if (rp) as_rp(rp)->Release();
}

HRESULT brd_dw_create_text_format(BrdDWFactory *f, const WCHAR *family,
                                  float size_px, BrdTextFormat **out)
{
    IDWriteTextFormat *fmt = NULL;
    HRESULT hr = as_dw(f)->CreateTextFormat(
        family, NULL,
        DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, size_px, L"", &fmt);
    if (SUCCEEDED(hr)) {
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        fmt->SetIncrementalTabStop(0.0f);
    }
    *out = fmt;
    return hr;
}

void brd_dw_text_format_release(BrdTextFormat *fmt)
{
    if (fmt) as_tf(fmt)->Release();
}

int brd_dw_pick_font_family(BrdDWFactory *f,
                            const WCHAR *const *candidates, UINT32 count)
{
    IDWriteFontCollection *coll = NULL;
    if (FAILED(as_dw(f)->GetSystemFontCollection(&coll, TRUE)) || !coll)
        return -1;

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
    *out_cell_w = 0.0f;
    *out_line_h = 0.0f;
    *out_ascent = 0.0f;

    const WCHAR k_probe[] = L"MMMMMMMMMMMM";
    IDWriteTextLayout *tmp = NULL;
    if (FAILED(as_dw(f)->CreateTextLayout(k_probe, 12, as_tf(fmt),
                                          1000.0f, 100.0f, &tmp)))
        return;
    DWRITE_TEXT_METRICS m = { 0 };
    tmp->GetMetrics(&m);
    tmp->Release();

    float w = m.widthIncludingTrailingWhitespace / 12.0f;
    *out_cell_w = snap_to_third(w);

    const WCHAR k_line[] = L"Mg";
    if (FAILED(as_dw(f)->CreateTextLayout(k_line, 2, as_tf(fmt),
                                          100.0f, 100.0f, &tmp)))
        return;
    DWRITE_TEXT_METRICS lm_metrics = { 0 };
    tmp->GetMetrics(&lm_metrics);
    *out_line_h = lm_metrics.height;

    DWRITE_LINE_METRICS lm = { 0 };
    UINT32 lm_count = 0;
    if (SUCCEEDED(tmp->GetLineMetrics(&lm, 1, &lm_count)) && lm_count >= 1)
        *out_ascent = lm.baseline;
    tmp->Release();

    win_log(WIN_LOG_INFO, "cell: w=%.3f h=%.3f ascent=%.3f",
            *out_cell_w, *out_line_h, *out_ascent);
}

void brd_dw_measure_ascent(BrdDWFactory *f, BrdTextFormat *fmt,
                           float *out_ascent)
{
    *out_ascent = 0.0f;
    const WCHAR k_line[] = L"Mg";
    IDWriteTextLayout *tmp = NULL;
    if (FAILED(as_dw(f)->CreateTextLayout(k_line, 2, as_tf(fmt),
                                          100.0f, 100.0f, &tmp)))
        return;
    DWRITE_LINE_METRICS lm = { 0 };
    UINT32 count = 0;
    if (SUCCEEDED(tmp->GetLineMetrics(&lm, 1, &count)) && count >= 1)
        *out_ascent = lm.baseline;
    tmp->Release();
}

HRESULT brd_dw_create_text_layout(BrdDWFactory *f, const WCHAR *str,
                                  UINT32 len, BrdTextFormat *fmt,
                                  float max_w, float max_h,
                                  BrdTextLayout **out)
{
    IDWriteTextLayout *layout = NULL;
    HRESULT hr = as_dw(f)->CreateTextLayout(str, len, as_tf(fmt),
                                            max_w, max_h, &layout);
    *out = layout;
    return hr;
}

void brd_dw_text_layout_release(BrdTextLayout *layout)
{
    if (layout) as_tl(layout)->Release();
}

UINT32 brd_dw_text_layout_cluster_metrics(BrdTextLayout *layout,
                                          BrdClusterMetrics *out,
                                          UINT32 max)
{
    if (!layout || !out || max == 0) return 0;
    std::vector<DWRITE_CLUSTER_METRICS> cm(max);
    UINT32 actual = 0;
    if (FAILED(as_tl(layout)->GetClusterMetrics(cm.data(), max, &actual)))
        return 0;
    if (actual > max) actual = max;
    for (UINT32 i = 0; i < actual; i++) {
        out[i].length = cm[i].length;
        out[i].width  = cm[i].width;
    }
    return actual;
}

HRESULT brd_d2d_create_hwnd_target(BrdD2DFactory *f, HWND hwnd,
                                   UINT32 w, UINT32 h, BrdRenderParams *rp,
                                   BrdRenderTarget **out)
{
    ID2D1HwndRenderTarget *target = NULL;
    HRESULT hr = as_d2d(f)->CreateHwndRenderTarget(
        D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(),
            96.0f, 96.0f),           /* identity: 1 DIP == 1 px */
        D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(w, h)),
        &target);

    if (SUCCEEDED(hr)) {
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        if (rp) target->SetTextRenderingParams(as_rp(rp));
        *out = target;
    }
    return hr;
}

void brd_d2d_target_resize(BrdRenderTarget *rt, UINT32 w, UINT32 h)
{
    if (rt) as_rt(rt)->Resize(D2D1::SizeU(w, h));
}

void brd_d2d_target_release(BrdRenderTarget *rt)
{
    if (rt) as_rt(rt)->Release();
}

void brd_d2d_target_begin_draw(BrdRenderTarget *rt)
{
    if (rt) as_rt(rt)->BeginDraw();
}

HRESULT brd_d2d_target_end_draw(BrdRenderTarget *rt)
{
    if (!rt) return E_POINTER;
    return as_rt(rt)->EndDraw();
}

void brd_d2d_target_clear(BrdRenderTarget *rt, BrdColor color)
{
    if (!rt) return;
    D2D1_COLOR_F c = as_color(color);
    as_rt(rt)->Clear(&c);
}

HRESULT brd_d2d_target_create_brush(BrdRenderTarget *rt, BrdColor color,
                                    BrdBrush **out)
{
    if (!rt) return E_POINTER;
    ID2D1SolidColorBrush *brush = NULL;
    HRESULT hr = as_rt(rt)->CreateSolidColorBrush(as_color(color), &brush);
    *out = brush;
    return hr;
}

void brd_d2d_brush_release(BrdBrush *brush)
{
    if (brush) as_br(brush)->Release();
}

void brd_d2d_target_fill_rect(BrdRenderTarget *rt, float x, float y,
                              float w, float h, BrdBrush *brush)
{
    if (!rt || w <= 0.0f || h <= 0.0f) return;
    D2D1_RECT_F rect = { x, y, x + w, y + h };
    as_rt(rt)->FillRectangle(&rect, as_br(brush));
}

void brd_dw_draw_grid_text(BrdRenderTarget *rt, BrdTextLayout *layout,
                           float origin_x, float origin_y, BrdBrush *brush,
                           BrdBrush *dim_brush,
                           const BrdGlyphCluster *clusters, UINT32 count,
                           float cell_w)
{
    if (!rt || !layout || !clusters || count == 0) return;
    GridContext ctx;
    ctx.clusters  = clusters;
    ctx.count     = count;
    ctx.origin_x  = origin_x;
    ctx.cell_w    = cell_w;
    ctx.brush     = as_br(brush);
    ctx.dim_brush = as_br(dim_brush);

    GridGlyphRenderer::g_target = as_rt(rt);
    as_tl(layout)->Draw(&ctx, &g_grid_renderer, 0.0f, origin_y);
    GridGlyphRenderer::g_target = NULL;
}

} /* extern "C" */