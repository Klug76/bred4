#pragma once
#include <windows.h>

/*
 * win_log.h — debug log: level-filtered. App builds write
 * %LOCALAPPDATA%\Bred4\bred4_dbg.log (+ .old rotation at ~10 MB,
 * WIN_LOG_MAX_BYTES) and duplicate every record to OutputDebugStringW.
 * BRED4_LOG_FILE overrides the file path (parent directories are
 * created); an invalid override disables the file sink. WIN_LOG_TEST
 * builds keep bred4_test_dbg.log next to the exe, truncated on the
 * first write, with no rotation or environment overrides.
 *
 * Debug builds default to DEBUG; Release builds stay silent by default
 * (WIN_LOG_OFF) and read BRED4_LOG (off|error|warn|info|debug|trace) at
 * init. A clean exit is recorded only when logging is active (Debug or
 * BRED4_LOG >= info); leaks and crashes are always recorded. The level
 * remains runtime-adjustable.
 *
 * The unhandled-exception filter (win_log_init) bypasses the level gate:
 * a crash is always logged.
 */

typedef enum {
    WIN_LOG_OFF   = 0,
    WIN_LOG_ERROR = 1,
    WIN_LOG_WARN  = 2,
    WIN_LOG_INFO  = 3,
    WIN_LOG_DEBUG = 4,
    WIN_LOG_TRACE = 5,
} WinLogLevel;

#ifdef __cplusplus
extern "C" {
#endif

void         win_log_init(void);
void         win_log_shutdown(void);
void         win_log_set_level(WinLogLevel level);
WinLogLevel  win_log_get_level(void);
void         win_log(WinLogLevel level, const char *fmt, ...);

/* Temporary startup/paint probes (cold-start analysis, removed after):
 * enabled by BRED4_PROFILE=1, zero cost otherwise. */
int          win_log_prof(void);
double       win_log_prof_ms(LARGE_INTEGER t0);

#ifdef __cplusplus
}
#endif