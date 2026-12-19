#define _CRT_SECURE_NO_WARNINGS
#include "win_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <share.h>
#include <string.h>
#include <wchar.h>
#ifdef _DEBUG
#include <dbghelp.h>
#endif
#ifndef WIN_LOG_TEST
#include <shlobj.h>
#include "win_file_io.h"
#endif

static volatile WinLogLevel g_level = WIN_LOG_OFF;
static FILE *g_file;
static long g_size;
static int g_closed;
static WCHAR g_path[MAX_PATH + 32];
static WCHAR g_bak[MAX_PATH + 32];
static int g_paths_ready;
static int g_paths_ok;

/* Recursive: win_log_init/shutdown log while holding it, and the crash
 * filter may re-enter win_log on the crashing thread. */
static CRITICAL_SECTION g_log_lock;
static INIT_ONCE g_log_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK log_lock_init(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
    (void)once;
    (void)param;
    (void)ctx;
    InitializeCriticalSection(&g_log_lock);
    return TRUE;
}

static void log_lock(void)
{
    InitOnceExecuteOnce(&g_log_once, log_lock_init, NULL, NULL);
    EnterCriticalSection(&g_log_lock);
}

static void log_unlock(void)
{
    LeaveCriticalSection(&g_log_lock);
}

#ifndef WIN_LOG_MAX_BYTES
#define WIN_LOG_MAX_BYTES (10 * 1024 * 1024)
#endif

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

int win_log_prof(void)
{
    static int cached = -1;
    if (cached < 0) {
        WCHAR buf[8] = L"";
        DWORD n = GetEnvironmentVariableW(L"BRED4_PROFILE", buf, 8);
        cached = (n > 0 && n < 8 && buf[0] == L'1');
    }
    return cached;
}

double win_log_prof_ms(LARGE_INTEGER t0)
{
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    return (double)(now.QuadPart - t0.QuadPart) * 1000.0
         / (double)freq.QuadPart;
}

#ifndef WIN_LOG_TEST
static int log_ensure_parent(const WCHAR *file)
{
    size_t len = wcslen(file);
    size_t cut = 0;
    int found = 0;
    for (size_t i = 0; i < len; i++)
        if (file[i] == L'\\' || file[i] == L'/') {
            cut = i;
            found = 1;
        }
    if (!found) return 1;
    size_t dlen = cut + 1;
    WCHAR dir[MAX_PATH + 32];
    if (dlen >= sizeof dir / sizeof dir[0]) return 0;
    memcpy(dir, file, dlen * sizeof(WCHAR));
    dir[dlen] = 0;
    return win_file_dir_ensure(dir) ? 1 : 0;
}
#endif

static int log_paths_resolve(void)
{
    if (g_paths_ready) return g_paths_ok;
    g_paths_ready = 1;
    g_paths_ok = 0;
#ifdef WIN_LOG_TEST
    WCHAR exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return 0;
    while (n > 0 && exe[n - 1] != L'\\') n--;
    if (n == 0
        || (size_t)n + 19u > sizeof g_path / sizeof g_path[0]
        || (size_t)n + 14u > sizeof g_bak / sizeof g_bak[0])
        return 0;
    memcpy(g_path, exe, n * sizeof(WCHAR));
    memcpy(g_bak, exe, n * sizeof(WCHAR));
    wcscpy(g_path + n, L"bred4_test_dbg.log");
    wcscpy(g_bak + n, L"bred4_dbg.old");
    g_paths_ok = 1;
    return 1;
#else
    WCHAR env[MAX_PATH + 32];
    DWORD n = GetEnvironmentVariableW(L"BRED4_LOG_FILE", env,
                                      (DWORD)(sizeof env / sizeof env[0]));
    if (n > 0) {
        if (n >= sizeof env / sizeof env[0]) return 0;
        size_t elen = wcslen(env);
        if (elen == 0
            || elen + 5u > sizeof g_path / sizeof g_path[0]
            || elen + 5u > sizeof g_bak / sizeof g_bak[0])
            return 0;
        memcpy(g_path, env, (elen + 1u) * sizeof(WCHAR));
        memcpy(g_bak, env, elen * sizeof(WCHAR));
        memcpy(g_bak + elen, L".old", 5u * sizeof(WCHAR));
        if (!log_ensure_parent(g_path)) return 0;
    } else {
        WCHAR base[MAX_PATH];
        if (FAILED(SHGetFolderPathW(NULL,
                                    CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE,
                                    NULL, SHGFP_TYPE_CURRENT, base)))
            return 0;
        int k = swprintf(g_path, sizeof g_path / sizeof g_path[0],
                         L"%ls\\Bred4\\bred4_dbg.log", base);
        if (k <= 0 || k >= (int)(sizeof g_path / sizeof g_path[0]))
            return 0;
        k = swprintf(g_bak, sizeof g_bak / sizeof g_bak[0],
                     L"%ls\\Bred4\\bred4_dbg.old", base);
        if (k <= 0 || k >= (int)(sizeof g_bak / sizeof g_bak[0]))
            return 0;
        if (!log_ensure_parent(g_path)) return 0;
    }
    g_paths_ok = 1;
    return 1;
#endif
}

#ifndef WIN_LOG_TEST
/* Failed rename means the log is held open elsewhere: keep appending to
 * it, the roll retries after another WIN_LOG_MAX_BYTES. */
static void rotate_file(void)
{
    if (g_file) {
        fclose(g_file);
        g_file = NULL;
    }
    if (!log_paths_resolve()) return;
    _wremove(g_bak);
    if (_wrename(g_path, g_bak) == 0)
        g_file = _wfsopen(g_path, L"wb", _SH_DENYNO);
    else
        g_file = _wfsopen(g_path, L"ab", _SH_DENYNO);
    g_size = 0;
}
#endif

static FILE *ensure_file(void)
{
    if (g_file) return g_file;
    if (!log_paths_resolve()) return NULL;

#ifdef WIN_LOG_TEST
    g_file = _wfsopen(g_path, L"wb", _SH_DENYNO);
    g_size = 0;
#else
    g_file = _wfsopen(g_path, L"ab", _SH_DENYNO);
    if (!g_file) return NULL;

    fseek(g_file, 0, SEEK_END);
    g_size = ftell(g_file);
    if (g_size >= WIN_LOG_MAX_BYTES) rotate_file();
#endif
    return g_file;
}

#ifdef _DEBUG
#include "win_dll.h"

typedef BOOL (WINAPI *SymInitializeFn)(HANDLE, PCSTR, BOOL);
typedef DWORD (WINAPI *SymSetOptionsFn)(DWORD);
typedef BOOL (WINAPI *StackWalk64Fn)(DWORD, HANDLE, HANDLE, LPSTACKFRAME64,
                                     PVOID, PREAD_PROCESS_MEMORY_ROUTINE64,
                                     PFUNCTION_TABLE_ACCESS_ROUTINE64,
                                     PGET_MODULE_BASE_ROUTINE64,
                                     PTRANSLATE_ADDRESS_ROUTINE64);
typedef PVOID (WINAPI *SymFunctionTableAccess64Fn)(HANDLE, DWORD64);
typedef DWORD64 (WINAPI *SymGetModuleBase64Fn)(HANDLE, DWORD64);
typedef BOOL (WINAPI *SymFromAddrFn)(HANDLE, DWORD64, PDWORD64,
                                     PSYMBOL_INFO);
typedef BOOL (WINAPI *SymGetLineFromAddr64Fn)(HANDLE, DWORD64, PDWORD,
                                              PIMAGEHLP_LINE64);

/* dbghelp is resolved at run time: no import dependency while healthy */
static void log_crash_stack(const EXCEPTION_POINTERS *ep)
{
    HMODULE h = win_load_system_dll(L"dbghelp.dll");
    if (!h) return;
    SymSetOptionsFn sym_options =
        (SymSetOptionsFn)GetProcAddress(h, "SymSetOptions");
    SymInitializeFn sym_init =
        (SymInitializeFn)GetProcAddress(h, "SymInitialize");
    StackWalk64Fn walk = (StackWalk64Fn)GetProcAddress(h, "StackWalk64");
    SymFunctionTableAccess64Fn table_access =
        (SymFunctionTableAccess64Fn)GetProcAddress(h,
                                                    "SymFunctionTableAccess64");
    SymGetModuleBase64Fn module_base =
        (SymGetModuleBase64Fn)GetProcAddress(h, "SymGetModuleBase64");
    SymFromAddrFn sym_from = (SymFromAddrFn)GetProcAddress(h, "SymFromAddr");
    SymGetLineFromAddr64Fn sym_line =
        (SymGetLineFromAddr64Fn)GetProcAddress(h, "SymGetLineFromAddr64");
    if (!sym_options || !sym_init || !walk || !table_access || !module_base
        || !sym_from || !sym_line)
        return;

    sym_options(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES);
    if (!sym_init(GetCurrentProcess(), NULL, TRUE)) return;

    CONTEXT ctx = *ep->ContextRecord;
    STACKFRAME64 sf = { 0 };
    sf.AddrPC.Offset    = ctx.Rip;
    sf.AddrPC.Mode      = AddrModeFlat;
    sf.AddrFrame.Offset = ctx.Rbp;
    sf.AddrFrame.Mode   = AddrModeFlat;
    sf.AddrStack.Offset = ctx.Rsp;
    sf.AddrStack.Mode   = AddrModeFlat;

    HANDLE proc = GetCurrentProcess();
    DWORD64 pc = ctx.Rip;
    for (int i = 0; pc && i < 64; i++) {
        char sbuf[sizeof(SYMBOL_INFO) + 256] = { 0 };
        SYMBOL_INFO *si = (SYMBOL_INFO *)sbuf;
        si->SizeOfStruct = sizeof(SYMBOL_INFO);
        si->MaxNameLen = 255;
        DWORD64 disp = 0;
        char name[280] = "";
        if (sym_from(proc, pc, &disp, si) && si->Name[0])
            snprintf(name, sizeof name, "%s+0x%llx",
                     si->Name, (unsigned long long)disp);

        char mod[64] = "?";
        DWORD64 mb = module_base(proc, pc);
        if (mb) {
            WCHAR wpath[MAX_PATH];
            DWORD n = GetModuleFileNameW((HMODULE)mb, wpath, MAX_PATH);
            if (n) {
                DWORD base = 0;
                for (DWORD k = 0; k < n; k++)
                    if (wpath[k] == L'\\' || wpath[k] == L'/') base = k + 1;
                WideCharToMultiByte(CP_UTF8, 0, wpath + base, -1,
                                    mod, sizeof mod, NULL, NULL);
            }
        }

        IMAGEHLP_LINE64 ln = { 0 };
        ln.SizeOfStruct = sizeof ln;
        DWORD line_disp = 0;
        if (sym_line(proc, pc, &line_disp, &ln))
            win_log(WIN_LOG_ERROR,
                    "  #%02d %016llX %s+0x%llX %s %s:%u",
                    i, (unsigned long long)pc, mod,
                    (unsigned long long)(pc - mb), name, ln.FileName,
                    ln.LineNumber);
        else
            win_log(WIN_LOG_ERROR, "  #%02d %016llX %s+0x%llX %s",
                    i, (unsigned long long)pc, mod,
                    (unsigned long long)(pc - mb), name);

        /* a native x64 walk must pass NULL as the read callback */
        if (!walk(IMAGE_FILE_MACHINE_AMD64, proc, GetCurrentThread(),
                  &sf, &ctx, NULL, table_access, module_base, NULL))
            break;
        pc = sf.AddrPC.Offset;
    }
}
#endif

/* Bypasses the level gate: a crash must be logged even in Release. */
static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep)
{
    g_level = WIN_LOG_ERROR;
    win_log(WIN_LOG_ERROR, "=== CRASH: code 0x%08lX at address %p ===",
            (unsigned long)ep->ExceptionRecord->ExceptionCode,
            ep->ExceptionRecord->ExceptionAddress);
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION
        && ep->ExceptionRecord->NumberParameters >= 2) {
        ULONG_PTR kind = ep->ExceptionRecord->ExceptionInformation[0];
        win_log(WIN_LOG_ERROR, "AV: %s at address %p",
                kind == 0 ? "read" : kind == 1 ? "write"
                        : kind == 8 ? "execute" : "?",
                (void *)ep->ExceptionRecord->ExceptionInformation[1]);
    }
#ifdef _DEBUG
    log_crash_stack(ep);
#endif
    log_lock();
    if (g_file) fflush(g_file);
    log_unlock();
    return EXCEPTION_CONTINUE_SEARCH;
}

#ifndef WIN_LOG_TEST
/* App builds only: the test fixture picks its own level, and a stray
 * environment must not change test behavior. */
static int level_from_env(WinLogLevel *out)
{
    const char *v = getenv("BRED4_LOG");
    static const struct { const char *name; WinLogLevel level; } names[] = {
        { "off",   WIN_LOG_OFF },
        { "error", WIN_LOG_ERROR },
        { "warn",  WIN_LOG_WARN },
        { "info",  WIN_LOG_INFO },
        { "debug", WIN_LOG_DEBUG },
        { "trace", WIN_LOG_TRACE },
    };
    if (!v || !*v) return 0;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (_stricmp(v, names[i].name) == 0) {
            *out = names[i].level;
            return 1;
        }
    }
    return 0;
}
#endif

void win_log_init(void)
{
    log_lock();
    g_closed = 0;
    (void)log_paths_resolve();
    SetUnhandledExceptionFilter(crash_filter);
    atexit(win_log_shutdown);

#ifdef _DEBUG
    g_level = WIN_LOG_DEBUG;
#else
    g_level = WIN_LOG_OFF;
#endif
#ifndef WIN_LOG_TEST
    {
        WinLogLevel env_level;
        if (level_from_env(&env_level)) g_level = env_level;
    }
#endif
#ifdef _DEBUG
    win_log(WIN_LOG_INFO, "=== bred4 start ===");
    win_log(WIN_LOG_INFO, "pid=%lu build=Debug", GetCurrentProcessId());
#endif
    log_unlock();
}

void win_log_shutdown(void)
{
    log_lock();
    static int done;
    if (done) {
        log_unlock();
        return;
    }
    done = 1;
    if (g_file || g_level >= WIN_LOG_INFO) {
        WinLogLevel saved = g_level;
        if (saved < WIN_LOG_INFO) g_level = WIN_LOG_INFO;
        win_log(WIN_LOG_INFO, "=== bred4 exit ===");
        if (saved < WIN_LOG_INFO) g_level = saved;
    }
    if (g_file) {
        fclose(g_file);
        g_file = NULL;
    }
    g_closed = 1;
    g_level = WIN_LOG_OFF;
    log_unlock();
}

void win_log(WinLogLevel level, const char *fmt, ...)
{
    if (level > g_level) return;
    log_lock();
    if (g_closed) {
        log_unlock();
        return;
    }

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
        g_size += (long)strlen(buf) + 1;
#ifndef WIN_LOG_TEST
        if (g_size >= WIN_LOG_MAX_BYTES) rotate_file();
#endif
    }

    WCHAR w[2048];
    MultiByteToWideChar(CP_UTF8, 0, buf, -1, w, 2048);
    OutputDebugStringW(w);
    OutputDebugStringW(L"\n");
    log_unlock();
}