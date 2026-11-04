#ifndef BRED4_TEST_TIMING_H
#define BRED4_TEST_TIMING_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Wall-clock asserts run only in the perf CTest entries, which set
 * BRED4_STRICT_TIMING=1; the blocking gate prints and ignores them. */
static bool test_strict_timing(void)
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
