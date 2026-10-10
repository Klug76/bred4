#include <stdlib.h>
#include <string.h>
#include "brd_gap.h"

/* ── internal: move gap to logical position pos ────────────────────── */

static void gap_move_to(BrdGap *g, uint32_t pos)
{
    if (pos == g->gap_start) return;
    uint8_t *buf = (uint8_t *)*g->handle;
    uint32_t len = brd_gap_len(g);
    if (pos > len) pos = len;

    if (pos < g->gap_start) {
        uint32_t count = g->gap_start - pos;
        memmove(buf + g->gap_end - count, buf + pos, count);
        g->gap_start -= count;
        g->gap_end   -= count;
    } else {
        uint32_t count = pos - g->gap_start;
        memmove(buf + g->gap_start, buf + g->gap_end, count);
        g->gap_start += count;
        g->gap_end   += count;
    }
}

/* ── internal: grow the gap by at least `need` more bytes ──────────── */

static bool gap_grow(FloPool *pool, BrdGap *g, uint32_t need)
{
    uint32_t cur = g->gap_end - g->gap_start;
    if (cur >= need) return true;

    uint32_t add    = need - cur;
    if (add < BRD_GAP_GROW) add = BRD_GAP_GROW;
    uint32_t new_cap = g->capacity + add;
    uint32_t rlen    = g->capacity - g->gap_end;   /* right text length */

    /* flo_realloc preserves data and updates *g->handle. */
    flo_realloc(pool, *g->handle, new_cap, 0);

    /* Right text must shift to stay at the end of the new buffer.
     * Re-read buf AFTER the realloc — *g->handle may point elsewhere. */
    uint8_t *buf = (uint8_t *)*g->handle;
    if (rlen > 0)
        memmove(buf + new_cap - rlen, buf + g->gap_end, rlen);

    g->gap_end  = new_cap - rlen;
    g->capacity = new_cap;
    return true;
}

/* ── public API ────────────────────────────────────────────────────── */

BrdGap *brd_gap_create(FloPool *pool, const uint8_t *text, uint32_t len)
{
    BrdGap *g = (BrdGap *)calloc(1, sizeof(*g));
    if (!g) return NULL;

    uint32_t cap = len + BRD_GAP_INITIAL;
    FLO_ALLOC(pool, &g->handle, cap);
    if (!g->handle) { free(g); return NULL; }

    /* Text on the left; gap fills the rest (gap is at the end). */
    g->capacity  = cap;
    g->gap_start = len;
    g->gap_end   = cap;

    if (text && len > 0)
        memcpy((uint8_t *)*g->handle, text, len);

    return g;
}

void brd_gap_destroy(FloPool *pool, BrdGap *g)
{
    if (!g) return;
    if (g->handle && *g->handle)
        flo_free(pool, *g->handle);
    free(g);
}

bool brd_gap_insert_bytes(FloPool *pool, BrdGap *g,
                          uint32_t pos, const uint8_t *src, uint32_t len)
{
    if (len == 0) return true;
    if (!gap_grow(pool, g, len)) return false;
    gap_move_to(g, pos);
    memcpy((uint8_t *)*g->handle + g->gap_start, src, len);
    g->gap_start += len;
    return true;
}

void brd_gap_delete(BrdGap *g, uint32_t pos, uint32_t count)
{
    uint32_t len = brd_gap_len(g);
    if (pos >= len) return;
    if (pos + count > len) count = len - pos;
    gap_move_to(g, pos);
    g->gap_end += count;   /* expand gap right to swallow the bytes */
}

uint32_t brd_gap_flatten_to(const BrdGap *g, uint8_t *dst)
{
    const uint8_t *buf = (const uint8_t *)*g->handle;
    uint32_t rlen = g->capacity - g->gap_end;
    memcpy(dst,                buf,              g->gap_start);
    memcpy(dst + g->gap_start, buf + g->gap_end, rlen);
    return g->gap_start + rlen;
}

uint8_t *brd_gap_extract(const BrdGap *g,
                         uint32_t from, uint32_t to, uint32_t *out_len)
{
    uint32_t len = brd_gap_len(g);
    if (from > len) from = len;
    if (to   > len) to   = len;
    if (to   < from) to  = from;
    uint32_t n = to - from;

    uint8_t *buf = (uint8_t *)malloc(n ? n : 1);
    if (!buf) { *out_len = 0; return NULL; }

    for (uint32_t i = 0; i < n; i++)
        buf[i] = brd_gap_byte_at(g, from + i);
    *out_len = n;
    return buf;
}
