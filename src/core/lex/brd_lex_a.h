#pragma once

#include <stdint.h>
#include "brd_lex.h"

void lexa_release(BrdLex *l);
void lexa_reset_watermark(BrdDoc *doc);
bool lexa_line_spans(BrdDoc *doc, int row, uint32_t len,
                     const BrdLexSpan **out, BrdLexTier *tier);
/* Painting path: never runs the VM. Serves tier-A spans when the background
 * scan has already published this row, or the row is below an in-line edit
 * and still carries its pre-edit spans; otherwise the caller falls back to
 * tier B. */
bool lexa_line_spans_view(BrdDoc *doc, int row, uint32_t len,
                          const BrdLexSpan **out, BrdLexTier *tier);
/* True when the row's tier-A spans are confirmed by the background scan
 * (paint key invalidation). */
bool lexa_row_spans_ready(const BrdDoc *doc, int row);
/* Paint generation of the row's tier-A spans; 0 when the row has no A spans
 * to paint. A row below an in-line edit keeps its pre-edit generation until
 * the scan republishes it, so its cache entry survives the edit. */
uint32_t lexa_row_span_gen(const BrdDoc *doc, int row);
/* Visible band the scan must not evict (first > last clears). The legacy
 * call acts as owner 0; split panes pin their viewports under their own
 * owner keys. */
void lexa_pin_rows(BrdDoc *doc, int first, int last);
void lexa_pin_rows_for(BrdDoc *doc, uintptr_t owner, int first, int last);
void lexa_pin_clear(BrdDoc *doc, uintptr_t owner);
/* Republish rows [first, last] already crossed by the scan (below the scan
 * head) that were evicted from the row store, up to max_rows. Runs the VM
 * per row; the platform calls it from the background tick, never from
 * paint. */
int lexa_republish_rows(BrdDoc *doc, int first, int last, int max_rows);
/* Content change at rows [min_row, max_row]: spans above min_row stay valid,
 * rows below max_row keep painting their last published spans when the line
 * count did not change, the rest wait for the scan to republish them. The
 * union of the edits is what the convergence shortcut is allowed to trust. */
void lexa_spans_cache_note_edit(BrdLex *l, uint32_t version, int line_count,
                                int min_row, int max_row);
