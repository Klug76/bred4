#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_doc.h"

/*
 * brd_deriv.h — per-line derived caches owned by the document.
 *
 * BrdLine.deriv is allocated lazily and freed by the doc layer; the grid
 * fills it. Future per-line data (highlight spans, lexer end state) also
 * lives here, never in BrdLine itself.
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
     * absolute cell. Independent of `version` — brd_deriv_note_edit
     * translates it on every content edit of this line. */
    uint32_t      ck_byte;
    uint32_t      ck_cell;
    bool          ck_valid;
};

/* Allocates a zeroed deriv already stamped with the document's current
 * version and tab size; does not attach it to a line. */
BrdDeriv *brd_deriv_new(BrdDoc *doc);

/* Returns the line's deriv, allocating a minimal one for a long line.
 * Short lines without a deriv stay NULL: walking them is cheap. */
BrdDeriv *brd_deriv_ensure(BrdDoc *doc, int row, uint32_t len);

void brd_deriv_destroy(BrdDeriv *d);

/* Adds a landmark at a cluster boundary unless the previous one is
 * closer than half the mark spacing. */
void brd_deriv_mark_record(BrdDeriv *d, uint32_t cell, uint32_t byte);

/* Record a known cluster boundary (byte offset of a cluster start and
 * its absolute cell). A long line without BrdDeriv gets a minimal one;
 * short lines without one are ignored because walking them is cheap.
 * Allocation failure is silent. */
void brd_deriv_note_cell(BrdDoc *doc, int row, uint32_t byte, uint32_t cell);

/* Read the recorded boundary; false when there is none or it no longer
 * fits the line. */
bool brd_deriv_known_cell(BrdDoc *doc, int row, uint32_t *out_byte,
                          uint32_t *out_cell);

/* Drop the recorded boundary (structural edits that move content without
 * brd_deriv_note_edit). */
void brd_deriv_forget_cell(BrdDoc *doc, int row);

/* An edit replaced bytes [edit_byte, edit_byte+old_len) with new_len bytes
 * on `row`. Shifts the cached landmarks onto the new content and invalidates
 * the map entries, so the next window rebuild seeds from a nearby landmark
 * instead of rescanning the whole prefix. `delta_cells` is the exact
 * whole-line cell delta, valid only from `stable_byte` on: before that point
 * tab stops make the shift non-uniform, so those landmarks are dropped
 * (UINT32_MAX = no uniform point at all). */
void brd_deriv_note_edit(BrdDoc *doc, int row, uint32_t edit_byte,
                         uint32_t old_len, uint32_t new_len,
                         int64_t delta_cells, uint32_t stable_byte);

/* One cluster step destination: `byte_len == 0` means the target was
 * already a boundary and (byte, cell) is that position. */
typedef struct {
    uint32_t byte;
    uint32_t byte_len;
    uint32_t cell;
    uint16_t cells;
} BrdClusterHit;

/* Walks clusters from a known boundary to target_byte and reports the
 * cluster containing it. tab_size is the tab stop width (>= 1). When
 * `marks` is non-NULL, every passed cluster boundary is offered to the
 * landmark list. max_clusters == UINT32_MAX disables the budget; a budget
 * failure returns false with *out_walked telling how many clusters were
 * attempted. */
bool brd_cluster_walk(const BrdLineBytes *lb,
                      uint32_t seed_byte, uint32_t seed_cell,
                      uint32_t target_byte, uint32_t max_clusters,
                      int tab_size, BrdDeriv *marks, BrdClusterHit *out,
                      uint32_t *out_walked);

/* Nearest verified seed at or before col: checkpoint, then a landmark of
 * the current content version; (0,0) when neither is usable. */
void brd_deriv_seed(BrdDoc *doc, int row, uint32_t col,
                    uint32_t *out_byte, uint32_t *out_cell);

/* Cell -> byte inside a multi-cell cluster by the click midpoint rule:
 * left edge before the cell midpoint, right edge from it on. */
static inline uint32_t brd_cmap_byte_at(const BrdCmapEntry *e, uint32_t cell)
{
    return 2u * (cell - e->first_cell) < e->cells
        ? e->byte_off : e->byte_off + e->byte_len;
}
