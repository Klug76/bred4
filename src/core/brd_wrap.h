#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_doc.h"

/*
 * brd_wrap.h — word-wrap layout of one pane.
 *
 * Break positions depend on the pane width in cells, so this state is
 * per view; the document stays font-independent. Rows per line live in
 * 256-line blocks with two-level sums. A line is EXACT once measured and
 * an ESTIMATE (one row) until then: measuring is synchronous for
 * whatever becomes visible, while brd_wrap_scan_step() converts
 * estimates in bounded background steps, so the scrollbar total
 * converges to the honest value instead of stalling the toggle.
 *
 * A wrapped row is a window [start, end) of the line's existing cell
 * axis: tab stops stay absolute to the logical line and the renderer
 * reuses the horizontal slicer. Break points are kept for every
 * multi-row line (cell + byte offset) so scrolling never re-walks a
 * line; the byte offset also drives edit realignment.
 */

typedef struct BrdWrap BrdWrap;

/* Byte budget of one pane's break cache: the background scan stops
 * installing exact layouts at the limit and the lines it did not reach
 * stay one-row estimates. Visible lines are still measured past the
 * budget (a viewport is bounded), so the limit is soft by design. */
#define BRD_WRAP_BYTES_MAX (64u * 1024u * 1024u)

/* One visual row of a line. */
typedef struct {
    int      line;
    uint32_t row;         /* 0-based index inside the line */
    uint32_t start_cell;  /* inclusive */
    uint32_t end_cell;    /* exclusive */
    uint32_t start_byte;  /* byte offset of the row's first cluster */
    uint32_t end_byte;    /* exclusive; line length on the last row */
} BrdWrapRow;

/* Disambiguates a caret that sits exactly on a break point: the row
 * above (the wrap point as its end) or the row below. */
typedef enum {
    BRD_WRAP_AFFINITY_START = 0,
    BRD_WRAP_AFFINITY_END   = 1,
} BrdWrapAffinity;

BrdWrap *brd_wrap_create(void);
void     brd_wrap_destroy(BrdWrap *w);

/* New document shape: every line is an estimate of one row. */
bool brd_wrap_reset(BrdWrap *w, int line_count);

/* The pane width changed: every line becomes an estimate and the total
 * drops to line_count until lines are re-measured. Width is clamped
 * to >= 1. */
bool brd_wrap_set_width(BrdWrap *w, int line_count, uint32_t width_cells);

/* The document's tab stop width changed: a mismatch drops every break and
 * makes every line an estimate. */
bool brd_wrap_set_tab_size(BrdWrap *w, int line_count, int tab_size);

uint32_t brd_wrap_width(const BrdWrap *w);
int      brd_wrap_tab_size(const BrdWrap *w);
uint64_t brd_wrap_total_rows(const BrdWrap *w);
int      brd_wrap_line_count(const BrdWrap *w);
/* Budgeted bytes held by the layout: break lists (headers + points) plus
 * the scratch walk buffer. The fixed block/Fenwick arrays are not part of
 * it — without them no layout exists. */
uint64_t brd_wrap_bytes(const BrdWrap *w);
/* True while the scan is latched over the byte budget: some rows are
 * still estimates and the row totals are not exact. */
bool     brd_wrap_scan_blocked(const BrdWrap *w);
/* Document version the breaks were last synced at. A layout kept while
 * wrap is off is stale once the document changes; the platform compares
 * this with doc->content_version before reusing it. */
uint32_t brd_wrap_content_version(const BrdWrap *w);
void     brd_wrap_note_version(BrdWrap *w, uint32_t version);

/* Rows of a line as currently known (an estimate reads as 1). */
uint32_t brd_wrap_line_rows(const BrdWrap *w, int line);
bool     brd_wrap_line_exact(const BrdWrap *w, int line);

/* Measure a line exactly when it is still an estimate. False on
 * allocation failure (the line stays an estimate). Also fills the
 * line's lazy cell scalar. */
bool brd_wrap_ensure_line(BrdWrap *w, BrdDoc *doc, int line);

/* Visual row index of the line's first row, from the stored sums. */
uint64_t brd_wrap_line_first_row(const BrdWrap *w, int line);

/* Map a visual row to its line and row geometry; measures the target
 * line when needed. Out-of-range rows clamp to the first/last row. */
bool brd_wrap_visual_to_row(BrdWrap *w, BrdDoc *doc, int64_t vrow,
                            BrdWrapRow *out);

/* Visual row of (line, cell); the cell clamps to the line. */
uint64_t brd_wrap_cell_to_visual(BrdWrap *w, BrdDoc *doc, int line,
                                uint32_t cell, BrdWrapAffinity affinity);

/* Row index inside the line for a cell (same affinity rule). */
uint32_t brd_wrap_row_of_cell(BrdWrap *w, BrdDoc *doc, int line,
                             uint32_t cell, BrdWrapAffinity affinity);

/* Byte column -> cell coordinate through the stored break points: the row
 * start is a binary search, the rest is a walk inside that row only.
 * Same contract as brd_grid_cell_of_col (a byte inside a cluster resolves
 * to the cluster's first cell). False when the line has no exact layout
 * (still an estimate, or a single row without break points) — the caller
 * then falls back to the grid map. */
bool brd_wrap_byte_cell(BrdWrap *w, BrdDoc *doc, int line, uint32_t byte,
                        uint32_t *out_cell);

/* Cell coordinate -> byte column through the break points (same fallback
 * contract); a cell inside a multi-cell cluster resolves by the same
 * midpoint rule as brd_grid_col_of_cell. */
bool brd_wrap_cell_col(BrdWrap *w, BrdDoc *doc, int line, uint32_t cell,
                       uint32_t *out_byte);

/* Byte column -> the start of the cluster containing it, with that
 * cluster's first cell (same contract as brd_doc_snap_col). False when
 * the line has no exact layout; the caller then snaps through the grid. */
bool brd_wrap_snap_byte(BrdWrap *w, BrdDoc *doc, int line, uint32_t byte,
                        uint32_t *out_byte, uint32_t *out_cell);

/* A line was edited: `edit_cell` is the cell coordinate (in the new cell
 * space) where the changed region starts, bytes [edit_byte,
 * edit_byte + old_len) were replaced by new_len bytes. The breaks are
 * recomputed from the earliest row whose width-sized scan window still
 * reaches `edit_cell` (a row chooses among the breaks that fit, so an
 * edit can move the break of rows above the edit row) and stop as soon
 * as the result realigns with the old breaks (same content position,
 * same cell shift; tab stops allow any shift, otherwise a multiple of
 * the tab width). The line stays an estimate if it was one. */
void brd_wrap_line_edited(BrdWrap *w, BrdDoc *doc, int line,
                          uint32_t edit_cell, uint32_t edit_byte,
                          uint32_t old_len, uint32_t new_len);

/* A line's breaks are no longer known (split/merge/range surgery):
 * it becomes an estimate and is measured again when it becomes visible
 * or when the background scan reaches it. */
void brd_wrap_line_invalidate(BrdWrap *w, int line);

/* Structural edits: new lines are estimates. */
bool brd_wrap_lines_inserted(BrdWrap *w, int at, int count);
bool brd_wrap_lines_removed(BrdWrap *w, int at, int count);

/* `line` was cut at `split_byte` and the tail became `line + 1`. The
 * rows above the cut cannot change and the tail realigns into the
 * shifted old breaks, so both parts stay exact; only when the line (or
 * a part of it) is an estimate do the parts become estimates. */
bool brd_wrap_line_split(BrdWrap *w, BrdDoc *doc, int line,
                         uint32_t split_byte);

/* `line + 1` was folded into `line` at `join_byte` (the old line end):
 * the join row's tail re-measures and realigns into the shifted old
 * breaks of the absorbed line. */
bool brd_wrap_line_merge(BrdWrap *w, BrdDoc *doc, int line,
                         uint32_t join_byte);

/* Background refinement of estimates. Processes at most `lines_cap` lines
 * and at most `clusters_cap` clusters (0 = no in-line limit) from the scan
 * cursor, so a megabyte line is measured across several calls instead of
 * blocking one timer tick. A partially measured line stays an estimate; a
 * later brd_wrap_ensure_line() on it cancels the pending walk and measures
 * it synchronously. A line whose break list would cross the byte budget is
 * not installed and latches the scan off (see BRD_WRAP_BYTES_MAX); the
 * latch clears on a step where the bytes fit again. *done is set when a
 * full pass finished or when the budget blocks further progress. */
bool brd_wrap_scan_step(BrdWrap *w, BrdDoc *doc, uint32_t lines_cap,
                        uint32_t clusters_cap, bool *done);

/* ── debug seams ─────────────────────────────────────────────────────── */

/* Cumulative walk cost; the platform logs per-operation deltas under
 * BRED4_PROFILE. `walks` counts every wrap_walk (measures, resyncs,
 * split/merge), not only the full-line measures. */
typedef struct {
    uint64_t walks;
    uint64_t walk_clusters;
    uint64_t ensure_line_measures;
    uint64_t tab_probe_bytes;
    uint64_t scan_probes;
} BrdWrapWalkStats;

void brd_wrap_debug_walk_stats(BrdWrapWalkStats *out);

/* Test seam: override the byte budget of this pane (0 restores the
 * default). Latched scans re-check it on their next step. */
void brd_wrap_debug_set_byte_budget(BrdWrap *w, uint64_t bytes);

/* Test seam: make the next brd_wrap_line_edited fail at `stage`
 * (1 = walk, 2 = compose, 3 = install) and then disarm. */
void brd_wrap_debug_fail_edit(int stage);
