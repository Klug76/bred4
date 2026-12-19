#include "brd_edit_state_internal.h"

#include "brd_cluster.h"
#include "brd_grid.h"
#include "brd_oom.h"
#include "brd_sesc.h"

#include <stdlib.h>
#include <string.h>

/* ── block selection (T1.3) ─────────────────────────────────────────── */

/* BLOCK (cell-rectangle) geometry and edits. A rectangle is only cells in
 * BrdView.blk_*; byte spans are derived per row on demand, so tabs and
 * wide clusters keep the E4 rules: tabs are split into spaces at the
 * rectangle edge and a partially selected wide glyph is excluded whole. */

typedef struct {
    uint8_t *p;
    size_t   len, cap;
} EsByteBuf;

static bool es_bb_reserve(EsByteBuf *b, size_t extra)
{
    if (b->len + extra <= b->cap) return true;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < b->len + extra) cap *= 2;
    uint8_t *p = (uint8_t *)realloc(b->p, cap);
    if (!p) {
        brd_oom_report("malloc", "brd_block.buf", cap, NULL);
        return false;
    }
    b->p = p;
    b->cap = cap;
    return true;
}

static bool es_bb_add(EsByteBuf *b, const uint8_t *p, size_t n)
{
    if (n == 0) return true;
    if (!es_bb_reserve(b, n)) return false;
    memcpy(b->p + b->len, p, n);
    b->len += n;
    return true;
}

static bool es_bb_spaces(EsByteBuf *b, size_t n)
{
    if (n == 0) return true;
    if (!es_bb_reserve(b, n)) return false;
    memset(b->p + b->len, ' ', n);
    b->len += n;
    return true;
}

static bool es_bb_eol(EsByteBuf *b, BrdEol eol)
{
    static const uint8_t crlf[2] = { 0x0D, 0x0A };
    if (eol == BRD_EOL_CRLF || eol == BRD_EOL_NONE)
        return es_bb_add(b, crlf, 2);
    return es_bb_add(b,
                     (const uint8_t *)(eol == BRD_EOL_CR ? "\r" : "\n"), 1);
}

typedef struct {
    int32_t  row;
    uint32_t col, old_len, new_len;
    size_t   new_off;
} EsPendingSpan;

typedef struct {
    EsPendingSpan *v;
    int            count, cap;
    uint8_t       *arena;
    size_t         arena_len, arena_cap;
} EsSpanSet;

static void es_span_set_free(EsSpanSet *s)
{
    free(s->v);
    free(s->arena);
    memset(s, 0, sizeof *s);
}

static bool es_span_set_add(EsSpanSet *s, int row, uint32_t col,
                            uint32_t old_len, const uint8_t *new_bytes,
                            uint32_t new_len)
{
    if (new_len) {
        if (s->arena_len + new_len > s->arena_cap) {
            size_t cap = s->arena_cap ? s->arena_cap : 256;
            while (cap < s->arena_len + new_len) cap *= 2;
            uint8_t *p = (uint8_t *)realloc(s->arena, cap);
            if (!p) {
                brd_oom_report("malloc", "brd_block.spans", cap, NULL);
                return false;
            }
            s->arena = p;
            s->arena_cap = cap;
        }
        memcpy(s->arena + s->arena_len, new_bytes, new_len);
    }
    if (s->count == s->cap) {
        int cap = s->cap ? s->cap * 2 : 8;
        EsPendingSpan *v = (EsPendingSpan *)realloc(
            s->v, (size_t)cap * sizeof *v);
        if (!v) {
            brd_oom_report("malloc", "brd_block.spans",
                           (size_t)cap * sizeof *v, NULL);
            return false;
        }
        s->v = v;
        s->cap = cap;
    }
    EsPendingSpan *ps = &s->v[s->count++];
    ps->row = row;
    ps->col = col;
    ps->old_len = old_len;
    ps->new_len = new_len;
    ps->new_off = s->arena_len;
    s->arena_len += new_len;
    return true;
}

static bool es_row_cells(BrdDoc *doc, int row, uint32_t *out)
{
    return brd_grid_line_cells_bounded(doc, row, BRD_GRID_MARK_CELLS, out);
}

/* Window of clusters covering the rectangle part of the row. False when
 * the row ends before c0 or the map cannot be built. */
static bool es_row_clusters_open(BrdDoc *doc, int row, uint32_t c0,
                                 uint32_t c1, bool cells_known,
                                 uint32_t cells, BrdDeriv **out_d,
                                 uint32_t *out_i)
{
    if (cells_known && c0 >= cells) return false;
    uint32_t end = c1;
    if (cells_known && end > cells) end = cells;
    uint32_t span = end > c0 ? end - c0 : 1;
    BrdDeriv *d = brd_grid_ensure_map(doc, row, c0, span);
    if (!d || d->count == 0) return false;
    uint32_t i = 0;
    while (i < d->count
           && (uint64_t)d->clusters[i].first_cell
              + d->clusters[i].cells <= c0)
        i++;
    if (i >= d->count) return false;
    *out_d = d;
    *out_i = i;
    return true;
}

static bool es_row_in_range(BrdDoc *doc, int row, uint32_t c0, uint32_t c1,
                            bool cells_known, uint32_t cells)
{
    if (cells_known && c0 >= cells) return false;
    BrdDeriv *d = NULL;
    uint32_t i = 0;
    if (!es_row_clusters_open(doc, row, c0, c1, cells_known, cells, &d, &i))
        return false;
    for (; i < d->count; i++) {
        const BrdCmapEntry *cl = &d->clusters[i];
        uint32_t cl_end = cl->first_cell + cl->cells;
        if (cl->first_cell >= c1) break;
        if (cells_known && cl->first_cell >= cells) break;
        uint32_t cs = cl->first_cell > c0 ? cl->first_cell : c0;
        uint32_t ce = cl_end < c1 ? cl_end : c1;
        if (cells_known && ce > cells) ce = cells;
        if (ce <= cs) continue;
        if (cl->kind == BRD_CLUSTER_TAB) continue;
        BrdLineBytes lb = brd_doc_line_bytes(doc, row);
        for (uint32_t b = cl->byte_off; b < cl->byte_off + cl->byte_len; b++)
            if (lb.ptr[b] != ' ') return false;
    }
    return true;
}

/* True when cells [0, c1) of the row are leading spaces/tabs (virtual
 * cells past EOL count as whitespace). */
static bool es_row_leading_ws_until(BrdDoc *doc, int row, uint32_t c1)
{
    uint32_t cells = 0;
    bool known = es_row_cells(doc, row, &cells);
    uint32_t end = c1;
    if (known && end > cells) end = cells;
    if (end == 0) return true;

    BrdDeriv *d = NULL;
    uint32_t i = 0;
    if (!es_row_clusters_open(doc, row, 0, end, known, cells, &d, &i))
        return false;
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    for (; i < d->count; i++) {
        const BrdCmapEntry *cl = &d->clusters[i];
        uint32_t cl_end = cl->first_cell + cl->cells;
        if (cl->first_cell >= end) break;
        if (cl->kind == BRD_CLUSTER_TAB) continue;
        if (cl_end > end) return false;
        for (uint32_t b = cl->byte_off; b < cl->byte_off + cl->byte_len; b++)
            if (lb.ptr[b] != ' ') return false;
    }
    return true;
}

static bool es_block_rows_in_indent_zone(BrdEditState *st)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    uint32_t c1 = (uint32_t)v->blk_c1;
    for (int r = v->blk_r0; r <= v->blk_r1; r++)
        if (!es_row_leading_ws_until(doc, r, c1)) return false;
    return true;
}

static bool es_axis_row_insert_span(BrdEditState *st, int row, uint32_t cell,
                                    const uint8_t *payload,
                                    uint32_t payload_len, EsSpanSet *set);
uint32_t es_paste_cells_from(uint32_t start_cell, const uint8_t *p,
                                    uint32_t len, int tab_size);

/* Build the byte span of one row for a delete/replace. The replacement
 * keeps bytes outside the rectangle, splits an intersecting tab into
 * spaces around the selected cells, and preserves a partially selected
 * wide glyph. */
static bool es_block_row_span(BrdEditState *st, int row, uint32_t c0,
                              uint32_t c1, bool replace,
                              const uint8_t *payload, uint32_t payload_len,
                              EsSpanSet *set)
{
    BrdDoc *doc = st->view.doc;
    uint32_t cells = 0;
    bool known = es_row_cells(doc, row, &cells);
    uint32_t line_len = brd_doc_line_len(doc, row);

    if (replace && c0 == c1 && payload_len)
        return es_axis_row_insert_span(st, row, c0, payload, payload_len,
                                       set);

    EsByteBuf nb = { 0 };
    bool have_span = false, payload_done = false;
    uint32_t span_start = 0, span_end = 0;
    uint32_t last_cell_end = 0;

    if (known && c0 >= cells) {
        if (!replace || payload_len == 0) return true;
        uint32_t pad = c0 - cells;
        bool ok = es_bb_spaces(&nb, pad)
               && es_bb_add(&nb, payload, payload_len)
               && es_span_set_add(set, row, line_len, 0, nb.p,
                                  (uint32_t)nb.len);
        free(nb.p);
        return ok;
    }

    BrdDeriv *d = NULL;
    uint32_t i = 0;
    if (!es_row_clusters_open(doc, row, c0, c1, known, cells, &d, &i)) {
        /* A short row was handled above; this is an allocation/map
         * failure, not a virtual tail. */
        free(nb.p);
        return false;
    }

    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    for (; i < d->count; i++) {
        const BrdCmapEntry *cl = &d->clusters[i];
        uint32_t cl_start = cl->first_cell;
        uint32_t cl_end   = cl_start + cl->cells;
        if (cl_start >= c1) break;
        if (known && cl_start >= cells) break;
        uint32_t cs = cl_start > c0 ? cl_start : c0;
        uint32_t ce = cl_end < c1 ? cl_end : c1;
        if (known && ce > cells) ce = cells;
        if (ce <= cs) break;
        bool full = cs == cl_start && ce == cl_end;
        bool tab  = cl->kind == BRD_CLUSTER_TAB;

        if (!have_span) {
            span_start = cl->byte_off;
            have_span = true;
        }
        span_end = cl->byte_off + cl->byte_len;
        last_cell_end = ce;

        if (tab) {
            if (!es_bb_spaces(&nb, cs - cl_start)) goto oom;
            if (replace && !payload_done) {
                if (!es_bb_add(&nb, payload, payload_len)) goto oom;
                payload_done = true;
            }
            if (!es_bb_spaces(&nb, cl_end - ce)) goto oom;
        } else if (cl->cells > 1 && !full) {
            if (!es_bb_add(&nb, lb.ptr + cl->byte_off, cl->byte_len))
                goto oom;
        } else if (replace && !payload_done) {
            if (!es_bb_add(&nb, payload, payload_len)) goto oom;
            payload_done = true;
        }
    }

    if (replace && !payload_done) {
        bool past_eol = known ? c1 > cells
                              : (have_span && span_end == lb.len
                                 && c1 > last_cell_end);
        if (past_eol) {
            if (!es_bb_add(&nb, payload, payload_len)) goto oom;
            payload_done = true;
        }
    }

    if (!have_span) {
        free(nb.p);
        return true;
    }
    uint32_t old_len = span_end - span_start;
    bool same = nb.len == old_len
             && (old_len == 0
                 || (nb.p && memcmp(nb.p, lb.ptr + span_start, old_len)
                     == 0));
    bool ok = same || es_span_set_add(set, row, span_start, old_len,
                                      nb.p, (uint32_t)nb.len);
    free(nb.p);
    return ok;

oom:
    free(nb.p);
    return false;
}

typedef struct {
    bool        changed;
    BrdEditInfo ei;
} EsBlockEdit;

static bool es_block_build_spans(BrdEditState *st, int r0, int r1,
                                 uint32_t c0, uint32_t c1, bool replace,
                                 const uint8_t *payload, uint32_t payload_len,
                                 const uint8_t *const *row_payload,
                                 const uint32_t *row_lens,
                                 const bool *row_mask, EsSpanSet *set)
{
    for (int r = r0; r <= r1; r++) {
        if (row_mask && !row_mask[r - r0]) continue;
        const uint8_t *pl = row_payload ? row_payload[r - r0] : payload;
        uint32_t pl_len = row_lens ? row_lens[r - r0] : payload_len;
        if (!es_block_row_span(st, r, c0, c1, replace, pl, pl_len, set))
            return false;
    }
    return true;
}

static bool es_span_set_apply(BrdEditState *st, EsSpanSet *set,
                              EsBlockEdit *out)
{
    memset(out, 0, sizeof *out);
    if (set->count == 0) {
        es_span_set_free(set);
        return true;
    }

    BrdReplaceSpan *spans = (BrdReplaceSpan *)malloc(
        (size_t)set->count * sizeof *spans);
    if (!spans) {
        brd_oom_report("malloc", "brd_block.spans.out",
                       (size_t)set->count * sizeof *spans, NULL);
        es_span_set_free(set);
        return false;
    }
    for (int i = 0; i < set->count; i++) {
        EsPendingSpan *ps = &set->v[i];
        spans[i] = (BrdReplaceSpan){
            .row = ps->row,
            .col = ps->col,
            .old_len = ps->old_len,
            .new_bytes = ps->new_len ? set->arena + ps->new_off : NULL,
            .new_len = ps->new_len,
        };
    }

    BrdView *v = &st->view;
    BrdOpSelSnap pre = es_sel_snap_of(st);
    brd_doc_begin_group_pre(v->doc, &pre);
    bool ok = brd_doc_replace_spans(v->doc, spans, set->count,
                                    v->caret_row, v->caret_col, &out->ei);
    brd_doc_end_group(v->doc);
    free(spans);
    es_span_set_free(set);
    if (!ok) return false;
    out->changed = true;
    return true;
}

static bool es_block_apply(BrdEditState *st, int r0, int r1,
                           uint32_t c0, uint32_t c1, bool replace,
                           const uint8_t *payload, uint32_t payload_len,
                           const uint8_t *const *row_payload,
                           const uint32_t *row_lens, const bool *row_mask,
                           EsBlockEdit *out)
{
    EsSpanSet set = { 0 };
    BrdDoc *doc = st->view.doc;
    if (!doc) {
        memset(out, 0, sizeof *out);
        return false;
    }
    if (!es_block_build_spans(st, r0, r1, c0, c1, replace, payload,
                              payload_len, row_payload, row_lens,
                              row_mask, &set)) {
        es_span_set_free(&set);
        memset(out, 0, sizeof *out);
        return false;
    }
    return es_span_set_apply(st, &set, out);
}

/* Cell -> byte column without a whole-line cells walk: the bounded scalar
 * decides the past-EOL case, the cluster map resolves the boundary. */
static int es_block_col_of_cell(BrdDoc *doc, int row, int32_t cell)
{
    if (cell <= 0) return 0;
    uint32_t cells = 0;
    if (brd_grid_line_cells_bounded(doc, row, BRD_GRID_MARK_CELLS, &cells)
        && (uint32_t)cell >= cells)
        return (int)brd_doc_line_len(doc, row);
    BrdGridCluster cl;
    if (!brd_grid_cluster_at_cell(doc, row, cell, &cl))
        return (int)brd_doc_line_len(doc, row);
    return 2u * ((uint32_t)cell - cl.first_cell) < cl.cells
         ? (int)cl.byte_off
         : (int)(cl.byte_off + cl.byte_len);
}

/* Where an axis insert lands on one row: the byte offset the payload is
 * written to, the spaces that materialise a cell past EOL, and the tab
 * split (replace `old_len` bytes, restore `trail` spaces after the
 * payload). A wide glyph is never cut: the insertion snaps to its
 * nearest byte edge. */
typedef struct {
    uint32_t col;
    uint32_t pad;
    uint32_t old_len;
    uint32_t trail;
} EsAxisPoint;

static EsAxisPoint es_axis_point(BrdDoc *doc, int row, uint32_t cell)
{
    EsAxisPoint pt = { 0 };
    uint32_t cells = 0;
    bool known = es_row_cells(doc, row, &cells);
    uint32_t line_len = brd_doc_line_len(doc, row);

    if (known && cell >= cells) {
        pt.col = line_len;
        pt.pad = cell - cells;
        return pt;
    }
    BrdGridCluster cl;
    if (brd_grid_cluster_at_cell(doc, row, (int32_t)cell, &cl)) {
        uint32_t first = cl.first_cell;
        uint32_t end   = first + cl.cells;
        if (cl.kind == BRD_CLUSTER_TAB && cell > first && cell < end) {
            pt.col = cl.byte_off;
            pt.pad = cell - first;
            pt.old_len = cl.byte_len;
            pt.trail = end - cell;
            return pt;
        }
        if (cell <= first)
            pt.col = cl.byte_off;
        else if (cell >= end)
            pt.col = cl.byte_off + cl.byte_len;
        else
            pt.col = 2u * (cell - first) < cl.cells
                   ? cl.byte_off : cl.byte_off + cl.byte_len;
        return pt;
    }
    uint32_t col = brd_grid_col_of_cell(doc, row, (int32_t)cell);
    pt.col = col == UINT32_MAX ? line_len : col;
    return pt;
}

static bool es_axis_row_insert_span(BrdEditState *st, int row, uint32_t cell,
                                    const uint8_t *payload,
                                    uint32_t payload_len, EsSpanSet *set)
{
    const EsAxisPoint pt = es_axis_point(st->view.doc, row, cell);
    if (!pt.pad && !pt.old_len && !pt.trail)
        return es_span_set_add(set, row, pt.col, 0, payload, payload_len);

    EsByteBuf nb = { 0 };
    bool ok = es_bb_spaces(&nb, pt.pad)
           && es_bb_add(&nb, payload, payload_len)
           && es_bb_spaces(&nb, pt.trail)
           && es_span_set_add(set, row, pt.col, pt.old_len,
                              nb.p, (uint32_t)nb.len);
    free(nb.p);
    return ok;
}

static void es_block_finish(BrdEditState *st, int row, int32_t cell,
                            uint64_t now_us, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    brd_view_clear_selection(v);
    v->caret_cell = -1;
    v->caret_voff = 0;
    if (!es_wrap_on(st) && v->vspace) {
        /* a cell the stale line refuses lands on the block helper's
         * clamp (line_len), like the non-vspace branch */
        if (!brd_edit_set_caret_cell(st, row, cell, -1, true))
            brd_edit_set_caret(st, row,
                               es_block_col_of_cell(v->doc, row, cell), true);
    } else {
        brd_edit_set_caret(st, row,
                           es_block_col_of_cell(v->doc, row, cell), true);
    }
    brd_edit_finish_caret(st, vp, now_us);
}

static void es_block_commit(BrdEditState *st, const EsBlockEdit *be,
                            int row, int32_t cell, uint64_t now_us,
                            const BrdEditViewport *vp)
{
    es_block_finish(st, row, cell, now_us, vp);
    if (be->changed) {
        BrdOpSelSnap post = es_sel_snap_of(st);
        brd_doc_group_post_sel(st->view.doc, &post);
        es_notify_doc_changed(st, &be->ei);
    }
}

bool es_block_is_axis(const BrdEditState *st)
{
    const BrdView *v = &st->view;
    return v->doc && v->sel_mode == BRD_SEL_BLOCK && v->has_selection
        && v->blk_c0 == v->blk_c1 && v->blk_r0 < v->blk_r1;
}

/* Keep the zero-width rectangle as the caret axis after an edit. */
static void es_axis_commit(BrdEditState *st, int32_t cell, int active_row,
                           const EsBlockEdit *be, uint64_t now_us,
                           const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (cell < 0) cell = 0;
    v->blk_c0 = v->blk_c1 = cell;
    st->banchor_cell = cell;
    v->sel_mode = BRD_SEL_BLOCK;
    v->has_selection = true;
    es_block_set_active(st, active_row, cell);
    if (be && be->changed) {
        BrdOpSelSnap post = es_sel_snap_of(st);
        brd_doc_group_post_sel(v->doc, &post);
        es_notify_doc_changed(st, &be->ei);
    }
    brd_edit_finish_caret(st, vp, now_us);
}

static void es_axis_map_point(BrdEditState *st, const BrdEditInfo *chain,
                              int32_t *row, int32_t *col)
{
    for (const BrdEditInfo *e = chain; e; e = e->next)
        brd_view_apply_edit_point(&st->view, e, row, col);
}

/* A structural edit (join/split/full paste) cannot stay a contiguous
 * rectangle: keep the text edits and collapse the axis to one caret. */
static void es_axis_collapse(BrdEditState *st, const BrdEditInfo *chain,
                             int32_t row, int32_t col, uint64_t now_us,
                             const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    es_drop_block(st);
    brd_edit_set_caret(st, row, col, true);
    if (chain) {
        BrdOpSelSnap post = es_sel_snap_of(st);
        brd_doc_group_post_sel(v->doc, &post);
        es_notify_doc_changed(st, chain);
    }
    brd_edit_finish_caret(st, vp, now_us);
}

/* One-cell delete for the axis at `cell`: tab loses one cell and becomes
 * spaces, a wide cluster disappears whole. Past EOL is a no-op. */
static bool es_axis_delete_row_span(BrdEditState *st, int row, uint32_t cell,
                                    bool left, EsSpanSet *set)
{
    BrdDoc *doc = st->view.doc;
    if (left && cell == 0) return true;
    uint32_t target = left ? cell - 1 : cell;
    uint32_t cells = 0;
    if (es_row_cells(doc, row, &cells) && target >= cells) return true;
    BrdGridCluster cl;
    if (!brd_grid_cluster_at_cell(doc, row, (int32_t)target, &cl))
        return true;
    if (cl.kind == BRD_CLUSTER_TAB && cl.cells > 1) {
        EsByteBuf nb = { 0 };
        bool ok = es_bb_spaces(&nb, cl.cells - 1)
               && es_span_set_add(set, row, cl.byte_off, cl.byte_len,
                                  nb.p, (uint32_t)nb.len);
        free(nb.p);
        return ok;
    }
    return es_span_set_add(set, row, cl.byte_off, cl.byte_len, NULL, 0);
}

static bool es_axis_apply_row_delete(BrdEditState *st, int row,
                                     uint32_t cell, bool left,
                                     BrdEditInfo *out, bool *changed)
{
    EsSpanSet set = { 0 };
    *changed = false;
    if (!es_axis_delete_row_span(st, row, cell, left, &set)) {
        es_span_set_free(&set);
        return false;
    }
    if (set.count == 0) {
        es_span_set_free(&set);
        return true;
    }
    EsPendingSpan *ps = &set.v[0];
    BrdReplaceSpan sp = {
        .row = ps->row,
        .col = ps->col,
        .old_len = ps->old_len,
        .new_bytes = ps->new_len ? set.arena + ps->new_off : NULL,
        .new_len = ps->new_len,
    };
    BrdView *v = &st->view;
    bool ok = brd_doc_replace_spans(v->doc, &sp, 1,
                                    v->caret_row, v->caret_col, out);
    es_span_set_free(&set);
    if (ok) *changed = true;
    return ok;
}

bool es_block_axis_insert(BrdEditState *st, const uint8_t *payload,
                                 uint32_t len, uint64_t now_us,
                                 const BrdEditViewport *vp)
{
    if (!es_block_is_axis(st) || !payload || !len) return false;
    BrdView *v = &st->view;
    int32_t cell = v->blk_c0;
    int active = v->caret_row;
    const EsAxisPoint pt = es_axis_point(v->doc, active, (uint32_t)cell);
    const uint32_t end_col = pt.col + pt.pad + len;
    const bool multiline = memchr(payload, '\n', len) != NULL
                         || memchr(payload, '\r', len) != NULL;
    const uint32_t fallback = es_paste_cells_from((uint32_t)cell, payload,
                                                  len, v->doc->tab_size);
    EsBlockEdit be;
    if (!es_block_apply(st, v->blk_r0, v->blk_r1, (uint32_t)cell,
                        (uint32_t)cell, true, payload, len,
                        NULL, NULL, NULL, &be))
        return false;
    if (!be.changed) return true;
    /* The column advances with the clusters the payload produced: a
     * skin-tone or combining tail merges into the cluster left of the
     * caret and adds no cells, VS16 may widen it by one. Resolving the
     * end of the inserted text through the grid map keeps the axis on
     * the cluster boundary; summing codepoint widths double-counts. */
    uint32_t out_cell = fallback;
    if (!multiline)
        out_cell = brd_grid_cell_of_col(v->doc, active, end_col);
    es_axis_commit(st, (int32_t)out_cell, active, &be, now_us, vp);
    return true;
}

static bool es_axis_backspace_join(BrdEditState *st, uint64_t now_us,
                                   const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    int active = v->caret_row;
    int32_t mrow = active, mcol = v->caret_col;

    BrdOpSelSnap pre = es_sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);
    int n = r1 - r0 + 1;
    BrdEditInfo *steps = (BrdEditInfo *)calloc((size_t)n, sizeof *steps);
    if (!steps) {
        brd_oom_report("malloc", "brd_block.axis.join",
                       (size_t)n * sizeof *steps, NULL);
        brd_doc_end_group(doc);
        return false;
    }
    int count = 0;
    for (int r = r1; r >= r0; r--) {
        if (r == 0) continue;
        BrdEditInfo ei;
        int nr = r, nc = 0;
        if (brd_doc_backspace(doc, r, 0, 1, &ei, &nr, &nc))
            steps[count++] = ei;
    }
    brd_doc_end_group(doc);

    if (!count) {
        free(steps);
        return true;
    }
    for (int i = 0; i + 1 < count; i++)
        steps[i].next = &steps[i + 1];
    es_axis_map_point(st, &steps[0], &mrow, &mcol);
    es_axis_collapse(st, &steps[0], mrow, mcol, now_us, vp);
    free(steps);
    return true;
}

bool es_block_axis_backspace(BrdEditState *st, uint64_t now_us,
                                    const BrdEditViewport *vp)
{
    if (!es_block_is_axis(st)) return false;
    BrdView *v = &st->view;
    int32_t cell = v->blk_c0;
    int active = v->caret_row;
    if (cell <= 0) return es_axis_backspace_join(st, now_us, vp);

    EsSpanSet set = { 0 };
    for (int r = v->blk_r0; r <= v->blk_r1; r++) {
        if (!es_axis_delete_row_span(st, r, (uint32_t)cell, true, &set)) {
            es_span_set_free(&set);
            return false;
        }
    }
    EsBlockEdit be;
    if (!es_span_set_apply(st, &set, &be)) return false;
    es_axis_commit(st, cell - 1, active, &be, now_us, vp);
    return true;
}

bool es_block_axis_delete(BrdEditState *st, uint64_t now_us,
                                 const BrdEditViewport *vp)
{
    if (!es_block_is_axis(st)) return false;
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t cell = (uint32_t)v->blk_c0;
    int active = v->caret_row;

    bool structural = false;
    for (int r = r0; r <= r1; r++)
        if (cell >= brd_grid_line_cells(doc, r)) {
            structural = true;
            break;
        }

    if (!structural) {
        EsSpanSet set = { 0 };
        for (int r = r0; r <= r1; r++) {
            if (!es_axis_delete_row_span(st, r, cell, false, &set)) {
                es_span_set_free(&set);
                return false;
            }
        }
        EsBlockEdit be;
        if (!es_span_set_apply(st, &set, &be)) return false;
        es_axis_commit(st, (int32_t)cell, active, &be, now_us, vp);
        return true;
    }

    int32_t mrow = active, mcol = v->caret_col;
    BrdOpSelSnap pre = es_sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);
    int n = r1 - r0 + 1;
    BrdEditInfo *steps = (BrdEditInfo *)calloc((size_t)n, sizeof *steps);
    if (!steps) {
        brd_oom_report("malloc", "brd_block.axis.delete",
                       (size_t)n * sizeof *steps, NULL);
        brd_doc_end_group(doc);
        return false;
    }
    uint64_t arena_need = (uint64_t)n * SERIES_QUAD_BYTES;
    BrdEiArena arena;
    if (arena_need > SIZE_MAX
        || !brd_ei_arena_init(&arena, (size_t)arena_need)) {
        free(steps);
        brd_doc_end_group(doc);
        return false;
    }
    int count = 0;
    bool failed = false;
    for (int r = r1; r >= r0 && !failed; r--) {
        uint32_t cells = brd_grid_line_cells(doc, r);
        if (cell < cells) {
            BrdEditInfo ei;
            bool changed = false;
            if (!es_axis_apply_row_delete(st, r, cell, false, &ei,
                                          &changed)) {
                failed = true;
                break;
            }
            if (changed) {
                steps[count] = ei;
                if (!brd_ei_arena_pin(&arena, &steps[count])) {
                    failed = true;
                    break;
                }
                count++;
            }
        } else {
            BrdEditInfo ei;
            if (brd_doc_delete_fwd(doc, r,
                                   (int)brd_doc_line_len(doc, r), 1, &ei)) {
                steps[count] = ei;
                if (!brd_ei_arena_pin(&arena, &steps[count])) {
                    failed = true;
                    break;
                }
                count++;
            }
        }
    }
    brd_doc_end_group(doc);
    if (failed && !count) {
        brd_ei_arena_free(&arena);
        free(steps);
        return false;
    }
    if (!count) {
        brd_ei_arena_free(&arena);
        free(steps);
        return true;
    }
    for (int i = 0; i + 1 < count; i++)
        steps[i].next = &steps[i + 1];
    es_axis_map_point(st, &steps[0], &mrow, &mcol);
    es_axis_collapse(st, &steps[0], mrow, mcol, now_us, vp);
    brd_ei_arena_free(&arena);
    free(steps);
    return true;
}

/* Split a tab at the zero-width axis cell before a multi-line insert, so
 * the block paste keeps the same cell geometry as row-wise insertion. */
static bool es_axis_split_tab_at(BrdEditState *st, int row, uint32_t cell,
                                 BrdEditInfo *out, bool *changed,
                                 uint32_t *byte_col)
{
    BrdDoc *doc = st->view.doc;
    *changed = false;
    BrdGridCluster cl;
    if (!brd_grid_cluster_at_cell(doc, row, (int32_t)cell, &cl)
        || cl.kind != BRD_CLUSTER_TAB
        || cell <= cl.first_cell
        || cell >= cl.first_cell + cl.cells) {
        uint32_t col = brd_grid_col_of_cell(doc, row, (int32_t)cell);
        *byte_col = col == UINT32_MAX ? brd_doc_line_len(doc, row) : col;
        return true;
    }
    uint8_t *sp = (uint8_t *)malloc(cl.cells ? cl.cells : 1);
    if (!sp) {
        brd_oom_report("malloc", "brd_block.axis.tab", cl.cells, NULL);
        return false;
    }
    memset(sp, ' ', cl.cells);
    EsSpanSet set = { 0 };
    bool ok = es_span_set_add(&set, row, cl.byte_off, cl.byte_len,
                              sp, cl.cells);
    free(sp);
    if (!ok) {
        es_span_set_free(&set);
        return false;
    }
    EsPendingSpan *ps = &set.v[0];
    BrdReplaceSpan ssp = {
        .row = ps->row,
        .col = ps->col,
        .old_len = ps->old_len,
        .new_bytes = ps->new_len ? set.arena + ps->new_off : NULL,
        .new_len = ps->new_len,
    };
    BrdView *v = &st->view;
    ok = brd_doc_replace_spans(doc, &ssp, 1,
                               v->caret_row, v->caret_col, out);
    es_span_set_free(&set);
    if (!ok) return false;
    *byte_col = cl.byte_off + (cell - cl.first_cell);
    *changed = true;
    return true;
}

bool es_block_axis_enter(BrdEditState *st, uint64_t now_us,
                                const BrdEditViewport *vp)
{
    if (!es_block_is_axis(st)) return false;
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t cell = (uint32_t)v->blk_c0;
    int active = v->caret_row;
    int32_t mrow = active, mcol = v->caret_col;

    BrdOpSelSnap pre = es_sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);
    int cap = 2 * (r1 - r0 + 1);
    BrdEditInfo *steps = (BrdEditInfo *)calloc((size_t)cap, sizeof *steps);
    if (!steps) {
        brd_oom_report("malloc", "brd_block.axis.enter",
                       (size_t)cap * sizeof *steps, NULL);
        brd_doc_end_group(doc);
        return false;
    }
    uint64_t arena_need = (uint64_t)(r1 - r0 + 1) * SERIES_QUAD_BYTES;
    BrdEiArena arena;
    if (arena_need > SIZE_MAX
        || !brd_ei_arena_init(&arena, (size_t)arena_need)) {
        free(steps);
        brd_doc_end_group(doc);
        return false;
    }
    int count = 0;
    bool failed = false;
    for (int r = r1; r >= r0 && !failed; r--) {
        uint32_t col;
        BrdEditInfo split_ei;
        bool split = false;
        if (!es_axis_split_tab_at(st, r, cell, &split_ei, &split, &col)) {
            failed = true;
            break;
        }
        if (split) {
            steps[count] = split_ei;
            if (!brd_ei_arena_pin(&arena, &steps[count])) {
                failed = true;
                break;
            }
            count++;
        }
        BrdEditInfo ei;
        int nr = r, nc = (int)col;
        if (!brd_doc_enter(doc, r, (int)col, &ei, &nr, &nc)) {
            failed = true;
            break;
        }
        steps[count] = ei;
        if (!brd_ei_arena_pin(&arena, &steps[count])) {
            failed = true;
            break;
        }
        count++;
    }
    brd_doc_end_group(doc);
    if (failed && !count) {
        brd_ei_arena_free(&arena);
        free(steps);
        return false;
    }
    for (int i = 0; i + 1 < count; i++)
        steps[i].next = &steps[i + 1];
    es_axis_map_point(st, &steps[0], &mrow, &mcol);
    es_axis_collapse(st, &steps[0], mrow, mcol, now_us, vp);
    brd_ei_arena_free(&arena);
    free(steps);
    return true;
}

bool es_block_collapse_to_cell(BrdEditState *st, int32_t cell,
                                      uint64_t now_us,
                                      const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (v->sel_mode != BRD_SEL_BLOCK || !v->has_selection
        || v->blk_r0 >= v->blk_r1)
        return false;
    if (cell < 0) cell = 0;
    v->blk_c0 = v->blk_c1 = cell;
    st->banchor_cell = cell;
    v->sel_mode = BRD_SEL_BLOCK;
    v->has_selection = true;
    es_block_set_active(st, v->caret_row, cell);
    brd_edit_finish_caret(st, vp, now_us);
    return true;
}

/* Block copy text: per row, walk clusters — a full tab stays a tab, a tab
 * or wide glyph cut by the rectangle turns into spaces; short rows pad
 * only with vspace. Rows join with clip_eol (win CRLF / mac LF). */
bool es_block_copy_text(BrdEditState *st, uint8_t **out,
                               uint32_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc || v->sel_mode != BRD_SEL_BLOCK || !v->has_selection)
        return false;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t c0 = (uint32_t)v->blk_c0, c1 = (uint32_t)v->blk_c1;
    if (r0 < 0) r0 = 0;
    if (r1 >= doc->line_count) r1 = doc->line_count - 1;
    if (r0 > r1 || c1 <= c0) return false;

    EsByteBuf b = { 0 };
    for (int r = r0; r <= r1; r++) {
        uint32_t cells = 0;
        bool known = es_row_cells(doc, r, &cells);
        uint32_t pos = c0;
        if (!known || pos < cells) {
            BrdDeriv *d = NULL;
            uint32_t i = 0;
            if (!es_row_clusters_open(doc, r, c0, c1, known, cells,
                                      &d, &i)) {
                free(b.p);
                return false;
            }
            BrdLineBytes lb = brd_doc_line_bytes(doc, r);
            for (; i < d->count; i++) {
                const BrdCmapEntry *cl = &d->clusters[i];
                uint32_t cl_start = cl->first_cell;
                uint32_t cl_end = cl_start + cl->cells;
                if (cl_start >= c1) break;
                if (known && cl_start >= cells) break;
                uint32_t cs = cl_start > pos ? cl_start : pos;
                uint32_t ce = cl_end < c1 ? cl_end : c1;
                if (known && ce > cells) ce = cells;
                if (ce <= cs) break;
                bool full = cs == cl_start && ce == cl_end;
                bool spaces = !full
                           && (cl->kind == BRD_CLUSTER_TAB || cl->cells > 1);
                if (spaces) {
                    if (!es_bb_spaces(&b, ce - cs)) goto oom;
                } else if (!es_bb_add(&b, lb.ptr + cl->byte_off,
                                      cl->byte_len)) {
                    goto oom;
                }
                pos = ce;
                if (ce >= c1) break;
            }
        }
        if (pos < c1 && st->view.vspace && !es_bb_spaces(&b, c1 - pos))
            goto oom;
        if (r < r1 && !es_bb_eol(&b, st->clip_eol)) goto oom;
    }
    if (b.len > UINT32_MAX) {
        free(b.p);
        return false;
    }
    *out = b.p;
    *out_len = (uint32_t)b.len;
    return true;

oom:
    free(b.p);
    return false;
}

bool es_block_delete(BrdEditState *st, uint64_t now_us,
                            const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (v->sel_mode != BRD_SEL_BLOCK || !v->has_selection) return false;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t c0 = (uint32_t)v->blk_c0, c1 = (uint32_t)v->blk_c1;
    int active = v->caret_row;
    if (active < r0) active = r0;
    if (active > r1) active = r1;
    EsBlockEdit be;
    if (!es_block_apply(st, r0, r1, c0, c1, false, NULL, 0,
                        NULL, NULL, NULL, &be))
        return false;
    es_block_commit(st, &be, active, (int32_t)c0, now_us, vp);
    return true;
}

bool es_block_replace(BrdEditState *st, const uint8_t *payload,
                             uint32_t len, uint64_t now_us,
                             const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    if (v->sel_mode != BRD_SEL_BLOCK || !v->has_selection) return false;
    if (!payload && len) return false;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t c0 = (uint32_t)v->blk_c0, c1 = (uint32_t)v->blk_c1;
    int active = v->caret_row;
    if (active < r0) active = r0;
    if (active > r1) active = r1;
    EsBlockEdit be;
    if (!es_block_apply(st, r0, r1, c0, c1, true, payload, len,
                        NULL, NULL, NULL, &be))
        return false;
    /* The caret continues after the payload on the ACTIVE row: the next
     * keystroke must extend the replacement there, not jump to the top
     * row's left edge. */
    int32_t out_cell = (int32_t)es_paste_cells_from(
        c0, payload, len, v->doc ? v->doc->tab_size : 4);
    es_block_commit(st, &be, active, out_cell, now_us, vp);
    return true;
}

/* A whole UTF-8 payload into a BLOCK: one edit per row, so an IME or
 * dictation chunk replaces the rectangle as a whole instead of typing
 * the first codepoint into it and the rest as stream text. */
bool brd_edit_block_insert(BrdEditState *st, const uint8_t *utf8, uint32_t len,
                           uint64_t now_us, const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc || !utf8 || len == 0) return false;
    if (st->view.sel_mode != BRD_SEL_BLOCK || !st->view.has_selection)
        return false;
    if (es_block_is_axis(st))
        return es_block_axis_insert(st, utf8, len, now_us, vp);
    return es_block_replace(st, utf8, len, now_us, vp);
}

/* Indent/outdent the block rows in the leading-whitespace zone, keeping
 * the rectangle selected and shifting it with the text. */
static bool es_block_indent_zone(BrdEditState *st, bool outdent,
                                 uint64_t now_us, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    int n = r1 - r0 + 1;
    int8_t *deltas = (int8_t *)malloc((size_t)n);
    if (!deltas) {
        brd_oom_report("malloc", "brd_block.indent.deltas", (size_t)n, NULL);
        return false;
    }

    int active_row = v->caret_row;
    int32_t active_cell = v->caret_cell;
    uint32_t cells_before = 0;
    bool cells_known = es_row_cells(doc, active_row, &cells_before);

    BrdOpSelSnap pre = es_sel_snap_of(st);
    BrdEditInfo ei;
    brd_doc_begin_group_pre(doc, &pre);
    bool ok = brd_doc_indent_range(doc, r0, r1, outdent,
                                   v->caret_row, v->caret_col, deltas, &ei);
    brd_doc_end_group(doc);
    if (!ok) {
        free(deltas);
        return false;
    }

    int32_t cell_delta = 0;
    if (!outdent) {
        uint32_t tab = doc->tab_size > 0 ? (uint32_t)doc->tab_size : 1u;
        cell_delta = (int32_t)tab;
    } else if (cells_known) {
        uint32_t cells_after = 0;
        if (es_row_cells(doc, active_row, &cells_after))
            cell_delta = (int32_t)cells_after - (int32_t)cells_before;
    }
    int32_t c0 = v->blk_c0 + cell_delta;
    int32_t c1 = v->blk_c1 + cell_delta;
    int32_t anchor = st->banchor_cell + cell_delta;
    if (c0 < 0) c0 = 0;
    if (c1 < c0) c1 = c0;
    if (anchor < 0) anchor = 0;
    active_cell += cell_delta;
    if (active_cell < 0) active_cell = 0;

    st->banchor_cell = anchor;
    es_block_set_active(st, active_row, active_cell);
    brd_view_set_block(v, st->banchor_row, st->banchor_cell,
                       active_row, v->caret_cell);
    if (v->sel_mode != BRD_SEL_BLOCK) {
        /* the rectangle collapsed */
        es_block_finish(st, active_row, active_cell, now_us, vp);
    } else {
        BrdOpSelSnap post = es_sel_snap_of(st);
        brd_doc_group_post_sel(doc, &post);
    }
    es_notify_doc_changed(st, &ei);
    brd_edit_finish_caret(st, vp, now_us);
    free(deltas);
    return true;
}

/* Delete up to one indent step of whitespace immediately left of c0 on
 * every row that has whitespace there; other rows stay untouched. */
static bool es_block_outdent_left(BrdEditState *st, uint32_t c0, int r0,
                                  int r1, uint64_t now_us,
                                  const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    uint32_t tab = doc->tab_size > 0 ? (uint32_t)doc->tab_size : 1u;
    uint32_t step = c0 % tab;
    if (step == 0) step = tab;
    if (step > c0) step = c0;
    if (step == 0) return false;
    uint32_t target = c0 - step;

    int n = r1 - r0 + 1;
    bool *mask = (bool *)calloc((size_t)n, sizeof *mask);
    if (!mask) {
        brd_oom_report("malloc", "brd_block.outdent.mask", (size_t)n, NULL);
        return false;
    }
    bool any = false;
    for (int r = r0; r <= r1; r++) {
        uint32_t cells = 0;
        bool known = es_row_cells(doc, r, &cells);
        if (es_row_in_range(doc, r, target, c0, known, cells)) {
            mask[r - r0] = true;
            any = true;
        }
    }
    if (!any) {
        free(mask);
        return false;
    }

    EsBlockEdit be;
    bool ok = es_block_apply(st, r0, r1, target, c0, false, NULL, 0,
                             NULL, NULL, mask, &be);
    free(mask);
    if (!ok) return false;
    if (!be.changed) return false;

    int32_t c0n = (int32_t)c0 - (int32_t)step;
    int32_t c1n = v->blk_c1 - (int32_t)step;
    int32_t anchor = st->banchor_cell - (int32_t)step;
    int32_t active = v->caret_cell - (int32_t)step;
    if (c0n < 0) c0n = 0;
    if (c1n < c0n) c1n = c0n;
    if (anchor < 0) anchor = 0;
    if (active < 0) active = 0;
    st->banchor_cell = anchor;
    es_block_set_active(st, v->caret_row, active);
    brd_view_set_block(v, st->banchor_row, st->banchor_cell,
                       v->caret_row, v->caret_cell);
    if (v->sel_mode != BRD_SEL_BLOCK) {
        es_block_finish(st, v->caret_row, active, now_us, vp);
    } else {
        BrdOpSelSnap post = es_sel_snap_of(st);
        brd_doc_group_post_sel(doc, &post);
    }
    es_notify_doc_changed(st, &be.ei);
    brd_edit_finish_caret(st, vp, now_us);
    return true;
}

bool es_block_tab(BrdEditState *st, bool outdent, uint64_t now_us,
                         const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc || v->sel_mode != BRD_SEL_BLOCK || !v->has_selection)
        return false;
    if (es_wrap_on(st)) return false;

    if (v->blk_c0 == 0 && es_block_rows_in_indent_zone(st))
        return es_block_indent_zone(st, outdent, now_us, vp);
    if (outdent) return es_block_outdent_left(st, (uint32_t)v->blk_c0,
                                              v->blk_r0, v->blk_r1,
                                              now_us, vp);

    if (es_block_is_axis(st)) {
        uint32_t tab = doc->tab_size > 0 ? (uint32_t)doc->tab_size : 1u;
        uint8_t stack_spaces[32];
        uint8_t *spaces = stack_spaces;
        uint32_t n = 0;
        if (brd_doc_indent_spaces(doc, v->blk_r0)) {
            n = tab - (uint32_t)v->blk_c0 % tab;
            if (n == 0) n = tab;
            if (n > sizeof stack_spaces) {
                spaces = (uint8_t *)malloc(n);
                if (!spaces) {
                    brd_oom_report("malloc", "brd_block.axis.tab", n, NULL);
                    return false;
                }
            }
            memset(spaces, ' ', n);
            bool ok = es_block_axis_insert(st, spaces, n, now_us, vp);
            if (spaces != stack_spaces) free(spaces);
            return ok;
        }
        return es_block_axis_insert(st, (const uint8_t *)"\t", 1,
                                    now_us, vp);
    }

    uint32_t tab = doc->tab_size > 0 ? (uint32_t)doc->tab_size : 1u;
    uint8_t stack_spaces[32];
    uint8_t *spaces = stack_spaces;
    uint32_t n = 0;
    if (brd_doc_indent_spaces(doc, v->blk_r0)) {
        n = tab - (uint32_t)v->blk_c0 % tab;
        if (n == 0) n = tab;
        if (n > sizeof stack_spaces) {
            spaces = (uint8_t *)malloc(n);
            if (!spaces) {
                brd_oom_report("malloc", "brd_block.tab.spaces", n, NULL);
                return false;
            }
        }
        memset(spaces, ' ', n);
        bool ok = es_block_replace(st, spaces, n, now_us, vp);
        if (spaces != stack_spaces) free(spaces);
        return ok;
    }
    return es_block_replace(st, (const uint8_t *)"\t", 1, now_us, vp);
}

/* Cells taken by `len` payload bytes starting at `start_cell` (tab stops
 * are relative to the insertion column). */
uint32_t es_paste_cells_from(uint32_t start_cell, const uint8_t *p,
                                    uint32_t len, int tab_size)
{
    if (tab_size < 1) tab_size = 1;
    uint32_t cell = start_cell;
    uint32_t off = 0;
    while (off < len) {
        /* The grid's own walk: a skin-tone or combining tail rides on its
         * base cluster and adds no cells, and a tab stops at the same
         * column the renderer uses. Per-codepoint widths double-count. */
        BrdCluster c;
        if (!brd_cluster_next(p, len, off, tab_size, cell, &c)) break;
        if (c.byte_len == 0) break;
        off += c.byte_len;
        cell += c.cells;
    }
    return cell;
}

/* brd_doc_insert_block blob for nrows clip lines with pad_first spaces on
 * the first one; the last piece has no EOL (the receiver keeps its tail). */
static uint8_t *es_paste_rows_blob(const uint8_t *const *rows,
                                   const uint32_t *lens, int nrows,
                                   BrdEol eol, uint32_t pad_first,
                                   uint32_t *out_len)
{
    uint64_t total = 4 + pad_first;
    for (int i = 0; i < nrows; i++) total += 5 + lens[i];
    if (total > UINT32_MAX) return NULL;
    uint8_t *blob = (uint8_t *)malloc((size_t)total);
    if (!blob) {
        brd_oom_report("malloc", "brd_edit.paste.rows", (size_t)total, NULL);
        return NULL;
    }
    uint8_t *p = blob;
    uint32_t count = (uint32_t)nrows;
    *p++ = (uint8_t)count;
    *p++ = (uint8_t)(count >> 8);
    *p++ = (uint8_t)(count >> 16);
    *p++ = (uint8_t)(count >> 24);
    for (int i = 0; i < nrows; i++) {
        uint32_t add = i == 0 ? pad_first : 0;
        uint32_t sl = lens[i] + add;
        *p++ = (uint8_t)sl;
        *p++ = (uint8_t)(sl >> 8);
        *p++ = (uint8_t)(sl >> 16);
        *p++ = (uint8_t)(sl >> 24);
        if (add) {
            memset(p, ' ', add);
            p += add;
        }
        if (lens[i]) memcpy(p, rows[i], lens[i]);
        p += lens[i];
        *p++ = i + 1 < nrows ? (uint8_t)eol : (uint8_t)BRD_EOL_NONE;
    }
    *out_len = (uint32_t)(p - blob);
    return blob;
}

/* A dup paste that stopped after the rectangle delete (or after some row
 * inserts) still changed the document: report the steps that landed, the
 * same chain the success path builds. */
static void es_block_paste_partial_note(BrdEditState *st, EsBlockEdit *be,
                                        BrdEditInfo *ins, int ins_count)
{
    for (int i = 0; i + 1 < ins_count; i++)
        ins[i].next = &ins[i + 1];
    const BrdEditInfo *chain = NULL;
    if (be->changed) {
        be->ei.next = ins_count ? &ins[0] : NULL;
        chain = &be->ei;
    } else if (ins_count) {
        chain = &ins[0];
    }
    if (chain) es_notify_doc_changed(st, chain);
}

/* Paste clip lines over a BLOCK rectangle.
 *
 * nrows == M (or nrows == 1) replaces the rectangle row by row. Otherwise
 * (or force_full) every one of the M rectangle rows receives the whole
 * fragment, growing the document by (nrows-1)*M lines — the VS Code
 * multi-cursor behavior; the classic rectangle model is backlog. */
bool es_block_paste_rows(BrdEditState *st, const uint8_t *const *rows,
                                const uint32_t *row_lens, int nrows,
                                bool force_full, uint64_t now_us,
                                const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc || v->sel_mode != BRD_SEL_BLOCK || !v->has_selection)
        return false;
    if (nrows < 1 || !rows || !row_lens) return false;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t c0 = (uint32_t)v->blk_c0, c1 = (uint32_t)v->blk_c1;
    if (r0 < 0) r0 = 0;
    if (r1 >= doc->line_count) r1 = doc->line_count - 1;
    if (r0 > r1 || c1 < c0) return false;
    bool zero = c1 == c0;

    int m = r1 - r0 + 1;
    int active_row = v->caret_row;
    if (active_row < r0) active_row = r0;
    if (active_row > r1) active_row = r1;

    bool dup = force_full || (nrows > 1 && nrows != m);
    if (!dup) {
        const uint8_t *payload = NULL;
        uint32_t payload_len = 0;
        const uint8_t *const *row_payload = NULL;
        const uint32_t *row_lens_src = NULL;
        if (nrows == m) {
            row_payload = rows;
            row_lens_src = row_lens;
        } else {
            payload = rows[0];
            payload_len = row_lens[0];
        }
        EsBlockEdit be;
        if (!es_block_apply(st, r0, r1, c0, c1, true, payload, payload_len,
                            row_payload, row_lens_src, NULL, &be))
            return false;

        const uint8_t *pl = row_payload ? row_payload[active_row - r0]
                                        : payload;
        uint32_t pl_len = row_lens_src ? row_lens_src[active_row - r0]
                                       : payload_len;
        uint32_t end_cell = es_paste_cells_from(c0, pl, pl_len,
                                                doc->tab_size);
        if (zero) {
            bool same = true;
            for (int r = r0; r <= r1 && same; r++) {
                const uint8_t *p = row_payload
                    ? row_payload[r - r0] : payload;
                uint32_t l = row_lens_src ? row_lens_src[r - r0]
                                          : payload_len;
                if (es_paste_cells_from(c0, p, l, doc->tab_size) != end_cell)
                    same = false;
            }
            if (!be.changed) return true;
            if (same) {
                es_axis_commit(st, (int32_t)end_cell, active_row, &be,
                               now_us, vp);
            } else {
                es_axis_collapse(st, &be.ei, active_row,
                                 es_block_col_of_cell(doc, active_row,
                                                      (int32_t)end_cell),
                                 now_us, vp);
            }
            return true;
        }
        es_block_finish(st, active_row, (int32_t)end_cell, now_us, vp);
        if (be.changed) {
            BrdOpSelSnap post = es_sel_snap_of(st);
            brd_doc_group_post_sel(doc, &post);
            es_notify_doc_changed(st, &be.ei);
        }
        return true;
    }

    BrdOpSelSnap pre = es_sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);

    EsBlockEdit be;
    memset(&be, 0, sizeof be);
    BrdEditInfo *ins = (BrdEditInfo *)calloc((size_t)2 * m, sizeof *ins);
    if (!ins) {
        brd_oom_report("malloc", "brd_block.paste.ins",
                       (size_t)2 * m * sizeof *ins, NULL);
        brd_doc_end_group(doc);
        return false;
    }
    uint64_t arena_need = (uint64_t)2 * (uint64_t)m * SERIES_QUAD_BYTES;
    BrdEiArena arena;
    if (arena_need > SIZE_MAX
        || !brd_ei_arena_init(&arena, (size_t)arena_need)) {
        free(ins);
        brd_doc_end_group(doc);
        return false;
    }
    if (!zero
        && !es_block_apply(st, r0, r1, c0, c1, false, NULL, 0,
                           NULL, NULL, NULL, &be)) {
        brd_ei_arena_free(&arena);
        free(ins);
        brd_doc_end_group(doc);
        return false;
    }
    if (be.changed && !brd_ei_arena_pin(&arena, &be.ei)) {
        es_block_paste_partial_note(st, &be, NULL, 0);
        brd_doc_end_group(doc);
        brd_ei_arena_free(&arena);
        free(ins);
        return false;
    }

    int ins_count = 0;
    int caret_col = 0;
    bool caret_set = false;
    for (int r = r1; r >= r0; r--) {
        uint32_t cells = 0;
        es_row_cells(doc, r, &cells);
        uint32_t pad = c0 > cells ? c0 - cells : 0;
        uint32_t ins_col;
        if (zero) {
            BrdEditInfo split_ei;
            bool split = false;
            if (!es_axis_split_tab_at(st, r, c0, &split_ei, &split,
                                      &ins_col)) {
                brd_doc_end_group(doc);
                es_block_paste_partial_note(st, &be, ins, ins_count);
                brd_ei_arena_free(&arena);
                free(ins);
                return false;
            }
            if (split) {
                ins[ins_count] = split_ei;
                if (!brd_ei_arena_pin(&arena, &ins[ins_count])) {
                    es_block_paste_partial_note(st, &be, ins, ins_count);
                    brd_doc_end_group(doc);
                    brd_ei_arena_free(&arena);
                    free(ins);
                    return false;
                }
                ins_count++;
            }
        } else {
            ins_col = brd_grid_col_of_cell(doc, r, (int32_t)c0);
        }
        uint32_t blob_len = 0;
        uint8_t *blob = es_paste_rows_blob(rows, row_lens, nrows,
                                           doc->paste_eol, pad, &blob_len);
        if (!blob) {
            brd_doc_end_group(doc);
            es_block_paste_partial_note(st, &be, ins, ins_count);
            brd_ei_arena_free(&arena);
            free(ins);
            return false;
        }
        BrdEditInfo ei;
        int nr = r, nc = (int)ins_col;
        bool ok = brd_doc_insert_block(doc, r, ins_col, blob, blob_len,
                                       &ei, &nr, &nc);
        free(blob);
        if (!ok) {
            brd_doc_end_group(doc);
            es_block_paste_partial_note(st, &be, ins, ins_count);
            brd_ei_arena_free(&arena);
            free(ins);
            return false;
        }
        ins[ins_count++] = ei;
        if (r == active_row) {
            caret_col = nrows > 1 ? (int)row_lens[nrows - 1]
                                  : (int)(ins_col + pad + row_lens[0]);
            caret_set = true;
        }
    }
    brd_doc_end_group(doc);

    for (int i = 0; i + 1 < ins_count; i++) ins[i].next = &ins[i + 1];
    const BrdEditInfo *chain = NULL;
    if (be.changed) {
        be.ei.next = ins_count ? &ins[0] : NULL;
        chain = &be.ei;
    } else if (ins_count) {
        chain = &ins[0];
    }

    es_drop_block(st);
    if (caret_set) {
        int cr = active_row + (active_row - r0 + 1) * (nrows - 1);
        brd_edit_set_caret(st, cr, caret_col, true);
        brd_edit_finish_caret(st, vp, now_us);
    }
    {
        BrdOpSelSnap post = es_sel_snap_of(st);
        brd_doc_group_post_sel(doc, &post);
    }
    if (chain) es_notify_doc_changed(st, chain);
    brd_ei_arena_free(&arena);
    free(ins);
    return true;
}

bool es_block_move(BrdEditState *st, BrdEditMove cmd, bool extend,
                          uint64_t now_us, const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    (void)extend;
    if (!v->doc) return false;
    if (es_wrap_on(st)) return false;   /* block selection is unavailable */

    int row = v->caret_row;
    int32_t cell = v->caret_cell >= 0
        ? v->caret_cell
        : (int32_t)brd_grid_cell_of_col(v->doc, row,
                                        (uint32_t)v->caret_col);

    if (v->sel_mode != BRD_SEL_BLOCK) {
        st->banchor_row  = row;
        st->banchor_cell = cell;
        v->sel_mode      = BRD_SEL_BLOCK;
        v->has_selection = false;
    }

    switch (cmd) {
    case BRD_EDIT_MOVE_BLOCK_CHAR_LEFT:  cell--; break;
    case BRD_EDIT_MOVE_BLOCK_CHAR_RIGHT: cell++; break;
    case BRD_EDIT_MOVE_BLOCK_LINE_UP:    row--; break;
    case BRD_EDIT_MOVE_BLOCK_LINE_DOWN:  row++; break;
    case BRD_EDIT_MOVE_BLOCK_PAGE_UP:
        row -= vp->rows;
        break;
    case BRD_EDIT_MOVE_BLOCK_PAGE_DOWN:
        row += vp->rows;
        break;
    default: return false;
    }

    if (row < 0) row = 0;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    if (cell < 0) cell = 0;
    brd_view_set_block(v, st->banchor_row, st->banchor_cell, row, cell);
    es_block_set_active(st, row, cell);
    brd_edit_finish_caret(st, vp, now_us);
    return true;
}

