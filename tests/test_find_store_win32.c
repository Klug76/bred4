#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_find_store_win32.c — find.ini ownership and merge.
 */

#include <windows.h>
#include "utest.h"
#include "platform/win32/win_find_store.h"
#include "platform/win32/win_state_file.h"
#include "platform/win32/win_log.h"
#include "core/brd_find_prefs.h"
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

struct FindStoreFixture {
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

UTEST_F_SETUP(FindStoreFixture)
{
    WCHAR tmp[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    ASSERT_TRUE(n > 0 && n < MAX_PATH);

    static unsigned seq;
    int k = swprintf(utest_fixture->dir, MAX_PATH,
                     L"%lsbred4_find_store_%lu_%u",
                     tmp, (unsigned long)GetCurrentProcessId(), ++seq);
    ASSERT_TRUE(k > 0 && k < MAX_PATH);
    if (!CreateDirectoryW(utest_fixture->dir, NULL))
        ASSERT_EQ((DWORD)ERROR_ALREADY_EXISTS, GetLastError());
    ASSERT_TRUE(SetEnvironmentVariableW(BRED4_SETTINGS_DIR_ENV,
                                        utest_fixture->dir));
}

UTEST_F_TEARDOWN(FindStoreFixture)
{
    (void)utest_result;
    SetEnvironmentVariableW(BRED4_SETTINGS_DIR_ENV, NULL);
    remove_tree(utest_fixture->dir);
}

static void find_file(const WCHAR *dir, WCHAR out[MAX_PATH])
{
    swprintf(out, MAX_PATH, L"%ls\\find.ini", dir);
}

static void push_to(BrdHistEntry *list, int *count, const char *text)
{
    uint32_t len = (uint32_t)strlen(text);
    if (len == 0 || len > BRD_HIST_TEXT_MAX) return;

    int at = -1;
    for (int i = 0; i < *count; i++)
        if (list[i].len == len
            && memcmp(list[i].text, text, len) == 0) {
            at = i;
            break;
        }
    int last;
    if (at >= 0)                    last = at;
    else if (*count < BRD_HIST_CAP) last = (*count)++;
    else                            last = BRD_HIST_CAP - 1;
    for (int i = last; i > 0; i--) list[i] = list[i - 1];
    list[0].len = (uint16_t)len;
    memcpy(list[0].text, text, len);
}

static void push_find(BrdFindPrefs *p, const char *text)
{
    push_to(p->find, &p->find_count, text);
}

static void push_replace(BrdFindPrefs *p, const char *text)
{
    push_to(p->replace, &p->replace_count, text);
}

UTEST_F(FindStoreFixture, MissingFileIsDefaults)
{
    BrdFindPrefs p;
    ASSERT_FALSE(win_find_store_load(&p));
    ASSERT_EQ(BRD_FIND_PREF_WRAP | BRD_FIND_PREF_LIVE, p.flags);
    ASSERT_EQ(0, p.find_count);
    ASSERT_EQ(0, p.replace_count);

    WCHAR file[MAX_PATH];
    find_file(utest_fixture->dir, file);
    ASSERT_TRUE(GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES);
}

UTEST_F(FindStoreFixture, RoundTrip)
{
    BrdFindPrefs p;
    brd_find_prefs_init(&p);
    p.flags |= 1u | 2u;
    push_find(&p, "hello\tworld");
    push_replace(&p, "x%y");
    ASSERT_TRUE(win_find_store_save(&p));

    BrdFindPrefs back;
    ASSERT_TRUE(win_find_store_load(&back));
    ASSERT_TRUE(brd_find_prefs_equal(&p, &back));

    WCHAR glob[MAX_PATH];
    ASSERT_TRUE(swprintf(glob, MAX_PATH, L"%ls\\find.ini.*.tmp",
                         utest_fixture->dir) > 0);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(glob, &fd);
    ASSERT_TRUE(h == INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE) FindClose(h);
}

UTEST_F(FindStoreFixture, SaveMergesDiskEntries)
{
    (void)utest_fixture;
    BrdFindPrefs disk;
    brd_find_prefs_init(&disk);
    push_find(&disk, "b");
    push_find(&disk, "shared");
    ASSERT_TRUE(win_find_store_save(&disk));

    BrdFindPrefs a;
    brd_find_prefs_init(&a);
    push_find(&a, "a");
    push_find(&a, "shared");
    ASSERT_TRUE(win_find_store_save(&a));

    BrdFindPrefs back;
    ASSERT_TRUE(win_find_store_load(&back));
    ASSERT_EQ(3, back.find_count);
    ASSERT_MEMEQ("shared", back.find[0].text, 6);
    ASSERT_MEMEQ("a", back.find[1].text, 1);
    ASSERT_MEMEQ("b", back.find[2].text, 1);
}

UTEST_F(FindStoreFixture, V5FileIsRejected)
{
    WCHAR file[MAX_PATH];
    find_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file,
        "version=5\n[find]\nflags=7\npattern=old\n"));
    BrdFindPrefs p;
    ASSERT_FALSE(win_find_store_load(&p));
    ASSERT_EQ(BRD_FIND_PREF_WRAP | BRD_FIND_PREF_LIVE, p.flags);
    ASSERT_EQ(0, p.find_count);
}

UTEST_F(FindStoreFixture, CorruptFileSelfHeals)
{
    WCHAR file[MAX_PATH];
    find_file(utest_fixture->dir, file);
    ASSERT_TRUE(write_text_file(file, "garbage\n"));
    BrdFindPrefs p;
    ASSERT_FALSE(win_find_store_load(&p));
    ASSERT_EQ(BRD_FIND_PREF_WRAP | BRD_FIND_PREF_LIVE, p.flags);

    brd_find_prefs_init(&p);
    push_find(&p, "again");
    ASSERT_TRUE(win_find_store_save(&p));
    ASSERT_TRUE(win_find_store_load(&p));
    ASSERT_EQ(1, p.find_count);
    ASSERT_MEMEQ("again", p.find[0].text, 5);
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
