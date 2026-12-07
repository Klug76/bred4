#pragma once

/* Core headers are included from both C and C++ translation units; the
 * C11 keyword is not available in C++ mode. */
#ifdef __cplusplus
#define BRD_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define BRD_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif
