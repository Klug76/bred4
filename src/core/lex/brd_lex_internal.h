#pragma once

#include "brd_lex.h"
#include "brd_lex_b.h"
#include "brd_lex_spans.h"
#include "brd_lex_vm.h"

/* Facade-owned document lexer: the shared span output plus both tiers.
 * Only brd_lex.c and brd_lex_a.c include this definition; the tier
 * modules take their sub-structs explicitly. */

/* Row-keyed store of tier-A spans. The background scan produces them for
 * every row it crosses; discarding the spans made painting rescan every
 * visible row with the VM, which is where Page Up/Down stalls came from.
 * Direct-mapped by row: a viewport and the scan frontier are consecutive
 * rows, so they do not collide; the arena is reset when it fills. */
typedef struct {
    uint32_t row;
    uint32_t version;
    uint32_t off;
    uint32_t count;
    uint32_t gen;       /* publish generation; 0 never stored (see put) */
    bool     valid;
} BrdLexRowSpans;

#define LEX_ROW_SPAN_SLOTS 1024u
#define LEX_ROW_SPAN_BYTES (1024u * 1024u)
/* Entry version of a row whose spans may predate an edit: rejected until
 * the scan republishes the row or proves the rows above the edit unchanged. */
#define LEX_ROW_SPAN_STALE UINT32_MAX
/* Entry version of a row below an in-line edit: the text did not change, so
 * the last published spans keep painting until the scan republishes the row.
 * Cleared to STALE when a line-count change may have moved the row. */
#define LEX_ROW_SPAN_OLD (UINT32_MAX - 1u)

/* A visible band the scan must not evict, keyed by an opaque owner id so
 * two split panes can pin their viewports at the same time. */
typedef struct {
    uintptr_t owner;
    int       first;
    int       last;
    uint64_t  seq;
} BrdLexPin;

#define BRD_LEX_PIN_SLOTS 4

struct BrdLex {
    BrdLang             lang;
    const BrdLexTable  *table;
    BrdLexB             b;
    BrdLexSpans         s;
    const BrdLexVmGrammar *a_g;
    BrdLexVm          *a_vm;
    BrdLexVmStacks      *a_st;
    uint32_t            a_scan_stack;
    uint32_t            a_old_valid_to;
    int                 a_next_row;
    int                 a_converge_max;
    bool                a_converge;
    int                 a_edit_min;   /* union of rows edited since the last */
    int                 a_edit_max;   /* scan caught up with the edits      */
    int                 a_note_lines; /* line count at the last edit note   */
    uint32_t            a_pad_rows;
    uint8_t            *a_buf;
    uint32_t            a_buf_cap;
    bool                a_oom;
    bool                a_oom_retry;
    BrdLexRowSpans     *a_rows;
    BrdLexSpan         *a_span_buf;
    uint32_t            a_span_used;
    uint32_t            a_span_cap;
    uint32_t            a_span_gen;
    BrdLexPin           a_pins[BRD_LEX_PIN_SLOTS];
    uint64_t            a_pin_seq;
};
