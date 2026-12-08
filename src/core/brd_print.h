#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "flo_pool.h"
#include "brd_doc.h"
#include "brd_wrap.h"

/*
 * brd_print.h — print pagination snapshot of a document.
 *
 * The layout owns a private clone of the document's internal bytes
 * (brd_doc_clone_internal: a direct copy, no snapshot blob) plus a wrap
 * layout over that clone, measured to exact rows for the whole document.
 * The clone storage is a private FloPool built from the caller's VMemOps,
 * so the snapshot stays valid after the source document and its pool are
 * gone.
 * Pool-side print callbacks (Paginate/MakePage/MakeDocument) read only
 * the layout and never touch the source BrdDoc, which the UI thread
 * keeps editing freely; a content mismatch is detected on the UI thread
 * by comparing brd_print_content_version with doc->content_version.
 *
 * brd_print_layout_create reads the source document, so it must run on
 * the thread that owns it (UI/main today) or otherwise be serialized
 * with edits. Destruction may run on another thread once the last use
 * function returned: the private pool has no other users.
 *
 * Use functions (page/row counts, page spans, row clusters) are const
 * after creation and must be called by one thread at a time; the
 * platform serializes print work and runs them on its print worker (see
 * docs/notes/design_print_threading_2026-12-01.md). Page spans scan the
 * private clone with the lexer; the process-wide grammar cache is
 * thread-safe, so the worker may lex while the UI lexes its documents.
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
    bool monochrome;        /* default true                         */
    bool page_numbers;      /* default true                         */
} BrdPrintStyle;

/* 1-based inclusive page range; painter-side field. */
typedef struct { uint32_t first, last; } BrdPrintPageRange;

typedef struct BrdPrintLayout BrdPrintLayout; /* owns clone + wrap  */

/* Optional hooks for the measure pass; NULL fields or a NULL struct
 * mean no progress reporting / no cancellation. `cancelled` returning
 * nonzero aborts creation (NULL layout). `ud` is passed back verbatim
 * to both hooks. */
typedef struct {
    void *ud;
    void (*progress)(void *ud, uint64_t rows_done);
    int  (*cancelled)(void *ud);    /* nonzero → abort create     */
} BrdPrintHooks;

/* Measures the whole document to exact rows before returning; NULL on
 * invalid args, clone failure, cancellation or measure failure. The
 * layout never touches the source document afterwards. vmem supplies
 * the platform VM primitives for the clone's private FloPool (core
 * flo_pool.h); it must not be NULL. */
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

/* The private clone as a BrdDoc (syntax spans come from a lexer attached
 * to it). The clone is const-after-creation by contract: pool callbacks
 * serialize through the platform, one thread at a time (see the layout
 * comment). */
BrdDoc *brd_print_layout_doc(const BrdPrintLayout *l);
