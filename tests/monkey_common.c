#define _CRT_SECURE_NO_WARNINGS
/* tests/monkey_common.c — see monkey_common.h. */
#include "monkey_common.h"
#include "test_vmem.h"
#include "core/brd_grid.h"
#include "core/brd_sesc.h"
#include "core/brd_wrap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint32_t monkey_sanitize_seed(uint32_t seed)
{
    /* xorshift with state 0 stays 0 forever: never hand it a zero. */
    return seed ? seed : 0x9E3779B9u;
}

void monkey_seed(MonkeyEnv *m, uint32_t seed)
{
    memset(m, 0, sizeof(*m));
    m->rng      = monkey_sanitize_seed(seed);
    m->zoom_dir = 1;
    m->trace    = getenv("BRED4_MONKEY_TRACE") != NULL;
    /* The text/caret audit runs by default: a green monkey run must mean
     * "validated", not "the check was never enabled". */
    const char *validate = getenv("BRED4_MONKEY_VALIDATE");
    m->validate = !(validate && strcmp(validate, "0") == 0);
}

void monkey_free_doc(MonkeyEnv *m)
{
    if (m->doc)  { brd_doc_close(m->doc);   m->doc  = NULL; }
    if (m->file) { brd_file_close(m->file); m->file = NULL; }
    if (m->pool) {
        flo_self_test(m->pool, false);
        flo_pool_destroy(m->pool);
        m->pool = NULL;
    }
}

bool monkey_open_file(MonkeyEnv *m, const char *path)
{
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

    monkey_free_doc(m);
    m->pool = flo_pool_create(64, test_vmem_ops());
    m->file = brd_file_from_mem(buf, (size_t)n);
    if (!m->file) { monkey_free_doc(m); return false; }
    m->doc = brd_doc_from_file(m->file, m->pool);
    if (!m->doc) { monkey_free_doc(m); return false; }
    brd_cells_recompute_max(m->doc);
    for (int i = 0; i < 2; i++)
        if (m->edit[i])
            win_edit_set_doc(m->edit[i], m->doc);
    return true;
}

/* ── rng ────────────────────────────────────────────────────────────── */

static uint32_t rnd_u32(MonkeyEnv *m)
{
    m->rng ^= m->rng << 13;
    m->rng ^= m->rng >> 17;
    m->rng ^= m->rng << 5;
    return m->rng;
}

static int rnd_below(MonkeyEnv *m, int bound)
{
    return (int)(rnd_u32(m) % (uint32_t)bound);
}

/* ── pane-bound helpers ─────────────────────────────────────────────── */

static HWND edit_of(MonkeyEnv *m)
{
    HWND edit = m->edit[m->cur];
    if (!edit) {
        m->cur = 0;
        edit = m->edit[0];
    }
    return edit;
}

static BrdView cur_view(MonkeyEnv *m)
{
    BrdView v;
    win_edit_debug_view(edit_of(m), &v);
    return v;
}

static void exec(MonkeyEnv *m, WinEditCmd cmd, bool extend)
{
    win_edit_exec_command(edit_of(m), cmd, extend);
}

static void send_char(MonkeyEnv *m, WCHAR ch)
{
    win_edit_debug_char(edit_of(m), ch, false);
}

static void send_key(MonkeyEnv *m, UINT vk)
{
    win_edit_debug_hotkey(edit_of(m), vk, false, false, false);
}

static void send_wheel(MonkeyEnv *m, WORD mods, int delta)
{
    win_edit_debug_wheel(edit_of(m), mods, delta);
}

static void click_at_cell(MonkeyEnv *m, int row, float cell)
{
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(edit_of(m), m->doc, &cw, &lh, &pl, &pt, &pr);
    (void)pr;
    int x = (int)(pl + cell * cw);
    int y = (int)(pt + ((float)row + 0.5f) * lh);
    win_edit_debug_click(edit_of(m), x, y, false, false);
}

static void type_random_char(MonkeyEnv *m)
{
    int cls = rnd_below(m, 20);
    uint32_t cp;
    if (cls < 8)       cp = 0x20u   + (uint32_t)rnd_below(m, 0x5F);
    else if (cls < 12) cp = 0x3041u + (uint32_t)rnd_below(m, 0x56);
    else if (cls < 16) cp = 0x30A1u + (uint32_t)rnd_below(m, 0x55);
    else if (cls < 18) cp = 0x4E00u + (uint32_t)rnd_below(m, 0x2000);
    else               cp = 0x1F300u + (uint32_t)rnd_below(m, 0x100);
    if (cp > 0xFFFFu) {
        send_char(m, (WCHAR)(0xD800u + ((cp - 0x10000u) >> 10)));
        send_char(m, (WCHAR)(0xDC00u + ((cp - 0x10000u) & 0x3FFu)));
    } else {
        send_char(m, (WCHAR)cp);
    }
}

static void resize_random(MonkeyEnv *m)
{
    HWND edit = edit_of(m);
    int h = m->height[m->cur];
    if (h < 80) h = 80;
    int w = 200 + rnd_below(m, 1100);
    win_edit_debug_resize(edit, w, h);
}

static void set_random_block(MonkeyEnv *m)
{
    int lines = m->doc->line_count;
    if (lines <= 0) return;
    int r0 = rnd_below(m, lines);
    int r1 = r0 + rnd_below(m, 4);
    if (r1 >= lines) r1 = lines - 1;
    int c0 = rnd_below(m, 40);
    int c1 = (r1 > r0 && rnd_below(m, 4) == 0)
           ? c0 : c0 + 1 + rnd_below(m, 40);
    win_edit_debug_set_block(edit_of(m), r0, c0, r1, c1);
}

static void set_random_stream_sel(MonkeyEnv *m)
{
    int lines = m->doc->line_count;
    if (lines <= 0) return;
    int r0 = rnd_below(m, lines);
    int r1 = rnd_below(m, lines);
    if (r1 < r0) { int t = r0; r0 = r1; r1 = t; }
    int c0 = rnd_below(m, (int)brd_doc_line_len(m->doc, r0) + 1);
    int c1 = rnd_below(m, (int)brd_doc_line_len(m->doc, r1) + 1);
    win_edit_debug_set_selection(edit_of(m), r0, c0, r1, c1);
}

static void send_tab_seam(MonkeyEnv *m, bool shift)
{
    win_edit_debug_tab(edit_of(m), shift);
}

static void trace_op(MonkeyEnv *m, int roll)
{
    if (!m->trace) return;
    BrdView v;
    win_edit_debug_view(edit_of(m), &v);
    uint32_t ww = 0;
    uint64_t wr = 0;
    int64_t cv = -1;
    win_edit_debug_wrap(edit_of(m), &ww, &wr, &cv);
    printf("op %u roll %d pane %d caret %d:%d sel %d %d:%d-%d:%d "
           "lines %d wrap %d width %u total %llu line:",
           m->op_no, roll, m->cur, v.caret_row, v.caret_col,
           v.has_selection ? 1 : 0, v.sel_row0, v.sel_col0,
           v.sel_row1, v.sel_col1, m->doc->line_count,
           cv >= 0, ww, (unsigned long long)wr);
    if (v.caret_row >= 0 && v.caret_row < m->doc->line_count) {
        BrdLineBytes lb = brd_doc_line_bytes(m->doc, v.caret_row);
        for (uint32_t k = 0; k < lb.len && k < 16; k++)
            printf(" %02X", lb.ptr[k]);
    }
    printf("\n");
}

/* ── block/paste op chain (MONKEY_OPS_BLOCK) ─────────────────────────── */

static void monkey_op_block(MonkeyEnv *m)
{
    static const WinEditCmd k_moves[] = {
        BRED4CMD_CHAR_LEFT,  BRED4CMD_CHAR_RIGHT,
        BRED4CMD_WORD_LEFT,  BRED4CMD_WORD_RIGHT,
        BRED4CMD_LINE_UP,    BRED4CMD_LINE_DOWN,
        BRED4CMD_LINE_START, BRED4CMD_LINE_END,
    };
    static const WinEditCmd k_block_moves[] = {
        BRED4CMD_BLOCK_CHAR_LEFT, BRED4CMD_BLOCK_CHAR_RIGHT,
        BRED4CMD_BLOCK_LINE_UP,   BRED4CMD_BLOCK_LINE_DOWN,
        BRED4CMD_BLOCK_PAGE_UP,   BRED4CMD_BLOCK_PAGE_DOWN,
    };
    static const WinEditCmd k_view_keys[] = {
        BRED4CMD_SCROLL_LINE_UP,    BRED4CMD_SCROLL_LINE_DOWN,
        BRED4CMD_SCROLL_CHAR_LEFT,  BRED4CMD_SCROLL_CHAR_RIGHT,
        BRED4CMD_SCROLL_PAGE_UP,    BRED4CMD_SCROLL_PAGE_DOWN,
        BRED4CMD_SCREEN_TOP,        BRED4CMD_SCREEN_BOTTOM,
    };

    int roll = rnd_below(m, 100);
    m->op_no++;
    trace_op(m, roll);

    if (roll < 10) {
        int n = 1 + rnd_below(m, 3);
        for (int i = 0; i < n; i++) type_random_char(m);
    } else if (roll < 15) {
        send_char(m, L'\r');
    } else if (roll < 22) {
        send_tab_seam(m, rnd_below(m, 2) != 0);
    } else if (roll < 31) {
        set_random_block(m);
    } else if (roll < 37) {
        exec(m, k_block_moves[rnd_below(m, (int)(sizeof(k_block_moves)
                                                  / sizeof(k_block_moves[0])))],
             true);
    } else if (roll < 42) {
        set_random_stream_sel(m);
    } else if (roll < 45) {
        exec(m, BRED4CMD_COPY, false);
    } else if (roll < 47) {
        exec(m, BRED4CMD_CUT, false);
    } else if (roll < 53) {
        if (rnd_below(m, 2)) monkey_clip_prime_indent(m);
        exec(m, rnd_below(m, 3) == 0 ? BRED4CMD_PASTE_PLAIN
                                     : BRED4CMD_PASTE, false);
    } else if (roll < 59) {
        exec(m, rnd_below(m, 2) ? BRED4CMD_DELETE_BACK
                                : BRED4CMD_DELETE_FWD, false);
    } else if (roll < 66) {
        exec(m, BRED4CMD_UNDO, false);
    } else if (roll < 70) {
        exec(m, BRED4CMD_REDO, false);
    } else if (roll < 75) {
        click_at_cell(m, rnd_below(m, 30), (float)rnd_below(m, 100));
    } else if (roll < 78) {
        send_wheel(m, rnd_below(m, 2) ? 0 : MK_SHIFT,
                   (rnd_below(m, 2) ? -1 : 1) * 120);
    } else if (roll < 81) {
        exec(m, rnd_below(m, 2) ? BRED4CMD_SELECT_ALL
                                : BRED4CMD_CLEAR_SELECTION, false);
    } else if (roll < 86) {
        exec(m, k_moves[rnd_below(m, (int)(sizeof(k_moves)
                                           / sizeof(k_moves[0])))],
             rnd_below(m, 4) == 0);
    } else if (roll < 88) {
        if (rnd_below(m, 4) == 0)
            exec(m, BRED4CMD_TOGGLE_WRAP, false);
        else
            exec(m, BRED4CMD_TOGGLE_OVERWRITE, false);
    } else if (roll < 90) {
        m->vspace = !m->vspace;
        win_edit_set_vspace(edit_of(m), m->vspace);
    } else if (roll < 93) {
        resize_random(m);
    } else if (roll < 97) {
        exec(m, k_view_keys[rnd_below(m, (int)(sizeof(k_view_keys)
                                               / sizeof(k_view_keys[0])))],
             false);
    } else {
        static const UINT k_edit_keys[] = { VK_BACK, VK_DELETE, VK_INSERT };
        send_key(m, k_edit_keys[rnd_below(m, (int)(sizeof(k_edit_keys)
                                                   / sizeof(k_edit_keys[0])))]);
    }
}

/* ── the op table (weights match the single-pane baseline) ──────────── */

void monkey_op(MonkeyEnv *m)
{
    if (m->ops_mode == MONKEY_OPS_BLOCK) {
        monkey_op_block(m);
        return;
    }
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
        BRED4CMD_BLOCK_PAGE_UP,   BRED4CMD_BLOCK_PAGE_DOWN,
    };

    int roll = rnd_below(m, 100);
    m->op_no++;
    trace_op(m, roll);
    if (roll < 24) {
        int n = 1 + rnd_below(m, 3);
        for (int i = 0; i < n; i++) type_random_char(m);
    } else if (roll < 27) {
        send_char(m, L'\r');
    } else if (roll < 29) {
        send_char(m, L'\t');
    } else if (roll < 36) {
        exec(m, BRED4CMD_DELETE_BACK, false);
    } else if (roll < 39) {
        exec(m, rnd_below(m, 2) ? BRED4CMD_DELETE_WORD_BACK
                                : BRED4CMD_DELETE_WORD_FWD, false);
    } else if (roll < 49) {
        exec(m, BRED4CMD_DELETE_FWD, false);
    } else if (roll < 52) {
        exec(m, BRED4CMD_DELETE_LINE, false);
    } else if (roll < 64) {
        if (rnd_below(m, 2)) {
            bool ext = rnd_below(m, 4) == 0;   /* MSVC arg order: right first */
            int mi = rnd_below(m, (int)(sizeof(k_moves) / sizeof(k_moves[0])));
            if (m->trace) printf("  move cmd %d extend %d\n", k_moves[mi], ext);
            exec(m, k_moves[mi], ext);
        } else {
            int mi = rnd_below(m, (int)(sizeof(k_move_vks)
                                        / sizeof(k_move_vks[0])));
            if (m->trace) printf("  move key %u\n", k_move_vks[mi]);
            send_key(m, k_move_vks[mi]);
        }
    } else if (roll < 68) {
        click_at_cell(m, rnd_below(m, 30), (float)rnd_below(m, 100));
    } else if (roll < 71) {
        send_wheel(m, 0, (rnd_below(m, 2) ? -1 : 1) * (rnd_below(m, 2) ? 60 : 120));
    } else if (roll < 72) {
        send_wheel(m, MK_SHIFT, (rnd_below(m, 2) ? -1 : 1) * 120);
    } else if (roll < 73) {
        m->zoom_dir = -m->zoom_dir;
        send_wheel(m, MK_CONTROL, 120 * m->zoom_dir);
    } else if (roll < 75) {
        exec(m, rnd_below(m, 2) ? BRED4CMD_SELECT_ALL
                                : BRED4CMD_CLEAR_SELECTION, false);
    } else if (roll < 80) {
        exec(m, BRED4CMD_UNDO, false);
    } else if (roll < 85) {
        exec(m, BRED4CMD_REDO, false);
    } else if (roll < 86) {
        exec(m, BRED4CMD_TOGGLE_OVERWRITE, false);
    } else if (roll < 88) {
        exec(m, BRED4CMD_OUTDENT, false);
    } else if (roll < 90) {
        exec(m, k_block_moves[rnd_below(m, (int)(sizeof(k_block_moves)
                                                       / sizeof(k_block_moves[0])))],
             true);
    } else if (roll < 91) {
        exec(m, rnd_below(m, 2) ? BRED4CMD_COPY : BRED4CMD_CUT, false);
    } else if (roll < 92) {
        exec(m, BRED4CMD_TOGGLE_WRAP, false);
    } else if (roll < 93) {
        resize_random(m);
    } else if (roll < 95 && m->clip_ok) {
        exec(m, rnd_below(m, 3) == 0 ? BRED4CMD_PASTE_PLAIN
                                     : BRED4CMD_PASTE, false);
    } else if (roll < 99) {
        static const WinEditCmd k_view_keys[] = {
            BRED4CMD_SCROLL_LINE_UP,    BRED4CMD_SCROLL_LINE_DOWN,
            BRED4CMD_SCROLL_CHAR_LEFT,  BRED4CMD_SCROLL_CHAR_RIGHT,
            BRED4CMD_SCROLL_PAGE_UP,    BRED4CMD_SCROLL_PAGE_DOWN,
            BRED4CMD_SCREEN_TOP,        BRED4CMD_SCREEN_BOTTOM,
        };
        exec(m, k_view_keys[rnd_below(m, (int)sizeof(k_view_keys)
                                         / (int)sizeof(k_view_keys[0]))],
             false);
    } else {
        static const UINT k_edit_keys[] = { VK_BACK, VK_DELETE, VK_INSERT };
        send_key(m, k_edit_keys[rnd_below(m, (int)(sizeof(k_edit_keys)
                                                  / sizeof(k_edit_keys[0])))]);
    }
}

/* ── split-only drivers ─────────────────────────────────────────────── */

void monkey_flip_pane(MonkeyEnv *m)
{
    m->cur = m->edit[1] ? 1 - m->cur : 0;
}

void monkey_hide_sibling(MonkeyEnv *m)
{
    if (m->edit[1]) ShowWindow(m->edit[1], SW_HIDE);
}

void monkey_show_sibling(MonkeyEnv *m)
{
    if (m->edit[1]) ShowWindow(m->edit[1], SW_SHOWNOACTIVATE);
}

/* ── verification ───────────────────────────────────────────────────── */

static bool invariant_fail(int *out_pane, int pane, const char *why)
{
    printf("monkey: invariant failed (pane %d): %s\n", pane, why);
    *out_pane = pane;
    return false;
}

bool monkey_invariants(MonkeyEnv *m, int *out_pane)
{
    for (int i = 0; i < 2; i++) {
        if (!m->edit[i]) continue;
        BrdView v;
        win_edit_debug_view(m->edit[i], &v);
        if (m->doc->line_count < 1)
            return invariant_fail(out_pane, i, "document has no lines");
        if (v.caret_row < 0 || v.caret_row >= m->doc->line_count)
            return invariant_fail(out_pane, i, "caret row outside the document");
        if (v.caret_col < 0
            || v.caret_col > (int)brd_doc_line_len(m->doc, v.caret_row))
            return invariant_fail(out_pane, i, "caret column outside the line");
        if (v.has_selection
            && v.sel_mode != BRD_SEL_STREAM
            && v.sel_mode != BRD_SEL_BLOCK)
            return invariant_fail(out_pane, i, "unknown selection mode");
        if (v.has_selection && v.sel_mode == BRD_SEL_STREAM) {
            int r0 = v.sel_row0, c0 = v.sel_col0;
            int r1 = v.sel_row1, c1 = v.sel_col1;
            if (r0 < 0 || r1 < r0 || r1 >= m->doc->line_count)
                return invariant_fail(out_pane, i, "selection row out of range");
            if (c0 < 0 || c0 > (int)brd_doc_line_len(m->doc, r0)
                || c1 < 0 || c1 > (int)brd_doc_line_len(m->doc, r1))
                return invariant_fail(out_pane, i, "selection column out of range");
        }
        if (v.has_selection && v.sel_mode == BRD_SEL_BLOCK) {
            /* cells may sit past EOL by design: only order and the range
             * of rows are checked here */
            if (v.wrap)
                return invariant_fail(out_pane, i, "BLOCK selection under wrap");
            if (v.blk_r0 < 0 || v.blk_r1 < v.blk_r0
                || v.blk_r1 >= m->doc->line_count)
                return invariant_fail(out_pane, i, "block rows out of range");
            if (v.blk_c0 < 0 || v.blk_c1 < v.blk_c0)
                return invariant_fail(out_pane, i, "block cells incoherent");
            if (v.caret_cell < 0)
                return invariant_fail(out_pane, i, "block caret cell unset");
        }
        uint32_t wrap_width = 0;
        uint64_t wrap_rows = 0;
        int64_t caret_vrow = -1;
        win_edit_debug_wrap(m->edit[i], &wrap_width, &wrap_rows, &caret_vrow);
        if (caret_vrow >= 0) {          /* wrap is on */
            if (wrap_width < 1
                || wrap_rows < (uint64_t)m->doc->line_count
                || (uint64_t)caret_vrow >= wrap_rows) {
                printf("monkey: wrap width %u rows %llu caret %lld lines %d\n",
                       wrap_width, (unsigned long long)wrap_rows,
                       (long long)caret_vrow, m->doc->line_count);
                return invariant_fail(out_pane, i, "wrap layout incoherent");
            }
        }
    }
    if (m->doc->line_count < 1
        || brd_doc_line(m->doc, m->doc->line_count - 1)->eol != BRD_EOL_NONE)
        return invariant_fail(out_pane, -1, "final line has an EOL");
    return true;
}

static const char *k_eol_txt[BRD_EOL_CRLF + 1] = { "", "\n", "\r", "\r\n" };
static const size_t k_eol_len[BRD_EOL_CRLF + 1] = { 0, 1, 1, 2 };

bool monkey_text_valid(const MonkeyEnv *m, int *out_pane, int *out_row,
                       size_t *out_off, const char **out_why)
{
    for (int i = 0; i < 2; i++) {
        if (!m->edit[i]) continue;
        BrdView v;
        win_edit_debug_view(m->edit[i], &v);
        if (v.wrap && v.wrap_state
            && brd_wrap_line_count(v.wrap_state) != m->doc->line_count) {
            if (out_pane) *out_pane = i;
            if (out_row) *out_row = -1;
            if (out_off) *out_off = (size_t)brd_wrap_line_count(v.wrap_state);
            if (out_why) *out_why = "wrap line count desync";
            return false;
        }
        if (v.caret_row >= 0 && v.caret_row < m->doc->line_count
            && brd_doc_snap_col(m->doc, v.caret_row, (uint32_t)v.caret_col)
               != (uint32_t)v.caret_col) {
            if (out_pane) *out_pane = i;
            if (out_row) *out_row = v.caret_row;
            if (out_off) *out_off = (size_t)v.caret_col;
            if (out_why) *out_why = "caret is not on a cluster boundary";
            return false;
        }
        if (v.has_selection && v.sel_mode == BRD_SEL_STREAM
            && v.sel_row0 >= 0 && v.sel_row0 < m->doc->line_count
            && v.sel_row1 >= 0 && v.sel_row1 < m->doc->line_count) {
            if (brd_doc_snap_col(m->doc, v.sel_row0, (uint32_t)v.sel_col0)
                    != (uint32_t)v.sel_col0
                || brd_doc_snap_col(m->doc, v.sel_row1, (uint32_t)v.sel_col1)
                    != (uint32_t)v.sel_col1) {
                if (out_pane) *out_pane = i;
                if (out_row) *out_row = v.sel_row1;
                if (out_off) *out_off = (size_t)v.sel_col1;
                if (out_why) *out_why = "selection edge is not a cluster boundary";
                return false;
            }
        }
    }
    for (int r = 0; r < m->doc->line_count; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(m->doc, r);
        if (!lb.len) continue;
        BrdTextAudit a;
        if (!brd_sesc_audit(lb.ptr, lb.len, &a)) {
            if (out_pane) *out_pane = -1;
            if (out_row) *out_row = r;
            if (out_off) *out_off = a.bad_off;
            if (out_why) *out_why = a.why ? a.why : "?";
            return false;
        }
    }
    return true;
}

uint8_t *monkey_doc_snapshot(MonkeyEnv *m, uint32_t *out_len)
{
    int last = m->doc->line_count - 1;
    if (last == 0 && brd_doc_line_len(m->doc, 0) == 0) {
        uint8_t *p = (uint8_t *)malloc(1);
        if (p) *out_len = 0;
        return p;
    }
    return brd_doc_get_text_range(m->doc, 0, 0, last,
                                  (int)brd_doc_line_len(m->doc, last),
                                  out_len);
}

bool monkey_doc_matches_raw(const MonkeyEnv *m, int *out_bad_row)
{
    const uint8_t *exp = m->file->text_buf + m->file->bom_len;
    size_t exp_len = m->file->text_len - (size_t)m->file->bom_len;

    size_t got_len = 0;
    for (int r = 0; r < m->doc->line_count; r++) {
        BrdLine *ln = brd_doc_line(m->doc, r);
        got_len += brd_doc_line_len(m->doc, r);
        got_len += k_eol_len[ln->eol];
    }
    if (got_len != exp_len) { *out_bad_row = -1; return false; }

    size_t off = 0;
    for (int r = 0; r < m->doc->line_count; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(m->doc, r);
        if (lb.len && memcmp(exp + off, lb.ptr, lb.len) != 0) {
            *out_bad_row = r;
            return false;
        }
        off += lb.len;
        uint8_t eol = brd_doc_line(m->doc, r)->eol;
        if (memcmp(exp + off, k_eol_txt[eol], k_eol_len[eol]) != 0) {
            *out_bad_row = r;
            return false;
        }
        off += k_eol_len[eol];
    }
    return true;
}

bool monkey_clip_prime(MonkeyEnv *m)
{
    /* the fake clipboard: the run must never touch the system one */
    static const char junk_utf8[] =
        "monkey\r\n\xE3\x81\xA6\xE3\x82\xB9\xE3\x83\x88"
        "\t\xE8\xB2\xBC\xE3\x82\x8A\xE4\xBB\x98\xE3\x81\x91";
    win_edit_use_fake_clipboard((const uint8_t *)junk_utf8,
                                (uint32_t)(sizeof(junk_utf8) - 1));
    (void)m;
    return true;
}

void monkey_clip_prime_indent(MonkeyEnv *m)
{
    uint8_t buf[256];
    uint32_t n = 0;
    int lines = 1 + rnd_below(m, 4);
    for (int l = 0; l < lines; l++) {
        int indent = rnd_below(m, 9);
        int text = 1 + rnd_below(m, 3);
        for (int k = 0; k < indent; k++)
            buf[n++] = (uint8_t)(rnd_below(m, 2) ? ' ' : '\t');
        for (int k = 0; k < text; k++)
            buf[n++] = (uint8_t)('a' + rnd_below(m, 26));
        if (l + 1 < lines || rnd_below(m, 2))
            buf[n++] = '\r', buf[n++] = '\n';
    }
    win_edit_use_fake_clipboard(buf, n);
}