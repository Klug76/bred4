#include "utest.h"
#include <stdlib.h>
#include <string.h>

#include "platform/tty/tty_paint.h"

/*
 * Snapshot tests of the cell back-buffer and its SGR diff: no terminal
 * is involved — the emitted byte stream is compared against exact
 * strings in the painter's fixed emit order (CUP, SGR, text). The paint
 * state (terminal cursor + SGR) persists across diffs like the real
 * writer loop keeps it.
 */

/* utest macros cannot run inside helper functions: out-of-range puts
 * surface as failed expectations downstream */
static void put(BrdTtyScreen *s, int32_t row, int32_t col, uint32_t cp,
                uint8_t width, uint32_t fg, uint32_t bg, uint8_t flags)
{
    BrdTtyCell *c = tty_screen_at(s, row, col);
    if (!c) return;
    c->cp = cp;
    c->width = width;
    c->fg = fg;
    c->bg = bg;
    c->flags = flags;
}

static void put_cont(BrdTtyScreen *s, int32_t row, int32_t col)
{
    BrdTtyCell *c = tty_screen_at(s, row, col);
    if (!c) return;
    c->cp = 0;
    c->width = 0;
}

UTEST(TtyPaint, FirstFrameSnapshot)
{
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    ASSERT_TRUE(tty_screen_resize(&cur, 2, 8));
    put(&cur, 0, 0, 0x4F60, 2, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);          /* 你 wide */
    put_cont(&cur, 0, 1);
    put(&cur, 0, 2, 'a', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);
    put(&cur, 0, 3, 'b', 1, 0xFF0000, BRD_TTY_COLOR_DEFAULT, 0);

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[0m\x1b[2J"
                       "\x1b[1;1H\x1b[0;39;49m你"
                       "\x1b[1;3Ha"                  /* re-anchor after wide */
                       "\x1b[0;38;2;255;0;0;49mb";   /* fg red: no ;39 */
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    /* prev now mirrors cur: a no-op diff emits nothing */
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    ASSERT_EQ(0u, out.len);
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, IncrementalPatch)
{
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    ASSERT_TRUE(tty_screen_resize(&cur, 2, 8));
    tty_screen_resize(&prev, 2, 8);
    put(&cur, 1, 0, 'h', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);
    put(&cur, 1, 1, 'i', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);   /* blank prev: first paint */
    const char *first = "\x1b[2;1H\x1b[0;39;49mhi";
    ASSERT_EQ((size_t)strlen(first), out.len);
    ASSERT_EQ(0, memcmp(out.p, first, out.len));
    tty_out_close(&out);

    put(&cur, 1, 1, 'x', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    /* the first paint left the state at default attrs: text only */
    const char *want = "\x1b[2;2Hx";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    /* the next patch keeps the attribute state: no SGR re-emit */
    put(&cur, 1, 0, 'H', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want2 = "\x1b[2;1HH";
    ASSERT_EQ((size_t)strlen(want2), out.len);
    ASSERT_EQ(0, memcmp(out.p, want2, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, EraseTailToEol)
{
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    tty_screen_resize(&cur, 1, 6);
    tty_screen_resize(&prev, 1, 6);
    put(&prev, 0, 0, 'a', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);
    put(&prev, 0, 1, 'b', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);
    /* cur: the text was erased — the tail is blank to the row end */

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[1;1H\x1b[K";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, EraseTailResetsColoredBg)
{
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    tty_screen_resize(&cur, 1, 4);
    tty_screen_resize(&prev, 1, 4);

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    /* paint a colored cell first: the terminal SGR state is colored */
    put(&cur, 0, 0, 'x', 1, BRD_TTY_COLOR_DEFAULT, 0x0033AA,
        BRD_TTY_CF_REVERSE);
    tty_paint_diff(&cur, &prev, &st, &out);
    tty_out_close(&out);

    /* cur: the text was erased — EL must follow an SGR reset so the
     * erase does not paint the old background */
    put(&cur, 0, 0, 0, 1, BRD_TTY_COLOR_DEFAULT, BRD_TTY_COLOR_DEFAULT, 0);
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[1;1H\x1b[0m\x1b[K";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, EraseTailResetsReverse)
{
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    tty_screen_resize(&cur, 1, 4);
    tty_screen_resize(&prev, 1, 4);

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    /* a REVERSE cell with the default bg: the terminal SGR state is 7 */
    put(&cur, 0, 0, 'x', 1, BRD_TTY_COLOR_DEFAULT, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_CF_REVERSE);
    tty_paint_diff(&cur, &prev, &st, &out);
    tty_out_close(&out);

    /* clearing it must reset SGR before EL, or the erase paints reverse */
    put(&cur, 0, 0, 0, 1, BRD_TTY_COLOR_DEFAULT, BRD_TTY_COLOR_DEFAULT, 0);
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[1;1H\x1b[0m\x1b[K";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, WideGlyphPairStaysTogether)
{
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    tty_screen_resize(&cur, 1, 4);
    tty_screen_resize(&prev, 1, 4);
    put(&prev, 0, 0, 0x4F60, 2, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);        /* 你 */
    put_cont(&prev, 0, 1);
    put(&cur, 0, 0, 0x597D, 2, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);        /* 好 */
    put_cont(&cur, 0, 1);

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[1;1H\x1b[0;39;49m好";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, AttributesSnapshot)
{
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    tty_screen_resize(&cur, 1, 4);
    tty_screen_resize(&prev, 1, 4);
    put(&cur, 0, 0, 'z', 1, 0x10A0B0, 0x301010,
        BRD_TTY_CF_BOLD | BRD_TTY_CF_UNDERLINE);

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[1;1H"
                       "\x1b[0;1;4;38;2;16;160;176;48;2;48;16;16mz";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    /* same attributes on the next glyph: no SGR re-emit, and the cursor
     * is already at (0,1) — no CUP either */
    put(&cur, 0, 1, 'y', 1, 0x10A0B0, 0x301010,
        BRD_TTY_CF_BOLD | BRD_TTY_CF_UNDERLINE);
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want2 = "y";
    ASSERT_EQ((size_t)strlen(want2), out.len);
    ASSERT_EQ(0, memcmp(out.p, want2, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, ResizeRepaintsEverything)
{
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    tty_screen_resize(&cur, 1, 4);
    tty_screen_resize(&prev, 1, 4);
    put(&prev, 0, 0, 'a', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);   /* no changes */
    tty_out_close(&out);

    /* the terminal shrank: cur is 2x2 now */
    ASSERT_TRUE(tty_screen_resize(&cur, 2, 2));
    put(&cur, 0, 0, 'q', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);

    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[0m\x1b[2J\x1b[1;1H\x1b[0;39;49mq";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, CursorReuseSkipsCup)
{
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    tty_screen_resize(&cur, 1, 6);
    tty_screen_resize(&prev, 1, 6);
    put(&cur, 0, 0, 'a', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);
    put(&cur, 0, 1, 'b', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[1;1H\x1b[0;39;49mab";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, SeqBytesEmittedVerbatim)
{
    /* A cluster cell carrying raw bytes (base + combining mark) emits
     * them verbatim at the CUP instead of utf8(cp). */
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    ASSERT_TRUE(tty_screen_resize(&cur, 1, 8));
    const uint8_t e_acute[] = "e\xcc\x81";   /* e + U+0301 */
    BrdTtyCell *c = tty_screen_at(&cur, 0, 0);
    ASSERT_TRUE(c != NULL);
    c->cp = 'e';
    c->width = 1;
    c->seq = e_acute;
    c->seq_len = 3;
    c->seq_hash = 0x1111;

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[0m\x1b[2J\x1b[1;1H\x1b[0;39;49m" "e\xcc\x81"
                       "\x1b[1;2H\x1b[K";   /* blank tail: overflow erase */
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    /* unchanged seq (hash identity) → nothing; changed bytes with the
     * same cp+len → repainted */
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    ASSERT_EQ(0u, out.len);
    tty_out_close(&out);

    c->seq_hash = 0x2222;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    /* incremental: CUP + the verbatim bytes; SGR is unchanged */
    const char *want2 = "\x1b[1;1H" "e\xcc\x81" "\x1b[1;2H\x1b[K";
    ASSERT_EQ((size_t)strlen(want2), out.len);
    ASSERT_EQ(0, memcmp(out.p, want2, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, WideAdvanceReanchored)
{
    /* after a wide base the next cell must carry an explicit CUP: the
     * terminal's own advance for the glyph is never trusted */
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    ASSERT_TRUE(tty_screen_resize(&cur, 1, 8));
    put(&cur, 0, 0, 0x4F60, 2, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);          /* 你 wide */
    put_cont(&cur, 0, 1);
    put(&cur, 0, 2, ' ', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);          /* erasing filler */
    put(&cur, 0, 3, 'x', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[0m\x1b[2J"
                       "\x1b[1;1H\x1b[0;39;49m你"
                       "\x1b[1;3H "
                       "x";                    /* ASCII run: still tracked */
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, NarrowNonAsciiReanchored)
{
    /* width-1 non-ASCII glyphs and seq cells may advance differently in
     * the terminal (halfwidth kana are two cells there, invisibles are
     * zero-width): their neighbors always get an explicit CUP */
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    ASSERT_TRUE(tty_screen_resize(&cur, 1, 8));
    put(&cur, 0, 0, 0xFF71, 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);          /* ｱ halfwidth kana */
    put(&cur, 0, 1, 'x', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);
    const uint8_t zwj[] = "\xe2\x80\x8d";  /* U+200D: zero-advance */
    BrdTtyCell *c = tty_screen_at(&cur, 0, 2);
    ASSERT_TRUE(c != NULL);
    c->cp = 0x200D;
    c->width = 1;
    c->seq = zwj;
    c->seq_len = 3;
    c->seq_hash = 0x3333;
    put(&cur, 0, 3, 'y', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[0m\x1b[2J"
                       "\x1b[1;1H\x1b[0;39;49m\xef\xbd\xb1"
                       "\x1b[1;2Hx"
                       "\xe2\x80\x8d"          /* tracked col 2 */
                       "\x1b[1;4Hy";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, SeqStrayTailErased)
{
    /* a seq chunk the terminal may lay out wider than the model cells
     * (Terminal.app draws ZWJ chains component by component): with a
     * blank grid tail the overflow zone is erased (CUP + EL) */
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    ASSERT_TRUE(tty_screen_resize(&cur, 1, 8));
    const uint8_t chain[] = "\xf0\x9f\x91\xa9\xe2\x80\x8d"
                            "\xf0\x9f\x92\xbb";   /* 👩🏻‍💻-shaped chunk */
    BrdTtyCell *c = tty_screen_at(&cur, 0, 0);
    ASSERT_TRUE(c != NULL);
    c->cp = 0x1F469;
    c->width = 2;
    c->seq = chain;
    c->seq_len = 11;
    c->seq_hash = 0x4444;
    put_cont(&cur, 0, 1);
    put(&cur, 0, 2, ' ', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);          /* erasing filler */
    put(&cur, 0, 3, ' ', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);          /* erasing filler */

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[0m\x1b[2J"
                       "\x1b[1;1H\x1b[0;39;49m"
                       "\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb"
                       "\x1b[1;3H\x1b[K"    /* overflow erase ... */
                       "\x1b[1;3H "         /* ... then the fillers */
                       " ";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, SeqStrayTailKeptWhenContent)
{
    /* live content after the chunk: no erase, the next cell keeps its
     * own explicit CUP */
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    ASSERT_TRUE(tty_screen_resize(&cur, 1, 8));
    const uint8_t chain[] = "\xf0\x9f\x91\xa9\xe2\x80\x8d"
                            "\xf0\x9f\x92\xbb";
    BrdTtyCell *c = tty_screen_at(&cur, 0, 0);
    ASSERT_TRUE(c != NULL);
    c->cp = 0x1F469;
    c->width = 2;
    c->seq = chain;
    c->seq_len = 11;
    c->seq_hash = 0x4444;
    put_cont(&cur, 0, 1);
    put(&cur, 0, 2, 'x', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[0m\x1b[2J"
                       "\x1b[1;1H\x1b[0;39;49m"
                       "\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb"
                       "\x1b[1;3Hx";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, SeqStrayTailErasesWithAttrReset)
{
    /* the chunk carries REVERSE (selection): the erase must follow an
     * SGR reset or it paints an inverted band */
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    ASSERT_TRUE(tty_screen_resize(&cur, 1, 8));
    const uint8_t chain[] = "\xf0\x9f\x91\xa9\xe2\x80\x8d"
                            "\xf0\x9f\x92\xbb";
    BrdTtyCell *c = tty_screen_at(&cur, 0, 0);
    ASSERT_TRUE(c != NULL);
    c->cp = 0x1F469;
    c->width = 2;
    c->seq = chain;
    c->seq_len = 11;
    c->seq_hash = 0x4444;
    c->flags = BRD_TTY_CF_REVERSE;
    put_cont(&cur, 0, 1);

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[0m\x1b[2J"
                       "\x1b[1;1H\x1b[0;7;39;49m"
                       "\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb"
                       "\x1b[0m\x1b[1;3H\x1b[K";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, ErrorBadgeSgr)
{
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    tty_screen_resize(&cur, 1, 10);
    tty_screen_resize(&prev, 1, 10);
    static const char badge[] = " ERROR ";
    for (int i = 0; i < 7; i++)
        put(&cur, 0, i, (uint32_t)(unsigned char)badge[i], 1,
            0x000000u, 0xF44747u, 0);
    for (int i = 7; i < 10; i++)
        put(&cur, 0, i, 'z', 1, BRD_TTY_COLOR_DEFAULT,
            BRD_TTY_COLOR_DEFAULT, BRD_TTY_CF_REVERSE);

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[1;1H"
                       "\x1b[0;38;2;0;0;0;48;2;244;71;71m"
                       " ERROR "
                       "\x1b[0;7;39;49m"
                       "zzz";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    /* 256-color mode quantizes the pair: black 16, error red 203 */
    tty_screen_close(&prev);
    tty_screen_init(&prev);
    tty_screen_resize(&prev, 1, 10);
    tty_paint_state_init(&st);
    tty_paint_set_color256(&st, true);
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    want = "\x1b[1;1H"
           "\x1b[0;38;5;16;48;5;203m"
           " ERROR "
           "\x1b[0;7;39;49m"
           "zzz";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST(TtyPaint, FullRepaintResetsSgrAfterReverse)
{
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    tty_screen_resize(&cur, 1, 4);
    tty_screen_resize(&prev, 1, 4);
    put(&cur, 0, 0, 'x', 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, BRD_TTY_CF_REVERSE);

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    tty_out_close(&out);
    ASSERT_TRUE(st.have_attr);
    ASSERT_EQ(BRD_TTY_CF_REVERSE, st.flags);

    put(&cur, 0, 0, 0, 1, BRD_TTY_COLOR_DEFAULT,
        BRD_TTY_COLOR_DEFAULT, 0);
    tty_screen_close(&prev);
    tty_screen_init(&prev);
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    const char *want = "\x1b[0m\x1b[2J";
    ASSERT_EQ((size_t)strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    ASSERT_FALSE(st.have_attr);
    ASSERT_FALSE(st.have_pos);
    ASSERT_EQ(0u, st.flags);
    ASSERT_EQ(BRD_TTY_COLOR_DEFAULT, st.fg);
    ASSERT_EQ(BRD_TTY_COLOR_DEFAULT, st.bg);
    tty_out_close(&out);
    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST_MAIN()
