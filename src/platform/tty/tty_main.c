#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "platform/tty/tty_app.h"
#include "platform/tty/tty_cli.h"
#include "platform/tty/tty_diag.h"
#include "platform/tty/tty_elevate.h"
#include "platform/tty/tty_session.h"
#include "platform/tty/tty_term.h"

/*
 * br4 — the bred4 terminal front-end. argv[1] opens a file; without it
 * a fresh document starts. An option in argv[1] selects the headless
 * print command (--print ...), which never enters the terminal. Any
 * failure before the alt-screen prints to stderr and exits 1. Debug
 * builds print the clean-exit marker (`flo exit:`); leak reports print
 * in every build.
 */

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--elevated-save") == 0) {
        if (argc != 3) {
            tty_diag_eprintf("usage: br4 --elevated-save <socket>\n");
            return TTY_ELEV_EXIT_BAD_REQUEST;
        }
        return tty_elevate_child_main(argv[2]);
    }
    if (argc > 1 && argv[1][0] == '-') {
        TtyCliPrint cl;
        char err[256];
        if (!tty_cli_parse(argc, argv, &cl, err, sizeof err)) {
            tty_diag_eprintf("br4: %s\n", err);
            return 1;
        }
        return tty_cli_run(&cl);
    }
    if (argc > 2) {
        tty_diag_eprintf("usage: br4 [file]\n");
        return 2;
    }
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        tty_diag_eprintf("br4: stdin and stdout must be a terminal\n");
        return 1;
    }

    BrdTtyApp app;
    if (!tty_app_init(&app, tty_term_ops())) {
        if (app.msg[0]) tty_diag_eprintf("br4: %s\n", app.msg);
        tty_app_close(&app);
        return 1;
    }
    /* the recovery decision is taken before the alt screen: an ordinary
     * missing CLI file keeps its stderr message and exit 1, while a
     * matching container defers the open to the prompt */
    TtyRecStartup startup =
        tty_recovery_startup_prepare(&app, argc > 1 ? argv[1] : NULL);
    if (startup == TTY_REC_START_NONE && argv[1]
        && !tty_app_load(&app, argv[1])) {
        tty_diag_eprintf("br4: %s\n", app.msg);
        tty_app_close(&app);
        return 1;
    }
    if (!tty_app_enter_screen(&app)) {
        if (app.msg[0]) tty_diag_eprintf("br4: %s\n", app.msg);
        tty_app_leave_screen(&app);
        tty_app_close(&app);
        return 1;
    }
    if (startup != TTY_REC_START_NONE) tty_recovery_startup_begin(&app);

#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
    /* debug parity with the GUI: invisibles on unless settings.ini says
     * otherwise (the tests link the app objects without this main) */
    if (!app.settings_invis_set) {
        app.edit[0].view.show_invisibles = true;
        app.edit[1].view.show_invisibles = true;
        app.needs_paint = true;
    }
#endif

    while (!app.quit) tty_app_iterate(&app);

    tty_session_commit_exit(&app);
    tty_app_leave_screen(&app);
    tty_recovery_print_signal_error(&app);
    bool failed = app.failed;
    tty_app_close(&app);
    return failed ? 1 : 0;
}
