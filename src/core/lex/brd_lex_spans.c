#include "brd_lex_spans.h"
#include <stdlib.h>
#include <string.h>

void lexs_free(BrdLexSpans *s)
{
    free(s->spans);
    free(s->kind_map);
    memset(s, 0, sizeof(*s));
}

void lexs_reset(BrdLexSpans *s)
{
    s->cache_row = UINT32_MAX;
    s->cache_version = 0;
    s->cache_gen = 0;
    s->cache_tier = 0;
    s->span_count = 0;
}

bool lexs_ensure_cap(BrdLexSpans *s, uint32_t need)
{
    if (need <= s->span_cap) return true;
    uint32_t cap = s->span_cap ? s->span_cap : 64;
    while (cap < need) {
        if (cap > UINT32_MAX / 2u) {
            cap = need;
            break;
        }
        cap *= 2u;
    }
    BrdLexSpan *p = (BrdLexSpan *)realloc(s->spans,
                                          (size_t)cap * sizeof(*p));
    if (!p) return false;
    s->spans = p;
    s->span_cap = cap;
    return true;
}

bool lexs_cache_hit(const BrdLexSpans *s, uint32_t row, uint32_t start,
                    uint32_t end, uint32_t version, uint32_t gen,
                    uint8_t tier)
{
    return s->cache_version == version && s->cache_gen == gen
        && s->cache_tier == tier && s->cache_row == row
        && s->cache_start == start && s->cache_end == end;
}

void lexs_store(BrdLexSpans *s, uint32_t row, uint32_t start, uint32_t end,
                uint32_t version, uint32_t gen, uint8_t tier)
{
    s->cache_row = row;
    s->cache_start = start;
    s->cache_end = end;
    s->cache_version = version;
    s->cache_gen = gen;
    s->cache_tier = tier;
}

void lexs_build_kind_map(BrdLexSpans *s, const BrdLexSpan *spans,
                         uint32_t count, uint32_t start, uint32_t end)
{
    uint32_t len = end > start ? end - start : 0;
    s->kind_map_len = 0;
    if (len == 0) return;
    if (len > s->kind_map_cap) {
        uint8_t *p = (uint8_t *)realloc(s->kind_map, len);
        if (!p) return;
        s->kind_map = p;
        s->kind_map_cap = len;
    }
    memset(s->kind_map, 0xFF, len);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t sb = spans[i].start;
        uint32_t eb = spans[i].end;
        if (eb <= start || sb >= end) continue;
        if (sb < start) sb = start;
        if (eb > end) eb = end;
        /* Last span wins, as in the renderer and the golden class map:
         * a nested capture overrides the outer scope on its bytes. */
        for (uint32_t b = sb; b < eb; b++)
            s->kind_map[b - start] = spans[i].kind;
    }
    s->kind_map_start = start;
    s->kind_map_len = len;
}

bool lexs_kind_map_at(const BrdLexSpans *s, uint32_t col, uint8_t *kind)
{
    if (s->kind_map_len == 0) return false;
    uint8_t v = 0xFF;
    if (col >= s->kind_map_start && col - s->kind_map_start < s->kind_map_len)
        v = s->kind_map[col - s->kind_map_start];
    if (kind) *kind = v == 0xFF ? BRD_LEX_K_PLAIN : v;
    return true;
}

bool lexs_span_kind_in(const BrdLexSpan *spans, int count, uint32_t col,
                       uint8_t *kind)
{
    bool found = false;
    for (int i = 0; i < count; i++) {
        if (col >= spans[i].start && col < spans[i].end) {
            if (kind) *kind = spans[i].kind;
            found = true;
        }
    }
    if (!found && kind) *kind = BRD_LEX_K_PLAIN;
    return true;
}
