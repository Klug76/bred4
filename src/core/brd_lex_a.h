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
 * persistent context stack, pad and background scan. A4 adds capture
 * sub-spans, deterministic backreferences and begin-capture text atoms.
 */

typedef struct BrdLexAVm BrdLexAVm;
typedef struct BrdLexAStacks BrdLexAStacks;

typedef struct {
    uint32_t state;
    uint32_t ext_idx;      /* begin-capture text entry, 0 = none */
    uint32_t anchor;       /* \G anchor to restore when this frame pops */
    uint32_t caps[BRD_LEX_A_MAX_SLOTS];
} BrdLexAFrame;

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

/* ── persistent context stacks (A3) ──────────────────────────────────── */

/* Stack id 0 is the document root; 0xFFFF means unknown/overflow. */
BrdLexAStacks *brd_lex_a_stacks_new(const BrdLexAGrammar *g);
void            brd_lex_a_stacks_free(BrdLexAStacks *st);
void            brd_lex_a_stacks_reset(BrdLexAStacks *st);

/* Expand an id into frames[0]=root, frames[1..] = pushes. Returns the
 * frame count or -1 when the id is unknown / deeper than cap. */
int      brd_lex_a_stack_expand(BrdLexAStacks *st, uint32_t id,
                                BrdLexAFrame *frames, int cap);
/* Fold frames[1..depth-1] into an id (frames[0] must be the root).
 * Returns 0xFFFF when the id space is exhausted. */
uint32_t brd_lex_a_stack_intern(BrdLexAStacks *st, const BrdLexAFrame *frames,
                                int depth);

/* Scan one document line: `text` holds the line plus its EOL bytes,
 * `len` includes them, `line_end` is the line length without EOL.
 * Span offsets are line-relative and clamped to line_end. Returns the span
 * count or -1 (unknown stack / interning overflow). */
int brd_lex_a_scan_row(BrdLexAVm *vm, BrdLexAStacks *st,
                       uint32_t start_stack, const uint8_t *text,
                       uint32_t len, uint32_t line_end,
                       BrdLexASpan *out, uint32_t cap, bool *overflow,
                       uint32_t *end_stack);

/* ── debug seams (FLO_DEBUG_MODE) ─────────────────────────────────────── */

#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
/* Caps pool limit in nodes (default 1<<17); clamped to the allocated pool.
 * Exhaustion sets the VM flag and makes the next scan degrade to tier B. */
void brd_lex_a_vm_debug_set_cap_limit(BrdLexAVm *vm, uint32_t limit);
bool brd_lex_a_vm_debug_cap_oom(const BrdLexAVm *vm);
#endif
