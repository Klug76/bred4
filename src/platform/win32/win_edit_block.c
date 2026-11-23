#include "win_edit_internal.h"
#include "core/brd_eaw.h"

/* BLOCK (cell-rectangle) geometry and edits. A rectangle is only cells in
 * BrdView.blk_*; byte spans are derived per row on demand, so tabs and
 * wide clusters keep the E4 rules: tabs are split into spaces at the
 * rectangle edge and a partially selected wide glyph is excluded whole. */

typedef struct {
    uint8_t *p;
    size_t   len, cap;
} ByteBuf;

static bool bb_reserve(ByteBuf *b, size_t extra)
{
    if (b->len + extra <= b->cap) return true;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < b->len + extra) cap *= 2;
    uint8_t *p = (uint8_t *)realloc(b->p, cap);
    if (!p) {
        brd_oom_report("malloc", "win_block.buf", cap, NULL);
        return false;
    }
    b->p = p;
    b->cap = cap;
    return true;
}

static bool bb_add(ByteBuf *b, const uint8_t *p, size_t n)
{
    if (n == 0) return true;
    if (!bb_reserve(b, n)) return false;
    memcpy(b->p + b->len, p, n);
    b->len += n;
    return true;
}

static bool bb_spaces(ByteBuf *b, size_t n)
{
    if (n == 0) return true;
    if (!bb_reserve(b, n)) return false;
    memset(b->p + b->len, ' ', n);
    b->len += n;
    return true;
}

static bool bb_eol(ByteBuf *b, BrdEol eol)
{
    static const uint8_t crlf[2] = { 0x0D, 0x0A };
    if (eol == BRD_EOL_CRLF || eol == BRD_EOL_NONE)
        return bb_add(b, crlf, 2);
    return bb_add(b, (const uint8_t *)(eol == BRD_EOL_CR ? "\r" : "\n"), 1);
}

typedef struct {
    int32_t  row;
    uint32_t col, old_len, new_len;
    size_t   new_off;
} PendingSpan;

typedef struct {
    PendingSpan *v;
    int          count, cap;
    uint8_t     *arena;
    size_t       arena_len, arena_cap;
} SpanSet;

static void span_set_free(SpanSet *s)
{
    free(s->v);
    free(s->arena);
    memset(s, 0, sizeof *s);
}

static bool span_set_add(SpanSet *s, int row, uint32_t col,
                         uint32_t old_len, const uint8_t *new_bytes,
                         uint32_t new_len)
{
    if (new_len) {
        if (s->arena_len + new_len > s->arena_cap) {
            size_t cap = s->arena_cap ? s->arena_cap : 256;
            while (cap < s->arena_len + new_len) cap *= 2;
            uint8_t *p = (uint8_t *)realloc(s->arena, cap);
            if (!p) {
                brd_oom_report("malloc", "win_block.spans", cap, NULL);
                return false;
            }
            s->arena = p;
            s->arena_cap = cap;
        }
        memcpy(s->arena + s->arena_len, new_bytes, new_len);
    }
    if (s->count == s->cap) {
        int cap = s->cap ? s->cap * 2 : 8;
        PendingSpan *v = (PendingSpan *)realloc(
            s->v, (size_t)cap * sizeof *v);
        if (!v) {
            brd_oom_report("malloc", "win_block.spans",
                           (size_t)cap * sizeof *v, NULL);
            return false;
        }
        s->v = v;
        s->cap = cap;
    }
    PendingSpan *ps = &s->v[s->count++];
    ps->row = row;
    ps->col = col;
    ps->old_len = old_len;
    ps->new_len = new_len;
    ps->new_off = s->arena_len;
    s->arena_len += new_len;
    return true;
}

static bool row_cells(BrdDoc *doc, int row, uint32_t *out)
{
    return brd_grid_line_cells_bounded(doc, row, BRD_GRID_MARK_CELLS, out);
}

/* Window of clusters covering the rectangle part of the row. False when
 * the row ends before c0 or the map cannot be built. */
static bool row_clusters_open(BrdDoc *doc, int row, uint32_t c0, uint32_t c1,
                              bool cells_known, uint32_t cells,
                              BrdDeriv **out_d, uint32_t *out_i)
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

static bool row_in_range(BrdDoc *doc, int row, uint32_t c0, uint32_t c1,
                         bool cells_known, uint32_t cells)
{
    if (cells_known && c0 >= cells) return false;
    BrdDeriv *d = NULL;
    uint32_t i = 0;
    if (!row_clusters_open(doc, row, c0, c1, cells_known, cells, &d, &i))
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
static bool row_leading_ws_until(BrdDoc *doc, int row, uint32_t c1)
{
    uint32_t cells = 0;
    bool known = row_cells(doc, row, &cells);
    uint32_t end = c1;
    if (known && end > cells) end = cells;
    if (end == 0) return true;

    BrdDeriv *d = NULL;
    uint32_t i = 0;
    if (!row_clusters_open(doc, row, 0, end, known, cells, &d, &i))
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

static bool block_rows_in_indent_zone(EditState *st)
{
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    uint32_t c1 = (uint32_t)v->blk_c1;
    for (int r = v->blk_r0; r <= v->blk_r1; r++)
        if (!row_leading_ws_until(doc, r, c1)) return false;
    return true;
}

static bool axis_row_insert_span(EditState *st, int row, uint32_t cell,
                                  const uint8_t *payload, uint32_t payload_len,
                                  SpanSet *set);
static uint32_t paste_cells_from(uint32_t start_cell, const uint8_t *p,
                                 uint32_t len, int tab_size);

/* Build the byte span of one row for a delete/replace. The replacement
 * keeps bytes outside the rectangle, splits an intersecting tab into
 * spaces around the selected cells, and preserves a partially selected
 * wide glyph. */
static bool block_row_span(EditState *st, int row, uint32_t c0, uint32_t c1,
                           bool replace, const uint8_t *payload,
                           uint32_t payload_len, SpanSet *set)
{
    BrdDoc *doc = st->core.view.doc;
    uint32_t cells = 0;
    bool known = row_cells(doc, row, &cells);
    uint32_t line_len = brd_doc_line_len(doc, row);

    if (replace && c0 == c1 && payload_len)
        return axis_row_insert_span(st, row, c0, payload, payload_len, set);

    ByteBuf nb = {0};
    bool have_span = false, payload_done = false;
    uint32_t span_start = 0, span_end = 0;
    uint32_t last_cell_end = 0;

    if (known && c0 >= cells) {
        if (!replace || payload_len == 0) return true;
        uint32_t pad = c0 - cells;
        bool ok = bb_spaces(&nb, pad)
               && bb_add(&nb, payload, payload_len)
               && span_set_add(set, row, line_len, 0, nb.p, (uint32_t)nb.len);
        free(nb.p);
        return ok;
    }

    BrdDeriv *d = NULL;
    uint32_t i = 0;
    if (!row_clusters_open(doc, row, c0, c1, known, cells, &d, &i)) {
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
            if (!bb_spaces(&nb, cs - cl_start)) goto oom;
            if (replace && !payload_done) {
                if (!bb_add(&nb, payload, payload_len)) goto oom;
                payload_done = true;
            }
            if (!bb_spaces(&nb, cl_end - ce)) goto oom;
        } else if (cl->cells > 1 && !full) {
            if (!bb_add(&nb, lb.ptr + cl->byte_off, cl->byte_len)) goto oom;
        } else if (replace && !payload_done) {
            if (!bb_add(&nb, payload, payload_len)) goto oom;
            payload_done = true;
        }
    }

    if (replace && !payload_done) {
        bool past_eol = known ? c1 > cells
                              : (have_span && span_end == lb.len
                                 && c1 > last_cell_end);
        if (past_eol) {
            if (!bb_add(&nb, payload, payload_len)) goto oom;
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
                 || (nb.p && memcmp(nb.p, lb.ptr + span_start, old_len) == 0));
    bool ok = same || span_set_add(set, row, span_start, old_len,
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
} BlockEdit;

static bool block_build_spans(EditState *st, int r0, int r1,
                              uint32_t c0, uint32_t c1,
                              bool replace, const uint8_t *payload,
                              uint32_t payload_len,
                              const uint8_t *const *row_payload,
                              const uint32_t *row_lens,
                              const bool *row_mask, SpanSet *set)
{
    for (int r = r0; r <= r1; r++) {
        if (row_mask && !row_mask[r - r0]) continue;
        const uint8_t *pl = row_payload ? row_payload[r - r0] : payload;
        uint32_t pl_len = row_lens ? row_lens[r - r0] : payload_len;
        if (!block_row_span(st, r, c0, c1, replace, pl, pl_len, set))
            return false;
    }
    return true;
}

static bool span_set_apply(EditState *st, SpanSet *set, BlockEdit *out)
{
    memset(out, 0, sizeof *out);
    if (set->count == 0) {
        span_set_free(set);
        return true;
    }

    BrdReplaceSpan *spans = (BrdReplaceSpan *)malloc(
        (size_t)set->count * sizeof *spans);
    if (!spans) {
        brd_oom_report("malloc", "win_block.spans.out",
                       (size_t)set->count * sizeof *spans, NULL);
        span_set_free(set);
        return false;
    }
    for (int i = 0; i < set->count; i++) {
        PendingSpan *ps = &set->v[i];
        spans[i] = (BrdReplaceSpan){
            .row = ps->row,
            .col = ps->col,
            .old_len = ps->old_len,
            .new_bytes = ps->new_len ? set->arena + ps->new_off : NULL,
            .new_len = ps->new_len,
        };
    }

    BrdView *v = &st->core.view;
    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_pre(v->doc, &pre);
    bool ok = brd_doc_replace_spans(v->doc, spans, set->count,
                                    v->caret_row, v->caret_col, &out->ei);
    brd_doc_end_group(v->doc);
    free(spans);
    span_set_free(set);
    if (!ok) return false;
    out->changed = true;
    return true;
}

static bool block_apply(EditState *st, int r0, int r1,
                        uint32_t c0, uint32_t c1,
                        bool replace, const uint8_t *payload,
                        uint32_t payload_len,
                        const uint8_t *const *row_payload,
                        const uint32_t *row_lens,
                        const bool *row_mask, BlockEdit *out)
{
    SpanSet set = {0};
    BrdDoc *doc = st->core.view.doc;
    if (!doc) {
        memset(out, 0, sizeof *out);
        return false;
    }
    if (!block_build_spans(st, r0, r1, c0, c1, replace, payload,
                           payload_len, row_payload, row_lens,
                           row_mask, &set)) {
        span_set_free(&set);
        memset(out, 0, sizeof *out);
        return false;
    }
    return span_set_apply(st, &set, out);
}

/* Cell -> byte column without a whole-line cells walk: the bounded scalar
 * decides the past-EOL case, the cluster map resolves the boundary. */
static int block_col_of_cell(BrdDoc *doc, int row, int32_t cell)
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

/* Insert payload at a zero-width axis cell on one row. A tab is split
 * around the insertion point, a wide glyph is never cut (the insertion
 * snaps to its nearest byte edge), and cells past EOL are padded. */
static bool axis_row_insert_span(EditState *st, int row, uint32_t cell,
                                 const uint8_t *payload, uint32_t payload_len,
                                 SpanSet *set)
{
    BrdDoc *doc = st->core.view.doc;
    uint32_t cells = 0;
    bool known = row_cells(doc, row, &cells);
    uint32_t line_len = brd_doc_line_len(doc, row);

    if (known && cell >= cells) {
        ByteBuf nb = {0};
        bool ok = bb_spaces(&nb, cell - cells)
               && bb_add(&nb, payload, payload_len)
               && span_set_add(set, row, line_len, 0,
                               nb.p, (uint32_t)nb.len);
        free(nb.p);
        return ok;
    }

    BrdGridCluster cl;
    if (brd_grid_cluster_at_cell(doc, row, (int32_t)cell, &cl)) {
        uint32_t first = cl.first_cell;
        uint32_t end   = first + cl.cells;
        if (cl.kind == BRD_CLUSTER_TAB && cell > first && cell < end) {
            ByteBuf nb = {0};
            bool ok = bb_spaces(&nb, cell - first)
                   && bb_add(&nb, payload, payload_len)
                   && bb_spaces(&nb, end - cell)
                   && span_set_add(set, row, cl.byte_off, cl.byte_len,
                                   nb.p, (uint32_t)nb.len);
            free(nb.p);
            return ok;
        }
        uint32_t col;
        if (cell <= first)
            col = cl.byte_off;
        else if (cell >= end)
            col = cl.byte_off + cl.byte_len;
        else
            col = 2u * (cell - first) < cl.cells
                ? cl.byte_off : cl.byte_off + cl.byte_len;
        return span_set_add(set, row, col, 0, payload, payload_len);
    }

    uint32_t col = brd_grid_col_of_cell(doc, row, (int32_t)cell);
    if (col == UINT32_MAX) col = line_len;
    return span_set_add(set, row, col, 0, payload, payload_len);
}

static void block_finish(EditState *st, int row, int32_t cell)
{
    BrdView *v = &st->core.view;
    brd_view_clear_selection(v);
    v->caret_cell = -1;
    v->caret_voff = 0;
    if (!wrap_on(st) && v->vspace) {
        set_caret_cell(st, row, cell, -1, true);
    } else {
        set_caret(st, row, block_col_of_cell(v->doc, row, cell), true);
    }
    finish_caret(st);
}

static void block_commit(EditState *st, const BlockEdit *be,
                         int row, int32_t cell)
{
    block_finish(st, row, cell);
    if (be->changed) {
        BrdOpSelSnap post = sel_snap_of(st);
        brd_doc_group_post_sel(st->core.view.doc, &post);
        win_edit_notify_doc_changed(st, &be->ei);
    }
}

bool win_block_is_axis(const EditState *st)
{
    const BrdView *v = &st->core.view;
    return v->doc && v->sel_mode == BRD_SEL_BLOCK && v->has_selection
        && v->blk_c0 == v->blk_c1 && v->blk_r0 < v->blk_r1;
}

/* Keep the zero-width rectangle as the caret axis after an edit. */
static void axis_commit(EditState *st, int32_t cell, int active_row,
                        const BlockEdit *be)
{
    BrdView *v = &st->core.view;
    if (cell < 0) cell = 0;
    v->blk_c0 = v->blk_c1 = cell;
    st->core.banchor_cell = cell;
    v->sel_mode = BRD_SEL_BLOCK;
    v->has_selection = true;
    block_set_active(st, active_row, cell);
    if (be && be->changed) {
        BrdOpSelSnap post = sel_snap_of(st);
        brd_doc_group_post_sel(v->doc, &post);
        win_edit_notify_doc_changed(st, &be->ei);
    }
    finish_caret(st);
}

static void axis_map_point(EditState *st, const BrdEditInfo *chain,
                           int32_t *row, int32_t *col)
{
    for (const BrdEditInfo *e = chain; e; e = e->next)
        brd_view_apply_edit_point(&st->core.view, e, row, col);
}

/* A structural edit (join/split/full paste) cannot stay a contiguous
 * rectangle: keep the text edits and collapse the axis to one caret. */
static void axis_collapse(EditState *st, const BrdEditInfo *chain,
                          int32_t row, int32_t col)
{
    BrdView *v = &st->core.view;
    drop_block(st);
    set_caret(st, row, col, true);
    if (chain) {
        BrdOpSelSnap post = sel_snap_of(st);
        brd_doc_group_post_sel(v->doc, &post);
        win_edit_notify_doc_changed(st, chain);
    }
    finish_caret(st);
}

/* One-cell delete for the axis at `cell`: tab loses one cell and becomes
 * spaces, a wide cluster disappears whole. Past EOL is a no-op. */
static bool axis_delete_row_span(EditState *st, int row, uint32_t cell,
                                 bool left, SpanSet *set)
{
    BrdDoc *doc = st->core.view.doc;
    if (left && cell == 0) return true;
    uint32_t target = left ? cell - 1 : cell;
    uint32_t cells = 0;
    if (row_cells(doc, row, &cells) && target >= cells) return true;
    BrdGridCluster cl;
    if (!brd_grid_cluster_at_cell(doc, row, (int32_t)target, &cl))
        return true;
    if (cl.kind == BRD_CLUSTER_TAB && cl.cells > 1) {
        ByteBuf nb = {0};
        bool ok = bb_spaces(&nb, cl.cells - 1)
               && span_set_add(set, row, cl.byte_off, cl.byte_len,
                               nb.p, (uint32_t)nb.len);
        free(nb.p);
        return ok;
    }
    return span_set_add(set, row, cl.byte_off, cl.byte_len, NULL, 0);
}

static bool axis_apply_row_delete(EditState *st, int row, uint32_t cell,
                                  bool left, BrdEditInfo *out, bool *changed)
{
    SpanSet set = {0};
    *changed = false;
    if (!axis_delete_row_span(st, row, cell, left, &set)) {
        span_set_free(&set);
        return false;
    }
    if (set.count == 0) {
        span_set_free(&set);
        return true;
    }
    PendingSpan *ps = &set.v[0];
    BrdReplaceSpan sp = {
        .row = ps->row,
        .col = ps->col,
        .old_len = ps->old_len,
        .new_bytes = ps->new_len ? set.arena + ps->new_off : NULL,
        .new_len = ps->new_len,
    };
    BrdView *v = &st->core.view;
    bool ok = brd_doc_replace_spans(v->doc, &sp, 1,
                                    v->caret_row, v->caret_col, out);
    span_set_free(&set);
    if (ok) *changed = true;
    return ok;
}

bool win_block_axis_insert(EditState *st, const uint8_t *payload,
                           uint32_t len)
{
    if (!win_block_is_axis(st) || !payload || !len) return false;
    BrdView *v = &st->core.view;
    int32_t cell = v->blk_c0;
    int active = v->caret_row;
    uint32_t out_cell = paste_cells_from((uint32_t)cell, payload, len,
                                         v->doc->tab_size);
    BlockEdit be;
    if (!block_apply(st, v->blk_r0, v->blk_r1, (uint32_t)cell,
                     (uint32_t)cell, true, payload, len,
                     NULL, NULL, NULL, &be))
        return false;
    if (!be.changed) return true;
    axis_commit(st, (int32_t)out_cell, active, &be);
    return true;
}

static bool axis_backspace_join(EditState *st)
{
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    int active = v->caret_row;
    int32_t mrow = active, mcol = v->caret_col;

    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);
    int n = r1 - r0 + 1;
    BrdEditInfo *steps = (BrdEditInfo *)calloc((size_t)n, sizeof *steps);
    if (!steps) {
        brd_oom_report("malloc", "win_block.axis.join",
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
    axis_map_point(st, &steps[0], &mrow, &mcol);
    axis_collapse(st, &steps[0], mrow, mcol);
    free(steps);
    return true;
}

bool win_block_axis_backspace(EditState *st)
{
    if (!win_block_is_axis(st)) return false;
    BrdView *v = &st->core.view;
    int32_t cell = v->blk_c0;
    int active = v->caret_row;
    if (cell <= 0) return axis_backspace_join(st);

    SpanSet set = {0};
    for (int r = v->blk_r0; r <= v->blk_r1; r++) {
        if (!axis_delete_row_span(st, r, (uint32_t)cell, true, &set)) {
            span_set_free(&set);
            return false;
        }
    }
    BlockEdit be;
    if (!span_set_apply(st, &set, &be)) return false;
    axis_commit(st, cell - 1, active, &be);
    return true;
}

bool win_block_axis_delete(EditState *st)
{
    if (!win_block_is_axis(st)) return false;
    BrdView *v = &st->core.view;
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
        SpanSet set = {0};
        for (int r = r0; r <= r1; r++) {
            if (!axis_delete_row_span(st, r, cell, false, &set)) {
                span_set_free(&set);
                return false;
            }
        }
        BlockEdit be;
        if (!span_set_apply(st, &set, &be)) return false;
        axis_commit(st, (int32_t)cell, active, &be);
        return true;
    }

    int32_t mrow = active, mcol = v->caret_col;
    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);
    int n = r1 - r0 + 1;
    BrdEditInfo *steps = (BrdEditInfo *)calloc((size_t)n, sizeof *steps);
    if (!steps) {
        brd_oom_report("malloc", "win_block.axis.delete",
                       (size_t)n * sizeof *steps, NULL);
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
            if (!axis_apply_row_delete(st, r, cell, false, &ei, &changed)) {
                failed = true;
                break;
            }
            if (changed) steps[count++] = ei;
        } else {
            BrdEditInfo ei;
            if (brd_doc_delete_fwd(doc, r,
                                   (int)brd_doc_line_len(doc, r), 1, &ei))
                steps[count++] = ei;
        }
    }
    brd_doc_end_group(doc);
    if (failed) {
        win_log(WIN_LOG_ERROR, "axis delete: edit failed");
        if (!count) {
            free(steps);
            return false;
        }
    }
    if (!count) {
        free(steps);
        return true;
    }
    for (int i = 0; i + 1 < count; i++)
        steps[i].next = &steps[i + 1];
    axis_map_point(st, &steps[0], &mrow, &mcol);
    axis_collapse(st, &steps[0], mrow, mcol);
    free(steps);
    return true;
}

/* Split a tab at the zero-width axis cell before a multi-line insert, so
 * the block paste keeps the same cell geometry as row-wise insertion. */
static bool axis_split_tab_at(EditState *st, int row, uint32_t cell,
                              BrdEditInfo *out, bool *changed,
                              uint32_t *byte_col)
{
    BrdDoc *doc = st->core.view.doc;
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
        brd_oom_report("malloc", "win_block.axis.tab", cl.cells, NULL);
        return false;
    }
    memset(sp, ' ', cl.cells);
    SpanSet set = {0};
    bool ok = span_set_add(&set, row, cl.byte_off, cl.byte_len,
                           sp, cl.cells);
    free(sp);
    if (!ok) {
        span_set_free(&set);
        return false;
    }
    PendingSpan *ps = &set.v[0];
    BrdReplaceSpan ssp = {
        .row = ps->row,
        .col = ps->col,
        .old_len = ps->old_len,
        .new_bytes = ps->new_len ? set.arena + ps->new_off : NULL,
        .new_len = ps->new_len,
    };
    BrdView *v = &st->core.view;
    ok = brd_doc_replace_spans(doc, &ssp, 1,
                               v->caret_row, v->caret_col, out);
    span_set_free(&set);
    if (!ok) return false;
    *byte_col = cl.byte_off + (cell - cl.first_cell);
    *changed = true;
    return true;
}

bool win_block_axis_enter(EditState *st)
{
    if (!win_block_is_axis(st)) return false;
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t cell = (uint32_t)v->blk_c0;
    int active = v->caret_row;
    int32_t mrow = active, mcol = v->caret_col;

    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);
    int cap = 2 * (r1 - r0 + 1);
    BrdEditInfo *steps = (BrdEditInfo *)calloc((size_t)cap, sizeof *steps);
    if (!steps) {
        brd_oom_report("malloc", "win_block.axis.enter",
                       (size_t)cap * sizeof *steps, NULL);
        brd_doc_end_group(doc);
        return false;
    }
    int count = 0;
    bool failed = false;
    for (int r = r1; r >= r0 && !failed; r--) {
        uint32_t col;
        BrdEditInfo split_ei;
        bool split = false;
        if (!axis_split_tab_at(st, r, cell, &split_ei, &split, &col)) {
            failed = true;
            break;
        }
        if (split) steps[count++] = split_ei;
        BrdEditInfo ei;
        int nr = r, nc = (int)col;
        if (!brd_doc_enter(doc, r, (int)col, &ei, &nr, &nc)) {
            failed = true;
            break;
        }
        steps[count++] = ei;
    }
    brd_doc_end_group(doc);
    if (failed && !count) {
        free(steps);
        return false;
    }
    if (failed)
        win_log(WIN_LOG_ERROR, "axis enter: edit failed");
    for (int i = 0; i + 1 < count; i++)
        steps[i].next = &steps[i + 1];
    axis_map_point(st, &steps[0], &mrow, &mcol);
    axis_collapse(st, &steps[0], mrow, mcol);
    free(steps);
    return true;
}

bool win_block_collapse_to_cell(EditState *st, int32_t cell)
{
    BrdView *v = &st->core.view;
    if (v->sel_mode != BRD_SEL_BLOCK || !v->has_selection
        || v->blk_r0 >= v->blk_r1)
        return false;
    if (cell < 0) cell = 0;
    v->blk_c0 = v->blk_c1 = cell;
    st->core.banchor_cell = cell;
    v->sel_mode = BRD_SEL_BLOCK;
    v->has_selection = true;
    block_set_active(st, v->caret_row, cell);
    finish_caret(st);
    return true;
}

bool win_block_copy_text(EditState *st, uint8_t **out, uint32_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    if (!doc || v->sel_mode != BRD_SEL_BLOCK || !v->has_selection)
        return false;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t c0 = (uint32_t)v->blk_c0, c1 = (uint32_t)v->blk_c1;
    if (r0 < 0) r0 = 0;
    if (r1 >= doc->line_count) r1 = doc->line_count - 1;
    if (r0 > r1 || c1 <= c0) return false;

    ByteBuf b = {0};
    for (int r = r0; r <= r1; r++) {
        uint32_t cells = 0;
        bool known = row_cells(doc, r, &cells);
        uint32_t pos = c0;
        if (!known || pos < cells) {
            BrdDeriv *d = NULL;
            uint32_t i = 0;
            if (!row_clusters_open(doc, r, c0, c1, known, cells, &d, &i)) {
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
                    if (!bb_spaces(&b, ce - cs)) goto oom;
                } else if (!bb_add(&b, lb.ptr + cl->byte_off, cl->byte_len)) {
                    goto oom;
                }
                pos = ce;
                if (ce >= c1) break;
            }
        }
        if (pos < c1 && st->core.view.vspace && !bb_spaces(&b, c1 - pos))
            goto oom;
        if (r < r1 && !bb_eol(&b, doc->paste_eol)) goto oom;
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

bool win_block_delete(EditState *st)
{
    BrdView *v = &st->core.view;
    if (v->sel_mode != BRD_SEL_BLOCK || !v->has_selection) return false;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t c0 = (uint32_t)v->blk_c0, c1 = (uint32_t)v->blk_c1;
    BlockEdit be;
    if (!block_apply(st, r0, r1, c0, c1, false, NULL, 0,
                     NULL, NULL, NULL, &be))
        return false;
    block_commit(st, &be, r0, (int32_t)c0);
    return true;
}

bool win_block_replace(EditState *st, const uint8_t *payload, uint32_t len)
{
    BrdView *v = &st->core.view;
    if (v->sel_mode != BRD_SEL_BLOCK || !v->has_selection) return false;
    if (!payload && len) return false;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    uint32_t c0 = (uint32_t)v->blk_c0, c1 = (uint32_t)v->blk_c1;
    BlockEdit be;
    if (!block_apply(st, r0, r1, c0, c1, true, payload, len,
                     NULL, NULL, NULL, &be))
        return false;
    block_commit(st, &be, r0, (int32_t)c0);
    return true;
}

/* Indent/outdent the block rows in the leading-whitespace zone, keeping
 * the rectangle selected and shifting it with the text. */
static bool block_indent_zone(EditState *st, bool outdent)
{
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    int r0 = v->blk_r0, r1 = v->blk_r1;
    int n = r1 - r0 + 1;
    int8_t *deltas = (int8_t *)malloc((size_t)n);
    if (!deltas) {
        brd_oom_report("malloc", "win_block.indent.deltas", (size_t)n, NULL);
        return false;
    }

    int active_row = v->caret_row;
    int32_t active_cell = v->caret_cell;
    uint32_t cells_before = 0;
    bool cells_known = row_cells(doc, active_row, &cells_before);

    BrdOpSelSnap pre = sel_snap_of(st);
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
        if (row_cells(doc, active_row, &cells_after))
            cell_delta = (int32_t)cells_after - (int32_t)cells_before;
    }
    free(deltas);

    int32_t c0 = v->blk_c0 + cell_delta;
    int32_t c1 = v->blk_c1 + cell_delta;
    int32_t anchor = st->core.banchor_cell + cell_delta;
    if (c0 < 0) c0 = 0;
    if (c1 < c0) c1 = c0;
    if (anchor < 0) anchor = 0;
    active_cell += cell_delta;
    if (active_cell < 0) active_cell = 0;

    st->core.banchor_cell = anchor;
    block_set_active(st, active_row, active_cell);
    brd_view_set_block(v, st->core.banchor_row, st->core.banchor_cell,
                       active_row, v->caret_cell);
    if (v->sel_mode != BRD_SEL_BLOCK) {
        /* the rectangle collapsed */
        block_finish(st, active_row, active_cell);
    } else {
        BrdOpSelSnap post = sel_snap_of(st);
        brd_doc_group_post_sel(doc, &post);
    }
    win_edit_notify_doc_changed(st, &ei);
    finish_caret(st);
    return true;
}

/* Delete up to one indent step of whitespace immediately left of c0 on
 * every row that has whitespace there; other rows stay untouched. */
static bool block_outdent_left(EditState *st, uint32_t c0, int r0, int r1)
{
    BrdView *v = &st->core.view;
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
        brd_oom_report("malloc", "win_block.outdent.mask", (size_t)n, NULL);
        return false;
    }
    bool any = false;
    for (int r = r0; r <= r1; r++) {
        uint32_t cells = 0;
        bool known = row_cells(doc, r, &cells);
        if (row_in_range(doc, r, target, c0, known, cells)) {
            mask[r - r0] = true;
            any = true;
        }
    }
    if (!any) {
        free(mask);
        return false;
    }

    BlockEdit be;
    bool ok = block_apply(st, r0, r1, target, c0, false, NULL, 0,
                          NULL, NULL, mask, &be);
    free(mask);
    if (!ok) return false;
    if (!be.changed) return false;

    int32_t c0n = (int32_t)c0 - (int32_t)step;
    int32_t c1n = v->blk_c1 - (int32_t)step;
    int32_t anchor = st->core.banchor_cell - (int32_t)step;
    int32_t active = v->caret_cell - (int32_t)step;
    if (c0n < 0) c0n = 0;
    if (c1n < c0n) c1n = c0n;
    if (anchor < 0) anchor = 0;
    if (active < 0) active = 0;
    st->core.banchor_cell = anchor;
    block_set_active(st, v->caret_row, active);
    brd_view_set_block(v, st->core.banchor_row, st->core.banchor_cell,
                       v->caret_row, v->caret_cell);
    if (v->sel_mode != BRD_SEL_BLOCK) {
        block_finish(st, v->caret_row, active);
    } else {
        BrdOpSelSnap post = sel_snap_of(st);
        brd_doc_group_post_sel(doc, &post);
    }
    win_edit_notify_doc_changed(st, &be.ei);
    finish_caret(st);
    return true;
}

bool win_block_tab(EditState *st, bool outdent)
{
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    if (!doc || v->sel_mode != BRD_SEL_BLOCK || !v->has_selection)
        return false;
    if (wrap_on(st)) return false;

    if (v->blk_c0 == 0 && block_rows_in_indent_zone(st))
        return block_indent_zone(st, outdent);
    if (outdent) return block_outdent_left(st, (uint32_t)v->blk_c0,
                                           v->blk_r0, v->blk_r1);

    if (win_block_is_axis(st)) {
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
                    brd_oom_report("malloc", "win_block.axis.tab", n, NULL);
                    return false;
                }
            }
            memset(spaces, ' ', n);
            bool ok = win_block_axis_insert(st, spaces, n);
            if (spaces != stack_spaces) free(spaces);
            return ok;
        }
        return win_block_axis_insert(st, (const uint8_t *)"\t", 1);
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
                brd_oom_report("malloc", "win_block.tab.spaces", n, NULL);
                return false;
            }
        }
        memset(spaces, ' ', n);
        bool ok = win_block_replace(st, spaces, n);
        if (spaces != stack_spaces) free(spaces);
        return ok;
    }
    return win_block_replace(st, (const uint8_t *)"\t", 1);
}

/* Cells taken by `len` payload bytes starting at `start_cell` (tab stops
 * are relative to the insertion column). */
static uint32_t paste_cells_from(uint32_t start_cell, const uint8_t *p,
                                 uint32_t len, int tab_size)
{
    if (tab_size < 1) tab_size = 1;
    uint32_t cell = start_cell;
    uint32_t off = 0;
    while (off < len) {
        uint32_t cp = brd_sesc_cp_at(p + off, len - off);
        uint32_t n  = brd_sesc_seq_len(p + off, len - off);
        if (!n) n = 1;
        off += n;
        if (cp == '\t')
            cell += (uint32_t)tab_size - cell % (uint32_t)tab_size;
        else
            cell += brd_eaw_cells(cp);
    }
    return cell;
}

/* brd_doc_insert_block blob for nrows clip lines with pad_first spaces on
 * the first one; the last piece has no EOL (the receiver keeps its tail). */
static uint8_t *paste_rows_blob(const uint8_t *const *rows,
                                const uint32_t *lens, int nrows,
                                BrdEol eol, uint32_t pad_first,
                                uint32_t *out_len)
{
    uint64_t total = 4 + pad_first;
    for (int i = 0; i < nrows; i++) total += 5 + lens[i];
    if (total > UINT32_MAX) return NULL;
    uint8_t *blob = (uint8_t *)malloc((size_t)total);
    if (!blob) {
        brd_oom_report("malloc", "win_edit.paste.rows", (size_t)total, NULL);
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

/* Paste clip lines over a BLOCK rectangle.
 *
 * nrows == M (or nrows == 1) replaces the rectangle row by row. Otherwise
 * (or force_full) every one of the M rectangle rows receives the whole
 * fragment, growing the document by (nrows-1)*M lines — the VS Code
 * multi-cursor behavior; the classic rectangle model is backlog. */
bool win_block_paste_rows(EditState *st, const uint8_t *const *rows,
                          const uint32_t *row_lens, int nrows,
                          bool force_full)
{
    BrdView *v = &st->core.view;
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
        BlockEdit be;
        if (!block_apply(st, r0, r1, c0, c1, true, payload, payload_len,
                         row_payload, row_lens_src, NULL, &be))
            return false;

        const uint8_t *pl = row_payload ? row_payload[active_row - r0]
                                        : payload;
        uint32_t pl_len = row_lens_src ? row_lens_src[active_row - r0]
                                       : payload_len;
        uint32_t end_cell = paste_cells_from(c0, pl, pl_len, doc->tab_size);
        if (zero) {
            bool same = true;
            for (int r = r0; r <= r1 && same; r++) {
                const uint8_t *p = row_payload ? row_payload[r - r0] : payload;
                uint32_t l = row_lens_src ? row_lens_src[r - r0] : payload_len;
                if (paste_cells_from(c0, p, l, doc->tab_size) != end_cell)
                    same = false;
            }
            if (!be.changed) return true;
            if (same) {
                axis_commit(st, (int32_t)end_cell, active_row, &be);
            } else {
                axis_collapse(st, &be.ei, active_row,
                              block_col_of_cell(doc, active_row,
                                                (int32_t)end_cell));
            }
            return true;
        }
        block_finish(st, active_row, (int32_t)end_cell);
        if (be.changed) {
            BrdOpSelSnap post = sel_snap_of(st);
            brd_doc_group_post_sel(doc, &post);
            win_edit_notify_doc_changed(st, &be.ei);
        }
        return true;
    }

    BrdOpSelSnap pre = sel_snap_of(st);
    brd_doc_begin_group_pre(doc, &pre);

    BlockEdit be;
    memset(&be, 0, sizeof be);
    if (!zero
        && !block_apply(st, r0, r1, c0, c1, false, NULL, 0,
                        NULL, NULL, NULL, &be)) {
        brd_doc_end_group(doc);
        return false;
    }

    BrdEditInfo *ins = (BrdEditInfo *)calloc((size_t)2 * m, sizeof *ins);
    if (!ins) {
        brd_oom_report("malloc", "win_block.paste.ins",
                       (size_t)2 * m * sizeof *ins, NULL);
        brd_doc_end_group(doc);
        return false;
    }

    int ins_count = 0;
    int caret_col = 0;
    bool caret_set = false;
    for (int r = r1; r >= r0; r--) {
        uint32_t cells = 0;
        row_cells(doc, r, &cells);
        uint32_t pad = c0 > cells ? c0 - cells : 0;
        uint32_t ins_col;
        if (zero) {
            BrdEditInfo split_ei;
            bool split = false;
            if (!axis_split_tab_at(st, r, c0, &split_ei, &split, &ins_col)) {
                brd_doc_end_group(doc);
                free(ins);
                return false;
            }
            if (split) ins[ins_count++] = split_ei;
        } else {
            ins_col = brd_grid_col_of_cell(doc, r, (int32_t)c0);
        }
        uint32_t blob_len = 0;
        uint8_t *blob = paste_rows_blob(rows, row_lens, nrows,
                                        doc->paste_eol, pad, &blob_len);
        if (!blob) {
            brd_doc_end_group(doc);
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

    drop_block(st);
    if (caret_set) {
        int cr = active_row + (active_row - r0 + 1) * (nrows - 1);
        set_caret(st, cr, caret_col, true);
        finish_caret(st);
    }
    {
        BrdOpSelSnap post = sel_snap_of(st);
        brd_doc_group_post_sel(doc, &post);
    }
    if (chain) win_edit_notify_doc_changed(st, chain);
    free(ins);
    return true;
}
