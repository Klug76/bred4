#include "tty_exec.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "platform/tty/tty_signal.h"

#if defined(__APPLE__)
#define TTY_EXEC_PATH "/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"
#else
#define TTY_EXEC_PATH "/usr/local/bin:/usr/bin:/bin"
#endif

extern char **environ;

int64_t tty_exec_now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int tty_exec_timeout_ms(void)
{
    const char *env = getenv("BRED4_TTY_EXEC_TIMEOUT_MS");
    if (env && *env) {
        char *end = NULL;
        long v = strtol(env, &end, 10);
        if (end && *end == 0 && v > 0 && v <= 600000)
            return (int)v;
    }
    return TTY_EXEC_TIMEOUT_MS;
}

static bool exec_wait(pid_t pid, int64_t deadline_ms, int *status,
                      bool abortable)
{
    for (;;) {
        if (abortable && (tty_signal_quit_pending()
                          || tty_signal_stop_pending()))
            return false;
        pid_t got = waitpid(pid, status, WNOHANG);
        if (got == pid)
            return true;
        if (got < 0 && errno != EINTR)
            return false;
        if (tty_exec_now_ms() >= deadline_ms)
            return false;
        struct timespec nap = { 0, 1000000 };
        nanosleep(&nap, NULL);
    }
}

bool tty_exec_wait(pid_t pid, int64_t deadline_ms, int *status)
{
    return exec_wait(pid, deadline_ms, status, true);
}

bool tty_exec_wait_reap(pid_t pid, int64_t deadline_ms, int *status)
{
    return exec_wait(pid, deadline_ms, status, false);
}

void tty_exec_kill(pid_t pid)
{
    kill(-pid, SIGKILL);
    kill(pid, SIGKILL);
}

static bool env_name_allowed(const char *entry)
{
    static const char *const keys[] = {
        "HOME=", "DISPLAY=", "WAYLAND_DISPLAY=", "XAUTHORITY=",
        "XDG_RUNTIME_DIR=", "TMPDIR=", "LANG=", "CUPS_SERVER=",
        "TMUX=", "TMUX_TMPDIR=", "TMUX_PANE=", NULL
    };
    if (strncmp(entry, "LC_", 3) == 0 && strchr(entry, '=') != NULL)
        return true;
    for (int i = 0; keys[i]; i++) {
        if (strncmp(entry, keys[i], strlen(keys[i])) == 0) return true;
    }
    return false;
}

bool tty_exec_env_build(TtyExecEnv *env)
{
    if (!env) return false;
    static char path[] = "PATH=" TTY_EXEC_PATH;
    env->count = 0;
    env->items[env->count++] = path;
    if (environ) {
        for (char **p = environ; *p; p++) {
            const char *entry = *p;
            if (!entry || !strchr(entry, '=') || !env_name_allowed(entry))
                continue;
            if (env->count >= TTY_EXEC_ENV_MAX - 1) {
                env->count = 0;
                env->items[0] = NULL;
                return false;
            }
            env->items[env->count++] = *p;
        }
    }
    env->items[env->count] = NULL;
    return true;
}
