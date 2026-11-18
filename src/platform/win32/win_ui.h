#pragma once
#include <windows.h>
#include <stdbool.h>
#include "win_prefs.h"

/*
 * win_ui.h — window-wide display state.
 *
 * The frame owns one WinUiState; panes only mirror it. Per-pane options
 * (overwrite, crosshair) stay in EditState/BrdView.
 */

typedef struct {
    bool wrap;
    bool invisibles;
    bool line_numbers;
    bool brackets;
    int  theme;              /* WIN_THEME_LIGHT / WIN_THEME_DARK */
    int  font_pt;            /* base editor font size */
    int split_permille;
} WinUiState;

/* Defaults: wrap off, invisibles on in Debug builds only, line numbers
 * from the persisted settings. system_dark feeds the Auto resolution. */
void win_ui_init(WinUiState *ui, const WinSettings *prefs,
                 bool system_dark);

/* Applies the window-wide flags. Wrap reaches only a visible pane: a
 * hidden sibling is updated by the split reveal. Line numbers and
 * invisibles reach both panes. */
void win_ui_apply_all(const WinUiState *ui, HWND panes[2], bool split_on);
