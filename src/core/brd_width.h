#pragma once
#include <stdint.h>

/* Conservative font-independent cell width: one cell only for codepoints
 * the primary mono font has at a one-cell advance, plus the exceptions in
 * brd_width.c; everything else takes two. Over-estimation is deliberate —
 * the grid stays correct without measuring the font. */
uint16_t brd_width_cells(uint32_t cp);
