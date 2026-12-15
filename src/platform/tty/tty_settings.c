#include "tty_settings.h"

#include <stdio.h>
#include <string.h>

#include "platform/tty/tty_app.h"
#include "platform/tty/tty_print.h"
#include "platform/tty/tty_render.h"
#include "platform/tty/tty_session.h"

/*
 * Items are read live from the app: wrap/invisibles from the active pane
 * (a toggle applies to both panes), gutter/color from the app, ambiwidth
 * from the persisted target. Ambiwidth is written but not applied now —
 * the core width table feeds every deriv and wrap cache, and there is no
 * invalidation key for it.
 */

#define SETTINGS_ITEMS 12
#define SETTINGS_SEL_COUNT (SETTINGS_ITEMS + 1)   /* the close row */
#define SETTINGS_FONT_ROW 7
#define SETTINGS_PAPER_ROW 8
#define SETTINGS_ORIENT_ROW 9
#define SETTINGS_MARGIN_X_ROW 10
#define SETTINGS_MARGIN_Y_ROW 11

static const char *const k_label[SETTINGS_ITEMS] = {
    "Word Wrap", "Show Invisibles", "Line Numbers", "Color", "Ambiwidth",
    "Syntax Colors", "Page Numbers", "Print Size", "Paper", "Orientation",
    "Margin X", "Margin Y",
};

static bool item_on(BrdTtyApp *a, int i)
{
    switch (i) {
    case 0: return a->edit[a->pane].view.wrap;
    case 1: return a->edit[a->pane].view.show_invisibles;
    case 2: return a->gutter;
    case 3: return a->color256;
    case 5: return a->settings_print_syntax;
    case 6: return a->settings_print_pn;
    default: return a->settings_ambi_narrow;
    }
}

static const char *item_value(BrdTtyApp *a, int i)
{
    static char size[16];
    switch (i) {
    case 0:
    case 1:
    case 2:
    case 5:
    case 6: return item_on(a, i) ? "on" : "off";
    case 3: return a->color256 ? "256" : "truecolor";
    case SETTINGS_FONT_ROW:
        snprintf(size, sizeof size, "%u pt", (unsigned)a->settings_print_pt);
        return size;
    case SETTINGS_PAPER_ROW:
        return tty_print_paper_name(
            (TtyPrintPaper)a->settings_print_paper);
    case SETTINGS_ORIENT_ROW:
        return a->settings_print_landscape ? "landscape" : "portrait";
    case SETTINGS_MARGIN_X_ROW:
        snprintf(size, sizeof size, "%u mm",
                 (unsigned)a->settings_print_margin_x_mm);
        return size;
    case SETTINGS_MARGIN_Y_ROW:
        snprintf(size, sizeof size, "%u mm",
                 (unsigned)a->settings_print_margin_y_mm);
        return size;
    default: return a->settings_ambi_narrow ? "narrow" : "default";
    }
}

static void settings_margin_adjust(BrdTtyApp *a, int i, int delta)
{
    int v = i == SETTINGS_MARGIN_X_ROW
                ? (int)a->settings_print_margin_x_mm
                : (int)a->settings_print_margin_y_mm;
    v += delta;
    if (v < 0) v = 0;
    if (v > TTY_PRINT_MARGIN_MAX_MM) v = TTY_PRINT_MARGIN_MAX_MM;
    if (i == SETTINGS_MARGIN_X_ROW)
        a->settings_print_margin_x_mm = (uint32_t)v;
    else
        a->settings_print_margin_y_mm = (uint32_t)v;
    a->needs_paint = true;
}

static void settings_toggle(BrdTtyApp *a, int i)
{
    switch (i) {
    case 0: {
        bool on = !a->edit[a->pane].view.wrap;
        for (int p = 0; p < 2; p++)
            brd_edit_set_wrap(&a->edit[p], on, &a->vp[p]);
        break;
    }
    case 1: {
        bool on = !a->edit[a->pane].view.show_invisibles;
        a->edit[0].view.show_invisibles = on;
        a->edit[1].view.show_invisibles = on;
        break;
    }
    case 2:
        a->gutter = !a->gutter;
        tty_app_on_resize(a);
        break;
    case 3:
        a->color256 = !a->color256;
        tty_paint_set_color256(&a->paint, a->color256);
        /* cell RGB does not change with the palette mode: force a full
         * frame so the SGR codes are re-emitted */
        tty_screen_close(&a->prev);
        tty_screen_init(&a->prev);
        break;
    case 5:
        a->settings_print_syntax = !a->settings_print_syntax;
        break;
    case 6:
        a->settings_print_pn = !a->settings_print_pn;
        break;
    case SETTINGS_FONT_ROW: {
        int v = (int)a->settings_print_pt + 1;
        a->settings_print_pt = (uint32_t)(v > 24 ? 6 : v);
        break;
    }
    case SETTINGS_PAPER_ROW:
        a->settings_print_paper =
            (a->settings_print_paper + 1) % TTY_PAPER_COUNT;
        break;
    case SETTINGS_ORIENT_ROW:
        a->settings_print_landscape = !a->settings_print_landscape;
        break;
    case SETTINGS_MARGIN_X_ROW:
    case SETTINGS_MARGIN_Y_ROW:
        settings_margin_adjust(a, i, 1);
        break;
    default:
        a->settings_ambi_narrow = !a->settings_ambi_narrow;
        break;
    }
    a->needs_paint = true;
}

static void settings_adjust(BrdTtyApp *a, int delta)
{
    int v = (int)a->settings_print_pt + delta;
    if (v < 6) v = 6;
    if (v > 24) v = 24;
    a->settings_print_pt = (uint32_t)v;
    a->needs_paint = true;
}

static void box_at(BrdTtyApp *a, int32_t bw, int32_t bh, int32_t *x,
                   int32_t *y)
{
    *x = (a->cur.cols - bw) / 2;
    if (*x < 0) *x = 0;
    *y = 2;
    if (*y + bh > a->cur.rows) *y = a->cur.rows - bh;
    if (*y < 1) *y = 1;
}

static void dialog_box(BrdTtyApp *a, int32_t *x, int32_t *y, int32_t *w,
                       int32_t *h)
{
    *w = 40;
    *h = SETTINGS_ITEMS + 3;   /* title, items, [ Close ], hint */
    box_at(a, *w, *h, x, y);
}

static void settings_close(BrdTtyApp *a)
{
    tty_session_commit_settings(a);
    a->mode = TTY_MODE_NONE;
    a->needs_paint = true;
}

void tty_settings_begin(BrdTtyApp *a)
{
    a->settings_sel = 0;
    a->mode = TTY_MODE_SETTINGS;
    a->needs_paint = true;
}

void tty_settings_key(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    a->needs_paint = true;
    if (ev->kind == BRD_TTY_EV_TEXT) {
        if (!ev->mods && ev->len == 1 && ev->bytes[0] == ' ') {
            if (a->settings_sel == SETTINGS_ITEMS) settings_close(a);
            else if (a->settings_sel == SETTINGS_FONT_ROW)
                settings_adjust(a, 1);
            else if (a->settings_sel == SETTINGS_MARGIN_X_ROW
                     || a->settings_sel == SETTINGS_MARGIN_Y_ROW)
                settings_margin_adjust(a, a->settings_sel, 1);
            else settings_toggle(a, a->settings_sel);
        }
        return;
    }
    if (ev->kind != BRD_TTY_EV_KEY) return;
    switch (ev->key) {
    case BRD_TTY_KEY_ESC:
        settings_close(a);
        return;
    case BRD_TTY_KEY_UP:
        a->settings_sel =
            (a->settings_sel + SETTINGS_SEL_COUNT - 1) % SETTINGS_SEL_COUNT;
        return;
    case BRD_TTY_KEY_DOWN:
        a->settings_sel = (a->settings_sel + 1) % SETTINGS_SEL_COUNT;
        return;
    case BRD_TTY_KEY_LEFT:
        if (a->settings_sel == SETTINGS_FONT_ROW) settings_adjust(a, -1);
        else if (a->settings_sel == SETTINGS_MARGIN_X_ROW
                 || a->settings_sel == SETTINGS_MARGIN_Y_ROW)
            settings_margin_adjust(a, a->settings_sel, -1);
        else if (a->settings_sel != SETTINGS_ITEMS)
            settings_toggle(a, a->settings_sel);
        else settings_close(a);
        return;
    case BRD_TTY_KEY_RIGHT:
        if (a->settings_sel == SETTINGS_FONT_ROW) settings_adjust(a, 1);
        else if (a->settings_sel == SETTINGS_MARGIN_X_ROW
                 || a->settings_sel == SETTINGS_MARGIN_Y_ROW)
            settings_margin_adjust(a, a->settings_sel, 1);
        else if (a->settings_sel != SETTINGS_ITEMS)
            settings_toggle(a, a->settings_sel);
        else settings_close(a);
        return;
    case BRD_TTY_KEY_ENTER:
        if (a->settings_sel == SETTINGS_ITEMS) settings_close(a);
        else settings_toggle(a, a->settings_sel);
        return;
    default:
        return;
    }
}

void tty_settings_click(BrdTtyApp *a, int32_t row, int32_t col)
{
    int32_t x, y, w, h;
    dialog_box(a, &x, &y, &w, &h);
    a->needs_paint = true;
    if (col < x || col >= x + w || row < y || row >= y + h) {
        settings_close(a);
        return;
    }
    int i = row - (y + 1);
    if (i == SETTINGS_ITEMS) {
        settings_close(a);
        return;
    }
    if (i < 0 || i >= SETTINGS_ITEMS) return;
    a->settings_sel = i;
    settings_toggle(a, i);
}

/* ── About overlay ──────────────────────────────────────────────────── */

#ifndef BRED4_APP_VERSION
#define BRED4_APP_VERSION "dev"
#endif

void tty_about_begin(BrdTtyApp *a)
{
    a->mode = TTY_MODE_ABOUT;
    a->needs_paint = true;
}

void tty_about_key(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    if (ev->kind != BRD_TTY_EV_KEY) return;
    if (ev->key != BRD_TTY_KEY_ESC && ev->key != BRD_TTY_KEY_ENTER) return;
    a->mode = TTY_MODE_NONE;
    a->needs_paint = true;
}

void tty_about_click(BrdTtyApp *a)
{
    a->mode = TTY_MODE_NONE;
    a->needs_paint = true;
}

void tty_about_render(BrdTtyApp *a)
{
    int32_t x, y, w = 44, h = 5;
    box_at(a, w, h, &x, &y);
    tty_render_fill_rect(a, y, x, h, w, BRD_TTY_COLOR_DEFAULT,
                         BRD_TTY_CF_REVERSE);
    tty_render_text_out(a, y, x + 2, "About", BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_BOLD));
    char line[64];
    snprintf(line, sizeof line, "br4 %s - bred4 terminal line",
             BRED4_APP_VERSION);
    tty_render_text_out(a, y + 2, x + 2, line, BRD_TTY_COLOR_DEFAULT,
                        BRD_TTY_CF_REVERSE);
    tty_render_text_out(a, y + h - 1, x + 2, "Esc / Enter / click closes",
                        BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_DIM));
}

void tty_settings_render(BrdTtyApp *a)
{
    int32_t x, y, w, h;
    dialog_box(a, &x, &y, &w, &h);
    tty_render_fill_rect(a, y, x, h, w, BRD_TTY_COLOR_DEFAULT,
                         BRD_TTY_CF_REVERSE);
    tty_render_text_out(a, y, x + 2, "Settings", BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_BOLD));
    for (int i = 0; i < SETTINGS_ITEMS; i++) {
        int32_t r = y + 1 + i;
        bool sel = i == a->settings_sel;
        uint8_t flags = (uint8_t)(BRD_TTY_CF_REVERSE
                                  | (sel ? (BRD_TTY_CF_BOLD
                                            | BRD_TTY_CF_UNDERLINE)
                                         : 0));
        tty_render_text_out(a, r, x + 2, k_label[i],
                            BRD_TTY_COLOR_DEFAULT, flags);
        const char *v = item_value(a, i);
        tty_render_text_out(a, r, x + w - 2 - (int32_t)strlen(v), v,
                            BRD_TTY_COLOR_DEFAULT, flags);
    }
    bool close_sel = a->settings_sel == SETTINGS_ITEMS;
    tty_render_text_out(a, y + 1 + SETTINGS_ITEMS, x + w - 11, "[ Close ]",
                        BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE
                                  | (close_sel ? (BRD_TTY_CF_BOLD
                                                  | BRD_TTY_CF_UNDERLINE)
                                               : 0)));
    tty_render_text_out(a, y + h - 1, x + 2,
                        "ambiwidth applies on restart",
                        BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_DIM));
}
