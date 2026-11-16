#include "utest.h"
#include "core/brd_view_persist.h"
#include "core/brd_wrap.h"
#include <string.h>

UTEST(BrdViewPersist, InitSentinels)
{
    BrdViewPersist v;
    memset(&v, 0xaa, sizeof v);
    brd_view_persist_init(&v);
    ASSERT_EQ(0u, v.flags);
    ASSERT_EQ(-1, (int)v.caret_cell);
    ASSERT_EQ(UINT64_MAX, v.src_off);
    ASSERT_EQ(BRD_WRAP_AFFINITY_START, (int)v.caret_affinity);
    ASSERT_FALSE(brd_view_persist_valid(&v));
}

UTEST(BrdViewPersist, CaretAndSourceRules)
{
    BrdViewPersist v;
    brd_view_persist_init(&v);
    v.flags = BRD_VIEW_HAS_CARET;
    v.caret_row = 3;
    v.caret_col = 7;
    ASSERT_TRUE(brd_view_persist_valid(&v));

    v.flags |= BRD_VIEW_HAS_SOURCE;
    ASSERT_FALSE(brd_view_persist_valid(&v));
    v.src_off = 42;
    v.src_line_off = 10;
    v.src_at_eol = 1;
    ASSERT_TRUE(brd_view_persist_valid(&v));

    v.src_at_eol = 2;
    ASSERT_FALSE(brd_view_persist_valid(&v));
    v.src_at_eol = 0;

    v.caret_affinity = BRD_WRAP_AFFINITY_END;
    ASSERT_TRUE(brd_view_persist_valid(&v));
    v.caret_affinity = 2;
    ASSERT_FALSE(brd_view_persist_valid(&v));
}

UTEST(BrdViewPersist, CellAndFlagRules)
{
    BrdViewPersist v;
    brd_view_persist_init(&v);
    v.flags = BRD_VIEW_HAS_CARET | BRD_VIEW_HAS_CELL;
    v.caret_row = 0;
    v.caret_col = 0;
    ASSERT_FALSE(brd_view_persist_valid(&v));
    v.caret_cell = 5;
    ASSERT_TRUE(brd_view_persist_valid(&v));

    v.flags |= 0x100u;
    ASSERT_FALSE(brd_view_persist_valid(&v));

    v.flags = BRD_VIEW_HAS_CARET;
    v.caret_row = -1;
    ASSERT_FALSE(brd_view_persist_valid(&v));
}

UTEST(BrdViewPersist, EqualComparesEveryField)
{
    BrdViewPersist a;
    BrdViewPersist b;
    brd_view_persist_init(&a);
    brd_view_persist_init(&b);
    ASSERT_TRUE(brd_view_persist_equal(&a, &b));
    ASSERT_TRUE(brd_view_persist_equal(NULL, NULL));
    ASSERT_FALSE(brd_view_persist_equal(&a, NULL));

    a.flags = BRD_VIEW_HAS_CARET;
    a.caret_row = 1;
    a.caret_col = 2;
    b = a;
    ASSERT_TRUE(brd_view_persist_equal(&a, &b));
    b.h_scroll = 1;
    ASSERT_FALSE(brd_view_persist_equal(&a, &b));
}

UTEST(BrdViewPersist, VirtualCellBeyondLineSurvivesRoundTrip)
{
    BrdViewPersist a;
    BrdViewPersist b;
    brd_view_persist_init(&a);
    a.flags = BRD_VIEW_HAS_CARET | BRD_VIEW_HAS_CELL;
    a.caret_row = 4;
    a.caret_col = 2;
    a.caret_cell = 40;      /* 38 cells past EOL of a two-byte line */

    ASSERT_TRUE(brd_view_persist_valid(&a));
    b = a;
    ASSERT_TRUE(brd_view_persist_equal(&a, &b));
    ASSERT_EQ(40, (int)b.caret_cell);
}

UTEST_MAIN()
