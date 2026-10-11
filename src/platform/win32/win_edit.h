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

/* Sent to the parent window whenever the caret position changes. */
#define BRED4WM_CARET  (WM_APP + 1)

/* Swap the document shown by the pane; resets scroll and caret. */
void win_edit_set_doc(HWND edit, BrdDoc *doc);

/* Current caret, display 1-based Ln/Col (Col counts characters, not
 * bytes). */
void win_edit_get_caret(HWND edit, int *out_line, int *out_col);

/* UTF-16 of the cluster to the RIGHT of the caret (L"" if none). out
 * must hold at least 3 WCHARs. */
void win_edit_get_char_at_caret(HWND edit, WCHAR *out, int out_cap);

void win_edit_set_dpi(HWND edit, UINT dpi);