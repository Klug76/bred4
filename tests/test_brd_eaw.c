/*
 * tests/test_brd_eaw.c — East Asian Width cell classification.
 * Control codepoints from the Unicode 18.0 tables plus a full-plane sweep.
 */

#include "utest.h"
#include "core/brd_eaw.h"

UTEST(eaw, control_points)
{
    /* narrow / neutral */
    EXPECT_EQ(1u, brd_eaw_cells('A'));
    EXPECT_EQ(1u, brd_eaw_cells(' '));
    EXPECT_EQ(1u, brd_eaw_cells(0x0431));      /* Cyrillic BE    */
    EXPECT_EQ(1u, brd_eaw_cells(0x00A0));      /* NBSP          */
    /* ambiguous -> 1 (single-width policy, like vim's default) */
    EXPECT_EQ(1u, brd_eaw_cells(0x00B0));      /* degree sign   */
    EXPECT_EQ(1u, brd_eaw_cells(0x00B7));      /* middle dot    */
    EXPECT_EQ(1u, brd_eaw_cells(0x03B1));      /* Greek alpha   */
    EXPECT_EQ(1u, brd_eaw_cells(0x2192));      /* rightwards arrow */
    EXPECT_EQ(1u, brd_eaw_cells(0x2600));      /* BLACK SUN WITH RAYS */
    /* wide / fullwidth */
    EXPECT_EQ(2u, brd_eaw_cells(0x1100));      /* Hangul Jamo   */
    EXPECT_EQ(2u, brd_eaw_cells(0x4F60));      /* CJK '你'      */
    EXPECT_EQ(2u, brd_eaw_cells(0x3001));      /* CJK comma     */
    EXPECT_EQ(2u, brd_eaw_cells(0x3002));      /* CJK full stop */
    EXPECT_EQ(2u, brd_eaw_cells(0xFF21));      /* fullwidth 'Ａ' */
    EXPECT_EQ(2u, brd_eaw_cells(0xAC00));      /* Hangul '가'   */
    EXPECT_EQ(2u, brd_eaw_cells(0x20000));     /* CJK Ext B     */
    EXPECT_EQ(2u, brd_eaw_cells(0x20BB7));     /* rare kanji 𠮷 */
    EXPECT_EQ(2u, brd_eaw_cells(0x1F680));     /* rocket emoji  */
    EXPECT_EQ(2u, brd_eaw_cells(0x231A));      /* watch (W)     */
    EXPECT_EQ(2u, brd_eaw_cells(0x30AB));      /* katakana 'カ' */
    EXPECT_EQ(2u, brd_eaw_cells(0x3072));      /* hiragana 'ひ' */
    EXPECT_EQ(2u, brd_eaw_cells(0x618B));      /* kanji 憂     */
    EXPECT_EQ(2u, brd_eaw_cells(0x9B31));      /* kanji 鬱     */
    /* halfwidth kana stays 1 */
    EXPECT_EQ(1u, brd_eaw_cells(0xFF71));      /* halfwidth 'ｱ' */
    /* boundaries */
    EXPECT_EQ(1u, brd_eaw_cells(0x10FFFF));
    EXPECT_EQ(1u, brd_eaw_cells(0));
}

UTEST(eaw, sweep_plane_bounds)
{
    for (uint32_t cp = 0; cp <= 0x10FFFF; cp++) {
        uint32_t c = brd_eaw_cells(cp);
        ASSERT_TRUE(c == 1u || c == 2u);
    }
}

UTEST_MAIN();