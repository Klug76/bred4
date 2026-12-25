#pragma once
#include <windows.h>
#include <commctrl.h>
#include "win_edit.h"
#include "win_log.h"
#include "platform/win32/render/win_edit_renderer.h"
#include "core/brd_edit_state.h"
#include "core/brd_oom.h"
#include "core/brd_grid.h"
#include "core/brd_wrap.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* Shared between the win_edit translation units. */

#define EDIT_WND_CLASS       L"Bred4EditCtrl"
#define WHEEL_CELLS          3
#define WHEEL_LINES          3
#define UNDO_SEAL_MS         1500
#define SCAN_INTERVAL_MS     15
#define SCAN_BUDGET_MS       2.0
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

typedef struct {
    const EditRendererVtbl *vt;
    EditRenderer           *renderer;
    BrdEditState            core;
    HWND                    self;
    BrdOomKind              oom_kind;   /* last edit-failure notice */
    uint64_t                oom_us;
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
    bool    focus_reveal;               /* caret was on screen at focus loss */
    int     pane;                       /* index set by win_main (log)   */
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
    bool    scan_timer_on;              /* TIMER_SCAN armed                */
    BrdTheme theme;                     /* last applied pane palette       */
    bool    theme_valid;
    unsigned lex_ticks;                 /* lex steps run (test counter)     */
    unsigned lex_invalidations;         /* lex-driven repaints (test)       */
    LARGE_INTEGER lex_mark_t0;          /* last scan-mark repaint (QPC)     */
    LARGE_INTEGER lex_mark_done_t0;     /* scan completion hold (QPC)       */
    uint32_t lex_chunk;                 /* adaptive bytes per scan_to call  */
    const void *lex_chunk_doc;          /* document the chunk was tuned for */
    DWORD   last_dblclk;
    /* find (M7): the widget is per-pane; pattern, options, history and the
     * applied hit live in the frame and core state. */
    bool         find_open;             /* widget open over this pane       */
    BrdFindRange find_range;            /* Find in Selection snapshot       */
    int32_t      find_overlay_count;    /* test mirror of the renderer list */
    BrdFindMatch find_overlay_current;
    bool         find_overlay_has_current;
    uint64_t     find_query_hash;       /* sanitized pattern                */
    uint32_t     find_query_flags;
    bool         find_query_valid;
    bool         find_flags_valid;
    bool         diag_tooltips;         /* per-type error tooltips */
    HWND         tip;
    TOOLINFOW    tip_ti;
    WCHAR        tip_text[128];
    bool         tip_active;
    bool         tip_tracking;
    int32_t      tip_row;
    uint32_t     tip_start;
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
/* Core-state shell: init with the platform env (caret/notify hooks). */
void win_edit_state_init(EditState *st);
uint64_t win_edit_now_us(EditState *st);
/* Toast the first unrecovered OOM report since mark; true when a report
 * existed (even if the same notice is still on screen). */
bool win_edit_note_failure(EditState *st, uint64_t mark);
/* Reveal/scroll viewport convention (cells = floor + 1). Not for the
 * wrap layout width: that stays win's floor (visible_cells - 1). */
BrdEditViewport win_edit_viewport(EditState *st);
/* Layout convention (cells = floor) for the core wrap management. */
BrdEditViewport win_edit_wrap_viewport(EditState *st);
BrdEditInfo range_ei(int r0, int c0, int r1, int c1, bool is_insert);
BrdEditInfo range_ei_len(int r0, int c0, int r1, int c1, bool is_insert,
                         uint32_t old_len, uint32_t new_len);
const char *pos_suffix(EditState *st, char *buf, size_t cap);
void win_edit_cmd_copy(EditState *st, bool cut);
void win_edit_cmd_paste(EditState *st);
void win_edit_cmd_paste_ex(EditState *st, bool plain);
/* Clipboard backend for BrdEditEnv (fake store or the Win32 clipboard). */
bool win_edit_clip_get(void *ud, uint8_t **out_bytes, uint32_t *out_len,
                       bool *out_column);
bool win_edit_clip_set(void *ud, const uint8_t *bytes, uint32_t len,
                       bool column);
/* Clipboard size guard: `bytes` is GlobalSize, `chars` its UTF-16 units. */
bool win_clip_paste_size_ok(size_t chars, size_t bytes);

/* Mouse capture with a logical owner so headless tests can observe it. */
void win_edit_capture_set(HWND wnd, bool headless);
void win_edit_capture_release(HWND wnd, bool headless);

void get_geo(EditState *st, float *cw, float *lh, float *pl, float *pt,
             float *pr);
float text_area_x(EditState *st, float x);
int32_t visible_rows(EditState *st);
int32_t visible_cells(EditState *st);
bool wrap_on(EditState *st);
void scan_timer_sync(EditState *st);
void lex_prime(EditState *st);
void diag_prime(EditState *st);
void win_edit_tip_hide(EditState *st);
/* Tier-A scan mark value pushed to the renderer: 0..1 progress, < 0 hidden. */
float scan_mark_progress(EditState *st);
uint32_t wrap_sync_layout(EditState *st);
uint32_t wrap_caret_cell(EditState *st);
uint64_t wrap_caret_visual(EditState *st);
uint32_t edit_cell_of_col(EditState *st, int row, uint32_t col);
int32_t max_scroll_h(EditState *st);
void clamp_scroll(EditState *st);
void update_scrollbar(EditState *st);
void scroll_to_rows(EditState *st, int32_t v);
void scroll_to_cells(EditState *st, int32_t h);
int col_of_cell(EditState *st, int row, int32_t cell);
double cell_of_client_x(EditState *st, double client_x);
void ensure_caret_visible(EditState *st);
bool caret_in_viewport(EditState *st);
bool caret_row_in_viewport(EditState *st);
void restart_blink(EditState *st);
void restart_seal_timer(EditState *st);
void log_focus(const char *what, HWND other);
void finish_caret(EditState *st);
void wrap_note_edit(EditState *st, const BrdEditInfo *ei);
/* Drops the rows a document edit touched from the pane's row cache. */
void win_edit_invalidate_edit_rows(EditState *st, const BrdEditInfo *ei);
/* Row range of an edit chain (first = INT_MAX, last = -1 when empty). */
void win_edit_edit_rows_range(const BrdEditInfo *ei, int *first, int *last);
bool exec_hotkey(EditState *st, UINT vk, bool ctrl, bool alt, bool shift);
void edit_exec(EditState *st, WinEditCmd cmd, bool extend);
LRESULT CALLBACK edit_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp);

