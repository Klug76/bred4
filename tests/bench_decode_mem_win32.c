/*
 * tests/bench_decode_mem_win32.c — decode time and memory benchmark.
 * Not part of ctest; run with the workload size in MiB:
 *   bench_decode_mem_win32.exe [MiB]
 */

#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/brd_sesc.h"

static double mib(SIZE_T v)
{
    return (double)v / (1024.0 * 1024.0);
}

static void mem_state(PROCESS_MEMORY_COUNTERS_EX *m)
{
    memset(m, 0, sizeof(*m));
    m->cb = sizeof(*m);
    if (!GetProcessMemoryInfo(GetCurrentProcess(),
                               (PROCESS_MEMORY_COUNTERS *)m, sizeof(*m))) {
        memset(m, 0, sizeof(*m));
    }
}

static int run_case(const char *name, BrdEncoding enc, size_t n,
                    uint8_t fill, bool utf16_pairs, LARGE_INTEGER qpf)
{
    uint8_t *raw = (uint8_t *)malloc(n);
    if (!raw) {
        printf("%-14s malloc(%zu) failed\n", name, n);
        return 1;
    }
    if (utf16_pairs) {
        for (size_t i = 0; i + 1 < n; i += 2) {
            raw[i]     = 0x80;   /* low surrogate 0xDC80 in LE */
            raw[i + 1] = 0xDC;
        }
        if (n & 1) raw[n - 1] = 0x41;
    } else {
        memset(raw, fill, n);
    }

    PROCESS_MEMORY_COUNTERS_EX before, after;
    mem_state(&before);

    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    size_t out_len = 0;
    uint32_t escapes = 0;
    uint8_t *out = brd_sesc_decode(enc, raw, n, &out_len, &escapes);
    QueryPerformanceCounter(&t1);

    if (!out) {
        printf("%-14s decode failed\n", name);
        free(raw);
        return 1;
    }
    mem_state(&after);

    double ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0
              / (double)qpf.QuadPart;
    double delta = (double)after.PrivateUsage - (double)before.PrivateUsage;
    printf("%-14s raw %7.1f MiB -> %7.1f MiB  esc %9u  %8.1f ms  "
           "private +%7.1f MiB  peak %8.1f MiB\n",
           name, mib(n), mib(out_len), escapes, ms,
           mib((SIZE_T)(delta > 0 ? delta : 0)),
           mib(after.PeakWorkingSetSize));

    free(out);
    free(raw);
    return 0;
}

int main(int argc, char **argv)
{
    size_t mb = 64;
    if (argc > 1) {
        long v = atol(argv[1]);
        if (v > 0 && v <= 256) mb = (size_t)v;
    }
    size_t n = mb * 1024u * 1024u;

    LARGE_INTEGER qpf;
    QueryPerformanceFrequency(&qpf);
    printf("decode benchmark: %zu MiB per case\n", mb);

    int rc = 0;
    rc |= run_case("utf8-ascii",   BRD_ENC_UTF8,     n, 'a',  false, qpf);
    rc |= run_case("utf8-invalid", BRD_ENC_UTF8,     n, 0xFF, false, qpf);
    rc |= run_case("cp1251-box",   BRD_ENC_CP1251,   n, 0x82, false, qpf);
    rc |= run_case("cp866-box",    BRD_ENC_CP866,    n, 0xB0, false, qpf);
    rc |= run_case("koi8-box",     BRD_ENC_KOI8_R,   n, 0x80, false, qpf);
    rc |= run_case("utf16-low",    BRD_ENC_UTF16_LE, n, 0,    true,  qpf);
    return rc;
}
