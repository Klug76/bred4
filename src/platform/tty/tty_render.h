#pragma once
#include <stdint.h>
#include <stdbool.h>

/*
 * tty_render.h — frame building for br4: visible rows → cells from the
 * doc's cluster map (the caret-layout truth), selection/block as
 * REVERSE, the statusline as the last row, then the diff emit through
 * tty_paint and the caret cursor placement.
 */

struct BrdTtyApp;

/* Build the frame into a->cur, diff against a->prev, write the bytes,
 * then move the terminal cursor onto the caret cell. */
void tty_render_paint(struct BrdTtyApp *a);
