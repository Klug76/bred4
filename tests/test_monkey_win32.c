/*
 * tests/test_monkey_win32.c — headless "monkey at the keyboard".
 *
 * Opens assets/sample_lang_jp.hx in a hidden Bred4EditCtrl and fires a fixed-seed
 * random op stream: typing (ASCII/kana/CJK/astral), Enter/Tab, deletes and
 * word deletes, caret moves (commands and raw WM_KEYDOWN VKs), mouse clicks,
 * wheel scroll/zoom, scroll-only keys and screen jumps, block corners,
 * clipboard, undo/redo, scan/blink timer pumps.
 * Halfway through and at the end the whole history is undone; the document
 * must then byte-match the untouched BrdFile raw bytes (lines + EOLs, 1:1).
 * Seed is overridable via BRED4_MONKEY_SEED for reproduction.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "utest.h"
#include "platform/win32/win_edit.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_file.h"
#include "core/brd_grid.h"
#include "test_vmem.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TIMER_BLINK      1
#define TIMER_SCAN       3

#define OPS_PER_PHASE       2500
#define MONKEY_DEFAULT_SEED 0x5EEDBEEFu

static HWND g_edit;

static FloPool *g_pool;
static BrdFile *g_file;
static BrdDoc  *g_doc;

static uint32_t g_rng      = MONKEY_DEFAULT_SEED;
static bool     g_clip_ok  = false;
static int      g_zoom_dir = 1;

static void doc_free(void)
{
    if (g_doc)  { brd_doc_close(g_doc);     g_doc  = NULL; }
    if (g_file) { brd_file_close(g_file);   g_file = NULL; }
    if (g_pool) {
        flo_self_test(g_pool, false);
        flo_pool_destroy(g_pool);
        g_pool = NULL;
    }
}

static bool open_lang_jp(void)
{
    const char *path = BRED4_TEST_ASSETS_DIR "/sample_lang_jp.hx";
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return false; }
    uint8_t *buf = (uint8_t *)malloc((size_t)n + 2);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return false;
    }
    fclose(f);
    buf[n] = 0; buf[n + 1] = 0;

    doc_free();
    g_pool = flo_pool_create(64, test_vmem_ops());
    g_file = brd_file_from_mem(buf, (size_t)n);
    if (!g_file) { doc_free(); return false; }
    g_doc = brd_doc_from_file(g_file, g_pool);
    if (!g_doc) { doc_free(); return false; }
    brd_grid_recompute_max_cells(g_doc);
    win_edit_set_doc(g_edit, g_doc);
    return true;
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

static void send_key(UINT vk)
{
    SendMessageW(g_edit, WM_KEYDOWN, (WPARAM)vk, 0);
}

static void send_wheel(WORD mods, int delta)
{
    SendMessageW(g_edit, WM_MOUSEWHEEL, MAKEWPARAM(mods, (short)delta), 0);
}

static void click_at_cell(int row, float cell)
{
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(g_edit, g_doc, &cw, &lh, &pl, &pt, &pr);
    (void)pr;
    int x = (int)(pl + cell * cw);
    int y = (int)(pt + ((float)row + 0.5f) * lh);
    SendMessageW(g_edit, WM_LBUTTONDOWN, 0, MAKELPARAM((short)x, (short)y));
    SendMessageW(g_edit, WM_LBUTTONUP, 0, MAKELPARAM((short)x, (short)y));
}

/* ── environment ───────────────────────────────────────────────────── */

static LRESULT CALLBACK parent_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    (void)w; (void)wp; (void)lp;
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
    wc.lpszClassName = L"Bred4MonkeyTestParent";
    if (!RegisterClassExW(&wc)) return false;

    HWND parent = CreateWindowExW(0, L"Bred4MonkeyTestParent", L"t",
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

/* ── rng ────────────────────────────────────────────────────────────── */

static uint32_t rnd_u32(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

static int rnd_below(int bound)
{
    return (int)(rnd_u32() % (uint32_t)bound);
}

static void type_random_char(void)
{
    int cls = rnd_below(20);
    uint32_t cp;
    if (cls < 8)       cp = 0x20u   + (uint32_t)rnd_below(0x5F);
    else if (cls < 12) cp = 0x3041u + (uint32_t)rnd_below(0x56);
    else if (cls < 16) cp = 0x30A1u + (uint32_t)rnd_below(0x55);
    else if (cls < 18) cp = 0x4E00u + (uint32_t)rnd_below(0x2000);
    else               cp = 0x1F300u + (uint32_t)rnd_below(0x100);
    if (cp > 0xFFFFu) {
        send_char((WCHAR)(0xD800u + ((cp - 0x10000u) >> 10)));
        send_char((WCHAR)(0xDC00u + ((cp - 0x10000u) & 0x3FFu)));
    } else {
        send_char((WCHAR)cp);
    }
}

/* ── the monkey ─────────────────────────────────────────────────────── */

static const WinEditCmd k_moves[] = {
    BRED4CMD_CHAR_LEFT,  BRED4CMD_CHAR_RIGHT,
    BRED4CMD_WORD_LEFT,  BRED4CMD_WORD_RIGHT,
    BRED4CMD_LINE_UP,    BRED4CMD_LINE_DOWN,
    BRED4CMD_PAGE_UP,    BRED4CMD_PAGE_DOWN,
    BRED4CMD_LINE_START, BRED4CMD_LINE_END,
    BRED4CMD_DOC_START,  BRED4CMD_DOC_END,
};

static const UINT k_move_vks[] = {
    VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_HOME, VK_END, VK_PRIOR, VK_NEXT,
};

static const WinEditCmd k_block_moves[] = {
    BRED4CMD_BLOCK_CHAR_LEFT, BRED4CMD_BLOCK_CHAR_RIGHT,
    BRED4CMD_BLOCK_LINE_UP,   BRED4CMD_BLOCK_LINE_DOWN,
};

static void monkey_op(void)
{
    int roll = rnd_below(100);
    if (roll < 24) {
        int n = 1 + rnd_below(3);
        for (int i = 0; i < n; i++) type_random_char();
    } else if (roll < 27) {
        send_char(L'\r');
    } else if (roll < 29) {
        send_char(L'\t');
    } else if (roll < 36) {
        exec(BRED4CMD_DELETE_BACK, false);
    } else if (roll < 39) {
        exec(rnd_below(2) ? BRED4CMD_DELETE_WORD_BACK
                          : BRED4CMD_DELETE_WORD_FWD, false);
    } else if (roll < 49) {
        exec(BRED4CMD_DELETE_FWD, false);
    } else if (roll < 52) {
        exec(BRED4CMD_DELETE_LINE, false);
    } else if (roll < 64) {
        if (rnd_below(2))
            exec(k_moves[rnd_below((int)(sizeof(k_moves) / sizeof(k_moves[0])))],
                 rnd_below(4) == 0);
        else
            send_key(k_move_vks[rnd_below((int)(sizeof(k_move_vks) / sizeof(k_move_vks[0])))]);
    } else if (roll < 68) {
        click_at_cell(rnd_below(30), (float)rnd_below(100));
    } else if (roll < 71) {
        send_wheel(0, (rnd_below(2) ? -1 : 1) * (rnd_below(2) ? 60 : 120));
    } else if (roll < 72) {
        send_wheel(MK_SHIFT, (rnd_below(2) ? -1 : 1) * 120);
    } else if (roll < 73) {
        g_zoom_dir = -g_zoom_dir;
        send_wheel(MK_CONTROL, 120 * g_zoom_dir);
    } else if (roll < 75) {
        exec(rnd_below(2) ? BRED4CMD_SELECT_ALL : BRED4CMD_CLEAR_SELECTION, false);
    } else if (roll < 80) {
        exec(BRED4CMD_UNDO, false);
    } else if (roll < 85) {
        exec(BRED4CMD_REDO, false);
    } else if (roll < 86) {
        exec(BRED4CMD_TOGGLE_OVERWRITE, false);
    } else if (roll < 88) {
        exec(BRED4CMD_OUTDENT, false);
    } else if (roll < 90) {
        exec(k_block_moves[rnd_below((int)(sizeof(k_block_moves) / sizeof(k_block_moves[0])))],
             true);
    } else if (roll < 92) {
        exec(rnd_below(2) ? BRED4CMD_COPY : BRED4CMD_CUT, false);
    } else if (roll < 94 && g_clip_ok) {
        exec(BRED4CMD_PASTE, false);
    } else if (roll < 98) {
        static const WinEditCmd k_view_keys[] = {
            BRED4CMD_SCROLL_LINE_UP,    BRED4CMD_SCROLL_LINE_DOWN,
            BRED4CMD_SCROLL_CHAR_LEFT,  BRED4CMD_SCROLL_CHAR_RIGHT,
            BRED4CMD_SCROLL_PAGE_UP,    BRED4CMD_SCROLL_PAGE_DOWN,
            BRED4CMD_SCREEN_TOP,        BRED4CMD_SCREEN_BOTTOM,
        };
        exec(k_view_keys[rnd_below((int)sizeof(k_view_keys)
                                   / (int)sizeof(k_view_keys[0]))],
             false);
    } else {
        static const UINT k_edit_keys[] = { VK_BACK, VK_DELETE, VK_INSERT };
        send_key(k_edit_keys[rnd_below((int)(sizeof(k_edit_keys) / sizeof(k_edit_keys[0])))]);
    }
}

/* ── verification ───────────────────────────────────────────────────── */

static const char *k_eol_txt[BRD_EOL_CRLF + 1] = { "", "\n", "\r", "\r\n" };
static const size_t k_eol_len[BRD_EOL_CRLF + 1] = { 0, 1, 1, 2 };

static bool doc_matches_raw_file(int *out_bad_row)
{
    const uint8_t *exp = g_file->raw_buf + g_file->bom_len;
    size_t exp_len = g_file->raw_size - (size_t)g_file->bom_len;

    size_t got_len = 0;
    for (int r = 0; r < g_doc->line_count; r++) {
        BrdLine *ln = brd_doc_line(g_doc, r);
        got_len += brd_doc_line_len(g_doc, r);
        got_len += k_eol_len[ln->eol];
    }
    if (got_len != exp_len) { *out_bad_row = -1; return false; }

    size_t off = 0;
    for (int r = 0; r < g_doc->line_count; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(g_doc, r);
        if (lb.len && memcmp(exp + off, lb.ptr, lb.len) != 0) {
            *out_bad_row = r;
            return false;
        }
        off += lb.len;
        uint8_t eol = brd_doc_line(g_doc, r)->eol;
        if (memcmp(exp + off, k_eol_txt[eol], k_eol_len[eol]) != 0) {
            *out_bad_row = r;
            return false;
        }
        off += k_eol_len[eol];
    }
    return true;
}

static uint8_t *doc_snapshot(uint32_t *out_len)
{
    int last = g_doc->line_count - 1;
    return brd_doc_get_text_range(g_doc, 0, 0, last,
                                  (int)brd_doc_line_len(g_doc, last),
                                  out_len);
}

static void undo_all(void)
{
    long guard = (long)g_doc->hist.count + 64;
    while (g_doc->hist.pos > 0 && guard-- > 0)
        exec(BRED4CMD_UNDO, false);
}

static void redo_all(void)
{
    long guard = (long)g_doc->hist.count + 64;
    while (g_doc->hist.pos < g_doc->hist.count && guard-- > 0)
        exec(BRED4CMD_REDO, false);
}

static bool clip_prime(void)
{
    static const WCHAR junk[] = L"monkey\r\n\x30C6\x30B9\x30C8\t\x8CBC\x308A\x4ED8\x3051";
    if (!OpenClipboard(g_edit)) return false;
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, sizeof(junk));
    if (h) {
        WCHAR *w = (WCHAR *)GlobalLock(h);
        if (w) {
            memcpy(w, junk, sizeof(junk));
            GlobalUnlock(h);
            EmptyClipboard();
            if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
        } else {
            GlobalFree(h);
        }
    }
    CloseClipboard();
    return true;
}

/* ══════════════════════════════════════════════════════════════════════ */

UTEST(Monkey, sample_lang_jpRandomOps)
{
    const char *seed_env = getenv("BRED4_MONKEY_SEED");
    if (seed_env && *seed_env)
        g_rng = (uint32_t)strtoul(seed_env, NULL, 0);
    printf("monkey: seed 0x%08X\n", (unsigned)g_rng);

    ASSERT_TRUE(env_ensure());
    ASSERT_TRUE(open_lang_jp());
    g_clip_ok = clip_prime();
    const int file_lines = g_file->line_count;

    for (int phase = 0; phase < 2; phase++) {
        for (int op = 0; op < OPS_PER_PHASE; op++) {
            monkey_op();
            if (op % 40 == 39) {
                for (int k = 0; k < 200 && g_doc->max_scan_active; k++)
                    SendMessageW(g_edit, WM_TIMER, TIMER_SCAN, 0);
                SendMessageW(g_edit, WM_TIMER, TIMER_BLINK, 0);
            }
            if (op % 250 == 249) {
                BrdView v = cur_view();
                ASSERT_TRUE(g_doc->line_count >= 1);
                /* the caret never leaves the document */
                ASSERT_TRUE(v.caret_row < g_doc->line_count);
                ASSERT_TRUE(v.caret_col <=
                    (int)brd_doc_line_len(g_doc, v.caret_row));
                /* the document always closes with an unterminated line */
                ASSERT_EQ((int)BRD_EOL_NONE,
                          (int)brd_doc_line(g_doc,
                                            g_doc->line_count - 1)->eol);
            }
        }

        brd_doc_undo_seal(g_doc);

        if (phase == 0) {
            uint32_t snap_len = 0;
            uint8_t *snap = doc_snapshot(&snap_len);
            ASSERT_TRUE(snap != NULL);

            undo_all();
            ASSERT_EQ(0, g_doc->hist.pos);
            ASSERT_EQ(file_lines, g_doc->line_count);
            int bad_row = -2;
            bool same = doc_matches_raw_file(&bad_row);
            if (!same)
                printf("monkey: midrun mismatch, bad_row=%d\n", bad_row);
            ASSERT_TRUE(same);

            redo_all();
            ASSERT_EQ(g_doc->hist.count, g_doc->hist.pos);
            uint32_t back_len = 0;
            uint8_t *back = doc_snapshot(&back_len);
            ASSERT_TRUE(back != NULL);
            ASSERT_EQ(snap_len, back_len);
            ASSERT_TRUE(memcmp(back, snap, snap_len) == 0);
            free(back);
            free(snap);
        }
    }

    undo_all();
    ASSERT_EQ(0, g_doc->hist.pos);
    ASSERT_EQ(file_lines, g_doc->line_count);
    int bad_row = -2;
    bool same = doc_matches_raw_file(&bad_row);
    if (!same)
        printf("monkey: final mismatch, bad_row=%d\n", bad_row);
    ASSERT_TRUE(same);

    send_char(L'#');
    ASSERT_FALSE(doc_matches_raw_file(&bad_row));

    doc_free();
}

UTEST_MAIN()
