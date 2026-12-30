#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "platform/tty/tty_file_io.h"
#include "platform/tty/tty_exec.h"
#include "platform/tty/tty_print_exec.h"
#include "platform/tty/tty_signal.h"

#if defined(__APPLE__)
static const char *const k_cand_lp[] = {
    "/usr/bin/lp", "/usr/local/bin/lp", "/opt/homebrew/bin/lp", NULL
};
static const char *const k_cand_lpstat[] = {
    "/usr/bin/lpstat", "/usr/local/bin/lpstat",
    "/opt/homebrew/bin/lpstat", NULL
};
#else
static const char *const k_cand_lp[] = {
    "/usr/bin/lp", "/bin/lp", "/usr/local/bin/lp", NULL
};
static const char *const k_cand_lpstat[] = {
    "/usr/bin/lpstat", "/bin/lpstat", "/usr/local/bin/lpstat", NULL
};
#endif

static bool resolve_print_program(const char *name, char *out, size_t cap)
{
    const char *const *cands = NULL;
    if (strcmp(name, "lp") == 0) cands = k_cand_lp;
    else if (strcmp(name, "lpstat") == 0) cands = k_cand_lpstat;
    if (!cands) return false;
    uint32_t err = 0;
    return tty_file_find_helper(cands, out, cap, &err);
}

static bool (*g_backend)(const char *const argv[], char *out, size_t out_cap,
                         int *exit_code);

static bool run_fork(const char *const argv[], char *out, size_t out_cap,
                     int *exit_code)
{
    char exe[4096];
    if (!resolve_print_program(argv[0], exe, sizeof exe)) {
        if (out_cap) out[0] = 0;
        *exit_code = 127;
        return true;
    }
    TtyExecEnv env;
    if (!tty_exec_env_build(&env)) return false;
    int fds[2];
    if (pipe(fds) != 0)
        return false;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    if (pid == 0) {
        tty_signal_reset_child();
        setpgid(0, 0);
        close(STDIN_FILENO);   /* lp/lpstat never read the editor's tty */
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[0]);
        close(fds[1]);
        execve(exe, (char *const *)argv, env.items);
        _exit(127);
    }
    (void)setpgid(pid, pid);
    close(fds[1]);

    int64_t deadline = tty_exec_now_ms() + tty_exec_timeout_ms();
    size_t n = 0;
    char scratch[512];
    bool timed_out = false;
    for (;;) {
        if (tty_signal_quit_pending() || tty_signal_stop_pending()) {
            timed_out = true;
            break;
        }
        int64_t left = deadline - tty_exec_now_ms();
        if (left <= 0) {
            timed_out = true;
            break;
        }
        struct pollfd pfd = { fds[0], POLLIN, 0 };
        int pr = poll(&pfd, 1, left > 1000 ? 1000 : (int)left);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (pr == 0)
            continue;
        if (pfd.revents & (POLLERR | POLLNVAL))
            break;
        if (!(pfd.revents & (POLLIN | POLLHUP)))
            continue;
        ssize_t got = read(fds[0], scratch, sizeof scratch);
        if (got < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (got == 0)
            break;
        for (ssize_t i = 0; i < got && out_cap && n < out_cap - 1; i++)
            out[n++] = scratch[i];
    }
    close(fds[0]);
    if (out_cap)
        out[n] = 0;

    int status = 0;
    bool reaped = false;
    if (!timed_out)
        reaped = tty_exec_wait(pid, deadline, &status);
    if (!reaped) {
        tty_exec_kill(pid);
        (void)tty_exec_wait_reap(pid, tty_exec_now_ms() + 1000, &status);
        if (out_cap)
            snprintf(out, out_cap, "timed out");
        *exit_code = 124;
        return true;
    }
    *exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return true;
}

bool tty_print_exec_run(const char *const argv[], char *out, size_t out_cap,
                        int *exit_code)
{
    if (out_cap)
        out[0] = 0;
    if (g_backend)
        return g_backend(argv, out, out_cap, exit_code);
    return run_fork(argv, out, out_cap, exit_code);
}

void tty_print_exec_set_backend(bool (*run)(const char *const argv[],
                                            char *out, size_t out_cap,
                                            int *exit_code))
{
    g_backend = run;
}
