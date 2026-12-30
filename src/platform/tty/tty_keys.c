#include "tty_keys.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/brd_edit_state.h"
#include "core/brd_oom.h"
#include "core/brd_grid.h"
#include "core/brd_word.h"
#include "platform/tty/tty_app.h"
#include "platform/tty/tty_clip_exec.h"
#include "platform/tty/tty_menu.h"
#include "platform/tty/tty_prompt.h"
#include "platform/tty/tty_print.h"
#include "platform/tty/tty_render.h"
#include "platform/tty/tty_scan.h"
#include "platform/tty/tty_settings.h"

/*
 * Bind table: KEY events match by (key, mods); TEXT events match
 * (cp, mods) with the cp lowercased under Ctrl (kitty/modifyOtherKeys
 * send uppercase under Shift). The movement family participates in the
 * shift-blind second pass (win exec_hotkey): Shift stays the uniform
 * extend modifier. Ctrl-digits are unreachable on legacy xterm, so
 * invisibles also binds Alt+8.
 */

typedef struct {
    BrdTtyKey key;
    uint32_t  cp;      /* 0 = KEY-based */
    uint32_t  mods;
    TtyAction act;
    int       arg;     /* BrdEditMove / BrdEditCmd value */
} TtyBind;

/* mcedit parity: the editor leaves on a double Esc, so a stray press
 * does not throw the session away. */
#define TTY_ESC_QUIT_US 1500000ull

static const TtyBind k_binds[] = {
    /* movement (extend via the shift-blind pass) */
    { BRD_TTY_KEY_LEFT,   0, 0,                TTY_ACT_MOVE, BRD_EDIT_MOVE_CHAR_LEFT },
    { BRD_TTY_KEY_RIGHT,  0, 0,                TTY_ACT_MOVE, BRD_EDIT_MOVE_CHAR_RIGHT },
    { BRD_TTY_KEY_UP,     0, 0,                TTY_ACT_MOVE, BRD_EDIT_MOVE_LINE_UP },
    { BRD_TTY_KEY_DOWN,   0, 0,                TTY_ACT_MOVE, BRD_EDIT_MOVE_LINE_DOWN },
    { BRD_TTY_KEY_LEFT,   0, BRD_TTY_MOD_CTRL, TTY_ACT_MOVE, BRD_EDIT_MOVE_WORD_LEFT },
    { BRD_TTY_KEY_RIGHT,  0, BRD_TTY_MOD_CTRL, TTY_ACT_MOVE, BRD_EDIT_MOVE_WORD_RIGHT },
    { BRD_TTY_KEY_HOME,   0, 0,                TTY_ACT_MOVE, BRD_EDIT_MOVE_LINE_START },
    { BRD_TTY_KEY_END,    0, 0,                TTY_ACT_MOVE, BRD_EDIT_MOVE_LINE_END },
    { BRD_TTY_KEY_HOME,   0, BRD_TTY_MOD_CTRL, TTY_ACT_MOVE, BRD_EDIT_MOVE_DOC_START },
    { BRD_TTY_KEY_END,    0, BRD_TTY_MOD_CTRL, TTY_ACT_MOVE, BRD_EDIT_MOVE_DOC_END },
    { BRD_TTY_KEY_PAGE_UP,   0, 0,             TTY_ACT_MOVE, BRD_EDIT_MOVE_PAGE_UP },
    { BRD_TTY_KEY_PAGE_DOWN, 0, 0,             TTY_ACT_MOVE, BRD_EDIT_MOVE_PAGE_DOWN },
    { BRD_TTY_KEY_PAGE_UP,   0, BRD_TTY_MOD_CTRL, TTY_ACT_MOVE, BRD_EDIT_MOVE_SCREEN_TOP },
    { BRD_TTY_KEY_PAGE_DOWN, 0, BRD_TTY_MOD_CTRL, TTY_ACT_MOVE, BRD_EDIT_MOVE_SCREEN_BOTTOM },
    { BRD_TTY_KEY_LEFT,   0, BRD_TTY_MOD_ALT | BRD_TTY_MOD_SHIFT, TTY_ACT_MOVE, BRD_EDIT_MOVE_BLOCK_CHAR_LEFT },
    { BRD_TTY_KEY_RIGHT,  0, BRD_TTY_MOD_ALT | BRD_TTY_MOD_SHIFT, TTY_ACT_MOVE, BRD_EDIT_MOVE_BLOCK_CHAR_RIGHT },
    { BRD_TTY_KEY_UP,     0, BRD_TTY_MOD_ALT | BRD_TTY_MOD_SHIFT, TTY_ACT_MOVE, BRD_EDIT_MOVE_BLOCK_LINE_UP },
    { BRD_TTY_KEY_DOWN,   0, BRD_TTY_MOD_ALT | BRD_TTY_MOD_SHIFT, TTY_ACT_MOVE, BRD_EDIT_MOVE_BLOCK_LINE_DOWN },
    /* scroll (caret untouched) */
    { BRD_TTY_KEY_LEFT,   0, BRD_TTY_MOD_ALT,  TTY_ACT_CMD, BRD_EDIT_CMD_SCROLL_CHAR_LEFT },
    { BRD_TTY_KEY_RIGHT,  0, BRD_TTY_MOD_ALT,  TTY_ACT_CMD, BRD_EDIT_CMD_SCROLL_CHAR_RIGHT },
    { BRD_TTY_KEY_UP,     0, BRD_TTY_MOD_ALT,  TTY_ACT_CMD, BRD_EDIT_CMD_SCROLL_LINE_UP },
    { BRD_TTY_KEY_DOWN,   0, BRD_TTY_MOD_ALT,  TTY_ACT_CMD, BRD_EDIT_CMD_SCROLL_LINE_DOWN },
    { BRD_TTY_KEY_UP,     0, BRD_TTY_MOD_CTRL, TTY_ACT_CMD, BRD_EDIT_CMD_SCROLL_LINE_UP },
    { BRD_TTY_KEY_DOWN,   0, BRD_TTY_MOD_CTRL, TTY_ACT_CMD, BRD_EDIT_CMD_SCROLL_LINE_DOWN },
    { BRD_TTY_KEY_PAGE_UP,   0, BRD_TTY_MOD_ALT, TTY_ACT_CMD, BRD_EDIT_CMD_SCROLL_PAGE_UP },
    { BRD_TTY_KEY_PAGE_DOWN, 0, BRD_TTY_MOD_ALT, TTY_ACT_CMD, BRD_EDIT_CMD_SCROLL_PAGE_DOWN },
    /* selection */
    { 0, 'a', BRD_TTY_MOD_CTRL, TTY_ACT_MOVE, BRD_EDIT_MOVE_SELECT_ALL },
    { 0, 't', BRD_TTY_MOD_CTRL, TTY_ACT_MARK, 0 },
    /* diagnostics */
    { BRD_TTY_KEY_F8, 0, 0,                    TTY_ACT_CMD, BRD_EDIT_CMD_NEXT_ERROR },
    { BRD_TTY_KEY_F8, 0, BRD_TTY_MOD_SHIFT,    TTY_ACT_CMD, BRD_EDIT_CMD_PREV_ERROR },
    /* editing */
    { BRD_TTY_KEY_BACKSPACE, 0, 0,             TTY_ACT_CMD, BRD_EDIT_CMD_DELETE_BACK },
    { BRD_TTY_KEY_BACKSPACE, 0, BRD_TTY_MOD_CTRL, TTY_ACT_CMD, BRD_EDIT_CMD_DELETE_WORD_BACK },
    { BRD_TTY_KEY_BACKSPACE, 0, BRD_TTY_MOD_ALT, TTY_ACT_CMD, BRD_EDIT_CMD_UNDO },
    { 0, 0x7f, BRD_TTY_MOD_ALT,                TTY_ACT_CMD, BRD_EDIT_CMD_UNDO },
    { BRD_TTY_KEY_BACKSPACE, 0, BRD_TTY_MOD_ALT | BRD_TTY_MOD_SHIFT, TTY_ACT_CMD, BRD_EDIT_CMD_REDO },
    { 0, 0x7f, BRD_TTY_MOD_ALT | BRD_TTY_MOD_SHIFT, TTY_ACT_CMD, BRD_EDIT_CMD_REDO },
    { BRD_TTY_KEY_DELETE,    0, 0,             TTY_ACT_CMD, BRD_EDIT_CMD_DELETE_FWD },
    { BRD_TTY_KEY_DELETE,    0, BRD_TTY_MOD_CTRL, TTY_ACT_CMD, BRD_EDIT_CMD_DELETE_WORD_FWD },
    { BRD_TTY_KEY_ENTER,     0, BRD_TTY_MOD_ALT, TTY_ACT_SETTINGS, 0 },
    { 0, 13, BRD_TTY_MOD_ALT,                  TTY_ACT_SETTINGS, 0 },
    { BRD_TTY_KEY_ENTER,     0, 0,             TTY_ACT_TEXT, 0 },
    { BRD_TTY_KEY_TAB,       0, 0,             TTY_ACT_TAB, 0 },
    { BRD_TTY_KEY_INSERT,    0, 0,             TTY_ACT_CMD, BRD_EDIT_CMD_TOGGLE_OVERWRITE },
    { BRD_TTY_KEY_INSERT,    0, BRD_TTY_MOD_SHIFT, TTY_ACT_PASTE, 0 },
    { BRD_TTY_KEY_INSERT,    0, BRD_TTY_MOD_CTRL,  TTY_ACT_COPY, 0 },
    { BRD_TTY_KEY_DELETE,    0, BRD_TTY_MOD_SHIFT, TTY_ACT_CUT, 0 },
    /* clipboard */
    { 0, 'c', BRD_TTY_MOD_CTRL,                TTY_ACT_COPY, 0 },
    { 0, 'x', BRD_TTY_MOD_CTRL,                TTY_ACT_CUT, 0 },
    { 0, 'v', BRD_TTY_MOD_CTRL,                TTY_ACT_PASTE, 0 },
    { 0, 'v', BRD_TTY_MOD_CTRL | BRD_TTY_MOD_SHIFT, TTY_ACT_PASTE_PLAIN, 0 },
    /* undo */
    { 0, 'z', BRD_TTY_MOD_CTRL,                TTY_ACT_CMD, BRD_EDIT_CMD_UNDO },
    { 0, 'z', BRD_TTY_MOD_CTRL | BRD_TTY_MOD_SHIFT, TTY_ACT_CMD, BRD_EDIT_CMD_REDO },
    { 0, 'y', BRD_TTY_MOD_CTRL,                TTY_ACT_CMD, BRD_EDIT_CMD_DELETE_LINE },
    /* app */
    { 0, 's', BRD_TTY_MOD_CTRL,                TTY_ACT_SAVE, 0 },
    { 0, 'q', BRD_TTY_MOD_CTRL,                TTY_ACT_QUIT, 0 },
    { 0, '8', BRD_TTY_MOD_CTRL,                TTY_ACT_INVIS, 0 },
    { 0, '8', BRD_TTY_MOD_ALT,                 TTY_ACT_INVIS, 0 },
    { 0, 'z', BRD_TTY_MOD_ALT,                 TTY_ACT_WRAP, 0 },
    /* menu */
    { BRD_TTY_KEY_F9,  0, 0, TTY_ACT_MENU, 0 },
    { BRD_TTY_KEY_F10, 0, 0, TTY_ACT_MENU, 0 },
    { 0, 'f', BRD_TTY_MOD_ALT,                 TTY_ACT_MENU, 0 },
    /* file */
    { 0, 'o', BRD_TTY_MOD_CTRL,                TTY_ACT_OPEN, 0 },
    /* view */
    { 0, '_', BRD_TTY_MOD_CTRL,                TTY_ACT_SPLIT, 0 },
    { BRD_TTY_KEY_F6, 0, 0,                    TTY_ACT_FOCUS, 0 },
    { 0, 'w', BRD_TTY_MOD_CTRL,                TTY_ACT_FOCUS, 0 },
    /* search */
    { 0, 'f', BRD_TTY_MOD_CTRL,                TTY_ACT_FIND, 0 },
    { 0, 'g', BRD_TTY_MOD_CTRL,                TTY_ACT_GOTO, 0 },
    { BRD_TTY_KEY_F3, 0, 0,                    TTY_ACT_FIND_NEXT, 0 },
    { BRD_TTY_KEY_F3, 0, BRD_TTY_MOD_SHIFT,    TTY_ACT_FIND_PREV, 0 },
    /* F3/F6 are not deliverable on every Mac terminal: key aliases */
    { 0, 'n', BRD_TTY_MOD_CTRL,                TTY_ACT_FIND_NEXT, 0 },
    { 0, 'p', BRD_TTY_MOD_CTRL,                TTY_ACT_FIND_PREV, 0 },
    { 0, 'r', BRD_TTY_MOD_CTRL,                TTY_ACT_REPLACE, 0 },
};

uint32_t tty_ev_first_cp(const BrdTtyEvent *ev)
{
    const uint8_t *p = ev->utf8_len ? ev->utf8 : ev->bytes;
    uint32_t n = ev->utf8_len ? ev->utf8_len : ev->len;
    if (!p || !n) return 0;
    uint8_t c = p[0];
    if (c < 0x80) return c;
    uint32_t need, v, min;
    if (c >= 0xC2 && c <= 0xDF) {
        need = 1;
        v = c & 0x1Fu;
        min = 0x80u;
    } else if (c >= 0xE0 && c <= 0xEF) {
        need = 2;
        v = c & 0x0Fu;
        min = 0x800u;
    } else if (c >= 0xF0 && c <= 0xF4) {
        need = 3;
        v = c & 0x07u;
        min = 0x10000u;
    } else {
        return 0;
    }
    if (n < need + 1) return 0;
    for (uint32_t k = 1; k <= need; k++) {
        uint8_t b = p[k];
        if ((b & 0xC0u) != 0x80u) return 0;
        v = (v << 6) | (uint32_t)(b & 0x3Fu);
    }
    if (v < min || v > 0x10FFFFu || (v >= 0xD800u && v <= 0xDFFFu))
        return 0;
    return v;
}

uint32_t tty_ev_text_cp(const BrdTtyEvent *ev)
{
    if (!ev || ev->kind != BRD_TTY_EV_TEXT || ev->mods) return 0;
    return tty_ev_first_cp(ev);
}

uint8_t tty_ev_text_byte(const BrdTtyEvent *ev)
{
    if (!ev || ev->kind != BRD_TTY_EV_TEXT || ev->mods) return 0;
    const uint8_t *p = ev->utf8_len ? ev->utf8 : ev->bytes;
    uint32_t n = ev->utf8_len ? ev->utf8_len : ev->len;
    return p && n == 1 ? p[0] : 0;
}

uint32_t tty_key_qwerty_letter(uint32_t cp)
{
    static const struct { uint32_t ru, en; } pairs[] = {
        { 0x0439, 'q' }, { 0x0446, 'w' }, { 0x0443, 'e' }, { 0x043A, 'r' },
        { 0x0435, 't' }, { 0x043D, 'y' }, { 0x0433, 'u' }, { 0x0448, 'i' },
        { 0x0449, 'o' }, { 0x0437, 'p' }, { 0x0444, 'a' }, { 0x044B, 's' },
        { 0x0432, 'd' }, { 0x0430, 'f' }, { 0x043F, 'g' }, { 0x0440, 'h' },
        { 0x043E, 'j' }, { 0x043B, 'k' }, { 0x0434, 'l' }, { 0x044F, 'z' },
        { 0x0447, 'x' }, { 0x0441, 'c' }, { 0x043C, 'v' }, { 0x0438, 'b' },
        { 0x0442, 'n' }, { 0x044C, 'm' }, { 0x0451, '`' },
    };
    if (cp == 0x0401) return '`';             /* CYRILLIC LETTER YO */
    bool upper = false;
    uint32_t lower = cp;
    if (cp >= 0x0410 && cp <= 0x042F) {
        lower = cp + 0x20;
        upper = true;
    }
    for (size_t i = 0; i < sizeof pairs / sizeof pairs[0]; i++)
        if (pairs[i].ru == lower)
            return upper ? pairs[i].en - 0x20 : pairs[i].en;
    return cp;
}

static const TtyBind *bind_match(BrdTtyKey key, uint32_t cp, uint32_t mods,
                                 bool blind_shift)
{
    if (blind_shift) mods &= ~BRD_TTY_MOD_SHIFT;
    for (size_t i = 0; i < sizeof k_binds / sizeof k_binds[0]; i++) {
        const TtyBind *b = &k_binds[i];
        if (b->key != key) continue;
        if (key == BRD_TTY_KEY_NONE) {
            /* Ctrl lowercases letters, but ^_ arrives as '_' raw */
            uint32_t want = mods & BRD_TTY_MOD_CTRL ? cp | 0x20u : cp;
            if (b->cp != want && b->cp != cp) continue;
        }
        if (b->mods != mods) continue;
        return b;
    }
    return NULL;
}

/* ── actions ────────────────────────────────────────────────────────── */

/* The document accepts paste only in the editing mode; the prompt owns
 * bracketed paste itself, the other overlays swallow it. */
static bool paste_allowed(const BrdTtyApp *a)
{
    return a->mode == TTY_MODE_NONE || a->mode == TTY_MODE_PROMPT;
}

void tty_keys_paste_via_exec(BrdTtyApp *a, bool plain)
{
    if (!paste_allowed(a)) return;
    uint8_t *bytes = NULL;
    size_t len = 0;
    if (!tty_clip_exec_read(&bytes, &len)) {
        tty_app_msg(a, "clipboard is unavailable");
        return;
    }
    if (len > UINT32_MAX) {
        tty_app_msg(a, "paste: too large");
        free(bytes);
        return;
    }
    if (a->mode == TTY_MODE_PROMPT) {
        tty_minibuf_paste(a, bytes, (uint32_t)len);
    } else {
        uint64_t mark = brd_oom_mark();
        brd_edit_paste_bytes(&a->edit[a->pane], bytes, (uint32_t)len,
                             false, plain, a->now_us,
                             &a->vp_reveal[a->pane]);
        tty_app_note_edit_failure(a, mark);
    }
    tty_clip_set(&a->clip, bytes, (uint32_t)len, false);
    free(bytes);
}

/* Paste with an empty store: query the terminal (OSC 52) and wait, or
 * go straight to the exec tools when the terminal never answers. */
static void start_paste(BrdTtyApp *a, bool plain)
{
    if (!paste_allowed(a)) return;
    if (a->clip.has) {
        uint64_t mark = brd_oom_mark();
        brd_edit_paste(&a->edit[a->pane], plain, a->now_us,
                       &a->vp_reveal[a->pane]);
        tty_app_note_edit_failure(a, mark);
        return;
    }
    if (a->osc52_blocked) {
        tty_keys_paste_via_exec(a, plain);
        return;
    }
    size_t qlen = 0;
    uint8_t *q = tty_clip_osc52_encode(NULL, 0, 'c', true, &qlen);
    if (!q) return;
    a->ops.write_out(a->ops.ud, q, (int)qlen);
    free(q);
    a->paste_pending    = true;
    a->paste_plain      = plain;
    a->paste_deadline_us = a->now_us + 300000;   /* 300 ms */
    a->paste_target_mode = a->mode;
    a->paste_target_pane = a->pane;
    a->paste_target_gen = a->mb_gen;
    a->paste_target_doc_id = a->sess.doc ? a->sess.doc->doc_id : 0;
}

void tty_keys_paste_flow(BrdTtyApp *a, bool plain)
{
    if (a->mode == TTY_MODE_PROMPT) {
        if (a->clip.has) {
            tty_minibuf_paste(a, a->clip.bytes, a->clip.len);
            a->needs_paint = true;
            return;
        }
        start_paste(a, plain);   /* the answer routes into the prompt */
        return;
    }
    start_paste(a, plain);
}

static bool any_selection(const BrdEditState *st)
{
    return st->view.has_selection
        && (st->view.sel_mode == BRD_SEL_STREAM
            || st->view.sel_mode == BRD_SEL_BLOCK);
}

/* The new pane opens with the active view: the core copy carries
 * caret, scroll, selection and anchors; wrap mode is set first
 * because the core keeps the destination's display flags. */
static void pane_view_copy(BrdTtyApp *a, int from, int to)
{
    BrdEditState *src = &a->edit[from];
    BrdEditState *dst = &a->edit[to];
    brd_edit_set_wrap(dst, src->view.wrap, &a->vp[to]);
    brd_edit_copy_view_from(dst, src, &a->vp_reveal[to]);
    dst->view.show_invisibles = src->view.show_invisibles;
    dst->view.show_crosshair  = src->view.show_crosshair;
    dst->view.overwrite       = src->view.overwrite;
    dst->view.vspace          = src->view.vspace;
}

/* Split parity (docs/keys.md): enabling gives the new pane the active
 * view and the focus; disabling hands the lower pane's view back to the
 * remaining one. */
static void split_toggle(BrdTtyApp *a)
{
    if (!a->split) {
        int from = a->pane;
        int to = from ^ 1;
        brd_edit_set_wrap(&a->edit[to], a->edit[from].view.wrap, &a->vp[to]);
        a->split = true;
        tty_app_focus_pane(a, to);
        tty_app_on_resize(a);
        pane_view_copy(a, from, to);
    } else if (a->pane == 1) {
        brd_edit_set_wrap(&a->edit[0], a->edit[1].view.wrap, &a->vp[0]);
        a->split = false;
        tty_app_focus_pane(a, 0);
        tty_app_on_resize(a);
        pane_view_copy(a, 1, 0);
    } else {
        a->split = false;
        tty_app_focus_pane(a, 0);
        tty_app_on_resize(a);
    }
    a->needs_paint = true;
}

/* The Print to PDF prefill: the document path with a .pdf extension,
 * Untitled.pdf for a fresh buffer. */
static void print_pdf_default(BrdTtyApp *a, char *out, size_t cap)
{
    if (!a->sess.has_path || !a->sess.path[0]) {
        snprintf(out, cap, "Untitled.pdf");
        return;
    }
    const char *path = a->sess.path;
    const char *slash = strrchr(path, '/');
    const char *dot = strrchr(slash ? slash + 1 : path, '.');
    if (!dot)
        dot = path + strlen(path);
    size_t stem = (size_t)(dot - path);
    if (stem + 5 > cap)
        stem = cap - 5;
    memcpy(out, path, stem);
    memcpy(out + stem, ".pdf", 5);
}

static void request_quit(BrdTtyApp *a);

void tty_keys_exec_action(BrdTtyApp *a, TtyAction act, int arg, bool extend)
{
    BrdEditState *st = &a->edit[a->pane];
    if (act != TTY_ACT_MOVE && act != TTY_ACT_MARK) a->mark_latch = false;
    switch (act) {
    case TTY_ACT_MOVE:
        if (arg == BRD_EDIT_MOVE_SELECT_ALL) a->mark_latch = false;
        brd_edit_move(st, (BrdEditMove)arg, extend || a->mark_latch, a->now_us,
                      &a->vp_reveal[a->pane]);
        return;
    case TTY_ACT_MARK:
        a->mark_latch = !a->mark_latch;
        a->needs_paint = true;
        return;
    case TTY_ACT_CMD: {
        uint64_t mark = brd_oom_mark();
        brd_edit_cmd(st, (BrdEditCmd)arg, a->now_us,
                     &a->vp_reveal[a->pane]);
        tty_app_note_edit_failure(a, mark);
        return;
    }
    case TTY_ACT_TEXT: {
        uint64_t mark = brd_oom_mark();
        brd_edit_text(st, (const uint8_t *)"\r", 1, a->now_us,
                      &a->vp_reveal[a->pane]);
        tty_app_note_edit_failure(a, mark);
        return;
    }
    case TTY_ACT_TAB: {
        uint64_t mark = brd_oom_mark();
        brd_edit_tab(st, extend, a->now_us, &a->vp_reveal[a->pane]);
        tty_app_note_edit_failure(a, mark);
        return;
    }
    case TTY_ACT_COPY: {
        bool had = st->view.has_selection;
        bool ok = brd_edit_copy(st, NULL, NULL, NULL);
        if (had && ok) tty_app_clip_publish(a, false);
        else if (had) tty_app_notice(a, "clipboard: out of memory");
        return;
    }
    case TTY_ACT_CUT: {
        bool had = st->view.has_selection;
        uint64_t mark = brd_oom_mark();
        bool ok = brd_edit_cut(st, a->now_us, &a->vp_reveal[a->pane]);
        tty_app_note_edit_failure(a, mark);
        if (had) {
            if (ok) tty_app_clip_publish(a, true);
            else tty_app_notice(a, "clipboard: out of memory");
        }
        return;
    }
    case TTY_ACT_PASTE:
        tty_keys_paste_flow(a, false);
        return;
    case TTY_ACT_PASTE_PLAIN:
        tty_keys_paste_flow(a, true);
        return;
    case TTY_ACT_SAVE:
        tty_session_save_flow(a);
        return;
    case TTY_ACT_QUIT:
        request_quit(a);
        return;
    case TTY_ACT_WRAP:
        tty_settings_toggle_wrap(a);
        return;
    case TTY_ACT_INVIS:
        tty_settings_toggle_invis(a);
        return;
    case TTY_ACT_MENU:
        tty_menu_toggle(a);
        return;
    case TTY_ACT_ABOUT:
        tty_about_begin(a);
        return;
    case TTY_ACT_OPEN:
        tty_minibuf_open_flow(a);
        return;
    case TTY_ACT_NEW:
        if (tty_session_dirty(a)) {
            a->confirm_goal = TTY_CONFIRM_NEW;
            a->mode = TTY_MODE_CONFIRM;
            a->needs_paint = true;
            return;
        }
        tty_session_install_new(a);
        return;
    case TTY_ACT_MRU_CLEAR:
        tty_session_clear_mru(a);
        tty_app_msg(a, "recent list cleared");
        return;
    case TTY_ACT_RECOVERY:
        if (tty_session_dirty(a)) {
            a->confirm_goal = TTY_CONFIRM_RECOVERY_OPEN;
            a->mode = TTY_MODE_CONFIRM;
            a->needs_paint = true;
            return;
        }
        tty_recovery_list_begin(a, false);
        return;
    case TTY_ACT_OPEN_RECENT: {
        if (arg < 0 || (size_t)arg >= a->mru.count) return;
        /* the MRU array is reordered by the open itself (and by a Save As
         * through the dirty confirm): capture the path and encoding now,
         * not an index */
        int enc = a->mru.items[arg].encoding;
        if (enc != BRD_ENC_AUTO && !brd_enc_is_valid(enc))
            enc = BRD_ENC_AUTO;
        snprintf(a->pending_open_path, sizeof a->pending_open_path, "%s",
                 a->mru.items[arg].path);
        a->pending_open_enc = enc;
        char path[sizeof a->sess.path];
        snprintf(path, sizeof path, "%s", a->pending_open_path);
        if (tty_session_dirty(a)) {
            a->confirm_goal = TTY_CONFIRM_OPEN_RECENT;
            a->mode = TTY_MODE_CONFIRM;
            a->needs_paint = true;
            return;
        }
        a->pending_open_path[0] = 0;
        tty_recovery_open_request(a, path, enc);
        return;
    }
    case TTY_ACT_SAVE_AS:
        tty_minibuf_begin(a, TTY_MB_SAVE_AS,
                          a->sess.has_path ? a->sess.path : "");
        return;
    case TTY_ACT_RELOAD:
        if (!a->sess.has_path) {
            tty_app_msg(a, "reload: no file name");
            return;
        }
        if (tty_session_dirty(a)) {
            a->confirm_goal = TTY_CONFIRM_RELOAD;
            a->pending_reload_enc = (int)a->sess.encoding;
            a->mode = TTY_MODE_CONFIRM;
            a->needs_paint = true;
            return;
        }
        (void)tty_session_reload(a);
        return;
    case TTY_ACT_RELOAD_AS: {
        if (!a->sess.has_path) {
            tty_app_msg(a, "reload: no file name");
            return;
        }
        int enc = arg;
        if (enc != BRD_ENC_AUTO && !brd_enc_is_valid(enc)) return;
        if (tty_session_dirty(a)) {
            a->confirm_goal = TTY_CONFIRM_RELOAD;
            a->pending_reload_enc = enc;
            a->mode = TTY_MODE_CONFIRM;
            a->needs_paint = true;
            return;
        }
        (void)tty_session_reload_as(a, enc);
        return;
    }
    case TTY_ACT_GOTO:
    case TTY_ACT_FIND:
    case TTY_ACT_FIND_NEXT:
    case TTY_ACT_FIND_PREV:
    case TTY_ACT_REPLACE:
        /* win parity: the search commands are off on an empty document */
        if (!brd_doc_has_text(a->sess.doc)) {
            tty_app_msg(a, "document is empty");
            return;
        }
        if (act == TTY_ACT_GOTO) {
            tty_minibuf_begin(a, TTY_MB_GOTO, "");
            return;
        }
        if (act == TTY_ACT_REPLACE) {
            tty_minibuf_search_begin(a, TTY_MB_REPLACE);
            return;
        }
        if (act == TTY_ACT_FIND || !a->find_len) {
            tty_minibuf_search_begin(a, TTY_MB_FIND);
            return;
        }
        tty_minibuf_find_again(a, act == TTY_ACT_FIND_PREV);
        return;
    case TTY_ACT_GUTTER:
        tty_settings_toggle_gutter(a);
        return;
    case TTY_ACT_SPLIT:
        split_toggle(a);
        return;
    case TTY_ACT_SETTINGS:
        tty_settings_begin(a);
        return;
    case TTY_ACT_PRINT: {
        if (!brd_doc_has_text(a->sess.doc)) {
            tty_app_msg(a, "document is empty");
            return;
        }
        char dflt[128] = { 0 };
        (void)tty_print_default_printer(dflt, sizeof dflt);
        tty_minibuf_begin(a, TTY_MB_PRINT, dflt);
        return;
    }
    case TTY_ACT_PRINT_PDF: {
        if (!brd_doc_has_text(a->sess.doc)) {
            tty_app_msg(a, "document is empty");
            return;
        }
        char path[4096];
        print_pdf_default(a, path, sizeof path);
        tty_minibuf_begin(a, TTY_MB_PRINT_FILE, path);
        return;
    }
    case TTY_ACT_SYNTAX:
        tty_session_set_language(a, arg);
        return;
    case TTY_ACT_FOCUS:
        if (!a->split) {
            split_toggle(a);
        } else {
            tty_app_focus_pane(a, a->pane ^ 1);
        }
        return;
    case TTY_ACT_NONE:
    default:
        return;
    }
}

/* ── modal modes ────────────────────────────────────────────────────── */

static void request_quit(BrdTtyApp *a)
{
    if (a->cut_lost) {
        a->confirm_goal = TTY_CONFIRM_CUT_UNPUBLISHED;
        a->mode = TTY_MODE_CONFIRM;
        a->needs_paint = true;
        return;
    }
    if (tty_session_dirty(a)) {
        a->confirm_goal = TTY_CONFIRM_QUIT;
        a->mode = TTY_MODE_CONFIRM;
        a->needs_paint = true;
        return;
    }
    a->quit = true;
}

void tty_keys_confirm_resume(BrdTtyApp *a)
{
    switch (a->confirm_goal) {
    case TTY_CONFIRM_OPEN:
        tty_minibuf_begin(a, TTY_MB_OPEN, "");
        break;
    case TTY_CONFIRM_OPEN_RECENT:
        if (a->pending_open_path[0]) {
            char path[sizeof a->sess.path];
            snprintf(path, sizeof path, "%s", a->pending_open_path);
            int enc = a->pending_open_enc;
            a->pending_open_path[0] = 0;
            tty_recovery_open_request(a, path, enc);
        }
        break;
    case TTY_CONFIRM_QUIT:
        tty_recovery_drop(a);
        a->quit = true;
        break;
    case TTY_CONFIRM_RECOVERY_OPEN:
        tty_recovery_list_begin(a, false);
        break;
    default:
        break;
    }
}

static void confirm_target_clear(BrdTtyApp *a)
{
    a->confirm_target = false;
    a->confirm_path_is_pdf = false;
    a->confirm_target_resume = false;
    a->confirm_path[0] = 0;
    tty_session_resume_clear(a);
}

static void confirm_answer(BrdTtyApp *a, char ch)
{
    if (a->confirm_target) {
        if (ch == 'y' || ch == 'Y') {
            a->mode = TTY_MODE_NONE;
            tty_minibuf_confirm_apply(a);
        } else if (ch == 'n' || ch == 'N') {
            confirm_target_clear(a);
            a->mode = TTY_MODE_PROMPT;
            a->needs_paint = true;
        }
        return;
    }
    if (a->confirm_goal == TTY_CONFIRM_NEW) {
        a->mode = TTY_MODE_NONE;
        if (ch == 'y' || ch == 'Y') tty_session_install_new(a);
        return;
    }
    if (a->confirm_goal == TTY_CONFIRM_CUT_UNPUBLISHED) {
        if (ch == 'y' || ch == 'Y') {
            a->mode = TTY_MODE_NONE;
            if (tty_session_dirty(a)) {
                a->confirm_goal = TTY_CONFIRM_QUIT;
                a->mode = TTY_MODE_CONFIRM;
                a->needs_paint = true;
            } else {
                a->quit = true;
            }
        } else if (ch == 'n' || ch == 'N') {
            a->mode = TTY_MODE_NONE;
        }
        return;
    }
    /* the save-conflict and reload dialogs answer their own questions */
    if (a->confirm_goal == TTY_CONFIRM_OVERWRITE) {
        bool had_goal = a->has_save_resume_goal;
        TtyConfirmGoal goal = a->save_resume_goal;
        if (ch == 'y' || ch == 'Y') {
            a->mode = TTY_MODE_NONE;
            TtySaveResult r = tty_session_save(a);
            if (r == TTY_SAVE_OK) {
                if (had_goal) {
                    a->confirm_goal = goal;
                    tty_session_resume_clear(a);
                    tty_keys_confirm_resume(a);
                } else {
                    tty_session_resume_clear(a);
                }
            } else if (r == TTY_SAVE_NEED_ELEVATE) {
                if (had_goal) {
                    a->confirm_goal = goal;
                    tty_session_resume_clear(a);
                    tty_session_elevate_enter(a, true, false);
                } else {
                    tty_session_resume_clear(a);
                    tty_session_elevate_enter(a, false, false);
                }
            } else {
                if (had_goal) a->confirm_goal = goal;
                tty_session_resume_clear(a);
            }
        } else if (ch == 'n' || ch == 'N') {
            a->mode = TTY_MODE_NONE;
            if (had_goal) {
                a->confirm_goal = goal;
                tty_session_resume_clear(a);
            } else {
                tty_session_resume_clear(a);
                (void)tty_session_reload(a);
            }
        }
        return;
    }
    if (a->confirm_goal == TTY_CONFIRM_REPLACE_ALL) {
        if (ch == 'y' || ch == 'Y') {
            a->mode = TTY_MODE_PROMPT;
            tty_minibuf_replace_all_run(a);
        } else if (ch == 'n' || ch == 'N') {
            a->mode = TTY_MODE_PROMPT;
            a->needs_paint = true;
        }
        return;
    }
    if (a->confirm_goal == TTY_CONFIRM_RELOAD) {
        if (ch == 'y' || ch == 'Y') {
            a->mode = TTY_MODE_NONE;
            (void)tty_session_reload_as(a, a->pending_reload_enc);
        } else if (ch == 'n' || ch == 'N') {
            a->mode = TTY_MODE_NONE;
        }
        return;
    }
    if (a->confirm_goal == TTY_CONFIRM_RECOVERY_DELETE) {
        if (ch == 'y' || ch == 'Y') {
            tty_recovery_list_delete_apply(a);
        } else if (ch == 'n' || ch == 'N') {
            a->mode = TTY_MODE_REC_LIST;
            a->needs_paint = true;
        }
        return;
    }
    if (ch == 'y' || ch == 'Y') {
        if (!a->sess.has_path) {
            /* win opens Save As from the same prompt; the goal is
             * resumed by the prompt after a successful save */
            a->confirm_save_as = true;
            tty_minibuf_begin(a, TTY_MB_SAVE_AS, "");
            return;
        }
        a->save_resume_goal = a->confirm_goal;
        a->has_save_resume_goal = true;
        a->save_resume_keep_confirm = true;
        tty_session_save_flow(a);
        return;
    }
    if (ch == 'n' || ch == 'N') {
        a->mode = TTY_MODE_NONE;
        tty_session_resume_clear(a);
        tty_keys_confirm_resume(a);
    }
}

static void handle_confirm(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    if (a->confirm_goal == TTY_CONFIRM_ELEVATE) {
        if (ev->kind == BRD_TTY_EV_KEY) {
            if (ev->key == BRD_TTY_KEY_ESC || ev->key == BRD_TTY_KEY_ENTER)
                tty_session_elevate_answer(a, false);
            return;
        }
        if (ev->kind != BRD_TTY_EV_TEXT) return;
        uint32_t cp = tty_ev_text_cp(ev);
        if (cp == 'y' || cp == 'Y' || cp == 0x043D || cp == 0x041D)
            tty_session_elevate_answer(a, true);
        else if (cp == 'n' || cp == 'N' || cp == 0x0442 || cp == 0x0422)
            tty_session_elevate_answer(a, false);
        return;
    }
    if (ev->kind == BRD_TTY_EV_KEY) {
        if (ev->key == BRD_TTY_KEY_ESC) {
            if (a->confirm_goal == TTY_CONFIRM_REPLACE_ALL) {
                a->mode = TTY_MODE_PROMPT;
                a->needs_paint = true;
            } else if (a->confirm_goal == TTY_CONFIRM_RECOVERY_DELETE) {
                a->mode = TTY_MODE_REC_LIST;
                a->needs_paint = true;
            } else if (a->confirm_target) {
                confirm_target_clear(a);
                a->mode = TTY_MODE_PROMPT;
                a->needs_paint = true;
            } else if (a->confirm_goal == TTY_CONFIRM_OVERWRITE) {
                if (a->has_save_resume_goal) a->confirm_goal = a->save_resume_goal;
                tty_session_resume_clear(a);
                a->mode = TTY_MODE_NONE;
            } else {
                a->mode = TTY_MODE_NONE;
            }
            return;
        }
        if (ev->key == BRD_TTY_KEY_ENTER) confirm_answer(a, 'y');
        return;
    }
    if (ev->kind != BRD_TTY_EV_TEXT) return;
    uint32_t cp = tty_ev_text_cp(ev);
    char ch = 0;
    if (cp == 'y' || cp == 'Y' || cp == 0x043D || cp == 0x041D) ch = 'y';
    else if (cp == 'n' || cp == 'N' || cp == 0x0442 || cp == 0x0422) ch = 'n';
    if (ch) confirm_answer(a, ch);
}

static void handle_mode(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    switch (a->mode) {
    case TTY_MODE_CONFIRM:
        handle_confirm(a, ev);
        return;
    case TTY_MODE_MENU:
        tty_menu_key(a, ev);
        return;
    case TTY_MODE_PROMPT:
        tty_minibuf_key(a, ev);
        return;
    case TTY_MODE_SAVE_OPTS:
        tty_save_opts_key(a, ev);
        return;
    case TTY_MODE_SETTINGS:
        tty_settings_key(a, ev);
        return;
    case TTY_MODE_ABOUT:
        tty_about_key(a, ev);
        return;
    case TTY_MODE_REC_PROMPT:
        tty_recovery_prompt_key(a, ev);
        return;
    case TTY_MODE_REC_LIST:
        tty_recovery_list_key(a, ev);
        return;
    default:
        return;
    }
}

/* ── mouse (SGR 1006) ───────────────────────────────────────────────── */

/* Screen point -> core hit. The logical row and byte column are
 * authoritative; `cell` keeps the visual cell for the no-wrap vspace
 * path. False outside the pane's text area. */
static bool tty_mouse_hit(BrdTtyApp *a, int32_t row, int32_t col,
                          BrdEditHit *hit)
{
    BrdEditState *st = &a->edit[a->pane];
    BrdDoc *doc = st->view.doc;
    if (!doc) return false;
    if (row < 0 || row >= a->cur.rows || col < 0 || col >= a->cur.cols)
        return false;
    int32_t base = TTY_MENU_BAR_ROWS
                   + (a->split && a->pane == 1 ? a->vp[0].rows + 1 : 0);
    if (row < base || row >= base + a->vp[a->pane].rows) return false;
    int64_t vrow = (int64_t)st->view.v_scroll + row - base;
    int32_t colv = col - tty_render_gutter_width(a);
    if (colv < 0) return false;
    int32_t cell = colv + (int32_t)st->view.h_scroll;
    int line;
    uint32_t byte_col;
    int32_t hit_cell = -1;
    if (st->view.wrap) {
        int64_t last = (int64_t)brd_wrap_total_rows(st->view.wrap_state);
        if (vrow > last - 1) vrow = last - 1;
        BrdWrapRow wr;
        if (vrow < 0
            || !brd_wrap_visual_to_row(st->view.wrap_state, doc, vrow, &wr))
            return false;
        line = wr.line;
        uint32_t doc_cell = wr.start_cell + (uint32_t)cell;
        if (!brd_wrap_cell_col(st->view.wrap_state, doc, line, doc_cell,
                               &byte_col))
            byte_col = brd_grid_col_of_cell(doc, line, doc_cell);
    } else {
        if (vrow >= (int64_t)doc->line_count) vrow = doc->line_count - 1;
        if (vrow < 0) return false;
        line = (int)vrow;
        byte_col = brd_grid_col_of_cell(doc, line, (uint32_t)cell);
        hit_cell = cell;
    }
    hit->row = line;
    hit->col = (int32_t)byte_col;
    hit->cell = hit_cell;
    hit->affinity = BRD_WRAP_AFFINITY_START;
    return true;
}

/* Screen row → logical line of the active pane; -1 outside the text. */
static int mouse_row_line(BrdTtyApp *a, int32_t row)
{
    BrdEditState *st = &a->edit[a->pane];
    BrdDoc *doc = st->view.doc;
    if (!doc) return -1;
    int32_t base = TTY_MENU_BAR_ROWS
                   + (a->split && a->pane == 1 ? a->vp[0].rows + 1 : 0);
    if (row < base || row >= base + a->vp[a->pane].rows) return -1;
    int64_t vrow = (int64_t)st->view.v_scroll + row - base;
    if (st->view.wrap) {
        int64_t last = (int64_t)brd_wrap_total_rows(st->view.wrap_state);
        BrdWrapRow wr;
        if (vrow < 0 || vrow > last - 1
            || !brd_wrap_visual_to_row(st->view.wrap_state, doc, vrow, &wr))
            return -1;
        return wr.line;
    }
    if (vrow < 0 || vrow >= (int64_t)doc->line_count) return -1;
    return (int)vrow;
}

/* Whole logical lines [anchor_line, cur_line] as a stream selection; the
 * caret sits on the moving end (dragging up puts it at the line start). */
static void mouse_select_lines(BrdTtyApp *a, int anchor_line, int cur_line)
{
    BrdEditState *st = &a->edit[a->pane];
    BrdDoc *doc = st->view.doc;
    if (!doc) return;
    int lo = anchor_line < cur_line ? anchor_line : cur_line;
    int hi = anchor_line < cur_line ? cur_line : anchor_line;
    int32_t hi_len = (int32_t)brd_doc_line_len(doc, hi);
    int caret_row, caret_col, anchor_row, anchor_col;
    if (cur_line >= anchor_line) {
        caret_row = hi;  caret_col = hi_len;
        anchor_row = lo; anchor_col = 0;
    } else {
        caret_row = lo;  caret_col = 0;
        anchor_row = hi; anchor_col = hi_len;
    }
    brd_edit_set_caret(st, caret_row, caret_col, true);
    st->anchor_row = anchor_row;
    st->anchor_col = anchor_col;
    brd_view_set_stream(&st->view, anchor_row, anchor_col,
                        caret_row, caret_col);
    brd_edit_finish_caret(st, &a->vp_reveal[a->pane], a->now_us);
    a->needs_paint = true;
}

/* Left press: gutter → whole-line selection (and a line drag), text →
 * caret + the double/triple-click chain. */
static void mouse_press(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    if (a->msg[0] && ev->mouse_row == a->cur.rows - 1) {
        tty_app_msg_clear(a);
        return;
    }
    bool left = ev->mouse_btn == 0;
    bool chain = left && ev->mods == 0;
    if (chain) {
        bool same = a->click_count > 0 && a->now_us >= a->click_us
                 && a->now_us - a->click_us <= 400000
                 && a->click_row == ev->mouse_row
                 && (a->click_col > ev->mouse_col
                         ? a->click_col - ev->mouse_col
                         : ev->mouse_col - a->click_col) <= 1;
        a->click_count = same ? a->click_count + 1 : 1;
        a->click_us  = a->now_us;
        a->click_row = ev->mouse_row;
        a->click_col = ev->mouse_col;
    } else {
        a->click_count = 0;
    }

    if (ev->mouse_col < tty_render_gutter_width(a)) {
        a->click_count = 0;
        if (!left) return;
        int line = mouse_row_line(a, ev->mouse_row);
        if (line < 0) return;
        a->gutter_drag = true;
        a->gutter_line = line;
        mouse_select_lines(a, line, line);
        return;
    }

    BrdEditHit hit;
    if (!tty_mouse_hit(a, ev->mouse_row, ev->mouse_col, &hit)) return;
    BrdEditClick kind = BRD_EDIT_CLICK;
    if (ev->mods & BRD_TTY_MOD_SHIFT) {
        kind = BRD_EDIT_CLICK_EXTEND;
    } else if (a->click_count == 2) {
        kind = BRD_EDIT_CLICK_WORD;
    } else if (a->click_count >= 3) {
        kind = BRD_EDIT_CLICK_LINE;
        a->click_count = 0;
    }
    brd_edit_click(&a->edit[a->pane], kind, &hit, a->now_us,
                   &a->vp_reveal[a->pane]);
    a->needs_paint = true;
}

/* Pane whose text area holds the screen row; -1 for chrome rows. */
static int pane_at_row(const BrdTtyApp *a, int32_t row)
{
    if (row < 0 || row >= a->cur.rows) return -1;
    int32_t top = TTY_MENU_BAR_ROWS;
    if (row < top) return -1;
    if (!a->split) return row < top + a->vp[0].rows ? 0 : -1;
    int32_t sep = top + a->vp[0].rows;
    if (row < sep) return 0;
    if (row > sep && row < sep + 1 + a->vp[1].rows) return 1;
    return -1;
}

static void tty_keys_mouse(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    if (a->mode == TTY_MODE_SETTINGS) {
        if (ev->mouse_act == BRD_TTY_MOUSE_PRESS)
            tty_settings_click(a, ev->mouse_row, ev->mouse_col);
        return;
    }
    if (a->mode == TTY_MODE_SAVE_OPTS) {
        if (ev->mouse_act == BRD_TTY_MOUSE_PRESS)
            tty_save_opts_click(a, ev->mouse_row, ev->mouse_col);
        return;
    }
    if (a->mode == TTY_MODE_ABOUT) {
        if (ev->mouse_act == BRD_TTY_MOUSE_PRESS) tty_about_click(a);
        return;
    }
    if (a->mode == TTY_MODE_REC_PROMPT) {
        if (ev->mouse_act == BRD_TTY_MOUSE_PRESS)
            tty_recovery_prompt_click(a, ev->mouse_row, ev->mouse_col);
        return;
    }
    if (a->mode == TTY_MODE_REC_LIST) {
        if (ev->mouse_act == BRD_TTY_MOUSE_PRESS)
            tty_recovery_list_click(a, ev->mouse_row, ev->mouse_col);
        else if (ev->mouse_act == BRD_TTY_MOUSE_WHEEL_UP
                 || ev->mouse_act == BRD_TTY_MOUSE_WHEEL_DOWN) {
            int delta = ev->mouse_act == BRD_TTY_MOUSE_WHEEL_UP ? -3 : 3;
            a->rec_list.sel += delta;
            if (a->rec_list.sel < 0) a->rec_list.sel = 0;
            if (a->rec_list.sel >= a->rec_list.count)
                a->rec_list.sel = a->rec_list.count - 1;
            a->needs_paint = true;
        }
        return;
    }
    if (ev->mouse_act == BRD_TTY_MOUSE_PRESS
        && ev->mouse_row < TTY_MENU_BAR_ROWS
        && (a->mode == TTY_MODE_NONE || a->mode == TTY_MODE_MENU)) {
        tty_menu_click(a, ev->mouse_row, ev->mouse_col);
        return;
    }
    switch (a->mode) {
    case TTY_MODE_MENU:
        if (ev->mouse_act == BRD_TTY_MOUSE_PRESS)
            tty_menu_click(a, ev->mouse_row, ev->mouse_col);
        return;
    case TTY_MODE_PROMPT:
        if (ev->mouse_act == BRD_TTY_MOUSE_PRESS)
            tty_minibuf_click(a, ev->mouse_row, ev->mouse_col);
        return;
    case TTY_MODE_CONFIRM:
        return;
    default:
        break;
    }
    if (a->split && ev->mouse_act == BRD_TTY_MOUSE_PRESS) {
        /* only a press inside a pane's text area activates it: the
         * separator and the status row are inert */
        int pane = pane_at_row(a, ev->mouse_row);
        if (pane >= 0 && pane != a->pane)
            tty_app_focus_pane(a, pane);
    }
    switch (ev->mouse_act) {
    case BRD_TTY_MOUSE_WHEEL_UP:
    case BRD_TTY_MOUSE_WHEEL_DOWN: {
        /* the wheel scrolls the pane under the pointer (win parity),
         * without moving the focus; chrome rows ignore it */
        int pane = pane_at_row(a, ev->mouse_row);
        if (pane < 0) return;
        BrdEditCmd cmd = ev->mouse_act == BRD_TTY_MOUSE_WHEEL_UP
                             ? BRD_EDIT_CMD_SCROLL_LINE_UP
                             : BRD_EDIT_CMD_SCROLL_LINE_DOWN;
        for (int i = 0; i < 3; i++)
            brd_edit_cmd(&a->edit[pane], cmd, a->now_us,
                         &a->vp_reveal[pane]);
        return;
    }
    case BRD_TTY_MOUSE_PRESS:
        mouse_press(a, ev);
        return;
    case BRD_TTY_MOUSE_DRAG: {
        a->click_count = 0;
        if (a->gutter_drag) {
            int line = mouse_row_line(a, ev->mouse_row);
            if (line >= 0)
                mouse_select_lines(a, a->gutter_line, line);
        } else {
            BrdEditHit hit;
            if (tty_mouse_hit(a, ev->mouse_row, ev->mouse_col, &hit)) {
                BrdEditState *st = &a->edit[a->pane];
                if (brd_edit_drag_active(st)) {
                    brd_edit_drag_to(st, &hit, a->now_us,
                                     &a->vp_reveal[a->pane]);
                } else {
                    brd_edit_click(st, BRD_EDIT_CLICK_EXTEND, &hit,
                                   a->now_us, &a->vp_reveal[a->pane]);
                }
                a->needs_paint = true;
            }
        }
        return;
    }
    case BRD_TTY_MOUSE_RELEASE:
        a->gutter_drag = false;
        brd_edit_drag_end(&a->edit[a->pane]);
        return;
    default:
        return;
    }
}

/* ── event dispatch ─────────────────────────────────────────────────── */

static void event_text(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    uint32_t mods = ev->mods;
    uint32_t cp = tty_ev_first_cp(ev);
    if ((mods & BRD_TTY_MOD_CTRL) && cp >= 'A' && cp <= 'Z') cp |= 0x20u;
    if (mods & BRD_TTY_MOD_ALT) cp = tty_key_qwerty_letter(cp);

    if (a->mode != TTY_MODE_NONE) {
        handle_mode(a, ev);
        return;
    }

    const TtyBind *hit = bind_match(BRD_TTY_KEY_NONE, cp, mods, false);
    bool extend = false;
    if (!hit && mods & BRD_TTY_MOD_SHIFT) {
        hit = bind_match(BRD_TTY_KEY_NONE, cp, mods, true);
        extend = hit != NULL;
    }
    if (hit) {
        tty_keys_exec_action(a, hit->act, hit->arg, extend);
        return;
    }
    if (mods & (BRD_TTY_MOD_CTRL | BRD_TTY_MOD_ALT | BRD_TTY_MOD_META))
        return;
    if (!ev->utf8_len && !ev->len) return;
    const uint8_t *text = ev->utf8_len ? ev->utf8 : ev->bytes;
    uint32_t len = ev->utf8_len ? ev->utf8_len : ev->len;
    uint64_t mark = brd_oom_mark();
    brd_edit_text(&a->edit[a->pane], text, len, a->now_us,
                  &a->vp_reveal[a->pane]);
    tty_app_note_edit_failure(a, mark);
}

static void event_key(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    if (a->mode != TTY_MODE_NONE) {
        handle_mode(a, ev);
        return;
    }
    if (ev->key == BRD_TTY_KEY_ESC) {
        if (a->mark_latch) {
            /* Esc ends the mark; the next one clears the selection */
            a->mark_latch = false;
            return;
        }
        if (any_selection(&a->edit[a->pane])) {
            brd_edit_move(&a->edit[a->pane], BRD_EDIT_MOVE_CLEAR_SELECTION,
                          false, a->now_us, &a->vp_reveal[a->pane]);
            a->esc_us   = 0;
            a->esc_wait = false;
            return;
        }
        bool again = a->esc_wait && a->now_us >= a->esc_us
                  && a->now_us - a->esc_us <= TTY_ESC_QUIT_US;
        if (!again) {
            a->esc_wait = true;
            a->esc_us = a->now_us;
            tty_app_msg_hold(a, a->now_us + TTY_ESC_QUIT_US,
                             "press Esc again to quit");
            return;
        }
        a->esc_wait = false;
        request_quit(a);
        return;
    }

    const TtyBind *hit = bind_match(ev->key, 0, ev->mods, false);
    bool extend = false;
    if (!hit && ev->mods & BRD_TTY_MOD_SHIFT) {
        hit = bind_match(ev->key, 0, ev->mods, true);
        extend = hit != NULL;
    }
    if (hit) tty_keys_exec_action(a, hit->act, hit->arg, extend);
}

static uint32_t g_paste_cap = 256u * 1024u * 1024u;
static bool g_paste_oom_inject;

void tty_keys_debug_set_paste_cap(uint32_t cap)
{
    g_paste_cap = cap ? cap : 256u * 1024u * 1024u;
}

void tty_keys_debug_set_paste_oom(bool on)
{
    g_paste_oom_inject = on;
}

static void paste_drop(BrdTtyApp *a, const char *msg)
{
    if (a->paste_dropped) return;
    a->paste_dropped = true;
    a->paste_len = 0;
    free(a->paste_buf);
    a->paste_buf = NULL;
    a->paste_cap = 0;
    tty_app_notice(a, msg);
}

static void paste_chunk(BrdTtyApp *a, const uint8_t *bytes, uint32_t len)
{
    if (!a->paste_on || a->paste_dropped) return;
    uint64_t need = (uint64_t)a->paste_len + len;
    if (need > g_paste_cap) {
        paste_drop(a, "paste: too large; not inserted");
        return;
    }
    if (need > a->paste_cap) {
        uint32_t cap = a->paste_cap ? a->paste_cap : 4096;
        while ((uint64_t)cap < need) cap *= 2;
        uint8_t *p = g_paste_oom_inject
                         ? NULL : (uint8_t *)realloc(a->paste_buf, cap);
        if (!p) {
            paste_drop(a, "paste: out of memory; not inserted");
            return;
        }
        a->paste_buf = p;
        a->paste_cap = cap;
    }
    memcpy(a->paste_buf + a->paste_len, bytes, len);
    a->paste_len += len;
}

static void paste_commit(BrdTtyApp *a)
{
    if (!a->paste_dropped && a->paste_len && paste_allowed(a)) {
        if (a->mode == TTY_MODE_PROMPT) {
            tty_minibuf_paste(a, a->paste_buf, a->paste_len);
        } else {
            uint64_t mark = brd_oom_mark();
            brd_edit_paste_bytes(&a->edit[a->pane], a->paste_buf,
                                 a->paste_len, false, false, a->now_us,
                                 &a->vp_reveal[a->pane]);
            tty_app_note_edit_failure(a, mark);
        }
    }
    a->paste_len = 0;
    a->paste_dropped = false;
    a->paste_on = false;
    a->paste_stalled = false;
    a->paste_esc_candidate = false;
}

static void paste_end(BrdTtyApp *a)
{
    if (!a->paste_on) return;
    paste_commit(a);
}

void tty_keys_finalize_paste(BrdTtyApp *a)
{
    if (!a || !a->paste_on) return;
    if (!a->paste_dropped && a->dec.paste_hold_len) {
        paste_chunk(a, a->dec.paste_hold, a->dec.paste_hold_len);
        a->dec.paste_hold_len = 0;
    }
    if (a->dec.in_paste) {
        a->dec.in_paste = false;
        a->dec.paste_hold_len = 0;
    }
    paste_commit(a);
}

void tty_keys_event(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    if (a->msg[0] && (a->msg_hold_us == 0 || a->now_us >= a->msg_hold_us))
        tty_app_msg_clear(a);
    /* the result outlives the mouse release that follows a menu click */
    if (ev->kind == BRD_TTY_EV_TEXT || ev->kind == BRD_TTY_EV_KEY
        || ev->kind == BRD_TTY_EV_PASTE
        || ev->kind == BRD_TTY_EV_PASTE_BEGIN
        || ev->kind == BRD_TTY_EV_PASTE_END)
        a->find_info[0] = 0;
    if (ev->kind == BRD_TTY_EV_MOUSE
        && ev->mouse_act == BRD_TTY_MOUSE_PRESS) {
        a->find_info[0] = 0;
        a->mark_latch = false;
    }
    if (!(ev->kind == BRD_TTY_EV_KEY && ev->key == BRD_TTY_KEY_ESC)) {
        a->esc_us   = 0;
        a->esc_wait = false;
    }
    /* input activity postpones the heavy scan steps (win lex_quiet_touch) */
    switch (ev->kind) {
    case BRD_TTY_EV_TEXT:
    case BRD_TTY_EV_KEY:
    case BRD_TTY_EV_PASTE_BEGIN:
    case BRD_TTY_EV_PASTE:
    case BRD_TTY_EV_PASTE_END:
        tty_scan_quiet_touch(a);
        break;
    default:
        break;
    }
    switch (ev->kind) {
    case BRD_TTY_EV_TEXT:
        event_text(a, ev);
        a->needs_paint = true;
        break;
    case BRD_TTY_EV_KEY:
        event_key(a, ev);
        a->needs_paint = true;
        break;
    case BRD_TTY_EV_PASTE_BEGIN:
        a->paste_on = true;
        a->paste_len = 0;
        a->paste_dropped = false;
        a->paste_stalled = false;
        a->paste_esc_candidate = false;
        a->paste_last_us = a->now_us;
        break;
    case BRD_TTY_EV_PASTE:
        paste_chunk(a, ev->bytes, ev->len);
        a->paste_last_us = a->now_us;
        break;
    case BRD_TTY_EV_PASTE_END:
        paste_end(a);
        a->needs_paint = true;
        break;
    case BRD_TTY_EV_PASTE_STRAY:
        tty_app_notice(a, "stray paste end marker ignored");
        a->needs_paint = true;
        break;
    case BRD_TTY_EV_RESIZE:
        tty_app_on_resize(a);
        break;
    case BRD_TTY_EV_MOUSE:
        tty_keys_mouse(a, ev);
        a->needs_paint = true;   /* wheel scrolls repaint like keys do */
        break;
    case BRD_TTY_EV_OSC52: {
        uint8_t *text = NULL;
        size_t text_len = 0;
        char sel = 0;
        TtyClipOscStatus osc = tty_clip_osc52_decode(ev->bytes, ev->len,
                                                     &text, &text_len, &sel);
        free((void *)ev->bytes);
        if (osc == TTY_CLIP_OSC_INVALID) break;
        bool pending = a->paste_pending && tty_app_paste_target_alive(a);
        if (!pending || sel != 'c') {
            free(text);
            break;
        }
        a->paste_pending = false;
        if (osc == TTY_CLIP_OSC_REFUSED) {
            free(text);
            a->osc52_blocked = true;
            if (tty_app_paste_target_alive(a))
                tty_keys_paste_via_exec(a, a->paste_plain);
            break;
        }
        a->osc52_blocked = false;
        if (osc == TTY_CLIP_OSC_EMPTY) {
            free(text);
            tty_clip_set(&a->clip, NULL, 0, false);
            a->needs_paint = true;
            break;
        }
        tty_clip_set(&a->clip, text, (uint32_t)text_len, false);
        if (text_len && tty_app_paste_target_alive(a) && paste_allowed(a)) {
            if (a->mode == TTY_MODE_PROMPT) {
                tty_minibuf_paste(a, text, (uint32_t)text_len);
            } else {
                uint64_t mark = brd_oom_mark();
                brd_edit_paste(&a->edit[a->pane], a->paste_plain,
                               a->now_us, &a->vp_reveal[a->pane]);
                tty_app_note_edit_failure(a, mark);
            }
        }
        free(text);
        a->needs_paint = true;
        break;
    }
    case BRD_TTY_EV_NONE:
    default:
        break;
    }
}
