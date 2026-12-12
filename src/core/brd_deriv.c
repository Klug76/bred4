#include "brd_deriv.h"
#include "brd_cluster.h"
#include "brd_oom.h"
#include <stdlib.h>

BrdDeriv *brd_deriv_new(BrdDoc *doc)
{
    BrdDeriv *d = (BrdDeriv *)calloc(1, sizeof *d);
    if (!d) return NULL;
    d->version  = doc->content_version;
    d->tab_size = doc->tab_size;
    doc->deriv_bytes += sizeof *d;
    return d;
}

BrdDeriv *brd_deriv_ensure(BrdDoc *doc, int row, uint32_t len)
{
    if (!doc || row < 0 || row >= doc->line_count) return NULL;
    BrdLine *line = brd_doc_line(doc, row);
    if (!line) return NULL;
    if (line->deriv) return line->deriv;
    if (len <= BRD_GRID_LINE_LIMIT) return NULL;
    line->deriv = brd_deriv_new(doc);
    if (line->deriv) doc->deriv_count++;
    return line->deriv;
}

void brd_deriv_destroy(BrdDeriv *d)
{
    if (!d) return;
    free(d->clusters);
    free(d->marks);
    free(d);
}

size_t brd_deriv_bytes(const BrdDeriv *d)
{
    if (!d) return 0;
    return sizeof *d
         + (size_t)d->cap * sizeof(BrdCmapEntry)
         + (size_t)d->mark_cap * sizeof(BrdGridMark);
}

/* ── eviction ──────────────────────────────────────────────────────── */

static uint32_t evict_watermark_rows;   /* 0 = BRD_DERIV_WATERMARK_ROWS */
static uint64_t evict_budget_bytes;     /* 0 = BRD_DERIV_BYTES_MAX      */

void brd_deriv_debug_set_watermark(uint32_t rows)
{
    evict_watermark_rows = rows;
}

void brd_deriv_debug_set_byte_budget(uint64_t bytes)
{
    evict_budget_bytes = bytes;
}

static uint32_t evict_limit(void)
{
    return evict_watermark_rows ? evict_watermark_rows
                                : BRD_DERIV_WATERMARK_ROWS;
}

static uint64_t evict_byte_limit(void)
{
    return evict_budget_bytes ? evict_budget_bytes : BRD_DERIV_BYTES_MAX;
}

uint64_t brd_doc_deriv_bytes(const BrdDoc *doc)
{
    return doc ? doc->deriv_bytes : 0;
}

static bool evict_keeps(const BrdDerivBand *bands, int band_count, int row)
{
    for (int i = 0; i < band_count; i++) {
        if (row >= bands[i].first - BRD_DERIV_EVICT_MARGIN
            && row <= bands[i].last + BRD_DERIV_EVICT_MARGIN) return true;
    }
    return false;
}

int brd_doc_deriv_evict(BrdDoc *doc, const BrdDerivBand *bands,
                        int band_count, int max_rows)
{
    if (!doc || max_rows <= 0 || doc->line_count <= 0) return 0;
    int limit = (int)evict_limit();
    uint64_t byte_limit = evict_byte_limit();
    if (doc->deriv_count <= limit && doc->deriv_bytes <= byte_limit) return 0;
    if (doc->deriv_evict_row >= doc->line_count) doc->deriv_evict_row = 0;

    int evicted = 0, looked = 0;
    while (looked < max_rows
           && (doc->deriv_count > limit || doc->deriv_bytes > byte_limit)) {
        int row = doc->deriv_evict_row;
        BrdLine *line = brd_doc_line(doc, row);
        if (line->deriv && !evict_keeps(bands, band_count, row)
            && brd_doc_line_len(doc, row) <= BRD_DERIV_EVICT_MAX_BYTES) {
            doc->deriv_count--;
            doc->deriv_bytes -= brd_deriv_bytes(line->deriv);
            brd_deriv_destroy(line->deriv);
            line->deriv = NULL;
            evicted++;
        }
        doc->deriv_evict_row = row + 1 >= doc->line_count ? 0 : row + 1;
        looked++;
    }
    return evicted;
}

void brd_deriv_mark_record(BrdDoc *doc, BrdDeriv *d,
                           uint32_t cell, uint32_t byte)
{
    if (cell == 0) return;
    if (d->mark_count
        && cell <= d->marks[d->mark_count - 1].cell + BRD_GRID_MARK_CELLS / 2)
        return;   /* dense enough — only milestone gaps are recorded */

    if (d->mark_count == d->mark_cap) {
        uint32_t cap = d->mark_cap ? d->mark_cap * 2 : 16;
        BrdGridMark *m = (BrdGridMark *)realloc(d->marks,
                                                (size_t)cap * sizeof *m);
        if (!m) {
            brd_oom_report("malloc", "brd_deriv.marks",
                           (size_t)cap * sizeof *m, NULL);
            return;
        }
        if (doc)
            doc->deriv_bytes += (uint64_t)(cap - d->mark_cap) * sizeof *m;
        d->marks    = m;
        d->mark_cap = cap;
    }
    d->marks[d->mark_count].cell = cell;
    d->marks[d->mark_count].byte = byte;
    d->mark_count++;
}

bool brd_cluster_walk(const BrdLineBytes *lb,
                      uint32_t seed_byte, uint32_t seed_cell,
                      uint32_t target_byte, uint32_t max_clusters,
                      int tab_size, BrdDoc *doc, BrdDeriv *marks,
                      BrdClusterHit *out, uint32_t *out_walked)
{
    if (out_walked) *out_walked = 0;
    if (!lb || !out || !lb->ptr) return false;
    if (target_byte > lb->len) target_byte = lb->len;
    if (seed_byte > target_byte) {
        seed_byte = 0;
        seed_cell = 0;
    }

    uint32_t off = seed_byte, cell = seed_cell, walked = 0;
    while (off < target_byte) {
        BrdCluster c;
        if (!brd_cluster_next(lb->ptr, lb->len, off, tab_size, cell, &c))
            break;
        uint32_t step_byte = off;
        uint32_t step_cell = cell;
        off  += c.byte_len;
        cell += c.cells;
        walked++;
        if (out_walked) *out_walked = walked;
        if (walked > max_clusters) return false;
        if (marks) brd_deriv_mark_record(doc, marks, cell, off);
        if (off > target_byte) {
            out->byte     = step_byte;
            out->byte_len = c.byte_len;
            out->cell     = step_cell;
            out->cells    = c.cells;
            return true;
        }
    }
    out->byte     = off;
    out->byte_len = 0;
    out->cell     = cell;
    out->cells    = 0;
    return true;
}

void brd_deriv_seed(BrdDoc *doc, int row, uint32_t col,
                    uint32_t *out_byte, uint32_t *out_cell)
{
    uint32_t byte = 0, cell = 0;
    if (doc && row >= 0 && row < doc->line_count) {
        uint32_t ck_byte, ck_cell;
        if (brd_deriv_known_cell(doc, row, &ck_byte, &ck_cell)
            && ck_byte <= col) {
            byte = ck_byte;
            cell = ck_cell;
        }

        BrdLine *line = brd_doc_line(doc, row);
        BrdDeriv *map = line ? line->deriv : NULL;
        if (map && map->version == doc->content_version
            && map->tab_size == doc->tab_size && map->mark_count) {
            uint32_t lo = 0, hi = map->mark_count;
            while (lo < hi) {
                uint32_t mid = lo + (hi - lo) / 2;
                if (map->marks[mid].byte <= col) lo = mid + 1;
                else                             hi = mid;
            }
            BrdLineBytes lb = brd_doc_line_bytes(doc, row);
            while (lo > 0) {
                const BrdGridMark *m = &map->marks[lo - 1];
                if (m->byte <= byte) break;
                if (brd_deriv_boundary_at(&lb, m->byte)) {
                    byte = m->byte;
                    cell = m->cell;
                    break;
                }
                lo--;
            }
        }
    }
    if (out_byte) *out_byte = byte;
    if (out_cell) *out_cell = cell;
}

void brd_deriv_note_cell(BrdDoc *doc, int row, uint32_t byte, uint32_t cell)
{
    if (!doc || row < 0 || row >= doc->line_count) return;
    BrdLine *line = brd_doc_line(doc, row);
    if (!line) return;
    uint32_t len = brd_doc_line_len(doc, row);
    if (byte > len) return;
    BrdDeriv *d = brd_deriv_ensure(doc, row, len);
    if (!d) return;
    d->ck_byte  = byte;
    d->ck_cell  = cell;
    d->ck_valid = true;
}

bool brd_deriv_boundary_at(const BrdLineBytes *lb, uint32_t byte)
{
    if (!lb || !lb->ptr || byte > lb->len) return false;
    if (byte == 0 || byte == lb->len) return true;
    if ((lb->ptr[byte] & 0xC0) == 0x80) return false;
    uint32_t cp = brd_sesc_cp_at(lb->ptr + byte, lb->len - byte);
    return !brd_cluster_cp_joins_left(cp);
}

/* A checkpoint claims a cluster boundary: the byte must still fit the
 * line and must not continue or join the preceding cluster. */
static bool ck_boundary_ok(const BrdDoc *doc, int row, const BrdDeriv *d)
{
    if (!d->ck_valid) return false;
    BrdLineBytes lb = brd_doc_line_bytes((BrdDoc *)doc, row);
    return brd_deriv_boundary_at(&lb, d->ck_byte);
}

bool brd_deriv_known_cell(BrdDoc *doc, int row, uint32_t *out_byte,
                          uint32_t *out_cell)
{
    if (!doc || row < 0 || row >= doc->line_count) return false;
    BrdLine *line = brd_doc_line(doc, row);
    BrdDeriv *d = line ? line->deriv : NULL;
    if (!d || !d->ck_valid) return false;
    if (!ck_boundary_ok(doc, row, d)) {
        d->ck_valid = false;
        return false;
    }
    if (out_byte) *out_byte = d->ck_byte;
    if (out_cell) *out_cell = d->ck_cell;
    return true;
}

void brd_deriv_forget_cell(BrdDoc *doc, int row)
{
    if (!doc || row < 0 || row >= doc->line_count) return;
    BrdLine *line = brd_doc_line(doc, row);
    if (line && line->deriv) line->deriv->ck_valid = false;
}

void brd_deriv_forget_marks(BrdDoc *doc, int row)
{
    if (!doc || row < 0 || row >= doc->line_count) return;
    BrdLine *line = brd_doc_line(doc, row);
    if (line && line->deriv) line->deriv->mark_count = 0;
}

void brd_deriv_note_edit(BrdDoc *doc, int row, uint32_t edit_byte,
                         uint32_t old_len, uint32_t new_len,
                         int64_t delta_cells, uint32_t stable_byte)
{
    if (!doc || row < 0 || row >= doc->line_count) return;
    BrdLine *line = brd_doc_line(doc, row);
    BrdDeriv *d = line->deriv;
    if (!d) return;

    /* The checkpoint is row-local and independent of the map version:
     * translate it before the map-skipped-edit early return below. */
    if (d->ck_valid) {
        uint32_t ck_old_end = edit_byte + old_len;
        if (d->ck_byte <= edit_byte) {
            /* boundary at or before the edit keeps its byte and cell */
        } else if (d->ck_byte < ck_old_end) {
            d->ck_valid = false;   /* inside the replaced bytes */
        } else {
            int64_t nb = (int64_t)d->ck_byte + (int64_t)new_len
                       - (int64_t)old_len;
            if (stable_byte == UINT32_MAX || nb < (int64_t)stable_byte
                || nb < 0) {
                d->ck_valid = false;
            } else {
                int64_t nc = (int64_t)d->ck_cell + delta_cells;
                if (nc < 0) {
                    d->ck_valid = false;
                } else {
                    d->ck_byte = (uint32_t)nb;
                    d->ck_cell = (uint32_t)nc;
                }
            }
        }
    }

    /* the landmarks are valid only for the content version they were
     * recorded at; a map that skipped an edit has no usable landmarks */
    if (d->version != doc->content_version - 1) {
        d->mark_count = 0;
        d->count  = 0;
        d->whole  = false;
        d->version = doc->content_version;
        return;
    }

    int64_t  delta_byte = (int64_t)new_len - (int64_t)old_len;
    uint32_t old_end    = edit_byte + old_len;
    uint32_t keep = 0;
    for (uint32_t i = 0; i < d->mark_count; i++) {
        uint32_t b = d->marks[i].byte;
        if (b <= edit_byte) {
            d->marks[keep++] = d->marks[i];
            continue;
        }
        if (b < old_end) continue;      /* inside the replaced bytes */
        int64_t nb = (int64_t)b + delta_byte;
        if (stable_byte == UINT32_MAX
            || nb < (int64_t)stable_byte)   /* shift not uniform yet */
            continue;
        int64_t nc = (int64_t)d->marks[i].cell + delta_cells;
        if (nb < 0 || nc < 0) continue;
        d->marks[keep].byte = (uint32_t)nb;
        d->marks[keep].cell = (uint32_t)nc;
        keep++;
    }
    d->mark_count = keep;
    d->version    = doc->content_version;
    /* entries are stale, landmarks are not: a rebuild seeded from a
     * landmark walks at most one BRD_GRID_MARK_CELLS window */
    d->count  = 0;
    d->whole  = false;
}
