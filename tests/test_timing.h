#ifndef BRED4_TEST_TIMING_H
#define BRED4_TEST_TIMING_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The only sanctioned wall-clock seam for tests. utest.h owns the QPC
 * declarations (windows.h's macros would poison core test sources). */
#include "utest.h"
#if !defined(_WIN32)
#include <time.h>
#endif

static inline double test_now_ms(void)
{
#if defined(_WIN32)
    utest_large_integer counter, freq;
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&freq);
    if (freq.QuadPart == 0) return 0.0;
    return (double)counter.QuadPart * 1000.0 / (double)freq.QuadPart;
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0.0;
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
#endif
}

/* Wall-clock asserts run only in the perf CTest entries, which set
 * BRED4_STRICT_TIMING=1; the blocking gate prints and ignores them. */
static inline bool test_strict_timing(void)
{
    static int cached = -1;
    if (cached < 0) {
        const char *v = getenv("BRED4_STRICT_TIMING");
        cached = (v && v[0] && strcmp(v, "0") != 0) ? 1 : 0;
    }
    return cached != 0;
}

#define TIMING_ASSERT(cond)                                              \
    do {                                                                 \
        bool timing_ok_ = (cond);                                        \
        if (test_strict_timing()) {                                      \
            ASSERT_TRUE(timing_ok_);                                     \
        } else if (!timing_ok_) {                                        \
            printf("timing (non-strict) missed: %s\n", #cond);           \
        }                                                                \
    } while (0)

#endif
