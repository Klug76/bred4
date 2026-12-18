#include "win_dlg_settings_flow.h"

WinDlgSettingsAction win_dlg_settings_action(WinDlgSettingsFlow *flow,
                                             WinDlgSettingsPress press)
{
    if (!flow) return WIN_DLG_SETTINGS_NOT_HANDLED;
    switch (press) {
    case WIN_DLG_SETTINGS_PRESS_CANCEL:
        return WIN_DLG_SETTINGS_CLOSE_CANCEL;
    case WIN_DLG_SETTINGS_PRESS_APPLY:
    case WIN_DLG_SETTINGS_PRESS_OK:
        break;
    default:
        return WIN_DLG_SETTINGS_NOT_HANDLED;
    }
    if (flow->collect && !flow->collect(flow->ctx))
        return WIN_DLG_SETTINGS_STAY;
    if (flow->apply && !flow->apply(flow->ctx, flow->values))
        return WIN_DLG_SETTINGS_SAVE_FAILED;
    return press == WIN_DLG_SETTINGS_PRESS_OK ? WIN_DLG_SETTINGS_CLOSE_OK
                                              : WIN_DLG_SETTINGS_STAY;
}
