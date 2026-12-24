#pragma once
#include <windows.h>
#include <stdbool.h>

/*
 * win_update.h — Help → Check for Updates: menu availability, the GitHub
 * releases check and its result dialogs. The download and install half lives
 * in the same module and lands in later stages
 * (docs/notes/app_update/bred4-update-plan.md).
 */

bool win_update_available(void);
void win_update_check_flow(HWND owner);

/* Called once after the main window is shown: deletes stale ".old-*" files
 * left by an earlier update and logs the version currently on disk. */
void win_update_startup(HWND owner);
