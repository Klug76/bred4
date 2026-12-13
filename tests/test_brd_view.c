/*
 * tests/test_brd_view.c — selection snapshot state (M3).
 */

#include "utest.h"
#include "core/brd_alloc.h"
#include "core/brd_view.h"
#include "core/flo_pool.h"
#include "core/brd_grid.h"
#include "test_vmem.h"
#include <string.h>
#include <stdlib.h>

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

/* ── brd_view_apply_edit: sibling-pane caret/selection correction ──── */

UTEST(BrdView, ApplyEditSingleLineShifts)
{
    static const BrdEditInfo ei = { .row = 3, .col = 10, .delta_rows = 0,
                                    .delta_cols = 5 };

    BrdView v;
    memset(&v, 0, sizeof v);
    v.caret_row = 2; v.caret_col = 0;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)0, v.caret_col);

    v.caret_row = 3; v.caret_col = 20;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)3, v.caret_row); ASSERT_EQ((int64_t)25, v.caret_col);

    v.caret_row = 3; v.caret_col = 4;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)4, v.caret_col);

    v.caret_row = 3; v.caret_col = 10;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)10, v.caret_col);
}

UTEST(BrdView, ApplyEditBackspaceClampsIntoEditPoint)
{
    static const BrdEditInfo ei = { .row = 3, .col = 5, .delta_rows = 0,
                                    .delta_cols = -4 };

    BrdView v;
    memset(&v, 0, sizeof v);
    v.caret_row = 3;
    v.caret_col = 9;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)5, v.caret_col);

    v.caret_col = 7;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)5, v.caret_col);

    v.caret_col = 4;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)4, v.caret_col);
}

UTEST(BrdView, ApplyEditSplitAndMerge)
{
    BrdView v;
    memset(&v, 0, sizeof v);

    static const BrdEditInfo split = { .row = 1, .col = 8, .delta_rows = 1,
                                       .split_col = 8 };
    v.caret_row = 1; v.caret_col = 5;
    brd_view_apply_edit(&v, &split);
    ASSERT_EQ((int64_t)1, v.caret_row); ASSERT_EQ((int64_t)5, v.caret_col);

    v.caret_row = 1; v.caret_col = 8;
    brd_view_apply_edit(&v, &split);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)0, v.caret_col);

    v.caret_row = 1; v.caret_col = 20;
    brd_view_apply_edit(&v, &split);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)12, v.caret_col);

    v.caret_row = 4; v.caret_col = 2;
    brd_view_apply_edit(&v, &split);
    ASSERT_EQ((int64_t)5, v.caret_row); ASSERT_EQ((int64_t)2, v.caret_col);

    static const BrdEditInfo merge = { .row = 4, .col = 12, .delta_rows = -1,
                                       .split_col = 12 };
    v.caret_row = 5; v.caret_col = 0;
    brd_view_apply_edit(&v, &merge);
    ASSERT_EQ((int64_t)4, v.caret_row); ASSERT_EQ((int64_t)12, v.caret_col);

    v.caret_row = 5; v.caret_col = 3;
    brd_view_apply_edit(&v, &merge);
    ASSERT_EQ((int64_t)4, v.caret_row); ASSERT_EQ((int64_t)15, v.caret_col);

    v.caret_row = 9; v.caret_col = 1;
    brd_view_apply_edit(&v, &merge);
    ASSERT_EQ((int64_t)8, v.caret_row); ASSERT_EQ((int64_t)1, v.caret_col);
}

UTEST(BrdView, ApplyEditRangeDelete)
{
    static const BrdEditInfo ei = { .row = 2, .col = 10, .delta_rows = -3,
                                    .split_col = 4, .is_range = true };

    BrdView v;
    memset(&v, 0, sizeof v);

    v.caret_row = 0; v.caret_col = 0;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)0, v.caret_row); ASSERT_EQ((int64_t)0, v.caret_col);

    v.caret_row = 2; v.caret_col = 10;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    v.caret_row = 2; v.caret_col = 12;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    v.caret_row = 3; v.caret_col = 0;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    v.caret_row = 5; v.caret_col = 3;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    v.caret_row = 5; v.caret_col = 4;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    v.caret_row = 5; v.caret_col = 9;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)15, v.caret_col);

    v.caret_row = 7; v.caret_col = 0;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)4, v.caret_row); ASSERT_EQ((int64_t)0, v.caret_col);
}

UTEST(BrdView, ApplyEditRangeDeleteSingleLine)
{
    static const BrdEditInfo ei = { .row = 3, .col = 10, .delta_rows = 0,
                                    .delta_cols = -5, .split_col = 15,
                                    .is_range = true };

    BrdView v;
    memset(&v, 0, sizeof v);
    v.caret_row = 3; v.caret_col = 20;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)3, v.caret_row); ASSERT_EQ((int64_t)15, v.caret_col);

    v.caret_row = 3; v.caret_col = 12;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)3, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    v.caret_row = 4; v.caret_col = 0;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)4, v.caret_row);
}

/* Real byte lengths in range_* must never leak into the caret
 * arithmetic: brd_view reads only the delta_cols sign, so a zero-row
 * range with known lengths applies exactly like the sign-only record. */
UTEST(BrdView, ApplyEditRangeWithKnownLengths)
{
    static const BrdEditInfo del = { .row = 3, .col = 10, .delta_rows = 0,
                                     .delta_cols = -1, .split_col = 15,
                                     .is_range = true,
                                     .range_len_known = true,
                                     .range_old_len = 5,
                                     .range_new_len = 0 };
    static const BrdEditInfo ins = { .row = 3, .col = 10, .delta_rows = 0,
                                     .delta_cols = 1, .split_col = 15,
                                     .is_range = true,
                                     .range_len_known = true,
                                     .range_old_len = 0,
                                     .range_new_len = 5 };

    BrdView v;
    memset(&v, 0, sizeof v);
    v.caret_row = 3; v.caret_col = 20;
    brd_view_apply_edit(&v, &del);
    ASSERT_EQ((int64_t)3, v.caret_row); ASSERT_EQ((int64_t)15, v.caret_col);

    v.caret_row = 3; v.caret_col = 12;
    brd_view_apply_edit(&v, &del);
    ASSERT_EQ((int64_t)3, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    v.caret_row = 3; v.caret_col = 20;
    brd_view_apply_edit(&v, &ins);
    ASSERT_EQ((int64_t)3, v.caret_row); ASSERT_EQ((int64_t)25, v.caret_col);
}

UTEST(BrdView, ApplyEditRangeInsert)
{
    static const BrdEditInfo ei = { .row = 2, .col = 10, .delta_rows = 3,
                                    .split_col = 7, .is_range = true };
    BrdView v;
    memset(&v, 0, sizeof v);

    v.caret_row = 1; v.caret_col = 0;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)1, v.caret_row); ASSERT_EQ((int64_t)0, v.caret_col);

    v.caret_row = 2; v.caret_col = 5;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)5, v.caret_col);

    v.caret_row = 2; v.caret_col = 10;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)5, v.caret_row); ASSERT_EQ((int64_t)7, v.caret_col);

    v.caret_row = 2; v.caret_col = 20;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)5, v.caret_row); ASSERT_EQ((int64_t)17, v.caret_col);

    v.caret_row = 3; v.caret_col = 0;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)6, v.caret_row); ASSERT_EQ((int64_t)0, v.caret_col);

    v.caret_row = 9; v.caret_col = 4;
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)12, v.caret_row); ASSERT_EQ((int64_t)4, v.caret_col);
}

UTEST(BrdView, ApplyEditAteCaretSurvivesUndoOnRangeEdge)
{
    BrdView v;
    memset(&v, 0, sizeof v);
    v.caret_row = 3; v.caret_col = 0;

    static const BrdEditInfo del = { .row = 2, .col = 10, .delta_rows = -3,
                                     .split_col = 4, .is_range = true };
    brd_view_apply_edit(&v, &del);
    ASSERT_EQ((int64_t)2, v.caret_row); ASSERT_EQ((int64_t)10, v.caret_col);

    /* undo re-inserts the range; the collapsed caret rides to the far
     * edge — known v1 limitation, the position stays consistent anyway */
    static const BrdEditInfo ins = { .row = 2, .col = 10, .delta_rows = 3,
                                     .split_col = 4, .is_range = true };
    brd_view_apply_edit(&v, &ins);
    ASSERT_EQ((int64_t)5, v.caret_row); ASSERT_EQ((int64_t)4, v.caret_col);
}

UTEST(BrdView, ApplyEditStreamSelection)
{
    static const BrdEditInfo del = { .row = 2, .col = 10, .delta_rows = -3,
                                     .split_col = 4, .is_range = true };
    static const BrdEditInfo ins = { .row = 3, .col = 5, .delta_rows = 0,
                                     .delta_cols = 4 };

    BrdView v;

    memset(&v, 0, sizeof v);
    brd_view_set_stream(&v, 3, 0, 4, 7);
    brd_view_apply_edit(&v, &del);
    ASSERT_FALSE(v.has_selection);

    memset(&v, 0, sizeof v);
    brd_view_set_stream(&v, 1, 2, 3, 5);
    brd_view_apply_edit(&v, &del);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ((int64_t)1, v.sel_row0); ASSERT_EQ((int64_t)2, v.sel_col0);
    ASSERT_EQ((int64_t)2, v.sel_row1); ASSERT_EQ((int64_t)10, v.sel_col1);

    memset(&v, 0, sizeof v);
    brd_view_set_stream(&v, 6, 0, 7, 9);
    brd_view_apply_edit(&v, &del);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ((int64_t)3, v.sel_row0); ASSERT_EQ((int64_t)0, v.sel_col0);
    ASSERT_EQ((int64_t)4, v.sel_row1); ASSERT_EQ((int64_t)9, v.sel_col1);

    memset(&v, 0, sizeof v);
    brd_view_set_stream(&v, 3, 0, 3, 10);
    brd_view_apply_edit(&v, &ins);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ((int64_t)0, v.sel_col0); ASSERT_EQ((int64_t)14, v.sel_col1);

    static const BrdEditInfo bs = { .row = 3, .col = 5, .delta_rows = 0,
                                    .delta_cols = -4 };
    memset(&v, 0, sizeof v);
    brd_view_set_stream(&v, 3, 5, 3, 6);
    brd_view_apply_edit(&v, &bs);
    ASSERT_FALSE(v.has_selection);
}

UTEST(BrdView, ApplyEditDropsBlockSelection)
{
    static const BrdEditInfo ins = { .row = 1, .col = 0, .delta_rows = 1,
                                     .split_col = 0 };

    BrdView v;
    memset(&v, 0, sizeof v);
    brd_view_set_block(&v, 1, 2, 4, 9);
    v.caret_row = 2; v.caret_col = 6; v.caret_cell = 6;

    brd_view_apply_edit(&v, &ins);
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(BRD_SEL_NONE, (int)v.sel_mode);
    ASSERT_EQ((int64_t)-1, v.caret_cell);
}

UTEST(BrdView, ShiftRowsMovesCaretAndSelection)
{
    BrdView v;
    memset(&v, 0, sizeof v);
    brd_view_set_stream(&v, 0, 1, 2, 4);
    v.caret_row = 2; v.caret_col = 4; v.caret_cell = 9;

    int8_t d[3] = { +1, 0, -2 };
    brd_view_shift_rows(&v, 0, 2, d);
    ASSERT_EQ((int64_t)2, v.sel_col0);
    ASSERT_EQ((int64_t)2, v.sel_col1);
    ASSERT_EQ((int64_t)2, v.caret_col);
    ASSERT_EQ((int64_t)-1, v.caret_cell);

    int8_t neg[1] = { -5 };
    v.caret_row = 0; v.caret_col = 3;
    brd_view_shift_rows(&v, 0, 0, neg);
    ASSERT_EQ((int64_t)0, v.caret_col);
}

UTEST(BrdView, ApplyEditLinePrefixShiftsPerRow)
{
    BrdView v;
    memset(&v, 0, sizeof v);
    brd_view_set_stream(&v, 0, 2, 2, 5);
    v.caret_row = 2; v.caret_col = 5;

    int8_t d[3] = { +1, 0, -2 };
    BrdEditInfo ei = { .row = 0, .delta_rows = 2,
                       .is_line_prefix = true, .line_deltas = d };
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)3, v.sel_col0);
    ASSERT_EQ((int64_t)3, v.sel_col1);
    ASSERT_EQ((int64_t)3, v.caret_col);

    memset(&v, 0, sizeof v);
    v.caret_row = 1; v.caret_col = 0;
    BrdEditInfo uniform = { .row = 0, .delta_rows = 1,
                            .delta_cols = 1, .is_line_prefix = true };
    brd_view_apply_edit(&v, &uniform);
    ASSERT_EQ((int64_t)1, v.caret_col);
}

UTEST(BrdView, ApplyEditPointMatchesView)
{
    BrdView v;
    memset(&v, 0, sizeof v);
    int32_t r, c;

    static const BrdEditInfo ins = { .row = 1, .col = 2, .delta_rows = 0,
                                     .delta_cols = 2 };
    r = 1; c = 3;
    brd_view_apply_edit_point(&v, &ins, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(5, c);
    r = 1; c = 2;
    brd_view_apply_edit_point(&v, &ins, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(2, c);
    r = 1; c = 1;
    brd_view_apply_edit_point(&v, &ins, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(1, c);

    static const BrdEditInfo merge = { .row = 1, .col = 0, .delta_rows = -1,
                                       .split_col = 2 };
    r = 2; c = 3;
    brd_view_apply_edit_point(&v, &merge, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(5, c);
    r = 3; c = 0;
    brd_view_apply_edit_point(&v, &merge, &r, &c);
    ASSERT_EQ(2, r); ASSERT_EQ(0, c);
    r = 1; c = 4;
    brd_view_apply_edit_point(&v, &merge, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(4, c);

    static const BrdEditInfo rng = { .row = 1, .col = 2, .delta_rows = -1,
                                     .split_col = 4, .is_range = true };
    r = 2; c = 3;
    brd_view_apply_edit_point(&v, &rng, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(2, c);
    r = 2; c = 5;
    brd_view_apply_edit_point(&v, &rng, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(3, c);
    r = 1; c = 1;
    brd_view_apply_edit_point(&v, &rng, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(1, c);
    r = 3; c = 0;
    brd_view_apply_edit_point(&v, &rng, &r, &c);
    ASSERT_EQ(2, r); ASSERT_EQ(0, c);

    int8_t d[3] = { +1, 0, -2 };
    BrdEditInfo pre = { .row = 0, .delta_rows = 2,
                        .is_line_prefix = true, .line_deltas = d };
    r = 0; c = 2;
    brd_view_apply_edit_point(&v, &pre, &r, &c);
    ASSERT_EQ(0, r); ASSERT_EQ(3, c);
    r = 1; c = 2;
    brd_view_apply_edit_point(&v, &pre, &r, &c);
    ASSERT_EQ(1, r); ASSERT_EQ(2, c);
    r = 2; c = 2;
    brd_view_apply_edit_point(&v, &pre, &r, &c);
    ASSERT_EQ(2, r); ASSERT_EQ(0, c);
}

/* ── virtual caret (E3): the offset survives sibling edits ─────────── */

static BrdDoc *view_doc_new(FloPool **pool_out, BrdFile **file_out,
                            const char *text)
{
    size_t n = strlen(text);
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    if (!buf) return NULL;
    memcpy(buf, text, n);
    buf[n] = 0;
    buf[n + 1] = 0;
    *pool_out = flo_pool_create(4, test_vmem_ops());
    if (!*pool_out) { free(buf); return NULL; }
    *file_out = brd_file_from_mem(buf, (uint32_t)n);
    if (!*file_out) return NULL;
    BrdDoc *doc = brd_doc_from_file(*file_out, *pool_out);
    if (doc) brd_cells_recompute_max(doc);
    return doc;
}

static void view_doc_free(BrdDoc *doc, FloPool *pool, BrdFile *file)
{
    if (doc) brd_doc_close(doc);
    if (file) brd_file_close(file);
    if (pool) flo_pool_destroy(pool);
}

UTEST(BrdView, ApplyEditKeepsVirtualCaretOffset)
{
    FloPool *pool = NULL;
    BrdFile *file = NULL;
    BrdDoc *doc = view_doc_new(&pool, &file, "ab\ncd");
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(2u, brd_grid_line_cells(doc, 0));

    BrdView v;
    memset(&v, 0, sizeof v);
    v.doc = doc;
    v.vspace = true;
    v.caret_row = 0;
    v.caret_col = 2;
    v.caret_cell = 5;
    v.caret_voff = 3;

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"X", 1,
                                     &ei, &nr, &nc));
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)0, v.caret_row);
    ASSERT_EQ((int64_t)3, v.caret_col);     /* "Xab" */
    ASSERT_EQ((int64_t)6, v.caret_cell);    /* 3 cells + offset 3 */
    ASSERT_EQ((int64_t)3, v.caret_voff);

    BrdEditInfo other;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 1, 2, (const uint8_t *)"Z", 1,
                                     &other, &nr, &nc));
    brd_view_apply_edit(&v, &other);
    ASSERT_EQ((int64_t)0, v.caret_row);
    ASSERT_EQ((int64_t)3, v.caret_col);
    ASSERT_EQ((int64_t)6, v.caret_cell);
    ASSERT_EQ((int64_t)3, v.caret_voff);

    /* the offset is a pane policy: without vspace a mapped caret is byte-only */
    v.vspace = false;
    brd_view_apply_edit(&v, &other);
    ASSERT_EQ((int64_t)-1, v.caret_cell);
    ASSERT_EQ((int64_t)0, v.caret_voff);

    /* wrap clears it too: virtual space is unavailable under wrap */
    v.vspace = true;
    v.caret_cell = 5;
    v.caret_voff = 3;
    v.wrap = true;
    brd_view_apply_edit(&v, &other);
    ASSERT_EQ((int64_t)-1, v.caret_cell);
    ASSERT_EQ((int64_t)0, v.caret_voff);

    view_doc_free(doc, pool, file);
}

UTEST(BrdView, ApplyEditBlockIgnoresStaleVirtualOffset)
{
    FloPool *pool = NULL;
    BrdFile *file = NULL;
    BrdDoc *doc = view_doc_new(&pool, &file, "abcd");
    ASSERT_TRUE(doc != NULL);

    BrdView v;
    memset(&v, 0, sizeof v);
    v.doc = doc;
    v.vspace = true;
    v.sel_mode = BRD_SEL_BLOCK;
    v.caret_row = 0;
    v.caret_col = 2;
    v.caret_cell = 6;
    v.caret_voff = 4;                 /* stale from a virtual stream caret */

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"X", 1,
                                     &ei, &nr, &nc));
    brd_view_apply_edit(&v, &ei);
    ASSERT_EQ((int64_t)0, v.caret_row);
    ASSERT_EQ((int64_t)3, v.caret_col);    /* mapped, not forced to EOL */
    ASSERT_EQ((int64_t)-1, v.caret_cell);
    ASSERT_EQ((int64_t)0, v.caret_voff);
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(BRD_SEL_NONE, (int)v.sel_mode);

    view_doc_free(doc, pool, file);
}

UTEST(BrdView, EditInfoValidator)
{
    uint8_t payload[32] = { 0 };

    BrdEditInfo single = { .row = 1, .col = 2, .delta_cols = 3 };
    ASSERT_TRUE(brd_edit_info_valid(&single));

    BrdEditInfo range = { .row = 1, .col = 2, .delta_rows = -1,
                          .split_col = 4, .is_range = true };
    ASSERT_TRUE(brd_edit_info_valid(&range));

    BrdEditInfo series = { .row = 0, .col = 0, .is_series = true,
                           .series = payload, .series_count = 1 };
    ASSERT_TRUE(brd_edit_info_valid(&series));

    BrdEditInfo block = { .row = 0, .col = 0, .is_block = true,
                          .block_runs = payload, .block_run_count = 1 };
    ASSERT_TRUE(brd_edit_info_valid(&block));

    BrdEditInfo prefix = { .row = 0, .delta_rows = 2,
                           .is_line_prefix = true };
    ASSERT_TRUE(brd_edit_info_valid(&prefix));

    BrdEditInfo two_kinds = { .is_series = true, .series = payload,
                              .series_count = 1, .is_block = true,
                              .block_runs = payload, .block_run_count = 1 };
    ASSERT_FALSE(brd_edit_info_valid(&two_kinds));

    BrdEditInfo missing_series = { .is_series = true, .series_count = 1 };
    ASSERT_FALSE(brd_edit_info_valid(&missing_series));

    BrdEditInfo missing_block = { .is_block = true, .block_run_count = 1 };
    ASSERT_FALSE(brd_edit_info_valid(&missing_block));

    BrdEditInfo a = { 0 }, b = { 0 };
    a.next = &b;
    b.next = &a;
    ASSERT_FALSE(brd_edit_info_valid(&a));
    ASSERT_FALSE(brd_edit_info_valid(NULL));
}

UTEST(BrdView, EditInfoKinds)
{
    uint8_t payload[32] = { 0 };
    int8_t deltas[2] = { 1, -1 };

    BrdEditInfo single = brd_ei_single(1, 2, 0, 3, 0);
    ASSERT_TRUE(single.kind == BRD_EI_SINGLE);
    ASSERT_FALSE(single.is_range || single.is_line_prefix
                 || single.is_series || single.is_block);
    ASSERT_TRUE(brd_edit_info_valid(&single));

    BrdEditInfo single_len = brd_ei_single_len(1, 2, 0, -1, 0, 3, 2);
    ASSERT_TRUE(single_len.range_len_known);
    ASSERT_TRUE(brd_edit_info_valid(&single_len));

    BrdEditInfo range = brd_ei_range(1, 2, 1, 4, true);
    ASSERT_TRUE(range.kind == BRD_EI_RANGE);
    ASSERT_TRUE(range.is_range && range.split_col == 4);
    ASSERT_TRUE(brd_edit_info_valid(&range));

    BrdEditInfo range_len = brd_ei_range_len(0, 1, 0, 4, false, 3, 0);
    ASSERT_TRUE(range_len.range_len_known);
    ASSERT_TRUE(brd_edit_info_valid(&range_len));

    BrdEditInfo prefix = brd_ei_prefix(2, 1, 0, deltas);
    ASSERT_TRUE(prefix.kind == BRD_EI_PREFIX);
    ASSERT_TRUE(prefix.is_line_prefix && prefix.line_deltas == deltas);
    ASSERT_TRUE(brd_edit_info_valid(&prefix));

    BrdEditInfo series = brd_ei_series(0, 0, 1, payload, false);
    ASSERT_TRUE(series.kind == BRD_EI_SERIES);
    ASSERT_TRUE(series.is_series && series.series == payload);
    ASSERT_TRUE(brd_edit_info_valid(&series));

    BrdEditInfo block = brd_ei_block(0, 0, 1, 1, payload, true);
    ASSERT_TRUE(block.kind == BRD_EI_BLOCK);
    ASSERT_TRUE(block.is_block && block.block_undo
                && block.block_runs == payload);
    ASSERT_TRUE(brd_edit_info_valid(&block));

    BrdEditInfo bad_single = brd_ei_single(0, 0, 0, 0, 0);
    bad_single.is_range = true;
    ASSERT_FALSE(brd_edit_info_valid(&bad_single));

    BrdEditInfo bad_range = { .row = 0, .col = 0, .kind = BRD_EI_RANGE };
    ASSERT_FALSE(brd_edit_info_valid(&bad_range));

    BrdEditInfo bad_kind = brd_ei_single(0, 0, 0, 0, 0);
    bad_kind.kind = (BrdEditKind)99;
    ASSERT_FALSE(brd_edit_info_valid(&bad_kind));

    BrdEditInfo len_prefix = brd_ei_prefix(0, 1, 1, NULL);
    len_prefix.range_len_known = true;
    ASSERT_FALSE(brd_edit_info_valid(&len_prefix));

    BrdEditInfo stray_deltas = brd_ei_range(0, 0, 0, 1, true);
    stray_deltas.line_deltas = deltas;
    ASSERT_FALSE(brd_edit_info_valid(&stray_deltas));

    BrdEditInfo legacy = { .row = 0, .col = 0, .is_range = true,
                           .split_col = 1 };
    ASSERT_TRUE(legacy.kind == BRD_EI_LEGACY);
    ASSERT_TRUE(brd_edit_info_valid(&legacy));
}

UTEST(BrdView, EiArenaPinsPoolBackedParts)
{
    uint32_t s[2 * SERIES_QUAD_U32] = {
        2, 0, 3, 1, 4,
        7, 10, 2, 5, 15,
    };
    uint32_t r[2 * (BLOCK_RUN_BYTES / BLOCK_FIELD_BYTES)] = {
        7, 1, 2, 0,
        9, 2, 1, 3,
    };
    int8_t d[3] = { -1, 2, 0 };

    BrdEditInfo se = brd_ei_series(0, 0, 2, (const uint8_t *)s, false);
    BrdEditInfo be = brd_ei_block(7, 0, 0, 2, (const uint8_t *)r, false);
    BrdEditInfo pe = brd_ei_prefix(3, 2, 0, d);

    BrdEiArena a;
    ASSERT_TRUE(brd_ei_arena_init(&a, 2 * SERIES_QUAD_BYTES
                                     + 2 * BLOCK_RUN_BYTES + 3));
    ASSERT_TRUE(brd_ei_arena_pin(&a, &se));
    ASSERT_TRUE(brd_ei_arena_pin(&a, &be));
    ASSERT_TRUE(brd_ei_arena_pin(&a, &pe));
    memset(s, 0xFF, sizeof s);
    memset(r, 0xFF, sizeof r);
    memset(d, 0x7F, sizeof d);

    ASSERT_EQ(7u, brd_edit_series_u32(&se, 1, SERIES_I_ROW));
    ASSERT_EQ(5u, brd_edit_series_u32(&se, 1, SERIES_I_NEW_LEN));
    ASSERT_EQ(9u, brd_edit_block_u32(&be, 1, BLOCK_I_ROW));
    ASSERT_EQ(1u, brd_edit_block_u32(&be, 1, BLOCK_I_NEW_COUNT));
    ASSERT_EQ(-1, (int)pe.line_deltas[0]);
    ASSERT_EQ(2, (int)pe.line_deltas[1]);
    ASSERT_EQ(0, (int)pe.line_deltas[2]);
    brd_ei_arena_free(&a);

    BrdEiArena small;
    ASSERT_TRUE(brd_ei_arena_init(&small, 1));
    BrdEditInfo copy = se;
    ASSERT_FALSE(brd_ei_arena_pin(&small, &copy));
    brd_ei_arena_free(&small);
}

UTEST(BrdView, EiPinOwnsCopyAndReportsOom)
{
    uint32_t s[SERIES_QUAD_U32] = { 1, 2, 3, 4 };
    BrdEditInfo ei = brd_ei_series(1, 2, 1, (const uint8_t *)s, false);
    uint8_t *owned = NULL;
    ASSERT_TRUE(brd_ei_pin(&ei, &owned));
    ASSERT_TRUE(owned != NULL);
    memset(s, 0, sizeof s);
    ASSERT_EQ(3u, brd_edit_series_u32(&ei, 0, SERIES_I_OLD_LEN));
    ASSERT_EQ(4u, brd_edit_series_u32(&ei, 0, SERIES_I_NEW_LEN));
    brd_ei_unpin(owned);

    uint32_t s2[SERIES_QUAD_U32] = { 1, 2, 3, 4 };
    BrdEditInfo ei2 = brd_ei_series(1, 2, 1, (const uint8_t *)s2, false);
    owned = NULL;
    brd_alloc_fail_at(1);
    bool oom_pin = brd_ei_pin(&ei2, &owned);
    brd_alloc_fail_at(0);
    ASSERT_FALSE(oom_pin);
    ASSERT_TRUE(owned == NULL);
}

UTEST_MAIN()