#include "brd_cluster.h"
#include "brd_wtf8.h"
#include "brd_eaw.h"
#include "brd_unicode_tables.h"

#define BRD_CP_TAB 0x09u
#define BRD_CP_ZWJ 0x200Du

#define RI_FIRST 0x1F1E6u
#define RI_LAST  0x1F1FFu

static bool cp_is_extend(uint32_t cp)
{
    return brd_uni_range_has(brd_uni_grapheme_extend,
                             brd_uni_grapheme_extend_count, cp);
}

static bool cp_is_pict(uint32_t cp)
{
    return brd_uni_range_has(brd_uni_ext_pict, brd_uni_ext_pict_count, cp);
}

static bool cp_is_ri(uint32_t cp)
{
    return cp >= RI_FIRST && cp <= RI_LAST;
}

bool brd_cluster_next(const uint8_t *text, uint32_t len, uint32_t off,
                      int tab_size, uint32_t cell_col, BrdCluster *out)
{
    if (off >= len) return false;

    uint32_t avail = len - off;
    uint32_t cp    = brd_wtf8_cp_at(text + off, avail);
    uint32_t slen  = brd_wtf8_seq_len(text + off, avail);

    out->byte_off = off;
    out->byte_len = slen;
    out->kind     = BRD_CLUSTER_NORMAL;

    if (brd_wtf8_is_escape_cp(cp)) {
        out->kind  = BRD_CLUSTER_ESCAPE;
        out->cells = 1;
        return true;
    }
    if (cp == BRD_CP_TAB) {
        out->kind  = BRD_CLUSTER_TAB;
        out->cells = (uint16_t)(tab_size - (cell_col % (uint32_t)tab_size));
        return true;
    }

    out->cells = (uint16_t)brd_eaw_cells(cp);

    uint32_t end  = off + slen;
    bool pict     = cp_is_pict(cp);
    bool ri       = cp_is_ri(cp);

    while (end < len) {
        uint32_t ncp = brd_wtf8_cp_at(text + end, len - end);
        uint32_t nlen = brd_wtf8_seq_len(text + end, len - end);

        if (brd_wtf8_is_escape_cp(ncp) || ncp == BRD_CP_TAB) break;

        if (ncp == BRD_CP_ZWJ) {
            uint32_t after = end + nlen;
            if (!pict || after >= len) break;
            uint32_t acp = brd_wtf8_cp_at(text + after, len - after);
            if (brd_wtf8_is_escape_cp(acp) || !cp_is_pict(acp)) break;
            end += nlen + brd_wtf8_seq_len(text + after, len - after);
            /* no color ligature on the legacy render path: the fallback
             * draws each component separately, so the grid must reserve
             * a cell run per emoji, not one wide glyph for the chain */
            out->cells = (uint16_t)(out->cells + brd_eaw_cells(acp));
            continue;
        }
        if (cp_is_ri(ncp)) {
            if (!ri) break;
            end += nlen;
            ri = false;
            out->cells = 2;   /* a flag pair renders as one wide glyph */
            continue;
        }
        if (cp_is_extend(ncp)) {
            end += nlen;
            continue;
        }
        break;
    }

    out->byte_len = end - off;
    return true;
}