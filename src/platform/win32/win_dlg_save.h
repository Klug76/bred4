#pragma once
#include <windows.h>
#include <stdbool.h>
#include "core/brd_file.h"

/*
 * win_dlg_save.h — GetSaveFileName with the stc32 template carrying the
 * "File As" row: Encoding (default = the file's), EOL [As-is|LF|CRLF|CR],
 * BOM (only for UTF targets).
 */

/* Set the hook context before each run: the BOM default for "keep the
 * same encoding" follows the file's current BOM state. */
void win_dlg_save_context(BrdEncoding cur_enc, bool cur_bom);

/* Shows the dialog. On OK: path/encoding/EOL/BOM are written back.
 * system_dialog selects the native IFileSaveDialog backend; it initializes
 * Encoding/EOL/BOM from the current values and writes the chosen ones.
 * Returns false on cancel/failure. */
bool win_dlg_save_as(HWND owner, WCHAR *path, BrdEncoding *out_encoding,
                     BrdEol *out_eol, bool *out_bom, bool system_dialog);
