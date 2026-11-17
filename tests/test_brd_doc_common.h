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

/* broken lines: ACTIVE flag set with a NULL gap (activate trusts the flag) */
static int count_broken_lines(BrdDoc *doc)
{
    int bad = 0;
    for (int r = 0; r < doc->line_count; r++)
        if ((brd_doc_line(doc, r)->flags & BRD_LF_ACTIVE) && !brd_doc_line(doc, r)->gap)
            bad++;
    return bad;
}

