/*
 * tests/test_brd_cluster.c — grapheme cluster walk over internal bytes.
 * Escapes are written by hand: brd_wtf8_put_cp refuses surrogate
 * codepoints, escapes only ever come out of the decoder.
 */

#include "utest.h"
#include "core/brd_cluster.h"
#include "core/brd_wtf8.h"
#include <stdlib.h>
#include <string.h>

static uint32_t put_cp(uint8_t *buf, uint32_t cp)
{
    return (uint32_t)brd_wtf8_put_cp(buf, cp);
}

static uint32_t put_escape(uint8_t *buf, uint8_t raw)
{
    uint32_t cp = BRD_ESC_CP(raw);
    buf[0] = (uint8_t)(0xE0 | (cp >> 12));
    buf[1] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
    buf[2] = (uint8_t)(0x80 | (cp & 0x3F));
    return 3;
}

static BrdCluster at(const uint8_t *buf, uint32_t len, uint32_t off,
                     int tab_size, uint32_t cell_col)
{
    BrdCluster c = { 0, 0, 0, 0xFF, 0 };
    (void)brd_cluster_next(buf, len, off, tab_size, cell_col, &c);
    return c;
}

UTEST(cluster, ascii_singles)
{
    uint8_t buf[3] = { 'a', 'b', 'c' };
    BrdCluster c = at(buf, 3, 0, 4, 0);
    EXPECT_EQ(0u, c.byte_off);
    EXPECT_EQ(1u, c.byte_len);
    EXPECT_EQ(1u, c.cells);
    EXPECT_EQ(BRD_CLUSTER_NORMAL, c.kind);
    c = at(buf, 3, 1, 4, 1);
    EXPECT_EQ(1u, c.byte_off);
    EXPECT_EQ(1u, c.byte_len);
}

UTEST(cluster, combining_merges)
{
    uint8_t buf[3];
    uint32_t n = 0;
    n += put_cp(buf + n, 0x65);        /* e                 */
    n += put_cp(buf + n, 0x0301);     /* combining acute   */
    BrdCluster c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(3u, c.byte_len);
    EXPECT_EQ(1u, c.cells);
    EXPECT_EQ(BRD_CLUSTER_NORMAL, c.kind);
    ASSERT_FALSE(brd_cluster_next(buf, n, 3, 4, 1, &c));
}

UTEST(cluster, zwj_pict_chain_glues)
{
    uint8_t buf[30];
    uint32_t n = 0;
    n += put_cp(buf + n, 0x1F468);    /* man   */
    n += put_cp(buf + n, 0x200D);    /* ZWJ   */
    n += put_cp(buf + n, 0x1F469);    /* woman */
    n += put_cp(buf + n, 0x200D);    /* ZWJ   */
    n += put_cp(buf + n, 0x1F467);    /* girl  */
    ASSERT_EQ(18u, n);
    BrdCluster c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(18u, c.byte_len);
    EXPECT_EQ(6u, c.cells);    /* sum of component EAW: 3 x 2 */
    ASSERT_FALSE(brd_cluster_next(buf, n, 18, 4, 6, &c));
}

UTEST(cluster, zwj_nonpict_does_not_glue)
{
    uint8_t buf[5];
    uint32_t n = 0;
    n += put_cp(buf + n, 'a');
    n += put_cp(buf + n, 0x200D);
    n += put_cp(buf + n, 'b');
    BrdCluster c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(1u, c.byte_len);
    c = at(buf, n, 1, 4, 1);
    EXPECT_EQ(3u, c.byte_len);        /* ZWJ alone */
    c = at(buf, n, 4, 4, 2);
    EXPECT_EQ(1u, c.byte_len);
}

UTEST(cluster, regional_indicator_pairs)
{
    uint8_t buf[12];
    uint32_t n = 0;
    n += put_cp(buf + n, 0x1F1EF);    /* J */
    n += put_cp(buf + n, 0x1F1F5);    /* P */
    n += put_cp(buf + n, 0x1F1FA);    /* U */
    ASSERT_EQ(12u, n);
    BrdCluster c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(8u, c.byte_len);        /* JP flag merged */
    EXPECT_EQ(2u, c.cells);
    c = at(buf, n, 8, 4, 2);
    EXPECT_EQ(4u, c.byte_len);        /* lone U starts a new pair */
}

UTEST(cluster, variation_selector_extends)
{
    uint8_t buf[6];
    uint32_t n = 0;
    n += put_cp(buf + n, 0x2764);     /* heart */
    n += put_cp(buf + n, 0xFE0F);    /* VS16  */
    ASSERT_EQ(6u, n);
    BrdCluster c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(6u, c.byte_len);
    EXPECT_EQ(1u, c.cells);          /* ambiguous base: EAW estimate 1 */
}

UTEST(cluster, escape_standalone)
{
    uint8_t buf[3];
    put_escape(buf, 0xFF);
    BrdCluster c = at(buf, 3, 0, 4, 0);
    EXPECT_EQ(BRD_CLUSTER_ESCAPE, c.kind);
    EXPECT_EQ(3u, c.byte_len);
    EXPECT_EQ(1u, c.cells);
}

UTEST(cluster, escape_never_absorbs_combining)
{
    uint8_t buf[6];
    uint32_t n = 0;
    n += put_escape(buf + n, 0x80);
    n += put_cp(buf + n, 0x0301);     /* combining acute */
    BrdCluster c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(BRD_CLUSTER_ESCAPE, c.kind);
    EXPECT_EQ(3u, c.byte_len);
    c = at(buf, n, 3, 4, 1);          /* acute starts its own cluster */
    EXPECT_EQ(BRD_CLUSTER_NORMAL, c.kind);
    EXPECT_EQ(2u, c.byte_len);
}

UTEST(cluster, tab_reaches_next_stop)
{
    uint8_t buf[2] = { '\t', 'x' };
    BrdCluster c = at(buf, 2, 0, 4, 0);
    EXPECT_EQ(BRD_CLUSTER_TAB, c.kind);
    EXPECT_EQ(4u, c.cells);
    c = at(buf, 2, 0, 4, 5);
    EXPECT_EQ(3u, c.cells);
    c = at(buf, 2, 0, 4, 4);
    EXPECT_EQ(4u, c.cells);
    c = at(buf, 2, 1, 4, 4);         /* 'x' after the tab */
    EXPECT_EQ(BRD_CLUSTER_NORMAL, c.kind);
    EXPECT_EQ(1u, c.byte_len);
}

UTEST(cluster, astral_cjk_is_wide)
{
    uint8_t buf[4];
    ASSERT_EQ(4u, put_cp(buf, 0x20000));
    BrdCluster c = at(buf, 4, 0, 4, 0);
    EXPECT_EQ(4u, c.byte_len);
    EXPECT_EQ(2u, c.cells);
}

UTEST(cluster, walk_tiles_the_line)
{
    uint8_t buf[64];
    uint32_t n = 0;
    n += put_cp(buf + n, 'h');
    n += put_cp(buf + n, 'i');
    n += put_cp(buf + n, 0x0301);
    n += put_escape(buf + n, 0xC3);
    n += put_cp(buf + n, '\t');
    n += put_cp(buf + n, 0x4F60);
    n += put_cp(buf + n, 0x1F680);
    n += put_cp(buf + n, 0x1F1EF);
    n += put_cp(buf + n, 0x1F1F5);

    uint32_t off = 0, cell = 0;
    BrdCluster c;
    while (brd_cluster_next(buf, n, off, 4, cell, &c)) {
        EXPECT_EQ(off, c.byte_off);
        ASSERT_GT(c.byte_len, 0u);
        off += c.byte_len;
        cell += c.cells;
    }
    EXPECT_EQ(n, off);
}

UTEST(cluster, random_corpus_coverage)
{
    uint32_t seed = 0xBEEFu;
    for (int iter = 0; iter < 200; iter++) {
        uint8_t raw[64];
        for (size_t i = 0; i < sizeof(raw); i++) {
            seed = seed * 1664525u + 1013904223u;
            raw[i] = (uint8_t)(seed >> 24);
        }
        size_t dec_len = 0;
        uint8_t *text = brd_wtf8_decode(BRD_ENC_UTF8, raw, sizeof(raw), &dec_len);
        ASSERT_TRUE(text != NULL || dec_len == 0);
        if (!text) continue;

        uint32_t off = 0, cell = 0;
        BrdCluster c;
        while (brd_cluster_next(text, (uint32_t)dec_len, off, 8, cell, &c)) {
            ASSERT_EQ(off, c.byte_off);
            ASSERT_GT(c.byte_len, 0u);
            if (c.kind == BRD_CLUSTER_ESCAPE)
                ASSERT_EQ(3u, c.byte_len);
            ASSERT_TRUE(c.cells >= 1u && c.cells <= 8u);
            off += c.byte_len;
            cell += c.cells;
        }
        ASSERT_EQ((uint32_t)dec_len, off);
        free(text);
    }
}

UTEST_MAIN();