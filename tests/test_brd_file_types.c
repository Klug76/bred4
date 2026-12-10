/*
 * tests/test_brd_file_types.c — the generated extension -> encoding/BOM
 * table shared by the Windows, macOS and TTY frontends.
 */

#include "utest.h"
#include "core/brd_detect.h"
#include "core/brd_file.h"
#include "core/brd_file_types.h"
#include <stddef.h>
#include <string.h>

static void expect(int *utest_result, const char *path, BrdEncoding enc,
                   BrdBomPolicy bom, BrdEncHint hint)
{
    const BrdFileType *t = brd_file_type_for_path(path);
    ASSERT_EQ(enc, t->encoding);
    ASSERT_EQ(bom, t->bom);
    ASSERT_EQ(hint, brd_file_hint_for_path(path));
}

UTEST(FileTypes, Utf8BomUnusual)
{
    static const char *const paths[] = {
        "README.md", "C:\\notes\\README.MD", "/tmp/data.json",
        "config.YML", "a/b/settings.yaml",
    };
    for (size_t i = 0; i < sizeof paths / sizeof *paths; i++)
        expect(utest_result, paths[i], BRD_ENC_UTF8, BRD_BOM_UNUSUAL,
               BRD_HINT_UTF8);
}

UTEST(FileTypes, ModernUtf8)
{
    static const char *const paths[] = {
        "build.ps1", "module.psm1", "module.psd1", "tweak.reg",
        "CMakeLists.cmake",
    };
    for (size_t i = 0; i < sizeof paths / sizeof *paths; i++)
        expect(utest_result, paths[i], BRD_ENC_UTF8, BRD_BOM_ANY,
               BRD_HINT_UTF8);
}

UTEST(FileTypes, OemTypes)
{
    static const char *const paths[] = {
        "deploy.BAT", "build.Cmd", "C:\\tools\\run.bat",
    };
    for (size_t i = 0; i < sizeof paths / sizeof *paths; i++)
        expect(utest_result, paths[i], BRD_ENC_CP866, BRD_BOM_ANY,
               BRD_HINT_CP866);
}

UTEST(FileTypes, UnknownAndEdges)
{
    static const char *const paths[] = {
        "notes.txt", "no_extension", "trailing.", ".hidden",
        "C:\\dir.with.dot\\file", "/a.b/file", "x.ps1x", "",
    };
    for (size_t i = 0; i < sizeof paths / sizeof *paths; i++)
        expect(utest_result, paths[i], BRD_ENC_AUTO, BRD_BOM_ANY,
               BRD_HINT_NONE);
    expect(utest_result, NULL, BRD_ENC_AUTO, BRD_BOM_ANY, BRD_HINT_NONE);
    ASSERT_EQ(BRD_ENC_AUTO, brd_file_type_for_ext(NULL)->encoding);
    ASSERT_EQ(BRD_ENC_AUTO, brd_file_type_for_ext("md")->encoding);
}

UTEST(FileTypes, HintDrivesDetectorTieBreak)
{
    ASSERT_EQ(BRD_ENC_CP866,
              brd_detect_no_bom(NULL, 0, brd_file_hint_for_path("x.bat")));
    ASSERT_EQ(BRD_ENC_UTF8,
              brd_detect_no_bom(NULL, 0, brd_file_hint_for_path("x.ps1")));
    ASSERT_EQ(BRD_ENC_UTF8,
              brd_detect_no_bom(NULL, 0, brd_file_hint_for_path("x.md")));
    ASSERT_EQ(BRD_ENC_UTF8,
              brd_detect_no_bom(NULL, 0, brd_file_hint_for_path("x.txt")));
}

UTEST_MAIN()
