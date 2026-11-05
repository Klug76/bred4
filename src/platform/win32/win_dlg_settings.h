#pragma once
#include <windows.h>
#include <stdbool.h>
#include "core/brd_mru.h"

/* Options edited by the Settings dialog. The caller owns the struct:
 * win_dlg_settings() writes into it only when the user presses OK. */
typedef struct {
    BrdReloadOnActivate reload_on_activate;
    bool show_line_numbers;
} WinSettings;

/* Modal dialog. type_label is the Current type section caption, e.g.
 * ".txt (default)" or ".md". Returns IDOK or IDCANCEL. */
INT_PTR win_dlg_settings(HWND owner, HINSTANCE inst, WinSettings *values,
                         const WCHAR *type_label);
