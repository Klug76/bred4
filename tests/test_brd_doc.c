#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_brd_doc.c — BrdDoc integration tests.
 *
 * Covers the editing stack together: gap buffer + history + line-array
 * manipulation, the way the future edit control will drive it. Columns
 * are byte offsets; ASCII test text keeps them equal to codepoint
 * columns for readability.
 *
 * The NEW tests at the bottom cover the faithful-save foundation:
 * clean lines are raw-buffer views (zero copies), edited lines round-trip
 * byte-exactly through the escape codec, content_version is monotonic.
 */

#include "utest.h"
#include "test_timing.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_grid.h"
#include "core/brd_series.h"
#include "core/brd_view.h"
#include "core/brd_save.h"
#include "core/brd_sesc.h"
#include "core/brd_cluster.h"
#include "core/lex/brd_lex.h"
#include "core/lex/brd_lex_vm_blob.h"
#include "core/brd_alloc.h"
#include "core/brd_oom.h"
#include "test_vmem.h"
#include <string.h>
#include <stdlib.h>
#include <time.h>
#if defined(__STDC_NO_THREADS__) || defined(BRED4_TEST_PTHREAD_SHIM)
#include "test_threads.h"
#else
#include <threads.h>
#endif
#ifdef _DEBUG
#include <crtdbg.h>
#endif

#include "test_brd_doc_common.h"

/* doc-only helpers: the stress binary uses only the fixture, line_eq and
 * count_broken_lines from test_brd_doc_common.h */

static BrdFile *make_file(const uint8_t *content, size_t len)
{
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    memcpy(buf, content, len);
    buf[len]     = 0;
    buf[len + 1] = 0;
    return brd_file_from_mem(buf, len);
}

static BrdDoc *open_doc(FloPool *pool, const char *text, BrdFile **file_out)
{
    BrdFile *f = make_file((const uint8_t *)text, strlen(text));
    BrdDoc *d = brd_doc_from_file(f, pool);
    brd_cells_recompute_max(d);
    *file_out = f;
    return d;
}

static BrdDoc *open_doc_bytes(FloPool *pool, const uint8_t *bytes, size_t len,
                              BrdEncoding enc, BrdFile **file_out)
{
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) return NULL;
    memcpy(buf, bytes, len);
    buf[len]     = 0;
    buf[len + 1] = 0;
    BrdFile *f = brd_file_from_mem_enc(buf, len, enc);
    if (!f) return NULL;
    BrdDoc *d = brd_doc_from_file(f, pool);
    if (!d) {
        brd_file_close(f);
        return NULL;
    }
    brd_cells_recompute_max(d);
    *file_out = f;
    return d;
}

#define ASSERT_ESCAPES(doc, want) do { \
    ASSERT_EQ((uint32_t)(want), (doc)->escape_count); \
    ASSERT_EQ((doc)->escape_count, brd_doc_recount_escapes(doc)); \
    ASSERT_TRUE(brd_doc_validate((doc), NULL)); \
} while (0)

static bool doc_bytes_eq(BrdDoc *doc, const char *expected)
{
    BrdSaveOpts opts = { .encoding = BRD_ENC_UTF8,
                         .eol_override = BRD_EOL_NONE, .bom = false };
    size_t len = 0;
    uint8_t *raw = brd_doc_serialize(doc, &opts, &len, NULL);
    size_t elen = strlen(expected);
    bool ok = (len == elen)
           && (elen == 0 || (raw && memcmp(raw, expected, elen) == 0));
    free(raw);
    return ok;
}

static void type_text(BrdDoc *doc, int row, int *col, const char *text)
{
    for (const char *p = text; *p; p++) {
        BrdEditInfo ei;
        int nr, nc;
        brd_doc_insert_cp(doc, row, *col, (uint32_t)(unsigned char)*p,
                          &ei, &nr, &nc);
        *col = nc;
    }
}

/* ── pool block classes ──────────────────────────────────────────────── */

/* A fresh document owns one LINES block; the first edit activates a line
 * (GAP) and records history (UNDO) without growing the line array. */
UTEST_F(DocFixture, PoolKindsFollowDocumentState)
{
    size_t kb[FLO_KIND_COUNT], kby[FLO_KIND_COUNT];
    flo_live_state_kind(utest_fixture->pool, kb, kby);
    ASSERT_EQ(1u, kb[FLO_KIND_LINES]);
    ASSERT_EQ(0u, kb[FLO_KIND_GAP]);
    ASSERT_EQ(0u, kb[FLO_KIND_UNDO]);

    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "hello");
    flo_live_state_kind(utest_fixture->pool, kb, kby);
    ASSERT_EQ(1u, kb[FLO_KIND_LINES]);
    ASSERT_EQ(1u, kb[FLO_KIND_GAP]);
    ASSERT_EQ(1u, kb[FLO_KIND_UNDO]);

    /* undo keeps the payload for redo: the UNDO class stays at one */
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    bool more = false;
    ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, &more,
                             NULL, NULL));
    flo_live_state_kind(utest_fixture->pool, kb, kby);
    ASSERT_EQ(1u, kb[FLO_KIND_UNDO]);
}

/* ══════════════════════════════════════════════════════════════════════
 * Insert
 * ══════════════════════════════════════════════════════════════════════ */

UTEST_F(DocFixture, InsertBuildsUpLine)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "hello");
    ASSERT_EQ(5, col);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "hello"));
}

UTEST_F(DocFixture, InsertInMiddleOfExistingText)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "helo");

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_cp(utest_fixture->doc, 0, 3, 'l', &ei, &nr, &nc);

    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "hello"));
    ASSERT_EQ(0, ei.delta_rows);
    ASSERT_EQ(1, ei.delta_cols);
    ASSERT_EQ(4, nc);
}

/* Cyrillic codepoints occupy 2 bytes each; the byte column advances by
 * the encoded length, and columns stay byte offsets. */
UTEST_F(DocFixture, InsertMultibyteAdvancesByteColumn)
{
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_cp(utest_fixture->doc, 0, 0, 0x043F, &ei, &nr, &nc);  /* D0 BF */
    ASSERT_EQ(2, nc);

    brd_doc_insert_cp(utest_fixture->doc, 0, 2, 0x0440, &ei, &nr, &nc);  /* D1 80 */
    ASSERT_EQ(4, nc);

    /* Prepend U+0430 (D0 B0): line becomes D0 B0 D0 BF D1 80 */
    brd_doc_insert_cp(utest_fixture->doc, 0, 0, 0x0430, &ei, &nr, &nc);
    ASSERT_EQ(2, nc);
    ASSERT_EQ(2, ei.delta_cols);

    BrdLineBytes lb = brd_doc_line_bytes(utest_fixture->doc, 0);
    const uint8_t want[] = { 0xD0, 0xB0, 0xD0, 0xBF, 0xD1, 0x80 };
    ASSERT_EQ(6u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, want, 6));
}

/* ══════════════════════════════════════════════════════════════════════
 * Overwrite
 * ══════════════════════════════════════════════════════════════════════ */

UTEST_F(DocFixture, OverwriteReplacesCharInMiddle)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "cat");

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_overwrite_cp(utest_fixture->doc, 0, 1, 'u', &ei, &nr, &nc);

    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "cut"));
    ASSERT_EQ(2, nc);
}

UTEST_F(DocFixture, OverwriteAtEndOfLineBehavesAsInsert)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "cat");

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_overwrite_cp(utest_fixture->doc, 0, 3, 's', &ei, &nr, &nc);

    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "cats"));
}

UTEST_F(DocFixture, OverwriteUndoIsOneUserAction)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "cat");

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_overwrite_cp(utest_fixture->doc, 0, 1, 'u', &ei, &nr, &nc);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "cut"));

    int steps = 0;
    bool more;
    do {
        ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, &more, NULL, NULL));
        steps++;
    } while (more);

    ASSERT_EQ(2, steps);   /* DELETE_FWD 'a' + INSERT 'u', one group */
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "cat"));
    ASSERT_EQ(0, nr);
    ASSERT_EQ(1, nc);
}

/* Overwriting a 1-byte char with a 2-byte char: the byte column shifts
 * by +1 and undo restores everything. */
UTEST_F(DocFixture, OverwriteWideOverNarrow)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "cat");

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_overwrite_cp(utest_fixture->doc, 0, 1, 0x0430, &ei, &nr, &nc);

    BrdLineBytes lb = brd_doc_line_bytes(utest_fixture->doc, 0);
    ASSERT_EQ(4u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "c\xD0\xB0""t", 4));
    ASSERT_EQ(3, nc);
    ASSERT_EQ(1, ei.delta_cols);

    bool more;
    do {
        ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, &more, NULL, NULL));
    } while (more);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "cat"));
}

/* ══════════════════════════════════════════════════════════════════════
 * Backspace / Delete — single character
 * ══════════════════════════════════════════════════════════════════════ */

UTEST_F(DocFixture, BackspaceRemovesPrecedingChar)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_backspace(utest_fixture->doc, 0, 3, 1, &ei, &nr, &nc);

    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "ab"));
    ASSERT_EQ(2, nc);
    ASSERT_EQ(0, ei.delta_rows);
}

UTEST_F(DocFixture, BackspaceAtVeryStartIsNoOp)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_backspace(utest_fixture->doc, 0, 0, 1, &ei, &nr, &nc);

    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "abc"));
    ASSERT_EQ(0, nr);
    ASSERT_EQ(0, nc);
    ASSERT_EQ(1, utest_fixture->doc->line_count);
}

/* Backspace over a multi-byte character removes all its bytes as one
 * atomic op (the platform passes the cluster's byte width as count). */
UTEST_F(DocFixture, BackspaceRemovesMultibyteAtomically)
{
    BrdEditInfo ei;
    int nr, nc, col = 0;
    type_text(utest_fixture->doc, 0, &col, "ab");
    brd_doc_insert_cp(utest_fixture->doc, 0, 2, 0x1F600, &ei, &nr, &nc);
    type_text(utest_fixture->doc, 0, &nc, "cd");
    ASSERT_EQ(8, (int)brd_doc_line_len(utest_fixture->doc, 0));

    brd_doc_backspace(utest_fixture->doc, 0, 6, 4, &ei, &nr, &nc);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "abcd"));
    ASSERT_EQ(2, nc);

    ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(8, (int)brd_doc_line_len(utest_fixture->doc, 0));
}

/* The first regional indicator of a flag joins left by class but still
 * starts its own cluster: join_col must not skip it (left arrow used to
 * bounce back to the flag end). */
UTEST_F(DocFixture, JoinColKeepsFlagClusterBoundary)
{
    static const uint8_t text[] = {
        'a', 0xF0, 0x9F, 0x87, 0xAF, 0xF0, 0x9F, 0x87, 0xB5, ' ', 'b'
    };
    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(utest_fixture->doc, 0, 0, text,
                                     sizeof text, &ei, &nr, &nc));
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_EQ(11u, brd_doc_line_len(doc, 0));

    ASSERT_EQ(0u, brd_doc_join_col(doc, 0, 0));
    ASSERT_EQ(1u, brd_doc_join_col(doc, 0, 1));  /* before the pair */
    ASSERT_EQ(9u, brd_doc_join_col(doc, 0, 5));  /* between the two RIs */
    ASSERT_EQ(9u, brd_doc_join_col(doc, 0, 9));  /* after the pair */
    ASSERT_EQ(10u, brd_doc_join_col(doc, 0, 10));
}

UTEST_F(DocFixture, DeleteFwdRemovesFollowingChar)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");

    BrdEditInfo ei;
    brd_doc_delete_fwd(utest_fixture->doc, 0, 0, 1, &ei);

    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "bc"));
    ASSERT_EQ(0, ei.delta_rows);
}

UTEST_F(DocFixture, DeleteFwdAtEndOfOnlyLineIsNoOp)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");

    BrdEditInfo ei;
    brd_doc_delete_fwd(utest_fixture->doc, 0, 3, 1, &ei);

    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "abc"));
    ASSERT_EQ(1, utest_fixture->doc->line_count);
}

/* ══════════════════════════════════════════════════════════════════════
 * Enter (line split)
 * ══════════════════════════════════════════════════════════════════════ */

UTEST_F(DocFixture, EnterSplitsLineInTwo)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "helloworld");

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 5, &ei, &nr, &nc);

    ASSERT_EQ(2, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "hello"));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 1, "world"));
    ASSERT_EQ(1, nr);
    ASSERT_EQ(0, nc);
    ASSERT_EQ(1, ei.delta_rows);
    ASSERT_EQ(5, ei.split_col);
}

UTEST_F(DocFixture, EnterAtStartOfLineLeavesHeadEmpty)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 0, &ei, &nr, &nc);

    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, ""));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 1, "abc"));
}

UTEST_F(DocFixture, EnterAtEndOfLineLeavesTailEmpty)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 3, &ei, &nr, &nc);

    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "abc"));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 1, ""));
}

UTEST_F(DocFixture, EnterInMiddleLineShiftsFollowingLines)
{
    BrdEditInfo ei; int nr, nc;
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "line0");
    brd_doc_enter(utest_fixture->doc, 0, 5, &ei, &nr, &nc);
    col = 0;
    type_text(utest_fixture->doc, 1, &col, "line1");
    brd_doc_enter(utest_fixture->doc, 1, 5, &ei, &nr, &nc);
    col = 0;
    type_text(utest_fixture->doc, 2, &col, "line2");

    ASSERT_EQ(3, utest_fixture->doc->line_count);

    brd_doc_enter(utest_fixture->doc, 1, 2, &ei, &nr, &nc);

    ASSERT_EQ(4, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "line0"));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 1, "li"));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 2, "ne1"));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 3, "line2"));
}

UTEST_F(DocFixture, TypingAfterEnterAppendsToNewLine)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 3, &ei, &nr, &nc);

    col = nc;
    type_text(utest_fixture->doc, nr, &col, "xyz");

    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "abc"));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 1, "xyz"));
}

/* Enter inside a multi-byte sequence is the platform's job to prevent
 * (col always lands on cluster boundaries); split at the byte level
 * still must not corrupt anything — the sequence is simply cut. */
UTEST_F(DocFixture, EnterBetweenMultibyteChars)
{
    BrdEditInfo ei; int nr, nc;
    brd_doc_insert_cp(utest_fixture->doc, 0, 0, 0x0430, &ei, &nr, &nc);
    brd_doc_insert_cp(utest_fixture->doc, 0, 2, 0x0431, &ei, &nr, &nc);   /* D0 B1 */
    ASSERT_EQ(4, (int)brd_doc_line_len(utest_fixture->doc, 0));

    brd_doc_enter(utest_fixture->doc, 0, 2, &ei, &nr, &nc);
    ASSERT_EQ(2, utest_fixture->doc->line_count);

    BrdLineBytes l0 = brd_doc_line_bytes(utest_fixture->doc, 0);
    BrdLineBytes l1 = brd_doc_line_bytes(utest_fixture->doc, 1);
    ASSERT_EQ(2u, l0.len);
    ASSERT_EQ(2u, l1.len);
    ASSERT_EQ(0xD0, l0.ptr[0]);
    ASSERT_EQ(0xD0, l1.ptr[0]);
}

/* ── Enter: EOL handling ──────────────────────────────────────────────── */

UTEST_F(DocFixture, EnterEolHeadGetsPasteEolTailKeepsOriginal)
{
    const uint8_t content[] = "first\r\nsecond\r\n";
    BrdFile *f = make_file(content, sizeof content - 1);
    BrdDoc  *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)doc->paste_eol);

    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(doc, 0, 2, &ei, &nr, &nc);

    ASSERT_EQ((int)BRD_EOL_CRLF, (int)brd_doc_line(doc, 0)->eol);
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)brd_doc_line(doc, 1)->eol);
    ASSERT_TRUE(line_eq(doc, 0, "fi"));
    ASSERT_TRUE(line_eq(doc, 1, "rst"));
    ASSERT_TRUE(line_eq(doc, 2, "second"));

    brd_doc_close(doc);
    brd_file_close(f);
}

UTEST_F(DocFixture, RedoEnterKeepsRecordedEol)
{
    const uint8_t content[] = "ab\r\ncd";
    BrdFile *f = make_file(content, sizeof content - 1);
    BrdDoc  *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)doc->paste_eol);

    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(doc, 0, 1, &ei, &nr, &nc);
    ASSERT_TRUE(line_eq(doc, 0, "a"));
    ASSERT_TRUE(line_eq(doc, 1, "b"));
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)brd_doc_line(doc, 0)->eol);

    /* a Save As EOL override after the split must not rewrite its redo */
    doc->paste_eol = BRD_EOL_LF;
    BrdEditInfo uei; int ur, uc;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &ur, &uc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(doc, 0, "ab"));
    ASSERT_TRUE(brd_doc_redo(doc, &uei, &ur, &uc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(doc, 0, "a"));
    ASSERT_TRUE(line_eq(doc, 1, "b"));
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)brd_doc_line(doc, 0)->eol);

    brd_doc_close(doc);
    brd_file_close(f);
}

/* ══════════════════════════════════════════════════════════════════════
 * Backspace / Delete — line merge
 * ══════════════════════════════════════════════════════════════════════ */

UTEST_F(DocFixture, BackspaceAtCol0MergesWithPreviousLine)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "hello");
    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 5, &ei, &nr, &nc);
    col = 0;
    type_text(utest_fixture->doc, 1, &col, "world");
    ASSERT_EQ(2, utest_fixture->doc->line_count);

    brd_doc_backspace(utest_fixture->doc, 1, 0, 1, &ei, &nr, &nc);

    ASSERT_EQ(1, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "helloworld"));
    ASSERT_EQ(0, nr);
    ASSERT_EQ(5, nc);
    ASSERT_EQ(-1, ei.delta_rows);
    ASSERT_EQ(5, ei.split_col);
}

UTEST_F(DocFixture, BackspaceAtCol0OnFirstLineIsNoOp)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");
    BrdEditInfo ei; int nr, nc;

    brd_doc_backspace(utest_fixture->doc, 0, 0, 1, &ei, &nr, &nc);

    ASSERT_EQ(1, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "abc"));
}

UTEST_F(DocFixture, DeleteFwdAtEndOfLineMergesWithNextLine)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "hello");
    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 5, &ei, &nr, &nc);
    col = 0;
    type_text(utest_fixture->doc, 1, &col, "world");

    brd_doc_delete_fwd(utest_fixture->doc, 0, 5, 1, &ei);

    ASSERT_EQ(1, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "helloworld"));
    ASSERT_EQ(-1, ei.delta_rows);
    ASSERT_EQ(5, ei.split_col);
}

UTEST_F(DocFixture, DeleteFwdAtEndOfLastLineIsNoOp)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");
    BrdEditInfo ei;

    brd_doc_delete_fwd(utest_fixture->doc, 0, 3, 1, &ei);

    ASSERT_EQ(1, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "abc"));
}

/* Merging a CLEAN next line (a raw view, not a gap) into an active line
 * exercises the copy-out path that keeps raw/pool sources safe across
 * the gap insert. */
UTEST_F(DocFixture, MergeIntoActiveLineFromCleanLine)
{
    const uint8_t content[] = "hello world\nsecond line\n";
    BrdFile *f = make_file(content, sizeof content - 1);
    BrdDoc  *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_EQ(3, doc->line_count);   /* trailing empty line */

    BrdEditInfo ei; int nr, nc;
    brd_doc_insert_cp(doc, 0, 0, 'X', &ei, &nr, &nc);   /* activate line 0 */
    ASSERT_TRUE(brd_doc_line(doc, 0)->flags & BRD_LF_ACTIVE);
    ASSERT_FALSE(brd_doc_line(doc, 1)->flags & BRD_LF_ACTIVE);

    brd_doc_delete_fwd(doc, 0, (int)brd_doc_line_len(doc, 0), 1, &ei);

    ASSERT_EQ(2, doc->line_count);
    ASSERT_EQ(0, memcmp(brd_doc_line_bytes(doc, 0).ptr,
                        "Xhello worldsecond line", 23));

    brd_doc_close(doc);
    brd_file_close(f);
}

/* ── defensive clamps ─────────────────────────────────────────────────── */

UTEST_F(DocFixture, BackspaceCountClampedAtLineStart)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");

    BrdEditInfo ei; int nr, nc;
    brd_doc_backspace(utest_fixture->doc, 0, 2, 999, &ei, &nr, &nc);

    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "c"));
    ASSERT_EQ(0, nc);
}

UTEST_F(DocFixture, DeleteFwdCountClampedAtLineEnd)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");

    BrdEditInfo ei;
    brd_doc_delete_fwd(utest_fixture->doc, 0, 1, 999, &ei);

    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "a"));
}

/* ── merge: EOL handling ──────────────────────────────────────────────── */

UTEST_F(DocFixture, BackspaceMergeInheritsRemovedLinesEol)
{
    const uint8_t content[] = "first\r\nsecond";
    BrdFile *f = make_file(content, sizeof content - 1);
    BrdDoc  *doc = brd_doc_from_file(f, utest_fixture->pool);

    BrdEditInfo ei; int nr, nc;
    brd_doc_backspace(doc, 1, 0, 1, &ei, &nr, &nc);

    ASSERT_EQ(1, doc->line_count);
    ASSERT_TRUE(line_eq(doc, 0, "firstsecond"));
    ASSERT_EQ((int)BRD_EOL_NONE, (int)brd_doc_line(doc, 0)->eol);

    brd_doc_close(doc);
    brd_file_close(f);
}

/* ══════════════════════════════════════════════════════════════════════
 * Undo / Redo
 * ══════════════════════════════════════════════════════════════════════ */

UTEST_F(DocFixture, UndoRevertsSingleInsert)
{
    BrdEditInfo ei; int nr, nc;
    brd_doc_insert_cp(utest_fixture->doc, 0, 0, 'x', &ei, &nr, &nc);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "x"));

    ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(ei.kind == BRD_EI_SINGLE);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, ""));
    ASSERT_EQ(0, nr);
    ASSERT_EQ(0, nc);
}

UTEST_F(DocFixture, UndoRevertsWholeCoalescedWord)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "abc"));

    BrdEditInfo ei; int nr, nc;
    ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));

    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, ""));
    ASSERT_EQ(0, nc);
}

UTEST_F(DocFixture, UndoSealPreventsCoalescing)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "ab");
    brd_doc_undo_seal(utest_fixture->doc);
    type_text(utest_fixture->doc, 0, &col, "c");
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "abc"));

    BrdEditInfo ei; int nr, nc;
    ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "ab"));

    ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, ""));
}

UTEST_F(DocFixture, RedoReappliesUndoneInsert)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");

    BrdEditInfo ei; int nr, nc;
    ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, ""));

    ASSERT_TRUE(brd_doc_redo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "abc"));
    ASSERT_EQ(3, nc);
}

UTEST_F(DocFixture, EditAfterUndoDropsRedo)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");
    brd_doc_undo_seal(utest_fixture->doc);

    BrdEditInfo ei; int nr, nc;
    ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, ""));

    col = 0;
    type_text(utest_fixture->doc, 0, &col, "xyz");
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "xyz"));

    ASSERT_FALSE(brd_doc_redo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));
}

UTEST_F(DocFixture, UndoRedoRoundTripOnEnter)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "helloworld");
    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 5, &ei, &nr, &nc);
    ASSERT_EQ(2, utest_fixture->doc->line_count);

    ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(1, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "helloworld"));
    ASSERT_EQ(-1, ei.delta_rows);
    ASSERT_EQ(0, nr);
    ASSERT_EQ(5, nc);

    ASSERT_TRUE(brd_doc_redo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(2, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "hello"));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 1, "world"));
    ASSERT_EQ(1, ei.delta_rows);
}

UTEST_F(DocFixture, UndoRedoRoundTripOnBackspaceMerge)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "hello");
    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 5, &ei, &nr, &nc);
    col = 0;
    type_text(utest_fixture->doc, 1, &col, "world");

    brd_doc_backspace(utest_fixture->doc, 1, 0, 1, &ei, &nr, &nc);
    ASSERT_EQ(1, utest_fixture->doc->line_count);

    ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(2, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "hello"));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 1, "world"));
    ASSERT_EQ(1, ei.delta_rows);
    ASSERT_EQ(1, nr);
    ASSERT_EQ(0, nc);

    ASSERT_TRUE(brd_doc_redo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(1, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "helloworld"));
    ASSERT_EQ(-1, ei.delta_rows);
}

UTEST_F(DocFixture, UndoBackspaceMergeRestoresOriginalEol)
{
    const uint8_t content[] = "first\r\nsecond\r\n";
    BrdFile *f = make_file(content, sizeof content - 1);
    BrdDoc  *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)brd_doc_line(doc, 0)->eol);
    ASSERT_EQ((int)BRD_EOL_NONE, (int)brd_doc_line(doc, 2)->eol);

    BrdEditInfo ei; int nr, nc;
    brd_doc_backspace(doc, 1, 0, 1, &ei, &nr, &nc);
    ASSERT_EQ(2, doc->line_count);
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)brd_doc_line(doc, 0)->eol);
    ASSERT_EQ((int)BRD_EOL_NONE, (int)brd_doc_line(doc, 1)->eol);

    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(3, doc->line_count);
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)brd_doc_line(doc, 0)->eol);
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)brd_doc_line(doc, 1)->eol);
    ASSERT_TRUE(line_eq(doc, 0, "first"));
    ASSERT_TRUE(line_eq(doc, 1, "second"));

    brd_doc_close(doc);
    brd_file_close(f);
}

UTEST_F(DocFixture, MixedEolDocKeepsPerLineEol)
{
    static const uint8_t content[] = "a\r\nb\nc\rd";
    BrdFile *f = make_file(content, sizeof content - 1);
    BrdDoc  *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(4, doc->line_count);
    ASSERT_TRUE(doc->is_mixed_eol);

    ASSERT_EQ((int)BRD_EOL_CRLF, (int)brd_doc_line(doc, 0)->eol);
    ASSERT_EQ((int)BRD_EOL_LF,   (int)brd_doc_line(doc, 1)->eol);
    ASSERT_EQ((int)BRD_EOL_CR,   (int)brd_doc_line(doc, 2)->eol);
    ASSERT_EQ((int)BRD_EOL_NONE, (int)brd_doc_line(doc, 3)->eol);

    /* line content carries no EOL bytes */
    ASSERT_TRUE(line_eq(doc, 0, "a"));
    ASSERT_TRUE(line_eq(doc, 1, "b"));
    ASSERT_TRUE(line_eq(doc, 2, "c"));
    ASSERT_TRUE(line_eq(doc, 3, "d"));

    brd_doc_close(doc);
    brd_file_close(f);
}

UTEST_F(DocFixture, CanUndoRedoTracksHistory)
{
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_FALSE(brd_doc_can_undo(doc));
    ASSERT_FALSE(brd_doc_can_redo(doc));

    int col = 0;
    type_text(doc, 0, &col, "a");
    ASSERT_TRUE(brd_doc_can_undo(doc));
    ASSERT_FALSE(brd_doc_can_redo(doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_FALSE(brd_doc_can_undo(doc));
    ASSERT_TRUE(brd_doc_can_redo(doc));

    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(brd_doc_can_undo(doc));
    ASSERT_FALSE(brd_doc_can_redo(doc));
}

UTEST_F(DocFixture, EmptyDocUndoRedoFail)
{
    BrdEditInfo ei; int nr, nc;
    ASSERT_FALSE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_FALSE(brd_doc_redo(utest_fixture->doc, &ei, &nr, &nc, NULL, NULL, NULL));
}

/* ══════════════════════════════════════════════════════════════════════
 * Multi-line selection delete (the composition the edit control will
 * use) — group undo/redo end to end
 * ══════════════════════════════════════════════════════════════════════ */

static void delete_selection_like_edit_ctrl(BrdDoc *doc, int r0, int c0,
                                            int r1, int c1)
{
    int orig_c1 = c1;

    /* c1's equivalent offset in the eventually-merged row0 is the sum of
     * the ORIGINAL lengths of every row in [r0, r1) — measured all at
     * once, up front (re-deriving it inside the merge loop was the
     * prototype's profiled off-by-N bug). */
    for (int row = r0; row < r1; row++)
        c1 += (int)brd_doc_line_len(doc, row);

    BrdEditInfo ei;
    brd_doc_begin_group_range(doc, r0, c0, r1, orig_c1, false, NULL);
    for (int i = 0; i < r1 - r0; i++) {
        int cur_len = (int)brd_doc_line_len(doc, r0);
        brd_doc_delete_fwd(doc, r0, cur_len, 1, &ei);
    }
    brd_doc_delete_fwd(doc, r0, c0, c1 - c0, &ei);
    brd_doc_end_group(doc);
}

UTEST_F(DocFixture, MultiLineSelectionDeleteReportsRangeOnUndoAndRedo)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "hello");
    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 5, &ei, &nr, &nc);
    col = 0;
    type_text(utest_fixture->doc, 1, &col, "big");
    brd_doc_enter(utest_fixture->doc, 1, 3, &ei, &nr, &nc);
    col = 0;
    type_text(utest_fixture->doc, 2, &col, "world");
    brd_doc_undo_seal(utest_fixture->doc);

    delete_selection_like_edit_ctrl(utest_fixture->doc, 0, 3, 2, 2);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "helrld"));

    bool more;
    BrdGroupRange range = {0};
    bool saw_range = false;
    BrdGroupRange seen = {0};
    do {
        ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, &more, &range, NULL));
        if (range.has_range) { saw_range = true; seen = range; }
    } while (more);

    ASSERT_TRUE(saw_range);
    ASSERT_TRUE(range.has_range);
    ASSERT_EQ(0, seen.row0); ASSERT_EQ(3, seen.col0);
    ASSERT_EQ(2, seen.row1); ASSERT_EQ(2, seen.col1);
    ASSERT_FALSE(seen.is_insert);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "hello"));

    saw_range = false;
    memset(&seen, 0, sizeof seen);
    memset(&range, 0, sizeof range);
    do {
        ASSERT_TRUE(brd_doc_redo(utest_fixture->doc, &ei, &nr, &nc, &more, &range, NULL));
        if (range.has_range) { saw_range = true; seen = range; }
    } while (more);

    ASSERT_TRUE(saw_range);
    ASSERT_TRUE(range.has_range);
    ASSERT_EQ(0, seen.row0); ASSERT_EQ(3, seen.col0);
    ASSERT_EQ(2, seen.row1); ASSERT_EQ(2, seen.col1);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "helrld"));
}

UTEST_F(DocFixture, MultiLineSelectionDeleteAcrossThreeRows)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "hello");
    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 5, &ei, &nr, &nc);
    col = 0;
    type_text(utest_fixture->doc, 1, &col, "big");
    brd_doc_enter(utest_fixture->doc, 1, 3, &ei, &nr, &nc);
    col = 0;
    type_text(utest_fixture->doc, 2, &col, "planet");
    ASSERT_EQ(3, utest_fixture->doc->line_count);

    delete_selection_like_edit_ctrl(utest_fixture->doc, 0, 3, 2, 2);

    ASSERT_EQ(1, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "helanet"));
}

UTEST_F(DocFixture, MultiLineSelectionDeleteWholeFirstLineAsymmetricLengths)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "12345");
    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 5, &ei, &nr, &nc);
    col = 0;
    type_text(utest_fixture->doc, 1, &col, "ab");
    ASSERT_EQ(2, utest_fixture->doc->line_count);

    delete_selection_like_edit_ctrl(utest_fixture->doc, 0, 0, 1, 0);

    ASSERT_EQ(1, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "ab"));
}

UTEST_F(DocFixture, MultiLineSelectionDeleteUndoesAndRedoesAsOneAction)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "hello");
    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 5, &ei, &nr, &nc);
    col = 0;
    type_text(utest_fixture->doc, 1, &col, "big");
    brd_doc_enter(utest_fixture->doc, 1, 3, &ei, &nr, &nc);
    col = 0;
    type_text(utest_fixture->doc, 2, &col, "world");
    brd_doc_undo_seal(utest_fixture->doc);

    delete_selection_like_edit_ctrl(utest_fixture->doc, 0, 3, 2, 2);
    ASSERT_EQ(1, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "helrld"));

    int steps = 0;
    bool more;
    do {
        ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &ei, &nr, &nc, &more, NULL, NULL));
        steps++;
    } while (more);

    ASSERT_EQ(3, steps);
    ASSERT_EQ(3, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "hello"));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 1, "big"));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 2, "world"));

    steps = 0;
    do {
        ASSERT_TRUE(brd_doc_redo(utest_fixture->doc, &ei, &nr, &nc, &more, NULL, NULL));
        steps++;
    } while (more);

    ASSERT_EQ(3, steps);
    ASSERT_EQ(1, utest_fixture->doc->line_count);
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "helrld"));
}

/* ══════════════════════════════════════════════════════════════════════
 * Loading from BrdFile — clean-line editing activates on first touch
 * ══════════════════════════════════════════════════════════════════════ */

UTEST_F(DocFixture, EditingCleanLineFromFileWorks)
{
    const uint8_t content[] = "hello\nworld\n";
    BrdFile *f = make_file(content, sizeof content - 1);
    BrdDoc  *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_EQ(3, doc->line_count);   /* trailing empty line */
    ASSERT_TRUE(line_eq(doc, 0, "hello"));
    ASSERT_FALSE(brd_doc_line(doc, 0)->flags & BRD_LF_ACTIVE);

    BrdEditInfo ei; int nr, nc;
    brd_doc_insert_cp(doc, 0, 5, '!', &ei, &nr, &nc);

    ASSERT_TRUE(brd_doc_line(doc, 0)->flags & BRD_LF_ACTIVE);
    ASSERT_TRUE(line_eq(doc, 0, "hello!"));
    ASSERT_TRUE(line_eq(doc, 1, "world"));

    brd_doc_close(doc);
    brd_file_close(f);
}

/* ══════════════════════════════════════════════════════════════════════
 * NEW: faithful-save foundation
 * ══════════════════════════════════════════════════════════════════════ */

/* Clean lines must be zero-copy views straight into the file buffer. */
UTEST_F(DocFixture, CleanLineIsRawBufferView)
{
    const uint8_t content[] = "first\r\nsecond\r\n";
    BrdFile *f = make_file(content, sizeof content - 1);
    BrdDoc  *doc = brd_doc_from_file(f, utest_fixture->pool);

    for (int i = 0; i < doc->line_count; i++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, i);
        uint32_t rl = brd_doc_line(doc, i)->text_len;
        ASSERT_EQ((size_t)lb.len, (size_t)rl);
        /* the trailing empty line reports ptr NULL (len 0) */
        ASSERT_TRUE(lb.len == 0
                    || lb.ptr == f->text_buf + brd_doc_line(doc, i)->text_off);
    }

    brd_doc_close(doc);
    brd_file_close(f);
}

/* Edit every line of a file full of broken bytes, undo the edits, then
 * re-encode every line through the codec: the result must equal the
 * ORIGINAL raw bytes byte-for-byte (escape round-trip end to end). */
UTEST_F(DocFixture, ActivatedBrokenLinesRoundTripByteExact)
{
    /* line0: invalid 0x80; line1: surrogate sequence ED B2 80;
     * line2: valid UTF-8 + overlong C0 AF; */
    const uint8_t content[] =
        "a\x80\x80" "b\n"
        "\xED\xB2\x80" "x\n"
        "\xD0\xBF\xC0\xAF\n";
    BrdFile *f = make_file(content, sizeof content - 1);
    BrdDoc  *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_EQ(4, doc->line_count);   /* 3 content rows + trailing empty line */

    BrdEditInfo ei; int nr, nc;
    for (int i = 0; i < doc->line_count; i++) {
        brd_doc_insert_cp(doc, i, 0, 'Z', &ei, &nr, &nc);
        ASSERT_TRUE(brd_doc_line(doc, i)->flags & BRD_LF_ACTIVE);
    }
    /* Undo each insert (one per coalesced group; groups were sealed by
     * ENTER-free typing across different rows — undo until each line's
     * edit is gone). */
    for (int i = 0; i < doc->line_count; i++)
        ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));

    for (int i = 0; i < doc->line_count; i++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, i);
        size_t el = 0;
        uint8_t *enc = brd_sesc_encode(BRD_ENC_UTF8, lb.ptr, lb.len, &el);
        ASSERT_TRUE(enc != NULL);

        /* the gap text equals the file's internal span... */
        const BrdFileLine *rl = &f->line_index[i];
        ASSERT_EQ((size_t)rl->len, lb.len);
        if (lb.len)
            ASSERT_EQ(0, memcmp(lb.ptr, f->text_buf + rl->off, lb.len));
        /* ...and re-encodes to the original raw bytes */
        static const uint8_t want[4][5] = {
            { 'a', 0x80, 0x80, 'b' },
            { 0xED, 0xB2, 0x80, 'x' },
            { 0xD0, 0xBF, 0xC0, 0xAF },
        };
        static const size_t want_len[4] = { 4, 4, 4, 0 };
        ASSERT_EQ(want_len[i], el);
        if (el) ASSERT_EQ(0, memcmp(enc, want[i], el));
        free(enc);
    }

    brd_doc_close(doc);
    brd_file_close(f);
}

/* An edited line re-encodes to the original bytes plus exactly the
 * inserted bytes — the invariant the save path will rely on.
 * Columns are INTERNAL everywhere (the two broken bytes are two 3-byte
 * escapes, so "ab" starts at internal byte 6 — where '!' is inserted
 * below); a clean line reports the same internal length after the
 * load-time decode. */
UTEST_F(DocFixture, EditedLineEncodesToRawPlusEdits)
{
    const uint8_t content[] = "\x80\x80" "ab\n";   /* 2 invalid bytes + "ab" */
    BrdFile *f = make_file(content, sizeof content - 1);
    BrdDoc  *doc = brd_doc_from_file(f, utest_fixture->pool);

    ASSERT_EQ(8u, brd_doc_line_len(doc, 0));  /* 2 escapes (3+3) + "ab" */

    BrdEditInfo ei; int nr, nc;
    brd_doc_insert_cp(doc, 0, 6, '!', &ei, &nr, &nc);
    ASSERT_TRUE(brd_doc_line(doc, 0)->flags & BRD_LF_ACTIVE);

    BrdLineBytes lb = brd_doc_line_bytes(doc, 0);
    size_t el = 0;
    uint8_t *enc = brd_sesc_encode(BRD_ENC_UTF8, lb.ptr, lb.len, &el);
    ASSERT_TRUE(enc != NULL);

    const uint8_t want[] = { 0x80, 0x80, '!', 'a', 'b' };
    ASSERT_EQ(5u, el);
    ASSERT_EQ(0, memcmp(enc, want, 5));
    free(enc);

    brd_doc_close(doc);
    brd_file_close(f);
}

/* content_version must be monotonic across every mutation kind,
 * including undo and redo. */
UTEST_F(DocFixture, ContentVersionMonotonic)
{
    BrdDoc *doc = utest_fixture->doc;
    uint32_t v = doc->content_version;

    BrdEditInfo ei; int nr, nc;
    brd_doc_insert_cp(doc, 0, 0, 'a', &ei, &nr, &nc);
    ASSERT_GT(doc->content_version, v); v = doc->content_version;

    brd_doc_enter(doc, 0, 1, &ei, &nr, &nc);
    ASSERT_GT(doc->content_version, v); v = doc->content_version;

    brd_doc_backspace(doc, 1, 0, 1, &ei, &nr, &nc);
    ASSERT_GT(doc->content_version, v); v = doc->content_version;

    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_GT(doc->content_version, v); v = doc->content_version;

    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_GT(doc->content_version, v);
}

/* The tier-A watermark drops through brd_doc_touch_content only: every
 * mutation lowers it to the first changed row and cancels the scan. */
UTEST_F(DocFixture, TouchContentLowersLexWatermark)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr = 0, nc = 0;

    for (int r = 0; r < 6; r++) {
        if (r) ASSERT_TRUE(brd_doc_enter(doc, r - 1, 1, &ei, &nr, &nc));
        ASSERT_TRUE(brd_doc_insert_bytes(doc, r, 0, (const uint8_t *)"x", 1,
                                         &ei, &nr, &nc));
    }

    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_JSON));
    ASSERT_EQ(1u, doc->lex_valid_to);
    ASSERT_FALSE(doc->lex_scan_active);
    ASSERT_EQ(0, doc->lex_scan_row);
    ASSERT_EQ(doc->content_version, doc->lex_scan_version);

    doc->lex_valid_to = 6;
    doc->lex_scan_active = true;
    ASSERT_TRUE(brd_doc_insert_cp(doc, 2, 0, 'y', &ei, &nr, &nc));
    ASSERT_EQ(2u, doc->lex_valid_to);
    ASSERT_FALSE(doc->lex_scan_active);
    ASSERT_EQ(2, doc->lex_scan_row);
    ASSERT_EQ(doc->content_version, doc->lex_scan_version);

    doc->lex_valid_to = 6;
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(2u, doc->lex_valid_to);

    doc->lex_valid_to = 6;
    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(2u, doc->lex_valid_to);

    doc->lex_valid_to = 6;
    ASSERT_TRUE(brd_doc_insert_cp(doc, 0, 0, 'z', &ei, &nr, &nc));
    ASSERT_EQ(0u, doc->lex_valid_to);

    brd_lex_detach(doc);
    ASSERT_EQ(0u, doc->lex_valid_to);
}

/* A series notification carries no delta_rows; the watermark must use the
 * first changed row of the quads, not the caret row. A refused series
 * changes neither the version nor the watermark. */
UTEST_F(DocFixture, ReplaceSeriesWatermarkUsesFirstQuadRow)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr = 0, nc = 0;

    for (int r = 0; r < 6; r++) {
        if (r) ASSERT_TRUE(brd_doc_enter(doc, r - 1, 1, &ei, &nr, &nc));
        ASSERT_TRUE(brd_doc_insert_bytes(doc, r, 0, (const uint8_t *)"x", 1,
                                         &ei, &nr, &nc));
    }
    ASSERT_TRUE(brd_lex_attach(doc, BRD_LANG_JSON));

    doc->lex_valid_to = 6;
    BrdFindMatch m[2] = { { 1, 0, 1, 1, 1 }, { 4, 0, 1, 4, 1 } };
    ASSERT_TRUE(brd_doc_replace_matches(doc, m, 2, (const uint8_t *)"y", 1,
                                        0, 0, &ei));
    ASSERT_EQ(1u, doc->lex_valid_to);

    BrdFindMatch bad = { 99, 0, 1, 99, 1 };
    uint32_t version = doc->content_version;
    doc->lex_valid_to = 6;
    ASSERT_FALSE(brd_doc_replace_matches(doc, &bad, 1, (const uint8_t *)"y", 1,
                                         0, 0, &ei));
    ASSERT_EQ(6u, doc->lex_valid_to);
    ASSERT_EQ(version, doc->content_version);
}

/* Per-row replacement: different bytes and lengths on three rows land as
 * one history op; the series quads describe the forward direction and the
 * undo restores every row byte-exactly. */
UTEST_F(DocFixture, ReplaceSpansPerRowBytesAndUndo)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei; int nr = 0, nc = 0;
    for (int r = 0; r < 3; r++) {
        if (r) ASSERT_TRUE(brd_doc_enter(doc, r - 1, 3, &ei, &nr, &nc));
        ASSERT_TRUE(brd_doc_insert_bytes(doc, r, 0, (const uint8_t *)"abc",
                                         3, &ei, &nr, &nc));
    }
    BrdReplaceSpan spans[3] = {
        { .row = 0, .col = 1, .old_len = 1,
          .new_bytes = (const uint8_t *)"XY", .new_len = 2 },
        { .row = 1, .col = 0, .old_len = 0,
          .new_bytes = (const uint8_t *)"Q", .new_len = 1 },
        { .row = 2, .col = 1, .old_len = 2,
          .new_bytes = NULL, .new_len = 0 },
    };
    ASSERT_TRUE(brd_doc_replace_spans(doc, spans, 3, 0, 0, &ei));
    ASSERT_TRUE(ei.is_series);
    ASSERT_EQ(3, ei.series_count);
    ASSERT_EQ(0u, brd_edit_series_u32(&ei, 0, SERIES_I_ROW));
    ASSERT_EQ(1u, brd_edit_series_u32(&ei, 0, SERIES_I_COL));
    ASSERT_EQ(2u, brd_edit_series_u32(&ei, 0, SERIES_I_NEW_LEN));
    ASSERT_EQ(1u, brd_edit_series_u32(&ei, 1, SERIES_I_ROW));
    ASSERT_EQ(2u, brd_edit_series_u32(&ei, 2, SERIES_I_OLD_LEN));
    ASSERT_EQ(0u, brd_edit_series_u32(&ei, 2, SERIES_I_NEW_LEN));

    ASSERT_TRUE(doc_bytes_eq(doc, "aXYc\r\nQabc\r\na"));

    BrdOpSelSnap snap;
    memset(&snap, 0, sizeof snap);
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, &snap));
    ASSERT_TRUE(doc_bytes_eq(doc, "abc\r\nabc\r\nabc"));
    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, &snap));
    ASSERT_TRUE(doc_bytes_eq(doc, "aXYc\r\nQabc\r\na"));

    BrdReplaceSpan bad = { .row = 1, .col = 4, .old_len = 1,
                           .new_bytes = (const uint8_t *)"x", .new_len = 1 };
    uint32_t version = doc->content_version;
    ASSERT_FALSE(brd_doc_replace_spans(doc, &bad, 1, 0, 0, &ei));
    ASSERT_EQ(version, doc->content_version);
}

UTEST_F(DocFixture, ReplaceSpansTracksEscapes)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"abc", 3,
                                     &ei, &nr, &nc));
    static const uint8_t esc[] = { 0xED, 0xB2, 0x80 };
    BrdReplaceSpan span = { .row = 0, .col = 1, .old_len = 1,
                            .new_bytes = esc, .new_len = 3 };
    ASSERT_TRUE(brd_doc_replace_spans(doc, &span, 1, 0, 0, &ei));
    ASSERT_EQ(1u, doc->escape_count);
    ASSERT_EQ(1u, brd_doc_recount_escapes(doc));
    ASSERT_TRUE(brd_doc_validate(doc, NULL));

    BrdOpSelSnap snap;
    memset(&snap, 0, sizeof snap);
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, &snap));
    ASSERT_EQ(0u, doc->escape_count);
    ASSERT_TRUE(doc_bytes_eq(doc, "abc"));
    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, &snap));
    ASSERT_EQ(1u, doc->escape_count);
    ASSERT_TRUE(brd_doc_validate(doc, NULL));

    BrdReplaceSpan plain = { .row = 0, .col = 1, .old_len = 3,
                             .new_bytes = (const uint8_t *)"Z",
                             .new_len = 1 };
    ASSERT_TRUE(brd_doc_replace_spans(doc, &plain, 1, 0, 0, &ei));
    ASSERT_EQ(0u, doc->escape_count);
    ASSERT_TRUE(brd_doc_validate(doc, NULL));
    ASSERT_TRUE(doc_bytes_eq(doc, "aZc"));
}

UTEST_F(DocFixture, ReplaceMatchesTracksEscapes)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"ab", 2,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(brd_doc_enter(doc, 0, 2, &ei, &nr, &nc));
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 1, 0, (const uint8_t *)"ab", 2,
                                     &ei, &nr, &nc));
    BrdFindMatch m[2] = {
        { .row = 0, .col = 0, .len = 1, .end_row = 0, .end_col = 1 },
        { .row = 1, .col = 0, .len = 1, .end_row = 1, .end_col = 1 },
    };
    static const uint8_t esc[] = { 0xED, 0xB2, 0x80 };
    ASSERT_TRUE(brd_doc_replace_matches(doc, m, 2, esc, 3, 0, 0, &ei));
    ASSERT_EQ(2u, doc->escape_count);
    ASSERT_EQ(2u, brd_doc_recount_escapes(doc));
    ASSERT_TRUE(brd_doc_validate(doc, NULL));

    BrdOpSelSnap snap;
    memset(&snap, 0, sizeof snap);
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, &snap));
    ASSERT_EQ(0u, doc->escape_count);
    ASSERT_TRUE(doc_bytes_eq(doc, "ab\r\nab"));
    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, &snap));
    ASSERT_EQ(2u, doc->escape_count);
    ASSERT_TRUE(brd_doc_validate(doc, NULL));
}

UTEST_F(DocFixture, TextBytesCountsEolUnits)
{
    BrdFile *file = NULL;
    BrdDoc *doc = open_doc(utest_fixture->pool, "a\r\nb\r\nc", &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(7u, brd_doc_text_bytes(doc));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 1, 1, (const uint8_t *)"X", 1,
                                     &ei, &nr, &nc));
    ASSERT_EQ(8u, brd_doc_text_bytes(doc));

    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST(DocFromFileGuard, RejectsMalformed)
{
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdFile *file = make_file((const uint8_t *)"a\nb", 3);
    ASSERT_TRUE(file != NULL);
    ASSERT_EQ(2, file->line_count);

    ASSERT_TRUE(brd_doc_from_file(NULL, pool) == NULL);
    ASSERT_TRUE(brd_doc_from_file(file, NULL) == NULL);

    int lines = file->line_count;
    file->line_count = 0;
    ASSERT_TRUE(brd_doc_from_file(file, pool) == NULL);
    file->line_count = lines;

    BrdFileLine *index = file->line_index;
    file->line_index = NULL;
    ASSERT_TRUE(brd_doc_from_file(file, pool) == NULL);
    file->line_index = index;

    uint8_t *text = file->text_buf;
    file->text_buf = NULL;
    ASSERT_TRUE(brd_doc_from_file(file, pool) == NULL);
    file->text_buf = text;

    uint32_t len0 = index[0].len;
    index[0].len = 100;
    ASSERT_TRUE(brd_doc_from_file(file, pool) == NULL);
    index[0].len = len0;

    BrdEol eol1 = index[1].eol;
    index[1].eol = BRD_EOL_LF;
    ASSERT_TRUE(brd_doc_from_file(file, pool) == NULL);
    index[1].eol = eol1;

    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

UTEST(DocFromFileGuard, BigIndexFitsWithoutHeadroom)
{
    const int lines = 400001;
    size_t n = (size_t)lines - 1;
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    ASSERT_TRUE(buf != NULL);
    memset(buf, '\n', n);
    buf[n] = 0;
    buf[n + 1] = 0;
    BrdFile *file = brd_file_from_mem(buf, n);
    ASSERT_TRUE(file != NULL);
    ASSERT_EQ(lines, file->line_count);

    size_t need = (size_t)lines * sizeof(BrdLine);
    size_t reserved = brd_doc_line_array_bytes(lines);
    size_t mb = 13;
    if (reserved <= mb * 1024u * 1024u
        || need + 64u * 1024u >= mb * 1024u * 1024u)
        mb = need / (1024u * 1024u) + 4u;   /* ABI fallback */
    FloPool *pool = flo_pool_create(mb, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);

    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(lines, doc->line_count);
    ASSERT_EQ((uint64_t)(lines - 1), brd_doc_text_bytes(doc));

    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

/* cells scalar: since M3 growth is synchronous — short lines re-derive
 * their cells at every edit; deriv stays stale for the render cache. */
UTEST_F(DocFixture, CellsRederiveSyncOnEdit)
{
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_EQ(BRD_CELLS_UNKNOWN, brd_doc_line(doc, 0)->cells);

    BrdEditInfo ei; int nr, nc;
    brd_doc_insert_cp(doc, 0, 0, 'a', &ei, &nr, &nc);
    BrdLine *ln = brd_doc_line(doc, 0);
    ASSERT_EQ(1u, ln->cells);
    ASSERT_TRUE((ln->flags & BRD_LF_CELLS_STALE) == 0);
    ASSERT_TRUE(ln->flags & BRD_LF_DERIV_STALE);

    brd_doc_insert_cp(doc, 0, 1, 0x4F60, &ei, &nr, &nc);   /* 你 */
    ASSERT_EQ(3u, brd_doc_line(doc, 0)->cells);
}

/* ══════════════════════════════════════════════════════════════════════
 * Text extraction
 * ══════════════════════════════════════════════════════════════════════ */

UTEST_F(DocFixture, GetTextRangeSingleLineSubstring)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "hello world");

    uint32_t len = 0;
    uint8_t *text = brd_doc_get_text_range(utest_fixture->doc, 0, 6, 0, 11, &len);
    ASSERT_EQ(5u, len);
    ASSERT_EQ(0, memcmp(text, "world", 5));
    free(text);
}

UTEST_F(DocFixture, GetTextRangeSpansMultipleLinesWithCRLF)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "helloworld");
    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(utest_fixture->doc, 0, 5, &ei, &nr, &nc);

    uint32_t len = 0;
    uint8_t *text = brd_doc_get_text_range(utest_fixture->doc, 0, 3, 1, 2, &len);
    ASSERT_EQ(6u, len);
    ASSERT_EQ(0, memcmp(text, "lo\r\nwo", 6));
    free(text);
}

UTEST_F(DocFixture, GetTextRangeEmptySelectionReturnsNull)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abc");
    uint32_t len = 0xFFFFFFFFu;
    uint8_t *text = brd_doc_get_text_range(utest_fixture->doc, 0, 2, 0, 2, &len);
    ASSERT_EQ(0u, len);
    ASSERT_TRUE(text == NULL);
}

/* ══════════════════════════════════════════════════════════════════════
 * max_cells: synchronous growth, background shrink pass (M3)
 * ══════════════════════════════════════════════════════════════════════ */

UTEST_F(DocFixture, MaxCellsGrowsSyncAndShrinksViaScan)
{
    BrdDoc *doc = utest_fixture->doc;
    int col = 0;
    type_text(doc, 0, &col, "hi");
    ASSERT_EQ(2u, doc->max_cells);
    ASSERT_EQ(0, doc->max_cells_row);

    BrdEditInfo ei; int nr, nc;
    brd_doc_insert_cp(doc, 0, 2, 0x4F60, &ei, &nr, &nc);   /* 你: 2 cells */
    ASSERT_EQ(4u, doc->max_cells);
    ASSERT_EQ(0u, doc->max_cells_row);

    /* "hi你" coalesced into ONE undo op — one Ctrl+Z reverts it all */
    bool more = false;
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, &more, NULL, NULL));
    ASSERT_TRUE(line_eq(doc, 0, ""));
    /* shrink is asynchronous: the argmax row shrank → pass armed */
    ASSERT_TRUE(doc->max_scan_active);
    ASSERT_EQ(4u, doc->max_cells);

    bool done = false;
    brd_doc_max_cells_scan_step(doc, 100u, &done);
    ASSERT_TRUE(done);
    ASSERT_FALSE(doc->max_scan_active);
    ASSERT_EQ(0u, doc->max_cells);
    /* empty doc: no line exceeded pass max 0 → argmax stays -1 */
    ASSERT_EQ(-1, doc->max_cells_row);
}

UTEST_F(DocFixture, MaxCellsEnterAtWidestArmsScan)
{
    BrdDoc *doc = utest_fixture->doc;
    int col = 0;
    type_text(doc, 0, &col, "abcdef");
    ASSERT_EQ(6u, doc->max_cells);

    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(doc, 0, 3, &ei, &nr, &nc);
    ASSERT_TRUE(doc->max_scan_active);
    ASSERT_EQ(6u, doc->max_cells);          /* partial results do not publish */

    bool done = false;
    brd_doc_max_cells_scan_step(doc, 1u, &done);
    ASSERT_FALSE(done);
    ASSERT_EQ(6u, doc->max_cells);

    brd_doc_max_cells_scan_step(doc, 100u, &done);
    ASSERT_TRUE(done);
    ASSERT_EQ(3u, doc->max_cells);
    ASSERT_EQ(0, doc->max_cells_row);
}

UTEST_F(DocFixture, MaxCellsShrinkAfterDeletion)
{
    BrdDoc *doc = utest_fixture->doc;
    int col = 0;
    type_text(doc, 0, &col, "abcdef");
    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(doc, 0, 3, &ei, &nr, &nc);
    bool done = false;
    brd_doc_max_cells_scan_step(doc, 100u, &done);
    ASSERT_TRUE(done);
    ASSERT_EQ(3u, doc->max_cells);

    brd_doc_backspace(doc, 1, 0, 1, &ei, &nr, &nc);   /* merge back */
    ASSERT_EQ(6u, doc->max_cells);
    ASSERT_EQ(0, doc->max_cells_row);

    brd_doc_delete_fwd(doc, 0, 3, 3, &ei);            /* drop "def" */
    ASSERT_TRUE(doc->max_scan_active);
    brd_doc_max_cells_scan_step(doc, 100u, &done);
    ASSERT_TRUE(done);
    ASSERT_EQ(3u, doc->max_cells);
}

UTEST_F(DocFixture, MaxCellsEditsDuringPassNeverShrinkBelow)
{
    BrdDoc *doc = utest_fixture->doc;
    int col = 0;
    type_text(doc, 0, &col, "wwww");
    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(doc, 0, 4, &ei, &nr, &nc);
    type_text(doc, 1, &col, "yy");
    brd_doc_enter(doc, 1, 2, &ei, &nr, &nc);
    ASSERT_EQ(4u, doc->max_cells);

    brd_doc_delete_fwd(doc, 0, 0, 4, &ei);            /* argmax emptied */
    ASSERT_TRUE(doc->max_scan_active);

    bool done = false;
    brd_doc_max_cells_scan_step(doc, 1u, &done);
    ASSERT_FALSE(done);
    ASSERT_EQ(4u, doc->max_cells);

    col = 0;
    type_text(doc, 1, &col, "zzzzzzzz");               /* "yy" + 8 = 10 */
    ASSERT_EQ(10u, doc->max_cells);                    /* sync grow mid-pass */
    ASSERT_TRUE(doc->max_scan_active);

    brd_doc_max_cells_scan_step(doc, 100u, &done);
    ASSERT_TRUE(done);
    ASSERT_EQ(10u, doc->max_cells);
}

UTEST_F(DocFixture, MaxCellsShrinkBehindPassFrontierReachesExact)
{
    BrdDoc *doc = utest_fixture->doc;
    int col = 0;
    type_text(doc, 0, &col, "abcdef");
    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(doc, 0, 6, &ei, &nr, &nc);   /* row1 starts empty */
    col = 0;
    type_text(doc, 1, &col, "gh");
    brd_doc_enter(doc, 1, 2, &ei, &nr, &nc);   /* row2 starts empty */
    brd_cells_recompute_max(doc);
    ASSERT_EQ(6u, doc->max_cells);

    brd_doc_max_cells_scan_begin(doc);
    bool done = false;
    brd_doc_max_cells_scan_step(doc, 1u, &done);   /* row 0 is now behind */
    ASSERT_FALSE(done);

    brd_doc_delete_fwd(doc, 0, 0, 6, &ei);         /* argmax emptied */
    ASSERT_TRUE(doc->max_scan_active);

    for (int k = 0; k < 200 && doc->max_scan_active; k++)
        brd_doc_max_cells_scan_step(doc, 100u, &done);
    ASSERT_FALSE(doc->max_scan_active);
    ASSERT_EQ(2u, doc->max_cells);
    ASSERT_EQ(1, doc->max_cells_row);
}

UTEST_F(DocFixture, MaxCellsPassRestartTerminates)
{
    BrdDoc *doc = utest_fixture->doc;
    int col = 0;
    type_text(doc, 0, &col, "abcdef");
    BrdEditInfo ei; int nr, nc;
    brd_doc_enter(doc, 0, 6, &ei, &nr, &nc);
    col = 0;
    type_text(doc, 1, &col, "gh");
    brd_doc_enter(doc, 1, 2, &ei, &nr, &nc);
    col = 0;
    type_text(doc, 2, &col, "ij");
    brd_doc_enter(doc, 2, 2, &ei, &nr, &nc);
    col = 0;
    type_text(doc, 3, &col, "kl");
    brd_doc_enter(doc, 3, 2, &ei, &nr, &nc);
    col = 0;
    type_text(doc, 4, &col, "mn");
    brd_cells_recompute_max(doc);
    ASSERT_EQ(6u, doc->max_cells);

    brd_doc_max_cells_scan_begin(doc);
    bool done = false;
    brd_doc_max_cells_scan_step(doc, 1u, &done);
    brd_doc_delete_fwd(doc, 0, 0, 6, &ei);     /* argmax: restart pending */
    brd_doc_max_cells_scan_step(doc, 1u, &done);   /* applies the restart */
    ASSERT_TRUE(doc->max_scan_active);
    brd_doc_max_cells_scan_step(doc, 2u, &done);   /* past row 1 */

    col = 2;
    type_text(doc, 1, &col, "zzzzzz");         /* grow behind the frontier */
    ASSERT_EQ(8u, doc->max_cells);

    for (int k = 0; k < 200 && doc->max_scan_active; k++)
        brd_doc_max_cells_scan_step(doc, 100u, &done);
    ASSERT_FALSE(doc->max_scan_active);
    ASSERT_EQ(8u, doc->max_cells);
    ASSERT_EQ(1, doc->max_cells_row);
}

UTEST_F(DocFixture, MaxCellsLongLineEditStaysExact)
{
    const uint32_t n = 70000;
    uint8_t *buf = (uint8_t *)malloc(n + 4);
    memset(buf, 'a', n);
    buf[n] = '\n';
    buf[n + 1] = 'b';
    buf[n + 2] = 0;
    buf[n + 3] = 0;
    BrdFile *f = brd_file_from_mem(buf, n + 2);
    BrdDoc *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);

    brd_cells_recompute_max(doc);
    ASSERT_EQ(n, doc->max_cells);
    ASSERT_EQ(0, doc->max_cells_row);

    BrdEditInfo ei; int nr, nc;
    brd_doc_insert_bytes(doc, 0, 100, (const uint8_t *)"xx", 2, &ei, &nr, &nc);
    /* incremental accounting: even a >64K line stays exact, no pass */
    ASSERT_FALSE(doc->max_scan_active);
    ASSERT_EQ(n + 2, doc->max_cells);
    ASSERT_EQ(n + 2, brd_doc_line(doc, 0)->cells);

    BrdLine *ln = brd_doc_line(doc, 0);
    ASSERT_TRUE((ln->flags & BRD_LF_CELLS_STALE) == 0);

    brd_doc_close(doc);
    brd_file_close(f);
}

UTEST_F(DocFixture, MaxCellsNonArgmaxLineGrowsStaysExact)
{
    /* growth of a >64K line that is NOT the argmax: the exact new width
     * publishes synchronously — the old provisional value and the
     * background pass are gone */
    const uint32_t na = 200, nb = 100, nc = 70000;
    uint8_t *buf = (uint8_t *)malloc(na + 1 + nb + 2);
    memset(buf, 'a', na);
    buf[na] = '\n';
    memset(buf + na + 1, 'b', nb);
    buf[na + 1 + nb]     = 0;
    buf[na + 1 + nb + 1] = 0;
    BrdFile *f = brd_file_from_mem(buf, (uint32_t)(na + 1 + nb));
    BrdDoc *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);

    brd_cells_recompute_max(doc);
    ASSERT_EQ(na, doc->max_cells);
    ASSERT_EQ(0, doc->max_cells_row);

    uint8_t *ins = (uint8_t *)malloc(nc);
    memset(ins, 'c', nc);
    BrdEditInfo ei; int nr, ncol;
    brd_doc_insert_bytes(doc, 1, (int)nb, ins, nc, &ei, &nr, &ncol);

    ASSERT_FALSE(doc->max_scan_active);
    ASSERT_EQ(nb + nc, doc->max_cells);
    ASSERT_EQ(1, doc->max_cells_row);
    ASSERT_EQ(nb + nc, brd_doc_line(doc, 1)->cells);

    free(ins);
    brd_doc_close(doc);
    brd_file_close(f);
}

/* ══════════════════════════════════════════════════════════════════════
 * Bulk range delete (Del after a multi-line selection)
 * ══════════════════════════════════════════════════════════════════════ */

UTEST_F(DocFixture, DeleteRangeSpansLinesUndoRedoByteExact)
{
    /* a file ending with a terminator has a trailing empty line (NONE) */
    const uint8_t content[] = "ab\r\ncd\r\nef\r\ngh\r\n";
    BrdFile *f = make_file(content, sizeof content - 1);
    BrdDoc  *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(5, doc->line_count);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_range(doc, 1, 1, 3, 0, &ei));

    ASSERT_EQ(3, doc->line_count);
    ASSERT_TRUE(line_eq(doc, 0, "ab"));
    ASSERT_TRUE(line_eq(doc, 1, "cgh"));   /* "c" keeps, tail of "gh" joins */
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)brd_doc_line(doc, 1)->eol);
    ASSERT_TRUE(line_eq(doc, 2, ""));      /* shifted trailing line */
    ASSERT_EQ((int)BRD_EOL_NONE, (int)brd_doc_line(doc, 2)->eol);

    BrdEditInfo uei; int nr, nc;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(5, doc->line_count);
    for (int r = 0; r < 5; r++) {
        static const char *want[5] = { "ab", "cd", "ef", "gh", "" };
        ASSERT_TRUE(line_eq(doc, r, want[r]));
        ASSERT_EQ(r < 4 ? (int)BRD_EOL_CRLF : (int)BRD_EOL_NONE,
                  (int)brd_doc_line(doc, r)->eol);
    }

    ASSERT_TRUE(brd_doc_redo(doc, &uei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(3, doc->line_count);
    ASSERT_TRUE(line_eq(doc, 1, "cgh"));

    brd_doc_close(doc);
    brd_file_close(f);
}

UTEST_F(DocFixture, DeleteRangeWholeDocUndoRedoByteExact)
{
    const uint8_t content[] = "one\r\ntwo\r\nthree";
    BrdFile *f = make_file(content, sizeof content - 1);
    BrdDoc  *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(3, doc->line_count);

    BrdEditInfo ei;
    int last = doc->line_count - 1;
    ASSERT_TRUE(brd_doc_delete_range(doc, 0, 0, last,
                                     (int)brd_doc_line_len(doc, last), &ei));

    ASSERT_EQ(1, doc->line_count);
    ASSERT_TRUE(line_eq(doc, 0, ""));
    ASSERT_EQ((int)BRD_EOL_NONE, (int)brd_doc_line(doc, 0)->eol);

    bool done = false;
    brd_doc_max_cells_scan_step(doc, 100u, &done);
    ASSERT_TRUE(done);
    ASSERT_EQ(0u, doc->max_cells);         /* clean pass publishes */

    BrdEditInfo uei; int nr, nc;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(3, doc->line_count);
    ASSERT_TRUE(line_eq(doc, 0, "one"));
    ASSERT_TRUE(line_eq(doc, 1, "two"));
    ASSERT_TRUE(line_eq(doc, 2, "three"));
    ASSERT_EQ((int)BRD_EOL_NONE, (int)brd_doc_line(doc, 2)->eol);

    ASSERT_TRUE(brd_doc_redo(doc, &uei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(1, doc->line_count);
    ASSERT_TRUE(line_eq(doc, 0, ""));

    brd_doc_close(doc);
    brd_file_close(f);
}

UTEST_F(DocFixture, DeleteRangeMixedEolRawBytesRoundTrip)
{
    const uint8_t content[] = "aa\r\n\xED\xA0\x80\rzz\nend";
    BrdFile *f = make_file(content, sizeof content - 1);
    BrdDoc  *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(4, doc->line_count);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_range(doc, 0, 1, 2, 1, &ei));

    ASSERT_EQ(2, doc->line_count);
    ASSERT_TRUE(line_eq(doc, 0, "az"));    /* "a" + tail "z" */
    ASSERT_EQ((int)BRD_EOL_LF, (int)brd_doc_line(doc, 0)->eol);
    ASSERT_TRUE(line_eq(doc, 1, "end"));

    BrdEditInfo uei; int nr, nc;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(4, doc->line_count);
    {
        /* want[1] is the internal form: the surrogate bytes ED A0 80
         * decode into three escapes (U+DCED, U+DCA0, U+DC80) */
        static const char *want[4] = {
            "aa",
            "\xED\xB3\xAD\xED\xB2\xA0\xED\xB2\x80",
            "zz", "end"
        };
        static const int   eol[4]  = { BRD_EOL_CRLF, BRD_EOL_CR,
                                       BRD_EOL_LF, BRD_EOL_NONE };
        for (int r = 0; r < 4; r++) {
            ASSERT_TRUE(line_eq(doc, r, want[r]));
            ASSERT_EQ(eol[r], (int)brd_doc_line(doc, r)->eol);
        }
    }

    ASSERT_TRUE(brd_doc_redo(doc, &uei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(2, doc->line_count);
    ASSERT_TRUE(line_eq(doc, 0, "az"));
    ASSERT_EQ((int)BRD_EOL_LF, (int)brd_doc_line(doc, 0)->eol);

    brd_doc_close(doc);
    brd_file_close(f);
}

UTEST_F(DocFixture, DeleteRangeSingleLine)
{
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "abcdef");

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_range(utest_fixture->doc, 0, 1, 0, 4, &ei));

    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "aef"));
    ASSERT_EQ(-3, ei.delta_cols);
    ASSERT_EQ(0, ei.delta_rows);

    BrdEditInfo uei; int nr, nc;
    ASSERT_TRUE(brd_doc_undo(utest_fixture->doc, &uei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "abcdef"));
    ASSERT_TRUE(brd_doc_redo(utest_fixture->doc, &uei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(utest_fixture->doc, 0, "aef"));
}

/* The same-row delete updates the line's cell scalar from the removed
 * span; a tab pair around that span is the sharp case — both tabs
 * re-phase and the total is unchanged, so naive subtraction would be off
 * by the removed width. */
UTEST_F(DocFixture, DeleteRangeSameRowCellsStayExact)
{
    BrdDoc *doc = utest_fixture->doc;
    int col = 0;
    type_text(doc, 0, &col, "abcd\tXY\tef");
    uint32_t before = brd_grid_line_cells(doc, 0);
    ASSERT_EQ(14u, before);

    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_range(doc, 0, 5, 0, 7, &ei));
    brd_grid_debug_walk_stats(&g1);

    ASSERT_TRUE(line_eq(doc, 0, "abcd\t\tef"));
    ASSERT_EQ(0u, (uint32_t)(g1.line_cells_walks - g0.line_cells_walks));
    ASSERT_FALSE(doc->max_scan_active);
    ASSERT_EQ(before, brd_doc_line(doc, 0)->cells);

    /* the incremental value matches a fresh walk */
    brd_doc_line(doc, 0)->flags |= BRD_LF_CELLS_STALE;
    ASSERT_EQ(before, brd_grid_line_cells(doc, 0));
}

UTEST_F(DocFixture, DeleteRangeSameRowCellsDecreaseBySpan)
{
    BrdDoc *doc = utest_fixture->doc;
    int col = 0;
    type_text(doc, 0, &col, "abcdefgh");
    ASSERT_EQ(8u, brd_doc_line(doc, 0)->cells);

    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_range(doc, 0, 2, 0, 5, &ei));
    brd_grid_debug_walk_stats(&g1);

    ASSERT_EQ(5u, brd_doc_line(doc, 0)->cells);
    ASSERT_EQ(0u, (uint32_t)(g1.line_cells_walks - g0.line_cells_walks));
    /* the argmax row shrank: the background pass is armed */
    ASSERT_TRUE(doc->max_scan_active);
}

/* A >64K row keeps stale cells by design; a same-row delete only
 * shrinks it, so max_cells stays a valid upper bound and neither a walk
 * nor the background pass is needed. */
UTEST_F(DocFixture, DeleteRangeSameRowStaleMegaLineSkipsScan)
{
    const uint32_t n = 70000;
    uint8_t *raw = (uint8_t *)malloc(n + 1);
    ASSERT_TRUE(raw != NULL);
    memset(raw, 'a', n);
    raw[n] = '\n';
    BrdFile *f = make_file(raw, n + 1);
    free(raw);
    BrdDoc *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(2, doc->line_count);

    /* compute the real max BEFORE the line goes stale: recomputing after
     * the STALE/UNKNOWN writes would publish cells and take the test off
     * the stale path it exists to cover */
    brd_cells_recompute_max(doc);
    uint32_t max_before = doc->max_cells;
    ASSERT_TRUE(max_before > 0);

    BrdLine *line = brd_doc_line(doc, 0);
    line->flags |= BRD_LF_CELLS_STALE;
    line->cells = BRD_CELLS_UNKNOWN;

    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_range(doc, 0, 10, 0, 110, &ei));
    brd_grid_debug_walk_stats(&g1);

    ASSERT_EQ(n - 100, brd_doc_line_len(doc, 0));
    ASSERT_EQ(0u, (uint32_t)(g1.line_cells_walks - g0.line_cells_walks));
    ASSERT_FALSE(doc->max_scan_active);
    ASSERT_EQ(max_before, doc->max_cells);

    brd_doc_close(doc);
    brd_file_close(f);
}

UTEST_F(DocFixture, DeleteRangeSameRowShortStaleLineRecomputes)
{
    BrdDoc *doc = utest_fixture->doc;
    int col = 0;
    type_text(doc, 0, &col, "abcdefgh");
    BrdLine *line = brd_doc_line(doc, 0);
    line->flags |= BRD_LF_CELLS_STALE;
    line->cells = BRD_CELLS_UNKNOWN;

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_range(doc, 0, 2, 0, 5, &ei));
    ASSERT_TRUE(line_eq(doc, 0, "abfgh"));
    ASSERT_EQ(5u, brd_doc_line(doc, 0)->cells);
}

/* A tab edit on a >64K line with no usable landmark must not walk the
 * line synchronously: the cell scalar goes stale and the background
 * pass recomputes it (the >64K cells policy). */
UTEST_F(DocFixture, TabEditOnMegaLineWithoutAnchorStaysStale)
{
    BrdDoc *doc = utest_fixture->doc;
    static char text[70001];
    memset(text, 'a', 70000);
    text[70000] = 0;
    BrdEditInfo ei; int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)text,
                                     70000, &ei, &nr, &nc));
    ASSERT_EQ(70000u, brd_grid_line_cells(doc, 0));
    ASSERT_FALSE(doc->max_scan_active);

    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 68000, (const uint8_t *)"\t",
                                     1, &ei, &nr, &nc));
    brd_grid_debug_walk_stats(&g1);

    ASSERT_TRUE(brd_doc_line(doc, 0)->flags & BRD_LF_CELLS_STALE);
    ASSERT_EQ(0u, (uint32_t)(g1.cell_of_col_clusters
                             - g0.cell_of_col_clusters));
    ASSERT_EQ(0u, (uint32_t)(g1.line_cells_clusters
                             - g0.line_cells_clusters));
    ASSERT_TRUE(doc->max_scan_active);
    ASSERT_EQ(70001u, brd_doc_line_len(doc, 0));
    /* content is exact; only the cell scalar is deferred to the pass */
    ASSERT_EQ(70004u, brd_grid_line_cells(doc, 0));
}

UTEST_F(DocFixture, TabUndoOnMegaLineEndStaysStale)
{
    BrdDoc *doc = utest_fixture->doc;
    static char text[70001];
    memset(text, 'a', 70000);
    text[70000] = 0;
    BrdEditInfo ei; int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)text,
                                     70000, &ei, &nr, &nc));
    brd_doc_undo_seal(doc);
    ASSERT_EQ(70000u, brd_grid_line_cells(doc, 0));

    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 70000, (const uint8_t *)"\t",
                                     1, &ei, &nr, &nc));
    brd_cells_publish(doc, 0, 70004u);   /* undo starts from a known scalar */

    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    BrdEditInfo uei;
    bool more = true;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &nr, &nc, &more, NULL, NULL));
    brd_grid_debug_walk_stats(&g1);
    ASSERT_FALSE(more);
    ASSERT_TRUE(brd_doc_line(doc, 0)->flags & BRD_LF_CELLS_STALE);
    ASSERT_EQ(0u, (uint32_t)(g1.cell_of_col_clusters
                             - g0.cell_of_col_clusters));
    ASSERT_EQ(0u, (uint32_t)(g1.line_cells_clusters
                             - g0.line_cells_clusters));
    ASSERT_EQ(70000u, brd_doc_line_len(doc, 0));
}

UTEST_F(DocFixture, TabEditOnMegaLineWithAnchorStaysExact)
{
    BrdDoc *doc = utest_fixture->doc;
    static char text[70001];
    memset(text, 'a', 70000);
    text[70000] = 0;
    BrdEditInfo ei; int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)text,
                                     70000, &ei, &nr, &nc));
    ASSERT_EQ(70000u, brd_grid_line_cells(doc, 0));
    brd_deriv_note_cell(doc, 0, 68000, 68000);

    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 68000, (const uint8_t *)"\t",
                                     1, &ei, &nr, &nc));
    brd_grid_debug_walk_stats(&g1);

    BrdLine *line = brd_doc_line(doc, 0);
    ASSERT_FALSE(line->flags & BRD_LF_CELLS_STALE);
    ASSERT_EQ(70004u, line->cells);
    ASSERT_EQ(0u, (uint32_t)(g1.cell_of_col_clusters
                             - g0.cell_of_col_clusters));
    ASSERT_FALSE(doc->max_scan_active);
}

/* Range undo/redo steps report the byte delta the platform accumulates
 * for the wrap note: single-piece blobs stay on one row (delta_cols is
 * the exact byte count), multi-piece ones must not guess. */
UTEST_F(DocFixture, RangeUndoRedoReportsByteDelta)
{
    BrdDoc *doc = utest_fixture->doc;
    int col = 0;
    type_text(doc, 0, &col, "abcdef");
    BrdEditInfo ei; int nr, nc;
    ASSERT_TRUE(brd_doc_enter(doc, 0, 6, &ei, &nr, &nc));
    int col1 = 0;
    type_text(doc, 1, &col1, "ghij");

    ASSERT_TRUE(brd_doc_delete_range(doc, 0, 1, 0, 4, &ei));
    ASSERT_EQ(0, ei.delta_rows);
    ASSERT_EQ(-3, ei.delta_cols);

    BrdEditInfo uei;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(uei.kind == BRD_EI_RANGE);
    ASSERT_TRUE(line_eq(doc, 0, "abcdef"));
    ASSERT_EQ(0, uei.delta_rows);
    ASSERT_EQ(3, uei.delta_cols);

    ASSERT_TRUE(brd_doc_redo(doc, &uei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(uei.kind == BRD_EI_RANGE);
    ASSERT_TRUE(line_eq(doc, 0, "aef"));
    ASSERT_EQ(0, uei.delta_rows);
    ASSERT_EQ(-3, uei.delta_cols);

    ASSERT_TRUE(brd_doc_undo(doc, &uei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(brd_doc_delete_range(doc, 0, 1, 1, 2, &ei));
    ASSERT_EQ(-1, ei.delta_rows);
    ASSERT_TRUE(line_eq(doc, 0, "aij"));

    ASSERT_TRUE(brd_doc_undo(doc, &uei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(1, uei.delta_rows);
    ASSERT_EQ(0, uei.delta_cols);   /* multi-piece: length unknown */
    ASSERT_TRUE(line_eq(doc, 0, "abcdef"));
    ASSERT_TRUE(line_eq(doc, 1, "ghij"));

    ASSERT_TRUE(brd_doc_redo(doc, &uei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(-1, uei.delta_rows);
    ASSERT_EQ(0, uei.delta_cols);
    ASSERT_TRUE(line_eq(doc, 0, "aij"));
}

/* Build an insert blob (the delete_range piece format) from C strings;
 * mid_eol terminates every piece but the last, which gets EOL_NONE. */
static uint8_t *make_blob(const char *const *pieces, int count,
                          BrdEol mid_eol, uint32_t *out_len)
{
    uint32_t total = 4;
    for (int i = 0; i < count; i++)
        total += 5 + (uint32_t)strlen(pieces[i]);
    uint8_t *b = (uint8_t *)malloc(total);
    if (!b) return NULL;
    uint8_t *p = b;
    *p++ = (uint8_t)count;
    *p++ = (uint8_t)(count >> 8);
    *p++ = (uint8_t)(count >> 16);
    *p++ = (uint8_t)(count >> 24);
    for (int i = 0; i < count; i++) {
        uint32_t sl = (uint32_t)strlen(pieces[i]);
        *p++ = (uint8_t)sl;
        *p++ = (uint8_t)(sl >> 8);
        *p++ = (uint8_t)(sl >> 16);
        *p++ = (uint8_t)(sl >> 24);
        memcpy(p, pieces[i], sl);
        p += sl;
        *p++ = (i + 1 < count) ? (uint8_t)mid_eol : (uint8_t)BRD_EOL_NONE;
    }
    *out_len = total;
    return b;
}

UTEST_F(DocFixture, InsertBlockBulkAndSingleStepUndo)
{
    BrdFile *f = make_file((const uint8_t *)"head\r\ntail", 10);
    ASSERT_TRUE(f != NULL);
    BrdDoc *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);

    const char *pieces[] = { "AB", "", "XY" };
    uint32_t blen = 0;
    uint8_t *blob = make_blob(pieces, 3, BRD_EOL_LF, &blen);
    ASSERT_TRUE(blob != NULL);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_block(doc, 0, 2, blob, blen, &ei, &nr, &nc));
    ASSERT_EQ(4, doc->line_count);
    ASSERT_TRUE(line_eq(doc, 0, "heAB"));
    ASSERT_TRUE(line_eq(doc, 1, ""));
    ASSERT_TRUE(line_eq(doc, 2, "XYad"));
    ASSERT_TRUE(line_eq(doc, 3, "tail"));
    ASSERT_EQ((int)BRD_EOL_LF, brd_doc_line(doc, 0)->eol);
    ASSERT_EQ((int)BRD_EOL_LF, brd_doc_line(doc, 1)->eol);
    ASSERT_EQ((int)BRD_EOL_CRLF, brd_doc_line(doc, 2)->eol);
    ASSERT_EQ(2, nr);
    ASSERT_EQ(2, nc);   /* after "XY", before the displaced "ad" */
    ASSERT_EQ(0, count_broken_lines(doc));

    /* ONE undo removes the whole block; ONE redo re-applies it. */
    BrdEditInfo uei;
    int ur = 0, uc = 0;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &ur, &uc, NULL, NULL, NULL));
    ASSERT_EQ(2, doc->line_count);
    ASSERT_TRUE(line_eq(doc, 0, "head"));
    ASSERT_TRUE(line_eq(doc, 1, "tail"));
    ASSERT_TRUE(brd_doc_redo(doc, &uei, &ur, &uc, NULL, NULL, NULL));
    ASSERT_EQ(4, doc->line_count);
    ASSERT_TRUE(line_eq(doc, 2, "XYad"));
    ASSERT_TRUE(line_eq(doc, 3, "tail"));

    free(blob);
    brd_doc_close(doc);
    brd_file_close(f);
}

UTEST_F(DocFixture, InsertBlockEmptyPieceUndoIsNoOp)
{
    BrdFile *f = make_file((const uint8_t *)"head", 4);
    ASSERT_TRUE(f != NULL);
    BrdDoc *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);

    /* a real edit first: the zero-length bulk insert must not shadow it */
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    brd_doc_insert_bytes(doc, 0, 2, (const uint8_t *)"Z", 1, &ei, &nr, &nc);
    brd_doc_undo_seal(doc);

    const char *empty[] = { "" };
    uint32_t blen = 0;
    uint8_t *blob = make_blob(empty, 1, BRD_EOL_LF, &blen);
    ASSERT_TRUE(blob != NULL);
    ASSERT_TRUE(brd_doc_insert_block(doc, 0, 3, blob, blen, &ei, &nr, &nc));
    ASSERT_TRUE(line_eq(doc, 0, "heZad"));
    free(blob);

    /* the empty insert is consumed as a no-op; the undo behind it stays
     * reachable instead of becoming a barrier */
    BrdEditInfo uei;
    int ur = 0, uc = 0;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &ur, &uc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(doc, 0, "heZad"));
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &ur, &uc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(doc, 0, "head"));
    ASSERT_FALSE(brd_doc_undo(doc, &uei, &ur, &uc, NULL, NULL, NULL));

    ASSERT_TRUE(brd_doc_redo(doc, &uei, &ur, &uc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(doc, 0, "heZad"));
    ASSERT_TRUE(brd_doc_redo(doc, &uei, &ur, &uc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(doc, 0, "heZad"));

    brd_doc_close(doc);
    brd_file_close(f);
}

UTEST_F(DocFixture, MaxCellsPrimeSeedsUpperBound)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr = 0, nc = 0, col = 0;

    type_text(doc, 0, &col, "a\tb");
    ASSERT_TRUE(brd_doc_enter(doc, 0, 3, &ei, &nr, &nc));
    col = 0;
    type_text(doc, 1, &col, "abcd");
    ASSERT_EQ(2, doc->line_count);

    brd_cells_recompute_max(doc);
    uint32_t exact = doc->max_cells;
    int exact_row = doc->max_cells_row;
    ASSERT_EQ(5u, exact);
    ASSERT_EQ(0, exact_row);

    brd_cells_max_prime(doc);
    ASSERT_TRUE(doc->max_scan_active);
    ASSERT_TRUE(doc->max_cells >= exact);
    ASSERT_TRUE(doc->max_cells > exact);   /* tab slack over-estimates */

    bool done = false;
    ASSERT_TRUE(brd_doc_max_cells_scan_step(doc, (uint32_t)doc->line_count,
                                            &done));
    ASSERT_TRUE(done);
    ASSERT_FALSE(doc->max_scan_active);
    ASSERT_EQ(exact, doc->max_cells);
    ASSERT_EQ(exact_row, doc->max_cells_row);
}

UTEST_F(DocFixture, MaxCellsRowShiftsOnStructuralEdits)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr = 0, nc = 0, col = 0;

    type_text(doc, 0, &col, "a");
    brd_doc_enter(doc, 0, 1, &ei, &nr, &nc);
    col = 0;
    type_text(doc, 1, &col, "ab");
    brd_doc_enter(doc, 1, 2, &ei, &nr, &nc);
    col = 0;
    type_text(doc, 2, &col, "abcd");
    ASSERT_EQ(3, doc->line_count);
    ASSERT_EQ(4u, doc->max_cells);
    ASSERT_EQ(2, doc->max_cells_row);

    /* split row 0: the argmax row moves down by one */
    ASSERT_TRUE(brd_doc_enter(doc, 0, 0, &ei, &nr, &nc));
    ASSERT_EQ(4, doc->line_count);
    ASSERT_EQ(3, doc->max_cells_row);
    ASSERT_EQ(4u, doc->max_cells);

    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(3, doc->line_count);
    ASSERT_EQ(2, doc->max_cells_row);

    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(4, doc->line_count);
    ASSERT_EQ(3, doc->max_cells_row);

    /* delete a row before the argmax */
    ASSERT_TRUE(brd_doc_delete_range(doc, 0, 0, 1, 1, &ei));
    ASSERT_EQ(3, doc->line_count);
    ASSERT_EQ(2, doc->max_cells_row);
    ASSERT_EQ(4u, doc->max_cells);

    /* delete the argmax row: the index goes unknown, shrink pass armed */
    ASSERT_TRUE(brd_doc_delete_range(doc, 1, 2, 2, 4, &ei));
    ASSERT_EQ(2, doc->line_count);
    ASSERT_EQ(-1, doc->max_cells_row);
    ASSERT_TRUE(doc->max_scan_active);
    ASSERT_EQ(4u, doc->max_cells);

    bool done = false;
    ASSERT_TRUE(brd_doc_max_cells_scan_step(doc, 100u, &done));
    ASSERT_TRUE(done);
    ASSERT_FALSE(doc->max_scan_active);
    ASSERT_EQ(2u, doc->max_cells);
    ASSERT_EQ(1, doc->max_cells_row);

    /* a bulk insert moves the argmax row down; undo/redo mirror it */
    const char *pieces[] = { "X", "YZ" };
    uint32_t blen = 0;
    uint8_t *blob = make_blob(pieces, 2, BRD_EOL_LF, &blen);
    ASSERT_TRUE(blob != NULL);
    ASSERT_TRUE(brd_doc_insert_block(doc, 0, 0, blob, blen, &ei, &nr, &nc));
    ASSERT_EQ(3, doc->line_count);
    ASSERT_EQ(2, doc->max_cells_row);
    ASSERT_EQ(2u, doc->max_cells);

    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(2, doc->line_count);
    ASSERT_EQ(1, doc->max_cells_row);
    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(3, doc->line_count);
    ASSERT_EQ(2, doc->max_cells_row);

    free(blob);
}

UTEST_F(DocFixture, MaxCellsScanFrontierShifts)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr = 0, nc = 0, col = 0;

    type_text(doc, 0, &col, "a");
    brd_doc_enter(doc, 0, 1, &ei, &nr, &nc);
    col = 0;
    type_text(doc, 1, &col, "bb");
    brd_doc_enter(doc, 1, 2, &ei, &nr, &nc);
    col = 0;
    type_text(doc, 2, &col, "ccc");
    brd_doc_enter(doc, 2, 3, &ei, &nr, &nc);
    col = 0;
    type_text(doc, 3, &col, "dddd");
    brd_doc_enter(doc, 3, 4, &ei, &nr, &nc);
    col = 0;
    type_text(doc, 4, &col, "eeeee");
    ASSERT_EQ(5, doc->line_count);
    ASSERT_EQ(5u, doc->max_cells);
    ASSERT_EQ(4, doc->max_cells_row);

    brd_doc_max_cells_scan_begin(doc);
    bool done = false;
    ASSERT_TRUE(brd_doc_max_cells_scan_step(doc, 1u, &done));
    ASSERT_FALSE(done);
    ASSERT_EQ(1, doc->max_scan_row);
    ASSERT_EQ(0, doc->max_scan_arg);

    ASSERT_TRUE(brd_doc_max_cells_scan_step(doc, 1u, &done));
    ASSERT_EQ(2, doc->max_scan_row);
    ASSERT_EQ(1, doc->max_scan_arg);

    /* an insert before the frontier shifts the scanned prefix */
    ASSERT_TRUE(brd_doc_enter(doc, 0, 0, &ei, &nr, &nc));
    ASSERT_EQ(6, doc->line_count);
    ASSERT_EQ(3, doc->max_scan_row);
    ASSERT_EQ(2, doc->max_scan_arg);
    ASSERT_EQ(5, doc->max_cells_row);

    /* deleting the inserted row shifts the frontier and arg back */
    ASSERT_TRUE(brd_doc_delete_range(doc, 0, 0, 1, 0, &ei));
    ASSERT_EQ(5, doc->line_count);
    ASSERT_EQ(2, doc->max_scan_row);
    ASSERT_EQ(1, doc->max_scan_arg);
    ASSERT_EQ(4, doc->max_cells_row);

    ASSERT_TRUE(brd_doc_max_cells_scan_step(doc, 100u, &done));
    ASSERT_TRUE(done);
    ASSERT_FALSE(doc->max_scan_active);
    ASSERT_EQ(5u, doc->max_cells);
    ASSERT_EQ(4, doc->max_cells_row);
}

UTEST_F(DocFixture, SnapColToClusterBoundary)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    const uint8_t text[] = "a\xE4\xBD\xA0" "b\xF0\x9F\x98\x80" "\tc";
    brd_doc_insert_bytes(doc, 0, 0, text, (uint32_t)sizeof(text) - 1,
                         &ei, &nr, &nc);

    ASSERT_EQ((uint32_t)0,  brd_doc_snap_col(doc, 0, 0));
    ASSERT_EQ((uint32_t)1,  brd_doc_snap_col(doc, 0, 1));
    ASSERT_EQ((uint32_t)1,  brd_doc_snap_col(doc, 0, 2));
    ASSERT_EQ((uint32_t)1,  brd_doc_snap_col(doc, 0, 3));
    ASSERT_EQ((uint32_t)4,  brd_doc_snap_col(doc, 0, 4));
    ASSERT_EQ((uint32_t)5,  brd_doc_snap_col(doc, 0, 5));
    ASSERT_EQ((uint32_t)5,  brd_doc_snap_col(doc, 0, 8));
    ASSERT_EQ((uint32_t)9,  brd_doc_snap_col(doc, 0, 9));
    ASSERT_EQ((uint32_t)10, brd_doc_snap_col(doc, 0, 10));
    ASSERT_EQ((uint32_t)11, brd_doc_snap_col(doc, 0, 11));
    ASSERT_EQ((uint32_t)11, brd_doc_snap_col(doc, 0, 99));
    ASSERT_EQ((uint32_t)0,  brd_doc_snap_col(doc, -1, 2));
    ASSERT_EQ((uint32_t)0,  brd_doc_snap_col(doc, 5, 2));
}

/* ── bulk line-prefix (indent / outdent) ───────────────────────────── */

UTEST_F(DocFixture, IndentRangeInsertsTabOnEveryRow)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;

    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"a", 1, &ei, &nr, &nc);
    brd_doc_enter(doc, 0, 1, &ei, &nr, &nc);
    brd_doc_insert_bytes(doc, 1, 0, (const uint8_t *)"b", 1, &ei, &nr, &nc);
    brd_doc_enter(doc, 1, 1, &ei, &nr, &nc);
    ASSERT_EQ(3, doc->line_count);
    int hist_before = doc->hist.count;

    int8_t deltas[3] = { 0, 0, 0 };
    ASSERT_TRUE(brd_doc_indent_range(doc, 0, 2, false, 0, 0, deltas, &ei));
    ASSERT_TRUE(ei.kind == BRD_EI_PREFIX);
    ASSERT_EQ(1, deltas[0]);
    ASSERT_EQ(1, deltas[1]);
    ASSERT_EQ(1, deltas[2]);
    ASSERT_TRUE(line_eq(doc, 0, "\ta"));
    ASSERT_TRUE(line_eq(doc, 1, "\tb"));
    ASSERT_TRUE(line_eq(doc, 2, "\t"));
    ASSERT_EQ(3, doc->line_count);
    ASSERT_EQ(BRD_EOL_CRLF, (int)brd_doc_line(doc, 0)->eol);
    ASSERT_EQ(BRD_EOL_CRLF, (int)brd_doc_line(doc, 1)->eol);
    ASSERT_EQ(BRD_EOL_NONE, (int)brd_doc_line(doc, 2)->eol);
    ASSERT_EQ(hist_before + 1, doc->hist.count);
    ASSERT_TRUE(ei.is_line_prefix);
    ASSERT_EQ(0, ei.row);
    ASSERT_EQ(2, ei.delta_rows);
    ASSERT_EQ(1, ei.delta_cols);

    BrdEditInfo uei;
    int unr, unc;
    bool more = true;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &unr, &unc, &more, NULL, NULL));
    ASSERT_FALSE(more);
    ASSERT_TRUE(line_eq(doc, 0, "a"));
    ASSERT_TRUE(line_eq(doc, 1, "b"));
    ASSERT_TRUE(line_eq(doc, 2, ""));

    more = true;
    ASSERT_TRUE(brd_doc_redo(doc, &uei, &unr, &unc, &more, NULL, NULL));
    ASSERT_FALSE(more);
    ASSERT_TRUE(line_eq(doc, 0, "\ta"));
    ASSERT_TRUE(line_eq(doc, 1, "\tb"));
    ASSERT_TRUE(line_eq(doc, 2, "\t"));
}

UTEST(IndentRange, OutdentMixedPrefixesKeepsCleanRows)
{
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdFile *f = NULL;
    BrdDoc *doc = open_doc(pool, "\ta\n    b\n  c\nd", &f);
    ASSERT_TRUE(doc != NULL);
    for (int r = 0; r < 4; r++)
        ASSERT_FALSE(brd_doc_line(doc, r)->flags & BRD_LF_ACTIVE);

    int8_t deltas[4] = { 0, 0, 0, 0 };
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_indent_range(doc, 0, 3, true, 0, 0, deltas, &ei));
    ASSERT_EQ(-1, deltas[0]);
    ASSERT_EQ(-4, deltas[1]);
    ASSERT_EQ(-2, deltas[2]);
    ASSERT_EQ(0, deltas[3]);
    ASSERT_TRUE(line_eq(doc, 0, "a"));
    ASSERT_TRUE(line_eq(doc, 1, "b"));
    ASSERT_TRUE(line_eq(doc, 2, "c"));
    ASSERT_TRUE(line_eq(doc, 3, "d"));
    ASSERT_TRUE(brd_doc_line(doc, 0)->flags & BRD_LF_ACTIVE);
    ASSERT_TRUE(brd_doc_line(doc, 1)->flags & BRD_LF_ACTIVE);
    ASSERT_TRUE(brd_doc_line(doc, 2)->flags & BRD_LF_ACTIVE);
    ASSERT_FALSE(brd_doc_line(doc, 3)->flags & BRD_LF_ACTIVE);
    ASSERT_EQ(1, doc->hist.count);
    ASSERT_TRUE(doc_bytes_eq(doc, "a\nb\nc\nd"));

    BrdEditInfo uei;
    int unr, unc;
    bool more = true;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &unr, &unc, &more, NULL, NULL));
    ASSERT_FALSE(more);
    ASSERT_TRUE(doc_bytes_eq(doc, "\ta\n    b\n  c\nd"));

    more = true;
    ASSERT_TRUE(brd_doc_redo(doc, &uei, &unr, &unc, &more, NULL, NULL));
    ASSERT_FALSE(more);
    ASSERT_TRUE(doc_bytes_eq(doc, "a\nb\nc\nd"));

    brd_doc_close(doc);
    brd_file_close(f);
    size_t live = 0, bytes = 0;
    flo_live_state(pool, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);
    flo_self_test(pool, false);
    flo_pool_destroy(pool);
}

UTEST_F(DocFixture, OutdentRangeNoOpLeavesHistoryAlone)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"abc", 3,
                         &ei, &nr, &nc);
    int hist_before = doc->hist.count;

    int8_t deltas[1] = { 42 };
    ASSERT_FALSE(brd_doc_indent_range(doc, 0, 0, true, 0, 0, deltas, &ei));
    ASSERT_EQ(hist_before, doc->hist.count);
    ASSERT_EQ(42, deltas[0]);
    ASSERT_TRUE(line_eq(doc, 0, "abc"));
}

UTEST_F(DocFixture, IndentRangeUpdatesCells)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"x", 1, &ei, &nr, &nc);
    ASSERT_EQ(1, brd_grid_line_cells(doc, 0));

    int8_t deltas[1] = { 0 };
    ASSERT_TRUE(brd_doc_indent_range(doc, 0, 0, false, 0, 0, deltas, &ei));
    ASSERT_EQ(5, brd_grid_line_cells(doc, 0));
    ASSERT_TRUE(doc->max_cells >= 5u);

    ASSERT_TRUE(brd_doc_indent_range(doc, 0, 0, true, 0, 1, deltas, &ei));
    ASSERT_EQ(1, brd_grid_line_cells(doc, 0));
}

UTEST(IndentRange, KeepsPerLineEol)
{
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdFile *f = NULL;
    BrdDoc *doc = open_doc(pool, "a\r\nb\nc\rd", &f);
    ASSERT_TRUE(doc != NULL);

    int8_t deltas[4] = { 0, 0, 0, 0 };
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_indent_range(doc, 0, 3, false, 0, 0, deltas, &ei));
    ASSERT_TRUE(doc_bytes_eq(doc, "\ta\r\n\tb\n\tc\r\td"));

    BrdEditInfo uei;
    int unr, unc;
    bool more = true;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &unr, &unc, &more, NULL, NULL));
    ASSERT_FALSE(more);
    ASSERT_TRUE(doc_bytes_eq(doc, "a\r\nb\nc\rd"));

    brd_doc_close(doc);
    brd_file_close(f);
    size_t live = 0, bytes = 0;
    flo_live_state(pool, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);
    flo_self_test(pool, false);
    flo_pool_destroy(pool);
}

UTEST(IndentRange, TenThousandRowsOneUndo)
{
    FloPool *pool = flo_pool_create(16, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);

    int n = 10000;
    uint8_t *buf = (uint8_t *)malloc((size_t)n * 2);
    ASSERT_TRUE(buf != NULL);
    for (int i = 0; i < n; i++) {
        buf[2 * i]     = 'x';
        buf[2 * i + 1] = '\n';
    }
    BrdFile *f = brd_file_from_mem(buf, (uint32_t)n * 2);
    BrdDoc *doc = brd_doc_from_file(f, pool);
    brd_cells_recompute_max(doc);
    ASSERT_EQ(n + 1, doc->line_count);

    int8_t *deltas = (int8_t *)malloc((size_t)n);
    ASSERT_TRUE(deltas != NULL);
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_indent_range(doc, 0, n - 1, false, 0, 0,
                                     deltas, &ei));
    ASSERT_EQ(1, doc->hist.count);
    ASSERT_TRUE(line_eq(doc, 0, "\tx"));
    ASSERT_TRUE(line_eq(doc, n - 1, "\tx"));

    BrdSaveOpts opts = { .encoding = BRD_ENC_UTF8,
                         .eol_override = BRD_EOL_NONE, .bom = false };
    size_t len = 0;
    uint8_t *raw = brd_doc_serialize(doc, &opts, &len, NULL);
    ASSERT_EQ((size_t)n * 3, len);
    ASSERT_TRUE(raw[0] == '\t' && raw[1] == 'x' && raw[2] == '\n');
    ASSERT_TRUE(raw[len - 3] == '\t' && raw[len - 2] == 'x'
                && raw[len - 1] == '\n');
    free(raw);

    BrdEditInfo uei;
    int unr, unc;
    bool more = true;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &unr, &unc, &more, NULL, NULL));
    ASSERT_FALSE(more);
    size_t ulen = 0;
    uint8_t *uraw = brd_doc_serialize(doc, &opts, &ulen, NULL);
    ASSERT_EQ((size_t)n * 2, ulen);
    ASSERT_TRUE(uraw && uraw[0] == 'x' && uraw[1] == '\n');
    free(uraw);
    ASSERT_TRUE(line_eq(doc, 0, "x"));
    ASSERT_TRUE(line_eq(doc, n - 1, "x"));

    free(deltas);
    brd_doc_close(doc);
    brd_file_close(f);
    size_t live = 0, bytes = 0;
    flo_live_state(pool, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);
    flo_self_test(pool, false);
    flo_pool_destroy(pool);
}

UTEST_F(DocFixture, EscapeCounterEditsAndUndo)
{
    static const uint8_t raw[] = { 0xB2 };   /* invalid UTF-8 -> one escape */
    BrdFile *file = NULL;
    BrdDoc *doc = open_doc_bytes(utest_fixture->pool, raw, sizeof raw,
                                 BRD_ENC_UTF8, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_ESCAPES(doc, 1);
    ASSERT_EQ(3u, brd_doc_line_len(doc, 0));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    static const uint8_t ab[] = { 'A', 'B' };
    brd_doc_insert_bytes(doc, 0, 0, ab, sizeof ab, &ei, &nr, &nc);
    ASSERT_ESCAPES(doc, 1);

    ASSERT_TRUE(brd_doc_delete_range(doc, 0, 2, 0, 5, &ei));
    ASSERT_ESCAPES(doc, 0);
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_ESCAPES(doc, 1);
    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_ESCAPES(doc, 0);
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_ESCAPES(doc, 1);

    brd_doc_backspace(doc, 0, 5, 3, &ei, &nr, &nc);
    ASSERT_ESCAPES(doc, 0);
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_ESCAPES(doc, 1);

    brd_doc_overwrite_cp(doc, 0, 2, 'C', &ei, &nr, &nc);
    ASSERT_ESCAPES(doc, 0);
    bool more = false;
    do {
        ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, &more, NULL, NULL));
    } while (more);
    ASSERT_ESCAPES(doc, 1);

    static const uint8_t esc[] = { 0xED, 0xB2, 0x80 };
    brd_doc_insert_bytes(doc, 0, 0, esc, sizeof esc, &ei, &nr, &nc);
    ASSERT_ESCAPES(doc, 2);
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_ESCAPES(doc, 1);

    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST_F(DocFixture, EscapeCounterBlockAndLineOps)
{
    static const uint8_t raw[] = { 0xB2 };
    BrdFile *file = NULL;
    BrdDoc *doc = open_doc_bytes(utest_fixture->pool, raw, sizeof raw,
                                 BRD_ENC_UTF8, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_ESCAPES(doc, 1);

    /* One-piece insert blob: u32 count, u32 len, bytes, EOL_NONE. */
    const uint8_t blob[] = { 1, 0, 0, 0, 3, 0, 0, 0,
                             0xED, 0xB2, 0x80, BRD_EOL_NONE };
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_block(doc, 0, 0, blob, sizeof blob,
                                     &ei, &nr, &nc));
    ASSERT_ESCAPES(doc, 2);
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_ESCAPES(doc, 1);
    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_ESCAPES(doc, 2);

    brd_doc_enter(doc, 0, 3, &ei, &nr, &nc);
    ASSERT_ESCAPES(doc, 2);
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_ESCAPES(doc, 2);

    int8_t deltas[1] = { 0 };
    ASSERT_TRUE(brd_doc_indent_range(doc, 0, 0, false, 0, 0, deltas, &ei));
    ASSERT_ESCAPES(doc, 2);
    ASSERT_TRUE(brd_doc_indent_range(doc, 0, 0, true, 0, 0, deltas, &ei));
    ASSERT_ESCAPES(doc, 2);

    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST_F(DocFixture, FindEscapeForwardBackward)
{
    static const uint8_t raw[] = { 0xB2, '\n', 'A', 0xB2, '\n', 0xB2 };
    BrdFile *file = NULL;
    BrdDoc *doc = open_doc_bytes(utest_fixture->pool, raw, sizeof raw,
                                 BRD_ENC_UTF8, &file);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(3, doc->line_count);
    ASSERT_ESCAPES(doc, 3);

    int r = -1;
    uint32_t c = 0;

    /* forward skips the escape under the caret */
    ASSERT_TRUE(brd_doc_find_escape(doc, 0, 0, +1, &r, &c));
    ASSERT_EQ(1, r);
    ASSERT_EQ(1u, c);
    ASSERT_TRUE(brd_doc_find_escape(doc, 0, 3, +1, &r, &c));
    ASSERT_EQ(1, r);
    ASSERT_EQ(1u, c);
    ASSERT_TRUE(brd_doc_find_escape(doc, 1, 4, +1, &r, &c));
    ASSERT_EQ(2, r);
    ASSERT_EQ(0u, c);
    ASSERT_FALSE(brd_doc_find_escape(doc, 2, 3, +1, &r, &c));

    /* backward is strictly before the caret */
    ASSERT_TRUE(brd_doc_find_escape(doc, 2, 3, -1, &r, &c));
    ASSERT_EQ(2, r);
    ASSERT_EQ(0u, c);
    ASSERT_TRUE(brd_doc_find_escape(doc, 1, 1, -1, &r, &c));
    ASSERT_EQ(0, r);
    ASSERT_EQ(0u, c);
    ASSERT_TRUE(brd_doc_find_escape(doc, 1, 4, -1, &r, &c));
    ASSERT_EQ(1, r);
    ASSERT_EQ(1u, c);
    ASSERT_FALSE(brd_doc_find_escape(doc, 0, 0, -1, &r, &c));

    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST_F(DocFixture, ExternalInsertSanitizes)
{
    static const uint8_t ext[] = {
        'a',
        0xED, 0xB2, 0x80,   /* escape-looking U+DC80 -> U+FFFD */
        0xED, 0xA0, 0x80,   /* high surrogate U+D800 -> U+FFFD */
        0xE2, 0x82, 0xAC,   /* valid euro */
        0x80                /* stray continuation -> U+FFFD */
    };
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    brd_doc_insert_external_bytes(utest_fixture->doc, 0, 0,
                                   ext, sizeof ext, &ei, &nr, &nc);
    ASSERT_ESCAPES(utest_fixture->doc, 0);

    static const uint8_t want[] = {
        'a',
        0xEF, 0xBF, 0xBD,
        0xEF, 0xBF, 0xBD,
        0xE2, 0x82, 0xAC,
        0xEF, 0xBF, 0xBD
    };
    BrdLineBytes lb = brd_doc_line_bytes(utest_fixture->doc, 0);
    ASSERT_EQ((uint32_t)sizeof want, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, want, sizeof want));
}

/* ── incremental cell accounting ───────────────────────────────────── */

/* Inserting a codepoint that merges the following cluster must not leave
 * the cached cell count inflated: U+200C is an Extend, so a space before
 * a line-leading ZWNJ turns its 2-cell cluster into one 1-cell cluster. */
UTEST_F(DocFixture, CellsAfterExtendJunction)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    const uint8_t line[] = "\xE2\x80\x8C" "abc";

    brd_doc_insert_bytes(doc, 0, 0, line, (uint32_t)(sizeof line - 1),
                         &ei, &nr, &nc);
    ASSERT_EQ(5u, brd_grid_line_cells(doc, 0));

    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)" ", 1, &ei, &nr, &nc);
    ASSERT_EQ(4u, brd_grid_line_cells(doc, 0));
    ASSERT_EQ(4u, brd_doc_line(doc, 0)->cells);
    ASSERT_TRUE(line_eq(doc, 0, " \xE2\x80\x8C" "abc"));
}

UTEST_F(DocFixture, CellsAfterCombiningInsert)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;

    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"abc", 3, &ei, &nr, &nc);
    ASSERT_EQ(3u, brd_grid_line_cells(doc, 0));

    brd_doc_insert_bytes(doc, 0, 1, (const uint8_t *)"\xCC\x81", 2,
                         &ei, &nr, &nc);
    ASSERT_EQ(3u, brd_grid_line_cells(doc, 0));
    ASSERT_EQ(3u, brd_doc_line(doc, 0)->cells);
}

UTEST_F(DocFixture, CellsAfterCombiningDelete)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;

    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"a\xCC\x81" "b", 4,
                         &ei, &nr, &nc);
    ASSERT_EQ(2u, brd_grid_line_cells(doc, 0));
    brd_doc_delete_fwd(doc, 0, 0, 1, &ei);
    ASSERT_EQ(2u, brd_grid_line_cells(doc, 0));
    ASSERT_EQ(2u, brd_doc_line(doc, 0)->cells);
}

static uint32_t walk_cells_full(BrdDoc *doc, int row)
{
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    uint32_t off = 0, cell = 0;
    BrdCluster c;
    while (off < lb.len
           && brd_cluster_next(lb.ptr, lb.len, off, BRD_TAB_SIZE, cell, &c)) {
        off  += c.byte_len;
        cell += c.cells;
    }
    return cell;
}

static bool prev_cluster_bytes(BrdDoc *doc, int row, uint32_t col,
                               uint32_t *out_start, uint32_t *out_len)
{
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    uint32_t off = 0;
    BrdCluster c;
    while (off < col
           && brd_cluster_next(lb.ptr, lb.len, off, BRD_TAB_SIZE, 0, &c)) {
        if (off + c.byte_len == col) {
            *out_start = off;
            *out_len   = c.byte_len;
            return true;
        }
        off += c.byte_len;
    }
    return false;
}

/* Deterministic storm of single-line inserts, deletes, overwrites and
 * undos over tabs, spaces, wide clusters, escapes and ASCII: the cached
 * scalar must stay exact after every step (a stale one would silently
 * degrade to a full walk and hide the regression). */
UTEST_F(DocFixture, IncrementalCellsStayExact)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    uint32_t state = 0x9E3779B9u;
    static const char *units[] = { "a", " ", "\t", "\xE4\xBD\xA0", "bc",
                                    "\xED\xB0\x80", "\xE2\x80\x8C",
                                    "\xCC\x81" };

    for (int i = 0; i < 800; i++) {
        state = state * 1664525u + 1013904223u;
        uint32_t len = brd_doc_line_len(doc, 0);

        if ((state & 7u) == 0u && len > 0) {
            /* delete one cluster before a random boundary */
            uint32_t col = brd_doc_snap_col(doc, 0,
                                            (state >> 8) % (len + 1));
            uint32_t start = 0, n = 0;
            if (col > 0 && prev_cluster_bytes(doc, 0, col, &start, &n))
                brd_doc_backspace(doc, 0, (int)col, (int)n, &ei, &nr, &nc);
        } else if ((state & 15u) == 1u && len > 0) {
            /* overwrite one cluster with a wide codepoint */
            uint32_t col = brd_doc_snap_col(doc, 0,
                                            (state >> 8) % (len + 1));
            brd_doc_overwrite_cp(doc, 0, (int)col, 0x4F60u, &ei, &nr, &nc);
        } else if ((state & 31u) == 2u) {
            bool more = false;
            if (brd_doc_undo(doc, &ei, &nr, &nc, &more, NULL, NULL)) {
                BrdLine *line = brd_doc_line(doc, 0);
                ASSERT_TRUE((line->flags & BRD_LF_CELLS_STALE) == 0);
                ASSERT_EQ(walk_cells_full(doc, 0), line->cells);
            }
            continue;
        } else {
            uint32_t col = brd_doc_snap_col(doc, 0,
                                            (state >> 8) % (len + 1));
            const char *u = units[(state >> 20) % 8u];
            brd_doc_insert_bytes(doc, 0, (int)col, (const uint8_t *)u,
                                 (uint32_t)strlen(u), &ei, &nr, &nc);
        }

        BrdLine *line = brd_doc_line(doc, 0);
        ASSERT_TRUE((line->flags & BRD_LF_CELLS_STALE) == 0);
        ASSERT_EQ(walk_cells_full(doc, 0), line->cells);
    }

    ASSERT_EQ(walk_cells_full(doc, 0), brd_grid_line_cells(doc, 0));
    brd_doc_verify(doc, "cells storm");
}

/* ── pool guard: a document that cannot fit is refused, not fatal ────── */

UTEST(Doc, FromFileRefusesLineIndexOverPoolBudget)
{
    const int lines = 400000;            /* 400k * 32 * 9/8 ≈ 14.4 MB */
    uint8_t *raw = (uint8_t *)malloc((size_t)lines * 2);
    ASSERT_TRUE(raw != NULL);
    for (int i = 0; i < lines; i++) {
        raw[(size_t)i * 2]     = 'x';
        raw[(size_t)i * 2 + 1] = '\n';
    }
    BrdFile *f = brd_file_from_mem(raw, (size_t)lines * 2);
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(lines + 1, f->line_count);

    FloPool *small = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(small != NULL);
    ASSERT_TRUE(brd_doc_line_array_bytes(f->line_count) > flo_avail(small));
    ASSERT_TRUE(brd_doc_from_file(f, small) == NULL);   /* refused, no abort */

    size_t live = 0, bytes = 0;
    flo_live_state(small, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);
    flo_pool_destroy(small);

    /* the same file is adopted once the pool can hold its line index */
    FloPool *big = flo_pool_create(64, test_vmem_ops());
    ASSERT_TRUE(big != NULL);
    BrdDoc *doc = brd_doc_from_file(f, big);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(lines + 1, doc->line_count);
    ASSERT_TRUE(line_eq(doc, 0, "x"));
    ASSERT_TRUE(line_eq(doc, lines, ""));               /* trailing empty */
    brd_doc_close(doc);
    flo_live_state(big, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);
    flo_pool_destroy(big);

    brd_file_close(f);
}

/* ── OOM: a failed edit leaves the document untouched ───────────────── */

typedef struct {
    BrdDoc  *doc;
    BrdFile *file;
} FreshDoc;

static FreshDoc fresh_doc(FloPool *pool, const char *text)
{
    BrdFile *f = make_file((const uint8_t *)text, strlen(text));
    FreshDoc fd = { f ? brd_doc_from_file(f, pool) : NULL, f };
    return fd;
}

static void fresh_doc_close(FreshDoc *fd)
{
    brd_doc_close(fd->doc);
    brd_file_close(fd->file);
    fd->doc = NULL;
    fd->file = NULL;
}

static uint8_t *serialize_doc(BrdDoc *doc, size_t *out_len)
{
    BrdSaveOpts o = { BRD_ENC_UTF8, BRD_EOL_NONE, false };
    return brd_doc_serialize(doc, &o, out_len, NULL);
}

typedef struct {
    bool        ok;
    BrdEditInfo ei;
} OomResult;

typedef void (*OomOp)(BrdDoc *d, OomResult *r);

static void op_enter(BrdDoc *d, OomResult *r)
{
    int nr, nc;
    r->ok = brd_doc_enter(d, 0, 2, &r->ei, &nr, &nc);
}
static void op_backspace(BrdDoc *d, OomResult *r)
{
    int nr, nc;
    r->ok = brd_doc_backspace(d, 0, 3, 1, &r->ei, &nr, &nc);
}
static void op_backspace_merge(BrdDoc *d, OomResult *r)
{
    int nr, nc;
    r->ok = brd_doc_backspace(d, 1, 0, 1, &r->ei, &nr, &nc);
}
static void op_delete_fwd(BrdDoc *d, OomResult *r)
{
    r->ok = brd_doc_delete_fwd(d, 0, 2, 1, &r->ei);
}
static void op_delete_merge(BrdDoc *d, OomResult *r)
{
    r->ok = brd_doc_delete_fwd(d, 0, 2, 1, &r->ei);
}
static void op_insert(BrdDoc *d, OomResult *r)
{
    int nr, nc;
    r->ok = brd_doc_insert_bytes(d, 0, 1, (const uint8_t *)"XY", 2,
                                 &r->ei, &nr, &nc);
}
static void op_overwrite(BrdDoc *d, OomResult *r)
{
    int nr, nc;
    r->ok = brd_doc_overwrite_cp(d, 0, 1, 'Z', &r->ei, &nr, &nc);
}
static void op_delete_range(BrdDoc *d, OomResult *r)
{
    r->ok = brd_doc_delete_range(d, 0, 1, 0, 3, &r->ei);
}
static void op_delete_range_multi(BrdDoc *d, OomResult *r)
{
    r->ok = brd_doc_delete_range(d, 0, 1, 1, 1, &r->ei);
}
static void op_insert_block(BrdDoc *d, OomResult *r)
{
    const char *pieces[] = { "XY" };
    uint32_t blen = 0;
    uint8_t *blob = make_blob(pieces, 1, BRD_EOL_LF, &blen);
    if (!blob) { r->ok = false; return; }
    int nr, nc;
    r->ok = brd_doc_insert_block(d, 0, 1, blob, blen, &r->ei, &nr, &nc);
    free(blob);
}
static void op_insert_block_multi(BrdDoc *d, OomResult *r)
{
    const char *pieces[] = { "XY", "Z", "Q" };
    uint32_t blen = 0;
    uint8_t *blob = make_blob(pieces, 3, BRD_EOL_LF, &blen);
    if (!blob) { r->ok = false; return; }
    int nr, nc;
    r->ok = brd_doc_insert_block(d, 0, 1, blob, blen, &r->ei, &nr, &nc);
    free(blob);
}
static void op_indent(BrdDoc *d, OomResult *r)
{
    int8_t deltas[2];
    r->ok = brd_doc_indent_range(d, 0, 1, false, 0, 0, deltas, &r->ei);
}
static void op_outdent(BrdDoc *d, OomResult *r)
{
    int8_t deltas[2];
    r->ok = brd_doc_indent_range(d, 0, 1, true, 0, 1, deltas, &r->ei);
}
static void op_insert_external(BrdDoc *d, OomResult *r)
{
    static const uint8_t bad[] = { 0xED, 0xA0, 0x80 };   /* lone surrogate */
    int nr, nc;
    r->ok = brd_doc_insert_external_bytes(d, 0, 1, bad, sizeof bad,
                                          &r->ei, &nr, &nc);
}

/* One user-level undo: explicit groups (overwrite) take several ops. */
static bool undo_one_action(BrdDoc *d)
{
    bool more = false;
    do {
        BrdEditInfo ei; int nr, nc;
        if (!brd_doc_undo(d, &ei, &nr, &nc, &more, NULL, NULL)) return false;
    } while (more);
    return true;
}

static bool redo_one_action(BrdDoc *d)
{
    bool more = false;
    do {
        BrdEditInfo ei; int nr, nc;
        if (!brd_doc_redo(d, &ei, &nr, &nc, &more, NULL, NULL)) return false;
    } while (more);
    return true;
}

static bool ei_is_zero(const BrdEditInfo *ei)
{
    static const BrdEditInfo zero = { 0 };
    return memcmp(ei, &zero, sizeof(*ei)) == 0;
}

/* Fail the 1st, 2nd, ... allocation of one edit. Every outcome must be
 * the full edit (and one undo restores the original) or no edit at all:
 * zeroed *ei, unchanged content/scalars, no history entry. Stops once an
 * injection count exceeds the allocations the edit makes. */
static bool check_fail_atomic(FloPool *pool, const char *text,
                              const char *what, OomOp op, bool pool_seam)
{
    OomResult refr = { false, { 0 } };
    FreshDoc reffd = fresh_doc(pool, text);
    BrdDoc *ref = reffd.doc;
    if (!ref) { fresh_doc_close(&reffd); return false; }
    op(ref, &refr);
    if (!refr.ok) {
        fprintf(stderr, "oom %s: reference op refused\n", what);
        fresh_doc_close(&reffd);
        return false;
    }
    size_t exp_len = 0;
    uint8_t *expected = serialize_doc(ref, &exp_len);
    int exp_lines = ref->line_count;
    uint32_t exp_esc = ref->escape_count;
    fresh_doc_close(&reffd);
    if (!expected) return false;

    bool ok = true, saw_fail = false, saw_apply = false;
    for (unsigned k = 1; k <= 16 && !saw_apply && ok; k++) {
        FreshDoc fd = fresh_doc(pool, text);
        BrdDoc *d = fd.doc;
        size_t blen = 0;
        uint8_t *before = d ? serialize_doc(d, &blen) : NULL;
        if (!d || !before) {
            fprintf(stderr, "oom %s k=%u: setup failed\n", what, k);
            free(before);
            fresh_doc_close(&fd);
            ok = false;
            break;
        }
        uint32_t ver = d->content_version;
        uint32_t esc = d->escape_count;
        int lines = d->line_count;

        OomResult r = { false, { 0 } };
        if (pool_seam) flo_debug_fail_at(pool, k);
        else           brd_alloc_fail_at(k);
        op(d, &r);
        if (pool_seam) flo_debug_fail_at(pool, 0);
        else           brd_alloc_fail_at(0);

        size_t alen = 0;
        uint8_t *after = serialize_doc(d, &alen);
        bool changed = after && (alen != blen
                              || memcmp(after, before, blen) != 0);
        if (!after) {
            ok = false;
        } else if (!r.ok) {
            saw_fail = true;
            if (changed) {
                fprintf(stderr, "oom %s k=%u: partial edit\n", what, k);
                ok = false;
            }
            if (!ei_is_zero(&r.ei)) {
                fprintf(stderr, "oom %s k=%u: ei not zeroed\n", what, k);
                ok = false;
            }
            if (d->content_version != ver || d->line_count != lines
                || d->escape_count != esc) {
                fprintf(stderr, "oom %s k=%u: scalars changed on refusal\n",
                        what, k);
                ok = false;
            }
            if (undo_one_action(d)) {
                fprintf(stderr, "oom %s k=%u: phantom history entry\n",
                        what, k);
                ok = false;
            }
        } else {
            if (!changed) {
                fprintf(stderr, "oom %s k=%u: success without an edit\n",
                        what, k);
                ok = false;
            } else if (alen != exp_len || memcmp(after, expected, alen) != 0) {
                fprintf(stderr, "oom %s k=%u: partial edit\n", what, k);
                ok = false;
            } else {
                saw_apply = true;
                if (d->line_count != exp_lines || d->escape_count != exp_esc) {
                    fprintf(stderr, "oom %s k=%u: scalars differ\n", what, k);
                    ok = false;
                }
                if (!undo_one_action(d)) {
                    fprintf(stderr, "oom %s k=%u: applied without undo\n",
                            what, k);
                    ok = false;
                } else {
                    size_t ulen = 0;
                    uint8_t *u = serialize_doc(d, &ulen);
                    if (!u || ulen != blen
                        || memcmp(u, before, ulen) != 0) {
                        fprintf(stderr, "oom %s k=%u: undo mismatch\n",
                                what, k);
                        ok = false;
                    }
                    if (d->line_count != lines || d->escape_count != esc) {
                        fprintf(stderr, "oom %s k=%u: undo scalars\n", what, k);
                        ok = false;
                    }
                    free(u);
                }
            }
        }
        free(after);
        free(before);
        fresh_doc_close(&fd);
    }
    if (ok && !saw_fail) {
        fprintf(stderr, "oom %s: allocation failure never happened\n", what);
        ok = false;
    }
    if (ok && !saw_apply) {
        fprintf(stderr, "oom %s: edit never applied\n", what);
        ok = false;
    }
    free(expected);
    return ok;
}

static bool check_oom_atomic(FloPool *pool, const char *text,
                             const char *what, OomOp op)
{
    return check_fail_atomic(pool, text, what, op, false);
}

static bool check_pool_fail_atomic(FloPool *pool, const char *text,
                                   const char *what, OomOp op)
{
    return check_fail_atomic(pool, text, what, op, true);
}

/* Sweep the allocations of one undo. Every outcome must be "op applied
 * back completely" or "nothing changed and the op still undoable". */
static bool check_fail_undo(FloPool *pool, const char *text,
                            const char *what, OomOp op, bool pool_seam)
{
    bool ok = true, saw_apply = false;
    for (unsigned k = 1; k <= 16 && !saw_apply && ok; k++) {
        FreshDoc fd = fresh_doc(pool, text);
        BrdDoc *d = fd.doc;
        OomResult r = { false, { 0 } };
        if (!d) { fresh_doc_close(&fd); return false; }
        op(d, &r);
        if (!r.ok) { fresh_doc_close(&fd); return false; }
        brd_doc_undo_seal(d);
        size_t blen = 0;
        uint8_t *before = serialize_doc(d, &blen);
        if (!before) { fresh_doc_close(&fd); return false; }

        BrdEditInfo ei; int nr = 0, nc = 0; bool more = false;
        if (pool_seam) flo_debug_fail_at(pool, k);
        else           brd_alloc_fail_at(k);
        bool done = brd_doc_undo(d, &ei, &nr, &nc, &more, NULL, NULL);
        if (pool_seam) flo_debug_fail_at(pool, 0);
        else           brd_alloc_fail_at(0);

        size_t alen = 0;
        uint8_t *after = serialize_doc(d, &alen);
        bool changed = after && (alen != blen
                              || memcmp(after, before, blen) != 0);
        if (!after) {
            ok = false;
        } else if (!done) {
            if (changed) {
                fprintf(stderr, "oom undo %s k=%u: partial undo\n", what, k);
                ok = false;
            }
            if (!undo_one_action(d)) {
                fprintf(stderr, "oom undo %s k=%u: op lost\n", what, k);
                ok = false;
            }
        } else {
            saw_apply = true;
            if (!changed) {
                fprintf(stderr, "oom undo %s k=%u: nothing undone\n",
                        what, k);
                ok = false;
            } else {
                while (more) {
                    if (!brd_doc_undo(d, &ei, &nr, &nc, &more,
                                      NULL, NULL)) {
                        fprintf(stderr, "oom undo %s k=%u: group cut\n",
                                what, k);
                        ok = false;
                        break;
                    }
                }
                size_t ulen = 0;
                uint8_t *u = serialize_doc(d, &ulen);
                if (!u || ulen != strlen(text)
                    || memcmp(u, text, ulen) != 0) {
                    fprintf(stderr, "oom undo %s k=%u: wrong result\n",
                            what, k);
                    ok = false;
                }
                free(u);
            }
        }
        free(after);
        free(before);
        fresh_doc_close(&fd);
    }
    if (ok && !saw_apply) {
        fprintf(stderr, "oom undo %s: undo never applied\n", what);
        ok = false;
    }
    return ok;
}

/* Same sweep for redo, starting from the fully undone state. */
static bool check_fail_redo(FloPool *pool, const char *text,
                            const char *what, OomOp op, bool pool_seam)
{
    OomResult refr = { false, { 0 } };
    FreshDoc reffd = fresh_doc(pool, text);
    BrdDoc *ref = reffd.doc;
    if (!ref) { fresh_doc_close(&reffd); return false; }
    op(ref, &refr);
    if (!refr.ok) { fresh_doc_close(&reffd); return false; }
    size_t exp_len = 0;
    uint8_t *expected = serialize_doc(ref, &exp_len);
    fresh_doc_close(&reffd);
    if (!expected) return false;

    bool ok = true, saw_apply = false;
    for (unsigned k = 1; k <= 16 && !saw_apply && ok; k++) {
        FreshDoc fd = fresh_doc(pool, text);
        BrdDoc *d = fd.doc;
        OomResult r = { false, { 0 } };
        if (!d) { free(expected); fresh_doc_close(&fd); return false; }
        op(d, &r);
        if (!r.ok || !undo_one_action(d)) {
            free(expected);
            fresh_doc_close(&fd);
            return false;
        }
        size_t blen = 0;
        uint8_t *before = serialize_doc(d, &blen);
        if (!before) { free(expected); fresh_doc_close(&fd); return false; }

        BrdEditInfo ei; int nr = 0, nc = 0; bool more = false;
        if (pool_seam) flo_debug_fail_at(pool, k);
        else           brd_alloc_fail_at(k);
        bool done = brd_doc_redo(d, &ei, &nr, &nc, &more, NULL, NULL);
        if (pool_seam) flo_debug_fail_at(pool, 0);
        else           brd_alloc_fail_at(0);
        if (done) {
            while (more) {
                if (!brd_doc_redo(d, &ei, &nr, &nc, &more, NULL, NULL)) {
                    fprintf(stderr, "oom redo %s k=%u: group cut\n", what, k);
                    ok = false;
                    break;
                }
            }
        }

        size_t alen = 0;
        uint8_t *after = serialize_doc(d, &alen);
        bool changed = after && (alen != blen
                              || memcmp(after, before, blen) != 0);
        if (!after) {
            ok = false;
        } else if (!done) {
            if (changed) {
                fprintf(stderr, "oom redo %s k=%u: partial redo\n", what, k);
                ok = false;
            }
            if (!redo_one_action(d)) {
                fprintf(stderr, "oom redo %s k=%u: op lost\n", what, k);
                ok = false;
            }
        } else {
            saw_apply = true;
            if (alen != exp_len || memcmp(after, expected, alen) != 0) {
                fprintf(stderr, "oom redo %s k=%u: wrong result\n", what, k);
                ok = false;
            }
        }
        free(after);
        free(before);
        fresh_doc_close(&fd);
    }
    if (ok && !saw_apply) {
        fprintf(stderr, "oom redo %s: redo never applied\n", what);
        ok = false;
    }
    free(expected);
    return ok;
}

static bool check_oom_undo(FloPool *pool, const char *text,
                           const char *what, OomOp op)
{
    return check_fail_undo(pool, text, what, op, false);
}

static bool check_pool_fail_undo(FloPool *pool, const char *text,
                                 const char *what, OomOp op)
{
    return check_fail_undo(pool, text, what, op, true);
}

static bool check_oom_redo(FloPool *pool, const char *text,
                           const char *what, OomOp op)
{
    return check_fail_redo(pool, text, what, op, false);
}

static bool check_pool_fail_redo(FloPool *pool, const char *text,
                                 const char *what, OomOp op)
{
    return check_fail_redo(pool, text, what, op, true);
}

UTEST_F(DocFixture, OomSingleLineEditsAreAtomic)
{
    ASSERT_TRUE(check_oom_atomic(utest_fixture->pool, "abcdef", "enter",
                                 op_enter));
    ASSERT_TRUE(check_oom_atomic(utest_fixture->pool, "abcdef", "backspace",
                                 op_backspace));
    ASSERT_TRUE(check_oom_atomic(utest_fixture->pool, "ab\ncd",
                                 "backspace-merge", op_backspace_merge));
    ASSERT_TRUE(check_oom_atomic(utest_fixture->pool, "abcdef", "delete",
                                 op_delete_fwd));
    ASSERT_TRUE(check_oom_atomic(utest_fixture->pool, "ab\ncd",
                                 "delete-merge", op_delete_merge));
    ASSERT_TRUE(check_oom_atomic(utest_fixture->pool, "abcdef", "insert",
                                 op_insert));
    ASSERT_TRUE(check_oom_atomic(utest_fixture->pool, "abcdef", "overwrite",
                                 op_overwrite));
    ASSERT_TRUE(check_oom_atomic(utest_fixture->pool, "abcdef",
                                 "insert-external", op_insert_external));
}

UTEST_F(DocFixture, PoolOomSingleLineEditsAreAtomic)
{
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, "abcdef",
                                       "enter", op_enter));
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, "abcdef",
                                       "backspace", op_backspace));
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, "ab\ncd",
                                       "backspace-merge", op_backspace_merge));
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, "abcdef",
                                       "delete", op_delete_fwd));
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, "ab\ncd",
                                       "delete-merge", op_delete_merge));
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, "abcdef",
                                       "insert", op_insert));
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, "abcdef",
                                       "overwrite", op_overwrite));
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, "abcdef",
                                       "insert-external", op_insert_external));
}

UTEST_F(DocFixture, PoolOomRangeEditsAreAtomic)
{
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, "abcdef",
                                       "delete-range", op_delete_range));
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool,
                                       "abcdef\nghij\nklmn",
                                       "delete-range-multi",
                                       op_delete_range_multi));
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, "abcdef",
                                       "insert-block", op_insert_block));
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, "abcdef",
                                       "insert-block-multi",
                                       op_insert_block_multi));
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, "aa\nbb", "indent",
                                       op_indent));
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, "\taa\n\tbb",
                                       "outdent", op_outdent));
}

UTEST_F(DocFixture, OomRangeEditsAreAtomic)
{
    ASSERT_TRUE(check_oom_atomic(utest_fixture->pool, "abcdef",
                                 "delete-range", op_delete_range));
    ASSERT_TRUE(check_oom_atomic(utest_fixture->pool, "abcdef\nghij\nklmn",
                                 "delete-range-multi",
                                 op_delete_range_multi));
    ASSERT_TRUE(check_oom_atomic(utest_fixture->pool, "abcdef",
                                 "insert-block", op_insert_block));
    ASSERT_TRUE(check_oom_atomic(utest_fixture->pool, "abcdef",
                                 "insert-block-multi", op_insert_block_multi));
    ASSERT_TRUE(check_oom_atomic(utest_fixture->pool, "aa\nbb", "indent",
                                 op_indent));
    ASSERT_TRUE(check_oom_atomic(utest_fixture->pool, "\taa\n\tbb", "outdent",
                                 op_outdent));
}

UTEST_F(DocFixture, OomUndoSweepCoversEveryOp)
{
    ASSERT_TRUE(check_oom_undo(utest_fixture->pool, "abcdef", "enter",
                               op_enter));
    ASSERT_TRUE(check_oom_undo(utest_fixture->pool, "abcdef", "backspace",
                               op_backspace));
    ASSERT_TRUE(check_oom_undo(utest_fixture->pool, "ab\ncd",
                               "backspace-merge", op_backspace_merge));
    ASSERT_TRUE(check_oom_undo(utest_fixture->pool, "abcdef", "delete",
                               op_delete_fwd));
    ASSERT_TRUE(check_oom_undo(utest_fixture->pool, "ab\ncd",
                               "delete-merge", op_delete_merge));
    ASSERT_TRUE(check_oom_undo(utest_fixture->pool, "abcdef", "insert",
                               op_insert));
    ASSERT_TRUE(check_oom_undo(utest_fixture->pool, "abcdef", "overwrite",
                               op_overwrite));
    ASSERT_TRUE(check_oom_undo(utest_fixture->pool, "abcdef",
                               "delete-range", op_delete_range));
    ASSERT_TRUE(check_oom_undo(utest_fixture->pool, "abcdef",
                               "insert-block", op_insert_block));
    ASSERT_TRUE(check_oom_undo(utest_fixture->pool, "aa\nbb", "indent",
                               op_indent));
    ASSERT_TRUE(check_oom_undo(utest_fixture->pool, "\taa\n\tbb", "outdent",
                               op_outdent));
}

UTEST_F(DocFixture, OomRedoSweepCoversEveryOp)
{
    ASSERT_TRUE(check_oom_redo(utest_fixture->pool, "abcdef", "enter",
                               op_enter));
    ASSERT_TRUE(check_oom_redo(utest_fixture->pool, "abcdef", "backspace",
                               op_backspace));
    ASSERT_TRUE(check_oom_redo(utest_fixture->pool, "ab\ncd",
                               "backspace-merge", op_backspace_merge));
    ASSERT_TRUE(check_oom_redo(utest_fixture->pool, "abcdef", "delete",
                               op_delete_fwd));
    ASSERT_TRUE(check_oom_redo(utest_fixture->pool, "ab\ncd",
                               "delete-merge", op_delete_merge));
    ASSERT_TRUE(check_oom_redo(utest_fixture->pool, "abcdef", "insert",
                               op_insert));
    ASSERT_TRUE(check_oom_redo(utest_fixture->pool, "abcdef", "overwrite",
                               op_overwrite));
    ASSERT_TRUE(check_oom_redo(utest_fixture->pool, "abcdef",
                               "delete-range", op_delete_range));
    ASSERT_TRUE(check_oom_redo(utest_fixture->pool, "abcdef",
                               "insert-block", op_insert_block));
    ASSERT_TRUE(check_oom_redo(utest_fixture->pool, "aa\nbb", "indent",
                               op_indent));
    ASSERT_TRUE(check_oom_redo(utest_fixture->pool, "\taa\n\tbb", "outdent",
                               op_outdent));
}

UTEST_F(DocFixture, PoolOomUndoSweepCoversEveryOp)
{
    ASSERT_TRUE(check_pool_fail_undo(utest_fixture->pool, "abcdef", "enter",
                                     op_enter));
    ASSERT_TRUE(check_pool_fail_undo(utest_fixture->pool, "abcdef",
                                     "backspace", op_backspace));
    ASSERT_TRUE(check_pool_fail_undo(utest_fixture->pool, "ab\ncd",
                                     "backspace-merge", op_backspace_merge));
    ASSERT_TRUE(check_pool_fail_undo(utest_fixture->pool, "abcdef", "delete",
                                     op_delete_fwd));
    ASSERT_TRUE(check_pool_fail_undo(utest_fixture->pool, "ab\ncd",
                                     "delete-merge", op_delete_merge));
    ASSERT_TRUE(check_pool_fail_undo(utest_fixture->pool, "abcdef", "insert",
                                     op_insert));
    ASSERT_TRUE(check_pool_fail_undo(utest_fixture->pool, "abcdef",
                                     "overwrite", op_overwrite));
    ASSERT_TRUE(check_pool_fail_undo(utest_fixture->pool, "abcdef",
                                     "delete-range", op_delete_range));
    ASSERT_TRUE(check_pool_fail_undo(utest_fixture->pool, "abcdef",
                                     "insert-block", op_insert_block));
    ASSERT_TRUE(check_pool_fail_undo(utest_fixture->pool, "aa\nbb", "indent",
                                     op_indent));
    ASSERT_TRUE(check_pool_fail_undo(utest_fixture->pool, "\taa\n\tbb",
                                     "outdent", op_outdent));
}

UTEST_F(DocFixture, PoolOomRedoSweepCoversEveryOp)
{
    ASSERT_TRUE(check_pool_fail_redo(utest_fixture->pool, "abcdef", "enter",
                                     op_enter));
    ASSERT_TRUE(check_pool_fail_redo(utest_fixture->pool, "abcdef",
                                     "backspace", op_backspace));
    ASSERT_TRUE(check_pool_fail_redo(utest_fixture->pool, "ab\ncd",
                                     "backspace-merge", op_backspace_merge));
    ASSERT_TRUE(check_pool_fail_redo(utest_fixture->pool, "abcdef", "delete",
                                     op_delete_fwd));
    ASSERT_TRUE(check_pool_fail_redo(utest_fixture->pool, "ab\ncd",
                                     "delete-merge", op_delete_merge));
    ASSERT_TRUE(check_pool_fail_redo(utest_fixture->pool, "abcdef", "insert",
                                     op_insert));
    ASSERT_TRUE(check_pool_fail_redo(utest_fixture->pool, "abcdef",
                                     "overwrite", op_overwrite));
    ASSERT_TRUE(check_pool_fail_redo(utest_fixture->pool, "abcdef",
                                     "delete-range", op_delete_range));
    ASSERT_TRUE(check_pool_fail_redo(utest_fixture->pool, "abcdef",
                                     "insert-block", op_insert_block));
    ASSERT_TRUE(check_pool_fail_redo(utest_fixture->pool, "aa\nbb", "indent",
                                     op_indent));
    ASSERT_TRUE(check_pool_fail_redo(utest_fixture->pool, "\taa\n\tbb",
                                     "outdent", op_outdent));
}

UTEST_F(DocFixture, OomUndoKeepsOpAndDocument)
{
    BrdFile *f = make_file((const uint8_t *)"abcdef", 6);
    BrdDoc *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);

    BrdEditInfo ei; int nr, nc;
    brd_doc_delete_fwd(doc, 0, 1, 2, &ei);
    ASSERT_TRUE(line_eq(doc, 0, "adef"));
    brd_doc_undo_seal(doc);

    brd_alloc_fail_at(1);                 /* payload_copy inside undo */
    bool oom_undo = brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL);
    brd_alloc_fail_at(0);
    ASSERT_FALSE(oom_undo);
    ASSERT_TRUE(line_eq(doc, 0, "adef"));   /* untouched, op kept */

    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(doc, 0, "abcdef"));

    brd_doc_close(doc);
    brd_file_close(f);
}

UTEST_F(DocFixture, OomPrefixUndoKeepsOpAndDocument)
{
    const uint8_t content[] = "\taa\n\tbb";
    BrdFile *f = make_file(content, sizeof content - 1);
    BrdDoc *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);

    int8_t deltas[2];
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_indent_range(doc, 0, 1, true, 0, 1, deltas, &ei));
    ASSERT_TRUE(line_eq(doc, 0, "aa"));
    brd_doc_undo_seal(doc);

    int nr = 0, nc = 0;
    brd_alloc_fail_at(1);                 /* payload_copy inside undo */
    bool oom_undo = brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL);
    brd_alloc_fail_at(0);
    ASSERT_FALSE(oom_undo);
    ASSERT_TRUE(line_eq(doc, 0, "aa"));     /* untouched, op kept */

    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(doc, 0, "\taa"));
    ASSERT_TRUE(line_eq(doc, 1, "\tbb"));

    brd_doc_close(doc);
    brd_file_close(f);
}

UTEST_F(DocFixture, LineBytesSurvivesScratchFailure)
{
    BrdFile *f = make_file((const uint8_t *)"abcdef", 6);
    BrdDoc *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);

    BrdEditInfo ei; int nr, nc;
    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"X", 1, &ei, &nr, &nc);
    ASSERT_TRUE(line_eq(doc, 0, "Xabcdef"));

    /* drop the flatten cache: the next read must grow (and fail to) it */
    free(doc->scratch);
    doc->scratch = NULL;
    doc->scratch_cap = 0;
    doc->scratch_row = UINT32_MAX;

    brd_alloc_fail_at(1);
    BrdLineBytes lb = brd_doc_line_bytes(doc, 0);
    brd_alloc_fail_at(0);
    ASSERT_EQ(7u, lb.len);
    ASSERT_TRUE(lb.ptr != NULL);
    ASSERT_TRUE(memcmp(lb.ptr, "Xabcdef", 7) == 0);

    brd_doc_close(doc);
    brd_file_close(f);
}

/* Length queries read gap metadata; a scratch miss would copy the whole
 * active line, which the budgets used to pay for on every edit. */
UTEST_F(DocFixture, LineLenDoesNotFlatten)
{
    BrdFile *f = make_file((const uint8_t *)"abcdef", 6);
    BrdDoc *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);

    BrdEditInfo ei; int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 3, (const uint8_t *)"X", 1,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(line_eq(doc, 0, "abcXdef"));

    /* the insert itself flattens for the cell bookkeeping; drop the cache
     * so only the length queries can warm it again */
    free(doc->scratch);
    doc->scratch = NULL;
    doc->scratch_cap = 0;
    doc->scratch_row = UINT32_MAX;

    ASSERT_EQ(7u, brd_doc_line_len(doc, 0));
    ASSERT_EQ(7u, (unsigned)brd_doc_text_bytes(doc));
    ASSERT_EQ(UINT32_MAX, doc->scratch_row);

    brd_doc_close(doc);
    brd_file_close(f);
}

/* ── scratch_fit: growth reserve and lazy shrink ─────────────────────── */

/* Builds "ab\n<big>" so row 0 is short and row 1 a ~200 KB mega row. */
static BrdDoc *make_short_and_mega(struct DocFixture *fx, BrdFile **out_file,
                                   char *big, size_t big_len)
{
    char *blob = (char *)malloc(3 + big_len);
    memcpy(blob, "ab\n", 3);
    memcpy(blob + 3, big, big_len);
    *out_file = make_file((const uint8_t *)blob, 3 + big_len);
    free(blob);
    BrdDoc *doc = brd_doc_from_file(*out_file, fx->pool);
    return doc;
}

UTEST_F(DocFixture, ScratchShrinksAfterMegaFlatten)
{
    static char big[200 * 1024];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = 'y';   /* tail marker */

    BrdFile *f = NULL;
    BrdDoc *doc = make_short_and_mega(utest_fixture, &f,
                                      big, sizeof(big));
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(2, doc->line_count);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    /* mid-line inserts activate both rows with a mid-block gap */
    brd_doc_insert_bytes(doc, 0, 1, (const uint8_t *)"Q", 1, &ei, &nr, &nc);
    BrdLineBytes lb = brd_doc_line_bytes(doc, 0);
    ASSERT_EQ(3u, lb.len);
    ASSERT_TRUE(lb.ptr != NULL && memcmp(lb.ptr, "aQb", 3) == 0);

    brd_doc_insert_bytes(doc, 1, 1000, (const uint8_t *)"Q", 1, &ei, &nr, &nc);
    lb = brd_doc_line_bytes(doc, 1);
    ASSERT_EQ((uint32_t)sizeof(big) + 1, lb.len);
    ASSERT_TRUE(lb.ptr != NULL);
    ASSERT_TRUE(lb.ptr[0] == 'x' && lb.ptr[1000] == 'Q'
                && lb.ptr[lb.len - 1] == 'y');
    ASSERT_TRUE(doc->scratch_cap >= (uint32_t)sizeof(big));

    /* the short row flattens again: the mega cap must give way */
    lb = brd_doc_line_bytes(doc, 0);
    ASSERT_EQ(3u, lb.len);
    ASSERT_TRUE(lb.ptr != NULL && memcmp(lb.ptr, "aQb", 3) == 0);
    ASSERT_TRUE(doc->scratch_cap < 8192u);

    brd_doc_close(doc);
    brd_file_close(f);
}

UTEST_F(DocFixture, ScratchTypingStopsReallocating)
{
    BrdFile *f = make_file((const uint8_t *)"seed", 4);
    BrdDoc *doc = brd_doc_from_file(f, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    /* typing at the END parks the gap (no flatten): type mid-line */
    brd_doc_insert_bytes(doc, 0, 2, (const uint8_t *)"-", 1, &ei, &nr, &nc);
    (void)brd_doc_line_bytes(doc, 0);
    uint32_t cap = doc->scratch_cap;
    ASSERT_TRUE(cap >= 5u);

    for (int i = 0; i < 10; i++) {
        brd_doc_insert_bytes(doc, 0, 2, (const uint8_t *)"x", 1, &ei, &nr, &nc);
        BrdLineBytes lb = brd_doc_line_bytes(doc, 0);
        ASSERT_EQ((uint32_t)(6 + i), lb.len);
    }
    ASSERT_EQ(cap, doc->scratch_cap);   /* the reserve absorbed the typing */

    brd_doc_close(doc);
    brd_file_close(f);
}

#ifdef _DEBUG
UTEST_F(DocFixture, ScratchShrinkReturnsHeapToBaseline)
{
    _CrtMemState s0, s1, diff;
    _CrtMemCheckpoint(&s0);

    static char big[200 * 1024];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = 'y';
    BrdFile *f = NULL;
    BrdDoc *doc = make_short_and_mega(utest_fixture, &f, big, sizeof(big));
    ASSERT_TRUE(doc != NULL);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    brd_doc_insert_bytes(doc, 1, 1000, (const uint8_t *)"Q", 1, &ei, &nr, &nc);
    (void)brd_doc_line_bytes(doc, 1);
    (void)brd_doc_line_bytes(doc, 0);
    ASSERT_TRUE(doc->scratch_cap < 8192u);

    brd_doc_close(doc);
    brd_file_close(f);
    _CrtMemCheckpoint(&s1);
    ASSERT_EQ(0, _CrtMemDifference(&diff, &s0, &s1));
}
#endif

/* A tab-free edit has a phase-free cell delta: the doc core must not
 * resolve the absolute cell (an O(line) walk on a mega line). The walk
 * counter seam proves it; tab-bearing edits still resolve and stay exact. */
UTEST_F(DocFixture, TabFreeEditSkipsCellResolution)
{
    BrdDoc *doc = utest_fixture->doc;
    static char text[40001];
    memset(text, 'a', sizeof text - 1);
    text[sizeof text - 1] = 0;

    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)text,
                                     40000, &ei, &nr, &nc));
    ASSERT_EQ(40000u, brd_grid_line_cells(doc, 0));

    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 39990, (const uint8_t *)"xy",
                                     2, &ei, &nr, &nc));
    ASSERT_EQ(40002u, brd_grid_line_cells(doc, 0));
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_EQ(40000u, brd_grid_line_cells(doc, 0));
    brd_grid_debug_walk_stats(&g1);
    ASSERT_EQ(g0.cell_of_col_calls, g1.cell_of_col_calls);

    /* a tab at cell phase 1 spans 3 cells; the phase needs the cell */
    uint64_t calls = g1.cell_of_col_calls;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 39985, (const uint8_t *)"\t",
                                     1, &ei, &nr, &nc));
    ASSERT_EQ(40003u, brd_grid_line_cells(doc, 0));
    brd_grid_debug_walk_stats(&g1);
    ASSERT_TRUE(g1.cell_of_col_calls > calls);
}

/* A tab edit before a downstream tab needs the absolute edit cell; when
 * the platform has recorded the boundary, that resolve is O(1) and not a
 * prefix walk. The counter delta proves the checkpoint path. */
UTEST_F(DocFixture, TabEditUsesCheckpoint)
{
    BrdDoc *doc = utest_fixture->doc;
    static char text[40002];
    memset(text, 'a', 40000);
    text[40000] = '\t';
    text[40001] = 0;

    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)text, 40001,
                                     &ei, &nr, &nc));
    ASSERT_EQ(40004u, brd_grid_line_cells(doc, 0));

    brd_deriv_note_cell(doc, 0, 39990, 39990);
    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 39990, (const uint8_t *)"xy", 2,
                                     &ei, &nr, &nc));
    brd_grid_debug_walk_stats(&g1);
    ASSERT_TRUE(g1.cell_of_col_calls > g0.cell_of_col_calls);
    ASSERT_EQ(0u, (uint32_t)(g1.cell_of_col_clusters
                             - g0.cell_of_col_clusters));
    ASSERT_EQ(40004u, brd_grid_line_cells(doc, 0));

    brd_grid_debug_walk_stats(&g0);
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    brd_grid_debug_walk_stats(&g1);
    ASSERT_TRUE(g1.cell_of_col_calls > g0.cell_of_col_calls);
    ASSERT_EQ(0u, (uint32_t)(g1.cell_of_col_clusters
                             - g0.cell_of_col_clusters));
    ASSERT_EQ(40004u, brd_grid_line_cells(doc, 0));
}

UTEST_F(DocFixture, SnapColUsesCheckpoint)
{
    BrdDoc *doc = utest_fixture->doc;
    static char text[40001];
    memset(text, 'a', 40000);
    text[40000] = 0;

    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)text, 40000,
                                     &ei, &nr, &nc));
    brd_deriv_note_cell(doc, 0, 30000, 30000);

    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    ASSERT_EQ(30010u, brd_doc_snap_col(doc, 0, 30010));
    brd_grid_debug_walk_stats(&g1);
    ASSERT_EQ(1u, (uint32_t)(g1.snap_calls - g0.snap_calls));
    ASSERT_TRUE(g1.snap_clusters - g0.snap_clusters <= 10);

    brd_grid_debug_walk_stats(&g0);
    ASSERT_EQ(30010u, brd_doc_snap_col(doc, 0, 30010));
    brd_grid_debug_walk_stats(&g1);
    ASSERT_EQ(0u, (uint32_t)(g1.snap_clusters - g0.snap_clusters));

    brd_deriv_note_cell(doc, 0, 40000, 40000);
    brd_grid_debug_walk_stats(&g0);
    ASSERT_EQ(40000u, brd_doc_snap_col(doc, 0, 40000));
    brd_grid_debug_walk_stats(&g1);
    ASSERT_EQ(0u, (uint32_t)(g1.snap_clusters - g0.snap_clusters));
}

/* Every history op type must round-trip undo -> redo byte-exactly. */
typedef bool (*OpApplyFn)(BrdDoc *doc);

static bool op_insert_one(BrdDoc *doc)
{
    BrdEditInfo ei; int nr = 0, nc = 0;
    return brd_doc_insert_cp(doc, 0, 1, 'X', &ei, &nr, &nc);
}

static bool op_delete_fwd_one(BrdDoc *doc)
{
    BrdEditInfo ei;
    return brd_doc_delete_fwd(doc, 0, 1, 1, &ei);
}

static bool op_delete_back_one(BrdDoc *doc)
{
    BrdEditInfo ei; int nr = 0, nc = 0;
    return brd_doc_backspace(doc, 0, 2, 1, &ei, &nr, &nc);
}

static bool op_enter_one(BrdDoc *doc)
{
    BrdEditInfo ei; int nr = 0, nc = 0;
    return brd_doc_enter(doc, 0, 1, &ei, &nr, &nc);
}

static bool op_merge_one(BrdDoc *doc)
{
    BrdEditInfo ei; int nr = 0, nc = 0;
    return brd_doc_backspace(doc, 1, 0, 1, &ei, &nr, &nc);
}

static bool op_delete_range_one(BrdDoc *doc)
{
    BrdEditInfo ei;
    return brd_doc_delete_range(doc, 0, 1, 2, 2, &ei);
}

static bool op_insert_range_one(BrdDoc *doc)
{
    static const char *pieces[] = { "X", "YZ" };
    uint32_t blen = 0;
    uint8_t *blob = make_blob(pieces, 2, BRD_EOL_LF, &blen);
    if (!blob) return false;
    BrdEditInfo ei; int nr = 0, nc = 0;
    bool ok = brd_doc_insert_block(doc, 0, 1, blob, blen, &ei, &nr, &nc);
    free(blob);
    return ok;
}

static bool op_prefix_range_one(BrdDoc *doc)
{
    int8_t deltas[2] = { 0, 0 };
    BrdEditInfo ei;
    return brd_doc_indent_range(doc, 0, 1, false, 0, 0, deltas, &ei);
}

static bool op_series_one(BrdDoc *doc)
{
    BrdFindMatch m = { .row = 0, .col = 1, .len = 1, .end_row = 0,
                       .end_col = 2 };
    BrdEditInfo ei;
    return brd_doc_replace_matches(doc, &m, 1, (const uint8_t *)"Z", 1,
                                   0, 0, &ei);
}

static bool op_replace_spans_one(BrdDoc *doc)
{
    BrdReplaceSpan spans[2] = {
        { .row = 0, .col = 1, .old_len = 1,
          .new_bytes = (const uint8_t *)"XY", .new_len = 2 },
        { .row = 2, .col = 0, .old_len = 2,
          .new_bytes = NULL, .new_len = 0 },
    };
    BrdEditInfo ei;
    return brd_doc_replace_spans(doc, spans, 2, 0, 0, &ei);
}

static void op_series(BrdDoc *d, OomResult *r)
{
    r->ok = op_series_one(d);
}

static void op_replace_spans(BrdDoc *d, OomResult *r)
{
    r->ok = op_replace_spans_one(d);
}

UTEST_F(DocFixture, PoolOomReplaceEditsAreAtomic)
{
    static const char *base = "abc\r\ndef\r\nghi\r\n";
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, base,
                                       "series", op_series));
    ASSERT_TRUE(check_pool_fail_atomic(utest_fixture->pool, base,
                                       "replace-spans",
                                       op_replace_spans));
}

UTEST_F(DocFixture, EveryOpTypeUndoRedoRoundTrips)
{
    static const struct { const char *name; OpApplyFn fn; } ops[] = {
        { "insert",       op_insert_one },
        { "delete-fwd",   op_delete_fwd_one },
        { "delete-back",  op_delete_back_one },
        { "enter",        op_enter_one },
        { "merge",        op_merge_one },
        { "delete-range", op_delete_range_one },
        { "insert-range", op_insert_range_one },
        { "prefix-range", op_prefix_range_one },
        { "series",       op_series_one },
        { "replace-spans", op_replace_spans_one },
    };
    static const char *base = "abc\r\ndef\r\nghi\r\n";

    for (size_t i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) {
        BrdFile *file = NULL;
        BrdDoc *doc = open_doc(utest_fixture->pool, base, &file);
        ASSERT_TRUE(doc != NULL);
        ASSERT_TRUE(ops[i].fn(doc));

        size_t after_len = 0;
        uint8_t *after = brd_doc_serialize(doc, &(BrdSaveOpts){
            .encoding = BRD_ENC_UTF8,
            .eol_override = BRD_EOL_NONE, .bom = false,
        }, &after_len, NULL);
        ASSERT_TRUE(after != NULL);

        BrdEditInfo ei;
        int nr = 0, nc = 0;
        ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
        ASSERT_TRUE(doc_bytes_eq(doc, base));

        ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
        BrdSaveOpts opts = { .encoding = BRD_ENC_UTF8,
                             .eol_override = BRD_EOL_NONE, .bom = false };
        size_t redone_len = 0;
        uint8_t *redone = brd_doc_serialize(doc, &opts, &redone_len, NULL);
        ASSERT_TRUE(redone != NULL);
        ASSERT_EQ(after_len, redone_len);
        ASSERT_TRUE(memcmp(after, redone, after_len) == 0);

        ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
        ASSERT_TRUE(doc_bytes_eq(doc, base));

        free(redone);
        free(after);
        brd_doc_close(doc);
        brd_file_close(file);
    }
}

UTEST_F(DocFixture, IndentStyleReportsAutoSamples)
{
    BrdDoc *doc = utest_fixture->doc;
    bool spaces = false;
    brd_doc_set_indent_mode(doc, BRD_INDENT_AUTO);
    ASSERT_FALSE(brd_doc_indent_style(doc, 0, &spaces));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"    a", 5,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(brd_doc_indent_style(doc, 0, &spaces));
    ASSERT_TRUE(spaces);

    ASSERT_TRUE(brd_doc_enter(doc, 0, 5, &ei, &nr, &nc));
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 1, 0, (const uint8_t *)"\tb", 2,
                                     &ei, &nr, &nc));
    ASSERT_TRUE(brd_doc_indent_style(doc, 0, &spaces));
    ASSERT_FALSE(spaces);

    brd_doc_set_indent_mode(doc, BRD_INDENT_SPACES);
    ASSERT_TRUE(brd_doc_indent_style(doc, 0, &spaces));
    ASSERT_TRUE(spaces);
    brd_doc_set_indent_mode(doc, BRD_INDENT_TABS);
    ASSERT_TRUE(brd_doc_indent_style(doc, 0, &spaces));
    ASSERT_FALSE(spaces);
}

UTEST_F(DocFixture, ConvertIndentRowsToSpacesAndTabs)
{
    static const char *base = "  a\r\n\tb\r\n    c\r\n  \t d\r\n   \r\nq";
    BrdFile *file = NULL;
    BrdDoc *doc = open_doc(utest_fixture->pool, base, &file);
    ASSERT_TRUE(doc != NULL);
    brd_doc_set_tab_size(doc, 4);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_convert_indent(doc, 0, 5, true, false, 0, 0, &ei));
    ASSERT_TRUE(ei.is_series);
    ASSERT_TRUE(line_eq(doc, 0, "  a"));
    ASSERT_TRUE(line_eq(doc, 1, "    b"));
    ASSERT_TRUE(line_eq(doc, 2, "    c"));
    ASSERT_TRUE(line_eq(doc, 3, "     d"));
    ASSERT_TRUE(line_eq(doc, 4, "   "));
    ASSERT_TRUE(line_eq(doc, 5, "q"));

    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(doc_bytes_eq(doc, base));
    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(doc, 1, "    b"));
    ASSERT_TRUE(line_eq(doc, 3, "     d"));
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(doc_bytes_eq(doc, base));

    ASSERT_TRUE(brd_doc_convert_indent(doc, 0, 5, false, false, 0, 0, &ei));
    ASSERT_TRUE(ei.is_series);
    ASSERT_TRUE(line_eq(doc, 0, "  a"));
    ASSERT_TRUE(line_eq(doc, 1, "\tb"));
    ASSERT_TRUE(line_eq(doc, 2, "\tc"));
    ASSERT_TRUE(line_eq(doc, 3, "\t d"));
    ASSERT_TRUE(line_eq(doc, 4, "   "));

    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(doc_bytes_eq(doc, base));

    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST_F(DocFixture, ConvertIndentNoChangeIsNotAnUndoRecord)
{
    static const char *base = "q\r\n  w";
    BrdFile *file = NULL;
    BrdDoc *doc = open_doc(utest_fixture->pool, base, &file);
    ASSERT_TRUE(doc != NULL);
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_convert_indent(doc, 0, 1, true, false, 0, 0, &ei));
    ASSERT_FALSE(ei.is_series);
    ASSERT_FALSE(brd_doc_can_undo(doc));
    ASSERT_TRUE(doc_bytes_eq(doc, base));
    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST_F(DocFixture, ConvertIndentWhitespaceOnlyRows)
{
    static const char *base = "      \r\n\t\r\n      x";
    BrdFile *file = NULL;
    BrdDoc *doc = open_doc(utest_fixture->pool, base, &file);
    ASSERT_TRUE(doc != NULL);
    brd_doc_set_tab_size(doc, 4);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_convert_indent(doc, 0, 2, true, false, 0, 0, &ei));
    ASSERT_FALSE(ei.is_series);
    ASSERT_FALSE(brd_doc_can_undo(doc));
    ASSERT_TRUE(doc_bytes_eq(doc, base));

    ASSERT_TRUE(brd_doc_convert_indent(doc, 0, 2, true, true, 0, 0, &ei));
    ASSERT_TRUE(ei.is_series);
    ASSERT_TRUE(line_eq(doc, 0, "      "));
    ASSERT_TRUE(line_eq(doc, 1, "    "));
    ASSERT_TRUE(line_eq(doc, 2, "      x"));

    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(doc_bytes_eq(doc, base));
    ASSERT_FALSE(brd_doc_can_undo(doc));

    ASSERT_TRUE(brd_doc_convert_indent(doc, 0, 2, false, true, 0, 0, &ei));
    ASSERT_TRUE(ei.is_series);
    ASSERT_TRUE(line_eq(doc, 0, "\t  "));
    ASSERT_TRUE(line_eq(doc, 1, "\t"));
    ASSERT_TRUE(line_eq(doc, 2, "\t  x"));

    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(doc_bytes_eq(doc, base));

    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST_F(DocFixture, TrimTrailingWhitespaceRows)
{
    static const char *base = "a  \r\nb\t \r\n   \r\n\r\nc";
    BrdFile *file = NULL;
    BrdDoc *doc = open_doc(utest_fixture->pool, base, &file);
    ASSERT_TRUE(doc != NULL);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_trim_trailing_ws(doc, 0, 4, 0, 0, &ei));
    ASSERT_TRUE(ei.is_series);
    ASSERT_TRUE(line_eq(doc, 0, "a"));
    ASSERT_TRUE(line_eq(doc, 1, "b"));
    ASSERT_TRUE(line_eq(doc, 2, ""));
    ASSERT_TRUE(line_eq(doc, 3, ""));
    ASSERT_TRUE(line_eq(doc, 4, "c"));

    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(doc_bytes_eq(doc, base));
    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, NULL, NULL, NULL));
    ASSERT_TRUE(line_eq(doc, 2, ""));
    ASSERT_TRUE(line_eq(doc, 4, "c"));

    int hist_before = doc->hist.count;
    ASSERT_TRUE(brd_doc_trim_trailing_ws(doc, 0, 4, 0, 0, &ei));
    ASSERT_FALSE(ei.is_series);
    ASSERT_EQ(hist_before, doc->hist.count);

    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST_F(DocFixture, IndentWithSpacesUndoesExactBytes)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"a", 1, &ei, &nr, &nc);
    brd_doc_enter(doc, 0, 1, &ei, &nr, &nc);
    brd_doc_insert_bytes(doc, 1, 0, (const uint8_t *)"b", 1, &ei, &nr, &nc);
    brd_doc_set_tab_size(doc, 2);
    brd_doc_set_indent_mode(doc, BRD_INDENT_SPACES);

    int8_t deltas[2] = { 0, 0 };
    ASSERT_TRUE(brd_doc_indent_range(doc, 0, 1, false, 0, 0, deltas, &ei));
    ASSERT_EQ(2, deltas[0]);
    ASSERT_EQ(2, deltas[1]);
    ASSERT_TRUE(line_eq(doc, 0, "  a"));
    ASSERT_TRUE(line_eq(doc, 1, "  b"));

    BrdEditInfo uei;
    bool more = true;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &nr, &nc, &more, NULL, NULL));
    ASSERT_FALSE(more);
    ASSERT_TRUE(line_eq(doc, 0, "a"));
    ASSERT_TRUE(line_eq(doc, 1, "b"));

    more = true;
    ASSERT_TRUE(brd_doc_redo(doc, &uei, &nr, &nc, &more, NULL, NULL));
    ASSERT_FALSE(more);
    ASSERT_TRUE(line_eq(doc, 0, "  a"));
    ASSERT_TRUE(line_eq(doc, 1, "  b"));

    ASSERT_TRUE(brd_doc_indent_range(doc, 0, 1, true, 0, 0, deltas, &ei));
    ASSERT_EQ(-2, deltas[0]);
    ASSERT_EQ(-2, deltas[1]);
    ASSERT_TRUE(line_eq(doc, 0, "a"));
    ASSERT_TRUE(line_eq(doc, 1, "b"));
}

UTEST_F(DocFixture, UndoOfTabInsertAtLineEndKeepsCells)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"\ta", 2, &ei, &nr, &nc);
    ASSERT_EQ(5u, brd_grid_line_cells(doc, 0));
    brd_doc_undo_seal(doc);
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 2, (const uint8_t *)"\t", 1,
                                     &ei, &nr, &nc));
    ASSERT_EQ(8u, brd_grid_line_cells(doc, 0));

    BrdEditInfo uei;
    bool more = true;
    ASSERT_TRUE(brd_doc_undo(doc, &uei, &nr, &nc, &more, NULL, NULL));
    ASSERT_FALSE(more);
    ASSERT_EQ(5u, brd_grid_line_cells(doc, 0));
    ASSERT_TRUE(line_eq(doc, 0, "\ta"));
}

UTEST_F(DocFixture, IndentModeAutoFollowsNeighbourIndent)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"  a", 3, &ei, &nr, &nc);
    brd_doc_enter(doc, 0, 3, &ei, &nr, &nc);
    brd_doc_insert_bytes(doc, 1, 0, (const uint8_t *)"  b", 3, &ei, &nr, &nc);
    brd_doc_set_tab_size(doc, 2);
    ASSERT_TRUE(brd_doc_indent_spaces(doc, 0));
    ASSERT_TRUE(brd_doc_indent_spaces(doc, 1));

    int8_t deltas[1];
    ASSERT_TRUE(brd_doc_indent_range(doc, 0, 0, false, 0, 0, deltas, &ei));
    ASSERT_TRUE(line_eq(doc, 0, "    a"));

    brd_doc_set_indent_mode(doc, BRD_INDENT_TABS);
    ASSERT_FALSE(brd_doc_indent_spaces(doc, 0));
    brd_doc_set_indent_mode(doc, BRD_INDENT_SPACES);
    ASSERT_TRUE(brd_doc_indent_spaces(doc, 0));
}

UTEST_F(DocFixture, IndentModeAutoFallsBackToTabs)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"\ta", 2, &ei, &nr, &nc);
    brd_doc_enter(doc, 0, 2, &ei, &nr, &nc);
    brd_doc_insert_bytes(doc, 1, 0, (const uint8_t *)"\tb", 2, &ei, &nr, &nc);
    ASSERT_FALSE(brd_doc_indent_spaces(doc, 0));

    int8_t deltas[1];
    ASSERT_TRUE(brd_doc_indent_range(doc, 0, 0, false, 0, 0, deltas, &ei));
    ASSERT_TRUE(line_eq(doc, 0, "\t\ta"));
}

UTEST_F(DocFixture, IndentOutdentHonoursDocumentTabSize)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"  x", 3, &ei, &nr, &nc);
    brd_doc_set_tab_size(doc, 2);
    brd_doc_set_indent_mode(doc, BRD_INDENT_TABS);

    int8_t deltas[1];
    ASSERT_TRUE(brd_doc_indent_range(doc, 0, 0, true, 0, 0, deltas, &ei));
    ASSERT_EQ(-2, deltas[0]);
    ASSERT_TRUE(line_eq(doc, 0, "x"));

    ASSERT_TRUE(brd_doc_indent_range(doc, 0, 0, false, 0, 0, deltas, &ei));
    ASSERT_EQ(1, deltas[0]);
    ASSERT_TRUE(line_eq(doc, 0, "\tx"));
    ASSERT_EQ(3u, brd_grid_line_cells(doc, 0));
}

UTEST_F(DocFixture, LeadingWhitespaceRunBytesAndCells)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0,
                                     (const uint8_t *)" \t  ab\tc", 8,
                                     &ei, &nr, &nc));

    uint8_t buf[8];
    memset(buf, 0, sizeof buf);
    uint32_t cells = 0;
    ASSERT_EQ(4u, brd_doc_leading_ws(doc, 0, buf, sizeof buf, &cells));
    ASSERT_EQ(6u, cells);
    ASSERT_EQ(0, memcmp(buf, " \t  ", 4));

    uint8_t small[2] = { 0, 0 };
    cells = 0;
    ASSERT_EQ(4u, brd_doc_leading_ws(doc, 0, small, sizeof small, &cells));
    ASSERT_EQ(6u, cells);
    ASSERT_EQ(0, memcmp(small, " \t", 2));

    ASSERT_EQ(4u, brd_doc_leading_ws(doc, 0, NULL, 0, NULL));
    ASSERT_EQ(0u, brd_doc_leading_ws(doc, 99, NULL, 0, NULL));

    ASSERT_TRUE(brd_doc_enter(doc, 0, 8, &ei, &nr, &nc));
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 1, 0, (const uint8_t *)"x  ", 3,
                                     &ei, &nr, &nc));
    ASSERT_EQ(0u, brd_doc_leading_ws(doc, 1, NULL, 0, NULL));

    brd_doc_set_tab_size(doc, 2);
    cells = 0;
    ASSERT_EQ(4u, brd_doc_leading_ws(doc, 0, NULL, 0, &cells));
    ASSERT_EQ(4u, cells);

    BrdFile *file = NULL;
    BrdDoc *clean = open_doc(utest_fixture->pool, "\t x\n", &file);
    ASSERT_TRUE(clean != NULL);
    cells = 0;
    ASSERT_EQ(2u, brd_doc_leading_ws(clean, 0, NULL, 0, &cells));
    ASSERT_EQ(5u, cells);
    brd_doc_close(clean);
    brd_file_close(file);
}

UTEST_F(DocFixture, StaleMegaLineEditSkipsLineWalk)
{
    const size_t n = 200000;
    char *text = (char *)malloc(n + 1);
    ASSERT_TRUE(text != NULL);
    memset(text, 'a', n);
    text[n - 1] = '\t';
    text[n] = 0;
    BrdFile *file = NULL;
    BrdDoc *doc = open_doc(utest_fixture->pool, text, &file);
    free(text);
    ASSERT_TRUE(doc != NULL);

    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 100000,
                                     (const uint8_t *)"\t", 1,
                                     &ei, &nr, &nc));
    ASSERT_TRUE((brd_doc_line(doc, 0)->flags & BRD_LF_CELLS_STALE) != 0);

    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 150000,
                                     (const uint8_t *)"x", 1,
                                     &ei, &nr, &nc));
    brd_grid_debug_walk_stats(&g1);
    ASSERT_EQ((uint64_t)0,
              g1.line_cells_clusters - g0.line_cells_clusters);
    ASSERT_TRUE((brd_doc_line(doc, 0)->flags & BRD_LF_CELLS_STALE) != 0);

    brd_doc_close(doc);
    brd_file_close(file);
}

UTEST_F(DocFixture, HasTextPredicate)
{
    ASSERT_FALSE(brd_doc_has_text(NULL));
    ASSERT_FALSE(brd_doc_has_text(utest_fixture->doc));
    int col = 0;
    type_text(utest_fixture->doc, 0, &col, "x");
    ASSERT_TRUE(brd_doc_has_text(utest_fixture->doc));
    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_enter(utest_fixture->doc, 0, 1, &ei, &nr, &nc));
    ASSERT_TRUE(brd_doc_has_text(utest_fixture->doc));
}

#define trim_push_group(doc, text) do {                                      \
    BrdEditInfo _ei;                                                         \
    int _nr, _nc;                                                            \
    brd_doc_begin_group(doc);                                                \
    ASSERT_TRUE(brd_doc_insert_bytes((doc), 0, 0,                            \
                                     (const uint8_t *)(text),                \
                                     (uint32_t)strlen(text),                 \
                                     &_ei, &_nr, &_nc));                     \
    brd_doc_end_group(doc);                                                  \
} while (0)

UTEST_F(DocFixture, TrimHistoryWithoutSaveDropsWholeGroups)
{
    BrdDoc *doc = utest_fixture->doc;
    trim_push_group(doc, "aaa");
    trim_push_group(doc, "bbb");
    trim_push_group(doc, "ccc");
    ASSERT_EQ(3, brd_doc_history_pos(doc));
    ASSERT_EQ((uint64_t)9, doc->hist.payload_bytes);

    ASSERT_EQ(3, brd_doc_trim_history(doc, UINT64_MAX));
    ASSERT_EQ(0, brd_doc_history_pos(doc));
    ASSERT_FALSE(brd_doc_can_undo(doc));
    ASSERT_EQ((uint64_t)0, doc->hist.payload_bytes);
    ASSERT_EQ(doc->hist.base_state_id, brd_doc_state_id(doc));
}

UTEST_F(DocFixture, TrimHistoryStopsAtSavedBaseline)
{
    BrdDoc *doc = utest_fixture->doc;
    trim_push_group(doc, "one");
    trim_push_group(doc, "two");
    trim_push_group(doc, "thr");
    trim_push_group(doc, "fou");
    doc->saved_state_id = brd_doc_state_id(doc);
    doc->has_saved = true;
    uint64_t saved = doc->saved_state_id;
    trim_push_group(doc, "fiv");
    trim_push_group(doc, "six");

    ASSERT_EQ(4, brd_doc_trim_history(doc, UINT64_MAX));
    ASSERT_EQ(2, brd_doc_history_pos(doc));
    ASSERT_EQ(saved, doc->hist.base_state_id);
    ASSERT_EQ((uint64_t)6, doc->hist.payload_bytes);

    BrdEditInfo ei;
    int nr, nc;
    bool more = false;
    BrdGroupRange range;
    BrdOpSelSnap pre;
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, &more, &range, &pre));
    ASSERT_FALSE(more);
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, &more, &range, &pre));
    ASSERT_FALSE(more);
    ASSERT_FALSE(brd_doc_can_undo(doc));
    ASSERT_EQ(saved, brd_doc_state_id(doc));
}

UTEST_F(DocFixture, TrimHistoryKeepsPositionZeroSavedBaseline)
{
    BrdDoc *doc = utest_fixture->doc;
    doc->saved_state_id = 0;
    doc->has_saved = true;
    trim_push_group(doc, "aaa");
    ASSERT_EQ(0, brd_doc_trim_history(doc, UINT64_MAX));
    ASSERT_EQ(1, brd_doc_history_pos(doc));
}

UTEST_F(DocFixture, TrimHistoryDoesNotCutOpenGroup)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_begin_group(doc);
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"abc", 3,
                                     &ei, &nr, &nc));
    ASSERT_EQ(0, brd_doc_trim_history(doc, UINT64_MAX));
    ASSERT_EQ(1, brd_doc_history_pos(doc));
    brd_doc_end_group(doc);
}

UTEST_F(DocFixture, TrimHistoryKeepsRedoTail)
{
    BrdDoc *doc = utest_fixture->doc;
    trim_push_group(doc, "aaa");
    trim_push_group(doc, "bbb");
    trim_push_group(doc, "ccc");
    BrdEditInfo ei;
    int nr, nc;
    bool more = false;
    BrdGroupRange range;
    BrdOpSelSnap pre;
    ASSERT_TRUE(brd_doc_undo(doc, &ei, &nr, &nc, &more, &range, &pre));
    ASSERT_FALSE(more);
    ASSERT_EQ(2, brd_doc_history_pos(doc));
    ASSERT_EQ(2, brd_doc_trim_history(doc, UINT64_MAX));
    ASSERT_EQ(0, brd_doc_history_pos(doc));
    ASSERT_EQ(1, doc->hist.count);
    ASSERT_TRUE(brd_doc_can_redo(doc));
    ASSERT_EQ((uint64_t)3, doc->hist.payload_bytes);
    ASSERT_TRUE(brd_doc_redo(doc, &ei, &nr, &nc, &more, &range, &pre));
    ASSERT_FALSE(more);
}

UTEST_F(DocFixture, TrimHistoryFreesOnlyEnoughGroups)
{
    BrdDoc *doc = utest_fixture->doc;
    trim_push_group(doc, "aaa");
    trim_push_group(doc, "bbb");
    trim_push_group(doc, "ccc");
    uint64_t free_bytes = (uint64_t)flo_avail(utest_fixture->pool);
    ASSERT_EQ(2, brd_doc_trim_history(doc, free_bytes + 4));
    ASSERT_EQ(1, brd_doc_history_pos(doc));
    ASSERT_EQ((uint64_t)3, doc->hist.payload_bytes);
}


/* Entry budget for a byte cap: one chunk stays free so the store can
 * allocate while a trim of a few entries makes room at the cap. */
static int hist_budget_for(uint64_t cap_bytes)
{
    uint64_t chunks = cap_bytes / sizeof(BrdHistChunk);
    return chunks > 0 ? (int)((chunks - 1) * HIST_CHUNK_OPS) : 0;
}

UTEST_F(DocFixture, HistoryCapTrimsOldestGroups)
{
    BrdDoc *doc = utest_fixture->doc;
    uint64_t cap = 2u * 1024u * 1024u;
    brd_doc_debug_set_history_cap(doc, cap);
    int budget = hist_budget_for(cap);
    ASSERT_TRUE(budget > 0);

    for (int i = 0; i < budget + 8; i++)
        trim_push_group(doc, "a");
    ASSERT_EQ(budget, brd_doc_history_pos(doc));
    ASSERT_TRUE(brd_history_heap_bytes(&doc->hist) <= cap);
    ASSERT_EQ(8, (int)doc->hist.trimmed_groups);
}

/* An opened file that was never saved stamps saved_state_id == 0; the cap
 * trim must cross that baseline instead of locking the editor. */
UTEST_F(DocFixture, HistoryCapTrimCrossesSavedBaseline)
{
    BrdDoc *doc = utest_fixture->doc;
    doc->saved_state_id = 0;
    doc->has_saved = true;
    uint64_t cap = 2u * 1024u * 1024u;
    brd_doc_debug_set_history_cap(doc, cap);
    int budget = hist_budget_for(cap);
    ASSERT_TRUE(budget > 0);

    for (int i = 0; i < budget + 3; i++)
        trim_push_group(doc, "a");
    ASSERT_EQ(budget, brd_doc_history_pos(doc));
    ASSERT_TRUE(doc->hist.base_state_id != 0);
    ASSERT_EQ(3, (int)doc->hist.trimmed_groups);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    bool more = false;
    BrdGroupRange range;
    BrdOpSelSnap pre;
    for (int guard = 0; guard < budget + 10; guard++)
        if (!brd_doc_undo(doc, &ei, &nr, &nc, &more, &range, &pre))
            break;
    ASSERT_EQ(0, brd_doc_history_pos(doc));
    ASSERT_TRUE(brd_doc_state_id(doc) != doc->saved_state_id);
}

/* The open group alone can block the cut: the edit must be refused
 * without touching the content or the history. */
UTEST_F(DocFixture, HistoryCapRefusalIsAtomic)
{
    BrdDoc *doc = utest_fixture->doc;
    uint64_t cap = 2u * 1024u * 1024u;
    brd_doc_debug_set_history_cap(doc, cap);
    int budget = hist_budget_for(cap);
    ASSERT_TRUE(budget > 0);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    brd_doc_begin_group(doc);
    int applied = 0;
    for (int i = 0; i < budget + 100; i++) {
        if (!brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"x", 1,
                                  &ei, &nr, &nc))
            break;
        applied++;
    }
    ASSERT_EQ(budget, applied);
    ASSERT_EQ(budget, brd_doc_history_pos(doc));

    uint32_t ver = doc->content_version;
    int lines = doc->line_count;
    uint64_t mark = brd_oom_mark();
    ASSERT_FALSE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"y", 1,
                                      &ei, &nr, &nc));
    ASSERT_EQ(BRD_OOM_KIND_HISTORY, brd_oom_unrecovered_since(mark));
    ASSERT_EQ(ver, doc->content_version);
    ASSERT_EQ(lines, doc->line_count);
    ASSERT_EQ(budget, doc->hist.count);
    ASSERT_EQ(budget, doc->hist.pos);
    brd_doc_end_group(doc);
}

UTEST_F(DocFixture, PasteEolSetterValidates)
{
    BrdDoc *doc = utest_fixture->doc;
    ASSERT_TRUE(brd_doc_set_paste_eol(doc, BRD_EOL_LF));
    ASSERT_EQ(BRD_EOL_LF, doc->paste_eol);
    ASSERT_TRUE(brd_doc_set_paste_eol(doc, BRD_EOL_CRLF));
    ASSERT_EQ(BRD_EOL_CRLF, doc->paste_eol);
    ASSERT_FALSE(brd_doc_set_paste_eol(doc, BRD_EOL_NONE));
    ASSERT_EQ(BRD_EOL_CRLF, doc->paste_eol);
    ASSERT_FALSE(brd_doc_set_paste_eol(doc, (BrdEol)4));
    ASSERT_EQ(BRD_EOL_CRLF, doc->paste_eol);
    ASSERT_FALSE(brd_doc_set_paste_eol(NULL, BRD_EOL_LF));
}

UTEST_F(DocFixture, BudgetRejectsOversizedSpanReplace)
{
    BrdDoc *doc = utest_fixture->doc;
    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"abcd", 4,
                                     &ei, &nr, &nc));
    brd_doc_debug_set_budget(doc, 3, 0);

    BrdReplaceSpan span = {
        .row = 0, .col = 0, .old_len = 1,
        .new_bytes = (const uint8_t *)"abcdef", .new_len = 6,
    };
    int pos = brd_doc_history_pos(doc);
    uint32_t v = doc->content_version;
    ASSERT_FALSE(brd_doc_replace_spans(doc, &span, 1, 0, 0, &ei));
    ASSERT_EQ(v, doc->content_version);
    ASSERT_EQ(pos, brd_doc_history_pos(doc));
    ASSERT_TRUE(line_eq(doc, 0, "abcd"));
}

UTEST_F(DocFixture, BudgetRejectsOversizedBlockInsert)
{
    BrdDoc *doc = utest_fixture->doc;
    brd_doc_debug_set_budget(doc, 2, 0);

    const uint8_t blob[] = {
        1, 0, 0, 0,             /* one piece */
        5, 0, 0, 0,             /* len */
        'h', 'e', 'l', 'l', 'o',
        (uint8_t)BRD_EOL_NONE,
    };
    BrdEditInfo ei;
    int nr, nc;
    ASSERT_FALSE(brd_doc_insert_block(doc, 0, 0, blob, sizeof blob,
                                      &ei, &nr, &nc));
    ASSERT_EQ(0u, doc->content_version);
    ASSERT_EQ(0, brd_doc_history_pos(doc));
    ASSERT_TRUE(line_eq(doc, 0, ""));
}

UTEST_F(DocFixture, BudgetRejectsWhenPoolFloorIsNear)
{
    BrdDoc *doc = utest_fixture->doc;
    brd_doc_debug_set_budget(doc, BRD_MAX_DOC_BYTES, 1ull << 40);

    BrdEditInfo ei;
    int nr, nc;
    ASSERT_FALSE(brd_doc_insert_cp(doc, 0, 0, 'x', &ei, &nr, &nc));
    ASSERT_EQ(0u, doc->content_version);
    ASSERT_EQ(0, brd_doc_history_pos(doc));
    ASSERT_TRUE(line_eq(doc, 0, ""));
}

/* ══════════════════════════════════════════════════════════════════════
 * Threads: print layouts clone and lex while the UI owns its documents
 * ══════════════════════════════════════════════════════════════════════ */

#define DOC_ID_THREADS       4
#define DOC_IDS_PER_THREAD 500

typedef struct {
    uint32_t ids[DOC_IDS_PER_THREAD];
    int      count;
    int      status;   /* 0 ok, 1 pool, 2 doc, 3 leaked pool blocks */
} DocIdJob;

static int doc_id_worker(void *arg)
{
    DocIdJob *job = (DocIdJob *)arg;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    if (!pool) {
        job->status = 1;
        return 1;
    }
    for (int i = 0; i < DOC_IDS_PER_THREAD; i++) {
        BrdDoc *doc = brd_doc_new(pool);
        if (!doc) {
            job->status = 2;
            break;
        }
        job->ids[job->count++] = doc->doc_id;
        brd_doc_close(doc);
    }
    size_t live = 1, bytes = 1;
    flo_live_state(pool, &live, &bytes);
    flo_pool_destroy(pool);
    if (job->status == 0 && (live || bytes)) job->status = 3;
    return job->status;
}

#define LEX_THREADS          4
#define LEX_DOCS_PER_THREAD 20

typedef struct {
    BrdLang lang;
    const char *text;
    int status;   /* 0 ok, 1 pool/file, 2 attach, 3 scan, 4 leaked blocks */
} LexJob;

static int lex_worker(void *arg)
{
    LexJob *job = (LexJob *)arg;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    if (!pool) {
        job->status = 1;
        return 1;
    }
    const size_t len = strlen(job->text);
    for (int i = 0; i < LEX_DOCS_PER_THREAD && job->status == 0; i++) {
        uint8_t *buf = (uint8_t *)malloc(len + 2);
        if (!buf) {
            job->status = 1;
            break;
        }
        memcpy(buf, job->text, len);
        buf[len] = 0;
        buf[len + 1] = 0;
        BrdFile *f = brd_file_from_mem(buf, len);
        if (!f) {
            free(buf);
            job->status = 1;
            break;
        }
        BrdDoc *doc = brd_doc_from_file(f, pool);
        if (!doc) {
            brd_file_close(f);
            job->status = 1;
            break;
        }
        if (brd_lex_attach_ex(doc, job->lang) != BRD_LEX_ATTACH_OK) {
            job->status = 2;
        } else {
            for (int guard = 0; guard < 64 && brd_lex_scan_pending(doc);
                 guard++) {
                if (brd_lex_scan_to(doc, -1, 1u << 20)) break;
                if (brd_lex_scan_failed(doc)) break;
            }
            if (brd_lex_scan_failed(doc) || brd_lex_scan_pending(doc))
                job->status = 3;
        }
        brd_doc_close(doc);
        brd_file_close(f);
    }
    size_t live = 1, bytes = 1;
    flo_live_state(pool, &live, &bytes);
    flo_pool_destroy(pool);
    if (job->status == 0 && (live || bytes)) job->status = 4;
    return job->status;
}

static const BrdLang k_lex_langs[LEX_THREADS] = {
    BRD_LANG_JSON, BRD_LANG_CPP, BRD_LANG_BAT, BRD_LANG_MD
};

static const char *const k_lex_texts[LEX_THREADS] = {
    "{ \"key\": [1, 2, 3] }\n",
    "int main(void) { return 0; }\n",
    "@echo off\nrem comment\nset X=1\n",
    "# Title\n\nSome **bold** text.\n",
};

UTEST(threads, DocIdsUniqueAcrossThreads)
{
    /* The id counter is process-wide: duplicates mean it is not atomic. */
    DocIdJob jobs[DOC_ID_THREADS];
    thrd_t th[DOC_ID_THREADS];
    memset(jobs, 0, sizeof jobs);
    for (int i = 0; i < DOC_ID_THREADS; i++)
        ASSERT_EQ(thrd_success, thrd_create(&th[i], doc_id_worker, &jobs[i]));
    for (int i = 0; i < DOC_ID_THREADS; i++) {
        int rc = -1;
        ASSERT_EQ(thrd_success, thrd_join(th[i], &rc));
        ASSERT_EQ(0, jobs[i].status);
        ASSERT_EQ(DOC_IDS_PER_THREAD, jobs[i].count);
    }
    for (int i = 0; i < DOC_ID_THREADS; i++) {
        for (int j = 0; j < jobs[i].count; j++) {
            ASSERT_NE(0u, jobs[i].ids[j]);
            for (int k = 0; k < DOC_ID_THREADS; k++)
                for (int l = 0; l < jobs[k].count; l++)
                    if (i != k || j != l)
                        ASSERT_NE(jobs[i].ids[j], jobs[k].ids[l]);
        }
    }
}

UTEST(threads, LexAttachConcurrent)
{
    /* Attaching lexers from several threads fills the shared grammar
     * cache concurrently; without the cache lock this double-builds or
     * crashes. Documents die before the cache reset below. */
    LexJob jobs[LEX_THREADS];
    thrd_t th[LEX_THREADS];
    for (int i = 0; i < LEX_THREADS; i++) {
        jobs[i].lang = k_lex_langs[i];
        jobs[i].text = k_lex_texts[i];
        jobs[i].status = 0;
    }
    for (int i = 0; i < LEX_THREADS; i++)
        ASSERT_EQ(thrd_success, thrd_create(&th[i], lex_worker, &jobs[i]));
    for (int i = 0; i < LEX_THREADS; i++) {
        int rc = -1;
        ASSERT_EQ(thrd_success, thrd_join(th[i], &rc));
        ASSERT_EQ(0, jobs[i].status);
    }
    brd_lex_vm_debug_reset_cache();
}

UTEST(DocAllocFailure, NewReturnsNull)
{
    FloPool *pool = flo_pool_create(1, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);

    flo_debug_fail_at(pool, 1);
    ASSERT_TRUE(brd_doc_new(pool) == NULL);
    flo_debug_fail_at(pool, 0);

    flo_self_test(pool, false);
    size_t live = 1, bytes = 1;
    flo_live_state(pool, &live, &bytes);
    ASSERT_EQ(0u, live);
    ASSERT_EQ(0u, bytes);
    flo_pool_destroy(pool);
}

UTEST(DocAllocFailure, FromFileReturnsNull)
{
    FloPool *pool = flo_pool_create(1, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);

    uint8_t *raw = (uint8_t *)malloc(4);
    ASSERT_TRUE(raw != NULL);
    memcpy(raw, "abc\n", 4);
    BrdFile *file = brd_file_from_mem(raw, 4);
    ASSERT_TRUE(file != NULL);

    flo_debug_fail_at(pool, 1);
    ASSERT_TRUE(brd_doc_from_file(file, pool) == NULL);
    flo_debug_fail_at(pool, 0);

    flo_self_test(pool, false);
    size_t live = 1, bytes = 1;
    flo_live_state(pool, &live, &bytes);
    ASSERT_EQ(0u, live);
    ASSERT_EQ(0u, bytes);

    brd_file_close(file);
    flo_pool_destroy(pool);
}

UTEST(DocPoolPressure, TrimRetryCompletesEdit)
{
    enum { LONG_LEN = 64 * 1024, INS_LEN = 128 * 1024 };
    uint8_t *text = (uint8_t *)malloc(LONG_LEN + 6);
    ASSERT_TRUE(text != NULL);
    memset(text, 'a', LONG_LEN);
    memcpy(text + LONG_LEN, "\nshort", 6);
    BrdFile *file = make_file(text, LONG_LEN + 6);
    free(text);
    ASSERT_TRUE(file != NULL);

    FloPool *pool = flo_pool_create(2, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(2, doc->line_count);
    brd_doc_debug_set_budget(doc, 64u * 1024 * 1024, 0);

    uint8_t *ins = (uint8_t *)malloc(INS_LEN);
    ASSERT_TRUE(ins != NULL);
    memset(ins, 'b', INS_LEN);
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 1, 0, ins, INS_LEN,
                                     &ei, &nr, &nc));
    free(ins);
    ASSERT_EQ(1, doc->hist.count);
    ASSERT_EQ((uint64_t)INS_LEN, doc->hist.payload_bytes);

    size_t free_now = flo_avail(pool);
    ASSERT_TRUE(free_now > 64 * 1024);
    void **ballast = flo_try_alloc(pool, free_now - 32 * 1024, 0);
    ASSERT_TRUE(ballast != NULL);
    ASSERT_TRUE(flo_avail(pool) < 64 * 1024);

    /* Activating the clean 64 KiB line cannot fit; the retry trims the
     * 128 KiB history payload first and repeats the activation. */
    uint64_t mark = brd_oom_mark();
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, LONG_LEN,
                                     (const uint8_t *)"X", 1,
                                     &ei, &nr, &nc));
    ASSERT_EQ(BRD_OOM_KIND_NONE, brd_oom_unrecovered_since(mark));
    ASSERT_EQ(1, doc->hist.count);
    ASSERT_EQ((uint64_t)1, doc->hist.payload_bytes);
    ASSERT_TRUE(doc->hist.trimmed_groups >= 1);
    ASSERT_EQ((uint32_t)LONG_LEN + 1, brd_doc_line_len(doc, 0));
    BrdLineBytes lb = brd_doc_line_bytes(doc, 1);
    ASSERT_EQ((uint32_t)INS_LEN + 5, lb.len);
    ASSERT_TRUE(lb.ptr[0] == 'b' && lb.ptr[INS_LEN - 1] == 'b');
    ASSERT_TRUE(lb.ptr[INS_LEN] == 's');

    ASSERT_TRUE(undo_one_action(doc));
    ASSERT_EQ((uint32_t)LONG_LEN, brd_doc_line_len(doc, 0));
    ASSERT_EQ(0, doc->hist.pos);

    flo_free(pool, *ballast);
    brd_doc_close(doc);
    brd_file_close(file);
    size_t live = 1, bytes = 1;
    flo_live_state(pool, &live, &bytes);
    ASSERT_EQ(0u, live);
    ASSERT_EQ(0u, bytes);
    flo_pool_destroy(pool);
}

UTEST(BrdOomJournal, DocReportsAreClassified)
{
    FloPool *pool = flo_pool_create(1, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    FreshDoc fd = fresh_doc(pool, "abc\n");
    ASSERT_TRUE(fd.doc != NULL);
    BrdDoc *doc = fd.doc;
    brd_doc_debug_set_budget(doc, brd_doc_text_bytes(doc), 0);

    uint8_t *big = (uint8_t *)malloc(4096);
    ASSERT_TRUE(big != NULL);
    memset(big, 'a', 4096);
    uint64_t mark = brd_oom_mark();
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_FALSE(brd_doc_insert_bytes(doc, 0, 0, big, 4096,
                                      &ei, &nr, &nc));
    ASSERT_EQ(BRD_OOM_KIND_DOC_LIMIT, brd_oom_unrecovered_since(mark));
    free(big);

    brd_doc_debug_set_budget(doc, 64u * 1024 * 1024,
                             (uint64_t)flo_avail(pool));
    mark = brd_oom_mark();
    ASSERT_FALSE(brd_doc_insert_bytes(doc, 0, 0,
                                      (const uint8_t *)"X", 1,
                                      &ei, &nr, &nc));
    ASSERT_EQ(BRD_OOM_KIND_MEMORY, brd_oom_unrecovered_since(mark));

    fresh_doc_close(&fd);
    flo_pool_destroy(pool);
}

UTEST(BrdOomJournal, NoopEditLeavesJournalClean)
{
    FloPool *pool = flo_pool_create(1, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    FreshDoc fd = fresh_doc(pool, "abc\n");
    ASSERT_TRUE(fd.doc != NULL);
    uint64_t mark = brd_oom_mark();
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_FALSE(brd_doc_backspace(fd.doc, 0, 0, 1, &ei, &nr, &nc));
    ASSERT_EQ(BRD_OOM_KIND_NONE, brd_oom_unrecovered_since(mark));
    fresh_doc_close(&fd);
    flo_pool_destroy(pool);
}


/* Perf sample (label perf): a new undo entry at the history cap must not
 * cost more than the same edit on a shallow history. Chunked storage
 * keeps the trim O(1); a monolithic array would memmove the whole
 * history here. */
UTEST(DocPerf, HistoryCapEditCost)
{
    FloPool *pool = flo_pool_create(16, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = brd_doc_new(pool);
    ASSERT_TRUE(doc != NULL);
    uint64_t cap = 2u * 1024u * 1024u;
    brd_doc_debug_set_history_cap(doc, cap);
    int budget = hist_budget_for(cap);
    ASSERT_TRUE(budget > 0);

    enum { N = 5000 };
    ASSERT_TRUE(N < budget);
    BrdEditInfo ei;
    int nr = 0, nc = 0;

    double t0 = test_now_ms();
    for (int i = 0; i < N; i++) {
        brd_doc_begin_group(doc);
        ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0,
                                         (const uint8_t *)"a", 1,
                                         &ei, &nr, &nc));
        brd_doc_end_group(doc);
    }
    double shallow = (test_now_ms() - t0) / N;

    for (int i = N; i < budget; i++) {
        brd_doc_begin_group(doc);
        ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0,
                                         (const uint8_t *)"a", 1,
                                         &ei, &nr, &nc));
        brd_doc_end_group(doc);
    }
    ASSERT_EQ(budget, brd_doc_history_pos(doc));

    t0 = test_now_ms();
    for (int i = 0; i < N; i++) {
        brd_doc_begin_group(doc);
        ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0,
                                         (const uint8_t *)"a", 1,
                                         &ei, &nr, &nc));
        brd_doc_end_group(doc);
    }
    double deep = (test_now_ms() - t0) / N;

    printf("history cap edit: shallow %.4f ms, at cap %.4f ms\n",
           shallow, deep);
    TIMING_ASSERT(deep < 3.0 * shallow + 0.5);
    brd_doc_close(doc);
    flo_pool_destroy(pool);
}

UTEST_MAIN()
