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

/* The line-number column width when the gutter is on (0 = off). */
int32_t tty_render_gutter_width(struct BrdTtyApp *a);

/* Overlay primitives (menu/prompt panels): cells into the frame buffer
 * only — the diff emits the bytes. Both clip to the screen; text_out
 * takes ASCII (other bytes become '?') and returns the cells written. */
void tty_render_fill_rect(struct BrdTtyApp *a, int32_t row, int32_t col,
                          int32_t rows, int32_t cols, uint32_t fg,
                          uint8_t flags);
int32_t tty_render_text_out(struct BrdTtyApp *a, int32_t row, int32_t col,
                            const char *text, uint32_t fg, uint8_t flags);

/* One arbitrary codepoint cell (menu checkmarks); width 1. */
void tty_render_put_cp(struct BrdTtyApp *a, int32_t row, int32_t col,
                       uint32_t cp, uint32_t fg, uint8_t flags);
