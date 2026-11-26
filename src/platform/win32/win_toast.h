#pragma once
#include <windows.h>
#include <stdbool.h>

/*
 * win_toast.h — non-modal warning line above the status bar (M5-minimal):
 * a queue of up to 3 messages shown one by one for a few seconds each.
 * Never takes keyboard focus; a horizontal hover movement over the strip
 * or a click dismisses the current message.
 */

#define WIN_TOAST_TEXT_MAX (MAX_PATH + 32)

BOOL win_toast_init(HWND parent, HINSTANCE inst);

/* Position the line above the status bar (call from layout). */
void win_toast_layout(HWND parent, int width, int y_above_status);

/* Append a message; shows it unless another is being displayed. */
void win_toast_show(const WCHAR *text);

/* Same, with a file path after the lead text (which carries its own
 * separator); the path is shortened in the middle when it does not fit. */
void win_toast_show_path(const WCHAR *lead, const WCHAR *path);

/* The countdown runs only while the app is active: a message shown while
 * inactive stays on screen until the app is activated. */
void win_toast_notify_app_active(bool active);

/* Chrome theme changed: repaint the strip with the new colors. */
void win_toast_apply_theme(void);

/* Time one toast stays on screen, milliseconds. */
#define BRED4_TOAST_MS  7000

#ifdef WIN_TOAST_TEST
/* Test seam: pushes are recorded even without a toast window. */
void          win_toast_test_reset(void);
unsigned      win_toast_test_count(void);
const WCHAR  *win_toast_test_last_text(void);      /* "" when none */
int           win_toast_test_last_path_off(void);  /* 0 = plain message */
unsigned      win_toast_test_duration_ms(void);
#endif