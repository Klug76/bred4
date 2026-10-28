#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Default-ignorable codepoints used as cluster bases: the render policy
 * substitutes them with U+FFFD and the width policy reserves room for
 * the replacement. */
bool brd_invis_base(uint32_t cp);
