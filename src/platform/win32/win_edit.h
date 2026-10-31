#pragma once
#include <windows.h>
#include <stdbool.h>
#include "core/brd_view.h"

/*
 * win_edit.h — the edit pane: child HWND class Bred4EditCtrl.
 *
 * All keyboard commands live in WinEditCmd; the hotkey table in
 * win_edit_edit.c maps (vk, mods) onto them and win_edit_exec_command runs
 * them — the future menu/accelerator layer (M7) reuses the same enum
 * and executor.
 */

BOOL win_edit_register(HINSTANCE inst);
HWND win_edit_create(HWND parent, HINSTANCE inst);

/* Sent to the parent window whenever the caret position changes;
 * wParam = the sending pane HWND. */
#define BRED4WM_CARET  (WM_APP + 1)

/* Split-view sync. After every edit a pane sends DOC_CHANGED to its
 * parent SYNCHRONOUSLY (lParam is a pointer to a stack BrdEditInfo —
 * PostMessage would be use-after-free); the parent forwards the message
 * as DOC_APPLY to every other pane of the document, whose handler runs
 * brd_view_apply_edit on its own view. */
#define BRED4WM_DOC_CHANGED   (WM_APP + 2)
#define BRED4WM_DOC_APPLY     (WM_APP + 3)
#define BRED4WM_TOGGLE_SPLIT  (WM_APP + 4)
#define BRED4WM_FOCUS_NEXT_PANE (WM_APP + 5)
#define BRED4WM_PANE_FOCUSED  (WM_APP + 6)

/* A background max_cells scan pass has published new scroll limits;
 * the sending pane broadcasts it to the parent so every pane can
 * re-clamp its scroll (the focused one also re-reveals its caret —
 * it may have parked short of max_scroll_h while the limits were
 * undercounted). wParam is ignored, lParam unused. */
#define BRED4WM_SCAN_PUBLISHED (WM_APP + 7)

/* Word wrap is a window-wide toggle (the wrapper pane forwards the
 * command): the parent applies wParam = TRUE/FALSE to every pane, each
 * keeping its own layout for its own width. */
#define BRED4WM_SET_WRAP      (WM_APP + 8)

/* Invisibles are window-wide too: the pane forwards the requested state
 * and the parent applies wParam = TRUE/FALSE to every pane. */
#define BRED4WM_SET_INVIS     (WM_APP + 9)

/* Esc with nothing to cancel asks the frame to close. The pane does not
 * own the close policy: the frame funnels every close entry through
 * app_close_request() and WM_CLOSE (unsaved prompt, recovery). */
#define BRED4WM_CLOSE_REQUEST (WM_APP + 10)

typedef enum {
    BRED4CMD_NONE = 0,
    BRED4CMD_CHAR_LEFT,
    BRED4CMD_CHAR_RIGHT,
    BRED4CMD_WORD_LEFT,
    BRED4CMD_WORD_RIGHT,
    BRED4CMD_BLOCK_CHAR_LEFT,       /* Alt+Shift+Left/Right: move the block corner */
    BRED4CMD_BLOCK_CHAR_RIGHT,
    BRED4CMD_BLOCK_LINE_UP,
    BRED4CMD_BLOCK_LINE_DOWN,
    BRED4CMD_LINE_UP,
    BRED4CMD_LINE_DOWN,
    BRED4CMD_PAGE_UP,
    BRED4CMD_PAGE_DOWN,
    BRED4CMD_LINE_START,
    BRED4CMD_LINE_END,
    BRED4CMD_DOC_START,
    BRED4CMD_DOC_END,
    BRED4CMD_SCREEN_TOP,            /* Ctrl+PgUp: first visible row       */
    BRED4CMD_SCREEN_BOTTOM,         /* Ctrl+PgDn: last visible row        */
    BRED4CMD_NEXT_UNDECODABLE,      /* Search menu: next byte escape      */
    BRED4CMD_PREV_UNDECODABLE,      /* Search menu: previous byte escape  */
    BRED4CMD_DELETE_BACK,
    BRED4CMD_DELETE_FWD,
    BRED4CMD_DELETE_LINE,           /* Ctrl+Y                             */
    BRED4CMD_DELETE_WORD_BACK,      /* Ctrl+Backspace                     */
    BRED4CMD_DELETE_WORD_FWD,       /* Ctrl+Del                           */
    BRED4CMD_UNDO,
    BRED4CMD_REDO,
    BRED4CMD_SELECT_ALL,
    BRED4CMD_CLEAR_SELECTION,
    BRED4CMD_ESCAPE,                /* Esc: clear selection/block, else
                                     * ask the frame to close             */
    BRED4CMD_TOGGLE_OVERWRITE,      /* Insert                             */
    BRED4CMD_OUTDENT,               /* Shift+Tab                          */
    BRED4CMD_TOGGLE_INVISIBLES,     /* Ctrl+Shift+8                       */
    BRED4CMD_TOGGLE_CROSSHAIR,      /* Ctrl+Shift+9                       */
    BRED4CMD_TOGGLE_WRAP,           /* Alt+Z: window-wide word wrap       */
    BRED4CMD_COPY,
    BRED4CMD_CUT,
    BRED4CMD_PASTE,
    BRED4CMD_SCROLL_LINE_UP,        /* Ctrl+Up: scroll, caret stays       */
    BRED4CMD_SCROLL_LINE_DOWN,
    BRED4CMD_SCROLL_CHAR_LEFT,      /* Alt+Left                           */
    BRED4CMD_SCROLL_CHAR_RIGHT,
    BRED4CMD_SCROLL_PAGE_UP,        /* Alt+PgUp                           */
    BRED4CMD_SCROLL_PAGE_DOWN,
    /* window-level commands: they are forwarded to the parent, which
     * owns the pane layout */
    BRED4CMD_TOGGLE_SPLIT,          /* Ctrl+/: two panes on one doc       */
    BRED4CMD_FOCUS_NEXT_PANE,       /* F6                                 */
} WinEditCmd;

/* `extend` = Shift held: movement commands extend the selection from
 * the anchor instead of collapsing it. */
void win_edit_exec_command(HWND edit, WinEditCmd cmd, bool extend);

void win_edit_set_doc(HWND edit, BrdDoc *doc);

/* Word wrap for one pane. The command path applies the window-wide state
 * to every pane; the layout is per pane (its own width in cells). The
 * caret byte position survives the toggle; the view re-anchors around
 * it. No-op in preview panes. */
void win_edit_set_wrap(HWND edit, bool on);
bool win_edit_get_wrap(HWND edit);

/* Window-wide display flag, applied to every pane. No-op in preview. */
void win_edit_set_invisibles(HWND edit, bool on);
bool win_edit_get_invisibles(HWND edit);

/* Hand a sibling pane's full view state (both-axis scroll, caret,
 * selection, drag anchors) over to dst; dst keeps its display settings
 * (invisibles, overwrite, crosshair) and blink phase. */
void win_edit_copy_view(HWND dst, HWND src);

/* Reload As: keep the pane's scroll and caret against the reloaded
 * document; the selection is cleared. Display settings stay. */
void win_edit_restore_view(HWND edit, const BrdView *snapshot);

/* Reload As across a re-decode: the snapshot's byte column belongs to
 * the old text, so the caret is placed by visual cell instead. */
void win_edit_restore_view_at_cell(HWND edit, const BrdView *snapshot,
                                   int32_t caret_cell);

/* Production snapshot of the pane's view (debug_view is the test seam). */
void win_edit_get_view(HWND edit, BrdView *out);

/* Current caret, display 1-based Ln/Col (Col counts characters, not
 * bytes). */
void win_edit_get_caret(HWND edit, int *out_line, int *out_col);

/* UTF-16 of the grapheme cluster to the RIGHT of the caret (base plus
 * combining marks / ZWJ components), up to out_cap-1 units; L"" if none.
 * out must hold at least 3 WCHARs. */
void win_edit_get_char_at_caret(HWND edit, WCHAR *out, int out_cap);

void win_edit_set_dpi(HWND edit, UINT dpi);

/* Headless tests: the invisible window must never take the real
 * system mouse capture (the user keeps working). */
void win_edit_set_headless(HWND edit, bool headless);

/* Index of the pane inside its top-level g_panes[2], for the log. */
void win_edit_set_pane_index(HWND edit, int pane);

/* Preview pane (open-dialog preview): render only — scroll bars and the
 * line-number gutter are off and every input message is swallowed. */
void win_edit_set_preview(HWND edit, bool on);

/* Fake clipboard for headless tests: while on, copy/paste never touch
 * the system clipboard; the text is internal bytes with CR/LF
 * separators of its own. NULL bytes switches back to the system
 * clipboard. */
void    win_edit_use_fake_clipboard(const uint8_t *bytes, uint32_t len);

/* Fake clipboard contents (caller frees); NULL when the fake is off
 * or empty. */
uint8_t *win_edit_fake_clipboard_copy(uint32_t *out_len);

/* Test seam for the CF_UNICODETEXT conversion: returns the unit count,
 * fills out when cap is large enough. Byte escapes become U+FFFD. */
size_t win_edit_debug_clip_units(const uint8_t *bytes, uint32_t len,
                                 WCHAR *out, size_t cap);

/* Copy of the pane's view state (headless tests). */
void win_edit_debug_view(HWND edit, BrdView *out);

/* Install an exact stream selection (anchor -> caret) and caret. */
void win_edit_debug_set_selection(HWND edit, int anchor_row, int anchor_col,
                                  int caret_row, int caret_col);

/* Install an exact block selection (anchor corner -> active caret). */
void win_edit_debug_set_block(HWND edit, int anchor_row, int anchor_cell,
                              int caret_row, int caret_cell);

/* View plus the platform-only anchors (selection direction). */
void win_edit_debug_selection(HWND edit, BrdView *out_view,
                              int *out_anchor_row, int *out_anchor_col,
                              int *out_banchor_row, int *out_banchor_cell);

/* Dispatch through the real hotkey table / WM_CHAR Tab branch. */
void win_edit_debug_hotkey(HWND edit, UINT vk, bool ctrl, bool alt, bool shift);
void win_edit_debug_tab(HWND edit, bool shift);

/* Current sticky vertical goal cell. */
int32_t win_edit_debug_goal(HWND edit);

/* Set the wrap caret affinity (a break has two visual sides). */
void win_edit_debug_set_affinity(HWND edit, bool at_row_end);

/* Wrap diagnostics: pane width in cells, total visual rows, and the
 * caret's visual row (-1 when wrap is off). */
void    win_edit_debug_wrap(HWND edit, uint32_t *out_width,
                            uint64_t *out_total_rows,
                            int64_t *out_caret_vrow);

/* Layout line count (-1 when wrap is off). */
int     win_edit_debug_wrap_lines(HWND edit);

/* Geometry of the pane's renderer (headless tests). */
void win_edit_debug_geometry(HWND edit, BrdDoc *doc,
                             float *out_cell_w, float *out_line_h,
                             float *out_pad_left, float *out_pad_top,
                             float *out_pad_right);

/* Top-level forwards WM_ACTIVATEAPP / WM_SETTINGCHANGE here. */
void win_edit_notify_app_active(HWND edit, bool active);
void win_edit_notify_settings_changed(HWND edit);