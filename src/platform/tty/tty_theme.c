#include "tty_theme.h"

/* Values lifted from win_theme.c k_dark (float channels × 255). */

void tty_theme_dark(BrdTtyTheme *t)
{
    t->dim     = 0x808080;   /* 0.502 */
    t->bracket = 0x386B9E;   /* (0.220, 0.420, 0.620) */
    t->error   = 0xF44747;   /* (0.957, 0.278, 0.278) */
    t->menu_fg     = 0xCCCCCC;
    t->menu_hot_fg = 0xD7BA7D;
    t->menu_sel_fg = 0xFFFFFF;
    /* slots are kind − 1 (kind 0 = plain: default fg, never colored) */
    t->syntax[BRD_LEX_K_COMMENT - 1]  = 0x6A9955;
    t->syntax[BRD_LEX_K_STRING - 1]   = 0xCE9178;
    t->syntax[BRD_LEX_K_KEYWORD - 1]  = 0x569CD6;
    t->syntax[BRD_LEX_K_NUMBER - 1]   = 0xB5CEA8;
    t->syntax[BRD_LEX_K_CONST - 1]    = 0x4FC1FF;
    t->syntax[BRD_LEX_K_TYPE - 1]     = 0x4EC9B0;
    t->syntax[BRD_LEX_K_FUNCTION - 1] = 0xDCDCAA;
    t->syntax[BRD_LEX_K_VARIABLE - 1] = 0x9CDCFE;
    t->syntax[BRD_LEX_K_PUNCT - 1]    = 0xD4D4D4;
    t->syntax[BRD_LEX_K_OPERATOR - 1] = 0xD4D4D4;
    t->syntax[BRD_LEX_K_PREPROC - 1]  = 0xC586C0;
    t->syntax[BRD_LEX_K_TAG - 1]      = 0x569CD6;
    t->syntax[BRD_LEX_K_ATTR - 1]     = 0x9CDCFE;
    t->syntax[BRD_LEX_K_MARKUP - 1]   = 0xD7BA7D;
    t->syntax[BRD_LEX_K_INVALID - 1]  = 0xF44747;
}

/* xterm-256 palette: 16..231 — the 6×6×6 cube (levels 0/95/135/175/215/
 * 255), 232..255 — the grayscale ramp 8..238 step 10. Both candidates
 * (nearest cube color, nearest gray) compete by squared distance. */
uint32_t tty_color_quantize_256(uint32_t rgb)
{
    static const uint8_t levels[6] = { 0, 95, 135, 175, 215, 255 };
    int c[3] = { (int)((rgb >> 16) & 0xFF), (int)((rgb >> 8) & 0xFF),
                 (int)(rgb & 0xFF) };
    int idx[3], cube_d = 0;
    for (int i = 0; i < 3; i++) {
        int best = 0, bestd = 1000;
        for (int j = 0; j < 6; j++) {
            int d = levels[j] - c[i];
            if (d < 0) d = -d;
            if (d < bestd) {
                bestd = d;
                best = j;
            }
        }
        idx[i] = best;
        cube_d += bestd * bestd;
    }
    int avg = (c[0] + c[1] + c[2]) / 3;
    int gray_i = (avg - 8 + 5) / 10;
    if (gray_i < 0) gray_i = 0;
    if (gray_i > 23) gray_i = 23;
    int gray = 8 + gray_i * 10;
    int gray_d = 0;
    for (int i = 0; i < 3; i++) {
        int d = gray - c[i];
        gray_d += d * d;
    }
    if (gray_d < cube_d) return (uint32_t)(232 + gray_i);
    return 16 + 36 * idx[0] + 6 * idx[1] + idx[2];
}
