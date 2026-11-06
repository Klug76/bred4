#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_lex_a_tables.h"

/*
 * brd_lex_a.h — tier-A matching engine over the generated tables.
 *
 * The VM is a Pike priority-thread machine: every rule program is matched
 * independently, first matching rule at a position wins (TextMate order).
 * Spans are ephemeral and line-relative; later spans win per byte.
 *
 * A2 provides the engine and a flat single-line driver. A3 adds the
 * persistent context stack, pad and background scan.
 */

typedef struct BrdLexAVm BrdLexAVm;

typedef struct {
    uint32_t start;
    uint32_t end;
    uint8_t  kind;
    uint8_t  pad;
} BrdLexASpan;

/* Caps layout: 2 * BRD_LEX_A_MAX_SLOTS entries, UINT32_MAX = unset. */
BrdLexAVm *brd_lex_a_vm_new(const BrdLexAGrammar *g);
void       brd_lex_a_vm_free(BrdLexAVm *vm);

/* Match one program at `pos` in a single line. Returns the end offset or
 * -1. `scan_start` anchors \G (it is the start of the current match run,
 * not the attempt position). require_end >= 0 demands MATCH exactly there.
 * caps may be NULL; otherwise it receives resolved SAVE slots. */
int32_t brd_lex_a_match(BrdLexAVm *vm, uint32_t prog,
                        const uint8_t *line, uint32_t len,
                        uint32_t pos, uint32_t scan_start,
                        int32_t require_end, uint32_t *caps);

/* Try the rules of `state` at `pos` in table order. Returns the rule index
 * or -1; out_end and caps describe the winning match. */
int32_t brd_lex_a_state_try(BrdLexAVm *vm, uint32_t state,
                            const uint8_t *line, uint32_t len,
                            uint32_t pos, uint32_t scan_start,
                            uint32_t *out_end, uint32_t *caps);

/* Flat A2 scan of one line from the grammar root. Contexts live only
 * inside this call; A3 replaces this with the persistent stack. Returns
 * the number of spans produced (may exceed cap when *overflow). */
int brd_lex_a_line_flat(BrdLexAVm *vm, const uint8_t *line, uint32_t len,
                        BrdLexASpan *out, uint32_t cap, bool *overflow);

/* Flat A2 scan of a whole buffer with a persistent context stack; lines
 * are split on '\n' and the newline is part of the last line's limit.
 * Span offsets are absolute in `text`. This is the r6 tokenize shape
 * without pad/watermark; A3 adds those. */
int brd_lex_a_text_flat(BrdLexAVm *vm, const uint8_t *text, uint32_t len,
                        BrdLexASpan *out, uint32_t cap, bool *overflow);
