#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "core/brd_detect.h"
#include "core/brd_file.h"
#include "platform/tty/tty_print.h"

/*
 * tty_cli.h — the headless print command of br4 (win --print parity):
 *
 *   br4 --print FILE [--printer NAME] [--out PDF]
 *       [--pages A|A-B|A-] [--syntax-colors|--no-syntax-colors]
 *       [--page-numbers|--no-page-numbers]
 *       [--encoding auto|utf-8|utf-16le|utf-16be|windows-1251|cp866|koi8-r]
 *       [--paper a4|letter|legal] [--orientation portrait|landscape]
 *       [--font-pt N] [--margin-x-mm N] [--margin-y-mm N]
 *
 * No terminal, no MRU/settings/recovery: load, render, submit/write,
 * exit. Unknown options and print-only options without --print are
 * errors (win strictness); the exit code is 0 or 1.
 */

typedef struct {
    const char     *file;      /* the document to print            */
    const char     *printer;   /* NULL = the CUPS default          */
    const char     *out;       /* NULL = no PDF output             */
    TtyPrintOptions options;   /* defaults, then the flags         */
    bool            pages_set; /* options.first/last come from the
                                  --pages flag                      */
    int             encoding;  /* BRD_ENC_AUTO or an explicit one  */
} TtyCliPrint;

/* Parses argv[1..]; argv[1] must be "--print". False + err text on a
 * malformed command line. */
bool tty_cli_parse(int argc, char **argv, TtyCliPrint *out, char *err,
                   size_t err_cap);

/* Extension hint of the print command (the shared generated table). */
BrdEncHint tty_cli_hint_for_path(const char *path);

/* Runs the command: load (auto-detect or the explicit encoding), render
 * the PDF, write --out and/or submit to lp. Success lines go to stdout,
 * failures to stderr; returns the process exit code (0 or 1). */
int tty_cli_run(const TtyCliPrint *cl);
