/*
 * tests/test_flo_pool.c — FloPool unit tests.
 *
 * FLO_DEBUG_MODE=2 is set via CMake (works in Debug and Release):
 * magic checks, poisoning, and a structural self-test around every
 * defragmentation.
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_oom.h"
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
    ASSERT_TRUE(*slot != NULL);   /* reserved marker, not a block */
    size_t blocks = 0, bytes = 0;
    flo_live_state(utest_fixture->pool, &blocks, &bytes);
    ASSERT_EQ(0u, blocks);
    ASSERT_EQ(0u, bytes);

    flo_alloc_dynamic(utest_fixture->pool, slot, 256, 0);
    ASSERT_NE(NULL, *slot);
    fill(*slot, 256, 0xDD);

    flo_live_state(utest_fixture->pool, &blocks, &bytes);
    ASSERT_EQ(1u, blocks);
    flo_self_test(utest_fixture->pool, false);
    ASSERT_TRUE(check_fill(*slot, 256, 0xDD));
    flo_free(utest_fixture->pool, *slot);
    flo_self_test(utest_fixture->pool, false);
}

/* A reserved slot stays occupied through a full wrap of the static slot
 * cursor; the old NULL marker handed the same slot out again. */
UTEST_F(PoolFixture, StaticSlotIsNotReused)
{
    void **first = flo_alloc_static(utest_fixture->pool);
    ASSERT_TRUE(first != NULL);
    bool reused = false;
    for (int i = 0; i < 4096; i++) {
        void **slot = flo_alloc_static(utest_fixture->pool);
        if (!slot) break;
        if (slot == first) {
            reused = true;
            break;
        }
    }
    ASSERT_FALSE(reused);
    size_t blocks = 0, bytes = 0;
    flo_live_state(utest_fixture->pool, &blocks, &bytes);
    ASSERT_EQ(0u, blocks);
    ASSERT_EQ(0u, bytes);
}

UTEST_F(PoolFixture, StaticSlotCanBeReleased)
{
    void **slot = flo_alloc_static(utest_fixture->pool);
    ASSERT_TRUE(slot != NULL);
    ASSERT_TRUE(*slot != NULL);
    flo_free_handle(utest_fixture->pool, slot);
    ASSERT_TRUE(*slot == NULL);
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

    ASSERT_TRUE(flo_squeeze(pool));   /* compacts the free tail */
    ASSERT_EQ(0xA5, *(uint8_t *)*handles[0]);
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

/* Defragmentation with real holes: freed neighbours let live blocks move,
 * the handles must follow and the payload must survive. */
UTEST_F(PoolFixture, SqueezeCompactsLiveBlocks)
{
    enum { N = 200 };
    void ***hs = (void ***)calloc(N, sizeof *hs);
    ASSERT_TRUE(hs != NULL);
    for (int i = 0; i < N; i++) {
        FLO_ALLOC(utest_fixture->pool, &hs[i], 512);
        ASSERT_TRUE(hs[i] != NULL && *hs[i] != NULL);
        memset(*hs[i], i & 0xff, 16);
    }
    for (int i = 0; i < N; i += 2) {
        flo_free(utest_fixture->pool, *hs[i]);
        hs[i] = NULL;
    }

    ASSERT_TRUE(flo_squeeze(utest_fixture->pool));
    for (int i = 1; i < N; i += 2) {
        for (int k = 0; k < 16; k++)
            ASSERT_EQ((uint8_t)(i & 0xff), ((uint8_t *)*hs[i])[k]);
        flo_free(utest_fixture->pool, *hs[i]);
    }
    free(hs);
    flo_self_test(utest_fixture->pool, false);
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

/* ── block kinds and handle-free ────────────────────────────────────── */

UTEST_F(PoolFixture, KindsCensusByClass)
{
    FloPool *pool = utest_fixture->pool;
    void **la = flo_try_alloc_kind(pool, 100, 0, FLO_KIND_LINES);
    void **ga = flo_try_alloc_kind(pool, 200, 0, FLO_KIND_GAP);
    void **ua = flo_try_alloc_kind(pool, 300, 0, FLO_KIND_UNDO);
    void **o  = flo_try_alloc(pool, 400, 0);
    ASSERT_TRUE(la && ga && ua && o);

    size_t kb[FLO_KIND_COUNT], kby[FLO_KIND_COUNT];
    flo_live_state_kind(pool, kb, kby);
    ASSERT_EQ(1u, kb[FLO_KIND_LINES]);
    ASSERT_EQ(1u, kb[FLO_KIND_GAP]);
    ASSERT_EQ(1u, kb[FLO_KIND_UNDO]);
    ASSERT_EQ(1u, kb[FLO_KIND_OTHER]);
    ASSERT_LT(100u, kby[FLO_KIND_LINES]);

    size_t blocks = 0, bytes = 0;
    flo_live_state(pool, &blocks, &bytes);
    ASSERT_EQ(4u, blocks);
    size_t sum_blocks = 0, sum_bytes = 0;
    for (int k = 0; k < FLO_KIND_COUNT; k++) {
        sum_blocks += kb[k];
        sum_bytes  += kby[k];
    }
    ASSERT_TRUE(sum_blocks == blocks && sum_bytes == bytes);

    flo_free_handle(pool, la);
    ASSERT_TRUE(*la == NULL);
    flo_live_state_kind(pool, kb, kby);
    ASSERT_EQ(0u, kb[FLO_KIND_LINES]);
    ASSERT_EQ(1u, kb[FLO_KIND_GAP]);

    flo_free(pool, *ga);
    flo_free(pool, *ua);
    flo_free(pool, *o);
    flo_live_state(pool, &blocks, &bytes);
    ASSERT_EQ(0u, blocks);
}

/* A moved block carries its class in the new header. */
UTEST_F(PoolFixture, KindSurvivesReallocMove)
{
    FloPool *pool = utest_fixture->pool;
    void **a = flo_try_alloc_kind(pool, 64, 0, FLO_KIND_UNDO);
    void **b = flo_try_alloc(pool, 64, 0);   /* trims a's free tail */
    ASSERT_TRUE(a && b);
    ASSERT_TRUE(flo_try_realloc(pool, *a, 256 * 1024, 0));

    size_t kb[FLO_KIND_COUNT], kby[FLO_KIND_COUNT];
    flo_live_state_kind(pool, kb, kby);
    ASSERT_EQ(1u, kb[FLO_KIND_UNDO]);
    ASSERT_EQ(1u, kb[FLO_KIND_OTHER]);

    flo_free(pool, *a);
    flo_free(pool, *b);
}

UTEST_F(PoolFixture, FreeHandleClearsSlot)
{
    void **h = flo_try_alloc_kind(utest_fixture->pool, 64, 0, FLO_KIND_GAP);
    ASSERT_TRUE(h != NULL);
    ASSERT_TRUE(*h != NULL);
    flo_free_handle(utest_fixture->pool, h);
    ASSERT_TRUE(*h == NULL);

    size_t blocks = 9, bytes = 9;
    flo_live_state(utest_fixture->pool, &blocks, &bytes);
    ASSERT_EQ(0u, blocks);
    ASSERT_EQ(0u, bytes);
}

/* ── fallible API, atomicity, failure injection ─────────────────────── */

/* Faulting VMemOps: delegates to the platform backend and fails exactly
 * the N-th commit call. */
static const VMemOps *g_fault_base;
static unsigned g_commit_calls;
static unsigned g_commit_fail_at;

static void *fv_reserve(size_t size) { return g_fault_base->reserve(size); }
static void  fv_release(void *base, size_t size) { g_fault_base->release(base, size); }
static bool  fv_commit(void *addr, size_t size)
{
    ++g_commit_calls;
    if (g_commit_fail_at && g_commit_calls == g_commit_fail_at) {
        g_commit_fail_at = 0;
        return false;
    }
    return g_fault_base->commit(addr, size);
}
static void  fv_decommit(void *addr, size_t size) { g_fault_base->decommit(addr, size); }
static size_t fv_page_size(void) { return g_fault_base->page_size(); }

static const VMemOps g_fault_vmem = {
    .reserve  = fv_reserve,
    .release  = fv_release,
    .commit   = fv_commit,
    .decommit = fv_decommit,
    .page_size = fv_page_size,
};

static FloPool *fault_pool_create(size_t mb)
{
    g_fault_base     = test_vmem_ops();
    g_commit_calls   = 0;
    g_commit_fail_at = 0;
    return flo_pool_create(mb, &g_fault_vmem);
}

/* A backend whose OS page is larger than any flo page: the pool must refuse
 * before reserving, because commit/decommit would round onto live data. */
static int g_guard_reserved;
static int g_guard_reports;

static void *gv_reserve(size_t size)
{
    (void)size;
    g_guard_reserved++;
    return NULL;
}
static void  gv_release(void *base, size_t size) { (void)base; (void)size; }
static bool  gv_commit(void *addr, size_t size) { (void)addr; (void)size; return false; }
static void  gv_decommit(void *addr, size_t size) { (void)addr; (void)size; }
static size_t gv_page_size(void) { return 65536; }

static const VMemOps g_guard_vmem = {
    .reserve  = gv_reserve,
    .release  = gv_release,
    .commit   = gv_commit,
    .decommit = gv_decommit,
    .page_size = gv_page_size,
};

static void guard_hook(const char *source, const char *site, size_t bytes,
                       const char *detail)
{
    (void)source;
    (void)bytes;
    (void)detail;
    if (site && strcmp(site, "page_size_unsupported") == 0)
        g_guard_reports++;
}

UTEST(Pool, PageSizeGuardRejectsLargePages)
{
    g_guard_reserved = 0;
    g_guard_reports  = 0;
    brd_oom_set_hook(guard_hook);
    FloPool *pool = flo_pool_create(4, &g_guard_vmem);
    brd_oom_set_hook(NULL);

    ASSERT_TRUE(pool == NULL);
    ASSERT_EQ(0, g_guard_reserved);   /* refused before any reservation */
    ASSERT_EQ(1, g_guard_reports);
}

UTEST(Pool, PageSizeGuardAcceptsNativePages)
{
    /* The platform backend reports a page the pool can run on. */
    ASSERT_TRUE(test_vmem_ops()->page_size != NULL);
    ASSERT_TRUE(test_vmem_ops()->page_size() > 0);
}

static void fault_arm(unsigned ordinal)
{
    g_commit_calls   = 0;
    g_commit_fail_at = ordinal;
}

UTEST(TryApi, AllocFailureIsAtomic)
{
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);

    flo_debug_fail_at(pool, 1);
    ASSERT_TRUE(flo_try_alloc(pool, 256, 0) == NULL);
    flo_self_test(pool, false);

    void **h = flo_try_alloc(pool, 256, 0);
    ASSERT_TRUE(h != NULL && *h != NULL);
    fill(*h, 256, 0x5A);
    ASSERT_TRUE(check_fill(*h, 256, 0x5A));
    flo_free(pool, *h);
    flo_pool_destroy(pool);
}

UTEST(TryApi, AllocFailureAtSecondOrdinal)
{
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);

    flo_debug_fail_at(pool, 2);
    void **a = flo_try_alloc(pool, 256, 0);
    ASSERT_TRUE(a != NULL && *a != NULL);
    ASSERT_TRUE(flo_try_alloc(pool, 256, 0) == NULL);
    flo_self_test(pool, false);

    flo_free(pool, *a);
    flo_pool_destroy(pool);
}

UTEST(TryApi, ReallocFailureKeepsBlock)
{
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    void **h = NULL;
    FLO_ALLOC(pool, &h, 1024);
    fill(*h, 1024, 0xAB);

    flo_debug_fail_at(pool, 1);
    ASSERT_FALSE(flo_try_realloc(pool, *h, 4096, 0));
    ASSERT_TRUE(check_fill(*h, 1024, 0xAB));
    flo_self_test(pool, false);

    ASSERT_TRUE(flo_try_realloc(pool, *h, 4096, 0));
    ASSERT_TRUE(check_fill(*h, 1024, 0xAB));
    flo_free(pool, *h);
    flo_pool_destroy(pool);
}

UTEST(TryApi, ReallocDownDoesNotConsumeFailure)
{
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    void **h = NULL;
    FLO_ALLOC(pool, &h, 4096);
    fill(*h, 4096, 0xCD);

    flo_debug_fail_at(pool, 1);
    ASSERT_TRUE(flo_try_realloc(pool, *h, 1024, 0));
    ASSERT_TRUE(check_fill(*h, 1024, 0xCD));
    ASSERT_TRUE(flo_try_alloc(pool, 64, 0) == NULL);   /* still armed */
    flo_self_test(pool, false);

    flo_free(pool, *h);
    flo_pool_destroy(pool);
}

UTEST(TryApi, AllocDynamicFailureLeavesSlotEmpty)
{
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    void **slot = flo_alloc_static(pool);
    ASSERT_TRUE(slot != NULL);
    ASSERT_TRUE(*slot != NULL);   /* reserved marker survives the failure */

    flo_debug_fail_at(pool, 1);
    ASSERT_FALSE(flo_try_alloc_dynamic(pool, slot, 256, 0));
    ASSERT_TRUE(*slot != NULL);
    flo_self_test(pool, false);

    ASSERT_TRUE(flo_try_alloc_dynamic(pool, slot, 256, 0));
    ASSERT_TRUE(*slot != NULL);
    flo_free(pool, *slot);
    flo_pool_destroy(pool);
}

UTEST(CommitFailure, CreateFailsCleanly)
{
    g_fault_base = test_vmem_ops();

    g_commit_calls   = 0;
    g_commit_fail_at = 3;   /* first static page */
    FloPool *pool = flo_pool_create(1, &g_fault_vmem);
    ASSERT_TRUE(pool == NULL);

    g_commit_calls   = 0;
    g_commit_fail_at = 1;   /* first sentinel */
    pool = flo_pool_create(1, &g_fault_vmem);
    ASSERT_TRUE(pool == NULL);
    g_commit_fail_at = 0;
}

UTEST(CommitFailure, AllocLeavesPoolUsable)
{
    FloPool *pool = fault_pool_create(4);
    ASSERT_TRUE(pool != NULL);

    fault_arm(1);
    /* Large enough to cross the already committed sentinel pages. */
    ASSERT_TRUE(flo_try_alloc(pool, 65536, 0) == NULL);
    flo_self_test(pool, false);

    void **h = flo_try_alloc(pool, 65536, 0);
    ASSERT_TRUE(h != NULL && *h != NULL);
    fill(*h, 64, 0x77);
    flo_free(pool, *h);
    flo_pool_destroy(pool);
}

UTEST(CommitFailure, ReallocUpKeepsData)
{
    FloPool *pool = fault_pool_create(4);
    ASSERT_TRUE(pool != NULL);
    void **h = NULL;
    FLO_ALLOC(pool, &h, 1024);
    fill(*h, 1024, 0xAB);

    fault_arm(1);
    ASSERT_FALSE(flo_try_realloc(pool, *h, 65536, 0));
    ASSERT_TRUE(check_fill(*h, 1024, 0xAB));
    flo_self_test(pool, false);

    ASSERT_TRUE(flo_try_realloc(pool, *h, 65536, 0));
    ASSERT_TRUE(check_fill(*h, 1024, 0xAB));
    flo_free(pool, *h);
    flo_pool_destroy(pool);
}

UTEST(CommitFailure, SqueezeStopsAndPoolStaysValid)
{
    /* Holes must span a whole flo page: a squeeze moving a block into a
     * smaller hole never calls vmem->commit and would not exercise the
     * failure path this test exists for. */
    enum { N = 200, BLOCK = 8000 };
    FloPool *pool = fault_pool_create(4);
    ASSERT_TRUE(pool != NULL);

    void ***hs = (void ***)calloc(N, sizeof *hs);
    ASSERT_TRUE(hs != NULL);
    for (int i = 0; i < N; i++) {
        hs[i] = flo_try_alloc(pool, BLOCK, 0);
        ASSERT_TRUE(hs[i] != NULL && *hs[i] != NULL);
        memset(*hs[i], i & 0xff, 8);
    }
    for (int i = 0; i < N; i += 2) {
        flo_free(pool, *hs[i]);
        hs[i] = NULL;
    }

    fault_arm(1);
    bool compacted = flo_squeeze(pool);
    flo_self_test(pool, false);
    ASSERT_FALSE(compacted);
    /* the pool stays valid: the same squeeze succeeds once the fault is
     * consumed */
    ASSERT_TRUE(flo_squeeze(pool));
    flo_self_test(pool, false);
    for (int i = 1; i < N; i += 2)
        ASSERT_EQ((uint8_t)(i & 0xff), *(uint8_t *)*hs[i]);

    for (int i = 1; i < N; i += 2)
        if (hs[i]) flo_free(pool, *hs[i]);
    free(hs);
    flo_pool_destroy(pool);
}

UTEST(NoallocGuard, FreeAndShrinkAllowed)
{
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    void **a = NULL, **b = NULL;
    FLO_ALLOC(pool, &a, 4096);
    FLO_ALLOC(pool, &b, 4096);
    fill(*a, 4096, 0x11);
    fill(*b, 4096, 0x22);

    flo_debug_noalloc(pool, true);
    flo_free(pool, *b);
    ASSERT_TRUE(flo_try_realloc(pool, *a, 1024, 0));
    flo_debug_noalloc(pool, false);

    ASSERT_TRUE(check_fill(*a, 1024, 0x11));
    flo_self_test(pool, false);
    flo_free(pool, *a);
    flo_pool_destroy(pool);
}

UTEST_MAIN()
