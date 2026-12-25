#pragma once
#include <windows.h>
#include <stdbool.h>

/* Modal Go to Line prompt. line_count is the document's logical line
 * count; current_line pre-fills the field. Returns true on OK and stores
 * the requested 1-based line (clamped to [1, line_count]) in *out_line. */
bool win_dlg_goto_line(HWND owner, HINSTANCE inst, int line_count,
                       int current_line, int *out_line);

/* Resolves the parsed edit value: false for a rejected number or an empty
 * document (line_count < 1); otherwise clamps into [1, line_count]. */
static inline bool win_dlg_goto_resolve(UINT raw, BOOL ok, int line_count,
                                        int *out)
{
    if (!out || !ok || line_count < 1) return false;
    UINT v = raw < 1u ? 1u : raw;
    if (v > (UINT)line_count) v = (UINT)line_count;
    *out = (int)v;
    return true;
}
