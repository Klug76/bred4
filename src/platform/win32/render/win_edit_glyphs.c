#include "win_edit_glyphs.h"
#include "core/brd_grid.h"
#include "core/brd_invis.h"
#include "core/brd_sesc.h"
#include <string.h>

static void put_u16(uint16_t *out, uint32_t *n, uint32_t cp)
{
    if (cp <= 0xFFFFu) {
        out[(*n)++] = (uint16_t)cp;
    } else {
        cp -= 0x10000u;
        out[(*n)++] = (uint16_t)(0xD800u + (cp >> 10));
        out[(*n)++] = (uint16_t)(0xDC00u + (cp & 0x3FFu));
    }
}

static uint32_t cp_u16_units(uint32_t cp)
{
    return cp >= 0x10000u ? 2u : 1u;
}

uint32_t win_edit_glyphs_build(const uint8_t *text, uint32_t len,
                               int tab_size, uint32_t cell_col,
                               bool show_invis,
                               uint16_t *out16, uint32_t out16_cap,
                               BrdDisplayCluster *out, uint32_t max)
{
    uint32_t off = 0, u16 = 0, n = 0, cell = cell_col;
    BrdCluster c;

    while (off < len && n < max
           && brd_cluster_next(text, len, off, tab_size, cell, &c)) {
        uint32_t cp = brd_sesc_cp_at(text + off, len - off);
        uint32_t cpos = u16;
        bool dim = false;

        if (c.kind == BRD_CLUSTER_ESCAPE) {
            if (u16 + 1 > out16_cap) return 0;
            put_u16(out16, &u16, 0x00D7u);
            dim = true;
        } else if (cp == 0x09u) {
            if (u16 + 1 > out16_cap) return 0;
            put_u16(out16, &u16, show_invis ? 0x2192u : 0x09u);
            dim = show_invis;
        } else if (show_invis && brd_invis_base(cp)) {
            if (u16 + 1 > out16_cap) return 0;
            put_u16(out16, &u16, 0xFFFDu);
            dim = true;
        } else if (cp == 0x20u) {
            if (u16 + 1 > out16_cap) return 0;
            put_u16(out16, &u16, show_invis ? 0x00B7u : 0x20u);
            dim = show_invis;
        } else {
            if (u16 + cp_u16_units(cp) > out16_cap) return 0;
            put_u16(out16, &u16, cp);
        }

        uint32_t p = off + brd_sesc_seq_len(text + off, len - off);
        while (p < off + c.byte_len) {
            uint32_t mcp = brd_sesc_cp_at(text + p, len - p);
            if (u16 + cp_u16_units(mcp) > out16_cap) return 0;
            put_u16(out16, &u16, mcp);
            p += brd_sesc_seq_len(text + p, len - p);
        }

        out[n].byte_off = off;
        out[n].u16_off  = cpos;
        uint32_t n16 = u16 - cpos;
        out[n].u16_len  = n16 > UINT16_MAX ? UINT16_MAX : (uint16_t)n16;
        out[n].first_cell = cell;
        out[n].cells    = c.cells;
        out[n].kind     = c.kind;
        out[n].dim      = dim ? 1 : 0;
        out[n].style    = 0;
        out[n].comp_count = c.comp_count;
        if (c.comp_count) {
            memcpy(out[n].comp_cells, c.comp_cells,
                   c.comp_count * sizeof(out[n].comp_cells[0]));
            memcpy(out[n].comp_u16, c.comp_u16,
                   c.comp_count * sizeof(out[n].comp_u16[0]));
        }
        n++;
        cell += c.cells;
        off  += c.byte_len;
    }
    return n;
}
