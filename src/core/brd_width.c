#include "brd_width.h"
#include "brd_eaw.h"
#include "brd_unicode_tables.h"
#include "brd_invis.h"
#include "brd_unicode_tables.h"
#include "brd_width_table.h"

/* The one-cell table is generated from the primary font's cmap and
 * advances. The exceptions cover the cases where the map key and the
 * drawn glyph differ:
 *   - baseless invisibles are drawn as U+FFFD, a wide fallback glyph;
 *   - baseless combining marks keep the editor's one-cell rule;
 *   - halfwidth forms are one cell in their fallback font;
 *   - everything else without a one-cell primary-font glyph takes two. */
static int g_ambiwidth_narrow;

void brd_width_set_ambiwidth(int narrow)
{
    g_ambiwidth_narrow = narrow;
}

/* Drawn one-cell on terminals although the primary font has no such
 * glyph: the Terminal.app measurements of the T3.2 acceptance. */
static const BrdUniRange k_ambi_narrow[] = {
    { 0x00A9u, 0x00A9u },   /* © */
    { 0x26A0u, 0x26A0u },   /* ⚠ */
    { 0x2764u, 0x2764u },   /* ❤ */
};

uint16_t brd_width_cells(uint32_t cp)
{
    if (g_ambiwidth_narrow
        && brd_uni_range_has(k_ambi_narrow,
                             (uint32_t)(sizeof k_ambi_narrow
                                        / sizeof k_ambi_narrow[0]),
                             cp))
        return 1;
    if (brd_invis_base(cp))
        return 2;
    if (cp >= 0x1F3FBu && cp <= 0x1F3FFu)
        return 2;
    if (brd_eaw_cells(cp) == 2u)
        return 2;
    if (brd_uni_range_has(brd_uni_grapheme_extend,
                          brd_uni_grapheme_extend_count, cp))
        return 1;
    if ((cp >= 0xFF61u && cp <= 0xFFDCu)
        || (cp >= 0xFFE8u && cp <= 0xFFEEu))
        return 1;
    if (brd_uni_range_has(brd_uni_narrow_1cell,
                          brd_uni_narrow_1cell_count, cp))
        return 1;
    return 2;
}
