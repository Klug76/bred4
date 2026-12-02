#ifndef WIN_D2D_PRINT_H
#define WIN_D2D_PRINT_H

#include <windows.h>
/* WIN32_LEAN_AND_MEAN consumers (UI tests include this chain) leave out
 * the OLE headers, and the print job takes IUnknown package targets. */
#include <unknwn.h>

/* The core and glyph builders are plain C headers without extern "C"
 * guards (consumed only from C so far): the bridge sits inside the C
 * block so the print machine links them unmangled. */
#ifdef __cplusplus
extern "C" {
#endif
#include "core/brd_print.h"
#include "platform/win32/d2d_com/win_d2d_wrap.h"
#include "platform/win32/render/win_edit_glyphs.h"

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * win_d2d_print.h — C ABI over the D2D print machine, no WinRT.
 *
 * The single C++ TU is the only print file that includes D2D 1.1, WIC
 * and DocumentTarget headers; it is compiled with per-TU Win10 defines
 * like win_d2d_wrap.cpp. Pages are recorded as D2D command lists through
 * the shared grid glyph renderer (win_edit_glyphs + brd_dw_draw_grid_
 * text), so print and screen share one glyph source. The print frontend
 * (win_print.cpp, slice 3) drives this API from print-job callbacks.
 *
 * Threading: the machine serializes page paint, job and font changes
 * with a per-page lock (design_print_threading §5.5). The calling thread
 * must have COM initialized (frontend: UI thread or the job worker;
 * tests: main). One machine at a time per print job.
 */

typedef struct BrdPrintMachine BrdPrintMachine;

/* Ink colors of one page. syntax maps cluster style 2..N; monochrome
 * painting passes NULL syntax (the shared renderer falls back to ink). */
typedef struct {
    BrdColor ink, dim, footer;   /* text / substitutions / footer  */
    const BrdColor *syntax;      /* may be NULL                    */
    int             syntax_count;
} BrdPrintColors;

/* Lex-span substitute: byte range inside the LINE (clone line bytes,
 * not the row slice) -> printed style. Slice 3 fills it from the lex
 * state on the clone (brd_print_layout_doc); slice-2 tests pass
 * synthetic data. style >= 2 paints with colors.syntax[style-2]; line
 * scopes the span to one clone line, negative line applies to every
 * row of the page. */
typedef struct {
    uint32_t byte_off, byte_len;
    uint8_t  style;              /* used as is when >= 2           */
    int32_t  line;               /* clone line, < 0 = any line     */
    uint8_t  pad[2];
} BrdPrintSpanStyle;

/* Page setup in DIPs (96/inch; A4 = 793.7x1122.5). The frontend derives
 * the print geometry from the font metrics: columns = img_w/cell_w,
 * rows_per_page = body_h/line_h where body_h stops line_h + 8 DIP
 * before img_b (the footer band is reserved even when page_numbers is
 * off). The page keeps an immutable copy of the style and colors. */
typedef struct {
    float page_w, page_h;
    float img_l, img_t, img_r, img_b;
    BrdPrintStyle style;
    BrdPrintColors colors;       /* syntax palette must outlive the call */
    const BrdPrintSpanStyle *spans;
    uint32_t span_count;
} BrdPrintPage;

/* Premultiplied BGRA, top-down rows, stride = w*4. */
typedef struct {
    uint8_t *data;
    uint32_t w, h, stride;
} BrdPrintBitmap;

/* Owns the task device stack: D3D11 (hardware, WARP fallback), a
 * SINGLE_THREADED D2D factory + print device, DWrite and WIC factories.
 * NULL when no GPU/WARP stack is available (Win7 without Platform
 * Update and headless CI skip printing). */
BrdPrintMachine *brd_print_machine_create(void);
void  brd_print_machine_destroy(BrdPrintMachine *m);  /* NULL-safe */

/* Base font (same candidate list as the screen renderer) at font_px
 * DIPs; returns the cell metrics the geometry needs. 0 on failure. */
int   brd_print_machine_set_font(BrdPrintMachine *m, float font_px,
                                 float *out_cell_w, float *out_line_h,
                                 float *out_ascent);

/* One printed page: fresh command list, closed. E_INVALIDARG past
 * brd_print_page_count; white sheet otherwise. NULL out on failure. */
HRESULT brd_print_machine_paint_page(BrdPrintMachine *m,
                                     BrdPrintLayout *l, uint64_t page,
                                     const BrdPrintPage *p,
                                     BrdDCmdList **out_page);
void    brd_print_page_release(BrdDCmdList *page);    /* NULL-safe */

/* Smoke seam: replay a closed page into a BGRA bitmap; scale 1 = page
 * DIPs (96 dpi preview). */
HRESULT brd_print_machine_replay_page(BrdPrintMachine *m,
                                      BrdDCmdList *page,
                                      float page_w, float page_h,
                                      UINT32 scale, BrdPrintBitmap *out);
void    brd_print_bitmap_free(BrdPrintBitmap *b);     /* NULL-safe */

/* Preview support for the print frontend: a B8G8R8A8 render-target
 * texture as a DXGI surface (the caller QIs IDXGISurface and hands it
 * to IPrintPreviewDxgiPackageTarget::DrawPage). */
HRESULT brd_print_machine_preview_texture(BrdPrintMachine *m,
                                          UINT32 w, UINT32 h,
                                          IUnknown **out_surface);

/* Replay a closed page onto a preview surface, scaling page DIPs to fit
 * the surface; grayscale text AA like replay (the same determinism
 * rule). */
HRESULT brd_print_machine_draw_preview(BrdPrintMachine *m,
                                       BrdDCmdList *page,
                                       IUnknown *dxgi_surface,
                                       float page_w, float page_h);

/* Print job: begin (CreatePrintControl) → add_page× → close (blocking).
 * Cancel is non-blocking and makes the following Close fail (probe A2:
 * HRESULT_FROM_WIN32(ERROR_PRINT_CANCELLED)). A machine can begin a new
 * job after close/cancel. */
HRESULT brd_print_job_begin(BrdPrintMachine *m, IUnknown *package_target,
                            float raster_dpi);

/* Direct job to a named printer (CLI/automation; probe A): the package
 * target is created for the printer without any dialog. output (may be
 * NULL) captures the job bytes — Microsoft Print to PDF writes a real
 * PDF into it; NULL sends the job to the printer normally. The caller
 * keeps the stream and reads it after close. ticket must not be NULL:
 * the package target/driver crashes without one, so the caller builds
 * the default ticket with brd_print_default_ticket and treats its
 * failure as a job failure. printer must be an installed printer name;
 * job_name is any label. */
HRESULT brd_print_job_begin_named(BrdPrintMachine *m, const WCHAR *printer,
                                  const WCHAR *job_name, IStream *output,
                                  IStream *ticket, float raster_dpi);

/* The printer's default DEVMODE wrapped into a print ticket stream
 * (winspool DEVMODE + prntvpt resolved at runtime, no new static
 * imports). NULL out on failure; the machine's calling thread must
 * have COM initialized. */
HRESULT brd_print_default_ticket(const WCHAR *printer, IStream **out);
HRESULT brd_print_job_add_page(BrdPrintMachine *m, BrdDCmdList *page,
                               float page_w, float page_h);
HRESULT brd_print_job_close(BrdPrintMachine *m);      /* blocking */

/* Cancels through the package target without the page/job lock, so it is
 * safe while another thread sits in the blocking Close. */
void    brd_print_job_cancel(BrdPrintMachine *m);     /* non-blocking */

/* In-memory IPrintDocumentPackageTarget for headless jobs: streams are
 * answered with one HGLOBAL IStream; data() is valid after Close. The
 * target pointer must be the one create returned. */
HRESULT brd_print_mem_target_create(IUnknown **out);
HRESULT brd_print_mem_target_data(IUnknown *target,
                                  const uint8_t **out_bytes, size_t *out_len);
bool    brd_print_mem_target_cancelled(IUnknown *target);

/* Diagnostic seam (tests): the exact row build the body painter uses —
 * display text + display clusters for index of page, style spans
 * applied. 0 past the end; 0 return also means the out buffers were
 * too small (same contract as win_edit_glyphs_build). */
uint32_t brd_print_build_row(BrdPrintLayout *l, uint64_t page, uint32_t index,
                             const BrdPrintSpanStyle *spans, uint32_t span_count,
                             uint16_t *out16, uint32_t out16_cap,
                             BrdDisplayCluster *out, uint32_t max);

#ifdef __cplusplus
}
#endif

#endif
