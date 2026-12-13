/* tests/monkey_common.h — headless monkey machinery shared by the single-
 * pane (test_monkey_win32.c) and two-pane split (test_monkey_split_win32.c)
 * drivers. The op table is pane-neutral: it always acts through env->edit
 * [env->cur]; the driver decides how many panes exist and how the pane
 * focus/visibility flips.
 */
#pragma once
#include <windows.h>
#include <stdbool.h>
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_file.h"
#include "platform/win32/win_edit.h"

typedef struct MonkeyEnv {
    HWND      edit[2];   /* edit[1] stays NULL in the single-pane build */
    FloPool  *pool;
    BrdFile  *file;
    BrdDoc   *doc;
    uint32_t  rng;
    int       cur;       /* pane that receives the ops */
    int       ops_mode;  /* MONKEY_OPS_*: which op chain monkey_op runs */
    int       height[2]; /* pane client heights kept across resizes */
    bool      clip_ok;
    bool      vspace;    /* block-mode chain: current virtual-space toggle */
    int       zoom_dir;
    unsigned  op_no;     /* 1-based op counter for diagnostics */
    bool      trace;     /* BRED4_MONKEY_TRACE: print every roll */
    bool      validate;  /* BRED4_MONKEY_VALIDATE: audit text after ops */
} MonkeyEnv;

enum {
    MONKEY_OPS_BASE  = 0, /* stream edits, occasional block moves */
    MONKEY_OPS_BLOCK = 1, /* explicit BLOCK rectangles, block edits, paste */
};

/* registers nothing; the caller must have created both HWNDs already */
void monkey_seed(MonkeyEnv *m, uint32_t seed);
/* xorshift state 0 never advances: map 0 to a nonzero constant. */
uint32_t monkey_sanitize_seed(uint32_t seed);

bool monkey_open_file(MonkeyEnv *m, const char *path);
void monkey_free_doc(MonkeyEnv *m);

/* one random op against edit[cur] */
void monkey_op(MonkeyEnv *m);

/* split-only helpers: flip the receiving pane; hide/show the sibling.
 * A hidden pane keeps receiving DOC_APPLY fan-out through the test
 * parent, so its state must stay consistent anyway. */
void monkey_flip_pane(MonkeyEnv *m);
void monkey_hide_sibling(MonkeyEnv *m);
void monkey_show_sibling(MonkeyEnv *m);

/* invariants per pane: caret inside the document, no stale selection
 * flag, the doc always ends with an unset EOL. On failure returns
 * false and names the offending pane. */
bool monkey_invariants(MonkeyEnv *m, int *out_pane);

/* whole history back to the raw file's bytes (lines + EOLs, 1:1) */
bool monkey_doc_matches_raw(const MonkeyEnv *m, int *out_bad_row);

/* Whole-document text (lines + EOLs). An empty single-line document
 * yields an allocated zero-length buffer, not NULL. */
uint8_t *monkey_doc_snapshot(MonkeyEnv *m, uint32_t *out_len);

/* Internal-text audit of every line plus cluster-boundary alignment of
 * both panes' carets/selection edges; false names the first bad spot. */
bool monkey_text_valid(const MonkeyEnv *m, int *out_pane, int *out_row,
                       size_t *out_off, const char **out_why);

bool monkey_clip_prime(MonkeyEnv *m);

/* Fake clipboard with leading spaces/tabs (1-4 lines, ~half of the runs end
 * with an EOL) so paste exercises the indentation conversion. */
void monkey_clip_prime_indent(MonkeyEnv *m);