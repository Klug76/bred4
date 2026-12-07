#include "brd_edit_state_internal.h"

#include "brd_deriv.h"
#include "brd_grid.h"

#include <string.h>

/* ── view persist (T1.4, port of win_edit_ctl.c) ────────────────────── */

static uint8_t es_persist_affinity(uint8_t a)
{
    return a == BRD_WRAP_AFFINITY_END ? BRD_WRAP_AFFINITY_END
                                      : BRD_WRAP_AFFINITY_START;
}

/* Snap a persisted byte column to a cluster boundary: the wrap layout
 * resolves it inside the target visual row (and seeds the deriv cell),
 * the doc walk keeps the no-wrap path. */
static int es_snap_col(BrdEditState *st, const BrdEditViewport *vp,
                       int row, uint32_t col)
{
    BrdView *v = &st->view;
    if (!v->doc || row < 0 || row >= v->doc->line_count) return 0;
    if (v->wrap && es_wrap_ensure_layout(st, vp)
        && brd_wrap_ensure_line(v->wrap_state, v->doc, row)) {
        uint32_t sb, sc;
        if (brd_wrap_snap_byte(v->wrap_state, v->doc, row, col, &sb, &sc)) {
            brd_deriv_note_cell(v->doc, row, sb, sc);
            return (int)sb;
        }
    }
    return (int)brd_doc_snap_col(v->doc, row, col);
}

/* Common restore tail: assign the snapshot onto the view, keep the
 * display flags, drop the selection, place the caret. Under wrap the
 * caret drives the viewport: rows above it are estimates until the scan
 * measures them, so the caret's row is pinned as the viewport top. */
static void es_restore_view(BrdEditState *st, const BrdEditViewport *vp,
                            const BrdView *snapshot)
{
    es_wrap_anchor_clear(st);

    BrdView *v = &st->view;
    BrdDoc *doc      = v->doc;

    int row = snapshot->caret_row;
    if (row < 0) row = 0;
    if (row >= doc->line_count) row = doc->line_count - 1;
    int col = snapshot->caret_col < 0
        ? 0
        : es_snap_col(st, vp, row, (uint32_t)snapshot->caret_col);

    brd_view_assign(v, snapshot, true);
    v->caret_affinity = es_persist_affinity(snapshot->caret_affinity);
    if (v->wrap) {
        /* the snapshot's v_scroll is logical (it comes from the persist
         * capture): in a wrapped pane the caret drives the view instead */
        v->h_scroll = 0;
        v->v_scroll = 0;
        brd_edit_wrap_sync(st, vp);
    }
    brd_view_clear_selection(v);
    brd_edit_set_caret(st, row, col, true);
    if (snapshot->caret_cell >= 0 && !es_wrap_on(st) && v->vspace)
        brd_edit_set_caret_cell(st, row, snapshot->caret_cell, -1, true);

    st->anchor_row  = v->caret_row;
    st->anchor_col  = v->caret_col;
    st->banchor_row = v->caret_row;
    st->banchor_cell = (int32_t)es_edit_cell_of_col(st, v->caret_row,
                                                 (uint32_t)v->caret_col);
    if (es_wrap_on(st)) {
        uint32_t cell = es_wrap_caret_cell(st);
        BrdWrapAffinity aff = v->caret_affinity == BRD_WRAP_AFFINITY_END
            ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
        uint32_t rrow = brd_wrap_row_of_cell(v->wrap_state, doc,
                                             v->caret_row, cell, aff);
        int64_t vr = (int64_t)brd_wrap_line_first_row(v->wrap_state,
                                                     v->caret_row) + rrow;
        if (vr < 0) vr = 0;
        if (vr > INT32_MAX) vr = INT32_MAX;
        v->v_scroll = (int32_t)vr;
        es_wrap_measure_viewport(st, vp);
        es_clamp_scroll(st, vp);
        es_wrap_anchor_reseat(st);
    } else {
        es_clamp_scroll(st, vp);
    }
    /* win restore reveals the caret only for the focused pane (the
     * inactive pane keeps its persisted scroll); a wrapped pane always
     * reveals because the caret drives the viewport */
    if (st->focused || es_wrap_on(st)) es_ensure_caret_visible(st, vp);
}

static void es_restore_view_at_cell(BrdEditState *st,
                                    const BrdEditViewport *vp,
                                    const BrdView *snapshot,
                                    int32_t caret_cell)
{
    BrdView snap = *snapshot;
    int row = snap.caret_row;
    if (row < 0) row = 0;
    if (row >= st->view.doc->line_count) row = st->view.doc->line_count - 1;
    if (caret_cell >= 0) {
        uint32_t col = UINT32_MAX;
        BrdView *v = &st->view;
        if (v->wrap && es_wrap_ensure_layout(st, vp)
            && brd_wrap_ensure_line(v->wrap_state, v->doc, row)
            && brd_wrap_cell_col(v->wrap_state, v->doc, row,
                                 (uint32_t)caret_cell, &col)) {
            uint32_t note_cell;
            if (brd_wrap_byte_cell(v->wrap_state, v->doc, row, col,
                                   &note_cell))
                brd_deriv_note_cell(v->doc, row, col, note_cell);
        } else {
            col = brd_grid_col_of_cell(st->view.doc, row, caret_cell);
        }
        if (col != UINT32_MAX) snap.caret_col = (int32_t)col;
    }
    es_restore_view(st, vp, &snap);
}

static bool es_restore_source(BrdEditState *st, const BrdEditViewport *vp,
                              const BrdView *snapshot,
                              size_t src_off, size_t line_off,
                              bool at_eol, uint8_t affinity)
{
    BrdDoc *doc = st->view.doc;
    if (!doc || !doc->file || !snapshot) return false;

    int row = 0;
    uint32_t col = 0;
    if (at_eol) {
        if (!brd_file_source_line_start(doc->file, line_off, &row))
            return false;
        if (row < 0) row = 0;
        if (row >= doc->line_count) row = doc->line_count - 1;
        col = brd_doc_line_len(doc, row);
    } else {
        if (!brd_file_source_point(doc->file, src_off, &row, &col, NULL))
            return false;
        if (row < 0) row = 0;
        if (row >= doc->line_count) row = doc->line_count - 1;
        uint32_t len = brd_doc_line_len(doc, row);
        if (col > len) col = len;
    }

    BrdView snap = *snapshot;
    snap.caret_row = row;
    snap.caret_col = (int32_t)col;
    snap.caret_cell = -1;
    snap.caret_voff = 0;
    snap.caret_affinity = es_persist_affinity(affinity);
    es_restore_view(st, vp, &snap);
    return true;
}

bool brd_edit_capture_persist(BrdEditState *st, const BrdSaveOpts *disk_opts,
                              BrdViewPersist *out)
{
    if (!st || !st->view.doc || !out) return false;
    BrdView *v = &st->view;

    brd_view_persist_init(out);
    out->flags = BRD_VIEW_HAS_CARET | BRD_VIEW_HAS_SCROLL;
    out->caret_row = v->caret_row;
    out->caret_col = v->caret_col;
    out->caret_cell = v->caret_cell;
    if (out->caret_cell < 0) {
        out->caret_cell = (int32_t)es_edit_cell_of_col(
            st, v->caret_row,
            v->caret_col < 0 ? 0u : (uint32_t)v->caret_col);
    }
    if (out->caret_cell >= 0) out->flags |= BRD_VIEW_HAS_CELL;
    out->caret_affinity = es_persist_affinity((uint8_t)v->caret_affinity);
    if (v->wrap && v->wrap_state) {
        /* the persist contract is logical rows: under wrap the runtime
         * value is a visual row, so store the top row's logical line. An
         * h offset there only exists below the width floor and means
         * cells inside a row: meaningless at another pane width. */
        out->h_scroll = 0;
        BrdWrapRow top;
        if (brd_wrap_visual_to_row(v->wrap_state, v->doc, v->v_scroll,
                                   &top))
            out->v_scroll = top.line;
        else
            out->v_scroll = v->caret_row;
    } else {
        out->h_scroll = v->h_scroll;
        out->v_scroll = v->v_scroll;
    }

    int row = v->caret_row;
    if (row < 0) row = 0;
    if (row >= v->doc->line_count) row = v->doc->line_count - 1;
    uint32_t col = v->caret_col < 0 ? 0 : (uint32_t)v->caret_col;
    uint32_t len = brd_doc_line_len(v->doc, row);
    if (col > len) col = len;
    out->src_at_eol = col == len;

    if (!disk_opts || !v->doc->file) return true;

    BrdSourceOffsets so;
    if (!brd_doc_source_offsets(v->doc, disk_opts, row, col, &so))
        return true;
    out->flags |= BRD_VIEW_HAS_SOURCE;
    out->src_off = (uint64_t)so.caret;
    out->src_line_off = (uint64_t)so.line;
    return true;
}

bool brd_edit_restore_persist(BrdEditState *st, const BrdViewPersist *p,
                              const BrdEditViewport *vp)
{
    if (!st || !p || !st->view.doc) return false;

    BrdView snap;
    memset(&snap, 0, sizeof snap);
    snap.doc = st->view.doc;
    snap.caret_row = p->caret_row;
    snap.caret_col = p->caret_col;
    snap.caret_cell = p->caret_cell;
    snap.caret_affinity = es_persist_affinity(p->caret_affinity);
    snap.h_scroll = p->h_scroll;
    snap.v_scroll = p->v_scroll;
    if (!(p->flags & BRD_VIEW_HAS_SOURCE) && p->src_at_eol) {
        int row = snap.caret_row;
        if (row < 0) row = 0;
        if (row >= st->view.doc->line_count)
            row = st->view.doc->line_count - 1;
        snap.caret_row = row;
        snap.caret_col = (int32_t)brd_doc_line_len(st->view.doc, row);
    }

    if (p->flags & BRD_VIEW_HAS_SOURCE) {
        if (es_restore_source(st, vp, &snap, (size_t)p->src_off,
                              (size_t)p->src_line_off,
                              p->src_at_eol != 0, p->caret_affinity)) {
            /* The source anchor wins over the byte caret, but a matching
             * restored position still carries the virtual/intra cell. */
            BrdView *cur = &st->view;
            if ((p->flags & BRD_VIEW_HAS_CELL) && p->caret_cell >= 0
                && !es_wrap_on(st) && cur->vspace
                && cur->caret_row == p->caret_row
                && cur->caret_col == p->caret_col) {
                brd_edit_set_caret_cell(st, cur->caret_row, p->caret_cell,
                                        -1, true);
                es_clamp_scroll(st, vp);
                if (st->focused) es_ensure_caret_visible(st, vp);
            }
            return true;
        }
    }
    if ((p->flags & BRD_VIEW_HAS_CELL) && p->caret_cell >= 0) {
        es_restore_view_at_cell(st, vp, &snap, p->caret_cell);
    } else {
        es_restore_view(st, vp, &snap);
    }
    return true;
}

/* ── view entry (T5.2a, port of win_edit_ctl.c) ─────────────────────── */

void brd_edit_restore_view(BrdEditState *st, const BrdView *snapshot,
                           const BrdEditViewport *vp)
{
    if (!st || !snapshot || !vp || !st->view.doc) return;
    es_restore_view(st, vp, snapshot);
}

void brd_edit_restore_view_at_cell(BrdEditState *st,
                                   const BrdView *snapshot,
                                   int32_t caret_cell,
                                   const BrdEditViewport *vp)
{
    if (!st || !snapshot || !vp || !st->view.doc) return;
    es_restore_view_at_cell(st, vp, snapshot, caret_cell);
}

int brd_edit_snap_col(BrdEditState *st, const BrdEditViewport *vp,
                      int row, uint32_t col)
{
    if (!st || !vp || !st->view.doc) return 0;
    return es_snap_col(st, vp, row, col);
}

bool brd_edit_copy_view_from(BrdEditState *dst, const BrdEditState *src,
                             const BrdEditViewport *vp)
{
    if (!dst || !src || !vp) return false;
    BrdDoc *doc = dst->view.doc;
    if (!doc || doc != src->view.doc) return false;

    BrdView *v = &dst->view;
    brd_view_assign(v, &src->view, true);
    if (v->sel_mode == BRD_SEL_BLOCK) {
        v->caret_voff = 0;          /* block corners are plain cells */
    } else if (v->caret_cell >= 0) {
        if (!v->vspace || es_wrap_on(dst)) {
            brd_edit_set_caret(dst, v->caret_row, v->caret_col, true);
        } else {
            int32_t cells = (int32_t)brd_grid_line_cells(v->doc,
                                                         v->caret_row);
            v->caret_voff = v->caret_cell > cells
                ? v->caret_cell - cells : 0;
        }
    }
    dst->anchor_row  = src->anchor_row;
    dst->anchor_col  = src->anchor_col;
    dst->banchor_row = src->banchor_row;
    dst->banchor_cell = src->banchor_cell;
    /* the reload anchor is pane state, not view state: split-copy must
     * carry it or the copied pane loses the sticky source position */
    dst->reload_valid      = src->reload_valid;
    dst->reload_off        = src->reload_off;
    dst->reload_line_off   = src->reload_line_off;
    dst->reload_at_eol     = src->reload_at_eol;
    dst->reload_affinity   = src->reload_affinity;
    dst->reload_doc_id     = src->reload_doc_id;
    dst->reload_version    = src->reload_version;
    dst->reload_row        = src->reload_row;
    dst->reload_col        = src->reload_col;
    es_wrap_anchor_clear(dst);
    es_goal_of_caret(dst);
    /* the copied view carries the source pane's bracket fields; rebuild
     * them for this pane's own cache */
    dst->brk_doc_id = 0;
    dst->brk_version = 0;
    es_bracket_refresh(dst);
    es_clamp_scroll(dst, vp);
    if (es_wrap_on(dst)) es_ensure_caret_visible(dst, vp);
    return true;
}

void brd_edit_swap_doc(BrdEditState *st, BrdDoc *doc,
                       const BrdEditViewport *vp)
{
    if (!st) return;
    BrdView *v = &st->view;
    es_wrap_anchor_clear(st);
    v->doc = doc;
    v->caret_affinity = BRD_WRAP_AFFINITY_START;
    if (!doc) {
        /* keep the display flag; the layout re-attaches on the next doc */
        v->wrap_state = NULL;
    } else if (v->wrap && vp && !es_wrap_ensure_layout(st, vp)) {
        v->wrap       = false;
        v->wrap_state = NULL;
    }
    v->h_scroll   = 0;
    v->v_scroll   = 0;
    v->caret_row  = 0;
    v->caret_col  = 0;
    v->caret_cell = -1;
    v->caret_voff = 0;
    if (doc) es_goal_of_caret(st);
    st->brk_doc_id  = 0;
    st->brk_version = 0;
    es_bracket_refresh(st);
    v->overwrite = false;
    brd_view_clear_selection(v);
    st->anchor_row   = 0;
    st->anchor_col   = 0;
    st->banchor_row  = 0;
    st->banchor_cell = 0;
    st->find_hit_valid = false;
    st->find_total_valid = false;
    brd_find_count_cache_clear(&st->find_count_cache);
    st->reload_valid   = false;
    if (vp) es_clamp_scroll(st, vp);
}

/* ── reload anchors (T5.2a, port of win_edit_ctl.c) ─────────────────── */

bool brd_edit_capture_reload(BrdEditState *st, const BrdSaveOpts *disk_opts,
                             BrdViewPersist *out, bool *out_sticky)
{
    if (out_sticky) *out_sticky = false;
    if (!st || !out || !st->view.doc) return false;
    if (!brd_edit_capture_persist(st, disk_opts, out)) return false;

    BrdView *v = &st->view;
    if (disk_opts && v->doc->file && st->reload_valid
        && v->doc->doc_id == st->reload_doc_id
        && v->doc->content_version == st->reload_version
        && v->caret_row == st->reload_row
        && v->caret_col == st->reload_col) {
        out->flags |= BRD_VIEW_HAS_SOURCE;
        out->src_off = st->reload_off;
        out->src_line_off = st->reload_line_off;
        out->src_at_eol = st->reload_at_eol ? 1 : 0;
        out->caret_affinity = st->reload_affinity == BRD_WRAP_AFFINITY_END
            ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
        if (out_sticky) *out_sticky = true;
        return true;
    }
    st->reload_valid = false;
    return true;
}

void brd_edit_restore_reload(BrdEditState *st, const BrdViewPersist *p,
                             const BrdEditViewport *vp)
{
    if (!st || !p || !vp || !st->view.doc) return;
    BrdDoc *doc = st->view.doc;

    if (p->flags & BRD_VIEW_HAS_SOURCE) {
        BrdView snap;
        memset(&snap, 0, sizeof snap);
        snap.doc = doc;
        snap.caret_row = p->caret_row;
        snap.caret_col = p->caret_col;
        snap.caret_cell = -1;
        snap.caret_affinity = es_persist_affinity(p->caret_affinity);
        snap.h_scroll = p->h_scroll;
        snap.v_scroll = p->v_scroll;
        if (es_restore_source(st, vp, &snap, (size_t)p->src_off,
                              (size_t)p->src_line_off,
                              p->src_at_eol != 0, p->caret_affinity)) {
            st->reload_valid      = true;
            st->reload_off        = p->src_off;
            st->reload_line_off   = p->src_line_off;
            st->reload_at_eol     = p->src_at_eol != 0;
            st->reload_affinity   = es_persist_affinity(p->caret_affinity);
            st->reload_doc_id     = doc->doc_id;
            st->reload_version    = doc->content_version;
            st->reload_row        = st->view.caret_row;
            st->reload_col        = st->view.caret_col;
            return;
        }
    }

    st->reload_valid = false;
    BrdViewPersist fallback = *p;
    fallback.flags &= ~BRD_VIEW_HAS_SOURCE;
    brd_edit_restore_persist(st, &fallback, vp);
}

void brd_edit_reload_anchor_clear(BrdEditState *st)
{
    if (st) st->reload_valid = false;
}

