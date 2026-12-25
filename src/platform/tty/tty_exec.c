#include "tty_exec.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "platform/tty/tty_signal.h"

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
