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

UTEST_MAIN()