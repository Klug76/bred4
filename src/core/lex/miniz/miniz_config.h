#pragma once

/*
 * Configuration for the vendored tinfl subset of miniz (MIT).
 *
 * Source: github.com/richgel999/miniz @ 2c50092b3a4010760df02e7842960abdc3f25ee3
 * (miniz_common.h, miniz_tinfl.h, miniz_tinfl.c; decompression only).
 * Divergence from upstream: this file stands in for miniz_export.h and the
 * platform configuration block of miniz.h, which the trimmed files no longer
 * include.
 */

#ifndef MINIZ_EXPORT
#define MINIZ_EXPORT
#endif

#define MINIZ_NO_STDIO
#define MINIZ_NO_TIME

#if defined(_MSC_VER)
#define MZ_FORCEINLINE __forceinline
#elif defined(__GNUC__)
#define MZ_FORCEINLINE __inline__ __attribute__((__always_inline__))
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L
#define MZ_FORCEINLINE inline
#else
#define MZ_FORCEINLINE
#endif

#if !defined(MINIZ_LITTLE_ENDIAN)
#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__)
#if (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define MINIZ_LITTLE_ENDIAN 1
#else
#define MINIZ_LITTLE_ENDIAN 0
#endif
#elif defined(_M_IX86) || defined(_M_X64) || defined(__i386__) || defined(__x86_64__)
#define MINIZ_LITTLE_ENDIAN 1
#else
#define MINIZ_LITTLE_ENDIAN 0
#endif
#endif

#if !defined(MINIZ_USE_UNALIGNED_LOADS_AND_STORES)
#define MINIZ_USE_UNALIGNED_LOADS_AND_STORES 0
#define MINIZ_UNALIGNED_USE_MEMCPY
#endif

#if !defined(MINIZ_HAS_64BIT_REGISTERS)
#if defined(_M_X64) || defined(_WIN64) || defined(_LP64) || defined(__LP64__) || defined(__x86_64__)
#define MINIZ_HAS_64BIT_REGISTERS 1
#else
#define MINIZ_HAS_64BIT_REGISTERS 0
#endif
#endif
