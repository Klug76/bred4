#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "platform/tty/tty_decode.h"
#include "platform/tty/tty_path_hist.h"

/*
 * tty_prompt.h — the minibuffer: the statusline row swaps to an input
 * field (Open / Save As / Go to line). Tab completes over the names of
 * the directory being typed (tty_file_list_dir) plus the MRU paths;
 * tty_prompt_lcp is the pure piece (headless-tested), the cycle list
 * lives in the widget.
 */

struct BrdTtyApp;

typedef enum {
    TTY_MB_NONE = 0,
    TTY_MB_OPEN,
    TTY_MB_SAVE_AS,
    TTY_MB_GOTO,
    TTY_MB_FIND,
    TTY_MB_REPLACE,
    TTY_MB_PRINT,        /* the printer name; empty = CUPS default */
    TTY_MB_PRINT_PAGES,  /* the page range: blank = all              */
    TTY_MB_PRINT_FILE    /* the Print to PDF target path             */
} TtyMinibufKind;

/* What the dirty-confirm dialog continues with after y/n. */
typedef enum {
    TTY_CONFIRM_QUIT = 0,
    TTY_CONFIRM_OPEN,
    TTY_CONFIRM_OPEN_RECENT,
    TTY_CONFIRM_OVERWRITE,   /* disk changed: y=save over, n=reload */
    TTY_CONFIRM_RELOAD,      /* Reload with local edits: y=discard */
    TTY_CONFIRM_NEW,         /* New with local edits: y=discard */
    TTY_CONFIRM_REPLACE_ALL, /* a large Replace All: y=run */
    TTY_CONFIRM_RECOVERY_DELETE, /* list: y=discard the snapshot */
    TTY_CONFIRM_RECOVERY_OPEN,   /* File → Recovery... with a dirty doc */
    TTY_CONFIRM_ELEVATE,         /* Save with administrator rights? y/N */
    TTY_CONFIRM_CUT_UNPUBLISHED  /* latest Cut was not published */
} TtyConfirmGoal;

typedef struct {
    TtyMinibufKind kind;
    char     buf[4096];
    uint32_t len;    /* bytes used */
    uint32_t cur;    /* byte cursor */
    char   **names;  /* cycle candidates (full buffer replacements) */
    int      name_count, name_sel;
    bool     edited;      /* the user changed the field since begin */
    bool     hist_active; /* walking the path-history snapshot */
    bool     hist_dir;    /* the last_dir entry is the newest of the walk */
    int      hist_sel;
    int      hist_count;
    const char *hist_items[TTY_PATH_HIST_CAP];
    char     hist_prefix[TTY_PATH_HIST_TEXT_MAX];
    char     hist_saved[TTY_PATH_HIST_TEXT_MAX];
    uint32_t hist_saved_len;
    bool     phase2;   /* REPLACE: the query is set, the field is "with" */
    char     rbuf[4096];
    uint32_t rlen, rcur;
} TtyMinibuf;

/* The pure completion piece: the common prefix of the candidates
 * (bytes written to out, capped, no NUL). */
uint32_t tty_prompt_lcp(const char *const *names, int count, char *out,
                        uint32_t cap);

void tty_minibuf_begin(struct BrdTtyApp *a, TtyMinibufKind kind,
                       const char *prefill);
void tty_minibuf_close(struct BrdTtyApp *a);
/* Ctrl+O / menu Open: a dirty document confirms first. */
void tty_minibuf_open_flow(struct BrdTtyApp *a);
/* Ctrl+F / Ctrl+R / F3 without a query: the field starts with the
 * single-line selection, the word under the caret or the last query. */
void tty_minibuf_search_begin(struct BrdTtyApp *a, TtyMinibufKind kind);
void tty_minibuf_key(struct BrdTtyApp *a, const BrdTtyEvent *ev);
void tty_minibuf_paste(struct BrdTtyApp *a, const uint8_t *bytes,
                       uint32_t len);
/* The current find query runs again (F3/Shift+F3, menu). */
void tty_minibuf_find_again(struct BrdTtyApp *a, bool backward);
/* Apply the Save As / Print to PDF target after the overwrite confirm. */
void tty_minibuf_confirm_apply(struct BrdTtyApp *a);
/* Continue the Replace All that queued TTY_CONFIRM_REPLACE_ALL. */
void tty_minibuf_replace_all_run(struct BrdTtyApp *a);

/* Save As options overlay: encoding, BOM, EOL, then Save. */
void tty_save_opts_begin(struct BrdTtyApp *a, const char *path, bool resume);
void tty_save_opts_key(struct BrdTtyApp *a, const BrdTtyEvent *ev);
void tty_save_opts_click(struct BrdTtyApp *a, int32_t row, int32_t col);
void tty_save_opts_render(struct BrdTtyApp *a);
/* The debounced live-highlight pass; call once per app iteration. */
void tty_find_live_tick(struct BrdTtyApp *a);
void tty_minibuf_render(struct BrdTtyApp *a);
/* A left press: positions the caret inside the input field. */
void tty_minibuf_click(struct BrdTtyApp *a, int32_t row, int32_t col);
int  tty_minibuf_caret_col(struct BrdTtyApp *a);
