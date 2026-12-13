#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "brd_doc.h"

/*
 * brd_search.h — literal search over internal document bytes (M7).
 *
 * Text is always the internal form (UTF-8 + byte escapes, see brd_doc.h),
 * so a query matches identically for every file encoding. The pattern must
 * be sanitized internal text without escapes (brd_sesc_sanitize_external):
 * such a pattern can never match inside an escape sequence, so escapes are
 * structurally invisible to search.
 *
 * Matches of one query are enumerated forward, non-overlapping (the next
 * candidate starts at the previous match end). Next/previous navigation,
 * the "N of M" counter and replace-all share this one enumeration, so
 * they cannot disagree. One call answers everything in a single linear
 * pass over the document.
 */

enum {
    BRD_FIND_MATCH_CASE = 1u << 0,   /* byte-exact instead of caseless */
    BRD_FIND_WHOLE_WORD = 1u << 1,   /* both neighbours are non-word   */
};

/* brd_edit_find_state/brd_edit_find_next report this total when the
 * navigation fast path did not compute the document-wide count. */
#define BRD_FIND_TOTAL_UNKNOWN (-1)

/* Optional stream range (Find in Selection). The span is half-open:
 * a match must lie entirely inside [row0/col0 .. row1/col1). An active
 * empty or inverted range yields no matches; `active == false` scans the
 * whole document. Zero initializers keep the range off. */
typedef struct {
    bool     active;
    int32_t  row0;
    uint32_t col0;
    int32_t  row1;
    uint32_t col1;
} BrdFindRange;

typedef struct {
    uint32_t       flags;
    const uint8_t *bytes;   /* sanitized internal UTF-8, no escapes */
    uint32_t       len;
    BrdFindRange   range;   /* keep last; `{ flags, bytes, len }` fails -Wextra */
} BrdFindQuery;

typedef struct {
    int32_t total;   /* matches in the whole document (or in the range) */
    int32_t rank;    /* 1-based index of the returned hit; 0 = none     */
} BrdFindStats;

/* First occurrence of needle in haystack, or NULL. An empty needle yields
 * hay; a needle longer than the haystack yields NULL. Two-Way
 * (Crochemore–Perrin) search: O(n) worst case, no allocation. */
const uint8_t *brd_memmem(const uint8_t *hay, size_t hay_len,
                          const uint8_t *needle, size_t needle_len);

/* One pass over the document:
 *   backward == false — the first match starting at or after
 *                       (from_row, from_col);
 *   backward == true  — the last match ending at or before
 *                       (from_row, from_col).
 * hit (nullable) is left untouched when nothing qualifies. stats
 * (nullable) always receives the document-wide total and the hit's rank.
 * Returns false for an invalid/empty query or when nothing qualifies. */
bool brd_find_search(BrdDoc *doc, const BrdFindQuery *q,
                     int32_t from_row, uint32_t from_col, bool backward,
                     BrdFindMatch *hit, BrdFindStats *stats);

/* Navigation fast path: same hit and rank as brd_find_search, but the scan
 * stops as soon as the hit is knowable (forward: at the hit; backward: on
 * leaving from_row), so the document-wide total is NOT computed. out_rank
 * (nullable) is 1-based from the range start, like BrdFindStats.rank.
 * out_total (nullable) receives the exact total only when the scan ran to
 * the end of the range anyway: a forward miss always does, a backward one
 * only when the range ended at from_row. It is left untouched otherwise.
 * A false result only covers the scanned part; the caller's wrap pass
 * decides "no matches at all". Pair with brd_find_count for the counter. */
bool brd_find_next(BrdDoc *doc, const BrdFindQuery *q,
                   int32_t from_row, uint32_t from_col, bool backward,
                   BrdFindMatch *hit, int32_t *out_rank,
                   int32_t *out_total);

/* All matches in document order (malloc'd array, caller frees). Used by
 * replace-all after confirmation. False on OOM or an invalid query. */
bool brd_find_collect(BrdDoc *doc, const BrdFindQuery *q,
                      BrdFindMatch **out_matches, int32_t *out_count);

/* Same, but stores at most `cap` matches (<= 0 = unlimited) while still
 * counting the document total; the live-highlight path uses this so a
 * pathological match count cannot blow the allocation. */
bool brd_find_collect_capped(BrdDoc *doc, const BrdFindQuery *q, int32_t cap,
                             BrdFindMatch **out_matches, int32_t *out_count,
                             int32_t *out_total);

/* Test seam: the next match collection fails once (the search path
 * allocates with plain malloc, so brd_alloc_fail_at cannot reach it). */
void brd_search_debug_fail_collect_once(void);

/* Document-wide total with no match array: one full pass, used by the
 * deferred counter after brd_find_next and by callers that only need M. */
bool brd_find_count(BrdDoc *doc, const BrdFindQuery *q, int32_t *out_total);

/* Counter cache: the range-relative total for one query, kept by the
 * owner (BrdEditState). The key is the whole query identity — document
 * instance, content version, flags, range and the pattern bytes — so a
 * caller that forgets an explicit invalidation still cannot read a stale
 * count. Pattern bytes are copied (a hash collision would show a wrong
 * M). Caller-owned, no globals: the house cache style. */
typedef struct {
    bool         valid;
    uint32_t     doc_id;
    uint32_t     content_version;
    uint32_t     flags;
    BrdFindRange range;
    uint8_t     *pattern;
    uint32_t     pattern_len;
    int32_t      total;
} BrdFindCountCache;

void brd_find_count_cache_clear(BrdFindCountCache *c);

/* Store a total the caller already computed (a collect/search seed). */
void brd_find_count_cache_store(BrdDoc *doc, const BrdFindQuery *q,
                                BrdFindCountCache *c, int32_t total);

/* Lookup only: true when the cache holds q's total; never scans. */
bool brd_find_count_cache_get(const BrdDoc *doc, const BrdFindQuery *q,
                              const BrdFindCountCache *c,
                              int32_t *out_total);

/* Get or count: a miss runs brd_find_count and stores the result. False
 * only when the count failed (invalid query, OOM). c may be NULL. */
bool brd_find_count_cached(BrdDoc *doc, const BrdFindQuery *q,
                           BrdFindCountCache *c, int32_t *out_total);
