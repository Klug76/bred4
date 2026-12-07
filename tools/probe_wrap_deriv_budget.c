/*
 * probe_wrap_deriv_budget.c — how much do the derived caches cost, and
 * where do their byte budgets bite?
 *
 * Standalone, links the Release core so the shipped pool mode applies:
 *     clang -O2 -I src -I src/core -I tests tools/probe_wrap_deriv_budget.c \
 *           tests/posix_vmem.c build/Release/libbred4_core.a \
 *           -o /tmp/probe_budget && /tmp/probe_budget
 *
 * Scenarios: a megabyte-class document wrapped at a narrow and a wide
 * pane, and deriv maps settled row by row with the platform-style
 * periodic eviction. Each scenario prints the counter next to the manual
 * sizeof arithmetic: the difference must be the scratch walk buffer
 * (wrap) or zero (deriv).
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "brd_doc.h"
#include "brd_deriv.h"
#include "brd_file.h"
#include "brd_grid.h"
#include "brd_wrap.h"
#include "flo_pool.h"
#include "test_vmem.h"

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/* `rows` lines of `len` bytes: only '\n' separators, so a long word wraps
 * by cluster (no break opportunities). */
static BrdDoc *make_doc(FloPool *pool, int rows, int len, char ch,
                        BrdFile **out_file)
{
    size_t total = (size_t)rows * (size_t)len + (size_t)rows - 1;
    uint8_t *buf = (uint8_t *)malloc(total ? total : 1);
    if (!buf) return NULL;
    uint8_t *p = buf;
    for (int r = 0; r < rows; r++) {
        memset(p, (unsigned char)ch, (size_t)len);
        p += len;
        if (r + 1 < rows) *p++ = '\n';
    }
    BrdFile *f = brd_file_from_mem(buf, total);
    if (!f) {
        free(buf);
        *out_file = NULL;
        return NULL;
    }
    *out_file = f;
    return brd_doc_from_file(f, pool);
}

static void measure_wrap(FloPool *pool, int rows, int len, uint32_t width)
{
    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(pool, rows, len, 'a', &file);
    if (!doc) {
        printf("wrap: doc build failed\n");
        return;
    }

    BrdWrap *w = brd_wrap_create();
    bool ok = w && brd_wrap_reset(w, doc->line_count)
              && brd_wrap_set_width(w, doc->line_count, width);
    if (!ok) {
        printf("wrap: layout init failed\n");
        brd_doc_close(doc);
        brd_file_close(file);
        return;
    }

    double t0 = now_ms();
    bool done = false;
    long steps = 0;
    while (!done) {
        brd_wrap_scan_step(w, doc, 256, 0, &done);
        if (++steps > 100000000L) break;
    }
    double dt = now_ms() - t0;

    int exact = 0;
    for (int i = 0; i < doc->line_count; i++)
        if (brd_wrap_line_exact(w, i)) exact++;

    uint64_t line_rows = (uint64_t)(len + (int)width - 1) / width;
    /* a single-row line stores no break list at all */
    uint64_t per_line  = line_rows > 1 ? 16 + (line_rows + 1) * 8 : 0;
    uint64_t bytes     = brd_wrap_bytes(w);

    printf("wrap %d x %d B, width %u:\n", rows, len, width);
    printf("  scan %.1f ms in %ld steps, done=%d\n", dt, steps, (int)done);
    printf("  exact %d/%d, total_rows %" PRIu64 "\n",
           exact, doc->line_count, brd_wrap_total_rows(w));
    printf("  bytes %" PRIu64 " (%.2f MiB), budget %u MiB, latched=%d\n",
           bytes, (double)bytes / (1024.0 * 1024.0),
           (unsigned)(BRD_WRAP_BYTES_MAX / (1024u * 1024u)),
           exact < doc->line_count);
    printf("  manual %.2f MiB (header+points %" PRIu64 " B/line, "
           "scratch walk buffer extra)\n",
           (double)(exact * per_line) / (1024.0 * 1024.0), per_line);
    printf("  diff vs manual: %" PRId64 " B\n",
           (int64_t)bytes - (int64_t)(exact * per_line));

    brd_wrap_destroy(w);
    brd_doc_close(doc);
    brd_file_close(file);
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

static void measure_deriv_fill(FloPool *pool, int rows, int len)
{
    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(pool, rows, len, 'x', &file);
    if (!doc) {
        printf("deriv fill: doc build failed\n");
        return;
    }

    double t0 = now_ms();
    for (int r = 0; r < rows; r++)
        (void)brd_grid_ensure_map(doc, r, 0, 1);
    double dt = now_ms() - t0;

    BrdDeriv *d = brd_doc_line(doc, 0)->deriv;
    uint64_t per = brd_deriv_bytes(d);
    uint64_t bytes = brd_doc_deriv_bytes(doc);

    printf("deriv fill %d x %d B:\n", rows, len);
    printf("  paint %.1f ms, count %d, cap %u, mark_cap %u, "
           "sizeof(BrdDeriv) %u\n",
           dt, doc->deriv_count, d ? d->cap : 0, d ? d->mark_cap : 0,
           (unsigned)sizeof(BrdDeriv));
    printf("  per deriv %" PRIu64 " B, bytes %" PRIu64 " (%.2f MiB), "
           "sum %" PRIu64 ", budget %u MiB\n",
           per, bytes, (double)bytes / (1024.0 * 1024.0), sum_deriv_bytes(doc),
           (unsigned)(BRD_DERIV_BYTES_MAX / (1024u * 1024u)));

    /* one sweep with the band at the far end: stops at the byte budget */
    BrdDerivBand band = { rows - 1, rows - 1 };
    double t1 = now_ms();
    int evicted = brd_doc_deriv_evict(doc, &band, 1, 100000);
    double dt2 = now_ms() - t1;

    printf("  evict (band at last row): %.2f ms, evicted %d, count %d, "
           "bytes %" PRIu64 " (%.2f MiB), sum %" PRIu64 "\n",
           dt2, evicted, doc->deriv_count, brd_doc_deriv_bytes(doc),
           (double)brd_doc_deriv_bytes(doc) / (1024.0 * 1024.0),
           sum_deriv_bytes(doc));

    brd_doc_close(doc);
    brd_file_close(file);
}

/* Paints a document row by row and evicts every `every` rows around the
 * visible band, like the platform scan ticks do. */
static void measure_deriv_paint(FloPool *pool, int rows, int len, int every)
{
    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(pool, rows, len, 'x', &file);
    if (!doc) {
        printf("deriv paint: doc build failed\n");
        return;
    }

    uint64_t peak = 0;
    int peak_count = 0;
    int evicted_total = 0;
    const int half = 200;

    double t0 = now_ms();
    for (int r = 0; r < rows; r++) {
        (void)brd_grid_ensure_map(doc, r, 0, 1);
        uint64_t b = brd_doc_deriv_bytes(doc);
        if (b > peak) {
            peak = b;
            peak_count = doc->deriv_count;
        }
        if ((r + 1) % every == 0) {
            BrdDerivBand band = { r - half, r + half };
            evicted_total += brd_doc_deriv_evict(doc, &band, 1, 4096);
        }
    }
    double dt = now_ms() - t0;

    printf("deriv paint %d x %d B, evict every %d rows, band +-%d:\n",
           rows, len, every, half);
    printf("  %.1f ms, peak bytes %.2f MiB at count %d\n", dt,
           (double)peak / (1024.0 * 1024.0), peak_count);
    printf("  final count %d, bytes %" PRIu64 " (%.2f MiB), evicted %d, "
           "sum %" PRIu64 ", budget %u MiB\n",
           doc->deriv_count, brd_doc_deriv_bytes(doc),
           (double)brd_doc_deriv_bytes(doc) / (1024.0 * 1024.0),
           evicted_total, sum_deriv_bytes(doc),
           (unsigned)(BRD_DERIV_BYTES_MAX / (1024u * 1024u)));

    brd_doc_close(doc);
    brd_file_close(file);
}

int main(void)
{
    FloPool *pool = flo_pool_create(512, test_vmem_ops());
    if (!pool) {
        printf("pool build failed\n");
        return 1;
    }

    measure_wrap(pool, 1000000, 30, 80);      /* typical: one row per line */
    measure_wrap(pool, 1000000, 30, 20);      /* typical: two rows          */
    measure_wrap(pool, 1000000, 110, 20);     /* narrow pane: hits the cap  */
    measure_wrap(pool, 1000000, 110, 80);
    measure_deriv_fill(pool, 2000, 4000);
    measure_deriv_paint(pool, 4000, 4000, 64);

    flo_pool_destroy(pool);
    return 0;
}
