#ifndef WIN_D2D_WRAP_H
#define WIN_D2D_WRAP_H

#include <windows.h>
#include <stdbool.h>

/*
 * win_d2d_wrap.h — pure-C bridge to Direct2D + DirectWrite.
 *
 * The single C++ TU (win_d2d_wrap.cpp) is the only file that includes
 * d2d1.h / dwrite.h. Base level is D2D 1.0 / DWrite 1.0 (the Win7 target
 * stays intact); the optional D3D11 target uses DeviceContext4/DWrite4
 * interfaces through runtime QI and is compiled with Win10 headers in
 * that same TU. C consumers see no SDK types.
 */

/* Forward declarations of the real COM interfaces: no SDK header leaks
 * into C consumers, while the C++ TU gets exact types (no void* casts). */
struct ID2D1Factory;
struct IDWriteFactory;
struct IDWriteRenderingParams;
struct IDWriteTextFormat;
struct ID2D1RenderTarget;
struct ID2D1SolidColorBrush;
struct BrdLayoutImpl;      /* text layout + cluster metrics wrapper */
#ifdef BRED4_RENDER_DIAGNOSTICS
struct BrdPNGCanvasImpl;   /* offscreen WIC canvas wrapper         */
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* HRESULT checks. HR_CHECK reports a failure the caller handles (device
 * loss, OOM) with the failing site; HR_CHECK_ASSERT marks a call whose
 * failure the API does not produce in practice. The macros expand at the
 * use site, so the including TU provides win_log(). */
#define HR_CHECK(hr, what)                                              \
    do {                                                                \
        HRESULT hr_ = (hr);                                             \
        if (FAILED(hr_))                                                \
            win_log(WIN_LOG_ERROR, "%s: hr=0x%08lX", (what),            \
                    (unsigned long)hr_);                                \
    } while (0)

#define HR_CHECK_ASSERT(hr, what)                                       \
    do {                                                                \
        HRESULT hr_ = (hr);                                             \
        if (FAILED(hr_))                                                \
            win_log(WIN_LOG_ERROR, "unexpected %s: hr=0x%08lX", (what), \
                    (unsigned long)hr_);                                \
    } while (0)

typedef struct ID2D1Factory           BrdD2DFactory;
typedef struct IDWriteFactory         BrdDWFactory;
typedef struct IDWriteRenderingParams BrdRenderParams;
typedef struct IDWriteTextFormat      BrdTextFormat;
typedef struct BrdLayoutImpl          BrdTextLayout;
/* Opaque target object owned by the wrapper: an HWND render target, an
 * offscreen WIC target, or the D3D11/DXGI flip target. Painting goes
 * through the same calls for all three; resize/present/release dispatch
 * on the kind inside the C++ TU. */
typedef struct BrdRenderTarget        BrdRenderTarget;
typedef struct ID2D1SolidColorBrush   BrdBrush;

/* Print-side types: the print machine (win_d2d_print.cpp) owns a D2D
 * device per print task and hands it here for command-list recording. */
typedef struct ID2D1Device      BrdD2DDevice;
typedef struct ID2D1CommandList BrdDCmdList;

typedef struct { float r, g, b, a; } BrdColor;

/* ── factories ──────────────────────────────────────────────────────── */

HRESULT brd_d2d_factory_create(BrdD2DFactory **out);
void    brd_d2d_factory_release(BrdD2DFactory *f);

HRESULT brd_dw_factory_create(BrdDWFactory **out);
void    brd_dw_factory_release(BrdDWFactory *f);

/* ClearType Natural rendering params from the system defaults. */
BrdRenderParams *brd_dw_build_render_params(BrdDWFactory *f);
void             brd_dw_render_params_release(BrdRenderParams *rp);

/* ── text format ─────────────────────────────────────────────────────── */

/* size_px is PHYSICAL pixels (the target runs identity 96 DPI).
 * The format comes preconfigured: NO_WRAP; the incremental tab stop is
 * left at DWrite's default (tabs are laid out by the cell map). */
HRESULT brd_dw_create_text_format(BrdDWFactory *f, const WCHAR *family,
                                 float size_px, BrdTextFormat **out);
void    brd_dw_text_format_release(BrdTextFormat *fmt);

/* Pick the first family from `candidates` that is installed in the
 * system font collection (missing fonts silently fall back to wrong
 * metrics inside DWrite layouts). Returns the index of the match, or
 * -1 when none is present. */
int     brd_dw_pick_font_family(BrdDWFactory *f,
                                const WCHAR *const *candidates,
                                UINT32 count);

/* Monospace cell metrics: cell_w from 12 'M' snapped to 1/3 px (keeps
 * ClearType subpixel phase), line height and baseline ascent from "Mg". */
void    brd_dw_measure_cell(BrdDWFactory *f, BrdTextFormat *fmt,
                            float *out_cell_w, float *out_line_h,
                            float *out_ascent);

/* Baseline of a one-line "Mg" layout for this format. Fonts differ in
 * ascent; per-slot baselines let the renderer put every font segment
 * on the same row baseline. */
void    brd_dw_measure_ascent(BrdDWFactory *f, BrdTextFormat *fmt,
                              float *out_ascent);

/* ── text layout ─────────────────────────────────────────────────────── */

HRESULT brd_dw_create_text_layout(BrdDWFactory *f, const WCHAR *str,
                                  UINT32 len, BrdTextFormat *fmt,
                                  float max_w, float max_h,
                                  BrdTextLayout **out);
void    brd_dw_text_layout_release(BrdTextLayout *layout);

/* ── render target ───────────────────────────────────────────────────── */

/* Backend selection, process-wide and read at target creation. The
 * default is D2D: tests and the Win7 path stay deterministic; the app
 * opts into AUTO once preferences are loaded. */
enum {
    BRD_RENDER_BACKEND_D2D  = 0,
    BRD_RENDER_BACKEND_D3D  = 1,
    BRD_RENDER_BACKEND_AUTO = 2,
};
void    brd_render_set_backend(int backend);
int     brd_render_backend(void);

/* Window target for the configured backend: the D3D11/DXGI flip target
 * when requested and its Win10 interfaces are present, otherwise the
 * D2D HWND target. AUTO and an explicit D3D request both fall back with
 * a log entry; the app never runs without a renderer. */
HRESULT brd_d2d_create_target(BrdD2DFactory *f, BrdDWFactory *dw, HWND hwnd,
                              UINT32 w, UINT32 h, BrdRenderParams *rp,
                              BrdRenderTarget **out);

/* True when the target can draw color bitmap/COLR glyph runs. */
int     brd_d2d_target_color(BrdRenderTarget *rt);

HRESULT brd_d2d_create_hwnd_target(BrdD2DFactory *f, HWND hwnd,
                                   UINT32 w, UINT32 h, BrdRenderParams *rp,
                                   BrdRenderTarget **out);
HRESULT brd_d2d_target_resize(BrdRenderTarget *rt, UINT32 w, UINT32 h);
/* Effective backing-store size after the feature-level clamp. */
void    brd_d2d_target_size(const BrdRenderTarget *rt, UINT32 *out_w,
                            UINT32 *out_h);
void    brd_d2d_target_release(BrdRenderTarget *rt);

/* Command-list record target: the device context draws into the list.
 * begin/end_draw bracket the recording; end_draw does NOT close the
 * list. target_close closes the list and releases the target, moving
 * the closed list to the caller (NULL out and the list discarded on
 * failure). The device passed here stays owned by its creator. */
HRESULT brd_d2d_cmdlist_target_create(BrdD2DDevice *dev,
                                      BrdRenderTarget **out);
HRESULT brd_d2d_cmdlist_target_close(BrdRenderTarget *rt,
                                     BrdDCmdList **out);

void    brd_d2d_target_begin_draw(BrdRenderTarget *rt);
HRESULT brd_d2d_target_end_draw(BrdRenderTarget *rt);

/* Nonzero when hr reports a lost device: the target's device resources
 * must be released and the target recreated. int rather than bool keeps
 * this header usable before stdbool.h is in scope. */
int     brd_d2d_hresult_is_recreate(HRESULT hr);
void    brd_d2d_target_clear(BrdRenderTarget *rt, BrdColor color);

HRESULT brd_d2d_target_create_brush(BrdRenderTarget *rt, BrdColor color,
                                    BrdBrush **out);
void    brd_d2d_brush_release(BrdBrush *brush);

void    brd_d2d_target_fill_rect(BrdRenderTarget *rt, float x, float y,
                                 float w, float h, BrdBrush *brush);
void    brd_d2d_target_stroke_rect(BrdRenderTarget *rt, float x, float y,
                                   float w, float h, float width,
                                   BrdBrush *brush);
void    brd_d2d_target_fill_round_rect(BrdRenderTarget *rt, float x, float y,
                                       float w, float h, float rx, float ry,
                                       BrdBrush *brush);
void    brd_d2d_target_fill_ellipse(BrdRenderTarget *rt, float cx, float cy,
                                    float rx, float ry, BrdBrush *brush);
void    brd_d2d_target_draw_line(BrdRenderTarget *rt, float x0, float y0,
                                 float x1, float y1, BrdBrush *brush,
                                 float width);

/* ── grid drawing: coerced advances ───────────────────────────────────── */

/* One cluster of the drawn slice, in the layout's UTF-16 coordinates. */
typedef struct {
    UINT32 text_pos;   /* UTF-16 offset within the drawn text   */
    float  left;       /* px from the window's first cell       */
    UINT16 cols;       /* grid cells the cluster must occupy    */
    UINT8  dim;        /* drawn with dim_brush (invisible chars) */
    UINT8  style;      /* 0/1 text brush, 2..N syntax palette   */
    UINT8  color;      /* color-glyph candidate (emoji slot)   */
    UINT8  pad[1];
    /* Component split (see brd_cluster.h): the advance rewrite divides
     * the cluster's cells across the DW cluster groups that map into
     * it. NULL/0: the whole cols width goes to the cluster's first
     * group in the run (tabs, escapes, overlong chains). */
    const UINT16 *comp_cells;
    const UINT8  *comp_u16;
    UINT8  comp_count;
} BrdGlyphCluster;

/* Draw `layout` through the custom IDWriteTextRenderer: every glyph
 * run's advances are rewritten so each cluster component starts at its
 * grid position (first-glyph advance of a component = its cells times
 * cell_w minus the natural tail, later groups of the same component
 * keep their natural advances), glyph offsets are zeroed and the run
 * origin is snapped to 1/3 px — for a run starting mid-cluster, at the
 * left edge plus the cells of the preceding components. This is the
 * single place that forces DirectWrite onto our grid.
 * origin_y is the absolute baseline the glyphs are painted on (the
 * row's base-font baseline; DWrite's per-run baseline values are
 * deliberately ignored: a fallback font inflating the layout's line
 * ascent must not shift the runs). Ink brush per cluster:
 * dim ? dim_brush : (style >= 2 ? syntax[style-2] : brush); NULL
 * entries fall back to brush. The renderer splits runs by brush, one
 * DrawGlyphRun per maximal sub-run. Clusters flagged `color` on a
 * color-capable target (D3D + DeviceContext4) are translated into color
 * glyph layers and painted inside the run's grid box, which never grows
 * past [left, left + cols*cell_w) x [clip_top, clip_top + clip_h). A run
 * narrower than its box is centered, a wider one (Segoe UI Emoji) is
 * scaled down by the render target's transform until it fits. */
void    brd_dw_draw_grid_text(BrdRenderTarget *rt, BrdTextLayout *layout,
                              float origin_x, float origin_y,
                              BrdBrush *brush, BrdBrush *dim_brush,
                              BrdBrush *const *syntax, int syntax_count,
                              const BrdGlyphCluster *clusters, UINT32 count,
                              float cell_w, bool all_simple,
                              float clip_top, float clip_h);

/* ── headless diagnostics ───────────────────────────────────────────── */

/* One drawn glyph as the rewrite places it. */
#include "platform/win32/render/win_edit_renderer_types.h"

#ifdef BRED4_RENDER_DIAGNOSTICS
/* The next D3D ResizeBuffers call fails with `hr` (fault injection). */
void    brd_d2d_test_fail_next_resize(HRESULT hr);
/* True when the D3D target still has a bound backing bitmap. */
bool    brd_d2d_debug_target_alive(BrdRenderTarget *rt);

/* Same rewrite as brd_dw_draw_grid_text, but nothing is painted: every
 * glyph of every run lands in `out` (draw order), x and adv as they
 * would be drawn. rt may be NULL. Returns the glyph count written
 * (clipped to max). */
UINT32  brd_dw_draw_grid_text_recorded(BrdRenderTarget *rt,
                              BrdTextLayout *layout, float origin_x,
                              const BrdGlyphCluster *clusters, UINT32 count,
                              float cell_w, bool all_simple,
                              BrdGlyphPos *out, UINT32 max);

/* Placement of a color run inside its grid box: `scale` < 1 means the
 * layer draw must apply a uniform transform about (*origin_x, baseline). */
void    brd_dw_debug_color_run_fit(float box_x, float box_w, float total,
                                   float *origin_x, float *scale);

/* ── offscreen PNG canvas (render debugging) ────────────────────────── */

typedef struct BrdPNGCanvasImpl BrdPNGCanvas;

HRESULT brd_png_canvas_create(BrdD2DFactory *d2d, UINT32 width,
                              UINT32 height, BrdPNGCanvas **out);
BrdRenderTarget *brd_png_canvas_target(BrdPNGCanvas *png);
HRESULT brd_png_canvas_save(BrdPNGCanvas *png, const WCHAR *path_utf16);
void    brd_png_canvas_release(BrdPNGCanvas *png);
#endif /* BRED4_RENDER_DIAGNOSTICS */

#ifdef __cplusplus
}
#endif

#endif