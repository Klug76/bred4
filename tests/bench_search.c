/*
 * tests/bench_search.c — search/replace benchmarks.
 *
 * Separate executable bench_search — not part of ctest. Numbers are
 * recorded in memo.md (M7).
 *
 * The A0 profile group (docs/notes/handoff_mac_core_search_replace_
 * 2026-11-25.md) models one user action per iteration: a navigation
 * press, one keystroke of a 10-char pattern, a wrap pair, a count pass,
 * a collect pass or a whole Replace All with its undo.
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

/* ── documents ──────────────────────────────────────────────────────── */

static BrdDoc *doc_from_buf(uint8_t *buf, size_t len,
                            FloPool **out_pool, BrdFile **out_file)
{
    FloPool *pool = flo_pool_create(256, test_vmem_ops());
    BrdFile *file = brd_file_from_mem(buf, len);
    if (!pool || !file) exit(1);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    if (!doc) exit(1);
    *out_pool = pool;
    *out_file = file;
    return doc;
}

static void free_doc(BrdDoc *doc, FloPool *pool, BrdFile *file)
{
    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* "alpha beta gamma delta\n" repeated — one "beta" per line. */
#define DOC_PATTERN "alpha beta gamma delta\n"
#define DOC_TARGET  (10u * 1024u * 1024u)

static BrdDoc *make_doc_lines(size_t target, FloPool **out_pool,
                              BrdFile **out_file)
{
    size_t plen = strlen(DOC_PATTERN);
    size_t reps = target / plen + 1;
    size_t len = reps * plen;
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) exit(1);
    for (size_t i = 0; i < reps; i++)
        memcpy(buf + i * plen, DOC_PATTERN, plen);
    buf[len] = 0;
    buf[len + 1] = 0;
    return doc_from_buf(buf, len, out_pool, out_file);
}

/* ~100-byte log lines; "request" appears once per line, "boot:" only in
 * the first line (the wrap scenario needs a hit near the top). */
static BrdDoc *make_doc_log(size_t target, FloPool **out_pool,
                            BrdFile **out_file)
{
    size_t cap = target + 256;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) exit(1);
    static const char first[] = "boot: ready\n";
    memcpy(buf, first, sizeof first - 1);
    size_t len = sizeof first - 1;
    unsigned n = 0;
    while (len + 160 < target) {
        char line[160];
        int k = snprintf(
            line, sizeof line,
            "2026-11-25T13:47:38.%03uZ INFO  svc[%05u] request id=%09u "
            "path=/api/v1/items status=200\n",
            n % 1000u, n % 100000u, n);
        if (k <= 0 || (size_t)k >= sizeof line) exit(1);
        memcpy(buf + len, line, (size_t)k);
        len += (size_t)k;
        n++;
    }
    buf[len] = 0;
    buf[len + 1] = 0;
    return doc_from_buf(buf, len, out_pool, out_file);
}

static BrdDoc *make_doc_asset(const char *name, FloPool **out_pool,
                              BrdFile **out_file)
{
    size_t len = 0;
    uint8_t *buf = read_file(name, &len);
    if (!buf) {
        fprintf(stderr, "bench: %s not found\n", name);
        exit(1);
    }
    return doc_from_buf(buf, len, out_pool, out_file);
}

/* Even spread of start rows over the document; keeps consecutive presses
 * at different places so the mean is not one lucky position. */
static int32_t next_row(unsigned *step, int32_t line_count)
{
    unsigned s = (*step)++;
    return (int32_t)((s * 2654435761u) % (unsigned)line_count);
}

static int32_t prev_row(unsigned *step, int32_t line_count)
{
    unsigned s = (*step)++;
    return 1 + (int32_t)((s * 2654435761u) % (unsigned)(line_count - 1));
}

static void typing_keystroke(BrdDoc *doc, const char *pattern, unsigned *step)
{
    uint32_t n = 1 + (uint32_t)((*step)++ % 10u);
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)pattern,
                       .len = n };
    BrdFindMatch hit;
    BrdFindStats stats;
    (void)brd_find_search(doc, &q, 0, 0, false, &hit, &stats);
}

/* The mac panel drives typing through the capped collect (FindController
 * rebuild -> collect): same pass, plus the capped match array and the
 * full count. */
static void typing_collect_keystroke(BrdDoc *doc, const char *pattern,
                                     unsigned *step)
{
    uint32_t n = 1 + (uint32_t)((*step)++ % 10u);
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)pattern,
                       .len = n };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    int32_t total = 0;
    (void)brd_find_collect_capped(doc, &q, 20000, &all, &count, &total);
    free(all);
}

/* ── memmem ─────────────────────────────────────────────────────────── */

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

/* ── A0: navigation ─────────────────────────────────────────────────── */

UBENCH_EX(Search, FindSearch10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_lines(DOC_TARGET, &pool, &file);
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"gamma",
                       .len = 5 };
    BrdFindMatch hit;
    BrdFindStats stats = { 0, 0 };

    UBENCH_DO_BENCHMARK() {
        (void)brd_find_search(doc, &q, 0, 0, false, &hit, &stats);
    }
    printf("bench: find_search total=%d\n", stats.total);

    free_doc(doc, pool, file);
}

UBENCH_EX(Search, FindNext10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_lines(DOC_TARGET, &pool, &file);
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"gamma", .len = 5 };
    BrdFindMatch hit;
    BrdFindStats stats;
    static unsigned step;

    UBENCH_DO_BENCHMARK() {
        int32_t row = next_row(&step, doc->line_count);
        (void)brd_find_search(doc, &q, row, 0, false, &hit, &stats);
    }

    free_doc(doc, pool, file);
}

UBENCH_EX(Search, FindPrev10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_lines(DOC_TARGET, &pool, &file);
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"gamma", .len = 5 };
    BrdFindMatch hit;
    BrdFindStats stats;
    static unsigned step;

    UBENCH_DO_BENCHMARK() {
        int32_t row = prev_row(&step, doc->line_count);
        (void)brd_find_search(doc, &q, row, 0, true, &hit, &stats);
    }

    free_doc(doc, pool, file);
}

UBENCH_EX(Search, FindNextLog20MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_log(20u * 1024u * 1024u, &pool, &file);
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"request", .len = 7 };
    BrdFindMatch hit;
    BrdFindStats stats;
    static unsigned step;

    UBENCH_DO_BENCHMARK() {
        int32_t row = next_row(&step, doc->line_count);
        (void)brd_find_search(doc, &q, row, 0, false, &hit, &stats);
    }
    printf("bench: log lines=%d\n", doc->line_count);

    free_doc(doc, pool, file);
}

/* Forward wrap as es_find_run does it: a miss from the tail, then a fresh
 * pass from the top of the document. */
UBENCH_EX(Search, WrapLog20MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_log(20u * 1024u * 1024u, &pool, &file);
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"boot:", .len = 5 };
    BrdFindMatch hit;
    BrdFindStats stats;

    UBENCH_DO_BENCHMARK() {
        (void)brd_find_search(doc, &q, doc->line_count - 1, 0, false,
                              &hit, &stats);
        (void)brd_find_search(doc, &q, 0, 0, false, &hit, &stats);
    }

    free_doc(doc, pool, file);
}

/* ── A2: early-exit navigation (rank exact, total not scanned) ──────── */
/* A fixed middle start keeps the cost per iteration stable: the fast path
 * scans the prefix up to the hit, so a rotating start would swing between
 * milliseconds and the whole document and defeat ubench's confidence. */

UBENCH_EX(Search, FindNextFast10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_lines(DOC_TARGET, &pool, &file);
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"gamma", .len = 5 };
    BrdFindMatch hit;
    int32_t rank;
    int32_t row = doc->line_count / 2;

    UBENCH_DO_BENCHMARK() {
        (void)brd_find_next(doc, &q, row, 0, false, &hit, &rank, NULL);
    }

    free_doc(doc, pool, file);
}

UBENCH_EX(Search, FindPrevFast10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_lines(DOC_TARGET, &pool, &file);
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"gamma", .len = 5 };
    BrdFindMatch hit;
    int32_t rank;
    int32_t row = doc->line_count / 2;

    UBENCH_DO_BENCHMARK() {
        (void)brd_find_next(doc, &q, row, 0, true, &hit, &rank, NULL);
    }

    free_doc(doc, pool, file);
}

UBENCH_EX(Search, FindNextFastLog20MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_log(20u * 1024u * 1024u, &pool, &file);
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"request", .len = 7 };
    BrdFindMatch hit;
    int32_t rank;
    int32_t row = doc->line_count / 2;

    UBENCH_DO_BENCHMARK() {
        (void)brd_find_next(doc, &q, row, 0, false, &hit, &rank, NULL);
    }

    free_doc(doc, pool, file);
}

/* Sparse pattern behind the caret: the fast path still scans to the end. */
UBENCH_EX(Search, FindNextFastSparseLog20MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_log(20u * 1024u * 1024u, &pool, &file);
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"boot:", .len = 5 };
    BrdFindMatch hit;
    int32_t rank;
    int32_t row = doc->line_count / 2;

    UBENCH_DO_BENCHMARK() {
        (void)brd_find_next(doc, &q, row, 0, false, &hit, &rank, NULL);
    }

    free_doc(doc, pool, file);
}

/* ── B2: multi-line patterns ────────────────────────────────────────── */
/* The generator doc repeats one line, so "delta\nalpha" matches at every
 * line boundary: collect and miss are the worst case for the enumeration.
 * A navigation press lands on the very next boundary, which is the case
 * the per-row suffix/prefix design makes cheap. */

UBENCH_EX(Search, MultilineCollect10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_lines(DOC_TARGET, &pool, &file);
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"delta\nalpha",
                              .len = 11 };
    BrdFindMatch *all = NULL;
    int32_t count = 0, total = 0;

    UBENCH_DO_BENCHMARK() {
        (void)brd_find_collect_capped(doc, &q, 20000, &all, &count, &total);
        free(all);
        all = NULL;
    }
    printf("bench: multiline collect stored=%d total=%d\n", count, total);

    free_doc(doc, pool, file);
}

UBENCH_EX(Search, MultilineNextFast10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_lines(DOC_TARGET, &pool, &file);
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"delta\nalpha",
                              .len = 11 };
    BrdFindMatch hit;
    int32_t rank;
    int32_t row = doc->line_count / 2;

    UBENCH_DO_BENCHMARK() {
        (void)brd_find_next(doc, &q, row, 0, false, &hit, &rank, NULL);
    }

    free_doc(doc, pool, file);
}

/* The suffix hits on every row, the next line never starts with "zzz":
 * a full pass with one failed prefix compare per boundary. */
UBENCH_EX(Search, MultilineMiss10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_lines(DOC_TARGET, &pool, &file);
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"delta\nzzz", .len = 9 };
    int32_t total = -1;

    UBENCH_DO_BENCHMARK() {
        (void)brd_find_count(doc, &q, &total);
    }
    printf("bench: multiline miss total=%d\n", total);

    free_doc(doc, pool, file);
}

UBENCH_EX(Search, MultilineFoldCollect10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_lines(DOC_TARGET, &pool, &file);
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"DELTA\nalpha",
                              .len = 11 };
    int32_t total = -1;

    UBENCH_DO_BENCHMARK() {
        (void)brd_find_count(doc, &q, &total);
    }
    printf("bench: multiline fold total=%d\n", total);

    free_doc(doc, pool, file);
}

/* ── A0: typing ─────────────────────────────────────────────────────── */

UBENCH_EX(Search, TypingMinified2MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_asset(BRED4_TEST_ASSETS_DIR
                                 "/perf/sample_minified.js", &pool, &file);
    static unsigned step;

    UBENCH_DO_BENCHMARK() {
        typing_keystroke(doc, "getElement", &step);
    }

    free_doc(doc, pool, file);
}

UBENCH_EX(Search, Typing10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_lines(DOC_TARGET, &pool, &file);
    static unsigned step;

    UBENCH_DO_BENCHMARK() {
        typing_keystroke(doc, "beta gamma", &step);
    }

    free_doc(doc, pool, file);
}

UBENCH_EX(Search, TypingMac10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_lines(DOC_TARGET, &pool, &file);
    static unsigned step;

    UBENCH_DO_BENCHMARK() {
        typing_collect_keystroke(doc, "beta gamma", &step);
    }

    free_doc(doc, pool, file);
}

UBENCH_EX(Search, TypingMacLog20MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_log(20u * 1024u * 1024u, &pool, &file);
    static unsigned step;

    UBENCH_DO_BENCHMARK() {
        typing_collect_keystroke(doc, "request id", &step);
    }

    free_doc(doc, pool, file);
}

/* Counter refresh after an edit: the platform re-runs the full pass. */
UBENCH_EX(Search, AfterEdit10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_lines(DOC_TARGET, &pool, &file);
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"gamma", .len = 5 };
    BrdFindMatch hit;
    BrdFindStats stats;
    static unsigned step;

    UBENCH_DO_BENCHMARK() {
        int32_t row = next_row(&step, doc->line_count);
        BrdEditInfo ei;
        int nr = 0, nc = 0;
        if (brd_doc_insert_bytes(doc, row, 0, (const uint8_t *)"x", 1,
                                 &ei, &nr, &nc)) {
            (void)brd_find_search(doc, &q, nr, (uint32_t)nc, false, &hit,
                                  &stats);
            BrdEditInfo uei;
            int ur = 0, uc = 0;
            bool more = false;
            BrdGroupRange range;
            BrdOpSelSnap pre;
            (void)brd_doc_undo(doc, &uei, &ur, &uc, &more, &range, &pre);
        }
    }

    free_doc(doc, pool, file);
}

/* Find in Selection over a tenth of the document. */
UBENCH_EX(Search, Range10MB)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_lines(DOC_TARGET, &pool, &file);
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"gamma",
                       .len = 5 };
    q.range.active = true;
    q.range.row0 = doc->line_count / 10;
    q.range.row1 = doc->line_count * 2 / 10;
    q.range.col0 = 0;
    q.range.col1 = brd_doc_line_len(doc, q.range.row1);
    BrdFindMatch hit;
    BrdFindStats stats;

    UBENCH_DO_BENCHMARK() {
        (void)brd_find_search(doc, &q, q.range.row0, 0, false, &hit,
                              &stats);
    }

    free_doc(doc, pool, file);
}

/* ── A0: mac panel typing (debounced collect) ───────────────────────── */
/* ── A0: Replace All, count / collect / apply ───────────────────────── */

static void count_pass(BrdDoc *doc)
{
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"beta", .len = 4 };
    BrdFindMatch hit;
    BrdFindStats stats;
    (void)brd_find_search(doc, &q, 0, 0, false, &hit, &stats);
}

static void collect_pass(BrdDoc *doc)
{
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"beta", .len = 4 };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    (void)brd_find_collect(doc, &q, &all, &count);
    free(all);
}

static void replace_all_pass(BrdDoc *doc)
{
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"beta", .len = 4 };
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
            (void)brd_doc_undo(doc, &uei, &nr, &nc, &more, &range, &pre);
        }
    }
    free(all);
}

#define REPLACE_DOC_1K    (1000u * 23u)
#define REPLACE_DOC_100K  (100000u * 23u)
#define REPLACE_DOC_455K  DOC_TARGET

#define DEFINE_REPLACE_BENCHES(SUFFIX, DOC_BYTES)                             \
    UBENCH_EX(Replace, Count##SUFFIX)                                        \
    {                                                                        \
        FloPool *pool;                                                       \
        BrdFile *file;                                                       \
        BrdDoc *doc = make_doc_lines(DOC_BYTES, &pool, &file);               \
        UBENCH_DO_BENCHMARK() { count_pass(doc); }                           \
        free_doc(doc, pool, file);                                           \
    }                                                                        \
    UBENCH_EX(Replace, Collect##SUFFIX)                                      \
    {                                                                        \
        FloPool *pool;                                                       \
        BrdFile *file;                                                       \
        BrdDoc *doc = make_doc_lines(DOC_BYTES, &pool, &file);               \
        UBENCH_DO_BENCHMARK() { collect_pass(doc); }                         \
        free_doc(doc, pool, file);                                           \
    }                                                                        \
    UBENCH_EX(Replace, All##SUFFIX)                                          \
    {                                                                        \
        FloPool *pool;                                                       \
        BrdFile *file;                                                       \
        BrdDoc *doc = make_doc_lines(DOC_BYTES, &pool, &file);               \
        UBENCH_DO_BENCHMARK() { replace_all_pass(doc); }                     \
        free_doc(doc, pool, file);                                           \
    }

DEFINE_REPLACE_BENCHES(1k, REPLACE_DOC_1K)
DEFINE_REPLACE_BENCHES(100k, REPLACE_DOC_100K)
DEFINE_REPLACE_BENCHES(455k, REPLACE_DOC_455K)

/* 100k lines become 200k: one bulk run over every matched row. */
UBENCH_EX(Replace, AllMultiline100k)
{
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc = make_doc_lines(REPLACE_DOC_100K, &pool, &file);
    static BrdFindQuery q = { .flags = 0,
                              .bytes = (const uint8_t *)"beta", .len = 4 };

    UBENCH_DO_BENCHMARK() {
        BrdFindMatch *all = NULL;
        int32_t count = 0;
        if (brd_find_collect(doc, &q, &all, &count) && count > 0) {
            BrdEditInfo ei;
            if (brd_doc_replace_block(doc, all, count,
                                      (const uint8_t *)"B\nb", 3, 0, 0,
                                      &ei)) {
                BrdEditInfo uei;
                int nr = 0, nc = 0;
                bool more = false;
                BrdGroupRange range;
                BrdOpSelSnap pre;
                (void)brd_doc_undo(doc, &uei, &nr, &nc, &more, &range,
                                   &pre);
            }
        }
        free(all);
    }

    free_doc(doc, pool, file);
}

UBENCH_MAIN()
