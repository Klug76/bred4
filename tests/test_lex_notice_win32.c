#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_lex_notice_win32.c — one lex availability toast per document
 * for the size cap and the scanner limit (the UI latch without an HWND).
 */

#include "platform/win32/win_lex_notice.h"
#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/lex/brd_lex.h"
#include "test_vmem.h"
#include <stdlib.h>
#include <string.h>

struct NoticeFixture { FloPool *pool; };

UTEST_F_SETUP(NoticeFixture)
{
    utest_fixture->pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
}

UTEST_F_TEARDOWN(NoticeFixture)
{
    (void)utest_result;
    brd_lex_debug_set_doc_max(BRD_LEX_DOC_MAX);
    size_t live = 0, bytes = 0;
    flo_live_state(utest_fixture->pool, &live, &bytes);
    ASSERT_EQ(0u, live);
    ASSERT_EQ(0u, bytes);
    flo_self_test(utest_fixture->pool, false);
    flo_pool_destroy(utest_fixture->pool);
}

static BrdDoc *make_doc(FloPool *pool, const char *text, BrdFile **file_out,
                        bool attach)
{
    size_t len = strlen(text);
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) return NULL;
    memcpy(buf, text, len);
    buf[len] = 0;
    buf[len + 1] = 0;
    BrdFile *f = brd_file_from_mem(buf, len);
    if (!f) {
        free(buf);
        return NULL;
    }
    BrdDoc *d = brd_doc_from_file(f, pool);
    if (!d) {
        brd_file_close(f);
        return NULL;
    }
    if (attach && !brd_lex_attach(d, BRD_LANG_JS)) {
        brd_doc_close(d);
        brd_file_close(f);
        return NULL;
    }
    *file_out = f;
    return d;
}

UTEST_F(NoticeFixture, scan_limit_once_per_document)
{
    BrdFile *file = NULL, *file2 = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "let a = \"x\";\n", &file,
                           true);
    BrdDoc *doc2 = make_doc(utest_fixture->pool, "let b = \"y\";\n", &file2,
                            true);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(doc2 != NULL);
    brd_lex_debug_set_cap_limit(doc, 1);
    brd_lex_debug_set_cap_limit(doc2, 1);
    (void)brd_lex_scan_to(doc, -1, UINT32_MAX);
    (void)brd_lex_scan_to(doc2, -1, UINT32_MAX);
    ASSERT_TRUE(brd_lex_scan_failed(doc));

    WinLexNotice n = { 0, 0 };
    EXPECT_EQ(WIN_LEX_NOTICE_SCAN_LIMIT, win_lex_notice_check(&n, doc));
    EXPECT_EQ(WIN_LEX_NOTICE_NONE, win_lex_notice_check(&n, doc));
    ASSERT_TRUE(win_lex_notice_text(WIN_LEX_NOTICE_SCAN_LIMIT) != NULL);
    EXPECT_EQ(WIN_LEX_NOTICE_SCAN_LIMIT, win_lex_notice_check(&n, doc2));
    EXPECT_EQ(WIN_LEX_NOTICE_NONE, win_lex_notice_check(&n, doc2));

    brd_doc_close(doc);
    brd_file_close(file);
    brd_doc_close(doc2);
    brd_file_close(file2);
}

UTEST_F(NoticeFixture, size_cap_once_per_document)
{
    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "let a = 1;\n", &file, false);
    ASSERT_TRUE(doc != NULL);
    brd_lex_debug_set_doc_max(8);
    EXPECT_EQ(BRD_LEX_ATTACH_TOO_LARGE, brd_lex_attach_ex(doc, BRD_LANG_JS));

    WinLexNotice n = { 0, 0 };
    EXPECT_EQ(WIN_LEX_NOTICE_TOO_LARGE, win_lex_notice_check(&n, doc));
    EXPECT_EQ(WIN_LEX_NOTICE_NONE, win_lex_notice_check(&n, doc));
    ASSERT_TRUE(win_lex_notice_text(WIN_LEX_NOTICE_TOO_LARGE) != NULL);
    EXPECT_EQ(NULL, win_lex_notice_text(WIN_LEX_NOTICE_NONE));

    brd_doc_close(doc);
    brd_file_close(file);
}

/* A transient line-buffer failure recovers on the next edit; a later real
 * limit must still produce its toast. */
UTEST_F(NoticeFixture, scan_limit_notice_reappears_after_recovery)
{
    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "let a = \"x\";\n", &file,
                           true);
    ASSERT_TRUE(doc != NULL);
    brd_lex_debug_fail_a_buf(true);
    (void)brd_lex_scan_to(doc, -1, UINT32_MAX);
    brd_lex_debug_fail_a_buf(false);
    ASSERT_TRUE(brd_lex_scan_failed(doc));

    WinLexNotice n = { 0, 0 };
    EXPECT_EQ(WIN_LEX_NOTICE_SCAN_LIMIT, win_lex_notice_check(&n, doc));
    EXPECT_EQ(WIN_LEX_NOTICE_NONE, win_lex_notice_check(&n, doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_cp(doc, 0, 0, 'x', &ei, &nr, &nc));
    ASSERT_FALSE(brd_lex_scan_failed(doc));
    EXPECT_EQ(WIN_LEX_NOTICE_NONE, win_lex_notice_check(&n, doc));

    brd_lex_debug_set_cap_limit(doc, 1);
    (void)brd_lex_scan_to(doc, -1, UINT32_MAX);
    ASSERT_TRUE(brd_lex_scan_failed(doc));
    EXPECT_EQ(WIN_LEX_NOTICE_SCAN_LIMIT, win_lex_notice_check(&n, doc));
    EXPECT_EQ(WIN_LEX_NOTICE_NONE, win_lex_notice_check(&n, doc));

    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST_MAIN();
