#pragma once
#include <windows.h>
#include <stdbool.h>

/* Modal Go to Line prompt. line_count is the document's logical line
 * count; current_line pre-fills the field. Returns true on OK and stores
 * the requested 1-based line (clamped to [1, line_count]) in *out_line. */
bool win_dlg_goto_line(HWND owner, HINSTANCE inst, int line_count,
                       int current_line, int *out_line);
