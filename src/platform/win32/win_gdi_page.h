#ifndef WIN_GDI_PAGE_H
#define WIN_GDI_PAGE_H

#include <windows.h>
#include <stdint.h>
#include <stdbool.h>
#include "core/brd_print.h"
#include "core/brd_print_spans.h"
#include "platform/win32/win_gdi_canvas.h"
/* BrdPrintColors: one palette definition for both print backends. */
#include "platform/win32/d2d_com/win_d2d_print.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * win_gdi_page.h — page geometry and page painter of the Win7 print
 * backend: a BrdPrintLayout drawn on a printer DC through the GDI
 * canvas. Units are device units of the DC, the origin the top-left
 * corner of the printable area, which is the origin of a printer DC.
 */

typedef struct {
    int dpi_x, dpi_y;
    int phys_w, phys_h;    /* sheet                                 */
    int off_x, off_y;      /* printable area offset on the sheet    */
    int area_w, area_h;    /* printable area: the page canvas       */
} WinGdiPageGeom;

/* Normalizes raw device caps with the rules of the print probe: a
 * negative offset reads as 0, a sheet of unknown size (<= 0) becomes
 * the printable area plus both margins, a sheet smaller than the
 * printable area grows to hold it. False when nothing is printable (no
 * dpi or no area); geom is left untouched then. Pure; geom may alias
 * caps. */
bool win_gdi_geom_from_caps(const WinGdiPageGeom *caps, WinGdiPageGeom *geom);
bool win_gdi_geom_from_hdc(HDC hdc, WinGdiPageGeom *geom);

/* The nominal page when no printer is installed: A4 at 600 dpi, 100 px
 * margins. */
void win_gdi_geom_default(WinGdiPageGeom *geom);

/* Everything the layout of a print session is built from. */
typedef struct {
    WinGdiPageGeom page;
    WinGdiCell cell;        /* font cell in device units             */
    int footer_gap;         /* device units kept free under the body */
    BrdPrintGeom grid;      /* columns / rows_per_page / tab_size    */
} WinGdiPageSetup;

/* Fits the grid into the printable area for the cell. The footer band
 * is line_h plus the 8 DIP the D2D path reserves, in device units,
 * whether or not page numbers are printed. False for an unusable page,
 * cell or tab_size. */
bool win_gdi_page_setup(const WinGdiPageGeom *page, WinGdiCell cell,
                        uint32_t tab_size, WinGdiPageSetup *setup);

/* True when the setups differ in anything that comes from the printer:
 * dpi, sheet, margins, printable area or cell. The layout has to be
 * rebuilt then. tab_size is the document's and is not compared. */
bool win_gdi_page_setup_changed(const WinGdiPageSetup *a,
                                const WinGdiPageSetup *b);

typedef struct WinGdiPagePainter WinGdiPagePainter;

WinGdiPagePainter *win_gdi_page_painter_create(void);
void win_gdi_page_painter_destroy(WinGdiPagePainter *p);

/* Paints page (1-based) of the layout through the canvas, whose cell
 * must be the one of the setup the layout was built from. Rows come
 * from brd_print_row_clusters, a tab is a blank of its width; the
 * footer "N / M" sits right aligned in the last line_h of the printable
 * area when style.page_numbers is set. With syntax_colors off the painter drops the syntax
 * palette; a dim cluster is dim before it is syntax, as in the D2D
 * painter. False for invalid arguments or when a buffer cannot grow. */
bool win_gdi_page_paint(WinGdiPagePainter *p, WinGdiCanvas *canvas,
                        BrdPrintLayout *layout, uint64_t page,
                        const WinGdiPageSetup *setup,
                        const BrdPrintStyle *style,
                        const BrdPrintColors *colors,
                        const BrdPrintSpanStyle *spans, uint32_t span_count);

#ifdef __cplusplus
}
#endif

#endif
