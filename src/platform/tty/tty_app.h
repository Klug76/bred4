#pragma once
#include <stdarg.h>
#include <stdint.h>
#include <stdbool.h>
#include "core/brd_edit_state.h"
#include "core/brd_find_prefs.h"
#include "core/brd_mru.h"
#include "core/brd_search.h"
#include "core/flo_pool.h"
#include "platform/tty/tty_clip.h"
#include "platform/tty/tty_decode.h"
#include "platform/tty/tty_menu.h"
#include "platform/tty/tty_paint.h"
#include "platform/tty/tty_prompt.h"
#include "platform/tty/tty_recovery.h"
#include "platform/tty/tty_session.h"
#include "platform/tty/tty_term.h"
#include "platform/tty/tty_theme.h"

/*
 * tty_app.h — the br4 application: one terminal, one document, the core
 * edit state machine, a frame renderer and the poll loop. Everything is
 * driven through the BrdTtyOps seam (raw mode, reads, sizes, SIGWINCH,
 * output, the monotonic clock) so tests plug a fake and never touch a
 * real terminal.
 */

typedef enum {
    TTY_MODE_NONE = 0,
    TTY_MODE_CONFIRM,   /* the inline save dialog (y/n/Esc) */
    TTY_MODE_MENU,      /* menubar + dropdown overlay (T4.2) */
    TTY_MODE_PROMPT,    /* minibuffer input (T4.3) */
    TTY_MODE_SAVE_OPTS, /* Save As encoding/BOM/EOL overlay */
    TTY_MODE_SETTINGS,  /* Tools → Settings overlay (T5.5) */
    TTY_MODE_ABOUT,     /* Help → About overlay */
    TTY_MODE_REC_PROMPT, /* recovery: Restore / Discard / Cancel */
    TTY_MODE_REC_LIST    /* recovery: the container list */
} TtyMode;

/* Rows reserved above the text area: the menu bar. */
#define TTY_MENU_BAR_ROWS 1

/* How long a failure message survives input: a menu click is followed by
 * a mouse release that would otherwise wipe the reason immediately.
 * win_toast keeps its line for the same 7 s. */
#define TTY_MSG_HOLD_US 7000000ull

typedef struct BrdTtyApp BrdTtyApp;

/* Save As options chosen after the path (and the overwrite confirm when
 * the target exists). The commit applies them to the session before the
 * write and restores the old values on failure. */
typedef struct {
    char       path[4096];
    BrdEncoding encoding;
    bool       bom;
    BrdEol     eol;
    bool       resume;   /* continue the dirty confirm after a save */
    int        row;      /* 0 encoding, 1 BOM, 2 EOL, 3 Save */
} TtySaveOptions;

#define TTY_TYPE_EXT_MAX 16
#define TTY_TYPE_PREFS_MAX 32

/* A per-file-type override from [syntax]/[indent]: syntax is -1 for auto
 * (no entry), 0 for off, otherwise a BrdLang; diag is 0 default, 1 on,
 * 2 off; tab_size 0 and indent/vspace -1 mean "follow the language
 * default". `ext` is a lowercase extension without the dot, or
 * "untitled". */
typedef struct {
    char ext[TTY_TYPE_EXT_MAX];
    int  syntax;
    int  diag;
    int  tab_size;
    int  indent;   /* -1 default, else BrdIndentMode */
    int  vspace;   /* -1 default, else 0/1 */
} TtyTypePref;

/* The edit-state seam's ud: the pane that owns the callback. */
typedef struct TtyPaneTag {
    BrdTtyApp *app;
    int        idx;
} TtyPaneTag;

/* A recovery container offered for restore: one startup/open prompt or a
 * row of the list. MATCH = the disk baseline still matches, DIVERGED = the
 * file changed or vanished, SINGLE = the no-argument startup with exactly
 * one container (Not now instead of Cancel). */
typedef enum {
    TTY_REC_PROMPT_MATCH = 0,
    TTY_REC_PROMPT_DIVERGED,
    TTY_REC_PROMPT_SINGLE
} TtyRecPromptKind;

/* Pending elevated-save flow: the target path/options and the original
 * confirm goal while the user answers the elevation dialog. */
typedef struct {
    bool          active;
    bool          resume_confirm;
    bool          apply_language;
    TtyConfirmGoal goal;
    char          requested[4096];
    char          canonical[4096];
    char          pending_path[4096];
    BrdEncoding   pending_enc;
    bool          pending_bom;
    BrdEol        pending_eol;
} TtyElevPending;

typedef struct {
    TtyRecoveryHeader hdr;
    char       container[1200];
    char       requested[4096];
    int        encoding;
    TtyRecPromptKind kind;
    int        focus;
    bool       active;
    bool       from_startup;
    bool       in_app;
    bool       disk_exists;
    int        button_count;
} TtyRecoveryPrompt;

typedef struct {
    TtyRecoveryItem *items;
    int count, sel, top;
    bool from_startup;
} TtyRecoveryList;

typedef struct BrdTtyApp {
    FloPool         *pool;
    BrdTtyOps        ops;           /* copied in; ud stays the seam's own */
    BrdTtyDecode     dec;
    BrdTtyClipStore  clip;
    BrdTtyScreen     cur, prev;     /* prev = what the terminal shows */
    BrdTtyPaintState paint;
    BrdTtyOut        out;
    TtySession       sess;
    TtyRecoveryClaim rec;           /* the session's own container */
    bool       rec_enabled;
    bool       rec_dirty;           /* an edit since the last snapshot */
    bool       rec_drop_pending;    /* stale snapshot deletion is retried */
    bool       rec_paused16;        /* the >16 MiB notice was shown */
    bool       rec_write_failed;    /* the first write error was reported */
    bool       rec_suspend_failed;  /* SIGTSTP flush failed: notice on resume */
    bool       rec_signal_failed;   /* flush on a signal failed: stderr */
    uint32_t   rec_signal_errno;
    uint64_t   rec_due_us;          /* debounce deadline */
    uint64_t   rec_deadline_us;     /* continuous-typing hard deadline */
    TtyRecoveryPrompt rec_prompt;
    TtyRecoveryList   rec_list;
    bool              rec_avail;   /* menu probe: a restore candidate exists */
    BrdEditState     edit[2];       /* panes on the shared doc */
    BrdEditViewport  vp[2];         /* text area per pane (chrome out) */
    BrdEditViewport  vp_reveal[2];  /* same, core reveal convention (+1) */
    int        pane;                /* the active pane */
    bool       split;
    TtyPaneTag pane_tag[2];
    bool       gutter;              /* line numbers (View menu) */
    bool       mark_latch;          /* Ctrl+T: movement extends the selection */
    int32_t    layout_gutter;       /* the width the panes were laid out for */
    bool       color256;            /* the settings/env color mode */
    bool       settings_invis_set, settings_invis_on;
    bool       settings_wrap_set, settings_wrap_on;
    bool       settings_ambi_narrow;
    bool       settings_dirty;        /* view settings await exit save */
    bool       settings_syntax;       /* [syntax] syntax: auto attach on */
    bool       settings_diag;         /* [syntax] diagnostics: master on */
    TtyTypePref type_prefs[TTY_TYPE_PREFS_MAX];
    int        type_pref_count;
    bool       settings_print_syntax; /* print: syntax colors */
    bool       settings_print_pn;     /* print: page numbers  */
    uint32_t   settings_print_pt;     /* print: font size, pt */
    uint32_t   settings_print_paper;  /* print: TtyPrintPaper */
    bool       settings_print_landscape;
    uint32_t   settings_print_margin_x_mm;
    uint32_t   settings_print_margin_y_mm;
    char       print_printer[128];    /* the Printer prompt's answer */
    int        settings_page;         /* Settings dialog page */
    int        settings_sel;          /* Settings dialog row */
    bool       quit, needs_paint, alt_entered, bracketed, failed;
    bool       suspended;             /* stopped; resume must re-enter */
    TtyMode    mode;
    TtyMenuState menu;
    TtyMinibuf   mb;
    TtySaveOptions save_opts;
    TtyConfirmGoal confirm_goal;
    int        confirm_count;         /* REPLACE_ALL: matches awaiting y/n */
    bool       confirm_save_as;       /* the confirm's y opened Save As */
    bool       confirm_target;        /* a Save As/PDF target awaits y/n */
    char       confirm_path[4096];
    bool       confirm_path_is_pdf;
    bool       confirm_target_resume; /* resume the dirty goal after save */
    TtyConfirmGoal save_resume_goal;  /* dirty goal for a save/conflict */
    bool       has_save_resume_goal;
    bool       save_resume_keep_confirm; /* failed save keeps the y/n prompt */
    bool       cut_lost;              /* latest Cut was not published */
    bool       cut_lost_warned;       /* overwrite notice already shown */
    TtyElevPending elev;
    char       pending_open_path[4096]; /* OPEN_RECENT target awaiting y/n */
    int        pending_open_enc;        /* its normalized encoding */
    int        pending_reload_enc;      /* RELOAD_AS choice awaiting y/n */
    BrdMru       mru;
    TtyPathHist  path_hist;
    char         path_last_dir[4096];
    BrdFindPrefs prefs;
    char     find_query[4096];      /* the query behind F3 */
    uint32_t find_len;
    bool     find_has;
    BrdFindMatch *find_hl;          /* live matches of the open prompt */
    int32_t  find_hl_count, find_hl_current;
    uint64_t find_hl_sig, find_hl_due_us;
    bool     find_hl_pending;
    BrdFindRange find_range;       /* Find in Selection snapshot */
    uint64_t find_range_ver;       /* doc content_version at capture */
    uint64_t   now_us;
    int32_t    caret_row, caret_col;  /* screen cell after the last frame */
    uint64_t   click_us;              /* the last press in the chain */
    int32_t    click_row, click_col, click_count;
    bool       gutter_drag;           /* a line-wise drag is in progress */
    int32_t    gutter_line;           /* its fixed anchor line */
    uint8_t   *paste_buf;             /* bracketed-paste accumulation */
    uint32_t   paste_len, paste_cap;
    bool       paste_on;
    bool       paste_stalled;
    bool       paste_esc_candidate;
    bool       paste_dropped;
    uint64_t   paste_esc_deadline_us;
    uint64_t   paste_last_us;         /* last paste activity (idle timeout) */
    BrdTtyTheme theme;
    /* scan driver state (tty_scan.c) */
    uint64_t    quiet_until_us, lex_mark_t0, evict_t0;
    uint32_t    lex_chunk;
    const void *lex_chunk_doc;
    /* clipboard paste flow (T3.2): OSC 52 query with an exec fallback */
    bool       paste_pending, paste_plain, osc52_blocked;
    uint64_t   paste_deadline_us;
    TtyMode    paste_target_mode;
    int        paste_target_pane;
    uint32_t   paste_target_gen;
    uint32_t   paste_target_doc_id;
    uint32_t   mb_gen;              /* minibuffer surface generation */
    char       msg[512];              /* transient statusline message */
    uint64_t   msg_hold_us;           /* 0 = clear on the next input */
    bool       msg_error;             /* paint the status message as an error */
    char       find_info[32];         /* last find result, a detail field */
    uint64_t   esc_us;                 /* the first Esc of a quit pair */
    bool       esc_wait;               /* that pair is still open */
} BrdTtyApp;

/* A fresh empty document; the ops seam is copied. false = pool failed. */
bool tty_app_init(BrdTtyApp *a, const BrdTtyOps *ops);
void tty_app_close(BrdTtyApp *a);

/* Transient status-line notice (TTY_MSG_HOLD_US). */
void tty_app_notice(BrdTtyApp *a, const char *text);
/* Same, painted as an error. */
void tty_app_notice_err(BrdTtyApp *a, const char *text);
/* Sticky status line: lives until the next input event. */
void tty_app_msg(BrdTtyApp *a, const char *fmt, ...);
/* Same with an explicit hold (the Esc-quit hint); 0 = sticky. */
void tty_app_msg_hold(BrdTtyApp *a, uint64_t hold_us, const char *fmt, ...);
/* Same, painted as an error. */
void tty_app_msg_err(BrdTtyApp *a, const char *fmt, ...);
/* Formatted notice for the session layer (already-va_list callers). */
void tty_app_notice_v(BrdTtyApp *a, bool error, const char *fmt, va_list ap);
/* Drop the message and its severity (expiry, any input, explicit clear). */
void tty_app_msg_clear(BrdTtyApp *a);
/* Cells taken by the error badge at this width (0 = none). */
int32_t tty_app_badge_cells(int32_t cols);
/* Show the earliest unrecovered OOM report since mark, if any. */
void tty_app_note_edit_failure(BrdTtyApp *a, uint64_t mark);

/* True while the surface captured by start_paste is still the active
 * target (mode, pane, prompt generation, document). */
bool tty_app_paste_target_alive(const BrdTtyApp *a);

/* Open path into the session (false = a.msg carries the reason). */
bool tty_app_load(BrdTtyApp *a, const char *path);

/* Doc switch: keeps the installed pane state (display flags, wrap mode),
 * swaps the machine onto the new doc or initializes it on the first
 * install; releases the previous pair. Called by the session layer. */
void tty_app_install(BrdTtyApp *a, BrdFile *file, BrdDoc *doc,
                     const char *path);

/* Publish the current in-session clipboard to the outside world after a
 * Copy/Cut action; reports the honest destination and updates cut_lost. */
void tty_app_clip_publish(BrdTtyApp *a, bool is_cut);

/* Make `pane` the active one: the core focus gate follows the same flag
 * (brackets and wrap_sync reporting are per-pane). */
void tty_app_focus_pane(BrdTtyApp *a, int pane);

/* A synchronous doc replacement outside the edit state: notify recovery
 * and map both panes through one edit note. */
void tty_app_note_replaced(BrdTtyApp *a, int pane, const BrdEditInfo *ei);

/* Alt-screen enter/leave (raw mode, 1049h/l, bracketed paste 2004h/l). */
bool tty_app_enter_screen(BrdTtyApp *a);
void tty_app_leave_screen(BrdTtyApp *a);
/* Stop/resume state transitions (SIGTSTP): suspend leaves the alt screen
 * and drops input in flight; resume re-enters and forces a full frame. */
bool tty_app_suspend(BrdTtyApp *a);
bool tty_app_resume(BrdTtyApp *a);

/* Terminal size changed (SIGWINCH or CSI 8;t): resize the screen, sync
 * the wrap layout, mark the frame dirty. */
void tty_app_on_resize(BrdTtyApp *a);

/* Re-run the text-area/wrap layout after a doc-level change that
 * invalidates the wrap breaks (tab size); no screen resize. */
void tty_app_relayout(BrdTtyApp *a);

/* One loop iteration: winch → resize, drain input → dispatch, seal tick,
 * background scan quants, paint when dirty, then wait/flush. */
void tty_app_iterate(BrdTtyApp *a);
