#pragma once

#include <stdint.h>
#include "brd_lex.h"

void lexa_release(BrdLex *l);
void lexa_reset_watermark(BrdDoc *doc);
bool lexa_line_spans(BrdDoc *doc, int row, uint32_t len,
                     const BrdLexSpan **out, BrdLexTier *tier);
/* Painting path: never runs the VM. Serves tier-A spans only when the
 * background scan has already published this row; otherwise the caller
 * falls back to tier B. */
bool lexa_line_spans_view(BrdDoc *doc, int row, uint32_t len,
                          const BrdLexSpan **out, BrdLexTier *tier);
/* True when the row's tier-A spans are published (paint key invalidation). */
bool lexa_row_spans_ready(const BrdDoc *doc, int row);
/* Content change at rows [min_row, max_row]: spans above min_row stay valid,
 * the rest wait for the scan to republish them. The union of the edits is
 * what the convergence shortcut is allowed to trust. */
void lexa_spans_cache_note_edit(BrdLex *l, uint32_t version, int min_row,
                                int max_row);
