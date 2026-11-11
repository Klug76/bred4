#pragma once

#include <stdint.h>
#include "brd_lex.h"

void lexa_release(BrdLex *l);
void lexa_reset_watermark(BrdDoc *doc);
bool lexa_line_spans(BrdDoc *doc, int row, uint32_t len,
                     const BrdLexSpan **out, BrdLexTier *tier);
/* Painting path: never scans on demand, rows past the watermark are B. */
bool lexa_line_spans_view(BrdDoc *doc, int row, uint32_t len,
                          const BrdLexSpan **out, BrdLexTier *tier);
