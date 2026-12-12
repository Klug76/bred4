#include "brd_grid.h"
#include "brd_cluster.h"
#include "brd_sesc.h"
#include "brd_oom.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

/*
 * Cluster maps are windowed for long lines: the walk restarts from the
 * previous map's first entry when the new window lies ahead of it, so a
 * scroll step costs O(viewport) and a full rewalk happens only on large
 * jumps. The asymmetric margins (1024 cells back, 256 forward) amortize
 * the expensive backwards case.
 */

#define MAP_BACK_MARGIN 1024u
#define MAP_FWD_MARGIN   256u

static bool g_fail_col_of_cell;

void brd_grid_debug_fail_col_of_cell_once(void)
{
    g_fail_col_of_cell = true;
}

/* The editor thread and the print worker walk these counters; relaxed
 * atomics keep the debug path free of data races. */
typedef struct {
    _Atomic uint64_t cell_of_col_calls;
    _Atomic uint64_t cell_of_col_clusters;
    _Atomic uint64_t cell_of_col_clusters_cold;
    _Atomic uint64_t rebuild_clusters;
    _Atomic uint64_t rebuild_clusters_from_zero;
    _Atomic uint64_t line_cells_walks;
    _Atomic uint64_t line_cells_clusters;
    _Atomic uint64_t snap_calls;
    _Atomic uint64_t snap_clusters;
} AtomicGridWalkStats;

static AtomicGridWalkStats g_walk;

void brd_grid_debug_walk_stats(BrdGridWalkStats *out)
{
    if (!out) return;
    out->cell_of_col_calls = atomic_load_explicit(
        &g_walk.cell_of_col_calls, memory_order_relaxed);
    out->cell_of_col_clusters = atomic_load_explicit(
        &g_walk.cell_of_col_clusters, memory_order_relaxed);
    out->cell_of_col_clusters_cold = atomic_load_explicit(
        &g_walk.cell_of_col_clusters_cold, memory_order_relaxed);
    out->rebuild_clusters = atomic_load_explicit(
        &g_walk.rebuild_clusters, memory_order_relaxed);
    out->rebuild_clusters_from_zero = atomic_load_explicit(
        &g_walk.rebuild_clusters_from_zero, memory_order_relaxed);
    out->line_cells_walks = atomic_load_explicit(
        &g_walk.line_cells_walks, memory_order_relaxed);
    out->line_cells_clusters = atomic_load_explicit(
        &g_walk.line_cells_clusters, memory_order_relaxed);
    out->snap_calls =
        atomic_load_explicit(&g_walk.snap_calls, memory_order_relaxed);
    out->snap_clusters =
        atomic_load_explicit(&g_walk.snap_clusters, memory_order_relaxed);
}

void brd_grid_debug_note_snap(uint32_t calls, uint32_t clusters)
{
    atomic_fetch_add_explicit(&g_walk.snap_calls, calls,
                              memory_order_relaxed);
    atomic_fetch_add_explicit(&g_walk.snap_clusters, clusters,
                              memory_order_relaxed);
}

/* ── landmarks: byte offsets at cell milestones of long lines ───────── */

static void mark_clear(BrdDeriv *d)
{
    d->mark_count = 0;
}

static void mark_seed(BrdDeriv *d, const BrdLineBytes *lb,
                      uint32_t target_cell, uint32_t *off, uint32_t *cell)
{
    /* last mark at or before the target window; keeps a thumb-jump walk
     * within BRD_GRID_MARK_CELLS instead of the whole prefix */
    uint32_t lo = 0, hi = d->mark_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (d->marks[mid].cell <= target_cell) lo = mid + 1;
        else                                   hi = mid;
    }
    /* an edit can turn the byte of a kept mark into a non-boundary */
    while (lo > 0) {
        const BrdGridMark *m = &d->marks[lo - 1];
        if (m->cell <= *cell) break;
        if (brd_deriv_boundary_at(lb, m->byte)) {
            *cell = m->cell;
            *off  = m->byte;
            break;
        }
        lo--;
    }
}

/* ── map build ───────────────────────────────────────────────────────── */

static bool deriv_push(BrdDoc *doc, BrdDeriv *d, const BrdCmapEntry *e)
{
    if (d->count == d->cap) {
        uint32_t cap = d->cap ? d->cap * 2 : 256;
        BrdCmapEntry *p = (BrdCmapEntry *)realloc(d->clusters,
                                                  (size_t)cap * sizeof *p);
        if (!p) {
            brd_oom_report("malloc", "brd_grid.deriv_push",
                           (size_t)cap * sizeof *p, NULL);
            return false;
        }
        doc->deriv_bytes += (uint64_t)(cap - d->cap) * sizeof *p;
        d->clusters = p;
        d->cap      = cap;
    }
    d->clusters[d->count++] = *e;
    return true;
}

static bool push_entry(BrdDoc *doc, BrdDeriv *d, uint32_t off, uint32_t cell,
                       const BrdCluster *c, uint32_t base_cp)
{
    BrdCmapEntry e;
    e.byte_off   = off;
    e.byte_len   = c->byte_len;
    e.first_cell = cell;
    e.cells      = c->cells;
    e.kind       = c->kind;
    e.pad        = 0;
    if (c->kind != BRD_CLUSTER_NORMAL || c->cells != 1 || base_cp >= 0x1100u)
        d->all_simple = false;
    if (!deriv_push(doc, d, &e)) {
        d->tab_size = 0;   /* never matches: force a full rebuild */
        return false;
    }
    return true;
}

static bool rebuild_map(BrdDoc *doc, int row, BrdDeriv *d,
                        uint32_t first, uint32_t span,
                        bool have_seed, uint32_t seed_off, uint32_t seed_cell)
{
    BrdCmapEntry *old      = d->clusters;
    uint32_t      old_count = d->count;
    bool old_usable = old && old_count > 0
        && d->version == doc->content_version
        && d->tab_size == doc->tab_size;
    if (d->version != doc->content_version
        || d->tab_size != doc->tab_size)
        mark_clear(d);   /* landmarks died with the content or tab size */

    BrdLineBytes lb = brd_doc_line_bytes(doc, row);

    uint32_t win_first = first > MAP_BACK_MARGIN ? first - MAP_BACK_MARGIN : 0;
    uint32_t win_last  = first + span + MAP_FWD_MARGIN;

    uint32_t off = 0, cell = 0;
    if (have_seed) {
        off  = seed_off;
        cell = seed_cell;
    } else if (old_usable && old[0].first_cell <= win_first) {
        uint32_t lo = 0, hi = old_count;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            if (old[mid].first_cell <= win_first) lo = mid + 1;
            else                                  hi = mid;
        }
        off  = old[lo - 1].byte_off;
        cell = old[lo - 1].first_cell;
    }
    /* the recorded boundary is a free seed for a window past it */
    uint32_t ck_byte = 0, ck_cell = 0;
    if (!have_seed && brd_deriv_known_cell(doc, row, &ck_byte, &ck_cell)
        && ck_cell <= win_first && ck_cell > cell) {
        off  = ck_byte;
        cell = ck_cell;
    }
    /* landmark seeding: a thumb-jump's walk must not rescan the prefix */
    if (!have_seed && d->mark_count)
        mark_seed(d, &lb, win_first, &off, &cell);
    bool from_zero = off == 0 && cell == 0;
    /* Only a walk that starts at the line origin can build a whole-line
     * map. A short line seeded from a checkpoint/landmark/old window is
     * still a windowed map: marking it whole would let map_covers() skip
     * the missing prefix and make cell_to_byte() read before clusters[0]. */
    bool build_whole = from_zero && lb.len <= BRD_GRID_LINE_LIMIT;
    /* A rebuild from cell 0 keeps the landmarks recorded by earlier
     * walks: they are valid for this content version and tab size (a
     * mismatch cleared them above), and a far window in a sibling pane
     * still needs them — dropping them here made every such window
     * re-walk the prefix. mark_record then skips the cells the kept
     * marks already cover. */

    d->count     = 0;
    d->whole     = false;
    d->all_simple = true;
    d->version   = doc->content_version;
    d->tab_size  = doc->tab_size;

    BrdCluster c;
    while (off < lb.len
           && brd_cluster_next(lb.ptr, lb.len, off, doc->tab_size, cell, &c)) {
        atomic_fetch_add_explicit(&g_walk.rebuild_clusters, 1,
                                  memory_order_relaxed);
        if (from_zero)
            atomic_fetch_add_explicit(&g_walk.rebuild_clusters_from_zero, 1,
                                      memory_order_relaxed);
        brd_deriv_mark_record(doc, d, cell, off);
        uint32_t end_cell = cell + c.cells;
        if (!build_whole && end_cell <= win_first) {
            off  += c.byte_len;
            cell  = end_cell;
            continue;
        }
        uint32_t cp = brd_sesc_cp_at(lb.ptr + off, lb.len - off);
        if (!push_entry(doc, d, off, cell, &c, cp)) return false;
        off  += c.byte_len;
        cell  = end_cell;
        if (!build_whole && cell >= win_last) break;
    }
    if (build_whole
        && (lb.len == 0
            || (off >= lb.len && d->count > 0
                && d->clusters[0].first_cell == 0)))
        d->whole = true;
    return true;
}

static bool map_covers(const BrdDeriv *d, uint32_t first, uint32_t span)
{
    if (d->whole) return true;
    if (d->count == 0) return false;
    const BrdCmapEntry *lo = &d->clusters[0];
    const BrdCmapEntry *hi = &d->clusters[d->count - 1];
    return lo->first_cell <= first
        && (hi->first_cell + hi->cells) >= (first + span);
}

/* A window may extend past the line end; the map only has to reach the
 * window start there. The slice clamps the rest. */
static bool map_reaches(const BrdDeriv *d, uint32_t first)
{
    if (d->whole) return true;
    if (d->count == 0) return false;
    const BrdCmapEntry *lo = &d->clusters[0];
    const BrdCmapEntry *hi = &d->clusters[d->count - 1];
    return lo->first_cell <= first
        && (hi->first_cell + hi->cells) >= first;
}

static BrdDeriv *ensure_map_common(BrdDoc *doc, int row, uint32_t first,
                                   uint32_t span, bool have_seed,
                                   uint32_t seed_cell, uint32_t seed_byte)
{
    if (row < 0 || row >= doc->line_count) return NULL;
    BrdLine *line = brd_doc_line(doc, row);

    if (!line->deriv) {
        line->deriv = brd_deriv_new(doc);
        if (!line->deriv) {
            brd_oom_report("malloc", "brd_grid.ensure_map", sizeof(BrdDeriv), NULL);
            return NULL;
        }
        doc->deriv_count++;
    }
    BrdDeriv *d = line->deriv;

    bool valid = (line->flags & BRD_LF_DERIV_STALE) == 0
        && d->version == doc->content_version
        && d->tab_size == doc->tab_size
        && (d->whole || d->count > 0);
    if (valid && map_covers(d, first, span)) return d;

    if (!rebuild_map(doc, row, d, first, span, have_seed, seed_byte, seed_cell))
        return NULL;
    line->flags &= (uint8_t)~BRD_LF_DERIV_STALE;
    if (!map_reaches(d, first)) return NULL;
    return d;
}

BrdDeriv *brd_grid_ensure_map(BrdDoc *doc, int row, uint32_t first, uint32_t span)
{
    return ensure_map_common(doc, row, first, span, false, 0, 0);
}

BrdDeriv *brd_grid_ensure_map_seeded(BrdDoc *doc, int row, uint32_t first,
                                     uint32_t span, uint32_t seed_cell,
                                     uint32_t seed_byte)
{
    return ensure_map_common(doc, row, first, span, true, seed_cell, seed_byte);
}

BrdDeriv *brd_grid_ensure_map_whole(BrdDoc *doc, int row)
{
    if (brd_doc_line_len(doc, row) > BRD_GRID_LINE_LIMIT) return NULL;
    BrdDeriv *d = brd_grid_ensure_map(doc, row, 0, 0);
    return (d && d->whole) ? d : NULL;
}

/* ── slicing ─────────────────────────────────────────────────────────── */

void brd_grid_slice(const BrdDeriv *d, uint32_t first, uint32_t span,
                    uint32_t margin, uint32_t *out_off, uint32_t *out_len)
{
    *out_off = 0;
    *out_len = 0;
    if (d->count == 0) return;

    uint32_t lo_first = first > margin ? first - margin : 0;
    uint32_t hi_last  = first + span + margin;

    /* first entry whose trailing cell edge passes lo_first */
    uint32_t lo = 0, hi = d->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (d->clusters[mid].first_cell + d->clusters[mid].cells > lo_first)
            hi = mid;
        else
            lo = mid + 1;
    }

    /* last entry whose leading cell edge is before hi_last */
    uint32_t last = lo;
    while (last + 1 < d->count
           && d->clusters[last + 1].first_cell < hi_last)
        last++;
    if (lo >= d->count || d->clusters[lo].first_cell >= hi_last) return;

    *out_off = d->clusters[lo].byte_off;
    *out_len = d->clusters[last].byte_off + d->clusters[last].byte_len
             - *out_off;
}

/* ── whole-line cell accounting ──────────────────────────────────────── */

uint32_t brd_grid_line_cells(BrdDoc *doc, int row)
{
    if (row < 0 || row >= doc->line_count) return 0;
    BrdLine *line = brd_doc_line(doc, row);
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (!(line->flags & BRD_LF_CELLS_STALE)
        && line->cells != BRD_CELLS_UNKNOWN) {
        if (line->deriv && !line->deriv->ck_valid) {
            line->deriv->ck_byte  = lb.len;
            line->deriv->ck_cell  = line->cells;
            line->deriv->ck_valid = true;
        }
        return line->cells;
    }

    uint32_t off = 0, cell = 0;
    BrdCluster c;
    atomic_fetch_add_explicit(&g_walk.line_cells_walks, 1,
                              memory_order_relaxed);
    while (off < lb.len
           && brd_cluster_next(lb.ptr, lb.len, off, doc->tab_size, cell, &c)) {
        atomic_fetch_add_explicit(&g_walk.line_cells_clusters, 1,
                                  memory_order_relaxed);
        off += c.byte_len;
        cell += c.cells;
    }
    brd_cells_publish(doc, row, cell);
    if (line->deriv && !line->deriv->ck_valid) {
        line->deriv->ck_byte  = lb.len;
        line->deriv->ck_cell  = cell;
        line->deriv->ck_valid = true;
    }
    return cell;
}

bool brd_grid_line_cells_bounded(BrdDoc *doc, int row, uint32_t max_clusters,
                                 uint32_t *out_cells)
{
    if (out_cells) *out_cells = 0;
    if (!doc || row < 0 || row >= doc->line_count) return false;

    BrdLine *line = brd_doc_line(doc, row);
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (!(line->flags & BRD_LF_CELLS_STALE)
        && line->cells != BRD_CELLS_UNKNOWN) {
        if (out_cells) *out_cells = line->cells;
        return true;
    }
    if (lb.len <= BRD_GRID_LINE_LIMIT) {
        uint32_t cells = brd_grid_line_cells(doc, row);
        if (out_cells) *out_cells = cells;
        return true;
    }

    uint32_t byte = 0, cell = 0;
    brd_deriv_seed(doc, row, lb.len, &byte, &cell);
    if (byte == 0) return false;   /* no checkpoint/landmark to start from */
    BrdDeriv *map = line->deriv;
    if (map && map->version != doc->content_version) map = NULL;
    BrdClusterHit hit;
    uint32_t walked = 0;
    if (!brd_cluster_walk(&lb, byte, cell, lb.len, max_clusters,
                          doc->tab_size, doc, map, &hit, &walked))
        return false;

    uint32_t total = hit.cell;
    brd_cells_publish(doc, row, total);
    if (line->deriv) {
        line->deriv->ck_byte  = lb.len;
        line->deriv->ck_cell  = total;
        line->deriv->ck_valid = true;
    }
    if (out_cells) *out_cells = total;
    return true;
}

static bool cell_of_col_impl(BrdDoc *doc, int row, uint32_t col,
                             uint32_t budget, uint32_t *out_cell)
{
    /* exact cell coordinate of a byte column for cols outside a
     * windowed map: walk clusters from the nearest landmark at or
     * before col, bounded by the mark spacing; milestones passed on
     * the way are recorded so repeated lookups get cheaper. A col
     * inside a cluster resolves to that cluster's start cell (same
     * contract as the in-slice col_to_x). With a finite `budget` the
     * walk gives up after that many clusters and the whole-line
     * fallback is refused: callers on mega lines then leave the cell
     * scalar stale instead of walking the line from byte 0. */
    atomic_fetch_add_explicit(&g_walk.cell_of_col_calls, 1,
                              memory_order_relaxed);
    *out_cell = 0;
    if (col == 0) return true;
    if (row < 0 || row >= doc->line_count) return true;
    BrdLine *line = brd_doc_line(doc, row);
    if (!line) return true;
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    BrdDeriv *d = line->deriv;
    if (!d && lb.ptr && lb.len > BRD_GRID_LINE_LIMIT)
        d = brd_deriv_ensure(doc, row, lb.len);

    if (!lb.ptr || col >= lb.len) {
        if (d && d->ck_valid && d->ck_byte == lb.len) {
            *out_cell = d->ck_cell;
            return true;
        }
        if (budget != UINT32_MAX) return false;   /* no whole-line walk */
        *out_cell = brd_grid_line_cells(doc, row);
        return true;
    }

    /* landmarks live at their content version; a map that skipped an
     * edit must not seed the walk. The checkpoint is row-local and does
     * not depend on the map version. */
    BrdDeriv *map = d;
    if (map && map->version != doc->content_version) map = NULL;

    uint32_t byte, cell;
    brd_deriv_seed(doc, row, col, &byte, &cell);
    bool from_zero = byte == 0;
    /* no usable seed and a far column: a cold walk on a mega line is
     * exactly the cost the finite budget exists to avoid */
    if (budget != UINT32_MAX && from_zero && col > BRD_GRID_MARK_CELLS)
        return false;

    BrdClusterHit hit;
    uint32_t walked = 0;
    bool ok = brd_cluster_walk(&lb, byte, cell, col, budget, doc->tab_size,
                               doc, map, &hit, &walked);
    atomic_fetch_add_explicit(&g_walk.cell_of_col_clusters, walked,
                              memory_order_relaxed);
    if (from_zero)
        atomic_fetch_add_explicit(&g_walk.cell_of_col_clusters_cold, walked,
                                  memory_order_relaxed);
    if (!ok) return false;
    if (d) {
        d->ck_byte  = hit.byte;
        d->ck_cell  = hit.cell;
        d->ck_valid = true;
    }
    *out_cell = hit.cell;
    return true;
}

uint32_t brd_grid_cell_of_col(BrdDoc *doc, int row, uint32_t col)
{
    uint32_t cell = 0;
    (void)cell_of_col_impl(doc, row, col, UINT32_MAX, &cell);
    return cell;
}

bool brd_grid_cell_of_col_bounded(BrdDoc *doc, int row, uint32_t col,
                                  uint32_t max_clusters, uint32_t *out_cell)
{
    return cell_of_col_impl(doc, row, col, max_clusters, out_cell);
}

/* ── pixel / column math over spans ──────────────────────────────────── */

static uint32_t span_le(const BrdSpan *s, uint32_t count, uint32_t key)
{
    /* index of the last span with byte_off <= key; spans sorted by byte_off */
    uint32_t lo = 0, hi = count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (s[mid].byte_off <= key) lo = mid + 1;
        else                       hi = mid;
    }
    return lo == 0 ? 0 : lo - 1;
}

/* Boundary hits round-trip through float add/sub (origin + left, then
 * minus origin); a hit within this tolerance resolves to the boundary
 * itself instead of the neighboring cluster. */
#define BRD_HIT_EPS 0.01f

uint32_t brd_grid_pixel_to_col(const BrdSpan *spans, uint32_t count,
                               float x, uint32_t line_len)
{
    /* count == 0 means no SPANS: either an empty line (line_len 0) or
     * an empty slice — the line's content lies outside the map window
     * (a goal cell beyond it); either way the answer is the line end */
    if (count == 0) return line_len;
    if (x < spans[0].left) return spans[0].byte_off;
    if (x + BRD_HIT_EPS >= spans[count - 1].left + spans[count - 1].width)
        return line_len;

    uint32_t lo = 0, hi = count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (spans[mid].left <= x + BRD_HIT_EPS) lo = mid + 1;
        else                                    hi = mid;
    }
    const BrdSpan *s = &spans[lo - 1];
    /* nearest edge of the enclosing cluster: a click in the right half
     * puts the caret AFTER the cluster */
    if (x >= s->left + s->width * 0.5f)
        return s->byte_off + s->byte_len;
    return s->byte_off;
}

float brd_grid_col_to_x(const BrdSpan *spans, uint32_t count,
                        uint32_t col, uint32_t line_len)
{
    if (count == 0) return 0.0f;
    if (col >= line_len)
        return spans[count - 1].left + spans[count - 1].width;
    uint32_t i = span_le(spans, count, col);
    return spans[i].left;
}

uint32_t brd_grid_col_step(const BrdSpan *spans, uint32_t count,
                           uint32_t line_len, uint32_t col, int dir)
{
    if (count == 0) return 0;
    if (dir > 0) {
        if (col >= line_len) return line_len;
        uint32_t i = span_le(spans, count, col);
        uint32_t end = spans[i].byte_off + spans[i].byte_len;
        return end > col ? end : col;
    }
    if (col == 0) return 0;
    if (col >= line_len) return spans[count - 1].byte_off;
    uint32_t i = span_le(spans, count, col);
    if (spans[i].byte_off == col)
        return i > 0 ? spans[i - 1].byte_off : 0;
    return spans[i].byte_off;
}

uint32_t brd_grid_char_col(const BrdDeriv *d, uint32_t byte_col)
{
    if (!d || !d->whole) return UINT32_MAX;
    if (d->count == 0) return 0;
    uint32_t lo = 0, hi = d->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (d->clusters[mid].byte_off < byte_col) lo = mid + 1;
        else                                      hi = mid;
    }
    return lo;
}

uint32_t brd_grid_cell_to_byte(const BrdDeriv *d, uint32_t cell)
{
    if (!d || d->count == 0) return cell == 0 ? 0 : UINT32_MAX;
    uint32_t lo = 0, hi = d->count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (d->clusters[mid].first_cell <= cell) lo = mid + 1;
        else                                     hi = mid;
    }
    if (lo == 0) return UINT32_MAX;
    const BrdCmapEntry *e = &d->clusters[lo - 1];
    return cell < e->first_cell + e->cells ? e->byte_off : UINT32_MAX;
}

/* Last map entry whose start cell is <= cell, provided the cell falls
 * inside it. The caller has already range-checked row/cell. */
static const BrdCmapEntry *cmap_entry_at_cell(BrdDoc *doc, int row,
                                              int32_t cell)
{
    if (cell < 0 || row < 0 || row >= doc->line_count) return NULL;
    uint32_t cells = 0;
    if (brd_grid_line_cells_bounded(doc, row, BRD_GRID_MARK_CELLS, &cells)
        && (uint32_t)cell >= cells)
        return NULL;
    BrdDeriv *d = brd_grid_ensure_map(doc, row, (uint32_t)cell, 0);
    if (!d || d->count == 0) return NULL;
    uint32_t lo = 0, hi = d->count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (d->clusters[mid].first_cell <= (uint32_t)cell) lo = mid + 1;
        else                                               hi = mid;
    }
    if (lo == 0) return NULL;
    const BrdCmapEntry *e = &d->clusters[lo - 1];
    if ((uint32_t)cell >= e->first_cell + e->cells) return NULL;
    return e;
}

/* The goal-anchored window may have walked to the line end while the
 * stale count refused: its final entry then proves cells past the end. */
static bool cell_past_line_end(BrdDoc *doc, int row, int32_t cell)
{
    BrdLine *line = brd_doc_line(doc, row);
    BrdDeriv *d = line ? line->deriv : NULL;
    if (!d || d->version != doc->content_version || d->count == 0)
        return false;
    const BrdCmapEntry *last = &d->clusters[d->count - 1];
    if (last->byte_off + last->byte_len != brd_doc_line_len(doc, row))
        return false;
    return (uint32_t)cell >= last->first_cell + last->cells;
}

uint32_t brd_grid_col_of_cell(BrdDoc *doc, int row, int32_t cell)
{
    if (cell <= 0) return 0;
    if (!doc || row < 0 || row >= doc->line_count) return UINT32_MAX;
    if (g_fail_col_of_cell) {
        g_fail_col_of_cell = false;
        return UINT32_MAX;
    }

    /* A stale mega-line count refuses instead of walking the whole line;
     * the goal-anchored window below still resolves the cell. */
    uint32_t cells = 0;
    bool cells_known = brd_grid_line_cells_bounded(doc, row,
                                                   BRD_GRID_MARK_CELLS,
                                                   &cells);
    if (cells_known && (uint32_t)cell >= cells)
        return brd_doc_line_len(doc, row);

    /* anchor the map window at the goal: [cell-1024, cell+256] always
     * covers the (much narrower) cluster containing it */
    const BrdCmapEntry *e = cmap_entry_at_cell(doc, row, cell);
    if (!e) {
        if (cell_past_line_end(doc, row, cell))
            return brd_doc_line_len(doc, row);
        return UINT32_MAX;
    }
    return brd_cmap_byte_at(e, (uint32_t)cell);
}

bool brd_grid_cluster_at_cell(BrdDoc *doc, int row, int32_t cell,
                              BrdGridCluster *out)
{
    if (!out) return false;
    const BrdCmapEntry *e = cmap_entry_at_cell(doc, row, cell);
    if (!e) return false;
    out->byte_off   = e->byte_off;
    out->byte_len   = e->byte_len;
    out->first_cell = e->first_cell;
    out->cells      = e->cells;
    out->kind       = e->kind;
    return true;
}
