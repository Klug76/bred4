/*
 * tests/test_brd_gap.c — BrdGap unit tests (byte gap buffer).
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_gap.h"
#include "test_vmem.h"
#include <string.h>
#include <stdlib.h>

struct GapFixture { FloPool *pool; BrdGapSlab slab; };

UTEST_F_SETUP(GapFixture)
{
    utest_fixture->pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
    brd_gap_slab_init(&utest_fixture->slab);
}

UTEST_F_TEARDOWN(GapFixture)
{
    (void)utest_result;
    brd_gap_slab_release(&utest_fixture->slab);
    flo_self_test(utest_fixture->pool, false);
    flo_pool_destroy(utest_fixture->pool);
}

/* ── helpers ──────────────────────────────────────────────────────────── */

static uint8_t *flatten_dup(const BrdGap *g, uint32_t *out_len)
{
    uint32_t len = brd_gap_len(g);
    uint8_t *buf = (uint8_t *)malloc(len ? len : 1);
    brd_gap_flatten_to(g, buf);
    *out_len = len;
    return buf;
}

#define ASSERT_GAP_EQ(g, expected) do {                    \
    uint32_t _len = 0;                                      \
    uint8_t *_got = flatten_dup(g, &_len);                  \
    size_t _elen = strlen(expected);                        \
    ASSERT_TRUE(_len == _elen &&                            \
                (_elen == 0 || memcmp(_got, expected, _elen) == 0)); \
    free(_got);                                             \
} while (0)

/* ══════════════════════════════════════════════════════════════════════
 * Tests
 * ══════════════════════════════════════════════════════════════════════ */

UTEST_F(GapFixture, CreateEmpty)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, NULL, 0);
    ASSERT_TRUE(g != NULL);
    ASSERT_EQ(0u, brd_gap_len(g));
    ASSERT_GAP_EQ(g, "");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, CreateWithText)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab,
                               (const uint8_t *)"hello", 5);
    ASSERT_TRUE(g != NULL);
    ASSERT_EQ(5u, brd_gap_len(g));
    ASSERT_GAP_EQ(g, "hello");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

/* UTF-8 multi-byte text moves through the gap as opaque bytes. */
UTEST_F(GapFixture, CreateWithUtf8Text)
{
    const uint8_t cyr[] = { 0xD0, 0xBF, 0xD1, 0x80, 0xD0, 0xB8 };
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, cyr, sizeof cyr);
    ASSERT_EQ(6u, brd_gap_len(g));

    uint8_t out[8];
    ASSERT_EQ(6u, brd_gap_flatten_to(g, out));
    ASSERT_EQ(0, memcmp(out, cyr, sizeof cyr));
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, InsertAtEnd)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, (const uint8_t *)"abc", 3);
    brd_gap_insert_bytes(utest_fixture->pool, g, 3, (const uint8_t *)"d", 1);
    brd_gap_insert_bytes(utest_fixture->pool, g, 4, (const uint8_t *)"e", 1);
    ASSERT_GAP_EQ(g, "abcde");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, InsertAtStart)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, (const uint8_t *)"bcd", 3);
    brd_gap_insert_bytes(utest_fixture->pool, g, 0, (const uint8_t *)"a", 1);
    ASSERT_GAP_EQ(g, "abcd");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, InsertInMiddle)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, (const uint8_t *)"ac", 2);
    brd_gap_insert_bytes(utest_fixture->pool, g, 1, (const uint8_t *)"b", 1);
    ASSERT_GAP_EQ(g, "abc");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

/* Multi-byte insert in the middle (a paste of a UTF-8 sequence). */
UTEST_F(GapFixture, InsertBytesInMiddle)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, (const uint8_t *)"ad", 2);
    brd_gap_insert_bytes(utest_fixture->pool, g, 1,
                         (const uint8_t *)"\xD0\xBF\xD1\x80", 4);
    ASSERT_GAP_EQ(g, "a\xD0\xBF\xD1\x80""d");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, GapMovesBackAndForth)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, NULL, 0);
    brd_gap_insert_bytes(utest_fixture->pool, g, 0, (const uint8_t *)"c", 1);
    brd_gap_insert_bytes(utest_fixture->pool, g, 0, (const uint8_t *)"b", 1);
    brd_gap_insert_bytes(utest_fixture->pool, g, 0, (const uint8_t *)"a", 1);
    ASSERT_GAP_EQ(g, "abc");

    brd_gap_insert_bytes(utest_fixture->pool, g, 3, (const uint8_t *)"f", 1);
    brd_gap_insert_bytes(utest_fixture->pool, g, 3, (const uint8_t *)"e", 1);
    brd_gap_insert_bytes(utest_fixture->pool, g, 3, (const uint8_t *)"d", 1);
    ASSERT_GAP_EQ(g, "abcdef");

    brd_gap_insert_bytes(utest_fixture->pool, g, 3, (const uint8_t *)"X", 1);
    ASSERT_GAP_EQ(g, "abcXdef");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, DeleteFromMiddle)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, (const uint8_t *)"abcde", 5);
    brd_gap_delete(g, 1, 2);
    ASSERT_GAP_EQ(g, "ade");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, DeleteAtStart)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, (const uint8_t *)"abcde", 5);
    brd_gap_delete(g, 0, 2);
    ASSERT_GAP_EQ(g, "cde");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, DeleteAtEnd)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, (const uint8_t *)"abcde", 5);
    brd_gap_delete(g, 3, 2);
    ASSERT_GAP_EQ(g, "abc");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, DeleteEntireContent)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, (const uint8_t *)"abc", 3);
    brd_gap_delete(g, 0, 3);
    ASSERT_EQ(0u, brd_gap_len(g));
    ASSERT_GAP_EQ(g, "");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, DeleteCountClampedToEnd)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, (const uint8_t *)"abc", 3);
    brd_gap_delete(g, 1, 999);
    ASSERT_GAP_EQ(g, "a");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

/* Insert enough bytes to force gap_grow() → flo_realloc cycles; the
 * content must stay correct across the moves ("re-read *handle after
 * any pool operation" rule). */
UTEST_F(GapFixture, GrowsPastInitialCapacity)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, NULL, 0);

    enum { N = 2000 };
    uint8_t want[N + 1];
    for (int i = 0; i < N; i++) {
        uint8_t b = (uint8_t)('a' + (i % 26));
        want[i] = b;
        ASSERT_TRUE(brd_gap_reserve(utest_fixture->pool, g, 1));
        brd_gap_insert_bytes(utest_fixture->pool, g, (uint32_t)i, &b, 1);
    }
    want[N] = 0;

    ASSERT_EQ((uint32_t)N, brd_gap_len(g));
    uint32_t len = 0;
    uint8_t *got = flatten_dup(g, &len);
    ASSERT_EQ((uint32_t)N, len);
    ASSERT_EQ(0, memcmp(got, want, N));
    free(got);

    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, ExtractSubrange)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, (const uint8_t *)"abcdef", 6);
    uint32_t len = 0;
    uint8_t *sub = brd_gap_extract(g, 2, 5, &len);
    ASSERT_EQ(3u, len);
    ASSERT_EQ(0, memcmp(sub, "cde", 3));
    free(sub);
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, ExtractEmptyRange)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, (const uint8_t *)"abc", 3);
    uint32_t len = 0xFFFFFFFFu;
    uint8_t *sub = brd_gap_extract(g, 1, 1, &len);
    ASSERT_EQ(0u, len);
    free(sub);
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, ExtractInvertedRangeClamps)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, (const uint8_t *)"abc", 3);
    uint32_t len = 0xFFFFFFFFu;
    uint8_t *sub = brd_gap_extract(g, 2, 1, &len);
    ASSERT_EQ(0u, len);
    free(sub);
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, ByteAtAllPositions)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, (const uint8_t *)"xyz", 3);
    ASSERT_EQ('x', brd_gap_byte_at(g, 0));
    ASSERT_EQ('y', brd_gap_byte_at(g, 1));
    ASSERT_EQ('z', brd_gap_byte_at(g, 2));
    brd_gap_insert_bytes(utest_fixture->pool, g, 0, (const uint8_t *)"w", 1);
    ASSERT_EQ('w', brd_gap_byte_at(g, 0));
    ASSERT_EQ('x', brd_gap_byte_at(g, 1));
    ASSERT_EQ('y', brd_gap_byte_at(g, 2));
    ASSERT_EQ('z', brd_gap_byte_at(g, 3));
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, TypingSimulation)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab, NULL, 0);
    const char *text = "The quick brown fox";
    uint32_t n = (uint32_t)strlen(text);

    for (uint32_t i = 0; i < n; i++)
        brd_gap_insert_bytes(utest_fixture->pool, g, i,
                             (const uint8_t *)text + i, 1);

    ASSERT_GAP_EQ(g, text);
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, ReserveThenInsertDoesNotGrow)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab,
                               (const uint8_t *)"abc", 3);
    ASSERT_TRUE(g != NULL);
    uint32_t before = g->capacity;

    ASSERT_TRUE(brd_gap_reserve(utest_fixture->pool, g, 1000));
    ASSERT_LT(before, g->capacity);
    uint32_t reserved = g->capacity;

    uint8_t *add = (uint8_t *)malloc(1000);
    ASSERT_TRUE(add != NULL);
    memset(add, 'x', 1000);
    brd_gap_insert_bytes(utest_fixture->pool, g, brd_gap_len(g), add, 1000);
    free(add);

    ASSERT_EQ(reserved, g->capacity);
    ASSERT_EQ(1003u, brd_gap_len(g));
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, ReserveKeepsUnparkedContent)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab,
                               (const uint8_t *)"abcdef", 6);
    ASSERT_TRUE(g != NULL);
    brd_gap_delete(g, 2, 1);   /* gap in the middle, right text "def" */

    ASSERT_TRUE(brd_gap_reserve(utest_fixture->pool, g, 1000));
    ASSERT_GAP_EQ(g, "abdef");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

/* ── control-struct slab ───────────────────────────────────────────── */

/* A create/destroy cycle returns the slot to the same page: the slab
 * never grows on churn. */
UTEST_F(GapFixture, slab_reuses_slots)
{
    BrdGapSlab *slab = &utest_fixture->slab;
    for (int i = 0; i < 300; i++) {
        BrdGap *g = brd_gap_create(utest_fixture->pool, slab, NULL, 0);
        ASSERT_TRUE(g != NULL);
        ASSERT_EQ(1u, brd_gap_slab_live(slab));
        brd_gap_destroy(utest_fixture->pool, slab, g);
        ASSERT_EQ(0u, brd_gap_slab_live(slab));
    }
    ASSERT_TRUE(brd_gap_slab_bytes(slab) > 0);
    ASSERT_TRUE(brd_gap_slab_bytes(slab) <= BRD_GAP_SLAB_BYTES);
}

/* Simultaneous gaps beyond one page pull a second page. */
UTEST_F(GapFixture, slab_grows_when_all_slots_are_live)
{
    BrdGapSlab *slab = &utest_fixture->slab;
    BrdGap *gaps[BRD_GAP_SLAB_SLOTS + 1];
    for (size_t i = 0; i < BRD_GAP_SLAB_SLOTS + 1; i++) {
        gaps[i] = brd_gap_create(utest_fixture->pool, slab,
                                 (const uint8_t *)"x", 1);
        ASSERT_TRUE(gaps[i] != NULL);
    }
    ASSERT_TRUE(brd_gap_slab_live(slab) == BRD_GAP_SLAB_SLOTS + 1);
    ASSERT_TRUE(brd_gap_slab_bytes(slab) > BRD_GAP_SLAB_BYTES);
    ASSERT_TRUE(brd_gap_slab_bytes(slab) <= 2 * (uint64_t)BRD_GAP_SLAB_BYTES);
    for (size_t i = 0; i < BRD_GAP_SLAB_SLOTS + 1; i++)
        brd_gap_destroy(utest_fixture->pool, slab, gaps[i]);
    ASSERT_EQ(0u, brd_gap_slab_live(slab));
}

/* Release drops every page and zeroes the counters; the slab is usable
 * again afterwards. */
UTEST_F(GapFixture, slab_release_resets_state)
{
    BrdGapSlab *slab = &utest_fixture->slab;
    BrdGap *g = brd_gap_create(utest_fixture->pool, slab, NULL, 0);
    ASSERT_TRUE(g != NULL);
    brd_gap_destroy(utest_fixture->pool, slab, g);
    ASSERT_TRUE(brd_gap_slab_bytes(slab) > 0);

    brd_gap_slab_release(slab);
    ASSERT_TRUE(brd_gap_slab_bytes(slab) == 0);
    ASSERT_EQ(0u, brd_gap_slab_live(slab));

    g = brd_gap_create(utest_fixture->pool, slab, NULL, 0);
    ASSERT_TRUE(g != NULL);
    ASSERT_TRUE(brd_gap_slab_bytes(slab) > 0);
    brd_gap_destroy(utest_fixture->pool, slab, g);
}

UTEST(GapPoolFailure, CreateReturnsNull)
{
    FloPool *pool = flo_pool_create(1, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdGapSlab slab;
    brd_gap_slab_init(&slab);

    BrdGap *g = brd_gap_create(pool, &slab, NULL, 2u * 1024u * 1024u);
    ASSERT_TRUE(g == NULL);
    ASSERT_EQ(0u, brd_gap_slab_live(&slab));
    brd_gap_slab_release(&slab);
    flo_self_test(pool, false);
    flo_pool_destroy(pool);
}

UTEST_F(GapFixture, CreateRejectsHugeLen)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab,
                               NULL, UINT32_MAX);
    ASSERT_TRUE(g == NULL);
    /* the refused attempt returns its slab slot */
    g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab,
                       (const uint8_t *)"x", 1);
    ASSERT_TRUE(g != NULL);
    ASSERT_GAP_EQ(g, "x");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_F(GapFixture, CreatePartsRejectsWrappingLengths)
{
    uint8_t a = 'a', b = 'b';
    /* alen + blen wraps: must be refused before the sum */
    BrdGap *g = brd_gap_create_parts(utest_fixture->pool, &utest_fixture->slab,
                                     &a, 0xFFFFFFF0u, &b, 0x20u);
    ASSERT_TRUE(g == NULL);
    /* the sum itself fits, but adding the initial reserve does not */
    g = brd_gap_create_parts(utest_fixture->pool, &utest_fixture->slab,
                             &a, 0xFFFFFFC0u, &b, 0x10u);
    ASSERT_TRUE(g == NULL);
    ASSERT_EQ(0u, brd_gap_slab_live(&utest_fixture->slab));
}

UTEST_F(GapFixture, DeleteClampsHugeCount)
{
    BrdGap *g = brd_gap_create(utest_fixture->pool, &utest_fixture->slab,
                               (const uint8_t *)"abcdef", 6);
    ASSERT_TRUE(g != NULL);
    brd_gap_delete(g, 0, UINT32_MAX);
    ASSERT_EQ(0u, brd_gap_len(g));
    ASSERT_GAP_EQ(g, "");
    brd_gap_destroy(utest_fixture->pool, &utest_fixture->slab, g);
}

UTEST_MAIN()
