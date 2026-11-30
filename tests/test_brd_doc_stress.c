#define _CRT_SECURE_NO_WARNINGS
/* tests/test_brd_doc_stress.c — heavy BrdDoc cases split out of
 * test_brd_doc.c: a 500-segment paste into a 256 KB line, a 2000-piece
 * insert into a 1 MB line, and the paste-storm crash repro. Run at stage
 * end (ctest label slow). */

#include "utest.h"
#include "test_brd_doc_common.h"

/* ── paste simulation: replays cmd_paste's doc API sequence ───────────── */

static void paste_sim_doc(BrdDoc *doc, int *row, int *col, const char *text)
{
    /* split text on '\r'?'\n' segments like the clipboard path does */
    int nseg = 0;
    for (const char *p = text; *p; p++)
        if (*p == '\n') nseg++;
    if (*text && !nseg) nseg = 1;
    struct Seg { int off, len; } *seg =
        (struct Seg *)malloc(((size_t)nseg + 1) * sizeof(struct Seg));
    int  so   = 0;
    nseg = 0;
    for (const char *p = text; ; p++) {
        if (*p == '\n' || *p == 0) {
            int len = (int)(p - text) - so;
            if ((p != text && p[-1] == '\r') && len > 0) len--;
            seg[nseg].off = so;
            seg[nseg].len = len;
            nseg++;
            if (!*p) break;
            so = (int)(p - text) + 1;
        }
    }

    int r = *row, c = *col;
    int sr0 = r, sc0 = c, sr1 = r, sc1 = c;
    BrdOpSelSnap pre = {0};
    brd_doc_begin_group_range(doc, sr0, sc0, sr1, sc1, true, &pre);
    BrdEditInfo ei;
    int nr = r, nc = c;
    for (int s = 0; s < nseg; s++) {
        if (seg[s].len) {
            brd_doc_insert_bytes(doc, r, c,
                                 (const uint8_t *)text + seg[s].off,
                                 (uint32_t)seg[s].len, &ei, &nr, &nc);
            r = nr; c = nc;
        }
        if (s + 1 < nseg) {
            brd_doc_enter(doc, r, c, &ei, &nr, &nc);
            r = nr; c = nc;
        }
    }
    brd_doc_end_group(doc);
    free(seg);
    *row = nr;
    *col = nc;
}

static void full_undo_doc(BrdDoc *doc)
{
    BrdEditInfo ei;
    int nr, nc;
    bool more = false;
    if (!brd_doc_undo(doc, &ei, &nr, &nc, &more, NULL, NULL)) return;
    bool more_local = more;
    while (more_local) {
        more_local = false;
        if (!brd_doc_undo(doc, &ei, &nr, &nc, &more_local, NULL, NULL)) break;
    }
}

/* Paste-storm regression for the paste+Del+undo crash (dbg log 2026-10-20).
 * split_line_at used to write the new line through a stale lines pointer
 * left over from lines_resize: brd_gap_create allocates in the pool and
 * can defragment + MOVE the lines array, so the slot arrived zeroed at
 * its new location and the next undo insert ran into line->gap == NULL.
 *
 * Requires pool pressure to reproduce: default profile mirrors the app
 * crash (sample_lang_jp.hx as the clip, 4 MB pool, 14 pastes). Env overrides
 * REPRO_FILE / REPRO_POOL_MB / REPRO_SEGS / REPRO_PASTES for experiments;
 * without the asset file falls back to synthetic text (smoke only). */
#ifndef BRED4_TEST_ASSETS_DIR
#define BRED4_TEST_ASSETS_DIR ""
#endif

static const char *g_repro_file;
static size_t g_pool_mb = 4;
static int    g_segs    = 522;
static int    g_pastes  = 14;

UTEST_F(DocFixture, PasteStormDelUndoDelUndoCrash6363)
{
    (void)utest_fixture;
    char  *clip_txt = NULL;
    int    clip_len = 0;

    if (!g_repro_file) {
        static char path[512];
        snprintf(path, sizeof path, "%s/lex/programming/sample_lang_jp.hx",
                 BRED4_TEST_ASSETS_DIR);
        FILE *probe = fopen(path, "rb");
        if (probe) { fclose(probe); g_repro_file = path; }
    }

    if (g_repro_file) {
        FILE *fp = fopen(g_repro_file, "rb");
        ASSERT_TRUE(fp != NULL);
        fseek(fp, 0, SEEK_END);
        long fsz = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        char *buf = (char *)malloc((size_t)fsz + 1);
        ASSERT_TRUE(buf != NULL);
        clip_len = (int)fread(buf, 1, (size_t)fsz, fp);
        fclose(fp);
        buf[clip_len] = 0;
        clip_txt = buf;
    } else {
        clip_txt = (char *)malloc((size_t)g_segs * 64 + 16);
        ASSERT_TRUE(clip_txt != NULL);
        int w = 0;
        for (int i = 0; i < g_segs; i++)
            w += snprintf(clip_txt + w, (size_t)(g_segs * 64 + 16 - w),
                          "paste-segment %04d %s\r\n",
                          i, "0123456789abcdef0123456789abcdef");
        clip_txt[w] = 0;
        clip_len = w;
    }
    const char *clip = clip_txt;

    int bw = clip_len + 14;
    uint8_t *raw = (uint8_t *)malloc((size_t)bw + 2);
    ASSERT_TRUE(raw != NULL);
    memcpy(raw, clip, (size_t)clip_len);
    memcpy(raw + clip_len, "doc-base line", 13);
    raw[bw] = 0;
    raw[bw + 1] = 0;

    BrdFile *f = brd_file_from_mem(raw, (uint32_t)bw);
    ASSERT_TRUE(f != NULL);
    FloPool *storm_pool = flo_pool_create(g_pool_mb, test_vmem_ops());
    ASSERT_TRUE(storm_pool != NULL);
    BrdDoc  *doc = brd_doc_from_file(f, storm_pool);
    ASSERT_TRUE(doc != NULL);

    int row = 0, col = 0;
    for (int i = 0; i < g_pastes; i++)
        paste_sim_doc(doc, &row, &col, clip);

    int want = doc->line_count;
    ASSERT_TRUE(want > 100);

    BrdEditInfo ei0;
    int last = want - 1;
    brd_doc_delete_range(doc, 0, 0, last, (int)brd_doc_line_len(doc, last), &ei0);
    ASSERT_EQ(1, doc->line_count);
    ASSERT_EQ(0, count_broken_lines(doc));

    full_undo_doc(doc);
    ASSERT_EQ(want, doc->line_count);

    last = doc->line_count - 1;
    brd_doc_delete_range(doc, 0, 0, last, (int)brd_doc_line_len(doc, last), &ei0);
    ASSERT_EQ(1, doc->line_count);

    full_undo_doc(doc);
    ASSERT_EQ(want, doc->line_count);
    ASSERT_EQ(0, count_broken_lines(doc));

    brd_doc_close(doc);
    brd_file_close(f);       /* owns raw */
    size_t live = 0, bytes = 0;
    flo_live_state(storm_pool, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);
    flo_self_test(storm_pool, false);
    flo_pool_destroy(storm_pool);
    free(clip_txt);
}

/* Paste into a document holding one huge line: every split of the mega
 * line used to allocate a fresh full-tail gap block, and the split-off
 * head kept its old block — a K-line clip cost ~K * line_size of pool
 * (a 26 KB paste into a 2.35 MB line OOM'd a 512 MB pool). 8 MB pool
 * survives only when the tail block is not replicated per split. */
UTEST_F(DocFixture, PasteIntoMegaLineDoesNotReplicateTailBlocks)
{
    (void)utest_fixture;
    const uint32_t MEGA = 256u * 1024u;
    uint8_t *raw = (uint8_t *)malloc(MEGA + 2);
    ASSERT_TRUE(raw != NULL);
    memset(raw, 'x', MEGA);
    raw[MEGA]     = 0;
    raw[MEGA + 1] = 0;

    BrdFile *f = brd_file_from_mem(raw, MEGA);
    ASSERT_TRUE(f != NULL);
    FloPool *storm_pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(storm_pool != NULL);
    BrdDoc *doc = brd_doc_from_file(f, storm_pool);
    ASSERT_TRUE(doc != NULL);

    char *clip = (char *)malloc(3 * 500 + 1);
    ASSERT_TRUE(clip != NULL);
    int w = 0;
    for (int i = 0; i < 500; i++) {
        clip[w++] = (char)('a' + i % 26);
        clip[w++] = '\r';
        clip[w++] = '\n';
    }
    clip[w] = 0;

    int row = 0, col = 0;
    paste_sim_doc(doc, &row, &col, clip);

    ASSERT_EQ(501, doc->line_count);
    for (int r = 0; r < 500; r++) {
        char expect[2] = { (char)('a' + r % 26), 0 };
        ASSERT_TRUE(line_eq(doc, r, expect));
    }
    BrdLineBytes tail = brd_doc_line_bytes(doc, 500);
    ASSERT_EQ(MEGA, tail.len);
    ASSERT_TRUE(tail.ptr != NULL && tail.ptr[0] == 'x'
                && tail.ptr[MEGA / 2] == 'x' && tail.ptr[MEGA - 1] == 'x');
    ASSERT_EQ(0, count_broken_lines(doc));

    full_undo_doc(doc);
    ASSERT_EQ(1, doc->line_count);
    tail = brd_doc_line_bytes(doc, 0);
    ASSERT_EQ(MEGA, tail.len);
    ASSERT_TRUE(tail.ptr != NULL && tail.ptr[0] == 'x');

    brd_doc_close(doc);
    brd_file_close(f);       /* owns raw */
    size_t live = 0, bytes = 0;
    flo_live_state(storm_pool, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);
    flo_self_test(storm_pool, false);
    flo_pool_destroy(storm_pool);
    free(clip);
}

UTEST_F(DocFixture, InsertBlockMegaLineOneUndoStep)
{
    (void)utest_fixture;
    const uint32_t MEGA = 1000u * 1000u;
    uint8_t *raw = (uint8_t *)malloc(MEGA + 2);
    ASSERT_TRUE(raw != NULL);
    memset(raw, 'x', MEGA);
    raw[MEGA]     = 0;
    raw[MEGA + 1] = 0;

    BrdFile *f = brd_file_from_mem(raw, MEGA);
    ASSERT_TRUE(f != NULL);
    FloPool *storm_pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(storm_pool != NULL);
    BrdDoc *doc = brd_doc_from_file(f, storm_pool);
    ASSERT_TRUE(doc != NULL);

    const uint32_t NPIECES = 2000;
    uint32_t blen = 4 + NPIECES * 6;
    uint8_t *blob = (uint8_t *)malloc(blen);
    ASSERT_TRUE(blob != NULL);
    uint8_t *p = blob;
    *p++ = (uint8_t)NPIECES;
    *p++ = (uint8_t)(NPIECES >> 8);
    *p++ = (uint8_t)(NPIECES >> 16);
    *p++ = (uint8_t)(NPIECES >> 24);
    for (uint32_t i = 0; i < NPIECES; i++) {
        *p++ = 1; *p++ = 0; *p++ = 0; *p++ = 0;
        *p++ = (uint8_t)('a' + i % 26);
        *p++ = (i + 1 < NPIECES) ? (uint8_t)BRD_EOL_LF
                                 : (uint8_t)BRD_EOL_NONE;
    }

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_block(doc, 0, 0, blob, blen, &ei, &nr, &nc));
    /* piece 0 joins the mega line: 2000 lines total; the last one holds
     * the last piece plus the original 1 MB tail */
    ASSERT_EQ(2000, doc->line_count);
    ASSERT_EQ(1999, nr);          /* caret: end of the inserted block */
    ASSERT_EQ(1, nc);             /* after 'x', not past the 1 MB tail */
    ASSERT_TRUE(line_eq(doc, 0, "a"));
    ASSERT_TRUE(line_eq(doc, 1, "b"));
    ASSERT_EQ(0, count_broken_lines(doc));

    /* The whole block is ONE history op: a single undo restores the
     * mega line, a single redo re-applies the block. */
    BrdEditInfo uei;
    int ur = 0, uc = 0;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &ur, &uc, NULL, NULL, NULL));
    ASSERT_EQ(1, doc->line_count);
    BrdLineBytes tail = brd_doc_line_bytes(doc, 0);
    ASSERT_EQ(MEGA, tail.len);
    ASSERT_TRUE(tail.ptr != NULL && tail.ptr[0] == 'x');
    ASSERT_TRUE(brd_doc_redo(doc, &uei, &ur, &uc, NULL, NULL, NULL));
    ASSERT_EQ(2000, doc->line_count);
    ASSERT_TRUE(line_eq(doc, 0, "a"));
    tail = brd_doc_line_bytes(doc, 1999);       /* 'a'+1999%26 == 'x' */
    ASSERT_EQ(MEGA + 1, tail.len);
    ASSERT_TRUE(tail.ptr != NULL && tail.ptr[0] == 'x'
                && tail.ptr[1] == 'x' && tail.ptr[MEGA] == 'x');

    free(blob);
    brd_doc_close(doc);
    brd_file_close(f);       /* owns raw */
    size_t live = 0, bytes = 0;
    flo_live_state(storm_pool, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);
    flo_self_test(storm_pool, false);
    flo_pool_destroy(storm_pool);
}

/* Deriv eviction under simulated scrolling: painting every row of a
 * 5000-row file settles a deriv per row; sweeps against a moving visible
 * band must keep the live count at exactly the band + margin rows, and
 * visible rows must keep painting after eviction. */
UTEST_F(DocFixture, DerivEvictionBoundedUnderScroll)
{
    const int ROWS = 5000;
    char *text = (char *)malloc((size_t)ROWS * 3 + 1);
    ASSERT_TRUE(text != NULL);
    char *p = text;
    for (int r = 0; r < ROWS; r++) {
        *p++ = (char)('a' + r % 26);
        *p++ = (char)('a' + (r / 26) % 26);
        if (r + 1 < ROWS) *p++ = '\n';
    }
    *p = 0;

    uint8_t *raw = (uint8_t *)malloc((size_t)(p - text));
    ASSERT_TRUE(raw != NULL);
    memcpy(raw, text, (size_t)(p - text));
    BrdFile *f = brd_file_from_mem(raw, (uint32_t)(p - text));
    free(text);
    ASSERT_TRUE(f != NULL);
    BrdDoc *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(ROWS, doc->line_count);

    for (int r = 0; r < ROWS; r++)
        ASSERT_TRUE(brd_grid_ensure_map(doc, r, 0, 1) != NULL);
    ASSERT_EQ(ROWS, doc->deriv_count);

    brd_deriv_debug_set_watermark(8);
    for (int step = 0; step <= 10; step++) {
        int v = step * (ROWS - 80) / 10;
        BrdDerivBand band = { v, v + 64 < ROWS ? v + 64 : ROWS - 1 };
        /* 12 batches of 512 examined rows: a full cycle plus extra;
         * a batch inside the kept band returns 0 without being done */
        for (int i = 0; i < 12; i++)
            (void)brd_doc_deriv_evict(doc, &band, 1, 512);
        int first = band.first - BRD_DERIV_EVICT_MARGIN;
        if (first < 0) first = 0;
        int last = band.last + BRD_DERIV_EVICT_MARGIN;
        if (last >= ROWS) last = ROWS - 1;
        /* rows evicted by earlier steps are not recreated without a
         * repaint, so the settled count is bounded by the kept zone */
        ASSERT_TRUE(doc->deriv_count <= last - first + 1);

        /* a render frame repaints the visible band */
        for (int r = v; r <= band.last; r++)
            ASSERT_TRUE(brd_grid_ensure_map(doc, r, 0, 1) != NULL);
        ASSERT_TRUE(doc->deriv_count <= last - first + 1);

        BrdDeriv *d = brd_grid_ensure_map_whole(doc, v);
        ASSERT_TRUE(d != NULL);
        uint32_t off = 0, len = 0;
        brd_grid_slice(d, 0, 2, 0, &off, &len);
        ASSERT_EQ(0u, off);
        ASSERT_EQ(2u, len);
    }
    brd_deriv_debug_set_watermark(0);

    brd_doc_close(doc);
    brd_file_close(f);
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
    g_repro_file = getenv("REPRO_FILE");
    const char *env;
    if ((env = getenv("REPRO_POOL_MB")) && *env) g_pool_mb = (size_t)atoi(env);
    if ((env = getenv("REPRO_SEGS"))    && *env) g_segs    = atoi(env);
    if ((env = getenv("REPRO_PASTES"))  && *env) g_pastes  = atoi(env);
    return utest_main(argc, argv);
}
