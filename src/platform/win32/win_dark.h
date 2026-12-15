#pragma once
#include <windows.h>
#include <commctrl.h>
#include <stdbool.h>

/*
 * win_dark.h — C ABI over the vendored darkmodelib (C++). Compiled into
 * the bred4 target only; test targets never link it and go through the
 * win_chrome hook instead, which is unset there.
 */

#ifdef __cplusplus
extern "C" {
#endif

/* One-time library init. The return value is gone on purpose: callers
 * that need the system mode ask win_dark_system_is_dark() explicitly. */
void win_dark_init(void);

bool win_dark_capable(void);
bool win_dark_system_is_dark(void);

/* High contrast wins over the persisted theme: the chrome stays classic
 * and the editor uses the system palette. */
bool win_dark_high_contrast(void);

/* Applies the chrome theme to the frame windows. Safe to call again,
 * e.g. after the toolbar is recreated for a new DPI. The panes carry
 * non-client scrollbars, which are themed per window. */
void win_dark_apply_chrome(HWND main, HWND toolbar, HWND status,
                           HWND panes[2], bool dark);

/* Themes a freshly created or re-themed dialog/popup/tooltip window. */
void win_dark_theme_window(HWND wnd);

/* TaskDialogIndirect, dark-styled when the chrome is dark. */
HRESULT win_dark_task_dialog(const TASKDIALOGCONFIG *cfg,
                             int *button, int *radio, BOOL *verified);

#ifdef __cplusplus
} /* extern "C" */
#endif
