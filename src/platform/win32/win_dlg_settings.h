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

/* Modal dialog. type_label is the Current type section caption, e.g.
 * ".txt (default)" or ".md". Returns IDOK or IDCANCEL. */
INT_PTR win_dlg_settings(HWND owner, HINSTANCE inst, WinSettings *values,
                         const WCHAR *type_label,
                         WinDlgSettingsApply apply, void *apply_ctx);
