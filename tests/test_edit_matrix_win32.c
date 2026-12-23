/*
 * tests/test_edit_matrix_win32.c — deterministic keyboard matrix.
 *
 * Every case installs an exact document + caret/anchor, dispatches one
 * input through the real edit-control path, then checks the document
 * bytes, caret, selection and (where requested) one-step undo/redo.
 * A separate sweep runs every destructive action over many document and
 * selection shapes and checks structural invariants + undo/redo bytes.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "utest.h"
#include "platform/win32/win_edit.h"
#include "platform/win32/win_toast.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_grid.h"
#include "core/brd_save.h"
#include "test_vmem.h"
#include "platform/win32/win_log.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>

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

static HWND g_edit;
static FloPool *g_pool;
static BrdFile *g_file;
static BrdDoc *g_doc;
static int g_fail;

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
    brd_cells_recompute_max(g_doc);
    win_edit_set_doc(g_edit, g_doc);
    win_edit_set_vspace(g_edit, false);
}

static void send_char(WCHAR ch)
{
    SendMessageW(g_edit, WM_CHAR, (WPARAM)ch, 0);
}

static void exec_cmd(WinEditCmd cmd, bool extend)
{
    win_edit_exec_command(g_edit, cmd, extend);
}

static BrdView cur_view(void)
{
    BrdView v;
    win_edit_debug_view(g_edit, &v);
    return v;
}

static void cur_state(BrdView *v, int *ar, int *ac, int *br, int *bc)
{
    win_edit_debug_selection(g_edit, v, ar, ac, br, bc);
}

static uint8_t *doc_bytes(uint32_t *out_len)
{
    BrdSaveOpts opts = { .encoding = BRD_ENC_UTF8,
                         .eol_override = BRD_EOL_NONE, .bom = false };
    size_t n = 0;
    uint8_t *p = brd_doc_serialize(g_doc, &opts, &n, NULL);
    *out_len = (uint32_t)n;
    return p;
}

static void fake_clip(const char *s)
{
    win_edit_use_fake_clipboard((const uint8_t *)s, (uint32_t)strlen(s));
}

static char *clip_copy(uint32_t *out_len)
{
    uint8_t *p = win_edit_fake_clipboard_copy(out_len);
    return (char *)p;
}

static void print_bytes(const uint8_t *p, uint32_t n)
{
    fputc('"', stderr);
    for (uint32_t i = 0; i < n; i++) {
        unsigned ch = p ? p[i] : 0;
        if (ch == '\r') fputs("\\r", stderr);
        else if (ch == '\n') fputs("\\n", stderr);
        else if (ch == '\t') fputs("\\t", stderr);
        else if (ch >= 32 && ch < 127) fputc((int)ch, stderr);
        else fprintf(stderr, "\\x%02X", ch);
    }
    fputc('"', stderr);
}

typedef enum {
    IN_CHAR,
    IN_CMD,
    IN_HOTKEY,
    IN_TAB
} InputKind;

typedef struct {
    const char *name;
    const char *doc;
    int caret_row, caret_col;
    int anchor_row, anchor_col;      /* -1 => no selection */
    InputKind kind;
    WinEditCmd cmd;
    bool extend;
    WCHAR ch, ch2;
    UINT vk;
    bool ctrl, alt, shift;
    const char *clip;                /* primed fake clipboard */
    const char *expect_doc;          /* NULL => unchanged */
    const char *expect_clip;         /* NULL => no check; "" => empty */
    int exp_row, exp_col;
    int exp_has_sel;                 /* -1 => don't check */
    int exp_mode;
    int exp_r0, exp_c0, exp_r1, exp_c1;
    int exp_arow, exp_acol;          /* -1 => don't check */
    bool check_undo;
    bool undo_view;
    bool redo_sel;
    BrdIndentMode mode;
} Case;

typedef struct {
    uint8_t *bytes;
    uint32_t len;
    BrdView view;
    int arow, acol, brow, bcell;
} Snapshot;

static void snap_take(Snapshot *s)
{
    s->bytes = doc_bytes(&s->len);
    cur_state(&s->view, &s->arow, &s->acol, &s->brow, &s->bcell);
}

static void snap_free(Snapshot *s)
{
    free(s->bytes);
    s->bytes = NULL;
}

static bool bytes_eq(const uint8_t *a, uint32_t alen, const char *b)
{
    size_t blen = strlen(b);
    return alen == blen && (blen == 0 || (a && memcmp(a, b, blen) == 0));
}

static void fail_msg(const Case *c, const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "FAIL [%s] ", c ? c->name : "?");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    g_fail++;
}

static bool view_eq(const BrdView *a, int aar, int aac, int abr, int abc,
                    const BrdView *b, int bar, int bac, int bbr, int bbc)
{
    return a->caret_row == b->caret_row && a->caret_col == b->caret_col
        && a->has_selection == b->has_selection
        && a->sel_mode == b->sel_mode
        && a->overwrite == b->overwrite
        && a->show_invisibles == b->show_invisibles
        && a->show_crosshair == b->show_crosshair
        && a->h_scroll == b->h_scroll && a->v_scroll == b->v_scroll
        && (!a->has_selection
            || (a->sel_row0 == b->sel_row0 && a->sel_col0 == b->sel_col0
                && a->sel_row1 == b->sel_row1 && a->sel_col1 == b->sel_col1))
        && aar == bar && aac == bac && abr == bbr && abc == bbc;
}

static void set_state(const Case *c)
{
    if (c->anchor_row >= 0)
        win_edit_debug_set_selection(g_edit, c->anchor_row, c->anchor_col,
                                     c->caret_row, c->caret_col);
    else
        win_edit_debug_set_selection(g_edit, c->caret_row, c->caret_col,
                                     c->caret_row, c->caret_col);
}

static void dispatch(const Case *c)
{
    switch (c->kind) {
    case IN_CHAR:
        send_char(c->ch);
        if (c->ch2) send_char(c->ch2);
        break;
    case IN_CMD:
        exec_cmd(c->cmd, c->extend);
        break;
    case IN_HOTKEY:
        win_edit_debug_hotkey(g_edit, c->vk, c->ctrl, c->alt, c->shift);
        break;
    case IN_TAB:
        win_edit_debug_tab(g_edit, c->shift);
        break;
    }
}

static void check_expected(const Case *c, const uint8_t *bytes, uint32_t len)
{
    const char *expect = c->expect_doc ? c->expect_doc : c->doc;
    if (!bytes_eq(bytes, len, expect)) {
        fail_msg(c, "doc mismatch\n  expected ");
        print_bytes((const uint8_t *)expect, (uint32_t)strlen(expect));
        fputs("\n  actual   ", stderr);
        print_bytes(bytes, len);
        fputc('\n', stderr);
    }

    BrdView v;
    int ar, ac, br, bc;
    cur_state(&v, &ar, &ac, &br, &bc);

    if (v.caret_row != c->exp_row || v.caret_col != c->exp_col)
        fail_msg(c, "caret expected (%d,%d) actual (%d,%d)",
                 c->exp_row, c->exp_col, v.caret_row, v.caret_col);

    if (c->exp_has_sel >= 0) {
        int has = v.has_selection ? 1 : 0;
        if (has != c->exp_has_sel)
            fail_msg(c, "has_selection expected %d actual %d",
                     c->exp_has_sel, has);
        if (c->exp_has_sel == 1) {
            if ((int)v.sel_mode != c->exp_mode)
                fail_msg(c, "sel_mode expected %d actual %d",
                         c->exp_mode, (int)v.sel_mode);
            if (v.sel_row0 != c->exp_r0 || v.sel_col0 != c->exp_c0
                || v.sel_row1 != c->exp_r1 || v.sel_col1 != c->exp_c1)
                fail_msg(c, "selection expected (%d,%d)-(%d,%d) "
                            "actual (%d,%d)-(%d,%d)",
                         c->exp_r0, c->exp_c0, c->exp_r1, c->exp_c1,
                         v.sel_row0, v.sel_col0, v.sel_row1, v.sel_col1);
        }
    }
    if (c->exp_has_sel == 1 && c->exp_arow >= 0
        && (ar != c->exp_arow || ac != c->exp_acol))
        fail_msg(c, "anchor expected (%d,%d) actual (%d,%d)",
                 c->exp_arow, c->exp_acol, ar, ac);

    if (c->expect_clip) {
        uint32_t clen = 0;
        char *clip = clip_copy(&clen);
        if (!bytes_eq((const uint8_t *)clip, clen, c->expect_clip))
            fail_msg(c, "clipboard expected \"%s\" actual len %u",
                     c->expect_clip, clen);
        free(clip);
    }
}

static void run_case(const Case *c)
{
    open_text(c->doc);
    brd_doc_set_indent_mode(g_doc, c->mode);
    fake_clip("");
    set_state(c);
    if (c->clip) fake_clip(c->clip);

    Snapshot pre;
    snap_take(&pre);
    dispatch(c);
    Snapshot post;
    snap_take(&post);

    check_expected(c, post.bytes, post.len);

    if (c->check_undo) {
        exec_cmd(BRED4CMD_UNDO, false);

        uint32_t ulen = 0;
        uint8_t *u = doc_bytes(&ulen);
        bool same = pre.len == ulen
                 && (ulen == 0 || (u && memcmp(u, pre.bytes, ulen) == 0));
        if (!same) {
            fail_msg(c, "undo doc mismatch\n  expected ");
            print_bytes(pre.bytes, pre.len);
            fputs("\n  actual   ", stderr);
            print_bytes(u, ulen);
            fputc('\n', stderr);
        }
        free(u);

        if (c->undo_view) {
            BrdView uv;
            int uar, uac, ubr, ubc;
            cur_state(&uv, &uar, &uac, &ubr, &ubc);
            if (!view_eq(&uv, uar, uac, ubr, ubc,
                         &pre.view, pre.arow, pre.acol, pre.brow, pre.bcell))
                fail_msg(c, "undo view differs");
        }

        exec_cmd(BRED4CMD_REDO, false);
        uint32_t rlen = 0;
        uint8_t *r = doc_bytes(&rlen);
        bool rsame = post.len == rlen
                  && (rlen == 0 || (r && memcmp(r, post.bytes, rlen) == 0));
        if (!rsame) {
            fail_msg(c, "redo doc mismatch\n  expected ");
            print_bytes(post.bytes, post.len);
            fputs("\n  actual   ", stderr);
            print_bytes(r, rlen);
            fputc('\n', stderr);
        }
        free(r);

        BrdView rv;
        int rar, rac, rbr, rbc;
        cur_state(&rv, &rar, &rac, &rbr, &rbc);
        if (rv.caret_row != post.view.caret_row
            || rv.caret_col != post.view.caret_col)
            fail_msg(c, "redo caret expected (%d,%d) actual (%d,%d)",
                     post.view.caret_row, post.view.caret_col,
                     rv.caret_row, rv.caret_col);
        if (c->redo_sel && !view_eq(&rv, rar, rac, rbr, rbc,
                                    &post.view, post.arow, post.acol,
                                    post.brow, post.bcell))
            fail_msg(c, "redo view differs");
    }

    snap_free(&pre);
    snap_free(&post);
}

/* ── environment ───────────────────────────────────────────────────── */

static LRESULT CALLBACK parent_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == BRED4WM_DOC_CHANGED) {
        HWND src = (HWND)wp;
        if (g_edit && g_edit != src)
            SendMessageW(g_edit, BRED4WM_DOC_APPLY, 0, lp);
        return 0;
    }
    if (m == BRED4WM_SCAN_PUBLISHED) {
        if (g_edit) SendMessageW(g_edit, BRED4WM_SCAN_PUBLISHED, 0, 0);
        return 0;
    }
    if (m == BRED4WM_SET_INVIS) {
        if (g_edit) win_edit_set_invisibles(g_edit, wp != 0);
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
    wc.lpszClassName = L"Bred4MatrixTestParent";
    if (!RegisterClassExW(&wc)) return false;

    HWND parent = CreateWindowExW(0, L"Bred4MatrixTestParent", L"t",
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

#define D3 "abc\r\ndef\r\nghi"

#define NO_SEL(r, c)      .caret_row = (r), .caret_col = (c), .anchor_row = -1
#define SEL(ar, ac, cr, cc) .caret_row = (cr), .caret_col = (cc), \
                            .anchor_row = (ar), .anchor_col = (ac)
#define EXP(r, c)         .exp_row = (r), .exp_col = (c), .exp_has_sel = 0
#define EXP_SEL(er, ec, r0, c0, r1, c1, ar, ac) \
                          .exp_row = (er), .exp_col = (ec), \
                          .exp_has_sel = 1, .exp_mode = BRD_SEL_STREAM, \
                          .exp_r0 = (r0), .exp_c0 = (c0), \
                          .exp_r1 = (r1), .exp_c1 = (c1), \
                          .exp_arow = (ar), .exp_acol = (ac)
#define UNDO_OK           .check_undo = true, .undo_view = true
#define UNDO_BYTES        .check_undo = true, .undo_view = false

/* ── Tab / Shift+Tab ────────────────────────────────────────────────── */

static const Case k_tab[] = {
    { .name="tab-empty", .doc="", NO_SEL(0,0), .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="\t", EXP(0,1), UNDO_OK },
    { .name="tab-inline-ltr", .doc=D3, SEL(0,1,0,2), .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="a\tc\r\ndef\r\nghi", EXP(0,2), UNDO_OK },
    { .name="tab-inline-rtl", .doc=D3, SEL(0,2,0,1), .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="a\tc\r\ndef\r\nghi", EXP(0,2), UNDO_OK },
    { .name="tab-whole-line", .doc=D3, SEL(0,0,0,3), .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="\t\r\ndef\r\nghi", EXP(0,1), UNDO_OK },
    { .name="tab-2line-mid", .doc=D3, SEL(0,1,1,2), .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="\tabc\r\n\tdef\r\nghi",
      EXP_SEL(1,3, 0,2,1,3, 0,2), UNDO_OK, .redo_sel=true },
    { .name="tab-3line-mid", .doc=D3, SEL(0,1,2,2), .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="\tabc\r\n\tdef\r\n\tghi",
      EXP_SEL(2,3, 0,2,2,3, 0,2), UNDO_OK, .redo_sel=true },
    { .name="tab-3line-rtl", .doc=D3, SEL(2,2,0,1), .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="\tabc\r\n\tdef\r\n\tghi",
      EXP_SEL(0,2, 0,2,2,3, 2,3), UNDO_OK, .redo_sel=true },
    { .name="tab-end-col0", .doc=D3, SEL(0,0,1,0), .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="\tabc\r\ndef\r\nghi",
      EXP_SEL(1,0, 0,0,1,0, 0,0), UNDO_OK, .redo_sel=true },
    { .name="tab-rtl-top-col0", .doc=D3, SEL(1,0,0,0), .kind=IN_CHAR,
      .ch=L'\t', .expect_doc="\tabc\r\ndef\r\nghi",
      EXP_SEL(0,0, 0,0,1,0, 1,0), UNDO_OK, .redo_sel=true },
    { .name="tab-2line-end0", .doc=D3, SEL(0,0,2,0), .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="\tabc\r\n\tdef\r\nghi",
      EXP_SEL(2,0, 0,0,2,0, 0,0), UNDO_OK, .redo_sel=true },
    { .name="tab-empty-middle", .doc="a\r\n\r\nb", SEL(0,0,2,1),
      .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="\ta\r\n\t\r\n\tb",
      EXP_SEL(2,2, 0,0,2,2, 0,0), UNDO_OK, .redo_sel=true },
    { .name="tab-whole-two-lines", .doc=D3, SEL(0,0,1,3),
      .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="\tabc\r\n\tdef\r\nghi",
      EXP_SEL(1,4, 0,0,1,4, 0,0), UNDO_OK, .redo_sel=true },
    { .name="tab-last-noeol", .doc="abc\r\ndef", SEL(0,0,1,3),
      .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="\tabc\r\n\tdef",
      EXP_SEL(1,4, 0,0,1,4, 0,0), UNDO_OK, .redo_sel=true },
    { .name="tab-lf", .doc="abc\ndef\nghi", SEL(0,1,1,2),
      .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="\tabc\n\tdef\nghi",
      EXP_SEL(1,3, 0,2,1,3, 0,2), UNDO_OK, .redo_sel=true },
    { .name="tab-single-line-doc", .doc="abc", SEL(0,0,0,3),
      .kind=IN_CHAR, .ch=L'\t', .expect_doc="\t", EXP(0,1), UNDO_OK },
};

static const Case k_outdent[] = {
    { .name="outdent-empty", .doc="", NO_SEL(0,0), .kind=IN_TAB, .shift=true,
      EXP(0,0) },
    { .name="outdent-noop", .doc="abc", NO_SEL(0,2), .kind=IN_TAB, .shift=true,
      EXP(0,2) },
    { .name="outdent-tab-line", .doc="\tabc\r\ndef\r\nghi", NO_SEL(0,1),
      .kind=IN_TAB, .shift=true, .expect_doc="abc\r\ndef\r\nghi",
      EXP(0,0), UNDO_OK },
    { .name="outdent-spaces", .doc="    abc", NO_SEL(0,6),
      .kind=IN_TAB, .shift=true, .expect_doc="abc", EXP(0,2), UNDO_OK },
    { .name="outdent-2spaces", .doc="  abc", NO_SEL(0,3),
      .kind=IN_TAB, .shift=true, .expect_doc="abc", EXP(0,1), UNDO_OK },
    { .name="outdent-single-sel", .doc="    abc", SEL(0,4,0,6),
      .kind=IN_TAB, .shift=true, .expect_doc="abc",
      EXP_SEL(0,2, 0,0,0,2, 0,0), UNDO_OK, .redo_sel=true },
    { .name="outdent-single-sel-rtl", .doc="    abc", SEL(0,6,0,4),
      .kind=IN_TAB, .shift=true, .expect_doc="abc",
      EXP_SEL(0,0, 0,0,0,2, 0,2), UNDO_OK, .redo_sel=true },
    { .name="outdent-whole-line", .doc="    abc", SEL(0,0,0,7),
      .kind=IN_TAB, .shift=true, .expect_doc="abc",
      EXP_SEL(0,3, 0,0,0,3, 0,0), UNDO_OK, .redo_sel=true },
    { .name="outdent-mixed-3", .doc="\ta\r\n    b\r\n  c\r\nd",
      SEL(0,1,2,2), .kind=IN_TAB, .shift=true,
      .expect_doc="a\r\nb\r\nc\r\nd",
      EXP_SEL(2,0, 0,0,2,0, 0,0), UNDO_OK, .redo_sel=true },
    { .name="outdent-end0", .doc="\ta\r\n    b\r\n  c", SEL(0,0,1,0),
      .kind=IN_TAB, .shift=true, .expect_doc="a\r\n    b\r\n  c",
      EXP_SEL(1,0, 0,0,1,0, 0,0), UNDO_OK, .redo_sel=true },
    { .name="outdent-end0-two", .doc="\ta\r\n    b\r\n  c", SEL(0,0,2,0),
      .kind=IN_TAB, .shift=true, .expect_doc="a\r\nb\r\n  c",
      EXP_SEL(2,0, 0,0,2,0, 0,0), UNDO_OK, .redo_sel=true },
    { .name="outdent-empty-last", .doc="\ta\r\n\t", SEL(0,0,1,1),
      .kind=IN_TAB, .shift=true, .expect_doc="a\r\n",
      EXP_SEL(1,0, 0,0,1,0, 0,0), UNDO_OK, .redo_sel=true },
    { .name="outdent-mixed-noop-row", .doc="abc\r\n  def", SEL(0,0,1,2),
      .kind=IN_TAB, .shift=true, .expect_doc="abc\r\ndef",
      EXP_SEL(1,0, 0,0,1,0, 0,0), UNDO_OK, .redo_sel=true },
};

static const Case k_tab_spaces[] = {
    { .name="spaces-empty", .doc="", NO_SEL(0,0), .kind=IN_CHAR, .ch=L'\t',
      .mode=BRD_INDENT_SPACES, .expect_doc="    ", EXP(0,4), UNDO_OK },
    { .name="spaces-after-char", .doc="ab", NO_SEL(0,2), .kind=IN_CHAR,
      .ch=L'\t', .mode=BRD_INDENT_SPACES, .expect_doc="ab  ", EXP(0,4), UNDO_OK },
    { .name="spaces-after-4", .doc="abcd", NO_SEL(0,4), .kind=IN_CHAR,
      .ch=L'\t', .mode=BRD_INDENT_SPACES, .expect_doc="abcd    ", EXP(0,8), UNDO_OK },
    { .name="spaces-after-cjk", .doc="\xE4\xBD\xA0", NO_SEL(0,3),
      .kind=IN_CHAR, .ch=L'\t', .mode=BRD_INDENT_SPACES,
      .expect_doc="\xE4\xBD\xA0  ", EXP(0,5), UNDO_OK },
    { .name="spaces-replace-sel", .doc="abcd", SEL(0,1,0,3),
      .kind=IN_CHAR, .ch=L'\t', .mode=BRD_INDENT_SPACES,
      .expect_doc="a   d", EXP(0,4), UNDO_OK },
    { .name="spaces-2line", .doc=D3, SEL(0,1,1,2), .kind=IN_CHAR,
      .ch=L'\t', .mode=BRD_INDENT_SPACES,
      .expect_doc="    abc\r\n    def\r\nghi",
      EXP_SEL(1,6, 0,5,1,6, 0,5), UNDO_OK, .redo_sel=true },
};

static const Case k_tab_auto[] = {
    { .name="auto-spaces-context", .doc="  a\r\n  b", NO_SEL(0,3),
      .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="  a \r\n  b", EXP(0,4), UNDO_OK },
    { .name="auto-tabs-context", .doc="\ta\r\n\tb", NO_SEL(0,2),
      .kind=IN_CHAR, .ch=L'\t',
      .expect_doc="\ta\t\r\n\tb", EXP(0,3), UNDO_OK },
    { .name="auto-empty-doc", .doc="", NO_SEL(0,0), .kind=IN_CHAR,
      .ch=L'\t', .expect_doc="\t", EXP(0,1), UNDO_OK },
};

static const Case k_outdent_spaces[] = {
    { .name="spaces-outdent-4", .doc="    abc", NO_SEL(0,6),
      .kind=IN_TAB, .shift=true, .mode=BRD_INDENT_SPACES,
      .expect_doc="abc", EXP(0,2), UNDO_OK },
    { .name="spaces-outdent-mixed", .doc="    a\r\n\tb", SEL(0,4,1,2),
      .kind=IN_TAB, .shift=true, .mode=BRD_INDENT_SPACES,
      .expect_doc="a\r\nb",
      EXP_SEL(1,1, 0,0,1,1, 0,0), UNDO_OK, .redo_sel=true },
};

/* ── typing / Enter ─────────────────────────────────────────────────── */

static const Case k_type[] = {
    { .name="type-no-sel", .doc=D3, NO_SEL(0,1), .kind=IN_CHAR, .ch=L'X',
      .expect_doc="aXbc\r\ndef\r\nghi", EXP(0,2), UNDO_OK },
    { .name="type-inline-ltr", .doc=D3, SEL(0,1,0,2), .kind=IN_CHAR, .ch=L'X',
      .expect_doc="aXc\r\ndef\r\nghi", EXP(0,2), UNDO_OK },
    { .name="type-inline-rtl", .doc=D3, SEL(0,2,0,1), .kind=IN_CHAR, .ch=L'X',
      .expect_doc="aXc\r\ndef\r\nghi", EXP(0,2), UNDO_OK },
    { .name="type-2line-mid", .doc=D3, SEL(0,1,1,2), .kind=IN_CHAR, .ch=L'X',
      .expect_doc="aXf\r\nghi", EXP(0,2), UNDO_OK },
    { .name="type-3line-mid", .doc=D3, SEL(0,1,2,2), .kind=IN_CHAR, .ch=L'X',
      .expect_doc="aXi", EXP(0,2), UNDO_OK },
    { .name="type-whole-line", .doc=D3, SEL(0,0,0,3), .kind=IN_CHAR, .ch=L'X',
      .expect_doc="X\r\ndef\r\nghi", EXP(0,1), UNDO_OK },
    { .name="type-rows", .doc=D3, SEL(0,0,1,0), .kind=IN_CHAR, .ch=L'X',
      .expect_doc="Xdef\r\nghi", EXP(0,1), UNDO_OK },
    { .name="type-empty-doc", .doc="", NO_SEL(0,0), .kind=IN_CHAR, .ch=L'a',
      .expect_doc="a", EXP(0,1), UNDO_OK },
    { .name="type-cyrillic", .doc="abc", NO_SEL(0,1), .kind=IN_CHAR,
      .ch=(WCHAR)0x042F, .expect_doc="a\xD0\xAF""bc", EXP(0,3), UNDO_OK },
    { .name="type-cjk", .doc="abc", NO_SEL(0,1), .kind=IN_CHAR,
      .ch=(WCHAR)0x4F60, .expect_doc="a\xE4\xBD\xA0""bc", EXP(0,4),
      UNDO_OK },
    { .name="type-emoji", .doc="abc", NO_SEL(0,1), .kind=IN_CHAR,
      .ch=(WCHAR)0xD83D, .ch2=(WCHAR)0xDE00,
      .expect_doc="a\xF0\x9F\x98\x80""bc", EXP(0,5), UNDO_OK },
    { .name="type-tab-no-sel", .doc="abc", NO_SEL(0,1), .kind=IN_CHAR,
      .ch=L'\t', .expect_doc="a\tbc", EXP(0,2), UNDO_OK },
};

static const Case k_enter[] = {
    { .name="enter-mid", .doc=D3, NO_SEL(0,1), .kind=IN_CHAR, .ch=L'\r',
      .expect_doc="a\r\nbc\r\ndef\r\nghi", EXP(1,0), UNDO_OK },
    { .name="enter-start", .doc=D3, NO_SEL(0,0), .kind=IN_CHAR, .ch=L'\r',
      .expect_doc="\r\nabc\r\ndef\r\nghi", EXP(1,0), UNDO_OK },
    { .name="enter-end", .doc=D3, NO_SEL(0,3), .kind=IN_CHAR, .ch=L'\r',
      .expect_doc="abc\r\n\r\ndef\r\nghi", EXP(1,0), UNDO_OK },
    { .name="enter-empty-doc", .doc="", NO_SEL(0,0), .kind=IN_CHAR, .ch=L'\r',
      .expect_doc="\r\n", EXP(1,0), UNDO_OK },
    { .name="enter-last-end", .doc="abc\r\ndef", NO_SEL(1,3),
      .kind=IN_CHAR, .ch=L'\r', .expect_doc="abc\r\ndef\r\n", EXP(2,0),
      UNDO_OK },
    { .name="enter-sel-inline", .doc=D3, SEL(0,1,0,2), .kind=IN_CHAR,
      .ch=L'\r', .expect_doc="a\r\nc\r\ndef\r\nghi", EXP(1,0), UNDO_OK },
    { .name="enter-sel-2line", .doc=D3, SEL(0,1,1,2), .kind=IN_CHAR,
      .ch=L'\r', .expect_doc="a\r\nf\r\nghi", EXP(1,0), UNDO_OK },
    { .name="enter-rows", .doc=D3, SEL(0,0,1,0), .kind=IN_CHAR, .ch=L'\r',
      .expect_doc="\r\ndef\r\nghi", EXP(1,0), UNDO_OK },
    { .name="enter-lf-doc", .doc="abc\ndef", NO_SEL(0,1), .kind=IN_CHAR,
      .ch=L'\r', .expect_doc="a\nbc\ndef", EXP(1,0), UNDO_OK },
};

static const Case k_enter_indent[] = {
    { .name="enter-indent-space-end", .doc="  abc", NO_SEL(0,5),
      .kind=IN_CHAR, .ch=L'\r', .expect_doc="  abc\r\n  ", EXP(1,2),
      UNDO_OK },
    { .name="enter-indent-space-mid", .doc="    abc", NO_SEL(0,5),
      .kind=IN_CHAR, .ch=L'\r', .expect_doc="    a\r\n    bc", EXP(1,4),
      UNDO_OK },
    { .name="enter-indent-col0", .doc="  abc", NO_SEL(0,0),
      .kind=IN_CHAR, .ch=L'\r', .expect_doc="\r\n  abc", EXP(1,0),
      UNDO_OK },
    { .name="enter-indent-inside", .doc="  abc", NO_SEL(0,1),
      .kind=IN_CHAR, .ch=L'\r', .expect_doc=" \r\n abc", EXP(1,0),
      UNDO_OK },
    { .name="enter-indent-tab-end", .doc="\t\tabc", NO_SEL(0,5),
      .kind=IN_CHAR, .ch=L'\r', .expect_doc="\t\tabc\r\n\t\t", EXP(1,2),
      UNDO_OK },
    { .name="enter-indent-tab-mid", .doc="\t\tabc", NO_SEL(0,4),
      .kind=IN_CHAR, .ch=L'\r', .expect_doc="\t\tab\r\n\t\tc", EXP(1,2),
      UNDO_OK },
    { .name="enter-indent-mixed-ws", .doc=" \tabc", NO_SEL(0,4),
      .kind=IN_CHAR, .ch=L'\r', .expect_doc=" \tab\r\n \tc", EXP(1,2),
      UNDO_OK },
    { .name="enter-indent-ws-only", .doc="    ", NO_SEL(0,4),
      .kind=IN_CHAR, .ch=L'\r', .expect_doc="    \r\n    ", EXP(1,4),
      UNDO_OK },
    { .name="enter-indent-ws-only-inside", .doc="    ", NO_SEL(0,2),
      .kind=IN_CHAR, .ch=L'\r', .expect_doc="  \r\n  ", EXP(1,0),
      UNDO_OK },
    { .name="enter-indent-sel-inline", .doc="  abc", SEL(0,2,0,4),
      .kind=IN_CHAR, .ch=L'\r', .expect_doc="  \r\n  c", EXP(1,2),
      UNDO_OK },
    { .name="enter-indent-sel-2line", .doc="  abc\r\n  def",
      SEL(0,2,1,2), .kind=IN_CHAR, .ch=L'\r',
      .expect_doc="  \r\n  def", EXP(1,2), UNDO_OK },
    { .name="enter-indent-sel-removes-indent", .doc="  abc", SEL(0,0,0,2),
      .kind=IN_CHAR, .ch=L'\r', .expect_doc="\r\nabc", EXP(1,0),
      UNDO_OK },
};

/* ── Backspace / Delete ─────────────────────────────────────────────── */

static const Case k_backspace[] = {
    { .name="bs-start", .doc="abc", NO_SEL(0,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_BACK, EXP(0,0) },
    { .name="bs-mid", .doc="abc", NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_BACK, .expect_doc="bc", EXP(0,0), UNDO_OK },
    { .name="bs-line-merge", .doc=D3, NO_SEL(1,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_BACK, .expect_doc="abcdef\r\nghi", EXP(0,3),
      UNDO_OK },
    { .name="bs-last-merge", .doc=D3, NO_SEL(2,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_BACK, .expect_doc="abc\r\ndefghi", EXP(1,3),
      UNDO_OK },
    { .name="bs-inline-ltr", .doc=D3, SEL(0,1,0,2), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_BACK, .expect_doc="ac\r\ndef\r\nghi", EXP(0,1),
      UNDO_OK },
    { .name="bs-inline-rtl", .doc=D3, SEL(0,2,0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_BACK, .expect_doc="ac\r\ndef\r\nghi", EXP(0,1),
      UNDO_OK },
    { .name="bs-2line", .doc=D3, SEL(0,1,1,2), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_BACK, .expect_doc="af\r\nghi", EXP(0,1),
      UNDO_OK },
    { .name="bs-whole-line", .doc=D3, SEL(0,0,0,3), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_BACK, .expect_doc="\r\ndef\r\nghi", EXP(0,0),
      UNDO_OK },
    { .name="bs-rows", .doc=D3, SEL(0,0,1,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_BACK, .expect_doc="def\r\nghi", EXP(0,0),
      UNDO_OK },
    { .name="bs-empty-doc", .doc="", NO_SEL(0,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_BACK, EXP(0,0) },
    { .name="bs-cyrillic", .doc="\xD0\xAF", NO_SEL(0,2), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_BACK, .expect_doc="", EXP(0,0), UNDO_OK },
};

static const Case k_delete[] = {
    { .name="del-mid", .doc=D3, NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_FWD, .expect_doc="ac\r\ndef\r\nghi", EXP(0,1),
      UNDO_OK },
    { .name="del-eol-merge", .doc=D3, NO_SEL(0,3), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_FWD, .expect_doc="abcdef\r\nghi", EXP(0,3),
      UNDO_OK },
    { .name="del-last-end", .doc=D3, NO_SEL(2,3), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_FWD, EXP(2,3) },
    { .name="del-inline-ltr", .doc=D3, SEL(0,1,0,2), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_FWD, .expect_doc="ac\r\ndef\r\nghi", EXP(0,1),
      UNDO_OK },
    { .name="del-2line", .doc=D3, SEL(0,1,1,2), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_FWD, .expect_doc="af\r\nghi", EXP(0,1),
      UNDO_OK },
    { .name="del-whole-line", .doc=D3, SEL(0,0,0,3), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_FWD, .expect_doc="\r\ndef\r\nghi", EXP(0,0),
      UNDO_OK },
    { .name="del-rows", .doc=D3, SEL(0,0,1,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_FWD, .expect_doc="def\r\nghi", EXP(0,0),
      UNDO_OK },
    { .name="del-empty", .doc="", NO_SEL(0,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_FWD, EXP(0,0) },
};

/* ── word delete / delete line ──────────────────────────────────────── */

static const Case k_word_delete[] = {
    { .name="cbs-mid", .doc="foo bar baz", NO_SEL(0,7), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_BACK, .expect_doc="foo  baz", EXP(0,4),
      UNDO_OK },
    { .name="cbs-word-start", .doc="foo bar", NO_SEL(0,4), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_BACK, .expect_doc="foobar", EXP(0,3),
      UNDO_OK },
    { .name="cbs-line-start", .doc=D3, NO_SEL(1,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_BACK, .expect_doc="abcdef\r\nghi",
      EXP(0,3), UNDO_OK },
    { .name="cbs-inline-sel", .doc=D3, SEL(0,1,0,2), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_BACK, .expect_doc="ac\r\ndef\r\nghi",
      EXP(0,1), UNDO_OK },
    { .name="cbs-empty", .doc="", NO_SEL(0,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_BACK, EXP(0,0) },
    { .name="cdel-start", .doc="foo bar", NO_SEL(0,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_FWD, .expect_doc=" bar", EXP(0,0),
      UNDO_OK },
    { .name="cdel-mid", .doc="foo bar", NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_FWD, .expect_doc="f bar", EXP(0,1),
      UNDO_OK },
    { .name="cdel-indent-punct", .doc="\t\t\t\t\t$r=2", NO_SEL(0,0),
      .kind=IN_CMD, .cmd=BRED4CMD_DELETE_WORD_FWD, .expect_doc="$r=2",
      EXP(0,0), UNDO_OK },
    { .name="cdel-space-punct", .doc="a  $r", NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_FWD, .expect_doc="a$r", EXP(0,1), UNDO_OK },
    { .name="cdel-punct-run", .doc="// comment", NO_SEL(0,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_FWD, .expect_doc=" comment", EXP(0,0),
      UNDO_OK },
    { .name="cdel-mixed-ws", .doc=" \t$r", NO_SEL(0,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_FWD, .expect_doc="$r", EXP(0,0), UNDO_OK },
    { .name="cdel-indent-word", .doc="\tfoo", NO_SEL(0,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_FWD, .expect_doc="foo", EXP(0,0), UNDO_OK },
    { .name="cbs-punct-space", .doc="foo;  ", NO_SEL(0,6), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_BACK, .expect_doc="foo;", EXP(0,4),
      UNDO_OK },
    { .name="cdel-eol", .doc=D3, NO_SEL(0,3), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_FWD, .expect_doc="abcdef\r\nghi",
      EXP(0,3), UNDO_OK },
    { .name="cdel-inline-sel", .doc=D3, SEL(0,1,0,2), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_FWD, .expect_doc="ac\r\ndef\r\nghi",
      EXP(0,1), UNDO_OK },
    { .name="cdel-empty", .doc="", NO_SEL(0,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_WORD_FWD, EXP(0,0) },
};

static const Case k_delete_line[] = {
    { .name="cy-mid", .doc=D3, NO_SEL(1,1), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_LINE, .expect_doc="abc\r\nghi", EXP(1,0),
      UNDO_BYTES },
    { .name="cy-last", .doc=D3, NO_SEL(2,1), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_LINE, .expect_doc="abc\r\ndef\r\n", EXP(2,0),
      UNDO_BYTES },
    { .name="cy-only", .doc="abc", NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_LINE, .expect_doc="", EXP(0,0), UNDO_BYTES },
    { .name="cy-inline-sel", .doc=D3, SEL(0,1,0,2), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_LINE, .expect_doc="def\r\nghi", EXP(0,0),
      UNDO_OK },
    { .name="cy-rows", .doc=D3, SEL(0,0,1,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_LINE, .expect_doc="def\r\nghi", EXP(0,0), UNDO_OK },
    { .name="cy-full-2lines", .doc=D3, SEL(0,0,1,3), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_LINE, .expect_doc="ghi", EXP(0,0), UNDO_OK },
    { .name="cy-empty", .doc="", NO_SEL(0,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_LINE, EXP(0,0) },
    { .name="cy-trailing-empty", .doc="abc\r\n", NO_SEL(1,0), .kind=IN_CMD,
      .cmd=BRED4CMD_DELETE_LINE, EXP(1,0) },
};

/* ── clipboard ──────────────────────────────────────────────────────── */

static const Case k_clipboard[] = {
    { .name="copy-inline", .doc=D3, SEL(0,1,0,2), .kind=IN_CMD,
      .cmd=BRED4CMD_COPY, .expect_clip="b", EXP_SEL(0,2, 0,1,0,2, 0,1) },
    { .name="copy-2line", .doc=D3, SEL(0,1,1,2), .kind=IN_CMD,
      .cmd=BRED4CMD_COPY, .expect_clip="bc\r\nde",
      EXP_SEL(1,2, 0,1,1,2, 0,1) },
    { .name="copy-no-sel", .doc=D3, NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_COPY, .expect_clip="", EXP(0,1) },
    { .name="cut-inline", .doc=D3, SEL(0,1,0,2), .kind=IN_CMD,
      .cmd=BRED4CMD_CUT, .expect_doc="ac\r\ndef\r\nghi", .expect_clip="b",
      EXP(0,1), UNDO_OK },
    { .name="cut-2line", .doc=D3, SEL(0,1,1,2), .kind=IN_CMD,
      .cmd=BRED4CMD_CUT, .expect_doc="af\r\nghi", .expect_clip="bc\r\nde",
      EXP(0,1), UNDO_OK },
    { .name="cut-no-sel", .doc=D3, NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_CUT, .expect_clip="", EXP(0,1) },
    { .name="paste-no-sel", .doc="abc", NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_PASTE, .clip="XY", .expect_doc="aXYbc", EXP(0,3),
      UNDO_OK },
    { .name="paste-inline-sel", .doc="abc", SEL(0,1,0,2), .kind=IN_CMD,
      .cmd=BRED4CMD_PASTE, .clip="XY", .expect_doc="aXYc", EXP(0,3),
      UNDO_OK },
    { .name="paste-multiline", .doc="abc\r\ndef", NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_PASTE, .clip="P\r\nQ", .expect_doc="aP\r\nQbc\r\ndef",
      EXP(1,1), UNDO_OK },
    { .name="paste-empty", .doc="abc", NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_PASTE, .clip="", EXP(0,1) },
    { .name="paste-empty-sel", .doc="abc", SEL(0,1,0,2), .kind=IN_CMD,
      .cmd=BRED4CMD_PASTE, .clip="", .expect_doc="ac", EXP(0,1), UNDO_OK },
    { .name="paste-over-2line", .doc=D3, SEL(0,1,1,2), .kind=IN_CMD,
      .cmd=BRED4CMD_PASTE, .clip="XY", .expect_doc="aXYf\r\nghi",
      EXP(0,3), UNDO_OK },
    { .name="paste-emoji", .doc="abc", NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_PASTE, .clip="\xF0\x9F\x98\x80",
      .expect_doc="a\xF0\x9F\x98\x80""bc", EXP(0,5), UNDO_OK },
};

/* ── movement / collapse ────────────────────────────────────────────── */

static const Case k_move[] = {
    { .name="move-ltr-left", .doc="abcdef", SEL(0,1,0,3), .kind=IN_CMD,
      .cmd=BRED4CMD_CHAR_LEFT, EXP(0,1) },
    { .name="move-ltr-right", .doc="abcdef", SEL(0,1,0,3), .kind=IN_CMD,
      .cmd=BRED4CMD_CHAR_RIGHT, EXP(0,3) },
    { .name="move-rtl-left", .doc="abcdef", SEL(0,3,0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_CHAR_LEFT, EXP(0,1) },
    { .name="move-rtl-right", .doc="abcdef", SEL(0,3,0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_CHAR_RIGHT, EXP(0,3) },
    { .name="move-2line-down", .doc=D3, SEL(0,1,1,2), .kind=IN_CMD,
      .cmd=BRED4CMD_LINE_DOWN, EXP(2,2) },
    { .name="move-2line-up", .doc=D3, SEL(0,1,1,2), .kind=IN_CMD,
      .cmd=BRED4CMD_LINE_UP, EXP(0,0) },
    { .name="move-2line-home", .doc=D3, SEL(0,1,1,2), .kind=IN_CMD,
      .cmd=BRED4CMD_LINE_START, EXP(0,0) },
    { .name="move-2line-end", .doc=D3, SEL(0,1,1,2), .kind=IN_CMD,
      .cmd=BRED4CMD_LINE_END, EXP(1,3) },
    { .name="move-2line-docstart", .doc=D3, SEL(0,1,1,2), .kind=IN_CMD,
      .cmd=BRED4CMD_DOC_START, EXP(0,0) },
    { .name="move-2line-docend", .doc=D3, SEL(0,1,1,2), .kind=IN_CMD,
      .cmd=BRED4CMD_DOC_END, EXP(2,3) },
    { .name="shift-right", .doc=D3, NO_SEL(0,2), .kind=IN_CMD,
      .cmd=BRED4CMD_CHAR_RIGHT, .extend=true,
      EXP_SEL(0,3, 0,2,0,3, 0,2) },
    { .name="shift-left-wrap", .doc=D3, NO_SEL(1,0), .kind=IN_CMD,
      .cmd=BRED4CMD_CHAR_LEFT, .extend=true,
      EXP_SEL(0,3, 0,3,1,0, 1,0) },
    { .name="shift-left-docstart", .doc=D3, NO_SEL(0,0), .kind=IN_CMD,
      .cmd=BRED4CMD_CHAR_LEFT, .extend=true, EXP(0,0) },
    { .name="shift-word-right", .doc="abc def", NO_SEL(0,0), .kind=IN_CMD,
      .cmd=BRED4CMD_WORD_RIGHT, .extend=true,
      EXP_SEL(0,3, 0,0,0,3, 0,0) },
    { .name="shift-word-left", .doc="abc def", NO_SEL(0,4), .kind=IN_CMD,
      .cmd=BRED4CMD_WORD_LEFT, .extend=true,
      EXP_SEL(0,3, 0,3,0,4, 0,4) },
    { .name="shift-line-down", .doc=D3, NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_LINE_DOWN, .extend=true,
      EXP_SEL(1,1, 0,1,1,1, 0,1) },
    { .name="shift-line-up", .doc=D3, NO_SEL(2,1), .kind=IN_CMD,
      .cmd=BRED4CMD_LINE_UP, .extend=true,
      EXP_SEL(1,1, 1,1,2,1, 2,1) },
    { .name="shift-home", .doc=D3, NO_SEL(0,2), .kind=IN_CMD,
      .cmd=BRED4CMD_LINE_START, .extend=true,
      EXP_SEL(0,0, 0,0,0,2, 0,2) },
    { .name="shift-end", .doc=D3, NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_LINE_END, .extend=true,
      EXP_SEL(0,3, 0,1,0,3, 0,1) },
    { .name="shift-docstart", .doc=D3, NO_SEL(2,1), .kind=IN_CMD,
      .cmd=BRED4CMD_DOC_START, .extend=true,
      EXP_SEL(0,0, 0,0,2,1, 2,1) },
    { .name="shift-docend", .doc=D3, NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_DOC_END, .extend=true,
      EXP_SEL(2,3, 0,1,2,3, 0,1) },
    { .name="char-right-wrap", .doc=D3, NO_SEL(0,3), .kind=IN_CMD,
      .cmd=BRED4CMD_CHAR_RIGHT, EXP(1,0) },
    { .name="char-left-wrap", .doc=D3, NO_SEL(1,0), .kind=IN_CMD,
      .cmd=BRED4CMD_CHAR_LEFT, EXP(0,3) },
    { .name="down-short-line", .doc="abcdef\r\nx", NO_SEL(0,4),
      .kind=IN_CMD, .cmd=BRED4CMD_LINE_DOWN, EXP(1,1) },
    { .name="down-last-bound", .doc=D3, NO_SEL(2,1), .kind=IN_CMD,
      .cmd=BRED4CMD_LINE_DOWN, EXP(2,3) },
    { .name="up-first-bound", .doc=D3, NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_LINE_UP, EXP(0,0) },
    { .name="word-right-eol", .doc="abc\r\ndef", NO_SEL(0,3), .kind=IN_CMD,
      .cmd=BRED4CMD_WORD_RIGHT, EXP(1,0) },
    { .name="word-left-line-start", .doc="abc\r\ndef", NO_SEL(1,0),
      .kind=IN_CMD, .cmd=BRED4CMD_WORD_LEFT, EXP(0,3) },
    { .name="ctrl-home", .doc=D3, NO_SEL(2,1), .kind=IN_CMD,
      .cmd=BRED4CMD_DOC_START, EXP(0,0) },
    { .name="ctrl-end", .doc=D3, NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_DOC_END, EXP(2,3) },
};

static const Case k_misc[] = {
    { .name="selectall-empty", .doc="", NO_SEL(0,0), .kind=IN_CMD,
      .cmd=BRED4CMD_SELECT_ALL, EXP(0,0) },
    { .name="selectall-single", .doc="abc", NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_SELECT_ALL, EXP_SEL(0,3, 0,0,0,3, 0,0) },
    { .name="selectall-trailing", .doc="abc\r\n", NO_SEL(0,1),
      .kind=IN_CMD, .cmd=BRED4CMD_SELECT_ALL,
      EXP_SEL(1,0, 0,0,1,0, 0,0) },
    { .name="esc-clears", .doc=D3, SEL(0,1,0,2), .kind=IN_CMD,
      .cmd=BRED4CMD_CLEAR_SELECTION, EXP(0,2) },
    { .name="overwrite-toggle", .doc="abc", NO_SEL(0,1), .kind=IN_CMD,
      .cmd=BRED4CMD_TOGGLE_OVERWRITE, EXP(0,1) },
};

static void run_group(const Case *cases, size_t n)
{
    for (size_t i = 0; i < n; i++)
        run_case(&cases[i]);
}

UTEST(EditMatrix, Tab)
{
    ASSERT_TRUE(env_ensure());
    g_fail = 0;
    run_group(k_tab, sizeof(k_tab) / sizeof(k_tab[0]));
    ASSERT_EQ(0, g_fail);
}

UTEST(EditMatrix, Outdent)
{
    ASSERT_TRUE(env_ensure());
    g_fail = 0;
    run_group(k_outdent, sizeof(k_outdent) / sizeof(k_outdent[0]));
    ASSERT_EQ(0, g_fail);
}

UTEST(EditMatrix, TypingAndEnter)
{
    ASSERT_TRUE(env_ensure());
    g_fail = 0;
    run_group(k_type, sizeof(k_type) / sizeof(k_type[0]));
    run_group(k_enter, sizeof(k_enter) / sizeof(k_enter[0]));
    run_group(k_enter_indent,
              sizeof(k_enter_indent) / sizeof(k_enter_indent[0]));
    ASSERT_EQ(0, g_fail);
}

UTEST(EditMatrix, BackspaceDelete)
{
    ASSERT_TRUE(env_ensure());
    g_fail = 0;
    run_group(k_backspace, sizeof(k_backspace) / sizeof(k_backspace[0]));
    run_group(k_delete, sizeof(k_delete) / sizeof(k_delete[0]));
    ASSERT_EQ(0, g_fail);
}

UTEST(EditMatrix, WordDeleteAndDeleteLine)
{
    ASSERT_TRUE(env_ensure());
    g_fail = 0;
    run_group(k_word_delete, sizeof(k_word_delete) / sizeof(k_word_delete[0]));
    run_group(k_delete_line, sizeof(k_delete_line) / sizeof(k_delete_line[0]));
    ASSERT_EQ(0, g_fail);
}

UTEST(EditMatrix, Clipboard)
{
    ASSERT_TRUE(env_ensure());
    g_fail = 0;
    win_toast_test_reset();
    run_group(k_clipboard, sizeof(k_clipboard) / sizeof(k_clipboard[0]));
    ASSERT_EQ(0, g_fail);
    ASSERT_EQ(0u, win_toast_test_count());
}

UTEST(EditMatrix, MovementAndCollapse)
{
    ASSERT_TRUE(env_ensure());
    g_fail = 0;
    run_group(k_move, sizeof(k_move) / sizeof(k_move[0]));
    run_group(k_misc, sizeof(k_misc) / sizeof(k_misc[0]));
    ASSERT_EQ(0, g_fail);
}

/* ── hotkey table equivalence ───────────────────────────────────────── */

typedef struct {
    UINT vk;
    bool ctrl, alt, shift;
    WinEditCmd cmd;
    bool extend;
    const char *name;
} Binding;

static const Binding k_bindings[] = {
    { 'Z', true,  false, false, BRED4CMD_UNDO, false, "ctrl-z" },
    { 'Z', true,  false, true,  BRED4CMD_REDO, false, "ctrl-shift-z" },
    { VK_BACK, false, true, false, BRED4CMD_UNDO, false, "alt-back" },
    { VK_BACK, false, true, true,  BRED4CMD_REDO, false, "alt-shift-back" },
    { 'Y', true,  false, false, BRED4CMD_DELETE_LINE, false, "ctrl-y" },
    { 'A', true,  false, false, BRED4CMD_SELECT_ALL, false, "ctrl-a" },
    { 'C', true,  false, false, BRED4CMD_COPY, false, "ctrl-c" },
    { 'X', true,  false, false, BRED4CMD_CUT, false, "ctrl-x" },
    { 'V', true,  false, false, BRED4CMD_PASTE, false, "ctrl-v" },
    { VK_DELETE, false, false, true, BRED4CMD_CUT, false, "shift-del" },
    { VK_INSERT, true,  false, false, BRED4CMD_COPY, false, "ctrl-ins" },
    { VK_INSERT, false, false, true, BRED4CMD_PASTE, false, "shift-ins" },
    { VK_ESCAPE, false, false, false, BRED4CMD_ESCAPE, false,
      "esc" },
    { VK_INSERT, false, false, false, BRED4CMD_TOGGLE_OVERWRITE, false,
      "insert" },
    { '8', true, false, false, BRED4CMD_TOGGLE_INVISIBLES, false, "ctrl-8" },
    { '9', true, false, false, BRED4CMD_TOGGLE_CROSSHAIR, false, "ctrl-9" },
    { VK_BACK, false, false, false, BRED4CMD_DELETE_BACK, false, "back" },
    { VK_BACK, true, false, false, BRED4CMD_DELETE_WORD_BACK, false,
      "ctrl-back" },
    { VK_DELETE, true, false, false, BRED4CMD_DELETE_WORD_FWD, false,
      "ctrl-del" },
    { VK_DELETE, false, false, false, BRED4CMD_DELETE_FWD, false, "del" },
    { VK_LEFT, false, true, false, BRED4CMD_SCROLL_CHAR_LEFT, false,
      "alt-left" },
    { VK_RIGHT, false, true, false, BRED4CMD_SCROLL_CHAR_RIGHT, false,
      "alt-right" },
    { VK_UP, false, true, false, BRED4CMD_SCROLL_LINE_UP, false, "alt-up" },
    { VK_DOWN, false, true, false, BRED4CMD_SCROLL_LINE_DOWN, false,
      "alt-down" },
    { VK_UP, false, true, true, BRED4CMD_BLOCK_LINE_UP, false,
      "alt-shift-up" },
    { VK_DOWN, false, true, true, BRED4CMD_BLOCK_LINE_DOWN, false,
      "alt-shift-down" },
    { VK_LEFT, false, true, true, BRED4CMD_BLOCK_CHAR_LEFT, false,
      "alt-shift-left" },
    { VK_RIGHT, false, true, true, BRED4CMD_BLOCK_CHAR_RIGHT, false,
      "alt-shift-right" },
    { VK_PRIOR, false, true, true, BRED4CMD_BLOCK_PAGE_UP, false,
      "alt-shift-pgup" },
    { VK_NEXT, false, true, true, BRED4CMD_BLOCK_PAGE_DOWN, false,
      "alt-shift-pgdn" },
    { VK_UP, true, false, false, BRED4CMD_SCROLL_LINE_UP, false, "ctrl-up" },
    { VK_DOWN, true, false, false, BRED4CMD_SCROLL_LINE_DOWN, false,
      "ctrl-down" },
    { VK_PRIOR, false, true, false, BRED4CMD_SCROLL_PAGE_UP, false,
      "alt-pgup" },
    { VK_NEXT, false, true, false, BRED4CMD_SCROLL_PAGE_DOWN, false,
      "alt-pgdn" },
    { VK_PRIOR, true, false, false, BRED4CMD_SCREEN_TOP, false, "ctrl-pgup" },
    { VK_NEXT, true, false, false, BRED4CMD_SCREEN_BOTTOM, false,
      "ctrl-pgdn" },
    { VK_LEFT, true, false, false, BRED4CMD_WORD_LEFT, false, "ctrl-left" },
    { VK_RIGHT, true, false, false, BRED4CMD_WORD_RIGHT, false, "ctrl-right" },
    { VK_LEFT, false, false, false, BRED4CMD_CHAR_LEFT, false, "left" },
    { VK_RIGHT, false, false, false, BRED4CMD_CHAR_RIGHT, false, "right" },
    { VK_UP, false, false, false, BRED4CMD_LINE_UP, false, "up" },
    { VK_DOWN, false, false, false, BRED4CMD_LINE_DOWN, false, "down" },
    { VK_PRIOR, false, false, false, BRED4CMD_PAGE_UP, false, "pgup" },
    { VK_NEXT, false, false, false, BRED4CMD_PAGE_DOWN, false, "pgdn" },
    { VK_HOME, true, false, false, BRED4CMD_DOC_START, false, "ctrl-home" },
    { VK_HOME, false, false, false, BRED4CMD_LINE_START, false, "home" },
    { VK_END, true, false, false, BRED4CMD_DOC_END, false, "ctrl-end" },
    { VK_END, false, false, false, BRED4CMD_LINE_END, false, "end" },
    { VK_F6, false, false, false, BRED4CMD_FOCUS_NEXT_PANE, false, "f6" },
    { VK_OEM_2, true, false, false, BRED4CMD_TOGGLE_SPLIT, false,
      "ctrl-oem2" },
    { VK_DIVIDE, true, false, false, BRED4CMD_TOGGLE_SPLIT, false,
      "ctrl-divide" },
    /* Shift-blind fallback */
    { VK_RIGHT, false, false, true, BRED4CMD_CHAR_RIGHT, true,
      "shift-right-extend" },
    { VK_BACK, false, false, true, BRED4CMD_DELETE_BACK, true,
      "shift-back-extend" },
    { '8', true, false, true, BRED4CMD_TOGGLE_INVISIBLES, true,
      "ctrl-shift-8" },
    { '9', true, false, true, BRED4CMD_TOGGLE_CROSSHAIR, true,
      "ctrl-shift-9" },
    { VK_UP, false, false, true, BRED4CMD_LINE_UP, true, "shift-up-extend" },
    { VK_HOME, false, false, true, BRED4CMD_LINE_START, true,
      "shift-home-extend" },
    { VK_END, false, false, true, BRED4CMD_LINE_END, true,
      "shift-end-extend" },
    { VK_DELETE, true, false, true, BRED4CMD_DELETE_WORD_FWD, true,
      "ctrl-shift-del" },
};

static void compare_states(const char *name,
                           const Snapshot *a, int aar, int aac, int abr, int abc,
                           const Snapshot *b, int bar, int bac, int bbr, int bbc)
{
    if (a->len != b->len || (a->len && memcmp(a->bytes, b->bytes, a->len)))
        fail_msg(NULL, "hotkey %s: document differs", name);
    if (!view_eq(&a->view, aar, aac, abr, abc,
                 &b->view, bar, bac, bbr, bbc))
        fail_msg(NULL, "hotkey %s: view differs", name);
}

UTEST(EditMatrix, HotkeyTable)
{
    ASSERT_TRUE(env_ensure());
    g_fail = 0;

    for (size_t i = 0; i < sizeof(k_bindings) / sizeof(k_bindings[0]); i++) {
        const Binding *b = &k_bindings[i];

        open_text(D3);
        win_edit_debug_set_selection(g_edit, 0, 1, 0, 2);
        fake_clip("XY");
        Snapshot hot;
        snap_take(&hot);
        int har, hac, hbr, hbc;
        win_edit_debug_hotkey(g_edit, b->vk, b->ctrl, b->alt, b->shift);
        har = hac = hbr = hbc = 0;

        open_text(D3);
        win_edit_debug_set_selection(g_edit, 0, 1, 0, 2);
        fake_clip("XY");
        Snapshot dir;
        snap_take(&dir);
        win_edit_exec_command(g_edit, b->cmd, b->extend);
        int dar, dac, dbr, dbc;
        dar = dac = dbr = dbc = 0;

        Snapshot hot_after, dir_after;
        hot_after.bytes = doc_bytes(&hot_after.len);
        cur_state(&hot_after.view, &har, &hac, &hbr, &hbc);
        dir_after.bytes = doc_bytes(&dir_after.len);
        cur_state(&dir_after.view, &dar, &dac, &dbr, &dbc);
        compare_states(b->name, &hot_after, har, hac, hbr, hbc,
                       &dir_after, dar, dac, dbr, dbc);

        snap_free(&hot);
        snap_free(&dir);
        snap_free(&hot_after);
        snap_free(&dir_after);
    }
    ASSERT_EQ(0, g_fail);
}

/* ── invariant sweep ────────────────────────────────────────────────── */

typedef struct {
    const char *name;
    InputKind kind;
    WinEditCmd cmd;
    WCHAR ch;
    const char *clip;
} Action;

static const Action k_actions[] = {
    { "type-X", IN_CHAR, BRED4CMD_NONE, L'X', NULL },
    { "enter", IN_CHAR, BRED4CMD_NONE, L'\r', NULL },
    { "tab", IN_CHAR, BRED4CMD_NONE, L'\t', NULL },
    { "outdent", IN_TAB, BRED4CMD_NONE, 0, NULL },
    { "bs", IN_CMD, BRED4CMD_DELETE_BACK, 0, NULL },
    { "del", IN_CMD, BRED4CMD_DELETE_FWD, 0, NULL },
    { "cbs", IN_CMD, BRED4CMD_DELETE_WORD_BACK, 0, NULL },
    { "cdel", IN_CMD, BRED4CMD_DELETE_WORD_FWD, 0, NULL },
    { "cy", IN_CMD, BRED4CMD_DELETE_LINE, 0, NULL },
    { "paste", IN_CMD, BRED4CMD_PASTE, 0, "P\r\nQ" },
    { "cut", IN_CMD, BRED4CMD_CUT, 0, NULL },
    { "selectall", IN_CMD, BRED4CMD_SELECT_ALL, 0, NULL },
};

static const char *k_docs[] = {
    "",
    "abc",
    "abc\r\n",
    "abc\r\ndef",
    "abc\r\ndef\r\nghi",
    "abc\r\ndef\r\nghi\r\n",
    "abc\ndef\nghi",
    "abc\rdef\rghi",
    "a\r\nb\nc\rd",
    "a\r\n\r\nb",
    "\xE4\xBD\xA0\xE5\xA5\xBD\r\n\xE4\xB8\x96\xE7\x95\x8C",
    "\txy\r\n  z",
};

typedef struct { int ar, ac, cr, cc; } SelDesc;

static int build_sels(const char *doc, SelDesc *out, int cap)
{
    int n = 0;
    int rows = 1;
    int len[16];
    int len0 = 0, len1 = 0, len2 = 0;
    int r = 0, c = 0;
    len[0] = 0;
    for (const char *p = doc; ; p++) {
        if (*p == '\r' || *p == '\n' || *p == 0) {
            len[r] = c;
            if (r == 0) len0 = c;
            if (r == 1) len1 = c;
            if (r == 2) len2 = c;
            if (*p == 0) break;
            if (*p == '\r' && p[1] == '\n') p++;
            r++; c = 0; len[r] = 0;
            if (r >= 15) break;
        } else {
            c++;
        }
    }
    rows = r + 1;
    int last = rows - 1;
    int llast = len[last];

#define PUSH(RA, CA, RC, CC) do { \
    if (n < cap) { out[n].ar = (RA); out[n].ac = (CA); \
                   out[n].cr = (RC); out[n].cc = (CC); n++; } \
} while (0)

    PUSH(-1, 0, 0, 0);
    PUSH(-1, 0, 0, len0 > 0 ? 1 : 0);
    PUSH(-1, 0, last, llast);
    PUSH(0, 0, 0, len0 < 3 ? len0 : 3);
    PUSH(0, len0 < 3 ? len0 : 3, 0, 0);
    if (len0 > 0) PUSH(0, 0, 0, len0);
    if (rows > 1) {
        int c0 = len0 > 0 ? 1 : 0;
        int c1 = len1 > 0 ? 1 : 0;
        PUSH(0, c0, 1, c1);
        PUSH(1, c1, 0, c0);
        PUSH(0, 0, 1, 0);
        PUSH(0, 0, last, llast);
    }
    if (rows > 2) {
        int c0 = len0 > 0 ? 1 : 0;
        int c2 = len2 > 0 ? 1 : 0;
        PUSH(0, c0, 2, c2);
        PUSH(2, c2, 0, c0);
    }
#undef PUSH
    return n;
}

static bool check_invariants(const char *ctx)
{
    bool ok = true;
    int rows = g_doc->line_count;

    if (g_doc->line_count < 1) {
        fail_msg(NULL, "%s: empty line array", ctx);
        return false;
    }
    if ((int)brd_doc_line(g_doc, rows - 1)->eol != BRD_EOL_NONE) {
        fail_msg(NULL, "%s: last line has an EOL", ctx);
        ok = false;
    }
    BrdView v;
    int ar, ac, br, bc;
    cur_state(&v, &ar, &ac, &br, &bc);
    if (v.caret_row < 0 || v.caret_row >= rows) {
        fail_msg(NULL, "%s: caret row %d outside [0,%d)",
                 ctx, v.caret_row, rows);
        ok = false;
    } else {
        int len = (int)brd_doc_line_len(g_doc, v.caret_row);
        if (v.caret_col < 0 || v.caret_col > len) {
            fail_msg(NULL, "%s: caret col %d outside [0,%d]",
                     ctx, v.caret_col, len);
            ok = false;
        }
        if (v.caret_cell >= 0) {
            int32_t cells = (int32_t)brd_grid_line_cells(g_doc,
                                                         v.caret_row);
            if (v.caret_cell > cells && v.caret_col != len) {
                fail_msg(NULL, "%s: virtual caret col %d != line len %d",
                         ctx, v.caret_col, len);
                ok = false;
            }
        }
    }
    if (v.has_selection) {
        if (v.sel_mode == BRD_SEL_STREAM && (ar < 0 || ar >= rows)) {
            fail_msg(NULL, "%s: stream anchor row outside document", ctx);
            ok = false;
        }
        if (v.sel_mode == BRD_SEL_BLOCK && (br < 0 || br >= rows)) {
            fail_msg(NULL, "%s: block anchor row outside document", ctx);
            ok = false;
        }
        if (v.sel_mode != BRD_SEL_STREAM) {
            fail_msg(NULL, "%s: unexpected selection mode %d",
                     ctx, (int)v.sel_mode);
            ok = false;
        }
        if (v.sel_row0 < 0 || v.sel_row0 > v.sel_row1
            || v.sel_row1 >= rows) {
            fail_msg(NULL, "%s: selection rows invalid", ctx);
            ok = false;
        } else {
            int l0 = (int)brd_doc_line_len(g_doc, v.sel_row0);
            int l1 = (int)brd_doc_line_len(g_doc, v.sel_row1);
            if (v.sel_col0 < 0 || v.sel_col0 > l0
                || v.sel_col1 < 0 || v.sel_col1 > l1) {
                fail_msg(NULL, "%s: selection cols invalid", ctx);
                ok = false;
            }
        }
    }
    uint32_t len = 0;
    uint8_t *bytes = doc_bytes(&len);
    if (!bytes && len) {
        fail_msg(NULL, "%s: serialize failed", ctx);
        ok = false;
    }
    free(bytes);
    return ok;
}

static void invariant_sweep_for(int tab_size, bool spaces, bool vspace)
{
    for (size_t d = 0; d < sizeof(k_docs) / sizeof(k_docs[0]); d++) {
        SelDesc sels[16];
        int ns = build_sels(k_docs[d], sels, 16);

        for (int s = 0; s < ns; s++) {
            for (size_t a = 0; a < sizeof(k_actions) / sizeof(k_actions[0]);
                 a++) {
                const Action *act = &k_actions[a];
                char ctx[160];
                snprintf(ctx, sizeof ctx, "doc#%u sel#%d %s tab=%d%s%s",
                         (unsigned)d, s, act->name, tab_size,
                         spaces ? " spaces" : " tabs",
                         vspace ? " vspace" : "");

                open_text(k_docs[d]);
                brd_doc_set_tab_size(g_doc, tab_size);
                brd_doc_set_indent_mode(g_doc, spaces ? BRD_INDENT_SPACES
                                                      : BRD_INDENT_TABS);
                win_edit_set_vspace(g_edit, vspace);
                fake_clip(act->clip ? act->clip : "");
                win_edit_debug_set_selection(g_edit, sels[s].ar, sels[s].ac,
                                             sels[s].cr, sels[s].cc);
                if (vspace && !cur_view().has_selection) {
                    if ((a & 1) == 0) {
                        exec_cmd(BRED4CMD_LINE_END, false);
                        exec_cmd(BRED4CMD_CHAR_RIGHT, false);
                        exec_cmd(BRED4CMD_CHAR_RIGHT, false);
                    } else {
                        /* cell 1: inside the first tab/wide cluster when
                         * the line starts with one */
                        exec_cmd(BRED4CMD_LINE_START, false);
                        exec_cmd(BRED4CMD_CHAR_RIGHT, false);
                    }
                }

                uint32_t pre_len = 0;
                uint8_t *pre = doc_bytes(&pre_len);
                int hist_before = g_doc->hist.count;
                bool sel_before = cur_view().has_selection;

                Case c = { .kind = act->kind, .cmd = act->cmd, .ch = act->ch,
                           .shift = (act->kind == IN_TAB) };
                dispatch(&c);

                if (!check_invariants(ctx)) continue;

                uint32_t post_len = 0;
                uint8_t *post = doc_bytes(&post_len);
                bool edited = g_doc->hist.count != hist_before;

                if (edited) {
                    exec_cmd(BRED4CMD_UNDO, false);
                    uint32_t ulen = 0;
                    uint8_t *u = doc_bytes(&ulen);
                    bool same = pre_len == ulen
                             && (ulen == 0 || (u && memcmp(u, pre, ulen) == 0));
                    if (!same)
                        fail_msg(NULL, "%s: undo does not restore bytes", ctx);
                    free(u);

                    if (sel_before && !cur_view().has_selection)
                        fail_msg(NULL, "%s: undo lost the pre-selection", ctx);

                    exec_cmd(BRED4CMD_REDO, false);
                    uint32_t rlen = 0;
                    uint8_t *r = doc_bytes(&rlen);
                    bool rsame = post_len == rlen
                              && (rlen == 0 || (r && memcmp(r, post, rlen) == 0));
                    if (!rsame)
                        fail_msg(NULL, "%s: redo does not restore bytes", ctx);
                    free(r);
                }
                free(pre);
                free(post);
            }
        }
    }
}

UTEST(EditMatrix, InvariantSweep)
{
    ASSERT_TRUE(env_ensure());
    g_fail = 0;

    const int k_tabs[] = { 2, 4, 8 };
    for (size_t i = 0; i < sizeof k_tabs / sizeof k_tabs[0]; i++) {
        invariant_sweep_for(k_tabs[i], false, false);
        invariant_sweep_for(k_tabs[i], true, false);
        invariant_sweep_for(k_tabs[i], false, true);
        invariant_sweep_for(k_tabs[i], true, true);
    }
    ASSERT_EQ(0, g_fail);
}

UTEST(EditMatrix, TabIndentModes)
{
    ASSERT_TRUE(env_ensure());
    run_group(k_tab_spaces, sizeof(k_tab_spaces) / sizeof(k_tab_spaces[0]));
    run_group(k_outdent_spaces,
              sizeof(k_outdent_spaces) / sizeof(k_outdent_spaces[0]));
    run_group(k_tab_auto, sizeof(k_tab_auto) / sizeof(k_tab_auto[0]));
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
    win_edit_use_fake_clipboard(NULL, 0);
    if (g_edit) DestroyWindow(GetParent(g_edit));
    return rc;
}
