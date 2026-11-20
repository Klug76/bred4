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

/* Dispatch one decoder event into the app (keys, text, paste stream,
 * resize, OSC 52). */
void tty_keys_event(struct BrdTtyApp *a, const BrdTtyEvent *ev);

/* The exec fallback of the clipboard flow (the OSC 52 query timed out). */
void tty_keys_paste_via_exec(struct BrdTtyApp *a, bool plain);
