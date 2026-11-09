#pragma once

#include <stdint.h>
#include "brd_lex.h"

/* Shared span output of the last scanned line: tier A and tier B write the
 * same buffer, cache key and byte -> kind map. */
typedef struct {
    BrdLexSpan *spans;
    uint32_t    span_count;
    uint32_t    span_cap;
    /* First-covering-span lookup for the last computed row: a byte -> kind
     * map built with the spans, so per-position queries are O(1). */
    uint8_t    *kind_map;
    uint32_t    kind_map_cap;
    uint32_t    kind_map_start;
    uint32_t    kind_map_len;
    uint32_t    cache_row;
    uint32_t    cache_start;
    uint32_t    cache_end;
    uint32_t    cache_version;
    uint32_t    cache_gen;
    uint8_t     cache_tier;
} BrdLexSpans;

void lexs_free(BrdLexSpans *s);
void lexs_reset(BrdLexSpans *s);
bool lexs_ensure_cap(BrdLexSpans *s, uint32_t need);
bool lexs_cache_hit(const BrdLexSpans *s, uint32_t row, uint32_t start,
                    uint32_t end, uint32_t version, uint32_t gen,
                    uint8_t tier);
void lexs_store(BrdLexSpans *s, uint32_t row, uint32_t start, uint32_t end,
                uint32_t version, uint32_t gen, uint8_t tier);
void lexs_build_kind_map(BrdLexSpans *s, const BrdLexSpan *spans,
                         uint32_t count, uint32_t start, uint32_t end);
bool lexs_kind_map_at(const BrdLexSpans *s, uint32_t col, uint8_t *kind);
bool lexs_span_kind_in(const BrdLexSpan *spans, int count, uint32_t col,
                       uint8_t *kind);
