#include "brd_wrap.h"
#include "brd_cluster.h"
#include "brd_grid.h"
#include "brd_oom.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

/*
 * Row accounting: 256-line blocks in a flat array; two Fenwick trees
 * (row sums and line counts) give O(log n) visual<->logical searches and
 * O(log n) updates. A per-line value stores rows-1; WRAP_EST marks a
 * line whose shape is still unknown (it counts as one row).
 *
 * Breaks of a multi-row line: points {cell, byte} where point i is the
 * start of row i, point count = rows + 1. Storing BOTH coordinates makes
 * edit realignment exact: a recomputed point is identical to an old one
 * only when the byte position and the cell position both match, and from
 * there the remaining text wraps identically.
 */

#define WRAP_BLOCK_LINES 256u
#define WRAP_EST          UINT32_MAX

/* The editor thread and the print worker walk these counters; relaxed
 * atomics keep the debug path free of data races. */
typedef struct {
    _Atomic uint64_t walks;
    _Atomic uint64_t walk_clusters;
    _Atomic uint64_t ensure_line_measures;
    _Atomic uint64_t tab_probe_bytes;
    _Atomic uint64_t scan_probes;
} AtomicWrapWalkStats;

static AtomicWrapWalkStats g_walk;
static int g_fail_edit_stage;   /* tests, see brd_wrap.h */

void brd_wrap_debug_walk_stats(BrdWrapWalkStats *out)
{
    if (!out) return;
    out->walks =
        atomic_load_explicit(&g_walk.walks, memory_order_relaxed);
    out->walk_clusters =
        atomic_load_explicit(&g_walk.walk_clusters, memory_order_relaxed);
    out->ensure_line_measures = atomic_load_explicit(
        &g_walk.ensure_line_measures, memory_order_relaxed);
    out->tab_probe_bytes = atomic_load_explicit(
        &g_walk.tab_probe_bytes, memory_order_relaxed);
    out->scan_probes = atomic_load_explicit(
        &g_walk.scan_probes, memory_order_relaxed);
}

typedef struct {
    uint32_t cell;
    uint32_t byte;
} WrapPoint;

typedef struct {
    uint32_t   count;
    uint32_t   cap;
    WrapPoint *pts;
} WrapBreaks;

typedef struct {
    uint32_t    *rows;    /* WRAP_BLOCK_LINES entries, WRAP_EST = unknown */
    WrapBreaks **breaks;  /* lazily allocated; slot NULL = one-row line    */
    uint32_t     count;   /* lines in this block                           */
    uint64_t     sum;
} WrapBlock;

struct BrdWrap {
    WrapBlock *blocks;
    uint32_t   nblocks;
    uint32_t   blocks_cap;
    uint64_t  *fw_rows;   /* 1-based Fenwick over block row sums  */
    uint32_t  *fw_cnt;    /* 1-based Fenwick over block line counts */
    uint64_t   total;
    uint32_t   width;
    int        tab_size;
    uint32_t   content_version;  /* doc version the breaks were synced at */
    int        line_count;
    int        scan_row;
    WrapPoint *scratch;
    uint32_t   scratch_cap;
    uint64_t   bytes;          /* breaks + scratch, the budgeted part */
    uint64_t   scratch_bytes;  /* the part of `bytes` reset keeps     */
    uint64_t   budget;
    /* one line being measured across scan steps (mega lines) */
    bool     scan_active;
    bool     scan_blocked;   /* byte budget latch for the background scan */
    int      scan_line;
    uint32_t scan_version;
    uint32_t scan_n;         /* points already pushed into scratch */
    uint32_t scan_off, scan_cell;
    uint32_t scan_row_cell, scan_row_byte;
    uint32_t scan_opp_cell, scan_opp_byte;
    bool     scan_have_opp;
};

/* ── Fenwick ───────────────────────────────────────────────────────── */

static void fw_add_u64(uint64_t *fw, uint32_t n, uint32_t i, int64_t delta)
{
    for (uint32_t k = i + 1; k <= n; k += k & (0u - k))
        fw[k] = (uint64_t)((int64_t)fw[k] + delta);
}

static void fw_add_u32(uint32_t *fw, uint32_t n, uint32_t i, int32_t delta)
{
    for (uint32_t k = i + 1; k <= n; k += k & (0u - k))
        fw[k] = (uint32_t)((int32_t)fw[k] + delta);
}

static uint64_t fw_prefix_u64(const uint64_t *fw, uint32_t count)
{
    uint64_t s = 0;
    for (uint32_t k = count; k > 0; k -= k & (0u - k)) s += fw[k];
    return s;
}

static uint32_t fw_prefix_u32(const uint32_t *fw, uint32_t count)
{
    uint32_t s = 0;
    for (uint32_t k = count; k > 0; k -= k & (0u - k)) s += fw[k];
    return s;
}

/* Number of leading blocks whose cumulative sum is <= target; also
 * returns that cumulative sum. */
static uint32_t fw_lower_u64(const uint64_t *fw, uint32_t n, uint64_t target,
                             uint64_t *before)
{
    uint32_t idx = 0;
    uint64_t acc = 0;
    uint32_t bit = 1;
    while ((bit << 1) <= n) bit <<= 1;
    for (; bit; bit >>= 1) {
        uint32_t next = idx + bit;
        if (next <= n && acc + fw[next] <= target) {
            idx = next;
            acc += fw[next];
        }
    }
    if (before) *before = acc;
    return idx;
}

static uint32_t fw_lower_u32(const uint32_t *fw, uint32_t n, uint32_t target,
                             uint32_t *before)
{
    uint32_t idx = 0;
    uint64_t acc = 0;
    uint32_t bit = 1;
    while ((bit << 1) <= n) bit <<= 1;
    for (; bit; bit >>= 1) {
        uint32_t next = idx + bit;
        if (next <= n && acc + fw[next] <= target) {
            idx = next;
            acc += fw[next];
        }
    }
    if (before) *before = (uint32_t)acc;
    return idx;
}

static void fw_rebuild(BrdWrap *w)
{
    memset(w->fw_rows, 0, (size_t)(w->blocks_cap + 1) * sizeof *w->fw_rows);
    memset(w->fw_cnt,  0, (size_t)(w->blocks_cap + 1) * sizeof *w->fw_cnt);

    uint64_t total = 0;
    for (uint32_t b = 0; b < w->nblocks; b++) {
        total += w->blocks[b].sum;
        fw_add_u64(w->fw_rows, w->nblocks, b, (int64_t)w->blocks[b].sum);
        fw_add_u32(w->fw_cnt, w->nblocks, b, (int32_t)w->blocks[b].count);
    }
    w->total = total;
}

/* ── block helpers ─────────────────────────────────────────────────── */

static uint32_t value_rows(uint32_t v)
{
    return v == WRAP_EST ? 1u : v + 1u;
}

static void block_sum_set(BrdWrap *w, uint32_t b)
{
    WrapBlock *blk = &w->blocks[b];
    uint64_t s = 0;
    for (uint32_t i = 0; i < blk->count; i++)
        s += value_rows(blk->rows[i]);
    blk->sum = s;
}

/* Apply a row-sum and/or line-count delta of one block. */
static void block_apply(BrdWrap *w, uint32_t b, int64_t dsum, int64_t dcnt)
{
    w->blocks[b].sum = (uint64_t)((int64_t)w->blocks[b].sum + dsum);
    w->total          = (uint64_t)((int64_t)w->total + dsum);
    fw_add_u64(w->fw_rows, w->nblocks, b, dsum);
    if (dcnt) fw_add_u32(w->fw_cnt, w->nblocks, b, (int32_t)dcnt);
}

static bool blocks_reserve(BrdWrap *w, uint32_t need)
{
    if (need <= w->blocks_cap) return true;

    uint32_t cap = w->blocks_cap ? w->blocks_cap : 8;
    while (cap < need) cap <<= 1;

    WrapBlock *nb = (WrapBlock *)malloc((size_t)cap * sizeof *nb);
    uint64_t  *nf = (uint64_t *)malloc(((size_t)cap + 1) * sizeof *nf);
    uint32_t  *nc = (uint32_t *)malloc(((size_t)cap + 1) * sizeof *nc);
    if (!nb || !nf || !nc) {
        brd_oom_report("malloc", "brd_wrap.blocks_reserve",
                       (size_t)cap * sizeof *nb, NULL);
        free(nb);
        free(nf);
        free(nc);
        return false;
    }
    if (w->nblocks)
        memcpy(nb, w->blocks, (size_t)w->nblocks * sizeof *nb);

    free(w->blocks);
    free(w->fw_rows);
    free(w->fw_cnt);
    w->blocks     = nb;
    w->fw_rows    = nf;
    w->fw_cnt     = nc;
    w->blocks_cap = cap;
    fw_rebuild(w);
    return true;
}

static bool block_init(BrdWrap *w, uint32_t b)
{
    WrapBlock *blk = &w->blocks[b];
    memset(blk, 0, sizeof *blk);
    blk->rows = (uint32_t *)malloc((size_t)WRAP_BLOCK_LINES
                                   * sizeof *blk->rows);
    if (!blk->rows) {
        brd_oom_report("malloc", "brd_wrap.block_rows",
                       (size_t)WRAP_BLOCK_LINES * sizeof *blk->rows, NULL);
        return false;
    }
    memset(blk->rows, 0xFF, (size_t)WRAP_BLOCK_LINES * sizeof *blk->rows);
    return true;
}

static WrapBreaks *breaks_alloc(uint32_t count)
{
    WrapBreaks *br = (WrapBreaks *)malloc(sizeof *br);
    if (!br) {
        brd_oom_report("malloc", "brd_wrap.breaks", sizeof *br, NULL);
        return NULL;
    }
    br->pts = (WrapPoint *)malloc((size_t)count * sizeof *br->pts);
    if (!br->pts) {
        brd_oom_report("malloc", "brd_wrap.breaks_pts",
                       (size_t)count * sizeof *br->pts, NULL);
        free(br);
        return NULL;
    }
    br->count = count;
    br->cap   = count;
    return br;
}

static void breaks_free(WrapBreaks *br)
{
    if (!br) return;
    free(br->pts);
    free(br);
}

static uint64_t breaks_size(const WrapBreaks *br)
{
    return br ? sizeof *br + (uint64_t)br->cap * sizeof(WrapPoint) : 0;
}

/* The single place a break list leaves the layout: every owner of a list
 * in w->blocks goes through here (or through block_set_breaks), so
 * w->bytes stays exact. Lists built by breaks_compose/breaks_alloc are
 * not counted until block_set_breaks installs them. */
static void breaks_drop(BrdWrap *w, WrapBreaks *br)
{
    w->bytes -= breaks_size(br);
    breaks_free(br);
}

/* Frees the break lists of one block. Only slots below count can hold live
 * pointers; slots at or above count must be NULL and are not touched (a
 * stale duplicate there would be freed twice). */
static void block_breaks_free(BrdWrap *w, WrapBlock *blk)
{
    if (!blk->breaks) return;
    for (uint32_t i = 0; i < blk->count; i++)
        breaks_drop(w, blk->breaks[i]);
    free(blk->breaks);
    blk->breaks = NULL;
}

/* Store (or clear, when br is NULL) the break list of one line. False
 * when the per-block slot array could not be allocated (the new list is
 * freed; the old one stays). */
static bool block_set_breaks(BrdWrap *w, uint32_t b, uint32_t off,
                             WrapBreaks *br)
{
    WrapBlock *blk = &w->blocks[b];
    if (!blk->breaks) {
        if (!br) return true;
        blk->breaks = (WrapBreaks **)calloc(WRAP_BLOCK_LINES,
                                            sizeof *blk->breaks);
        if (!blk->breaks) {
            brd_oom_report("calloc", "brd_wrap.breaks_slots",
                           (size_t)WRAP_BLOCK_LINES * sizeof *blk->breaks,
                           NULL);
            breaks_free(br);
            return false;
        }
    }
    breaks_drop(w, blk->breaks[off]);
    blk->breaks[off] = br;
    w->bytes += breaks_size(br);
    return true;
}

/* ── break computation ────────────────────────────────────────────── */

typedef struct {
    const uint8_t   *text;
    uint32_t         len;
    uint32_t         width;
    int              tab_size;
    uint32_t         stable_byte;  /* first byte unchanged in both texts */
    int64_t          delta_byte;   /* new byte offset - old byte offset  */
    const WrapPoint *old;          /* realignment source, may be NULL    */
    uint32_t         old_count;
} WrapWalk;

typedef struct {
    uint32_t next;    /* first tab at/after the last probed byte */
    bool     known;
} TabProbe;

static bool scratch_push(BrdWrap *w, uint32_t *n, WrapPoint p)
{
    if (*n == w->scratch_cap) {
        uint32_t cap = w->scratch_cap ? w->scratch_cap * 2 : 64;
        WrapPoint *np = (WrapPoint *)realloc(w->scratch,
                                             (size_t)cap * sizeof *np);
        if (!np) {
            brd_oom_report("malloc", "brd_wrap.scratch",
                           (size_t)cap * sizeof *np, NULL);
            return false;
        }
        w->bytes += (uint64_t)(cap - w->scratch_cap) * sizeof(WrapPoint);
        w->scratch_bytes = (uint64_t)cap * sizeof(WrapPoint);
        w->scratch     = np;
        w->scratch_cap = cap;
    }
    w->scratch[(*n)++] = p;
    return true;
}

/* Old point that holds the same content position as the new point p: in
 * the old text that position sits at p.byte - delta_byte. Rejoins only
 * when the suffix wraps identically: the text is identical by the
 * stable_byte rule, but tab widths depend on the absolute cell, so an
 * arbitrary cell shift is safe only with a tab-free suffix. */
/* Counted tab lookup for the resync guard. */
static const uint8_t *tab_probe(const uint8_t *from, uint32_t len)
{
    const uint8_t *t = memchr(from, 0x09, len);
    uint64_t scanned = t ? (uint64_t)(t - from) + 1 : len;
    atomic_fetch_add_explicit(&g_walk.tab_probe_bytes, scanned,
                              memory_order_relaxed);
    return t;
}

/* Walk points arrive in increasing byte order, so one forward cursor answers
 * "is there a tab at or after p.byte": it only re-scans when the previous
 * hit falls behind. */
static bool wrap_has_tab(const WrapWalk *walk, uint32_t from, TabProbe *tp)
{
    if (!tp->known || from > tp->next) {
        const uint8_t *t = tab_probe(walk->text + from,
                                     walk->len - from);
        tp->next = t ? (uint32_t)(t - walk->text) : UINT32_MAX;
        tp->known = true;
    }
    return tp->next != UINT32_MAX;
}

static uint32_t wrap_match_old(const WrapWalk *walk, WrapPoint p,
                               TabProbe *tp, int64_t *out_dc)
{
    if (!walk->old || walk->old_count == 0) return UINT32_MAX;
    if (p.byte < walk->stable_byte) return UINT32_MAX;

    int64_t ob = (int64_t)p.byte - walk->delta_byte;
    if (ob < 0) return UINT32_MAX;

    uint32_t lo = 0, hi = walk->old_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (walk->old[mid].byte < (uint32_t)ob) lo = mid + 1;
        else                                    hi = mid;
    }
    if (lo >= walk->old_count || walk->old[lo].byte != (uint32_t)ob)
        return UINT32_MAX;

    int64_t dc = (int64_t)p.cell - (int64_t)walk->old[lo].cell;
    if (dc % walk->tab_size != 0 && wrap_has_tab(walk, p.byte, tp))
        return UINT32_MAX;

    *out_dc = dc;
    return lo;
}

/* Greedy word wrap from `start` to the end of the text. Emits row starts
 * into the scratch vector (scratch[0] == start). When `walk->old` is set
 * and an emitted point realigns with an old one (same content position,
 * compatible cell shift), the walk stops and reports that index together
 * with the cell shift: everything from there on wraps exactly as
 * before, shifted. */
/* A pending scan walk holds points in w->scratch: anything that walks the
 * line (measure, resync, split/merge) or reshapes the layout drops it. */
static void scan_cancel(BrdWrap *w)
{
    w->scan_active = false;
}

/* The greedy break rule shared by the full walk and the scan walker: a
 * cluster that overflows the current row breaks it at the last whitespace
 * that fits, else before the cluster itself (a row never starts and ends
 * on the same cluster). */
static bool wrap_row_break(uint32_t width, uint32_t row_cell,
                           uint32_t row_byte, uint32_t cell, uint32_t off,
                           uint32_t end_cell, bool have_opp,
                           uint32_t opp_cell, uint32_t opp_byte,
                           WrapPoint *out)
{
    if (end_cell - row_cell <= width || off == row_byte) return false;
    out->cell = have_opp ? opp_cell : cell;
    out->byte = have_opp ? opp_byte : off;
    return true;
}

/* A space or a tab: a break may land after it. */
static bool wrap_break_opportunity(const BrdCluster *c, const uint8_t *text,
                                   uint32_t off_after)
{
    return c->kind == BRD_CLUSTER_TAB
        || (c->byte_len == 1 && text[off_after - 1] == 0x20);
}

static bool wrap_walk(BrdWrap *w, const WrapWalk *walk, WrapPoint start,
                      uint32_t *out_count, uint32_t *out_total,
                      uint32_t *out_rejoin, int64_t *out_delta_call)
{
    uint32_t n = 0;
    atomic_fetch_add_explicit(&g_walk.walks, 1, memory_order_relaxed);
    scan_cancel(w);
    if (!scratch_push(w, &n, start)) return false;

    uint32_t off      = start.byte;
    uint32_t cell     = start.cell;
    uint32_t row_cell = start.cell;
    uint32_t row_byte = start.byte;
    uint32_t opp_cell = 0, opp_byte = 0;
    bool     have_opp = false;
    uint32_t rejoin   = UINT32_MAX;
    int64_t  dc       = 0;
    TabProbe tab      = { 0, false };

    while (off < walk->len) {
        BrdCluster c;
        if (!brd_cluster_next(walk->text, walk->len, off, walk->tab_size,
                              cell, &c))
            break;
        atomic_fetch_add_explicit(&g_walk.walk_clusters, 1, memory_order_relaxed);
        uint32_t end_cell = cell + (uint32_t)c.cells;

        WrapPoint p;
        if (wrap_row_break(walk->width, row_cell, row_byte, cell, off,
                           end_cell, have_opp, opp_cell, opp_byte, &p)) {
            if (!scratch_push(w, &n, p)) return false;
            row_cell = p.cell;
            row_byte = p.byte;
            have_opp = false;
            off      = p.byte;
            cell     = p.cell;

            uint32_t hit = wrap_match_old(walk, p, &tab, &dc);
            if (hit != UINT32_MAX) {
                rejoin = hit;
                break;
            }
            continue;
        }

        off  += c.byte_len;
        cell  = end_cell;
        if (wrap_break_opportunity(&c, walk->text, off)) {
            have_opp = true;
            opp_cell = cell;
            opp_byte = off;
        }
    }

    if (rejoin == UINT32_MAX) {
        WrapPoint endp = { cell, off };
        /* A resync that starts at a row start and finds no content left
         * means the line now ends there: that start IS the end point and
         * no new row exists. Only the empty line (start == origin) keeps
         * its trailing point so that rows never drop below one. */
        bool same = endp.cell == start.cell && endp.byte == start.byte;
        bool origin = start.cell == 0 && start.byte == 0;
        if (!same || origin) {
            if (!scratch_push(w, &n, endp)) return false;
            /* a walk without content cannot realign: the old tail no
             * longer exists, and copying it would repeat the start point */
            if (!same) {
                uint32_t hit = wrap_match_old(walk, endp, &tab, &dc);
                if (hit != UINT32_MAX) rejoin = hit;
            }
        }
    }

    *out_count = n;
    if (rejoin != UINT32_MAX && walk->old) {
        *out_total = (uint32_t)((int64_t)walk->old[walk->old_count - 1].cell
                                + dc);
        *out_delta_call = dc;
    } else {
        *out_total = cell;
        *out_delta_call = 0;
    }
    *out_rejoin = rejoin;
    return true;
}

/* Row start containing `cell`: last point with point.cell <= cell. */
static uint32_t point_of_cell(const WrapBreaks *br, uint32_t cell)
{
    uint32_t lo = 0, hi = br->count - 1;   /* row starts are 0..count-2 */
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo + 1) / 2;
        if (br->pts[mid].cell <= cell) lo = mid;
        else                            hi = mid - 1;
    }
    return lo;
}

/* Row start at or before byte `off` (points are sorted by byte too). */
static uint32_t point_of_byte(const WrapBreaks *br, uint32_t off)
{
    uint32_t lo = 0, hi = br->count - 1;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo + 1) / 2;
        if (br->pts[mid].byte <= off) lo = mid;
        else                          hi = mid - 1;
    }
    return lo;
}

/* Assemble a line's new break list: `npref` points copied verbatim, the
 * walk's `nwalk` points, then — when `rejoin` is set — the tail of `old`
 * from rejoin + 1 shifted by (dcell, dbyte). Two points describe one row
 * (the start and the line end), which the canonical NULL list also does:
 * installing a two-point list per edited single-row line used to exhaust
 * the byte budget. *out is NULL with *out_points == 2 for a one-row line.
 * False only on allocation failure. */
static bool breaks_compose(const WrapPoint *prefix, uint32_t npref,
                           const WrapPoint *walk, uint32_t nwalk,
                           const WrapPoint *old, uint32_t old_count,
                           uint32_t rejoin, int64_t dcell, int64_t dbyte,
                           WrapBreaks **out, uint32_t *out_points)
{
    uint32_t suffix = (old && rejoin != UINT32_MAX)
                      ? old_count - 1 - rejoin : 0;
    uint32_t count  = npref + nwalk + suffix;
    *out = NULL;
    *out_points = count;
    if (count <= 2) return true;

    WrapBreaks *nb = breaks_alloc(count);
    if (!nb) return false;
    uint32_t pos = 0;
    for (uint32_t i = 0; i < npref; i++) nb->pts[pos++] = prefix[i];
    for (uint32_t i = 0; i < nwalk; i++) nb->pts[pos++] = walk[i];
    for (uint32_t i = rejoin + 1; suffix && i < old_count; i++) {
        nb->pts[pos].cell = (uint32_t)((int64_t)old[i].cell + dcell);
        nb->pts[pos].byte = (uint32_t)((int64_t)old[i].byte + dbyte);
        pos++;
    }
    nb->count = pos;
    *out = nb;
    return true;
}

/* A line always has at least one row; a single point is that row. */
static uint32_t points_to_rows(uint32_t points)
{
    return points > 1 ? points - 1 : 1;
}

/* Cell coordinate of the byte column `col` when it lies inside the row
 * starting at `start` (a cluster boundary): walking one row at most. */
static uint32_t cell_in_row(const uint8_t *text, uint32_t len,
                            WrapPoint start, uint32_t col, int tab_size)
{
    uint32_t off = start.byte;
    uint32_t cell = start.cell;
    while (off < col && off < len) {
        BrdCluster c;
        if (!brd_cluster_next(text, len, off, tab_size, cell, &c))
            break;
        off  += c.byte_len;
        cell += (uint32_t)c.cells;
    }
    return cell;
}

/* ── lookups ──────────────────────────────────────────────────────── */

static uint32_t block_of_line(const BrdWrap *w, int line, uint32_t *out_off)
{
    uint32_t before = 0;
    uint32_t b = fw_lower_u32(w->fw_cnt, w->nblocks, (uint32_t)line, &before);
    if (b >= w->nblocks) {
        b = w->nblocks ? w->nblocks - 1 : 0;
        before = w->nblocks ? fw_prefix_u32(w->fw_cnt, b) : 0;
    }
    uint32_t off = (uint32_t)line - before;
    if (off >= w->blocks[b].count)
        off = w->blocks[b].count ? w->blocks[b].count - 1 : 0;
    *out_off = off;
    return b;
}

static WrapBreaks *line_breaks(const BrdWrap *w, int line)
{
    uint32_t off;
    uint32_t b = block_of_line(w, line, &off);
    if (!w->blocks[b].breaks) return NULL;
    return w->blocks[b].breaks[off];
}

/* ── lifecycle ─────────────────────────────────────────────────────── */

BrdWrap *brd_wrap_create(void)
{
    BrdWrap *w = (BrdWrap *)calloc(1, sizeof *w);
    if (!w) {
        brd_oom_report("calloc", "brd_wrap.create", sizeof *w, NULL);
        return NULL;
    }
    w->width = 1;
    w->tab_size = BRD_TAB_SIZE;
    w->content_version = UINT32_MAX;
    w->budget = BRD_WRAP_BYTES_MAX;
    return w;
}

void brd_wrap_destroy(BrdWrap *w)
{
    if (!w) return;
    for (uint32_t b = 0; b < w->nblocks; b++) {
        block_breaks_free(w, &w->blocks[b]);
        free(w->blocks[b].rows);
    }
    free(w->blocks);
    free(w->fw_rows);
    free(w->fw_cnt);
    free(w->scratch);
    free(w);
}

bool brd_wrap_reset(BrdWrap *w, int line_count)
{
    if (!w) return false;
    scan_cancel(w);
    for (uint32_t b = 0; b < w->nblocks; b++) {
        block_breaks_free(w, &w->blocks[b]);
        free(w->blocks[b].rows);
        w->blocks[b].rows   = NULL;
    }
    w->nblocks = 0;
    w->scan_row = 0;
    w->bytes = w->scratch_bytes;   /* the scratch walk buffer survives */
    w->scan_blocked = false;
    int lc = line_count > 0 ? line_count : 0;
    if (lc == 0) {
        w->line_count = 0;
        w->total      = 0;
        fw_rebuild(w);
        return true;
    }

    uint32_t need = ((uint32_t)lc + WRAP_BLOCK_LINES - 1)
                    / WRAP_BLOCK_LINES;
    if (!blocks_reserve(w, need)) {
        /* Leave an empty but self-consistent layout: line_count > 0
         * with nblocks == 0 made block_of_line/visual_to_row read
         * blocks[-1]. */
        w->line_count = 0;
        w->total      = 0;
        fw_rebuild(w);
        return false;
    }
    w->line_count = lc;
    w->total      = (uint64_t)lc;
    for (uint32_t b = 0; b < need; b++) {
        if (!block_init(w, b)) {
            for (uint32_t i = 0; i < b; i++) {
                free(w->blocks[i].rows);
                free(w->blocks[i].breaks);
            }
            w->nblocks    = 0;
            w->line_count = 0;
            w->total      = 0;
            fw_rebuild(w);
            return false;
        }
        uint32_t lines = (uint32_t)lc - b * WRAP_BLOCK_LINES;
        if (lines > WRAP_BLOCK_LINES) lines = WRAP_BLOCK_LINES;
        w->blocks[b].count = lines;
        w->blocks[b].sum   = lines;
    }
    w->nblocks = need;
    fw_rebuild(w);
    return true;
}

bool brd_wrap_set_width(BrdWrap *w, int line_count, uint32_t width_cells)
{
    if (!w) return false;
    scan_cancel(w);
    if (width_cells < 1) width_cells = 1;
    int lc = line_count > 0 ? line_count : 0;
    if (w->line_count != lc) {
        if (!brd_wrap_reset(w, lc)) return false;
        w->width = width_cells;   /* reset left every line an estimate */
        return true;
    }
    if (w->width == width_cells) return true;

    w->width = width_cells;
    for (uint32_t b = 0; b < w->nblocks; b++) {
        block_breaks_free(w, &w->blocks[b]);
        memset(w->blocks[b].rows, 0xFF,
               (size_t)WRAP_BLOCK_LINES * sizeof *w->blocks[b].rows);
        w->blocks[b].sum = w->blocks[b].count;
    }
    w->total = (uint64_t)w->line_count;
    w->scan_row = 0;
    w->scan_blocked = false;
    fw_rebuild(w);
    return true;
}

bool brd_wrap_set_tab_size(BrdWrap *w, int line_count, int tab_size)
{
    if (!w) return false;
    if (tab_size < 1) tab_size = 1;
    int lc = line_count > 0 ? line_count : 0;
    if (w->tab_size == tab_size && w->line_count == lc) return true;
    if (!brd_wrap_reset(w, lc)) return false;
    w->tab_size = tab_size;
    return true;
}

int brd_wrap_tab_size(const BrdWrap *w)
{
    return w ? w->tab_size : 0;
}

uint32_t brd_wrap_width(const BrdWrap *w)      { return w ? w->width : 0; }
uint64_t brd_wrap_total_rows(const BrdWrap *w) { return w ? w->total : 0; }
int      brd_wrap_line_count(const BrdWrap *w) { return w ? w->line_count : 0; }
uint64_t brd_wrap_bytes(const BrdWrap *w)      { return w ? w->bytes : 0; }
bool     brd_wrap_scan_blocked(const BrdWrap *w)
{
    return w && w->scan_blocked;
}

void brd_wrap_debug_fail_edit(int stage)
{
    g_fail_edit_stage = stage;
}

void brd_wrap_debug_set_byte_budget(BrdWrap *w, uint64_t bytes)
{
    if (w) w->budget = bytes ? bytes : BRD_WRAP_BYTES_MAX;
}

uint32_t brd_wrap_content_version(const BrdWrap *w)
{
    return w ? w->content_version : UINT32_MAX;
}

void brd_wrap_note_version(BrdWrap *w, uint32_t version)
{
    if (w) w->content_version = version;
}

uint32_t brd_wrap_line_rows(const BrdWrap *w, int line)
{
    if (!w || line < 0 || line >= w->line_count) return 1;
    uint32_t off;
    uint32_t b = block_of_line(w, line, &off);
    return value_rows(w->blocks[b].rows[off]);
}

bool brd_wrap_line_exact(const BrdWrap *w, int line)
{
    if (!w || line < 0 || line >= w->line_count) return false;
    uint32_t off;
    uint32_t b = block_of_line(w, line, &off);
    return w->blocks[b].rows[off] != WRAP_EST;
}

/* ── measuring ─────────────────────────────────────────────────────── */

bool brd_wrap_ensure_line(BrdWrap *w, BrdDoc *doc, int line)
{
    if (!w || !doc || line < 0 || line >= w->line_count) return false;

    uint32_t off;
    uint32_t b = block_of_line(w, line, &off);
    if (w->blocks[b].rows[off] != WRAP_EST) return true;

    atomic_fetch_add_explicit(&g_walk.ensure_line_measures, 1,
                          memory_order_relaxed);
    BrdLineBytes lb = brd_doc_line_bytes(doc, line);
    WrapWalk walk = { lb.ptr, lb.len, w->width, w->tab_size, 0, 0, NULL, 0 };
    WrapPoint start = { 0, 0 };
    uint32_t n = 0, total = 0, rejoin = 0;
    int64_t dc = 0;
    if (!wrap_walk(w, &walk, start, &n, &total, &rejoin, &dc))
        return false;

    uint32_t rows = n - 1;   /* n >= 2: start point + final point */
    WrapBreaks *br = NULL;
    if (rows > 1) {
        br = breaks_alloc(n);
        if (!br) return false;
        memcpy(br->pts, w->scratch, (size_t)n * sizeof *br->pts);
    }

    if (!block_set_breaks(w, b, off, br)) return false;
    w->blocks[b].rows[off] = rows - 1;
    block_apply(w, b, (int64_t)rows - 1, 0);

    brd_cells_publish(doc, line, total);
    return true;
}

void brd_wrap_line_invalidate(BrdWrap *w, int line)
{
    if (!w || line < 0 || line >= w->line_count) return;
    if (line < w->scan_row) w->scan_row = line;
    uint32_t off;
    uint32_t b = block_of_line(w, line, &off);
    uint32_t v = w->blocks[b].rows[off];
    if (v == WRAP_EST) return;
    uint32_t rows = value_rows(v);
    w->blocks[b].rows[off] = WRAP_EST;
    block_set_breaks(w, b, off, NULL);
    block_apply(w, b, 1 - (int64_t)rows, 0);
}

void brd_wrap_line_edited(BrdWrap *w, BrdDoc *doc, int line,
                          uint32_t edit_cell, uint32_t edit_byte,
                          uint32_t old_len, uint32_t new_len)
{
    if (!w || !doc || line < 0 || line >= w->line_count) return;

    int fail = g_fail_edit_stage;
    if (fail) g_fail_edit_stage = 0;

    uint32_t off;
    uint32_t b = block_of_line(w, line, &off);
    uint32_t v = w->blocks[b].rows[off];
    if (v == WRAP_EST) return;   /* stays estimated; measured when seen */

    WrapBreaks *br = (w->blocks[b].breaks)
                     ? w->blocks[b].breaks[off] : NULL;
    uint32_t k = 0;
    if (br && br->count >= 2) {
        k = point_of_cell(br, edit_cell);
        if (k > br->count - 2) k = br->count - 2;
        /* A row picks its break among the breaks that fit inside its
         * width, so an edit can move the break of rows that start
         * earlier than the edit row: back up over every row whose scan
         * window still reaches the edited cell. */
        while (k > 0
               && (uint64_t)br->pts[k - 1].cell + w->width >= edit_cell)
            k--;
    }

    BrdLineBytes lb = brd_doc_line_bytes(doc, line);
    int64_t delta_byte = (int64_t)new_len - (int64_t)old_len;
    uint32_t stable = edit_byte + (old_len > new_len ? old_len : new_len);
    WrapWalk walk = {
        lb.ptr, lb.len, w->width, w->tab_size, stable, delta_byte,
        br ? br->pts : NULL, br ? br->count : 0,
    };
    WrapPoint start = br ? br->pts[k] : (WrapPoint){ 0, 0 };
    uint32_t n = 0, total = 0, rejoin = 0;
    int64_t delta_cell = 0;
    if (fail == 1) {
        brd_wrap_line_invalidate(w, line);
        return;
    }
    if (!wrap_walk(w, &walk, start, &n, &total, &rejoin, &delta_cell)) {
        brd_wrap_line_invalidate(w, line);
        return;
    }

    uint32_t old_rows = br ? br->count - 1 : 1;
    WrapBreaks *nb = NULL;
    uint32_t new_count = 0;
    if (fail == 2) {
        brd_wrap_line_invalidate(w, line);
        return;
    }
    if (!breaks_compose(br ? br->pts : NULL, k, w->scratch, n,
                        br ? br->pts : NULL, br ? br->count : 0,
                        br ? rejoin : UINT32_MAX,
                        delta_cell, delta_byte, &nb, &new_count)) {
        brd_wrap_line_invalidate(w, line);
        return;
    }
    uint32_t new_rows = new_count - 1;

    if (fail == 3) {
        /* The seam skips the install call: release what compose built.
         * A real block_set_breaks failure frees the list itself. */
        breaks_free(nb);
        brd_wrap_line_invalidate(w, line);
        return;
    }
    if (nb != br && !block_set_breaks(w, b, off, nb)) {
        brd_wrap_line_invalidate(w, line);
        return;
    }
    w->blocks[b].rows[off] = new_rows - 1;
    block_apply(w, b, (int64_t)new_rows - (int64_t)old_rows, 0);

    brd_cells_publish(doc, line, total);
}

/* ── structural edits ──────────────────────────────────────────────── */

static bool wrap_split_block(BrdWrap *w, uint32_t b)
{
    uint32_t keep = WRAP_BLOCK_LINES / 2;
    if (!blocks_reserve(w, w->nblocks + 1)) return false;

    WrapBlock *src = &w->blocks[b];
    uint32_t moved = src->count - keep;

    uint32_t *nrows = (uint32_t *)malloc((size_t)WRAP_BLOCK_LINES
                                         * sizeof *nrows);
    WrapBreaks **nbrk = NULL;
    if (src->breaks) {
        nbrk = (WrapBreaks **)calloc(WRAP_BLOCK_LINES, sizeof *nbrk);
    }
    if (!nrows || (src->breaks && !nbrk)) {
        brd_oom_report("malloc", "brd_wrap.split_block",
                       (size_t)WRAP_BLOCK_LINES * sizeof *nrows, NULL);
        free(nrows);
        free(nbrk);
        return false;
    }
    memcpy(nrows, src->rows + keep, (size_t)moved * sizeof *nrows);
    if (nbrk) {
        memcpy(nbrk, src->breaks + keep, (size_t)moved * sizeof *nbrk);
        memset(src->breaks + keep, 0, (size_t)moved * sizeof *nbrk);
    }

    memmove(&w->blocks[b + 2], &w->blocks[b + 1],
            (size_t)(w->nblocks - b - 1) * sizeof(WrapBlock));
    WrapBlock *nb = &w->blocks[b + 1];
    nb->rows    = nrows;
    nb->breaks  = nbrk;
    nb->count   = moved;
    nb->sum     = 0;
    w->nblocks++;

    src = &w->blocks[b];
    src->count = keep;
    block_sum_set(w, b);
    block_sum_set(w, b + 1);
    fw_rebuild(w);
    return true;
}

static bool wrap_insert_line(BrdWrap *w, int at)
{
    if (w->nblocks == 0) {
        if (!blocks_reserve(w, 1)) return false;
        if (!block_init(w, 0)) return false;
        w->nblocks = 1;
        fw_rebuild(w);
    }
    if (at > w->line_count) at = w->line_count;

    uint32_t off;
    uint32_t b;
    if (at >= w->line_count) {
        b = w->nblocks - 1;
        off = w->blocks[b].count;
        if (off == WRAP_BLOCK_LINES) {
            if (!wrap_split_block(w, b)) return false;
            b = w->nblocks - 1;
            off = w->blocks[b].count;
        }
    } else {
        b = block_of_line(w, at, &off);
        if (w->blocks[b].count == WRAP_BLOCK_LINES) {
            if (!wrap_split_block(w, b)) return false;
            b = block_of_line(w, at, &off);
        }
    }

    WrapBlock *blk = &w->blocks[b];
    memmove(blk->rows + off + 1, blk->rows + off,
            (size_t)(blk->count - off) * sizeof *blk->rows);
    if (blk->breaks) {
        memmove(blk->breaks + off + 1, blk->breaks + off,
                (size_t)(blk->count - off) * sizeof *blk->breaks);
        blk->breaks[off] = NULL;
    }
    blk->rows[off] = WRAP_EST;
    blk->count++;
    block_apply(w, b, 1, 1);
    w->line_count++;
    if (at < w->scan_row) w->scan_row = at;
    return true;
}

bool brd_wrap_lines_inserted(BrdWrap *w, int at, int count)
{
    if (!w || count <= 0) return true;
    scan_cancel(w);
    if (at < 0) at = 0;
    for (int i = 0; i < count; i++) {
        if (!wrap_insert_line(w, at + i)) return false;
    }
    return true;
}

bool brd_wrap_lines_removed(BrdWrap *w, int at, int count)
{
    if (!w || count <= 0) return true;
    scan_cancel(w);
    if (at < 0) at = 0;
    int removed = 0;
    for (int i = 0; i < count; i++) {
        if (at >= w->line_count) break;
        uint32_t off;
        uint32_t b = block_of_line(w, at, &off);
        WrapBlock *blk = &w->blocks[b];
        uint32_t rows = value_rows(blk->rows[off]);
        if (blk->breaks) {
            breaks_drop(w, blk->breaks[off]);
            blk->breaks[off] = NULL;
        }
        memmove(blk->rows + off, blk->rows + off + 1,
                (size_t)(blk->count - off - 1) * sizeof *blk->rows);
        if (blk->breaks) {
            memmove(blk->breaks + off, blk->breaks + off + 1,
                    (size_t)(blk->count - off - 1) * sizeof *blk->breaks);
            /* The tail slot keeps a duplicate of the last live pointer after
             * the shift; free paths walk count slots only, so clear it. */
            blk->breaks[blk->count - 1] = NULL;
        }
        blk->count--;
        block_apply(w, b, -(int64_t)rows, -1);
        w->line_count--;
        removed++;

        if (blk->count == 0 && w->nblocks > 1) {
            free(blk->rows);
            free(blk->breaks);
            memmove(&w->blocks[b], &w->blocks[b + 1],
                    (size_t)(w->nblocks - b - 1) * sizeof(WrapBlock));
            w->nblocks--;
            fw_rebuild(w);
        }
    }
    if (w->scan_row >= at + removed) w->scan_row -= removed;
    else if (w->scan_row > at)       w->scan_row = at;
    if (w->scan_row > w->line_count) w->scan_row = w->line_count;
    return true;
}

/* ── split / merge ─────────────────────────────────────────────────── */

/* `line` was cut at `split_byte`; the tail became `line + 1`. Cutting
 * removes the overflow that ended the last rows of the first part, so
 * those rows can absorb the remainder: everything from the earliest row
 * whose width-sized window reaches the cut is re-walked, the rows above
 * it keep their breaks. The tail is a fresh line and re-walks from its
 * origin until a point matches a shifted old break. Keeping the layout
 * exact matters: an estimate counts as one row, so a split in a mega
 * line moved the caret reveal (and the viewport) hundreds of rows off
 * until the background scan caught up. */
bool brd_wrap_line_split(BrdWrap *w, BrdDoc *doc, int line,
                         uint32_t split_byte)
{
    if (!w || !doc || line < 0 || line >= w->line_count) return false;
    if (line + 1 >= doc->line_count) return false;

    uint32_t off;
    uint32_t b = block_of_line(w, line, &off);
    uint32_t v = w->blocks[b].rows[off];
    WrapBreaks *br = (w->blocks[b].breaks) ? w->blocks[b].breaks[off] : NULL;
    uint32_t old_rows = value_rows(v);
    bool exact = v != WRAP_EST;

    WrapBreaks *nb0 = NULL, *nb1 = NULL;
    uint32_t points0 = 1, points1 = 1;
    uint32_t cells0 = 0, cells1 = 0;
    bool built = false;

    /* a two-point list is a single-row line: nothing to preserve */
    bool multi = br && br->count >= 3;

    if (exact && !multi) {
        /* a single-row line: both parts stay single-row */
        BrdLineBytes lb0 = brd_doc_line_bytes(doc, line);
        cells0 = cell_in_row(lb0.ptr, lb0.len, (WrapPoint){ 0, 0 },
                             split_byte, w->tab_size);
        cells1 = brd_grid_line_cells(doc, line + 1);
        built  = true;
    } else if (exact) {
        /* line 0: re-walk from the earliest row the cut can reach */
        uint32_t k, k0, n0 = 0;
        {
            /* one line's bytes at a time: the flatten cache holds one row */
            BrdLineBytes lb0 = brd_doc_line_bytes(doc, line);
            k = point_of_byte(br, split_byte);
            if (k > br->count - 2) k = br->count - 2;
            uint32_t cut_cell = cell_in_row(lb0.ptr, lb0.len, br->pts[k],
                                            split_byte, w->tab_size);
            k0 = k;
            while (k0 > 0
                   && (uint64_t)br->pts[k0 - 1].cell + w->width >= cut_cell)
                k0--;
            WrapWalk walk0 = {
                lb0.ptr, lb0.len, w->width, w->tab_size, 0, 0, NULL, 0,
            };
            uint32_t rejoin0 = 0;
            int64_t dcell0 = 0;
            if (!wrap_walk(w, &walk0, br->pts[k0], &n0, &cells0,
                           &rejoin0, &dcell0))
                n0 = 0;
        }
        if (n0 == 0) {
            built = false;
        } else if (!breaks_compose(br->pts, k0, w->scratch, n0,
                                   NULL, 0, UINT32_MAX, 0, 0,
                                   &nb0, &points0)) {
            built = false;
        } else {
            /* line 1: the tail realigns into the shifted old breaks; the
             * cell shift is measured at the match point because tab stops
             * are absolute per logical line */
            BrdLineBytes lb1 = brd_doc_line_bytes(doc, line + 1);
            WrapWalk walk1 = {
                lb1.ptr, lb1.len, w->width, w->tab_size, 0,
                -(int64_t)split_byte, br->pts, br->count,
            };
            uint32_t n1 = 0, rejoin1 = 0;
            int64_t dcell1 = 0;
            if (!wrap_walk(w, &walk1, (WrapPoint){ 0, 0 }, &n1, &cells1,
                           &rejoin1, &dcell1))
                built = false;
            else
                built = breaks_compose(NULL, 0, w->scratch, n1,
                                       br->pts, br->count, rejoin1, dcell1,
                                       -(int64_t)split_byte, &nb1, &points1);
        }
    }

    if (!wrap_insert_line(w, line + 1)) {
        breaks_free(nb0);
        breaks_free(nb1);
        return false;
    }
    if (!built) {
        /* not exact (or out of memory): both parts become estimates */
        breaks_free(nb0);
        breaks_free(nb1);
        brd_wrap_line_invalidate(w, line);
        return true;
    }

    uint32_t rows0 = points_to_rows(points0);
    uint32_t rows1 = points_to_rows(points1);

    b = block_of_line(w, line, &off);
    if (!block_set_breaks(w, b, off, nb0)) {
        breaks_free(nb1);
        brd_wrap_line_invalidate(w, line);
        return true;
    }
    w->blocks[b].rows[off] = rows0 - 1;
    block_apply(w, b, (int64_t)rows0 - (int64_t)old_rows, 0);

    uint32_t b1 = block_of_line(w, line + 1, &off);
    if (!block_set_breaks(w, b1, off, nb1)) {
        /* the tail stays the estimate the insert made it */
        brd_cells_publish(doc, line, cells0);
        return true;
    }
    w->blocks[b1].rows[off] = rows1 - 1;
    block_apply(w, b1, (int64_t)rows1 - 1, 0);

    brd_cells_publish(doc, line, cells0);
    brd_cells_publish(doc, line + 1, cells1);
    return true;
}

/* `line + 1` was folded into `line` at `join_byte` (the old line's end).
 * Only the join row's tail can move, and it realigns into the shifted old
 * breaks of the absorbed line. */
bool brd_wrap_line_merge(BrdWrap *w, BrdDoc *doc, int line,
                         uint32_t join_byte)
{
    if (!w || !doc || line < 0 || line + 1 >= w->line_count) return false;

    uint32_t off0, off1;
    uint32_t b0 = block_of_line(w, line, &off0);
    uint32_t b1 = block_of_line(w, line + 1, &off1);
    uint32_t v0 = w->blocks[b0].rows[off0];
    uint32_t v1 = w->blocks[b1].rows[off1];
    WrapBreaks *br0 = w->blocks[b0].breaks ? w->blocks[b0].breaks[off0] : NULL;
    WrapBreaks *br1 = w->blocks[b1].breaks ? w->blocks[b1].breaks[off1] : NULL;

    bool exact = v0 != WRAP_EST && v1 != WRAP_EST;
    uint32_t old_rows0 = value_rows(v0);

    BrdLineBytes lb = brd_doc_line_bytes(doc, line);
    WrapPoint start = { 0, 0 };
    uint32_t k0 = 0;
    if (exact && br0 && br0->count >= 2) {
        uint32_t k = point_of_byte(br0, join_byte);
        if (k > br0->count - 2) k = br0->count - 2;
        uint32_t join_cell = cell_in_row(lb.ptr, lb.len, br0->pts[k],
                                         join_byte, w->tab_size);
        /* rows whose window can see the appended text re-walk too */
        k0 = k;
        while (k0 > 0
               && (uint64_t)br0->pts[k0 - 1].cell + w->width >= join_cell)
            k0--;
        start = br0->pts[k0];
    }

    uint32_t n = 0, total = 0, rejoin = 0;
    int64_t dcell = 0;
    if (exact) {
        WrapWalk walk = {
            lb.ptr, lb.len, w->width, w->tab_size, 0, (int64_t)join_byte,
            (br1 && br1->count >= 3) ? br1->pts : NULL,
            (br1 && br1->count >= 3) ? br1->count : 0,
        };
        if (!wrap_walk(w, &walk, start, &n, &total, &rejoin, &dcell))
            exact = false;
    }

    WrapBreaks *nb = NULL;
    uint32_t points = 1;
    bool built = false;
    if (exact) {
        bool tail = br1 && br1->count >= 3;
        built = breaks_compose(br0 ? br0->pts : NULL, br0 ? k0 : 0,
                               w->scratch, n,
                               tail ? br1->pts : NULL,
                               tail ? br1->count : 0,
                               tail ? rejoin : UINT32_MAX,
                               dcell, (int64_t)join_byte, &nb, &points);
    }

    if (!brd_wrap_lines_removed(w, line + 1, 1)) {
        breaks_free(nb);
        return false;
    }
    if (!built) {
        breaks_free(nb);
        brd_wrap_line_invalidate(w, line);
        return true;
    }

    uint32_t off;
    uint32_t b = block_of_line(w, line, &off);
    if (!block_set_breaks(w, b, off, nb)) {
        brd_wrap_line_invalidate(w, line);
        return true;
    }
    uint32_t rows = points_to_rows(points);
    w->blocks[b].rows[off] = rows - 1;
    block_apply(w, b, (int64_t)rows - (int64_t)old_rows0, 0);

    brd_cells_publish(doc, line, total);
    return true;
}

/* ── mapping ──────────────────────────────────────────────────────── */

uint64_t brd_wrap_line_first_row(const BrdWrap *w, int line)
{
    if (!w || w->line_count <= 0) return 0;
    if (line <= 0) return 0;
    if (line >= w->line_count) line = w->line_count - 1;

    uint32_t off;
    uint32_t b = block_of_line(w, line, &off);
    uint64_t s = fw_prefix_u64(w->fw_rows, b);
    for (uint32_t i = 0; i < off; i++)
        s += value_rows(w->blocks[b].rows[i]);
    return s;
}

uint32_t brd_wrap_row_of_cell(BrdWrap *w, BrdDoc *doc, int line,
                             uint32_t cell, BrdWrapAffinity affinity)
{
    if (!w || !doc || line < 0 || line >= w->line_count) return 0;
    if (!brd_wrap_ensure_line(w, doc, line)) return 0;

    WrapBreaks *br = line_breaks(w, line);
    if (!br || br->count < 2) return 0;

    uint32_t rows = br->count - 1;
    uint32_t k = point_of_cell(br, cell);
    if (k > rows - 1) k = rows - 1;
    if (affinity == BRD_WRAP_AFFINITY_END && k > 0
        && br->pts[k].cell == cell)
        k--;
    return k;
}

uint64_t brd_wrap_cell_to_visual(BrdWrap *w, BrdDoc *doc, int line,
                                uint32_t cell, BrdWrapAffinity affinity)
{
    if (!w || !doc || line < 0 || line >= w->line_count) return 0;
    return brd_wrap_line_first_row(w, line)
         + brd_wrap_row_of_cell(w, doc, line, cell, affinity);
}

bool brd_wrap_byte_cell(BrdWrap *w, BrdDoc *doc, int line, uint32_t byte,
                        uint32_t *out_cell)
{
    if (!w || !doc || !out_cell) return false;
    if (line < 0 || line >= w->line_count || line >= doc->line_count)
        return false;
    if (!brd_wrap_ensure_line(w, doc, line)) return false;
    WrapBreaks *br = line_breaks(w, line);
    if (!br || br->count < 2) return false;

    BrdLineBytes lb = brd_doc_line_bytes(doc, line);
    if (!lb.ptr) return false;
    /* the end of the line is just the end of the last row: walking that
     * row keeps the resolve bounded instead of a whole-line cell count
     * (stale on >64K lines after an unresolved tab edit) */
    if (byte > lb.len) byte = lb.len;

    uint32_t k    = point_of_byte(br, byte);
    uint32_t off  = br->pts[k].byte;
    uint32_t cell = br->pts[k].cell;

    BrdClusterHit hit;
    if (!brd_cluster_walk(&lb, off, cell, byte, UINT32_MAX, w->tab_size,
                          doc, NULL, &hit, NULL))
        return false;
    *out_cell = hit.cell;
    return true;
}

bool brd_wrap_cell_col(BrdWrap *w, BrdDoc *doc, int line, uint32_t cell,
                       uint32_t *out_byte)
{
    if (!w || !doc || !out_byte) return false;
    if (line < 0 || line >= w->line_count || line >= doc->line_count)
        return false;
    if (!brd_wrap_ensure_line(w, doc, line)) return false;
    WrapBreaks *br = line_breaks(w, line);
    if (!br || br->count < 2) return false;

    BrdLineBytes lb = brd_doc_line_bytes(doc, line);
    if (!lb.ptr) return false;
    /* the last break point is the line end: clamping on it keeps the
     * resolve off the whole-line cell scalar (stale on >64K lines) */
    uint32_t last = br->count - 1;
    if (cell >= br->pts[last].cell) {
        *out_byte = lb.len;
        return true;
    }
    if (cell == 0) {
        *out_byte = 0;
        return true;
    }

    uint32_t k   = point_of_cell(br, cell);
    uint32_t off = br->pts[k].byte;
    uint32_t at  = br->pts[k].cell;
    for (;;) {
        BrdCluster c;
        if (!brd_cluster_next(lb.ptr, lb.len, off, w->tab_size, at, &c))
            break;
        uint32_t end_cell = at + (uint32_t)c.cells;
        if (cell < end_cell) {
            BrdCmapEntry e = {
                .byte_off   = off,
                .byte_len   = c.byte_len,
                .first_cell = at,
                .cells      = c.cells,
            };
            *out_byte = brd_cmap_byte_at(&e, cell);
            return true;
        }
        off = off + c.byte_len;
        at  = end_cell;
    }
    *out_byte = lb.len;
    return true;
}

bool brd_wrap_snap_byte(BrdWrap *w, BrdDoc *doc, int line, uint32_t byte,
                        uint32_t *out_byte, uint32_t *out_cell)
{
    if (!out_byte || !out_cell) return false;
    uint32_t cell;
    if (!brd_wrap_byte_cell(w, doc, line, byte, &cell)) return false;
    uint32_t snapped;
    if (!brd_wrap_cell_col(w, doc, line, cell, &snapped)) return false;
    *out_byte = snapped;
    *out_cell = cell;
    return true;
}

bool brd_wrap_visual_to_row(BrdWrap *w, BrdDoc *doc, int64_t vrow,
                            BrdWrapRow *out)
{
    if (!w || !doc || !out || w->line_count <= 0 || w->total == 0)
        return false;

    if (vrow < 0) vrow = 0;
    if ((uint64_t)vrow >= w->total) vrow = (int64_t)(w->total - 1);

    uint64_t before = 0;
    uint32_t b = fw_lower_u64(w->fw_rows, w->nblocks, (uint64_t)vrow, &before);
    if (b >= w->nblocks) {   /* defensive: sums disagree with the total */
        b = w->nblocks - 1;
        before = w->total - w->blocks[b].sum;
    }

    int      line = (int)fw_prefix_u32(w->fw_cnt, b);
    uint64_t acc  = before;
    for (uint32_t off = 0; off < w->blocks[b].count; off++) {
        uint32_t r = value_rows(w->blocks[b].rows[off]);
        if ((uint64_t)vrow < acc + r) {
            uint32_t local = (uint32_t)((uint64_t)vrow - acc);
            bool measured = brd_wrap_ensure_line(w, doc, line);
            WrapBreaks *br = (measured && w->blocks[b].breaks)
                             ? w->blocks[b].breaks[off] : NULL;
            if (!br || br->count < 2) {
                uint32_t cells = brd_grid_line_cells(doc, line);
                out->line       = line;
                out->row        = 0;
                out->start_cell = 0;
                out->end_cell   = cells;
                out->start_byte = 0;
                out->end_byte   = brd_doc_line_len(doc, line);
                return true;
            }
            uint32_t rows = br->count - 1;
            if (local >= rows) local = rows - 1;
            out->line       = line;
            out->row        = local;
            out->start_cell = br->pts[local].cell;
            out->end_cell   = br->pts[local + 1].cell;
            out->start_byte = br->pts[local].byte;
            out->end_byte   = br->pts[local + 1].byte;
            return true;
        }
        acc += r;
        line++;
    }
    return false;
}

/* ── background refinement ────────────────────────────────────────── */

static bool line_is_estimate(const BrdWrap *w, int line)
{
    uint32_t off;
    uint32_t b = block_of_line(w, line, &off);
    return w->blocks[b].rows[off] == WRAP_EST;
}

/* Start measuring `line` from its first cluster; the points live in
 * w->scratch until scan_finish() installs them. */
static bool scan_begin(BrdWrap *w, BrdDoc *doc, int line)
{
    WrapPoint start = { 0, 0 };
    w->scan_active   = false;
    w->scan_n        = 0;
    if (!scratch_push(w, &w->scan_n, start)) return false;
    w->scan_line     = line;
    w->scan_version  = doc->content_version;
    w->scan_off      = 0;
    w->scan_cell     = 0;
    w->scan_row_cell = 0;
    w->scan_row_byte = 0;
    w->scan_have_opp = false;
    w->scan_active   = true;
    atomic_fetch_add_explicit(&g_walk.walks, 1, memory_order_relaxed);
    return true;
}

/* Continue the pending walk within a cluster budget. *finished reports the
 * end of the line; *used counts decoded clusters. False only on OOM. */
static bool scan_chunk(BrdWrap *w, BrdDoc *doc, uint32_t cap,
                       uint32_t *used, bool *finished)
{
    *used     = 0;
    *finished = false;
    BrdLineBytes lb = brd_doc_line_bytes(doc, w->scan_line);
    uint32_t off  = w->scan_off;
    uint32_t cell = w->scan_cell;
    bool stopped  = false;   /* decode failure: finish at the current point */

    while (off < lb.len && *used < cap) {
        BrdCluster c;
        if (!brd_cluster_next(lb.ptr, lb.len, off, w->tab_size, cell, &c)) {
            stopped = true;
            break;
        }
        (*used)++;
        atomic_fetch_add_explicit(&g_walk.walk_clusters, 1, memory_order_relaxed);
        uint32_t end_cell = cell + (uint32_t)c.cells;
        WrapPoint p;
        if (wrap_row_break(w->width, w->scan_row_cell, w->scan_row_byte,
                           cell, off, end_cell, w->scan_have_opp,
                           w->scan_opp_cell, w->scan_opp_byte, &p)) {
            if (!scratch_push(w, &w->scan_n, p)) return false;
            w->scan_row_cell = p.cell;
            w->scan_row_byte = p.byte;
            w->scan_have_opp = false;
            off  = p.byte;
            cell = p.cell;
            continue;
        }
        off  += c.byte_len;
        cell  = end_cell;
        if (wrap_break_opportunity(&c, lb.ptr, off)) {
            w->scan_have_opp = true;
            w->scan_opp_cell = cell;
            w->scan_opp_byte = off;
        }
    }

    w->scan_off  = off;
    w->scan_cell = cell;
    if (!stopped && off < lb.len) return true;   /* budget exhausted */
    WrapPoint endp = { cell, off };
    if (!scratch_push(w, &w->scan_n, endp)) return false;
    *finished = true;
    return true;
}

/* Install the completed walk exactly like a synchronous measure. A line
 * whose breaks would cross the byte budget stays an estimate and latches
 * the background scan: the layout degrades instead of growing without
 * bound, and latched scans stop until something frees bytes. */
static bool scan_finish(BrdWrap *w, BrdDoc *doc)
{
    uint32_t n = w->scan_n;
    w->scan_active = false;
    if (n < 2) return true;                    /* defensive: nothing walked */
    uint32_t rows = n - 1;
    WrapBreaks *br = NULL;
    if (rows > 1) {
        uint64_t need = sizeof(WrapBreaks) + (uint64_t)n * sizeof(WrapPoint);
        if (w->bytes + need > w->budget) {
            w->scan_blocked = true;
            return true;
        }
        br = breaks_alloc(n);
        if (!br) return false;
        memcpy(br->pts, w->scratch, (size_t)n * sizeof *br->pts);
    }
    uint32_t off;
    uint32_t b = block_of_line(w, w->scan_line, &off);
    if (!block_set_breaks(w, b, off, br)) return false;
    w->blocks[b].rows[off] = rows - 1;
    block_apply(w, b, (int64_t)rows - 1, 0);

    brd_cells_publish(doc, w->scan_line, w->scan_cell);
    atomic_fetch_add_explicit(&g_walk.ensure_line_measures, 1,
                          memory_order_relaxed);
    return true;
}

bool brd_wrap_scan_step(BrdWrap *w, BrdDoc *doc, uint32_t lines_cap,
                        uint32_t clusters_cap, bool *done)
{
    if (done) *done = false;
    if (!w || !doc || w->line_count <= 0) {
        if (done) *done = true;
        return true;
    }
    if (w->scan_blocked) {
        if (w->bytes <= w->budget) w->scan_blocked = false;
        else {
            if (done) *done = true;   /* over budget: nothing left to do */
            return true;
        }
    }
    if (lines_cap == 0) lines_cap = 1;

    uint32_t budget     = clusters_cap ? clusters_cap : UINT32_MAX;
    uint32_t done_lines = 0;

    while (done_lines < lines_cap) {
        if (w->scan_active
            && (w->scan_version != doc->content_version
                || w->scan_line < 0
                || w->scan_line >= doc->line_count
                || !line_is_estimate(w, w->scan_line)))
            scan_cancel(w);       /* the layout moved on: restart later */
        if (!w->scan_active) {
            int r = w->scan_row;
            while (r < w->line_count) {
                atomic_fetch_add_explicit(&g_walk.scan_probes, 1,
                                          memory_order_relaxed);
                if (line_is_estimate(w, r)) break;
                r++;
            }
            if (r >= w->line_count) {
                w->scan_row = w->line_count;
                if (done) *done = true;
                return true;
            }
            w->scan_row = r;
            if (!scan_begin(w, doc, r)) return false;
        }
        uint32_t used = 0;
        bool finished = false;
        if (!scan_chunk(w, doc, budget, &used, &finished)) {
            scan_cancel(w);
            return false;   /* out of memory: retry on the next tick */
        }
        budget = used >= budget ? 0 : budget - used;
        if (!finished) return true;     /* budget exhausted inside the line */
        int line = w->scan_line;
        if (!scan_finish(w, doc)) return false;
        if (w->scan_blocked) {
            /* the line stayed an estimate: the pass cannot converge */
            if (done) *done = true;
            return true;
        }
        w->scan_row = line + 1;
        done_lines++;
        if (budget == 0) return true;
    }
    return true;
}
