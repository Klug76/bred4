#include "win_theme.h"
#include "core/lex/brd_lex.h"
#include <windows.h>
#include <string.h>

#define C(r, g, b, a) { r, g, b, a }

static const BrdTheme k_light = {
    .bg          = C(1.00f, 1.00f, 1.00f, 1.00f),
    .text        = C(0.00f, 0.00f, 0.00f, 1.00f),
    .caret       = C(0.00f, 0.00f, 0.00f, 1.00f),
    .dim         = C(0.55f, 0.55f, 0.55f, 1.00f),
    .gutter      = C(0.94f, 0.94f, 0.94f, 1.00f),
    .sel         = C(1.000f, 0.900f, 0.520f, 1.00f),
    .bracket     = C(0.80f, 0.88f, 0.98f, 1.00f),
    .xhair       = C(0.937f, 0.937f, 0.937f, 0.50f),
    .caret_block = C(0.00f, 0.00f, 0.00f, 0.45f),
    .scan_progress = C(0.10f, 0.45f, 0.90f, 0.50f),
    .error = C(0.804f, 0.192f, 0.192f, 1.0f),
    .warn  = C(0.749f, 0.533f, 0.012f, 1.0f),
    .find  = C(0.839f, 0.961f, 0.941f, 1.00f),
    .find_current = C(0.624f, 0.890f, 0.816f, 1.00f),
    .find_edge = C(0.059f, 0.353f, 0.298f, 1.00f),
    .find_other_edge = C(0.000f, 0.000f, 0.000f, 0.00f),
    .find_edge_inset = 0.5f,
    .syntax = {
        C(0.00f, 0.50f, 0.00f, 1.0f),   /* comment  */
        C(0.64f, 0.08f, 0.08f, 1.0f),   /* string   */
        C(0.00f, 0.00f, 0.80f, 1.0f),   /* keyword  */
        C(0.00f, 0.50f, 0.50f, 1.0f),   /* number   */
        C(0.35f, 0.10f, 0.60f, 1.0f),   /* const    */
        C(0.00f, 0.45f, 0.60f, 1.0f),   /* type     */
        C(0.55f, 0.35f, 0.00f, 1.0f),   /* function */
        C(0.25f, 0.25f, 0.55f, 1.0f),   /* variable */
        C(0.38f, 0.38f, 0.38f, 1.0f),   /* punct    */
        C(0.38f, 0.38f, 0.38f, 1.0f),   /* operator */
        C(0.50f, 0.25f, 0.50f, 1.0f),   /* preproc  */
        C(0.45f, 0.10f, 0.10f, 1.0f),   /* tag      */
        C(0.55f, 0.25f, 0.05f, 1.0f),   /* attr     */
        C(0.42f, 0.42f, 0.42f, 1.0f),   /* markup   */
        C(0.804f, 0.192f, 0.192f, 1.0f), /* invalid */
    },
};

static const BrdTheme k_dark = {
    .bg          = C(0.118f, 0.118f, 0.118f, 1.00f),
    .text        = C(0.831f, 0.831f, 0.831f, 1.00f),
    .caret       = C(1.000f, 1.000f, 1.000f, 1.00f),
    .dim         = C(0.502f, 0.502f, 0.502f, 1.00f),
    .gutter      = C(0.145f, 0.145f, 0.149f, 1.00f),
    .sel         = C(0.450f, 0.300f, 0.620f, 1.00f),
    .bracket     = C(0.220f, 0.420f, 0.620f, 1.00f),
    .xhair       = C(0.165f, 0.176f, 0.180f, 0.50f),
    .caret_block = C(1.000f, 1.000f, 1.000f, 0.45f),
    .scan_progress = C(0.35f, 1.00f, 0.40f, 0.50f),
    .error = C(0.957f, 0.278f, 0.278f, 1.0f),
    .warn  = C(0.800f, 0.655f, 0.000f, 1.0f),
    .find  = C(0.290f, 0.259f, 0.122f, 1.00f),
    .find_current = C(0.420f, 0.290f, 0.000f, 1.00f),
    .find_edge = C(1.000f, 0.722f, 0.302f, 1.00f),
    .find_other_edge = C(0.000f, 0.000f, 0.000f, 0.00f),
    .find_edge_inset = 0.5f,
    .syntax = {
        C(0.416f, 0.600f, 0.333f, 1.0f),   /* comment  */
        C(0.808f, 0.569f, 0.471f, 1.0f),   /* string   */
        C(0.337f, 0.612f, 0.839f, 1.0f),   /* keyword  */
        C(0.710f, 0.808f, 0.659f, 1.0f),   /* number   */
        C(0.310f, 0.757f, 1.000f, 1.0f),   /* const    */
        C(0.306f, 0.788f, 0.690f, 1.0f),   /* type     */
        C(0.863f, 0.863f, 0.667f, 1.0f),   /* function */
        C(0.612f, 0.863f, 0.996f, 1.0f),   /* variable */
        C(0.831f, 0.831f, 0.831f, 1.0f),   /* punct    */
        C(0.831f, 0.831f, 0.831f, 1.0f),   /* operator */
        C(0.773f, 0.525f, 0.753f, 1.0f),   /* preproc  */
        C(0.337f, 0.612f, 0.839f, 1.0f),   /* tag      */
        C(0.612f, 0.863f, 0.996f, 1.0f),   /* attr     */
        C(0.843f, 0.729f, 0.490f, 1.0f),   /* markup   */
        C(0.957f, 0.278f, 0.278f, 1.0f),   /* invalid  */
    },
};

static BrdThemeColor from_ref(COLORREF c, float alpha)
{
    BrdThemeColor out = {
        GetRValue(c) / 255.0f,
        GetGValue(c) / 255.0f,
        GetBValue(c) / 255.0f,
        alpha,
    };
    return out;
}

static BrdThemeColor from_sys(int index, float alpha)
{
    return from_ref(GetSysColor(index), alpha);
}

/* The renderer has no per-selection text color, so a solid highlight fill
 * under window text may lose contrast on light-bg contrast themes. The
 * fill is tinted halfway to the window background: the system pair is
 * still visible, and the window text keeps most of its guaranteed
 * contrast. */
static COLORREF blend_toward(COLORREF from, COLORREF to, int to_weight)
{
    int keep = 255 - to_weight;
    return RGB((GetRValue(from) * keep + GetRValue(to) * to_weight) / 255,
               (GetGValue(from) * keep + GetGValue(to) * to_weight) / 255,
               (GetBValue(from) * keep + GetBValue(to) * to_weight) / 255);
}

static void init_system_colors(BrdTheme *theme)
{
    COLORREF bg  = GetSysColor(COLOR_WINDOW);
    COLORREF fg  = GetSysColor(COLOR_WINDOWTEXT);
    COLORREF sel = blend_toward(GetSysColor(COLOR_HIGHLIGHT), bg, 128);

    theme->bg          = from_sys(COLOR_WINDOW, 1.0f);
    theme->text        = from_sys(COLOR_WINDOWTEXT, 1.0f);
    theme->caret       = from_sys(COLOR_WINDOWTEXT, 1.0f);
    theme->dim         = from_sys(COLOR_GRAYTEXT, 1.0f);
    theme->gutter      = from_sys(COLOR_BTNFACE, 1.0f);
    theme->sel         = from_ref(sel, 1.0f);
    theme->bracket     = theme->sel;
    theme->xhair       = from_ref(fg, 0.35f);
    theme->caret_block = from_ref(fg, 0.45f);
    theme->scan_progress = from_sys(COLOR_HIGHLIGHT, 0.5f);
    theme->error         = from_sys(COLOR_WINDOWTEXT, 1.0f);
    theme->warn          = from_sys(COLOR_WINDOWTEXT, 1.0f);
    theme->find          = from_sys(COLOR_WINDOW, 0.0f);
    theme->find_current  = theme->sel;
    theme->find_edge     = from_sys(COLOR_HIGHLIGHTTEXT, 1.0f);
    theme->find_other_edge = from_sys(COLOR_WINDOWTEXT, 1.0f);
    theme->find_edge_inset = 2.0f;
    for (int i = 0; i < BRD_THEME_SYNTAX_MAX; i++)
        theme->syntax[i] = from_ref(fg, 1.0f);
}

void win_theme_init(BrdTheme *theme, int kind)
{
    if (!theme) return;
    memset(theme, 0, sizeof *theme);
    if (kind == WIN_THEME_DARK) {
        *theme = k_dark;
    } else if (kind == WIN_THEME_SYSTEM) {
        init_system_colors(theme);
    } else {
        *theme = k_light;
    }
    (void)memset(theme->syntax + BRD_LEX_SYNTAX_COUNT, 0,
                 (BRD_THEME_SYNTAX_MAX - BRD_LEX_SYNTAX_COUNT)
                     * sizeof theme->syntax[0]);
}

unsigned win_theme_system_stamp(void)
{
    static const int indices[] = {
        COLOR_WINDOW, COLOR_WINDOWTEXT, COLOR_GRAYTEXT, COLOR_BTNFACE,
        COLOR_HIGHLIGHT, COLOR_HIGHLIGHTTEXT,
    };
    unsigned hash = 2166136261u;
    for (size_t i = 0; i < sizeof indices / sizeof indices[0]; i++) {
        hash = (hash ^ (unsigned)GetSysColor(indices[i])) * 16777619u;
    }
    return hash;
}
