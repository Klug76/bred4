#pragma once
#include "brd_doc.h"

/* Document primitives shared by the brd_doc_* translation units. */

uint32_t count_escapes_in(const uint8_t *p, size_t len);
void escapes_add(BrdDoc *doc, uint32_t n);
void escapes_sub(BrdDoc *doc, uint32_t n);
uint32_t eol_units(BrdEol eol);
bool doc_budget_exact(BrdDoc *doc, uint64_t result_bytes);
bool doc_budget_pool(BrdDoc *doc, uint64_t extra_bytes);
void touch_active_line(BrdLine *line);
void cells_bump(BrdDoc *doc, int row, uint32_t added_cells);
bool apply_replace_series(BrdDoc *doc, const uint8_t *b, uint32_t len,
                          bool forward);
bool apply_replace_spans(BrdDoc *doc, const uint8_t *b, uint32_t len,
                         bool forward);
bool apply_replace_block(BrdDoc *doc, const uint8_t *b, uint32_t len,
                         bool forward);
/* brd_doc.c internals reused by the replace-block TU. */
bool doc_lines_reserve(BrdDoc *doc, int rows);
void doc_lines_shrink(BrdDoc *doc, int rows);
void doc_commit_begin(BrdDoc *doc);
void doc_commit_end(BrdDoc *doc);
void doc_drop_line_deriv(BrdDoc *doc, BrdLine *line);
void doc_max_cells_rows_shift(BrdDoc *doc, int at, int delta);
bool activate_line(BrdDoc *doc, int row);
bool doc_pool_retry(BrdDoc *doc, uint64_t need);
bool doc_activate_line(BrdDoc *doc, int row);
bool doc_gap_reserve(BrdDoc *doc, int row, uint32_t add);
bool doc_hist_prepare_plan(BrdDoc *doc, const BrdHistPush *pushes, int n,
                           bool begin_group, BrdHistPlan *plan);
uint32_t cells_walk(const uint8_t *text, uint32_t len, int tab_size);
int64_t cells_after_edit(BrdDoc *doc, int row, uint32_t cells_before,
                         uint32_t edit_byte, const uint8_t *old_text,
                         uint32_t old_len, uint32_t new_len,
                         uint32_t *out_stable_byte, bool *out_unresolved);
void cells_apply_edit(BrdDoc *doc, int row, uint32_t cells_before,
                      int64_t delta, bool unresolved, uint32_t edit_byte,
                      uint32_t old_len, uint32_t new_len, uint32_t stable);
bool split_line_at(BrdDoc *doc, int row, int col, BrdEol new_head_eol);
bool merge_lines_at(BrdDoc *doc, int row);
bool delete_range_content(BrdDoc *doc, int r0, uint32_t c0, int r1,
                          uint32_t c1);
bool insert_range_content(BrdDoc *doc, int row, uint32_t col,
                          const uint8_t *b, uint32_t len, int *out_rows,
                          int *out_end_col);
bool blob_last_piece(const uint8_t *b, uint32_t len, uint32_t *out_n,
                     uint32_t *out_last_len);
void fill_range_out(const BrdUndoOp *op, BrdGroupRange *out_range);

#if FLO_DEBUG_MODE > 0
void text_verify(const uint8_t *p, size_t len, const char *where);
#endif
