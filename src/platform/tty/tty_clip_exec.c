#include "tty_clip_exec.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "platform/tty/tty_clip.h"
#include "platform/tty/tty_exec.h"
#include "platform/tty/tty_file_io.h"
#include "platform/tty/tty_signal.h"

/*
 * Tool probes run once and cache: macOS ships pbpaste/pbcopy; Linux
 * boxes have xclip or xsel with their own flag dialects. Every command
 * is a fixed argv whose helper is resolved from absolute candidates and
 * started with execve — the clipboard payload travels over the pipe,
 * never through a shell.
 */

static char s_debug_helper_dir[512];
static size_t s_debug_max_bytes;

static size_t clip_max_bytes(void)
{
    return s_debug_max_bytes ? s_debug_max_bytes : TTY_CLIP_MAX_BYTES;
}

void tty_clip_exec_debug_set_helper_dir(const char *dir)
{
    if (!dir || !*dir) {
        s_debug_helper_dir[0] = 0;
        return;
    }
    snprintf(s_debug_helper_dir, sizeof s_debug_helper_dir, "%s", dir);
}

void tty_clip_exec_debug_set_max_bytes(size_t max)
{
    s_debug_max_bytes = max;
}

#if defined(__APPLE__)
static const char *const k_cand_pbpaste[] = {
    "/usr/bin/pbpaste", "/usr/local/bin/pbpaste", "/opt/homebrew/bin/pbpaste",
    NULL
};
static const char *const k_cand_pbcopy[] = {
    "/usr/bin/pbcopy", "/usr/local/bin/pbcopy", "/opt/homebrew/bin/pbcopy",
    NULL
};
static const char *const k_cand_xclip[] = {
    "/usr/bin/xclip", "/usr/local/bin/xclip", "/opt/homebrew/bin/xclip",
    NULL
};
static const char *const k_cand_xsel[] = {
    "/usr/bin/xsel", "/usr/local/bin/xsel", "/opt/homebrew/bin/xsel",
    NULL
};
static const char *const k_cand_tmux[] = {
    "/opt/homebrew/bin/tmux", "/usr/local/bin/tmux", "/usr/bin/tmux",
    NULL
};
#else
static const char *const k_cand_pbpaste[] = { NULL };
static const char *const k_cand_pbcopy[] = { NULL };
static const char *const k_cand_xclip[] = {
    "/usr/bin/xclip", "/bin/xclip", "/usr/local/bin/xclip", NULL
};
static const char *const k_cand_xsel[] = {
    "/usr/bin/xsel", "/bin/xsel", "/usr/local/bin/xsel", NULL
};
static const char *const k_cand_tmux[] = {
    "/usr/bin/tmux", "/bin/tmux", "/usr/local/bin/tmux", NULL
};
#endif

static const char *const *candidates_for(const char *name)
{
    if (strcmp(name, "pbpaste") == 0) return k_cand_pbpaste;
    if (strcmp(name, "pbcopy") == 0) return k_cand_pbcopy;
    if (strcmp(name, "xclip") == 0) return k_cand_xclip;
    if (strcmp(name, "xsel") == 0) return k_cand_xsel;
    if (strcmp(name, "tmux") == 0) return k_cand_tmux;
    return NULL;
}

static bool resolve_program(const char *name, char *out, size_t cap)
{
    uint32_t err = 0;
    if (s_debug_helper_dir[0]) {
        char path[640];
        int n = snprintf(path, sizeof path, "%s/%s", s_debug_helper_dir, name);
        if (n <= 0 || (size_t)n >= sizeof path) return false;
        const char *list[] = { path, NULL };
        return tty_file_find_helper(list, out, cap, &err);
    }
    const char *const *cands = candidates_for(name);
    if (!cands) return false;
    return tty_file_find_helper(cands, out, cap, &err);
}

typedef struct {
    bool (*read)(uint8_t **out, size_t *out_len);
    bool (*write)(const uint8_t *bytes, size_t len);
} ClipExec;

static ClipExec s_backend;
static bool (*s_tmux_backend)(const uint8_t *, size_t, bool *);
static bool     s_probe_ready;
static int      s_tool;   /* index into the tool table, -1 = unknown */

static const char *const k_pbpaste[] = { "pbpaste", NULL };
static const char *const k_pbcopy[] = { "pbcopy", NULL };
static const char *const k_xclip_read[] = {
    "xclip", "-o", "-selection", "clipboard", NULL
};
static const char *const k_xclip_write[] = {
    "xclip", "-i", "-selection", "clipboard", NULL
};
static const char *const k_xsel_read[] = {
    "xsel", "-o", "--clipboard", NULL
};
static const char *const k_xsel_write[] = {
    "xsel", "-b", "--input", NULL
};

static const struct {
    const char *const *read_argv;
    const char *const *write_argv;
} k_tools[] = {
    { k_pbpaste, k_pbcopy },
    { k_xclip_read, k_xclip_write },
    { k_xsel_read, k_xsel_write },
};

/* The probe only asks "is the tool installed", so it runs on a short
 * deadline instead of the full exec timeout of real clipboard work. */
#define TTY_CLIP_PROBE_TIMEOUT_MS 500
#define TTY_CLIP_PROBE_TOTAL_MS   1500

/* Runs argv as a child in its own process group; child_fd becomes stdin
 * (child_reads) or stdout, stderr is closed, and the parent's pipe end is
 * closed in the child — otherwise a writer keeps the pipe open and the
 * tool never sees EOF. */
static pid_t spawn(const char *const argv[], int child_fd, int parent_fd,
                   bool child_reads)
{
    if (!argv || !argv[0]) return -1;
    char exe[4096];
    if (!resolve_program(argv[0], exe, sizeof exe)) return -1;
    TtyExecEnv env;
    if (!tty_exec_env_build(&env)) return -1;
    pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0) {
        tty_signal_reset_child();
        setpgid(0, 0);
        if (child_reads) {
            dup2(child_fd, STDIN_FILENO);
            close(STDOUT_FILENO);
        } else {
            dup2(child_fd, STDOUT_FILENO);
            close(STDIN_FILENO);
        }
        close(STDERR_FILENO);
        if (parent_fd != child_fd)
            close(parent_fd);
        close(child_fd);
        execve(exe, (char *const *)argv, env.items);
        _exit(127);
    }
    (void)setpgid(pid, pid);
    return pid;
}

static bool reap(pid_t pid, int64_t deadline)
{
    int status = 0;
    if (!tty_exec_wait(pid, deadline, &status)) {
        tty_exec_kill(pid);
        (void)tty_exec_wait_reap(pid, tty_exec_now_ms() + 1000, &status);
        return false;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static bool run_read_until(const char *const argv[], uint8_t **out,
                           size_t *out_len, int64_t deadline,
                           bool *out_timed_out)
{
    if (out_timed_out) *out_timed_out = false;
    int fds[2];
    if (pipe(fds) != 0)
        return false;
    pid_t pid = spawn(argv, fds[1], fds[0], false);
    close(fds[1]);
    if (pid < 0) {
        close(fds[0]);
        return false;
    }

    bool want = out != NULL;
    size_t max = clip_max_bytes();
    uint8_t *buf = NULL;
    size_t cap = 0, len = 0;
    if (want) {
        cap = max < 4096 ? max : 4096;
        buf = (uint8_t *)malloc(cap);
        if (!buf) {
            close(fds[0]);
            tty_exec_kill(pid);
            (void)reap(pid, tty_exec_now_ms() + 1000);
            return false;
        }
    }

    char scratch[4096];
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
        if (!want)
            continue;
        size_t need = len + (size_t)got;
        if (need < len || need > max) {
            free(buf);
            close(fds[0]);
            tty_exec_kill(pid);
            int rst = 0;
            (void)tty_exec_wait_reap(pid, tty_exec_now_ms() + 1000, &rst);
            return false;
        }
        if (need > cap) {
            size_t next = cap;
            while (next < need) {
                if (next > max / 2) {
                    next = need;
                    break;
                }
                next *= 2;
            }
            uint8_t *grown = (uint8_t *)realloc(buf, next);
            if (!grown) {
                free(buf);
                close(fds[0]);
                tty_exec_kill(pid);
                int rst = 0;
                (void)tty_exec_wait_reap(pid, tty_exec_now_ms() + 1000, &rst);
                return false;
            }
            buf = grown;
            cap = next;
        }
        memcpy(buf + len, scratch, (size_t)got);
        len = need;
    }
    close(fds[0]);
    if (timed_out) {
        tty_exec_kill(pid);
        int rst = 0;
        (void)tty_exec_wait_reap(pid, tty_exec_now_ms() + 1000, &rst);
        free(buf);
        if (out_timed_out) *out_timed_out = true;
        return false;
    }
    if (!reap(pid, deadline)) {
        free(buf);
        return false;
    }
    if (want) {
        *out = buf;
        *out_len = len;
    }
    return true;
}

static bool run_read(const char *const argv[], uint8_t **out, size_t *out_len)
{
    return run_read_until(argv, out, out_len,
                          tty_exec_now_ms() + tty_exec_timeout_ms(), NULL);
}

static bool run_write(const char *const argv[], const uint8_t *bytes,
                      size_t len, bool *out_timed_out)
{
    if (out_timed_out) *out_timed_out = false;
    if (len > clip_max_bytes()) return false;
    int fds[2];
    if (pipe(fds) != 0)
        return false;
    pid_t pid = spawn(argv, fds[0], fds[1], true);
    close(fds[0]);
    if (pid < 0) {
        close(fds[1]);
        return false;
    }

    struct sigaction old_pipe, ignore_pipe;
    sigaction(SIGPIPE, NULL, &old_pipe);
    ignore_pipe = old_pipe;
    ignore_pipe.sa_handler = SIG_IGN;
    ignore_pipe.sa_flags = 0;
    sigaction(SIGPIPE, &ignore_pipe, NULL);

    int64_t deadline = tty_exec_now_ms() + tty_exec_timeout_ms();
    size_t off = 0;
    bool timed_out = false;
    while (off < len) {
        if (tty_signal_quit_pending() || tty_signal_stop_pending()) {
            timed_out = true;
            break;
        }
        int64_t left = deadline - tty_exec_now_ms();
        if (left <= 0) {
            timed_out = true;
            break;
        }
        struct pollfd pfd = { fds[1], POLLOUT, 0 };
        int pr = poll(&pfd, 1, left > 1000 ? 1000 : (int)left);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (pr == 0)
            continue;
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))
            break;
        if (!(pfd.revents & POLLOUT))
            continue;
        size_t chunk = len - off > 4096 ? 4096 : len - off;
        ssize_t put = write(fds[1], bytes + off, chunk);
        if (put < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        off += (size_t)put;
    }
    close(fds[1]);
    sigaction(SIGPIPE, &old_pipe, NULL);

    if (timed_out) {
        tty_exec_kill(pid);
        int rst = 0;
        (void)tty_exec_wait_reap(pid, tty_exec_now_ms() + 1000, &rst);
        if (out_timed_out) *out_timed_out = true;
        return false;
    }
    if (off != len)
        tty_exec_kill(pid);
    return reap(pid, deadline);
}

static bool probe_ready(void)
{
    if (s_probe_ready)
        return s_tool >= 0;
    s_tool = -1;
    int64_t deadline = tty_exec_now_ms() + TTY_CLIP_PROBE_TOTAL_MS;
    bool timed_out = false;
    for (size_t i = 0; i < sizeof k_tools / sizeof k_tools[0]; i++) {
        int64_t left = deadline - tty_exec_now_ms();
        if (left <= 0) {
            timed_out = true;
            break;
        }
        int64_t tool_deadline = tty_exec_now_ms() + TTY_CLIP_PROBE_TIMEOUT_MS;
        if (tool_deadline > deadline) tool_deadline = deadline;
        bool tool_timed_out = false;
        if (run_read_until(k_tools[i].read_argv, NULL, NULL, tool_deadline,
                           &tool_timed_out)) {
            s_probe_ready = true;
            s_tool = (int)i;
            return true;
        }
        if (tool_timed_out) timed_out = true;
    }
    /* A timeout says nothing about the tool being installed: leave the
     * negative uncached so a later operation retries instead of
     * disabling the terminal clipboard for the whole session. */
    s_probe_ready = !timed_out;
    return false;
}

void tty_clip_exec_debug_reset_probe(void)
{
    s_probe_ready = false;
    s_tool = -1;
}

static bool exec_read(uint8_t **out, size_t *out_len)
{
    bool ok;
    if (s_backend.read) ok = s_backend.read(out, out_len);
    else if (!probe_ready()) return false;
    else ok = run_read(k_tools[s_tool].read_argv, out, out_len);
    if (ok && out && out_len && *out_len > clip_max_bytes()) {
        free(*out);
        *out = NULL;
        *out_len = 0;
        return false;
    }
    return ok;
}

static bool exec_write(const uint8_t *bytes, size_t len)
{
    if (len > clip_max_bytes()) return false;
    if (s_backend.write) return s_backend.write(bytes, len);
    if (!probe_ready()) return false;
    return run_write(k_tools[s_tool].write_argv, bytes, len, NULL);
}

void tty_clip_exec_set_backend(bool (*read)(uint8_t **, size_t *),
                               bool (*write)(const uint8_t *, size_t))
{
    if (read && write) {
        s_backend.read = read;
        s_backend.write = write;
    } else {
        s_backend.read = NULL;
        s_backend.write = NULL;
    }
}

bool tty_clip_exec_read(uint8_t **out, size_t *out_len)
{
    return exec_read(out, out_len);
}

bool tty_clip_exec_write(const uint8_t *bytes, size_t len)
{
    return exec_write(bytes, len);
}

bool tty_clip_exec_write_info(const uint8_t *bytes, size_t len,
                              char *tool, size_t tool_cap)
{
    if (tool && tool_cap) tool[0] = 0;
    if (len > clip_max_bytes()) return false;
    if (s_backend.write) {
        bool ok = s_backend.write(bytes, len);
        if (ok && tool && tool_cap) snprintf(tool, tool_cap, "helper");
        return ok;
    }
    if (!probe_ready()) return false;
    static const char *const names[] = { "pbcopy", "xclip", "xsel" };
    if (!run_write(k_tools[s_tool].write_argv, bytes, len, NULL)) return false;
    if (tool && tool_cap && s_tool >= 0
        && (size_t)s_tool < sizeof names / sizeof names[0])
        snprintf(tool, tool_cap, "%s", names[s_tool]);
    return true;
}

static bool tmux_write_default(const uint8_t *bytes, size_t len,
                               bool *out_legacy)
{
    const char *sock = getenv("TMUX");
    if (!sock || !*sock) return false;
    static const char *const k_new[] = {
        "tmux", "load-buffer", "-w", "-", NULL
    };
    static const char *const k_old[] = {
        "tmux", "load-buffer", "-", NULL
    };
    bool timed_out = false;
    if (run_write(k_new, bytes, len, &timed_out)) {
        if (out_legacy) *out_legacy = false;
        return true;
    }
    if (!timed_out && run_write(k_old, bytes, len, NULL)) {
        if (out_legacy) *out_legacy = true;
        return true;
    }
    return false;
}

void tty_clip_exec_set_tmux_backend(
    bool (*write)(const uint8_t *bytes, size_t len, bool *out_legacy))
{
    s_tmux_backend = write;
}

bool tty_clip_exec_tmux_write(const uint8_t *bytes, size_t len,
                              bool *out_legacy)
{
    if (out_legacy) *out_legacy = false;
    if (len > clip_max_bytes()) return false;
    if (s_tmux_backend) return s_tmux_backend(bytes, len, out_legacy);
    return tmux_write_default(bytes, len, out_legacy);
}
