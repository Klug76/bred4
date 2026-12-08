#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "core/brd_doc.h"

/*
 * tty_print.h — the print job of the TTY target: a paginated snapshot
 * of the document becomes a vector PDF (the shared core does the wrap
 * and the lex spans), which is either written to a file or queued with
 * CUPS through lp. One synchronous job on the main loop thread; the
 * snapshot follows the brd_print contract (taken on the owner thread).
 */

typedef enum {
    TTY_PRINT_OK = 0,
    TTY_PRINT_EMPTY,    /* nothing to print (page_count == 0)      */
    TTY_PRINT_RANGE,    /* the requested range has no pages        */
    TTY_PRINT_LAYOUT,   /* snapshot/measure failed (OOM, latch)    */
    TTY_PRINT_IO,       /* cannot write the output file            */
    TTY_PRINT_SUBMIT    /* lp failed or could not be spawned       */
} TtyPrintStatus;

typedef struct {
    bool     monochrome;   /* default true: plain black ink         */
    bool     page_numbers; /* default true: footer "N / M"          */
    uint32_t font_pt;      /* 6..24, default 10                     */
    uint32_t first_page;   /* 0 = from the first page               */
    uint32_t last_page;    /* 0 = through the last page             */
    void (*progress)(void *ud, uint64_t rows_done);
    void *progress_ud;
} TtyPrintOptions;

/* A4 portrait, 20 mm side and 15 mm vertical margins, footer band
 * reserved by brd_print_geom_fit; units are points (PDF user space). */
enum {
    TTY_PRINT_PAGE_W = 595,   /* 595.28 pt, truncated for integer use */
    TTY_PRINT_PAGE_H = 842,   /* 841.89 pt */
    TTY_PRINT_MARGIN_X_X100 = 5669,
    TTY_PRINT_MARGIN_Y_X100 = 4252,
    TTY_PRINT_FOOTER_GAP_X100 = 600
};

void tty_print_options_default(TtyPrintOptions *opt);

/* Clamps the options into the supported ranges (font 6..24). */
void tty_print_options_sanitize(TtyPrintOptions *opt);

/* The "Pages:" prompt syntax: empty/blank = all pages (0/0), "A" = one
 * page, "A-B" = a range, "A-" = from A; false on anything else. The
 * values stay 1-based; the job clamps them against page_count. */
bool tty_print_parse_pages(const char *text, uint32_t len, uint32_t *first,
                           uint32_t *last);

/* Renders the snapshot to `path` (atomic replace). `msg` receives a
 * one-line failure reason on error. */
TtyPrintStatus tty_print_to_file(BrdDoc *doc, const TtyPrintOptions *opt,
                                 const char *path, char *msg, size_t msg_cap);

/* Renders to a private temp PDF and queues it: lp [-d printer] -t title
 * <file>. An empty printer uses the CUPS default. On success `msg`
 * carries the lp job id line. */
TtyPrintStatus tty_print_to_printer(BrdDoc *doc, const TtyPrintOptions *opt,
                                    const char *printer, const char *title,
                                    char *msg, size_t msg_cap);

/* CUPS default destination ("" when none); false when lpstat could not
 * be spawned at all (CUPS is not installed). */
bool tty_print_default_printer(char *name, size_t cap);
