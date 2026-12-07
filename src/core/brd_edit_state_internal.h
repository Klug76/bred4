#pragma once
#include "brd_edit_state.h"
#include "brd_grid.h"

/* Helpers shared between the brd_edit_* translation units. Names keep the
 * es_ prefix: the Win32 edit layer defines its own globals for several of
 * the same concepts and both are linked into bred4.exe. */

/* Common prologue/epilogue of a multi-step command: one history group,
 * one delete note, one insert note, one notification batch. The caller
 * keeps its own prologue (es_drop_block, row validation) and the edit. */
typedef struct {
    BrdEditState *st;
    BrdDoc *doc;
    BrdOpSelSnap pre;
    BrdEditInfo del_ei;
    /* wrap note override: an Enter's split rides alone (the indent
     * insert lands inside the split's re-measured halves) */
    const BrdEditInfo *wrap_note;
    int r0, c0, r1, c1;
    bool had_sel;
    bool group_open;
    bool del_note_valid;
} EsTxn;

bool es_wrap_on(const BrdEditState *st);
uint32_t es_edit_cell_of_col(const BrdEditState *st, int row, uint32_t col);
uint32_t es_wrap_caret_cell(const BrdEditState *st);
uint64_t es_wrap_caret_visual(const BrdEditState *st);
int es_col_of_cell(BrdEditState *st, int row, int32_t cell);
uint32_t es_col_step_portable(BrdEditState *st, int row, uint32_t col,
                              int dir);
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
bool es_caret_cluster_strict(BrdEditState *st, int row,
                             BrdGridCluster *out);
void es_word_move(BrdEditState *st, int dir, int *row, int *col);

bool es_wrap_ensure_layout(BrdEditState *st, const BrdEditViewport *vp);
void es_wrap_measure_viewport(BrdEditState *st,
                              const BrdEditViewport *vp);
void es_wrap_anchor_clear(BrdEditState *st);
void es_wrap_anchor_reseat(BrdEditState *st);
void es_wrap_note_edit(BrdEditState *st, const BrdEditInfo *ei);

BrdOpSelSnap es_sel_snap_of(const BrdEditState *st);
void es_notify_doc_changed(BrdEditState *st, const BrdEditInfo *ei);
void es_after_edit(BrdEditState *st, int new_row, int new_col,
                   uint64_t now_us, const BrdEditViewport *vp);
BrdEditInfo es_range_ei(int r0, int c0, int r1, int c1, bool is_insert);
BrdEditInfo es_range_ei_len(int r0, int c0, int r1, int c1, bool is_insert,
                            uint32_t old_len, uint32_t new_len);
bool es_range_insert_bytes(const BrdEditInfo *ins_ei, uint32_t *out_len);

void es_txn_begin(EsTxn *tx, BrdEditState *st, BrdOpSelSnap pre,
                  bool range_group, bool open_group);
bool es_txn_delete(EsTxn *tx);
void es_txn_note_delete(EsTxn *tx);
void es_txn_end(EsTxn *tx);
void es_txn_finish(EsTxn *tx, const BrdEditInfo *ins_note,
                   int nr, int nc, bool post_sel, uint64_t now_us,
                   const BrdEditViewport *vp);
bool es_delete_selection(BrdEditState *st, const BrdEditViewport *vp,
                         uint64_t now_us);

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
