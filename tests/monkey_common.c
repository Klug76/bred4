/* tests/monkey_common.c — see monkey_common.h. */
#include "monkey_common.h"
#include "test_vmem.h"
#include "core/brd_grid.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TIMER_SCAN 3

void monkey_seed(MonkeyEnv *m, uint32_t seed)
{
    memset(m, 0, sizeof(*m));
    m->rng      = seed;
    m->zoom_dir = 1;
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
    brd_grid_recompute_max_cells(m->doc);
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
    SendMessageW(edit_of(m), WM_CHAR, (WPARAM)ch, 0);
}

static void send_key(MonkeyEnv *m, UINT vk)
{
    SendMessageW(edit_of(m), WM_KEYDOWN, (WPARAM)vk, 0);
}

static void send_wheel(MonkeyEnv *m, WORD mods, int delta)
{
    SendMessageW(edit_of(m), WM_MOUSEWHEEL,
                 MAKEWPARAM(mods, (short)delta), 0);
}

static void click_at_cell(MonkeyEnv *m, int row, float cell)
{
    float cw, lh, pl, pt, pr;
    win_edit_debug_geometry(edit_of(m), m->doc, &cw, &lh, &pl, &pt, &pr);
    (void)pr;
    int x = (int)(pl + cell * cw);
    int y = (int)(pt + ((float)row + 0.5f) * lh);
    SendMessageW(edit_of(m), WM_LBUTTONDOWN, 0, MAKELPARAM((short)x, (short)y));
    SendMessageW(edit_of(m), WM_LBUTTONUP, 0, MAKELPARAM((short)x, (short)y));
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

/* ── the op table (weights match the single-pane baseline) ──────────── */

void monkey_op(MonkeyEnv *m)
{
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

    int roll = rnd_below(m, 100);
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
        if (rnd_below(m, 2))
            exec(m, k_moves[rnd_below(m, (int)(sizeof(k_moves)
                                                     / sizeof(k_moves[0])))],
                 rnd_below(m, 4) == 0);
        else
            send_key(m, k_move_vks[rnd_below(m, (int)(sizeof(k_move_vks)
                                                        / sizeof(k_move_vks[0])))]);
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
    } else if (roll < 92) {
        exec(m, rnd_below(m, 2) ? BRED4CMD_COPY : BRED4CMD_CUT, false);
    } else if (roll < 94 && m->clip_ok) {
        exec(m, BRED4CMD_PASTE, false);
    } else if (roll < 98) {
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

bool monkey_invariants(MonkeyEnv *m, int *out_pane)
{
    for (int i = 0; i < 2; i++) {
        if (!m->edit[i]) continue;
        BrdView v;
        win_edit_debug_view(m->edit[i], &v);
        if (m->doc->line_count < 1)            { *out_pane = i; return false; }
        if (v.caret_row < 0
            || v.caret_row >= m->doc->line_count) { *out_pane = i; return false; }
        if (v.caret_col < 0
            || v.caret_col > (int)brd_doc_line_len(m->doc, v.caret_row)) {
            *out_pane = i;
            return false;
        }
        if (v.has_selection
            && v.sel_mode != BRD_SEL_STREAM
            && v.sel_mode != BRD_SEL_BLOCK)    { *out_pane = i; return false; }
        if (v.has_selection && v.sel_mode == BRD_SEL_STREAM) {
            int r0 = v.sel_row0, c0 = v.sel_col0;
            int r1 = v.sel_row1, c1 = v.sel_col1;
            if (r0 < 0 || r1 < r0 || r1 >= m->doc->line_count) {
                *out_pane = i;
                return false;
            }
            if (c0 < 0 || c0 > (int)brd_doc_line_len(m->doc, r0)
                || c1 < 0 || c1 > (int)brd_doc_line_len(m->doc, r1)) {
                *out_pane = i;
                return false;
            }
        }
    }
    if (m->doc->line_count < 1
        || brd_doc_line(m->doc, m->doc->line_count - 1)->eol != BRD_EOL_NONE)
        { *out_pane = -1; return false; }
    return true;
}

static const char *k_eol_txt[BRD_EOL_CRLF + 1] = { "", "\n", "\r", "\r\n" };
static const size_t k_eol_len[BRD_EOL_CRLF + 1] = { 0, 1, 1, 2 };

bool monkey_doc_matches_raw(const MonkeyEnv *m, int *out_bad_row)
{
    const uint8_t *exp = m->file->raw_buf + m->file->bom_len;
    size_t exp_len = m->file->raw_size - (size_t)m->file->bom_len;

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