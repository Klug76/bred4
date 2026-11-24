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

/* UTF-8 overlay text: codepoints are decoded and laid out by the core
 * width table (wide glyphs get a continuation cell); malformed bytes and
 * control characters render as '?'. Returns the cells written. */
int32_t tty_render_text_utf8(struct BrdTtyApp *a, int32_t row, int32_t col,
                             const char *text, uint32_t len, uint32_t fg,
                             uint8_t flags);

/* Display cells of a raw UTF-8 byte range. */
int32_t tty_render_utf8_cells(const char *text, uint32_t len);

/* Byte offset under a screen cell: the cluster start, or its end when the
 * cell is in the right half (the editor's mid-inclusive rule). */
uint32_t tty_render_utf8_byte_at_cell(const char *text, uint32_t len,
                                      int32_t cell);

/* Byte offset of the longest suffix whose display cells fit `room`
 * (left truncation for long overlay labels). */
uint32_t tty_render_utf8_suffix(const char *text, uint32_t len,
                                int32_t room);

/* Fit a path into `room` display cells: keep the root and the tail (up
 * to 60% of the budget, the leaf always survives) with an ellipsis in
 * the middle; a leaf that cannot fit keeps the root and its own end.
 * `out` is always NUL-terminated. */
void tty_render_path_brief(const char *path, int32_t room, char *out,
                           uint32_t cap);
