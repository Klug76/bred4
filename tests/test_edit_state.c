#include "utest.h"
#include <stdlib.h>
#include <string.h>

#include "core/brd_alloc.h"
#include "core/brd_codepages.h"
#include "core/brd_edit_state.h"
#include "core/brd_file.h"
#include "core/brd_grid.h"
#include "core/brd_save.h"
#include "core/brd_wrap.h"
#include "core/diag/brd_diag.h"
#include "core/diag/brd_schema.h"
#include "core/flo_pool.h"
#include "core/lex/brd_lex.h"
#include "test_vmem.h"

/* Headless driving of the portable editing state machine: the same
 * fixture shape as test_brd_view.c (pool + brd_file_from_mem +
 * brd_doc_from_file), the case vocabulary of the Win32 matrix
 * (test_edit_matrix_win32.c k_move) plus the goal/vspace/wrap gaps the
 * matrix does not cover. No window, no renderer. utest macros cannot
 * run inside helper functions, so helpers count into es_fail (the
 * test_edit_matrix_win32.c pattern). */

#define D3 "abc\r\ndef\r\nghi"

typedef struct {
    FloPool *pool;
    BrdFile *file;
    BrdDoc *doc;
    BrdEditState st;
    int carets;
    uint64_t now;          /* virtual clock for seal tests */
    int notes;             /* on_doc_note count */
    int chain_len;         /* steps of the last note */
    BrdEditInfo last_step; /* first step of the last note */
    bool last_step_valid;
    BrdEditState *foreign; /* sibling pane to apply notes to */
    /* fake clipboard */
    bool clip_on;
    bool clip_column;
    bool clip_fail;        /* the backend refuses to pack */
    uint32_t clip_len;
    uint8_t *clip;
} EsEnv;

static int es_fail;

#define ES_EXPECT(cond) do { if (!(cond)) es_fail++; } while (0)

static const BrdEditViewport *vp_std(void);
static void es_install_block(EsEnv *e, int ar, int acell, int cr, int ccell);

static void es_on_caret(void *ud)
{
    ((EsEnv *)ud)->carets++;
}

static void es_on_note(void *ud, const BrdEditNote *note)
{
    EsEnv *e = (EsEnv *)ud;
    e->notes++;
    int n = 0;
    for (const BrdEditInfo *s = note->steps; s; s = s->next) n++;
    e->chain_len = n;
    e->last_step_valid = note->steps != NULL;
    if (note->steps) e->last_step = *note->steps;
    if (e->foreign)
        brd_edit_apply_foreign(e->foreign, note, vp_std());
}

static bool es_clip_get(void *ud, uint8_t **out_bytes, uint32_t *out_len,
                        bool *out_column)
{
    EsEnv *e = (EsEnv *)ud;
    if (!e->clip_on) return false;
    *out_column = e->clip_column;
    *out_len = e->clip_len;
    *out_bytes = NULL;
    if (e->clip_len) {
        *out_bytes = (uint8_t *)malloc(e->clip_len);
        if (!*out_bytes) return false;
        memcpy(*out_bytes, e->clip, e->clip_len);
    }
    return true;
}

static bool es_clip_set(void *ud, const uint8_t *bytes, uint32_t len,
                        bool column)
{
    EsEnv *e = (EsEnv *)ud;
    if (e->clip_fail) return false;
    free(e->clip);
    e->clip = NULL;
    e->clip_len = 0;
    e->clip_on = true;
    e->clip_column = column;
    if (len) {
        e->clip = (uint8_t *)malloc(len);
        if (e->clip) {
            memcpy(e->clip, bytes, len);
            e->clip_len = len;
        }
    }
    return true;
}

static bool es_open(EsEnv *e, const char *text)
{
    size_t n = strlen(text);
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    if (!buf) return false;
    memcpy(buf, text, n);
    buf[n] = 0;
    buf[n + 1] = 0;
    memset(e, 0, sizeof *e);
    e->pool = flo_pool_create(8, test_vmem_ops());
    if (!e->pool) { free(buf); return false; }
    e->file = brd_file_from_mem(buf, (uint32_t)n);
    if (!e->file) { flo_pool_destroy(e->pool); free(buf); return false; }
    e->doc = brd_doc_from_file(e->file, e->pool);
    if (!e->doc) return false;
    brd_cells_recompute_max(e->doc);
    BrdEditEnv env = { .ud = e, .on_caret = es_on_caret,
                       .on_doc_note = es_on_note,
                       .clip_get = es_clip_get, .clip_set = es_clip_set };
    brd_edit_state_init(&e->st, e->doc, &env);
    return true;
}

static void es_close(EsEnv *e)
{
    brd_edit_state_close(&e->st);
    free(e->clip);
    if (e->doc) brd_doc_close(e->doc);
    if (e->file) brd_file_close(e->file);
    if (e->pool) flo_pool_destroy(e->pool);
}

static const BrdEditViewport *vp_std(void)
{
    static const BrdEditViewport vp = { 3, 10 };
    return &vp;
}

static void es_wrap(EsEnv *e, uint32_t width)
{
    BrdWrap *w = brd_edit_wrap(&e->st);
    ES_EXPECT(w != NULL);
    ES_EXPECT(brd_wrap_reset(w, e->doc->line_count));
    ES_EXPECT(brd_wrap_set_width(w, e->doc->line_count, width));
    e->st.view.wrap = true;
    for (int i = 0; i < e->doc->line_count; i++)
        ES_EXPECT(brd_wrap_ensure_line(w, e->doc, i));
}

/* anchor (ar,ac) + caret (cr,cc), no active selection */
static void es_install(EsEnv *e, int ar, int ac, int cr, int cc)
{
    e->st.anchor_row = ar;
    e->st.anchor_col = ac;
    brd_edit_set_caret(&e->st, cr, cc, true);
}

/* the same with an ACTIVE stream selection (matrix SEL semantics) */
static void es_install_sel(EsEnv *e, int ar, int ac, int cr, int cc)
{
    es_install(e, ar, ac, cr, cc);
    brd_view_set_stream(&e->st.view, ar, ac, cr, cc);
}

static void es_move(EsEnv *e, BrdEditMove cmd, bool extend)
{
    ES_EXPECT(brd_edit_move(&e->st, cmd, extend, 0, vp_std()));
}

static void es_expect_caret(EsEnv *e, int row, int col)
{
    ES_EXPECT(e->st.view.caret_row == row);
    ES_EXPECT(e->st.view.caret_col == col);
}

static void es_expect_sel(EsEnv *e, int r0, int c0, int r1, int c1)
{
    ES_EXPECT(e->st.view.has_selection);
    ES_EXPECT(e->st.view.sel_row0 == r0);
    ES_EXPECT(e->st.view.sel_col0 == c0);
    ES_EXPECT(e->st.view.sel_row1 == r1);
    ES_EXPECT(e->st.view.sel_col1 == c1);
}

static void es_expect_caret_cell(EsEnv *e, int cell, int voff)
{
    ES_EXPECT(e->st.view.caret_cell == cell);
    ES_EXPECT(e->st.view.caret_voff == voff);
}

/* ── 1. collapse semantics (matrix k_move) ──────────────────────────── */

UTEST(EditState, CollapseLTRLeft)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdef"));
    es_install_sel(&e, 0, 1, 0, 3);
    es_move(&e, BRD_EDIT_MOVE_CHAR_LEFT, false);
    es_expect_caret(&e, 0, 1);
    ES_EXPECT(!e.st.view.has_selection);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CollapseLTRRight)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdef"));
    es_install_sel(&e, 0, 1, 0, 3);
    es_move(&e, BRD_EDIT_MOVE_CHAR_RIGHT, false);
    es_expect_caret(&e, 0, 3);
    ES_EXPECT(!e.st.view.has_selection);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CollapseRTLLeft)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdef"));
    es_install_sel(&e, 0, 3, 0, 1);
    es_move(&e, BRD_EDIT_MOVE_CHAR_LEFT, false);
    es_expect_caret(&e, 0, 1);
    ES_EXPECT(!e.st.view.has_selection);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CollapseRTLRight)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdef"));
    es_install_sel(&e, 0, 3, 0, 1);
    es_move(&e, BRD_EDIT_MOVE_CHAR_RIGHT, false);
    es_expect_caret(&e, 0, 3);
    ES_EXPECT(!e.st.view.has_selection);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 2. extend semantics ────────────────────────────────────────────── */

UTEST(EditState, ExtendRightAnchors)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install(&e, 0, 0, 0, 2);
    es_move(&e, BRD_EDIT_MOVE_CHAR_RIGHT, true);
    es_expect_caret(&e, 0, 3);
    es_expect_sel(&e, 0, 2, 0, 3);
    ES_EXPECT(e.st.anchor_row == 0 && e.st.anchor_col == 2);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, ExtendLeftCrossesEolBackward)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install(&e, 0, 0, 1, 0);
    es_move(&e, BRD_EDIT_MOVE_CHAR_LEFT, true);
    es_expect_caret(&e, 0, 3);
    es_expect_sel(&e, 0, 3, 1, 0);
    ES_EXPECT(e.st.anchor_row == 1 && e.st.anchor_col == 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, ExtendAtDocStartStays)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install(&e, 0, 0, 0, 0);
    es_move(&e, BRD_EDIT_MOVE_CHAR_LEFT, true);
    es_expect_caret(&e, 0, 0);
    ES_EXPECT(!e.st.view.has_selection);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, ExtendWordLeft)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc def"));
    es_install(&e, 0, 0, 0, 4);
    es_move(&e, BRD_EDIT_MOVE_WORD_LEFT, true);
    es_expect_caret(&e, 0, 3);
    es_expect_sel(&e, 0, 3, 0, 4);
    ES_EXPECT(e.st.anchor_row == 0 && e.st.anchor_col == 4);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, ExtendLineDown)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install(&e, 0, 0, 0, 1);
    es_move(&e, BRD_EDIT_MOVE_LINE_DOWN, true);
    es_expect_caret(&e, 1, 1);
    es_expect_sel(&e, 0, 1, 1, 1);
    ES_EXPECT(e.st.anchor_row == 0 && e.st.anchor_col == 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 3. word steps over EOL ─────────────────────────────────────────── */

UTEST(EditState, WordRightCrossesEol)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\ndef"));
    es_install(&e, 0, 0, 0, 3);
    es_move(&e, BRD_EDIT_MOVE_WORD_RIGHT, false);
    es_expect_caret(&e, 1, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WordLeftCrossesEol)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\ndef"));
    es_install(&e, 0, 0, 1, 0);
    es_move(&e, BRD_EDIT_MOVE_WORD_LEFT, false);
    es_expect_caret(&e, 0, 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WordRightInLine)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc def"));
    es_install(&e, 0, 0, 0, 0);
    es_move(&e, BRD_EDIT_MOVE_WORD_RIGHT, false);
    es_expect_caret(&e, 0, 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 4. vertical + sticky goal column ───────────────────────────────── */

UTEST(EditState, DownClampsShortLine)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdef\r\nx"));
    es_install(&e, 0, 0, 0, 4);
    es_move(&e, BRD_EDIT_MOVE_LINE_DOWN, false);
    es_expect_caret(&e, 1, 1);
    ES_EXPECT(brd_edit_goal(&e.st) == 4);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, StickyGoalRoundTrip)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdef\r\nxy\r\nabcdef"));
    es_install(&e, 0, 0, 0, 4);
    es_move(&e, BRD_EDIT_MOVE_LINE_DOWN, false);
    es_expect_caret(&e, 1, 2);
    es_move(&e, BRD_EDIT_MOVE_LINE_DOWN, false);
    es_expect_caret(&e, 2, 4);
    es_move(&e, BRD_EDIT_MOVE_LINE_UP, false);
    es_expect_caret(&e, 1, 2);
    es_move(&e, BRD_EDIT_MOVE_LINE_UP, false);
    es_expect_caret(&e, 0, 4);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, UpClampsAtFirstLine)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install(&e, 0, 0, 0, 1);
    es_move(&e, BRD_EDIT_MOVE_LINE_UP, false);
    es_expect_caret(&e, 0, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DownClampsAtLastLine)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install(&e, 0, 0, 2, 1);
    es_move(&e, BRD_EDIT_MOVE_LINE_DOWN, false);
    es_expect_caret(&e, 2, 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, GoalIsCellsNotBytes)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "\xE4\xBD\xA0" "a\r\nbc"));
    es_install(&e, 0, 0, 0, 3);
    ES_EXPECT(brd_edit_goal(&e.st) == 2);
    es_move(&e, BRD_EDIT_MOVE_LINE_DOWN, false);
    es_expect_caret(&e, 1, 2);
    es_move(&e, BRD_EDIT_MOVE_LINE_UP, false);
    es_expect_caret(&e, 0, 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 5. page / screen ───────────────────────────────────────────────── */

#define ES_10_LINES "l0\nl1\nl2\nl3\nl4\nl5\nl6\nl7\nl8\nl9"

UTEST(EditState, PageDownPageUp)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ES_10_LINES));
    es_install(&e, 0, 0, 1, 1);
    es_move(&e, BRD_EDIT_MOVE_PAGE_DOWN, false);
    es_expect_caret(&e, 4, 1);
    es_move(&e, BRD_EDIT_MOVE_PAGE_DOWN, false);
    es_expect_caret(&e, 7, 1);
    es_move(&e, BRD_EDIT_MOVE_PAGE_DOWN, false);
    es_expect_caret(&e, 9, 1);
    es_move(&e, BRD_EDIT_MOVE_PAGE_UP, false);
    es_expect_caret(&e, 6, 1);
    es_move(&e, BRD_EDIT_MOVE_PAGE_UP, false);
    es_expect_caret(&e, 3, 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, ScreenTopBottom)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ES_10_LINES));
    es_install(&e, 0, 0, 1, 1);
    es_move(&e, BRD_EDIT_MOVE_SCREEN_TOP, false);
    es_expect_caret(&e, 0, 1);
    es_move(&e, BRD_EDIT_MOVE_SCREEN_BOTTOM, false);
    es_expect_caret(&e, 2, 1);
    e.st.view.v_scroll = 5;
    es_move(&e, BRD_EDIT_MOVE_SCREEN_TOP, false);
    es_expect_caret(&e, 5, 1);
    es_move(&e, BRD_EDIT_MOVE_SCREEN_BOTTOM, false);
    es_expect_caret(&e, 7, 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 6. document endpoints ──────────────────────────────────────────── */

UTEST(EditState, DocStartEnd)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install(&e, 0, 0, 2, 1);
    es_move(&e, BRD_EDIT_MOVE_DOC_START, false);
    es_expect_caret(&e, 0, 0);
    es_move(&e, BRD_EDIT_MOVE_DOC_END, false);
    es_expect_caret(&e, 2, 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 7. horizontal crossing over EOL (no wrap) ──────────────────────── */

UTEST(EditState, CharRightCrossesEol)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\ndef"));
    es_install(&e, 0, 0, 0, 3);
    es_move(&e, BRD_EDIT_MOVE_CHAR_RIGHT, false);
    es_expect_caret(&e, 1, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CharLeftCrossesEol)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\ndef"));
    es_install(&e, 0, 0, 1, 0);
    es_move(&e, BRD_EDIT_MOVE_CHAR_LEFT, false);
    es_expect_caret(&e, 0, 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 8. virtual space ───────────────────────────────────────────────── */

UTEST(EditState, VspaceRightWalksPastEol)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    e.st.view.vspace = true;
    es_install(&e, 0, 0, 0, 3);
    es_move(&e, BRD_EDIT_MOVE_CHAR_RIGHT, false);
    es_expect_caret(&e, 0, 3);
    es_expect_caret_cell(&e, 4, 1);
    es_move(&e, BRD_EDIT_MOVE_CHAR_RIGHT, false);
    es_expect_caret_cell(&e, 5, 2);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, VspaceLeftWalksBack)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    e.st.view.vspace = true;
    es_install(&e, 0, 0, 0, 3);
    for (int i = 0; i < 6; i++)
        es_move(&e, BRD_EDIT_MOVE_CHAR_RIGHT, false);
    for (int i = 0; i < 10; i++)
        es_move(&e, BRD_EDIT_MOVE_CHAR_LEFT, false);
    es_expect_caret(&e, 0, 0);
    es_expect_caret_cell(&e, -1, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, VspaceVerticalKeepsGoalCell)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdef\r\nx"));
    e.st.view.vspace = true;
    brd_edit_set_caret_cell(&e.st, 0, 8, -1, true);
    es_expect_caret(&e, 0, 6);
    es_expect_caret_cell(&e, 8, 2);
    ES_EXPECT(brd_edit_goal(&e.st) == 8);
    es_move(&e, BRD_EDIT_MOVE_LINE_DOWN, false);
    es_expect_caret(&e, 1, 1);
    es_expect_caret_cell(&e, 8, 7);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, EndClearsVirtual)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdef"));
    e.st.view.vspace = true;
    brd_edit_set_caret_cell(&e.st, 0, 8, -1, true);
    es_move(&e, BRD_EDIT_MOVE_LINE_END, false);
    es_expect_caret(&e, 0, 6);
    es_expect_caret_cell(&e, -1, 0);
    ES_EXPECT(brd_edit_goal(&e.st) == 6);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, SetCaretCellWithByteCol)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    e.st.view.vspace = true;
    brd_edit_set_caret_cell(&e.st, 0, 2, 2, true);
    es_expect_caret(&e, 0, 2);
    es_expect_caret_cell(&e, 2, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 9. mega line: bounded behaviour ────────────────────────────────── */

static char *es_mega_text(uint32_t n)
{
    char *text = (char *)malloc(n + 4);
    if (!text) return NULL;
    memset(text, 'a', n);
    text[n] = '\n';
    text[n + 1] = 'b';
    text[n + 2] = 'c';
    text[n + 3] = 0;
    return text;
}

UTEST(EditState, MegaVerticalKeepsColumn)
{
    es_fail = 0;
    EsEnv e;
    char *text = es_mega_text(300000);
    ASSERT_TRUE(text != NULL);
    ASSERT_TRUE(es_open(&e, text));
    free(text);
    es_install(&e, 0, 0, 0, 100);
    es_move(&e, BRD_EDIT_MOVE_LINE_DOWN, false);
    es_expect_caret(&e, 1, 2);
    es_move(&e, BRD_EDIT_MOVE_LINE_UP, false);
    es_expect_caret(&e, 0, 100);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, MegaSetCaretCellRefuses)
{
    es_fail = 0;
    EsEnv e;
    char *text = es_mega_text(300000);
    ASSERT_TRUE(text != NULL);
    ASSERT_TRUE(es_open(&e, text));
    free(text);
    /* open publishes the exact cells (recompute_max): a tab at the line
     * end cannot be cheaply re-derived ("tab at/after the edit byte"),
     * so the count goes genuinely unknown */
    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(e.doc, 0, 300000, (const uint8_t *)"\t",
                                     1, &ei, &nr, &nc));
    ASSERT_TRUE((brd_doc_line(e.doc, 0)->flags & BRD_LF_CELLS_STALE) != 0);
    es_install(&e, 0, 0, 0, 100);
    /* unknown ≠ past EOL: a far cell without a hint refuses and leaves
     * the caret where it was */
    ES_EXPECT(!brd_edit_set_caret_cell(&e.st, 0, 5000000, -1, true));
    es_expect_caret(&e, 0, 100);
    /* a known byte column still places, including the line end */
    ES_EXPECT(brd_edit_set_caret_cell(&e.st, 0, 5000000, 12345, true));
    es_expect_caret(&e, 0, 12345);
    ES_EXPECT(brd_edit_set_caret_cell(&e.st, 0, 5000000, 300001, true));
    es_expect_caret(&e, 0, 300001);
    /* cell 0 resolves without the count */
    ES_EXPECT(brd_edit_set_caret_cell(&e.st, 0, 0, -1, true));
    es_expect_caret(&e, 0, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 10. wrap: affinity, screen-column goal, row slices ─────────────── */

UTEST(EditState, WrapAffinityCrossing)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdefghij klmnop"));
    es_wrap(&e, 10);
    es_install(&e, 0, 0, 0, 0);
    es_move(&e, BRD_EDIT_MOVE_LINE_END, false);
    es_expect_caret(&e, 0, 10);
    ES_EXPECT(e.st.view.caret_affinity == BRD_WRAP_AFFINITY_END);
    es_move(&e, BRD_EDIT_MOVE_CHAR_RIGHT, false);
    es_expect_caret(&e, 0, 10);
    ES_EXPECT(e.st.view.caret_affinity == BRD_WRAP_AFFINITY_START);
    es_move(&e, BRD_EDIT_MOVE_CHAR_RIGHT, false);
    es_expect_caret(&e, 0, 11);
    es_move(&e, BRD_EDIT_MOVE_CHAR_LEFT, false);
    es_expect_caret(&e, 0, 10);
    es_move(&e, BRD_EDIT_MOVE_CHAR_LEFT, false);
    es_expect_caret(&e, 0, 10);
    ES_EXPECT(e.st.view.caret_affinity == BRD_WRAP_AFFINITY_END);
    es_move(&e, BRD_EDIT_MOVE_CHAR_LEFT, false);
    es_expect_caret(&e, 0, 9);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WrapVerticalScreenGoal)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "alpha beta gamma\r\ndelta"));
    es_wrap(&e, 8);
    es_install(&e, 0, 0, 0, 3);
    ES_EXPECT(brd_edit_goal(&e.st) == 3);
    /* break candidates trail the space when it fits: rows of line 0
     * are [0,6) "alpha ", [6,11) "beta ", [11,16) "gamma" */
    es_move(&e, BRD_EDIT_MOVE_LINE_DOWN, false);
    es_expect_caret(&e, 0, 9);
    es_move(&e, BRD_EDIT_MOVE_LINE_DOWN, false);
    es_expect_caret(&e, 0, 14);
    es_move(&e, BRD_EDIT_MOVE_LINE_DOWN, false);
    es_expect_caret(&e, 1, 3);
    es_move(&e, BRD_EDIT_MOVE_LINE_UP, false);
    es_expect_caret(&e, 0, 14);
    es_move(&e, BRD_EDIT_MOVE_LINE_UP, false);
    es_expect_caret(&e, 0, 9);
    es_move(&e, BRD_EDIT_MOVE_LINE_UP, false);
    es_expect_caret(&e, 0, 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WrapHomeEndRowSlice)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "alpha beta gamma\r\ndelta"));
    es_wrap(&e, 8);
    es_install(&e, 0, 0, 0, 3);
    es_move(&e, BRD_EDIT_MOVE_LINE_DOWN, false);
    es_move(&e, BRD_EDIT_MOVE_LINE_END, false);
    es_expect_caret(&e, 0, 11);
    ES_EXPECT(e.st.view.caret_affinity == BRD_WRAP_AFFINITY_END);
    es_move(&e, BRD_EDIT_MOVE_LINE_START, false);
    es_expect_caret(&e, 0, 6);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WrapSetCaretCellResolvesRow)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "alpha beta gamma\r\ndelta"));
    es_wrap(&e, 8);
    brd_edit_set_caret_cell(&e.st, 0, 12, -1, true);
    es_expect_caret(&e, 0, 12);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WrapRevealFollowsVisualRows)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "alpha beta gamma\r\ndelta"));
    es_wrap(&e, 8);
    es_install(&e, 0, 0, 1, 3);
    const BrdEditViewport vp = { 2, 10 };
    brd_edit_finish_caret(&e.st, &vp, 0);
    ES_EXPECT(e.st.view.v_scroll == 2);
    es_install(&e, 0, 0, 0, 3);
    brd_edit_finish_caret(&e.st, &vp, 0);
    ES_EXPECT(e.st.view.v_scroll == 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 11. select all / clear selection ───────────────────────────────── */

UTEST(EditState, SelectAllEmpty)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ""));
    es_move(&e, BRD_EDIT_MOVE_SELECT_ALL, false);
    es_expect_caret(&e, 0, 0);
    ES_EXPECT(!e.st.view.has_selection);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, SelectAllSingle)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    es_move(&e, BRD_EDIT_MOVE_SELECT_ALL, false);
    es_expect_sel(&e, 0, 0, 0, 3);
    es_expect_caret(&e, 0, 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, SelectAllTrailingEol)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\n"));
    es_move(&e, BRD_EDIT_MOVE_SELECT_ALL, false);
    es_expect_sel(&e, 0, 0, 1, 0);
    es_expect_caret(&e, 1, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, ClearSelectionKeepsCaret)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    es_install(&e, 0, 0, 0, 0);
    es_move(&e, BRD_EDIT_MOVE_CHAR_RIGHT, true);
    ES_EXPECT(e.st.view.has_selection);
    int fired = e.carets;
    ASSERT_TRUE(brd_edit_move(&e.st, BRD_EDIT_MOVE_CLEAR_SELECTION,
                              false, 0, vp_std()));
    ES_EXPECT(!e.st.view.has_selection);
    es_expect_caret(&e, 0, 1);
    ES_EXPECT(e.carets == fired + 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 12. invariant sweep ────────────────────────────────────────────── */

static void es_check_invariants(EsEnv *e)
{
    BrdView *v = &e->st.view;
    BrdDoc *doc = v->doc;
    ES_EXPECT(v->caret_row >= 0);
    ES_EXPECT(v->caret_row < doc->line_count);
    int len = (int)brd_doc_line_len(doc, v->caret_row);
    ES_EXPECT(v->caret_col >= 0);
    ES_EXPECT(v->caret_col <= len);
    /* virtual caret only past EOL (matrix check_invariants rule) */
    if (v->caret_cell >= 0 && v->caret_voff > 0)
        ES_EXPECT(v->caret_col == len);
    if (v->has_selection) {
        ES_EXPECT(v->sel_row0 >= 0);
        ES_EXPECT(v->sel_row0 < doc->line_count);
        ES_EXPECT(v->sel_row1 >= 0);
        ES_EXPECT(v->sel_row1 < doc->line_count);
        ES_EXPECT(v->sel_row0 <= v->sel_row1);
        ES_EXPECT(v->sel_col0 >= 0);
        ES_EXPECT(v->sel_col0 <=
                  (int)brd_doc_line_len(doc, v->sel_row0));
        ES_EXPECT(v->sel_col1 >= 0);
        ES_EXPECT(v->sel_col1 <=
                  (int)brd_doc_line_len(doc, v->sel_row1));
        if (v->sel_mode == BRD_SEL_STREAM)
            ES_EXPECT(v->sel_row0 < v->sel_row1
                      || v->sel_col0 < v->sel_col1);
    }
    ES_EXPECT(e->st.anchor_row >= 0);
    ES_EXPECT(e->st.anchor_row < doc->line_count);
    size_t n = 0;
    BrdSaveOpts opts = { .encoding = BRD_ENC_UTF8,
                         .eol_override = BRD_EOL_NONE, .bom = false };
    uint8_t *p = brd_doc_serialize(doc, &opts, &n, NULL);
    ES_EXPECT(p != NULL);
    free(p);
}

UTEST(EditState, MovementInvariantSweep)
{
    es_fail = 0;
    static const char *docs[] = {
        "",
        "abc",
        "abc\r\n",
        "abc\r\ndef",
        "abc\r\ndef\r\nghi",
        "abc\r\ndef\r\nghi\r\n",
        "a\nb\nc",
        "a\rb\rc",
        "a\r\nb\nc\rd",
        "a\r\n\r\nb",
        "\xE4\xBD\xA0\xE5\xA5\xBD\n\xE4\xB8\x96\xE7\x95\x8C",
        "\txy\r\n  z",
    };
    static const BrdEditMove cmds[] = {
        BRD_EDIT_MOVE_CHAR_LEFT, BRD_EDIT_MOVE_CHAR_RIGHT,
        BRD_EDIT_MOVE_WORD_LEFT, BRD_EDIT_MOVE_WORD_RIGHT,
        BRD_EDIT_MOVE_LINE_UP, BRD_EDIT_MOVE_LINE_DOWN,
        BRD_EDIT_MOVE_PAGE_UP, BRD_EDIT_MOVE_PAGE_DOWN,
        BRD_EDIT_MOVE_LINE_START, BRD_EDIT_MOVE_LINE_END,
        BRD_EDIT_MOVE_DOC_START, BRD_EDIT_MOVE_DOC_END,
        BRD_EDIT_MOVE_SCREEN_TOP, BRD_EDIT_MOVE_SCREEN_BOTTOM,
        BRD_EDIT_MOVE_SELECT_ALL, BRD_EDIT_MOVE_CLEAR_SELECTION,
    };
    for (size_t d = 0; d < sizeof(docs) / sizeof(docs[0]); d++) {
        EsEnv e;
        ASSERT_TRUE(es_open(&e, docs[d]));
        for (int vspace = 0; vspace < 2; vspace++) {
            e.st.view.vspace = vspace != 0;
            for (int pos = 0; pos < 3; pos++) {
                int row = pos == 0 ? 0
                        : pos == 1 ? e.doc->line_count / 2
                        : e.doc->line_count - 1;
                int len = (int)brd_doc_line_len(e.doc, row);
                int col = pos == 2 ? len : len / 2;
                es_install(&e, 0, 0, row, col);
                for (size_t c = 0;
                     c < sizeof(cmds) / sizeof(cmds[0]); c++) {
                    for (int ext = 0; ext < 2; ext++) {
                        ASSERT_TRUE(brd_edit_move(&e.st, cmds[c],
                                                  ext != 0, 0, vp_std()));
                        es_check_invariants(&e);
                        es_install(&e, 0, 0, row, col);
                    }
                }
            }
        }
        ASSERT_EQ(0, es_fail);
        es_close(&e);
    }
}

/* ── 13. reveal ─────────────────────────────────────────────────────── */

UTEST(EditState, RevealRightEdgeSettlesShort)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "0123456789abcdefghij"));
    es_install(&e, 0, 0, 0, 0);
    brd_edit_finish_caret(&e.st, vp_std(), 0);
    ES_EXPECT(e.st.view.h_scroll == 0);
    brd_edit_set_caret(&e.st, 0, 12, true);
    brd_edit_finish_caret(&e.st, vp_std(), 0);
    ES_EXPECT(e.st.view.h_scroll == 4);
    brd_edit_set_caret(&e.st, 0, 2, true);
    brd_edit_finish_caret(&e.st, vp_std(), 0);
    ES_EXPECT(e.st.view.h_scroll == 2);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, RevealVerticalRows)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ES_10_LINES));
    es_install(&e, 0, 0, 0, 0);
    brd_edit_finish_caret(&e.st, vp_std(), 0);
    ES_EXPECT(e.st.view.v_scroll == 0);
    brd_edit_set_caret(&e.st, 5, 1, true);
    brd_edit_finish_caret(&e.st, vp_std(), 0);
    ES_EXPECT(e.st.view.v_scroll == 3);
    brd_edit_set_caret(&e.st, 0, 0, true);
    brd_edit_finish_caret(&e.st, vp_std(), 0);
    ES_EXPECT(e.st.view.v_scroll == 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, NotifyFiresOnFinishCaret)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    es_install(&e, 0, 0, 0, 0);
    ES_EXPECT(e.carets == 0);
    es_move(&e, BRD_EDIT_MOVE_CHAR_RIGHT, false);
    ES_EXPECT(e.carets == 1);
    es_move(&e, BRD_EDIT_MOVE_LINE_END, false);
    ES_EXPECT(e.carets == 2);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 14. typing (T1.2) ──────────────────────────────────────────────── */

static void es_type(EsEnv *e, const char *text)
{
    ES_EXPECT(brd_edit_text(&e->st, (const uint8_t *)text,
                            (uint32_t)strlen(text), e->now, vp_std()));
}

static void es_cmd(EsEnv *e, BrdEditCmd cmd)
{
    ES_EXPECT(brd_edit_cmd(&e->st, cmd, e->now, vp_std()));
}

static void es_tick(EsEnv *e, uint64_t now_us)
{
    brd_edit_tick(&e->st, now_us);
}

static uint8_t *es_doc_bytes(EsEnv *e, size_t *out_n)
{
    BrdSaveOpts opts = { .encoding = BRD_ENC_UTF8,
                         .eol_override = BRD_EOL_NONE, .bom = false };
    return brd_doc_serialize(e->doc, &opts, out_n, NULL);
}

static void es_expect_doc(EsEnv *e, const char *text)
{
    size_t n = 0;
    uint8_t *p = es_doc_bytes(e, &n);
    ES_EXPECT(p != NULL);
    if (p) {
        ES_EXPECT(n == strlen(text));
        ES_EXPECT(memcmp(p, text, n) == 0);
        free(p);
    }
}

UTEST(EditState, TypeOverSelection)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_sel(&e, 0, 1, 0, 3);
    es_type(&e, "X");
    es_expect_doc(&e, "aX\r\ndef\r\nghi");
    es_expect_caret(&e, 0, 2);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, D3);
    ES_EXPECT(e.st.view.has_selection);
    es_expect_caret(&e, 0, 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, TypingCoalescesUndo)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    es_install(&e, 0, 0, 0, 3);
    es_type(&e, "d");
    es_type(&e, "e");
    es_expect_doc(&e, "abcde");
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abc");
    es_cmd(&e, BRD_EDIT_CMD_REDO);
    es_expect_doc(&e, "abcde");
    es_expect_caret(&e, 0, 5);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, SealCutsTypingRun)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    es_install(&e, 0, 0, 0, 3);
    es_type(&e, "d");
    es_tick(&e, 2 * 1000 * 1000);          /* deadline 1.5 ms → fired */
    es_type(&e, "e");
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abcd");
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abc");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, SealRearmedByTyping)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    es_install(&e, 0, 0, 0, 3);
    es_type(&e, "d");                       /* deadline 1.5M */
    es_tick(&e, 1000 * 1000);               /* 1M < 1.5M: not fired */
    es_type(&e, "e");                       /* coalesces, re-arms to 2.5M */
    es_tick(&e, 2600 * 1000);               /* fired */
    es_type(&e, "f");                       /* new entry */
    es_expect_doc(&e, "abcdef");
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abcde");
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abc");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, UndoSealsForNextTyping)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    es_install(&e, 0, 0, 0, 3);
    es_type(&e, "d");
    es_type(&e, "e");
    es_cmd(&e, BRD_EDIT_CMD_UNDO);          /* undo seals the history */
    es_type(&e, "f");
    es_expect_doc(&e, "abcf");
    ES_EXPECT(!brd_edit_cmd(&e.st, BRD_EDIT_CMD_REDO, e.now, vp_std()));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, TypingVirtualPadOneOp)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    e.st.view.vspace = true;
    brd_edit_set_caret_cell(&e.st, 0, 5, -1, true);
    es_type(&e, "X");
    es_expect_doc(&e, "abc  X");
    es_expect_caret(&e, 0, 6);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abc");
    es_expect_caret(&e, 0, 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, OverwriteTyping)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    es_install(&e, 0, 0, 0, 1);
    es_cmd(&e, BRD_EDIT_CMD_TOGGLE_OVERWRITE);
    ES_EXPECT(e.st.view.overwrite);
    es_type(&e, "X");
    es_expect_doc(&e, "aXc");
    es_expect_caret(&e, 0, 2);
    es_cmd(&e, BRD_EDIT_CMD_TOGGLE_OVERWRITE);
    ES_EXPECT(!e.st.view.overwrite);
    ES_EXPECT(!e.st.seal_armed);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, TypeInsideTabSplits)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "\tX"));
    e.st.view.vspace = true;
    brd_edit_set_caret_cell(&e.st, 0, 1, -1, true);
    es_type(&e, "a");
    es_expect_doc(&e, " a   X");
    es_expect_caret(&e, 0, 2);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "\tX");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, TabSplitInsertFailureReportsFalse)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "a\tb"));
    e.st.view.vspace = true;
    ASSERT_TRUE(brd_edit_set_caret_cell(&e.st, 0, 2, -1, true));
    int notes = e.notes;
    brd_doc_debug_set_budget(e.doc, brd_doc_text_bytes(e.doc), UINT64_MAX);

    bool ok = brd_edit_text(&e.st, (const uint8_t *)"X", 1, e.now, vp_std());
    ASSERT_FALSE(ok);
    es_expect_doc(&e, "ab");
    ASSERT_TRUE(e.notes > notes);
    ASSERT_TRUE(brd_doc_can_undo(e.doc));
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "a\tb");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, TypeInvalidUtf8ReplacesWithFffd)
{
    es_fail = 0;
    static const struct {
        const char *bytes;
        uint32_t    len;
        const char *doc;
    } k[] = {
        { "\xE4" "a",       2, "\xEF\xBF\xBD" "a" },
        { "\xC0\x80",       2, "\xEF\xBF\xBD\xEF\xBF\xBD" },
        { "\xE2\x82",       2, "\xEF\xBF\xBD\xEF\xBF\xBD" },
        { "\xED\xA0\x80",   3, "\xEF\xBF\xBD" },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        EsEnv e;
        ASSERT_TRUE(es_open(&e, ""));
        es_install(&e, 0, 0, 0, 0);
        ASSERT_TRUE(brd_edit_text(&e.st, (const uint8_t *)k[i].bytes,
                                  k[i].len, e.now, vp_std()));
        es_expect_doc(&e, k[i].doc);
        es_close(&e);
    }
    ASSERT_EQ(0, es_fail);
}

UTEST(EditState, EnterSplitsMidLine)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdef"));
    es_install(&e, 0, 0, 0, 3);
    es_type(&e, "\r\n");
    es_expect_doc(&e, "abc\r\ndef");
    es_expect_caret(&e, 1, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, EnterCopiesIndent)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "  ab\r\n\tc"));
    es_install(&e, 0, 0, 0, 4);
    es_type(&e, "\n");
    es_expect_doc(&e, "  ab\r\n  \r\n\tc");
    es_expect_caret(&e, 1, 2);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "  ab\r\n\tc");
    es_expect_caret(&e, 0, 4);             /* the merge point */
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, TabIndentsSelection)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_sel(&e, 0, 0, 1, 3);
    es_type(&e, "\t");
    es_expect_doc(&e, "\tabc\r\n\tdef\r\nghi");
    es_expect_caret(&e, 1, 4);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, D3);
    ES_EXPECT(e.st.view.has_selection);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, OutdentRow)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "    ab"));
    es_install(&e, 0, 0, 0, 2);
    es_cmd(&e, BRD_EDIT_CMD_OUTDENT);
    es_expect_doc(&e, "ab");
    es_expect_caret(&e, 0, 0);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "    ab");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, OutdentNoopNoRecord)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "ab"));
    es_cmd(&e, BRD_EDIT_CMD_OUTDENT);
    ES_EXPECT(!brd_doc_can_undo(e.doc));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 15. deletes (T1.2) ─────────────────────────────────────────────── */

UTEST(EditState, BackspaceMergesLines)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\ndef"));
    es_install(&e, 0, 0, 1, 0);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_BACK);
    es_expect_doc(&e, "abcdef");
    es_expect_caret(&e, 0, 3);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abc\r\ndef");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BackspaceClusterAtomic)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "a\xE4\xBD\xA0" "b"));
    es_install(&e, 0, 0, 0, 4);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_BACK);
    es_expect_doc(&e, "ab");
    es_expect_caret(&e, 0, 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BackspaceVirtualCaretOnly)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    e.st.view.vspace = true;
    brd_edit_set_caret_cell(&e.st, 0, 5, -1, true);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_BACK);
    es_expect_doc(&e, "abc");
    es_expect_caret(&e, 0, 3);
    ES_EXPECT(e.st.view.caret_cell == 4);
    ES_EXPECT(!brd_doc_can_undo(e.doc));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BackspaceInsideTabDeletesTab)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\n\td"));
    e.st.view.vspace = true;
    ASSERT_TRUE(brd_edit_set_caret_cell(&e.st, 1, 1, -1, true));
    es_cmd(&e, BRD_EDIT_CMD_DELETE_BACK);
    es_expect_doc(&e, "abc\r\nd");
    es_expect_caret(&e, 1, 0);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abc\r\n\td");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BackspaceInsideTabAtRowZero)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "\tabc"));
    e.st.view.vspace = true;
    ASSERT_TRUE(brd_edit_set_caret_cell(&e.st, 0, 1, -1, true));
    es_cmd(&e, BRD_EDIT_CMD_DELETE_BACK);
    es_expect_doc(&e, "abc");
    es_expect_caret(&e, 0, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BackspaceInsideWideGlyphDeletesCluster)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "a\xE4\xBD\xA0" "b"));
    e.st.view.vspace = true;
    ASSERT_TRUE(brd_edit_set_caret_cell(&e.st, 0, 2, -1, true));
    es_cmd(&e, BRD_EDIT_CMD_DELETE_BACK);
    es_expect_doc(&e, "ab");
    es_expect_caret(&e, 0, 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BackspaceAtTabLeftEdgeStillMerges)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\n\td"));
    e.st.view.vspace = true;
    ASSERT_TRUE(brd_edit_set_caret_cell(&e.st, 1, 0, 0, true));
    es_cmd(&e, BRD_EDIT_CMD_DELETE_BACK);
    es_expect_doc(&e, "abc\td");
    es_expect_caret(&e, 0, 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CtrlBackspaceInsideTabDeletesTab)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\n\td"));
    e.st.view.vspace = true;
    ASSERT_TRUE(brd_edit_set_caret_cell(&e.st, 1, 1, -1, true));
    es_cmd(&e, BRD_EDIT_CMD_DELETE_WORD_BACK);
    es_expect_doc(&e, "abc\r\nd");
    es_expect_caret(&e, 1, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DeleteFwdMergesLines)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\ndef"));
    es_install(&e, 0, 0, 0, 3);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_FWD);
    es_expect_doc(&e, "abcdef");
    es_expect_caret(&e, 0, 3);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abc\r\ndef");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DeleteFwdClusterWhole)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "a\xE4\xBD\xA0" "b"));
    e.st.view.vspace = true;
    es_install(&e, 0, 0, 0, 1);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_FWD);
    es_expect_doc(&e, "ab");
    es_expect_caret(&e, 0, 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DeleteWordBack)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "one two three"));
    es_install(&e, 0, 0, 0, 7);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_WORD_BACK);
    es_expect_doc(&e, "one  three");
    es_expect_caret(&e, 0, 4);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DeleteWordFwd)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "one two three"));
    es_install(&e, 0, 0, 0, 4);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_WORD_FWD);
    es_expect_doc(&e, "one  three");
    es_expect_caret(&e, 0, 4);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DeleteWordFwdSkipsIndentPunctuation)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "\t\t\t\t\t$r=2"));
    es_install(&e, 0, 0, 0, 0);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_WORD_FWD);
    es_expect_doc(&e, "$r=2");
    es_expect_caret(&e, 0, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DeleteWordFwdPunctuationRun)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "// comment"));
    es_install(&e, 0, 0, 0, 0);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_WORD_FWD);
    es_expect_doc(&e, " comment");
    es_expect_caret(&e, 0, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DeleteWordBackWhitespaceRun)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "foo;  "));
    es_install(&e, 0, 0, 0, 6);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_WORD_BACK);
    es_expect_doc(&e, "foo;");
    es_expect_caret(&e, 0, 4);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "foo;  ");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WordRightStopsAtWhitespaceBoundary)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "\t$r"));
    es_install(&e, 0, 0, 0, 0);
    es_move(&e, BRD_EDIT_MOVE_WORD_RIGHT, false);
    es_expect_caret(&e, 0, 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DeleteLineSingle)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install(&e, 0, 0, 1, 0);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_LINE);
    es_expect_doc(&e, "abc\r\nghi");
    es_expect_caret(&e, 1, 0);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, D3);
    es_expect_caret(&e, 1, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DeleteLineSelection)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_sel(&e, 0, 1, 1, 2);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_LINE);
    es_expect_doc(&e, "ghi");
    es_expect_caret(&e, 0, 0);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, D3);
    ES_EXPECT(e.st.view.has_selection);
    es_expect_caret(&e, 1, 2);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DeleteLineLastLine)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install(&e, 0, 0, 2, 1);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_LINE);
    es_expect_doc(&e, "abc\r\ndef\r\n");   /* the last line is only cleared */
    es_expect_caret(&e, 2, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, SelectionDeleteRestoresOnUndo)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdef"));
    es_install_sel(&e, 0, 1, 0, 4);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_BACK);
    es_expect_doc(&e, "aef");
    es_expect_caret(&e, 0, 1);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abcdef");
    ES_EXPECT(e.st.view.has_selection);
    es_expect_caret(&e, 0, 4);
    ES_EXPECT(e.st.anchor_row == 0 && e.st.anchor_col == 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 16. notify / sibling (T1.2) ────────────────────────────────────── */

UTEST(EditState, NotifyOneChainPerTransaction)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_sel(&e, 0, 1, 0, 3);
    es_type(&e, "X");
    ES_EXPECT(e.notes == 1);
    ES_EXPECT(e.chain_len == 2);           /* delete + insert */
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, SiblingApplyRemaps)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    BrdEditState sib;
    BrdEditEnv senv = { 0 };
    brd_edit_state_init(&sib, e.doc, &senv);
    e.foreign = &sib;
    sib.anchor_row = 2;
    sib.anchor_col = 0;
    brd_edit_set_caret(&sib, 2, 1, true);
    es_install(&e, 0, 0, 0, 3);
    es_type(&e, "X\r\nY");
    ES_EXPECT(sib.view.caret_row == 3 && sib.view.caret_col == 1);
    ES_EXPECT(sib.anchor_row == 3 && sib.anchor_col == 0);
    ES_EXPECT(sib.goal_cell == 1);
    brd_edit_state_close(&sib);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* Block Tab at cell 0 goes through the line-prefix indent, whose deltas
 * must stay alive until the sibling pane has read the note. */
UTEST(EditState, BlockIndentSiblingReadsLineDeltas)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "\tp\r\n\tq"));
    BrdEditState sib;
    BrdEditEnv senv = { 0 };
    brd_edit_state_init(&sib, e.doc, &senv);
    e.foreign = &sib;
    sib.anchor_row = 1;
    sib.anchor_col = 1;
    brd_edit_set_caret(&sib, 1, 1, true);

    es_install_block(&e, 0, 0, 1, 0);
    ASSERT_TRUE(brd_edit_tab(&e.st, false, e.now, vp_std()));
    es_expect_doc(&e, "\t\tp\r\n\t\tq");
    ES_EXPECT(sib.view.caret_row == 1);
    ES_EXPECT(sib.view.caret_col == 2);
    ES_EXPECT(sib.anchor_row == 1 && sib.anchor_col == 2);
    brd_edit_state_close(&sib);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 17. line-oriented series (T1.2) ────────────────────────────────── */

UTEST(EditState, ConvertIndentRoundTrip)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "\tp\r\n    q"));
    es_cmd(&e, BRD_EDIT_CMD_CONVERT_SPACES);
    es_expect_doc(&e, "    p\r\n    q");
    es_cmd(&e, BRD_EDIT_CMD_CONVERT_TABS);
    es_expect_doc(&e, "\tp\r\n\tq");
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "    p\r\n    q");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, ConvertIndentNoopNoRecord)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "\tp"));
    es_cmd(&e, BRD_EDIT_CMD_CONVERT_TABS);
    ES_EXPECT(!brd_doc_can_undo(e.doc));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, TrimTrailingWs)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "a  \r\nb\t\r\nc"));
    es_cmd(&e, BRD_EDIT_CMD_TRIM_TRAILING);
    es_expect_doc(&e, "a\r\nb\r\nc");
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "a  \r\nb\t\r\nc");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DirtyHelper)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    ES_EXPECT(!brd_edit_dirty(e.doc, false));
    es_install(&e, 0, 0, 0, 3);
    es_type(&e, "X");
    ES_EXPECT(brd_edit_dirty(e.doc, false));
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    /* untitled before the first save: sticky (win/T5.3 parity) */
    ES_EXPECT(brd_edit_dirty(e.doc, false));
    ES_EXPECT(brd_edit_dirty(e.doc, true));

    /* the save stamps the history top as the baseline */
    es_install(&e, 0, 0, 0, 3);
    es_type(&e, "X");
    brd_doc_mark_saved(e.doc);
    ES_EXPECT(!brd_edit_dirty(e.doc, true));

    /* save → edit → undo = clean; redo = dirty */
    es_install(&e, 0, 0, 0, 4);
    es_type(&e, "Y");
    ES_EXPECT(brd_edit_dirty(e.doc, true));
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    ES_EXPECT(!brd_edit_dirty(e.doc, true));
    es_cmd(&e, BRD_EDIT_CMD_REDO);
    ES_EXPECT(brd_edit_dirty(e.doc, true));

    /* undo below the saved entry = dirty; redo back = clean */
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    ES_EXPECT(!brd_edit_dirty(e.doc, true));
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    ES_EXPECT(brd_edit_dirty(e.doc, true));
    es_cmd(&e, BRD_EDIT_CMD_REDO);
    ES_EXPECT(!brd_edit_dirty(e.doc, true));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, SaveSealKeepsSavedStateOneUndoAway)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    es_install(&e, 0, 0, 0, 3);
    es_type(&e, "XY");
    brd_doc_mark_saved(e.doc);
    /* no caret move: without the seal this insert would coalesce into XY */
    es_type(&e, "Z");
    ES_EXPECT(brd_edit_dirty(e.doc, true));
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    ES_EXPECT(!brd_edit_dirty(e.doc, true));
    es_expect_doc(&e, "abcXY");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, LoadedBaselineUndoCleans)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    brd_doc_mark_loaded(e.doc);
    ES_EXPECT(!brd_edit_dirty(e.doc, false));
    es_install(&e, 0, 0, 0, 3);
    es_type(&e, "X");
    ES_EXPECT(brd_edit_dirty(e.doc, false));
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    ES_EXPECT(!brd_edit_dirty(e.doc, false));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, OomKeystrokeNoNotify)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    es_install(&e, 0, 0, 0, 3);
    for (unsigned k = 1; k <= 6; k++) {
        es_expect_doc(&e, "abc");
        int base = e.notes;
        brd_alloc_fail_at(k);
        brd_edit_text(&e.st, (const uint8_t *)"X", 1, e.now, vp_std());
        brd_alloc_fail_at(0);
        /* either the edit landed (with a notification) or the document
         * and history are untouched (without one) */
        size_t n = 0;
        BrdSaveOpts opts = { .encoding = BRD_ENC_UTF8,
                             .eol_override = BRD_EOL_NONE, .bom = false };
        uint8_t *p = brd_doc_serialize(e.doc, &opts, &n, NULL);
        ES_EXPECT(p != NULL);
        if (p) {
            bool changed = n == 4;
            ES_EXPECT(changed == (e.notes > base));
            ES_EXPECT(!changed || brd_doc_can_undo(e.doc));
            free(p);
            if (changed) break;   /* beyond the allocation count: done */
        }
    }
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, NextUndecodable)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "a\xFF" "b"));
    es_install(&e, 0, 0, 0, 0);
    es_cmd(&e, BRD_EDIT_CMD_NEXT_UNDECODABLE);
    es_expect_caret(&e, 0, 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, EditingInvariantSweep)
{
    es_fail = 0;
    static const char *docs[] = {
        "",
        "abc",
        "abc\r\n",
        "abc\r\ndef",
        "abc\r\ndef\r\nghi",
        "abc\r\ndef\r\nghi\r\n",
        "a\nb\nc",
        "a\rb\rc",
        "a\r\nb\nc\rd",
        "a\r\n\r\nb",
        "\xE4\xBD\xA0\xE5\xA5\xBD\n\xE4\xB8\x96\xE7\x95\x8C",
        "\txy\r\n  z",
    };
    static const BrdEditCmd cmds[] = {
        BRD_EDIT_CMD_DELETE_BACK, BRD_EDIT_CMD_DELETE_FWD,
        BRD_EDIT_CMD_DELETE_LINE, BRD_EDIT_CMD_OUTDENT,
        BRD_EDIT_CMD_TRIM_TRAILING,
    };
    for (size_t d = 0; d < sizeof(docs) / sizeof(docs[0]); d++) {
        EsEnv e;
        ASSERT_TRUE(es_open(&e, docs[d]));
        for (int vspace = 0; vspace < 2; vspace++) {
            e.st.view.vspace = vspace != 0;
            for (int pos = 0; pos < 3; pos++) {
                int row = pos == 0 ? 0
                        : pos == 1 ? e.doc->line_count / 2
                        : e.doc->line_count - 1;
                int len = (int)brd_doc_line_len(e.doc, row);
                int col = pos == 2 ? len : len / 2;
                es_install(&e, 0, 0, row, col);
                for (size_t c = 0;
                     c < sizeof(cmds) / sizeof(cmds[0]); c++) {
                    es_expect_doc(&e, docs[d]);
                    size_t post_n = 0;
                    uint8_t *post = NULL;
                    ES_EXPECT(brd_edit_cmd(&e.st, cmds[c], e.now,
                                           vp_std()));
                    es_check_invariants(&e);
                    post = es_doc_bytes(&e, &post_n);
                    ES_EXPECT(post != NULL);
                    if (brd_doc_can_undo(e.doc)) {
                        es_cmd(&e, BRD_EDIT_CMD_UNDO);
                        es_expect_doc(&e, docs[d]);
                        es_cmd(&e, BRD_EDIT_CMD_REDO);
                        size_t rn = 0;
                        uint8_t *rp = es_doc_bytes(&e, &rn);
                        ES_EXPECT(rp != NULL);
                        ES_EXPECT(rn == post_n);
                        ES_EXPECT(memcmp(rp, post, rn) == 0);
                        free(rp);
                        es_cmd(&e, BRD_EDIT_CMD_UNDO);   /* back to pre */
                    }
                    free(post);
                    es_install(&e, 0, 0, row, col);
                }
                /* typing both through the text path */
                es_install(&e, 0, 0, row, col);
                es_type(&e, "X");
                es_check_invariants(&e);
                es_cmd(&e, BRD_EDIT_CMD_UNDO);
                es_expect_doc(&e, docs[d]);
            }
        }
        ASSERT_EQ(0, es_fail);
        es_close(&e);
    }
}

/* ── 18. block selection (T1.3) ─────────────────────────────────────── */

/* anchor cell (ar,acell) + active corner (cr,ccell) — win
 * win_edit_debug_set_block semantics, normalized */
static void es_install_block(EsEnv *e, int ar, int acell, int cr, int ccell)
{
    e->st.banchor_row = ar;
    e->st.banchor_cell = acell;
    brd_edit_set_caret(&e->st, cr, 0, true);
    brd_edit_set_caret_cell(&e->st, cr, ccell, -1, true);
    /* win keeps the caret cell-first while a BLOCK is active */
    e->st.view.caret_cell = ccell;
    e->st.view.caret_voff = 0;
    e->st.view.sel_mode = BRD_SEL_BLOCK;
    e->st.view.has_selection = true;
    e->st.view.blk_r0 = ar < cr ? ar : cr;
    e->st.view.blk_c0 = acell < ccell ? acell : ccell;
    e->st.view.blk_r1 = ar < cr ? cr : ar;
    e->st.view.blk_c1 = acell < ccell ? ccell : acell;
}

static void es_expect_clip(EsEnv *e, const char *text, bool column)
{
    ES_EXPECT(e->clip_on);
    ES_EXPECT(e->clip_column == column);
    ES_EXPECT(e->clip_len == strlen(text));
    if (e->clip && e->clip_len == strlen(text))
        ES_EXPECT(memcmp(e->clip, text, e->clip_len) == 0);
}

static void es_clip_prime(EsEnv *e, const char *text, bool column)
{
    es_clip_set(e, (const uint8_t *)text, (uint32_t)strlen(text), column);
}

UTEST(EditState, BlockCopyTabsAndShortRows)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "\tabc\r\nxy"));
    es_install_block(&e, 0, 0, 1, 4);
    uint8_t *bytes = NULL;
    uint32_t len = 0;
    bool col = false;
    ASSERT_TRUE(brd_edit_copy(&e.st, &bytes, &len, &col));
    es_expect_clip(&e, "\t\r\nxy", true);
    ES_EXPECT(len == 5);
    ES_EXPECT(memcmp(bytes, "\t\r\nxy", 5) == 0);
    free(bytes);
    e.st.view.vspace = true;
    ASSERT_TRUE(brd_edit_copy(&e.st, &bytes, &len, &col));
    es_expect_clip(&e, "\t\r\nxy  ", true);
    ES_EXPECT(len == 7);
    ES_EXPECT(memcmp(bytes, "\t\r\nxy  ", 7) == 0);
    free(bytes);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BlockCopyPartialWide)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "a\xE4\xBD\xA0" "b\r\ncd"));
    es_install_block(&e, 0, 0, 1, 2);
    uint8_t *bytes = NULL;
    uint32_t len = 0;
    bool col = false;
    ASSERT_TRUE(brd_edit_copy(&e.st, &bytes, &len, &col));
    ES_EXPECT(len == 6);
    ES_EXPECT(memcmp(bytes, "a \r\ncd", 6) == 0);
    free(bytes);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BlockCopyLFPolicy)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_block(&e, 0, 0, 1, 1);
    e.st.clip_eol = BRD_EOL_LF;
    uint8_t *bytes = NULL;
    uint32_t len = 0;
    bool col = false;
    ASSERT_TRUE(brd_edit_copy(&e.st, &bytes, &len, &col));
    ES_EXPECT(len == 3);
    ES_EXPECT(memcmp(bytes, "a\nd", 3) == 0);
    free(bytes);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BlockTypingReplacesOneUndo)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_block(&e, 0, 1, 1, 3);
    es_type(&e, "Z");
    es_expect_doc(&e, "aZ\r\ndZ\r\nghi");
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, D3);
    ES_EXPECT(e.st.view.sel_mode == BRD_SEL_BLOCK);
    ES_EXPECT(e.st.view.has_selection);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BlockDeleteTabSplit)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "\tab\r\nxy"));
    es_install_block(&e, 0, 2, 1, 6);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_FWD);
    es_expect_doc(&e, "  \r\nxy");
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "\tab\r\nxy");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BlockPageMoves)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_block(&e, 0, 1, 0, 1);
    BrdEditViewport vp = { 2, 10 };
    ES_EXPECT(brd_edit_move(&e.st, BRD_EDIT_MOVE_BLOCK_PAGE_DOWN, false, 0,
                            &vp));
    ES_EXPECT(e.st.view.caret_row == 2);
    ES_EXPECT(e.st.view.blk_r0 == 0 && e.st.view.blk_r1 == 2);
    ES_EXPECT(e.st.view.blk_c0 == 1 && e.st.view.blk_c1 == 1);
    ES_EXPECT(brd_edit_move(&e.st, BRD_EDIT_MOVE_BLOCK_PAGE_UP, false, 0,
                            &vp));
    ES_EXPECT(e.st.view.caret_row == 0);
    ES_EXPECT(brd_edit_move(&e.st, BRD_EDIT_MOVE_BLOCK_PAGE_UP, false, 0,
                            &vp));
    ES_EXPECT(e.st.view.caret_row == 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BlockMoveSeedsAndClamps)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install(&e, 0, 0, 0, 1);
    es_move(&e, BRD_EDIT_MOVE_BLOCK_CHAR_RIGHT, false);
    ES_EXPECT(e.st.view.sel_mode == BRD_SEL_BLOCK);
    ES_EXPECT(e.st.view.has_selection);
    ES_EXPECT(e.st.view.blk_r0 == 0 && e.st.view.blk_c0 == 1);
    ES_EXPECT(e.st.view.blk_r1 == 0 && e.st.view.blk_c1 == 2);
    for (int i = 0; i < 5; i++)
        es_move(&e, BRD_EDIT_MOVE_BLOCK_LINE_DOWN, false);
    ES_EXPECT(e.st.view.blk_r1 == 2);
    es_move(&e, BRD_EDIT_MOVE_BLOCK_CHAR_LEFT, false);
    ES_EXPECT(e.st.view.blk_c1 == 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 19. axis (T1.3) ────────────────────────────────────────────────── */

UTEST(EditState, AxisTypingInsertsAllRows)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\nde\r\nf"));
    es_install_block(&e, 0, 1, 2, 1);
    es_type(&e, "Z");
    es_expect_doc(&e, "aZbc\r\ndZe\r\nfZ");
    ES_EXPECT(e.st.view.blk_c0 == 2 && e.st.view.blk_c1 == 2);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abc\r\nde\r\nf");
    ES_EXPECT(e.st.view.blk_c0 == 1 && e.st.view.blk_c1 == 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, AxisBackspaceJoinsCollapses)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_block(&e, 0, 0, 1, 0);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_BACK);
    es_expect_doc(&e, "abcdef\r\nghi");
    ES_EXPECT(e.st.view.sel_mode == BRD_SEL_NONE);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, D3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, AxisDeletePerRowKeepsAxis)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "ab\r\ncd"));
    es_install_block(&e, 0, 1, 1, 1);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_FWD);
    es_expect_doc(&e, "a\r\nc");
    ES_EXPECT(e.st.view.blk_c0 == 1 && e.st.view.blk_c1 == 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, AxisDeleteStructuralCollapses)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "ab\r\ncd\r\ne"));
    es_install_block(&e, 0, 2, 1, 2);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_FWD);
    es_expect_doc(&e, "abcde");
    ES_EXPECT(e.st.view.sel_mode == BRD_SEL_NONE);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, AxisEnterSplitsCollapses)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\ndef"));
    es_install_block(&e, 0, 1, 1, 1);
    es_type(&e, "\r\n");
    es_expect_doc(&e, "a\r\nbc\r\nd\r\nef");
    ES_EXPECT(e.st.view.sel_mode == BRD_SEL_NONE);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, AxisEndCollapsesRectHomeFirstNonspace)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "  xy\r\nab\r\ncd"));
    es_install_block(&e, 0, 0, 1, 1);
    es_install(&e, 0, 0, 1, 0);          /* re-anchor caret on row 1 */
    brd_edit_set_caret_cell(&e.st, 1, 1, -1, true);
    e.st.view.sel_mode = BRD_SEL_BLOCK;
    e.st.view.has_selection = true;
    e.st.view.blk_r0 = 0; e.st.view.blk_c0 = 0;
    e.st.view.blk_r1 = 1; e.st.view.blk_c1 = 1;
    es_move(&e, BRD_EDIT_MOVE_LINE_END, false);
    ES_EXPECT(e.st.view.blk_c0 == 2 && e.st.view.blk_c1 == 2);
    es_move(&e, BRD_EDIT_MOVE_LINE_START, false);
    ES_EXPECT(e.st.view.blk_c0 == 0 && e.st.view.blk_c1 == 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, AxisTabAdvances)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\ndef"));
    es_install_block(&e, 0, 1, 1, 1);
    es_type(&e, "\t");
    es_expect_doc(&e, "a\tbc\r\nd\tef");
    ES_EXPECT(e.st.view.blk_c0 == 4 && e.st.view.blk_c1 == 4);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* The axis column moves by the cluster's cells, not by the sum of its
 * codepoints: a skin-tone modifier rides on the base emoji (GB9 extend,
 * two cells), so the column advances by 2, not by 4. */
UTEST(EditState, AxisInsertSkinToneAdvancesOneCluster)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "ab\r\ncd"));
    es_install_block(&e, 0, 1, 1, 1);
    es_type(&e, "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD");
    es_expect_doc(&e, "a\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD" "b\r\n"
                      "c\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD" "d");
    ES_EXPECT(e.st.view.blk_c0 == 3 && e.st.view.blk_c1 == 3);
    ES_EXPECT(e.st.view.caret_cell == 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 20. block tab / paste (T1.3) ───────────────────────────────────── */

UTEST(EditState, BlockTabIndentZone)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "  ab\r\n  cd"));
    es_install_block(&e, 0, 0, 1, 1);
    es_type(&e, "\t");
    es_expect_doc(&e, "      ab\r\n      cd");
    ES_EXPECT(e.st.view.blk_c0 == 4 && e.st.view.blk_c1 == 5);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BlockShiftTabOutdentLeft)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "    ab\r\n    cd"));
    es_install_block(&e, 0, 2, 1, 4);
    ASSERT_TRUE(brd_edit_tab(&e.st, true, e.now, vp_std()));
    es_expect_doc(&e, "  ab\r\n  cd");
    ES_EXPECT(e.st.view.blk_c0 == 0 && e.st.view.blk_c1 == 2);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BlockTabTextReplaces)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\ndef"));
    es_install_block(&e, 0, 2, 1, 3);
    es_type(&e, "\t");
    es_expect_doc(&e, "ab\t\r\nde\t");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, PasteStreamOneUndo)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    es_install(&e, 0, 0, 0, 3);
    es_clip_prime(&e, "X\r\nY", false);
    ASSERT_TRUE(brd_edit_paste(&e.st, false, e.now, vp_std()));
    es_expect_doc(&e, "abcX\r\nY");
    es_expect_caret(&e, 1, 1);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abc");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, PasteConvertsIndentSecondRecord)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "\tA\r\nB"));
    es_install(&e, 0, 0, 1, 0);
    es_clip_prime(&e, "    x\r\ny", false);
    ASSERT_TRUE(brd_edit_paste(&e.st, false, e.now, vp_std()));
    es_expect_doc(&e, "\tA\r\n\tx\r\nyB");
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "\tA\r\n    x\r\nyB");
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "\tA\r\nB");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, PasteColumnGrowsEof)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "ab"));
    es_install(&e, 0, 0, 0, 1);
    es_clip_prime(&e, "X\r\nY\r\nZ", true);
    ASSERT_TRUE(brd_edit_paste(&e.st, false, e.now, vp_std()));
    es_expect_doc(&e, "aXb\r\n Y\r\n Z");
    es_expect_caret(&e, 2, 2);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "ab");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* A rectangular paste of a base+modifier cluster puts the caret on the
 * cluster boundary: the column advances by the cluster's two cells, not
 * by four codepoint cells. */
UTEST(EditState, BlockPasteSkinToneAdvancesOneCluster)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abXYZ\r\ncdXYZ"));
    es_install_block(&e, 0, 1, 1, 2);
    es_clip_prime(&e, "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD", true);
    ASSERT_TRUE(brd_edit_paste(&e.st, false, e.now, vp_std()));
    es_expect_doc(&e, "a\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD" "XYZ\r\n"
                      "c\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD" "XYZ");
    ES_EXPECT(e.st.view.caret_row == 1);
    ES_EXPECT(e.st.view.caret_col == 9);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BlockPasteNeqMFullDuplicate)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_block(&e, 0, 1, 2, 1);
    es_clip_prime(&e, "P\r\nQ", false);
    ASSERT_TRUE(brd_edit_paste(&e.st, false, e.now, vp_std()));
    es_expect_doc(&e, "aP\r\nQbc\r\ndP\r\nQef\r\ngP\r\nQhi");
    es_expect_caret(&e, 5, 1);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, D3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* The rectangle delete landed but the first row insert did not: the note
 * must describe the delete that actually changed the document. */
UTEST(EditState, BlockPasteDeleteThenInsertFailNotesDelete)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_block(&e, 0, 1, 2, 2);
    es_clip_prime(&e, "P\r\nQ", false);
    brd_doc_debug_set_budget(e.doc, brd_doc_text_bytes(e.doc) - 1, 0);
    int notes = e.notes;

    ASSERT_FALSE(brd_edit_paste(&e.st, false, e.now, vp_std()));
    ASSERT_TRUE(e.notes > notes);
    ASSERT_TRUE(e.last_step_valid);
    ASSERT_TRUE(e.last_step.is_series);
    ASSERT_EQ(3, e.last_step.series_count);
    es_expect_doc(&e, "ac\r\ndf\r\ngi");
    ASSERT_TRUE(brd_doc_validate(e.doc, NULL));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* Column paste: the selection delete landed and the steps array could not
 * be allocated. The delete must still be notified. */
UTEST(EditState, ColumnPasteDeleteThenStepsFailNotesDelete)
{
    es_fail = 0;
    bool saw_partial = false;
    for (unsigned k = 1; k <= 12; k++) {
        EsEnv e;
        ASSERT_TRUE(es_open(&e, "abc"));
        es_install_sel(&e, 0, 1, 0, 2);
        es_clip_prime(&e, "X\r\nY", true);
        int notes = e.notes;

        brd_alloc_fail_at(k);
        bool ok = brd_edit_paste(&e.st, false, e.now, vp_std());
        brd_alloc_fail_at(0);

        size_t n = 0;
        uint8_t *p = es_doc_bytes(&e, &n);
        bool deleted_only = p && n == 2 && memcmp(p, "ac", 2) == 0;
        if (deleted_only) {
            saw_partial = true;
            ES_EXPECT(!ok);
            ES_EXPECT(e.notes > notes);
            ES_EXPECT(e.last_step_valid);
            ES_EXPECT(e.last_step.is_range);
            ES_EXPECT(e.last_step.row == 0 && e.last_step.col == 1);
        }
        free(p);
        es_close(&e);
    }
    ES_EXPECT(saw_partial);
    ASSERT_EQ(0, es_fail);
}

UTEST(EditState, BlockPasteMarkerKeepsTrailingEmpty)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_block(&e, 0, 0, 1, 1);
    es_clip_prime(&e, "X\r\n", true);
    ASSERT_TRUE(brd_edit_paste(&e.st, false, e.now, vp_std()));
    es_expect_doc(&e, "Xbc\r\nef\r\nghi");
    es_close(&e);
}

UTEST(EditState, BlockPastePlainStripsTrailingEol)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_block(&e, 0, 0, 1, 1);
    es_clip_prime(&e, "X\r\n", false);
    ASSERT_TRUE(brd_edit_paste(&e.st, false, e.now, vp_std()));
    es_expect_doc(&e, "Xbc\r\nXef\r\nghi");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, EmptyClipOverBlockClearsRect)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\ndef"));
    es_install_block(&e, 0, 0, 1, 1);
    es_clip_prime(&e, "", true);
    ASSERT_TRUE(brd_edit_paste(&e.st, false, e.now, vp_std()));
    es_expect_doc(&e, "bc\r\nef");
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abc\r\ndef");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, EmptyClipNoSelectionNoop)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    es_install(&e, 0, 0, 0, 1);
    es_clip_prime(&e, "", false);
    ASSERT_TRUE(brd_edit_paste(&e.st, false, e.now, vp_std()));
    es_expect_doc(&e, "abc");
    ES_EXPECT(!brd_doc_can_undo(e.doc));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, EmptyPlainPasteOnAxisNoop)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "\tabc\r\nx"));
    es_install_block(&e, 0, 2, 1, 2);
    es_clip_prime(&e, "", false);
    ASSERT_TRUE(brd_edit_paste(&e.st, true, e.now, vp_std()));
    es_expect_doc(&e, "\tabc\r\nx");
    ES_EXPECT(!brd_doc_can_undo(e.doc));
    ES_EXPECT(!brd_edit_dirty(e.doc, false));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, EmptyPlainPasteClearsRectWithoutPad)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdef\r\nxy"));
    es_install_block(&e, 0, 1, 1, 3);
    es_clip_prime(&e, "", false);
    int notes = e.notes;
    ASSERT_TRUE(brd_edit_paste(&e.st, true, e.now, vp_std()));
    es_expect_doc(&e, "adef\r\nx");
    ES_EXPECT(e.notes > notes);
    ASSERT_TRUE(brd_doc_can_undo(e.doc));
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abcdef\r\nxy");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, PlainPasteOverBlockStillDuplicates)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_block(&e, 0, 1, 1, 1);
    es_clip_prime(&e, "P\r\nQ", false);
    ASSERT_TRUE(brd_edit_paste(&e.st, true, e.now, vp_std()));
    es_expect_doc(&e, "aP\r\nQbc\r\ndP\r\nQef\r\nghi");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, ColumnPasteMapOomNoColumnZero)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdef"));
    es_install(&e, 0, 0, 0, 2);
    e.st.view.vspace = true;
    e.st.view.caret_cell = 2;
    es_clip_prime(&e, "XY", true);

    brd_grid_debug_fail_col_of_cell_once();
    ASSERT_FALSE(brd_edit_paste(&e.st, false, e.now, vp_std()));
    es_expect_doc(&e, "abcdef");

    ASSERT_TRUE(brd_edit_paste(&e.st, false, e.now, vp_std()));
    es_expect_doc(&e, "abXYcdef");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CutStreamRestoresOnUndo)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdef"));
    es_install_sel(&e, 0, 1, 0, 4);
    ASSERT_TRUE(brd_edit_cut(&e.st, e.now, vp_std()));
    es_expect_doc(&e, "aef");
    es_expect_clip(&e, "bcd", false);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abcdef");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CutBlockRestoresOnUndo)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\ndef"));
    es_install_block(&e, 0, 1, 1, 2);
    ASSERT_TRUE(brd_edit_cut(&e.st, e.now, vp_std()));
    es_expect_doc(&e, "ac\r\ndf");
    es_expect_clip(&e, "b\r\ne", true);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, "abc\r\ndef");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── 21. wrap management / scroll / persist / diag (T1.4) ───────────── */

#define ES_WIDE3 "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\r\n" \
                 "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\r\n" \
                 "cccccccccccccccccccccccccccccccccccccccc"
#define ES_WIDE10 "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n" \
                  "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n" \
                  "cccccccccccccccccccccccccccccccccccccccc\n" \
                  "dddddddddddddddddddddddddddddddddddddddd\n" \
                  "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee\n" \
                  "ffffffffffffffffffffffffffffffffffffffff\n" \
                  "gggggggggggggggggggggggggggggggggggggggg\n" \
                  "hhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhh\n" \
                  "iiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiii\n" \
                  "jjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjj"

static const BrdEditViewport *vp_wide(void)
{
    static const BrdEditViewport vp = { 3, 24 };
    return &vp;
}

/* drive the background scan to convergence */
static void es_scan_idle(EsEnv *e, const BrdEditViewport *vp)
{
    for (int i = 0; i < 1000 && brd_edit_scan_step(&e->st, vp); i++)
        ;
}

UTEST(EditState, SetWrapOnKeepsCaretDropsBlock)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_block(&e, 0, 1, 1, 2);
    ES_EXPECT(e.st.view.has_selection);
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, vp_std()));
    ES_EXPECT(e.st.view.wrap);
    ES_EXPECT(!e.st.view.has_selection);
    es_expect_caret(&e, 1, 2);
    ES_EXPECT(e.st.view.v_scroll == 0);   /* top line 0 → its first row */
    ES_EXPECT(e.st.view.caret_affinity == BRD_WRAP_AFFINITY_START);
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, vp_std()));  /* idempotent */
    ES_EXPECT(e.st.view.wrap);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, SetWrapOffRestoresLogicalRow)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ES_WIDE10));
    es_install(&e, 0, 0, 0, 0);
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, vp_std()));
    es_scan_idle(&e, vp_std());          /* 40 cells @ width 16 → 3 rows */
    ES_EXPECT(e.st.wrap_scan_idle);
    ES_EXPECT(brd_wrap_total_rows(e.st.view.wrap_state) == 30u);
    es_install(&e, 0, 0, 5, 0);
    brd_edit_finish_caret(&e.st, vp_std(), 0);
    ES_EXPECT(e.st.view.v_scroll == 13);  /* reveal: caret at viewport bottom */
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, false, vp_std()));
    ES_EXPECT(!e.st.view.wrap);
    ES_EXPECT(e.st.view.wrap_state == NULL);
    ES_EXPECT(e.st.view.v_scroll == 4);   /* top visual row 13 → line 4 */
    es_expect_caret(&e, 5, 0);
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, false, vp_std()));  /* idempotent */
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, SetWrapKeepsOffscreenCaretParked)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ES_WIDE10));
    es_install(&e, 0, 0, 0, 0);
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, vp_std()));
    es_scan_idle(&e, vp_std());
    ES_EXPECT(e.st.wrap_scan_idle);
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, false, vp_std()));
    ES_EXPECT(e.st.view.v_scroll == 0);

    brd_edit_scroll_to_rows(&e.st, 5, vp_std());
    ES_EXPECT(e.st.view.v_scroll == 5);
    ES_EXPECT(!brd_edit_caret_in_viewport(&e.st, vp_std()));

    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, vp_std()));
    ES_EXPECT(!brd_edit_caret_in_viewport(&e.st, vp_std()));
    BrdWrapRow wr;
    ES_EXPECT(brd_wrap_visual_to_row(e.st.view.wrap_state, e.doc,
                                     e.st.view.v_scroll, &wr));
    ES_EXPECT(wr.line == 5 && wr.row == 0);

    es_scan_idle(&e, vp_std());
    ES_EXPECT(!brd_edit_caret_in_viewport(&e.st, vp_std()));
    ES_EXPECT(brd_wrap_visual_to_row(e.st.view.wrap_state, e.doc,
                                     e.st.view.v_scroll, &wr));
    ES_EXPECT(wr.line == 5 && wr.row == 0);

    ASSERT_TRUE(brd_edit_set_wrap(&e.st, false, vp_std()));
    ES_EXPECT(e.st.view.v_scroll == 5);
    ES_EXPECT(!brd_edit_caret_in_viewport(&e.st, vp_std()));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WrapSyncWidthPinsTopContent)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ES_WIDE10));
    es_install(&e, 0, 0, 0, 0);
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, vp_std()));
    es_scan_idle(&e, vp_std());
    ES_EXPECT(e.st.wrap_scan_idle);
    for (int i = 0; i < 3; i++) es_cmd(&e, BRD_EDIT_CMD_SCROLL_PAGE_DOWN);
    ES_EXPECT(e.st.view.v_scroll == 9);
    BrdWrapRow before;
    ES_EXPECT(brd_wrap_visual_to_row(e.st.view.wrap_state, e.doc,
                                     e.st.view.v_scroll, &before));
    uint32_t flags = brd_edit_wrap_sync(&e.st, vp_wide());
    ES_EXPECT(flags & BRD_EDIT_WRAP_SYNC_WIDTH_CHANGED);
    ES_EXPECT(brd_wrap_width(e.st.view.wrap_state) == 24u);
    BrdWrapRow after;
    ES_EXPECT(brd_wrap_visual_to_row(e.st.view.wrap_state, e.doc,
                                     e.st.view.v_scroll, &after));
    ES_EXPECT(before.line == after.line);  /* pinned content */
    ES_EXPECT(e.st.wrap_anchor);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WrapSyncCaretVisibleFlag)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ES_WIDE10));
    es_install(&e, 0, 0, 0, 0);
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, vp_wide()));
    es_scan_idle(&e, vp_wide());         /* 40 cells @ width 24 → 2 rows */
    ES_EXPECT(e.st.wrap_scan_idle);
    /* caret on line 1: visual row 2, inside the 3-row viewport */
    es_install(&e, 0, 0, 1, 0);
    brd_edit_finish_caret(&e.st, vp_wide(), 0);
    uint32_t flags = brd_edit_wrap_sync(&e.st, vp_std());
    ES_EXPECT(flags & BRD_EDIT_WRAP_SYNC_CARET_VISIBLE);
    /* caret on line 5: visual row 10, outside the viewport; the reveal
     * above scrolled, pin the viewport back to row 0 first */
    es_install(&e, 0, 0, 5, 0);
    brd_edit_finish_caret(&e.st, vp_wide(), 0);
    e.st.view.v_scroll = 0;
    e.st.wrap_anchor_vrow = 0;
    flags = brd_edit_wrap_sync(&e.st, vp_wide());
    ES_EXPECT(flags & BRD_EDIT_WRAP_SYNC_WIDTH_CHANGED);
    ES_EXPECT(!(flags & BRD_EDIT_WRAP_SYNC_CARET_VISIBLE));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WrapSyncCaretVisibleBeforeLayoutReset)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ES_WIDE10));
    es_install(&e, 0, 0, 0, 0);
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, vp_wide()));
    es_scan_idle(&e, vp_wide());
    ES_EXPECT(e.st.wrap_scan_idle);

    /* caret at cell 25 on line 5: visual row 11, inside [10, 13) */
    brd_edit_set_caret(&e.st, 5, 25, true);
    e.st.view.v_scroll = 10;

    /* a direct edit bumps content_version, so the sync resets the layout
     * before it computes the flags */
    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(e.doc, 0, 0, (const uint8_t *)"Z", 1,
                                     &ei, &nr, &nc));
    uint32_t flags = brd_edit_wrap_sync(&e.st, vp_std());
    ES_EXPECT(flags & BRD_EDIT_WRAP_SYNC_WIDTH_CHANGED);
    ES_EXPECT(flags & BRD_EDIT_WRAP_SYNC_CARET_VISIBLE);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WrapScanAnchorKeepsContent)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ES_WIDE10));
    es_install(&e, 0, 0, 0, 0);
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, vp_std()));
    for (int i = 0; i < 3; i++) es_cmd(&e, BRD_EDIT_CMD_SCROLL_PAGE_DOWN);
    ES_EXPECT(e.st.view.v_scroll == 9);
    /* the reseat walks measure as they go; whatever line the viewport
     * top names now, the scan must keep exactly that content */
    BrdWrapRow before;
    ES_EXPECT(brd_wrap_visual_to_row(e.st.view.wrap_state, e.doc,
                                     e.st.view.v_scroll, &before));
    es_scan_idle(&e, vp_std());
    ES_EXPECT(e.st.wrap_scan_idle);
    ES_EXPECT(brd_wrap_total_rows(e.st.view.wrap_state) == 30u);
    BrdWrapRow wr;
    ES_EXPECT(brd_wrap_visual_to_row(e.st.view.wrap_state, e.doc,
                                     e.st.view.v_scroll, &wr));
    ES_EXPECT(wr.line == before.line);
    ES_EXPECT((int64_t)e.st.view.v_scroll
              == (int64_t)brd_wrap_line_first_row(e.st.view.wrap_state,
                                                  before.line)
                     + before.row);
    ES_EXPECT(!e.st.wrap_anchor);        /* idle → anchor released */
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, ScanStepCoversMaxCells)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ES_WIDE10));
    brd_cells_max_prime(e.doc);          /* estimate + scan begin */
    ES_EXPECT(e.doc->max_scan_active);
    es_scan_idle(&e, vp_std());
    ES_EXPECT(!e.doc->max_scan_active);
    ES_EXPECT(e.doc->max_cells == 40u);  /* exact: 40-cell lines */
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WrapTypingRealignsLayout)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install(&e, 0, 0, 1, 3);
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, vp_std()));
    es_type(&e, "XYZ");
    es_expect_doc(&e, "abc\r\ndefXYZ\r\nghi");
    ES_EXPECT((int)brd_wrap_line_count(e.st.view.wrap_state)
              == e.doc->line_count);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    ES_EXPECT((int)brd_wrap_line_count(e.st.view.wrap_state)
              == e.doc->line_count);
    es_expect_doc(&e, D3);
    es_cmd(&e, BRD_EDIT_CMD_REDO);
    ES_EXPECT((int)brd_wrap_line_count(e.st.view.wrap_state)
              == e.doc->line_count);
    es_expect_doc(&e, "abc\r\ndefXYZ\r\nghi");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WrapEnterSplitAndBackspaceMerge)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install(&e, 0, 0, 0, 3);
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, vp_std()));
    es_type(&e, "\n");
    es_expect_doc(&e, "abc\r\n\r\ndef\r\nghi");
    ES_EXPECT((int)brd_wrap_line_count(e.st.view.wrap_state) == 4);
    es_cmd(&e, BRD_EDIT_CMD_DELETE_BACK);
    es_expect_doc(&e, D3);
    ES_EXPECT((int)brd_wrap_line_count(e.st.view.wrap_state) == 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WrapIndentSeriesSyncs)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_sel(&e, 0, 0, 1, 1);
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, vp_std()));
    es_type(&e, "\t");
    es_expect_doc(&e, "\tabc\r\n\tdef\r\nghi");
    ES_EXPECT((int)brd_wrap_line_count(e.st.view.wrap_state) == 3);
    es_cmd(&e, BRD_EDIT_CMD_UNDO);
    es_expect_doc(&e, D3);
    ES_EXPECT((int)brd_wrap_line_count(e.st.view.wrap_state) == 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, SiblingWrapStaysConsistent)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    BrdEditState sib;
    BrdEditEnv senv = { 0 };
    brd_edit_state_init(&sib, e.doc, &senv);
    e.foreign = &sib;
    ASSERT_TRUE(brd_edit_set_wrap(&sib, true, vp_std()));
    sib.anchor_row = 2;
    sib.anchor_col = 0;
    brd_edit_set_caret(&sib, 2, 1, true);
    es_install(&e, 0, 0, 0, 3);
    es_type(&e, "X\r\nY");
    ES_EXPECT(sib.view.caret_row == 3 && sib.view.caret_col == 1);
    ES_EXPECT((int)brd_wrap_line_count(sib.view.wrap_state)
              == e.doc->line_count);
    brd_edit_state_close(&sib);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

#define ES_20C10 "0123456789abcdefghij\n0123456789abcdefghij\n" \
                 "0123456789abcdefghij\n0123456789abcdefghij\n" \
                 "0123456789abcdefghij\n0123456789abcdefghij\n" \
                 "0123456789abcdefghij\n0123456789abcdefghij\n" \
                 "0123456789abcdefghij\n0123456789abcdefghij"

UTEST(EditState, ScrollCommandsCaretStays)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ES_20C10));
    es_install(&e, 0, 0, 3, 1);
    int carets = e.carets;
    es_cmd(&e, BRD_EDIT_CMD_SCROLL_LINE_DOWN);
    ES_EXPECT(e.st.view.v_scroll == 1);
    es_cmd(&e, BRD_EDIT_CMD_SCROLL_PAGE_DOWN);
    ES_EXPECT(e.st.view.v_scroll == 4);
    es_cmd(&e, BRD_EDIT_CMD_SCROLL_CHAR_RIGHT);
    ES_EXPECT(e.st.view.h_scroll == 1);
    es_cmd(&e, BRD_EDIT_CMD_SCROLL_CHAR_LEFT);
    ES_EXPECT(e.st.view.h_scroll == 0);
    es_expect_caret(&e, 3, 1);
    ES_EXPECT(e.carets == carets);        /* scroll is not a caret change */
    ES_EXPECT(!e.st.seal_armed);
    e.st.view.v_scroll = 10;              /* max: 10 - 3 + margin 3 */
    es_cmd(&e, BRD_EDIT_CMD_SCROLL_LINE_DOWN);
    ES_EXPECT(e.st.view.v_scroll == 10);
    es_cmd(&e, BRD_EDIT_CMD_SCROLL_LINE_UP);
    ES_EXPECT(e.st.view.v_scroll == 9);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, ScrollPageUpFromBottom)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ES_20C10));
    es_install(&e, 0, 0, 3, 0);
    e.st.view.v_scroll = 10;
    es_cmd(&e, BRD_EDIT_CMD_SCROLL_PAGE_UP);
    ES_EXPECT(e.st.view.v_scroll == 7);
    es_cmd(&e, BRD_EDIT_CMD_SCROLL_PAGE_DOWN);
    ES_EXPECT(e.st.view.v_scroll == 10);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, PersistCaptureRestoreRoundTrip)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install(&e, 0, 0, 1, 1);
    BrdViewPersist p;
    ASSERT_TRUE(brd_edit_capture_persist(&e.st, NULL, &p));
    ES_EXPECT(p.flags == (BRD_VIEW_HAS_CARET | BRD_VIEW_HAS_SCROLL
                          | BRD_VIEW_HAS_CELL));
    ES_EXPECT(p.caret_row == 1 && p.caret_col == 1);
    ES_EXPECT(p.caret_cell == 1);
    ES_EXPECT(p.src_at_eol == 0);
    ES_EXPECT(brd_view_persist_valid(&p));
    brd_edit_set_caret(&e.st, 2, 2, true);
    e.st.view.v_scroll = 1;
    int carets = e.carets;
    ASSERT_TRUE(brd_edit_restore_persist(&e.st, &p, vp_std()));
    es_expect_caret(&e, 1, 1);
    ES_EXPECT(e.st.view.v_scroll == 0);
    ES_EXPECT(e.carets == carets);        /* restore is not an edit */
    ES_EXPECT(!e.st.seal_armed);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, PersistSourceAnchorWins)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abcdef"));
    es_install(&e, 0, 0, 0, 3);
    BrdSaveOpts opts = { .encoding = BRD_ENC_UTF8,
                         .eol_override = BRD_EOL_NONE, .bom = false };
    BrdViewPersist p;
    ASSERT_TRUE(brd_edit_capture_persist(&e.st, &opts, &p));
    ES_EXPECT(p.flags & BRD_VIEW_HAS_SOURCE);
    ES_EXPECT(p.src_off == 3u);
    es_install(&e, 0, 0, 0, 0);
    es_type(&e, "XY");                    /* doc shifts two bytes */
    es_expect_doc(&e, "XYabcdef");
    ASSERT_TRUE(brd_edit_restore_persist(&e.st, &p, vp_std()));
    es_expect_caret(&e, 0, 3);            /* same content point */
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, PersistAtEolWithoutSource)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc\r\ndef"));
    es_install(&e, 0, 0, 0, 3);
    BrdViewPersist p;
    ASSERT_TRUE(brd_edit_capture_persist(&e.st, NULL, &p));
    ES_EXPECT(p.src_at_eol == 1);
    ES_EXPECT(!(p.flags & BRD_VIEW_HAS_SOURCE));
    es_install(&e, 0, 0, 1, 0);
    ASSERT_TRUE(brd_edit_restore_persist(&e.st, &p, vp_std()));
    es_expect_caret(&e, 0, 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, PersistWrapPinsCaretRow)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ES_WIDE10));
    es_install(&e, 0, 0, 0, 0);
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, vp_std()));
    es_install(&e, 0, 0, 5, 0);
    brd_edit_finish_caret(&e.st, vp_std(), 0);
    e.st.view.h_scroll = 3;               /* a width-floor artifact */
    BrdViewPersist p;
    ASSERT_TRUE(brd_edit_capture_persist(&e.st, NULL, &p));
    ES_EXPECT(p.h_scroll == 0);           /* meaningless at another width */
    e.st.view.v_scroll = 0;
    ASSERT_TRUE(brd_edit_restore_persist(&e.st, &p, vp_std()));
    es_expect_caret(&e, 5, 0);
    /* the caret drives the wrapped viewport: its visual row is pinned
     * on top (at the current estimate mix) and stays anchored while the
     * scan refines the rows above it */
    ES_EXPECT(e.st.wrap_anchor);
    ES_EXPECT((int64_t)e.st.view.v_scroll
              == (int64_t)brd_wrap_line_first_row(e.st.view.wrap_state, 5));
    es_scan_idle(&e, vp_std());
    ES_EXPECT(e.st.wrap_scan_idle);
    ES_EXPECT(e.st.view.v_scroll == 15);  /* exact first_row(5) */
    BrdWrapRow wr;
    ES_EXPECT(brd_wrap_visual_to_row(e.st.view.wrap_state, e.doc,
                                     e.st.view.v_scroll, &wr));
    ES_EXPECT(wr.line == 5);              /* content kept in place */
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DiagNextSelectsSpan)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "}\n1\n}\n"));
    ASSERT_TRUE(brd_diag_attach(e.doc, BRD_DIAG_JSON, BRD_DIAG_JSON_STRICT));
    for (int i = 0; i < 200000 && brd_diag_pending(e.doc); i++)
        brd_diag_scan_step(e.doc, 4096);
    ES_EXPECT(!brd_diag_pending(e.doc));
    es_install(&e, 0, 0, 0, 0);
    BrdDiagSpan s;
    ES_EXPECT(brd_diag_next(e.doc, 0, 0, 1, &s));
    es_cmd(&e, BRD_EDIT_CMD_NEXT_ERROR);
    es_expect_caret(&e, (int)s.row, (int)s.end);
    ES_EXPECT(e.st.view.has_selection);
    ES_EXPECT(e.st.view.sel_row0 == (int)s.row);
    ES_EXPECT(e.st.view.sel_col0 == (int)s.start);
    ES_EXPECT(e.st.view.sel_row1 == (int)s.row);
    ES_EXPECT(e.st.view.sel_col1 == (int)s.end);
    brd_schema_release_all();
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DiagPrevWrapsBackward)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "}\n1\n}\n"));
    ASSERT_TRUE(brd_diag_attach(e.doc, BRD_DIAG_JSON, BRD_DIAG_JSON_STRICT));
    for (int i = 0; i < 200000 && brd_diag_pending(e.doc); i++)
        brd_diag_scan_step(e.doc, 4096);
    es_install(&e, 0, 0, 0, 0);
    BrdDiagSpan s;
    ES_EXPECT(brd_diag_next(e.doc, 0, 0, -1, &s));
    es_cmd(&e, BRD_EDIT_CMD_PREV_ERROR);
    es_expect_caret(&e, (int)s.row, (int)s.end);
    brd_schema_release_all();
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DiagNoErrorsRefused)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "{}"));
    ASSERT_TRUE(brd_diag_attach(e.doc, BRD_DIAG_JSON, BRD_DIAG_JSON_STRICT));
    for (int i = 0; i < 200000 && brd_diag_pending(e.doc); i++)
        brd_diag_scan_step(e.doc, 4096);
    es_install(&e, 0, 0, 0, 0);
    ES_EXPECT(!brd_edit_cmd(&e.st, BRD_EDIT_CMD_NEXT_ERROR, 0, vp_std()));
    ES_EXPECT(!brd_edit_cmd(&e.st, BRD_EDIT_CMD_PREV_ERROR, 0, vp_std()));
    es_expect_caret(&e, 0, 0);
    brd_schema_release_all();
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── T5.2a: scroll and view entry ───────────────────────────────────── */

UTEST(EditState, ScrollMaxUsesPastEndMargins)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "a\nb\nc\nd\ne\nf\ng\nh\ni\nj"));
    BrdEditViewport vp = { 3, 10 };
    BrdEditViewport big = { 20, 10 };
    /* 10 lines with 3 visible: the 3-row past-end margin joins the
     * range; a fitting document stays non-scrollable. */
    ES_EXPECT(brd_edit_max_scroll_v(&e.st, &vp) == 10);
    ES_EXPECT(brd_edit_max_scroll_v(&e.st, &big) == 0);
    ES_EXPECT(brd_edit_max_scroll_h(&e.st, &vp) == 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, ScrollToClampsBothAxes)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "0123456789abcdefghij"));
    BrdEditViewport vp = { 3, 10 };
    ES_EXPECT(brd_edit_max_scroll_h(&e.st, &vp) == 14);
    brd_edit_scroll_to_cells(&e.st, -5, &vp);
    ES_EXPECT(e.st.view.h_scroll == 0);
    brd_edit_scroll_to_cells(&e.st, 100, &vp);
    ES_EXPECT(e.st.view.h_scroll == 14);
    brd_edit_scroll_to_rows(&e.st, 100, &vp);
    ES_EXPECT(e.st.view.v_scroll == 0);   /* a single line fits */
    brd_edit_set_scroll(&e.st, 5, 100, &vp);
    ES_EXPECT(e.st.view.v_scroll == 0);
    ES_EXPECT(e.st.view.h_scroll == 14);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CaretInViewportNoWrap)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "a\nb\nc\nd\ne\nf\ng\nh\ni\nj"));
    BrdEditViewport vp = { 3, 10 };
    brd_edit_set_caret(&e.st, 5, 0, true);
    ES_EXPECT(!brd_edit_caret_in_viewport(&e.st, &vp));
    brd_edit_set_scroll(&e.st, 5, 0, &vp);
    ES_EXPECT(brd_edit_caret_in_viewport(&e.st, &vp));
    brd_edit_set_caret(&e.st, 2, 0, true);
    ES_EXPECT(!brd_edit_caret_in_viewport(&e.st, &vp));
    brd_edit_set_scroll(&e.st, 2, 0, &vp);
    ES_EXPECT(brd_edit_caret_in_viewport(&e.st, &vp));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CaretAtRightEdgeIsOutside)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "0123456789abcdefghij"));
    BrdEditViewport vp = { 3, 10 };
    brd_edit_set_caret(&e.st, 0, 9, true);
    /* the rightmost cell borders the EOL pad: it is not "visible" */
    ES_EXPECT(!brd_edit_caret_in_viewport(&e.st, &vp));
    brd_edit_scroll_to_cells(&e.st, 1, &vp);
    ES_EXPECT(brd_edit_caret_in_viewport(&e.st, &vp));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CaretInViewportUnderWrap)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e,
        "0123456789abcdefghij0123456789abcdefghij\n"
        "0123456789abcdefghij0123456789abcdefghij\n"
        "0123456789abcdefghij0123456789abcdefghij\n"
        "0123456789abcdefghij0123456789abcdefghij"));
    BrdEditViewport vp = { 3, 16 };
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, &vp));
    for (int i = 0; i < e.doc->line_count; i++)
        ES_EXPECT(brd_wrap_ensure_line(brd_edit_wrap(&e.st), e.doc, i));
    brd_edit_set_caret(&e.st, 0, 20, true);   /* visual row 1 */
    ES_EXPECT(brd_edit_caret_in_viewport(&e.st, &vp));
    brd_edit_set_scroll(&e.st, 2, 0, &vp);
    ES_EXPECT(!brd_edit_caret_in_viewport(&e.st, &vp));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, RestoreViewDropsSelection)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_sel(&e, 0, 0, 1, 1);
    BrdView snap = e.st.view;
    e.st.view.show_invisibles = true;
    brd_edit_set_caret(&e.st, 2, 2, true);
    brd_view_clear_selection(&e.st.view);
    brd_edit_restore_view(&e.st, &snap, vp_std());
    es_expect_caret(&e, 1, 1);
    ES_EXPECT(!e.st.view.has_selection);
    ES_EXPECT(e.st.view.sel_mode == BRD_SEL_NONE);
    ES_EXPECT(e.st.view.show_invisibles);
    ES_EXPECT(e.st.anchor_row == 1 && e.st.anchor_col == 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, RestoreViewAtCellKeepsVirtualCaret)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    e.st.view.vspace = true;
    BrdView snap;
    memset(&snap, 0, sizeof snap);
    snap.doc = e.doc;
    snap.caret_row = 0;
    snap.caret_col = 0;
    snap.caret_cell = 7;
    brd_edit_restore_view_at_cell(&e.st, &snap, 7, vp_std());
    ES_EXPECT(e.st.view.caret_cell == 7);
    ES_EXPECT(e.st.view.caret_col == (int)brd_doc_line_len(e.doc, 0));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, RestoreViewSkipsRevealWhenUnfocused)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "a\nb\nc\nd\ne\nf\ng\nh\ni\nj"));
    BrdView snap;
    memset(&snap, 0, sizeof snap);
    snap.doc = e.doc;
    snap.caret_row = 5;
    snap.caret_col = 0;
    brd_edit_restore_view(&e.st, &snap, vp_std());
    ES_EXPECT(e.st.view.caret_row == 5);
    ES_EXPECT(e.st.view.v_scroll == 3);   /* focused: caret revealed */

    snap.v_scroll = 0;
    brd_edit_set_focus(&e.st, false);
    brd_edit_restore_view(&e.st, &snap, vp_std());
    ES_EXPECT(e.st.view.caret_row == 5);
    ES_EXPECT(e.st.view.v_scroll == 0);   /* inactive pane keeps its view */
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CopyViewKeepsSelectionAndAnchors)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    BrdEditState sib;
    BrdEditEnv senv = { 0 };
    brd_edit_state_init(&sib, e.doc, &senv);
    sib.view.show_invisibles = true;
    es_install_sel(&e, 0, 1, 1, 2);
    ES_EXPECT(brd_edit_copy_view_from(&sib, &e.st, vp_std()));
    ES_EXPECT(sib.view.caret_row == 1 && sib.view.caret_col == 2);
    ES_EXPECT(sib.view.has_selection && sib.view.sel_mode == BRD_SEL_STREAM);
    ES_EXPECT(sib.view.sel_row0 == 0 && sib.view.sel_col0 == 1);
    ES_EXPECT(sib.view.sel_row1 == 1 && sib.view.sel_col1 == 2);
    ES_EXPECT(sib.anchor_row == 0 && sib.anchor_col == 1);
    ES_EXPECT(sib.view.show_invisibles);   /* destination display stays */
    ES_EXPECT(!brd_edit_copy_view_from(&sib, &e.st, NULL));
    brd_edit_state_close(&sib);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, SwapDocKeepsDisplayResetsCaret)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    e.st.view.show_invisibles = true;
    e.st.view.vspace = true;
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, vp_std()));
    es_install_sel(&e, 0, 0, 1, 1);
    brd_edit_scroll_to_cells(&e.st, 5, vp_std());
    brd_edit_swap_doc(&e.st, e.doc, vp_std());
    ES_EXPECT(e.st.view.caret_row == 0 && e.st.view.caret_col == 0);
    ES_EXPECT(e.st.view.caret_cell == -1);
    ES_EXPECT(!e.st.view.has_selection);
    ES_EXPECT(e.st.view.v_scroll == 0 && e.st.view.h_scroll == 0);
    ES_EXPECT(e.st.view.show_invisibles);
    ES_EXPECT(e.st.view.vspace);
    ES_EXPECT(e.st.view.wrap && e.st.view.wrap_state != NULL);
    ES_EXPECT(e.st.anchor_row == 0 && e.st.anchor_col == 0);
    ES_EXPECT(e.st.banchor_row == 0 && e.st.banchor_cell == 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── T5.2a: mouse selection entry ───────────────────────────────────── */

static BrdEditHit es_hit(int row, int col, int32_t cell)
{
    BrdEditHit h = { row, col, cell, BRD_WRAP_AFFINITY_START };
    return h;
}

UTEST(EditState, ClickPlacesCaretAndArmsDrag)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    BrdEditHit h = es_hit(1, 2, 2);
    int before = e.carets;
    ES_EXPECT(brd_edit_click(&e.st, BRD_EDIT_CLICK, &h, 0, vp_std()));
    es_expect_caret(&e, 1, 2);
    ES_EXPECT(e.carets == before + 1);
    ES_EXPECT(e.st.anchor_row == 1 && e.st.anchor_col == 2);
    ES_EXPECT(e.st.banchor_row == 1 && e.st.banchor_cell == 2);
    ES_EXPECT(brd_edit_drag_active(&e.st));
    brd_edit_drag_end(&e.st);
    ES_EXPECT(!brd_edit_drag_active(&e.st));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, ShiftClickExtendsStream)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    BrdEditHit a = es_hit(0, 1, 1);
    BrdEditHit b = es_hit(1, 2, 2);
    ES_EXPECT(brd_edit_click(&e.st, BRD_EDIT_CLICK, &a, 0, vp_std()));
    ES_EXPECT(brd_edit_click(&e.st, BRD_EDIT_CLICK_EXTEND, &b, 0, vp_std()));
    es_expect_caret(&e, 1, 2);
    es_expect_sel(&e, 0, 1, 1, 2);
    ES_EXPECT(e.st.anchor_row == 0 && e.st.anchor_col == 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, ClickKeepsVirtualCellInVspace)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    e.st.view.vspace = true;
    BrdEditHit past = es_hit(0, 3, 5);
    ES_EXPECT(brd_edit_click(&e.st, BRD_EDIT_CLICK, &past, 0, vp_std()));
    ES_EXPECT(e.st.view.caret_cell == 5);
    ES_EXPECT(e.st.view.caret_col == 3);
    ES_EXPECT(e.st.view.caret_voff == 2);
    BrdEditHit inside = es_hit(0, 1, 1);
    ES_EXPECT(brd_edit_click(&e.st, BRD_EDIT_CLICK, &inside, 0, vp_std()));
    ES_EXPECT(e.st.view.caret_cell == 1);
    ES_EXPECT(e.st.view.caret_col == 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, AltClickStartsBlockDrag)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    BrdEditHit a = es_hit(0, 1, 1);
    BrdEditHit b = es_hit(1, 3, 3);
    ES_EXPECT(brd_edit_click(&e.st, BRD_EDIT_CLICK_BLOCK, &a, 0, vp_std()));
    ES_EXPECT(e.st.drag_mode != 0);
    ES_EXPECT(!e.st.view.has_selection);     /* degenerate rectangle */
    brd_edit_drag_to(&e.st, &b, 0, vp_std());
    ES_EXPECT(e.st.view.has_selection);
    ES_EXPECT(e.st.view.sel_mode == BRD_SEL_BLOCK);
    ES_EXPECT(e.st.view.blk_r0 == 0 && e.st.view.blk_c0 == 1);
    ES_EXPECT(e.st.view.blk_r1 == 1 && e.st.view.blk_c1 == 3);
    ES_EXPECT(e.st.view.caret_cell == 3);
    brd_edit_drag_end(&e.st);
    ES_EXPECT(e.st.view.has_selection);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BlockClickRefusedUnderWrap)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    BrdEditViewport vp = { 3, 16 };
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, &vp));
    BrdEditHit h = es_hit(0, 1, -1);
    ES_EXPECT(!brd_edit_click(&e.st, BRD_EDIT_CLICK_BLOCK, &h, 0, &vp));
    ES_EXPECT(e.st.drag_mode == 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BlockDragFallsBackToStreamUnderWrap)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    BrdEditHit a = es_hit(0, 1, 1);
    ES_EXPECT(brd_edit_click(&e.st, BRD_EDIT_CLICK, &a, 0, vp_std()));
    ES_EXPECT(brd_edit_begin_block(&e.st, 0, 1));
    BrdEditViewport vp = { 3, 16 };
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, &vp));
    BrdEditHit b = es_hit(0, 2, -1);
    brd_edit_drag_to(&e.st, &b, 0, &vp);
    ES_EXPECT(e.st.view.sel_mode == BRD_SEL_STREAM);
    es_expect_sel(&e, 0, 1, 0, 2);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, DoubleClickSelectsWordAndDrag)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "foo bar baz"));
    BrdEditHit word = es_hit(0, 5, 5);
    ES_EXPECT(brd_edit_click(&e.st, BRD_EDIT_CLICK_WORD, &word, 0, vp_std()));
    es_expect_sel(&e, 0, 4, 0, 7);
    es_expect_caret(&e, 0, 7);
    ES_EXPECT(e.st.anchor_row == 0 && e.st.anchor_col == 4);

    BrdEditHit fwd = es_hit(0, 9, 9);
    brd_edit_drag_to(&e.st, &fwd, 0, vp_std());
    es_expect_sel(&e, 0, 4, 0, 11);   /* forward: through "baz" */

    BrdEditHit back = es_hit(0, 2, 2);
    brd_edit_drag_to(&e.st, &back, 0, vp_std());
    es_expect_sel(&e, 0, 0, 0, 4);    /* backward: through "foo" */
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, TripleClickSelectsLine)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    BrdEditHit line = es_hit(1, 0, 0);
    ES_EXPECT(brd_edit_click(&e.st, BRD_EDIT_CLICK_LINE, &line, 0, vp_std()));
    es_expect_sel(&e, 1, 0, 1, 3);
    ES_EXPECT(e.st.anchor_row == 1 && e.st.anchor_col == 0);
    BrdEditHit drag = es_hit(2, 1, 1);
    brd_edit_drag_to(&e.st, &drag, 0, vp_std());
    es_expect_sel(&e, 1, 0, 2, 1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BlockEntryExtendDrop)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    ES_EXPECT(!brd_edit_extend_block(&e.st, 1, 2));   /* nothing armed */
    ES_EXPECT(brd_edit_begin_block(&e.st, 1, 2));
    ES_EXPECT(brd_edit_extend_block(&e.st, 2, 2));
    ES_EXPECT(e.st.view.sel_mode == BRD_SEL_BLOCK);
    ES_EXPECT(e.st.view.blk_r0 == 1 && e.st.view.blk_c0 == 2);
    ES_EXPECT(e.st.view.blk_r1 == 2 && e.st.view.blk_c1 == 2);
    ES_EXPECT(brd_edit_block_is_axis(&e.st));
    brd_edit_drop_block(&e.st);
    ES_EXPECT(!e.st.view.has_selection);
    ES_EXPECT(e.st.view.caret_cell == -1);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── T5.2a: env setters and text entry ──────────────────────────────── */

UTEST(EditState, CutKeepsSelectionWhenClipFails)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_sel(&e, 0, 0, 0, 2);
    e.clip_fail = true;
    ES_EXPECT(!brd_edit_cut(&e.st, 0, vp_std()));
    es_expect_doc(&e, D3);
    ES_EXPECT(e.st.view.has_selection);
    e.clip_fail = false;
    ES_EXPECT(brd_edit_cut(&e.st, 0, vp_std()));
    es_expect_doc(&e, "c\r\ndef\r\nghi");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CopyWithoutBytesReportsPackFailure)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    es_install_sel(&e, 0, 0, 0, 2);
    e.clip_fail = true;
    ES_EXPECT(!brd_edit_copy(&e.st, NULL, NULL, NULL));
    uint8_t *bytes = NULL;
    uint32_t len = 0;
    ES_EXPECT(brd_edit_copy(&e.st, &bytes, &len, NULL));
    ES_EXPECT(bytes && len == 2 && memcmp(bytes, "ab", 2) == 0);
    free(bytes);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CanCopyGates)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    ASSERT_TRUE(!brd_edit_can_copy(&e.st));     /* no selection yet */
    es_install_sel(&e, 0, 0, 1, 2);
    ASSERT_TRUE(brd_edit_can_copy(&e.st));      /* stream selection */
    e.st.view.sel_mode = BRD_SEL_BLOCK;
    e.st.view.blk_r0 = 0; e.st.view.blk_c0 = 1;
    e.st.view.blk_r1 = 1; e.st.view.blk_c1 = 1;
    ASSERT_TRUE(!brd_edit_can_copy(&e.st));     /* zero-width block */
    e.st.view.blk_c1 = 3;
    ASSERT_TRUE(brd_edit_can_copy(&e.st));      /* real block rectangle */
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, VspaceOffResetsVirtualCaret)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    brd_edit_set_vspace(&e.st, true, vp_std());
    brd_edit_set_caret_cell(&e.st, 0, 5, -1, true);
    ES_EXPECT(e.st.view.caret_cell == 5);
    ES_EXPECT(e.st.view.caret_voff == 2);
    brd_edit_set_vspace(&e.st, false, vp_std());
    ES_EXPECT(!e.st.view.vspace);
    ES_EXPECT(e.st.view.caret_cell == -1);
    ES_EXPECT(e.st.view.caret_col == 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, VspaceToggleKeepsOffscreenCaretParked)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, ES_WIDE10));
    es_install(&e, 0, 0, 0, 0);
    brd_edit_set_focus(&e.st, true);
    brd_edit_scroll_to_rows(&e.st, 5, vp_std());
    ES_EXPECT(e.st.view.v_scroll == 5);

    brd_edit_set_vspace(&e.st, true, vp_std());
    ES_EXPECT(e.st.view.vspace);
    ES_EXPECT(e.st.view.v_scroll == 5);

    brd_edit_set_vspace(&e.st, false, vp_std());
    ES_EXPECT(!e.st.view.vspace);
    ES_EXPECT(e.st.view.v_scroll == 5);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, FocusGatesBracketCache)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "()"));
    ASSERT_TRUE(brd_lex_attach(e.doc, BRD_LANG_CPP));
    brd_edit_set_caret(&e.st, 0, 0, true);
    ES_EXPECT(e.st.view.brk_kind != 0);
    brd_edit_set_focus(&e.st, false);
    ES_EXPECT(e.st.view.brk_kind == 0);
    brd_edit_set_caret(&e.st, 0, 1, true);
    ES_EXPECT(e.st.view.brk_kind == 0);
    brd_edit_set_focus(&e.st, true);
    ES_EXPECT(e.st.view.brk_kind != 0);
    brd_edit_set_highlight_brackets(&e.st, false);
    ES_EXPECT(e.st.view.brk_kind == 0);
    brd_edit_set_highlight_brackets(&e.st, true);
    ES_EXPECT(e.st.view.brk_kind != 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, GoalSyncAndBracketRefresh)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "x(a)"));
    ASSERT_TRUE(brd_lex_attach(e.doc, BRD_LANG_CPP));

    /* the setters keep their own caches; a direct view write (drag/block
     * paths) is exactly what the explicit refresh exists for */
    brd_edit_set_caret(&e.st, 0, 0, true);           /* 'x': no pair */
    ASSERT_EQ(0, (int)e.st.view.brk_kind);
    e.st.view.caret_row = 0;
    e.st.view.caret_col = 1;
    brd_edit_refresh_brackets(&e.st);
    ASSERT_TRUE(e.st.view.brk_kind != 0);

    brd_edit_set_caret(&e.st, 0, 2, false);          /* goal stays at 0 */
    ASSERT_EQ(0, (int)brd_edit_goal(&e.st));
    brd_edit_goal_sync(&e.st);
    ASSERT_EQ(2, (int)brd_edit_goal(&e.st));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WrapSyncHidesCaretFlagWhenUnfocused)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    BrdEditViewport vp = { 3, 16 };
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, &vp));
    BrdEditViewport wide = { 3, 20 };
    BrdEditViewport wider = { 3, 24 };
    brd_edit_set_focus(&e.st, false);
    uint32_t flags = brd_edit_wrap_sync(&e.st, &wide);
    ES_EXPECT((flags & BRD_EDIT_WRAP_SYNC_WIDTH_CHANGED) != 0);
    ES_EXPECT((flags & BRD_EDIT_WRAP_SYNC_CARET_VISIBLE) == 0);
    brd_edit_set_focus(&e.st, true);
    flags = brd_edit_wrap_sync(&e.st, &wider);
    ES_EXPECT((flags & BRD_EDIT_WRAP_SYNC_WIDTH_CHANGED) != 0);
    ES_EXPECT((flags & BRD_EDIT_WRAP_SYNC_CARET_VISIBLE) != 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CodepointEntryMatchesText)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    brd_edit_set_caret(&e.st, 0, 0, true);
    ASSERT_TRUE(brd_edit_codepoint(&e.st, 0x03B1u, 0, vp_std()));
    es_expect_doc(&e, "\xCE\xB1" "abc\r\ndef\r\nghi");
    ASSERT_EQ(0, es_fail);
    es_expect_caret(&e, 0, 2);
    ASSERT_EQ(0, es_fail);
    ASSERT_TRUE(brd_edit_codepoint(&e.st, 0x1F600u, 0, vp_std()));
    es_expect_doc(&e, "\xCE\xB1" "\xF0\x9F\x98\x80" "abc\r\ndef\r\nghi");
    ASSERT_EQ(0, es_fail);
    es_expect_caret(&e, 0, 6);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, EnterEntrySplitsLine)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    brd_edit_set_caret(&e.st, 0, 3, true);
    ES_EXPECT(brd_edit_enter(&e.st, 0, vp_std()));
    es_expect_doc(&e, "abc\r\n\r\ndef\r\nghi");
    es_expect_caret(&e, 1, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, IndentCommandIndentsSelection)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "p\r\nq"));
    es_install_sel(&e, 0, 0, 1, 1);
    es_cmd(&e, BRD_EDIT_CMD_INDENT);
    es_expect_doc(&e, "\tp\r\n\tq");
    es_cmd(&e, BRD_EDIT_CMD_OUTDENT);
    es_expect_doc(&e, "p\r\nq");
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, SelSnapRoundTrip)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "alpha beta\ngamma delta\nomega"));

    BrdView *v = &e.st.view;
    brd_view_set_stream(v, 0, 6, 1, 5);
    brd_edit_set_caret(&e.st, 1, 5, true);
    e.st.anchor_row = 0;
    e.st.anchor_col = 6;
    BrdOpSelSnap snap;
    brd_edit_sel_snap(&e.st, &snap);

    brd_view_clear_selection(v);
    brd_edit_set_caret(&e.st, 2, 0, true);
    ES_EXPECT(brd_edit_sel_restore(&e.st, &snap));
    es_expect_sel(&e, 0, 6, 1, 5);
    es_expect_caret(&e, 1, 5);
    ES_EXPECT(e.st.anchor_row == 0 && e.st.anchor_col == 6);

    /* BLOCK survives the roundtrip; the anchor is the corner opposite
     * the caret (bottom-right caret keeps the top-left anchor). */
    brd_view_set_block(v, 0, 2, 2, 9);
    v->caret_row = 2;
    v->caret_col = 9;
    v->caret_cell = 9;
    v->caret_affinity = BRD_WRAP_AFFINITY_END;
    brd_edit_sel_snap(&e.st, &snap);
    brd_view_clear_selection(v);
    brd_edit_set_caret(&e.st, 0, 0, true);
    ES_EXPECT(brd_edit_sel_restore(&e.st, &snap));
    ES_EXPECT(v->sel_mode == BRD_SEL_BLOCK);
    ES_EXPECT(v->blk_r0 == 0 && v->blk_c0 == 2);
    ES_EXPECT(v->blk_r1 == 2 && v->blk_c1 == 9);
    es_expect_caret(&e, 2, 9);
    ES_EXPECT(e.st.banchor_row == 0 && e.st.banchor_cell == 2);

    /* no selection: restore declines, the caller keeps its caret */
    brd_view_clear_selection(v);
    brd_edit_sel_snap(&e.st, &snap);
    ES_EXPECT(!brd_edit_sel_restore(&e.st, &snap));

    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, BlockCaretExtendsHorizontalScroll)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "abc"));
    BrdView *v = &e.st.view;
    brd_view_set_block(v, 0, 0, 0, 10);
    v->caret_row = 0;
    v->caret_col = 3;
    v->caret_cell = 10;
    BrdEditViewport vp = { 10, 6 };
    ES_EXPECT(brd_edit_max_scroll_h(&e.st, &vp) > 0);
    v->h_scroll = 6;
    brd_edit_ensure_caret_visible(&e.st, &vp);
    ES_EXPECT(v->h_scroll > 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── T5.2a: find, reload anchors, persist contract ─────────────────── */

UTEST(EditState, FindSelectsAndTracksState)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "one two one two"));
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"two", .len = 3 };
    BrdEditFind out;
    ES_EXPECT(brd_edit_find(&e.st, &q, false, false, false, 0, vp_std(),
                            &out));
    ES_EXPECT(out.found && out.total == 2 && out.rank == 1);
    es_expect_sel(&e, 0, 4, 0, 7);
    es_expect_caret(&e, 0, 7);

    ES_EXPECT(brd_edit_find(&e.st, &q, false, false, false, 0, vp_std(),
                            &out));
    ES_EXPECT(out.rank == 2);
    es_expect_sel(&e, 0, 12, 0, 15);

    ES_EXPECT(!brd_edit_find(&e.st, &q, false, false, false, 0, vp_std(),
                             &out));
    ES_EXPECT(!out.found && out.total == 2);

    ES_EXPECT(brd_edit_find(&e.st, &q, false, true, false, 0, vp_std(),
                            &out));
    ES_EXPECT(out.rank == 1);
    es_expect_sel(&e, 0, 4, 0, 7);

    BrdEditFind state;
    ES_EXPECT(brd_edit_find_state(&e.st, &state));
    ES_EXPECT(state.rank == 1 && state.total == 2);
    const BrdFindMatch *hit = brd_edit_find_hit(&e.st);
    ES_EXPECT(hit != NULL && hit->row == 0 && hit->col == 4 && hit->len == 3);

    /* an edit moves the version on: the hit is stale */
    es_type(&e, "X");
    ES_EXPECT(!brd_edit_find_state(&e.st, &state));
    ES_EXPECT(brd_edit_find_hit(&e.st) == NULL);

    /* a fresh hit stays until the platform forgets it explicitly */
    ES_EXPECT(brd_edit_find(&e.st, &q, false, true, false, 0, vp_std(),
                            &out));
    ES_EXPECT(brd_edit_find_state(&e.st, &state));
    brd_edit_find_clear(&e.st);
    ES_EXPECT(!brd_edit_find_state(&e.st, &state));
    ES_EXPECT(brd_edit_find_hit(&e.st) == NULL);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, FindNextKeepsTotalPerDocumentVersion)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "one two one two"));
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"two", .len = 3 };
    BrdEditFind out;

    ES_EXPECT(brd_edit_find_next(&e.st, &q, false, false, false, 0, vp_std(),
                                 &out));
    ES_EXPECT(out.found && out.rank == 1);
    ES_EXPECT(out.total == BRD_FIND_TOTAL_UNKNOWN);

    int32_t total = -2;
    ES_EXPECT(brd_edit_find_total(&e.st, &q, &total));
    ES_EXPECT(total == 2);

    ES_EXPECT(brd_edit_find_next(&e.st, &q, false, false, false, 0, vp_std(),
                                 &out));
    ES_EXPECT(out.found && out.rank == 2 && out.total == 2);

    /* a document edit invalidates the cached total */
    brd_view_clear_selection(&e.st.view);
    es_install(&e, 0, 0, 0, 0);
    es_type(&e, "X");
    es_install(&e, 0, 0, 0, 0);
    ES_EXPECT(brd_edit_find_next(&e.st, &q, false, false, false, 0, vp_std(),
                                 &out));
    ES_EXPECT(out.found && out.rank == 1);
    ES_EXPECT(out.total == BRD_FIND_TOTAL_UNKNOWN);

    /* explicit clear drops the total as well */
    ES_EXPECT(brd_edit_find(&e.st, &q, false, false, false, 0, vp_std(),
                            &out));
    ES_EXPECT(out.total == 2);
    brd_edit_find_clear(&e.st);
    es_install(&e, 0, 0, 0, 0);
    ES_EXPECT(brd_edit_find_next(&e.st, &q, false, false, false, 0, vp_std(),
                                 &out));
    ES_EXPECT(out.found);
    ES_EXPECT(out.total == BRD_FIND_TOTAL_UNKNOWN);

    /* both passes covered the range: no match means a known zero */
    BrdFindQuery miss = { .flags = 0, .bytes = (const uint8_t *)"zzz",
                          .len = 3 };
    ES_EXPECT(!brd_edit_find_next(&e.st, &miss, false, true, false, 0,
                                  vp_std(), &out));
    ES_EXPECT(!out.found && out.total == 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, FindTotalCacheTracksQuery)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "one two one two 2two"));
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"two", .len = 3 };
    int32_t total = -1;
    BrdEditFind out;

    /* a full search seeds the count cache */
    ES_EXPECT(brd_edit_find(&e.st, &q, false, false, false, 0, vp_std(),
                            &out));
    ES_EXPECT(out.total == 3);
    ES_EXPECT(brd_edit_find_total(&e.st, &q, &total) && total == 3);

    /* same length, same prefix: only the byte compare can tell */
    BrdFindQuery q2 = { .flags = 0, .bytes = (const uint8_t *)"twx", .len = 3 };
    ES_EXPECT(brd_edit_find_total(&e.st, &q2, &total) && total == 0);
    ES_EXPECT(brd_edit_find_total(&e.st, &q, &total) && total == 3);

    /* flags are part of the key ("2two" is not a whole word) */
    BrdFindQuery qu = { .flags = BRD_FIND_WHOLE_WORD,
                        .bytes = (const uint8_t *)"two", .len = 3 };
    ES_EXPECT(brd_edit_find_total(&e.st, &qu, &total) && total == 2);
    ES_EXPECT(brd_edit_find_total(&e.st, &q, &total) && total == 3);

    /* the range is part of the key: one hit inside cols 7..16 */
    BrdFindQuery qr = q;
    qr.range.active = true;
    qr.range.row0 = 0;
    qr.range.col0 = 7;
    qr.range.row1 = 0;
    qr.range.col1 = 16;
    ES_EXPECT(brd_edit_find_total(&e.st, &qr, &total) && total == 1);
    ES_EXPECT(brd_edit_find_total(&e.st, &q, &total) && total == 3);

    /* an edit moves the version on: the cache refills from a fresh pass */
    brd_view_clear_selection(&e.st.view);
    es_install(&e, 0, 0, 0, 0);
    es_type(&e, "two ");
    ES_EXPECT(brd_edit_find_total(&e.st, &q, &total) && total == 4);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, FindCollectSeedsCountCache)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "one two one two"));
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"two", .len = 3 };
    BrdFindMatch *matches = NULL;
    int32_t count = 0, total = 0;
    ES_EXPECT(brd_edit_find_collect(&e.st, &q, 1, &matches, &count, &total));
    ES_EXPECT(count == 1 && total == 2);
    free(matches);

    /* the collect pass seeded the cache: the fast path reports M now */
    BrdEditFind out;
    ES_EXPECT(brd_edit_find_next(&e.st, &q, false, false, false, 0, vp_std(),
                                 &out));
    ES_EXPECT(out.found && out.total == 2);
    int32_t t2 = 0;
    ES_EXPECT(brd_edit_find_total(&e.st, &q, &t2) && t2 == 2);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, FindNextScanCompletionRules)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "x two\ntwo\nx"));
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"two", .len = 3 };
    BrdEditFind out;

    /* a forward miss runs to the range end: the same scan knows M */
    brd_edit_set_caret(&e.st, 1, 3, true);
    ES_EXPECT(!brd_edit_find_next(&e.st, &q, false, false, false, 0, vp_std(),
                                  &out));
    ES_EXPECT(!out.found && out.total == 2);

    /* a backward miss stops on leaving from_row: the total stays
     * unknown even though the scan counted the prefix */
    BrdFindQuery qb = { .flags = 0, .bytes = (const uint8_t *)"tw", .len = 2 };
    brd_edit_find_clear(&e.st);   /* a new query must clear (platform rule) */
    brd_edit_set_caret(&e.st, 0, 0, true);
    ES_EXPECT(!brd_edit_find_next(&e.st, &qb, true, false, false, 0, vp_std(),
                                  &out));
    ES_EXPECT(!out.found && out.total == BRD_FIND_TOTAL_UNKNOWN);

    /* the count fills it in, and a repeat is served from the cache */
    int32_t total = 0;
    ES_EXPECT(brd_edit_find_total(&e.st, &qb, &total) && total == 2);
    ES_EXPECT(brd_edit_find_total(&e.st, &qb, &total) && total == 2);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, FindBackwardPlacesCaretAtStart)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "two x two"));
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"two", .len = 3 };
    BrdEditFind out;
    brd_edit_set_caret(&e.st, 0, 9, true);
    ES_EXPECT(brd_edit_find(&e.st, &q, true, false, false, 0, vp_std(),
                            &out));
    ES_EXPECT(out.found && out.rank == 2);
    es_expect_caret(&e, 0, 6);
    es_expect_sel(&e, 0, 6, 0, 9);

    ES_EXPECT(brd_edit_find(&e.st, &q, true, false, false, 0, vp_std(),
                            &out));
    ES_EXPECT(out.rank == 1);
    es_expect_caret(&e, 0, 0);
    es_expect_sel(&e, 0, 0, 0, 3);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, FindSelectsMultiLineSpan)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "foo\nbar\nfoo\nbar"));
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"foo\nbar",
                       .len = 7 };
    BrdEditFind out;
    ES_EXPECT(brd_edit_find(&e.st, &q, false, false, false, 0, vp_std(),
                            &out));
    ES_EXPECT(out.found && out.total == 2 && out.rank == 1);
    es_expect_sel(&e, 0, 0, 1, 3);
    es_expect_caret(&e, 1, 3);

    ES_EXPECT(brd_edit_find(&e.st, &q, false, false, false, 0, vp_std(),
                            &out));
    ES_EXPECT(out.rank == 2);
    es_expect_sel(&e, 2, 0, 3, 3);
    es_expect_caret(&e, 3, 3);

    const BrdFindMatch *hit = brd_edit_find_hit(&e.st);
    ES_EXPECT(hit != NULL && hit->row == 2 && hit->col == 0
              && hit->end_row == 3 && hit->end_col == 3);

    /* backward from the far edge steps to the previous match */
    ES_EXPECT(brd_edit_find(&e.st, &q, true, false, false, 0, vp_std(),
                            &out));
    ES_EXPECT(out.rank == 1);
    es_expect_sel(&e, 0, 0, 1, 3);
    es_expect_caret(&e, 0, 0);

    /* there is nothing before the first match */
    ES_EXPECT(!brd_edit_find(&e.st, &q, true, false, false, 0, vp_std(),
                             &out));
    ES_EXPECT(!out.found && out.total == 2);

    /* a fresh backward search from the document end lands on the last */
    brd_edit_find_clear(&e.st);
    brd_edit_set_caret(&e.st, 3, 3, true);
    ES_EXPECT(brd_edit_find(&e.st, &q, true, false, false, 0, vp_std(),
                            &out));
    ES_EXPECT(out.rank == 2);
    es_expect_sel(&e, 2, 0, 3, 3);
    es_expect_caret(&e, 2, 0);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, FindLiveUsesAnchor)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "a a a"));
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"a", .len = 1 };
    BrdEditFind out;
    ES_EXPECT(brd_edit_find_live(&e.st, &q, false, 0, 2, 0, vp_std(),
                                 &out));
    ES_EXPECT(out.found && out.rank == 2);
    es_expect_sel(&e, 0, 2, 0, 3);

    /* anchor -1 falls back to the caret when nothing is selected */
    brd_view_clear_selection(&e.st.view);
    brd_edit_set_caret(&e.st, 0, 4, true);
    ES_EXPECT(brd_edit_find_live(&e.st, &q, false, -1, 0, 0, vp_std(),
                                 &out));
    ES_EXPECT(out.rank == 3);
    es_expect_sel(&e, 0, 4, 0, 5);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, FindWrapAndLiveStayInsideRange)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "foo foo foo"));
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"foo", .len = 3 };
    q.range.active = true;
    q.range.row0 = 0;
    q.range.col0 = 4;
    q.range.row1 = 0;
    q.range.col1 = 7;
    BrdEditFind out;

    /* the caret sits before the range: the search clamps to its start */
    ES_EXPECT(brd_edit_find(&e.st, &q, false, false, false, 0, vp_std(),
                            &out));
    ES_EXPECT(out.found && out.total == 1 && out.rank == 1);
    es_expect_sel(&e, 0, 4, 0, 7);
    es_expect_caret(&e, 0, 7);

    /* nothing more inside the range without wrap */
    ES_EXPECT(!brd_edit_find(&e.st, &q, false, false, false, 0, vp_std(),
                             &out));
    ES_EXPECT(out.total == 1);

    /* wrap restarts at the range start, not at the document top */
    ES_EXPECT(brd_edit_find(&e.st, &q, false, true, false, 0, vp_std(),
                            &out));
    ES_EXPECT(out.rank == 1);
    es_expect_sel(&e, 0, 4, 0, 7);

    /* live search ignores the pane anchor and starts at the range */
    brd_view_clear_selection(&e.st.view);
    brd_edit_set_caret(&e.st, 0, 0, true);
    ES_EXPECT(brd_edit_find_live(&e.st, &q, false, -1, 0, 0, vp_std(),
                                 &out));
    ES_EXPECT(out.found && out.total == 1 && out.rank == 1);
    es_expect_sel(&e, 0, 4, 0, 7);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, RevealMatchShowsWholeSpanOrPeek)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "0123456789abcdefghijklmnopqrstuvwxyzABCD"));
    BrdEditViewport vp = { 3, 10 };

    /* a short match scrolled off to the left comes back whole */
    brd_view_set_stream(&e.st.view, 0, 0, 0, 6);
    brd_edit_set_caret(&e.st, 0, 6, true);
    brd_edit_scroll_to_cells(&e.st, 20, &vp);
    brd_edit_reveal_match(&e.st, &vp);
    ES_EXPECT(e.st.view.h_scroll == 0);

    /* a long match keeps the caret plus the peek window */
    brd_view_set_stream(&e.st.view, 0, 0, 0, 20);
    brd_edit_set_caret(&e.st, 0, 20, true);
    brd_edit_scroll_to_cells(&e.st, 0, &vp);
    brd_edit_reveal_match(&e.st, &vp);
    ES_EXPECT(e.st.view.h_scroll == 12);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, ReloadAnchorStickyCapture)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    BrdSaveOpts opts = { .encoding = BRD_ENC_UTF8,
                         .eol_override = BRD_EOL_NONE, .bom = false };
    brd_edit_set_caret(&e.st, 1, 1, true);
    BrdViewPersist p;
    bool sticky = true;
    ES_EXPECT(brd_edit_capture_reload(&e.st, &opts, &p, &sticky));
    ES_EXPECT(!sticky);
    ES_EXPECT((p.flags & BRD_VIEW_HAS_SOURCE) != 0);
    uint64_t off = p.src_off, line_off = p.src_line_off;

    brd_edit_restore_reload(&e.st, &p, vp_std());
    es_expect_caret(&e, 1, 1);
    sticky = false;
    ES_EXPECT(brd_edit_capture_reload(&e.st, &opts, &p, &sticky));
    ES_EXPECT(sticky);
    ES_EXPECT(p.src_off == off && p.src_line_off == line_off);

    /* a caret move drops the sticky anchor */
    brd_edit_set_caret(&e.st, 2, 0, true);
    sticky = true;
    ES_EXPECT(brd_edit_capture_reload(&e.st, &opts, &p, &sticky));
    ES_EXPECT(!sticky);
    brd_edit_reload_anchor_clear(&e.st);
    ES_EXPECT(!e.st.reload_valid);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, PersistScrollIsLogicalUnderWrap)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e,
        "0123456789abcdefghij0123456789abcdefghij\n"
        "0123456789abcdefghij0123456789abcdefghij\n"
        "0123456789abcdefghij0123456789abcdefghij\n"
        "0123456789abcdefghij0123456789abcdefghij"));
    BrdEditViewport vp = { 3, 16 };
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, &vp));
    for (int i = 0; i < e.doc->line_count; i++)
        ES_EXPECT(brd_wrap_ensure_line(brd_edit_wrap(&e.st), e.doc, i));
    brd_edit_set_caret(&e.st, 3, 20, true);
    brd_edit_scroll_to_rows(&e.st, 4, &vp);   /* visual row in line 1 */

    BrdViewPersist p;
    ES_EXPECT(brd_edit_capture_persist(&e.st, NULL, &p));
    ES_EXPECT(p.v_scroll == 1);

    brd_edit_set_caret(&e.st, 0, 0, true);
    ES_EXPECT(brd_edit_restore_persist(&e.st, &p, &vp));
    ES_EXPECT(e.st.view.caret_row == 3 && e.st.view.caret_col == 20);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

/* ── T5.2 win prerequisites: scan query, reload copy, wrap note ─────── */

UTEST(EditState, WrapScanPendingQuery)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e,
        "0123456789abcdefghij0123456789abcdefghij\n"
        "0123456789abcdefghij0123456789abcdefghij"));
    BrdEditViewport vp = { 3, 16 };
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, &vp));
    ES_EXPECT(brd_edit_wrap_scan_pending(&e.st));
    for (int i = 0; i < 1000 && brd_edit_wrap_scan_pending(&e.st); i++)
        (void)brd_edit_scan_step(&e.st, &vp);
    ES_EXPECT(!brd_edit_wrap_scan_pending(&e.st));

    ASSERT_TRUE(brd_edit_set_wrap(&e.st, false, &vp));
    ES_EXPECT(!brd_edit_wrap_scan_pending(&e.st));
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, CopyViewCarriesReloadAnchor)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, D3));
    BrdEditState sib;
    BrdEditEnv senv = { 0 };
    brd_edit_state_init(&sib, e.doc, &senv);

    BrdSaveOpts opts = { .encoding = BRD_ENC_UTF8,
                         .eol_override = BRD_EOL_NONE, .bom = false };
    brd_edit_set_caret(&e.st, 1, 1, true);
    BrdViewPersist p;
    bool sticky = false;
    ASSERT_TRUE(brd_edit_capture_reload(&e.st, &opts, &p, &sticky));
    brd_edit_restore_reload(&e.st, &p, vp_std());
    ES_EXPECT(e.st.reload_valid);

    ES_EXPECT(brd_edit_copy_view_from(&sib, &e.st, vp_std()));
    ES_EXPECT(sib.reload_valid);
    BrdViewPersist p2;
    bool sticky2 = false;
    ES_EXPECT(brd_edit_capture_reload(&sib, &opts, &p2, &sticky2));
    ES_EXPECT(sticky2);
    ES_EXPECT(p2.src_off == p.src_off);
    ES_EXPECT(p2.src_line_off == p.src_line_off);

    brd_edit_state_close(&sib);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, WrapNoteRealignsLayout)
{
    es_fail = 0;
    EsEnv e;
    ASSERT_TRUE(es_open(&e, "aaaaaaaaaaaaaaaa"));
    BrdEditViewport vp = { 3, 16 };
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, &vp));
    ES_EXPECT(brd_wrap_ensure_line(brd_edit_wrap(&e.st), e.doc, 0));
    ES_EXPECT(brd_wrap_total_rows(brd_edit_wrap(&e.st)) == 1);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(e.doc, 0, 16,
                                     (const uint8_t *)"bbbbbbbbbbbbbbbb",
                                     16, &ei, &nr, &nc));
    brd_edit_wrap_note(&e.st, &ei);
    ES_EXPECT(brd_wrap_total_rows(brd_edit_wrap(&e.st)) == 2);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, PasteConversionRealignsWrap)
{
    es_fail = 0;
    EsEnv e;
    enum { FILL = 400 };
    char text[FILL + 6 + 1];
    memset(text, 'a', FILL);
    memcpy(text + FILL, "\r\n\tzz", 6);
    text[FILL + 6] = 0;
    ASSERT_TRUE(es_open(&e, text));
    brd_doc_set_tab_size(e.doc, 4);
    brd_doc_set_indent_mode(e.doc, BRD_INDENT_AUTO);
    BrdEditViewport vp = { 3, 16 };
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, &vp));
    brd_edit_set_caret(&e.st, 0, 0, true);

    e.clip_on = true;
    e.clip_column = false;
    e.clip = (uint8_t *)malloc(9);
    ASSERT_TRUE(e.clip != NULL);
    memcpy(e.clip, "        X", 9);
    e.clip_len = 9;
    ASSERT_TRUE(brd_edit_paste(&e.st, false, 0, &vp));

    /* the indent conversion moved bytes of the receiver row: the wrap
     * layout must be realigned, not left on the insert's byte offsets */
    BrdWrap *w = brd_edit_wrap(&e.st);
    ES_EXPECT(brd_wrap_ensure_line(w, e.doc, 0));
    uint32_t len = brd_doc_line_len(e.doc, 0);
    for (uint32_t col = len - 50; col <= len; col += 7) {
        uint32_t cell = 0;
        if (brd_wrap_byte_cell(w, e.doc, 0, col, &cell))
            ES_EXPECT(cell == brd_grid_cell_of_col(e.doc, 0, col));
    }
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, SnapColUsesWrapLayout)
{
    es_fail = 0;
    EsEnv e;
    /* U+4F60 (3 bytes, 2 cells), tab, 'x' */
    ASSERT_TRUE(es_open(&e, "\xE4\xBD\xA0\tx"));
    BrdEditViewport vp = { 3, 16 };
    ASSERT_TRUE(brd_edit_set_wrap(&e.st, true, &vp));
    ES_EXPECT(brd_edit_snap_col(&e.st, &vp, 0, 1) == 0);   /* mid cluster */
    ES_EXPECT(brd_edit_snap_col(&e.st, &vp, 0, 3) == 3);   /* tab start */
    ES_EXPECT(brd_edit_snap_col(&e.st, &vp, 0, 4) == 4);   /* 'x' */
    ES_EXPECT(brd_edit_snap_col(&e.st, &vp, 7, 0) == 0);   /* bad row */

    ASSERT_TRUE(brd_edit_set_wrap(&e.st, false, &vp));
    ES_EXPECT(brd_edit_snap_col(&e.st, &vp, 0, 1) == 0);
    ES_EXPECT(brd_edit_snap_col(&e.st, &vp, 0, 3) == 3);
    ES_EXPECT(brd_edit_snap_col(&e.st, &vp, 0, 4) == 4);
    ASSERT_EQ(0, es_fail);
    es_close(&e);
}

UTEST(EditState, PasteBlobBudgetFits)
{
    uint64_t total = 0;
    ASSERT_TRUE(brd_edit_paste_blob_fits(1, 10, 0, &total));
    ASSERT_EQ(4u + 5u + 10u, total);

    const uint32_t max_seg = (UINT32_MAX - 4u) / 5u;
    ASSERT_TRUE(brd_edit_paste_blob_fits(max_seg, 0, 0, NULL));
    ASSERT_FALSE(brd_edit_paste_blob_fits(max_seg + 1u, 0, 0, NULL));

    ASSERT_FALSE(brd_edit_paste_blob_fits(1, 0, UINT32_MAX, NULL));
    ASSERT_TRUE(brd_edit_paste_blob_fits(1, BRD_MAX_DOC_BYTES, 0, NULL));
    ASSERT_FALSE(brd_edit_paste_blob_fits(1, BRD_MAX_DOC_BYTES + 1u, 0, NULL));
    ASSERT_FALSE(brd_edit_paste_blob_fits(1, BRD_MAX_DOC_BYTES - 1u, 2, NULL));
}

UTEST_MAIN()