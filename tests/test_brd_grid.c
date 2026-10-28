/*
 * tests/test_brd_grid.c — cluster map, slicing, UTF-16 conversion and
 * pixel/column arithmetic. Pure-core: no DirectWrite, spans are synthetic.
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_grid.h"
#include "core/brd_wtf8.h"
#include "test_vmem.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#ifdef _DEBUG
#include <crtdbg.h>
#endif

struct GridFixture { FloPool *pool; BrdDoc *doc; };

UTEST_F_SETUP(GridFixture)
{
    utest_fixture->pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
    utest_fixture->doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(utest_fixture->doc != NULL);
}

UTEST_F_TEARDOWN(GridFixture)
{
    (void)utest_result;
    brd_doc_close(utest_fixture->doc);
    flo_pool_destroy(utest_fixture->pool);
}

static void insert_line(BrdDoc *doc, const char *text)
{
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)text,
                         (uint32_t)strlen(text), &ei, &nr, &nc);
}

/* A range delete must drop the deriv of EVERY removed line, not only of
 * the activated ones: a rendered clean line carries a cluster map too.
 * The CRT debug heap makes the leak visible as a net allocation. */
UTEST_F(GridFixture, range_delete_frees_clean_line_deriv)
{
#ifdef _DEBUG
    _CrtMemState s0, s1, diff;
    _CrtMemCheckpoint(&s0);

    uint8_t *raw = (uint8_t *)malloc(15);
    ASSERT_TRUE(raw != NULL);
    memcpy(raw, "aaa\r\nbbb\r\nccc", 15);
    BrdFile *f = brd_file_from_mem(raw, 13);
    ASSERT_TRUE(f != NULL);
    BrdDoc *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(brd_grid_ensure_map_whole(doc, 1) != NULL);  /* clean row */

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_range(doc, 0, 0, 2, 0, &ei));
    ASSERT_EQ(1, doc->line_count);

    brd_doc_close(doc);
    brd_file_close(f);   /* owns raw */

    _CrtMemCheckpoint(&s1);
    ASSERT_EQ(0, _CrtMemDifference(&diff, &s0, &s1));
#endif
}

/* "ab" + CJK + TAB + "c": cells 1,1,2,4,1 at byte offsets 0,1,2,5,6 */
static const char WIDE_LINE[] = "ab\xE4\xBD\xA0\tc";

UTEST_F(GridFixture, map_whole_simple)
{
    insert_line(utest_fixture->doc, "abc");
    BrdDeriv *d = brd_grid_ensure_map_whole(utest_fixture->doc, 0);
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(d->whole);
    ASSERT_TRUE(d->all_simple);
    ASSERT_EQ(3u, d->count);
    ASSERT_EQ(0u, d->clusters[0].first_cell);
    ASSERT_EQ(1u, d->clusters[1].first_cell);
    ASSERT_EQ(2u, d->clusters[2].first_cell);
}

UTEST_F(GridFixture, map_wide_tab_cells)
{
    insert_line(utest_fixture->doc, WIDE_LINE);
    BrdDeriv *d = brd_grid_ensure_map_whole(utest_fixture->doc, 0);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(5u, d->count);
    ASSERT_FALSE(d->all_simple);

    const uint32_t want_off[]   = { 0, 1, 2, 5, 6 };
    const uint32_t want_cell[]  = { 0, 1, 2, 4, 8 };
    const uint16_t want_cells[] = { 1, 1, 2, 4, 1 };
    const uint8_t  want_kind[]  = {
        BRD_CLUSTER_NORMAL, BRD_CLUSTER_NORMAL, BRD_CLUSTER_NORMAL,
        BRD_CLUSTER_TAB, BRD_CLUSTER_NORMAL
    };
    for (uint32_t i = 0; i < d->count; i++) {
        ASSERT_EQ(want_off[i], d->clusters[i].byte_off);
        ASSERT_EQ(want_cell[i], d->clusters[i].first_cell);
        ASSERT_EQ(want_cells[i], d->clusters[i].cells);
        ASSERT_EQ(want_kind[i], d->clusters[i].kind);
    }
}

UTEST_F(GridFixture, malayalam_letter_and_escape)
{
    /* odd_malayalam.bin forced to UTF-16 LE: U+0D0A + odd byte 0xFF */
    static const uint8_t line[] = { 0xE0, 0xB4, 0x8A, 0xED, 0xB3, 0xBF };
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(utest_fixture->doc, 0, 0, line, sizeof line,
                         &ei, &nr, &nc);

    BrdDeriv *d = brd_grid_ensure_map_whole(utest_fixture->doc, 0);
    ASSERT_TRUE(d != NULL);
    ASSERT_FALSE(d->all_simple);
    ASSERT_EQ(2u, d->count);
    ASSERT_EQ(0u, d->clusters[0].first_cell);
    ASSERT_EQ(2u, d->clusters[0].cells);
    ASSERT_EQ(BRD_CLUSTER_NORMAL, d->clusters[0].kind);
    ASSERT_EQ(3u, d->clusters[1].byte_off);
    ASSERT_EQ(2u, d->clusters[1].first_cell);
    ASSERT_EQ(1u, d->clusters[1].cells);
    ASSERT_EQ(BRD_CLUSTER_ESCAPE, d->clusters[1].kind);

    ASSERT_EQ(3u, brd_grid_line_cells(utest_fixture->doc, 0));
    brd_grid_recompute_max_cells(utest_fixture->doc);
    ASSERT_EQ(3u, utest_fixture->doc->max_cells);

    ASSERT_EQ(2u, brd_grid_cell_of_col(utest_fixture->doc, 0, 3));
    ASSERT_EQ(0u, brd_grid_col_of_cell(utest_fixture->doc, 0, 0));
    ASSERT_EQ(3u, brd_grid_col_of_cell(utest_fixture->doc, 0, 1));
    ASSERT_EQ(3u, brd_grid_col_of_cell(utest_fixture->doc, 0, 2));
    ASSERT_EQ(6u, brd_grid_col_of_cell(utest_fixture->doc, 0, 3));

    uint16_t u16[8];
    BrdSliceCluster cl[4];
    uint32_t n = brd_grid_slice_to_utf16(line, sizeof line, 0, true,
                                         u16, cl, 4);
    ASSERT_EQ(2u, n);
    ASSERT_EQ(0x0D0A, u16[0]);
    ASSERT_EQ(0x00D7, u16[1]);
    ASSERT_EQ(4, cl[1].marker);
}

UTEST_F(GridFixture, char_col_counts_clusters)
{
    insert_line(utest_fixture->doc, WIDE_LINE);
    BrdDeriv *d = brd_grid_ensure_map_whole(utest_fixture->doc, 0);
    ASSERT_TRUE(d != NULL);

    /* byte offsets 0,1,2,5,6 are cluster boundaries -> indexes 0..4 */
    ASSERT_EQ(0u, brd_grid_char_col(d, 0));
    ASSERT_EQ(1u, brd_grid_char_col(d, 1));
    ASSERT_EQ(2u, brd_grid_char_col(d, 2));
    ASSERT_EQ(3u, brd_grid_char_col(d, 5));
    ASSERT_EQ(4u, brd_grid_char_col(d, 6));
    ASSERT_EQ(5u, brd_grid_char_col(d, 7));
    ASSERT_EQ(5u, brd_grid_char_col(d, 100));
}

UTEST_F(GridFixture, line_cells_and_max)
{
    insert_line(utest_fixture->doc, WIDE_LINE);
    ASSERT_EQ(9u, brd_grid_line_cells(utest_fixture->doc, 0));
    ASSERT_EQ(9u, brd_doc_line(utest_fixture->doc, 0)->cells);
    brd_grid_recompute_max_cells(utest_fixture->doc);
    ASSERT_EQ(9u, utest_fixture->doc->max_cells);
}

/* "А" + JP flag + "Б" + CJK cat + "В" + fire + "Г": cells 1-2-1-2-1-2-1 */
static const char SANDWICH_LINE[] =
    "\xD0\x90" "\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5" "\xD0\x91"
    "\xE7\x8C\xAB" "\xD0\x92" "\xF0\x9F\x94\xA5" "\xD0\x93";

UTEST_F(GridFixture, sandwich_grid)
{
    insert_line(utest_fixture->doc, SANDWICH_LINE);
    BrdDeriv *d = brd_grid_ensure_map_whole(utest_fixture->doc, 0);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(7u, d->count);
    ASSERT_FALSE(d->all_simple);

    const uint32_t want_off[]   = { 0, 2, 10, 12, 15, 17, 21 };
    const uint32_t want_cell[]  = { 0, 1,  3,  4,  6,  7,  9 };
    const uint16_t want_cells[] = { 1, 2,  1,  2,  1,  2,  1 };
    for (uint32_t i = 0; i < d->count; i++) {
        ASSERT_EQ(want_off[i], d->clusters[i].byte_off);
        ASSERT_EQ(want_cell[i], d->clusters[i].first_cell);
        ASSERT_EQ(want_cells[i], d->clusters[i].cells);
    }
    ASSERT_EQ(10u, brd_grid_line_cells(utest_fixture->doc, 0));
}

/* "А日本語Б日本語В": Cyrillic columns stay on cells 0 / 7 / 14 */
static const char CYR_CJK_LINE[] =
    "\xD0\x90" "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E" "\xD0\x91"
    "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E" "\xD0\x92";

UTEST_F(GridFixture, cyr_cjk_alternation)
{
    insert_line(utest_fixture->doc, CYR_CJK_LINE);
    BrdDeriv *d = brd_grid_ensure_map_whole(utest_fixture->doc, 0);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(9u, d->count);

    const uint32_t want_off[]   = { 0, 2, 5, 8, 11, 13, 16, 19, 22 };
    const uint32_t want_cell[]  = { 0, 1, 3, 5,  7,  8, 10, 12, 14 };
    const uint16_t want_cells[] = { 1, 2, 2, 2,  1,  2,  2,  2,  1 };
    for (uint32_t i = 0; i < d->count; i++) {
        ASSERT_EQ(want_off[i], d->clusters[i].byte_off);
        ASSERT_EQ(want_cell[i], d->clusters[i].first_cell);
        ASSERT_EQ(want_cells[i], d->clusters[i].cells);
    }
    ASSERT_EQ(15u, brd_grid_line_cells(utest_fixture->doc, 0));
}

UTEST_F(GridFixture, mixed_wide_line_cells)
{
    /* "Привет" + waving hand + "日本語" = 6 + 2 + 6 cells */
    insert_line(utest_fixture->doc,
                "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"
                "\xF0\x9F\x91\x8B"
                "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E");
    ASSERT_EQ(14u, brd_grid_line_cells(utest_fixture->doc, 0));
}

UTEST_F(GridFixture, slice_edges_on_clusters)
{
    insert_line(utest_fixture->doc, WIDE_LINE);
    BrdDeriv *d = brd_grid_ensure_map_whole(utest_fixture->doc, 0);
    ASSERT_TRUE(d != NULL);

    uint32_t off = 77, len = 77;
    brd_grid_slice(d, 4, 1, 0, &off, &len);       /* just the tab cluster */
    ASSERT_EQ(5u, off);
    ASSERT_EQ(1u, len);

    brd_grid_slice(d, 4, 1, 4, &off, &len);       /* cell range [0,9): everything */
    ASSERT_EQ(0u, off);
    ASSERT_EQ(7u, len);

    brd_grid_slice(d, 2, 1, 0, &off, &len);      /* the wide cluster */
    ASSERT_EQ(2u, off);
    ASSERT_EQ(3u, len);
}

UTEST_F(GridFixture, long_line_window_reuse)
{
    char buf[10001];
    memset(buf, 'x', sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = 0;
    insert_line(utest_fixture->doc, buf);

    BrdDeriv *d = brd_grid_ensure_map(utest_fixture->doc, 0, 1000, 100);
    ASSERT_TRUE(d != NULL);
    ASSERT_FALSE(d->whole);
    ASSERT_TRUE(d->count > 100u);
    ASSERT_EQ(0u, d->clusters[0].first_cell);          /* window backed to 0 */
    uint32_t count1 = d->count;

    /* small move: must reuse without rebuilding */
    d = brd_grid_ensure_map(utest_fixture->doc, 0, 1010, 100);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(count1, d->count);

    /* far move: rebuild, coverage follows the request */
    d = brd_grid_ensure_map(utest_fixture->doc, 0, 9000, 100);
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(d->clusters[0].first_cell <= 9000u);
    const BrdCmapEntry *last = &d->clusters[d->count - 1];
    ASSERT_TRUE(last->first_cell + last->cells >= 9100u);

    uint32_t off = 0, len = 0;
    brd_grid_slice(d, 9000, 100, 4, &off, &len);
    ASSERT_EQ(9000u - 4u, off);                       /* pure ASCII: byte == cell */
    ASSERT_EQ(108u, len);
}

UTEST_F(GridFixture, cell_of_col_beyond_map_window)
{
    /* 30k bytes: a tab at byte 100 (+3 cells), a wide 世 at bytes 20000..2002
     * (+1 cell). Bytes 103.. map to cell+3; bytes 20003.. map to cell+1. */
    char buf[30001];
    memset(buf, 'x', sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = 0;
    buf[100] = '\t';
    buf[20000] = '\xE4';
    buf[20001] = '\xB8';
    buf[20002] = '\x96';
    insert_line(utest_fixture->doc, buf);
    ASSERT_EQ(30002u, brd_grid_line_cells(utest_fixture->doc, 0));

    /* walk without landmarks (no deriv on the fresh line): the tab
     * shifts every later cell by +3, the wide 世 adds +1 */
    ASSERT_EQ(5000u, brd_grid_cell_of_col(utest_fixture->doc, 0, 4997));
    ASSERT_EQ(5003u, brd_grid_cell_of_col(utest_fixture->doc, 0, 5000));
    ASSERT_EQ(100u, brd_grid_cell_of_col(utest_fixture->doc, 0, 100));
    ASSERT_EQ(104u, brd_grid_cell_of_col(utest_fixture->doc, 0, 101));
    ASSERT_EQ(105u, brd_grid_cell_of_col(utest_fixture->doc, 0, 102));
    ASSERT_EQ(20003u, brd_grid_cell_of_col(utest_fixture->doc, 0, 20000));
    ASSERT_EQ(20003u, brd_grid_cell_of_col(utest_fixture->doc, 0, 20002));
    ASSERT_EQ(20005u, brd_grid_cell_of_col(utest_fixture->doc, 0, 20003));
    ASSERT_EQ(20006u, brd_grid_cell_of_col(utest_fixture->doc, 0, 20004));
    ASSERT_EQ(20008u, brd_grid_cell_of_col(utest_fixture->doc, 0, 20006));
    ASSERT_EQ(30001u, brd_grid_cell_of_col(utest_fixture->doc, 0, 29999));

    /* a windowed map exists now; the answer must not change */
    BrdDeriv *d = brd_grid_ensure_map(utest_fixture->doc, 0, 28000, 100);
    ASSERT_TRUE(d != NULL);
    ASSERT_FALSE(d->whole);
    ASSERT_EQ(20005u, brd_grid_cell_of_col(utest_fixture->doc, 0, 20003));
    ASSERT_EQ(5003u, brd_grid_cell_of_col(utest_fixture->doc, 0, 5000));
}

UTEST_F(GridFixture, col_of_cell_lands_by_cell_center)
{
    /* row 0: 你好a — bytes 0-2/3-5/6, cells 0-1/2-3/4 (len 7, cells 5) */
    insert_line(utest_fixture->doc, "\xE4\xBD\xA0\xE5\xA5\xBD" "a");
    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 7, &ei, &nr, &nc);
    brd_doc_insert_bytes(utest_fixture->doc, 1, 0, (const uint8_t *)"\ta",
                         2, &ei, &nr, &nc);          /* row 1: tab = 4 cells */
    BrdDoc *doc = utest_fixture->doc;

    ASSERT_EQ(0u, brd_grid_col_of_cell(doc, 0, 0));
    ASSERT_EQ(3u, brd_grid_col_of_cell(doc, 0, 1));   /* mid 你 -> after    */
    ASSERT_EQ(3u, brd_grid_col_of_cell(doc, 0, 2));   /* start of 好       */
    ASSERT_EQ(6u, brd_grid_col_of_cell(doc, 0, 3));   /* mid 好 -> after   */
    ASSERT_EQ(6u, brd_grid_col_of_cell(doc, 0, 4));   /* at a               */
    ASSERT_EQ(7u, brd_grid_col_of_cell(doc, 0, 5));   /* clamp: line end    */
    ASSERT_EQ(7u, brd_grid_col_of_cell(doc, 0, 100));
    ASSERT_EQ(0u, brd_grid_col_of_cell(doc, 0, -1));

    /* tab covers cells 0..3: lands after it from the midpoint on */
    ASSERT_EQ(0u, brd_grid_col_of_cell(doc, 1, 1));   /* left of midpoint   */
    ASSERT_EQ(1u, brd_grid_col_of_cell(doc, 1, 2));   /* from midpoint on   */
    ASSERT_EQ(2u, brd_grid_col_of_cell(doc, 1, 5));   /* clamp: line end    */

    /* windowed line (>8000): far cell, beyond any window built so far —
     * the goal-anchored window must reach it */
    brd_doc_enter(utest_fixture->doc, 1, 2, &ei, &nr, &nc);   /* row 2 empty */
    char buf[12001];
    memset(buf, 'x', sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = 0;
    brd_doc_insert_bytes(utest_fixture->doc, 2, 0, (const uint8_t *)buf,
                         12000, &ei, &nr, &nc);
    ASSERT_EQ(11000u, brd_grid_col_of_cell(doc, 2, 11000));
    ASSERT_EQ(11999u, brd_grid_col_of_cell(doc, 2, 11999));
}

UTEST(grid, slice_to_utf16_substitutes)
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
    BrdSliceCluster cl[16];
    uint32_t cnt = brd_grid_slice_to_utf16(buf, n, 0, true, u16, cl, 16);
    ASSERT_EQ(7u, cnt);

    ASSERT_EQ('a', u16[0]);
    ASSERT_EQ(0x00B7, u16[1]);                 /* space -> middle dot */
    ASSERT_EQ('b', u16[2]);
    ASSERT_EQ(0x2192, u16[3]);                 /* tab -> arrow        */
    ASSERT_EQ(0x4F60, u16[4]);                 /* 你                  */
    ASSERT_EQ(0x00D7, u16[5]);                 /* escape -> dim ×     */
    ASSERT_EQ(0xD83D, u16[6]);                 /* rocket high         */
    ASSERT_EQ(0xDE80, u16[7]);                 /* rocket low          */

    ASSERT_EQ(0u, cl[0].byte_off);             /* a                   */
    ASSERT_EQ(1u, cl[1].byte_off);             /* space               */
    ASSERT_EQ(2u, cl[2].byte_off);             /* b                   */
    ASSERT_EQ(3u, cl[3].byte_off);             /* tab                 */
    ASSERT_EQ(4u, cl[4].byte_off);
    ASSERT_EQ(4u, cl[4].u16_off);              /* 你 starts at u16[4] */
    ASSERT_EQ(1u, cl[4].u16_len);
    ASSERT_EQ(7u, cl[5].byte_off);
    ASSERT_EQ(5u, cl[5].u16_off);
    ASSERT_EQ(1u, cl[5].u16_len);
    ASSERT_EQ(BRD_CLUSTER_ESCAPE, cl[5].kind);
    ASSERT_EQ(4, cl[5].marker);
    ASSERT_EQ(10u, cl[6].byte_off);
    ASSERT_EQ(6u, cl[6].u16_off);
    ASSERT_EQ(2u, cl[6].u16_len);
}

/* ZWNJ leads (extends always attach to a base, so a standalone ZWNJ is
 * only possible at the slice start), ZWJ and FEFF stand alone mid-line
 * (ZWJ glues only after a pictographic base) */
static const uint8_t INVIS_LINE[] = {
    0xE2, 0x80, 0x8C, 'a', 0xE2, 0x80, 0x8D, 'b',
    0xEF, 0xBB, 0xBF, 'c', 'd',
};

UTEST(grid, slice_invisibles_do_not_move_grid)
{
    uint16_t plain[16], shown[16];
    BrdSliceCluster cl_plain[7], cl_shown[7];
    uint32_t n_plain = brd_grid_slice_to_utf16(INVIS_LINE, sizeof INVIS_LINE,
                                               0, false, plain, cl_plain, 7);
    uint32_t n_shown = brd_grid_slice_to_utf16(INVIS_LINE, sizeof INVIS_LINE,
                                               0, true, shown, cl_shown, 7);
    ASSERT_EQ(7u, n_plain);
    ASSERT_EQ(n_plain, n_shown);
    for (uint32_t i = 0; i < n_plain; i++) {
        ASSERT_EQ(cl_plain[i].byte_off, cl_shown[i].byte_off);
        ASSERT_EQ(cl_plain[i].u16_off, cl_shown[i].u16_off);
        ASSERT_EQ(cl_plain[i].u16_len, cl_shown[i].u16_len);
    }
}

UTEST(grid, slice_standalone_invisibles)
{
    uint16_t u16[16];
    BrdSliceCluster cl[7];

    uint32_t n = brd_grid_slice_to_utf16(INVIS_LINE, sizeof INVIS_LINE,
                                         0, true, u16, cl, 7);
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
    ASSERT_EQ(3, cl[0].marker);
    ASSERT_EQ(3, cl[2].marker);
    ASSERT_EQ(3, cl[4].marker);

    n = brd_grid_slice_to_utf16(INVIS_LINE, sizeof INVIS_LINE,
                                0, false, u16, cl, 7);
    ASSERT_EQ(7u, n);
    ASSERT_EQ(0x200C, u16[0]);       /* pass-through when hidden */
    ASSERT_EQ(0x200D, u16[2]);
    ASSERT_EQ(0xFEFF, u16[4]);
    for (uint32_t i = 0; i < n; i++)
        ASSERT_EQ(0, cl[i].marker);
}

/* ── pixel / col math on synthetic spans ────────────────────────────── */

/* line: [a][e+acute][你][x]; byte cols 0,1,4,7; line_len 8; cell_w 10 */
static const BrdSpan SPANS[] = {
    { 0, 1,  0.0f, 10.0f, 1, 0 },
    { 1, 3, 10.0f, 10.0f, 1, 0 },
    { 4, 3, 20.0f, 20.0f, 2, 0 },
    { 7, 1, 40.0f, 10.0f, 1, 0 },
};
#define SPAN_COUNT 4u
#define LINE_LEN   8u

UTEST(grid, pixel_to_col_nearest_edge)
{
    /* nearest edge of the enclosing cluster: left half -> leading,
     * right half (mid inclusive) -> trailing, boundary -> next cluster */
    EXPECT_EQ(0u, brd_grid_pixel_to_col(SPANS, SPAN_COUNT, 0.0f, LINE_LEN));
    EXPECT_EQ(1u, brd_grid_pixel_to_col(SPANS, SPAN_COUNT, 5.0f, LINE_LEN));
    EXPECT_EQ(1u, brd_grid_pixel_to_col(SPANS, SPAN_COUNT, 10.0f, LINE_LEN));
    EXPECT_EQ(4u, brd_grid_pixel_to_col(SPANS, SPAN_COUNT, 15.0f, LINE_LEN));
    EXPECT_EQ(4u, brd_grid_pixel_to_col(SPANS, SPAN_COUNT, 20.0f, LINE_LEN));
    EXPECT_EQ(7u, brd_grid_pixel_to_col(SPANS, SPAN_COUNT, 35.0f, LINE_LEN));
    EXPECT_EQ(7u, brd_grid_pixel_to_col(SPANS, SPAN_COUNT, 40.0f, LINE_LEN));
    EXPECT_EQ(8u, brd_grid_pixel_to_col(SPANS, SPAN_COUNT, 55.0f, LINE_LEN));
}

UTEST(grid, pixel_to_col_empty_slice_lands_at_eol)
{
    /* count == 0 means no SPANS, not an empty line: the caller may ask
     * for a cell beyond the map window (goal of a wider neighbor) and
     * the answer must still clamp to the line end */
    EXPECT_EQ(LINE_LEN, brd_grid_pixel_to_col(SPANS, 0, 55.0f, LINE_LEN));
    EXPECT_EQ(0u, brd_grid_pixel_to_col(SPANS, 0, 55.0f, 0));
}

UTEST(grid, col_to_x_trailing_edge)
{
    EXPECT_EQ(0.0f, brd_grid_col_to_x(SPANS, SPAN_COUNT, 0, LINE_LEN));
    EXPECT_EQ(10.0f, brd_grid_col_to_x(SPANS, SPAN_COUNT, 1, LINE_LEN));
    EXPECT_EQ(20.0f, brd_grid_col_to_x(SPANS, SPAN_COUNT, 4, LINE_LEN));
    EXPECT_EQ(40.0f, brd_grid_col_to_x(SPANS, SPAN_COUNT, 7, LINE_LEN));
    EXPECT_EQ(50.0f, brd_grid_col_to_x(SPANS, SPAN_COUNT, 8, LINE_LEN));
}

UTEST(grid, pixel_col_symmetry)
{
    const uint32_t bounds[] = { 0, 1, 4, 7, 8 };
    for (size_t i = 0; i < sizeof(bounds) / sizeof(bounds[0]); i++) {
        float x = brd_grid_col_to_x(SPANS, SPAN_COUNT, bounds[i], LINE_LEN);
        uint32_t col = brd_grid_pixel_to_col(SPANS, SPAN_COUNT, x, LINE_LEN);
        ASSERT_EQ(bounds[i], col);
    }
}

UTEST(grid, col_step_walks_clusters)
{
    uint32_t col = 0;
    for (int i = 0; i < 5; i++)
        col = brd_grid_col_step(SPANS, SPAN_COUNT, LINE_LEN, col, +1);
    ASSERT_EQ(LINE_LEN, col);
    for (int i = 0; i < 5; i++)
        col = brd_grid_col_step(SPANS, SPAN_COUNT, LINE_LEN, col, -1);
    ASSERT_EQ(0u, col);
    ASSERT_EQ(1u, brd_grid_col_step(SPANS, SPAN_COUNT, LINE_LEN, 0, +1));
    ASSERT_EQ(4u, brd_grid_col_step(SPANS, SPAN_COUNT, LINE_LEN, 1, +1));
    ASSERT_EQ(0u, brd_grid_col_step(SPANS, SPAN_COUNT, LINE_LEN, 0, -1));
}

/* ── the 2.3 MB single-line asset ───────────────────────────────────── */

static uint8_t *read_file(const char *path, size_t *out_len)
{
    static const char *tries[] = {
        "assets/", "../assets/", "../../assets/", "../../../assets/"
    };
    for (size_t i = 0; i < sizeof(tries) / sizeof(tries[0]); i++) {
        char full[512];
        snprintf(full, sizeof(full), "%s%s", tries[i], path);
        FILE *f = fopen(full, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz <= 0) { fclose(f); return NULL; }
        uint8_t *buf = (uint8_t *)malloc((size_t)sz + 2);
        if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
            free(buf); fclose(f); return NULL;
        }
        fclose(f);
        buf[sz] = buf[sz + 1] = 0;
        *out_len = (size_t)sz;
        return buf;
    }
    return NULL;
}

UTEST(grid, sample_minified_asset_windows_and_slices)
{
    size_t len = 0;
    uint8_t *raw = read_file("sample_minified.js", &len);
    if (!raw) {
        printf("sample_minified.js not found, skipping (run from repo/build dir)\n");
        return;
    }
    ASSERT_TRUE(len > 100000u);

    FloPool *pool = flo_pool_create(64, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdFile *file = brd_file_from_mem(raw, len);
    ASSERT_TRUE(file != NULL);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(1, doc->line_count);

    for (uint32_t first = 0; first < 2000000u; first += 250000u) {
        BrdDeriv *d = brd_grid_ensure_map(doc, 0, first, 100);
        ASSERT_TRUE(d != NULL);
        ASSERT_FALSE(d->whole);
        const BrdCmapEntry *lo = &d->clusters[0];
        const BrdCmapEntry *hi = &d->clusters[d->count - 1];
        ASSERT_TRUE(lo->first_cell <= first);
        ASSERT_TRUE(hi->first_cell + hi->cells >= first + 100u);

        uint32_t off = 0, span = 0;
        brd_grid_slice(d, first, 100, 4, &off, &span);
        ASSERT_GT(span, 0u);
        ASSERT_LT(span, 100u + 2u * 4u + 4u);
    }

    uint32_t cells = brd_grid_line_cells(doc, 0);
    BrdLineBytes lb = brd_doc_line_bytes(doc, 0);
    ASSERT_TRUE(cells > 2000000u);

    bool uniform = true;   /* every byte is a 1-cell cluster */
    for (uint32_t i = 0; i < lb.len; i++) {
        if (lb.ptr[i] >= 0x80 || lb.ptr[i] == '\t') { uniform = false; break; }
    }
    if (uniform)
        ASSERT_EQ(lb.len, cells);

    brd_doc_close(doc);
    brd_file_close(file);   /* owns raw */
    flo_pool_destroy(pool);
}

UTEST_F(GridFixture, end_window_keeps_map_windowed)
{
    static uint8_t buf[9000];
    memset(buf, 'a', sizeof buf);
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(utest_fixture->doc, 0, 0, buf,
                         (uint32_t)sizeof buf, &ei, &nr, &nc);

    /* end window: the scan skips the prefix, so the map must not pose
     * as whole */
    BrdDeriv *d = brd_grid_ensure_map(utest_fixture->doc, 0, 8800, 100);
    ASSERT_TRUE(d != NULL);
    ASSERT_FALSE(d->whole);
    ASSERT_GT(d->clusters[0].first_cell, 0u);

    /* scroll back to the head: must rebuild and slice real bytes */
    d = brd_grid_ensure_map(utest_fixture->doc, 0, 0, 100);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(0u, d->clusters[0].first_cell);
    uint32_t off = 0, span = 0;
    brd_grid_slice(d, 0, 100, 4, &off, &span);
    ASSERT_EQ(0u, off);
    ASSERT_GT(span, 0u);
}

UTEST_F(GridFixture, tab_cjk_line_map_complete)
{
    /* the exact sample_lang_jp-style line: tabs, ASCII, CJK, ASCII tail */
    static const char line[] =
        "\t\td[\"yes for all\"]\t\t\t= \"\xE3\x81\x99\xE3\x81\xB9\xE3\x81"
        "\xA6\xE3\x81\xAE\xE9\xAD\x9A\xE3\x81\xAB\xE5\xAF\xBE\xE3\x81\x97"
        "\xE3\x81\xA6\xE9\x81\xA9\xE7\x94\xA8<br>{0}\";";
    uint32_t len = (uint32_t)strlen(line);
    ASSERT_EQ(66u, len);
    insert_line(utest_fixture->doc, line);

    BrdDeriv *d = brd_grid_ensure_map_whole(utest_fixture->doc, 0);
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(d->whole);

    /* walk the byte range and count clusters the map must contain */
    uint32_t off = 0, cell = 0, n = 0;
    BrdCluster c;
    while (brd_cluster_next((const uint8_t *)line, len, off, BRD_TAB_SIZE,
                            cell, &c)) {
        ASSERT_LT(n, d->count);
        ASSERT_EQ(off, d->clusters[n].byte_off);
        ASSERT_EQ(cell, d->clusters[n].first_cell);
        ASSERT_EQ(c.cells, d->clusters[n].cells);
        off += c.byte_len;
        cell += c.cells;
        n++;
    }
    ASSERT_EQ(n, d->count);          /* map misses nothing */
    ASSERT_EQ(44u, d->count);        /* 2+16+3+3+11+9 clusters */
    ASSERT_EQ(70u, cell);            /* 8+16+12+3+22+9 cells  */
    ASSERT_EQ(len, off);
}

/* ── landmarks: seeding long-line window rebuilds (M3) ──────────────── */

UTEST_F(GridFixture, LandmarksSeedLongLineJumps)
{
    FloPool *pool = utest_fixture->pool;

    const uint32_t cells = 200000;              /* 200 KB of 'a' */
    uint32_t len = cells + 3;                   /* 'x' + a^n + 'y' */
    uint8_t *raw = (uint8_t *)malloc(len + 2);
    raw[0] = 'x';
    memset(raw + 1, 'a', cells);
    raw[len - 2] = 'y';
    raw[len - 1] = 0;
    raw[len] = 0;
    BrdFile *file = brd_file_from_mem(raw, len);
    ASSERT_TRUE(file != NULL);
    BrdDoc *fdoc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(fdoc != NULL);

    BrdDeriv *d = brd_grid_ensure_map(fdoc, 0, 150000, 100);
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(d->mark_count >= 2);            /* milestones were recorded */

    d = brd_grid_ensure_map(fdoc, 0, 1000, 100);
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(d->clusters[0].first_cell <= 1000u);
    uint32_t off, sl;
    brd_grid_slice(d, 1000u, 100u, 4u, &off, &sl);
    ASSERT_TRUE(sl > 0);

    d = brd_grid_ensure_map(fdoc, 0, 199000, 100);
    ASSERT_TRUE(d != NULL);
    /* the jump is served by a landmark: coverage starts before 199900 */
    ASSERT_TRUE(d->clusters[0].first_cell <= 199000u);
    brd_grid_slice(d, 199000u, 100u, 4u, &off, &sl);
    ASSERT_TRUE(sl > 0);
    const uint32_t last = d->clusters[d->count - 1].first_cell
                        + d->clusters[d->count - 1].cells;
    ASSERT_TRUE(last >= 199100u + 4u);          /* margin included */

    brd_doc_close(fdoc);
    brd_file_close(file);
}

UTEST_MAIN();