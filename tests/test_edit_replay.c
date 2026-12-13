#include "utest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/brd_doc.h"
#include "core/brd_edit_state.h"
#include "core/brd_file.h"
#include "core/brd_save.h"
#include "core/flo_pool.h"
#include "test_edit_replay_data.h"
#include "test_vmem.h"

/* Replays a recorded edit script (ops derived from real git diffs) over
 * the core edit state and asserts the document byte-equals the next
 * revision after every step, with undo/redo round-trips per step. The
 * corpus lives in test_edit_replay_data.c (generated for the real
 * history); the test itself never touches the filesystem or git. */

typedef struct {
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc;
    BrdEditState st;
    uint64_t now;
} ReplayEnv;

static uint8_t *re_clip_bytes;
static uint32_t re_clip_len;
static bool re_clip_column;

static bool re_clip_get(void *ud, uint8_t **out, uint32_t *out_len,
                        bool *out_column)
{
    (void)ud;
    if (!re_clip_bytes) return false;
    uint8_t *copy = (uint8_t *)malloc(re_clip_len ? re_clip_len : 1);
    if (!copy) return false;
    memcpy(copy, re_clip_bytes, re_clip_len);
    *out = copy;
    *out_len = re_clip_len;
    *out_column = re_clip_column;
    return true;
}

static bool re_clip_set(void *ud, const uint8_t *bytes, uint32_t len,
                        bool column)
{
    (void)ud;
    uint8_t *copy = (uint8_t *)malloc(len ? len : 1);
    if (!copy) return false;
    memcpy(copy, bytes, len);
    free(re_clip_bytes);
    re_clip_bytes = copy;
    re_clip_len = len;
    re_clip_column = column;
    return true;
}

static const BrdEditViewport *re_vp(void)
{
    static const BrdEditViewport vp = { 40, 200 };
    return &vp;
}

static bool re_open(ReplayEnv *e, const char *text)
{
    size_t n = strlen(text);
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    if (!buf) return false;
    memcpy(buf, text, n);
    buf[n] = 0;
    buf[n + 1] = 0;
    memset(e, 0, sizeof *e);
    e->pool = flo_pool_create(8, test_vmem_ops());
    if (!e->pool) {
        free(buf);
        return false;
    }
    e->file = brd_file_from_mem(buf, (uint32_t)n);
    if (!e->file) {
        flo_pool_destroy(e->pool);
        free(buf);
        return false;
    }
    e->doc = brd_doc_from_file(e->file, e->pool);
    if (!e->doc) {
        brd_file_close(e->file);
        flo_pool_destroy(e->pool);
        free(buf);
        return false;
    }
    brd_cells_recompute_max(e->doc);
    BrdEditEnv env;
    memset(&env, 0, sizeof env);
    env.clip_get = re_clip_get;
    env.clip_set = re_clip_set;
    brd_edit_state_init(&e->st, e->doc, &env);
    return true;
}

static void re_close(ReplayEnv *e)
{
    brd_edit_state_close(&e->st);
    brd_file_close(e->file);
    flo_pool_destroy(e->pool);
}

static uint64_t re_tick(ReplayEnv *e)
{
    e->now += 1000;
    return e->now;
}

static uint8_t *re_serialize(ReplayEnv *e, size_t *out_len)
{
    BrdSaveOpts opts;
    memset(&opts, 0, sizeof opts);
    opts.encoding = BRD_ENC_UTF8;
    opts.eol_override = BRD_EOL_NONE;
    opts.bom = false;
    BrdSaveStats stats;
    memset(&stats, 0, sizeof stats);
    return brd_doc_serialize(e->doc, &opts, out_len, &stats);
}

static int re_bytes_eq(const uint8_t *got, size_t got_len, const char *want)
{
    size_t want_len = strlen(want);
    if (got_len != want_len) return 0;
    return got_len == 0 || memcmp(got, want, got_len) == 0;
}

static void re_dump_mismatch(ReplayEnv *e, const uint8_t *got, size_t got_len,
                             const char *want)
{
    size_t want_len = strlen(want);
    size_t n = got_len < want_len ? got_len : want_len;
    size_t i = 0;
    while (i < n && got[i] == (uint8_t)want[i]) i++;
    printf("    got %lu bytes, want %lu; first divergence at %lu; "
           "line_count=%d\n",
           (unsigned long)got_len, (unsigned long)want_len,
           (unsigned long)i, e->doc->line_count);
    size_t ctx = 60;
    printf("    got [0]=0x%02X [1]=0x%02X: ", got_len ? got[0] : 0,
           got_len > 1 ? got[1] : 0);
    for (size_t k = i; k < got_len && k < i + ctx; k++)
        putchar(got[k] >= 0x20 && got[k] < 0x7F ? got[k] : '?');
    printf("\n    want: ");
    for (size_t k = i; k < want_len && k < i + ctx; k++)
        putchar((uint8_t)want[k] >= 0x20 && (uint8_t)want[k] < 0x7F
                    ? want[k] : '?');
    printf("\n");
}

static bool re_run_op(ReplayEnv *e, const EditReplayOp *op)
{
    switch (op->kind) {
    case REPLAY_CARET:
        if (op->a < 0) {
            int last = e->doc->line_count - 1;
            brd_edit_set_caret(&e->st, last,
                               brd_doc_line_len(e->doc, last), true);
        } else {
            brd_edit_set_caret(&e->st, op->a, op->b, true);
        }
        return true;
    case REPLAY_SELECT:
        if (op->a < 0) {
            int last = e->doc->line_count - 1;
            brd_view_set_stream(&e->st.view, op->b, op->c, last,
                                brd_doc_line_len(e->doc, last));
        } else {
            brd_view_set_stream(&e->st.view, op->a, op->b, op->c, op->d);
        }
        return true;
    case REPLAY_SELECT_BLOCK:
        e->st.view.sel_mode = BRD_SEL_BLOCK;
        e->st.view.has_selection = true;
        e->st.view.blk_r0 = op->a;
        e->st.view.blk_c0 = op->b;
        e->st.view.blk_r1 = op->c;
        e->st.view.blk_c1 = op->d;
        return true;
    case REPLAY_INSERT:
        return brd_edit_text(&e->st, (const uint8_t *)op->text,
                             (uint32_t)strlen(op->text), re_tick(e), re_vp());
    case REPLAY_DELETE_SEL:
        return brd_edit_cmd(&e->st, BRD_EDIT_CMD_DELETE_FWD, re_tick(e),
                            re_vp());
    case REPLAY_CUT:
        return brd_edit_cut(&e->st, re_tick(e), re_vp());
    case REPLAY_PASTE:
        return brd_edit_paste_bytes(&e->st, (const uint8_t *)op->text,
                                    (uint32_t)strlen(op->text), false, false,
                                    re_tick(e), re_vp());
    case REPLAY_PASTE_PLAIN:
        return brd_edit_paste_bytes(&e->st, (const uint8_t *)op->text,
                                    (uint32_t)strlen(op->text), false, true,
                                    re_tick(e), re_vp());
    case REPLAY_PASTE_CLIP:
        return brd_edit_paste(&e->st, false, re_tick(e), re_vp());
    case REPLAY_UNDO:
        return brd_edit_cmd(&e->st, BRD_EDIT_CMD_UNDO, re_tick(e), re_vp());
    case REPLAY_REDO:
        return brd_edit_cmd(&e->st, BRD_EDIT_CMD_REDO, re_tick(e), re_vp());
    default:
        return false;
    }
}

static int re_check_content(ReplayEnv *e, const char *want, const char *what,
                            const char *case_name, int step)
{
    size_t len = 0;
    uint8_t *raw = re_serialize(e, &len);
    int ok = raw && re_bytes_eq(raw, len, want);
    if (!ok) {
        printf("FAIL %s step %d: %s content mismatch\n", case_name, step,
               what);
        if (raw) re_dump_mismatch(e, raw, len, want);
        else printf("    serialize returned NULL\n");
    }
    free(raw);
    return ok;
}

/* 0 = the whole case passed; prints a diagnosis on the first failure. */
static int re_run_case(const EditReplayCase *c)
{
    ReplayEnv e;
    if (!re_open(&e, c->base)) {
        printf("FAIL %s: open\n", c->name);
        return 1;
    }
    /* the clip is process-global here: a case must not inherit it */
    free(re_clip_bytes);
    re_clip_bytes = NULL;
    re_clip_len = 0;
    re_clip_column = false;
    int ok = re_check_content(&e, c->base, "base round-trip", c->name, -1);
    for (int s = 0; ok && s < c->n_steps; s++) {
        const EditReplayStep *step = &c->steps[s];
        for (int i = 0; ok && i < step->n_ops; i++) {
            if (!re_run_op(&e, &step->ops[i])) {
                printf("FAIL %s step %d op %d (kind %d) returned false\n",
                       c->name, s, i, step->ops[i].kind);
                ok = 0;
            }
        }
        if (!ok) break;
        /* Each step is its own undo group: caret/selection moves do not
         * seal history, so same-row contiguous INSERT/DELETE runs from
         * neighbouring steps would coalesce and the round-trip below
         * would land on the wrong revision. */
        brd_doc_undo_seal(e.doc);
        if (!re_check_content(&e, step->expected, "after", c->name, s)) {
            ok = 0;
            break;
        }
        if (!step->undo_check) continue;
        if (!brd_edit_cmd(&e.st, BRD_EDIT_CMD_UNDO, re_tick(&e), re_vp())) {
            printf("FAIL %s step %d: undo returned false\n", c->name, s);
            ok = 0;
            break;
        }
        if (!re_check_content(&e, step->prev, "after undo", c->name, s)) {
            ok = 0;
            break;
        }
        if (!brd_edit_cmd(&e.st, BRD_EDIT_CMD_REDO, re_tick(&e), re_vp())) {
            printf("FAIL %s step %d: redo returned false\n", c->name, s);
            ok = 0;
            break;
        }
        if (!re_check_content(&e, step->expected, "after redo", c->name, s)) {
            ok = 0;
            break;
        }
    }
    re_close(&e);
    if (ok) printf("ok replay %s (%d steps)\n", c->name, c->n_steps);
    return ok ? 0 : 1;
}

UTEST(EditReplay, Cases)
{
    int failed = 0;
    for (int i = 0; i < replay_case_count; i++)
        failed += re_run_case(&replay_cases[i]);
    for (int i = 0; i < replay_spike_case_count; i++)
        failed += re_run_case(&replay_spike_cases[i]);
    ASSERT_EQ(0, failed);
    free(re_clip_bytes);
    re_clip_bytes = NULL;
}

UTEST_MAIN()
