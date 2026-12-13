/*
 * tests/test_brd_history.c — BrdHistory unit tests (byte payloads).
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_history.h"
#include "core/brd_alloc.h"
#include "core/brd_oom.h"
#include "test_vmem.h"
#include <string.h>
#include <stdlib.h>

struct HistFixture { FloPool *pool; BrdHistory hist; };

UTEST_F_SETUP(HistFixture)
{
    utest_fixture->pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
    brd_history_init(&utest_fixture->hist);
}

UTEST_F_TEARDOWN(HistFixture)
{
    (void)utest_result;
    brd_history_free(utest_fixture->pool, &utest_fixture->hist);
    flo_self_test(utest_fixture->pool, false);
    flo_pool_destroy(utest_fixture->pool);
}

/* ── helpers ──────────────────────────────────────────────────────────── */

static bool op_text_eq(const BrdUndoOp *op, const char *expected)
{
    size_t elen = strlen(expected);
    if (!op->text_handle) return elen == 0 && op->text_len == 0;
    const uint8_t *got = (const uint8_t *)*op->text_handle;
    return op->text_len == elen &&
           (elen == 0 || memcmp(got, expected, elen) == 0);
}

/* ══════════════════════════════════════════════════════════════════════
 * Tests
 * ══════════════════════════════════════════════════════════════════════ */

UTEST_F(HistFixture, PushAndUndoSingleInsert)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 5,
                     (const uint8_t *)"x", 1,
                     0, 5, 0, 6);

    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_EQ((int)BRD_OP_INSERT, (int)op.type);
    ASSERT_EQ(0, op.row);
    ASSERT_EQ(5, op.col);
    ASSERT_TRUE(op_text_eq(&op, "x"));
    ASSERT_EQ(0, op.caret_row_before);
    ASSERT_EQ(5, op.caret_col_before);
    ASSERT_EQ(0, op.caret_row_after);
    ASSERT_EQ(6, op.caret_col_after);

    BrdUndoOp empty;
    ASSERT_FALSE(brd_history_undo(h, &empty));
}

UTEST_F(HistFixture, ReserveRefusesGrowthAtCapacity)
{
    BrdHistory *h = &utest_fixture->hist;
    h->max_bytes = 3u * 1024u * 1024u;
    for (int i = 0; i < HIST_CHUNK_OPS; i++)
        brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, i, 0,
                         (const uint8_t *)"x", 1, i, 0, i, 1);
    ASSERT_EQ(HIST_CHUNK_OPS, h->pos);
    ASSERT_EQ(1, h->chunk_count);
    int pos = h->pos;

    brd_alloc_fail_at(1);
    bool oom_reserve = brd_history_reserve(h, 1);
    brd_alloc_fail_at(0);
    ASSERT_FALSE(oom_reserve);
    ASSERT_EQ(pos, h->pos);
    ASSERT_EQ(HIST_CHUNK_OPS, h->count);
    ASSERT_EQ(1, h->chunk_count);

    ASSERT_TRUE(brd_history_reserve(h, 1));
    ASSERT_EQ(2, h->chunk_count);
}

UTEST_F(HistFixture, UndoRedoRoundTrip)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 2, 3, (const uint8_t *)"q", 1, 2, 3, 2, 4);

    BrdUndoOp undone;
    ASSERT_TRUE(brd_history_undo(h, &undone));

    BrdUndoOp redone;
    ASSERT_TRUE(brd_history_redo(h, &redone));
    ASSERT_EQ(undone.type, redone.type);
    ASSERT_EQ(undone.row,  redone.row);
    ASSERT_EQ(undone.col,  redone.col);
    ASSERT_TRUE(op_text_eq(&redone, "q"));
}

UTEST_F(HistFixture, EmptyHistoryUndoRedoFail)
{
    BrdHistory *h = &utest_fixture->hist;
    BrdUndoOp op;
    ASSERT_FALSE(brd_history_undo(h, &op));
    ASSERT_FALSE(brd_history_redo(h, &op));
}

/* ── coalescing: INSERT ─────────────────────────────────────────────── */

UTEST_F(HistFixture, InsertCoalescesAtAdjacentColumns)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 1, (const uint8_t *)"b", 1, 0, 1, 0, 2);

    ASSERT_EQ(1, h->pos);

    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_TRUE(op_text_eq(&op, "ab"));
    ASSERT_EQ(0, op.col);
    ASSERT_EQ(0, op.caret_col_before);
    ASSERT_EQ(2, op.caret_col_after);
}

/* Multi-byte codepoints coalesce the same way: adjacency is measured in
 * bytes, and a 2-byte Cyrillic character advances the column by 2. */
UTEST_F(HistFixture, InsertCoalescesAcrossMultibyteChars)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"\xD0\xBF", 2,
                     0, 0, 0, 2);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 2, (const uint8_t *)"\xD1\x80", 2,
                     0, 2, 0, 4);

    ASSERT_EQ(1, h->pos);

    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_EQ(4u, op.text_len);
    ASSERT_EQ(0, memcmp(*(uint8_t **)op.text_handle, "\xD0\xBF\xD1\x80", 4));
    ASSERT_EQ(0, op.col);
}

UTEST_F(HistFixture, InsertDoesNotCoalesceAcrossNonAdjacentColumn)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 5, (const uint8_t *)"b", 1, 0, 5, 0, 6);

    ASSERT_EQ(2, h->pos);
}

UTEST_F(HistFixture, InsertDoesNotCoalesceAcrossDifferentRow)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 1, 0, (const uint8_t *)"b", 1, 1, 0, 1, 1);

    ASSERT_EQ(2, h->pos);
}

UTEST_F(HistFixture, InsertDoesNotCoalesceAcrossDifferentType)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_FWD, 0, 1, (const uint8_t *)"x", 1, 0, 1, 0, 1);

    ASSERT_EQ(2, h->pos);
}

UTEST_F(HistFixture, SealBreaksInsertCoalescing)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);
    brd_history_seal(h);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 1, (const uint8_t *)"b", 1, 0, 1, 0, 2);

    ASSERT_EQ(2, h->pos);

    BrdUndoOp second;
    ASSERT_TRUE(brd_history_undo(h, &second));
    ASSERT_TRUE(op_text_eq(&second, "b"));

    BrdUndoOp first;
    ASSERT_TRUE(brd_history_undo(h, &first));
    ASSERT_TRUE(op_text_eq(&first, "a"));
}

/* ── coalescing: DELETE_FWD ──────────────────────────────────────────── */

UTEST_F(HistFixture, DeleteFwdCoalescesAtSameColumn)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_FWD, 0, 3, (const uint8_t *)"x", 1, 0, 3, 0, 3);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_FWD, 0, 3, (const uint8_t *)"y", 1, 0, 3, 0, 3);

    ASSERT_EQ(1, h->pos);

    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_TRUE(op_text_eq(&op, "xy"));
}

/* ── coalescing: DELETE_BACK (backward growth) ───────────────────────── */

UTEST_F(HistFixture, DeleteBackCoalescesAtAdjacentDecreasingColumns)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_BACK, 0, 1, (const uint8_t *)"b", 1, 0, 2, 0, 1);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_BACK, 0, 0, (const uint8_t *)"a", 1, 0, 1, 0, 0);

    ASSERT_EQ(1, h->pos);

    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_TRUE(op_text_eq(&op, "ab"));
    ASSERT_EQ(0, op.col);
    ASSERT_EQ(2, op.caret_col_before);
    ASSERT_EQ(0, op.caret_col_after);
}

UTEST_F(HistFixture, DeleteBackCoalescesThroughThreePresses)
{
    BrdHistory *h = &utest_fixture->hist;
    /* Backspacing "hello" from the end three times: 'o','l','l' — the
     * PREPEND direction must restore the original left-to-right order. */
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_BACK, 0, 4, (const uint8_t *)"o", 1, 0, 5, 0, 4);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_BACK, 0, 3, (const uint8_t *)"l", 1, 0, 4, 0, 3);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_BACK, 0, 2, (const uint8_t *)"l", 1, 0, 3, 0, 2);

    ASSERT_EQ(1, h->pos);

    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_TRUE(op_text_eq(&op, "llo"));
    ASSERT_EQ(2, op.col);
    ASSERT_EQ(5, op.caret_col_before);
    ASSERT_EQ(2, op.caret_col_after);
}

UTEST_F(HistFixture, DeleteBackDoesNotCoalesceAcrossNonAdjacentColumn)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_BACK, 0, 4, (const uint8_t *)"b", 1, 0, 5, 0, 4);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_BACK, 0, 8, (const uint8_t *)"a", 1, 0, 9, 0, 8);

    ASSERT_EQ(2, h->pos);
}

UTEST_F(HistFixture, DeleteBackDoesNotCoalesceAcrossDifferentRow)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_BACK, 0, 4, (const uint8_t *)"b", 1, 0, 5, 0, 4);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_BACK, 1, 0, (const uint8_t *)"a", 1, 1, 1, 1, 0);

    ASSERT_EQ(2, h->pos);
}

UTEST_F(HistFixture, SealBreaksDeleteBackCoalescing)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_BACK, 0, 4, (const uint8_t *)"b", 1, 0, 5, 0, 4);
    brd_history_seal(h);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_BACK, 0, 3, (const uint8_t *)"a", 1, 0, 4, 0, 3);

    ASSERT_EQ(2, h->pos);
}

/* ── redo-tail invalidation ──────────────────────────────────────────── */

UTEST_F(HistFixture, PushAfterUndoDropsRedoTail)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);
    brd_history_seal(h);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 1, (const uint8_t *)"b", 1, 0, 1, 0, 2);

    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_EQ(1, h->pos);
    ASSERT_EQ(2, h->count);

    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 1, (const uint8_t *)"c", 1, 0, 1, 0, 2);
    ASSERT_EQ(2, h->pos);
    ASSERT_EQ(2, h->count);

    BrdUndoOp redo_attempt;
    ASSERT_FALSE(brd_history_redo(h, &redo_attempt));

    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_TRUE(op_text_eq(&op, "c"));
}

/* ── ENTER / MERGE: zero-payload ops never coalesce ──────────────────── */

UTEST_F(HistFixture, DiscardRedoDropsUndoneGroup)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, 0, 0,
                     (const uint8_t *)"a", 1, 0, 0, 0, 1);
    brd_history_begin_group(h);
    brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, 1, 0,
                     (const uint8_t *)"b", 1, 1, 0, 1, 1);
    brd_history_end_group(h);
    ASSERT_EQ(2, h->pos);
    ASSERT_EQ(2, h->count);

    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_EQ(1, h->pos);
    brd_history_discard_redo(utest_fixture->pool, h);
    ASSERT_EQ(1, h->pos);
    ASSERT_EQ(1, h->count);

    BrdUndoOp redo_attempt;
    ASSERT_FALSE(brd_history_redo(h, &redo_attempt));
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_TRUE(op_text_eq(&op, "a"));
    ASSERT_EQ(0, h->pos);
    ASSERT_FALSE(brd_history_undo(h, &redo_attempt));

    /* The history stays writable after the discard. */
    brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, 0, 0,
                     (const uint8_t *)"c", 1, 0, 0, 0, 1);
    ASSERT_EQ(1, h->pos);
    ASSERT_EQ(1, h->count);
}

UTEST_F(HistFixture, EnterNeverCoalescesEvenAtSamePosition)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_ENTER, 5, 3, NULL, 0, 5, 3, 6, 0);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_ENTER, 5, 3, NULL, 0, 5, 3, 6, 0);

    ASSERT_EQ(2, h->pos);
}

UTEST_F(HistFixture, PushMergeStashesRestoreEol)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push_merge(utest_fixture->pool, h,
                           2, 7, BRD_EOL_CRLF,
                           3, 0, 2, 7);
    ASSERT_EQ(1, h->pos);

    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_EQ((int)BRD_OP_MERGE, (int)op.type);
    ASSERT_EQ(2, op.row);
    ASSERT_EQ(7, op.col);
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)op.head_eol);
    ASSERT_EQ(0u, op.text_len);
}

UTEST_F(HistFixture, PushEnterStashesEol)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push_enter(utest_fixture->pool, h,
                           4, 2, BRD_EOL_LF,
                           4, 2, 5, 0);
    ASSERT_EQ(1, h->pos);

    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_EQ((int)BRD_OP_ENTER, (int)op.type);
    ASSERT_EQ((int)BRD_EOL_LF, (int)op.head_eol);
    ASSERT_EQ(0u, op.text_len);
}

UTEST_F(HistFixture, MergeEolDoesNotLeakIntoOtherOps)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push_merge(utest_fixture->pool, h,
                           0, 0, BRD_EOL_CRLF, 0, 0, 0, 0);
    brd_history_seal(h);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"z", 1, 0, 0, 0, 1);

    BrdUndoOp insert_op;
    ASSERT_TRUE(brd_history_undo(h, &insert_op));
    ASSERT_EQ((int)BRD_EOL_NONE, (int)insert_op.head_eol);
}

/* ── explicit groups ─────────────────────────────────────────────────── */

UTEST_F(HistFixture, StandalonePushIsItsOwnGroup)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_ENTER, 0, 0, NULL, 0, 0, 0, 1, 0);
    brd_history_seal(h);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_ENTER, 1, 0, NULL, 0, 1, 0, 2, 0);

    ASSERT_TRUE(brd_history_op(h, 0)->group_start);
    ASSERT_TRUE(brd_history_op(h, 1)->group_start);
}

UTEST_F(HistFixture, GroupMarksOnlyItsFirstPush)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_begin_group(h);
    brd_history_push_merge(utest_fixture->pool, h, 0, 5, BRD_EOL_LF, 0, 0, 0, 5);
    brd_history_push_merge(utest_fixture->pool, h, 0, 8, BRD_EOL_LF, 0, 0, 0, 8);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_FWD, 0, 3, (const uint8_t *)"xxxxxxx", 7,
                     0, 3, 0, 3);
    brd_history_end_group(h);

    ASSERT_EQ(3, h->pos);
    ASSERT_TRUE (brd_history_op(h, 0)->group_start);
    ASSERT_FALSE(brd_history_op(h, 1)->group_start);
    ASSERT_FALSE(brd_history_op(h, 2)->group_start);
}

UTEST_F(HistFixture, NestedGroupsOnlyOutermostMarks)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_begin_group(h);
      brd_history_push(utest_fixture->pool, h,
                       BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);
      brd_history_begin_group(h);
        brd_history_push(utest_fixture->pool, h,
                         BRD_OP_INSERT, 1, 0, (const uint8_t *)"b", 1, 1, 0, 1, 1);
      brd_history_end_group(h);
      brd_history_push(utest_fixture->pool, h,
                       BRD_OP_INSERT, 2, 0, (const uint8_t *)"c", 1, 2, 0, 2, 1);
    brd_history_end_group(h);

    ASSERT_EQ(3, h->pos);
    ASSERT_TRUE (brd_history_op(h, 0)->group_start);
    ASSERT_FALSE(brd_history_op(h, 1)->group_start);
    ASSERT_FALSE(brd_history_op(h, 2)->group_start);
}

UTEST_F(HistFixture, EmptyGroupIsHarmless)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_begin_group(h);
    brd_history_end_group(h);

    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);
    ASSERT_TRUE(brd_history_op(h, 0)->group_start);
}

UTEST_F(HistFixture, EndGroupSealsAgainstFollowingPush)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_begin_group(h);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);
    brd_history_end_group(h);

    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 1, (const uint8_t *)"b", 1, 0, 1, 0, 2);

    ASSERT_EQ(2, h->pos);
    ASSERT_TRUE(brd_history_op(h, 1)->group_start);
}

UTEST_F(HistFixture, BeginGroupSealsAgainstPrecedingPush)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);
    brd_history_begin_group(h);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 1, (const uint8_t *)"b", 1, 0, 1, 0, 2);
    brd_history_end_group(h);

    ASSERT_EQ(2, h->pos);
    ASSERT_TRUE(brd_history_op(h, 0)->group_start);
    ASSERT_TRUE(brd_history_op(h, 1)->group_start);
}

UTEST_F(HistFixture, GroupRoundTripsAsOneActionViaUndoRedo)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_begin_group(h);
    brd_history_push_merge(utest_fixture->pool, h, 0, 5, BRD_EOL_LF, 0, 3, 0, 5);
    brd_history_push_merge(utest_fixture->pool, h, 0, 8, BRD_EOL_LF, 0, 3, 0, 8);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_FWD, 0, 3, (const uint8_t *)"lobigwo", 7,
                     0, 3, 0, 3);
    brd_history_end_group(h);
    ASSERT_EQ(3, h->pos);

    int steps = 0;
    BrdUndoOp op;
    do {
        ASSERT_TRUE(brd_history_undo(h, &op));
        steps++;
    } while (!op.group_start);
    ASSERT_EQ(3, steps);
    ASSERT_EQ(0, h->pos);

    steps = 0;
    bool done;
    do {
        ASSERT_TRUE(brd_history_redo(h, &op));
        steps++;
        done = brd_history_redo_group_boundary(h);
    } while (!done);
    ASSERT_EQ(3, steps);
    ASSERT_EQ(3, h->pos);
}

UTEST_F(HistFixture, GroupRangeAnnotatesFirstOp)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_begin_group_range(h, 0, 3, 2, 2, false, NULL);
    brd_history_push_merge(utest_fixture->pool, h, 0, 5, BRD_EOL_LF, 0, 3, 0, 5);
    brd_history_push_merge(utest_fixture->pool, h, 0, 8, BRD_EOL_LF, 0, 3, 0, 8);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_FWD, 0, 3, (const uint8_t *)"lobigwo", 7,
                     0, 3, 0, 3);
    brd_history_end_group(h);

    ASSERT_TRUE (brd_history_op(h, 0)->group_start);
    ASSERT_TRUE (brd_history_op(h, 0)->has_range);
    ASSERT_EQ(0, brd_history_op(h, 0)->range_row0);
    ASSERT_EQ(3, brd_history_op(h, 0)->range_col0);
    ASSERT_EQ(2, brd_history_op(h, 0)->range_row1);
    ASSERT_EQ(2, brd_history_op(h, 0)->range_col1);
    ASSERT_FALSE(brd_history_op(h, 0)->range_is_insert);
    ASSERT_FALSE(brd_history_op(h, 1)->has_range);
    ASSERT_FALSE(brd_history_op(h, 2)->has_range);
}

UTEST_F(HistFixture, EmptyGroupRangeDoesNotLeakIntoNextGroup)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_begin_group_range(h, 0, 0, 5, 0, false, NULL);
    brd_history_end_group(h);

    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);
    ASSERT_TRUE (brd_history_op(h, 0)->group_start);
    ASSERT_FALSE(brd_history_op(h, 0)->has_range);
}

UTEST_F(HistFixture, NestedPlainGroupInsideRangeGroupKeepsTheRange)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_begin_group_range(h, 1, 0, 3, 4, true, NULL);
      brd_history_begin_group(h);
        brd_history_push(utest_fixture->pool, h,
                         BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);
      brd_history_end_group(h);
    brd_history_end_group(h);

    ASSERT_TRUE(brd_history_op(h, 0)->has_range);
    ASSERT_EQ(1, brd_history_op(h, 0)->range_row0);
    ASSERT_EQ(3, brd_history_op(h, 0)->range_row1);
}

/* ── selection snapshots ─────────────────────────────────────────────── */

static BrdOpSelSnap make_snap(bool live)
{
    BrdOpSelSnap s;
    memset(&s, live ? 0xA5 : 0, sizeof s);
    if (live) s.data[0] = 1;
    return s;
}

static bool snap_is_zero(const BrdOpSelSnap *s)
{
    BrdOpSelSnap zero = {0};
    return memcmp(s, &zero, sizeof zero) == 0;
}

static bool snap_is(const BrdOpSelSnap *s, const BrdOpSelSnap *expect)
{
    return memcmp(s, expect, sizeof *s) == 0;
}

UTEST_F(HistFixture, PreSelLivesOnlyOnGroupStartOp)
{
    BrdHistory *h = &utest_fixture->hist;
    BrdOpSelSnap pre = make_snap(true);
    brd_history_begin_group_range(h, 1, 2, 1, 9, true, &pre);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_FWD, 1, 2, (const uint8_t *)"de", 2,
                     1, 9, 1, 2);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 1, 2, (const uint8_t *)"X", 1,
                     1, 2, 1, 3);
    brd_history_end_group(h);

    ASSERT_TRUE(brd_history_op(h, 0)->group_start);
    ASSERT_TRUE(snap_is(&brd_history_op(h, 0)->pre_sel, &pre));
    ASSERT_TRUE(snap_is_zero(&brd_history_op(h, 0)->post_sel));
    ASSERT_TRUE(snap_is_zero(&brd_history_op(h, 1)->pre_sel));
}

UTEST_F(HistFixture, CoalesceInsideGroupKeepsPreSel)
{
    BrdHistory *h = &utest_fixture->hist;
    BrdOpSelSnap pre = make_snap(true);
    brd_history_begin_group_range(h, 1, 2, 1, 4, false, &pre);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_FWD, 1, 2, (const uint8_t *)"de", 2,
                     1, 9, 1, 2);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_FWD, 1, 2, (const uint8_t *)"fg", 2,
                     1, 4, 1, 2);
    brd_history_end_group(h);

    ASSERT_EQ(1, h->pos);          /* the second delete merged in */
    ASSERT_TRUE(snap_is(&brd_history_op(h, 0)->pre_sel, &pre));   /* untouched */
}

UTEST_F(HistFixture, PostSelAttachesToTopEntry)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);

    BrdOpSelSnap post = make_snap(true);
    brd_history_set_group_post(h, &post);
    ASSERT_TRUE(snap_is(&brd_history_op(h, 0)->post_sel, &post));
}

UTEST_F(HistFixture, PostSelWithoutLiveSelectionIsNoOpForRestore)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);

    BrdOpSelSnap post = make_snap(false);
    brd_history_set_group_post(h, &post);
    ASSERT_TRUE(snap_is_zero(&brd_history_op(h, 0)->post_sel));
}

UTEST_F(HistFixture, PreSelDefaultsToNoneWithoutCapture)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_begin_group_range(h, 1, 2, 1, 9, true, NULL);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_DELETE_FWD, 1, 2, (const uint8_t *)"de", 2,
                     1, 9, 1, 2);
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 1, 2, (const uint8_t *)"X", 1,
                     1, 2, 1, 3);
    brd_history_end_group(h);

    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"z", 1, 0, 0, 0, 1);

    ASSERT_TRUE(snap_is_zero(&brd_history_op(h, 0)->pre_sel));
    ASSERT_TRUE(snap_is_zero(&brd_history_op(h, 1)->pre_sel));
    ASSERT_TRUE(snap_is_zero(&brd_history_op(h, 2)->pre_sel));
}

UTEST_F(HistFixture, EmptyRangeGroupClearsPendingPre)
{
    BrdHistory *h = &utest_fixture->hist;
    BrdOpSelSnap pre = make_snap(true);
    brd_history_begin_group_range(h, 0, 0, 5, 0, false, &pre);
    brd_history_end_group(h);

    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);
    ASSERT_TRUE (brd_history_op(h, 0)->group_start);
    ASSERT_FALSE(brd_history_op(h, 0)->has_range);
    ASSERT_TRUE(snap_is_zero(&brd_history_op(h, 0)->pre_sel));
}

UTEST_F(HistFixture, StateIdsAreFreshAndTrackTheTopEntry)
{
    BrdHistory *h = &utest_fixture->hist;
    ASSERT_EQ((uint64_t)0, h->state_seq);

    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"a", 1, 0, 0, 0, 1);
    uint64_t first = brd_history_op(h, 0)->state_id;
    ASSERT_TRUE(first != 0);
    ASSERT_EQ(first, h->state_seq);

    /* coalescing refreshes the id of the entry it grows */
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 1, (const uint8_t *)"b", 1, 0, 1, 0, 2);
    ASSERT_EQ(1, h->count);
    ASSERT_TRUE(brd_history_op(h, 0)->state_id > first);
    uint64_t grown = brd_history_op(h, 0)->state_id;

    /* undo/redo move pos only: the entry keeps its id */
    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_EQ(0, h->pos);
    ASSERT_EQ(grown, op.state_id);
    ASSERT_TRUE(brd_history_redo(h, &op));
    ASSERT_EQ(1, h->pos);
    ASSERT_EQ(grown, brd_history_op(h, 0)->state_id);

    /* a new branch after undo gets a fresh id, never the old one */
    ASSERT_TRUE(brd_history_undo(h, &op));
    brd_history_push(utest_fixture->pool, h,
                     BRD_OP_INSERT, 0, 0, (const uint8_t *)"c", 1, 0, 0, 0, 1);
    ASSERT_EQ(1, h->count);
    ASSERT_TRUE(brd_history_op(h, 0)->state_id > grown);
}

/* ── prepared plans ─────────────────────────────────────────────────── */

static BrdHistPush push_insert(int row, int col,
                               const char *text, int len)
{
    BrdHistPush p;
    memset(&p, 0, sizeof p);
    p.type = BRD_OP_INSERT;
    p.row = row;
    p.col = col;
    p.text = (const uint8_t *)text;
    p.text_len = (uint32_t)len;
    p.caret_rb = row;
    p.caret_cb = col;
    p.caret_ra = row;
    p.caret_ca = col + len;
    return p;
}

UTEST_F(HistFixture, PreparedPlanNewEntry)
{
    BrdHistory *h = &utest_fixture->hist;
    BrdHistPush p = push_insert(0, 5, "x", 1);
    BrdHistPlan plan;

    ASSERT_TRUE(brd_history_prepare_plan(utest_fixture->pool, h, &p, 1,
                                         false, &plan));
    ASSERT_EQ(1, plan.count);
    ASSERT_FALSE(plan.item[0].coalesce);
    ASSERT_EQ(0, h->pos);

    brd_history_push_plan(utest_fixture->pool, h, &p, 1, &plan);
    ASSERT_EQ(1, h->pos);

    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_TRUE(op_text_eq(&op, "x"));
}

UTEST_F(HistFixture, PreparedPlanCoalescesExisting)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, 0, 0,
                     (const uint8_t *)"a", 1, 0, 0, 0, 1);

    BrdHistPush p = push_insert(0, 1, "b", 1);
    BrdHistPlan plan;
    ASSERT_TRUE(brd_history_prepare_plan(utest_fixture->pool, h, &p, 1,
                                         false, &plan));
    ASSERT_TRUE(plan.item[0].coalesce);
    ASSERT_EQ(0, plan.item[0].prev_index);

    brd_history_push_plan(utest_fixture->pool, h, &p, 1, &plan);
    ASSERT_EQ(1, h->pos);

    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_TRUE(op_text_eq(&op, "ab"));
}

UTEST_F(HistFixture, PreparedPlanCoalescesPlannedEntry)
{
    BrdHistory *h = &utest_fixture->hist;
    BrdHistPush ps[2] = {
        push_insert(0, 0, "a", 1),
        push_insert(0, 1, "b", 1),
    };
    size_t b0 = 0, by0 = 0;
    flo_live_state(utest_fixture->pool, &b0, &by0);

    BrdHistPlan plan;
    ASSERT_TRUE(brd_history_prepare_plan(utest_fixture->pool, h, ps, 2,
                                         false, &plan));
    ASSERT_FALSE(plan.item[0].coalesce);
    ASSERT_TRUE(plan.item[1].coalesce);
    ASSERT_EQ(0, plan.item[1].prev_index);

    brd_history_prep_abort(utest_fixture->pool, h, &plan);
    ASSERT_EQ(0, plan.count);
    size_t b1 = 0, by1 = 0;
    flo_live_state(utest_fixture->pool, &b1, &by1);
    ASSERT_EQ(b0, b1);
    ASSERT_EQ(by0, by1);

    ASSERT_TRUE(brd_history_prepare_plan(utest_fixture->pool, h, ps, 2,
                                         false, &plan));
    brd_history_push_plan(utest_fixture->pool, h, ps, 2, &plan);
    ASSERT_EQ(1, h->pos);

    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_TRUE(op_text_eq(&op, "ab"));
}

UTEST_F(HistFixture, PreparedPlanHonorsBeginGroupSeal)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, 0, 0,
                     (const uint8_t *)"a", 1, 0, 0, 0, 1);

    BrdHistPush p = push_insert(0, 1, "b", 1);
    BrdHistPlan plan;
    ASSERT_TRUE(brd_history_prepare_plan(utest_fixture->pool, h, &p, 1,
                                         true, &plan));
    ASSERT_FALSE(plan.item[0].coalesce);

    brd_history_begin_group(h);
    brd_history_push_plan(utest_fixture->pool, h, &p, 1, &plan);
    brd_history_end_group(h);

    ASSERT_EQ(2, h->pos);
    ASSERT_TRUE(brd_history_op(h, 1)->group_start);
    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_TRUE(op_text_eq(&op, "b"));
}

UTEST_F(HistFixture, PrepareFailureLeavesHistoryAndPool)
{
    BrdHistory *h = &utest_fixture->hist;
    size_t b0 = 0, by0 = 0;
    flo_live_state(utest_fixture->pool, &b0, &by0);

    flo_debug_fail_at(utest_fixture->pool, 1);
    BrdHistPush p = push_insert(0, 0, "x", 1);
    BrdHistPlan plan;
    ASSERT_FALSE(brd_history_prepare_plan(utest_fixture->pool, h, &p, 1,
                                          false, &plan));
    ASSERT_EQ(0, plan.count);
    ASSERT_EQ(0, h->pos);

    size_t b1 = 0, by1 = 0;
    flo_live_state(utest_fixture->pool, &b1, &by1);
    ASSERT_EQ(b0, b1);
    ASSERT_EQ(by0, by1);
}

UTEST_F(HistFixture, PrepareFailureFreesEarlierItems)
{
    BrdHistory *h = &utest_fixture->hist;
    size_t b0 = 0, by0 = 0;
    flo_live_state(utest_fixture->pool, &b0, &by0);

    BrdHistPush ps[2] = {
        push_insert(0, 0, "a", 1),
        push_insert(1, 0, "b", 1),
    };
    flo_debug_fail_at(utest_fixture->pool, 2);
    BrdHistPlan plan;
    ASSERT_FALSE(brd_history_prepare_plan(utest_fixture->pool, h, ps, 2,
                                          false, &plan));
    ASSERT_EQ(0, plan.count);

    size_t b1 = 0, by1 = 0;
    flo_live_state(utest_fixture->pool, &b1, &by1);
    ASSERT_EQ(b0, b1);
    ASSERT_EQ(by0, by1);
}

UTEST_F(HistFixture, AbortCoalescingRestoresPayload)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, 0, 0,
                     (const uint8_t *)"a", 1, 0, 0, 0, 1);

    BrdUndoOp *op = brd_history_op(h, 0);
    uint32_t old_len = op->text_len;
    size_t b0 = 0, by0 = 0;
    flo_live_state(utest_fixture->pool, &b0, &by0);

    BrdHistPush p = push_insert(0, 1, "b", 1);
    BrdHistPlan plan;
    ASSERT_TRUE(brd_history_prepare_plan(utest_fixture->pool, h, &p, 1,
                                         false, &plan));
    ASSERT_TRUE(plan.item[0].coalesce);

    brd_history_prep_abort(utest_fixture->pool, h, &plan);
    ASSERT_EQ(0, plan.count);
    ASSERT_EQ(old_len, op->text_len);
    ASSERT_TRUE(op_text_eq(op, "a"));

    size_t b1 = 0, by1 = 0;
    flo_live_state(utest_fixture->pool, &b1, &by1);
    ASSERT_EQ(b0, b1);
    ASSERT_EQ(by0, by1);
}

UTEST_F(HistFixture, PreparedPushDoesNotAllocate)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, 0, 0,
                     (const uint8_t *)"a", 1, 0, 0, 0, 1);

    BrdHistPush ps[2] = {
        push_insert(0, 1, "b", 1),
        push_insert(0, 2, "c", 1),
    };
    BrdHistPlan plan;
    ASSERT_TRUE(brd_history_prepare_plan(utest_fixture->pool, h, ps, 2,
                                         false, &plan));
    ASSERT_TRUE(plan.item[0].coalesce);
    ASSERT_TRUE(plan.item[1].coalesce);
    ASSERT_EQ(0, plan.item[0].prev_index);
    ASSERT_EQ(0, plan.item[1].prev_index);

    flo_debug_noalloc(utest_fixture->pool, true);
    brd_history_push_plan(utest_fixture->pool, h, ps, 2, &plan);
    flo_debug_noalloc(utest_fixture->pool, false);

    ASSERT_EQ(1, h->pos);
    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_TRUE(op_text_eq(&op, "abc"));
}

UTEST_F(HistFixture, PreparedNewEntryDoesNotAllocate)
{
    BrdHistory *h = &utest_fixture->hist;
    BrdHistPush p = push_insert(3, 4, "x", 1);
    BrdHistPlan plan;
    ASSERT_TRUE(brd_history_prepare_plan(utest_fixture->pool, h, &p, 1,
                                         false, &plan));

    flo_debug_noalloc(utest_fixture->pool, true);
    brd_history_push_plan(utest_fixture->pool, h, &p, 1, &plan);
    flo_debug_noalloc(utest_fixture->pool, false);

    ASSERT_EQ(1, h->pos);
    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_TRUE(op_text_eq(&op, "x"));
}

UTEST_F(HistFixture, PrepareKeepsRedoTail)
{
    BrdHistory *h = &utest_fixture->hist;
    brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, 0, 0,
                     (const uint8_t *)"a", 1, 0, 0, 0, 1);
    brd_history_seal(h);
    brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, 1, 0,
                     (const uint8_t *)"b", 1, 1, 0, 1, 1);
    brd_history_seal(h);

    BrdUndoOp undone;
    ASSERT_TRUE(brd_history_undo(h, &undone));
    ASSERT_EQ(1, h->pos);
    ASSERT_EQ(2, h->count);

    BrdHistPush p = push_insert(2, 0, "c", 1);
    BrdHistPlan plan;
    ASSERT_TRUE(brd_history_prepare_plan(utest_fixture->pool, h, &p, 1,
                                         false, &plan));
    ASSERT_EQ(1, h->pos);
    ASSERT_EQ(2, h->count);

    /* Abort first: the redo tail must still be reachable. */
    brd_history_prep_abort(utest_fixture->pool, h, &plan);
    BrdUndoOp redone;
    ASSERT_TRUE(brd_history_redo(h, &redone));
    ASSERT_TRUE(op_text_eq(&redone, "b"));
    ASSERT_TRUE(brd_history_undo(h, &undone));

    ASSERT_TRUE(brd_history_prepare_plan(utest_fixture->pool, h, &p, 1,
                                         false, &plan));
    brd_history_push_plan(utest_fixture->pool, h, &p, 1, &plan);
    ASSERT_EQ(2, h->pos);
    ASSERT_EQ(2, h->count);
    ASSERT_TRUE(op_text_eq(brd_history_op(h, 1), "c"));
    ASSERT_FALSE(brd_history_redo(h, &redone));
}

UTEST_F(HistFixture, InitStampsDefaultCap)
{
    ASSERT_EQ((uint64_t)BRD_HIST_BYTES_MAX, utest_fixture->hist.max_bytes);
}

UTEST_F(HistFixture, ReserveRefusesPastCap)
{
    BrdHistory *h = &utest_fixture->hist;
    h->max_bytes = 2u * (uint64_t)sizeof(BrdHistChunk);
                                           /* exactly two chunks */
    for (int i = 0; i < 2 * HIST_CHUNK_OPS; i++)
        brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, i, 0,
                         (const uint8_t *)"x", 1, i, 0, i, 1);
    ASSERT_EQ(2 * HIST_CHUNK_OPS, h->pos);
    ASSERT_EQ(2, h->chunk_count);
    ASSERT_TRUE(brd_history_heap_bytes(h) <= h->max_bytes);

    uint64_t mark = brd_oom_mark();
    ASSERT_FALSE(brd_history_reserve(h, 1));
    ASSERT_EQ(BRD_OOM_KIND_HISTORY, brd_oom_unrecovered_since(mark));
    ASSERT_EQ(2 * HIST_CHUNK_OPS, h->pos);
    ASSERT_EQ(2 * HIST_CHUNK_OPS, h->count);
    ASSERT_TRUE(brd_history_heap_bytes(h) <= h->max_bytes);
}


/* 4095/4096/4097 straddle the first chunk boundary; trim advances head
 * instead of copying entries. */
UTEST_F(HistFixture, ChunkBoundariesAndTrimAcross)
{
    BrdHistory *h = &utest_fixture->hist;
    h->max_bytes = 3u * 1024u * 1024u;
    for (int i = 0; i < HIST_CHUNK_OPS + 1; i++)
        brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, i, 0,
                         (const uint8_t *)"x", 1, i, 0, i, 1);
    ASSERT_EQ(HIST_CHUNK_OPS + 1, h->pos);
    ASSERT_EQ(2, h->chunk_count);

    BrdUndoOp op;
    ASSERT_TRUE(brd_history_undo(h, &op));      /* entry 4096: chunk 1 */
    ASSERT_TRUE(op_text_eq(&op, "x"));
    ASSERT_TRUE(brd_history_undo(h, &op));      /* entry 4095: chunk 0 */
    ASSERT_TRUE(op_text_eq(&op, "x"));
    ASSERT_TRUE(brd_history_redo(h, &op));
    ASSERT_TRUE(brd_history_redo(h, &op));
    ASSERT_EQ(HIST_CHUNK_OPS + 1, h->pos);

    ASSERT_EQ(HIST_CHUNK_OPS - 1,
              brd_history_trim_to(utest_fixture->pool, h,
                                  HIST_CHUNK_OPS - 1));
    ASSERT_EQ(2, h->pos);
    ASSERT_EQ(2, h->count);
    ASSERT_EQ(2, h->chunk_count);
    ASSERT_EQ(HIST_CHUNK_OPS - 1, h->head);
    ASSERT_TRUE(op_text_eq(brd_history_op(h, 0), "x"));
    ASSERT_TRUE(op_text_eq(brd_history_op(h, 1), "x"));

    ASSERT_EQ(2, brd_history_trim_to(utest_fixture->pool, h, 2));
    ASSERT_EQ(0, h->count);
    ASSERT_EQ(0, h->chunk_count);
    ASSERT_EQ(0, h->head);
    ASSERT_EQ((uint64_t)0, brd_history_heap_bytes(h));
    ASSERT_FALSE(brd_history_undo(h, &op));
}

/* Coalescing targets an entry in the previous chunk. */
UTEST_F(HistFixture, CoalesceIntoPreviousChunk)
{
    BrdHistory *h = &utest_fixture->hist;
    h->max_bytes = 3u * 1024u * 1024u;
    for (int i = 0; i < HIST_CHUNK_OPS; i++)
        brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, i, 0,
                         (const uint8_t *)"x", 1, i, 0, i, 1);
    ASSERT_EQ(1, h->chunk_count);

    brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT,
                     HIST_CHUNK_OPS - 1, 1, (const uint8_t *)"y", 1,
                     HIST_CHUNK_OPS - 1, 1, HIST_CHUNK_OPS - 1, 2);
    ASSERT_EQ(HIST_CHUNK_OPS, h->pos);
    ASSERT_TRUE(op_text_eq(brd_history_op(h, HIST_CHUNK_OPS - 1), "xy"));
}

/* A prepared plan keeps the chunk it reserved even when its first push
 * lands exactly at a chunk boundary and fills that chunk. */
UTEST_F(HistFixture, PreparedPlanKeepsReservedBoundaryChunk)
{
    BrdHistory *h = &utest_fixture->hist;
    h->max_bytes = 3u * 1024u * 1024u;
    for (int i = 0; i < HIST_CHUNK_OPS - 1; i++)
        brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, i, 0,
                         (const uint8_t *)"x", 1, i, 0, i, 1);
    ASSERT_EQ(HIST_CHUNK_OPS - 1, h->pos);
    ASSERT_EQ(1, h->chunk_count);

    BrdHistPush ps[2] = {
        push_insert(0, 0, "a", 1),
        push_insert(1, 0, "b", 1),
    };
    ps[0].type = BRD_OP_DELETE_FWD;
    BrdHistPlan plan;
    ASSERT_TRUE(brd_history_prepare_plan(utest_fixture->pool, h, ps, 2,
                                         true, &plan));
    ASSERT_EQ(2, plan.count);
    ASSERT_EQ(2, h->chunk_count);

    brd_history_begin_group(h);
    brd_history_push_plan(utest_fixture->pool, h, ps, 2, &plan);
    brd_history_end_group(h);

    ASSERT_EQ(HIST_CHUNK_OPS + 1, h->pos);
    ASSERT_EQ(HIST_CHUNK_OPS + 1, h->count);
    ASSERT_EQ(2, h->chunk_count);
    ASSERT_TRUE(op_text_eq(brd_history_op(h, HIST_CHUNK_OPS - 1), "a"));
    ASSERT_TRUE(op_text_eq(brd_history_op(h, HIST_CHUNK_OPS), "b"));
}

/* Dropping the redo tail releases whole tail chunks and returns memory. */
UTEST_F(HistFixture, RedoTailDropReleasesTailChunks)
{
    BrdHistory *h = &utest_fixture->hist;
    h->max_bytes = 3u * 1024u * 1024u;
    for (int i = 0; i < HIST_CHUNK_OPS + 1; i++)
        brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, i, 0,
                         (const uint8_t *)"x", 1, i, 0, i, 1);
    ASSERT_EQ(2, h->chunk_count);

    BrdUndoOp op;
    for (int i = 0; i < 200; i++)
        ASSERT_TRUE(brd_history_undo(h, &op));
    ASSERT_EQ(HIST_CHUNK_OPS - 199, h->pos);

    brd_history_push(utest_fixture->pool, h, BRD_OP_INSERT, 9000, 0,
                     (const uint8_t *)"z", 1, 9000, 0, 9000, 1);
    ASSERT_EQ(1, h->chunk_count);
    ASSERT_EQ(HIST_CHUNK_OPS - 198, h->pos);
    ASSERT_EQ(HIST_CHUNK_OPS - 198, h->count);
    ASSERT_EQ((uint64_t)sizeof(BrdHistChunk),
              brd_history_heap_bytes(h));
    ASSERT_TRUE(op_text_eq(brd_history_op(h, h->pos - 1), "z"));
}

UTEST_MAIN()
