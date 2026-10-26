#pragma once
#include <windows.h>

/*
 * win_toast.h — non-modal warning line above the status bar (M5-minimal):
 * a queue of up to 3 messages shown one by one for a few seconds each.
 * Never takes keyboard focus; a horizontal hover movement over the strip
 * or a click dismisses the current message.
 */

BOOL win_toast_init(HWND parent, HINSTANCE inst);

/* Position the line above the status bar (call from layout). */
void win_toast_layout(HWND parent, int width, int y_above_status);

/* Append a message; shows it unless another is being displayed. */
void win_toast_show(const WCHAR *text);

/* Time one toast stays on screen, milliseconds. */
#define BRED4_TOAST_MS  7000