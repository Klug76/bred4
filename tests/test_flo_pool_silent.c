/*
 * tests/test_flo_pool_silent.c — the shipped (FLO_DEBUG_MODE=0) pool.
 *
 * The ordinary test core always builds the pool in mode 2 (checks,
 * freed-memory poisoning, failure injection), so nothing in ctest
 * exercised the code that ships in Release. This target compiles
 * flo_pool.c exactly like the product and covers the deterministic
 * failure paths: real exhaustion, size overflow, slot exhaustion,
 * squeeze, and refusals that must leave the pool usable. Failure
 * injection is intentionally unavailable here.
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_oom.h"
#include "test_vmem.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

UTEST(SilentPool, ExhaustionReportsAndKeepsPoolUsable)
{
    enum { BLOCK = 64 * 1024, MAX_BLOCKS = 64 };
    FloPool *pool = flo_pool_create(1, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);

    void **handles[MAX_BLOCKS];
    int n = 0;
    while (n < MAX_BLOCKS) {
        handles[n] = flo_try_alloc(pool, BLOCK, 0);
        if (!handles[n]) break;
        memset(*handles[n], 'x', BLOCK);
        n++;
    }
    ASSERT_TRUE(n > 0);
    ASSERT_TRUE(n < MAX_BLOCKS);

    size_t avail_before = flo_avail(pool);
    uint64_t mark = brd_oom_mark();
    ASSERT_TRUE(flo_try_alloc(pool, BLOCK, 0) == NULL);
    ASSERT_EQ(BRD_OOM_KIND_MEMORY, brd_oom_unrecovered_since(mark));
    ASSERT_EQ(avail_before, flo_avail(pool));

    /* Re-read *handle: a refused grow may have defragmented the chain. */
    for (int i = 0; i < n; i++)
        flo_free(pool, *handles[i]);
    size_t live = 1, bytes = 1;
    flo_live_state(pool, &live, &bytes);
    ASSERT_EQ(0u, live);
    ASSERT_EQ(0u, bytes);

    void **again = flo_try_alloc(pool, BLOCK, 0);
    ASSERT_TRUE(again != NULL);
    flo_free(pool, *again);
    flo_pool_destroy(pool);
}

UTEST(SilentPool, SizeOverflowRefused)
{
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    void **h = flo_try_alloc(pool, 1024, 0);
    ASSERT_TRUE(h != NULL);
    memset(*h, 'a', 1024);

    uint64_t mark = brd_oom_mark();
    ASSERT_TRUE(flo_try_alloc(pool, SIZE_MAX - 4, 0) == NULL);
    ASSERT_EQ(BRD_OOM_KIND_MEMORY, brd_oom_unrecovered_since(mark));

    mark = brd_oom_mark();
    ASSERT_FALSE(flo_try_realloc(pool, *h, SIZE_MAX - 4, 0));
    ASSERT_EQ(BRD_OOM_KIND_MEMORY, brd_oom_unrecovered_since(mark));

    const uint8_t *p = (const uint8_t *)*h;
    ASSERT_EQ('a', p[0]);
    ASSERT_EQ('a', p[1023]);
    flo_free(pool, *h);
    flo_pool_destroy(pool);
}

/* FLO_MAX_STATIC_CAP=4 for this target: four pages of slots. A 1 MiB area
 * fits more 1-byte blocks than the slots can, so slot exhaustion hits
 * first; the free area left at the refusal proves it. */
UTEST(SilentPool, StaticSlotExhaustion)
{
    enum { MAX = 20000 };
    FloPool *pool = flo_pool_create(1, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    void ***handles = (void ***)malloc(sizeof(void **) * MAX);
    ASSERT_TRUE(handles != NULL);

    uint64_t mark = brd_oom_mark();
    int n = 0;
    while (n < MAX) {
        handles[n] = flo_try_alloc(pool, 1, 0);
        if (!handles[n]) break;
        n++;
    }
    ASSERT_TRUE(n > 0);
    ASSERT_TRUE(n < MAX);
    ASSERT_EQ(BRD_OOM_KIND_MEMORY, brd_oom_unrecovered_since(mark));
    ASSERT_TRUE(flo_avail(pool) > 64 * 1024);   /* slots, not the area */

    for (int i = 0; i < n; i++)
        flo_free(pool, *handles[i]);
    free(handles);

    size_t live = 1, bytes = 1;
    flo_live_state(pool, &live, &bytes);
    ASSERT_EQ(0u, live);
    ASSERT_EQ(0u, bytes);

    void **again = flo_try_alloc(pool, 1, 0);
    ASSERT_TRUE(again != NULL);
    flo_free(pool, *again);
    flo_pool_destroy(pool);
}

UTEST(SilentPool, SqueezeKeepsPoolUsable)
{
    FloPool *pool = flo_pool_create(1, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    void **h[32];
    for (int i = 0; i < 32; i++) {
        h[i] = flo_try_alloc(pool, 16 * 1024, 0);
        ASSERT_TRUE(h[i] != NULL);
    }
    for (int i = 0; i < 32; i += 2) {
        flo_free(pool, *h[i]);
        h[i] = NULL;
    }

    ASSERT_TRUE(flo_squeeze(pool));
    void **x = flo_try_alloc(pool, 64 * 1024, 0);
    ASSERT_TRUE(x != NULL);
    flo_free(pool, *x);

    for (int i = 1; i < 32; i += 2)
        flo_free(pool, *h[i]);
    flo_pool_destroy(pool);
}

UTEST(SilentPool, ReallocGrowRefusedKeepsData)
{
    FloPool *pool = flo_pool_create(1, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    void **h = flo_try_alloc(pool, 1024, 0);
    ASSERT_TRUE(h != NULL);
    uint8_t *p = (uint8_t *)*h;
    for (int i = 0; i < 1024; i++)
        p[i] = (uint8_t)(i * 7);

    uint64_t mark = brd_oom_mark();
    ASSERT_FALSE(flo_try_realloc(pool, *h, flo_avail(pool) + 4096, 0));
    ASSERT_EQ(BRD_OOM_KIND_MEMORY, brd_oom_unrecovered_since(mark));

    p = (uint8_t *)*h;
    for (int i = 0; i < 1024; i++)
        ASSERT_EQ((int)(uint8_t)(i * 7), (int)p[i]);
    flo_free(pool, *h);
    flo_pool_destroy(pool);
}

UTEST_MAIN()
