#pragma once
#include <stdint.h>
#include "core/lex/brd_lex.h"

/*
 * tty_theme.h — the TTY color palette: foreground-only colors, the
 * terminal's own background stays default everywhere (cells keep
 * BRD_TTY_COLOR_DEFAULT for bg). The dark table is the RGB conversion
 * of the win k_dark theme (win_theme.c) — VS Code Dark+ values.
 */

typedef struct {
    uint32_t dim;      /* escapes, invisibles: 0xRRGGBB */
    uint32_t bracket;
    uint32_t error;    /* diagnostics */
    uint32_t menu_fg;      /* menu panel text (drawn on REVERSE cells) */
    uint32_t menu_hot_fg;  /* menu hotkey letters */
    uint32_t menu_sel_fg;  /* selected menu row */
    uint32_t syntax[BRD_LEX_SYNTAX_COUNT];  /* slot = BrdLexKind − 1 */
} BrdTtyTheme;

void tty_theme_dark(BrdTtyTheme *t);

/* Nearest xterm-256 index for an 0xRRGGBB color (pure). */
uint32_t tty_color_quantize_256(uint32_t rgb);
