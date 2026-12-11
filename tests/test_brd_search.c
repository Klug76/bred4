#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_brd_search.c — literal search over internal bytes.
 *
 * Covers the Two-Way memmem (including the periodic-needle traps of
 * shift-based searches), the non-overlapping match enumeration shared by
 * navigation/counter/replace-all, caseless folding (ASCII and Cyrillic
 * decoded from different file encodings alike), whole-word boundaries,
 * and the escape invisibility of sanitized patterns.
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_search.h"
#include "core/brd_view.h"
#include "core/brd_alloc.h"
#include "test_vmem.h"
#include <string.h>
#include <stdlib.h>

/* ── fixture ────────────────────────────────────────────────────────── */

struct SearchFixture { FloPool *pool; BrdDoc *doc; BrdFile *file; };

UTEST_F_SETUP(SearchFixture)
{
    utest_fixture->pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
    utest_fixture->doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(utest_fixture->doc != NULL);
    utest_fixture->file = NULL;
}

UTEST_F_TEARDOWN(SearchFixture)
{
    (void)utest_result;
    brd_doc_close(utest_fixture->doc);
    if (utest_fixture->file) brd_file_close(utest_fixture->file);
    size_t live = 0, bytes = 0;
    flo_live_state(utest_fixture->pool, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);
    flo_self_test(utest_fixture->pool, false);
    flo_pool_destroy(utest_fixture->pool);
}

static BrdDoc *load_bytes(struct SearchFixture *f, const uint8_t *bytes,
                          size_t len, BrdEncoding enc)
{
    brd_doc_close(f->doc);
    if (f->file) brd_file_close(f->file);
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) return NULL;
    memcpy(buf, bytes, len);
    buf[len] = 0;
    buf[len + 1] = 0;
    f->file = brd_file_from_mem_enc(buf, len, enc);
    if (!f->file) return NULL;
    f->doc = brd_doc_from_file(f->file, f->pool);
    return f->doc;
}

static BrdDoc *load_utf8(struct SearchFixture *f, const char *text)
{
    return load_bytes(f, (const uint8_t *)text, strlen(text), BRD_ENC_UTF8);
}

static bool find_in(BrdDoc *doc, const char *pat, uint32_t flags,
                    int32_t from_row, uint32_t from_col, bool backward,
                    BrdFindMatch *hit, BrdFindStats *stats)
{
    BrdFindQuery q = { .flags = flags, .bytes = (const uint8_t *)pat, .len = (uint32_t)strlen(pat) };
    return brd_find_search(doc, &q, from_row, from_col, backward, hit, stats);
}

static bool find_next_in(BrdDoc *doc, const char *pat, uint32_t flags,
                         int32_t from_row, uint32_t from_col, bool backward,
                         BrdFindMatch *hit, int32_t *rank)
{
    BrdFindQuery q = { .flags = flags, .bytes = (const uint8_t *)pat, .len = (uint32_t)strlen(pat) };
    return brd_find_next(doc, &q, from_row, from_col, backward, hit, rank,
                          NULL);
}

static bool hit_is(const BrdFindMatch *m, int32_t row, uint32_t col,
                   uint32_t len)
{
    return m->row == row && m->col == col && m->len == len
        && m->end_row == row && m->end_col == col + len;
}

static bool span_is(const BrdFindMatch *m, int32_t row, uint32_t col,
                    uint32_t len, int32_t end_row, uint32_t end_col)
{
    return m->row == row && m->col == col && m->len == len
        && m->end_row == end_row && m->end_col == end_col;
}

static bool same_hit(const BrdFindMatch *a, const BrdFindMatch *b)
{
    return a->row == b->row && a->col == b->col && a->len == b->len
        && a->end_row == b->end_row && a->end_col == b->end_col;
}

/* ── memmem ──────────────────────────────────────────────────────────── */

static const uint8_t *naive_find(const uint8_t *h, size_t n,
                                 const uint8_t *p, size_t m)
{
    if (m == 0) return h;
    if (n < m) return NULL;
    for (size_t i = 0; i + m <= n; i++)
        if (memcmp(h + i, p, m) == 0) return h + i;
    return NULL;
}

UTEST(BrdSearch, MemmemBasics)
{
    static const uint8_t hay[] = "xxabcxxabcdxx";
    const size_t n = sizeof(hay) - 1;

    ASSERT_TRUE(brd_memmem(hay, n, (const uint8_t *)"abc", 3) == hay + 2);
    ASSERT_TRUE(brd_memmem(hay, n, (const uint8_t *)"abcd", 4) == hay + 7);
    ASSERT_TRUE(brd_memmem(hay, n, (const uint8_t *)"x", 1) == hay);
    ASSERT_TRUE(brd_memmem(hay, n, (const uint8_t *)"xx", 2) == hay);
    ASSERT_TRUE(brd_memmem(hay, n, (const uint8_t *)"abcde", 5) == NULL);
    ASSERT_TRUE(brd_memmem(hay, n, (const uint8_t *)"abcdx", 5) == hay + 7);
    ASSERT_TRUE(brd_memmem(hay, n, (const uint8_t *)"abcdz", 5) == NULL);
    ASSERT_TRUE(brd_memmem(hay, n, (const uint8_t *)"zz", 2) == NULL);
    ASSERT_TRUE(brd_memmem(hay, n, (const uint8_t *)"", 0) == hay);
    ASSERT_TRUE(brd_memmem(hay, 0, (const uint8_t *)"x", 1) == NULL);
    ASSERT_TRUE(brd_memmem(hay, 3, (const uint8_t *)"xxxx", 4) == NULL);

    /* high bytes are opaque */
    static const uint8_t hb[] = { 0xC3, 0x97, 0xED, 0xB3, 0xBF, 0xC3, 0x97 };
    static const uint8_t absent[] = { 0x97, 0xC3, 0xBF };
    ASSERT_TRUE(brd_memmem(hb, sizeof(hb), hb + 5, 2) == hb);
    ASSERT_TRUE(brd_memmem(hb, sizeof(hb), hb + 2, 3) == hb + 2);
    ASSERT_TRUE(brd_memmem(hb, sizeof(hb), absent, 3) == NULL);
}

UTEST(BrdSearch, MemmemExhaustiveBinary)
{
    static const size_t max_pat = 7, max_txt = 10;
    const char *alpha = "ab";

    for (size_t plen = 1; plen <= max_pat; plen++) {
        uint8_t pat[8];
        for (unsigned pm = 0; pm < (1u << (unsigned)plen); pm++) {
            for (size_t i = 0; i < plen; i++)
                pat[i] = (uint8_t)alpha[(pm >> (unsigned)i) & 1u];
            for (size_t tlen = 0; tlen <= max_txt; tlen++) {
                uint8_t txt[12];
                for (unsigned tm = 0; tm < (1u << (unsigned)tlen); tm++) {
                    for (size_t i = 0; i < tlen; i++)
                        txt[i] = (uint8_t)alpha[(tm >> (unsigned)i) & 1u];
                    const uint8_t *want = naive_find(txt, tlen, pat, plen);
                    const uint8_t *got = brd_memmem(txt, tlen, pat, plen);
                    ASSERT_TRUE(want == got);
                }
            }
        }
    }
}

UTEST(BrdSearch, MemmemPeriodicNeedles)
{
    const size_t n = 1u << 20;
    uint8_t *hay = (uint8_t *)malloc(n);
    ASSERT_TRUE(hay != NULL);

    for (size_t i = 0; i < n; i++) hay[i] = (i & 1) ? 'b' : 'a';
    ASSERT_TRUE(brd_memmem(hay, n, (const uint8_t *)"ababababab", 10) == hay);
    ASSERT_TRUE(brd_memmem(hay, n, (const uint8_t *)"bababababa", 10)
                == hay + 1);
    ASSERT_TRUE(brd_memmem(hay, n, (const uint8_t *)"ababababac", 10) == NULL);

    memset(hay, 'a', n);
    uint8_t pat[65];
    memset(pat, 'a', 64);
    pat[64] = 'b';
    ASSERT_TRUE(brd_memmem(hay, n, pat, 65) == NULL);
    hay[n - 1] = 'b';
    ASSERT_TRUE(brd_memmem(hay, n, pat, 65) == hay + n - 65);

    free(hay);
}

/* ── document search ────────────────────────────────────────────────── */

UTEST_F(SearchFixture, ForwardAndBackward)
{
    BrdDoc *d = load_utf8(utest_fixture, "foo bar foo");
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;

    ASSERT_TRUE(find_in(d, "foo", 0, 0, 0, false, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 0, 0, 3));
    ASSERT_EQ(2, st.total);
    ASSERT_EQ(1, st.rank);

    ASSERT_TRUE(find_in(d, "foo", 0, 0, 1, false, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 0, 8, 3));
    ASSERT_EQ(2, st.rank);

    ASSERT_TRUE(find_in(d, "foo", 0, 0, 8, false, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 0, 8, 3));

    ASSERT_TRUE(!find_in(d, "foo", 0, 0, 11, false, &hit, &st));
    ASSERT_EQ(2, st.total);
    ASSERT_EQ(0, st.rank);

    ASSERT_TRUE(find_in(d, "foo", 0, 0, 11, true, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 0, 8, 3));
    ASSERT_EQ(2, st.rank);

    ASSERT_TRUE(find_in(d, "foo", 0, 0, 8, true, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 0, 0, 3));
    ASSERT_EQ(1, st.rank);

    ASSERT_TRUE(find_in(d, "foo", 0, 0, 3, true, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 0, 0, 3));

    ASSERT_TRUE(!find_in(d, "foo", 0, 0, 0, true, &hit, &st));
    ASSERT_EQ(2, st.total);
}

UTEST_F(SearchFixture, NullQueryRejected)
{
    BrdDoc *d = load_utf8(utest_fixture, "abc");
    ASSERT_TRUE(d != NULL);
    BrdFindMatch hit;
    BrdFindStats st;
    ASSERT_FALSE(brd_find_search(d, NULL, 0, 0, false, &hit, &st));
    ASSERT_FALSE(brd_find_next(d, NULL, 0, 0, false, &hit, NULL, NULL));
    BrdFindMatch *all = NULL;
    int32_t count = 0, total = 0;
    ASSERT_FALSE(brd_find_collect(d, NULL, &all, &count));
    ASSERT_FALSE(brd_find_count(d, NULL, &total));
    ASSERT_TRUE(all == NULL);
}

UTEST_F(SearchFixture, NonOverlappingEnumeration)
{
    BrdDoc *d = load_utf8(utest_fixture, "aaaa");
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;

    ASSERT_TRUE(find_in(d, "aa", 0, 0, 0, false, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 0, 0, 2));
    ASSERT_EQ(2, st.total);
    ASSERT_EQ(1, st.rank);

    /* the overlapping occurrence at column 1 is not part of the
     * enumeration; the next one starts at the first match end */
    ASSERT_TRUE(find_in(d, "aa", 0, 0, 1, false, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 0, 2, 2));
    ASSERT_EQ(2, st.rank);

    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"aa", .len = 2 };
    BrdFindMatch *all = NULL;
    int32_t count = -1;
    ASSERT_TRUE(brd_find_collect(d, &q, &all, &count));
    ASSERT_EQ(2, count);
    ASSERT_TRUE(all && hit_is(&all[0], 0, 0, 2) && hit_is(&all[1], 0, 2, 2));
    free(all);
}

UTEST_F(SearchFixture, CollectCapped)
{
    BrdDoc *d = load_utf8(utest_fixture, "foo foo foo");
    ASSERT_TRUE(d != NULL);

    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"foo", .len = 3 };
    BrdFindMatch *all = NULL;
    int32_t count = -1, total = -1;
    ASSERT_TRUE(brd_find_collect_capped(d, &q, 2, &all, &count, &total));
    ASSERT_EQ(2, count);
    ASSERT_EQ(3, total);
    ASSERT_TRUE(all != NULL);
    ASSERT_TRUE(hit_is(&all[0], 0, 0, 3));
    ASSERT_TRUE(hit_is(&all[1], 0, 4, 3));
    free(all);
}

UTEST_F(SearchFixture, CaseFoldingAscii)
{
    BrdDoc *d = load_utf8(utest_fixture, "Foo foo FOO fOo");
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;

    ASSERT_TRUE(find_in(d, "foo", 0, 0, 0, false, &hit, &st));
    ASSERT_EQ(4, st.total);

    ASSERT_TRUE(find_in(d, "FOO", 0, 0, 0, false, &hit, &st));
    ASSERT_EQ(4, st.total);

    ASSERT_TRUE(find_in(d, "foo", BRD_FIND_MATCH_CASE, 0, 0, false, &hit,
                        &st));
    ASSERT_EQ(1, st.total);

    ASSERT_TRUE(find_in(d, "Foo", BRD_FIND_MATCH_CASE, 0, 0, false, &hit,
                        &st));
    ASSERT_EQ(1, st.total);
    ASSERT_TRUE(hit_is(&hit, 0, 0, 3));
}

UTEST_F(SearchFixture, CaseFoldingCyrillic)
{
    BrdDoc *d = load_utf8(utest_fixture,
                          "Привет привет ПРИВЕТ");
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;
    ASSERT_TRUE(find_in(d, "привет", 0, 0, 0, false, &hit, &st));
    ASSERT_EQ(3, st.total);
    ASSERT_TRUE(hit_is(&hit, 0, 0, 12));

    ASSERT_TRUE(find_in(d, "привет", BRD_FIND_MATCH_CASE, 0, 0, false,
                        &hit, &st));
    ASSERT_EQ(1, st.total);
    ASSERT_TRUE(hit_is(&hit, 0, 13, 12));
}

UTEST_F(SearchFixture, CyrillicMatchesAcrossEncodings)
{
    /* Russian "Privet mir" in windows-1251 */
    static const uint8_t cp1251[] = { 0xCF,0xF0,0xE8,0xE2,0xE5,0xF2, 0x20,
                                      0xEC,0xE8,0xF0 };
    BrdDoc *d = load_bytes(utest_fixture, cp1251, sizeof(cp1251),
                           BRD_ENC_CP1251);
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;
    ASSERT_TRUE(find_in(d, "привет", 0, 0, 0, false, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 0, 0, 12));
    ASSERT_EQ(1, st.total);

    /* the same text decoded from UTF-8 behaves identically */
    d = load_utf8(utest_fixture, "Привет мир");
    ASSERT_TRUE(d != NULL);
    ASSERT_TRUE(find_in(d, "ПРИВЕТ", 0, 0, 0, false, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 0, 0, 12));
    ASSERT_EQ(1, st.total);
}

UTEST_F(SearchFixture, WholeWord)
{
    BrdDoc *d = load_utf8(utest_fixture,
                          "foo bar\nfoobar\nmy_foo\n(foo)\nfoo1\nfoo");
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;

    ASSERT_TRUE(find_in(d, "foo", 0, 0, 0, false, &hit, &st));
    ASSERT_EQ(6, st.total);

    ASSERT_TRUE(find_in(d, "foo", BRD_FIND_WHOLE_WORD, 0, 0, false, &hit,
                        &st));
    ASSERT_EQ(3, st.total);
    ASSERT_TRUE(hit_is(&hit, 0, 0, 3));
    ASSERT_EQ(1, st.rank);

    ASSERT_TRUE(find_in(d, "foo", BRD_FIND_WHOLE_WORD, 1, 0, false, &hit,
                        &st));
    ASSERT_TRUE(hit_is(&hit, 3, 1, 3));
    ASSERT_EQ(2, st.rank);

    ASSERT_TRUE(find_in(d, "foo", BRD_FIND_WHOLE_WORD, 4, 0, false, &hit,
                        &st));
    ASSERT_TRUE(hit_is(&hit, 5, 0, 3));
    ASSERT_EQ(3, st.rank);
}

UTEST_F(SearchFixture, WholeWordPunctuation)
{
    BrdDoc *d = load_utf8(utest_fixture, "a++ b ++ c");
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;

    ASSERT_TRUE(find_in(d, "++", 0, 0, 0, false, &hit, &st));
    ASSERT_EQ(2, st.total);

    ASSERT_TRUE(find_in(d, "++", BRD_FIND_WHOLE_WORD, 0, 0, false, &hit,
                        &st));
    ASSERT_EQ(1, st.total);
    ASSERT_TRUE(hit_is(&hit, 0, 6, 2));
}

UTEST_F(SearchFixture, EscapesAreInvisible)
{
    /* 0xFF alone does not decode as UTF-8: it becomes one byte escape */
    static const uint8_t raw[] = { 0xFF, 'a', 'b', 0xFF };
    BrdDoc *d = load_bytes(utest_fixture, raw, sizeof(raw), BRD_ENC_UTF8);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(2u, d->escape_count);

    BrdFindMatch hit;
    BrdFindStats st;

    ASSERT_TRUE(find_in(d, "ab", 0, 0, 0, false, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 0, 3, 2));
    ASSERT_EQ(1, st.total);

    /* the visible escape marker (U+00D7) is not searchable */
    ASSERT_TRUE(!find_in(d, "\xC3\x97", 0, 0, 0, false, &hit, &st));
    ASSERT_EQ(0, st.total);

    /* a pattern carrying an escape sequence is rejected outright */
    BrdFindQuery bad = { .flags = 0, .bytes = raw, .len = 1 };
    ASSERT_TRUE(!brd_find_search(d, &bad, 0, 0, false, &hit, &st));
    ASSERT_EQ(0, st.total);
}

UTEST_F(SearchFixture, QueryEdges)
{
    BrdDoc *d = load_utf8(utest_fixture, "short line");
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;

    ASSERT_TRUE(!find_in(d, "", 0, 0, 0, false, &hit, &st));
    ASSERT_EQ(0, st.total);

    ASSERT_TRUE(!find_in(d, "toolongpattern", 0, 0, 0, false, &hit, &st));
    ASSERT_EQ(0, st.total);

    /* out-of-range start is clamped, not fatal */
    ASSERT_TRUE(!find_in(d, "zzz", 0, 99, 99, false, &hit, &st));
    ASSERT_TRUE(!find_in(d, "zzz", 0, -5, 0, true, &hit, &st));
}

UTEST_F(SearchFixture, MultiLineAndStats)
{
    BrdDoc *d = load_utf8(utest_fixture, "one\ntwo one\nthree\none one");
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;

    /* forward from line 1 skips the line-0 match */
    ASSERT_TRUE(find_in(d, "one", 0, 1, 0, false, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 1, 4, 3));
    ASSERT_EQ(4, st.total);
    ASSERT_EQ(2, st.rank);

    ASSERT_TRUE(find_in(d, "one", 0, 3, 0, false, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 3, 0, 3));
    ASSERT_EQ(3, st.rank);

    ASSERT_TRUE(find_in(d, "one", 0, 3, 4, false, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 3, 4, 3));
    ASSERT_EQ(4, st.rank);

    /* backward from line 2: the last match before it is on line 1 */
    ASSERT_TRUE(find_in(d, "one", 0, 2, 0, true, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 1, 4, 3));
    ASSERT_EQ(2, st.rank);

    /* backward from the very end */
    ASSERT_TRUE(find_in(d, "one", 0, 99, 0, true, &hit, &st));
    ASSERT_TRUE(hit_is(&hit, 3, 4, 3));
    ASSERT_EQ(4, st.rank);
}

UTEST_F(SearchFixture, FindNextMatchesFullSearch)
{
    BrdDoc *d = load_utf8(utest_fixture,
                          "one two one\none\nnone one two\none");
    ASSERT_TRUE(d != NULL);
    static const char *const pats[] = { "one", "o", "two", "zz", "ONE" };
    static const uint32_t flagsets[] = { 0, BRD_FIND_MATCH_CASE,
                                         BRD_FIND_WHOLE_WORD,
                                         BRD_FIND_MATCH_CASE
                                             | BRD_FIND_WHOLE_WORD };
    static const uint32_t cols[] = { 0, 1, 2, 3, 4, 7, 99 };

    for (size_t p = 0; p < sizeof pats / sizeof pats[0]; p++) {
        for (size_t f = 0; f < sizeof flagsets / sizeof flagsets[0]; f++) {
            for (int32_t row = -1; row <= d->line_count; row++) {
                for (size_t c = 0; c < sizeof cols / sizeof cols[0]; c++) {
                    for (int dir = 0; dir < 2; dir++) {
                        bool backward = dir != 0;
                        BrdFindMatch full_hit = { 0, 0, 0, 0, 0 };
                        BrdFindMatch fast_hit = { 0, 0, 0, 0, 0 };
                        BrdFindStats st = { 0, 0 };
                        int32_t rank = -1;
                        bool full = find_in(d, pats[p], flagsets[f], row,
                                            cols[c], backward, &full_hit, &st);
                        bool fast = find_next_in(d, pats[p], flagsets[f], row,
                                                 cols[c], backward, &fast_hit,
                                                 &rank);
                        ASSERT_EQ(full, fast);
                        if (!fast) continue;
                        ASSERT_TRUE(same_hit(&full_hit, &fast_hit));
                        ASSERT_EQ(st.rank, rank);
                    }
                }
            }
        }
    }
}

UTEST_F(SearchFixture, FindNextMatchesFullSearchInRange)
{
    BrdDoc *d = load_utf8(utest_fixture,
                          "one two one\none\nnone one two\none");
    ASSERT_TRUE(d != NULL);
    BrdFindQuery q = { .flags = 0,
                       .bytes = (const uint8_t *)"one", .len = 3,
                       .range = { .active = true, .row0 = 1, .col0 = 0,
                                  .row1 = 3, .col1 = 2 } };

    for (int32_t row = -1; row <= d->line_count; row++) {
        for (uint32_t col = 0; col <= 9; col++) {
            for (int dir = 0; dir < 2; dir++) {
                bool backward = dir != 0;
                BrdFindMatch full_hit = { 0, 0, 0, 0, 0 };
                BrdFindMatch fast_hit = { 0, 0, 0, 0, 0 };
                BrdFindStats st = { 0, 0 };
                int32_t rank = -1;
                bool full = brd_find_search(d, &q, row, col, backward,
                                            &full_hit, &st);
                bool fast = brd_find_next(d, &q, row, col, backward,
                                          &fast_hit, &rank, NULL);
                ASSERT_EQ(full, fast);
                if (!fast) continue;
                ASSERT_TRUE(same_hit(&full_hit, &fast_hit));
                ASSERT_EQ(st.rank, rank);
            }
        }
    }

    int32_t total = -1;
    ASSERT_TRUE(brd_find_count(d, &q, &total));
    ASSERT_EQ(3, total);
}

UTEST_F(SearchFixture, CountMatchesCollect)
{
    BrdDoc *d = load_utf8(utest_fixture,
                          "one two one\none\nnone one two\none");
    ASSERT_TRUE(d != NULL);
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"one", .len = 3 };

    int32_t total = -1;
    ASSERT_TRUE(brd_find_count(d, &q, &total));
    ASSERT_EQ(6, total);

    BrdFindMatch *all = NULL;
    int32_t count = -1;
    ASSERT_TRUE(brd_find_collect(d, &q, &all, &count));
    ASSERT_EQ(count, total);
    free(all);

    BrdFindQuery none = { .flags = 0, .bytes = (const uint8_t *)"zz", .len = 2 };
    total = -1;
    ASSERT_TRUE(brd_find_count(d, &none, &total));
    ASSERT_EQ(0, total);
}

UTEST_F(SearchFixture, CollectMatches)
{
    BrdDoc *d = load_utf8(utest_fixture, "ab ab\nab");
    ASSERT_TRUE(d != NULL);

    BrdFindQuery q = { .flags = BRD_FIND_MATCH_CASE, .bytes = (const uint8_t *)"ab", .len = 2 };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    ASSERT_TRUE(brd_find_collect(d, &q, &all, &count));
    ASSERT_EQ(3, count);
    ASSERT_TRUE(all && hit_is(&all[0], 0, 0, 2)
                && hit_is(&all[1], 0, 3, 2) && hit_is(&all[2], 1, 0, 2));
    free(all);

    BrdFindQuery none = { .flags = 0, .bytes = (const uint8_t *)"zz", .len = 2 };
    all = NULL;
    count = -1;
    ASSERT_TRUE(brd_find_collect(d, &none, &all, &count));
    ASSERT_EQ(0, count);
    ASSERT_TRUE(all == NULL);
}

/* ── multi-line patterns ────────────────────────────────────────────── */

UTEST_F(SearchFixture, MultiLineBasic)
{
    BrdDoc *d = load_utf8(utest_fixture, "foo\nbar\nbaz");
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;

    ASSERT_TRUE(find_in(d, "foo\nbar", 0, 0, 0, false, &hit, &st));
    ASSERT_TRUE(span_is(&hit, 0, 0, 3, 1, 3));
    ASSERT_EQ(1, st.total);
    ASSERT_EQ(1, st.rank);

    /* segment 0 is a line suffix, the last one is a line prefix */
    ASSERT_TRUE(find_in(d, "o\nb", 0, 0, 0, false, &hit, &st));
    ASSERT_TRUE(span_is(&hit, 0, 2, 1, 1, 1));
    ASSERT_EQ(1, st.total);

    ASSERT_TRUE(find_in(d, "bar\nbaz", 0, 0, 0, false, &hit, &st));
    ASSERT_TRUE(span_is(&hit, 1, 0, 3, 2, 3));

    /* the line break is structural: text after it must line up */
    ASSERT_TRUE(!find_in(d, "foo\nbaz", 0, 0, 0, false, &hit, &st));
    ASSERT_EQ(0, st.total);
    ASSERT_TRUE(!find_in(d, "foo\nbar\nbazx", 0, 0, 0, false, &hit, &st));
    ASSERT_EQ(0, st.total);

    /* backward from the very end lands on the same span */
    ASSERT_TRUE(find_in(d, "foo\nbar", 0, 99, 0, true, &hit, &st));
    ASSERT_TRUE(span_is(&hit, 0, 0, 3, 1, 3));
    ASSERT_EQ(1, st.rank);

    /* a multi-line pattern needs at least two lines of room */
    ASSERT_TRUE(!find_in(d, "baz\nbaz", 0, 2, 0, false, &hit, &st));
    ASSERT_EQ(0, st.total);
}

UTEST_F(SearchFixture, MultiLineEmptySegments)
{
    BrdDoc *d = load_utf8(utest_fixture, "a\n\nb");
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;

    /* empty middle segment: the line itself has to be empty */
    ASSERT_TRUE(find_in(d, "a\n\nb", 0, 0, 0, false, &hit, &st));
    ASSERT_TRUE(span_is(&hit, 0, 0, 1, 2, 1));
    ASSERT_EQ(1, st.total);

    /* empty first segment: the match starts at a line break */
    ASSERT_TRUE(find_in(d, "\nb", 0, 0, 0, false, &hit, &st));
    ASSERT_TRUE(span_is(&hit, 1, 0, 0, 2, 1));
    ASSERT_EQ(1, st.total);

    /* empty last segment: the match ends at the next line start */
    ASSERT_TRUE(find_in(d, "a\n", 0, 0, 0, false, &hit, &st));
    ASSERT_TRUE(span_is(&hit, 0, 0, 1, 1, 0));
    ASSERT_EQ(1, st.total);

    /* pure line breaks */
    ASSERT_TRUE(find_in(d, "\n\n", 0, 0, 0, false, &hit, &st));
    ASSERT_TRUE(span_is(&hit, 0, 1, 0, 2, 0));
    ASSERT_EQ(1, st.total);
}

UTEST_F(SearchFixture, MultiLineBreakEnumeration)
{
    BrdDoc *d = load_utf8(utest_fixture, "a\nb\nc");
    ASSERT_TRUE(d != NULL);

    BrdFindQuery q = { .flags = 0,
                       .bytes = (const uint8_t *)"\n", .len = 1 };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    ASSERT_TRUE(brd_find_collect(d, &q, &all, &count));
    ASSERT_EQ(2, count);
    ASSERT_TRUE(all && span_is(&all[0], 0, 1, 0, 1, 0)
                && span_is(&all[1], 1, 1, 0, 2, 0));
    free(all);

    BrdFindMatch hit;
    BrdFindStats st;
    ASSERT_TRUE(find_in(d, "\n", 0, 1, 1, false, &hit, &st));
    ASSERT_TRUE(span_is(&hit, 1, 1, 0, 2, 0));
    ASSERT_EQ(2, st.rank);
}

UTEST_F(SearchFixture, MultiLineFold)
{
    BrdDoc *d = load_utf8(utest_fixture, "FOO\nBar");
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;

    ASSERT_TRUE(find_in(d, "foo\nbar", 0, 0, 0, false, &hit, &st));
    ASSERT_TRUE(span_is(&hit, 0, 0, 3, 1, 3));
    ASSERT_EQ(1, st.total);

    ASSERT_TRUE(!find_in(d, "foo\nbar", BRD_FIND_MATCH_CASE, 0, 0, false,
                         &hit, &st));
    ASSERT_EQ(0, st.total);
}

UTEST_F(SearchFixture, MultiLineFoldEqualBytes)
{
    /* simple fold is per codepoint: U+212A folds to 'k' but takes 3 bytes,
     * so the matched span is in text bytes, not pattern bytes */
    BrdDoc *d = load_utf8(utest_fixture, "\xE2\x84\xAA\nx");
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;
    ASSERT_TRUE(find_in(d, "k\nx", 0, 0, 0, false, &hit, &st));
    ASSERT_TRUE(span_is(&hit, 0, 0, 3, 1, 1));
    ASSERT_TRUE(!find_in(d, "k\nx", BRD_FIND_MATCH_CASE, 0, 0, false,
                         &hit, &st));
    ASSERT_EQ(0, st.total);
}

UTEST_F(SearchFixture, MultiLineWholeWord)
{
    BrdDoc *d = load_utf8(utest_fixture,
                          "xfoo\nbar\n foo\nbarx\nfoo\nbar");
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;

    /* row 0: the word before the suffix blocks; row 2: the word after the
     * last segment (row 3 "barx") blocks; row 4 is the only clean match */
    ASSERT_TRUE(find_in(d, "foo\nbar", BRD_FIND_WHOLE_WORD, 0, 0, false,
                        &hit, &st));
    ASSERT_TRUE(span_is(&hit, 4, 0, 3, 5, 3));
    ASSERT_EQ(1, st.total);

    /* without whole word all three line pairs qualify */
    ASSERT_TRUE(find_in(d, "foo\nbar", 0, 0, 0, false, &hit, &st));
    ASSERT_EQ(3, st.total);
}

UTEST_F(SearchFixture, MultiLineRespectsEscapes)
{
    /* 0xFF becomes a one-byte escape: the line ends with it, so "a" is not
     * the line suffix */
    static const uint8_t raw[] = { 'a', 0xFF, '\n', 'b' };
    BrdDoc *d = load_bytes(utest_fixture, raw, sizeof(raw), BRD_ENC_UTF8);
    ASSERT_TRUE(d != NULL);

    BrdFindMatch hit;
    BrdFindStats st;
    ASSERT_TRUE(!find_in(d, "a\nb", 0, 0, 0, false, &hit, &st));
    ASSERT_EQ(0, st.total);
}

UTEST_F(SearchFixture, MultiLineRange)
{
    BrdDoc *d = load_utf8(utest_fixture, "foo\nbar\nfoo\nbar");
    ASSERT_TRUE(d != NULL);

    BrdFindQuery q = { .flags = 0,
                       .bytes = (const uint8_t *)"foo\nbar", .len = 7,
                       .range = { .active = true, .row0 = 0, .col0 = 0,
                                  .row1 = 2, .col1 = 3 } };
    BrdFindMatch hit;
    BrdFindStats st;

    ASSERT_TRUE(brd_find_search(d, &q, 0, 0, false, &hit, &st));
    ASSERT_TRUE(span_is(&hit, 0, 0, 3, 1, 3));
    ASSERT_EQ(1, st.total);

    /* the second candidate ends past row 1, so it is out of the range */
    ASSERT_TRUE(!brd_find_search(d, &q, 2, 0, false, &hit, &st));
    ASSERT_EQ(1, st.total);

    /* a start before the range start excludes the whole match */
    q.range.col0 = 1;
    ASSERT_TRUE(!brd_find_search(d, &q, 0, 0, false, &hit, &st));
    ASSERT_EQ(0, st.total);

    /* the range end cuts the last segment */
    q.range.col0 = 0;
    q.range.row1 = 1;
    q.range.col1 = 2;
    ASSERT_TRUE(!brd_find_search(d, &q, 0, 0, false, &hit, &st));
    ASSERT_EQ(0, st.total);
}

UTEST_F(SearchFixture, MultiLineRangeStartsAfterMatch)
{
    /* a match starting later on the range's first row stays inside */
    BrdDoc *d = load_utf8(utest_fixture, "xxfoo\nbar");
    ASSERT_TRUE(d != NULL);
    BrdFindQuery q = { .flags = 0,
                       .bytes = (const uint8_t *)"foo\nbar", .len = 7,
                       .range = { .active = true, .row0 = 0, .col0 = 2,
                                  .row1 = 1, .col1 = 3 } };
    BrdFindMatch hit;
    BrdFindStats st;
    ASSERT_TRUE(brd_find_search(d, &q, 0, 0, false, &hit, &st));
    ASSERT_TRUE(span_is(&hit, 0, 2, 3, 1, 3));
    ASSERT_EQ(1, st.total);
}

UTEST_F(SearchFixture, FindNextMatchesFullSearchMultiLine)
{
    BrdDoc *d = load_utf8(utest_fixture, "a\nb\na\nb\n\nab\na\nb");
    ASSERT_TRUE(d != NULL);
    static const char *const pats[] = { "a\nb", "\nb", "a\n", "\n",
                                        "\n\n", "a\nb\nA" };
    static const uint32_t flagsets[] = { 0, BRD_FIND_MATCH_CASE,
                                         BRD_FIND_WHOLE_WORD,
                                         BRD_FIND_MATCH_CASE
                                             | BRD_FIND_WHOLE_WORD };
    static const uint32_t cols[] = { 0, 1, 2, 3, 99 };

    for (size_t p = 0; p < sizeof pats / sizeof pats[0]; p++) {
        for (size_t f = 0; f < sizeof flagsets / sizeof flagsets[0]; f++) {
            for (int32_t row = -1; row <= d->line_count; row++) {
                for (size_t c = 0; c < sizeof cols / sizeof cols[0]; c++) {
                    for (int dir = 0; dir < 2; dir++) {
                        bool backward = dir != 0;
                        BrdFindMatch full_hit = { 0, 0, 0, 0, 0 };
                        BrdFindMatch fast_hit = { 0, 0, 0, 0, 0 };
                        BrdFindStats st = { 0, 0 };
                        int32_t rank = -1;
                        bool full = find_in(d, pats[p], flagsets[f], row,
                                            cols[c], backward, &full_hit, &st);
                        bool fast = find_next_in(d, pats[p], flagsets[f], row,
                                                 cols[c], backward, &fast_hit,
                                                 &rank);
                        ASSERT_EQ(full, fast);
                        if (!fast) continue;
                        ASSERT_TRUE(same_hit(&full_hit, &fast_hit));
                        ASSERT_EQ(st.rank, rank);
                    }
                }
            }
        }
    }
}

UTEST_F(SearchFixture, MultiLineCountCollectCapped)
{
    BrdDoc *d = load_utf8(utest_fixture, "a\nb\na\nb\na\nb");
    ASSERT_TRUE(d != NULL);
    BrdFindQuery q = { .flags = 0,
                       .bytes = (const uint8_t *)"a\nb", .len = 3 };

    int32_t total = -1;
    ASSERT_TRUE(brd_find_count(d, &q, &total));
    ASSERT_EQ(3, total);

    BrdFindMatch *all = NULL;
    int32_t count = 0, seen = 0;
    ASSERT_TRUE(brd_find_collect_capped(d, &q, 2, &all, &count, &seen));
    ASSERT_EQ(2, count);
    ASSERT_EQ(3, seen);
    ASSERT_TRUE(all && span_is(&all[0], 0, 0, 1, 1, 1)
                && span_is(&all[1], 2, 0, 1, 3, 1));
    free(all);
}

UTEST_F(SearchFixture, PatternRejectsCarriageReturn)
{
    BrdDoc *d = load_utf8(utest_fixture, "a\nb");
    ASSERT_TRUE(d != NULL);
    BrdFindQuery q = { .flags = 0,
                       .bytes = (const uint8_t *)"a\rb", .len = 3 };

    BrdFindMatch hit;
    BrdFindStats st;
    ASSERT_TRUE(!brd_find_search(d, &q, 0, 0, false, &hit, &st));
    ASSERT_EQ(0, st.total);

    int32_t total = -1;
    ASSERT_TRUE(!brd_find_count(d, &q, &total));
    ASSERT_EQ(0, total);

    BrdFindMatch *all = NULL;
    int32_t count = -1;
    ASSERT_TRUE(!brd_find_collect(d, &q, &all, &count));
}

/* ── replace-all series ─────────────────────────────────────────────── */

static bool line_text_eq(BrdDoc *doc, int row, const char *expect)
{
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    size_t elen = strlen(expect);
    if (elen == 0) return lb.len == 0;
    return lb.len == elen && lb.ptr && memcmp(lb.ptr, expect, elen) == 0;
}

UTEST_F(SearchFixture, ReplaceAllSeries)
{
    BrdDoc *d = load_utf8(utest_fixture, "foo bar foo\nfoo\nuntouched");
    ASSERT_TRUE(d != NULL);

    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"foo", .len = 3 };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    ASSERT_TRUE(brd_find_collect(d, &q, &all, &count));
    ASSERT_EQ(3, count);

    uint32_t v_before = d->content_version;
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_replace_matches(d, all, count, (const uint8_t *)"X", 1,
                                        0, 0, &ei));
    ASSERT_EQ(v_before + 1, d->content_version);
    ASSERT_TRUE(ei.is_series && !ei.series_undo);
    ASSERT_TRUE(ei.kind == BRD_EI_SERIES);
    ASSERT_EQ(3, ei.series_count);
    ASSERT_TRUE(line_text_eq(d, 0, "X bar X"));
    ASSERT_TRUE(line_text_eq(d, 1, "X"));
    ASSERT_TRUE(line_text_eq(d, 2, "untouched"));
    ASSERT_TRUE((brd_doc_line(d, 2)->flags & BRD_LF_ACTIVE) == 0);

    BrdEditInfo uei;
    int nr = 0, nc = 0;
    bool more = false;
    BrdGroupRange range;
    BrdOpSelSnap pre;
    ASSERT_TRUE(brd_doc_undo(d, &uei, &nr, &nc, &more, &range, &pre));
    ASSERT_TRUE(!more);
    ASSERT_TRUE(uei.is_series && uei.series_undo);
    ASSERT_TRUE(uei.kind == BRD_EI_SERIES);
    ASSERT_TRUE(line_text_eq(d, 0, "foo bar foo"));
    ASSERT_TRUE(line_text_eq(d, 1, "foo"));
    ASSERT_EQ(v_before + 2, d->content_version);

    BrdEditInfo rei;
    ASSERT_TRUE(brd_doc_redo(d, &rei, &nr, &nc, &more, &range, &pre));
    ASSERT_TRUE(rei.is_series && !rei.series_undo);
    ASSERT_TRUE(rei.kind == BRD_EI_SERIES);
    ASSERT_TRUE(line_text_eq(d, 0, "X bar X"));
    ASSERT_TRUE(line_text_eq(d, 1, "X"));
    ASSERT_EQ(v_before + 3, d->content_version);

    free(all);
}

UTEST_F(SearchFixture, ReplaceAllRejectsOversizedResult)
{
    const int32_t count = 50000;
    const uint32_t rep_len = 100000;
    char *line = (char *)malloc((size_t)count + 1);
    BrdFindMatch *all = (BrdFindMatch *)calloc((size_t)count, sizeof *all);
    uint8_t *rep = (uint8_t *)malloc(rep_len);
    ASSERT_TRUE(line && all && rep);
    memset(line, 'a', (size_t)count);
    line[count] = 0;
    memset(rep, 'b', rep_len);

    BrdDoc *d = load_utf8(utest_fixture, line);
    ASSERT_TRUE(d != NULL);
    for (int32_t i = 0; i < count; i++)
        all[i] = (BrdFindMatch){
            .row = 0, .col = (uint32_t)i, .len = 1,
            .end_row = 0, .end_col = (uint32_t)i + 1,
        };

    uint32_t v = d->content_version;
    BrdEditInfo ei;
    ASSERT_TRUE(!brd_doc_replace_matches(d, all, count, rep, rep_len,
                                         0, 0, &ei));
    ASSERT_EQ(v, d->content_version);
    ASSERT_TRUE(!brd_doc_can_undo(d));
    ASSERT_TRUE(line_text_eq(d, 0, line));
    ASSERT_TRUE(brd_doc_validate(d, NULL));

    free(rep);
    free(all);
    free(line);
}

UTEST_F(SearchFixture, ReplaceRejectsEolBytes)
{
    BrdDoc *d = load_utf8(utest_fixture, "foo bar foo");
    ASSERT_TRUE(d != NULL);
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"foo", .len = 3 };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    ASSERT_TRUE(brd_find_collect(d, &q, &all, &count));
    ASSERT_EQ(2, count);

    uint32_t v = d->content_version;
    BrdEditInfo ei;
    ASSERT_TRUE(!brd_doc_replace_matches(d, all, count,
                                         (const uint8_t *)"a\nb", 3, 0, 0,
                                         &ei));
    ASSERT_TRUE(!brd_doc_replace_matches(d, all, count,
                                         (const uint8_t *)"a\rb", 3, 0, 0,
                                         &ei));
    ASSERT_EQ(v, d->content_version);
    ASSERT_TRUE(line_text_eq(d, 0, "foo bar foo"));
    ASSERT_TRUE(!brd_doc_can_undo(d));

    BrdReplaceSpan span = { .row = 0, .col = 0, .old_len = 3,
                            .new_bytes = (const uint8_t *)"x\ny",
                            .new_len = 3 };
    ASSERT_TRUE(!brd_doc_replace_spans(d, &span, 1, 0, 0, &ei));
    ASSERT_EQ(v, d->content_version);
    ASSERT_TRUE(line_text_eq(d, 0, "foo bar foo"));
    ASSERT_TRUE(!brd_doc_can_undo(d));

    free(all);
}

UTEST_F(SearchFixture, ReplaceRejectsMultiLineMatch)
{
    BrdDoc *d = load_utf8(utest_fixture, "foo\nbar\nfoo");
    ASSERT_TRUE(d != NULL);
    BrdFindQuery q = { .flags = 0,
                       .bytes = (const uint8_t *)"foo\nbar", .len = 7 };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    ASSERT_TRUE(brd_find_collect(d, &q, &all, &count));
    ASSERT_EQ(1, count);
    ASSERT_TRUE(all && span_is(&all[0], 0, 0, 3, 1, 3));

    uint32_t v = d->content_version;
    BrdEditInfo ei;
    ASSERT_TRUE(!brd_doc_replace_matches(d, all, count,
                                         (const uint8_t *)"X", 1, 0, 0, &ei));
    ASSERT_TRUE(!brd_doc_replace_block(d, all, count,
                                       (const uint8_t *)"X", 1, 0, 0, &ei));
    ASSERT_EQ(v, d->content_version);
    ASSERT_TRUE(line_text_eq(d, 0, "foo"));
    ASSERT_TRUE(line_text_eq(d, 1, "bar"));
    ASSERT_TRUE(!brd_doc_can_undo(d));
    free(all);
}

UTEST_F(SearchFixture, ReplaceBlockMultiLine)
{
    BrdDoc *d = load_utf8(utest_fixture, "foo bar foo\nfoo\nuntouched");
    ASSERT_TRUE(d != NULL);
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"foo", .len = 3 };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    ASSERT_TRUE(brd_find_collect(d, &q, &all, &count));
    ASSERT_EQ(3, count);

    uint32_t v = d->content_version;
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_replace_block(d, all, count,
                                      (const uint8_t *)"X\nY", 3, 0, 0,
                                      &ei));
    ASSERT_EQ(v + 1, d->content_version);
    ASSERT_TRUE(ei.is_block && !ei.block_undo);
    ASSERT_TRUE(ei.kind == BRD_EI_BLOCK);
    ASSERT_EQ(1, ei.block_run_count);
    ASSERT_EQ(3, ei.delta_rows);
    ASSERT_EQ(6, d->line_count);
    ASSERT_TRUE(line_text_eq(d, 0, "X"));
    ASSERT_TRUE(line_text_eq(d, 1, "Y bar X"));
    ASSERT_TRUE(line_text_eq(d, 2, "Y"));
    ASSERT_TRUE(line_text_eq(d, 3, "X"));
    ASSERT_TRUE(line_text_eq(d, 4, "Y"));
    ASSERT_TRUE(line_text_eq(d, 5, "untouched"));
    ASSERT_TRUE((brd_doc_line(d, 5)->flags & BRD_LF_ACTIVE) == 0);

    BrdDocAudit audit;
    ASSERT_TRUE(brd_doc_validate(d, &audit));

    BrdEditInfo uei;
    int nr = 0, nc = 0;
    bool more = false;
    BrdGroupRange range;
    BrdOpSelSnap pre;
    ASSERT_TRUE(brd_doc_undo(d, &uei, &nr, &nc, &more, &range, &pre));
    ASSERT_TRUE(!more);
    ASSERT_TRUE(uei.is_block && uei.block_undo);
    ASSERT_TRUE(uei.kind == BRD_EI_BLOCK);
    ASSERT_EQ(3, d->line_count);
    ASSERT_TRUE(line_text_eq(d, 0, "foo bar foo"));
    ASSERT_TRUE(line_text_eq(d, 1, "foo"));
    ASSERT_TRUE(line_text_eq(d, 2, "untouched"));
    ASSERT_TRUE(brd_doc_validate(d, &audit));

    BrdEditInfo rei;
    ASSERT_TRUE(brd_doc_redo(d, &rei, &nr, &nc, &more, &range, &pre));
    ASSERT_TRUE(rei.is_block && !rei.block_undo);
    ASSERT_TRUE(rei.kind == BRD_EI_BLOCK);
    ASSERT_EQ(6, d->line_count);
    ASSERT_TRUE(line_text_eq(d, 4, "Y"));

    ASSERT_TRUE(!brd_doc_replace_block(d, all, count,
                                       (const uint8_t *)"a\rb", 3, 0, 0,
                                       &ei));
    free(all);
}

UTEST_F(SearchFixture, ReplaceBlockKeepsGapRowsAndMapsPoints)
{
    BrdDoc *d = load_utf8(utest_fixture, "foo\nkeep1\nkeep2\nfoo");
    ASSERT_TRUE(d != NULL);
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"foo", .len = 3 };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    ASSERT_TRUE(brd_find_collect(d, &q, &all, &count));
    ASSERT_EQ(2, count);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_replace_block(d, all, count,
                                      (const uint8_t *)"a\nb", 3, 0, 0,
                                      &ei));
    ASSERT_EQ(2, ei.block_run_count);
    ASSERT_EQ(2, ei.delta_rows);
    ASSERT_EQ(6, d->line_count);
    ASSERT_TRUE(line_text_eq(d, 0, "a"));
    ASSERT_TRUE(line_text_eq(d, 1, "b"));
    ASSERT_TRUE(line_text_eq(d, 2, "keep1"));
    ASSERT_TRUE(line_text_eq(d, 3, "keep2"));
    ASSERT_TRUE(line_text_eq(d, 4, "a"));
    ASSERT_TRUE(line_text_eq(d, 5, "b"));
    ASSERT_TRUE((brd_doc_line(d, 2)->flags & BRD_LF_ACTIVE) == 0);
    ASSERT_TRUE((brd_doc_line(d, 3)->flags & BRD_LF_ACTIVE) == 0);

    BrdView view = { 0 };
    view.doc = d;
    int32_t row = 2, col = 3;
    BrdEditInfo fwd = ei;
    brd_view_apply_edit_point(&view, &fwd, &row, &col);
    ASSERT_EQ(3, row);
    ASSERT_EQ(3, col);

    BrdEditInfo uei;
    int nr = 0, nc = 0;
    bool more = false;
    BrdGroupRange range;
    BrdOpSelSnap pre;
    ASSERT_TRUE(brd_doc_undo(d, &uei, &nr, &nc, &more, &range, &pre));
    ASSERT_EQ(4, d->line_count);

    row = 3;
    col = 3;
    BrdEditInfo rev = uei;
    brd_view_apply_edit_point(&view, &rev, &row, &col);
    ASSERT_EQ(2, row);
    ASSERT_EQ(3, col);
    free(all);
}

UTEST_F(SearchFixture, ReplaceBlockSplitEols)
{
    BrdDoc *d = load_utf8(utest_fixture, "head\nfoo\r\ntail");
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(BRD_EOL_LF, (int)d->paste_eol);
    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"foo", .len = 3 };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    ASSERT_TRUE(brd_find_collect(d, &q, &all, &count));
    ASSERT_EQ(1, count);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_replace_block(d, all, count,
                                      (const uint8_t *)"a\nb", 3, 0, 0,
                                      &ei));
    ASSERT_EQ(4, d->line_count);
    ASSERT_TRUE(line_text_eq(d, 1, "a"));
    ASSERT_TRUE(line_text_eq(d, 2, "b"));
    ASSERT_TRUE(line_text_eq(d, 3, "tail"));
    ASSERT_EQ(BRD_EOL_LF, (int)brd_doc_line(d, 1)->eol);
    ASSERT_EQ(BRD_EOL_CRLF, (int)brd_doc_line(d, 2)->eol);
    ASSERT_EQ(BRD_EOL_NONE, (int)brd_doc_line(d, 3)->eol);
    free(all);
}

UTEST_F(SearchFixture, ReplaceBlockSplitsRawLfInLine)
{
    /* insert_bytes does not split, so a line body may hold raw LFs; the
     * block replace must budget every split point it later emits (the
     * size pass used to count only the replacement's LFs and write past
     * the payload). */
    BrdDoc *d = load_utf8(utest_fixture, "head\ntail");
    ASSERT_TRUE(d != NULL);
    BrdEditInfo ii;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(d, 0, 4, (const uint8_t *)"\nmid\n", 5,
                                     &ii, &nr, &nc));
    ASSERT_EQ(2, d->line_count);

    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"mid", .len = 3 };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    ASSERT_TRUE(brd_find_collect(d, &q, &all, &count));
    ASSERT_EQ(1, count);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_replace_block(d, all, count,
                                      (const uint8_t *)"P\nQ", 3, 0, 0,
                                      &ei));
    /* the LF at index 4 survives the match, so "head\nmid\n" splits into
     * four lines; the replacement contributes one more split */
    ASSERT_EQ(1, ei.block_run_count);
    ASSERT_EQ(3, ei.delta_rows);
    ASSERT_EQ(5, d->line_count);
    ASSERT_TRUE(line_text_eq(d, 0, "head"));
    ASSERT_TRUE(line_text_eq(d, 1, "P"));
    ASSERT_TRUE(line_text_eq(d, 2, "Q"));
    ASSERT_TRUE(line_text_eq(d, 3, ""));
    ASSERT_TRUE(line_text_eq(d, 4, "tail"));
    ASSERT_TRUE(brd_doc_validate(d, NULL));

    BrdEditInfo uei;
    bool more = false;
    BrdGroupRange range;
    BrdOpSelSnap pre;
    ASSERT_TRUE(brd_doc_undo(d, &uei, &nr, &nc, &more, &range, &pre));
    ASSERT_EQ(2, d->line_count);
    {
        BrdLineBytes lb = brd_doc_line_bytes(d, 0);
        ASSERT_EQ(9u, lb.len);
        ASSERT_TRUE(lb.ptr && memcmp(lb.ptr, "head\nmid\n", 9) == 0);
    }
    ASSERT_TRUE(brd_doc_redo(d, &uei, &nr, &nc, &more, &range, &pre));
    ASSERT_EQ(5, d->line_count);
    ASSERT_TRUE(line_text_eq(d, 1, "P"));
    free(all);
}

UTEST_F(SearchFixture, ReplaceBlockMatchSpansRawLf)
{
    BrdDoc *d = load_utf8(utest_fixture, "head\ntail");
    ASSERT_TRUE(d != NULL);
    BrdEditInfo ii;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(d, 0, 4, (const uint8_t *)"a\nb", 3,
                                     &ii, &nr, &nc));

    /* the search engine sanitizes patterns, so the LF-covering match is
     * built directly: "a\nb" at cols 4..7 of "heada\nb" */
    BrdFindMatch *all = (BrdFindMatch *)calloc(1, sizeof *all);
    ASSERT_TRUE(all != NULL);
    int32_t count = 1;
    all[0].row = 0;
    all[0].col = 4;
    all[0].len = 3;
    all[0].end_row = 0;
    all[0].end_col = 7;

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_replace_block(d, all, count,
                                      (const uint8_t *)"P\nQ", 3, 0, 0,
                                      &ei));
    ASSERT_EQ(1, ei.block_run_count);
    ASSERT_EQ(3, d->line_count);
    ASSERT_TRUE(line_text_eq(d, 0, "headP"));
    ASSERT_TRUE(line_text_eq(d, 1, "Q"));
    ASSERT_TRUE(line_text_eq(d, 2, "tail"));
    ASSERT_TRUE(brd_doc_validate(d, NULL));

    BrdEditInfo uei;
    bool more = false;
    BrdGroupRange range;
    BrdOpSelSnap pre;
    ASSERT_TRUE(brd_doc_undo(d, &uei, &nr, &nc, &more, &range, &pre));
    ASSERT_EQ(2, d->line_count);
    {
        BrdLineBytes lb = brd_doc_line_bytes(d, 0);
        ASSERT_EQ(7u, lb.len);
        ASSERT_TRUE(lb.ptr && memcmp(lb.ptr, "heada\nb", 7) == 0);
    }
    free(all);
}

UTEST_F(SearchFixture, ReplaceAllWithEmptyReplacement)
{
    BrdDoc *d = load_utf8(utest_fixture, "a-b-c\nab-c");
    ASSERT_TRUE(d != NULL);

    BrdFindQuery q = { .flags = BRD_FIND_MATCH_CASE, .bytes = (const uint8_t *)"-", .len = 1 };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    ASSERT_TRUE(brd_find_collect(d, &q, &all, &count));
    ASSERT_EQ(3, count);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_replace_matches(d, all, count, NULL, 0, 0, 0, &ei));
    ASSERT_TRUE(line_text_eq(d, 0, "abc"));
    ASSERT_TRUE(line_text_eq(d, 1, "abc"));

    BrdEditInfo uei;
    int nr = 0, nc = 0;
    bool more = false;
    BrdGroupRange range;
    BrdOpSelSnap pre;
    ASSERT_TRUE(brd_doc_undo(d, &uei, &nr, &nc, &more, &range, &pre));
    ASSERT_TRUE(line_text_eq(d, 0, "a-b-c"));
    ASSERT_TRUE(line_text_eq(d, 1, "ab-c"));

    free(all);
}

UTEST_F(SearchFixture, ReplaceAllKeepsEscapeAccounting)
{
    /* escapes on both sides of the matches: a sanitized pattern can never
     * cover an escape, so the counter must not move */
    static const uint8_t raw[] = { 0xFF, 'x', 'x', 0xFF, ' ', 'x', 'x' };
    BrdDoc *d = load_bytes(utest_fixture, raw, sizeof(raw), BRD_ENC_UTF8);
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ(2u, d->escape_count);

    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"xx", .len = 2 };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    ASSERT_TRUE(brd_find_collect(d, &q, &all, &count));
    ASSERT_EQ(2, count);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_replace_matches(d, all, count, (const uint8_t *)"y", 1,
                                        0, 0, &ei));
    ASSERT_EQ(2u, d->escape_count);
    ASSERT_TRUE(d->escape_count == brd_doc_recount_escapes(d));

    BrdEditInfo uei;
    int nr = 0, nc = 0;
    bool more = false;
    BrdGroupRange range;
    BrdOpSelSnap pre;
    ASSERT_TRUE(brd_doc_undo(d, &uei, &nr, &nc, &more, &range, &pre));
    ASSERT_EQ(2u, d->escape_count);
    ASSERT_TRUE(brd_doc_validate(d, NULL));

    free(all);
}

UTEST_F(SearchFixture, ReplaceAllOomContract)
{
    static const char *original = "foo bar foo\nfoo";
    BrdDoc *d = load_utf8(utest_fixture, original);
    ASSERT_TRUE(d != NULL);

    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"foo", .len = 3 };
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    ASSERT_TRUE(brd_find_collect(d, &q, &all, &count));
    ASSERT_EQ(3, count);

    uint32_t v_before = d->content_version;
    bool replaced = false;
    for (unsigned ord = 1; ord <= 40 && !replaced; ord++) {
        brd_alloc_fail_at(ord);
        BrdEditInfo ei;
        replaced = brd_doc_replace_matches(d, all, count,
                                           (const uint8_t *)"X", 1,
                                           0, 0, &ei);
        brd_alloc_fail_at(0);
        if (!replaced) {
            ASSERT_EQ(v_before, d->content_version);
            ASSERT_TRUE(line_text_eq(d, 0, "foo bar foo"));
            ASSERT_TRUE(line_text_eq(d, 1, "foo"));
        }
    }
    ASSERT_TRUE(replaced);
    ASSERT_TRUE(line_text_eq(d, 0, "X bar X"));

    free(all);
}

UTEST(BrdView, ReplaceSeriesPointMapping)
{
    static const uint32_t quads[] = {
        0, 0, 3, 1, 0,    /* row 0: col 0, "foo" -> "X"            */
        0, 8, 3, 1, 6,    /* row 0: col 8, "foo" -> "X" at col 6   */
    };
    BrdEditInfo fwd = {
        .is_series = true,
        .series = (const uint8_t *)quads,
        .series_count = 2,
    };
    BrdEditInfo undo = fwd;
    undo.series_undo = true;
    BrdView v = { 0 };

    int32_t r = 0, c = 0;
    c = 0;
    brd_view_apply_edit_point(&v, &fwd, &r, &c);
    ASSERT_TRUE(r == 0 && c == 0);
    c = 1;
    brd_view_apply_edit_point(&v, &fwd, &r, &c);
    ASSERT_TRUE(r == 0 && c == 1);
    c = 3;
    brd_view_apply_edit_point(&v, &fwd, &r, &c);
    ASSERT_TRUE(r == 0 && c == 1);
    c = 8;
    brd_view_apply_edit_point(&v, &fwd, &r, &c);
    ASSERT_TRUE(r == 0 && c == 6);
    c = 9;
    brd_view_apply_edit_point(&v, &fwd, &r, &c);
    ASSERT_TRUE(r == 0 && c == 7);
    c = 11;
    brd_view_apply_edit_point(&v, &fwd, &r, &c);
    ASSERT_TRUE(r == 0 && c == 7);

    c = 0;
    brd_view_apply_edit_point(&v, &undo, &r, &c);
    ASSERT_TRUE(r == 0 && c == 0);
    c = 1;
    brd_view_apply_edit_point(&v, &undo, &r, &c);
    ASSERT_TRUE(r == 0 && c == 3);
    c = 7;
    brd_view_apply_edit_point(&v, &undo, &r, &c);
    ASSERT_TRUE(r == 0 && c == 11);
}

/* ── range (find in selection) ──────────────────────────────────────── */

static bool find_range(BrdDoc *doc, const char *pat, uint32_t flags,
                       int32_t row0, uint32_t col0, int32_t row1,
                       uint32_t col1, int32_t from_row, uint32_t from_col,
                       bool backward, BrdFindMatch *hit, BrdFindStats *stats)
{
    BrdFindQuery q = { .flags = flags, .bytes = (const uint8_t *)pat, .len = (uint32_t)strlen(pat) };
    q.range.active = true;
    q.range.row0 = row0;
    q.range.col0 = col0;
    q.range.row1 = row1;
    q.range.col1 = col1;
    return brd_find_search(doc, &q, from_row, from_col, backward, hit, stats);
}

UTEST_F(SearchFixture, RangeFiltersAndCounts)
{
    BrdDoc *doc = load_utf8(utest_fixture, "one two one two\none two");
    ASSERT_TRUE(doc != NULL);
    BrdFindMatch hit;
    BrdFindStats stats;

    /* only the second "two" of row 0 lies in [8,15) */
    ASSERT_TRUE(find_range(doc, "two", 0, 0, 8, 0, 15, 0, 0, false,
                           &hit, &stats));
    ASSERT_TRUE(hit_is(&hit, 0, 12, 3));
    ASSERT_EQ(1, stats.total);
    ASSERT_EQ(1, stats.rank);

    /* a match straddling the end is excluded */
    ASSERT_FALSE(find_range(doc, "two", 0, 0, 8, 0, 14, 0, 0, false,
                            &hit, &stats));
    ASSERT_EQ(0, stats.total);
}

UTEST_F(SearchFixture, RangeClampsMultiRowEdges)
{
    BrdDoc *doc = load_utf8(utest_fixture, "xx one\none two\none");
    ASSERT_TRUE(doc != NULL);
    BrdFindMatch hit;
    BrdFindStats stats;

    /* [0,3 .. 2,3): row 0 starts at col 3, row 2 ends at col 3 */
    ASSERT_TRUE(find_range(doc, "one", 0, 0, 3, 2, 3, 0, 0, false,
                           &hit, &stats));
    ASSERT_TRUE(hit_is(&hit, 0, 3, 3));
    ASSERT_EQ(3, stats.total);

    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"one", .len = 3 };
    q.range.active = true;
    q.range.row0 = 0;
    q.range.col0 = 3;
    q.range.row1 = 2;
    q.range.col1 = 3;
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    ASSERT_TRUE(brd_find_collect(doc, &q, &all, &count));
    ASSERT_EQ(3, count);
    ASSERT_TRUE(hit_is(&all[0], 0, 3, 3));
    ASSERT_TRUE(hit_is(&all[1], 1, 0, 3));
    ASSERT_TRUE(hit_is(&all[2], 2, 0, 3));
    free(all);
}

UTEST_F(SearchFixture, RangeBackwardStopsAtEnd)
{
    BrdDoc *doc = load_utf8(utest_fixture, "aa aa aa");
    ASSERT_TRUE(doc != NULL);
    BrdFindMatch hit;
    BrdFindStats stats;

    /* range [3,8): matches at 3 and 6 */
    ASSERT_TRUE(find_range(doc, "aa", 0, 0, 3, 0, 8, 0, 8, true,
                           &hit, &stats));
    ASSERT_TRUE(hit_is(&hit, 0, 6, 2));
    ASSERT_EQ(2, stats.total);

    /* backward from the range start has nothing before it */
    ASSERT_FALSE(find_range(doc, "aa", 0, 0, 3, 0, 8, 0, 3, true,
                            &hit, &stats));
}

UTEST_F(SearchFixture, RangeWholeWordAtBoundary)
{
    BrdDoc *doc = load_utf8(utest_fixture, "foobar foo");
    ASSERT_TRUE(doc != NULL);
    BrdFindMatch hit;
    BrdFindStats stats;

    /* "foo" at 0 is followed by a word char, so it is no whole word */
    ASSERT_FALSE(find_range(doc, "foo", BRD_FIND_WHOLE_WORD, 0, 0, 0, 6,
                            0, 0, false, &hit, &stats));
    ASSERT_TRUE(find_range(doc, "foo", BRD_FIND_WHOLE_WORD, 0, 7, 0, 10,
                           0, 0, false, &hit, &stats));
    ASSERT_TRUE(hit_is(&hit, 0, 7, 3));
}

UTEST_F(SearchFixture, RangeEmptyOrInvertedMatchesNothing)
{
    BrdDoc *doc = load_utf8(utest_fixture, "one two");
    ASSERT_TRUE(doc != NULL);
    BrdFindMatch hit;
    BrdFindStats stats;

    ASSERT_FALSE(find_range(doc, "one", 0, 1, 0, 0, 10, 0, 0, false,
                            &hit, &stats));
    ASSERT_EQ(0, stats.total);
    ASSERT_FALSE(find_range(doc, "one", 0, 0, 2, 0, 2, 0, 0, false,
                            &hit, &stats));
    ASSERT_EQ(0, stats.total);
}

UTEST_F(SearchFixture, RangeCaselessAndCappedCollect)
{
    BrdDoc *doc = load_utf8(utest_fixture, "Foo foo\nfoo");
    ASSERT_TRUE(doc != NULL);
    BrdFindMatch hit;
    BrdFindStats stats;

    ASSERT_TRUE(find_range(doc, "FOO", 0, 0, 4, 0, 7, 0, 0, false,
                           &hit, &stats));
    ASSERT_TRUE(hit_is(&hit, 0, 4, 3));

    BrdFindQuery q = { .flags = 0, .bytes = (const uint8_t *)"foo", .len = 3 };
    q.range.active = true;
    q.range.row0 = 0;
    q.range.col0 = 0;
    q.range.row1 = 1;
    q.range.col1 = 3;
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    int32_t total = 0;
    ASSERT_TRUE(brd_find_collect_capped(doc, &q, 2, &all, &count, &total));
    ASSERT_EQ(2, count);
    ASSERT_EQ(3, total);
    free(all);
}

UTEST_MAIN()
