#pragma once
#include <stdbool.h>

/*
 * tty_scan.h — the background scan driver: the port of the win scan
 * tick (win_edit_input.c scan_step_timer) onto the ops clock. Order per
 * tick: max_cells/wrap through brd_edit_scan_step, then the lex/diag
 * block behind the input quiet window, the evict sweep once a second.
 * All budgets measure ops.now_us — the core never times itself.
 */

struct BrdTtyApp;

/* Every input event postpones the heavy tier-A steps (LEX_INPUT_QUIET_MS). */
void tty_scan_quiet_touch(struct BrdTtyApp *a);

/* One idle iteration: budgeted scan quants, the quiet-gated lex/diag
 * block, the deriv evict sweep. Sets needs_paint on published work. */
void tty_scan_tick(struct BrdTtyApp *a);

/* After a document install: pin the viewport, scan towards the visible
 * band (prime budgets), repair the visible rows. */
void tty_scan_prime(struct BrdTtyApp *a);

/* Anything left to scan (drives the statusline progress). */
bool tty_scan_pending(struct BrdTtyApp *a);

/* Lex scan progress 0..1, or -1 when not running. */
float tty_scan_progress(struct BrdTtyApp *a);
