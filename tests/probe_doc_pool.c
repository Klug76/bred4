/*
 * tests/probe_doc_pool.c — document-level pool stats probe (not in ctest).
 *
 * Runs append-at-EOF editing scenarios on a 100k-line document and prints
 * flo_report after each phase, so the plan can see how often defrag and
 * moving reallocs actually happen during realistic editing. Links
 * bred4_core, so in a Debug build the pool is FLO_DEBUG_MODE=2 (phase
 * timings include self-tests; the counters are what matters).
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

#include "core/brd_doc.h"
#include "core/brd_file.h"
#include "core/flo_pool.h"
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

static void report(FloPool *pool, const char *phase, double ms)
{
    printf("--- %s: %.1f ms ---\n", phase, ms);
    fflush(stdout);
    flo_report(pool, false);
    fflush(stderr);
}

static void put_u32(uint8_t **p, uint32_t v)
{
    (*p)[0] = (uint8_t)(v);
    (*p)[1] = (uint8_t)(v >> 8);
    (*p)[2] = (uint8_t)(v >> 16);
    (*p)[3] = (uint8_t)(v >> 24);
    *p += 4;
}

static uint8_t *build_blob(int pieces, size_t *out_len)
{
    size_t len = 4;
    for (int i = 0; i < pieces; i++)
        len += 4 + (size_t)(20 + (i % 3) * 10) + 1;

    uint8_t *b = (uint8_t *)malloc(len);
    if (!b) return NULL;
    uint8_t *p = b;
    put_u32(&p, (uint32_t)pieces);
    for (int i = 0; i < pieces; i++) {
        size_t tlen = (size_t)(20 + (i % 3) * 10);
        put_u32(&p, (uint32_t)tlen);
        for (size_t k = 0; k < tlen; k++)
            *p++ = (uint8_t)('a' + (int)((i + (int)k) % 26));
        *p++ = (i + 1 < pieces) ? (uint8_t)BRD_EOL_LF
                                : (uint8_t)BRD_EOL_NONE;
    }
    *out_len = len;
    return b;
}

static void undo_all(BrdDoc *doc)
{
    BrdEditInfo ei;
    int nr = 0, nc = 0, steps = 0;
    bool more = false;
    while (brd_doc_can_undo(doc) && steps < 100000) {
        if (!brd_doc_undo(doc, &ei, &nr, &nc, &more, NULL, NULL)) break;
        steps++;
        while (more && steps < 100000) {
            if (!brd_doc_undo(doc, &ei, &nr, &nc, &more, NULL, NULL)) break;
            steps++;
        }
    }
    printf("undo steps: %d\n", steps);
}

static void redo_all(BrdDoc *doc)
{
    BrdEditInfo ei;
    int nr = 0, nc = 0, steps = 0;
    bool more = false;
    while (brd_doc_can_redo(doc) && steps < 100000) {
        if (!brd_doc_redo(doc, &ei, &nr, &nc, &more, NULL, NULL)) break;
        steps++;
        while (more && steps < 100000) {
            if (!brd_doc_redo(doc, &ei, &nr, &nc, &more, NULL, NULL)) break;
            steps++;
        }
    }
    printf("redo steps: %d\n", steps);
}

int main(int argc, char **argv)
{
    const size_t line_len = 40;
    size_t pool_mb    = argc > 1 ? (size_t)strtoul(argv[1], NULL, 10) : 512;
    int    lines      = argc > 2 ? atoi(argv[2]) : 100000;
    int    type_ops   = argc > 3 ? atoi(argv[3]) : 20000;
    int    enter_ops  = argc > 4 ? atoi(argv[4]) : 2000;
    int    paste_count  = argc > 5 ? atoi(argv[5]) : 100;
    int    paste_pieces = argc > 6 ? atoi(argv[6]) : 100;
    if (pool_mb < 1) pool_mb = 1;
    if (lines < 1) lines = 1;
    if (type_ops < 0) type_ops = 0;
    if (enter_ops < 0) enter_ops = 0;
    if (paste_count < 0) paste_count = 0;
    if (paste_pieces < 1) paste_pieces = 1;

    printf("doc probe: pool=%zu MB lines=%d type=%d enter=%d paste=%dx%d\n",
           pool_mb, lines, type_ops, enter_ops, paste_count, paste_pieces);

    size_t raw_len = (size_t)lines * (line_len + 1);
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    if (!raw) return 1;
    uint8_t *p = raw;
    for (int i = 0; i < lines; i++) {
        for (size_t k = 0; k < line_len; k++)
            *p++ = (uint8_t)('a' + (int)((i + (int)k) % 26));
        *p++ = '\n';
    }

    FloPool *pool = flo_pool_create(pool_mb, test_vmem_ops());
    if (!pool) { free(raw); return 1; }

    BrdFile *file = brd_file_from_mem(raw, raw_len);
    if (!file) { flo_pool_destroy(pool); return 1; }
    BrdDoc *doc = brd_doc_from_file(file, pool);
    if (!doc) {
        printf("doc create refused (pool too small)\n");
        brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }

    double t0 = now_ms();
    report(pool, "open", 0.0);

    BrdEditInfo ei;
    int nr = 0, nc = 0;

    t0 = now_ms();
    for (int i = 0; i < type_ops; i++) {
        int row = doc->line_count - 1;
        uint32_t col = brd_doc_line_len(doc, row);
        uint8_t ch = (uint8_t)('a' + (i % 26));
        if (!brd_doc_insert_bytes(doc, row, (int)col, &ch, 1,
                                  &ei, &nr, &nc)) {
            printf("type failed at %d\n", i);
            break;
        }
    }
    report(pool, "type at EOF", now_ms() - t0);

    t0 = now_ms();
    for (int i = 0; i < enter_ops; i++) {
        int row = doc->line_count - 1;
        uint32_t col = brd_doc_line_len(doc, row);
        if (!brd_doc_enter(doc, row, (int)col, &ei, &nr, &nc)) {
            printf("enter failed at %d\n", i);
            break;
        }
    }
    report(pool, "enter at EOF", now_ms() - t0);

    size_t blen = 0;
    uint8_t *blob = build_blob(paste_pieces, &blen);
    t0 = now_ms();
    for (int i = 0; i < paste_count && blob; i++) {
        int row = doc->line_count - 1;
        uint32_t col = brd_doc_line_len(doc, row);
        if (!brd_doc_insert_block(doc, row, col, blob, (uint32_t)blen,
                                  &ei, &nr, &nc)) {
            printf("paste failed at %d\n", i);
            break;
        }
    }
    report(pool, "paste at EOF", now_ms() - t0);
    free(blob);

    t0 = now_ms();
    undo_all(doc);
    report(pool, "undo all", now_ms() - t0);

    t0 = now_ms();
    redo_all(doc);
    report(pool, "redo all", now_ms() - t0);

    t0 = now_ms();
    brd_doc_close(doc);
    brd_file_close(file);
    report(pool, "doc close", now_ms() - t0);

    flo_pool_destroy(pool);
    return 0;
}
