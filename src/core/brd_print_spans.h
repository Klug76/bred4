#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_print.h"

/*
 * brd_print_spans.h — lex spans of printable pages (pure C, no platform
 * headers).
 *
 * Spans are gathered from the layout's clone (brd_print_layout_doc) with
 * the screen's line-view lexing rules: whole lines up to the 32K line
 * cap are lexed once per page, longer lines are lexed per printed
 * slice. Span coordinates stay line-relative; style is the lex kind + 1
 * the painters expect. The result is one flat array scoped by clone
 * line (BrdPrintSpanStyle.line) and sorted by (line, byte_off) — the
 * page painter filters per row. The caller serializes: the lex/layout
 * scratch is not thread-safe (one platform print worker at a time).
 */

/* Lex-span substitute: byte range inside the LINE (clone line bytes,
 * not the row slice) -> printed style. style >= 2 paints with the
 * syntax palette slot style - 2; line scopes the span to one clone
 * line, a negative line applies to every row of the page. */
typedef struct {
    uint32_t byte_off, byte_len;
    uint8_t  style;              /* used as is when >= 2           */
    int32_t  line;               /* clone line, < 0 = any line     */
    uint8_t  pad[2];
} BrdPrintSpanStyle;

typedef enum {
    BRD_PRINT_SPANS_OK = 0,   /* page valid; spans may be NULL/0        */
    BRD_PRINT_SPANS_NO_LEXER, /* no lexer attached: paint plain ink     */
    BRD_PRINT_SPANS_ERROR     /* invalid args/page or OOM; paint plain  */
} BrdPrintSpansResult;

/* Collect the spans every row of `page` paints. out is heap-allocated
 * (free() by the caller). `OK` with {NULL, 0} is a page without spans
 * (plain text, empty page); `NO_LEXER` means no lexer is attached (plain
 * text / document above the lex cap); `ERROR` is an invalid layout/page,
 * NULL out pointers or OOM. Callers fall back to plain ink on `NO_LEXER`
 * and `ERROR`; an empty lex result is normal, not an error. */
BrdPrintSpansResult brd_print_page_spans(BrdPrintLayout *l, uint64_t page,
                                         BrdPrintSpanStyle **out_spans,
                                         uint32_t *out_count);
