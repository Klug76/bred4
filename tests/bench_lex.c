/*
 * tests/bench_lex.c — tier-A open/scan benchmark (A6.6/A8).
 *
 * Separate executable bench_lex, not part of ctest. Run it from the
 * build directory (Debug) and build/Release (Release); numbers go to
 * docs/notes/lex_perf.md.
 */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/flo_pool.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/brd_grid.h"
#include "core/brd_bracket.h"
#include "core/lex/brd_lang.h"
#include "core/lex/brd_lex.h"
#include "test_vmem.h"

enum { BENCH_MB = 10 };

static double qpc_ms(LARGE_INTEGER a, LARGE_INTEGER b, LARGE_INTEGER f)
{
#ifdef _WIN32
    return (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart;
#else
    (void)a;
    (void)b;
    (void)f;
    return 0.0;
#endif
}

static void qpc_now(LARGE_INTEGER *t)
{
#ifdef _WIN32
    QueryPerformanceCounter(t);
#else
    t->QuadPart = 0;
#endif
}

static uint64_t private_bytes(void)
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof pmc))
        return (uint64_t)pmc.PrivateUsage;
#else
    (void)0;
#endif
    return 0;
}

static char *make_json(size_t target, size_t *out_len)
{
    char *text = (char *)malloc(target + 4096);
    if (!text) return NULL;
    size_t off = 0;
    off += (size_t)snprintf(text + off, 8, "{\n");
    while (off + 1100 < target) {
        off += (size_t)snprintf(text + off, 8, "\"");
        memset(text + off, 'a', 994);
        off += 994;
        off += (size_t)snprintf(text + off, 16, "\": 1,\n");
    }
    off += (size_t)snprintf(text + off, 8, "}\n");
    *out_len = off;
    return text;
}

static char *make_md(size_t target, size_t *out_len)
{
    char *text = (char *)malloc(target + 4096);
    if (!text) return NULL;
    static const char block[] =
        "# Heading\n\n```json\n{\"key\": 1}\n```\n\ntext **bold** _it_ `code`\n\n";
    size_t off = 0;
    while (off + sizeof(block) < target) {
        memcpy(text + off, block, sizeof(block) - 1);
        off += sizeof(block) - 1;
    }
    *out_len = off;
    return text;
}

static int run_one(const char *label, char *text, size_t len, BrdLang lang)
{
    LARGE_INTEGER freq, t0, t1, t2, t3, t4, t5;
#ifdef _WIN32
    QueryPerformanceFrequency(&freq);
#else
    freq.QuadPart = 1;
#endif
    uint64_t mem0 = private_bytes();

    FloPool *pool = flo_pool_create(512, test_vmem_ops());
    if (!pool) return 1;

    qpc_now(&t0);
    BrdFile *file = brd_file_from_mem((uint8_t *)text, len);
    if (!file) {
        fprintf(stderr, "%s: brd_file_from_mem failed\n", label);
        flo_pool_destroy(pool);
        return 1;
    }
    BrdDoc *doc = brd_doc_from_file(file, pool);
    qpc_now(&t1);
    if (!doc) {
        fprintf(stderr, "%s: brd_doc_from_file failed\n", label);
        brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }
    uint64_t mem_doc = private_bytes();
    brd_cells_recompute_max(doc);
    qpc_now(&t2);
    uint64_t mem_cells = private_bytes();
    BrdLexAttachResult att = brd_lex_attach_ex(doc, lang);
    qpc_now(&t3);
    if (att != BRD_LEX_ATTACH_OK) {
        fprintf(stderr, "%s: attach failed (%d)\n", label, (int)att);
        brd_doc_close(doc);
        brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }

    uint64_t bytes = brd_doc_text_bytes(doc);
    int lines = doc->line_count;

    qpc_now(&t4);
    bool done = false;
    for (int guard = 0; guard < 64 && !done && brd_lex_scan_pending(doc);
         guard++)
        done = brd_lex_scan_to(doc, -1, UINT32_MAX);
    qpc_now(&t5);
    if (!done) {
        fprintf(stderr, "%s: scan did not finish\n", label);
        brd_doc_close(doc);
        brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }

    uint64_t mem1 = private_bytes();
    double doc_ms = qpc_ms(t0, t1, freq);
    double cells_ms = qpc_ms(t1, t2, freq);
    double att_ms = qpc_ms(t2, t3, freq);
    double scan_ms = qpc_ms(t4, t5, freq);
    double mb_s = scan_ms > 0.0
        ? (double)bytes / (scan_ms * 1048576.0 / 1000.0) : 0.0;
    printf("%s: %llu bytes, %d lines, open %.1f ms "
           "(doc %.1f + cells %.1f + attach %.1f), "
           "full scan %.1f ms (%.0f MB/s), mem +%.1f MB "
           "(doc %.1f + grid %.1f + lex %.1f)\n",
           label, (unsigned long long)bytes, lines,
           doc_ms + cells_ms + att_ms, doc_ms, cells_ms, att_ms,
           scan_ms, mb_s, (double)(mem1 - mem0) / 1048576.0,
           (double)(mem_doc - mem0) / 1048576.0,
           (double)(mem_cells - mem_doc) / 1048576.0,
           (double)(mem1 - mem_cells) / 1048576.0);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
    return 0;
}

static unsigned g_probe_calls;

static bool bench_bracket_kind(void *ctx, int32_t row, uint32_t col,
                               BrdBracketLexKind *kind)
{
    uint8_t k = BRD_LEX_K_PLAIN;
    g_probe_calls++;
    if (!brd_lex_span_kind_best((BrdDoc *)ctx, row, col, &k)) return false;
    switch (k) {
    case BRD_LEX_K_STRING:  *kind = BRD_BRACKET_LEX_STRING; break;
    case BRD_LEX_K_COMMENT: *kind = BRD_BRACKET_LEX_COMMENT; break;
    default:                *kind = BRD_BRACKET_LEX_PLAIN; break;
    }
    return true;
}

/* Diagnostic: the platform bracket provider on one file/position. */
static int bracket_probe(const char *path, int row, uint32_t col)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return 1;
    }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 1; }
    long sz = ftell(f);
    rewind(f);
    if (sz <= 0) { fclose(f); return 1; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 2);
    if (!buf) { fclose(f); return 1; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return 1; }
    buf[sz] = 0;
    buf[sz + 1] = 0;

    FloPool *pool = flo_pool_create(512, test_vmem_ops());
    if (!pool) { free(buf); return 1; }
    BrdFile *file = brd_file_from_mem(buf, (size_t)sz);
    BrdDoc *doc = file ? brd_doc_from_file(file, pool) : NULL;
    if (!doc) {
        if (file) brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }
    BrdLang lang = brd_lang_from_path(path);
    if (lang == BRD_LANG_NONE) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, 0);
        lang = brd_lang_sniff((const char *)lb.ptr, lb.len);
    }
    if (brd_lex_attach_ex(doc, lang) != BRD_LEX_ATTACH_OK) {
        fprintf(stderr, "attach failed\n");
        brd_doc_close(doc);
        brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }

    BrdBracketLex lex = { bench_bracket_kind, doc };
    BrdBracketOpts opts = { .lang = lang, .lex = &lex };
    BrdBracketMatch m;
    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);

    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    uint32_t line_len = brd_doc_line_len(doc, 0);
    QueryPerformanceCounter(&t0);
    int ns = brd_lex_line(doc, 0, 0, line_len, &spans, &tier);
    QueryPerformanceCounter(&t1);
    printf("line spans: %d tier=%d in %.2f ms (line %u B)\n", ns, (int)tier,
           qpc_ms(t0, t1, freq), line_len);

    QueryPerformanceCounter(&t0);
    for (int i = 0; i < 1000; i++)
        (void)brd_lex_span_kind_best(doc, 0, (uint32_t)(i % 1000), NULL);
    QueryPerformanceCounter(&t1);
    printf("1000 span_kind_best: %.2f ms\n", qpc_ms(t0, t1, freq));

    g_probe_calls = 0;
    QueryPerformanceCounter(&t0);
    bool found = brd_bracket_match(doc, row, col, &opts, &m);
    QueryPerformanceCounter(&t1);
    printf("lang=%s lines=%d bracket %s in %.1f ms (lex calls %u)", 
           brd_lang_name(lang), doc->line_count, found ? "match" : "none",
           qpc_ms(t0, t1, freq), g_probe_calls);
    if (found)
        printf(" (row %d col %u -> row %d col %u)", m.row0, m.col0, m.row1,
               m.col1);
    putchar('\n');

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
    return 0;
}

/* Diagnostic: tier spans of a byte window (the renderer path for mega lines). */
static int dump_slice(const char *path, int row, uint32_t start, uint32_t len)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return 1;
    }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 1; }
    long sz = ftell(f);
    rewind(f);
    if (sz <= 0) { fclose(f); return 1; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 2);
    if (!buf) { fclose(f); return 1; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return 1; }
    buf[sz] = 0;
    buf[sz + 1] = 0;

    FloPool *pool = flo_pool_create(512, test_vmem_ops());
    if (!pool) { free(buf); return 1; }
    BrdFile *file = brd_file_from_mem(buf, (size_t)sz);
    BrdDoc *doc = file ? brd_doc_from_file(file, pool) : NULL;
    if (!doc) {
        if (file) brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }
    BrdLang lang = brd_lang_from_path(path);
    if (lang == BRD_LANG_NONE) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, 0);
        lang = brd_lang_sniff((const char *)lb.ptr, lb.len);
    }
    if (brd_lex_attach_ex(doc, lang) != BRD_LEX_ATTACH_OK) {
        fprintf(stderr, "attach failed\n");
        brd_doc_close(doc);
        brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }
    (void)brd_lex_scan_to(doc, row, UINT32_MAX);

    uint32_t line_len = brd_doc_line_len(doc, row);
    if (start > line_len) start = line_len;
    if (len > line_len - start) len = line_len - start;
    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    int n = brd_lex_line(doc, row, start, start + len, &spans, &tier);
    QueryPerformanceCounter(&t1);
    printf("slice [%u,%u) of line %u: tier=%d spans=%d in %.2f ms\n", start,
           start + len, line_len, (int)tier, n, qpc_ms(t0, t1, freq));
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    for (int i = 0; i < n && i < 40; i++)
        printf("  [%u,%u) kind=%u '%.*s'\n", spans[i].start, spans[i].end,
               spans[i].kind, (int)(spans[i].end - spans[i].start),
               lb.ptr + spans[i].start);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
    return 0;
}

static int dump_row(const char *path, int row, int count)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return 1;
    }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 1; }
    long sz = ftell(f);
    rewind(f);
    if (sz <= 0) { fclose(f); return 1; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 2);
    if (!buf) { fclose(f); return 1; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return 1; }
    buf[sz] = 0;
    buf[sz + 1] = 0;

    FloPool *pool = flo_pool_create(512, test_vmem_ops());
    if (!pool) { free(buf); return 1; }
    BrdFile *file = brd_file_from_mem(buf, (size_t)sz);
    BrdDoc *doc = file ? brd_doc_from_file(file, pool) : NULL;
    if (!doc) {
        fprintf(stderr, "open failed\n");
        if (file) brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }

    BrdLang lang = brd_lang_from_path(path);
    if (lang == BRD_LANG_NONE) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, 0);
        lang = brd_lang_sniff((const char *)lb.ptr, lb.len);
    }
    printf("lang=%s (%d) lines=%d\n", brd_lang_name(lang), (int)lang,
           doc->line_count);
    if (brd_lex_attach_ex(doc, lang) != BRD_LEX_ATTACH_OK) {
        fprintf(stderr, "attach failed\n");
        brd_doc_close(doc);
        brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }
    if (row < 0 || row >= doc->line_count) {
        fprintf(stderr, "row out of range\n");
        brd_doc_close(doc);
        brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }
    if (count < 1) count = 1;

    for (int r = row; r < row + count && r < doc->line_count; r++) {
        (void)brd_lex_scan_to(doc, r, UINT32_MAX);
        uint32_t len = brd_doc_line_len(doc, r);
        const BrdLexSpan *spans = NULL;
        BrdLexTier tier = BRD_LEX_TIER_NONE;
        int n = brd_lex_line(doc, r, 0, len, &spans, &tier);
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        printf("row %d: tier=%d valid_to=%u spans=%d\n", r, (int)tier,
               brd_lex_valid_to(doc), n);
        if (lb.len) fwrite(lb.ptr, 1, lb.len, stdout);
        putchar('\n');
        for (int i = 0; i < n; i++)
            printf("  [%u,%u) kind=%u '%.*s'\n", spans[i].start,
                   spans[i].end, spans[i].kind,
                   (int)(spans[i].end - spans[i].start),
                   lb.ptr + spans[i].start);
    }

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
    return 0;
}

/* Per-row scan timing: shows which rows make the scheduler lag. */
static int profile_rows(const char *path, int from)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return 1; }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 1; }
    long sz = ftell(f);
    rewind(f);
    if (sz <= 0) { fclose(f); return 1; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 2);
    if (!buf) { fclose(f); return 1; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return 1; }
    buf[sz] = 0;
    buf[sz + 1] = 0;

    FloPool *pool = flo_pool_create(512, test_vmem_ops());
    if (!pool) { free(buf); return 1; }
    BrdFile *file = brd_file_from_mem(buf, (size_t)sz);
    BrdDoc *doc = file ? brd_doc_from_file(file, pool) : NULL;
    if (!doc) {
        if (file) brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }
    BrdLang lang = brd_lang_from_path(path);
    if (lang == BRD_LANG_NONE) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, 0);
        lang = brd_lang_sniff((const char *)lb.ptr, lb.len);
    }
    printf("lang=%s (%d) lines=%d\n", brd_lang_name(lang), (int)lang,
           doc->line_count);
    if (brd_lex_attach_ex(doc, lang) != BRD_LEX_ATTACH_OK) {
        fprintf(stderr, "attach failed\n");
        brd_doc_close(doc);
        brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }
    if (from < 0 || from >= doc->line_count) from = 0;

    LARGE_INTEGER fq;
    QueryPerformanceFrequency(&fq);
    LARGE_INTEGER total0, total1;
    qpc_now(&total0);
    double worst = 0.0;
    int worst_row = -1;
    int slow = 0;
    for (int r = from; r < doc->line_count; r++) {
        LARGE_INTEGER t0, t1;
        qpc_now(&t0);
        (void)brd_lex_scan_to(doc, r, UINT32_MAX);
        qpc_now(&t1);
        double ms = qpc_ms(t0, t1, fq);
        if (ms >= 1.0) {
            BrdLineBytes lb = brd_doc_line_bytes(doc, r);
            printf("row %d: %.2f ms (%u B)\n", r, ms, lb.len);
            slow++;
        }
        if (ms > worst) { worst = ms; worst_row = r; }
    }
    qpc_now(&total1);
    printf("total %.2f ms, slow rows=%d, worst row %d: %.2f ms\n",
           qpc_ms(total0, total1, fq), slow, worst_row, worst);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
    return 0;
}

/* Paint path: the renderer asks brd_lex_line_view for each visible row.
 * A full scan first fills the row-keyed span store, so this measures what
 * a Page Up/Down frame pays when the rows are already authoritative. */
static int view_rows(const char *path, int from, int count)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return 1; }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 1; }
    long sz = ftell(f);
    rewind(f);
    if (sz <= 0) { fclose(f); return 1; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 2);
    if (!buf) { fclose(f); return 1; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return 1; }
    buf[sz] = 0;
    buf[sz + 1] = 0;

    FloPool *pool = flo_pool_create(512, test_vmem_ops());
    if (!pool) { free(buf); return 1; }
    BrdFile *file = brd_file_from_mem(buf, (size_t)sz);
    BrdDoc *doc = file ? brd_doc_from_file(file, pool) : NULL;
    if (!doc) {
        if (file) brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }
    BrdLang lang = brd_lang_from_path(path);
    if (lang == BRD_LANG_NONE) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, 0);
        lang = brd_lang_sniff((const char *)lb.ptr, lb.len);
    }
    if (brd_lex_attach_ex(doc, lang) != BRD_LEX_ATTACH_OK) {
        fprintf(stderr, "attach failed\n");
        brd_doc_close(doc);
        brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }
    while (!brd_lex_scan_to(doc, -1, UINT32_MAX)) {}

    if (from < 0 || from >= doc->line_count) from = 0;
    if (count < 1 || from + count > doc->line_count)
        count = doc->line_count - from;

    LARGE_INTEGER fq, total0, total1;
    QueryPerformanceFrequency(&fq);
    qpc_now(&total0);
    double worst = 0.0;
    int worst_row = -1, slow = 0;
    for (int r = from; r < from + count; r++) {
        LARGE_INTEGER t0, t1;
        uint32_t len = brd_doc_line_len(doc, r);
        const BrdLexSpan *spans = NULL;
        qpc_now(&t0);
        int n = brd_lex_line_view(doc, r, 0, len, &spans, NULL);
        qpc_now(&t1);
        double ms = qpc_ms(t0, t1, fq);
        if (ms >= 1.0) {
            printf("row %d: %.2f ms (spans %d, %u B)\n", r, ms, n, len);
            slow++;
        }
        if (ms > worst) { worst = ms; worst_row = r; }
    }
    qpc_now(&total1);
    printf("view %d..%d: total %.2f ms, slow rows=%d, worst row %d: %.2f ms\n",
           from, from + count - 1, qpc_ms(total0, total1, fq), slow,
           worst_row, worst);

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
    return 0;
}

static void print_row_spans(const char *tag, BrdDoc *doc, int row,
                            const BrdLexSpan *spans, int n)
{
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    printf("%s row %d spans=%d\n", tag, row, n);
    for (int i = 0; i < n; i++)
        printf("  [%u,%u) kind=%u '%.*s'\n", spans[i].start, spans[i].end,
               spans[i].kind, (int)(spans[i].end - spans[i].start),
               lb.ptr + spans[i].start);
}

static void show_view(BrdDoc *doc, int r, const char *tag)
{
    uint32_t len = brd_doc_line_len(doc, r);
    const BrdLexSpan *pv = NULL;
    BrdLexTier tv = BRD_LEX_TIER_NONE;
    int nv = brd_lex_line_view(doc, r, 0, len, &pv, &tv);
    printf("view %s row %d: ready=%d tier=%d n=%d\n", tag, r,
           brd_lex_row_spans_ready(doc, r) ? 1 : 0, (int)tv, nv);
}

/* Diagnostic: del > 0 deletes that many bytes, del < 0 inserts -del 'x'
 * bytes, 0 skips the edit; then finish the scan and compare the paint path
 * (brd_lex_line_view) with the exact API for every row. */
static int edit_probe(const char *path, int row, uint32_t col, int del,
                      int target)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return 1;
    }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 1; }
    long sz = ftell(f);
    rewind(f);
    if (sz <= 0) { fclose(f); return 1; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 2);
    if (!buf) { fclose(f); return 1; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return 1; }
    buf[sz] = 0;
    buf[sz + 1] = 0;

    FloPool *pool = flo_pool_create(512, test_vmem_ops());
    if (!pool) { free(buf); return 1; }
    BrdFile *file = brd_file_from_mem(buf, (size_t)sz);
    BrdDoc *doc = file ? brd_doc_from_file(file, pool) : NULL;
    if (!doc) {
        if (file) brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }
    BrdLang lang = brd_lang_from_path(path);
    if (lang == BRD_LANG_NONE) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, 0);
        lang = brd_lang_sniff((const char *)lb.ptr, lb.len);
    }
    if (brd_lex_attach_ex(doc, lang) != BRD_LEX_ATTACH_OK) {
        fprintf(stderr, "attach failed\n");
        brd_doc_close(doc);
        brd_file_close(file);
        flo_pool_destroy(pool);
        return 1;
    }
    while (!brd_lex_scan_to(doc, row + 40, UINT32_MAX)) {}
    printf("after prime: valid_to=%u\n", brd_lex_valid_to(doc));
    for (int r = row - 2; r <= row + 5; r++)
        if (r >= 0 && r < doc->line_count) show_view(doc, r, "prime");

    BrdEditInfo ei = {0};
    if (del > 0) {
        if (!brd_doc_delete_fwd(doc, row, col, del, &ei)) {
            fprintf(stderr, "delete failed\n");
            brd_doc_close(doc);
            brd_file_close(file);
            flo_pool_destroy(pool);
            return 1;
        }
    } else if (del < 0) {
        int n = -del;
        uint8_t *bytes = (uint8_t *)malloc((size_t)n);
        if (!bytes) {
            brd_doc_close(doc);
            brd_file_close(file);
            flo_pool_destroy(pool);
            return 1;
        }
        memset(bytes, 'x', (size_t)n);
        int nr = 0, nc = 0;
        bool ok = brd_doc_insert_bytes(doc, row, col, bytes, (uint32_t)n,
                                       &ei, &nr, &nc);
        free(bytes);
        if (!ok) {
            fprintf(stderr, "insert failed\n");
            brd_doc_close(doc);
            brd_file_close(file);
            flo_pool_destroy(pool);
            return 1;
        }
    }
    if (target < 0) target = -1;
    if (target >= 0) {
        while (!brd_lex_scan_to(doc, target, UINT32_MAX)) {}
    } else {
        while (!brd_lex_scan_to(doc, -1, UINT32_MAX)) {}
    }

    printf("after edit scan: valid_to=%u pending=%d\n",
           brd_lex_valid_to(doc), brd_lex_scan_pending(doc) ? 1 : 0);
    for (int r = row - 2; r <= row + 5; r++)
        if (r >= 0 && r < doc->line_count) show_view(doc, r, "post");
    int rep = brd_lex_republish_rows(doc, row - 2, row + 8, 20);
    printf("republished %d rows\n", rep);
    for (int r = row - 2; r <= row + 5; r++)
        if (r >= 0 && r < doc->line_count) show_view(doc, r, "repaired");

    int bad = 0, ready = 0, b_rows = 0;
    for (int r = 0; r < doc->line_count; r++) {
        uint32_t len = brd_doc_line_len(doc, r);
        const BrdLexSpan *pv = NULL, *pe = NULL;
        BrdLexTier tv = BRD_LEX_TIER_NONE;
        int nv = brd_lex_line_view(doc, r, 0, len, &pv, &tv);
        int ne = brd_lex_line(doc, r, 0, len, &pe, NULL);
        if (brd_lex_row_spans_ready(doc, r)) ready++;
        if (tv != BRD_LEX_TIER_A || nv != ne) {
            if (bad < 10)
                printf("bad row %d: view tier=%d n=%d exact n=%d ready=%d\n",
                       r, (int)tv, nv, ne,
                       brd_lex_row_spans_ready(doc, r) ? 1 : 0);
            if (tv != BRD_LEX_TIER_A) b_rows++;
            bad++;
            continue;
        }
        for (int i = 0; i < nv; i++)
            if (pv[i].start != pe[i].start || pv[i].end != pe[i].end
                || pv[i].kind != pe[i].kind) {
                if (bad < 10)
                    printf("bad row %d span %d: view %u-%u:%u exact %u-%u:%u\n",
                           r, i, pv[i].start, pv[i].end, pv[i].kind,
                           pe[i].start, pe[i].end, pe[i].kind);
                bad++;
                break;
            }
    }
    printf("edit row=%d col=%u del=%d: lines=%d ready=%d tierB=%d bad=%d\n",
           row, col, del, doc->line_count, ready, b_rows, bad);

    for (int r = row - 1; r <= row + 2; r++) {
        if (r < 0 || r >= doc->line_count) continue;
        uint32_t len = brd_doc_line_len(doc, r);
        const BrdLexSpan *sp = NULL;
        int n = brd_lex_line(doc, r, 0, len, &sp, NULL);
        print_row_spans("exact", doc, r, sp, n);
    }

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc >= 3 && strcmp(argv[1], "--bracket") == 0)
        return bracket_probe(argv[2], argc >= 4 ? atoi(argv[3]) : 0,
                             argc >= 5 ? (uint32_t)atoi(argv[4]) : 0u);
    if (argc >= 6 && strcmp(argv[1], "--edit") == 0)
        return edit_probe(argv[2], atoi(argv[3]),
                          (uint32_t)strtoul(argv[4], NULL, 10),
                          atoi(argv[5]),
                          argc >= 7 ? atoi(argv[6]) : atoi(argv[3]) + 40);
    if (argc >= 6 && strcmp(argv[1], "--slice") == 0)
        return dump_slice(argv[2], atoi(argv[3]),
                          (uint32_t)strtoul(argv[4], NULL, 10),
                          (uint32_t)strtoul(argv[5], NULL, 10));
    if (argc >= 4 && strcmp(argv[1], "--view") == 0)
        return view_rows(argv[2], atoi(argv[3]),
                         argc >= 5 ? atoi(argv[4]) : 40);
    if (argc >= 4 && strcmp(argv[1], "--dump") == 0)
        return dump_row(argv[2], atoi(argv[3]),
                        argc >= 5 ? atoi(argv[4]) : 1);
    if (argc >= 3 && strcmp(argv[1], "--profile") == 0)
        return profile_rows(argv[2], argc >= 4 ? atoi(argv[3]) : 0);
    if (argc >= 3 && strcmp(argv[1], "--attach") == 0) {
        BrdLang lang = brd_lang_from_name(argv[2]);
        char *text;
        size_t n = 0;

        if (lang == BRD_LANG_NONE) {
            fprintf(stderr, "unknown language: %s\n", argv[2]);
            return 1;
        }
        size_t mb = argc >= 4 ? (size_t)atoi(argv[3]) : (size_t)BENCH_MB;
        if (mb < 1) mb = 1;
        text = make_md(mb * 1024u * 1024u, &n);
        if (!text)
            return 1;
        return run_one(argv[2], text, n, lang);
    }

    size_t len = 0;
    char *json = make_json((size_t)BENCH_MB * 1024u * 1024u, &len);
    if (!json) return 1;
    int rc = run_one("json", json, len, BRD_LANG_JSON);

    char *md = make_md((size_t)BENCH_MB * 1024u * 1024u, &len);
    if (!md) return rc ? rc : 1;
    int rc2 = run_one("md", md, len, BRD_LANG_MD);
    return rc ? rc : rc2;
}
