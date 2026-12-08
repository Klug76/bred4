/*
 * tests/probe_pool_prepare.c — cost probe for the fallible-pool plan
 * (not in ctest).
 *
 * Measures the pool-level costs the A' plan depends on:
 *   - defragmentation vs a bare chain walk (the extra pass of an atomic
 *     two-pass defrag);
 *   - gap growth on demand vs one-shot reserve;
 *   - line-array growth with the 1/8 headroom of lines_resize;
 *   - history-payload growth by one byte (the coalescing pattern).
 *
 * The probe includes flo_pool.c on purpose: it needs FloHeader/FloPool
 * internals for the chain walk and the counters. Build targets:
 *   probe_pool_prepare      FLO_DEBUG_MODE=0 (production-like)
 *   probe_pool_prepare_dbg  FLO_DEBUG_MODE=2 (Debug gate)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "flo_pool.c"   /* internals: FloHeader, FloPool counters */
#include "brd_gap.h"
#include "test_vmem.h"

static double now_ms(void)
{
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER t;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
#endif
}

typedef struct {
    int64_t reallocs, realloc_moves, realloc_moved;
    int64_t defrags, defrag_moved;
} Stats;

static Stats stats_get(const FloPool *p)
{
    Stats s = {
        p->reallocs_in_whole, p->movreallocs_count, p->realloc_moves,
        p->defragments_in_whole, p->defragment_moves,
    };
    return s;
}

static void stats_delta(const char *what, Stats a, Stats b)
{
    printf("  %s: reallocs=%lld moves=%lld moved=%lld defrags=%lld defrag_moved=%lld\n",
           what,
           (long long)(b.reallocs - a.reallocs),
           (long long)(b.realloc_moves - a.realloc_moves),
           (long long)(b.realloc_moved - a.realloc_moved),
           (long long)(b.defrags - a.defrags),
           (long long)(b.defrag_moved - a.defrag_moved));
}

/* Walk the live chain. write_back stores each block's current data
 * address into its back_ptr (same value): this is the access pattern of
 * a defrag pass without the memmove. */
static size_t walk_chain(FloPool *pool, int write_back)
{
    size_t n = 0;
    FloHeader *h = pool->first_header;
    while (h < pool->last_header) {
        if (h != pool->first_header) {
            n++;
            if (write_back && h->back_ptr)
                *(h->back_ptr) = (void *)(h + 1);
        }
        h = (FloHeader *)((char *)h + h->block_size);
    }
    return n;
}

static void probe_defrag(int nblocks)
{
    FloPool *pool = flo_pool_create(256, test_vmem_ops());
    if (!pool) { printf("defrag: pool create failed\n"); return; }

    void ***hs = (void ***)calloc((size_t)nblocks, sizeof *hs);
    if (!hs) { flo_pool_destroy(pool); return; }
    for (int i = 0; i < nblocks; i++) {
        size_t sz = 64u + (size_t)(i % 4) * 64u;
        hs[i] = flo_alloc(pool, sz, 0);
        if (!hs[i] || !*hs[i]) {
            printf("defrag: alloc failed at %d\n", i);
            free(hs);
            flo_pool_destroy(pool);
            return;
        }
        memset(*hs[i], i & 0xff, 8);
    }
    for (int i = 0; i < nblocks; i += 2) {
        flo_free(pool, *hs[i]);
        hs[i] = NULL;
    }

    double t0 = now_ms();
    size_t live = walk_chain(pool, 0);
    double t_walk = now_ms() - t0;
    t0 = now_ms();
    (void)walk_chain(pool, 1);
    double t_walkw = now_ms() - t0;
    t0 = now_ms();
    flo_self_test(pool, false);
    double t_self = now_ms() - t0;

    Stats a = stats_get(pool);
    t0 = now_ms();
    flo_squeeze(pool);
    double t_sq = now_ms() - t0;
    Stats b = stats_get(pool);

    printf("defrag: blocks=%d live=%zu squeeze=%.3fms walk=%.3fms walk_write=%.3fms self_test=%.3fms\n",
           nblocks, live, t_sq, t_walk, t_walkw, t_self);
    stats_delta("squeeze", a, b);

    size_t blocks = 0, bytes = 0;
    flo_live_state(pool, &blocks, &bytes);
    printf("  after squeeze: live_blocks=%zu live_bytes=%zu\n", blocks, bytes);

    for (int i = 1; i < nblocks; i += 2)
        if (hs[i]) flo_free(pool, *hs[i]);
    free(hs);
    flo_pool_destroy(pool);
}

static void probe_gap(int appends)
{
    const uint32_t initial = 1000;
    uint8_t init[1000];
    memset(init, 'x', sizeof init);

    for (int mode = 0; mode < 2; mode++) {
        FloPool *pool = flo_pool_create(64, test_vmem_ops());
        if (!pool) { printf("gap: pool create failed\n"); return; }
        BrdGapSlab slab;
        brd_gap_slab_init(&slab);
        BrdGap *g = brd_gap_create(pool, &slab, init, initial);
        if (!g) {
            printf("gap: create failed\n");
            brd_gap_slab_release(&slab);
            flo_pool_destroy(pool);
            return;
        }

        Stats a = stats_get(pool);
        double t0 = now_ms();
        if (mode == 1) {
            uint32_t final_cap = initial + (uint32_t)appends;
            final_cap += final_cap / 8;
            if (final_cap < initial + (uint32_t)appends + 256u)
                final_cap = initial + (uint32_t)appends + 256u;
            flo_realloc(pool, *g->handle, final_cap, 0);
            g->capacity = final_cap;
            g->gap_end  = final_cap;   /* parked: right text is empty */
        }
        for (int i = 0; i < appends; i++) {
            uint8_t b = (uint8_t)(i * 31);
            /* Stage 4: insert requires reserved capacity; the grow mode
             * reserves per byte, the prepared mode reserved up front. */
            if (!brd_gap_reserve(pool, g, 1)) {
                printf("gap reserve failed at %d\n", i);
                break;
            }
            brd_gap_insert_bytes(pool, g, brd_gap_len(g), &b, 1);
        }
        double t = now_ms() - t0;
        Stats b = stats_get(pool);

        printf("gap %s: appends=%d time=%.3fms capacity=%u\n",
               mode ? "reserve" : "grow", appends, t, g->capacity);
        stats_delta("gap", a, b);

        brd_gap_destroy(pool, &slab, g);
        brd_gap_slab_release(&slab);
        flo_pool_destroy(pool);
    }
}

static void probe_lines(int rows)
{
    FloPool *pool = flo_pool_create(64, test_vmem_ops());
    if (!pool) { printf("lines: pool create failed\n"); return; }
    void **h = NULL;
    FLO_ALLOC_RESERVE(pool, &h, 32, 32 + 64 * 32);
    if (!h || !*h) { printf("lines: alloc failed\n"); flo_pool_destroy(pool); return; }

    Stats a = stats_get(pool);
    double t0 = now_ms();
    for (int r = 2; r <= rows; r++) {
        size_t need = (size_t)r * 32u;
        size_t hr = (r / 8 >= 64 ? (size_t)(r / 8) : 64u) * 32u;
        flo_realloc(pool, *h, need, need + hr);
    }
    double t = now_ms() - t0;
    Stats b = stats_get(pool);

    printf("lines: rows=%d time=%.3fms\n", rows, t);
    stats_delta("lines", a, b);

    flo_free(pool, *h);
    flo_pool_destroy(pool);
}

static void probe_payload(int appends)
{
    FloPool *pool = flo_pool_create(64, test_vmem_ops());
    if (!pool) { printf("payload: pool create failed\n"); return; }
    void **h = NULL;
    FLO_ALLOC(pool, &h, 1);
    if (!h || !*h) { printf("payload: alloc failed\n"); flo_pool_destroy(pool); return; }

    Stats a = stats_get(pool);
    double t0 = now_ms();
    for (int i = 2; i <= appends; i++)
        flo_realloc(pool, *h, (size_t)i, 0);
    double t = now_ms() - t0;
    Stats b = stats_get(pool);

    printf("payload: appends=%d time=%.3fms\n", appends, t);
    stats_delta("payload", a, b);

    flo_free(pool, *h);
    flo_pool_destroy(pool);
}

int main(void)
{
    printf("pool probe: FLO_DEBUG_MODE=%d\n", FLO_DEBUG_MODE);
    probe_defrag(100000);
    probe_gap(200000);
    probe_lines(200000);
    probe_payload(200000);
    return 0;
}
