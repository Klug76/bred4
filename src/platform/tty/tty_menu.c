#include "tty_menu.h"

#include <stdio.h>
#include <string.h>

#include "platform/tty/tty_app.h"
#include "platform/tty/tty_keys.h"
#include "platform/tty/tty_render.h"
#include "core/lex/brd_lang.h"

#define ARRAY_LEN(x) ((int)(sizeof(x) / sizeof((x)[0])))

/*
 * Items mirror the win menu snapshot (docs/keys.md). Entries whose
 * feature lands in a later T4 slice are disabled placeholders (act NONE
 * + enabled false); they still render dim, exactly like the win menu
 * greys them. Hotkeys are first letters: a unique letter runs the item
 * at once, a repeated letter cycles the selection (win behavior).
 */

typedef struct menu_item {
    const char *label;
    bool (*enabled)(struct BrdTtyApp *a);
    bool (*checked)(struct BrdTtyApp *a, const struct menu_item *it);
    bool sub;
    const struct menu_item *sub_items;
    int sub_count;
    TtyAction act;
    int arg;
} TtyMenuItem;

typedef struct {
    const char        *title;
    const TtyMenuItem *items;
    int                count;
} TtyMenuSection;

static bool en_always(struct BrdTtyApp *a) { (void)a; return true; }
static bool en_never(struct BrdTtyApp *a)  { (void)a; return false; }
static bool en_path(struct BrdTtyApp *a)   { return a->sess.has_path; }
static bool en_recovery(struct BrdTtyApp *a) { return a->rec_avail; }

#define TTY_MENU_DYN_MAX    (BRD_MRU_CAP + 1)   /* entries + Clear List */
#define TTY_MENU_PATH_CELLS 40

static TtyMenuItem g_dyn[TTY_MENU_DYN_MAX];

/* Dynamic Syntax submenu: Auto, Off, then group headers and languages. */
#define TTY_SYNTAX_MAX   (BRD_LANG_COUNT + 16)
#define TTY_GROUP_LABELS 16
#define TTY_GROUP_LABEL_CELLS 40

static TtyMenuItem g_syntax[TTY_SYNTAX_MAX];
static char g_group_label[TTY_GROUP_LABELS][TTY_GROUP_LABEL_CELLS];

#define TTY_ENC_MAX 16
static TtyMenuItem g_enc[TTY_ENC_MAX];

static int syntax_items(TtyMenuItem *out, int cap);
static int encoding_items(TtyMenuItem *out, int cap);

static int open_recent_items(struct BrdTtyApp *a, TtyMenuItem *out, int cap)
{
    if (cap <= 0) return 0;
    int n = 0;
    if (a->mru.count == 0) {
        out[n++] = (TtyMenuItem){
            .label = "No recent files",
            .enabled = en_never,
            .act = TTY_ACT_NONE,
        };
    } else {
        int limit = a->mru.count < (size_t)cap - 1 ? (int)a->mru.count : cap - 1;
        for (int i = 0; i < limit; i++) {
            out[n++] = (TtyMenuItem){
                .label = a->mru.items[i].path,
                .enabled = en_always,
                .act = TTY_ACT_OPEN_RECENT,
                .arg = i,
            };
        }
    }
    if (n < cap) {
        out[n++] = (TtyMenuItem){
            .label = "Clear List",
            .enabled = a->mru.count ? en_always : en_never,
            .act = TTY_ACT_MRU_CLEAR,
        };
    }
    return n;
}

static const TtyMenuItem *sub_items_of(BrdTtyApp *a, const TtyMenuItem *parent,
                                       int *count)
{
    /* Open Recent is the dynamic submenu: built from the MRU on every
     * access; the items live in g_dyn until the next build. */
    if (parent->sub && parent->act == TTY_ACT_OPEN_RECENT
        && parent->sub_items == NULL) {
        *count = open_recent_items(a, g_dyn, TTY_MENU_DYN_MAX);
        return g_dyn;
    }
    if (parent->sub && parent->act == TTY_ACT_SYNTAX
        && parent->sub_items == NULL) {
        *count = syntax_items(g_syntax, TTY_SYNTAX_MAX);
        return g_syntax;
    }
    if (parent->sub && parent->act == TTY_ACT_RELOAD_AS
        && parent->sub_items == NULL) {
        *count = encoding_items(g_enc, TTY_ENC_MAX);
        return g_enc;
    }
    *count = parent->sub_count;
    return parent->sub_items;
}
static bool en_undo(struct BrdTtyApp *a)
{
    return a->sess.doc->hist.pos > 0;
}
static bool en_redo(struct BrdTtyApp *a)
{
    return a->sess.doc->hist.pos < a->sess.doc->hist.count;
}
static bool en_selection(struct BrdTtyApp *a)
{
    const BrdView *v = &a->edit[a->pane].view;
    return v->has_selection
        && (v->sel_mode == BRD_SEL_STREAM || v->sel_mode == BRD_SEL_BLOCK);
}
static bool en_nonempty(struct BrdTtyApp *a)
{
    return brd_doc_has_text(a->sess.doc);
}
static bool en_find_next(struct BrdTtyApp *a)
{
    return brd_doc_has_text(a->sess.doc) && a->find_has;
}
static bool chk_gutter(BrdTtyApp *a, const TtyMenuItem *it)
{ (void)it; return a->gutter; }
static bool chk_split(BrdTtyApp *a, const TtyMenuItem *it)
{ (void)it; return a->split; }
static bool chk_wrap(BrdTtyApp *a, const TtyMenuItem *it)
{ (void)it; return a->edit[a->pane].view.wrap; }
static bool chk_invis(BrdTtyApp *a, const TtyMenuItem *it)
{ (void)it; return a->edit[a->pane].view.show_invisibles; }

static bool chk_lang(BrdTtyApp *a, const TtyMenuItem *it)
{
    int choice = tty_session_syntax_choice(a);
    if (it->arg < 0) return choice < 0;
    return choice == it->arg;
}

static int encoding_items(TtyMenuItem *out, int cap)
{
    if (cap <= 0) return 0;
    int n = 0;
    out[n++] = (TtyMenuItem){
        .label = "Auto-detect", .enabled = en_always,
        .act = TTY_ACT_RELOAD_AS, .arg = BRD_ENC_AUTO,
    };
    const BrdEncoding *list = NULL;
    size_t count = 0;
    brd_enc_list(&list, &count);
    for (size_t i = 0; i < count && n < cap; i++) {
        out[n++] = (TtyMenuItem){
            .label = brd_enc_name(list[i]), .enabled = en_always,
            .act = TTY_ACT_RELOAD_AS, .arg = (int)list[i],
        };
    }
    return n;
}

static int syntax_items(TtyMenuItem *out, int cap)
{
    int n = 0;
    if (cap < 3) return 0;
    out[n++] = (TtyMenuItem){
        .label = "Auto", .enabled = en_always, .checked = chk_lang,
        .act = TTY_ACT_SYNTAX, .arg = -1,
    };
    out[n++] = (TtyMenuItem){
        .label = "Off", .enabled = en_always, .checked = chk_lang,
        .act = TTY_ACT_SYNTAX, .arg = 0,
    };
    size_t gi = 0;
    for (size_t g = 0; g < brd_lang_group_count() && n < cap; g++, gi++) {
        const BrdLangGroupEntry *grp = brd_lang_group_at(g);
        if (!grp || grp->count == 0) continue;
        if (gi < TTY_GROUP_LABELS) {
            snprintf(g_group_label[gi], sizeof g_group_label[gi], "  %s",
                     grp->display);
            out[n++] = (TtyMenuItem){
                .label = g_group_label[gi], .enabled = en_never,
                .act = TTY_ACT_NONE,
            };
        }
        for (int i = 0; i < grp->count && n < cap; i++) {
            int lang = (int)grp->langs[i];
            out[n++] = (TtyMenuItem){
                .label = brd_lang_display_name((BrdLang)lang),
                .enabled = en_always, .checked = chk_lang,
                .act = TTY_ACT_SYNTAX, .arg = lang,
            };
        }
    }
    return n;
}

static const TtyMenuItem k_convert[] = {
    { "To Spaces", en_nonempty, NULL, false, NULL, 0,
      TTY_ACT_CMD, BRD_EDIT_CMD_CONVERT_SPACES },
    { "To Tabs",   en_nonempty, NULL, false, NULL, 0,
      TTY_ACT_CMD, BRD_EDIT_CMD_CONVERT_TABS },
};

static const TtyMenuItem k_file[] = {
    { "New",         en_always, NULL, false, NULL, 0, TTY_ACT_NEW, 0 },
    { "Open",        en_always, NULL, false, NULL, 0, TTY_ACT_OPEN, 0 },
    { "Open Recent", en_always, NULL, true, NULL, 0, TTY_ACT_OPEN_RECENT, 0 },
    { "Recovery...", en_recovery, NULL, false, NULL, 0, TTY_ACT_RECOVERY, 0 },
    { "Reload",      en_path,   NULL, false, NULL, 0, TTY_ACT_RELOAD, 0 },
    { "Reload As",   en_path,   NULL, true,  NULL, 0, TTY_ACT_RELOAD_AS, 0 },
    { "Save",        en_always, NULL, false, NULL, 0, TTY_ACT_SAVE, 0 },
    { "Save As",     en_always, NULL, false, NULL, 0, TTY_ACT_SAVE_AS, 0 },
    { "Print...",    en_nonempty, NULL, false, NULL, 0, TTY_ACT_PRINT, 0 },
    { "Print to PDF...", en_nonempty, NULL, false, NULL, 0,
      TTY_ACT_PRINT_PDF, 0 },
    { "Exit",        en_always, NULL, false, NULL, 0, TTY_ACT_QUIT, 0 },
};

static const TtyMenuItem k_edit[] = {
    { "Undo",   en_undo,      NULL, false, NULL, 0,
      TTY_ACT_CMD, BRD_EDIT_CMD_UNDO },
    { "Redo",   en_redo,      NULL, false, NULL, 0,
      TTY_ACT_CMD, BRD_EDIT_CMD_REDO },
    { "Cut",    en_selection, NULL, false, NULL, 0, TTY_ACT_CUT, 0 },
    { "Copy",   en_selection, NULL, false, NULL, 0, TTY_ACT_COPY, 0 },
    { "Paste",  en_always,    NULL, false, NULL, 0, TTY_ACT_PASTE, 0 },
    { "Delete", en_selection, NULL, false, NULL, 0,
      TTY_ACT_CMD, BRD_EDIT_CMD_DELETE_FWD },
    { "Select All", en_nonempty, NULL, false, NULL, 0,
      TTY_ACT_MOVE, BRD_EDIT_MOVE_SELECT_ALL },
    { "Convert Indentation", en_nonempty, NULL, true, k_convert, 2,
      TTY_ACT_NONE, 0 },
    { "Trim Trailing Whitespace", en_nonempty, NULL, false, NULL, 0,
      TTY_ACT_CMD, BRD_EDIT_CMD_TRIM_TRAILING },
};

static const TtyMenuItem k_search[] = {
    { "Find",          en_nonempty,  NULL, false, NULL, 0, TTY_ACT_FIND, 0 },
    { "Replace",       en_nonempty,  NULL, false, NULL, 0, TTY_ACT_REPLACE, 0 },
    { "Find Next",     en_find_next, NULL, false, NULL, 0, TTY_ACT_FIND_NEXT, 0 },
    { "Find Previous", en_find_next, NULL, false, NULL, 0, TTY_ACT_FIND_PREV, 0 },
    { "Go to Line...", en_nonempty, NULL, false, NULL, 0, TTY_ACT_GOTO, 0 },
    { "Go to Start of File", en_nonempty, NULL, false, NULL, 0,
      TTY_ACT_MOVE, BRD_EDIT_MOVE_DOC_START },
    { "Go to End of File",   en_nonempty, NULL, false, NULL, 0,
      TTY_ACT_MOVE, BRD_EDIT_MOVE_DOC_END },
    { "Next Undecodable Byte", en_nonempty, NULL, false, NULL, 0,
      TTY_ACT_CMD, BRD_EDIT_CMD_NEXT_UNDECODABLE },
    { "Previous Undecodable Byte", en_nonempty, NULL, false, NULL, 0,
      TTY_ACT_CMD, BRD_EDIT_CMD_PREV_UNDECODABLE },
    { "Next Error", en_nonempty, NULL, false, NULL, 0,
      TTY_ACT_CMD, BRD_EDIT_CMD_NEXT_ERROR },
    { "Previous Error", en_nonempty, NULL, false, NULL, 0,
      TTY_ACT_CMD, BRD_EDIT_CMD_PREV_ERROR },
};

static const TtyMenuItem k_view[] = {
    { "Word Wrap",         en_always, chk_wrap,  false, NULL, 0,
      TTY_ACT_WRAP, 0 },
    { "Show Invisibles",   en_always, chk_invis, false, NULL, 0,
      TTY_ACT_INVIS, 0 },
    { "Show Line Numbers", en_always, chk_gutter, false, NULL, 0, TTY_ACT_GUTTER, 0 },
    { "Split View",        en_always, chk_split, false, NULL, 0, TTY_ACT_SPLIT, 0 },
    { "Focus Other Pane", en_always, NULL,      false, NULL, 0, TTY_ACT_FOCUS, 0 },
    { "Syntax",           en_always, NULL,      true,  NULL, 0, TTY_ACT_SYNTAX, 0 },
};

static const TtyMenuItem k_tools[] = {
    { "Settings", en_always, NULL, false, NULL, 0, TTY_ACT_SETTINGS, 0 },
};

static const TtyMenuItem k_help[] = {
    { "About", en_always, NULL, false, NULL, 0, TTY_ACT_ABOUT, 0 },
};

static const TtyMenuSection k_sections[] = {
    { "File", k_file, ARRAY_LEN(k_file) },
    { "Edit", k_edit, ARRAY_LEN(k_edit) },
    { "Search", k_search, ARRAY_LEN(k_search) },
    { "View", k_view, ARRAY_LEN(k_view) },
    { "Tools", k_tools, ARRAY_LEN(k_tools) },
    { "Help", k_help, ARRAY_LEN(k_help) },
};
#define TTY_MENU_NSECTIONS ARRAY_LEN(k_sections)

/* ── state helpers ──────────────────────────────────────────────────── */

static const TtyMenuSection *cur_section(BrdTtyApp *a)
{
    return &k_sections[a->menu.section];
}

static const TtyMenuItem *cur_items(BrdTtyApp *a, int *count)
{
    const TtyMenuSection *s = cur_section(a);
    if (a->menu.sub_open)
        return sub_items_of(a, &s->items[a->menu.item], count);
    *count = s->count;
    return s->items;
}

static const TtyMenuItem *cur_focus(BrdTtyApp *a)
{
    int count = 0;
    const TtyMenuItem *items = cur_items(a, &count);
    int idx = a->menu.sub_open ? a->menu.sub : a->menu.item;
    if (idx < 0 || idx >= count) return NULL;
    return &items[idx];
}

static void run_item(BrdTtyApp *a, const TtyMenuItem *it)
{
    if (!it || !it->enabled(a)) return;
    a->mode = TTY_MODE_NONE;
    tty_keys_exec_action(a, it->act, it->arg, false);
}

static int menu_rows(BrdTtyApp *a)
{
    int vis = a->cur.rows - 2;
    return vis > 1 ? vis : 1;
}

static void scroll_into_view(BrdTtyApp *a, int *top, int idx, int count)
{
    int vis = menu_rows(a);
    if (count < 1) {
        *top = 0;
        return;
    }
    if (idx < *top) *top = idx;
    if (idx >= *top + vis) *top = idx - vis + 1;
    if (*top < 0) *top = 0;
    if (*top > count - vis) *top = count > vis ? count - vis : 0;
}

static void scroll_focus(BrdTtyApp *a, int count)
{
    if (a->menu.sub_open)
        scroll_into_view(a, &a->menu.sub_top, a->menu.sub, count);
    else
        scroll_into_view(a, &a->menu.top, a->menu.item, count);
}

static void open_submenu(BrdTtyApp *a)
{
    a->menu.sub_open = true;
    a->menu.sub = 0;
    a->menu.sub_top = 0;
    /* Land on the checked entry (the current language), not on row 0:
     * the Syntax list is longer than one screen. */
    int count = 0;
    const TtyMenuItem *items = cur_items(a, &count);
    for (int i = 0; i < count; i++) {
        if (items[i].enabled(a) && items[i].checked
            && items[i].checked(a, &items[i])) {
            a->menu.sub = i;
            break;
        }
    }
    scroll_focus(a, count);
}

static void move_focus(BrdTtyApp *a, int dir)
{
    int count = 0;
    const TtyMenuItem *items = cur_items(a, &count);
    int *idx = a->menu.sub_open ? &a->menu.sub : &a->menu.item;
    if (!count) return;
    for (int step = 0; step < count; step++) {
        *idx = (*idx + dir + count) % count;
        if (items[*idx].enabled(a)) break;
    }
    scroll_focus(a, count);
}

static void page_focus(BrdTtyApp *a, int dir)
{
    int count = 0;
    const TtyMenuItem *items = cur_items(a, &count);
    int *idx = a->menu.sub_open ? &a->menu.sub : &a->menu.item;
    int vis = menu_rows(a);
    int target = *idx;
    int moved = 0;
    for (int step = 0; step < count && moved < vis; step++) {
        int next = target + dir;
        if (next < 0 || next >= count) break;   /* clamp, do not wrap */
        target = next;
        if (items[target].enabled(a)) moved++;
    }
    *idx = target;
    scroll_focus(a, count);
}

static void edge_focus(BrdTtyApp *a, int last)
{
    int count = 0;
    const TtyMenuItem *items = cur_items(a, &count);
    int *idx = a->menu.sub_open ? &a->menu.sub : &a->menu.item;
    for (int i = 0; i < count; i++) {
        int at = last ? count - 1 - i : i;
        if (items[at].enabled(a)) {
            *idx = at;
            break;
        }
    }
    scroll_focus(a, count);
}

static void move_section(BrdTtyApp *a, int dir)
{
    a->menu.section =
        (a->menu.section + dir + TTY_MENU_NSECTIONS) % TTY_MENU_NSECTIONS;
    a->menu.item = 0;
    a->menu.top = 0;
    a->menu.sub_open = false;
    a->menu.sub = 0;
    a->menu.sub_top = 0;
}

static void menu_letter(BrdTtyApp *a, char ch)
{
    int count = 0;
    const TtyMenuItem *items = cur_items(a, &count);
    int *idx = a->menu.sub_open ? &a->menu.sub : &a->menu.item;
    int matches = 0, first = -1;
    for (int i = 0; i < count; i++) {
        if (items[i].act == TTY_ACT_OPEN_RECENT) continue;
        char c0 = items[i].label[0];
        if (c0 && (char)(c0 | 0x20) == ch) {
            matches++;
            if (first < 0) first = i;
        }
    }
    if (!matches) return;
    if (matches == 1) {
        *idx = first;
        run_item(a, &items[first]);
        return;
    }
    for (int step = 0; step < count; step++) {
        *idx = (*idx + 1) % count;
        if (items[*idx].act == TTY_ACT_OPEN_RECENT) continue;
        char c0 = items[*idx].label[0];
        if (c0 && (char)(c0 | 0x20) == ch) break;
    }
    scroll_focus(a, count);
}

/* ── keys ───────────────────────────────────────────────────────────── */

void tty_menu_toggle(BrdTtyApp *a)
{
    if (a->mode == TTY_MODE_MENU) {   /* F9 toggles (mc behavior) */
        a->mode = TTY_MODE_NONE;
        a->needs_paint = true;
        return;
    }
    a->mode = TTY_MODE_MENU;
    a->menu.section = 0;
    a->menu.item = 0;
    a->menu.top = 0;
    a->menu.sub_open = false;
    a->menu.sub = 0;
    a->menu.sub_top = 0;
    tty_recovery_menu_probe(a);
    a->needs_paint = true;
}

/* The menu's own open keys toggle it: pressing one while the dropdown
 * is open closes it (the same promise the bind table makes). */
static bool menu_toggle_key(const BrdTtyEvent *ev)
{
    if (ev->kind == BRD_TTY_EV_KEY)
        return ev->key == BRD_TTY_KEY_F9 || ev->key == BRD_TTY_KEY_F10;
    if (ev->kind != BRD_TTY_EV_TEXT || ev->mods != BRD_TTY_MOD_ALT)
        return false;
    /* the binding layer normalizes non-QWERTY layouts the same way */
    return tty_key_qwerty_letter(tty_ev_first_cp(ev)) == 'f';
}

void tty_menu_key(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    a->needs_paint = true;
    if (menu_toggle_key(ev)) {
        tty_menu_toggle(a);
        return;
    }
    if (ev->kind == BRD_TTY_EV_TEXT) {
        if (ev->mods) return;
        uint8_t ch = ev->utf8_len ? ev->utf8[0]
                                  : (ev->len ? ev->bytes[0] : 0);
        if (ch >= 'A' && ch <= 'Z') ch = (uint8_t)(ch + 0x20);
        if (ch < 'a' || ch > 'z') return;
        menu_letter(a, (char)ch);
        return;
    }
    if (ev->kind != BRD_TTY_EV_KEY) return;
    switch (ev->key) {
    case BRD_TTY_KEY_ESC:
        if (a->menu.sub_open) a->menu.sub_open = false;
        else a->mode = TTY_MODE_NONE;
        return;
    case BRD_TTY_KEY_LEFT:
        if (a->menu.sub_open) a->menu.sub_open = false;
        else move_section(a, -1);
        return;
    case BRD_TTY_KEY_RIGHT: {
        const TtyMenuItem *it = cur_focus(a);
        if (it && it->sub && !a->menu.sub_open) {
            open_submenu(a);
        } else {
            move_section(a, 1);
        }
        return;
    }
    case BRD_TTY_KEY_UP:
        move_focus(a, -1);
        return;
    case BRD_TTY_KEY_DOWN:
        move_focus(a, 1);
        return;
    case BRD_TTY_KEY_PAGE_UP:
        page_focus(a, -1);
        return;
    case BRD_TTY_KEY_PAGE_DOWN:
        page_focus(a, 1);
        return;
    case BRD_TTY_KEY_HOME:
        edge_focus(a, 0);
        return;
    case BRD_TTY_KEY_END:
        edge_focus(a, 1);
        return;
    case BRD_TTY_KEY_ENTER: {
        const TtyMenuItem *it = cur_focus(a);
        if (it && it->sub && !a->menu.sub_open) {
            open_submenu(a);
            return;
        }
        run_item(a, it);
        return;
    }
    default:
        return;
    }
}

/* ── render ─────────────────────────────────────────────────────────── */

static int section_x(int s)
{
    int x = 0;
    for (int i = 0; i < s; i++)
        x += (int)strlen(k_sections[i].title) + 2;
    return x;
}

static int panel_width(const TtyMenuItem *items, int count)
{
    int w = 3;   /* check + space + right pad */
    for (int i = 0; i < count; i++) {
        int cells;
        if (items[i].act == TTY_ACT_OPEN_RECENT) {
            int32_t c = tty_render_utf8_cells(items[i].label,
                                              (uint32_t)strlen(
                                                  items[i].label));
            cells = c > TTY_MENU_PATH_CELLS ? TTY_MENU_PATH_CELLS : (int)c;
        } else {
            cells = (int)strlen(items[i].label);
        }
        int need = 2 + cells + (items[i].sub ? 2 : 0) + 1;
        if (need > w) w = need;
    }
    return w;
}

static void render_row(BrdTtyApp *a, int row, int x, int width,
                       const TtyMenuItem *it, bool selected)
{
    bool on = it->enabled(a);
    /* panel text keeps the default fg: REVERSE then swaps the terminal's
     * own colors, which stays readable in light and dark themes alike
     * (an explicit fg goes white-on-white or black-on-black depending
     * on the theme) */
    uint32_t fg = BRD_TTY_COLOR_DEFAULT;
    uint8_t sel_flags = (uint8_t)(BRD_TTY_CF_BOLD | BRD_TTY_CF_UNDERLINE);
    uint8_t flags = (uint8_t)((selected ? sel_flags : 0)
                              | (on ? 0 : BRD_TTY_CF_DIM)
                              | BRD_TTY_CF_REVERSE);
    tty_render_fill_rect(a, row, x, 1, width, BRD_TTY_COLOR_DEFAULT,
                         BRD_TTY_CF_REVERSE);
    if (it->checked && it->checked(a, it))
        tty_render_put_cp(a, row, x, 0x2713u, fg, flags);
    const char *label = it->label;
    bool path = it->act == TTY_ACT_OPEN_RECENT;
    if (on && !selected && label[0] && !path) {
        char hot[2] = { label[0], 0 };
        tty_render_text_out(a, row, x + 2, hot, a->theme.menu_hot_fg,
                            BRD_TTY_CF_REVERSE);
        tty_render_text_out(a, row, x + 3, label + 1, fg, flags);
    } else if (path) {
        int32_t room = width - 3;
        if (room < 0) room = 0;
        if (room > TTY_MENU_PATH_CELLS) room = TTY_MENU_PATH_CELLS;
        char brief[TTY_MENU_PATH_CELLS * 4 + 8];
        tty_render_path_brief(label, room, brief, sizeof brief);
        tty_render_text_utf8(a, row, x + 2, brief,
                             (uint32_t)strlen(brief), fg, flags);
    } else {
        tty_render_text_out(a, row, x + 2, label, fg, flags);
    }
    if (it->sub)
        tty_render_text_out(a, row, x + width - 3, " >", fg, flags);
}

static void render_dropdown(BrdTtyApp *a)
{
    const TtyMenuSection *s = cur_section(a);
    int x = section_x(a->menu.section);
    int w = panel_width(s->items, s->count);
    int maxw = a->cur.cols - x;
    if (maxw < 1) return;
    if (w > maxw) w = maxw;
    int vis = menu_rows(a);
    int top = a->menu.top;
    if (top > s->count - vis) top = s->count > vis ? s->count - vis : 0;
    if (top < 0) top = 0;
    int shown = s->count - top;
    if (shown > vis) shown = vis;
    tty_render_fill_rect(a, 1, x, shown, w, BRD_TTY_COLOR_DEFAULT,
                         BRD_TTY_CF_REVERSE);
    for (int i = 0; i < shown; i++)
        render_row(a, 1 + i, x, w, &s->items[top + i],
                   !a->menu.sub_open && top + i == a->menu.item);
    if (!a->menu.sub_open) return;
    const TtyMenuItem *parent = &s->items[a->menu.item];
    int sub_count = 0;
    const TtyMenuItem *sub = sub_items_of(a, parent, &sub_count);
    int sx = x + w;
    if (sx >= a->cur.cols) return;
    int sw = panel_width(sub, sub_count);
    int smax = a->cur.cols - sx;
    if (sw > smax) sw = smax;
    int stop = a->menu.sub_top;
    if (stop > sub_count - vis) stop = sub_count > vis ? sub_count - vis : 0;
    if (stop < 0) stop = 0;
    int ssh = sub_count - stop;
    if (ssh > vis) ssh = vis;
    tty_render_fill_rect(a, 1, sx, ssh, sw, BRD_TTY_COLOR_DEFAULT,
                         BRD_TTY_CF_REVERSE);
    for (int i = 0; i < ssh; i++)
        render_row(a, 1 + i, sx, sw, &sub[stop + i],
                   stop + i == a->menu.sub);
}

/* ── mouse ──────────────────────────────────────────────────────────── */

static int bar_section_at(int32_t col)
{
    for (int s = 0; s < TTY_MENU_NSECTIONS; s++) {
        int x = section_x(s);
        int w = (int)strlen(k_sections[s].title) + 2;
        if (col >= x && col < x + w) return s;
    }
    return -1;
}

void tty_menu_click(BrdTtyApp *a, int32_t row, int32_t col)
{
    a->needs_paint = true;
    if (row == 0) {
        int s = bar_section_at(col);
        if (s < 0) return;
        if (a->mode == TTY_MODE_MENU && a->menu.section == s)
            a->mode = TTY_MODE_NONE;   /* the active title toggles */
        else {
            a->mode = TTY_MODE_MENU;
            a->menu.section = s;
            a->menu.item = 0;
            a->menu.top = 0;
            a->menu.sub_open = false;
            a->menu.sub = 0;
            a->menu.sub_top = 0;
            tty_recovery_menu_probe(a);
        }
        return;
    }
    if (a->mode != TTY_MODE_MENU) return;
    const TtyMenuSection *s = cur_section(a);
    int x = section_x(a->menu.section);
    int w = panel_width(s->items, s->count);
    int maxw = a->cur.cols - x;
    if (maxw < 1) return;
    if (w > maxw) w = maxw;
    int vis = menu_rows(a);
    int top = a->menu.top;
    if (top > s->count - vis) top = s->count > vis ? s->count - vis : 0;
    if (top < 0) top = 0;
    int shown = s->count - top;
    if (shown > vis) shown = vis;
    if (col >= x && col < x + w && row >= 1 && row < 1 + shown) {
        int idx = top + (int)(row - 1);
        a->menu.item = idx;
        const TtyMenuItem *it = &s->items[idx];
        if (it->sub) {
            open_submenu(a);
            return;
        }
        run_item(a, it);   /* disabled items keep the menu open */
        return;
    }
    if (a->menu.sub_open) {
        const TtyMenuItem *parent = &s->items[a->menu.item];
        int sub_count = 0;
        const TtyMenuItem *sub = sub_items_of(a, parent, &sub_count);
        int sx = x + w;
        int sw = panel_width(sub, sub_count);
        int smax = a->cur.cols - sx;
        if (sx >= a->cur.cols || smax < 1) {
            a->mode = TTY_MODE_NONE;
            return;
        }
        if (sw > smax) sw = smax;
        int stop = a->menu.sub_top;
        if (stop > sub_count - vis)
            stop = sub_count > vis ? sub_count - vis : 0;
        if (stop < 0) stop = 0;
        int ssh = sub_count - stop;
        if (ssh > vis) ssh = vis;
        if (col >= sx && col < sx + sw && row >= 1 && row < 1 + ssh) {
            int idx = stop + (int)(row - 1);
            a->menu.sub = idx;
            run_item(a, &sub[idx]);
            return;
        }
    }
    a->mode = TTY_MODE_NONE;   /* a press outside every panel closes */
}

/* ── render ─────────────────────────────────────────────────────────── */

static void render_bar(BrdTtyApp *a)
{
    /* A modal dialog owns the input: dim the bar so it does not read as
     * clickable (its clicks are ignored by the key router). */
    bool modal = a->mode != TTY_MODE_NONE && a->mode != TTY_MODE_MENU;
    uint32_t fg_bar = modal ? a->theme.dim : BRD_TTY_COLOR_DEFAULT;
    tty_render_fill_rect(a, 0, 0, 1, a->cur.cols, fg_bar, BRD_TTY_CF_REVERSE);
    for (int s = 0; s < TTY_MENU_NSECTIONS; s++) {
        bool open = a->mode == TTY_MODE_MENU && a->menu.section == s;
        uint32_t fg = fg_bar;
        uint8_t flags = open ? (uint8_t)(BRD_TTY_CF_BOLD | BRD_TTY_CF_REVERSE)
                             : BRD_TTY_CF_REVERSE;
        char buf[32];
        snprintf(buf, sizeof buf, " %s ", k_sections[s].title);
        tty_render_text_out(a, 0, section_x(s), buf, fg, flags);
    }
}

void tty_menu_render(BrdTtyApp *a)
{
    render_bar(a);
    if (a->mode == TTY_MODE_MENU) render_dropdown(a);
}
