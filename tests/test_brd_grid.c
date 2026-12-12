/*
 * tests/test_brd_grid.c — cluster map, slicing, UTF-16 conversion and
 * pixel/column arithmetic. Pure-core: no DirectWrite, spans are synthetic.
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_grid.h"
#include "core/brd_cluster.h"
#include "core/brd_sesc.h"
#include "test_vmem.h"
#include "test_asset_paths.h"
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
    brd_deriv_debug_set_watermark(0);
    brd_deriv_debug_set_byte_budget(0);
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

#ifdef _DEBUG
/* A range delete must drop the deriv of EVERY removed line, not only of
 * the activated ones: a rendered clean line carries a cluster map too.
 * The CRT debug heap makes the leak visible as a net allocation. */
UTEST_F(GridFixture, range_delete_frees_clean_line_deriv)
{
    _CrtMemState s0, s1, diff;
    _CrtMemCheckpoint(&s0);

    uint8_t *raw = (uint8_t *)malloc(15);
    ASSERT_TRUE(raw != NULL);
    static const char k_text[] = "aaa\r\nbbb\r\nccc";
    memcpy(raw, k_text, sizeof k_text);
    raw[sizeof k_text] = 0;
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
}
#endif

UTEST_F(GridFixture, deriv_ensure_short_line_stays_null)
{
    insert_line(utest_fixture->doc, "short");
    BrdLine *line = brd_doc_line(utest_fixture->doc, 0);
    ASSERT_TRUE(line != NULL);
    ASSERT_TRUE(line->deriv == NULL);
    ASSERT_TRUE(brd_deriv_ensure(utest_fixture->doc, 0, 5) == NULL);
    ASSERT_TRUE(line->deriv == NULL);
}

/* ── eviction ──────────────────────────────────────────────────────── */

/* Multi-row docs come from a file blob: insert_bytes does not split
 * rows. Plain helpers: no utest asserts outside test bodies. */
static char *rows_blob(int rows)
{
    char *buf = (char *)malloc((size_t)rows * 3 + 1);
    char *p = buf;
    for (int r = 0; r < rows; r++) {
        *p++ = (char)('a' + r % 26);
        *p++ = (char)('a' + (r / 26) % 26);
        if (r + 1 < rows) *p++ = '\n';
    }
    *p = 0;
    return buf;
}

static BrdDoc *doc_from_text(struct GridFixture *fx, const char *text,
                             BrdFile **out_file)
{
    size_t len = strlen(text);
    uint8_t *raw = (uint8_t *)malloc(len);
    memcpy(raw, text, len);
    BrdFile *f = brd_file_from_mem(raw, (uint32_t)len);
    if (!f) {
        free(raw);
        *out_file = NULL;
        return NULL;
    }
    *out_file = f;
    return brd_doc_from_file(f, fx->pool);
}

static void paint_rows(BrdDoc *doc, int rows)
{
    for (int r = 0; r < rows; r++)
        (void)brd_grid_ensure_map(doc, r, 0, 1);
}

UTEST_F(GridFixture, evict_below_watermark_noop)
{
    char *text = rows_blob(8);
    BrdFile *file = NULL;
    BrdDoc *doc = doc_from_text(utest_fixture, text, &file);
    free(text);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(8, doc->line_count);
    paint_rows(doc, 8);
    ASSERT_EQ(8, doc->deriv_count);

    BrdDerivBand band = { 0, 7 };
    ASSERT_EQ(0, brd_doc_deriv_evict(doc, &band, 1, 1000));
    ASSERT_EQ(8, doc->deriv_count);

    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST_F(GridFixture, evict_frees_outside_keeps_inside)
{
    char *text = rows_blob(1000);
    BrdFile *file = NULL;
    BrdDoc *doc = doc_from_text(utest_fixture, text, &file);
    free(text);
    ASSERT_TRUE(doc != NULL);
    paint_rows(doc, 1000);
    ASSERT_EQ(1000, doc->deriv_count);

    brd_deriv_debug_set_watermark(4);
    BrdDerivBand band = { 400, 599 };
    int first_kept = band.first - BRD_DERIV_EVICT_MARGIN;   /* 144 */
    int last_kept  = band.last + BRD_DERIV_EVICT_MARGIN;    /* 855 */
    int evicted = brd_doc_deriv_evict(doc, &band, 1, 100000);
    ASSERT_EQ(1000 - (last_kept - first_kept + 1), evicted);
    ASSERT_EQ(last_kept - first_kept + 1, doc->deriv_count);

    for (int r = 0; r < first_kept; r++)
        ASSERT_TRUE(brd_doc_line(doc, r)->deriv == NULL);
    for (int r = first_kept; r <= last_kept; r++)
        ASSERT_TRUE(brd_doc_line(doc, r)->deriv != NULL);

    /* an evicted row rebuilds to the same map */
    BrdDeriv *d = brd_grid_ensure_map_whole(doc, 0);
    ASSERT_TRUE(d != NULL);
    uint32_t off = 0, len = 0;
    brd_grid_slice(d, 0, 2, 0, &off, &len);
    ASSERT_EQ(0u, off);
    ASSERT_EQ(2u, len);

    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST_F(GridFixture, evict_keeps_long_lines)
{
    static char big[BRD_DERIV_EVICT_MAX_BYTES + 2];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = 0;

    /* 400 short rows, then the long one (65537 bytes, windowed map) */
    char *text = rows_blob(400);
    size_t n = strlen(text);
    char *tail = (char *)realloc(text, n + strlen(big) + 2);
    ASSERT_TRUE(tail != NULL);
    text = tail;
    text[n] = '\n';
    memcpy(text + n + 1, big, strlen(big) + 1);

    BrdFile *file = NULL;
    BrdDoc *doc = doc_from_text(utest_fixture, text, &file);
    free(text);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(401, doc->line_count);
    paint_rows(doc, 401);
    ASSERT_EQ(401, doc->deriv_count);

    brd_deriv_debug_set_watermark(4);
    BrdDerivBand band = { 0, 0 };
    int evicted = brd_doc_deriv_evict(doc, &band, 1, 100000);
    /* rows 257..399 fall outside the margin; row 400 is past the byte
     * threshold and must survive the sweep */
    ASSERT_EQ(143, evicted);
    ASSERT_EQ(258, doc->deriv_count);
    for (int r = 257; r < 400; r++)
        ASSERT_TRUE(brd_doc_line(doc, r)->deriv == NULL);
    ASSERT_TRUE(brd_doc_line(doc, 400)->deriv != NULL);

    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST_F(GridFixture, evict_budget_respected_and_resumes)
{
    char *text = rows_blob(1000);
    BrdFile *file = NULL;
    BrdDoc *doc = doc_from_text(utest_fixture, text, &file);
    free(text);
    ASSERT_TRUE(doc != NULL);
    paint_rows(doc, 1000);
    ASSERT_EQ(1000, doc->deriv_count);

    brd_deriv_debug_set_watermark(4);
    BrdDerivBand band = { 400, 599 };
    ASSERT_EQ(0, brd_doc_deriv_evict(doc, &band, 1, 0));
    ASSERT_EQ(1, brd_doc_deriv_evict(doc, &band, 1, 1));
    ASSERT_EQ(999, doc->deriv_count);

    int total = 1;
    /* 21 batches of 50 examined rows: one full cycle plus extra; a batch
     * inside the kept band returns 0 without being done */
    for (int i = 0; i < 21; i++)
        total += brd_doc_deriv_evict(doc, &band, 1, 50);
    int first_kept = band.first - BRD_DERIV_EVICT_MARGIN;
    int last_kept  = band.last + BRD_DERIV_EVICT_MARGIN;
    ASSERT_EQ(1000 - (last_kept - first_kept + 1), total);
    ASSERT_EQ(last_kept - first_kept + 1, doc->deriv_count);
    ASSERT_TRUE(brd_doc_line(doc, 0)->deriv == NULL);
    ASSERT_TRUE(brd_doc_line(doc, 500)->deriv != NULL);

    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST_F(GridFixture, evict_then_edit_rebuilds_correct_map)
{
    char *text = rows_blob(600);
    BrdFile *file = NULL;
    BrdDoc *doc = doc_from_text(utest_fixture, text, &file);
    free(text);
    ASSERT_TRUE(doc != NULL);
    paint_rows(doc, 600);
    ASSERT_EQ(600, doc->deriv_count);

    brd_deriv_debug_set_watermark(4);
    BrdDerivBand band = { 500, 599 };
    brd_doc_deriv_evict(doc, &band, 1, 100000);

    /* edit two evicted rows, near the top and mid-file */
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"X", 1, &ei, &nr, &nc);
    brd_doc_insert_bytes(doc, 100, 0, (const uint8_t *)"Y", 1, &ei, &nr, &nc);

    BrdDeriv *d = brd_grid_ensure_map_whole(doc, 0);
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(d->whole);
    uint32_t off = 0, len = 0;
    brd_grid_slice(d, 0, 3, 0, &off, &len);
    ASSERT_EQ(0u, off);
    ASSERT_EQ(3u, len);

    d = brd_grid_ensure_map_whole(doc, 100);
    ASSERT_TRUE(d != NULL);
    brd_grid_slice(d, 0, 3, 0, &off, &len);
    ASSERT_EQ(0u, off);
    ASSERT_EQ(3u, len);
    ASSERT_EQ(3u, brd_grid_line_cells(doc, 100));

    brd_doc_close(doc);
    brd_file_close(file);
}

/* ── byte budget ───────────────────────────────────────────────────── */

/* `rows` lines of `len` 'x' bytes: whole-line maps (len stays under
 * BRD_GRID_LINE_LIMIT), so every settled row costs the same. */
static BrdDoc *long_rows_doc(struct GridFixture *fx, int rows, size_t len,
                             BrdFile **out_file)
{
    size_t total = (size_t)rows * len + (size_t)rows;
    char *buf = (char *)malloc(total + 1);
    if (!buf) {
        *out_file = NULL;
        return NULL;
    }
    char *p = buf;
    for (int r = 0; r < rows; r++) {
        memset(p, 'x', len);
        p += len;
        if (r + 1 < rows) *p++ = '\n';
    }
    *p = 0;
    BrdDoc *doc = doc_from_text(fx, buf, out_file);
    free(buf);
    return doc;
}

static uint64_t sum_deriv_bytes(BrdDoc *doc)
{
    uint64_t sum = 0;
    for (int r = 0; r < doc->line_count; r++) {
        BrdLine *line = brd_doc_line(doc, r);
        if (line->deriv) sum += brd_deriv_bytes(line->deriv);
    }
    return sum;
}

/* The counter is the exact sizeof sum of the live maps; an edit clears
 * the entries but keeps the capacity, so the bytes do not move. */
UTEST_F(GridFixture, deriv_bytes_counts_live_maps)
{
    BrdFile *file = NULL;
    BrdDoc *doc = long_rows_doc(utest_fixture, 200, 2000, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(200, doc->line_count);
    ASSERT_TRUE(brd_doc_deriv_bytes(doc) == 0);

    paint_rows(doc, 200);
    ASSERT_EQ(200, doc->deriv_count);
    BrdDeriv *first = brd_doc_line(doc, 0)->deriv;
    ASSERT_TRUE(first != NULL);
    uint64_t per = brd_deriv_bytes(first);
    ASSERT_TRUE(per > 2000u * sizeof(BrdCmapEntry));
    ASSERT_TRUE(brd_doc_deriv_bytes(doc) == per * (uint64_t)doc->line_count);
    ASSERT_TRUE(brd_doc_deriv_bytes(doc) == sum_deriv_bytes(doc));

    uint64_t before = brd_doc_deriv_bytes(doc);
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"X", 1, &ei, &nr, &nc);
    ASSERT_TRUE(brd_doc_deriv_bytes(doc) == before);

    /* dropping a line releases its map and its bytes */
    ASSERT_TRUE(brd_doc_delete_range(doc, 0, 0, 1, 0, &ei));
    ASSERT_EQ(199, doc->line_count);
    ASSERT_EQ(199, doc->deriv_count);
    ASSERT_TRUE(brd_doc_deriv_bytes(doc) == before - per);
    ASSERT_TRUE(brd_doc_deriv_bytes(doc) == sum_deriv_bytes(doc));

    brd_doc_close(doc);
    brd_file_close(file);
}

/* Over the byte budget the sweep evicts every deriv outside the visible
 * band even though the row watermark is far from reached; the kept band
 * fits under the cap, so the counter lands below it. */
UTEST_F(GridFixture, deriv_byte_budget_evicts_far_rows)
{
    BrdFile *file = NULL;
    BrdDoc *doc = long_rows_doc(utest_fixture, 600, 2000, &file);
    ASSERT_TRUE(doc != NULL);
    paint_rows(doc, 600);
    ASSERT_EQ(600, doc->deriv_count);

    uint64_t per = brd_deriv_bytes(brd_doc_line(doc, 0)->deriv);
    /* exactly the band's own bytes: the sweep can reach the cap only by
     * freeing every row outside the band */
    uint64_t budget = (uint64_t)(BRD_DERIV_EVICT_MARGIN + 1) * per;
    ASSERT_TRUE(brd_doc_deriv_bytes(doc) > budget);
    brd_deriv_debug_set_byte_budget(budget);

    BrdDerivBand band = { 0, 0 };
    int evicted = brd_doc_deriv_evict(doc, &band, 1, 100000);
    ASSERT_EQ(600 - (BRD_DERIV_EVICT_MARGIN + 1), evicted);
    ASSERT_EQ(BRD_DERIV_EVICT_MARGIN + 1, doc->deriv_count);
    ASSERT_TRUE(brd_doc_deriv_bytes(doc) <= budget);
    ASSERT_TRUE(brd_doc_deriv_bytes(doc) == sum_deriv_bytes(doc));
    ASSERT_TRUE(brd_doc_line(doc, 0)->deriv != NULL);
    ASSERT_TRUE(brd_doc_line(doc, BRD_DERIV_EVICT_MARGIN)->deriv != NULL);
    ASSERT_TRUE(brd_doc_line(doc, BRD_DERIV_EVICT_MARGIN + 1)->deriv == NULL);
    ASSERT_TRUE(brd_doc_line(doc, 599)->deriv == NULL);

    /* an evicted row rebuilds lazily and the counter follows */
    BrdDeriv *d = brd_grid_ensure_map_whole(doc, 599);
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(d->whole);
    ASSERT_EQ(BRD_DERIV_EVICT_MARGIN + 2, doc->deriv_count);
    ASSERT_TRUE(brd_doc_deriv_bytes(doc) == sum_deriv_bytes(doc));

    /* releasing everything zeroes the counter */
    brd_deriv_debug_set_byte_budget(1);
    (void)brd_doc_deriv_evict(doc, NULL, 0, 100000);
    ASSERT_EQ(0, doc->deriv_count);
    ASSERT_TRUE(brd_doc_deriv_bytes(doc) == 0);

    brd_doc_close(doc);
    brd_file_close(file);
}

/* Rows over BRD_DERIV_EVICT_MAX_BYTES keep their windowed maps, so a
 * document made of long lines can stay above the byte budget after a
 * full sweep: accepted, their per-row cost is bounded by the window. */
UTEST_F(GridFixture, deriv_byte_budget_surrenders_on_long_lines)
{
    static char big[BRD_DERIV_EVICT_MAX_BYTES + 2];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = 0;

    char *text = rows_blob(300);
    size_t n = strlen(text);
    char *tail = (char *)realloc(text, n + strlen(big) + 2);
    ASSERT_TRUE(tail != NULL);
    text = tail;
    text[n] = '\n';
    memcpy(text + n + 1, big, strlen(big) + 1);

    BrdFile *file = NULL;
    BrdDoc *doc = doc_from_text(utest_fixture, text, &file);
    free(text);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(301, doc->line_count);
    paint_rows(doc, 301);

    brd_deriv_debug_set_byte_budget(1024);
    (void)brd_doc_deriv_evict(doc, NULL, 0, 301);

    ASSERT_EQ(1, doc->deriv_count);
    ASSERT_TRUE(brd_doc_line(doc, 300)->deriv != NULL);
    for (int r = 0; r < 300; r++)
        ASSERT_TRUE(brd_doc_line(doc, r)->deriv == NULL);
    ASSERT_TRUE(brd_doc_deriv_bytes(doc) > 1024);
    ASSERT_TRUE(brd_doc_deriv_bytes(doc) == sum_deriv_bytes(doc));

    brd_doc_close(doc);
    brd_file_close(file);
}

#ifdef _DEBUG
/* Eviction must actually free the settled maps: after the sweep and the
 * doc close the CRT debug heap shows no net allocation. */
UTEST_F(GridFixture, evict_returns_heap_to_baseline)
{
    _CrtMemState s0, s1, diff;
    _CrtMemCheckpoint(&s0);

    char *text = rows_blob(600);
    BrdFile *file = NULL;
    BrdDoc *doc = doc_from_text(utest_fixture, text, &file);
    free(text);
    ASSERT_TRUE(doc != NULL);
    paint_rows(doc, 600);

    brd_deriv_debug_set_watermark(4);
    BrdDerivBand band = { 500, 599 };
    while (brd_doc_deriv_evict(doc, &band, 1, 100) > 0) {}

    brd_doc_close(doc);
    brd_file_close(file);
    _CrtMemCheckpoint(&s1);
    ASSERT_EQ(0, _CrtMemDifference(&diff, &s0, &s1));
}
#endif

UTEST_F(GridFixture, cell_of_col_rejects_continuation_checkpoint)
{
    insert_line(utest_fixture->doc, "a\xC3\xA9" "b");
    ASSERT_TRUE(brd_grid_ensure_map_whole(utest_fixture->doc, 0) != NULL);
    /* byte 2 is the continuation byte of U+00E9 */
    brd_deriv_note_cell(utest_fixture->doc, 0, 2, 1);
    uint32_t kb, kc;
    ASSERT_FALSE(brd_deriv_known_cell(utest_fixture->doc, 0, &kb, &kc));
    ASSERT_EQ(2u, brd_grid_cell_of_col(utest_fixture->doc, 0, 3));
}

UTEST_F(GridFixture, cell_of_col_invalid_row_reads_nothing)
{
    insert_line(utest_fixture->doc, "abc");
    ASSERT_EQ(0u, brd_grid_cell_of_col(utest_fixture->doc, -1, 2));
    ASSERT_EQ(0u, brd_grid_cell_of_col(utest_fixture->doc, 1, 2));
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

UTEST_F(GridFixture, cluster_at_cell_tab)
{
    BrdDoc *doc = utest_fixture->doc;
    insert_line(doc, "a\tb");

    BrdGridCluster cl;
    ASSERT_TRUE(brd_grid_cluster_at_cell(doc, 0, 0, &cl));
    ASSERT_EQ(0u, cl.byte_off);
    ASSERT_EQ(0u, cl.first_cell);
    ASSERT_EQ(1u, cl.cells);
    ASSERT_EQ((int)BRD_CLUSTER_NORMAL, (int)cl.kind);

    for (int cell = 1; cell <= 3; cell++) {
        ASSERT_TRUE(brd_grid_cluster_at_cell(doc, 0, cell, &cl));
        ASSERT_EQ(1u, cl.byte_off);
        ASSERT_EQ(1u, cl.byte_len);
        ASSERT_EQ(1u, cl.first_cell);
        ASSERT_EQ(3u, cl.cells);
        ASSERT_EQ((int)BRD_CLUSTER_TAB, (int)cl.kind);
    }

    ASSERT_TRUE(brd_grid_cluster_at_cell(doc, 0, 4, &cl));
    ASSERT_EQ(2u, cl.byte_off);
    ASSERT_EQ(4u, cl.first_cell);
    ASSERT_EQ(1u, cl.cells);
    ASSERT_FALSE(brd_grid_cluster_at_cell(doc, 0, 5, &cl));
    ASSERT_FALSE(brd_grid_cluster_at_cell(doc, 0, -1, &cl));
    ASSERT_FALSE(brd_grid_cluster_at_cell(doc, 1, 0, &cl));
}

UTEST_F(GridFixture, cluster_at_cell_wide)
{
    BrdDoc *doc = utest_fixture->doc;
    insert_line(doc, "\xE4\xBD\xA0x");       /* 你x */

    BrdGridCluster cl;
    for (int cell = 0; cell <= 1; cell++) {
        ASSERT_TRUE(brd_grid_cluster_at_cell(doc, 0, cell, &cl));
        ASSERT_EQ(0u, cl.byte_off);
        ASSERT_EQ(3u, cl.byte_len);
        ASSERT_EQ(0u, cl.first_cell);
        ASSERT_EQ(2u, cl.cells);
        ASSERT_EQ((int)BRD_CLUSTER_NORMAL, (int)cl.kind);
    }
    ASSERT_TRUE(brd_grid_cluster_at_cell(doc, 0, 2, &cl));
    ASSERT_EQ(3u, cl.byte_off);
    ASSERT_EQ(2u, cl.first_cell);
    ASSERT_EQ(1u, cl.cells);
    ASSERT_FALSE(brd_grid_cluster_at_cell(doc, 0, 3, &cl));
}

UTEST_F(GridFixture, tab_size_is_capped)
{
    BrdDoc *doc = utest_fixture->doc;
    insert_line(doc, "a\tb");
    brd_doc_set_tab_size(doc, 100);
    ASSERT_EQ(BRD_INDENT_TAB_SIZE_MAX, doc->tab_size);
    ASSERT_EQ(17u, brd_grid_line_cells(doc, 0));
}

UTEST_F(GridFixture, tab_size_drives_map_cells)
{
    BrdDoc *doc = utest_fixture->doc;
    insert_line(doc, "a\tb");
    ASSERT_EQ(5u, brd_grid_line_cells(doc, 0));

    brd_doc_set_tab_size(doc, 8);
    ASSERT_EQ(9u, brd_grid_line_cells(doc, 0));
    BrdDeriv *d = brd_grid_ensure_map_whole(doc, 0);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(3u, d->count);
    ASSERT_EQ(1u, d->clusters[1].first_cell);
    ASSERT_EQ(7u, d->clusters[1].cells);
    ASSERT_EQ(8u, d->clusters[2].first_cell);

    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 3, (const uint8_t *)"x", 1,
                                     &ei, &nr, &nc));
    ASSERT_EQ(10u, brd_grid_line_cells(doc, 0));

    brd_doc_set_tab_size(doc, 2);
    ASSERT_EQ(4u, brd_grid_line_cells(doc, 0));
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
    brd_cells_recompute_max(utest_fixture->doc);
    ASSERT_EQ(3u, utest_fixture->doc->max_cells);

    ASSERT_EQ(2u, brd_grid_cell_of_col(utest_fixture->doc, 0, 3));
    ASSERT_EQ(0u, brd_grid_col_of_cell(utest_fixture->doc, 0, 0));
    ASSERT_EQ(3u, brd_grid_col_of_cell(utest_fixture->doc, 0, 1));
    ASSERT_EQ(3u, brd_grid_col_of_cell(utest_fixture->doc, 0, 2));
    ASSERT_EQ(6u, brd_grid_col_of_cell(utest_fixture->doc, 0, 3));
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
    brd_cells_recompute_max(utest_fixture->doc);
    ASSERT_EQ(9u, utest_fixture->doc->max_cells);
}

/* Cyrillic A + JP flag + Cyrillic BE + CJK cat + Cyrillic VE + fire + Cyrillic GHE: cells 1-2-1-2-1-2-1 */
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

/* Cyrillic A, CJK, Cyrillic BE, CJK, Cyrillic VE: Cyrillic columns stay on cells 0 / 7 / 14 */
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
    /* Russian "Privet" + waving hand + CJK = 6 + 2 + 6 cells */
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

UTEST_F(GridFixture, whole_map_only_within_line_limit)
{
    static char at_limit[BRD_GRID_LINE_LIMIT + 1];
    memset(at_limit, 'x', BRD_GRID_LINE_LIMIT);
    at_limit[BRD_GRID_LINE_LIMIT] = 0;
    insert_line(utest_fixture->doc, at_limit);

    BrdDeriv *d = brd_grid_ensure_map_whole(utest_fixture->doc, 0);
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(d->whole);
    ASSERT_EQ((uint32_t)BRD_GRID_LINE_LIMIT, d->count);
}

UTEST_F(GridFixture, seeded_short_window_is_not_whole)
{
    /* A short line (< BRD_GRID_LINE_LIMIT) seeded from an earlier window
     * is still a windowed map. It used to be marked whole before the
     * walk, which let map_covers() skip the missing prefix and
     * cell_to_byte(0) read clusters[-1]. The seed here comes from a map
     * built for a wrap row (the realistic producer on short lines). */
    BrdDoc *doc = utest_fixture->doc;
    char buf[4001];
    memset(buf, 'a', sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = 0;
    insert_line(doc, buf);

    BrdDeriv *seed = brd_grid_ensure_map_seeded(doc, 0, 1600, 100, 1600, 1600);
    ASSERT_TRUE(seed != NULL);
    ASSERT_FALSE(seed->whole);

    BrdDeriv *win = brd_grid_ensure_map(doc, 0, 3000, 100);
    ASSERT_TRUE(win != NULL);
    ASSERT_FALSE(win->whole);
    ASSERT_GT(win->clusters[0].first_cell, 0u);
    ASSERT_TRUE(win->clusters[0].first_cell <= 3000u);
    ASSERT_EQ(UINT32_MAX, brd_grid_cell_to_byte(win, 0));
    ASSERT_EQ(UINT32_MAX, brd_grid_char_col(win, 500));

    BrdDeriv *whole = brd_grid_ensure_map_whole(doc, 0);
    ASSERT_TRUE(whole != NULL);
    ASSERT_TRUE(whole->whole);
    ASSERT_EQ(0u, whole->clusters[0].first_cell);
    ASSERT_EQ(0u, brd_grid_cell_to_byte(whole, 0));
    ASSERT_EQ(500u, brd_grid_char_col(whole, 500));
}

UTEST_F(GridFixture, long_line_whole_map_is_refused)
{
    static char long_line[20001];
    memset(long_line, 'x', 20000);
    long_line[20000] = 0;
    insert_line(utest_fixture->doc, long_line);

    BrdDeriv *w = brd_grid_ensure_map(utest_fixture->doc, 0, 15000, 100);
    ASSERT_TRUE(w != NULL);
    ASSERT_FALSE(w->whole);
    uint32_t count = w->count;
    uint32_t first_cell = w->clusters[0].first_cell;
    ASSERT_GT(first_cell, 0u);
    ASSERT_EQ(UINT32_MAX, brd_grid_char_col(w, 15000));

    ASSERT_TRUE(brd_grid_ensure_map_whole(utest_fixture->doc, 0) == NULL);

    BrdDeriv *again = brd_grid_ensure_map(utest_fixture->doc, 0, 15000, 100);
    ASSERT_TRUE(again == w);          /* the renderer window is untouched */
    ASSERT_EQ(count, again->count);
    ASSERT_EQ(first_cell, again->clusters[0].first_cell);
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

UTEST_F(GridFixture, col_of_cell_mega_line_stays_bounded)
{
    /* 30 KB line, a tab at byte 100 (+3 cells): the goal-anchored window
     * resolves cells without a whole-line cells walk. */
    char buf[30001];
    memset(buf, 'x', sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = 0;
    buf[100] = '\t';
    insert_line(utest_fixture->doc, buf);
    BrdDoc *doc = utest_fixture->doc;

    ASSERT_EQ(0u, brd_grid_col_of_cell(doc, 0, 0));

    BrdGridWalkStats w0, w1;
    brd_grid_debug_walk_stats(&w0);
    ASSERT_EQ(5u, brd_grid_col_of_cell(doc, 0, 5));
    ASSERT_EQ(20000u, brd_grid_col_of_cell(doc, 0, 20003));
    brd_grid_debug_walk_stats(&w1);
    ASSERT_EQ((uint64_t)0,
              w1.line_cells_clusters - w0.line_cells_clusters);

    /* Past the end: clamped once the count or the window proves it. */
    ASSERT_EQ(30000u, brd_grid_col_of_cell(doc, 0, 30010));
    ASSERT_EQ(30000u, brd_grid_col_of_cell(doc, 0, 40000));
}

UTEST_F(GridFixture, col_of_cell_stale_mega_line_refuses)
{
    /* 500 KB line; the end-of-line tab leaves the cell count stale and
     * beyond the walk budget: the count must refuse, not walk the line. */
    const uint32_t n = 500000;
    char *buf = (char *)malloc(n + 1);
    ASSERT_TRUE(buf != NULL);
    memset(buf, 'x', n);
    buf[n] = 0;
    insert_line(utest_fixture->doc, buf);
    free(buf);
    BrdDoc *doc = utest_fixture->doc;

    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, (int)n,
                                     (const uint8_t *)"\t", 1,
                                     &ei, &nr, &nc));
    ASSERT_TRUE((brd_doc_line(doc, 0)->flags & BRD_LF_CELLS_STALE) != 0);

    BrdGridWalkStats w0, w1;
    brd_grid_debug_walk_stats(&w0);
    /* The goal window lies past the line; with the count unknown the
     * answer is "unresolved", not a silent line end. */
    ASSERT_EQ(UINT32_MAX, brd_grid_col_of_cell(doc, 0, 1000000));
    brd_grid_debug_walk_stats(&w1);
    ASSERT_EQ((uint64_t)0,
              w1.line_cells_clusters - w0.line_cells_clusters);

    /* An in-line cell still resolves from the same stale line. */
    ASSERT_EQ(5u, brd_grid_col_of_cell(doc, 0, 5));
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

static uint8_t *read_asset(const char *name, size_t *out_len)
{
    char full[512];
    *out_len = 0;
    if (!asset_find_path(name, full, sizeof full)) return NULL;
    FILE *f = fopen(full, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return NULL; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 2);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf); fclose(f); return NULL;
    }
    fclose(f);
    buf[sz] = buf[sz + 1] = 0;
    *out_len = (size_t)sz;
    return buf;
}

UTEST(grid, sample_minified_asset_windows_and_slices)
{
    size_t len = 0;
    uint8_t *raw = read_asset("sample_minified.js", &len);
    ASSERT_TRUE(raw != NULL);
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

/* Same walk as brd_grid_cell_of_col, without landmarks: the reference the
 * landmark-seeded answer must match. */
static uint32_t walk_cell_of_col(BrdDoc *doc, int row, uint32_t col)
{
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    uint32_t off = 0, cell = 0;
    while (off < col) {
        BrdCluster c;
        if (!brd_cluster_next(lb.ptr, lb.len, off, BRD_TAB_SIZE, cell, &c))
            break;
        uint32_t step_start = cell;
        off  += c.byte_len;
        cell += c.cells;
        if (off > col) return step_start;
    }
    return cell;
}

/* An edit before a tab makes the cell shift non-uniform: landmarks between
 * the edit and the tab must be dropped, not moved by the final delta. */
UTEST_F(GridFixture, EditBeforeTabDropsStaleLandmarks)
{
    const uint32_t pre = 40000;
    uint32_t len = pre + 1 + 3;                 /* a^pre, TAB, "bbb" */
    uint8_t *raw = (uint8_t *)malloc(len + 2);
    ASSERT_TRUE(raw != NULL);
    memset(raw, 'a', pre);
    raw[pre] = '\t';
    memcpy(raw + pre + 1, "bbb", 3);
    raw[len] = 0;
    raw[len + 1] = 0;
    BrdFile *file = brd_file_from_mem(raw, len);
    ASSERT_TRUE(file != NULL);
    BrdDoc *doc = brd_doc_from_file(file, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);

    /* a window past the 32768-cell milestone records landmarks; a bare
     * cell_of_col call does not create the deriv */
    BrdDeriv *d = brd_grid_ensure_map(doc, 0, pre - 1000, 100);
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(d->mark_count > 0);

    /* one cell inserted before the tab: between edit and tab cells move by
     * +1, after the tab the closing-up tab stop cancels it (delta 0) */
    BrdEditInfo ei; int nr, nc;
    brd_doc_insert_bytes(doc, 0, 10, (const uint8_t *)"q", 1, &ei, &nr, &nc);

    /* between the landmark and the tab the local shift (+1) differs from
     * the final delta (0); past the tab the tab stop absorbs the error, so
     * only the pre-tab columns expose a stale landmark */
    const uint32_t cols[] = { 33000, 35000, 39000 };
    for (size_t i = 0; i < sizeof cols / sizeof cols[0]; i++) {
        uint32_t want = walk_cell_of_col(doc, 0, cols[i]);
        ASSERT_EQ(want, brd_grid_cell_of_col(doc, 0, cols[i]));
    }

    brd_doc_close(doc);
    brd_file_close(file);
}

/* ── per-line (byte, cell) checkpoint ───────────────────────────────── */

static void fill_long_line(int *utest_result, BrdDoc *doc, uint32_t len)
{
    static char text[40001];
    memset(text, 'a', sizeof text - 1);
    text[sizeof text - 1] = 0;
    ASSERT_TRUE(len < sizeof text);
    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)text, len,
                                     &ei, &nr, &nc));
}

/* A checkpoint lives per line: an edit on another row must not drop it,
 * and it must seed the walk even when the cluster map is version-stale. */
UTEST_F(GridFixture, CheckpointSurvivesUnrelatedEdit)
{
    BrdDoc *doc = utest_fixture->doc;
    fill_long_line(utest_result, doc, 40000);
    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_enter(doc, 0, 40000, &ei, &nr, &nc));
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 1, 0, (const uint8_t *)"z", 1,
                                     &ei, &nr, &nc));
    brd_deriv_note_cell(doc, 0, 30000, 30000);

    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 1, 0, (const uint8_t *)"q", 1,
                                     &ei, &nr, &nc));
    uint32_t kb, kc;
    ASSERT_TRUE(brd_deriv_known_cell(doc, 0, &kb, &kc));
    ASSERT_EQ(30000u, kb);
    ASSERT_EQ(30000u, kc);
    ASSERT_EQ(30005u, brd_grid_cell_of_col(doc, 0, 30005));
    brd_grid_debug_walk_stats(&g1);
    ASSERT_TRUE(g1.cell_of_col_clusters - g0.cell_of_col_clusters <= 5);
}

/* Insert a tab at the end (the doc must resolve the absolute cell), then
 * edit before it: the checkpoint shifts by bytes/cells and the end query
 * still answers without a line walk. */
UTEST_F(GridFixture, CheckpointTranslatesTabEdit)
{
    BrdDoc *doc = utest_fixture->doc;
    fill_long_line(utest_result, doc, 40000);
    brd_deriv_note_cell(doc, 0, 40000, 40000);
    BrdEditInfo ei;
    int nr, nc;

    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 40000, (const uint8_t *)"\t", 1,
                                     &ei, &nr, &nc));
    ASSERT_EQ(40004u, brd_grid_line_cells(doc, 0));
    brd_grid_debug_walk_stats(&g1);
    ASSERT_EQ(0u, (uint32_t)(g1.cell_of_col_clusters
                             - g0.cell_of_col_clusters));

    /* append "bbb" after the tab; a tab-free edit after the tab must not
     * resolve a cell, then the end checkpoint shifts on an insert/undo */
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 40001, (const uint8_t *)"bbb", 3,
                                     &ei, &nr, &nc));
    ASSERT_EQ(40007u, brd_grid_line_cells(doc, 0));
    brd_deriv_note_cell(doc, 0, 40004, 40007);
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 40002, (const uint8_t *)"x", 1,
                                     &ei, &nr, &nc));
    ASSERT_EQ(40008u, brd_grid_line_cells(doc, 0));

    BrdLine *line = brd_doc_line(doc, 0);
    line->cells = BRD_CELLS_UNKNOWN;
    line->flags |= BRD_LF_CELLS_STALE;
    brd_grid_debug_walk_stats(&g0);
    ASSERT_EQ(40008u, brd_grid_cell_of_col(doc, 0, 40005));
    brd_grid_debug_walk_stats(&g1);
    ASSERT_EQ(0u, (uint32_t)(g1.cell_of_col_clusters
                             - g0.cell_of_col_clusters));
    ASSERT_EQ(0u, (uint32_t)(g1.line_cells_walks - g0.line_cells_walks));

    /* undo the insert: the checkpoint translates back to the new end */
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    line = brd_doc_line(doc, 0);
    line->cells = BRD_CELLS_UNKNOWN;
    line->flags |= BRD_LF_CELLS_STALE;
    brd_grid_debug_walk_stats(&g0);
    ASSERT_EQ(40007u, brd_grid_cell_of_col(doc, 0, 40004));
    brd_grid_debug_walk_stats(&g1);
    ASSERT_EQ(0u, (uint32_t)(g1.cell_of_col_clusters
                             - g0.cell_of_col_clusters));
    ASSERT_EQ(0u, (uint32_t)(g1.line_cells_walks - g0.line_cells_walks));
}

/* Structural edits move content without note_edit: a checkpoint past the
 * cut must not seed later queries. The deletion case is observable: a
 * kept (unshifted) checkpoint would answer 24000 instead of 24500. */
UTEST_F(GridFixture, CheckpointStructuralInvalidation)
{
    BrdDoc *doc = utest_fixture->doc;
    fill_long_line(utest_result, doc, 40000);
    BrdEditInfo ei;
    int nr, nc;
    uint32_t kb, kc;

    brd_deriv_note_cell(doc, 0, 30000, 30000);
    ASSERT_TRUE(brd_doc_enter(doc, 0, 35000, &ei, &nr, &nc));  /* split */
    ASSERT_TRUE(brd_deriv_known_cell(doc, 0, &kb, &kc));
    ASSERT_EQ(30000u, kb);
    ASSERT_TRUE(brd_doc_enter(doc, 0, 10000, &ei, &nr, &nc));  /* past ck */
    ASSERT_TRUE(!brd_deriv_known_cell(doc, 0, &kb, &kc) || kb <= 10000);

    /* line 1 is a^25000; deleting 500 bytes before its checkpoint must
       not leave the old (unshifted) boundary in place */
    brd_deriv_note_cell(doc, 1, 20000, 20000);
    ASSERT_TRUE(brd_doc_delete_range(doc, 1, 10000, 1, 10500, &ei));
    uint32_t kb2, kc2;
    ASSERT_TRUE(!brd_deriv_known_cell(doc, 1, &kb2, &kc2) || kb2 != 20000);
}

static bool doc_set_line(BrdDoc *doc, const uint8_t *text, uint32_t len)
{
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    return brd_doc_insert_bytes(doc, 0, 0, text, len, &ei, &nr, &nc);
}

/* A shifted checkpoint must not seed a walk: the insert moves bytes past
 * the checkpoint without translating its cell. */
UTEST_F(GridFixture, CheckpointInsertBlockForgetsShiftedTail)
{
    static const uint8_t blob[] = { 1, 0, 0, 0, 1, 0, 0, 0, 'x',
                                    BRD_EOL_NONE };
    enum { HEAD = 29998, TAIL = 10002 };
    uint8_t *text = (uint8_t *)malloc(HEAD + 1 + TAIL);
    ASSERT_TRUE(text != NULL);
    memset(text, 'a', HEAD);
    text[HEAD] = '\t';
    memset(text + HEAD + 1, 'a', TAIL);

    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(doc_set_line(doc, text, HEAD + 1 + TAIL));
    free(text);

    /* tab 4: the tab at byte 29998 spans cells 29998..29999, so byte
     * 30000 (an 'a') starts at cell 30001 */
    brd_deriv_note_cell(doc, 0, 30000, 30001);
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_block(doc, 0, HEAD - 1, blob, sizeof blob,
                                     &ei, &nr, &nc));
    /* one byte in: the tab now spans 29999..29999, byte 30000 -> 30000 */
    ASSERT_EQ(30000u, brd_grid_cell_of_col(doc, 0, 30000));

    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    brd_deriv_note_cell(doc, 0, 30000, 30001);
    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(30000u, brd_grid_cell_of_col(doc, 0, 30000));
    brd_doc_close(doc);
}

/* A checkpoint before the insertion point describes untouched bytes and
 * stays valid. */
UTEST_F(GridFixture, CheckpointInsertBlockKeepsPrefix)
{
    static const uint8_t blob[] = { 1, 0, 0, 0, 1, 0, 0, 0, 'x',
                                    BRD_EOL_NONE };
    uint8_t *text = (uint8_t *)malloc(40000);
    ASSERT_TRUE(text != NULL);
    memset(text, 'a', 40000);
    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(doc_set_line(doc, text, 40000));
    free(text);

    brd_deriv_note_cell(doc, 0, 20000, 20000);
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_block(doc, 0, 29997, blob, sizeof blob,
                                     &ei, &nr, &nc));
    uint32_t kb, kc;
    ASSERT_TRUE(brd_deriv_known_cell(doc, 0, &kb, &kc));
    ASSERT_EQ(20000u, kb);
    ASSERT_EQ(20000u, brd_grid_cell_of_col(doc, 0, 20000));
    brd_doc_close(doc);
}

/* Extend and VS16 at the checkpoint join the preceding cluster; the
 * checkpoint is no longer a boundary. */
UTEST_F(GridFixture, CheckpointJoiningMarkInvalidates)
{
    static const struct { const char *seq; uint32_t len; } k_joins[] = {
        { "\xCC\x81", 2 },        /* U+0301 COMBINING ACUTE ACCENT */
        { "\xEF\xB8\x8F", 3 },    /* U+FE0F VARIATION SELECTOR-16 */
    };
    for (size_t c = 0; c < sizeof k_joins / sizeof k_joins[0]; c++) {
        uint8_t *text = (uint8_t *)malloc(40000);
        ASSERT_TRUE(text != NULL);
        memset(text, 'a', 40000);
        BrdDoc *doc = brd_doc_new(utest_fixture->pool);
        ASSERT_TRUE(doc != NULL);
        ASSERT_TRUE(doc_set_line(doc, text, 40000));
        free(text);

        brd_deriv_note_cell(doc, 0, 20000, 20000);
        BrdEditInfo ei;
        int nr = 0, nc = 0;
        ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 20000,
                                         (const uint8_t *)k_joins[c].seq,
                                         k_joins[c].len, &ei, &nr, &nc));
        uint32_t kb, kc;
        ASSERT_FALSE(brd_deriv_known_cell(doc, 0, &kb, &kc));
        ASSERT_EQ(20000u, brd_grid_cell_of_col(doc, 0,
                                               20000 + k_joins[c].len));
        brd_doc_close(doc);
    }
}

/* A ZWJ between two pictographs extends the left cluster; a checkpoint
 * at the ZWJ byte is inside it. */
UTEST_F(GridFixture, CheckpointEmojiZwjInvalidates)
{
    static const char emoji[] = "\xF0\x9F\x98\x80";   /* U+1F600 */
    static const char joined[] = "\xE2\x80\x8D" "\xF0\x9F\x98\x80";
    uint8_t *text = (uint8_t *)malloc(sizeof emoji - 1 + 40000);
    ASSERT_TRUE(text != NULL);
    memcpy(text, emoji, sizeof emoji - 1);
    memset(text + sizeof emoji - 1, 'a', 40000);
    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(doc_set_line(doc, text, sizeof emoji - 1 + 40000));
    free(text);

    brd_deriv_note_cell(doc, 0, 4, brd_grid_cell_of_col(doc, 0, 4));
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 4, (const uint8_t *)joined,
                                     sizeof joined - 1, &ei, &nr, &nc));
    uint32_t kb, kc;
    ASSERT_FALSE(brd_deriv_known_cell(doc, 0, &kb, &kc));
    ASSERT_EQ(0u, brd_grid_cell_of_col(doc, 0, 4));
    brd_doc_close(doc);
}

/* The second regional indicator of a flag pair is inside the pair
 * cluster, whatever the single-RI width is. */
UTEST_F(GridFixture, CheckpointRegionalIndicatorInvalidates)
{
    static const char ri_a[] = "\xF0\x9F\x87\xA6";   /* U+1F1E6 */
    static const char ri_b[] = "\xF0\x9F\x87\xA7";   /* U+1F1E7 */
    uint8_t *text = (uint8_t *)malloc(20000 + 4 + 20000);
    ASSERT_TRUE(text != NULL);
    memset(text, 'a', 20000);
    memcpy(text + 20000, ri_a, 4);
    memset(text + 20004, 'a', 20000);
    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(doc_set_line(doc, text, 40004));
    free(text);

    brd_deriv_note_cell(doc, 0, 20004, brd_grid_cell_of_col(doc, 0, 20004));
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 20004, (const uint8_t *)ri_b, 4,
                                     &ei, &nr, &nc));
    uint32_t kb, kc;
    ASSERT_FALSE(brd_deriv_known_cell(doc, 0, &kb, &kc));
    ASSERT_EQ(20000u, brd_grid_cell_of_col(doc, 0, 20004));
    brd_doc_close(doc);
}

/* rebuild_map used to seed from the checkpoint directly, bypassing the
 * boundary check. */
UTEST_F(GridFixture, CheckpointRebuildSeedValidated)
{
    uint8_t *text = (uint8_t *)malloc(40000);
    ASSERT_TRUE(text != NULL);
    memset(text, 'a', 40000);
    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(doc_set_line(doc, text, 40000));
    free(text);

    brd_deriv_note_cell(doc, 0, 20000, 20000);
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 20000,
                                     (const uint8_t *)"\xCC\x81", 2,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(brd_grid_ensure_map(doc, 0, 25000, 100) != NULL);
    ASSERT_EQ(25998u, brd_grid_cell_of_col(doc, 0, 26000));
    brd_doc_close(doc);
}

/* A line-end checkpoint has no byte to classify: reading cp_at there
 * would leave the line. Byte 0 is a valid boundary even before Extend. */
UTEST_F(GridFixture, CheckpointLineBounds)
{
    uint8_t *text = (uint8_t *)malloc(40000);
    ASSERT_TRUE(text != NULL);
    memset(text, 'a', 40000);
    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(doc_set_line(doc, text, 40000));
    free(text);
    ASSERT_TRUE(brd_deriv_ensure(doc, 0, 40000) != NULL);
    ASSERT_EQ(40000u, brd_grid_line_cells(doc, 0));
    uint32_t kb, kc;
    ASSERT_TRUE(brd_deriv_known_cell(doc, 0, &kb, &kc));
    ASSERT_EQ(40000u, kb);
    ASSERT_EQ(40000u, kc);
    brd_doc_close(doc);

    static const uint8_t lead[] = { 0xCC, 0x81 };
    uint8_t *lead_text = (uint8_t *)malloc(sizeof lead + 40000);
    ASSERT_TRUE(lead_text != NULL);
    memcpy(lead_text, lead, sizeof lead);
    memset(lead_text + sizeof lead, 'a', 40000);
    doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(doc_set_line(doc, lead_text, sizeof lead + 40000));
    free(lead_text);
    brd_deriv_note_cell(doc, 0, 0, 0);
    ASSERT_TRUE(brd_deriv_known_cell(doc, 0, &kb, &kc));
    ASSERT_EQ(0u, kb);
    brd_doc_close(doc);
}

/* Changing the tab size changes the metric of every landmark. */
UTEST_F(GridFixture, TabChangeDropsLandmarks)
{
    enum { PAIRS = 20000 };
    uint8_t *text = (uint8_t *)malloc(PAIRS * 2);
    ASSERT_TRUE(text != NULL);
    for (int i = 0; i < PAIRS; i++) {
        text[2 * i] = 'a';
        text[2 * i + 1] = '\t';
    }
    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(doc_set_line(doc, text, PAIRS * 2));
    free(text);

    brd_doc_set_tab_size(doc, 8);
    BrdDeriv *d = brd_grid_ensure_map(doc, 0, 150000, 100);
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(d->mark_count > 0);
    uint32_t version = doc->content_version;

    brd_doc_set_tab_size(doc, 4);
    ASSERT_EQ(version, doc->content_version);
    ASSERT_EQ(78000u, brd_grid_cell_of_col(doc, 0, 39000));

    d = brd_grid_ensure_map(doc, 0, 70000, 100);
    ASSERT_TRUE(d != NULL);
    int found = -1;
    for (uint32_t i = 0; i < d->count; i++)
        if (d->clusters[i].byte_off == 35000) found = (int)i;
    ASSERT_TRUE(found >= 0);
    ASSERT_EQ(70000u, d->clusters[found].first_cell);
    ASSERT_EQ(80000u, brd_grid_line_cells(doc, 0));
    brd_doc_close(doc);
}

/* Marks recorded after one change must not survive a return to the old
 * size: d->tab_size alone cannot describe a mixed list. */
UTEST_F(GridFixture, TabRevertDropsMarks)
{
    enum { PAIRS = 20000 };
    uint8_t *text = (uint8_t *)malloc(PAIRS * 2);
    ASSERT_TRUE(text != NULL);
    for (int i = 0; i < PAIRS; i++) {
        text[2 * i] = 'a';
        text[2 * i + 1] = '\t';
    }
    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(doc_set_line(doc, text, PAIRS * 2));
    free(text);

    brd_doc_set_tab_size(doc, 8);
    ASSERT_TRUE(brd_grid_ensure_map(doc, 0, 150000, 100) != NULL);
    brd_doc_set_tab_size(doc, 4);
    ASSERT_EQ(78000u, brd_grid_cell_of_col(doc, 0, 39000));
    brd_doc_set_tab_size(doc, 8);
    ASSERT_EQ(156000u, brd_grid_cell_of_col(doc, 0, 39000));
    brd_doc_close(doc);
}


/* Regression for the landmark translation: stable_byte is in NEW byte
 * coordinates, so the shifted (not the old) byte decides. */
UTEST_F(GridFixture, NoteEditDropsStaleMarkBeforeStable)
{
    BrdDoc *doc = utest_fixture->doc;
    fill_long_line(utest_result, doc, 40000);
    BrdDeriv *d = brd_grid_ensure_map(doc, 0, 39000, 100);
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(d->mark_count > 0);

    d->marks[0].byte = 32780;
    d->marks[0].cell = 32780;
    d->mark_count = 1;
    d->version = doc->content_version - 1;
    brd_deriv_note_edit(doc, 0, 10, 10, 0, -10, 32780);
    ASSERT_EQ(0u, d->mark_count);            /* 32770 < stable */

    d->marks[0].byte = 32800;
    d->marks[0].cell = 32800;
    d->mark_count = 1;
    d->version = doc->content_version - 1;
    brd_deriv_note_edit(doc, 0, 10, 10, 0, -10, 32780);
    ASSERT_EQ(1u, d->mark_count);            /* 32790 >= stable */
    ASSERT_EQ(32790u, d->marks[0].byte);
    ASSERT_EQ(32790u, d->marks[0].cell);
}

UTEST_F(GridFixture, BoundedLineCellsRefusesStaleMegaLine)
{
    const uint32_t n = 200000;
    uint8_t *raw = (uint8_t *)malloc(n + 2);
    ASSERT_TRUE(raw != NULL);
    memset(raw, 'a', n);
    raw[n - 1] = '\t';
    raw[n] = 0;
    raw[n + 1] = 0;
    BrdFile *file = brd_file_from_mem(raw, n);
    ASSERT_TRUE(file != NULL);
    BrdDoc *doc = brd_doc_from_file(file, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);

    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 100000,
                                     (const uint8_t *)"\t", 1,
                                     &ei, &nr, &nc));
    ASSERT_TRUE((brd_doc_line(doc, 0)->flags & BRD_LF_CELLS_STALE) != 0);

    uint32_t cells = 0;
    ASSERT_FALSE(brd_grid_line_cells_bounded(doc, 0, 1024, &cells));
    ASSERT_FALSE(brd_grid_line_cells_bounded(doc, 0, BRD_GRID_MARK_CELLS,
                                             &cells));

    BrdGridWalkStats w0, w1;
    brd_grid_debug_walk_stats(&w0);
    BrdGridCluster cl;
    ASSERT_TRUE(brd_grid_cluster_at_cell(doc, 0, 5, &cl));
    brd_grid_debug_walk_stats(&w1);
    ASSERT_EQ((uint64_t)0,
              w1.line_cells_clusters - w0.line_cells_clusters);

    uint32_t exact = brd_grid_line_cells(doc, 0);
    ASSERT_TRUE(brd_grid_line_cells_bounded(doc, 0, 0, &cells));
    ASSERT_EQ(exact, cells);

    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST_MAIN();