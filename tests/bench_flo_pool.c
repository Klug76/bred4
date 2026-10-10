/*
 * tests/bench_flo_pool.c — FloPool benchmarks.
 *
 * Separate executable bred4_bench — not part of ctest.
 */

#ifdef _WIN32
/* ubench.h's Windows timing backend calls QueryPerformanceCounter /
 * QueryPerformanceFrequency (LARGE_INTEGER) but does not include
 * windows.h itself. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "ubench.h"
#include "core/flo_pool.h"
#include "test_vmem.h"

UBENCH_EX(FloPool, Alloc256Free)
{
    FloPool *pool = flo_pool_create(16, test_vmem_ops());
    void **h;
    UBENCH_DO_BENCHMARK() {
        FLO_ALLOC(pool, &h, 256);
        flo_free(pool, *h);
    }
    flo_pool_destroy(pool);
}

UBENCH_EX(FloPool, Alloc1KFree1K)
{
    FloPool *pool = flo_pool_create(16, test_vmem_ops());
    void **handles[1024];
    UBENCH_DO_BENCHMARK() {
        for (int i = 0; i < 1024; ++i)
            FLO_ALLOC(pool, &handles[i], 128);
        for (int i = 0; i < 1024; ++i)
            flo_free(pool, *handles[i]);
    }
    flo_pool_destroy(pool);
}

UBENCH_EX(FloPool, Realloc)
{
    FloPool *pool = flo_pool_create(16, test_vmem_ops());
    void **h;
    FLO_ALLOC_RESERVE(pool, &h, 64, 4096);
    UBENCH_DO_BENCHMARK() {
        flo_realloc(pool, *h, 128, 0);
        flo_realloc(pool, *h,  64, 0);
    }
    flo_free(pool, *h);
    flo_pool_destroy(pool);
}

UBENCH_MAIN()
