#pragma once
#include <windows.h>
#include <commctrl.h>
#include <stdbool.h>
#include "core/brd_find_prefs.h"
#include "core/brd_search.h"

/*
 * win_find.h — the VSCode-style find/replace widget (M7).
 *
 * An owned popup overlaid on the top-right corner of the active pane (a
 * popup, not a child: the panes repaint their whole Direct2D client area
 * and would overpaint a child sibling). The frame owns the command
 * policy: Ctrl+F/Ctrl+H open it, F3/Shift+F3 repeat the last search, and
 * a bare Esc closes it before it can close the window. The pattern,
 * options and history are shared by both panes; each pane keeps its own
 * current match (win_edit).
 */

/* Frame-provided services; NULL until the host registers them. */
typedef struct {
    HWND (*pane)(int index);
    UINT (*dpi)(void);
    HINSTANCE (*instance)(void);
    bool (*prefs_load)(BrdFindPrefs *out);
    bool (*prefs_save)(const BrdFindPrefs *in);
    int (*dialog_buttons)(PCWSTR icon, const WCHAR *instruction,
                          const WCHAR *content,
                          const TASKDIALOG_BUTTON *btns, UINT n,
                          int default_id, int cancel_id);
} WinFindServices;

void win_find_set_services(const WinFindServices *services);

bool win_find_init(HWND parent, HINSTANCE inst);void win_find_destroy(void);

/* Show (and focus) the widget over `pane`; with_replace reveals the
 * replace row. Reopening keeps the last search pattern, options and
 * history; the replacement field always starts empty (the last used text
 * is one click away in its dropdown). */
void win_find_open(HWND pane, bool with_replace);
void win_find_close(void);
bool win_find_is_open(void);

/* Application setting (settings.ini). Off — the widget keeps its corner
 * and only fades while it covers the match; on — it moves off the match
 * to a free corner. */
void win_find_set_avoid_occlusion(bool on);

/* The active pane changed (split toggle / F6 / click). While the widget
 * is open it moves over the new pane and the counter follows that pane's
 * own current match. */
void win_find_set_pane(HWND pane);

/* Frame resize / DPI change: reposition over the active pane. */
void win_find_layout(HWND parent);

/* Any document edit drifts the Find in Selection snapshot: drop it. */
void win_find_on_doc_changed(void);

/* Chrome theme changed: re-theme the standard controls and repaint. */
void win_find_apply_theme(void);

/* F3 / Shift+F3 with the widget closed (and from inside it via the
 * accel table): repeat the last search in the given pane. Opens the
 * widget when no pattern exists yet. */
void win_find_repeat(HWND pane, bool backward);

/* Message-loop hook: true when the message was consumed by the widget's
 * dialog navigation (Tab between controls, Enter -> next, Esc -> close). */
bool win_find_dialog_message(MSG *msg);

/* ── test seams (not used by the app) ────────────────────────────────── */

typedef enum {
    WIN_FIND_CORNER_TOP_RIGHT = 0,
    WIN_FIND_CORNER_BOTTOM_RIGHT,
    WIN_FIND_CORNER_TOP_LEFT,
    WIN_FIND_CORNER_BOTTOM_LEFT,
} WinFindCorner;

enum {
    WIN_FIND_CMD_NEXT = 1,
    WIN_FIND_CMD_PREV,
    WIN_FIND_CMD_REPLACE_ONE,
    WIN_FIND_CMD_REPLACE_ALL,
    WIN_FIND_CMD_TOGGLE_CASE,
    WIN_FIND_CMD_TOGGLE_WORD,
    WIN_FIND_CMD_TOGGLE_WRAP,
    WIN_FIND_CMD_TOGGLE_EXPAND,
    WIN_FIND_CMD_ESCAPE,
    WIN_FIND_CMD_CLOSE,
    WIN_FIND_CMD_TOGGLE_LIVE,
};

enum {
    WIN_FIND_BTN_PREV = 1,
    WIN_FIND_BTN_NEXT,
    WIN_FIND_BTN_REPLACE_ONE,
    WIN_FIND_BTN_REPLACE_ALL,
};

/* Headless tests: the widget lays out and reports its state but never
 * shows its top-level popup. */
void win_find_set_headless(bool on);
bool win_find_debug_visible(void);
/* Headless popup must never be able to take the foreground. */
bool win_find_debug_popup_noactivate(void);
/* The find field owns the widget's keyboard focus. */
bool win_find_debug_focus_find_field(void);
/* Headless: simulate the confirmation dialog taking focus away. */
void win_find_debug_clear_focus(void);

/* Fault injection: the next init fails one control creation and cleans up
 * after itself; the widget is created again afterwards. */
void win_find_debug_fail_init_once(void);
/* A widget popup (the window class, not just the tracked handle) is alive. */
bool win_find_debug_widget_alive(void);
/* The tracked popup handle (NULL before init or after destruction). */
HWND win_find_debug_popup(void);

void win_find_debug_set_text(const WCHAR *find_text, const WCHAR *replace_text);
/* Simulates a user edit of the find field (fires CBN_EDITCHANGE). */
void win_find_debug_type(const WCHAR *find_text);
bool win_find_debug_live(void);
/* Find in Selection toggle through the real capture path; false when the
 * pane has no non-empty stream selection to snapshot. */
bool win_find_debug_in_selection(bool on);
bool win_find_debug_selection_range(BrdFindRange *out);
bool win_find_debug_enabled(int button);
/* The popup itself: a disabled owner does not disable an owned popup, so
 * the widget guards its own commands while a confirmation dialog is up. */
bool win_find_debug_widget_enabled(void);
void win_find_debug_exec(int cmd);
int  win_find_debug_counter(WCHAR *out, int cap);
int  win_find_debug_text(WCHAR *find_out, int cap, WCHAR *rep_out, int rep_cap);
int  win_find_debug_hist(int replace_list, int index, WCHAR *out, int cap);
int  win_find_debug_combo_count(int replace_list);
int  win_find_debug_combo_item(int replace_list, int index, WCHAR *out,
                               int cap);
int  win_find_debug_corner(void);
bool win_find_debug_rect(RECT *out);
int  win_find_debug_alpha(void);
/* Find overlay: matches currently handed to the pane, and the test knobs for
 * the highlight cap and the 8 MiB auto-refresh guard. */
int32_t win_find_debug_highlight_count(void);
void win_find_debug_set_highlight_cap(int32_t cap);
void win_find_debug_set_highlight_max_bytes(unsigned long long bytes);
