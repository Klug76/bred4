#pragma once
#include <windows.h>
#include <stddef.h>
#include "core/brd_file.h"

/*
 * win_dlg_system.h — native IFileOpenDialog/IFileSaveDialog backend.
 * The built-in dialogs stay the default; this module is used only when
 * the user enables system file dialogs in settings.
 */

typedef enum {
    WIN_DLG_SYS_OK = 0,
    WIN_DLG_SYS_CANCEL,
    WIN_DLG_SYS_FAIL,
    WIN_DLG_SYS_TOO_LONG,
} WinDlgSysResult;

#ifdef __cplusplus
extern "C" {
#endif

/* Returns a filesystem path in out_path and the chosen encoding in
 * encoding (BRD_ENC_AUTO when Auto-detect is checked). initial_dir is
 * optional. */
WinDlgSysResult win_dlg_sys_open(HWND owner, WCHAR *out_path, size_t cap,
                                 const WCHAR *initial_dir, int *encoding);

/* Uses the current path for the initial folder/name; writes the chosen
 * path back into the same buffer. The save dialog starts from
 * *encoding/*eol/*bom and writes the chosen values back. */
WinDlgSysResult win_dlg_sys_save(HWND owner, WCHAR *path, size_t cap,
                                 BrdEncoding *encoding, BrdEol *eol,
                                 bool *bom);

#ifdef __cplusplus
}
#endif
