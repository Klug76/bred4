#pragma once
#include <stdint.h>
#include <stdbool.h>

/*
 * brd_cluster.h — grapheme cluster walk over internal (UTF-8 +
 * surrogateescape) bytes.
 *
 * Minimal UAX#29: Extend (Grapheme_Extend), ZWJ sequences (GB11:
 * ExtPict Extend* ZWJ x ExtPict), regional-indicator pairs. bred4
 * specifics:
 *   - byte escapes U+DC00..U+DCFF are always standalone clusters —
 *     they never absorb combining marks and never glue to anything;
 *   - tab is a standalone cluster whose cell count reaches the next
 *     multiple of tab_size.
 *
 * cells is the font-independent width from the core table (brd_width);
 * the renderer uses it directly for spans, carets and clicks.
 */

enum {
    BRD_CLUSTER_NORMAL = 0,
    BRD_CLUSTER_TAB    = 1,
    BRD_CLUSTER_ESCAPE = 2,   /* U+DCxx byte escape, always 1 cell */
};

/* Max reported components of one cluster (base + ZWJ-chain pictographs).
 * Longer chains report comp_count = 0 — the renderer falls back to
 * whole-cluster advance allocation. */
enum { BRD_CLUSTER_MAX_COMP = 16 };

typedef struct {
    uint32_t byte_off;
    uint32_t byte_len;
    uint16_t cells;
    uint8_t  kind;
    uint8_t  pad;

    /* Drawing split of the cluster: base with its marks is one
     * component, every pictograph of a GB11 ZWJ chain is the next one
     * (the ZWJ itself contributes 0 cells / 1 unit). comp_cells sums to
     * cells; comp_u16 sums to the cluster's UTF-16 length. comp_count
     * = 0 for escapes/tabs and on overflow. */
    uint16_t comp_cells[BRD_CLUSTER_MAX_COMP];
    uint8_t  comp_u16[BRD_CLUSTER_MAX_COMP];
    uint8_t  comp_count;
} BrdCluster;

/* U+200D ZERO WIDTH JOINER (GB11 chains). */
#define BRD_CP_ZWJ 0x200Du

/* Next cluster starting at byte_off. cell_col is the current cell
 * coordinate (tab stops); tab_size >= 1. Returns false at end of text. */
bool brd_cluster_next(const uint8_t *text, uint32_t len, uint32_t byte_off,
                      int tab_size, uint32_t cell_col, BrdCluster *out);

/* Grapheme_Extend (UAX #29 GB9). */
bool brd_cluster_cp_is_extend(uint32_t cp);

/* True when cp can attach to the preceding cluster: Extend, ZWJ, or a
 * regional indicator (flag pair). Conservative for cell accounting: a
 * false positive only costs a recount, a false negative would leave a
 * stale line cell count. */
bool brd_cluster_cp_joins_left(uint32_t cp);