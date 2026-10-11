#define _CRT_SECURE_NO_WARNINGS
#include "win_log.h"
#include <stdio.h>
#include <stdarg.h>

static WinLogLevel g_level = WIN_LOG_OFF;
static FILE *g_file;

static const char *level_name(WinLogLevel level)
{
    switch (level) {
    case WIN_LOG_ERROR: return "ERR";
    case WIN_LOG_WARN:  return "WRN";
    case WIN_LOG_INFO:  return "INF";
    case WIN_LOG_DEBUG: return "DBG";
    case WIN_LOG_TRACE: return "TRC";
    default:            return "???";
    }
}

void win_log_set_level(WinLogLevel level)
{
    g_level = level;
}

WinLogLevel win_log_get_level(void)
{
    return g_level;
}

static FILE *ensure_file(void)
{
    if (g_file) return g_file;

    WCHAR exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return NULL;
    while (n > 0 && exe[n - 1] != L'\\') n--;
    if (n == 0) return NULL;

    WCHAR path[MAX_PATH + 32];
    memcpy(path, exe, n * sizeof(WCHAR));
    path[n] = 0;
    wcscat(path, L"bred4_dbg.log");

    g_file = _wfopen(path, L"ab");
    return g_file;
}

/* Bypasses the level gate: a crash must be logged even in Release. */
static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep)
{
    g_level = WIN_LOG_ERROR;
    win_log(WIN_LOG_ERROR, "=== CRASH: code 0x%08lX at address %p ===",
            (unsigned long)ep->ExceptionRecord->ExceptionCode,
            ep->ExceptionRecord->ExceptionAddress);
    if (g_file) fflush(g_file);
    return EXCEPTION_CONTINUE_SEARCH;
}

void win_log_init(void)
{
    SetUnhandledExceptionFilter(crash_filter);

#ifdef _DEBUG
    g_level = WIN_LOG_DEBUG;
    win_log(WIN_LOG_INFO, "=== bred4 start ===");
    win_log(WIN_LOG_INFO, "pid=%lu build=Debug", GetCurrentProcessId());
#else
    g_level = WIN_LOG_OFF;
#endif
}

void win_log_shutdown(void)
{
    win_log_set_level(WIN_LOG_ERROR);
    win_log(WIN_LOG_INFO, "=== bred4 exit ===");
    if (g_file) {
        fclose(g_file);
        g_file = NULL;
    }
    g_level = WIN_LOG_OFF;
}

void win_log(WinLogLevel level, const char *fmt, ...)
{
    if (level > g_level) return;

    char buf[2048];
    SYSTEMTIME st;
    GetLocalTime(&st);
    int n = snprintf(buf, sizeof buf, "%04u-%02u-%02u %02u:%02u:%02u.%03u %s ",
                     st.wYear, st.wMonth, st.wDay,
                     st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                     level_name(level));

    va_list ap;
    va_start(ap, fmt);
    if (n > 0 && (size_t)n < sizeof buf)
        vsnprintf(buf + n, sizeof buf - (size_t)n, fmt, ap);
    va_end(ap);

    FILE *f = ensure_file();
    if (f) {
        fputs(buf, f);
        fputc('\n', f);
        fflush(f);
    }

    WCHAR w[2048];
    MultiByteToWideChar(CP_UTF8, 0, buf, -1, w, 2048);
    OutputDebugStringW(w);
    OutputDebugStringW(L"\n");
}