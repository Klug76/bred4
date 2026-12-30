#include "utest.h"
#include <stdio.h>
#include <string.h>

#include "platform/tty/tty_paint.h"
#include "platform/tty/tty_theme.h"

/*
 * The TTY palette: exact dark-theme values (the RGB conversion of the
 * win k_dark theme — VS Code Dark+) and the pure xterm-256 quantizer.
 */

UTEST(TtyTheme, DarkPaletteValues)
{
    BrdTtyTheme t;
    tty_theme_dark(&t);
    ASSERT_EQ((uint32_t)0x808080, t.dim);
    ASSERT_EQ((uint32_t)0x386B9E, t.bracket);
    ASSERT_EQ((uint32_t)0xF44747, t.error);
    /* slots are kind − 1 */
    ASSERT_EQ((uint32_t)0x6A9955, t.syntax[BRD_LEX_K_COMMENT - 1]);
    ASSERT_EQ((uint32_t)0xCE9178, t.syntax[BRD_LEX_K_STRING - 1]);
    ASSERT_EQ((uint32_t)0x569CD6, t.syntax[BRD_LEX_K_KEYWORD - 1]);
    ASSERT_EQ((uint32_t)0xB5CEA8, t.syntax[BRD_LEX_K_NUMBER - 1]);
    ASSERT_EQ((uint32_t)0x4FC1FF, t.syntax[BRD_LEX_K_CONST - 1]);
    ASSERT_EQ((uint32_t)0x4EC9B0, t.syntax[BRD_LEX_K_TYPE - 1]);
    ASSERT_EQ((uint32_t)0xDCDCAA, t.syntax[BRD_LEX_K_FUNCTION - 1]);
    ASSERT_EQ((uint32_t)0x9CDCFE, t.syntax[BRD_LEX_K_VARIABLE - 1]);
    ASSERT_EQ((uint32_t)0xD4D4D4, t.syntax[BRD_LEX_K_PUNCT - 1]);
    ASSERT_EQ((uint32_t)0xC586C0, t.syntax[BRD_LEX_K_PREPROC - 1]);
    ASSERT_EQ((uint32_t)0xD7BA7D, t.syntax[BRD_LEX_K_MARKUP - 1]);
    ASSERT_EQ((uint32_t)0xF44747, t.syntax[BRD_LEX_K_INVALID - 1]);
}

UTEST(TtyTheme, Quantize256)
{
    /* the palette levels themselves are exact */
    ASSERT_EQ((uint32_t)16, tty_color_quantize_256(0x000000));
    ASSERT_EQ((uint32_t)231, tty_color_quantize_256(0xFFFFFF));
    ASSERT_EQ((uint32_t)21, tty_color_quantize_256(0x0000FF));
    ASSERT_EQ((uint32_t)196, tty_color_quantize_256(0xFF0000));
    ASSERT_EQ((uint32_t)46, tty_color_quantize_256(0x00FF00));
    /* pure gray leans to the grayscale ramp */
    uint32_t g = tty_color_quantize_256(0x808080);
    ASSERT_TRUE(g >= 232 && g <= 255);
    /* a saturated color must not collapse into the ramp */
    ASSERT_TRUE(tty_color_quantize_256(0x6A9955) < 232);
    ASSERT_TRUE(tty_color_quantize_256(0x569CD6) < 232);
    /* determinism */
    for (uint32_t rgb = 0; rgb < 0xFFFFFF; rgb += 4097)
        ASSERT_EQ(tty_color_quantize_256(rgb),
                  tty_color_quantize_256(rgb));
}

UTEST(TtyPaint, Color256ModeSnapshot)
{
    BrdTtyScreen cur, prev;
    tty_screen_init(&cur);
    tty_screen_init(&prev);
    ASSERT_TRUE(tty_screen_resize(&cur, 1, 8));
    BrdTtyCell *c = tty_screen_at(&cur, 0, 0);
    c->cp = 'x';
    c->fg = 0x6A9955;   /* comment green → 256 cube */

    BrdTtyPaintState st;
    tty_paint_state_init(&st);
    tty_paint_set_color256(&st, true);
    BrdTtyOut out;
    tty_out_init(&out);
    tty_paint_diff(&cur, &prev, &st, &out);
    char want[64];
    snprintf(want, sizeof want, "\x1b[0m\x1b[2J\x1b[1;1H\x1b[0;38;5;%u;49mx",
             (unsigned)tty_color_quantize_256(0x6A9955));
    ASSERT_EQ(strlen(want), out.len);
    ASSERT_EQ(0, memcmp(out.p, want, out.len));
    tty_out_close(&out);

    tty_screen_close(&cur);
    tty_screen_close(&prev);
}

UTEST_MAIN()
