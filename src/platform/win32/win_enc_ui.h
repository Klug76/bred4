#pragma once
#include <windows.h>
#include <stddef.h>
#include "core/brd_file.h"

/*
 * win_enc_ui.h — encoding names and combo indices for the UI.
 *
 * The core registry is the single source of order and names; these helpers
 * only widen names and map list positions to combo indices. Shared by the
 * Open/Save As dialogs and the Reload As menu.
 */

int win_enc_combo_index(BrdEncoding e);
BrdEncoding win_enc_at_combo_index(int i);
void win_enc_name_w(BrdEncoding e, WCHAR *out, size_t cap);
