#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_lex_vm_tables.h"

/*
 * brd_lex_vm.h — tier-A matching engine over the generated tables.
 *
 * The VM is a Pike priority-thread machine: every rule program is matched
 * independently, first matching rule at a position wins (TextMate order).
 * Spans are ephemeral and line-relative; later spans win per byte.
 *
 * A2 provides the engine and a flat single-line driver. A3 adds the
 * persistent context stack, pad and background scan. A4 adds capture
 * sub-spans, deterministic backreferences and begin-capture text atoms.
 */

typedef struct BrdLexVm BrdLexVm;
typedef struct BrdLexVmStacks BrdLexVmStacks;

typedef struct {
    uint32_t state;
    uint32_t ext_idx;      /* begin-capture text entry, 0 = none */
    uint32_t anchor;       /* \G anchor to restore when this frame pops */
    uint8_t  begin_eol;    /* begin match reached the line end */
    uint32_t caps[BRD_LEX_VM_MAX_SLOTS];
} BrdLexVmFrame;

typedef struct {
    uint32_t start;
    uint32_t end;
    uint8_t  kind;
    uint8_t  pad;
} BrdLexVmSpan;

/* Caps layout: 2 * BRD_LEX_VM_MAX_SLOTS entries, UINT32_MAX = unset. */
BrdLexVm *brd_lex_vm_new(const BrdLexVmGrammar *g);
void       brd_lex_vm_free(BrdLexVm *vm);

/* Match one program at `pos` in a single line. Returns the end offset or
 * -1. `scan_start` anchors \G (it is the start of the current match run,
 * not the attempt position). require_end >= 0 demands MATCH exactly there.
 * caps may be NULL; otherwise it receives resolved SAVE slots. */
int32_t brd_lex_vm_match(BrdLexVm *vm, uint32_t prog,
                        const uint8_t *line, uint32_t len,
                        uint32_t pos, uint32_t scan_start,
                        int32_t require_end, uint32_t *caps);

/* Try the rules of `state` at `pos` in table order. Returns the rule index
 * or -1; out_end and caps describe the winning match. */
int32_t brd_lex_vm_state_try(BrdLexVm *vm, uint32_t state,
                            const uint8_t *line, uint32_t len,
                            uint32_t pos, uint32_t scan_start,
                            uint32_t *out_end, uint32_t *caps);

/* Flat A2 scan of one line from the grammar root. Contexts live only
 * inside this call; A3 replaces this with the persistent stack. Returns
 * the number of spans produced (may exceed cap when *overflow). */
int brd_lex_vm_line_flat(BrdLexVm *vm, const uint8_t *line, uint32_t len,
                        BrdLexVmSpan *out, uint32_t cap, bool *overflow);

/* Flat A2 scan of a whole buffer with a persistent context stack; lines
 * are split on '\n' and the newline is part of the last line's limit.
 * Span offsets are absolute in `text`. This is the r6 tokenize shape
 * without pad/watermark; A3 adds those. */
int brd_lex_vm_text_flat(BrdLexVm *vm, const uint8_t *text, uint32_t len,
                        BrdLexVmSpan *out, uint32_t cap, bool *overflow);

/* ── persistent context stacks (A3) ──────────────────────────────────── */

/* Stack id 0 is the document root; 0xFFFF means unknown/overflow. */
BrdLexVmStacks *brd_lex_vm_stacks_new(const BrdLexVmGrammar *g);
void            brd_lex_vm_stacks_free(BrdLexVmStacks *st);
void            brd_lex_vm_stacks_reset(BrdLexVmStacks *st);

/* Expand an id into frames[0]=root, frames[1..] = pushes. Returns the
 * frame count or -1 when the id is unknown / deeper than cap. */
int      brd_lex_vm_stack_expand(BrdLexVmStacks *st, uint32_t id,
                                BrdLexVmFrame *frames, int cap);
/* Fold frames[1..depth-1] into an id (frames[0] must be the root).
 * Returns 0xFFFF when the id space is exhausted. */
uint32_t brd_lex_vm_stack_intern(BrdLexVmStacks *st, const BrdLexVmFrame *frames,
                                int depth);

/* Document-position flags for the row scanner: TextMate anchors \A and \z
 * are absolute document bounds, not line bounds. */
#define BRD_LEX_VM_DOC_START 0x01u
#define BRD_LEX_VM_DOC_END   0x02u

/* Scan one document line: `text` holds the line plus its EOL bytes,
 * `len` includes them, `line_end` is the line length without EOL.
 * doc_flags marks the first/last row of the document so \A and \z match
 * only there. Span offsets are line-relative and clamped to line_end.
 * Returns the span count or -1 (unknown stack / interning overflow). */
int brd_lex_vm_scan_row(BrdLexVm *vm, BrdLexVmStacks *st,
                       uint32_t start_stack, const uint8_t *text,
                       uint32_t len, uint32_t line_end, uint8_t doc_flags,
                       BrdLexVmSpan *out, uint32_t cap, bool *overflow,
                       uint32_t *end_stack);

/* ── debug seams (FLO_DEBUG_MODE) ─────────────────────────────────────── */

#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
/* Caps pool limit in nodes (default 1<<17); clamped to the allocated pool.
 * Exhaustion sets the VM flag and makes the next scan degrade to tier B. */
void brd_lex_vm_debug_set_cap_limit(BrdLexVm *vm, uint32_t limit);
bool brd_lex_vm_debug_cap_oom(const BrdLexVm *vm);
/* Turns the space/tab run failure memo off for differential tests and
 * resets the skipped-attempt counter. */
void brd_lex_vm_debug_set_ws_run(bool enabled);
uint64_t brd_lex_vm_debug_ws_run_skips(void);
/* Turns the reverse lookbehind matcher off for differential tests and
 * resets the reverse-hit counter. */
void brd_lex_vm_debug_set_rev(bool enabled);
uint64_t brd_lex_vm_debug_rev_matches(void);
/* Turns the markdown fence-family fast path off for differential tests and
 * resets the family-hit counter. */
void brd_lex_vm_debug_set_fence(bool enabled);
uint64_t brd_lex_vm_debug_fence_hits(void);
#endif
