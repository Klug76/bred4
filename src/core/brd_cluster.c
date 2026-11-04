#include "brd_cluster.h"
#include "brd_sesc.h"
#include "brd_width.h"
#include "brd_unicode_tables.h"

#define BRD_CP_TAB 0x09u

#define RI_FIRST 0x1F1E6u
#define RI_LAST  0x1F1FFu

bool brd_cluster_cp_is_extend(uint32_t cp)
{
    return brd_uni_range_has(brd_uni_grapheme_extend,
                             brd_uni_grapheme_extend_count, cp);
}

static bool cp_is_keycap_base(uint32_t cp)
{
    return (cp >= 0x30u && cp <= 0x39u) || cp == 0x23u || cp == 0x2Au;
}

static bool cp_is_pict(uint32_t cp)
{
    return brd_uni_range_has(brd_uni_ext_pict, brd_uni_ext_pict_count, cp);
}

static bool cp_is_ri(uint32_t cp)
{
    return cp >= RI_FIRST && cp <= RI_LAST;
}

bool brd_cluster_cp_joins_left(uint32_t cp)
{
    return brd_cluster_cp_is_extend(cp) || cp == BRD_CP_ZWJ || cp_is_ri(cp);
}

static uint8_t cp_u16_units(uint32_t cp)
{
    return cp >= 0x10000u ? 2 : 1;
}

static uint16_t sat16(uint32_t v)
{
    return v > UINT16_MAX ? UINT16_MAX : (uint16_t)v;
}

bool brd_cluster_next(const uint8_t *text, uint32_t len, uint32_t off,
                      int tab_size, uint32_t cell_col, BrdCluster *out)
{
    if (off >= len) return false;

    uint32_t avail = len - off;
    uint32_t cp    = brd_sesc_cp_at(text + off, avail);
    uint32_t slen  = brd_sesc_seq_len(text + off, avail);

    out->byte_off = off;
    out->byte_len = slen;
    out->kind     = BRD_CLUSTER_NORMAL;
    out->comp_count = 0;

    if (brd_sesc_is_escape_cp(cp)) {
        out->kind  = BRD_CLUSTER_ESCAPE;
        out->cells = 1;
        return true;
    }
    if (cp == BRD_CP_TAB) {
        out->kind  = BRD_CLUSTER_TAB;
        out->cells = sat16((uint32_t)tab_size
                           - (cell_col % (uint32_t)tab_size));
        return true;
    }

    out->cells = brd_width_cells(cp);

    uint32_t end  = off + slen;
    bool pict     = cp_is_pict(cp);
    bool ri       = cp_is_ri(cp);

    /* component 0 is the base with its marks (and the second RI of a
     * flag pair); every GB11 pictograph starts the next one, the ZWJ
     * itself joins the component it leads */
    uint32_t ncomp = 1;
    bool overflow = false;
    out->comp_cells[0] = out->cells;
    out->comp_u16[0]   = cp_u16_units(cp);

    while (end < len) {
        uint32_t ncp = brd_sesc_cp_at(text + end, len - end);
        uint32_t nlen = brd_sesc_seq_len(text + end, len - end);

        if (brd_sesc_is_escape_cp(ncp) || ncp == BRD_CP_TAB) break;

        if (ncp == BRD_CP_ZWJ) {
            uint32_t after = end + nlen;
            if (!pict || after >= len) break;
            uint32_t acp = brd_sesc_cp_at(text + after, len - after);
            if (brd_sesc_is_escape_cp(acp) || !cp_is_pict(acp)) break;
            if (ncomp >= BRD_CLUSTER_MAX_COMP) overflow = true;
            end += nlen + brd_sesc_seq_len(text + after, len - after);
            /* no color ligature on the legacy render path: the fallback
             * draws each component separately, so the grid must reserve
             * a cell run per emoji, not one wide glyph for the chain */
            uint32_t sum = (uint32_t)out->cells + brd_width_cells(acp);
            if (sum > UINT16_MAX) overflow = true;
            out->cells = sat16(sum);
            if (!overflow) {
                out->comp_cells[ncomp] = brd_width_cells(acp);
                uint32_t u = (uint32_t)cp_u16_units(ncp)
                           + cp_u16_units(acp);
                if (u > UINT8_MAX) overflow = true;
                else out->comp_u16[ncomp] = (uint8_t)u;
                ncomp++;
            }
            continue;
        }
        if (cp_is_ri(ncp)) {
            if (!ri) break;
            end += nlen;
            ri = false;
            out->cells = 2;   /* a flag pair renders as one wide glyph */
            if (!overflow) {
                out->comp_cells[ncomp - 1] = 2;
                uint32_t u = (uint32_t)out->comp_u16[ncomp - 1]
                           + cp_u16_units(ncp);
                if (u > UINT8_MAX) overflow = true;
                else out->comp_u16[ncomp - 1] = (uint8_t)u;
            }
            continue;
        }
        if (brd_cluster_cp_is_extend(ncp)) {
            end += nlen;
            if (!overflow) {
                uint32_t u = (uint32_t)out->comp_u16[ncomp - 1]
                           + cp_u16_units(ncp);
                if (u > UINT8_MAX) overflow = true;
                else out->comp_u16[ncomp - 1] = (uint8_t)u;
            }
            /* the mono font draws a halfwidth voicing mark as its own
             * halfwidth cell: reserve two for the pair */
            if (cp >= 0xFF61u && cp <= 0xFF9Fu && out->cells < 2u) {
                out->cells = 2;
                if (!overflow)
                    out->comp_cells[ncomp - 1] = 2;
            }
            /* VS16 sets emoji presentation: a narrow base that has one
             * (keycap families) draws the presentation form 2 cells */
            if (ncp == 0xFE0Fu && out->cells < 2u
                && (pict || cp_is_keycap_base(cp))) {
                out->cells = 2;
                if (!overflow)
                    out->comp_cells[ncomp - 1] = 2;
            }
            continue;
        }
        break;
    }

    out->byte_len = end - off;
    out->comp_count = overflow ? 0 : (uint8_t)ncomp;
    return true;
}