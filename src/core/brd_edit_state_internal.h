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

BrdOpSelSnap es_sel_snap_of(const BrdEditState *st);
void es_notify_doc_changed(BrdEditState *st, const BrdEditInfo *ei);
void es_block_set_active(BrdEditState *st, int row, int32_t cell);
bool es_block_is_axis(const BrdEditState *st);
bool es_block_axis_insert(BrdEditState *st, const uint8_t *payload,
                          uint32_t len, uint64_t now_us,
                          const BrdEditViewport *vp);
bool es_block_axis_enter(BrdEditState *st, uint64_t now_us,
                         const BrdEditViewport *vp);
bool es_block_axis_backspace(BrdEditState *st, uint64_t now_us,
                             const BrdEditViewport *vp);
bool es_block_axis_delete(BrdEditState *st, uint64_t now_us,
                          const BrdEditViewport *vp);
bool es_block_replace(BrdEditState *st, const uint8_t *payload, uint32_t len,
                      uint64_t now_us, const BrdEditViewport *vp);
bool es_block_delete(BrdEditState *st, uint64_t now_us,
                     const BrdEditViewport *vp);
bool es_block_tab(BrdEditState *st, bool outdent, uint64_t now_us,
                  const BrdEditViewport *vp);
bool es_block_collapse_to_cell(BrdEditState *st, int32_t cell,
                               uint64_t now_us, const BrdEditViewport *vp);
bool es_block_move(BrdEditState *st, BrdEditMove cmd, bool extend,
                   uint64_t now_us, const BrdEditViewport *vp);
bool es_block_copy_text(BrdEditState *st, uint8_t **out, uint32_t *out_len);
bool es_block_paste_rows(BrdEditState *st, const uint8_t *const *rows,
                         const uint32_t *row_lens, int nrows,
                         bool force_full, uint64_t now_us,
                         const BrdEditViewport *vp);
uint32_t es_paste_cells_from(uint32_t start_cell, const uint8_t *p,
                             uint32_t len, int tab_size);
