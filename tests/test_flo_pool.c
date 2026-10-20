/*
 * tests/test_flo_pool.c — FloPool unit tests.
 *
 * FLO_DEBUG_MODE=2 is set via CMake (works in Debug and Release):
 * magic checks, poisoning, and a structural self-test around every
 * defragmentation.
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "test_vmem.h"
#include <string.h>
#include <stdlib.h>

/* ── fixture: 4 MB pool ──────────────────────────────────────────────── */

struct PoolFixture { FloPool *pool; };

UTEST_F_SETUP(PoolFixture)
{
    utest_fixture->pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
}

UTEST_F_TEARDOWN(PoolFixture)
{
    (void)utest_result;
    flo_self_test(utest_fixture->pool, false);
    flo_pool_destroy(utest_fixture->pool);
}

/* ── helpers ──────────────────────────────────────────────────────────── */

static void fill(void *buf, size_t n, unsigned char v) { memset(buf, v, n); }

static int check_fill(const void *buf, size_t n, unsigned char v)
{
    const unsigned char *p = (const unsigned char *)buf;
    for (size_t i = 0; i < n; ++i) if (p[i] != v) return 0;
    return 1;
}

/* ══════════════════════════════════════════════════════════════════════
 * Tests
 * ══════════════════════════════════════════════════════════════════════ */

UTEST_F(PoolFixture, BasicAllocFree)
{
    void **h;
    FLO_ALLOC(utest_fixture->pool, &h, 256);
    ASSERT_NE(NULL, *h);
    fill(*h, 256, 0xAB);
    ASSERT_TRUE(check_fill(*h, 256, 0xAB));
    flo_free(utest_fixture->pool, *h);
    flo_self_test(utest_fixture->pool, false);
}

UTEST_F(PoolFixture, FreeMiddle)
{
    void **ha, **hb, **hc;
    FLO_ALLOC(utest_fixture->pool, &ha, 1024);
    FLO_ALLOC(utest_fixture->pool, &hb, 2048);
    FLO_ALLOC(utest_fixture->pool, &hc,  512);
    fill(*ha, 1024, 0xAA);
    fill(*hb, 2048, 0xBB);
    fill(*hc,  512, 0xCC);

    flo_free(utest_fixture->pool, *hb);
    flo_self_test(utest_fixture->pool, false);

    ASSERT_TRUE(check_fill(*ha, 1024, 0xAA));
    ASSERT_TRUE(check_fill(*hc,  512, 0xCC));

    flo_free(utest_fixture->pool, *ha);
    flo_free(utest_fixture->pool, *hc);
}

UTEST_F(PoolFixture, SqueezeUpdatesHandle)
{
    void **ha, **hb, **hc;
    FLO_ALLOC(utest_fixture->pool, &ha, 1024);
    FLO_ALLOC(utest_fixture->pool, &hb, 2048);
    FLO_ALLOC(utest_fixture->pool, &hc,  512);
    fill(*ha, 1024, 0xAA);
    fill(*hc,  512, 0xCC);
    flo_free(utest_fixture->pool, *hb);

    size_t avail_before = flo_avail(utest_fixture->pool);
    flo_squeeze(utest_fixture->pool);

    ASSERT_GE(flo_avail(utest_fixture->pool), avail_before);
    flo_self_test(utest_fixture->pool, false);

    ASSERT_TRUE(check_fill(*ha, 1024, 0xAA));
    ASSERT_TRUE(check_fill(*hc,  512, 0xCC));

    flo_free(utest_fixture->pool, *ha);
    flo_free(utest_fixture->pool, *hc);
}

/* 'reserved' is the TOTAL block size: headroom = reserved - size, and
 * reserved <= size silently means no headroom (documented in flo_pool.h;
 * the original prototype documentation was ambiguous enough to cause a
 * benchmark bug — this test pins the real semantics). */
UTEST_F(PoolFixture, ReservedIsTotalSize)
{
    void **h, **after;
    FLO_ALLOC_RESERVE(utest_fixture->pool, &h, 100, 500);
    fill(*h, 100, 0x11);
    void *ptr_before = *h;

    /* Another allocation after h trims h's slack to used + headroom. */
    FLO_ALLOC(utest_fixture->pool, &after, 64);
    fill(*after, 64, 0x22);

    /* Growing within 500-100=400 bytes of headroom stays in place. */
    flo_realloc(utest_fixture->pool, *h, 300, 0);
    ASSERT_EQ(ptr_before, *h);
    ASSERT_TRUE(check_fill(*h, 100, 0x11));
    ASSERT_TRUE(check_fill(*after, 64, 0x22));

    flo_free(utest_fixture->pool, *h);
    flo_free(utest_fixture->pool, *after);
}

UTEST_F(PoolFixture, ReallocInPlace)
{
    void **h;
    FLO_ALLOC_RESERVE(utest_fixture->pool, &h, 100, 500);
    fill(*h, 100, 0x11);
    void *ptr_before = *h;

    flo_realloc(utest_fixture->pool, *h, 200, 0);

    ASSERT_EQ(ptr_before, *h);
    ASSERT_TRUE(check_fill(*h, 100, 0x11));
    flo_free(utest_fixture->pool, *h);
}

UTEST_F(PoolFixture, ReallocMoves)
{
    void **h, **blocker;
    FLO_ALLOC(utest_fixture->pool, &h, 100);
    FLO_ALLOC(utest_fixture->pool, &blocker, 64);
    fill(*h, 100, 0x22);
    void *ptr_before = *h;

    flo_realloc(utest_fixture->pool, *h, 8192, 0);

    ASSERT_NE(ptr_before, *h);
    ASSERT_TRUE(check_fill(*h, 100, 0x22));
    flo_free(utest_fixture->pool, *h);
    flo_free(utest_fixture->pool, *blocker);
}

UTEST_F(PoolFixture, ReallocShrink)
{
    void **h;
    FLO_ALLOC(utest_fixture->pool, &h, 1024);
    fill(*h, 1024, 0x33);
    flo_realloc(utest_fixture->pool, *h, 64, 0);
    ASSERT_TRUE(check_fill(*h, 64, 0x33));
    flo_self_test(utest_fixture->pool, false);
    flo_free(utest_fixture->pool, *h);
}

UTEST_F(PoolFixture, ManyAllocsSqueezeCheck)
{
    enum { N = 32 };
    void  **handles[N];
    size_t  sizes[N];

    for (int i = 0; i < N; ++i) {
        sizes[i] = (size_t)(i + 1) * 128;
        FLO_ALLOC(utest_fixture->pool, &handles[i], sizes[i]);
        ASSERT_NE(NULL, *handles[i]);
        fill(*handles[i], sizes[i], (unsigned char)(i + 1));
    }

    for (int i = 0; i < N; i += 2)
        flo_free(utest_fixture->pool, *handles[i]);

    flo_squeeze(utest_fixture->pool);
    flo_self_test(utest_fixture->pool, false);

    for (int i = 1; i < N; i += 2)
        ASSERT_TRUE(check_fill(*handles[i], sizes[i], (unsigned char)(i + 1)));

    for (int i = 1; i < N; i += 2)
        flo_free(utest_fixture->pool, *handles[i]);
}

UTEST_F(PoolFixture, StaticDynamic)
{
    void **slot = flo_alloc_static(utest_fixture->pool);
    ASSERT_NE(NULL, slot);
    ASSERT_EQ(NULL, *slot);

    flo_alloc_dynamic(utest_fixture->pool, slot, 256, 0);
    ASSERT_NE(NULL, *slot);
    fill(*slot, 256, 0xDD);

    flo_self_test(utest_fixture->pool, false);
    ASSERT_TRUE(check_fill(*slot, 256, 0xDD));
    flo_free(utest_fixture->pool, *slot);
    flo_self_test(utest_fixture->pool, false);
}

UTEST_F(PoolFixture, AllocLargeBlock)
{
    (void)utest_fixture;
    FloPool* large_pool = flo_pool_create(1024, test_vmem_ops());
    ASSERT_TRUE(large_pool != NULL);
    void** h;
    const size_t block_size = 1024 * 64;
    FLO_ALLOC(large_pool, &h, block_size);
    ASSERT_NE(NULL, *h);
    fill(*h, block_size, 0xAB);
    ASSERT_TRUE(check_fill(*h, 256, 0xAB));
    flo_free(large_pool, *h);
    flo_self_test(large_pool, false);
    flo_pool_destroy(large_pool);
}

/* The slot cap raise (FLO_MAX_STATIC_CAP 128 -> 16384 pages) exists so
 * mass edits on large documents (per-line gap buffers + undo payloads)
 * cannot exhaust the static area. 2M simultaneous live allocations is
 * the acceptance bar; blocks survive a full compaction and slots recycle
 * after the free. */
UTEST(PoolSlots, TwoMillionLiveAllocations)
{
    enum { N = 2u * 1024u * 1024u };
    FloPool *pool = flo_pool_create(512, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);

    void ***handles = (void ***)malloc((size_t)N * sizeof(void **));
    ASSERT_TRUE(handles != NULL);

    bool all_ok = true;
    for (int i = 0; i < N; i++) {
        FLO_ALLOC(pool, &handles[i], 16);
        if (!handles[i]) { all_ok = false; break; }
        if (i == 0) *(uint8_t *)*handles[i] = 0xA5;
    }
    ASSERT_TRUE(all_ok);

    flo_squeeze(pool);   /* full compaction with 2M live blocks */
    ASSERT_EQ(0xA5, *(uint8_t *)*handles[0]);   /* handle updated through moves */
    flo_self_test(pool, false);

    for (int i = 0; i < N; i++)
        flo_free(pool, *handles[i]);
    free(handles);

    /* Slots must be recyclable after the mass free. */
    void **h;
    FLO_ALLOC(pool, &h, 32);
    ASSERT_TRUE(h != NULL && *h != NULL);
    flo_free(pool, *h);

    flo_self_test(pool, false);
    flo_pool_destroy(pool);
}

/* flo_live_state drives the exit leak report: blocks by non-NULL slots,
 * bytes as the used sizes (which include per-block headers). */
UTEST_F(PoolFixture, LiveStateCountsLiveBlocks)
{
    void **a, **b, **c;
    FLO_ALLOC(utest_fixture->pool, &a, 100);
    FLO_ALLOC(utest_fixture->pool, &b, 200);
    FLO_ALLOC(utest_fixture->pool, &c,  50);
    ASSERT_TRUE(a && b && c);

    size_t blocks = 9, bytes = 9;
    flo_live_state(utest_fixture->pool, &blocks, &bytes);
    ASSERT_EQ(3u, blocks);
    ASSERT_LT(350u, bytes);

    flo_free(utest_fixture->pool, *a);
    flo_live_state(utest_fixture->pool, &blocks, &bytes);
    ASSERT_EQ(2u, blocks);

    flo_free(utest_fixture->pool, *b);
    flo_free(utest_fixture->pool, *c);
    flo_live_state(utest_fixture->pool, &blocks, &bytes);
    ASSERT_EQ(0u, blocks);
    ASSERT_EQ(0u, bytes);
}

UTEST_MAIN()
