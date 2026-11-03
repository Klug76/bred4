#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_doc.h"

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
 *   left, width} copied from the map (left = (first_cell - window_first)
 *   * cell_w, width = cells*cell_w). All pixel/column arithmetic —
 *   render, caret, clicks — reads spans only. Positions are relative to
 *   the rendered window, never to the line start: at a few million px a
 *   float step is a whole pixel.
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
    /* Known cluster boundary: byte offset of a cluster start and its
     * absolute cell. Independent of `version` — brd_grid_note_edit
     * translates it on every content edit of this line. */
    uint32_t      ck_byte;
    uint32_t      ck_cell;
    bool          ck_valid;
};

typedef struct {
    uint32_t byte_off;
    uint32_t byte_len;
    float    left;    /* px from the window's first cell */
    float    width;   /* cells * cell_w                 */
    uint16_t cells;
    uint16_t pad;
} BrdSpan;

/* ── cluster map ─────────────────────────────────────────────────────── */

void brd_deriv_destroy(BrdDeriv *d);

/* Ensure the map covers the cell window [first, first + span). Rebuilds
 * when stale (content_version / tab size) or when the window moved out
 * of the current map. Returns the deriv, NULL on allocation failure. */
BrdDeriv *brd_grid_ensure_map(BrdDoc *doc, int row, uint32_t first, uint32_t span);

/* Same window, built from a known cluster boundary: the walk starts at
 * (seed_cell, seed_byte) instead of scanning the prefix or consulting
 * landmarks. Wrapped visual rows use this — the wrap layout knows the
 * row's exact start, so a window build costs one row width. */
BrdDeriv *brd_grid_ensure_map_seeded(BrdDoc *doc, int row, uint32_t first,
                                     uint32_t span, uint32_t seed_cell,
                                     uint32_t seed_byte);

/* Whole-line cluster map, or NULL when the line is longer than
 * BRD_GRID_LINE_LIMIT (its map is windowed) or allocation fails. */
BrdDeriv *brd_grid_ensure_map_whole(BrdDoc *doc, int row);

/* Slice: byte range of the clusters intersecting cells
 * [first - margin, first + span + margin) (clamped to >= 0 and to the
 * map coverage). Edges are cluster boundaries by construction. */
void brd_grid_slice(const BrdDeriv *d, uint32_t first, uint32_t span,
                    uint32_t margin_cells,
                    uint32_t *out_off, uint32_t *out_len);

/* Whole-line cell count (fills the lazy line->cells scalar). */
uint32_t brd_grid_line_cells(BrdDoc *doc, int row);

/* An edit replaced bytes [edit_byte, edit_byte+old_len) with new_len bytes
 * on `row`. Shifts the cached landmarks onto the new content and invalidates
 * the map entries, so the next window rebuild seeds from a nearby landmark
 * instead of rescanning the whole prefix. `delta_cells` is the exact
 * whole-line cell delta, valid only from `stable_byte` on: before that point
 * tab stops make the shift non-uniform, so those landmarks are dropped
 * (UINT32_MAX = no uniform point at all). */
void brd_grid_note_edit(BrdDoc *doc, int row, uint32_t edit_byte,
                        uint32_t old_len, uint32_t new_len,
                        int64_t delta_cells, uint32_t stable_byte);

/* Record a known cluster boundary (byte offset of a cluster start and
 * its absolute cell). A long line without BrdDeriv gets a minimal one;
 * short lines without one are ignored because walking them is cheap.
 * Allocation failure is silent. */
void brd_grid_note_cell(BrdDoc *doc, int row, uint32_t byte, uint32_t cell);

/* Read the recorded boundary; false when there is none or it no longer
 * fits the line. */
bool brd_grid_known_cell(BrdDoc *doc, int row, uint32_t *out_byte,
                         uint32_t *out_cell);

/* Drop the recorded boundary (structural edits that move content without
 * brd_grid_note_edit). */
void brd_grid_forget_cell(BrdDoc *doc, int row);

/* Exact cell coordinate of a byte column. Walks clusters from the
 * nearest landmark at or before col (bounded by the mark spacing; from
 * byte 0 when the line has no landmarks yet). Serves carets/selection
 * resolving to columns outside the current map window. */
uint32_t brd_grid_cell_of_col(BrdDoc *doc, int row, uint32_t col);

/* Same resolve with a cluster budget: false when the walk would be
 * longer than max_clusters, and never falls back to a whole-line walk.
 * Callers on mega lines degrade to stale cells instead of an O(line)
 * scan. */
bool brd_grid_cell_of_col_bounded(BrdDoc *doc, int row, uint32_t col,
                                  uint32_t max_clusters, uint32_t *out_cell);

/* Recompute doc->max_cells from all lines. O(file); call after load. */
void brd_grid_recompute_max_cells(BrdDoc *doc);

/* ── pixel / column arithmetic over spans ────────────────────────────── */

/* x (px, relative to the window's first cell) -> byte column at a
 * cluster boundary. Resolves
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
 * as editors show it). Requires a whole-line map: returns UINT32_MAX
 * for a windowed map of a long line. */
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

/* ── debug seams ─────────────────────────────────────────────────────── */

/* Cumulative cost of the long-line walk paths; the platform logs the
 * per-operation deltas under BRED4_PROFILE. "From zero" counts walks that
 * had no landmark/old-map seed and started at byte 0. */
typedef struct {
    uint64_t cell_of_col_calls;
    uint64_t cell_of_col_clusters;
    uint64_t cell_of_col_clusters_cold;
    uint64_t rebuild_clusters;
    uint64_t rebuild_clusters_from_zero;
    uint64_t line_cells_walks;
    uint64_t line_cells_clusters;
    uint64_t snap_calls;
    uint64_t snap_clusters;
} BrdGridWalkStats;

void brd_grid_debug_walk_stats(BrdGridWalkStats *out);

/* Snap counters live here because brd_doc_snap_col walks in the doc layer. */
void brd_grid_debug_note_snap(uint32_t calls, uint32_t clusters);