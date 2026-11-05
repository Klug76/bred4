#pragma once
#include <windows.h>
#include "core/brd_detect.h"
#include "core/flo_pool.h"

/*
 * win_dlg_open.h — GetOpenFileName with a custom template carrying the
 * stc32 (id 1119) placeholder and a live preview column (Bred4EditCtrl
 * in the static preview mode). Chosen encoding is returned for the
 * actual load; BRD_ENC_AUTO (-1) means "detect over the same leading
 * slice" so the preview's "Detected:" line always matches the open.
 */

/* Extension lean, the M5 ext table; the file type also feeds the save
 * conflict warnings on the win_main side. */
BrdEncHint win_dlg_ext_hint(const WCHAR *path);

/* Shows the dialog. On OK (file chosen): *out_path receives the path,
 * *out_encoding the chosen encoding (BRD_ENC_AUTO = auto-detect).
 * initial_dir seeds the starting folder (NULL = shell default).
 * Returns false on cancel/failure. */
bool win_dlg_open_file(HWND owner, FloPool *pool, WCHAR *out_path,
                       int *out_encoding, const WCHAR *initial_dir);