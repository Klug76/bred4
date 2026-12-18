#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_doc.h"
#include "brd_save.h"
#include "brd_search.h"
#include "brd_view.h"
#include "brd_view_persist.h"
#include "brd_wrap.h"

/*
 * brd_edit_state.h — portable editing state machine over BrdDoc/BrdView:
 * caret placement (bytes and cells), movement, stream selection, the
 * sticky goal column, reveal/clamp scroll math. One module for every
 * platform layer (Win32, macOS, TTY); ported from the Win32 edit layer
 * with the renderer-vtable seams replaced by the doc's deriv map and viewport sizes passed in as arguments. The platform
 * keeps key tables, IME, timers, the OS clipboard, file IO and render.
 * Design: docs/notes/design_edit_state_core_2026-11-20.md.
 */

typedef struct {
    int32_t rows;   /* visible rows (win visible_rows convention)      */
    int32_t cells;  /* visible cells (win visible_cells = floor+1)     */
} BrdEditViewport;

typedef struct {
    void *ud;
    void (*on_caret)(void *ud);  /* status bar / repaint; NULL = silent */
    /* fan-out of one edit transaction to sibling panes (win
     * BRED4WM_DOC_CHANGED); the note is valid only during the call */
    void (*on_doc_note)(void *ud, const BrdEditNote *note);
    /* Clipboard backend (win: CF_UNICODETEXT + markers; TTY: OSC 52 /
     * pbcopy; mac: NSPasteboard). NULL = no clipboard. get returns
     * malloc'd EXTERNAL bytes (brd_edit_paste_bytes sanitizes them)
     * the caller frees (false = nothing to paste; true with len 0 =
     * an empty clip) and the column marker flag. set receives internal
     * bytes and returns false when packing failed (cut must then keep
     * its selection). */
    bool (*clip_get)(void *ud, uint8_t **out_bytes, uint32_t *out_len,
                     bool *out_column);
    bool (*clip_set)(void *ud, const uint8_t *bytes, uint32_t len,
                     bool column);
} BrdEditEnv;

typedef struct {
    BrdView view;              /* portable core state (brd_view.h)     */
    BrdWrap *wrap_layout;      /* owned; view.wrap_state borrows it    */
    int32_t  goal_cell;        /* sticky vertical goal, in cells       */
    uint32_t goal_width;       /* wrap width the goal was derived at   */
    int32_t  anchor_row, anchor_col;     /* stream anchor, bytes       */
    int32_t  banchor_row, banchor_cell;  /* block anchor (T12; T1.3)   */
    uint8_t  drag_mode;                  /* BrdEditDragMode; 0 = none  */
    /* Bracket pair cache (T7): rebuilt on caret moves; the highlight
     * gate (enabled, focused) stays platform-side. */
    uint32_t brk_doc_id, brk_version, brk_lex_gen;
    int32_t  brk_row, brk_col;
    /* Wrap ownership (T1.4, port of win_edit_view.c): the anchor pins
     * the viewport top while the background scan turns estimates above
     * it into exact row counts. */
    uint32_t wrap_doc_id;      /* doc_id the layout was last reset on   */
    bool     wrap_scan_idle;   /* every estimate became exact          */
    bool     wrap_anchor;
    int32_t  wrap_anchor_line, wrap_anchor_row, wrap_anchor_vrow;
    /* Undo seal: armed by every caret change (win UNDO_SEAL_MS 1500),
     * fired by brd_edit_tick; a doc switch does NOT disarm (win parity). */
    bool     seal_armed;
    uint64_t seal_deadline;
    /* Two-stage Home/End under wrap (§4): armed when the move landed on
     * the visual row boundary; the repeat goes to the real line edge.
     * Cleared by any other move, edit, or caret set. */
    bool     line_end_armed, line_start_armed;
    /* Last applied search hit (win find_hit/find_total/find_rank); stale
     * once the doc version moves on. The total is valid only for the
     * document version it was counted on: a fast navigation keeps it when
     * the version matches, otherwise it reports BRD_FIND_TOTAL_UNKNOWN. */
    BrdFindMatch find_hit;
    int32_t  find_total, find_rank;
    uint32_t find_hit_version, find_hit_doc_id;
    uint32_t find_total_version, find_total_doc_id;
    bool     find_hit_valid;
    bool     find_total_valid;
    /* Range-relative count cache keyed by the whole query identity; the
     * explicit clears below drop it with the hit/total. */
    BrdFindCountCache find_count_cache;
    /* Sticky raw-file anchor of the last reload restore (win
     * ReloadAnchorState): capture uses it while doc/caret stay put. */
    bool     reload_valid;
    uint64_t reload_off, reload_line_off;
    bool     reload_at_eol;
    uint8_t  reload_affinity;
    uint32_t reload_doc_id, reload_version;
    int32_t  reload_row, reload_col;
    /* EOL written between block-copy rows (win joins with CRLF; mac with
     * LF — the T5 divergence). Stream copies keep each line's own EOL. */
    BrdEol   clip_eol;
    /* Pane gates: brackets are rebuilt only while enabled and focused
     * (win has_focus/highlight_brackets); wrap_sync reports
     * CARET_VISIBLE only for a focused pane. */
    bool     focused;
    bool     brackets_enabled;
    BrdEditEnv env;
} BrdEditState;

typedef enum {
    BRD_EDIT_MOVE_NONE = 0,
    BRD_EDIT_MOVE_CHAR_LEFT, BRD_EDIT_MOVE_CHAR_RIGHT,
    BRD_EDIT_MOVE_WORD_LEFT, BRD_EDIT_MOVE_WORD_RIGHT,
    BRD_EDIT_MOVE_LINE_UP, BRD_EDIT_MOVE_LINE_DOWN,
    BRD_EDIT_MOVE_PAGE_UP, BRD_EDIT_MOVE_PAGE_DOWN,
    BRD_EDIT_MOVE_LINE_START, BRD_EDIT_MOVE_LINE_END,
    BRD_EDIT_MOVE_DOC_START, BRD_EDIT_MOVE_DOC_END,
    BRD_EDIT_MOVE_SCREEN_TOP, BRD_EDIT_MOVE_SCREEN_BOTTOM,
    BRD_EDIT_MOVE_SELECT_ALL, BRD_EDIT_MOVE_CLEAR_SELECTION,
    BRD_EDIT_MOVE_BLOCK_CHAR_LEFT, BRD_EDIT_MOVE_BLOCK_CHAR_RIGHT,
    BRD_EDIT_MOVE_BLOCK_LINE_UP, BRD_EDIT_MOVE_BLOCK_LINE_DOWN,
    BRD_EDIT_MOVE_BLOCK_PAGE_UP, BRD_EDIT_MOVE_BLOCK_PAGE_DOWN
} BrdEditMove;

/* init zeroes the state, resets scroll/caret, derives the goal and
 * refreshes the bracket cache; env may be NULL (no notify). */
void brd_edit_state_init(BrdEditState *st, BrdDoc *doc,
                         const BrdEditEnv *env);
/* destroys the owned wrap layout; the borrowed BrdDoc stays untouched. */
void brd_edit_state_close(BrdEditState *st);

/* One movement command; false when cmd is not a movement. extend grows
 * the stream selection from the anchor instead of collapsing it. Every
 * caret change re-arms the undo seal at now_us + 1500 ms. */
bool brd_edit_move(BrdEditState *st, BrdEditMove cmd, bool extend,
                   uint64_t now_us, const BrdEditViewport *vp);

void brd_edit_set_caret(BrdEditState *st, int row, int col,
                        bool update_goal);
/* Position by CELL (may sit past EOL with vspace); byte_col >= 0 pins a
 * known byte and skips the cell→byte walk. False = refused: a stale
 * mega-line cell neither the byte column nor the goal window resolves;
 * the caret is untouched. */
bool brd_edit_set_caret_cell(BrdEditState *st, int row, int32_t cell,
                             int byte_col, bool update_goal);

/* Go to Line (win parity): caret to the start of `line` (1-based), the
 * stream/BLOCK selection, both anchors and the sticky goal drop. */
void brd_edit_goto_line(BrdEditState *st, int line, uint64_t now_us,
                        const BrdEditViewport *vp);

/* clamp + reveal + seal re-arm + the on_caret notify; the platform adds
 * its own scrollbar/blink handling on top. */
void brd_edit_finish_caret(BrdEditState *st, const BrdEditViewport *vp,
                           uint64_t now_us);

/* The owned wrap layout: tests (and T1.4 wrap management) configure the
 * width through brd_wrap_* directly. */
BrdWrap *brd_edit_wrap(BrdEditState *st);

int32_t brd_edit_goal(const BrdEditState *st);

/* Re-derive the sticky goal from the caret (win goal_of_caret): BLOCK
 * keeps the corner cell, wrap uses the screen column of the visual row.
 * The caret setters already do this; platform paths that write the view
 * fields directly (drag, block corner) call it explicitly. */
void brd_edit_goal_sync(BrdEditState *st);

/* ── scroll (T5.2a) ─────────────────────────────────────────────────── */

/* Maximum scroll for the viewport (win_edit_view.c math): zero while the
 * content fits, the scroll margins appear only once scrolling is
 * possible. */
int32_t brd_edit_max_scroll_v(const BrdEditState *st,
                              const BrdEditViewport *vp);
int32_t brd_edit_max_scroll_h(const BrdEditState *st,
                              const BrdEditViewport *vp);

/* Clamp both axes into range. */
void brd_edit_clamp_scroll(BrdEditState *st, const BrdEditViewport *vp);

/* Move one axis, clamped; rows reseats the wrap anchor and measures the
 * viewport. The platform updates its scrollbar and paint. */
void brd_edit_scroll_to_rows(BrdEditState *st, int32_t rows,
                             const BrdEditViewport *vp);
void brd_edit_scroll_to_cells(BrdEditState *st, int32_t cells,
                              const BrdEditViewport *vp);

/* Set both axes (scrollbar drag/wheel); the pair is clamped after the
 * move. With wrap on the vertical value is a visual row, otherwise a
 * logical one. */
void brd_edit_set_scroll(BrdEditState *st, int32_t rows, int32_t cells,
                         const BrdEditViewport *vp);

/* Reveal without the clamp (win ensure_caret_visible): scrollbar/zoom
 * paths that already clamped in place use this; layout paths use
 * brd_edit_reveal_caret. */
void brd_edit_ensure_caret_visible(BrdEditState *st,
                                   const BrdEditViewport *vp);

/* The caret lies inside the viewport with the current metrics (zoom and
 * resize sample this before the metrics change). */
bool brd_edit_caret_in_viewport(const BrdEditState *st,
                                const BrdEditViewport *vp);

/* ── view entry (T5.2a) ─────────────────────────────────────────────── */

/* Restore a pane view snapshot (Reload As/MRU): display flags stay, the
 * selection drops, the caret/scroll are clamped into the new geometry. */
void brd_edit_restore_view(BrdEditState *st, const BrdView *snapshot,
                           const BrdEditViewport *vp);
void brd_edit_restore_view_at_cell(BrdEditState *st,
                                   const BrdView *snapshot,
                                   int32_t caret_cell,
                                   const BrdEditViewport *vp);

/* Split-copy: the portable state of a sibling pane on the same document
 * (view with its selection, anchors, goal). Display flags stay the
 * destination's. */
bool brd_edit_copy_view_from(BrdEditState *dst, const BrdEditState *src,
                             const BrdEditViewport *vp);

/* Point the machine at another document (Reload/New/MRU): display flags
 * and the wrap mode stay, caret/scroll/selection/anchors reset, the wrap
 * layout is rebuilt for the new doc (wrap drops when it cannot). */
void brd_edit_swap_doc(BrdEditState *st, BrdDoc *doc,
                       const BrdEditViewport *vp);

/* ── mouse selection (T5.2a) ────────────────────────────────────────── */

/* A platform hit-test result: the logical row and byte column are
 * authoritative, `cell` is the visual cell when the platform resolved
 * one (no wrap), `affinity` carries the wrapped-row edge (START/END). */
typedef struct {
    int32_t row;
    int32_t col;
    int32_t cell;
    uint8_t affinity;
} BrdEditHit;

typedef enum {
    BRD_EDIT_CLICK = 0,       /* plain: caret, fresh anchors            */
    BRD_EDIT_CLICK_EXTEND,    /* shift: extend stream/block             */
    BRD_EDIT_CLICK_BLOCK,     /* alt: start a block (refused under wrap) */
    BRD_EDIT_CLICK_WORD,      /* double: word, the drag expands words   */
    BRD_EDIT_CLICK_LINE       /* triple: the whole logical line         */
} BrdEditClick;

/* Mouse-down entry: place the caret/selection, arm the drag and finish
 * the caret (clamp+reveal+seal+notify). false when the kind is not
 * available (block under wrap). */
bool brd_edit_click(BrdEditState *st, BrdEditClick kind,
                    const BrdEditHit *hit, uint64_t now_us,
                    const BrdEditViewport *vp);

/* Mouse-move entry: extends from the click anchor (block rectangle,
 * word run or stream span). Scroll reveal stays platform-side (drag
 * autoscroll); the caret/notify only. */
void brd_edit_drag_to(BrdEditState *st, const BrdEditHit *hit,
                      uint64_t now_us, const BrdEditViewport *vp);

/* Button-up/capture-lost: the selection stays, the drag disarms. */
void brd_edit_drag_end(BrdEditState *st);

/* Whether a click armed a drag (platform gates mouse-move/capture-lost). */
bool brd_edit_drag_active(const BrdEditState *st);

/* Block selection entry (Alt+click): clears the selection, anchors at
 * (row, cell) and arms the block drag. Refused under wrap. */
bool brd_edit_begin_block(BrdEditState *st, int row, int32_t cell);

/* Move the block's active corner; false when no block drag is armed. */
bool brd_edit_extend_block(BrdEditState *st, int row, int32_t cell);

/* Drop a BLOCK selection to the caret (win parity: caret_cell resets). */
void brd_edit_drop_block(BrdEditState *st);

/* The block is a zero-width vertical axis (one cell column). */
bool brd_edit_block_is_axis(const BrdEditState *st);

/* ── editing (T1.2) ─────────────────────────────────────────────────── */

typedef enum {
    BRD_EDIT_CMD_NONE = 0,
    BRD_EDIT_CMD_DELETE_BACK, BRD_EDIT_CMD_DELETE_FWD,
    BRD_EDIT_CMD_DELETE_WORD_BACK, BRD_EDIT_CMD_DELETE_WORD_FWD,
    BRD_EDIT_CMD_DELETE_LINE,
    BRD_EDIT_CMD_UNDO, BRD_EDIT_CMD_REDO,
    BRD_EDIT_CMD_INDENT, BRD_EDIT_CMD_OUTDENT,
    BRD_EDIT_CMD_CONVERT_SPACES, BRD_EDIT_CMD_CONVERT_TABS,
    BRD_EDIT_CMD_TRIM_TRAILING,
    BRD_EDIT_CMD_TOGGLE_OVERWRITE,
    BRD_EDIT_CMD_NEXT_UNDECODABLE, BRD_EDIT_CMD_PREV_UNDECODABLE,
    BRD_EDIT_CMD_SCROLL_LINE_UP, BRD_EDIT_CMD_SCROLL_LINE_DOWN,
    BRD_EDIT_CMD_SCROLL_PAGE_UP, BRD_EDIT_CMD_SCROLL_PAGE_DOWN,
    BRD_EDIT_CMD_SCROLL_CHAR_LEFT, BRD_EDIT_CMD_SCROLL_CHAR_RIGHT,
    BRD_EDIT_CMD_NEXT_ERROR, BRD_EDIT_CMD_PREV_ERROR
} BrdEditCmd;

/* One editing command; false when refused (nothing to do or an edit
 * failed). Scroll commands move only the viewport (the caret, the seal
 * and the on_caret notify stay); NEXT/PREV_ERROR jump to the next
 * diagnostic span and select it (false = no diagnostics found). */
bool brd_edit_cmd(BrdEditState *st, BrdEditCmd cmd, uint64_t now_us,
                  const BrdEditViewport *vp);

/* Type an external UTF-8 string: CR/CRLF/LF become Enter commands, tab
 * becomes the tab command, C0/DEL codepoints are dropped, the rest is
 * typed (mac insertText semantics; win assembles the same stream from
 * WM_CHAR). */
bool brd_edit_text(BrdEditState *st, const uint8_t *utf8, uint32_t len,
                   uint64_t now_us, const BrdEditViewport *vp);

/* Type one codepoint (win WM_CHAR; UTF-16 surrogates are assembled by
 * the platform) — the same command stream as brd_edit_text. */
bool brd_edit_codepoint(BrdEditState *st, uint32_t cp, uint64_t now_us,
                        const BrdEditViewport *vp);

/* Type a whole UTF-8 payload into a BLOCK selection: one edit per row
 * (axis: one insert on every row, the axis advances by the payload). A
 * platform chunk (IME commit, dictation) must not be split into
 * codepoints here: the first one replaces the rectangle and clears the
 * BLOCK, the rest would land as stream text. */
bool brd_edit_block_insert(BrdEditState *st, const uint8_t *utf8,
                           uint32_t len, uint64_t now_us,
                           const BrdEditViewport *vp);

/* Enter/Return (win type_enter / mac insertNewline). */
bool brd_edit_enter(BrdEditState *st, uint64_t now_us,
                    const BrdEditViewport *vp);

/* The Tab key: plain insert (or the block/axis/indent-zone paths), with
 * shift → outdent (indent zone / block outdent / plain outdent). */
bool brd_edit_tab(BrdEditState *st, bool shift, uint64_t now_us,
                  const BrdEditViewport *vp);

/* Platform timer tick: fires the undo seal when its deadline passed. */
void brd_edit_tick(BrdEditState *st, uint64_t now_us);

/* Dirty is state identity: after a save/load it compares the current
 * history state id with the stamped baseline, so undo/redo back to it is
 * clean; before the first save/load (untitled, recovery) the sticky
 * content_version rule stays. The platform owns saved_once. */
bool brd_edit_dirty(const BrdDoc *doc, bool saved_once);

/* Save baseline: stamp the current state id and seal the history so text
 * typed right after the save starts a new undo entry and the saved state
 * stays one undo away. */
void brd_doc_mark_saved(BrdDoc *doc);

/* Load baseline for a pathful document: stamp the current state id
 * without sealing (the history is empty). Untitled and recovery keep
 * has_saved == false and stay sticky until the first save. */
void brd_doc_mark_loaded(BrdDoc *doc);

/* Sibling-pane path of an edit notification (win BRED4WM_DOC_APPLY):
 * realign the wrap layout, remap caret/selection through the steps,
 * re-derive the goal, refresh brackets, clamp the scroll. */
void brd_edit_apply_foreign(BrdEditState *st, const BrdEditNote *note,
                            const BrdEditViewport *vp);

/* Selection snapshot for undo groups begun by the platform (IME
 * composition, replace): the same layout the core edit machine records,
 * so the core undo path restores it. restore returns false when the
 * snapshot carries no selection — the caller keeps its own caret
 * fallback. */
void brd_edit_sel_snap(const BrdEditState *st, BrdOpSelSnap *out);
bool brd_edit_sel_restore(BrdEditState *st, const BrdOpSelSnap *snap);

/* ── wrap management (T1.4) ─────────────────────────────────────────── */

#define BRD_EDIT_WRAP_MIN_WIDTH_CELLS 16   /* win WRAP_MIN_WIDTH_CELLS */

#define BRD_EDIT_WRAP_SYNC_WIDTH_CHANGED 1u
#define BRD_EDIT_WRAP_SYNC_CARET_VISIBLE 2u

/* Toggle soft wrap (win win_edit_set_wrap): false when refused (no doc,
 * OOM). on: the BLOCK selection drops (unavailable under wrap), a
 * stream selection survives, the top logical line becomes the top
 * visual row; off: the top visual row becomes the top logical line.
 * A caret outside the viewport stays there; an on-screen caret is
 * revealed again. Does not arm the undo seal (a toggle is not an edit). */
bool brd_edit_set_wrap(BrdEditState *st, bool on, const BrdEditViewport *vp);

/* Reconcile the owned layout with the viewport/doc after a resize, a
 * doc switch or an edit (win wrap_sync_layout): re-measures at the new
 * width and keeps the viewport content pinned by the anchor. Returns
 * BRD_EDIT_WRAP_SYNC_* flags; CARET_VISIBLE is reported only for a
 * focused pane (win has_focus). */
uint32_t brd_edit_wrap_sync(BrdEditState *st, const BrdEditViewport *vp);

/* Move the scroll so the caret is inside the viewport. For platform
 * layout paths (resize, gutter growth): no undo seal, no caret hook. */
void brd_edit_reveal_caret(BrdEditState *st, const BrdEditViewport *vp);

/* One background scan quantum (the wrap part of the win scan tick):
 * reseat a stale anchor, run one brd_wrap_scan_step (done →
 * wrap_scan_idle), apply the anchor, clamp; without wrap one
 * brd_doc_max_cells_scan_step. true when a step ran; the platform
 * loops the call inside its own time budget. */
bool brd_edit_scan_step(BrdEditState *st, const BrdEditViewport *vp);

/* The owned wrap layout still has estimates to refine (platform scan
 * timer, progress mark). False without wrap. */
bool brd_edit_wrap_scan_pending(const BrdEditState *st);

/* Realign the wrap layout after a document edit made outside the core
 * machine (the platform replace path): the same step mapping the edit
 * paths use, without touching the caret/selection. */
void brd_edit_wrap_note(BrdEditState *st, const BrdEditInfo *ei);

/* Snap a byte column onto a cluster boundary of the current wrap layout
 * (win snap_col_here): the line is measured and its break map seeded, so
 * the following caret placement does not rescan it. Falls back to the
 * plain doc snap without wrap. */
int brd_edit_snap_col(BrdEditState *st, const BrdEditViewport *vp,
                      int row, uint32_t col);

/* ── env setters (T5.2a) ────────────────────────────────────────────── */

/* EOL written between block-copy rows (win CRLF, mac LF). */
void brd_edit_set_clip_eol(BrdEditState *st, BrdEol eol);

/* Virtual space toggle: turning it off drops the past-EOL cell back to
 * the byte caret, then the scroll clamps (reveal only for a focused pane
 * whose caret was on screen). */
void brd_edit_set_vspace(BrdEditState *st, bool on,
                         const BrdEditViewport *vp);

/* Pane focus: brackets are cleared while unfocused and rebuilt on
 * return (a search may have moved the caret); wrap_sync reports
 * CARET_VISIBLE only for a focused pane. */
void brd_edit_set_focus(BrdEditState *st, bool focused);

/* Bracket-pair highlighting setting (win highlight_brackets). */
void brd_edit_set_highlight_brackets(BrdEditState *st, bool on);

/* Rebuild the bracket pair cache now (win bracket_refresh): the platform
 * calls it after a lex generation change; focus and the setters already
 * refresh on their own. */
void brd_edit_refresh_brackets(BrdEditState *st);

/* ── view persist (T1.4) ────────────────────────────────────────────── */

/* Fill `out` from the view (win win_edit_capture_persist): caret,
 * cell (when resolvable), affinity, scroll, the at-EOL fact and, when
 * `disk_opts` names the file the doc was loaded from, the raw-file
 * source anchor. */
bool brd_edit_capture_persist(BrdEditState *st,
                              const BrdSaveOpts *disk_opts,
                              BrdViewPersist *out);

/* Apply a persisted view (win win_edit_restore_view_persist): the
 * source anchor wins when the doc still has its file; otherwise the
 * cell (no wrap, vspace) or the byte caret. Does not arm the undo
 * seal and does not notify (a restore is not an edit). */
bool brd_edit_restore_persist(BrdEditState *st, const BrdViewPersist *p,
                              const BrdEditViewport *vp);

/* Reload path (win_edit_capture_reload_anchor): capture the view and,
 * while the caret still sits where the last reload landed, replace the
 * source anchor with the sticky one. out_sticky (nullable) reports
 * which source was used. */
bool brd_edit_capture_reload(BrdEditState *st, const BrdSaveOpts *disk_opts,
                             BrdViewPersist *out, bool *out_sticky);

/* Restore after a doc reload: the source anchor wins, then a matching
 * virtual cell; the landed point becomes sticky for the next capture
 * (win_edit_restore_reload_anchor). */
void brd_edit_restore_reload(BrdEditState *st, const BrdViewPersist *p,
                             const BrdEditViewport *vp);

/* Drop the sticky reload anchor (save target changed). */
void brd_edit_reload_anchor_clear(BrdEditState *st);

/* ── clipboard engine (T1.3) ────────────────────────────────────────── */

/* Advisory gate for Copy/Cut menus: a selection exists, and a block
 * selection spans at least one column. */
bool brd_edit_can_copy(const BrdEditState *st);

/* Copy the active selection (stream: each line keeps its own EOL; block:
 * the cell rectangle with the E3/E4 rules, rows joined with clip_eol).
 * Returns malloc'd internal bytes the caller frees; out_column carries
 * the block marker for the platform packaging. */
bool brd_edit_copy(BrdEditState *st, uint8_t **out_bytes, uint32_t *out_len,
                   bool *out_column);

/* Copy + delete the selection (one command). */
bool brd_edit_cut(BrdEditState *st, uint64_t now_us,
                  const BrdEditViewport *vp);

/* Paste from the env clipboard backend; plain forces the full-duplicate
 * block path and ignores the column marker. */
bool brd_edit_paste(BrdEditState *st, bool plain, uint64_t now_us,
                    const BrdEditViewport *vp);

/* Paste the given internal bytes (sanitized: escapes/malformed → U+FFFD,
 * like the OS conversion both GUI platforms do). Dispatch: BLOCK
 * selection → N==M / N==1 row-wise, N≠M full duplicate; column marker →
 * column insert; else the stream paste (+ the indent conversion as a
 * second undo record). */
bool brd_edit_paste_bytes(BrdEditState *st, const uint8_t *bytes,
                          uint32_t len, bool column, bool plain,
                          uint64_t now_us, const BrdEditViewport *vp);

/* Checks the piece-blob budget: `total = 4 + 5*nseg + pads + sum_len` must
 * fit uint32 (the blob format) and the text part (`sum_len + pads`) must fit
 * the document cap. Fills `out_total` when non-NULL. */
bool brd_edit_paste_blob_fits(uint32_t nseg, uint64_t sum_len, uint64_t pads,
                              uint64_t *out_total);

/* ── find / match reveal (T5.2a) ────────────────────────────────────── */

typedef struct {
    bool    found;
    int32_t total;   /* matches in the document                       */
    int32_t rank;    /* 1-based index of the applied hit; 0 = none    */
} BrdEditFind;

/* Apply one search hit (win find_run tail): the BLOCK selection drops,
 * the caret lands on the far edge of the search direction, the match is
 * selected and revealed. */
void brd_edit_select_match(BrdEditState *st, const BrdFindMatch *hit,
                           bool backward, uint64_t now_us,
                           const BrdEditViewport *vp);

/* Search and apply. `q` must be sanitized internal bytes
 * (brd_sesc_sanitize_external). The win next/previous rule: a fresh hit
 * containing the caret continues after/before it; `restart` starts from
 * the hit itself. The hit/total/rank stay in the state for
 * brd_edit_find_state and F3/Shift+F3. */
bool brd_edit_find(BrdEditState *st, const BrdFindQuery *q, bool backward,
                   bool wrap, bool restart, uint64_t now_us,
                   const BrdEditViewport *vp, BrdEditFind *out);

/* Navigation fast path: the same hit and rank as brd_edit_find, but the
 * document-wide total is not computed. out->total is the cached total
 * while its document version is still current, otherwise
 * BRD_FIND_TOTAL_UNKNOWN. Pair with brd_edit_find_total. */
bool brd_edit_find_next(BrdEditState *st, const BrdFindQuery *q, bool backward,
                        bool wrap, bool restart, uint64_t now_us,
                        const BrdEditViewport *vp, BrdEditFind *out);

/* Document-wide count for the query that produced the current hit; the
 * total is cached in the state when that hit is still fresh. The cache
 * key is the whole query identity, so a repeated call skips the scan. */
bool brd_edit_find_total(BrdEditState *st, const BrdFindQuery *q,
                         int32_t *out_total);

/* Capped collect for the highlight list; the scan also seeds the count
 * cache with the exact total it produced. */
bool brd_edit_find_collect(BrdEditState *st, const BrdFindQuery *q,
                           int32_t cap, BrdFindMatch **out_matches,
                           int32_t *out_count, int32_t *out_total);

/* Incremental search from an explicit anchor; anchor_row < 0 = the
 * stream selection start or the caret (win_edit_find_live). */
bool brd_edit_find_live(BrdEditState *st, const BrdFindQuery *q, bool wrap,
                        int32_t anchor_row, uint32_t anchor_col,
                        uint64_t now_us, const BrdEditViewport *vp,
                        BrdEditFind *out);

/* The last hit while the document version still matches it. */
bool brd_edit_find_state(const BrdEditState *st, BrdEditFind *out);
const BrdFindMatch *brd_edit_find_hit(const BrdEditState *st);

/* Forget the cached hit and total. A successful edit makes them stale by
 * content version anyway; the platform replace-failure and query-change
 * paths need it explicitly. */
void brd_edit_find_clear(BrdEditState *st);

/* Forget only the cached total: the search options changed, but the hit
 * can stay for a restart re-evaluation. */
void brd_edit_find_total_clear(BrdEditState *st);

/* Reveal the current single-line selection as a search match (win
 * ensure_match_visible): the whole match when it fits, otherwise the
 * caret plus the peek window. Called after finish_caret. */
void brd_edit_reveal_match(BrdEditState *st, const BrdEditViewport *vp);
