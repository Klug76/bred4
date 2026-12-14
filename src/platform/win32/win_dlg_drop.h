#pragma once
#include <windows.h>
#include <stdbool.h>
#include "win_drop_policy.h"

/*
 * win_dlg_drop.h — modal checkbox list for a multi-file drop.
 *
 * checked[] carries the initial mask in and the final mask out; folders
 * are shown grayed and cannot be checked. Returns true on Open.
 */
bool win_dlg_drop(HWND owner, HINSTANCE inst, const WinDropItem *items,
                  int count, bool *checked, int *out_count);
