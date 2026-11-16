#pragma once

/*
 * BRD_OP_REPLACE_SERIES / BRD_OP_REPLACE_SPANS payload (LE):
 *   u32 count, u32 rep_len,
 *   count quads {row, col_before, old_len, new_len, col_after},
 *   replacement bytes, then old bytes in span order.
 * For REPLACE_SERIES rep_len is one shared replacement (new_len ==
 * rep_len on every quad). For REPLACE_SPANS rep_len is the total and
 * every quad's new_len bytes are stored in span order.
 * Undo uses col_after, redo uses col_before.
 */

#define SERIES_QUAD_U32        5
#define SERIES_QUAD_BYTES      (SERIES_QUAD_U32 * 4)
#define SERIES_HEADER_BYTES    8
#define SERIES_FIELD_BYTES     4

#define SERIES_F_COUNT         0
#define SERIES_F_REP_LEN       4

#define SERIES_F_ROW           0
#define SERIES_F_COL           4
#define SERIES_F_OLD_LEN       8
#define SERIES_F_NEW_LEN       12
#define SERIES_F_COL_AFTER     16

enum {
    SERIES_I_ROW = 0,
    SERIES_I_COL,
    SERIES_I_OLD_LEN,
    SERIES_I_NEW_LEN,
    SERIES_I_COL_AFTER,
};

static inline uint32_t brd_series_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
