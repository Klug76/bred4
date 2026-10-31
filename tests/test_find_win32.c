#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "utest.h"
#include "platform/win32/win_main_internal.h"
#include "platform/win32/win_find.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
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
 * settings-file persistence (own temp directory via env override).
 */

/* ── the frame-owned globals the widget module links against ─────────── */

HWND g_panes[2];
HWND g_main;
HWND g_active_pane;
HINSTANCE g_inst;
UINT g_dpi;
BrdMru g_mru;
static int g_dlg_answer = 1;
static unsigned g_dlg_calls;

bool g_mru_loaded;

void mru_ensure_loaded(void)
{
    if (g_mru_loaded) return;
    g_mru_loaded = true;
    win_mru_load(&g_mru);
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
    brd_mru_init(&g_mru);
    g_mru_loaded = false;
    ASSERT_TRUE(win_find_init(g_main, g_inst));
}

UTEST_F_TEARDOWN(FindFixture)
{
    (void)utest_result;
    win_find_destroy();
    brd_mru_free(&g_mru);
    g_mru_loaded = false;
    SetEnvironmentVariableW(BRED4_SETTINGS_DIR_ENV, NULL);
    remove_tree(utest_fixture->dir);
    doc_free();
}

/* ── tests ───────────────────────────────────────────────────────────── */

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

UTEST_F(FindFixture, FindNextCounterAndNoMoreToast)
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

    /* non-circular default: the edge stops on the last match */
    win_find_debug_exec(WIN_FIND_CMD_NEXT);
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"2 of 2") == 0);
    ASSERT_EQ(1u, win_toast_test_count());
    ASSERT_TRUE(wcscmp(win_toast_test_last_text(), L"No more matches.") == 0);
    cur_view_p(g_edit, &v);
    ASSERT_EQ(16, v.caret_col);
}

UTEST_F(FindFixture, WrapToggleContinuesFromTop)
{
    (void)utest_fixture;
    open_text("alpha beta alpha");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"alpha", L"");

    WCHAR c[64];
    win_find_debug_exec(WIN_FIND_CMD_NEXT);          /* 1 of 2 */
    win_find_debug_exec(WIN_FIND_CMD_NEXT);          /* 2 of 2 */

    win_find_debug_exec(WIN_FIND_CMD_TOGGLE_WRAP);   /* re-evaluates 2 of 2 */
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"2 of 2") == 0);

    win_find_debug_exec(WIN_FIND_CMD_NEXT);          /* wraps to 1 of 2 */
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"1 of 2") == 0);
    BrdView v;
    cur_view_p(g_edit, &v);
    ASSERT_EQ(0, v.caret_row);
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
    open_text("a a a");
    win_find_open(g_edit, false);
    win_find_debug_set_text(L"a", L"bb");

    g_dlg_answer = 2;   /* Cancel */
    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ALL);
    ASSERT_EQ(1u, g_dlg_calls);
    ASSERT_TRUE(line_is(0, "a a a"));

    g_dlg_answer = 1;   /* Replace */
    win_find_debug_exec(WIN_FIND_CMD_REPLACE_ALL);
    ASSERT_EQ(2u, g_dlg_calls);
    ASSERT_TRUE(line_is(0, "bb bb bb"));

    WCHAR c[64];
    win_find_debug_counter(c, 64);
    ASSERT_TRUE(wcscmp(c, L"No results") == 0);
    ASSERT_TRUE(wcscmp(win_toast_test_last_text(),
                       L"Replaced 3 occurrence(s).") == 0);

    win_edit_exec_command(g_edit, BRED4CMD_UNDO, false);
    ASSERT_TRUE(line_is(0, "a a a"));
    win_edit_exec_command(g_edit, BRED4CMD_REDO, false);
    ASSERT_TRUE(line_is(0, "bb bb bb"));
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

    /* a "new process": drop the widget and the in-memory settings */
    win_find_destroy();
    brd_mru_free(&g_mru);
    brd_mru_init(&g_mru);
    g_mru_loaded = false;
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
