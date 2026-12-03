#include "brd_print_spans.h"
#include "lex/brd_lex.h"
#include <stdlib.h>

/*
 * brd_print_spans.c — see the header. Rows of a page cover contiguous
 * clone lines; short lines are lexed whole once per page (a wrapped row
 * prints the same spans again), mega lines are lexed per row slice like
 * the screen renderer. Span coordinates stay line-relative; style is
 * the lex kind + 1 the painter expects.
 */

/* Rows a single warm-up call may lex; the loop below repeats it until the
 * page's last line is covered, so the cost is O(prefix) once per snapshot. */
#define BRD_PRINT_LEX_WARM_BUDGET 65536u

typedef struct {
    BrdPrintSpanStyle *v;
    uint32_t n, cap;
} SpanBuf;

static bool push_span(SpanBuf *b, const BrdLexSpan *s, int line)
{
    if (s->end <= s->start)
        return true;
    if (b->n == b->cap) {
        const uint32_t cap = b->cap ? b->cap * 2 : 32;
        BrdPrintSpanStyle *nv =
            (BrdPrintSpanStyle *)realloc(b->v, (size_t)cap * sizeof *nv);
        if (!nv)
            return false;
        b->v = nv;
        b->cap = cap;
    }
    BrdPrintSpanStyle *p = &b->v[b->n++];
    p->byte_off = s->start;
    p->byte_len = s->end - s->start;
    p->style    = (uint8_t)(s->kind + 1u);
    p->line     = (int32_t)line;
    p->pad[0] = p->pad[1] = 0;
    return true;
}

/* The tier-B slice lexer cannot recover cross-line state beyond its 2048
 * row window, so a page requested out of order would paint plain. Walk the
 * clone's tier-A scan up to the page's last line; the snapshot is
 * immutable, so this happens at most once per page prefix. */
static void warm_lex_to_page(BrdPrintLayout *l, BrdDoc *doc, uint64_t page)
{
    if (brd_lex_scan_failed(doc) || !brd_lex_scan_pending(doc))
        return;

    const BrdPrintGeom g = brd_print_layout_geom(l);
    BrdWrapRow row;
    int target = -1;
    for (uint32_t n = g.rows_per_page; n > 0; --n) {
        if (brd_print_row_at(l, page, n - 1, &row)) {
            target = row.line;
            break;
        }
    }
    if (target < 0)
        return;
    while (!brd_lex_scan_to(doc, target, BRD_PRINT_LEX_WARM_BUDGET))
        ;
}

BrdPrintSpansResult brd_print_page_spans(BrdPrintLayout *l, uint64_t page,
                                         BrdPrintSpanStyle **out_spans,
                                         uint32_t *out_count)
{
    if (!out_spans || !out_count)
        return BRD_PRINT_SPANS_ERROR;
    *out_spans = NULL;
    *out_count = 0;
    if (!l || page == 0 || page > brd_print_page_count(l))
        return BRD_PRINT_SPANS_ERROR;

    BrdDoc *doc = brd_print_layout_doc(l);
    if (!doc || !doc->lex)
        return BRD_PRINT_SPANS_NO_LEXER;

    warm_lex_to_page(l, doc, page);

    SpanBuf buf = { NULL, 0, 0 };
    int whole_line = -1;   /* the short line lexed as [0, line_len) */
    bool ok = true;

    for (uint32_t index = 0; ok; index++) {
        BrdWrapRow row;
        if (!brd_print_row_at(l, page, index, &row))
            break;
        const uint32_t line_len = brd_doc_line_len(doc, row.line);
        if (line_len == 0)
            continue;
        uint32_t start = 0, end = line_len;
        if (line_len <= BRD_LEX_LINE_MAX) {
            if (row.line == whole_line)
                continue;
            whole_line = row.line;
        } else {
            start = row.start_byte;
            end = row.end_byte;
        }
        const BrdLexSpan *spans = NULL;
        const int n = brd_lex_line_view(doc, row.line, start, end,
                                        &spans, NULL);
        for (int i = 0; i < n && spans; i++) {
            if (spans[i].end <= start || spans[i].start >= end)
                continue;
            if (!push_span(&buf, &spans[i], row.line)) {
                ok = false;
                break;
            }
        }
    }

    if (!ok) {
        free(buf.v);
        return BRD_PRINT_SPANS_ERROR;
    }
    *out_spans = buf.v;
    *out_count = buf.n;
    return BRD_PRINT_SPANS_OK;
}
