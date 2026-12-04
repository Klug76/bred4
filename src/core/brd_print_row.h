#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_print.h"
#include "brd_print_spans.h"
#include "brd_glyphs.h"

/*
 * brd_print_row.h — display clusters of one printed row, shared by the
 * page painters (D2D, GDI).
 *
 * A row is the wrap slice [start_byte, end_byte) of its clone line. Its
 * clusters are brd_glyphs_build over that slice with invisibles off;
 * the page's lex spans then set the style field. The cell base of the
 * row (BrdWrapRow.start_cell) stays with the caller: brd_print_row_at.
 */

/* Cluster count of the row; 0 for a NULL layout, past the end of the
 * page, an empty slice or out buffers that are too small (the contract
 * of brd_glyphs_build). spans/span_count may be NULL/0: plain ink. */
uint32_t brd_print_row_clusters(BrdPrintLayout *l, uint64_t page,
                                uint32_t index,
                                const BrdPrintSpanStyle *spans,
                                uint32_t span_count,
                                uint16_t *out16, uint32_t out16_cap,
                                BrdDisplayCluster *out, uint32_t max);

/* Sets every style to 0, then to the style of the last span holding the
 * cluster's first byte in line bytes (slice_start_byte + byte_off). A
 * span with a non-negative line applies to that clone line only. */
void brd_print_apply_span_styles(BrdDisplayCluster *cl, uint32_t n,
                                 uint32_t slice_start_byte, int row_line,
                                 const BrdPrintSpanStyle *spans,
                                 uint32_t span_count);
