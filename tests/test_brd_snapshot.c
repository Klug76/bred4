/*
 * tests/test_brd_snapshot.c — lossless document snapshots.
 *
 * Round-trips: a CP1251 file with an escape and an edit, mixed EOLs, and a
 * fileless NoName document. Serialization before and after the snapshot
 * must be byte-identical in the source encoding. Corrupt/truncated blobs
 * must be rejected before the document is built. The direct internal
 * clone (no blob) must match a snapshot round trip byte for byte.
 */

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_snapshot.h"
#include "core/brd_save.h"
#include "core/brd_doc.h"
#include "core/brd_alloc.h"
#include "test_vmem.h"
#include "test_asset_paths.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32) && defined(_DEBUG)
#include <crtdbg.h>
static void quiet_crt(void)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX
                 | SEM_NOOPENFILEERRORBOX);
    for (int kind = _CRT_WARN; kind <= _CRT_ASSERT; kind++) {
        _CrtSetReportMode(kind, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR);
    }
}
#endif

struct SnapFixture { FloPool *pool; };

UTEST_F_SETUP(SnapFixture)
{
    utest_fixture->pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
}

UTEST_F_TEARDOWN(SnapFixture)
{
    (void)utest_result;
    size_t live = 0, bytes = 0;
    flo_live_state(utest_fixture->pool, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);
    flo_self_test(utest_fixture->pool, false);
    flo_pool_destroy(utest_fixture->pool);
}

static uint8_t *load_asset(const char *name, size_t *out_len)
{
    char path[512];
    if (!asset_find_path(name, path, sizeof path)) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 2);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return NULL; }
    buf[sz] = 0;
    buf[sz + 1] = 0;
    *out_len = got;
    return buf;
}

static BrdDoc *doc_from_bytes(FloPool *pool, const uint8_t *bytes, size_t len,
                              BrdEncoding enc)
{
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) return NULL;
    memcpy(buf, bytes, len);
    buf[len] = 0;
    buf[len + 1] = 0;
    BrdFile *file = brd_file_from_mem_enc(buf, len, enc);
    if (!file) return NULL;   /* from_mem_enc frees buf on failure */
    BrdDoc *doc = brd_doc_from_file(file, pool);
    if (!doc) {
        brd_file_close(file);
        return NULL;
    }
    return doc;
}

static void close_doc(BrdDoc *doc)
{
    if (!doc) return;
    brd_file_close(doc->file);
    doc->file = NULL;
    brd_doc_close(doc);
}

static bool line_eq(BrdDoc *doc, int row, const char *text)
{
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    size_t n = strlen(text);
    return (size_t)lb.len == n && (n == 0 || memcmp(lb.ptr, text, n) == 0);
}

static bool serialize_equal(BrdDoc *a, BrdDoc *b, BrdEncoding enc, bool bom)
{
    BrdSaveOpts o = { enc, BRD_EOL_NONE, bom };
    size_t la = 0, lb = 0;
    uint8_t *ba = brd_doc_serialize(a, &o, &la, NULL);
    uint8_t *bb = brd_doc_serialize(b, &o, &lb, NULL);
    bool eq = ba && bb && la == lb && (la == 0 || memcmp(ba, bb, la) == 0);
    free(ba);
    free(bb);
    return eq;
}

static BrdDoc *snap_roundtrip(FloPool *pool, BrdDoc *doc)
{
    size_t len = 0;
    uint8_t *blob = brd_doc_snapshot(doc, &len);
    if (!blob) return NULL;
    BrdDoc *back = brd_doc_from_snapshot(blob, len, pool);
    free(blob);
    return back;
}

UTEST_F(SnapFixture, Cp1251EscapeWithEdit)
{
    size_t n = 0;
    uint8_t *bytes = load_asset("f2e5.txt", &n);
    ASSERT_TRUE(bytes != NULL);
    BrdDoc *doc = doc_from_bytes(utest_fixture->pool, bytes, n,
                                 BRD_ENC_CP1251);
    free(bytes);
    ASSERT_TRUE(doc != NULL);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    static const uint8_t ins[] = "X";
    /* col 2 is the boundary after the first CP1251 character; inserting
     * inside a UTF-8 sequence would break the internal-text invariant. */
    brd_doc_insert_bytes(doc, 0, 2, ins, 1, &ei, &nr, &nc);

    BrdDoc *back = snap_roundtrip(utest_fixture->pool, doc);
    ASSERT_TRUE(back != NULL);
    ASSERT_TRUE(back->file != NULL);
    ASSERT_EQ(doc->line_count, back->line_count);
    ASSERT_EQ((int)doc->paste_eol, (int)back->paste_eol);
    ASSERT_EQ(doc->is_mixed_eol, back->is_mixed_eol);
    ASSERT_EQ((int)BRD_ENC_CP1251, (int)back->file->encoding);
    ASSERT_EQ(0, (int)back->file->bom_len);
    ASSERT_TRUE(serialize_equal(doc, back, BRD_ENC_CP1251, false));

    /* restored lines are clean raw-buffer views, ready for editing */
    BrdLine *line0 = brd_doc_line(back, 0);
    ASSERT_TRUE((line0->flags & BRD_LF_ACTIVE) == 0);
    ASSERT_EQ(0u, line0->text_off);
    brd_doc_insert_bytes(back, back->line_count - 1, 0, ins, 1,
                         &ei, &nr, &nc);

    close_doc(back);
    close_doc(doc);
}

UTEST_F(SnapFixture, ReplaceBlockAfterRestoreWithRawLfBody)
{
    /* a raw LF inside a line body survives the snapshot round trip (the
     * writer stores internal bytes verbatim); the restored document must
     * survive a multi-line Replace All — the block payload used to be
     * budgeted without the body's own LFs and overflowed. */
    BrdDoc *doc = doc_from_bytes(utest_fixture->pool,
                                 (const uint8_t *)"head\ntail", 9,
                                 BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);
    BrdEditInfo ii;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 4, (const uint8_t *)"\nm\n", 3,
                                     &ii, &nr, &nc));

    size_t len = 0;
    uint8_t *blob = brd_doc_snapshot(doc, &len);
    ASSERT_TRUE(blob != NULL);
    BrdDoc *back = brd_doc_from_snapshot(blob, len, utest_fixture->pool);
    free(blob);
    ASSERT_TRUE(back != NULL);
    ASSERT_EQ(2, back->line_count);
    {
        BrdLineBytes lb = brd_doc_line_bytes(back, 0);
        ASSERT_EQ(7u, lb.len);
        ASSERT_TRUE(lb.ptr && memcmp(lb.ptr, "head\nm\n", 7) == 0);
    }

    BrdFindMatch m;
    memset(&m, 0, sizeof m);
    m.row = 0;
    m.col = 5;
    m.len = 1;
    m.end_row = 0;
    m.end_col = 6;
    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_replace_block(back, &m, 1, (const uint8_t *)"P\nQ", 3,
                                      0, 0, &ei));
    /* "head\nm\n": the LF at index 4 survives the match, the replacement
     * adds one more split */
    ASSERT_EQ(5, back->line_count);
    ASSERT_TRUE(line_eq(back, 0, "head"));
    ASSERT_TRUE(line_eq(back, 1, "P"));
    ASSERT_TRUE(line_eq(back, 2, "Q"));
    ASSERT_TRUE(line_eq(back, 3, ""));
    ASSERT_TRUE(line_eq(back, 4, "tail"));

    close_doc(back);
    close_doc(doc);
}

UTEST_F(SnapFixture, MixedEol)
{
    static const char text[] = "a\r\nb\nc\rd";
    size_t len = strlen(text);
    BrdDoc *doc = doc_from_bytes(utest_fixture->pool,
                                 (const uint8_t *)text, len, BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(doc->is_mixed_eol);
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)doc->paste_eol);

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    static const uint8_t ins[] = "Z";
    brd_doc_insert_bytes(doc, 1, 1, ins, 1, &ei, &nr, &nc);

    BrdDoc *back = snap_roundtrip(utest_fixture->pool, doc);
    ASSERT_TRUE(back != NULL);
    ASSERT_TRUE(back->is_mixed_eol);
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)back->paste_eol);
    ASSERT_TRUE(serialize_equal(doc, back, BRD_ENC_UTF8, false));
    ASSERT_EQ(doc->line_count, back->line_count);

    close_doc(back);
    close_doc(doc);
}

UTEST_F(SnapFixture, NewNoNameDoc)
{
    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    doc->paste_eol = BRD_EOL_LF;

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    static const uint8_t hello[] = "hello";
    static const uint8_t world[] = "world";
    brd_doc_insert_bytes(doc, 0, 0, hello, 5, &ei, &nr, &nc);
    brd_doc_enter(doc, 0, 5, &ei, &nr, &nc);
    brd_doc_insert_bytes(doc, 1, 0, world, 5, &ei, &nr, &nc);

    BrdDoc *back = snap_roundtrip(utest_fixture->pool, doc);
    ASSERT_TRUE(back != NULL);
    ASSERT_TRUE(back->file != NULL);
    ASSERT_EQ(2, back->line_count);
    ASSERT_EQ((int)BRD_ENC_UTF8, (int)back->file->encoding);
    ASSERT_EQ(0, (int)back->file->bom_len);
    ASSERT_FALSE(back->file->is_binary);
    ASSERT_EQ((int)BRD_EOL_LF, (int)back->paste_eol);
    ASSERT_TRUE(serialize_equal(doc, back, BRD_ENC_UTF8, false));

    close_doc(back);
    close_doc(doc);

    BrdDoc *empty = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(empty != NULL);
    BrdDoc *empty_back = snap_roundtrip(utest_fixture->pool, empty);
    ASSERT_TRUE(empty_back != NULL);
    ASSERT_EQ(1, empty_back->line_count);
    ASSERT_TRUE(serialize_equal(empty, empty_back, BRD_ENC_UTF8, false));
    close_doc(empty_back);
    close_doc(empty);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)(v >> 24);
}

/* A checksummed v2 blob as a pre-checksum one: the structural tests then
 * exercise the legacy reader instead of the CRC. */
static void strip_checksum(uint8_t *buf)
{
    memset(buf + 26, 0, 6);
}

/* The same document with the v1 24-byte header (version 1, no odd_tail or
 * escape_count): the index and body move down by eight bytes. */
static uint8_t *to_v1(const uint8_t *snap, size_t *out_len)
{
    uint32_t lines = get32(snap + 8);
    uint32_t body  = get32(snap + 12);
    size_t tail = (size_t)lines * 8u + (size_t)body;
    size_t vlen = 24u + tail;
    uint8_t *v1 = (uint8_t *)malloc(vlen);
    if (!v1) return NULL;
    memcpy(v1, snap, 24);
    v1[4] = 1;
    v1[5] = 0;
    memset(v1 + 21, 0, 3);
    memcpy(v1 + 24, snap + 32, tail);
    *out_len = vlen;
    return v1;
}

UTEST_F(SnapFixture, RejectsCorrupt)
{
    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    static const uint8_t abc[] = "abc";
    static const uint8_t def[] = "def";
    brd_doc_insert_bytes(doc, 0, 0, abc, 3, &ei, &nr, &nc);
    brd_doc_enter(doc, 0, 3, &ei, &nr, &nc);
    brd_doc_insert_bytes(doc, 1, 0, def, 3, &ei, &nr, &nc);

    size_t len = 0;
    uint8_t *snap = brd_doc_snapshot(doc, &len);
    ASSERT_TRUE(snap != NULL);
    uint8_t *copy = (uint8_t *)malloc(len);
    ASSERT_TRUE(copy != NULL);

    ASSERT_TRUE(brd_doc_from_snapshot(NULL, 0, utest_fixture->pool) == NULL);
    ASSERT_TRUE(brd_doc_from_snapshot(snap, len / 2,
                                      utest_fixture->pool) == NULL);

    memcpy(copy, snap, len);
    copy[0] ^= 0xFF;
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    memcpy(copy, snap, len);
    copy[4] = 3;
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    memcpy(copy, snap, len);
    copy[8] = copy[9] = copy[10] = copy[11] = 0;   /* line_count = 0 */
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    memcpy(copy, snap, len);
    uint32_t body = get32(snap + 12) + 1u;
    memcpy(copy + 12, &body, 4);
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    memcpy(copy, snap, len);
    copy[16] = 6;                                   /* bad encoding */
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    memcpy(copy, snap, len);
    copy[17] = 1;                                   /* bad BOM length */
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    memcpy(copy, snap, len);
    strip_checksum(copy);
    copy[32 + 4] = (uint8_t)BRD_EOL_LF;             /* non-last line */
    BrdDoc *ok = brd_doc_from_snapshot(copy, len, utest_fixture->pool);
    ASSERT_TRUE(ok != NULL);
    close_doc(ok);

    memcpy(copy, snap, len);
    uint32_t lines = get32(copy + 8);
    copy[32 + (size_t)(lines - 1) * 8 + 4] = (uint8_t)BRD_EOL_LF;
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    memcpy(copy, snap, len);
    uint32_t huge = 0xFFFFFFFFu;
    memcpy(copy + 32, &huge, 4);
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    free(copy);
    free(snap);
    close_doc(doc);
}

UTEST_F(SnapFixture, RecountsHeaderEscapes)
{
    static const uint8_t raw[] = { 'a', 0x80, 'b' };   /* one byte escape */
    BrdDoc *doc = doc_from_bytes(utest_fixture->pool, raw, sizeof raw,
                                 BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(1u, doc->escape_count);

    size_t len = 0;
    uint8_t *snap = brd_doc_snapshot(doc, &len);
    ASSERT_TRUE(snap != NULL);

    /* The header count is untrusted: a wrong value is ignored. */
    uint8_t *copy = (uint8_t *)malloc(len);
    ASSERT_TRUE(copy != NULL);
    memcpy(copy, snap, len);
    strip_checksum(copy);
    uint32_t wrong = 0;
    memcpy(copy + 22, &wrong, 4);
    BrdDoc *back = brd_doc_from_snapshot(copy, len, utest_fixture->pool);
    ASSERT_TRUE(back != NULL);
    ASSERT_EQ(1u, back->escape_count);
    ASSERT_TRUE(brd_doc_validate(back, NULL));
    close_doc(back);

    memcpy(copy, snap, len);
    strip_checksum(copy);
    wrong = 999;
    memcpy(copy + 22, &wrong, 4);
    back = brd_doc_from_snapshot(copy, len, utest_fixture->pool);
    ASSERT_TRUE(back != NULL);
    ASSERT_EQ(1u, back->escape_count);
    close_doc(back);

    free(copy);
    free(snap);
    close_doc(doc);
}

UTEST_F(SnapFixture, RejectsInvalidBody)
{
    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    static const uint8_t abc[] = "abc";
    brd_doc_insert_bytes(doc, 0, 0, abc, 3, &ei, &nr, &nc);

    size_t len = 0;
    uint8_t *snap = brd_doc_snapshot(doc, &len);
    ASSERT_TRUE(snap != NULL);
    uint8_t *copy = (uint8_t *)malloc(len);
    ASSERT_TRUE(copy != NULL);
    size_t body = 32u + (size_t)get32(snap + 8) * 8u;
    ASSERT_EQ(3u, get32(snap + 12));

    memcpy(copy, snap, len);
    strip_checksum(copy);
    copy[body] = 0xED; copy[body + 1] = 0xA0; copy[body + 2] = 0x80;
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    memcpy(copy, snap, len);
    strip_checksum(copy);
    copy[body] = 0xED; copy[body + 1] = 0xB4; copy[body + 2] = 0x80;
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    /* A well-formed escape is valid internal text; the header count is
     * recounted from the body. */
    memcpy(copy, snap, len);
    strip_checksum(copy);
    copy[body] = 0xED; copy[body + 1] = 0xB2; copy[body + 2] = 0x80;
    BrdDoc *back = brd_doc_from_snapshot(copy, len, utest_fixture->pool);
    ASSERT_TRUE(back != NULL);
    ASSERT_EQ(1u, back->escape_count);
    close_doc(back);

    free(copy);
    free(snap);
    close_doc(doc);
}

UTEST_F(SnapFixture, ChecksumRejectsFlip)
{
    static const char text[] = "abc\ndef";
    BrdDoc *doc = doc_from_bytes(utest_fixture->pool,
                                 (const uint8_t *)text, strlen(text),
                                 BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);
    size_t len = 0;
    uint8_t *snap = brd_doc_snapshot(doc, &len);
    ASSERT_TRUE(snap != NULL);
    uint8_t *copy = (uint8_t *)malloc(len);
    ASSERT_TRUE(copy != NULL);
    size_t body = 32u + (size_t)get32(snap + 8) * 8u;

    /* Every flip keeps a value the old reader accepted: only the CRC
     * separates it from a valid blob. */
    memcpy(copy, snap, len);
    copy[19] = copy[19] == 3 ? 1 : 3;               /* paste LF <-> CRLF */
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    memcpy(copy, snap, len);
    copy[32 + 5] ^= 0x80;                           /* index padding */
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    memcpy(copy, snap, len);
    copy[body] = 'b';                               /* valid UTF-8 body */
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    memcpy(copy, snap, len);
    copy[28] ^= 0x01;                               /* checksum byte */
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    memcpy(copy, snap, len);
    copy[26] = 2;                                   /* unknown flag */
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    free(copy);
    free(snap);
    close_doc(doc);
}

UTEST_F(SnapFixture, LegacyV2Loads)
{
    static const uint8_t raw[] = { 'a', 0x80, 'b', '\n', 'c' };
    BrdDoc *doc = doc_from_bytes(utest_fixture->pool, raw, sizeof raw,
                                 BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(1u, doc->escape_count);
    size_t len = 0;
    uint8_t *snap = brd_doc_snapshot(doc, &len);
    ASSERT_TRUE(snap != NULL);
    uint8_t *copy = (uint8_t *)malloc(len);
    ASSERT_TRUE(copy != NULL);
    memcpy(copy, snap, len);
    strip_checksum(copy);

    BrdDoc *back = brd_doc_from_snapshot(copy, len, utest_fixture->pool);
    ASSERT_TRUE(back != NULL);
    ASSERT_EQ(1u, back->escape_count);
    ASSERT_EQ(back->escape_count, brd_doc_recount_escapes(back));
    ASSERT_EQ((int)BRD_EOL_LF, (int)back->paste_eol);
    ASSERT_TRUE(serialize_equal(doc, back, BRD_ENC_UTF8, false));
    close_doc(back);

    free(copy);
    free(snap);
    close_doc(doc);
}

UTEST_F(SnapFixture, LegacyV1Loads)
{
    static const uint8_t raw[] = { 'a', 0x80, 'b', '\r', '\n', 'c' };
    BrdDoc *doc = doc_from_bytes(utest_fixture->pool, raw, sizeof raw,
                                 BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);
    size_t len = 0;
    uint8_t *snap = brd_doc_snapshot(doc, &len);
    ASSERT_TRUE(snap != NULL);
    size_t vlen = 0;
    uint8_t *v1 = to_v1(snap, &vlen);
    ASSERT_TRUE(v1 != NULL);

    ASSERT_EQ(get32(snap + 8), brd_snapshot_line_count(v1, vlen));
    BrdDoc *back = brd_doc_from_snapshot(v1, vlen, utest_fixture->pool);
    ASSERT_TRUE(back != NULL);
    ASSERT_EQ((int)BRD_ENC_UTF8, (int)back->file->encoding);
    ASSERT_EQ(0, (int)back->file->bom_len);
    ASSERT_FALSE(back->file->odd_tail);   /* v1 could not store the flag */
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)back->paste_eol);
    ASSERT_FALSE(back->is_mixed_eol);
    ASSERT_EQ(back->escape_count, brd_doc_recount_escapes(back));
    ASSERT_TRUE(serialize_equal(doc, back, BRD_ENC_UTF8, false));
    close_doc(back);

    free(v1);
    free(snap);
    close_doc(doc);
}

UTEST_F(SnapFixture, RejectsMidLineEolNone)
{
    static const char text[] = "abc\ndef";
    BrdDoc *doc = doc_from_bytes(utest_fixture->pool,
                                 (const uint8_t *)text, strlen(text),
                                 BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);
    size_t len = 0;
    uint8_t *snap = brd_doc_snapshot(doc, &len);
    ASSERT_TRUE(snap != NULL);
    uint8_t *copy = (uint8_t *)malloc(len);
    ASSERT_TRUE(copy != NULL);

    memcpy(copy, snap, len);
    strip_checksum(copy);
    copy[32 + 4] = (uint8_t)BRD_EOL_NONE;
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    free(copy);
    free(snap);
    close_doc(doc);
}

UTEST_F(SnapFixture, RejectsSplitUtf8AtLineBoundary)
{
    /* C3 A9 is a valid "é" as a whole body, but line 0 holds only C3. */
    size_t blen = 32u + 2u * 8u + 2u;
    uint8_t *blob = (uint8_t *)calloc(1, blen);
    ASSERT_TRUE(blob != NULL);
    put32(blob, BRD_SNAPSHOT_MAGIC);
    blob[4] = 2;
    put32(blob + 8, 2);
    put32(blob + 12, 2);
    blob[16] = (uint8_t)BRD_ENC_UTF8;
    blob[19] = (uint8_t)BRD_EOL_LF;
    put32(blob + 32, 1);
    blob[32 + 4] = (uint8_t)BRD_EOL_LF;
    put32(blob + 40, 1);
    blob[40 + 4] = (uint8_t)BRD_EOL_NONE;
    blob[48] = 0xC3;
    blob[49] = 0xA9;

    ASSERT_TRUE(brd_doc_from_snapshot(blob, blen,
                                      utest_fixture->pool) == NULL);
    free(blob);
}

UTEST_F(SnapFixture, RejectsSnapshotPasteNone)
{
    static const char text[] = "a\nb";
    BrdDoc *doc = doc_from_bytes(utest_fixture->pool,
                                 (const uint8_t *)text, strlen(text),
                                 BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);
    size_t len = 0;
    uint8_t *snap = brd_doc_snapshot(doc, &len);
    ASSERT_TRUE(snap != NULL);
    uint8_t *copy = (uint8_t *)malloc(len);
    ASSERT_TRUE(copy != NULL);

    memcpy(copy, snap, len);
    strip_checksum(copy);
    copy[19] = (uint8_t)BRD_EOL_NONE;
    ASSERT_TRUE(brd_doc_from_snapshot(copy, len, utest_fixture->pool) == NULL);

    free(copy);
    free(snap);
    close_doc(doc);
}

UTEST_F(SnapFixture, TextBytesCountsEolsAfterRestore)
{
    static const char text[] = "a\r\nb\r\nc";
    BrdDoc *doc = doc_from_bytes(utest_fixture->pool,
                                 (const uint8_t *)text, strlen(text),
                                 BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(7u, brd_doc_text_bytes(doc));   /* 1+2 + 1+2 + 1 */

    BrdDoc *back = snap_roundtrip(utest_fixture->pool, doc);
    ASSERT_TRUE(back != NULL);
    ASSERT_EQ(7u, brd_doc_text_bytes(back));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    static const uint8_t ins[] = "X";
    ASSERT_TRUE(brd_doc_insert_bytes(back, 1, 1, ins, 1, &ei, &nr, &nc));
    ASSERT_EQ(8u, brd_doc_text_bytes(back));
    ASSERT_TRUE(brd_doc_validate(back, NULL));

    close_doc(back);
    close_doc(doc);
}

UTEST_F(SnapFixture, LoadDiagnosticsRoundTrip)
{
    const uint8_t raw[] = { 0x41, 0x00, 0x41 };
    BrdDoc *doc = doc_from_bytes(utest_fixture->pool, raw, sizeof raw,
                                 BRD_ENC_UTF16_LE);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(doc->file->odd_tail);
    ASSERT_EQ(1u, doc->file->escape_count);

    BrdDoc *back = snap_roundtrip(utest_fixture->pool, doc);
    ASSERT_TRUE(back != NULL);
    ASSERT_TRUE(back->file->odd_tail);
    ASSERT_EQ(1u, back->file->escape_count);
    ASSERT_EQ(BRD_ENC_UTF16_LE, back->file->encoding);

    close_doc(back);
    close_doc(doc);
}

/* The direct clone must reproduce the snapshot round trip in every
 * observable way: blob bytes, file metadata, line views, document state
 * that the blob does not carry (version is aligned on the reference) and
 * the text_bytes cache. */
static void check_direct_clone(int *utest_result, BrdDoc *doc, FloPool *pool)
{
    size_t src_len = 0;
    uint8_t *src_blob = brd_doc_snapshot(doc, &src_len);
    ASSERT_TRUE(src_blob != NULL);
    BrdDoc *expect = brd_doc_from_snapshot(src_blob, src_len, pool);
    ASSERT_TRUE(expect != NULL);
    BrdDoc *clone = brd_doc_clone_internal(doc, pool);
    ASSERT_TRUE(clone != NULL);

    size_t clone_len = 0;
    uint8_t *clone_blob = brd_doc_snapshot(clone, &clone_len);
    ASSERT_TRUE(clone_blob != NULL);
    ASSERT_EQ(src_len, clone_len);
    ASSERT_EQ(0, memcmp(src_blob, clone_blob, src_len));

    ASSERT_EQ(doc->line_count, clone->line_count);
    ASSERT_TRUE(clone->file != NULL);
    ASSERT_EQ(expect->file->text_len, clone->file->text_len);
    ASSERT_EQ((int)expect->file->encoding, (int)clone->file->encoding);
    ASSERT_EQ((int)expect->file->bom_len, (int)clone->file->bom_len);
    ASSERT_EQ(expect->file->is_binary, clone->file->is_binary);
    ASSERT_EQ(expect->file->odd_tail, clone->file->odd_tail);
    ASSERT_EQ(expect->escape_count, clone->escape_count);
    ASSERT_EQ(clone->escape_count, brd_doc_recount_escapes(clone));
    ASSERT_EQ(doc->content_version, clone->content_version);
    ASSERT_EQ(doc->tab_size, clone->tab_size);
    ASSERT_EQ((int)doc->paste_eol, (int)clone->paste_eol);
    ASSERT_EQ(doc->is_mixed_eol, clone->is_mixed_eol);
    expect->content_version = doc->content_version;
    ASSERT_EQ(brd_doc_text_bytes(expect), brd_doc_text_bytes(clone));
    ASSERT_TRUE(brd_doc_validate(clone, NULL));

    for (int r = 0; r < doc->line_count; r++) {
        BrdLine *cl = brd_doc_line(clone, r);
        ASSERT_TRUE((cl->flags & BRD_LF_ACTIVE) == 0);
        BrdLineBytes a = brd_doc_line_bytes(doc, r);
        BrdLineBytes b = brd_doc_line_bytes(clone, r);
        ASSERT_EQ(a.len, b.len);
        if (a.len) ASSERT_EQ(0, memcmp(a.ptr, b.ptr, a.len));
        ASSERT_EQ((int)brd_doc_line(doc, r)->eol, (int)cl->eol);
    }

    free(clone_blob);
    free(src_blob);
    close_doc(clone);
    close_doc(expect);
}

UTEST_F(SnapFixture, DirectCloneMatchesSnapshot)
{
    /* mixed EOLs plus an edit: an active (gap) line must flatten into the
     * clone body */
    {
        static const char text[] = "a\r\nb\nc\rd";
        BrdDoc *doc = doc_from_bytes(utest_fixture->pool,
                                     (const uint8_t *)text, strlen(text),
                                     BRD_ENC_UTF8);
        ASSERT_TRUE(doc != NULL);
        BrdEditInfo ei;
        int nr = 0, nc = 0;
        static const uint8_t ins[] = "Z";
        ASSERT_TRUE(brd_doc_insert_bytes(doc, 1, 1, ins, 1, &ei, &nr, &nc));
        check_direct_clone(utest_result, doc, utest_fixture->pool);
        close_doc(doc);
    }

    /* CP1251 with a byte escape, an edit and the file's encoding flags */
    {
        size_t n = 0;
        uint8_t *bytes = load_asset("f2e5.txt", &n);
        ASSERT_TRUE(bytes != NULL);
        BrdDoc *doc = doc_from_bytes(utest_fixture->pool, bytes, n,
                                     BRD_ENC_CP1251);
        free(bytes);
        ASSERT_TRUE(doc != NULL);
        BrdEditInfo ei;
        int nr = 0, nc = 0;
        static const uint8_t ins[] = "X";
        brd_doc_insert_bytes(doc, 0, 2, ins, 1, &ei, &nr, &nc);
        check_direct_clone(utest_result, doc, utest_fixture->pool);
        close_doc(doc);
    }

    /* UTF-16LE with an odd tail and a byte escape */
    {
        static const uint8_t raw[] = { 0x41, 0x00, 0x41 };
        BrdDoc *doc = doc_from_bytes(utest_fixture->pool, raw, sizeof raw,
                                     BRD_ENC_UTF16_LE);
        ASSERT_TRUE(doc != NULL);
        ASSERT_TRUE(doc->file->odd_tail);
        check_direct_clone(utest_result, doc, utest_fixture->pool);
        close_doc(doc);
    }

    /* fileless NoName document: gap lines only, explicit paste EOL */
    {
        BrdDoc *doc = brd_doc_new(utest_fixture->pool);
        ASSERT_TRUE(doc != NULL);
        doc->paste_eol = BRD_EOL_LF;
        BrdEditInfo ei;
        int nr = 0, nc = 0;
        static const uint8_t hello[] = "hello";
        static const uint8_t world[] = "world";
        brd_doc_insert_bytes(doc, 0, 0, hello, 5, &ei, &nr, &nc);
        brd_doc_enter(doc, 0, 5, &ei, &nr, &nc);
        brd_doc_insert_bytes(doc, 1, 0, world, 5, &ei, &nr, &nc);
        check_direct_clone(utest_result, doc, utest_fixture->pool);
        close_doc(doc);
    }

    /* empty fileless document */
    {
        BrdDoc *doc = brd_doc_new(utest_fixture->pool);
        ASSERT_TRUE(doc != NULL);
        check_direct_clone(utest_result, doc, utest_fixture->pool);
        close_doc(doc);
    }

    /* paste EOL and mixed flag diverge from index inference: edits do not
     * update is_mixed_eol, so the clone must copy the source flags */
    {
        static const char text[] = "a\nb\n";
        BrdDoc *doc = doc_from_bytes(utest_fixture->pool,
                                     (const uint8_t *)text, strlen(text),
                                     BRD_ENC_UTF8);
        ASSERT_TRUE(doc != NULL);
        ASSERT_FALSE(doc->is_mixed_eol);
        ASSERT_TRUE(brd_doc_set_paste_eol(doc, BRD_EOL_CRLF));
        BrdEditInfo ei;
        int nr = 0, nc = 0;
        ASSERT_TRUE(brd_doc_enter(doc, 0, 1, &ei, &nr, &nc));
        ASSERT_FALSE(doc->is_mixed_eol);
        check_direct_clone(utest_result, doc, utest_fixture->pool);
        close_doc(doc);
    }
}

UTEST_F(SnapFixture, LiveEscapeCountRoundTrip)
{
    static const uint8_t raw[] = { 0xB2, '\n', 0xB2 };
    BrdDoc *doc = doc_from_bytes(utest_fixture->pool, raw, sizeof raw,
                                 BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(2u, doc->escape_count);

    BrdEditInfo ei;
    ASSERT_TRUE(brd_doc_delete_range(doc, 0, 0, 0, 3, &ei));
    ASSERT_EQ(1u, doc->escape_count);

    BrdDoc *back = snap_roundtrip(utest_fixture->pool, doc);
    ASSERT_TRUE(back != NULL);
    ASSERT_EQ(1u, back->escape_count);
    ASSERT_EQ(back->escape_count, brd_doc_recount_escapes(back));

    close_doc(back);
    close_doc(doc);
}

UTEST_F(SnapFixture, LoadStatusReportsOOM)
{
    size_t n = 0;
    uint8_t *bytes = load_asset("f2e5.txt", &n);
    ASSERT_TRUE(bytes != NULL);
    BrdDoc *doc = doc_from_bytes(utest_fixture->pool, bytes, n,
                                 BRD_ENC_CP1251);
    free(bytes);
    ASSERT_TRUE(doc != NULL);

    size_t len = 0;
    uint8_t *blob = brd_doc_snapshot(doc, &len);
    ASSERT_TRUE(blob != NULL);
    close_doc(doc);

    /* file, lines, raw, then the BrdDoc itself: every one must report
     * OOM instead of the generic INVALID. */
    for (unsigned ordinal = 1; ordinal <= 4; ordinal++) {
        brd_alloc_fail_at(ordinal);
        BrdDocLoadStatus st = BRD_DOC_LOAD_OK;
        BrdDoc *back = brd_doc_from_snapshot_ex(blob, len,
                                                utest_fixture->pool, &st);
        brd_alloc_fail_at(0);
        ASSERT_TRUE(back == NULL);
        ASSERT_EQ(BRD_DOC_LOAD_OOM, st);
    }

    BrdDocLoadStatus ok = BRD_DOC_LOAD_INVALID;
    BrdDoc *back = brd_doc_from_snapshot_ex(blob, len, utest_fixture->pool,
                                            &ok);
    ASSERT_TRUE(back != NULL);
    ASSERT_EQ(BRD_DOC_LOAD_OK, ok);
    close_doc(back);
    free(blob);
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
#if defined(_WIN32) && defined(_DEBUG)
    quiet_crt();
#endif
    setvbuf(stdout, NULL, _IONBF, 0);
    return utest_main(argc, argv);
}
