/*
 * tests/test_panes_win32.c — startup pane promotion policy.
 */

#include <windows.h>
#include "utest.h"
#include "platform/win32/win_panes.h"

UTEST(Panes, BothPresent)
{
    HWND panes[2] = { (HWND)(INT_PTR)1, (HWND)(INT_PTR)2 };
    ASSERT_EQ(WIN_PANES_OK, (int)win_panes_resolve(panes));
    ASSERT_EQ((HWND)(INT_PTR)1, panes[0]);
    ASSERT_EQ((HWND)(INT_PTR)2, panes[1]);
}

UTEST(Panes, MissingPrimaryPromotesSibling)
{
    HWND panes[2] = { NULL, (HWND)(INT_PTR)2 };
    ASSERT_EQ(WIN_PANES_PROMOTED, (int)win_panes_resolve(panes));
    ASSERT_EQ((HWND)(INT_PTR)2, panes[0]);
    ASSERT_TRUE(panes[1] == NULL);
}

UTEST(Panes, BothMissingIsFatal)
{
    HWND panes[2] = { NULL, NULL };
    ASSERT_EQ(WIN_PANES_NONE, (int)win_panes_resolve(panes));
    ASSERT_TRUE(panes[0] == NULL && panes[1] == NULL);
}

UTEST(Panes, NullArrayIsFatal)
{
    ASSERT_EQ(WIN_PANES_NONE, (int)win_panes_resolve(NULL));
}

UTEST_MAIN()
