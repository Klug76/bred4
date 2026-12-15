/*
 * tests/test_brd_print.c — print pagination snapshot (brd_print).
 *
 * The layout clones the document (direct internal clone, no snapshot
 * blob), wraps it at print geometry and reports rows by page. These
 * checks pin the page math, the row mapping (against a reference wrap
 * over the same
 * content), snapshot isolation from later source edits, the
 * cancel/progress hooks and the argument contracts. Empty content is
 * decided by the sum of non-EOL line bytes, so EOL-only documents do
 * not print. Row clusters (brd_print_row) are checked against the
 * screen-side glyph builder and with lex/synthetic spans; the page fit
 * (brd_print_geom_fit) pins floor, footer reserve and the minimum.
 */

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_print.h"
#include "core/brd_print_spans.h"
#include "core/brd_print_row.h"
#include "core/brd_glyphs.h"
#include "core/brd_doc.h"
#include "core/brd_snapshot.h"
#include "core/brd_wrap.h"
#include "core/lex/brd_lex.h"
#include "test_vmem.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

struct PrintFixture { FloPool *pool; };

UTEST_F_SETUP(PrintFixture)
{
    utest_fixture->pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
}

UTEST_F_TEARDOWN(PrintFixture)
{
    (void)utest_result;
    size_t live = 0, bytes = 0;
    flo_live_state(utest_fixture->pool, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);
    flo_self_test(utest_fixture->pool, false);
    flo_pool_destroy(utest_fixture->pool);
}

/* Builds a document whose internal (decoded) bytes are `text`; the
 * text uses '\n' EOLs. */
static BrdDoc *doc_from_text(FloPool *pool, const char *text)
{
    size_t len = strlen(text);
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) return NULL;
    memcpy(buf, text, len);
    buf[len] = 0;
    buf[len + 1] = 0;
    BrdFile *file = brd_file_from_mem_enc(buf, len, BRD_ENC_UTF8);
    if (!file) return NULL;   /* from_mem_enc frees buf on failure */
    BrdDoc *doc = brd_doc_from_file(file, pool);
    if (!doc) {
        brd_file_close(file);
        return NULL;
    }
    return doc;
}

static void close_doc(BrdDoc *doc)
{
    if (!doc) return;
    brd_file_close(doc->file);
    doc->file = NULL;
    brd_doc_close(doc);
}

static BrdPrintLayout *make_layout(BrdDoc *doc, const BrdPrintGeom *g,
                                   const BrdPrintHooks *hooks)
{
    return brd_print_layout_create(doc, g, hooks, test_vmem_ops());
}

/* A fully measured reference wrap over the SOURCE document; valid as a
 * comparison oracle as long as nobody edits the source. */
static BrdWrap *ref_wrap_make(BrdDoc *doc, uint32_t columns,
                              uint32_t tab_size)
{
    BrdWrap *w = brd_wrap_create();
    if (!w) return NULL;
    const int lc = doc->line_count;
    if (!brd_wrap_reset(w, lc)
        || !brd_wrap_set_width(w, lc, columns)
        || !brd_wrap_set_tab_size(w, lc, tab_size)) {
        brd_wrap_destroy(w);
        return NULL;
    }
    bool done = false;
    while (!done) {
        if (!brd_wrap_scan_step(w, doc, 256, 65536, &done)) {
            brd_wrap_destroy(w);
            return NULL;
        }
    }
    return w;
}

static bool ref_row_helper(BrdWrap *w, BrdDoc *doc, uint64_t vrow,
                           BrdWrapRow *out)
{
    if (vrow >= brd_wrap_total_rows(w)) return false;
    return brd_wrap_visual_to_row(w, doc, (int64_t)vrow, out);
}

UTEST_F(PrintFixture, EmptyDocZeroPages)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "");
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {40, 3, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    ASSERT_EQ((uint64_t)0, brd_print_layout_rows(l));
    ASSERT_EQ((uint64_t)0, brd_print_page_count(l));
    BrdWrapRow row;
    ASSERT_FALSE(brd_print_row_at(l, 1, 0, &row));
    brd_print_layout_destroy(l);
    close_doc(doc);
}

UTEST_F(PrintFixture, EolOnlyLinesZeroPages)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "\n\n");
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(3, doc->line_count);
    BrdPrintGeom g = {40, 3, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    ASSERT_EQ((uint64_t)0, brd_print_layout_rows(l));
    ASSERT_EQ((uint64_t)0, brd_print_page_count(l));
    brd_print_layout_destroy(l);
    close_doc(doc);
}

UTEST_F(PrintFixture, MixedEmptyLinesPrint)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "abc\n\n");
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(3, doc->line_count);
    BrdPrintGeom g = {40, 3, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    ASSERT_EQ((uint64_t)3, brd_print_layout_rows(l));
    ASSERT_EQ((uint64_t)1, brd_print_page_count(l));
    brd_print_layout_destroy(l);
    close_doc(doc);
}

UTEST_F(PrintFixture, PagesMathExactAndRemainder)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool,
                                "one\ntwo\nthree\nfour\nfive\nsix\nseven");
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {40, 3, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    ASSERT_EQ((uint64_t)7, brd_print_layout_rows(l));
    ASSERT_EQ((uint64_t)3, brd_print_page_count(l));
    BrdWrapRow row;
    ASSERT_TRUE(brd_print_row_at(l, 3, 0, &row));
    ASSERT_EQ(6, row.line);              /* "seven" alone on page 3 */
    ASSERT_EQ((uint32_t)0, row.start_byte);
    ASSERT_FALSE(brd_print_row_at(l, 3, 1, &row));
    ASSERT_FALSE(brd_print_row_at(l, 4, 0, &row));
    ASSERT_FALSE(brd_print_row_at(l, 0, 0, &row));
    brd_print_layout_destroy(l);
    close_doc(doc);
}

/* A relayout is built from the first layout's clone; it must report the
 * source content_version, not the clone's initial 0. */
UTEST_F(PrintFixture, RelayoutKeepsSourceVersion)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "a\nb\n");
    ASSERT_TRUE(doc != NULL);
    brd_doc_touch_content_range(doc, 0, 0);
    const uint32_t live = doc->content_version;
    ASSERT_TRUE(live != 0);

    BrdPrintGeom g = {40, 3, 4};
    BrdPrintLayout *l1 = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l1 != NULL);
    ASSERT_EQ(live, brd_print_content_version(l1));

    BrdPrintLayout *l2 = brd_print_layout_create(brd_print_layout_doc(l1),
                                                 &g, NULL,
                                                 test_vmem_ops());
    ASSERT_TRUE(l2 != NULL);
    ASSERT_EQ(live, brd_print_content_version(l2));

    brd_print_layout_destroy(l2);
    brd_print_layout_destroy(l1);
    close_doc(doc);
}

/* A trailing empty line spilling into a new page must not print a blank
 * sheet: "a\nb\nc\n" is four rows (a, b, c, empty) at three rows/page. */
UTEST_F(PrintFixture, TrailingEmptyRowDropsBlankPage)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "a\nb\nc\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {40, 3, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    ASSERT_EQ((uint64_t)4, brd_print_layout_rows(l));
    ASSERT_EQ((uint64_t)1, brd_print_page_count(l));
    BrdWrapRow row;
    ASSERT_TRUE(brd_print_row_at(l, 1, 2, &row));
    ASSERT_EQ(2, row.line);                  /* "c" */
    ASSERT_FALSE(brd_print_row_at(l, 2, 0, &row));
    brd_print_layout_destroy(l);
    close_doc(doc);
}

/* Empty rows that do not fill the next page keep it: page 2 still holds
 * "d" plus the trailing empty line. */
UTEST_F(PrintFixture, TrailingEmptyRowsKeepPartialPage)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "a\nb\nc\nd\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {40, 3, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    ASSERT_EQ((uint64_t)5, brd_print_layout_rows(l));
    ASSERT_EQ((uint64_t)2, brd_print_page_count(l));
    BrdWrapRow row;
    ASSERT_TRUE(brd_print_row_at(l, 2, 0, &row));
    ASSERT_EQ(3, row.line);                  /* "d" */
    ASSERT_TRUE(brd_print_row_at(l, 2, 1, &row));
    ASSERT_EQ(4, row.line);                  /* the trailing empty line */
    ASSERT_EQ(0u, row.end_byte - row.start_byte);
    brd_print_layout_destroy(l);
    close_doc(doc);
}

/* Whole trailing empty pages are dropped; the content page stays. */
UTEST_F(PrintFixture, TrailingEmptyPagesDropped)
{
    /* Two content lines plus four empty ones: six rows, three pages at
     * two rows/page, the two all-empty pages are dropped. */
    char text[16];
    size_t off = 0;
    text[off++] = 'a'; text[off++] = '\n';
    text[off++] = 'b'; text[off++] = '\n';
    for (int i = 0; i < 3; ++i)
        text[off++] = '\n';
    text[off] = 0;
    BrdDoc *doc = doc_from_text(utest_fixture->pool, text);
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {40, 2, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    ASSERT_EQ((uint64_t)6, brd_print_layout_rows(l));
    ASSERT_EQ((uint64_t)1, brd_print_page_count(l));
    BrdWrapRow row;
    ASSERT_TRUE(brd_print_row_at(l, 1, 1, &row));
    ASSERT_EQ(1, row.line);                  /* "b" */
    ASSERT_FALSE(brd_print_row_at(l, 2, 0, &row));
    brd_print_layout_destroy(l);
    close_doc(doc);
}

/* Every (page, index) row of the layout must equal the row at the flat
 * visual index of a fully measured reference wrap over the same
 * content. */
UTEST_F(PrintFixture, RowAtMatchesReferenceWrap)
{
    const char *text =
        "short line\n"
        "0123456789abcdef0123456789abcdef0123456789\n"
        "another short\n"
        "\xD0\x9F\xD1\x80\xD0\xBE\xD0\xB2\xD0\xB5\xD1\x80\xD0\xBA\xD0\xB0 "
        "\xE4\xBD\xA0\xE5\xA5\xBD 0123456 long line to wrap\n";
    BrdDoc *doc = doc_from_text(utest_fixture->pool, text);
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {11, 4, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);

    BrdWrap *ref = ref_wrap_make(doc, g.columns, g.tab_size);
    ASSERT_TRUE(ref != NULL);
    const uint64_t rows = brd_print_layout_rows(l);
    ASSERT_EQ(brd_wrap_total_rows(ref), rows);
    ASSERT_TRUE(rows > 0 && rows < 100);

    const uint64_t pages = brd_print_page_count(l);
    BrdWrapRow row, expect;
    for (uint64_t p = 1; p <= pages; ++p) {
        for (uint32_t i = 0; i < g.rows_per_page; ++i) {
            const uint64_t vrow = (p - 1) * g.rows_per_page + i;
            const bool have = vrow < rows;
            ASSERT_EQ(have, brd_print_row_at(l, p, i, &row));
            if (!have) continue;
            ASSERT_TRUE(ref_row_helper(ref, doc, vrow, &expect));
            ASSERT_EQ(expect.line, row.line);
            ASSERT_EQ(expect.row, row.row);
            ASSERT_EQ(expect.start_cell, row.start_cell);
            ASSERT_EQ(expect.end_cell, row.end_cell);
            ASSERT_EQ(expect.start_byte, row.start_byte);
            ASSERT_EQ(expect.end_byte, row.end_byte);
        }
    }
    brd_wrap_destroy(ref);
    brd_print_layout_destroy(l);
    close_doc(doc);
}

/* A tab-stop shift must move the wrap breaks: 10 letters + a trailing
 * tab at width 6 lands the stop at 12 (tab=4) or 16 (tab=8), giving 2
 * vs 3 rows for that line (ceil(12/6) vs ceil(16/6)). */
UTEST_F(PrintFixture, TabSizeChangesRowCounts)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool,
                                "abcdefghij\t\nsecond\nthird\n");
    ASSERT_TRUE(doc != NULL);

    BrdPrintGeom g4 = {6, 3, 4}, g8 = {6, 3, 8};
    BrdPrintLayout *l4 = make_layout(doc, &g4, NULL);
    BrdPrintLayout *l8 = make_layout(doc, &g8, NULL);
    ASSERT_TRUE(l4 != NULL && l8 != NULL);
    /* Oracle: the reference wrap with the same tab size. The tab-stop
     * shift must move the breaks, so the row counts differ. */
    BrdWrap *r4 = ref_wrap_make(doc, g4.columns, g4.tab_size);
    BrdWrap *r8 = ref_wrap_make(doc, g8.columns, g8.tab_size);
    ASSERT_TRUE(r4 != NULL && r8 != NULL);
    ASSERT_EQ(brd_wrap_total_rows(r4), brd_print_layout_rows(l4));
    ASSERT_EQ(brd_wrap_total_rows(r8), brd_print_layout_rows(l8));
    ASSERT_TRUE(brd_wrap_total_rows(r4) != brd_wrap_total_rows(r8));
    brd_wrap_destroy(r4);
    brd_wrap_destroy(r8);
    brd_print_layout_destroy(l4);
    brd_print_layout_destroy(l8);
    close_doc(doc);
}

/* The clone uses the print tab size for its own cell caches, not the
 * BrdDoc default. */
UTEST_F(PrintFixture, CloneUsesGeomTabSize)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "ab\t\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {20, 2, 8};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    BrdWrapRow row;
    ASSERT_TRUE(brd_print_row_at(l, 1, 0, &row));
    ASSERT_EQ(0, row.line);
    ASSERT_EQ(0u, row.start_cell);
    ASSERT_EQ(8u, row.end_cell);   /* "ab" + tab stop at cell 8 */
    brd_print_layout_destroy(l);
    close_doc(doc);
}

/* Edits do not reach the materialized snapshot: two layouts created
 * before an edit stay byte-identical row to row, the captured version
 * does not move, and a layout built after the edit sees the new
 * text. */
UTEST_F(PrintFixture, SnapshotIsolatedFromSourceEdits)
{
    const char *text = "alpha\nbeta\ngamma\ndelta";
    BrdDoc *doc = doc_from_text(utest_fixture->pool, text);
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {40, 2, 4};
    BrdPrintLayout *a = make_layout(doc, &g, NULL);
    BrdPrintLayout *b = make_layout(doc, &g, NULL);
    ASSERT_TRUE(a != NULL && b != NULL);
    const uint32_t v0 = doc->content_version;
    BrdWrapRow rows_before[4];
    const uint32_t line_len[4] = {5, 4, 5, 5};   /* alpha/beta/gamma/delta */
    for (uint32_t i = 0; i < 4; ++i) {
        ASSERT_TRUE(brd_print_row_at(a, 1 + i / 2, i % 2, &rows_before[i]));
        ASSERT_EQ(i, (uint32_t)rows_before[i].line);
        ASSERT_EQ((uint32_t)0, rows_before[i].start_byte);   /* per line */
        ASSERT_EQ(line_len[i], rows_before[i].end_byte);
    }

    /* Row 0 grows: "alpha" → a much longer word (same-line replace). */
    const BrdReplaceSpan span = {0, 0, 5,
                                 (const uint8_t *)"ALPHASURPRISE", 13};
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_replace_spans(doc, &span, 1, 0, 0, &ei));
    ASSERT_EQ(v0 + 1, doc->content_version);

    for (uint32_t i = 0; i < 4; ++i) {
        BrdWrapRow ra, rb;
        ASSERT_TRUE(brd_print_row_at(a, 1 + i / 2, i % 2, &ra));
        ASSERT_TRUE(brd_print_row_at(b, 1 + i / 2, i % 2, &rb));
        ASSERT_EQ(0, memcmp(&ra, &rb, sizeof ra));
        ASSERT_EQ(0, memcmp(&rows_before[i], &rb, sizeof rb));
    }
    ASSERT_EQ((uint64_t)4, brd_print_layout_rows(a));
    ASSERT_EQ((uint64_t)2, brd_print_page_count(a));
    ASSERT_EQ(v0, brd_print_content_version(a));
    brd_print_layout_destroy(a);
    brd_print_layout_destroy(b);

    /* Replacement visible only through a layout built after it: row 0
     * now spans 13 bytes; the other lines keep their lengths. */
    BrdPrintLayout *c = make_layout(doc, &g, NULL);
    ASSERT_TRUE(c != NULL);
    BrdWrapRow row;
    ASSERT_TRUE(brd_print_row_at(c, 1, 0, &row));
    ASSERT_EQ((uint32_t)13, row.end_byte);
    ASSERT_TRUE(brd_print_row_at(c, 1, 1, &row));
    ASSERT_EQ((uint32_t)4, row.end_byte);   /* "beta" unchanged */
    brd_print_layout_destroy(c);
    close_doc(doc);
}

/* The snapshot storage must not be tied to the source document's pool:
 * with the old shared pool the layout read freed memory here once the
 * document pool was destroyed (A1). */
UTEST_F(PrintFixture, LayoutOutlivesDocumentPool)
{
    (void)utest_fixture;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = doc_from_text(pool, "alpha\nbeta\ngamma\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {40, 2, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    ASSERT_EQ((uint64_t)4, brd_print_layout_rows(l));   /* trailing EOL row */
    ASSERT_EQ((uint64_t)2, brd_print_page_count(l));

    close_doc(doc);
    flo_pool_destroy(pool);

    ASSERT_EQ((uint64_t)4, brd_print_layout_rows(l));
    ASSERT_EQ((uint64_t)2, brd_print_page_count(l));
    BrdWrapRow row;
    ASSERT_TRUE(brd_print_row_at(l, 2, 0, &row));
    ASSERT_EQ(2, row.line);
    BrdLineBytes lb = brd_print_layout_line_bytes(l, 0);
    ASSERT_TRUE(lb.ptr != NULL);
    ASSERT_EQ(5u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "alpha", 5));
    brd_print_layout_destroy(l);
}

/* A layout build must materialize the clone directly: no snapshot blob
 * is written, and the clone still equals the blob the source produces. */
UTEST_F(PrintFixture, LayoutCloneMatchesSnapshot)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool,
                                "alpha\r\nbeta\ngamma\n");
    ASSERT_TRUE(doc != NULL);
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    static const uint8_t ins[] = "Z";
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 1, 1, ins, 1, &ei, &nr, &nc));

    const uint64_t writes_before = brd_snapshot_debug_write_count();
    BrdPrintGeom g = {40, 2, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    EXPECT_EQ(writes_before, brd_snapshot_debug_write_count());

    size_t src_len = 0, clone_len = 0;
    uint8_t *src_blob = brd_doc_snapshot(doc, &src_len);
    uint8_t *clone_blob = brd_doc_snapshot(brd_print_layout_doc(l),
                                           &clone_len);
    ASSERT_TRUE(src_blob != NULL && clone_blob != NULL);
    ASSERT_EQ(src_len, clone_len);
    ASSERT_EQ(0, memcmp(src_blob, clone_blob, src_len));
    free(src_blob);
    free(clone_blob);
    ASSERT_EQ(doc->content_version, brd_print_content_version(l));

    brd_print_layout_destroy(l);
    close_doc(doc);
}

/* Relayouts for another geometry share one immutable clone: the doc
 * pointer is the same and destroying one layout leaves the other. */
UTEST_F(PrintFixture, SnapshotSharedByLayouts)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "one\ntwo\nthree\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintSnapshot *snap =
        brd_print_layout_create_snapshot(doc, test_vmem_ops());
    ASSERT_TRUE(snap != NULL);
    BrdPrintGeom g1 = {10, 2, 4}, g2 = {20, 3, 4};
    BrdPrintLayout *l1 = brd_print_layout_measure(snap, &g1, NULL);
    BrdPrintLayout *l2 = brd_print_layout_measure(snap, &g2, NULL);
    ASSERT_TRUE(l1 != NULL && l2 != NULL);
    ASSERT_TRUE(brd_print_layout_doc(l1) == brd_print_layout_doc(l2));
    ASSERT_TRUE(brd_print_layout_doc(l1) == brd_print_snapshot_doc(snap));
    ASSERT_EQ(brd_print_snapshot_version(snap),
              brd_print_content_version(l1));
    ASSERT_EQ(doc->content_version, brd_print_snapshot_version(snap));

    brd_print_layout_destroy(l1);
    BrdWrapRow row;
    ASSERT_TRUE(brd_print_row_at(l2, 1, 0, &row));
    ASSERT_EQ(0, row.line);
    brd_print_snapshot_release(snap);
    ASSERT_TRUE(brd_print_layout_doc(l2) != NULL);
    ASSERT_TRUE(brd_print_row_at(l2, 1, 0, &row));
    brd_print_layout_destroy(l2);
    close_doc(doc);
}

/* The snapshot owns its clone and pool: the source document and its
 * pool may die before the layout is measured or used. */
UTEST_F(PrintFixture, SnapshotOutlivesSourceDocumentPool)
{
    (void)utest_fixture;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = doc_from_text(pool, "alpha\nbeta\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintSnapshot *snap =
        brd_print_layout_create_snapshot(doc, test_vmem_ops());
    ASSERT_TRUE(snap != NULL);
    close_doc(doc);
    flo_pool_destroy(pool);

    BrdPrintGeom g = {40, 2, 4};
    BrdPrintLayout *l = brd_print_layout_measure(snap, &g, NULL);
    ASSERT_TRUE(l != NULL);
    ASSERT_EQ((uint64_t)3, brd_print_layout_rows(l));
    BrdLineBytes lb = brd_print_layout_line_bytes(l, 0);
    ASSERT_TRUE(lb.ptr != NULL);
    ASSERT_EQ(5u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "alpha", 5));
    brd_print_layout_destroy(l);
    brd_print_snapshot_release(snap);
}

/* The shared clone has one tab size: a measure with another one is
 * refused (the cells/deriv caches would lie). */
UTEST_F(PrintFixture, MeasureRejectsOtherTab)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "ab\tcd\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintSnapshot *snap =
        brd_print_layout_create_snapshot(doc, test_vmem_ops());
    ASSERT_TRUE(snap != NULL);
    BrdPrintGeom g = {20, 2, 8};
    ASSERT_TRUE(brd_print_layout_measure(snap, &g, NULL) == NULL);
    g.tab_size = 4;
    BrdPrintLayout *l = brd_print_layout_measure(snap, &g, NULL);
    ASSERT_TRUE(l != NULL);
    brd_print_layout_destroy(l);
    brd_print_snapshot_release(snap);
    close_doc(doc);
}

/* The convenience constructor still owns a complete snapshot, and the
 * retained reference outlives the layout. */
UTEST_F(PrintFixture, LayoutCreateStillOwnsSnapshot)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "x\ny");
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {10, 1, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    BrdPrintSnapshot *snap = brd_print_layout_snapshot(l);
    ASSERT_TRUE(snap != NULL);
    ASSERT_TRUE(brd_print_snapshot_doc(snap) == brd_print_layout_doc(l));
    ASSERT_EQ(doc->content_version, brd_print_snapshot_version(snap));
    brd_print_layout_destroy(l);
    ASSERT_TRUE(brd_print_snapshot_doc(snap) != NULL);
    brd_print_snapshot_release(snap);
    close_doc(doc);
}

UTEST_F(PrintFixture, ContentVersionMatchesSource)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "x\ny");
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {10, 1, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    ASSERT_EQ(doc->content_version, brd_print_content_version(l));
    ASSERT_EQ((uint64_t)2, brd_print_layout_rows(l));
    ASSERT_EQ((uint64_t)2, brd_print_page_count(l));
    brd_print_layout_destroy(l);
    close_doc(doc);
}

struct HookState {
    int progress_calls;
    int cancel_after;   /* cancel when progress_calls >= cancel_after */
    uint64_t last_rows;
    bool monotonic;
};

static void hook_progress(void *ud, uint64_t rows)
{
    struct HookState *st = (struct HookState *)ud;
    if (st->progress_calls > 0 && rows < st->last_rows)
        st->monotonic = false;
    st->last_rows = rows;
    st->progress_calls++;
}

static int hook_cancel(void *ud)
{
    struct HookState *st = (struct HookState *)ud;
    (void)ud;
    return st->progress_calls >= st->cancel_after ? 1 : 0;
}

UTEST_F(PrintFixture, HooksProgressAndCancel)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool,
                                "one\ntwo\nthree\nfour\nfive\nsix\nseven\n"
                                "eight\nnine\nten");
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {6, 2, 4};

    struct HookState st = {0, 0, 0, true};
    BrdPrintHooks hooks;
    hooks.ud = &st; hooks.progress = hook_progress; hooks.cancelled = NULL;
    BrdPrintLayout *l = make_layout(doc, &g, &hooks);
    ASSERT_TRUE(l != NULL);
    ASSERT_TRUE(st.progress_calls >= 1);
    ASSERT_TRUE(st.monotonic);
    ASSERT_TRUE(st.last_rows <= brd_print_layout_rows(l));
    brd_print_layout_destroy(l);

    /* Immediate cancel: the 10-line doc measures in a single scan step,
     * so the hook has to abort on its first check (before any step). */
    struct HookState ct = {0, 0, 0, true};
    BrdPrintHooks chooks;
    chooks.ud = &ct;
    chooks.progress = hook_progress;
    chooks.cancelled = hook_cancel;
    BrdPrintLayout *lc = make_layout(doc, &g, &chooks);
    ASSERT_TRUE(lc == NULL);
    close_doc(doc);
}

/* Cancel and the latched wrap scan fail the measure but leave the
 * snapshot usable for another geometry. */
UTEST_F(PrintFixture, MeasureCancels)
{
    char text[128];
    memset(text, 'a', 100);
    text[100] = 0;
    BrdDoc *doc = doc_from_text(utest_fixture->pool, text);
    ASSERT_TRUE(doc != NULL);
    BrdPrintSnapshot *snap =
        brd_print_layout_create_snapshot(doc, test_vmem_ops());
    ASSERT_TRUE(snap != NULL);

    struct HookState st = {0, 0, 0, true};
    BrdPrintHooks hooks;
    hooks.ud = &st;
    hooks.progress = hook_progress;
    hooks.cancelled = hook_cancel;   /* cancels on the first check */
    BrdPrintGeom g = {10, 5, 4};
    ASSERT_TRUE(brd_print_layout_measure(snap, &g, &hooks) == NULL);

    brd_print_debug_wrap_budget(64);
    ASSERT_TRUE(brd_print_layout_measure(snap, &g, NULL) == NULL);
    brd_print_debug_wrap_budget(0);
    BrdPrintLayout *l = brd_print_layout_measure(snap, &g, NULL);
    ASSERT_TRUE(l != NULL);
    ASSERT_EQ((uint64_t)10, brd_print_layout_rows(l));
    brd_print_layout_destroy(l);
    brd_print_snapshot_release(snap);
    close_doc(doc);
}

UTEST_F(PrintFixture, RefusesLayoutWhenScanLatches)
{
    char text[128];
    memset(text, 'a', 100);
    text[100] = 0;
    BrdDoc *doc = doc_from_text(utest_fixture->pool, text);
    ASSERT_TRUE(doc != NULL);
    const BrdPrintGeom g = { 10, 5, 4 };

    brd_print_debug_wrap_budget(64);
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    brd_print_debug_wrap_budget(0);
    EXPECT_TRUE(l == NULL);   /* estimate rows would paginate wrong */
    if (l) brd_print_layout_destroy(l);

    l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    EXPECT_EQ((uint64_t)2, brd_print_page_count(l));
    brd_print_layout_destroy(l);
    close_doc(doc);
}

UTEST_F(PrintFixture, InvalidArgsNull)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "abc");
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom good = {10, 2, 4};
    ASSERT_TRUE(brd_print_layout_create(NULL, &good, NULL,
                                        test_vmem_ops()) == NULL);
    ASSERT_TRUE(brd_print_layout_create(doc, NULL, NULL,
                                        test_vmem_ops()) == NULL);
    ASSERT_TRUE(brd_print_layout_create(doc, &good, NULL, NULL) == NULL);
    BrdPrintGeom g;
    g = good; g.columns = 0;
    ASSERT_TRUE(make_layout(doc, &g, NULL) == NULL);
    g = good; g.rows_per_page = 0;
    ASSERT_TRUE(make_layout(doc, &g, NULL) == NULL);
    g = good; g.tab_size = 0;
    ASSERT_TRUE(make_layout(doc, &g, NULL) == NULL);
    /* The doc state is untouched by the refusals. */
    BrdPrintLayout *l = make_layout(doc, &good, NULL);
    ASSERT_TRUE(l != NULL);
    brd_print_layout_destroy(l);
    brd_print_layout_destroy(NULL);   /* no-op */
    close_doc(doc);
}

UTEST_F(PrintFixture, LayoutClampsTabSize)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "\tab\n\tcd");
    ASSERT_TRUE(doc != NULL);

    BrdPrintGeom maxg = { 6, 2, BRD_INDENT_TAB_SIZE_MAX };
    BrdPrintGeom huge = maxg;
    huge.tab_size = UINT32_MAX;
    BrdPrintLayout *lm = make_layout(doc, &maxg, NULL);
    BrdPrintLayout *lh = make_layout(doc, &huge, NULL);
    ASSERT_TRUE(lm != NULL);
    ASSERT_TRUE(lh != NULL);
    ASSERT_EQ((uint32_t)BRD_INDENT_TAB_SIZE_MAX,
              brd_print_layout_geom(lh).tab_size);
    ASSERT_EQ(brd_print_layout_rows(lm), brd_print_layout_rows(lh));
    ASSERT_EQ(brd_print_page_count(lm), brd_print_page_count(lh));

    /* A direct measure clamps too, and still refuses a tab that differs
     * from the snapshot's. */
    BrdPrintSnapshot *s = brd_print_layout_snapshot(lh);
    ASSERT_TRUE(s != NULL);
    BrdPrintLayout *l2 = brd_print_layout_measure(s, &huge, NULL);
    ASSERT_TRUE(l2 != NULL);
    brd_print_layout_destroy(l2);
    BrdPrintGeom other = huge;
    other.tab_size = 4;
    ASSERT_TRUE(brd_print_layout_measure(s, &other, NULL) == NULL);
    brd_print_snapshot_release(s);

    brd_print_layout_destroy(lh);
    brd_print_layout_destroy(lm);
    close_doc(doc);
}

/* Wide rows at width 6 wrap into 1–2 rows per line: check the page
 * math across many pages, plus the very first byte offset. */
UTEST_F(PrintFixture, ModeratePagination)
{
    char *text = (char *)malloc(2000 * 40 + 1);
    ASSERT_TRUE(text != NULL);
    char *p = text;
    for (int i = 0; i < 2000; ++i) {
        p += snprintf(p, (size_t)(text + 2000 * 40 - p),
                      "row %04d tail of the line here\n", i);
    }
    *p = 0;
    BrdDoc *doc = doc_from_text(utest_fixture->pool, text);
    free(text);
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {20, 17, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    const uint64_t rows = brd_print_layout_rows(l);
    ASSERT_TRUE(rows > 2000);            /* every line > 20 cells */
    const uint64_t pages = brd_print_page_count(l);
    ASSERT_EQ((rows + 16) / 17, pages);
    BrdWrapRow row;
    ASSERT_TRUE(brd_print_row_at(l, pages, 0, &row));
    ASSERT_TRUE(brd_print_row_at(l, pages, (uint32_t)((rows - 1) % 17),
                                 &row));
    ASSERT_FALSE(brd_print_row_at(l, pages + 1, 0, &row));
    ASSERT_TRUE(brd_print_row_at(l, 1, 0, &row));
    ASSERT_EQ((uint32_t)0, row.start_byte);
    brd_print_layout_destroy(l);
    close_doc(doc);
}

UTEST(PrintRange, AllPages)
{
    uint64_t first = 0, last = 0;
    ASSERT_TRUE(brd_print_resolve_range(5, NULL, &first, &last));
    ASSERT_EQ((uint64_t)1, first);
    ASSERT_EQ((uint64_t)5, last);

    const BrdPrintPageRange whole = { 2, 0 };
    ASSERT_TRUE(brd_print_resolve_range(5, &whole, &first, &last));
    ASSERT_EQ((uint64_t)1, first);
    ASSERT_EQ((uint64_t)5, last);

    ASSERT_TRUE(brd_print_resolve_range(1, NULL, &first, &last));
    ASSERT_EQ((uint64_t)1, first);
    ASSERT_EQ((uint64_t)1, last);
}

UTEST(PrintRange, ClampsToDocument)
{
    uint64_t first = 0, last = 0;
    BrdPrintPageRange r = { 2, 9 };
    ASSERT_TRUE(brd_print_resolve_range(5, &r, &first, &last));
    ASSERT_EQ((uint64_t)2, first);
    ASSERT_EQ((uint64_t)5, last);

    r.first = 0;
    r.last = 3;
    ASSERT_TRUE(brd_print_resolve_range(5, &r, &first, &last));
    ASSERT_EQ((uint64_t)1, first);
    ASSERT_EQ((uint64_t)3, last);

    r.first = 2;
    r.last = UINT32_MAX;
    ASSERT_TRUE(brd_print_resolve_range(5, &r, &first, &last));
    ASSERT_EQ((uint64_t)2, first);
    ASSERT_EQ((uint64_t)5, last);
}

UTEST(PrintRange, EmptyIntersection)
{
    uint64_t first = 77, last = 88;
    BrdPrintPageRange r = { 6, 9 };
    ASSERT_FALSE(brd_print_resolve_range(5, &r, &first, &last));
    ASSERT_EQ((uint64_t)0, first);
    ASSERT_EQ((uint64_t)0, last);

    r.first = 4;
    r.last = 2;
    ASSERT_FALSE(brd_print_resolve_range(5, &r, &first, &last));

    ASSERT_FALSE(brd_print_resolve_range(0, NULL, &first, &last));
    ASSERT_FALSE(brd_print_resolve_range(5, NULL, NULL, &last));
    ASSERT_FALSE(brd_print_resolve_range(5, NULL, &first, NULL));
}

/* ── lex spans of printable pages (brd_print_spans) ────────────────── */

UTEST_F(PrintFixture, PageSpansFromLex)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool,
                                "int a = 42; // k\nplain text\n");
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(BRD_LEX_ATTACH_OK, brd_lex_attach_ex(doc, BRD_LANG_CS));

    BrdPrintGeom g = {40, 4, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    BrdDoc *clone = brd_print_layout_doc(l);
    ASSERT_TRUE(clone != NULL);
    ASSERT_TRUE(brd_lex_state_id(clone) != 0);
    ASSERT_EQ(doc->line_count, clone->line_count);

    BrdPrintSpanStyle *spans = NULL;
    uint32_t n = 0;
    ASSERT_EQ((int)BRD_PRINT_SPANS_OK,
              (int)brd_print_page_spans(l, 1, &spans, &n));
    ASSERT_TRUE(n >= 3);   /* keyword/number/comment around `int a = 42;` */
    bool comment_found = false;
    uint32_t comment_off = 0, comment_len = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (spans[i].style == 2 && spans[i].line == 0) {   /* comment+1 */
            comment_found = true;
            comment_off = spans[i].byte_off;
            comment_len = spans[i].byte_len;
        }
        ASSERT_TRUE(spans[i].style >= 1);
        ASSERT_TRUE(spans[i].line >= 0);
    }
    ASSERT_TRUE(comment_found);

    /* Identity with a direct line_view against the clone. */
    const BrdLexSpan *raw = NULL;
    int rn = brd_lex_line_view(clone, 0, 0,
                               (uint32_t)brd_doc_line_len(clone, 0), &raw,
                               NULL);
    bool raw_match = false;
    for (int i = 0; i < rn; i++)
        if (raw[i].kind + 1u == 2 && raw[i].start == comment_off
            && raw[i].end - raw[i].start == comment_len)
            raw_match = true;
    ASSERT_TRUE(raw_match);
    free(spans);

    /* Out-of-range pages and NULL out parameters are errors. */
    spans = NULL;
    n = 123u;
    ASSERT_EQ((int)BRD_PRINT_SPANS_ERROR,
              (int)brd_print_page_spans(l, 99, &spans, &n));
    ASSERT_TRUE(spans == NULL);
    ASSERT_EQ(0u, n);
    uint32_t keep = 123u;
    ASSERT_EQ((int)BRD_PRINT_SPANS_ERROR,
              (int)brd_print_page_spans(l, 1, NULL, &keep));
    ASSERT_EQ(123u, keep);
    ASSERT_EQ((int)BRD_PRINT_SPANS_ERROR,
              (int)brd_print_page_spans(l, 1, &spans, NULL));

    /* Without a lexer: NO_LEXER, plain ink. */
    BrdDoc *plain = doc_from_text(utest_fixture->pool, "x\n");
    ASSERT_TRUE(plain != NULL);
    BrdPrintLayout *l2 = make_layout(plain, &g, NULL);
    ASSERT_TRUE(l2 != NULL);
    spans = NULL;
    n = 0;
    ASSERT_EQ((int)BRD_PRINT_SPANS_NO_LEXER,
              (int)brd_print_page_spans(l2, 1, &spans, &n));
    ASSERT_TRUE(spans == NULL);
    ASSERT_EQ(0u, n);
    brd_print_layout_destroy(l2);
    close_doc(plain);

    /* A lexer on plain/whitespace lines is OK, not an error; identifier
     * spans are legitimate and tabs must not produce out-of-page ones. */
    BrdDoc *plain_lex = doc_from_text(utest_fixture->pool,
                                      "plain text\n   \n\t\n");
    ASSERT_TRUE(plain_lex != NULL);
    ASSERT_EQ(BRD_LEX_ATTACH_OK, brd_lex_attach_ex(plain_lex, BRD_LANG_CS));
    BrdPrintLayout *l3 = make_layout(plain_lex, &g, NULL);
    ASSERT_TRUE(l3 != NULL);
    spans = NULL;
    n = 123u;
    ASSERT_EQ((int)BRD_PRINT_SPANS_OK,
              (int)brd_print_page_spans(l3, 1, &spans, &n));
    for (uint32_t i = 0; i < n; ++i) {
        ASSERT_TRUE(spans[i].style >= 1);
        ASSERT_TRUE(spans[i].line >= 0 && spans[i].line < 3);
    }
    free(spans);

    brd_print_layout_destroy(l3);
    close_doc(plain_lex);
    brd_print_layout_destroy(l);
    close_doc(doc);
}

/* A page requested before its predecessors must still see cross-line lex
 * state: the block comment opening on line 0 colors a far page, and the
 * page order does not matter (tier-A scan warm-up in brd_print_page_spans). */
UTEST_F(PrintFixture, FarPageFirstSeesBlockComment)
{
    const int kLines = 3001;   /* opening marker, 2999 fillers, closer */
    char *text = (char *)malloc((size_t)kLines * 4 + 8);
    ASSERT_TRUE(text != NULL);
    char *p = text;
    memcpy(p, "/*\n", 3);
    p += 3;
    for (int i = 1; i < kLines - 1; ++i) {
        memcpy(p, "x\n", 2);
        p += 2;
    }
    memcpy(p, "*/", 2);
    p += 2;
    *p = 0;

    BrdDoc *doc = doc_from_text(utest_fixture->pool, text);
    free(text);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(BRD_LEX_ATTACH_OK, brd_lex_attach_ex(doc, BRD_LANG_CS));

    BrdPrintGeom g = {20, 10, 4};   /* page 250 = lines 2490..2499 */
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    ASSERT_TRUE(brd_print_page_count(l) >= 251);

    BrdPrintSpanStyle *spans = NULL;
    uint32_t n = 0;
    ASSERT_EQ((int)BRD_PRINT_SPANS_OK,
              (int)brd_print_page_spans(l, 250, &spans, &n));
    int comment_lines = 0;
    for (int line = 2490; line <= 2499; ++line) {
        bool found = false;
        for (uint32_t i = 0; i < n; ++i)
            if (spans[i].style == 2 && spans[i].line == line)
                found = true;
        if (found) ++comment_lines;
    }
    ASSERT_EQ(10, comment_lines);
    free(spans);

    /* The scan warmed the prefix, so page 1 and a repeat of page 250 keep
     * their spans. */
    spans = NULL;
    n = 0;
    ASSERT_EQ((int)BRD_PRINT_SPANS_OK,
              (int)brd_print_page_spans(l, 1, &spans, &n));
    bool first_found = false;
    for (uint32_t i = 0; i < n; ++i)
        if (spans[i].style == 2 && spans[i].line == 0)
            first_found = true;
    ASSERT_TRUE(first_found);
    free(spans);

    spans = NULL;
    n = 0;
    ASSERT_EQ((int)BRD_PRINT_SPANS_OK,
              (int)brd_print_page_spans(l, 250, &spans, &n));
    uint32_t repeat = 0;
    for (uint32_t i = 0; i < n; ++i)
        if (spans[i].style == 2 && spans[i].line == 2490)
            repeat++;
    ASSERT_TRUE(repeat >= 1);
    free(spans);

    brd_print_layout_destroy(l);
    close_doc(doc);
}

/* ── row clusters (brd_print_row) ──────────────────────────────────── */

/* Every printed row equals the screen-side builder over the same slice:
 * cluster count, UTF-16 text and all cluster fields. The buffers are
 * zeroed first so the whole-struct compare sees equal padding (release
 * builds reuse stack garbage between the calls). */
UTEST_F(PrintFixture, RowClustersMatchGlyphsBuild)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool,
        "alpha beta gamma\ttab\n"
        "\xE4\xBD\xA0\xE5\xA5\xBD wide cjk\n"
        "cyrillic \xD1\x82\xD0\xB5\xD0\xBA\xD1\x81\xD1\x82 row\n"
        "escape \xC3\xA9 tail\n"
        "0123456789012345678901234567890123456789\n"
        "last\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {24, 4, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);

    const BrdPrintGeom geom = brd_print_layout_geom(l);
    ASSERT_EQ(24u, geom.columns);
    ASSERT_EQ(4u, geom.rows_per_page);
    ASSERT_EQ(4u, geom.tab_size);
    ASSERT_EQ((uint64_t)8, brd_print_layout_rows(l));   /* 7 + empty */
    ASSERT_EQ((uint64_t)2, brd_print_page_count(l));

    uint32_t built = 0;
    for (uint64_t page = 1; page <= brd_print_page_count(l); page++) {
        for (uint32_t index = 0; index < geom.rows_per_page; index++) {
            BrdWrapRow row;
            if (!brd_print_row_at(l, page, index, &row)) continue;
            BrdLineBytes lb = brd_print_layout_line_bytes(l, row.line);
            if (lb.len == 0) continue;   /* the trailing empty line    */
            ASSERT_TRUE(lb.ptr != NULL);
            ASSERT_TRUE(row.end_byte >= row.start_byte);
            ASSERT_TRUE(row.end_byte <= lb.len);
            const uint32_t len = row.end_byte - row.start_byte;
            if (len == 0) continue;

            uint16_t u16_ref[128], u16_out[128];
            BrdDisplayCluster cl_ref[64], cl_out[64];
            memset(cl_ref, 0, sizeof cl_ref);
            memset(cl_out, 0, sizeof cl_out);
            const uint32_t n_ref = brd_print_row_clusters(
                l, page, index, NULL, 0, u16_ref, 128, cl_ref, 64);
            const uint32_t n_out = brd_glyphs_build(
                lb.ptr + row.start_byte, len, (int)geom.tab_size,
                row.start_cell, false, u16_out, 128, cl_out, 64);
            ASSERT_EQ(n_out, n_ref);
            ASSERT_TRUE(n_ref > 0);
            const uint32_t u16_len =
                cl_ref[n_ref - 1].u16_off + cl_ref[n_ref - 1].u16_len;
            ASSERT_EQ(0, memcmp(u16_ref, u16_out,
                                sizeof u16_ref[0] * (size_t)u16_len));
            ASSERT_EQ(0, memcmp(cl_ref, cl_out,
                                sizeof cl_ref[0] * (size_t)n_ref));

            /* the cluster walk keeps monotone absolute cell columns */
            for (uint32_t i = 0; i + 1 < n_ref; i++)
                ASSERT_EQ(cl_ref[i].first_cell + cl_ref[i].cells,
                          cl_ref[i + 1].first_cell);
            built++;
        }
    }
    /* five one-row lines, the wrapped 40-column line (two rows); the
     * trailing empty line has no slice */
    ASSERT_EQ(7u, built);
    brd_print_layout_destroy(l);
    close_doc(doc);
}

/* Past the end and a NULL layout read as 0. So does the trailing empty
 * line, which is a row without a slice (brd_print_row_at tells the
 * cases apart), and a UTF-16 buffer that is too small. */
UTEST_F(PrintFixture, RowClustersStrictBounds)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool,
                                "l1\nl2\nl3\nl4\nl5\nl6\nl7\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {40, 3, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    /* the trailing EOL makes an eighth, empty line: it still wraps
     * into one printed row */
    ASSERT_EQ((uint64_t)8, brd_print_layout_rows(l));
    ASSERT_EQ((uint64_t)3, brd_print_page_count(l));

    uint16_t u16[64];
    BrdDisplayCluster cl[64];
    ASSERT_EQ(2u, brd_print_row_clusters(l, 3, 0, NULL, 0, u16, 64, cl, 64));
    ASSERT_EQ((uint16_t)'l', u16[0]);
    ASSERT_EQ((uint16_t)'7', u16[1]);

    BrdWrapRow row;
    ASSERT_TRUE(brd_print_row_at(l, 3, 1, &row));
    ASSERT_EQ(7, row.line);
    ASSERT_EQ(row.start_byte, row.end_byte);
    ASSERT_EQ(0u, brd_print_row_clusters(l, 3, 1, NULL, 0, u16, 64, cl, 64));

    ASSERT_FALSE(brd_print_row_at(l, 3, 2, &row));
    ASSERT_EQ(0u, brd_print_row_clusters(l, 3, 2, NULL, 0, u16, 64, cl, 64));
    ASSERT_EQ(0u, brd_print_row_clusters(l, 4, 0, NULL, 0, u16, 64, cl, 64));
    ASSERT_EQ(0u, brd_print_row_clusters(l, 0, 0, NULL, 0, u16, 64, cl, 64));
    ASSERT_EQ(0u, brd_print_row_clusters(NULL, 1, 0, NULL, 0, u16, 64, cl, 64));
    ASSERT_EQ(0u, brd_print_row_clusters(l, 1, 0, NULL, 0, u16, 1, cl, 64));
    brd_print_layout_destroy(l);
    close_doc(doc);
}

UTEST_F(PrintFixture, RowClustersEscapeDimPolicy)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool, "abc\xFF" "def\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {40, 2, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);
    uint16_t u16[64];
    BrdDisplayCluster cl[64];
    const uint32_t n = brd_print_row_clusters(l, 1, 0, NULL, 0,
                                              u16, 64, cl, 64);
    ASSERT_EQ(7u, n);
    uint32_t esc = UINT32_MAX;
    for (uint32_t i = 0; i < n; i++)
        if (cl[i].kind == BRD_CLUSTER_ESCAPE) { esc = i; break; }
    ASSERT_EQ(3u, esc);
    ASSERT_EQ(1u, (unsigned)cl[esc].dim);
    ASSERT_EQ(0x00D7, (int)u16[cl[esc].u16_off]);
    ASSERT_EQ(1u, (unsigned)cl[esc].cells);
    ASSERT_EQ(3u, cl[esc].first_cell);   /* after "abc" */
    ASSERT_EQ(3u, cl[esc].byte_off);
    brd_print_layout_destroy(l);
    close_doc(doc);
}

/* A cluster takes the style of the last span holding its first byte.
 * A span with a line applies to that clone line only, a negative line
 * to every row; a row built without spans resets every style. */
UTEST_F(PrintFixture, RowClustersApplySpanStyles)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool,
                                "abcdef ghij\nsecond line\nthird\n");
    ASSERT_TRUE(doc != NULL);
    BrdPrintGeom g = {40, 3, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);

    const BrdPrintSpanStyle spans[] = {
        {  0, 3, 2,  0, { 0, 0 } },   /* abc                 */
        {  3, 4, 3,  0, { 0, 0 } },   /* "def "              */
        {  2, 2, 4,  0, { 0, 0 } },   /* cd, over both above */
        {  0, 6, 5,  1, { 0, 0 } },   /* "second", line 1    */
        {  6, 5, 7, -1, { 0, 0 } },   /* bytes 6..10, any line */
    };
    const uint8_t want[3][11] = {
        { 2, 2, 4, 4, 3, 3, 7, 7, 7, 7, 7 },
        { 5, 5, 5, 5, 5, 5, 7, 7, 7, 7, 7 },
        { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    };
    const uint32_t lens[3] = { 11, 11, 5 };
    uint16_t u16[64];
    BrdDisplayCluster cl[64];
    for (uint32_t i = 0; i < 3; i++) {
        const uint32_t n = brd_print_row_clusters(
            l, 1, i, spans, (uint32_t)(sizeof spans / sizeof spans[0]),
            u16, 64, cl, 64);
        ASSERT_EQ(lens[i], n);
        for (uint32_t k = 0; k < n; k++) {
            ASSERT_EQ(k, cl[k].byte_off);   /* ASCII: a byte a cluster */
            ASSERT_EQ(want[i][k], cl[k].style);
        }
    }
    const uint32_t n = brd_print_row_clusters(l, 1, 0, NULL, 0,
                                              u16, 64, cl, 64);
    ASSERT_EQ(11u, n);
    for (uint32_t k = 0; k < n; k++)
        ASSERT_EQ(0u, (unsigned)cl[k].style);
    brd_print_layout_destroy(l);
    close_doc(doc);

    /* A span that starts before the row's slice still covers it: the
     * wrapped tail of a line reads the whole-line span. */
    BrdDoc *wide = doc_from_text(utest_fixture->pool, "abcdefgh");
    ASSERT_TRUE(wide != NULL);
    BrdPrintGeom wg = {6, 4, 4};
    BrdPrintLayout *wl = make_layout(wide, &wg, NULL);
    ASSERT_TRUE(wl != NULL);
    ASSERT_EQ((uint64_t)2, brd_print_layout_rows(wl));
    const BrdPrintSpanStyle whole = { 0, 8, 9, 0, { 0, 0 } };
    for (uint32_t i = 0; i < 2; i++) {
        BrdWrapRow row;
        ASSERT_TRUE(brd_print_row_at(wl, 1, i, &row));
        const uint32_t w = brd_print_row_clusters(wl, 1, i, &whole, 1,
                                                  u16, 64, cl, 64);
        ASSERT_EQ(row.end_byte - row.start_byte, w);
        for (uint32_t k = 0; k < w; k++) {
            ASSERT_EQ(9u, (unsigned)cl[k].style);
            ASSERT_EQ(row.start_cell + k, cl[k].first_cell);
        }
    }
    brd_print_layout_destroy(wl);
    close_doc(wide);
}

/* The lex spans of a page style the row through the same call. */
UTEST_F(PrintFixture, RowClustersTakeLexSpans)
{
    BrdDoc *doc = doc_from_text(utest_fixture->pool,
                                "int a = 42; // k\nplain text\n");
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(BRD_LEX_ATTACH_OK, brd_lex_attach_ex(doc, BRD_LANG_CS));
    BrdPrintGeom g = {40, 4, 4};
    BrdPrintLayout *l = make_layout(doc, &g, NULL);
    ASSERT_TRUE(l != NULL);

    BrdPrintSpanStyle *spans = NULL;
    uint32_t count = 0;
    ASSERT_EQ((int)BRD_PRINT_SPANS_OK,
              (int)brd_print_page_spans(l, 1, &spans, &count));
    ASSERT_TRUE(spans != NULL && count > 0);

    uint16_t u16[64];
    BrdDisplayCluster cl[64];
    const uint32_t n = brd_print_row_clusters(l, 1, 0, spans, count,
                                              u16, 64, cl, 64);
    ASSERT_EQ(16u, n);          /* "int a = 42; // k" */
    ASSERT_TRUE(cl[0].style >= 1 && cl[0].style != 2);   /* keyword    */
    ASSERT_EQ(2u, (unsigned)cl[12].style);   /* "// k": comment kind+1 */
    ASSERT_EQ(2u, (unsigned)cl[15].style);
    free(spans);
    brd_print_layout_destroy(l);
    close_doc(doc);
}

/* ── page fit (brd_print_geom_fit) ─────────────────────────────────── */

UTEST(PrintGeomFit, IntegerUnitsFloorAndReserveFooter)
{
    /* Letter at 600 dpi, cell 46 px, line 97 px, 8 DIP footer gap at
     * 600 dpi: 111 columns would need 5106 px; 67 rows would need the
     * footer band (floor(6503 / 97) without it). */
    const BrdPrintGeom g = brd_print_geom_fit(5100.0, 6600.0, 46.0, 97.0,
                                              50.0, 4u);
    ASSERT_EQ(110u, g.columns);
    ASSERT_EQ(66u, g.rows_per_page);
    ASSERT_EQ(4u, g.tab_size);

    /* the band is the caller's line_h + footer_gap: 45 px hold three
     * body rows under a 10 px line + 5 px footer, not four */
    const BrdPrintGeom band = brd_print_geom_fit(100.0, 45.0, 10.0, 10.0,
                                                 5.0, 4u);
    ASSERT_EQ(10u, band.columns);
    ASSERT_EQ(3u, band.rows_per_page);

    /* exact multiples stay exact */
    const BrdPrintGeom exact = brd_print_geom_fit(4600.0, 970.0, 46.0,
                                                  97.0, 0.0, 1u);
    ASSERT_EQ(100u, exact.columns);
    ASSERT_EQ(9u, exact.rows_per_page);
}

UTEST(PrintGeomFit, FractionalUnits)
{
    /* A4 imageable in DIPs (793.7 x 1122.5), cell 8.25, line 22.5, the
     * 8 DIP footer gap of the D2D path */
    const BrdPrintGeom g = brd_print_geom_fit(793.7, 1122.5, 8.25, 22.5,
                                              8.0, 4u);
    ASSERT_EQ(96u, g.columns);        /* 96.206 */
    ASSERT_EQ(48u, g.rows_per_page);  /* 1092 / 22.5 = 48.53 */
}

UTEST(PrintGeomFit, MinimumOneAndCap)
{
    /* below one unit, empty, negative, zero unit (infinite quotient)
     * and NaN all read as one column and one row */
    const double bad[][5] = {
        {   5.0,    5.0, 46.0, 97.0, 50.0 },
        {   0.0,    0.0, 46.0, 97.0, 50.0 },
        { -100.0, -100.0, 46.0, 97.0, 50.0 },
        { 5100.0, 6600.0,  0.0,  0.0, 50.0 },
        {   NAN,    NAN,  46.0, 97.0, 50.0 },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        const BrdPrintGeom g = brd_print_geom_fit(bad[i][0], bad[i][1],
                                                  bad[i][2], bad[i][3],
                                                  bad[i][4], 4u);
        ASSERT_EQ(1u, g.columns);
        ASSERT_EQ(1u, g.rows_per_page);
    }
    /* a page below line_h + footer_gap still gets its one row */
    const BrdPrintGeom short_page = brd_print_geom_fit(5100.0, 100.0,
                                                       46.0, 97.0, 50.0, 4u);
    ASSERT_EQ(110u, short_page.columns);
    ASSERT_EQ(1u, short_page.rows_per_page);

    const BrdPrintGeom huge = brd_print_geom_fit(4e9, 4e9, 1.0, 1.0, 0.0, 4u);
    ASSERT_EQ(BRD_PRINT_FIT_MAX, huge.columns);
    ASSERT_EQ(BRD_PRINT_FIT_MAX, huge.rows_per_page);
}

/* ── margins clamp (brd_print_margins_fit) ─────────────────────────── */

UTEST(PrintMargins, ZeroKeepsTheFit)
{
    const BrdPrintInsets none = brd_print_margins_fit(5100.0, 6600.0, 46.0,
                                                      97.0, 50.0, 0.0, 0.0);
    ASSERT_EQ(0.0, none.x);
    ASSERT_EQ(0.0, none.y);

    const BrdPrintGeom plain = brd_print_geom_fit(5100.0, 6600.0, 46.0,
                                                  97.0, 50.0, 4u);
    ASSERT_EQ(110u, plain.columns);
    ASSERT_EQ(66u, plain.rows_per_page);

    /* a typical margin shrinks both axes of the grid */
    const BrdPrintInsets m = brd_print_margins_fit(5100.0, 6600.0, 46.0,
                                                   97.0, 50.0, 460.0, 970.0);
    ASSERT_EQ(460.0, m.x);
    ASSERT_EQ(970.0, m.y);
    const BrdPrintGeom inset = brd_print_geom_fit(5100.0 - 2.0 * m.x,
                                                  6600.0 - 2.0 * m.y, 46.0,
                                                  97.0, 50.0, 4u);
    ASSERT_EQ(90u, inset.columns);
    ASSERT_EQ(46u, inset.rows_per_page);
}

UTEST(PrintMargins, ClampsToLeaveOneCellAndRow)
{
    const double w = 5100.0, h = 6600.0, cw = 46.0, lh = 97.0, gap = 50.0;
    const BrdPrintInsets m = brd_print_margins_fit(w, h, cw, lh, gap, 1.0e9,
                                                   1.0e9);
    ASSERT_EQ((w - cw) / 2.0, m.x);
    ASSERT_EQ((h - 2.0 * lh - gap) / 2.0, m.y);
    const BrdPrintGeom g = brd_print_geom_fit(w - 2.0 * m.x, h - 2.0 * m.y,
                                              cw, lh, gap, 4u);
    ASSERT_EQ(1u, g.columns);
    ASSERT_EQ(1u, g.rows_per_page);
}

/* At the clamp the body row ends before the footer band starts: the
 * band keeps its line_h and the gap, not just the forced minimum row. */
UTEST(PrintMargins, BodyAndFooterDoNotOverlapAtTheClamp)
{
    const double w = 5100.0, h = 6600.0, cw = 46.0, lh = 97.0, gap = 50.0;
    const BrdPrintInsets m = brd_print_margins_fit(w, h, cw, lh, gap, 1.0e9,
                                                   1.0e9);
    const double text_h = h - 2.0 * m.y;
    const BrdPrintGeom g = brd_print_geom_fit(w - 2.0 * m.x, text_h, cw, lh,
                                              gap, 4u);
    ASSERT_EQ(1u, g.rows_per_page);
    const double body_bottom = (double)g.rows_per_page * lh;
    const double footer_top = text_h - lh;
    ASSERT_TRUE(body_bottom <= footer_top);
    ASSERT_TRUE(footer_top + lh <= text_h + 1.0e-9);
}

UTEST(PrintMargins, DegenerateRectKeepsZeroInsets)
{
    const BrdPrintInsets narrow = brd_print_margins_fit(40.0, 6600.0, 46.0,
                                                        97.0, 50.0, 10.0,
                                                        10.0);
    ASSERT_EQ(0.0, narrow.x);   /* no room for a cell */
    ASSERT_EQ(10.0, narrow.y);  /* the axes are independent */

    const BrdPrintInsets low = brd_print_margins_fit(5100.0, 200.0, 46.0,
                                                     97.0, 50.0, 10.0, 10.0);
    ASSERT_EQ(10.0, low.x);
    ASSERT_EQ(0.0, low.y);      /* 2*line_h + footer_gap exceeds the height */
}

UTEST(PrintMargins, NonFiniteAndNegativeReadAsZero)
{
    const BrdPrintInsets nan = brd_print_margins_fit(5100.0, 6600.0, 46.0,
                                                     97.0, 50.0, NAN,
                                                     INFINITY);
    ASSERT_EQ(0.0, nan.x);
    ASSERT_EQ(0.0, nan.y);

    const BrdPrintInsets negative = brd_print_margins_fit(5100.0, 6600.0,
                                                          46.0, 97.0, 50.0,
                                                          -5.0, -7.0);
    ASSERT_EQ(0.0, negative.x);
    ASSERT_EQ(0.0, negative.y);

    const double bad[][5] = {
        { NAN, 6600.0, 46.0, 97.0, 50.0 },
        { 5100.0, INFINITY, 46.0, 97.0, 50.0 },
        { 5100.0, 6600.0, 0.0, 97.0, 50.0 },
        { 5100.0, 6600.0, -46.0, 97.0, 50.0 },
        { 5100.0, 6600.0, 46.0, 0.0, 50.0 },
        { 5100.0, 6600.0, 46.0, 97.0, -1.0 },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        const BrdPrintInsets m = brd_print_margins_fit(
            bad[i][0], bad[i][1], bad[i][2], bad[i][3], bad[i][4], 10.0,
            10.0);
        ASSERT_EQ(0.0, m.x);
        ASSERT_EQ(0.0, m.y);
    }
}

UTEST(PrintMargins, FractionalUnitsPassThrough)
{
    const BrdPrintInsets m = brd_print_margins_fit(793.7, 1122.5, 8.25,
                                                   22.5, 8.0, 56.7, 42.5);
    ASSERT_TRUE(fabs(m.x - 56.7) < 1.0e-12);
    ASSERT_TRUE(fabs(m.y - 42.5) < 1.0e-12);
}

UTEST_MAIN();
