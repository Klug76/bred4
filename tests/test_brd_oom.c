#include "utest.h"

#include "core/brd_oom.h"

static int         g_hook_calls;
static const char *g_hook_source;

static void test_hook(const char *source, const char *site,
                      size_t bytes, const char *detail)
{
    (void)site;
    (void)bytes;
    (void)detail;
    g_hook_calls++;
    g_hook_source = source;
}

UTEST(BrdOom, KindsAndMarkIsolation)
{
    uint64_t mark = brd_oom_mark();
    brd_oom_report("flo", "test.flo", 1, NULL);
    ASSERT_EQ(BRD_OOM_KIND_MEMORY, brd_oom_unrecovered_since(mark));
    ASSERT_EQ(BRD_OOM_KIND_NONE, brd_oom_unrecovered_since(brd_oom_mark()));

    mark = brd_oom_mark();
    brd_oom_report("pressure", "test.pressure", 1, NULL);
    ASSERT_EQ(BRD_OOM_KIND_MEMORY, brd_oom_unrecovered_since(mark));

    mark = brd_oom_mark();
    brd_oom_report("calloc", "test.calloc", 1, NULL);
    ASSERT_EQ(BRD_OOM_KIND_MEMORY, brd_oom_unrecovered_since(mark));

    mark = brd_oom_mark();
    brd_oom_report("limit", "test.limit", 0, NULL);
    ASSERT_EQ(BRD_OOM_KIND_DOC_LIMIT, brd_oom_unrecovered_since(mark));

    mark = brd_oom_mark();
    brd_oom_report("history", "test.history", 1, NULL);
    ASSERT_EQ(BRD_OOM_KIND_HISTORY, brd_oom_unrecovered_since(mark));

    mark = brd_oom_mark();
    brd_oom_report("api", "test.api", 0, NULL);
    ASSERT_EQ(BRD_OOM_KIND_NONE, brd_oom_unrecovered_since(mark));

    mark = brd_oom_mark();
    brd_oom_report("something-new", "test.unknown", 0, NULL);
    ASSERT_EQ(BRD_OOM_KIND_NONE, brd_oom_unrecovered_since(mark));
}

UTEST(BrdOom, RecoverClears)
{
    uint64_t mark = brd_oom_mark();
    brd_oom_report("malloc", "test.recover", 4, NULL);
    brd_oom_recover_since(mark);
    ASSERT_EQ(BRD_OOM_KIND_NONE, brd_oom_unrecovered_since(mark));
}

UTEST(BrdOom, RecoverOnlyAfterItsMark)
{
    uint64_t outer = brd_oom_mark();
    brd_oom_report("limit", "test.outer", 0, NULL);

    uint64_t inner = brd_oom_mark();
    brd_oom_report("malloc", "test.inner", 1, NULL);
    brd_oom_recover_since(inner);

    ASSERT_EQ(BRD_OOM_KIND_DOC_LIMIT, brd_oom_unrecovered_since(outer));
}

UTEST(BrdOom, HookStillCalled)
{
    g_hook_calls = 0;
    g_hook_source = NULL;
    brd_oom_set_hook(test_hook);
    brd_oom_report("flo", "test.hook", 1, NULL);
    brd_oom_set_hook(NULL);
    ASSERT_EQ(1, g_hook_calls);
    ASSERT_STREQ("flo", g_hook_source);
}

UTEST(BrdOom, EarliestUnrecoveredSurvivesEviction)
{
    /* A report storm of recovered failures must not hide the one
     * unrecovered failure the UI has to explain. The fresh mark makes the
     * reports of the tests above irrelevant (their seq is <= mark). */
    uint64_t mark = brd_oom_mark();
    brd_oom_report("history", "test.first", 1, NULL);
    for (int i = 0; i < 10; i++)
        brd_oom_report("limit", "test.flood", 0, NULL);
    brd_oom_recover_since(mark + 1);

    ASSERT_EQ(BRD_OOM_KIND_HISTORY, brd_oom_unrecovered_since(mark));
    brd_oom_recover_since(mark);
    ASSERT_EQ(BRD_OOM_KIND_NONE, brd_oom_unrecovered_since(mark));
}

UTEST_MAIN()
