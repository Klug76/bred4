#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_mru_win32.c — MRU persistence and media filtering.
 *
 * Settings live in an env-overridden temp directory. Covers missing and
 * corrupt files, Unicode paths, merge between two "instances", exact
 * clearing, temp-file hygiene, and the promise that network paths are
 * classified lexically without touching the network.
 */

#include <windows.h>
#include "utest.h"
#include "test_timing.h"
#include "core/brd_mru.h"
#include "core/brd_file.h"
#include "core/brd_view.h"
#include "platform/win32/win_mru.h"
#include "platform/win32/win_file_io.h"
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

struct MruFixture {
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

UTEST_F_SETUP(MruFixture)
{
    WCHAR tmp[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    ASSERT_TRUE(n > 0 && n < MAX_PATH);

    static unsigned seq;
    int k = swprintf(utest_fixture->dir, MAX_PATH, L"%lsbred4_mru_%lu_%u",
                     tmp, (unsigned long)GetCurrentProcessId(), ++seq);
    ASSERT_TRUE(k > 0 && k < MAX_PATH);
    if (!CreateDirectoryW(utest_fixture->dir, NULL))
        ASSERT_EQ((DWORD)ERROR_ALREADY_EXISTS, GetLastError());
    ASSERT_TRUE(SetEnvironmentVariableW(BRED4_SETTINGS_DIR_ENV,
                                        utest_fixture->dir));
}

UTEST_F_TEARDOWN(MruFixture)
{
    (void)utest_result;
    SetEnvironmentVariableW(BRED4_SETTINGS_DIR_ENV, NULL);
    remove_tree(utest_fixture->dir);
}

static void mru_file(const WCHAR *dir, WCHAR out[MAX_PATH])
{
    swprintf(out, MAX_PATH, L"%ls\\mru.ini", dir);
}

static void make_path(const WCHAR *dir, const WCHAR *name,
                      WCHAR out[MAX_PATH])
{
    swprintf(out, MAX_PATH, L"%ls\\%ls", dir, name);
}

static bool wide_to_utf8_test(const WCHAR *in, char *out, size_t cap)
{
    if (!in || !out || cap == 0) return false;
    return WideCharToMultiByte(CP_UTF8, 0, in, -1, out, (int)cap,
                               NULL, NULL) > 0;
}

static BrdViewPersist make_view(int32_t row, int32_t col)
{
    BrdViewPersist v;
    brd_view_persist_init(&v);
    v.flags = BRD_VIEW_HAS_CARET | BRD_VIEW_HAS_CELL
            | BRD_VIEW_HAS_SOURCE | BRD_VIEW_HAS_SCROLL;
    v.caret_row  = row;
    v.caret_col  = col;
    v.caret_cell = col;
    v.h_scroll   = row + 1;
    v.v_scroll   = col + 2;
    v.src_off    = (uint64_t)col * 2;
    v.src_line_off = (uint64_t)col;
    v.src_at_eol = (col % 2) != 0;
    v.caret_affinity = (uint8_t)(col % 2);
    return v;
}

static bool touch_path_enc(BrdMru *m, const WCHAR *path, int32_t row,
                           int32_t col, int encoding)
{
    BrdViewPersist v = make_view(row, col);
    return win_mru_touch(m, path, encoding, NULL, &v);
}

static bool touch_path(BrdMru *m, const WCHAR *path, int32_t row,
                       int32_t col)
{
    return touch_path_enc(m, path, row, col, BRD_ENC_AUTO);
}

static bool write_list_file(const WCHAR *dir, BrdMru *m)
{
    size_t len = 0;
    char *text = brd_mru_serialize(m, &len);
    if (!text) return false;
    WCHAR file[MAX_PATH];
    mru_file(dir, file);
    bool ok = write_text_file(file, text);
    free(text);
    return ok;
}

UTEST_F(MruFixture, MissingFileIsEmpty)
{
    ASSERT_TRUE(win_path_media_store_allowed(utest_fixture->dir));

    BrdMru m;
    brd_mru_init(&m);
    ASSERT_FALSE(win_mru_load(&m));
    ASSERT_EQ(0u, m.count);
    brd_mru_free(&m);
}

UTEST_F(MruFixture, SaveLoadRoundTrip)
{
    ASSERT_TRUE(win_path_media_store_allowed(utest_fixture->dir));

    WCHAR path[MAX_PATH];
    make_path(utest_fixture->dir, L"\u041F\u0440\u0438\u0432\u0435\u0442 "
              L"100%.txt", path);

    BrdMru m;
    brd_mru_init(&m);
    win_mru_load(&m);
    ASSERT_TRUE(touch_path_enc(&m, path, 12, 34, BRD_ENC_CP1251));
    ASSERT_EQ(1u, m.count);
    ASSERT_TRUE(win_mru_save(&m));
    brd_mru_free(&m);

    WCHAR file[MAX_PATH], check[MAX_PATH];
    mru_file(utest_fixture->dir, file);
    ASSERT_TRUE(GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES);

    int k = swprintf(check, MAX_PATH, L"%ls\\mru.ini.*.tmp",
                     utest_fixture->dir);
    ASSERT_TRUE(k > 0 && k < MAX_PATH);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(check, &fd);
    ASSERT_TRUE(h == INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE) FindClose(h);

    BrdMru back;
    brd_mru_init(&back);
    ASSERT_TRUE(win_mru_load(&back));
    ASSERT_EQ(1u, back.count);

    WCHAR stored[MAX_PATH];
    ASSERT_TRUE(win_mru_path_to_wide(back.items[0].path, stored));
    ASSERT_EQ(0, _wcsicmp(stored, path));
    ASSERT_EQ(12, back.items[0].view.caret_row);
    ASSERT_EQ(34, back.items[0].view.caret_col);
    ASSERT_EQ(68u, back.items[0].view.src_off);
    ASSERT_EQ(34u, back.items[0].view.src_line_off);
    ASSERT_FALSE(back.items[0].view.src_at_eol);
    ASSERT_EQ(0, back.items[0].view.caret_affinity);
    ASSERT_EQ(13, back.items[0].view.h_scroll);
    ASSERT_EQ(36, back.items[0].view.v_scroll);
    ASSERT_EQ(BRD_ENC_CP1251, back.items[0].encoding);
    brd_mru_free(&back);
}

UTEST_F(MruFixture, NetworkPathRefusedQuickly)
{
    (void)utest_fixture;
    static const WCHAR *unc = L"\\\\10.255.255.1\\share\\file.txt";
    ASSERT_EQ(WIN_PATH_MEDIA_REMOTE, win_path_media_class(unc));
    ASSERT_FALSE(win_path_media_store_allowed(unc));

    double t0 = test_now_ms();

    BrdMru m;
    brd_mru_init(&m);
    win_mru_load(&m);
    ASSERT_FALSE(win_mru_touch(&m, unc, BRD_ENC_AUTO, NULL, NULL));
    ASSERT_EQ(0u, m.count);
    brd_mru_free(&m);

    double ms = test_now_ms() - t0;
    TIMING_ASSERT(ms < 2000.0);
}

UTEST_F(MruFixture, MediaClasses)
{
    (void)utest_fixture;
    ASSERT_EQ(WIN_PATH_MEDIA_OTHER, win_path_media_class(L""));
    ASSERT_EQ(WIN_PATH_MEDIA_OTHER, win_path_media_class(L"relative.txt"));
    ASSERT_EQ(WIN_PATH_MEDIA_FIXED, win_path_media_class(L"C:\\x.txt"));
    ASSERT_TRUE(win_path_media_store_allowed(L"C:\\x.txt"));
    ASSERT_FALSE(win_path_media_store_allowed(L"\\\\srv\\share\\x.txt"));
    /* both slash forms are UNC: CreateFileW treats //srv as remote too */
    ASSERT_EQ(WIN_PATH_MEDIA_REMOTE,
              win_path_media_class(L"//srv/share/x.txt"));
    ASSERT_FALSE(win_path_media_store_allowed(L"//srv/share/x.txt"));
}

UTEST_F(MruFixture, StatWorthChecking)
{
    (void)utest_fixture;
    ASSERT_FALSE(win_file_stat_worth_checking(L""));
    ASSERT_FALSE(win_file_stat_worth_checking(L"\\\\srv\\share\\x.txt"));
    ASSERT_FALSE(win_file_stat_worth_checking(L"//srv/share/x.txt"));
    ASSERT_FALSE(win_file_stat_worth_checking(
        L"\\\\?\\UNC\\srv\\share\\x.txt"));
    ASSERT_TRUE(win_file_stat_worth_checking(L"\\\\?\\C:\\x.txt"));
    ASSERT_TRUE(win_file_stat_worth_checking(L"C:\\x.txt"));
    ASSERT_TRUE(win_file_stat_worth_checking(L"relative.txt"));
}

UTEST_F(MruFixture, ErrorPolicy)
{
    (void)utest_fixture;
    ASSERT_TRUE(win_mru_error_is_gone(ERROR_FILE_NOT_FOUND));
    ASSERT_TRUE(win_mru_error_is_gone(ERROR_PATH_NOT_FOUND));
    ASSERT_TRUE(win_mru_error_is_gone(ERROR_INVALID_DRIVE));
    ASSERT_TRUE(win_mru_error_is_gone(ERROR_BAD_NETPATH));
    ASSERT_TRUE(win_mru_error_is_gone(ERROR_BAD_NET_NAME));
    ASSERT_FALSE(win_mru_error_is_gone(ERROR_ACCESS_DENIED));
    ASSERT_FALSE(win_mru_error_is_gone(ERROR_SHARING_VIOLATION));
    ASSERT_FALSE(win_mru_error_is_gone(ERROR_NOT_READY));
    ASSERT_FALSE(win_mru_error_is_gone(0));
}

UTEST_F(MruFixture, MergeAcrossInstances)
{
    ASSERT_TRUE(win_path_media_store_allowed(utest_fixture->dir));

    WCHAR a[MAX_PATH], b[MAX_PATH];
    make_path(utest_fixture->dir, L"a.txt", a);
    make_path(utest_fixture->dir, L"b.txt", b);

    BrdMru first;
    brd_mru_init(&first);
    win_mru_load(&first);
    ASSERT_TRUE(touch_path(&first, a, 1, 2));
    ASSERT_TRUE(win_mru_save(&first));
    brd_mru_free(&first);

    BrdMru second;
    brd_mru_init(&second);
    ASSERT_TRUE(win_mru_load(&second));
    ASSERT_EQ(1u, second.count);
    ASSERT_TRUE(touch_path(&second, b, 3, 4));
    ASSERT_TRUE(win_mru_save(&second));
    brd_mru_free(&second);

    BrdMru check;
    brd_mru_init(&check);
    ASSERT_TRUE(win_mru_load(&check));
    ASSERT_EQ(2u, check.count);
    WCHAR top[MAX_PATH];
    ASSERT_TRUE(win_mru_path_to_wide(check.items[0].path, top));
    ASSERT_EQ(0, _wcsicmp(top, b));
    ASSERT_TRUE(win_mru_path_to_wide(check.items[1].path, top));
    ASSERT_EQ(0, _wcsicmp(top, a));
    brd_mru_free(&check);
}

UTEST_F(MruFixture, ForgetKeepsOtherInstanceEntries)
{
    ASSERT_TRUE(win_path_media_store_allowed(utest_fixture->dir));

    WCHAR a[MAX_PATH], b[MAX_PATH];
    make_path(utest_fixture->dir, L"a.txt", a);
    make_path(utest_fixture->dir, L"b.txt", b);

    BrdMru stale;
    brd_mru_init(&stale);
    win_mru_load(&stale);
    ASSERT_TRUE(touch_path(&stale, a, 1, 2));
    ASSERT_TRUE(win_mru_save(&stale));

    BrdMru second;
    brd_mru_init(&second);
    ASSERT_TRUE(win_mru_load(&second));
    ASSERT_TRUE(touch_path(&second, b, 3, 4));
    ASSERT_TRUE(win_mru_save(&second));
    brd_mru_free(&second);

    char ua[WIN_MRU_PATH_UTF8_MAX];
    ASSERT_TRUE(wide_to_utf8_test(a, ua, sizeof ua));
    ASSERT_TRUE(win_mru_forget(&stale, ua));
    brd_mru_free(&stale);

    BrdMru check;
    brd_mru_init(&check);
    ASSERT_TRUE(win_mru_load(&check));
    ASSERT_EQ(1u, check.count);
    WCHAR top[MAX_PATH];
    ASSERT_TRUE(win_mru_path_to_wide(check.items[0].path, top));
    ASSERT_EQ(0, _wcsicmp(top, b));
    brd_mru_free(&check);
}

UTEST_F(MruFixture, ExactClearPersists)
{
    ASSERT_TRUE(win_path_media_store_allowed(utest_fixture->dir));

    WCHAR a[MAX_PATH];
    make_path(utest_fixture->dir, L"a.txt", a);

    BrdMru m;
    brd_mru_init(&m);
    win_mru_load(&m);
    ASSERT_TRUE(touch_path(&m, a, 0, 0));
    ASSERT_TRUE(win_mru_save(&m));

    ASSERT_TRUE(win_mru_clear(&m));

    BrdMru check;
    brd_mru_init(&check);
    ASSERT_TRUE(win_mru_load(&check));
    ASSERT_EQ(0u, check.count);
    brd_mru_free(&check);
    brd_mru_free(&m);
}

UTEST_F(MruFixture, CorruptFileSelfHeals)
{
    ASSERT_TRUE(win_path_media_store_allowed(utest_fixture->dir));

    WCHAR file[MAX_PATH], a[MAX_PATH];
    mru_file(utest_fixture->dir, file);
    make_path(utest_fixture->dir, L"a.txt", a);
    ASSERT_TRUE(write_text_file(file, "not a settings file\n"));

    BrdMru m;
    brd_mru_init(&m);
    ASSERT_FALSE(win_mru_load(&m));
    ASSERT_EQ(0u, m.count);

    ASSERT_TRUE(touch_path(&m, a, 5, 6));
    ASSERT_TRUE(win_mru_save(&m));
    brd_mru_free(&m);

    BrdMru check;
    brd_mru_init(&check);
    ASSERT_TRUE(win_mru_load(&check));
    ASSERT_EQ(1u, check.count);
    brd_mru_free(&check);
}

UTEST_F(MruFixture, V5FileIsRejected)
{
    ASSERT_TRUE(win_path_media_store_allowed(utest_fixture->dir));

    WCHAR file[MAX_PATH], a[MAX_PATH];
    mru_file(utest_fixture->dir, file);
    make_path(utest_fixture->dir, L"a.txt", a);
    ASSERT_TRUE(write_text_file(
        file,
        "version=5\n[recent]\n"
        "0000000000000005\t1\t2\t3\t4\t5\tC:\\old.txt\n"));

    BrdMru m;
    brd_mru_init(&m);
    ASSERT_FALSE(win_mru_load(&m));
    ASSERT_EQ(0u, m.count);

    ASSERT_TRUE(touch_path(&m, a, 1, 2));
    ASSERT_TRUE(win_mru_save(&m));
    brd_mru_free(&m);

    BrdMru check;
    brd_mru_init(&check);
    ASSERT_TRUE(win_mru_load(&check));
    ASSERT_EQ(1u, check.count);
    ASSERT_EQ(BRD_ENC_AUTO, check.items[0].encoding);
    brd_mru_free(&check);
}

UTEST_F(MruFixture, CaptureOnlyUpdatesExisting)
{
    ASSERT_TRUE(win_path_media_store_allowed(utest_fixture->dir));

    WCHAR a[MAX_PATH];
    make_path(utest_fixture->dir, L"a.txt", a);

    BrdMru m;
    brd_mru_init(&m);
    win_mru_load(&m);

    BrdViewPersist v = make_view(9, 9);
    ASSERT_FALSE(win_mru_capture_entry(&m, a, BRD_ENC_AUTO, NULL, &v));
    ASSERT_EQ(0u, m.count);

    ASSERT_TRUE(touch_path(&m, a, 1, 1));
    v = make_view(42, 43);
    ASSERT_TRUE(win_mru_capture_entry(&m, a, BRD_ENC_CP866, NULL, &v));
    ASSERT_EQ(1u, m.count);
    ASSERT_EQ(42, m.items[0].view.caret_row);
    ASSERT_EQ(43, m.items[0].view.caret_col);
    ASSERT_EQ(BRD_ENC_CP866, m.items[0].encoding);

    brd_mru_free(&m);
}

UTEST_F(MruFixture, LoadCollapsesLegacyCase)
{
    ASSERT_TRUE(win_path_media_store_allowed(utest_fixture->dir));

    BrdMru legacy;
    brd_mru_init(&legacy);
    ASSERT_TRUE(brd_mru_touch(&legacy, "C:\\FOO.TXT", NULL));
    ASSERT_TRUE(brd_mru_touch(&legacy, "C:\\foo.txt", NULL));
    ASSERT_EQ(2u, legacy.count);
    ASSERT_TRUE(write_list_file(utest_fixture->dir, &legacy));
    brd_mru_free(&legacy);

    BrdMru m;
    brd_mru_init(&m);
    ASSERT_TRUE(win_mru_load(&m));
    ASSERT_EQ(1u, m.count);
    ASSERT_STREQ("C:\\foo.txt", m.items[0].path);
    brd_mru_free(&m);
}

UTEST_F(MruFixture, TouchCollapsesCyrillicCase)
{
    ASSERT_TRUE(win_path_media_store_allowed(utest_fixture->dir));

    WCHAR upper[MAX_PATH], lower[MAX_PATH];
    make_path(utest_fixture->dir, L"\u041F\u0440\u0438\u0432\u0435\u0442.txt",
              upper);
    make_path(utest_fixture->dir, L"\u043F\u0440\u0438\u0432\u0435\u0442.txt",
              lower);
    ASSERT_TRUE(write_text_file(upper, "x"));

    BrdMru m;
    brd_mru_init(&m);
    win_mru_load(&m);
    ASSERT_TRUE(touch_path(&m, upper, 1, 2));
    ASSERT_TRUE(touch_path(&m, lower, 3, 4));
    ASSERT_EQ(1u, m.count);
    ASSERT_EQ(3, m.items[0].view.caret_row);

    WCHAR lexical[MAX_PATH];
    char expect[WIN_MRU_PATH_UTF8_MAX];
    ASSERT_TRUE(win_path_lexical(lower, lexical));
    ASSERT_TRUE(wide_to_utf8_test(lexical, expect, sizeof expect));
    ASSERT_STREQ(expect, m.items[0].path);
    brd_mru_free(&m);
}

UTEST_F(MruFixture, LoadKeepsRemoteEntriesQuickly)
{
    BrdMru legacy;
    brd_mru_init(&legacy);
    ASSERT_TRUE(brd_mru_touch(&legacy,
                              "\\\\10.255.255.1\\share\\file.txt", NULL));
    ASSERT_TRUE(brd_mru_touch(&legacy, "C:\\bred4-missing\\gone.txt", NULL));
    ASSERT_TRUE(write_list_file(utest_fixture->dir, &legacy));
    brd_mru_free(&legacy);

    double t0 = test_now_ms();
    BrdMru m;
    brd_mru_init(&m);
    ASSERT_TRUE(win_mru_load(&m));
    double ms = test_now_ms() - t0;

    ASSERT_EQ(2u, m.count);
    ASSERT_STREQ("C:\\bred4-missing\\gone.txt", m.items[0].path);
    ASSERT_STREQ("\\\\10.255.255.1\\share\\file.txt", m.items[1].path);

    TIMING_ASSERT(ms < 2000.0);
    brd_mru_free(&m);
}

UTEST_F(MruFixture, TouchWorksAfterTheFileIsGone)
{
    ASSERT_TRUE(win_path_media_store_allowed(utest_fixture->dir));

    WCHAR path[MAX_PATH];
    make_path(utest_fixture->dir, L"gone.txt", path);
    ASSERT_TRUE(write_text_file(path, "x"));

    BrdMru m;
    brd_mru_init(&m);
    win_mru_load(&m);
    ASSERT_TRUE(touch_path(&m, path, 1, 2));
    ASSERT_TRUE(DeleteFileW(path));
    ASSERT_TRUE(touch_path(&m, path, 5, 6));
    ASSERT_EQ(1u, m.count);
    ASSERT_EQ(5, m.items[0].view.caret_row);
    ASSERT_EQ(6, m.items[0].view.caret_col);
    brd_mru_free(&m);
}

UTEST_F(MruFixture, SaveDoesNotProbeListedPaths)
{
    BrdMru legacy;
    brd_mru_init(&legacy);
    ASSERT_TRUE(brd_mru_touch(&legacy,
                              "\\\\10.255.255.1\\share\\file.txt", NULL));
    ASSERT_TRUE(brd_mru_touch(&legacy, "C:\\bred4-missing\\gone.txt", NULL));
    ASSERT_TRUE(write_list_file(utest_fixture->dir, &legacy));
    brd_mru_free(&legacy);

    BrdMru m;
    brd_mru_init(&m);
    ASSERT_TRUE(win_mru_load(&m));
    ASSERT_EQ(2u, m.count);

    double t0 = test_now_ms();
    bool saved = win_mru_save(&m);
    double ms = test_now_ms() - t0;

    ASSERT_TRUE(saved);
    ASSERT_EQ(2u, m.count);
    TIMING_ASSERT(ms < 2000.0);
    brd_mru_free(&m);
}

UTEST(MruStateDir, NestedOverrideCreatesParents)
{
    WCHAR tmp[MAX_PATH], base[MAX_PATH], nested[MAX_PATH], file[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    ASSERT_TRUE(n > 0 && n < MAX_PATH);
    int k = swprintf(base, MAX_PATH, L"%lsbred4_mru_nested_%lu",
                     tmp, (unsigned long)GetCurrentProcessId());
    ASSERT_TRUE(k > 0 && k < MAX_PATH);
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(base));

    k = swprintf(nested, MAX_PATH, L"%ls\\missing\\cfg", base);
    ASSERT_TRUE(k > 0 && k < MAX_PATH);
    ASSERT_TRUE(SetEnvironmentVariableW(BRED4_SETTINGS_DIR_ENV, nested));

    BrdMru m;
    brd_mru_init(&m);
    WCHAR entry[MAX_PATH];
    ASSERT_TRUE(swprintf(entry, MAX_PATH, L"%ls\\seed.txt", base) > 0);
    ASSERT_TRUE(touch_path_enc(&m, entry, 1, 2, BRD_ENC_AUTO));
    ASSERT_TRUE(win_mru_save(&m));
    brd_mru_free(&m);

    ASSERT_TRUE(swprintf(file, MAX_PATH, L"%ls\\mru.ini", nested) > 0);
    DWORD attrs = GetFileAttributesW(file);
    ASSERT_TRUE(attrs != INVALID_FILE_ATTRIBUTES);
    ASSERT_TRUE((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0);

    ASSERT_TRUE(DeleteFileW(file));
    WCHAR missing[MAX_PATH];
    ASSERT_TRUE(swprintf(missing, MAX_PATH, L"%ls\\missing", base) > 0);
    ASSERT_TRUE(RemoveDirectoryW(nested));
    ASSERT_TRUE(RemoveDirectoryW(missing));
    ASSERT_TRUE(RemoveDirectoryW(base));
    ASSERT_TRUE(SetEnvironmentVariableW(BRED4_SETTINGS_DIR_ENV, NULL));
}

UTEST(MruSlotLabel, OneBasedThenLetters)
{
    ASSERT_EQ(L'1', win_mru_slot_label(0));
    ASSERT_EQ(L'9', win_mru_slot_label(8));
    ASSERT_EQ(L'a', win_mru_slot_label(9));
    ASSERT_EQ(L'g', win_mru_slot_label(15));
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
