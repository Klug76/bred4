#pragma once
#include <windows.h>
#include "win_session.h"

/*
 * win_statusbar.h — the single owner of the main-window status bar.
 *
 * Five parts: Ln/Col, char at caret, encoding/BOM, EOL, diagnostics.
 * The module owns creation, part geometry and every text write.
 */

#define WIN_STATUS_PARTS 5

HWND win_statusbar_create(HWND parent, HINSTANCE inst);

/* Re-docks the bar, applies the part table for the given client width
 * and DPI, and returns the resulting bar height. */
int win_statusbar_layout(HWND bar, int width, UINT dpi);

int win_statusbar_height(HWND bar);

void win_statusbar_set_caret(HWND bar, HWND pane);
void win_statusbar_set_doc(HWND bar, const WinSession *session);
