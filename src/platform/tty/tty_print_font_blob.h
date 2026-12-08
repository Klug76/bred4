#pragma once
#include <stdint.h>

/*
 * tty_print_font_blob.h — the embedded print font (DejaVu Sans Mono),
 * generated from assets/fonts/DejaVuSansMono.ttf by
 * tools/gen_font_blob.py. br4 installs without asset files, so the font
 * travels inside the binary; the print pipeline parses this copy with
 * tty_print_font.
 */

extern const uint8_t tty_print_font_blob[];
extern const uint32_t tty_print_font_blob_len;
