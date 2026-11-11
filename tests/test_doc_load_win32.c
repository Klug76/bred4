#include "utest.h"
#include "platform/win32/win_doc_load.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "test_vmem.h"
#include <stdlib.h>
#include <string.h>

static uint8_t *dup_bytes(const void *p, size_t n)
{
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    if (n) memcpy(buf, p, n);
    buf[n] = 0;
    buf[n + 1] = 0;
    return buf;
}

static FloPool *pool_new(void)
{
    return flo_pool_create(4, test_vmem_ops());
}

static void pool_done(FloPool *pool)
{
    flo_self_test(pool, false);
    flo_pool_destroy(pool);
}

UTEST(DocLoad, AutoDetectsAndComputesMaxCells)
{
    static const char text[] = "ab\n\tc";
    FloPool *pool = pool_new();
    ASSERT_TRUE(pool != NULL);

    WinLoadedDoc d;
    ASSERT_EQ(WIN_DOC_LOAD_OK, win_doc_build_from_mem(
        dup_bytes(text, sizeof text - 1), sizeof text - 1,
        BRD_ENC_AUTO, BRD_HINT_NONE, pool, &d));
    ASSERT_TRUE(d.file != NULL);
    ASSERT_TRUE(d.doc != NULL);
    ASSERT_EQ(BRD_ENC_UTF8, d.file->encoding);
    ASSERT_EQ(2, d.doc->line_count);
    ASSERT_EQ(5u, d.doc->max_cells);

    win_doc_loaded_close(&d);
    pool_done(pool);
}

UTEST(DocLoad, AsciiBatHintPicksOem866)
{
    static const char text[] = "@echo off\r\n";
    FloPool *pool = pool_new();
    ASSERT_TRUE(pool != NULL);

    WinLoadedDoc d;
    ASSERT_EQ(WIN_DOC_LOAD_OK, win_doc_build_from_mem(
        dup_bytes(text, sizeof text - 1), sizeof text - 1,
        BRD_ENC_AUTO, BRD_HINT_CP866, pool, &d));
    ASSERT_EQ(BRD_ENC_CP866, d.file->encoding);
    win_doc_loaded_close(&d);

    pool_done(pool);
}

UTEST(DocLoad, ForceOverridesDetection)
{
    static const uint8_t bytes[] = { 0xC3, 0xA9 };   /* U+00E9 in UTF-8 */
    FloPool *pool = pool_new();
    ASSERT_TRUE(pool != NULL);

    WinLoadedDoc d;
    ASSERT_EQ(WIN_DOC_LOAD_OK, win_doc_build_from_mem(
        dup_bytes(bytes, sizeof bytes), sizeof bytes,
        BRD_ENC_AUTO, BRD_HINT_NONE, pool, &d));
    ASSERT_EQ(BRD_ENC_UTF8, d.file->encoding);
    win_doc_loaded_close(&d);

    ASSERT_EQ(WIN_DOC_LOAD_OK, win_doc_build_from_mem(
        dup_bytes(bytes, sizeof bytes), sizeof bytes,
        BRD_ENC_CP1251, BRD_HINT_NONE, pool, &d));
    ASSERT_EQ(BRD_ENC_CP1251, d.file->encoding);
    win_doc_loaded_close(&d);

    pool_done(pool);
}

UTEST(DocLoad, BomWinsInAutoAndIsDataWhenForced)
{
    static const uint8_t bytes[] = { 0xEF, 0xBB, 0xBF, 'A' };
    FloPool *pool = pool_new();
    ASSERT_TRUE(pool != NULL);

    WinLoadedDoc d;
    ASSERT_EQ(WIN_DOC_LOAD_OK, win_doc_build_from_mem(
        dup_bytes(bytes, sizeof bytes), sizeof bytes,
        BRD_ENC_AUTO, BRD_HINT_NONE, pool, &d));
    ASSERT_EQ(BRD_ENC_UTF8, d.file->encoding);
    ASSERT_EQ(3, d.file->bom_len);
    win_doc_loaded_close(&d);

    ASSERT_EQ(WIN_DOC_LOAD_OK, win_doc_build_from_mem(
        dup_bytes(bytes, sizeof bytes), sizeof bytes,
        BRD_ENC_CP1251, BRD_HINT_NONE, pool, &d));
    ASSERT_EQ(BRD_ENC_CP1251, d.file->encoding);
    ASSERT_EQ(0, d.file->bom_len);
    win_doc_loaded_close(&d);

    pool_done(pool);
}

UTEST(DocLoad, EmptyBufferYieldsOneEmptyLine)
{
    FloPool *pool = pool_new();
    ASSERT_TRUE(pool != NULL);

    WinLoadedDoc d;
    ASSERT_EQ(WIN_DOC_LOAD_OK, win_doc_build_from_mem(
        dup_bytes(NULL, 0), 0, BRD_ENC_AUTO, BRD_HINT_NONE, pool, &d));
    ASSERT_EQ(1, d.doc->line_count);
    ASSERT_EQ(0u, d.doc->max_cells);
    win_doc_loaded_close(&d);

    pool_done(pool);
}

UTEST_MAIN()
