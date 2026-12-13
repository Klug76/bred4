/* tests/test_brd_soak.c — deterministic edit/undo/save/reload soak.
 * Env: BRED4_SOAK_ITERS (default 60), BRED4_SOAK_SEED (default 1).
 * Every successful mutation is validated; undo/redo and a save→reload
 * round-trip must reproduce the document bytes exactly. */

#define _CRT_SECURE_NO_WARNINGS
#include "utest.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/brd_doc.h"
#include "core/brd_file.h"
#include "core/brd_save.h"
#include "core/brd_search.h"
#include "core/brd_snapshot.h"
#include "core/flo_pool.h"
#include "test_vmem.h"

#define SOAK_POOL_MB 8u
#define SOAK_CAP (1024u * 1024u)

static uint64_t g_rng;

static uint32_t rnd_u32(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)(g_rng >> 16);
}

static uint32_t rnd_below(uint32_t n)
{
    return n ? rnd_u32() % n : 0;
}

/* The doc API edits at cluster boundaries; the platform snaps caret
 * columns the same way before calling it. */
static uint32_t snap_col(BrdDoc *doc, int row, uint32_t col)
{
    uint32_t len = brd_doc_line_len(doc, row);
    if (col > len) col = len;
    return brd_doc_snap_col(doc, row, col);
}

static uint32_t put_utf8(uint8_t *p)
{
    static const uint8_t extra[3][3] = {
        { 0xC3, 0xA9, 0 },          /* é */
        { 0xD0, 0xB6, 0 },          /* Cyrillic ZHE */
        { 0xE2, 0x86, 0x92 },       /* → */
    };
    uint32_t k = rnd_below(3);
    uint32_t n = k == 2 ? 3u : 2u;
    memcpy(p, extra[k], n);
    return n;
}

static size_t build_corpus(uint8_t *buf, size_t cap)
{
    int lines = 40 + (int)rnd_below(121);
    size_t len = 0;
    for (int r = 0; r < lines; r++) {
        if (r % 5 == 0 && len + 4 < cap) {
            memcpy(buf + len, "ab ", 3);
            len += 3;
        }
        int kind = (int)rnd_below(12);
        int chars = kind == 0 ? 0 : (kind == 1 ? 400 + (int)rnd_below(600)
                                               : (int)rnd_below(40));
        for (int i = 0; i < chars && len + 8 < cap; i++) {
            if (rnd_below(16) == 0) {
                len += put_utf8(buf + len);
            } else {
                buf[len++] = (uint8_t)('a' + rnd_below(26));
            }
        }
        if (r + 1 < lines && len + 2 < cap) {
            if (rnd_below(2)) {
                buf[len++] = '\r';
            }
            buf[len++] = '\n';
        }
    }
    return len;
}

static BrdSaveOpts save_opts(void)
{
    BrdSaveOpts opts;
    memset(&opts, 0, sizeof opts);
    opts.encoding = BRD_ENC_UTF8;
    opts.eol_override = BRD_EOL_NONE;
    opts.bom = false;
    return opts;
}

static uint8_t *serialize_doc(BrdDoc *doc, size_t *out_len)
{
    BrdSaveOpts opts = save_opts();
    BrdSaveStats stats;
    memset(&stats, 0, sizeof stats);
    return brd_doc_serialize(doc, &opts, out_len, &stats);
}

static bool doc_bytes_equal(BrdDoc *a, BrdDoc *b)
{
    if (a->line_count != b->line_count) return false;
    if (a->escape_count != b->escape_count) return false;
    if (a->is_mixed_eol != b->is_mixed_eol) return false;
    if (brd_doc_text_bytes(a) != brd_doc_text_bytes(b)) return false;
    for (int r = 0; r < a->line_count; r++) {
        BrdLineBytes la = brd_doc_line_bytes(a, r);
        BrdLineBytes lb = brd_doc_line_bytes(b, r);
        if (la.len != lb.len) return false;
        if (la.len && memcmp(la.ptr, lb.ptr, la.len) != 0) return false;
        if (brd_doc_line(a, r)->eol != brd_doc_line(b, r)->eol) return false;
    }
    return true;
}

static bool doc_valid(BrdDoc *doc)
{
    BrdDocAudit audit;
    if (!brd_doc_validate(doc, &audit)) return false;
    brd_doc_verify(doc, "soak");
    return true;
}

static BrdDoc *load_copy(BrdDoc *src, FloPool *pool, BrdFile **out_file)
{
    size_t len = 0;
    uint8_t *buf = serialize_doc(src, &len);
    if (!buf) return NULL;
    uint8_t *copy = (uint8_t *)malloc(len ? len : 1);
    if (!copy) {
        free(buf);
        return NULL;
    }
    if (len) memcpy(copy, buf, len);
    free(buf);

    BrdFile *file = brd_file_from_mem(copy, len);
    if (!file) return NULL;
    BrdDoc *doc = brd_doc_from_file(file, pool);
    if (!doc) {
        brd_file_close(file);
        return NULL;
    }
    *out_file = file;
    return doc;
}

static bool soak_roundtrip(BrdDoc *doc)
{
    FloPool *pool = flo_pool_create(SOAK_POOL_MB, test_vmem_ops());
    if (!pool) return false;
    BrdFile *file = NULL;
    BrdDoc *copy = load_copy(doc, pool, &file);
    bool ok = copy && doc_bytes_equal(doc, copy);
    if (copy) brd_doc_close(copy);
    if (file) brd_file_close(file);
    size_t live = 0, bytes = 0;
    flo_live_state(pool, &live, &bytes);
    ok = ok && live == 0 && bytes == 0;
    flo_pool_destroy(pool);
    return ok;
}

/* The print clone is a direct copy of the live internal text: it must
 * mirror every line and the document state, and release the private pool
 * completely. Runs on random post-edit states, including active gaps. */
static bool soak_clone(BrdDoc *doc)
{
    FloPool *pool = flo_pool_create(SOAK_POOL_MB, test_vmem_ops());
    if (!pool) return false;
    BrdDoc *clone = brd_doc_clone_internal(doc, pool);
    bool ok = clone != NULL;
    if (ok) {
        ok = clone->line_count == doc->line_count
          && clone->escape_count == doc->escape_count
          && (int)clone->paste_eol == (int)doc->paste_eol
          && clone->is_mixed_eol == doc->is_mixed_eol
          && clone->content_version == doc->content_version
          && brd_doc_validate(clone, NULL);
        for (int r = 0; ok && r < doc->line_count; r++) {
            BrdLineBytes a = brd_doc_line_bytes(doc, r);
            BrdLineBytes b = brd_doc_line_bytes(clone, r);
            ok = a.len == b.len
              && (a.len == 0 || memcmp(a.ptr, b.ptr, a.len) == 0)
              && brd_doc_line(doc, r)->eol == brd_doc_line(clone, r)->eol;
        }
    }
    if (clone) {
        brd_file_close(clone->file);
        clone->file = NULL;
        brd_doc_close(clone);
    }
    size_t live = 0, bytes = 0;
    flo_live_state(pool, &live, &bytes);
    ok = ok && live == 0 && bytes == 0;
    flo_pool_destroy(pool);
    return ok;
}

static bool soak_undo_redo(BrdDoc *doc)
{
    size_t before_len = 0;
    uint8_t *before = serialize_doc(doc, &before_len);
    if (!before) return false;

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    bool more = false;
    if (doc->hist.pos == 0) {          /* fresh document: legal no-op */
        free(before);
        return true;
    }
    bool ok = brd_doc_undo(doc, &ei, &nr, &nc, &more, NULL, NULL);
    while (ok && more) {
        more = false;
        ok = brd_doc_undo(doc, &ei, &nr, &nc, &more, NULL, NULL);
    }
    if (!ok) {
        free(before);
        return false;
    }
    if (!doc_valid(doc)) {
        free(before);
        return false;
    }

    more = false;
    bool redone = brd_doc_redo(doc, &ei, &nr, &nc, &more, NULL, NULL);
    while (redone && more) {
        more = false;
        redone = brd_doc_redo(doc, &ei, &nr, &nc, &more, NULL, NULL);
    }
    size_t after_len = 0;
    uint8_t *after = redone ? serialize_doc(doc, &after_len) : NULL;
    bool same = after && after_len == before_len
             && (after_len == 0 || memcmp(after, before, before_len) == 0);
    free(after);
    free(before);
    return same && doc_valid(doc);
}

static bool soak_replace_all(BrdDoc *doc)
{
    BrdFindQuery q;
    memset(&q, 0, sizeof q);
    q.bytes = (const uint8_t *)"ab";
    q.len = 2;
    BrdFindMatch *matches = NULL;
    int32_t count = 0;
    if (!brd_find_collect(doc, &q, &matches, &count)) {
        free(matches);
        return false;
    }
    if (count <= 0 || count > 10000) {
        free(matches);
        return true;
    }
    BrdEditInfo ei;
    bool ok = brd_doc_replace_matches(doc, matches, count,
                                      (const uint8_t *)"zz", 2, 0, 0, &ei);
    free(matches);
    return ok && doc_valid(doc);
}

static bool soak_indent(BrdDoc *doc)
{
    int rows = doc->line_count;
    int r0 = (int)rnd_below((uint32_t)rows);
    int r1 = r0 + (int)rnd_below(6);
    if (r1 >= rows) r1 = rows - 1;
    int n = r1 - r0 + 1;
    int8_t *deltas = (int8_t *)malloc((size_t)n);
    if (!deltas) return false;
    BrdEditInfo ei;
    bool outdent = (rnd_u32() & 1u) != 0;
    if (outdent) {
        bool any = false;
        for (int r = r0; r <= r1 && !any; r++) {
            BrdLineBytes lb = brd_doc_line_bytes(doc, r);
            if (lb.len && (lb.ptr[0] == ' ' || lb.ptr[0] == '\t'))
                any = true;
        }
        if (!any) {                  /* nothing to outdent: a legal no-op */
            free(deltas);
            return true;
        }
    }
    bool ok = brd_doc_indent_range(doc, r0, r1, outdent, 0, 0, deltas, &ei);
    free(deltas);
    if (ok && ei.kind != BRD_EI_PREFIX) return false;
    return ok && doc_valid(doc);
}

static bool soak_insert(BrdDoc *doc)
{
    int row = (int)rnd_below((uint32_t)doc->line_count);
    uint32_t len = brd_doc_line_len(doc, row);
    uint32_t col = snap_col(doc, row, rnd_below(len + 1));
    uint8_t text[32];
    uint32_t n = 1 + rnd_below(24);
    for (uint32_t i = 0; i < n; i++)
        text[i] = (uint8_t)('a' + rnd_below(26));
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    bool ok = brd_doc_insert_bytes(doc, row, (int)col, text, n, &ei, &nr, &nc);
    return ok && doc_valid(doc);
}

static bool soak_delete(BrdDoc *doc)
{
    int rows = doc->line_count;
    int r0 = (int)rnd_below((uint32_t)rows);
    uint32_t c0 = snap_col(doc, r0,
                           rnd_below(brd_doc_line_len(doc, r0) + 1));
    int r1 = r0 + (int)rnd_below(3);
    if (r1 >= rows) r1 = rows - 1;
    uint32_t c1 = snap_col(doc, r1,
                           rnd_below(brd_doc_line_len(doc, r1) + 1));
    if (r1 < r0 || (r1 == r0 && c1 < c0)) {
        int tr = r0; uint32_t tc = c0;
        r0 = r1; c0 = c1; r1 = tr; c1 = tc;
    }
    if (r0 == r1 && c0 == c1) return true;
    BrdEditInfo ei;
    bool ok = brd_doc_delete_range(doc, r0, (int)c0, r1, (int)c1, &ei);
    return ok && doc_valid(doc);
}

static bool soak_enter(BrdDoc *doc)
{
    int row = (int)rnd_below((uint32_t)doc->line_count);
    uint32_t col = snap_col(doc, row,
                            rnd_below(brd_doc_line_len(doc, row) + 1));
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    bool ok = brd_doc_enter(doc, row, (int)col, &ei, &nr, &nc);
    return ok && doc_valid(doc);
}

static bool soak_backspace(BrdDoc *doc)
{
    int row = (int)rnd_below((uint32_t)doc->line_count);
    uint32_t col = snap_col(doc, row,
                            rnd_below(brd_doc_line_len(doc, row) + 1));
    if (row == 0 && col == 0) return true;   /* start of document: no-op */
    uint32_t prev = brd_doc_col_step(doc, row, col, -1);
    int count = (int)(col - prev);
    if (count < 1) count = 1;
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    bool ok = brd_doc_backspace(doc, row, (int)col, count, &ei, &nr, &nc);
    return ok && doc_valid(doc);
}

UTEST(BrdSoak, DeterministicEdits)
{
    const char *env = getenv("BRED4_SOAK_ITERS");
    int iters = env && *env ? atoi(env) : 60;
    env = getenv("BRED4_SOAK_SEED");
    uint64_t seed = env && *env ? (uint64_t)strtoull(env, NULL, 10) : 1;
    if (iters < 1) iters = 1;

    uint8_t *text = (uint8_t *)malloc(SOAK_CAP);
    ASSERT_TRUE(text != NULL);
    g_rng = seed ? seed : 1;
    size_t text_len = build_corpus(text, SOAK_CAP);
    ASSERT_TRUE(text_len > 0);

    FloPool *pool = flo_pool_create(SOAK_POOL_MB, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdFile *file = brd_file_from_mem(text, text_len);   /* owns text */
    ASSERT_TRUE(file != NULL);
    BrdDoc *doc = brd_doc_from_file(file, pool);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(doc_valid(doc));

    int failed_iter = -1;
    int failed_op = -1;
    for (int i = 0; i < iters; i++) {
        int op = (int)rnd_below(7);
        bool ok = true;
        switch (op) {
        case 0: ok = soak_insert(doc); break;
        case 1: ok = soak_delete(doc); break;
        case 2: ok = soak_enter(doc); break;
        case 3: ok = soak_backspace(doc); break;
        case 4: ok = soak_indent(doc); break;
        case 5: ok = soak_replace_all(doc); break;
        default: ok = soak_undo_redo(doc); break;
        }
        bool vok = doc_valid(doc);
        if (!ok || !vok) {
            fprintf(stderr, "soak failure detail: op=%d ok=%d valid=%d "
                    "lines=%d bytes=%llu\n", op, (int)ok, (int)vok,
                    doc->line_count,
                    (unsigned long long)brd_doc_text_bytes(doc));
            failed_iter = i;
            failed_op = op;
            break;
        }
        if ((i % 8) == 7 && !soak_roundtrip(doc)) {
            failed_iter = i;
            failed_op = 7;
            break;
        }
        if ((i % 8) == 7 && !soak_clone(doc)) {
            failed_iter = i;
            failed_op = 8;
            break;
        }
    }

    if (failed_iter >= 0)
        fprintf(stderr, "soak failure: seed=%llu iter=%d op=%d\n",
                (unsigned long long)seed, failed_iter, failed_op);

    ASSERT_TRUE(failed_iter < 0);
    ASSERT_TRUE(soak_roundtrip(doc));

    brd_doc_close(doc);
    brd_file_close(file);
    size_t live = 0, bytes = 0;
    flo_live_state(pool, &live, &bytes);
    ASSERT_EQ(0u, live);
    ASSERT_EQ(0u, bytes);
    flo_pool_destroy(pool);
}

UTEST_MAIN()
