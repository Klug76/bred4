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

int main(int argc, char **argv)
{
    if (argc >= 4 && strcmp(argv[1], "--dump") == 0)
        return dump_row(argv[2], atoi(argv[3]),
                        argc >= 5 ? atoi(argv[4]) : 1);

    size_t len = 0;
    char *json = make_json((size_t)BENCH_MB * 1024u * 1024u, &len);
    if (!json) return 1;
    int rc = run_one("json", json, len, BRD_LANG_JSON);

    char *md = make_md((size_t)BENCH_MB * 1024u * 1024u, &len);
    if (!md) return rc ? rc : 1;
    int rc2 = run_one("md", md, len, BRD_LANG_MD);
    return rc ? rc : rc2;
}
