/* Enter-at-top cost benchmark: continuous struct array vs handle array
 * inside flo_pool (the real pool from the deprecated prototype).
 * Historical bench code, lives in assets/bench/bench_enter/, not part of
 * the project build. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "flo_pool.h"
#include "win_vmem.h"

#define K_ITER 15

typedef struct {
    unsigned long long rows;
    const char *label;
} SizeDef;

static const SizeDef SIZES[] = {
    { 1000000ULL, "1.0M" },
    { 2500000ULL, "2.5M" },
    { 5000000ULL, "5.0M" },
};
#define N_SIZES ((int)(sizeof(SIZES) / sizeof(SIZES[0])))

static FloPool *g_pool;

typedef struct {
    void **arr;
    unsigned long long rows;
    size_t esz;
    size_t extra_rows;   /* reserved headroom ABOVE rows, in rows */
} Arr;

static double now_ms(void)
{
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

static int cmp_d(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static double median(double *a, int n)
{
    qsort(a, (size_t)n, sizeof(double), cmp_d);
    return a[n / 2];
}

/* flo_pool 'reserved' is the TOTAL block size; headroom = reserved - size. */
static void arr_setup(Arr *a, unsigned long long rows, size_t esz, size_t extra_rows)
{
    size_t size = (size_t)rows * esz;
    a->esz = esz;
    a->rows = rows;
    a->extra_rows = extra_rows;
    a->arr = flo_alloc(g_pool, size, size + extra_rows * esz);
    if (!a->arr) {
        fprintf(stderr, "flo_alloc failed (%llu x %zu)\n", rows, esz);
        exit(1);
    }
    memset(*a->arr, 0xAB, size);   /* force commit of all pages */
}

static void arr_teardown(Arr *a)
{
    flo_free(g_pool, *a->arr);
    a->arr = NULL;
}

/* Block placed right after the tested array so a realloc cannot grow
 * in place into the free tail. */
typedef struct { void **plug; } Plug;

static void plug_setup(Plug *p)
{
    p->plug = flo_alloc(g_pool, 4096, 0);
    if (!p->plug) exit(1);
    memset(*p->plug, 0xAB, 4096);
}

static void plug_teardown(Plug *p)
{
    flo_free(g_pool, *p->plug);
    p->plug = NULL;
}

/* Insert one blank row at index `at`, timing only the shift. */
static double op_shift(Arr *a, unsigned long long at)
{
    double t[K_ITER];
    for (int i = 0; i < K_ITER; i++) {
        unsigned char *base = (unsigned char *)*a->arr;
        unsigned long long cur = a->rows + (unsigned long long)i;
        unsigned long long tail = cur - at;
        double t0 = now_ms();
        memmove(base + (at + 1) * a->esz, base + at * a->esz, (size_t)(tail * a->esz));
        memset(base + at * a->esz, 0xCD, a->esz);
        t[i] = now_ms() - t0;
    }
    a->rows += K_ITER;
    return median(t, K_ITER);
}

/* Grow by one row, kept in place by the reserved headroom. */
static double op_realloc_inplace(Arr *a)
{
    double t[K_ITER];
    for (int i = 0; i < K_ITER; i++) {
        unsigned long long cur = a->rows + (unsigned long long)i;
        double t0 = now_ms();
        flo_realloc(g_pool, *a->arr, (size_t)((cur + 1) * a->esz),
                    (size_t)((cur + 1 + a->extra_rows - 1) * a->esz));
        t[i] = now_ms() - t0;
    }
    a->rows += K_ITER;
    a->extra_rows -= K_ITER;
    return median(t, K_ITER);
}

/* A plug block sits right behind the array and the array has NO headroom:
 * every +1 realloc must relocate the whole block (memcpy rows*esz). */
static double op_realloc_move(Arr *a)
{
    enum { M = 9 };
    double t[M];
    Plug p;
    plug_setup(&p);
    for (int i = 0; i < M; i++) {
        unsigned long long cur = a->rows + (unsigned long long)i;
        double t0 = now_ms();
        flo_realloc(g_pool, *a->arr, (size_t)((cur + 1) * a->esz), 0);
        t[i] = now_ms() - t0;
    }
    plug_teardown(&p);
    a->rows += M;
    return median(t, M);
}

/* Full Enter at `at`: grow the array by one row (in place, headroom),
 * then shift the tail. */
static double op_enter(Arr *a, unsigned long long at)
{
    double t[K_ITER];
    for (int i = 0; i < K_ITER; i++) {
        unsigned char *base;
        unsigned long long cur = a->rows + (unsigned long long)i;
        unsigned long long tail = cur - at;
        double t0 = now_ms();
        flo_realloc(g_pool, *a->arr, (size_t)((cur + 1) * a->esz),
                    (size_t)((cur + 1 + a->extra_rows - 1) * a->esz));
        base = (unsigned char *)*a->arr;
        memmove(base + (at + 1) * a->esz, base + at * a->esz, (size_t)(tail * a->esz));
        memset(base + at * a->esz, 0xCD, a->esz);
        t[i] = now_ms() - t0;
        a->rows++;
        a->extra_rows--;
    }
    return median(t, K_ITER);
}

/* Handle-array Enter: grow void*[] in place (headroom), shift, allocate
 * a tiny 32-byte line struct in the pool. */
static double op_handles_enter(Arr *a)
{
    double t[K_ITER];
    for (int i = 0; i < K_ITER; i++) {
        unsigned long long cur = a->rows + (unsigned long long)i;
        void **base;
        double t0 = now_ms();
        flo_realloc(g_pool, *a->arr, (size_t)((cur + 1) * sizeof(void *)),
                    (size_t)((cur + 1 + a->extra_rows - 1) * sizeof(void *)));
        base = (void **)*a->arr;
        memmove(base + 1, base, (size_t)(cur * sizeof(void *)));
        base[0] = flo_alloc(g_pool, 32, 0);
        t[i] = now_ms() - t0;
        a->rows++;
        a->extra_rows--;
    }
    return median(t, K_ITER);
}

/* Per-Enter tiny allocation alone (new line's gap buffer), no realloc. */
static double op_tiny_alloc(void)
{
    enum { M = 100 };
    double t[M];
    void **kept[M];
    for (int i = 0; i < M; i++) {
        double t0 = now_ms();
        kept[i] = flo_alloc(g_pool, 32, 0);
        t[i] = now_ms() - t0;
    }
    for (int i = 0; i < M; i++)
        flo_free(g_pool, *kept[i]);
    return median(t, M);
}

/* Replace-all path: rebuild the array in a fresh pool block, swap, free old. */
static double op_bulk_rebuild(unsigned long long rows, size_t esz)
{
    enum { M = 5 };
    double t[M];
    size_t size = (size_t)rows * esz;
    void **old_h = flo_alloc(g_pool, size, 0);
    if (!old_h) exit(1);
    memset(*old_h, 0xAB, size);
    for (int i = 0; i < M; i++) {
        double t0 = now_ms();
        void **new_h = flo_alloc(g_pool, size, 0);
        memcpy(*new_h, *old_h, size);
        flo_free(g_pool, *old_h);
        old_h = new_h;
        t[i] = now_ms() - t0;
    }
    flo_free(g_pool, *old_h);
    return median(t, M);
}

static void row(const char *rows_lbl, const char *op, size_t esz, double ms)
{
    printf("  %-7s %-44s %3zu   %8.3f\n", rows_lbl, op, esz, ms);
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    g_pool = flo_pool_create(1024, win_vmem_ops());
    if (!g_pool) {
        fprintf(stderr, "flo_pool_create failed\n");
        return 1;
    }

    printf("flo_pool Enter-cost bench, median of %d runs (Release /O2 x64)\n\n", K_ITER);
    printf("  rows     op                                              esz   median\n");
    printf("  --------------------------------------------------------------------------\n");

    for (int s = 0; s < N_SIZES; s++) {
        unsigned long long n = SIZES[s].rows;
        const char *lbl = SIZES[s].label;
        Arr a;

        arr_setup(&a, n, 32, K_ITER);
        row(lbl, "insert@0    shift BrdLine[]", 32, op_shift(&a, 0));
        arr_teardown(&a);

        arr_setup(&a, n, 40, K_ITER);
        row(lbl, "insert@0    shift BrdLine[] (prototype 40B)", 40, op_shift(&a, 0));
        arr_teardown(&a);

        arr_setup(&a, n, 8, K_ITER);
        row(lbl, "insert@0    shift void*[]", 8, op_shift(&a, 0));
        arr_teardown(&a);

        arr_setup(&a, n, 32, K_ITER);
        row(lbl, "insert@N/2  shift BrdLine[]", 32, op_shift(&a, n / 2));
        arr_teardown(&a);

        arr_setup(&a, n, 32, K_ITER);
        row(lbl, "grow+1      flo_realloc in-place (headroom)", 32, op_realloc_inplace(&a));
        arr_teardown(&a);

        arr_setup(&a, n, 32, 0);
        row(lbl, "grow+1      flo_realloc MOVE (plug, no headroom)", 32, op_realloc_move(&a));
        arr_teardown(&a);

        arr_setup(&a, n, 32, K_ITER);
        row(lbl, "Enter@0     realloc+shift BrdLine[]", 32, op_enter(&a, 0));
        arr_teardown(&a);

        arr_setup(&a, n, 8, K_ITER);
        row(lbl, "Enter@0     realloc+shift void*[] +tiny alloc", 8, op_handles_enter(&a));
        arr_teardown(&a);

        arr_setup(&a, n, 32, K_ITER);
        row(lbl, "tiny alloc  32B block (gap buffer), alone", 0, op_tiny_alloc());
        arr_teardown(&a);

        row(lbl, "replace-all bulk rebuild BrdLine[]", 32, op_bulk_rebuild(n, 32));

        printf("  --------------------------------------------------------------------------\n");
        fflush(stdout);
        flo_report(g_pool, false);
        flo_squeeze(g_pool);
    }

    flo_pool_destroy(g_pool);
    printf("done\n");
    return 0;
}
