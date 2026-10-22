#include "brd_grid.h"
#include "brd_wtf8.h"
#include "brd_oom.h"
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

void brd_deriv_destroy(BrdDeriv *d)
{
    if (!d) return;
    free(d->clusters);
    free(d->mark_cell);
    free(d->mark_byte);
    free(d);
}

/* ── landmarks: byte offsets at cell milestones of long lines ───────── */

static void mark_clear(BrdDeriv *d)
{
    d->mark_count = 0;
}

static void mark_record(BrdDeriv *d, uint32_t cell, uint32_t byte_off)
{
    if (cell == 0) return;
    if (d->mark_count
        && cell <= d->mark_cell[d->mark_count - 1] + BRD_GRID_MARK_CELLS / 2)
        return;   /* dense enough — only milestone gaps are recorded */

    if (d->mark_count == d->mark_cap) {
        uint32_t cap = d->mark_cap ? d->mark_cap * 2 : 16;
        uint32_t *pc = (uint32_t *)realloc(d->mark_cell, cap * 4);
        uint32_t *pb = (uint32_t *)realloc(d->mark_byte, cap * 4);
        if (!pc || !pb) {
            brd_oom_report("malloc", "brd_grid.marks", (size_t)cap * 4, NULL);
            free(pc);
            free(pb);
            return;
        }
        d->mark_cell = pc;
        d->mark_byte = pb;
        d->mark_cap  = cap;
    }
    d->mark_cell[d->mark_count] = cell;
    d->mark_byte[d->mark_count] = byte_off;
    d->mark_count++;
}

static void mark_seed(BrdDeriv *d, uint32_t target_cell,
                      uint32_t *off, uint32_t *cell)
{
    /* last mark at or before the target window; keeps a thumb-jump walk
     * within BRD_GRID_MARK_CELLS instead of the whole prefix */
    uint32_t lo = 0, hi = d->mark_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (d->mark_cell[mid] <= target_cell) lo = mid + 1;
        else                                  hi = mid;
    }
    if (lo == 0) return;
    uint32_t m_cell = d->mark_cell[lo - 1];
    if (m_cell > *cell) {
        *cell = m_cell;
        *off  = d->mark_byte[lo - 1];
    }
}

/* ── map build ───────────────────────────────────────────────────────── */

static bool deriv_push(BrdDeriv *d, const BrdCmapEntry *e)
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
        d->clusters = p;
        d->cap      = cap;
    }
    d->clusters[d->count++] = *e;
    return true;
}

static bool push_entry(BrdDeriv *d, uint32_t off, uint32_t cell,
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
    if (!deriv_push(d, &e)) {
        d->tab_size = 0;   /* never matches: force a full rebuild */
        return false;
    }
    return true;
}

static bool rebuild_map(BrdDoc *doc, int row, BrdDeriv *d,
                        uint32_t first, uint32_t span)
{
    BrdCmapEntry *old      = d->clusters;
    uint32_t      old_count = d->count;
    bool old_usable = old && old_count > 0
        && d->version == doc->content_version
        && d->tab_size == BRD_TAB_SIZE;
    if (d->version != doc->content_version)
        mark_clear(d);   /* landmarks died with the edited content     */

    BrdLineBytes lb = brd_doc_line_bytes(doc, row);

    uint32_t win_first = first > MAP_BACK_MARGIN ? first - MAP_BACK_MARGIN : 0;
    uint32_t win_last  = first + span + MAP_FWD_MARGIN;

    uint32_t off = 0, cell = 0;
    if (old_usable && old[0].first_cell <= win_first) {
        uint32_t lo = 0, hi = old_count;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            if (old[mid].first_cell <= win_first) lo = mid + 1;
            else                                  hi = mid;
        }
        off  = old[lo - 1].byte_off;
        cell = old[lo - 1].first_cell;
    }
    /* landmark seeding: a thumb-jump's walk must not rescan the prefix */
    if (d->mark_count)
        mark_seed(d, win_first, &off, &cell);
    if (off == 0 && cell == 0)
        mark_clear(d);

    d->count     = 0;
    d->whole     = lb.len <= BRD_GRID_LINE_LIMIT;
    d->all_simple = true;
    d->version   = doc->content_version;
    d->tab_size  = BRD_TAB_SIZE;

    BrdCluster c;
    while (off < lb.len
           && brd_cluster_next(lb.ptr, lb.len, off, BRD_TAB_SIZE, cell, &c)) {
        mark_record(d, cell, off);
        uint32_t end_cell = cell + c.cells;
        if (!d->whole && end_cell <= win_first) {
            off  += c.byte_len;
            cell  = end_cell;
            continue;
        }
        uint32_t cp = brd_wtf8_cp_at(lb.ptr + off, lb.len - off);
        if (!push_entry(d, off, cell, &c, cp)) return false;
        off  += c.byte_len;
        cell  = end_cell;
        if (!d->whole && cell >= win_last) break;
    }
    /* only a map built from cell 0 covers the whole line */
    if (off >= lb.len && d->count > 0 && d->clusters[0].first_cell == 0)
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

BrdDeriv *brd_grid_ensure_map(BrdDoc *doc, int row, uint32_t first, uint32_t span)
{
    if (row < 0 || row >= doc->line_count) return NULL;
    BrdLine *line = brd_doc_line(doc, row);

    if (!line->deriv) {
        line->deriv = (BrdDeriv *)calloc(1, sizeof(BrdDeriv));
        if (!line->deriv) {
            brd_oom_report("malloc", "brd_grid.ensure_map", sizeof(BrdDeriv), NULL);
            return NULL;
        }
    }
    BrdDeriv *d = line->deriv;

    bool valid = (line->flags & BRD_LF_DERIV_STALE) == 0
        && d->version == doc->content_version
        && d->tab_size == BRD_TAB_SIZE
        && (d->whole || d->count > 0);
    if (valid && map_covers(d, first, span)) return d;

    if (!rebuild_map(doc, row, d, first, span)) return NULL;
    line->flags &= (uint8_t)~BRD_LF_DERIV_STALE;
    return d;
}

BrdDeriv *brd_grid_ensure_map_whole(BrdDoc *doc, int row)
{
    return brd_grid_ensure_map(doc, row, 0, 0);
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
    if (!(line->flags & BRD_LF_CELLS_STALE)
        && line->cells != BRD_CELLS_UNKNOWN)
        return line->cells;

    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    uint32_t off = 0, cell = 0;
    BrdCluster c;
    while (off < lb.len
           && brd_cluster_next(lb.ptr, lb.len, off, BRD_TAB_SIZE, cell, &c)) {
        off += c.byte_len;
        cell += c.cells;
    }
    line->cells = cell;
    line->flags &= (uint8_t)~BRD_LF_CELLS_STALE;
    return cell;
}

uint32_t brd_grid_cell_of_col(BrdDoc *doc, int row, uint32_t col)
{
    /* exact cell coordinate of a byte column for cols outside a
     * windowed map: walk clusters from the nearest landmark at or
     * before col, bounded by the mark spacing; milestones passed on
     * the way are recorded so repeated lookups get cheaper. A col
     * inside a cluster resolves to that cluster's start cell (same
     * contract as the in-slice col_to_x). */
    if (col == 0) return 0;
    BrdLine *line = brd_doc_line(doc, row);
    if (!line) return 0;
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (!lb.ptr || col >= lb.len) return brd_grid_line_cells(doc, row);

    uint32_t byte = 0, cell = 0;
    BrdDeriv *d = line->deriv;
    if (d && d->mark_count) {
        uint32_t lo = 0, hi = d->mark_count;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            if (d->mark_byte[mid] <= col) lo = mid + 1;
            else                          hi = mid;
        }
        if (lo > 0) {
            byte = d->mark_byte[lo - 1];
            cell = d->mark_cell[lo - 1];
        }
    }

    uint32_t off = byte;
    for (;;) {
        if (off >= col) break;
        BrdCluster c;
        if (!brd_cluster_next(lb.ptr, lb.len, off, BRD_TAB_SIZE, cell, &c))
            break;
        uint32_t step_start = cell;
        off += c.byte_len;
        cell += c.cells;
        if (d) mark_record(d, cell, off);
        if (off > col) return step_start;
    }
    return cell;
}

void brd_grid_recompute_max_cells(BrdDoc *doc)
{
    uint32_t c, m = 0;
    int arg = -1;
    for (int row = 0; row < doc->line_count; row++) {
        c = brd_grid_line_cells(doc, row);
        if (c > m) { m = c; arg = row; }
    }
    doc->max_cells       = m;
    doc->max_cells_row   = arg;
    doc->max_scan_active = false;   /* fresh document state */
}

/* ── slice -> UTF-16 ─────────────────────────────────────────────────── */

static void put_u16(uint16_t *out, uint32_t *n, uint32_t cp)
{
    if (cp <= 0xFFFFu) {
        out[(*n)++] = (uint16_t)cp;
    } else {
        cp -= 0x10000u;
        out[(*n)++] = (uint16_t)(0xD800u + (cp >> 10));
        out[(*n)++] = (uint16_t)(0xDC00u + (cp & 0x3FFu));
    }
}

/* Default-ignorable characters with no glyph of their own; as cluster
 * bases they draw nothing, so show-invisibles swaps in U+FFFD. When
 * attached to a base they are shaped by DWrite and never substituted. */
static bool cp_is_invis_base(uint32_t cp)
{
    return cp == 0x200Cu || cp == 0x200Du || cp == 0xFEFFu
        || (cp >= 0xFE00u && cp <= 0xFE0Fu);
}

uint32_t brd_grid_slice_to_utf16(const uint8_t *text, uint32_t len,
                                 uint32_t cell_col, bool show_invis,
                                 uint16_t *out16,
                                 BrdSliceCluster *out_cl, uint32_t max_cl)
{
    uint32_t off = 0, u16 = 0, n = 0, cell = cell_col;
    BrdCluster c;
    while (off < len && n < max_cl
           && brd_cluster_next(text, len, off, BRD_TAB_SIZE, cell, &c)) {
        uint32_t cp   = brd_wtf8_cp_at(text + off, len - off);
        uint32_t cpos = u16;

        if (c.kind == BRD_CLUSTER_ESCAPE) {
            put_u16(out16, &u16, 0xFFFDu);
        } else if (cp == 0x09u) {
            put_u16(out16, &u16, show_invis ? 0x2192u : 0x09u);
        } else if (show_invis && cp_is_invis_base(cp)) {
            put_u16(out16, &u16, 0xFFFDu);
        } else if (cp == 0x20u) {
            put_u16(out16, &u16, show_invis ? 0x00B7u : 0x20u);
        } else {
            put_u16(out16, &u16, cp);
        }
        uint32_t p = off + brd_wtf8_seq_len(text + off, len - off);
        while (p < off + c.byte_len) {
            put_u16(out16, &u16, brd_wtf8_cp_at(text + p, len - p));
            p += brd_wtf8_seq_len(text + p, len - p);
        }

        out_cl[n].byte_off = off;
        out_cl[n].u16_off  = cpos;
        out_cl[n].u16_len  = (uint16_t)(u16 - cpos);
        out_cl[n].kind     = c.kind;
        out_cl[n].comp_count = c.comp_count;
        if (c.comp_count) {
            memcpy(out_cl[n].comp_cells, c.comp_cells,
                   c.comp_count * sizeof(out_cl[n].comp_cells[0]));
            memcpy(out_cl[n].comp_u16, c.comp_u16,
                   c.comp_count * sizeof(out_cl[n].comp_u16[0]));
        }
        out_cl[n].marker   = 0;
        if (show_invis && c.kind != BRD_CLUSTER_ESCAPE) {
            if (cp == 0x09u)                        out_cl[n].marker = 2;
            else if (cp == 0x20u)                   out_cl[n].marker = 1;
            else if (cp_is_invis_base(cp))          out_cl[n].marker = 3;
        }
        n++;

        cell += c.cells;
        off  += c.byte_len;
    }
    return n;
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
    if (!d || d->count == 0) return 0;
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
        uint32_t mid = lo + (hi - lo) / 2;
        if (d->clusters[mid].first_cell <= cell) lo = mid + 1;
        else                                     hi = mid;
    }
    const BrdCmapEntry *e = &d->clusters[lo - 1];
    return cell < e->first_cell + e->cells ? e->byte_off : UINT32_MAX;
}

uint32_t brd_grid_col_of_cell(BrdDoc *doc, int row, int32_t cell)
{
    if (cell <= 0) return 0;
    if (row < 0 || row >= doc->line_count) return UINT32_MAX;
    uint32_t cells = brd_grid_line_cells(doc, row);
    if ((uint32_t)cell >= cells)
        return brd_doc_line_len(doc, row);

    /* anchor the map window at the goal: [cell-1024, cell+256] always
     * covers the (much narrower) cluster containing it */
    BrdDeriv *d = brd_grid_ensure_map(doc, row, (uint32_t)cell, 0);
    if (!d || d->count == 0) return UINT32_MAX;

    uint32_t lo = 0, hi = d->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (d->clusters[mid].first_cell <= (uint32_t)cell) lo = mid + 1;
        else                                               hi = mid;
    }
    const BrdCmapEntry *e = &d->clusters[lo - 1];
    uint32_t into = (uint32_t)cell - e->first_cell;
    if (2 * into < e->cells) return e->byte_off;
    return e->byte_off + e->byte_len;
}