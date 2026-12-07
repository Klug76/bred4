#include <stdlib.h>
#include <string.h>
#include "brd_alloc.h"
#include "brd_oom.h"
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

uint32_t brd_gap_grow_bytes(const BrdGap *g, uint32_t need)
{
    uint32_t cur = g->gap_end - g->gap_start;
    if (cur >= need) return 0;
    uint32_t add = need - cur;
    if (add < BRD_GAP_GROW) add = BRD_GAP_GROW;
    /* Typing into a mega line grew the block by 256 bytes at a time and
     * relocated the whole line on every step: reserve 1/8 of the block so
     * a burst of keystrokes costs one move. */
    if (add < g->capacity / 8) add = g->capacity / 8;
    return add;
}

static bool gap_grow(FloPool *pool, BrdGap *g, uint32_t need)
{
    uint32_t add = brd_gap_grow_bytes(g, need);
    if (add == 0) return true;
    if (g->capacity > UINT32_MAX - add) return false;
    uint32_t new_cap = g->capacity + add;
    uint32_t rlen    = g->capacity - g->gap_end;   /* right text length */

    /* flo_try_realloc preserves data and updates *g->handle; on failure
     * the old block and this struct are untouched. */
    if (!flo_try_realloc(pool, *g->handle, new_cap, 0)) return false;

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
    BrdGap *g = (BrdGap *)brd_calloc(1, sizeof(*g));
    if (!g) {
        brd_oom_report("malloc", "brd_gap.create_ctrl", sizeof(*g), NULL);
        return NULL;
    }

    uint32_t cap = len + BRD_GAP_INITIAL;
    g->handle = flo_try_alloc(pool, cap, 0);
    if (!g->handle) {
        free(g);
        return NULL;
    }

    /* Text on the left; gap fills the rest (gap is at the end). */
    g->capacity  = cap;
    g->gap_start = len;
    g->gap_end   = cap;

    if (text && len > 0)
        memcpy((uint8_t *)*g->handle, text, len);

    return g;
}

BrdGap *brd_gap_create_parts(FloPool *pool,
                             const uint8_t *a, uint32_t alen,
                             const uint8_t *b, uint32_t blen)
{
    BrdGap *g = (BrdGap *)brd_calloc(1, sizeof(*g));
    if (!g) {
        brd_oom_report("malloc", "brd_gap.create_parts_ctrl",
                       sizeof(*g), NULL);
        return NULL;
    }

    uint32_t len = alen + blen;
    uint32_t cap = len + BRD_GAP_INITIAL;
    g->handle = flo_try_alloc(pool, cap, 0);
    if (!g->handle) {
        free(g);
        return NULL;
    }

    g->capacity  = cap;
    g->gap_start = len;
    g->gap_end   = cap;

    uint8_t *buf = (uint8_t *)*g->handle;
    if (a && alen > 0) memcpy(buf, a, alen);
    if (b && blen > 0) memcpy(buf + alen, b, blen);
    return g;
}

void brd_gap_destroy(FloPool *pool, BrdGap *g)
{
    if (!g) return;
    if (g->handle && *g->handle)
        flo_free(pool, *g->handle);
    free(g);
}

bool brd_gap_reserve(FloPool *pool, BrdGap *g, uint32_t add)
{
    if (!g || !g->handle || !*g->handle) return false;
    return gap_grow(pool, g, add);
}

void brd_gap_insert_bytes(FloPool *pool, BrdGap *g,
                          uint32_t pos, const uint8_t *src, uint32_t len)
{
    (void)pool;
    if (len == 0) return;
    if (len > g->gap_end - g->gap_start) {
        /* The commit contract: brd_gap_reserve() ran in the prepare
         * phase. A growth here is a missed reserve, not OOM. */
        brd_oom_report("api", "brd_gap.insert.capacity", len, NULL);
        abort();
    }
    gap_move_to(g, pos);
    memcpy((uint8_t *)*g->handle + g->gap_start, src, len);
    g->gap_start += len;
}

void brd_gap_delete(BrdGap *g, uint32_t pos, uint32_t count)
{
    uint32_t len = brd_gap_len(g);
    if (pos >= len) return;
    if (pos + count > len) count = len - pos;
    gap_move_to(g, pos);
    g->gap_end += count;   /* expand gap right to swallow the bytes */
}

void brd_gap_shrink(FloPool *pool, BrdGap *g)
{
    uint32_t len     = brd_gap_len(g);
    uint32_t new_cap = len + BRD_GAP_INITIAL;
    /* keep the growth reserve of a large block (see gap_grow) so a
     * delete does not throw away the headroom typing just paid for */
    if (len >= 4096) new_cap += len / 8;
    if (g->capacity <= new_cap + BRD_GAP_GROW) return;
    gap_move_to(g, len);
    flo_realloc(pool, *g->handle, new_cap, 0);
    g->capacity = new_cap;
    g->gap_end  = new_cap;
}

uint32_t brd_gap_flatten_to(const BrdGap *g, uint8_t *dst)
{
    const uint8_t *buf = (const uint8_t *)*g->handle;
    uint32_t rlen = g->capacity - g->gap_end;
    memcpy(dst,                buf,              g->gap_start);
    memcpy(dst + g->gap_start, buf + g->gap_end, rlen);
    return g->gap_start + rlen;
}

void brd_gap_park(BrdGap *g)
{
    uint32_t right = g->capacity - g->gap_end;
    if (!right) return;
    uint8_t *buf = (uint8_t *)*g->handle;
    memmove(buf + g->gap_start, buf + g->gap_end, right);
    g->gap_start += right;
    g->gap_end    = g->capacity;
}

uint8_t *brd_gap_extract(const BrdGap *g,
                         uint32_t from, uint32_t to, uint32_t *out_len)
{
    uint32_t len = brd_gap_len(g);
    if (from > len) from = len;
    if (to   > len) to   = len;
    if (to   < from) to  = from;
    uint32_t n = to - from;

    uint8_t *buf = (uint8_t *)brd_malloc(n ? n : 1);
    if (!buf) {
        brd_oom_report("malloc", "brd_gap.extract", n ? n : 1, NULL);
        *out_len = 0;
        return NULL;
    }

    /* The range may straddle the gap: copy the two physical runs. */
    const uint8_t *src = (const uint8_t *)*g->handle;
    uint32_t head_end = to < g->gap_start ? to : g->gap_start;
    if (from < head_end)
        memcpy(buf, src + from, head_end - from);
    if (to > g->gap_start) {
        uint32_t from_r = from > g->gap_start ? from : g->gap_start;
        uint32_t copied = head_end > from ? head_end - from : 0;
        memcpy(buf + copied,
               src + g->gap_end + (from_r - g->gap_start),
               to - from_r);
    }
    *out_len = n;
    return buf;
}
