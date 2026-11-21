/*
 * tests/test_brd_width.c — conservative core width policy.
 * One cell only for codepoints the primary font covers at one-cell
 * advance (plus the narrow exceptions); everything else is two.
 */

#include "utest.h"
#include "core/brd_width.h"
#include "core/brd_eaw.h"
#include <stdint.h>

UTEST(width, ambiwidth_narrow_override)
{
    EXPECT_EQ(2u, brd_width_cells(0x26A0));
    brd_width_set_ambiwidth(1);
    EXPECT_EQ(1u, brd_width_cells(0x00A9));
    EXPECT_EQ(1u, brd_width_cells(0x26A0));
    EXPECT_EQ(1u, brd_width_cells(0x2764));
    EXPECT_EQ(2u, brd_width_cells(0x3042));   /* real wide stays wide */
    brd_width_set_ambiwidth(0);
    EXPECT_EQ(2u, brd_width_cells(0x26A0));   /* back to conservative */
}

UTEST(width, narrow_samples)
{
    static const uint32_t cps[] = {
        'a', 0x00E9, 0x0100, 0x0180, 0x0250, 0x0301, 0x0370, 0x03B1,
        0x0401, 0x0410, 0x0500, 0x0531, 0x1E00, 0x1F00, 0x2014, 0x20AC,
        0x20BD, 0x2116, 0x2122, 0x2153, 0x2192, 0x2264, 0x2460, 0x2473,
        0x2500, 0x25A0, 0xFF73,
    };
    for (size_t i = 0; i < sizeof(cps) / sizeof(cps[0]); i++)
        EXPECT_EQ(1u, brd_width_cells(cps[i]));
}

UTEST(width, wide_samples)
{
    static const uint32_t cps[] = {
        0x05D0, 0x0627, 0x0905, 0x0D0A, 0x0D66, 0x0E01, 0x10A0,
        0x200C, 0x200D, 0x2100, 0x2160, 0x2200, 0x2300, 0x2474,
        0x24E9, 0x25B6, 0x2605, 0x2764, 0x2800, 0x2B50, 0x3042,
        0x4E00, 0xAC00, 0xFEFF, 0xFE0F, 0xFFFD, 0x1F680, 0x10FFFF,
    };
    for (size_t i = 0; i < sizeof(cps) / sizeof(cps[0]); i++)
        EXPECT_EQ(2u, brd_width_cells(cps[i]));
}

UTEST(width, sweep_bounds_and_eaw)
{
    for (uint32_t cp = 0; cp <= 0x10FFFF; cp++) {
        uint16_t w = brd_width_cells(cp);
        ASSERT_TRUE(w == 1u || w == 2u);
        if (brd_eaw_cells(cp) == 2u)
            ASSERT_EQ(2u, w);
    }
}

UTEST_MAIN();
