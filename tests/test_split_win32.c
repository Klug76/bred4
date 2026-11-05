#include "utest.h"
#include "platform/win32/win_split.h"

UTEST(Split, PermilleNormalization)
{
    ASSERT_EQ(WIN_SPLIT_PERMILLE_DEFAULT, win_split_permille_or_default(0));
    ASSERT_EQ(WIN_SPLIT_PERMILLE_DEFAULT, win_split_permille_or_default(49));
    ASSERT_EQ(WIN_SPLIT_PERMILLE_MIN, win_split_permille_or_default(50));
    ASSERT_EQ(500, win_split_permille_or_default(500));
    ASSERT_EQ(WIN_SPLIT_PERMILLE_MAX, win_split_permille_or_default(950));
    ASSERT_EQ(WIN_SPLIT_PERMILLE_DEFAULT, win_split_permille_or_default(951));

    ASSERT_EQ(WIN_SPLIT_PERMILLE_MIN, win_split_permille_clamp(-10));
    ASSERT_EQ(WIN_SPLIT_PERMILLE_MIN, win_split_permille_clamp(0));
    ASSERT_EQ(500, win_split_permille_clamp(500));
    ASSERT_EQ(WIN_SPLIT_PERMILLE_MAX, win_split_permille_clamp(951));
    ASSERT_EQ(WIN_SPLIT_PERMILLE_MAX, win_split_permille_clamp(5000));
}

UTEST(Split, HalfRespectsLimits)
{
    ASSERT_EQ(0, win_split_half(0, 500, 40));
    ASSERT_EQ(0, win_split_half(-10, 500, 40));
    ASSERT_EQ(500, win_split_half(1000, 500, 40));
    ASSERT_EQ(333, win_split_half(1000, 333, 40));
    ASSERT_EQ(500, win_split_half(1000, 0, 40));

    ASSERT_EQ(40, win_split_half(500, 50, 40));
    ASSERT_EQ(460, win_split_half(500, 950, 40));

    ASSERT_EQ(39, win_split_half(79, 500, 40));
    ASSERT_EQ(40, win_split_half(80, 500, 40));
}

UTEST(Split, PermilleAtHalf)
{
    ASSERT_EQ(WIN_SPLIT_PERMILLE_DEFAULT, win_split_permille_at_half(0, 0));
    ASSERT_EQ(500, win_split_permille_at_half(1000, 500));
    ASSERT_EQ(WIN_SPLIT_PERMILLE_MIN,
              win_split_permille_at_half(1000, 0));
    ASSERT_EQ(WIN_SPLIT_PERMILLE_MAX,
              win_split_permille_at_half(1000, 2000));
    ASSERT_EQ(333, win_split_permille_at_half(3, 1));
    ASSERT_EQ(667, win_split_permille_at_half(3, 2));
    ASSERT_EQ(375, win_split_permille_at_half(1000, 375));
}

UTEST_MAIN()
