/*
 * tests/test_brd_word.c — three class runs: WORD (Alphabetic|Nd|'_' with
 * attached extends), WS (ASCII space and TAB), OTHER (punctuation, byte
 * escapes, emoji, Unicode spaces). One run per move/press.
 */

#include "utest.h"
#include "core/brd_word.h"
#include <stdbool.h>

static bool check_expand(const uint8_t *t, uint32_t len,
                         uint32_t off, uint32_t start, uint32_t end)
{
    uint32_t s = 0, e = 0;
    brd_word_expand(t, len, off, &s, &e);
    return s == start && e == end;
}

UTEST(BrdWord, AsciiRuns)
{
    static const uint8_t t[] = "foo_bar baz";
    const uint32_t len = 11;   /* f o o _ b a r SP b a z */

    ASSERT_TRUE(check_expand(t, len, 0, 0, 7));
    ASSERT_TRUE(check_expand(t, len, 3, 0, 7));
    ASSERT_TRUE(check_expand(t, len, 8, 8, 11));

    ASSERT_EQ(7u, brd_word_next(t, len, 0));
    ASSERT_EQ(8u, brd_word_next(t, len, 7));
    ASSERT_EQ(11u, brd_word_next(t, len, 8));
    ASSERT_EQ(11u, brd_word_next(t, len, 11));

    ASSERT_EQ(0u, brd_word_prev(t, len, 7));
    ASSERT_EQ(7u, brd_word_prev(t, len, 8));
    ASSERT_EQ(8u, brd_word_prev(t, len, 11));
    ASSERT_EQ(0u, brd_word_prev(t, len, 0));
}

UTEST(BrdWord, CjkRunsSplitAtSeparators)
{
    /* 你 SP 好 SP x */
    static const uint8_t t[] = { 0xE4,0xBD,0xA0, ' ', 0xE5,0xA5,0xBD, ' ', 'x' };
    const uint32_t len = 9;

    ASSERT_TRUE(check_expand(t, len, 0, 0, 3));
    ASSERT_TRUE(check_expand(t, len, 4, 4, 7));
    ASSERT_TRUE(check_expand(t, len, 8, 8, 9));

    ASSERT_EQ(3u, brd_word_next(t, len, 0));
    ASSERT_EQ(4u, brd_word_next(t, len, 3));
    ASSERT_EQ(7u, brd_word_next(t, len, 4));
    ASSERT_EQ(8u, brd_word_next(t, len, 7));
    ASSERT_EQ(9u, brd_word_next(t, len, 8));

    ASSERT_EQ(0u, brd_word_prev(t, len, 3));
    ASSERT_EQ(3u, brd_word_prev(t, len, 4));
    ASSERT_EQ(4u, brd_word_prev(t, len, 7));
    ASSERT_EQ(7u, brd_word_prev(t, len, 8));
    ASSERT_EQ(8u, brd_word_prev(t, len, 9));
}

UTEST(BrdWord, HanAndLatinWithoutSeparatorIsOneRun)
{
    static const uint8_t t[] = { 0xE4,0xBD,0xA0, 'w','o','r' };   /* 你wor */
    const uint32_t len = 6;

    ASSERT_TRUE(check_expand(t, len, 3, 0, 6));
    ASSERT_EQ(6u, brd_word_next(t, len, 0));
    ASSERT_EQ(6u, brd_word_next(t, len, 3));
    ASSERT_EQ(0u, brd_word_prev(t, len, 6));
}

UTEST(BrdWord, DigitsAndUnderscoreJoinWords)
{
    static const uint8_t t[] = "a_1 x";
    const uint32_t len = 5;

    ASSERT_TRUE(check_expand(t, len, 1, 0, 3));
    ASSERT_EQ(3u, brd_word_next(t, len, 0));
    ASSERT_EQ(0u, brd_word_prev(t, len, 3));
}

UTEST(BrdWord, CombiningMarkStaysWithBase)
{
    static const uint8_t t[] = { 'e', 0xCC, 0x81, ' ', 'x' };   /* e◌́ x */
    const uint32_t len = 5;

    ASSERT_TRUE(check_expand(t, len, 1, 0, 3));
    ASSERT_TRUE(check_expand(t, len, 0, 0, 3));
    ASSERT_EQ(3u, brd_word_next(t, len, 0));
    ASSERT_EQ(0u, brd_word_prev(t, len, 3));
}

UTEST(BrdWord, ByteEscapeIsNeverAWord)
{
    /* "a" + U+DC80 escape (ED B2 80) + "b" */
    static const uint8_t t[] = { 'a', 0xED, 0xB2, 0x80, 'b' };
    const uint32_t len = 5;

    ASSERT_TRUE(check_expand(t, len, 1, 1, 4));

    ASSERT_EQ(1u, brd_word_next(t, len, 0));
    ASSERT_EQ(4u, brd_word_next(t, len, 1));
    ASSERT_EQ(1u, brd_word_prev(t, len, 4));
    ASSERT_EQ(0u, brd_word_prev(t, len, 1));
}

UTEST(BrdWord, TabIsNonWord)
{
    static const uint8_t t[] = { 0x09, 'a' };
    const uint32_t len = 2;

    ASSERT_TRUE(check_expand(t, len, 0, 0, 1));
    ASSERT_EQ(1u, brd_word_next(t, len, 0));
}

UTEST(BrdWord, EmojiRunsAsNonWord)
{
    /* "ok " + U+1F600 (F0 9F 98 80) + "!" */
    static const uint8_t t[] = { 'o','k',' ', 0xF0,0x9F,0x98,0x80, '!' };
    const uint32_t len = 8;

    ASSERT_TRUE(check_expand(t, len, 3, 3, 8));   /* emoji + "!" */
    ASSERT_TRUE(check_expand(t, len, 2, 2, 3));   /* the space alone */
    ASSERT_EQ(3u, brd_word_next(t, len, 2));
    ASSERT_EQ(3u, brd_word_prev(t, len, 8));
    ASSERT_EQ(2u, brd_word_next(t, len, 0));   /* cross "ok", land on SP run */
}

UTEST(BrdWord, WhitespaceRunsSplit)
{
    static const uint8_t t[] = { 'a', ' ', 0x09, '$', 'b' };
    const uint32_t len = 5;

    ASSERT_TRUE(check_expand(t, len, 1, 1, 3));
    ASSERT_TRUE(check_expand(t, len, 2, 1, 3));
    ASSERT_TRUE(check_expand(t, len, 3, 3, 4));

    ASSERT_EQ(1u, brd_word_next(t, len, 0));
    ASSERT_EQ(3u, brd_word_next(t, len, 1));
    ASSERT_EQ(4u, brd_word_next(t, len, 3));
    ASSERT_EQ(3u, brd_word_prev(t, len, 4));
    ASSERT_EQ(1u, brd_word_prev(t, len, 3));
    ASSERT_EQ(0u, brd_word_prev(t, len, 1));
}

UTEST(BrdWord, SpaceWithCombiningMarkIsWhitespace)
{
    /* SP + U+0301 (CC 81) + "$" */
    static const uint8_t t[] = { ' ', 0xCC, 0x81, '$' };
    const uint32_t len = 4;

    ASSERT_TRUE(check_expand(t, len, 0, 0, 3));
    ASSERT_TRUE(check_expand(t, len, 1, 0, 3));
    ASSERT_EQ(3u, brd_word_next(t, len, 0));
    ASSERT_EQ(0u, brd_word_prev(t, len, 3));
}

UTEST(BrdWord, EmptyTextEdges)
{
    uint32_t s = 0, e = 0;
    brd_word_expand((const uint8_t *)"", 0, 0, &s, &e);
    ASSERT_EQ(0u, s);
    ASSERT_EQ(0u, e);
    ASSERT_EQ(0u, brd_word_next((const uint8_t *)"", 0, 0));
    ASSERT_EQ(0u, brd_word_prev((const uint8_t *)"", 0, 0));
}

UTEST_MAIN()