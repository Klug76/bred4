#pragma once
#include <windows.h>
#include "core/brd_view.h"

/*
 * win_edit_renderer.h — backend-agnostic renderer seam.
 *
 * The edit control talks to a renderer only through this vtable; it
 * never includes a D2D/DWrite header. A GDI fallback (Remote Desktop
 * machines) and the D3D11 backend (M8) plug in behind the same seam.
 *
 * Geometry contract: the renderer owns the text-area inset — the line
 * number gutter plus the pads. draw() paints the whole client area;
 * the hit-test functions take and return CLIENT-area pixels and
 * account for the inset themselves. get_geometry reports the text-area
 * origin (gutter + left pad) as pad_left.
 */

typedef struct EditRenderer EditRenderer;

typedef struct {
    EditRenderer *(*create)(HWND hwnd, UINT dpi);
    void          (*destroy)(EditRenderer *r);
    void          (*resize)(EditRenderer *r, UINT width_px, UINT height_px);
    void          (*set_dpi)(EditRenderer *r, UINT dpi);
    /* Ctrl+wheel zoom: add delta font points (can be negative), clamp
     * and rebuild font-dependent state. */
    void          (*set_zoom)(EditRenderer *r, int delta_pt);
    void          (*draw)(EditRenderer *r, HWND hwnd, const BrdView *view);

    void          (*get_geometry)(EditRenderer *r, const BrdDoc *doc,
                                  float *out_cell_w, float *out_line_h,
                                  float *out_pad_left, float *out_pad_top,
                                  float *out_pad_right);

    int           (*pixel_to_col)(EditRenderer *r, const BrdView *view,
                                 int row, float client_x);
    int           (*col_step)(EditRenderer *r, const BrdView *view,
                              int row, int col, int dir);
    float         (*col_to_x)(EditRenderer *r, const BrdView *view,
                              int row, int col);
} EditRendererVtbl;

const EditRendererVtbl *win_edit_renderer_d2d(void);