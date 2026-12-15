#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "flo_pool.h"
#include "brd_doc.h"
#include "brd_wrap.h"

/*
 * brd_print.h — print pagination snapshot of a document.
 *
 * A snapshot materializes the document's internal bytes into an
 * immutable private clone (brd_doc_clone_internal: a direct copy, no
 * snapshot blob). A layout is a wrap over a snapshot at one print
 * geometry, measured to exact rows for the whole document. Several
 * layouts (relayouts for another paper/printer) share one snapshot, so
 * a print session keeps one clone however many geometries it tries.
 * The clone storage is a private FloPool built from the caller's
 * VMemOps, so a snapshot stays valid after the source document and its
 * pool are gone.
 * Pool-side print callbacks (Paginate/MakePage/MakeDocument) read only
 * the layout and never touch the source BrdDoc, which the UI thread
 * keeps editing freely; a content mismatch is detected on the UI thread
 * by comparing brd_print_content_version with doc->content_version.
 *
 * brd_print_layout_create_snapshot reads the source document, so it must
 * run on the thread that owns it (UI/main today) or otherwise be
 * serialized with edits. brd_print_layout_measure and the use functions
 * may run on any thread, but the clone memoizes (cells, derivs, lex
 * scratch): all use functions of ALL layouts sharing a snapshot must be
 * serialized by the platform (one print lock per session, see
 * docs/notes/design_print_threading_2026-12-01.md). Destruction may run
 * on another thread once the last use function returned; the last
 * snapshot reference frees the clone and its private pool, which has no
 * other users.
 *
 * PORTING RULE: everything under src/core must compile without any
 * platform headers.
 */

typedef struct {
    uint32_t columns;       /* content width in cells; >= 1         */
    uint32_t rows_per_page; /* body rows per page (footer excluded); >= 1 */
    uint32_t tab_size;      /* tab stops in cells; >= 1             */
} BrdPrintGeom;

/* Immutable print style. The core does not read it; it lives here so
 * the print pipeline shares one definition of the user-facing toggles. */
typedef struct {
    bool syntax_colors;     /* default false: plain black ink       */
    bool page_numbers;      /* default true                         */
} BrdPrintStyle;

/* 1-based inclusive page range; painter-side field. */
typedef struct { uint32_t first, last; } BrdPrintPageRange;

typedef struct BrdPrintLayout BrdPrintLayout;   /* wrap over a snapshot */
typedef struct BrdPrintSnapshot BrdPrintSnapshot; /* shared immutable clone */

/* Optional hooks for the measure pass; NULL fields or a NULL struct
 * mean no progress reporting / no cancellation. `cancelled` returning
 * nonzero aborts creation (NULL layout). `ud` is passed back verbatim
 * to both hooks. */
typedef struct {
    void *ud;
    void (*progress)(void *ud, uint64_t rows_done);
    int  (*cancelled)(void *ud);    /* nonzero → abort create     */
} BrdPrintHooks;

/* UI thread: one O(T) copy of the source document's internal text (a
 * direct clone, no blob). Captures content_version and tab_size and
 * attaches the source lexer. The snapshot is immutable after this call;
 * NULL on invalid args or clone failure. The caller owns the returned
 * reference. */
BrdPrintSnapshot *brd_print_layout_create_snapshot(BrdDoc *doc,
                                                   const VMemOps *vmem);

/* Wraps the shared snapshot at the geometry and measures it to exact
 * rows. Any thread (see the clone-serialization contract above); NULL
 * on invalid args, a tab size different from the snapshot's,
 * cancellation, OOM or a latched wrap scan. The layout retains the
 * snapshot. */
BrdPrintLayout *brd_print_layout_measure(BrdPrintSnapshot *snapshot,
                                         const BrdPrintGeom *g,
                                         const BrdPrintHooks *hooks);

BrdPrintSnapshot *brd_print_snapshot_retain(BrdPrintSnapshot *s);
void              brd_print_snapshot_release(BrdPrintSnapshot *s);
/* The clone as a BrdDoc; valid while the caller holds a reference. */
BrdDoc           *brd_print_snapshot_doc(BrdPrintSnapshot *s);
uint32_t          brd_print_snapshot_version(const BrdPrintSnapshot *s);

/* Retained reference to the snapshot a layout measures over. */
BrdPrintSnapshot *brd_print_layout_snapshot(const BrdPrintLayout *l);

/* Convenience: creates a private snapshot and measures it, so the
 * layout owns everything it needs. Same arguments and failure rules as
 * the snapshot + measure pair; a tab size different from the document's
 * is applied to the private snapshot before measuring. */
BrdPrintLayout *brd_print_layout_create(BrdDoc *doc,
                                        const BrdPrintGeom *g,
                                        const BrdPrintHooks *hooks,
                                        const VMemOps *vmem);

void     brd_print_layout_destroy(BrdPrintLayout *l);

/* Document content_version captured at creation time. */
uint32_t brd_print_content_version(const BrdPrintLayout *l);

/* Total wrapped rows; 0 for an empty document (no content bytes). */
uint64_t brd_print_layout_rows(const BrdPrintLayout *l);

/* Pages to print: ceil(rows / rows_per_page), minus trailing pages whose
 * every row is an empty line — a document ending with blank lines does
 * not print blank sheets. A partial last page that holds content stays.
 * 0 rows → 0 pages. */
uint64_t brd_print_page_count(const BrdPrintLayout *l);

/* Resolves a requested 1-based inclusive range against page_count.
 * req == NULL (or req->last == 0) means every page. The result is
 * clamped to [1, page_count]; false when the intersection is empty
 * (including page_count == 0) or an output pointer is NULL. */
bool brd_print_resolve_range(uint64_t page_count,
                             const BrdPrintPageRange *req,
                             uint64_t *first, uint64_t *last);

/* Upper bound of the columns/rows brd_print_geom_fit may report. */
#define BRD_PRINT_FIT_MAX 1000000u

/* Tests: byte budget of the wrap scan inside the layout creates that
 * follow (0 restores the BRD_WRAP_BYTES_MAX default). */
void brd_print_debug_wrap_budget(uint64_t bytes);

/* Page fit in the caller's units (D2D: DIPs, GDI: printer pixels):
 * columns = floor(img_w / cell_w), rows_per_page = floor((img_h - line_h
 * - footer_gap) / line_h) — the footer band line_h + footer_gap stays
 * reserved without page numbers too. Both are clamped to [1,
 * BRD_PRINT_FIT_MAX]; a non-finite quotient or one below a single unit
 * gives 1. tab_size is stored as given. */
BrdPrintGeom brd_print_geom_fit(double img_w, double img_h, double cell_w,
                                double line_h, double footer_gap,
                                uint32_t tab_size);

/* Effective per-side margins inside an imageable rect of img_w x img_h in
 * the caller's units: each margin is clamped to [0, (img_w - cell_w)/2] or
 * [0, (img_h - 2*line_h - footer_gap)/2], so one body row and the footer
 * band always fit without overlapping. Negative, NaN and infinite margins
 * read as 0; unusable inputs (non-finite sizes, non-positive cell or line,
 * negative footer gap) give zero insets. No rounding. */
typedef struct {
    double x, y;
} BrdPrintInsets;

BrdPrintInsets brd_print_margins_fit(double img_w, double img_h,
                                     double cell_w, double line_h,
                                     double footer_gap, double margin_x,
                                     double margin_y);

/* page is 1-based, index < rows_per_page; false past the end (the last
 * page holds only ceil-remainder rows). */
bool     brd_print_row_at(BrdPrintLayout *l, uint64_t page,
                          uint32_t index, BrdWrapRow *out);

/* Geometry captured at creation time (columns/rows_per_page/tab_size). */
BrdPrintGeom brd_print_layout_geom(const BrdPrintLayout *l);

/* Line bytes of the private clone (line-relative, no EOL); {NULL, 0}
 * outside. Painter-side accessor: page rows are built from clone bytes
 * without touching a BrdDoc. */
BrdLineBytes brd_print_layout_line_bytes(const BrdPrintLayout *l, int line);

/* The shared clone as a BrdDoc (syntax spans come from the lexer
 * attached at snapshot creation). Const-after-creation by contract:
 * the platform serializes every use function of layouts sharing the
 * snapshot (see the header comment). */
BrdDoc *brd_print_layout_doc(const BrdPrintLayout *l);
