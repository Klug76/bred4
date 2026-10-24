#pragma once
#include <windows.h>
#include <stdbool.h>
#include "core/brd_file.h"
#include "core/brd_doc.h"

/*
 * win_dlg_save.h — GetSaveFileName with the stc32 template carrying the
 * "File As" row: Encoding (default = the file's), EOL [As-is|LF|CRLF|CR],
 * BOM (only for UTF targets). The escape-block check runs in the hook so
 * a rejected File→OK keeps the dialog open.
 */

/* Set the hook context before each run: the escape-block check needs
 * the current document and its encoding/BOM. */
void win_dlg_save_context(const BrdDoc *doc, BrdEncoding cur_enc,
                          bool cur_bom);

/* Shows the dialog. On OK: path/encoding/EOL/BOM are written back.
 * Returns false on cancel/failure. */
bool win_dlg_save_as(HWND owner, WCHAR *path, BrdEncoding *out_encoding,
                     BrdEol *out_eol, bool *out_bom);