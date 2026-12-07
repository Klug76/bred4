#pragma once
#include "brd_edit_state.h"

/* Helpers shared between the brd_edit_* translation units. Names keep the
 * es_ prefix: the Win32 edit layer defines its own globals for several of
 * the same concepts and both are linked into bred4.exe. */

bool es_wrap_on(const BrdEditState *st);
uint32_t es_edit_cell_of_col(const BrdEditState *st, int row, uint32_t col);
uint32_t es_wrap_caret_cell(const BrdEditState *st);
void es_scroll_to_rows(BrdEditState *st, int32_t val,
                       const BrdEditViewport *vp);
void es_scroll_to_cells(BrdEditState *st, int32_t val,
                        const BrdEditViewport *vp);
void es_clamp_scroll(BrdEditState *st, const BrdEditViewport *vp);
void es_ensure_caret_visible(BrdEditState *st,
                             const BrdEditViewport *vp);
void es_drop_block(BrdEditState *st);
void es_goal_of_caret(BrdEditState *st);
void es_bracket_refresh(BrdEditState *st);

bool es_wrap_ensure_layout(BrdEditState *st, const BrdEditViewport *vp);
void es_wrap_measure_viewport(BrdEditState *st,
                              const BrdEditViewport *vp);
void es_wrap_anchor_clear(BrdEditState *st);
void es_wrap_anchor_reseat(BrdEditState *st);
