#pragma once
/* tests/test_brd_doc_common.h — shared fixture and helpers for the
 * test_brd_doc fast and stress binaries. */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_grid.h"
#include "core/brd_save.h"
#include "core/brd_sesc.h"
#include "core/brd_cluster.h"
#include "core/brd_alloc.h"
#include "test_vmem.h"
#include <string.h>
#include <stdlib.h>

struct DocFixture { FloPool *pool; BrdDoc *doc; };

UTEST_F_SETUP(DocFixture)
{
    size_t pool_mb = 4;
    const char *env = getenv("REPRO_POOL_MB");
    if (env && *env) pool_mb = (size_t)atoi(env);
    utest_fixture->pool = flo_pool_create(pool_mb, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
    utest_fixture->doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(utest_fixture->doc != NULL);
}

UTEST_F_TEARDOWN(DocFixture)
{
    (void)utest_result;
    brd_doc_close(utest_fixture->doc);
    size_t live = 0, bytes = 0;
    flo_live_state(utest_fixture->pool, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);
    flo_self_test(utest_fixture->pool, false);
    flo_pool_destroy(utest_fixture->pool);
}

/* ── helpers ──────────────────────────────────────────────────────────── */

static bool line_eq(BrdDoc *doc, int row, const char *expected)
{
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    size_t elen = strlen(expected);
    if (elen == 0) return lb.ptr == NULL || lb.len == 0;
    if (!lb.ptr) return false;
    return lb.len == elen && memcmp(lb.ptr, expected, elen) == 0;
}

static BrdFile *make_file(const uint8_t *content, size_t len)
{
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    memcpy(buf, content, len);
    buf[len]     = 0;
    buf[len + 1] = 0;
    return brd_file_from_mem(buf, len);
}

static BrdDoc *open_doc(FloPool *pool, const char *text, BrdFile **file_out)
{
    BrdFile *f = make_file((const uint8_t *)text, strlen(text));
    BrdDoc *d = brd_doc_from_file(f, pool);
    brd_cells_recompute_max(d);
    *file_out = f;
    return d;
}

static BrdDoc *open_doc_bytes(FloPool *pool, const uint8_t *bytes, size_t len,
                              BrdEncoding enc, BrdFile **file_out)
{
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) return NULL;
    memcpy(buf, bytes, len);
    buf[len]     = 0;
    buf[len + 1] = 0;
    BrdFile *f = brd_file_from_mem_enc(buf, len, enc);
    if (!f) return NULL;
    BrdDoc *d = brd_doc_from_file(f, pool);
    if (!d) {
        brd_file_close(f);
        return NULL;
    }
    brd_cells_recompute_max(d);
    *file_out = f;
    return d;
}

#define ASSERT_ESCAPES(doc, want) do { \
    ASSERT_EQ((uint32_t)(want), (doc)->escape_count); \
    ASSERT_EQ((doc)->escape_count, brd_doc_recount_escapes(doc)); \
    ASSERT_TRUE(brd_doc_validate((doc), NULL)); \
} while (0)

static bool doc_bytes_eq(BrdDoc *doc, const char *expected)
{
    BrdSaveOpts opts = { .encoding = BRD_ENC_UTF8,
                         .eol_override = BRD_EOL_NONE, .bom = false };
    size_t len = 0;
    uint8_t *raw = brd_doc_serialize(doc, &opts, &len, NULL);
    size_t elen = strlen(expected);
    bool ok = (len == elen)
           && (elen == 0 || (raw && memcmp(raw, expected, elen) == 0));
    free(raw);
    return ok;
}

static void type_text(BrdDoc *doc, int row, int *col, const char *text)
{
    for (const char *p = text; *p; p++) {
        BrdEditInfo ei;
        int nr, nc;
        brd_doc_insert_cp(doc, row, *col, (uint32_t)(unsigned char)*p,
                          &ei, &nr, &nc);
        *col = nc;
    }
}

/* broken lines: ACTIVE flag set with a NULL gap (activate trusts the flag) */
static int count_broken_lines(BrdDoc *doc)
{
    int bad = 0;
    for (int r = 0; r < doc->line_count; r++)
        if ((brd_doc_line(doc, r)->flags & BRD_LF_ACTIVE) && !brd_doc_line(doc, r)->gap)
            bad++;
    return bad;
}

