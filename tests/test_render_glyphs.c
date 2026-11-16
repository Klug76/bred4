/*
 * tests/test_render_glyphs.c — render-side display policy: UTF-16 text,
 * substitutions and dim flags. Core supplies cells/kind; this layer owns
 * the glyph choice.
 */

#include "utest.h"
#include "platform/win32/render/win_edit_glyphs.h"
#include <string.h>

static const uint8_t INVIS_LINE[] = {
    0xE2, 0x80, 0x8C, 'a', 0xE2, 0x80, 0x8D, 'b',
    0xEF, 0xBB, 0xBF, 'c', 'd',
};

UTEST(glyphs, substitutions_show_on)
{
    /* "a b" + TAB + CJK + escape(0xFF) + rocket */
    uint8_t buf[32];
    uint32_t n = 0;
    buf[n++] = 'a';
    buf[n++] = ' ';
    buf[n++] = 'b';
    buf[n++] = '\t';
    buf[n++] = 0xE4; buf[n++] = 0xBD; buf[n++] = 0xA0;       /* 你 */
    buf[n++] = 0xED; buf[n++] = 0xB3; buf[n++] = 0xBF;       /* escape(0xFF) */
    buf[n++] = 0xF0; buf[n++] = 0x9F; buf[n++] = 0x9A; buf[n++] = 0x80; /* 🚀 */

    uint16_t u16[32];
    BrdDisplayCluster cl[16];
    uint32_t cnt = win_edit_glyphs_build(buf, n, 4, 0, true,
                                         u16, 32, cl, 16);
    ASSERT_EQ(7u, cnt);

    ASSERT_EQ('a', u16[0]);
    ASSERT_EQ(0x00B7, u16[1]);                 /* space -> middle dot */
    ASSERT_EQ('b', u16[2]);
    ASSERT_EQ(0x2192, u16[3]);                 /* tab -> arrow        */
    ASSERT_EQ(0x4F60, u16[4]);                 /* 你                  */
    ASSERT_EQ(0x00D7, u16[5]);                 /* escape -> ×         */
    ASSERT_EQ(0xD83D, u16[6]);                 /* rocket high         */
    ASSERT_EQ(0xDE80, u16[7]);                 /* rocket low          */

    ASSERT_EQ(0u, cl[0].byte_off);
    ASSERT_EQ(1u, cl[1].byte_off);
    ASSERT_EQ(2u, cl[2].byte_off);
    ASSERT_EQ(3u, cl[3].byte_off);
    ASSERT_EQ(4u, cl[4].byte_off);
    ASSERT_EQ(4u, cl[4].u16_off);
    ASSERT_EQ(1u, cl[4].u16_len);
    ASSERT_EQ(7u, cl[5].byte_off);
    ASSERT_EQ(5u, cl[5].u16_off);
    ASSERT_EQ(1u, cl[5].u16_len);
    ASSERT_EQ(BRD_CLUSTER_ESCAPE, cl[5].kind);
    ASSERT_EQ(10u, cl[6].byte_off);
    ASSERT_EQ(6u, cl[6].u16_off);
    ASSERT_EQ(2u, cl[6].u16_len);

    ASSERT_EQ(0u, cl[0].dim);                 /* a                   */
    ASSERT_EQ(1u, cl[1].dim);                 /* space marker        */
    ASSERT_EQ(0u, cl[2].dim);                 /* b                   */
    ASSERT_EQ(1u, cl[3].dim);                 /* tab marker          */
    ASSERT_EQ(0u, cl[4].dim);                 /* CJK                 */
    ASSERT_EQ(1u, cl[5].dim);                 /* escape ×            */
    ASSERT_EQ(0u, cl[6].dim);                 /* rocket              */
}

UTEST(glyphs, invisibles_do_not_move_grid)
{
    uint16_t plain[16], shown[16];
    BrdDisplayCluster cl_plain[7], cl_shown[7];
    uint32_t n_plain = win_edit_glyphs_build(INVIS_LINE, sizeof INVIS_LINE,
                                              4, 0, false, plain, 16,
                                              cl_plain, 7);
    uint32_t n_shown = win_edit_glyphs_build(INVIS_LINE, sizeof INVIS_LINE,
                                              4, 0, true, shown, 16,
                                              cl_shown, 7);
    ASSERT_EQ(7u, n_plain);
    ASSERT_EQ(n_plain, n_shown);
    for (uint32_t i = 0; i < n_plain; i++) {
        ASSERT_EQ(cl_plain[i].byte_off, cl_shown[i].byte_off);
        ASSERT_EQ(cl_plain[i].u16_off, cl_shown[i].u16_off);
        ASSERT_EQ(cl_plain[i].u16_len, cl_shown[i].u16_len);
    }
}

UTEST(glyphs, standalone_invisibles)
{
    uint16_t u16[16];
    BrdDisplayCluster cl[7];

    uint32_t n = win_edit_glyphs_build(INVIS_LINE, sizeof INVIS_LINE,
                                       4, 0, true, u16, 16, cl, 7);
    ASSERT_EQ(7u, n);
    for (uint32_t i = 0; i < n; i++)
        ASSERT_EQ(1u, cl[i].u16_len);
    ASSERT_EQ(0xFFFD, u16[0]);       /* ZWNJ shown as replacement */
    ASSERT_EQ('a', u16[1]);
    ASSERT_EQ(0xFFFD, u16[2]);       /* ZWJ  */
    ASSERT_EQ('b', u16[3]);
    ASSERT_EQ(0xFFFD, u16[4]);       /* FEFF */
    ASSERT_EQ('c', u16[5]);
    ASSERT_EQ('d', u16[6]);
    ASSERT_EQ(1u, cl[0].dim);
    ASSERT_EQ(1u, cl[2].dim);
    ASSERT_EQ(1u, cl[4].dim);

    n = win_edit_glyphs_build(INVIS_LINE, sizeof INVIS_LINE,
                              4, 0, false, u16, 16, cl, 7);
    ASSERT_EQ(7u, n);
    ASSERT_EQ(0x200C, u16[0]);       /* pass-through when hidden */
    ASSERT_EQ(0x200D, u16[2]);
    ASSERT_EQ(0xFEFF, u16[4]);
    for (uint32_t i = 0; i < n; i++)
        ASSERT_EQ(0u, cl[i].dim);
}

UTEST(glyphs, malayalam_and_escape)
{
    static const uint8_t line[] = { 0xE0, 0xB4, 0x8A, 0xED, 0xB3, 0xBF };
    uint16_t u16[8];
    BrdDisplayCluster cl[4];
    uint32_t n = win_edit_glyphs_build(line, sizeof line, 4, 0, true,
                                        u16, 8, cl, 4);
    ASSERT_EQ(2u, n);
    ASSERT_EQ(0x0D0A, u16[0]);
    ASSERT_EQ(0x00D7, u16[1]);
    ASSERT_EQ(0u, cl[0].dim);
    ASSERT_EQ(1u, cl[1].dim);
    ASSERT_EQ(BRD_CLUSTER_ESCAPE, cl[1].kind);
}

UTEST(glyphs, capacity_is_checked)
{
    static const uint8_t emoji[] = { 0xF0, 0x9F, 0x9A, 0x80 };
    uint16_t u16[4];
    BrdDisplayCluster cl[2];

    ASSERT_EQ(0u, win_edit_glyphs_build(emoji, sizeof emoji, 4, 0, true,
                                         u16, 1, cl, 2));
    ASSERT_EQ(1u, win_edit_glyphs_build(emoji, sizeof emoji, 4, 0, true,
                                         u16, 2, cl, 2));
    ASSERT_EQ(0u, win_edit_glyphs_build(emoji, sizeof emoji, 4, 0, true,
                                         u16, 2, cl, 0));
}

UTEST_MAIN()
