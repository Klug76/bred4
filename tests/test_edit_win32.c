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
#include <commctrl.h>
#include "utest.h"
#include "platform/win32/win_edit.h"
#include "platform/win32/win_edit_internal.h"
#include "platform/win32/win_ui.h"
#include "platform/win32/win_statusbar.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_alloc.h"
#include "core/brd_grid.h"
#include "core/brd_wrap.h"
#include "core/brd_sesc.h"
#include "core/diag/brd_json_dom.h"
#include "core/lex/brd_lex.h"
#include "core/diag/brd_diag.h"
#include "core/brd_bracket.h"
#include "test_vmem.h"
#include "test_assets.h"
#include "test_timing.h"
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
static unsigned g_doc_changed_count;   /* BRED4WM_DOC_CHANGED seen by the parent */
static unsigned g_escape_requests;     /* BRED4WM_ESCAPE seen by the parent */
static BrdEditInfo g_last_ei;          /* net row delta of the last note chain */
static bool g_last_ei_valid;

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
    brd_cells_recompute_max(g_doc);   /* load_path does the same */
    win_edit_set_doc(g_edit, g_doc);
    if (g_edit2) win_edit_set_doc(g_edit2, g_doc);
    win_edit_set_vspace(g_edit, false);
    if (g_edit2) win_edit_set_vspace(g_edit2, false);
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
    brd_cells_recompute_max(g_doc);
    win_edit_set_doc(g_edit, g_doc);
    if (g_edit2) win_edit_set_doc(g_edit2, g_doc);
    win_edit_set_vspace(g_edit, false);
    if (g_edit2) win_edit_set_vspace(g_edit2, false);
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

static void vspace_on(void);
static void vspace_off(void);
static void open_lines(int n);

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

static void fake_clip_column_utf8(const char *text)
{
    size_t n = text ? strlen(text) : 0;
    win_edit_use_fake_clipboard_ex((const uint8_t *)text, (uint32_t)n,
                                   true);
}

/* ── environment ───────────────────────────────────────────────────── */

static LRESULT CALLBACK parent_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    /* the win_main contract in miniature: forward doc changes to every
     * pane except the sender; lp is the sender's stack pointer */
    if (m == BRED4WM_DOC_CHANGED) {
        g_doc_changed_count++;
        if (lp) {
            const BrdEditNote *note = (const BrdEditNote *)lp;
            g_last_ei = (BrdEditInfo){0};
            for (const BrdEditInfo *e = note->steps; e; e = e->next)
                g_last_ei.delta_rows += e->delta_rows;
            g_last_ei_valid = note->steps != NULL;
        }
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
    if (m == BRED4WM_SCAN_DONE) {
        HWND src = (HWND)wp;
        if (g_edit  && g_edit  != src)
            SendMessageW(g_edit, BRED4WM_SCAN_DONE, 0, 0);
        if (g_edit2 && g_edit2 != src)
            SendMessageW(g_edit2, BRED4WM_SCAN_DONE, 0, 0);
        return 0;
    }
    if (m == BRED4WM_SET_WRAP) {
        /* the win_main contract: one window-wide state, every pane */
        if (g_edit)  win_edit_set_wrap(g_edit, wp != 0);
        if (g_edit2) win_edit_set_wrap(g_edit2, wp != 0);
        return 0;
    }
    if (m == BRED4WM_SET_INVIS) {
        if (g_edit)  win_edit_set_invisibles(g_edit, wp != 0);
        if (g_edit2) win_edit_set_invisibles(g_edit2, wp != 0);
        return 0;
    }
    if (m == BRED4WM_ESCAPE) {
        g_escape_requests++;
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

/* One keystroke with the k-th allocation failing: either the edit is
 * refused (no doc change, no notification) or it applies completely with
 * exactly one notification. Returns true when the applied case was seen. */
static bool oom_key_sweep(const char *base, bool caret_to_end,
                          bool char_msg, WPARAM key,
                          const char *applied, int applied_lines)
{
    for (unsigned k = 1; k <= 8; k++) {
        open_text(base);
        exec(caret_to_end ? BRED4CMD_DOC_END : BRED4CMD_DOC_START, false);
        g_doc_changed_count = 0;

        brd_alloc_fail_at(k);
        if (char_msg) send_char((WCHAR)key);
        else          SendMessageW(g_edit, WM_KEYDOWN, key, 0);
        brd_alloc_fail_at(0);

        if (g_doc->line_count == 1 && line_is(0, base)) {
            if (g_doc_changed_count != 0) return false;
            continue;
        }
        return g_doc->line_count == applied_lines
            && line_is(0, applied)
            && g_doc_changed_count == 1;
    }
    return false;
}

UTEST(Edit, OomKeystrokeEmitsNoNotification)
{
    ASSERT_TRUE(env_ensure());
    ASSERT_TRUE(oom_key_sweep("abc", true,  true,  'X',       "abcX", 1));
    ASSERT_TRUE(oom_key_sweep("abc", true,  false, VK_BACK,   "ab",   1));
    ASSERT_TRUE(oom_key_sweep("abc", false, false, VK_DELETE, "bc",   1));
    ASSERT_TRUE(oom_key_sweep("abc", true,  true,  0x0D,      "abc",  2));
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

UTEST(Edit, TabSizeChangeUpdatesCellsAndCaret)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\tb");
    ASSERT_EQ(5u, brd_grid_line_cells(g_doc, 0));

    win_edit_set_tab_size(g_edit, 8);
    ASSERT_EQ(8, g_doc->tab_size);
    ASSERT_EQ(9u, brd_grid_line_cells(g_doc, 0));

    exec(BRED4CMD_DOC_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    ASSERT_EQ(2, cur_view().caret_col);

    win_edit_set_tab_size(g_edit, 2);
    ASSERT_EQ(3u, brd_grid_line_cells(g_doc, 0));
    ASSERT_EQ(2, cur_view().caret_col);

    win_edit_set_tab_size(g_edit, 4);
    ASSERT_EQ(5u, brd_grid_line_cells(g_doc, 0));
}

UTEST(Edit, TabUsesInsertSpaces)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab");
    win_edit_set_indent_mode(g_edit, BRD_INDENT_SPACES);
    exec(BRED4CMD_LINE_END, false);
    send_char(L'\t');
    ASSERT_TRUE(line_is(0, "ab  "));
    ASSERT_EQ(4, cur_view().caret_col);
    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "ab"));

    open_text("\xE4\xBD\xA0");
    win_edit_set_indent_mode(g_edit, BRD_INDENT_SPACES);
    exec(BRED4CMD_LINE_END, false);
    send_char(L'\t');
    ASSERT_TRUE(line_is(0, "\xE4\xBD\xA0  "));
    ASSERT_EQ(5, cur_view().caret_col);

    open_text("abcd");
    win_edit_set_indent_mode(g_edit, BRD_INDENT_SPACES);
    win_edit_debug_set_selection(g_edit, 0, 1, 0, 3);
    send_char(L'\t');
    ASSERT_TRUE(line_is(0, "a   d"));
    ASSERT_EQ(4, cur_view().caret_col);
    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "abcd"));

    open_text("  a\r\n  b");
    exec(BRED4CMD_LINE_END, false);
    send_char(L'\t');
    ASSERT_TRUE(line_is(0, "  a "));

    open_text("\ta\r\n\tb");
    exec(BRED4CMD_LINE_END, false);
    send_char(L'\t');
    ASSERT_TRUE(line_is(0, "\ta\t"));

    win_edit_set_indent_mode(g_edit, BRD_INDENT_TABS);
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

UTEST(Edit, InvisiblesSetterGetter)
{
    ASSERT_TRUE(env_ensure());
    open_text("a");
    win_edit_set_invisibles(g_edit, true);
    ASSERT_TRUE(win_edit_get_invisibles(g_edit));
    exec(BRED4CMD_TOGGLE_INVISIBLES, false);
    ASSERT_FALSE(win_edit_get_invisibles(g_edit));
    exec(BRED4CMD_TOGGLE_INVISIBLES, false);
    ASSERT_TRUE(win_edit_get_invisibles(g_edit));
}

UTEST(Edit, BracketHighlightFollowsCaret)
{
    ASSERT_TRUE(env_ensure());
    open_text("(a) x\n");
    ASSERT_TRUE(brd_lex_attach(g_doc, BRD_LANG_JS));

    win_edit_set_highlight_brackets(g_edit, true);
    ASSERT_TRUE(win_edit_get_highlight_brackets(g_edit));
    win_edit_debug_focus(g_edit, true);
    BrdView v = cur_view();
    ASSERT_EQ(BRD_BRACKET_MATCH, (int)v.brk_kind);
    ASSERT_EQ(0, v.brk_row0);
    ASSERT_EQ(0, v.brk_col0);
    ASSERT_EQ(0, v.brk_row1);
    ASSERT_EQ(2, v.brk_col1);

    for (int i = 0; i < 4; i++) exec(BRED4CMD_CHAR_RIGHT, false);
    v = cur_view();
    ASSERT_EQ(4, v.caret_col);
    ASSERT_EQ(BRD_BRACKET_NONE, (int)v.brk_kind);

    exec(BRED4CMD_DOC_START, false);
    ASSERT_EQ(BRD_BRACKET_MATCH, (int)cur_view().brk_kind);
    win_edit_set_highlight_brackets(g_edit, false);
    ASSERT_FALSE(win_edit_get_highlight_brackets(g_edit));
    ASSERT_EQ(BRD_BRACKET_NONE, (int)cur_view().brk_kind);
    win_edit_debug_focus(g_edit, false);
}


UTEST(Edit, BracketHighlightHiddenWithoutFocus)
{
    ASSERT_TRUE(env_ensure());
    open_text("(a) x\n");
    ASSERT_TRUE(brd_lex_attach(g_doc, BRD_LANG_JS));
    win_edit_set_highlight_brackets(g_edit, true);

    win_edit_debug_focus(g_edit, true);
    ASSERT_EQ(BRD_BRACKET_MATCH, (int)cur_view().brk_kind);

    win_edit_debug_focus(g_edit, false);
    ASSERT_EQ(BRD_BRACKET_NONE, (int)cur_view().brk_kind);

    win_edit_debug_focus(g_edit, true);
    ASSERT_EQ(BRD_BRACKET_MATCH, (int)cur_view().brk_kind);
    win_edit_debug_focus(g_edit, false);
}

UTEST(Edit, CharAtCaretReturnsWholeCluster)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\xCC\x81" "b");             /* a + U+0301 + b */
    WCHAR ch[32];
    win_edit_get_char_at_caret(g_edit, ch, 32);
    ASSERT_EQ('a', (int)ch[0]);
    ASSERT_EQ(0x0301, (int)ch[1]);
    ASSERT_EQ(0, (int)ch[2]);

    open_text("x");
    win_edit_get_char_at_caret(g_edit, ch, 32);
    ASSERT_EQ('x', (int)ch[0]);
    ASSERT_EQ(0, (int)ch[1]);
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
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "one"));
    ASSERT_TRUE(line_is(1, "three"));
    ASSERT_TRUE(line_is(2, "four"));
    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(4, g_doc->line_count);
    ASSERT_TRUE(line_is(1, "two"));
    ASSERT_TRUE(line_is(2, "three"));
}

UTEST(Edit, CtrlYSelectionToLastLineKeepsIt)
{
    ASSERT_TRUE(env_ensure());
    open_text("one\r\ntwo\r\nthree\r\nfour");
    exec(BRED4CMD_LINE_DOWN, false);
    exec(BRED4CMD_LINE_START, false);            /* (1,0) */
    exec(BRED4CMD_LINE_DOWN, true);              /* extend to row 2 */
    exec(BRED4CMD_LINE_DOWN, true);              /* extend to row 3 (last) */
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(1, v.sel_row0);
    ASSERT_EQ(3, v.sel_row1);

    exec(BRED4CMD_DELETE_LINE, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "one"));
    ASSERT_TRUE(line_is(1, "four"));
    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(4, g_doc->line_count);
    ASSERT_TRUE(line_is(1, "two"));
    ASSERT_TRUE(line_is(2, "three"));
    ASSERT_TRUE(line_is(3, "four"));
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

UTEST(Edit, EscClearsSelectionOrRequestsClose)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcdef");
    g_escape_requests = 0;
    win_edit_set_find_open(g_edit, false);

    SendMessageW(g_edit, WM_KEYDOWN, VK_ESCAPE, 0);
    ASSERT_EQ(1, (int)g_escape_requests);

    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);
    ASSERT_TRUE(cur_view().has_selection);
    SendMessageW(g_edit, WM_KEYDOWN, VK_ESCAPE, 0);
    ASSERT_EQ(1, (int)g_escape_requests);
    ASSERT_EQ((int)BRD_SEL_NONE, (int)cur_view().sel_mode);

    /* an open find widget owns the first Esc level: the match selection
     * stays and the frame is asked to close the widget */
    exec(BRED4CMD_CHAR_RIGHT, true);
    ASSERT_TRUE(cur_view().has_selection);
    win_edit_set_find_open(g_edit, true);
    SendMessageW(g_edit, WM_KEYDOWN, VK_ESCAPE, 0);
    ASSERT_EQ(2, (int)g_escape_requests);
    ASSERT_TRUE(cur_view().has_selection);
    win_edit_set_find_open(g_edit, false);
    SendMessageW(g_edit, WM_KEYDOWN, VK_ESCAPE, 0);
    ASSERT_EQ(2, (int)g_escape_requests);
    ASSERT_FALSE(cur_view().has_selection);

    win_edit_set_wrap(g_edit, false);
    exec(BRED4CMD_BLOCK_CHAR_RIGHT, false);
    ASSERT_EQ((int)BRD_SEL_BLOCK, (int)cur_view().sel_mode);
    SendMessageW(g_edit, WM_KEYDOWN, VK_ESCAPE, 0);
    ASSERT_EQ(2, (int)g_escape_requests);
    ASSERT_EQ((int)BRD_SEL_NONE, (int)cur_view().sel_mode);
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
    exec(BRED4CMD_CHAR_RIGHT, true);             /* (2,1): row 2 is covered */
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
    ASSERT_EQ(1, v.sel_col1);
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(1, v.caret_col);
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

UTEST(Edit, WrapToggleDuringDragReleasesCapture)
{
    ASSERT_TRUE(env_ensure());
    open_text("one\r\ntwo");
    win_edit_set_wrap(g_edit, false);
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    (void)cw; (void)pr;
    int x0 = (int)pl;
    int y0 = (int)(pt + 0.5f * lh);
    int y1 = (int)(pt + 1.5f * lh);
    SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM((short)x0, (short)y0));
    SendMessageW(g_edit, WM_MOUSEMOVE, MK_LBUTTON,
                 MAKELPARAM((short)x0, (short)y1));
    ASSERT_TRUE(win_edit_debug_capture_owner() == g_edit);

    win_edit_set_wrap(g_edit, true);
    ASSERT_TRUE(win_edit_debug_capture_owner() == NULL);
    SendMessageW(g_edit, WM_LBUTTONUP, 0, MAKELPARAM((short)x0, (short)y1));
    ASSERT_TRUE(GetCapture() == NULL);
    win_edit_set_wrap(g_edit, false);
}

UTEST(Edit, WrapOffKeepsDragCapture)
{
    ASSERT_TRUE(env_ensure());
    open_text("one\r\ntwo");
    win_edit_set_wrap(g_edit, true);
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    (void)cw; (void)pr;
    int x0 = (int)pl;
    int y0 = (int)(pt + 0.5f * lh);
    int y1 = (int)(pt + 1.5f * lh);
    SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM((short)x0, (short)y0));
    SendMessageW(g_edit, WM_MOUSEMOVE, MK_LBUTTON,
                 MAKELPARAM((short)x0, (short)y1));
    ASSERT_TRUE(win_edit_debug_capture_owner() == g_edit);

    win_edit_set_wrap(g_edit, false);
    ASSERT_TRUE(win_edit_debug_capture_owner() == g_edit);
    SendMessageW(g_edit, WM_LBUTTONUP, 0, MAKELPARAM((short)x0, (short)y1));
    ASSERT_TRUE(win_edit_debug_capture_owner() == NULL);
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

UTEST(Edit, WordDragExtendsToPointerWord)
{
    ASSERT_TRUE(env_ensure());
    open_text("foo bar baz");
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    (void)pr;
    int y = (int)(pt + 0.5f * lh);
    int x = (int)(pl + 5.5f * cw);               /* inside "bar" */
    SendMessageW(g_edit, WM_LBUTTONDBLCLK, 0, MAKELPARAM((short)x, (short)y));

    /* the word under the pointer defines the edge, not the anchor word */
    int x_fwd = (int)(pl + 9.5f * cw);           /* inside "baz" */
    SendMessageW(g_edit, WM_MOUSEMOVE, MK_LBUTTON,
                 MAKELPARAM((short)x_fwd, (short)y));
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(4, v.sel_col0);
    ASSERT_EQ(11, v.sel_col1);
    ASSERT_EQ(11, v.caret_col);

    int x_back = (int)(pl + 1.5f * cw);          /* inside "foo" */
    SendMessageW(g_edit, WM_MOUSEMOVE, MK_LBUTTON,
                 MAKELPARAM((short)x_back, (short)y));
    v = cur_view();
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(4, v.sel_col1);
    ASSERT_EQ(0, v.caret_col);

    SendMessageW(g_edit, WM_LBUTTONUP, 0, MAKELPARAM((short)x_back, (short)y));
    v = cur_view();
    ASSERT_TRUE(v.has_selection);                /* the drag end keeps it */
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

    send_char('Z');                              /* replaces the rectangle */
    v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_TRUE(line_is(0, "abZdef"));
    ASSERT_TRUE(line_is(1, "abZ"));
}

UTEST(Edit, BlockPageMovesClampAndKeepColumn)
{
    ASSERT_TRUE(env_ensure());
    open_text("l0\nl1\nl2\nl3\nl4\nl5\nl6\nl7\nl8\nl9\n"
              "l10\nl11\nl12\nl13\nl14\nl15\nl16\nl17\nl18\nl19\n"
              "l20\nl21\nl22\nl23\nl24\nl25\nl26\nl27\nl28\nl29\n"
              "l30\nl31\nl32\nl33\nl34\nl35\nl36\nl37\nl38\nl39\n");
    click_at_cell(0, 2.0f);

    exec(BRED4CMD_BLOCK_PAGE_DOWN, true);
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_TRUE(v.blk_r1 > 0);
    ASSERT_EQ(2, v.blk_c0);
    ASSERT_EQ(2, v.blk_c1);

    for (int i = 0; i < 10; i++) exec(BRED4CMD_BLOCK_PAGE_DOWN, true);
    v = cur_view();
    ASSERT_EQ(g_doc->line_count - 1, v.blk_r1);

    for (int i = 0; i < 20; i++) exec(BRED4CMD_BLOCK_PAGE_UP, true);
    v = cur_view();
    ASSERT_TRUE(!v.has_selection || v.blk_r1 == 0);
}

UTEST(Edit, BlockCopyTabsWideShortRows)
{
    ASSERT_TRUE(env_ensure());
    open_text("\tab\r\nc\r\nde");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_debug_set_block(g_edit, 0, 1, 2, 4);
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(1, v.blk_c0);
    ASSERT_EQ(4, v.blk_c1);

    fake_clip_utf8("sentinel");
    win_toast_test_reset();
    exec(BRED4CMD_COPY, false);
    ASSERT_EQ(0u, win_toast_test_count());

    uint32_t n = 0;
    uint8_t *c = win_edit_fake_clipboard_copy(&n);
    ASSERT_TRUE(c != NULL);
    const char *expect = "   \r\n\r\ne";
    ASSERT_EQ((int64_t)strlen(expect), (int64_t)n);
    ASSERT_TRUE(memcmp(c, expect, n) == 0);
    free(c);
    ASSERT_EQ(BRD_SEL_BLOCK, (int)cur_view().sel_mode);
    vspace_off();

    vspace_on();
    fake_clip_utf8("sentinel");
    exec(BRED4CMD_COPY, false);
    c = win_edit_fake_clipboard_copy(&n);
    ASSERT_TRUE(c != NULL);
    expect = "   \r\n   \r\ne  ";
    ASSERT_EQ((int64_t)strlen(expect), (int64_t)n);
    ASSERT_TRUE(memcmp(c, expect, n) == 0);
    free(c);
    vspace_off();
}

UTEST(Edit, BlockCopyPartialWideUsesSpaces)
{
    ASSERT_TRUE(env_ensure());
    open_text("\xE4\xBD\xA0\xE5\xA5\xBD\r\nabcd");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);

    fake_clip_utf8("");
    exec(BRED4CMD_COPY, false);
    uint32_t n = 0;
    uint8_t *c = win_edit_fake_clipboard_copy(&n);
    ASSERT_TRUE(c != NULL);
    const char *expect = "  \r\nbc";
    ASSERT_EQ((int64_t)strlen(expect), (int64_t)n);
    ASSERT_TRUE(memcmp(c, expect, n) == 0);
    free(c);
}

UTEST(Edit, BlockCopyMarksColumn)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nwxyz");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);
    fake_clip_utf8("");
    exec(BRED4CMD_COPY, false);
    ASSERT_TRUE(win_edit_fake_clipboard_is_column());

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 2);
    fake_clip_utf8("");
    exec(BRED4CMD_COPY, false);
    ASSERT_FALSE(win_edit_fake_clipboard_is_column());
}

UTEST(Edit, ClipboardColumnFormatsRegistered)
{
    ASSERT_TRUE(env_ensure());
    ASSERT_TRUE(win_edit_debug_clip_format_column() != 0);
    ASSERT_TRUE(win_edit_debug_clip_format_vscode() != 0);

    open_text("abcd\r\nwxyz");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);
    ASSERT_TRUE(win_edit_can_copy(g_edit));
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    ASSERT_FALSE(win_edit_can_copy(g_edit));
}

UTEST(Edit, ClipboardVscodeJsonPayload)
{
    ASSERT_TRUE(env_ensure());
    const char text[] = "A\tB\r\nC\"D";
    uint32_t n = 0;
    uint8_t *json = win_edit_debug_clip_vscode_json(
        (const uint8_t *)text, (uint32_t)strlen(text), &n);
    ASSERT_TRUE(json != NULL);

    BrdJsonDom *dom = NULL;
    ASSERT_TRUE(brd_json_dom_parse((const char *)json, n, &dom));
    BrdJsonNode blk = brd_json_member(dom, 0, "isBlock");
    ASSERT_EQ(BRD_JSON_BOOL, brd_json_type(dom, blk));
    ASSERT_TRUE(brd_json_bool(dom, blk));

    BrdJsonNode arr = brd_json_member(dom, 0, "multicursorText");
    ASSERT_EQ(BRD_JSON_ARRAY, brd_json_type(dom, arr));
    ASSERT_EQ(2u, brd_json_array_len(dom, arr));
    uint32_t l0 = 0, l1 = 0;
    const char *s0 = brd_json_str(dom, brd_json_at(dom, arr, 0), &l0);
    const char *s1 = brd_json_str(dom, brd_json_at(dom, arr, 1), &l1);
    ASSERT_EQ(3u, l0);
    ASSERT_TRUE(memcmp(s0, "A\tB", 3) == 0);
    ASSERT_EQ(3u, l1);
    ASSERT_TRUE(memcmp(s1, "C\"D", 3) == 0);

    brd_json_dom_free(dom);
    free(json);
}

UTEST(Edit, PlainPasteHotkeyCtrlShiftV)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nwxyz");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);
    fake_clip_column_utf8("X\r\nY");
    win_edit_debug_hotkey(g_edit, 'V', true, false, true);
    ASSERT_EQ(4, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "aX"));
    ASSERT_TRUE(line_is(3, "Yz"));
}

UTEST(Edit, BlockCopyFullTabKeepsTab)
{
    ASSERT_TRUE(env_ensure());
    open_text("\tab");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_debug_set_block(g_edit, 0, 0, 0, 4);
    fake_clip_utf8("");
    exec(BRED4CMD_COPY, false);
    uint32_t n = 0;
    uint8_t *c = win_edit_fake_clipboard_copy(&n);
    ASSERT_TRUE(c != NULL);
    ASSERT_EQ(1, (int64_t)n);
    ASSERT_TRUE(c[0] == '\t');
    free(c);
    vspace_off();
}

UTEST(Edit, BlockPasteRowsByRows)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nwxyz");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);
    fake_clip_column_utf8("XY\r\nPQ");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "aXYd"));
    ASSERT_TRUE(line_is(1, "wPQz"));
    ASSERT_FALSE(cur_view().has_selection);
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(3, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "abcd"));
    ASSERT_TRUE(line_is(1, "wxyz"));
    ASSERT_EQ(BRD_SEL_BLOCK, (int)cur_view().sel_mode);

    exec(BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, "aXYd"));
    ASSERT_TRUE(line_is(1, "wPQz"));
}

UTEST(Edit, BlockPasteEmptyPastEolIsNoop)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab");
    win_edit_debug_set_block(g_edit, 0, 3, 0, 5);
    fake_clip_utf8("");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_FALSE(brd_doc_can_undo(g_doc));
}

UTEST(Edit, ColumnPasteSplitsTab)
{
    ASSERT_TRUE(env_ensure());
    open_text("\tab\r\ncd");
    brd_doc_set_tab_size(g_doc, 4);
    vspace_on();
    click_at_cell(0, 2.5f);
    ASSERT_EQ(2, cur_view().caret_cell);
    fake_clip_column_utf8("X\r\nY");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "  X  ab"));
    ASSERT_TRUE(line_is(1, "cdY"));
    vspace_off();
}

UTEST(Edit, ColumnPasteVirtualCaret)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab");
    vspace_on();
    click_at_cell(0, 4.5f);
    ASSERT_EQ(4, cur_view().caret_cell);
    fake_clip_column_utf8("X");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "ab  X"));
    vspace_off();
}

UTEST(Edit, BlockPasteSingleLineAllRows)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nwxyz");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);
    fake_clip_utf8("Z");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "aZd"));
    ASSERT_TRUE(line_is(1, "wZz"));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
}

UTEST(Edit, BlockPasteNeqMDuplicates)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nefgh\r\nijkl");
    win_edit_debug_set_block(g_edit, 0, 1, 2, 3);
    fake_clip_utf8("A\r\nB");
    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(6, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "aA"));
    ASSERT_TRUE(line_is(1, "Bd"));
    ASSERT_TRUE(line_is(2, "eA"));
    ASSERT_TRUE(line_is(3, "Bh"));
    ASSERT_TRUE(line_is(4, "iA"));
    ASSERT_TRUE(line_is(5, "Bl"));
    BrdView v = cur_view();
    ASSERT_EQ(5, v.caret_row);
    ASSERT_EQ(1, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "abcd"));
    ASSERT_TRUE(line_is(2, "ijkl"));
    ASSERT_EQ(BRD_SEL_BLOCK, (int)cur_view().sel_mode);
}

UTEST(Edit, BlockPasteMarkerKeepsTrailingEmpty)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nefgh\r\nijkl");
    win_edit_debug_set_block(g_edit, 0, 1, 2, 3);
    fake_clip_column_utf8("A\r\nB\r\n");
    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "aAd"));
    ASSERT_TRUE(line_is(1, "eBh"));
    ASSERT_TRUE(line_is(2, "il"));
}

UTEST(Edit, BlockPasteNoMarkerStripsTrailingEol)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nwxyz");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);
    fake_clip_utf8("x\r\n");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "axd"));
    ASSERT_TRUE(line_is(1, "wxz"));
}

UTEST(Edit, BlockPasteEmptyClipClearsRectangle)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nwxyz");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);
    fake_clip_utf8("");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "ad"));
    ASSERT_TRUE(line_is(1, "wz"));
    ASSERT_FALSE(cur_view().has_selection);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "abcd"));
    ASSERT_TRUE(line_is(1, "wxyz"));
    ASSERT_EQ(BRD_SEL_BLOCK, (int)cur_view().sel_mode);
}

UTEST(Edit, PasteEmptyClipAtCaretIsNoop)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc");
    win_edit_debug_set_selection(g_edit, 0, 1, 0, 1);
    fake_clip_utf8("");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "abc"));
    ASSERT_FALSE(brd_doc_can_undo(g_doc));
}

UTEST(Edit, ColumnPasteAtCaretPadsRight)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nxy");
    win_edit_debug_set_selection(g_edit, 0, 1, 0, 1);
    fake_clip_column_utf8("A\r\nBB");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "aA bcd"));
    ASSERT_TRUE(line_is(1, "xBBy"));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(3, v.caret_col);
}

UTEST(Edit, ColumnPasteGrowsEof)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc");
    win_edit_debug_set_selection(g_edit, 0, 1, 0, 1);
    fake_clip_column_utf8("A\r\nB\r\nC");
    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "aAbc"));
    ASSERT_TRUE(line_is(1, " B"));
    ASSERT_TRUE(line_is(2, " C"));
    BrdView v = cur_view();
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
}

UTEST(Edit, ColumnPasteOverStreamSelection)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nwxyz");
    win_edit_debug_set_selection(g_edit, 0, 1, 0, 3);
    fake_clip_column_utf8("X\r\nY");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "aXd"));
    ASSERT_TRUE(line_is(1, "wYxyz"));
}

UTEST(Edit, ColumnPasteUnderWrap)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcdef\r\nghijkl");
    win_edit_set_wrap(g_edit, true);
    win_edit_debug_set_selection(g_edit, 0, 2, 0, 2);
    fake_clip_column_utf8("X\r\nY");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "abXcdef"));
    ASSERT_TRUE(line_is(1, "ghYijkl"));
    win_edit_set_wrap(g_edit, false);
}

/* §4 two-stage Home/End under wrap: the first press lands on the visual
 * row boundary, the repeat goes to the real line edge. The viewport in
 * tests is narrower than a 400-char line, so the row always wraps. */
UTEST(Edit, LineEndHomeTwoStageUnderWrap)
{
    ASSERT_TRUE(env_ensure());
    enum { LEN = 400 };
    char *text = (char *)malloc((size_t)LEN + 4);
    ASSERT_TRUE(text != NULL);
    memset(text, 'a', LEN);
    memcpy(text + LEN, "\r\nz", 4);
    open_text(text);
    free(text);
    win_edit_set_wrap(g_edit, true);
    win_edit_debug_set_selection(g_edit, 0, 150, 0, 150);

    exec(BRED4CMD_LINE_END, false);
    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    int boundary = v.caret_col;
    ASSERT_TRUE(boundary > 150 && boundary < LEN);
    exec(BRED4CMD_LINE_END, false);
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(LEN, v.caret_col);
    exec(BRED4CMD_LINE_END, false);
    ASSERT_EQ(LEN, cur_view().caret_col);

    exec(BRED4CMD_LINE_START, false);
    v = cur_view();
    int start = v.caret_col;
    ASSERT_TRUE(start > 0 && start < LEN);
    exec(BRED4CMD_LINE_START, false);
    ASSERT_EQ(0, cur_view().caret_col);
    exec(BRED4CMD_LINE_START, false);
    ASSERT_EQ(0, cur_view().caret_col);

    /* any other move disarms the stage */
    win_edit_debug_set_selection(g_edit, 0, 150, 0, 150);
    exec(BRED4CMD_LINE_END, false);
    boundary = cur_view().caret_col;
    ASSERT_TRUE(boundary < LEN);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_LINE_END, false);
    v = cur_view();
    ASSERT_TRUE(v.caret_col < LEN);

    /* non-wrap keeps the one-press logical end */
    win_edit_set_wrap(g_edit, false);
    win_edit_debug_set_selection(g_edit, 0, 150, 0, 150);
    exec(BRED4CMD_LINE_END, false);
    ASSERT_EQ(LEN, cur_view().caret_col);
}

UTEST(Edit, PlainPasteForcesFull)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nwxyz");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);
    fake_clip_column_utf8("X\r\nY");
    exec(BRED4CMD_PASTE_PLAIN, false);
    ASSERT_EQ(4, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "aX"));
    ASSERT_TRUE(line_is(1, "Yd"));
    ASSERT_TRUE(line_is(2, "wX"));
    ASSERT_TRUE(line_is(3, "Yz"));
    BrdView v = cur_view();
    ASSERT_EQ(3, v.caret_row);
    ASSERT_EQ(1, v.caret_col);
}

UTEST(Edit, OverwritePasteReplacesClusters)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd");
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
    fake_clip_utf8("XY");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "XYcd"));

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "abcd"));
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
}

UTEST(Edit, OverwritePasteLongerThanRest)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd");
    win_edit_debug_set_selection(g_edit, 0, 1, 0, 1);
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
    fake_clip_utf8("XYZ123");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "aXYZ123"));
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
}

UTEST(Edit, OverwritePasteSelectionWins)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd");
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 1);
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
    fake_clip_utf8("XY");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "XYbcd"));
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
}

UTEST(Edit, OverwriteColumnPaste)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\n12");
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
    fake_clip_column_utf8("XY\r\nAB");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "XYcd"));
    ASSERT_TRUE(line_is(1, "AB"));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
}

UTEST(Edit, BlockPasteNotAffectedByOverwrite)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nwxyz");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
    fake_clip_utf8("Z");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "aZd"));
    ASSERT_TRUE(line_is(1, "wZz"));
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
}

UTEST(Edit, BlockDeleteTabSplitShortRowsOneUndo)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\tbc\r\nd\r\nefgh");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_debug_set_block(g_edit, 0, 2, 2, 4);

    exec(BRED4CMD_DELETE_FWD, false);
    ASSERT_TRUE(line_is(0, "a bc"));
    ASSERT_TRUE(line_is(1, "d"));
    ASSERT_TRUE(line_is(2, "ef"));
    BrdView v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_TRUE(v.sel_mode != BRD_SEL_BLOCK);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "a\tbc"));
    ASSERT_TRUE(line_is(1, "d"));
    ASSERT_TRUE(line_is(2, "efgh"));
    v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(2, v.blk_c0);
    ASSERT_EQ(4, v.blk_c1);

    exec(BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, "a bc"));
    ASSERT_TRUE(line_is(2, "ef"));
}

UTEST(Edit, BlockTypingReplacesRowsOneUndo)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc\r\ndef");
    win_edit_debug_set_block(g_edit, 0, 0, 1, 2);

    send_char('X');
    ASSERT_TRUE(line_is(0, "Xc"));
    ASSERT_TRUE(line_is(1, "Xf"));
    ASSERT_FALSE(cur_view().has_selection);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "abc"));
    ASSERT_TRUE(line_is(1, "def"));
    ASSERT_EQ(BRD_SEL_BLOCK, (int)cur_view().sel_mode);

    exec(BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, "Xc"));
    ASSERT_TRUE(line_is(1, "Xf"));
}

UTEST(Edit, BlockTypingSplitsTabAtEdges)
{
    ASSERT_TRUE(env_ensure());
    open_text("\tab\r\ncd");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);

    send_char('X');
    ASSERT_TRUE(line_is(0, " X ab"));
    ASSERT_TRUE(line_is(1, "cX"));

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "\tab"));
    ASSERT_TRUE(line_is(1, "cd"));
    ASSERT_EQ(BRD_SEL_BLOCK, (int)cur_view().sel_mode);
}

UTEST(Edit, BlockCutCopiesDeletesAndRestoresBlockOnUndo)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nwxyz");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);
    fake_clip_utf8("");
    win_toast_test_reset();

    exec(BRED4CMD_CUT, false);
    ASSERT_EQ(0u, win_toast_test_count());
    uint32_t n = 0;
    uint8_t *c = win_edit_fake_clipboard_copy(&n);
    ASSERT_TRUE(c != NULL);
    const char *expect = "bc\r\nxy";
    ASSERT_EQ((int64_t)strlen(expect), (int64_t)n);
    ASSERT_TRUE(memcmp(c, expect, n) == 0);
    free(c);
    ASSERT_TRUE(line_is(0, "ad"));
    ASSERT_TRUE(line_is(1, "wz"));
    ASSERT_FALSE(cur_view().has_selection);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "abcd"));
    ASSERT_TRUE(line_is(1, "wxyz"));
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(1, v.blk_c0);
    ASSERT_EQ(3, v.blk_c1);

    exec(BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, "ad"));
    ASSERT_TRUE(line_is(1, "wz"));
}

UTEST(Edit, BlockTabIndentZoneShiftsSelection)
{
    ASSERT_TRUE(env_ensure());
    open_text("    a\r\n    b");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_debug_set_block(g_edit, 0, 0, 1, 2);

    win_edit_debug_tab(g_edit, false);
    ASSERT_TRUE(line_is(0, "        a"));
    ASSERT_TRUE(line_is(1, "        b"));
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(4, v.blk_c0);
    ASSERT_EQ(6, v.blk_c1);

    win_edit_debug_tab(g_edit, true);
    ASSERT_TRUE(line_is(0, "    a"));
    ASSERT_TRUE(line_is(1, "    b"));
    v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(0, v.blk_c0);
    ASSERT_EQ(2, v.blk_c1);
}

UTEST(Edit, BlockTabTextAtColumnZeroReplacesRectangle)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\r\ncd");
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_SPACES);
    win_edit_debug_set_block(g_edit, 0, 0, 1, 2);

    win_edit_debug_tab(g_edit, false);
    ASSERT_TRUE(line_is(0, "    "));
    ASSERT_TRUE(line_is(1, "    "));
    ASSERT_FALSE(cur_view().has_selection);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_TRUE(line_is(1, "cd"));
    ASSERT_EQ(BRD_SEL_BLOCK, (int)cur_view().sel_mode);
}

UTEST(Edit, BlockTabTextReplacesWithSpaces)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nwxyz");
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_SPACES);
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);

    win_edit_debug_tab(g_edit, false);
    ASSERT_TRUE(line_is(0, "a   d"));
    ASSERT_TRUE(line_is(1, "w   z"));
    ASSERT_FALSE(cur_view().has_selection);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "abcd"));
    ASSERT_TRUE(line_is(1, "wxyz"));
    ASSERT_EQ(BRD_SEL_BLOCK, (int)cur_view().sel_mode);
}

UTEST(Edit, BlockShiftTabRemovesLeftWhitespace)
{
    ASSERT_TRUE(env_ensure());
    open_text("    ab\r\n    cd");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_debug_set_block(g_edit, 0, 4, 1, 6);

    win_edit_debug_tab(g_edit, true);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_TRUE(line_is(1, "cd"));
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(0, v.blk_c0);
    ASSERT_EQ(2, v.blk_c1);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "    ab"));
    ASSERT_TRUE(line_is(1, "    cd"));
    v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(4, v.blk_c0);
    ASSERT_EQ(6, v.blk_c1);
}

UTEST(Edit, BlockDeleteLeavesPartialWideGlyphs)
{
    ASSERT_TRUE(env_ensure());
    open_text("\xE4\xBD\xA0\xE5\xA5\xBD\r\nabcd");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);

    exec(BRED4CMD_DELETE_FWD, false);
    ASSERT_TRUE(line_is(0, "\xE4\xBD\xA0\xE5\xA5\xBD"));
    ASSERT_TRUE(line_is(1, "ad"));
    ASSERT_FALSE(cur_view().has_selection);
}

UTEST(Edit, BlockTypingPadsVirtualCells)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\r\ncd");
    vspace_on();
    win_edit_debug_set_block(g_edit, 0, 3, 1, 4);

    send_char('X');
    ASSERT_TRUE(line_is(0, "ab X"));
    ASSERT_TRUE(line_is(1, "cd X"));
    vspace_off();
}

UTEST(Edit, AxisTypingInsertsOnAllRowsOneUndo)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\r\ncd\r\nef");
    win_edit_debug_set_block(g_edit, 0, 1, 2, 1);

    send_char('X');
    ASSERT_TRUE(line_is(0, "aXb"));
    ASSERT_TRUE(line_is(1, "cXd"));
    ASSERT_TRUE(line_is(2, "eXf"));
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.blk_r0);
    ASSERT_EQ(2, v.blk_r1);
    ASSERT_EQ(2, v.blk_c0);
    ASSERT_EQ(2, v.blk_c1);
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(2, v.caret_cell);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_TRUE(line_is(1, "cd"));
    ASSERT_TRUE(line_is(2, "ef"));
    v = cur_view();
    ASSERT_EQ(1, v.blk_c0);
    ASSERT_EQ(1, v.blk_c1);

    exec(BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, "aXb"));
    ASSERT_TRUE(line_is(1, "cXd"));
    ASSERT_TRUE(line_is(2, "eXf"));
    ASSERT_EQ(2, cur_view().blk_c0);
}

UTEST(Edit, AxisTypingPadsPastEol)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcdef\r\nab");
    win_edit_debug_set_block(g_edit, 0, 5, 1, 5);

    send_char('X');
    ASSERT_TRUE(line_is(0, "abcdeXf"));
    ASSERT_TRUE(line_is(1, "ab   X"));
    ASSERT_EQ(6, cur_view().blk_c0);
}

UTEST(Edit, AxisTypingSplitsTab)
{
    ASSERT_TRUE(env_ensure());
    open_text("\tab\r\n\tcd");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_debug_set_block(g_edit, 0, 1, 1, 1);

    send_char('X');
    ASSERT_TRUE(line_is(0, " X   ab"));
    ASSERT_TRUE(line_is(1, " X   cd"));
    ASSERT_EQ(2, cur_view().blk_c0);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "\tab"));
    ASSERT_TRUE(line_is(1, "\tcd"));
}

UTEST(Edit, AxisTypingWideGlyphBoundary)
{
    ASSERT_TRUE(env_ensure());
    open_text("\xE4\xBD\xA0" "a\r\nbc");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 1);

    send_char('X');
    ASSERT_TRUE(line_is(0, "\xE4\xBD\xA0" "Xa"));
    ASSERT_TRUE(line_is(1, "bXc"));
}

UTEST(Edit, AxisBackspaceDeletesPerRow)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nefgh");
    win_edit_debug_set_block(g_edit, 0, 2, 1, 2);

    exec(BRED4CMD_DELETE_BACK, false);
    ASSERT_TRUE(line_is(0, "acd"));
    ASSERT_TRUE(line_is(1, "egh"));
    ASSERT_EQ(1, cur_view().blk_c0);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "abcd"));
    ASSERT_TRUE(line_is(1, "efgh"));
    ASSERT_EQ(2, cur_view().blk_c0);
}

UTEST(Edit, AxisBackspaceVirtualIsCaretOnly)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\r\ncd");
    win_edit_debug_set_block(g_edit, 0, 4, 1, 4);

    exec(BRED4CMD_DELETE_BACK, false);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_TRUE(line_is(1, "cd"));
    ASSERT_EQ(3, cur_view().blk_c0);
    ASSERT_FALSE(brd_doc_can_undo(g_doc));
}

UTEST(Edit, AxisBackspaceAtCol0JoinsRowsCollapses)
{
    ASSERT_TRUE(env_ensure());
    open_text("aa\r\nbb\r\ncc");
    win_edit_debug_set_block(g_edit, 0, 0, 2, 0);

    exec(BRED4CMD_DELETE_BACK, false);
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "aabbcc"));
    BrdView v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(4, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "aa"));
    ASSERT_TRUE(line_is(1, "bb"));
    ASSERT_TRUE(line_is(2, "cc"));
    v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(0, v.blk_c0);
    ASSERT_EQ(0, v.blk_c1);
    ASSERT_EQ(2, v.blk_r1);
}

UTEST(Edit, AxisDeleteAtEolJoinsRowsCollapses)
{
    ASSERT_TRUE(env_ensure());
    open_text("aa\r\nbb\r\ncc");
    win_edit_debug_set_block(g_edit, 2, 2, 0, 2);

    exec(BRED4CMD_DELETE_FWD, false);
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "aabbcc"));
    BrdView v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_EQ(2, cur_view().blk_c0);
}

UTEST(Edit, AxisDeletePerRowKeepsAxis)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nefgh");
    win_edit_debug_set_block(g_edit, 0, 2, 1, 2);

    exec(BRED4CMD_DELETE_FWD, false);
    ASSERT_TRUE(line_is(0, "abd"));
    ASSERT_TRUE(line_is(1, "efh"));
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(2, v.blk_c0);
    ASSERT_EQ(2, v.blk_c1);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "abcd"));
    ASSERT_TRUE(line_is(1, "efgh"));
}

UTEST(Edit, AxisDeleteMixedShortLongRowsCollapses)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nab\r\nXY");
    win_edit_debug_set_block(g_edit, 0, 2, 1, 2);

    exec(BRED4CMD_DELETE_FWD, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "abd"));
    ASSERT_TRUE(line_is(1, "abXY"));
    BrdView v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(2, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "abcd"));
    ASSERT_TRUE(line_is(1, "ab"));
    ASSERT_TRUE(line_is(2, "XY"));
}

UTEST(Edit, AxisTabInsertsAndAdvances)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\r\ncd");
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_SPACES);
    win_edit_debug_set_block(g_edit, 0, 1, 1, 1);

    win_edit_debug_tab(g_edit, false);
    ASSERT_TRUE(line_is(0, "a   b"));
    ASSERT_TRUE(line_is(1, "c   d"));
    ASSERT_EQ(4, cur_view().blk_c0);
    ASSERT_EQ(0, cur_view().blk_r0);
    ASSERT_EQ(1, cur_view().blk_r1);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_TRUE(line_is(1, "cd"));
    ASSERT_EQ(1, cur_view().blk_c0);
}

UTEST(Edit, AxisShiftTabRemovesLeftSpaces)
{
    ASSERT_TRUE(env_ensure());
    open_text("    ab\r\n  cd");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_debug_set_block(g_edit, 0, 4, 1, 4);

    win_edit_debug_tab(g_edit, true);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_TRUE(line_is(1, "  cd"));
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(0, v.blk_c0);
    ASSERT_EQ(0, v.blk_c1);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "    ab"));
    ASSERT_TRUE(line_is(1, "  cd"));
    ASSERT_EQ(4, cur_view().blk_c0);
}

UTEST(Edit, AxisEndAlignsAtActiveLineEnd)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nab\r\na");
    win_edit_debug_set_block(g_edit, 2, 1, 0, 1);

    exec(BRED4CMD_LINE_END, false);
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.blk_r0);
    ASSERT_EQ(2, v.blk_r1);
    ASSERT_EQ(4, v.blk_c0);
    ASSERT_EQ(4, v.blk_c1);
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(4, v.caret_cell);
    ASSERT_TRUE(line_is(0, "abcd"));
}

UTEST(Edit, AxisHomeFirstNonspaceThenZero)
{
    ASSERT_TRUE(env_ensure());
    open_text("    ab\r\n  cd");
    win_edit_debug_set_block(g_edit, 1, 6, 0, 6);

    exec(BRED4CMD_LINE_START, false);
    BrdView v = cur_view();
    ASSERT_EQ(4, v.blk_c0);
    ASSERT_EQ(4, v.caret_cell);

    exec(BRED4CMD_LINE_START, false);
    v = cur_view();
    ASSERT_EQ(0, v.blk_c0);
    ASSERT_EQ(0, v.caret_cell);
    ASSERT_EQ(0, v.blk_r0);
    ASSERT_EQ(1, v.blk_r1);
}

UTEST(Edit, AxisBackspaceInsideTab)
{
    ASSERT_TRUE(env_ensure());
    open_text("\tab\r\n\tcd");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_debug_set_block(g_edit, 0, 2, 1, 2);

    exec(BRED4CMD_DELETE_BACK, false);
    ASSERT_TRUE(line_is(0, "   ab"));
    ASSERT_TRUE(line_is(1, "   cd"));
    ASSERT_EQ(1, cur_view().blk_c0);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "\tab"));
    ASSERT_TRUE(line_is(1, "\tcd"));
}

UTEST(Edit, AxisDeleteWideGlyphWhole)
{
    ASSERT_TRUE(env_ensure());
    open_text("\xE4\xBD\xA0" "a\r\nbc");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 1);

    exec(BRED4CMD_DELETE_FWD, false);
    ASSERT_TRUE(line_is(0, "a"));
    ASSERT_TRUE(line_is(1, "b"));
    ASSERT_EQ(1, cur_view().blk_c0);
}

UTEST(Edit, AxisEnterSplitsTab)
{
    ASSERT_TRUE(env_ensure());
    open_text("\tab\r\n\tcd");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_debug_set_block(g_edit, 0, 1, 1, 1);

    send_char(L'\r');
    ASSERT_EQ(4, g_doc->line_count);
    ASSERT_TRUE(line_is(0, " "));
    ASSERT_TRUE(line_is(1, "   ab"));
    ASSERT_TRUE(line_is(2, " "));
    ASSERT_TRUE(line_is(3, "   cd"));
    BrdView v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(3, v.caret_row);
    ASSERT_EQ(0, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "\tab"));
    ASSERT_TRUE(line_is(1, "\tcd"));
}

UTEST(Edit, AxisEndCollapsesRectangularBlock)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nab");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 3);

    exec(BRED4CMD_LINE_END, false);
    ASSERT_TRUE(line_is(0, "abcd"));
    ASSERT_TRUE(line_is(1, "ab"));
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.blk_r0);
    ASSERT_EQ(1, v.blk_r1);
    ASSERT_EQ(2, v.blk_c0);
    ASSERT_EQ(2, v.blk_c1);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(2, v.caret_cell);
    ASSERT_FALSE(brd_doc_can_undo(g_doc));
}

UTEST(Edit, AxisEnterSplitsRowsCollapses)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nefgh");
    win_edit_debug_set_block(g_edit, 0, 2, 1, 2);

    send_char(L'\r');
    ASSERT_EQ(4, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_TRUE(line_is(1, "cd"));
    ASSERT_TRUE(line_is(2, "ef"));
    ASSERT_TRUE(line_is(3, "gh"));
    BrdView v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(3, v.caret_row);
    ASSERT_EQ(0, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "abcd"));
    ASSERT_TRUE(line_is(1, "efgh"));
    ASSERT_EQ(2, cur_view().blk_c0);
}

UTEST(Edit, AxisEnterStaleMegaLineSplitsAtEnd)
{
    /* An unknown mega-line cell count is not EOL: a cell past the line
     * must still split the stale line at its end, not at column 0. */
    ASSERT_TRUE(env_ensure());
    size_t n = 500000;
    char *buf = (char *)malloc(n + 5);
    ASSERT_TRUE(buf != NULL);
    memset(buf, 'x', n);
    memcpy(buf + n, "\r\nab", 5);
    open_text(buf);
    free(buf);

    BrdEditInfo ei;
    int nr, nc;
    ASSERT_TRUE(brd_doc_insert_bytes(g_doc, 0, (int)n,
                                     (const uint8_t *)"\t", 1, &ei, &nr, &nc));
    ASSERT_TRUE((brd_doc_line(g_doc, 0)->flags & BRD_LF_CELLS_STALE) != 0);

    int32_t cell = 1000000;
    win_edit_debug_set_block(g_edit, 0, cell, 1, cell);
    send_char(L'\r');

    ASSERT_EQ(4, g_doc->line_count);
    ASSERT_EQ((uint32_t)n + 1, brd_doc_line_len(g_doc, 0));
    ASSERT_EQ(0u, brd_doc_line_len(g_doc, 1));
}

UTEST(Edit, AxisPasteRowWiseKeepsAxis)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nefgh");
    fake_clip_utf8("X\r\nY");
    win_edit_debug_set_block(g_edit, 0, 2, 1, 2);

    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "abXcd"));
    ASSERT_TRUE(line_is(1, "efYgh"));
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(3, v.blk_c0);
    ASSERT_EQ(3, v.blk_c1);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "abcd"));
    ASSERT_TRUE(line_is(1, "efgh"));
}

UTEST(Edit, AxisPasteSingleLineAllRows)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcd\r\nefgh");
    fake_clip_utf8("Z");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 1);

    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "aZbcd"));
    ASSERT_TRUE(line_is(1, "eZfgh"));
    ASSERT_EQ(2, cur_view().blk_c0);
}

UTEST(Edit, AxisPasteNeqMFullDupCollapses)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\r\ncd\r\nef");
    fake_clip_utf8("X\r\nY");
    win_edit_debug_set_block(g_edit, 0, 1, 2, 1);

    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(6, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "aX"));
    ASSERT_TRUE(line_is(1, "Yb"));
    ASSERT_TRUE(line_is(2, "cX"));
    ASSERT_TRUE(line_is(3, "Yd"));
    ASSERT_TRUE(line_is(4, "eX"));
    ASSERT_TRUE(line_is(5, "Yf"));
    BrdView v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(5, v.caret_row);
    ASSERT_EQ(1, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_EQ(1, cur_view().blk_c0);
}

UTEST(Edit, AxisPlainPasteForcesFull)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\r\ncd");
    fake_clip_utf8("X\r\nY");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 1);

    exec(BRED4CMD_PASTE_PLAIN, false);
    ASSERT_EQ(4, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "aX"));
    ASSERT_TRUE(line_is(1, "Yb"));
    ASSERT_TRUE(line_is(2, "cX"));
    ASSERT_TRUE(line_is(3, "Yd"));
    ASSERT_FALSE(cur_view().has_selection);
}

UTEST(Edit, AxisPlainPasteInsideTabSplitsIt)
{
    ASSERT_TRUE(env_ensure());
    open_text("\tab\r\n\tcd");
    brd_doc_set_tab_size(g_doc, 4);
    fake_clip_utf8("X\r\nY");
    win_edit_debug_set_block(g_edit, 0, 1, 1, 1);

    exec(BRED4CMD_PASTE_PLAIN, false);
    ASSERT_EQ(4, g_doc->line_count);
    ASSERT_TRUE(line_is(0, " X"));
    ASSERT_TRUE(line_is(1, "Y   ab"));
    ASSERT_TRUE(line_is(2, " X"));
    ASSERT_TRUE(line_is(3, "Y   cd"));
    ASSERT_EQ(3, cur_view().caret_row);
    ASSERT_EQ(1, cur_view().caret_col);
}

UTEST(Edit, AxisShiftTabNoWhitespaceIsNoop)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\r\ncd");
    win_edit_debug_set_block(g_edit, 0, 2, 1, 2);

    win_edit_debug_tab(g_edit, true);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_TRUE(line_is(1, "cd"));
    ASSERT_FALSE(brd_doc_can_undo(g_doc));
    ASSERT_EQ(2, cur_view().blk_c0);
}

UTEST(Edit, BlockMoveClampsAtLastLine)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab");
    exec(BRED4CMD_DOC_START, false);

    /* a line-down step on the only line must not build a rectangle that
     * reaches past the document */
    exec(BRED4CMD_BLOCK_LINE_DOWN, true);
    BrdView v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(BRD_SEL_NONE, (int)v.sel_mode);

    open_text("ab\r\ncd");
    exec(BRED4CMD_DOC_START, false);
    exec(BRED4CMD_BLOCK_LINE_DOWN, true);
    exec(BRED4CMD_BLOCK_CHAR_RIGHT, true);
    v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(0, v.blk_r0);
    ASSERT_EQ(1, v.blk_r1);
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
    brd_cells_recompute_max(g_doc);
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
    brd_cells_recompute_max(g_doc);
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
    brd_cells_recompute_max(g_doc);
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

UTEST(Edit, ClipEnvRoundTrip)
{
    ASSERT_TRUE(env_ensure());
    EditState *st = (EditState *)GetWindowLongPtrW(g_edit, GWLP_USERDATA);
    ASSERT_TRUE(st != NULL);
    fake_clip_utf8("sentinel");

    const char payload[] = "ab\ncd";
    ASSERT_TRUE(win_edit_clip_set(st, (const uint8_t *)payload,
                                  (uint32_t)(sizeof payload - 1), true));
    uint8_t *bytes = NULL;
    uint32_t len = 0;
    bool column = false;
    ASSERT_TRUE(win_edit_clip_get(st, &bytes, &len, &column));
    ASSERT_EQ((int64_t)(sizeof payload - 1), (int64_t)len);
    ASSERT_TRUE(column);
    ASSERT_TRUE(memcmp(bytes, payload, len) == 0);
    free(bytes);

    /* an empty copy never wiped the clipboard in the win engine */
    ASSERT_TRUE(win_edit_clip_set(st, NULL, 0, false));
    bytes = NULL;
    len = 0;
    column = false;
    ASSERT_TRUE(win_edit_clip_get(st, &bytes, &len, &column));
    ASSERT_EQ((int64_t)(sizeof payload - 1), (int64_t)len);
    ASSERT_TRUE(column);                 /* the previous state survives */
    ASSERT_TRUE(memcmp(bytes, payload, len) == 0);
    free(bytes);

    win_edit_use_fake_clipboard(NULL, 0);
}

UTEST(Edit, ClipboardSetTextUsesFakeClip)
{
    ASSERT_TRUE(env_ensure());
    fake_clip_utf8("");
    ASSERT_TRUE(win_edit_clipboard_set_text(NULL, L"C:\\dir\\file.txt"));
    uint32_t n = 0;
    uint8_t *c = win_edit_fake_clipboard_copy(&n);
    ASSERT_TRUE(c != NULL);
    ASSERT_EQ((int64_t)n, 15);
    ASSERT_TRUE(memcmp(c, "C:\\dir\\file.txt", 15) == 0);
    free(c);
    win_edit_use_fake_clipboard(NULL, 0);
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

UTEST(Edit, PasteSpacesIntoAutoTabsConvertsInsertedLines)
{
    ASSERT_TRUE(env_ensure());
    open_text("\tline");
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_AUTO);
    exec(BRED4CMD_DOC_START, false);
    fake_clip_utf8("    a\r\n    b");

    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "\ta"));
    ASSERT_TRUE(line_is(1, "\tb\tline"));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(2, v.caret_col);

    exec(BRED4CMD_UNDO, false);                  /* conversion only */
    ASSERT_TRUE(line_is(0, "    a"));
    ASSERT_TRUE(line_is(1, "    b\tline"));
    exec(BRED4CMD_UNDO, false);                  /* paste */
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "\tline"));

    exec(BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, "    a"));
    ASSERT_TRUE(line_is(1, "    b\tline"));
    exec(BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, "\ta"));
    ASSERT_TRUE(line_is(1, "\tb\tline"));
}

UTEST(Edit, PasteTabsIntoAutoSpacesConvertsInsertedLines)
{
    ASSERT_TRUE(env_ensure());
    open_text("    line");
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_AUTO);
    exec(BRED4CMD_DOC_START, false);
    fake_clip_utf8("\ta\r\n\tb");

    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "    a"));
    ASSERT_TRUE(line_is(1, "    b    line"));

    exec(BRED4CMD_UNDO, false);                  /* conversion only */
    ASSERT_TRUE(line_is(0, "\ta"));
    ASSERT_TRUE(line_is(1, "\tb    line"));
    exec(BRED4CMD_UNDO, false);                  /* paste */
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "    line"));
}

UTEST(Edit, PasteMidLineKeepsFirstLineIndent)
{
    ASSERT_TRUE(env_ensure());
    open_text("    ab");
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_AUTO);
    exec(BRED4CMD_LINE_END, false);
    fake_clip_utf8("\tzz\r\n\tqq");

    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "    ab\tzz"));
    ASSERT_TRUE(line_is(1, "    qq"));

    exec(BRED4CMD_UNDO, false);                  /* conversion only */
    ASSERT_TRUE(line_is(0, "    ab\tzz"));
    ASSERT_TRUE(line_is(1, "\tqq"));
    exec(BRED4CMD_UNDO, false);                  /* paste */
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "    ab"));
}

UTEST(Edit, PasteTrailingEolKeepsTailLineIndent)
{
    ASSERT_TRUE(env_ensure());
    open_text("        x");
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_TABS);
    exec(BRED4CMD_DOC_START, false);
    fake_clip_utf8("hi\r\n");                   /* trailing EOL: 2nd line is the tail */

    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "hi"));
    ASSERT_TRUE(line_is(1, "        x"));       /* receiver tail, not an inserted line */

    exec(BRED4CMD_UNDO, false);                  /* paste is the only record */
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "        x"));
    ASSERT_FALSE(brd_doc_can_undo(g_doc));
}

UTEST(Edit, PasteTrailingEolKeepsLineRemainder)
{
    ASSERT_TRUE(env_ensure());
    open_text("  ab        cd");
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_TABS);
    exec(BRED4CMD_DOC_START, false);
    for (int i = 0; i < 4; i++) exec(BRED4CMD_CHAR_RIGHT, false);
    fake_clip_utf8("\tzz\r\n");                 /* mid-line paste, empty last segment */

    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "  ab\tzz"));
    ASSERT_TRUE(line_is(1, "        cd"));      /* original remainder, not converted */

    exec(BRED4CMD_UNDO, false);                  /* paste is the only record */
    ASSERT_TRUE(line_is(0, "  ab        cd"));
    ASSERT_FALSE(brd_doc_can_undo(g_doc));
}

UTEST(Edit, PasteAutoWithoutSamplesDoesNotConvert)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_AUTO);
    exec(BRED4CMD_DOC_START, false);
    fake_clip_utf8("\ta\r\n\tb");

    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "\ta"));
    ASSERT_TRUE(line_is(1, "\tb"));

    exec(BRED4CMD_UNDO, false);                  /* paste is the only record */
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, ""));
}

UTEST(Edit, PasteIndentConversionUnderWrap)
{
    ASSERT_TRUE(env_ensure());
    open_text("\tline\r\n\tsecond");
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_AUTO);
    win_edit_set_wrap(g_edit, true);
    exec(BRED4CMD_DOC_START, false);
    fake_clip_utf8("    a\r\n    b");

    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "\ta"));
    ASSERT_TRUE(line_is(1, "\tb\tline"));
    ASSERT_TRUE(line_is(2, "\tsecond"));

    exec(BRED4CMD_UNDO, false);                  /* conversion only */
    ASSERT_TRUE(line_is(0, "    a"));
    ASSERT_TRUE(line_is(1, "    b\tline"));
    exec(BRED4CMD_UNDO, false);                  /* paste */
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "\tline"));
    ASSERT_TRUE(line_is(1, "\tsecond"));
    win_edit_set_wrap(g_edit, false);
}

/* The post-paste conversion changes the byte length of the receiver row
 * without moving its cell breaks: the wrap layout measured for the insert
 * must not keep the old row byte offsets. */
UTEST(Edit, PasteConversionInvalidatesWrap)
{
    ASSERT_TRUE(env_ensure());
    enum { FILL = 400 };
    char *text = (char *)malloc(FILL + 6);
    ASSERT_TRUE(text != NULL);
    memset(text, 'a', FILL);
    memcpy(text + FILL, "\r\n\tzz", 6);
    open_text(text);
    free(text);
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_AUTO);
    win_edit_set_wrap(g_edit, true);
    exec(BRED4CMD_DOC_START, false);
    fake_clip_utf8("        X");

    exec(BRED4CMD_PASTE, false);
    BrdLineBytes lb = brd_doc_line_bytes(g_doc, 0);
    ASSERT_EQ(2 + 1 + FILL, (int)lb.len);
    ASSERT_TRUE(memcmp(lb.ptr, "\t\tX", 3) == 0);

    uint32_t len = brd_doc_line_len(g_doc, 0);
    for (uint32_t col = len - 50; col <= len; col += 7) {
        ASSERT_EQ((int)brd_grid_cell_of_col(g_doc, 0, col),
                  (int)win_edit_cell_of_col(g_edit, 0, col));
    }
    win_edit_set_wrap(g_edit, false);
}

UTEST(Edit, PasteOverSelectionConvertsInsertedLines)
{
    ASSERT_TRUE(env_ensure());
    open_text("    line\r\n    keep");
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_AUTO);
    win_edit_debug_set_selection(g_edit, 0, 0, 1, 0);
    fake_clip_utf8("\ta\r\n\tb");

    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "    a"));
    ASSERT_TRUE(line_is(1, "    b    keep"));

    exec(BRED4CMD_UNDO, false);                  /* conversion only */
    ASSERT_TRUE(line_is(0, "\ta"));
    ASSERT_TRUE(line_is(1, "\tb    keep"));
    exec(BRED4CMD_UNDO, false);                  /* delete + paste group */
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "    line"));
    ASSERT_TRUE(line_is(1, "    keep"));
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(1, v.sel_row1);
    ASSERT_EQ(0, v.sel_col1);
}

UTEST(Edit, PasteAtVirtualCellConvertsFollowingLines)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\r\n    x");
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_AUTO);
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);            /* virtual cell 3 */
    fake_clip_utf8("Z\r\n\tq");

    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "ab Z"));
    ASSERT_TRUE(line_is(1, "    q"));
    ASSERT_TRUE(line_is(2, "    x"));

    exec(BRED4CMD_UNDO, false);                  /* conversion only */
    ASSERT_TRUE(line_is(0, "ab Z"));
    ASSERT_TRUE(line_is(1, "\tq"));
    ASSERT_TRUE(line_is(2, "    x"));
    exec(BRED4CMD_UNDO, false);                  /* paste */
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_TRUE(line_is(1, "    x"));
    vspace_off();
}

UTEST(Edit, PasteEmptyOverSelectionDeletesAndUndoes)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc");
    fake_clip_utf8("");                         /* empty clip */
    win_edit_debug_set_selection(g_edit, 0, 1, 0, 2);

    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "ac"));
    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(1, v.caret_col);

    /* the delete is one undoable step; the empty insert leaves no op
     * behind that could block it */
    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "abc"));
    v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(1, v.sel_col0);
    ASSERT_EQ(0, v.sel_row1);
    ASSERT_EQ(2, v.sel_col1);
}

UTEST(Edit, PasteEmptyWithoutSelectionKeepsUndoStack)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc");

    fake_clip_utf8("X");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "Xabc"));

    fake_clip_utf8("");                         /* nothing to paste */
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "Xabc"));

    exec(BRED4CMD_UNDO, false);                 /* undoes the "X" paste */
    ASSERT_TRUE(line_is(0, "abc"));
    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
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

/* Resize so that floor((client.right - pl - pr)/cw) == fit. The window
 * keeps its vertical scrollbar, so the client width trails the outer one
 * by a fixed delta measured on a probe resize. */
static void resize_to_fit(int fit, int h)
{
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    RECT rc;
    int probe = 500;
    MoveWindow(g_edit, 0, 0, probe, h, TRUE);
    SendMessageW(g_edit, WM_SIZE, 0, MAKELPARAM(probe, h));
    GetClientRect(g_edit, &rc);
    int delta = probe - (int)rc.right;
    int outer = delta + (int)((float)pl + ((float)fit + 0.5f) * cw
                             + (float)pr);
    for (int i = 0; i < 4; i++) {
        resize_edit(outer, h);
        GetClientRect(g_edit, &rc);
        int got = (int)(((float)rc.right - pl - pr) / cw);
        if (got == fit) return;
        outer += (int)((float)(fit - got) * cw);
    }
}

/* A 300-cell line seen through a ~10-cell viewport: the row cache
 * slice must not leak its edges into caret math (End/Home bugs). */
static void open_narrow_long_line(void)
{
    static char long_line[301];
    memset(long_line, 'a', 300);
    long_line[300] = 0;
    open_text(long_line);
    brd_cells_recompute_max(g_doc);   /* live app does this at open */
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
 * is even lower priority than WM_PAINT). Timings use the virtual clock
 * (win_edit_debug_advance_ms); WM_TIMER must advance them as well. */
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
        win_edit_debug_advance_ms(g_edit, 50);
        SendMessageW(g_edit, WM_TIMER, TIMER_AUTOSCROLL, 0);
    }
    early = cur_view().v_scroll - a0;
    ASSERT_TRUE(early >= 2);

    for (int i = 0; i < 16; i++) {
        win_edit_debug_advance_ms(g_edit, 50);
        SendMessageW(g_edit, WM_TIMER, TIMER_AUTOSCROLL, 0);
    }
    int late = cur_view().v_scroll - a0 - early;
    ASSERT_TRUE(late > early * 3);

    int c0 = cur_view().v_scroll;
    for (int i = 0; i < 8; i++) {
        win_edit_debug_advance_ms(g_edit, 50);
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
        win_edit_debug_advance_ms(g_edit, 50);
        SendMessageW(g_edit, WM_TIMER, TIMER_AUTOSCROLL, 0);
    }
    early = cur_view().h_scroll - h0;
    ASSERT_TRUE(early >= 2);

    for (int i = 0; i < 16; i++) {
        win_edit_debug_advance_ms(g_edit, 50);
        SendMessageW(g_edit, WM_TIMER, TIMER_AUTOSCROLL, 0);
    }
    int late = cur_view().h_scroll - h0 - early;
    ASSERT_TRUE(late > early * 3);

    /* back inside the text area: the axis disarms, ticks become no-ops */
    SendMessageW(g_edit, WM_MOUSEMOVE, 0, MAKELPARAM(100, y));
    int c0 = cur_view().h_scroll;
    for (int i = 0; i < 8; i++) {
        win_edit_debug_advance_ms(g_edit, 50);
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
        win_edit_debug_advance_ms(g_edit, 50);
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

    /* acquire the focus before scrolling so a reveal cannot reset h_scroll
     * in the middle of the test (headless clicks do not change focus) */
    win_edit_debug_focus(g_edit, true);
    SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM(10, 10));
    SendMessageW(g_edit, WM_LBUTTONUP, 0, 0);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    int y = 100;

    SendMessageW(g_edit, WM_HSCROLL, MAKEWPARAM(SB_PAGERIGHT, 0), 0);
    int h0 = (int)cur_view().h_scroll;
    ASSERT_TRUE(h0 > 0);

    win_edit_debug_modifiers(g_edit, false, true, false);
    SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM((int)pl + 40, y));
    win_edit_debug_modifiers(g_edit, false, false, false);
    SendMessageW(g_edit, WM_MOUSEMOVE, 0, MAKELPARAM((int)pl - 20, y));
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(h0, (int)v.caret_cell);

    for (int i = 0; i < 5; i++) {
        win_edit_debug_advance_ms(g_edit, 50);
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
        win_edit_debug_advance_ms(g_edit, 50);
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

UTEST(Edit, PageDownMovesViewportRows)
{
    ASSERT_TRUE(env_ensure());
    static char many[200 * 3 + 1];
    memset(many, 0, sizeof(many));
    for (int i = 0; i < 200; i++) memcpy(many + 3 * i, "x\r\n", 3);
    open_text(many);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    RECT rc;
    GetClientRect(g_edit, &rc);
    int rows = (int)(((float)rc.bottom - pt) / lh);
    if (rows < 1) rows = 1;
    (void)cw; (void)pl; (void)pr;
    ASSERT_TRUE(rows > 1 && rows < 200);

    exec(BRED4CMD_PAGE_DOWN, false);
    ASSERT_EQ(rows, cur_view().caret_row);
    exec(BRED4CMD_PAGE_UP, false);
    ASSERT_EQ(0, cur_view().caret_row);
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

    win_edit_debug_modifiers(g_edit, false, true, true);
    SendMessageW(g_edit, WM_SYSKEYDOWN, VK_UP, (LPARAM)KF_ALTDOWN);
    v = cur_view();
    ASSERT_EQ((int)BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, (int)v.v_scroll);              /* corner row revealed */
    ASSERT_EQ(0, v.caret_row);                  /* active corner moved up */
    ASSERT_EQ(0, v.caret_col);

    int h0 = (int)v.h_scroll;
    SendMessageW(g_edit, WM_SYSKEYDOWN, VK_RIGHT, (LPARAM)KF_ALTDOWN);
    v = cur_view();
    ASSERT_EQ(1, v.blk_c1);                     /* corner widened right */
    ASSERT_EQ(0, v.blk_c0);
    ASSERT_EQ(1, v.caret_col);
    ASSERT_EQ(h0, (int)v.h_scroll);             /* steer does not scroll */

    SendMessageW(g_edit, WM_SYSKEYDOWN, VK_LEFT, (LPARAM)KF_ALTDOWN);
    SendMessageW(g_edit, WM_SYSKEYDOWN, VK_LEFT, (LPARAM)KF_ALTDOWN);
    win_edit_debug_modifiers(g_edit, false, false, false);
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

static void note_reset(void)
{
    g_doc_changed_count = 0;
    g_last_ei_valid = false;
}

/* B3: the step chain must describe only the rows that really moved. */
static bool note_matches_actual(int before_lines, int sibling_before)
{
    int actual = g_doc->line_count - before_lines;
    if (g_doc_changed_count > 1) {
        printf("partial group: %u notifications\n", g_doc_changed_count);
        return false;
    }
    if (!g_doc_changed_count)
        return actual == 0;
    if (!g_last_ei_valid || g_last_ei.delta_rows != actual) {
        printf("note delta %d != actual %d\n", g_last_ei.delta_rows, actual);
        return false;
    }
    BrdView v = cur_view_p(g_edit2);
    if (v.caret_row < 0 || v.caret_row >= g_doc->line_count) {
        printf("sibling row %d out of [0,%d)\n", v.caret_row, g_doc->line_count);
        return false;
    }
    if (actual < 0 && v.caret_row > sibling_before) {
        printf("sibling row %d grew on delete from %d\n",
               v.caret_row, sibling_before);
        return false;
    }
    if (actual > 0 && v.caret_row < sibling_before) {
        printf("sibling row %d shrank on insert from %d\n",
               v.caret_row, sibling_before);
        return false;
    }
    return true;
}

UTEST(Edit, SplitSiblingPartialDeleteLineDelta)
{
    ASSERT_TRUE(env_ensure2());
    static const char *base = "l0\nl1\nl2\nl3\nl4\nl5\n";

    for (unsigned k = 1; k <= 16; k++) {
        open_text(base);
        click_at_cell_p(g_edit2, 3, 0.0f);
        exec_p(g_edit2, BRED4CMD_LINE_DOWN, false);
        click_at_cell(1, 0.0f);
        int before_lines = g_doc->line_count;
        int sibling_before = cur_view_p(g_edit2).caret_row;
        note_reset();

        brd_alloc_fail_at(k);
        exec(BRED4CMD_DELETE_LINE, false);
        brd_alloc_fail_at(0);

        ASSERT_TRUE(note_matches_actual(before_lines, sibling_before));
        ASSERT_TRUE(brd_doc_validate(g_doc, NULL));
    }

    for (unsigned k = 1; k <= 16; k++) {
        open_text(base);
        click_at_cell_p(g_edit2, 3, 0.0f);
        exec_p(g_edit2, BRED4CMD_LINE_DOWN, false);
        win_edit_debug_set_selection(g_edit, 1, 0, 3, 0);
        int before_lines = g_doc->line_count;
        int sibling_before = cur_view_p(g_edit2).caret_row;
        note_reset();

        brd_alloc_fail_at(k);
        exec(BRED4CMD_DELETE_LINE, false);
        brd_alloc_fail_at(0);

        ASSERT_TRUE(note_matches_actual(before_lines, sibling_before));
        ASSERT_TRUE(brd_doc_validate(g_doc, NULL));
    }
}

UTEST(Edit, SplitSiblingPartialUndoRedoDelta)
{
    ASSERT_TRUE(env_ensure2());
    static const char *base = "l0\nl1\nl2\nl3\nl4\nl5\n";

    for (unsigned k = 1; k <= 16; k++) {
        open_text(base);
        click_at_cell(1, 0.0f);
        win_edit_debug_set_selection(g_edit, 1, 0, 3, 0);
        exec(BRED4CMD_DELETE_LINE, false);
        click_at_cell_p(g_edit2, 1, 0.0f);
        int before_lines = g_doc->line_count;
        int sibling_before = cur_view_p(g_edit2).caret_row;
        note_reset();

        brd_alloc_fail_at(k);
        exec(BRED4CMD_UNDO, false);
        brd_alloc_fail_at(0);

        ASSERT_TRUE(note_matches_actual(before_lines, sibling_before));
        ASSERT_TRUE(brd_doc_validate(g_doc, NULL));
    }

    for (unsigned k = 1; k <= 16; k++) {
        open_text(base);
        click_at_cell(1, 0.0f);
        win_edit_debug_set_selection(g_edit, 1, 0, 3, 0);
        exec(BRED4CMD_DELETE_LINE, false);
        exec(BRED4CMD_UNDO, false);
        click_at_cell_p(g_edit2, 4, 0.0f);
        int before_lines = g_doc->line_count;
        int sibling_before = cur_view_p(g_edit2).caret_row;
        note_reset();

        brd_alloc_fail_at(k);
        exec(BRED4CMD_REDO, false);
        brd_alloc_fail_at(0);

        ASSERT_TRUE(note_matches_actual(before_lines, sibling_before));
        ASSERT_TRUE(brd_doc_validate(g_doc, NULL));
    }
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

/* A settings dialog takes focus while a display option is toggled; closing
 * it must not pull a caret the user had scrolled out of view. */
UTEST(Edit, FocusReturnKeepsOffscreenCaretParked)
{
    ASSERT_TRUE(env_ensure());
    open_lines(60);
    SendMessageW(g_edit, WM_SETFOCUS, 0, 0);
    click_at_cell(0, 2.0f);
    for (int i = 0; i < 20; i++)
        exec(BRED4CMD_SCROLL_LINE_DOWN, false);
    BrdView before = cur_view();
    ASSERT_EQ(0, before.caret_row);
    ASSERT_TRUE(before.v_scroll > 0);

    bool brackets = win_edit_get_highlight_brackets(g_edit);
    SendMessageW(g_edit, WM_KILLFOCUS, 0, 0);   /* dialog takes focus */
    win_edit_set_highlight_brackets(g_edit, !brackets);
    SendMessageW(g_edit, WM_SETFOCUS, 0, 0);    /* dialog closed */

    BrdView after = cur_view();
    ASSERT_EQ(0, after.caret_row);
    ASSERT_EQ((int64_t)before.v_scroll, (int64_t)after.v_scroll);
    ASSERT_TRUE(after.caret_row < after.v_scroll);

    win_edit_set_highlight_brackets(g_edit, brackets);
    SendMessageW(g_edit, WM_KILLFOCUS, 0, 0);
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

UTEST(EditUi, InitUsesPrefsAndDebugDefaults)
{
    WinSettings prefs = { 0 };
    prefs.show_line_numbers = false;
    prefs.split_permille = 375;
    WinUiState ui;
    win_ui_init(&ui, &prefs, false, false);
    ASSERT_FALSE(ui.wrap);
    ASSERT_FALSE(ui.line_numbers);
    ASSERT_EQ(375, ui.split_permille);
#ifdef _DEBUG
    ASSERT_TRUE(ui.invisibles);
#else
    ASSERT_FALSE(ui.invisibles);
#endif
}

UTEST(EditUi, ThemeKindResolvesModeAndEnvironment)
{
    ASSERT_EQ(WIN_THEME_LIGHT,
              win_ui_theme_kind(WIN_THEME_MODE_AUTO, false, false));
    ASSERT_EQ(WIN_THEME_DARK,
              win_ui_theme_kind(WIN_THEME_MODE_AUTO, true, false));
    ASSERT_EQ(WIN_THEME_LIGHT,
              win_ui_theme_kind(WIN_THEME_MODE_LIGHT, true, false));
    ASSERT_EQ(WIN_THEME_DARK,
              win_ui_theme_kind(WIN_THEME_MODE_DARK, false, false));
    ASSERT_EQ(WIN_THEME_SYSTEM,
              win_ui_theme_kind(WIN_THEME_MODE_AUTO, true, true));
    ASSERT_EQ(WIN_THEME_SYSTEM,
              win_ui_theme_kind(WIN_THEME_MODE_DARK, false, true));

    WinSettings prefs = { 0 };
    prefs.theme = WIN_THEME_MODE_DARK;
    WinUiState ui;
    win_ui_init(&ui, &prefs, false, true);
    ASSERT_EQ(WIN_THEME_SYSTEM, ui.theme);
}

UTEST(EditUi, ApplyAllFollowsSplitVisibility)
{
    ASSERT_TRUE(env_ensure2());
    open_text("alpha\r\nbravo");

    HWND panes[2] = { g_edit, g_edit2 };
    WinUiState ui = { .wrap = true, .invisibles = true, .line_numbers = false };
    win_ui_apply_all(&ui, panes, true);
    ASSERT_TRUE(win_edit_get_wrap(g_edit));
    ASSERT_TRUE(win_edit_get_wrap(g_edit2));
    ASSERT_TRUE(win_edit_get_invisibles(g_edit));
    ASSERT_TRUE(win_edit_get_invisibles(g_edit2));
    ASSERT_FALSE(win_edit_get_line_numbers(g_edit));
    ASSERT_FALSE(win_edit_get_line_numbers(g_edit2));

    /* a hidden sibling keeps its wrap state until the split reveal */
    ui.wrap = false;
    win_ui_apply_all(&ui, panes, false);
    ASSERT_FALSE(win_edit_get_wrap(g_edit));
    ASSERT_TRUE(win_edit_get_wrap(g_edit2));

    win_ui_apply_all(&ui, panes, true);
    ASSERT_FALSE(win_edit_get_wrap(g_edit2));

    ui.invisibles = false;
    ui.line_numbers = true;
    win_ui_apply_all(&ui, panes, true);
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
UTEST(Edit, SplitPasteMegaClipRevealsWhenMeasured)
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

    /* the measuring walk publishes the exact line immediately */
    v = cur_view();
    ASSERT_EQ(44 + 70000, g_doc->max_cells);
    ASSERT_TRUE((float)v.caret_col < (float)v.h_scroll + (float)cells);

    /* finish the pass; the publish keeps the focused pane visible */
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

/* The max-cells publish restores a caret clamped horizontally, but a caret
 * whose row the user scrolled out of view must stay parked. */
UTEST(Edit, ScanPublishKeepsOffscreenCaretParked)
{
    ASSERT_TRUE(env_ensure());
    open_lines(120);
    brd_cells_max_prime(g_doc);
    ASSERT_TRUE(g_doc->max_scan_active);

    SendMessageW(g_edit, WM_SETFOCUS, 0, 0);
    click_at_cell(0, 2.0f);
    for (int i = 0; i < 20; i++)
        exec(BRED4CMD_SCROLL_LINE_DOWN, false);
    BrdView before = cur_view();
    ASSERT_EQ(0, before.caret_row);
    ASSERT_TRUE(before.v_scroll > 0);

    for (int i = 0; i < 64 && g_doc->max_scan_active; i++)
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
    ASSERT_FALSE(g_doc->max_scan_active);

    BrdView after = cur_view();
    ASSERT_EQ((int64_t)before.v_scroll, (int64_t)after.v_scroll);
    ASSERT_TRUE(after.caret_row < after.v_scroll);
    SendMessageW(g_edit, WM_KILLFOCUS, 0, 0);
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

/* Zoom is a metric change, not a caret move: a viewport parked away from
 * the caret must survive it. */
UTEST(Edit, ZoomKeepsOffscreenCaretParked)
{
    ASSERT_TRUE(env_ensure());
    open_lines(60);
    click_at_cell(0, 2.0f);
    for (int i = 0; i < 20; i++)
        exec(BRED4CMD_SCROLL_LINE_DOWN, false);
    BrdView before = cur_view();
    ASSERT_EQ(0, before.caret_row);
    ASSERT_TRUE(before.v_scroll > 0);
    ASSERT_TRUE(before.v_scroll > before.caret_row);

    send_wheel(MK_CONTROL, +360);
    BrdView after = cur_view();
    ASSERT_EQ(before.v_scroll, after.v_scroll);
    ASSERT_EQ(before.caret_row, after.caret_row);
    ASSERT_EQ(before.caret_col, after.caret_col);
    send_wheel(MK_CONTROL, -360);
}

UTEST(Edit, ZoomKeepsOffscreenCaretParkedWrap)
{
    ASSERT_TRUE(env_ensure());
    open_lines(60);
    win_edit_set_wrap(g_edit, true);
    click_at_cell(0, 2.0f);
    for (int i = 0; i < 20; i++)
        exec(BRED4CMD_SCROLL_LINE_DOWN, false);
    BrdView before = cur_view();
    ASSERT_EQ(0, before.caret_row);
    ASSERT_TRUE(before.v_scroll > 0);

    send_wheel(MK_CONTROL, +360);
    BrdView after = cur_view();
    ASSERT_EQ(before.v_scroll, after.v_scroll);
    ASSERT_EQ(before.caret_row, after.caret_row);
    send_wheel(MK_CONTROL, -360);

    win_edit_set_wrap(g_edit, false);
}

/* DPI and tab-size changes reflow the grid; like zoom, they must not pull
 * a caret the user had scrolled out of view. */
UTEST(Edit, MetricsChangesKeepOffscreenCaretParked)
{
    ASSERT_TRUE(env_ensure());
    win_edit_set_dpi(g_edit, 96);
    open_lines(60);
    SendMessageW(g_edit, WM_SETFOCUS, 0, 0);
    click_at_cell(0, 2.0f);
    for (int i = 0; i < 20; i++)
        exec(BRED4CMD_SCROLL_LINE_DOWN, false);
    BrdView before = cur_view();
    ASSERT_EQ(0, before.caret_row);
    ASSERT_TRUE(before.v_scroll > 0);

    win_edit_set_dpi(g_edit, 144);
    BrdView dpi = cur_view();
    ASSERT_EQ((int64_t)before.v_scroll, (int64_t)dpi.v_scroll);
    ASSERT_TRUE(dpi.caret_row < dpi.v_scroll);
    win_edit_set_dpi(g_edit, 96);

    win_edit_set_tab_size(g_edit, 8);
    BrdView tab = cur_view();
    ASSERT_EQ((int64_t)before.v_scroll, (int64_t)tab.v_scroll);
    ASSERT_TRUE(tab.caret_row < tab.v_scroll);
    win_edit_set_tab_size(g_edit, 4);

    SendMessageW(g_edit, WM_KILLFOCUS, 0, 0);
}

/* A caret on the last visible row falls below the fold when the font
 * grows: the zoom keeps it on screen. */
UTEST(Edit, ZoomRevealsCaretAtFold)
{
    ASSERT_TRUE(env_ensure());
    open_lines(30);
    int cells, rows;
    win_edit_debug_metrics(g_edit, &cells, &rows);
    (void)cells;
    ASSERT_TRUE(rows > 1 && rows < 30);
    int caret_row = rows - 1;
    click_at_cell(caret_row, 2.0f);
    BrdView before = cur_view();
    ASSERT_EQ(caret_row, before.caret_row);
    ASSERT_EQ(0, (int)before.v_scroll);

    int steps = 0;
    int cells_after, rows_after;
    do {
        send_wheel(MK_CONTROL, +120);
        steps++;
        win_edit_debug_metrics(g_edit, &cells_after, &rows_after);
    } while (rows_after > caret_row && steps < 20);
    ASSERT_TRUE(rows_after <= caret_row);

    BrdView after = cur_view();
    ASSERT_EQ(caret_row, after.caret_row);
    ASSERT_TRUE(after.caret_row >= after.v_scroll);
    ASSERT_TRUE(after.caret_row < after.v_scroll + rows_after);

    while (steps-- > 0)
        send_wheel(MK_CONTROL, -120);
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
    ASSERT_EQ(0, v.sel_row0); ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(1, v.sel_row1); ASSERT_EQ(0, v.sel_col1);
    ASSERT_EQ(1, v.caret_row); ASSERT_EQ(0, v.caret_col);
}

UTEST(Edit, TabMultiLineFromLineStartKeepsIndentSelected)
{
    ASSERT_TRUE(env_ensure());
    open_text("aaa\r\nbbb\r\nccc");
    win_edit_debug_set_selection(g_edit, 0, 0, 2, 3);

    win_edit_debug_tab(g_edit, false);
    ASSERT_TRUE(line_is(0, "\taaa"));
    ASSERT_TRUE(line_is(1, "\tbbb"));
    ASSERT_TRUE(line_is(2, "\tccc"));

    BrdView v;
    int ar, ac, br, bc;
    win_edit_debug_selection(g_edit, &v, &ar, &ac, &br, &bc);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0); ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(2, v.sel_row1); ASSERT_EQ(4, v.sel_col1);
    ASSERT_EQ(2, v.caret_row); ASSERT_EQ(4, v.caret_col);
    ASSERT_EQ(0, ar); ASSERT_EQ(0, ac);

    exec(BRED4CMD_UNDO, false);
    v = cur_view();
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(3, v.sel_col1);

    exec(BRED4CMD_REDO, false);
    v = cur_view();
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(4, v.sel_col1);
}

UTEST(Edit, TabUpwardSelectionWithCaretAtLineStartKeepsZero)
{
    ASSERT_TRUE(env_ensure());
    open_text("aaa\r\nbbb");
    win_edit_debug_set_selection(g_edit, 1, 3, 0, 0);

    win_edit_debug_tab(g_edit, false);
    ASSERT_TRUE(line_is(0, "\taaa"));
    ASSERT_TRUE(line_is(1, "\tbbb"));

    BrdView v;
    int ar, ac, br, bc;
    win_edit_debug_selection(g_edit, &v, &ar, &ac, &br, &bc);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0); ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(1, v.sel_row1); ASSERT_EQ(4, v.sel_col1);
    ASSERT_EQ(0, v.caret_row); ASSERT_EQ(0, v.caret_col);
    ASSERT_EQ(1, ar); ASSERT_EQ(4, ac);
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

UTEST(Edit, GetCaretByteColOnLoadedLongLine)
{
    ASSERT_TRUE(env_ensure());
    static char long_line[10001];
    memset(long_line, 'a', 10000);
    long_line[10000] = 0;
    open_text(long_line);

    win_edit_debug_set_selection(g_edit, 0, 9000, 0, 9000);
    int ln = 0, col = 0;
    win_edit_get_caret(g_edit, &ln, &col);
    ASSERT_EQ(1, ln);
    ASSERT_EQ(9001, col);           /* byte column: the long-line fallback */
}

UTEST(Edit, GetCaretCellColForIntraAndVirtual)
{
    ASSERT_TRUE(env_ensure());
    open_text("\tab");
    win_edit_set_wrap(g_edit, false);
    win_edit_set_vspace(g_edit, true);
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    ASSERT_EQ(3, cur_view().caret_cell);

    int ln = 0, col = 0;
    win_edit_get_caret(g_edit, &ln, &col);
    ASSERT_EQ(1, ln);
    ASSERT_EQ(4, col);              /* visual cell, not the snapped char col */

    open_text("ab");
    win_edit_set_wrap(g_edit, false);
    win_edit_set_vspace(g_edit, true);
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    BrdView v = cur_view();
    ASSERT_EQ(3, v.caret_cell);
    ASSERT_EQ(2, v.caret_col);

    win_edit_get_caret(g_edit, &ln, &col);
    ASSERT_EQ(1, ln);
    ASSERT_EQ(4, col);
    win_edit_set_vspace(g_edit, false);
}

UTEST(Edit, GetCaretByteColOnPastedLongLine)
{
    ASSERT_TRUE(env_ensure());
    static char clip[10001];
    memset(clip, 'a', 10000);
    clip[10000] = 0;
    fake_clip_utf8(clip);
    open_text("");

    exec(BRED4CMD_PASTE, false);
    fake_clip_utf8("");

    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(10000, v.caret_col);
    int ln = 0, col = 0;
    win_edit_get_caret(g_edit, &ln, &col);
    ASSERT_EQ(1, ln);
    ASSERT_EQ(10001, col);          /* not the window's cluster count */
}

UTEST(Edit, GetCaretCharColAfterLongLineShrinks)
{
    ASSERT_TRUE(env_ensure());
    static char long_line[10001];
    memset(long_line, 'a', 10000);
    long_line[10000] = 0;
    open_text(long_line);

    exec(BRED4CMD_SELECT_ALL, false);
    fake_clip_utf8("\xCE\xB1\xCE\xB2\xCE\xB3");   /* alpha-beta-gamma: 3 clusters */
    exec(BRED4CMD_PASTE, false);
    fake_clip_utf8("");

    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(6, v.caret_col);
    int ln = 0, col = 0;
    win_edit_get_caret(g_edit, &ln, &col);
    ASSERT_EQ(1, ln);
    ASSERT_EQ(4, col);              /* stale text_len must not force bytes */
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

UTEST(Edit, BlockCopyFromKeyboardCommands)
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

    ASSERT_EQ(0u, win_toast_test_count());
    uint32_t n = 0;
    uint8_t *c = win_edit_fake_clipboard_copy(&n);
    ASSERT_TRUE(c != NULL);
    ASSERT_EQ(4u, n);
    ASSERT_TRUE(memcmp(c, "c\r\nc", 4) == 0);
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

UTEST(EditOomToast, TypingPressureShowsAndCoalesces)
{
    ASSERT_TRUE(env_ensure());
    win_toast_test_reset();
    open_text("abc");
    brd_doc_debug_set_budget(g_doc, 64u * 1024 * 1024,
                             (uint64_t)flo_avail(g_pool));

    win_edit_debug_char(g_edit, L'X', false);
    ASSERT_EQ(1u, win_toast_test_count());
    ASSERT_EQ(0, wcscmp(L"Not enough memory to complete the edit.",
                        win_toast_test_last_text()));

    win_edit_debug_char(g_edit, L'Y', false);
    ASSERT_EQ(1u, win_toast_test_count());

    win_edit_debug_advance_ms(g_edit, 6999);
    win_edit_debug_char(g_edit, L'Z', false);
    ASSERT_EQ(1u, win_toast_test_count());

    win_edit_debug_advance_ms(g_edit, 1);
    win_edit_debug_char(g_edit, L'W', false);
    ASSERT_EQ(2u, win_toast_test_count());
}

UTEST(EditOomToast, PasteTooLargeUsesTheLimitText)
{
    ASSERT_TRUE(env_ensure());
    win_toast_test_reset();
    open_text("abc");
    brd_doc_debug_set_budget(g_doc, brd_doc_text_bytes(g_doc), 0);

    char *big = (char *)malloc(4097);
    ASSERT_TRUE(big != NULL);
    memset(big, 'a', 4096);
    big[4096] = 0;
    fake_clip_utf8(big);
    free(big);

    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(1u, win_toast_test_count());
    ASSERT_EQ(0, wcscmp(
        L"Document size limit reached; the edit was not applied.",
        win_toast_test_last_text()));
}

UTEST(EditOomToast, HistoryCapShowsTheHistoryText)
{
    ASSERT_TRUE(env_ensure());
    win_toast_test_reset();
    open_text("abc");
    brd_doc_debug_set_budget(g_doc, 64u * 1024 * 1024, 0);
    brd_doc_debug_set_history_cap(g_doc, 0);

    win_edit_debug_char(g_edit, L'X', false);
    ASSERT_EQ(1u, win_toast_test_count());
    ASSERT_EQ(0, wcscmp(
        L"Undo history limit reached; the edit was not applied.",
        win_toast_test_last_text()));
}

UTEST(EditOomToast, NoopEditStaysSilent)
{
    ASSERT_TRUE(env_ensure());
    win_toast_test_reset();
    open_text("abc");

    exec(BRED4CMD_DELETE_BACK, false);
    ASSERT_EQ(0u, win_toast_test_count());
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

/* ── word wrap (M6) ─────────────────────────────────────────────────── */

static void wrap_off_all(void)
{
    win_edit_set_wrap(g_edit, false);
    if (g_edit2) win_edit_set_wrap(g_edit2, false);
}

/* ASCII text of `cells` chars ('a'), so byte columns equal cell columns. */
static char *runs_of_a(size_t cells)
{
    char *s = (char *)malloc(cells + 1);
    if (!s) return NULL;
    memset(s, 'a', cells);
    s[cells] = 0;
    return s;
}

static void click_at_visual(int vrow, float cell)
{
    BrdView v = cur_view();
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    int x = (int)(pl + cell * cw);
    int y = (int)(pt + ((float)(vrow - v.v_scroll) + 0.5f) * lh);
    SendMessageW(g_edit, WM_LBUTTONDOWN, 0,
                 MAKELPARAM((short)x, (short)y));
    SendMessageW(g_edit, WM_LBUTTONUP, 0,
                 MAKELPARAM((short)x, (short)y));
}

UTEST(Edit, WrapToggleKeepsCaretAndMapsRows)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();

    char *line = runs_of_a(300);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    win_edit_debug_set_selection(g_edit, 0, 150, 0, 150);

    win_edit_set_wrap(g_edit, true);
    ASSERT_TRUE(win_edit_get_wrap(g_edit));

    uint32_t w = 0;
    int64_t cvrow = -1;
    /* the caret query also measures the caret's line */
    win_edit_debug_wrap(g_edit, &w, NULL, &cvrow);
    uint64_t total = 0;
    win_edit_debug_wrap(g_edit, NULL, &total, NULL);
    ASSERT_TRUE(w > 0);
    ASSERT_EQ(0, cur_view().caret_row);
    ASSERT_EQ(150, cur_view().caret_col);           /* byte position kept */
    ASSERT_EQ((uint64_t)((300 + w - 1) / w), total);
    ASSERT_EQ(150u / w, (uint32_t)cvrow);

    win_edit_set_wrap(g_edit, false);
    ASSERT_FALSE(win_edit_get_wrap(g_edit));
    ASSERT_EQ(0, cur_view().caret_row);
    ASSERT_EQ(150, cur_view().caret_col);
    int64_t off = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &off);
    ASSERT_EQ(-1, off);
}

UTEST(Edit, WrapToggleRebuildsAfterEditsWhileOff)
{
    ASSERT_TRUE(env_ensure());
    wrap_off_all();

    char *line = runs_of_a(300);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);

    win_edit_set_wrap(g_edit, true);
    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 8);

    /* Same line count, different bytes: the line-count/width key used to
     * keep the old breaks after wrap was turned off. */
    win_edit_set_wrap(g_edit, false);
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    for (int i = 0; i < 200; i++) send_char(L'b');
    ASSERT_EQ(500, brd_doc_line_len(g_doc, 0));

    win_edit_set_wrap(g_edit, true);
    uint64_t total = 0;
    win_edit_debug_wrap(g_edit, NULL, &total, NULL);
    ASSERT_EQ((uint64_t)((500 + w - 1) / w), total);

    BrdView v = cur_view();
    ASSERT_TRUE(v.wrap_state != NULL);
    BrdWrapRow wr;
    ASSERT_TRUE(brd_wrap_visual_to_row(v.wrap_state, g_doc,
                                       (int64_t)total - 1, &wr));
    ASSERT_EQ(500u, wr.end_byte);
}

UTEST(Edit, WrapTabSizeKeepsTopRow)
{
    ASSERT_TRUE(env_ensure());
    wrap_off_all();

    const int lines = 60, tabs = 20, tail = 100;
    size_t per = (size_t)tabs + tail + 1;
    char *text = (char *)malloc((size_t)lines * per + 1);
    ASSERT_TRUE(text != NULL);
    for (int i = 0; i < lines; i++) {
        char *p = text + (size_t)i * per;
        memset(p, '\t', tabs);
        memset(p + tabs, 'a', tail);
        p[tabs + tail] = i + 1 < lines ? '\n' : 0;
    }
    open_text(text);
    free(text);

    win_edit_set_wrap(g_edit, true);
    BrdView v = cur_view();
    ASSERT_TRUE(v.wrap_state != NULL);
    for (int i = 0; i < g_doc->line_count; i++)
        ASSERT_TRUE(brd_wrap_ensure_line(v.wrap_state, g_doc, i));

    SCROLLINFO si;
    memset(&si, 0, sizeof si);
    si.cbSize = sizeof si;
    si.fMask  = SIF_ALL;
    GetScrollInfo(g_edit, SB_VERT, &si);
    si.fMask = SIF_POS | SIF_TRACKPOS;
    si.nPos = si.nTrackPos = 30;
    SetScrollInfo(g_edit, SB_VERT, &si, TRUE);
    SendMessageW(g_edit, WM_VSCROLL, SB_THUMBTRACK, 0);

    v = cur_view();
    ASSERT_TRUE(v.v_scroll > 0);
    BrdWrapRow top_before;
    ASSERT_TRUE(brd_wrap_visual_to_row(v.wrap_state, g_doc, v.v_scroll,
                                       &top_before));

    win_edit_set_tab_size(g_edit, 8);
    ASSERT_EQ(8, g_doc->tab_size);

    v = cur_view();
    ASSERT_TRUE(v.v_scroll > 0);
    BrdWrapRow top_after;
    ASSERT_TRUE(brd_wrap_visual_to_row(v.wrap_state, g_doc, v.v_scroll,
                                       &top_after));
    ASSERT_EQ(top_before.line, top_after.line);
    ASSERT_TRUE(top_after.start_cell <= top_before.start_cell);
    ASSERT_TRUE(top_before.start_cell < top_after.end_cell);

    win_edit_set_tab_size(g_edit, 4);
    win_edit_set_wrap(g_edit, false);
}

UTEST(Edit, ReplaceOneKeepsWrapBreaksExact)
{
    ASSERT_TRUE(env_ensure());
    wrap_off_all();

    char *line = runs_of_a(300);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);

    win_edit_set_wrap(g_edit, true);
    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 8);

    BrdView v = cur_view();
    BrdWrap *live = v.wrap_state;
    ASSERT_TRUE(live != NULL);

    BrdFindOutcome out;
    ASSERT_TRUE(win_edit_replace_one(g_edit, (const uint8_t *)"aaa", 3, 0,
                                     (const uint8_t *)"b", 1, true, &out));
    ASSERT_EQ(298u, (uint32_t)brd_doc_line_len(g_doc, 0));
    ASSERT_TRUE(brd_wrap_line_exact(live, 0));

    /* A fresh layout over the same text is the oracle for the break
     * points; the notification must have passed both byte lengths. */
    BrdWrap *fresh = brd_wrap_create();
    ASSERT_TRUE(fresh != NULL);
    ASSERT_TRUE(brd_wrap_reset(fresh, g_doc->line_count));
    ASSERT_TRUE(brd_wrap_set_width(fresh, g_doc->line_count, w));
    ASSERT_TRUE(brd_wrap_ensure_line(fresh, g_doc, 0));
    ASSERT_EQ(brd_wrap_line_rows(live, 0), brd_wrap_line_rows(fresh, 0));
    uint32_t rows = brd_wrap_line_rows(live, 0);
    for (uint32_t r = 0; r < rows; r++) {
        BrdWrapRow a, b;
        ASSERT_TRUE(brd_wrap_visual_to_row(live, g_doc, (int64_t)r, &a));
        ASSERT_TRUE(brd_wrap_visual_to_row(fresh, g_doc, (int64_t)r, &b));
        ASSERT_EQ(a.start_byte, b.start_byte);
        ASSERT_EQ(a.end_byte, b.end_byte);
    }
    brd_wrap_destroy(fresh);
}

UTEST(Edit, WrapArrowDownKeepsScreenColumn)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();

    win_edit_set_wrap(g_edit, true);
    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 8);

    char *line = runs_of_a((size_t)w * 3u + 5u);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    win_edit_set_wrap(g_edit, true);
    win_edit_debug_set_selection(g_edit, 0, (int)(w / 2), 0, (int)(w / 2));

    exec(BRED4CMD_LINE_DOWN, false);
    ASSERT_EQ(0, cur_view().caret_row);
    ASSERT_EQ((int)(w + w / 2), cur_view().caret_col);

    exec(BRED4CMD_LINE_DOWN, false);
    ASSERT_EQ((int)(2u * w + w / 2), cur_view().caret_col);

    exec(BRED4CMD_LINE_UP, false);
    exec(BRED4CMD_LINE_UP, false);
    ASSERT_EQ((int)(w / 2), cur_view().caret_col);
    ASSERT_EQ((int32_t)(w / 2), win_edit_debug_goal(g_edit));
}

UTEST(Edit, WrapHomeAndEndPerVisualRow)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 8);

    char *line = runs_of_a((size_t)w * 3u + 5u);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    win_edit_set_wrap(g_edit, true);

    win_edit_debug_set_selection(g_edit, 0, (int)(w + 3), 0, (int)(w + 3));
    exec(BRED4CMD_LINE_START, false);
    ASSERT_EQ((int)w, cur_view().caret_col);          /* row start, not col 0 */
    ASSERT_EQ(0, win_edit_debug_goal(g_edit));

    exec(BRED4CMD_LINE_END, false);
    ASSERT_EQ((int)(2u * w), cur_view().caret_col);   /* row end */
    ASSERT_EQ((int32_t)w, win_edit_debug_goal(g_edit));

    /* End at the row end, then Down: the next row at the same screen
     * column stays inside the row (clamped) */
    exec(BRED4CMD_LINE_DOWN, false);
    ASSERT_EQ((int)(3u * w), cur_view().caret_col);
}

/* Arrow steps at wrap row ends: a break is ONE arrow position — the end
 * of the upper row. A step onto it lands there, the next step of the same
 * direction crosses into the other row without moving the caret, and the
 * reverse direction retraces exactly. */
UTEST(Edit, WrapArrowsAtRowEnds)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    /* a fixed narrow width: the row walk below needs more than a handful
     * of rows regardless of what the previous test left behind */
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    resize_edit((int)((float)pl + 48.0f * cw + (float)pr), 361);

    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 8);

    /* short rows: spaces, tabs and wide clusters give soft and hard
     * breaks */
    static char text[1200];
    int n = 0;
    for (int i = 0; i < 60; i++) {
        const char *piece = "ab \xE3\x81\x82\tcd ";
        size_t pn = strlen(piece);
        for (size_t k = 0; k < pn && n < (int)sizeof(text) - 1; k++)
            text[n++] = piece[k];
    }
    text[n] = 0;
    open_text(text);
    win_edit_set_wrap(g_edit, true);

    BrdView v0 = cur_view();
    ASSERT_TRUE(v0.wrap_state != NULL);
    int64_t cv = -1;
    uint64_t total = 0;
    win_edit_debug_wrap(g_edit, NULL, NULL, &cv);          /* measures */
    win_edit_debug_wrap(g_edit, NULL, &total, NULL);
    ASSERT_TRUE(total > 6);

    for (int64_t vr = 0; vr + 1 < (int64_t)total; vr++) {
        BrdWrapRow wr;
        ASSERT_TRUE(brd_wrap_visual_to_row(v0.wrap_state, g_doc, vr, &wr));
        if (wr.end_byte == wr.start_byte) continue;       /* empty row */
        int start = (int)wr.start_byte;
        int end   = (int)wr.end_byte;
        int64_t got = -1;
        int guard = 0;

        /* walk right to the row end: every step stays on the row and the
         * last one lands on the break showing this row's end */
        win_edit_debug_set_selection(g_edit, wr.line, start,
                                     wr.line, start);
        win_edit_debug_set_affinity(g_edit, false);
        while (cur_view().caret_col < end && guard++ < 4096) {
            exec(BRED4CMD_CHAR_RIGHT, false);
            win_edit_debug_wrap(g_edit, NULL, NULL, &got);
            ASSERT_EQ(vr, got);
        }
        ASSERT_EQ(end, cur_view().caret_col);

        /* one more step crosses into the next row, column unchanged */
        exec(BRED4CMD_CHAR_RIGHT, false);
        ASSERT_EQ(end, cur_view().caret_col);
        win_edit_debug_wrap(g_edit, NULL, NULL, &got);
        ASSERT_EQ(vr + 1, got);

        /* left returns to the row end, then walks the row back */
        exec(BRED4CMD_CHAR_LEFT, false);
        ASSERT_EQ(end, cur_view().caret_col);
        win_edit_debug_wrap(g_edit, NULL, NULL, &got);
        ASSERT_EQ(vr, got);
        guard = 0;
        while (cur_view().caret_col > start && guard++ < 4096) {
            exec(BRED4CMD_CHAR_LEFT, false);
            win_edit_debug_wrap(g_edit, NULL, NULL, &got);
            ASSERT_EQ(vr, got);
        }
        ASSERT_EQ(start, cur_view().caret_col);
    }

    /* End, Right, Left returns exactly to the post-End position */
    BrdWrapRow wr3;
    ASSERT_TRUE(brd_wrap_visual_to_row(v0.wrap_state, g_doc, 3, &wr3));
    win_edit_debug_set_selection(g_edit, wr3.line, (int)wr3.start_byte,
                                 wr3.line, (int)wr3.start_byte);
    win_edit_debug_set_affinity(g_edit, false);
    exec(BRED4CMD_LINE_END, false);
    int end3 = cur_view().caret_col;
    int64_t got = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &got);
    ASSERT_EQ(3, got);                     /* the row end shows that row */

    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_LEFT, false);
    ASSERT_EQ(end3, cur_view().caret_col);
    win_edit_debug_wrap(g_edit, NULL, NULL, &got);
    ASSERT_EQ(3, got);

    /* Down then Up from the row end comes back to it */
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_LINE_DOWN, false);
    exec(BRED4CMD_LINE_UP, false);
    ASSERT_EQ(end3, cur_view().caret_col);
    win_edit_debug_wrap(g_edit, NULL, NULL, &got);
    ASSERT_EQ(3, got);

    /* the last row: its end is the line end, nothing below it */
    BrdWrapRow wrl;
    ASSERT_TRUE(brd_wrap_visual_to_row(v0.wrap_state, g_doc, total - 1,
                                      &wrl));
    win_edit_debug_set_selection(g_edit, wrl.line, (int)wrl.start_byte,
                                 wrl.line, (int)wrl.start_byte);
    win_edit_debug_set_affinity(g_edit, false);
    exec(BRED4CMD_LINE_END, false);
    int endl = cur_view().caret_col;
    ASSERT_EQ((int)wrl.end_byte, endl);
    win_edit_debug_wrap(g_edit, NULL, NULL, &got);
    ASSERT_EQ((int64_t)total - 1, got);

    exec(BRED4CMD_CHAR_RIGHT, false);      /* document end: no move */
    ASSERT_EQ(endl, cur_view().caret_col);
    exec(BRED4CMD_CHAR_LEFT, false);       /* one cluster back */
    ASSERT_TRUE(cur_view().caret_col < endl);

    resize_edit(1184, 361);
    wrap_off_all();
}

/* Shift+arrows keep the cross-step contract: at a break the first step
 * flips affinity without moving the byte (and without growing the
 * selection), the second crosses into the next row. */
UTEST(Edit, WrapShiftSelectionAcrossBreak)
{
    ASSERT_TRUE(env_ensure());
    resize_edit(1184, 361);
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    char *line = runs_of_a(50);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    brd_cells_recompute_max(g_doc);
    win_edit_set_wrap(g_edit, true);
    resize_to_fit(20, 361);

    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_EQ(20u, w);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    exec(BRED4CMD_LINE_END, false);
    BrdView v = cur_view();
    ASSERT_EQ(20, v.caret_col);
    ASSERT_EQ((int)BRD_WRAP_AFFINITY_END, (int)v.caret_affinity);

    exec(BRED4CMD_CHAR_RIGHT, true);    /* affinity flips, no byte move */
    v = cur_view();
    ASSERT_EQ(20, v.caret_col);
    ASSERT_EQ((int)BRD_WRAP_AFFINITY_START, (int)v.caret_affinity);
    ASSERT_FALSE(v.has_selection);

    exec(BRED4CMD_CHAR_RIGHT, true);    /* one cluster into the next row */
    v = cur_view();
    ASSERT_EQ(21, v.caret_col);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(BRD_SEL_STREAM, v.sel_mode);
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(20, v.sel_col0);
    ASSERT_EQ(0, v.sel_row1);
    ASSERT_EQ(21, v.sel_col1);

    exec(BRED4CMD_CHAR_RIGHT, true);
    v = cur_view();
    ASSERT_EQ(22, v.caret_col);
    ASSERT_EQ(22, v.sel_col1);

    exec(BRED4CMD_CHAR_LEFT, true);
    v = cur_view();
    ASSERT_EQ(21, v.caret_col);
    ASSERT_EQ(21, v.sel_col1);
    ASSERT_TRUE(v.has_selection);

    exec(BRED4CMD_CHAR_LEFT, true);     /* collapse at the break */
    v = cur_view();
    ASSERT_EQ(20, v.caret_col);
    ASSERT_EQ((int)BRD_WRAP_AFFINITY_START, (int)v.caret_affinity);
    ASSERT_FALSE(v.has_selection);

    exec(BRED4CMD_CHAR_LEFT, true);     /* affinity flips back to END */
    v = cur_view();
    ASSERT_EQ(20, v.caret_col);
    ASSERT_EQ((int)BRD_WRAP_AFFINITY_END, (int)v.caret_affinity);
    ASSERT_FALSE(v.has_selection);

    exec(BRED4CMD_CHAR_LEFT, true);     /* one cluster into the upper row */
    v = cur_view();
    ASSERT_EQ(19, v.caret_col);
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(19, v.sel_col0);
    ASSERT_EQ(0, v.sel_row1);
    ASSERT_EQ(20, v.sel_col1);

    resize_edit(1184, 361);
}

UTEST(Edit, WrapArrowsAcrossLineBoundaries)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 8);

    /* three lines, each two and a half wrapped rows */
    size_t len0 = (size_t)w * 2u + w / 2u;
    char *l0 = runs_of_a(len0);
    ASSERT_TRUE(l0 != NULL);
    char *all = (char *)malloc(len0 * 3 + 5);
    ASSERT_TRUE(all != NULL);
    memcpy(all, l0, len0);
    all[len0] = '\r';
    all[len0 + 1] = '\n';
    memcpy(all + len0 + 2, l0, len0);
    all[len0 * 2 + 2] = '\r';
    all[len0 * 2 + 3] = '\n';
    memcpy(all + len0 * 2 + 4, l0, len0);
    all[len0 * 3 + 4] = 0;
    open_text(all);
    free(all); free(l0);
    win_edit_set_wrap(g_edit, true);
    ASSERT_EQ(3, g_doc->line_count);

    int len = (int)len0;
    int64_t vr = -1;
    /* line 0's last row end (End on the line end), then Right one row */
    win_edit_debug_set_selection(g_edit, 0, len, 0, len);
    exec(BRED4CMD_LINE_END, false);
    win_edit_debug_wrap(g_edit, NULL, NULL, &vr);
    printf("line end: col %d vr %d (rows/line %d)\n",
           cur_view().caret_col, (int)vr, (int)brd_wrap_line_rows(
               cur_view().wrap_state, 0));

    exec(BRED4CMD_CHAR_RIGHT, false);
    BrdView v = cur_view();
    win_edit_debug_wrap(g_edit, NULL, NULL, &vr);
    printf("right from line end: row %d col %d vr %d\n",
           v.caret_row, v.caret_col, (int)vr);
    if (v.caret_row != 1 || v.caret_col != 0) {
        ASSERT_EQ(1, v.caret_row);
        ASSERT_EQ(0, v.caret_col);
    }

    exec(BRED4CMD_CHAR_LEFT, false);
    v = cur_view();
    win_edit_debug_wrap(g_edit, NULL, NULL, &vr);
    printf("left from line 1 start: row %d col %d vr %d\n",
           v.caret_row, v.caret_col, (int)vr);
    if (v.caret_row != 0 || v.caret_col != len) {
        ASSERT_EQ(0, v.caret_row);
        ASSERT_EQ(len, v.caret_col);
    }

    /* Down from line 0's last row end: line 1's first row */
    win_edit_debug_set_selection(g_edit, 0, len, 0, len);
    exec(BRED4CMD_LINE_END, false);
    int64_t vr0 = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &vr0);
    exec(BRED4CMD_LINE_DOWN, false);
    v = cur_view();
    win_edit_debug_wrap(g_edit, NULL, NULL, &vr);
    printf("down from line end: row %d col %d vr %d -> %d\n",
           v.caret_row, v.caret_col, (int)vr0, (int)vr);
    if (v.caret_row != 1 || vr != vr0 + 1) {
        ASSERT_EQ(1, v.caret_row);
        ASSERT_EQ(vr0 + 1, vr);
    }

    /* Up from line 1's first row start: line 0's last row */
    win_edit_debug_set_selection(g_edit, 1, 0, 1, 0);
    exec(BRED4CMD_LINE_START, false);
    int64_t vr1 = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &vr1);
    exec(BRED4CMD_LINE_UP, false);
    v = cur_view();
    win_edit_debug_wrap(g_edit, NULL, NULL, &vr);
    printf("up from line 1 start: row %d col %d vr %d -> %d\n",
           v.caret_row, v.caret_col, (int)vr1, (int)vr);
    if (v.caret_row != 0 || vr != vr1 - 1) {
        ASSERT_EQ(0, v.caret_row);
        ASSERT_EQ(vr1 - 1, vr);
    }

    /* Right at the very end of the document must stay put (one line left) */
    win_edit_debug_set_selection(g_edit, 2, len, 2, len);
    exec(BRED4CMD_CHAR_RIGHT, false);
    v = cur_view();
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(len, v.caret_col);

    wrap_off_all();
}

UTEST(Edit, WrapPageDownMovesVisualRows)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 4);

    char *line = runs_of_a((size_t)w * 100u);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    win_edit_set_wrap(g_edit, true);

    int64_t before = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &before);
    ASSERT_EQ(0, before);

    float cw, lh, pl, pt, pr;
    RECT rc;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    GetClientRect(g_edit, &rc);
    int64_t vis = (int64_t)(((float)rc.bottom - pt) / lh);
    ASSERT_TRUE(vis > 0);

    exec(BRED4CMD_PAGE_DOWN, false);
    int64_t after = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &after);
    ASSERT_EQ(vis, after);              /* one page of visual rows down */
    BrdView v = cur_view();
    ASSERT_TRUE(after >= (int64_t)v.v_scroll);
    ASSERT_TRUE(after < (int64_t)v.v_scroll + vis);
}

UTEST(Edit, WrapMouseClickMapsContinuationRow)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 8);

    char *line = runs_of_a((size_t)w * 3u + 5u);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    win_edit_set_wrap(g_edit, true);

    click_at_visual(1, 5.0f);
    ASSERT_EQ((int)(w + 5u), cur_view().caret_col);
    int64_t cv = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &cv);
    ASSERT_EQ(1, cv);
}

UTEST(Edit, WrapDisablesBlockSelection)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcdef\r\nghijkl");
    wrap_off_all();

    win_edit_debug_set_block(g_edit, 0, 0, 0, 3);
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, v.sel_mode);

    win_edit_set_wrap(g_edit, true);
    v = cur_view();
    ASSERT_TRUE(v.has_selection == false);
    ASSERT_TRUE(v.sel_mode != BRD_SEL_BLOCK);

    /* the block commands are no-ops while wrap is on */
    int row = v.caret_row, col = v.caret_col;
    exec(BRED4CMD_BLOCK_LINE_DOWN, false);
    v = cur_view();
    ASSERT_EQ(row, v.caret_row);
    ASSERT_EQ(col, v.caret_col);
    ASSERT_TRUE(v.sel_mode != BRD_SEL_BLOCK);
}

/* Block selection is unavailable under wrap (T12), so Alt+down must fall
 * through to a plain caret click and the drag stays byte-based. */
UTEST(Edit, AltDragUnderWrapFallsBackToStream)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);
    open_text("abc\r\ndef");
    win_edit_set_wrap(g_edit, true);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    (void)pr;
    int x0 = (int)(pl + 1.5f * cw);
    int y0 = (int)(pt + 0.5f * lh);
    int x1 = (int)(pl + 2.5f * cw);
    int y1 = (int)(pt + 1.5f * lh);

    win_edit_debug_modifiers(g_edit, false, true, false);
    SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM((short)x0, (short)y0));
    win_edit_debug_modifiers(g_edit, false, false, false);
    SendMessageW(g_edit, WM_MOUSEMOVE, MK_LBUTTON,
                 MAKELPARAM((short)x1, (short)y1));
    SendMessageW(g_edit, WM_LBUTTONUP, 0, MAKELPARAM((short)x1, (short)y1));

    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(BRD_SEL_STREAM, (int)v.sel_mode);
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(1, v.sel_col0);
    ASSERT_EQ(1, v.sel_row1);
    ASSERT_EQ(2, v.sel_col1);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(2, v.caret_col);

    win_edit_set_wrap(g_edit, false);
}

/* A STREAM selection is logical (byte columns), so toggling wrap must
 * keep it; only BLOCK — unavailable under wrap — is dropped. */
UTEST(Edit, WrapToggleKeepsStreamSelection)
{
    ASSERT_TRUE(env_ensure());
    open_text("alpha beta\r\ngamma delta\r\nepsilon zeta");
    wrap_off_all();

    win_edit_debug_set_selection(g_edit, 0, 3, 2, 5);
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(BRD_SEL_STREAM, v.sel_mode);
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(2, v.sel_row1);

    win_edit_set_wrap(g_edit, true);
    ASSERT_TRUE(win_edit_get_wrap(g_edit));
    v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(BRD_SEL_STREAM, v.sel_mode);
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(3, v.sel_col0);
    ASSERT_EQ(2, v.sel_row1);
    ASSERT_EQ(5, v.sel_col1);
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(5, v.caret_col);

    /* the selection still works as a selection: a typed char replaces it */
    win_edit_set_wrap(g_edit, false);
    v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(3, v.sel_col0);
    ASSERT_EQ(2, v.sel_row1);
    ASSERT_EQ(5, v.sel_col1);

    send_char('X');
    v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_TRUE(line_is(0, "alpXon zeta"));
    wrap_off_all();
}

UTEST(Edit, WrapTypingRelayoutsAndUndoRestores)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 4);

    char *line = runs_of_a(w);          /* exactly one visual row */
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    win_edit_set_wrap(g_edit, true);

    uint64_t total = 0;
    win_edit_debug_wrap(g_edit, NULL, &total, NULL);
    ASSERT_EQ(1u, total);

    win_edit_debug_set_selection(g_edit, 0, (int)w, 0, (int)w);
    send_char('x');
    win_edit_debug_wrap(g_edit, NULL, &total, NULL);
    ASSERT_EQ(2u, total);               /* crossed the width */
    ASSERT_EQ((int)(w + 1u), cur_view().caret_col);

    exec(BRED4CMD_UNDO, false);
    win_edit_debug_wrap(g_edit, NULL, &total, NULL);
    ASSERT_EQ(1u, total);
    ASSERT_EQ((int)w, cur_view().caret_col);
}

/* Typing spaces into a long unbroken line must not add rows: the total
 * must match a fresh measurement of the same final text. */
UTEST(Edit, WrapTypingSpacesInMegaLineKeepsLayout)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();

    char *line = runs_of_a(1000);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    win_edit_set_wrap(g_edit, true);

    static const int cols[] = { 10, 12, 14, 16, 18 };
    for (int i = 0; i < 5; i++) {
        win_edit_debug_set_selection(g_edit, 0, cols[i], 0, cols[i]);
        send_char(' ');
    }
    int64_t cv = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &cv);   /* measures the line */
    uint64_t inc = 0;
    win_edit_debug_wrap(g_edit, NULL, &inc, NULL);

    BrdLineBytes lb = brd_doc_line_bytes(g_doc, 0);
    char *final = (char *)malloc(lb.len + 1);
    ASSERT_TRUE(final != NULL);
    memcpy(final, lb.ptr, lb.len);
    final[lb.len] = 0;

    wrap_off_all();
    open_text(final);
    free(final);
    win_edit_set_wrap(g_edit, true);
    win_edit_debug_wrap(g_edit, NULL, NULL, &cv);
    uint64_t fresh = 0;
    win_edit_debug_wrap(g_edit, NULL, &fresh, NULL);

    ASSERT_EQ(fresh, inc);
    wrap_off_all();
}

/* Measure the caret line, then rebuild the wrap layout from scratch.
 * Returns the edited total and the fresh one: a precise-but-wrong
 * realignment hides behind the "exact" flag, so the caller compares. */
static void wrap_rows_edited_and_fresh(uint64_t *out_inc, uint64_t *out_fresh)
{
    int64_t cv = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &cv);
    *out_inc = 0;
    win_edit_debug_wrap(g_edit, NULL, out_inc, NULL);
    win_edit_set_wrap(g_edit, false);
    win_edit_set_wrap(g_edit, true);
    win_edit_debug_wrap(g_edit, NULL, NULL, &cv);
    *out_fresh = 0;
    win_edit_debug_wrap(g_edit, NULL, out_fresh, NULL);
}

/* A same-row range edit under wrap must land on the same layout as a
 * fresh measurement of the final text: the range note carries real byte
 * lengths and the breaks realign in place. Tabs around the spanned bytes
 * re-phase every downstream tab, so a wrong length shifts the layout by
 * more than its own width (the 1-vs-418 regression shape). */
UTEST(Edit, WrapRangeEditKeepsLayout)
{
    ASSERT_TRUE(env_ensure());
    wrap_off_all();

    static char text[601];
    size_t n = 0;
    for (int i = 0; i < 100; i++) {
        text[n++] = 'a'; text[n++] = 'b'; text[n++] = 'c';
        text[n++] = '\t'; text[n++] = 'X'; text[n++] = 'Y';
    }
    text[n] = 0;
    open_text(text);
    win_edit_set_wrap(g_edit, true);

    int64_t cv = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &cv);       /* measures the line */

    BrdWrapWalkStats w0, w1;
    brd_wrap_debug_walk_stats(&w0);
    win_edit_debug_set_selection(g_edit, 0, 100, 0, 160);
    exec(BRED4CMD_DELETE_FWD, false);
    brd_wrap_debug_walk_stats(&w1);
    ASSERT_TRUE(w1.walks > w0.walks);         /* precise, not invalidate */
    {
        uint64_t inc = 0, fresh = 0;
        wrap_rows_edited_and_fresh(&inc, &fresh);
        ASSERT_EQ(fresh, inc);
    }

    fake_clip_utf8("Z\t\tWxY\t");
    brd_wrap_debug_walk_stats(&w0);
    win_edit_debug_set_selection(g_edit, 0, 40, 0, 70);
    exec(BRED4CMD_PASTE, false);
    brd_wrap_debug_walk_stats(&w1);
    ASSERT_TRUE(w1.walks > w0.walks);
    {
        uint64_t inc = 0, fresh = 0;
        wrap_rows_edited_and_fresh(&inc, &fresh);
        ASSERT_EQ(fresh, inc);
    }

    brd_wrap_debug_walk_stats(&w0);
    exec(BRED4CMD_UNDO, false);
    brd_wrap_debug_walk_stats(&w1);
    ASSERT_TRUE(w1.walks > w0.walks);
    {
        uint64_t inc = 0, fresh = 0;
        wrap_rows_edited_and_fresh(&inc, &fresh);
        ASSERT_EQ(fresh, inc);
    }

    exec(BRED4CMD_REDO, false);
    {
        uint64_t inc = 0, fresh = 0;
        wrap_rows_edited_and_fresh(&inc, &fresh);
        ASSERT_EQ(fresh, inc);
    }

    wrap_off_all();
}

/* Undo of a Tab edit near the end of the mega line. The undo step
 * re-resolves the tab's absolute cell through cells_after_edit; without
 * a grid checkpoint a naive resolve walks the line from byte 0. A >64K
 * line must degrade to stale cells instead (cells_after_edit is
 * bounded), so no cold walk is allowed here. */

UTEST(Edit, MegaWrapTabUndoCost)
{
    ASSERT_TRUE(env_ensure());
    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("sample_minified.js", &len);
    if (!raw) {
        printf("sample_minified.js not found (missing checked-in asset)\n");
        return;
    }

    doc_free();
    g_pool = flo_pool_create(64, test_vmem_ops());
    g_file = brd_file_from_mem(raw, (uint32_t)len);
    g_doc  = brd_doc_from_file(g_file, g_pool);
    ASSERT_TRUE(g_doc != NULL);
    win_edit_set_doc(g_edit, g_doc);
    if (g_edit2) win_edit_set_doc(g_edit2, g_doc);
    win_edit_set_wrap(g_edit, true);

    int64_t cv = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &cv);   /* measures the line */

    uint32_t dlen = brd_doc_line_len(g_doc, 0);
    int end = (int)dlen;
    win_edit_debug_set_selection(g_edit, 0, end - 7, 0, end);
    send_char(L'\t');                    /* Tab replaces the 7-byte selection */
    send_char(L'\t');
    send_char(L'\r');
    send_char(L'\r');
    exec(BRED4CMD_DELETE_LINE, false);   /* Ctrl+Y on the last line */

    for (int i = 0; i < 5; i++) {
        BrdGridWalkStats g0, g1;
        brd_grid_debug_walk_stats(&g0);
        exec(BRED4CMD_UNDO, false);
        brd_grid_debug_walk_stats(&g1);
        BrdView v = cur_view();
        printf("sample_minified tab-undo %d: cellofcol %llu cl (%llu cold),"
               " linecells %llu cl; caret %d:%d lines %d len %u\n",
               i,
               (unsigned long long)(g1.cell_of_col_clusters
                                    - g0.cell_of_col_clusters),
               (unsigned long long)(g1.cell_of_col_clusters_cold
                                    - g0.cell_of_col_clusters_cold),
               (unsigned long long)(g1.line_cells_clusters
                                    - g0.line_cells_clusters),
               v.caret_row, v.caret_col, g_doc->line_count,
               g_doc->line_count > 0 ? brd_doc_line_len(g_doc, 0) : 0u);
        ASSERT_EQ(g0.cell_of_col_clusters_cold,
                  g1.cell_of_col_clusters_cold);
        /* end-of-line resolves must stay row-bounded too (the merge
         * step counts a tiny line; nothing may re-walk the mega line) */
        ASSERT_TRUE(g1.line_cells_clusters - g0.line_cells_clusters <= 4096u);
    }

    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_EQ(dlen, brd_doc_line_len(g_doc, 0));

    win_edit_set_wrap(g_edit, false);
}

/* Open Recent / MRU restore under wrap: rows above the target are still
 * estimates (one each), so the first reveal can land the viewport short.
 * The restored caret must end up visible after the estimates settle. */
UTEST(Edit, WrapRestoreViewRevealsCaret)
{
    ASSERT_TRUE(env_ensure());
    wrap_off_all();

    static char text[40 * 5001 + 1];
    size_t n = 0;
    for (int line = 0; line < 40; line++) {
        memset(text + n, 'a', 5000);
        n += 5000;
        text[n++] = '\n';
    }
    text[n] = 0;
    open_text(text);

    win_edit_set_wrap(g_edit, true);

    BrdView snap;
    memset(&snap, 0, sizeof snap);
    snap.doc        = g_doc;
    snap.caret_row  = 30;
    snap.caret_col  = 0;
    snap.caret_cell = 0;
    win_edit_restore_view_at_cell(g_edit, &snap, 0);

    BrdView v = cur_view();
    int64_t cv = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &cv);
    ASSERT_EQ(30, v.caret_row);
    ASSERT_TRUE(cv >= v.v_scroll);
    ASSERT_TRUE(cv < (int64_t)v.v_scroll + 40);
}

/* Enter in a mega line: the split keeps the layout exact, so the caret
 * reveal lands on the caret's real row and it stays visible. */
UTEST(Edit, WrapEnterInMegaLineKeepsCaretVisible)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();

    char *line = runs_of_a(100000);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    win_edit_set_wrap(g_edit, true);

    /* the user is at the end of the line: reveal parks the view there */
    exec(BRED4CMD_DOC_END, false);
    BrdView before = cur_view();
    ASSERT_TRUE(before.v_scroll > 100);   /* deep inside the line */

    send_char(0x0D);
    /* let any estimate settle (the paint measures the visible rows) */
    SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);

    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    int64_t cv = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &cv);
    ASSERT_TRUE(cv >= v.v_scroll);
    ASSERT_TRUE(cv < (int64_t)v.v_scroll + 40);

    /* Backspace at the line start merges back: same invariant */
    exec(BRED4CMD_DELETE_BACK, false);
    SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    cv = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &cv);
    ASSERT_TRUE(cv >= v.v_scroll);
    ASSERT_TRUE(cv < (int64_t)v.v_scroll + 40);

    wrap_off_all();
}

UTEST(Edit, WrapResizeRemeasures)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    char *line = runs_of_a(400);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    win_edit_set_wrap(g_edit, true);

    uint32_t w1 = 0;
    int64_t cv = -1;
    win_edit_debug_wrap(g_edit, &w1, NULL, &cv);   /* measures the line */
    uint64_t total1 = 0;
    win_edit_debug_wrap(g_edit, NULL, &total1, NULL);

    MoveWindow(g_edit, 0, 0, 640, 361, TRUE);
    SendMessageW(g_edit, WM_SIZE, 0, MAKELPARAM(640, 361));

    uint32_t w2 = 0;
    win_edit_debug_wrap(g_edit, &w2, NULL, &cv);
    uint64_t total2 = 0;
    win_edit_debug_wrap(g_edit, NULL, &total2, NULL);
    ASSERT_TRUE(w2 > 0 && w2 < w1);
    ASSERT_TRUE(total2 > total1);

    MoveWindow(g_edit, 0, 0, 1184, 361, TRUE);
    SendMessageW(g_edit, WM_SIZE, 0, MAKELPARAM(1184, 361));
    uint32_t w3 = 0;
    win_edit_debug_wrap(g_edit, &w3, NULL, NULL);
    uint64_t total3 = 0;
    win_edit_debug_wrap(g_edit, NULL, &total3, NULL);
    /* the scrollbars take their share of the client area after the first
     * real resize, so the wide layout is back within one scrollbar width */
    ASSERT_TRUE(w3 > w2);
    ASSERT_TRUE(w3 + 5 >= w1);
    ASSERT_TRUE(total3 < total2);
}

/* The wrap layout never packs rows tighter than WRAP_MIN_WIDTH_CELLS: a
 * pane below that keeps 16-cell rows and horizontal scrolling comes
 * back (scrollbar, Alt+arrows, Shift+wheel). */
UTEST(Edit, WrapNarrowPaneKeepsMinimumWidthAndScrollsH)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    char *line = runs_of_a(60);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    brd_cells_recompute_max(g_doc);

    /* ~10 visible cells: below the 16-cell floor */
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    resize_edit((int)((float)pl + 10.4f * cw + (float)pr), 200);
    win_edit_set_wrap(g_edit, true);

    uint32_t w = 0;
    int64_t cv = -1;
    win_edit_debug_wrap(g_edit, &w, NULL, &cv);
    ASSERT_EQ(16u, w);
    uint64_t total = 0;
    win_edit_debug_wrap(g_edit, NULL, &total, NULL);
    ASSERT_EQ(4u, total);              /* 60 cells / 16 per row */

    /* the horizontal range exists, and the bar shows it */
    SCROLLINFO si = { .cbSize = sizeof(si), .fMask = SIF_RANGE | SIF_PAGE };
    GetScrollInfo(g_edit, SB_HORZ, &si);
    ASSERT_TRUE(si.nMax > 0);

    /* End of the first visual row: the caret is revealed, not off-window */
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    exec(BRED4CMD_LINE_END, false);
    BrdView v = cur_view();
    RECT rc;
    GetClientRect(g_edit, &rc);
    int cells = (int)(((float)rc.right - pl - pr) / cw) + 1;
    ASSERT_EQ(16, v.caret_col);
    ASSERT_TRUE(v.h_scroll > 0);
    ASSERT_TRUE(16 < (int)v.h_scroll + cells);   /* row end inside the view */
    ASSERT_TRUE(16 >= (int)v.h_scroll);          /* and not scrolled past it */

    /* Alt+Left / Alt+Right scroll the row */
    int h0 = (int)v.h_scroll;
    exec(BRED4CMD_SCROLL_CHAR_LEFT, false);
    ASSERT_EQ(h0 - 1, (int)cur_view().h_scroll);
    exec(BRED4CMD_SCROLL_CHAR_RIGHT, false);
    ASSERT_EQ(h0, (int)cur_view().h_scroll);

    /* Shift+wheel scrolls horizontally too (it used to be a no-op) */
    send_wheel(MK_SHIFT, WHEEL_DELTA);           /* up = scroll left */
    ASSERT_TRUE(cur_view().h_scroll < h0);

    /* Home brings the row back to its start */
    exec(BRED4CMD_LINE_START, false);
    ASSERT_EQ(0, (int)cur_view().h_scroll);

    resize_edit(1184, 361);
}

/* Above the floor the wrapped rows fit the pane: no horizontal offset and
 * the bar stays in its disabled shape. */
UTEST(Edit, WrapWidePaneDisablesHScroll)
{
    ASSERT_TRUE(env_ensure());
    resize_edit(1184, 361);
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    char *line = runs_of_a(300);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    win_edit_set_wrap(g_edit, true);

    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 16);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    exec(BRED4CMD_LINE_END, false);
    BrdView v = cur_view();
    uint32_t w_after = 0;
    win_edit_debug_wrap(g_edit, &w_after, NULL, NULL);
    ASSERT_EQ((int)w_after, v.caret_col);
    ASSERT_EQ(0, (int)v.h_scroll);

    SCROLLINFO si = { .cbSize = sizeof(si), .fMask = SIF_RANGE | SIF_PAGE };
    GetScrollInfo(g_edit, SB_HORZ, &si);
    ASSERT_EQ(0, (int)si.nMax);
    ASSERT_EQ(1u, (UINT)si.nPage);
}

/* Crossing the floor while resizing clamps the offset away and brings the
 * bar back to its normal range. */
UTEST(Edit, WrapResizeAcrossFloorClampsHScroll)
{
    ASSERT_TRUE(env_ensure());
    resize_edit(1184, 361);
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    char *line = runs_of_a(60);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    brd_cells_recompute_max(g_doc);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    int narrow = (int)((float)pl + 10.4f * cw + (float)pr);
    resize_edit(narrow, 200);
    win_edit_set_wrap(g_edit, true);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    exec(BRED4CMD_LINE_END, false);
    ASSERT_TRUE(cur_view().h_scroll > 0);

    resize_edit(1184, 361);
    BrdView v = cur_view();
    ASSERT_EQ(0, (int)v.h_scroll);
    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 16);
    SCROLLINFO si = { .cbSize = sizeof(si), .fMask = SIF_RANGE };
    GetScrollInfo(g_edit, SB_HORZ, &si);
    ASSERT_EQ(0, (int)si.nMax);

    /* back below the floor: the range is there again */
    resize_edit(narrow, 200);
    GetScrollInfo(g_edit, SB_HORZ, &si);
    ASSERT_TRUE(si.nMax > 0);
    resize_edit(1184, 361);
}

/* The wrap floor's edge: at fit == 15 the 16-cell row end sits in the
 * right pad and the H bar is dead; at fit == 14 the same end scrolls. */
UTEST(Edit, WrapFloorFitFifteen)
{
    ASSERT_TRUE(env_ensure());
    resize_edit(1184, 361);
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    char *line = runs_of_a(60);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    brd_cells_recompute_max(g_doc);
    win_edit_set_wrap(g_edit, true);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    RECT rc;

    resize_to_fit(15, 361);
    GetClientRect(g_edit, &rc);
    int fit = (int)(((float)rc.right - pl - pr) / cw);
    ASSERT_EQ(15, fit);
    int cells = fit + 1;
    ASSERT_EQ(16, cells);

    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_EQ(16u, w);
    uint64_t total = 0;
    win_edit_debug_wrap(g_edit, NULL, &total, NULL);
    ASSERT_EQ(4u, total);               /* 60 cells / 16 per row */

    SCROLLINFO si = { .cbSize = sizeof(si), .fMask = SIF_RANGE | SIF_PAGE };
    GetScrollInfo(g_edit, SB_HORZ, &si);
    ASSERT_EQ(0, (int)si.nMax);
    ASSERT_EQ(1u, (UINT)si.nPage);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    exec(BRED4CMD_LINE_END, false);
    ASSERT_EQ(16, cur_view().caret_col);
    ASSERT_EQ(0, (int)cur_view().h_scroll);

    /* one cell narrower: fit 14 and the same row end needs scrolling */
    resize_to_fit(14, 361);
    GetClientRect(g_edit, &rc);
    fit = (int)(((float)rc.right - pl - pr) / cw);
    ASSERT_EQ(14, fit);
    cells = fit + 1;
    ASSERT_EQ(15, cells);
    GetScrollInfo(g_edit, SB_HORZ, &si);
    ASSERT_TRUE(si.nMax > 0);
    ASSERT_EQ(15u, (UINT)si.nPage);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    exec(BRED4CMD_LINE_END, false);
    BrdView v = cur_view();
    ASSERT_EQ(16, v.caret_col);
    ASSERT_TRUE(v.h_scroll > 0);
    ASSERT_TRUE(16 < (int)v.h_scroll + cells);
    ASSERT_TRUE(16 >= (int)v.h_scroll);

    resize_edit(1184, 361);
}

/* ── wrap reflow across a width change ─────────────────────────────── */

/* `lines` lines of `cells` 'a': byte columns equal cell columns. */
static char *many_a_lines(size_t lines, size_t cells)
{
    if (lines == 0) return NULL;
    size_t n = lines * cells + (lines - 1);
    char *s = (char *)malloc(n + 1);
    if (!s) return NULL;
    size_t p = 0;
    for (size_t i = 0; i < lines; i++) {
        memset(s + p, 'a', cells);
        p += cells;
        if (i + 1 < lines) s[p++] = '\n';
    }
    s[p] = 0;
    return s;
}

static bool top_row_of(BrdView *v, int *line, uint32_t *start_cell)
{
    BrdWrapRow wr;
    if (!v->wrap_state || !v->doc
        || !brd_wrap_visual_to_row(v->wrap_state, v->doc, v->v_scroll, &wr))
        return false;
    if (line) *line = wr.line;
    if (start_cell) *start_cell = wr.start_cell;
    return true;
}

static int64_t caret_vrow(BrdView *v)
{
    BrdWrapAffinity aff = v->caret_affinity == BRD_WRAP_AFFINITY_END
        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
    uint32_t cell = brd_grid_cell_of_col(v->doc, v->caret_row,
                                         (uint32_t)v->caret_col);
    return (int64_t)brd_wrap_cell_to_visual(v->wrap_state, v->doc,
                                            v->caret_row, cell, aff);
}

static int caret_screen_col(BrdView *v)
{
    BrdWrapAffinity aff = v->caret_affinity == BRD_WRAP_AFFINITY_END
        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
    uint32_t cell = brd_grid_cell_of_col(v->doc, v->caret_row,
                                         (uint32_t)v->caret_col);
    int64_t vr = (int64_t)brd_wrap_cell_to_visual(v->wrap_state, v->doc,
                                                  v->caret_row, cell, aff);
    BrdWrapRow wr;
    if (!brd_wrap_visual_to_row(v->wrap_state, v->doc, vr, &wr))
        return -1;
    return (int)cell - (int)wr.start_cell;
}

static void pump_wrap_scan(void)
{
    for (int i = 0; i < 64; i++)
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
}

/* The scan timer follows the layout's pending estimates: a wrap toggle or
 * a width change arms TIMER_SCAN, the idle scan disarms it. */
UTEST(Edit, WrapScanTimerFollowsPending)
{
    ASSERT_TRUE(env_ensure());
    resize_edit(1184, 361);
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    char *text = many_a_lines(200, 100);
    ASSERT_TRUE(text != NULL);
    open_text(text);
    free(text);
    win_edit_set_wrap(g_edit, true);
    ASSERT_TRUE(win_edit_debug_scan_timer(g_edit));

    for (int i = 0; i < 200 && win_edit_debug_scan_timer(g_edit); i++)
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
    ASSERT_FALSE(win_edit_debug_scan_timer(g_edit));

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    resize_edit((int)((float)pl + 40.0f * cw + (float)pr), 361);
    ASSERT_TRUE(win_edit_debug_scan_timer(g_edit));

    for (int i = 0; i < 200 && win_edit_debug_scan_timer(g_edit); i++)
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
    ASSERT_FALSE(win_edit_debug_scan_timer(g_edit));

    wrap_off_all();
    resize_edit(1184, 361);
}

/* Toggling wrap with the caret visible near the end of a file whose lines
 * wrap must leave it in view: the toggle pins the top line and measures
 * the lines between it and the caret before deciding whether to reveal. */
UTEST(Edit, WrapToggleNearDocEndKeepsCaretVisible)
{
    ASSERT_TRUE(env_ensure());
    SendMessageW(g_edit, WM_KILLFOCUS, 0, 0);
    resize_edit(1184, 361);
    open_text("");
    wrap_off_all();

    char *text = many_a_lines(200, 5000);
    ASSERT_TRUE(text != NULL);
    open_text(text);
    free(text);
    brd_cells_recompute_max(g_doc);

    exec(BRED4CMD_DOC_END, false);
    BrdView before = cur_view();
    ASSERT_EQ(199, before.caret_row);
    ASSERT_TRUE(before.v_scroll > 0);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    RECT rc;
    GetClientRect(g_edit, &rc);
    int vis = (int)(((float)rc.bottom - pt) / lh);
    ASSERT_TRUE(vis > 0);

    win_edit_set_wrap(g_edit, true);

    BrdView v = cur_view();
    int64_t cv = caret_vrow(&v);
    ASSERT_TRUE(cv >= v.v_scroll);
    ASSERT_TRUE(cv < (int64_t)v.v_scroll + vis);

    /* the background scan turns the rows above the anchor into true counts:
     * the anchored content and the caret must both stay put */
    pump_wrap_scan();
    v = cur_view();
    cv = caret_vrow(&v);
    ASSERT_TRUE(cv >= v.v_scroll);
    ASSERT_TRUE(cv < (int64_t)v.v_scroll + vis);

    wrap_off_all();
}

/* A caret scrolled out of view must survive the wrap toggle: the pinned
 * top line stays on top and the viewport does not jump back to the caret. */
UTEST(Edit, WrapToggleKeepsOffscreenCaretParked)
{
    ASSERT_TRUE(env_ensure());
    resize_edit(1184, 361);
    open_text("");
    wrap_off_all();

    char *text = many_a_lines(300, 100);
    ASSERT_TRUE(text != NULL);
    open_text(text);
    free(text);
    brd_cells_recompute_max(g_doc);

    SendMessageW(g_edit, WM_SETFOCUS, 0, 0);
    exec(BRED4CMD_DOC_END, false);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    (void)cw;
    RECT rc;
    GetClientRect(g_edit, &rc);
    int vis = (int)(((float)rc.bottom - pt) / lh);
    ASSERT_TRUE(vis > 0);
    for (int i = 0; i < 5; i++)
        SendMessageW(g_edit, WM_VSCROLL, SB_PAGEUP, 0);

    BrdView before = cur_view();
    ASSERT_TRUE(before.caret_row >= before.v_scroll + vis);
    int top_line = (int)before.v_scroll;
    ASSERT_TRUE(top_line > 0);

    win_edit_set_wrap(g_edit, true);
    pump_wrap_scan();

    BrdView after = cur_view();
    ASSERT_TRUE(caret_vrow(&after) >= after.v_scroll + vis);
    int line = -1;
    uint32_t cell = 0;
    ASSERT_TRUE(top_row_of(&after, &line, &cell));
    ASSERT_EQ((int64_t)top_line, (int64_t)line);
    ASSERT_EQ(0, (int64_t)cell);

    win_edit_set_wrap(g_edit, false);
    BrdView off = cur_view();
    ASSERT_TRUE(off.caret_row >= off.v_scroll + vis);
    ASSERT_EQ((int64_t)top_line, (int64_t)off.v_scroll);

    wrap_off_all();
    resize_edit(1184, 361);
}

/* A width change invalidates every break while v_scroll keeps its number;
 * the row that was on top must stay on top, both right after WM_SIZE and
 * after the scan has made the rows above it exact. */
UTEST(Edit, WrapResizeKeepsTopRow)
{
    ASSERT_TRUE(env_ensure());
    SendMessageW(g_edit, WM_KILLFOCUS, 0, 0);
    resize_edit(1184, 361);
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    char *text = many_a_lines(300, 100);
    ASSERT_TRUE(text != NULL);
    open_text(text);
    free(text);
    brd_cells_recompute_max(g_doc);
    win_edit_set_wrap(g_edit, true);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    resize_edit((int)((float)pl + 40.0f * cw + (float)pr), 361);
    uint32_t w1 = 0;
    win_edit_debug_wrap(g_edit, &w1, NULL, NULL);
    ASSERT_TRUE(w1 > 16);
    pump_wrap_scan();

    exec(BRED4CMD_DOC_END, false);
    BrdView before = cur_view();
    ASSERT_TRUE(before.v_scroll > 0);
    int line0 = -1;
    uint32_t cell0 = 0;
    ASSERT_TRUE(top_row_of(&before, &line0, &cell0));

    resize_edit((int)((float)pl + 28.0f * cw + (float)pr), 361);
    uint32_t w2 = 0;
    win_edit_debug_wrap(g_edit, &w2, NULL, NULL);
    ASSERT_TRUE(w2 > 0 && w2 < w1);

    BrdView after = cur_view();
    int line1 = -1;
    uint32_t cell1 = 0;
    ASSERT_TRUE(top_row_of(&after, &line1, &cell1));
    ASSERT_EQ((int64_t)line0, (int64_t)line1);
    ASSERT_EQ((int64_t)cell0, (int64_t)cell1);

    pump_wrap_scan();

    BrdView scanned = cur_view();
    int line2 = -1;
    uint32_t cell2 = 0;
    ASSERT_TRUE(top_row_of(&scanned, &line2, &cell2));
    ASSERT_EQ((int64_t)line0, (int64_t)line2);
    ASSERT_EQ((int64_t)cell0, (int64_t)cell2);

    uint64_t per_line = (100u + w2 - 1u) / w2;
    ASSERT_EQ((int64_t)(300ull * per_line),
              (int64_t)brd_wrap_total_rows(scanned.wrap_state));
    ASSERT_TRUE(scanned.v_scroll != after.v_scroll);
}

/* ── Go to Line ─────────────────────────────────────────────────────── */

UTEST(Edit, GotoLineMovesCaretAndClearsSelection)
{
    ASSERT_TRUE(env_ensure());
    open_text("one\r\ntwo\r\nthree");
    win_edit_debug_set_selection(g_edit, 0, 0, 1, 2);
    ASSERT_TRUE(cur_view().has_selection);

    win_edit_goto_line(g_edit, 3);

    BrdView v = cur_view();
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_EQ(-1, v.caret_cell);
    ASSERT_EQ((int)BRD_SEL_NONE, (int)v.sel_mode);
    ASSERT_FALSE(v.has_selection);

    int line = 0, col = 0;
    win_edit_get_caret(g_edit, &line, &col);
    ASSERT_EQ(3, line);
    ASSERT_EQ(1, col);
}

UTEST(Edit, GotoLineClampsToDocumentBounds)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\r\nb\r\nc");
    ASSERT_EQ(3, g_doc->line_count);

    win_edit_goto_line(g_edit, 0);
    ASSERT_EQ(0, cur_view().caret_row);
    win_edit_goto_line(g_edit, -7);
    ASSERT_EQ(0, cur_view().caret_row);
    win_edit_goto_line(g_edit, 999);
    ASSERT_EQ(2, cur_view().caret_row);
}

UTEST(Edit, GotoLineCollapsesBlockAxis)
{
    ASSERT_TRUE(env_ensure());
    open_text("aa\r\nbb\r\ncc\r\ndd");
    wrap_off_all();
    win_edit_debug_set_block(g_edit, 0, 1, 3, 1);
    BrdView v = cur_view();
    ASSERT_EQ((int)BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_TRUE(v.has_selection);

    win_edit_goto_line(g_edit, 2);

    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_EQ(-1, v.caret_cell);
    ASSERT_EQ((int)BRD_SEL_NONE, (int)v.sel_mode);
    ASSERT_FALSE(v.has_selection);
}

UTEST(Edit, GotoLineRevealsTargetAndResetsHScroll)
{
    ASSERT_TRUE(env_ensure());
    resize_edit(1184, 361);
    wrap_off_all();

    char *text = many_a_lines(200, 300);
    ASSERT_TRUE(text != NULL);
    open_text(text);
    free(text);
    brd_cells_recompute_max(g_doc);

    exec(BRED4CMD_DOC_START, false);
    exec(BRED4CMD_LINE_END, false);
    ASSERT_TRUE(cur_view().h_scroll > 0);

    win_edit_goto_line(g_edit, 150);

    BrdView v = cur_view();
    ASSERT_EQ(149, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_EQ(0, v.h_scroll);

    int cells = 0, rows = 0;
    win_edit_debug_metrics(g_edit, &cells, &rows);
    ASSERT_TRUE(rows > 0);
    ASSERT_TRUE(v.v_scroll <= 149);
    ASSERT_TRUE(149 < v.v_scroll + rows);
}

UTEST(Edit, GotoLineUnderWrapUsesDocumentLine)
{
    ASSERT_TRUE(env_ensure());
    resize_edit(1184, 361);
    wrap_off_all();

    char *text = (char *)malloc(300 + 8);
    ASSERT_TRUE(text != NULL);
    memset(text, 'a', 300);
    memcpy(text + 300, "\r\nshort", 8);
    open_text(text);
    free(text);
    brd_cells_recompute_max(g_doc);

    win_edit_set_wrap(g_edit, true);
    pump_wrap_scan();

    win_edit_goto_line(g_edit, 2);

    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);

    uint64_t total = 0;
    win_edit_debug_wrap(g_edit, NULL, &total, NULL);
    int64_t cv = caret_vrow(&v);
    ASSERT_EQ((int64_t)total - 1, cv);

    int cells = 0, rows = 0;
    win_edit_debug_metrics(g_edit, &cells, &rows);
    ASSERT_TRUE(rows > 0);
    ASSERT_TRUE(v.v_scroll <= cv);
    ASSERT_TRUE(cv < (int64_t)v.v_scroll + rows);

    win_edit_set_wrap(g_edit, false);
}

UTEST(Edit, GotoLineDoesNotTouchTextOrUndo)
{
    ASSERT_TRUE(env_ensure());
    open_text("alpha\r\nbeta");
    ASSERT_FALSE(brd_doc_can_undo(g_doc));

    win_edit_goto_line(g_edit, 2);

    ASSERT_FALSE(brd_doc_can_undo(g_doc));
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "alpha"));
    ASSERT_TRUE(line_is(1, "beta"));
}

/* With focus the reflow may reveal the caret; the top captured right
 * after WM_SIZE must survive the scan, and the caret must stay visible. */
UTEST(Edit, WrapResizeFocusedScanKeepsCaret)
{
    ASSERT_TRUE(env_ensure());
    resize_edit(1184, 361);
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    char *text = many_a_lines(300, 100);
    ASSERT_TRUE(text != NULL);
    open_text(text);
    free(text);
    brd_cells_recompute_max(g_doc);
    win_edit_set_wrap(g_edit, true);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    resize_edit((int)((float)pl + 40.0f * cw + (float)pr), 361);
    pump_wrap_scan();

    SendMessageW(g_edit, WM_SETFOCUS, 0, 0);
    exec(BRED4CMD_DOC_END, false);

    resize_edit((int)((float)pl + 28.0f * cw + (float)pr), 361);

    RECT rc;
    GetClientRect(g_edit, &rc);
    int vis = (int)(((float)rc.bottom - pt) / lh);

    BrdView after = cur_view();
    int line0 = -1;
    uint32_t cell0 = 0;
    ASSERT_TRUE(top_row_of(&after, &line0, &cell0));
    int64_t vr0 = caret_vrow(&after);
    ASSERT_TRUE(vr0 >= after.v_scroll && vr0 < after.v_scroll + vis);

    pump_wrap_scan();

    BrdView scanned = cur_view();
    int line1 = -1;
    uint32_t cell1 = 0;
    ASSERT_TRUE(top_row_of(&scanned, &line1, &cell1));
    ASSERT_EQ((int64_t)line0, (int64_t)line1);
    ASSERT_EQ((int64_t)cell0, (int64_t)cell1);
    int64_t vr1 = caret_vrow(&scanned);
    ASSERT_TRUE(vr1 >= scanned.v_scroll && vr1 < scanned.v_scroll + vis);
}

/* The wrap goal is a screen column; a width change moves the row starts,
 * so Up/Down must use the column the caret is displayed at now. */
UTEST(Edit, WrapResizeReanchorsGoal)
{
    ASSERT_TRUE(env_ensure());
    SendMessageW(g_edit, WM_KILLFOCUS, 0, 0);
    resize_edit(1184, 361);
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    char *line = runs_of_a(400);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    brd_cells_recompute_max(g_doc);
    win_edit_set_wrap(g_edit, true);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    int wide_px   = (int)((float)pl + 40.0f * cw + (float)pr);
    int narrow_px = (int)((float)pl + 28.0f * cw + (float)pr);

    resize_edit(narrow_px, 361);
    uint32_t w_narrow = 0;
    win_edit_debug_wrap(g_edit, &w_narrow, NULL, NULL);
    resize_edit(wide_px, 361);
    uint32_t w_wide = 0;
    win_edit_debug_wrap(g_edit, &w_wide, NULL, NULL);
    ASSERT_TRUE(w_wide > w_narrow && w_narrow > 16);

    /* a cell in row 2 whose screen column differs between the widths */
    int base = 2 * (int)w_wide;
    int cell = base + 1;
    while (cell < base + (int)w_wide
           && cell % (int)w_wide == cell % (int)w_narrow)
        cell++;
    ASSERT_TRUE(cell < base + (int)w_wide);
    ASSERT_TRUE(cell % (int)w_wide != cell % (int)w_narrow);

    win_edit_debug_set_selection(g_edit, 0, cell, 0, cell);
    BrdView v0 = cur_view();
    int screen_before = caret_screen_col(&v0);
    ASSERT_EQ((int64_t)(cell % (int)w_wide), (int64_t)screen_before);

    resize_edit(narrow_px, 361);
    BrdView v1 = cur_view();
    int screen_after = caret_screen_col(&v1);
    ASSERT_TRUE(screen_after >= 0 && screen_after != screen_before);

    exec(BRED4CMD_LINE_DOWN, false);

    BrdView v2 = cur_view();
    ASSERT_EQ((int64_t)screen_after, (int64_t)win_edit_debug_goal(g_edit));
    ASSERT_EQ((int64_t)screen_after, (int64_t)caret_screen_col(&v2));
    ASSERT_TRUE(v2.caret_col > v1.caret_col);
}

/* A focused pane whose caret was scrolled out of view must keep its
 * viewport on a width change instead of jumping back to the caret. */
UTEST(Edit, WrapResizeOffscreenCaretKeepsView)
{
    ASSERT_TRUE(env_ensure());
    resize_edit(1184, 361);
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    char *text = many_a_lines(300, 100);
    ASSERT_TRUE(text != NULL);
    open_text(text);
    free(text);
    brd_cells_recompute_max(g_doc);
    win_edit_set_wrap(g_edit, true);

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    resize_edit((int)((float)pl + 40.0f * cw + (float)pr), 361);
    pump_wrap_scan();

    SendMessageW(g_edit, WM_SETFOCUS, 0, 0);
    exec(BRED4CMD_DOC_END, false);

    RECT rc;
    GetClientRect(g_edit, &rc);
    int vis = (int)(((float)rc.bottom - pt) / lh);
    for (int i = 0; i < 5; i++)
        SendMessageW(g_edit, WM_VSCROLL, SB_PAGEUP, 0);

    BrdView before = cur_view();
    ASSERT_TRUE(caret_vrow(&before) >= before.v_scroll + vis);
    int line0 = -1;
    uint32_t cell0 = 0;
    ASSERT_TRUE(top_row_of(&before, &line0, &cell0));

    resize_edit((int)((float)pl + 28.0f * cw + (float)pr), 361);

    BrdView after = cur_view();
    int line1 = -1;
    uint32_t cell1 = 0;
    ASSERT_TRUE(top_row_of(&after, &line1, &cell1));
    ASSERT_EQ((int64_t)line0, (int64_t)line1);
    ASSERT_EQ((int64_t)cell0, (int64_t)cell1);
}

/* Two documents with the same line count: the layout must be rebuilt for
 * the new doc_id instead of keeping the old breaks (equal line counts
 * hide a missing reset). */
UTEST(Edit, WrapDocSwitchSameLineCount)
{
    ASSERT_TRUE(env_ensure());
    resize_edit(1184, 361);
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    char *a = many_a_lines(3, 100);
    ASSERT_TRUE(a != NULL);
    open_text(a);
    free(a);
    brd_cells_recompute_max(g_doc);
    win_edit_set_wrap(g_edit, true);
    resize_to_fit(40, 361);
    pump_wrap_scan();

    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 16 && w < 100);
    uint64_t total = 0;
    win_edit_debug_wrap(g_edit, NULL, &total, NULL);
    uint64_t per = (100u + w - 1u) / w;
    ASSERT_EQ((int64_t)(3ull * per), (int64_t)total);

    BrdView va = cur_view();
    BrdWrapRow wr;
    ASSERT_TRUE(brd_wrap_visual_to_row(va.wrap_state, g_doc, 0, &wr));
    ASSERT_EQ(0u, wr.start_cell);
    ASSERT_EQ(w, wr.end_cell);

    /* same line count (3), other line lengths: the layout must reset */
    char *b = many_a_lines(3, 10);
    ASSERT_TRUE(b != NULL);
    open_text(b);
    free(b);
    brd_cells_recompute_max(g_doc);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(win_edit_get_wrap(g_edit));
    BrdView vb = cur_view();
    ASSERT_EQ(0, (int)vb.v_scroll);
    ASSERT_EQ(0, vb.caret_row);
    ASSERT_EQ(0, vb.caret_col);

    pump_wrap_scan();
    win_edit_debug_wrap(g_edit, NULL, &total, NULL);
    ASSERT_EQ(3u, total);
    ASSERT_TRUE(brd_wrap_line_exact(vb.wrap_state, 0));
    ASSERT_EQ(1u, brd_wrap_line_rows(vb.wrap_state, 0));
    ASSERT_TRUE(brd_wrap_visual_to_row(vb.wrap_state, g_doc, 0, &wr));
    ASSERT_EQ(0u, wr.start_cell);
    ASSERT_EQ(10u, wr.end_cell);

    resize_edit(1184, 361);
}

UTEST(Edit, WrapHotkeyAltZTogglesThroughParent)
{
    ASSERT_TRUE(env_ensure());
    open_text("short");
    wrap_off_all();
    ASSERT_FALSE(win_edit_get_wrap(g_edit));

    /* the pane forwards one window-wide state to its parent */
    SendMessageW(g_edit, WM_SYSKEYDOWN, 'Z', (LPARAM)KF_ALTDOWN);
    ASSERT_TRUE(win_edit_get_wrap(g_edit));

    SendMessageW(g_edit, WM_SYSKEYDOWN, 'Z', (LPARAM)KF_ALTDOWN);
    ASSERT_FALSE(win_edit_get_wrap(g_edit));
}

/* Ctrl+Y clears the line and removes its EOL: the wrap layout must lose
 * the same line the document did. It used to be notified as a same-line
 * edit, so the next vertical move read a stale row and could land inside
 * a UTF-8 sequence. */
UTEST(Edit, CtrlYWithWrapKeepsLayoutLineCount)
{
    ASSERT_TRUE(env_ensure());
    open_text("\xCE\xB1\xCE\xB2\xCE\xB3\r\nxy\r\nz");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_EQ(g_doc->line_count, win_edit_debug_wrap_lines(g_edit));

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    exec(BRED4CMD_DELETE_LINE, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_EQ(g_doc->line_count, win_edit_debug_wrap_lines(g_edit));

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_EQ(g_doc->line_count, win_edit_debug_wrap_lines(g_edit));
    exec(BRED4CMD_REDO, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_EQ(g_doc->line_count, win_edit_debug_wrap_lines(g_edit));

    exec(BRED4CMD_PAGE_UP, false);
    BrdView v = cur_view();
    ASSERT_EQ((int)brd_doc_snap_col(g_doc, v.caret_row, (uint32_t)v.caret_col),
              v.caret_col);
    win_edit_set_wrap(g_edit, false);
}

/* Overwriting a base right before a joining codepoint (an emoji skin-tone
 * modifier is Extend) merges both into one cluster: the caret at the end
 * of the typed byte used to sit inside that cluster. */
UTEST(Edit, OverwriteBeforeJoiningMarkKeepsClusterBoundary)
{
    ASSERT_TRUE(env_ensure());
    /* U+3044 + U+1F3FE (Extend) + U+3052 */
    open_text("\xE3\x81\x84\xF0\x9F\x8F\xBE\xE3\x81\x92");
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    send_char(L'G');

    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(5, v.caret_col);          /* G + modifier are one cluster */
    ASSERT_EQ((int)brd_doc_snap_col(g_doc, 0, (uint32_t)v.caret_col),
              v.caret_col);
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
}

/* Home at a wrapped row end goes to THAT row's start (the caret is
 * displayed at the row's end via END affinity; flipping the affinity
 * before resolving the row used to walk into the next row instead). */
UTEST(Edit, WrapHomeAtRowEndStaysInThatRow)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 8);

    char *line = runs_of_a((size_t)w * 3u + 5u);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    win_edit_set_wrap(g_edit, true);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    exec(BRED4CMD_LINE_END, false);
    ASSERT_EQ((int)w, cur_view().caret_col);      /* row 0's end = a break */
    exec(BRED4CMD_LINE_START, false);
    ASSERT_EQ(0, cur_view().caret_col);           /* row 0's start, not row 1's */
    ASSERT_EQ(0, win_edit_debug_goal(g_edit));

    /* a continuation row's own start is a no-op for Home */
    win_edit_debug_set_selection(g_edit, 0, (int)w, 0, (int)w);
    exec(BRED4CMD_LINE_START, false);
    ASSERT_EQ((int)w, cur_view().caret_col);
}

/* Arrow-key latency on the 1-MB single-line sample_mega.json. Wrap fills the
 * viewport with visual rows of that one line, so each press resolves the
 * caret cell and re-maps a visual row; a per-key walk of the whole line
 * or the layout here would show up as tens of milliseconds (regression
 * guard, budget in Debug). */
static double arrow_bench_ms(int n, WinEditCmd cmd)
{
    double t0 = test_now_ms();
    for (int i = 0; i < n; i++) exec(cmd, false);
    return (test_now_ms() - t0) / n;
}

UTEST(Edit, MegaLineArrowExecCost)
{
    ASSERT_TRUE(env_ensure());
    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("sample_mega.json", &len);
    if (!raw) {
        printf("sample_mega.json not found (missing checked-in asset)\n");
        return;
    }

    doc_free();
    g_pool = flo_pool_create(64, test_vmem_ops());
    g_file = brd_file_from_mem(raw, (uint32_t)len);
    g_doc  = brd_doc_from_file(g_file, g_pool);
    ASSERT_TRUE(g_doc != NULL);
    win_edit_set_doc(g_edit, g_doc);
    if (g_edit2) win_edit_set_doc(g_edit2, g_doc);
    win_edit_set_wrap(g_edit, false);

    win_edit_debug_set_selection(g_edit, 0, 500000, 0, 500000);
    double nw_right = arrow_bench_ms(20, BRED4CMD_CHAR_RIGHT);
    double nw_left  = arrow_bench_ms(20, BRED4CMD_CHAR_LEFT);
    printf("mega arrows no-wrap: right %.3f, left %.3f ms/key\n",
           nw_right, nw_left);
    TIMING_ASSERT(nw_right < 10.0);
    TIMING_ASSERT(nw_left < 10.0);

    win_edit_set_wrap(g_edit, true);
    win_edit_debug_set_selection(g_edit, 0, 500000, 0, 500000);
    double w_right = arrow_bench_ms(20, BRED4CMD_CHAR_RIGHT);
    double w_left  = arrow_bench_ms(20, BRED4CMD_CHAR_LEFT);
    printf("mega arrows wrap: right %.3f, left %.3f ms/key\n",
           w_right, w_left);
    TIMING_ASSERT(w_right < 50.0);
    TIMING_ASSERT(w_left < 50.0);
    win_edit_set_wrap(g_edit, false);
}

static double qpc_now(void)
{
    return test_now_ms();
}

static double qpc_ms_since(double t0)
{
    return test_now_ms() - t0;
}

static void print_walk_delta(const char *label,
                             const BrdGridWalkStats *g0,
                             const BrdWrapWalkStats *w0)
{
    BrdGridWalkStats g;
    BrdWrapWalkStats w;
    brd_grid_debug_walk_stats(&g);
    brd_wrap_debug_walk_stats(&w);
    printf("  %s walks: cellofcol %llu calls / %llu cl (%llu cold),"
           " rebuild %llu cl (%llu from0), linecells %llu cl,"
           " snap %llu cl / %llu calls;"
           " wrap %llu cl / %llu walks / %llu measures\n",
           label,
           (unsigned long long)(g.cell_of_col_calls - g0->cell_of_col_calls),
           (unsigned long long)(g.cell_of_col_clusters
                                - g0->cell_of_col_clusters),
           (unsigned long long)(g.cell_of_col_clusters_cold
                                - g0->cell_of_col_clusters_cold),
           (unsigned long long)(g.rebuild_clusters - g0->rebuild_clusters),
           (unsigned long long)(g.rebuild_clusters_from_zero
                                - g0->rebuild_clusters_from_zero),
           (unsigned long long)(g.line_cells_clusters
                                - g0->line_cells_clusters),
           (unsigned long long)(g.snap_clusters - g0->snap_clusters),
           (unsigned long long)(g.snap_calls - g0->snap_calls),
           (unsigned long long)(w.walk_clusters - w0->walk_clusters),
           (unsigned long long)(w.walks - w0->walks),
           (unsigned long long)(w.ensure_line_measures
                                - w0->ensure_line_measures));
}

/* Enter on the 2.35-MB single-line asset with a 4-KB leading run: the
 * prefix scan/copy is O(indent) and must not walk or flatten the line. */
UTEST(Edit, MegaEnterAutoIndentCost)
{
    ASSERT_TRUE(env_ensure());
    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("sample_minified.js", &len);
    if (!raw) {
        printf("sample_minified.js not found (missing checked-in asset)\n");
        return;
    }

    const uint32_t indent = 4096;
    uint8_t *text = (uint8_t *)malloc((size_t)indent + len);
    ASSERT_TRUE(text != NULL);
    memset(text, ' ', indent);
    memcpy(text + indent, raw, len);
    free(raw);

    doc_free();
    g_pool = flo_pool_create(64, test_vmem_ops());
    g_file = brd_file_from_mem(text, (uint32_t)(indent + len));
    g_doc  = brd_doc_from_file(g_file, g_pool);
    ASSERT_TRUE(g_doc != NULL);
    win_edit_set_doc(g_edit, g_doc);
    if (g_edit2) win_edit_set_doc(g_edit2, g_doc);
    win_edit_set_wrap(g_edit, false);

    exec(BRED4CMD_LINE_END, false);
    ASSERT_EQ((int)(indent + len), cur_view().caret_col);

    BrdGridWalkStats g0;
    brd_grid_debug_walk_stats(&g0);
    double t0 = qpc_now();
    send_char(L'\r');
    double ms = qpc_ms_since(t0);
    BrdGridWalkStats g1;
    brd_grid_debug_walk_stats(&g1);

    printf("mega enter autoindent: %.3f ms\n", ms);
    TIMING_ASSERT(ms < 100.0);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_EQ(indent, brd_doc_line_len(g_doc, 1));
    ASSERT_EQ((int)indent, cur_view().caret_col);
    ASSERT_EQ((uint64_t)g0.line_cells_clusters,
              (uint64_t)g1.line_cells_clusters);
}

/* Tab-size change on the 2.35-MB line: the doc marks every line stale;
 * the caret/goal path must not fall back to a whole-line cell walk. */
UTEST(Edit, MegaTabSizeChangeCost)
{
    ASSERT_TRUE(env_ensure());
    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("sample_minified.js", &len);
    if (!raw) {
        printf("sample_minified.js not found (missing checked-in asset)\n");
        return;
    }

    doc_free();
    g_pool = flo_pool_create(64, test_vmem_ops());
    g_file = brd_file_from_mem(raw, (uint32_t)len);
    g_doc  = brd_doc_from_file(g_file, g_pool);
    ASSERT_TRUE(g_doc != NULL);
    win_edit_set_doc(g_edit, g_doc);
    if (g_edit2) win_edit_set_doc(g_edit2, g_doc);
    win_edit_set_wrap(g_edit, false);
    win_edit_debug_set_selection(g_edit, 0, 500000, 0, 500000);

    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    double t0 = qpc_now();
    win_edit_set_tab_size(g_edit, 8);
    double ms = qpc_ms_since(t0);
    brd_grid_debug_walk_stats(&g1);

    printf("mega tab-size change: %.3f ms\n", ms);
    TIMING_ASSERT(ms < 100.0);
    ASSERT_EQ(8, (int)g_doc->tab_size);
    ASSERT_EQ((uint64_t)0,
              g1.line_cells_clusters - g0.line_cells_clusters);
    win_edit_set_tab_size(g_edit, 4);
}

/* Block copy/delete on the 2.35-MB line: the cell->byte spans must come
 * from a bounded/windowed map, never from a whole-line cells walk. */
UTEST(Edit, MegaBlockCopyDeleteCost)
{
    ASSERT_TRUE(env_ensure());
    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("sample_minified.js", &len);
    if (!raw) {
        printf("sample_minified.js not found (missing checked-in asset)\n");
        return;
    }

    doc_free();
    g_pool = flo_pool_create(64, test_vmem_ops());
    g_file = brd_file_from_mem(raw, (uint32_t)len);
    g_doc  = brd_doc_from_file(g_file, g_pool);
    ASSERT_TRUE(g_doc != NULL);
    win_edit_set_doc(g_edit, g_doc);
    if (g_edit2) win_edit_set_doc(g_edit2, g_doc);
    win_edit_set_wrap(g_edit, false);
    fake_clip_utf8("");

    win_edit_debug_set_block(g_edit, 0, 500000, 0, 500010);
    ASSERT_EQ(BRD_SEL_BLOCK, (int)cur_view().sel_mode);

    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    double t0 = qpc_now();
    exec(BRED4CMD_COPY, false);
    double ms_copy = qpc_ms_since(t0);
    brd_grid_debug_walk_stats(&g1);
    printf("mega block copy: %.3f ms\n", ms_copy);
    TIMING_ASSERT(ms_copy < 50.0);
    ASSERT_EQ((uint64_t)g0.line_cells_clusters,
              (uint64_t)g1.line_cells_clusters);

    brd_grid_debug_walk_stats(&g0);
    t0 = qpc_now();
    exec(BRED4CMD_DELETE_FWD, false);
    double ms_del = qpc_ms_since(t0);
    brd_grid_debug_walk_stats(&g1);
    printf("mega block delete: %.3f ms\n", ms_del);
    TIMING_ASSERT(ms_del < 100.0);
    ASSERT_EQ((uint64_t)g0.line_cells_clusters,
              (uint64_t)g1.line_cells_clusters);
    ASSERT_EQ((int64_t)(len - 10), (int64_t)brd_doc_line_len(g_doc, 0));
}

/* Caret/mouse/range-edit cost on the 2.35-MB single-line sample_minified.js
 * under wrap, measured near the end of the line: the diagnostic for the
 * long-line freeze (byte->cell landmark walks and full-line measures).
 * Prints QPC numbers plus core walk-counter deltas; the range-edit
 * phases assert that no full-linecells pass runs. */
UTEST(Edit, MegaWrapCaretCost)
{
    ASSERT_TRUE(env_ensure());
    size_t len = 0;
    uint8_t *raw = asset_open_or_skip("sample_minified.js", &len);
    if (!raw) {
        printf("sample_minified.js not found (missing checked-in asset)\n");
        return;
    }

    doc_free();
    g_pool = flo_pool_create(64, test_vmem_ops());
    g_file = brd_file_from_mem(raw, (uint32_t)len);
    g_doc  = brd_doc_from_file(g_file, g_pool);
    ASSERT_TRUE(g_doc != NULL);
    win_edit_set_doc(g_edit, g_doc);
    if (g_edit2) win_edit_set_doc(g_edit2, g_doc);
    win_edit_set_wrap(g_edit, false);

    BrdGridWalkStats g0;
    BrdWrapWalkStats w0;
    brd_grid_debug_walk_stats(&g0);
    brd_wrap_debug_walk_stats(&w0);

    double t0 = qpc_now();
    win_edit_set_wrap(g_edit, true);
    printf("sample_minified wrap toggle: %.1f ms\n", qpc_ms_since(t0));
    print_walk_delta("toggle", &g0, &w0);

    uint32_t w = 0;
    uint64_t rows = 0;
    win_edit_debug_wrap(g_edit, &w, &rows, NULL);
    printf("sample_minified wrap: width %u cells, %llu visual rows\n",
           w, (unsigned long long)rows);

    uint32_t line_len = brd_doc_line_len(g_doc, 0);
    int end_col = line_len > 1000 ? (int)line_len - 1000 : 0;

    brd_grid_debug_walk_stats(&g0);
    brd_wrap_debug_walk_stats(&w0);
    t0 = qpc_now();
    win_edit_debug_set_selection(g_edit, 0, end_col, 0, end_col);
    printf("sample_minified wrap: placement at byte %d: %.1f ms\n",
           end_col, qpc_ms_since(t0));
    print_walk_delta("place", &g0, &w0);

    exec(BRED4CMD_LINE_START, false);

    static const struct { WinEditCmd cmd; const char *name; } moves[] = {
        { BRED4CMD_LINE_UP,    "up" },
        { BRED4CMD_LINE_DOWN,  "down" },
        { BRED4CMD_CHAR_LEFT,  "left" },
        { BRED4CMD_CHAR_RIGHT, "right" },
        { BRED4CMD_LINE_START, "home" },
        { BRED4CMD_LINE_END,   "end" },
    };
    for (size_t i = 0; i < sizeof(moves) / sizeof(moves[0]); i++) {
        brd_grid_debug_walk_stats(&g0);
        brd_wrap_debug_walk_stats(&w0);
        double ms = arrow_bench_ms(20, moves[i].cmd);
        printf("sample_minified wrap arrows %-5s %.3f ms/key\n", moves[i].name, ms);
        print_walk_delta(moves[i].name, &g0, &w0);
    }

    int64_t caret_vrow = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &caret_vrow);
    printf("sample_minified wrap: caret visual row %lld\n", (long long)caret_vrow);

    brd_grid_debug_walk_stats(&g0);
    brd_wrap_debug_walk_stats(&w0);
    double worst = 0.0;
    for (int k = 0; k < 8; k++) {
        t0 = qpc_now();
        click_at_cell(2 + k, 30.0f);
        double ms = qpc_ms_since(t0);
        if (ms > worst) worst = ms;
        printf("sample_minified wrap click viewport row %d: %.3f ms\n", 2 + k, ms);
    }
    printf("sample_minified wrap clicks worst %.3f ms\n", worst);
    print_walk_delta("click", &g0, &w0);

    /* past the row's right edge: the caret lands at the visual row end
     * with END affinity — the state that made every repaint walk the
     * whole line */
    brd_grid_debug_walk_stats(&g0);
    brd_wrap_debug_walk_stats(&w0);
    worst = 0.0;
    for (int k = 0; k < 4; k++) {
        t0 = qpc_now();
        click_at_cell(4 + k, (float)w);
        double ms = qpc_ms_since(t0);
        if (ms > worst) worst = ms;
        printf("sample_minified wrap click row-end %d: %.3f ms\n", 4 + k, ms);
    }
    printf("sample_minified wrap row-end clicks worst %.3f ms\n", worst);
    print_walk_delta("row-end click", &g0, &w0);

    /* typing at the end of the line: the doc core must not resolve the
     * edit cell for tab-free text (was ~213 ms for the first char) */
    brd_grid_debug_walk_stats(&g0);
    brd_wrap_debug_walk_stats(&w0);
    t0 = qpc_now();
    for (int k = 0; k < 5; k++)
        send_char(L'a');
    printf("sample_minified wrap typing 5 chars: %.3f ms total\n", qpc_ms_since(t0));
    print_walk_delta("typing", &g0, &w0);

    /* selection delete inside one row: the range note carries the real
     * byte lengths, so the breaks realign in place — no full-line
     * re-measure and no linecells walk on the mega line. */
    BrdGridWalkStats g1;
    brd_grid_debug_walk_stats(&g0);
    brd_wrap_debug_walk_stats(&w0);
    uint32_t dlen = brd_doc_line_len(g_doc, 0);
    win_edit_debug_set_selection(g_edit, 0, (int)dlen - 900,
                                 0, (int)dlen - 400);
    t0 = qpc_now();
    exec(BRED4CMD_DELETE_FWD, false);
    double sel_del_ms = qpc_ms_since(t0);
    printf("sample_minified wrap selection delete: %.3f ms\n", sel_del_ms);
    print_walk_delta("sel-delete", &g0, &w0);
    brd_grid_debug_walk_stats(&g1);
    ASSERT_EQ(g0.line_cells_clusters, g1.line_cells_clusters);
    TIMING_ASSERT(sel_del_ms < 100.0);

    /* paste over a selection: both the delete and the insert notes
     * realign precisely */
    char *clip = runs_of_a(200);
    ASSERT_TRUE(clip != NULL);
    fake_clip_utf8(clip);
    free(clip);
    dlen = brd_doc_line_len(g_doc, 0);
    win_edit_debug_set_selection(g_edit, 0, (int)dlen - 1200,
                                 0, (int)dlen - 900);
    brd_grid_debug_walk_stats(&g0);
    brd_wrap_debug_walk_stats(&w0);
    t0 = qpc_now();
    exec(BRED4CMD_PASTE, false);
    double paste_ms = qpc_ms_since(t0);
    printf("sample_minified wrap paste over selection: %.3f ms\n", paste_ms);
    print_walk_delta("paste", &g0, &w0);
    brd_grid_debug_walk_stats(&g1);
    ASSERT_EQ(g0.line_cells_clusters, g1.line_cells_clusters);
    TIMING_ASSERT(paste_ms < 100.0);

    /* undo of the paste: the lengths accumulated over the group's blob
     * steps drive the same precise realignment */
    brd_grid_debug_walk_stats(&g0);
    brd_wrap_debug_walk_stats(&w0);
    t0 = qpc_now();
    exec(BRED4CMD_UNDO, false);
    double undo_ms = qpc_ms_since(t0);
    printf("sample_minified wrap undo: %.3f ms\n", undo_ms);
    print_walk_delta("undo", &g0, &w0);
    brd_grid_debug_walk_stats(&g1);
    ASSERT_EQ(g0.line_cells_clusters, g1.line_cells_clusters);
    TIMING_ASSERT(undo_ms < 100.0);

    /* Tab insert and its undo at the line end: cells_after_edit needs
     * the absolute edit cell when the edited span is a tab byte, so the
     * undo path must seed a grid checkpoint instead of resolving from
     * byte 0 on the mega line. */
    dlen = brd_doc_line_len(g_doc, 0);
    win_edit_debug_set_selection(g_edit, 0, (int)dlen - 600,
                                 0, (int)dlen - 600);
    brd_grid_debug_walk_stats(&g0);
    brd_wrap_debug_walk_stats(&w0);
    t0 = qpc_now();
    send_char(L'\t');
    double tab_ms = qpc_ms_since(t0);
    printf("sample_minified wrap tab insert: %.3f ms\n", tab_ms);
    print_walk_delta("tab", &g0, &w0);

    brd_grid_debug_walk_stats(&g0);
    brd_wrap_debug_walk_stats(&w0);
    t0 = qpc_now();
    exec(BRED4CMD_UNDO, false);
    double tab_undo_ms = qpc_ms_since(t0);
    printf("sample_minified wrap tab undo: %.3f ms\n", tab_undo_ms);
    print_walk_delta("tab-undo", &g0, &w0);
    brd_grid_debug_walk_stats(&g1);
    ASSERT_EQ(g0.cell_of_col_clusters, g1.cell_of_col_clusters);
    TIMING_ASSERT(tab_undo_ms < 100.0);

    win_edit_set_wrap(g_edit, false);
}

/* Arrow steps across a wrap point: the break is one arrow position (the
 * end of the upper row), so Right from it crosses into the next row and
 * Left comes back to it — never one cluster past it. The step used to
 * resolve the row above (its own end) where the byte cannot advance, so
 * the caret looked stuck one way and skipped a cluster the other. */
UTEST(Edit, WrapRightArrowFromContinuationRowStart)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 8);

    char *line = runs_of_a((size_t)w * 3u + 5u);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    win_edit_set_wrap(g_edit, true);

    int64_t vrow = -1;
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    exec(BRED4CMD_LINE_END, false);              /* row 0's end = a break */
    ASSERT_EQ((int)w, cur_view().caret_col);
    win_edit_debug_wrap(g_edit, NULL, NULL, &vrow);
    ASSERT_EQ(0, vrow);

    exec(BRED4CMD_CHAR_RIGHT, false);            /* crosses into row 1 */
    ASSERT_EQ((int)w, cur_view().caret_col);
    win_edit_debug_wrap(g_edit, NULL, NULL, &vrow);
    ASSERT_EQ(1, vrow);

    exec(BRED4CMD_CHAR_RIGHT, false);            /* the reported no-move */
    ASSERT_EQ((int)(w + 1u), cur_view().caret_col);
    win_edit_debug_wrap(g_edit, NULL, NULL, &vrow);
    ASSERT_EQ(1, vrow);

    exec(BRED4CMD_CHAR_LEFT, false);             /* back to the break */
    ASSERT_EQ((int)w, cur_view().caret_col);
    win_edit_debug_wrap(g_edit, NULL, NULL, &vrow);
    ASSERT_EQ(1, vrow);                          /* arrived from the right */

    exec(BRED4CMD_CHAR_LEFT, false);             /* cross to row 0's end */
    ASSERT_EQ((int)w, cur_view().caret_col);
    win_edit_debug_wrap(g_edit, NULL, NULL, &vrow);
    ASSERT_EQ(0, vrow);

    exec(BRED4CMD_CHAR_LEFT, false);             /* last cluster of row 0 */
    ASSERT_EQ((int)(w - 1u), cur_view().caret_col);
    win_edit_debug_wrap(g_edit, NULL, NULL, &vrow);
    ASSERT_EQ(0, vrow);
}

/* Delete at a visual row end removes the whole next cluster (the byte
 * after the break), never one byte of a multi-byte cluster. */
UTEST(Edit, WrapDeleteAtRowEndRemovesWholeCluster)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    wrap_off_all();
    win_edit_set_wrap(g_edit, true);

    uint32_t w = 0;
    win_edit_debug_wrap(g_edit, &w, NULL, NULL);
    ASSERT_TRUE(w > 4);

    char *line = (char *)malloc((size_t)w + 5);
    ASSERT_TRUE(line != NULL);
    memset(line, 'a', w);
    memcpy(line + w, "\xE4\xBD\xA0" "b", 4);     /* CJK (3 bytes) + 'b' */
    line[w + 4] = 0;
    open_text(line);
    free(line);
    win_edit_set_wrap(g_edit, true);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    exec(BRED4CMD_LINE_END, false);              /* byte w, END affinity */
    ASSERT_EQ((int)w, cur_view().caret_col);
    exec(BRED4CMD_DELETE_FWD, false);
    ASSERT_EQ((int)w, cur_view().caret_col);
    BrdLineBytes lb = brd_doc_line_bytes(g_doc, 0);
    ASSERT_EQ((uint32_t)w + 1u, lb.len);
    ASSERT_EQ('b', lb.ptr[w]);
}

/* ── find / replace (M7) ─────────────────────────────────────────────── */

UTEST(Edit, FindNextPrevCounterAndWrap)
{
    ASSERT_TRUE(env_ensure());
    open_text("foo bar foo\nfoo");
    win_edit_set_find_open(g_edit, false);

    const uint8_t *pat = (const uint8_t *)"foo";
    BrdFindOutcome o;

    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, 0, false, false, false, &o));
    ASSERT_TRUE(o.found);
    ASSERT_EQ(3, o.total);
    ASSERT_EQ(1, o.rank);
    BrdView v = cur_view();
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(0, v.sel_row1);
    ASSERT_EQ(3, v.sel_col1);
    ASSERT_EQ(3, v.caret_col);          /* forward: caret at the far edge */

    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, 0, false, false, false, &o));
    ASSERT_EQ(2, o.rank);
    v = cur_view();
    ASSERT_EQ(8, v.sel_col0);
    ASSERT_EQ(11, v.caret_col);

    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, 0, false, false, false, &o));
    ASSERT_EQ(3, o.rank);
    ASSERT_EQ(1, cur_view().caret_row);
    ASSERT_EQ(3, cur_view().caret_col);

    /* document end without wrap: the current match stays */
    ASSERT_FALSE(win_edit_find(g_edit, pat, 3, 0, false, false, false, &o));
    ASSERT_EQ(3, o.total);
    ASSERT_EQ(0, o.rank);
    ASSERT_TRUE(cur_view().has_selection);

    /* wrap restarts from the top */
    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, 0, false, true, false, &o));
    ASSERT_EQ(1, o.rank);
    ASSERT_EQ(0, cur_view().caret_row);

    /* backward: caret lands on the match start */
    win_edit_debug_set_selection(g_edit, 0, 8, 0, 8);
    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, 0, true, false, false, &o));
    ASSERT_EQ(1, o.rank);
    v = cur_view();
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(3, v.sel_col1);
    ASSERT_EQ(0, v.caret_col);
    {
        BrdView out_view;
        int anchor_row = 0, anchor_col = 0, banchor_row = 0, banchor_cell = 0;
        win_edit_debug_selection(g_edit, &out_view, &anchor_row, &anchor_col,
                                 &banchor_row, &banchor_cell);
        ASSERT_EQ(3, anchor_col);
    }
}

UTEST(Edit, FindRestartReevaluatesSameMatch)
{
    ASSERT_TRUE(env_ensure());
    open_text("foo foo");
    const uint8_t *pat = (const uint8_t *)"foo";
    BrdFindOutcome o;
    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, 0, false, false, false, &o));
    ASSERT_EQ(1, o.rank);
    BrdView v = cur_view();
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(3, v.sel_col1);

    /* restart re-evaluates the current match instead of advancing */
    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, 0, false, false, true, &o));
    ASSERT_EQ(1, o.rank);
    v = cur_view();
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(3, v.sel_col1);

    /* without restart the same call advances past it */
    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, 0, false, false, false, &o));
    ASSERT_EQ(2, o.rank);
    ASSERT_EQ(4, cur_view().sel_col0);
}

UTEST(Edit, FindInSelectionBoundaries)
{
    ASSERT_TRUE(env_ensure());
    open_text("foo foo foo");
    const uint8_t *pat = (const uint8_t *)"foo";
    BrdFindOutcome o;
    BrdFindRange r = { true, 0, 4, 0, 7 };
    win_edit_set_find_range(g_edit, &r);

    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, 0, false, false, false, &o));
    ASSERT_EQ(1, o.rank);
    ASSERT_EQ(1, o.total);
    BrdView v = cur_view();
    ASSERT_EQ(4, v.sel_col0);
    ASSERT_EQ(7, v.sel_col1);

    /* nothing else inside the range; wrap restarts at the range start */
    ASSERT_FALSE(win_edit_find(g_edit, pat, 3, 0, false, false, false, &o));
    ASSERT_EQ(1, o.total);
    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, 0, false, true, false, &o));
    ASSERT_EQ(4, cur_view().sel_col0);

    /* a match starting before the range is excluded */
    BrdFindRange tight = { true, 0, 5, 0, 7 };
    win_edit_set_find_range(g_edit, &tight);
    ASSERT_FALSE(win_edit_find(g_edit, pat, 3, 0, false, false, true, &o));
    ASSERT_EQ(0, o.total);

    win_edit_set_find_range(g_edit, NULL);
    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, 0, false, false, true, &o));
    ASSERT_EQ(3, o.total);
}

UTEST(Edit, ReplaceAllInSelectionOnly)
{
    ASSERT_TRUE(env_ensure());
    open_text("foo foo foo");
    BrdFindRange r = { true, 0, 4, 0, 8 };
    win_edit_set_find_range(g_edit, &r);

    int32_t replaced = 0;
    ASSERT_TRUE(win_edit_replace_all(g_edit, (const uint8_t *)"foo", 3, 0,
                                      (const uint8_t *)"X", 1, &replaced));
    ASSERT_EQ(1, replaced);
    ASSERT_TRUE(line_is(0, "foo X foo"));
    win_edit_set_find_range(g_edit, NULL);
}

UTEST(Edit, FindCaseAndWholeWord)
{
    ASSERT_TRUE(env_ensure());
    open_text("Foo foo FOOBAR foo-bar");
    const uint8_t *pat = (const uint8_t *)"foo";
    BrdFindOutcome o;

    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, 0, false, false, false, &o));
    ASSERT_EQ(4, o.total);

    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, BRD_FIND_MATCH_CASE, false,
                              false, false, &o));
    ASSERT_EQ(2, o.total);

    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, BRD_FIND_WHOLE_WORD, false,
                              false, false, &o));
    ASSERT_EQ(3, o.total);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    ASSERT_TRUE(win_edit_find(g_edit, pat, 3,
                              BRD_FIND_WHOLE_WORD | BRD_FIND_MATCH_CASE,
                              false, false, false, &o));
    ASSERT_EQ(2, o.total);

    int32_t count = -1;
    ASSERT_TRUE(win_edit_find_count(g_edit, pat, 3, 0, &count));
    ASSERT_EQ(4, count);
}

UTEST(Edit, FindStateSurvivesToolbarButNotEdits)
{
    ASSERT_TRUE(env_ensure());
    open_text("foo foo");
    const uint8_t *pat = (const uint8_t *)"foo";
    BrdFindOutcome o;

    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, 0, false, false, false, &o));
    ASSERT_TRUE(win_edit_find_state(g_edit, &o));
    ASSERT_EQ(2, o.total);
    ASSERT_EQ(1, o.rank);

    exec(BRED4CMD_CHAR_RIGHT, false);      /* caret move: still fresh */
    ASSERT_TRUE(win_edit_find_state(g_edit, &o));

    send_char('x');                        /* any edit invalidates */
    ASSERT_FALSE(win_edit_find_state(g_edit, &o));
    ASSERT_EQ(0, o.total);
}

UTEST(Edit, ReplaceOneUndoAndAdvance)
{
    ASSERT_TRUE(env_ensure());
    open_text("foo foo");
    const uint8_t *pat = (const uint8_t *)"foo";
    BrdFindOutcome o;

    ASSERT_TRUE(win_edit_find(g_edit, pat, 3, 0, false, false, false, &o));
    ASSERT_TRUE(win_edit_replace_one(g_edit, pat, 3, 0,
                                     (const uint8_t *)"X", 1, false, &o));
    ASSERT_TRUE(line_is(0, "X foo"));
    ASSERT_TRUE(o.found);
    ASSERT_EQ(1, o.total);
    ASSERT_EQ(1, o.rank);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "foo foo"));
    /* undo restores the pre-replace match selection */
    ASSERT_TRUE(cur_view().has_selection);
    ASSERT_EQ(0, cur_view().sel_col0);
    ASSERT_EQ(3, cur_view().sel_col1);

    exec(BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, "X foo"));
}

UTEST(Edit, ReplaceAllSeriesAndSiblingSync)
{
    ASSERT_TRUE(env_ensure2());
    open_text("foo bar foo\nfoo");
    win_edit_debug_set_selection(g_edit2, 0, 11, 0, 11);

    int32_t replaced = 0;
    ASSERT_TRUE(win_edit_replace_all(g_edit, (const uint8_t *)"foo", 3, 0,
                                      (const uint8_t *)"LONG", 4,
                                      &replaced));
    ASSERT_EQ(3, replaced);
    ASSERT_TRUE(line_is(0, "LONG bar LONG"));
    ASSERT_TRUE(line_is(1, "LONG"));
    ASSERT_FALSE(cur_view().has_selection);

    /* the sibling caret maps through the series notification: two
     * earlier spans on its row, +1 byte each */
    BrdView sib = cur_view_p(g_edit2);
    ASSERT_EQ(0, sib.caret_row);
    ASSERT_EQ(13, sib.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "foo bar foo"));
    ASSERT_TRUE(line_is(1, "foo"));
    sib = cur_view_p(g_edit2);
    ASSERT_EQ(11, sib.caret_col);
}

UTEST(Edit, FindInWrapMode)
{
    ASSERT_TRUE(env_ensure());
    open_text("aaaaaaaaaa bbbbbbbbbb cccccccccc dddddddddd "
              "eeeeeeeeee ffffffffff gggggggggg hhhhhhhhhh "
              "iiiiiiiiii jjjjjjjjjj kkkkkkkkkk llllllllll "
              "mmmmmmmmmm nnnnnnnnnn oooooooooo pppppppppp needle");
    win_edit_set_wrap(g_edit, true);

    BrdFindOutcome o;
    ASSERT_TRUE(win_edit_find(g_edit, (const uint8_t *)"needle", 6, 0,
                              false, false, false, &o));
    ASSERT_TRUE(o.found);
    ASSERT_EQ(1, o.total);
    ASSERT_EQ(0, cur_view().caret_row);
    ASSERT_EQ((int)strlen("aaaaaaaaaa bbbbbbbbbb cccccccccc dddddddddd "
                          "eeeeeeeeee ffffffffff gggggggggg hhhhhhhhhh "
                          "iiiiiiiiii jjjjjjjjjj kkkkkkkkkk llllllllll "
                          "mmmmmmmmmm nnnnnnnnnn oooooooooo pppppppppp "
                          "needle"), cur_view().caret_col);

    win_edit_set_wrap(g_edit, false);
}

UTEST(Edit, FindRevealsShortMatchLeftOfView)
{
    ASSERT_TRUE(env_ensure());
    static char text[900];
    memset(text, 'x', sizeof text - 1);
    text[sizeof text - 1] = 0;
    memcpy(text + 400, "needle", 6);
    memcpy(text + 660, "targetword", 10);
    open_text(text);

    BrdFindOutcome o;
    ASSERT_TRUE(win_edit_find(g_edit, (const uint8_t *)"targetword", 10,
                              BRD_FIND_MATCH_CASE, false, false, false, &o));
    ASSERT_TRUE(o.found);
    /* park the caret in the visible right part (no scroll change) */
    win_edit_debug_set_selection(g_edit, 0, 650, 0, 650);

    /* forward search with wrap: the match lies left of h_scroll, and the
     * caret reveal alone would park the caret at the match end with the
     * word still off-screen left */
    ASSERT_TRUE(win_edit_find(g_edit, (const uint8_t *)"needle", 6,
                              BRD_FIND_MATCH_CASE, false, true, false, &o));
    int V = 0, R = 0;
    win_edit_debug_metrics(g_edit, &V, &R);
    ASSERT_TRUE(V > 20);
    BrdView v = cur_view();
    ASSERT_TRUE(v.h_scroll <= 400);
    ASSERT_TRUE(406 <= v.h_scroll + V - 2);
    ASSERT_EQ(406, v.caret_col);
}

UTEST(Edit, FindRevealsShortMatchRightOfView)
{
    ASSERT_TRUE(env_ensure());
    static char text[900];
    memset(text, 'x', sizeof text - 1);
    text[sizeof text - 1] = 0;
    memcpy(text + 700, "needle", 6);
    open_text(text);

    /* caret right of the view, view scrolled back to the start */
    win_edit_debug_set_selection(g_edit, 0, 750, 0, 750);
    for (int i = 0; i < 800; i++)
        exec(BRED4CMD_SCROLL_CHAR_LEFT, false);
    ASSERT_EQ(0, cur_view().h_scroll);

    BrdFindOutcome o;
    ASSERT_TRUE(win_edit_find(g_edit, (const uint8_t *)"needle", 6,
                              BRD_FIND_MATCH_CASE, true, false, false, &o));
    int V = 0, R = 0;
    win_edit_debug_metrics(g_edit, &V, &R);
    BrdView v = cur_view();
    ASSERT_EQ(700, v.caret_col);       /* backward: caret at the start */
    ASSERT_TRUE(v.h_scroll <= 700);
    ASSERT_TRUE(706 <= v.h_scroll + V - 2);
}

UTEST(Edit, FindRevealsLongMatchPeekLeftOfCaret)
{
    ASSERT_TRUE(env_ensure());
    static char text[1000];
    memset(text, 'x', 900);
    text[900] = 0;
    memset(text, 'y', 300);            /* the long match 0..300 */
    memcpy(text + 660, "targetword", 10);
    open_text(text);

    BrdFindOutcome o;
    ASSERT_TRUE(win_edit_find(g_edit, (const uint8_t *)"targetword", 10,
                              BRD_FIND_MATCH_CASE, false, false, false, &o));
    ASSERT_TRUE(o.found);
    win_edit_debug_set_selection(g_edit, 0, 650, 0, 650);

    static char pat[301];
    memset(pat, 'y', 300);
    pat[300] = 0;
    ASSERT_TRUE(win_edit_find(g_edit, (const uint8_t *)pat, 300,
                              BRD_FIND_MATCH_CASE, false, true, false, &o));
    int V = 0, R = 0;
    win_edit_debug_metrics(g_edit, &V, &R);
    BrdView v = cur_view();
    ASSERT_EQ(300, v.caret_col);       /* forward: caret at the end */
    ASSERT_TRUE(v.h_scroll + 8 <= 300);
    ASSERT_TRUE(300 <= v.h_scroll + V - 2);
}

UTEST(Edit, FindRevealsLongMatchPeekRightOfCaret)
{
    ASSERT_TRUE(env_ensure());
    static char text[1300];
    memset(text, 'x', 1200);
    text[1200] = 0;
    memset(text + 700, 'y', 300);      /* 700..1000 */
    open_text(text);

    win_edit_debug_set_selection(g_edit, 0, 1100, 0, 1100);
    for (int i = 0; i < 1200; i++)
        exec(BRED4CMD_SCROLL_CHAR_LEFT, false);
    ASSERT_EQ(0, cur_view().h_scroll);

    static char pat[301];
    memset(pat, 'y', 300);
    pat[300] = 0;
    BrdFindOutcome o;
    ASSERT_TRUE(win_edit_find(g_edit, (const uint8_t *)pat, 300,
                              BRD_FIND_MATCH_CASE, true, false, false, &o));
    int V = 0, R = 0;
    win_edit_debug_metrics(g_edit, &V, &R);
    BrdView v = cur_view();
    ASSERT_EQ(700, v.caret_col);       /* backward: caret at the start */
    ASSERT_TRUE(v.h_scroll <= 700);
    ASSERT_TRUE(708 <= v.h_scroll + V - 2);
}

UTEST(Edit, FindDoesNotScrollShortLine)
{
    ASSERT_TRUE(env_ensure());
    open_text("foo bar foo");
    BrdFindOutcome o;
    ASSERT_TRUE(win_edit_find(g_edit, (const uint8_t *)"foo", 3, 0,
                              false, false, false, &o));
    ASSERT_EQ(0, cur_view().h_scroll);
    ASSERT_TRUE(win_edit_find(g_edit, (const uint8_t *)"foo", 3, 0,
                              false, false, false, &o));
    ASSERT_EQ(0, cur_view().h_scroll);
}

UTEST(Edit, MatchRectCoversRevealedMatch)
{
    ASSERT_TRUE(env_ensure());
    win_edit_set_wrap(g_edit, false);
    static char text[900];
    memset(text, 'x', sizeof text - 1);
    text[sizeof text - 1] = 0;
    memcpy(text + 400, "needle", 6);
    open_text(text);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    BrdFindOutcome o;
    ASSERT_TRUE(win_edit_find(g_edit, (const uint8_t *)"needle", 6, 0,
                              false, false, false, &o));

    RECT mr, cr;
    ASSERT_TRUE(win_edit_match_rect(g_edit, &mr));
    GetClientRect(g_edit, &cr);
    ASSERT_TRUE(mr.left >= 0 && mr.right <= cr.right);
    ASSERT_TRUE(mr.top >= 0 && mr.bottom <= cr.bottom);

    float cw = 0.0f, lh = 0.0f, pl = 0.0f, pt = 0.0f, pr = 0.0f;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    ASSERT_EQ(6, (int)((float)(mr.right - mr.left) / cw + 0.5f));
    ASSERT_TRUE((float)(mr.bottom - mr.top) >= lh);
}

UTEST(Edit, MatchRectUnderWrap)
{
    ASSERT_TRUE(env_ensure());
    static char text[600];
    memset(text, 'a', sizeof text - 1);
    text[sizeof text - 1] = 0;
    memcpy(text + 400, "needle", 6);
    open_text(text);
    win_edit_set_wrap(g_edit, true);
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);

    BrdFindOutcome o;
    ASSERT_TRUE(win_edit_find(g_edit, (const uint8_t *)"needle", 6, 0,
                              false, false, false, &o));
    ASSERT_TRUE(cur_view().wrap);

    RECT mr, cr;
    ASSERT_TRUE(win_edit_match_rect(g_edit, &mr));
    GetClientRect(g_edit, &cr);
    ASSERT_TRUE(mr.left >= 0 && mr.right <= cr.right);
    ASSERT_TRUE(mr.top >= 0 && mr.bottom <= cr.bottom);

    win_edit_set_wrap(g_edit, false);
}

UTEST(Edit, FindDoesNotBlinkUnfocusedPane)
{
    ASSERT_TRUE(env_ensure());
    open_text("foo foo");
    /* simulate the real focus loss when the find widget's popup takes it */
    SendMessageW(g_edit, WM_KILLFOCUS, 0, 0);
    ASSERT_FALSE(cur_view().caret_visible);

    /* the find runs in the pane while the widget owns the focus: the
     * caret must stay hidden (no second focus) */
    BrdFindOutcome o;
    ASSERT_TRUE(win_edit_find(g_edit, (const uint8_t *)"foo", 3, 0,
                              false, false, false, &o));
    ASSERT_FALSE(cur_view().caret_visible);
}

UTEST(Edit, ReloadSourceAnchorRoundTrip)
{
    ASSERT_TRUE(env_ensure());
    static const char text[] = "abcdefghijklmnopqrstuvwxyz012345";

    open_text_forced(text, BRD_ENC_UTF8);
    win_edit_debug_set_selection(g_edit, 0, 7, 0, 7);
    BrdView snap = cur_view();

    BrdSaveOpts u8 = { BRD_ENC_UTF8, BRD_EOL_NONE, false };
    WinEditReloadAnchor a;
    ASSERT_TRUE(win_edit_capture_reload_anchor(g_edit, &u8, &a));
    ASSERT_TRUE((a.view.flags & BRD_VIEW_HAS_SOURCE) != 0);
    ASSERT_EQ(7u, a.view.src_off);
    ASSERT_EQ(0u, a.view.src_line_off);
    ASSERT_FALSE(a.view.src_at_eol != 0);

    open_text_forced(text, BRD_ENC_UTF16_LE);
    win_edit_restore_reload_anchor(g_edit, &snap, &a);
    ASSERT_EQ(0, cur_view().caret_row);
    ASSERT_EQ(9, cur_view().caret_col);         /* CJK units: 3 bytes each */

    BrdSaveOpts u16 = { BRD_ENC_UTF16_LE, BRD_EOL_NONE, false };
    WinEditReloadAnchor b;
    ASSERT_TRUE(win_edit_capture_reload_anchor(g_edit, &u16, &b));
    ASSERT_TRUE((b.view.flags & BRD_VIEW_HAS_SOURCE) != 0);
    ASSERT_EQ(7u, b.view.src_off);                   /* sticky keeps the raw byte */

    snap = cur_view();
    open_text_forced(text, BRD_ENC_UTF8);
    win_edit_restore_reload_anchor(g_edit, &snap, &b);
    ASSERT_EQ(0, cur_view().caret_row);
    ASSERT_EQ(7, cur_view().caret_col);
}

UTEST(Edit, ReloadSourceAnchorEol)
{
    ASSERT_TRUE(env_ensure());
    static const char text[] = "abcdefghijklmnopqrstuvwxyz012345";

    open_text_forced(text, BRD_ENC_UTF8);
    win_edit_debug_set_selection(g_edit, 0, 32, 0, 32);
    BrdView snap = cur_view();

    BrdSaveOpts u8 = { BRD_ENC_UTF8, BRD_EOL_NONE, false };
    WinEditReloadAnchor a;
    ASSERT_TRUE(win_edit_capture_reload_anchor(g_edit, &u8, &a));
    ASSERT_TRUE((a.view.flags & BRD_VIEW_HAS_SOURCE) != 0);
    ASSERT_TRUE(a.view.src_at_eol != 0);
    ASSERT_EQ(32u, a.view.src_off);
    ASSERT_EQ(0u, a.view.src_line_off);

    open_text_forced(text, BRD_ENC_UTF16_LE);
    win_edit_restore_reload_anchor(g_edit, &snap, &a);
    ASSERT_EQ(0, cur_view().caret_row);
    ASSERT_EQ(48, cur_view().caret_col);        /* 16 units x 3 bytes */

    BrdSaveOpts u16 = { BRD_ENC_UTF16_LE, BRD_EOL_NONE, false };
    WinEditReloadAnchor b;
    ASSERT_TRUE(win_edit_capture_reload_anchor(g_edit, &u16, &b));
    ASSERT_TRUE(b.view.src_at_eol != 0);

    snap = cur_view();
    open_text_forced(text, BRD_ENC_UTF8);
    win_edit_restore_reload_anchor(g_edit, &snap, &b);
    ASSERT_EQ(0, cur_view().caret_row);
    ASSERT_EQ(32, cur_view().caret_col);
}

UTEST(Edit, ReloadSourceAnchorEolEmptyLine)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\n");
    win_edit_debug_set_selection(g_edit, 1, 0, 1, 0);

    BrdSaveOpts u8 = { BRD_ENC_UTF8, BRD_EOL_NONE, false };
    WinEditReloadAnchor a;
    ASSERT_TRUE(win_edit_capture_reload_anchor(g_edit, &u8, &a));
    ASSERT_TRUE((a.view.flags & BRD_VIEW_HAS_SOURCE) != 0);
    ASSERT_TRUE(a.view.src_at_eol != 0);
    ASSERT_EQ(2u, a.view.src_off);                   /* body end */
    ASSERT_EQ(2u, a.view.src_line_off);

    BrdView snap = cur_view();
    open_text("a\n");
    win_edit_restore_reload_anchor(g_edit, &snap, &a);
    ASSERT_EQ(1, cur_view().caret_row);         /* the empty trailing line */
    ASSERT_EQ(0, cur_view().caret_col);
}

UTEST(Edit, ReloadSourceAnchorWrapBreakAffinity)
{
    ASSERT_TRUE(env_ensure());
    char *line = runs_of_a(3000);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    win_edit_set_wrap(g_edit, true);

    uint32_t w = 0;
    uint64_t total = 0;
    win_edit_debug_wrap(g_edit, &w, &total, NULL);
    ASSERT_TRUE(w > 8);
    ASSERT_TRUE(total > 2);

    BrdView v0 = cur_view();
    ASSERT_TRUE(v0.wrap_state != NULL);
    BrdWrapRow wr;
    ASSERT_TRUE(brd_wrap_visual_to_row(v0.wrap_state, g_doc, 1, &wr));
    ASSERT_TRUE(wr.end_byte > wr.start_byte);

    int at = (int)wr.start_byte;
    win_edit_debug_set_selection(g_edit, wr.line, at, wr.line, at);
    win_edit_debug_set_affinity(g_edit, true);  /* the upper row's end */
    int64_t before = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &before);
    ASSERT_EQ(0, before);

    BrdView snap = cur_view();
    BrdSaveOpts u8 = { BRD_ENC_UTF8, BRD_EOL_NONE, false };
    WinEditReloadAnchor a;
    ASSERT_TRUE(win_edit_capture_reload_anchor(g_edit, &u8, &a));
    ASSERT_TRUE((a.view.flags & BRD_VIEW_HAS_SOURCE) != 0);
    ASSERT_EQ((size_t)at, a.view.src_off);
    ASSERT_EQ(1, a.view.caret_affinity);

    line = runs_of_a(3000);
    ASSERT_TRUE(line != NULL);
    open_text(line);
    free(line);
    win_edit_set_wrap(g_edit, true);
    win_edit_restore_reload_anchor(g_edit, &snap, &a);

    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_affinity);
    int64_t after = -1;
    win_edit_debug_wrap(g_edit, NULL, NULL, &after);
    ASSERT_EQ(0, after);
}

UTEST(Edit, ReloadSourceAnchorClampsPastEnd)
{
    ASSERT_TRUE(env_ensure());
    static const char text[] = "abcdefghijklmnopqrstuvwxyz012345";
    open_text_forced(text, BRD_ENC_UTF8);
    win_edit_debug_set_selection(g_edit, 0, 30, 0, 30);

    BrdSaveOpts u8 = { BRD_ENC_UTF8, BRD_EOL_NONE, false };
    WinEditReloadAnchor a;
    ASSERT_TRUE(win_edit_capture_reload_anchor(g_edit, &u8, &a));
    ASSERT_TRUE((a.view.flags & BRD_VIEW_HAS_SOURCE) != 0);
    ASSERT_EQ(30u, a.view.src_off);

    BrdView snap = cur_view();
    open_text("0123456789");
    win_edit_restore_reload_anchor(g_edit, &snap, &a);
    ASSERT_EQ(0, cur_view().caret_row);
    ASSERT_EQ(10, cur_view().caret_col);
}

UTEST(Edit, ReloadSourceAnchorFallsBackToCell)
{
    ASSERT_TRUE(env_ensure());
    static const char text[] = "abcdefghijklmnopqrstuvwxyz012345";
    open_text(text);
    win_edit_debug_set_selection(g_edit, 0, 15, 0, 15);

    WinEditReloadAnchor a;
    ASSERT_TRUE(win_edit_capture_reload_anchor(g_edit, NULL, &a));
    ASSERT_FALSE((a.view.flags & BRD_VIEW_HAS_SOURCE) != 0);
    ASSERT_EQ(15, a.view.caret_cell);

    BrdView snap = cur_view();
    open_text("01234567890123456789");
    win_edit_restore_reload_anchor(g_edit, &snap, &a);
    ASSERT_EQ(0, cur_view().caret_row);
    ASSERT_EQ(15, cur_view().caret_col);
}

/* The gutter toggle changes the pane width; a caret scrolled out of view
 * must keep its viewport instead of being revealed. */
UTEST(Edit, LineNumbersToggleKeepsOffscreenCaretParked)
{
    ASSERT_TRUE(env_ensure());
    open_lines(60);
    SendMessageW(g_edit, WM_SETFOCUS, 0, 0);
    click_at_cell(0, 2.0f);
    for (int i = 0; i < 20; i++)
        exec(BRED4CMD_SCROLL_LINE_DOWN, false);
    BrdView before = cur_view();
    ASSERT_EQ(0, before.caret_row);
    ASSERT_TRUE(before.v_scroll > 0);

    win_edit_set_line_numbers(g_edit, false);
    BrdView after = cur_view();
    ASSERT_EQ((int64_t)before.v_scroll, (int64_t)after.v_scroll);
    ASSERT_TRUE(after.caret_row < after.v_scroll);

    win_edit_set_line_numbers(g_edit, true);
    SendMessageW(g_edit, WM_KILLFOCUS, 0, 0);
}

UTEST(Edit, PersistedLineNumbersOffAppliesBeforeDocInstall)
{
    ASSERT_TRUE(env_ensure());
    HWND parent = GetParent(g_edit);
    HWND pane = win_edit_create(parent, GetModuleHandleW(NULL));
    ASSERT_TRUE(pane != NULL);
    win_edit_set_headless(pane, true);
    MoveWindow(pane, 0, 0, 1184, 361, TRUE);
    SendMessageW(pane, WM_SIZE, 0, MAKELPARAM(1184, 361));

    HWND panes[2] = { pane, NULL };
    WinUiState ui = { .line_numbers = false };
    win_ui_apply_all(&ui, panes, false);
    ASSERT_FALSE(win_edit_get_line_numbers(pane));

    const char *text = "alpha\r\nbravo";
    size_t n = strlen(text);
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    ASSERT_TRUE(buf != NULL);
    memcpy(buf, text, n);
    buf[n] = 0;
    buf[n + 1] = 0;
    FloPool *pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdFile *file = brd_file_from_mem(buf, (uint32_t)n);
    ASSERT_TRUE(file != NULL);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    brd_cells_recompute_max(doc);

    win_edit_set_doc(pane, doc);
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(pane, doc, &cw, &lh, &pl, &pt, &pr);
    ASSERT_EQ(1.0f, pl);
    ASSERT_FALSE(win_edit_get_line_numbers(pane));

    DestroyWindow(pane);
    brd_doc_close(doc);
    brd_file_close(file);
    flo_pool_destroy(pool);
}

UTEST(edit, LineNumbersToggleChangesGeometry)
{
    ASSERT_TRUE(env_ensure());
    open_text("alpha\r\nbravo\r\ncharlie");

    float cw0, lh0, pl0, pt0, pr0;
    int cells0 = 0, rows0 = 0;
    win_edit_debug_geometry(g_edit, g_doc, &cw0, &lh0, &pl0, &pt0, &pr0);
    win_edit_debug_metrics(g_edit, &cells0, &rows0);
    ASSERT_TRUE(win_edit_get_line_numbers(g_edit));

    win_edit_set_line_numbers(g_edit, false);
    ASSERT_FALSE(win_edit_get_line_numbers(g_edit));
    float cw1, lh1, pl1, pt1, pr1;
    int cells1 = 0, rows1 = 0;
    win_edit_debug_geometry(g_edit, g_doc, &cw1, &lh1, &pl1, &pt1, &pr1);
    win_edit_debug_metrics(g_edit, &cells1, &rows1);
    ASSERT_EQ(cw0, cw1);
    ASSERT_EQ(lh0, lh1);
    ASSERT_TRUE(pl1 < pl0);
    ASSERT_EQ(1.0f, pl1);
    ASSERT_TRUE(cells1 >= cells0);

    /* preview keeps the gutter off and restores the pane's flag on exit */
    win_edit_set_preview(g_edit, true);
    float cwp, lhp, plp, ptp, prp;
    win_edit_debug_geometry(g_edit, g_doc, &cwp, &lhp, &plp, &ptp, &prp);
    ASSERT_TRUE(plp < pl0);
    win_edit_set_preview(g_edit, false);
    float cwq, lhq, plq, ptq, prq;
    win_edit_debug_geometry(g_edit, g_doc, &cwq, &lhq, &plq, &ptq, &prq);
    ASSERT_EQ(pl1, plq);

    win_edit_set_line_numbers(g_edit, true);
    float cw2, lh2, pl2, pt2, pr2;
    win_edit_debug_geometry(g_edit, g_doc, &cw2, &lh2, &pl2, &pt2, &pr2);
    ASSERT_EQ(pl0, pl2);
    ASSERT_TRUE(win_edit_get_line_numbers(g_edit));
}

static uint8_t *doc_text(uint32_t *out_len)
{
    int last = g_doc->line_count - 1;
    return brd_doc_get_text_range(g_doc, 0, 0, last,
                                  (int)brd_doc_line_len(g_doc, last),
                                  out_len);
}

static void parity_script(bool seams)
{
    if (seams) {
        win_edit_debug_resize(g_edit, 1184, 361);
        win_edit_debug_char(g_edit, L'a', false);
        win_edit_debug_char(g_edit, L'b', false);
        win_edit_debug_char(g_edit, L'\r', false);
        win_edit_debug_char(g_edit, L'c', false);
        win_edit_debug_char(g_edit, L'\t', false);
        win_edit_debug_char(g_edit, L'd', false);
        win_edit_debug_hotkey(g_edit, VK_LEFT, false, false, false);
        win_edit_debug_hotkey(g_edit, VK_BACK, false, false, false);
        win_edit_debug_char(g_edit, L'e', false);
        win_edit_debug_wheel(g_edit, 0, -120);
    } else {
        resize_edit(1184, 361);
        send_char(L'a');
        send_char(L'b');
        send_char(L'\r');
        send_char(L'c');
        send_char(L'\t');
        send_char(L'd');
        SendMessageW(g_edit, WM_KEYDOWN, VK_LEFT, 0);
        SendMessageW(g_edit, WM_KEYDOWN, VK_BACK, 0);
        send_char(L'e');
        send_wheel(0, -120);
    }

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    int x = (int)(pl + 2.5f * cw);
    int y = (int)(pt + 1.5f * lh);
    if (seams) {
        win_edit_debug_click(g_edit, x, y, false, false);
        win_edit_debug_char(g_edit, L'z', false);
        win_edit_debug_resize(g_edit, 900, 400);
    } else {
        SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM((short)x, (short)y));
        SendMessageW(g_edit, WM_LBUTTONUP, 0, MAKELPARAM((short)x, (short)y));
        send_char(L'z');
        resize_edit(900, 400);
    }
}

UTEST(edit, DebugSeamsMatchMessageInput)
{
    ASSERT_TRUE(env_ensure());
    open_text("one\r\ntwo three\r\nfour");
    parity_script(false);
    uint32_t msg_len = 0;
    uint8_t *msg = doc_text(&msg_len);
    BrdView mv = cur_view();

    open_text("one\r\ntwo three\r\nfour");
    parity_script(true);
    uint32_t seam_len = 0;
    uint8_t *seam = doc_text(&seam_len);
    BrdView sv = cur_view();

    ASSERT_EQ(msg_len, seam_len);
    ASSERT_TRUE(msg_len == 0 || memcmp(msg, seam, msg_len) == 0);
    ASSERT_EQ(mv.caret_row, sv.caret_row);
    ASSERT_EQ(mv.caret_col, sv.caret_col);
    ASSERT_EQ(mv.has_selection, sv.has_selection);
    ASSERT_EQ((int)mv.sel_mode, (int)sv.sel_mode);
    ASSERT_EQ(mv.sel_row0, sv.sel_row0);
    ASSERT_EQ(mv.sel_col0, sv.sel_col0);
    ASSERT_EQ(mv.sel_row1, sv.sel_row1);
    ASSERT_EQ(mv.sel_col1, sv.sel_col1);
    ASSERT_EQ(mv.v_scroll, sv.v_scroll);
    ASSERT_EQ(mv.h_scroll, sv.h_scroll);
    free(msg);
    free(seam);
}

UTEST(Statusbar, OwnsAllSixParts)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\r\nb");

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);

    HWND bar = win_statusbar_create(GetParent(g_edit),
                                    GetModuleHandleW(NULL));
    ASSERT_TRUE(bar != NULL);
    ASSERT_TRUE(win_statusbar_layout(bar, 1000, 96) > 0);
    ASSERT_EQ(WIN_STATUS_PARTS, (int)SendMessageW(bar, SB_GETPARTS, 0, 0));

    WinSession s = {0};
    s.doc = g_doc;
    s.file = g_file;
    s.meta.encoding = BRD_ENC_UTF8;
    s.meta.bom = true;
    win_statusbar_set_doc(bar, &s);

    WCHAR buf[64];
    SendMessageW(bar, SB_GETTEXTW, 2, (LPARAM)buf);
    ASSERT_EQ(0, wcscmp(L"UTF-8, BOM", buf));
    SendMessageW(bar, SB_GETTEXTW, 3, (LPARAM)buf);
    ASSERT_EQ(0, wcscmp(L"CRLF", buf));
    SendMessageW(bar, SB_GETTEXTW, 4, (LPARAM)buf);
    ASSERT_EQ(0, wcscmp(L"", buf));
    SendMessageW(bar, SB_GETTEXTW, 5, (LPARAM)buf);
    ASSERT_EQ(0, wcscmp(L"", buf));

    s.meta.has_notified = true;
    s.meta.notified.exists = true;
    win_statusbar_set_doc(bar, &s);
    SendMessageW(bar, SB_GETTEXTW, 5, (LPARAM)buf);
    ASSERT_EQ(0, wcscmp(L"changed on disk", buf));
    s.meta.notified.exists = false;
    win_statusbar_set_doc(bar, &s);
    SendMessageW(bar, SB_GETTEXTW, 5, (LPARAM)buf);
    ASSERT_EQ(0, wcscmp(L"file deleted", buf));
    s.meta.has_notified = false;
    win_statusbar_set_doc(bar, &s);

    win_statusbar_set_caret(bar, g_edit);
    SendMessageW(bar, SB_GETTEXTW, 0, (LPARAM)buf);
    ASSERT_EQ(0, wcscmp(L"Ln 1, Col 1", buf));
    SendMessageW(bar, SB_GETTEXTW, 1, (LPARAM)buf);
    ASSERT_EQ(0, wcscmp(L"U+0061", buf));

    g_doc->escape_count = 2;
    g_file->is_binary = true;
    win_statusbar_set_doc(bar, &s);
    SendMessageW(bar, SB_GETTEXTW, 4, (LPARAM)buf);
    ASSERT_EQ(0, wcscmp(L"\u00D72 bin", buf));
    g_doc->escape_count = 0;
    g_file->is_binary = false;

    DestroyWindow(bar);
}

UTEST(Statusbar, ShowsDiagnosticCount)
{
    ASSERT_TRUE(env_ensure());
    open_text("{\"a\": 1,}\n");
    ASSERT_TRUE(brd_diag_attach(g_doc, BRD_DIAG_JSON, BRD_DIAG_JSON_STRICT));
    for (int i = 0; i < 100 && brd_diag_pending(g_doc); i++)
        brd_diag_scan_step(g_doc, 4096);
    ASSERT_EQ(1u, brd_diag_count(g_doc));

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);
    HWND bar = win_statusbar_create(GetParent(g_edit),
                                    GetModuleHandleW(NULL));
    ASSERT_TRUE(bar != NULL);
    ASSERT_TRUE(win_statusbar_layout(bar, 1000, 96) > 0);
    WinSession s = {0};
    s.doc = g_doc;
    s.file = g_file;
    s.meta.encoding = BRD_ENC_UTF8;
    win_statusbar_set_doc(bar, &s);
    WCHAR buf[64];
    SendMessageW(bar, SB_GETTEXTW, 4, (LPARAM)buf);
    ASSERT_EQ(0, wcscmp(L"1 err", buf));
    DestroyWindow(bar);
}

UTEST(Statusbar, ShowsTruncatedDiagnosticCount)
{
    ASSERT_TRUE(env_ensure());
    open_text("}\n}\n}\n");
    brd_diag_detach(g_doc);
    ASSERT_TRUE(brd_diag_attach_limit(g_doc, BRD_DIAG_JSON,
                                      BRD_DIAG_JSON_STRICT, 2));
    for (int i = 0; i < 100 && brd_diag_pending(g_doc); i++)
        brd_diag_scan_step(g_doc, 4096);
    ASSERT_EQ(2u, brd_diag_count(g_doc));
    ASSERT_TRUE(brd_diag_truncated(g_doc));

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);
    HWND bar = win_statusbar_create(GetParent(g_edit),
                                    GetModuleHandleW(NULL));
    ASSERT_TRUE(bar != NULL);
    ASSERT_TRUE(win_statusbar_layout(bar, 1000, 96) > 0);
    WinSession s = {0};
    s.doc = g_doc;
    s.file = g_file;
    s.meta.encoding = BRD_ENC_UTF8;
    win_statusbar_set_doc(bar, &s);
    WCHAR buf[64];
    SendMessageW(bar, SB_GETTEXTW, 4, (LPARAM)buf);
    ASSERT_EQ(0, wcscmp(L"2+ err", buf));
    DestroyWindow(bar);
}

UTEST(Statusbar, ShowsWarningCount)
{
    ASSERT_TRUE(env_ensure());
    open_text("a,b,c\nx,y\n");
    brd_diag_detach(g_doc);
    ASSERT_TRUE(brd_diag_attach(g_doc, BRD_DIAG_CSV, BRD_DIAG_CSV_COMMA));
    for (int i = 0; i < 100 && brd_diag_pending(g_doc); i++)
        brd_diag_scan_step(g_doc, 4096);
    ASSERT_EQ(1u, brd_diag_count(g_doc));

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);
    HWND bar = win_statusbar_create(GetParent(g_edit),
                                    GetModuleHandleW(NULL));
    ASSERT_TRUE(bar != NULL);
    ASSERT_TRUE(win_statusbar_layout(bar, 1000, 96) > 0);
    WinSession s = {0};
    s.doc = g_doc;
    s.file = g_file;
    s.meta.encoding = BRD_ENC_UTF8;
    win_statusbar_set_doc(bar, &s);
    WCHAR buf[64];
    SendMessageW(bar, SB_GETTEXTW, 4, (LPARAM)buf);
    ASSERT_EQ(0, wcscmp(L"1 warn", buf));
    DestroyWindow(bar);
}

UTEST(Statusbar, ShowsErrorAndWarningCount)
{
    ASSERT_TRUE(env_ensure());
    open_text("<div><legend>x\n");
    brd_diag_detach(g_doc);
    ASSERT_TRUE(brd_diag_attach(g_doc, BRD_DIAG_HTML, 0));
    for (int i = 0; i < 100 && brd_diag_pending(g_doc); i++)
        brd_diag_scan_step(g_doc, 4096);
    uint32_t errors = 0, warnings = 0;
    brd_diag_counts(g_doc, &errors, &warnings);
    ASSERT_EQ(2u, errors);
    ASSERT_EQ(1u, warnings);

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);
    HWND bar = win_statusbar_create(GetParent(g_edit),
                                    GetModuleHandleW(NULL));
    ASSERT_TRUE(bar != NULL);
    ASSERT_TRUE(win_statusbar_layout(bar, 1000, 96) > 0);
    WinSession s = {0};
    s.doc = g_doc;
    s.file = g_file;
    s.meta.encoding = BRD_ENC_UTF8;
    win_statusbar_set_doc(bar, &s);
    WCHAR buf[64];
    SendMessageW(bar, SB_GETTEXTW, 4, (LPARAM)buf);
    ASSERT_EQ(0, wcscmp(L"2 err 1 warn", buf));
    DestroyWindow(bar);
}

UTEST(EditDiag, NextPreviousErrorMovesCaret)
{
    ASSERT_TRUE(env_ensure());
    open_text("}\n1\n}\n");
    ASSERT_TRUE(brd_diag_attach(g_doc, BRD_DIAG_JSON, BRD_DIAG_JSON_STRICT));
    for (int i = 0; i < 100 && brd_diag_pending(g_doc); i++)
        brd_diag_scan_step(g_doc, 4096);
    ASSERT_EQ(2u, brd_diag_count(g_doc));

    exec(BRED4CMD_NEXT_ERROR, false);
    BrdView v = cur_view();
    ASSERT_EQ(2, v.caret_row);
    exec(BRED4CMD_PREV_ERROR, false);
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
}

UTEST(EditDiag, HoverTextOverSpanAndGutter)
{
    ASSERT_TRUE(env_ensure());
    open_text("{\"a\": 1,}\n");
    ASSERT_TRUE(brd_diag_attach(g_doc, BRD_DIAG_JSON, BRD_DIAG_JSON_STRICT));
    for (int i = 0; i < 100 && brd_diag_pending(g_doc); i++)
        brd_diag_scan_step(g_doc, 4096);
    ASSERT_EQ(1u, brd_diag_count(g_doc));

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    WCHAR text[128];
    int x = (int)(pl + 7.0f * cw + 1.0f);
    int y = (int)(pt + lh * 0.5f);

    ASSERT_TRUE(win_edit_debug_hover_text(g_edit, x, y, text,
                                          (int)ARRAYSIZE(text)));
    ASSERT_EQ(0, wcscmp(L"Trailing comma", text));

    ASSERT_TRUE(win_edit_debug_hover_text(g_edit, 1, y, text,
                                          (int)ARRAYSIZE(text)));
    ASSERT_EQ(0, wcscmp(L"Trailing comma", text));

    ASSERT_FALSE(win_edit_debug_hover_text(g_edit, (int)pl, y, text,
                                           (int)ARRAYSIZE(text)));

    win_edit_set_diag_tooltips(g_edit, false);
    ASSERT_FALSE(win_edit_debug_hover_text(g_edit, x, y, text,
                                           (int)ARRAYSIZE(text)));
    win_edit_set_diag_tooltips(g_edit, true);
    ASSERT_TRUE(win_edit_debug_hover_text(g_edit, x, y, text,
                                          (int)ARRAYSIZE(text)));

    brd_diag_detach(g_doc);
    ASSERT_FALSE(win_edit_debug_hover_text(g_edit, x, y, text,
                                           (int)ARRAYSIZE(text)));
}

UTEST(EditDiag, HoverWarningAndErrorPriority)
{
    ASSERT_TRUE(env_ensure());
    open_text("a,b,c\nx,y\n");
    brd_diag_detach(g_doc);
    ASSERT_TRUE(brd_diag_attach(g_doc, BRD_DIAG_CSV, BRD_DIAG_CSV_COMMA));
    for (int i = 0; i < 100 && brd_diag_pending(g_doc); i++)
        brd_diag_scan_step(g_doc, 4096);
    ASSERT_EQ(1u, brd_diag_count(g_doc));

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    WCHAR text[128];
    int x = (int)(pl + 1.0f);
    int y = (int)(pt + lh * 1.5f);
    ASSERT_TRUE(win_edit_debug_hover_text(g_edit, x, y, text,
                                          (int)ARRAYSIZE(text)));
    ASSERT_EQ(0, wcscmp(L"Field count differs from the previous records",
                        text));

    open_text("<div><legend>x\n");
    brd_diag_detach(g_doc);
    ASSERT_TRUE(brd_diag_attach(g_doc, BRD_DIAG_HTML, 0));
    for (int i = 0; i < 100 && brd_diag_pending(g_doc); i++)
        brd_diag_scan_step(g_doc, 4096);
    uint32_t errors = 0, warnings = 0;
    brd_diag_counts(g_doc, &errors, &warnings);
    ASSERT_EQ(2u, errors);
    ASSERT_EQ(1u, warnings);
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    x = (int)(pl + 5.0f * cw + 1.0f);
    y = (int)(pt + lh * 0.5f);
    ASSERT_TRUE(win_edit_debug_hover_text(g_edit, x, y, text,
                                          (int)ARRAYSIZE(text)));
    ASSERT_EQ(0, wcscmp(L"Unclosed tag", text));
    brd_diag_detach(g_doc);
}

UTEST(EditDiag, RefreshArmsScanTimer)
{
    ASSERT_TRUE(env_ensure());
    enum { ROWS = 4000, PER_ROW = 512 };
    char *text = (char *)malloc((size_t)ROWS * (PER_ROW * 2 + 1) + 16);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    text[off++] = '[';
    text[off++] = '\n';
    for (int r = 0; r < ROWS; r++) {
        for (int k = 0; k < PER_ROW; k++) {
            memcpy(text + off, "1,", 2);
            off += 2;
        }
        text[off++] = '\n';
    }
    memcpy(text + off, "1\n]\n", 4);
    off += 4;
    text[off] = 0;
    open_text(text);
    free(text);

    ASSERT_TRUE(brd_diag_attach(g_doc, BRD_DIAG_JSON, BRD_DIAG_JSON_STRICT));
    win_edit_diag_refresh(g_edit);
    ASSERT_TRUE(brd_diag_pending(g_doc));
    ASSERT_TRUE(win_edit_debug_scan_timer(g_edit));

    brd_diag_detach(g_doc);
    win_edit_lex_refresh(g_edit);
}

/* A6.3/A6.4: the pane primes the visible band synchronously on set_doc,
 * then TIMER_SCAN walks the rest; a lex step repaints at most once. */
UTEST(Edit, LexPrimeAndBackgroundScan)
{
    ASSERT_TRUE(env_ensure());
    enum { ROWS = 60000 };
    size_t cap = (size_t)ROWS * 16 + 1;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    for (int i = 0; i < ROWS && off + 16 < cap; i++)
        off += (size_t)snprintf(text + off, cap - off, "k%d=1\n", i);
    text[off] = 0;
    open_text(text);
    free(text);
    ASSERT_TRUE(g_doc->line_count > ROWS);

    ASSERT_TRUE(brd_lex_attach(g_doc, BRD_LANG_INI));
    win_edit_set_doc(g_edit, g_doc);   /* primes the viewport band */

    uint32_t primed = brd_lex_valid_to(g_doc);
    ASSERT_TRUE(primed > 1u);
    ASSERT_TRUE(primed < (uint32_t)g_doc->line_count);

    for (int i = 0; i < 400 && brd_lex_scan_pending(g_doc); i++) {
        unsigned before = 0, after = 0;
        win_edit_debug_lex_stats(g_edit, NULL, &before);
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
        win_edit_debug_lex_stats(g_edit, NULL, &after);
        ASSERT_TRUE(after - before <= 1u);
    }
    ASSERT_FALSE(brd_lex_scan_pending(g_doc));
    ASSERT_EQ((uint32_t)g_doc->line_count, brd_lex_valid_to(g_doc));

    unsigned ticks = 0;
    win_edit_debug_lex_stats(g_edit, &ticks, NULL);
    ASSERT_TRUE(ticks > 0);
}

UTEST(Edit, LexViewportKeptPublishedDuringScan)
{
    ASSERT_TRUE(env_ensure());
    enum { ROWS = 1500 };
    size_t cap = (size_t)ROWS * 16 + 1;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    for (int i = 0; i < ROWS && off + 16 < cap; i++)
        off += (size_t)snprintf(text + off, cap - off, "k%d=1\n", i);
    text[off] = 0;
    open_text(text);
    free(text);
    ASSERT_TRUE(g_doc->line_count > 1024);

    ASSERT_TRUE(brd_lex_attach(g_doc, BRD_LANG_INI));
    win_edit_set_doc(g_edit, g_doc);

    for (int i = 0; i < 400 && brd_lex_scan_pending(g_doc); i++) {
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
        /* The scan head evicts rows from the direct-mapped store; the same
         * tick must put the visible band back, or a paint between ticks
         * would fall back to tier B and recolour the viewport. */
        for (int r = 0; r < 20; r++)
            ASSERT_TRUE(brd_lex_row_spans_ready(g_doc, r));
    }
    ASSERT_FALSE(brd_lex_scan_pending(g_doc));

    SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
    for (int r = 0; r < 20; r++)
        ASSERT_TRUE(brd_lex_row_spans_ready(g_doc, r));
}

UTEST(Edit, LexViewportAfterEditFarBelow)
{
    ASSERT_TRUE(env_ensure());
    enum { ROWS = 1500 };
    size_t cap = (size_t)ROWS * 16 + 1;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    for (int i = 0; i < ROWS && off + 16 < cap; i++)
        off += (size_t)snprintf(text + off, cap - off, "k%d=1\n", i);
    text[off] = 0;
    open_text(text);
    free(text);
    ASSERT_TRUE(brd_lex_attach(g_doc, BRD_LANG_INI));
    win_edit_set_doc(g_edit, g_doc);

    /* Move the viewport away before the scan head reaches the slot-reuse
     * distance, so the top rows are evicted and not pinned. */
    exec(BRED4CMD_DOC_END, false);
    ASSERT_TRUE(cur_view().v_scroll > 1024);
    for (int i = 0; i < 400 && brd_lex_scan_pending(g_doc); i++)
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
    ASSERT_FALSE(brd_lex_scan_pending(g_doc));

    /* Edit far below the (now evicted) top rows, then jump back up. */
    SendMessageW(g_edit, WM_CHAR, L'x', 0);
    win_edit_lex_refresh(g_edit);
    /* Settle the edited row / max-cells pass so the timer disarms. */
    for (int i = 0; i < 100 && win_edit_debug_scan_timer(g_edit); i++)
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
    ASSERT_FALSE(win_edit_debug_scan_timer(g_edit));

    exec(BRED4CMD_DOC_START, false);
    ASSERT_EQ(0, cur_view().v_scroll);
    int missing = 0;
    for (int r = 0; r < 20; r++)
        if (!brd_lex_row_spans_ready(g_doc, r)) missing++;
    ASSERT_TRUE(missing > 0);

    /* The frame that shows the evicted top rows must arm the repair timer:
     * nothing else re-arms it once the background scan has finished. */
    SendMessageW(g_edit, WM_PAINT, 0, 0);
    ASSERT_TRUE(win_edit_debug_scan_timer(g_edit));

    for (int i = 0; i < 400 && missing; i++) {
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
        missing = 0;
        for (int r = 0; r < 20; r++)
            if (!brd_lex_row_spans_ready(g_doc, r)) missing++;
    }
    ASSERT_EQ(0, missing);
}

/* The 1-px scan mark needs its own repaints: while the watermark advances
 * far below the viewport, the visible-band condition never fires. */
UTEST(Edit, ScanMarkRepaintsWhilePending)
{
    ASSERT_TRUE(env_ensure());
    enum { ROWS = 60000 };
    size_t cap = (size_t)ROWS * 16 + 1;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    for (int i = 0; i < ROWS && off + 16 < cap; i++)
        off += (size_t)snprintf(text + off, cap - off, "k%d=1\n", i);
    text[off] = 0;
    open_text(text);
    free(text);

    ASSERT_TRUE(brd_lex_attach(g_doc, BRD_LANG_INI));
    win_edit_set_doc(g_edit, g_doc);
    ASSERT_TRUE(brd_lex_scan_pending(g_doc));

    unsigned ticks0 = 0, inv0 = 0;
    win_edit_debug_lex_stats(g_edit, &ticks0, &inv0);
    for (int i = 0; i < 20; i++)
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
    unsigned ticks1 = 0, inv1 = 0;
    win_edit_debug_lex_stats(g_edit, &ticks1, &inv1);
    ASSERT_TRUE(ticks1 > ticks0);
    ASSERT_TRUE(inv1 > inv0);

    unsigned inv_before_finish = inv1;
    bool pending_after_batch = brd_lex_scan_pending(g_doc);
    for (int i = 0; i < 400 && brd_lex_scan_pending(g_doc); i++)
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
    ASSERT_FALSE(brd_lex_scan_pending(g_doc));
    /* Completion starts the hold: the full mark stays for a short window. */
    ASSERT_NEAR(1.0f, win_edit_debug_scan_mark(g_edit), 0.001f);
    unsigned inv_done = 0;
    win_edit_debug_lex_stats(g_edit, NULL, &inv_done);
    /* A fast scan may finish inside the first batch; its completion
     * invalidation is then already part of inv1. */
    ASSERT_TRUE(inv_done > inv_before_finish || !pending_after_batch);

    SendMessageW(g_edit, WM_TIMER, TIMER_MARK, 0);
    ASSERT_NEAR(-1.0f, win_edit_debug_scan_mark(g_edit), 0.001f);

    for (int i = 0; i < 3; i++)
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
    unsigned inv_stable = 0;
    win_edit_debug_lex_stats(g_edit, NULL, &inv_stable);
    ASSERT_EQ(inv_done, inv_stable);
}

/* A scan completed by the synchronous prime still starts the hold, so a
 * small/fast file gets the same full-mark frame. */
UTEST(Edit, ScanMarkHoldAfterPrime)
{
    ASSERT_TRUE(env_ensure());
    enum { ROWS = 20 };
    size_t cap = (size_t)ROWS * 8 + 1;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    for (int i = 0; i < ROWS && off + 8 < cap; i++)
        off += (size_t)snprintf(text + off, cap - off, "k%d=1\n", i);
    text[off] = 0;
    open_text(text);
    free(text);

    ASSERT_TRUE(brd_lex_attach(g_doc, BRD_LANG_INI));
    win_edit_set_doc(g_edit, g_doc);
    ASSERT_FALSE(brd_lex_scan_pending(g_doc));
    ASSERT_NEAR(1.0f, win_edit_debug_scan_mark(g_edit), 0.001f);

    SendMessageW(g_edit, WM_TIMER, TIMER_MARK, 0);
    ASSERT_NEAR(-1.0f, win_edit_debug_scan_mark(g_edit), 0.001f);
}

/* Both split panes watch one shared scan: the pane whose timer finishes
 * it must wake the sibling, or that pane's mark freezes at its last
 * value until an unrelated repaint. */
UTEST(Edit, ScanMarkHoldBothPanes)
{
    ASSERT_TRUE(env_ensure2());
    enum { ROWS = 60000 };
    size_t cap = (size_t)ROWS * 16 + 1;
    char *text = (char *)malloc(cap);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    for (int i = 0; i < ROWS && off + 16 < cap; i++)
        off += (size_t)snprintf(text + off, cap - off, "k%d=1\n", i);
    text[off] = 0;
    open_text(text);
    free(text);

    ASSERT_TRUE(brd_lex_attach(g_doc, BRD_LANG_INI));
    win_edit_set_doc(g_edit, g_doc);
    win_edit_set_doc(g_edit2, g_doc);
    ASSERT_TRUE(brd_lex_scan_pending(g_doc));

    for (int i = 0; i < 400 && brd_lex_scan_pending(g_doc); i++)
        SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
    ASSERT_FALSE(brd_lex_scan_pending(g_doc));

    /* the sender and the sibling both hold the full mark */
    ASSERT_NEAR(1.0f, win_edit_debug_scan_mark(g_edit), 0.001f);
    ASSERT_NEAR(1.0f, win_edit_debug_scan_mark(g_edit2), 0.001f);

    SendMessageW(g_edit, WM_TIMER, TIMER_MARK, 0);
    SendMessageW(g_edit2, WM_TIMER, TIMER_MARK, 0);
    ASSERT_NEAR(-1.0f, win_edit_debug_scan_mark(g_edit), 0.001f);
    ASSERT_NEAR(-1.0f, win_edit_debug_scan_mark(g_edit2), 0.001f);
}

UTEST(Edit, EditNoteInvalidationRange)
{
    int first = 0, last = 0;

    BrdEditInfo same = { .row = 10 };
    win_edit_edit_rows_range(&same, &first, &last);
    EXPECT_EQ(10, first);
    EXPECT_EQ(10, last);

    BrdEditInfo ins = { .row = 10, .delta_rows = 2 };
    win_edit_edit_rows_range(&ins, &first, &last);
    EXPECT_EQ(10, first);
    EXPECT_EQ(0x7FFFFFFF, last);

    BrdEditInfo del = { .row = 10, .delta_rows = -1 };
    win_edit_edit_rows_range(&del, &first, &last);
    EXPECT_EQ(10, first);
    EXPECT_EQ(0x7FFFFFFF, last);

    BrdEditInfo indent = { .row = 4, .delta_rows = 9, .is_line_prefix = true };
    win_edit_edit_rows_range(&indent, &first, &last);
    EXPECT_EQ(4, first);
    EXPECT_EQ(13, last);

    uint32_t series[10] = { 3, 0, 1, 1, 0,  50, 0, 1, 1, 0 };
    BrdEditInfo ser = { .is_series = true,
                        .series = (const uint8_t *)series,
                        .series_count = 2 };
    win_edit_edit_rows_range(&ser, &first, &last);
    EXPECT_EQ(3, first);
    EXPECT_EQ(50, last);

    BrdEditInfo step2 = { .row = 20 };
    BrdEditInfo chain = { .row = 5, .delta_rows = 1, .next = &step2 };
    win_edit_edit_rows_range(&chain, &first, &last);
    EXPECT_EQ(5, first);
    EXPECT_EQ(0x7FFFFFFF, last);
}

UTEST(Edit, BracketRefreshAfterLexChange)
{
    ASSERT_TRUE(env_ensure());
    open_text("(a) x\n");
    ASSERT_TRUE(brd_lex_attach(g_doc, BRD_LANG_JS));
    win_edit_debug_focus(g_edit, true);

    win_edit_set_highlight_brackets(g_edit, true);
    ASSERT_EQ(BRD_BRACKET_MATCH, (int)cur_view().brk_kind);

    ASSERT_TRUE(brd_lex_attach(g_doc, BRD_LANG_NONE));
    win_edit_lex_refresh(g_edit);
    ASSERT_EQ(BRD_BRACKET_NONE, (int)cur_view().brk_kind);

    ASSERT_TRUE(brd_lex_attach(g_doc, BRD_LANG_JS));
    win_edit_lex_refresh(g_edit);
    BrdView v = cur_view();
    ASSERT_EQ(BRD_BRACKET_MATCH, (int)v.brk_kind);
    ASSERT_EQ(0, v.brk_col0);
    ASSERT_EQ(2, v.brk_col1);
    win_edit_set_highlight_brackets(g_edit, false);
    win_edit_debug_focus(g_edit, false);
}

/* ── E3: virtual space past EOL ────────────────────────────────────── */

static void vspace_on(void)
{
    win_edit_set_wrap(g_edit, false);   /* vspace is inactive under wrap */
    win_edit_set_vspace(g_edit, true);
}

static void vspace_off(void)
{
    win_edit_set_vspace(g_edit, false);
}

UTEST(Edit, VSpaceArrowsStepCellsAndReturnToText)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\nlonger");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);

    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
    ASSERT_TRUE(v.caret_cell < 0);

    exec(BRED4CMD_CHAR_RIGHT, false);
    v = cur_view();
    ASSERT_EQ(2, v.caret_col);
    ASSERT_EQ(3, v.caret_cell);
    ASSERT_EQ(1, v.caret_voff);
    ASSERT_TRUE(line_is(0, "ab"));

    exec(BRED4CMD_CHAR_RIGHT, false);
    ASSERT_EQ(4, cur_view().caret_cell);

    exec(BRED4CMD_CHAR_LEFT, false);
    v = cur_view();
    ASSERT_EQ(3, v.caret_cell);
    ASSERT_EQ(2, v.caret_col);

    exec(BRED4CMD_CHAR_LEFT, false);
    v = cur_view();
    ASSERT_EQ(2, v.caret_cell);               /* EOL cell, not virtual */
    ASSERT_EQ(0, v.caret_voff);
    ASSERT_EQ(2, v.caret_col);

    exec(BRED4CMD_CHAR_LEFT, false);
    ASSERT_EQ(1, cur_view().caret_col);
    vspace_off();
}

UTEST(Edit, VSpaceRightOnLastLineStaysInLine)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
    ASSERT_EQ(3, v.caret_cell);
    ASSERT_TRUE(line_is(0, "ab"));
    vspace_off();
}

UTEST(Edit, VSpaceClickBeyondEolTypesPadding)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\nx");
    vspace_on();
    click_at_cell(0, 4.5f);

    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
    ASSERT_EQ(4, v.caret_cell);
    ASSERT_EQ(2, v.caret_voff);

    send_char(L'Z');
    ASSERT_TRUE(line_is(0, "ab  Z"));
    ASSERT_EQ(5, cur_view().caret_col);
    ASSERT_TRUE(cur_view().caret_cell < 0);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "ab"));
    vspace_off();
}

UTEST(Edit, VSpaceEndResetsToRealEol)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\nlonger");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    ASSERT_EQ(4, cur_view().caret_cell);

    exec(BRED4CMD_LINE_END, false);
    BrdView v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);
    ASSERT_EQ(2, v.caret_col);
    ASSERT_EQ(2, (int)win_edit_debug_goal(g_edit));
    vspace_off();
}

UTEST(Edit, VSpaceVerticalKeepsGoalCell)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcdef\nx\nabcdef");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);           /* goal 6 */

    exec(BRED4CMD_LINE_DOWN, false);
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(1, v.caret_col);
    ASSERT_EQ(6, v.caret_cell);
    ASSERT_EQ(5, v.caret_voff);

    exec(BRED4CMD_LINE_DOWN, false);
    v = cur_view();
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(6, v.caret_col);
    ASSERT_EQ(6, v.caret_cell);
    ASSERT_EQ(0, v.caret_voff);

    exec(BRED4CMD_LINE_UP, false);
    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(1, v.caret_col);
    ASSERT_EQ(6, v.caret_cell);
    vspace_off();
}

UTEST(Edit, VSpaceTypeAndOverwriteMaterializePadding)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 4 */

    send_char(L'Z');
    ASSERT_TRUE(line_is(0, "ab  Z"));
    ASSERT_EQ(5, cur_view().caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "ab"));
    BrdView v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);            /* undo keeps a byte caret */
    ASSERT_EQ(2, v.caret_col);

    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
    ASSERT_TRUE(cur_view().overwrite);
    send_char(L'Y');
    ASSERT_TRUE(line_is(0, "ab  Y"));
    ASSERT_EQ(5, cur_view().caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "ab"));
    vspace_off();
}

UTEST(Edit, VSpacePasteMaterializesPadding)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\nz");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 4 */

    fake_clip_utf8("Q\r\nR");
    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "ab  Q"));
    ASSERT_TRUE(line_is(1, "R"));
    ASSERT_TRUE(line_is(2, "z"));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(1, v.caret_col);

    exec(BRED4CMD_UNDO, false);               /* one undo step */
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_TRUE(line_is(1, "z"));
    fake_clip_utf8(NULL);
    vspace_off();
}

UTEST(Edit, VSpaceEnterDoesNotMaterialize)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\ncd");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 4 */

    send_char(L'\r');
    ASSERT_EQ(3, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_TRUE(line_is(1, ""));
    ASSERT_TRUE(line_is(2, "cd"));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_TRUE(v.caret_cell < 0);

    send_char(L'\r');
    ASSERT_EQ(4, g_doc->line_count);
    ASSERT_TRUE(line_is(1, ""));
    ASSERT_TRUE(line_is(2, ""));

    exec(BRED4CMD_UNDO, false);
    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_TRUE(line_is(1, "cd"));
    vspace_off();
}

UTEST(Edit, VSpaceBackspaceStepsBeforeEditing)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\ncd");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 4 */

    exec(BRED4CMD_DELETE_BACK, false);
    BrdView v = cur_view();
    ASSERT_EQ(2, v.caret_col);
    ASSERT_EQ(3, v.caret_cell);
    ASSERT_TRUE(line_is(0, "ab"));

    exec(BRED4CMD_DELETE_BACK, false);
    v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);
    ASSERT_EQ(2, v.caret_col);
    ASSERT_TRUE(line_is(0, "ab"));

    exec(BRED4CMD_DELETE_BACK, false);
    ASSERT_TRUE(line_is(0, "a"));
    ASSERT_EQ(1, cur_view().caret_col);

    /* an empty line steps through its virtual cells before joining */
    open_text("ab\n");
    vspace_on();
    exec(BRED4CMD_DOC_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_EQ(1, v.caret_cell);

    exec(BRED4CMD_DELETE_BACK, false);
    v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);
    ASSERT_EQ(2, g_doc->line_count);

    exec(BRED4CMD_DELETE_BACK, false);
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "ab"));
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
    vspace_off();
}

UTEST(Edit, VSpaceDeleteJoinsNextLine)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\ncd");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 3 */

    exec(BRED4CMD_DELETE_FWD, false);
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "abcd"));
    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
    ASSERT_TRUE(v.caret_cell < 0);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(1, "cd"));

    /* the last line has no successor to merge with: no-op */
    open_text("ab");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_DELETE_FWD, false);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_EQ(3, cur_view().caret_cell);
    vspace_off();
}

UTEST(Edit, VSpaceTabMaterializesPad)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab");
    vspace_on();
    win_edit_set_indent_mode(g_edit, BRD_INDENT_SPACES);
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 4 */

    send_char(L'\t');                         /* pad 2 + stop 4 */
    ASSERT_TRUE(line_is(0, "ab      "));
    ASSERT_EQ(8, cur_view().caret_col);
    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "ab"));

    win_edit_set_indent_mode(g_edit, BRD_INDENT_TABS);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 4 again */
    send_char(L'\t');                         /* pad 2 spaces + literal tab */
    ASSERT_TRUE(line_is(0, "ab  \t"));
    ASSERT_EQ(5, cur_view().caret_col);
    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "ab"));
    vspace_off();
}

UTEST(Edit, VSpaceWrapClampsCaret)
{
    ASSERT_TRUE(env_ensure());
    open_text("abcdef");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    ASSERT_EQ(8, cur_view().caret_cell);

    win_edit_set_wrap(g_edit, true);
    BrdView v = cur_view();
    ASSERT_TRUE(v.wrap);
    ASSERT_TRUE(v.caret_cell < 0);
    ASSERT_EQ(6, v.caret_col);

    exec(BRED4CMD_CHAR_RIGHT, false);         /* last line, wrap on: no move */
    v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);
    ASSERT_EQ(6, v.caret_col);

    win_edit_set_wrap(g_edit, false);
    vspace_off();
}

UTEST(Edit, VSpaceToggleOffClampsCaret)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    ASSERT_EQ(4, cur_view().caret_cell);

    vspace_off();
    BrdView v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);
    ASSERT_EQ(2, v.caret_col);
}

UTEST(Edit, VSpaceExtendClampsSelectionToEol)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc\ndef");
    vspace_on();
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* col 1 */

    exec(BRED4CMD_CHAR_RIGHT, true);
    exec(BRED4CMD_CHAR_RIGHT, true);          /* span [1,3) */
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(1, v.sel_col0);
    ASSERT_EQ(3, v.sel_col1);

    exec(BRED4CMD_CHAR_RIGHT, true);          /* caret cell 4, span clamped */
    v = cur_view();
    ASSERT_EQ(3, v.caret_col);
    ASSERT_EQ(4, v.caret_cell);
    ASSERT_EQ(1, v.sel_col0);
    ASSERT_EQ(3, v.sel_col1);

    exec(BRED4CMD_CHAR_LEFT, true);           /* back to the real EOL */
    v = cur_view();
    ASSERT_EQ(3, v.caret_cell);
    ASSERT_EQ(3, v.caret_col);
    ASSERT_EQ(1, v.sel_col0);
    ASSERT_EQ(3, v.sel_col1);
    vspace_off();
}

UTEST(Edit, VSpacePersistRoundTrip)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\ncd");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 4 */

    BrdViewPersist p;
    ASSERT_TRUE(win_edit_capture_persist(g_edit, NULL, &p));
    ASSERT_TRUE((p.flags & BRD_VIEW_HAS_CELL) != 0);
    ASSERT_EQ(4, p.caret_cell);

    exec(BRED4CMD_DOC_START, false);
    win_edit_restore_view_persist(g_edit, &p);
    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
    ASSERT_EQ(4, v.caret_cell);
    ASSERT_EQ(2, v.caret_voff);

    vspace_off();
    win_edit_restore_view_persist(g_edit, &p);
    v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);
    ASSERT_EQ(2, v.caret_col);
}

UTEST(Edit, VSpaceBlockSelectionUnaffected)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc\ndef");
    vspace_on();
    exec(BRED4CMD_BLOCK_CHAR_RIGHT, true);
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(1, v.caret_cell);

    exec(BRED4CMD_BLOCK_LINE_DOWN, true);
    v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(1, v.caret_cell);
    vspace_off();
}

UTEST(Edit, VSpaceSiblingKeepsOffset)
{
    ASSERT_TRUE(env_ensure2());
    open_text("ab\ncd");
    vspace_on();
    win_edit_set_wrap(g_edit2, false);
    win_edit_set_vspace(g_edit2, true);

    win_edit_exec_command(g_edit2, BRED4CMD_LINE_END, false);
    win_edit_exec_command(g_edit2, BRED4CMD_CHAR_RIGHT, false);
    win_edit_exec_command(g_edit2, BRED4CMD_CHAR_RIGHT, false);
    BrdView v2 = cur_view_p(g_edit2);
    ASSERT_EQ(4, v2.caret_cell);
    ASSERT_EQ(2, v2.caret_voff);

    exec(BRED4CMD_DOC_START, false);
    send_char(L'X');                          /* row 0 grows by one byte */

    v2 = cur_view_p(g_edit2);
    ASSERT_EQ(0, v2.caret_row);
    ASSERT_EQ(3, v2.caret_col);
    ASSERT_EQ(5, v2.caret_cell);
    ASSERT_EQ(2, v2.caret_voff);

    exec(BRED4CMD_DOC_END, false);
    send_char(L'Y');                          /* another row: offset stays */

    v2 = cur_view_p(g_edit2);
    ASSERT_EQ(0, v2.caret_row);
    ASSERT_EQ(5, v2.caret_cell);
    ASSERT_EQ(2, v2.caret_voff);
    vspace_off();
    win_edit_set_vspace(g_edit2, false);
}

UTEST(Edit, VSpaceRevealsCaretPastViewport)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);

    int cells = 0, rows = 0;
    win_edit_debug_metrics(g_edit, &cells, &rows);
    ASSERT_TRUE(cells > 0);
    for (int i = 0; i < cells + 10; i++)
        exec(BRED4CMD_CHAR_RIGHT, false);

    BrdView v = cur_view();
    ASSERT_TRUE(v.caret_cell >= cells + 9);
    ASSERT_TRUE(v.h_scroll > 0);
    ASSERT_TRUE(v.caret_cell - v.h_scroll < cells);
    vspace_off();
}

UTEST(Edit, VSpaceUpOnFirstLineKeepsGoalCell)
{
    ASSERT_TRUE(env_ensure());
    open_text("longer\nab");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(7, v.caret_cell);

    exec(BRED4CMD_LINE_UP, false);          /* first line: no row above */
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(6, v.caret_col);
    ASSERT_EQ(7, v.caret_cell);

    exec(BRED4CMD_LINE_DOWN, false);        /* sticky goal lands past EOL */
    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
    ASSERT_EQ(7, v.caret_cell);

    exec(BRED4CMD_LINE_UP, false);
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(6, v.caret_col);
    ASSERT_EQ(7, v.caret_cell);
    vspace_off();
}

/* ── E4: cell-first caret inside tabs and wide clusters ────────────── */

UTEST(Edit, E4ArrowsStepInsideTab)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\tb");
    vspace_on();
    exec(BRED4CMD_LINE_START, false);

    BrdView v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);
    ASSERT_EQ(0, v.caret_col);

    exec(BRED4CMD_CHAR_RIGHT, false);
    v = cur_view();
    ASSERT_EQ(1, v.caret_cell);
    ASSERT_EQ(1, v.caret_col);

    exec(BRED4CMD_CHAR_RIGHT, false);
    v = cur_view();
    ASSERT_EQ(2, v.caret_cell);
    ASSERT_EQ(1, v.caret_col);               /* tab's left half */

    exec(BRED4CMD_CHAR_RIGHT, false);
    v = cur_view();
    ASSERT_EQ(3, v.caret_cell);
    ASSERT_EQ(2, v.caret_col);               /* tab's right edge */

    exec(BRED4CMD_CHAR_RIGHT, false);
    v = cur_view();
    ASSERT_EQ(4, v.caret_cell);
    ASSERT_EQ(2, v.caret_col);               /* 'b' start */

    exec(BRED4CMD_CHAR_RIGHT, false);
    v = cur_view();
    ASSERT_EQ(5, v.caret_cell);
    ASSERT_EQ(3, v.caret_col);               /* EOL */

    exec(BRED4CMD_CHAR_RIGHT, false);
    v = cur_view();
    ASSERT_EQ(6, v.caret_cell);
    ASSERT_EQ(3, v.caret_col);               /* virtual past EOL */
    ASSERT_EQ(1, v.caret_voff);

    exec(BRED4CMD_CHAR_LEFT, false);
    v = cur_view();
    ASSERT_EQ(5, v.caret_cell);
    ASSERT_EQ(0, v.caret_voff);
    exec(BRED4CMD_CHAR_LEFT, false);
    ASSERT_EQ(4, cur_view().caret_cell);
    exec(BRED4CMD_CHAR_LEFT, false);
    v = cur_view();
    ASSERT_EQ(3, v.caret_cell);
    ASSERT_EQ(2, v.caret_col);
    exec(BRED4CMD_CHAR_LEFT, false);
    v = cur_view();
    ASSERT_EQ(2, v.caret_cell);
    ASSERT_EQ(1, v.caret_col);
    exec(BRED4CMD_CHAR_LEFT, false);
    ASSERT_EQ(1, cur_view().caret_cell);
    exec(BRED4CMD_CHAR_LEFT, false);
    ASSERT_EQ(0, cur_view().caret_cell);
    ASSERT_TRUE(line_is(0, "a\tb"));
    vspace_off();
}

UTEST(Edit, E4ArrowsStepInsideWideGlyph)
{
    ASSERT_TRUE(env_ensure());
    open_text("\xE4\xBD\xA0x");               /* 你x */
    vspace_on();
    exec(BRED4CMD_LINE_START, false);

    exec(BRED4CMD_CHAR_RIGHT, false);         /* middle of 你 */
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_cell);
    ASSERT_EQ(3, v.caret_col);               /* nearest edge: after 你 */

    exec(BRED4CMD_CHAR_RIGHT, false);         /* 你 end / x start */
    v = cur_view();
    ASSERT_EQ(2, v.caret_cell);
    ASSERT_EQ(3, v.caret_col);

    exec(BRED4CMD_CHAR_RIGHT, false);         /* end of x */
    v = cur_view();
    ASSERT_EQ(3, v.caret_cell);
    ASSERT_EQ(4, v.caret_col);

    exec(BRED4CMD_CHAR_RIGHT, false);         /* past EOL */
    ASSERT_EQ(4, cur_view().caret_cell);

    exec(BRED4CMD_CHAR_LEFT, false);
    exec(BRED4CMD_CHAR_LEFT, false);
    v = cur_view();
    ASSERT_EQ(2, v.caret_cell);
    ASSERT_EQ(3, v.caret_col);
    exec(BRED4CMD_CHAR_LEFT, false);
    v = cur_view();
    ASSERT_EQ(1, v.caret_cell);
    ASSERT_EQ(3, v.caret_col);
    exec(BRED4CMD_CHAR_LEFT, false);
    v = cur_view();
    ASSERT_EQ(0, v.caret_cell);
    ASSERT_EQ(0, v.caret_col);
    ASSERT_TRUE(line_is(0, "\xE4\xBD\xA0x"));
    vspace_off();
}

UTEST(Edit, E4ClickInsideTabAndWideGlyph)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\tb");
    vspace_on();
    click_at_cell(0, 2.5f);
    BrdView v = cur_view();
    ASSERT_EQ(2, v.caret_cell);
    ASSERT_EQ(1, v.caret_col);

    click_at_cell(0, 3.5f);
    v = cur_view();
    ASSERT_EQ(3, v.caret_cell);
    ASSERT_EQ(2, v.caret_col);

    open_text("\xE4\xBD\xA0x");
    vspace_on();
    click_at_cell(0, 1.5f);
    v = cur_view();
    ASSERT_EQ(1, v.caret_cell);
    ASSERT_EQ(3, v.caret_col);
    vspace_off();
}

UTEST(Edit, E4VerticalKeepsIntraCell)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\tb\nxxxxxxxxxx\n\tz");
    vspace_on();
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 2, inside the tab */
    ASSERT_EQ(2, cur_view().caret_cell);

    exec(BRED4CMD_LINE_DOWN, false);
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(2, v.caret_cell);
    ASSERT_EQ(2, v.caret_col);

    exec(BRED4CMD_LINE_DOWN, false);
    v = cur_view();
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(2, v.caret_cell);
    ASSERT_EQ(1, v.caret_col);                /* second tab's right edge */

    exec(BRED4CMD_LINE_UP, false);
    exec(BRED4CMD_LINE_UP, false);
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_cell);
    ASSERT_EQ(1, v.caret_col);
    vspace_off();
}

UTEST(Edit, E4VerticalBoundKeepsIntraCell)
{
    ASSERT_TRUE(env_ensure());
    open_text("\tab");
    vspace_on();
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    ASSERT_EQ(2, cur_view().caret_cell);

    exec(BRED4CMD_LINE_DOWN, false);        /* last line: no row below */
    BrdView v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_cell);

    exec(BRED4CMD_LINE_UP, false);          /* first line: no row above */
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_cell);
    vspace_off();
}

UTEST(Edit, E4TypeInsideTabSplits)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\tb");
    vspace_on();
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 2; tab offset 1 */

    send_char(L'X');
    ASSERT_TRUE(line_is(0, "a X  b"));
    BrdView v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);            /* the edit moved the caret */
    ASSERT_EQ(3, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "a\tb"));

    exec(BRED4CMD_CHAR_RIGHT, false);         /* back to cell 2 */
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
    ASSERT_TRUE(cur_view().overwrite);
    send_char(L'Y');                          /* one cell replaced */
    ASSERT_TRUE(line_is(0, "a Y b"));
    v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);
    ASSERT_EQ(3, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "a\tb"));
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
    ASSERT_FALSE(cur_view().overwrite);

    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 2 again */
    send_char((WCHAR)0x4F60);                 /* 你: two cells */
    ASSERT_TRUE(line_is(0, "a \xE4\xBD\xA0  b"));
    v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);
    ASSERT_EQ(5, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "a\tb"));
    vspace_off();
}

UTEST(Edit, E4TabKeyInsideTabSplits)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\tb");
    vspace_on();
    win_edit_set_indent_mode(g_edit, BRD_INDENT_SPACES);
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 2 */

    send_char(L'\t');                         /* 2 spaces from cell 2 */
    ASSERT_TRUE(line_is(0, "a     b"));
    BrdView v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);
    ASSERT_EQ(4, v.caret_col);
    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "a\tb"));

    win_edit_set_indent_mode(g_edit, BRD_INDENT_TABS);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 2 */
    send_char(L'\t');                         /* pad + literal tab */
    ASSERT_TRUE(line_is(0, "a \t  b"));
    v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);
    ASSERT_EQ(3, v.caret_col);
    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "a\tb"));
    vspace_off();
}

UTEST(Edit, E4OverwriteWideGlyphReplacesCluster)
{
    ASSERT_TRUE(env_ensure());
    open_text("\xE4\xBD\xA0x");
    vspace_on();
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* middle of 你 */
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
    send_char(L'Q');
    ASSERT_TRUE(line_is(0, "Qx"));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_col);
    ASSERT_TRUE(v.caret_cell < 0);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "\xE4\xBD\xA0x"));
    exec(BRED4CMD_TOGGLE_OVERWRITE, false);
    vspace_off();
}

UTEST(Edit, E4DeleteRemovesClusterUnderCaret)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\tb");
    vspace_on();
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 2, tab's left half */
    exec(BRED4CMD_DELETE_FWD, false);         /* the whole tab */
    ASSERT_TRUE(line_is(0, "ab"));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_col);
    ASSERT_TRUE(v.caret_cell < 0);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "a\tb"));

    exec(BRED4CMD_DELETE_BACK, false);        /* cluster left of the edge */
    ASSERT_TRUE(line_is(0, "\tb"));
    ASSERT_EQ(0, cur_view().caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "a\tb"));
    exec(BRED4CMD_CHAR_RIGHT, false);         /* inside the tab */
    ASSERT_EQ(2, cur_view().caret_cell);
    exec(BRED4CMD_DELETE_BACK, false);        /* the whole tab, as Delete */
    ASSERT_TRUE(line_is(0, "ab"));
    v = cur_view();
    ASSERT_EQ(1, v.caret_col);
    ASSERT_TRUE(v.caret_cell < 0);

    open_text("\xE4\xBD\xA0x");
    vspace_on();
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* inside 你 */
    exec(BRED4CMD_DELETE_FWD, false);
    ASSERT_TRUE(line_is(0, "x"));
    ASSERT_EQ(0, cur_view().caret_col);
    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "\xE4\xBD\xA0x"));
    vspace_off();
}

UTEST(Edit, E4EnterInsideTabSplitsLine)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\tb");
    vspace_on();
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 2; tab offset 1 */

    send_char(L'\r');
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "a "));
    ASSERT_TRUE(line_is(1, "  b"));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "a\tb"));

    open_text("\xE4\xBD\xA0x");
    vspace_on();
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    send_char(L'\r');                         /* split at the nearest edge */
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "\xE4\xBD\xA0"));
    ASSERT_TRUE(line_is(1, "x"));
    vspace_off();
}

UTEST(Edit, E4PasteInsideTabSplits)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\tb");
    vspace_on();
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 2; tab offset 1 */

    fake_clip_utf8("Q");
    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "a Q  b"));
    BrdView v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);
    ASSERT_EQ(3, v.caret_col);
    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "a\tb"));

    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 2 */
    fake_clip_utf8("Q\r\nR");
    exec(BRED4CMD_PASTE, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "a Q"));
    ASSERT_TRUE(line_is(1, "R  b"));
    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(1, v.caret_col);
    exec(BRED4CMD_UNDO, false);               /* one undo step */
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "a\tb"));
    fake_clip_utf8(NULL);
    vspace_off();
}

UTEST(Edit, E4PersistInsideTab)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\tb");
    vspace_on();
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 2 */

    BrdViewPersist p;
    ASSERT_TRUE(win_edit_capture_persist(g_edit, NULL, &p));
    ASSERT_TRUE((p.flags & BRD_VIEW_HAS_CELL) != 0);
    ASSERT_EQ(2, p.caret_cell);

    BrdSaveOpts opts = { .encoding = BRD_ENC_UTF8,
                         .eol_override = BRD_EOL_NONE, .bom = false };
    BrdViewPersist sp;
    ASSERT_TRUE(win_edit_capture_persist(g_edit, &opts, &sp));
    ASSERT_TRUE((sp.flags & BRD_VIEW_HAS_SOURCE) != 0);
    exec(BRED4CMD_DOC_START, false);
    win_edit_restore_view_persist(g_edit, &sp);
    BrdView v = cur_view();
    ASSERT_EQ(2, v.caret_cell);
    ASSERT_EQ(1, v.caret_col);

    exec(BRED4CMD_DOC_END, false);
    win_edit_restore_view_persist(g_edit, &p);
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(2, v.caret_cell);
    ASSERT_EQ(1, v.caret_col);

    vspace_off();
    win_edit_restore_view_persist(g_edit, &p);
    v = cur_view();
    ASSERT_TRUE(v.caret_cell < 0);
    ASSERT_EQ(1, v.caret_col);
}

UTEST(Edit, E4VspaceOffKeepsClusterSteps)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\tb");
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_col);
    ASSERT_TRUE(v.caret_cell < 0);

    exec(BRED4CMD_CHAR_RIGHT, false);         /* tab is one cluster step */
    v = cur_view();
    ASSERT_EQ(2, v.caret_col);
    ASSERT_TRUE(v.caret_cell < 0);

    exec(BRED4CMD_CHAR_RIGHT, false);
    ASSERT_EQ(3, cur_view().caret_col);
}

UTEST(Edit, E4SiblingMapsTabSplit)
{
    ASSERT_TRUE(env_ensure2());
    open_text("a\tb");
    vspace_on();
    win_edit_set_wrap(g_edit2, false);
    win_edit_set_vspace(g_edit2, true);

    win_edit_exec_command(g_edit2, BRED4CMD_LINE_END, false);
    ASSERT_EQ(3, cur_view_p(g_edit2).caret_col);

    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* cell 2 in the tab */
    send_char(L'X');                          /* tab -> " X  " */
    ASSERT_TRUE(line_is(0, "a X  b"));

    BrdView v2 = cur_view_p(g_edit2);
    ASSERT_EQ(0, v2.caret_row);
    ASSERT_EQ(6, v2.caret_col);               /* delete+insert chain applied */
    vspace_off();
    win_edit_set_vspace(g_edit2, false);
}

UTEST(Edit, E4SiblingKeepsIntraCellOnOtherRow)
{
    ASSERT_TRUE(env_ensure2());
    open_text("a\tb\r\nxyz");
    win_edit_set_wrap(g_edit2, false);
    win_edit_set_vspace(g_edit2, true);
    exec_p(g_edit2, BRED4CMD_LINE_START, false);
    exec_p(g_edit2, BRED4CMD_CHAR_RIGHT, false);
    exec_p(g_edit2, BRED4CMD_CHAR_RIGHT, false);
    ASSERT_EQ(2, cur_view_p(g_edit2).caret_cell);

    win_edit_debug_set_selection(g_edit, 1, 3, 1, 3);
    send_char(L'Q');                        /* other row: cell survives */
    ASSERT_TRUE(line_is(1, "xyzQ"));
    BrdView v2 = cur_view_p(g_edit2);
    ASSERT_EQ(0, v2.caret_row);
    ASSERT_EQ(2, v2.caret_cell);

    win_edit_debug_set_selection(g_edit, 0, 3, 0, 3);
    send_char(L'R');                        /* touched row: cell drops */
    ASSERT_TRUE(line_is(0, "a\tbR"));
    ASSERT_TRUE(cur_view_p(g_edit2).caret_cell < 0);

    win_edit_set_vspace(g_edit2, false);
}

UTEST(Edit, E4BlockKeepsCellWhenVspaceOff)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab\ncd");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* virtual cell 3 */
    exec(BRED4CMD_BLOCK_CHAR_RIGHT, true);    /* block corner at cell 4 */
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(4, v.caret_cell);
    ASSERT_EQ(0, v.caret_voff);

    vspace_off();
    v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(4, v.caret_cell);               /* block is cell-based */
    ASSERT_EQ(2, v.caret_col);

    exec(BRED4CMD_BLOCK_LINE_DOWN, true);
    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(4, v.caret_cell);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* drop the block */
}

UTEST(Edit, HitTestKeepsCellPastFloatPrecision)
{
    ASSERT_TRUE(env_ensure());
    open_text("aa\n");
    vspace_on();
    /* fabricated content width: the caret cell must survive float32 */
    g_doc->max_cells = 20000000u;
    SendMessageW(g_edit, WM_HSCROLL, MAKEWPARAM(SB_RIGHT, 0), 0);

    BrdView v = cur_view();
    ASSERT_GT(v.h_scroll, 16777216);
    int32_t h0 = v.h_scroll;
    int k = (h0 & 1) ? 0 : 1;   /* odd target: unrepresentable in float32 */

    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    int x = (int)(pl + (k + 0.5f) * cw);
    int y = (int)(pt + 0.5f * lh);
    win_edit_debug_click(g_edit, x, y, false, false);

    v = cur_view();
    ASSERT_EQ(h0, v.h_scroll);
    ASSERT_EQ(h0 + k, v.caret_cell);
}

UTEST(Edit, E4CopyViewKeepsBlockCell)
{
    ASSERT_TRUE(env_ensure2());
    open_text("abcd");
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_BLOCK_CHAR_RIGHT, true);    /* block corner at cell 2 */
    BrdView v = cur_view();
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(2, v.caret_cell);

    win_edit_copy_view(g_edit2, g_edit);
    BrdView v2 = cur_view_p(g_edit2);
    ASSERT_EQ(BRD_SEL_BLOCK, (int)v2.sel_mode);
    ASSERT_EQ(2, v2.caret_cell);
    ASSERT_EQ(0, v2.caret_voff);
    exec(BRED4CMD_CHAR_RIGHT, false);         /* drop the block */
}

/* ── E5: Enter copies the leading whitespace run ───────────────────── */

UTEST(Edit, E5EnterCopiesSpaceIndent)
{
    ASSERT_TRUE(env_ensure());
    open_text("    abc");
    exec(BRED4CMD_LINE_END, false);
    ASSERT_EQ(7, cur_view().caret_col);

    send_char(L'\r');
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "    abc"));
    ASSERT_TRUE(line_is(1, "    "));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(4, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "    abc"));
    v = cur_view();
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(7, v.caret_col);

    exec(BRED4CMD_REDO, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(1, "    "));
    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(4, v.caret_col);
}

UTEST(Edit, E5EnterCopiesTabIndent)
{
    ASSERT_TRUE(env_ensure());
    open_text("\t\tabc");
    exec(BRED4CMD_LINE_END, false);

    send_char(L'\r');
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "\t\tabc"));
    ASSERT_TRUE(line_is(1, "\t\t"));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(2, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "\t\tabc"));
}

UTEST(Edit, E5EnterMidLineKeepsIndentAndTail)
{
    ASSERT_TRUE(env_ensure());
    open_text("  abc");
    win_edit_debug_set_selection(g_edit, 0, 3, 0, 3);

    send_char(L'\r');
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "  a"));
    ASSERT_TRUE(line_is(1, "  bc"));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
}

UTEST(Edit, E5EnterInsideIndentAddsNoSecondIndent)
{
    ASSERT_TRUE(env_ensure());
    open_text("    abc");
    win_edit_debug_set_selection(g_edit, 0, 1, 0, 1);

    send_char(L'\r');
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, " "));
    ASSERT_TRUE(line_is(1, "   abc"));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);
}

UTEST(Edit, E5EnterWhitespaceOnlyLine)
{
    ASSERT_TRUE(env_ensure());
    open_text("    ");
    exec(BRED4CMD_LINE_END, false);

    send_char(L'\r');
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "    "));
    ASSERT_TRUE(line_is(1, "    "));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(4, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "    "));
}

UTEST(Edit, E5EnterSelectionIndentCountedAfterDelete)
{
    ASSERT_TRUE(env_ensure());
    open_text("  abc\r\n  def");
    win_edit_debug_set_selection(g_edit, 0, 2, 1, 2);

    send_char(L'\r');
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "  "));
    ASSERT_TRUE(line_is(1, "  def"));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(2, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "  abc"));
    ASSERT_TRUE(line_is(1, "  def"));
    ASSERT_TRUE(cur_view().has_selection);

    exec(BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, "  "));
    ASSERT_TRUE(line_is(1, "  def"));
}

UTEST(Edit, E5EnterInsideLeadingTabAddsNoIndent)
{
    ASSERT_TRUE(env_ensure());
    open_text("\tX");
    vspace_on();
    exec(BRED4CMD_LINE_START, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    BrdView v = cur_view();
    ASSERT_EQ(3, v.caret_cell);
    ASSERT_EQ(1, v.caret_col);       /* snapped to the tab's right edge */

    send_char(L'\r');
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "   "));
    ASSERT_TRUE(line_is(1, " X"));
    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(0, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "\tX"));
    vspace_off();
}

UTEST(Edit, E5EnterInsideTabAfterIndentCopiesIt)
{
    ASSERT_TRUE(env_ensure());
    open_text("  \tab\tc");
    vspace_on();
    exec(BRED4CMD_LINE_START, false);
    for (int i = 0; i < 7; i++) exec(BRED4CMD_CHAR_RIGHT, false);
    BrdView v = cur_view();
    ASSERT_EQ(7, v.caret_cell);

    send_char(L'\r');
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "  \tab "));
    ASSERT_TRUE(line_is(1, "  \t c"));
    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(3, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "  \tab\tc"));
    vspace_off();
}

UTEST(Edit, E5EnterVirtualPositionKeepsNoPadding)
{
    ASSERT_TRUE(env_ensure());
    open_text("  ab");
    vspace_on();
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    ASSERT_TRUE(cur_view().caret_cell > 4);

    send_char(L'\r');
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "  ab"));
    ASSERT_TRUE(line_is(1, "  "));
    ASSERT_EQ(4u, brd_doc_line_len(g_doc, 0));
    BrdView v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(2, v.caret_col);
    ASSERT_TRUE(v.caret_cell < 0);
    vspace_off();
}

UTEST(Edit, E5EnterIndentCopyCap)
{
    ASSERT_TRUE(env_ensure());
    size_t n = 5000 + 1;
    char *text = (char *)malloc(n + 1);
    ASSERT_TRUE(text != NULL);
    memset(text, ' ', 5000);
    text[5000] = 'x';
    text[n] = 0;
    open_text(text);
    free(text);

    exec(BRED4CMD_LINE_END, false);
    send_char(L'\r');
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_EQ(5001u, brd_doc_line_len(g_doc, 0));
    ASSERT_EQ(4096u, brd_doc_line_len(g_doc, 1));
    BrdLineBytes lb = brd_doc_line_bytes(g_doc, 1);
    ASSERT_TRUE(lb.ptr != NULL);
    bool spaces = true;
    for (uint32_t i = 0; i < lb.len; i++)
        if (lb.ptr[i] != ' ') spaces = false;
    ASSERT_TRUE(spaces);
    ASSERT_EQ(4096, cur_view().caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_EQ(5001u, brd_doc_line_len(g_doc, 0));
}

UTEST(Edit, E5EnterWrapLayoutExact)
{
    ASSERT_TRUE(env_ensure());
    size_t tail = 3000;
    char *text = (char *)malloc(4 + tail + 1);
    ASSERT_TRUE(text != NULL);
    memset(text, ' ', 4);
    memset(text + 4, 'a', tail);
    text[4 + tail] = 0;
    open_text(text);
    free(text);

    win_edit_set_wrap(g_edit, true);
    ASSERT_TRUE(win_edit_get_wrap(g_edit));
    win_edit_debug_set_selection(g_edit, 0, 6, 0, 6);
    uint32_t width = 0;
    int64_t cvrow = -1;
    win_edit_debug_wrap(g_edit, &width, NULL, &cvrow);
    ASSERT_TRUE(width > 8);
    BrdView v = cur_view();
    ASSERT_TRUE(v.wrap_state != NULL);
    ASSERT_TRUE(brd_wrap_line_exact(v.wrap_state, 0));

    send_char(L'\r');
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_TRUE(line_is(0, "    aa"));
    ASSERT_EQ((uint32_t)(4 + tail - 2), brd_doc_line_len(g_doc, 1));
    v = cur_view();
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(4, v.caret_col);
    BrdWrap *w = v.wrap_state;
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(brd_wrap_line_exact(w, 0));
    ASSERT_TRUE(brd_wrap_line_exact(w, 1));
    ASSERT_EQ(1u, brd_wrap_line_rows(w, 0));
    ASSERT_TRUE(brd_wrap_line_rows(w, 1) > 1);
    ASSERT_EQ((uint64_t)1 + brd_wrap_line_rows(w, 1),
              brd_wrap_total_rows(w));
    BrdWrapRow wr;
    ASSERT_TRUE(brd_wrap_visual_to_row(w, g_doc,
                                       (int64_t)brd_wrap_total_rows(w) - 1,
                                       &wr));
    ASSERT_EQ(1, wr.line);
    ASSERT_EQ(brd_doc_line_len(g_doc, 1), wr.end_byte);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_EQ(1, brd_wrap_line_count(w));
    exec(BRED4CMD_REDO, false);
    ASSERT_EQ(2, g_doc->line_count);
    ASSERT_EQ(2, brd_wrap_line_count(w));
    win_edit_set_wrap(g_edit, false);
}

UTEST(Edit, E5SiblingCaretMapsThroughIndentChain)
{
    ASSERT_TRUE(env_ensure2());
    open_text("  abc");
    win_edit_set_wrap(g_edit2, false);
    win_edit_set_vspace(g_edit2, false);
    win_edit_debug_set_selection(g_edit2, 0, 5, 0, 5);

    exec(BRED4CMD_LINE_END, false);
    send_char(L'\r');
    ASSERT_TRUE(line_is(1, "  "));
    BrdView v2 = cur_view_p(g_edit2);
    ASSERT_EQ(1, v2.caret_row);
    ASSERT_EQ(0, v2.caret_col);
}

UTEST(Edit, PasteIndentConversionMapsSiblingCaret)
{
    ASSERT_TRUE(env_ensure2());
    open_text("    ab\r\n    cd");
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_AUTO);
    win_edit_set_wrap(g_edit2, false);
    win_edit_set_vspace(g_edit2, false);
    click_at_cell_p(g_edit2, 0, 6.0f);          /* sibling at the line end */
    click_at_cell(0, 0.0f);
    fake_clip_utf8("\tzz");

    exec(BRED4CMD_PASTE, false);
    ASSERT_TRUE(line_is(0, "    zz    ab"));
    BrdView v = cur_view_p(g_edit2);
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(12, v.caret_col);

    exec(BRED4CMD_UNDO, false);                  /* conversion */
    exec(BRED4CMD_UNDO, false);                  /* paste */
    ASSERT_TRUE(line_is(0, "    ab"));
    v = cur_view_p(g_edit2);
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(6, v.caret_col);
}

/* ── Convert Indentation (Edit menu) ───────────────────────────────── */

UTEST(Edit, ConvertIndentWholeDocToSpaces)
{
    ASSERT_TRUE(env_ensure());
    open_text("  a\r\n\tb\r\n   \r\nq");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_set_wrap(g_edit, false);
    exec(BRED4CMD_DOC_START, false);

    exec(BRED4CMD_CONVERT_SPACES, false);
    ASSERT_TRUE(line_is(0, "  a"));
    ASSERT_TRUE(line_is(1, "    b"));
    ASSERT_TRUE(line_is(2, "   "));
    ASSERT_TRUE(line_is(3, "q"));
    BrdView v = cur_view();
    ASSERT_FALSE(v.has_selection);
    ASSERT_EQ(0, v.caret_row);
    ASSERT_EQ(0, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(1, "\tb"));
    ASSERT_FALSE(brd_doc_can_undo(g_doc));
    exec(BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(1, "    b"));
}

UTEST(Edit, ConvertIndentSelectionToTabs)
{
    ASSERT_TRUE(env_ensure());
    open_text("    keep\r\n    one\r\n    two\r\n    tail");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_set_wrap(g_edit, false);
    win_edit_debug_set_selection(g_edit, 1, 4, 2, 4);

    exec(BRED4CMD_CONVERT_TABS, false);
    ASSERT_TRUE(line_is(0, "    keep"));
    ASSERT_TRUE(line_is(1, "\tone"));
    ASSERT_TRUE(line_is(2, "\ttwo"));
    ASSERT_TRUE(line_is(3, "    tail"));

    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ((int)BRD_SEL_STREAM, (int)v.sel_mode);
    ASSERT_EQ(1, v.sel_row0);
    ASSERT_EQ(1, v.sel_col0);
    ASSERT_EQ(2, v.sel_row1);
    ASSERT_EQ(1, v.sel_col1);
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(1, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(1, "    one"));
    ASSERT_TRUE(line_is(2, "    two"));
    v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(4, v.sel_col0);
    ASSERT_EQ(4, v.sel_col1);
    ASSERT_EQ(2, v.caret_row);
    ASSERT_EQ(4, v.caret_col);
}

UTEST(Edit, ConvertIndentSelectionEndingAtCol0)
{
    ASSERT_TRUE(env_ensure());
    open_text("    a\r\n    b\r\n    c");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_set_wrap(g_edit, false);
    win_edit_debug_set_selection(g_edit, 0, 4, 2, 0);

    exec(BRED4CMD_CONVERT_TABS, false);
    ASSERT_TRUE(line_is(0, "\ta"));
    ASSERT_TRUE(line_is(1, "\tb"));
    ASSERT_TRUE(line_is(2, "    c"));
}

UTEST(Edit, ConvertIndentNoChangeIsNoop)
{
    ASSERT_TRUE(env_ensure());
    open_text("  a\r\n  b");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_set_wrap(g_edit, false);
    ASSERT_FALSE(brd_doc_can_undo(g_doc));

    exec(BRED4CMD_CONVERT_SPACES, false);
    ASSERT_FALSE(brd_doc_can_undo(g_doc));
    ASSERT_TRUE(line_is(0, "  a"));
    ASSERT_TRUE(line_is(1, "  b"));
}

UTEST(Edit, ConvertIndentWhitespaceOnlyRows)
{
    ASSERT_TRUE(env_ensure());
    open_text("      \r\n\t\r\n      x");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_set_wrap(g_edit, false);

    exec(BRED4CMD_CONVERT_TABS, false);
    ASSERT_TRUE(line_is(0, "\t  "));
    ASSERT_TRUE(line_is(1, "\t"));
    ASSERT_TRUE(line_is(2, "\t  x"));

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "      "));
    ASSERT_TRUE(line_is(1, "\t"));
    ASSERT_TRUE(line_is(2, "      x"));
}

UTEST(Edit, ConvertIndentBlockKeepsRectangle)
{
    ASSERT_TRUE(env_ensure());
    open_text("    aa\r\n    bb\r\n    cc");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_set_wrap(g_edit, false);
    win_edit_debug_set_block(g_edit, 0, 1, 2, 3);
    BrdView before = cur_view();
    ASSERT_EQ((int)BRD_SEL_BLOCK, (int)before.sel_mode);

    exec(BRED4CMD_CONVERT_TABS, false);
    ASSERT_TRUE(line_is(0, "\taa"));
    ASSERT_TRUE(line_is(1, "\tbb"));
    ASSERT_TRUE(line_is(2, "\tcc"));
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ((int)BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(before.blk_r0, v.blk_r0);
    ASSERT_EQ(before.blk_c0, v.blk_c0);
    ASSERT_EQ(before.blk_r1, v.blk_r1);
    ASSERT_EQ(before.blk_c1, v.blk_c1);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "    aa"));
    v = cur_view();
    ASSERT_EQ((int)BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(before.blk_c0, v.blk_c0);
    ASSERT_EQ(before.blk_c1, v.blk_c1);
}

UTEST(Edit, ConvertIndentKeepsVirtualCaret)
{
    ASSERT_TRUE(env_ensure());
    open_text("\tab\r\nq");
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_set_wrap(g_edit, false);
    win_edit_set_vspace(g_edit, true);
    exec(BRED4CMD_DOC_START, false);
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    BrdView before = cur_view();
    ASSERT_EQ(7, before.caret_cell);
    ASSERT_EQ(1, before.caret_voff);

    exec(BRED4CMD_CONVERT_SPACES, false);
    ASSERT_TRUE(line_is(0, "    ab"));
    BrdView v = cur_view();
    ASSERT_EQ(7, v.caret_cell);
    ASSERT_EQ(1, v.caret_voff);
    ASSERT_EQ(6, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "\tab"));
    win_edit_set_vspace(g_edit, false);
}

UTEST(Edit, ConvertIndentUnderWrap)
{
    ASSERT_TRUE(env_ensure());
    enum { FILL = 250 };
    char *text = (char *)malloc(2 + FILL + 14 + 1);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    memcpy(text + n, "\t\t", 2);
    n += 2;
    memset(text + n, 'a', FILL);
    n += FILL;
    memcpy(text + n, "\r\n\tsecond line", 14);
    n += 14;
    text[n] = 0;
    open_text(text);
    free(text);
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_set_wrap(g_edit, true);
    win_edit_debug_set_selection(g_edit, 0, 0, 1, 5);

    uint32_t w = 0;
    uint64_t rows_before = 0;
    win_edit_debug_wrap(g_edit, &w, &rows_before, NULL);
    ASSERT_TRUE(rows_before > 2);

    exec(BRED4CMD_CONVERT_SPACES, false);
    ASSERT_TRUE(line_is(1, "    second line"));
    BrdLineBytes lb = brd_doc_line_bytes(g_doc, 0);
    ASSERT_EQ(8 + FILL, (int)lb.len);
    ASSERT_TRUE(memcmp(lb.ptr, "        a", 9) == 0);
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(8, v.caret_col);
    ASSERT_EQ(8, v.sel_col1);

    uint64_t rows_after = 0;
    win_edit_debug_wrap(g_edit, &w, &rows_after, NULL);
    ASSERT_EQ((int64_t)rows_before, (int64_t)rows_after);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(1, "\tsecond line"));
    win_edit_set_wrap(g_edit, false);
}

UTEST(Edit, ConvertIndentEmptyDocIsNoop)
{
    ASSERT_TRUE(env_ensure());
    open_text("");
    win_edit_set_wrap(g_edit, false);
    ASSERT_FALSE(brd_doc_can_undo(g_doc));
    exec(BRED4CMD_CONVERT_TABS, false);
    ASSERT_FALSE(brd_doc_can_undo(g_doc));
    ASSERT_EQ(1, g_doc->line_count);
    ASSERT_TRUE(line_is(0, ""));
}

UTEST(Edit, TrimTrailingWholeDoc)
{
    ASSERT_TRUE(env_ensure());
    open_text("a  \r\nb\t \r\n   \r\nc");
    win_edit_set_wrap(g_edit, false);
    exec(BRED4CMD_DOC_START, false);

    exec(BRED4CMD_TRIM_TRAILING, false);
    ASSERT_TRUE(line_is(0, "a"));
    ASSERT_TRUE(line_is(1, "b"));
    ASSERT_TRUE(line_is(2, ""));
    ASSERT_TRUE(line_is(3, "c"));

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "a  "));
    ASSERT_TRUE(line_is(1, "b\t "));
    ASSERT_TRUE(line_is(2, "   "));
    ASSERT_FALSE(brd_doc_can_undo(g_doc));
    exec(BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, "a"));
}

UTEST(Edit, TrimTrailingSelection)
{
    ASSERT_TRUE(env_ensure());
    open_text("a  \r\nb  \r\nc  ");
    win_edit_set_wrap(g_edit, false);
    win_edit_debug_set_selection(g_edit, 0, 0, 1, 3);

    exec(BRED4CMD_TRIM_TRAILING, false);
    ASSERT_TRUE(line_is(0, "a"));
    ASSERT_TRUE(line_is(1, "b"));
    ASSERT_TRUE(line_is(2, "c  "));
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ(1, v.sel_row1);
    ASSERT_EQ(1, v.sel_col1);
    ASSERT_EQ(1, v.caret_row);
    ASSERT_EQ(1, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(1, "b  "));
    v = cur_view();
    ASSERT_EQ(3, v.sel_col1);
    ASSERT_EQ(3, v.caret_col);
}

UTEST(Edit, TrimTrailingBlockKeepsRectangle)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab  \r\ncd  \r\nef  ");
    win_edit_set_wrap(g_edit, false);
    win_edit_debug_set_block(g_edit, 0, 1, 2, 3);
    BrdView before = cur_view();
    ASSERT_EQ((int)BRD_SEL_BLOCK, (int)before.sel_mode);

    exec(BRED4CMD_TRIM_TRAILING, false);
    ASSERT_TRUE(line_is(0, "ab"));
    ASSERT_TRUE(line_is(1, "cd"));
    ASSERT_TRUE(line_is(2, "ef"));
    BrdView v = cur_view();
    ASSERT_TRUE(v.has_selection);
    ASSERT_EQ((int)BRD_SEL_BLOCK, (int)v.sel_mode);
    ASSERT_EQ(before.blk_r0, v.blk_r0);
    ASSERT_EQ(before.blk_c0, v.blk_c0);
    ASSERT_EQ(before.blk_r1, v.blk_r1);
    ASSERT_EQ(before.blk_c1, v.blk_c1);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "ab  "));
    v = cur_view();
    ASSERT_EQ((int)BRD_SEL_BLOCK, (int)v.sel_mode);
}

UTEST(Edit, TrimTrailingKeepsVirtualCaret)
{
    ASSERT_TRUE(env_ensure());
    open_text("ab   \r\nq");
    win_edit_set_wrap(g_edit, false);
    win_edit_set_vspace(g_edit, true);
    exec(BRED4CMD_DOC_START, false);
    exec(BRED4CMD_LINE_END, false);
    exec(BRED4CMD_CHAR_RIGHT, false);
    BrdView before = cur_view();
    ASSERT_EQ(6, before.caret_cell);
    ASSERT_EQ(1, before.caret_voff);

    exec(BRED4CMD_TRIM_TRAILING, false);
    ASSERT_TRUE(line_is(0, "ab"));
    BrdView v = cur_view();
    ASSERT_EQ(3, v.caret_cell);
    ASSERT_EQ(1, v.caret_voff);
    ASSERT_EQ(2, v.caret_col);

    exec(BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "ab   "));
    win_edit_set_vspace(g_edit, false);
}

UTEST(Edit, TrimTrailingNoChangeIsNoop)
{
    ASSERT_TRUE(env_ensure());
    open_text("a\r\nb");
    win_edit_set_wrap(g_edit, false);
    ASSERT_FALSE(brd_doc_can_undo(g_doc));

    exec(BRED4CMD_TRIM_TRAILING, false);
    ASSERT_FALSE(brd_doc_can_undo(g_doc));
    ASSERT_TRUE(line_is(0, "a"));
    ASSERT_TRUE(line_is(1, "b"));
}

UTEST(Edit, TrimTrailingUnderWrap)
{
    ASSERT_TRUE(env_ensure());
    enum { FILL = 250 };
    char *text = (char *)malloc(FILL + 10);
    ASSERT_TRUE(text != NULL);
    memset(text, 'a', FILL);
    memcpy(text + FILL, "     \r\n\tq", 10);
    open_text(text);
    free(text);
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_set_wrap(g_edit, true);
    exec(BRED4CMD_DOC_START, false);

    uint32_t w = 0;
    uint64_t rows_before = 0;
    win_edit_debug_wrap(g_edit, &w, &rows_before, NULL);
    ASSERT_TRUE(rows_before > 1);

    exec(BRED4CMD_TRIM_TRAILING, false);
    BrdLineBytes lb = brd_doc_line_bytes(g_doc, 0);
    ASSERT_EQ(FILL, (int)lb.len);
    uint64_t rows_after = 0;
    win_edit_debug_wrap(g_edit, &w, &rows_after, NULL);
    ASSERT_TRUE(rows_after >= 1);

    exec(BRED4CMD_UNDO, false);
    ASSERT_EQ(FILL + 5, (int)brd_doc_line_len(g_doc, 0));
    win_edit_set_wrap(g_edit, false);
}

UTEST(Edit, MegaConvertIndentCost)
{
    ASSERT_TRUE(env_ensure());
    enum { LINES = 200000 };
    size_t n = (size_t)LINES * 7;
    uint8_t *text = (uint8_t *)malloc(n);
    ASSERT_TRUE(text != NULL);
    size_t off = 0;
    for (int i = 0; i < LINES; i++) {
        memcpy(text + off, "    x\r\n", 7);
        off += 7;
    }

    doc_free();
    g_pool = flo_pool_create(64, test_vmem_ops());
    g_file = brd_file_from_mem(text, (uint32_t)n);   /* owns `text` */
    ASSERT_TRUE(g_file != NULL);
    g_doc = brd_doc_from_file(g_file, g_pool);
    ASSERT_TRUE(g_doc != NULL);
    brd_cells_recompute_max(g_doc);
    win_edit_set_doc(g_edit, g_doc);
    if (g_edit2) win_edit_set_doc(g_edit2, g_doc);
    brd_doc_set_tab_size(g_doc, 4);
    win_edit_set_wrap(g_edit, false);
    exec(BRED4CMD_DOC_START, false);

    double t0 = qpc_now();
    exec(BRED4CMD_CONVERT_TABS, false);
    double ms = qpc_ms_since(t0);
    printf("convert indent %d lines to tabs: %.1f ms\n", (int)LINES, ms);
    TIMING_ASSERT(ms < 400.0);
    ASSERT_TRUE(line_is(0, "\tx"));
    ASSERT_TRUE(line_is(LINES - 1, "\tx"));
}

UTEST(Edit, MegaTrimTrailingCost)
{
    ASSERT_TRUE(env_ensure());
    enum { LINES = 200000 };
    size_t n = (size_t)LINES * 6;              /* "x   \r\n" */
    uint8_t *text = (uint8_t *)malloc(n);
    ASSERT_TRUE(text != NULL);
    for (int i = 0; i < LINES; i++)
        memcpy(text + (size_t)i * 6, "x   \r\n", 6);

    doc_free();
    g_pool = flo_pool_create(64, test_vmem_ops());
    g_file = brd_file_from_mem(text, (uint32_t)n);   /* owns `text` */
    ASSERT_TRUE(g_file != NULL);
    g_doc = brd_doc_from_file(g_file, g_pool);
    ASSERT_TRUE(g_doc != NULL);
    brd_cells_recompute_max(g_doc);
    win_edit_set_doc(g_edit, g_doc);
    if (g_edit2) win_edit_set_doc(g_edit2, g_doc);
    win_edit_set_wrap(g_edit, false);
    exec(BRED4CMD_DOC_START, false);

    double t0 = qpc_now();
    exec(BRED4CMD_TRIM_TRAILING, false);
    double ms = qpc_ms_since(t0);
    printf("trim trailing whitespace %d lines: %.1f ms\n", (int)LINES, ms);
    TIMING_ASSERT(ms < 400.0);
    ASSERT_TRUE(line_is(0, "x"));
    ASSERT_TRUE(line_is(LINES - 1, "x"));
}

UTEST(Edit, MegaPasteConversionCost)
{
    ASSERT_TRUE(env_ensure());
    enum { LINES = 20000 };
    size_t doc_n = (size_t)LINES * 6;          /* "\tline\r\n" */
    uint8_t *doc_text = (uint8_t *)malloc(doc_n);
    ASSERT_TRUE(doc_text != NULL);
    for (int i = 0; i < LINES; i++)
        memcpy(doc_text + (size_t)i * 6, "\tline\r\n", 6);

    doc_free();
    g_pool = flo_pool_create(64, test_vmem_ops());
    g_file = brd_file_from_mem(doc_text, (uint32_t)doc_n);   /* owns it */
    ASSERT_TRUE(g_file != NULL);
    g_doc = brd_doc_from_file(g_file, g_pool);
    ASSERT_TRUE(g_doc != NULL);
    brd_cells_recompute_max(g_doc);
    win_edit_set_doc(g_edit, g_doc);
    if (g_edit2) win_edit_set_doc(g_edit2, g_doc);
    brd_doc_set_tab_size(g_doc, 4);
    brd_doc_set_indent_mode(g_doc, BRD_INDENT_AUTO);
    win_edit_set_wrap(g_edit, true);
    exec(BRED4CMD_DOC_START, false);

    size_t clip_n = (size_t)LINES * 9;         /* "    line\r\n" */
    uint8_t *clip = (uint8_t *)malloc(clip_n);
    ASSERT_TRUE(clip != NULL);
    for (int i = 0; i < LINES; i++)
        memcpy(clip + (size_t)i * 9, "    line\r\n", 9);
    win_edit_use_fake_clipboard(clip, (uint32_t)clip_n);
    free(clip);

    double t0 = qpc_now();
    exec(BRED4CMD_PASTE, false);
    double ms = qpc_ms_since(t0);
    printf("paste %d lines + indent conversion under wrap: %.1f ms\n",
           (int)LINES, ms);
    TIMING_ASSERT(ms < 300.0);
    ASSERT_TRUE(line_is(0, "\tline"));
    ASSERT_TRUE(line_is(LINES - 1, "\tline"));
    win_edit_set_wrap(g_edit, false);
}

UTEST(Edit, ClipPasteSizeGuard)
{
    ASSERT_TRUE(win_clip_paste_size_ok(100, 200));
    ASSERT_TRUE(win_clip_paste_size_ok((size_t)BRD_MAX_FILE_SIZE,
                                       (size_t)BRD_MAX_FILE_SIZE * 2));
    ASSERT_FALSE(win_clip_paste_size_ok((size_t)BRD_MAX_FILE_SIZE + 1,
                                        ((size_t)BRD_MAX_FILE_SIZE + 1)
                                            * 2));
    ASSERT_FALSE(win_clip_paste_size_ok(0, 0));
    ASSERT_FALSE(win_clip_paste_size_ok(10, 3));
}

UTEST(Edit, FindCollectCappedRange)
{
    ASSERT_TRUE(env_ensure());
    open_text("one two one one");

    BrdFindMatch *all = NULL;
    int32_t count = 0, total = 0;
    ASSERT_TRUE(win_edit_find_collect_capped(g_edit, (const uint8_t *)"one", 3,
                                             0, NULL, 2, &all, &count,
                                             &total));
    ASSERT_EQ(2, count);
    ASSERT_EQ(3, total);
    free(all);

    BrdFindRange range = { 0 };
    range.active = true;
    range.row0 = 0;
    range.col0 = 4;
    range.row1 = 0;
    range.col1 = 13;
    all = NULL;
    ASSERT_TRUE(win_edit_find_collect_capped(g_edit, (const uint8_t *)"one", 3,
                                             0, &range, 0, &all, &count,
                                             &total));
    ASSERT_EQ(1, count);
    ASSERT_EQ(1, total);
    free(all);
}

UTEST(Edit, FindCurrentClearedByEdit)
{
    ASSERT_TRUE(env_ensure());
    open_text("one two one");
    BrdFindOutcome o;
    ASSERT_TRUE(win_edit_find_next(g_edit, (const uint8_t *)"one", 3, 0, false,
                                   true, true, &o));
    ASSERT_TRUE(o.found);

    BrdFindMatch cur;
    ASSERT_TRUE(win_edit_find_current(g_edit, &cur));
    win_edit_debug_char(g_edit, L'x', false);
    ASSERT_FALSE(win_edit_find_current(g_edit, &cur));
}

UTEST(Edit, FindOverlaySetAndCleared)
{
    ASSERT_TRUE(env_ensure());
    open_text("one two");

    BrdFindMatch *m = (BrdFindMatch *)calloc(2, sizeof *m);
    ASSERT_TRUE(m != NULL);
    m[0].row = 0;
    m[0].col = 0;
    m[0].len = 3;
    m[0].end_row = 0;
    m[0].end_col = 3;
    m[1].row = 0;
    m[1].col = 8;
    m[1].len = 3;
    m[1].end_row = 0;
    m[1].end_col = 11;
    win_edit_set_find_matches(g_edit, m, 2, &m[0]);

    int32_t count = -1;
    BrdFindMatch cur;
    bool has = false;
    win_edit_debug_find_overlay(g_edit, &count, &cur, &has);
    ASSERT_EQ(2, count);
    ASSERT_TRUE(has);
    ASSERT_EQ(0u, cur.col);

    open_text("other");
    win_edit_debug_find_overlay(g_edit, &count, &cur, &has);
    ASSERT_EQ(0, count);
    ASSERT_FALSE(has);

    win_edit_set_find_matches(g_edit, NULL, 0, NULL);
}

UTEST(Edit, DocIdAndBytes)
{
    ASSERT_TRUE(env_ensure());
    open_text("abc");
    uint32_t id = win_edit_doc_id(g_edit);
    ASSERT_TRUE(id != 0);
    ASSERT_EQ(3u, win_edit_doc_text_bytes(g_edit));

    open_text("abcd");
    ASSERT_TRUE(win_edit_doc_id(g_edit) != id);
    ASSERT_EQ(4u, win_edit_doc_text_bytes(g_edit));
}

UTEST(Edit, SurrogatePairsClearOrphans)
{
    ASSERT_TRUE(env_ensure());
    ASSERT_TRUE(env_ensure());
    /* WM_CHAR with a lone surrogate is not delivered by USER32: drive the
     * real handler through the headless seam instead. */
    open_text_forced("", BRD_ENC_UTF8);
    win_edit_debug_char(g_edit, 0xD83D, false);
    win_edit_debug_char(g_edit, 0xDE00, false);
    ASSERT_TRUE(line_is(0, "\xF0\x9F\x98\x80"));

    /* a key press between the halves must drop the orphan, not join it */
    open_text_forced("", BRD_ENC_UTF8);
    win_edit_debug_char(g_edit, 0xD83D, false);
    SendMessageW(g_edit, WM_KEYDOWN, VK_LEFT, 0);
    win_edit_debug_char(g_edit, 0xDE00, false);
    win_edit_debug_char(g_edit, L'A', false);
    ASSERT_TRUE(line_is(0, "A"));

    /* Enter also clears it */
    open_text_forced("", BRD_ENC_UTF8);
    win_edit_debug_char(g_edit, 0xD83D, false);
    win_edit_debug_char(g_edit, L'\r', false);
    win_edit_debug_char(g_edit, L'B', false);
    ASSERT_TRUE(line_is(0, ""));
    ASSERT_TRUE(line_is(1, "B"));

    /* a second high surrogate replaces the first */
    open_text_forced("", BRD_ENC_UTF8);
    win_edit_debug_char(g_edit, 0xD83D, false);
    win_edit_debug_char(g_edit, 0xD83D, false);
    win_edit_debug_char(g_edit, 0xDE00, false);
    ASSERT_TRUE(line_is(0, "\xF0\x9F\x98\x80"));
}

/* Production install order: detach both panes, free the outgoing pair inside
 * the session, attach the new document. With the old freed BrdDoc still in a
 * pane, the synchronous SCAN_DONE from the first attach dereferences it. */
UTEST(Edit, DocSwapDetachesBeforeInstall)
{
    ASSERT_TRUE(env_ensure2());
    open_text("old line\n");

    static const char text[] = "k0=1\n";
    const size_t n = sizeof text - 1;
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    ASSERT_TRUE(buf != NULL);
    memcpy(buf, text, n);
    buf[n] = 0;
    buf[n + 1] = 0;
    FloPool *pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdFile *file = brd_file_from_mem(buf, (uint32_t)n);
    ASSERT_TRUE(file != NULL);
    BrdDoc *next = brd_doc_from_file(file, pool);
    ASSERT_TRUE(next != NULL);
    ASSERT_TRUE(brd_lex_attach(next, BRD_LANG_INI));
    brd_cells_recompute_max(next);
    const uint32_t next_id = next->doc_id;

    win_edit_set_doc(g_edit, NULL);
    win_edit_set_doc(g_edit2, NULL);
    doc_free();
    win_edit_set_doc(g_edit, next);
    win_edit_set_doc(g_edit2, next);

    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    ASSERT_EQ(next_id, win_edit_doc_id(g_edit));
    ASSERT_EQ(next_id, win_edit_doc_id(g_edit2));
    ASSERT_NEAR(1.0f, win_edit_debug_scan_mark(g_edit), 0.001f);
    ASSERT_NEAR(1.0f, win_edit_debug_scan_mark(g_edit2), 0.001f);

    g_file = file;
    g_pool = pool;
    g_doc = next;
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
    return asset_exit_code(rc);
}