#pragma once
#include "brd_edit_state.h"

/* Helpers shared between the brd_edit_* translation units. Names keep the
 * es_ prefix: the Win32 edit layer defines its own globals for several of
 * the same concepts and both are linked into bred4.exe. */

bool es_wrap_on(const BrdEditState *st);
uint32_t es_edit_cell_of_col(const BrdEditState *st, int row, uint32_t col);
void es_scroll_to_rows(BrdEditState *st, int32_t val,
                       const BrdEditViewport *vp);
void es_scroll_to_cells(BrdEditState *st, int32_t val,
                        const BrdEditViewport *vp);
void es_drop_block(BrdEditState *st);
