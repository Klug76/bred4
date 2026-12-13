/*
 * tests/test_brd_wrap.c — word-wrap layout: greedy break rules, block
 * sums, visual<->logical mapping, edit realignment and the background
 * refinement pass. Pure core, no renderer.
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_grid.h"
#include "core/brd_wrap.h"
#include "test_vmem.h"
#include <stdlib.h>
#include <string.h>

struct WrapFixture { FloPool *pool; BrdDoc *doc; };

UTEST_F_SETUP(WrapFixture)
{
    utest_fixture->pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
    utest_fixture->doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(utest_fixture->doc != NULL);
}

UTEST_F_TEARDOWN(WrapFixture)
{
    (void)utest_result;
    brd_doc_close(utest_fixture->doc);
    flo_pool_destroy(utest_fixture->pool);
}

static void put_text(BrdDoc *doc, int row, int col, const char *text)
{
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, row, col, (const uint8_t *)text,
                         (uint32_t)strlen(text), &ei, &nr, &nc);
}

static BrdWrap *wrap_for(BrdDoc *doc, uint32_t width)
{
    BrdWrap *w = brd_wrap_create();
    if (!w) return NULL;
    if (!brd_wrap_reset(w, doc->line_count)
        || !brd_wrap_set_width(w, doc->line_count, width)) {
        brd_wrap_destroy(w);
        return NULL;
    }
    return w;
}

static void assert_row(int *utest_result, BrdWrap *w, BrdDoc *doc,
                       int64_t vrow, int line,
                       uint32_t sc, uint32_t ec,
                       uint32_t sb, uint32_t eb)
{
    BrdWrapRow r;
    ASSERT_TRUE(brd_wrap_visual_to_row(w, doc, vrow, &r));
    ASSERT_EQ(line, r.line);
    ASSERT_EQ(sc, r.start_cell);
    ASSERT_EQ(ec, r.end_cell);
    ASSERT_EQ(sb, r.start_byte);
    ASSERT_EQ(eb, r.end_byte);
}

/* Every row of `line` must match a freshly measured wrap state. */
static void assert_matches_fresh(int *utest_result, BrdWrap *w, BrdDoc *doc,
                                 int line, uint32_t width)
{
    BrdWrap *ref = wrap_for(doc, width);
    ASSERT_TRUE(ref != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(ref, doc, line));

    uint32_t want_rows = brd_wrap_line_rows(ref, line);
    ASSERT_EQ(want_rows, brd_wrap_line_rows(w, line));

    uint64_t base_w = brd_wrap_line_first_row(w, line);
    uint64_t base_r = brd_wrap_line_first_row(ref, line);
    for (uint32_t r = 0; r < want_rows; r++) {
        BrdWrapRow a, b;
        ASSERT_TRUE(brd_wrap_visual_to_row(w, doc, (int64_t)(base_w + r), &a));
        ASSERT_TRUE(brd_wrap_visual_to_row(ref, doc, (int64_t)(base_r + r), &b));
        ASSERT_EQ(b.start_cell, a.start_cell);
        ASSERT_EQ(b.end_cell, a.end_cell);
        ASSERT_EQ(b.start_byte, a.start_byte);
        ASSERT_EQ(b.end_byte, a.end_byte);
    }
    brd_wrap_destroy(ref);
}

/* The whole layout — every line's breaks and the row total — must match
 * a fresh measurement of every line. */
static void assert_layout_matches_fresh(int *utest_result, BrdWrap *w,
                                        BrdDoc *doc, uint32_t width)
{
    BrdWrap *ref = wrap_for(doc, width);
    ASSERT_TRUE(ref != NULL);
    for (int i = 0; i < doc->line_count; i++)
        ASSERT_TRUE(brd_wrap_ensure_line(ref, doc, i));

    ASSERT_EQ(doc->line_count, brd_wrap_line_count(w));
    ASSERT_EQ(brd_wrap_total_rows(ref), brd_wrap_total_rows(w));

    for (int i = 0; i < doc->line_count; i++) {
        uint32_t rows = brd_wrap_line_rows(ref, i);
        ASSERT_EQ(rows, brd_wrap_line_rows(w, i));
        uint64_t base_w = brd_wrap_line_first_row(w, i);
        uint64_t base_r = brd_wrap_line_first_row(ref, i);
        for (uint32_t r = 0; r < rows; r++) {
            BrdWrapRow a, b;
            ASSERT_TRUE(brd_wrap_visual_to_row(w, doc,
                                               (int64_t)(base_w + r), &a));
            ASSERT_TRUE(brd_wrap_visual_to_row(ref, doc,
                                               (int64_t)(base_r + r), &b));
            ASSERT_EQ(i, a.line);
            ASSERT_EQ(b.start_cell, a.start_cell);
            ASSERT_EQ(b.end_cell, a.end_cell);
            ASSERT_EQ(b.start_byte, a.start_byte);
            ASSERT_EQ(b.end_byte, a.end_byte);
        }
    }
    brd_wrap_destroy(ref);
}

/* ── basic shapes ──────────────────────────────────────────────────── */

UTEST_F(WrapFixture, empty_line_is_one_row)
{
    BrdWrap *w = wrap_for(utest_fixture->doc, 5);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(w, utest_fixture->doc, 0));
    ASSERT_EQ(1u, brd_wrap_line_rows(w, 0));
    ASSERT_EQ(1u, brd_wrap_total_rows(w));
    assert_row(utest_result, w, utest_fixture->doc, 0, 0, 0, 0, 0, 0);
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, exact_fit_stays_one_row)
{
    put_text(utest_fixture->doc, 0, 0, "abcde");
    BrdWrap *w = wrap_for(utest_fixture->doc, 5);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(w, utest_fixture->doc, 0));
    ASSERT_EQ(1u, brd_wrap_line_rows(w, 0));
    assert_row(utest_result, w, utest_fixture->doc, 0, 0, 0, 5, 0, 5);
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, one_over_splits_at_cluster)
{
    put_text(utest_fixture->doc, 0, 0, "abcdef");
    BrdWrap *w = wrap_for(utest_fixture->doc, 5);
    ASSERT_TRUE(w != NULL);
    ASSERT_EQ(2u, (brd_wrap_ensure_line(w, utest_fixture->doc, 0),
                   brd_wrap_line_rows(w, 0)));
    assert_row(utest_result, w, utest_fixture->doc, 0, 0, 0, 5, 0, 5);
    assert_row(utest_result, w, utest_fixture->doc, 1, 0, 5, 6, 5, 6);
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, breaks_after_space)
{
    put_text(utest_fixture->doc, 0, 0, "hello world");
    BrdWrap *w = wrap_for(utest_fixture->doc, 6);
    ASSERT_TRUE(w != NULL);
    brd_wrap_ensure_line(w, utest_fixture->doc, 0);
    ASSERT_EQ(2u, brd_wrap_line_rows(w, 0));
    /* the space ends the first row */
    assert_row(utest_result, w, utest_fixture->doc, 0, 0, 0, 6, 0, 6);
    assert_row(utest_result, w, utest_fixture->doc, 1, 0, 6, 11, 6, 11);
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, long_word_char_wraps)
{
    put_text(utest_fixture->doc, 0, 0, "abcdefgh");
    BrdWrap *w = wrap_for(utest_fixture->doc, 3);
    ASSERT_TRUE(w != NULL);
    brd_wrap_ensure_line(w, utest_fixture->doc, 0);
    ASSERT_EQ(3u, brd_wrap_line_rows(w, 0));
    assert_row(utest_result, w, utest_fixture->doc, 0, 0, 0, 3, 0, 3);
    assert_row(utest_result, w, utest_fixture->doc, 1, 0, 3, 6, 3, 6);
    assert_row(utest_result, w, utest_fixture->doc, 2, 0, 6, 8, 6, 8);
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, space_run_last_fitting_space_wins)
{
    put_text(utest_fixture->doc, 0, 0, "aa    bb");
    BrdWrap *w = wrap_for(utest_fixture->doc, 4);
    ASSERT_TRUE(w != NULL);
    brd_wrap_ensure_line(w, utest_fixture->doc, 0);
    ASSERT_EQ(2u, brd_wrap_line_rows(w, 0));
    assert_row(utest_result, w, utest_fixture->doc, 0, 0, 0, 4, 0, 4);
    assert_row(utest_result, w, utest_fixture->doc, 1, 0, 4, 8, 4, 8);
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, tab_fits_exactly)
{
    put_text(utest_fixture->doc, 0, 0, "\tab");
    BrdWrap *w = wrap_for(utest_fixture->doc, 4);
    ASSERT_TRUE(w != NULL);
    brd_wrap_ensure_line(w, utest_fixture->doc, 0);
    ASSERT_EQ(2u, brd_wrap_line_rows(w, 0));
    assert_row(utest_result, w, utest_fixture->doc, 0, 0, 0, 4, 0, 1);
    assert_row(utest_result, w, utest_fixture->doc, 1, 0, 4, 6, 1, 3);
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, tab_wider_than_width_gets_its_own_row)
{
    put_text(utest_fixture->doc, 0, 0, "\tab");
    BrdWrap *w = wrap_for(utest_fixture->doc, 2);
    ASSERT_TRUE(w != NULL);
    brd_wrap_ensure_line(w, utest_fixture->doc, 0);
    ASSERT_EQ(2u, brd_wrap_line_rows(w, 0));
    assert_row(utest_result, w, utest_fixture->doc, 0, 0, 0, 4, 0, 1);
    assert_row(utest_result, w, utest_fixture->doc, 1, 0, 4, 6, 1, 3);
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, wide_cluster_wider_than_width)
{
    /* CJK (2 cells) at width 1: each cluster gets its own row */
    static const char text[] = "\xE4\xBD\xA0" "a";
    put_text(utest_fixture->doc, 0, 0, text);
    BrdWrap *w = wrap_for(utest_fixture->doc, 1);
    ASSERT_TRUE(w != NULL);
    brd_wrap_ensure_line(w, utest_fixture->doc, 0);
    ASSERT_EQ(2u, brd_wrap_line_rows(w, 0));
    assert_row(utest_result, w, utest_fixture->doc, 0, 0, 0, 2, 0, 3);
    assert_row(utest_result, w, utest_fixture->doc, 1, 0, 2, 3, 3, 4);
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, escape_is_one_cell)
{
    static const char text[] = "\xED\xB0\x80" "a";
    put_text(utest_fixture->doc, 0, 0, text);
    BrdWrap *w = wrap_for(utest_fixture->doc, 1);
    ASSERT_TRUE(w != NULL);
    brd_wrap_ensure_line(w, utest_fixture->doc, 0);
    ASSERT_EQ(2u, brd_wrap_line_rows(w, 0));
    assert_row(utest_result, w, utest_fixture->doc, 0, 0, 0, 1, 0, 3);
    assert_row(utest_result, w, utest_fixture->doc, 1, 0, 1, 2, 3, 4);
    brd_wrap_destroy(w);
}

/* ── mapping and affinity ──────────────────────────────────────────── */

UTEST_F(WrapFixture, mapping_roundtrip_and_affinity)
{
    put_text(utest_fixture->doc, 0, 0, "abcdef");
    BrdWrap *w = wrap_for(utest_fixture->doc, 3);
    ASSERT_TRUE(w != NULL);

    ASSERT_EQ(1u, brd_wrap_row_of_cell(w, utest_fixture->doc, 0, 4,
                                      BRD_WRAP_AFFINITY_START));
    /* a cell exactly on the break belongs to the row above when the
     * affinity says "the wrap point is my end" */
    ASSERT_EQ(0u, brd_wrap_row_of_cell(w, utest_fixture->doc, 0, 3,
                                      BRD_WRAP_AFFINITY_END));
    ASSERT_EQ(1u, brd_wrap_row_of_cell(w, utest_fixture->doc, 0, 3,
                                      BRD_WRAP_AFFINITY_START));
    ASSERT_EQ(1u, brd_wrap_row_of_cell(w, utest_fixture->doc, 0, 6,
                                      BRD_WRAP_AFFINITY_END));

    ASSERT_EQ(1u, brd_wrap_cell_to_visual(w, utest_fixture->doc, 0, 3,
                                          BRD_WRAP_AFFINITY_START));
    ASSERT_EQ(0u, brd_wrap_cell_to_visual(w, utest_fixture->doc, 0, 3,
                                          BRD_WRAP_AFFINITY_END));

    BrdWrapRow r;
    ASSERT_TRUE(brd_wrap_visual_to_row(w, utest_fixture->doc, 1, &r));
    ASSERT_EQ(1u, r.row);
    ASSERT_EQ(1u, brd_wrap_row_of_cell(w, utest_fixture->doc, 0,
                                      r.start_cell,
                                      BRD_WRAP_AFFINITY_START));
    brd_wrap_destroy(w);
}

/* ── estimates and the background pass ─────────────────────────────── */

UTEST_F(WrapFixture, estimates_converge_with_scan)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    for (int i = 0; i < 600; i++) {
        put_text(doc, i, 0, "abcde");
        if (i + 1 < 600) brd_doc_enter(doc, i, 5, &ei, &nr, &nc);
    }
    ASSERT_EQ(600, doc->line_count);

    BrdWrap *w = wrap_for(doc, 3);
    ASSERT_TRUE(w != NULL);
    ASSERT_EQ(600u, (uint32_t)brd_wrap_total_rows(w));   /* all estimates */
    ASSERT_FALSE(brd_wrap_line_exact(w, 0));

    bool done = false;
    ASSERT_TRUE(brd_wrap_scan_step(w, doc, 256, 0, &done));
    ASSERT_FALSE(done);
    ASSERT_TRUE(brd_wrap_line_exact(w, 0));
    ASSERT_TRUE(brd_wrap_line_exact(w, 255));
    ASSERT_FALSE(brd_wrap_line_exact(w, 256));

    ASSERT_TRUE(brd_wrap_scan_step(w, doc, 256, 0, &done));
    ASSERT_TRUE(brd_wrap_scan_step(w, doc, 256, 0, &done));
    ASSERT_TRUE(done);
    /* "abcde" at width 3 -> 2 rows each */
    ASSERT_EQ(1200u, (uint32_t)brd_wrap_total_rows(w));
    brd_wrap_destroy(w);
}

/* A cluster quantum bounds the work of one scan step: a megabyte line is
 * measured across many steps and lands on the same breaks as one full
 * synchronous measure. */
UTEST_F(WrapFixture, scan_step_respects_cluster_budget)
{
    BrdDoc *doc = utest_fixture->doc;
    static char text[60001];
    memset(text, 'a', sizeof text - 1);
    put_text(doc, 0, 0, text);

    BrdWrap *w = wrap_for(doc, 40);
    ASSERT_TRUE(w != NULL);
    ASSERT_FALSE(brd_wrap_line_exact(w, 0));

    uint32_t steps = 0;
    bool done = false;
    while (!done) {
        BrdWrapWalkStats before, after;
        brd_wrap_debug_walk_stats(&before);
        ASSERT_TRUE(brd_wrap_scan_step(w, doc, 64, 1000, &done));
        brd_wrap_debug_walk_stats(&after);
        ASSERT_TRUE(after.walk_clusters - before.walk_clusters <= 1000);
        steps++;
        ASSERT_TRUE(steps < 1000);
    }
    ASSERT_TRUE(steps > 10);              /* one step cannot do it all */
    ASSERT_TRUE(brd_wrap_line_exact(w, 0));
    assert_layout_matches_fresh(utest_result, w, doc, 40);
    brd_wrap_destroy(w);
}

/* A single-row line has no breaks to store: a fresh measure installs NULL,
 * and an edit must keep that canonical form. A two-point list per edited
 * line used to grow the budgeted bytes with the document size. */
UTEST_F(WrapFixture, single_row_edits_allocate_no_breaks)
{
    BrdDoc *doc = utest_fixture->doc;
    enum { LINES = 400 };
    BrdEditInfo ei;
    int nr, nc;
    for (int i = 0; i < LINES; i++) {
        put_text(doc, i, 0, "abc");
        if (i + 1 < LINES) brd_doc_enter(doc, i, 3, &ei, &nr, &nc);
    }
    ASSERT_EQ(LINES, doc->line_count);

    BrdWrap *w = wrap_for(doc, 40);
    ASSERT_TRUE(w != NULL);
    for (int i = 0; i < LINES; i++)
        ASSERT_TRUE(brd_wrap_ensure_line(w, doc, i));
    uint64_t base = brd_wrap_bytes(w);   /* the scratch walk buffer only */
    ASSERT_TRUE(base <= 1024u);

    for (int i = 0; i < LINES; i++) {
        put_text(doc, i, 3, "d");
        brd_wrap_line_edited(w, doc, i, 3, 3, 0, 1);
        ASSERT_TRUE(brd_wrap_line_exact(w, i));
        ASSERT_EQ(1u, brd_wrap_line_rows(w, i));
    }
    ASSERT_TRUE(brd_wrap_bytes(w) <= base + 64u);

    for (int i = 0; i < LINES; i++) {
        uint32_t col = 0;
        /* no break list: the single-row fallback answers, as it does for
         * a freshly measured line */
        ASSERT_FALSE(brd_wrap_byte_cell(w, doc, i, 2, &col));
        ASSERT_FALSE(brd_wrap_cell_col(w, doc, i, 2, &col));
    }
    brd_wrap_destroy(w);
}

/* ── byte budget ───────────────────────────────────────────────────── */

#define BUDGET_LINE_BYTES 8000u
#define BUDGET_LINES      30
#define BUDGET_ROWS       400u   /* BUDGET_LINE_BYTES at width 20 */

/* Each line needs ~3.2 KB of break points at width 20, so the whole
 * layout is ~97 KB: above the 64 KiB budget this test installs below
 * (the production default is 64 MiB). */
static void fill_wrapped_lines(BrdDoc *doc, int lines)
{
    static char text[BUDGET_LINE_BYTES + 1];
    memset(text, 'a', BUDGET_LINE_BYTES);
    text[BUDGET_LINE_BYTES] = 0;
    BrdEditInfo ei;
    int nr, nc;
    for (int i = 0; i < lines; i++) {
        put_text(doc, i, 0, text);
        if (i + 1 < lines)
            brd_doc_enter(doc, i, BUDGET_LINE_BYTES, &ei, &nr, &nc);
    }
}

/* The background scan stops installing breaks at the budget: the lines
 * it did not reach stay one-row estimates, so the total rows stay below
 * the exact sum, and the layout itself stays under the cap. */
UTEST_F(WrapFixture, byte_budget_stops_background_scan)
{
    BrdDoc *doc = utest_fixture->doc;
    fill_wrapped_lines(doc, BUDGET_LINES);
    ASSERT_EQ(BUDGET_LINES, doc->line_count);

    BrdWrap *w = wrap_for(doc, 20);
    ASSERT_TRUE(w != NULL);
    ASSERT_EQ(0u, (unsigned)brd_wrap_bytes(w));
    brd_wrap_debug_set_byte_budget(w, 64u * 1024u);

    bool done = false;
    int steps = 0;
    while (!done) {
        ASSERT_TRUE(brd_wrap_scan_step(w, doc, 64, 0, &done));
        ASSERT_TRUE(++steps < BUDGET_LINES * 8);
    }
    ASSERT_TRUE(brd_wrap_bytes(w) <= 64u * 1024u);

    int exact = 0, estimates = 0;
    for (int i = 0; i < doc->line_count; i++) {
        if (brd_wrap_line_exact(w, i)) exact++;
        else                           estimates++;
    }
    ASSERT_TRUE(exact > 0);
    ASSERT_TRUE(estimates > 0);
    ASSERT_TRUE(brd_wrap_total_rows(w)
                < (uint64_t)doc->line_count * BUDGET_ROWS);

    /* a larger budget lets the same pass finish the layout */
    brd_wrap_debug_set_byte_budget(w, 1024u * 1024u);
    done  = false;
    steps = 0;
    while (!done) {
        ASSERT_TRUE(brd_wrap_scan_step(w, doc, 64, 0, &done));
        ASSERT_TRUE(++steps < BUDGET_LINES * 8);
    }
    for (int i = 0; i < doc->line_count; i++)
        ASSERT_TRUE(brd_wrap_line_exact(w, i));
    ASSERT_EQ((uint64_t)doc->line_count * BUDGET_ROWS,
              brd_wrap_total_rows(w));
    ASSERT_TRUE(brd_wrap_bytes(w) <= 1024u * 1024u);
    ASSERT_TRUE(brd_wrap_bytes(w) > 64u * 1024u);
    brd_wrap_destroy(w);
}

/* A visible line is measured past the budget: the viewport is bounded,
 * so the soft limit is accepted and ensures the scrollbar stays honest
 * for what is on screen. */
UTEST_F(WrapFixture, byte_budget_keeps_visible_line_exact)
{
    BrdDoc *doc = utest_fixture->doc;
    fill_wrapped_lines(doc, 8);

    BrdWrap *w = wrap_for(doc, 20);
    ASSERT_TRUE(w != NULL);
    /* below one line's break list: nothing installs, everything stays an
     * estimate */
    brd_wrap_debug_set_byte_budget(w, 1024u);
    bool done = false;
    ASSERT_TRUE(brd_wrap_scan_step(w, doc, 64, 0, &done));
    ASSERT_TRUE(done);
    ASSERT_FALSE(brd_wrap_line_exact(w, 0));
    ASSERT_EQ(1u, brd_wrap_line_rows(w, 0));

    ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));
    ASSERT_TRUE(brd_wrap_line_exact(w, 0));
    ASSERT_EQ(BUDGET_ROWS, brd_wrap_line_rows(w, 0));
    ASSERT_TRUE(brd_wrap_bytes(w) > 1024u);
    brd_wrap_destroy(w);
}

/* Reset and width changes free every break list, which drops the bytes
 * (the scratch walk buffer stays) and releases the scan latch. */
UTEST_F(WrapFixture, byte_budget_latch_clears_on_reset_and_width)
{
    BrdDoc *doc = utest_fixture->doc;
    fill_wrapped_lines(doc, BUDGET_LINES);

    BrdWrap *w = wrap_for(doc, 20);
    ASSERT_TRUE(w != NULL);
    brd_wrap_debug_set_byte_budget(w, 64u * 1024u);
    bool done = false;
    while (!done) ASSERT_TRUE(brd_wrap_scan_step(w, doc, 64, 0, &done));
    uint64_t used = brd_wrap_bytes(w);
    ASSERT_TRUE(used > 0);
    ASSERT_FALSE(brd_wrap_line_exact(w, doc->line_count - 1));

    ASSERT_TRUE(brd_wrap_reset(w, doc->line_count));
    ASSERT_TRUE(brd_wrap_bytes(w) < used);
    ASSERT_TRUE(brd_wrap_bytes(w) <= 8u * 1024u);

    /* the latch is gone: the scan measures again up to the budget */
    done = false;
    while (!done) ASSERT_TRUE(brd_wrap_scan_step(w, doc, 64, 0, &done));
    ASSERT_TRUE(brd_wrap_bytes(w) <= 64u * 1024u);
    ASSERT_TRUE(brd_wrap_bytes(w) > 8u * 1024u);

    used = brd_wrap_bytes(w);
    ASSERT_TRUE(brd_wrap_set_width(w, doc->line_count, 21));
    ASSERT_TRUE(brd_wrap_bytes(w) < used);
    done = false;
    while (!done) ASSERT_TRUE(brd_wrap_scan_step(w, doc, 64, 0, &done));
    ASSERT_TRUE(brd_wrap_bytes(w) <= 64u * 1024u);
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, width_change_returns_to_estimates)
{
    put_text(utest_fixture->doc, 0, 0, "abcdef");
    BrdWrap *w = wrap_for(utest_fixture->doc, 3);
    ASSERT_TRUE(w != NULL);
    brd_wrap_ensure_line(w, utest_fixture->doc, 0);
    ASSERT_EQ(2u, brd_wrap_line_rows(w, 0));

    ASSERT_TRUE(brd_wrap_set_width(w, utest_fixture->doc->line_count, 6));
    ASSERT_FALSE(brd_wrap_line_exact(w, 0));
    ASSERT_EQ(1u, brd_wrap_total_rows(w));
    ASSERT_TRUE(brd_wrap_ensure_line(w, utest_fixture->doc, 0));
    ASSERT_EQ(1u, brd_wrap_line_rows(w, 0));

    ASSERT_TRUE(brd_wrap_set_width(w, utest_fixture->doc->line_count, 2));
    ASSERT_TRUE(brd_wrap_ensure_line(w, utest_fixture->doc, 0));
    ASSERT_EQ(3u, brd_wrap_line_rows(w, 0));
    brd_wrap_destroy(w);
}

/* ── structural edits ──────────────────────────────────────────────── */

UTEST_F(WrapFixture, inserted_lines_shift_mapping)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    put_text(doc, 0, 0, "abcdef");
    brd_doc_enter(doc, 0, 6, &ei, &nr, &nc);
    put_text(doc, 1, 0, "xyz");

    BrdWrap *w = wrap_for(doc, 3);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));
    ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 1));
    ASSERT_EQ(2u, brd_wrap_line_rows(w, 0));
    ASSERT_EQ(1u, brd_wrap_line_rows(w, 1));
    ASSERT_EQ(3u, brd_wrap_total_rows(w));

    /* a third line appears above line 1 */
    ASSERT_TRUE(brd_wrap_lines_inserted(w, 1, 1));
    ASSERT_EQ(3, brd_wrap_line_count(w));
    ASSERT_EQ(4u, brd_wrap_total_rows(w));   /* the new line is an estimate */
    ASSERT_EQ(2u, brd_wrap_line_rows(w, 0));
    ASSERT_EQ(1u, brd_wrap_line_rows(w, 2));

    BrdWrapRow r;
    ASSERT_TRUE(brd_wrap_visual_to_row(w, doc, 3, &r));
    ASSERT_EQ(2, r.line);

    ASSERT_TRUE(brd_wrap_lines_removed(w, 1, 1));
    ASSERT_EQ(2, brd_wrap_line_count(w));
    ASSERT_EQ(3u, brd_wrap_total_rows(w));
    ASSERT_TRUE(brd_wrap_visual_to_row(w, doc, 2, &r));
    ASSERT_EQ(1, r.line);
    brd_wrap_destroy(w);
}

/* ── edit realignment ──────────────────────────────────────────────── */

static void repeat_text(char *dst, const char *unit, int times)
{
    size_t n = strlen(unit);
    dst[0] = 0;
    for (int i = 0; i < times; i++) memcpy(dst + (size_t)i * n, unit, n);
    dst[(size_t)times * n] = 0;
}

UTEST_F(WrapFixture, edit_at_end_keeps_rows)
{
    static char text[601];
    repeat_text(text, "word ", 120);
    put_text(utest_fixture->doc, 0, 0, text);

    BrdWrap *w = wrap_for(utest_fixture->doc, 12);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(w, utest_fixture->doc, 0));
    uint32_t before = brd_wrap_line_rows(w, 0);
    ASSERT_TRUE(before > 50u);

    uint32_t len = (uint32_t)strlen(text);
    uint32_t edit_cell = brd_grid_line_cells(utest_fixture->doc, 0);
    put_text(utest_fixture->doc, 0, (int)len, "z");
    brd_wrap_line_edited(w, utest_fixture->doc, 0, edit_cell, len,
                         0, 1);

    assert_matches_fresh(utest_result, w, utest_fixture->doc, 0, 12);
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, edit_in_middle_realign_check)
{
    static char text[601];
    repeat_text(text, "alpha beta ", 50);
    put_text(utest_fixture->doc, 0, 0, text);

    BrdWrap *w = wrap_for(utest_fixture->doc, 9);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(w, utest_fixture->doc, 0));

    /* insert a word in the middle */
    int col = 120;
    put_text(utest_fixture->doc, 0, col, "XY");
    uint32_t edit_cell = brd_grid_cell_of_col(utest_fixture->doc, 0,
                                              (uint32_t)col);
    brd_wrap_line_edited(w, utest_fixture->doc, 0, edit_cell,
                         (uint32_t)col, 0, 2);
    assert_matches_fresh(utest_result, w, utest_fixture->doc, 0, 9);

    /* delete a chunk */
    BrdEditInfo ei;
    brd_doc_delete_range(utest_fixture->doc, 0, 40, 0, 90, &ei);
    uint32_t del_cell = brd_grid_cell_of_col(utest_fixture->doc, 0, 40);
    brd_wrap_line_edited(w, utest_fixture->doc, 0, del_cell, 40, 50, 0);
    assert_matches_fresh(utest_result, w, utest_fixture->doc, 0, 9);

    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, edit_shrinks_to_one_row)
{
    put_text(utest_fixture->doc, 0, 0, "aaaa bbbb cccc dddd");
    BrdWrap *w = wrap_for(utest_fixture->doc, 5);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(w, utest_fixture->doc, 0));
    ASSERT_TRUE(brd_wrap_line_rows(w, 0) > 1u);

    BrdEditInfo ei;
    brd_doc_delete_range(utest_fixture->doc, 0, 4, 0, 19, &ei);
    uint32_t del_cell = brd_grid_cell_of_col(utest_fixture->doc, 0, 4);
    brd_wrap_line_edited(w, utest_fixture->doc, 0, del_cell, 4, 15, 0);

    ASSERT_EQ(1u, brd_wrap_line_rows(w, 0));
    assert_matches_fresh(utest_result, w, utest_fixture->doc, 0, 5);
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, edit_grows_past_width)
{
    put_text(utest_fixture->doc, 0, 0, "abc");
    BrdWrap *w = wrap_for(utest_fixture->doc, 3);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(w, utest_fixture->doc, 0));
    ASSERT_EQ(1u, brd_wrap_line_rows(w, 0));

    put_text(utest_fixture->doc, 0, 3, "def");
    brd_wrap_line_edited(w, utest_fixture->doc, 0, 3, 3, 0, 3);
    ASSERT_EQ(2u, brd_wrap_line_rows(w, 0));
    assert_matches_fresh(utest_result, w, utest_fixture->doc, 0, 3);
    brd_wrap_destroy(w);
}

/* Typing spaces into a long unbroken line must keep the layout exact:
 * every space is a new break candidate for the row it lands in and for
 * the rows whose window it falls into. */
UTEST_F(WrapFixture, typing_spaces_in_mega_line)
{
    static char text[1001];
    memset(text, 'a', 1000);
    text[1000] = 0;
    put_text(utest_fixture->doc, 0, 0, text);

    BrdWrap *w = wrap_for(utest_fixture->doc, 40);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(w, utest_fixture->doc, 0));
    ASSERT_EQ(25u, brd_wrap_line_rows(w, 0));

    for (int i = 0; i < 5; i++) {
        int col = 10 + 2 * i;
        put_text(utest_fixture->doc, 0, col, " ");
        uint32_t cell = brd_grid_cell_of_col(utest_fixture->doc, 0,
                                             (uint32_t)col);
        brd_wrap_line_edited(w, utest_fixture->doc, 0, cell,
                             (uint32_t)col, 0, 1);
        assert_matches_fresh(utest_result, w, utest_fixture->doc, 0, 40);
    }
    brd_wrap_destroy(w);
}

/* Random single-line insert/delete storm: the realigned breaks must stay
 * identical to a fresh measurement after every step. */
UTEST_F(WrapFixture, random_line_edits_keep_layout)
{
    enum { TEXT = 400, OPS = 200, WIDTH = 40 };
    static char text[TEXT + OPS + 1];
    uint32_t seed = 12345;
    BrdDoc *doc = utest_fixture->doc;

    for (int i = 0; i < TEXT; i++) {
        seed = seed * 1103515245u + 12345u;
        text[i] = "ab\tcd e"[(seed >> 16) % 7u];
    }
    text[TEXT] = 0;
    put_text(doc, 0, 0, text);

    BrdWrap *w = wrap_for(doc, WIDTH);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));

    for (int i = 0; i < OPS; i++) {
        seed = seed * 1103515245u + 12345u;
        int len = (int)brd_doc_line_len(doc, 0);
        int col = (int)((seed >> 16) % (uint32_t)len);
        bool del = ((seed >> 8) & 1u) != 0;

        if (del && col + 1 < len) {
            BrdEditInfo ei;
            brd_doc_delete_range(doc, 0, col, 0, col + 1, &ei);
            uint32_t cell = brd_grid_cell_of_col(doc, 0, (uint32_t)col);
            brd_wrap_line_edited(w, doc, 0, cell, (uint32_t)col, 1, 0);
        } else {
            const char ins = " x\t"[(seed >> 12) % 3u];
            put_text(doc, 0, col, (char[]){ ins, 0 });
            uint32_t cell = brd_grid_cell_of_col(doc, 0, (uint32_t)col);
            brd_wrap_line_edited(w, doc, 0, cell, (uint32_t)col, 0, 1);
        }
        assert_matches_fresh(utest_result, w, doc, 0, WIDTH);
    }
    brd_wrap_destroy(w);
}

/* Enter in a mega line must not collapse the layout to estimates: the
 * rows above the cut stay exact, the tail realigns, the total grows by
 * exactly one row. */
UTEST_F(WrapFixture, split_mega_line_stays_exact)
{
    static char text[1001];
    memset(text, 'a', 1000);
    text[1000] = 0;
    put_text(utest_fixture->doc, 0, 0, text);

    BrdWrap *w = wrap_for(utest_fixture->doc, 40);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(w, utest_fixture->doc, 0));
    uint32_t rows_before = brd_wrap_line_rows(w, 0);
    ASSERT_EQ(25u, rows_before);

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 410, &ei, &nr, &nc);
    ASSERT_EQ(1, ei.delta_rows);
    ASSERT_TRUE(brd_wrap_line_split(w, utest_fixture->doc, 0,
                                    (uint32_t)ei.col));

    /* no estimate anywhere: the caret reveal can trust the row numbers */
    ASSERT_TRUE(brd_wrap_line_exact(w, 0));
    ASSERT_TRUE(brd_wrap_line_exact(w, 1));
    /* the cut is inside row 10, so the truncated row is a new row */
    ASSERT_EQ(rows_before + 1u, (uint32_t)brd_wrap_total_rows(w));
    assert_layout_matches_fresh(utest_result, w, utest_fixture->doc, 40);
    brd_wrap_destroy(w);
}

/* Random split/merge storm: after every step the whole layout must equal
 * a fresh measurement, estimates included. */
UTEST_F(WrapFixture, random_split_merge_keep_layout_exact)
{
    enum { WIDTH = 12, OPS = 120 };
    BrdDoc *doc = utest_fixture->doc;
    uint32_t seed = 777;
    static const char *const lines[] = {
        "alpha beta gamma delta epsilon zeta eta theta iota kappa",
        "ab\tcd ef\tgh ij\tkl mn op qr st uv wx yz",
        "one two three four five six seven eight nine ten eleven",
        "x",
    };

    for (int i = 0; i < 4; i++) {
        if (i) {
            BrdEditInfo ei;
            int nr, nc;
            int len = (int)brd_doc_line_len(doc, i - 1);
            brd_doc_enter(doc, i - 1, len, &ei, &nr, &nc);
        }
        put_text(doc, i, 0, lines[i]);
    }

    BrdWrap *w = wrap_for(doc, WIDTH);
    ASSERT_TRUE(w != NULL);
    for (int i = 0; i < doc->line_count; i++)
        ASSERT_TRUE(brd_wrap_ensure_line(w, doc, i));

    for (int op = 0; op < OPS; op++) {
        seed = seed * 1103515245u + 12345u;
        int r = (int)((seed >> 16) % (uint32_t)doc->line_count);
        bool merge = ((seed >> 9) & 1u) != 0 && r + 1 < doc->line_count;

        if (merge) {
            BrdEditInfo ei;
            int nr, nc;
            brd_doc_backspace(doc, r + 1, 0, 1, &ei, &nr, &nc);
            ASSERT_EQ(-1, ei.delta_rows);
            ASSERT_EQ(r, ei.row);
            ASSERT_TRUE(brd_wrap_line_merge(w, doc, r, (uint32_t)ei.col));
        } else {
            int len = (int)brd_doc_line_len(doc, r);
            int col = (int)((seed >> 12) % (uint32_t)(len + 1));
            BrdEditInfo ei;
            int nr, nc;
            brd_doc_enter(doc, r, col, &ei, &nr, &nc);
            ASSERT_EQ(1, ei.delta_rows);
            ASSERT_TRUE(brd_wrap_line_split(w, doc, r, (uint32_t)ei.col));
        }
        assert_layout_matches_fresh(utest_result, w, doc, WIDTH);
    }
    brd_wrap_destroy(w);
}

/* Estimates must never be touched by edit notifications. */
UTEST_F(WrapFixture, edited_estimate_stays_estimate)
{
    put_text(utest_fixture->doc, 0, 0, "abcdef");
    BrdWrap *w = wrap_for(utest_fixture->doc, 3);
    ASSERT_TRUE(w != NULL);
    ASSERT_FALSE(brd_wrap_line_exact(w, 0));
    put_text(utest_fixture->doc, 0, 6, "x");
    brd_wrap_line_edited(w, utest_fixture->doc, 0, 6, 6, 0, 1);
    ASSERT_FALSE(brd_wrap_line_exact(w, 0));
    ASSERT_EQ(1u, brd_wrap_line_rows(w, 0));
    brd_wrap_destroy(w);
}

/* Any allocation failure in the edit fast path must leave the line an
 * estimate, never stale breaks measured against the old text. */
UTEST_F(WrapFixture, edited_oom_invalidates_line)
{
    BrdDoc *doc = utest_fixture->doc;
    put_text(doc, 0, 0, "abcdef");
    BrdWrap *w = wrap_for(doc, 3);
    ASSERT_TRUE(w != NULL);

    for (int stage = 1; stage <= 3; stage++) {
        ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));
        uint32_t rows = brd_wrap_line_rows(w, 0);
        uint64_t total = brd_wrap_total_rows(w);
        ASSERT_TRUE(rows >= 2);

        uint32_t len = brd_doc_line_len(doc, 0);
        put_text(doc, 0, (int)len, "x");
        brd_wrap_debug_fail_edit(stage);
        brd_wrap_line_edited(w, doc, 0, len, len, 0, 1);

        ASSERT_FALSE(brd_wrap_line_exact(w, 0));
        ASSERT_EQ(1u, brd_wrap_line_rows(w, 0));
        ASSERT_EQ(total - (uint64_t)rows + 1u, brd_wrap_total_rows(w));

        ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));
        assert_matches_fresh(utest_result, w, doc, 0, 3);
    }
    brd_wrap_destroy(w);
}

/* ── block-boundary removals ───────────────────────────────────────── */

/* Every line is two rows at width 3, so block 0 has live break lists in
 * all 256 slots. */
static void build_multirow_lines(BrdDoc *doc, int count)
{
    BrdEditInfo ei;
    int nr, nc;
    for (int i = 0; i < count; i++) {
        put_text(doc, i, 0, "abcde");
        if (i + 1 < count) brd_doc_enter(doc, i, 5, &ei, &nr, &nc);
    }
}

static BrdWrap *measured_wrap(BrdDoc *doc, uint32_t width)
{
    BrdWrap *w = wrap_for(doc, width);
    if (!w) return NULL;
    for (int i = 0; i < doc->line_count; i++) {
        if (!brd_wrap_ensure_line(w, doc, i)) {
            brd_wrap_destroy(w);
            return NULL;
        }
    }
    return w;
}

/* Joins line 1 into line 0: a non-last removal inside the full block 0,
 * which used to leave a duplicate pointer in the vacated tail slot. */
static void merge_middle_line(int *utest_result, BrdDoc *doc, BrdWrap *w)
{
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_backspace(doc, 1, 0, 1, &ei, &nr, &nc);
    ASSERT_EQ(-1, ei.delta_rows);
    ASSERT_EQ(0, ei.row);
    ASSERT_TRUE(brd_wrap_line_merge(w, doc, 0, (uint32_t)ei.col));
}

UTEST_F(WrapFixture, removed_middle_line_destroy_survives)
{
    BrdDoc *doc = utest_fixture->doc;
    build_multirow_lines(doc, 300);
    BrdWrap *w = measured_wrap(doc, 3);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_line_exact(w, 255));

    merge_middle_line(utest_result, doc, w);
    ASSERT_EQ(doc->line_count, brd_wrap_line_count(w));
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, removed_middle_line_set_width_survives)
{
    BrdDoc *doc = utest_fixture->doc;
    build_multirow_lines(doc, 300);
    BrdWrap *w = measured_wrap(doc, 3);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_line_exact(w, 255));

    merge_middle_line(utest_result, doc, w);
    ASSERT_TRUE(brd_wrap_set_width(w, doc->line_count, 4));
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, removed_middle_line_reset_survives)
{
    BrdDoc *doc = utest_fixture->doc;
    build_multirow_lines(doc, 300);
    BrdWrap *w = measured_wrap(doc, 3);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_line_exact(w, 255));

    merge_middle_line(utest_result, doc, w);
    ASSERT_TRUE(brd_wrap_reset(w, doc->line_count));
    brd_wrap_destroy(w);
}

/* ── block-boundary structural edits ───────────────────────────────── */

/* Remove line at+1 and merge it into `at`, the way the edit glue does. */
static void drop_next_line(int *utest_result, BrdDoc *doc, BrdWrap *w, int at)
{
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_range(doc, at, 0, at + 1, 0, &ei));
    ASSERT_EQ(-1, ei.delta_rows);
    ASSERT_EQ(at, ei.row);
    ASSERT_TRUE(brd_wrap_line_merge(w, doc, at, (uint32_t)ei.col));
}

UTEST_F(WrapFixture, insert_at_block_boundary_keeps_layout)
{
    BrdDoc *doc = utest_fixture->doc;
    build_multirow_lines(doc, 600);
    BrdWrap *w = measured_wrap(doc, 3);
    ASSERT_TRUE(w != NULL);

    /* line 256 is the first line of a full block: the insert splits it */
    BrdEditInfo ei;
    int nr, nc;
    int len = (int)brd_doc_line_len(doc, 255);
    brd_doc_enter(doc, 255, len, &ei, &nr, &nc);
    ASSERT_EQ(1, ei.delta_rows);
    ASSERT_TRUE(brd_wrap_lines_inserted(w, 256, 1));
    assert_layout_matches_fresh(utest_result, w, doc, 3);

    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, append_when_last_block_full_keeps_layout)
{
    BrdDoc *doc = utest_fixture->doc;
    build_multirow_lines(doc, 512);
    BrdWrap *w = measured_wrap(doc, 3);
    ASSERT_TRUE(w != NULL);

    BrdEditInfo ei;
    int nr, nc;
    int last = doc->line_count - 1;
    int len = (int)brd_doc_line_len(doc, last);
    brd_doc_enter(doc, last, len, &ei, &nr, &nc);
    ASSERT_EQ(1, ei.delta_rows);
    ASSERT_TRUE(brd_wrap_lines_inserted(w, last + 1, 1));
    assert_layout_matches_fresh(utest_result, w, doc, 3);

    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, empty_block_by_removal_keeps_layout)
{
    BrdDoc *doc = utest_fixture->doc;
    build_multirow_lines(doc, 600);
    BrdWrap *w = measured_wrap(doc, 3);
    ASSERT_TRUE(w != NULL);

    /* dropping every line of block 1 empties and frees it; the blocks
     * after it shift down. Line 255 stays the last line of block 0. */
    for (int i = 0; i < 256; i++)
        drop_next_line(utest_result, doc, w, 255);

    ASSERT_EQ(600 - 256, doc->line_count);
    ASSERT_EQ(doc->line_count, brd_wrap_line_count(w));
    assert_layout_matches_fresh(utest_result, w, doc, 3);

    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, split_merge_at_block_boundary_keeps_layout)
{
    BrdDoc *doc = utest_fixture->doc;
    build_multirow_lines(doc, 520);
    BrdWrap *w = measured_wrap(doc, 3);
    ASSERT_TRUE(w != NULL);

    /* split the last line of block 0: the new line starts block 1 */
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_enter(doc, 255, 2, &ei, &nr, &nc);
    ASSERT_EQ(1, ei.delta_rows);
    ASSERT_TRUE(brd_wrap_line_split(w, doc, 255, (uint32_t)ei.col));
    assert_layout_matches_fresh(utest_result, w, doc, 3);

    /* merge it back: the first line of block 1 disappears */
    brd_doc_backspace(doc, 256, 0, 1, &ei, &nr, &nc);
    ASSERT_EQ(-1, ei.delta_rows);
    ASSERT_EQ(255, ei.row);
    ASSERT_TRUE(brd_wrap_line_merge(w, doc, 255, (uint32_t)ei.col));
    assert_layout_matches_fresh(utest_result, w, doc, 3);

    brd_wrap_destroy(w);
}

/* byte<->cell through the break points must agree with the grid
 * reference everywhere: row starts, mid-row bytes, wide clusters (the
 * midpoint rule) and past the line end. */
UTEST_F(WrapFixture, byte_cell_matches_grid)
{
    BrdDoc *doc = utest_fixture->doc;
    static char text[8192];
    static const char unit[] = "abc\tde f\xE6\xBC\xA2gh ";  /* 漢: 3 B, 2 cells */
    size_t ulen = sizeof unit - 1;
    size_t n = 0;
    while (n + ulen < sizeof text) {
        memcpy(text + n, unit, ulen);
        n += ulen;
    }
    text[n] = 0;
    put_text(doc, 0, 0, text);

    BrdWrap *w = wrap_for(doc, 16);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));

    uint32_t len   = brd_doc_line_len(doc, 0);
    uint32_t cells = brd_grid_line_cells(doc, 0);
    ASSERT_TRUE(len > 4096);
    ASSERT_TRUE(brd_wrap_line_rows(w, 0) > 100);

    uint32_t got = 0;
    for (uint32_t b = 0; b <= len; b += 97) {
        ASSERT_TRUE(brd_wrap_byte_cell(w, doc, 0, b, &got));
        ASSERT_EQ(brd_grid_cell_of_col(doc, 0, b), got);
    }
    for (uint32_t c = 0; c <= cells; c += 71) {
        ASSERT_TRUE(brd_wrap_cell_col(w, doc, 0, c, &got));
        ASSERT_EQ(brd_grid_col_of_cell(doc, 0, (int32_t)c), got);
    }

    uint32_t rows = brd_wrap_line_rows(w, 0);
    for (uint32_t r = 0; r < rows; r += 13) {
        BrdWrapRow wr;
        ASSERT_TRUE(brd_wrap_visual_to_row(w, doc, (int64_t)r, &wr));
        ASSERT_TRUE(brd_wrap_byte_cell(w, doc, 0, wr.start_byte, &got));
        ASSERT_EQ(wr.start_cell, got);
        ASSERT_TRUE(brd_wrap_cell_col(w, doc, 0, wr.start_cell, &got));
        ASSERT_EQ(wr.start_byte, got);
        if (wr.end_cell > wr.start_cell + 1) {
            ASSERT_TRUE(brd_wrap_cell_col(w, doc, 0, wr.start_cell + 1, &got));
            ASSERT_EQ(brd_grid_col_of_cell(doc, 0, (int32_t)wr.start_cell + 1),
                      got);
        }
        if (wr.end_byte > wr.start_byte) {
            ASSERT_TRUE(brd_wrap_byte_cell(w, doc, 0, wr.end_byte - 1, &got));
            ASSERT_EQ(brd_grid_cell_of_col(doc, 0, wr.end_byte - 1), got);
        }
    }
    brd_wrap_destroy(w);
}

/* Random inserts into a mixed line: after every edit a fresh exact layout
 * must resolve bytes/cells exactly like the grid reference. */
UTEST_F(WrapFixture, byte_cell_after_edits)
{
    BrdDoc *doc = utest_fixture->doc;
    static char text[6000];
    static const char unit[] = "ab\tcd ef ";
    size_t ulen = sizeof unit - 1;
    size_t n = 0;
    while (n + ulen < sizeof text) {
        memcpy(text + n, unit, ulen);
        n += ulen;
    }
    text[n] = 0;
    put_text(doc, 0, 0, text);

    uint32_t seed = 24601;
    for (int step = 0; step < 4; step++) {
        uint32_t len = brd_doc_line_len(doc, 0);
        seed = seed * 1103515245u + 12345u;
        uint32_t col = brd_doc_snap_col(doc, 0, seed % len);
        put_text(doc, 0, (int)col, "\xE6\xBC\xA2\txy");

        BrdWrap *w = wrap_for(doc, 16);
        ASSERT_TRUE(w != NULL);
        ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));

        uint32_t n2 = brd_doc_line_len(doc, 0);
        uint32_t got = 0;
        for (uint32_t b = 0; b <= n2; b += 137) {
            ASSERT_TRUE(brd_wrap_byte_cell(w, doc, 0, b, &got));
            ASSERT_EQ(brd_grid_cell_of_col(doc, 0, b), got);
        }
        uint32_t cells = brd_grid_line_cells(doc, 0);
        for (uint32_t c = 0; c <= cells; c += 149) {
            ASSERT_TRUE(brd_wrap_cell_col(w, doc, 0, c, &got));
            ASSERT_EQ(brd_grid_col_of_cell(doc, 0, (int32_t)c), got);
        }
        brd_wrap_destroy(w);
    }
}

/* The layout-based snap must agree with the grid reference on every byte,
 * and must decline a one-row line (the grid path is cheap there). */
UTEST_F(WrapFixture, wrap_snap_matches_grid)
{
    BrdDoc *doc = utest_fixture->doc;
    static char text[8192];
    static const char unit[] = "abc\tde f\xE6\xBC\xA2gh ";
    size_t ulen = sizeof unit - 1;
    size_t n = 0;
    while (n + ulen < sizeof text) {
        memcpy(text + n, unit, ulen);
        n += ulen;
    }
    text[n] = 0;
    put_text(doc, 0, 0, text);

    uint32_t seed = 24601;
    for (int step = 0; step < 3; step++) {
        BrdWrap *w = wrap_for(doc, 16);
        ASSERT_TRUE(w != NULL);
        ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));
        uint32_t len = brd_doc_line_len(doc, 0);
        uint32_t sb, sc;
        for (uint32_t b = 0; b <= len; b += 41) {
            ASSERT_TRUE(brd_wrap_snap_byte(w, doc, 0, b, &sb, &sc));
            ASSERT_EQ(brd_doc_snap_col(doc, 0, b), sb);
            ASSERT_EQ(brd_grid_cell_of_col(doc, 0, sb), sc);
        }
        brd_wrap_destroy(w);

        BrdWrap *one = wrap_for(doc, 100000);
        ASSERT_TRUE(one != NULL);
        ASSERT_FALSE(brd_wrap_snap_byte(one, doc, 0, len / 2, &sb, &sc));
        brd_wrap_destroy(one);

        seed = seed * 1103515245u + 12345u;
        uint32_t col = brd_doc_snap_col(doc, 0, seed % len);
        put_text(doc, 0, (int)col, "\xE6\xBC\xA2\txy");
    }
}

/* cell->byte on a stale mega line must not recount the whole line: the
 * end clamp comes from the break list, and the row walk is bounded. */
UTEST_F(WrapFixture, cell_col_stale_line_stays_bounded)
{
    BrdDoc *doc = utest_fixture->doc;
    static char text[70001];
    memset(text, 'a', 70000);
    text[70000] = 0;
    put_text(doc, 0, 0, text);

    BrdWrap *w = wrap_for(doc, 125);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));

    BrdLine *line = brd_doc_line(doc, 0);
    line->flags |= BRD_LF_CELLS_STALE;
    line->cells = BRD_CELLS_UNKNOWN;

    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    uint32_t byte = 0;
    ASSERT_TRUE(brd_wrap_cell_col(w, doc, 0, 100000u, &byte));
    ASSERT_EQ(70000u, byte);
    brd_grid_debug_walk_stats(&g1);
    ASSERT_EQ(0u, (uint32_t)(g1.line_cells_clusters - g0.line_cells_clusters));

    ASSERT_TRUE(brd_wrap_cell_col(w, doc, 0, 60000u, &byte));
    ASSERT_EQ(60000u, byte);
    uint32_t cell = 0;
    ASSERT_TRUE(brd_wrap_byte_cell(w, doc, 0, 60000u, &cell));
    ASSERT_EQ(60000u, cell);
    brd_grid_debug_walk_stats(&g1);
    ASSERT_EQ(0u, (uint32_t)(g1.line_cells_clusters - g0.line_cells_clusters));

    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, tab_size_key_resets_and_repacks)
{
    BrdDoc *doc = utest_fixture->doc;
    put_text(doc, 0, 0, "a\tb");
    BrdWrap *w = wrap_for(doc, 5);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));
    ASSERT_EQ(1u, brd_wrap_line_rows(w, 0));

    brd_doc_set_tab_size(doc, 8);
    ASSERT_TRUE(brd_wrap_set_tab_size(w, doc->line_count, 8));
    ASSERT_FALSE(brd_wrap_line_exact(w, 0));
    ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));
    ASSERT_EQ(3u, brd_wrap_line_rows(w, 0));

    ASSERT_TRUE(brd_wrap_set_tab_size(w, doc->line_count, 8));
    ASSERT_TRUE(brd_wrap_line_exact(w, 0));

    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, SplitResyncProbesTabsOnce)
{
    BrdDoc *doc = utest_fixture->doc;
    enum { N = 20000 };
    static char text[N + 2];
    memset(text, 'a', N);
    text[N] = '\t';
    text[N + 1] = 0;
    put_text(doc, 0, 0, text);

    BrdWrap *w = wrap_for(doc, 30);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_ensure_line(w, doc, 0));

    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_enter(doc, 0, 30, &ei, &nr, &nc));
    BrdWrapWalkStats before, after;
    brd_wrap_debug_walk_stats(&before);
    ASSERT_TRUE(brd_wrap_line_split(w, doc, 0, 30));
    brd_wrap_debug_walk_stats(&after);
    /* the split is a multiple of the width and not of the tab size, so
     * every tail point realigns with an old break and the guard looks for
     * the trailing tab; one probe per walk is enough */
    ASSERT_TRUE(after.tab_probe_bytes - before.tab_probe_bytes < 4u * N);
    assert_layout_matches_fresh(utest_result, w, doc, 30);
    brd_wrap_destroy(w);
}

static void fill_scan_lines(BrdDoc *doc, int lines)
{
    BrdEditInfo ei;
    int nr, nc;
    for (int i = 0; i < lines; i++) {
        put_text(doc, i, 0, "abcde");
        if (i + 1 < lines) brd_doc_enter(doc, i, 5, &ei, &nr, &nc);
    }
}

static bool drain_scan(BrdWrap *w, BrdDoc *doc)
{
    bool done = false;
    for (int i = 0; i < 100 && !done; i++)
        if (!brd_wrap_scan_step(w, doc, 256, 0, &done)) return false;
    return done;
}

UTEST_F(WrapFixture, IdleScanStepProbesNothing)
{
    BrdDoc *doc = utest_fixture->doc;
    fill_scan_lines(doc, 600);
    BrdWrap *w = wrap_for(doc, 3);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(drain_scan(w, doc));

    BrdWrapWalkStats before, after;
    brd_wrap_debug_walk_stats(&before);
    bool done = false;
    for (int i = 0; i < 100; i++) {
        done = false;
        ASSERT_TRUE(brd_wrap_scan_step(w, doc, 64, 0, &done));
        ASSERT_TRUE(done);
    }
    brd_wrap_debug_walk_stats(&after);
    ASSERT_EQ(before.scan_probes, after.scan_probes);
    brd_wrap_destroy(w);
}

UTEST_F(WrapFixture, InvalidateBehindCursorProbesLocally)
{
    BrdDoc *doc = utest_fixture->doc;
    fill_scan_lines(doc, 600);
    BrdWrap *w = wrap_for(doc, 3);
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(drain_scan(w, doc));

    brd_wrap_line_invalidate(w, 500);
    BrdWrapWalkStats before, after;
    brd_wrap_debug_walk_stats(&before);
    bool done = false;
    ASSERT_TRUE(brd_wrap_scan_step(w, doc, 1, 0, &done));
    brd_wrap_debug_walk_stats(&after);
    ASSERT_TRUE(brd_wrap_line_exact(w, 500));
    ASSERT_TRUE(after.scan_probes - before.scan_probes <= 2u);
    brd_wrap_destroy(w);
}

UTEST_MAIN();
