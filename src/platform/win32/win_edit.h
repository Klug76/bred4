#pragma once
#include <windows.h>
#include <stdbool.h>
#include "core/brd_view.h"
#include "core/brd_view_persist.h"
#include "core/brd_search.h"
#include "core/brd_save.h"
#include "platform/win32/render/win_theme.h"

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
 * parent SYNCHRONOUSLY (lParam is a pointer to a stack BrdEditNote —
 * PostMessage would be use-after-free); the parent forwards the message
 * as DOC_APPLY to every other pane of the document, whose handler maps
 * its caret/selection through the note's step chain and updates its wrap
 * layout from the note's wrap chain. */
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

/* Bare Esc at the pane level (no widget consumed it locally). The pane
 * reports the event; the frame owns the policy: the open find widget
 * closes first, only then does the window close. */
#define BRED4WM_ESCAPE (WM_APP + 11)

/* The pane asks the frame to show its edit context menu: wParam = pane
 * HWND, lParam = POINT* in screen coordinates. Synchronous SendMessage:
 * the point lives on the caller's stack, like BRED4WM_DOC_CHANGED. */
#define BRED4WM_CONTEXT_MENU (WM_APP + 12)

/* Line numbers are a window-wide display option: the frame applies
 * wParam = TRUE/FALSE to every pane. The renderer keeps a 1px inset when
 * the gutter is off. */
#define BRED4WM_SET_LINE_NUMBERS (WM_APP + 13)

/* The tier-A scan just finished (wParam = sending pane). The parent
 * forwards it to the other panes so every visible scan mark starts its
 * completion hold and repaints instead of freezing at its last value. */
#define BRED4WM_SCAN_DONE (WM_APP + 14)

/* Structural diagnostics published new spans (wParam = sending pane).
 * The frame refreshes the status bar and repaints the sibling panes. */
#define BRED4WM_DIAG_PUBLISHED (WM_APP + 15)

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
    BRED4CMD_BLOCK_PAGE_UP,        /* Alt+Shift+PgUp/PgDn: block by a page */
    BRED4CMD_BLOCK_PAGE_DOWN,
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
    BRED4CMD_NEXT_ERROR,            /* Search menu: next diagnostic       */
    BRED4CMD_PREV_ERROR,            /* Search menu: previous diagnostic   */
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
    BRED4CMD_TOGGLE_INVISIBLES,     /* Ctrl+8                             */
    BRED4CMD_TOGGLE_CROSSHAIR,      /* Ctrl+9                             */
    BRED4CMD_TOGGLE_WRAP,           /* Alt+Z: window-wide word wrap       */
    BRED4CMD_COPY,
    BRED4CMD_CUT,
    BRED4CMD_PASTE,
    BRED4CMD_PASTE_PLAIN,
    BRED4CMD_CONVERT_SPACES,       /* Edit menu: normalize leading runs     */
    BRED4CMD_CONVERT_TABS,
    BRED4CMD_TRIM_TRAILING,        /* Edit menu: strip trailing spaces/tabs */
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

/* True when Cut/Copy/Delete can act on the pane's selection: a non-empty
 * STREAM span. Block selections are not editable in v1. */
bool win_edit_can_copy(HWND edit);

/* True when the system (or fake test) clipboard holds Unicode text, the
 * only format win_edit_cmd_paste can read. */
bool win_edit_can_paste(HWND edit);

/* Put UTF-16 text on the clipboard as CF_UNICODETEXT (the frame's Copy
 * Full Path); owner opens the clipboard. */
bool win_edit_clipboard_set_text(HWND owner, const WCHAR *text);

void win_edit_set_doc(HWND edit, BrdDoc *doc);

/* Word wrap for one pane. The command path applies the window-wide state
 * to every pane; the layout is per pane (its own width in cells). The
 * caret byte position survives the toggle; the view re-anchors around
 * it. No-op in preview panes. */
void win_edit_set_wrap(HWND edit, bool on);
bool win_edit_get_wrap(HWND edit);

/* Virtual space past EOL for one pane. Inactive while wrap is on; turning
 * it off clamps a virtual caret back to the line end. No-op in preview. */
void win_edit_set_vspace(HWND edit, bool on);

/* Window-wide display flag, applied to every pane. No-op in preview. */
void win_edit_set_invisibles(HWND edit, bool on);
bool win_edit_get_invisibles(HWND edit);

/* Recolors the pane; the row cache survives (colors are not part of it). */
void win_edit_set_theme(HWND edit, const BrdTheme *theme);

/* Base editor font size in points; wheel zoom stays a transient delta. */
void win_edit_set_font_pt(HWND edit, int pt);

/* Document tab stop width in cells (>= 1). */
void win_edit_set_tab_size(HWND edit, int tab_size);

/* Indent with spaces, tabs, or the detected dominant style (Auto). */
void win_edit_set_indent_mode(HWND edit, BrdIndentMode mode);

/* Re-prime tier-A for this pane after the document's language changed:
 * viewport band first, then the background scan; repaints the pane. */
void win_edit_lex_refresh(HWND edit);

/* Re-prime only the diagnostics pass (attach/detach policy changed). */
void win_edit_diag_refresh(HWND edit);

/* Per-type diagnostics tooltips (current document). Off hides a visible
 * tooltip and suppresses the next one without touching the scan. */
void win_edit_set_diag_tooltips(HWND edit, bool on);

/* Per-pane crosshair overlay. */
void win_edit_set_crosshair(HWND edit, bool on);

/* Line-number gutter, window-wide. Hidden gutter leaves a 1px inset and
 * no band; preview panes keep it off regardless of the flag. */
void win_edit_set_line_numbers(HWND edit, bool on);
bool win_edit_get_line_numbers(HWND edit);

/* Bracket pair highlight under the caret (T7), per-pane. */
void win_edit_set_highlight_brackets(HWND edit, bool on);
bool win_edit_get_highlight_brackets(HWND edit);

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

/* Raw-file anchor for Reload As/MRU: the shared persisted view plus the
 * sticky bit. Restore prefers source, then cell, then byte column. */
typedef struct {
    BrdViewPersist view;
    bool           sticky;   /* the previous reload's desired anchor was reused */
} WinEditReloadAnchor;

/* Snapshot the pane's caret as a raw-file anchor. With disk_opts the
 * offsets are recomputed from the document and its save target; without
 * it the anchor falls back to the cell. */
bool win_edit_capture_reload_anchor(HWND edit, const BrdSaveOpts *disk_opts,
                                    WinEditReloadAnchor *out);

/* Restore an anchor captured before a reload; the source path records
 * the per-pane sticky anchor until the caret moves. */
void win_edit_restore_reload_anchor(HWND edit, const BrdView *snapshot,
                                    const WinEditReloadAnchor *anchor);

/* Persisted view projection: capture adds the raw-file anchor when the
 * save target is known; restore prefers source, then cell, then byte col. */
bool win_edit_capture_persist(HWND edit, const BrdSaveOpts *disk_opts,
                              BrdViewPersist *out);
void win_edit_restore_view_persist(HWND edit, const BrdViewPersist *view);

/* Drop the sticky anchor (document switch or a changed save target). */
void win_edit_reload_anchor_clear(HWND edit);

/* Production snapshot of the pane's view (debug_view is the test seam). */
void win_edit_get_view(HWND edit, BrdView *out);

/* Byte column -> cell coordinate through the pane's wrap layout when it
 * has one (wrapped rows resolve inside the row), grid otherwise. */
uint32_t win_edit_cell_of_col(HWND edit, int row, uint32_t col);

/* Inclusive doc-row band the pane currently paints (wrap layout folded
 * to logical lines; last clamped to the document). The doc pointer is
 * borrowed. Used by the deriv-eviction timer. */
void win_edit_visible_band(HWND edit, BrdDoc **out_doc, int *out_first,
                           int *out_last);

/* Current caret, display 1-based Ln/Col (Col counts characters, not
 * bytes). */
void win_edit_get_caret(HWND edit, int *out_line, int *out_col);

/* Go to a 1-based document line (clamped to the document): any selection
 * or block axis collapses, the caret lands at the line start and is
 * revealed. The goal column is reset; no undo step is created. */
void win_edit_goto_line(HWND edit, int line);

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

/* Same, with an explicit column-marker flag (MSDEVColumnSelect /
 * vscode-editor-data isBlock). */
void    win_edit_use_fake_clipboard_ex(const uint8_t *bytes, uint32_t len,
                                       bool column);

/* True when the fake clipboard carries the column marker. */
bool    win_edit_fake_clipboard_is_column(void);

/* Fake clipboard contents (caller frees); NULL when the fake is off
 * or empty. */
uint8_t *win_edit_fake_clipboard_copy(uint32_t *out_len);

/* Test seam for the CF_UNICODETEXT conversion: returns the unit count,
 * fills out when cap is large enough. Byte escapes become U+FFFD. */
size_t win_edit_debug_clip_units(const uint8_t *bytes, uint32_t len,
                                 WCHAR *out, size_t cap);

/* Registered clipboard format ids (lazy registration); 0 when the id
 * could not be registered. */
UINT win_edit_debug_clip_format_column(void);
UINT win_edit_debug_clip_format_vscode(void);

/* vscode-editor-data payload for the given internal bytes (caller frees). */
uint8_t *win_edit_debug_clip_vscode_json(const uint8_t *bytes, uint32_t len,
                                         uint32_t *out_len);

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

/* Input seams with explicit modifiers: the same handlers as WM_CHAR,
 * WM_LBUTTONDOWN/UP (client pixels), WM_MOUSEWHEEL, WM_SIZE and WM_TIMER. */
void win_edit_debug_char(HWND edit, WCHAR ch, bool shift);
void win_edit_debug_click(HWND edit, int x, int y, bool shift, bool alt);
void win_edit_debug_wheel(HWND edit, UINT mods, int delta);
void win_edit_debug_resize(HWND edit, int w, int h);
void win_edit_debug_timer(HWND edit, UINT id);

/* Headless focus and keyboard state: no OS focus, no GetKeyState. */
void win_edit_debug_focus(HWND edit, bool focused);
void win_edit_debug_modifiers(HWND edit, bool ctrl, bool alt, bool shift);

/* Logical mouse capture owner; set even in headless mode. */
HWND win_edit_debug_capture_owner(void);

/* Advance the virtual clock used by headless autoscroll timers. */
void win_edit_debug_advance_ms(HWND edit, int ms);

/* Current sticky vertical goal cell. */
int32_t win_edit_debug_goal(HWND edit);

/* The find overlay the renderer currently holds (count and the current
 * match), mirrored in the pane for tests of non-diagnostics builds. */
void win_edit_debug_find_overlay(HWND edit, int32_t *count,
                                 BrdFindMatch *current, bool *has_current);

/* Set the wrap caret affinity (a break has two visual sides). */
void win_edit_debug_set_affinity(HWND edit, bool at_row_end);

/* Wrap diagnostics: pane width in cells, total visual rows, and the
 * caret's visual row (-1 when wrap is off). */
void    win_edit_debug_wrap(HWND edit, uint32_t *out_width,
                            uint64_t *out_total_rows,
                            int64_t *out_caret_vrow);

/* Visible text area in whole cells and rows (find reveal tests). */
void    win_edit_debug_metrics(HWND edit, int *out_cells, int *out_rows);

/* Tier-A scan counters: timer steps taken and repaints they caused. */
void    win_edit_debug_lex_stats(HWND edit, unsigned *out_ticks,
                                unsigned *out_invalidations);

/* True while the scan/repair timer is armed. */
bool    win_edit_debug_scan_timer(HWND edit);

/* Tier-A scan mark: 0..1 progress, < 0 hidden (completion hold included). */
float   win_edit_debug_scan_mark(HWND edit);

/* Layout line count (-1 when wrap is off). */
int     win_edit_debug_wrap_lines(HWND edit);

/* Geometry of the pane's renderer (headless tests). */
void win_edit_debug_geometry(HWND edit, BrdDoc *doc,
                             float *out_cell_w, float *out_line_h,
                             float *out_pad_left, float *out_pad_top,
                             float *out_pad_right);

/* Text the hover tooltip would show at client (x, y), without creating a
 * tooltip window. False when the point is not over a diagnostic span. */
bool win_edit_debug_hover_text(HWND edit, int x, int y, WCHAR *out,
                               int cap);

/* Top-level forwards WM_ACTIVATEAPP / WM_SETTINGCHANGE here. */
void win_edit_notify_app_active(HWND edit, bool active);
void win_edit_notify_settings_changed(HWND edit);

/* ── find / replace (M7) ─────────────────────────────────────────────── */

typedef struct {
    bool    found;
    int32_t total;   /* matches in the whole document; UNKNOWN = not counted */
    int32_t rank;    /* 1-based rank of the hit; 0 = none */
} BrdFindOutcome;

/* Search for `pattern` (external UTF-8 — the pane sanitizes it). The
 * start point is the pane caret; when the caret sits inside the pane's
 * current match of the same document version, the search continues from
 * the match's far edge (end for forward, start for backward). `wrap`
 * restarts from the document start/end when the edge is reached.
 * `restart` starts exactly at the current match start (option toggles
 * re-evaluate the same match). On a hit the match becomes the pane's
 * STREAM selection with the caret on the far side of the direction, and
 * the caret is revealed. Both directions, the document-wide counter and
 * the hit rank come from one pass of the shared enumeration. False when
 * nothing qualifies (the pane's current match, if any, is left
 * untouched). */
bool win_edit_find(HWND edit, const uint8_t *pattern, uint32_t len,
                   uint32_t flags, bool backward, bool wrap, bool restart,
                   BrdFindOutcome *out);

/* Navigation fast path: the same hit and rank as win_edit_find, but the
 * document-wide total is returned only when a previous full search already
 * counted it for this document version; otherwise out->total is
 * BRD_FIND_TOTAL_UNKNOWN. */
bool win_edit_find_next(HWND edit, const uint8_t *pattern, uint32_t len,
                        uint32_t flags, bool backward, bool wrap,
                        bool restart, BrdFindOutcome *out);

/* Count the current query and cache the total for the pane's current hit. */
bool win_edit_find_total(HWND edit, const uint8_t *pattern, uint32_t len,
                         uint32_t flags, int32_t *out_total);

/* Same with an explicit Find in Selection range (NULL = the pane's range). */
bool win_edit_find_total_range(HWND edit, const uint8_t *pattern,
                               uint32_t len, uint32_t flags,
                               const BrdFindRange *range, int32_t *out_total);

/* Forget the pane's cached hit and total (query/flags change). */
void win_edit_find_clear(HWND edit);

/* True when the pane's fresh match spans more than one line: search has
 * a path, replace does not. */
bool win_edit_find_hit_multiline(HWND edit);

/* Search-as-you-type: forward search anchored at the start of the current
 * STREAM selection (else the caret), or at an explicit document position
 * when `anchor_row >= 0` (the seeded prefill). The current-match cache is
 * ignored so that extending the pattern keeps the same anchor. The hit is
 * applied like win_edit_find; `wrap` restarts from the document start. */
bool win_edit_find_live(HWND edit, const uint8_t *pattern, uint32_t len,
                        uint32_t flags, bool wrap, int32_t anchor_row,
                        uint32_t anchor_col, BrdFindOutcome *out);

/* Cached counter of the pane's current match: false (and zeros) when the
 * document changed since the last search. No rescan. */
bool win_edit_find_state(HWND edit, BrdFindOutcome *out);

/* Number of matches in the document (confirmation dialog). */
bool win_edit_find_count(HWND edit, const uint8_t *pattern, uint32_t len,
                         uint32_t flags, int32_t *out_count);

/* Collect the matches once; the caller frees *out_matches. Replace All
 * uses one array for the confirmation count and for the edit itself. */
bool win_edit_find_collect(HWND edit, const uint8_t *pattern, uint32_t len,
                           uint32_t flags, BrdFindMatch **out_matches,
                           int32_t *out_count);

/* Capped collect for the live highlight overlay: `range` overrides the
 * pane's Find in Selection snapshot (NULL = the whole document); the scan
 * also seeds the pane's count cache and reports the document total. The
 * caller owns *out_matches. */
bool win_edit_find_collect_capped(HWND edit, const uint8_t *pattern,
                                  uint32_t len, uint32_t flags,
                                  const BrdFindRange *range, int32_t cap,
                                  BrdFindMatch **out_matches,
                                  int32_t *out_count, int32_t *out_total);

/* The pane's current find hit (a copy), false when the document changed
 * since the search. Replace and the overlay use the same range. */
bool win_edit_find_current(HWND edit, BrdFindMatch *out);

/* Replaces the pane's find overlay; takes ownership of `matches` (freed by
 * the renderer, or here when the pane has none). `current` is copied and is
 * drawn even when it is not in the list. NULL/0 clears. */
void win_edit_set_find_matches(HWND edit, BrdFindMatch *matches,
                               int32_t count, const BrdFindMatch *current);

/* Document identity and text size for the overlay's staleness and size
 * guards; 0 when no document is installed. */
uint32_t win_edit_doc_id(HWND edit);
size_t win_edit_doc_text_bytes(HWND edit);

/* Initial pattern suggestion for the widget: a single-line STREAM
 * selection (up to 256 bytes), else the word run under the caret.
 * UTF-16, NUL-terminated; returns the unit count (0 = nothing). The
 * optional out parameters receive the byte position where the suggested
 * text starts in the document. */
size_t win_edit_find_prefill(HWND edit, WCHAR *out, size_t cap,
                             int32_t *out_row, uint32_t *out_col);

/* Find in Selection: limit this pane's searches to a stream range (the
 * widget snapshots the pane selection). NULL or active=false scans the
 * whole document; any document swap clears it. */
void win_edit_set_find_range(HWND edit, const BrdFindRange *range);
void win_edit_get_find_range(HWND edit, BrdFindRange *out);

/* Replace the pane's current match with `rep` (external UTF-8) as ONE
 * undo step, then search for the next match. Without a fresh current
 * match the call searches first (like Replace with a stale state). */
bool win_edit_replace_one(HWND edit, const uint8_t *pattern, uint32_t len,
                          uint32_t flags, const uint8_t *rep,
                          uint32_t rep_len, bool wrap, BrdFindOutcome *out);

/* Replace every match as ONE undo step and ONE cross-pane notification;
 * the confirmation is the frame's job (win_edit_find_collect supplies the
 * number). The pane selection is cleared and the caret stays mapped. */
bool win_edit_replace_all(HWND edit, const uint8_t *pattern, uint32_t len,
                          uint32_t flags, const uint8_t *rep,
                          uint32_t rep_len, int32_t *out_replaced);

/* Apply matches collected from this pane (win_edit_find_collect, same
 * document) as ONE undo step. The caller keeps ownership of the array. */
bool win_edit_replace_matches(HWND edit, const BrdFindMatch *matches,
                              int32_t count, const uint8_t *rep,
                              uint32_t rep_len, int32_t *out_replaced);

/* The frame tells the pane whether the find widget is open over it: a
 * bare Esc then leaves the match selection alone and asks the frame
 * (BRED4WM_ESCAPE) to close the widget. */
void win_edit_set_find_open(HWND edit, bool open);

/* Client-pixel rectangle of the pane's current single-line STREAM match;
 * false when there is no such selection. The find widget uses it to keep
 * itself off the match. */
bool win_edit_match_rect(HWND edit, RECT *out);