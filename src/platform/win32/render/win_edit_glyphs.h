#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "core/brd_cluster.h"

/* Display-side cluster: core owns cells/kind/byte offsets; this struct
 * carries the UTF-16 text plus the presentation-only dim and syntax
 * style fields. first_cell/cells repeat the cluster walk's grid math so
 * consumers without a BrdDoc (print painter) can place clusters on the
 * same grid as the screen renderer. */
typedef struct {
    uint32_t byte_off;
    uint32_t u16_off;
    uint32_t first_cell;
    uint32_t cells;
    uint16_t u16_len;
    uint8_t  kind;
    uint8_t  dim;
    uint8_t  style;      /* 0 plain, 2..N syntax class (kind + 1) */
    uint8_t  pad;
    uint16_t comp_cells[BRD_CLUSTER_MAX_COMP];
    uint8_t  comp_u16[BRD_CLUSTER_MAX_COMP];
    uint8_t  comp_count;
} BrdDisplayCluster;

/* Build the UTF-16 display text for a cluster-aligned internal byte range.
 * tab_size is the tab stop width, cell_col the cell coordinate of the
 * range start. The substitutions are one UTF-16 unit each. Returns the
 * cluster count, or 0 when out16/out capacity is too small. */
uint32_t win_edit_glyphs_build(const uint8_t *text, uint32_t len,
                               int tab_size, uint32_t cell_col,
                               bool show_invis,
                               uint16_t *out16, uint32_t out16_cap,
                               BrdDisplayCluster *out, uint32_t max);
