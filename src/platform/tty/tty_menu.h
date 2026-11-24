#pragma once
#include <stdbool.h>
#include "platform/tty/tty_decode.h"

/*
 * tty_menu.h — the mcedit-style menu: the menubar is row 0 of every
 * frame, a dropdown panel exists while the app is in TTY_MODE_MENU.
 * Panels are drawn as cells (the overlay primitives), so the diff
 * repaints only what changes.
 */

struct BrdTtyApp;

typedef struct {
    int  section;   /* menubar section the dropdown belongs to */
    int  item;      /* highlighted dropdown item */
    int  top;       /* first visible dropdown row (long lists scroll) */
    bool sub_open;  /* a submenu (Convert Indentation) is visible */
    int  sub;       /* highlighted submenu item when sub_open */
    int  sub_top;   /* first visible submenu row */
} TtyMenuState;

/* F9/F10/Alt+F: toggle the menu (opens on File). */
void tty_menu_toggle(struct BrdTtyApp *a);

/* Menu-mode key routing (the mode gate consumes everything else). */
void tty_menu_key(struct BrdTtyApp *a, const BrdTtyEvent *ev);

/* A left press on the bar (any mode) or on an open panel. */
void tty_menu_click(struct BrdTtyApp *a, int32_t row, int32_t col);

/* Frame contribution: menubar always, dropdown in menu mode. */
void tty_menu_render(struct BrdTtyApp *a);
