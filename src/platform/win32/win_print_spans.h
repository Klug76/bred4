#ifndef WIN_PRINT_SPANS_H
#define WIN_PRINT_SPANS_H

#include <stdint.h>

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

/* Collect the spans every row of `page` paints. out is heap-allocated
 * (free() by the caller). False with {NULL, 0} on a missing lexer (no
 * language attached / above the doc cap), an out-of-range page, failure
 * or OOM; a page with no spans (including an empty page) is a successful
 * {NULL, 0}. */
bool win_print_page_spans(BrdPrintLayout *l, uint64_t page,
                          BrdPrintSpanStyle **out_spans, uint32_t *out_count);

#ifdef __cplusplus
}
#endif

#endif
