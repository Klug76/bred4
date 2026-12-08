#include "brd_print.h"
#include "brd_snapshot.h"
#include "brd_file.h"
#include "lex/brd_lex.h"
#include <math.h>
#include <stdlib.h>

/*
 * brd_print.c — print pagination snapshot (see brd_print.h).
 *
 * The layout materializes the document into a private clone
 * (brd_doc_snapshot → brd_doc_from_snapshot) and wraps around it at the
 * print geometry, so pool-side print callbacks never touch the editing
 * document. Measure runs as bounded brd_wrap_scan_step calls with the
 * caller's cancel/progress hooks between steps; mega-lines are chunked
 * by the cluster cap. brd_wrap_scan_step returning false is an
 * out-of-memory signal: creation fails and everything is released.
 *
 * The clone's BrdLine array lives in a private FloPool created here from
 * the caller's VMemOps: the layout stays valid after the source document
 * and its own pool are destroyed, and the pool can be released on any
 * thread (no other user).
 *
 * Cleanup order note: brd_doc_close frees the BrdDoc struct itself, so
 * the clone's BrdFile pointer must be taken BEFORE doc_close and the
 * file closed after (brd_doc_close never touches doc->file).
 */

/* Measure-step caps: lines per step bounds the per-call cost, the
 * cluster cap splits mega-lines so cancel/progress fire between
 * chunks. Internal to the core; the platform only sees the hooks. */
#define BRD_PRINT_LINES_CAP    256u
#define BRD_PRINT_CLUSTERS_CAP 65536u

static uint64_t g_debug_wrap_budget;   /* tests, see brd_print.h */

void brd_print_debug_wrap_budget(uint64_t bytes)
{
    g_debug_wrap_budget = bytes;
}

struct BrdPrintLayout {
    BrdDoc  *clone;      /* owned snapshot clone                 */
    BrdFile *clone_file; /* owned by the layout: brd_doc_close does
                          * not free doc->file                   */
    BrdWrap *wrap;       /* measured over the clone              */
    FloPool *own_pool;   /* clone storage; destroyed last        */
    BrdPrintGeom geom;   /* captured at creation                 */
    uint32_t content_version; /* source version at creation time */
    uint64_t rows;       /* total wrapped rows; 0 when empty     */
    uint64_t pages;      /* printable pages after the empty tail  */
    uint32_t rows_per_page;
};

static void create_cleanup(BrdWrap *w, BrdDoc *clone, FloPool *own_pool)
{
    BrdFile *file = clone->file;   /* read before doc_close frees it */
    brd_wrap_destroy(w);
    brd_doc_close(clone);
    brd_file_close(file);
    flo_pool_destroy(own_pool);
}

BrdPrintLayout *brd_print_layout_create(BrdDoc *doc,
                                        const BrdPrintGeom *g,
                                        const BrdPrintHooks *hooks,
                                        const VMemOps *vmem)
{
    if (!doc || !g || !vmem || !g->columns || !g->rows_per_page
        || !g->tab_size)
        return NULL;

    size_t blob_len = 0;
    uint8_t *blob = brd_doc_snapshot(doc, &blob_len);
    if (!blob)
        return NULL;

    /* The clone's only pool consumer is the BrdLine array (history is
     * empty, gaps/derivs need edits, lex lives on malloc); the extra
     * megabytes cover block headers and page rounding. */
    const size_t reserved = brd_doc_line_array_bytes(doc->line_count);
    const size_t pool_mb = reserved / (1024u * 1024u) + 2u;
    FloPool *own_pool = flo_pool_create(pool_mb, vmem);
    if (!own_pool) {
        free(blob);
        return NULL;
    }
    BrdDoc *clone = brd_doc_from_snapshot(blob, blob_len, own_pool);
    free(blob);
    if (!clone) {
        flo_pool_destroy(own_pool);
        return NULL;
    }
    if (clone->line_count < 1) {   /* cannot happen: snapshot requires it */
        create_cleanup(NULL, clone, own_pool);
        return NULL;
    }

    /* Relayouts build from this clone, so it must carry the source
     * version; brd_doc_from_snapshot starts at 0. */
    clone->content_version = doc->content_version;

    brd_doc_set_tab_size(clone, (int)g->tab_size);

    void *ud = hooks ? hooks->ud : NULL;

    BrdWrap *w = brd_wrap_create();
    const int lc = clone->line_count;
    if (!w || !brd_wrap_reset(w, lc)
        || !brd_wrap_set_width(w, lc, g->columns)
        || !brd_wrap_set_tab_size(w, lc, g->tab_size)) {
        create_cleanup(w, clone, own_pool);
        return NULL;
    }
    if (g_debug_wrap_budget)
        brd_wrap_debug_set_byte_budget(w, g_debug_wrap_budget);

    /* Empty document rule: the sum of non-EOL line bytes decides. The
     * doc's text_bytes cache counts EOLs too, so "\n" would look
     * non-empty. */
    uint64_t content_bytes = 0;
    for (int i = 0; i < lc; ++i)
        content_bytes += brd_doc_line_len(clone, i);

    uint64_t rows = 0;
    if (content_bytes > 0) {
        bool done = false;
        while (!done) {
            if (hooks && hooks->cancelled
                && hooks->cancelled(ud) != 0) {
                create_cleanup(w, clone, own_pool);
                return NULL;
            }
            if (!brd_wrap_scan_step(w, clone, BRD_PRINT_LINES_CAP,
                                    BRD_PRINT_CLUSTERS_CAP, &done)) {
                create_cleanup(w, clone, own_pool);
                return NULL;
            }
            if (hooks && hooks->progress)
                hooks->progress(ud, brd_wrap_total_rows(w));
        }
        if (brd_wrap_scan_blocked(w)) {
            /* Latched over the byte budget: estimates count as one row
             * and the pagination would silently print the wrong pages. */
            create_cleanup(w, clone, own_pool);
            return NULL;
        }
        rows = brd_wrap_total_rows(w);
    }

    /* Empty tail pages: a document ending with blank lines must not print
     * blank sheets. An empty line is exactly one visual row, so the
     * trailing empty rows are counted on the clone's lines directly (no
     * wrap walk). A partial last page that already holds content stays. */
    uint64_t pages = rows
        ? (rows + g->rows_per_page - 1) / g->rows_per_page : 0;
    if (pages) {
        uint64_t empty_tail = 0;
        for (int i = clone->line_count - 1; i >= 0; --i) {
            if (brd_doc_line_len(clone, i) != 0)
                break;
            empty_tail++;
        }
        const uint64_t last_page_rows = rows % g->rows_per_page
            ? rows % g->rows_per_page : g->rows_per_page;
        if (empty_tail >= last_page_rows)
            pages -= 1 + (empty_tail - last_page_rows) / g->rows_per_page;
    }

    BrdPrintLayout *l = (BrdPrintLayout *)calloc(1, sizeof *l);
    if (!l) {
        create_cleanup(w, clone, own_pool);
        return NULL;
    }
    l->clone          = clone;
    l->clone_file     = clone->file;
    l->wrap           = w;
    l->own_pool       = own_pool;
    l->geom           = *g;
    l->content_version = doc->content_version;
    l->rows           = rows;
    l->pages          = pages;
    l->rows_per_page  = g->rows_per_page;
    /* Best-effort syntax: the clone gets the source language's lexer and
     * the platform reads spans through brd_print_layout_doc(). Without a
     * table (or above the doc cap) pages print unstyled ink, same as the
     * screen with highlighting off. brd_doc_close frees the lexer. */
    (void)brd_lex_attach_ex(clone, brd_lex_lang(doc));
    return l;
}

void brd_print_layout_destroy(BrdPrintLayout *l)
{
    if (!l)
        return;
    brd_wrap_destroy(l->wrap);
    brd_file_close(l->clone_file);
    brd_doc_close(l->clone);
    flo_pool_destroy(l->own_pool);
    free(l);
}

uint32_t brd_print_content_version(const BrdPrintLayout *l)
{
    return l ? l->content_version : 0;
}

uint64_t brd_print_layout_rows(const BrdPrintLayout *l)
{
    return l ? l->rows : 0;
}

uint64_t brd_print_page_count(const BrdPrintLayout *l)
{
    return l ? l->pages : 0;
}

bool brd_print_resolve_range(uint64_t page_count,
                             const BrdPrintPageRange *req,
                             uint64_t *first, uint64_t *last)
{
    if (!first || !last) return false;
    *first = 0;
    *last = 0;
    if (page_count == 0) return false;
    if (!req || req->last == 0) {
        *first = 1;
        *last = page_count;
        return true;
    }
    uint64_t f = req->first < 1 ? 1 : req->first;
    uint64_t l = req->last > page_count ? page_count : req->last;
    if (f > page_count || l < f) return false;
    *first = f;
    *last = l;
    return true;
}

static uint32_t fit_cells(double span, double unit)
{
    const double q = span / unit;
    if (!isfinite(q) || q < 1.0)
        return 1;
    return q > (double)BRD_PRINT_FIT_MAX ? BRD_PRINT_FIT_MAX : (uint32_t)q;
}

BrdPrintGeom brd_print_geom_fit(double img_w, double img_h, double cell_w,
                                double line_h, double footer_gap,
                                uint32_t tab_size)
{
    BrdPrintGeom g;
    g.columns = fit_cells(img_w, cell_w);
    g.rows_per_page = fit_cells(img_h - line_h - footer_gap, line_h);
    g.tab_size = tab_size;
    return g;
}

bool brd_print_row_at(BrdPrintLayout *l, uint64_t page,
                      uint32_t index, BrdWrapRow *out)
{
    if (!l || !out || page == 0 || index >= l->rows_per_page)
        return false;
    const uint64_t page_count = brd_print_page_count(l);
    if (page > page_count)
        return false;
    const uint64_t vrow = (page - 1) * (uint64_t)l->rows_per_page + index;
    if (vrow >= l->rows)
        return false;   /* the last page is partial: no clamping */
    return brd_wrap_visual_to_row(l->wrap, l->clone, (int64_t)vrow, out);
}

BrdPrintGeom brd_print_layout_geom(const BrdPrintLayout *l)
{
    BrdPrintGeom none = { 0, 0, 0 };
    return l ? l->geom : none;
}

BrdLineBytes brd_print_layout_line_bytes(const BrdPrintLayout *l, int line)
{
    BrdLineBytes none = { NULL, 0 };
    if (!l || !l->clone || line < 0 || line >= l->clone->line_count)
        return none;
    return brd_doc_line_bytes(l->clone, line);
}

BrdDoc *brd_print_layout_doc(const BrdPrintLayout *l)
{
    return l ? l->clone : NULL;
}
