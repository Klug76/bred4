#pragma once

#include <stdint.h>
#include "brd_lex.h"

/*
 * State word of a tier-B line; it never touches BrdLine.pad:
 *   bit0 block comment, bit1 MD fence, bit2 MD table, bit3 XML CDATA,
 *   bit4 block comment inside an MD fence, bits5..7 fence language id,
 *   bit8 multi-line string, bit9 its delimiter is a double quote,
 *   bit11 the previous CONF line ended with a continuation backslash.
 */
#define LS_BLOCK        0x001u
#define LS_FENCE        0x002u
#define LS_TABLE        0x004u
#define LS_CDATA        0x008u
#define LS_FENCE_BLOCK  0x010u
#define LS_FENCE_SHIFT  5u
#define LS_FENCE_MASK   0x0E0u
/* Multi-line string that continues on the next row: C# verbatim
 * (@"..."), PowerShell here-string (@" ... "@) and Python triple-quoted
 * strings. LS_MLDQ says the delimiter is a double quote, else a single
 * quote; LS_MLTRIPLE marks the three-quote form. */
#define LS_MLSTR        0x100u
#define LS_MLDQ         0x200u
#define LS_MLTRIPLE     0x400u
#define LS_CONF_CONT    0x800u
#define LS_DECK         0x1000u

/* How a string marks a delimiter as content: a backslash, a doubled
 * delimiter, or PowerShell's backtick (double quotes) plus doubling. */
enum { QUOTE_ESC_BACKSLASH = 0, QUOTE_ESC_DOUBLED, QUOTE_ESC_PS };

/* Span sink of one scan segment. The flags describe the construct open at
 * the segment end, for slice seeds: an unterminated string (and its escape
 * style), a doubled-quote string closed by the very last byte (the next
 * byte may still pair with it), or a line comment that runs to the end. */
typedef struct {
    BrdLexSpan *out;
    uint32_t    cap;
    uint32_t    count;
    uint32_t    base;
    int         overflow;
    uint8_t     open_quote;
    uint8_t     open_esc;
    uint8_t     edge_quote;
    uint8_t     edge_esc;
    uint8_t     line_comment;
    uint8_t     quote_skip;
    uint32_t    csv_col;
} EmitCtx;

static inline void clear_bits(uint16_t *state, unsigned bits)
{
    *state = (uint16_t)(*state & ~bits);
}

static inline void emit(EmitCtx *e, int start, int end, int kind)
{
    if (end <= start || !e->out) return;
    if (e->count >= e->cap) {
        e->overflow = 1;
        return;
    }
    e->out[e->count].start = e->base + (uint32_t)start;
    e->out[e->count].end = e->base + (uint32_t)end;
    e->out[e->count].kind = (uint8_t)kind;
    e->count++;
}

/* Shared with the cross-row state machine and the slice seed. */
bool next_doubled_char(const uint8_t *s, uint32_t from, uint32_t to,
                       uint8_t ch, uint32_t *out);
bool next_triple_char(const uint8_t *s, uint32_t from, uint32_t to,
                      uint8_t quote, uint32_t *out);
bool next_quoted_char(const uint8_t *s, uint32_t from, uint32_t to,
                      uint8_t quote, uint8_t esc, uint32_t *out);
bool ps_escaped_tail(const uint8_t *s, uint32_t from, uint32_t to,
                     uint8_t quote, uint8_t esc);

/* Lex one segment [s, s+len) with the given cross-row state. */
void scan_line(const BrdLexTable *t, uint16_t *state, const uint8_t *s,
               int len, EmitCtx *e);
