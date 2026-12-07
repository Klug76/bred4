#include <stdlib.h>
#include <string.h>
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

void brd_history_push(FloPool     *pool,
                      BrdHistory  *h,
                      BrdOpType    type,
                      int row, int col,
                      const uint8_t *text, uint32_t text_len,
                      int caret_rb, int caret_cb,
                      int caret_ra, int caret_ca)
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

    /* ── attempt coalescing ── */
    if (h->pos > 0 && text_len > 0 && h->last_col_end >= 0) {
        BrdUndoOp *prev = &h->ops[h->pos - 1];
        if (!prev->sealed && prev->row == row && prev->type == type
            && prev->text_len > 0 && prev->text_handle) {

            bool merge = false;
            if (type == BRD_OP_INSERT && col == h->last_col_end)
                merge = true;
            if (type == BRD_OP_DELETE_FWD && col == prev->col)
                merge = true;
            /* DELETE_BACK grows BACKWARD: the new chunk sits immediately
             * BEFORE the recorded one, so the push's END must land on the
             * entry's current START. */
            bool delete_back_merge =
                type == BRD_OP_DELETE_BACK &&
                col + (int)text_len == prev->col;
            if (delete_back_merge) merge = true;

            if (merge) {
                flo_realloc(pool, *prev->text_handle,
                             (size_t)(prev->text_len + text_len), 0);
                uint8_t *buf = (uint8_t *)*prev->text_handle;
                if (delete_back_merge) {
                    /* Prepend; the entry's start moves left with it.
                     * caret_before is left untouched so undo lands where
                     * the caret was before the FIRST Backspace of the run. */
                    memmove(buf + text_len, buf, prev->text_len);
                    memcpy(buf, text, text_len);
                    prev->col = col;
                } else {
                    memcpy(buf + prev->text_len, text, text_len);
                }
                prev->text_len       += text_len;
                h->payload_bytes     += text_len;
                prev->caret_row_after = caret_ra;
                prev->caret_col_after = caret_ca;
                prev->state_id        = ++h->state_seq;
                if (type == BRD_OP_INSERT)
                    h->last_col_end = col + (int)text_len;
                return;
            }
        }
    }

    /* ── new entry ── */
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
        FLO_ALLOC(pool, &op->text_handle, text_len);
        memcpy(*op->text_handle, text, text_len);
        h->payload_bytes += text_len;
    }

    h->pos++;
    h->count = h->pos;

    h->last_type    = type;
    h->last_row     = row;
    h->last_col_end = (type == BRD_OP_INSERT) ? col + (int)text_len : col;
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
