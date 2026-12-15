#pragma once
#include <windows.h>
#include <stdbool.h>

/*
 * win_drop.h — multi-file drop handling for the main window.
 *
 * WM_DROPFILES collects the paths and posts BRED4WM_DROP so the modal
 * dialog and the spawned windows live outside the shell drop loop.
 * The drop children are started with BRED4_DROP_CHILD_ENV: they skip the
 * startup MRU touch and the recovery fan-out.
 */

#define BRED4WM_DROP (WM_APP + 16)

#define BRED4_DROP_CHILD_ENV  L"BRED4_OPEN_DROP_CHILD"

void win_drop_begin(HDROP hdrop);
void win_drop_dispatch(void);
void win_drop_shutdown(void);
bool win_drop_child_mode(void);
