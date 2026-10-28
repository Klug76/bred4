#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Codepoints brd_grid_slice_to_utf16 replaces with U+FFFD when
 * show_invisibles is on. Kept shared so the width policy reserves room
 * for the replacement glyph. */
bool brd_invis_base(uint32_t cp);
