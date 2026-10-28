#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_doc.h"
#include "brd_cluster.h"

/*
 * brd_grid.h — monospace grid core: cluster map, slicing, pixel/col math.
 *
 * The grid, not DirectWrite, is the layout truth. Two cache layers:
 *
 *   BrdDeriv (doc-side, font-independent): the cluster map — cluster
 *   boundaries with core width-table cells and absolute cell
 *   coordinates. Windowed for long lines: it covers a cell window around
 *   the current scroll position and is rebuilt when the view scrolls
 *   outside it.
 *
 *   BrdSpan (view-side, built by the renderer): spans {byte_off, cells,
 *   left, width} copied from the map (left = first_cell*cell_w, width =
 *   cells*cell_w). All pixel/column arithmetic — render, caret, clicks —
 *   reads spans only.
 */

#define BRD_TAB_SIZE        4     /* tab stop width in cells        */
#define BRD_GRID_LINE_LIMIT 8000  /* bytes: longer lines get windowed maps */
#define BRD_GRID_MARK_CELLS 65536 /* landmark spacing for long-line maps  */

typedef struct {
    uint32_t byte_off;
    uint32_t byte_len;
    uint32_t first_cell;   /* absolute cell coordinate of the cluster start */
    uint16_t cells;
    uint8_t  kind;
    uint8_t  pad;
} BrdCmapEntry;

/* cell→byte landmark of a long-line map (see BrdDeriv.marks). */
typedef struct {
    uint32_t cell;
    uint32_t byte;   /* byte offset of the cluster starting at cell */
} BrdGridMark;

/* Concrete BrdDeriv (opaque in brd_doc.h). malloc'd by brd_grid, freed
 * by the doc layer through brd_deriv_destroy. The landmark list lets
 * long-line window rebuilds seed a big scroll jump from the nearest
 * passed cell instead of rescanning the whole prefix (thumb-drag cost;
 * cleared when the line is edited — content_version moves). */
struct BrdDeriv {
    BrdCmapEntry *clusters;
    uint32_t      count;
    uint32_t      cap;
    BrdGridMark  *marks;        /* one array: a failed grow leaves the
                                 * old block valid (cell-increasing)   */
    uint32_t      mark_count;
    uint32_t      mark_cap;
    bool          whole;       /* map covers the entire line          */
    bool          all_simple;  /* every cluster: cp < 0x1100, 1 cell, */
                               /* kind NORMAL — renderer skips font-slot */
                               /* segmentation                           */
    uint32_t      version;     /* content_version the map was built at */
    int           tab_size;
};

typedef struct {
    uint32_t byte_off;
    uint32_t byte_len;
    float    left;    /* px from cell 0 of the line */
    float    width;   /* cells * cell_w             */
    uint16_t cells;
    uint16_t pad;
} BrdSpan;

typedef struct {
    uint32_t byte_off;
    uint32_t u16_off;   /* offset in the converted UTF-16 buffer */
    uint16_t u16_len;
    uint8_t  kind;
    uint8_t  marker;    /* non-zero is drawn dim: 4 = escape (always),
                            1 = space, 2 = tab, 3 = invisible cluster
                            (1-3 only with show_invisibles) */

    /* drawing split of the cluster (brd_cluster.h comp_*): 0 when the
     * cluster has no component table (tab/escape/overflow) */
    uint16_t comp_cells[BRD_CLUSTER_MAX_COMP];
    uint8_t  comp_u16[BRD_CLUSTER_MAX_COMP];
    uint8_t  comp_count;
} BrdSliceCluster;

/* ── cluster map ─────────────────────────────────────────────────────── */

void brd_deriv_destroy(BrdDeriv *d);

/* Ensure the map covers the cell window [first, first + span). Rebuilds
 * when stale (content_version / tab size) or when the window moved out
 * of the current map. Returns the deriv, NULL on allocation failure. */
BrdDeriv *brd_grid_ensure_map(BrdDoc *doc, int row, uint32_t first, uint32_t span);

BrdDeriv *brd_grid_ensure_map_whole(BrdDoc *doc, int row);

/* Slice: byte range of the clusters intersecting cells
 * [first - margin, first + span + margin) (clamped to >= 0 and to the
 * map coverage). Edges are cluster boundaries by construction. */
void brd_grid_slice(const BrdDeriv *d, uint32_t first, uint32_t span,
                    uint32_t margin_cells,
                    uint32_t *out_off, uint32_t *out_len);

/* Whole-line cell count (fills the lazy line->cells scalar). */
uint32_t brd_grid_line_cells(BrdDoc *doc, int row);

/* Exact cell coordinate of a byte column. Walks clusters from the
 * nearest landmark at or before col (bounded by the mark spacing; from
 * byte 0 when the line has no landmarks yet). Serves carets/selection
 * resolving to columns outside the current map window. */
uint32_t brd_grid_cell_of_col(BrdDoc *doc, int row, uint32_t col);

/* Recompute doc->max_cells from all lines. O(file); call after load. */
void brd_grid_recompute_max_cells(BrdDoc *doc);

/* ── slice -> UTF-16 conversion ─────────────────────────────────────── */

/* Convert a cluster-aligned byte range into UTF-16 for DirectWrite.
 * Byte escapes become U+00D7 (a dim multiplication sign; surrogate
 * codepoints must never reach a layout) and take marker=4.
 * show_invisibles substitutes TAB -> U+2192, SPACE -> U+00B7 and
 * standalone invisibles (ZWNJ/ZWJ/BOM/variation selectors without a
 * base) -> U+FFFD, marking them marker=3; they render as nothing
 * otherwise. cell_col is the cell coordinate of the range start (tab
 * stops). out16 must hold at least `len` units, out_clusters at least
 * the cluster count of the range (the map window count is a safe bound).
 * Returns the cluster count written. */
uint32_t brd_grid_slice_to_utf16(const uint8_t *text, uint32_t len,
                                 uint32_t cell_col, bool show_invisibles,
                                 uint16_t *out16,
                                 BrdSliceCluster *out_clusters,
                                 uint32_t max_clusters);

/* ── pixel / column arithmetic over spans ────────────────────────────── */

/* x (px, line-relative) -> byte column at a cluster boundary. Resolves
 * to the NEAREST edge of the enclosing cluster (a click in the right
 * half puts the caret after the cluster); past the line end ->
 * line_len. */
uint32_t brd_grid_pixel_to_col(const BrdSpan *spans, uint32_t count,
                               float x, uint32_t line_len);

/* Byte column (cluster boundary) -> x. col == line_len gives the
 * trailing edge of the last cluster. A col inside a cluster resolves
 * to that cluster's left edge. */
float brd_grid_col_to_x(const BrdSpan *spans, uint32_t count,
                        uint32_t col, uint32_t line_len);

/* One cluster step from byte column `col`, dir +1/-1, clamped to
 * [0, line_len]. */
uint32_t brd_grid_col_step(const BrdSpan *spans, uint32_t count,
                           uint32_t line_len, uint32_t col, int dir);

/* Byte column (cluster boundary) -> cluster index ("character" column
 * as editors show it). Needs the whole-line map. */
uint32_t brd_grid_char_col(const BrdDeriv *d, uint32_t byte_col);

/* CELL -> start byte of the cluster containing it (inside a multi-cell
 * cluster: its first byte, per §10). UINT32_MAX when the cell is past
 * the end of the map coverage — the caller must have ensured the map
 * covers the cell first. */
uint32_t brd_grid_cell_to_byte(const BrdDeriv *d, uint32_t cell);

/* CELL (goal) -> byte column, doc-level: cell < 0 -> 0, cell >=
 * line_cells -> line_len; a cell inside a multi-cell cluster lands
 * before it while left of the cell midpoint (2*(cell - first) < cells)
 * and after it from the midpoint on — the integer form of the click's
 * mid-inclusive half rule. Anchors the windowed map at the goal. */
uint32_t brd_grid_col_of_cell(BrdDoc *doc, int row, int32_t cell);