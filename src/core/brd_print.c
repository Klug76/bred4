#include "brd_print.h"
#include "brd_snapshot.h"
#include "brd_file.h"
#include "lex/brd_lex.h"
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>

/*
 * brd_print.c — print pagination snapshot (see brd_print.h).
 *
 * A snapshot materializes the document into an immutable clone
 * (brd_doc_clone_internal — one direct copy, no snapshot blob). A layout
 * is a BrdWrap measured over that clone at one geometry, so relayouts
 * share the clone and pool-side callbacks never touch the editing
 * document. Measure runs as bounded brd_wrap_scan_step calls with the
 * caller's cancel/progress hooks between steps; mega-lines are chunked
 * by the cluster cap. brd_wrap_scan_step returning false is an
 * out-of-memory signal: the measure fails and its wrap is released.
 *
 * The clone's BrdLine array lives in a private FloPool created from the
 * caller's VMemOps: the snapshot stays valid after the source document
 * and its own pool are destroyed. The snapshot is reference counted;
 * the last release (any thread, all layouts already gone) frees the
 * clone, its file and the pool.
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

struct BrdPrintSnapshot {
    BrdDoc  *clone;      /* immutable direct clone of the source    */
    BrdFile *file;       /* clone->file: brd_doc_close does not free it */
    FloPool *pool;       /* clone line array; destroyed last        */
    uint32_t version;    /* source content_version at creation      */
    uint32_t tab_size;   /* clone tab size (one per snapshot)       */
    _Atomic uint32_t refs;
};

struct BrdPrintLayout {
    BrdPrintSnapshot *snap;  /* retained reference                  */
    BrdWrap *wrap;           /* measured over the snapshot clone    */
    BrdPrintGeom geom;       /* captured at creation                */
    uint64_t rows;           /* total wrapped rows; 0 when empty    */
    uint64_t pages;          /* printable pages after the empty tail */
    uint32_t rows_per_page;
};

static void snapshot_destroy(BrdPrintSnapshot *s)
{
    if (!s) return;
    brd_doc_close(s->clone);   /* the file is separate, see above */
    brd_file_close(s->file);
    flo_pool_destroy(s->pool);
    free(s);
}

BrdPrintSnapshot *brd_print_snapshot_retain(BrdPrintSnapshot *s)
{
    if (s)
        atomic_fetch_add_explicit(&s->refs, 1, memory_order_relaxed);
    return s;
}

void brd_print_snapshot_release(BrdPrintSnapshot *s)
{
    if (!s) return;
    if (atomic_fetch_sub_explicit(&s->refs, 1, memory_order_acq_rel) == 1)
        snapshot_destroy(s);
}

BrdPrintSnapshot *brd_print_layout_create_snapshot(BrdDoc *doc,
                                                   const VMemOps *vmem)
{
    if (!doc || !vmem || doc->line_count < 1)
        return NULL;

    /* The clone's only pool consumer is the BrdLine array (history is
     * empty, gaps/derivs need edits, lex lives on malloc); the extra
     * megabytes cover block headers and page rounding. */
    const size_t reserved = brd_doc_line_array_bytes(doc->line_count);
    const size_t pool_mb = reserved / (1024u * 1024u) + 2u;
    FloPool *pool = flo_pool_create(pool_mb, vmem);
    if (!pool)
        return NULL;
    BrdDoc *clone = brd_doc_clone_internal(doc, pool);
    if (!clone) {
        flo_pool_destroy(pool);
        return NULL;
    }
    BrdPrintSnapshot *s = (BrdPrintSnapshot *)calloc(1, sizeof *s);
    if (!s) {
        BrdFile *file = clone->file;   /* before doc_close frees it */
        brd_doc_close(clone);
        brd_file_close(file);
        flo_pool_destroy(pool);
        return NULL;
    }
    s->clone = clone;
    s->file = clone->file;
    s->pool = pool;
    s->version = doc->content_version;
    s->tab_size = clone->tab_size > 0 ? (uint32_t)clone->tab_size : 4u;
    atomic_init(&s->refs, 1);
    /* Best-effort syntax: the shared clone gets the source language's
     * lexer and every layout reads spans through brd_print_layout_doc().
     * Without a table (or above the doc cap) pages print unstyled ink,
     * same as the screen with highlighting off. */
    (void)brd_lex_attach_ex(clone, brd_lex_lang(doc));
    return s;
}

BrdDoc *brd_print_snapshot_doc(BrdPrintSnapshot *s)
{
    return s ? s->clone : NULL;
}

uint32_t brd_print_snapshot_version(const BrdPrintSnapshot *s)
{
    return s ? s->version : 0;
}

BrdPrintLayout *brd_print_layout_measure(BrdPrintSnapshot *snapshot,
                                         const BrdPrintGeom *g,
                                         const BrdPrintHooks *hooks)
{
    if (!snapshot || !snapshot->clone || !g || !g->columns
        || !g->rows_per_page || !g->tab_size)
        return NULL;
    /* Cells, derivs and lex scratch of the shared clone are keyed on one
     * tab size; a layout cannot re-tabulate it. Out-of-range geometry is
     * clamped before the comparison so it cannot reach the wrap. */
    BrdPrintGeom cg = *g;
    if (cg.tab_size > BRD_INDENT_TAB_SIZE_MAX)
        cg.tab_size = BRD_INDENT_TAB_SIZE_MAX;
    if (cg.tab_size != snapshot->tab_size)
        return NULL;

    BrdDoc *clone = snapshot->clone;
    void *ud = hooks ? hooks->ud : NULL;

    BrdWrap *w = brd_wrap_create();
    const int lc = clone->line_count;
    if (!w || !brd_wrap_reset(w, lc)
        || !brd_wrap_set_width(w, lc, cg.columns)
        || !brd_wrap_set_tab_size(w, lc, (int)cg.tab_size)) {
        brd_wrap_destroy(w);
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
                brd_wrap_destroy(w);
                return NULL;
            }
            if (!brd_wrap_scan_step(w, clone, BRD_PRINT_LINES_CAP,
                                    BRD_PRINT_CLUSTERS_CAP, &done)) {
                brd_wrap_destroy(w);
                return NULL;
            }
            if (hooks && hooks->progress)
                hooks->progress(ud, brd_wrap_total_rows(w));
        }
        if (brd_wrap_scan_blocked(w)) {
            /* Latched over the byte budget: estimates count as one row
             * and the pagination would silently print the wrong pages. */
            brd_wrap_destroy(w);
            return NULL;
        }
        rows = brd_wrap_total_rows(w);
    }

    /* Empty tail pages: a document ending with blank lines must not print
     * blank sheets. An empty line is exactly one visual row, so the
     * trailing empty rows are counted on the clone's lines directly (no
     * wrap walk). A partial last page that already holds content stays. */
    uint64_t pages = rows
        ? (rows + cg.rows_per_page - 1) / cg.rows_per_page : 0;
    if (pages) {
        uint64_t empty_tail = 0;
        for (int i = clone->line_count - 1; i >= 0; --i) {
            if (brd_doc_line_len(clone, i) != 0)
                break;
            empty_tail++;
        }
        const uint64_t last_page_rows = rows % cg.rows_per_page
            ? rows % cg.rows_per_page : cg.rows_per_page;
        if (empty_tail >= last_page_rows)
            pages -= 1 + (empty_tail - last_page_rows) / cg.rows_per_page;
    }

    BrdPrintLayout *l = (BrdPrintLayout *)calloc(1, sizeof *l);
    if (!l) {
        brd_wrap_destroy(w);
        return NULL;
    }
    l->snap          = brd_print_snapshot_retain(snapshot);
    l->wrap          = w;
    l->geom          = cg;
    l->rows          = rows;
    l->pages         = pages;
    l->rows_per_page = cg.rows_per_page;
    return l;
}

BrdPrintLayout *brd_print_layout_create(BrdDoc *doc,
                                        const BrdPrintGeom *g,
                                        const BrdPrintHooks *hooks,
                                        const VMemOps *vmem)
{
    if (!doc || !g || !vmem || !g->columns || !g->rows_per_page
        || !g->tab_size || doc->line_count < 1)
        return NULL;
    BrdPrintGeom cg = *g;
    if (cg.tab_size > BRD_INDENT_TAB_SIZE_MAX)
        cg.tab_size = BRD_INDENT_TAB_SIZE_MAX;
    BrdPrintSnapshot *snap = brd_print_layout_create_snapshot(doc, vmem);
    if (!snap)
        return NULL;
    /* The snapshot is private here (one reference): honor a geometry tab
     * different from the document's, as the old API always did. */
    if (cg.tab_size != snap->tab_size) {
        brd_doc_set_tab_size(snap->clone, (int)cg.tab_size);
        snap->tab_size = cg.tab_size;
    }
    BrdPrintLayout *l = brd_print_layout_measure(snap, &cg, hooks);
    brd_print_snapshot_release(snap);
    return l;
}

void brd_print_layout_destroy(BrdPrintLayout *l)
{
    if (!l)
        return;
    brd_wrap_destroy(l->wrap);
    brd_print_snapshot_release(l->snap);
    free(l);
}

uint32_t brd_print_content_version(const BrdPrintLayout *l)
{
    return l && l->snap ? l->snap->version : 0;
}

BrdPrintSnapshot *brd_print_layout_snapshot(const BrdPrintLayout *l)
{
    return l ? brd_print_snapshot_retain(l->snap) : NULL;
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

BrdPrintInsets brd_print_margins_fit(double img_w, double img_h,
                                     double cell_w, double line_h,
                                     double footer_gap, double margin_x,
                                     double margin_y)
{
    BrdPrintInsets insets = { 0.0, 0.0 };
    if (!isfinite(img_w) || !isfinite(img_h) || !isfinite(cell_w)
        || !isfinite(line_h) || !isfinite(footer_gap) || cell_w <= 0.0
        || line_h <= 0.0 || footer_gap < 0.0)
        return insets;
    if (isfinite(margin_x) && margin_x > 0.0) {
        const double bound = (img_w - cell_w) / 2.0;
        insets.x = margin_x < bound ? margin_x : bound;
        if (insets.x < 0.0) insets.x = 0.0;
    }
    if (isfinite(margin_y) && margin_y > 0.0) {
        const double bound = (img_h - 2.0 * line_h - footer_gap) / 2.0;
        insets.y = margin_y < bound ? margin_y : bound;
        if (insets.y < 0.0) insets.y = 0.0;
    }
    return insets;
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
    return brd_wrap_visual_to_row(l->wrap, l->snap->clone, (int64_t)vrow,
                                  out);
}

BrdPrintGeom brd_print_layout_geom(const BrdPrintLayout *l)
{
    BrdPrintGeom none = { 0, 0, 0 };
    return l ? l->geom : none;
}

BrdLineBytes brd_print_layout_line_bytes(const BrdPrintLayout *l, int line)
{
    BrdLineBytes none = { NULL, 0 };
    if (!l || !l->snap || !l->snap->clone)
        return none;
    BrdDoc *clone = l->snap->clone;
    if (line < 0 || line >= clone->line_count)
        return none;
    return brd_doc_line_bytes(clone, line);
}

BrdDoc *brd_print_layout_doc(const BrdPrintLayout *l)
{
    return l && l->snap ? l->snap->clone : NULL;
}
