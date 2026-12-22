#pragma once
#include <stdint.h>
#include "platform/tty/tty_decode.h"

/*
 * tty_settings.h — the Tools → Settings modal (Alt+Enter): a cell overlay
 * over the editor. Changes apply immediately; the [tty] block of
 * settings.ini is rewritten on close (other sections stay). Ambiwidth is
 * persisted for the next start: changing it live would invalidate every
 * width-derived cache.
 */

struct BrdTtyApp;

void tty_settings_begin(struct BrdTtyApp *a);
void tty_settings_key(struct BrdTtyApp *a, const BrdTtyEvent *ev);
void tty_settings_click(struct BrdTtyApp *a, int32_t row, int32_t col);
void tty_settings_render(struct BrdTtyApp *a);

/* Window-wide view toggles shared by the View menu, keys and Settings. */
void tty_settings_toggle_wrap(struct BrdTtyApp *a);
void tty_settings_toggle_invis(struct BrdTtyApp *a);
void tty_settings_toggle_gutter(struct BrdTtyApp *a);

/* Help → About: an informational overlay; Esc/Enter or any click closes. */
void tty_about_begin(struct BrdTtyApp *a);
void tty_about_key(struct BrdTtyApp *a, const BrdTtyEvent *ev);
void tty_about_click(struct BrdTtyApp *a);
void tty_about_render(struct BrdTtyApp *a);
