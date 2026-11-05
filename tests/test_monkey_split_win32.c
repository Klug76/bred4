/*
 * tests/test_monkey_split_win32.c — the two-pane split twin of the
 * baseline monkey (test_monkey_win32.c). Two Bred4EditCtrl panes share
 * one document; edits fan out through the parent's DOC_CHANGED →
 * DOC_APPLY forwarding (the same contract win_main.c implements). Ops
 * flip panes between runs of edits; undo/redo walk the shared history
 * from whichever pane is current; the sibling is occasionally hidden —
 * a hidden pane keeps receiving cross-pane corrections, so its state
 * must stay consistent anyway.
 *
 * Per-op invariants (both panes, including the hidden one): the caret
 * stays inside the document, a selection span never carries stale row
 * bounds, and the document keeps its final-EOL shape. The full history
 * undo must still byte-match the raw file.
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

#define OPS_PER_PHASE        1500
#define SPLIT_DEFAULT_SEED   0x5EED51E5

#define TIMER_BLINK 1
#define TIMER_SCAN  3

static MonkeyEnv g_m;
static HWND g_parent;

static LRESULT CALLBACK parent_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)w;
    switch (msg) {
    case BRED4WM_DOC_CHANGED: {
        /* the win_main contract: forward to every pane except the
         * sender, synchronously (lp is the sender's stack pointer) */
        HWND src = (HWND)wp;
        for (int i = 0; i < 2; i++)
            if (g_m.edit[i] && g_m.edit[i] != src)
                SendMessageW(g_m.edit[i], BRED4WM_DOC_APPLY, 0, lp);
        return 0;
    }
    case BRED4WM_SET_WRAP:
        /* the win_main contract: one window-wide state, every pane */
        for (int i = 0; i < 2; i++)
            if (g_m.edit[i]) win_edit_set_wrap(g_m.edit[i], wp != 0);
        return 0;
    default:
        return DefWindowProcW(w, msg, wp, lp);
    }
}

static bool env_ensure(MonkeyEnv *m)
{
    if (g_parent && m->edit[0] && m->edit[1]) return true;

    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!win_edit_register(inst)) return false;

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = parent_proc;
    wc.hInstance     = inst;
    wc.lpszClassName = L"Bred4MonkeySplitTestParent";
    if (!RegisterClassExW(&wc)) return false;

    g_parent = CreateWindowExW(0, L"Bred4MonkeySplitTestParent", L"t",
                               WS_OVERLAPPED, 0, 0, 1240, 440,
                               NULL, NULL, inst, NULL);
    if (!g_parent) return false;

    m->edit[0] = win_edit_create(g_parent, inst);
    m->edit[1] = win_edit_create(g_parent, inst);
    if (!m->edit[0] || !m->edit[1]) return false;
    m->cur = 0;
    win_edit_set_headless(m->edit[0], true);
    win_edit_set_headless(m->edit[1], true);
    MoveWindow(m->edit[0], 0,   0, 1184, 300, TRUE);
    MoveWindow(m->edit[1], 0, 310, 1184, 100, TRUE);
    SendMessageW(m->edit[0], WM_SIZE, 0, MAKELPARAM(1184, 300));
    SendMessageW(m->edit[1], WM_SIZE, 0, MAKELPARAM(1184, 100));
    return true;
}

static void undo_all(MonkeyEnv *m)
{
    long guard = (long)m->doc->hist.count + 64;
    while (m->doc->hist.pos > 0 && guard-- > 0)
        win_edit_exec_command(m->edit[m->cur], BRED4CMD_UNDO, false);
}

static void redo_all(MonkeyEnv *m)
{
    long guard = (long)m->doc->hist.count + 64;
    while (m->doc->hist.pos < m->doc->hist.count && guard-- > 0)
        win_edit_exec_command(m->edit[m->cur], BRED4CMD_REDO, false);
}

UTEST(MonkeySplit, sample_lang_jpTwoPanes)
{
    MonkeyEnv *m = &g_m;
    monkey_seed(m, SPLIT_DEFAULT_SEED);
    const char *seed_env = getenv("BRED4_MONKEY_SEED");
    if (seed_env && *seed_env)
        m->rng = (uint32_t)strtoul(seed_env, NULL, 0);
    printf("monkey split: seed 0x%08X\n", (unsigned)m->rng);

    ASSERT_TRUE(env_ensure(m));
    ASSERT_TRUE(monkey_open_file(m,
                                 BRED4_TEST_ASSETS_DIR "/sample_lang_jp.hx"));
    m->clip_ok = monkey_clip_prime(m);
    const int file_lines = m->file->line_count;

    for (int phase = 0; phase < 2; phase++) {
        for (int op = 0; op < OPS_PER_PHASE; op++) {
            /* long runs of edits in one pane, occasionally interrupted:
             * pane flip ~8%, sibling hide/show ~0.5% */
            int roll = m->rng % 100;
            m->rng ^= m->rng << 13; m->rng ^= m->rng >> 17;
            m->rng ^= m->rng << 5;
            if (roll < 8) monkey_flip_pane(m);
            else if (roll == 8) {
                monkey_hide_sibling(m);
                monkey_show_sibling(m);
            }

            monkey_op(m);
            if (m->validate) {
                int bad_pane = -1, bad_row = -1;
                size_t bad_off = 0;
                const char *why = "";
                if (!monkey_text_valid(m, &bad_pane, &bad_row, &bad_off,
                                       &why)) {
                    printf("monkey split: invalid text after op %u "
                           "(phase %d): pane %d row %d off %zu: %s\n",
                           m->op_no, phase, bad_pane, bad_row, bad_off, why);
                    if (bad_row >= 0) {
                        BrdLineBytes lb = brd_doc_line_bytes(m->doc, bad_row);
                        printf("line %d len %u:", bad_row, lb.len);
                        size_t from = bad_off > 8 ? bad_off - 8 : 0;
                        for (uint32_t k = (uint32_t)from;
                             k < lb.len && k < from + 32; k++)
                            printf(" %02X", lb.ptr[k]);
                        printf("\n");
                    }
                    ASSERT_TRUE(false);
                }
            }

            if (op % 40 == 39) {
                for (int k = 0; k < 200 && m->doc->max_scan_active; k++)
                    SendMessageW(m->edit[0], WM_TIMER, TIMER_SCAN, 0);
                SendMessageW(m->edit[0], WM_TIMER, TIMER_BLINK, 0);
            }
            if (op % 25 == 24) {
                int bad_pane = -2;
                ASSERT_TRUE(monkey_invariants(m, &bad_pane));
            }
        }

        int bad_pane = -2;
        ASSERT_TRUE(monkey_invariants(m, &bad_pane));
        brd_doc_undo_seal(m->doc);

        if (phase == 0) {
            uint32_t snap_len = 0;
            uint8_t *snap = monkey_doc_snapshot(m, &snap_len);
            ASSERT_TRUE(snap != NULL);
            int snap_pos = m->doc->hist.pos;   /* phase end may sit after undo */

            undo_all(m);
            ASSERT_EQ(0, m->doc->hist.pos);
            ASSERT_EQ(file_lines, m->doc->line_count);
            int bad_row = -2;
            ASSERT_TRUE(monkey_invariants(m, &bad_pane));
            bool same = monkey_doc_matches_raw(m, &bad_row);
            if (!same)
                printf("monkey split: midrun mismatch, bad_row=%d\n",
                       bad_row);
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
        printf("monkey split: final mismatch, bad_row=%d\n", bad_row);
    ASSERT_TRUE(same);
    int bad_pane = -2;
    ASSERT_TRUE(monkey_invariants(m, &bad_pane));

    /* a byte-level corruption breaks the match again; both panes stay
     * consistent: the cross-pane chain is live, not dead state */
    SendMessageW(m->edit[0], WM_CHAR, (WPARAM)'#', 0);
    ASSERT_FALSE(monkey_doc_matches_raw(m, &bad_row));
    bad_pane = -2;
    ASSERT_TRUE(monkey_invariants(m, &bad_pane));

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
    if (g_parent) DestroyWindow(g_parent);   /* both panes + renderers */
    return rc;
}