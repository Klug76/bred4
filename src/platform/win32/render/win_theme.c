#include "win_theme.h"
#include "core/lex/brd_lex.h"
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
        C(0.30f, 0.30f, 0.30f, 1.0f),   /* markup   */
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

void win_theme_init(BrdTheme *theme, int kind)
{
    if (!theme) return;
    if (kind == WIN_THEME_DARK)
        *theme = k_dark;
    else
        *theme = k_light;
    (void)memset(theme->syntax + BRD_LEX_SYNTAX_COUNT, 0,
                 (BRD_THEME_SYNTAX_MAX - BRD_LEX_SYNTAX_COUNT)
                     * sizeof theme->syntax[0]);
}
