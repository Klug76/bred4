#pragma once
#include <stdbool.h>
#include "win_prefs.h"

/* The Settings dialog delegates Apply/OK decisions here so the "stay open on
 * a failed save" contract is testable without a resource template. */

typedef enum {
    WIN_DLG_SETTINGS_PRESS_APPLY = 0,
    WIN_DLG_SETTINGS_PRESS_OK,
    WIN_DLG_SETTINGS_PRESS_CANCEL,
} WinDlgSettingsPress;

typedef enum {
    WIN_DLG_SETTINGS_NOT_HANDLED = 0,
    WIN_DLG_SETTINGS_STAY,        /* applied (or not) and stay open   */
    WIN_DLG_SETTINGS_SAVE_FAILED, /* stay open and report the failure */
    WIN_DLG_SETTINGS_CLOSE_OK,
    WIN_DLG_SETTINGS_CLOSE_CANCEL,
} WinDlgSettingsAction;

typedef struct {
    void *ctx;
    bool (*collect)(void *ctx);
    bool (*apply)(void *ctx, const WinSettings *values);
    const WinSettings *values;
} WinDlgSettingsFlow;

WinDlgSettingsAction win_dlg_settings_action(WinDlgSettingsFlow *flow,
                                             WinDlgSettingsPress press);
