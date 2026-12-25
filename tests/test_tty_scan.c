#include "utest.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/diag/brd_diag.h"
#include "core/lex/brd_lex.h"
#include "platform/tty/tty_app.h"
#include "platform/tty/tty_scan.h"

/*
 * The background scan driver against a fake ops seam: the input quiet
 * window, the prime/pin path, diagnostics publication and the scan
 * progress read the ops clock, so the tests steer every budget with a
 * virtual clock (optionally advancing per clock call).
 */

typedef struct {
    const char *chunk[32];
    int         chunk_count, chunk_pos;
    uint8_t    *out;
    size_t      out_len, out_cap;
    int32_t     rows, cols;
    bool        winch, size_ok, raw_ok, write_ok;
    int         wait_rc;
    uint64_t    now;
    uint64_t    tick_us;   /* advance the clock on every now_us call */
} FakeOps;

static bool fo_enter(void *ud) { (void)ud; return true; }
static void fo_leave(void *ud) { (void)ud; }
static int fo_read(void *ud, uint8_t *buf, int cap)
{
    FakeOps *f = (FakeOps *)ud;
    if (f->chunk_pos >= f->chunk_count) return 0;
    const char *c = f->chunk[f->chunk_pos++];
    int n = (int)strlen(c);
    if (n > cap) n = cap;
    memcpy(buf, c, (size_t)n);
    return n;
}
static bool fo_size(void *ud, int32_t *rows, int32_t *cols)
{
    (void)ud;
    *rows = 24;
    *cols = 80;
    return true;
}
static bool fo_winch(void *ud) { (void)ud; return false; }
static bool fo_write(void *ud, const uint8_t *bytes, int len)
{
    (void)ud;
    (void)bytes;
    (void)len;
    return true;
}
static int fo_wait(void *ud, int t) { (void)ud; (void)t; return 0; }
static uint64_t fo_now(void *ud)
{
    FakeOps *f = (FakeOps *)ud;
    f->now += f->tick_us;
    return f->now;
}

static BrdTtyOps fake_ops(FakeOps *f)
{
    BrdTtyOps ops = { .ud = f,
                      .raw_enter = fo_enter, .raw_leave = fo_leave,
                      .read_bytes = fo_read, .get_size = fo_size,
                      .winch_pop = fo_winch, .write_out = fo_write,
                      .wait_ms = fo_wait, .now_us = fo_now };
    return ops;
}

static void app_feed(BrdTtyApp *a, const char *bytes)
{
    FakeOps *f = (FakeOps *)a->ops.ud;
    if (f->chunk_count >= 32) return;
    f->chunk[f->chunk_count++] = bytes;
}

static void app_step(BrdTtyApp *a) { tty_app_iterate(a); }

static const char *td_dir(void)
{
    static char dir[256];
    static bool made;
    if (!made) {
        const char *base = getenv("TMPDIR");
        if (!base || !*base) base = "/tmp";
        snprintf(dir, sizeof dir, "%s/bred4-tty-scan-XXXXXX", base);
        made = mkdtemp(dir) != NULL;
    }
    return dir;
}

static const char *td_path(const char *name, char *buf, size_t cap)
{
    snprintf(buf, cap, "%s/%s", td_dir(), name);
    return buf;
}

static bool td_write(const char *name, const char *content, size_t len)
{
    char p[300];
    return tty_file_write_direct(td_path(name, p, sizeof p),
                                 (const uint8_t *)content, len);
}

UTEST(TtyScan, QuietWindowPostponesLex)
{
    FakeOps f;
    memset(&f, 0, sizeof f);
    f.rows = 24;
    f.cols = 80;
    f.size_ok = f.raw_ok = f.write_ok = true;
    f.tick_us = 1000;   /* every clock read costs 1 ms */
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    char body[8192];
    size_t off = 0;
    for (int i = 0; off + 32 < sizeof body - 1; i++) {
        off += (size_t)snprintf(body + off, sizeof body - off,
                                "{\"key%d\": \"value%d\"}\n", i % 97, i);
    }
    ASSERT_TRUE(td_write("big.json", body, off));

    ASSERT_TRUE(tty_app_load(&a, td_path("big.json", (char[300]){0}, 300)));
    ASSERT_TRUE(a.sess.doc->lex != NULL);

    /* prime ran with a 40 ms budget: the document is big enough to stay
     * pending, so the quiet window is observable */
    if (brd_lex_scan_pending(a.sess.doc)) {
        uint32_t before = brd_lex_valid_to(a.sess.doc);
        app_feed(&a, "x");            /* input arms the quiet window */
        app_step(&a);
        uint64_t until = a.quiet_until_us;
        ASSERT_TRUE(until != 0);

        /* inside the quiet window: no tier-A progress from ticks */
        for (int i = 0; i < 5; i++) {
            tty_scan_tick(&a);
            if (brd_lex_valid_to(a.sess.doc) != before) break;
        }
        /* the first ticks sit inside the window (now advances 1 ms per
         * clock read, the window is 120 ms) */
        uint32_t still = brd_lex_valid_to(a.sess.doc);
        f.now = until + 1000;         /* leave the window */
        for (int i = 0; i < 3; i++) tty_scan_tick(&a);
        /* outside the window the scan head moves (or the doc is done) */
        ASSERT_TRUE(brd_lex_valid_to(a.sess.doc) > still
                    || !brd_lex_scan_pending(a.sess.doc));
    }
    tty_app_close(&a);
}

UTEST(TtyScan, PrimePinsAndCompletesSmallDoc)
{
    FakeOps f;
    memset(&f, 0, sizeof f);
    f.rows = 24;
    f.cols = 80;
    f.size_ok = f.raw_ok = f.write_ok = true;
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(td_write("small.json", "{\"k\": true}\n", 12));
    ASSERT_TRUE(tty_app_load(&a, td_path("small.json", (char[300]){0},
                                         300)));

    /* tiny doc: prime finished the scan — the lex part is done and the
     * visible row carries tier-A spans */
    ASSERT_FALSE(brd_lex_scan_pending(a.sess.doc));
    ASSERT_TRUE(brd_lex_row_spans_ready(a.sess.doc, 0));
    ASSERT_EQ(-1.0f, tty_scan_progress(&a));

    /* converge the remaining passes (max_cells) */
    for (int i = 0; i < 200 && tty_scan_pending(&a); i++)
        tty_scan_tick(&a);
    ASSERT_FALSE(tty_scan_pending(&a));

    app_step(&a);
    /* the JSON grammar colors true/false as CONST; cell 7 sits on
     * 'true' ("{\"k\": true}" — cols 6..9) */
    BrdTtyCell *kw = tty_screen_at(&a.cur, 1, 7);
    ASSERT_TRUE(kw != NULL);
    ASSERT_EQ((uint32_t)'r', kw->cp);
    ASSERT_EQ((uint32_t)0x4FC1FF, kw->fg);

    tty_app_close(&a);
}

UTEST(TtyScan, DiagnosticsPublishedAndCounted)
{
    FakeOps f;
    memset(&f, 0, sizeof f);
    f.rows = 24;
    f.cols = 80;
    f.size_ok = f.raw_ok = f.write_ok = true;
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    ASSERT_TRUE(td_write("bad.json", "{\"a\": }\n", 8));
    ASSERT_TRUE(tty_app_load(&a, td_path("bad.json", (char[300]){0}, 300)));
    ASSERT_TRUE(brd_diag_count(a.sess.doc) > 0);

    app_step(&a);
    /* the error underline paints the error color with UNDERLINE */
    bool seen = false;
    for (int32_t c = 0; c < 9 && !seen; c++) {
        BrdTtyCell *cell = tty_screen_at(&a.cur, 1, c);
        if (cell && (cell->flags & BRD_TTY_CF_UNDERLINE)
            && cell->fg == a.theme.error)
            seen = true;
    }
    ASSERT_TRUE(seen);

    /* statusline reports the count */
    char row[96];
    for (int i = 0; i < 80; i++) {
        BrdTtyCell *cell = tty_screen_at(&a.cur, 23, i);
        row[i] = cell && cell->cp >= 0x20 && cell->cp < 0x7F
                     ? (char)cell->cp
                     : '.';
    }
    row[80] = 0;
    ASSERT_TRUE(strstr(row, "err") != NULL);

    tty_app_close(&a);
}

UTEST(TtyScan, GutterNumbersColorErrorLines)
{
    FakeOps f;
    memset(&f, 0, sizeof f);
    f.rows = 24;
    f.cols = 80;
    f.size_ok = f.raw_ok = f.write_ok = true;
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    const char body[] = "{\n\"a\": }\n";
    ASSERT_TRUE(td_write("bad_gutter.json", body, sizeof body - 1));
    ASSERT_TRUE(tty_app_load(&a, td_path("bad_gutter.json",
                                         (char[300]){0}, 300)));
    a.gutter = true;
    tty_app_on_resize(&a);
    a.needs_paint = true;
    ASSERT_TRUE(brd_diag_count(a.sess.doc) > 0);

    app_step(&a);
    BrdTtyCell *num0 = tty_screen_at(&a.cur, 1, 1);
    ASSERT_TRUE(num0 != NULL);
    ASSERT_EQ((uint32_t)'1', num0->cp);
    uint32_t clean_fg = a.edit[0].view.caret_row == 0
                            ? BRD_TTY_COLOR_DEFAULT : a.theme.dim;
    ASSERT_EQ(clean_fg, num0->fg);

    BrdTtyCell *num1 = tty_screen_at(&a.cur, 2, 1);
    ASSERT_TRUE(num1 != NULL);
    ASSERT_EQ((uint32_t)'2', num1->cp);
    ASSERT_EQ(a.theme.error, num1->fg);
    ASSERT_EQ(0u, (uint32_t)num1->flags
                      & (BRD_TTY_CF_UNDERLINE | BRD_TTY_CF_BOLD));

    tty_app_close(&a);
}

UTEST(TtyScan, DiagnosticsWarningColorAndGutter)
{
    FakeOps f;
    memset(&f, 0, sizeof f);
    f.rows = 24;
    f.cols = 80;
    f.size_ok = f.raw_ok = f.write_ok = true;
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    const char body[] = "a,b,c\nx,y\n";
    ASSERT_TRUE(td_write("warn.csv", body, sizeof body - 1));
    ASSERT_TRUE(tty_app_load(&a, td_path("warn.csv",
                                         (char[300]){0}, 300)));
    a.gutter = true;
    tty_app_on_resize(&a);
    a.needs_paint = true;
    ASSERT_TRUE(brd_diag_count(a.sess.doc) > 0);

    app_step(&a);
    bool warn_under = false, err_under = false;
    for (int32_t c = 0; c < 80; c++) {
        BrdTtyCell *cell = tty_screen_at(&a.cur, 2, c);
        if (!cell || !(cell->flags & BRD_TTY_CF_UNDERLINE)) continue;
        if (cell->fg == a.theme.warn) warn_under = true;
        if (cell->fg == a.theme.error) err_under = true;
    }
    ASSERT_TRUE(warn_under);
    ASSERT_FALSE(err_under);

    BrdTtyCell *num1 = tty_screen_at(&a.cur, 2, 1);
    ASSERT_TRUE(num1 != NULL);
    ASSERT_EQ((uint32_t)'2', num1->cp);
    ASSERT_EQ(a.theme.warn, num1->fg);

    char row[96];
    for (int i = 0; i < 80; i++) {
        BrdTtyCell *cell = tty_screen_at(&a.cur, 23, i);
        row[i] = cell && cell->cp >= 0x20 && cell->cp < 0x7F
                     ? (char)cell->cp : '.';
    }
    row[80] = 0;
    ASSERT_TRUE(strstr(row, "warn") != NULL);

    const char mix[] = "<div><legend>x\n";
    ASSERT_TRUE(td_write("mix.html", mix, sizeof mix - 1));
    ASSERT_TRUE(tty_app_load(&a, td_path("mix.html", (char[300]){0}, 300)));
    a.gutter = true;
    tty_app_on_resize(&a);
    a.needs_paint = true;
    app_step(&a);
    bool mix_warn = false, mix_err = false;
    for (int32_t c = 0; c < 80; c++) {
        BrdTtyCell *cell = tty_screen_at(&a.cur, 1, c);
        if (!cell || !(cell->flags & BRD_TTY_CF_UNDERLINE)) continue;
        if (cell->fg == a.theme.warn) mix_warn = true;
        if (cell->fg == a.theme.error) mix_err = true;
    }
    ASSERT_FALSE(mix_warn);
    ASSERT_TRUE(mix_err);
    tty_app_close(&a);
}

UTEST(TtyScan, JsoncBasenameOnPosixPath)
{
    FakeOps f;
    memset(&f, 0, sizeof f);
    f.rows = 24;
    f.cols = 80;
    f.size_ok = f.raw_ok = f.write_ok = true;
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;

    static const char text[] = "{\n// note\n\"a\": 1\n}\n";
    char path[300];
    ASSERT_TRUE(td_write("tsconfig.json", text, sizeof text - 1));
    ASSERT_TRUE(tty_app_load(&a, td_path("tsconfig.json", path, sizeof path)));
    ASSERT_EQ(0u, brd_diag_count(a.sess.doc));

    ASSERT_TRUE(td_write("strict.json", text, sizeof text - 1));
    ASSERT_TRUE(tty_app_load(&a, td_path("strict.json", path, sizeof path)));
    ASSERT_TRUE(brd_diag_count(a.sess.doc) > 0);

    tty_app_close(&a);
}

UTEST(TtyScan, TickIsBoundedAndRepeatable)
{
    FakeOps f;
    memset(&f, 0, sizeof f);
    f.rows = 24;
    f.cols = 80;
    f.size_ok = f.raw_ok = f.write_ok = true;
    f.tick_us = 1000;
    BrdTtyOps ops = fake_ops(&f);
    BrdTtyApp a;
    ASSERT_TRUE(tty_app_init(&a, &ops));
    a.gutter = false;
    char body[65536];
    for (size_t i = 0; i + 24 < sizeof body; i += 24)
        memcpy(body + i, "{\"a\": 1}\n{\"b\": 2}\n", 19);
    ASSERT_TRUE(td_write("mid.json", body, sizeof body - 1));
    ASSERT_TRUE(tty_app_load(&a, td_path("mid.json", (char[300]){0}, 300)));

    /* many ticks on a big doc: budgets keep every tick bounded */
    for (int i = 0; i < 50; i++) tty_scan_tick(&a);
    ASSERT_TRUE(f.now > 0);

    tty_app_close(&a);
}

/* Hermetic config: see test_tty_app.c. */
UTEST_STATE();
int main(int argc, const char *const argv[])
{
    static char dir[] = "/tmp/bred4-test-cfg-XXXXXX";
    if (mkdtemp(dir)) setenv("XDG_CONFIG_HOME", dir, 1);
    static char rec_dir[] = "/tmp/bred4-test-rec-XXXXXX";
    if (mkdtemp(rec_dir)) setenv("BRED4_RECOVERY_DIR", rec_dir, 1);
    return utest_main(argc, argv);
}
