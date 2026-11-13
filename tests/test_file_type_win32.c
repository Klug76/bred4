#include "platform/win32/win_file_type.h"
#include "utest.h"
#include <wchar.h>

UTEST(FileType, Utf8Types)
{
    static const WCHAR *const paths[] = {
        L"C:\\notes\\README.MD", L"data.json", L"config.yml", L"config.yaml",
    };
    for (size_t i = 0; i < sizeof paths / sizeof *paths; i++) {
        const WinFileType *t = win_file_type(paths[i]);
        ASSERT_EQ(BRD_ENC_UTF8, t->encoding);
        ASSERT_TRUE(wcscmp(t->encoding_name, L"UTF-8") == 0);
        ASSERT_EQ(WIN_TYPE_BOM_UNUSUAL, t->bom);
        ASSERT_EQ(BRD_HINT_UTF8, win_file_type_hint(paths[i]));
    }
}

UTEST(FileType, ModernPowerShellAndReg)
{
    static const WCHAR *const paths[] = {
        L"build.ps1", L"module.psm1", L"module.psd1", L"tweak.reg",
        L"build.cmake",
    };
    for (size_t i = 0; i < sizeof paths / sizeof *paths; i++) {
        const WinFileType *t = win_file_type(paths[i]);
        ASSERT_EQ(BRD_ENC_UTF8, t->encoding);
        ASSERT_EQ(WIN_TYPE_BOM_ANY, t->bom);
        ASSERT_EQ(BRD_HINT_UTF8, win_file_type_hint(paths[i]));
    }
}

UTEST(FileType, OemTypes)
{
    static const WCHAR *const paths[] = { L"deploy.BAT", L"build.Cmd" };
    for (size_t i = 0; i < sizeof paths / sizeof *paths; i++) {
        const WinFileType *t = win_file_type(paths[i]);
        ASSERT_EQ(BRD_ENC_CP866, t->encoding);
        ASSERT_TRUE(wcscmp(t->encoding_name, L"OEM-866") == 0);
        ASSERT_EQ(WIN_TYPE_BOM_ANY, t->bom);
        ASSERT_EQ(BRD_HINT_CP866, win_file_type_hint(paths[i]));
    }
}

UTEST(FileType, UnknownAndEdgePaths)
{
    const WinFileType *t = win_file_type(L"notes.txt");
    ASSERT_TRUE(t->encoding_name == NULL);
    ASSERT_EQ(BRD_ENC_AUTO, t->encoding);
    ASSERT_EQ(BRD_HINT_NONE, win_file_type_hint(L"notes.txt"));

    ASSERT_TRUE(win_file_type(NULL)->encoding_name == NULL);
    ASSERT_EQ(BRD_HINT_NONE, win_file_type_hint(L"C:\\no_extension"));
    ASSERT_EQ(BRD_HINT_NONE, win_file_type_hint(L"C:\\dir.with.dot\\file"));
    ASSERT_EQ(BRD_HINT_NONE, win_file_type_hint(L"trailing."));
}

UTEST_MAIN()
