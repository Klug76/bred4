#pragma once
#include <windows.h>

/*
 * win_log.h — debug log: level-filtered, DEBUG builds log to both
 * OutputDebugStringW and bred4_dbg.log next to the exe (never in the
 * working directory). The file is rolled at ~10 MB into a single
 * bred4_dbg.old backup (WIN_LOG_MAX_BYTES, overridable per build).
 * Release builds stay silent by default; app builds read BRED4_LOG
 * (off|error|warn|info|debug|trace) at init, and the level
 * is runtime-adjustable, so a Release binary can be switched on too.
 *
 * Tests compile this file with WIN_LOG_TEST: the log goes to
 * bred4_test_dbg.log instead, truncated at the first write of each run
 * and never rotated.
 *
 * The unhandled-exception filter (win_log_init) and the exit records
 * bypass the level gate: a crash or shutdown is always logged.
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