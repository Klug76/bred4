#pragma once
#include <windows.h>
#include "core/brd_view.h"

/*
 * win_edit.h — the edit pane: child HWND class Bred4EditCtrl.
 * M2 scope: render + click-to-caret + wheel scroll; typing, selection,
 * scrollbars and zoom arrive with M3.
 */

BOOL win_edit_register(HINSTANCE inst);
HWND win_edit_create(HWND parent, HINSTANCE inst);

/* Swap the document shown by the pane; resets scroll and caret. */
void win_edit_set_doc(HWND edit, BrdDoc *doc);

void win_edit_set_dpi(HWND edit, UINT dpi);