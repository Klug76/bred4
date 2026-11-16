#pragma once
#include <stdbool.h>
#include "lex/brd_lang.h"

typedef enum {
    BRD_INDENT_AUTO = 0,
    BRD_INDENT_SPACES = 1,
    BRD_INDENT_TABS = 2,
} BrdIndentMode;

/* Per-type tab stop range; the indent prefix buffer is this many bytes. */
#define BRD_INDENT_TAB_SIZE_MAX 16

typedef struct {
    int  tab_size;
    BrdIndentMode mode;
    bool vspace;
} BrdIndentPrefs;

/* Auto detects the dominant indent of the current line and its neighbours;
 * plain text keeps virtual space off. */
BrdIndentPrefs brd_indent_defaults(BrdLang lang);
