/*
 * tests/test_monkey_block_win32.c — block/paste monkey: explicit vertical
 * (BLOCK) rectangles, block copy/cut/delete, Tab/Shift+Tab and paste with
 * the indentation conversion. The op stream and verification live in
 * monkey_common.{h,c} (MONKEY_OPS_BLOCK); this file wires the pane up,
 * alternates the indent mode / virtual space between phases and pumps
 * timers. Stream monkey: test_monkey_win32.c, split: test_monkey_split_win32.c.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "utest.h"
#include "monkey_common.h"
#include "platform/win32/win_edit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

#define OPS_PER_PHASE       1200
#define MONKEY_DEFAULT_SEED 0x5EEDB10C

#define TIMER_BLINK 1
#define TIMER_SCAN  3

static MonkeyEnv g_m;
static HWND g_parent;

static LRESULT CALLBACK parent_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)wp;
    (void)lp;
    if (msg == BRED4WM_DOC_CHANGED)
        return 0;                 /* no second pane */
    (void)w;
    return DefWindowProcW(w, msg, wp, lp);
}

static bool env_ensure(MonkeyEnv *m)
{
    if (g_parent && m->edit[0]) return true;

    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!win_edit_register(inst)) return false;

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = parent_proc;
    wc.hInstance     = inst;
    wc.lpszClassName = L"Bred4MonkeyBlockTestParent";
    if (!RegisterClassExW(&wc)) return false;

    g_parent = CreateWindowExW(0, L"Bred4MonkeyBlockTestParent", L"t",
                               WS_OVERLAPPED, 0, 0, 1240, 440,
                               NULL, NULL, inst, NULL);
    if (!g_parent) return false;
    m->edit[0] = win_edit_create(g_parent, inst);
    if (!m->edit[0]) return false;
    m->cur = 0;
    m->height[0] = 361;
    win_edit_set_headless(m->edit[0], true);
    win_edit_debug_resize(m->edit[0], 1184, 361);
    return true;
}

static void undo_all(MonkeyEnv *m)
{
    long guard = (long)m->doc->hist.count + 64;
    while (m->doc->hist.pos > 0 && guard-- > 0)
        win_edit_exec_command(m->edit[m->cur], BRED4CMD_UNDO, false);
}

UTEST(MonkeyBlock, sample_lang_jpBlockPasteOps)
{
    MonkeyEnv *m = &g_m;
    monkey_seed(m, MONKEY_DEFAULT_SEED);
    const char *seed_env = getenv("BRED4_MONKEY_SEED");
    if (seed_env && *seed_env)
        m->rng = monkey_sanitize_seed((uint32_t)strtoul(seed_env, NULL, 0));
    printf("monkey block: seed 0x%08X\n", (unsigned)m->rng);

    ASSERT_TRUE(env_ensure(m));
    ASSERT_TRUE(monkey_open_file(m,
                                 BRED4_TEST_ASSETS_DIR
                                 "/lex/programming/sample_lang_jp.hx"));
    m->ops_mode = MONKEY_OPS_BLOCK;
    m->clip_ok  = true;
    win_edit_set_tab_size(m->edit[0], 4);
    monkey_clip_prime_indent(m);
    const int file_lines = m->file->line_count;

    for (int phase = 0; phase < 2; phase++) {
        /* alternate the paste-conversion target between phases */
        win_edit_set_indent_mode(m->edit[0], phase == 0 ? BRD_INDENT_TABS
                                                       : BRD_INDENT_SPACES);
        m->vspace = phase == 1;
        win_edit_set_vspace(m->edit[0], m->vspace);

        for (int op = 0; op < OPS_PER_PHASE; op++) {
            monkey_op(m);
            if (m->validate) {
                int bad_pane = -1, bad_row = -1;
                size_t bad_off = 0;
                const char *why = "";
                if (!monkey_text_valid(m, &bad_pane, &bad_row, &bad_off,
                                       &why)) {
                    printf("monkey block: invalid text after op %u "
                           "(phase %d): pane %d row %d off %zu: %s\n",
                           m->op_no, phase, bad_pane, bad_row, bad_off, why);
                    if (bad_row >= 0) {
                        BrdLineBytes lb = brd_doc_line_bytes(m->doc, bad_row);
                        printf("line %d len %u:", bad_row, lb.len);
                        for (uint32_t k = 0; k < lb.len && k < 24; k++)
                            printf(" %02X", lb.ptr[k]);
                        printf("\n");
                    }
                    ASSERT_TRUE(false);
                }
            }
            if (op % 40 == 39) {
                for (int k = 0; k < 200 && m->doc->max_scan_active; k++)
                    win_edit_debug_timer(m->edit[0], TIMER_SCAN);
                win_edit_debug_timer(m->edit[0], TIMER_BLINK);
            }
            if (op % 100 == 99) {
                int bad_pane = -2;
                ASSERT_TRUE(monkey_invariants(m, &bad_pane));
            }
        }

        brd_doc_undo_seal(m->doc);

        if (phase == 0) {
            uint32_t snap_len = 0;
            uint8_t *snap = monkey_doc_snapshot(m, &snap_len);
            ASSERT_TRUE(snap != NULL);
            int snap_pos = m->doc->hist.pos;

            undo_all(m);
            ASSERT_EQ(0, m->doc->hist.pos);
            ASSERT_EQ(file_lines, m->doc->line_count);
            int bad_row = -2;
            bool same = monkey_doc_matches_raw(m, &bad_row);
            if (!same)
                printf("monkey block: midrun mismatch, bad_row=%d\n", bad_row);
            ASSERT_TRUE(same);

            long guard = (long)m->doc->hist.count + 64;
            while (m->doc->hist.pos < snap_pos && guard-- > 0)
                win_edit_exec_command(m->edit[m->cur], BRED4CMD_REDO, false);
            ASSERT_EQ(snap_pos, m->doc->hist.pos);
            uint32_t back_len = 0;
            uint8_t *back = monkey_doc_snapshot(m, &back_len);
            ASSERT_TRUE(back != NULL);
            ASSERT_EQ(snap_len, back_len);
            ASSERT_TRUE(memcmp(back, snap, snap_len) == 0);
            free(back);
            free(snap);
        }
    }

    undo_all(m);
    ASSERT_EQ(0, m->doc->hist.pos);
    ASSERT_EQ(file_lines, m->doc->line_count);
    int bad_row = -2;
    bool same = monkey_doc_matches_raw(m, &bad_row);
    if (!same)
        printf("monkey block: final mismatch, bad_row=%d\n", bad_row);
    ASSERT_TRUE(same);

    int bad_pane = -2;
    ASSERT_TRUE(monkey_invariants(m, &bad_pane));

    win_edit_exec_command(m->edit[0], BRED4CMD_CLEAR_SELECTION, false);
    win_edit_debug_char(m->edit[0], L'#', false);
    ASSERT_FALSE(monkey_doc_matches_raw(m, &bad_row));

    monkey_free_doc(m);
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
#ifdef _DEBUG
    crt_reports_to_stderr();
#endif
    int rc = utest_main(argc, argv);
    win_edit_use_fake_clipboard(NULL, 0);        /* release the fake clip */
    if (g_parent) DestroyWindow(g_parent);   /* pane state + renderer */
    return rc;
}
