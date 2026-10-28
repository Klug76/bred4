/*
 * tests/test_edit_win32.c — Bred4EditCtrl keyboard/mouse/scroll tests.
 *
 * Drives the real edit control headlessly: a hidden parent window, a
 * hidden child Bred4EditCtrl, SendMessage-based input. Modifier keys
 * cannot inject into a background thread's key state, so Ctrl combos
 * go through the public win_edit_exec_command (C1/C5 semantics); the
 * Alt path exercises the hotkey TABLE itself via the message-carried
 * KF_ALTDOWN flag. Wheel/wheel-zoom use MK_SHIFT/MK_CONTROL in wParam.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "utest.h"
#include "platform/win32/win_edit.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_grid.h"
#include "core/brd_sesc.h"
#include "test_vmem.h"
#include "platform/win32/win_log.h"
#include "platform/win32/win_toast.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <wchar.h>

#ifdef _DEBUG
#include <crtdbg.h>
static void crt_reports_to_stderr(void)
{
    /* unattended runs: CRT debug checks pop a dialog and abort; route
     * them to stderr instead */
    for (int kind = _CRT_WARN; kind <= _CRT_ASSERT; kind++) {
        _CrtSetReportMode(kind, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR);
    }
}
#endif

#define TIMER_BLINK      1
#define TIMER_SCAN       3
#define TIMER_AUTOSCROLL 4

static HWND g_edit;
static HWND g_edit2;   /* second pane in the split tests, NULL otherwise */

static FloPool  *g_pool;
static BrdFile  *g_file;
static BrdDoc   *g_doc;

static void doc_free(void)
{
    if (g_doc)  { brd_doc_close(g_doc);   g_doc  = NULL; }
    if (g_file) { brd_file_close(g_file); g_file = NULL; }
    if (g_pool) {
        flo_self_test(g_pool, false);
        flo_pool_destroy(g_pool);
        g_pool = NULL;
    }
}

static void open_text(const char *utf8)
{
    doc_free();
    size_t n = strlen(utf8);
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    memcpy(buf, utf8, n);
    buf[n] = 0; buf[n + 1] = 0;
    g_pool = flo_pool_create(8, test_vmem_ops());
    g_file = brd_file_from_mem(buf, (uint32_t)n);
    g_doc  = brd_doc_from_file(g_file, g_pool);
    brd_grid_recompute_max_cells(g_doc);   /* load_path does the same */
    win_edit_set_doc(g_edit, g_doc);
    if (g_edit2) win_edit_set_doc(g_edit2, g_doc);
}

/* Forced encoding: internal escapes need bytes the UTF-8 decoder rejects,
 * while auto-detection would read them as a one-byte codepage. */
static void open_text_forced(const char *bytes, BrdEncoding enc)
{
    doc_free();
    size_t n = strlen(bytes);
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    memcpy(buf, bytes, n);
    buf[n] = 0; buf[n + 1] = 0;
    g_pool = flo_pool_create(8, test_vmem_ops());
    g_file = brd_file_from_mem_force(buf, (uint32_t)n, enc);
    g_doc  = brd_doc_from_file(g_file, g_pool);
    brd_grid_recompute_max_cells(g_doc);
    win_edit_set_doc(g_edit, g_doc);
    if (g_edit2) win_edit_set_doc(g_edit2, g_doc);
}

static BrdView cur_view(void)
{
    BrdView v;
    win_edit_debug_view(g_edit, &v);
    return v;
}

static void exec(WinEditCmd cmd, bool extend)
{
    win_edit_exec_command(g_edit, cmd, extend);
}

static void send_char(WCHAR ch)
{
    SendMessageW(g_edit, WM_CHAR, (WPARAM)ch, 0);
}

static void send_wheel(WORD mods, int delta)
{
    SendMessageW(g_edit, WM_MOUSEWHEEL, MAKEWPARAM(mods, (short)delta), 0);
}

static void click_at_cell(int row, float cell)
{
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    int x = (int)(pl + cell * cw);
    int y = (int)(pt + ((float)row + 0.5f) * lh);
    SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM((short)x, (short)y));
    SendMessageW(g_edit, WM_LBUTTONUP, 0, MAKELPARAM((short)x, (short)y));
}

static bool line_is(int row, const char *expect)
{
    BrdLineBytes lb = brd_doc_line_bytes(g_doc, row);
    size_t elen = strlen(expect);
    if (elen == 0) return lb.ptr == NULL || lb.len == 0;
    return lb.len == elen && memcmp(lb.ptr, expect, elen) == 0;
}

/* NULL text = switch back to the (unused) system clipboard. */
static void fake_clip_utf8(const char *text)
{
    size_t n = text ? strlen(text) : 0;
    win_edit_use_fake_clipboard((const uint8_t *)text, (uint32_t)n);
}

/* ── environment ───────────────────────────────────────────────────── */

static LRESULT CALLBACK parent_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    /* the win_main contract in miniature: forward doc changes to every
     * pane except the sender; lp is the sender's stack pointer */
    if (m == BRED4WM_DOC_CHANGED) {
        HWND src = (HWND)wp;
        if (g_edit  && g_edit  != src)
            SendMessageW(g_edit, BRED4WM_DOC_APPLY, 0, lp);
        if (g_edit2 && g_edit2 != src)
            SendMessageW(g_edit2, BRED4WM_DOC_APPLY, 0, lp);
        return 0;
    }
    if (m == BRED4WM_SCAN_PUBLISHED) {
        if (g_edit)  SendMessageW(g_edit, BRED4WM_SCAN_PUBLISHED, 0, 0);
        if (g_edit2) SendMessageW(g_edit2, BRED4WM_SCAN_PUBLISHED, 0, 0);
        return 0;
    }
    (void)w;
    return DefWindowProcW(w, m, wp, lp);
}

static bool env_ensure(void)
{
    static bool done = false;
    if (done && g_edit) return true;

    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!win_edit_register(inst)) return false;

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = parent_proc;
    wc.hInstance     = inst;
    wc.lpszClassName = L"Bred4EditTestParent";
    if (!RegisterClassExW(&wc)) return false;

    HWND parent = CreateWindowExW(0, L"Bred4EditTestParent", L"t",
                                  WS_OVERLAPPED, 0, 0, 1240, 440,
                                  NULL, NULL, inst, NULL);
    if (!parent) return false;
    g_edit = win_edit_create(parent, inst);
    if (!g_edit) return false;
    win_edit_set_headless(g_edit, true);
    MoveWindow(g_edit, 0, 0, 1184, 361, TRUE);
    SendMessageW(g_edit, WM_SIZE, 0, MAKELPARAM(1184, 361));
    done = true;
    return true;
}

/* ══════════════════════════════════════════════════════════════════════ */

UTEST(Edit, TypingBuildsLinesAndCoalescesUndo)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    send_char('h');
    send_char('i');
    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
    ASSERT_TRUE(line_is(0, "hi"));

    exec(BRED4CMD_UNDO, false);                  /* Ctrl+Z */
    ASSERT_TRUE(line_is(0, ""));
    ASSERT_EQ(0, cur_view().caret_col);

    exec(BRED4CMD_REDO, false);                  /* Ctrl+Shift+Z */
    ASSERT_TRUE(line_is(0, "hi"));
}

UTEST(Edit, BackspaceRemovesClusterAtomically)
{
    ASSERT_TRUE(env_ensure());
    open_text("\xE4\xBD\xA0\xE5\xA5\xBD");       /* 你好 */
    exec(BRED4CMD_LINE_END, false);
    ASSERT_EQ(6, cur_view().caret_col);
    exec(BRED4CMD_DELETE_BACK, false);
    ASSERT_TRUE(line_is(0, "\xE4\xBD\xA0"));
    ASSERT_EQ(3, cur_view().caret_col);
    exec(BRED4CMD_DELETE_BACK, false);
    ASSERT_TRUE(line_is(0, ""));
}

UTEST(Edit, AltBackspaceGoesThroughHotkeyTable)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    send_char('a');
    send_char('b');
    /* real Alt+Backspace arrives as WM_SYSKEYDOWN with KF_ALTDOWN */
    SendMessageW(g_edit, WM_SYSKEYDOWN, VK_BACK, (LPARAM)KF_ALTDOWN);
    ASSERT_TRUE(line_is(0, ""));
    SendMessageW(g_edit, WM_SYSKEYDOWN, VK_BACK, (LPARAM)KF_ALTDOWN);
    ASSERT_TRUE(line_is(0, ""));
    exec(BRED4CMD_REDO, false);                  /* Alt+Shift+Backspace twin */
    ASSERT_TRUE(line_is(0, "ab"));
}

UTEST(Edit, EnterOnMixedEolKeepsPasteEol)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\rxyz\nq");                     /* paste_eol = CR (first EOL) */
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_LEFT, false);             /* "a|b" */
    send_char(L'\r');
    /* head keeps [0,col) with paste_eol; the tail inherits CR */
    ASSERT_EQ(4, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "a"));
    ASSERT_TRUE(line_is(1, "b"));
    ASSERT_TRUE(line_is(2, "xyz"));
    ASSERT_TRUE(line_is(3, "q"));
    ASSERT_EQ((int)BRD_EOL_CR, (int)brd_doc_line(g_doc, 0)->eol);
    exec(BRED4CMD_UNDO, false);                  /* merge back */
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_TRUE(line_is(1, "xyz"));
}

UTEST(Edit, TabInsertsAndOutdentRemovesOneStep)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab");
    exec(BRED4CMD_LINE_END, false);              /* caret at "ab|" */
    send_char(L'\t');                            /* WM_CHAR without Shift */
    ASSERT_TRUE(line_is(0, "ab\t"));

    open_text("    indented");
    exec(BRED4CMD_OUTDENT, false);               /* real Shift+Tab */
    ASSERT_TRUE(line_is(0, "indented"));
    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "    indented"));

    open_text("\tkeep");
    exec(BRED4CMD_OUTDENT, false);
    ASSERT_TRUE(line_is(0, "keep"));
    exec(BRED4CMD_OUTDENT, false);
    ASSERT_TRUE(line_is(0, "keep"));             /* no leading indent: no-op */
}

UTEST(Edit, OverwriteReplacesClusterInOneUndo)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc");
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
    BrdView v = cur_view();
    ASSERT_TRUE(v.overwrite);
    send_char('X');
    ASSERT_TRUE(line_is(0, "Xbc"));
    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "abc"));
}

UTEST(Edit, CtrlYDeletesLineAndUndoesAsOne)
{
    ASSERT_TRUE(env_ensure());
    open_text("one\r\ntwo\r\nthree\r\nfour");
    exec(BRED4CMD_LINE_DOWN, false);             /* caret on row 1 */
    exec(BRED4CMD_DELETE_LINE, false);           /* Ctrl+Y */
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(1, "three"));
    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(4, g_doc->line_count);
    ASSERT_TRUE(line_is(1, "two"));
    ASSERT_TRUE(line_is(3, "four"));
}

UTEST(Edit, CtrlYWithSelectionDeletesCoveredRows)
{
    ASSERT_TRUE(env_ensure());
    open_text("one\r\ntwo\r\nthree\r\nfour");
    exec(BRED4CMD_LINE_DOWN, false);
    exec(BRED4CMD_LINE_START, false);            /* (1,0), anchor here */
    exec(BRED4CMD_LINE_DOWN, true);              /* extend to row 2 col 0 */
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(1, v.sel_row0);
    ASSERT_EQ(2, v.sel_row1);
    exec(BRED4CMD_DELETE_LINE, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "one"));
    ASSERT_TRUE(line_is(1, "four"));
    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(4, g_doc->line_count);
    ASSERT_TRUE(line_is(1, "two"));
    ASSERT_TRUE(line_is(2, "three"));
}

UTEST(Edit, StickyGoalCellSurvivesUpDown)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcdef\r\nx");
    click_at_cell(0, 5.5f);
    int col_at_caret = cur_view().caret_col;
    exec(BRED4CMD_LINE_DOWN, false);
    ASSERT_EQ(1, cur_view().caret_row);
    ASSERT_EQ(1, cur_view().caret_col);          /* "x" clamps to its len */
    exec(BRED4CMD_LINE_UP, false);
    ASSERT_EQ(0, cur_view().caret_row);
    ASSERT_EQ(col_at_caret, cur_view().caret_col);
}

UTEST(Edit, ShiftArrowsExtendAndPlainKeyCollapses)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcdef");
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(3, v.sel_col1);
    exec(BRED4CMD_CHAR_LEFT, false);             /* collapse IS the move */
    v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(0, v.caret_col);
}

UTEST(Edit, PlainArrowsOnSelectionCollapseExactlyToEdge)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcdef\r\nghijkl");
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);   /* caret col 2 */
    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);    /* sel 2..5, caret at 5 */
    exec(BRED4CMD_CHAR_LEFT, false);    /* no extra step past the edge */
    BrdView v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(2, v.caret_col);

    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);    /* sel 2..5 again */
    exec(BRED4CMD_CHAR_RIGHT, false);
    v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(5, v.caret_col);
}

UTEST(Edit, PlainArrowsOnLineEdgeSelectionStayPut)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc\r\ndef\r\nghi");
    exec(BRED4CMD_LINE_DOWN, false);    /* caret (1,0) */
    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);    /* "def" selected */
    exec(BRED4CMD_CHAR_LEFT, false);
    BrdView v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);

    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);    /* "def" selected again */
    exec(BRED4CMD_CHAR_RIGHT, false);
    v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(3, v.caret_col);
}

UTEST(Edit, UndoRestoresSelectionBeforeEdit)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc\r\ndef\r\nghi");
    exec(BRED4CMD_LINE_DOWN, false);
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);            /* caret on 'e' */
    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);             /* "ef", caret at col 3 */
    send_char('X');                              /* replaces the selection */
    ASSERT_TRUE(line_is(1, "dX"));
    ASSERT_FALSE(cur_view().has_selection);

    exec(BRED4CMD_UNDO, false);                  /* Ctrl+Z */
    ASSERT_TRUE(line_is(1, "def"));
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ((int)BRD_SEL_STREAM, (int)v.sel_mode);
    ASSERT_EQ(1, v.sel_row0);
    ASSERT_EQ(1, v.sel_col0);
    ASSERT_EQ(1, v.sel_row1);
    ASSERT_EQ(3, v.sel_col1);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(3, v.caret_col);                   /* as it was pre-edit */
    ASSERT_EQ(-1, v.caret_cell);

    exec(BRED4CMD_CHAR_LEFT, true);              /* extend from the anchor */
    v = cur_view();
    ASSERT_EQ(1, v.sel_row0);
    ASSERT_EQ(1, v.sel_col0);
    ASSERT_EQ(1, v.sel_row1);
    ASSERT_EQ(2, v.sel_col1);

    exec(BRED4CMD_CLEAR_SELECTION, false);
    exec(BRED4CMD_REDO, false);                  /* Ctrl+Shift+Z */
    ASSERT_TRUE(line_is(1, "dX"));
    v = cur_view();
    ASSERT_FALSE(v.has_selection);               /* post-edit state */
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(2, v.caret_col);   /* redo lands on the last op's caret
                                  * (pivot applies on undo only) */
}

UTEST(Edit, UndoRestoresBackwardSelectionCorner)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc\r\ndef\r\nghi");
    exec(BRED4CMD_LINE_DOWN, false);
    exec(BRED4CMD_LINE_END, false);              /* row 1, col 3 */
    exec(BRED4CMD_CHAR_LEFT, true);
    exec(BRED4CMD_CHAR_LEFT, true);              /* "ef", caret at col 1 */
    send_char('O');
    ASSERT_TRUE(line_is(1, "dO"));

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(1, "def"));
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(1, v.sel_row0);
    ASSERT_EQ(1, v.sel_col0);
    ASSERT_EQ(1, v.sel_row1);
    ASSERT_EQ(3, v.sel_col1);
    ASSERT_EQ(1, v.caret_col);                   /* LEFT corner restored */
}

UTEST(Edit, UndoRestoresRowSelectionAfterDeleteLine)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc\r\ndef\r\nghi\r\njkl");
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_LINE_DOWN, true);
    exec(BRED4CMD_LINE_DOWN, true);              /* rows 0..2, caret (2,0) */
    ASSERT_TRUE(cur_view().has_selection);

    exec(BRED4CMD_DELETE_LINE, false);           /* Ctrl+Y */
    ASSERT_TRUE(line_is(0, "jkl"));
    ASSERT_FALSE(cur_view().has_selection);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "abc"));
    ASSERT_TRUE(line_is(1, "def"));
    ASSERT_TRUE(line_is(2, "ghi"));
    ASSERT_TRUE(line_is(3, "jkl"));
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(2, v.sel_row1);
    ASSERT_EQ(0, v.sel_col1);
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
}

UTEST(Edit, TypingWithoutSelectionUndoKeepsNoSelection)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    send_char('h');
    send_char('i');                              /* coalesced to one entry */
    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, ""));
    BrdView v = cur_view();
    ASSERT_FALSE(v.has_selection);               /* fallback: stays clear */
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
}

UTEST(Edit, DragSelectsAcrossRowsAndCaptureLossKeepsIt)
{
    ASSERT_TRUE(env_ensure());
    open_text("one\r\ntwo");
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    (void)cw; (void)pr;
    int x0 = (int)pl;
    int y0 = (int)(pt + 0.5f * lh);
    int y1 = (int)(pt + 1.5f * lh);
    SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM((short)x0, (short)y0));
    SendMessageW(g_edit, WM_MOUSEMOVE, MK_LBUTTON,
                 MAKELPARAM((short)x0, (short)y1));
    SendMessageW(g_edit, WM_LBUTTONUP, 0, MAKELPARAM((short)x0, (short)y1));
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(1, v.sel_row1);

    SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM((short)x0, (short)y0));
    SendMessageW(g_edit, WM_MOUSEMOVE, MK_LBUTTON,
                 MAKELPARAM((short)x0, (short)y1));
    /* capture lost mid-drag (Alt+Tab et al): drag ends, selection stays */
    SendMessageW(g_edit, WM_CAPTURECHANGED, 0, 0);
    v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(1, v.sel_row1);
}

UTEST(Edit, DoubleClickSelectsWord)
{
    ASSERT_TRUE(env_ensure());
    open_text("foo bar");
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    (void)pr;
    int x = (int)(pl + 4.5f * cw);               /* inside "bar" */
    int y = (int)(pt + 0.5f * lh);
    SendMessageW(g_edit, WM_LBUTTONDBLCLK, 0, MAKELPARAM((short)x, (short)y));
    /* headless pane must never steal the system mouse capture */
    ASSERT_TRUE(GetCapture() == NULL);
    SendMessageW(g_edit, WM_LBUTTONUP, 0, MAKELPARAM((short)x, (short)y));
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(4, v.sel_col0);
    ASSERT_EQ(7, v.sel_col1);
    ASSERT_EQ(7, v.caret_col);
    (void)lh;
}

UTEST(Edit, BlockViaKeyboardCommandsAndTypingDropsIt)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcdef\r\nabc");
    click_at_cell(0, 2.5f);                      /* cell 2: int truncate keeps
                                                    leading edge → byte 2 */

    exec(BRED4CMD_BLOCK_CHAR_RIGHT, true);       /* corner → cell 3 */
    exec(BRED4CMD_BLOCK_LINE_DOWN, true);        /* corner → row 1 */
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(2, v.blk_c0);
    ASSERT_EQ(3, v.blk_c1);
    ASSERT_EQ(0, v.blk_r0);
    ASSERT_EQ(1, v.blk_r1);

    send_char('Z');                              /* drops to the caret */
    v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_TRUE(line_is(1, "abcZ"));             /* active corner = row 1 */
}

UTEST(Edit, ScrollbarThumbTrackUsesFullRange)
{
    env_ensure();
    doc_free();
    const uint32_t n = 70000;
    uint8_t *buf = (uint8_t *)malloc((size_t)n * 2 + 2);
    for (uint32_t i = 0; i < n; i++) {
        buf[i * 2] = 'a';
        buf[i * 2 + 1] = '\n';
    }
    buf[n * 2] = 0; buf[n * 2 + 1] = 0;
    g_pool = flo_pool_create(64, test_vmem_ops());
    g_file = brd_file_from_mem(buf, n * 2);
    g_doc  = brd_doc_from_file(g_file, g_pool);
    brd_grid_recompute_max_cells(g_doc);
    win_edit_set_doc(g_edit, g_doc);

    SCROLLINFO si;
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask  = SIF_ALL;
    GetScrollInfo(g_edit, SB_VERT, &si);
    ASSERT_TRUE(si.nMax > 32767);                /* range exceeds 16 bit */

    si.fMask  = SIF_POS | SIF_TRACKPOS;
    si.nPos = si.nTrackPos = 60000;
    SetScrollInfo(g_edit, SB_VERT, &si, TRUE);
    SendMessageW(g_edit, WM_VSCROLL, SB_THUMBTRACK, 0);
    ASSERT_EQ(60000, cur_view().v_scroll);
    SendMessageW(g_edit, WM_VSCROLL, SB_LINEDOWN, 0);
    ASSERT_EQ(60001, cur_view().v_scroll);

    doc_free();
}

UTEST(Edit, WheelAccumulatesHalfNotchesIntoOneStep)
{
    ASSERT_TRUE(env_ensure());
    doc_free();
    const int n = 40;
    const int width = 150;                       /* wider than the viewport */
    uint8_t *buf = (uint8_t *)malloc((size_t)n * (width + 1) + 2);
    for (int i = 0; i < n; i++) {
        memset(buf + (size_t)i * (width + 1), 'a', width);
        buf[(size_t)i * (width + 1) + width] = '\n';
    }
    buf[(size_t)n * (width + 1)] = 0;
    buf[(size_t)n * (width + 1) + 1] = 0;
    g_pool = flo_pool_create(8, test_vmem_ops());
    g_file = brd_file_from_mem(buf, (uint32_t)(n * (width + 1)));
    g_doc  = brd_doc_from_file(g_file, g_pool);
    brd_grid_recompute_max_cells(g_doc);
    win_edit_set_doc(g_edit, g_doc);

    send_wheel(0, -60);
    send_wheel(0, -60);                          /* two half-notches */
    int one_step = cur_view().v_scroll;
    ASSERT_TRUE(one_step > 0);

    SendMessageW(g_edit, WM_VSCROLL, SB_TOP, 0);
    send_wheel(0, -120);                         /* one whole notch */
    ASSERT_EQ(one_step, cur_view().v_scroll);

    /* Shift-wheel is horizontal: v_scroll must not move */
    send_wheel(MK_SHIFT, -120);
    ASSERT_EQ(one_step, cur_view().v_scroll);
    ASSERT_TRUE(cur_view().h_scroll > 0);

    doc_free();
}

UTEST(Edit, BlinkTimerTogglesCaret)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    SendMessageW(g_edit, WM_SETFOCUS, 0, 0);
    ASSERT_TRUE(cur_view().caret_visible);
    SendMessageW(g_edit, WM_TIMER, TIMER_BLINK, 0);
    ASSERT_FALSE(cur_view().caret_visible);
    SendMessageW(g_edit, WM_KILLFOCUS, 0, 0);
    ASSERT_FALSE(cur_view().caret_visible);
}

UTEST(Edit, ZoomKeepsScrollAndCaret)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcdef\r\nghijkl");
    click_at_cell(0, 3.5f);
    BrdView before = cur_view();
    send_wheel(MK_CONTROL, +120);
    send_wheel(MK_CONTROL, +120);
    BrdView after = cur_view();
    ASSERT_EQ(before.v_scroll, after.v_scroll);  /* cells survive the zoom */
    ASSERT_EQ(before.h_scroll, after.h_scroll);
    ASSERT_EQ(before.caret_col, after.caret_col);
    ASSERT_EQ(before.caret_row, after.caret_row);
}

UTEST(Edit, ScanTimerShrinksMaxCells)
{
    ASSERT_TRUE(env_ensure());
    open_text("aaaaaaaa\r\nb");
    brd_grid_recompute_max_cells(g_doc);
    ASSERT_EQ(8u, g_doc->max_cells);
    exec(BRED4CMD_LINE_DOWN, false);             /* row 1 */
    exec(BRED4CMD_LINE_END, false);
    for (int i = 0; i < 8; i++)
        exec(BRED4CMD_DELETE_BACK, false);       /* eats through the merge */
    /* edits DURING a pass keep the generous max (by design); finish the
     * pass, then one more delete re-arms from a clean version */
    for (int i = 0; i < 20 && g_doc->max_scan_active; i++)
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_DELETE_BACK, false);
    for (int i = 0; i < 20 && g_doc->max_scan_active; i++)
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
    ASSERT_TRUE(!g_doc->max_scan_active);
    ASSERT_EQ(brd_doc_line_len(g_doc, 0), g_doc->max_cells);
}

UTEST(Edit, CtrlASelectsAllAndCopies)
{
    ASSERT_TRUE(env_ensure());
    fake_clip_utf8("");          /* tests never touch the system clipboard */
    open_text("hello world");
    exec(BRED4CMD_SELECT_ALL, false);
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(11, v.sel_col1);

    exec(BRED4CMD_COPY, false);                  /* Ctrl+C */
    uint32_t clen = 0;
    uint8_t *c = win_edit_fake_clipboard_copy(&clen);
    ASSERT_TRUE(c != NULL);
    ASSERT_EQ((int64_t)clen, 11);
    ASSERT_TRUE(memcmp(c, "hello world", 11) == 0);
    free(c);
}

UTEST(Edit, PasteMultiLineIsOneUndoStep)
{
    ASSERT_TRUE(env_ensure());
    open_text("mega");

    fake_clip_utf8("aa\r\n\r\nbb");              /* a 3-line fake clip */

    exec(BRED4CMD_PASTE, false);
    /* paste at (0,0): piece 0 becomes the line, the original content
     * ("mega") lands after the last piece */
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "aa"));
    ASSERT_TRUE(line_is(1, ""));
    ASSERT_TRUE(line_is(2, "bbmega"));
    BrdView v = cur_view();
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(2, v.caret_col);   /* after "bb", before the displaced "mega" */

    /* ONE undo removes the whole pasted block; ONE redo re-applies it. */
    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "mega"));
    exec(BRED4CMD_REDO, false);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "aa"));
    ASSERT_TRUE(line_is(2, "bbmega"));
    v = cur_view();
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
}

UTEST(Edit, SelectAllCoversTrailingEmptyLine)
{
    ASSERT_TRUE(env_ensure());
    /* a file ending "\r\n\r\n" (1.hx shape): the index closes with the
     * empty unterminated line; select-all runs to its start, covering
     * the file's final EOL */
    open_text("ab\r\n\r\n");
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(2, ""));
    exec(BRED4CMD_SELECT_ALL, false);
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(2, v.sel_row1);           /* the trailing empty line */
    ASSERT_EQ(0, v.sel_col1);
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_EQ((int)BRD_SEL_STREAM, (int)v.sel_mode);

    /* copy takes both final EOLs; the trailing line adds no bytes */
    fake_clip_utf8("");
    exec(BRED4CMD_COPY, false);
    uint32_t clen = 0;
    uint8_t *c = win_edit_fake_clipboard_copy(&clen);
    ASSERT_TRUE(c != NULL);
    ASSERT_EQ((int64_t)clen, 6);
    ASSERT_TRUE(memcmp(c, "ab\r\n\r\n", 6) == 0);
    free(c);
}

UTEST(Edit, ShiftDownStepsThroughFinalEols)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\r\n\r\n");                    /* ab CRLF, "" CRLF, "" NONE */
    exec(BRED4CMD_LINE_END, false);
    BrdView v = cur_view();
    ASSERT_EQ(2, v.caret_col);
    exec(BRED4CMD_LINE_DOWN, true);
    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(1, v.caret_row);
    exec(BRED4CMD_LINE_DOWN, true);
    v = cur_view();
    ASSERT_EQ(2, v.caret_row);          /* the trailing empty line */
    ASSERT_EQ(0, v.caret_col);
    /* the extend leaves a selection: a Backspace under it would delete
     * the selection, so collapse to the bare caret first */
    exec(BRED4CMD_DOC_END, false);
    /* Backspace merges the empty line in: the line above inherits the
     * removed line's NONE terminator (the file loses its final EOL) */
    exec(BRED4CMD_DELETE_BACK, false);
    v = cur_view();
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_EQ((int)BRD_EOL_NONE, (int)brd_doc_line(g_doc, 1)->eol);
    /* Ctrl+Z restores the doc exactly, trailing line included */
    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)brd_doc_line(g_doc, 0)->eol);
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)brd_doc_line(g_doc, 1)->eol);
    ASSERT_EQ((int)BRD_EOL_NONE, (int)brd_doc_line(g_doc, 2)->eol);
    /* and the merge repeats: down to the unterminated single line */
    exec(BRED4CMD_DELETE_BACK, false);
    exec(BRED4CMD_DELETE_BACK, false);
    v = cur_view();
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
}

/* an unterminated file gains no trailing line: everything clamps to
 * the last row, Ctrl+End = its end */
UTEST(Edit, UnterminatedFileHasNoTrailingLine)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab");
    ASSERT_EQ(1, g_doc->line_count);
    exec(BRED4CMD_DOC_END, false);
    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
    exec(BRED4CMD_LINE_DOWN, true);
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_col);          /* bound jump, no row below */
    ASSERT_FALSE(v.has_selection);
}

UTEST(Edit, PasteSplitsLinesAndUndoesAsOne)
{
    ASSERT_TRUE(env_ensure());
    open_text("mid");

    fake_clip_utf8("AB\r\nCD");

    exec(BRED4CMD_PASTE, false);                 /* Ctrl+V */
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "AB"));
    ASSERT_TRUE(line_is(1, "CDmid"));
    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "mid"));
}

static void resize_edit(int w, int h)
{
    MoveWindow(g_edit, 0, 0, w, h, TRUE);
    SendMessageW(g_edit, WM_SIZE, 0, MAKELPARAM((int)w, (int)h));
}

/* A 300-cell line seen through a ~10-cell viewport: the row cache
 * slice must not leak its edges into caret math (End/Home bugs). */
static void open_narrow_long_line(void)
{
    static char long_line[301];
    memset(long_line, 'a', 300);
    long_line[300] = 0;
    open_text(long_line);
    brd_grid_recompute_max_cells(g_doc);   /* live app does this at open */
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    resize_edit((int)((float)pl + 10.4f * cw + (float)pr), 120);
}

UTEST(Edit, EndKeepsCaretVisibleHorizontally)
{
    ASSERT_TRUE(env_ensure());
    open_narrow_long_line();
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    RECT rc;
    GetClientRect(g_edit, &rc);
    exec(BRED4CMD_LINE_END, false);
    BrdView v = cur_view();
    ASSERT_EQ(300, v.caret_col);
    float bar_x = (float)pl + (300.0f - (float)v.h_scroll) * cw;
    ASSERT_TRUE((int)v.h_scroll > 0);
    ASSERT_TRUE(bar_x >= pl);
    ASSERT_TRUE(bar_x + 2.0f <= (float)rc.right - pr);
    resize_edit(1184, 361);
}

UTEST(Edit, EndThenHomeScrollsBackToStart)
{
    ASSERT_TRUE(env_ensure());
    open_narrow_long_line();
    exec(BRED4CMD_LINE_END, false);
    ASSERT_TRUE(cur_view().h_scroll > 0);
    exec(BRED4CMD_LINE_START, false);
    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_col);
    ASSERT_EQ(0, (int)v.h_scroll);
    /* repeated End/Home cycles must not drift through slice edges */
    for (int i = 0; i < 3; i++) {
        exec(BRED4CMD_LINE_END, false);
        exec(BRED4CMD_LINE_START, false);
    }
    v = cur_view();
    ASSERT_EQ(0, v.caret_col);
    ASSERT_EQ(0, (int)v.h_scroll);
    resize_edit(1184, 361);
}

/* Drag autoscroll: speed ramps over ~1s to the cap; WM_MOUSEMOVE must
 * advance the scroll too (a capture-flood starves WM_TIMER, and WM_TIMER
 * is even lower priority than WM_PAINT). Timings are real-time based;
 * sleep overshoots only grow the deltas. */
UTEST(Edit, AutoscrollRampsWithLimitAndSurvivesMouseFlood)
{
    ASSERT_TRUE(env_ensure());
    static char many[4 * 2000 + 1];
    for (int i = 0; i < 2000; i++) memcpy(many + 4 * i, "ab\r\n", 4);
    many[4 * 2000] = 0;
    open_text(many);

    int x = 200;
    RECT rc;
    GetClientRect(g_edit, &rc);
    int y_edge = (int)rc.bottom + 200;
    SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM(x, 100));
    SendMessageW(g_edit, WM_MOUSEMOVE, 0, MAKELPARAM(x, y_edge));
    int a0 = cur_view().v_scroll;

    int early = 0;
    for (int i = 0; i < 5; i++) {
        Sleep(50);
        SendMessageW(g_edit, WM_TIMER, TIMER_AUTOSCROLL, 0);
    }
    early = cur_view().v_scroll - a0;
    ASSERT_TRUE(early >= 2);

    for (int i = 0; i < 16; i++) {
        Sleep(50);
        SendMessageW(g_edit, WM_TIMER, TIMER_AUTOSCROLL, 0);
    }
    int late = cur_view().v_scroll - a0 - early;
    ASSERT_TRUE(late > early * 3);

    int c0 = cur_view().v_scroll;
    for (int i = 0; i < 8; i++) {
        Sleep(50);
        SendMessageW(g_edit, WM_MOUSEMOVE, 0, MAKELPARAM(x, y_edge));
    }
    ASSERT_TRUE(cur_view().v_scroll - c0 > 10);

    SendMessageW(g_edit, WM_LBUTTONUP, 0, 0);
    resize_edit(1184, 361);
}

UTEST(Edit, AutoscrollHorizontalRampsAndStopsInside)
{
    ASSERT_TRUE(env_ensure());
    static char line[2000 + 1];
    memset(line, 'a', 2000);
    line[2000] = 0;
    open_text(line);

    int y = 100;
    RECT rc;
    GetClientRect(g_edit, &rc);
    int x_edge = (int)rc.right + 200;
    SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM(100, y));
    SendMessageW(g_edit, WM_MOUSEMOVE, 0, MAKELPARAM(x_edge, y));
    int h0 = cur_view().h_scroll;

    int early = 0;
    for (int i = 0; i < 5; i++) {
        Sleep(50);
        SendMessageW(g_edit, WM_TIMER, TIMER_AUTOSCROLL, 0);
    }
    early = cur_view().h_scroll - h0;
    ASSERT_TRUE(early >= 2);

    for (int i = 0; i < 16; i++) {
        Sleep(50);
        SendMessageW(g_edit, WM_TIMER, TIMER_AUTOSCROLL, 0);
    }
    int late = cur_view().h_scroll - h0 - early;
    ASSERT_TRUE(late > early * 3);

    /* back inside the text area: the axis disarms, ticks become no-ops */
    SendMessageW(g_edit, WM_MOUSEMOVE, 0, MAKELPARAM(100, y));
    int c0 = cur_view().h_scroll;
    for (int i = 0; i < 8; i++) {
        Sleep(50);
        SendMessageW(g_edit, WM_TIMER, TIMER_AUTOSCROLL, 0);
    }
    ASSERT_EQ(c0, cur_view().h_scroll);

    SendMessageW(g_edit, WM_LBUTTONUP, 0, 0);
    resize_edit(1184, 361);
}

/* Del (Delete fwd) after Ctrl+A collapses to a single bulk range op:
 * one undo step restores the byte-exact document. */
UTEST(Edit, DeleteRangeAfterSelectAllSingleUndo)
{
    ASSERT_TRUE(env_ensure());
    open_text("one\r\ntwo\r\nthree");
    exec(BRED4CMD_SELECT_ALL, false);
    exec(BRED4CMD_DELETE_FWD, false);

    BrdView v = cur_view();
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, ""));
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(0, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "one"));
    ASSERT_TRUE(line_is(1, "two"));
    ASSERT_TRUE(line_is(2, "three"));
    v = cur_view();
    ASSERT_TRUE(v.has_selection);

    exec(BRED4CMD_REDO, false);
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, ""));
}

/* Dragging into the gutter with h_scroll > 0 used to map the cursor
 * to columns "under the gutter": the caret (and the selection edge)
 * was painted right of the gutter, inside it. The mouse x must clamp
 * to the text area, so the caret glues to the left visible edge. */
UTEST(Edit, AutoscrollLeftCaretStaysInsideTextArea)
{
    ASSERT_TRUE(env_ensure());
    static char line[2000 + 1];
    memset(line, 'a', 2000);
    line[2000] = 0;
    open_text(line);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    int y = 100;

    SendMessageW(g_edit, WM_HSCROLL, MAKEWPARAM(SB_PAGERIGHT, 0), 0);
    int h0 = (int)cur_view().h_scroll;
    ASSERT_TRUE(h0 > 0);

    SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM((int)pl + 40, y));
    SendMessageW(g_edit, WM_MOUSEMOVE, 0, MAKELPARAM((int)pl - 20, y));
    BrdView v = cur_view();
    ASSERT_EQ(h0, (int)v.h_scroll);
    ASSERT_EQ(h0, v.caret_col);

    for (int i = 0; i < 5; i++) {
        Sleep(50);
        SendMessageW(g_edit, WM_TIMER, TIMER_AUTOSCROLL, 0);
        v = cur_view();
        ASSERT_TRUE(v.caret_col >= (int)v.h_scroll);
    }
    ASSERT_TRUE((int)cur_view().h_scroll < h0);

    SendMessageW(g_edit, WM_LBUTTONUP, 0, 0);
    resize_edit(1184, 361);
}

UTEST(Edit, BlockAutoscrollLeftCaretStaysInside)
{
    ASSERT_TRUE(env_ensure());
    static char line[2000 + 1];
    memset(line, 'a', 2000);
    line[2000] = 0;
    open_text(line);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    int y = 100;

    SendMessageW(g_edit, WM_HSCROLL, MAKEWPARAM(SB_PAGERIGHT, 0), 0);
    int h0 = (int)cur_view().h_scroll;
    ASSERT_TRUE(h0 > 0);

    BYTE keys[256];
    memset(keys, 0, sizeof(keys));
    keys[VK_MENU] = 0x80;
    SetKeyboardState(keys);   /* the Alt-drag branch reads GetKeyState */
    SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM((int)pl + 40, y));
    memset(keys, 0, sizeof(keys));
    SetKeyboardState(keys);
    SendMessageW(g_edit, WM_MOUSEMOVE, 0, MAKELPARAM((int)pl - 20, y));
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(h0, (int)v.caret_cell);

    for (int i = 0; i < 5; i++) {
        Sleep(50);
        SendMessageW(g_edit, WM_TIMER, TIMER_AUTOSCROLL, 0);
        v = cur_view();
        ASSERT_TRUE(v.caret_cell >= (int)v.h_scroll);
    }
    ASSERT_TRUE((int)cur_view().h_scroll < h0);

    SendMessageW(g_edit, WM_LBUTTONUP, 0, 0);
    resize_edit(1184, 361);
}

UTEST(Edit, AutoscrollVerticalCaretStaysInside)
{
    ASSERT_TRUE(env_ensure());
    static char many[4 * 2000 + 1];
    for (int i = 0; i < 2000; i++) memcpy(many + 4 * i, "ab\r\n", 4);
    many[4 * 2000] = 0;
    open_text(many);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    RECT rc;
    GetClientRect(g_edit, &rc);
    int32_t vrows = (int32_t)(((float)rc.bottom - pt) / lh);
    ASSERT_TRUE(vrows >= 2);

    int x = 200;
    int y_edge = (int)rc.bottom + 200;
    SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM(x, 100));
    SendMessageW(g_edit, WM_MOUSEMOVE, 0, MAKELPARAM(x, y_edge));
    BrdView v = cur_view();
    ASSERT_TRUE(v.caret_row >= v.v_scroll);
    ASSERT_TRUE(v.caret_row < v.v_scroll + vrows);

    for (int i = 0; i < 5; i++) {
        Sleep(50);
        SendMessageW(g_edit, WM_TIMER, TIMER_AUTOSCROLL, 0);
        v = cur_view();
        ASSERT_TRUE(v.caret_row >= v.v_scroll);
        ASSERT_TRUE(v.caret_row < v.v_scroll + vrows);
    }

    SendMessageW(g_edit, WM_LBUTTONUP, 0, 0);
    v = cur_view();
    ASSERT_TRUE(v.caret_row >= v.v_scroll);
    ASSERT_TRUE(v.caret_row < v.v_scroll + vrows);
    resize_edit(1184, 361);
}

UTEST(Edit, CtrlBackspaceDoesNotLeakControlChar)
{
    ASSERT_TRUE(env_ensure());
    open_text("one\r\ntwo three four");
    exec(BRED4CMD_LINE_DOWN, false);
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_DELETE_WORD_BACK, false);
    ASSERT_TRUE(line_is(1, "two three "));

    /* Windows follows the KEYDOWN with WM_CHAR 0x7F for Ctrl+Backspace;
     * typing it used to insert an invisible DEL byte — the caret then
     * looked stuck at the same spot and the undo stack grew a matching
     * insert op per press. */
    SendMessageW(g_edit, WM_CHAR, 0x7F, 0);
    ASSERT_TRUE(line_is(1, "two three "));
    ASSERT_EQ(1, g_doc->hist.count);             /* no stray insert op */
}

UTEST(Edit, CtrlBackspaceDeletesOneWordRun)
{
    ASSERT_TRUE(env_ensure());
    open_text("foo bar baz");
    click_at_cell(0, 7.5f);                      /* after "bar" */
    exec(BRED4CMD_DELETE_WORD_BACK, false);
    ASSERT_TRUE(line_is(0, "foo  baz"));
    ASSERT_EQ(4, cur_view().caret_col);
    exec(BRED4CMD_DELETE_WORD_BACK, false);      /* the space run */
    ASSERT_TRUE(line_is(0, "foo baz"));
    ASSERT_EQ(3, cur_view().caret_col);
    exec(BRED4CMD_DELETE_WORD_BACK, false);
    ASSERT_TRUE(line_is(0, " baz"));
    ASSERT_EQ(0, cur_view().caret_col);
    exec(BRED4CMD_DELETE_WORD_BACK, false);      /* at (0,0): no-op */
    ASSERT_TRUE(line_is(0, " baz"));
    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "foo bar baz"));
}

UTEST(Edit, CtrlDeleteDeletesWordAndMerges)
{
    ASSERT_TRUE(env_ensure());
    open_text("foo bar");
    exec(BRED4CMD_DELETE_WORD_FWD, false);       /* "foo" */
    ASSERT_TRUE(line_is(0, " bar"));
    ASSERT_EQ(0, cur_view().caret_col);
    exec(BRED4CMD_DELETE_WORD_FWD, false);       /* the space run */
    ASSERT_TRUE(line_is(0, "bar"));
    exec(BRED4CMD_DELETE_WORD_FWD, false);
    ASSERT_TRUE(line_is(0, ""));

    open_text("foo\r\nbar");
    exec(BRED4CMD_LINE_END, false);              /* (0,3) */
    exec(BRED4CMD_DELETE_WORD_FWD, false);       /* EOL edge: merge */
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "foobar"));
    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(1, "bar"));

    exec(BRED4CMD_LINE_DOWN, false);             /* sticky goal 3 → (1,3) */
    ASSERT_EQ(1, cur_view().caret_row);
    exec(BRED4CMD_DELETE_WORD_BACK, false);      /* deletes "bar" itself */
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(1, ""));
    exec(BRED4CMD_DELETE_WORD_BACK, false);      /* (1,0): merges upward */
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "foo"));
    ASSERT_EQ(3, cur_view().caret_col);
}

UTEST(Edit, ScreenTopBottomJumpsToViewportEdges)
{
    ASSERT_TRUE(env_ensure());
    static char many[200 * 3 + 1];
    memset(many, 0, sizeof(many));
    for (int i = 0; i < 200; i++) memcpy(many + 3 * i, "x\r\n", 3);
    open_text(many);

    SCROLLINFO si;
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask  = SIF_POS | SIF_TRACKPOS;
    si.nPos = si.nTrackPos = 50;
    SetScrollInfo(g_edit, SB_VERT, &si, TRUE);
    SendMessageW(g_edit, WM_VSCROLL, SB_THUMBTRACK, 0);
    ASSERT_EQ(50, cur_view().v_scroll);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    RECT rc;
    GetClientRect(g_edit, &rc);
    int rows = (int)(((float)rc.bottom - pt) / lh);
    if (rows < 1) rows = 1;
    (void)cw; (void)pl; (void)pr;

    exec(BRED4CMD_SCREEN_BOTTOM, false);
    BrdView v = cur_view();
    ASSERT_EQ(50 + rows - 1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    exec(BRED4CMD_SCREEN_TOP, false);
    v = cur_view();
    ASSERT_EQ(50, v.caret_row);
    ASSERT_EQ(0, v.caret_col);

    exec(BRED4CMD_SCREEN_BOTTOM, true);          /* Shift = stream extend */
    v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(50, v.sel_row0);
    ASSERT_EQ(50 + rows - 1, v.sel_row1);
}

UTEST(Edit, ScrollKeysLeaveTheCaretAlone)
{
    ASSERT_TRUE(env_ensure());
    static char many[200 * 3 + 1];
    memset(many, 0, sizeof(many));
    for (int i = 0; i < 200; i++) memcpy(many + 3 * i, "x\r\n", 3);
    open_text(many);

    exec(BRED4CMD_SCROLL_LINE_DOWN, false);
    BrdView v = cur_view();
    ASSERT_EQ(1, v.v_scroll);
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(0, v.caret_col);

    exec(BRED4CMD_SCROLL_PAGE_DOWN, false);
    ASSERT_TRUE(cur_view().v_scroll > 2);
    for (int i = 0; i < 50; i++) exec(BRED4CMD_SCROLL_PAGE_DOWN, false);
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    RECT rc;
    GetClientRect(g_edit, &rc);
    int rows = (int)(((float)rc.bottom - pt) / lh);
    if (rows < 1) rows = 1;
    ASSERT_EQ(g_doc->line_count - rows + 3, cur_view().v_scroll);  /* clamp */
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(0, v.caret_col);

    exec(BRED4CMD_SCROLL_PAGE_UP, false);
    ASSERT_TRUE(cur_view().v_scroll < g_doc->line_count);

    /* Alt+Left via the hotkey table scrolls horizontally */
    open_narrow_long_line();
    exec(BRED4CMD_LINE_END, false);
    int h0 = (int)cur_view().h_scroll;
    ASSERT_TRUE(h0 > 0);
    SendMessageW(g_edit, WM_SYSKEYDOWN, VK_LEFT, (LPARAM)KF_ALTDOWN);
    ASSERT_EQ(h0 - 1, (int)cur_view().h_scroll);
    exec(BRED4CMD_SCROLL_CHAR_RIGHT, false);
    ASSERT_EQ(h0, (int)cur_view().h_scroll);
    v = cur_view();
    ASSERT_EQ(300, v.caret_col);
    resize_edit(1184, 361);
}

UTEST(Edit, AltArrowsScrollAllAxesAltShiftUpSteersBlock)
{
    ASSERT_TRUE(env_ensure());
    static char many[200 * 3 + 1];
    memset(many, 0, sizeof(many));
    for (int i = 0; i < 200; i++) memcpy(many + 3 * i, "x\r\n", 3);
    open_text(many);
    exec(BRED4CMD_LINE_DOWN, false);
    exec(BRED4CMD_SCROLL_LINE_DOWN, false);
    exec(BRED4CMD_SCROLL_LINE_DOWN, false);     /* caret (1,0), v_scroll 2 */
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    SendMessageW(g_edit, WM_SYSKEYDOWN, VK_UP, (LPARAM)KF_ALTDOWN);
    v = cur_view();
    ASSERT_EQ(1, (int)v.v_scroll);              /* Alt+Up scrolls, caret stays */
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_FALSE(v.has_selection);

    BYTE keys[256] = {0};
    keys[VK_SHIFT] = 0x80;
    keys[VK_MENU]  = 0x80;
    SetKeyboardState(keys);
    SendMessageW(g_edit, WM_SYSKEYDOWN, VK_UP, (LPARAM)KF_ALTDOWN);
    memset(keys, 0, sizeof(keys));
    SetKeyboardState(keys);
    v = cur_view();
    ASSERT_EQ((int)BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, (int)v.v_scroll);              /* corner row revealed */
    ASSERT_EQ(0, v.caret_row);                  /* active corner moved up */
    ASSERT_EQ(0, v.caret_col);

    int h0 = (int)v.h_scroll;
    keys[VK_SHIFT] = 0x80;
    keys[VK_MENU]  = 0x80;
    SetKeyboardState(keys);
    SendMessageW(g_edit, WM_SYSKEYDOWN, VK_RIGHT, (LPARAM)KF_ALTDOWN);
    v = cur_view();
    ASSERT_EQ(1, v.blk_c1);                     /* corner widened right */
    ASSERT_EQ(0, v.blk_c0);
    ASSERT_EQ(1, v.caret_col);
    ASSERT_EQ(h0, (int)v.h_scroll);             /* steer does not scroll */

    SendMessageW(g_edit, WM_SYSKEYDOWN, VK_LEFT, (LPARAM)KF_ALTDOWN);
    SendMessageW(g_edit, WM_SYSKEYDOWN, VK_LEFT, (LPARAM)KF_ALTDOWN);
    memset(keys, 0, sizeof(keys));
    SetKeyboardState(keys);
    v = cur_view();
    ASSERT_EQ(0, v.blk_c0);                     /* clamped, never negative */
    ASSERT_EQ(0, v.blk_c1);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_TRUE(v.has_selection);               /* rows 0..1 stay selected */
    ASSERT_EQ(1, v.blk_r1);
}
/* ── two panes on one document (split, M4) ─────────────────────────── */

static BrdView cur_view_p(HWND edit)
{
    BrdView v;
    win_edit_debug_view(edit, &v);
    return v;
}

static void exec_p(HWND edit, WinEditCmd cmd, bool extend)
{
    win_edit_exec_command(edit, cmd, extend);
}

static void click_at_cell_p(HWND edit, int row, float cell)
{
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    (void)pr;
    int x = (int)(pl + cell * cw);
    int y = (int)(pt + ((float)row + 0.5f) * lh);
    SendMessageW(edit, WM_LBUTTONDOWN, 0, MAKELPARAM((short)x, (short)y));
    SendMessageW(edit, WM_LBUTTONUP, 0, MAKELPARAM((short)x, (short)y));
}

static bool env_ensure2(void)
{
    if (!env_ensure()) return false;
    if (g_edit2) return true;
    g_edit2 = win_edit_create(GetParent(g_edit), GetModuleHandleW(NULL));
    if (!g_edit2) return false;
    win_edit_set_headless(g_edit2, true);
    MoveWindow(g_edit2, 0, 320, 1184, 100, TRUE);
    SendMessageW(g_edit2, WM_SIZE, 0, MAKELPARAM(1184, 100));
    if (g_doc) win_edit_set_doc(g_edit2, g_doc);
    return true;
}

UTEST(Edit, SplitSiblingCaretShiftsWithTyping)
{
    ASSERT_TRUE(env_ensure2());
    open_text("1234567890\nabcdefghij\n");

    click_at_cell_p(g_edit2, 1, 5.0f);          /* sibling parked at (1,5) */
    click_at_cell_p(g_edit, 1, 0.0f);           /* editor at (1,0) */
    send_char('X');
    BrdView v = cur_view_p(g_edit2);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(6, v.caret_col);

    exec(BRED4CMD_DELETE_BACK, false);          /* the 'X' goes away */
    v = cur_view_p(g_edit2);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(5, v.caret_col);
    ASSERT_EQ(0, (int)v.has_selection);
}

UTEST(Edit, SplitSiblingCaretEnterAndMerge)
{
    ASSERT_TRUE(env_ensure2());
    open_text("1234\nabcdefg\n");

    click_at_cell_p(g_edit2, 1, 5.0f);
    click_at_cell_p(g_edit, 1, 2.0f);           /* between b and c */
    send_char('\r');
    BrdView v = cur_view_p(g_edit2);
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(3, v.caret_col);
    ASSERT_TRUE(line_is(2, "cdefg"));

    exec(BRED4CMD_DELETE_BACK, false);          /* back at (2,0): merges */
    v = cur_view_p(g_edit2);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(5, v.caret_col);
    ASSERT_TRUE(line_is(1, "abcdefg"));
}

UTEST(Edit, SplitSiblingSelectionEatenWhole)
{
    ASSERT_TRUE(env_ensure2());
    open_text("aaaa\nBBBBBBBBBB\ncccc\n");

    click_at_cell_p(g_edit2, 1, 3.0f);
    exec_p(g_edit2, BRED4CMD_CHAR_RIGHT, true);
    exec_p(g_edit2, BRED4CMD_CHAR_RIGHT, true);
    exec_p(g_edit2, BRED4CMD_CHAR_RIGHT, true);
    exec_p(g_edit2, BRED4CMD_CHAR_RIGHT, true);
    BrdView v = cur_view_p(g_edit2);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(3, v.sel_col0);
    ASSERT_EQ(7, v.sel_col1);

    click_at_cell_p(g_edit, 1, 3.0f);           /* editor spans the same */
    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_DELETE_FWD, false);

    v = cur_view_p(g_edit2);
    ASSERT_FALSE(v.has_selection);              /* eaten whole, flag off */
    ASSERT_EQ(3, v.caret_col);
}

UTEST(Edit, SplitSiblingSelectionWidenedByInsert)
{
    ASSERT_TRUE(env_ensure2());
    open_text("abcdefgh\n");

    click_at_cell_p(g_edit2, 0, 2.0f);
    exec_p(g_edit2, BRED4CMD_CHAR_RIGHT, true);
    exec_p(g_edit2, BRED4CMD_CHAR_RIGHT, true);
    BrdView v = cur_view_p(g_edit2);
    ASSERT_EQ(2, v.sel_col0);
    ASSERT_EQ(4, v.sel_col1);

    click_at_cell_p(g_edit, 0, 3.0f);           /* inside the sibling span */
    send_char('Q');
    v = cur_view_p(g_edit2);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(2, v.sel_col0);
    ASSERT_EQ(5, v.sel_col1);
}

UTEST(Edit, SplitSiblingUndoGroupRange)
{
    ASSERT_TRUE(env_ensure2());
    open_text("l0\nl1\nl2\nl3\nl4\n");

    click_at_cell_p(g_edit2, 3, 0.0f);          /* a visible row */
    exec_p(g_edit2, BRED4CMD_LINE_DOWN, false); /* sibling caret at (4,0) */
    click_at_cell_p(g_edit, 1, 0.0f);
    exec(BRED4CMD_DOC_END, true);               /* select to EOF */
    exec(BRED4CMD_DELETE_FWD, false);           /* lines 1..4 gone */

    BrdView v = cur_view_p(g_edit2);
    /* inside the deleted range → (1,0); the doc keeps its two rows
     * ("l0" + the trailing empty line), so no clamp is needed yet */
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_EQ(2, g_doc->line_count);

    exec(BRED4CMD_UNDO, false);                 /* 6 rows back */
    v = cur_view_p(g_edit2);
    /* known v1 limitation: the eaten sibling caret does not come back;
     * the undo-insert rides it to the far edge of the restored range */
    ASSERT_EQ(5, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_TRUE(line_is(4, "l4"));

    exec(BRED4CMD_REDO, false);
    v = cur_view_p(g_edit2);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_EQ(2, g_doc->line_count);
}

UTEST(Edit, SplitSiblingScrollStaysAndClamps)
{
    ASSERT_TRUE(env_ensure2());
    open_text("r0\nr1\nr2\nr3\nr4\nr5\nr6\nr7\nr8\nr9\n"
              "r10\nr11\nr12\nr13\nr14\nr15\nr16\nr17\nr18\nr19\n");

    for (int i = 0; i < 60; i++)                 /* scroll to the cap */
        exec_p(g_edit2, BRED4CMD_SCROLL_LINE_DOWN, false);
    BrdView v = cur_view_p(g_edit2);
    int parked = (int)v.v_scroll;
    ASSERT_TRUE(parked > 0);

    click_at_cell_p(g_edit, 0, 0.0f);
    send_char('X');                             /* edit above the viewport */
    v = cur_view_p(g_edit2);
    ASSERT_EQ((int64_t)parked, v.v_scroll);     /* sibling stays put */

    exec(BRED4CMD_DOC_END, false);              /* the empty trailing row */
    exec(BRED4CMD_LINE_UP, false);              /* last real row, "r19" */
    exec(BRED4CMD_DELETE_LINE, false);          /* one line less */
    v = cur_view_p(g_edit2);
    ASSERT_EQ((int64_t)(parked - 1), v.v_scroll); /* clamped in place */
}

UTEST(Edit, SplitSiblingBlockDropsOnEdit)
{
    ASSERT_TRUE(env_ensure2());
    open_text("abcdefg\nhijklmn\n");

    click_at_cell_p(g_edit2, 0, 2.0f);
    exec_p(g_edit2, BRED4CMD_BLOCK_CHAR_RIGHT, true);
    exec_p(g_edit2, BRED4CMD_BLOCK_LINE_DOWN, true);
    BrdView v = cur_view_p(g_edit2);
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);

    click_at_cell_p(g_edit, 1, 2.0f);
    send_char('Q');
    v = cur_view_p(g_edit2);
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ((int64_t)-1, v.caret_cell);
}

UTEST(Edit, SplitKeyboardFocusRevealsPulledCaret)
{
    ASSERT_TRUE(env_ensure2());
    open_text("00\n11\n22\n33\n44\n55\n66\n77\n");

    click_at_cell_p(g_edit2, 3, 0.0f);          /* sibling at (3,0) */
    click_at_cell_p(g_edit, 3, 0.0f);           /* editor at (3,0) */
    for (int i = 0; i < 4; i++)
        send_char('\r');                        /* sibling rides to (7,0) */
    BrdView v = cur_view_p(g_edit2);
    ASSERT_EQ(7, v.caret_row);
    ASSERT_EQ(0, (int)v.v_scroll);              /* sibling did not jump */

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit2, g_doc, &cw, &lh, &pl, &pt, &pr);
    (void)cw; (void)pl; (void)pr;
    RECT rc2;
    GetClientRect(g_edit2, &rc2);
    int rows = (int)(((float)rc2.bottom - pt) / lh);
    if (rows < 1) rows = 1;

    SendMessageW(g_edit2, WM_SETFOCUS, 0, 0);   /* keyboard activation */
    v = cur_view_p(g_edit2);                    /* reveals the caret */
    ASSERT_TRUE(v.caret_row >= v.v_scroll);
    ASSERT_TRUE(v.caret_row < v.v_scroll + rows);
    SendMessageW(g_edit2, WM_KILLFOCUS, 0, 0);
}

UTEST(Edit, SplitCopyViewHandsOverFullState)
{
    ASSERT_TRUE(env_ensure2());
    open_text("r0\nr1\nr2\nr3\nr4\nr5\nr6\nr7\nr8\nr9\n"
              "r10\nr11\nr12\nr13\nr14\nr15\nr16\nr17\nr18\nr19\n");

    exec_p(g_edit2, BRED4CMD_TOGGLE_OVERWRITE, false); /* dst keeps its own */
    click_at_cell_p(g_edit, 3, 1.0f);
    exec(BRED4CMD_DOC_END, true);               /* stream selection to EOF */
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);

    win_edit_copy_view(g_edit2, g_edit);        /* the reveal hand-over   */
    BrdView s = cur_view_p(g_edit2);
    ASSERT_TRUE(s.overwrite);
    ASSERT_EQ((int64_t)v.v_scroll, (int64_t)s.v_scroll);
    ASSERT_EQ((int64_t)v.h_scroll, (int64_t)s.h_scroll);
    ASSERT_EQ((int64_t)v.caret_row, (int64_t)s.caret_row);
    ASSERT_EQ((int64_t)v.caret_col, (int64_t)s.caret_col);
    ASSERT_TRUE(s.has_selection);
    ASSERT_EQ((int64_t)v.sel_row0, (int64_t)s.sel_row0);
    ASSERT_EQ((int64_t)v.sel_col0, (int64_t)s.sel_col0);
    ASSERT_EQ((int64_t)v.sel_row1, (int64_t)s.sel_row1);
    ASSERT_EQ((int64_t)v.sel_col1, (int64_t)s.sel_col1);
}

UTEST(Edit, SplitCopyViewFollowsSelectionOff)
{
    ASSERT_TRUE(env_ensure2());
    open_text("abc\ndef\n");

    click_at_cell_p(g_edit, 0, 0.0f);
    exec(BRED4CMD_LINE_END, true);              /* selected "abc"         */
    ASSERT_TRUE(cur_view().has_selection);
    win_edit_copy_view(g_edit2, g_edit);
    ASSERT_TRUE(cur_view_p(g_edit2).has_selection);

    exec(BRED4CMD_CLEAR_SELECTION, false);
    ASSERT_FALSE(cur_view().has_selection);
    BrdView v = cur_view();
    win_edit_copy_view(g_edit2, g_edit);
    BrdView s = cur_view_p(g_edit2);
    ASSERT_FALSE(s.has_selection);
    ASSERT_EQ((int64_t)v.caret_row, (int64_t)s.caret_row);
    ASSERT_EQ((int64_t)v.caret_col, (int64_t)s.caret_col);
}

/* undo restore of a deleted >64K row (sample_minified.js shape: rows "" +
 * 70000 'x') must regrow the shrunken max_cells through its piece bumps
 * and re-reveal the end-of-row caret it restores. */
static void pump_max_scan(HWND edit)
{
    for (int k = 0; k < 200 && g_doc->max_scan_active; k++)
        SendMessageW(edit, WM_TIMER, TIMER_SCAN, 0);
}

static void open_mega_split(void)
{
    static char big[70010];
    memset(big, 'x', 70000);
    big[70000] = 0;
    open_text(big);
    send_char('\r');                            /* rows: "" + 70000 'x'   */
    pump_max_scan(g_edit);
}

UTEST(Edit, UndoRestoredMegaLineReveals)
{
    ASSERT_TRUE(env_ensure());
    open_mega_split();

    exec(BRED4CMD_LINE_END, false);             /* caret (1,70000) deep h */
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(70000, v.caret_col);
    int deep_h = (int)v.h_scroll;

    exec(BRED4CMD_LINE_START, false);           /* h back to 0            */
    exec(BRED4CMD_LINE_UP, false);              /* (0,0)                  */
    exec(BRED4CMD_LINE_DOWN, true);             /* sel 0:0-1:0            */
    exec(BRED4CMD_LINE_DOWN, true);             /* caret (1,70000), sel all */
    exec(BRED4CMD_DELETE_FWD, false);
    pump_max_scan(g_edit);                      /* the shrink publishes   */
    v = cur_view();
    ASSERT_EQ(0, (int)v.h_scroll);
    ASSERT_TRUE((int)g_doc->max_cells < 70000);

    exec(BRED4CMD_UNDO, false);                 /* restore rows + sel     */
    pump_max_scan(g_edit);
    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(70000, v.caret_col);
    ASSERT_TRUE(v.has_selection);
    ASSERT_TRUE((int)g_doc->max_cells >= 70000); /* not stuck on the max  */
    ASSERT_EQ(deep_h, (int)v.h_scroll);          /* and revealed          */
}

UTEST(Edit, UndoRestoredMegaLineRevealsAfterCopy)
{
    ASSERT_TRUE(env_ensure2());
    open_mega_split();
    SendMessageW(g_edit2, WM_SETFOCUS, 0, 0);   /* pane 1 takes focus     */

    exec(BRED4CMD_LINE_END, false);             /* pane 0 at the row end  */
    win_edit_copy_view(g_edit2, g_edit);        /* the split hand-over    */
    exec_p(g_edit2, BRED4CMD_LINE_START, false);
    exec_p(g_edit2, BRED4CMD_LINE_UP, false);   /* (0,0)                  */
    exec_p(g_edit2, BRED4CMD_LINE_DOWN, true);  /* sel 0:0-1:0            */
    exec_p(g_edit2, BRED4CMD_LINE_DOWN, true);  /* (1,70000): the reveal  */
    BrdView v = cur_view_p(g_edit2);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(70000, v.caret_col);
    int deep_h = (int)v.h_scroll;

    exec_p(g_edit2, BRED4CMD_DELETE_FWD, false);
    pump_max_scan(g_edit2);
    v = cur_view_p(g_edit2);
    ASSERT_EQ(0, (int)v.h_scroll);
    ASSERT_TRUE((int)g_doc->max_cells < 70000);

    exec_p(g_edit2, BRED4CMD_UNDO, false);
    pump_max_scan(g_edit2);
    v = cur_view_p(g_edit2);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(70000, v.caret_col);
    ASSERT_TRUE((int)g_doc->max_cells >= 70000);
    ASSERT_EQ(deep_h, (int)v.h_scroll);
}

/* sample_mega.json repro: a >64K single-line clip pasted at the end of a
 * NON-argmax line. The provisional max_cells (inserted cells only) must
 * park the caret off-clip at first, and the scan publish must scroll it
 * back (BRED4WM_SCAN_PUBLISHED reveal); Left at the line end must step
 * exactly one cluster, not to the drawn window's edge. */
UTEST(Edit, SplitPasteMegaClipRevealsAfterScanPublish)
{
    ASSERT_TRUE(env_ensure2());
    static char clip[70001];
    memset(clip, 'a', 70000);
    clip[70000] = 0;
    fake_clip_utf8(clip);

    char src[128];
    memset(src, 'x', 60);
    src[60] = '\n';                             /* argmax row 0 (60 cells) */
    memset(src + 61, 'y', 44);
    src[105] = '\n';                            /* row 1: 44 cells */
    src[106] = 0;
    open_text(src);

    click_at_cell_p(g_edit, 1, 44.0f);          /* line-2 end, pane focused */
    SendMessageW(g_edit, WM_SETFOCUS, 0, 0);
    ASSERT_EQ(1, cur_view().caret_row);
    ASSERT_EQ(44, cur_view().caret_col);

    exec(BRED4CMD_PASTE, false);
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(44 + 70000, v.caret_col);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    RECT rc;
    GetClientRect(g_edit, &rc);
    int cells = (int)(((float)rc.right - pl - pr) / cw) + 1;
    ASSERT_TRUE(cells > 4);

    /* the reveal parked: max_cells was still the insert-only bound */
    v = cur_view();
    ASSERT_TRUE(v.h_scroll > 0);
    ASSERT_TRUE((float)v.caret_col >= (float)v.h_scroll + (float)cells);

    /* finish the pass; the publish re-reveals the focused pane */
    for (int i = 0; i < 20 && g_doc->max_scan_active; i++)
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
    ASSERT_TRUE(!g_doc->max_scan_active);

    v = cur_view();
    ASSERT_EQ(44 + 70000, g_doc->max_cells);    /* exact: prefix counted   */
    ASSERT_EQ(44 + 70000 - cells + 2, v.h_scroll); /* settled at cells−2 */
    ASSERT_TRUE((float)v.caret_col < (float)v.h_scroll + (float)cells);

    exec(BRED4CMD_CHAR_LEFT, false);
    v = cur_view();
    ASSERT_EQ(44 + 70000 - 1, v.caret_col);     /* one cluster, not −45 */
    ASSERT_TRUE((float)v.caret_col < (float)v.h_scroll + (float)cells);

    fake_clip_utf8("");
}

/* Vertical moves are integer-cell (int32 goal): a goal that lands inside
 * a wide char resolves by the CELL midpoint (2*(cell-first) vs cells) —
 * the same landing as the click's half rule, no pixel math involved. */
UTEST(Edit, UpDownWideCharLandsByCellCenter)
{
    ASSERT_TRUE(env_ensure());
    open_text("\xE4\xBD\xA0\xE5\xA5\xBD" "a\nx\n"); /* 你好a / x */

    click_at_cell(0, 3.5f);        /* right half of 好: after it -> caret 6 */
    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(6, v.caret_col);

    exec(BRED4CMD_LINE_DOWN, false);   /* goal 4 vs "x": clamps to its end */
    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(1, v.caret_col);

    exec(BRED4CMD_LINE_UP, false);     /* sticky goal 4: at the 'a' edge */
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(6, v.caret_col);

    click_at_cell(0, 0.5f);        /* left half of 你: before it -> byte 0 */
    ASSERT_EQ(0, cur_view().caret_col);
    exec(BRED4CMD_LINE_DOWN, false);
    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    exec(BRED4CMD_LINE_UP, false);
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
}

/* Up across a shorter neighbor: the mega line's goal cell is far beyond
 * the neighbor's 16 cells and its map slice there is EMPTY; the landing
 * column must clamp to the neighbor's end, not collapse to 0
 * (sample_mega.json repro: End on the mega line, Up -> the previous line start). */
UTEST(Edit, UpFromMegaLineLandsAtPrevLineEnd)
{
    ASSERT_TRUE(env_ensure());
    static char clip[70001];
    memset(clip, 'a', 70000);
    clip[70000] = 0;
    fake_clip_utf8(clip);
    open_text("0123456789abcdef\nxy\n");        /* rows: 16, 2 cells */

    click_at_cell(1, 0.0f);
    exec(BRED4CMD_PASTE, false);                /* row 1: "a…a" + "xy" */
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(70000, v.caret_col);              /* before the displaced tail */

    exec(BRED4CMD_LINE_END, false);
    v = cur_view();
    ASSERT_EQ(70002, v.caret_col);              /* the line end ("xy" tail) */

    exec(BRED4CMD_LINE_UP, false);
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(16, v.caret_col);                 /* row 0's end, NOT 0 */

    fake_clip_utf8("");
}

static void open_lines(int n)
{
    char *buf = (char *)malloc((size_t)n * 12 + 1);
    for (int i = 0; i < n; i++)
        memcpy(buf + i * 12, "0123456789\r\n", 12);
    buf[n * 12] = 0;
    open_text(buf);
    free(buf);   /* open_text copies */
}

/* Pane-level stand-in for WM_DPICHANGED: the top level calls
 * win_edit_set_dpi on every monitor with another scale. Both cell
 * metrics remeasure and the caret stays where it was logically. */
UTEST(Edit, SetDpiRemeasuresBothAxesAndKeepsCaret)
{
    ASSERT_TRUE(env_ensure());
    win_edit_set_dpi(g_edit, 96);   /* normalize past the early-return guard */
    open_lines(20);
    float cw1, lh1, pl1, pt1, pr1;
    win_edit_debug_geometry(g_edit, g_doc, &cw1, &lh1, &pl1, &pt1, &pr1);
    click_at_cell(6, 5.0f);
    BrdView v1 = cur_view();
    ASSERT_EQ(6, v1.caret_row);

    win_edit_set_dpi(g_edit, 144);
    float cw2, lh2, pl2, pt2, pr2;
    win_edit_debug_geometry(g_edit, g_doc, &cw2, &lh2, &pl2, &pt2, &pr2);
    (void)pl1; (void)pt1; (void)pr1; (void)pl2; (void)pt2; (void)pr2;
    ASSERT_TRUE(cw2 > 1.35f * cw1 && cw2 < 1.65f * cw1);
    ASSERT_TRUE(lh2 > 1.35f * lh1 && lh2 < 1.65f * lh1);
    BrdView v2 = cur_view();
    ASSERT_EQ(v1.caret_row, v2.caret_row);
    ASSERT_EQ(v1.caret_col, v2.caret_col);

    win_edit_set_dpi(g_edit, 96);
}

/* A caret on the last visible row falls below the fold when the line
 * height grows 1.5x: a focused pane must reveal it, same contract as
 * the scan-published handler. */
UTEST(Edit, SetDpiRevealsFocusedCaretAtBottomEdge)
{
    ASSERT_TRUE(env_ensure());
    win_edit_set_dpi(g_edit, 96);
    open_lines(24);
    SendMessageW(g_edit, WM_SETFOCUS, 0, 0);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    (void)cw;
    RECT rc;
    GetClientRect(g_edit, &rc);
    int caret_row = (int)(((float)rc.bottom - pt) / lh) - 1;
    ASSERT_TRUE(caret_row > 0 && caret_row < 24);
    click_at_cell(caret_row, 2.0f);
    BrdView v1 = cur_view();
    ASSERT_EQ(caret_row, v1.caret_row);
    ASSERT_EQ(0, (int)v1.v_scroll);

    win_edit_set_dpi(g_edit, 144);
    float cw2, lh2, pl2, pt2, pr2;
    win_edit_debug_geometry(g_edit, g_doc, &cw2, &lh2, &pl2, &pt2, &pr2);
    (void)cw2;
    int rows_after = (int)(((float)rc.bottom - pt2) / lh2);
    ASSERT_TRUE(rows_after < caret_row);
    BrdView v2 = cur_view();
    ASSERT_EQ(caret_row, v2.caret_row);
    ASSERT_TRUE(v2.caret_row >= v2.v_scroll);
    ASSERT_TRUE(v2.caret_row < v2.v_scroll + rows_after);
    int32_t cell = (int32_t)brd_grid_cell_of_col(g_doc,
                            (unsigned)v2.caret_row, (unsigned)v2.caret_col);
    float area = (float)rc.right - pl2 - pr2;
    int cells_after = (int)(area / cw2) + 1;
    ASSERT_TRUE(cell >= v2.h_scroll);
    ASSERT_TRUE(cell <= v2.h_scroll + cells_after - 2);

    SendMessageW(g_edit, WM_KILLFOCUS, 0, 0);
    win_edit_set_dpi(g_edit, 96);
}

/* ── preview pane: static view, no input of any kind ───────────────── */
/* placed at the file end: it flips a global pane-level mode on g_edit */

UTEST(edit, PreviewModeGatesAllInput)
{
    ASSERT_TRUE(env_ensure());
    open_text("alpha\r\nbravo\r\ncharlie");
    float cw0, lh0, pl0, pt0, pr0;
    win_edit_debug_geometry(g_edit, g_doc, &cw0, &lh0, &pl0, &pt0, &pr0);
    BrdView before = cur_view();

    win_edit_set_preview(g_edit, true);
    BrdView pv = cur_view();
    ASSERT_FALSE(pv.show_crosshair);
    ASSERT_FALSE(pv.show_invisibles);

    /* typing is a no-op */
    send_char(L'x');
    ASSERT_TRUE(line_is(0, "alpha"));

    /* click does not move the caret or select */
    click_at_cell(1, 2.5);
    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_FALSE(v.has_selection);

    /* wheel does not scroll */
    send_wheel(0, -240);
    v = cur_view();
    ASSERT_EQ(0, v.v_scroll);

    /* Ctrl+wheel does not zoom */
    send_wheel(MK_CONTROL, 240);
    float cw1, lh1, pl1, pt1, pr1;
    win_edit_debug_geometry(g_edit, g_doc, &cw1, &lh1, &pl1, &pt1, &pr1);
    ASSERT_EQ(cw0, cw1);
    ASSERT_EQ(lh0, lh1);

    /* focus arms no blink timer: the caret stays hidden */
    SendMessageW(g_edit, WM_SETFOCUS, 0, 0);
    v = cur_view();
    ASSERT_FALSE(v.caret_visible);
    SendMessageW(g_edit, WM_KILLFOCUS, 0, 0);

    win_edit_set_preview(g_edit, false);
    v = cur_view();
    ASSERT_EQ(before.show_crosshair, v.show_crosshair);
    ASSERT_EQ(before.show_invisibles, v.show_invisibles);
    SendMessageW(g_edit, WM_SETFOCUS, 0, 0);
    v = cur_view();
    ASSERT_TRUE(v.caret_visible);
    SendMessageW(g_edit, WM_KILLFOCUS, 0, 0);
}

UTEST(Edit, TabSingleLineSelectionReplacesWithTab)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcdef");
    win_edit_debug_set_selection(g_edit, 0, 1, 0, 3);
    int hist_before = g_doc->hist.count;

    send_char(L'\t');
    ASSERT_TRUE(line_is(0, "a\tdef"));
    ASSERT_TRUE(g_doc->hist.count > hist_before);
    BrdView v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_col);

    exec(BRED4CMD_UNDO, false);                 /* one user action */
    ASSERT_TRUE(line_is(0, "abcdef"));
}

UTEST(Edit, TabMultiLineIndentsAndUndoesAsOne)
{
    ASSERT_TRUE(env_ensure());
    open_text("aaa\r\nbbb\r\nccc");
    win_edit_debug_set_selection(g_edit, 0, 1, 1, 3);

    send_char(L'\t');
    ASSERT_TRUE(line_is(0, "\taaa"));
    ASSERT_TRUE(line_is(1, "\tbbb"));
    ASSERT_TRUE(line_is(2, "ccc"));
    ASSERT_EQ(1, g_doc->hist.count);

    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0); ASSERT_EQ(2, v.sel_col0);
    ASSERT_EQ(1, v.sel_row1); ASSERT_EQ(4, v.sel_col1);
    ASSERT_EQ(1, v.caret_row); ASSERT_EQ(4, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "aaa"));
    ASSERT_TRUE(line_is(1, "bbb"));
    v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(1, v.sel_col0);
    ASSERT_EQ(3, v.sel_col1);
    ASSERT_EQ(3, v.caret_col);

    exec(BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, "\taaa"));
    ASSERT_TRUE(line_is(1, "\tbbb"));
    v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(2, v.sel_col0);
    ASSERT_EQ(4, v.sel_col1);
    ASSERT_EQ(4, v.caret_col);
}

UTEST(Edit, TabMultiLineEndAtColZeroSkipsLastRow)
{
    ASSERT_TRUE(env_ensure());
    open_text("aaa\r\nbbb\r\nccc");
    win_edit_debug_set_selection(g_edit, 0, 0, 1, 0);

    send_char(L'\t');
    ASSERT_TRUE(line_is(0, "\taaa"));
    ASSERT_TRUE(line_is(1, "bbb"));
    ASSERT_TRUE(line_is(2, "ccc"));

    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0); ASSERT_EQ(1, v.sel_col0);
    ASSERT_EQ(1, v.sel_row1); ASSERT_EQ(0, v.sel_col1);
    ASSERT_EQ(1, v.caret_row); ASSERT_EQ(0, v.caret_col);
}

UTEST(Edit, TabMultiLineRtlKeepsDirection)
{
    ASSERT_TRUE(env_ensure());
    open_text("aaa\r\nbbb\r\nccc");
    win_edit_debug_set_selection(g_edit, 1, 2, 0, 1);

    send_char(L'\t');
    ASSERT_TRUE(line_is(0, "\taaa"));
    ASSERT_TRUE(line_is(1, "\tbbb"));

    BrdView v;
    int ar, ac, br, bc;
    win_edit_debug_selection(g_edit, &v, &ar, &ac, &br, &bc);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0); ASSERT_EQ(2, v.sel_col0);
    ASSERT_EQ(1, v.sel_row1); ASSERT_EQ(3, v.sel_col1);
    ASSERT_EQ(0, v.caret_row); ASSERT_EQ(2, v.caret_col);
    ASSERT_EQ(1, ar); ASSERT_EQ(3, ac);

    exec(BRED4CMD_UNDO, false);
    v = cur_view();
    ASSERT_EQ(0, v.caret_row); ASSERT_EQ(1, v.caret_col);
    ASSERT_EQ(1, v.sel_col0); ASSERT_EQ(2, v.sel_col1);
}

UTEST(Edit, OutdentMultiLineMixedPrefixes)
{
    ASSERT_TRUE(env_ensure());
    open_text("\ta\r\n    b\r\n  c\r\nd");
    win_edit_debug_set_selection(g_edit, 0, 0, 3, 1);

    win_edit_debug_tab(g_edit, true);
    ASSERT_TRUE(line_is(0, "a"));
    ASSERT_TRUE(line_is(1, "b"));
    ASSERT_TRUE(line_is(2, "c"));
    ASSERT_TRUE(line_is(3, "d"));
    ASSERT_EQ(1, g_doc->hist.count);

    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(3, v.sel_row1); ASSERT_EQ(1, v.sel_col1);
    ASSERT_EQ(3, v.caret_row); ASSERT_EQ(1, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "\ta"));
    ASSERT_TRUE(line_is(1, "    b"));
    ASSERT_TRUE(line_is(2, "  c"));
    ASSERT_TRUE(line_is(3, "d"));
    v = cur_view();
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(3, v.caret_row); ASSERT_EQ(1, v.sel_col1);
}

UTEST(Edit, OutdentSingleLineSelectionKept)
{
    ASSERT_TRUE(env_ensure());
    open_text("    abc");
    win_edit_debug_set_selection(g_edit, 0, 4, 0, 7);

    win_edit_debug_tab(g_edit, true);
    ASSERT_TRUE(line_is(0, "abc"));
    ASSERT_EQ(1, g_doc->hist.count);

    BrdView v;
    int ar, ac, br, bc;
    win_edit_debug_selection(g_edit, &v, &ar, &ac, &br, &bc);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(3, v.sel_col1);
    ASSERT_EQ(3, v.caret_col);
    ASSERT_EQ(0, ar); ASSERT_EQ(0, ac);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "    abc"));
    v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(4, v.sel_col0);
    ASSERT_EQ(7, v.sel_col1);
    ASSERT_EQ(7, v.caret_col);
}

UTEST(Edit, OutdentNoOpLeavesHistoryAlone)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc");
    win_edit_debug_set_selection(g_edit, 0, 1, 0, 2);
    int hist_before = g_doc->hist.count;

    win_edit_debug_tab(g_edit, true);
    ASSERT_EQ(hist_before, g_doc->hist.count);
    ASSERT_TRUE(line_is(0, "abc"));
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(1, v.sel_col0);
    ASSERT_EQ(2, v.sel_col1);
    ASSERT_EQ(2, v.caret_col);
}

UTEST(Edit, SplitSiblingIndentShiftsAndUndoRestores)
{
    ASSERT_TRUE(env_ensure2());
    open_text("aaa\r\nbbb\r\nccc");
    win_edit_debug_set_selection(g_edit2, 1, 1, 1, 1);
    win_edit_debug_set_selection(g_edit, 0, 1, 1, 3);

    send_char(L'\t');
    BrdView s = cur_view_p(g_edit2);
    ASSERT_EQ(1, s.caret_row);
    ASSERT_EQ(2, s.caret_col);
    ASSERT_FALSE(s.has_selection);

    exec(BRED4CMD_UNDO, false);
    s = cur_view_p(g_edit2);
    ASSERT_EQ(1, s.caret_row);
    ASSERT_EQ(1, s.caret_col);
}

UTEST(Edit, CtrlAAnchorsSelectionAtDocumentStart)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc\r\ndef");
    win_edit_debug_set_selection(g_edit, 1, 2, 1, 2);

    exec(BRED4CMD_SELECT_ALL, false);
    BrdView v;
    int ar, ac, br, bc;
    win_edit_debug_selection(g_edit, &v, &ar, &ac, &br, &bc);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, ar); ASSERT_EQ(0, ac);
    ASSERT_EQ(1, v.caret_row); ASSERT_EQ(3, v.caret_col);
    ASSERT_EQ(0, v.sel_row0); ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(1, v.sel_row1); ASSERT_EQ(3, v.sel_col1);

    exec(BRED4CMD_CHAR_LEFT, true);
    v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0); ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(1, v.sel_row1); ASSERT_EQ(2, v.sel_col1);
    ASSERT_EQ(1, v.caret_row); ASSERT_EQ(2, v.caret_col);
}

UTEST(Edit, SplitSiblingAnchorFollowsEdit)
{
    ASSERT_TRUE(env_ensure2());
    open_text("aaaa\r\nbbbb\r\ncccc");

    win_edit_debug_set_selection(g_edit2, 1, 1, 1, 3);
    win_edit_debug_set_selection(g_edit, 1, 0, 1, 0);
    send_char('X');

    BrdView s;
    int ar, ac, br, bc;
    win_edit_debug_selection(g_edit2, &s, &ar, &ac, &br, &bc);
    ASSERT_TRUE(s.has_selection);
    ASSERT_EQ(1, s.sel_row0); ASSERT_EQ(2, s.sel_col0);
    ASSERT_EQ(1, s.sel_row1); ASSERT_EQ(4, s.sel_col1);
    ASSERT_EQ(1, s.caret_row); ASSERT_EQ(4, s.caret_col);
    ASSERT_EQ(1, ar); ASSERT_EQ(2, ac);

    win_edit_exec_command(g_edit2, BRED4CMD_CHAR_LEFT, true);
    s = cur_view_p(g_edit2);
    ASSERT_TRUE(s.has_selection);
    ASSERT_EQ(1, s.sel_row0); ASSERT_EQ(2, s.sel_col0);
    ASSERT_EQ(1, s.sel_row1); ASSERT_EQ(3, s.sel_col1);
    ASSERT_EQ(1, s.caret_row); ASSERT_EQ(3, s.caret_col);

    open_text("aaaa\r\nbbbb\r\ncccc");
    win_edit_debug_set_selection(g_edit2, 1, 3, 1, 1);
    win_edit_debug_set_selection(g_edit, 1, 0, 1, 0);
    send_char('X');

    win_edit_debug_selection(g_edit2, &s, &ar, &ac, &br, &bc);
    ASSERT_TRUE(s.has_selection);
    ASSERT_EQ(1, s.sel_row0); ASSERT_EQ(2, s.sel_col0);
    ASSERT_EQ(1, s.sel_row1); ASSERT_EQ(4, s.sel_col1);
    ASSERT_EQ(1, s.caret_row); ASSERT_EQ(2, s.caret_col);
    ASSERT_EQ(1, ar); ASSERT_EQ(4, ac);

    win_edit_exec_command(g_edit2, BRED4CMD_CHAR_LEFT, true);
    s = cur_view_p(g_edit2);
    ASSERT_TRUE(s.has_selection);
    ASSERT_EQ(1, s.sel_row0); ASSERT_EQ(1, s.sel_col0);
    ASSERT_EQ(1, s.sel_row1); ASSERT_EQ(4, s.sel_col1);
    ASSERT_EQ(1, s.caret_row); ASSERT_EQ(1, s.caret_col);
}

UTEST(Edit, RestoreViewKeepsCaretClearsSelection)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc\r\ndef\r\nghi");
    win_edit_debug_set_selection(g_edit, 0, 1, 2, 2);
    BrdView snap;
    win_edit_debug_view(g_edit, &snap);
    ASSERT_TRUE(snap.has_selection);

    open_text("x");
    win_edit_restore_view(g_edit, &snap);

    BrdView v;
    int ar, ac, br, bc;
    win_edit_debug_selection(g_edit, &v, &ar, &ac, &br, &bc);
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(0, v.caret_row); ASSERT_EQ(1, v.caret_col);
    ASSERT_EQ(0, ar); ASSERT_EQ(1, ac);
    ASSERT_EQ(1, win_edit_debug_goal(g_edit));
}

UTEST(Edit, RestoreViewSnapsToCluster)
{
    ASSERT_TRUE(env_ensure());
    open_text("\xE4\xBD\xA0");                  /* 你, 3 bytes */

    BrdView snap = { 0 };
    snap.caret_row = 0;
    snap.caret_col = 2;                         /* inside the cluster */
    win_edit_restore_view(g_edit, &snap);

    BrdView v;
    int ar, ac, br, bc;
    win_edit_debug_selection(g_edit, &v, &ar, &ac, &br, &bc);
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(0, v.caret_row); ASSERT_EQ(0, v.caret_col);
    ASSERT_EQ(0, ar); ASSERT_EQ(0, ac);
    ASSERT_EQ(0, win_edit_debug_goal(g_edit));
}

UTEST(Edit, RestoreViewAtCellKeepsVisualColumn)
{
    ASSERT_TRUE(env_ensure());
    /* U+2584 (3 UTF-8 bytes, 1 cell) x5 — the CP866 reading of 0xDC */
    open_text("\xE2\x96\x84\xE2\x96\x84\xE2\x96\x84\xE2\x96\x84"
              "\xE2\x96\x84");
    win_edit_debug_set_selection(g_edit, 0, 6, 0, 6);
    BrdView snap = cur_view();
    ASSERT_EQ(6, snap.caret_col);
    ASSERT_EQ(2, (int)brd_grid_cell_of_col(g_doc, 0, 6));

    /* U+042C (2 UTF-8 bytes, 1 cell) x5 — the CP1251 reading of 0xDC */
    open_text("\xD0\xAC\xD0\xAC\xD0\xAC\xD0\xAC\xD0\xAC");
    win_edit_restore_view_at_cell(g_edit, &snap, 2);

    BrdView v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(4, v.caret_col);
    int ln = 0, col = 0;
    win_edit_get_caret(g_edit, &ln, &col);
    ASSERT_EQ(1, ln);
    ASSERT_EQ(3, col);
}

UTEST(Edit, ClipboardUnitsMapEscapesToFffd)
{
    const uint8_t in[] = { 'A', 0xED, 0xB2, 0x80, '\r', '\n' };
    WCHAR out[8] = { 0 };
    size_t n = win_edit_debug_clip_units(in, (uint32_t)sizeof in, out, 8);
    ASSERT_EQ(4u, n);
    ASSERT_EQ(L'A', out[0]);
    ASSERT_EQ(0xFFFD, out[1]);
    ASSERT_EQ(L'\r', out[2]);
    ASSERT_EQ(L'\n', out[3]);

    const uint8_t emoji[] = { 0xF0, 0x9F, 0x9A, 0x80 };
    n = win_edit_debug_clip_units(emoji, (uint32_t)sizeof emoji, out, 8);
    ASSERT_EQ(2u, n);
    ASSERT_EQ(0xD83D, out[0]);
    ASSERT_EQ(0xDE80, out[1]);
}

/* ── toast test seam (P3.6a) ─────────────────────────────────────────── */

UTEST(Edit, ToastBlockCopyExplainsM7)
{
    ASSERT_TRUE(env_ensure());
    win_toast_test_reset();
    fake_clip_utf8("sentinel");
    open_text("abcdef\r\nabc");
    click_at_cell(0, 2.5f);
    exec(BRED4CMD_BLOCK_CHAR_RIGHT, true);
    exec(BRED4CMD_BLOCK_LINE_DOWN, true);
    ASSERT_EQ((int)BRD_SEL_BLOCK, (int)cur_view().sel_mode);

    exec(BRED4CMD_COPY, false);

    ASSERT_EQ(1u, win_toast_test_count());
    ASSERT_EQ(0, wcscmp(L"Block selection: copy/cut arrive in M7.",
                        win_toast_test_last_text()));
    ASSERT_EQ(0, win_toast_test_last_path_off());
    ASSERT_EQ((unsigned)BRED4_TOAST_MS, win_toast_test_duration_ms());

    uint32_t n = 0;
    uint8_t *c = win_edit_fake_clipboard_copy(&n);
    ASSERT_TRUE(c != NULL);
    ASSERT_EQ(8u, n);
    ASSERT_TRUE(memcmp(c, "sentinel", 8) == 0);
    free(c);
}

UTEST(Edit, ToastFindEscapeWithoutEscapes)
{
    ASSERT_TRUE(env_ensure());
    win_toast_test_reset();
    open_text("abc");
    exec(BRED4CMD_NEXT_UNDECODABLE, false);

    ASSERT_EQ(1u, win_toast_test_count());
    ASSERT_EQ(0, wcscmp(L"No undecodable byte found.",
                        win_toast_test_last_text()));
    ASSERT_EQ(0, win_toast_test_last_path_off());
    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
}

UTEST(Edit, ToastFindEscapeWithEscapesIsSilent)
{
    ASSERT_TRUE(env_ensure());
    win_toast_test_reset();
    open_text_forced("a\xB2" "bc\xB2", BRD_ENC_UTF8);

    exec(BRED4CMD_NEXT_UNDECODABLE, false);
    ASSERT_EQ(0u, win_toast_test_count());
    ASSERT_EQ(1, cur_view().caret_col);

    exec(BRED4CMD_NEXT_UNDECODABLE, false);
    ASSERT_EQ(0u, win_toast_test_count());
    ASSERT_EQ(6, cur_view().caret_col);

    exec(BRED4CMD_PREV_UNDECODABLE, false);
    ASSERT_EQ(0u, win_toast_test_count());
    ASSERT_EQ(1, cur_view().caret_col);
}

UTEST(Edit, ToastPathSeamRecordsLeadAndPath)
{
    ASSERT_TRUE(env_ensure());
    win_toast_test_reset();

    win_toast_show_path(L"Restored unsaved changes: ", L"C:\\x.txt");

    ASSERT_EQ(1u, win_toast_test_count());
    ASSERT_EQ(0, wcscmp(L"Restored unsaved changes: C:\\x.txt",
                        win_toast_test_last_text()));
    ASSERT_EQ((int)wcslen(L"Restored unsaved changes: "),
              win_toast_test_last_path_off());
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
#ifdef _DEBUG
    crt_reports_to_stderr();
#endif
    win_log_init();
    /* utest prints [ RUN ] markers to stdout, fully buffered when piped:
     * they must survive a crash to name the test under the segfault */
    setvbuf(stdout, NULL, _IONBF, 0);
    int rc = utest_main(argc, argv);
    doc_free();
    win_edit_use_fake_clipboard(NULL, 0);        /* release the fake clip */
    if (g_edit) DestroyWindow(GetParent(g_edit));
    return rc;
}