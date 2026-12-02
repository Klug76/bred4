/* This TU alone compiles against Win10 headers: the print machine needs
 * ID2D1Device/DeviceContext/command lists/print control (D2D 1.1) and
 * WIC. The app keeps its Win7 base everywhere else and reaches these
 * interfaces only through runtime QI / CoCreateInstance, so the Win7
 * path never touches them (see win_d2d_wrap.cpp for the same pattern). */
#ifdef _WIN32_WINNT
#undef _WIN32_WINNT
#endif
#define _WIN32_WINNT 0x0A00
#ifdef NTDDI_VERSION
#undef NTDDI_VERSION
#endif
#define NTDDI_VERSION 0x0A000007   /* NTDDI_WIN10_RS2 */

#include "win_d2d_print.h"
#include "platform/win32/render/win_edit_fonts.h"
#include "platform/win32/win_dll.h"
#include "platform/win32/win_log.h"

#include <d2d1.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wincodec.h>
#include <ole2.h>
/* The DocumentTarget GUID constants have no lib storage (probe A3:
 * CLSID literals instead), so they must DEFINEd into this TU. */
#include <initguid.h>
#include <DocumentTarget.h>
#include <xpsobjectmodel.h>
#include <xpsobjectmodel_1.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <atomic>
#include <mutex>
#include <new>
#include <vector>

/* ── machine ────────────────────────────────────────────────────────── */

struct BrdPrintMachine {
    std::mutex          lock;      /* per-page lock (threading §5.5) */
    ID2D1Factory1      *fac = nullptr;
    ID3D11Device       *d3d = nullptr;
    ID2D1Device        *dev = nullptr;
    BrdDWFactory       *dw = nullptr;
    IWICImagingFactory *wic = nullptr;

    BrdTextFormat      *fmt = nullptr;   /* base font of the pipeline */
    float               cell_w, line_h, ascent;

    /* Job state: begin → add_page× → close/cancel, then re-begin.
     * pkg/job_open sit behind cancel_mutex so Cancel never waits on the
     * page lock held by a blocking Close. */
    std::mutex                  cancel_mutex;
    IPrintDocumentPackageTarget *pkg = nullptr;   /* cancel_mutex  */
    bool                        job_open = false; /* same guard    */
    ID2D1PrintControl           *ctl = nullptr;   /* `lock`        */

    /* Row scratch, reused across the page body. */
    std::vector<uint16_t>       u16;
    std::vector<BrdDisplayCluster> cl;
    std::vector<BrdGlyphCluster>   draw_cl;
    std::vector<BrdPrintSpanStyle> row_spans;
};

BrdPrintMachine *brd_print_machine_create(void)
{
    ID3D11Device *d3d = NULL;
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   NULL, 0, D3D11_SDK_VERSION,
                                   &d3d, NULL, NULL);
    if (FAILED(hr)) {
        win_log(WIN_LOG_INFO,
                "print: hardware d3d11 unavailable hr=0x%08lX, using WARP",
                (unsigned long)hr);
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL,
                               D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               NULL, 0, D3D11_SDK_VERSION,
                               &d3d, NULL, NULL);
    }
    if (FAILED(hr)) {
        win_log(WIN_LOG_INFO, "print: no d3d11 device hr=0x%08lX",
                (unsigned long)hr);
        return NULL;
    }

    ID2D1Factory1 *fac = NULL;
    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                           __uuidof(ID2D1Factory1),
                           reinterpret_cast<void **>(&fac));
    if (FAILED(hr)) {
        d3d->Release();
        return NULL;
    }

    IDXGIDevice *dxgi = NULL;
    hr = d3d->QueryInterface(__uuidof(IDXGIDevice),
                             reinterpret_cast<void **>(&dxgi));
    if (SUCCEEDED(hr)) {
        /* IDXGIDevice stays borrowed for this call */
        ID2D1Device *dev = NULL;
        hr = fac->CreateDevice(dxgi, &dev);
        dxgi->Release();
        if (SUCCEEDED(hr)) {
            BrdDWFactory *dw = NULL;
            IWICImagingFactory *wic = NULL;
            hr = brd_dw_factory_create(&dw);
            if (SUCCEEDED(hr))
                hr = CoCreateInstance(CLSID_WICImagingFactory, NULL,
                                      CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&wic));
            if (SUCCEEDED(hr)) {
                BrdPrintMachine *m = new (std::nothrow) BrdPrintMachine();
                if (m) {
                    m->fac = fac;
                    m->d3d = d3d;
                    m->dev = dev;
                    m->dw  = dw;
                    m->wic = wic;
                    return m;
                }
                hr = E_OUTOFMEMORY;
            }
            if (wic) wic->Release();
            if (dw)  brd_dw_factory_release(dw);
            dev->Release();
        }
    }
    fac->Release();
    d3d->Release();
    return NULL;
}

void brd_print_machine_destroy(BrdPrintMachine *m)
{
    if (!m) return;
    if (m->ctl) m->ctl->Release();
    {
        std::lock_guard<std::mutex> g(m->cancel_mutex);
        m->job_open = false;
        if (m->pkg) {
            m->pkg->Release();
            m->pkg = NULL;
        }
    }
    if (m->fmt) brd_dw_text_format_release(m->fmt);
    if (m->wic) m->wic->Release();
    if (m->dw)  brd_dw_factory_release(m->dw);
    if (m->dev) m->dev->Release();
    if (m->fac) m->fac->Release();
    if (m->d3d) m->d3d->Release();
    delete m;
}

int brd_print_machine_set_font(BrdPrintMachine *m, float font_px,
                               float *out_cell_w, float *out_line_h,
                               float *out_ascent)
{
    if (!m || !out_cell_w || !out_line_h || !out_ascent || font_px <= 0.0f)
        return 0;
    UINT32 n = 0;
    while (k_base_fonts[n]) n++;
    const int pick = brd_dw_pick_font_family(m->dw, k_base_fonts, n);
    const WCHAR *name = pick >= 0 ? k_base_fonts[pick] : k_base_fonts[0];

    std::lock_guard<std::mutex> g(m->lock);
    BrdTextFormat *fmt = NULL;
    if (FAILED(brd_dw_create_text_format(m->dw, name, font_px, &fmt)) || !fmt)
        return 0;
    float cw = 0.0f, lh = 0.0f, asc = 0.0f;
    brd_dw_measure_cell(m->dw, fmt, &cw, &lh, &asc);
    if (cw <= 0.0f || lh <= 0.0f || asc <= 0.0f || asc > lh) {
        brd_dw_text_format_release(fmt);
        return 0;
    }
    if (m->fmt) brd_dw_text_format_release(m->fmt);
    m->fmt = fmt;
    m->cell_w = cw;
    m->line_h = lh;
    m->ascent = asc;
    *out_cell_w = cw;
    *out_line_h = lh;
    *out_ascent = asc;
    return 1;
}

/* ── row build (shared by paint and the test seam) ──────────────────── */

static void apply_span_styles(BrdDisplayCluster *cl, uint32_t n,
                              uint32_t slice_start_byte, int row_line,
                              const BrdPrintSpanStyle *spans,
                              uint32_t span_count,
                              std::vector<BrdPrintSpanStyle> &scratch)
{
    for (uint32_t c = 0; c < n; c++)
        cl[c].style = 0;
    if (!spans || !span_count)
        return;
    /* Spans carry their clone line; a page mixes lines, so the row only
     * sees its own (or unscoped) spans before the binary search below. */
    scratch.clear();
    for (uint32_t s = 0; s < span_count; s++) {
        if (spans[s].line < 0 || spans[s].line == row_line)
            scratch.push_back(spans[s]);
    }
    if (scratch.empty())
        return;
    const BrdPrintSpanStyle *sub = scratch.data();
    const uint32_t sub_count = (uint32_t)scratch.size();
    for (uint32_t s = 0; s < sub_count; s++) {
        const uint32_t span_end = sub[s].byte_off + sub[s].byte_len;
        uint32_t lo = 0, hi = n;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            if (slice_start_byte + cl[mid].byte_off < sub[s].byte_off)
                lo = mid + 1;
            else
                hi = mid;
        }
        for (uint32_t i = lo;
             i < n && slice_start_byte + cl[i].byte_off < span_end; i++)
            cl[i].style = sub[s].style;
    }
}

static uint32_t build_row_slice(BrdPrintLayout *l, const BrdWrapRow *row,
                                const BrdPrintSpanStyle *spans,
                                uint32_t span_count,
                                uint16_t *out16, uint32_t out16_cap,
                                BrdDisplayCluster *out, uint32_t max)
{
    BrdLineBytes lb = brd_print_layout_line_bytes(l, row->line);
    if (!lb.ptr || row->end_byte < row->start_byte || row->end_byte > lb.len)
        return 0;
    const uint32_t off = row->start_byte;
    const uint32_t len = row->end_byte - off;
    const BrdPrintGeom geom = brd_print_layout_geom(l);
    uint32_t n = win_edit_glyphs_build(lb.ptr + off, len, (int)geom.tab_size,
                                       row->start_cell, false,
                                       out16, out16_cap, out, max);
    if (n == 0)
        return 0;
    if (spans && span_count) {
        std::vector<BrdPrintSpanStyle> scratch;
        apply_span_styles(out, n, off, row->line, spans, span_count, scratch);
    }
    return n;
}

uint32_t brd_print_build_row(BrdPrintLayout *l, uint64_t page, uint32_t index,
                             const BrdPrintSpanStyle *spans, uint32_t span_count,
                             uint16_t *out16, uint32_t out16_cap,
                             BrdDisplayCluster *out, uint32_t max)
{
    if (!l) return 0;
    BrdWrapRow row;
    if (!brd_print_row_at(l, page, index, &row)) return 0;
    return build_row_slice(l, &row, spans, span_count,
                           out16, out16_cap, out, max);
}

/* The deriv all_simple rule (brd_grid.c push_entry), mirrored onto
 * display clusters: kind NORMAL, one cell, first codepoint < 0x1100. */
static bool row_all_simple(BrdPrintMachine *m, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        const BrdDisplayCluster *c = &m->cl[i];
        if (c->kind != BRD_CLUSTER_NORMAL || c->cells != 1
            || c->comp_count != 0 || m->u16[c->u16_off] >= 0x1100)
            return false;
    }
    return true;
}

/* Draw clusters carry row-relative left positions: a wrapped row starts
 * at line cell `base_cell` (screen renderer: the same "window-relative"
 * rule), so the glyphs land at origin_x again instead of their absolute
 * line cells. */
static bool build_draw_clusters(BrdPrintMachine *m, uint32_t n,
                                uint32_t base_cell)
{
    m->draw_cl.resize(n);
    for (uint32_t k = 0; k < n; k++) {
        const BrdDisplayCluster *c = &m->cl[k];
        m->draw_cl[k].text_pos   = c->u16_off;
        m->draw_cl[k].left       = (float)(c->first_cell - base_cell)
                                   * m->cell_w;
        m->draw_cl[k].cols       = (UINT16)c->cells;
        m->draw_cl[k].dim        = c->dim != 0;
        m->draw_cl[k].style      = c->style;
        m->draw_cl[k].color      = 0;
        m->draw_cl[k].comp_cells = c->comp_count ? c->comp_cells : NULL;
        m->draw_cl[k].comp_u16   = c->comp_count ? c->comp_u16 : NULL;
        m->draw_cl[k].comp_count = c->comp_count;
    }
    return true;
}

static HRESULT draw_body_row(BrdPrintMachine *m, BrdRenderTarget *rt,
                             const BrdPrintPage *p, uint32_t index,
                             uint32_t base_cell, uint32_t n, BrdBrush *ink,
                             BrdBrush *dim, BrdBrush *const *syn,
                             int syn_count)
{
    if (!build_draw_clusters(m, n, base_cell))
        return E_OUTOFMEMORY;
    const float top = p->img_t + (float)index * m->line_h;
    const uint32_t u16_len = m->cl[n - 1].u16_off + m->cl[n - 1].u16_len;
    BrdTextLayout *lay = NULL;
    HRESULT hr = brd_dw_create_text_layout(
        m->dw, (const WCHAR *)m->u16.data(), u16_len, m->fmt,
        p->img_r - p->img_l + m->cell_w, m->line_h, &lay);
    if (FAILED(hr) || !lay)
        return FAILED(hr) ? hr : E_FAIL;
    const bool simple = row_all_simple(m, n);
    brd_dw_draw_grid_text(rt, lay, p->img_l, top + m->ascent,
                          ink, dim, syn, syn_count,
                          m->draw_cl.data(), n, m->cell_w, simple,
                          top, m->line_h);
    brd_dw_text_layout_release(lay);
    return S_OK;
}

static void draw_footer(BrdPrintMachine *m, BrdRenderTarget *rt,
                        const BrdPrintPage *p, uint64_t page, uint64_t total,
                        BrdBrush *foot)
{
    wchar_t num[40];
    const int nw = swprintf(num, 40, L"%llu / %llu",
                            (unsigned long long)page,
                            (unsigned long long)total);
    if (nw <= 0)
        return;
    const uint32_t n = (uint32_t)nw;
    m->draw_cl.resize(n);
    for (uint32_t k = 0; k < n; k++) {
        m->draw_cl[k].text_pos   = k;
        m->draw_cl[k].left       = (float)k * m->cell_w;
        m->draw_cl[k].cols       = 1;
        m->draw_cl[k].dim        = 0;
        m->draw_cl[k].style      = 0;
        m->draw_cl[k].color      = 0;
        m->draw_cl[k].comp_cells = NULL;
        m->draw_cl[k].comp_u16   = NULL;
        m->draw_cl[k].comp_count = 0;
    }
    BrdTextLayout *lay = NULL;
    if (FAILED(brd_dw_create_text_layout(m->dw, num, n, m->fmt,
                                         p->page_w, m->line_h, &lay)) || !lay)
        return;
    /* the band is the last line_h + 8 DIP of the imageable rect; the
     * text sits 8 DIP above img_b */
    brd_dw_draw_grid_text(rt, lay,
                          p->img_r - (float)n * m->cell_w,
                          p->img_b - m->line_h + m->ascent,
                          foot, NULL, NULL, 0,
                          m->draw_cl.data(), n, m->cell_w, true,
                          p->img_b - m->line_h - 8.0f, m->line_h + 8.0f);
    brd_dw_text_layout_release(lay);
}

/* ── paint page ─────────────────────────────────────────────────────── */

namespace {

struct PageBrushes {
    BrdBrush *white = NULL, *ink = NULL, *dim = NULL, *foot = NULL;
    std::vector<BrdBrush *> syn;

    ~PageBrushes()
    {
        if (white) brd_d2d_brush_release(white);
        if (ink)   brd_d2d_brush_release(ink);
        if (dim)   brd_d2d_brush_release(dim);
        if (foot)  brd_d2d_brush_release(foot);
        for (BrdBrush *b : syn)
            if (b) brd_d2d_brush_release(b);
    }
};

} /* namespace */

HRESULT brd_print_machine_paint_page(BrdPrintMachine *m, BrdPrintLayout *l,
                                     uint64_t page, const BrdPrintPage *p,
                                     BrdDCmdList **out_page)
{
    if (out_page) *out_page = NULL;
    if (!m || !l || !p || !out_page) return E_POINTER;
    if (page == 0 || page > brd_print_page_count(l)) return E_INVALIDARG;
    if (!m->fmt) return E_UNEXPECTED;

    BrdRenderTarget *rt = NULL;
    try {
        std::lock_guard<std::mutex> g(m->lock);

        HRESULT hr = brd_d2d_cmdlist_target_create(m->dev, &rt);
        if (FAILED(hr))
            return hr;

        PageBrushes br;
        const BrdColor white_c = { 1.0f, 1.0f, 1.0f, 1.0f };
        do {
            hr = brd_d2d_target_create_brush(rt, white_c, &br.white);
            if (FAILED(hr)) break;
            hr = brd_d2d_target_create_brush(rt, p->colors.ink, &br.ink);
            if (FAILED(hr)) break;
            hr = brd_d2d_target_create_brush(rt, p->colors.dim, &br.dim);
            if (FAILED(hr)) break;
            hr = brd_d2d_target_create_brush(rt, p->colors.footer, &br.foot);
            if (FAILED(hr)) break;
            if (!p->style.monochrome && p->colors.syntax
                && p->colors.syntax_count > 0) {
                br.syn.assign((size_t)p->colors.syntax_count, NULL);
                for (int i = 0; i < p->colors.syntax_count; i++) {
                    hr = brd_d2d_target_create_brush(rt, p->colors.syntax[i],
                                                     &br.syn[i]);
                    if (FAILED(hr)) break;
                }
                if (FAILED(hr)) break;
            }
        } while (0);
        if (FAILED(hr)) {
            brd_d2d_target_release(rt);
            return hr;
        }
        BrdBrush *const *syn_arg = br.syn.empty() ? NULL : br.syn.data();
        const int syn_count = (int)br.syn.size();

        brd_d2d_target_begin_draw(rt);
        brd_d2d_target_fill_rect(rt, 0.0f, 0.0f, p->page_w, p->page_h,
                                 br.white);
        const BrdPrintGeom geom = brd_print_layout_geom(l);
        for (uint32_t index = 0; ; index++) {
            BrdWrapRow row;
            if (!brd_print_row_at(l, page, index, &row))
                break;   /* strict bounds: rpp and the ceil remainder  */

            BrdLineBytes lb = brd_print_layout_line_bytes(l, row.line);
            const uint32_t slice_len =
                (row.end_byte < row.start_byte || lb.ptr == NULL
                 || row.end_byte > lb.len)
                    ? 0 : row.end_byte - row.start_byte;
            if (!slice_len)
                continue;   /* an empty line paints nothing            */

            m->u16.assign((size_t)slice_len + 16u, 0);
            m->cl.assign((size_t)slice_len, BrdDisplayCluster());
            uint32_t n = win_edit_glyphs_build(
                lb.ptr + row.start_byte, slice_len, (int)geom.tab_size,
                row.start_cell, false,
                m->u16.data(), (uint32_t)m->u16.size(),
                m->cl.data(), (uint32_t)m->cl.size());
            if (n == 0) {
                win_log(WIN_LOG_ERROR,
                        "print: row build failed page %llu row %u",
                        (unsigned long long)page, index);
                continue;
            }
            if (p->spans && p->span_count)
                apply_span_styles(m->cl.data(), n, row.start_byte,
                                  (int)row.line, p->spans, p->span_count,
                                  m->row_spans);
            hr = draw_body_row(m, rt, p, index, row.start_cell, n,
                               br.ink, br.dim, syn_arg, syn_count);
            if (FAILED(hr)) {
                brd_d2d_target_release(rt);
                return hr;
            }
        }
        if (p->style.page_numbers)
            draw_footer(m, rt, p, page, brd_print_page_count(l), br.foot);

        hr = brd_d2d_target_end_draw(rt);
        if (FAILED(hr)) {
            win_log(WIN_LOG_ERROR, "print: page %llu end_draw hr=0x%08lX",
                    (unsigned long long)page, (unsigned long)hr);
            brd_d2d_target_release(rt);
            return hr;
        }
        hr = brd_d2d_cmdlist_target_close(rt, out_page);
        rt = NULL;   /* close released the target, success or not */
        if (FAILED(hr)) {
            win_log(WIN_LOG_ERROR, "print: page %llu close hr=0x%08lX",
                    (unsigned long long)page, (unsigned long)hr);
            return hr;
        }
        return S_OK;
    } catch (const std::bad_alloc &) {
        if (rt) brd_d2d_target_release(rt);
        return E_OUTOFMEMORY;
    } catch (...) {
        if (rt) brd_d2d_target_release(rt);
        return E_FAIL;
    }
}

void brd_print_page_release(BrdDCmdList *page)
{
    if (page)
        ((ID2D1CommandList *)page)->Release();
}

/* ── job ────────────────────────────────────────────────────────────── */

static HRESULT job_begin_pkg(BrdPrintMachine *m,
                             IPrintDocumentPackageTarget *pkg, float dpi)
{
    const D2D1_PRINT_CONTROL_PROPERTIES props = {
        D2D1_PRINT_FONT_SUBSET_MODE_DEFAULT,
        dpi > 0.0f ? dpi : 300.0f,
        D2D1_COLOR_SPACE_SRGB };
    ID2D1PrintControl *ctl = NULL;
    HRESULT hr = m->dev->CreatePrintControl(m->wic, pkg, &props, &ctl);
    win_log(WIN_LOG_DEBUG, "print: CreatePrintControl hr=0x%08lX",
            (unsigned long)hr);
    if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR, "print: CreatePrintControl hr=0x%08lX",
                (unsigned long)hr);
        return hr;
    }
    m->ctl = ctl;
    return S_OK;
}

HRESULT brd_print_job_begin(BrdPrintMachine *m, IUnknown *package_target,
                            float raster_dpi)
{
    if (!m || !package_target) return E_POINTER;
    std::lock_guard<std::mutex> g(m->lock);
    if (m->ctl) {
        m->ctl->Release();
        m->ctl = NULL;
    }
    {
        std::lock_guard<std::mutex> g2(m->cancel_mutex);
        m->job_open = false;
        if (m->pkg) {
            m->pkg->Release();
            m->pkg = NULL;
        }
    }
    IPrintDocumentPackageTarget *pkg = NULL;
    HRESULT hr = package_target->QueryInterface(
        __uuidof(IPrintDocumentPackageTarget),
        reinterpret_cast<void **>(&pkg));
    if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR, "print: package target QI hr=0x%08lX",
                (unsigned long)hr);
        return hr;
    }
    hr = job_begin_pkg(m, pkg, raster_dpi);
    if (FAILED(hr)) {
        pkg->Release();
        return hr;
    }
    {
        std::lock_guard<std::mutex> g2(m->cancel_mutex);
        m->pkg = pkg;
        m->job_open = true;
    }
    
    return S_OK;
}

/* The factory coclass CLSID has no lib storage (probe A3) — literal
 * from DocumentTarget.idl; registered in-proc (XpsDocumentTargetPrint). */
static const CLSID kPrintDocumentPackageTargetFactory =
    { 0x348ef17d, 0x6c81, 0x4982,
      { 0x92, 0xb4, 0xee, 0x18, 0x8a, 0x43, 0x86, 0x7a } };

HRESULT brd_print_job_begin_named(BrdPrintMachine *m, const WCHAR *printer,
                                  const WCHAR *job_name, IStream *output,
                                  IStream *ticket, float raster_dpi)
{
    if (!m || !printer || !printer[0] || !job_name || !ticket)
        return E_POINTER;
    std::lock_guard<std::mutex> g(m->lock);
    if (m->ctl) {
        m->ctl->Release();
        m->ctl = NULL;
    }
    {
        std::lock_guard<std::mutex> g2(m->cancel_mutex);
        m->job_open = false;
        if (m->pkg) {
            m->pkg->Release();
            m->pkg = NULL;
        }
    }
    IPrintDocumentPackageTargetFactory *fac = NULL;
    HRESULT hr = CoCreateInstance(kPrintDocumentPackageTargetFactory, NULL,
                                  CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&fac));
    if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR,
                "print: package target factory hr=0x%08lX",
                (unsigned long)hr);
        return hr;
    }
    win_log(WIN_LOG_DEBUG, "print: job target %ls out=%d ticket=%d",
            printer, output != NULL, ticket != NULL);
    IPrintDocumentPackageTarget *pkg = NULL;
    hr = fac->CreateDocumentPackageTargetForPrintJob(
        printer, job_name, output, ticket, &pkg);
    win_log(WIN_LOG_DEBUG, "print: job target created hr=0x%08lX",
            (unsigned long)hr);
    fac->Release();
    if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR, "print: job target (%ls) hr=0x%08lX",
                printer, (unsigned long)hr);
        return hr;
    }
    hr = job_begin_pkg(m, pkg, raster_dpi);
    if (FAILED(hr)) {
        pkg->Release();
        return hr;
    }
    {
        std::lock_guard<std::mutex> g2(m->cancel_mutex);
        m->pkg = pkg;
        m->job_open = true;
    }
    return S_OK;
}

/* ── default print ticket (winspool DEVMODE + prntvpt) ─────────────── */

/* CreateDocumentPackageTargetForPrintJob crashes with a NULL ticket
 * (observed on MS Print to PDF), so the direct path builds the
 * printer's default ticket: winspool gives the default DEVMODE and
 * prntvpt converts it (probe A did the same from the dialog DEVMODE).
 * prntvpt is resolved at runtime to keep the import table unchanged
 * (Vista+ in-box either way). NOTE: PTConvertDevModeToPrintTicket takes
 * FIVE arguments (cbDevmode sits between the provider and the
 * DEVMODE) — a 4-argument call corrupts the DEVMODE pointer and
 * crashes winspool inside IsValidDevmodeW. */

HRESULT brd_print_default_ticket(const WCHAR *printer, IStream **out)
{
    if (!printer || !printer[0] || !out) return E_POINTER;
    *out = NULL;

    /* the printer's default DEVMODEW */
    HANDLE hprinter = NULL;
    if (!OpenPrinterW(const_cast<LPWSTR>(printer), &hprinter, NULL))
        return HRESULT_FROM_WIN32(GetLastError());
    LONG size = DocumentPropertiesW(NULL, hprinter,
                                    const_cast<LPWSTR>(printer), NULL,
                                    NULL, 0);
    DEVMODEW *dm = size > 0 ? (DEVMODEW *)malloc((size_t)size) : NULL;
    HRESULT hr = dm ? S_OK : E_OUTOFMEMORY;
    if (SUCCEEDED(hr)
        && DocumentPropertiesW(NULL, hprinter, const_cast<LPWSTR>(printer),
                               dm, NULL, DM_OUT_BUFFER) < 0)
        hr = E_FAIL;
    ClosePrinter(hprinter);
    if (FAILED(hr)) {
        free(dm);
        return hr;
    }

    /* PTOpenProviderEx(name, maxVersion, preferredVersion, provider*,
     * usedVersion*); PTConvertDevModeToPrintTicket(provider, cbDevmode,
     * devmode, scope, ticketStream); kPTJobScope = 2. */
    static HRESULT (WINAPI *open_provider_ex)(PCWSTR, DWORD, DWORD,
                                              HANDLE *, DWORD *) = NULL;
    static HRESULT (WINAPI *close_provider)(HANDLE) = NULL;
    static HRESULT (WINAPI *convert_dev_mode)(HANDLE, ULONG,
                                              const DEVMODEW *, DWORD,
                                              IStream *) = NULL;
    static bool tried = false;
    if (!tried) {
        tried = true;
        HMODULE lib = win_load_system_dll(L"prntvpt.dll");
        if (lib) {
            open_provider_ex =
                (HRESULT (WINAPI *)(PCWSTR, DWORD, DWORD, HANDLE *,
                                    DWORD *))
                (void *)GetProcAddress(lib, "PTOpenProviderEx");
            close_provider = (HRESULT (WINAPI *)(HANDLE))
                (void *)GetProcAddress(lib, "PTCloseProvider");
            convert_dev_mode =
                (HRESULT (WINAPI *)(HANDLE, ULONG, const DEVMODEW *,
                                    DWORD, IStream *))
                (void *)GetProcAddress(lib,
                                       "PTConvertDevModeToPrintTicket");
        }
    }
    hr = open_provider_ex && close_provider && convert_dev_mode
        ? S_OK : E_NOTIMPL;
    HANDLE provider = NULL;
    DWORD used = 0;
    if (SUCCEEDED(hr))
        hr = open_provider_ex(printer, 1, 1, &provider, &used);
    if (SUCCEEDED(hr)) {
        hr = CreateStreamOnHGlobal(NULL, TRUE, out);
        if (SUCCEEDED(hr)) {
            hr = convert_dev_mode(provider, (ULONG)size, dm,
                                  2 /* kPTJobScope */, *out);
            if (SUCCEEDED(hr)) {
                LARGE_INTEGER zero = {};
                (*out)->Seek(zero, STREAM_SEEK_SET, NULL);
            }
        }
        close_provider(provider);
    }
    free(dm);
    if (FAILED(hr) && *out) {
        (*out)->Release();
        *out = NULL;
    }
    return hr;
}

HRESULT brd_print_job_add_page(BrdPrintMachine *m, BrdDCmdList *page,
                               float page_w, float page_h)
{
    if (!m || !page) return E_POINTER;
    std::lock_guard<std::mutex> g(m->lock);
    if (!m->ctl) return E_FAIL;    /* begin first */
    return m->ctl->AddPage((ID2D1CommandList *)page, D2D1::SizeF(page_w, page_h),
                           NULL);
}

HRESULT brd_print_job_close(BrdPrintMachine *m)
{
    if (!m) return E_POINTER;
    std::lock_guard<std::mutex> g(m->lock);
    if (!m->ctl) return E_FAIL;
    HRESULT hr = m->ctl->Close();
    m->ctl->Release();
    m->ctl = NULL;
    {
        std::lock_guard<std::mutex> g2(m->cancel_mutex);
        m->job_open = false;
        if (m->pkg) {
            m->pkg->Release();
            m->pkg = NULL;
        }
    }
    if (FAILED(hr))
        win_log(WIN_LOG_INFO, "print: job close hr=0x%08lX (cancel: %s)",
                (unsigned long)hr,
                hr == HRESULT_FROM_WIN32(ERROR_PRINT_CANCELLED) ? "yes"
                                                                 : "no");
    return hr;
}

void brd_print_job_cancel(BrdPrintMachine *m)
{
    if (!m) return;
    std::lock_guard<std::mutex> g(m->cancel_mutex);
    /* Cancel goes through the package target: ID2D1PrintControl has no
     * cancel (probe A2 called target->Cancel), the next Close then fails
     * with the cancel code. Deliberately not the page lock: Close may
     * hold it for seconds. */
    if (m->job_open && m->pkg)
        m->pkg->Cancel();
}

/* ── replay (smoke) ─────────────────────────────────────────────────── */

/* TARGET|CANNOT_DRAW and CPU_READ are mutually exclusive bitmap options
 * (probe A0): render into a plain target bitmap, then copy and map. The
 * map pitch is the device's own; copy row by row into w*4 stride. */
static HRESULT replay_read_bitmap(ID2D1DeviceContext *dc,
                                  ID2D1Bitmap1 *render,
                                  UINT32 w, UINT32 h, BrdPrintBitmap *out)
{
    const D2D1_BITMAP_PROPERTIES1 read_props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED));
    ID2D1Bitmap1 *readable = NULL;
    HRESULT hr = dc->CreateBitmap(D2D1::SizeU(w, h), NULL, 0, &read_props,
                                  &readable);
    if (SUCCEEDED(hr))
        hr = readable->CopyFromBitmap(NULL, render, NULL);
    D2D1_MAPPED_RECT map = { 0, NULL };
    if (SUCCEEDED(hr))
        hr = readable->Map(D2D1_MAP_OPTIONS_READ, &map);
    if (SUCCEEDED(hr)) {
        uint8_t *data = (uint8_t *)malloc((size_t)w * h * 4u);
        if (data) {
            for (UINT32 y = 0; y < h; y++)
                memcpy(data + (size_t)y * w * 4u,
                       map.bits + (size_t)y * map.pitch,
                       (size_t)w * 4u);
            out->data = data;
            out->w = w;
            out->h = h;
            out->stride = w * 4u;
        } else {
            hr = E_OUTOFMEMORY;
        }
        readable->Unmap();
    }
    if (readable)
        readable->Release();
    return hr;
}

HRESULT brd_print_machine_replay_page(BrdPrintMachine *m, BrdDCmdList *page,
                                      float page_w, float page_h,
                                      UINT32 scale, BrdPrintBitmap *out)
{
    if (!m || !page || !out || !scale) return E_POINTER;
    out->data = NULL;
    out->w = out->h = out->stride = 0;
    const UINT32 w = (UINT32)ceilf(page_w * (float)scale);
    const UINT32 h = (UINT32)ceilf(page_h * (float)scale);
    if (!w || !h) return E_INVALIDARG;

    ID2D1DeviceContext *dc = NULL;
    ID2D1Bitmap1 *render = NULL;
    try {
        std::lock_guard<std::mutex> g(m->lock);
        HRESULT hr = m->dev->CreateDeviceContext(
            D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc);
        if (FAILED(hr))
            return hr;
        /* rasterization of the recorded text happens here, not at
         * record time: the replay context needs the same AA neutrality
         * as the recording one to be deterministic */
        dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        dc->SetTextRenderingParams(NULL);

        const D2D1_BITMAP_PROPERTIES1 target_props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                              D2D1_ALPHA_MODE_PREMULTIPLIED));
        hr = dc->CreateBitmap(D2D1::SizeU(w, h), NULL, 0, &target_props,
                              &render);
        if (SUCCEEDED(hr)) {
            dc->SetTarget(render);
            dc->BeginDraw();
            dc->SetTransform(D2D1::Matrix3x2F::Scale((float)scale,
                                                     (float)scale));
            dc->DrawImage((ID2D1CommandList *)page);
            hr = dc->EndDraw();
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
            if (SUCCEEDED(hr)) {
                hr = replay_read_bitmap(dc, render, w, h, out);
            }
            dc->SetTarget(NULL);
            render->Release();
            render = NULL;
        }
        dc->Release();
        dc = NULL;
        return hr;
    } catch (const std::bad_alloc &) {
        if (render) render->Release();
        if (dc) dc->Release();
        return E_OUTOFMEMORY;
    } catch (...) {
        if (render) render->Release();
        if (dc) dc->Release();
        return E_FAIL;
    }
}

void brd_print_bitmap_free(BrdPrintBitmap *b)
{
    if (b) {
        free(b->data);
        b->data = NULL;
    }
}

/* ── preview (print frontend) ───────────────────────────────────────── */

HRESULT brd_print_machine_preview_texture(BrdPrintMachine *m, UINT32 w,
                                          UINT32 h, IUnknown **out_surface)
{
    if (!m || !out_surface || !w || !h) return E_POINTER;
    *out_surface = NULL;
    std::lock_guard<std::mutex> g(m->lock);
    D3D11_TEXTURE2D_DESC td;
    memset(&td, 0, sizeof td);
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D *tex = NULL;
    HRESULT hr = m->d3d->CreateTexture2D(&td, NULL, &tex);
    if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR, "print: preview texture hr=0x%08lX",
                (unsigned long)hr);
        return hr;
    }
    IDXGISurface *surf = NULL;
    hr = tex->QueryInterface(__uuidof(IDXGISurface),
                             reinterpret_cast<void **>(&surf));
    tex->Release();
    if (SUCCEEDED(hr))
        *out_surface = static_cast<IUnknown *>(surf);
    return hr;
}

HRESULT brd_print_machine_draw_preview(BrdPrintMachine *m, BrdDCmdList *page,
                                       IUnknown *surface, float page_w,
                                       float page_h)
{
    if (!m || !page || !surface) return E_POINTER;
    if (page_w <= 0.0f || page_h <= 0.0f) return E_INVALIDARG;
    std::lock_guard<std::mutex> g(m->lock);
    ID2D1DeviceContext *dc = NULL;
    HRESULT hr = m->dev->CreateDeviceContext(
        D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc);
    if (FAILED(hr))
        return hr;
    /* Rasterization happens in the drawing context, not at record time:
     * the preview context carries the same AA neutrality as the
     * recording one. */
    dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    dc->SetTextRenderingParams(NULL);
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED));
    bp.dpiX = 96.0f;
    bp.dpiY = 96.0f;
    ID2D1Bitmap1 *bmp = NULL;
    hr = dc->CreateBitmapFromDxgiSurface(static_cast<IDXGISurface *>(surface),
                                         &bp, &bmp);
    if (SUCCEEDED(hr)) {
        dc->SetTarget(bmp);
        dc->BeginDraw();
        dc->Clear(D2D1::ColorF(D2D1::ColorF::White));
        const D2D1_SIZE_F size = bmp->GetSize();
        const float scale = size.width > 0.0f && page_w > 0.0f
                                ? size.width / page_w
                                : 1.0f;
        dc->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale));
        dc->DrawImage(static_cast<ID2D1CommandList *>(page));
        hr = dc->EndDraw();
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        dc->SetTarget(NULL);
        bmp->Release();
        if (FAILED(hr))
            win_log(WIN_LOG_ERROR, "print: preview draw hr=0x%08lX",
                    (unsigned long)hr);
    }
    dc->Release();
    return hr;
}

/* ── memory package target (headless jobs / tests) ──────────────────── */

/* The D2D print engine asks the package target for IXpsDocumentPackage-
 * Target (XPS OM, riid seen in the trace: 3b0b6d38-…), not for a raw
 * IStream. The fake answers with a real in-box XpsOM object factory and
 * wires a real package writer to the fake's memory stream, so Close
 * produces genuine XPS package bytes headlessly. */

/* Delegating IStream: after job Cancel every Write fails — the real
 * target fails the queued job the same way (probe A2: Close → cancel
 * code), the print control then reports it out of Close. */
namespace {

class CancelStream : public IStream
{
public:
    CancelStream(IStream *base, std::atomic<bool> *cancel)
        : refs_(1), base_(base), cancel_(cancel)
    {
        if (base_) base_->AddRef();
    }
    ~CancelStream()
    {
        if (base_) base_->Release();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override
    {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(ISequentialStream)
            || riid == __uuidof(IStream)) {
            *out = static_cast<IStream *>(this);
            AddRef();
            return S_OK;
        }
        *out = NULL;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG r = InterlockedDecrement(&refs_);
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE Read(void *pv, ULONG cb, ULONG *got) override
    { return base_ ? base_->Read(pv, cb, got) : E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE
    Write(const void *pv, ULONG cb, ULONG *written) override
    {
        if (!base_) return E_NOTIMPL;
        if (cancel_ && cancel_->load(std::memory_order_relaxed)) {
            if (written) *written = 0;
            return E_ABORT;
        }
        return base_->Write(pv, cb, written);
    }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER d, DWORD origin,
                                   ULARGE_INTEGER *pos) override
    { return base_ ? base_->Seek(d, origin, pos) : E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER size) override
    { return base_ ? base_->SetSize(size) : E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE
    CopyTo(IStream *dst, ULARGE_INTEGER cb, ULARGE_INTEGER *read,
           ULARGE_INTEGER *written) override
    { return base_ ? base_->CopyTo(dst, cb, read, written) : E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Commit(DWORD flags) override
    { return base_ ? base_->Commit(flags) : E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Revert(void) override
    { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER,
                                         DWORD) override
    { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER,
                                           DWORD) override
    { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG *stg, DWORD flag) override
    { return base_ ? base_->Stat(stg, flag) : E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Clone(IStream **out) override
    { return base_ ? base_->Clone(out) : E_NOTIMPL; }

private:
    LONG refs_;
    IStream *base_;
    std::atomic<bool> *cancel_;
};

class FakeXpsTarget : public IXpsDocumentPackageTarget
{
public:
    FakeXpsTarget(IStream *stream, std::atomic<bool> *cancel)
        : refs_(1), stream_(stream), cancel_(cancel), factory_(nullptr)
    {
        if (stream_) stream_->AddRef();
        if (SUCCEEDED(CoCreateInstance(CLSID_XpsOMObjectFactory, NULL,
                                       CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&factory_)))) {
            /* factory ready */
        }
    }
    ~FakeXpsTarget()
    {
        if (factory_) factory_->Release();
        if (stream_) stream_->Release();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override
    {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown)
            || riid == __uuidof(IXpsDocumentPackageTarget)) {
            *out = static_cast<IXpsDocumentPackageTarget *>(this);
            AddRef();
            return S_OK;
        }
        *out = NULL;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG r = InterlockedDecrement(&refs_);
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE GetXpsOMPackageWriter(
        IOpcPartUri *documentSequencePartName,
        IOpcPartUri *discardControlPartName,
        IXpsOMPackageWriter **packageWriter) override
    {
        if (!packageWriter) return E_POINTER;
        *packageWriter = NULL;
        if (!factory_ || !stream_) return E_NOINTERFACE;
        if (cancel_ && cancel_->load(std::memory_order_relaxed))
            return E_ABORT;
        CancelStream *stream = new (std::nothrow)
            CancelStream(stream_, cancel_);
        if (!stream)
            return E_OUTOFMEMORY;
        const HRESULT hr = factory_->CreatePackageWriterOnStream(
            stream, FALSE, XPS_INTERLEAVING_OFF, documentSequencePartName,
            NULL, NULL, NULL, discardControlPartName, packageWriter);
        stream->Release();
        return hr;
    }

    HRESULT STDMETHODCALLTYPE GetXpsOMFactory(
        IXpsOMObjectFactory **xpsFactory) override
    {
        if (!xpsFactory) return E_POINTER;
        *xpsFactory = factory_;
        if (factory_) factory_->AddRef();
        return factory_ ? S_OK : E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE GetXpsType(XPS_DOCUMENT_TYPE *documentType) override
    {
        if (!documentType) return E_POINTER;
        *documentType = XPS_DOCUMENT_TYPE_XPS;
        return S_OK;
    }

private:
    LONG refs_;
    IStream *stream_;
    std::atomic<bool> *cancel_;
    IXpsOMObjectFactory *factory_;
};

} /* namespace */

namespace {

class MemPrintTarget : public IPrintDocumentPackageTarget
{
public:
    MemPrintTarget() : refs_(1)
    {
        stream_ = NULL;
        CreateStreamOnHGlobal(NULL, TRUE, &stream_);
    }
    ~MemPrintTarget()
    {
        if (xps_target_) xps_target_->Release();
        if (stream_) stream_->Release();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override
    {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown)
            || riid == __uuidof(IPrintDocumentPackageTarget)) {
            *out = static_cast<IPrintDocumentPackageTarget *>(this);
            AddRef();
            return S_OK;
        }
        *out = NULL;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG r = InterlockedDecrement(&refs_);
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE
    GetPackageTargetTypes(UINT32 *count, GUID **types) override
    {
        if (!count || !types) return E_POINTER;
        *types = NULL;
        GUID *arr = (GUID *)CoTaskMemAlloc(sizeof(GUID) * 2);
        if (!arr) return E_OUTOFMEMORY;
        arr[0] = ID_DOCUMENTPACKAGETARGET_MSXPS;
        arr[1] = ID_DOCUMENTPACKAGETARGET_OPENXPS;
        *count = 2;
        *types = arr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE
    GetPackageTarget(REFGUID guid, REFIID riid, void **ppv) override
    {
        if (!ppv) return E_POINTER;
        *ppv = NULL;
        WCHAR gs[64], rs[64];
        StringFromGUID2(guid, gs, 64);
        StringFromGUID2(riid, rs, 64);
        win_log(WIN_LOG_TRACE, "print mem target: %ls riid %ls", gs, rs);
        if (riid == __uuidof(IXpsDocumentPackageTarget)) {
            if (!xps_target_) {
                if (!stream_) return E_OUTOFMEMORY;
                xps_target_ = new (std::nothrow)
                    FakeXpsTarget(stream_, &cancelled_);
                if (!xps_target_) return E_OUTOFMEMORY;
            }
            return xps_target_->QueryInterface(riid, ppv);
        }
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE Cancel(void) override
    {
        cancelled_ = true;
        return S_OK;
    }

    void reset() { captured_.clear(); cancelled_ = false; }

    HRESULT capture()
    {
        if (!stream_) return E_FAIL;
        LARGE_INTEGER zero = { 0 };
        HRESULT hr = stream_->Seek(zero, STREAM_SEEK_SET, NULL);
        captured_.clear();
        uint8_t chunk[65536];
        for (;;) {
            ULONG got = 0;
            hr = stream_->Read(chunk, sizeof chunk, &got);
            if (got > 0)
                captured_.insert(captured_.end(), chunk, chunk + got);
            if (hr != S_OK || got == 0)
                break;
        }
        return S_OK;
    }
    const uint8_t *data(size_t *len) const
    {
        *len = captured_.size();
        return captured_.empty() ? NULL : captured_.data();
    }
    bool cancelled() const { return cancelled_; }

private:
    LONG refs_;
    IStream *stream_;
    std::atomic<bool> cancelled_ = false;
    IXpsDocumentPackageTarget *xps_target_ = nullptr;   /* lazy fake */
    std::vector<uint8_t> captured_;
};

} /* namespace */

HRESULT brd_print_mem_target_create(IUnknown **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    MemPrintTarget *t = new (std::nothrow) MemPrintTarget();
    if (!t) return E_OUTOFMEMORY;
    *out = static_cast<IUnknown *>(t);
    return S_OK;
}

HRESULT brd_print_mem_target_data(IUnknown *target,
                                  const uint8_t **out_bytes, size_t *out_len)
{
    if (!target || !out_bytes || !out_len) return E_POINTER;
    *out_bytes = NULL;
    *out_len = 0;
    /* contract: the pointer create returned */
    MemPrintTarget *mem = static_cast<MemPrintTarget *>(target);
    HRESULT hr = mem->capture();
    if (FAILED(hr))
        return hr;
    const uint8_t *bytes = mem->data(out_len);
    *out_bytes = bytes;
    return bytes ? S_OK : S_FALSE;   /* S_FALSE: closed after cancel */
}

bool brd_print_mem_target_cancelled(IUnknown *target)
{
    if (!target)
        return false;
    return static_cast<MemPrintTarget *>(target)->cancelled();
}
