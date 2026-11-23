#include <stdio.h>

#include "platform/tty/tty_app.h"
#include "platform/tty/tty_session.h"
#include "platform/tty/tty_term.h"

/*
 * br4 — the bred4 terminal front-end. argv[1] opens a file; without it
 * a fresh document starts. Any failure before the alt-screen prints to
 * stderr and exits 1; the clean-exit marker is the `flo exit:` line.
 */

int main(int argc, char **argv)
{
    if (argc > 2) {
        fprintf(stderr, "usage: br4 [file]\n");
        return 2;
    }

    BrdTtyApp app;
    if (!tty_app_init(&app, tty_term_ops())) {
        if (app.msg[0]) fprintf(stderr, "br4: %s\n", app.msg);
        return 1;
    }
    if (argv[1] && !tty_app_load(&app, argv[1])) {
        fprintf(stderr, "br4: %s\n", app.msg);
        tty_app_close(&app);
        return 1;
    }
    if (!tty_app_enter_screen(&app)) {
        tty_app_leave_screen(&app);
        tty_app_close(&app);
        return 1;
    }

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

    tty_session_capture_view(&app);
    tty_session_commit_mru(&app);
    tty_session_commit_prefs(&app);
    tty_app_leave_screen(&app);
    bool failed = app.failed;
    tty_app_close(&app);
    return failed ? 1 : 0;
}
