#pragma once
#include <stdbool.h>
#include "platform/tty/tty_decode.h"

/*
 * tty_keys.h — the CUA key table (docs/keys.md snapshot, 2026-10-21)
 * from decoder events to core commands. Two-pass matching like the win
 * hotkeys: exact mods first, then a shift-blind pass so Shift-only
 * stays the uniform "extend" modifier. Ctrl-digits are unreachable on
 * legacy xterm, so invisibles also binds Alt+8.
 */

struct BrdTtyApp;

/* The app-level actions (the bind table and the menu share them). */
typedef enum {
    TTY_ACT_NONE = 0,
    TTY_ACT_MOVE,
    TTY_ACT_MARK,
    TTY_ACT_CMD,
    TTY_ACT_TEXT,
    TTY_ACT_TAB,
    TTY_ACT_COPY,
    TTY_ACT_CUT,
    TTY_ACT_PASTE,
    TTY_ACT_PASTE_PLAIN,
    TTY_ACT_SAVE,
    TTY_ACT_QUIT,
    TTY_ACT_WRAP,
    TTY_ACT_INVIS,
    TTY_ACT_MENU,
    TTY_ACT_ABOUT,
    TTY_ACT_OPEN,
    TTY_ACT_NEW,
    TTY_ACT_SAVE_AS,
    TTY_ACT_RELOAD,
    TTY_ACT_RELOAD_AS,
    TTY_ACT_GOTO,
    TTY_ACT_FIND,
    TTY_ACT_FIND_NEXT,
    TTY_ACT_FIND_PREV,
    TTY_ACT_REPLACE,
    TTY_ACT_GUTTER,
    TTY_ACT_SPLIT,
    TTY_ACT_FOCUS,
    TTY_ACT_OPEN_RECENT,
    TTY_ACT_MRU_CLEAR,
    TTY_ACT_RECOVERY,
    TTY_ACT_SETTINGS,
    TTY_ACT_SYNTAX,
    TTY_ACT_PRINT,
    TTY_ACT_PRINT_PDF
} TtyAction;

/* Dispatch one decoder event into the app (keys, text, paste stream,
 * resize, OSC 52). */
void tty_keys_event(struct BrdTtyApp *a, const BrdTtyEvent *ev);

/* Run one app action. */
void tty_keys_exec_action(struct BrdTtyApp *a, TtyAction act, int arg,
                          bool extend);

/* Paste into the focused surface: the prompt takes the in-session store
 * directly, everything else goes through the system clipboard flow. */
void tty_keys_paste_flow(struct BrdTtyApp *a, bool plain);

/* First codepoint of a TEXT event; 0 when the event carries no text. */
uint32_t tty_ev_first_cp(const BrdTtyEvent *ev);

/* Unmodified TEXT event helpers for modal single-key handlers: the
 * inline CSI-u form or the borrowed slice; 0 when modified, empty or
 * (for byte) not a single ASCII byte. */
uint32_t tty_ev_text_cp(const BrdTtyEvent *ev);
uint8_t tty_ev_text_byte(const BrdTtyEvent *ev);

/* The QWERTY letter printed at the same physical key (JCUKEN → QWERTY),
 * so Alt+letter shortcuts do not depend on the input layout. */
uint32_t tty_key_qwerty_letter(uint32_t cp);

/* The exec fallback of the clipboard flow (the OSC 52 query timed out). */
void tty_keys_paste_via_exec(struct BrdTtyApp *a, bool plain);

/* Continue what the dirty-confirm dialog guarded (after Save As). */
void tty_keys_confirm_resume(struct BrdTtyApp *a);

/* Finalize an in-flight bracketed paste before a recovery snapshot. */
void tty_keys_finalize_paste(struct BrdTtyApp *a);

/* Test seams for paste cap / allocation failure. */
void tty_keys_debug_set_paste_cap(uint32_t cap);
void tty_keys_debug_set_paste_oom(bool on);
