#pragma once

#include <stdint.h>
#include "brd_lex.h"
#include "brd_lex_spans.h"

/* State of the line at `pos`: a scanner checkpoint. It depends on the
 * line content and the table only, so lex_gen (tier-A progress) does not
 * invalidate it; attach/version resets do. */
typedef struct {
    uint32_t pos;
    uint16_t st;
    uint8_t  quote;
    uint8_t  esc;
    uint8_t  skip;      /* s[pos] pairs with s[pos - 1] */
    uint8_t  comment;
    uint32_t csv_col;
} SliceSeed;

/* Tier-B state private to the scanner: the per-row cross-row state array
 * and the slice checkpoint grid. The span cache and kind map are shared
 * with tier A and stay in BrdLex. */
typedef struct {
    uint16_t *state;
    uint32_t  state_cap;
    uint32_t  state_valid_to;
    uint32_t  state_version;
    int       seed_valid;
    SliceSeed seed;
    SliceSeed *ckpts;
    uint32_t  ckpt_count;
    uint32_t  ckpt_cap;
    uint32_t  slice_row;
    uint32_t  slice_version;
    uint32_t  dbg_replay;
} BrdLexB;

typedef enum {
    LEXB_OK = 0,
    LEXB_RESET,   /* the state array was invalidated for a new version */
    LEXB_OOM,
} LexbEnsure;

void       lexb_free(BrdLexB *b);
void       lexb_reset(BrdLexB *b, uint32_t version);
LexbEnsure lexb_ensure_state(BrdLexB *b, BrdDoc *doc, const BrdLexTable *t,
                             int row);
uint16_t   lexb_state_at(const BrdLexB *b, int row);
void       lexb_store_state(BrdLexB *b, int row, uint16_t st);
void       lexb_slice_seed(BrdLexB *b, BrdDoc *doc, const BrdLexTable *t,
                           int row, const uint8_t *s, uint32_t start,
                           uint32_t len, SliceSeed *seed);
int        lexb_line_spans(BrdDoc *doc, BrdLexB *b, const BrdLexTable *t,
                           BrdLexSpans *s, int row, uint32_t start,
                           uint32_t end, const BrdLexSpan **out,
                           BrdLexTier *tier);
uint32_t   lexb_debug_replay(const BrdLexB *b);
