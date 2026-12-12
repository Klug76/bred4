#pragma once
#include <stdint.h>
#include <stdbool.h>

#include "platform/tty/tty_print_font.h"

/*
 * tty_print_pdf.h — PDF 1.4 writer for the tty print pipeline.
 *
 * One writer per job: pages are built cell by cell from absolute glyph
 * positions, the font travels as FontFile2 (TrueType, unmodified) with
 * Identity-H CIDs, and a ToUnicode map keeps the text extractable. No
 * compression: the vendored miniz subtree carries only the inflater.
 * Units are PDF points; the origin is the bottom-left page corner.
 */

typedef struct TtyPrintPdf TtyPrintPdf;

/* The font must outlive the writer; font_name is a PDF name without
 * spaces ("DejaVuSansMono"), font_pt the text size in points. NULL on
 * invalid arguments or allocation failure. */
TtyPrintPdf *tty_print_pdf_create(const TtyPrintFont *font,
                                  const char *font_name,
                                  double page_w, double page_h,
                                  double font_pt);

void tty_print_pdf_destroy(TtyPrintPdf *p);

/* Page breaks: page_begin starts the first page implicitly on the first
 * glyph; page_end is implied by the next page_begin. */
void tty_print_pdf_page_begin(TtyPrintPdf *p);
void tty_print_pdf_page_end(TtyPrintPdf *p);

/* One glyph at an absolute position, x/y in points from the bottom-left
 * corner. cp feeds the ToUnicode map (the first code point recorded for
 * a glyph wins). False on allocation failure. */
bool tty_print_pdf_glyph(TtyPrintPdf *p, double x, double y,
                         uint16_t gid, uint32_t cp);

/* Fill color for the following glyphs; black until the first call. */
bool tty_print_pdf_set_color(TtyPrintPdf *p, uint8_t r, uint8_t g, uint8_t b);

/* Assembles the document and returns malloc'd bytes (caller frees);
 * *out_len receives the length. NULL when no page was written or after
 * any allocation failure. The writer is unusable afterwards. */
uint8_t *tty_print_pdf_finish(TtyPrintPdf *p, uint32_t *out_len);

/* Test seam: fail the n-th internal buffer growth (0 disarms) and report
 * how many growths happened since the last arm. Tests only; the writer is
 * single-threaded, so no other thread may arm it concurrently. */
void tty_print_pdf_debug_fail_alloc_at(uint32_t n);
uint32_t tty_print_pdf_debug_alloc_count(void);
