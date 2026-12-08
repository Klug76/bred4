#include <errno.h>
#include <sys/wait.h>
#include <unistd.h>

#include "platform/tty/tty_print_exec.h"

static bool (*g_backend)(const char *const argv[], char *out, size_t out_cap,
                         int *exit_code);

static bool run_fork(const char *const argv[], char *out, size_t out_cap,
                     int *exit_code)
{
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
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[0]);
        close(fds[1]);
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(fds[1]);
    size_t n = 0;
    char scratch[512];
    for (;;) {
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
    if (waitpid(pid, &status, 0) < 0)
        return false;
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
