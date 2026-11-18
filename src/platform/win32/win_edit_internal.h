#pragma once
#include <windows.h>
#include <commctrl.h>
#include "win_edit.h"
#include "win_log.h"
#include "win_toast.h"
#include "platform/win32/render/win_edit_renderer.h"
#include "core/brd_grid.h"
#include "core/brd_wrap.h"
#include "core/lex/brd_lex.h"
#include "core/brd_cluster.h"
#include "core/brd_sesc.h"
#include "core/brd_word.h"
#include "core/brd_oom.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>

/* Shared between the win_edit translation units. */

#define EDIT_WND_CLASS       L"Bred4EditCtrl"
#define WHEEL_CELLS          3
#define WHEEL_LINES          3
#define V_SCROLL_MARGIN_ROWS 3
#define H_SCROLL_MARGIN_CELLS 4
/* Word wrap never packs rows tighter than this: an arbitrarily narrow pane
 * would otherwise turn a mega line into one row per cell (millions of
 * break points, long measurements). Below the floor the layout keeps this
 * width and horizontal scrolling comes back (bred3 had the same 16). */
#define WRAP_MIN_WIDTH_CELLS 16
#define UNDO_SEAL_MS         1500
#define SCAN_INTERVAL_MS     15
#define SCAN_BUDGET_MS       2.0
#define SCAN_STEP_ROWS       64
#define LEX_SCAN_CHUNK_BYTES (64u * 1024u)
#define LEX_SCAN_CHUNK_MIN       64u
#define LEX_SCAN_CALL_TARGET_MS 2.0
#define LEX_SCAN_BUDGET_MS   5.0
#define LEX_PRIME_BUDGET_MS  40.0
#define LEX_REPAIR_BUDGET_MS 3.0
#define DIAG_SCAN_BUDGET_MS   2.0
#define DIAG_PRIME_BUDGET_MS 16.0
#define DIAG_SCAN_CHUNK_BYTES (16u * 1024u)
/* Background tier-A steps stay off this long after the last input: one
 * scan_to call costs at least one row (tens of ms on heavy grammars in
 * Debug), and a tick between two Page Downs is a visible stall. Scrolling
 * uses tier B meanwhile; the watermark catches up once the user stops. */
#define LEX_INPUT_QUIET_MS   120.0
/* The 1-px scan mark repaints at most this often: draw() clears and paints
 * the whole target, so a faster cadence buys nothing. */
#define LEX_PROGRESS_REPAINT_MS 50.0
/* The full scan mark stays visible this long after the scan completes. */
#define LEX_MARK_HOLD_MS     220.0
#define WRAP_SCAN_CLUSTER_CAP 8192   /* background measure quantum */
#define AUTOSCROLL_MS        50
#define AUTOSCROLL_RATE_BASE 20.0   /* rows or cells per second at the edge */
#define AUTOSCROLL_RATE_MAX  160.0  /* cap, reached after the ramp */
#define AUTOSCROLL_RAMP_MS   800.0

enum {
    TIMER_BLINK      = 1,
    TIMER_UNDO_SEAL  = 2,
    TIMER_SCAN       = 3,
    TIMER_AUTOSCROLL = 4,
    TIMER_MARK       = 5,
};

enum { HKMOD_CTRL = 1, HKMOD_ALT = 2, HKMOD_SHIFT = 4 };

enum {
    WRAP_SYNC_WIDTH_CHANGED = 1u,
    WRAP_SYNC_CARET_VISIBLE = 2u,
};

/* Per-operation accumulator for the BRED4_PROFILE probes: the categories
 * overlap (goal includes its cell resolution, reveal includes the visual
 * mapping) — the breakdown is for attribution, not for summing. */
typedef struct {
    int           depth;
    LARGE_INTEGER t0;
    double   caret_cell_ms, goal_ms, col_ms, visual_ms, reveal_ms, measure_ms;
    unsigned caret_cell_n, goal_n, col_n, visual_n, reveal_n, measure_n;
    BrdGridWalkStats grid0;
    BrdWrapWalkStats wrap0;
} EditProf;

/* Reload As raw anchor: file offsets that survive a chain of re-decodes
 * while the caret stays where the last restore put it. */
typedef struct {
    bool     valid;
    size_t   off;
    size_t   line_off;
    bool     at_eol;
    uint8_t  affinity;
    uint32_t doc_id;
    uint32_t version;
    int32_t  row;
    int32_t  col;
} ReloadAnchorState;

typedef struct {
    const EditRendererVtbl *vt;
    EditRenderer           *renderer;
    BrdView                 view;
    BrdWrap                *wrap_layout; /* owned; view.wrap_state borrows */
    HWND                    self;
    bool    has_focus;
    bool    app_active;
    bool    headless;                   /* no real capture/focus/keys (tests) */
    bool    headless_ctrl;              /* emulated modifier state */
    bool    headless_alt;
    bool    headless_shift;
    DWORD   headless_time;              /* emulated double-click clock */
    bool    preview;                   /* preview pane: no bars/gutter   */
    bool    preview_saved_crosshair;
    bool    preview_saved_invisibles;
    bool    show_line_numbers;          /* window-wide display option     */
    int     pane;                       /* index set by win_main (log)   */
    int32_t goal_cell;                  /* no-wrap cells; wrap screen col */
    uint32_t goal_width;                /* wrap width the goal belongs to */
    int32_t anchor_row, anchor_col;     /* stream anchor, bytes          */
    int32_t banchor_row, banchor_cell;  /* block anchor corner, cells    */
    bool    dragging;
    bool    drag_block;
    bool    word_drag;
    POINT   last_cursor;
    int     autoscroll_dir;
    double  autoscroll_frac;
    LARGE_INTEGER autoscroll_last;    /* last drive time (QPC)        */
    LARGE_INTEGER autoscroll_since;   /* current direction start      */
    int     autoscroll_dir_x;
    double  autoscroll_frac_x;
    LARGE_INTEGER autoscroll_last_x;
    LARGE_INTEGER autoscroll_since_x;
    uint64_t headless_us;           /* virtual clock for headless drives */
    WCHAR   pending_high;               /* WM_CHAR high surrogate        */
    int     wheel_zoom_acc;
    int     wheel_lines_acc;
    int     wheel_cells_acc;
    bool    wrap_scan_idle;             /* no estimates left to refine     */
    bool    scan_timer_on;              /* TIMER_SCAN armed                */
    BrdTheme theme;                     /* last applied pane palette       */
    bool    theme_valid;
    unsigned lex_ticks;                 /* lex steps run (test counter)     */
    unsigned lex_invalidations;         /* lex-driven repaints (test)       */
    LARGE_INTEGER lex_mark_t0;          /* last scan-mark repaint (QPC)     */
    LARGE_INTEGER lex_mark_done_t0;     /* scan completion hold (QPC)       */
    uint32_t lex_chunk;                 /* adaptive bytes per scan_to call  */
    const void *lex_chunk_doc;          /* document the chunk was tuned for */
    uint32_t wrap_doc_id;               /* document the layout belongs to  */
    /* Top visual row pinned across a width reflow: v_scroll indexes rows
     * the new width invalidated, so it is recomputed from this anchor
     * while the scan makes the rows above exact. */
    bool     wrap_anchor;
    int      wrap_anchor_line;
    uint32_t wrap_anchor_row;
    int32_t  wrap_anchor_vrow;          /* v_scroll currently showing it   */
    /* Reload As raw anchor: the requested file offsets survive a chain of
     * re-decodes while the caret stays where the last restore put it. */
    ReloadAnchorState reload_src;
    DWORD   last_dblclk;
    /* find (M7): per-pane current match and its cached counter. The
     * pattern, options and history are frame-owned and shared by the
     * panes; a match survives closing the widget so F3 continues. */
    bool         find_open;             /* widget open over this pane       */
    bool         find_hit_valid;
    BrdFindMatch find_hit;
    uint32_t     find_hit_version;      /* content_version of the hit       */
    int32_t      find_total, find_rank; /* cached counter                   */
    /* Bracket pair (T7): cached for one caret position. */
    bool         highlight_brackets;
    bool         diag_tooltips;         /* per-type error tooltips */
    HWND         tip;
    TOOLINFOW    tip_ti;
    WCHAR        tip_text[128];
    bool         tip_active;
    bool         tip_tracking;
    int32_t      tip_row;
    uint32_t     tip_start;
    uint32_t     brk_doc_id;
    uint32_t     brk_version;
    uint32_t     brk_lex_gen;
    int32_t      brk_row, brk_col;
    uint8_t      brk_kind;
    int32_t      brk_row0, brk_col0, brk_row1, brk_col1;
    uint8_t      brk_len0, brk_len1;
    EditProf     prof;
} EditState;

/* BRED4_PROFILE probes (win_edit_view.c): the op-level pair nests; only
 * the outermost begin resets and only the outermost end logs. */
bool prof_begin(EditState *st);
void prof_end(EditState *st, const char *what, double min_ms);
bool prof_probe_begin(LARGE_INTEGER *t0);
void prof_probe_add(bool on, LARGE_INTEGER t0, double *ms, unsigned *n);

/* Functions defined in one win_edit TU and used by another. */
void win_edit_lex_quiet_reset(void);
typedef struct {
    EditState   *st;
    BrdDoc      *doc;
    BrdOpSelSnap pre;
    BrdEditInfo  del_ei;
    BrdEditInfo  del_note;
    int          r0, c0, r1, c1;
    bool         had_sel;
    bool         group_open;
    bool         del_note_valid;
    const BrdEditInfo *wrap_note;   /* overrides the layout steps */
} EditTxn;

void edit_txn_begin(EditTxn *tx, EditState *st, BrdOpSelSnap pre,
                    bool range_group, bool open_group);
bool edit_txn_delete(EditTxn *tx);
void edit_txn_end(EditTxn *tx);
void edit_txn_note_delete(EditTxn *tx);
void edit_txn_finish(EditTxn *tx, const BrdEditInfo *ins_note,
                     int nr, int nc, bool post_sel);
BrdEditInfo range_ei(int r0, int c0, int r1, int c1, bool is_insert);
BrdEditInfo range_ei_len(int r0, int c0, int r1, int c1, bool is_insert,
                         uint32_t old_len, uint32_t new_len);
bool range_insert_bytes(const BrdEditInfo *ins_ei, uint32_t *out_len);
bool win_edit_delete_selection(EditState *st);
void win_edit_after_edit(EditState *st, int new_row, int new_col);
void win_edit_notify_doc_changed(EditState *st, const BrdEditInfo *ei);
const char *pos_suffix(EditState *st, char *buf, size_t cap);
void win_edit_cmd_copy(EditState *st, bool cut);
void win_edit_cmd_paste(EditState *st);
void win_edit_cmd_paste_ex(EditState *st, bool plain);

/* BLOCK rectangle operations (win_edit_block.c). */
bool win_block_copy_text(EditState *st, uint8_t **out, uint32_t *out_len);

/* Paste clip lines over the active BLOCK: row-by-row for nrows == M or 1,
 * otherwise (or force_full) the whole fragment into every rectangle row. */
bool win_block_paste_rows(EditState *st, const uint8_t *const *rows,
                          const uint32_t *row_lens, int nrows, bool full);
bool win_block_delete(EditState *st);
bool win_block_replace(EditState *st, const uint8_t *payload, uint32_t len);
bool win_block_tab(EditState *st, bool outdent);

/* Zero-width BLOCK: one caret per row at the shared cell. */
bool win_block_is_axis(const EditState *st);
bool win_block_axis_insert(EditState *st, const uint8_t *payload,
                           uint32_t len);
bool win_block_axis_backspace(EditState *st);
bool win_block_axis_delete(EditState *st);
bool win_block_axis_enter(EditState *st);
bool win_block_collapse_to_cell(EditState *st, int32_t cell);

void get_geo(EditState *st, float *cw, float *lh, float *pl, float *pt, float *pr);float text_area_x(EditState *st, float x);
int32_t visible_rows(EditState *st);
int32_t visible_cells(EditState *st);
bool wrap_on(EditState *st);
void scan_timer_sync(EditState *st);
void lex_prime(EditState *st);
void diag_prime(EditState *st);
void win_edit_tip_hide(EditState *st);
/* Tier-A scan mark value pushed to the renderer: 0..1 progress, < 0 hidden. */
float scan_mark_progress(EditState *st);
bool wrap_ensure_layout(EditState *st);
void wrap_measure_viewport(EditState *st);
uint32_t wrap_sync_layout(EditState *st);
uint32_t wrap_caret_cell(EditState *st);
uint64_t wrap_caret_visual(EditState *st);
uint32_t edit_cell_of_col(EditState *st, int row, uint32_t col);
void note_cell_at(EditState *st, int row, uint32_t col);
void note_caret_cell(EditState *st);
void wrap_anchor_clear(EditState *st);
void wrap_anchor_reseat(EditState *st);
void wrap_anchor_apply(EditState *st);
int32_t max_scroll_h(EditState *st);
void clamp_scroll(EditState *st);
void update_scrollbar(EditState *st);
void scroll_to_rows(EditState *st, int32_t v);
void scroll_to_cells(EditState *st, int32_t h);
int col_of_cell(EditState *st, int row, int32_t cell);
float cell_of_client_x(EditState *st, float client_x);
void goal_of_caret(EditState *st);
void goal_sync_layout(EditState *st);
uint32_t caret_line_len(EditState *st);
void set_caret(EditState *st, int row, int col, bool update_goal);
void set_caret_cell(EditState *st, int row, int32_t cell, int byte_col,
                    bool update_goal);
bool caret_is_virtual(EditState *st);
bool caret_cluster_strict(EditState *st, int row, BrdGridCluster *out);
void bracket_refresh(EditState *st);
void ensure_caret_visible(EditState *st);
bool caret_in_viewport(EditState *st);
void ensure_match_visible(EditState *st);
void restart_blink(EditState *st);
void log_focus(const char *what, HWND other);
void caret_changed(EditState *st);
void finish_caret(EditState *st);
void drop_block(EditState *st);
void block_set_active(EditState *st, int row, int32_t cell);
BrdOpSelSnap sel_snap_of(const EditState *st);
bool win_sel_snap_has_sel(const BrdOpSelSnap *s);
void restore_sel_state(EditState *st, const BrdOpSelSnap *s);
void wrap_note_edit(EditState *st, const BrdEditInfo *ei);
/* Drops the rows a document edit touched from the pane's row cache. */
void win_edit_invalidate_edit_rows(EditState *st, const BrdEditInfo *ei);
/* Row range of an edit chain (first = INT_MAX, last = -1 when empty). */
void win_edit_edit_rows_range(const BrdEditInfo *ei, int *first, int *last);
bool exec_hotkey(EditState *st, UINT vk, bool ctrl, bool alt, bool shift);
void handle_tab(EditState *st, bool shift);
int line_len_of(EditState *st, int row);
void word_move(EditState *st, int dir, int *row, int *col);
void exec_move(EditState *st, WinEditCmd cmd, bool extend);
void exec_block_move(EditState *st, WinEditCmd cmd, bool extend);
void type_cp(EditState *st, uint32_t cp);
void type_enter(EditState *st);
void edit_exec(EditState *st, WinEditCmd cmd, bool extend);
const char *pos_suffix(EditState *st, char *buf, size_t cap);
LRESULT CALLBACK edit_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp);
void kill_seal(EditState *st);

