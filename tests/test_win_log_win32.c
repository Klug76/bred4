#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include "platform/win32/win_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static WCHAR g_root[MAX_PATH];

static void remove_tree(const WCHAR *dir)
{
    WCHAR pattern[MAX_PATH];
    int k = swprintf(pattern, MAX_PATH, L"%ls\\*", dir);
    if (k > 0 && k < MAX_PATH) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pattern, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0
                    || wcscmp(fd.cFileName, L"..") == 0)
                    continue;
                WCHAR path[MAX_PATH];
                k = swprintf(path, MAX_PATH, L"%ls\\%ls", dir,
                             fd.cFileName);
                if (k <= 0 || k >= MAX_PATH) continue;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    remove_tree(path);
                else
                    DeleteFileW(path);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    RemoveDirectoryW(dir);
}

static int make_root(void)
{
    WCHAR tmp[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    if (n == 0 || n >= MAX_PATH) return 0;
    static unsigned seq;
    int k = swprintf(g_root, MAX_PATH, L"%lsbred4_log_%lu_%u",
                     tmp, (unsigned long)GetCurrentProcessId(), ++seq);
    if (k <= 0 || k >= MAX_PATH) return 0;
    return CreateDirectoryW(g_root, NULL) != FALSE
        || GetLastError() == ERROR_ALREADY_EXISTS;
}

static int file_exists(const WCHAR *path)
{
    DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES
        && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static int file_contains(const WCHAR *path, const char *needle)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ
                           | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    char buf[4096];
    DWORD got = 0;
    BOOL ok = ReadFile(h, buf, sizeof buf - 1, &got, NULL);
    CloseHandle(h);
    if (!ok) return 0;
    buf[got] = 0;
    return strstr(buf, needle) != NULL;
}

static void clear_env(void)
{
    SetEnvironmentVariableW(L"BRED4_LOG_FILE", NULL);
    (void)_putenv_s("BRED4_LOG", "");
}

static int run_override(void)
{
    WCHAR nested[MAX_PATH], file[MAX_PATH];
    int k = swprintf(nested, MAX_PATH, L"%ls\\nested\\logs", g_root);
    if (k <= 0 || k >= MAX_PATH) return 0;
    k = swprintf(file, MAX_PATH, L"%ls\\custom.log", nested);
    if (k <= 0 || k >= MAX_PATH) return 0;
    if (!SetEnvironmentVariableW(L"BRED4_LOG_FILE", file)) return 0;
    (void)_putenv_s("BRED4_LOG", "info");

    win_log_init();
    win_log(WIN_LOG_INFO, "hello log");
    win_log_shutdown();

    int ok = file_exists(file) && file_contains(file, "hello log")
          && file_contains(file, "=== bred4 exit ===");
    clear_env();
    remove_tree(g_root);
    return ok;
}

static int run_off(void)
{
    WCHAR nested[MAX_PATH], file[MAX_PATH];
    int k = swprintf(nested, MAX_PATH, L"%ls\\off\\logs", g_root);
    if (k <= 0 || k >= MAX_PATH) return 0;
    k = swprintf(file, MAX_PATH, L"%ls\\off.log", nested);
    if (k <= 0 || k >= MAX_PATH) return 0;
    if (!SetEnvironmentVariableW(L"BRED4_LOG_FILE", file)) return 0;
    (void)_putenv_s("BRED4_LOG", "off");

    win_log_init();
    win_log(WIN_LOG_INFO, "must not be written");
    win_log(WIN_LOG_ERROR, "also filtered by off");
    win_log_shutdown();

    int ok = !file_exists(file);
    clear_env();
    remove_tree(g_root);
    return ok;
}

static int run_unicode(void)
{
    WCHAR nested[MAX_PATH], file[MAX_PATH];
    int k = swprintf(nested, MAX_PATH, L"%ls\\\u0442\u0435\u0441\u0442",
                     g_root);
    if (k <= 0 || k >= MAX_PATH) return 0;
    k = swprintf(file, MAX_PATH,
                 L"%ls\\\u0436\u0443\u0440\u043d\u0430\u043b.log", nested);
    if (k <= 0 || k >= MAX_PATH) return 0;
    if (!SetEnvironmentVariableW(L"BRED4_LOG_FILE", file)) return 0;
    (void)_putenv_s("BRED4_LOG", "info");

    win_log_init();
    win_log(WIN_LOG_INFO, "unicode path");
    win_log_shutdown();

    int ok = file_exists(file) && file_contains(file, "unicode path");
    clear_env();
    remove_tree(g_root);
    return ok;
}

static int run_rotation(void)
{
    WCHAR nested[MAX_PATH], file[MAX_PATH], old[MAX_PATH];
    int k = swprintf(nested, MAX_PATH, L"%ls\\rot", g_root);
    if (k <= 0 || k >= MAX_PATH) return 0;
    k = swprintf(file, MAX_PATH, L"%ls\\custom.log", nested);
    if (k <= 0 || k >= MAX_PATH) return 0;
    k = swprintf(old, MAX_PATH, L"%ls\\custom.log.old", nested);
    if (k <= 0 || k >= MAX_PATH) return 0;
    if (!SetEnvironmentVariableW(L"BRED4_LOG_FILE", file)) return 0;
    (void)_putenv_s("BRED4_LOG", "info");

    win_log_init();
    for (int i = 0; i < 20; i++)
        win_log(WIN_LOG_INFO, "rotation line %d xxxxxxxxxxxxxxxxxxxxxxxxxx", i);
    win_log_shutdown();

    int ok = file_exists(file) && file_exists(old);
    clear_env();
    remove_tree(g_root);
    return ok;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: test_win_log_win32 <mode>\n");
        return 2;
    }
    clear_env();
    if (!make_root()) {
        fprintf(stderr, "test_win_log_win32: cannot create temp dir\n");
        return 1;
    }
    int ok = 0;
    if (strcmp(argv[1], "override") == 0)
        ok = run_override();
    else if (strcmp(argv[1], "off") == 0)
        ok = run_off();
    else if (strcmp(argv[1], "unicode") == 0)
        ok = run_unicode();
    else if (strcmp(argv[1], "rotation") == 0)
        ok = run_rotation();
    else
        fprintf(stderr, "test_win_log_win32: unknown mode '%s'\n", argv[1]);
    if (!ok) {
        fprintf(stderr, "test_win_log_win32 %s: FAIL\n", argv[1]);
        return 1;
    }
    printf("test_win_log_win32 %s: ok\n", argv[1]);
    return 0;
}
