#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_prefs_win32.c — settings.ini ownership and merge.
 */

#include <windows.h>
#include "utest.h"
#include "platform/win32/win_prefs.h"
#include "platform/win32/win_dlg_settings.h"
#include "platform/win32/win_dlg_settings_flow.h"
#include "platform/win32/win_split.h"
#include "dlg_ids.h"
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
                             fd.cFileName) > 0) {
                    if (!DeleteFileW(path))
                        RemoveDirectoryW(path);
                }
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

UTEST_F(PrefsFixture, IndentRoundTripAndResolution)
{
    ASSERT_FALSE(win_prefs_load());
    WinSettings v = *win_prefs_get();
    ASSERT_TRUE(win_prefs_set_indent_syntax(&v, "py", "python", 8,
                                            BRD_INDENT_SPACES, 0));
    ASSERT_TRUE(win_prefs_set_indent_syntax(&v, "js", "js", 4,
                                            BRD_INDENT_TABS, -1));
    ASSERT_TRUE(win_prefs_set_indent_syntax(&v, "md", "md", 0,
                                            BRD_INDENT_AUTO, -1));
    ASSERT_TRUE(win_prefs_set_indent_syntax(&v, "txt", "", 2, -1, -1));
    ASSERT_TRUE(win_prefs_set(&v));

    ASSERT_TRUE(win_prefs_load());
    const WinSettings *r = win_prefs_get();
    const WinTypeSyntax *t = win_prefs_type_for(r, "py", "python");
    ASSERT_TRUE(t != NULL);
    ASSERT_EQ(8, (int)t->tab_size);
    ASSERT_EQ(BRD_INDENT_SPACES, (int)t->indent_mode);
    ASSERT_EQ(0, (int)t->vspace);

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
    ASSERT_TRUE(strstr(buf, "[indent]\n") != NULL);
    ASSERT_TRUE(strstr(buf, "tab.py@python=8") != NULL);
    ASSERT_TRUE(strstr(buf, "indent.py@python=spaces") != NULL);
    ASSERT_TRUE(strstr(buf, "indent.js@js=tabs") != NULL);
    ASSERT_TRUE(strstr(buf, "indent.md@md=auto") != NULL);
    ASSERT_TRUE(strstr(buf, "vspace.py@python=off") != NULL);
    ASSERT_TRUE(strstr(buf, "tab.txt=2") != NULL);
    ASSERT_TRUE(strstr(buf, "indent.txt=") == NULL);
    ASSERT_TRUE(strstr(buf, "vspace.txt=") == NULL);

    BrdIndentPrefs p;
    win_prefs_indent_for_path_ex(r, "a.py", "python", &p);
    ASSERT_EQ(8, p.tab_size);
    ASSERT_EQ(BRD_INDENT_SPACES, (int)p.mode);
    ASSERT_FALSE(p.vspace);

    win_prefs_indent_for_path_ex(r, "a.txt", "none", &p);
    ASSERT_EQ(2, p.tab_size);          /* wildcard override */
    ASSERT_EQ(BRD_INDENT_AUTO, (int)p.mode);
    ASSERT_FALSE(p.vspace);

    win_prefs_indent_for_path_ex(r, "a.cpp", "cpp", &p);
    ASSERT_EQ(4, p.tab_size);          /* language default */
    ASSERT_EQ(BRD_INDENT_AUTO, (int)p.mode);
    ASSERT_TRUE(p.vspace);

    win_prefs_indent_for_path_ex(r, "a.js", "js", &p);
    ASSERT_EQ(BRD_INDENT_TABS, (int)p.mode);

    WinSettings v2 = *r;
    ASSERT_TRUE(win_prefs_effective_equal(&v2, r));
    ASSERT_TRUE(win_prefs_set_indent_syntax(&v2, "py", "python", 4, -1, -1));
    ASSERT_FALSE(win_prefs_effective_equal(&v2, r));
    ASSERT_FALSE(win_prefs_equal(&v2, r));
}

UTEST_F(PrefsFixture, IndentOverrideClear)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    WinSettings v = *win_prefs_get();
    uint8_t base = v.type_count;

    ASSERT_TRUE(win_prefs_set_indent_syntax(&v, "py", "python", 8,
                                            BRD_INDENT_SPACES, 0));
    ASSERT_TRUE(win_prefs_clear_indent_syntax(&v, "py", "python",
                                              WIN_INDENT_CLEAR_TAB));
    const WinTypeSyntax *t = win_prefs_type_entry(&v, "py", "python");
    ASSERT_TRUE(t != NULL);
    ASSERT_EQ(0, (int)t->tab_size);
    ASSERT_EQ(BRD_INDENT_SPACES, (int)t->indent_mode);
    ASSERT_EQ(0, (int)t->vspace);

    ASSERT_TRUE(win_prefs_clear_indent_syntax(&v, "py", "python",
                                              WIN_INDENT_CLEAR_MODE
                                              | WIN_INDENT_CLEAR_VSPACE));
    ASSERT_TRUE(win_prefs_type_entry(&v, "py", "python") == NULL);
    ASSERT_EQ(base, v.type_count);

    BrdIndentPrefs p;
    win_prefs_indent_for_path_ex(&v, "a.py", "python", &p);
    ASSERT_EQ(4, p.tab_size);
    ASSERT_EQ(BRD_INDENT_AUTO, (int)p.mode);
    ASSERT_TRUE(p.vspace);

    ASSERT_TRUE(win_prefs_set_type_syntax(&v, "zz", "", WIN_HL_ON,
                                          BRD_LANG_CPP));
    ASSERT_TRUE(win_prefs_set_indent_syntax(&v, "zz", "", 2, -1, -1));
    uint8_t with_zz = v.type_count;
    ASSERT_TRUE(win_prefs_clear_indent_syntax(&v, "zz", "",
                                              WIN_INDENT_CLEAR_TAB));
    t = win_prefs_type_entry(&v, "zz", "");
    ASSERT_TRUE(t != NULL);
    ASSERT_EQ(0, (int)t->tab_size);
    ASSERT_EQ(WIN_HL_ON, (int)t->mode);
    ASSERT_EQ(with_zz, v.type_count);

    ASSERT_TRUE(win_prefs_clear_indent_syntax(&v, "qq", "",
                                              WIN_INDENT_CLEAR_TAB));
    ASSERT_TRUE(win_prefs_type_entry(&v, "qq", "") == NULL);
    ASSERT_EQ(with_zz, v.type_count);

    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_TRUE(win_prefs_load());
    const WinSettings *r = win_prefs_get();
    ASSERT_TRUE(win_prefs_type_entry(r, "py", "python") == NULL);
    win_prefs_indent_for_path_ex(r, "a.py", "python", &p);
    ASSERT_EQ(4, p.tab_size);
    ASSERT_EQ(BRD_INDENT_AUTO, (int)p.mode);
    ASSERT_TRUE(p.vspace);

    WinSettings w = *r;
    uint8_t wbase = w.type_count;
    ASSERT_TRUE(win_prefs_apply_indent_choice(&w, "py", "python", 8,
                                              BRD_INDENT_SPACES, 0));
    t = win_prefs_type_entry(&w, "py", "python");
    ASSERT_TRUE(t != NULL);
    ASSERT_EQ(8, (int)t->tab_size);
    ASSERT_EQ(BRD_INDENT_SPACES, (int)t->indent_mode);
    ASSERT_EQ(0, (int)t->vspace);

    ASSERT_TRUE(win_prefs_apply_indent_choice(&w, "py", "python", 4,
                                              BRD_INDENT_AUTO, 1));
    ASSERT_TRUE(win_prefs_type_entry(&w, "py", "python") == NULL);
    ASSERT_EQ(wbase, w.type_count);

    ASSERT_TRUE(win_prefs_apply_indent_choice(&w, "js", "js", 4,
                                              BRD_INDENT_AUTO, 1));
    ASSERT_TRUE(win_prefs_type_entry(&w, "js", "js") == NULL);
    ASSERT_EQ(wbase, w.type_count);
}

static void combo_fill(HWND combo, int first, int count, int select)
{
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    LRESULT sel = CB_ERR;
    for (int v = first; v < first + count; v++) {
        WCHAR label[8];
        swprintf(label, 8, L"%d", v);
        LRESULT idx = SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)label);
        if (idx == CB_ERR) continue;
        SendMessageW(combo, CB_SETITEMDATA, (WPARAM)idx, (LPARAM)v);
        if (v == select) sel = idx;
    }
    SendMessageW(combo, CB_SETCURSEL, (WPARAM)sel, 0);
}

UTEST_F(PrefsFixture, DialogIndentControlsCollect)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    WinSettings v = *win_prefs_get();

    HWND parent = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 10, 10,
                                  NULL, NULL, GetModuleHandleW(NULL), NULL);
    ASSERT_TRUE(parent != NULL);
    HWND tab = CreateWindowExW(0, L"COMBOBOX", L"",
                               WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 50, 100,
                               parent,
                               (HMENU)(INT_PTR)IDC_SETTINGS_TAB_SIZE,
                               NULL, NULL);
    HWND mode = CreateWindowExW(0, L"COMBOBOX", L"",
                                WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 50, 100,
                                parent,
                                (HMENU)(INT_PTR)IDC_SETTINGS_INDENT_MODE,
                                NULL, NULL);
    HWND vspace = CreateWindowExW(0, L"BUTTON", L"Virtual space",
                                  WS_CHILD | BS_AUTOCHECKBOX, 0, 0, 80, 20,
                                  parent,
                                  (HMENU)(INT_PTR)IDC_SETTINGS_VSPACE_TYPE,
                                  NULL, NULL);
    ASSERT_TRUE(tab && mode && vspace);

    combo_fill(tab, 1, BRD_INDENT_TAB_SIZE_MAX, 8);
    combo_fill(mode, BRD_INDENT_AUTO, 3, BRD_INDENT_SPACES);
    CheckDlgButton(parent, IDC_SETTINGS_VSPACE_TYPE, BST_UNCHECKED);
    win_dlg_settings_test_collect_indent(parent, &v, "py", "python");
    const WinTypeSyntax *t = win_prefs_type_entry(&v, "py", "python");
    ASSERT_TRUE(t != NULL);
    ASSERT_EQ(8, (int)t->tab_size);
    ASSERT_EQ(BRD_INDENT_SPACES, (int)t->indent_mode);
    ASSERT_EQ(0, (int)t->vspace);

    combo_fill(tab, 1, BRD_INDENT_TAB_SIZE_MAX, 4);
    combo_fill(mode, BRD_INDENT_AUTO, 3, BRD_INDENT_AUTO);
    CheckDlgButton(parent, IDC_SETTINGS_VSPACE_TYPE, BST_CHECKED);
    win_dlg_settings_test_collect_indent(parent, &v, "py", "python");
    ASSERT_TRUE(win_prefs_type_entry(&v, "py", "python") == NULL);

    DestroyWindow(parent);
}

UTEST_F(PrefsFixture, DialogPrintControlsCollect)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    WinSettings v = *win_prefs_get();
    ASSERT_EQ(20, (int)v.print_margin_x_mm);
    ASSERT_EQ(15, (int)v.print_margin_y_mm);

    HWND parent = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 10, 10,
                                  NULL, NULL, GetModuleHandleW(NULL), NULL);
    ASSERT_TRUE(parent != NULL);
    HWND x = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_NUMBER,
                             0, 0, 40, 14, parent,
                             (HMENU)(INT_PTR)IDC_SETTINGS_PRINT_MARGIN_X,
                             NULL, NULL);
    HWND y = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_NUMBER,
                             0, 0, 40, 14, parent,
                             (HMENU)(INT_PTR)IDC_SETTINGS_PRINT_MARGIN_Y,
                             NULL, NULL);
    ASSERT_TRUE(x != NULL && y != NULL);

    SetWindowTextW(x, L"25");
    SetWindowTextW(y, L"0");
    win_dlg_settings_test_collect_print(parent, &v);
    ASSERT_EQ(25, (int)v.print_margin_x_mm);
    ASSERT_EQ(0, (int)v.print_margin_y_mm);

    /* empty and out-of-range keep the previous value */
    SetWindowTextW(x, L"");
    SetWindowTextW(y, L"51");
    win_dlg_settings_test_collect_print(parent, &v);
    ASSERT_EQ(25, (int)v.print_margin_x_mm);
    ASSERT_EQ(0, (int)v.print_margin_y_mm);

    DestroyWindow(parent);
}

UTEST_F(PrefsFixture, IndentValuesAreValidated)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    WinSettings v = *win_prefs_get();
    ASSERT_FALSE(win_prefs_set_indent_syntax(&v, "py", "", 0, -1, -1));
    ASSERT_FALSE(win_prefs_set_indent_syntax(&v, "py", "", 17, -1, -1));
    ASSERT_FALSE(win_prefs_set_indent_syntax(&v, "py", "", 4, 3, -1));
    ASSERT_FALSE(win_prefs_set_indent_syntax(&v, "py", "", 4, -2, -1));
    ASSERT_FALSE(win_prefs_set_indent_syntax(&v, "py", "", 4, -1, -2));
    ASSERT_TRUE(win_prefs_set_indent_syntax(&v, "py", "", 16,
                                            BRD_INDENT_TABS, 1));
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
    ASSERT_EQ(WIN_THEME_MODE_AUTO, (int)win_prefs_get()->theme);

    WinSettings v = {
        .reload_on_activate = WIN_RELOAD_AUTO,
        .show_line_numbers = true,
        .highlight_brackets = true,
        .syntax_highlight = true,
        .theme = WIN_THEME_MODE_DARK,
        .split_permille = WIN_SPLIT_PERMILLE_DEFAULT,
    };
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_EQ(WIN_THEME_MODE_DARK, (int)win_prefs_get()->theme);

    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_THEME_MODE_DARK, (int)win_prefs_get()->theme);
}

UTEST_F(PrefsFixture, RendererRoundTrip)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    ASSERT_EQ(WIN_RENDER_AUTO, (int)win_prefs_get()->renderer);

    WinSettings v = {
        .reload_on_activate = WIN_RELOAD_AUTO,
        .show_line_numbers = true,
        .highlight_brackets = true,
        .syntax_highlight = true,
        .renderer = WIN_RENDER_D2D,
        .split_permille = WIN_SPLIT_PERMILLE_DEFAULT,
    };
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_RENDER_D2D, (int)win_prefs_get()->renderer);

    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file,
        "version=1\n[settings]\nrenderer=d3d\n"));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_RENDER_D3D, (int)win_prefs_get()->renderer);

    /* An unknown value keeps the default. */
    ASSERT_TRUE(write_text_file(file,
        "version=1\n[settings]\nrenderer=gpu\n"));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_RENDER_AUTO, (int)win_prefs_get()->renderer);
}

UTEST_F(PrefsFixture, ThemeLegacyBoolMigratesExplicit)
{
    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file,
        "version=1\n[settings]\ndark_theme=1\n"));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_THEME_MODE_DARK, (int)win_prefs_get()->theme);

    ASSERT_TRUE(write_text_file(file,
        "version=1\n[settings]\ndark_theme=0\n"));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_THEME_MODE_LIGHT, (int)win_prefs_get()->theme);

    /* No keys at all — new-install default stays Auto. */
    ASSERT_TRUE(write_text_file(file,
        "version=1\n[settings]\nfont_pt=14\n"));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_THEME_MODE_AUTO, (int)win_prefs_get()->theme);
}

UTEST_F(PrefsFixture, ThemeKeyWinsOverLegacyAnyOrder)
{
    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file,
        "version=1\n[settings]\ndark_theme=1\ntheme=light\n"));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_THEME_MODE_LIGHT, (int)win_prefs_get()->theme);

    /* Legacy key after the new one must not override it. */
    ASSERT_TRUE(write_text_file(file,
        "version=1\n[settings]\ntheme=dark\ndark_theme=0\n"));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_THEME_MODE_DARK, (int)win_prefs_get()->theme);

    /* An invalid theme value falls back to the legacy bool. */
    ASSERT_TRUE(write_text_file(file,
        "version=1\n[settings]\ntheme=nope\ndark_theme=1\n"));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(WIN_THEME_MODE_DARK, (int)win_prefs_get()->theme);
}

UTEST_F(PrefsFixture, ThemeEffectiveResolution)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_theme_effective(WIN_THEME_MODE_AUTO, false));
    ASSERT_TRUE(win_prefs_theme_effective(WIN_THEME_MODE_AUTO, true));
    ASSERT_FALSE(win_prefs_theme_effective(WIN_THEME_MODE_LIGHT, true));
    ASSERT_TRUE(win_prefs_theme_effective(WIN_THEME_MODE_DARK, false));
}

UTEST_F(PrefsFixture, EffectiveEqualSeesTheme)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    WinSettings a = *win_prefs_get();
    WinSettings b = a;
    b.theme = WIN_THEME_MODE_DARK;
    ASSERT_TRUE(win_prefs_equal(&a, &a));
    ASSERT_FALSE(win_prefs_equal(&a, &b));
    ASSERT_FALSE(win_prefs_effective_equal(&a, &b));
}

UTEST_F(PrefsFixture, SystemDialogsRoundTrip)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    ASSERT_FALSE(win_prefs_get()->system_file_dialogs);

    WinSettings v = *win_prefs_get();
    v.system_file_dialogs = true;
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_TRUE(win_prefs_get()->system_file_dialogs);

    ASSERT_TRUE(win_prefs_load());
    ASSERT_TRUE(win_prefs_get()->system_file_dialogs);
}

UTEST_F(PrefsFixture, PrintStyleRoundTrip)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    ASSERT_FALSE(win_prefs_get()->print_syntax_colors);
    ASSERT_TRUE(win_prefs_get()->print_page_numbers);

    WinSettings v = {
        .reload_on_activate = WIN_RELOAD_AUTO,
        .show_line_numbers = true,
        .highlight_brackets = true,
        .syntax_highlight = true,
        .theme = WIN_THEME_MODE_AUTO,
        .renderer = WIN_RENDER_AUTO,
        .print_syntax_colors = true,
        .print_page_numbers = false,
        .font_pt = WIN_FONT_PT_DEFAULT,
        .split_permille = WIN_SPLIT_PERMILLE_DEFAULT,
    };
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_TRUE(win_prefs_get()->print_syntax_colors);
    ASSERT_FALSE(win_prefs_get()->print_page_numbers);

    /* A corrupt value keeps its default; a valid sibling key applies. */
    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file,
        "version=1\n[print]\nprint_syntax_colors=7\nprint_page_numbers=0\n"));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_FALSE(win_prefs_get()->print_syntax_colors);
    ASSERT_FALSE(win_prefs_get()->print_page_numbers);
}

UTEST_F(PrefsFixture, PrintMarginsRoundTrip)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    ASSERT_EQ(20, (int)win_prefs_get()->print_margin_x_mm);
    ASSERT_EQ(15, (int)win_prefs_get()->print_margin_y_mm);

    WinSettings v = *win_prefs_get();
    v.print_margin_x_mm = 25;
    v.print_margin_y_mm = 0;
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(25, (int)win_prefs_get()->print_margin_x_mm);
    ASSERT_EQ(0, (int)win_prefs_get()->print_margin_y_mm);
}

UTEST_F(PrefsFixture, InvalidMarginsFallBackToDefault)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);

    /* out of range: the default; the valid sibling still applies */
    ASSERT_TRUE(write_text_file(file,
        "version=1\n[print]\nprint_margin_x_mm=51\nprint_margin_y_mm=7\n"));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(20, (int)win_prefs_get()->print_margin_x_mm);
    ASSERT_EQ(7, (int)win_prefs_get()->print_margin_y_mm);

    ASSERT_TRUE(write_text_file(file,
        "version=1\n[print]\nprint_margin_x_mm=abc\nprint_margin_y_mm=-1\n"));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(20, (int)win_prefs_get()->print_margin_x_mm);
    ASSERT_EQ(15, (int)win_prefs_get()->print_margin_y_mm);
}

/* Another instance changed the margins on disk; this instance saves a
 * style change from its stale snapshot: the margins survive. */
UTEST_F(PrefsFixture, MarginChangeSurvivesAnotherInstanceStyle)
{
    ASSERT_FALSE(win_prefs_load());
    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file,
        "version=1\n[print]\nprint_syntax_colors=0\nprint_page_numbers=1\n"
        "print_margin_x_mm=30\nprint_margin_y_mm=5\n"));

    WinSettings v = *win_prefs_get();   /* margins still 20/15 here */
    v.print_syntax_colors = true;
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_TRUE(win_prefs_get()->print_syntax_colors);
    ASSERT_EQ(30, (int)win_prefs_get()->print_margin_x_mm);
    ASSERT_EQ(5, (int)win_prefs_get()->print_margin_y_mm);
}

/* Another instance changed the style on disk; this instance saves only
 * the margins: the style survives. */
UTEST_F(PrefsFixture, StyleChangeSurvivesAnotherInstanceMargins)
{
    ASSERT_FALSE(win_prefs_load());
    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file,
        "version=1\n[print]\nprint_syntax_colors=1\nprint_page_numbers=0\n"
        "print_margin_x_mm=30\nprint_margin_y_mm=5\n"));

    WinSettings v = *win_prefs_get();   /* style and margins are stale */
    v.print_margin_x_mm = 40;
    v.print_margin_y_mm = 6;
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_TRUE(win_prefs_load());
    ASSERT_FALSE(win_prefs_get()->print_page_numbers);
    ASSERT_EQ(40, (int)win_prefs_get()->print_margin_x_mm);
    ASSERT_EQ(6, (int)win_prefs_get()->print_margin_y_mm);
}

UTEST_F(PrefsFixture, PrintChangeSurvivesFailedSaveFlush)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());

    /* A directory on the atomic temp path fails the save; the flush must
     * retry the print bits instead of leaving them in memory. */
    WCHAR tmp[MAX_PATH];
    ASSERT_TRUE(swprintf(tmp, MAX_PATH, L"%ls\\settings.ini.%lu.tmp",
                         utest_fixture->dir,
                         (unsigned long)GetCurrentProcessId()) > 0);
    ASSERT_TRUE(CreateDirectoryW(tmp, NULL));

    WinSettings v = *win_prefs_get();
    v.print_syntax_colors = true;
    v.print_page_numbers = false;
    ASSERT_FALSE(win_prefs_set(&v));

    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES);

    ASSERT_TRUE(RemoveDirectoryW(tmp));
    ASSERT_TRUE(win_prefs_flush());
    ASSERT_TRUE(win_prefs_load());
    ASSERT_TRUE(win_prefs_get()->print_syntax_colors);
    ASSERT_FALSE(win_prefs_get()->print_page_numbers);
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

UTEST_F(PrefsFixture, ExtForPath)
{
    (void)utest_fixture;
    char ext[WIN_PREFS_EXT_MAX];
    win_prefs_ext_for_path("dir/CMakeLists.TXT", ext);
    EXPECT_STREQ("txt", ext);
    win_prefs_ext_for_path("noext", ext);
    EXPECT_STREQ("txt", ext);
    win_prefs_ext_for_path("a.C++", ext);
    EXPECT_STREQ("c++", ext);
    win_prefs_ext_for_path(NULL, ext);
    EXPECT_STREQ("txt", ext);
}

UTEST_F(PrefsFixture, ExtSyntaxPolicy)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    WinSettings s = *win_prefs_get();
    int lang = 0;

    ASSERT_TRUE(win_prefs_set_type_syntax(&s, "txt", "cmake",
                                          WIN_HL_ON, BRD_LANG_CMAKE));
    ASSERT_TRUE(win_prefs_set_type_syntax(&s, "txt", "winscp",
                                          WIN_HL_OFF, -1));
    ASSERT_TRUE(win_prefs_set_type_syntax(&s, "txt", "none",
                                          WIN_HL_AUTO, -1));
    ASSERT_TRUE(win_prefs_set_type(&s, "txt", WIN_HL_OFF, -1));
    ASSERT_TRUE(win_prefs_set_type_syntax(&s, "c++", "cpp",
                                          WIN_HL_ON, BRD_LANG_CPP));

    const WinTypeSyntax *t = win_prefs_type_entry(&s, "TXT", "CMAKE");
    ASSERT_TRUE(t != NULL);
    EXPECT_EQ(WIN_HL_ON, (int)t->mode);
    EXPECT_EQ(BRD_LANG_CMAKE, (int)t->lang);
    EXPECT_STREQ("txt", t->ext);
    EXPECT_STREQ("cmake", t->syntax);

    t = win_prefs_type_for(&s, "txt", "winscp");
    ASSERT_TRUE(t != NULL);
    EXPECT_EQ(WIN_HL_OFF, (int)t->mode);
    EXPECT_STREQ("winscp", t->syntax);

    t = win_prefs_type_for(&s, "txt", "reg");
    ASSERT_TRUE(t != NULL);
    EXPECT_EQ(WIN_HL_OFF, (int)t->mode);
    EXPECT_STREQ("", t->syntax);

    t = win_prefs_type_entry(&s, "c++", "cpp");
    ASSERT_TRUE(t != NULL);
    EXPECT_STREQ("c++", t->ext);

    EXPECT_EQ(1, win_prefs_highlight_for_path_ex(&s, "CMakeLists.txt",
                                                 "cmake", &lang));
    EXPECT_EQ(BRD_LANG_CMAKE, lang);
    EXPECT_EQ(0, win_prefs_highlight_for_path_ex(&s, "notes.txt",
                                                 "none", NULL));
    EXPECT_EQ(2, win_prefs_highlight_for_path_ex(&s, "notes.txt",
                                                 "reg", NULL));
    EXPECT_EQ(1, win_prefs_highlight_for_path_ex(&s, "a.c++",
                                                 "cpp", &lang));
    EXPECT_EQ(BRD_LANG_CPP, lang);

    ASSERT_TRUE(win_prefs_set_diag_syntax(&s, "txt", "cmake",
                                          WIN_DIAG_OFF));
    ASSERT_TRUE(win_prefs_set_diag_tip_syntax(&s, "txt", "winscp",
                                              WIN_DIAG_OFF));
    EXPECT_FALSE(win_prefs_diag_for_path_ex(&s, "CMakeLists.txt", "cmake"));
    EXPECT_TRUE(win_prefs_diag_for_path_ex(&s, "notes.txt", "none"));
    EXPECT_TRUE(win_prefs_diag_tip_for_path_ex(&s, "notes.txt", "none"));
    EXPECT_FALSE(win_prefs_diag_tip_for_path_ex(&s, "upload.txt", "winscp"));
}

UTEST_F(PrefsFixture, ExtSyntaxRoundTrip)
{
    ASSERT_FALSE(win_prefs_load());
    WinSettings v = *win_prefs_get();
    ASSERT_TRUE(win_prefs_set_type_syntax(&v, "txt", "cmake",
                                          WIN_HL_ON, BRD_LANG_CMAKE));
    ASSERT_TRUE(win_prefs_set_type_syntax(&v, "txt", "winscp",
                                          WIN_HL_OFF, -1));
    ASSERT_TRUE(win_prefs_set_type_syntax(&v, "txt", "none",
                                          WIN_HL_AUTO, -1));
    ASSERT_TRUE(win_prefs_set_type(&v, "txt", WIN_HL_OFF, -1));
    ASSERT_TRUE(win_prefs_set_diag_syntax(&v, "txt", "cmake",
                                          WIN_DIAG_OFF));
    ASSERT_TRUE(win_prefs_set_diag_tip_syntax(&v, "txt", "winscp",
                                              WIN_DIAG_OFF));
    ASSERT_TRUE(win_prefs_set(&v));

    ASSERT_TRUE(win_prefs_load());
    const WinSettings *r = win_prefs_get();
    EXPECT_EQ(4, (int)r->type_count);
    const WinTypeSyntax *t = win_prefs_type_entry(r, "txt", "cmake");
    ASSERT_TRUE(t != NULL);
    EXPECT_EQ(WIN_HL_ON, (int)t->mode);
    EXPECT_EQ(BRD_LANG_CMAKE, (int)t->lang);
    EXPECT_EQ(WIN_DIAG_OFF, (int)t->diag);
    t = win_prefs_type_entry(r, "txt", "winscp");
    ASSERT_TRUE(t != NULL);
    EXPECT_EQ(WIN_HL_OFF, (int)t->mode);
    EXPECT_EQ(WIN_DIAG_OFF, (int)t->diag_tip);
    t = win_prefs_type_entry(r, "txt", "");
    ASSERT_TRUE(t != NULL);
    EXPECT_EQ(WIN_HL_OFF, (int)t->mode);
    t = win_prefs_type_entry(r, "txt", "none");
    ASSERT_TRUE(t != NULL);
    EXPECT_EQ(WIN_HL_AUTO, (int)t->mode);
    EXPECT_TRUE(win_prefs_equal(r, &v));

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
    EXPECT_TRUE(strstr(buf, "type.txt@cmake=on:cmake") != NULL);
    EXPECT_TRUE(strstr(buf, "type.txt@winscp=off") != NULL);
    EXPECT_TRUE(strstr(buf, "type.txt@none=auto") != NULL);
    EXPECT_TRUE(strstr(buf, "type.txt=off") != NULL);
    EXPECT_TRUE(strstr(buf, "type.txt@cmake=off") != NULL);
    EXPECT_TRUE(strstr(buf, "tooltip.txt@winscp=off") != NULL);
}

UTEST_F(PrefsFixture, ExtSyntaxParse)
{
    static const char text[] =
        "version=1\n"
        "[highlight]\n"
        "type.txt@cmake=on:cmake\n"
        "type.c++@cpp=on:cpp\n"
        "type.txt@winscp=off\n"
        "type.txt=off\n"
        "type.txt@=off\n"
        "type.txt@klingon=on:json\n"
        "type.@cmake=off\n";
    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file, text));

    ASSERT_TRUE(win_prefs_load());
    const WinSettings *r = win_prefs_get();
    EXPECT_EQ(4, (int)r->type_count);
    EXPECT_TRUE(win_prefs_type_entry(r, "txt", "cmake") != NULL);
    EXPECT_TRUE(win_prefs_type_entry(r, "c++", "cpp") != NULL);
    EXPECT_TRUE(win_prefs_type_entry(r, "txt", "winscp") != NULL);
    EXPECT_TRUE(win_prefs_type_entry(r, "txt", "") != NULL);
    EXPECT_TRUE(win_prefs_type_entry(r, "txt", "klingon") == NULL);
}

UTEST_F(PrefsFixture, ExtSyntaxCapacity)
{
    char text[4096];
    size_t off = (size_t)snprintf(text, sizeof text,
                                  "version=1\n[highlight]\n");
    for (int i = 0; i < 40; i++) {
        off += (size_t)snprintf(text + off, sizeof text - off,
                                "type.e%d@cpp=auto\n", i);
        ASSERT_TRUE(off < sizeof text);
    }
    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file, text));

    ASSERT_TRUE(win_prefs_load());
    const WinSettings *r = win_prefs_get();
    EXPECT_EQ(40, (int)r->type_count);
    EXPECT_TRUE(win_prefs_type_entry(r, "e0", "cpp") != NULL);
    EXPECT_TRUE(win_prefs_type_entry(r, "e39", "cpp") != NULL);
}

UTEST_F(PrefsFixture, ExtSyntaxEquality)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    WinSettings a = *win_prefs_get();
    WinSettings b = a;
    ASSERT_TRUE(win_prefs_set_type_syntax(&a, "txt", "cmake",
                                          WIN_HL_AUTO, -1));
    ASSERT_TRUE(win_prefs_set_type_syntax(&b, "txt", "winscp",
                                          WIN_HL_AUTO, -1));
    EXPECT_FALSE(win_prefs_equal(&a, &b));
    b = a;
    EXPECT_TRUE(win_prefs_equal(&a, &b));
}

UTEST_F(PrefsFixture, ExtSyntaxEffectiveEqual)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_prefs_load());
    WinSettings a = *win_prefs_get();
    WinSettings b = a;

    ASSERT_TRUE(win_prefs_set_type_syntax(&b, "txt", "cmake",
                                          WIN_HL_AUTO, -1));
    EXPECT_TRUE(win_prefs_effective_equal(&a, &b));
    EXPECT_FALSE(win_prefs_equal(&a, &b));

    WinSettings c = a;
    ASSERT_TRUE(win_prefs_set_type(&c, "txt", WIN_HL_OFF, -1));
    WinSettings d = c;
    ASSERT_TRUE(win_prefs_set_type_syntax(&d, "txt", "cmake",
                                          WIN_HL_OFF, -1));
    EXPECT_TRUE(win_prefs_effective_equal(&c, &d));

    WinSettings e = c;
    ASSERT_TRUE(win_prefs_set_type_syntax(&e, "txt", "cmake",
                                          WIN_HL_AUTO, -1));
    EXPECT_FALSE(win_prefs_effective_equal(&c, &e));

    WinSettings f = a, g = a;
    ASSERT_TRUE(win_prefs_set_diag_syntax(&f, "txt", "cmake", WIN_DIAG_ON));
    ASSERT_TRUE(win_prefs_set_diag_syntax(&g, "txt", "cmake",
                                          WIN_DIAG_DEFAULT));
    EXPECT_TRUE(win_prefs_effective_equal(&f, &g));
    ASSERT_TRUE(win_prefs_set_diag_syntax(&g, "txt", "cmake", WIN_DIAG_OFF));
    EXPECT_FALSE(win_prefs_effective_equal(&f, &g));

    WinSettings h = a;
    h.theme = a.theme == WIN_THEME_MODE_DARK ? WIN_THEME_MODE_LIGHT
                                             : WIN_THEME_MODE_DARK;
    EXPECT_FALSE(win_prefs_effective_equal(&a, &h));

    WinSettings k = a;
    k.system_file_dialogs = !a.system_file_dialogs;
    EXPECT_FALSE(win_prefs_effective_equal(&a, &k));
}

typedef struct {
    int collect_calls;
    int apply_calls;
    bool collect_ok;
    bool apply_ok;
} SettingsFlowFake;

static bool flow_collect(void *ctx)
{
    SettingsFlowFake *f = (SettingsFlowFake *)ctx;
    f->collect_calls++;
    return f->collect_ok;
}

static bool flow_apply(void *ctx, const WinSettings *values)
{
    SettingsFlowFake *f = (SettingsFlowFake *)ctx;
    f->apply_calls++;
    return f->apply_ok && values != NULL;
}

UTEST(SettingsFlow, ApplyStays)
{
    SettingsFlowFake fake = { .collect_ok = true, .apply_ok = true };
    WinSettings values = { 0 };
    WinDlgSettingsFlow flow = { &fake, flow_collect, flow_apply, &values };
    EXPECT_EQ(WIN_DLG_SETTINGS_STAY,
              (int)win_dlg_settings_action(&flow,
                                           WIN_DLG_SETTINGS_PRESS_APPLY));
    EXPECT_EQ(1, fake.collect_calls);
    EXPECT_EQ(1, fake.apply_calls);
}

UTEST(SettingsFlow, ApplyFailureStaysAndReports)
{
    SettingsFlowFake fake = { .collect_ok = true, .apply_ok = false };
    WinSettings values = { 0 };
    WinDlgSettingsFlow flow = { &fake, flow_collect, flow_apply, &values };
    EXPECT_EQ(WIN_DLG_SETTINGS_SAVE_FAILED,
              (int)win_dlg_settings_action(&flow,
                                           WIN_DLG_SETTINGS_PRESS_APPLY));
    EXPECT_EQ(WIN_DLG_SETTINGS_SAVE_FAILED,
              (int)win_dlg_settings_action(&flow, WIN_DLG_SETTINGS_PRESS_OK));
    EXPECT_EQ(2, fake.apply_calls);

    fake.apply_ok = true;
    EXPECT_EQ(WIN_DLG_SETTINGS_CLOSE_OK,
              (int)win_dlg_settings_action(&flow, WIN_DLG_SETTINGS_PRESS_OK));
    EXPECT_EQ(3, fake.apply_calls);
}

UTEST(SettingsFlow, OkClosesOnlyAfterSave)
{
    SettingsFlowFake fake = { .collect_ok = true, .apply_ok = true };
    WinSettings values = { 0 };
    WinDlgSettingsFlow flow = { &fake, flow_collect, flow_apply, &values };
    EXPECT_EQ(WIN_DLG_SETTINGS_CLOSE_OK,
              (int)win_dlg_settings_action(&flow, WIN_DLG_SETTINGS_PRESS_OK));
    EXPECT_EQ(1, fake.apply_calls);
}

UTEST(SettingsFlow, CancelDoesNotCollectOrApply)
{
    SettingsFlowFake fake = { .collect_ok = true, .apply_ok = true };
    WinSettings values = { 0 };
    WinDlgSettingsFlow flow = { &fake, flow_collect, flow_apply, &values };
    EXPECT_EQ(WIN_DLG_SETTINGS_CLOSE_CANCEL,
              (int)win_dlg_settings_action(&flow,
                                           WIN_DLG_SETTINGS_PRESS_CANCEL));
    EXPECT_EQ(0, fake.collect_calls);
    EXPECT_EQ(0, fake.apply_calls);
}

UTEST(SettingsFlow, CollectFailureStays)
{
    SettingsFlowFake fake = { .collect_ok = false, .apply_ok = true };
    WinSettings values = { 0 };
    WinDlgSettingsFlow flow = { &fake, flow_collect, flow_apply, &values };
    EXPECT_EQ(WIN_DLG_SETTINGS_STAY,
              (int)win_dlg_settings_action(&flow, WIN_DLG_SETTINGS_PRESS_OK));
    EXPECT_EQ(0, fake.apply_calls);
}

UTEST(SettingsFlow, MissingApplyCallback)
{
    WinSettings values = { 0 };
    WinDlgSettingsFlow flow = { NULL, NULL, NULL, &values };
    EXPECT_EQ(WIN_DLG_SETTINGS_CLOSE_OK,
              (int)win_dlg_settings_action(&flow, WIN_DLG_SETTINGS_PRESS_OK));
    EXPECT_EQ(WIN_DLG_SETTINGS_STAY,
              (int)win_dlg_settings_action(&flow,
                                           WIN_DLG_SETTINGS_PRESS_APPLY));
    EXPECT_EQ(WIN_DLG_SETTINGS_NOT_HANDLED,
              (int)win_dlg_settings_action(&flow,
                                           (WinDlgSettingsPress)42));
}

UTEST_F(PrefsFixture, RestoreAfterFailedSave)
{
    ASSERT_FALSE(win_prefs_load());
    WinSettings a = *win_prefs_get();
    a.font_pt = 14;
    ASSERT_TRUE(win_prefs_set(&a));
    const WinSettings before = *win_prefs_get();

    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(SetFileAttributesW(file, FILE_ATTRIBUTE_READONLY));

    WinSettings b = before;
    b.font_pt = 16;
    bool saved = win_prefs_set(&b);
    SetFileAttributesW(file, FILE_ATTRIBUTE_NORMAL);
    ASSERT_FALSE(saved);

    win_prefs_restore(&before);
    ASSERT_EQ(14, win_prefs_get()->font_pt);
    ASSERT_TRUE(win_prefs_flush());
}

static void add_type(WinSettings *s, const char *ext, const char *syntax,
                     uint8_t mode, int32_t lang, uint8_t diag, int16_t tab)
{
    if (s->type_count >= WIN_PREFS_TYPE_MAX) return;
    WinTypeSyntax *t = &s->types[s->type_count++];
    memset(t, 0, sizeof *t);
    snprintf(t->ext, sizeof t->ext, "%s", ext);
    snprintf(t->syntax, sizeof t->syntax, "%s", syntax);
    t->mode = mode;
    t->lang = lang;
    t->diag = diag;
    t->tab_size = tab;
    t->indent_mode = -1;
    t->vspace = -1;
}

UTEST(PrefsMerge, TypeMergeKeepsForeignChanges)
{
    WinSettings base = { 0 }, mine = { 0 }, disk = { 0 };
    add_type(&base, "json", "json", WIN_HL_ON, BRD_LANG_JSON, 0, 0);
    add_type(&mine, "json", "json", WIN_HL_ON, BRD_LANG_JSON, 2, 0);
    add_type(&mine, "txt", "", WIN_HL_OFF, BRD_LANG_NONE, 0, 0);
    add_type(&disk, "json", "json", WIN_HL_ON, BRD_LANG_JSON, 0, 8);
    add_type(&disk, "md", "", WIN_HL_ON, BRD_LANG_MD, 0, 0);

    WinTypeSyntax out[WIN_PREFS_TYPE_MAX];
    uint8_t dropped = 9;
    uint8_t n = win_prefs_type_merge(&base, &mine, disk.types, disk.type_count,
                                     out, &dropped);
    ASSERT_EQ(3, (int)n);
    ASSERT_EQ(0, (int)dropped);
    ASSERT_EQ(0, strcmp(out[0].ext, "json"));
    ASSERT_EQ(2, (int)out[0].diag);       /* local edit */
    ASSERT_EQ(8, (int)out[0].tab_size);   /* foreign edit */
    ASSERT_EQ(0, strcmp(out[1].ext, "txt"));  /* local addition */
    ASSERT_EQ(0, strcmp(out[2].ext, "md"));   /* foreign addition */
}

UTEST(PrefsMerge, TypeMergeAppliesDeletions)
{
    WinSettings base = { 0 }, mine = { 0 }, disk = { 0 };
    add_type(&base, "ini", "", WIN_HL_ON, BRD_LANG_INI, 0, 0);
    add_type(&base, "css", "", WIN_HL_ON, BRD_LANG_CSS, 0, 0);
    add_type(&mine, "css", "", WIN_HL_ON, BRD_LANG_CSS, 0, 0);
    add_type(&disk, "ini", "", WIN_HL_ON, BRD_LANG_INI, 0, 0);

    WinTypeSyntax out[WIN_PREFS_TYPE_MAX];
    uint8_t dropped = 0;
    uint8_t n = win_prefs_type_merge(&base, &mine, disk.types, disk.type_count,
                                     out, &dropped);
    ASSERT_EQ(0, (int)n);   /* local deleted ini, the other deleted css */
}

UTEST(PrefsMerge, TypeMergeCapPrefersLocal)
{
    WinSettings base = { 0 }, mine = { 0 }, disk = { 0 };
    char ext[WIN_PREFS_EXT_MAX];
    for (int i = 0; i < WIN_PREFS_TYPE_MAX; i++) {
        snprintf(ext, sizeof ext, "e%02d", i);
        add_type(&mine, ext, "", WIN_HL_ON, BRD_LANG_JSON, 0, 0);
    }
    add_type(&disk, "zz", "", WIN_HL_ON, BRD_LANG_JSON, 0, 0);

    WinTypeSyntax out[WIN_PREFS_TYPE_MAX];
    uint8_t dropped = 0;
    uint8_t n = win_prefs_type_merge(&base, &mine, disk.types, disk.type_count,
                                     out, &dropped);
    ASSERT_EQ(WIN_PREFS_TYPE_MAX, (int)n);
    ASSERT_EQ(1, (int)dropped);
    ASSERT_EQ(0, strcmp(out[0].ext, "e00"));
    ASSERT_EQ(0, strcmp(out[WIN_PREFS_TYPE_MAX - 1].ext, "e63"));
}

UTEST_F(PrefsFixture, CorruptFileKeptAside)
{
    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file, "not a settings file\n"));
    ASSERT_FALSE(win_prefs_load());

    WinSettings v = { 0 };
    v.font_pt = 17;
    ASSERT_TRUE(win_prefs_set(&v));

    WCHAR bad[MAX_PATH];
    ASSERT_TRUE(swprintf(bad, MAX_PATH, L"%ls.bad", file) > 0);
    ASSERT_TRUE(GetFileAttributesW(bad) != INVALID_FILE_ATTRIBUTES);
    ASSERT_TRUE(GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES);
    ASSERT_EQ(17, win_prefs_get()->font_pt);
}

UTEST_F(PrefsFixture, UnreadableFileIsNotReset)
{
    ASSERT_FALSE(win_prefs_load());
    WinSettings v = *win_prefs_get();
    v.font_pt = 16;
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_EQ(16, (int)win_prefs_get()->font_pt);

    WCHAR file[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    HANDLE hold = CreateFileW(file, GENERIC_READ, 0, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_TRUE(hold != INVALID_HANDLE_VALUE);

    WinSettings v2 = *win_prefs_get();
    v2.font_pt = 20;
    ASSERT_FALSE(win_prefs_set(&v2));
    CloseHandle(hold);

    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(16, (int)win_prefs_get()->font_pt);
}

UTEST_F(PrefsFixture, OversizedFileIsQuarantinedAndReplaced)
{
    WCHAR file[MAX_PATH], bad[MAX_PATH];
    prefs_file(utest_fixture->dir, file);
    swprintf(bad, MAX_PATH, L"%ls.bad", file);

    size_t n = 70 * 1024;
    char *text = (char *)malloc(n + 1);
    ASSERT_TRUE(text != NULL);
    memset(text, 'a', n);
    text[n] = 0;
    ASSERT_TRUE(write_text_file(file, text));
    free(text);

    ASSERT_FALSE(win_prefs_load());
    WinSettings v = *win_prefs_get();
    v.font_pt = 17;
    ASSERT_TRUE(win_prefs_set(&v));
    ASSERT_TRUE(GetFileAttributesW(bad) != INVALID_FILE_ATTRIBUTES);
    ASSERT_TRUE(GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES);
    ASSERT_TRUE(win_prefs_load());
    ASSERT_EQ(17, (int)win_prefs_get()->font_pt);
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
