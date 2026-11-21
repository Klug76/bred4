#pragma once
#include <stdint.h>

/* Conservative font-independent cell width: one cell only for codepoints
 * the primary mono font has at a one-cell advance, plus the exceptions in
 * brd_width.c; everything else takes two. Over-estimation is deliberate —
 * the grid stays correct without measuring the font. */
uint16_t brd_width_cells(uint32_t cp);

/* Ambiwidth override: 1 = the ambiguous-by-terminal glyphs stay one
 * cell (the TTY narrow mode). Default 0 — the conservative table is
 * shared with the GUI and stays untouched. */
void brd_width_set_ambiwidth(int narrow);
