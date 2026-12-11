/*
 * tests/test_brd_cluster.c — grapheme cluster walk over internal bytes.
 * Escapes are written by hand: brd_sesc_put_cp refuses surrogate
 * codepoints, escapes only ever come out of the decoder.
 */

#include "utest.h"
#include "core/brd_cluster.h"
#include "core/brd_sesc.h"
#include <stdlib.h>
#include <string.h>

static uint32_t put_cp(uint8_t *buf, uint32_t cp)
{
    return (uint32_t)brd_sesc_put_cp(buf, cp);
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
    BrdCluster c = { .kind = 0xFF };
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
    EXPECT_EQ(2u, c.cells);          /* VS16: emoji presentation, 2 cells */
}

UTEST(cluster, variation_selector_15_extends)
{
    uint8_t buf[6];
    uint32_t n = 0;
    n += put_cp(buf + n, 0x26A0);     /* warning sign           */
    n += put_cp(buf + n, 0xFE0E);     /* VS15, text presentation */
    ASSERT_EQ(6u, n);
    BrdCluster c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(6u, c.byte_len);
    /* conservative policy: symbol bases take two cells; VS15 does not
     * widen further */
    EXPECT_EQ(2u, c.cells);
}

UTEST(cluster, skin_tone_modifier_extends)
{
    /* UAX#29 GB9: Emoji_Modifier is Extend, the pair is one cluster;
     * the modifier adds no cell (fitzpatrick glyph is not drawn apart) */
    uint8_t buf[8];
    uint32_t n = 0;
    n += put_cp(buf + n, 0x1F44D);    /* thumbs up         */
    n += put_cp(buf + n, 0x1F3FD);    /* medium skin tone  */
    ASSERT_EQ(8u, n);
    BrdCluster c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(8u, c.byte_len);
    EXPECT_EQ(2u, c.cells);
    ASSERT_FALSE(brd_cluster_next(buf, n, 8, 4, 2, &c));
}

UTEST(cluster, keycap_sequence)
{
    uint8_t buf[8];
    uint32_t n = 0;
    n += put_cp(buf + n, '1');
    n += put_cp(buf + n, 0xFE0F);     /* VS16                       */
    n += put_cp(buf + n, 0x20E3);     /* combining enclosing keycap */
    ASSERT_EQ(7u, n);
    BrdCluster c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(7u, c.byte_len);
    EXPECT_EQ(2u, c.cells);           /* VS16: keycap draws its plate 2 wide */
}

UTEST(cluster, zwnj_joins_base)
{
    uint8_t buf[4];
    uint32_t n = 0;
    n += put_cp(buf + n, 'a');
    n += put_cp(buf + n, 0x200C);     /* ZWNJ */
    ASSERT_EQ(4u, n);
    BrdCluster c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(4u, c.byte_len);
    EXPECT_EQ(1u, c.cells);
}

UTEST(cluster, standalone_invisibles_are_own_clusters)
{
    /* no base to attach to; the U+FFFD substitute is a wide fallback
     * glyph, so each takes two cells */
    static const uint32_t cps[] = { 0xFEFF, 0x200C, 0x200D, 0xFE0F };
    for (size_t i = 0; i < sizeof(cps) / sizeof(cps[0]); i++) {
        uint8_t buf[4];
        uint32_t n = put_cp(buf, cps[i]);
        BrdCluster c = at(buf, n, 0, 4, 0);
        EXPECT_EQ(n, c.byte_len);
        EXPECT_EQ(2u, c.cells);
    }
}

UTEST(cluster, halfwidth_kana_voicing)
{
    uint8_t buf[6];
    uint32_t n = 0;
    n += put_cp(buf + n, 0xFF73);     /* halfwidth ク */
    n += put_cp(buf + n, 0xFF9E);     /* halfwidth voiced mark */
    ASSERT_EQ(6u, n);
    BrdCluster c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(6u, c.byte_len);
    /* the mono font draws the voicing mark as its own halfwidth cell */
    EXPECT_EQ(2u, c.cells);
}

UTEST(cluster, number_forms_and_enclosed)
{
    uint8_t buf[4];

    uint32_t n = put_cp(buf, 0x2160);   /* ROMAN NUMERAL ONE */
    BrdCluster c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(2u, c.cells);
    EXPECT_EQ(2u, c.comp_cells[0]);

    n = put_cp(buf, 0x2474);            /* PARENTHESIZED DIGIT ONE */
    c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(2u, c.cells);
    EXPECT_EQ(2u, c.comp_cells[0]);

    n = put_cp(buf, 0x2460);            /* CIRCLED DIGIT ONE */
    c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(1u, c.cells);

    n = put_cp(buf, 0x2153);            /* VULGAR FRACTION ONE THIRD */
    c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(1u, c.cells);
}

UTEST(cluster, cyrillic_i_short_combining)
{
    uint8_t buf[4];
    uint32_t n = 0;
    n += put_cp(buf + n, 0x0438);     /* CYRILLIC I      */
    n += put_cp(buf + n, 0x0306);     /* combining breve */
    ASSERT_EQ(4u, n);
    BrdCluster c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(4u, c.byte_len);
    EXPECT_EQ(1u, c.cells);
}

UTEST(cluster, malayalam_letter_two_cells)
{
    uint8_t buf[8];

    /* unlisted script: conservative two-cell estimate, no language data */
    uint32_t n = put_cp(buf, 0x0D0A);
    BrdCluster c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(3u, c.byte_len);
    EXPECT_EQ(2u, c.cells);
    EXPECT_EQ(1u, c.comp_count);
    EXPECT_EQ(2u, c.comp_cells[0]);
    EXPECT_EQ(1u, c.comp_u16[0]);

    /* its digits are over-estimated too */
    n = put_cp(buf, 0x0D66);
    c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(2u, c.cells);

    /* tab stops start from the widened cell coordinate */
    n = put_cp(buf, 0x0D0A);
    n += put_cp(buf + n, '\t');
    c = at(buf, n, 3, 4, 2);
    EXPECT_EQ(BRD_CLUSTER_TAB, c.kind);
    EXPECT_EQ(2u, c.cells);
}

UTEST(cluster, component_split)
{
    uint8_t buf[40];
    uint32_t n = 0;
    BrdCluster c;

    /* CYRILLIC I + combining breve: base and mark are ONE component */
    n += put_cp(buf + n, 0x0438);
    n += put_cp(buf + n, 0x0306);
    c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(1u, c.comp_count);
    EXPECT_EQ(1u, c.comp_cells[0]);
    EXPECT_EQ(2u, c.comp_u16[0]);

    /* ｶ + halfwidth voicing: the mark is Extend — ONE component; the
     * pair takes two cells, the mark stays inside the base component */
    n = 0;
    n += put_cp(buf + n, 0xFF73);
    n += put_cp(buf + n, 0xFF9E);
    c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(1u, c.comp_count);
    EXPECT_EQ(2u, c.comp_cells[0]);
    EXPECT_EQ(2u, c.comp_u16[0]);

    /* family of four: one component per emoji, the ZWJ leads its
     * component (1 unit, 0 cells); sums equal cells / u16 length */
    n = 0;
    n += put_cp(buf + n, 0x1F468);
    n += put_cp(buf + n, 0x200D);
    n += put_cp(buf + n, 0x1F469);
    n += put_cp(buf + n, 0x200D);
    n += put_cp(buf + n, 0x1F467);
    n += put_cp(buf + n, 0x200D);
    n += put_cp(buf + n, 0x1F466);
    c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(4u, c.comp_count);
    EXPECT_EQ(2u, c.comp_cells[0]);
    EXPECT_EQ(2u, c.comp_u16[0]);
    for (uint32_t k = 1; k < 4; k++) {
        EXPECT_EQ(2u, c.comp_cells[k]);
        EXPECT_EQ(3u, c.comp_u16[k]);
    }
    uint32_t cells = 0, units = 0;
    for (uint32_t k = 0; k < c.comp_count; k++) {
        cells += c.comp_cells[k];
        units += c.comp_u16[k];
    }
    EXPECT_EQ(8u, cells);
    EXPECT_EQ(11u, units);

    /* skin tone modifier merges into the base component */
    n = 0;
    n += put_cp(buf + n, 0x1F44D);
    n += put_cp(buf + n, 0x1F3FD);
    c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(1u, c.comp_count);
    EXPECT_EQ(2u, c.comp_cells[0]);
    EXPECT_EQ(4u, c.comp_u16[0]);

    /* keycap sequence: one component, 2 cells (VS16 presentation) */
    n = 0;
    n += put_cp(buf + n, '1');
    n += put_cp(buf + n, 0xFE0F);
    n += put_cp(buf + n, 0x20E3);
    c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(1u, c.comp_count);
    EXPECT_EQ(2u, c.comp_cells[0]);
    EXPECT_EQ(3u, c.comp_u16[0]);

    /* flag pair: one component of 2 cells */
    n = 0;
    n += put_cp(buf + n, 0x1F1EF);
    n += put_cp(buf + n, 0x1F1F5);
    c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(1u, c.comp_count);
    EXPECT_EQ(2u, c.comp_cells[0]);
    EXPECT_EQ(4u, c.comp_u16[0]);

    /* tab and escape carry no component table */
    uint8_t tab_buf[1] = { '\t' };
    c = at(tab_buf, 1, 0, 4, 0);
    EXPECT_EQ(0u, c.comp_count);
    uint8_t esc_buf[3];
    put_escape(esc_buf, 0x80);
    c = at(esc_buf, 3, 0, 4, 0);
    EXPECT_EQ(0u, c.comp_count);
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
        uint8_t *text = brd_sesc_decode(BRD_ENC_UTF8, raw, sizeof(raw), &dec_len, NULL);
        ASSERT_TRUE(text != NULL || dec_len == 0);
        if (!text) continue;

        uint32_t off = 0, cell = 0;
        BrdCluster c;
        while (brd_cluster_next(text, (uint32_t)dec_len, off, 8, cell, &c)) {
            ASSERT_EQ(off, c.byte_off);
            ASSERT_GT(c.byte_len, 0u);
            if (c.kind == BRD_CLUSTER_ESCAPE)
                ASSERT_EQ(3u, c.byte_len);
            ASSERT_TRUE(c.cells >= 1u && c.cells <= 2u * BRD_CLUSTER_MAX_COMP);
            off += c.byte_len;
            cell += c.cells;
        }
        ASSERT_EQ((uint32_t)dec_len, off);
        free(text);
    }
}

UTEST(cluster, joins_left_predicate)
{
    EXPECT_TRUE(brd_cluster_cp_is_extend(0x0301u));   /* combining acute */
    EXPECT_TRUE(brd_cluster_cp_is_extend(0x200Cu));   /* ZWNJ             */
    EXPECT_FALSE(brd_cluster_cp_is_extend(0x200Du));  /* ZWJ is separate  */
    EXPECT_FALSE(brd_cluster_cp_is_extend('a'));

    EXPECT_TRUE(brd_cluster_cp_joins_left(0x0301u));
    EXPECT_TRUE(brd_cluster_cp_joins_left(0x200Cu));
    EXPECT_TRUE(brd_cluster_cp_joins_left(0x200Du));
    EXPECT_TRUE(brd_cluster_cp_joins_left(0x1F1EFu));  /* regional indicator */
    EXPECT_FALSE(brd_cluster_cp_joins_left('a'));
}

UTEST(cluster, pathological_cell_and_u16_counts_saturate)
{
    uint8_t tab = '\t';
    BrdCluster c = at(&tab, 1, 0, 70000, 0);
    EXPECT_EQ(BRD_CLUSTER_TAB, c.kind);
    EXPECT_EQ(UINT16_MAX, c.cells);

    static uint8_t buf[1 + 300 * 2];
    uint32_t n = put_cp(buf, 'e');
    for (int i = 0; i < 300; i++) n += put_cp(buf + n, 0x0301);
    c = at(buf, n, 0, 4, 0);
    EXPECT_EQ(1u, c.cells);            /* extends do not add cells */
    EXPECT_EQ(0u, c.comp_count);       /* u16 counter overflowed  */
}

UTEST_MAIN();