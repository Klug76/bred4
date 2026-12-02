#ifndef WIN_PRINT_SPANS_H
#define WIN_PRINT_SPANS_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif
#include "platform/win32/d2d_com/win_d2d_print.h"
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * win_print_spans.h — lex spans of printable pages (pure C, no WinRT).
 *
 * Spans are gathered from the layout's clone (brd_print_layout_doc) with
 * the screen's line-view lexing rules: whole lines up to the 32K line
 * cap are lexed once per page, longer lines are lexed per printed
 * slice. The result is one flat array scoped by clone line
 * (BrdPrintSpanStyle.line) and sorted by (line, byte_off) — the page
 * painter filters per row. The caller serializes: the lex/layout scratch
 * is not thread-safe (frontend work mutex).
 */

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
BrdPrintSpansResult win_print_page_spans(BrdPrintLayout *l, uint64_t page,
                                          BrdPrintSpanStyle **out_spans,
                                          uint32_t *out_count);

#ifdef __cplusplus
}
#endif

#endif
