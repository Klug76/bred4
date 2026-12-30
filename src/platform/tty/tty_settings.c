#include "tty_settings.h"

#include <stdio.h>
#include <string.h>

#include "core/lex/brd_lang.h"
#include "platform/tty/tty_app.h"
#include "platform/tty/tty_keys.h"
#include "platform/tty/tty_print.h"
#include "platform/tty/tty_render.h"
#include "platform/tty/tty_session.h"

/*
 * Items are read live from the app: wrap/invisibles from the active pane
 * (a toggle applies to both panes), gutter/color from the app, ambiwidth
 * from the persisted target. Ambiwidth is written but not applied now —
 * the core width table feeds every deriv and wrap cache, and there is no
 * invalidation key for it. The type page edits [syntax] overrides for the
 * active file's extension; the policy itself lives in tty_session.c.
 */

enum {
    SETTINGS_PAGE_GLOBAL = 0,
    SETTINGS_PAGE_TYPE,
    SETTINGS_PAGE_PRINT,
    SETTINGS_PAGE_COUNT
};

#define SETTINGS_GLOBAL_ITEMS 7
#define SETTINGS_TYPE_ITEMS 6
#define SETTINGS_PRINT_ITEMS 7
#define SETTINGS_ITEMS_MAX SETTINGS_PRINT_ITEMS
#define SETTINGS_BOX_W 40
#define SETTINGS_BOX_H (SETTINGS_ITEMS_MAX + 3)   /* title, rows, close, hint */

#define SETTINGS_FONT_ROW 2
#define SETTINGS_MARGIN_X_ROW 5
#define SETTINGS_MARGIN_Y_ROW 6

static const char *const k_global_label[SETTINGS_GLOBAL_ITEMS] = {
    "Word Wrap", "Show Invisibles", "Line Numbers", "Color", "Ambiwidth",
    "Syntax", "Diagnostics",
};

static const char *const k_type_label[SETTINGS_TYPE_ITEMS] = {
    "File type", "Syntax", "Diagnostics", "Tab size", "Indent",
    "Virtual space",
};

static const char *const k_print_label[SETTINGS_PRINT_ITEMS] = {
    "Syntax Colors", "Page Numbers", "Print Size", "Paper", "Orientation",
    "Margin X", "Margin Y",
};

static const char *const k_page_name[SETTINGS_PAGE_COUNT] = {
    "Global", "Current type", "Print",
};

static int page_items(int page)
{
    if (page == SETTINGS_PAGE_TYPE) return SETTINGS_TYPE_ITEMS;
    if (page == SETTINGS_PAGE_PRINT) return SETTINGS_PRINT_ITEMS;
    return SETTINGS_GLOBAL_ITEMS;
}

static const char *page_label(int page, int i)
{
    if (page == SETTINGS_PAGE_TYPE) return k_type_label[i];
    if (page == SETTINGS_PAGE_PRINT) return k_print_label[i];
    return k_global_label[i];
}

static const char *syntax_choice_name(int v)
{
    if (v < 0) return "Auto";
    if (v == 0) return "Off";
    return brd_lang_display_name((BrdLang)v);
}

static const char *diag_choice_name(int v)
{
    if (v == 1) return "On";
    if (v == 2) return "Off";
    return "Default";
}

static const char *indent_choice_name(int mode)
{
    if (mode == BRD_INDENT_SPACES) return "Spaces";
    if (mode == BRD_INDENT_TABS) return "Tabs";
    return "Auto";
}

static const char *item_value(BrdTtyApp *a, int page, int i)
{
    static char buf[24];
    if (page == SETTINGS_PAGE_GLOBAL) {
        switch (i) {
        case 0: return a->edit[a->pane].view.wrap ? "on" : "off";
        case 1: return a->edit[a->pane].view.show_invisibles ? "on" : "off";
        case 2: return a->gutter ? "on" : "off";
        case 3: return a->color256 ? "256" : "truecolor";
        case 4: return a->settings_ambi_narrow ? "narrow" : "default";
        case 5: return a->settings_syntax ? "on" : "off";
        default: return a->settings_diag ? "on" : "off";
        }
    }
    if (page == SETTINGS_PAGE_TYPE) {
        if (i == 0) {
            tty_session_type_key(a, buf, sizeof buf);
            return buf;
        }
        if (i == 1)
            return syntax_choice_name(tty_session_type_syntax(a));
        if (i == 2) return diag_choice_name(tty_session_type_diag(a));
        BrdIndentPrefs in = tty_session_indent(a);
        if (i == 3) {
            snprintf(buf, sizeof buf, "%d", in.tab_size);
            return buf;
        }
        if (i == 4) return indent_choice_name((int)in.mode);
        return in.vspace ? "on" : "off";
    }
    switch (i) {
    case 0: return a->settings_print_syntax ? "on" : "off";
    case 1: return a->settings_print_pn ? "on" : "off";
    case SETTINGS_FONT_ROW:
        snprintf(buf, sizeof buf, "%u pt", (unsigned)a->settings_print_pt);
        return buf;
    case 3:
        return tty_print_paper_name(
            (TtyPrintPaper)a->settings_print_paper);
    case 4: return a->settings_print_landscape ? "landscape" : "portrait";
    case SETTINGS_MARGIN_X_ROW:
        snprintf(buf, sizeof buf, "%u mm",
                 (unsigned)a->settings_print_margin_x_mm);
        return buf;
    default:
        snprintf(buf, sizeof buf, "%u mm",
                 (unsigned)a->settings_print_margin_y_mm);
        return buf;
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

static void settings_type_step(BrdTtyApp *a, int i, int delta)
{
    if (i == 1) {
        int v = tty_session_type_syntax(a);
        if (delta < 0)
            v = v < 0 ? BRD_LANG_COUNT - 1 : v - 1;
        else
            v = v < 0 ? 0 : (v + 1 >= BRD_LANG_COUNT ? -1 : v + 1);
        tty_session_set_type_syntax(a, v);
    } else if (i == 2) {
        int v = tty_session_type_diag(a);
        v = (v + (delta < 0 ? 2 : 1)) % 3;
        tty_session_set_type_diag(a, v);
    } else if (i == 3) {
        int v = tty_session_indent(a).tab_size + delta;
        if (v < 1) v = 1;
        if (v > BRD_INDENT_TAB_SIZE_MAX) v = BRD_INDENT_TAB_SIZE_MAX;
        tty_session_set_type_tab_size(a, v);
    } else if (i == 4) {
        int v = (int)tty_session_indent(a).mode;
        if (delta < 0)
            v = v == BRD_INDENT_AUTO ? BRD_INDENT_TABS : v - 1;
        else
            v = (v + 1) % (BRD_INDENT_TABS + 1);
        tty_session_set_type_indent(a, v == BRD_INDENT_AUTO ? -1 : v);
    } else if (i == 5) {
        tty_session_set_type_vspace(a, !tty_session_indent(a).vspace);
    }
    a->needs_paint = true;
}

static void settings_toggle(BrdTtyApp *a, int page, int i)
{
    if (page == SETTINGS_PAGE_TYPE) {
        settings_type_step(a, i, 1);
        return;
    }
    if (page == SETTINGS_PAGE_PRINT) {
        switch (i) {
        case 0:
            a->settings_print_syntax = !a->settings_print_syntax;
            break;
        case 1:
            a->settings_print_pn = !a->settings_print_pn;
            break;
        case SETTINGS_FONT_ROW: {
            int v = (int)a->settings_print_pt + 1;
            a->settings_print_pt = (uint32_t)(v > 24 ? 6 : v);
            break;
        }
        case 3:
            a->settings_print_paper =
                (a->settings_print_paper + 1) % TTY_PAPER_COUNT;
            break;
        case 4:
            a->settings_print_landscape = !a->settings_print_landscape;
            break;
        default:
            settings_margin_adjust(a, i, 1);
            break;
        }
        a->needs_paint = true;
        return;
    }
    switch (i) {
    case 0:
        tty_settings_toggle_wrap(a);
        break;
    case 1:
        tty_settings_toggle_invis(a);
        break;
    case 2:
        tty_settings_toggle_gutter(a);
        break;
    case 3:
        a->color256 = !a->color256;
        tty_paint_set_color256(&a->paint, a->color256);
        /* cell RGB does not change with the palette mode: force a full
         * frame so the SGR codes are re-emitted */
        tty_screen_close(&a->prev);
        tty_screen_init(&a->prev);
        break;
    case 4:
        a->settings_ambi_narrow = !a->settings_ambi_narrow;
        break;
    case 5:
        a->settings_syntax = !a->settings_syntax;
        tty_session_apply_policy(a);
        break;
    default:
        a->settings_diag = !a->settings_diag;
        tty_session_apply_policy(a);
        break;
    }
    a->needs_paint = true;
}

void tty_settings_toggle_wrap(BrdTtyApp *a)
{
    bool on = !a->edit[a->pane].view.wrap;
    for (int p = 0; p < 2; p++)
        brd_edit_set_wrap(&a->edit[p], on, &a->vp[p]);
    a->settings_wrap_set = true;
    a->settings_wrap_on = on;
    a->settings_dirty = true;
    a->needs_paint = true;
}

void tty_settings_toggle_invis(BrdTtyApp *a)
{
    bool on = !a->edit[a->pane].view.show_invisibles;
    a->edit[0].view.show_invisibles = on;
    a->edit[1].view.show_invisibles = on;
    a->settings_invis_set = true;
    a->settings_invis_on = on;
    a->settings_dirty = true;
    a->needs_paint = true;
}

void tty_settings_toggle_gutter(BrdTtyApp *a)
{
    a->gutter = !a->gutter;
    tty_app_on_resize(a);
    a->settings_dirty = true;
    a->needs_paint = true;
}

static void settings_step(BrdTtyApp *a, int delta)
{
    int page = a->settings_page;
    int i = a->settings_sel;
    if (page == SETTINGS_PAGE_TYPE) settings_type_step(a, i, delta);
    else if (page == SETTINGS_PAGE_PRINT && i == SETTINGS_FONT_ROW) {
        int v = (int)a->settings_print_pt + delta;
        if (v < 6) v = 6;
        if (v > 24) v = 24;
        a->settings_print_pt = (uint32_t)v;
        a->needs_paint = true;
    } else if (page == SETTINGS_PAGE_PRINT
               && (i == SETTINGS_MARGIN_X_ROW
                   || i == SETTINGS_MARGIN_Y_ROW)) {
        settings_margin_adjust(a, i, delta);
    } else {
        settings_toggle(a, page, i);
    }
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
    *w = SETTINGS_BOX_W;
    *h = SETTINGS_BOX_H;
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
    a->settings_page = SETTINGS_PAGE_GLOBAL;
    a->settings_sel = 0;
    a->mode = TTY_MODE_SETTINGS;
    a->needs_paint = true;
}

static void settings_page_step(BrdTtyApp *a, int delta)
{
    a->settings_page =
        (a->settings_page + SETTINGS_PAGE_COUNT + delta) % SETTINGS_PAGE_COUNT;
    a->settings_sel = 0;
    a->needs_paint = true;
}

void tty_settings_key(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    a->needs_paint = true;
    int items = page_items(a->settings_page);
    if (ev->kind == BRD_TTY_EV_TEXT) {
        if (tty_ev_text_byte(ev) == ' ') {
            if (a->settings_sel == items) settings_close(a);
            else settings_toggle(a, a->settings_page, a->settings_sel);
        }
        return;
    }
    if (ev->kind != BRD_TTY_EV_KEY) return;
    if (ev->key == BRD_TTY_KEY_TAB) {
        if (!(ev->mods & ~BRD_TTY_MOD_SHIFT))
            settings_page_step(a, ev->mods & BRD_TTY_MOD_SHIFT ? -1 : 1);
        return;
    }
    switch (ev->key) {
    case BRD_TTY_KEY_ESC:
        settings_close(a);
        return;
    case BRD_TTY_KEY_UP:
        a->settings_sel = (a->settings_sel + items) % (items + 1);
        return;
    case BRD_TTY_KEY_DOWN:
        a->settings_sel = (a->settings_sel + 1) % (items + 1);
        return;
    case BRD_TTY_KEY_LEFT:
        if (a->settings_sel == items) settings_close(a);
        else settings_step(a, -1);
        return;
    case BRD_TTY_KEY_RIGHT:
        if (a->settings_sel == items) settings_close(a);
        else settings_step(a, 1);
        return;
    case BRD_TTY_KEY_ENTER:
        if (a->settings_sel == items) settings_close(a);
        else settings_toggle(a, a->settings_page, a->settings_sel);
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
    int items = page_items(a->settings_page);
    int i = row - (y + 1);
    if (i == items) {
        settings_close(a);
        return;
    }
    if (i < 0 || i >= items) return;
    a->settings_sel = i;
    settings_toggle(a, a->settings_page, i);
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
    snprintf(line, sizeof line, "br4 %s - Bred4 terminal line",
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
    char title[48];
    snprintf(title, sizeof title, "Settings: %s",
             k_page_name[a->settings_page]);
    tty_render_text_out(a, y, x + 2, title, BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_BOLD));
    int items = page_items(a->settings_page);
    for (int i = 0; i < items; i++) {
        int32_t r = y + 1 + i;
        bool sel = i == a->settings_sel;
        uint8_t flags = (uint8_t)(BRD_TTY_CF_REVERSE
                                  | (sel ? (BRD_TTY_CF_BOLD
                                            | BRD_TTY_CF_UNDERLINE)
                                         : 0));
        tty_render_text_out(a, r, x + 2, page_label(a->settings_page, i),
                            BRD_TTY_COLOR_DEFAULT, flags);
        const char *v = item_value(a, a->settings_page, i);
        tty_render_text_out(a, r, x + w - 2 - (int32_t)strlen(v), v,
                            BRD_TTY_COLOR_DEFAULT, flags);
    }
    bool close_sel = a->settings_sel == items;
    tty_render_text_out(a, y + 1 + items, x + w - 11, "[ Close ]",
                        BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE
                                  | (close_sel ? (BRD_TTY_CF_BOLD
                                                  | BRD_TTY_CF_UNDERLINE)
                                               : 0)));
    const char *hint =
        a->settings_page == SETTINGS_PAGE_GLOBAL
                && a->settings_sel == 4
            ? "ambiwidth applies on restart"
            : "Tab: pages   Esc: close";
    tty_render_text_out(a, y + h - 1, x + 2, hint, BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_DIM));
}
