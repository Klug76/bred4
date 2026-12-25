#pragma once
#include <windows.h>
#include "core/brd_view.h"
#include "platform/win32/render/win_edit_renderer_types.h"
#include "platform/win32/render/win_theme.h"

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

/* Fill rectangles of one frame, drawn by paint() and collectible by
 * the diagnostics method below (client-px geometry). */
typedef enum {
    BRD_FILL_SEL = 0,       /* selection highlight (STREAM / BLOCK) */
    BRD_FILL_XHAIR_ROW,     /* T15 band behind the caret row        */
    BRD_FILL_XHAIR_COL,     /* T15 band behind the caret column     */
    BRD_FILL_CARET,         /* caret bar / block                    */
    BRD_FILL_BRACKET,       /* T7 matching bracket cell             */
    BRD_FILL_BRACKET_ERR,   /* unmatched bracket under the caret    */
    BRD_FILL_SCAN_PROGRESS, /* tier-A scan mark at the right edge  */
    BRD_FILL_FIND_MATCH,    /* find: other matches (dim fill)      */
    BRD_FILL_FIND_CURRENT,  /* find: current match fill            */
    BRD_FILL_FIND_OTHER_EDGE,  /* find: HC outline, other matches  */
    BRD_FILL_FIND_CURRENT_EDGE, /* find: current match outline     */
} BrdFillKind;

typedef struct {
    uint8_t kind;         /* BrdFillKind                     */
    int32_t row;
    float   x, y, w, h;   /* client pixels                   */
} BrdFillRect;

typedef struct {
    EditRenderer *(*create)(HWND hwnd, UINT dpi);
    void          (*destroy)(EditRenderer *r);
    void          (*resize)(EditRenderer *r, UINT width_px, UINT height_px);
    void          (*set_dpi)(EditRenderer *r, UINT dpi);
    /* Ctrl+wheel zoom: add delta font points (can be negative), clamp
     * and rebuild font-dependent state. */
    void          (*set_zoom)(EditRenderer *r, int delta_pt);
    /* Absolute base font size in points (settings dialog). */
    void          (*set_font_pt)(EditRenderer *r, int pt);
    /* Preview panes run without the line-number gutter; geometry
     * (pad_left, hit tests) follows the flag. */
    void          (*set_gutter)(EditRenderer *r, bool on);
    /* Tier-A scan mark: 0..1 progress, negative hides. */
    void          (*set_scan_mark)(EditRenderer *r, float progress);
    /* Recolors the editor: brushes are rebuilt, row caches are kept. */
    void          (*set_theme)(EditRenderer *r, const BrdTheme *theme);
    /* Replaces the find-match overlay; takes ownership of `matches`
     * (malloc'd, freed by the renderer). `current` is copied and may point
     * into `matches`; it is drawn even when it is not in the list. NULL/0
     * clears the overlay. */
    void          (*set_find_matches)(EditRenderer *r, BrdFindMatch *matches,
                                      int32_t count,
                                      const BrdFindMatch *current);
    void          (*draw)(EditRenderer *r, HWND hwnd, const BrdView *view);

    void          (*get_geometry)(EditRenderer *r, const BrdDoc *doc,
                                  float *out_cell_w, float *out_line_h,
                                  float *out_pad_left, float *out_pad_top,
                                  float *out_pad_right);
    /* Width of the painted gutter band; 0 when the gutter is hidden. */
    float         (*gutter_width)(EditRenderer *r, const BrdDoc *doc);

    int           (*pixel_to_col)(EditRenderer *r, const BrdView *view,
                                 int row, float client_x, bool *ok);
    /* Wrap mode: client x -> byte column inside the visual row that starts
     * at first_cell/start_byte and spans span_cells cells; a click past
     * the row's content resolves to end_byte. vrow is the row's screen
     * index (the row-cache slot). */
    int           (*pixel_to_col_slice)(EditRenderer *r, const BrdView *view,
                                        int row, uint32_t vrow,
                                        uint32_t first_cell,
                                        uint32_t span_cells,
                                        uint32_t start_byte,
                                        uint32_t end_byte, float client_x,
                                        bool *ok);
    int           (*col_step)(EditRenderer *r, const BrdView *view,
                              int row, int col, int dir);
    float         (*col_to_x)(EditRenderer *r, const BrdView *view,
                              int row, int col, bool *ok);

    /* Drops cached rows [first, last] (document rows; last may be INT_MAX).
     * Content edits invalidate their range here instead of keying every row
     * on the document-wide content version. */
    void          (*invalidate_rows)(EditRenderer *r, int first, int last);

    /* ── diagnostics (may be NULL, test builds only) ─────────────────── */

#ifdef BRED4_RENDER_DIAGNOSTICS
    /* Same rewrite that paints the row, but positions are collected:
     * every glyph lands in `out` with its x (px from the window's first
     * cell), its advance, its text position and the slot (component cell
     * run or cluster span) it must stay within. Returns the glyph count. */
    UINT32        (*record_row_glyphs)(EditRenderer *r, const BrdView *view,
                                       int row, BrdGlyphPos *out, UINT32 max);
    /* Same over an explicit window (a wrapped visual row). */
    UINT32        (*record_row_glyphs_at)(EditRenderer *r,
                                          const BrdView *view, int row,
                                          uint32_t first_cell,
                                          uint32_t span_cells,
                                          uint32_t margin,
                                          BrdGlyphPos *out, UINT32 max);

    /* Paint rows [first_row, first_row + row_count) into a PNG file
     * (offscreen WIC target, same fonts/brushes/colors as on screen).
     * True when the file was written completely; a failed frame leaves
     * no partial file behind. */
    bool          (*render_png)(EditRenderer *r, const BrdView *view,
                                int first_row, int row_count,
                                const WCHAR *path_utf16);

    /* Rows whose built layout exceeded the slice window (M2 acceptance
     * counter); reset before a measured run. */
    uint32_t      (*debug_slice_overflows)(EditRenderer *r);
    void          (*debug_slice_overflows_reset)(EditRenderer *r);
    /* Simulates a failed cluster-buffer grow: calls with index >= from
     * report failure; a negative value restores the normal path. */
    void          (*debug_fail_fill_draw)(EditRenderer *r, int from);

    /* Visible diagnostic runs of `row`, the same geometry the squiggle
     * painter uses. Caps at `max` and returns the count written. */
    uint32_t      (*record_diag_runs)(EditRenderer *r, const BrdView *view,
                                      int row, BrdDiagRun *out,
                                      uint32_t max);

    /* Visible gutter diagnostic badges, the same geometry the painter
     * uses. Caps at `max` and returns the count written. */
    uint32_t      (*record_gutter_marks)(EditRenderer *r,
                                         const BrdView *view,
                                         BrdGutterMark *out, uint32_t max);

    /* Fill rectangles of one frame (selection, crosshair bands, caret) —
     * exactly what draw() paints. Requires no paint target; caps at
     * `max` and returns the count written. */
    uint32_t      (*record_frame_fills)(EditRenderer *r, const BrdView *view,
                                        BrdFillRect *out, uint32_t max);
    /* Same fills through the renderer-owned viewport-sized buffer (the
     * frame painter's path). `dropped` (optional) reports fills that did
     * not fit. */
    uint32_t      (*record_frame_fills_auto)(EditRenderer *r,
                                             const BrdView *view,
                                             uint32_t *dropped);

    /* Row-cache counters of the last debug_cache_stats reset. */
    void          (*debug_cache_stats)(EditRenderer *r,
                                       uint32_t *hits, uint32_t *misses,
                                       uint32_t *evictions,
                                       uint32_t *capacity, uint32_t *used);
    void          (*debug_cache_stats_reset)(EditRenderer *r);
#endif
} EditRendererVtbl;

#ifdef BRED4_RENDER_DIAGNOSTICS
/* PNG dump size clamp used by the D2D backend (pure, no renderer). False
 * when a side is outside [1, 16384] or the input is not a valid row range. */
bool win_edit_png_dims_debug(uint32_t width, int rows, float line_h,
                             uint32_t *out_w, uint32_t *out_h);
#endif

const EditRendererVtbl *win_edit_renderer_d2d(void);