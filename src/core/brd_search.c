#include "brd_search.h"
#include "brd_fold_table.h"
#include "brd_oom.h"
#include "brd_sesc.h"
#include "brd_word.h"
#include <stdlib.h>
#include <string.h>

/*
 * Two-Way byte search (Crochemore–Perrin, 1991) following the musl libc
 * memmem (MIT license): linear worst case, no allocation, and no shift
 * rules that misbehave on periodic needles. The short-needle paths use
 * the same rolling-window idea as musl.
 */

#define MAX(a, b) ((a) > (b) ? (a) : (b))

#define BITOP(a, b, op) \
    ((a)[(size_t)(b) / (8 * sizeof *(a))] op \
        (size_t)1 << ((size_t)(b) % (8 * sizeof *(a))))

static const uint8_t *twobyte_memmem(const uint8_t *h, size_t k,
                                     const uint8_t *n)
{
    uint16_t nw = (uint16_t)((uint32_t)n[0] << 8 | n[1]);
    uint16_t hw = (uint16_t)((uint32_t)h[0] << 8 | h[1]);
    for (h += 2, k -= 2; k; k--, hw = (uint16_t)((uint32_t)hw << 8 | *h++))
        if (hw == nw) return h - 2;
    return hw == nw ? h - 2 : NULL;
}

static const uint8_t *threebyte_memmem(const uint8_t *h, size_t k,
                                       const uint8_t *n)
{
    uint32_t nw = (uint32_t)n[0] << 24 | (uint32_t)n[1] << 16
                | (uint32_t)n[2] << 8;
    uint32_t hw = (uint32_t)h[0] << 24 | (uint32_t)h[1] << 16
                | (uint32_t)h[2] << 8;
    for (h += 3, k -= 3; k; k--, hw = (hw | *h++) << 8)
        if (hw == nw) return h - 3;
    return hw == nw ? h - 3 : NULL;
}

static const uint8_t *fourbyte_memmem(const uint8_t *h, size_t k,
                                      const uint8_t *n)
{
    uint32_t nw = (uint32_t)n[0] << 24 | (uint32_t)n[1] << 16
                | (uint32_t)n[2] << 8 | (uint32_t)n[3];
    uint32_t hw = (uint32_t)h[0] << 24 | (uint32_t)h[1] << 16
                | (uint32_t)h[2] << 8 | (uint32_t)h[3];
    for (h += 4, k -= 4; k; k--, hw = (uint32_t)hw << 8 | *h++)
        if (hw == nw) return h - 4;
    return hw == nw ? h - 4 : NULL;
}

static const uint8_t *twoway_memmem(const uint8_t *h, const uint8_t *z,
                                    const uint8_t *n, size_t l)
{
    size_t i, ip, jp, k, p, ms, p0, mem, mem0;
    size_t byteset[32 / sizeof(size_t)] = { 0 };
    size_t shift[256] = { 0 };

    for (i = 0; i < l; i++)
        BITOP(byteset, n[i], |=), shift[n[i]] = i + 1;

    /* maximal suffix with the ascending order */
    ip = (size_t)-1; jp = 0; k = p = 1;
    while (jp + k < l) {
        if (n[ip + k] == n[jp + k]) {
            if (k == p) {
                jp += p;
                k = 1;
            } else {
                k++;
            }
        } else if (n[ip + k] > n[jp + k]) {
            jp += k;
            k = 1;
            p = jp - ip;
        } else {
            ip = jp++;
            k = p = 1;
        }
    }
    ms = ip;
    p0 = p;

    /* and with the descending order */
    ip = (size_t)-1; jp = 0; k = p = 1;
    while (jp + k < l) {
        if (n[ip + k] == n[jp + k]) {
            if (k == p) {
                jp += p;
                k = 1;
            } else {
                k++;
            }
        } else if (n[ip + k] < n[jp + k]) {
            jp += k;
            k = 1;
            p = jp - ip;
        } else {
            ip = jp++;
            k = p = 1;
        }
    }
    if (ip + 1 > ms + 1) ms = ip;
    else p = p0;

    if (memcmp(n, n + p, ms + 1)) {
        mem0 = 0;
        p = MAX(ms, l - ms - 1) + 1;
    } else {
        mem0 = l - p;
    }
    mem = 0;

    for (;;) {
        if ((size_t)(z - h) < l) return NULL;

        if (BITOP(byteset, h[l - 1], &)) {
            k = l - shift[h[l - 1]];
            if (k) {
                if (k < mem) k = mem;
                h += k;
                mem = 0;
                continue;
            }
        } else {
            h += l;
            mem = 0;
            continue;
        }

        for (k = MAX(ms + 1, mem); k < l && n[k] == h[k]; k++) {
        }
        if (k < l) {
            h += k - ms;
            mem = 0;
            continue;
        }
        for (k = ms + 1; k > mem && n[k - 1] == h[k - 1]; k--)
            ;
        if (k <= mem) return h;
        h += p;
        mem = mem0;
    }
}

const uint8_t *brd_memmem(const uint8_t *hay, size_t hay_len,
                          const uint8_t *needle, size_t needle_len)
{
    const uint8_t *h;

    if (needle_len == 0) return hay;
    if (hay_len < needle_len) return NULL;

    h = (const uint8_t *)memchr(hay, *needle, hay_len);
    if (!h || needle_len == 1) return h;

    size_t k = hay_len - (size_t)(h - hay);
    if (k < needle_len) return NULL;
    if (needle_len == 2) return twobyte_memmem(h, k, needle);
    if (needle_len == 3) return threebyte_memmem(h, k, needle);
    if (needle_len == 4) return fourbyte_memmem(h, k, needle);
    return twoway_memmem(h, h + k, needle, needle_len);
}

/* ── matcher ────────────────────────────────────────────────────────── */

typedef struct {
    const uint8_t *pat;          /* padded copy of the query bytes     */
    uint32_t       pat_len;
    uint32_t      *pat_cp;       /* caseless: folded pattern codepoints */
    uint32_t       pat_cp_count;
    bool           fold;
    bool           whole_word;
    BrdFindRange   range;        /* copied from the query; active = on  */
} BrdMatcher;

static bool word_ok(const BrdMatcher *m, const uint8_t *t, uint32_t len,
                    uint32_t start, uint32_t end)
{
    if (!m->whole_word) return true;
    if (start > 0 && brd_word_cluster_is_word_before(t, len, start))
        return false;
    if (end < len && brd_word_cluster_is_word(t, len, end))
        return false;
    return true;
}

static bool match_at(const BrdMatcher *m, const uint8_t *t, uint32_t len,
                     uint32_t off, uint32_t *out_len)
{
    if (m->fold) {
        uint32_t p = off;
        for (uint32_t i = 0; i < m->pat_cp_count; i++) {
            if (p >= len) return false;
            if (brd_uni_fold(brd_sesc_cp_at(t + p, len - p))
                != m->pat_cp[i])
                return false;
            p += brd_sesc_seq_len(t + p, len - p);
        }
        *out_len = p - off;
        return true;
    }
    if (len - off < m->pat_len) return false;
    if (memcmp(t + off, m->pat, m->pat_len) != 0) return false;
    *out_len = m->pat_len;
    return true;
}

/* First accepted match in the line at or after byte offset `from`; the
 * match must fit before `limit` (exclusive). `len` stays the full line
 * length so whole-word context is document-wide. */
static bool line_next(const BrdMatcher *m, const uint8_t *t, uint32_t len,
                      uint32_t from, uint32_t limit,
                      uint32_t *out_col, uint32_t *out_len)
{
    if (!t || len == 0) return false;
    if (limit > len) limit = len;
    if (from > limit) from = limit;

    if (m->fold) {
        uint32_t p = from;
        while (p < limit) {
            uint32_t n = brd_sesc_seq_len(t + p, limit - p);
            if (brd_uni_fold(brd_sesc_cp_at(t + p, limit - p))
                    == m->pat_cp[0]) {
                uint32_t mlen;
                if (match_at(m, t, limit, p, &mlen)
                    && word_ok(m, t, len, p, p + mlen)) {
                    *out_col = p;
                    *out_len = mlen;
                    return true;
                }
            }
            p += n ? n : 1;
        }
        return false;
    }

    uint32_t p = from;
    for (;;) {
        if (limit - p < m->pat_len) return false;
        const uint8_t *h = brd_memmem(t + p, limit - p, m->pat, m->pat_len);
        if (!h) return false;
        uint32_t col = (uint32_t)(h - t);
        if (word_ok(m, t, len, col, col + m->pat_len)) {
            *out_col = col;
            *out_len = m->pat_len;
            return true;
        }
        p = col + 1;
    }
}

typedef bool (*BrdMatchFn)(void *ctx, int32_t row, const BrdFindMatch *m);

static bool scan_doc(BrdDoc *doc, const BrdMatcher *m,
                     BrdMatchFn fn, void *ctx)
{
    int32_t r0 = 0;
    int32_t r1 = doc->line_count - 1;
    if (m->range.active) {
        r0 = m->range.row0;
        r1 = m->range.row1;
        if (r0 < 0) r0 = 0;
        if (r1 >= doc->line_count) r1 = doc->line_count - 1;
        /* an empty or inverted range matches nothing */
        if (r0 > r1) return true;
    }

    for (int32_t r = r0; r <= r1; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        if (!lb.ptr || lb.len == 0) continue;

        uint32_t from = 0;
        uint32_t limit = lb.len;
        if (m->range.active) {
            if (r == r0)
                from = m->range.col0 > lb.len ? lb.len : m->range.col0;
            if (r == r1)
                limit = m->range.col1 > lb.len ? lb.len : m->range.col1;
            if (from >= limit) continue;
        }

        uint32_t off = from, col, mlen;
        while (line_next(m, lb.ptr, lb.len, off, limit, &col, &mlen)) {
            BrdFindMatch hit = { r, col, mlen };
            if (!fn(ctx, r, &hit)) return false;
            off = col + mlen;
        }
    }
    return true;
}

static bool matcher_init(BrdMatcher *m, const BrdFindQuery *q, uint8_t **store)
{
    *store = NULL;
    if (!q || !q->bytes || q->len == 0) return false;

    BrdTextAudit audit;
    if (!brd_sesc_audit(q->bytes, q->len, &audit)) return false;

    m->fold = (q->flags & BRD_FIND_MATCH_CASE) == 0;
    m->whole_word = (q->flags & BRD_FIND_WHOLE_WORD) != 0;
    m->range = q->range;
    m->pat_cp = NULL;
    m->pat_cp_count = 0;

    uint8_t *pat = (uint8_t *)malloc((size_t)q->len + 2);
    if (!pat) {
        brd_oom_report("malloc", "brd_search.pattern", (size_t)q->len + 2, NULL);
        return false;
    }
    memcpy(pat, q->bytes, q->len);
    pat[q->len] = 0;
    pat[q->len + 1] = 0;
    *store = pat;
    m->pat = pat;
    m->pat_len = q->len;

    if (m->fold) {
        uint32_t count = 0;
        for (uint32_t p = 0; p < q->len; ) {
            p += brd_sesc_seq_len(pat + p, q->len - p);
            count++;
        }
        uint32_t *cps = (uint32_t *)malloc((size_t)(count ? count : 1)
                                           * sizeof(uint32_t));
        if (!cps) {
            brd_oom_report("malloc", "brd_search.pattern_cp",
                           (size_t)count * sizeof(uint32_t), NULL);
            free(pat);
            *store = NULL;
            m->pat = NULL;
            m->pat_len = 0;
            return false;
        }
        uint32_t i = 0;
        for (uint32_t p = 0; p < q->len; ) {
            cps[i++] = brd_uni_fold(brd_sesc_cp_at(pat + p, q->len - p));
            p += brd_sesc_seq_len(pat + p, q->len - p);
        }
        m->pat_cp = cps;
        m->pat_cp_count = i;
    }
    return true;
}

static void matcher_free(BrdMatcher *m, uint8_t *store)
{
    free(store);
    free(m->pat_cp);
}

/* ── document scan ──────────────────────────────────────────────────── */

typedef struct {
    int32_t      from_row;
    uint32_t     from_col;
    bool         backward;
    int32_t      index;
    bool         found;
    BrdFindMatch hit;
    int32_t      hit_rank;
} SearchCtx;

static bool search_sink(void *vctx, int32_t row, const BrdFindMatch *m)
{
    SearchCtx *c = (SearchCtx *)vctx;
    c->index++;
    bool qualifies;
    if (!c->backward)
        qualifies = row > c->from_row
                 || (row == c->from_row && m->col >= c->from_col);
    else
        qualifies = row < c->from_row
                 || (row == c->from_row
                     && (uint64_t)m->col + m->len <= c->from_col);
    if (qualifies && (!c->found || c->backward)) {
        c->hit = *m;
        c->hit_rank = c->index;
        c->found = true;
    }
    return true;
}

/* Clamp a navigation anchor into the document and the query range. Both
 * search entry points share it so their hit and rank never diverge. */
static void clamp_search_from(BrdDoc *doc, const BrdFindQuery *q,
                              int32_t *from_row, uint32_t *from_col)
{
    if (*from_row < 0) {
        *from_row = 0;
        *from_col = 0;
    }
    if (*from_row >= doc->line_count) {
        *from_row = doc->line_count - 1;
        *from_col = brd_doc_line_len(doc, *from_row);
    }
    if (q->range.active) {
        int32_t r0 = q->range.row0;
        int32_t r1 = q->range.row1;
        if (r0 < 0) r0 = 0;
        if (r1 >= doc->line_count) r1 = doc->line_count - 1;
        if (*from_row < r0
            || (*from_row == r0 && *from_col < q->range.col0)) {
            *from_row = r0;
            *from_col = q->range.col0;
        }
        if (*from_row > r1
            || (*from_row == r1 && *from_col > q->range.col1)) {
            *from_row = r1;
            *from_col = q->range.col1;
        }
        if (*from_row < 0) *from_row = 0;
        if (*from_row >= doc->line_count)
            *from_row = doc->line_count - 1;
    }
    uint32_t line_len = brd_doc_line_len(doc, *from_row);
    if (*from_col > line_len) *from_col = line_len;
}

bool brd_find_search(BrdDoc *doc, const BrdFindQuery *q,
                     int32_t from_row, uint32_t from_col, bool backward,
                     BrdFindMatch *hit, BrdFindStats *stats)
{
    if (stats) {
        stats->total = 0;
        stats->rank = 0;
    }
    if (!doc || doc->line_count <= 0) return false;

    clamp_search_from(doc, q, &from_row, &from_col);

    BrdMatcher m;
    uint8_t *store = NULL;
    if (!matcher_init(&m, q, &store)) return false;

    SearchCtx ctx = { from_row, from_col, backward, 0, false, { 0, 0, 0 }, 0 };
    scan_doc(doc, &m, search_sink, &ctx);

    matcher_free(&m, store);

    if (stats) {
        stats->total = ctx.index;
        stats->rank = ctx.found ? ctx.hit_rank : 0;
    }
    if (ctx.found && hit) *hit = ctx.hit;
    return ctx.found;
}

typedef struct {
    int32_t      from_row;
    uint32_t     from_col;
    bool         backward;
    int32_t      index;
    int32_t      rank;
    bool         found;
    BrdFindMatch hit;
} NextCtx;

/* Forward: the first qualifying hit ends the scan. Backward: the last
 * qualifying hit is known once the scan leaves from_row, so the tail is
 * skipped. The index still counts from the range start — rank stays exact,
 * only the document-wide total is left uncomputed. */
static bool next_sink(void *vctx, int32_t row, const BrdFindMatch *m)
{
    NextCtx *c = (NextCtx *)vctx;
    if (c->backward && row > c->from_row) return false;
    c->index++;
    bool qualifies;
    if (!c->backward)
        qualifies = row > c->from_row
                 || (row == c->from_row && m->col >= c->from_col);
    else
        qualifies = row < c->from_row
                 || (row == c->from_row
                     && (uint64_t)m->col + m->len <= c->from_col);
    if (qualifies) {
        c->hit = *m;
        c->rank = c->index;
        c->found = true;
        if (!c->backward) return false;
    }
    return true;
}

bool brd_find_next(BrdDoc *doc, const BrdFindQuery *q,
                   int32_t from_row, uint32_t from_col, bool backward,
                   BrdFindMatch *hit, int32_t *out_rank)
{
    if (out_rank) *out_rank = 0;
    if (!doc || doc->line_count <= 0) return false;

    clamp_search_from(doc, q, &from_row, &from_col);

    BrdMatcher m;
    uint8_t *store = NULL;
    if (!matcher_init(&m, q, &store)) return false;

    NextCtx ctx = { from_row, from_col, backward, 0, 0, false, { 0, 0, 0 } };
    scan_doc(doc, &m, next_sink, &ctx);

    matcher_free(&m, store);

    if (!ctx.found) return false;
    if (hit) *hit = ctx.hit;
    if (out_rank) *out_rank = ctx.rank;
    return true;
}

typedef struct {
    BrdFindMatch *arr;
    int32_t       count;   /* stored */
    int32_t       cap;
    int32_t       total;   /* seen */
    int32_t       max;     /* 0 = unlimited */
    bool          oom;
} CollectCtx;

static bool collect_sink(void *vctx, int32_t row, const BrdFindMatch *m)
{
    (void)row;
    CollectCtx *c = (CollectCtx *)vctx;
    c->total++;
    if (c->max > 0 && c->count >= c->max) return true;
    if (c->count == c->cap) {
        int32_t ncap = c->cap ? c->cap * 2 : 64;
        BrdFindMatch *na = (BrdFindMatch *)realloc(
            c->arr, (size_t)ncap * sizeof(BrdFindMatch));
        if (!na) {
            c->oom = true;
            return false;
        }
        c->arr = na;
        c->cap = ncap;
    }
    c->arr[c->count++] = *m;
    return true;
}

static bool collect_impl(BrdDoc *doc, const BrdFindQuery *q, int32_t cap,
                         BrdFindMatch **out_matches, int32_t *out_count,
                         int32_t *out_total)
{
    if (out_matches) *out_matches = NULL;
    if (out_count) *out_count = 0;
    if (out_total) *out_total = 0;
    if (!doc || doc->line_count <= 0 || !out_matches || !out_count)
        return false;

    BrdMatcher m;
    uint8_t *store = NULL;
    if (!matcher_init(&m, q, &store)) return false;

    CollectCtx ctx = { NULL, 0, 0, 0, cap, false };
    bool complete = scan_doc(doc, &m, collect_sink, &ctx);

    matcher_free(&m, store);

    if (!complete) {
        free(ctx.arr);
        if (ctx.oom)
            brd_oom_report("malloc", "brd_search.collect",
                           (size_t)ctx.cap * sizeof(BrdFindMatch), NULL);
        return false;
    }
    *out_matches = ctx.arr;
    *out_count = ctx.count;
    if (out_total) *out_total = ctx.total;
    return true;
}

bool brd_find_collect(BrdDoc *doc, const BrdFindQuery *q,
                      BrdFindMatch **out_matches, int32_t *out_count)
{
    return collect_impl(doc, q, 0, out_matches, out_count, NULL);
}

bool brd_find_collect_capped(BrdDoc *doc, const BrdFindQuery *q, int32_t cap,
                             BrdFindMatch **out_matches, int32_t *out_count,
                             int32_t *out_total)
{
    return collect_impl(doc, q, cap, out_matches, out_count, out_total);
}

static bool count_sink(void *vctx, int32_t row, const BrdFindMatch *m)
{
    (void)row;
    (void)m;
    (*(int32_t *)vctx)++;
    return true;
}

bool brd_find_count(BrdDoc *doc, const BrdFindQuery *q, int32_t *out_total)
{
    if (out_total) *out_total = 0;
    if (!doc || doc->line_count <= 0 || !out_total) return false;

    BrdMatcher m;
    uint8_t *store = NULL;
    if (!matcher_init(&m, q, &store)) return false;

    int32_t total = 0;
    (void)scan_doc(doc, &m, count_sink, &total);

    matcher_free(&m, store);

    *out_total = total;
    return true;
}
