#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "brd_doc.h"

/*
 * brd_deriv.h — per-line derived caches owned by the document.
 *
 * BrdLine.deriv is allocated lazily and freed by the doc layer; the grid
 * fills it. A deriv settles for every painted row, so when their count
 * crosses the watermark, brd_doc_deriv_evict() frees the ones far from
 * every visible band whose rebuild is a cheap line walk. Future per-line
 * data (highlight spans, lexer end state) also lives here, never in
 * BrdLine itself.
 */

#define BRD_TAB_SIZE        4     /* tab stop width in cells        */
#define BRD_GRID_LINE_LIMIT 8000  /* bytes: longer lines get windowed maps */
#define BRD_GRID_MARK_CELLS 65536 /* landmark spacing for long-line maps  */

/* Eviction policy (brd_doc_deriv_evict): lines longer than this keep
 * their deriv — windowed maps, landmarks and the checkpoint cost more to
 * rebuild than they hold, and the file size cap keeps them few. */
#define BRD_DERIV_EVICT_MAX_BYTES (64 * 1024)
/* Rows kept around each band, so a small scroll does not thrash. */
#define BRD_DERIV_EVICT_MARGIN 256
/* Live derivs below this never evict: settled maps are tens of MB at
 * worst and the sweep would only churn rebuilds. */
#define BRD_DERIV_WATERMARK_ROWS 16384
/* Byte cap of the live derivs of one document. The row watermark alone
 * cannot bound them (16k long lines are gigabytes), so the sweep also
 * runs while deriv_bytes is above this and frees the same rows: the
 * caches degrade to lazy rebuilds, they never fail. */
#define BRD_DERIV_BYTES_MAX (64u * 1024u * 1024u)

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

/* sizeof sum of one deriv: the struct plus its entry and landmark
 * arrays (by capacity — a cleared map keeps its memory). */
size_t brd_deriv_bytes(const BrdDeriv *d);

/* Adds a landmark at a cluster boundary unless the previous one is
 * closer than half the mark spacing. `doc` receives the growth. */
void brd_deriv_mark_record(BrdDoc *doc, BrdDeriv *d,
                           uint32_t cell, uint32_t byte);

/* Record a known cluster boundary (byte offset of a cluster start and
 * its absolute cell). A long line without BrdDeriv gets a minimal one;
 * short lines without one are ignored because walking them is cheap.
 * Allocation failure is silent. */
void brd_deriv_note_cell(BrdDoc *doc, int row, uint32_t byte, uint32_t cell);

/* Read the recorded boundary; false when there is none, it no longer
 * fits the line, or its byte stopped being a cluster start (Extend, ZWJ
 * or RI at that byte). */
bool brd_deriv_known_cell(BrdDoc *doc, int row, uint32_t *out_byte,
                          uint32_t *out_cell);

/* Drop the recorded boundary (structural edits that move content without
 * brd_deriv_note_edit). */
void brd_deriv_forget_cell(BrdDoc *doc, int row);

/* True when `byte` may start a cluster walk on the line: in range, and
 * its codepoint is neither a UTF-8 continuation nor one that joins the
 * preceding cluster. */
bool brd_deriv_boundary_at(const BrdLineBytes *lb, uint32_t byte);

/* Drop the recorded landmarks (a tab-size change turns their cell
 * coordinates into a different metric). */
void brd_deriv_forget_marks(BrdDoc *doc, int row);

/* An edit replaced bytes [edit_byte, edit_byte+old_len) with new_len bytes
 * on `row`. Shifts the cached landmarks onto the new content and invalidates
 * the map entries, so the next window rebuild seeds from a nearby landmark
 * instead of rescanning the whole prefix. `delta_cells` is the exact
 * whole-line cell delta, valid only from `stable_byte` on: before that point
 * tab stops make the shift non-uniform, so those landmarks are dropped
 * (UINT32_MAX = no uniform point at all). A tab-size change drops them all
 * (brd_doc_set_tab_size). */
void brd_deriv_note_edit(BrdDoc *doc, int row, uint32_t edit_byte,
                         uint32_t old_len, uint32_t new_len,
                         int64_t delta_cells, uint32_t stable_byte);

/* Inclusive doc-row band whose cluster maps eviction keeps. */
typedef struct {
    int first, last;
} BrdDerivBand;

/* Frees the derivs of rows outside every band (plus margin) whose rebuild
 * is a cheap line walk (length <= BRD_DERIV_EVICT_MAX_BYTES). A fresh map
 * is rebuilt lazily by the next ensure call. No-op while the live deriv
 * count is below the watermark AND their bytes are below the budget;
 * examines at most max_rows rows per call, resuming where the previous
 * call stopped. Rows over BRD_DERIV_EVICT_MAX_BYTES are skipped, so the
 * byte budget is a best effort on a document built of long lines.
 * Returns the rows evicted. */
int brd_doc_deriv_evict(BrdDoc *doc, const BrdDerivBand *bands,
                        int band_count, int max_rows);

/* Test seam: override the watermark row count (0 restores the default). */
void brd_deriv_debug_set_watermark(uint32_t rows);

/* Test seam: override the byte budget (0 restores BRD_DERIV_BYTES_MAX). */
void brd_deriv_debug_set_byte_budget(uint64_t bytes);

/* Bytes held by the live derivs of the document (see deriv_bytes). */
uint64_t brd_doc_deriv_bytes(const BrdDoc *doc);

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
                      int tab_size, BrdDoc *doc, BrdDeriv *marks,
                      BrdClusterHit *out, uint32_t *out_walked);

/* Nearest verified seed at or before col: checkpoint, then a landmark of
 * the current content version and tab size; (0,0) when neither is usable. */
void brd_deriv_seed(BrdDoc *doc, int row, uint32_t col,
                    uint32_t *out_byte, uint32_t *out_cell);

/* Cell -> byte inside a multi-cell cluster by the click midpoint rule:
 * left edge before the cell midpoint, right edge from it on. */
static inline uint32_t brd_cmap_byte_at(const BrdCmapEntry *e, uint32_t cell)
{
    return 2u * (cell - e->first_cell) < e->cells
        ? e->byte_off : e->byte_off + e->byte_len;
}
