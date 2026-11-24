/*
 * tests/bench_search.c — search/replace benchmarks.
 *
 * Separate executable bench_search — not part of ctest. Numbers are
 * recorded in memo.md (M7).
 */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ubench.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_search.h"
#include "test_vmem.h"

#ifndef BRED4_TEST_ASSETS_DIR
#define BRED4_TEST_ASSETS_DIR "assets"
#endif

static uint8_t *read_file(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz <= 0) { fclose(f); return NULL; }
    rewind(f);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 2);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return NULL; }
    buf[got] = 0;
    buf[got + 1] = 0;
    *out_len = got;
    return buf;
}

UBENCH_EX(Search, MemmemSampleMinifiedMiddle)
{
    size_t len = 0;
    uint8_t *hay = read_file(BRED4_TEST_ASSETS_DIR "/perf/sample_minified.js",
                             &len);
    if (!hay) {
        fprintf(stderr, "bench: sample_minified.js not found\n");
        exit(1);
    }
    uint8_t needle[24];
    memcpy(needle, hay + len / 2, sizeof needle);
    const uint8_t *hit = NULL;

    UBENCH_DO_BENCHMARK() {
        hit = brd_memmem(hay, len, needle, sizeof needle);
    }
    if (!hit)
        fprintf(stderr, "bench: sample_minified needle not found\n");
    free(hay);
}

UBENCH_EX(Search, MemmemPeriodicWorstCase)
{
    size_t len = 1u << 20;
    uint8_t *hay = (uint8_t *)malloc(len);
    memset(hay, 'a', len);
    uint8_t needle[65];
    memset(needle, 'a', 64);
    needle[64] = 'b';

    UBENCH_DO_BENCHMARK() {
        (void)brd_memmem(hay, len, needle, sizeof needle);
    }
    free(hay);
}

/* 10 MB document: "alpha beta gamma delta\n" repeated. */
#define DOC_PATTERN "alpha beta gamma delta\n"
#define DOC_TARGET  (10u * 1024u * 1024u)

static BrdDoc *make_doc(FloPool **out_pool, BrdFile **out_file)
{
    size_t plen = strlen(DOC_PATTERN);
    size_t reps = DOC_TARGET / plen + 1;
    size_t len = reps * plen;
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) exit(1);
    for (size_t i = 0; i < reps; i++)
        memcpy(buf + i * plen, DOC_PATTERN, plen);
    buf[len] = 0;
    buf[len + 1] = 0;

    FloPool *pool = flo_pool_create(256, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(buf, len);
    if (!pool || !file) exit(1);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    if (!doc) exit(1);
    *out_pool = pool;
    *out_file = file;
    return doc;
}

UBENCH_EX(Search, FindSearch10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc(&pool, &file);
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"gamma", .len = 5 };
    BrdFindMatch hit;
    BrdFindStats stats = { 0, 0 };

    UBENCH_DO_BENCHMARK() {
        (void)brd_find_search(doc, &q, 0, 0, false, &hit, &stats);
    }
    printf("bench: find_search total=%d\n", stats.total);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

UBENCH_EX(Replace, All10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc(&pool, &file);
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"beta", .len = 4 };

    UBENCH_DO_BENCHMARK() {
        BrdFindMatch *all = NULL;
        int32_t count = 0;
        if (brd_find_collect(doc, &q, &all, &count) && count > 0) {
            BrdEditInfo ei;
            if (brd_doc_replace_matches(doc, all, count,
                                        (const uint8_t *)"B", 1, 0, 0, &ei)) {
                BrdEditInfo uei;
                int nr = 0, nc = 0;
                bool more = false;
                BrdGroupRange range;
                BrdOpSelSnap pre;
                brd_doc_undo(doc, &uei, &nr, &nc, &more, &range, &pre);
            }
        }
        free(all);
    }

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

UBENCH_MAIN()
