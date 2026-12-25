#include "tty_signal.h"

#include <errno.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t g_quit;
static volatile sig_atomic_t g_stop;
static int g_depth;

#define TTY_SIGNAL_COUNT 6
static struct {
    int sig;
    struct sigaction old;
    struct sigaction now;
} g_saved[TTY_SIGNAL_COUNT];

static void on_quit(int sig)
{
    (void)sig;
    g_quit = 1;
}

static void on_stop(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void fill_action(struct sigaction *sa, void (*handler)(int))
{
    memset(sa, 0, sizeof *sa);
    sa->sa_handler = handler;
    sigemptyset(&sa->sa_mask);
    sa->sa_flags = 0;
}

bool tty_signal_install_app(void)
{
    if (g_depth > 0) {
        g_depth++;
        return true;
    }
    static const int sigs[TTY_SIGNAL_COUNT] = {
        SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGTSTP, SIGPIPE
    };
    int done = 0;
    bool ok = true;
    for (int i = 0; i < TTY_SIGNAL_COUNT; i++) {
        int sig = sigs[i];
        if (sigaction(sig, NULL, &g_saved[i].old) != 0) {
            ok = false;
            break;
        }
        g_saved[i].sig = sig;
        if (sig == SIGPIPE) {
            fill_action(&g_saved[i].now, SIG_IGN);
        } else if (sig == SIGTSTP) {
            fill_action(&g_saved[i].now, on_stop);
        } else {
            fill_action(&g_saved[i].now, on_quit);
        }
        if (sigaction(sig, &g_saved[i].now, NULL) != 0) {
            ok = false;
            break;
        }
        done++;
    }
    if (!ok) {
        for (int i = done - 1; i >= 0; i--)
            sigaction(g_saved[i].sig, &g_saved[i].old, NULL);
        return false;
    }
    g_quit = 0;
    g_stop = 0;
    g_depth = 1;
    return true;
}

void tty_signal_restore_app(void)
{
    if (g_depth <= 0) return;
    g_depth--;
    if (g_depth > 0) return;
    for (int i = TTY_SIGNAL_COUNT - 1; i >= 0; i--)
        sigaction(g_saved[i].sig, &g_saved[i].old, NULL);
    g_quit = 0;
    g_stop = 0;
}

bool tty_signal_quit_pending(void)
{
    return g_quit != 0;
}

bool tty_signal_stop_pending(void)
{
    return g_stop != 0;
}

void tty_signal_clear_quit(void)
{
    g_quit = 0;
}

void tty_signal_clear_stop(void)
{
    g_stop = 0;
}

void tty_signal_stop_self(void)
{
    struct sigaction dfl, app;
    fill_action(&dfl, SIG_DFL);
    fill_action(&app, on_stop);
    sigaction(SIGTSTP, &dfl, NULL);
    raise(SIGTSTP);
    sigaction(SIGTSTP, &app, NULL);
}

void tty_signal_reset_child(void)
{
    static const int sigs[] = {
        SIGINT, SIGQUIT, SIGTERM, SIGHUP, SIGTSTP, SIGPIPE, SIGCHLD
    };
    struct sigaction dfl;
    fill_action(&dfl, SIG_DFL);
    for (size_t i = 0; i < sizeof sigs / sizeof sigs[0]; i++)
        sigaction(sigs[i], &dfl, NULL);
}

void tty_signal_debug_set_quit(bool on)
{
    g_quit = on ? 1 : 0;
}

void tty_signal_debug_set_stop(bool on)
{
    g_stop = on ? 1 : 0;
}
