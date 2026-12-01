#ifndef WIN_EDIT_FONTS_H
#define WIN_EDIT_FONTS_H

/*
 * win_edit_fonts.h — base font candidates shared by the screen renderer
 * and the print painter: the first installed family wins (brd_dw_pick_
 * font_family), so both pictures use the same glyphs. NULL-terminated.
 */

static const WCHAR *const k_base_fonts[] = {
    L"Consolas", L"Cascadia Code", L"Courier New", NULL
};

#endif
