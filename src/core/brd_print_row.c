#include "brd_print_row.h"

uint32_t brd_print_row_clusters(BrdPrintLayout *l, uint64_t page,
                                uint32_t index,
                                const BrdPrintSpanStyle *spans,
                                uint32_t span_count,
                                uint16_t *out16, uint32_t out16_cap,
                                BrdDisplayCluster *out, uint32_t max)
{
    if (!l)
        return 0;
    BrdWrapRow row;
    if (!brd_print_row_at(l, page, index, &row))
        return 0;
    BrdLineBytes lb = brd_print_layout_line_bytes(l, row.line);
    if (!lb.ptr || row.end_byte < row.start_byte || row.end_byte > lb.len)
        return 0;
    const BrdPrintGeom geom = brd_print_layout_geom(l);
    const uint32_t n = brd_glyphs_build(lb.ptr + row.start_byte,
                                        row.end_byte - row.start_byte,
                                        (int)geom.tab_size, row.start_cell,
                                        false, out16, out16_cap, out, max);
    if (n)
        brd_print_apply_span_styles(out, n, row.start_byte, row.line,
                                    spans, span_count);
    return n;
}

void brd_print_apply_span_styles(BrdDisplayCluster *cl, uint32_t n,
                                 uint32_t slice_start_byte, int row_line,
                                 const BrdPrintSpanStyle *spans,
                                 uint32_t span_count)
{
    if (!cl)
        return;
    for (uint32_t c = 0; c < n; c++)
        cl[c].style = 0;
    if (!spans)
        return;
    /* A page mixes lines, so the row takes only its own and unscoped
     * spans; byte_off grows with the cluster index, hence the search. */
    for (uint32_t s = 0; s < span_count; s++) {
        const BrdPrintSpanStyle *sp = &spans[s];
        if (sp->line >= 0 && sp->line != row_line)
            continue;
        const uint32_t span_end = sp->byte_off + sp->byte_len;
        uint32_t lo = 0, hi = n;
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2;
            if (slice_start_byte + cl[mid].byte_off < sp->byte_off)
                lo = mid + 1;
            else
                hi = mid;
        }
        for (uint32_t i = lo;
             i < n && slice_start_byte + cl[i].byte_off < span_end; i++)
            cl[i].style = sp->style;
    }
}
