#pragma once
#include <stdint.h>
#include <stdbool.h>

/*
 * tty_path_hist.h — the raw path history of the Open / Save As prompts:
 * newest first, move-to-front on add, prefix match over expanded keys.
 * Persistence and the widget state live in tty_session / tty_prompt.
 */

#define TTY_PATH_HIST_CAP      32
#define TTY_PATH_HIST_TEXT_MAX 4096

typedef struct {
    char   **items;      /* newest first, raw strings */
    uint32_t count, cap;
    bool     fold_case;
} TtyPathHist;

void tty_path_hist_init(TtyPathHist *h, bool fold_case);
void tty_path_hist_free(TtyPathHist *h);

/* Move-to-front by expanded key; the new spelling wins. */
void tty_path_hist_add(TtyPathHist *h, const char *raw);

/* Load/merge order: the first (newest) spelling stays, later duplicates and
 * entries beyond the cap are dropped. */
void tty_path_hist_append(TtyPathHist *h, const char *raw);

const char *tty_path_hist_at(const TtyPathHist *h, uint32_t idx);

/* Newest-first entries whose expanded path starts with the expanded prefix.
 * Returns the number written to out (at most TTY_PATH_HIST_CAP). */
uint32_t tty_path_hist_match(const TtyPathHist *h, const char *prefix,
                             const char *out[TTY_PATH_HIST_CAP]);
