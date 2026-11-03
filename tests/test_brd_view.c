/*
 * tests/test_brd_view.c — selection snapshot state (M3).
 */

#include "utest.h"
#include "core/brd_view.h"
#include <string.h>

UTEST(BrdView, StreamNormalizesBothDirections)
{
    BrdView v;
    memset(&v, 0, sizeof(v));

    brd_view_set_stream(&v, 2, 10, 0, 5);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(BRD_SEL_STREAM, (int)v.sel_mode);
    ASSERT_EQ(0, v.sel_row0);  ASSERT_EQ(5, v.sel_col0);
    ASSERT_EQ(2, v.sel_row1);  ASSERT_EQ(10, v.sel_col1);

    brd_view_set_stream(&v, 0, 5, 2, 10);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0);  ASSERT_EQ(5, v.sel_col0);
    ASSERT_EQ(2, v.sel_row1);  ASSERT_EQ(10, v.sel_col1);
}

UTEST(BrdView, EmptySpanClears)
{
    BrdView v;
    memset(&v, 0, sizeof(v));

    brd_view_set_stream(&v, 3, 4, 3, 4);
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(BRD_SEL_NONE, (int)v.sel_mode);

    v.sel_mode = BRD_SEL_STREAM;
    brd_view_clear_selection(&v);
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(BRD_SEL_NONE, (int)v.sel_mode);
}

UTEST(BrdView, BlockNormalizesCorners)
{
    BrdView v;
    memset(&v, 0, sizeof(v));

    brd_view_set_block(&v, 4, 9, 1, 2);
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(1, v.blk_r0);  ASSERT_EQ(2, v.blk_c0);
    ASSERT_EQ(4, v.blk_r1);  ASSERT_EQ(9, v.blk_c1);
}

UTEST(BrdView, BlockDegeneratePointClearsRowSpanStays)
{
    BrdView v;
    memset(&v, 0, sizeof(v));

    /* zero-width column: still a selection */
    brd_view_set_block(&v, 5, 3, 1, 3);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(1, v.blk_r0);  ASSERT_EQ(5, v.blk_r1);
    ASSERT_EQ(3, v.blk_c0);  ASSERT_EQ(3, v.blk_c1);

    /* degenerate point */
    brd_view_set_block(&v, 5, 3, 5, 3);
    ASSERT_FALSE(v.has_selection);
}

/* ── brd_view_apply_edit: sibling-pane caret/selection correction ──── */

UTEST(BrdView, ApplyEditSingleLineShifts)
{
    static const BrdEditInfo ei = { .row = 3, .col = 10, .delta_rows = 0,
                                    .delta_cols = 5 };

    BrdView v;
    memset(&v, 0, sizeof v);
    v.caret_row = 2; v.caret_col = 0;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)0, v.caret_col);

    v.caret_row = 3; v.caret_col = 20;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)3, v.caret_row); ASSERT_EQ((int64_t)25, v.caret_col);

    v.caret_row = 3; v.caret_col = 4;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)4, v.caret_col);

    v.caret_row = 3; v.caret_col = 10;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)10, v.caret_col);
}

UTEST(BrdView, ApplyEditBackspaceClampsIntoEditPoint)
{
    static const BrdEditInfo ei = { .row = 3, .col = 5, .delta_rows = 0,
                                    .delta_cols = -4 };

    BrdView v;
    memset(&v, 0, sizeof v);
    v.caret_row = 3;
    v.caret_col = 9;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)5, v.caret_col);

    v.caret_col = 7;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)5, v.caret_col);

    v.caret_col = 4;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)4, v.caret_col);
}

UTEST(BrdView, ApplyEditSplitAndMerge)
{
    BrdView v;
    memset(&v, 0, sizeof v);

    static const BrdEditInfo split = { .row = 1, .col = 8, .delta_rows = 1,
                                       .split_col = 8 };
    v.caret_row = 1; v.caret_col = 5;
    brd_view_apply_edit(&v, &split);
    ASSERT_EQ((int64_t)1, v.caret_row); ASSERT_EQ((int64_t)5, v.caret_col);

    v.caret_row = 1; v.caret_col = 8;
    brd_view_apply_edit(&v, &split);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)0, v.caret_col);

    v.caret_row = 1; v.caret_col = 20;
    brd_view_apply_edit(&v, &split);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)12, v.caret_col);

    v.caret_row = 4; v.caret_col = 2;
    brd_view_apply_edit(&v, &split);
    ASSERT_EQ((int64_t)5, v.caret_row); ASSERT_EQ((int64_t)2, v.caret_col);

    static const BrdEditInfo merge = { .row = 4, .col = 12, .delta_rows = -1,
                                       .split_col = 12 };
    v.caret_row = 5; v.caret_col = 0;
    brd_view_apply_edit(&v, &merge);
    ASSERT_EQ((int64_t)4, v.caret_row); ASSERT_EQ((int64_t)12, v.caret_col);

    v.caret_row = 5; v.caret_col = 3;
    brd_view_apply_edit(&v, &merge);
    ASSERT_EQ((int64_t)4, v.caret_row); ASSERT_EQ((int64_t)15, v.caret_col);

    v.caret_row = 9; v.caret_col = 1;
    brd_view_apply_edit(&v, &merge);
    ASSERT_EQ((int64_t)8, v.caret_row); ASSERT_EQ((int64_t)1, v.caret_col);
}

UTEST(BrdView, ApplyEditRangeDelete)
{
    static const BrdEditInfo ei = { .row = 2, .col = 10, .delta_rows = -3,
                                    .split_col = 4, .is_range = true };

    BrdView v;
    memset(&v, 0, sizeof v);

    v.caret_row = 0; v.caret_col = 0;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)0, v.caret_row); ASSERT_EQ((int64_t)0, v.caret_col);

    v.caret_row = 2; v.caret_col = 10;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    v.caret_row = 2; v.caret_col = 12;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    v.caret_row = 3; v.caret_col = 0;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    v.caret_row = 5; v.caret_col = 3;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    v.caret_row = 5; v.caret_col = 4;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    v.caret_row = 5; v.caret_col = 9;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)15, v.caret_col);

    v.caret_row = 7; v.caret_col = 0;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)4, v.caret_row); ASSERT_EQ((int64_t)0, v.caret_col);
}

UTEST(BrdView, ApplyEditRangeDeleteSingleLine)
{
    static const BrdEditInfo ei = { .row = 3, .col = 10, .delta_rows = 0,
                                    .delta_cols = -5, .split_col = 15,
                                    .is_range = true };

    BrdView v;
    memset(&v, 0, sizeof v);
    v.caret_row = 3; v.caret_col = 20;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)3, v.caret_row); ASSERT_EQ((int64_t)15, v.caret_col);

    v.caret_row = 3; v.caret_col = 12;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)3, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    v.caret_row = 4; v.caret_col = 0;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)4, v.caret_row);
}

/* Real byte lengths in range_* must never leak into the caret
 * arithmetic: brd_view reads only the delta_cols sign, so a zero-row
 * range with known lengths applies exactly like the sign-only record. */
UTEST(BrdView, ApplyEditRangeWithKnownLengths)
{
    static const BrdEditInfo del = { .row = 3, .col = 10, .delta_rows = 0,
                                     .delta_cols = -1, .split_col = 15,
                                     .is_range = true,
                                     .range_len_known = true,
                                     .range_old_len = 5,
                                     .range_new_len = 0 };
    static const BrdEditInfo ins = { .row = 3, .col = 10, .delta_rows = 0,
                                     .delta_cols = 1, .split_col = 15,
                                     .is_range = true,
                                     .range_len_known = true,
                                     .range_old_len = 0,
                                     .range_new_len = 5 };

    BrdView v;
    memset(&v, 0, sizeof v);
    v.caret_row = 3; v.caret_col = 20;
    brd_view_apply_edit(&v, &del);
    ASSERT_EQ((int64_t)3, v.caret_row); ASSERT_EQ((int64_t)15, v.caret_col);

    v.caret_row = 3; v.caret_col = 12;
    brd_view_apply_edit(&v, &del);
    ASSERT_EQ((int64_t)3, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    v.caret_row = 3; v.caret_col = 20;
    brd_view_apply_edit(&v, &ins);
    ASSERT_EQ((int64_t)3, v.caret_row); ASSERT_EQ((int64_t)25, v.caret_col);
}

UTEST(BrdView, ApplyEditRangeInsert)
{
    static const BrdEditInfo ei = { .row = 2, .col = 10, .delta_rows = 3,
                                    .split_col = 7, .is_range = true };
    BrdView v;
    memset(&v, 0, sizeof v);

    v.caret_row = 1; v.caret_col = 0;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)1, v.caret_row); ASSERT_EQ((int64_t)0, v.caret_col);

    v.caret_row = 2; v.caret_col = 5;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)5, v.caret_col);

    v.caret_row = 2; v.caret_col = 10;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)5, v.caret_row); ASSERT_EQ((int64_t)7, v.caret_col);

    v.caret_row = 2; v.caret_col = 20;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)5, v.caret_row); ASSERT_EQ((int64_t)17, v.caret_col);

    v.caret_row = 3; v.caret_col = 0;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)6, v.caret_row); ASSERT_EQ((int64_t)0, v.caret_col);

    v.caret_row = 9; v.caret_col = 4;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)12, v.caret_row); ASSERT_EQ((int64_t)4, v.caret_col);
}

UTEST(BrdView, ApplyEditAteCaretSurvivesUndoOnRangeEdge)
{
    BrdView v;
    memset(&v, 0, sizeof v);
    v.caret_row = 3; v.caret_col = 0;

    static const BrdEditInfo del = { .row = 2, .col = 10, .delta_rows = -3,
                                     .split_col = 4, .is_range = true };
    brd_view_apply_edit(&v, &del);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    /* undo re-inserts the range; the collapsed caret rides to the far
     * edge — known v1 limitation, the position stays consistent anyway */
    static const BrdEditInfo ins = { .row = 2, .col = 10, .delta_rows = 3,
                                     .split_col = 4, .is_range = true };
    brd_view_apply_edit(&v, &ins);
    ASSERT_EQ((int64_t)5, v.caret_row); ASSERT_EQ((int64_t)4, v.caret_col);
}

UTEST(BrdView, ApplyEditStreamSelection)
{
    static const BrdEditInfo del = { .row = 2, .col = 10, .delta_rows = -3,
                                     .split_col = 4, .is_range = true };
    static const BrdEditInfo ins = { .row = 3, .col = 5, .delta_rows = 0,
                                     .delta_cols = 4 };

    BrdView v;

    memset(&v, 0, sizeof v);
    brd_view_set_stream(&v, 3, 0, 4, 7);
    brd_view_apply_edit(&v, &del);
    ASSERT_FALSE(v.has_selection);

    memset(&v, 0, sizeof v);
    brd_view_set_stream(&v, 1, 2, 3, 5);
    brd_view_apply_edit(&v, &del);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ((int64_t)1, v.sel_row0); ASSERT_EQ((int64_t)2, v.sel_col0);
    ASSERT_EQ((int64_t)2, v.sel_row1); ASSERT_EQ((int64_t)10, v.sel_col1);

    memset(&v, 0, sizeof v);
    brd_view_set_stream(&v, 6, 0, 7, 9);
    brd_view_apply_edit(&v, &del);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ((int64_t)3, v.sel_row0); ASSERT_EQ((int64_t)0, v.sel_col0);
    ASSERT_EQ((int64_t)4, v.sel_row1); ASSERT_EQ((int64_t)9, v.sel_col1);

    memset(&v, 0, sizeof v);
    brd_view_set_stream(&v, 3, 0, 3, 10);
    brd_view_apply_edit(&v, &ins);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ((int64_t)0, v.sel_col0); ASSERT_EQ((int64_t)14, v.sel_col1);

    static const BrdEditInfo bs = { .row = 3, .col = 5, .delta_rows = 0,
                                    .delta_cols = -4 };
    memset(&v, 0, sizeof v);
    brd_view_set_stream(&v, 3, 5, 3, 6);
    brd_view_apply_edit(&v, &bs);
    ASSERT_FALSE(v.has_selection);
}

UTEST(BrdView, ApplyEditDropsBlockSelection)
{
    static const BrdEditInfo ins = { .row = 1, .col = 0, .delta_rows = 1,
                                     .split_col = 0 };

    BrdView v;
    memset(&v, 0, sizeof v);
    brd_view_set_block(&v, 1, 2, 4, 9);
    v.caret_row = 2; v.caret_col = 6; v.caret_cell = 6;

    brd_view_apply_edit(&v, &ins);
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(BRD_SEL_NONE, (int)v.sel_mode);
    ASSERT_EQ((int64_t)-1, v.caret_cell);
}

UTEST(BrdView, ShiftRowsMovesCaretAndSelection)
{
    BrdView v;
    memset(&v, 0, sizeof v);
    brd_view_set_stream(&v, 0, 1, 2, 4);
    v.caret_row = 2; v.caret_col = 4; v.caret_cell = 9;

    int8_t d[3] = { +1, 0, -2 };
    brd_view_shift_rows(&v, 0, 2, d);
    ASSERT_EQ((int64_t)2, v.sel_col0);
    ASSERT_EQ((int64_t)2, v.sel_col1);
    ASSERT_EQ((int64_t)2, v.caret_col);
    ASSERT_EQ((int64_t)-1, v.caret_cell);

    int8_t neg[1] = { -5 };
    v.caret_row = 0; v.caret_col = 3;
    brd_view_shift_rows(&v, 0, 0, neg);
    ASSERT_EQ((int64_t)0, v.caret_col);
}

UTEST(BrdView, ApplyEditLinePrefixShiftsPerRow)
{
    BrdView v;
    memset(&v, 0, sizeof v);
    brd_view_set_stream(&v, 0, 2, 2, 5);
    v.caret_row = 2; v.caret_col = 5;

    int8_t d[3] = { +1, 0, -2 };
    BrdEditInfo ei = { .row = 0, .delta_rows = 2,
                       .is_line_prefix = true, .line_deltas = d };
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)3, v.sel_col0);
    ASSERT_EQ((int64_t)3, v.sel_col1);
    ASSERT_EQ((int64_t)3, v.caret_col);

    memset(&v, 0, sizeof v);
    v.caret_row = 1; v.caret_col = 0;
    BrdEditInfo uniform = { .row = 0, .delta_rows = 1,
                            .delta_cols = 1, .is_line_prefix = true };
    brd_view_apply_edit(&v, &uniform);
    ASSERT_EQ((int64_t)1, v.caret_col);
}

UTEST(BrdView, ApplyEditPointMatchesView)
{
    BrdView v;
    memset(&v, 0, sizeof v);
    int32_t r, c;

    static const BrdEditInfo ins = { .row = 1, .col = 2, .delta_rows = 0,
                                     .delta_cols = 2 };
    r = 1; c = 3;
    brd_view_apply_edit_point(&v, &ins, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(5, c);
    r = 1; c = 2;
    brd_view_apply_edit_point(&v, &ins, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(2, c);
    r = 1; c = 1;
    brd_view_apply_edit_point(&v, &ins, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(1, c);

    static const BrdEditInfo merge = { .row = 1, .col = 0, .delta_rows = -1,
                                       .split_col = 2 };
    r = 2; c = 3;
    brd_view_apply_edit_point(&v, &merge, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(5, c);
    r = 3; c = 0;
    brd_view_apply_edit_point(&v, &merge, &r, &c);
    ASSERT_EQ(2, r); ASSERT_EQ(0, c);
    r = 1; c = 4;
    brd_view_apply_edit_point(&v, &merge, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(4, c);

    static const BrdEditInfo rng = { .row = 1, .col = 2, .delta_rows = -1,
                                     .split_col = 4, .is_range = true };
    r = 2; c = 3;
    brd_view_apply_edit_point(&v, &rng, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(2, c);
    r = 2; c = 5;
    brd_view_apply_edit_point(&v, &rng, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(3, c);
    r = 1; c = 1;
    brd_view_apply_edit_point(&v, &rng, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(1, c);
    r = 3; c = 0;
    brd_view_apply_edit_point(&v, &rng, &r, &c);
    ASSERT_EQ(2, r); ASSERT_EQ(0, c);

    int8_t d[3] = { +1, 0, -2 };
    BrdEditInfo pre = { .row = 0, .delta_rows = 2,
                        .is_line_prefix = true, .line_deltas = d };
    r = 0; c = 2;
    brd_view_apply_edit_point(&v, &pre, &r, &c);
    ASSERT_EQ(0, r); ASSERT_EQ(3, c);
    r = 1; c = 2;
    brd_view_apply_edit_point(&v, &pre, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(2, c);
    r = 2; c = 2;
    brd_view_apply_edit_point(&v, &pre, &r, &c);
    ASSERT_EQ(2, r); ASSERT_EQ(0, c);
}

UTEST_MAIN()