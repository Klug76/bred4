#include "brd_edit_state_internal.h"

#include <string.h>

#define ES_MATCH_PEEK_CELLS 8             /* win MATCH_PEEK_CELLS */

/* ── find / match reveal (T5.2a, port of win_edit_edit.c) ───────────── */

static bool find_fresh(const BrdEditState *st)
{
    return st->view.doc && st->find_hit_valid
        && st->find_hit_doc_id == st->view.doc->doc_id
        && st->find_hit_version == st->view.doc->content_version;
}

static bool find_total_fresh(const BrdEditState *st)
{
    return st->view.doc && st->find_total_valid
        && st->find_total_doc_id == st->view.doc->doc_id
        && st->find_total_version == st->view.doc->content_version;
}

/* Start point of a navigation search: the caret, moved past the current
 * hit when the caret sits inside it (restart = from its start). */
static void find_start_point(const BrdEditState *st, bool backward,
                             bool restart, int32_t *from_row,
                             uint32_t *from_col)
{
    const BrdView *v = &st->view;
    int32_t row = v->caret_row;
    uint32_t col = (uint32_t)(v->caret_col < 0 ? 0 : v->caret_col);
    bool fresh = find_fresh(st);
    if (fresh && restart) {
        row = st->find_hit.row;
        col = st->find_hit.col;
    } else if (fresh
               && (row > st->find_hit.row
                   || (row == st->find_hit.row
                       && col >= st->find_hit.col))
               && (row < st->find_hit.end_row
                   || (row == st->find_hit.end_row
                       && col <= st->find_hit.end_col))) {
        row = backward ? st->find_hit.row : st->find_hit.end_row;
        col = backward ? st->find_hit.col : st->find_hit.end_col;
    }
    *from_row = row;
    *from_col = col;
}

/* Cells of the current single-line stream selection; reveal and the
 * platform occlusion query agree on this span. */
static bool es_match_cells(const BrdEditState *st, int32_t *out_s,
                           int32_t *out_e, bool *out_caret_at_end)
{
    const BrdView *v = &st->view;
    if (!v->doc || !v->has_selection || v->sel_mode != BRD_SEL_STREAM
        || v->sel_row0 != v->sel_row1)
        return false;
    *out_s = (int32_t)es_edit_cell_of_col(st, v->sel_row0,
                                       (uint32_t)v->sel_col0);
    *out_e = (int32_t)es_edit_cell_of_col(st, v->sel_row1,
                                       (uint32_t)v->sel_col1);
    *out_caret_at_end = v->caret_row == v->sel_row1
                     && v->caret_col == v->sel_col1;
    return true;
}

static void es_match_visible_cells(BrdEditState *st, int32_t s, int32_t e,
                                   bool caret_at_end,
                                   const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    int32_t cells = vp->cells;
    if (cells < 3) return;
    int32_t room = cells - 2;                 /* last cell is the EOL pad */
    int32_t peek = ES_MATCH_PEEK_CELLS < room ? ES_MATCH_PEEK_CELLS : room;
    int32_t h = v->h_scroll;
    int32_t len = e - s;

    if (len <= room) {
        if (s >= h && e <= h + room) return;
        if (s < h) h = s;
        if (e > h + room) h = e - cells + 2;
    } else if (caret_at_end) {
        if (e > h + room) h = e - cells + 2;
        if (e - peek < h) h = e - peek;
    } else {
        if (s < h) h = s;
        if (s + peek > h + room) h = s + peek - cells + 2;
        if (h > s) h = s;
    }
    es_scroll_to_cells(st, h, vp);
}

void brd_edit_reveal_match(BrdEditState *st, const BrdEditViewport *vp)
{
    if (!st || !vp || !st->view.doc) return;
    BrdView *v = &st->view;
    int32_t s, e;
    bool caret_at_end;
    if (!es_match_cells(st, &s, &e, &caret_at_end)) return;

    if (!es_wrap_on(st)) {
        es_match_visible_cells(st, s, e, caret_at_end, vp);
        return;
    }

    int32_t cells = vp->cells;
    if (cells < 3) return;
    int32_t room = cells - 2;
    int32_t peek = ES_MATCH_PEEK_CELLS < room ? ES_MATCH_PEEK_CELLS : room;

    BrdWrap *w = v->wrap_state;
    int32_t last = e > s ? e - 1 : e;
    uint64_t vs = brd_wrap_cell_to_visual(w, v->doc, v->sel_row0,
                                          (uint32_t)s,
                                          BRD_WRAP_AFFINITY_START);
    uint64_t ve = brd_wrap_cell_to_visual(w, v->doc, v->sel_row1,
                                          (uint32_t)last,
                                          BRD_WRAP_AFFINITY_START);

    if (vs == ve) {
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(w, v->doc, (int64_t)vs, &wr)) return;
        int32_t base = (int32_t)wr.start_cell;
        es_match_visible_cells(st, s - base, e - base, caret_at_end, vp);
        return;
    }

    /* the match crosses a soft break: show both rows when they fit */
    if ((int64_t)ve - (int64_t)vs + 1 <= vp->rows) {
        int32_t lo = (int32_t)(ve - (uint64_t)vp->rows + 1);
        if (lo < 0) lo = 0;
        int32_t vtop = v->v_scroll;
        if (vtop > (int32_t)vs) vtop = (int32_t)vs;
        if (vtop < lo) vtop = lo;
        es_scroll_to_rows(st, vtop, vp);
    }

    /* horizontal follow-up in the caret's own visual row */
    int64_t caret_vrow = caret_at_end ? (int64_t)ve : (int64_t)vs;
    BrdWrapRow wr;
    if (!brd_wrap_visual_to_row(w, v->doc, caret_vrow, &wr)) return;
    int32_t base = (int32_t)wr.start_cell;
    int32_t cs = (caret_at_end ? e : s) - base;
    int32_t h = v->h_scroll;
    if (caret_at_end) {
        if (cs - peek < h) h = cs - peek;
    } else {
        if (cs + peek > h + room) h = cs + peek - cells + 2;
    }
    es_scroll_to_cells(st, h, vp);
}

void brd_edit_select_match(BrdEditState *st, const BrdFindMatch *hit,
                           bool backward, uint64_t now_us,
                           const BrdEditViewport *vp)
{
    if (!st || !hit || !vp || !st->view.doc) return;
    BrdView *v = &st->view;
    es_drop_block(st);
    brd_view_clear_selection(v);

    int row = hit->row;
    if (row < 0) row = 0;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    int32_t len = (int32_t)brd_doc_line_len(v->doc, row);
    int32_t start = hit->col > (uint32_t)len ? len : (int32_t)hit->col;

    int end_row = hit->end_row;
    if (end_row < row) end_row = row;
    if (end_row >= v->doc->line_count) end_row = v->doc->line_count - 1;
    int32_t end_len = (int32_t)brd_doc_line_len(v->doc, end_row);
    int32_t end = hit->end_col > (uint32_t)end_len
                ? end_len : (int32_t)hit->end_col;
    if (end_row == row && end < start) end = start;

    st->anchor_row = backward ? end_row : row;
    st->anchor_col = backward ? end : start;
    brd_edit_set_caret(st, backward ? row : end_row,
                       backward ? start : end, true);
    brd_view_set_stream(v, st->anchor_row, st->anchor_col,
                        v->caret_row, v->caret_col);
    st->banchor_row  = v->caret_row;
    st->banchor_cell = (int32_t)es_edit_cell_of_col(
        st, v->caret_row, (uint32_t)v->caret_col);
    brd_edit_finish_caret(st, vp, now_us);
    brd_edit_reveal_match(st, vp);
}

/* Shared search+apply tail: retry from the document edge when wrapping,
 * then select the hit and remember it. */
static bool es_find_run(BrdEditState *st, const BrdFindQuery *q,
                        bool backward, bool wrap, int32_t from_row,
                        uint32_t from_col, uint64_t now_us,
                        const BrdEditViewport *vp, BrdEditFind *out)
{
    BrdDoc *doc = st->view.doc;
    BrdFindStats stats = { 0, 0 };
    BrdFindMatch hit;
    memset(&hit, 0, sizeof hit);

    bool found = brd_find_search(doc, q, from_row, from_col, backward,
                                 &hit, &stats);
    if (!found && wrap) {
        int32_t wrap_row;
        uint32_t wrap_col = 0;
        if (q->range.active) {
            /* wrap stays inside the selection range */
            wrap_row = backward ? q->range.row1 : q->range.row0;
            wrap_col = backward ? q->range.col1 : q->range.col0;
        } else {
            wrap_row = backward ? doc->line_count : 0;
        }
        found = brd_find_search(doc, q, wrap_row, wrap_col, backward, &hit,
                                &stats);
    }
    if (out) {
        out->found = found;
        out->total = stats.total;
        out->rank  = found ? stats.rank : 0;
    }
    /* The pass saw every match in the range: seed the counter cache even
     * on a miss (the total is then 0). */
    brd_find_count_cache_store(doc, q, &st->find_count_cache, stats.total);
    if (!found) return false;

    brd_edit_select_match(st, &hit, backward, now_us, vp);
    st->find_hit         = hit;
    st->find_hit_valid   = true;
    st->find_hit_version = doc->content_version;
    st->find_hit_doc_id  = doc->doc_id;
    st->find_total       = stats.total;
    st->find_rank        = stats.rank;
    st->find_total_version = doc->content_version;
    st->find_total_doc_id  = doc->doc_id;
    st->find_total_valid   = true;
    return true;
}

bool brd_edit_find(BrdEditState *st, const BrdFindQuery *q, bool backward,
                   bool wrap, bool restart, uint64_t now_us,
                   const BrdEditViewport *vp, BrdEditFind *out)
{
    if (out) {
        out->found = false;
        out->total = 0;
        out->rank  = 0;
    }
    if (!st || !q || !q->bytes || !q->len || !vp || !st->view.doc)
        return false;

    int32_t from_row;
    uint32_t from_col;
    find_start_point(st, backward, restart, &from_row, &from_col);
    return es_find_run(st, q, backward, wrap, from_row, from_col,
                       now_us, vp, out);
}

bool brd_edit_find_next(BrdEditState *st, const BrdFindQuery *q, bool backward,
                        bool wrap, bool restart, uint64_t now_us,
                        const BrdEditViewport *vp, BrdEditFind *out)
{
    if (out) {
        out->found = false;
        out->total = BRD_FIND_TOTAL_UNKNOWN;
        out->rank  = 0;
    }
    if (!st || !q || !q->bytes || !q->len || !vp || !st->view.doc)
        return false;

    BrdDoc *doc = st->view.doc;
    int32_t from_row;
    uint32_t from_col;
    find_start_point(st, backward, restart, &from_row, &from_col);

    BrdFindMatch hit;
    memset(&hit, 0, sizeof hit);
    int32_t rank = 0;
    int32_t exact = -1;   /* set by a scan that ran to the range end */
    bool found = brd_find_next(doc, q, from_row, from_col, backward, &hit,
                               &rank, &exact);
    if (!found && wrap) {
        int32_t wrap_row;
        uint32_t wrap_col = 0;
        if (q->range.active) {
            wrap_row = backward ? q->range.row1 : q->range.row0;
            wrap_col = backward ? q->range.col1 : q->range.col0;
        } else {
            wrap_row = backward ? doc->line_count : 0;
        }
        found = brd_find_next(doc, q, wrap_row, wrap_col, backward, &hit,
                              &rank, NULL);
    }
    if (!found) {
        if (wrap) {
            /* Both passes covered the whole range: there is no match left. */
            st->find_hit_valid     = false;
            st->find_total         = 0;
            st->find_total_version = doc->content_version;
            st->find_total_doc_id  = doc->doc_id;
            st->find_total_valid   = true;
            brd_find_count_cache_store(doc, q, &st->find_count_cache, 0);
        } else if (exact >= 0) {
            /* the forward miss ran to the range end: the total is exact */
            st->find_total         = exact;
            st->find_total_version = doc->content_version;
            st->find_total_doc_id  = doc->doc_id;
            st->find_total_valid   = true;
            brd_find_count_cache_store(doc, q, &st->find_count_cache, exact);
        }
        if (out) {
            out->found = false;
            out->rank  = 0;
            out->total = wrap ? 0
                              : (find_total_fresh(st) ? st->find_total
                                                      : BRD_FIND_TOTAL_UNKNOWN);
        }
        return false;
    }

    brd_edit_select_match(st, &hit, backward, now_us, vp);
    st->find_hit         = hit;
    st->find_hit_valid   = true;
    st->find_hit_version = doc->content_version;
    st->find_hit_doc_id  = doc->doc_id;
    st->find_rank        = rank;
    if (out) {
        int32_t cached = 0;
        out->found = true;
        out->rank  = rank;
        out->total = find_total_fresh(st) ? st->find_total
                   : (brd_find_count_cache_get(doc, q, &st->find_count_cache,
                                               &cached)
                          ? cached
                          : BRD_FIND_TOTAL_UNKNOWN);
    }
    return true;
}

bool brd_edit_find_total(BrdEditState *st, const BrdFindQuery *q,
                         int32_t *out_total)
{
    if (out_total) *out_total = 0;
    if (!st || !q || !q->bytes || !q->len || !st->view.doc || !out_total)
        return false;

    int32_t total = 0;
    if (!brd_find_count_cached(st->view.doc, q, &st->find_count_cache,
                               &total))
        return false;
    if (find_fresh(st)) {
        st->find_total         = total;
        st->find_total_version = st->view.doc->content_version;
        st->find_total_doc_id  = st->view.doc->doc_id;
        st->find_total_valid   = true;
    }
    *out_total = total;
    return true;
}

bool brd_edit_find_collect(BrdEditState *st, const BrdFindQuery *q,
                           int32_t cap, BrdFindMatch **out_matches,
                           int32_t *out_count, int32_t *out_total)
{
    if (out_total) *out_total = 0;
    if (!st || !q || !st->view.doc) return false;
    int32_t total = 0;
    if (!brd_find_collect_capped(st->view.doc, q, cap, out_matches,
                                 out_count, &total))
        return false;
    brd_find_count_cache_store(st->view.doc, q, &st->find_count_cache, total);
    if (out_total) *out_total = total;
    return true;
}

bool brd_edit_find_live(BrdEditState *st, const BrdFindQuery *q, bool wrap,
                        int32_t anchor_row, uint32_t anchor_col,
                        uint64_t now_us, const BrdEditViewport *vp,
                        BrdEditFind *out)
{
    if (out) {
        out->found = false;
        out->total = 0;
        out->rank  = 0;
    }
    if (!st || !q || !q->bytes || !q->len || !vp || !st->view.doc)
        return false;

    BrdView *v = &st->view;
    if (q->range.active) {
        /* live search inside a selection always starts at its beginning */
        anchor_row = q->range.row0;
        anchor_col = q->range.col0;
    } else if (anchor_row < 0) {
        if (v->has_selection && v->sel_mode == BRD_SEL_STREAM) {
            anchor_row = v->sel_row0;
            anchor_col = (uint32_t)v->sel_col0;
        } else {
            anchor_row = v->caret_row;
            anchor_col = (uint32_t)(v->caret_col < 0 ? 0 : v->caret_col);
        }
    }
    return es_find_run(st, q, false, wrap, anchor_row, anchor_col,
                       now_us, vp, out);
}

bool brd_edit_find_state(const BrdEditState *st, BrdEditFind *out)
{
    bool fresh = find_fresh(st);
    if (out) {
        out->found = fresh;
        out->total = fresh
                   ? (find_total_fresh(st) ? st->find_total
                                           : BRD_FIND_TOTAL_UNKNOWN)
                   : 0;
        out->rank  = fresh ? st->find_rank : 0;
    }
    return fresh;
}

const BrdFindMatch *brd_edit_find_hit(const BrdEditState *st)
{
    return find_fresh(st) ? &st->find_hit : NULL;
}

void brd_edit_find_clear(BrdEditState *st)
{
    if (st) {
        st->find_hit_valid   = false;
        st->find_total_valid = false;
        brd_find_count_cache_clear(&st->find_count_cache);
    }
}

void brd_edit_find_total_clear(BrdEditState *st)
{
    if (st) {
        st->find_total_valid = false;
        brd_find_count_cache_clear(&st->find_count_cache);
    }
}
