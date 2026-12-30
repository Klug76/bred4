#include "utest.h"
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "core/brd_doc.h"
#include "core/brd_grid.h"
#include "core/brd_sesc.h"
#include "core/brd_width.h"
#include "core/brd_wrap.h"
#include "core/diag/brd_diag.h"
#include "core/lex/brd_lex.h"
#include "platform/tty/tty_app.h"
#include "platform/tty/tty_clip_exec.h"
#include "platform/tty/tty_elevate.h"
#include "platform/tty/tty_exec.h"
#include "platform/tty/tty_keys.h"
#include "platform/tty/tty_print.h"
#include "platform/tty/tty_print_exec.h"
#include "platform/tty/tty_render.h"
#include "platform/tty/tty_scan.h"
#include "platform/tty/tty_signal.h"

/*
 * br4 against a fake ops seam: scripted input chunks, a virtual clock
 * and a captured output stream. The loop is driven one iterate at a
 * time; assertions read screen cells (tty_paint) and the document.
 * No real terminal, no real clock, no real tty state.
 */

#define TTY_ROWS 24
#define TTY_COLS 80

typedef struct {
    /* input script: one chunk per read call */
    const char *chunk[32];
    int         chunk_count, chunk_pos;
    /* capture */
    uint8_t *out;
    size_t   out_len, out_cap;
    int32_t  rows, cols;
    bool     winch, size_ok, raw_ok, write_ok;
    int      wait_rc;
    int      last_wait_ms;
    uint64_t now;
    int      enters, leaves, waits;
    int      write_calls, write_fail_call;
    bool     hup_on_write, hup_raised;
    bool     read_fail;
} FakeOps;

static bool fo_enter(void *ud)
{
    ((FakeOps *)ud)->enters++;
    return ((FakeOps *)ud)->raw_ok;
}

static void fo_leave(void *ud)
{
    ((FakeOps *)ud)->leaves++;
}

static int fo_read(void *ud, uint8_t *buf, int cap)
{
    FakeOps *f = (FakeOps *)ud;
    if (f->read_fail) return -1;
    if (f->chunk_pos >= f->chunk_count) return 0;
    const char *c = f->chunk[f->chunk_pos++];
    int n = (int)strlen(c);
    if (n > cap) n = cap;
    memcpy(buf, c, (size_t)n);
    return n;
}

static bool fo_size(void *ud, int32_t *rows, int32_t *cols)
{
    FakeOps *f = (FakeOps *)ud;
    if (!f->size_ok) return false;
    *rows = f->rows;
    *cols = f->cols;
    return true;
}

static bool fo_winch(void *ud)
{
    FakeOps *f = (FakeOps *)ud;
    if (!f->winch) return false;
    f->winch = false;
    return true;
}

static bool fo_write(void *ud, const uint8_t *bytes, int len)
{
    FakeOps *f = (FakeOps *)ud;
    f->write_calls++;
    if (f->hup_on_write && !f->hup_raised) {
        f->hup_raised = true;
        raise(SIGHUP);
        return false;
    }
    if (!f->write_ok || f->write_fail_call == f->write_calls) return false;
    if (len <= 0) return true;
    if (f->out_len + (size_t)len > f->out_cap) {
        size_t cap = f->out_cap ? f->out_cap : 1024;
        while (cap < f->out_len + (size_t)len) cap *= 2;
        uint8_t *p = (uint8_t *)realloc(f->out, cap);
        if (!p) return false;
        f->out = p;
        f->out_cap = cap;
    }
    memcpy(f->out + f->out_len, bytes, (size_t)len);
    f->out_len += (size_t)len;
    return true;
}

static int fo_wait(void *ud, int timeout_ms)
{
    ((FakeOps *)ud)->waits++;
    ((FakeOps *)ud)->last_wait_ms = timeout_ms;
    return ((FakeOps *)ud)->wait_rc;
}

static uint64_t fo_now(void *ud)
{
    return ((FakeOps *)ud)->now;
}

static const BrdTtyOps k_fake = {
    .ud = NULL,
    .raw_enter = fo_enter, .raw_leave = fo_leave, .read_bytes = fo_read,
    .get_size = fo_size, .winch_pop = fo_winch, .write_out = fo_write,
    .wait_ms = fo_wait, .now_us = fo_now,
};

/* ops.ud belongs to the seam: every test gets a copy aimed at its fake */
static BrdTtyOps fake_ops(FakeOps *f)
{
    BrdTtyOps ops = k_fake;
    ops.ud = f;
    return ops;
}

static void fake_init(FakeOps *f)
{
    memset(f, 0, sizeof *f);
    f->rows = TTY_ROWS;
    f->cols = TTY_COLS;
    f->size_ok = true;
    f->raw_ok = true;
    f->write_ok = true;
}

static void app_feed(BrdTtyApp *a, const char *bytes)
{
    FakeOps *f = (FakeOps *)a->ops.ud;
    if (f->chunk_count >= 32) return;   /* script overflow: tests stay small */
    f->chunk[f->chunk_count++] = bytes;
}

static void app_step(BrdTtyApp *a)
{
    tty_app_iterate(a);
}

/* Save As now ends with the options overlay: move to [ Save ] and press
 * Enter with the defaults (current encoding/BOM, EOL as-is). */
static void save_opts_accept(BrdTtyApp *a)
{
    app_feed(a, "\x1b[B\x1b[B\x1b[B");
    app_feed(a, "\r");
    app_step(a);
}

/* ── temp files (the same mkdtemp pattern as test_tty_file_io) ──────── */

typedef struct {
    char dir[256];
} TempDir;

static const char *td_path(TempDir *td, const char *name, char *buf,
                           size_t cap)
{
    snprintf(buf, cap, "%s/%s", td->dir, name);
    return buf;
}

static bool td_make(TempDir *td)
{
    const char *base = getenv("TMPDIR");
    if (!base || !*base) base = "/tmp";
    snprintf(td->dir, sizeof td->dir, "%s/bred4-tty-app-XXXXXX", base);
    return mkdtemp(td->dir) != NULL;
}

static bool td_write(TempDir *td, const char *name, const char *content)
{
    char p[300];
    return tty_file_write_direct(td_path(td, name, p, sizeof p),
                                 (const uint8_t *)content, strlen(content));
}

static bool td_read(TempDir *td, const char *name, char *buf, size_t cap)
{
    char p[300];
    uint8_t *bytes = NULL;
    size_t len = 0;
    if (!tty_file_read_bytes(td_path(td, name, p, sizeof p), &bytes, &len,
                             NULL, NULL))
        return false;
    bool ok = len + 1 <= cap;
    if (ok) {
        memcpy(buf, bytes, len);
        buf[len] = 0;
    }
    free(bytes);
    return ok;
}

typedef struct {
    bool had;
    char keep[512];
} RecEnv;

static void rec_env_begin(RecEnv *e, TempDir *td)
{
    const char *old = getenv("BRED4_RECOVERY_DIR");
    e->had = old != NULL;
    e->keep[0] = 0;
    if (old) snprintf(e->keep, sizeof e->keep, "%s", old);
    setenv("BRED4_RECOVERY_DIR", td->dir, 1);
}

static void rec_env_end(RecEnv *e)
{
    if (e->had) setenv("BRED4_RECOVERY_DIR", e->keep, 1);
    else unsetenv("BRED4_RECOVERY_DIR");
}

/* ── cell helpers ───────────────────────────────────────────────────── */

static bool cell_is(BrdTtyApp *a, int32_t row, int32_t col,
                    uint32_t cp)
{
    const BrdTtyCell *c = tty_screen_at(&a->cur, row, col);
    return c && c->cp == cp;
}

static bool cell_flags(BrdTtyApp *a, int32_t row, int32_t col,
                       uint8_t flags)
{
    const BrdTtyCell *c = tty_screen_at(&a->cur, row, col);
    return c && (c->flags & flags) == flags;
}

static bool cell_fg(BrdTtyApp *a, int32_t row, int32_t col, uint32_t fg)
{
    const BrdTtyCell *c = tty_screen_at(&a->cur, row, col);
    return c && c->fg == fg;
}

static bool cell_bg(BrdTtyApp *a, int32_t row, int32_t col, uint32_t bg)
{
    const BrdTtyCell *c = tty_screen_at(&a->cur, row, col);
    return c && c->bg == bg;
}

/* ASCII run anywhere on the row (the paint buffer, not the output
 * stream: this reads what the frame says). */
static bool row_has(BrdTtyApp *a, int32_t row, const char *needle)
{
    size_t n = strlen(needle);
    if (!n) return true;
    for (int32_t c = 0; c + (int32_t)n <= a->cur.cols; c++) {
        size_t k = 0;
        while (k < n) {
            const BrdTtyCell *cell = tty_screen_at(&a->cur, row,
                                                   c + (int32_t)k);
            if (!cell || cell->cp != (uint32_t)(uint8_t)needle[k]) break;
            k++;
        }
        if (k == n) return true;
    }
    return false;
}

/* Cell index of a codepoint on the row, -1 when absent. */
static int32_t row_find_cp(BrdTtyApp *a, int32_t row, uint32_t cp)
{
    for (int32_t c = 0; c < a->cur.cols; c++)
        if (cell_is(a, row, c, cp)) return c;
    return -1;
}

/* Ctrl+F/Ctrl+R prefill the selection, the word under the caret or the
 * last query; tests that type a fresh query drop it first (the prompt
 * has no select-all key). */
static void mb_drop_prefill(BrdTtyApp *a)
{
    a->mb.len = 0;
    a->mb.cur = 0;
    a->mb.buf[0] = 0;
}

static bool out_has(const BrdTtyApp *a, const char *needle)
{
    size_t n = strlen(needle);
    if (a->ops.ud && ((FakeOps *)a->ops.ud)->out_len < n) return false;
    for (size_t i = 0; i + n <= ((FakeOps *)a->ops.ud)->out_len; i++)
        if (memcmp(((FakeOps *)a->ops.ud)->out + i, needle, n) == 0)
            return true;
    return false;
}

/* out capture must be dropped between steps — the scan is cumulative */
static void out_reset(BrdTtyApp *a)
{
    ((FakeOps *)a->ops.ud)->out_len = 0;
}

/* The captured stream minus the app's own CSI sequences: nothing a
 * terminal executes may be left (C0, DEL, the UTF-8 pair of a C1). */
static bool out_is_control_free(const FakeOps *f)
{
    for (size_t i = 0; i < f->out_len; i++) {
        uint8_t b = f->out[i];
        if (b == 0x1b) {
            if (i + 1 >= f->out_len || f->out[i + 1] != '[') return false;
            i += 2;
            while (i < f->out_len && f->out[i] >= 0x20 && f->out[i] <= 0x3f)
                i++;
            if (i >= f->out_len || f->out[i] < 0x40 || f->out[i] > 0x7e)
                return false;
        } else if (b < 0x20 || b == 0x7f) {
            return false;
        } else if (b == 0xc2 && i + 1 < f->out_len && f->out[i + 1] < 0xa0) {
            return false;
        }
    }
    return true;
}

/* ── tests ──────────────────────────────────────────────────────────── */

UTEST(TtyApp, BootstrapSequence)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(a.sess.doc != NULL);
    ASSERT_EQ(0u, (size_t)a.sess.doc->hist.pos);

    ASSERT_TRUE(tty_app_enter_screen(&a));
    ASSERT_EQ(1, f.enters);
    ASSERT_TRUE(a.bracketed);
    ASSERT_TRUE(a.dec.paste_bracketed);
    ASSERT_TRUE(out_has(&a, "\x1b[?1049h\x1b[H\x1b[0m\x1b[2J"));
    ASSERT_TRUE(out_has(&a, "\x1b[?2004h"));

    /* an idle iterate paints the initial frame and waits */
    out_reset(&a);
    app_step(&a);
    ASSERT_FALSE(a.needs_paint);
    ASSERT_TRUE(out_has(&a, "\x1b[1;1H"));
    ASSERT_EQ(1, f.waits);

    tty_app_leave_screen(&a);
    ASSERT_EQ(1, f.leaves);
    ASSERT_FALSE(a.bracketed);
    ASSERT_FALSE(a.dec.paste_bracketed);
    ASSERT_TRUE(out_has(&a, "\x1b[?2004l"));
    ASSERT_TRUE(out_has(&a, "\x1b[0m\x1b[?1049l"));

    tty_app_close(&a);
}

/* Stop support: suspend leaves the alt screen and drops input in flight;
 * resume re-enters and invalidates the previous frame. */
UTEST(TtyApp, SuspendResumeRestoresScreen)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "hello\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    ASSERT_TRUE(tty_app_enter_screen(&a));
    app_step(&a);
    ASSERT_EQ(1, f.enters);

    out_reset(&a);
    ASSERT_TRUE(tty_app_suspend(&a));
    ASSERT_EQ(1, f.leaves);
    ASSERT_FALSE(a.alt_entered);
    ASSERT_TRUE(a.suspended);
    ASSERT_TRUE(out_has(&a, "\x1b[?2004l"));
    ASSERT_TRUE(out_has(&a, "\x1b[?1000;1002;1006l"));
    ASSERT_TRUE(out_has(&a, "\x1b[0m\x1b[?1049l"));

    out_reset(&a);
    ASSERT_TRUE(tty_app_resume(&a));
    ASSERT_EQ(2, f.enters);
    ASSERT_TRUE(a.alt_entered);
    ASSERT_FALSE(a.suspended);
    ASSERT_TRUE(out_has(&a, "\x1b[?1049h"));
    ASSERT_TRUE(out_has(&a, "\x1b[?2004h"));
    ASSERT_TRUE(out_has(&a, "\x1b[?1000;1002;1006h"));

    out_reset(&a);
    app_step(&a);
    ASSERT_TRUE(out_has(&a, "\x1b[2J"));
    for (int i = 0; i < 5; i++)
        ASSERT_TRUE(cell_is(&a, 1, i, (uint32_t)("hello"[i])));

    ASSERT_TRUE(tty_app_resume(&a));    /* already running: no re-entry */
    ASSERT_EQ(2, f.enters);
    tty_app_close(&a);
}

UTEST(TtyApp, SuspendResumeRawFailureStops)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_enter_screen(&a));
    ASSERT_TRUE(tty_app_suspend(&a));
    f.raw_ok = false;
    ASSERT_FALSE(tty_app_resume(&a));
    ASSERT_TRUE(a.failed);
    ASSERT_TRUE(a.quit);
    tty_app_close(&a);
}

UTEST(TtyApp, OpenRendersTextAndStatusline)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "hello\nworld\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    ASSERT_EQ(3, a.sess.doc->line_count);   /* trailing empty tail line */
    app_step(&a);

    for (int i = 0; i < 5; i++)
        ASSERT_TRUE(cell_is(&a, 1, i, (uint32_t)("hello"[i])));
    ASSERT_TRUE(cell_is(&a, 2, 0, 'w'));

    /* statusline on the last row: reversed with position and encoding */
    ASSERT_TRUE(cell_flags(&a, TTY_ROWS - 1, 0, BRD_TTY_CF_REVERSE));
    char row[128];
    for (int i = 0; i < 120; i++) {
        const BrdTtyCell *c = tty_screen_at(&a.cur, TTY_ROWS - 1, i);
        row[i] = c ? (char)c->cp : 0;
    }
    row[120] = 0;
    ASSERT_TRUE(strstr(row, "doc.txt") != NULL);
    ASSERT_TRUE(strstr(row, "Ln 1, Col 1") != NULL);
    ASSERT_TRUE(strstr(row, "UTF-8") != NULL);
    ASSERT_TRUE(strstr(row, "Plain Text") != NULL);

    tty_app_close(&a);
}

UTEST(TtyApp, StatusErrorBadgePaintsCells)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    tty_app_msg_err(&a, "Cannot save file: test");
    ASSERT_TRUE(a.msg_error);
    app_step(&a);
    int32_t row = TTY_ROWS - 1;
    ASSERT_TRUE(cell_is(&a, row, 0, ' '));
    ASSERT_TRUE(cell_is(&a, row, 1, 'E'));
    ASSERT_TRUE(cell_is(&a, row, 6, ' '));
    for (int32_t c = 0; c < 7; c++) {
        ASSERT_TRUE(cell_bg(&a, row, c, a.theme.error));
        ASSERT_TRUE(cell_fg(&a, row, c, 0x000000u));
        ASSERT_FALSE(cell_flags(&a, row, c, BRD_TTY_CF_REVERSE));
    }
    ASSERT_TRUE(cell_is(&a, row, 7, 'C'));
    ASSERT_TRUE(cell_flags(&a, row, 7, BRD_TTY_CF_REVERSE));
    ASSERT_TRUE(cell_bg(&a, row, 7, BRD_TTY_COLOR_DEFAULT));

    /* a later neutral message drops the badge and the severity */
    tty_app_msg(&a, "Save cancelled");
    ASSERT_FALSE(a.msg_error);
    app_step(&a);
    ASSERT_TRUE(cell_is(&a, row, 0, 'S'));
    ASSERT_TRUE(cell_flags(&a, row, 0, BRD_TTY_CF_REVERSE));
    ASSERT_TRUE(cell_bg(&a, row, 0, BRD_TTY_COLOR_DEFAULT));
    tty_app_close(&a);
}

UTEST(TtyApp, StatusErrorFromOpenFailure)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_FALSE(tty_app_load(&a, "/"));
    ASSERT_TRUE(a.msg_error);
    ASSERT_TRUE(strstr(a.msg, "Cannot open file") != NULL);
    app_step(&a);
    ASSERT_TRUE(cell_bg(&a, TTY_ROWS - 1, 0, a.theme.error));
    ASSERT_TRUE(cell_fg(&a, TTY_ROWS - 1, 1, 0x000000u));
    tty_app_close(&a);
}

UTEST(TtyApp, StatusErrorBadgeNarrowsWithWidth)
{
    FakeOps f;
    fake_init(&f);
    f.cols = 20;
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    tty_app_msg_err(&a, "Cannot save file: test");
    app_step(&a);
    int32_t row = TTY_ROWS - 1;
    ASSERT_TRUE(cell_is(&a, row, 0, '!'));
    ASSERT_TRUE(cell_is(&a, row, 1, ' '));
    ASSERT_TRUE(cell_bg(&a, row, 0, a.theme.error));
    ASSERT_TRUE(cell_bg(&a, row, 1, a.theme.error));
    ASSERT_TRUE(cell_is(&a, row, 2, 'C'));
    tty_app_close(&a);

    FakeOps g;
    fake_init(&g);
    g.cols = 7;
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&g);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    b.gutter = false;
    tty_app_msg_err(&b, "Cannot save file: test");
    app_step(&b);
    row = TTY_ROWS - 1;
    ASSERT_TRUE(cell_is(&b, row, 0, 'C'));
    ASSERT_TRUE(cell_flags(&b, row, 0, BRD_TTY_CF_REVERSE));
    ASSERT_TRUE(cell_bg(&b, row, 0, BRD_TTY_COLOR_DEFAULT));
    tty_app_close(&b);
}

UTEST(TtyApp, StatusErrorBadgeHiddenInConfirm)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    tty_app_msg_err(&a, "Cannot save file: test");
    a.mode = TTY_MODE_CONFIRM;
    a.confirm_goal = TTY_CONFIRM_QUIT;
    a.needs_paint = true;
    app_step(&a);
    int32_t row = TTY_ROWS - 1;
    ASSERT_TRUE(row_has(&a, row, "Save changes?"));
    ASSERT_TRUE(cell_is(&a, row, 0, '['));
    ASSERT_TRUE(cell_flags(&a, row, 0, BRD_TTY_CF_REVERSE));
    ASSERT_TRUE(cell_bg(&a, row, 0, BRD_TTY_COLOR_DEFAULT));
    tty_app_close(&a);
}

UTEST(TtyApp, TypingMovementUndo)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "X");          /* plain text */
    app_step(&a);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'X'));

    app_feed(&a, "\x1b[C");     /* right */
    app_step(&a);
    app_feed(&a, "Y");
    app_step(&a);
    /* X|Y with the caret between: line 0 = "XY" */
    ASSERT_TRUE(cell_is(&a, 1, 0, 'X'));
    ASSERT_TRUE(cell_is(&a, 1, 1, 'Y'));

    /* "X" and "Y" type within the undo seal: one merged entry */
    app_feed(&a, "\x1a");       /* Ctrl+Z */
    app_step(&a);
    ASSERT_FALSE(cell_is(&a, 1, 0, 'X'));
    ASSERT_FALSE(cell_is(&a, 1, 1, 'Y'));

    app_feed(&a, "\x1b[122;6u"); /* kitty CSI u: Ctrl+Shift+Z → redo */
    app_step(&a);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'X'));
    ASSERT_TRUE(cell_is(&a, 1, 1, 'Y'));

    tty_app_close(&a);
}

UTEST(TtyApp, ShiftArrowExtendsSelection)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "abc");
    app_step(&a);
    app_feed(&a, "\x1b[1;2D");  /* Shift+Left (legacy: mods param 2) */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.has_selection);
    ASSERT_TRUE(cell_flags(&a, 1, 2, BRD_TTY_CF_REVERSE));   /* sel [2..3) */

    app_feed(&a, "\x1b");       /* bare ESC → flush on the wait timeout */
    app_step(&a);
    ASSERT_FALSE(a.edit[0].view.has_selection);
    ASSERT_FALSE(cell_flags(&a, 1, 1, BRD_TTY_CF_REVERSE));

    tty_app_close(&a);
}

UTEST(TtyApp, ClipboardRoundTrip)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "hi");
    app_step(&a);
    app_feed(&a, "\x01");       /* Ctrl+A select all */
    app_step(&a);
    app_feed(&a, "\x03");       /* Ctrl+C */
    app_step(&a);
    ASSERT_TRUE(a.clip.has);
    ASSERT_EQ(2u, a.clip.len);

    app_feed(&a, "\x1b[F");     /* End */
    app_step(&a);
    app_feed(&a, "\x16");       /* Ctrl+V */
    app_step(&a);
    /* doc now "hihi" */
    ASSERT_TRUE(cell_is(&a, 1, 2, 'h'));
    ASSERT_TRUE(cell_is(&a, 1, 3, 'i'));

    app_feed(&a, "\x1b[3~");    /* Del: nothing selected → no-op */
    app_step(&a);
    app_feed(&a, "\x1b[96;6u"); /* kitty Ctrl+` — no binding: typed? ctrl → dropped */
    app_step(&a);

    tty_app_close(&a);
}

UTEST(TtyApp, IdleFlushHoldsPartialCsi)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_enter_screen(&a));

    app_feed(&a, "\x1b[");
    app_step(&a);
    ASSERT_EQ(2u, a.dec.seq_len);

    app_feed(&a, "200~");
    app_step(&a);
    ASSERT_TRUE(a.paste_on);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(0u, lb.len);

    app_feed(&a, "hi\x1b[201~");
    app_step(&a);
    ASSERT_FALSE(a.paste_on);
    lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(2u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "hi", 2));
    ASSERT_EQ(1u, (size_t)a.sess.doc->line_count);
    tty_app_close(&a);
}

UTEST(TtyApp, BracketedPasteIsOneUndoStep)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_enter_screen(&a));   /* arms paste_bracketed */

    app_feed(&a, "\x1b[200~one\ntwo\x1b[201~");
    app_step(&a);
    ASSERT_FALSE(a.paste_on);
    ASSERT_EQ(1u, (size_t)a.sess.doc->hist.pos);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'o'));
    ASSERT_TRUE(cell_is(&a, 2, 0, 't'));   /* second line */

    app_feed(&a, "\x1a");
    app_step(&a);
    ASSERT_EQ(0u, (size_t)a.sess.doc->hist.pos);
    ASSERT_FALSE(cell_is(&a, 2, 0, 't'));

    tty_app_close(&a);
}

/* A combining chain longer than 255 bytes must be emitted verbatim: the
 * cluster length used to truncate to uint8. */
UTEST(TtyApp, LongCombiningClusterVerbatim)
{
    static const char k_mark[2] = { (char)0xCC, (char)0x81 };  /* U+0301 */
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));

    char text[260];
    size_t n = 0;
    text[n++] = 'a';
    for (int i = 0; i < 128; i++) {
        text[n++] = k_mark[0];
        text[n++] = k_mark[1];
    }
    text[n++] = '\n';
    text[n] = 0;
    td_write(&td, "cluster.txt", text);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "cluster.txt",
                                          (char[300]){0}, 300)));
    app_step(&a);

    const BrdTtyCell *c = tty_screen_at(&a.cur, 1, 0);
    ASSERT_TRUE(c != NULL);
    ASSERT_EQ(257u, c->seq_len);
    char needle[258];
    memcpy(needle, text, 257);
    needle[257] = 0;
    ASSERT_TRUE(out_has(&a, needle));
    tty_app_close(&a);

    /* a three-byte base: the truncated length would cut mid-sequence */
    n = 0;
    text[n++] = (char)0xE2;
    text[n++] = (char)0x82;
    text[n++] = (char)0xAC;                    /* U+20AC */
    for (int i = 0; i < 127; i++) {
        text[n++] = k_mark[0];
        text[n++] = k_mark[1];
    }
    text[n++] = '\n';
    text[n] = 0;
    td_write(&td, "wide-cluster.txt", text);

    FakeOps g;
    fake_init(&g);
    BrdTtyOps ops2 = fake_ops(&g);
    ASSERT_TRUE(tty_app_init(&a, &ops2));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "wide-cluster.txt",
                                          (char[300]){0}, 300)));
    app_step(&a);
    c = tty_screen_at(&a.cur, 1, 0);
    ASSERT_TRUE(c != NULL);
    ASSERT_EQ(257u, c->seq_len);
    memcpy(needle, text, 257);
    needle[257] = 0;
    ASSERT_TRUE(out_has(&a, needle));
    tty_app_close(&a);
}

UTEST(TtyApp, WideAndEscapeClusters)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    /* The UTF-8 BOM pins the encoding: without it no-BOM detection
     * reads the broken byte as a single-byte character. */
    td_write(&td, "cjk.txt", "\xef\xbb\xbf\xe4\xbd\xa0\xe5\xa5\xbd\xff\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "cjk.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    ASSERT_TRUE(cell_is(&a, 1, 0, 0x4F60));   /* 你 */
    const BrdTtyCell *c1 = tty_screen_at(&a.cur, 1, 1);
    ASSERT_TRUE(c1 != NULL);
    ASSERT_EQ(0u, c1->cp);
    ASSERT_EQ(0, c1->width);
    ASSERT_TRUE(cell_is(&a, 1, 2, 0x597D));   /* 好 */
    ASSERT_TRUE(cell_is(&a, 1, 4, 0x00D7));   /* escape → × */
    ASSERT_TRUE(cell_flags(&a, 1, 4, BRD_TTY_CF_DIM));

    tty_app_close(&a);
}

UTEST(TtyApp, TabRendersSpacesByCells)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "tab.txt", "a\tb\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "tab.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'a'));
    ASSERT_TRUE(cell_is(&a, 1, 1, ' '));
    ASSERT_TRUE(cell_is(&a, 1, 4, 'b'));   /* tab stop 4 */

    tty_app_close(&a);
}

UTEST(TtyApp, SaveRoundTripByteIdentical)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\ndef\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_feed(&a, "X");          /* "Xabc" */
    app_step(&a);
    app_feed(&a, "\x13");       /* Ctrl+S */
    app_step(&a);

    char buf[64];
    ASSERT_TRUE(td_read(&td, "doc.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "Xabc\ndef\n") == 0);
    ASSERT_TRUE(a.sess.saved_once);
    /* the save stamps the saved marker: clean until the next edit */
    ASSERT_TRUE(!brd_edit_dirty(a.sess.doc, a.sess.saved_once));
    app_feed(&a, "Y");          /* "YXabc" */
    app_step(&a);
    ASSERT_TRUE(brd_edit_dirty(a.sess.doc, a.sess.saved_once));

    tty_app_close(&a);
}

/* The P1 repro: the load stamps the baseline, so undo back to the loaded
 * text is clean without an intermediate save. */
UTEST(TtyApp, LoadedBaselineUndoCleans)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    ASSERT_FALSE(brd_edit_dirty(a.sess.doc, a.sess.saved_once));
    app_feed(&a, "X");
    app_step(&a);
    ASSERT_TRUE(brd_edit_dirty(a.sess.doc, a.sess.saved_once));
    app_feed(&a, "\x1a");       /* Ctrl+Z */
    app_step(&a);
    ASSERT_FALSE(brd_edit_dirty(a.sess.doc, a.sess.saved_once));

    tty_app_close(&a);
}

/* Save, type, undo: clean again and Ctrl+Q exits without a prompt. */
UTEST(TtyApp, SaveUndoCleansAndQuits)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_feed(&a, "X");
    app_step(&a);
    app_feed(&a, "\x13");       /* Ctrl+S */
    app_step(&a);
    ASSERT_FALSE(brd_edit_dirty(a.sess.doc, a.sess.saved_once));
    app_feed(&a, "Y");
    app_step(&a);
    ASSERT_TRUE(brd_edit_dirty(a.sess.doc, a.sess.saved_once));
    app_feed(&a, "\x1a");       /* Ctrl+Z */
    app_step(&a);
    ASSERT_FALSE(brd_edit_dirty(a.sess.doc, a.sess.saved_once));
    app_feed(&a, "\x11");       /* Ctrl+Q */
    app_step(&a);
    ASSERT_TRUE(a.quit);

    tty_app_close(&a);
}

UTEST(TtyApp, SaveAsExistingTargetConfirms)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "exists.txt", "old\n"));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "hello");
    app_step(&a);
    tty_keys_exec_action(&a, TTY_ACT_SAVE_AS, 0, false);
    char path[300];
    td_path(&td, "exists.txt", path, sizeof path);
    app_feed(&a, path);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_TRUE(a.confirm_target);
    ASSERT_FALSE(a.confirm_path_is_pdf);

    char buf[64];
    ASSERT_TRUE(td_read(&td, "exists.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "old\n") == 0);
    ASSERT_TRUE(strcmp(a.mb.buf, path) == 0);

    app_feed(&a, "n");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_FALSE(a.confirm_target);
    ASSERT_TRUE(strcmp(a.mb.buf, path) == 0);
    ASSERT_TRUE(td_read(&td, "exists.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "old\n") == 0);

    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_TRUE(a.confirm_target);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    app_feed(&a, "\x1b[C\x1b[C\x1b[C");  /* UTF-8 → CP1251 */
    app_step(&a);
    ASSERT_EQ((int)BRD_ENC_CP1251, (int)a.save_opts.encoding);
    save_opts_accept(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_EQ((int)BRD_ENC_CP1251, (int)a.sess.encoding);
    ASSERT_TRUE(td_read(&td, "exists.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "hello") == 0);
    ASSERT_TRUE(a.sess.has_path);

    tty_app_close(&a);
}

UTEST(TtyApp, SaveAsOptionsEncodingBomEol)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "abc\n");
    app_step(&a);

    tty_keys_exec_action(&a, TTY_ACT_SAVE_AS, 0, false);
    char path[300];
    td_path(&td, "wide.txt", path, sizeof path);
    app_feed(&a, path);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    ASSERT_EQ((int)BRD_ENC_UTF8, (int)a.save_opts.encoding);
    ASSERT_EQ((int)BRD_EOL_NONE, (int)a.save_opts.eol);

    app_feed(&a, "\x1b[C");             /* encoding → UTF-16 LE */
    app_step(&a);
    ASSERT_EQ((int)BRD_ENC_UTF16_LE, (int)a.save_opts.encoding);
    app_feed(&a, "\x1b[B\x1b[C");       /* BOM row → on */
    app_step(&a);
    ASSERT_TRUE(a.save_opts.bom);
    app_feed(&a, "\x1b[B\x1b[C");       /* EOL row → LF */
    app_step(&a);
    ASSERT_EQ((int)BRD_EOL_LF, (int)a.save_opts.eol);
    app_feed(&a, "\x1b[B\r");           /* Save row */
    app_step(&a);

    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_EQ((int)BRD_ENC_UTF16_LE, (int)a.sess.encoding);
    ASSERT_TRUE(a.sess.bom);
    ASSERT_EQ((int)BRD_EOL_LF, (int)a.sess.eol_policy);

    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(path, &bytes, &len, NULL, NULL));
    const uint8_t want[] = { 0xFF, 0xFE, 'a', 0, 'b', 0, 'c', 0, '\n', 0 };
    ASSERT_EQ(sizeof want, len);
    ASSERT_TRUE(memcmp(bytes, want, sizeof want) == 0);
    free(bytes);

    tty_app_close(&a);
}

UTEST(TtyApp, SaveAsOptionsCancelAndBomPolicy)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "abc");
    app_step(&a);

    tty_keys_exec_action(&a, TTY_ACT_SAVE_AS, 0, false);
    char path[300];
    td_path(&td, "cancel.txt", path, sizeof path);
    app_feed(&a, path);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);

    app_feed(&a, "\x1b[C\x1b[C\x1b[C");  /* UTF-8 → CP1251 */
    app_step(&a);
    ASSERT_EQ((int)BRD_ENC_CP1251, (int)a.save_opts.encoding);
    ASSERT_FALSE(a.save_opts.bom);
    app_feed(&a, "\x1b[B\x1b[C");        /* BOM row is n/a: no toggle */
    app_step(&a);
    ASSERT_FALSE(a.save_opts.bom);
    app_feed(&a, "\x1b");                /* cancel */
    app_step(&a);

    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_FALSE(a.sess.has_path);
    ASSERT_EQ((int)BRD_ENC_UTF8, (int)a.sess.encoding);
    ASSERT_TRUE(access(path, F_OK) != 0);

    tty_app_close(&a);
}

UTEST(TtyApp, SaveAsSamePathDoesNotConfirm)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "abc\n"));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_feed(&a, "X");
    app_step(&a);

    tty_keys_exec_action(&a, TTY_ACT_SAVE_AS, 0, false);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_FALSE(a.confirm_target);

    char buf[64];
    ASSERT_TRUE(td_read(&td, "doc.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "Xabc\n") == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, NewKeepsDirtyUntilConfirmed)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    tty_keys_exec_action(&a, TTY_ACT_NEW, 0, false);
    ASSERT_FALSE(a.sess.has_path);
    ASSERT_FALSE(brd_doc_has_text(a.sess.doc));

    app_feed(&a, "X");
    app_step(&a);
    ASSERT_TRUE(brd_doc_has_text(a.sess.doc));
    tty_keys_exec_action(&a, TTY_ACT_NEW, 0, false);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ((int)TTY_CONFIRM_NEW, (int)a.confirm_goal);
    app_feed(&a, "n");
    app_step(&a);
    ASSERT_TRUE(brd_doc_has_text(a.sess.doc));   /* the edit survived */

    tty_keys_exec_action(&a, TTY_ACT_NEW, 0, false);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_FALSE(a.sess.has_path);
    ASSERT_FALSE(brd_doc_has_text(a.sess.doc));

    tty_app_close(&a);
}

UTEST(TtyApp, QuitResumesAfterTargetCancel)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "exists.txt", "old\n"));

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "X");
    app_step(&a);
    app_feed(&a, "\x11");               /* Ctrl+Q: dirty confirm */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    app_feed(&a, "y");                  /* save: Untitled → Save As */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_TRUE(a.confirm_save_as);

    char path[300];
    td_path(&td, "exists.txt", path, sizeof path);
    app_feed(&a, path);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_TRUE(a.confirm_target);
    ASSERT_EQ((int)TTY_CONFIRM_QUIT, (int)a.confirm_goal);
    app_feed(&a, "n");                  /* back to the prompt */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_FALSE(a.confirm_target);
    ASSERT_EQ((int)TTY_CONFIRM_QUIT, (int)a.confirm_goal);

    char backs[512];
    size_t np = strlen(path);
    if (np > sizeof backs - 1) np = sizeof backs - 1;
    memset(backs, 0x7f, np);
    backs[np] = 0;
    app_feed(&a, backs);
    app_step(&a);

    char fresh[300];
    td_path(&td, "fresh.txt", fresh, sizeof fresh);
    app_feed(&a, fresh);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    save_opts_accept(&a);
    ASSERT_TRUE(a.quit);
    char buf[64];
    ASSERT_TRUE(td_read(&td, "fresh.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "X") == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, PrintToPdfExistingTargetConfirms)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "hello\n"));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));

    tty_keys_exec_action(&a, TTY_ACT_PRINT_PDF, 0, false);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    char pdf[512];
    size_t pdf_len = a.mb.len < sizeof pdf - 1 ? a.mb.len : sizeof pdf - 1;
    memcpy(pdf, a.mb.buf, pdf_len);
    pdf[pdf_len] = 0;
    ASSERT_TRUE(tty_file_write_direct(pdf, (const uint8_t *)"old", 3));

    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_TRUE(a.confirm_target);
    ASSERT_TRUE(a.confirm_path_is_pdf);

    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(pdf, &bytes, &len, NULL, NULL));
    ASSERT_EQ(3u, len);
    free(bytes);
    bytes = NULL;

    app_feed(&a, "n");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_FALSE(a.confirm_target);
    ASSERT_TRUE(tty_file_read_bytes(pdf, &bytes, &len, NULL, NULL));
    ASSERT_EQ(3u, len);
    free(bytes);
    bytes = NULL;

    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_TRUE(a.confirm_target);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(tty_file_read_bytes(pdf, &bytes, &len, NULL, NULL));
    ASSERT_TRUE(len >= 8);
    ASSERT_TRUE(memcmp(bytes, "%PDF-1.4", 8) == 0);
    free(bytes);

    unlink(pdf);
    tty_app_close(&a);
}

UTEST(TtyApp, CtrlSSavesUntitledThroughSaveAs)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "X");
    app_step(&a);
    app_feed(&a, "\x13");               /* Ctrl+S on Untitled */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ((int)TTY_MB_SAVE_AS, (int)a.mb.kind);

    char path[300], buf[64];
    td_path(&td, "new.txt", path, sizeof path);
    app_feed(&a, path);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    save_opts_accept(&a);
    ASSERT_TRUE(a.sess.has_path);
    ASSERT_TRUE(td_read(&td, "new.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "X") == 0);
    ASSERT_FALSE(brd_edit_dirty(a.sess.doc, a.sess.saved_once));

    tty_app_close(&a);
}

UTEST(TtyApp, QuitPromptPaths)
{
    /* 'n' exits without saving */
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_feed(&a, "X");
    app_step(&a);
    app_feed(&a, "\x11");       /* Ctrl+Q */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_FALSE(a.quit);

    app_feed(&a, "n");
    app_step(&a);
    ASSERT_TRUE(a.quit);
    char buf[64];
    ASSERT_TRUE(td_read(&td, "doc.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "abc\n") == 0);
    tty_app_close(&a);

    /* 'y' saves and exits */
    fake_init(&f);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    b.gutter = false;
    ASSERT_TRUE(tty_app_load(&b, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_feed(&b, "X");
    app_step(&b);
    app_feed(&b, "\x11");
    app_step(&b);
    app_feed(&b, "y");
    app_step(&b);
    ASSERT_TRUE(b.quit);
    ASSERT_TRUE(td_read(&td, "doc.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "Xabc\n") == 0);
    tty_app_close(&b);

    /* Esc cancels the prompt, second Esc after clearing edits re-asks */
    fake_init(&f);
    BrdTtyApp c;
    BrdTtyOps ops3 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&c, &ops3));
    c.gutter = false;
    ASSERT_TRUE(tty_app_load(&c, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_feed(&c, "X");
    app_step(&c);
    app_feed(&c, "\x11");
    app_step(&c);
    app_feed(&c, "\x1b");
    app_step(&c);
    ASSERT_EQ(TTY_MODE_NONE, c.mode);
    ASSERT_FALSE(c.quit);
    tty_app_close(&c);
}

UTEST(TtyApp, EscChainSelectionThenClose)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "hi");
    app_step(&a);
    app_feed(&a, "\x01");       /* Ctrl+A selects */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.has_selection);
    app_feed(&a, "\x1b");       /* ESC: selection goes first */
    app_step(&a);
    ASSERT_FALSE(a.edit[0].view.has_selection);
    ASSERT_FALSE(a.quit);       /* still editing: the doc is dirty */
    app_feed(&a, "\x1b");       /* first ESC of the pair: only a hint */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strstr(a.msg, "press Esc again") != NULL);
    app_feed(&a, "\x1b");       /* second ESC → the save prompt */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    app_feed(&a, "n");
    app_step(&a);
    ASSERT_TRUE(a.quit);

    tty_app_close(&a);
}

UTEST(TtyApp, ModeGateEatsKeysUntilEsc)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "X");
    app_step(&a);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'X'));

    a.mode = TTY_MODE_PROMPT;   /* the entry point arrives with its slice */
    app_feed(&a, "YZ");
    app_feed(&a, "\x1b[C");
    app_feed(&a, "\x11");       /* Ctrl+Q must not quit through the gate */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_FALSE(a.quit);
    ASSERT_TRUE(cell_is(&a, 1, 1, 0));

    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    app_feed(&a, "Y");
    app_step(&a);
    ASSERT_TRUE(cell_is(&a, 1, 1, 'Y'));

    tty_app_close(&a);
}

UTEST(TtyApp, MenuModeConsumesKeysUntilEsc)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "hi");
    app_step(&a);
    a.mode = TTY_MODE_MENU;
    app_feed(&a, "\x1b[Z");     /* any key: consumed, nothing hits the doc */
    app_feed(&a, "x");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_MENU, a.mode);
    ASSERT_TRUE(cell_is(&a, 1, 2, 'N'));

    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    tty_app_close(&a);
}

UTEST(TtyApp, OverlayHelpersPaintAndClip)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_step(&a);

    tty_render_text_out(&a, 2, 3, "Open", 0xCCCCCCu,
                        BRD_TTY_CF_REVERSE);
    for (int i = 0; i < 4; i++)
        ASSERT_TRUE(cell_is(&a, 2, 3 + i, (uint32_t)("Open"[i])));
    const BrdTtyCell *c = tty_screen_at(&a.cur, 2, 3);
    ASSERT_EQ((uint32_t)0xCCCCCCu, c->fg);
    ASSERT_TRUE(cell_flags(&a, 2, 3, BRD_TTY_CF_REVERSE));

    tty_render_fill_rect(&a, 4, 4, 2, 3, BRD_TTY_COLOR_DEFAULT,
                         BRD_TTY_CF_REVERSE);
    ASSERT_TRUE(cell_is(&a, 5, 6, 0));
    ASSERT_TRUE(cell_flags(&a, 5, 6, BRD_TTY_CF_REVERSE));

    tty_render_text_out(&a, TTY_ROWS - 1, TTY_COLS - 2, "toolong",
                        BRD_TTY_COLOR_DEFAULT, 0);
    tty_render_fill_rect(&a, 1, TTY_COLS - 1, 3, 5, BRD_TTY_COLOR_DEFAULT,
                         0);

    tty_app_close(&a);
}

UTEST(TtyApp, OverlayDiffRepaintsOnlyOverlay)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "hello\nworld\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);               /* prev = the plain document frame */
    out_reset(&a);
    tty_out_clear(&a.out);

    tty_render_text_out(&a, 2, 0, "MENU", 0xCCCCCCu,
                        BRD_TTY_CF_REVERSE);
    tty_paint_diff(&a.cur, &a.prev, &a.paint, &a.out);
    a.ops.write_out(a.ops.ud, a.out.p, (int)a.out.len);

    ASSERT_TRUE(out_has(&a, "\x1b[3;1H"));
    ASSERT_FALSE(out_has(&a, "\x1b[1;"));
    ASSERT_FALSE(out_has(&a, "\x1b[2;"));

    tty_app_close(&a);
}

UTEST(TtyApp, MenubarRenderedOnRow0)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_step(&a);

    ASSERT_TRUE(cell_flags(&a, 0, 0, BRD_TTY_CF_REVERSE));
    ASSERT_TRUE(cell_is(&a, 0, 1, 'F'));    /* " File " */
    ASSERT_TRUE(cell_is(&a, 0, 7, 'E'));    /* " Edit " */
    ASSERT_TRUE(cell_is(&a, 0, 13, 'S'));   /* " Search " */

    tty_app_close(&a);
}

UTEST(TtyApp, F9OpensFileMenuAndEscCloses)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_step(&a);

    app_feed(&a, "\x1b[20~");   /* F9 */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_MENU, a.mode);
    ASSERT_FALSE(cell_flags(&a, 1, 2, BRD_TTY_CF_DIM));  /* "New" enabled */

    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(cell_is(&a, 1, 2, 0));   /* the dropdown cells are gone */

    tty_app_close(&a);
}

UTEST(TtyApp, MenuEnterRunsUndo)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "X");
    app_step(&a);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'X'));

    app_feed(&a, "\x1b[20~");   /* F9 → File */
    app_feed(&a, "\x1b[C");     /* Right → Edit */
    app_feed(&a, "\r");         /* Enter → Undo */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_FALSE(cell_is(&a, 1, 0, 'X'));

    tty_app_close(&a);
}

UTEST(TtyApp, MenuLetterRunsUniqueItem)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "\x1b[20~");   /* F9 */
    app_feed(&a, "e");          /* Exit is unique in File */
    app_step(&a);
    ASSERT_TRUE(a.quit);        /* the clean doc quits without a prompt */

    tty_app_close(&a);
}

UTEST(TtyApp, MenuLetterCyclesDuplicates)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "\x1b[20~");   /* F9 */
    app_feed(&a, "s");          /* Save / Save As share the first letter */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_MENU, a.mode);
    ASSERT_TRUE(cell_flags(&a, 7, 2, BRD_TTY_CF_BOLD));   /* Save */

    app_feed(&a, "s");
    app_step(&a);
    ASSERT_TRUE(cell_flags(&a, 8, 2, BRD_TTY_CF_BOLD));   /* Save As */

    tty_app_close(&a);
}

UTEST(TtyApp, MenuCheckboxTogglesWrap)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "\x1b\x7a");   /* Alt+Z: wrap on */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.wrap);

    app_feed(&a, "\x1b[20~");   /* F9 */
    app_feed(&a, "\x1b[C");     /* Edit */
    app_feed(&a, "\x1b[C");     /* Search */
    app_feed(&a, "\x1b[C");     /* View */
    app_step(&a);
    bool check = false;
    for (int32_t c = 0; c < a.cur.cols; c++) {
        const BrdTtyCell *cell = tty_screen_at(&a.cur, 1, c);
        if (cell && cell->cp == 0x2713u) check = true;
    }
    ASSERT_TRUE(check);

    app_feed(&a, "\r");         /* Enter on Word Wrap */
    app_step(&a);
    ASSERT_FALSE(a.edit[0].view.wrap);

    tty_app_close(&a);
}

UTEST(TtyApp, SyntaxMenuAppliesAndPersists)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "site.conf", "user nginx;\n");
    char path[300];

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "site.conf", path,
                                         sizeof path)));
    ASSERT_EQ(BRD_LANG_INI, a.sess.lang);
    ASSERT_FALSE(a.sess.lang_manual);

    app_feed(&a, "\x1b[20~");                  /* F9 → File */
    app_feed(&a, "\x1b[C\x1b[C\x1b[C");        /* Edit, Search, View */
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B");  /* → Syntax */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_TRUE(a.menu.sub_open);
    ASSERT_TRUE(row_has(&a, 1, "Auto"));
    ASSERT_TRUE(row_has(&a, 2, "Off"));

    app_feed(&a, "n");                         /* the only N: Nginx */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_EQ(BRD_LANG_NGINX, a.sess.lang);
    ASSERT_TRUE(a.sess.lang_manual);
    ASSERT_EQ(BRD_LANG_NGINX, brd_lex_lang(a.sess.doc));
    bool stored = false;
    for (size_t i = 0; i < a.mru.count; i++) {
        if (strcmp(a.mru.items[i].path, a.sess.path) != 0) continue;
        ASSERT_STREQ("nginx", a.mru.items[i].lang);
        stored = true;
    }
    ASSERT_TRUE(stored);

    /* Reopening lands on the checked language, not on Auto. */
    app_feed(&a, "\x1b[20~");
    app_feed(&a, "\x1b[C\x1b[C\x1b[C");
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B");
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_TRUE(a.menu.sub_open);
    ASSERT_TRUE(a.menu.sub > 2);
    ASSERT_EQ(BRD_LANG_NGINX, a.sess.lang);

    /* 'a' matches Auto, Apache and ActionScript 3: the second press
     * reaches Auto from Apache. */
    app_feed(&a, "a");
    app_feed(&a, "a");
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_FALSE(a.sess.lang_manual);
    ASSERT_EQ(BRD_LANG_INI, a.sess.lang);      /* re-detected from .conf */
    for (size_t i = 0; i < a.mru.count; i++) {
        if (strcmp(a.mru.items[i].path, a.sess.path) != 0) continue;
        ASSERT_STREQ("", a.mru.items[i].lang);
    }

    tty_app_close(&a);
}

UTEST(TtyApp, SyntaxMenuScrollsAndOff)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "notes.txt", "plain\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "notes.txt",
                                         (char[300]){0}, 300)));
    ASSERT_EQ(BRD_LANG_NONE, a.sess.lang);

    app_feed(&a, "\x1b[20~");
    app_feed(&a, "\x1b[C\x1b[C\x1b[C");
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B");
    app_feed(&a, "\r");
    app_feed(&a, "n");                         /* Nginx */
    app_step(&a);
    ASSERT_EQ(BRD_LANG_NGINX, a.sess.lang);
    ASSERT_TRUE(a.sess.lang_manual);

    /* Shrink the terminal: the submenu is longer than one screen and has
     * to scroll to the checked row. */
    f.rows = 10;
    f.cols = 60;
    app_feed(&a, "\x1b[8;10;60t");
    app_step(&a);
    ASSERT_EQ(10, a.cur.rows);

    app_feed(&a, "\x1b[20~");
    app_feed(&a, "\x1b[C\x1b[C\x1b[C");
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B");
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_TRUE(a.menu.sub_open);
    ASSERT_TRUE(a.menu.sub_top > 0);
    bool nginx_visible = false, auto_visible = false;
    for (int32_t r = 1; r < a.cur.rows; r++) {
        if (row_has(&a, r, "Nginx")) nginx_visible = true;
        if (row_has(&a, r, "Auto")) auto_visible = true;
    }
    ASSERT_TRUE(nginx_visible);
    ASSERT_FALSE(auto_visible);

    app_feed(&a, "\x1b[A\x1b[A");              /* Up keeps the row in view */
    app_step(&a);
    ASSERT_TRUE(a.menu.sub_top > 0);

    app_feed(&a, "\x1b[5~\x1b[5~\x1b[5~\x1b[5~\x1b[5~"); /* PgUp ×5 → Auto */
    app_step(&a);
    ASSERT_EQ(0, a.menu.sub);
    ASSERT_TRUE(row_has(&a, 1, "Auto"));

    app_feed(&a, "o");                         /* Off is unique */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_EQ(BRD_LANG_NONE, a.sess.lang);
    ASSERT_TRUE(a.sess.lang_manual);
    for (size_t i = 0; i < a.mru.count; i++) {
        if (strcmp(a.mru.items[i].path, a.sess.path) != 0) continue;
        ASSERT_STREQ("none", a.mru.items[i].lang);
    }

    tty_app_close(&a);
}

UTEST(TtyApp, MenuUndecodableNavWorks)
{
    /* Search items mapped onto core commands are live */
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    /* A BOM keeps the broken byte an undecodable escape, not 1251 text. */
    td_write(&td, "bin.txt", "\xef\xbb\xbf" "ab\xff" "cd\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "bin.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[20~");   /* F9 → File */
    app_feed(&a, "\x1b[C");     /* Edit */
    app_feed(&a, "\x1b[C");     /* Search */
    app_feed(&a, "\x1b[B");     /* Down → Replace */
    app_feed(&a, "\x1b[B");     /* → Go to Line (grey Find Next skipped) */
    app_feed(&a, "\x1b[B");     /* → Go to Start of File */
    app_feed(&a, "\x1b[B");     /* → Go to End of File */
    app_feed(&a, "\x1b[B");     /* → Next Undecodable Byte */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_EQ(2, a.edit[0].view.caret_col);   /* the \xff escape at col 2 */

    tty_app_close(&a);
}

UTEST(TtyApp, WrapToggleAndInvisibles)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "\x1b\x7a");   /* Alt+Z (ESC prefix) → wrap on */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.wrap);

    app_feed(&a, "\x1b\x7a");
    app_step(&a);
    ASSERT_FALSE(a.edit[0].view.wrap);

    app_feed(&a, "\x1b" "8");      /* Alt+8 → invisibles on */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.show_invisibles);

    tty_app_close(&a);
}

/* Rows below the document stay blank under wrap: the clamped wrap
 * lookup must not repeat the last line's text or gutter number. */
UTEST(TtyApp, WrapRowsBelowDocumentStayBlank)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "short.txt", "alpha\nbeta");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = true;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "short.txt", (char[300]){0},
                                         300)));
    app_feed(&a, "\x1b\x7a");   /* Alt+Z → wrap on */
    app_step(&a);

    ASSERT_TRUE(a.edit[0].view.wrap);
    ASSERT_TRUE(row_has(&a, 1, "alpha"));
    ASSERT_TRUE(row_has(&a, 2, "beta"));
    ASSERT_FALSE(row_has(&a, 3, "beta"));
    ASSERT_FALSE(cell_is(&a, 3, 1, '2'));
    ASSERT_TRUE(cell_is(&a, 3, 3, 0));

    tty_app_close(&a);
}

UTEST(TtyApp, InvisiblesEolMarks)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "eol.txt", "ab\r\n\ncd\nx\r");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "eol.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    ASSERT_TRUE(cell_is(&a, 1, 2, 0));   /* no marks while off */
    ASSERT_TRUE(cell_is(&a, 2, 0, 0));

    app_feed(&a, "\x1b" "8");            /* Alt+8 → invisibles on */
    app_step(&a);

    ASSERT_TRUE(cell_is(&a, 1, 2, 0x2193));   /* CRLF: ↓ then ← */
    ASSERT_TRUE(cell_is(&a, 1, 3, 0x2190));
    ASSERT_TRUE(cell_flags(&a, 1, 2, BRD_TTY_CF_DIM));
    ASSERT_TRUE(cell_is(&a, 2, 0, 0x2193));   /* empty LF line */
    ASSERT_TRUE(cell_is(&a, 3, 2, 0x2193));   /* LF line */
    ASSERT_TRUE(cell_is(&a, 4, 1, 0x2190));   /* CR line */
    ASSERT_TRUE(cell_is(&a, 5, 0, 0));        /* last line: no terminator */

    tty_app_close(&a);
}

UTEST(TtyApp, InvisiblesEolMarksRespectWrap)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char text[128];
    memset(text, 'a', 100);
    text[100] = '\n';
    text[101] = 'b';
    text[102] = '\n';
    text[103] = 0;
    td_write(&td, "long.txt", text);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "long.txt", (char[300]){0},
                                         300)));
    app_feed(&a, "\x1b\x7a");   /* Alt+Z → wrap on */
    app_feed(&a, "\x1b" "8");   /* Alt+8 → invisibles on */
    app_step(&a);

    ASSERT_TRUE(cell_is(&a, 1, 79, 'a'));     /* first visual row: text */
    ASSERT_TRUE(cell_is(&a, 2, 19, 'a'));
    ASSERT_TRUE(cell_is(&a, 2, 20, 0x2193));  /* mark after the line end */
    ASSERT_TRUE(cell_is(&a, 3, 0, 'b'));
    ASSERT_TRUE(cell_is(&a, 3, 1, 0x2193));

    tty_app_close(&a);
}

UTEST(TtyApp, MinibufferRendersUtf8)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "abc");
    app_step(&a);
    app_feed(&a, "\x06");   /* Ctrl+F → find prompt */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);

    app_feed(&a, "\xd0\x9f\xd1\x80\xd0\xb8");   /* Russian "Pri" */
    app_step(&a);

    int32_t row = TTY_ROWS - 1;
    ASSERT_TRUE(cell_is(&a, row, 6, 0x041F));   /* PE (capital) */
    ASSERT_TRUE(cell_is(&a, row, 7, 0x0440));   /* ER (lower) */
    ASSERT_TRUE(cell_is(&a, row, 8, 0x0438));   /* I (lower) */
    const BrdTtyCell *c = tty_screen_at(&a.cur, row, 6);
    ASSERT_TRUE(c != NULL);
    ASSERT_EQ(1u, c->width);
    ASSERT_EQ(9, tty_minibuf_caret_col(&a));    /* label 6 + 3 cells */

    tty_app_close(&a);
}

UTEST(TtyApp, MinibufferRendersWideGlyph)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "abc");            /* find needs text; the caret is at EOL */
    app_step(&a);
    app_feed(&a, "\x06");
    app_step(&a);
    app_feed(&a, "\xe4\xbd\xa0");   /* 你 */
    app_step(&a);

    int32_t row = TTY_ROWS - 1;
    const BrdTtyCell *c0 = tty_screen_at(&a.cur, row, 6);
    const BrdTtyCell *c1 = tty_screen_at(&a.cur, row, 7);
    ASSERT_TRUE(c0 != NULL && c1 != NULL);
    ASSERT_EQ(0x4F60u, c0->cp);
    ASSERT_EQ(2u, c0->width);
    ASSERT_EQ(0u, c1->width);                   /* continuation cell */
    ASSERT_EQ(8, tty_minibuf_caret_col(&a));    /* 6 + 2 cells */

    tty_minibuf_click(&a, row, 6);              /* left half → before */
    ASSERT_EQ(0u, a.mb.cur);
    tty_minibuf_click(&a, row, 7);              /* right half → after */
    ASSERT_EQ(3u, a.mb.cur);

    tty_app_close(&a);
}

UTEST(TtyApp, MinibufferCursorFollowsInput)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "abc");
    app_step(&a);
    app_feed(&a, "\x06");   /* Ctrl+F */
    app_step(&a);
    ASSERT_EQ(TTY_ROWS - 1, a.caret_row);
    ASSERT_EQ(6, a.caret_col);                  /* "Find: " */

    app_feed(&a, "\xd0\x9f\xd1\x80\xd0\xb8");  /* Russian "Pri" */
    app_step(&a);
    ASSERT_EQ(TTY_ROWS - 1, a.caret_row);
    ASSERT_EQ(9, a.caret_col);

    app_feed(&a, "\xe4\xbd\xa0");              /* 你 → two cells */
    app_step(&a);
    ASSERT_EQ(11, a.caret_col);

    app_feed(&a, "\x1b[H");                    /* Home */
    app_step(&a);
    ASSERT_EQ(6, a.caret_col);

    tty_app_close(&a);
}

UTEST(TtyApp, ResizeViaWinchAndEscapeSequence)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    f.winch = true;
    out_reset(&a);
    app_step(&a);
    /* same size → repaint still emitted (full diff repaint path) */
    ASSERT_TRUE(out_has(&a, "\x1b[1;1H"));

    f.rows = 10;
    f.cols = 40;
    app_feed(&a, "\x1b[8;10;40t");   /* CSI 8;rows;cols t */
    app_step(&a);
    ASSERT_EQ(10, a.cur.rows);
    ASSERT_EQ(40, a.cur.cols);
    ASSERT_EQ(8, a.vp[0].rows);
    ASSERT_TRUE(cell_flags(&a, 9, 0, BRD_TTY_CF_REVERSE));

    tty_app_close(&a);
}

/* One dense read of ENTER bytes must survive the decoder queue: 1024
 * events exceed the old 512-slot cap and the tail was dropped. */
UTEST(TtyApp, DenseEnterChunkKeepsInput)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    char in[1025];
    memset(in, '\r', 1024);
    in[1024] = 0;
    app_feed(&a, in);
    app_step(&a);
    ASSERT_EQ(1025, a.sess.doc->line_count);
    tty_app_close(&a);
}

UTEST(TtyApp, ByteFeedingEqualsWholeChunks)
{
    /* the loop-level twin of the decoder invariant for non-ESC input:
     * feed one byte per step == feed the sequence at once (ESC-alone
     * resolves on a wait timeout, so ESC sequences are excluded) */
    const char *seq = "hi\x01\x03\x16";
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    for (const char *p = seq; *p; p++) {
        char one[2] = { *p, 0 };
        app_feed(&a, one);
        app_step(&a);
    }
    FakeOps g;
    fake_init(&g);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    b.gutter = false;
    app_feed(&b, seq);
    app_step(&b);

    const BrdView *va = &a.edit[0].view;
    const BrdView *vb = &b.edit[0].view;
    ASSERT_EQ(va->caret_row, vb->caret_row);
    ASSERT_EQ(va->caret_col, vb->caret_col);
    ASSERT_EQ(2, va->caret_col);   /* pasted "hi" replaced the selection */
    ASSERT_TRUE(cell_is(&a, 1, 1, 'i'));
    ASSERT_TRUE(cell_is(&b, 1, 1, 'i'));
    ASSERT_FALSE(cell_is(&a, 1, 2, 'h'));
    ASSERT_FALSE(cell_is(&b, 1, 2, 'h'));

    tty_app_close(&a);
    tty_app_close(&b);
}

UTEST(TtyApp, EofQuitsWithoutPrompt)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    f.wait_rc = -1;             /* stdin closed */
    app_step(&a);
    ASSERT_TRUE(a.quit);
    tty_app_close(&a);
}

UTEST(TtyApp, WriteFailureStopsTheLoop)
{
    FakeOps f;
    fake_init(&f);
    TempDir rec;
    ASSERT_TRUE(td_make(&rec));
    RecEnv env;
    rec_env_begin(&env, &rec);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    f.write_ok = false;
    app_feed(&a, "X");
    app_step(&a);
    ASSERT_TRUE(a.failed);
    ASSERT_TRUE(a.quit);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);
    tty_app_close(&a);
    rec_env_end(&env);
}


static bool exec_read_called;
static bool stub_exec_read(uint8_t **out, size_t *out_len)
{
    exec_read_called = true;
    const char *payload = "from-exec";
    *out_len = strlen(payload);
    *out = (uint8_t *)malloc(*out_len);
    memcpy(*out, payload, *out_len);
    return true;
}

static int exec_writes;
static size_t exec_last_len;

static bool stub_exec_write(const uint8_t *bytes, size_t len)
{
    (void)bytes;
    exec_last_len = len;
    exec_writes++;
    return true;
}

static bool stub_exec_write_fail(const uint8_t *bytes, size_t len)
{
    (void)bytes;
    (void)len;
    return false;
}

static void exec_stub_install(void)
{
    tty_clip_exec_set_backend(stub_exec_read, stub_exec_write);
}

UTEST(TtyApp, CopyEmitsOsc52AndPasteUsesResponse)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "hi");
    app_step(&a);
    out_reset(&a);
    app_feed(&a, "\x01");       /* Ctrl+A */
    app_step(&a);
    exec_writes = 0;
    app_feed(&a, "\x03");       /* Ctrl+C */
    app_step(&a);
    /* the copy also reached the exec tool (Terminal.app needs it) */
    ASSERT_EQ(1, exec_writes);
    /* the copy emitted an OSC 52 set with the base64 of "hi" */
    ASSERT_TRUE(out_has(&a, "\x1b]52;c;aGk="));

    /* the terminal answers a query: "okay" base64 b2theQ== */
    tty_clip_store_close(&a.clip);
    tty_clip_store_init(&a.clip);   /* empty store, response still trusted */
    ASSERT_FALSE(a.clip.has);
    out_reset(&a);
    app_feed(&a, "\x16");       /* Ctrl+V → query */
    app_step(&a);
    ASSERT_TRUE(a.paste_pending);
    ASSERT_TRUE(out_has(&a, "\x1b]52;c;?"));
    app_feed(&a, "\x1b]52;c;b2theQ==\x1b\\");
    app_step(&a);
    ASSERT_FALSE(a.paste_pending);
    /* the paste replaced the active selection ("hi") */
    ASSERT_TRUE(cell_is(&a, 1, 0, 'o'));
    ASSERT_TRUE(cell_is(&a, 1, 3, 'y'));
    ASSERT_FALSE(cell_is(&a, 1, 4, 'y'));

    tty_app_close(&a);
}

UTEST(TtyApp, PasteFallsBackToExecOnSilence)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    /* stub exec backend: the terminal never answers, the tool chain does */
    exec_read_called = false;
    tty_clip_exec_set_backend(stub_exec_read, stub_exec_write);

    app_feed(&a, "hi");
    app_step(&a);
    app_feed(&a, "\x16");       /* Ctrl+V: empty store, query first */
    app_step(&a);
    ASSERT_TRUE(a.paste_pending);
    ASSERT_FALSE(exec_read_called);
    /* the terminal stays silent: the 300 ms deadline picks the exec chain */
    f.now += 300000;
    app_step(&a);
    ASSERT_TRUE(exec_read_called);
    ASSERT_FALSE(a.paste_pending);
    ASSERT_TRUE(cell_is(&a, 1, 2, 'f'));   /* hi + from-exec */
    ASSERT_TRUE(cell_is(&a, 1, 10, 'c'));

    /* a late response has no outstanding query: it is ignored */
    app_feed(&a, "\x1b]52;c;b2theQ==\x1b\\");
    app_step(&a);
    ASSERT_TRUE(a.clip.has);
    ASSERT_EQ(9u, a.clip.len);
    ASSERT_FALSE(cell_is(&a, 1, 11, 'o'));

    exec_stub_install();
    tty_app_close(&a);
}

/* Regression (WSL live acceptance 2026-12-16): pasting a column clip at a
 * bare caret corrupted the target lines and the undo stack could not
 * restore them. Byte-level repro of the full chain: block copy, caret
 * move, paste, one undo. */
UTEST(TtyApp, ColumnPasteAtBareCaretThenUndoRestores)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "r1aaaa\rr2bbbb\rr3cccc\rr4dddd\r"
                 "r5eeee\rr6ffff\rr7gggg\rr8hhhh");
    app_step(&a);
    ASSERT_EQ(8, a.sess.doc->line_count);

    /* block over 0-based rows 1-3 (= lines 2-4), cols 1-6 (whole
     * six-char lines) */
    app_feed(&a, "\x1b[H\x1b[A\x1b[A\x1b[A\x1b[A\x1b[A\x1b[A");
    app_step(&a);
    app_feed(&a, "\x1b[1;4B\x1b[1;4B");
    app_step(&a);
    app_feed(&a, "\x1b[1;4C\x1b[1;4C\x1b[1;4C\x1b[1;4C\x1b[1;4C");
    app_step(&a);
    app_feed(&a, "\x03");                    /* Ctrl+C: column copy */
    app_step(&a);
    ASSERT_TRUE(a.clip.has);
    ASSERT_TRUE(a.clip.column);

    /* collapse, park the caret mid-document at line 5 col 1 */
    app_feed(&a, "\x1b[B\x1b[H");
    app_step(&a);

    /* one undo step after the paste must restore these bytes exactly */
    char pre[8][64];
    uint32_t pre_len[8];
    for (int r = 0; r < 8; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, r);
        ASSERT_TRUE(lb.len < sizeof pre[0]);
        memcpy(pre[r], lb.ptr, lb.len);
        pre_len[r] = lb.len;
    }

    app_feed(&a, "\x16");                    /* Ctrl+V: column paste */
    app_step(&a);

    ASSERT_EQ(8, a.sess.doc->line_count);
    const char *want[8] = {
        "r1aaaa", "r2bbbb", "r3cccc", "r4dddd",
        "r2bbbr5eeee", "r3cccr6ffff", "r4dddr7gggg", "r8hhhh",
    };
    for (int r = 0; r < 8; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, r);
        ASSERT_EQ((uint32_t)strlen(want[r]), lb.len);
        ASSERT_TRUE(memcmp(lb.ptr, want[r], lb.len) == 0);
    }

    app_feed(&a, "\x1a");                    /* Ctrl+Z: undo the paste */
    app_step(&a);
    ASSERT_EQ(8, a.sess.doc->line_count);
    for (int r = 0; r < 8; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, r);
        ASSERT_EQ(pre_len[r], lb.len);
        ASSERT_TRUE(memcmp(lb.ptr, pre[r], lb.len) == 0);
    }

    tty_app_close(&a);
}

/* Byte-level mirror of the live acceptance E5+E6 flow on a b_table-shaped
 * document: block ops at the document tail, then a column paste whose
 * cells fall past the last line. The tail paste extends EOF, prefixes the
 * tail rows with the captured cells, and one undo restores everything. */
UTEST(TtyApp, ColumnPasteTailCellsExtendEofThenUndo)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "ROW-1     |item_1\rROW-2     |item_2\rROW-3     |item_3\r"
                 "ROW-4     |item_4\rROW-5     |item_5\rROW-6     |item_6\r"
                 "ROW-7     |item_7\rROW-8     |item_8\rROW-9     |item_9\r"
                 "ROW-10    |item_10\rROW-11   |item_11");
    app_step(&a);
    ASSERT_EQ(11, a.sess.doc->line_count);

    /* E5: block rows 1-3 cells [0,5), Tab replaces the rectangle, undo */
    app_feed(&a, "\x1b[B");                  /* Down -> row 1 */
    app_step(&a);
    app_feed(&a, "\x1b[1;4B\x1b[1;4B");
    app_step(&a);
    app_feed(&a, "\x1b[1;4C\x1b[1;4C\x1b[1;4C\x1b[1;4C\x1b[1;4C");
    app_step(&a);
    app_feed(&a, "\t");                      /* Tab over the block */
    app_step(&a);
    app_feed(&a, "\x1a");                    /* Ctrl+Z */
    app_step(&a);

    /* E6: rebuild the block, copy, Esc-clear, four downs, Home, paste */
    app_feed(&a, "\x1b[H\x1b[A\x1b[A");
    app_step(&a);
    app_feed(&a, "\x1b[1;4B\x1b[1;4B");
    app_step(&a);
    app_feed(&a, "\x1b[1;4C\x1b[1;4C\x1b[1;4C\x1b[1;4C\x1b[1;4C");
    app_step(&a);
    app_feed(&a, "\x03");                    /* Ctrl+C */
    app_step(&a);
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\x1b[B\x1b[H");
    app_step(&a);                            /* caret parked at (10,0) */

    char pre[11][64];
    uint32_t pre_len[11];
    for (int r = 0; r < 11; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, r);
        ASSERT_TRUE(lb.len < sizeof pre[0]);
        memcpy(pre[r], lb.ptr, lb.len);
        pre_len[r] = lb.len;
    }

    app_feed(&a, "\x16");                    /* Ctrl+V */
    app_step(&a);

    /* the caret never left the tail, so the paste extends EOF by the two
     * cells that fall past the last line; every prefix matches the cell
     * captured from the tail rows */
    ASSERT_EQ(13, a.sess.doc->line_count);
    const char *want[13] = {
        "ROW-1     |item_1", "ROW-2     |item_2", "ROW-3     |item_3",
        "ROW-4     |item_4", "ROW-5     |item_5", "ROW-6     |item_6",
        "ROW-7     |item_7", "ROW-8     |item_8", "ROW-9     |item_9",
        "ROW-10    |item_10", "ROW-9ROW-11   |item_11",
        "ROW-1", "ROW-1",
    };
    for (int r = 0; r < 13; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, r);
        ASSERT_EQ((uint32_t)strlen(want[r]), lb.len);
        ASSERT_TRUE(memcmp(lb.ptr, want[r], lb.len) == 0);
    }

    app_feed(&a, "\x1a");                    /* one undo restores */
    app_step(&a);
    ASSERT_EQ(11, a.sess.doc->line_count);
    for (int r = 0; r < 11; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, r);
        ASSERT_EQ(pre_len[r], lb.len);
        ASSERT_TRUE(memcmp(lb.ptr, pre[r], lb.len) == 0);
    }

    tty_app_close(&a);
}

/* Same chain but the selection is dismissed with Escape (as in the live
 * acceptance flow) instead of an arrow collapse; the paste must behave
 * identically. */
UTEST(TtyApp, ColumnPasteAfterEscClearMatchesArrowCollapse)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "block.txt",
             "ROW-1     |item_1\nROW-2     |item_2\nROW-3     |item_3\n"
             "ROW-4     |item_4\nROW-5     |item_5\nROW-6     |item_6\n"
             "ROW-7     |item_7\nROW-8     |item_8\nROW-9     |item_9\n"
             "ROW-10    |item_10\nROW-11   |item_11");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "block.txt",
                                         (char[300]){0}, 300)));
    app_step(&a);

    /* build block rows 1-3 cells [0,5), copy */
    app_feed(&a, "\x1b[B");
    app_step(&a);
    app_feed(&a, "\x1b[1;4B\x1b[1;4B");
    app_step(&a);
    app_feed(&a, "\x1b[1;4C\x1b[1;4C\x1b[1;4C\x1b[1;4C\x1b[1;4C");
    app_step(&a);
    app_feed(&a, "\x03");
    app_step(&a);

    /* Esc-clear instead of arrow collapse, then park at (7,0) */
    app_feed(&a, "\x1b");
    app_step(&a);
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\x1b[B\x1b[H");
    app_step(&a);

    app_feed(&a, "\x16");                    /* Ctrl+V */
    app_step(&a);

    ASSERT_EQ(11, a.sess.doc->line_count);
    /* the block covered 0-based rows 1-3 (lines 2-4, cells "ROW-2",
     * "ROW-3", "ROW-4"); the paste prefixes the caret row and the two
     * below it */
    const char *want[11] = {
        "ROW-1     |item_1", "ROW-2     |item_2", "ROW-3     |item_3",
        "ROW-4     |item_4", "ROW-5     |item_5", "ROW-6     |item_6",
        "ROW-7     |item_7", "ROW-2ROW-8     |item_8",
        "ROW-3ROW-9     |item_9", "ROW-4ROW-10    |item_10",
        "ROW-11   |item_11",
    };
    for (int r = 0; r < 11; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, r);
        ASSERT_EQ((uint32_t)strlen(want[r]), lb.len);
        ASSERT_TRUE(memcmp(lb.ptr, want[r], lb.len) == 0);
    }

    tty_app_close(&a);
}

/* Regression guard for the live acceptance flake: after a goto the whole
 * viewport must be painted (no blank tail rows) and the target line must
 * be on screen. */
UTEST(TtyApp, GotoPaintsWholeViewport)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char big[64 * 8];
    size_t n = 0;
    for (int i = 1; i <= 60; i++)
        n += (size_t)snprintf(big + n, sizeof big - n, "line%02d\n", i);
    td_write(&td, "many.txt", big);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "many.txt",
                                         (char[300]){0}, 300)));
    app_step(&a);
    ASSERT_TRUE(tty_app_enter_screen(&a));
    app_step(&a);

    app_feed(&a, "\x07");        /* Ctrl+G: go to line */
    app_step(&a);
    app_feed(&a, "45\r");
    app_step(&a);

    ASSERT_EQ(44, a.edit[0].view.caret_row);
    ASSERT_TRUE(a.edit[0].view.caret_row >= a.edit[0].view.v_scroll);
    ASSERT_TRUE(a.edit[0].view.caret_row < a.edit[0].view.v_scroll
                                              + a.vp[0].rows);
    for (int row = 1; row <= a.vp[0].rows; row++)
        ASSERT_TRUE(cell_is(&a, row, 0, 'l'));

    tty_app_close(&a);
}

UTEST(TtyApp, QuitConfirmUnnamedOpensSaveAs)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "X");
    app_step(&a);
    app_feed(&a, "\x11");       /* Ctrl+Q on an unnamed dirty doc */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    app_feed(&a, "y");
    app_step(&a);
    /* no path to save to: the win flow opens Save As, the goal waits */
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ((int)TTY_MB_SAVE_AS, (int)a.mb.kind);
    ASSERT_TRUE(a.confirm_save_as);
    ASSERT_FALSE(a.quit);

    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char path[300], buf[64];
    snprintf(path, sizeof path, "%s/new.txt", td.dir);
    app_feed(&a, path);
    app_step(&a);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    save_opts_accept(&a);
    ASSERT_TRUE(a.quit);
    ASSERT_TRUE(td_read(&td, "new.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "X") == 0);
    tty_app_close(&a);

    /* Esc cancels the Save As and with it the quit */
    fake_init(&f);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    b.gutter = false;
    app_feed(&b, "X");
    app_step(&b);
    app_feed(&b, "\x11");
    app_step(&b);
    app_feed(&b, "y");
    app_step(&b);
    ASSERT_EQ(TTY_MODE_PROMPT, b.mode);
    app_feed(&b, "\x1b");
    app_step(&b);
    ASSERT_EQ(TTY_MODE_NONE, b.mode);
    ASSERT_FALSE(b.confirm_save_as);
    ASSERT_FALSE(b.quit);
    tty_app_close(&b);
}

UTEST(TtyApp, ConfirmSaveErrorShowsMessage)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "X");
    app_step(&a);
    /* a path whose directory does not exist: the write fails */
    snprintf(a.sess.path, sizeof a.sess.path, "/nonexistent-bred4/out.txt");
    a.sess.has_path = true;
    app_feed(&a, "\x11");
    app_step(&a);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_FALSE(a.quit);
    ASSERT_TRUE(strstr(a.msg, "Cannot save file") != NULL);
    /* the failure is visible next to the question, not hidden */
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1, "Cannot save file"));
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1, "Save changes?"));

    tty_app_close(&a);
}

UTEST(TtyApp, GutterGrowthRelayoutsViewport)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));

    ASSERT_EQ(3, tty_render_gutter_width(&a));   /* one line: "  1 " */
    ASSERT_EQ(TTY_COLS - 3, a.vp[0].cells);

    /* 100 Enter presses cross the 3→4 digit boundary; chunks keep the
     * decoder queue (32 events) from dropping them */
    char nl[11];
    memset(nl, '\n', 10);
    nl[10] = 0;
    for (int i = 0; i < 10; i++) app_feed(&a, nl);
    app_step(&a);
    ASSERT_EQ(101, a.sess.doc->line_count);
    ASSERT_EQ(4, tty_render_gutter_width(&a));
    ASSERT_EQ(a.layout_gutter, tty_render_gutter_width(&a));
    ASSERT_EQ(TTY_COLS - 4, a.vp[0].cells);

    tty_app_close(&a);
}

UTEST(TtyApp, ShrinkRevealsCaret)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    char nl[11];
    memset(nl, '\n', 10);
    nl[10] = 0;
    for (int i = 0; i < 5; i++) app_feed(&a, nl);
    app_step(&a);
    int32_t caret_row = a.edit[0].view.caret_row;
    ASSERT_TRUE(caret_row > 40);
    ASSERT_TRUE(caret_row < a.edit[0].view.v_scroll + a.vp[0].rows);

    /* 24 → 6 rows: the caret must not fall below the shorter viewport */
    f.rows = 6;
    f.winch = true;
    app_step(&a);
    ASSERT_EQ(6, a.cur.rows);
    ASSERT_EQ(4, a.vp[0].rows);
    ASSERT_TRUE(caret_row >= a.edit[0].view.v_scroll);
    ASSERT_TRUE(caret_row < a.edit[0].view.v_scroll + a.vp[0].rows);

    tty_app_close(&a);
}

UTEST(TtyApp, WideStatuslineStaysInBounds)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    /* wider than the 1024-byte status builder: ASan catches an OOB read */
    f.cols = 1100;
    f.winch = true;
    app_step(&a);
    ASSERT_EQ(1100, a.cur.cols);
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1, "[No Name]"));
    ASSERT_TRUE(cell_flags(&a, a.cur.rows - 1, a.cur.cols - 1,
                           BRD_TTY_CF_REVERSE));

    tty_app_close(&a);
}

UTEST(TtyApp, PasteIgnoredInOverlays)
{
    FakeOps f;
    fake_init(&f);
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);   /* the settings commit stays local */

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_enter_screen(&a));   /* arms paste_bracketed */

    app_feed(&a, "A");
    app_step(&a);
    ASSERT_EQ(1u, (size_t)brd_doc_line_len(a.sess.doc, 0));

    /* menu: bracketed paste and Ctrl+V are swallowed, no OSC 52 query */
    app_feed(&a, "\x1b[20~");    /* F9 */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_MENU, a.mode);
    out_reset(&a);
    app_feed(&a, "\x1b[200~X\x1b[201~");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_MENU, a.mode);
    ASSERT_EQ(1u, (size_t)brd_doc_line_len(a.sess.doc, 0));
    app_feed(&a, "\x16");       /* Ctrl+V */
    app_step(&a);
    ASSERT_FALSE(a.paste_pending);
    ASSERT_FALSE(out_has(&a, "\x1b]52;c;?"));
    app_feed(&a, "\x1b");
    app_step(&a);

    /* settings */
    app_feed(&a, "\x1b\r");     /* Alt+Enter */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SETTINGS, a.mode);
    app_feed(&a, "\x1b[200~X\x1b[201~");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SETTINGS, a.mode);
    ASSERT_EQ(1u, (size_t)brd_doc_line_len(a.sess.doc, 0));
    app_feed(&a, "\x1b");
    app_step(&a);

    /* dirty-confirm */
    app_feed(&a, "\x1b");       /* first ESC of the pair: hint only */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    app_feed(&a, "\x1b");       /* no selection, dirty → confirm */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    app_feed(&a, "\x1b[200~X\x1b[201~");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ(1u, (size_t)brd_doc_line_len(a.sess.doc, 0));
    app_feed(&a, "\x1b");       /* cancel the confirm */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, StatusAndSeparatorClicksAreInert)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt",
             "0\n1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n11\n12\n13\n14\n15\n16\n17\n"
             "18\n19\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_feed(&a, "\x1b[17~");    /* F6: split, pane 1 focused */
    app_step(&a);
    ASSERT_TRUE(a.split);

    /* focus pane 0 by a press inside its text area */
    app_feed(&a, "\x1b[<0;4;3M");
    app_step(&a);
    ASSERT_EQ(0, a.pane);
    int32_t caret_row = a.edit[0].view.caret_row;
    int32_t v_scroll = a.edit[0].view.v_scroll;

    int32_t sep = TTY_MENU_BAR_ROWS + a.vp[0].rows;
    char seq[32];
    snprintf(seq, sizeof seq, "\x1b[<0;6;%dM", sep + 1);
    app_feed(&a, seq);          /* the split separator */
    app_step(&a);
    ASSERT_EQ(caret_row, a.edit[0].view.caret_row);
    ASSERT_EQ(v_scroll, a.edit[0].view.v_scroll);
    ASSERT_EQ(0, a.pane);

    snprintf(seq, sizeof seq, "\x1b[<0;6;%dM", a.cur.rows);
    app_feed(&a, seq);          /* the statusline */
    app_step(&a);
    ASSERT_EQ(caret_row, a.edit[0].view.caret_row);
    ASSERT_EQ(v_scroll, a.edit[0].view.v_scroll);
    ASSERT_EQ(0, a.pane);

    tty_app_close(&a);
}

UTEST(TtyApp, MenubarClickKeepsModalMode)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "\x0f");       /* Ctrl+O → clean doc: the prompt opens */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ((int)TTY_MB_OPEN, (int)a.mb.kind);
    app_feed(&a, "\x1b[<0;5;1M");   /* menubar click */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ((int)TTY_MB_OPEN, (int)a.mb.kind);
    app_feed(&a, "\x1b");       /* close the prompt */
    app_step(&a);

    app_feed(&a, "A");
    app_step(&a);
    app_feed(&a, "\x1b");       /* first ESC of the pair: hint only */
    app_step(&a);
    app_feed(&a, "\x1b");       /* dirty → confirm */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    app_feed(&a, "\x1b[<0;5;1M");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    app_feed(&a, "n");
    app_step(&a);
    ASSERT_TRUE(a.quit);

    tty_app_close(&a);
}

UTEST(TtyApp, MenuToggleKeysClose)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    static const char *keys[] = { "\x1b[20~", "\x1b[21~", ("\x1b" "f"),
                                  "\x1b\xd0\xb0" };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        app_feed(&a, "\x1b[20~");   /* F9 opens */
        app_step(&a);
        ASSERT_EQ(TTY_MODE_MENU, a.mode);
        app_feed(&a, keys[i]);
        app_step(&a);
        ASSERT_EQ(TTY_MODE_NONE, a.mode);
    }

    tty_app_close(&a);
}

UTEST(TtyApp, BracketPairGetsBracketColor)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    /* brackets are language-scoped: a JSON file with a {} pair */
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "pair.json", "{\n}\n");
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "pair.json", (char[300]){0},
                                         300)));
    /* caret after '}' on row 1: the pair spans rows 0 and 1 */
    brd_edit_set_caret(&a.edit[0], 1, 1, false);
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.brk_kind != 0);
    bool r0 = false, r1 = false;
    for (int32_t c = 0; c < 8; c++) {
        BrdTtyCell *c0 = tty_screen_at(&a.cur, 1, c);
        BrdTtyCell *c1 = tty_screen_at(&a.cur, 2, c);
        if (c0 && c0->cp == '{' && c0->fg == a.theme.bracket) r0 = true;
        if (c1 && c1->cp == '}' && c1->fg == a.theme.bracket) r1 = true;
    }
    ASSERT_TRUE(r0);
    ASSERT_TRUE(r1);

    tty_app_close(&a);
}

UTEST(TtyApp, CtrlOOpenFlowWithDirtyConfirm)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "a.txt", "aaa\n");
    td_write(&td, "b.txt", "bbb\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "a.txt", (char[300]){0},
                                         300)));
    app_feed(&a, "X");
    app_step(&a);

    app_feed(&a, "\x0f");       /* Ctrl+O */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);

    app_feed(&a, "y");          /* save, then the Open prompt */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_TRUE(cell_is(&a, TTY_ROWS - 1, 0, 'O'));
    ASSERT_TRUE(cell_is(&a, TTY_ROWS - 1, 4, ':'));   /* "Open: " */

    char p[300];
    td_path(&td, "b.txt", p, sizeof p);
    app_feed(&a, p);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strstr(a.sess.path, "b.txt") != NULL);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'b'));

    char buf[64];
    ASSERT_TRUE(td_read(&td, "a.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "Xaaa\n") == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, OpenCompletionCycle)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "foo.txt", "one\n");
    td_write(&td, "foo2.txt", "two\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "\x0f");       /* Ctrl+O */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);

    char p[300];
    td_path(&td, "f", p, sizeof p);
    app_feed(&a, p);
    app_step(&a);
    app_feed(&a, "\t");         /* Tab: LCP of foo.txt / foo2.txt */
    app_step(&a);
    char want[300];
    snprintf(want, sizeof want, "%s/foo", td.dir);
    ASSERT_TRUE(strcmp(a.mb.buf, want) == 0);
    ASSERT_EQ(2, a.mb.name_count);

    app_feed(&a, "\t");         /* Tab: cycle → foo2.txt */
    app_step(&a);
    snprintf(want, sizeof want, "%s/foo2.txt", td.dir);
    ASSERT_TRUE(strcmp(a.mb.buf, want) == 0);

    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strstr(a.sess.path, "foo2.txt") != NULL);

    tty_app_close(&a);
}

UTEST(TtyApp, OpenCompletionShiftTabAndArrows)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "foo.txt", "one\n");
    td_write(&td, "foo2.txt", "two\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "\x0f");
    app_step(&a);
    char p[300], want[300];
    td_path(&td, "f", p, sizeof p);
    app_feed(&a, p);
    app_step(&a);
    app_feed(&a, "\t");               /* LCP of foo.txt / foo2.txt */
    app_step(&a);
    ASSERT_EQ(2, a.mb.name_count);
    ASSERT_EQ(0, a.mb.name_sel);

    app_feed(&a, "\x1b[Z");            /* Shift+Tab wraps back from 0 */
    app_step(&a);
    ASSERT_EQ(1, a.mb.name_sel);
    snprintf(want, sizeof want, "%s/foo2.txt", td.dir);
    ASSERT_TRUE(strcmp(a.mb.buf, want) == 0);

    app_feed(&a, "\x1b[Z");            /* Shift+Tab again → foo.txt */
    app_step(&a);
    ASSERT_EQ(0, a.mb.name_sel);
    snprintf(want, sizeof want, "%s/foo.txt", td.dir);
    ASSERT_TRUE(strcmp(a.mb.buf, want) == 0);

    app_feed(&a, "\x1b[B");            /* Down → foo2.txt */
    app_step(&a);
    ASSERT_EQ(1, a.mb.name_sel);

    app_feed(&a, "\x1b[A");            /* Up → foo.txt */
    app_step(&a);
    ASSERT_EQ(0, a.mb.name_sel);
    ASSERT_FALSE(a.mb.hist_active);    /* the panel owns the arrows */

    /* a modal prompt dims the menu bar so it does not read as clickable */
    const BrdTtyCell *bar = tty_screen_at(&a.cur, 0, 0);
    ASSERT_TRUE(bar && bar->fg == a.theme.dim);

    /* Esc hides the panel first; the second Esc leaves the prompt */
    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_TRUE(a.mb.names == NULL);
    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    tty_app_close(&a);
}

UTEST(TtyApp, SaveAsWritesPath)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "Q");
    app_step(&a);
    app_feed(&a, "\x1b[20~");   /* F9 */
    app_feed(&a, "\x1b[B");     /* Down over the grey items → Open */
    app_feed(&a, "\x1b[B");     /* → Open Recent */
    app_feed(&a, "\x1b[B");     /* → Save */
    app_feed(&a, "\x1b[B");     /* → Save As */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);

    char p[300];
    td_path(&td, "out.txt", p, sizeof p);
    app_feed(&a, p);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    save_opts_accept(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    char buf[64];
    ASSERT_TRUE(td_read(&td, "out.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "Q") == 0);
    ASSERT_TRUE(strstr(a.sess.path, "out.txt") != NULL);

    tty_app_close(&a);
}

UTEST(TtyApp, GotoLinePrompt)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "l1\nl2\nl3\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[20~");   /* F9 */
    app_feed(&a, "\x1b[C");     /* Edit */
    app_feed(&a, "\x1b[C");     /* Search */
    app_feed(&a, "\x1b[B");     /* Down → Replace */
    app_feed(&a, "\x1b[B");     /* → Go to Line */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);

    app_feed(&a, "2");
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_EQ(1, a.edit[0].view.caret_row);
    ASSERT_EQ(0, a.edit[0].view.caret_col);

    /* empty input keeps the prompt open (win parity) */
    app_feed(&a, "\x1b[20~");
    app_feed(&a, "\x1b[C");
    app_feed(&a, "\x1b[C");
    app_feed(&a, "\x1b[B");
    app_feed(&a, "\r");
    app_step(&a);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    tty_app_close(&a);
}

UTEST(TtyApp, GotoDropsSelectionAndGoal)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "l1\nl2\nl3\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    /* a sticky column and a whole-document selection before the goto */
    app_feed(&a, "\x1b[C\x1b[C");
    app_step(&a);
    ASSERT_EQ(2, a.edit[0].view.caret_col);
    app_feed(&a, "\x01");       /* Ctrl+A */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.has_selection);

    app_feed(&a, "\x07");       /* Ctrl+G */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    app_feed(&a, "2");
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(1, a.edit[0].view.caret_row);
    ASSERT_EQ(0, a.edit[0].view.caret_col);
    ASSERT_FALSE(a.edit[0].view.has_selection);
    ASSERT_EQ(BRD_SEL_NONE, a.edit[0].view.sel_mode);
    ASSERT_EQ(1, a.edit[0].anchor_row);
    ASSERT_EQ(0, a.edit[0].anchor_col);

    /* the old goal is gone: Down keeps the new column 0 */
    app_feed(&a, "\x1b[B");
    app_step(&a);
    ASSERT_EQ(2, a.edit[0].view.caret_row);
    ASSERT_EQ(0, a.edit[0].view.caret_col);

    tty_app_close(&a);
}

UTEST(TtyApp, MruRoundtrip)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));

    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    char cfg_home[400];
    snprintf(cfg_home, sizeof cfg_home, "%s/fresh", cfg.dir);
    setenv("XDG_CONFIG_HOME", cfg_home, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    ASSERT_EQ((size_t)1, a.mru.count);
    tty_session_commit_mru(&a);

    char buf[512];
    ASSERT_TRUE(td_read(&cfg, "fresh/bred4/mru.ini", buf, sizeof buf));
    ASSERT_TRUE(strstr(buf, "doc.txt") != NULL);

    fake_init(&f);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    b.gutter = false;
    ASSERT_EQ((size_t)1, b.mru.count);
    ASSERT_TRUE(strstr(b.mru.items[0].path, "doc.txt") != NULL);
    tty_app_close(&b);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, ColdConfigHomeCreatesAllInis)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));

    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    char cfg_home[400];
    snprintf(cfg_home, sizeof cfg_home, "%s/fresh", cfg.dir);
    setenv("XDG_CONFIG_HOME", cfg_home, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    tty_session_commit_mru(&a);
    tty_session_commit_paths(&a);
    tty_session_commit_prefs(&a);
    tty_session_commit_settings(&a);

    static const char *const files[] = {
        "fresh/bred4/mru.ini", "fresh/bred4/paths.ini",
        "fresh/bred4/find.ini", "fresh/bred4/settings.ini",
    };
    char buf[512];
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++)
        ASSERT_TRUE(td_read(&cfg, files[i], buf, sizeof buf));

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, OpenRecentMenuOpensFile)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "a.txt", "aaa\n");
    td_write(&td, "b.txt", "bbb\n");
    char pa[300], pb[300];
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "a.txt", pa, sizeof pa)));
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "b.txt", pb, sizeof pb)));
    app_step(&a);
    ASSERT_EQ((size_t)2, a.mru.count);
    ASSERT_TRUE(strstr(a.mru.items[0].path, "b.txt") != NULL);

    app_feed(&a, "\x1b[20~");           /* F9 → File */
    app_feed(&a, "\x1b[B\x1b[B");       /* New → Open → Open Recent */
    app_feed(&a, "\r");                 /* open the submenu */
    app_step(&a);
    ASSERT_TRUE(a.menu.sub_open);

    app_feed(&a, "\x1b[B");             /* the second entry: a.txt */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strstr(a.sess.path, "a.txt") != NULL);
    ASSERT_TRUE(strstr(a.mru.items[0].path, "a.txt") != NULL);  /* bumped */

    tty_app_close(&a);
}

/* The MRU remembers the actual encoding; Open Recent forces it even when
 * auto-detection would pick another one (ASCII .txt here). */
UTEST(TtyApp, MruEncodingOpenRecentForcesStored)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    char path[300];
    td_path(&td, "doc.txt", path, sizeof path);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_session_open_file_enc(&a, path, BRD_ENC_CP866));
    ASSERT_EQ((int)BRD_ENC_CP866, (int)a.sess.encoding);
    ASSERT_EQ((size_t)1, a.mru.count);
    ASSERT_EQ((int)BRD_ENC_CP866, a.mru.items[0].encoding);
    tty_session_commit_mru(&a);
    tty_app_close(&a);

    fake_init(&f);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    b.gutter = false;
    ASSERT_EQ((size_t)1, b.mru.count);
    ASSERT_EQ((int)BRD_ENC_CP866, b.mru.items[0].encoding);

    app_feed(&b, "\x1b[20~");           /* F9 → File */
    app_feed(&b, "\x1b[B\x1b[B");       /* New → Open → Open Recent */
    app_feed(&b, "\r");                 /* open the submenu */
    app_feed(&b, "\r");                 /* the only entry */
    app_step(&b);
    ASSERT_EQ((int)BRD_ENC_CP866, (int)b.sess.encoding);
    ASSERT_EQ((int)BRD_ENC_CP866, b.mru.items[0].encoding);

    tty_app_close(&b);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

/* A plain Open ignores a stored encoding and rewrites the entry with the
 * actual (detected) one. */
UTEST(TtyApp, PlainOpenIgnoresMruEncoding)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    char path[300];
    td_path(&td, "doc.txt", path, sizeof path);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_session_open_file_enc(&a, path, BRD_ENC_CP866));
    tty_session_commit_mru(&a);
    tty_app_close(&a);

    fake_init(&f);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    b.gutter = false;
    ASSERT_TRUE(tty_app_load(&b, path));
    ASSERT_EQ((int)BRD_ENC_UTF8, (int)b.sess.encoding);
    ASSERT_EQ((size_t)1, b.mru.count);
    ASSERT_EQ((int)BRD_ENC_UTF8, b.mru.items[0].encoding);

    tty_app_close(&b);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

/* Reload reuses the session encoding; an explicit Auto reload re-detects
 * and the following plain reload keeps the detected value. */
UTEST(TtyApp, ReloadKeepsSessionEncoding)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");

    char path[300];
    td_path(&td, "doc.txt", path, sizeof path);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_session_open_file_enc(&a, path, BRD_ENC_CP866));
    ASSERT_TRUE(tty_session_reload(&a));
    ASSERT_EQ((int)BRD_ENC_CP866, (int)a.sess.encoding);
    ASSERT_TRUE(tty_session_reload_as(&a, BRD_ENC_AUTO));
    ASSERT_EQ((int)BRD_ENC_UTF8, (int)a.sess.encoding);
    ASSERT_TRUE(tty_session_reload(&a));
    ASSERT_EQ((int)BRD_ENC_UTF8, (int)a.sess.encoding);

    tty_app_close(&a);
}

/* A failed directory fsync after rename: the file is written but the
 * document stays dirty with its recovery container; the next save retries. */
UTEST(TtyApp, SaveNotDurableKeepsDirtyAndRecovery)
{
    FakeOps f;
    fake_init(&f);
    TempDir td, rec;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&rec));
    ASSERT_TRUE(td_write(&td, "doc.txt", "abc\n"));
    const char *old_rec = getenv("BRED4_RECOVERY_DIR");
    char keep_rec[512] = { 0 };
    if (old_rec) snprintf(keep_rec, sizeof keep_rec, "%s", old_rec);
    setenv("BRED4_RECOVERY_DIR", rec.dir, 1);

    char path[300];
    td_path(&td, "doc.txt", path, sizeof path);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, path));
    app_feed(&a, "X");
    app_step(&a);

    tty_file_debug_set_dir_sync_fail(EIO);
    app_feed(&a, "\x13");
    app_step(&a);
    tty_file_debug_set_dir_sync_fail(0);
    ASSERT_TRUE(tty_session_dirty(&a));
    ASSERT_TRUE(strstr(a.msg, "directory sync failed") != NULL);
    char got[64];
    ASSERT_TRUE(td_read(&td, "doc.txt", got, sizeof got));
    ASSERT_EQ(0, strcmp(got, "Xabc\n"));

    f.now = 3000000;
    app_step(&a);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);

    app_feed(&a, "\x13");
    app_step(&a);
    ASSERT_FALSE(tty_session_dirty(&a));
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_FALSE(st.exists);

    tty_app_close(&a);
    if (keep_rec[0]) setenv("BRED4_RECOVERY_DIR", keep_rec, 1);
    else unsetenv("BRED4_RECOVERY_DIR");
}

UTEST(TtyApp, SaveAsNotDurableKeepsNewPath)
{
    FakeOps f;
    fake_init(&f);
    TempDir td, rec;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&rec));
    const char *old_rec = getenv("BRED4_RECOVERY_DIR");
    char keep_rec[512] = { 0 };
    if (old_rec) snprintf(keep_rec, sizeof keep_rec, "%s", old_rec);
    setenv("BRED4_RECOVERY_DIR", rec.dir, 1);

    char target[300];
    td_path(&td, "saved.txt", target, sizeof target);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "Z");
    app_step(&a);
    tty_file_debug_set_dir_sync_fail(EIO);
    tty_minibuf_begin(&a, TTY_MB_SAVE_AS, "");
    app_feed(&a, target);
    app_step(&a);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    save_opts_accept(&a);
    tty_file_debug_set_dir_sync_fail(0);
    ASSERT_TRUE(tty_session_dirty(&a));
    ASSERT_TRUE(a.sess.has_path);
    char target_canon[300];
    ASSERT_TRUE(tty_file_canonical(target, target_canon,
                                   sizeof target_canon));
    ASSERT_EQ(0, strcmp(a.sess.path, target_canon));
    ASSERT_TRUE(strstr(a.msg, "directory sync failed") != NULL);
    char got[64];
    ASSERT_TRUE(td_read(&td, "saved.txt", got, sizeof got));
    ASSERT_EQ(0, strcmp(got, "Z"));

    app_feed(&a, "\x13");
    app_step(&a);
    ASSERT_FALSE(tty_session_dirty(&a));

    tty_app_close(&a);
    if (keep_rec[0]) setenv("BRED4_RECOVERY_DIR", keep_rec, 1);
    else unsetenv("BRED4_RECOVERY_DIR");
}

/* Save records the encoding that serialized the bytes, not the load-time
 * source encoding. */
UTEST(TtyApp, SaveStoresSessionEncoding)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    char path[300];
    td_path(&td, "doc.txt", path, sizeof path);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_session_open_file_enc(&a, path, BRD_ENC_CP866));
    a.sess.encoding = BRD_ENC_CP1251;
    a.sess.bom = false;
    ASSERT_EQ(TTY_SAVE_OK, tty_session_save(&a));
    ASSERT_EQ((size_t)1, a.mru.count);
    ASSERT_EQ((int)BRD_ENC_CP1251, a.mru.items[0].encoding);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

/* A dirty Open Recent must capture the target path before Save As touches
 * and reorders the MRU: the old index pointed at another file after it. */
UTEST(TtyApp, OpenRecentAfterSaveAsKeepsTarget)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "a.txt", "aaa\n");
    td_write(&td, "b.txt", "bbb\n");
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    char pa[300], pb[300], pc[300];
    td_path(&td, "a.txt", pa, sizeof pa);
    td_path(&td, "b.txt", pb, sizeof pb);
    td_path(&td, "c.txt", pc, sizeof pc);

    BrdTtyApp seed;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&seed, &ops));
    seed.gutter = false;
    ASSERT_TRUE(tty_app_load(&seed, pa));
    ASSERT_TRUE(tty_app_load(&seed, pb));
    ASSERT_EQ((size_t)2, seed.mru.count);       /* b, a */
    tty_session_commit_mru(&seed);
    tty_app_close(&seed);

    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops2 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops2));
    a.gutter = false;
    ASSERT_EQ((size_t)2, a.mru.count);
    app_feed(&a, "x");
    app_step(&a);
    ASSERT_TRUE(brd_edit_dirty(a.sess.doc, a.sess.saved_once));

    app_feed(&a, "\x1b[20~");           /* F9 → File */
    app_feed(&a, "\x1b[B\x1b[B");       /* New → Open → Open Recent */
    app_feed(&a, "\r");                 /* submenu */
    app_feed(&a, "\x1b[B");             /* the second entry: a.txt */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);

    app_feed(&a, "y");                  /* save the untitled buffer first */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    app_feed(&a, pc);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    save_opts_accept(&a);
    ASSERT_TRUE(strstr(a.sess.path, "a.txt") != NULL);
    ASSERT_TRUE(strstr(a.sess.path, "b.txt") == NULL);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

/* Open Recent with a stored UTF-16 encoding consumes the matching BOM
 * instead of re-detecting or treating the BOM as data. */
UTEST(TtyApp, OpenRecentKeepsUtf16Bom)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    char path[300];
    td_path(&td, "wide.txt", path, sizeof path);
    const uint8_t wide[] = { 0xFF, 0xFE, 'h', 0, 'i', 0, '\n', 0 };
    ASSERT_TRUE(tty_file_write_direct(path, wide, sizeof wide));

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, path));
    ASSERT_EQ((int)BRD_ENC_UTF16_LE, (int)a.sess.encoding);
    ASSERT_TRUE(a.sess.bom);
    tty_session_commit_mru(&a);
    tty_app_close(&a);

    fake_init(&f);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    b.gutter = false;
    app_feed(&b, "\x1b[20~");
    app_feed(&b, "\x1b[B\x1b[B");
    app_feed(&b, "\r");
    app_feed(&b, "\r");
    app_step(&b);
    ASSERT_EQ((int)BRD_ENC_UTF16_LE, (int)b.sess.encoding);
    ASSERT_TRUE(b.sess.bom);

    tty_app_close(&b);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

/* A commit without the state lock must not write a stale/unlocked MRU. */
UTEST(TtyApp, MruCommitSkipsWithoutLock)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    char dir[300], lock[300], buf[512];
    snprintf(dir, sizeof dir, "%s/bred4", cfg.dir);
    snprintf(lock, sizeof lock, "%s/bred4/state.lock", cfg.dir);
    ASSERT_EQ(0, mkdir(dir, 0700));
    ASSERT_EQ(0, mkdir(lock, 0700));

    char path[300];
    td_path(&td, "doc.txt", path, sizeof path);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, path));
    ASSERT_EQ((size_t)1, a.mru.count);
    tty_session_commit_mru(&a);
    ASSERT_FALSE(td_read(&cfg, "bred4/mru.ini", buf, sizeof buf));

    ASSERT_EQ(0, rmdir(lock));
    tty_session_commit_mru(&a);
    ASSERT_TRUE(td_read(&cfg, "bred4/mru.ini", buf, sizeof buf));
    ASSERT_TRUE(strstr(buf, "doc.txt") != NULL);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

/* File → Reload As picks an explicit encoding, and Auto re-detects. */
UTEST(TtyApp, ReloadAsMenuForcesEncoding)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    ASSERT_EQ((int)BRD_ENC_UTF8, (int)a.sess.encoding);

    app_feed(&a, "\x1b[20~");                    /* F9 → File */
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\x1b[B");    /* New…Reload As */
    app_feed(&a, "\r");                          /* open the submenu */
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B"); /* Auto…CP866 */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ((int)BRD_ENC_CP866, (int)a.sess.encoding);

    app_feed(&a, "\x1b[20~");
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\x1b[B");
    app_feed(&a, "\r");
    app_feed(&a, "\r");                          /* Auto-detect */
    app_step(&a);
    ASSERT_EQ((int)BRD_ENC_UTF8, (int)a.sess.encoding);

    tty_app_close(&a);
}

/* A dirty reload-as keeps the selected encoding across the confirm. */
UTEST(TtyApp, ReloadAsConfirmUsesSelectedEncoding)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_feed(&a, "X");
    app_step(&a);
    ASSERT_TRUE(brd_edit_dirty(a.sess.doc, a.sess.saved_once));

    app_feed(&a, "\x1b[20~");
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\x1b[B");    /* Reload As */
    app_feed(&a, "\r");
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\x1b[B");    /* Auto…CP1251 */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ((int)BRD_ENC_CP1251, a.pending_reload_enc);

    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ((int)BRD_ENC_CP1251, (int)a.sess.encoding);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'a'));

    tty_app_close(&a);
}

UTEST(TtyApp, OpenRecentBriefsLongPaths)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(brd_mru_touch(
        &a.mru,
        "/home/user/projects/bred4/src/components/widgets/"
        "very_long_file_name.c", NULL));

    app_feed(&a, "\x1b[20~");            /* F9 -> File */
    app_feed(&a, "\x1b[B\x1b[B");        /* Open -> Open Recent */
    app_feed(&a, "\x1b[C");              /* open the submenu */
    app_step(&a);
    ASSERT_TRUE(a.menu.sub_open);

    int32_t row = 1;
    int32_t x = 18;                      /* the File panel, submenu after it */
    ASSERT_TRUE(cell_is(&a, row, x + 2, '/'));
    ASSERT_TRUE(cell_is(&a, row, x + 2 + 17, 0x2026u));
    ASSERT_TRUE(cell_is(&a, row, x + 2 + 18, '/'));
    ASSERT_TRUE(row_has(&a, row, "very_long_file_name.c"));

    tty_app_close(&a);
}

UTEST(TtyApp, PathBriefRules)
{
    char out[256];

    tty_render_path_brief("/tmp/a.txt", 40, out, sizeof out);
    ASSERT_STREQ("/tmp/a.txt", out);

    tty_render_path_brief(
        "/home/user/projects/bred4/src/components/widgets/"
        "very_long_file_name.c", 40, out, sizeof out);
    ASSERT_STREQ("/home/user/projec\xE2\x80\xA6/very_long_file_name.c", out);
    ASSERT_EQ(40, tty_render_utf8_cells(out, (uint32_t)strlen(out)));

    tty_render_path_brief(
        "/data/0123456789/leaf_name_that_is_far_too_long_for_the_budget"
        ".tar.gz", 40, out, sizeof out);
    ASSERT_STREQ("/\xE2\x80\xA6/is_far_too_long_for_the_budget.tar.gz", out);

    tty_render_path_brief(
        "aa/bb/xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
        ".c", 40, out, sizeof out);
    ASSERT_TRUE(strncmp(out, "\xE2\x80\xA6", 3) == 0);
    ASSERT_TRUE(strstr(out, ".c") != NULL);
    ASSERT_EQ(40, tty_render_utf8_cells(out, (uint32_t)strlen(out)));

    tty_render_path_brief("/abc/def.txt", 3, out, sizeof out);
    ASSERT_STREQ("txt", out);
    tty_render_path_brief("/日a/file.txt", 12, out, sizeof out);
    ASSERT_STREQ("/…/file.txt", out);
    ASSERT_EQ(11, tty_render_utf8_cells(out, (uint32_t)strlen(out)));
}

UTEST(TtyApp, StatusPathUsesTheBriefRules)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "a.txt", "aaa\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "a.txt", (char[300]){0}, 300)));
    snprintf(a.sess.path, sizeof a.sess.path,
             "/home/user/projects/bred4/src/components/widgets/"
             "very_long_file_name.c");
    a.needs_paint = true;
    app_step(&a);

    int32_t row = a.cur.rows - 1;
    int32_t ell = row_find_cp(&a, row, 0x2026u);
    ASSERT_TRUE(ell > 0);                        /* the head keeps the root */
    ASSERT_TRUE(cell_is(&a, row, 0, '/'));
    ASSERT_TRUE(cell_is(&a, row, ell + 1, '/'));
    ASSERT_TRUE(row_has(&a, row, "very_long_file_name.c"));
    ASSERT_TRUE(row_has(&a, row, "UTF-8"));

    tty_app_close(&a);
}

UTEST(TtyApp, OpenRecentEmptyDisabled)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_EQ((size_t)0, a.mru.count);

    app_feed(&a, "\x1b[20~");
    app_feed(&a, "\x1b[B\x1b[B");
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_TRUE(a.menu.sub_open);

    app_feed(&a, "\r");                 /* "No recent files" is disabled */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_MENU, a.mode);
    ASSERT_TRUE(a.menu.sub_open);

    tty_app_close(&a);
}

UTEST(TtyApp, OpenRecentDirtyConfirm)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "a.txt", "aaa\n");
    td_write(&td, "b.txt", "bbb\n");
    char pa[300], pb[300];
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "a.txt", pa, sizeof pa)));
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "b.txt", pb, sizeof pb)));
    app_step(&a);
    app_feed(&a, "X");                  /* dirty */
    app_step(&a);

    app_feed(&a, "\x1b[20~");
    app_feed(&a, "\x1b[B\x1b[B");
    app_feed(&a, "\r");
    app_feed(&a, "\x1b[B");             /* a.txt */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);

    app_feed(&a, "n");                  /* discard and open */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strstr(a.sess.path, "a.txt") != NULL);

    tty_app_close(&a);
}

UTEST(TtyApp, FindBasicAndF3)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "foo bar foo\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x06");       /* Ctrl+F */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    mb_drop_prefill(&a);        /* the word under the caret is offered */

    app_feed(&a, "foo");
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(a.edit[0].view.has_selection);
    ASSERT_EQ(0, a.edit[0].view.sel_row0);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);
    ASSERT_EQ(3, a.edit[0].view.sel_col1);
    char row[128];
    for (int i = 0; i < 120; i++) {
        const BrdTtyCell *c = tty_screen_at(&a.cur, TTY_ROWS - 1, i);
        row[i] = c && c->cp >= 0x20 && c->cp < 0x7F ? (char)c->cp : '.';
    }
    row[120] = 0;
    ASSERT_TRUE(strstr(row, "of 2") != NULL);

    app_feed(&a, "\x1b[13~");   /* F3 */
    app_step(&a);
    ASSERT_EQ(8, a.edit[0].view.sel_col0);   /* second match [8,11) */
    ASSERT_EQ(11, a.edit[0].view.caret_col);

    app_feed(&a, "\x1b");       /* Esc clears the selection first */
    app_step(&a);
    ASSERT_FALSE(a.edit[0].view.has_selection);

    tty_app_close(&a);
}

UTEST(TtyApp, FindWrapsBothWays)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "foo bar foo\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x06");       /* Ctrl+F */
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "foo\r");      /* foo Enter → first match */
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);

    app_feed(&a, "\x1b[13~");   /* F3 → second match, caret at 11 */
    app_step(&a);
    ASSERT_EQ(8, a.edit[0].view.sel_col0);

    app_feed(&a, "\x1b[13;2~"); /* Shift+F3: base = match start → first */
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);

    tty_app_close(&a);
}

UTEST(TtyApp, FindHistoryAndFlags)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "foo bar\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x06");        /* run one query to fill the history */
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "bar\r");
    app_step(&a);

    app_feed(&a, "\x06");        /* Ctrl+F */
    app_step(&a);
    mb_drop_prefill(&a);
    ASSERT_EQ(0u, (size_t)a.mb.len);

    app_feed(&a, "\x1b[A");      /* Up: history → "bar" */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "bar") == 0);

    app_feed(&a, "\x1b" "c");    /* Alt+C: match case on, input survives */
    app_step(&a);
    ASSERT_TRUE(a.prefs.flags & BRD_FIND_MATCH_CASE);
    ASSERT_TRUE(strcmp(a.mb.buf, "bar") == 0);

    app_feed(&a, "\x1b[B");      /* Down: back to the fresh input */
    app_step(&a);
    ASSERT_EQ(0u, (size_t)a.mb.len);

    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    tty_app_close(&a);
}

UTEST(TtyApp, FindNextWithoutPattern)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "abc");
    app_step(&a);
    app_feed(&a, "\x1b[13~");   /* F3 with no query yet: opens the prompt */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ(TTY_MB_FIND, a.mb.kind);

    tty_app_close(&a);
}

UTEST(TtyApp, FindPromptPasteDropsLineBreaks)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "abc");
    app_step(&a);
    app_feed(&a, "\x1b[13~");   /* F3: opens the find prompt */
    app_step(&a);
    ASSERT_EQ(TTY_MB_FIND, a.mb.kind);
    a.mb.len = 0;
    a.mb.cur = 0;
    a.mb.buf[0] = 0;

    /* The minibuffer is single-line: a pasted line break is dropped, a tab
     * survives (it is searchable text). */
    tty_minibuf_paste(&a, (const uint8_t *)"a\nb\tc\r", 6);
    ASSERT_EQ(4u, a.mb.len);
    ASSERT_TRUE(memcmp(a.mb.buf, "ab\tc", 4) == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, FindPrefillSelectionAndWord)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "alpha beta\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x06");        /* Ctrl+F: the word under the caret */
    app_step(&a);
    ASSERT_EQ(5u, (size_t)a.mb.len);
    ASSERT_TRUE(strcmp(a.mb.buf, "alpha") == 0);

    app_feed(&a, "\x1b");        /* Esc */
    app_step(&a);
    app_feed(&a, "\x1b[H");      /* Home, six right to "beta" */
    app_feed(&a, "\x1b[C\x1b[C\x1b[C\x1b[C\x1b[C\x1b[C");
    app_step(&a);
    app_feed(&a, "\x1b[1;2C\x1b[1;2C\x1b[1;2C\x1b[1;2C");  /* select beta */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.has_selection);
    ASSERT_EQ(6, a.edit[0].view.sel_col0);
    ASSERT_EQ(10, a.edit[0].view.sel_col1);

    app_feed(&a, "\x06");        /* the selection wins over the word */
    app_step(&a);
    ASSERT_EQ(4u, (size_t)a.mb.len);
    ASSERT_TRUE(strcmp(a.mb.buf, "beta") == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, FindShiftEnterPrevious)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "one two one\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x06");
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "one\r");
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);

    app_feed(&a, "\x1b[13~");    /* F3 → the second match */
    app_step(&a);
    ASSERT_EQ(8, a.edit[0].view.sel_col0);
    ASSERT_EQ(11, a.edit[0].view.caret_col);

    app_feed(&a, "\x06");        /* the selection prefills the field */
    app_step(&a);
    ASSERT_EQ(3u, (size_t)a.mb.len);
    app_feed(&a, "\x1b[13;2u");  /* Shift+Enter → previous match */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);
    ASSERT_EQ(3, a.edit[0].view.caret_col);

    tty_app_close(&a);
}

UTEST(TtyApp, FindAltOTogglesWrap)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "abc");
    app_step(&a);
    app_feed(&a, "\x06");
    app_step(&a);
    ASSERT_TRUE(a.prefs.flags & BRD_FIND_PREF_WRAP);   /* default on */
    app_feed(&a, "\x1b" "o");
    app_step(&a);
    ASSERT_FALSE(a.prefs.flags & BRD_FIND_PREF_WRAP);
    app_feed(&a, "\x1b" "o");
    app_step(&a);
    ASSERT_TRUE(a.prefs.flags & BRD_FIND_PREF_WRAP);

    tty_app_close(&a);
}

UTEST(TtyApp, LiveFindHighlights)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "foo bar foo\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x06");
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "foo");
    app_step(&a);
    ASSERT_FALSE(cell_flags(&a, 1, 0, BRD_TTY_CF_UNDERLINE));  /* debounce */

    f.now += 100000;
    app_step(&a);
    ASSERT_TRUE(cell_flags(&a, 1, 0, BRD_TTY_CF_UNDERLINE));
    ASSERT_TRUE(cell_flags(&a, 1, 0, BRD_TTY_CF_BOLD));    /* the current */
    ASSERT_FALSE(cell_flags(&a, 1, 4, BRD_TTY_CF_UNDERLINE)); /* space */
    ASSERT_TRUE(cell_flags(&a, 1, 8, BRD_TTY_CF_UNDERLINE));
    ASSERT_FALSE(cell_flags(&a, 1, 8, BRD_TTY_CF_BOLD));

    app_feed(&a, "\x1b");   /* Esc closes the prompt and clears */
    app_step(&a);
    ASSERT_FALSE(cell_flags(&a, 1, 0, BRD_TTY_CF_UNDERLINE));
    ASSERT_FALSE(cell_flags(&a, 1, 0, BRD_TTY_CF_BOLD));

    tty_app_close(&a);
}

UTEST(TtyApp, LiveFindCurrentMatch)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "foo bar foo\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_feed(&a, "\x1b[C\x1b[C\x1b[C\x1b[C");   /* caret to col 4 */
    app_step(&a);

    app_feed(&a, "\x06");
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "foo");
    app_step(&a);
    f.now += 100000;
    app_step(&a);

    ASSERT_FALSE(cell_flags(&a, 1, 0, BRD_TTY_CF_BOLD));
    ASSERT_TRUE(cell_flags(&a, 1, 8, BRD_TTY_CF_BOLD));

    tty_app_close(&a);
}

UTEST(TtyApp, LiveFindFollowsFlags)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "foo bar foo\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x06");
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "FOO");        /* caseless: matches */
    app_step(&a);
    f.now += 100000;
    app_step(&a);
    ASSERT_TRUE(cell_flags(&a, 1, 0, BRD_TTY_CF_UNDERLINE));

    app_feed(&a, "\x1b" "c");   /* Alt+C: match case on → no matches */
    app_step(&a);
    f.now += 100000;
    app_step(&a);
    ASSERT_FALSE(cell_flags(&a, 1, 0, BRD_TTY_CF_UNDERLINE));

    tty_app_close(&a);
}

UTEST(TtyApp, LiveFindPrefDisabled)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "foo bar foo\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    a.prefs.flags &= ~BRD_FIND_PREF_LIVE;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x06");
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "foo");
    app_step(&a);
    f.now += 100000;
    app_step(&a);
    ASSERT_FALSE(cell_flags(&a, 1, 0, BRD_TTY_CF_UNDERLINE));

    tty_app_close(&a);
}

UTEST(TtyApp, ClipboardAliasesAndGoto)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[H\x1b[1;2C\x1b[1;2C");   /* select "ab" */
    app_step(&a);
    ASSERT_EQ(2, a.edit[0].view.sel_col1);

    app_feed(&a, "\x1b[2;5~");   /* Ctrl+Insert → copy */
    app_step(&a);
    ASSERT_TRUE(a.clip.has);
    ASSERT_EQ(2u, a.clip.len);
    ASSERT_TRUE(memcmp(a.clip.bytes, "ab", 2) == 0);

    app_feed(&a, "\x1b[3;2~");   /* Shift+Delete → cut */
    app_step(&a);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(1u, (size_t)lb.len);
    ASSERT_TRUE(memcmp(lb.ptr, "c", 1) == 0);
    ASSERT_TRUE(a.clip.has);
    ASSERT_EQ(2u, a.clip.len);

    app_feed(&a, "\x07");        /* Ctrl+G → Go to line */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ(TTY_MB_GOTO, a.mb.kind);

    tty_app_close(&a);
}

UTEST(TtyApp, F6EnablesSplitAndFocuses)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[17~");    /* F6 with the split off enables it */
    app_step(&a);
    ASSERT_TRUE(a.split);
    ASSERT_EQ(1, a.pane);

    app_feed(&a, "\x1b[17~");    /* then it moves the focus */
    app_step(&a);
    ASSERT_EQ(0, a.pane);

    tty_app_close(&a);
}

UTEST(TtyApp, FocusToggleUsesPaneFocusSeam)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "one two one\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[17~");    /* split: pane 1 gets focus */
    app_step(&a);
    ASSERT_TRUE(a.split);
    ASSERT_EQ(1, a.pane);
    ASSERT_FALSE(a.edit[0].focused);
    ASSERT_TRUE(a.edit[1].focused);

    app_feed(&a, "\x01");        /* select all in pane 1 */
    app_feed(&a, "\x06");        /* Find */
    app_feed(&a, "one");
    app_feed(&a, "\x1bs");       /* Find in Selection on */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_TRUE(a.find_range.active);

    app_feed(&a, "\x1b[17~");    /* move focus back to pane 0 */
    app_step(&a);
    ASSERT_EQ(0, a.pane);
    ASSERT_FALSE(a.find_range.active);
    ASSERT_TRUE(a.edit[0].focused);
    ASSERT_FALSE(a.edit[1].focused);
    tty_app_close(&a);
}

UTEST(TtyApp, SettingsSurviveFileOpen)
{
    FakeOps f;
    fake_init(&f);
    TempDir cfg, td;
    ASSERT_TRUE(td_make(&cfg));
    ASSERT_TRUE(td_make(&td));
    char sub[300];
    td_path(&cfg, "bred4", sub, sizeof sub);
    ASSERT_TRUE(tty_file_make_dir(sub));
    td_write(&cfg, "bred4/settings.ini",
             "version=1\n[tty]\ninvisibles=on\nwrap=on\n");
    td_write(&td, "doc.txt", "abc\n");

    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.show_invisibles);
    ASSERT_TRUE(a.edit[1].view.show_invisibles);
    ASSERT_TRUE(a.edit[0].view.wrap);
    ASSERT_TRUE(a.edit[1].view.wrap);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, SettingsDialogTogglesAndPersists)
{
    FakeOps f;
    fake_init(&f);
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    char sub[300];
    td_path(&cfg, "bred4", sub, sizeof sub);
    ASSERT_TRUE(tty_file_make_dir(sub));
    td_write(&cfg, "bred4/settings.ini",
             "version=1\n[settings]\ntheme=dark\n");

    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_TRUE(a.gutter);

    app_feed(&a, "\x1b\r");          /* Alt+Enter → Settings */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SETTINGS, a.mode);

    app_feed(&a, "\r");              /* Word Wrap on (both panes) */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.wrap);
    ASSERT_TRUE(a.edit[1].view.wrap);

    app_feed(&a, "\x1b[B\r");        /* Invisibles on */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.show_invisibles);

    app_feed(&a, "\x1b[B\r");        /* Line Numbers off */
    app_step(&a);
    ASSERT_FALSE(a.gutter);

    out_reset(&a);
    app_feed(&a, "\x1b[B\r");        /* Color 256 */
    app_step(&a);
    ASSERT_TRUE(a.color256);
    ASSERT_TRUE(out_has(&a, "\x1b[2J"));   /* palette: full repaint */

    app_feed(&a, "\x1b[B\r");        /* Ambiwidth narrow (persisted) */
    app_step(&a);
    ASSERT_TRUE(a.settings_ambi_narrow);

    app_feed(&a, "\x1b");            /* close + commit */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    char buf[512];
    ASSERT_TRUE(td_read(&cfg, "bred4/settings.ini", buf, sizeof buf));
    ASSERT_TRUE(strstr(buf, "version=1") != NULL);
    ASSERT_TRUE(strstr(buf, "[settings]") != NULL);
    ASSERT_TRUE(strstr(buf, "theme=dark") != NULL);
    ASSERT_TRUE(strstr(buf, "[tty]") != NULL);
    ASSERT_TRUE(strstr(buf, "wrap=on") != NULL);
    ASSERT_TRUE(strstr(buf, "invisibles=on") != NULL);
    ASSERT_TRUE(strstr(buf, "gutter=off") != NULL);
    ASSERT_TRUE(strstr(buf, "color=256") != NULL);
    ASSERT_TRUE(strstr(buf, "ambiwidth=narrow") != NULL);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, SettingsClickToggles)
{
    FakeOps f;
    fake_init(&f);
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "\x1b\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SETTINGS, a.mode);

    /* the panel is 40 wide at x=20, y=2: Color is the row y+4 */
    app_feed(&a, "\x1b[<0;25;7M");
    app_step(&a);
    ASSERT_TRUE(a.color256);

    app_feed(&a, "\x1b[<0;25;20M");  /* a click outside closes + commits */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, SettingsMenuEntry)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "\x1b[20~");                    /* F9 → File */
    app_feed(&a, "\x1b[C\x1b[C\x1b[C\x1b[C");    /* → Tools */
    app_feed(&a, "\r");                          /* Settings */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SETTINGS, a.mode);

    tty_app_close(&a);   /* no Esc: the commit is not exercised here */
}

UTEST(TtyApp, SettingsCommitKeepsUnreadableFile)
{
    FakeOps f;
    fake_init(&f);
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    char sub[300];
    td_path(&cfg, "bred4", sub, sizeof sub);
    ASSERT_TRUE(tty_file_make_dir(sub));
    td_write(&cfg, "bred4/settings.ini", "version=1\n[keep]\nx=1\n");
    char path[320];
    td_path(&cfg, "bred4/settings.ini", path, sizeof path);
    ASSERT_EQ(0, chmod(path, 0000));   /* readable name, unreadable bytes */

    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    app_feed(&a, "\x1b\r");     /* Settings */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SETTINGS, a.mode);
    app_feed(&a, "\x1b");       /* close → commit */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strstr(a.msg, "settings:") != NULL);
    tty_app_close(&a);

    /* the unreadable file was not overwritten with an empty [tty] block */
    ASSERT_EQ(0, chmod(path, 0600));
    char buf[128];
    ASSERT_TRUE(td_read(&cfg, "bred4/settings.ini", buf, sizeof buf));
    ASSERT_TRUE(strstr(buf, "[keep]") != NULL);

    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, SaveConflictOverwrite)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    app_feed(&a, "X");
    app_step(&a);

    /* another writer replaced the file behind the editor */
    ASSERT_TRUE(td_write(&td, "doc.txt", "external\n"));
    app_feed(&a, "\x13");       /* Ctrl+S */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ((int)TTY_CONFIRM_OVERWRITE, (int)a.confirm_goal);
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1, "File changed on disk"));

    app_feed(&a, "y");          /* keep the editor copy */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    char out[64];
    ASSERT_TRUE(td_read(&td, "doc.txt", out, sizeof out));
    ASSERT_TRUE(strcmp(out, "Xabc\n") == 0);

    /* the save refreshed the baseline: the next Ctrl+S is silent */
    app_feed(&a, "\x13");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    tty_app_close(&a);
}

UTEST(TtyApp, SaveConflictReload)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    app_feed(&a, "X");
    app_step(&a);
    ASSERT_EQ(1, a.edit[0].view.caret_col);

    ASSERT_TRUE(td_write(&td, "doc.txt", "external\n"));
    app_feed(&a, "\x13");
    app_step(&a);
    ASSERT_EQ((int)TTY_CONFIRM_OVERWRITE, (int)a.confirm_goal);
    app_feed(&a, "n");          /* keep the disk copy */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strstr(a.msg, "reloaded") != NULL);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'e'));
    ASSERT_FALSE(brd_edit_dirty(a.sess.doc, a.sess.saved_once));
    ASSERT_EQ(1, a.edit[0].view.caret_col);   /* the view survived */

    tty_app_close(&a);
}

UTEST(TtyApp, ReloadKeepsDisplayFlags)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    setenv("BRED4_RECOVERY_DIR", td.dir, 1);
    td_write(&td, "doc.txt", "abc\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    a.edit[0].view.show_invisibles = true;
    ASSERT_TRUE(brd_edit_set_wrap(&a.edit[0], true, &a.vp[0]));

    ASSERT_TRUE(td_write(&td, "doc.txt", "external\n"));
    app_feed(&a, "\x1b[20~");   /* F9 → File */
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\r");   /* Reload */
    app_step(&a);
    ASSERT_TRUE(strstr(a.msg, "reloaded") != NULL);
    ASSERT_TRUE(a.edit[0].view.show_invisibles);
    ASSERT_TRUE(a.edit[0].view.wrap);

    tty_app_close(&a);
}

UTEST(TtyApp, ReloadMenuAndDirtyConfirm)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    setenv("BRED4_RECOVERY_DIR", td.dir, 1);
    td_write(&td, "doc.txt", "abc\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    app_feed(&a, "X");
    app_step(&a);

    app_feed(&a, "\x1b[20~");   /* F9 → File */
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\r");   /* Reload */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ((int)TTY_CONFIRM_RELOAD, (int)a.confirm_goal);
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1, "Discard changes and reload?"));
    app_feed(&a, "n");          /* keep the local edits */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'X'));

    app_feed(&a, "\x1b[20~");
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\r");   /* Reload */
    app_step(&a);
    app_feed(&a, "y");          /* discard them */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'a'));
    ASSERT_FALSE(brd_edit_dirty(a.sess.doc, a.sess.saved_once));

    /* a clean document reloads without asking */
    app_feed(&a, "\x1b[20~");
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\r");   /* Reload */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strstr(a.msg, "reloaded") != NULL);

    tty_app_close(&a);
}

UTEST(TtyApp, OpenCanonicalizesThePath)
{
    FakeOps f;
    fake_init(&f);
    TempDir td, cfg;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&cfg));
    char real[300], link[300];
    td_path(&td, "real.txt", real, sizeof real);
    td_path(&td, "link.txt", link, sizeof link);
    td_write(&td, "real.txt", "abc\n");
    ASSERT_EQ(0, symlink(real, link));

    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, link));
    char *want = realpath(real, NULL);   /* macOS: /var → /private/var */
    ASSERT_TRUE(want != NULL);
    ASSERT_TRUE(strcmp(a.sess.path, want) == 0);
    ASSERT_EQ(1u, (size_t)a.mru.count);
    ASSERT_TRUE(strcmp(a.mru.items[0].path, want) == 0);
    free(want);
    tty_app_close(&a);

    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, WheelScrollsThePaneUnderThePointer)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char big[128];
    big[0] = 0;
    for (int i = 0; i < 30; i++)
        snprintf(big + strlen(big), sizeof big - strlen(big), "l\n");
    td_write(&td, "doc.txt", big);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_feed(&a, "\x1b[17~");    /* F6: split, pane 1 focused */
    app_step(&a);
    ASSERT_TRUE(a.split);
    ASSERT_EQ(1, a.pane);

    char seq[32];
    app_feed(&a, "\x1b[<65;3;1M");   /* menubar */
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.v_scroll);
    ASSERT_EQ(0, a.edit[1].view.v_scroll);
    snprintf(seq, sizeof seq, "\x1b[<65;3;%dM", a.cur.rows);
    app_feed(&a, seq);              /* statusline */
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.v_scroll);
    ASSERT_EQ(0, a.edit[1].view.v_scroll);
    int32_t sep = TTY_MENU_BAR_ROWS + a.vp[0].rows + 1;
    snprintf(seq, sizeof seq, "\x1b[<65;3;%dM", sep);
    app_feed(&a, seq);              /* split separator */
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.v_scroll);
    ASSERT_EQ(0, a.edit[1].view.v_scroll);

    app_feed(&a, "\x1b[<65;3;3M");   /* wheel down over pane 0 */
    app_step(&a);
    ASSERT_EQ(1, a.pane);            /* focus did not move */
    ASSERT_EQ(3, a.edit[0].view.v_scroll);
    ASSERT_EQ(0, a.edit[1].view.v_scroll);

    int32_t row = TTY_MENU_BAR_ROWS + a.vp[0].rows + 2;   /* pane 1 */
    snprintf(seq, sizeof seq, "\x1b[<65;3;%dM", row);
    app_feed(&a, seq);
    app_step(&a);
    ASSERT_EQ(1, a.pane);
    ASSERT_EQ(3, a.edit[0].view.v_scroll);
    ASSERT_EQ(3, a.edit[1].view.v_scroll);

    tty_app_close(&a);
}

UTEST(TtyApp, CompletionAppendsDirectorySlash)
{
    FakeOps f;
    fake_init(&f);
    TempDir td, cfg;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&cfg));
    char sub[300];
    td_path(&td, "onlydir", sub, sizeof sub);
    ASSERT_TRUE(tty_file_make_dir(sub));

    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "\x0f");       /* Ctrl+O */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);

    char typed[320];
    snprintf(typed, sizeof typed, "%s/o", td.dir);
    app_feed(&a, typed);
    app_feed(&a, "\t");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    size_t n = strlen(a.mb.buf);
    ASSERT_TRUE(n > 0 && a.mb.buf[n - 1] == '/');
    tty_app_close(&a);

    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, CompletionListsCwdAndTilde)
{
    TempDir td, home, cfg;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&home));
    ASSERT_TRUE(td_make(&cfg));
    ASSERT_TRUE(td_write(&td, "foo.txt", "x"));
    ASSERT_TRUE(td_write(&home, "home.txt", "y"));

    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep_cfg[512] = { 0 };
    if (ox) snprintf(keep_cfg, sizeof keep_cfg, "%s", ox);
    const char *oh = getenv("HOME");
    char keep_home[512] = { 0 };
    if (oh) snprintf(keep_home, sizeof keep_home, "%s", oh);
    char cwd[1024];
    bool have_cwd = getcwd(cwd, sizeof cwd) != NULL;

    setenv("XDG_CONFIG_HOME", cfg.dir, 1);
    setenv("HOME", home.dir, 1);
    ASSERT_EQ(0, chdir(td.dir));

    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "\x0f");            /* Ctrl+O */
    app_feed(&a, "fo");
    app_feed(&a, "\t");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ(0, strcmp(a.mb.buf, "foo.txt"));
    tty_app_close(&a);

    fake_init(&f);
    ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "\x0f");
    app_feed(&a, "~");
    app_feed(&a, "\t");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ(0, strcmp(a.mb.buf, "~/home.txt"));
    tty_app_close(&a);

    if (have_cwd) ASSERT_EQ(0, chdir(cwd));
    if (oh) setenv("HOME", keep_home, 1);
    else unsetenv("HOME");
    if (ox) setenv("XDG_CONFIG_HOME", keep_cfg, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, SaveAsReattachesLanguage)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "{}");
    app_step(&a);
    ASSERT_EQ(BRD_LANG_NONE, a.sess.lang);

    tty_keys_exec_action(&a, TTY_ACT_SAVE_AS, 0, false);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    char path[300];
    snprintf(path, sizeof path, "%s/out.json", td.dir);
    app_feed(&a, path);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    save_opts_accept(&a);
    ASSERT_TRUE(a.sess.has_path);
    ASSERT_EQ(BRD_LANG_JSON, a.sess.lang);   /* the new extension wins */
    ASSERT_TRUE(strstr(a.sess.path, "out.json") != NULL);

    /* a failed Save As leaves the old path in place */
    char old[sizeof a.sess.path];
    snprintf(old, sizeof old, "%s", a.sess.path);
    tty_keys_exec_action(&a, TTY_ACT_SAVE_AS, 0, false);
    app_feed(&a, "/nonexistent-bred4/x.json");
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    save_opts_accept(&a);
    ASSERT_TRUE(a.sess.has_path);
    ASSERT_TRUE(strcmp(a.sess.path, old) == 0);
    ASSERT_TRUE(strstr(a.msg, "Cannot save file") != NULL);

    tty_app_close(&a);
}

UTEST(TtyApp, StatusRendersUtf8Path)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    snprintf(a.sess.path, sizeof a.sess.path,
             "/tmp/\xD1\x84\xD0\xB0\xD0\xB9\xD0\xBB.txt");
    a.sess.has_path = true;
    a.needs_paint = true;
    app_step(&a);

    bool found = false;
    int32_t row = a.cur.rows - 1;
    for (int32_t c = 0; c < a.cur.cols; c++) {
        const BrdTtyCell *cell = tty_screen_at(&a.cur, row, c);
        if (cell && cell->cp == 0x0444) found = true;   /* Cyrillic EF */
    }
    ASSERT_TRUE(found);

    tty_app_close(&a);
}

UTEST(TtyApp, MinibufferScrollsLongInput)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "\x0f");       /* Ctrl+O */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    char longin[128];
    for (int i = 0; i < 10; i++)
        memcpy(longin + i * 10, "abcdefghij", 10);
    longin[100] = 0;
    app_feed(&a, longin);
    app_step(&a);

    /* the caret sits on the right edge and the tail stays visible */
    ASSERT_EQ(TTY_COLS - 1, a.caret_col);
    int32_t row = a.cur.rows - 1;
    ASSERT_TRUE(cell_is(&a, row, TTY_COLS - 2, 'j'));
    /* "Open: " occupies 6 cells; the field is shifted by 27 cells */
    ASSERT_TRUE(cell_is(&a, row, 6, 'h'));

    tty_app_close(&a);
}

/* A click inside a scrolled minibuffer maps through the left truncation:
 * screen cell 6 shows buffer byte 27, the label stays byte 0. */
UTEST(TtyApp, MinibufferClickAccountsForScroll)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "\x0f");       /* Ctrl+O */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    char longin[128];
    for (int i = 0; i < 10; i++)
        memcpy(longin + i * 10, "abcdefghij", 10);
    longin[100] = 0;
    app_feed(&a, longin);
    app_step(&a);

    int32_t row = a.cur.rows - 1;
    tty_minibuf_click(&a, row, 6);
    ASSERT_EQ(27u, a.mb.cur);
    /* the click moved the caret; put it back at the end and repaint so the
     * next click sees the same scrolled field */
    a.mb.cur = 100;
    a.needs_paint = true;
    app_step(&a);
    tty_minibuf_click(&a, row, TTY_COLS - 1);
    ASSERT_EQ(100u, a.mb.cur);
    tty_minibuf_click(&a, row, 0);
    ASSERT_EQ(0u, a.mb.cur);

    tty_app_close(&a);
}

UTEST(TtyApp, IdleTimeoutAdapts)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    for (int i = 0; i < 200 && tty_scan_pending(&a); i++)
        app_step(&a);
    ASSERT_FALSE(tty_scan_pending(&a));
    app_step(&a);
    ASSERT_EQ(120, f.last_wait_ms);   /* nothing in flight: slow poll */

    app_feed(&a, "\x1b");             /* a held ESC needs the fast poll */
    app_step(&a);
    ASSERT_EQ(16, f.last_wait_ms);

    tty_app_close(&a);
}

UTEST(TtyApp, ReplaceOneByOne)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "foo bar foo\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x12");        /* Ctrl+R */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_TRUE(cell_is(&a, TTY_ROWS - 1, 0, 'R'));   /* "Replace: " */
    mb_drop_prefill(&a);

    app_feed(&a, "foo");
    app_feed(&a, "\r");          /* the first match selected, phase 2 */
    app_step(&a);
    ASSERT_TRUE(a.mb.phase2);
    ASSERT_TRUE(a.edit[0].view.has_selection);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);

    app_feed(&a, "qux");
    app_feed(&a, "\r");          /* replace + jump to the second match */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.has_selection);
    ASSERT_EQ(8, a.edit[0].view.sel_col0);
    ASSERT_EQ(11, a.edit[0].view.caret_col);

    app_feed(&a, "\r");          /* replace it again: no more matches */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(11u, (size_t)lb.len);
    ASSERT_TRUE(memcmp(lb.ptr, "qux bar qux", 11) == 0);

    app_feed(&a, "\x1a");        /* one undo restores only the last span */
    app_step(&a);
    lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_TRUE(memcmp(lb.ptr, "qux bar foo", 11) == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, ReplaceAllAltA)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "foo foo\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x12");
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "foo");
    app_feed(&a, "\r");
    app_step(&a);
    app_feed(&a, "x");
    app_feed(&a, "\x1b" "a");    /* Alt+A: replace all in one op */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(3u, (size_t)lb.len);
    ASSERT_TRUE(memcmp(lb.ptr, "x x", 3) == 0);
    ASSERT_TRUE(strstr(a.msg, "replaced 2") != NULL);

    app_feed(&a, "\x1a");        /* one undo restores both spans */
    app_step(&a);
    lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(7u, (size_t)lb.len);
    ASSERT_TRUE(memcmp(lb.ptr, "foo foo", 7) == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, FindPatternNewlineAndReplacement)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "a\nb\nc\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x06");        /* Ctrl+F */
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "a\\nb");       /* the panel's "\n" convention */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.sel_row0);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);
    ASSERT_EQ(1, a.edit[0].view.caret_row);
    ASSERT_EQ(1, a.edit[0].view.caret_col);
    ASSERT_TRUE(strstr(a.find_info, "match 1 of 1") != NULL);

    app_feed(&a, "\x12");        /* Ctrl+R */
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "a");
    app_feed(&a, "\r");
    app_step(&a);
    app_feed(&a, "x\\ny");       /* the replacement breaks the line */
    app_feed(&a, "\x1b" "a");     /* Alt+A */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    BrdLineBytes l0 = brd_doc_line_bytes(a.sess.doc, 0);
    BrdLineBytes l1 = brd_doc_line_bytes(a.sess.doc, 1);
    BrdLineBytes l2 = brd_doc_line_bytes(a.sess.doc, 2);
    BrdLineBytes l3 = brd_doc_line_bytes(a.sess.doc, 3);
    ASSERT_EQ(1u, (size_t)l0.len);
    ASSERT_EQ(1u, (size_t)l1.len);
    ASSERT_EQ(1u, (size_t)l2.len);
    ASSERT_EQ(1u, (size_t)l3.len);
    ASSERT_EQ('x', l0.ptr[0]);
    ASSERT_EQ('y', l1.ptr[0]);
    ASSERT_EQ('b', l2.ptr[0]);
    ASSERT_EQ('c', l3.ptr[0]);

    tty_app_close(&a);
}

UTEST(TtyApp, FindInSelectionScopesAndToggles)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "one two one\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[<0;1;2M");    /* select "one two" */
    app_feed(&a, "\x1b[<32;8;2M");
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);
    ASSERT_EQ(7, a.edit[0].view.sel_col1);

    app_feed(&a, "\x06");        /* Ctrl+F, prefilled from the selection */
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "one");
    app_feed(&a, "\x1bs");       /* Alt+S: Find in Selection on */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_TRUE(a.find_range.active);
    ASSERT_TRUE(strstr(a.find_info, "match 1 of 1") != NULL);

    app_feed(&a, "\x06");        /* prefill is the selected match */
    app_step(&a);
    app_feed(&a, "\x1bs");       /* Alt+S: off */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_FALSE(a.find_range.active);
    ASSERT_TRUE(strstr(a.find_info, "match 2 of 2") != NULL);
    ASSERT_EQ(8, a.edit[0].view.sel_col0);

    tty_app_close(&a);
}

UTEST(TtyApp, FindRangeInvalidatedByEdit)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "one two one\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[<0;1;2M");
    app_feed(&a, "\x1b[<32;8;2M");
    app_step(&a);
    app_feed(&a, "\x06");
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "one");
    app_feed(&a, "\x1bs");
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_TRUE(a.find_range.active);

    app_feed(&a, "X");          /* an edit invalidates the snapshot */
    app_step(&a);
    app_feed(&a, "\x1b[13~");   /* F3 now searches the whole document */
    app_step(&a);
    ASSERT_FALSE(a.find_range.active);
    ASSERT_EQ(6, a.edit[0].view.sel_col0);
    ASSERT_TRUE(strstr(a.find_info, "match 1 of 1") != NULL);

    tty_app_close(&a);
}

UTEST(TtyApp, LiveFindRebuildsOnRangeToggle)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "one two one\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[<0;1;2M");
    app_feed(&a, "\x1b[<32;4;2M");   /* select the first "one" */
    app_step(&a);
    app_feed(&a, "\x06");            /* Find */
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "one");
    app_step(&a);
    f.now += 100000;
    app_step(&a);
    ASSERT_EQ(2, a.find_hl_count);

    app_feed(&a, "\x1bs");           /* Find in Selection on */
    app_step(&a);
    ASSERT_TRUE(a.find_range.active);
    f.now += 100000;
    app_step(&a);
    ASSERT_EQ(1, a.find_hl_count);

    app_feed(&a, "\x1bs");           /* off: whole document again */
    app_step(&a);
    ASSERT_FALSE(a.find_range.active);
    f.now += 100000;
    app_step(&a);
    ASSERT_EQ(2, a.find_hl_count);
    tty_app_close(&a);
}

UTEST(TtyApp, LiveFindClearsHighlightOnInvalidEscape)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "one two one\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x06");
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "one");
    app_step(&a);
    f.now += 100000;
    app_step(&a);
    ASSERT_EQ(2, a.find_hl_count);
    ASSERT_TRUE(cell_flags(&a, 1, 0, BRD_TTY_CF_UNDERLINE));

    a.mb.buf[0] = '\r';              /* unescape_ui rejects a raw CR */
    a.needs_paint = false;
    app_step(&a);                    /* new signature arms the debounce */
    f.now += 100000;
    app_step(&a);                    /* invalid escape clears the cache */
    ASSERT_TRUE(a.find_hl == NULL);
    ASSERT_EQ(0, a.find_hl_count);
    ASSERT_FALSE(cell_flags(&a, 1, 0, BRD_TTY_CF_UNDERLINE));
    tty_app_close(&a);
}

UTEST(TtyApp, ReplaceAllConfirmsLargeRuns)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt",
             "a a a a a a a a a a a a a a a a\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x12");
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "a");
    app_feed(&a, "\r");
    app_step(&a);
    app_feed(&a, "b");
    app_feed(&a, "\x1b" "a");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ(TTY_CONFIRM_REPLACE_ALL, a.confirm_goal);
    ASSERT_EQ(16, a.confirm_count);
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1, "Replace 16 occurrences?"));

    app_feed(&a, "n");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_TRUE(a.mb.phase2);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(31u, (size_t)lb.len);   /* the document is untouched */

    app_feed(&a, "\x1b" "a");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(31u, (size_t)lb.len);
    for (uint32_t i = 0; i < lb.len; i += 2) ASSERT_EQ('b', lb.ptr[i]);
    ASSERT_TRUE(strstr(a.msg, "replaced 16") != NULL);

    tty_app_close(&a);
}

UTEST(TtyApp, ReplaceAllSmallRunAndMultiLineRefusal)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "small.txt",
             "a a a a a a a a a a a a a a a\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "small.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x12");
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "a");
    app_feed(&a, "\r");
    app_feed(&a, "b");
    app_feed(&a, "\x1b" "a");    /* 15 matches: no confirmation */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strstr(a.msg, "replaced 15") != NULL);

    td_write(&td, "multi.txt", "a\nb\n");
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "multi.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    app_feed(&a, "\x12");
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "a\\nb");
    app_feed(&a, "\r");
    app_feed(&a, "x");
    app_feed(&a, "\x1b" "a");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_TRUE(a.mb.phase2);
    ASSERT_TRUE(strstr(a.msg, "multi-line") != NULL);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(1u, (size_t)lb.len);
    ASSERT_EQ('a', lb.ptr[0]);

    tty_app_close(&a);
}

UTEST(TtyApp, ReplaceNotFoundAndMenu)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "foo\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x12");
    app_step(&a);
    app_feed(&a, "zzz");
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strstr(a.msg, "not found") != NULL);

    app_feed(&a, "\x1b[20~");    /* F9 → the Search section → Replace */
    app_feed(&a, "\x1b[C");
    app_feed(&a, "\x1b[C");
    app_feed(&a, "\x1b[B");
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ(TTY_MB_REPLACE, a.mb.kind);

    tty_app_close(&a);
}

static void boot_gutter(BrdTtyApp *a)
{
    a->gutter = true;
    tty_app_on_resize(a);
    a->needs_paint = true;
}

UTEST(TtyApp, GutterRendersAndOffsets)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char big[128];
    big[0] = 0;
    for (int i = 0; i < 12; i++)
        snprintf(big + strlen(big), sizeof big - strlen(big), "aa\n");
    td_write(&td, "doc.txt", big);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    boot_gutter(&a);
    app_step(&a);

    ASSERT_EQ(3, tty_render_gutter_width(&a));   /* 12 lines → "  1 " */
    ASSERT_TRUE(cell_is(&a, 1, 0, ' '));
    ASSERT_TRUE(cell_is(&a, 1, 1, '1'));         /* "%2d " right-aligned */
    ASSERT_TRUE(cell_is(&a, 1, 2, ' '));
    ASSERT_TRUE(cell_is(&a, 1, 3, 'a'));         /* the text shifts right */
    ASSERT_TRUE(cell_is(&a, 2, 1, '2'));

    tty_app_close(&a);
}

UTEST(TtyApp, GutterWidthGrowsWithLines)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char big[512];
    big[0] = 0;
    for (int i = 0; i < 100; i++)
        snprintf(big + strlen(big), sizeof big - strlen(big), "x\n");
    td_write(&td, "doc.txt", big);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    boot_gutter(&a);
    app_step(&a);

    ASSERT_EQ(4, tty_render_gutter_width(&a));   /* 3 digits + pad */
    ASSERT_TRUE(cell_is(&a, 1, 2, '1'));
    ASSERT_TRUE(cell_is(&a, 1, 3, ' '));
    ASSERT_TRUE(cell_is(&a, 1, 4, 'x'));

    tty_app_close(&a);
}

UTEST(TtyApp, GutterToggleFromMenu)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "hello\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'h'));         /* off: text at col 0 */

    app_feed(&a, "\x1b[20~");    /* F9 → View (3 Rights) → Down×2 */
    app_feed(&a, "\x1b[C");
    app_feed(&a, "\x1b[C");
    app_feed(&a, "\x1b[C");
    app_feed(&a, "\x1b[B");
    app_feed(&a, "\x1b[B");
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(a.gutter);
    ASSERT_TRUE(cell_is(&a, 1, 1, '1'));         /* on: " 1 " + hello */
    ASSERT_TRUE(cell_is(&a, 1, 3, 'h'));

    app_feed(&a, "\x1b[20~");
    app_feed(&a, "\x1b[C");
    app_feed(&a, "\x1b[C");
    app_feed(&a, "\x1b[C");
    app_feed(&a, "\x1b[B");
    app_feed(&a, "\x1b[B");
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_FALSE(a.gutter);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'h'));

    tty_app_close(&a);
}

UTEST(TtyApp, GutterWrapContinuationBlank)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char big[128];
    big[0] = 0;
    for (int i = 0; i < 100; i++)
        snprintf(big + strlen(big), sizeof big - strlen(big), "xy");
    td_write(&td, "doc.txt", big);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    boot_gutter(&a);
    app_feed(&a, "\x1b\x7a");    /* Alt+Z: wrap on */
    app_step(&a);

    ASSERT_TRUE(cell_is(&a, 1, 1, '1'));         /* first visual row */
    ASSERT_TRUE(cell_is(&a, 2, 1, ' '));         /* continuation: blank */
    ASSERT_TRUE(cell_is(&a, 2, 3, 'x') || cell_is(&a, 2, 3, 'y'));

    tty_app_close(&a);
}

UTEST(TtyApp, MouseClickMovesCaret)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "hello\nworld\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[<0;4;2M");   /* press: text row 0, col 3 */
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.caret_row);
    ASSERT_EQ(3, a.edit[0].view.caret_col);

    app_feed(&a, "\x1b[<0;3;3M");   /* row 1, col 2 */
    app_step(&a);
    ASSERT_EQ(1, a.edit[0].view.caret_row);
    ASSERT_EQ(2, a.edit[0].view.caret_col);

    tty_app_close(&a);
}

UTEST(TtyApp, MouseDragSelects)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "hello\nworld\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[<0;2;2M");   /* press at col 1 */
    app_feed(&a, "\x1b[<32;5;2M");  /* drag to col 4 */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.has_selection);
    ASSERT_EQ(1, a.edit[0].view.sel_col0);
    ASSERT_EQ(4, a.edit[0].view.caret_col);

    tty_app_close(&a);
}

UTEST(TtyApp, GutterClickSelectsLine)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "hello\nworld\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = true;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    ASSERT_EQ(3, tty_render_gutter_width(&a));

    app_feed(&a, "\x1b[<0;1;2M");   /* gutter, first text row → line 0 */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.has_selection);
    ASSERT_EQ(BRD_SEL_STREAM, a.edit[0].view.sel_mode);
    ASSERT_EQ(0, a.edit[0].view.sel_row0);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);
    ASSERT_EQ(0, a.edit[0].view.sel_row1);
    ASSERT_EQ(5, a.edit[0].view.sel_col1);
    ASSERT_EQ(5, a.edit[0].view.caret_col);

    tty_app_close(&a);
}

UTEST(TtyApp, GutterDragSelectsLines)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "hello\nworld\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = true;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[<0;1;2M");    /* press on line 0 */
    app_feed(&a, "\x1b[<32;1;3M");   /* drag to line 1 */
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.sel_row0);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);
    ASSERT_EQ(1, a.edit[0].view.sel_row1);
    ASSERT_EQ(5, a.edit[0].view.sel_col1);
    ASSERT_EQ(1, a.edit[0].view.caret_row);
    ASSERT_EQ(5, a.edit[0].view.caret_col);

    app_feed(&a, "\x1b[<0;1;3m");    /* release ends the line drag */
    app_step(&a);
    ASSERT_FALSE(a.gutter_drag);

    app_feed(&a, "\x1b[<0;1;3M");    /* press on line 1, drag up */
    app_feed(&a, "\x1b[<32;1;2M");
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.sel_row0);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);
    ASSERT_EQ(1, a.edit[0].view.sel_row1);
    ASSERT_EQ(5, a.edit[0].view.sel_col1);
    ASSERT_EQ(0, a.edit[0].view.caret_row);
    ASSERT_EQ(0, a.edit[0].view.caret_col);

    tty_app_close(&a);
}

UTEST(TtyApp, GutterClickWrappedSelectsLogicalLine)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char text[128];
    memset(text, 'a', 100);
    text[100] = '\n';
    text[101] = 0;
    td_write(&td, "long.txt", text);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = true;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "long.txt", (char[300]){0},
                                         300)));
    app_feed(&a, "\x1b\x7a");   /* Alt+Z → wrap */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.wrap);

    app_feed(&a, "\x1b[<0;1;3M");   /* continuation row → the same line */
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.sel_row0);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);
    ASSERT_EQ(0, a.edit[0].view.sel_row1);
    ASSERT_EQ(100, a.edit[0].view.sel_col1);
    ASSERT_EQ(100, a.edit[0].view.caret_col);

    tty_app_close(&a);
}

UTEST(TtyApp, DoubleClickSelectsWord)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "alpha beta\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[<0;3;2M");   /* first press inside "alpha" */
    app_step(&a);
    app_feed(&a, "\x1b[<0;3;2M");   /* second press: the chain selects */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.has_selection);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);
    ASSERT_EQ(5, a.edit[0].view.sel_col1);
    ASSERT_EQ(5, a.edit[0].view.caret_col);

    tty_app_close(&a);
}

UTEST(TtyApp, DoubleClickDragExtendsByWords)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "alpha beta gamma\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[<0;3;2M");   /* first press inside "alpha" */
    app_feed(&a, "\x1b[<0;3;2M");   /* double click: the word run */
    app_feed(&a, "\x1b[<32;15;2M"); /* drag into "gamma" */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.has_selection);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);
    ASSERT_EQ(16, a.edit[0].view.sel_col1);
    ASSERT_EQ(16, a.edit[0].view.caret_col);

    tty_app_close(&a);
}

UTEST(TtyApp, DoubleClickTimeoutResets)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "alpha beta\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[<0;3;2M");
    app_step(&a);
    f.now = 500000;                  /* beyond the 400 ms window */
    app_feed(&a, "\x1b[<0;3;2M");
    app_step(&a);
    ASSERT_FALSE(a.edit[0].view.has_selection);
    ASSERT_EQ(2, a.edit[0].view.caret_col);

    tty_app_close(&a);
}

UTEST(TtyApp, TripleClickSelectsLine)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "alpha beta\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[<0;3;2M");   /* three presses inside the window */
    app_feed(&a, "\x1b[<0;3;2M");
    app_feed(&a, "\x1b[<0;3;2M");
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.has_selection);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);
    ASSERT_EQ(10, a.edit[0].view.sel_col1);
    ASSERT_EQ(5, a.edit[0].view.caret_col);   /* core: word end */
    ASSERT_EQ(0, a.click_count);     /* the chain restarts */

    tty_app_close(&a);
}

UTEST(TtyApp, MouseWheelScrolls)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char big[128];
    big[0] = 0;
    for (int i = 0; i < 30; i++)
        snprintf(big + strlen(big), sizeof big - strlen(big), "l\n");
    td_write(&td, "doc.txt", big);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[<65;1;1M");  /* wheel over menubar: ignored */
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.v_scroll);

    app_feed(&a, "\x1b[<65;1;2M");  /* wheel down in text: 3 lines */
    app_step(&a);
    ASSERT_EQ(3, a.edit[0].view.v_scroll);

    app_feed(&a, "\x1b[<64;1;2M");  /* wheel up */
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.v_scroll);

    tty_app_close(&a);
}

UTEST(TtyApp, MouseMenuClickAndBar)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_step(&a);

    app_feed(&a, "\x1b[<0;3;1M");   /* press on the bar: File */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_MENU, a.mode);
    ASSERT_EQ(0, a.menu.section);

    app_feed(&a, "\x1b[<0;3;12M");  /* dropdown row 11 = Exit */
    app_step(&a);
    ASSERT_TRUE(a.quit);            /* the clean doc quits */

    tty_app_close(&a);
}

UTEST(TtyApp, MousePromptClick)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "\x0f");           /* Ctrl+O */
    app_step(&a);
    app_feed(&a, "abc");
    app_step(&a);

    app_feed(&a, "\x1b[<0;9;24M");  /* click inside the input, col 8 */
    app_step(&a);
    ASSERT_EQ(2u, (size_t)a.mb.cur);

    app_feed(&a, "X");
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "abXc") == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, SettingsIniAndEnvColor)
{
    FakeOps f;
    fake_init(&f);
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    char sub[300];
    td_path(&cfg, "bred4", sub, sizeof sub);
    ASSERT_TRUE(tty_file_make_dir(sub));
    td_write(&cfg, "bred4/settings.ini",
             "version=1\n[tty]\ncolor=256\ninvisibles=on\nwrap=on\n"
             "gutter=off\n");

    const char *ox = getenv("XDG_CONFIG_HOME");
    const char *oc = getenv("BR4_TTY_COLOR");
    char kx[512] = { 0 };
    char kc[64] = { 0 };
    if (ox) snprintf(kx, sizeof kx, "%s", ox);
    if (oc) snprintf(kc, sizeof kc, "%s", oc);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);
    unsetenv("BR4_TTY_COLOR");

    BrdTtyApp s;
    BrdTtyOps opss = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&s, &opss));
    ASSERT_TRUE(s.color256);
    ASSERT_TRUE(s.edit[0].view.show_invisibles);
    ASSERT_TRUE(s.edit[0].view.wrap);
    ASSERT_FALSE(s.gutter);          /* the ini turns the default off */
    tty_app_close(&s);

    setenv("BR4_TTY_COLOR", "truecolor", 1);
    BrdTtyApp t;
    BrdTtyOps opst = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&t, &opst));
    ASSERT_FALSE(t.color256);        /* the env wins over the ini */
    tty_app_close(&t);
    unsetenv("BR4_TTY_COLOR");

    BrdTtyApp u;
    BrdTtyOps opsu = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&u, &opsu));
    ASSERT_FALSE(u.gutter);          /* the ini still drives the gutter */
    tty_app_close(&u);

    if (kx[0]) setenv("XDG_CONFIG_HOME", kx, 1);
    else unsetenv("XDG_CONFIG_HOME");
    if (kc[0]) setenv("BR4_TTY_COLOR", kc, 1);
    else unsetenv("BR4_TTY_COLOR");
}

UTEST(TtyApp, SettingsDefaultsNoFile)
{
    FakeOps f;
    fake_init(&f);
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    const char *ox = getenv("XDG_CONFIG_HOME");
    char kx[512] = { 0 };
    if (ox) snprintf(kx, sizeof kx, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp d;
    BrdTtyOps opsd = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&d, &opsd));
    ASSERT_TRUE(d.gutter);           /* win parity default */
    ASSERT_FALSE(d.color256);        /* truecolor default */
    tty_app_close(&d);

    if (kx[0]) setenv("XDG_CONFIG_HOME", kx, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, ViewPersistRoundtrip)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    td_write(&td, "doc.txt", "alpha beta\n");

    const char *ox = getenv("XDG_CONFIG_HOME");
    char kx[512] = { 0 };
    if (ox) snprintf(kx, sizeof kx, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    app_feed(&a, "\x1b[C\x1b[C\x1b[C\x1b[C\x1b[C");
    app_step(&a);
    ASSERT_EQ(5, a.edit[0].view.caret_col);

    tty_session_capture_view(&a);
    tty_session_commit_mru(&a);
    tty_app_close(&a);

    fake_init(&f);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    ASSERT_TRUE(tty_app_load(&b, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    ASSERT_EQ(5, b.edit[0].view.caret_col);   /* the view came back */
    ASSERT_EQ(0, b.edit[0].view.caret_row);
    tty_app_close(&b);

    if (kx[0]) setenv("XDG_CONFIG_HOME", kx, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, AmbiwidthNarrowOverride)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "\xe2\x9a\xa0" "x\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    ASSERT_TRUE(cell_is(&a, 1, 0, 0x26A0));
    ASSERT_TRUE(cell_is(&a, 1, 2, 'x'));       /* conservative: 2 cells */

    setenv("BR4_TTY_AMBIWIDTH", "narrow", 1);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    b.gutter = false;
    ASSERT_TRUE(tty_app_load(&b, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&b);
    unsetenv("BR4_TTY_AMBIWIDTH");

    ASSERT_TRUE(cell_is(&b, 1, 0, 0x26A0));
    ASSERT_TRUE(cell_is(&b, 1, 1, 'x'));       /* one cell in narrow mode */
    tty_app_close(&b);
    tty_app_close(&a);
    brd_width_set_ambiwidth(0);   /* the global width mode stays put */
}

UTEST(TtyApp, SplitToggleFocusAndFanOut)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1b[C");      /* pane0 caret at col 1 */
    app_step(&a);
    ASSERT_EQ(1, a.edit[0].view.caret_col);

    app_feed(&a, "\x1f");        /* Ctrl+_ enables and focuses pane1 */
    app_step(&a);
    ASSERT_TRUE(a.split);
    ASSERT_EQ(1, a.pane);
    ASSERT_EQ(1, a.edit[1].view.caret_col);  /* the active view is copied */
    ASSERT_EQ(10, a.vp[0].rows);
    ASSERT_EQ(11, a.vp[1].rows);             /* the separator took one row */
    ASSERT_TRUE(cell_flags(&a, 11, 0, BRD_TTY_CF_REVERSE));  /* separator */
    /* pane0 is inactive: its caret is an underline, not a cursor cell */
    ASSERT_TRUE(cell_is(&a, 1, 1, 'b'));
    ASSERT_TRUE(cell_flags(&a, 1, 1, BRD_TTY_CF_UNDERLINE));

    app_feed(&a, "X");           /* typing in pane1 fans out */
    app_step(&a);
    ASSERT_TRUE(cell_is(&a, 12, 1, 'X'));   /* pane1 shows the edit */
    ASSERT_TRUE(cell_is(&a, 1, 1, 'X'));    /* pane0 mirrors the same doc */
    ASSERT_EQ(1, a.edit[0].view.caret_col); /* the sibling keeps its spot */
    ASSERT_EQ(2, a.edit[1].view.caret_col);
    ASSERT_TRUE(cell_is(&a, 1, 3, 'c'));

    app_feed(&a, "\x1b[17~");    /* F6 → pane 0 */
    app_step(&a);
    ASSERT_EQ(0, a.pane);
    app_feed(&a, "\x1b[17~");    /* F6 → back to pane 1 */
    app_step(&a);
    ASSERT_EQ(1, a.pane);

    app_feed(&a, "\x1b[C\x1b[C"); /* pane1 caret to col 4 (EOL) */
    app_step(&a);
    ASSERT_EQ(4, a.edit[1].view.caret_col);

    app_feed(&a, "\x1f");        /* disable: the lower view moves up */
    app_step(&a);
    ASSERT_FALSE(a.split);
    ASSERT_EQ(0, a.pane);
    ASSERT_EQ(22, a.vp[0].rows);
    ASSERT_EQ(4, a.edit[0].view.caret_col);
    ASSERT_EQ(1, a.caret_row);   /* the cursor stays in the text area */

    tty_app_close(&a);
}

UTEST(TtyApp, SplitCoversRowAboveStatus)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);

    app_feed(&a, "\x1f");        /* split */
    app_step(&a);
    ASSERT_TRUE(a.split);
    /* menu bar + both panes + separator + status fill every row */
    ASSERT_EQ(a.cur.rows - 1,
              TTY_MENU_BAR_ROWS + a.vp[0].rows + 1 + a.vp[1].rows);

    /* a long dropdown paints over the last pane row; closing it must clear
     * that row rather than leaving the menu's reverse cells behind */
    app_feed(&a, "\x1b[20~");                   /* F9 → File */
    app_feed(&a, "\x1b[C\x1b[C\x1b[C");         /* Edit, Search, View */
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B");  /* → Syntax */
    app_feed(&a, "\r");                         /* Syntax submenu */
    app_step(&a);
    ASSERT_TRUE(a.menu.sub_open);

    app_feed(&a, "\x1b");                       /* close the submenu */
    app_step(&a);
    app_feed(&a, "\x1b");                       /* close the menu */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    int32_t last = a.cur.rows - 2;
    for (int32_t c = 0; c < a.cur.cols; c++)
        ASSERT_FALSE(cell_flags(&a, last, c, BRD_TTY_CF_REVERSE));

    tty_app_close(&a);
}

static bool cups_in_bounds(const FakeOps *f, int32_t rows, int32_t cols,
                           int *out_count)
{
    *out_count = 0;
    const uint8_t *p = f->out;
    size_t n = f->out_len;
    for (size_t i = 0; i + 3 < n; i++) {
        if (p[i] != 0x1b || p[i + 1] != '[') continue;
        size_t j = i + 2;
        int32_t r = 0, c = 0;
        int rd = 0, cd = 0;
        while (j < n && p[j] >= '0' && p[j] <= '9') {
            r = r * 10 + (p[j] - '0');
            rd++;
            j++;
        }
        if (!rd || j >= n || p[j] != ';') continue;
        j++;
        while (j < n && p[j] >= '0' && p[j] <= '9') {
            c = c * 10 + (p[j] - '0');
            cd++;
            j++;
        }
        if (!cd || j >= n || p[j] != 'H') continue;
        if (r < 1 || r > rows || c < 1 || c > cols) return false;
        (*out_count)++;
        i = j;
    }
    return true;
}

UTEST(TtyApp, TinyGeometryClampsCupAndLayout)
{
    for (int32_t rows = 1; rows <= 4; rows++) {
        for (int32_t cols = 4; cols <= 10; cols++) {
            for (int split = 0; split < 2; split++) {
                FakeOps f;
                fake_init(&f);
                f.rows = rows;
                f.cols = cols;
                BrdTtyApp a;
                BrdTtyOps ops = fake_ops(&f);
                ASSERT_TRUE(tty_app_init(&a, &ops));
                a.gutter = true;
                app_feed(&a, "abc\rdef");
                app_step(&a);
                if (split) {
                    app_feed(&a, "\x1f");
                    app_step(&a);
                }
                ASSERT_EQ(split, a.split ? 1 : 0);
                int32_t text_rows = rows > TTY_MENU_BAR_ROWS + 1
                                        ? rows - (TTY_MENU_BAR_ROWS + 1) : 0;
                int32_t body = split ? (text_rows > 1 ? text_rows - 1 : 0)
                                     : text_rows;
                int32_t cells = cols - tty_render_gutter_width(&a);
                if (cells < 1) cells = 1;
                if (split) {
                    ASSERT_EQ(body / 2, a.vp[0].rows);
                    ASSERT_EQ(body - body / 2, a.vp[1].rows);
                } else {
                    ASSERT_EQ(text_rows, a.vp[0].rows);
                    ASSERT_EQ(text_rows, a.vp[1].rows);
                }
                ASSERT_EQ(cells, a.vp[0].cells);
                ASSERT_EQ(cells, a.vp[1].cells);
                ASSERT_EQ(cells + 1, a.vp_reveal[0].cells);
                int cups = 0;
                ASSERT_TRUE(cups_in_bounds(&f, rows, cols, &cups));
                ASSERT_TRUE(cups > 0);
                ASSERT_TRUE(a.caret_row >= 0 && a.caret_row < rows);
                ASSERT_TRUE(a.caret_col >= 0 && a.caret_col < cols);
                tty_app_close(&a);
            }
        }
    }
}

UTEST(TtyApp, StatusRowClickIsInertTiny)
{
    FakeOps f;
    fake_init(&f);
    f.rows = 4;
    f.cols = 8;
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "abc\rdef");
    app_step(&a);
    app_feed(&a, "\x1b[17~");    /* F6 split: pane 0 has 0 rows here */
    app_step(&a);
    ASSERT_TRUE(a.split);
    ASSERT_EQ(0, a.vp[0].rows);
    ASSERT_EQ(1, a.vp[1].rows);
    int32_t caret_row = a.edit[a.pane].view.caret_row;
    int32_t caret_col = a.edit[a.pane].view.caret_col;
    int pane = a.pane;

    app_feed(&a, "\x1b[<0;4;4M");   /* status row */
    app_step(&a);
    ASSERT_EQ(caret_row, a.edit[a.pane].view.caret_row);
    ASSERT_EQ(caret_col, a.edit[a.pane].view.caret_col);
    ASSERT_EQ(pane, a.pane);

    app_feed(&a, "\x1b[<0;4;2M");   /* separator row */
    app_step(&a);
    ASSERT_EQ(caret_row, a.edit[a.pane].view.caret_row);
    ASSERT_EQ(caret_col, a.edit[a.pane].view.caret_col);
    ASSERT_EQ(pane, a.pane);

    tty_app_close(&a);
}

UTEST(TtyApp, NarrowTerminalWithGutterSkipsTextMap)
{
    FakeOps f;
    fake_init(&f);
    f.cols = 4;
    f.rows = 10;

    TempDir td;
    ASSERT_TRUE(td_make(&td));
    enum { LONG_LEN = 7000, ROWS = 2000 };
    char *text = (char *)malloc(2 + LONG_LEN + 1 + (ROWS - 2) * 2 + 1);
    ASSERT_TRUE(text != NULL);
    size_t n = 0;
    text[n++] = 'x';
    text[n++] = '\n';
    memset(text + n, 'a', LONG_LEN);
    n += LONG_LEN;
    text[n++] = '\n';
    for (int i = 2; i < ROWS; i++) {
        text[n++] = 'x';
        text[n++] = '\n';
    }
    text[n] = 0;
    bool wrote = td_write(&td, "doc.txt", text);
    free(text);
    ASSERT_TRUE(wrote);

    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_EQ(4, a.cur.cols);
    char path[300];
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", path, sizeof path)));
    a.gutter = true;   /* width 5 for 2000 lines: wider than the screen */

    /* with the text area covered by the gutter the paint must not build
     * the cluster map for the long row at all */
    BrdGridWalkStats g0, g1;
    brd_grid_debug_walk_stats(&g0);
    tty_render_paint(&a);
    brd_grid_debug_walk_stats(&g1);
    ASSERT_LT(g1.rebuild_clusters_from_zero - g0.rebuild_clusters_from_zero,
              100u);

    tty_app_close(&a);
}

static void relative_spellings_case(int *utest_result)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));

    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    ASSERT_EQ(0, chdir(td.dir));

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, "./doc.txt"));
    ASSERT_TRUE(tty_app_load(&a, "doc.txt"));
    ASSERT_EQ((size_t)1, a.mru.count);
    ASSERT_EQ('/', a.mru.items[0].path[0]);

    tty_app_close(&a);
}

UTEST(TtyApp, RelativeSpellingsShareOneMruEntry)
{
    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    char cwd[1024];
    bool have_cwd = getcwd(cwd, sizeof cwd) != NULL;

    relative_spellings_case(utest_result);

    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
    if (have_cwd) {
        int rc = chdir(cwd);
        ASSERT_EQ(0, rc);
    }
}

UTEST(TtyApp, MruLoadDropsRelativePaths)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));

    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    char abs[512];
    snprintf(abs, sizeof abs, "%s/doc.txt", td.dir);
    /* what an older build could have written: paths relative to its cwd,
     * including two case variants of one spelling */
    ASSERT_TRUE(brd_mru_touch(&a.mru, "./doc.txt", NULL));
    ASSERT_TRUE(brd_mru_touch(&a.mru, "./DOC.TXT", NULL));
    ASSERT_TRUE(brd_mru_touch(&a.mru, abs, NULL));
    tty_session_commit_mru(&a);
    tty_app_close(&a);

    fake_init(&f);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    b.gutter = false;
    ASSERT_EQ((size_t)1, b.mru.count);
    ASSERT_STREQ(abs, b.mru.items[0].path);

    tty_app_close(&b);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, MruLoadDoesNotResolvePaths)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "doc.txt", "abc\n");
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));

    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    /* an existing file reached through a "." component: resolving the
     * record at load would rewrite it, the stored string must survive */
    char dotted[512];
    snprintf(dotted, sizeof dotted, "%s/./doc.txt", td.dir);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(brd_mru_touch(&a.mru, dotted, NULL));
    tty_session_commit_mru(&a);
    tty_app_close(&a);

    fake_init(&f);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    b.gutter = false;
    ASSERT_EQ((size_t)1, b.mru.count);
    ASSERT_STREQ(dotted, b.mru.items[0].path);

    tty_app_close(&b);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, MruUsesTheHostCaseRule)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
#if defined(__APPLE__)
    ASSERT_TRUE(a.mru.fold_case);
#else
    ASSERT_FALSE(a.mru.fold_case);
#endif
    tty_app_close(&a);
}

UTEST(TtyApp, FailedOpenShowsHeldMessage)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    ASSERT_FALSE(tty_app_load(&a, "/nonexistent/br4-missing.txt"));
    ASSERT_TRUE(a.msg[0] != 0);
    ASSERT_TRUE(a.needs_paint);
    ASSERT_TRUE(strstr(a.msg, "Cannot open file") != NULL);
    ASSERT_TRUE(strstr(a.msg, "file not found") != NULL);
    app_step(&a);
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1, "br4-missing.txt"));

    /* the mouse release that follows a menu click must not wipe it */
    app_feed(&a, "\x1b[<0;3;2m");
    app_step(&a);
    ASSERT_TRUE(a.msg[0] != 0);

    f.now = TTY_MSG_HOLD_US + 1;
    app_step(&a);
    ASSERT_TRUE(a.msg[0] == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, StatusClickDismissesMessage)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    ASSERT_FALSE(tty_app_load(&a, "/nonexistent/br4-missing.txt"));
    app_step(&a);
    ASSERT_TRUE(a.msg[0] != 0);

    /* a press on the status row dismisses the message at once */
    app_feed(&a, "\x1b[<0;5;24M");
    app_step(&a);
    ASSERT_TRUE(a.msg[0] == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, LongErrorPathKeepsReason)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    char path[300];
    size_t n = (size_t)snprintf(path, sizeof path, "/nonexistent/");
    while (n < 220) path[n++] = 'a';
    snprintf(path + n, sizeof path - n, "/long-missing.txt");
    ASSERT_FALSE(tty_app_load(&a, path));
    ASSERT_TRUE(strstr(a.msg, "file not found") != NULL);
    ASSERT_TRUE(strstr(a.msg, "long-missing.txt") != NULL);
    ASSERT_TRUE(strstr(a.msg, "…") != NULL);
    ASSERT_TRUE(strlen(a.msg) <= (size_t)TTY_COLS);

    app_step(&a);
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1, "long-missing.txt"));

    tty_app_close(&a);
}

UTEST(TtyApp, ClearListDropsMruAndFile)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "a.txt", "aaa\n");
    td_write(&td, "b.txt", "bbb\n");
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));

    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "a.txt", (char[300]){0}, 300)));
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "b.txt", (char[300]){0}, 300)));
    ASSERT_EQ((size_t)2, a.mru.count);

    app_feed(&a, "\x1b[20~");          /* F9 → File */
    app_feed(&a, "\x1b[B\x1b[B");      /* New → Open → Open Recent */
    app_feed(&a, "\r");                /* open the submenu */
    app_feed(&a, "\x1b[B\x1b[B");      /* b.txt → a.txt → Clear List */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_EQ((size_t)0, a.mru.count);
    ASSERT_TRUE(strstr(a.msg, "recent list cleared") != NULL);

    tty_app_close(&a);

    fake_init(&f);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    ASSERT_EQ((size_t)0, b.mru.count);
    tty_app_close(&b);

    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, AboutOverlayShowsVersionAndCloses)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_step(&a);

    tty_keys_exec_action(&a, TTY_ACT_ABOUT, 0, false);
    app_step(&a);
    ASSERT_EQ(TTY_MODE_ABOUT, a.mode);
    ASSERT_TRUE(row_has(&a, 2, "About"));
    ASSERT_TRUE(row_has(&a, 4, "br4"));
    ASSERT_TRUE(row_has(&a, 4, "terminal line"));
    const BrdTtyCell *bar = tty_screen_at(&a.cur, 0, 0);
    ASSERT_TRUE(bar && bar->fg == a.theme.dim);

    app_feed(&a, "\x1b[<0;5;10M");     /* a click anywhere closes */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    tty_keys_exec_action(&a, TTY_ACT_ABOUT, 0, false);
    app_step(&a);
    ASSERT_EQ(TTY_MODE_ABOUT, a.mode);
    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    tty_app_close(&a);
}

UTEST(TtyApp, SettingsCloseRowAndOutside)
{
    FakeOps f;
    fake_init(&f);
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_step(&a);

    tty_keys_exec_action(&a, TTY_ACT_SETTINGS, 0, false);
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SETTINGS, a.mode);
    ASSERT_TRUE(row_has(&a, 2, "Settings"));
    ASSERT_TRUE(row_has(&a, 10, "[ Close ]"));

    /* keyboard: Up from the first item wraps onto Close; Enter closes */
    app_feed(&a, "\x1b[A");
    app_step(&a);
    ASSERT_EQ(7, a.settings_sel);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    /* mouse: a press on the Close row closes (and commits) */
    tty_keys_exec_action(&a, TTY_ACT_SETTINGS, 0, false);
    app_step(&a);
    int32_t bx = (a.cur.cols - 40) / 2;
    char seq[40];
    snprintf(seq, sizeof seq, "\x1b[<0;%d;11M", bx + 31);
    app_feed(&a, seq);
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, SearchCommandsNeedText)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_step(&a);

    tty_keys_exec_action(&a, TTY_ACT_FIND, 0, false);
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strstr(a.msg, "document is empty") != NULL);

    app_feed(&a, "\x06");              /* Ctrl+F is gated too */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    tty_keys_exec_action(&a, TTY_ACT_FIND_NEXT, 0, false);
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    app_feed(&a, "x");
    app_step(&a);
    tty_keys_exec_action(&a, TTY_ACT_FIND, 0, false);
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    tty_app_close(&a);
}

UTEST(TtyApp, CtrlAliasesForF3AndF6)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "abc abc");
    app_step(&a);
    app_feed(&a, "\x1b[H");           /* Home: the first match is at col 0 */
    app_step(&a);
    app_feed(&a, "\x06");             /* Ctrl+F, prefill "abc" */
    app_step(&a);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_TRUE(strstr(a.find_info, "match 1 of 2") != NULL);

    app_feed(&a, "\x0e");             /* Ctrl+N = Find Next (F3 alias) */
    app_step(&a);
    ASSERT_TRUE(strstr(a.find_info, "match 2 of 2") != NULL);

    app_feed(&a, "\x10");             /* Ctrl+P = Find Previous */
    app_step(&a);
    ASSERT_TRUE(strstr(a.find_info, "match 1 of 2") != NULL);

    app_feed(&a, "\x17");             /* Ctrl+W = F6: split when none */
    app_step(&a);
    ASSERT_TRUE(a.split);
    int pane = a.pane;
    app_feed(&a, "\x17");             /* again: focus the other pane */
    app_step(&a);
    ASSERT_TRUE(a.split);
    ASSERT_EQ(pane ^ 1, a.pane);

    tty_app_close(&a);
}

UTEST(TtyApp, FindCountKeepsTheCaretPositionVisible)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "abc abc");
    app_step(&a);
    app_feed(&a, "\x1b[H");
    app_step(&a);
    app_feed(&a, "\x06");             /* Ctrl+F prefills "abc" */
    app_step(&a);
    app_feed(&a, "\r");
    app_step(&a);

    int32_t row = a.cur.rows - 1;
    ASSERT_EQ(0, a.msg[0]);
    ASSERT_TRUE(row_has(&a, row, "Col "));
    ASSERT_TRUE(row_has(&a, row, "match 1 of 2"));

    app_feed(&a, "\x1b[B");           /* the next input drops the counter */
    app_step(&a);
    ASSERT_EQ(0, a.find_info[0]);
    ASSERT_TRUE(!row_has(&a, row, "match"));

    tty_app_close(&a);
}

UTEST(TtyApp, FindNextFromTheMenuSurvivesTheMouseRelease)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "abc abc");
    app_step(&a);
    app_feed(&a, "\x1b[H");
    app_step(&a);
    app_feed(&a, "\x06");
    app_step(&a);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_TRUE(strstr(a.find_info, "match 1 of 2") != NULL);

    app_feed(&a, "\x1b[<0;15;1M");    /* menubar: Search */
    app_step(&a);
    app_feed(&a, "\x1b[<0;16;4M");    /* Find Next */
    app_step(&a);
    ASSERT_TRUE(strstr(a.find_info, "match 2 of 2") != NULL);

    app_feed(&a, "\x1b[<0;16;4m");    /* the release must not wipe it */
    app_step(&a);
    ASSERT_TRUE(strstr(a.find_info, "match 2 of 2") != NULL);
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1, "match 2 of 2"));

    tty_app_close(&a);
}

UTEST(TtyApp, CtrlTLatchSelectsWithPlainArrows)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "abc\ndef");
    app_step(&a);
    app_feed(&a, "\x1b[1;5H");           /* Ctrl+Home: document start */
    app_step(&a);
    app_feed(&a, "\x14");               /* Ctrl+T: the mark follows */
    app_step(&a);
    ASSERT_TRUE(a.mark_latch);
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1, "SEL"));

    app_feed(&a, "\x1b[C\x1b[C\x1b[C");  /* plain Rights extend it */
    app_step(&a);
    app_feed(&a, "\x1b[B");              /* and Down */
    app_step(&a);
    ASSERT_EQ(BRD_SEL_STREAM, a.edit[0].view.sel_mode);
    ASSERT_EQ(0, a.edit[0].view.sel_row0);
    ASSERT_EQ(0, a.edit[0].view.sel_col0);
    ASSERT_EQ(1, a.edit[0].view.sel_row1);
    ASSERT_EQ(3, a.edit[0].view.sel_col1);

    app_feed(&a, "\x14");               /* mark off, the span stays */
    app_step(&a);
    ASSERT_FALSE(a.mark_latch);
    ASSERT_TRUE(a.edit[0].view.has_selection);
    ASSERT_TRUE(!row_has(&a, a.cur.rows - 1, "SEL"));
    app_feed(&a, "\x1b[C");             /* a plain move collapses it */
    app_step(&a);
    ASSERT_FALSE(a.edit[0].view.has_selection);

    tty_app_close(&a);
}

UTEST(TtyApp, CtrlTLatchEndsOnEscAndTyping)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "abc");
    app_step(&a);
    app_feed(&a, "\x1b[H");
    app_step(&a);
    app_feed(&a, "\x14");
    app_feed(&a, "\x1b[C\x1b[C");
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.has_selection);

    app_feed(&a, "\x1b");               /* Esc ends the mark, keeps it */
    app_step(&a);
    ASSERT_FALSE(a.mark_latch);
    ASSERT_TRUE(a.edit[0].view.has_selection);
    app_feed(&a, "\x1b");               /* the next Esc clears it */
    app_step(&a);
    ASSERT_FALSE(a.edit[0].view.has_selection);

    app_feed(&a, "\x1b[H");
    app_feed(&a, "\x14");               /* mark on, select one char */
    app_feed(&a, "\x1b[C");
    app_step(&a);
    ASSERT_TRUE(a.mark_latch);
    app_feed(&a, "Z");                  /* typing replaces and ends it */
    app_step(&a);
    ASSERT_FALSE(a.mark_latch);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(3u, (size_t)lb.len);
    ASSERT_TRUE(memcmp(lb.ptr, "Zbc", 3) == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, WrapCaretAndDocEndsSurviveBigToSmallSwitch)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char big[400 * 128 + 64];
    size_t n = 0;
    for (int i = 0; i < 400 && n < sizeof big - 128; i++)
        n += (size_t)snprintf(big + n, sizeof big - n,
                              "{\"key%03d\": \"%s\"}\n", i,
                              "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
                              "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx");
    td_write(&td, "big.json", big);
    td_write(&td, "doc.xml",
             "<?xml version=\"1.0\"?>\n<root>\n  <child/>\n</root>\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "big.json", (char[300]){0}, 300)));
    app_feed(&a, "\x1bz");             /* Alt+Z: wrap on */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.wrap);

    app_feed(&a, "\x1b[C");
    app_step(&a);
    ASSERT_EQ(1, a.edit[0].view.caret_col);

    app_feed(&a, "\x1b[1;5F");         /* Ctrl+End: end of document */
    app_step(&a);
    ASSERT_EQ(a.sess.doc->line_count - 1, a.edit[0].view.caret_row);
    ASSERT_TRUE(a.caret_row > 0);      /* the cursor is on screen */
    app_feed(&a, "\x1b[1;5H");         /* Ctrl+Home: start of document */
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.caret_row);
    ASSERT_EQ(0, a.edit[0].view.caret_col);

    /* a small XML document replaces the big wrapped one */
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.xml", (char[300]){0}, 300)));
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.wrap);
    app_feed(&a, "\x1b[C");
    app_step(&a);
    ASSERT_EQ(1, a.edit[0].view.caret_col);

    tty_app_close(&a);
}

UTEST(TtyApp, WrapCaretSurvivesMegaLineSwitch)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    size_t mega_len = 1024 * 1024;
    char *mega = (char *)malloc(mega_len + 2);
    ASSERT_TRUE(mega != NULL);
    for (size_t i = 0; i < mega_len; i++) mega[i] = (i % 17 == 16) ? ' ' : 'x';
    mega[mega_len] = '\n';
    mega[mega_len + 1] = 0;
    td_write(&td, "mega.json", mega);
    free(mega);
    td_write(&td, "doc.xml", "<?xml version=\"1.0\"?>\n<root/>\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "mega.json", (char[300]){0}, 300)));
    app_feed(&a, "\x1bz");             /* Alt+Z: wrap on */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.wrap);

    app_feed(&a, "\x1b[C");
    app_step(&a);
    ASSERT_EQ(1, a.edit[0].view.caret_col);

    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.xml", (char[300]){0}, 300)));
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.wrap);
    app_feed(&a, "\x1b[C");
    app_step(&a);
    ASSERT_EQ(1, a.edit[0].view.caret_col);
    ASSERT_EQ(1, a.caret_col);         /* and the drawn cursor follows */

    tty_app_close(&a);
}

UTEST(TtyApp, WrapCaretFollowsOnShortLines)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "short.txt", "abc\ndef\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "short.txt", (char[300]){0}, 300)));
    app_feed(&a, "\x1bz");             /* Alt+Z: wrap on */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.wrap);

    app_feed(&a, "\x1b[H");            /* Home */
    app_step(&a);
    app_feed(&a, "\x1b[C\x1b[C");     /* right twice */
    app_step(&a);
    ASSERT_EQ(2, a.edit[0].view.caret_col);
    ASSERT_EQ(2, a.caret_col);          /* the drawn cursor follows */

    tty_app_close(&a);
}

UTEST(TtyApp, AltShortcutsFollowRussianLayout)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_step(&a);

    ASSERT_FALSE(a.edit[0].view.wrap);
    app_feed(&a, "\x1b\xd1\x8f");     /* Alt+YA = Alt+Z on JCUKEN */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.wrap);
    app_feed(&a, "\x1b\xd1\x8f");
    app_step(&a);
    ASSERT_FALSE(a.edit[0].view.wrap);

    /* Alt+ES (Cyrillic) inside the find prompt toggles match case */
    app_feed(&a, "abc");
    app_step(&a);
    app_feed(&a, "\x06");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    bool before = (a.prefs.flags & BRD_FIND_MATCH_CASE) != 0;
    app_feed(&a, "\x1b\xd1\x81");     /* Alt+ES */
    app_step(&a);
    ASSERT_TRUE(((a.prefs.flags & BRD_FIND_MATCH_CASE) != 0) != before);

    tty_app_close(&a);
}

UTEST(TtyApp, ConfirmAnswersInRussian)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "x");
    app_step(&a);
    app_feed(&a, "\x11");              /* Ctrl+Q → save confirm */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    app_feed(&a, "\xd1\x82");         /* TE = no */
    app_step(&a);
    ASSERT_TRUE(a.quit);
    tty_app_close(&a);

    fake_init(&f);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    b.gutter = false;
    app_feed(&b, "x");
    app_step(&b);
    app_feed(&b, "\x11");
    app_step(&b);
    ASSERT_EQ(TTY_MODE_CONFIRM, b.mode);
    app_feed(&b, "\xd0\xbd");         /* EN = yes; unnamed → Save As */
    app_step(&b);
    ASSERT_EQ(TTY_MODE_PROMPT, b.mode);
    ASSERT_EQ((int)TTY_MB_SAVE_AS, (int)b.mb.kind);
    tty_app_close(&b);
}

UTEST(TtyApp, PromptPastesInternalClipboard)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    ASSERT_TRUE(tty_clip_set(&a.clip, (const uint8_t *)"hello", 5, false));
    app_feed(&a, "abc");
    app_step(&a);
    app_feed(&a, "\x06");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    app_feed(&a, "\x16");              /* Ctrl+V: in-session store */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "hello") == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, PromptPastesViaExecFallback)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    exec_read_called = false;
    app_feed(&a, "abc");
    app_step(&a);
    app_feed(&a, "\x06");
    app_step(&a);
    app_feed(&a, "\x16");              /* empty store: query the terminal */
    app_step(&a);
    ASSERT_TRUE(a.paste_pending);
    f.now += 300000;                    /* silence → the exec chain */
    app_step(&a);
    ASSERT_TRUE(exec_read_called);
    ASSERT_TRUE(strstr(a.mb.buf, "from-exec") != NULL);

    tty_app_close(&a);
}

UTEST(TtyApp, EscTwiceQuitsCleanDocument)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    app_feed(&a, "\x1b");              /* first Esc: a hint, no exit */
    app_step(&a);
    ASSERT_FALSE(a.quit);
    ASSERT_TRUE(strstr(a.msg, "press Esc again") != NULL);

    /* the pair expired: the next Esc starts a fresh one */
    f.now += 2000000;
    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_FALSE(a.quit);

    app_feed(&a, "\x1b");              /* second Esc within the window */
    app_step(&a);
    ASSERT_TRUE(a.quit);

    tty_app_close(&a);
}

UTEST(TtyApp, FindKeepsTheRestOfTheLine)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "brackets_js.js",
             "// Bracket check: ${ } in templates, { } [ ] ( ) in code.\n"
             "const value = 42;\n"
             "const label = \"string with { braces } and ( parens )\";\n"
             "function demo(arg) {\n"
             "    return arg ? { ok: true } : null;\n"
             "}\n");

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = true;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "brackets_js.js",
                                         (char[300]){0}, 300)));
    app_step(&a);
    ASSERT_TRUE(row_has(&a, 1, "// Bracket check"));
    ASSERT_TRUE(row_has(&a, 2, "const value = 42;"));
    ASSERT_TRUE(row_has(&a, 3, "const label = "));

    out_reset(&a);
    app_feed(&a, "\x06");              /* Ctrl+F */
    app_step(&a);
    app_feed(&a, "const");
    app_step(&a);
    ASSERT_TRUE(row_has(&a, 2, "const value = 42;"));
    ASSERT_FALSE(out_has(&a, "\x1b[K"));   /* no mid-row erase */
    app_feed(&a, "\r");                /* execute the search */
    app_step(&a);
    ASSERT_TRUE(row_has(&a, 2, "const value = 42;"));

    tty_app_close(&a);
}

UTEST(TtyApp, ControlUnitsNeverReachTheTerminal)
{
    /* a NUL makes it binary and is painted as a one-cell blank; ENQ is the
     * byte PuTTY answers with its own name, so the fixture keeps it; every
     * other control unit holds two cells */
    static const uint8_t bin[] =
        "a\x00\x07\x0e\x05\x1b[6n\x7f\xc2\x9b\xc2\x80Z\n";
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    ASSERT_TRUE(tty_file_write_direct(td_path(&td, "doc.bin", p, sizeof p),
                                      bin, sizeof bin - 1));

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, p));
    ASSERT_TRUE(a.sess.file->is_binary);
    app_step(&a);

    ASSERT_TRUE(cell_is(&a, 1, 0, 'a'));
    ASSERT_TRUE(cell_is(&a, 1, 2, '^'));   /* BEL */
    ASSERT_TRUE(cell_is(&a, 1, 3, 'G'));
    ASSERT_TRUE(cell_is(&a, 1, 4, '^'));   /* SO */
    ASSERT_TRUE(cell_is(&a, 1, 5, 'N'));
    ASSERT_TRUE(cell_is(&a, 1, 6, '^'));   /* ENQ: the PuTTY answerback */
    ASSERT_TRUE(cell_is(&a, 1, 7, 'E'));
    ASSERT_TRUE(cell_is(&a, 1, 8, '^'));   /* ESC */
    ASSERT_TRUE(cell_is(&a, 1, 9, '['));
    ASSERT_TRUE(cell_flags(&a, 1, 8, BRD_TTY_CF_DIM));
    ASSERT_TRUE(cell_is(&a, 1, 13, '^'));  /* DEL */
    ASSERT_TRUE(cell_is(&a, 1, 14, '?'));
    ASSERT_TRUE(cell_is(&a, 1, 15, 0x00D7));   /* C1: the escape sign */
    ASSERT_TRUE(cell_is(&a, 1, 17, 0x00D7));
    ASSERT_TRUE(cell_is(&a, 1, 19, 'Z'));
    ASSERT_TRUE(out_is_control_free(&f));

    /* the frame alone types nothing: the document stays clean */
    for (int i = 0; i < 3; i++) {
        f.now += 100000;
        app_step(&a);
    }
    ASSERT_FALSE(brd_edit_dirty(a.sess.doc, a.sess.saved_once));

    tty_app_close(&a);
}

UTEST(TtyApp, BinaryOpenShowsToast)
{
    /* A DOS header: zeros on both parities, so no-BOM detection cannot
     * mistake it for a UTF-16 text stream. */
    static const uint8_t bin[] =
        "MZ\x90\x00\x03\x00\x00\x00\x04\x00\x00\x00\xff\xff"
        "\x00\x00";
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    ASSERT_TRUE(tty_file_write_direct(td_path(&td, "app.exe", p, sizeof p),
                                      bin, sizeof bin - 1));

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, p));
    ASSERT_TRUE(strcmp(a.msg, "Binary file shown as text.") == 0);
    app_step(&a);
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1, "Binary file shown as text."));

    /* held like a failure: the mouse release of the Open click must not
     * wipe it, then it goes by itself */
    app_feed(&a, "\x1b[<0;3;2m");
    app_step(&a);
    ASSERT_TRUE(a.msg[0] != 0);
    f.now = TTY_MSG_HOLD_US + 1;
    app_step(&a);
    ASSERT_TRUE(a.msg[0] == 0);

    /* a text file opens silently */
    td_write(&td, "plain.txt", "hello\n");
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "plain.txt", p, sizeof p)));
    ASSERT_TRUE(a.msg[0] == 0);

    /* win parity: NUL is normal in UTF-16, a flag there raises no toast */
    static const uint8_t u16[] = "\xff\xfe\x00\x00a\x00b\x00\n\x00";
    ASSERT_TRUE(tty_file_write_direct(td_path(&td, "wide.txt", p, sizeof p),
                                      u16, sizeof u16 - 1));
    ASSERT_TRUE(tty_app_load(&a, p));
    ASSERT_TRUE(a.sess.file->is_binary);
    ASSERT_TRUE(a.msg[0] == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, OpenDetectsEncodingsWithoutBom)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];

    /* cp1251 Russian text: the .txt hint is only a tie-breaker, the
     * byte scoring must pick 1251; nothing decodes to escapes */
    const char *ru = "Съешь ещё этих мягких французских булок\n";
    size_t cn = 0;
    uint8_t *cp = brd_sesc_encode(BRD_ENC_CP1251, (const uint8_t *)ru,
                                  strlen(ru), &cn);
    ASSERT_TRUE(cp != NULL);
    ASSERT_TRUE(tty_file_write_direct(td_path(&td, "ru.txt", p, sizeof p),
                                      cp, cn));
    free(cp);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, p));
    ASSERT_TRUE(a.sess.file != NULL);
    ASSERT_EQ((int)BRD_ENC_CP1251, (int)a.sess.file->encoding);
    ASSERT_EQ(0u, a.sess.file->escape_count);
    ASSERT_TRUE(a.msg[0] == 0);

    /* UTF-16 LE without a BOM: ASCII text with a zero high half */
    const char *ascii = "Log: startup complete; 12 items OK\n";
    size_t an = strlen(ascii);
    uint8_t wbuf[256];
    for (size_t i = 0; i < an; i++) {
        wbuf[2 * i] = (uint8_t)ascii[i];
        wbuf[2 * i + 1] = 0x00;
    }
    ASSERT_TRUE(tty_file_write_direct(td_path(&td, "log.txt", p, sizeof p),
                                      wbuf, 2 * an));
    ASSERT_TRUE(tty_app_load(&a, p));
    ASSERT_TRUE(a.sess.file != NULL);
    ASSERT_EQ((int)BRD_ENC_UTF16_LE, (int)a.sess.file->encoding);
    ASSERT_TRUE(a.msg[0] == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, RightEdgeCaretStaysVisible)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_step(&a);

    char text[101];
    memset(text, 'x', sizeof text - 1);
    text[sizeof text - 1] = 0;
    app_feed(&a, text);
    app_step(&a);

    app_feed(&a, "\x1b[H");       /* Home: back to column 0 */
    app_step(&a);

    char right[3 * 79 + 1];
    size_t n = 0;
    for (int i = 0; i < 79; i++) {
        memcpy(right + n, "\x1b[C", 3);
        n += 3;
    }
    right[n] = 0;
    app_feed(&a, right);
    app_step(&a);

    ASSERT_EQ(79, a.edit[0].view.caret_col);
    ASSERT_EQ(0, a.edit[0].view.h_scroll);

    tty_app_close(&a);
}

UTEST(TtyApp, OomNoticeOnTypingAndSilenceOnNoop)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    td_write(&td, "notes.txt", "abc\n");
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "notes.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    brd_doc_debug_set_budget(a.sess.doc, 64u * 1024 * 1024,
                             (uint64_t)flo_avail(a.pool));

    a.msg[0] = 0;
    app_feed(&a, "X");
    app_step(&a);
    ASSERT_TRUE(strstr(a.msg, "Not enough memory to complete the edit.")
                != NULL);

    a.msg[0] = 0;
    app_feed(&a, "\x7f");
    app_step(&a);
    ASSERT_TRUE(a.msg[0] == 0);

    brd_doc_debug_set_budget(a.sess.doc, 64u * 1024 * 1024, 0);
    brd_doc_debug_set_history_cap(a.sess.doc, 0);
    a.msg[0] = 0;
    app_feed(&a, "Y");
    app_step(&a);
    ASSERT_TRUE(strstr(a.msg, "Undo history limit reached; the edit was "
                              "not applied.") != NULL);

    tty_app_close(&a);
}

/* ── print ──────────────────────────────────────────────────────────── */

typedef struct {
    char argv[8][256];
    int  argc;
    int  exit_code;
    char out[256];
    bool spawn;
} LpFake;

static LpFake g_lp;

static void lp_reset(void)
{
    memset(&g_lp, 0, sizeof g_lp);
    g_lp.spawn = true;
}

static bool lp_exec(const char *const argv[], char *out, size_t cap,
                    int *exit_code)
{
    g_lp.argc = 0;
    for (int i = 0; argv[i] && g_lp.argc < 8; i++, g_lp.argc++)
        snprintf(g_lp.argv[g_lp.argc], sizeof g_lp.argv[0], "%s", argv[i]);
    if (!g_lp.spawn) return false;
    snprintf(out, cap, "%s", g_lp.out);
    *exit_code = g_lp.exit_code;
    return true;
}

UTEST(TtyApp, PrintSettingsPersist)
{
    FakeOps f;
    fake_init(&f);
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    char sub[300];
    td_path(&cfg, "bred4", sub, sizeof sub);
    ASSERT_TRUE(tty_file_make_dir(sub));
    td_write(&cfg, "bred4/settings.ini",
             "version=1\n[settings]\ntheme=dark\n"
             "[print]\nprint_syntax_colors=off\nprint_page_numbers=off\n"
             "print_font_pt=14\n");

    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_FALSE(a.settings_print_syntax);
    ASSERT_FALSE(a.settings_print_pn);
    ASSERT_EQ(14u, a.settings_print_pt);

    tty_keys_exec_action(&a, TTY_ACT_SETTINGS, 0, false);
    app_feed(&a, "\t\t");                             /* → Print page */
    app_feed(&a, "\r");                              /* Syntax Colors on */
    app_step(&a);
    ASSERT_TRUE(a.settings_print_syntax);
    app_feed(&a, "\x1b[B\r");                          /* Page numbers on */
    app_step(&a);
    ASSERT_TRUE(a.settings_print_pn);
    app_feed(&a, "\x1b[B\x1b[C");                      /* size 14 -> 15 */
    app_step(&a);
    ASSERT_EQ(15u, a.settings_print_pt);
    app_feed(&a, "\x1b[B\r");                          /* Paper -> Letter */
    app_step(&a);
    ASSERT_EQ(1u, a.settings_print_paper);
    app_feed(&a, "\x1b[B\r");                          /* landscape */
    app_step(&a);
    ASSERT_TRUE(a.settings_print_landscape);
    app_feed(&a, "\x1b");                              /* close + commit */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    char buf[768];
    ASSERT_TRUE(td_read(&cfg, "bred4/settings.ini", buf, sizeof buf));
    ASSERT_TRUE(strstr(buf, "[settings]") != NULL);
    ASSERT_TRUE(strstr(buf, "theme=dark") != NULL);
    ASSERT_TRUE(strstr(buf, "[print]") != NULL);
    ASSERT_TRUE(strstr(buf, "print_syntax_colors=1") != NULL);
    ASSERT_TRUE(strstr(buf, "print_page_numbers=1") != NULL);
    ASSERT_TRUE(strstr(buf, "print_font_pt=15") != NULL);
    ASSERT_TRUE(strstr(buf, "print_paper=Letter") != NULL);
    ASSERT_TRUE(strstr(buf, "print_orientation=landscape") != NULL);
    ASSERT_TRUE(strstr(buf, "print_margin_x_mm=20") != NULL);
    ASSERT_TRUE(strstr(buf, "print_margin_y_mm=15") != NULL);
    ASSERT_TRUE(strstr(buf, "[syntax]") != NULL);
    ASSERT_TRUE(strstr(buf, "syntax=1") != NULL);
    ASSERT_TRUE(strstr(buf, "diagnostics=1") != NULL);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, PrintMarginsSettingsAdjust)
{
    FakeOps f;
    fake_init(&f);
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    char sub[300];
    td_path(&cfg, "bred4", sub, sizeof sub);
    ASSERT_TRUE(tty_file_make_dir(sub));
    td_write(&cfg, "bred4/settings.ini",
             "version=1\n[settings]\ntheme=dark\n"
             "[print]\nprint_font_pt=12\n"
             "print_margin_x_mm=49\nprint_margin_y_mm=1\n");

    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_EQ(49u, a.settings_print_margin_x_mm);
    ASSERT_EQ(1u, a.settings_print_margin_y_mm);
    app_step(&a);

    tty_keys_exec_action(&a, TTY_ACT_SETTINGS, 0, false);
    app_feed(&a, "\t\t");                             /* → Print page */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SETTINGS, a.mode);
    ASSERT_TRUE(row_has(&a, 8, "Margin X"));
    ASSERT_TRUE(row_has(&a, 8, "49 mm"));

    app_feed(&a, "\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B");   /* → Margin X */
    app_step(&a);
    app_feed(&a, "\x1b[C\x1b[C");                    /* 49 → 50, clamp */
    app_step(&a);
    ASSERT_EQ(TTY_PRINT_MARGIN_MAX_MM, a.settings_print_margin_x_mm);
    app_feed(&a, "\x1b[B");                          /* → Margin Y */
    app_step(&a);
    app_feed(&a, "\x1b[D\x1b[D");                    /* 1 → 0, clamp */
    app_step(&a);
    ASSERT_EQ(0u, a.settings_print_margin_y_mm);
    app_feed(&a, " ");                               /* Space increments */
    app_step(&a);
    ASSERT_EQ(1u, a.settings_print_margin_y_mm);
    app_feed(&a, "\x1b");                            /* close + commit */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    char buf[768];
    ASSERT_TRUE(td_read(&cfg, "bred4/settings.ini", buf, sizeof buf));
    ASSERT_TRUE(strstr(buf, "[settings]") != NULL);
    ASSERT_TRUE(strstr(buf, "theme=dark") != NULL);
    ASSERT_TRUE(strstr(buf, "print_font_pt=12") != NULL);
    ASSERT_TRUE(strstr(buf, "print_margin_x_mm=50") != NULL);
    ASSERT_TRUE(strstr(buf, "print_margin_y_mm=1") != NULL);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, SettingsTypePageOverrides)
{
    FakeOps f;
    fake_init(&f);
    TempDir td, cfg;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&cfg));
    char sub[300];
    td_path(&cfg, "bred4", sub, sizeof sub);
    ASSERT_TRUE(tty_file_make_dir(sub));
    td_write(&td, "bad.txt", "{\"a\": }\n");
    td_write(&cfg, "bred4/settings.ini",
             "version=1\n[syntax]\nsyntax=1\ndiagnostics=1\n");

    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "bad.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    ASSERT_EQ(BRD_LANG_JSON, a.sess.lang);   /* the head sniffs as JSON */
    ASSERT_TRUE(brd_diag_count(a.sess.doc) > 0);

    tty_keys_exec_action(&a, TTY_ACT_SETTINGS, 0, false);
    app_step(&a);
    ASSERT_EQ(0, a.settings_page);
    app_feed(&a, "\t");
    app_step(&a);
    ASSERT_EQ(1, a.settings_page);
    ASSERT_TRUE(row_has(&a, 2, "Settings: Current type"));
    ASSERT_TRUE(row_has(&a, 3, "File type"));
    ASSERT_TRUE(row_has(&a, 3, "txt"));
    ASSERT_TRUE(row_has(&a, 4, "Syntax"));
    ASSERT_TRUE(row_has(&a, 4, "Auto"));
    ASSERT_TRUE(row_has(&a, 5, "Diagnostics"));
    ASSERT_TRUE(row_has(&a, 5, "Default"));

    app_feed(&a, "\x1b[B");                     /* → Syntax */
    app_step(&a);
    app_feed(&a, "\x1b[C");                     /* Auto → Off */
    app_step(&a);
    ASSERT_EQ(0, tty_session_type_syntax(&a));
    ASSERT_EQ(BRD_LANG_NONE, a.sess.lang);
    app_feed(&a, "\x1b[C");                     /* Off → JSON */
    app_step(&a);
    ASSERT_EQ(BRD_LANG_JSON, tty_session_type_syntax(&a));
    ASSERT_EQ(BRD_LANG_JSON, a.sess.lang);
    ASSERT_EQ(BRD_LANG_JSON, brd_lex_lang(a.sess.doc));
    ASSERT_TRUE(brd_diag_count(a.sess.doc) > 0);

    app_feed(&a, "\x1b[B");                     /* → Diagnostics */
    app_step(&a);
    app_feed(&a, "\x1b[C");                     /* Default → On */
    app_step(&a);
    ASSERT_EQ(1, tty_session_type_diag(&a));
    ASSERT_TRUE(brd_diag_count(a.sess.doc) > 0);
    app_feed(&a, "\x1b[C");                     /* On → Off */
    app_step(&a);
    ASSERT_EQ(2, tty_session_type_diag(&a));
    ASSERT_EQ(0u, brd_diag_count(a.sess.doc));

    app_feed(&a, "\x1b");                       /* close + commit */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    char buf[768];
    ASSERT_TRUE(td_read(&cfg, "bred4/settings.ini", buf, sizeof buf));
    ASSERT_TRUE(strstr(buf, "[syntax]") != NULL);
    ASSERT_TRUE(strstr(buf, "syntax=1") != NULL);
    ASSERT_TRUE(strstr(buf, "diagnostics=1") != NULL);
    ASSERT_TRUE(strstr(buf, "syntax.txt=1") != NULL);
    ASSERT_TRUE(strstr(buf, "diag.txt=2") != NULL);

    BrdTtyApp b;
    BrdTtyOps opsb = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &opsb));
    b.gutter = false;
    ASSERT_TRUE(tty_app_load(&b, td_path(&td, "bad.txt", (char[300]){0},
                                          300)));
    app_step(&b);
    ASSERT_EQ(1, tty_session_type_syntax(&b));
    ASSERT_EQ(2, tty_session_type_diag(&b));
    ASSERT_EQ(BRD_LANG_JSON, b.sess.lang);
    ASSERT_EQ(0u, brd_diag_count(b.sess.doc));
    tty_app_close(&b);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, IndentOverridesApplyAndPersist)
{
    FakeOps f;
    fake_init(&f);
    TempDir td, cfg;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&cfg));
    char sub[300];
    td_path(&cfg, "bred4", sub, sizeof sub);
    ASSERT_TRUE(tty_file_make_dir(sub));
    td_write(&td, "notes.txt", "plain\n");

    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "notes.txt", (char[300]){0},
                                         300)));
    BrdIndentPrefs in = tty_session_indent(&a);
    ASSERT_EQ(4, in.tab_size);
    ASSERT_EQ(BRD_INDENT_AUTO, in.mode);
    ASSERT_FALSE(in.vspace);

    tty_keys_exec_action(&a, TTY_ACT_SPLIT, 0, false);
    app_step(&a);
    ASSERT_TRUE(a.split);

    tty_keys_exec_action(&a, TTY_ACT_SETTINGS, 0, false);
    app_feed(&a, "\t");                        /* → Current type */
    app_feed(&a, "\x1b[B\x1b[B\x1b[B");        /* → Tab size */
    app_step(&a);
    ASSERT_TRUE(row_has(&a, 6, "Tab size"));
    ASSERT_TRUE(row_has(&a, 7, "Indent"));
    ASSERT_TRUE(row_has(&a, 8, "Virtual space"));
    app_feed(&a, "\x1b[C");                    /* 4 → 5 */
    app_step(&a);
    ASSERT_EQ(5, a.sess.doc->tab_size);
    ASSERT_EQ(5, tty_session_indent(&a).tab_size);

    app_feed(&a, "\x1b[B");                    /* → Indent */
    app_step(&a);
    app_feed(&a, "\x1b[C");                    /* Auto → Spaces */
    app_step(&a);
    ASSERT_EQ(BRD_INDENT_SPACES, a.sess.doc->indent_mode);
    app_feed(&a, "\x1b[C");                    /* Spaces → Tabs */
    app_step(&a);
    ASSERT_EQ(BRD_INDENT_TABS, a.sess.doc->indent_mode);
    app_feed(&a, "\x1b[C");                    /* Tabs → Auto (default) */
    app_step(&a);
    ASSERT_EQ(BRD_INDENT_AUTO, a.sess.doc->indent_mode);
    ASSERT_EQ(1, a.type_pref_count);
    ASSERT_EQ(5, a.type_prefs[0].tab_size);
    ASSERT_EQ(-1, a.type_prefs[0].indent);

    app_feed(&a, "\x1b[B");                    /* → Virtual space */
    app_step(&a);
    app_feed(&a, "\x1b[C");                    /* off → on */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.vspace);
    ASSERT_TRUE(a.edit[1].view.vspace);
    ASSERT_TRUE(tty_session_indent(&a).vspace);

    app_feed(&a, "\x1b");                      /* close + commit */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    char buf[768];
    ASSERT_TRUE(td_read(&cfg, "bred4/settings.ini", buf, sizeof buf));
    ASSERT_TRUE(strstr(buf, "[indent]") != NULL);
    ASSERT_TRUE(strstr(buf, "tab.txt=5") != NULL);
    ASSERT_TRUE(strstr(buf, "indent.txt=") == NULL);
    ASSERT_TRUE(strstr(buf, "vspace.txt=1") != NULL);

    BrdTtyApp b;
    BrdTtyOps opsb = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &opsb));
    b.gutter = false;
    ASSERT_TRUE(tty_app_load(&b, td_path(&td, "notes.txt", (char[300]){0},
                                          300)));
    BrdIndentPrefs bin = tty_session_indent(&b);
    ASSERT_EQ(5, bin.tab_size);
    ASSERT_EQ(BRD_INDENT_AUTO, bin.mode);
    ASSERT_TRUE(bin.vspace);
    ASSERT_EQ(5, b.sess.doc->tab_size);
    tty_app_close(&b);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, TabSizeRewrapsAndKeepsCaret)
{
    FakeOps f;
    fake_init(&f);
    TempDir td, cfg;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&cfg));
    td_write(&td, "tabs.txt", "\t\tx\n");

    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "tabs.txt", (char[300]){0},
                                         300)));
    ASSERT_TRUE(brd_edit_set_wrap(&a.edit[0], true, &a.vp[0]));
    app_step(&a);
    app_feed(&a, "\x1b[C\x1b[C");             /* caret after the two tabs */
    app_step(&a);
    ASSERT_EQ(0, a.edit[0].view.caret_row);
    ASSERT_EQ(2, a.edit[0].view.caret_col);

    BrdWrap *w = brd_edit_wrap(&a.edit[0]);
    ASSERT_EQ(4, brd_wrap_tab_size(w));
    tty_session_set_type_tab_size(&a, 8);
    ASSERT_EQ(8, a.sess.doc->tab_size);
    ASSERT_EQ(8, brd_wrap_tab_size(w));       /* the layout was re-tabbed */
    ASSERT_EQ(0, a.edit[0].view.caret_row);
    ASSERT_EQ(2, a.edit[0].view.caret_col);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, SettingsPreserveForeignSyntaxKeys)
{
    FakeOps f;
    fake_init(&f);
    TempDir td, cfg;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&cfg));
    char sub[300];
    td_path(&cfg, "bred4", sub, sizeof sub);
    ASSERT_TRUE(tty_file_make_dir(sub));
    td_write(&td, "readme.md", "# title\n");
    td_write(&cfg, "bred4/settings.ini",
             "version=1\n[settings]\ntheme=dark\n"
             "[syntax]\nsyntax=0\ndiagnostics=0\ndiag_tips=0\n"
             "syntax.md=5\ndiag.md=2\nsyntax.=9\ndiag.bad=9\n"
             "[diagnostics]\ndiagnostics=0\ntype.txt=off\n"
             "[print]\nprint_syntax_colors=1\nprint_page_numbers=0\n");

    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_FALSE(a.settings_syntax);
    ASSERT_FALSE(a.settings_diag);
    ASSERT_TRUE(a.settings_print_syntax);
    ASSERT_FALSE(a.settings_print_pn);
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "readme.md", (char[300]){0},
                                         300)));
    ASSERT_EQ(BRD_LANG_MD, a.sess.lang);   /* the type entry beats master */

    tty_keys_exec_action(&a, TTY_ACT_SETTINGS, 0, false);
    app_feed(&a, "\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B\r"); /* Syntax on */
    app_feed(&a, "\x1b[B\r");                          /* Diagnostics on */
    app_step(&a);
    ASSERT_TRUE(a.settings_syntax);
    ASSERT_TRUE(a.settings_diag);
    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    char buf[1024];
    ASSERT_TRUE(td_read(&cfg, "bred4/settings.ini", buf, sizeof buf));
    ASSERT_TRUE(strstr(buf, "theme=dark") != NULL);
    ASSERT_TRUE(strstr(buf, "diag_tips=0") != NULL);
    ASSERT_TRUE(strstr(buf, "syntax=1") != NULL);
    ASSERT_TRUE(strstr(buf, "diagnostics=1") != NULL);
    ASSERT_TRUE(strstr(buf, "syntax.md=5") != NULL);
    ASSERT_TRUE(strstr(buf, "diag.md=2") != NULL);
    ASSERT_TRUE(strstr(buf, "syntax.=") == NULL);
    ASSERT_TRUE(strstr(buf, "diag.bad=") == NULL);
    ASSERT_TRUE(strstr(buf, "type.txt=off") != NULL);   /* win keeps its key */
    ASSERT_TRUE(strstr(buf, "diagnostics=0") == NULL);
    int diag_keys = 0;
    for (const char *p = buf; (p = strstr(p, "diagnostics=")) != NULL; p++)
        diag_keys++;
    ASSERT_EQ(1, diag_keys);
    int headers = 0;
    for (const char *p = buf; (p = strstr(p, "[syntax]")) != NULL; p++)
        headers++;
    ASSERT_EQ(1, headers);

    BrdTtyApp b;
    BrdTtyOps opsb = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&b, &opsb));
    ASSERT_TRUE(b.settings_syntax);
    ASSERT_TRUE(b.settings_diag);
    ASSERT_TRUE(tty_app_load(&b, td_path(&td, "readme.md", (char[300]){0},
                                          300)));
    ASSERT_EQ(BRD_LANG_MD, b.sess.lang);
    ASSERT_EQ(2, tty_session_type_diag(&b));
    tty_app_close(&b);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, LanguageAndDiagPolicyPrecedence)
{
    FakeOps f;
    fake_init(&f);
    TempDir td, cfg;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&cfg));
    td_write(&td, "bad.json", "{\"a\": }\n");

    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "bad.json", (char[300]){0},
                                         300)));
    ASSERT_EQ(BRD_LANG_JSON, a.sess.lang);
    ASSERT_TRUE(brd_diag_count(a.sess.doc) > 0);

    a.settings_syntax = false;                 /* master beats auto */
    tty_session_apply_policy(&a);
    ASSERT_EQ(BRD_LANG_NONE, a.sess.lang);
    ASSERT_TRUE(brd_diag_count(a.sess.doc) > 0);   /* diag follows auto */

    tty_session_set_type_syntax(&a, 0);        /* type Off beats master */
    ASSERT_EQ(BRD_LANG_NONE, a.sess.lang);
    ASSERT_TRUE(brd_diag_count(a.sess.doc) > 0);
    tty_session_set_type_syntax(&a, BRD_LANG_JSON);  /* type beats master */
    ASSERT_EQ(BRD_LANG_JSON, a.sess.lang);

    tty_session_set_language(&a, 0);           /* per-file beats per-type */
    ASSERT_TRUE(a.sess.lang_manual);
    ASSERT_EQ(BRD_LANG_NONE, a.sess.lang);
    tty_session_set_language(&a, -1);          /* Auto falls back to type */
    ASSERT_FALSE(a.sess.lang_manual);
    ASSERT_EQ(BRD_LANG_JSON, a.sess.lang);

    tty_session_set_type_syntax(&a, -1);       /* no type: master off */
    ASSERT_EQ(BRD_LANG_NONE, a.sess.lang);
    a.settings_syntax = true;
    tty_session_apply_policy(&a);
    ASSERT_EQ(BRD_LANG_JSON, a.sess.lang);

    a.settings_diag = false;                   /* master off */
    tty_session_apply_policy(&a);
    ASSERT_EQ(0u, brd_diag_count(a.sess.doc));
    tty_session_set_type_diag(&a, 1);           /* type On beats master */
    ASSERT_TRUE(brd_diag_count(a.sess.doc) > 0);
    tty_session_set_type_diag(&a, 0);           /* Default follows master */
    ASSERT_EQ(0u, brd_diag_count(a.sess.doc));
    a.settings_diag = true;
    tty_session_apply_policy(&a);
    ASSERT_TRUE(brd_diag_count(a.sess.doc) > 0);
    tty_session_set_type_diag(&a, 2);           /* type Off beats master */
    ASSERT_EQ(0u, brd_diag_count(a.sess.doc));

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, PrintEmptyDocRejected)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    tty_keys_exec_action(&a, TTY_ACT_PRINT, 0, false);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strstr(a.msg, "document is empty") != NULL);
    tty_keys_exec_action(&a, TTY_ACT_PRINT_PDF, 0, false);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    tty_app_close(&a);
}

UTEST(TtyApp, PrintToPdfPrompt)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "hello");
    app_step(&a);

    tty_keys_exec_action(&a, TTY_ACT_PRINT_PDF, 0, false);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ(TTY_MB_PRINT_FILE, a.mb.kind);
    ASSERT_TRUE(strstr(a.mb.buf, "Untitled.pdf") != NULL);

    char path[400];
    snprintf(path, sizeof path, "%s/out.pdf", td.dir);
    for (int i = 0; i < 24; i++) app_feed(&a, "\x7f");
    app_feed(&a, path);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strstr(a.msg, "Print: saved") != NULL);

    FILE *fp = fopen(path, "rb");
    ASSERT_TRUE(fp != NULL);
    char head[9] = { 0 };
    size_t got = fp ? fread(head, 1, 8, fp) : 0;
    if (fp) fclose(fp);
    ASSERT_EQ(8u, got);
    ASSERT_TRUE(!memcmp(head, "%PDF-1.4", 8));
    unlink(path);

    tty_app_close(&a);
}

UTEST(TtyApp, PrintPromptFlow)
{
    FakeOps f;
    fake_init(&f);
    lp_reset();
    tty_print_exec_set_backend(lp_exec);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "hello");
    app_step(&a);

    snprintf(g_lp.out, sizeof g_lp.out,
             "system default destination: Office\n");
    tty_keys_exec_action(&a, TTY_ACT_PRINT, 0, false);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ(TTY_MB_PRINT, a.mb.kind);
    ASSERT_EQ(0, strcmp(a.mb.buf, "Office"));   /* lpstat prefill */

    app_feed(&a, "\r");         /* accept the printer */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ(TTY_MB_PRINT_PAGES, a.mb.kind);

    snprintf(g_lp.out, sizeof g_lp.out,
             "request id is Q-7 (1 file(s))\n");
    app_feed(&a, "1");          /* page 1 */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_EQ(0, strcmp(a.msg, "request id is Q-7 (1 file(s))"));
    ASSERT_EQ(8, g_lp.argc);
    ASSERT_EQ(0, strcmp(g_lp.argv[0], "lp"));
    ASSERT_EQ(0, strcmp(g_lp.argv[2], "Untitled"));
    ASSERT_EQ(0, strcmp(g_lp.argv[4], "Office"));
    ASSERT_EQ(0, strcmp(g_lp.argv[6], "media=A4"));

    tty_print_exec_set_backend(NULL);
    tty_app_close(&a);
}

UTEST(TtyApp, PrintBadRangeKeepsPrompt)
{
    FakeOps f;
    fake_init(&f);
    lp_reset();
    tty_print_exec_set_backend(lp_exec);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "hello");
    app_step(&a);

    tty_keys_exec_action(&a, TTY_ACT_PRINT, 0, false);   /* empty prefill */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MB_PRINT_PAGES, a.mb.kind);

    app_feed(&a, "x");
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ(TTY_MB_PRINT_PAGES, a.mb.kind);
    ASSERT_TRUE(strstr(a.msg, "print: bad page range") != NULL);

    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);

    tty_print_exec_set_backend(NULL);
    tty_app_close(&a);
}

/* ── path history (Open / Save As) ──────────────────────────────────── */

static void hist_seed(BrdTtyApp *a, const char *const *oldest_first, int n)
{
    tty_path_hist_free(&a->path_hist);
    tty_path_hist_init(&a->path_hist, tty_file_names_fold_case());
    for (int i = 0; i < n; i++)
        tty_path_hist_add(&a->path_hist, oldest_first[i]);
}

UTEST(TtyApp, OpenPathHistoryWalksLastDirAndHistory)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    static const char *hist[] = { "/old/one.txt", "/proj/two.txt" };
    hist_seed(&a, hist, 2);
    snprintf(a.path_last_dir, sizeof a.path_last_dir, "/work");

    app_feed(&a, "\x0f");                 /* Ctrl+O */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ((int)TTY_MB_OPEN, (int)a.mb.kind);
    ASSERT_EQ(0u, a.mb.len);

    app_feed(&a, "\x1b[A");               /* Up: the last dir */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/work/") == 0);
    ASSERT_TRUE(a.mb.hist_dir);
    ASSERT_FALSE(a.mb.hist_active);

    app_feed(&a, "\x1b[A");               /* Up: the newest entry */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/proj/two.txt") == 0);
    ASSERT_TRUE(a.mb.hist_active);
    ASSERT_EQ(0, a.mb.hist_sel);

    app_feed(&a, "\x1b[A");               /* Up: older */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/old/one.txt") == 0);
    ASSERT_EQ(1, a.mb.hist_sel);

    app_feed(&a, "\x1b[A");               /* the oldest: no wrap */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/old/one.txt") == 0);

    app_feed(&a, "\x1b[B");               /* Down: newer */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/proj/two.txt") == 0);
    ASSERT_EQ(0, a.mb.hist_sel);

    app_feed(&a, "\x1b[B");               /* Down: the last dir */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/work/") == 0);
    ASSERT_TRUE(a.mb.hist_dir);
    ASSERT_FALSE(a.mb.hist_active);

    app_feed(&a, "\x1b[B");               /* Down: the empty draft */
    app_step(&a);
    ASSERT_EQ(0u, a.mb.len);
    ASSERT_FALSE(a.mb.hist_dir);

    tty_app_close(&a);
}

UTEST(TtyApp, SaveAsPrefillIsNotAPrefix)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    static const char *hist[] = { "/else/a.txt", "/proj/b.txt" };
    hist_seed(&a, hist, 2);

    tty_minibuf_begin(&a, TTY_MB_SAVE_AS, "/doc/current.txt");
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);

    app_feed(&a, "\x1b[A");               /* the whole history, no filter */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/proj/b.txt") == 0);

    app_feed(&a, "\x1b[A");
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/else/a.txt") == 0);

    app_feed(&a, "\x1b[B");
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/proj/b.txt") == 0);

    app_feed(&a, "\x1b[B");               /* the prefilled draft returns */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/doc/current.txt") == 0);
    ASSERT_FALSE(a.mb.hist_active);

    tty_app_close(&a);
}

UTEST(TtyApp, SaveAsEmptyPrefillOffersLastDir)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    snprintf(a.path_last_dir, sizeof a.path_last_dir, "/work/");

    tty_minibuf_begin(&a, TTY_MB_SAVE_AS, "");
    app_feed(&a, "\x1b[A");
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/work/") == 0);   /* no doubled slash */
    ASSERT_TRUE(a.mb.hist_dir);

    app_feed(&a, "\x1b[B");
    app_step(&a);
    ASSERT_EQ(0u, a.mb.len);

    tty_app_close(&a);
}

UTEST(TtyApp, OpenPathHistoryPrefixSnapshot)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    static const char *hist[] = {
        "/else/c.txt", "/proj/a.txt", "/proj/b.txt"
    };
    hist_seed(&a, hist, 3);

    app_feed(&a, "\x0f");
    app_step(&a);
    app_feed(&a, "/proj/");
    app_step(&a);
    ASSERT_TRUE(a.mb.edited);

    app_feed(&a, "\x1b[A");               /* newest match */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/proj/b.txt") == 0);
    ASSERT_TRUE(strcmp(a.mb.hist_prefix, "/proj/") == 0);

    app_feed(&a, "\x1b[A");               /* the snapshot stays fixed */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/proj/a.txt") == 0);

    app_feed(&a, "\x1b[A");
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/proj/a.txt") == 0);

    app_feed(&a, "\x1b[B");
    app_step(&a);
    app_feed(&a, "\x1b[B");               /* the typed draft returns */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/proj/") == 0);
    ASSERT_FALSE(a.mb.hist_active);

    app_feed(&a, "\x1b[A");               /* walk again, then edit */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/proj/b.txt") == 0);
    app_feed(&a, "\x7f");                 /* Backspace resets the snapshot */
    app_step(&a);
    ASSERT_FALSE(a.mb.hist_active);
    ASSERT_TRUE(strcmp(a.mb.buf, "/proj/b.tx") == 0);

    app_feed(&a, "\x1b[A");               /* the edited prefix re-filters */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/proj/b.txt") == 0);
    ASSERT_TRUE(a.mb.hist_active);
    ASSERT_TRUE(strcmp(a.mb.hist_prefix, "/proj/b.tx") == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, PathHistoryCtrlAliases)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    static const char *hist[] = { "/old/a", "/new/b" };
    hist_seed(&a, hist, 2);

    app_feed(&a, "\x0f");
    app_step(&a);

    app_feed(&a, "\x10");                 /* Ctrl+P: Up */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/new/b") == 0);

    app_feed(&a, "\x10");                 /* Ctrl+P: older */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/old/a") == 0);

    app_feed(&a, "\x0e");                 /* Ctrl+N: newer */
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/new/b") == 0);

    app_feed(&a, "\x0e");                 /* Ctrl+N: the draft */
    app_step(&a);
    ASSERT_EQ(0u, a.mb.len);

    tty_app_close(&a);
}

UTEST(TtyApp, PrintPromptsKeepArrowsInert)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    static const char *hist[] = { "/old/a", "/new/b" };
    hist_seed(&a, hist, 2);
    snprintf(a.path_last_dir, sizeof a.path_last_dir, "/work");

    tty_minibuf_begin(&a, TTY_MB_PRINT_FILE, "/tmp/out.pdf");
    app_feed(&a, "\x1b[A");
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/tmp/out.pdf") == 0);
    app_feed(&a, "\x10");
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/tmp/out.pdf") == 0);
    app_feed(&a, "\x1b[B");
    app_step(&a);
    ASSERT_TRUE(strcmp(a.mb.buf, "/tmp/out.pdf") == 0);
    ASSERT_FALSE(a.mb.hist_active);

    tty_minibuf_begin(&a, TTY_MB_GOTO, "");
    app_feed(&a, "\x1b[A");
    app_step(&a);
    ASSERT_EQ(0u, a.mb.len);
    app_feed(&a, "\x10");
    app_step(&a);
    ASSERT_EQ(0u, a.mb.len);

    tty_minibuf_begin(&a, TTY_MB_PRINT_PAGES, "");
    app_feed(&a, "\x1b[A");
    app_step(&a);
    ASSERT_EQ(0u, a.mb.len);

    tty_app_close(&a);
}

UTEST(TtyApp, PathHistoryRecordsOnlySubmittedPaths)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    hist_seed(&a, NULL, 0);
    ASSERT_EQ(0u, a.path_hist.count);

    app_feed(&a, "\x0f");
    app_step(&a);
    app_feed(&a, "/no/such/file");
    app_step(&a);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_EQ(1u, a.path_hist.count);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&a.path_hist, 0),
                       "/no/such/file") == 0);

    app_feed(&a, "\x0f");
    app_step(&a);
    app_feed(&a, "/tmp/cancelled");
    app_step(&a);
    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_EQ(1u, a.path_hist.count);

    tty_app_close(&a);
}

UTEST(TtyApp, SaveAsRecordsSubmittedPath)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    hist_seed(&a, NULL, 0);

    char path[300];
    td_path(&td, "saved.txt", path, sizeof path);
    tty_minibuf_begin(&a, TTY_MB_SAVE_AS, "");
    app_feed(&a, path);
    app_step(&a);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    save_opts_accept(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(a.sess.has_path);
    ASSERT_EQ(1u, a.path_hist.count);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&a.path_hist, 0), path) == 0);
    char got[64];
    ASSERT_TRUE(td_read(&td, "saved.txt", got, sizeof got));
    ASSERT_EQ(0u, strlen(got));            /* the empty document saved */

    tty_app_close(&a);
}

/* ── paths.ini persistence ──────────────────────────────────────────── */

typedef struct {
    char keep[1024];
    bool had;
} CfgEnv;

static void cfg_begin(CfgEnv *e, TempDir *td)
{
    const char *old = getenv("XDG_CONFIG_HOME");
    e->had = old != NULL;
    e->keep[0] = 0;
    if (old) snprintf(e->keep, sizeof e->keep, "%s", old);
    setenv("XDG_CONFIG_HOME", td->dir, 1);
}

static void cfg_end(CfgEnv *e)
{
    if (e->had) setenv("XDG_CONFIG_HOME", e->keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, ViewTogglesPersistOnExit)
{
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    char sub[300];
    td_path(&cfg, "bred4", sub, sizeof sub);
    ASSERT_TRUE(tty_file_make_dir(sub));
    td_write(&cfg, "bred4/settings.ini",
             "version=1\n[settings]\ntheme=dark\n");
    CfgEnv env;
    cfg_begin(&env, &cfg);

    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_TRUE(a.gutter);
    ASSERT_FALSE(a.settings_dirty);

    app_feed(&a, "\x1b[20~\x1b[C\x1b[C\x1b[C\x1b[B\x1b[B\r");
    app_step(&a);
    ASSERT_FALSE(a.gutter);

    app_feed(&a, "\x1b[20~\x1b[C\x1b[C\x1b[C\r");
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.wrap);
    ASSERT_TRUE(a.edit[1].view.wrap);

    app_feed(&a, "\x1b[20~\x1b[C\x1b[C\x1b[C\x1b[B\r");
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.show_invisibles);
    ASSERT_TRUE(a.edit[1].view.show_invisibles);
    ASSERT_TRUE(a.settings_dirty);

    char buf[512];
    ASSERT_TRUE(td_read(&cfg, "bred4/settings.ini", buf, sizeof buf));
    ASSERT_TRUE(strstr(buf, "gutter=off") == NULL);

    tty_session_commit_exit(&a);
    ASSERT_FALSE(a.settings_dirty);
    ASSERT_TRUE(td_read(&cfg, "bred4/settings.ini", buf, sizeof buf));
    ASSERT_TRUE(strstr(buf, "version=1") != NULL);
    ASSERT_TRUE(strstr(buf, "[settings]") != NULL);
    ASSERT_TRUE(strstr(buf, "theme=dark") != NULL);
    ASSERT_TRUE(strstr(buf, "[tty]") != NULL);
    ASSERT_TRUE(strstr(buf, "gutter=off") != NULL);
    ASSERT_TRUE(strstr(buf, "wrap=on") != NULL);
    ASSERT_TRUE(strstr(buf, "invisibles=on") != NULL);
    tty_app_close(&a);

    FakeOps f2;
    fake_init(&f2);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f2);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    ASSERT_FALSE(b.gutter);
    ASSERT_TRUE(b.edit[0].view.wrap);
    ASSERT_TRUE(b.edit[1].view.wrap);
    ASSERT_TRUE(b.edit[0].view.show_invisibles);
    ASSERT_TRUE(b.edit[1].view.show_invisibles);
    tty_app_close(&b);

    cfg_end(&env);
}

UTEST(TtyApp, PathsIniRoundTrip)
{
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    CfgEnv env;
    cfg_begin(&env, &cfg);
    FakeOps f;
    fake_init(&f);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    static const char *hist[] = { "/old/a.txt", "/proj/b.txt" };
    hist_seed(&a, hist, 2);
    snprintf(a.path_last_dir, sizeof a.path_last_dir, "/work");
    tty_session_commit_paths(&a);
    tty_app_close(&a);

    FakeOps f2;
    fake_init(&f2);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f2);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    ASSERT_EQ(2u, b.path_hist.count);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&b.path_hist, 0),
                       "/proj/b.txt") == 0);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&b.path_hist, 1),
                       "/old/a.txt") == 0);
    ASSERT_TRUE(strcmp(b.path_last_dir, "/work") == 0);
    tty_app_close(&b);

    cfg_end(&env);
}

UTEST(TtyApp, PathsIniMergeLocalFirst)
{
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    CfgEnv env;
    cfg_begin(&env, &cfg);
    FakeOps f;
    fake_init(&f);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    static const char *disk[] = { "/disk/1", "/disk/2" };
    hist_seed(&a, disk, 2);
    snprintf(a.path_last_dir, sizeof a.path_last_dir, "/disk");
    tty_session_commit_paths(&a);
    tty_app_close(&a);

    FakeOps f2;
    fake_init(&f2);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f2);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    ASSERT_EQ(2u, b.path_hist.count);
    tty_path_hist_add(&b.path_hist, "/local/new");
    snprintf(b.path_last_dir, sizeof b.path_last_dir, "/local");
    tty_session_commit_paths(&b);
    tty_app_close(&b);

    FakeOps f3;
    fake_init(&f3);
    BrdTtyApp c;
    BrdTtyOps ops3 = fake_ops(&f3);
    ASSERT_TRUE(tty_app_init(&c, &ops3));
    ASSERT_EQ(3u, c.path_hist.count);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&c.path_hist, 0),
                       "/local/new") == 0);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&c.path_hist, 1),
                       "/disk/2") == 0);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&c.path_hist, 2),
                       "/disk/1") == 0);
    ASSERT_TRUE(strcmp(c.path_last_dir, "/local") == 0);
    tty_app_close(&c);

    cfg_end(&env);
}

UTEST(TtyApp, PathsIniMergeCapsAt32)
{
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    CfgEnv env;
    cfg_begin(&env, &cfg);
    FakeOps f;
    fake_init(&f);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    hist_seed(&a, NULL, 0);
    char item[32];
    for (int i = 0; i < 40; i++) {
        snprintf(item, sizeof item, "/d/%d", i);
        tty_path_hist_add(&a.path_hist, item);
    }
    tty_session_commit_paths(&a);
    tty_app_close(&a);

    FakeOps f2;
    fake_init(&f2);
    BrdTtyApp b;
    BrdTtyOps ops2 = fake_ops(&f2);
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    ASSERT_EQ(32u, b.path_hist.count);
    tty_path_hist_add(&b.path_hist, "/local/x");
    tty_session_commit_paths(&b);
    tty_app_close(&b);

    FakeOps f3;
    fake_init(&f3);
    BrdTtyApp c;
    BrdTtyOps ops3 = fake_ops(&f3);
    ASSERT_TRUE(tty_app_init(&c, &ops3));
    ASSERT_EQ(32u, c.path_hist.count);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&c.path_hist, 0),
                       "/local/x") == 0);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&c.path_hist, 31), "/d/9") == 0);
    tty_app_close(&c);

    cfg_end(&env);
}

UTEST(TtyApp, PathsIniSkipsCorruptLines)
{
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    CfgEnv env;
    cfg_begin(&env, &cfg);
    char dir[400], path[500];
    snprintf(dir, sizeof dir, "%s/bred4", cfg.dir);
    ASSERT_TRUE(tty_file_make_dir(dir));
    snprintf(path, sizeof path, "%s/paths.ini", dir);
    static const char *text =
        "version=1\n[paths]\nlast_dir=/good\n"
        "p=%2Fok%2Fpath\np=bad%zz\np=%00bad\np=/second\n";
    ASSERT_TRUE(tty_file_write_direct(path, (const uint8_t *)text,
                                      strlen(text)));

    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_EQ(2u, a.path_hist.count);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&a.path_hist, 0),
                       "/ok/path") == 0);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&a.path_hist, 1), "/second") == 0);
    ASSERT_TRUE(strcmp(a.path_last_dir, "/good") == 0);
    tty_app_close(&a);

    cfg_end(&env);
}

UTEST(TtyApp, PathsIniRejectsBadVersion)
{
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    CfgEnv env;
    cfg_begin(&env, &cfg);
    char dir[400], path[500];
    snprintf(dir, sizeof dir, "%s/bred4", cfg.dir);
    ASSERT_TRUE(tty_file_make_dir(dir));
    snprintf(path, sizeof path, "%s/paths.ini", dir);
    static const char *text = "version=2\n[paths]\np=/x\n";
    ASSERT_TRUE(tty_file_write_direct(path, (const uint8_t *)text,
                                      strlen(text)));

    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_EQ(0u, a.path_hist.count);
    ASSERT_EQ(0u, strlen(a.path_last_dir));
    tty_app_close(&a);

    cfg_end(&env);
}

UTEST(TtyApp, OpenAndSaveUpdateLastDir)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    char canon[400];
    ASSERT_TRUE(tty_file_canonical(td.dir, canon, sizeof canon));

    ASSERT_TRUE(td_write(&td, "doc.txt", "hello\n"));
    char path[300];
    td_path(&td, "doc.txt", path, sizeof path);
    ASSERT_TRUE(tty_app_load(&a, path));
    ASSERT_TRUE(strcmp(a.path_last_dir, canon) == 0);

    char save_path[300];
    td_path(&td, "saved.txt", save_path, sizeof save_path);
    tty_minibuf_begin(&a, TTY_MB_SAVE_AS, "");
    app_feed(&a, save_path);
    app_step(&a);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    save_opts_accept(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strcmp(a.path_last_dir, canon) == 0);

    tty_app_close(&a);
}

UTEST(TtyApp, PrintToPdfUpdatesLastDirButNotHistory)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    hist_seed(&a, NULL, 0);
    char canon[400];
    ASSERT_TRUE(tty_file_canonical(td.dir, canon, sizeof canon));

    app_feed(&a, "hello");
    app_step(&a);
    char pdf[300];
    td_path(&td, "out.pdf", pdf, sizeof pdf);
    tty_minibuf_begin(&a, TTY_MB_PRINT_FILE, pdf);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strcmp(a.path_last_dir, canon) == 0);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(pdf, &st));
    ASSERT_TRUE(st.exists);
    ASSERT_EQ(0u, a.path_hist.count);

    tty_app_close(&a);
}

UTEST(TtyApp, SettingsLockUnavailable)
{
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    char dir[1024];
    ASSERT_TRUE(tty_file_config_dir(dir, sizeof dir));
    ASSERT_TRUE(tty_file_make_dir(dir));
    char lockpath[1200];
    snprintf(lockpath, sizeof lockpath, "%s/state.lock", dir);
    ASSERT_EQ(0, mkdir(lockpath, 0755));

    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));

    a.msg[0] = 0;
    tty_session_commit_settings(&a);
    ASSERT_TRUE(strstr(a.msg, "lock") != NULL);

    /* the write still lands, unlocked */
    char path[1200];
    snprintf(path, sizeof path, "%s/settings.ini", dir);
    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(path, &bytes, &len, NULL, NULL));
    free(bytes);

    ASSERT_EQ(0, rmdir(lockpath));
    a.msg[0] = 0;
    tty_session_commit_settings(&a);
    ASSERT_TRUE(strstr(a.msg, "lock") == NULL);

    tty_app_close(&a);
    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

typedef struct {
    char container[1200];
} DeadContainer;

/* One dirty buffer snapshotted by a short-lived instance: the container
 * is left on disk unlocked, exactly like a crash. */
static bool make_dead_container(TempDir *td, const char *name,
                                const char *content, const char *edit,
                                uint64_t stamp, DeadContainer *out)
{
    /* isolate the store per test: the shared test dir would accumulate
     * containers and turn a single-container startup into a list */
    setenv("BRED4_RECOVERY_DIR", td->dir, 1);
    if (!td_write(td, name, content)) return false;
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp b;
    if (!tty_app_init(&b, &ops)) return false;
    char path[300];
    if (!tty_app_load(&b, td_path(td, name, path, sizeof path))) {
        tty_app_close(&b);
        return false;
    }
    tty_recovery_debug_set_timestamp(stamp);
    app_feed(&b, "\x1b[F");   /* End: the edit goes to the line end */
    app_feed(&b, edit);
    app_step(&b);
    f.now = 3000000;
    app_step(&b);
    tty_recovery_debug_set_timestamp(0);
    TtyFileStat st;
    bool ok = tty_file_stat_ex(b.rec.path, &st) && st.exists;
    if (out) snprintf(out->container, sizeof out->container, "%s",
                      b.rec.path);
    tty_app_close(&b);
    return ok;
}

UTEST(TtyApp, RecoveryDebounceWritesAndSaveDrops)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "hello"));
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    char path[300];
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", path, sizeof path)));

    app_feed(&a, "x");
    app_step(&a);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_FALSE(st.exists);

    f.now = 2000000;   /* 2 s: debounce not reached */
    app_step(&a);
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_FALSE(st.exists);

    f.now = 3000000;   /* 3 s after the edit */
    app_step(&a);
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);

    TtyRecoveryHeader h;
    ASSERT_EQ(TTY_REC_OK, tty_recovery_peek(a.rec.path, &h));
    ASSERT_TRUE(h.has_path);
    ASSERT_EQ(0, strcmp(h.path, a.sess.path));
    ASSERT_EQ(BRD_ENC_UTF8, h.encoding);
    ASSERT_TRUE(h.view.flags & BRD_VIEW_HAS_CARET);

    app_feed(&a, "\x13");   /* Ctrl+S */
    app_step(&a);
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_FALSE(st.exists);
    ASSERT_FALSE(tty_session_dirty(&a));
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryHardDeadlineWhileTyping)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "abc"));
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    char path[300];
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", path, sizeof path)));

    for (int i = 0; i < 8; i++) {
        app_feed(&a, "x");
        app_step(&a);
        f.now += 2000000;   /* type every 2 s: debounce keeps moving */
    }
    app_step(&a);           /* t = 16 s: the 15 s cap is behind us */
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);   /* the 15 s cap fired before a 3 s pause */
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryDropsOnUndoToClean)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "abc"));
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    char path[300];
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", path, sizeof path)));

    app_feed(&a, "x");
    app_step(&a);
    f.now = 3000000;
    app_step(&a);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);

    app_feed(&a, "\x1a");   /* Ctrl+Z back to the saved state */
    app_step(&a);
    app_step(&a);
    ASSERT_FALSE(tty_session_dirty(&a));
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_FALSE(st.exists);
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryPausesAboveLimitAndResumes)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char big[101];
    memset(big, 'a', 100);
    big[100] = 0;
    ASSERT_TRUE(td_write(&td, "big.txt", big));
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    char path[300];
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "big.txt", path, sizeof path)));

    tty_recovery_debug_set_limits(64, 128);
    app_feed(&a, "x");
    app_step(&a);
    f.now = 3000000;
    app_step(&a);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_FALSE(st.exists);
    ASSERT_TRUE(a.rec_paused16);
    ASSERT_TRUE(row_has(&a, TTY_ROWS - 1, "recovery paused"));

    app_feed(&a, "\x01");       /* Ctrl+A */
    app_feed(&a, "\x1b[3~");    /* Delete: the text shrinks below the cap */
    app_step(&a);
    f.now = 6000000;
    app_step(&a);
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);
    ASSERT_FALSE(a.rec_paused16);
    tty_recovery_debug_set_limits(16u << 20, 64u << 20);
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryWriteFailureRetries)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "abc"));
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    char path[300];
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", path, sizeof path)));

    ASSERT_EQ(0, chmod(a.rec.dir, 0500));
    app_feed(&a, "x");
    app_step(&a);
    f.now = 3000000;
    app_step(&a);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_FALSE(st.exists);
    ASSERT_TRUE(a.rec_write_failed);
    ASSERT_TRUE(row_has(&a, TTY_ROWS - 1, "recovery: write failed"));

    ASSERT_EQ(0, chmod(a.rec.dir, 0700));
    f.now = 6000000;   /* the retry deadline armed by the failed write */
    app_step(&a);
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);
    ASSERT_FALSE(a.rec_write_failed);
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryDropsOnInstallAndKeepsFields)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "one\ntwo"));
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    char path[300];
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", path, sizeof path)));

    a.sess.encoding = BRD_ENC_CP866;
    a.sess.eol_policy = BRD_EOL_CRLF;
    a.sess.lang = BRD_LANG_PYTHON;
    a.sess.lang_manual = true;
    app_feed(&a, "\x1b[B");   /* move to line 2: the view lands in the header */
    app_feed(&a, "x");
    app_step(&a);
    f.now = 3000000;
    app_step(&a);

    TtyRecoveryHeader h;
    ASSERT_EQ(TTY_REC_OK, tty_recovery_peek(a.rec.path, &h));
    ASSERT_EQ(BRD_ENC_CP866, h.encoding);
    ASSERT_EQ(BRD_EOL_CRLF, h.eol_policy);
    ASSERT_EQ(BRD_LANG_PYTHON, h.lang);
    ASSERT_TRUE(h.lang_manual);
    ASSERT_EQ(1, h.view.caret_row);

    tty_session_install_new(&a);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_FALSE(st.exists);
    tty_app_close(&a);
}

UTEST(TtyApp, RecoverySignalFlushesWithoutPrompt)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "abc"));
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    char path[300];
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", path, sizeof path)));

    app_feed(&a, "x");
    app_step(&a);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_FALSE(st.exists);

    ASSERT_EQ(0, raise(SIGTERM));
    app_step(&a);
    ASSERT_TRUE(a.quit);
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);
    TtyRecoveryHeader h;
    ASSERT_EQ(TTY_REC_OK, tty_recovery_peek(a.rec.path, &h));
    ASSERT_EQ(0, strcmp(h.path, a.sess.path));
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryEofFlushesWithoutPrompt)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "abc"));
    FakeOps f;
    fake_init(&f);
    f.wait_rc = -1;   /* stdin closed */
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    char path[300];
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", path, sizeof path)));

    app_feed(&a, "x");
    app_step(&a);
    ASSERT_TRUE(a.quit);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);
    tty_app_close(&a);
}

UTEST(TtyApp, RecoverySuspendLimitReportsAfterResume)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char big[101];
    memset(big, 'a', 100);
    big[100] = 0;
    ASSERT_TRUE(td_write(&td, "big.txt", big));
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    char path[300];
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "big.txt", path, sizeof path)));
    app_feed(&a, "x");
    app_step(&a);

    tty_recovery_debug_set_limits(16u << 20, 50);
    ASSERT_FALSE(tty_recovery_flush(&a, TTY_REC_FLUSH_SUSPEND));
    ASSERT_TRUE(a.rec_suspend_failed);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_FALSE(st.exists);

    tty_recovery_after_resume(&a);
    app_step(&a);
    ASSERT_TRUE(row_has(&a, TTY_ROWS - 1, "recovery: write failed"));
    tty_recovery_debug_set_limits(16u << 20, 64u << 20);
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryStartupSingleRestores)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    DeadContainer dc;
    ASSERT_TRUE(make_dead_container(&td, "doc.txt", "hello", "!", 1000, &dc));

    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_EQ(TTY_REC_START_PROMPT, tty_recovery_startup_prepare(&a, NULL));
    ASSERT_TRUE(a.rec_prompt.active);
    ASSERT_EQ(TTY_REC_PROMPT_SINGLE, a.rec_prompt.kind);
    ASSERT_EQ(3, a.rec_prompt.button_count);
    tty_recovery_startup_begin(&a);
    ASSERT_EQ(TTY_MODE_REC_PROMPT, a.mode);

    app_feed(&a, "\r");   /* the default button is Restore */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(a.sess.has_path);
    char path[300], canon[300];
    ASSERT_TRUE(tty_file_canonical(td_path(&td, "doc.txt", path, sizeof path),
                                   canon, sizeof canon));
    ASSERT_EQ(0, strcmp(a.sess.path, canon));
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(6u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "hello!", 6));
    ASSERT_TRUE(tty_session_dirty(&a));
    ASSERT_FALSE(a.rec_paused16);

    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(dc.container, &st));
    ASSERT_FALSE(st.exists);
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryStartupNotNowKeepsContainer)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    DeadContainer dc;
    ASSERT_TRUE(make_dead_container(&td, "doc.txt", "hello", "!", 1000, &dc));
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_EQ(TTY_REC_START_PROMPT, tty_recovery_startup_prepare(&a, NULL));
    tty_recovery_startup_begin(&a);
    app_feed(&a, "\x1b");   /* Esc = Not now */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_FALSE(a.sess.has_path);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(dc.container, &st));
    ASSERT_TRUE(st.exists);
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryStartupDiscardDeletesContainer)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    DeadContainer dc;
    ASSERT_TRUE(make_dead_container(&td, "doc.txt", "hello", "!", 1000, &dc));
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_EQ(TTY_REC_START_PROMPT, tty_recovery_startup_prepare(&a, NULL));
    tty_recovery_startup_begin(&a);
    app_feed(&a, "\x1b[C");   /* Right: Discard */
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(dc.container, &st));
    ASSERT_FALSE(st.exists);
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryRequestedPathMatchAndDiverged)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char path[300];
    td_path(&td, "doc.txt", path, sizeof path);
    DeadContainer dc;
    ASSERT_TRUE(make_dead_container(&td, "doc.txt", "hello", "!", 5000, &dc));

    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_EQ(TTY_REC_START_PROMPT, tty_recovery_startup_prepare(&a, path));
    ASSERT_TRUE(a.rec_prompt.active);
    ASSERT_EQ(TTY_REC_PROMPT_MATCH, a.rec_prompt.kind);
    ASSERT_TRUE(a.rec_prompt.disk_exists);
    ASSERT_EQ(3, a.rec_prompt.button_count);
    tty_recovery_startup_begin(&a);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(a.sess.has_path);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(dc.container, &st));
    ASSERT_FALSE(st.exists);
    tty_recovery_drop(&a);   /* the test's restored buffer is not kept */
    tty_app_close(&a);

    /* the file changed after the snapshot: Open from Disk wins */
    DeadContainer dc2;
    ASSERT_TRUE(make_dead_container(&td, "doc.txt", "hello", "?", 6000,
                                    &dc2));
    ASSERT_TRUE(td_write(&td, "doc.txt", "different"));
    FakeOps f2;
    fake_init(&f2);
    BrdTtyOps ops2 = fake_ops(&f2);
    BrdTtyApp b;
    ASSERT_TRUE(tty_app_init(&b, &ops2));
    ASSERT_EQ(TTY_REC_START_PROMPT, tty_recovery_startup_prepare(&b, path));
    ASSERT_EQ(TTY_REC_PROMPT_DIVERGED, b.rec_prompt.kind);
    ASSERT_TRUE(b.rec_prompt.disk_exists);
    ASSERT_EQ(3, b.rec_prompt.button_count);
    tty_recovery_startup_begin(&b);
    app_feed(&b, "\x1b[C");   /* Open from Disk */
    app_feed(&b, "\r");
    app_step(&b);
    ASSERT_EQ(TTY_MODE_NONE, b.mode);
    BrdLineBytes lb = brd_doc_line_bytes(b.sess.doc, 0);
    ASSERT_EQ(9u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "different", 9));
    ASSERT_TRUE(tty_file_stat_ex(dc2.container, &st));
    ASSERT_FALSE(st.exists);
    tty_app_close(&b);
}

UTEST(TtyApp, RecoveryRequestedPathMissingHidesDisk)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char path[300];
    td_path(&td, "gone.txt", path, sizeof path);
    DeadContainer dc;
    ASSERT_TRUE(make_dead_container(&td, "gone.txt", "hello", "!", 7000,
                                    &dc));
    ASSERT_TRUE(tty_file_remove(path));

    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_EQ(TTY_REC_START_PROMPT, tty_recovery_startup_prepare(&a, path));
    ASSERT_EQ(TTY_REC_PROMPT_DIVERGED, a.rec_prompt.kind);
    ASSERT_FALSE(a.rec_prompt.disk_exists);
    ASSERT_EQ(2, a.rec_prompt.button_count);
    tty_recovery_startup_begin(&a);
    app_feed(&a, "\x1b");   /* Esc = Cancel */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(dc.container, &st));
    ASSERT_TRUE(st.exists);
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryListRestoresNewestAndDeletes)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    DeadContainer older, newer;
    ASSERT_TRUE(make_dead_container(&td, "a.txt", "aaa", "1", 1000, &older));
    ASSERT_TRUE(make_dead_container(&td, "b.txt", "bbb", "2", 2000, &newer));

    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_EQ(TTY_REC_START_LIST, tty_recovery_startup_prepare(&a, NULL));
    ASSERT_EQ(2, a.rec_list.count);
    ASSERT_EQ(0, a.rec_list.sel);
    ASSERT_EQ(2000ull, a.rec_list.items[0].hdr.timestamp);
    tty_recovery_startup_begin(&a);
    ASSERT_EQ(TTY_MODE_REC_LIST, a.mode);
    app_step(&a);
    ASSERT_TRUE(row_has(&a, 2, "Recovery"));
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(4u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "bbb2", 4));
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(newer.container, &st));
    ASSERT_FALSE(st.exists);
    ASSERT_TRUE(tty_file_stat_ex(older.container, &st));
    ASSERT_TRUE(st.exists);
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryListDeleteNeedsConfirm)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    DeadContainer older, newer;
    ASSERT_TRUE(make_dead_container(&td, "a.txt", "aaa", "1", 1000, &older));
    ASSERT_TRUE(make_dead_container(&td, "b.txt", "bbb", "2", 2000, &newer));
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_EQ(TTY_REC_START_LIST, tty_recovery_startup_prepare(&a, NULL));
    tty_recovery_startup_begin(&a);

    app_feed(&a, "d");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ(TTY_CONFIRM_RECOVERY_DELETE, a.confirm_goal);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_REC_LIST, a.mode);
    ASSERT_EQ(1, a.rec_list.count);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(newer.container, &st));
    ASSERT_FALSE(st.exists);
    ASSERT_TRUE(tty_file_stat_ex(older.container, &st));
    ASSERT_TRUE(st.exists);

    app_feed(&a, "\x1b");   /* Not now: the second container stays */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(tty_file_stat_ex(older.container, &st));
    ASSERT_TRUE(st.exists);
    tty_app_close(&a);
}

UTEST(TtyApp, ModalInlineTextKeys)
{
    FakeOps f;
    fake_init(&f);
    TempDir cfg;
    ASSERT_TRUE(td_make(&cfg));
    const char *ox = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (ox) snprintf(keep, sizeof keep, "%s", ox);
    setenv("XDG_CONFIG_HOME", cfg.dir, 1);

    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    app_feed(&a, "\x1b\r");          /* Settings */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SETTINGS, a.mode);
    app_feed(&a, "\x1b[32u");        /* CSI 32u = space */
    app_step(&a);
    ASSERT_TRUE(a.edit[0].view.wrap);
    ASSERT_TRUE(a.edit[1].view.wrap);
    tty_app_close(&a);

    fake_init(&f);
    ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    tty_save_opts_begin(&a, "/tmp/bred4-inline.pdf", false);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    app_feed(&a, "\x1b[B");          /* BOM row */
    app_step(&a);
    ASSERT_EQ(1, a.save_opts.row);
    bool bom0 = a.save_opts.bom;
    app_feed(&a, "\x1b[27;1;32~");   /* modifyOtherKeys space */
    app_step(&a);
    ASSERT_EQ(!bom0, a.save_opts.bom);
    tty_app_close(&a);

    TempDir td;
    ASSERT_TRUE(td_make(&td));
    DeadContainer dc;
    ASSERT_TRUE(make_dead_container(&td, "doc.txt", "hello", "!", 1000, &dc));
    fake_init(&f);
    ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_EQ(TTY_REC_START_PROMPT, tty_recovery_startup_prepare(&a, NULL));
    tty_recovery_startup_begin(&a);
    ASSERT_EQ(TTY_MODE_REC_PROMPT, a.mode);
    app_feed(&a, "\x1b[32u");        /* space activates Restore */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(6u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "hello!", 6));
    tty_app_close(&a);

    TempDir td2;
    ASSERT_TRUE(td_make(&td2));
    DeadContainer older, newer;
    ASSERT_TRUE(make_dead_container(&td2, "a.txt", "aaa", "1", 1000, &older));
    ASSERT_TRUE(make_dead_container(&td2, "b.txt", "bbb", "2", 2000, &newer));
    fake_init(&f);
    ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_EQ(TTY_REC_START_LIST, tty_recovery_startup_prepare(&a, NULL));
    tty_recovery_startup_begin(&a);
    ASSERT_EQ(TTY_MODE_REC_LIST, a.mode);
    app_feed(&a, "\x1b[100u");       /* CSI 100u = d */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ(TTY_CONFIRM_RECOVERY_DELETE, a.confirm_goal);
    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_REC_LIST, a.mode);
    tty_app_close(&a);

    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyApp, RecoveryInAppOpenOffersContainer)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "current.txt", "current"));
    DeadContainer dc;
    ASSERT_TRUE(make_dead_container(&td, "other.txt", "other", "!", 9000,
                                    &dc));

    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    char current[300];
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "current.txt", current,
                                         sizeof current)));
    char other[300];
    td_path(&td, "other.txt", other, sizeof other);
    tty_recovery_open_request(&a, other, BRD_ENC_AUTO);
    ASSERT_EQ(TTY_MODE_REC_PROMPT, a.mode);
    ASSERT_TRUE(a.rec_prompt.in_app);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(6u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "other!", 6));
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(dc.container, &st));
    ASSERT_FALSE(st.exists);
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryRestoresEncodingLanguageView)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    setenv("BRED4_RECOVERY_DIR", td.dir, 1);
    ASSERT_TRUE(td_write(&td, "doc.txt", "one\ntwo"));
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp b;
    ASSERT_TRUE(tty_app_init(&b, &ops));
    char path[300];
    ASSERT_TRUE(tty_app_load(&b, td_path(&td, "doc.txt", path, sizeof path)));
    b.sess.encoding = BRD_ENC_CP866;
    b.sess.eol_policy = BRD_EOL_CRLF;
    b.sess.lang = BRD_LANG_PYTHON;
    b.sess.lang_manual = true;
    tty_recovery_debug_set_timestamp(4242);
    app_feed(&b, "\x1b[B");   /* line 2 */
    app_feed(&b, "x");
    app_step(&b);
    f.now = 3000000;
    app_step(&b);
    tty_recovery_debug_set_timestamp(0);
    tty_app_close(&b);

    FakeOps f2;
    fake_init(&f2);
    BrdTtyOps ops2 = fake_ops(&f2);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops2));
    ASSERT_EQ(TTY_REC_START_PROMPT, tty_recovery_startup_prepare(&a, NULL));
    tty_recovery_startup_begin(&a);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_EQ(BRD_ENC_CP866, a.sess.encoding);
    ASSERT_EQ(BRD_EOL_CRLF, a.sess.eol_policy);
    ASSERT_EQ(BRD_LANG_PYTHON, a.sess.lang);
    ASSERT_TRUE(a.sess.lang_manual);
    ASSERT_EQ(1, a.edit[0].view.caret_row);
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryMenuProbeAndList)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    setenv("BRED4_RECOVERY_DIR", td.dir, 1);
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));

    tty_menu_toggle(&a);
    ASSERT_TRUE(a.rec_avail == false);
    tty_menu_toggle(&a);

    DeadContainer dc;
    ASSERT_TRUE(make_dead_container(&td, "other.txt", "other", "!", 1000,
                                    &dc));
    tty_menu_toggle(&a);
    ASSERT_TRUE(a.rec_avail);
    app_step(&a);
    ASSERT_TRUE(row_has(&a, 4, "Recovery..."));   /* New/Open/Open Recent */
    tty_menu_toggle(&a);

    tty_keys_exec_action(&a, TTY_ACT_RECOVERY, 0, false);
    ASSERT_EQ(TTY_MODE_REC_LIST, a.mode);
    ASSERT_EQ(1, a.rec_list.count);
    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    tty_app_close(&a);
}

UTEST(TtyApp, RecoveryMenuDirtyConfirm)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    setenv("BRED4_RECOVERY_DIR", td.dir, 1);
    ASSERT_TRUE(td_write(&td, "current.txt", "current"));
    FakeOps f;
    fake_init(&f);
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    char current[300];
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "current.txt", current,
                                         sizeof current)));
    app_feed(&a, "x");   /* the caret is at 0: "xcurrent" */
    app_step(&a);
    DeadContainer dc;
    ASSERT_TRUE(make_dead_container(&td, "other.txt", "other", "!", 2000,
                                    &dc));

    tty_keys_exec_action(&a, TTY_ACT_RECOVERY, 0, false);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ(TTY_CONFIRM_RECOVERY_OPEN, a.confirm_goal);
    app_feed(&a, "n");   /* discard the local edit, then show the list */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_REC_LIST, a.mode);
    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(tty_session_dirty(&a));   /* the buffer is still there */

    tty_keys_exec_action(&a, TTY_ACT_RECOVERY, 0, false);
    app_feed(&a, "y");   /* save first, then show the list */
    app_step(&a);
    ASSERT_FALSE(tty_session_dirty(&a));
    ASSERT_EQ(TTY_MODE_REC_LIST, a.mode);
    char saved[300];
    ASSERT_TRUE(td_read(&td, "current.txt", saved, sizeof saved));
    ASSERT_EQ(0, strcmp(saved, "xcurrent"));
    app_feed(&a, "\x1b");
    app_step(&a);
    tty_app_close(&a);
}

typedef struct {
    TtyElevPre pre;
    TtyElevResult result;
    int run_calls;
    char canon[4096];
    char requested[4096];
    size_t last_len;
    uint32_t err_no;
    TtyFileIdent final_ident;
    uint64_t *clock;
    uint64_t advance_us;
} FakeElev;

static TtyElevPre fe_preflight(void *ud, const char *path, char *canon,
                               size_t cap)
{
    FakeElev *fe = (FakeElev *)ud;
    if (fe->pre != TTY_ELEV_PRE_OK && fe->pre != TTY_ELEV_PRE_NOT_ELIGIBLE)
        return fe->pre;
    if (fe->pre == TTY_ELEV_PRE_NOT_ELIGIBLE) return fe->pre;
    snprintf(canon, cap, "%s", path);
    return TTY_ELEV_PRE_OK;
}

static void fe_run(void *ud, const char *canonical, const char *requested,
                   const uint8_t *bytes, size_t len, TtyElevOutcome *out)
{
    FakeElev *fe = (FakeElev *)ud;
    (void)bytes;
    fe->run_calls++;
    if (fe->clock) *fe->clock += fe->advance_us;
    snprintf(fe->canon, sizeof fe->canon, "%s", canonical);
    snprintf(fe->requested, sizeof fe->requested, "%s",
             requested ? requested : "");
    fe->last_len = len;
    memset(out, 0, sizeof *out);
    out->result = fe->result;
    out->pre = TTY_ELEV_PRE_OK;
    out->err_no = fe->err_no;
    out->final_ident = fe->final_ident;
}

static void fe_install(FakeElev *fe, TtyElevPre pre, TtyElevResult res)
{
    memset(fe, 0, sizeof *fe);
    fe->pre = pre;
    fe->result = res;
    TtyElevBackend b = { fe_preflight, fe_run, fe };
    tty_elevate_set_backend(&b);
}

static void fe_uninstall(void)
{
    tty_elevate_set_backend(NULL);
}

UTEST(TtyApp, ElevateConfirmNoCancelAndPreflightRefusal)
{
    FakeElev fe;
    fe_install(&fe, TTY_ELEV_PRE_OK, TTY_ELEV_RES_OK);
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "start\n"));
    ASSERT_EQ(0, chmod(td.dir, 0555));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    app_feed(&a, "X");
    app_step(&a);

    app_feed(&a, "\x13");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ((int)TTY_CONFIRM_ELEVATE, (int)a.confirm_goal);
    ASSERT_TRUE(a.elev.active);
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1,
                        "Save with administrator rights? [y/N]"));
    ASSERT_EQ(0, fe.run_calls);

    app_feed(&a, "\r");     /* Enter is No for the elevation dialog */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_FALSE(a.elev.active);
    ASSERT_EQ(0, fe.run_calls);
    ASSERT_TRUE(tty_session_dirty(&a));
    ASSERT_TRUE(strstr(a.msg, "Save cancelled") != NULL);
    char buf[64];
    ASSERT_TRUE(td_read(&td, "doc.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "start\n") == 0);

    app_feed(&a, "\x13");
    app_step(&a);
    ASSERT_EQ((int)TTY_CONFIRM_ELEVATE, (int)a.confirm_goal);
    app_feed(&a, "\x1b");   /* Esc is No too */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(strstr(a.msg, "Save cancelled") != NULL);
    ASSERT_TRUE(tty_session_dirty(&a));

    tty_app_close(&a);

    fe_install(&fe, TTY_ELEV_PRE_HARDLINK, TTY_ELEV_RES_OK);
    fake_init(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    app_feed(&a, "Y");
    app_step(&a);
    app_feed(&a, "\x13");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_FALSE(a.elev.active);
    ASSERT_EQ(0, fe.run_calls);
    ASSERT_TRUE(strstr(a.msg, "multiple hard links") != NULL);
    ASSERT_TRUE(tty_session_dirty(&a));
    tty_app_close(&a);
    ASSERT_EQ(0, chmod(td.dir, 0755));
    fe_uninstall();
}

UTEST(TtyApp, ElevateYesCommitsAndQuitResumes)
{
    FakeElev fe;
    fe_install(&fe, TTY_ELEV_PRE_OK, TTY_ELEV_RES_OK);
    fe.final_ident.size = 7;
    fe.final_ident.mtime_ns = 123456789;
    fe.final_ident.mode = 0100644;
    fe.final_ident.nlink = 1;
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "start\n"));
    ASSERT_EQ(0, chmod(td.dir, 0555));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    app_feed(&a, "X");
    app_step(&a);
    app_feed(&a, "\x13");
    app_step(&a);
    ASSERT_EQ((int)TTY_CONFIRM_ELEVATE, (int)a.confirm_goal);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(1, fe.run_calls);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_FALSE(tty_session_dirty(&a));
    ASSERT_EQ(7u, a.sess.disk.size);
    ASSERT_EQ(123456789u, (unsigned)a.sess.disk.mtime_ns);
    ASSERT_EQ(7u, (unsigned)fe.last_len);
    ASSERT_EQ(0, (int)(a.msg[0] != 0));
    /* the fake elevated writer does not touch the real file: make the
     * disk baseline match the simulated committed result */
    ASSERT_TRUE(td_write(&td, "doc.txt", "Xstart\n"));
    ASSERT_TRUE(tty_file_stat_ex(td_path(&td, "doc.txt", (char[300]){0},
                                         300), &a.sess.disk));

    /* dirty quit resumes its goal after a committed elevated save */
    app_feed(&a, "Q");
    app_step(&a);
    app_feed(&a, "\x11");
    app_step(&a);
    ASSERT_EQ((int)TTY_CONFIRM_QUIT, (int)a.confirm_goal);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ((int)TTY_CONFIRM_ELEVATE, (int)a.confirm_goal);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(2, fe.run_calls);
    ASSERT_TRUE(a.quit);
    tty_app_close(&a);
    ASSERT_EQ(0, chmod(td.dir, 0755));
    fe_uninstall();
}

UTEST(TtyApp, ElevateChangedAndUnverifiedMessages)
{
    FakeElev fe;
    fe_install(&fe, TTY_ELEV_PRE_OK, TTY_ELEV_RES_CHANGED);
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "start\n"));
    ASSERT_EQ(0, chmod(td.dir, 0555));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    app_feed(&a, "C");
    app_step(&a);
    app_feed(&a, "\x13");
    app_step(&a);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(tty_session_dirty(&a));
    ASSERT_TRUE(strstr(a.msg, "changed on disk") != NULL);

    fe.result = TTY_ELEV_RES_UNVERIFIED;
    fe.final_ident.size = 6;
    fe.final_ident.mtime_ns = 42;
    fe.final_ident.mode = 0100644;
    fe.final_ident.nlink = 1;
    app_feed(&a, "\x13");
    app_step(&a);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_FALSE(tty_session_dirty(&a));
    ASSERT_TRUE(strstr(a.msg, "Saved (elevated; verified by child)") != NULL);
    tty_app_close(&a);
    ASSERT_EQ(0, chmod(td.dir, 0755));
    fe_uninstall();
}

UTEST(TtyApp, ElevateNoticeSurvivesLongSudo)
{
    FakeElev fe;
    fe_install(&fe, TTY_ELEV_PRE_OK, TTY_ELEV_RES_CHANGED);
    FakeOps f;
    fake_init(&f);
    fe.clock = &f.now;
    fe.advance_us = 60ull * 1000000ull;
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "start\n"));
    ASSERT_EQ(0, chmod(td.dir, 0555));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    app_feed(&a, "C");
    app_step(&a);
    app_feed(&a, "\x13");
    app_step(&a);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_TRUE(strstr(a.msg, "changed on disk") != NULL);
    app_step(&a);
    ASSERT_TRUE(strstr(a.msg, "changed on disk") != NULL);
    f.now += TTY_MSG_HOLD_US + 1000u;
    app_step(&a);
    ASSERT_EQ(0, a.msg[0]);
    tty_app_close(&a);
    ASSERT_EQ(0, chmod(td.dir, 0755));
    fe_uninstall();
}

UTEST(TtyApp, ElevateSaveAsKeepsCommittedPathUntilConfirm)
{
    FakeElev fe;
    fe_install(&fe, TTY_ELEV_PRE_OK, TTY_ELEV_RES_OK);
    FakeOps f;
    fake_init(&f);
    TempDir src;
    TempDir ro;
    TempDir rec;
    ASSERT_TRUE(td_make(&src));
    ASSERT_TRUE(td_make(&ro));
    ASSERT_TRUE(td_make(&rec));
    ASSERT_TRUE(td_write(&src, "orig.txt", "start\n"));
    ASSERT_TRUE(td_write(&ro, "target.txt", "old\n"));
    ASSERT_EQ(0, chmod(ro.dir, 0555));
    char orig[300], target[300];
    td_path(&src, "orig.txt", orig, sizeof orig);
    td_path(&ro, "target.txt", target, sizeof target);
    char *orig_want = realpath(orig, NULL); /* macOS: /var -> /private/var */
    ASSERT_TRUE(orig_want != NULL);
    RecEnv env;
    rec_env_begin(&env, &rec);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, orig));
    app_step(&a);
    app_feed(&a, "Z");
    app_step(&a);
    tty_minibuf_begin(&a, TTY_MB_SAVE_AS, target);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_TRUE(a.confirm_target);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    save_opts_accept(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ((int)TTY_CONFIRM_ELEVATE, (int)a.confirm_goal);
    ASSERT_TRUE(a.elev.active);
    ASSERT_EQ(0, strcmp(a.elev.pending_path, target));
    ASSERT_EQ(0, strcmp(a.elev.requested, target));
    ASSERT_EQ(0, strcmp(a.sess.path, orig_want));

    ASSERT_TRUE(tty_recovery_flush(&a, TTY_REC_FLUSH_SIGNAL));
    TtyRecoveryHeader h;
    ASSERT_EQ(TTY_REC_OK, tty_recovery_peek(a.rec.path, &h));
    ASSERT_TRUE(h.has_path);
    ASSERT_EQ(0, strcmp(h.path, orig_want));

    app_feed(&a, "n");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_EQ(0, fe.run_calls);
    ASSERT_EQ(0, strcmp(a.sess.path, orig_want));
    ASSERT_TRUE(tty_session_dirty(&a));
    ASSERT_TRUE(strstr(a.msg, "Save cancelled") != NULL);
    tty_app_close(&a);
    rec_env_end(&env);
    free(orig_want);
    ASSERT_EQ(0, chmod(ro.dir, 0755));
    fe_uninstall();
}

UTEST(TtyApp, ElevateSaveAsCommitsPendingPathOnConfirm)
{
    FakeElev fe;
    fe_install(&fe, TTY_ELEV_PRE_OK, TTY_ELEV_RES_OK);
    fe.final_ident.size = 6;
    fe.final_ident.mtime_ns = 77;
    fe.final_ident.mode = 0100644;
    fe.final_ident.nlink = 1;
    FakeOps f;
    fake_init(&f);
    TempDir src, ro, rec;
    ASSERT_TRUE(td_make(&src));
    ASSERT_TRUE(td_make(&ro));
    ASSERT_TRUE(td_make(&rec));
    ASSERT_TRUE(td_write(&src, "orig.txt", "start\n"));
    ASSERT_TRUE(td_write(&ro, "target.txt", "old\n"));
    ASSERT_EQ(0, chmod(ro.dir, 0555));
    char orig[300], target[300];
    td_path(&src, "orig.txt", orig, sizeof orig);
    td_path(&ro, "target.txt", target, sizeof target);
    RecEnv env;
    rec_env_begin(&env, &rec);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, orig));
    app_step(&a);
    app_feed(&a, "Z");
    app_step(&a);
    tty_minibuf_begin(&a, TTY_MB_SAVE_AS, target);
    app_feed(&a, "\r");
    app_step(&a);
    ASSERT_TRUE(a.confirm_target);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_SAVE_OPTS, a.mode);
    save_opts_accept(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(1, fe.run_calls);
    ASSERT_EQ(0, strcmp(fe.requested, target));
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    char target_canon[300];
    ASSERT_TRUE(tty_file_canonical(target, target_canon,
                                   sizeof target_canon));
    ASSERT_EQ(0, strcmp(a.sess.path, target_canon));
    ASSERT_FALSE(tty_session_dirty(&a));
    tty_app_close(&a);
    rec_env_end(&env);
    ASSERT_EQ(0, chmod(ro.dir, 0755));
    fe_uninstall();
}

UTEST(TtyApp, PartialEnterLeavesBracketedOff)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    f.write_fail_call = 2;   /* alt-screen written, bracketed paste fails */
    ASSERT_FALSE(tty_app_enter_screen(&a));
    ASSERT_TRUE(a.failed);
    ASSERT_TRUE(a.alt_entered);
    ASSERT_TRUE(a.bracketed);
    tty_app_leave_screen(&a);
    ASSERT_TRUE(out_has(&a, "\x1b[?2004l"));
    ASSERT_TRUE(out_has(&a, "\x1b[?1049l"));
    ASSERT_TRUE(out_has(&a, "\x1b[?1000;1002;1006l"));
    tty_app_close(&a);

    fake_init(&f);
    ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    f.write_fail_call = 3;   /* mouse enable fails after bracketed paste */
    ASSERT_FALSE(tty_app_enter_screen(&a));
    ASSERT_TRUE(a.failed);
    tty_app_leave_screen(&a);
    ASSERT_TRUE(out_has(&a, "\x1b[?2004l"));
    ASSERT_TRUE(out_has(&a, "\x1b[?1049l"));
    tty_app_close(&a);
}

UTEST(TtyApp, HupDuringPaintFlushesRecovery)
{
    FakeOps f;
    fake_init(&f);
    TempDir td, rec;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&rec));
    ASSERT_TRUE(td_write(&td, "doc.txt", "abc\n"));
    RecEnv env;
    rec_env_begin(&env, &rec);
    char path[300];
    td_path(&td, "doc.txt", path, sizeof path);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, path));
    app_feed(&a, "X");
    f.hup_on_write = true;
    app_step(&a);
    ASSERT_TRUE(a.failed);
    ASSERT_TRUE(a.quit);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);
    ASSERT_FALSE(tty_signal_quit_pending());
    tty_app_close(&a);
    rec_env_end(&env);
}

UTEST(TtyApp, WriteEpipeFlushesRecovery)
{
    FakeOps f;
    fake_init(&f);
    TempDir td, rec;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&rec));
    ASSERT_TRUE(td_write(&td, "doc.txt", "abc\n"));
    RecEnv env;
    rec_env_begin(&env, &rec);
    char path[300];
    td_path(&td, "doc.txt", path, sizeof path);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, path));
    app_feed(&a, "Y");
    f.write_ok = false;
    app_step(&a);
    ASSERT_TRUE(a.failed);
    ASSERT_TRUE(a.quit);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);
    tty_app_close(&a);
    rec_env_end(&env);
}

UTEST(TtyApp, ReadErrorFlushesRecovery)
{
    FakeOps f;
    fake_init(&f);
    TempDir td, rec;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&rec));
    ASSERT_TRUE(td_write(&td, "doc.txt", "abc\n"));
    RecEnv env;
    rec_env_begin(&env, &rec);
    char path[300];
    td_path(&td, "doc.txt", path, sizeof path);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, path));
    app_feed(&a, "Z");
    app_step(&a);
    ASSERT_TRUE(tty_session_dirty(&a));
    f.read_fail = true;
    app_step(&a);
    ASSERT_TRUE(a.failed);
    ASSERT_TRUE(a.quit);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);
    tty_app_close(&a);
    rec_env_end(&env);
}

UTEST(TtyApp, SigquitFlushesAndQuits)
{
    FakeOps f;
    fake_init(&f);
    TempDir td, rec;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&rec));
    ASSERT_TRUE(td_write(&td, "doc.txt", "abc\n"));
    RecEnv env;
    rec_env_begin(&env, &rec);
    char path[300];
    td_path(&td, "doc.txt", path, sizeof path);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, path));
    app_feed(&a, "Q");
    app_step(&a);
    ASSERT_EQ(0, raise(SIGQUIT));
    app_step(&a);
    ASSERT_TRUE(a.quit);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);
    tty_app_close(&a);
    rec_env_end(&env);
}

UTEST(TtyApp, SigpipeIgnoredAfterInit)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    ASSERT_EQ(0, sigaction(SIGPIPE, NULL, &sa));
    ASSERT_EQ((int)(intptr_t)SIG_IGN, (int)(intptr_t)sa.sa_handler);
    tty_app_close(&a);
}

UTEST(TtyApp, ChildResetSignalsRestoresDefaults)
{
    pid_t pid = fork();
    ASSERT_TRUE(pid >= 0);
    if (pid == 0) {
        signal(SIGPIPE, SIG_IGN);
        signal(SIGINT, SIG_IGN);
        tty_signal_reset_child();
        struct sigaction sa;
        bool ok = sigaction(SIGPIPE, NULL, &sa) == 0
               && sa.sa_handler == SIG_DFL
               && sigaction(SIGINT, NULL, &sa) == 0
               && sa.sa_handler == SIG_DFL
               && sigaction(SIGTERM, NULL, &sa) == 0
               && sa.sa_handler == SIG_DFL;
        _exit(ok ? 0 : 1);
    }
    int status = 0;
    ASSERT_EQ(pid, waitpid(pid, &status, 0));
    ASSERT_TRUE(WIFEXITED(status));
    ASSERT_EQ(0, WEXITSTATUS(status));
}

UTEST(TtyApp, SyncExecWaitAbortsOnQuitFlag)
{
    pid_t pid = fork();
    ASSERT_TRUE(pid >= 0);
    if (pid == 0) {
        for (;;) pause();
    }
    tty_signal_debug_set_quit(true);
    int st = 0;
    bool got = tty_exec_wait(pid, tty_exec_now_ms() + 5000, &st);
    tty_signal_debug_set_quit(false);
    ASSERT_FALSE(got);
    tty_exec_kill(pid);
    ASSERT_TRUE(tty_exec_wait_reap(pid, tty_exec_now_ms() + 2000, &st));
}

UTEST(TtyApp, RecoveryDropFailureRetriesOnTick)
{
    FakeOps f;
    fake_init(&f);
    TempDir td, rec;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_make(&rec));
    ASSERT_TRUE(td_write(&td, "doc.txt", "abc\n"));
    RecEnv env;
    rec_env_begin(&env, &rec);
    char path[300];
    td_path(&td, "doc.txt", path, sizeof path);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, path));
    app_feed(&a, "X");
    app_step(&a);
    f.now = 3000000;
    app_step(&a);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);

    tty_file_debug_set_remove_fail(EACCES);
    tty_file_debug_set_move_fail(EACCES);
    app_feed(&a, "\x13");
    app_step(&a);
    tty_file_debug_set_remove_fail(0);
    tty_file_debug_set_move_fail(0);
    ASSERT_FALSE(tty_session_dirty(&a));
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_TRUE(st.exists);

    app_step(&a);
    ASSERT_TRUE(tty_file_stat_ex(a.rec.path, &st));
    ASSERT_FALSE(st.exists);
    tty_app_close(&a);
    rec_env_end(&env);
}

UTEST(TtyApp, NonPrivateRecoveryDirDisablesRecovery)
{
    FakeOps f;
    fake_init(&f);
    TempDir bad;
    ASSERT_TRUE(td_make(&bad));
    ASSERT_EQ(0, chmod(bad.dir, 0755));
    RecEnv env;
    rec_env_begin(&env, &bad);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    ASSERT_FALSE(a.rec_enabled);
    ASSERT_TRUE(strstr(a.msg, "private directory") != NULL);
    tty_app_close(&a);
    rec_env_end(&env);
    ASSERT_EQ(0, chmod(bad.dir, 0700));
}

UTEST(TtyApp, ConfirmRejectsOverlongUtf8)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "X");
    app_step(&a);
    app_feed(&a, "\x11");   /* Ctrl+Q: dirty quit confirmation */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ((int)TTY_CONFIRM_QUIT, (int)a.confirm_goal);

    app_feed(&a, "\xc1\xb9");   /* overlong 'y' */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ((int)TTY_CONFIRM_QUIT, (int)a.confirm_goal);
    app_feed(&a, "\xc0\xb9");   /* NUL-starting overlong '9' */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    tty_app_close(&a);
}

UTEST(TtyApp, LargeCopySkipsOsc52)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "abcdefghij");
    app_step(&a);
    app_feed(&a, "\x01");   /* select all */
    app_step(&a);

    tty_clip_debug_set_osc52_max(4);
    tty_clip_exec_set_backend(stub_exec_read, stub_exec_write);
    exec_writes = 0;
    exec_last_len = 0;
    out_reset(&a);
    app_feed(&a, "\x03");
    app_step(&a);
    ASSERT_FALSE(out_has(&a, "\x1b]52;c;"));
    ASSERT_EQ(1, exec_writes);
    ASSERT_EQ(10u, exec_last_len);

    tty_clip_exec_set_backend(stub_exec_read, stub_exec_write_fail);
    a.msg[0] = 0;
    app_feed(&a, "\x03");
    app_step(&a);
    ASSERT_TRUE(strstr(a.msg, "System clipboard failed") != NULL);
    tty_clip_debug_set_osc52_max(0);
    tty_clip_exec_set_backend(stub_exec_read, stub_exec_write);
    tty_app_close(&a);
}

UTEST(TtyApp, PastePendingDroppedAfterPromptCloses)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_enter_screen(&a));

    tty_minibuf_begin(&a, TTY_MB_OPEN, "");
    app_feed(&a, "\x16");   /* Ctrl+V in the prompt: OSC 52 query */
    app_step(&a);
    ASSERT_TRUE(a.paste_pending);
    app_feed(&a, "\x1b");   /* Esc closes the prompt */
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_FALSE(a.paste_pending);

    app_feed(&a, "\x1b]52;c;aGk=\x1b\\");
    app_step(&a);
    ASSERT_FALSE(a.clip.has);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(0u, lb.len);

    /* pending doc paste must not land in a prompt opened before the yield */
    app_feed(&a, "abc");
    app_step(&a);
    tty_clip_store_close(&a.clip);
    tty_clip_store_init(&a.clip);
    app_feed(&a, "\x16");   /* empty store: query pending for the doc */
    app_step(&a);
    ASSERT_TRUE(a.paste_pending);
    tty_minibuf_begin(&a, TTY_MB_FIND, "");
    app_feed(&a, "\x1b]52;c;eHl6\x1b\\");
    app_step(&a);
    ASSERT_FALSE(a.clip.has);
    ASSERT_EQ(0u, a.mb.len);
    lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(3u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "abc", 3));
    tty_minibuf_close(&a);

    /* switching to a new document also invalidates the pending target */
    tty_clip_store_close(&a.clip);
    tty_clip_store_init(&a.clip);
    app_feed(&a, "\x16");
    app_step(&a);
    ASSERT_TRUE(a.paste_pending);
    tty_session_install_new(&a);
    app_feed(&a, "\x1b]52;c;bmV3\x1b\\");
    app_step(&a);
    lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(0u, lb.len);
    tty_app_close(&a);
}

UTEST(TtyApp, UnterminatedPasteStallsAndEscAborts)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_enter_screen(&a));

    app_feed(&a, "\x1b[200~abcdef");
    app_step(&a);
    ASSERT_TRUE(a.dec.in_paste);
    ASSERT_TRUE(a.paste_on);
    ASSERT_FALSE(a.paste_stalled);
    ASSERT_EQ(0u, brd_doc_line_bytes(a.sess.doc, 0).len);

    f.now = 1000000;
    app_step(&a);
    ASSERT_TRUE(a.dec.in_paste);
    ASSERT_FALSE(a.paste_stalled);
    ASSERT_EQ(0u, brd_doc_line_bytes(a.sess.doc, 0).len);

    f.now = 2500000;
    app_step(&a);
    ASSERT_TRUE(a.dec.in_paste);
    ASSERT_TRUE(a.paste_stalled);
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1, "Paste stalled"));
    ASSERT_EQ(0u, brd_doc_line_bytes(a.sess.doc, 0).len);

    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_TRUE(a.paste_esc_candidate);
    ASSERT_TRUE(a.dec.in_paste);
    f.now += 500000;
    app_step(&a);
    ASSERT_FALSE(a.paste_esc_candidate);
    ASSERT_FALSE(a.dec.in_paste);
    ASSERT_FALSE(a.paste_stalled);
    ASSERT_FALSE(a.paste_on);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(6u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "abcdef", 6));

    app_feed(&a, "X");
    app_step(&a);
    lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(7u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "abcdefX", 7));
    tty_app_close(&a);
}

UTEST(TtyApp, PasteEscGestureMustBeIsolated)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_enter_screen(&a));
    app_feed(&a, "\x1b[200~abcd");
    app_step(&a);
    f.now = 2500000;
    app_step(&a);
    ASSERT_TRUE(a.paste_stalled);
    app_feed(&a, "\x1bX");
    app_step(&a);
    ASSERT_FALSE(a.paste_esc_candidate);
    ASSERT_TRUE(a.dec.in_paste);
    ASSERT_EQ(0u, brd_doc_line_bytes(a.sess.doc, 0).len);
    f.now = 2600000;
    app_feed(&a, "\x1b[201~");
    app_step(&a);
    ASSERT_FALSE(a.dec.in_paste);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(6u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "abcd\x1bX", 6));
    tty_app_close(&a);
}

UTEST(TtyApp, PasteCapRollsBackWhole)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_enter_screen(&a));
    tty_keys_debug_set_paste_cap(4);
    app_feed(&a, "\x1b[200~abc");
    app_step(&a);
    app_feed(&a, "def");
    app_step(&a);
    app_feed(&a, "\x1b[201~");
    app_step(&a);
    tty_keys_debug_set_paste_cap(0);
    ASSERT_EQ(0u, brd_doc_line_bytes(a.sess.doc, 0).len);
    ASSERT_TRUE(strstr(a.msg, "paste: too large") != NULL);
    ASSERT_FALSE(a.paste_dropped);
    tty_app_close(&a);
}

UTEST(TtyApp, PasteOomRollsBackWhole)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_enter_screen(&a));
    tty_keys_debug_set_paste_oom(true);
    app_feed(&a, "\x1b[200~abcdef");
    app_step(&a);
    app_feed(&a, "\x1b[201~");
    app_step(&a);
    tty_keys_debug_set_paste_oom(false);
    ASSERT_EQ(0u, brd_doc_line_bytes(a.sess.doc, 0).len);
    ASSERT_TRUE(strstr(a.msg, "out of memory") != NULL);
    tty_app_close(&a);
}

UTEST(TtyApp, FinalizePasteInsertsBuffer)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_enter_screen(&a));
    app_feed(&a, "\x1b[200~abc");
    app_step(&a);
    ASSERT_TRUE(a.dec.in_paste);
    tty_keys_finalize_paste(&a);
    ASSERT_FALSE(a.dec.in_paste);
    ASSERT_FALSE(a.paste_on);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(3u, lb.len);
    ASSERT_EQ(0, memcmp(lb.ptr, "abc", 3));
    tty_app_close(&a);
}

UTEST(TtyApp, PasteChunkAfterCapIgnored)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    a.paste_on = false;
    BrdTtyEvent ev = { .kind = BRD_TTY_EV_PASTE,
                       .bytes = (const uint8_t *)"abc", .len = 3 };
    tty_keys_event(&a, &ev);
    ASSERT_EQ(0u, a.paste_len);
    ASSERT_TRUE(a.paste_buf == NULL);
    tty_app_close(&a);
}

UTEST(TtyApp, RenderTextOutRejectsControls)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_enter_screen(&a));
    tty_render_text_out(&a, 1, 0, "a\x01\x7f" "b", BRD_TTY_COLOR_DEFAULT, 0);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'a'));
    ASSERT_TRUE(cell_is(&a, 1, 1, '?'));
    ASSERT_TRUE(cell_is(&a, 1, 2, '?'));
    ASSERT_TRUE(cell_is(&a, 1, 3, 'b'));
    tty_app_close(&a);
}

UTEST(TtyApp, SaveWarnsOnUnrepresentableCharacters)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "\xf0\x9f\x98\x80");
    app_step(&a);
    char path[300];
    td_path(&td, "lossy.txt", path, sizeof path);
    TtySaveResult r = tty_session_save_as(&a, path, BRD_ENC_CP1251, false,
                                           BRD_EOL_LF);
    ASSERT_EQ(TTY_SAVE_OK, r);
    ASSERT_TRUE(strstr(a.msg, "character(s) do not exist in") != NULL);
    ASSERT_TRUE(strstr(a.msg, "saved as '?'") != NULL);
    ASSERT_FALSE(tty_session_dirty(&a));
    tty_app_close(&a);
}

UTEST(TtyApp, SaveCleanDoesNotWarn)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "clean text\n");
    app_step(&a);
    a.msg[0] = 0;
    char path[300];
    td_path(&td, "clean.txt", path, sizeof path);
    ASSERT_EQ(TTY_SAVE_OK, tty_session_save_as(&a, path, BRD_ENC_UTF8, false,
                                               BRD_EOL_LF));
    ASSERT_EQ(0, a.msg[0]);
    tty_app_close(&a);
}

UTEST(TtyApp, SaveWarningTextCombinesStats)
{
    BrdSaveStats st = { .unrepr_row0 = -1 };
    char buf[512];
    tty_session_save_warning_text(&st, BRD_ENC_CP1251, buf, sizeof buf);
    ASSERT_EQ(0, buf[0]);
    st.unrepr_count = 2;
    st.escape_count = 3;
    st.odd_tail_shifted = true;
    tty_session_save_warning_text(&st, BRD_ENC_CP1251, buf, sizeof buf);
    ASSERT_TRUE(strstr(buf, "2 character(s) do not exist in") != NULL);
    ASSERT_TRUE(strstr(buf, "3 undecodable byte(s)") != NULL);
    ASSERT_TRUE(strstr(buf, "UTF-16 unit") != NULL);
    char tiny[24];
    tty_session_save_warning_text(&st, BRD_ENC_CP1251, tiny, sizeof tiny);
    ASSERT_TRUE(strlen(tiny) < sizeof tiny);
    ASSERT_TRUE(tiny[0] != 0);
}

UTEST(TtyApp, ElevateSaveWarnsOnStats)
{
    FakeElev fe;
    fe_install(&fe, TTY_ELEV_PRE_OK, TTY_ELEV_RES_OK);
    fe.final_ident.size = 8;
    fe.final_ident.mtime_ns = 123;
    fe.final_ident.mode = 0100644;
    fe.final_ident.nlink = 1;
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "start\n"));
    ASSERT_EQ(0, chmod(td.dir, 0555));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    a.sess.encoding = BRD_ENC_CP1251;
    app_feed(&a, "\xf0\x9f\x98\x80");
    app_step(&a);
    app_feed(&a, "\x13");
    app_step(&a);
    ASSERT_EQ((int)TTY_CONFIRM_ELEVATE, (int)a.confirm_goal);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(1, fe.run_calls);
    ASSERT_FALSE(tty_session_dirty(&a));
    ASSERT_TRUE(strstr(a.msg, "character(s) do not exist in") != NULL);
    tty_app_close(&a);
    ASSERT_EQ(0, chmod(td.dir, 0755));

    TempDir td2;
    ASSERT_TRUE(td_make(&td2));
    ASSERT_TRUE(td_write(&td2, "doc.txt", "start\n"));
    ASSERT_EQ(0, chmod(td2.dir, 0555));
    fe.result = TTY_ELEV_RES_UNVERIFIED;
    fe.run_calls = 0;
    fake_init(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td2, "doc.txt", (char[300]){0},
                                          300)));
    app_step(&a);
    a.sess.encoding = BRD_ENC_CP1251;
    app_feed(&a, "\xf0\x9f\x98\x80");
    app_step(&a);
    app_feed(&a, "\x13");
    app_step(&a);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(1, fe.run_calls);
    ASSERT_TRUE(strstr(a.msg, "Saved (elevated; verified by child)") != NULL);
    ASSERT_TRUE(strstr(a.msg, "character(s) do not exist in") != NULL);
    tty_app_close(&a);
    ASSERT_EQ(0, chmod(td2.dir, 0755));
    fe_uninstall();
}

static bool load_edited_conflict(BrdTtyApp *a, FakeOps *f, BrdTtyOps *ops,
                                 TempDir *td, const char *text)
{
    fake_init(f);
    *ops = fake_ops(f);
    if (!tty_app_init(a, ops)) return false;
    a->gutter = false;
    if (!tty_app_load(a, td_path(td, "doc.txt", (char[300]){0}, 300)))
        return false;
    app_step(a);
    app_feed(a, "X");
    app_step(a);
    return td_write(td, "doc.txt", text);
}

UTEST(TtyApp, DirtyConfirmQuitHonorsDiskConflict)
{
    FakeOps f;
    BrdTtyOps ops;
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "start\n"));
    BrdTtyApp a;
    ASSERT_TRUE(load_edited_conflict(&a, &f, &ops, &td, "external\n"));
    app_feed(&a, "\x11");
    app_step(&a);
    ASSERT_EQ((int)TTY_CONFIRM_QUIT, (int)a.confirm_goal);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ((int)TTY_CONFIRM_OVERWRITE, (int)a.confirm_goal);
    ASSERT_TRUE(a.has_save_resume_goal);
    ASSERT_EQ((int)TTY_CONFIRM_QUIT, (int)a.save_resume_goal);
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1, "File changed on disk"));
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_TRUE(a.quit);
    ASSERT_FALSE(a.has_save_resume_goal);
    char buf[64];
    ASSERT_TRUE(td_read(&td, "doc.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "Xstart\n") == 0);
    tty_app_close(&a);
}

UTEST(TtyApp, DirtyConfirmConflictCancelKeepsDirty)
{
    FakeOps f;
    BrdTtyOps ops;
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "start\n"));
    BrdTtyApp a;
    ASSERT_TRUE(load_edited_conflict(&a, &f, &ops, &td, "external\n"));
    app_feed(&a, "\x11");
    app_step(&a);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ((int)TTY_CONFIRM_OVERWRITE, (int)a.confirm_goal);
    app_feed(&a, "n");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_FALSE(a.quit);
    ASSERT_TRUE(tty_session_dirty(&a));
    ASSERT_FALSE(a.has_save_resume_goal);
    char buf[64];
    ASSERT_TRUE(td_read(&td, "doc.txt", buf, sizeof buf));
    ASSERT_TRUE(strcmp(buf, "external\n") == 0);

    app_feed(&a, "\x11");
    app_step(&a);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ((int)TTY_CONFIRM_OVERWRITE, (int)a.confirm_goal);
    app_feed(&a, "\x1b");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_FALSE(a.quit);
    ASSERT_TRUE(tty_session_dirty(&a));
    tty_app_close(&a);
}

UTEST(TtyApp, DirtyConflictOpenResumesGoal)
{
    FakeOps f;
    BrdTtyOps ops;
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "start\n"));
    BrdTtyApp a;
    ASSERT_TRUE(load_edited_conflict(&a, &f, &ops, &td, "external\n"));
    tty_keys_exec_action(&a, TTY_ACT_OPEN, 0, false);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ((int)TTY_CONFIRM_OPEN, (int)a.confirm_goal);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ((int)TTY_CONFIRM_OVERWRITE, (int)a.confirm_goal);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_PROMPT, a.mode);
    ASSERT_EQ((int)TTY_MB_OPEN, (int)a.mb.kind);
    ASSERT_FALSE(a.has_save_resume_goal);
    tty_app_close(&a);
}

UTEST(TtyApp, DirtyConflictElevateResumesGoal)
{
    FakeElev fe;
    fe_install(&fe, TTY_ELEV_PRE_OK, TTY_ELEV_RES_OK);
    fe.final_ident.size = 7;
    fe.final_ident.mtime_ns = 99;
    fe.final_ident.mode = 0100644;
    fe.final_ident.nlink = 1;
    FakeOps f;
    BrdTtyOps ops;
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "start\n"));
    BrdTtyApp a;
    ASSERT_TRUE(load_edited_conflict(&a, &f, &ops, &td, "external\n"));
    ASSERT_EQ(0, chmod(td.dir, 0555));
    app_feed(&a, "\x11");
    app_step(&a);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ((int)TTY_CONFIRM_OVERWRITE, (int)a.confirm_goal);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ((int)TTY_CONFIRM_ELEVATE, (int)a.confirm_goal);
    ASSERT_TRUE(a.elev.active);
    ASSERT_TRUE(a.elev.resume_confirm);
    ASSERT_EQ((int)TTY_CONFIRM_QUIT, (int)a.elev.goal);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(1, fe.run_calls);
    ASSERT_TRUE(a.quit);
    ASSERT_FALSE(tty_session_dirty(&a));
    tty_app_close(&a);
    ASSERT_EQ(0, chmod(td.dir, 0755));
    fe_uninstall();
}

UTEST(TtyApp, ReplaceAllMarksRecoveryDirty)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "foo foo\n"));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    ASSERT_FALSE(a.rec_dirty);
    app_feed(&a, "\x12");
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "foo\r");
    app_step(&a);
    app_feed(&a, "x\x1b" "a");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(a.rec_dirty);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(3u, (size_t)lb.len);
    ASSERT_TRUE(memcmp(lb.ptr, "x x", 3) == 0);
    tty_app_close(&a);
}

UTEST(TtyApp, ReplaceAllUpdatesSiblingPane)
{
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "foo foo\n"));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    tty_keys_exec_action(&a, TTY_ACT_SPLIT, 0, false);
    ASSERT_TRUE(a.split);
    int inv = a.pane ^ 1;
    brd_edit_set_caret(&a.edit[inv], 0, 7, true);
    app_feed(&a, "\x12");
    app_step(&a);
    mb_drop_prefill(&a);
    app_feed(&a, "foo\r");
    app_step(&a);
    app_feed(&a, "x\x1b" "a");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_EQ(0, a.edit[inv].view.caret_row);
    ASSERT_EQ(3, a.edit[inv].view.caret_col);
    BrdLineBytes lb = brd_doc_line_bytes(a.sess.doc, 0);
    ASSERT_EQ(3u, (size_t)lb.len);
    ASSERT_TRUE(memcmp(lb.ptr, "x x", 3) == 0);
    tty_app_close(&a);
}

UTEST(TtyApp, MetaMismatchOffersElevation)
{
    FakeElev fe;
    fe_install(&fe, TTY_ELEV_PRE_OK, TTY_ELEV_RES_OK);
    fe.final_ident.size = 7;
    fe.final_ident.mtime_ns = 33;
    fe.final_ident.mode = 0100644;
    fe.final_ident.nlink = 1;
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "start\n"));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    app_feed(&a, "X");
    app_step(&a);
    tty_file_debug_set_meta_mismatch(true);
    app_feed(&a, "\x13");
    app_step(&a);
    tty_file_debug_set_meta_mismatch(false);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ((int)TTY_CONFIRM_ELEVATE, (int)a.confirm_goal);
    ASSERT_TRUE(a.elev.active);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(1, fe.run_calls);
    ASSERT_FALSE(tty_session_dirty(&a));
    tty_app_close(&a);
    fe_uninstall();
}

UTEST(TtyApp, HardlinkSaveRefusedWithoutElevation)
{
    FakeElev fe;
    fe_install(&fe, TTY_ELEV_PRE_OK, TTY_ELEV_RES_OK);
    FakeOps f;
    fake_init(&f);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "start\n"));
    char link_path[300];
    td_path(&td, "doc2.txt", link_path, sizeof link_path);
    ASSERT_EQ(0, link(td_path(&td, "doc.txt", (char[300]){0}, 300),
                      link_path));
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    a.msg[0] = 0;
    app_feed(&a, "X");
    app_step(&a);
    app_feed(&a, "\x13");
    app_step(&a);
    ASSERT_EQ(0, fe.run_calls);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(tty_session_dirty(&a));
    ASSERT_TRUE(strstr(a.msg, "multiple hard links") != NULL);
    tty_app_close(&a);
    fe_uninstall();
}

static bool stub_tmux_legacy(const uint8_t *b, size_t l, bool *legacy)
{
    (void)b; (void)l;
    if (legacy) *legacy = true;
    return true;
}

static bool stub_tmux_new(const uint8_t *b, size_t l, bool *legacy)
{
    (void)b; (void)l;
    if (legacy) *legacy = false;
    return true;
}

UTEST(TtyApp, CutReportsInternalOnlyAndQuitWarns)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    unsetenv("TMUX");
    tty_clip_debug_set_osc52_max(1);
    app_feed(&a, "hi");
    app_step(&a);
    app_feed(&a, "\x01");
    app_step(&a);
    tty_clip_exec_set_backend(stub_exec_read, stub_exec_write_fail);
    app_feed(&a, "\x18");   /* Ctrl+X */
    app_step(&a);
    ASSERT_TRUE(a.cut_lost);
    ASSERT_TRUE(strstr(a.msg, "System clipboard failed") != NULL);
    ASSERT_TRUE(strstr(a.msg, "text is in br4 only") != NULL);
    app_feed(&a, "\x11");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ((int)TTY_CONFIRM_CUT_UNPUBLISHED, (int)a.confirm_goal);
    ASSERT_TRUE(row_has(&a, a.cur.rows - 1,
                        "Last cut was not published"));
    app_feed(&a, "n");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_FALSE(a.quit);
    app_feed(&a, "x");
    app_step(&a);
    app_feed(&a, "\x11");
    app_step(&a);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ((int)TTY_CONFIRM_QUIT, (int)a.confirm_goal);
    app_feed(&a, "n");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    ASSERT_TRUE(a.quit);
    tty_clip_debug_set_osc52_max(0);
    exec_stub_install();
    tty_app_close(&a);
}

UTEST(TtyApp, CutQuitWarningCleanDocument)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    ASSERT_TRUE(td_write(&td, "doc.txt", "hi"));
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(tty_app_load(&a, td_path(&td, "doc.txt", (char[300]){0},
                                         300)));
    app_step(&a);
    unsetenv("TMUX");
    tty_clip_debug_set_osc52_max(1);
    tty_clip_exec_set_backend(stub_exec_read, stub_exec_write_fail);
    app_feed(&a, "\x01");
    app_step(&a);
    app_feed(&a, "\x18");
    app_step(&a);
    ASSERT_TRUE(a.cut_lost);
    app_feed(&a, "\x13");   /* Ctrl+S makes the document clean */
    app_step(&a);
    ASSERT_FALSE(tty_session_dirty(&a));
    app_feed(&a, "\x11");
    app_step(&a);
    ASSERT_EQ(TTY_MODE_CONFIRM, a.mode);
    ASSERT_EQ((int)TTY_CONFIRM_CUT_UNPUBLISHED, (int)a.confirm_goal);
    app_feed(&a, "y");
    app_step(&a);
    ASSERT_TRUE(a.quit);
    ASSERT_EQ(TTY_MODE_NONE, a.mode);
    tty_clip_debug_set_osc52_max(0);
    exec_stub_install();
    tty_app_close(&a);
}

UTEST(TtyApp, CutReportsOsc52Unconfirmed)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    unsetenv("TMUX");
    app_feed(&a, "hi");
    app_step(&a);
    app_feed(&a, "\x01");
    app_step(&a);
    tty_clip_exec_set_backend(stub_exec_read, stub_exec_write_fail);
    app_feed(&a, "\x18");
    app_step(&a);
    ASSERT_FALSE(a.cut_lost);
    ASSERT_TRUE(strstr(a.msg, "Sent to terminal (unconfirmed)") != NULL);
    exec_stub_install();
    tty_app_close(&a);
}

UTEST(TtyApp, CutReportsHelperAccepted)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    unsetenv("TMUX");
    app_feed(&a, "hi");
    app_step(&a);
    app_feed(&a, "\x01");
    app_step(&a);
    exec_stub_install();
    app_feed(&a, "\x18");
    app_step(&a);
    ASSERT_FALSE(a.cut_lost);
    ASSERT_TRUE(strstr(a.msg, "Accepted by helper") != NULL);
    tty_app_close(&a);
}

UTEST(TtyApp, TmuxPreferredForCopy)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    const char *old = getenv("TMUX");
    char keep[128];
    keep[0] = 0;
    if (old) snprintf(keep, sizeof keep, "%s", old);
    setenv("TMUX", "test", 1);
    tty_clip_exec_set_tmux_backend(stub_tmux_legacy);
    app_feed(&a, "hi");
    app_step(&a);
    app_feed(&a, "\x01");
    app_step(&a);
    out_reset(&a);
    exec_writes = 0;
    app_feed(&a, "\x03");
    app_step(&a);
    ASSERT_EQ(0, exec_writes);
    ASSERT_FALSE(out_has(&a, "\x1b]52;c;"));
    /* Copy success is silent; a Cut reports the tmux destination. */
    app_feed(&a, "\x01");
    app_step(&a);
    app_feed(&a, "\x18");
    app_step(&a);
    ASSERT_TRUE(strstr(a.msg, "Stored in tmux buffer") != NULL);
    ASSERT_TRUE(strstr(a.msg, "outer clipboard not updated") != NULL);
    tty_clip_exec_set_tmux_backend(NULL);
    if (old) setenv("TMUX", keep, 1); else unsetenv("TMUX");
    tty_app_close(&a);
}

UTEST(TtyApp, TmuxNormalReportsStored)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    const char *old = getenv("TMUX");
    char keep[128];
    keep[0] = 0;
    if (old) snprintf(keep, sizeof keep, "%s", old);
    setenv("TMUX", "test", 1);
    tty_clip_exec_set_tmux_backend(stub_tmux_new);
    app_feed(&a, "hi");
    app_step(&a);
    app_feed(&a, "\x01");
    app_step(&a);
    app_feed(&a, "\x18");
    app_step(&a);
    ASSERT_TRUE(strstr(a.msg, "Stored in tmux buffer.") != NULL);
    ASSERT_TRUE(strstr(a.msg, "outer clipboard") == NULL);
    ASSERT_FALSE(a.cut_lost);
    tty_clip_exec_set_tmux_backend(NULL);
    if (old) setenv("TMUX", keep, 1); else unsetenv("TMUX");
    tty_app_close(&a);
}

UTEST(TtyApp, CutOverwriteWarnsAndCopySilentOnSuccess)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    unsetenv("TMUX");
    tty_clip_debug_set_osc52_max(1);
    app_feed(&a, "hi");
    app_step(&a);
    app_feed(&a, "\x01");
    app_step(&a);
    tty_clip_exec_set_backend(stub_exec_read, stub_exec_write_fail);
    app_feed(&a, "\x18");
    app_step(&a);
    ASSERT_TRUE(a.cut_lost);
    a.msg[0] = 0;
    exec_stub_install();
    app_feed(&a, "abc");
    app_step(&a);
    app_feed(&a, "\x01");
    app_step(&a);
    app_feed(&a, "\x03");   /* Copy over the failed cut */
    app_step(&a);
    ASSERT_TRUE(strstr(a.msg, "Previous cut was not published") != NULL);
    a.msg[0] = 0;
    tty_clip_debug_set_osc52_max(0);
    app_feed(&a, "\x03");   /* plain successful Copy is silent */
    app_step(&a);
    ASSERT_EQ(0, a.msg[0]);
    tty_app_close(&a);
}

UTEST(TtyApp, UnsolicitedOsc52Ignored)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    app_feed(&a, "\x1b]52;c;eHl6\x1b\\");
    app_step(&a);
    ASSERT_FALSE(a.clip.has);
    ASSERT_FALSE(a.paste_pending);
    tty_app_close(&a);
}

UTEST(TtyApp, Osc52WrongSelectorIgnored)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    tty_clip_exec_set_backend(stub_exec_read, stub_exec_write);
    app_feed(&a, "\x16");
    app_step(&a);
    ASSERT_TRUE(a.paste_pending);
    app_feed(&a, "\x1b]52;p;eHl6\x1b\\");
    app_step(&a);
    ASSERT_TRUE(a.paste_pending);
    ASSERT_FALSE(a.clip.has);
    ASSERT_FALSE(cell_is(&a, 1, 0, 'x'));
    app_feed(&a, "\x1b]52;c;eHl6\x1b\\");
    app_step(&a);
    ASSERT_FALSE(a.paste_pending);
    ASSERT_TRUE(a.clip.has);
    ASSERT_TRUE(cell_is(&a, 1, 0, 'x'));
    exec_stub_install();
    tty_app_close(&a);
}

UTEST(TtyApp, Osc52RefusalFallsBackToExec)
{
    FakeOps f;
    fake_init(&f);
    BrdTtyApp a;
    BrdTtyOps ops = fake_ops(&f);
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    exec_read_called = false;
    tty_clip_exec_set_backend(stub_exec_read, stub_exec_write);
    app_feed(&a, "\x16");
    app_step(&a);
    ASSERT_TRUE(a.paste_pending);
    app_feed(&a, "\x1b]52;c;?\x1b\\");
    app_step(&a);
    ASSERT_FALSE(a.paste_pending);
    ASSERT_TRUE(a.osc52_blocked);
    ASSERT_TRUE(exec_read_called);
    ASSERT_TRUE(a.clip.has);
    ASSERT_EQ(9u, a.clip.len);
    exec_stub_install();
    tty_app_close(&a);
}

UTEST(TtyApp, CloseOnZeroedApp)
{
    BrdTtyApp a;
    memset(&a, 0, sizeof a);
    tty_app_close(&a);
    ASSERT_TRUE(true);
}

/* Hermetic config: a live br4 run writes mru.ini/find.ini into the
 * real ~/.config/bred4; the assertions here must not see them. */
UTEST_STATE();
int main(int argc, const char *const argv[])
{
    static char dir[] = "/tmp/bred4-test-cfg-XXXXXX";
    if (mkdtemp(dir)) setenv("XDG_CONFIG_HOME", dir, 1);
    /* recovery must never touch the real ~/.local/state in tests */
    static char rec_dir[] = "/tmp/bred4-test-rec-XXXXXX";
    if (mkdtemp(rec_dir)) setenv("BRED4_RECOVERY_DIR", rec_dir, 1);
    /* the copy path publishes through pbcopy/xclip: keep the tests off
     * the real system clipboard */
    exec_stub_install();
    return utest_main(argc, argv);
}
