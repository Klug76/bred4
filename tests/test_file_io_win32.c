#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_file_io_win32.c — atomic save on a real volume: ReplaceFileW
 * keeps the old file object's creation time and alternate data streams
 * (Mark-of-the-Web), a hard-linked target is written in place so the other
 * names follow, and a failed save leaves the original bytes untouched.
 */

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include "utest.h"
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

struct IoFixture {
    WCHAR dir[MAX_PATH];
};

/* A volume without ADS/hard links skips a case; the process then exits 77
 * so a release gate can see it (SKIP_RETURN_CODE in CMake). */
static bool g_skip;

UTEST_F_SETUP(IoFixture)
{
    win_file_debug_set_version_hook(NULL);
    win_file_debug_set_move_hook(NULL);
    win_file_debug_set_reboot_delete_hook(NULL);
    win_file_debug_set_old_delete_fail(0);
    win_file_debug_set_write_fail_after(-1);
    WCHAR tmp[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    ASSERT_TRUE(n > 0 && n < MAX_PATH);

    static unsigned seq;
    int k = swprintf(utest_fixture->dir, MAX_PATH, L"%lsbred4_io_%lu_%u",
                     tmp, (unsigned long)GetCurrentProcessId(), ++seq);
    ASSERT_TRUE(k > 0 && k < MAX_PATH);
    if (!CreateDirectoryW(utest_fixture->dir, NULL))
        ASSERT_EQ((DWORD)ERROR_ALREADY_EXISTS, GetLastError());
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

UTEST_F_TEARDOWN(IoFixture)
{
    (void)utest_result;
    win_file_debug_set_version_hook(NULL);
    win_file_debug_set_move_hook(NULL);
    win_file_debug_set_reboot_delete_hook(NULL);
    win_file_debug_set_old_delete_fail(0);
    win_file_debug_set_write_fail_after(-1);
    remove_tree(utest_fixture->dir);
}

static bool path_in(const WCHAR *dir, const WCHAR *name,
                    WCHAR out[MAX_PATH])
{
    int k = swprintf(out, MAX_PATH, L"%ls\\%ls", dir, name);
    return k > 0 && k < MAX_PATH;
}

static bool write_all(const WCHAR *path, const char *text)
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

static bool read_all(const WCHAR *path, char *buf, size_t cap,
                     size_t *out_len)
{
    *out_len = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    bool ok = ReadFile(h, buf, (DWORD)(cap - 1), &got, NULL) != FALSE;
    CloseHandle(h);
    if (!ok) return false;
    buf[got] = 0;
    *out_len = got;
    return true;
}

static bool stream_write(const WCHAR *path, const WCHAR *stream,
                         const char *text)
{
    WCHAR full[MAX_PATH];
    int k = swprintf(full, MAX_PATH, L"%ls%ls", path, stream);
    if (k <= 0 || k >= MAX_PATH) return false;
    return write_all(full, text);
}

static bool stream_read(const WCHAR *path, const WCHAR *stream,
                        char *buf, size_t cap, size_t *out_len)
{
    WCHAR full[MAX_PATH];
    int k = swprintf(full, MAX_PATH, L"%ls%ls", path, stream);
    if (k <= 0 || k >= MAX_PATH) return false;
    return read_all(full, buf, cap, out_len);
}

static unsigned count_spec(const WCHAR *dir, const WCHAR *spec)
{
    WCHAR pattern[MAX_PATH];
    if (swprintf(pattern, MAX_PATH, L"%ls\\%ls", dir, spec) <= 0) return 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    unsigned count = 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) count++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return count;
}

static bool creation_time(const WCHAR *path, FILETIME *out)
{
    HANDLE h = CreateFileW(path, 0,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = GetFileTime(h, out, NULL, NULL) != FALSE;
    CloseHandle(h);
    return ok;
}

static unsigned long link_count(const WCHAR *path)
{
    HANDLE h = CreateFileW(path, 0,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION fi;
    unsigned long n = GetFileInformationByHandle(h, &fi)
                    ? fi.nNumberOfLinks : 0;
    CloseHandle(h);
    return n;
}

UTEST_F(IoFixture, AtomicSaveReplacesContent)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"doc.txt", p));
    ASSERT_TRUE(write_all(p, "old"));

    FILETIME before;
    ASSERT_TRUE(creation_time(p, &before));

    ASSERT_TRUE(win_file_write_atomic(p, (const uint8_t *)"new text", 8,
                                      NULL));

    char buf[64];
    size_t len = 0;
    ASSERT_TRUE(read_all(p, buf, sizeof buf, &len));
    ASSERT_EQ(8u, len);
    ASSERT_TRUE(memcmp(buf, "new text", 8) == 0);
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"*.tmp"));

    /* ReplaceFileW reuses the file object's identity; delete+rename would
     * give the new contents a fresh creation time */
    FILETIME after;
    ASSERT_TRUE(creation_time(p, &after));
    ASSERT_EQ(0, CompareFileTime(&before, &after));
}

UTEST_F(IoFixture, AtomicSaveLeavesUserTmpAlone)
{
    WCHAR p[MAX_PATH], user_tmp[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"doc.txt", p));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"doc.txt.tmp", user_tmp));
    ASSERT_TRUE(write_all(p, "old"));
    ASSERT_TRUE(write_all(user_tmp, "user data"));

    ASSERT_TRUE(win_file_write_atomic(p, (const uint8_t *)"new", 3, NULL));

    char buf[64];
    size_t len = 0;
    ASSERT_TRUE(read_all(p, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "new", 3) == 0);
    ASSERT_TRUE(read_all(user_tmp, buf, sizeof buf, &len));
    ASSERT_EQ(9u, len);
    ASSERT_TRUE(memcmp(buf, "user data", 9) == 0);
    ASSERT_EQ(1u, count_spec(utest_fixture->dir, L"*.tmp"));
}

UTEST_F(IoFixture, EnsureDirCreatesMissingParents)
{
    WCHAR tree[MAX_PATH], nested[MAX_PATH], leaf[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"tree", tree));
    ASSERT_TRUE(swprintf(nested, MAX_PATH, L"%ls\\nested", tree) > 0);
    ASSERT_TRUE(swprintf(leaf, MAX_PATH, L"%ls\\cfg", nested) > 0);
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(tree));

    ASSERT_TRUE(win_file_dir_ensure(leaf));
    DWORD attrs = GetFileAttributesW(leaf);
    ASSERT_TRUE(attrs != INVALID_FILE_ATTRIBUTES);
    ASSERT_TRUE((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0);
    ASSERT_TRUE(win_file_dir_ensure(leaf));

    WCHAR file[MAX_PATH], under[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"plain.txt", file));
    ASSERT_TRUE(write_all(file, "x"));
    ASSERT_TRUE(swprintf(under, MAX_PATH, L"%ls\\child", file) > 0);
    ASSERT_FALSE(win_file_dir_ensure(under));

    ASSERT_TRUE(RemoveDirectoryW(leaf));
    ASSERT_TRUE(RemoveDirectoryW(nested));
    ASSERT_TRUE(RemoveDirectoryW(tree));
    ASSERT_TRUE(DeleteFileW(file));
}

UTEST_F(IoFixture, AtomicSaveCreatesNewFile)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"fresh.txt", p));
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(p));

    ASSERT_TRUE(win_file_write_atomic(p, (const uint8_t *)"hello", 5, NULL));

    char buf[64];
    size_t len = 0;
    ASSERT_TRUE(read_all(p, buf, sizeof buf, &len));
    ASSERT_EQ(5u, len);
    ASSERT_TRUE(memcmp(buf, "hello", 5) == 0);
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"*.tmp"));
}

UTEST_F(IoFixture, AtomicSaveKeepsMotwStream)
{
    static const char motw[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"downloaded.txt", p));
    ASSERT_TRUE(write_all(p, "old"));
    if (!stream_write(p, L":Zone.Identifier", motw)) {
        g_skip = true;
        UTEST_SKIP("volume has no alternate data streams");
    }

    ASSERT_TRUE(win_file_write_atomic(p, (const uint8_t *)"new", 3, NULL));

    char buf[128];
    size_t len = 0;
    ASSERT_TRUE(stream_read(p, L":Zone.Identifier", buf, sizeof buf, &len));
    ASSERT_EQ((size_t)(sizeof motw - 1), len);
    ASSERT_TRUE(memcmp(buf, motw, sizeof motw - 1) == 0);
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"*.tmp"));
}

UTEST_F(IoFixture, AtomicSaveKeepsHardLinks)
{
    WCHAR p[MAX_PATH], link[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"linked.txt", p));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"other-name.txt", link));
    ASSERT_TRUE(write_all(p, "old"));
    DeleteFileW(link);
    if (!CreateHardLinkW(link, p, NULL)) {
        g_skip = true;
        UTEST_SKIP("volume has no hard links");
    }
    ASSERT_EQ(2ul, link_count(p));

    ASSERT_TRUE(win_file_write_atomic(p, (const uint8_t *)"new", 3, NULL));

    char buf[64];
    size_t len = 0;
    ASSERT_TRUE(read_all(p, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "new", 3) == 0);
    /* a replacement would be a new file object: the second name would keep
     * the old contents and the link count would drop to one */
    ASSERT_TRUE(read_all(link, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "new", 3) == 0);
    ASSERT_EQ(2ul, link_count(p));
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"*.tmp"));
}

UTEST_F(IoFixture, AtomicSaveFailureKeepsOriginal)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"busy.txt", p));
    ASSERT_TRUE(write_all(p, "old"));

    /* no sharing: the replace step cannot swap the target */
    HANDLE hold = CreateFileW(p, GENERIC_READ, 0, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_TRUE(hold != INVALID_HANDLE_VALUE);
    DWORD err = 0;
    ASSERT_FALSE(win_file_write_atomic(p, (const uint8_t *)"new text", 8,
                                       &err));
    ASSERT_EQ((DWORD)ERROR_SHARING_VIOLATION, err);
    CloseHandle(hold);

    char buf[64];
    size_t len = 0;
    ASSERT_TRUE(read_all(p, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "old", 3) == 0);
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"*.tmp"));

    /* the failed attempt must not poison the next save */
    ASSERT_TRUE(win_file_write_atomic(p, (const uint8_t *)"new text", 8,
                                      NULL));
    ASSERT_TRUE(read_all(p, buf, sizeof buf, &len));
    ASSERT_EQ(8u, len);
    ASSERT_TRUE(memcmp(buf, "new text", 8) == 0);
}

static int g_commit_replace_calls;
static int g_commit_move_calls;
static BOOL g_commit_replace_ok;
static BOOL g_commit_move_ok;
static DWORD g_commit_replace_err;
static DWORD g_commit_move_err;

static BOOL commit_fake_replace(const WCHAR *target, const WCHAR *temp,
                                DWORD flags)
{
    (void)target;
    (void)temp;
    (void)flags;
    g_commit_replace_calls++;
    if (!g_commit_replace_ok) SetLastError(g_commit_replace_err);
    return g_commit_replace_ok;
}

static BOOL commit_fake_move(const WCHAR *temp, const WCHAR *target,
                             DWORD flags)
{
    (void)temp;
    (void)target;
    (void)flags;
    g_commit_move_calls++;
    if (!g_commit_move_ok) SetLastError(g_commit_move_err);
    return g_commit_move_ok;
}

static const WinFileCommitOps k_commit_fake_ops = {
    commit_fake_replace, commit_fake_move
};

static void commit_fake_reset(void)
{
    g_commit_replace_calls = 0;
    g_commit_move_calls = 0;
    g_commit_replace_ok = TRUE;
    g_commit_move_ok = TRUE;
    g_commit_replace_err = 0;
    g_commit_move_err = 0;
}

UTEST_F(IoFixture, CommitFallsBackToMove)
{
    WCHAR p[MAX_PATH], t[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"target.txt", p));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"temp.tmp", t));
    ASSERT_TRUE(write_all(p, "old"));
    ASSERT_TRUE(write_all(t, "new"));

    commit_fake_reset();
    g_commit_replace_ok = FALSE;
    g_commit_replace_err = ERROR_NOT_SUPPORTED;
    DWORD err = 0;
    ASSERT_TRUE(win_file_commit_temp(t, p, &k_commit_fake_ops, true, &err));
    ASSERT_EQ(0u, err);
    ASSERT_EQ(1, g_commit_replace_calls);
    ASSERT_EQ(1, g_commit_move_calls);

    DeleteFileW(t);
    DeleteFileW(p);
}

UTEST_F(IoFixture, CommitReplaceSuccessSkipsMove)
{
    WCHAR p[MAX_PATH], t[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"target.txt", p));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"temp.tmp", t));
    ASSERT_TRUE(write_all(p, "old"));
    ASSERT_TRUE(write_all(t, "new"));

    commit_fake_reset();
    DWORD err = 0;
    ASSERT_TRUE(win_file_commit_temp(t, p, &k_commit_fake_ops, true, &err));
    ASSERT_EQ(0u, err);
    ASSERT_EQ(1, g_commit_replace_calls);
    ASSERT_EQ(0, g_commit_move_calls);

    DeleteFileW(t);
    DeleteFileW(p);
}

UTEST_F(IoFixture, CommitNoTargetUsesMove)
{
    WCHAR p[MAX_PATH], t[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"target.txt", p));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"temp.tmp", t));
    ASSERT_TRUE(write_all(t, "new"));

    commit_fake_reset();
    DWORD err = 0;
    ASSERT_TRUE(win_file_commit_temp(t, p, &k_commit_fake_ops, true, &err));
    ASSERT_EQ(0u, err);
    ASSERT_EQ(0, g_commit_replace_calls);
    ASSERT_EQ(1, g_commit_move_calls);

    DeleteFileW(t);
}

UTEST_F(IoFixture, CommitBothFailKeepsTargetAndDropsTemp)
{
    WCHAR p[MAX_PATH], t[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"target.txt", p));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"temp.tmp", t));
    ASSERT_TRUE(write_all(p, "old"));
    ASSERT_TRUE(write_all(t, "new"));

    commit_fake_reset();
    g_commit_replace_ok = FALSE;
    g_commit_replace_err = ERROR_NOT_SUPPORTED;
    g_commit_move_ok = FALSE;
    g_commit_move_err = ERROR_ACCESS_DENIED;
    DWORD err = 0;
    ASSERT_FALSE(win_file_commit_temp(t, p, &k_commit_fake_ops, true, &err));
    ASSERT_EQ((DWORD)ERROR_NOT_SUPPORTED, err);
    ASSERT_EQ(1, g_commit_replace_calls);
    ASSERT_EQ(1, g_commit_move_calls);

    char buf[8];
    size_t len = 0;
    ASSERT_TRUE(read_all(p, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "old", 3) == 0);
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(t));

    DeleteFileW(p);
}

UTEST_F(IoFixture, CommitBothFailTempPolicyUsesMove)
{
    WCHAR p[MAX_PATH], t[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"target.txt", p));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"temp.tmp", t));
    ASSERT_TRUE(write_all(p, "old"));
    ASSERT_TRUE(write_all(t, "new"));

    commit_fake_reset();
    g_commit_replace_ok = FALSE;
    g_commit_replace_err = ERROR_NOT_SUPPORTED;
    g_commit_move_ok = FALSE;
    g_commit_move_err = ERROR_ACCESS_DENIED;
    DWORD err = 0;
    ASSERT_FALSE(win_file_commit_temp(t, p, &k_commit_fake_ops, false, &err));
    ASSERT_EQ((DWORD)ERROR_ACCESS_DENIED, err);
    ASSERT_EQ(1, g_commit_replace_calls);
    ASSERT_EQ(1, g_commit_move_calls);
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(t));

    DeleteFileW(p);
}

UTEST_F(IoFixture, PathAbsoluteLexical)
{
    (void)utest_fixture;
    ASSERT_TRUE(win_path_is_absolute_lexical(L"C:\\dir\\file.txt"));
    ASSERT_TRUE(win_path_is_absolute_lexical(L"c:/dir/file.txt"));
    ASSERT_TRUE(win_path_is_absolute_lexical(L"\\\\server\\share\\file.txt"));
    ASSERT_FALSE(win_path_is_absolute_lexical(L""));
    ASSERT_FALSE(win_path_is_absolute_lexical(L"rel.txt"));
    ASSERT_FALSE(win_path_is_absolute_lexical(L"C:rel.txt"));
    ASSERT_FALSE(win_path_is_absolute_lexical(L"\\rel.txt"));
    ASSERT_FALSE(win_path_is_absolute_lexical(L"\\\\.\\pipe\\x"));
    ASSERT_FALSE(win_path_is_absolute_lexical(L"\\\\?\\C:\\dir"));
}

UTEST(PathBrief, KeepsHeadAndTail)
{
    WCHAR out[MAX_PATH];

    win_path_brief(L"C:\\a\\b\\short.txt", 64, out);
    ASSERT_EQ(0, wcscmp(out, L"C:\\a\\b\\short.txt"));

    /* The middle is dropped as "..." but the head keeps whole leading
     * directories plus a piece of the next one, and the tail keeps the
     * file name with its nearest directories. */
    WCHAR path[MAX_PATH] = L"e:\\project\\sampleproj1\\Assets\\"
                           L"WebGLTemplates\\SampleApp01\\index.html";
    win_path_brief(path, 64, out);
    ASSERT_TRUE(wcslen(out) <= 64);
    ASSERT_TRUE(wcsstr(out, L"WebGLTem...") != NULL);
    ASSERT_TRUE(wcsstr(out, L"SampleApp01\\index.html") != NULL);
    ASSERT_EQ(0, wcsncmp(out, L"e:\\project\\sampleproj1\\Assets\\", 30));

    WCHAR deep[MAX_PATH] = L"C:\\";
    for (int i = 0; i < 14; i++) {
        WCHAR comp[16];
        swprintf(comp, ARRAYSIZE(comp), L"dir%02d\\", i);
        wcscat(deep, comp);
    }
    wcscat(deep, L"file.txt");
    win_path_brief(deep, 64, out);
    ASSERT_TRUE(wcslen(out) <= 64);
    ASSERT_TRUE(wcsstr(out, L"...") != NULL);
    ASSERT_TRUE(wcsstr(out, L"dir10\\dir11\\dir12\\dir13\\file.txt") != NULL);
    ASSERT_TRUE(wcsstr(out, L"dir03\\d...") != NULL);

    WCHAR unc[MAX_PATH] = L"\\\\server\\share\\";
    for (int i = 0; i < 8; i++) wcscat(unc, L"directory\\");
    wcscat(unc, L"file.txt");
    win_path_brief(unc, 64, out);
    ASSERT_TRUE(wcslen(out) <= 64);
    ASSERT_EQ(0, wcsncmp(out, L"\\\\server\\share\\", 15));
    ASSERT_TRUE(wcsstr(out, L"file.txt") != NULL);

    /* A leaf longer than the whole budget is cut from the left, so the
     * extension survives. */
    WCHAR leaf[MAX_PATH] = L"C:\\";
    for (int i = 0; i < 200; i++) wcscat(leaf, L"x");
    wcscat(leaf, L".txt");
    win_path_brief(leaf, 64, out);
    ASSERT_TRUE(wcslen(out) <= 64);
    ASSERT_EQ(0, wcsncmp(out, L"C:\\...\\", 7));
    ASSERT_TRUE(wcsstr(out, L".txt") != NULL);

    win_path_brief(L"C:\\dir\\file.txt", 10, out);
    ASSERT_TRUE(wcslen(out) <= 10);
    ASSERT_TRUE(wcsstr(out, L"txt") != NULL);
}

UTEST(FileError, TextMapsCommonCodes)
{
    WCHAR text[128];
    win_file_error_text(ERROR_FILE_NOT_FOUND, text, ARRAYSIZE(text));
    ASSERT_EQ(0, wcscmp(text, L"file not found"));
    win_file_error_text(ERROR_ACCESS_DENIED, text, ARRAYSIZE(text));
    ASSERT_EQ(0, wcscmp(text, L"access is denied"));
    win_file_error_text(ERROR_SHARING_VIOLATION, text, ARRAYSIZE(text));
    ASSERT_EQ(0, wcscmp(text, L"the file is in use by another program"));
    win_file_error_text(ERROR_DISK_FULL, text, ARRAYSIZE(text));
    ASSERT_EQ(0, wcscmp(text, L"the disk is full"));
    win_file_error_text(ERROR_FILE_TOO_LARGE, text, ARRAYSIZE(text));
    ASSERT_EQ(0, wcscmp(text, L"the file is too large"));

    ASSERT_EQ(BRD_FILE_ERR_IN_USE,
              (int)win_file_error_kind(ERROR_SHARING_VIOLATION));
    ASSERT_EQ(0, strcmp(win_file_error_tag(ERROR_SHARING_VIOLATION),
                        "in_use"));
    ASSERT_EQ(BRD_FILE_ERR_OUT_OF_MEMORY,
              (int)win_file_error_kind(ERROR_NOT_ENOUGH_MEMORY));
}

UTEST(FileError, UnknownCodeKeepsNumber)
{
    WCHAR text[128];
    win_file_error_text(12345, text, ARRAYSIZE(text));
    ASSERT_EQ(0, wcscmp(text, L"system error 12345"));
    ASSERT_EQ(BRD_FILE_ERR_OTHER, (int)win_file_error_kind(12345));
    ASSERT_TRUE(win_file_error_tag(12345) == NULL);
}

UTEST(FileError, MessagePutsReasonBeforePath)
{
    WCHAR msg[MAX_PATH + 32];
    win_file_error_message(L"Cannot open file", L"C:\\dir\\file.txt",
                           ERROR_SHARING_VIOLATION, msg, ARRAYSIZE(msg));
    ASSERT_EQ(0, wcscmp(msg, L"Cannot open file "
                             L"(the file is in use by another program): "
                             L"C:\\dir\\file.txt"));
}

UTEST(FileError, MessageBriefsLongPath)
{
    WCHAR path[MAX_PATH] = L"C:\\";
    for (int i = 0; i < 12; i++) wcscat(path, L"directory\\");
    wcscat(path, L"leaf.txt");

    WCHAR msg[80];
    win_file_error_message(L"Cannot save file", path, ERROR_ACCESS_DENIED,
                           msg, ARRAYSIZE(msg));
    ASSERT_TRUE(wcslen(msg) < ARRAYSIZE(msg));
    ASSERT_TRUE(wcsstr(msg, L"access is denied") != NULL);
    ASSERT_TRUE(wcsstr(msg, L"leaf.txt") != NULL);
}

UTEST_F(IoFixture, ReadMissingFileReportsNotFound)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"missing.txt", p));

    uint8_t *buf = NULL;
    size_t len = 0;
    DWORD err = 0;
    ASSERT_FALSE(win_file_read_bytes(p, &buf, &len, NULL, &err));
    ASSERT_TRUE(buf == NULL);
    ASSERT_EQ((DWORD)ERROR_FILE_NOT_FOUND, err);
    ASSERT_EQ(BRD_FILE_ERR_NOT_FOUND, (int)win_file_error_kind(err));
}

UTEST_F(IoFixture, ReadLockedFileReportsSharingViolation)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"locked.txt", p));
    ASSERT_TRUE(write_all(p, "payload"));

    HANDLE hold = CreateFileW(p, GENERIC_READ, 0, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_TRUE(hold != INVALID_HANDLE_VALUE);

    uint8_t *buf = NULL;
    size_t len = 0;
    DWORD err = 0;
    ASSERT_FALSE(win_file_read_bytes(p, &buf, &len, NULL, &err));
    ASSERT_EQ((DWORD)ERROR_SHARING_VIOLATION, err);
    ASSERT_EQ(BRD_FILE_ERR_IN_USE, (int)win_file_error_kind(err));
    CloseHandle(hold);
}

UTEST_F(IoFixture, ReadCappedRefusesBeforeAllocating)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"capped.txt", p));
    ASSERT_TRUE(write_all(p, "123456789"));

    uint8_t *buf = (uint8_t *)1;
    size_t len = 99;
    DWORD err = 0;
    ASSERT_FALSE(win_file_read_bytes_capped(p, 8, &buf, &len, NULL, &err));
    ASSERT_TRUE(buf == NULL);
    ASSERT_EQ(0u, len);
    ASSERT_EQ((DWORD)ERROR_FILE_TOO_LARGE, err);
    ASSERT_EQ(BRD_FILE_ERR_TOO_LARGE, (int)win_file_error_kind(err));

    err = 0;
    ASSERT_TRUE(win_file_read_bytes_capped(p, 9, &buf, &len, NULL, &err));
    ASSERT_TRUE(buf != NULL);
    ASSERT_EQ(9u, len);
    ASSERT_EQ(0u, err);
    ASSERT_TRUE(memcmp(buf, "123456789", 9) == 0);
    free(buf);

    /* the unlimited wrapper still reads the same file */
    buf = NULL;
    len = 0;
    ASSERT_TRUE(win_file_read_bytes(p, &buf, &len, NULL, NULL));
    ASSERT_EQ(9u, len);
    free(buf);
}

UTEST_F(IoFixture, TempOutputReserveCommitDiscard)
{
    WCHAR target[MAX_PATH], tmp[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"out.pdf", target));

    DWORD err = 0;
    ASSERT_TRUE(win_file_temp_reserve(target, tmp, &err));
    ASSERT_EQ(0u, err);
    ASSERT_TRUE(wcsncmp(tmp, target, wcslen(target)) == 0);
    ASSERT_TRUE(wcsstr(tmp, L".tmp") != NULL);
    WinFileStat st;
    ASSERT_TRUE(win_file_stat_ex(tmp, &st));
    ASSERT_TRUE(st.exists);
    ASSERT_EQ((size_t)0, st.size);

    /* the producer writes the temp itself; the commit installs it */
    ASSERT_TRUE(write_all(tmp, "pdf-bytes"));
    ASSERT_TRUE(win_file_temp_commit(tmp, target, &err));
    ASSERT_EQ(0u, err);
    ASSERT_FALSE(win_file_stat(tmp).exists);
    char buf[64];
    size_t len = 0;
    ASSERT_TRUE(read_all(target, buf, sizeof buf, &len));
    ASSERT_EQ(9u, len);
    ASSERT_TRUE(memcmp(buf, "pdf-bytes", 9) == 0);

    /* a second job replaces the existing target */
    ASSERT_TRUE(win_file_temp_reserve(target, tmp, &err));
    ASSERT_TRUE(write_all(tmp, "new-pdf"));
    ASSERT_TRUE(win_file_temp_commit(tmp, target, &err));
    ASSERT_EQ(0u, err);
    len = 0;
    ASSERT_TRUE(read_all(target, buf, sizeof buf, &len));
    ASSERT_EQ(7u, len);
    ASSERT_TRUE(memcmp(buf, "new-pdf", 7) == 0);

    ASSERT_TRUE(win_file_temp_reserve(target, tmp, &err));
    ASSERT_TRUE(win_file_stat(tmp).exists);
    win_file_temp_discard(tmp);
    ASSERT_FALSE(win_file_stat(tmp).exists);
    win_file_temp_discard(tmp);   /* missing is a no-op */
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"*.tmp"));
}

UTEST_F(IoFixture, DirectWriteLockedFileReportsSharingViolation)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"locked-direct.txt", p));
    ASSERT_TRUE(write_all(p, "payload"));

    HANDLE hold = CreateFileW(p, GENERIC_READ, 0, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_TRUE(hold != INVALID_HANDLE_VALUE);

    DWORD err = 0;
    ASSERT_FALSE(win_file_write_bytes_direct(
        p, (const uint8_t *)"new", 3, &err));
    ASSERT_EQ((DWORD)ERROR_SHARING_VIOLATION, err);
    CloseHandle(hold);
}

UTEST_F(IoFixture, DirectWriteReadOnlyFileReportsAccessDenied)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"readonly.txt", p));
    ASSERT_TRUE(write_all(p, "payload"));
    ASSERT_TRUE(SetFileAttributesW(p, FILE_ATTRIBUTE_READONLY));

    DWORD err = 0;
    ASSERT_FALSE(win_file_write_bytes_direct(
        p, (const uint8_t *)"new", 3, &err));
    ASSERT_EQ((DWORD)ERROR_ACCESS_DENIED, err);
    ASSERT_EQ(BRD_FILE_ERR_ACCESS_DENIED, (int)win_file_error_kind(err));

    SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL);
}

UTEST_F(IoFixture, WriteSuccessClearsOutErr)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"clears.txt", p));
    ASSERT_TRUE(write_all(p, "payload"));

    DWORD err = ERROR_ACCESS_DENIED;
    ASSERT_TRUE(win_file_write_atomic(p, (const uint8_t *)"new", 3, &err));
    ASSERT_EQ(0u, err);

    err = ERROR_SHARING_VIOLATION;
    ASSERT_TRUE(win_file_write_bytes_direct(p, (const uint8_t *)"new2", 4,
                                            &err));
    ASSERT_EQ(0u, err);
}

UTEST_F(IoFixture, ReadWriterHeldFileReturnsSnapshot)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"shared-writer.txt", p));
    ASSERT_TRUE(write_all(p, "payload"));

    /* the UnityHub shape: another process holds the file for writing and
     * permits readers, but not delete */
    HANDLE hold = CreateFileW(p, GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_TRUE(hold != INVALID_HANDLE_VALUE);

    uint8_t *buf = NULL;
    size_t len = 0;
    DWORD err = 0;
    ASSERT_TRUE(win_file_read_bytes(p, &buf, &len, NULL, &err));
    ASSERT_EQ(0u, err);
    ASSERT_EQ(7u, len);
    ASSERT_TRUE(memcmp(buf, "payload", 7) == 0);
    free(buf);
    CloseHandle(hold);
}

UTEST_F(IoFixture, AtomicSaveFailsWhileWriterHoldsSharedWrite)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"shared-save.txt", p));
    ASSERT_TRUE(write_all(p, "old"));

    HANDLE hold = CreateFileW(p, GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_TRUE(hold != INVALID_HANDLE_VALUE);

    DWORD err = 0;
    ASSERT_FALSE(win_file_write_atomic(p, (const uint8_t *)"new", 3, &err));
    ASSERT_TRUE(err == ERROR_SHARING_VIOLATION || err == ERROR_ACCESS_DENIED);
    CloseHandle(hold);

    char buf[64];
    size_t len = 0;
    ASSERT_TRUE(read_all(p, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "old", 3) == 0);
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"*.tmp"));
}

UTEST_F(IoFixture, ReplaceExeChecksVersion)
{
    WCHAR target[MAX_PATH];
    ASSERT_TRUE(swprintf(target, MAX_PATH, L"%ls\\app.exe",
                         utest_fixture->dir) > 0);
    HANDLE f = CreateFileW(target, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_TRUE(f != INVALID_HANDLE_VALUE);
    DWORD wrote = 0;
    ASSERT_TRUE(WriteFile(f, "old", 3, &wrote, NULL));
    CloseHandle(f);

    BrdUpdateVersion expected = { 9, 9, 9, false };
    DWORD err = 0;
    ASSERT_FALSE(win_file_replace_exe(target, (const uint8_t *)"new", 3,
                                      &expected, &err));
    ASSERT_EQ((DWORD)ERROR_INVALID_DATA, err);

    HANDLE r = CreateFileW(target, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, 0, NULL);
    ASSERT_TRUE(r != INVALID_HANDLE_VALUE);
    char got[8] = { 0 };
    DWORD got_len = 0;
    ASSERT_TRUE(ReadFile(r, got, sizeof got, &got_len, NULL));
    CloseHandle(r);
    ASSERT_EQ(3u, got_len);
    ASSERT_EQ(0, memcmp(got, "old", 3));

    WCHAR pattern[MAX_PATH];
    WIN32_FIND_DATAW fd;
    ASSERT_TRUE(swprintf(pattern, MAX_PATH, L"%ls\\app.exe.new-*",
                         utest_fixture->dir) > 0);
    HANDLE h = FindFirstFileW(pattern, &fd);
    ASSERT_TRUE(h == INVALID_HANDLE_VALUE);
    ASSERT_TRUE(swprintf(pattern, MAX_PATH, L"%ls\\app.exe.old-*",
                         utest_fixture->dir) > 0);
    h = FindFirstFileW(pattern, &fd);
    ASSERT_TRUE(h == INVALID_HANDLE_VALUE);

    ASSERT_TRUE(win_file_replace_exe(target, (const uint8_t *)"new", 3, NULL,
                                     &err));
    r = CreateFileW(target, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    0, NULL);
    ASSERT_TRUE(r != INVALID_HANDLE_VALUE);
    got_len = 0;
    ASSERT_TRUE(ReadFile(r, got, sizeof got, &got_len, NULL));
    CloseHandle(r);
    ASSERT_EQ(3u, got_len);
    ASSERT_EQ(0, memcmp(got, "new", 3));
}

static FILETIME mtime_days_ago(unsigned days)
{
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER u;
    u.LowPart  = now.dwLowDateTime;
    u.HighPart = now.dwHighDateTime;
    u.QuadPart -= (ULONGLONG)days * 24ull * 60ull * 60ull * 10000000ull;
    FILETIME ft;
    ft.dwLowDateTime  = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    return ft;
}

static bool set_mtime(const WCHAR *path, const FILETIME *ft)
{
    HANDLE h = CreateFileW(path, FILE_WRITE_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    BOOL ok = SetFileTime(h, NULL, NULL, ft);
    CloseHandle(h);
    return ok != FALSE;
}

static bool file_index(const WCHAR *path, uint32_t *vol, uint64_t *idx)
{
    HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION fi;
    BOOL ok = GetFileInformationByHandle(h, &fi);
    CloseHandle(h);
    if (!ok) return false;
    *vol = fi.dwVolumeSerialNumber;
    *idx = ((uint64_t)fi.nFileIndexHigh << 32) | (uint64_t)fi.nFileIndexLow;
    return true;
}

/* A subdirectory whose full path has the requested length; false when the
 * fixture path is already too long. */
static bool make_long_dir(const WCHAR *base, size_t target_path_len,
                          const WCHAR *leaf, WCHAR out[MAX_PATH])
{
    const size_t base_len = wcslen(base);
    const size_t leaf_len = wcslen(leaf);
    if (target_path_len <= base_len + leaf_len + 2) return false;
    const size_t dir_len = target_path_len - leaf_len - 1;
    const size_t seg_len = dir_len - base_len - 1;
    if (seg_len < 4 || seg_len > 240 || dir_len >= MAX_PATH) return false;
    WCHAR seg[248];
    for (size_t i = 0; i < seg_len; i++) seg[i] = L'd';
    seg[seg_len] = 0;
    if (swprintf_s(out, MAX_PATH, L"%ls\\%ls", base, seg) <= 0) return false;
    /* CreateDirectoryW keeps a MAX_PATH-12 limit for 8.3 names, so the
     * requested directory must stay at 248 characters or less. */
    if (!CreateDirectoryW(out, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
        return false;
    return true;
}

UTEST_F(IoFixture, TempNameFallsBackToFixedName)
{
    WCHAR p[MAX_PATH], name[MAX_PATH];
    bool fixed = true;

    ASSERT_TRUE(path_in(utest_fixture->dir, L"a.txt", p));
    ASSERT_TRUE(win_file_temp_name_debug(p, 0, name, &fixed));
    ASSERT_FALSE(fixed);
    ASSERT_TRUE(wcslen(name) > wcslen(p));
    ASSERT_EQ(0, _wcsicmp(name + wcslen(name) - 4, L".tmp"));

    WCHAR sub[MAX_PATH];
    if (!make_long_dir(utest_fixture->dir, 245, L"a.txt", sub)) {
        g_skip = true;
        return;
    }
    ASSERT_TRUE(path_in(sub, L"a.txt", p));
    ASSERT_TRUE(win_file_temp_name_debug(p, 0, name, &fixed));
    ASSERT_TRUE(fixed);
    WCHAR want[MAX_PATH];
    ASSERT_TRUE(swprintf(want, MAX_PATH, L"%ls\\.b4a.txt.tmp", sub) > 0);
    ASSERT_EQ(0, _wcsicmp(name, want));

    WCHAR sub2[MAX_PATH];
    if (make_long_dir(utest_fixture->dir, 253, L"a.txt", sub2)) {
        ASSERT_TRUE(path_in(sub2, L"a.txt", p));
        fixed = true;
        ASSERT_FALSE(win_file_temp_name_debug(p, 0, name, &fixed));
        ASSERT_TRUE(RemoveDirectoryW(sub2) != FALSE);
    }
    ASSERT_TRUE(RemoveDirectoryW(sub) != FALSE);
}

UTEST_F(IoFixture, AtomicSaveNearMaxPath)
{
    WCHAR sub[MAX_PATH];
    if (!make_long_dir(utest_fixture->dir, 245, L"a.txt", sub)) {
        g_skip = true;
        return;
    }
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(sub, L"a.txt", p));
    ASSERT_TRUE(write_all(p, "one"));

    DWORD err = 1;
    ASSERT_TRUE(win_file_write_atomic(p, (const uint8_t *)"two", 3, &err));
    ASSERT_EQ(0u, err);

    char buf[8];
    size_t len = 0;
    ASSERT_TRUE(read_all(p, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "two", 3) == 0);
    ASSERT_EQ(0u, count_spec(sub, L"*.tmp"));

    ASSERT_TRUE(DeleteFileW(p) != FALSE);
    ASSERT_TRUE(RemoveDirectoryW(sub) != FALSE);
}

UTEST_F(IoFixture, AtomicSaveBeyondTempNameWritesInPlace)
{
    WCHAR sub[MAX_PATH];
    /* 253 is the longest target whose parent still fits CreateDirectoryW's
     * MAX_PATH-12 limit; both temp names need seven more characters. */
    if (!make_long_dir(utest_fixture->dir, 253, L"a.txt", sub)) {
        g_skip = true;
        return;
    }
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(sub, L"a.txt", p));
    ASSERT_TRUE(write_all(p, "one"));

    uint32_t v1 = 0, v2 = 0;
    uint64_t i1 = 0, i2 = 0;
    ASSERT_TRUE(file_index(p, &v1, &i1));

    DWORD err = 1;
    ASSERT_TRUE(win_file_write_atomic(p, (const uint8_t *)"two", 3, &err));
    ASSERT_EQ(0u, err);
    ASSERT_TRUE(file_index(p, &v2, &i2));
    ASSERT_TRUE(v1 == v2 && i1 == i2);

    char buf[8];
    size_t len = 0;
    ASSERT_TRUE(read_all(p, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "two", 3) == 0);

    ASSERT_TRUE(DeleteFileW(p) != FALSE);
    ASSERT_TRUE(RemoveDirectoryW(sub) != FALSE);
}

UTEST_F(IoFixture, SweepRemovesOnlyGeneratedStaleTemps)
{
    WCHAR p[MAX_PATH], stale[MAX_PATH], fresh[MAX_PATH];
    WCHAR fixed_here[MAX_PATH], fixed_other[MAX_PATH], user_file[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"doc.txt", p));
    ASSERT_TRUE(write_all(p, "old"));
    ASSERT_TRUE(swprintf(stale, MAX_PATH, L"%ls.111.222.0.tmp", p) > 0);
    ASSERT_TRUE(swprintf(fresh, MAX_PATH, L"%ls.111.222.1.tmp", p) > 0);
    ASSERT_TRUE(swprintf(fixed_here, MAX_PATH, L"%ls\\.b4doc.txt.tmp",
                         utest_fixture->dir) > 0);
    ASSERT_TRUE(swprintf(fixed_other, MAX_PATH, L"%ls\\.b4other.txt.tmp",
                         utest_fixture->dir) > 0);
    ASSERT_TRUE(swprintf(user_file, MAX_PATH, L"%ls\\doc.txt.backup.tmp",
                         utest_fixture->dir) > 0);

    ASSERT_TRUE(write_all(stale, "x"));
    ASSERT_TRUE(write_all(fresh, "x"));
    ASSERT_TRUE(write_all(fixed_here, "x"));
    ASSERT_TRUE(write_all(fixed_other, "x"));
    ASSERT_TRUE(write_all(user_file, "x"));
    const FILETIME old = mtime_days_ago(2);
    ASSERT_TRUE(set_mtime(stale, &old));
    ASSERT_TRUE(set_mtime(fixed_here, &old));
    ASSERT_TRUE(set_mtime(fixed_other, &old));
    ASSERT_TRUE(set_mtime(user_file, &old));

    DWORD err = 0;
    ASSERT_TRUE(win_file_write_atomic(p, (const uint8_t *)"new", 3, &err));

    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(stale));
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(fixed_here));
    ASSERT_TRUE(GetFileAttributesW(fresh) != INVALID_FILE_ATTRIBUTES);
    ASSERT_TRUE(GetFileAttributesW(fixed_other) != INVALID_FILE_ATTRIBUTES);
    ASSERT_TRUE(GetFileAttributesW(user_file) != INVALID_FILE_ATTRIBUTES);
}

UTEST_F(IoFixture, StatInPlaceRestoredMtimeIsAccepted)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"stat.txt", p));
    ASSERT_TRUE(write_all(p, "12345678"));
    WinFileStat s1 = win_file_stat(p);
    ASSERT_TRUE(s1.exists && s1.strict_ok && s1.identity);

    ASSERT_TRUE(write_all(p, "87654321"));
    ASSERT_TRUE(set_mtime(p, &s1.mtime));
    WinFileStat s2 = win_file_stat(p);
    ASSERT_EQ(s1.size, s2.size);
    ASSERT_TRUE(s1.mtime.dwLowDateTime == s2.mtime.dwLowDateTime
                && s1.mtime.dwHighDateTime == s2.mtime.dwHighDateTime);
    /* Accepted limitation: an in-place rewrite of the same size with a
     * restored mtime keeps the file identity and is not detected. */
    ASSERT_TRUE(win_file_stat_equal(&s1, &s2));
}

UTEST_F(IoFixture, StatSeesReplacedFileWithSameStat)
{
    WCHAR p[MAX_PATH], tmp[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"repl.txt", p));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"repl.tmp", tmp));
    ASSERT_TRUE(write_all(p, "abcdefgh"));
    WinFileStat s1 = win_file_stat(p);

    ASSERT_TRUE(write_all(tmp, "ABCDEFGH"));
    ASSERT_TRUE(set_mtime(tmp, &s1.mtime));
    ASSERT_TRUE(MoveFileExW(tmp, p, MOVEFILE_REPLACE_EXISTING) != FALSE);

    WinFileStat s2 = win_file_stat(p);
    ASSERT_EQ(s1.size, s2.size);
    ASSERT_TRUE(s1.mtime.dwLowDateTime == s2.mtime.dwLowDateTime
                && s1.mtime.dwHighDateTime == s2.mtime.dwHighDateTime);
    ASSERT_FALSE(win_file_stat_equal(&s1, &s2));
}

UTEST_F(IoFixture, ReadStatCarriesIdentity)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"read.txt", p));
    ASSERT_TRUE(write_all(p, "abc"));

    uint8_t *buf = NULL;
    size_t len = 0;
    WinFileStat st;
    DWORD err = 1;
    ASSERT_TRUE(win_file_read_bytes(p, &buf, &len, &st, &err));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(st.strict_ok && st.identity);

    WinFileStat soft = st;
    soft.strict_ok = false;
    ASSERT_TRUE(win_file_stat_equal(&st, &soft));
    free(buf);
}

static const BrdUpdateVersion k_ver_010 = { 0, 1, 0, false };
static const BrdUpdateVersion k_ver_020 = { 0, 2, 0, false };
static const BrdUpdateVersion k_ver_030 = { 0, 3, 0, false };

static int g_version_target;   /* 0 older, 1 newer, 2 no version */

static bool update_version_hook(const WCHAR *path, BrdUpdateVersion *out)
{
    if (wcsstr(path, L".new-")) {
        *out = k_ver_020;
        return true;
    }
    if (g_version_target == 0) {
        *out = k_ver_010;
        return true;
    }
    if (g_version_target == 1) {
        *out = k_ver_030;
        return true;
    }
    return false;
}

static int g_move_calls;
static int g_move_succeed;

static BOOL update_move_hook(const WCHAR *from, const WCHAR *to, DWORD *err)
{
    g_move_calls++;
    if (g_move_calls <= g_move_succeed) {
        if (MoveFileExW(from, to, 0)) return TRUE;
        *err = GetLastError();
        return FALSE;
    }
    *err = ERROR_ACCESS_DENIED;
    return FALSE;
}

static int g_reboot_calls;
static BOOL g_reboot_ok;
static DWORD g_reboot_err;
static DWORD g_reboot_flags;
static WCHAR g_reboot_path[MAX_PATH];

static BOOL reboot_delete_hook(const WCHAR *path, DWORD flags, DWORD *err)
{
    g_reboot_calls++;
    g_reboot_flags = flags;
    swprintf(g_reboot_path, MAX_PATH, L"%ls", path);
    if (g_reboot_ok) return TRUE;
    *err = g_reboot_err;
    return FALSE;
}

static void reboot_hook_reset(bool ok, DWORD err)
{
    g_reboot_calls = 0;
    g_reboot_ok = ok;
    g_reboot_err = err;
    g_reboot_flags = 0;
    g_reboot_path[0] = 0;
    win_file_debug_set_reboot_delete_hook(reboot_delete_hook);
}

static bool find_first_w(const WCHAR *dir, const WCHAR *spec,
                         WCHAR out[MAX_PATH])
{
    WCHAR pattern[MAX_PATH];
    if (swprintf(pattern, MAX_PATH, L"%ls\\%ls", dir, spec) <= 0) return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    swprintf(out, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName);
    FindClose(h);
    return true;
}

static bool exists_w(const WCHAR *path)
{
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

UTEST_F(IoFixture, ReplaceExeTargetNewerRefused)
{
    WCHAR target[MAX_PATH], stale[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe", target));
    ASSERT_TRUE(write_all(target, "old"));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe.old-stale", stale));
    ASSERT_TRUE(write_all(stale, "stale"));

    g_version_target = 1;
    win_file_debug_set_version_hook(update_version_hook);
    BrdUpdateVersion expected = k_ver_020;
    DWORD err = 0;
    ASSERT_FALSE(win_file_replace_exe(target, (const uint8_t *)"new", 3,
                                      &expected, &err));
    ASSERT_EQ(WIN_FILE_E_NOT_NEWER, err);

    char buf[8];
    size_t len = 0;
    ASSERT_TRUE(read_all(target, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "old", 3) == 0);
    ASSERT_FALSE(exists_w(stale));
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"app.exe.new-*"));
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"app.exe.old-*"));
}

UTEST_F(IoFixture, ReplaceExeTargetOlderAllowed)
{
    WCHAR target[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe", target));
    ASSERT_TRUE(write_all(target, "old"));

    g_version_target = 0;
    win_file_debug_set_version_hook(update_version_hook);
    BrdUpdateVersion expected = k_ver_020;
    DWORD err = 0;
    ASSERT_TRUE(win_file_replace_exe(target, (const uint8_t *)"new", 3,
                                     &expected, &err));

    char buf[8];
    size_t len = 0;
    ASSERT_TRUE(read_all(target, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "new", 3) == 0);
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"app.exe.new-*"));
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"app.exe.old-*"));
}

UTEST_F(IoFixture, ReplaceExeUnversionedTargetRefused)
{
    WCHAR target[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe", target));
    ASSERT_TRUE(write_all(target, "old"));

    g_version_target = 2;
    win_file_debug_set_version_hook(update_version_hook);
    BrdUpdateVersion expected = k_ver_020;
    DWORD err = 0;
    ASSERT_FALSE(win_file_replace_exe(target, (const uint8_t *)"new", 3,
                                      &expected, &err));
    ASSERT_EQ(WIN_FILE_E_NOT_NEWER, err);

    char buf[8];
    size_t len = 0;
    ASSERT_TRUE(read_all(target, buf, sizeof buf, &len));
    ASSERT_TRUE(memcmp(buf, "old", 3) == 0);
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"app.exe.new-*"));
}

UTEST_F(IoFixture, ReplaceExeSchedulesRebootDeleteWhenOldLocked)
{
    WCHAR target[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe", target));
    ASSERT_TRUE(write_all(target, "old"));
    win_file_debug_set_old_delete_fail(ERROR_ACCESS_DENIED);
    reboot_hook_reset(true, 0);
    DWORD err = 99;
    ASSERT_TRUE(win_file_replace_exe(target, (const uint8_t *)"new", 3,
                                     NULL, &err));
    ASSERT_EQ(0u, err);
    win_file_debug_set_reboot_delete_hook(NULL);
    win_file_debug_set_old_delete_fail(0);

    char buf[8];
    size_t len = 0;
    ASSERT_TRUE(read_all(target, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "new", 3) == 0);
    ASSERT_EQ(1, g_reboot_calls);
    ASSERT_EQ((DWORD)MOVEFILE_DELAY_UNTIL_REBOOT, g_reboot_flags);
    ASSERT_TRUE(wcsncmp(g_reboot_path, utest_fixture->dir,
                        wcslen(utest_fixture->dir)) == 0);
    ASSERT_TRUE(wcsstr(g_reboot_path, L"app.exe.old-") != NULL);
    ASSERT_TRUE(exists_w(g_reboot_path));
}

UTEST_F(IoFixture, ReplaceExeIgnoresRebootDeleteScheduleFailure)
{
    WCHAR target[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe", target));
    ASSERT_TRUE(write_all(target, "old"));
    win_file_debug_set_old_delete_fail(ERROR_ACCESS_DENIED);
    reboot_hook_reset(false, ERROR_ACCESS_DENIED);
    DWORD err = 99;
    ASSERT_TRUE(win_file_replace_exe(target, (const uint8_t *)"new", 3,
                                     NULL, &err));
    ASSERT_EQ(0u, err);
    win_file_debug_set_reboot_delete_hook(NULL);
    win_file_debug_set_old_delete_fail(0);

    char buf[8];
    size_t len = 0;
    ASSERT_TRUE(read_all(target, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "new", 3) == 0);
    ASSERT_EQ(1, g_reboot_calls);
    ASSERT_TRUE(exists_w(g_reboot_path));
}

UTEST_F(IoFixture, ReplaceExeDeletesOldWithoutScheduling)
{
    WCHAR target[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe", target));
    ASSERT_TRUE(write_all(target, "old"));
    reboot_hook_reset(true, 0);
    DWORD err = 99;
    ASSERT_TRUE(win_file_replace_exe(target, (const uint8_t *)"new", 3,
                                     NULL, &err));
    ASSERT_EQ(0u, err);
    win_file_debug_set_reboot_delete_hook(NULL);

    char buf[8];
    size_t len = 0;
    ASSERT_TRUE(read_all(target, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "new", 3) == 0);
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"app.exe.old-*"));
    ASSERT_EQ(0, g_reboot_calls);
}

UTEST_F(IoFixture, ReplaceExeRollbackFailureKeepsVerifiedCopy)
{
    WCHAR target[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe", target));
    ASSERT_TRUE(write_all(target, "old"));

    g_move_calls = 0;
    g_move_succeed = 1;
    reboot_hook_reset(true, 0);
    win_file_debug_set_move_hook(update_move_hook);
    DWORD err = 0;
    ASSERT_FALSE(win_file_replace_exe(target, (const uint8_t *)"new", 3,
                                      NULL, &err));
    ASSERT_EQ(WIN_FILE_E_ROLLBACK_KEPT, err);
    ASSERT_EQ(0, g_reboot_calls);
    win_file_debug_set_reboot_delete_hook(NULL);
    win_file_debug_set_move_hook(NULL);

    ASSERT_FALSE(exists_w(target));
    WCHAR nm[MAX_PATH];
    ASSERT_TRUE(find_first_w(utest_fixture->dir, L"app.exe.new-*", nm));
    char buf[8];
    size_t len = 0;
    ASSERT_TRUE(read_all(nm, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "new", 3) == 0);
    ASSERT_TRUE(find_first_w(utest_fixture->dir, L"app.exe.old-*", nm));
    ASSERT_TRUE(read_all(nm, buf, sizeof buf, &len));
    ASSERT_TRUE(memcmp(buf, "old", 3) == 0);
}

static BOOL commit_replace_loses_target(const WCHAR *target,
                                        const WCHAR *temp, DWORD flags)
{
    (void)temp;
    (void)flags;
    DeleteFileW(target);
    SetLastError(ERROR_UNABLE_TO_MOVE_REPLACEMENT);
    return FALSE;
}

static BOOL commit_move_fails(const WCHAR *temp, const WCHAR *target,
                              DWORD flags)
{
    (void)temp;
    (void)target;
    (void)flags;
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

static BOOL commit_replace_lands(const WCHAR *target, const WCHAR *temp,
                                 DWORD flags)
{
    (void)flags;
    (void)MoveFileExW(temp, target, MOVEFILE_REPLACE_EXISTING);
    SetLastError(ERROR_UNABLE_TO_MOVE_REPLACEMENT);
    return FALSE;
}

UTEST_F(IoFixture, CommitKeepsTempWhenTargetMissing)
{
    WCHAR p[MAX_PATH], t[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"target.txt", p));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"temp.tmp", t));
    ASSERT_TRUE(write_all(p, "old"));
    ASSERT_TRUE(write_all(t, "new"));

    WinFileCommitOps ops = { commit_replace_loses_target, commit_move_fails };
    DWORD err = 0;
    ASSERT_FALSE(win_file_commit_temp(t, p, &ops, true, &err));
    ASSERT_EQ((DWORD)ERROR_UNABLE_TO_MOVE_REPLACEMENT, err);
    ASSERT_FALSE(exists_w(p));

    char buf[8];
    size_t len = 0;
    ASSERT_TRUE(read_all(t, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "new", 3) == 0);
}

UTEST_F(IoFixture, CommitDetectsLandedReplace)
{
    WCHAR p[MAX_PATH], t[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"target.txt", p));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"temp.tmp", t));
    ASSERT_TRUE(write_all(p, "old"));
    ASSERT_TRUE(write_all(t, "new"));

    WinFileCommitOps ops = { commit_replace_lands, commit_move_fails };
    DWORD err = 1;
    ASSERT_TRUE(win_file_commit_temp(t, p, &ops, true, &err));
    ASSERT_EQ(0u, err);
    ASSERT_FALSE(exists_w(t));

    char buf[8];
    size_t len = 0;
    ASSERT_TRUE(read_all(p, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "new", 3) == 0);
}

UTEST_F(IoFixture, CleanupUpdateFilesSweepsOnlyWithTarget)
{
    WCHAR target[MAX_PATH], oldx[MAX_PATH], fresh[MAX_PATH], older[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe", target));
    ASSERT_TRUE(write_all(target, "old"));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe.old-x", oldx));
    ASSERT_TRUE(write_all(oldx, "old"));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe.new-fresh", fresh));
    ASSERT_TRUE(write_all(fresh, "new"));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe.new-old", older));
    ASSERT_TRUE(write_all(older, "new2"));
    FILETIME old_ft = mtime_days_ago(2);
    ASSERT_TRUE(set_mtime(older, &old_ft));

    win_file_cleanup_update_files(target);
    ASSERT_FALSE(exists_w(oldx));
    ASSERT_TRUE(exists_w(fresh));
    ASSERT_FALSE(exists_w(older));

    ASSERT_TRUE(DeleteFileW(target));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe.old-y", oldx));
    ASSERT_TRUE(write_all(oldx, "old"));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe.new-old2", older));
    ASSERT_TRUE(write_all(older, "new3"));
    ASSERT_TRUE(set_mtime(older, &old_ft));
    win_file_cleanup_update_files(target);
    ASSERT_TRUE(exists_w(oldx));
    ASSERT_TRUE(exists_w(older));
    ASSERT_TRUE(exists_w(fresh));
}

UTEST_F(IoFixture, CleanupUpdateFilesSkipsWhenLockHeld)
{
    WCHAR target[MAX_PATH], oldx[MAX_PATH], lock_path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe", target));
    ASSERT_TRUE(write_all(target, "old"));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe.old-x", oldx));
    ASSERT_TRUE(write_all(oldx, "old"));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe.update.lock",
                        lock_path));

    HANDLE lock = CreateFileW(lock_path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_TRUE(lock != INVALID_HANDLE_VALUE);
    win_file_cleanup_update_files(target);
    ASSERT_TRUE(exists_w(oldx));
    CloseHandle(lock);
    ASSERT_TRUE(DeleteFileW(lock_path));

    win_file_cleanup_update_files(target);
    ASSERT_FALSE(exists_w(oldx));
}

UTEST_F(IoFixture, CleanupUpdateFilesDoesNotCallRebootDelete)
{
    WCHAR target[MAX_PATH], oldx[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe", target));
    ASSERT_TRUE(write_all(target, "old"));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"app.exe.old-x", oldx));
    ASSERT_TRUE(write_all(oldx, "old"));
    reboot_hook_reset(true, 0);
    win_file_cleanup_update_files(target);
    ASSERT_EQ(0, g_reboot_calls);
    ASSERT_FALSE(exists_w(oldx));
    win_file_debug_set_reboot_delete_hook(NULL);
}

static bool dacl_sddl(const WCHAR *path, WCHAR *out, size_t cap)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    if (GetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT,
                              DACL_SECURITY_INFORMATION, NULL, NULL, NULL,
                              NULL, &sd) != ERROR_SUCCESS || !sd)
        return false;
    LPWSTR s = NULL;
    bool ok = ConvertSecurityDescriptorToStringSecurityDescriptorW(
                  sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &s, NULL)
           && s && wcslen(s) + 1 <= cap;
    if (ok) wcscpy(out, s);
    if (s) LocalFree(s);
    LocalFree(sd);
    return ok;
}

UTEST_F(IoFixture, InPlaceSaveRestoresAfterWriteFailure)
{
    WCHAR p[MAX_PATH], link[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"linked.txt", p));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"linked-other.txt", link));
    ASSERT_TRUE(write_all(p, "old content"));
    DeleteFileW(link);
    if (!CreateHardLinkW(link, p, NULL)) {
        g_skip = true;
        UTEST_SKIP("volume has no hard links");
    }

    win_file_debug_set_write_fail_after(0);
    DWORD err = 0;
    ASSERT_FALSE(win_file_write_atomic(p, (const uint8_t *)"new content", 11,
                                       &err));
    win_file_debug_set_write_fail_after(-1);

    char buf[64];
    size_t len = 0;
    ASSERT_TRUE(read_all(p, buf, sizeof buf, &len));
    ASSERT_EQ(11u, len);
    ASSERT_TRUE(memcmp(buf, "old content", 11) == 0);
    ASSERT_TRUE(read_all(link, buf, sizeof buf, &len));
    ASSERT_EQ(11u, len);
    ASSERT_TRUE(memcmp(buf, "old content", 11) == 0);
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"*.bk????????"));
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"*.tmp"));
}

UTEST_F(IoFixture, InPlaceSaveDropsBackupOnSuccess)
{
    WCHAR p[MAX_PATH], link[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"linked.txt", p));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"linked-other.txt", link));
    ASSERT_TRUE(write_all(p, "old"));
    DeleteFileW(link);
    if (!CreateHardLinkW(link, p, NULL)) {
        g_skip = true;
        UTEST_SKIP("volume has no hard links");
    }

    ASSERT_TRUE(win_file_write_atomic(p, (const uint8_t *)"new", 3, NULL));

    char buf[8];
    size_t len = 0;
    ASSERT_TRUE(read_all(p, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "new", 3) == 0);
    ASSERT_TRUE(read_all(link, buf, sizeof buf, &len));
    ASSERT_TRUE(memcmp(buf, "new", 3) == 0);
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"*.bk????????"));
}

UTEST_F(IoFixture, AtomicSaveKeepsTargetDacl)
{
    WCHAR p[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"dacl.txt", p));
    ASSERT_TRUE(write_all(p, "old"));

    PSECURITY_DESCRIPTOR sd = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;FA;;;WD)", SDDL_REVISION_1, &sd, NULL)) {
        g_skip = true;
        UTEST_SKIP("no SDDL support");
    }
    BOOL present = FALSE;
    BOOL defaulted = FALSE;
    PACL dacl = NULL;
    if (!GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted)
        || !present) {
        LocalFree(sd);
        g_skip = true;
        UTEST_SKIP("no DACL in fixture");
    }
    DWORD serr = SetNamedSecurityInfoW(p, SE_FILE_OBJECT,
                                       DACL_SECURITY_INFORMATION, NULL, NULL,
                                       dacl, NULL);
    LocalFree(sd);
    if (serr != ERROR_SUCCESS) {
        g_skip = true;
        UTEST_SKIP("volume does not allow setting a DACL");
    }

    WCHAR before[512], after[512];
    ASSERT_TRUE(dacl_sddl(p, before, ARRAYSIZE(before)));
    ASSERT_TRUE(win_file_write_atomic(p, (const uint8_t *)"new", 3, NULL));
    ASSERT_TRUE(dacl_sddl(p, after, ARRAYSIZE(after)));
    ASSERT_TRUE(wcscmp(before, after) == 0);

    char buf[8];
    size_t len = 0;
    ASSERT_TRUE(read_all(p, buf, sizeof buf, &len));
    ASSERT_EQ(3u, len);
    ASSERT_TRUE(memcmp(buf, "new", 3) == 0);
}

UTEST(FileIo, TempNameInDriveRoot)
{
    WCHAR name[MAX_PATH];
    bool fixed = false;
    ASSERT_TRUE(win_file_temp_name_debug(L"C:\\a.txt", 0, name, &fixed));
    ASSERT_TRUE(wcsncmp(name, L"C:\\", 3) == 0);
    ASSERT_TRUE(wcslen(name) < MAX_PATH - 1);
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
    return (rc == 0 && g_skip) ? 77 : rc;
}
