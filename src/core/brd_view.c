#include "brd_view.h"

bool brd_view_point_le(int r0, int c0, int r1, int c1)
{
    return r0 < r1 || (r0 == r1 && c0 <= c1);
}

void brd_view_clear_selection(BrdView *v)
{
    v->sel_mode      = BRD_SEL_NONE;
    v->has_selection = false;
}

void brd_view_set_stream(BrdView *v, int arow, int acol, int brow, int bcol)
{
    if (arow == brow && acol == bcol) {
        brd_view_clear_selection(v);
        return;
    }
    if (brd_view_point_le(arow, acol, brow, bcol)) {
        v->sel_row0 = arow; v->sel_col0 = acol;
        v->sel_row1 = brow; v->sel_col1 = bcol;
    } else {
        v->sel_row0 = brow; v->sel_col0 = bcol;
        v->sel_row1 = arow; v->sel_col1 = acol;
    }
    v->sel_mode      = BRD_SEL_STREAM;
    v->has_selection = true;
}

void brd_view_set_block(BrdView *v, int r0, int c0, int r1, int c1)
{
    if (r0 == r1 && c0 == c1) {
        brd_view_clear_selection(v);
        return;
    }
    if (r0 > r1) { int t = r0; r0 = r1; r1 = t; }
    if (c0 > c1) { int t = c0; c0 = c1; c1 = t; }
    v->blk_r0 = r0; v->blk_c0 = c0;
    v->blk_r1 = r1; v->blk_c1 = c1;
    v->sel_mode      = BRD_SEL_BLOCK;
    v->has_selection = true;
}