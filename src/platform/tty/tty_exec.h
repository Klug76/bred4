#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <sys/types.h>

/*
 * tty_exec.h — deadlines for short-lived child processes (lp/lpstat,
 * clipboard tools). The timeout defaults to 30 s and can be overridden
 * with BRED4_TTY_EXEC_TIMEOUT_MS (1..600000) for diagnostics.
 */

#define TTY_EXEC_TIMEOUT_MS 30000

int64_t tty_exec_now_ms(void);
int tty_exec_timeout_ms(void);

/* Reaps pid before deadline_ms; false when it is still running or the
 * editor was asked to quit/stop while waiting. */
bool tty_exec_wait(pid_t pid, int64_t deadline_ms, int *status);

/* Same wait but never aborted by the quit/stop flags (final reap after a
 * kill). */
bool tty_exec_wait_reap(pid_t pid, int64_t deadline_ms, int *status);

/* Kills the process group first, then the leader (both best-effort). */
void tty_exec_kill(pid_t pid);

/* Minimal child environment for helper processes: fixed PATH plus a
 * whitelist of display, locale, spooler and tmux variables. Items point
 * into the inherited environment; the parent must not mutate it between
 * build and exec. */
#define TTY_EXEC_ENV_MAX 32
typedef struct {
    char *items[TTY_EXEC_ENV_MAX];
    int   count;
} TtyExecEnv;

bool tty_exec_env_build(TtyExecEnv *env);
