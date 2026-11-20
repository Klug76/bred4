#define _DEFAULT_SOURCE   /* cfmakeraw visibility on glibc */
#include "tty_term.h"

#include <errno.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

static volatile sig_atomic_t g_winch;
static struct termios g_saved;
static bool g_raw;

static void winch_handler(int sig)
{
    (void)sig;
    g_winch = 1;   /* async-signal-safe: a single volatile store */
}

static bool term_raw_enter(void *ud)
{
    (void)ud;
    if (g_raw) return true;
    struct termios t;
    if (tcgetattr(0, &t) != 0) return false;
    g_saved = t;
    cfmakeraw(&t);
    t.c_cc[VMIN]  = 0;   /* read() returns immediately */
    t.c_cc[VTIME] = 0;
    if (tcsetattr(0, TCSANOW, &t) != 0) return false;
    signal(SIGWINCH, winch_handler);
    g_raw = true;
    return true;
}

static void term_raw_leave(void *ud)
{
    (void)ud;
    if (!g_raw) return;
    tcsetattr(0, TCSANOW, &g_saved);
    signal(SIGWINCH, SIG_DFL);
    g_raw = false;
}

static int term_read_bytes(void *ud, uint8_t *buf, int cap)
{
    (void)ud;
    if (cap <= 0) return 0;
    ssize_t n = read(0, buf, (size_t)cap);
    if (n > 0) return (int)n;
    return 0;   /* VMIN=0: 0 = nothing; EAGAIN and errors = nothing */
}

static bool term_get_size(void *ud, int32_t *rows, int32_t *cols)
{
    (void)ud;
    struct winsize ws;
    if (ioctl(0, TIOCGWINSZ, &ws) != 0 || ws.ws_row <= 0
        || ws.ws_col <= 0)
        return false;
    *rows = ws.ws_row;
    *cols = ws.ws_col;
    return true;
}

static bool term_winch_pop(void *ud)
{
    (void)ud;
    if (!g_winch) return false;
    g_winch = 0;
    return true;
}

static const BrdTtyOps s_term_ops = {
    .ud         = NULL,
    .raw_enter  = term_raw_enter,
    .raw_leave  = term_raw_leave,
    .read_bytes = term_read_bytes,
    .get_size   = term_get_size,
    .winch_pop  = term_winch_pop,
};

const BrdTtyOps *tty_term_ops(void)
{
    return &s_term_ops;
}
