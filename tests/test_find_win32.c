#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "utest.h"
#include "platform/win32/win_main_internal.h"
#include "platform/win32/win_find.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_edit_state.h"
#include "test_vmem.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <wchar.h>

#ifdef _DEBUG
#include <crtdbg.h>
static void crt_reports_to_stderr(void)
{
    for (int kind = _CRT_WARN; kind <= _CRT_ASSERT; kind++) {
        _CrtSetReportMode(kind, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR);
    }
}
#endif

/*
 * tests/test_find_win32.c — the find/replace widget without the frame.
 *
 * The widget is driven through its test seams (pattern text, command
 * execution, counter/history readers) over real edit panes; the frame's
 * own policy (Ctrl+F/F3/Esc routing) is covered by manual acceptance.
 * Covers prefill, next/prev + counter, wrap, case/word toggles, replace
 * one/all with the confirmation stub, per-pane match independence and
 * history/options surviving a widget restart (in-memory prefs service;
 * the file-backed store is covered by test_find_store_win32).
 */

/* ── the frame-owned globals the widget module links against ─────────── */

HWND g_panes[2];

static HWND test_pane_source(int index)
{
    return (index >= 0 && index < 2) ? g_panes[index] : NULL;
}

static UINT test_dpi_source(void) { return g_dpi; }
static HINSTANCE test_instance_source(void) { return g_inst; }
HWND g_main;
HWND g_active_pane;
HINSTANCE g_inst;
UINT g_dpi;
static int g_dlg_answer = 1;
static unsigned g_dlg_calls;
static bool g_dlg_reenter;
static bool g_dlg_widget_enabled_seen = true;

static BrdFindPrefs g_find_saved;
static bool g_find_saved_valid;

static bool test_prefs_load(BrdFindPrefs *out)
{
    if (g_find_saved_valid) *out = g_find_saved;
    else brd_find_prefs_init(out);
    return g_find_saved_valid;
}

static bool test_prefs_save(const BrdFindPrefs *in)
{
    g_find_saved = *in;
    g_find_saved_valid = true;
    return true;
}

int dlg_buttons(PCWSTR icon, const WCHAR *instruction, const WCHAR *content,
                const TASKDIALOG_BUTTON *btns, UINT n, int default_id,
                int cancel_id)
{
    (void)icon;
    (void)instruction;
    (void)content;
    (void)btns;
    (void)n;
    (void)default_id;
    (void)cancel_id;
    g_dlg_calls++;
    if (g_dlg_reenter) {
        /* A click on the widget while the modal dialog is up. */
        g_dlg_reenter = false;
        g_dlg_widget_enabled_seen = win_find_debug_widget_enabled();
        win_find_debug_exec(WIN_FIND_CMD_REPLACE_ALL);
    }
    /* The real dialog takes focus; the widget must take it back. */
    win_find_debug_clear_focus();
    return g_dlg_answer;
}

/* ── environment ─────────────────────────────────────────────────────── */

static HWND g_parent;
static HWND g_edit, g_edit2;
FloPool *g_pool;
static BrdFile *g_file;
static BrdDoc *g_doc;

static LRESULT CALLBACK parent_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == BRED4WM_DOC_CHANGED) {
        HWND src = (HWND)wp;
        for (int i = 0; i < 2; i++)
            if (g_panes[i] && g_panes[i] != src)
                SendMessageW(g_panes[i], BRED4WM_DOC_APPLY, 0, lp);
        win_find_on_doc_changed();
        return 0;
    }
    if (m == BRED4WM_SCAN_PUBLISHED) {
        for (int i = 0; i < 2; i++)
            if (g_panes[i])
                SendMessageW(g_panes[i], BRED4WM_SCAN_PUBLISHED, 0, 0);
        return 0;
    }
    if (m == BRED4WM_PANE_FOCUSED) {
        g_active_pane = (HWND)wp;
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static bool env_ensure(void)
{
    static bool done;
    if (done && g_parent) return true;

    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!win_edit_register(inst)) return false;

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize        = sizeof wc;
    wc.lpfnWndProc   = parent_proc;
    wc.hInstance     = inst;
    wc.lpszClassName = L"Bred4FindTestParent";
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;

    g_parent = CreateWindowExW(0, L"Bred4FindTestParent", L"t",
                               WS_OVERLAPPED, 0, 0, 1240, 640,
                               NULL, NULL, inst, NULL);
    if (!g_parent) return false;

    g_inst = inst;
    g_dpi = 96;
    g_main = g_parent;
    g_edit  = win_edit_create(g_parent, inst);
    g_edit2 = win_edit_create(g_parent, inst);
    if (!g_edit || !g_edit2) return false;
    g_panes[0] = g_edit;
    g_panes[1] = g_edit2;
    g_active_pane = g_edit;
    win_find_set_services(&(WinFindServices){
        .pane           = test_pane_source,
        .dpi            = test_dpi_source,
        .instance       = test_instance_source,
        .prefs_load     = test_prefs_load,
        .prefs_save     = test_prefs_save,
        .dialog_buttons = dlg_buttons,
    });

    win_edit_set_headless(g_edit, true);
    win_edit_set_headless(g_edit2, true);
    MoveWindow(g_edit, 0, 0, 1184, 320, TRUE);
    SendMessageW(g_edit, WM_SIZE, 0, MAKELPARAM(1184, 320));
    MoveWindow(g_edit2, 0, 320, 1184, 320, TRUE);
    SendMessageW(g_edit2, WM_SIZE, 0, MAKELPARAM(1184, 320));
    win_edit_set_pane_index(g_edit, 0);
    win_edit_set_pane_index(g_edit2, 1);
    done = true;
    return true;
}

static void doc_free(void)
{
    if (g_doc) brd_doc_close(g_doc);
    if (g_file) brd_file_close(g_file);
    if (g_pool) flo_pool_destroy(g_pool);
    g_doc = NULL;
    g_file = NULL;
    g_pool = NULL;
}

static void open_text(const char *utf8)
{
    doc_free();
    size_t n = strlen(utf8);
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    memcpy(buf, utf8, n);
    buf[n] = 0;
    buf[n + 1] = 0;
    g_pool = flo_pool_create(8, test_vmem_ops());
    g_file = brd_file_from_mem(buf, (uint32_t)n);
    g_doc  = brd_doc_from_file(g_file, g_pool);
    win_edit_set_doc(g_edit, g_doc);
    win_edit_set_doc(g_edit2, g_doc);
}

static bool line_is(int row, const char *expect)
{
    BrdLineBytes lb = brd_doc_line_bytes(g_doc, row);
    size_t elen = strlen(expect);
    if (elen == 0) return lb.len == 0;
    return lb.len == elen && lb.ptr && memcmp(lb.ptr, expect, elen) == 0;
}

static void cur_view_p(HWND pane, BrdView *out)
{
    win_edit_debug_view(pane, out);
}

/* ── fixture: temp settings directory + widget lifecycle ─────────────── */

static void remove_tree(const WCHAR *dir)
{
    WCHAR pattern[MAX_PATH];
    if (swprintf(pattern, MAX_PATH, L"%ls\\*", dir) > 0) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pattern, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0
                    || wcscmp(fd.cFileName, L"..") == 0)
                    continue;
                WCHAR path[MAX_PATH];
                if (swprintf(path, MAX_PATH, L"%ls\\%ls", dir,
                             fd.cFileName) > 0)
                    DeleteFileW(path);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    RemoveDirectoryW(dir);
}

struct FindFixture { WCHAR dir[MAX_PATH]; };

UTEST_F_SETUP(FindFixture)
{
    WCHAR tmp[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    ASSERT_TRUE(n > 0 && n < MAX_PATH);

    static unsigned seq;
    int k = swprintf(utest_fixture->dir, MAX_PATH, L"%lsbred4_find_%lu_%u",
                     tmp, (unsigned long)GetCurrentProcessId(), ++seq);
    ASSERT_TRUE(k > 0 && k < MAX_PATH);
    if (!CreateDirectoryW(utest_fixture->dir, NULL))
        ASSERT_EQ((DWORD)ERROR_ALREADY_EXISTS, GetLastError());
    ASSERT_TRUE(SetEnvironmentVariableW(BRED4_SETTINGS_DIR_ENV,
                                        utest_fixture->dir));

    ASSERT_TRUE(env_ensure());
    /* The legacy cases drive the Enter flow; the fresh-prefs default
     * (live on) is covered by the Live* cases below. */
    brd_find_prefs_init(&g_find_saved);
    g_find_saved.flags &= ~BRD_FIND_PREF_LIVE;
    g_find_saved_valid = true;
    win_find_set_headless(true);
    ASSERT_TRUE(win_find_init(g_main, g_inst));
    win_find_set_avoid_occlusion(false);
}

UTEST_F_TEARDOWN(FindFixture)
{
    (void)utest_result;
    win_find_destroy();
    brd_find_prefs_init(&g_find_saved);
    g_find_saved_valid = false;
    SetEnvironmentVariableW(BRED4_SETTINGS_DIR_ENV, NULL);
    remove_tree(utest_fixture->dir);
    doc_free();
}

/* Defaults from the core model: wrap and search-as-you-type on. Must be
 * called before the first win_find_open of a test (prefs load is lazy). */
static void prefs_live_on(void)
{
    brd_find_prefs_init(&g_find_saved);
    g_find_saved_valid = true;
}

/* ── tests ───────────────────────────────────────────────────────────── */

UTEST_F(FindFixture, HeadlessOpenNeverShowsThePopup)
{
    (void)utest_fixture;
    open_text("alpha");
    ASSERT_TRUE(win_find_debug_popup_noactivate());
    ASSERT_FALSE(win_find_debug_visible());
    win_find_open(g_edit, false);
    ASSERT_TRUE(win_find_is_open());
    ASSERT_FALSE(win_find_debug_visible());
    win_find_close();
    ASSERT_FALSE(win_find_debug_visible());
}

UTEST_F(FindFixture, OpenPrefillsFromSelectionOrWord)
{
    (void)utest_fixture;
    open_text("alpha beta gamma");
    win_edit_debug_set_selection(g_edit, 0, 6, 0, 10);   /* "beta" */
    win_find_open(g_edit, false);
    ASSERT_TRUE(win_find_is_open());

    WCHAR f[64] = L"", r[64] = L"";
    win_find_debug_text(f, 64, r, 64);
    ASSERT_TRUE(wcscmp(f, L"beta") == 0);

    win_find_close();
    ASSERT_FALSE(win_find_is_open());

    /* no selection: the word under the caret */
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);
    win_find_debug_text(f, 64, r, 64);
    ASSERT_TRUE(wcscmp(f, L"alpha") == 0);

    win_find_debug_exec(WIN_FIND_CMD_ESCAPE);
    ASSERT_FALSE(win_find_is_open());
}

UTEST_F(FindFixture, FindNextCounterAndLoopToggle)
{
    (void)utest_fixture;
    open_text("alpha beta alpha");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"alpha", L"");
    win_toast_test_reset();

    WCHAR c[64];
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);
    BrdView v;
    cur_view_p(g_edit, &v);
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(5, v.sel_col1);
    ASSERT_EQ(5, v.caret_col);

    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"2 of 2") == 0);

    /* loop is on by default: the next match wraps to the top */
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);
    ASSERT_EQ(0u, win_toast_test_count());

    /* with wrap off the edge stops on the last match */
    win_find_debug_exec(WIN_FIND_CMD_NEXT);          /* 2 of 2 */
    win_find_debug_exec(WIN_FIND_CMD_TOGGLE_WRAP);
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"2 of 2") == 0);
    ASSERT_EQ(1u, win_toast_test_count());
    ASSERT_TRUE(wcscmp(win_toast_test_last_text(), L"No more matches.") == 0);
    cur_view_p(g_edit, &v);
    ASSERT_EQ(16, v.caret_col);
}

UTEST_F(FindFixture, WrapOnByDefaultAndToggle)
{
    (void)utest_fixture;
    open_text("alpha beta alpha");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"alpha", L"");

    WCHAR c[64];
    win_find_debug_exec(WIN_FIND_CMD_NEXT);          /* 1 of 2 */
    win_find_debug_exec(WIN_FIND_CMD_NEXT);          /* 2 of 2 */

    /* default: loop on, next wraps to the first match */
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);
    BrdView v;
    cur_view_p(g_edit, &v);
    ASSERT_EQ(0, v.caret_row);

    /* toggled off: from 1 of 2 one step reaches 2 of 2, the next stops */
    win_find_debug_exec(WIN_FIND_CMD_TOGGLE_WRAP);
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"2 of 2") == 0);

    /* back on: from 2 of 2 the next wraps to 1 of 2 */
    win_find_debug_exec(WIN_FIND_CMD_TOGGLE_WRAP);
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);
}

UTEST_F(FindFixture, CaseAndWordTogglesReevaluate)
{
    (void)utest_fixture;
    open_text("alpha ALPHA alphabet");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"alpha", L"");

    WCHAR c[64];
    win_find_debug_exec(WIN_FIND_CMD_TOGGLE_CASE);   /* case-sensitive */
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);

    win_find_debug_exec(WIN_FIND_CMD_TOGGLE_WORD);   /* + whole word */
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 1") == 0);

    win_find_debug_exec(WIN_FIND_CMD_TOGGLE_CASE);   /* whole word only */
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);   /* alpha + ALPHA */
}

UTEST_F(FindFixture, ReplaceOneAndUndo)
{
    (void)utest_fixture;
    open_text("alpha beta");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"alpha", L"X");

    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ONE);
    ASSERT_TRUE(line_is(0, "X beta"));

    win_edit_exec_command(g_edit, BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "alpha beta"));
    win_edit_exec_command(g_edit, BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, "X beta"));
}

UTEST_F(FindFixture, ReplaceAllHonorsConfirmationAndUndo)
{
    (void)utest_fixture;
    char src[128] = { 0 };
    char want[192] = { 0 };
    size_t so = 0, wo = 0;
    for (int i = 0; i < 20; i++) {
        so += (size_t)snprintf(src + so, sizeof src - so, "%s", i ? " a" : "a");
        wo += (size_t)snprintf(want + wo, sizeof want - wo, "%s",
                               i ? " bb" : "bb");
    }
    open_text(src);
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"a", L"bb");

    g_dlg_calls = 0;
    g_dlg_answer = 2;   /* Cancel */
    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ALL);
    ASSERT_EQ(1u, g_dlg_calls);
    ASSERT_TRUE(line_is(0, src));
    ASSERT_TRUE(win_find_debug_focus_find_field());

    g_dlg_answer = 1;   /* Replace */
    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ALL);
    ASSERT_EQ(2u, g_dlg_calls);
    ASSERT_TRUE(line_is(0, want));
    ASSERT_TRUE(win_find_debug_focus_find_field());

    WCHAR c[64];
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"No results") == 0);
    ASSERT_TRUE(wcscmp(win_toast_test_last_text(),
                       L"Replaced 20 occurrence(s).") == 0);

    win_edit_exec_command(g_edit, BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, src));
    win_edit_exec_command(g_edit, BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, want));
}

/* The confirmation dialog is modal to the frame, but the widget popup is
 * only owned by it: a second Replace All from the popup before the first
 * dialog closes must be refused. */
UTEST_F(FindFixture, ReplaceAllConfirmIgnoresReentry)
{
    (void)utest_fixture;
    char src[128] = { 0 };
    char want[192] = { 0 };
    size_t so = 0, wo = 0;
    for (int i = 0; i < 20; i++) {
        so += (size_t)snprintf(src + so, sizeof src - so, "%s",
                               i ? " a" : "a");
        wo += (size_t)snprintf(want + wo, sizeof want - wo, "%s",
                               i ? " bb" : "bb");
    }
    open_text(src);
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"a", L"bb");

    g_dlg_calls = 0;
    g_dlg_answer = 2;   /* Cancel */
    g_dlg_reenter = true;
    g_dlg_widget_enabled_seen = true;
    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ALL);
    ASSERT_EQ(1u, g_dlg_calls);
    ASSERT_FALSE(g_dlg_widget_enabled_seen);
    ASSERT_TRUE(line_is(0, src));
    ASSERT_TRUE(win_find_debug_widget_enabled());
    ASSERT_TRUE(win_find_debug_focus_find_field());

    g_dlg_reenter = false;
    g_dlg_answer = 1;   /* Replace */
    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ALL);
    ASSERT_EQ(2u, g_dlg_calls);
    ASSERT_TRUE(line_is(0, want));
}

/* Below REPLACE_ALL_CONFIRM_MIN the dialog would only add friction. */
UTEST_F(FindFixture, ReplaceAllSmallSkipsConfirmation)
{
    (void)utest_fixture;
    open_text("a a a");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"a", L"bb");

    g_dlg_calls = 0;
    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ALL);
    ASSERT_EQ(0u, g_dlg_calls);
    ASSERT_TRUE(line_is(0, "bb bb bb"));
    ASSERT_TRUE(win_find_debug_focus_find_field());
    ASSERT_TRUE(wcscmp(win_toast_test_last_text(),
                       L"Replaced 3 occurrence(s).") == 0);

    win_edit_exec_command(g_edit, BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "a a a"));
}

UTEST_F(FindFixture, PerPaneMatchStateIsIndependent)
{
    (void)utest_fixture;
    open_text("a b a");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"a", L"");

    WCHAR c[64];
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);

    /* the sibling never searched: its own counter cache is empty */
    win_find_set_pane(g_edit2);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"\u2014") == 0);

    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);
    BrdView v;
    cur_view_p(g_edit2, &v);
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(1, v.sel_col1);

    /* back to the first pane: its own match is still current */
    win_find_set_pane(g_edit);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);
}

UTEST_F(FindFixture, UnknownStateShowsDashNotNoResults)
{
    (void)utest_fixture;
    open_text("alpha alpha");
    win_find_open(g_edit, false);

    /* a real search first: the counter path works */
    win_find_debug_set_text(L"alpha", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    WCHAR c[64] = L"";
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);

    /* an empty pattern is "unknown", not "no results" */
    win_find_debug_set_text(L"", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"\u2014") == 0);

    /* a collect failure is "unknown" too; the seam is one-shot */
    win_find_debug_set_text(L"alpha", L"z");
    brd_search_debug_fail_collect_once();
    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ALL);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"\u2014") == 0);
    ASSERT_TRUE(line_is(0, "alpha alpha"));

    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ALL);
    ASSERT_TRUE(line_is(0, "z z"));
}

UTEST_F(FindFixture, PartialInitFailureIsCleanedUp)
{
    (void)utest_fixture;
    win_find_destroy();
    win_find_set_headless(true);
    ASSERT_FALSE(win_find_debug_widget_alive());

    /* the failed build must not leave a popup or a font behind: a retry
     * starts from a clean slate and a fresh handle set */
    win_find_debug_fail_init_once();
    ASSERT_FALSE(win_find_init(g_main, g_inst));
    ASSERT_FALSE(win_find_debug_widget_alive());

    ASSERT_TRUE(win_find_init(g_main, g_inst));
    ASSERT_TRUE(win_find_debug_widget_alive());
    ASSERT_TRUE(win_find_debug_popup_noactivate());
}

UTEST_F(FindFixture, HistoryAndOptionsSurviveRestart)
{
    (void)utest_fixture;
    open_text("alpha");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"zzz", L"qqq");
    win_find_debug_exec(WIN_FIND_CMD_TOGGLE_CASE);   /* search runs */
    win_find_debug_exec(WIN_FIND_CMD_TOGGLE_WRAP);
    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ONE);   /* replace text kept */
    win_find_close();                                 /* writes settings */

    /* a "new process": drop the widget; the in-memory store survives */
    win_find_destroy();
    win_find_set_headless(true);
    ASSERT_TRUE(win_find_init(g_main, g_inst));

    /* history loads with the first open */
    win_find_open(g_edit, false);
    WCHAR h[256];
    ASSERT_TRUE(win_find_debug_hist(0, 0, h, 256) > 0);
    ASSERT_TRUE(wcscmp(h, L"zzz") == 0);
    ASSERT_TRUE(win_find_debug_hist(1, 0, h, 256) > 0);
    ASSERT_TRUE(wcscmp(h, L"qqq") == 0);

    /* the replacement field starts empty even though its history exists */
    WCHAR f2[64] = L"x", r2[64] = L"x";
    win_find_debug_text(f2, 64, r2, 64);
    ASSERT_TRUE(r2[0] == 0);

    /* case option persisted: "ALPHA" has no case-sensitive match */
    win_find_debug_set_text(L"ALPHA", L"");
    win_toast_test_reset();
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(1u, win_toast_test_count());
    ASSERT_TRUE(wcscmp(win_toast_test_last_text(),
                       L"No matches found.") == 0);

    /* wrap option persisted too: toggling case off finds via the start */
    win_find_debug_exec(WIN_FIND_CMD_TOGGLE_CASE);
    WCHAR c[64];
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 1") == 0);

    /* the saved wrap-off survived: the edge stops with a toast */
    win_toast_test_reset();
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(1u, win_toast_test_count());
    ASSERT_TRUE(wcscmp(win_toast_test_last_text(), L"No more matches.") == 0);
}

UTEST_F(FindFixture, HistoryListUpdatesWithoutReopen)
{
    (void)utest_fixture;
    open_text("alpha");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"fish", L"");

    /* the search executes (and finds nothing) -> history entry appears in
     * the dropdown right away, without closing and reopening the widget */
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(1, win_find_debug_combo_count(0));
    WCHAR item[64];
    ASSERT_TRUE(win_find_debug_combo_item(0, 0, item, 64) > 0);
    ASSERT_TRUE(wcscmp(item, L"fish") == 0);

    /* clearing the edit keeps the dropdown entry */
    win_find_debug_set_text(L"", NULL);
    ASSERT_EQ(1, win_find_debug_combo_count(0));
    ASSERT_TRUE(win_find_debug_combo_item(0, 0, item, 64) > 0);
    ASSERT_TRUE(wcscmp(item, L"fish") == 0);

    /* the newest term goes to the top */
    win_find_debug_set_text(L"alp", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(2, win_find_debug_combo_count(0));
    ASSERT_TRUE(win_find_debug_combo_item(0, 0, item, 64) > 0);
    ASSERT_TRUE(wcscmp(item, L"alp") == 0);
}

UTEST_F(FindFixture, SingleOrdinaryCharNotRemembered)
{
    (void)utest_fixture;
    open_text("abc");
    win_find_open(g_edit, false);
    WCHAR item[64];

    /* one ordinary letter/digit/space is not stored */
    win_find_debug_set_text(L"a", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(0, win_find_debug_combo_count(0));
    ASSERT_EQ(0, win_find_debug_hist(0, 0, item, 64));

    /* two characters are */
    win_find_debug_set_text(L"ab", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(1, win_find_debug_combo_count(0));
    ASSERT_TRUE(win_find_debug_combo_item(0, 0, item, 64) > 0);
    ASSERT_TRUE(wcscmp(item, L"ab") == 0);

    /* a single punctuation character may be a real query */
    win_find_debug_set_text(L";", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(2, win_find_debug_combo_count(0));
    ASSERT_TRUE(win_find_debug_combo_item(0, 0, item, 64) > 0);
    ASSERT_TRUE(wcscmp(item, L";") == 0);
}

UTEST_F(FindFixture, NoPatternOpensFromRepeat)
{
    (void)utest_fixture;
    open_text("alpha");
    ASSERT_FALSE(win_find_is_open());
    win_find_repeat(g_edit, false);      /* no pattern yet: opens */
    ASSERT_TRUE(win_find_is_open());
    WCHAR f[64] = L"", r[64] = L"";
    win_find_debug_text(f, 64, r, 64);
    ASSERT_TRUE(wcscmp(f, L"alpha") == 0);   /* prefill from the word */
}

/* Build a line of 'x' with `word` starting at cell `col`. */
static void line_with_word(char *out, int cap, int col, const char *word)
{
    int n = col;
    int wl = (int)strlen(word);
    if (n + wl + 1 > cap) n = cap - wl - 1;
    if (n < 0) n = 0;
    memset(out, 'x', (size_t)n);
    memcpy(out + n, word, (size_t)wl + 1);
}

static bool rects_intersect(const RECT *a, const RECT *b)
{
    return a->left < b->right && b->left < a->right
        && a->top < b->bottom && b->top < a->bottom;
}

UTEST_F(FindFixture, WidgetMovesOffMatchAtTopRight)
{
    (void)utest_fixture;
    win_find_set_avoid_occlusion(true);
    char line[160], text[224];
    line_with_word(line, (int)sizeof line, 100, "needle");
    snprintf(text, sizeof text, "%s\nsecond\nthird\n", line);
    open_text(text);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"needle", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);

    /* a short document cannot be scrolled: the widget itself must yield */
    ASSERT_EQ(WIN_FIND_CORNER_BOTTOM_RIGHT, win_find_debug_corner());
    RECT wr, mr;
    ASSERT_TRUE(win_find_debug_rect(&wr));
    ASSERT_TRUE(win_edit_match_rect(g_edit, &mr));
    ASSERT_FALSE(rects_intersect(&wr, &mr));
}

UTEST_F(FindFixture, WidgetMovesOffBackwardLongMatch)
{
    (void)utest_fixture;
    win_find_set_avoid_occlusion(true);
    static char line[260];
    memset(line, 'x', 100);
    memset(line + 100, 'y', 80);
    line[180] = 0;
    open_text(line);

    /* the anchor is the match end, the caret its start: the box must cover
     * the whole span, not a point at the anchor */
    win_edit_debug_set_selection(g_edit, 0, 180, 0, 180);
    win_find_open(g_edit, false);
    WCHAR pat[81];
    for (int i = 0; i < 80; i++) pat[i] = L'y';
    pat[80] = 0;
    win_find_debug_set_text(pat, L"");
    win_find_debug_exec(WIN_FIND_CMD_PREV);

    ASSERT_EQ(WIN_FIND_CORNER_BOTTOM_RIGHT, win_find_debug_corner());
    RECT wr, mr;
    ASSERT_TRUE(win_find_debug_rect(&wr));
    ASSERT_TRUE(win_edit_match_rect(g_edit, &mr));
    ASSERT_FALSE(rects_intersect(&wr, &mr));
}

UTEST_F(FindFixture, WidgetStaysWhenMatchLeftOfIt)
{
    (void)utest_fixture;
    win_find_set_avoid_occlusion(true);
    open_text("needle beta gamma");

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"needle", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);

    ASSERT_EQ(WIN_FIND_CORNER_TOP_RIGHT, win_find_debug_corner());
    RECT wr, mr;
    ASSERT_TRUE(win_find_debug_rect(&wr));
    ASSERT_TRUE(win_edit_match_rect(g_edit, &mr));
    ASSERT_FALSE(rects_intersect(&wr, &mr));
}

UTEST_F(FindFixture, WidgetStaysWhenMatchBelowIt)
{
    (void)utest_fixture;
    win_find_set_avoid_occlusion(true);
    char line[160], text[320];
    line_with_word(line, (int)sizeof line, 100, "needle");
    snprintf(text, sizeof text, "l0\nl1\nl2\nl3\nl4\n%s\n", line);
    open_text(text);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"needle", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);

    ASSERT_EQ(WIN_FIND_CORNER_TOP_RIGHT, win_find_debug_corner());
    RECT wr, mr;
    ASSERT_TRUE(win_find_debug_rect(&wr));
    ASSERT_TRUE(win_edit_match_rect(g_edit, &mr));
    ASSERT_FALSE(rects_intersect(&wr, &mr));
}

UTEST_F(FindFixture, WidgetMovesOffWrappedMatchAtTopRight)
{
    (void)utest_fixture;
    win_find_set_avoid_occlusion(true);
    char line[200];
    line_with_word(line, (int)sizeof line, 120, "needle");
    open_text(line);
    win_edit_set_wrap(g_edit, true);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"needle", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);

    ASSERT_EQ(WIN_FIND_CORNER_BOTTOM_RIGHT, win_find_debug_corner());
    RECT wr, mr;
    ASSERT_TRUE(win_find_debug_rect(&wr));
    ASSERT_TRUE(win_edit_match_rect(g_edit, &mr));
    ASSERT_FALSE(rects_intersect(&wr, &mr));

    win_edit_set_wrap(g_edit, false);
}

UTEST_F(FindFixture, WidgetMovesOffMatchAfterPaneSwitch)
{
    (void)utest_fixture;
    win_find_set_avoid_occlusion(true);
    char line[160], text[224];
    line_with_word(line, (int)sizeof line, 100, "target");
    snprintf(text, sizeof text, "needle\n%s\n", line);
    open_text(text);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"needle", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(WIN_FIND_CORNER_TOP_RIGHT, win_find_debug_corner());

    /* the sibling's current match sits under the same corner */
    win_edit_debug_set_selection(g_edit2, 1, 100, 1, 106);
    win_find_set_pane(g_edit2);

    ASSERT_EQ(WIN_FIND_CORNER_BOTTOM_RIGHT, win_find_debug_corner());
    RECT wr, mr;
    ASSERT_TRUE(win_find_debug_rect(&wr));
    ASSERT_TRUE(win_edit_match_rect(g_edit2, &mr));
    ASSERT_FALSE(rects_intersect(&wr, &mr));
}

UTEST_F(FindFixture, ExpandedWidgetHeightIsAccountedFor)
{
    (void)utest_fixture;
    win_find_set_avoid_occlusion(true);
    char line[160], text[320];
    line_with_word(line, (int)sizeof line, 100, "needle");
    snprintf(text, sizeof text, "l0\nl1\nl2\n%s\nl4\n", line);
    open_text(text);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, true);            /* replace row: 76 DIP */
    win_find_debug_set_text(L"needle", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);

    /* the match is below the collapsed 40 DIP box but under the expanded one */
    ASSERT_EQ(WIN_FIND_CORNER_BOTTOM_RIGHT, win_find_debug_corner());
    RECT wr, mr;
    ASSERT_TRUE(win_find_debug_rect(&wr));
    ASSERT_TRUE(win_edit_match_rect(g_edit, &mr));
    ASSERT_FALSE(rects_intersect(&wr, &mr));
}

UTEST_F(FindFixture, FindOpenCollapsesReplaceRow)
{
    (void)utest_fixture;
    open_text("alpha beta gamma");
    RECT r;

    /* Ctrl+H: expanded */
    win_find_open(g_edit, true);
    ASSERT_TRUE(win_find_debug_rect(&r));
    int expanded = r.bottom - r.top;
    ASSERT_TRUE(expanded > 0);

    /* Ctrl+F while open: back to the collapsed widget */
    win_find_open(g_edit, false);
    ASSERT_TRUE(win_find_debug_rect(&r));
    ASSERT_TRUE((r.bottom - r.top) < expanded);

    /* the chevron expands; closing and Ctrl+F still starts collapsed */
    win_find_debug_exec(WIN_FIND_CMD_TOGGLE_EXPAND);
    ASSERT_TRUE(win_find_debug_rect(&r));
    ASSERT_EQ(expanded, r.bottom - r.top);
    win_find_close();
    win_find_open(g_edit, false);
    ASSERT_TRUE(win_find_debug_rect(&r));
    ASSERT_TRUE((r.bottom - r.top) < expanded);
}

UTEST_F(FindFixture, CloseButtonClosesWidget)
{
    (void)utest_fixture;
    open_text("alpha beta gamma");
    win_find_open(g_edit, false);
    ASSERT_TRUE(win_find_is_open());

    win_find_debug_exec(WIN_FIND_CMD_CLOSE);
    ASSERT_FALSE(win_find_is_open());
}

UTEST_F(FindFixture, WmCloseHidesAndReopens)
{
    (void)utest_fixture;
    open_text("alpha beta gamma");
    win_find_open(g_edit, false);
    HWND popup = win_find_debug_popup();
    ASSERT_TRUE(popup != NULL);

    SendMessageW(popup, WM_CLOSE, 0, 0);
    ASSERT_FALSE(win_find_is_open());
    ASSERT_TRUE(win_find_debug_widget_alive());
    ASSERT_TRUE(win_find_debug_popup() == popup);

    win_find_open(g_edit, false);
    ASSERT_TRUE(win_find_is_open());
    ASSERT_TRUE(win_find_debug_popup() == popup);
}

UTEST_F(FindFixture, SysCommandCloseHidesWidget)
{
    (void)utest_fixture;
    open_text("alpha beta gamma");
    win_find_open(g_edit, false);
    HWND popup = win_find_debug_popup();
    ASSERT_TRUE(popup != NULL);

    SendMessageW(popup, WM_SYSCOMMAND, SC_CLOSE, 0);
    ASSERT_FALSE(win_find_is_open());
    ASSERT_TRUE(win_find_debug_widget_alive());
}

UTEST_F(FindFixture, ExternalDestroyRecreates)
{
    (void)utest_fixture;
    open_text("alpha beta gamma");
    win_find_open(g_edit, false);
    HWND popup = win_find_debug_popup();
    ASSERT_TRUE(popup != NULL);

    DestroyWindow(popup);
    ASSERT_TRUE(win_find_debug_popup() == NULL);
    ASSERT_FALSE(win_find_is_open());
    ASSERT_FALSE(win_find_debug_widget_alive());

    win_find_open(g_edit, false);
    ASSERT_TRUE(win_find_is_open());
    ASSERT_TRUE(win_find_debug_popup() != NULL);
    ASSERT_TRUE(win_find_debug_widget_alive());
}

UTEST_F(FindFixture, WidgetDimsWhenFocusLeaves)
{
    (void)utest_fixture;
    open_text("alpha beta gamma");
    win_find_open(g_edit, false);
    ASSERT_EQ(255, win_find_debug_alpha());

    /* the pane took the focus (frame -> win_find_set_pane path) */
    win_edit_debug_focus(g_edit, true);
    win_find_set_pane(g_edit);
    ASSERT_EQ(191, win_find_debug_alpha());

    /* reopening moves the focus back into the widget */
    win_find_open(g_edit, false);
    ASSERT_EQ(255, win_find_debug_alpha());
}

/* ── search-as-you-type ───────────────────────────────────────────────── */

UTEST_F(FindFixture, LiveIsOnForFreshPrefs)
{
    (void)utest_fixture;
    g_find_saved_valid = false;
    open_text("alpha beta alpha");
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);           /* prefills "alpha" */

    ASSERT_TRUE(win_find_debug_live());
    WCHAR c[64];
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);
}

UTEST_F(FindFixture, LiveSearchTypesWithoutEnter)
{
    (void)utest_fixture;
    prefs_live_on();
    open_text("alpha beta alpha");
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);           /* on open: 1 of 2 at 0 */

    win_find_debug_type(L"beta");
    WCHAR c[64];
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 1") == 0);
    BrdView v;
    cur_view_p(g_edit, &v);
    ASSERT_EQ(6, v.sel_col0);
    ASSERT_EQ(10, v.sel_col1);
    ASSERT_EQ(10, v.caret_col);
}

UTEST_F(FindFixture, LiveSearchAnchorsAtSelectionStart)
{
    (void)utest_fixture;
    prefs_live_on();
    open_text("alpha alpha");
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 5);
    win_find_open(g_edit, false);

    win_find_debug_type(L"alp");
    BrdView v;
    cur_view_p(g_edit, &v);
    ASSERT_EQ(0, v.sel_col0);               /* not the second word */
    ASSERT_EQ(3, v.sel_col1);
    WCHAR c[64];
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);
}

UTEST_F(FindFixture, LiveOpenUsesWordUnderCaretAsAnchor)
{
    (void)utest_fixture;
    prefs_live_on();
    open_text("alpha x alpha");
    win_edit_debug_set_selection(g_edit, 0, 2, 0, 2);  /* inside the first word */
    win_find_open(g_edit, false);           /* prefills the whole word */

    BrdView v;
    cur_view_p(g_edit, &v);
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(5, v.sel_col1);
    WCHAR c[64];
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);
}

UTEST_F(FindFixture, LiveOffKeepsEnterFlow)
{
    (void)utest_fixture;
    open_text("alpha beta alpha");
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);
    ASSERT_FALSE(win_find_debug_live());

    WCHAR c[64];
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"\u2014") == 0);

    win_find_debug_type(L"alpha");
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"\u2014") == 0);
    BrdView v;
    cur_view_p(g_edit, &v);
    ASSERT_FALSE(v.has_selection);

    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);
}

UTEST_F(FindFixture, LiveNoMatchKeepsSelectionAndStaysQuiet)
{
    (void)utest_fixture;
    prefs_live_on();
    open_text("alpha beta");
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);

    win_toast_test_reset();
    win_find_debug_type(L"zzz");
    WCHAR c[64];
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"No results") == 0);
    ASSERT_EQ(0u, win_toast_test_count());

    BrdView v;
    cur_view_p(g_edit, &v);
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(5, v.sel_col1);
}

UTEST_F(FindFixture, LiveEmptyTextKeepsSelection)
{
    (void)utest_fixture;
    prefs_live_on();
    open_text("alpha beta");
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);

    win_find_debug_type(L"");
    WCHAR c[64];
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"\u2014") == 0);
    BrdView v;
    cur_view_p(g_edit, &v);
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(5, v.sel_col1);
}

UTEST_F(FindFixture, LiveHistoryKeepsOnlyTheFinalQuery)
{
    (void)utest_fixture;
    prefs_live_on();
    open_text("alpha beta alpha");
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);

    win_find_debug_type(L"al");
    win_find_debug_type(L"alp");
    win_find_debug_type(L"alpha");
    win_find_close();

    ASSERT_EQ(1, win_find_debug_combo_count(0));
    WCHAR h[256];
    ASSERT_TRUE(win_find_debug_hist(0, 0, h, 256) > 0);
    ASSERT_TRUE(wcscmp(h, L"alpha") == 0);
    ASSERT_EQ(0, win_find_debug_hist(0, 1, h, 256));
}

UTEST_F(FindFixture, LiveReplaceDoesNotEditAStaleMatch)
{
    (void)utest_fixture;
    prefs_live_on();
    open_text("alpha beta");
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);           /* "alpha" is the current match */

    win_find_debug_type(L"zzz");             /* no results, old match stays */
    win_find_debug_set_text(NULL, L"X");
    win_toast_test_reset();
    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ONE);

    ASSERT_TRUE(line_is(0, "alpha beta"));
    ASSERT_EQ(1u, win_toast_test_count());
    ASSERT_TRUE(wcscmp(win_toast_test_last_text(),
                       L"No matches found.") == 0);
}

UTEST_F(FindFixture, LiveToggleSurvivesRestart)
{
    (void)utest_fixture;
    prefs_live_on();
    open_text("alpha");
    win_find_open(g_edit, false);
    ASSERT_TRUE(win_find_debug_live());
    win_find_close();

    win_find_destroy();
    win_find_set_headless(true);
    ASSERT_TRUE(win_find_init(g_main, g_inst));
    win_find_open(g_edit, false);
    ASSERT_TRUE(win_find_debug_live());
}

UTEST_F(FindFixture, F3UsesTypedTextWhileWidgetIsOpen)
{
    (void)utest_fixture;
    prefs_live_on();
    open_text("alpha beta alpha");
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);

    win_find_debug_type(L"alpha");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);  /* commits "alpha" to history */
    win_find_debug_type(L"beta");            /* live query differs */

    win_find_repeat(g_edit, false);
    WCHAR f[64] = L"";
    win_find_debug_text(f, 64, NULL, 0);
    ASSERT_TRUE(wcscmp(f, L"beta") == 0);
    WCHAR c[64];
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 1") == 0);
}

/* ── occlusion preference ─────────────────────────────────────────────── */

UTEST_F(FindFixture, DefaultKeepsWidgetOverMatchAndDims)
{
    (void)utest_fixture;
    char line[160], text[224];
    line_with_word(line, (int)sizeof line, 100, "needle");
    snprintf(text, sizeof text, "%s\nsecond\nthird\n", line);
    open_text(text);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"needle", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);

    /* the default is VSCode-like: no jump, the match stays covered */
    ASSERT_EQ(WIN_FIND_CORNER_TOP_RIGHT, win_find_debug_corner());
    RECT wr, mr;
    ASSERT_TRUE(win_find_debug_rect(&wr));
    ASSERT_TRUE(win_edit_match_rect(g_edit, &mr));
    ASSERT_TRUE(rects_intersect(&wr, &mr));
    ASSERT_EQ(191, win_find_debug_alpha());

    /* a match away from the corner makes the focused widget opaque */
    win_find_debug_set_text(L"second", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(255, win_find_debug_alpha());
}

UTEST_F(FindFixture, AvoidToggleMovesAndReturns)
{
    (void)utest_fixture;
    char line[160], text[224];
    line_with_word(line, (int)sizeof line, 100, "needle");
    snprintf(text, sizeof text, "%s\nsecond\nthird\n", line);
    open_text(text);

    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"needle", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(WIN_FIND_CORNER_TOP_RIGHT, win_find_debug_corner());
    ASSERT_EQ(191, win_find_debug_alpha());

    win_find_set_avoid_occlusion(true);
    ASSERT_EQ(WIN_FIND_CORNER_BOTTOM_RIGHT, win_find_debug_corner());
    ASSERT_EQ(255, win_find_debug_alpha());

    win_find_set_avoid_occlusion(false);
    ASSERT_EQ(WIN_FIND_CORNER_TOP_RIGHT, win_find_debug_corner());
    ASSERT_EQ(191, win_find_debug_alpha());
}

UTEST_F(FindFixture, EmptyFindDisablesActionButtons)
{
    (void)utest_fixture;
    open_text("alpha beta");
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 0);

    /* a fresh widget starts with an empty field: actions are off */
    ASSERT_FALSE(win_find_debug_enabled(WIN_FIND_BTN_PREV));
    ASSERT_FALSE(win_find_debug_enabled(WIN_FIND_BTN_NEXT));
    ASSERT_FALSE(win_find_debug_enabled(WIN_FIND_BTN_REPLACE_ONE));
    ASSERT_FALSE(win_find_debug_enabled(WIN_FIND_BTN_REPLACE_ALL));

    win_find_open(g_edit, false);           /* prefills "alpha" */
    ASSERT_TRUE(win_find_debug_enabled(WIN_FIND_BTN_PREV));
    ASSERT_TRUE(win_find_debug_enabled(WIN_FIND_BTN_NEXT));
    ASSERT_TRUE(win_find_debug_enabled(WIN_FIND_BTN_REPLACE_ONE));
    ASSERT_TRUE(win_find_debug_enabled(WIN_FIND_BTN_REPLACE_ALL));

    win_find_debug_type(L"");
    ASSERT_FALSE(win_find_debug_enabled(WIN_FIND_BTN_PREV));
    ASSERT_FALSE(win_find_debug_enabled(WIN_FIND_BTN_NEXT));
    ASSERT_FALSE(win_find_debug_enabled(WIN_FIND_BTN_REPLACE_ONE));
    ASSERT_FALSE(win_find_debug_enabled(WIN_FIND_BTN_REPLACE_ALL));

    win_find_debug_type(L"beta");
    ASSERT_TRUE(win_find_debug_enabled(WIN_FIND_BTN_NEXT));
    ASSERT_TRUE(win_find_debug_enabled(WIN_FIND_BTN_REPLACE_ALL));
}

UTEST_F(FindFixture, InSelectionRequiresStreamSelection)
{
    (void)utest_fixture;
    open_text("foo foo foo");
    win_find_open(g_edit, false);

    /* no selection: the toggle cannot turn on */
    ASSERT_FALSE(win_find_debug_in_selection(true));
    BrdFindRange r;
    ASSERT_FALSE(win_find_debug_selection_range(&r));

    /* a stream selection snapshots its span */
    win_edit_debug_set_selection(g_edit, 0, 4, 0, 7);
    ASSERT_TRUE(win_find_debug_in_selection(true));
    ASSERT_TRUE(win_find_debug_selection_range(&r));
    ASSERT_TRUE(r.active);
    ASSERT_EQ(0, (int)r.row0);
    ASSERT_EQ(4, (int)r.col0);
    ASSERT_EQ(0, (int)r.row1);
    ASSERT_EQ(7, (int)r.col1);

    /* a block selection is refused (D7: stream-only) */
    win_find_debug_in_selection(false);
    win_edit_debug_set_block(g_edit, 0, 1, 0, 3);
    ASSERT_FALSE(win_find_debug_in_selection(true));
    ASSERT_FALSE(win_find_debug_selection_range(&r));
    win_edit_set_find_range(g_edit, NULL);
}

UTEST_F(FindFixture, InSelectionCountsAndClearsOnReplace)
{
    (void)utest_fixture;
    open_text("foo foo foo");
    win_edit_debug_set_selection(g_edit, 0, 4, 0, 8);
    win_find_open(g_edit, false);
    ASSERT_TRUE(win_find_debug_in_selection(true));
    win_find_debug_set_text(L"foo", L"X");

    WCHAR c[64];
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 1") == 0);

    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ONE);
    ASSERT_TRUE(line_is(0, "foo X foo"));
    BrdFindRange r;
    ASSERT_FALSE(win_find_debug_selection_range(&r));
}

UTEST_F(FindFixture, InSelectionClearsOnEdit)
{
    (void)utest_fixture;
    open_text("foo foo foo");
    win_edit_debug_set_selection(g_edit, 0, 4, 0, 8);
    win_find_open(g_edit, false);
    ASSERT_TRUE(win_find_debug_in_selection(true));

    win_edit_debug_char(g_edit, L'x', false);
    BrdFindRange r;
    ASSERT_FALSE(win_find_debug_selection_range(&r));
    ASSERT_FALSE(win_find_debug_in_selection(true));
}

UTEST_F(FindFixture, QueryChangeDoesNotReuseTheOldHit)
{
    (void)utest_fixture;
    open_text("abcdef");
    win_find_open(g_edit, false);
    win_find_debug_exec(WIN_FIND_CMD_TOGGLE_WRAP);   /* wrap off */

    win_find_debug_set_text(L"abcd", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    /* put the caret inside the old hit: its far edge is past "cde" */
    win_edit_debug_set_selection(g_edit, 0, 2, 0, 2);

    win_find_debug_set_text(L"cde", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    BrdView v;
    cur_view_p(g_edit, &v);
    ASSERT_EQ(2, v.sel_col0);
    ASSERT_EQ(5, v.sel_col1);
}

UTEST_F(FindFixture, MultiLinePatternSelectsWholeSpan)
{
    (void)utest_fixture;
    open_text("alpha\nbeta\ngamma");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"alpha\\nbeta", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);

    WCHAR c[64];
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 1") == 0);

    BrdView v;
    cur_view_p(g_edit, &v);
    ASSERT_EQ(0, v.sel_row0);
    ASSERT_EQ(0, v.sel_col0);
    ASSERT_EQ(1, v.sel_row1);
    ASSERT_EQ(4, v.sel_col1);

    RECT match;
    ASSERT_TRUE(win_edit_match_rect(g_edit, &match));
    ASSERT_TRUE(match.bottom - match.top > 1);
}

UTEST_F(FindFixture, MultiLineReplacementExpandsLines)
{
    (void)utest_fixture;
    open_text("foo foo");
    win_find_open(g_edit, true);
    win_find_debug_set_text(L"foo", L"a\\nb");

    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ALL);
    ASSERT_TRUE(line_is(0, "a"));
    ASSERT_TRUE(line_is(1, "b a"));
    ASSERT_TRUE(line_is(2, "b"));

    win_edit_exec_command(g_edit, BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "foo foo"));

    win_edit_exec_command(g_edit, BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, "a"));
    ASSERT_TRUE(line_is(2, "b"));
}

UTEST_F(FindFixture, MultiLineReplacementInReplaceOne)
{
    (void)utest_fixture;
    open_text("foo bar");
    win_find_open(g_edit, true);
    win_find_debug_set_text(L"foo", L"a\\nb");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);

    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ONE);
    ASSERT_TRUE(line_is(0, "a"));
    ASSERT_TRUE(line_is(1, "b bar"));

    win_edit_exec_command(g_edit, BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "foo bar"));
}

UTEST_F(FindFixture, MultiLineMatchIsSearchOnly)
{
    (void)utest_fixture;
    open_text("alpha\nbeta");
    win_find_open(g_edit, true);
    win_find_debug_set_text(L"alpha\\nbeta", L"X");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);

    win_toast_test_reset();
    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ONE);
    ASSERT_EQ(1u, win_toast_test_count());
    ASSERT_TRUE(wcscmp(win_toast_test_last_text(),
                       L"Multi-line: search only.") == 0);
    ASSERT_TRUE(line_is(0, "alpha"));
    ASSERT_TRUE(line_is(1, "beta"));

    win_toast_test_reset();
    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ALL);
    ASSERT_EQ(1u, win_toast_test_count());
    ASSERT_TRUE(wcscmp(win_toast_test_last_text(),
                       L"Multi-line: search only.") == 0);
    ASSERT_TRUE(line_is(0, "alpha"));
    ASSERT_TRUE(line_is(1, "beta"));
}

static int32_t overlay_count(HWND pane, bool *has_current)
{
    int32_t count = -1;
    BrdFindMatch cur;
    if (has_current) *has_current = false;
    win_edit_debug_find_overlay(pane, &count, &cur, has_current);
    return count;
}

UTEST_F(FindFixture, HighlightAfterSearchAndClose)
{
    (void)utest_fixture;
    open_text("alpha beta alpha");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"alpha", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(2, win_find_debug_highlight_count());

    bool has = false;
    ASSERT_EQ(2, overlay_count(g_edit, &has));
    ASSERT_TRUE(has);

    win_find_close();
    ASSERT_EQ(0, win_find_debug_highlight_count());
    has = true;
    ASSERT_EQ(0, overlay_count(g_edit, &has));
    ASSERT_FALSE(has);
}

UTEST_F(FindFixture, HighlightAfterEditKeepsListDropsCurrent)
{
    (void)utest_fixture;
    open_text("alpha beta alpha");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"alpha", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(2, win_find_debug_highlight_count());

    win_edit_debug_char(g_edit, L'x', false);   /* replaces the selected match */
    win_find_on_doc_changed();
    ASSERT_EQ(1, win_find_debug_highlight_count());
    bool has = true;
    ASSERT_EQ(1, overlay_count(g_edit, &has));
    ASSERT_FALSE(has);

    WCHAR c[64];
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 match") == 0);
}

UTEST_F(FindFixture, HighlightClearsWhenTextDiverges)
{
    (void)utest_fixture;
    open_text("alpha beta alpha");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"alpha", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(2, win_find_debug_highlight_count());

    win_find_debug_type(L"beta");
    ASSERT_EQ(0, win_find_debug_highlight_count());
    ASSERT_EQ(0, overlay_count(g_edit, NULL));
}

UTEST_F(FindFixture, HighlightF3WithPanelClosed)
{
    (void)utest_fixture;
    open_text("alpha beta alpha");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"alpha", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_close();
    ASSERT_EQ(0, win_find_debug_highlight_count());

    win_find_repeat(g_edit, false);
    ASSERT_EQ(0, win_find_debug_highlight_count());
    ASSERT_EQ(0, overlay_count(g_edit, NULL));
}

UTEST_F(FindFixture, HighlightPaneSwitchClears)
{
    (void)utest_fixture;
    open_text("alpha beta alpha");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"alpha", L"");
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(2, win_find_debug_highlight_count());

    win_find_set_pane(g_edit2);
    ASSERT_EQ(0, win_find_debug_highlight_count());
    ASSERT_EQ(0, overlay_count(g_edit, NULL));
    ASSERT_EQ(0, overlay_count(g_edit2, NULL));

    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(2, win_find_debug_highlight_count());
    ASSERT_EQ(2, overlay_count(g_edit2, NULL));
}

UTEST_F(FindFixture, HighlightCapAndSizeGuard)
{
    (void)utest_fixture;
    open_text("alpha beta alpha");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"alpha", L"");
    win_find_debug_set_highlight_cap(1);
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(1, win_find_debug_highlight_count());

    WCHAR c[64];
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);

    win_find_debug_set_highlight_cap(0);
    win_find_debug_set_highlight_max_bytes(1);
    win_edit_debug_char(g_edit, L'x', false);
    win_find_on_doc_changed();
    ASSERT_EQ(0, win_find_debug_highlight_count());
    win_find_debug_set_highlight_max_bytes(0);
}

UTEST_F(FindFixture, HighlightInSelection)
{
    (void)utest_fixture;
    open_text("alpha beta alpha");
    win_edit_debug_set_selection(g_edit, 0, 0, 0, 5);
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"alpha", L"");
    ASSERT_TRUE(win_find_debug_in_selection(true));
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(1, win_find_debug_highlight_count());

    ASSERT_FALSE(win_find_debug_in_selection(false));
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    ASSERT_EQ(2, win_find_debug_highlight_count());
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
#ifdef _DEBUG
    crt_reports_to_stderr();
#endif
    setvbuf(stdout, NULL, _IONBF, 0);
    win_log_init();
    int rc = utest_main(argc, argv);
    doc_free();
    if (g_parent) DestroyWindow(g_parent);
    return rc;
}
