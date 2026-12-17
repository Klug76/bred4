#ifndef WIN_GDI_CANVAS_H
#define WIN_GDI_CANVAS_H

#include <windows.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * win_gdi_canvas.h — monospace grid text on a GDI DC (the Win7 print
 * backend): one font, solid fills and runs drawn through ExtTextOutW
 * on an lpDx cell grid. Coordinates are device units of the DC: printer
 * pixels, or the same units once the preview scales its screen DC.
 *
 * A canvas belongs to one thread, does not own the HDC and never logs;
 * the owner logs the face and the cell that set_font reports. The DC
 * attributes a page start may drop are restored by begin_page. The
 * backend has to keep loading on Win7: Direct2D, WinRT and the stock
 * brush/pen DC objects stay out of it (tests/check_print_gdi_policy.cmake).
 */

typedef struct WinGdiCanvas WinGdiCanvas;

typedef struct {
    int cell_w, line_h, ascent;   /* device units */
} WinGdiCell;

/* dpi 0 = GetDeviceCaps(hdc). force_cell 0 = measure the cell on this
 * DC; otherwise the cell is taken as is (the preview draws on a screen
 * DC scaled to printer units and shows the printer cell). */
typedef struct {
    int dpi_x, dpi_y;
    int force_cell_w, force_line_h;
} WinGdiCanvasOpts;

WinGdiCanvas *win_gdi_canvas_create(HDC hdc, const WinGdiCanvasOpts *opts);
void win_gdi_canvas_destroy(WinGdiCanvas *c);

/* pt_x10 is the em size in 1/10 pt at the canvas dpi. Takes the first
 * installed family of the shared base font list (the first one GDI maps
 * when none matches) and fills actual, LF_FACESIZE WCHARs, with the
 * face GDI selected. Fails when no family creates a font. */
bool win_gdi_canvas_set_font(WinGdiCanvas *c, int pt_x10, WCHAR *actual);
WinGdiCell win_gdi_canvas_cell(const WinGdiCanvas *c);

void win_gdi_canvas_begin_page(WinGdiCanvas *c);

void win_gdi_canvas_fill_rect(WinGdiCanvas *c, int x, int y, int w, int h,
                              COLORREF color);

/* Draws len UTF-16 units from the top-left corner (x, y) of the first
 * cell. adv[i] is the advance in cells after unit i: every unit of a
 * cluster but the last takes 0 and shares one origin with it, the last
 * carries the cluster width. win_gdi_sanitize runs first; a run over
 * the ExtTextOutW limit splits at cluster ends. */
void win_gdi_canvas_draw_run(WinGdiCanvas *c, int x, int y,
                             const uint16_t *text, uint32_t len,
                             const uint16_t *adv, COLORREF color);

/* Text preparation without any DC. A cluster holding a surrogate code
 * point becomes one U+25A1 box of the cluster width (a non-BMP glyph
 * makes the Win7 XPS Viewer reject the page); ZWJ, ZWNJ and variation
 * selectors are dropped; combining marks stay over their base. A
 * cluster ends at its last unit with a nonzero adv, so a zero-width
 * cluster merges into the following one. The cell sum is preserved.
 * out_text/out_adv take len units; returns the output length. */
uint32_t win_gdi_sanitize(const uint16_t *text, const uint16_t *adv,
                          uint32_t len, uint16_t *out_text,
                          uint16_t *out_adv);

/* Same as win_gdi_sanitize; boxes (may be NULL) receives the number of
 * non-BMP clusters replaced by U+25A1. */
uint32_t win_gdi_sanitize_ex(const uint16_t *text, const uint16_t *adv,
                             uint32_t len, uint16_t *out_text,
                             uint16_t *out_adv, uint32_t *boxes);

/* Non-BMP clusters this canvas has replaced with boxes so far. */
uint32_t win_gdi_canvas_emoji_boxes(const WinGdiCanvas *c);

/* True once the canvas has selected a symbol fallback face for a glyph
 * the base face lacks (the glyph keeps the cell grid through lpDx). */
bool win_gdi_canvas_debug_fallback(const WinGdiCanvas *c);

/* Test seams: the fonts and brushes the canvases own (both zero once
 * every canvas is destroyed), the brush a color is cached under (NULL
 * when it is not), and the count and last length of the ExtTextOutW
 * calls the canvas made. */
void win_gdi_canvas_debug_live(int *fonts, int *brushes);
HBRUSH win_gdi_canvas_debug_brush(WinGdiCanvas *c, COLORREF color);
uint32_t win_gdi_canvas_debug_textout_calls(const WinGdiCanvas *c);
uint32_t win_gdi_canvas_debug_last_textout_len(const WinGdiCanvas *c);

#ifdef __cplusplus
}
#endif

#endif
