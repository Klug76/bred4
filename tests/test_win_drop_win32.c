/*
 * tests/test_win_drop_win32.c — drop-list decisions (win_drop_policy).
 *
 * Pure logic: normalized paths in, mode/mask out. No windows, no log,
 * no user settings.
 */

#include "platform/win32/win_drop_policy.h"
#include "utest.h"
#include <wchar.h>

static WinDropItem item(const WCHAR *path, bool dir)
{
    WinDropItem it;
    it.path = path;
    it.is_dir = dir;
    return it;
}

UTEST(DropPolicy, PathEq)
{
    ASSERT_TRUE(win_drop_path_eq(L"C:\\a.txt", L"c:\\A.TXT"));
    ASSERT_TRUE(!win_drop_path_eq(L"C:\\a.txt", L"C:\\b.txt"));
    ASSERT_TRUE(!win_drop_path_eq(NULL, L"x"));
    ASSERT_TRUE(!win_drop_path_eq(L"x", NULL));
}

UTEST(DropPolicy, DedupeKeepsFirst)
{
    WinDropItem items[] = {
        item(L"C:\\a.txt", false),
        item(L"c:\\A.TXT", false),
        item(L"", false),
        item(L"C:\\b.txt", false),
        item(L"C:\\b.txt", false),
    };
    ASSERT_EQ(2, win_drop_dedupe(items, 5));
    ASSERT_EQ(L'C', items[0].path[0]);
    ASSERT_EQ(0, wcscmp(items[0].path, L"C:\\a.txt"));
    ASSERT_EQ(0, wcscmp(items[1].path, L"C:\\b.txt"));
    ASSERT_EQ(0, win_drop_dedupe(NULL, 0));
    ASSERT_EQ(0, win_drop_dedupe(items, 0));
}

UTEST(DropPolicy, CountAndThresholds)
{
    WinDropItem one[] = { item(L"C:\\a", false) };
    WinDropItem three[] = { item(L"C:\\a", false), item(L"C:\\b", false),
                            item(L"C:\\c", false) };
    WinDropItem four[] = { item(L"C:\\a", false), item(L"C:\\b", false),
                           item(L"C:\\c", false), item(L"C:\\d", false) };
    WinDropItem dirs[] = { item(L"C:\\d1", true), item(L"C:\\d2", true) };
    WinDropItem mixed[] = { item(L"C:\\d1", true), item(L"C:\\a", false),
                            item(L"C:\\d2", true), item(L"C:\\b", false),
                            item(L"C:\\c", false), item(L"C:\\d", false) };

    ASSERT_EQ(1, win_drop_decide(one, 1).files);
    ASSERT_TRUE(win_drop_decide(one, 1).mode == WIN_DROP_MODE_DIRECT);
    ASSERT_TRUE(win_drop_decide(three, 3).mode == WIN_DROP_MODE_DIRECT);
    ASSERT_TRUE(win_drop_decide(four, 4).mode == WIN_DROP_MODE_DIALOG);
    ASSERT_TRUE(win_drop_decide(dirs, 2).mode == WIN_DROP_MODE_NONE);
    ASSERT_EQ(0, win_drop_decide(dirs, 2).files);
    ASSERT_EQ(4, win_drop_decide(mixed, 6).files);
    ASSERT_TRUE(win_drop_decide(mixed, 6).mode == WIN_DROP_MODE_DIALOG);
    ASSERT_TRUE(win_drop_decide(NULL, 0).mode == WIN_DROP_MODE_NONE);
    ASSERT_EQ(0, win_drop_file_count(NULL, 0));
}

UTEST(DropPolicy, DefaultMaskCapsAt32)
{
    WinDropItem items[41];
    WCHAR paths[41][8];
    bool checked[41];
    for (int i = 0; i < 41; i++) {
        swprintf(paths[i], 8, L"C:\\%02d", i);
        items[i] = item(paths[i], i % 10 == 0);
    }

    win_drop_default_checked(items, 41, checked);

    int on = 0;
    int folders_on = 0;
    for (int i = 0; i < 41; i++) {
        if (checked[i]) on++;
        if (items[i].is_dir && checked[i]) folders_on++;
    }
    ASSERT_EQ(32, on);
    ASSERT_EQ(0, folders_on);
    ASSERT_TRUE(checked[0] == false);
    ASSERT_TRUE(checked[1] == true);
    ASSERT_TRUE(checked[36] == false);
}

UTEST(DropPolicy, FirstCheckedSkipsFolders)
{
    bool mask[] = { false, false, true, true };
    WinDropItem items[] = { item(L"C:\\d", true), item(L"C:\\a", false),
                            item(L"C:\\b", false), item(L"C:\\c", false) };
    ASSERT_EQ(2, win_drop_first_checked(items, 4, mask));

    bool dirs_only[] = { true, true };
    WinDropItem dir_items[] = { item(L"C:\\d1", true),
                                item(L"C:\\d2", true) };
    ASSERT_EQ(-1, win_drop_first_checked(dir_items, 2, dirs_only));
    ASSERT_EQ(-1, win_drop_first_checked(NULL, 0, mask));
}

UTEST(DropPolicy, SkipNotice)
{
    WCHAR text[96];
    win_drop_skip_notice(0, text, ARRAYSIZE(text));
    ASSERT_EQ(0, (int)text[0]);
    win_drop_skip_notice(1, text, ARRAYSIZE(text));
    ASSERT_TRUE(wcsstr(text, L"1 path") != NULL);
    win_drop_skip_notice(3, text, ARRAYSIZE(text));
    ASSERT_TRUE(wcsstr(text, L"3 paths") != NULL);
}

UTEST_MAIN();
