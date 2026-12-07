#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "brd_alloc.h"
#include "brd_oom.h"
#include "brd_history.h"

#define HIST_CAP_INIT  64

void brd_history_init(BrdHistory *h)
{
    memset(h, 0, sizeof(*h));
    h->last_col_end = -1;
}

void brd_history_free(FloPool *pool, BrdHistory *h)
{
    for (int i = 0; i < h->count; i++) {
        BrdUndoOp *op = &h->ops[i];
        if (op->text_handle && *op->text_handle)
            flo_free(pool, *op->text_handle);
    }
    free(h->ops);
    memset(h, 0, sizeof(*h));
}

int brd_history_trim_to(FloPool *pool, BrdHistory *h, int cut)
{
    if (!h || cut <= 0) return 0;
    if (cut > h->pos) cut = h->pos;
    if (cut <= 0) return 0;

    uint64_t base = h->ops[cut - 1].state_id;
    uint64_t removed_bytes = 0;
    int groups = 0;
    for (int i = 0; i < cut; i++) {
        BrdUndoOp *op = &h->ops[i];
        if (op->group_start) groups++;
        removed_bytes += op->text_len;
        if (op->text_handle && *op->text_handle)
            flo_free(pool, *op->text_handle);
    }
    memmove(h->ops, h->ops + cut,
            (size_t)(h->count - cut) * sizeof(*h->ops));
    h->count -= cut;
    h->pos   -= cut;
    h->base_state_id = base;
    h->payload_bytes -= removed_bytes;
    h->trimmed_groups += (uint32_t)groups;
    if (h->pos == 0)
        h->last_col_end = -1;
    return groups;
}

void brd_history_seal(BrdHistory *h)
{
    if (h->pos > 0)
        h->ops[h->pos - 1].sealed = true;
    h->last_col_end = -1;
}

void brd_history_begin_group(BrdHistory *h)
{
    if (h->group_depth == 0) {
        h->group_marked = false;
        brd_history_seal(h);
    }
    h->group_depth++;
}

void brd_history_begin_group_pre(BrdHistory *h, const BrdOpSelSnap *pre)
{
    if (h->group_depth == 0 && pre) {
        h->pending_pre     = *pre;
        h->pending_pre_set = true;
    }
    brd_history_begin_group(h);
}

void brd_history_begin_group_range(BrdHistory *h, int r0, int c0, int r1, int c1,
                                   bool is_insert, const BrdOpSelSnap *pre)
{
    if (h->group_depth == 0) {
        h->pending_range     = true;
        h->pending_row0      = r0;
        h->pending_col0      = c0;
        h->pending_row1      = r1;
        h->pending_col1      = c1;
        h->pending_is_insert = is_insert;
        if (pre) {
            h->pending_pre     = *pre;
            h->pending_pre_set = true;
        }
    }
    brd_history_begin_group(h);
}

void brd_history_set_group_post(BrdHistory *h, const BrdOpSelSnap *post)
{
    if (post && h->pos > 0)
        h->ops[h->pos - 1].post_sel = *post;
}

void brd_history_end_group(BrdHistory *h)
{
    if (h->group_depth > 0) h->group_depth--;
    if (h->group_depth == 0) {
        h->pending_range   = false;   /* drop any unconsumed range (an empty
                                       * group) so it can't leak forward */
        h->pending_pre_set = false;
        brd_history_seal(h);
    }
}

void brd_history_discard_redo(FloPool *pool, BrdHistory *h)
{
    for (int i = h->pos; i < h->count; i++) {
        BrdUndoOp *op = &h->ops[i];
        h->payload_bytes -= op->text_len;
        if (op->text_handle && *op->text_handle)
            flo_free(pool, *op->text_handle);
    }
    h->count = h->pos;
    h->last_col_end = -1;
    if (h->pos > 0)
        h->ops[h->pos - 1].sealed = true;
}

static bool hist_grow_min(BrdHistory *h, int need)
{
    if (need <= h->capacity) return true;
    int nc = h->capacity ? h->capacity : HIST_CAP_INIT;
    while (nc < need) nc *= 2;
    BrdUndoOp *r = (BrdUndoOp *)brd_realloc(h->ops, (size_t)nc * sizeof(BrdUndoOp));
    if (!r) {
        brd_oom_report("malloc", "brd_history.grow_ops",
                       (size_t)nc * sizeof(BrdUndoOp), NULL);
        return false;
    }
    h->ops      = r;
    h->capacity = nc;
    return true;
}

static bool hist_grow(BrdHistory *h)
{
    return hist_grow_min(h, h->pos + 1);
}

/* A push must be preceded by brd_history_reserve(): the undo entry is the
 * other half of a document change that has already happened, so a growth
 * failure here is a contract violation, not a recoverable error. */
static void hist_grow_or_abort(BrdHistory *h)
{
    if (hist_grow(h)) return;
    brd_oom_report("malloc", "history.push.unreserved",
                   (size_t)(h->pos + 1) * sizeof(BrdUndoOp), NULL);
    abort();
}

bool brd_history_reserve(BrdHistory *h, int n)
{
    if (n <= 0) return true;
    return hist_grow_min(h, h->pos + n);
}

/* Coalescing decision shared by the unprepared push and prepare_plan. */
typedef struct {
    bool      valid;
    bool      sealed;
    int       row, col;
    BrdOpType type;
    uint32_t  text_len;
    bool      has_handle;
    int       index;
} HistPrev;

static bool hist_prev_coalesce(const HistPrev *p, int last_col_end,
                               BrdOpType type, int row, int col,
                               uint32_t text_len)
{
    if (!p->valid || text_len == 0 || last_col_end < 0) return false;
    if (p->sealed || p->row != row || p->type != type
        || p->text_len == 0 || !p->has_handle) return false;
    if (type == BRD_OP_INSERT && col == last_col_end) return true;
    if (type == BRD_OP_DELETE_FWD && col == p->col) return true;
    /* DELETE_BACK grows BACKWARD: the new chunk sits immediately BEFORE
     * the recorded one, so the push's END must land on its current START. */
    if (type == BRD_OP_DELETE_BACK && col + (int)text_len == p->col)
        return true;
    return false;
}

static void hist_prev_from_history(const BrdHistory *h, HistPrev *p)
{
    memset(p, 0, sizeof *p);
    if (h->pos <= 0) return;
    const BrdUndoOp *op = &h->ops[h->pos - 1];
    p->valid      = true;
    p->sealed     = op->sealed;
    p->row        = op->row;
    p->col        = op->col;
    p->type       = op->type;
    p->text_len   = op->text_len;
    p->has_handle = op->text_handle != NULL;
    p->index      = h->pos - 1;
}

static void hist_prep_mismatch(void)
{
    brd_oom_report("api", "brd_history.prepared_mismatch", 0, NULL);
    abort();
}

/* The one implementation of a push. prep == NULL is the unprepared path:
 * payload allocation uses the fatal pool wrappers. A prepared push only
 * links/copies. */
static void hist_push_commit(FloPool     *pool,
                             BrdHistory  *h,
                             BrdOpType    type,
                             int row, int col,
                             const uint8_t *text, uint32_t text_len,
                             int caret_rb, int caret_cb,
                             int caret_ra, int caret_ca,
                             const BrdHistPrep *prep)
{
#if FLO_DEBUG_MODE > 0
    if (text && text_len && flo_is_ptr_in_area(pool, text)) {
        brd_oom_report("api", "brd_history.push.pool_src", text_len, NULL);
        abort();
    }
#endif

    /* Drop the redo tail (ops[pos..count-1]) */
    for (int i = h->pos; i < h->count; i++) {
        BrdUndoOp *op = &h->ops[i];
        h->payload_bytes -= op->text_len;
        if (op->text_handle && *op->text_handle)
            flo_free(pool, *op->text_handle);
    }
    h->count = h->pos;

    HistPrev prev;
    hist_prev_from_history(h, &prev);

    /* ── coalescing ── */
    if (hist_prev_coalesce(&prev, h->last_col_end,
                           type, row, col, text_len)) {
        if (prep && (!prep->coalesce || prep->prev_index != h->pos - 1))
            hist_prep_mismatch();

        BrdUndoOp *prev_op = &h->ops[h->pos - 1];
        if (!prep) {
            flo_realloc(pool, *prev_op->text_handle,
                        (size_t)(prev_op->text_len + text_len), 0);
        }
        /* A prepared block already has the final data_size for every
         * coalescing push in the plan; growing it again here would
         * allocate inside the commit phase (and could shrink it back
         * between two coalescing pushes). */

        uint8_t *buf = (uint8_t *)*prev_op->text_handle;
        bool delete_back_merge = (type == BRD_OP_DELETE_BACK);
        if (delete_back_merge) {
            /* Prepend; the entry's start moves left with it.
             * caret_before is left untouched so undo lands where the
             * caret was before the FIRST Backspace of the run. */
            memmove(buf + text_len, buf, prev_op->text_len);
            memcpy(buf, text, text_len);
            prev_op->col = col;
        } else {
            memcpy(buf + prev_op->text_len, text, text_len);
        }
        prev_op->text_len       += text_len;
        h->payload_bytes        += text_len;
        prev_op->caret_row_after = caret_ra;
        prev_op->caret_col_after = caret_ca;
        prev_op->state_id        = ++h->state_seq;
        if (type == BRD_OP_INSERT)
            h->last_col_end = col + (int)text_len;
        return;
    }

    /* ── new entry ── */
    if (prep && prep->coalesce) hist_prep_mismatch();
    if (prep && text_len > 0 && !prep->handle) hist_prep_mismatch();

    hist_grow_or_abort(h);

    BrdUndoOp *op = &h->ops[h->pos];
    op->type              = type;
    op->row               = row;
    op->col               = col;
    op->text_len          = text_len;
    op->sealed            = false;
    op->caret_row_before  = caret_rb;
    op->caret_col_before  = caret_cb;
    op->caret_row_after   = caret_ra;
    op->caret_col_after   = caret_ca;
    op->text_handle       = NULL;
    op->head_eol          = BRD_EOL_NONE;
    op->pre_sel           = (BrdOpSelSnap){0};
    op->post_sel          = (BrdOpSelSnap){0};
    op->row1              = row;
    op->prefix_insert     = false;
    op->state_id          = ++h->state_seq;

    if (h->group_depth == 0) {
        op->group_start = true;
        op->has_range   = false;
    } else {
        op->group_start = !h->group_marked;
        h->group_marked = true;
        if (op->group_start && h->pending_range) {
            op->has_range        = true;
            op->range_row0       = h->pending_row0;
            op->range_col0       = h->pending_col0;
            op->range_row1       = h->pending_row1;
            op->range_col1       = h->pending_col1;
            op->range_is_insert  = h->pending_is_insert;
            h->pending_range     = false;
        } else {
            op->has_range = false;
        }
    }

    if (op->group_start && h->pending_pre_set) {
        op->pre_sel        = h->pending_pre;
        h->pending_pre_set = false;
    }

    if (text_len > 0) {
        if (prep) {
            op->text_handle = prep->handle;
        } else {
            FLO_ALLOC(pool, &op->text_handle, text_len);
        }
        memcpy(*op->text_handle, text, text_len);
        h->payload_bytes += text_len;
    }

    h->pos++;
    h->count = h->pos;

    h->last_type    = type;
    h->last_row     = row;
    h->last_col_end = (type == BRD_OP_INSERT) ? col + (int)text_len : col;
}

void brd_history_push(FloPool     *pool,
                      BrdHistory  *h,
                      BrdOpType    type,
                      int row, int col,
                      const uint8_t *text, uint32_t text_len,
                      int caret_rb, int caret_cb,
                      int caret_ra, int caret_ca)
{
    hist_push_commit(pool, h, type, row, col, text, text_len,
                     caret_rb, caret_cb, caret_ra, caret_ca, NULL);
}

/* Handle of the entry a plan item coalesces into: an existing history
 * entry or an earlier prepared item. */
static void **hist_prep_handle(BrdHistory *h, const BrdHistPlan *plan,
                               int index)
{
    if (index < h->pos) return h->ops[index].text_handle;
    int k = index - h->pos;
    if (k < 0 || k >= plan->count) return NULL;
    return plan->item[k].handle;
}

bool brd_history_prepare_plan(FloPool *pool, BrdHistory *h,
                              const BrdHistPush *pushes, int n,
                              bool begin_group, BrdHistPlan *plan)
{
    if (!h || !plan || !pushes || n <= 0 || n > BRD_HIST_PLAN_MAX)
        return false;
    memset(plan, 0, sizeof *plan);
    for (int i = 0; i < n; i++)
        if (pushes[i].text_len > 0 && !pushes[i].text) return false;

    if (!brd_history_reserve(h, n)) return false;

    HistPrev prev;
    hist_prev_from_history(h, &prev);
    int last_col_end = h->last_col_end;
    int sim_pos      = h->pos;

    /* The caller will call brd_history_begin_group() before the pushes;
     * at depth 0 that seals the previous entry and clears last_col_end. */
    if (begin_group && h->group_depth == 0) {
        prev.sealed  = true;
        last_col_end = -1;
    }

    for (int i = 0; i < n; i++) {
        const BrdHistPush *p = &pushes[i];
        BrdHistPrep *pr = &plan->item[i];
        memset(pr, 0, sizeof *pr);

        if (hist_prev_coalesce(&prev, last_col_end, p->type, p->row,
                               p->col, p->text_len)) {
            void **handle = hist_prep_handle(h, plan, prev.index);
            if (!handle || !*handle
                || !flo_try_realloc(pool, *handle,
                                    (size_t)prev.text_len + p->text_len, 0))
                goto fail;
            pr->coalesce   = true;
            pr->prev_index = prev.index;
            pr->old_len    = prev.text_len;

            prev.text_len += p->text_len;
            if (p->type == BRD_OP_DELETE_BACK) prev.col = p->col;
            if (p->type == BRD_OP_INSERT)
                last_col_end = p->col + (int)p->text_len;
        } else {
            if (p->text_len > 0) {
                pr->handle = flo_try_alloc(pool, p->text_len, 0);
                if (!pr->handle) goto fail;
            }
            prev.valid      = true;
            prev.sealed     = false;
            prev.row        = p->row;
            prev.col        = p->col;
            prev.type       = p->type;
            prev.text_len   = p->text_len;
            prev.has_handle = p->text_len > 0;
            prev.index      = sim_pos;
            sim_pos++;
            last_col_end = (p->type == BRD_OP_INSERT)
                         ? p->col + (int)p->text_len : p->col;
        }
        plan->count = i + 1;
    }
    return true;

fail:
    brd_history_prep_abort(pool, h, plan);
    return false;
}

void brd_history_push_plan(FloPool *pool, BrdHistory *h,
                           const BrdHistPush *pushes, int n,
                           const BrdHistPlan *plan)
{
    if (!h || !pushes || !plan || n != plan->count) {
        brd_oom_report("api", "brd_history.push_plan.args", 0, NULL);
        abort();
    }
    for (int i = 0; i < n; i++) {
        const BrdHistPush *p = &pushes[i];
        hist_push_commit(pool, h, p->type, p->row, p->col,
                         p->text, p->text_len,
                         p->caret_rb, p->caret_cb, p->caret_ra, p->caret_ca,
                         &plan->item[i]);
    }
}

void brd_history_prep_abort(FloPool *pool, BrdHistory *h, BrdHistPlan *plan)
{
    if (!plan) return;
    for (int i = plan->count - 1; i >= 0; i--) {
        BrdHistPrep *p = &plan->item[i];
        if (p->coalesce) {
            void **handle = hist_prep_handle(h, plan, p->prev_index);
            if (handle && *handle)
                (void)flo_try_realloc(pool, *handle, p->old_len, 0);
        } else if (p->handle) {
            if (*p->handle) flo_free(pool, *p->handle);
            p->handle = NULL;
        }
    }
    plan->count = 0;
}

void brd_history_push_merge(FloPool *pool, BrdHistory *h,
                            int row, int col, BrdEol restore_head_eol,
                            int caret_rb, int caret_cb,
                            int caret_ra, int caret_ca)
{
    brd_history_push(pool, h, BRD_OP_MERGE, row, col,
                     NULL, 0, caret_rb, caret_cb, caret_ra, caret_ca);
    h->ops[h->pos - 1].head_eol = restore_head_eol;
}

void brd_history_push_enter(FloPool *pool, BrdHistory *h,
                            int row, int col, BrdEol head_eol,
                            int caret_rb, int caret_cb,
                            int caret_ra, int caret_ca)
{
    brd_history_push(pool, h, BRD_OP_ENTER, row, col,
                     NULL, 0, caret_rb, caret_cb, caret_ra, caret_ca);
    h->ops[h->pos - 1].head_eol = head_eol;
}

void brd_history_push_prefix(FloPool *pool, BrdHistory *h,
                             int r0, int r1, bool insert,
                             const uint8_t *text, uint32_t text_len,
                             int caret_rb, int caret_cb,
                             int caret_ra, int caret_ca)
{
    brd_history_push(pool, h, BRD_OP_PREFIX_RANGE, r0, 0,
                     text, text_len, caret_rb, caret_cb,
                     caret_ra, caret_ca);
    BrdUndoOp *op = &h->ops[h->pos - 1];
    op->row1          = r1;
    op->prefix_insert = insert;
    op->prefix_len    = insert ? (uint8_t)text_len : 0;
}

void brd_history_push_replace_series(FloPool *pool, BrdHistory *h,
                                     int row, int col,
                                     const uint8_t *payload, uint32_t len,
                                     int caret_rb, int caret_cb,
                                     int caret_ra, int caret_ca)
{
    brd_history_push(pool, h, BRD_OP_REPLACE_SERIES, row, col,
                     payload, len, caret_rb, caret_cb, caret_ra, caret_ca);
}

void brd_history_push_replace_spans(FloPool *pool, BrdHistory *h,
                                    int row, int col,
                                    const uint8_t *payload, uint32_t len,
                                    int caret_rb, int caret_cb,
                                    int caret_ra, int caret_ca)
{
    brd_history_push(pool, h, BRD_OP_REPLACE_SPANS, row, col,
                     payload, len, caret_rb, caret_cb, caret_ra, caret_ca);
}

void brd_history_push_replace_block(FloPool *pool, BrdHistory *h,
                                    int row, int col,
                                    const uint8_t *payload, uint32_t len,
                                    int caret_rb, int caret_cb,
                                    int caret_ra, int caret_ca)
{
    brd_history_push(pool, h, BRD_OP_REPLACE_BLOCK, row, col,
                     payload, len, caret_rb, caret_cb, caret_ra, caret_ca);
}

bool brd_history_undo(BrdHistory *h, BrdUndoOp *out)
{
    if (h->pos == 0) return false;
    *out = h->ops[--h->pos];
    return true;
}

bool brd_history_redo(BrdHistory *h, BrdUndoOp *out)
{
    if (h->pos >= h->count) return false;
    *out = h->ops[h->pos++];
    return true;
}

void brd_history_undo_restore(BrdHistory *h)
{
    if (h->pos < h->count) h->pos++;
}

void brd_history_redo_restore(BrdHistory *h)
{
    if (h->pos > 0) h->pos--;
}

bool brd_history_redo_group_boundary(const BrdHistory *h)
{
    return h->pos >= h->count || h->ops[h->pos].group_start;
}
