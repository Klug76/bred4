#include "brd_view_persist.h"
#include "brd_wrap.h"
#include <string.h>

void brd_view_persist_init(BrdViewPersist *v)
{
    if (!v) return;
    memset(v, 0, sizeof *v);
    v->caret_cell = -1;
    v->src_off = UINT64_MAX;
    v->caret_affinity = BRD_WRAP_AFFINITY_START;
}

bool brd_view_persist_equal(const BrdViewPersist *a, const BrdViewPersist *b)
{
    if (!a || !b) return a == b;
    return a->flags          == b->flags
        && a->caret_row      == b->caret_row
        && a->caret_col      == b->caret_col
        && a->caret_cell     == b->caret_cell
        && a->src_off        == b->src_off
        && a->src_line_off   == b->src_line_off
        && a->src_at_eol     == b->src_at_eol
        && a->caret_affinity == b->caret_affinity
        && a->h_scroll       == b->h_scroll
        && a->v_scroll       == b->v_scroll;
}

bool brd_view_persist_valid(const BrdViewPersist *v)
{
    if (!v) return false;
    if (v->flags & ~BRD_VIEW_KNOWN_FLAGS) return false;
    if (!(v->flags & BRD_VIEW_HAS_CARET)) return false;
    if (v->caret_row < 0 || v->caret_col < 0) return false;
    if ((v->flags & BRD_VIEW_HAS_CELL) && v->caret_cell < 0) return false;
    if ((v->flags & BRD_VIEW_HAS_SOURCE) && v->src_off == UINT64_MAX)
        return false;
    if (v->src_at_eol > 1) return false;
    if (v->caret_affinity > BRD_WRAP_AFFINITY_END) return false;
    return true;
}
