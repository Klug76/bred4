#pragma once

/*
 * win_theme.h — editor color theme shared by the renderer and the UI.
 *
 * BrdTheme stays backend-agnostic: plain floats, no D2D/DWrite types.
 * `syntax` is indexed by BrdLexKind - 1; entries beyond the known kinds
 * are reserved for future classes.
 */

#define BRD_THEME_SYNTAX_MAX 32

typedef struct {
    float r, g, b, a;
} BrdThemeColor;

typedef struct {
    BrdThemeColor bg;
    BrdThemeColor text;
    BrdThemeColor caret;
    BrdThemeColor dim;
    BrdThemeColor gutter;
    BrdThemeColor sel;
    BrdThemeColor bracket;
    BrdThemeColor xhair;
    BrdThemeColor caret_block;
    BrdThemeColor scan_progress;
    BrdThemeColor error;      /* diagnostic squiggle */
    BrdThemeColor warn;       /* diagnostic warning squiggle */
    /* Find overlay: other matches, the current match, the current outline and
     * the high-contrast outline for other matches (alpha 0 elsewhere). The
     * outline is drawn inside the fill, inset by find_edge_inset. */
    BrdThemeColor find;
    BrdThemeColor find_current;
    BrdThemeColor find_edge;
    BrdThemeColor find_other_edge;
    float         find_edge_inset;
    BrdThemeColor syntax[BRD_THEME_SYNTAX_MAX];
} BrdTheme;

enum {
    WIN_THEME_LIGHT = 0,
    WIN_THEME_DARK  = 1,
    /* High contrast: system colors only, syntax colors flattened. */
    WIN_THEME_SYSTEM = 2,
    WIN_THEME_COUNT,
};

void win_theme_init(BrdTheme *theme, int kind);

/* Fingerprint of the system colours the WIN_THEME_SYSTEM palette is built
 * from; a contrast-scheme switch keeps the kind but changes all of them. */
unsigned win_theme_system_stamp(void);
