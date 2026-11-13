#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_prefs_win32.c — settings.ini ownership and merge.
 */

#include <windows.h>
#include "utest.h"
#include "platform/win32/win_prefs.h"
#include "platform/win32/win_split.h"
#include "platform/win32/win_state_file.h"
#include "platform/win32/win_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifdef _DEBUG
#include <crtdbg.h>
static void quiet_crt(void)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX
                 | SEM_NOOPENFILEERRORBOX);
    for (int kind = _CRT_WARN; kind <= _CRT_ASSERT; kind++) {
        _CrtSetReportMode(kind, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR);
    }
}
#endif

struct PrefsFixture {
    WCHAR dir[MAX_PATH];
};

static bool write_text_file(const WCHAR *path, const char *text)
{
    DWORD len = (DWORD)strlen(text);
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = WriteFile(h, text, len, &written, NULL) != FALSE
           && written == len;
    CloseHandle(h);
    return ok;
}

static void remove_tree(const WCHAR *dir)
{
    WCHAR pattern[MAX_PATH];
    if (swprintf(pattern, MAX_PATH, L"%ls\\*", dir) > 0) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pattern, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0
                    || wcscmp(fd.cFileName, L"..") == 0)
                    continue;
                WCHAR path[MAX_PATH];
                if (swprintf(path, MAX_PATH, L"%ls\\%ls", dir,
                             fd.cFileName) > 0)
                    DeleteFileW(path);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    RemoveDirectoryW(dir);
}

UTEST_F_SETUP(PrefsFixture)
{
    WCHAR tmp[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    ASSERT_TRUE(n > 0 && n < MAX_PATH);

    static unsigned seq;
    int k = swprintf(utest_fixture->dir, MAX_PATH, L"%lsbred4_prefs_%lu_%u",
                     tmp, (unsigned long)GetCurrentProcessId(), ++seq);
    ASSERT_TRUE(k > 0 && k < MAX_PATH);
    if (!CreateDirectoryW(utest_fixture->dir, NULL))
        ASSERT_EQ((DWORD)ERROR_ALREADY_EXISTS, GetLastError());
    ASSERT_TRUE(SetEnvironmentVariableW(BRED4_SETTINGS_DIR_ENV,
                                        utest_fixture->dir));
}

UTEST_F_TEARDOWN(PrefsFixture)
{
    (void)utest_result;
    SetEnvironmentVariableW(BRED4_SETTINGS_DIR_ENV, NULL);
    remove_tree(utest_fixture->dir);
}

static void prefs_file(const WCHAR *dir, WCHAR out[MAX_PATH])
{
    swprintf(out, MAX_PATH, L"%ls\\settings.ini", dir);
}

UTEST_F(PrefsFixture, MissingFileIsDefaults)
{
    ASSERT_FALSE(win_prefs_load());
    const WinSettings *s = win_prefs_get();
    ASSERT_EQ(WIN_RELOAD_AUTO, (int)s->reload_on_activate);
    ASSERT_TRUE(s->show_line_numbers);
    ASSERT_EQ(WIN_SPLIT_PERMILLE_DEFAULT, s->split_permille);
    ASSERT_EQ(WIN_FONT_PT_DEFAULT, s->font_pt);
    ASSERT_FALSE(s->find_avoid_occlusion);

    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES);
}

UTEST_F(PrefsFixture, RoundTrip)
{
    ASSERT_FALSE(win_prefs_load());
    WinSettings v = {
        .reload_on_activate = WIN_RELOAD_TOAST,
        .syntax_highlight = true,
        .show_line_numbers = false,
        .split_permille = 375,
        .font_pt = 18,
        .find_avoid_occlusion = true,
    };
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_EQ(WIN_RELOAD_TOAST, (int)win_prefs_get()->reload_on_activate);
    ASSERT_FALSE(win_prefs_get()->show_line_numbers);
    ASSERT_EQ(375, win_prefs_get()->split_permille);
    ASSERT_EQ(18, win_prefs_get()->font_pt);
    ASSERT_TRUE(win_prefs_get()->find_avoid_occlusion);

    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_RELOAD_TOAST, (int)win_prefs_get()->reload_on_activate);
    ASSERT_FALSE(win_prefs_get()->show_line_numbers);
    ASSERT_EQ(375, win_prefs_get()->split_permille);
    ASSERT_EQ(18, win_prefs_get()->font_pt);
    ASSERT_TRUE(win_prefs_get()->find_avoid_occlusion);

    WCHAR glob[MAX_PATH];
    ASSERT_TRUE(swprintf(glob, MAX_PATH, L"%ls\\settings.ini.*.tmp",
                         utest_fixture->dir) > 0);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(glob, &fd);
    ASSERT_TRUE(h == INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE) FindClose(h);
}

UTEST_F(PrefsFixture, V5FileIsRejected)
{
    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file,
        "version=5\n[settings]\nreload_on_activate=0\n"
        "show_line_numbers=0\n"));
    ASSERT_FALSE(win_prefs_load());
    ASSERT_EQ(WIN_RELOAD_AUTO, (int)win_prefs_get()->reload_on_activate);
    ASSERT_TRUE(win_prefs_get()->show_line_numbers);
    ASSERT_EQ(WIN_SPLIT_PERMILLE_DEFAULT,
              win_prefs_get()->split_permille);

    WinSettings v = {
        .reload_on_activate = WIN_RELOAD_ASK,
        .syntax_highlight = true,
        .show_line_numbers = false,
        .split_permille = 375,
    };
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_RELOAD_ASK, (int)win_prefs_get()->reload_on_activate);
    ASSERT_FALSE(win_prefs_get()->show_line_numbers);
    ASSERT_EQ(375, win_prefs_get()->split_permille);
}

UTEST_F(PrefsFixture, StaleMemoryPreservesAnotherInstanceField)
{
    ASSERT_FALSE(win_prefs_load());
    WinSettings a = {
        .reload_on_activate = WIN_RELOAD_TOAST,
        .syntax_highlight = true,
        .show_line_numbers = false,
        .split_permille = WIN_SPLIT_PERMILLE_DEFAULT,
    };
    ASSERT_TRUE(win_prefs_set(&a));

    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file,
        "version=1\n[settings]\nreload_on_activate=1\n"
        "show_line_numbers=0\nsplit_permille=250\n"
        "find_avoid_occlusion=1\n"));

    WinSettings b = {
        .reload_on_activate = WIN_RELOAD_TOAST,
        .syntax_highlight = true,
        .show_line_numbers = true,
        .split_permille = WIN_SPLIT_PERMILLE_DEFAULT,
    };
    ASSERT_TRUE(win_prefs_set(&b));
    ASSERT_EQ(WIN_RELOAD_ASK, (int)win_prefs_get()->reload_on_activate);
    ASSERT_TRUE(win_prefs_get()->show_line_numbers);
    ASSERT_EQ(250, win_prefs_get()->split_permille);
    ASSERT_TRUE(win_prefs_get()->find_avoid_occlusion);

    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_RELOAD_ASK, (int)win_prefs_get()->reload_on_activate);
    ASSERT_TRUE(win_prefs_get()->show_line_numbers);
    ASSERT_EQ(250, win_prefs_get()->split_permille);
    ASSERT_TRUE(win_prefs_get()->find_avoid_occlusion);
}

UTEST_F(PrefsFixture, HighlightPolicy)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    WinSettings s = *win_prefs_get();
    ASSERT_TRUE(s.syntax_highlight);
    ASSERT_EQ(0, win_prefs_highlight_for_path(&s, "a.ini", NULL));
    ASSERT_EQ(0, win_prefs_highlight_for_path(&s, "noext", NULL));

    ASSERT_TRUE(win_prefs_set_type(&s, "INI", WIN_HL_ON, BRD_LANG_JSON));
    int lang = 0;
    ASSERT_EQ(1, win_prefs_highlight_for_path(&s, "a.ini", &lang));
    ASSERT_EQ(BRD_LANG_JSON, lang);

    ASSERT_TRUE(win_prefs_set_type(&s, "txt", WIN_HL_OFF, -1));
    ASSERT_EQ(2, win_prefs_highlight_for_path(&s, "a.txt", NULL));

    ASSERT_TRUE(win_prefs_set_type(&s, "md", WIN_HL_AUTO, -1));
    ASSERT_EQ(0, win_prefs_highlight_for_path(&s, "a.md", NULL));

    s.syntax_highlight = false;
    /* An explicit per-type On wins over the global switch; Auto falls
     * back to it and turns highlighting off. */
    ASSERT_EQ(1, win_prefs_highlight_for_path(&s, "a.ini", &lang));
    ASSERT_EQ(BRD_LANG_JSON, lang);
    ASSERT_EQ(2, win_prefs_highlight_for_path(&s, "a.md", NULL));
    ASSERT_EQ(2, win_prefs_highlight_for_path(&s, "other.zzz", NULL));
}

UTEST_F(PrefsFixture, HighlightRoundTrip)
{
    ASSERT_FALSE(win_prefs_load());
    WinSettings v = {
        .reload_on_activate = WIN_RELOAD_AUTO,
        .show_line_numbers = true,
        .highlight_brackets = true,
        .syntax_highlight = false,
        .split_permille = WIN_SPLIT_PERMILLE_DEFAULT,
    };
    ASSERT_TRUE(win_prefs_set_type(&v, "json", WIN_HL_ON, BRD_LANG_JSON));
    ASSERT_TRUE(win_prefs_set_type(&v, "txt", WIN_HL_OFF, -1));
    ASSERT_TRUE(win_prefs_set(&v));

    ASSERT_TRUE(win_prefs_load());
    const WinSettings *r = win_prefs_get();
    ASSERT_FALSE(r->syntax_highlight);
    ASSERT_EQ(2, (int)r->type_count);
    const WinTypeSyntax *t = win_prefs_type(r, "JSON");
    ASSERT_TRUE(t != NULL);
    ASSERT_EQ(WIN_HL_ON, (int)t->mode);
    ASSERT_EQ(BRD_LANG_JSON, (int)t->lang);
    t = win_prefs_type(r, "txt");
    ASSERT_TRUE(t != NULL);
    ASSERT_EQ(WIN_HL_OFF, (int)t->mode);

    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    HANDLE h = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_TRUE(h != INVALID_HANDLE_VALUE);
    char buf[4096];
    DWORD got = 0;
    ASSERT_TRUE(ReadFile(h, buf, (DWORD)sizeof buf - 1, &got, NULL) != FALSE);
    buf[got] = 0;
    CloseHandle(h);
    ASSERT_TRUE(strstr(buf, "[highlight]\n") != NULL);
    ASSERT_TRUE(strstr(buf, "type.json=on:json") != NULL);
    ASSERT_TRUE(strstr(buf, "type.txt=off") != NULL);
}

UTEST_F(PrefsFixture, DiagDefaults)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    const WinSettings *s = win_prefs_get();
    ASSERT_TRUE(win_prefs_diag_for_path(s, "a.json"));
    ASSERT_TRUE(win_prefs_diag_tip_for_path(s, "a.json"));
    ASSERT_TRUE(win_prefs_diag_for_path(s, "noext"));
}

UTEST_F(PrefsFixture, DiagPerTypeRoundTrip)
{
    ASSERT_FALSE(win_prefs_load());
    WinSettings v = *win_prefs_get();
    ASSERT_TRUE(win_prefs_set_diag(&v, "json", WIN_DIAG_OFF));
    ASSERT_TRUE(win_prefs_set_diag_tip(&v, "json", WIN_DIAG_OFF));
    ASSERT_TRUE(win_prefs_set_diag(&v, "txt", WIN_DIAG_ON));
    ASSERT_FALSE(win_prefs_diag_for_path(&v, "a.json"));
    ASSERT_FALSE(win_prefs_diag_tip_for_path(&v, "a.json"));
    ASSERT_TRUE(win_prefs_diag_for_path(&v, "a.txt"));
    ASSERT_TRUE(win_prefs_diag_for_path(&v, "a.md"));

    ASSERT_FALSE(win_prefs_equal(win_prefs_get(), &v));
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_TRUE(win_prefs_load());
    const WinSettings *r = win_prefs_get();
    ASSERT_FALSE(win_prefs_diag_for_path(r, "a.JSON"));
    ASSERT_FALSE(win_prefs_diag_tip_for_path(r, "a.json"));
    ASSERT_TRUE(win_prefs_diag_for_path(r, "a.txt"));
    ASSERT_TRUE(win_prefs_diag_tip_for_path(r, "a.txt"));
    ASSERT_TRUE(win_prefs_diag_for_path(r, "a.md"));

    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    HANDLE h = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_TRUE(h != INVALID_HANDLE_VALUE);
    char buf[4096];
    DWORD got = 0;
    ASSERT_TRUE(ReadFile(h, buf, (DWORD)sizeof buf - 1, &got, NULL) != FALSE);
    buf[got] = 0;
    CloseHandle(h);
    ASSERT_TRUE(strstr(buf, "[diagnostics]\n") != NULL);
    ASSERT_TRUE(strstr(buf, "type.json=off") != NULL);
    ASSERT_TRUE(strstr(buf, "tooltip.json=off") != NULL);
    ASSERT_TRUE(strstr(buf, "type.txt=on") != NULL);
}

UTEST_F(PrefsFixture, DiagSurvivesTypeChange)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    WinSettings v = *win_prefs_get();
    ASSERT_TRUE(win_prefs_set_diag(&v, "json", WIN_DIAG_OFF));
    ASSERT_TRUE(win_prefs_set_type(&v, "json", WIN_HL_ON, BRD_LANG_JSON));
    const WinTypeSyntax *t = win_prefs_type(&v, "json");
    ASSERT_TRUE(t != NULL);
    ASSERT_EQ(WIN_DIAG_OFF, (int)t->diag);
    ASSERT_EQ(WIN_DIAG_DEFAULT, (int)t->diag_tip);

    WinSettings same = v;
    ASSERT_TRUE(win_prefs_equal(&v, &same));
    ASSERT_TRUE(win_prefs_set_diag_tip(&same, "json", WIN_DIAG_OFF));
    ASSERT_FALSE(win_prefs_equal(&v, &same));
}

UTEST_F(PrefsFixture, ThemeRoundTrip)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    ASSERT_FALSE(win_prefs_get()->dark_theme);

    WinSettings v = {
        .reload_on_activate = WIN_RELOAD_AUTO,
        .show_line_numbers = true,
        .highlight_brackets = true,
        .syntax_highlight = true,
        .dark_theme = true,
        .split_permille = WIN_SPLIT_PERMILLE_DEFAULT,
    };
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_TRUE(win_prefs_get()->dark_theme);

    ASSERT_TRUE(win_prefs_load());
    ASSERT_TRUE(win_prefs_get()->dark_theme);
}

UTEST_F(PrefsFixture, CorruptFileSelfHeals)
{
    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file, "not a settings file\n"));
    ASSERT_FALSE(win_prefs_load());
    ASSERT_EQ(WIN_RELOAD_AUTO, (int)win_prefs_get()->reload_on_activate);
    ASSERT_TRUE(win_prefs_get()->show_line_numbers);
    ASSERT_EQ(WIN_SPLIT_PERMILLE_DEFAULT,
              win_prefs_get()->split_permille);

    WinSettings v = {
        .reload_on_activate = WIN_RELOAD_ASK,
        .syntax_highlight = true,
        .show_line_numbers = false,
        .split_permille = 375,
    };
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_RELOAD_ASK, (int)win_prefs_get()->reload_on_activate);
    ASSERT_EQ(375, win_prefs_get()->split_permille);
}

UTEST_F(PrefsFixture, InvalidSplitFallsBackToDefault)
{
    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file,
        "version=1\n[settings]\nreload_on_activate=2\n"
        "show_line_numbers=1\nsplit_permille=1001\n"));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_SPLIT_PERMILLE_DEFAULT,
              win_prefs_get()->split_permille);

    WinSettings v = *win_prefs_get();
    v.split_permille = WIN_SPLIT_PERMILLE_MAX;
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_SPLIT_PERMILLE_MAX, win_prefs_get()->split_permille);
}

UTEST_F(PrefsFixture, InvalidFontFallsBackToDefault)
{
    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file,
        "version=1\n[settings]\nfont_pt=999\n"));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_FONT_PT_DEFAULT, win_prefs_get()->font_pt);

    WinSettings v = *win_prefs_get();
    v.font_pt = 18;
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(18, win_prefs_get()->font_pt);
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
#ifdef _DEBUG
    quiet_crt();
#endif
    win_log_init();
    setvbuf(stdout, NULL, _IONBF, 0);
    int rc = utest_main(argc, argv);
    win_log_shutdown();
    return rc;
}
