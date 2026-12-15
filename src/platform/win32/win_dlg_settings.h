#pragma once
#include <windows.h>
#include <stdbool.h>
#include "win_prefs.h"

/* Options edited by the Settings dialog. The caller owns the struct and
 * passes one loaded by win_prefs_get(); win_dlg_settings() writes into it
 * on Apply and OK. */

/* Called by Apply with the current dialog values; the callback applies
 * them to the running editor and persists them. Returns false when the
 * save failed; the dialog stays open. */
typedef bool (*WinDlgSettingsApply)(void *ctx, const WinSettings *values);

/* Current type editor target. label is display-only, e.g. ".txt @ CMake";
 * ext/syntax are the actual key components (syntax "" = legacy wildcard). */
typedef struct {
    const WCHAR *label;
    const char  *ext;
    const char  *syntax;
} WinDlgSettingsType;

/* Initial tab: the menu opens General, Alt+Enter Current type. */
typedef enum {
    WIN_SETTINGS_PAGE_APP = 0,
    WIN_SETTINGS_PAGE_EDITOR = 1,
    WIN_SETTINGS_PAGE_TYPE = 2,
    WIN_SETTINGS_PAGE_PRINT = 3,
} WinSettingsPage;

/* Modal dialog. applied is the last applied snapshot; Apply is disabled
 * while the controls match it. Returns IDOK or IDCANCEL. */
INT_PTR win_dlg_settings(HWND owner, HINSTANCE inst, WinSettings *values,
                         const WinDlgSettingsType *type,
                         const WinSettings *applied,
                         WinSettingsPage initial_page,
                         WinDlgSettingsApply apply, void *apply_ctx);

#ifdef WIN_LOG_TEST
/* Test seam: reads the Indentation controls of `page` into `values`. */
void win_dlg_settings_test_collect_indent(HWND page, WinSettings *values,
                                          const char *ext, const char *syntax);

/* Test seam: reads the print margins of `page` into `values`. */
void win_dlg_settings_test_collect_print(HWND page, WinSettings *values);
#endif
