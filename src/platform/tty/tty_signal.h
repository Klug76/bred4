#pragma once
#include <stdbool.h>

/* Process-wide quit/stop flags and signal dispositions for the editor.
 * Handlers only store a flag; the loop does the terminal work. */

bool tty_signal_install_app(void);
void tty_signal_restore_app(void);
bool tty_signal_quit_pending(void);
bool tty_signal_stop_pending(void);
void tty_signal_clear_quit(void);
void tty_signal_clear_stop(void);
void tty_signal_stop_self(void);
void tty_signal_reset_child(void);

void tty_signal_debug_set_quit(bool on);
void tty_signal_debug_set_stop(bool on);
