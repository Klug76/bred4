/*
 * tests/test_brd_save.c — faithful save: the serializer turns a document
 * back into raw bytes. Load-bearing cases: byte-exact round-trip for all
 * encodings (broken bytes ride escapes, mixed EOLs survive), clean lines
 * stay verbatim under edits, forced EOL/BOM only touch terminators.
 */

#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_save.h"
#include "core/brd_doc.h"
#include "core/brd_sesc.h"
#include "test_vmem.h"
#include <string.h>
#include <stdlib.h>

struct SaveFixture { FloPool *pool; };

UTEST_F_SETUP(SaveFixture)
{
    utest_fixture->pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
}

UTEST_F_TEARDOWN(SaveFixture)
{
    (void)utest_result;
    size_t live = 0, bytes = 0;
    flo_live_state(utest_fixture->pool, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);
    flo_self_test(utest_fixture->pool, false);
    flo_pool_destroy(utest_fixture->pool);
}

/* ── helpers ──────────────────────────────────────────────────────────── */

static BrdDoc *doc_from_bytes(struct SaveFixture *fx, const uint8_t *bytes,
                              size_t len, BrdEncoding enc)
{
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    memcpy(buf, bytes, len);
    buf[len] = 0;
    buf[len + 1] = 0;
    BrdFile *file = brd_file_from_mem_enc(buf, len, enc);
    if (!file) return NULL;
    BrdDoc *doc = brd_doc_from_file(file, fx->pool);
    if (!doc) {
        brd_file_close(file);
        return NULL;
    }
    return doc;   /* close: brd_doc_close then brd_file_close */
}

static void close_doc(BrdDoc *doc)
{
    if (!doc) return;
    brd_file_close(doc->file);
    doc->file = NULL;
    brd_doc_close(doc);
}

static void serialize_of(BrdDoc *doc, BrdEncoding enc, bool bom,
                         uint8_t **out, size_t *out_len, BrdSaveStats *st)
{
    BrdSaveOpts o = { enc, BRD_EOL_NONE, bom };
    *out = brd_doc_serialize(doc, &o, out_len, st);
}

/* ── byte-exact round-trips ───────────────────────────────────────────── */

UTEST_F(SaveFixture, RoundTripAllEncodings)
{
    static const struct {
        BrdEncoding enc;
        const uint8_t *bytes;
        size_t len;
    } cases[] = {
        { BRD_ENC_UTF8, (const uint8_t *)"привет\r\nhello\r\nмир", 27 },
          /* mixed EOL: CRLF, LF, CR inside one UTF-8 file */
        { BRD_ENC_UTF8, (const uint8_t *)"a\r\nb\nc\rd", 9 },
          /* broken UTF-8 bytes -> escapes -> back exact */
        { BRD_ENC_UTF8, (const uint8_t *)"ok\x80\xC1\ndone", 9 },
        { BRD_ENC_CP1251, (const uint8_t *)"тест\x98 end", 9 },
          /* 0x98 is undefined in cp1251: sole escape path */
        { BRD_ENC_CP1251,
          (const uint8_t *)"\xd2\xe5\xf1\xf2 \xa0 , \x97 \xab\xbb", 13 },
        { BRD_ENC_CP866, (const uint8_t *)"\x80\xa5\xa7\xaa \x91:", 7 },
        { BRD_ENC_KOI8_R, (const uint8_t *)"\xd4\xd5\xd3\xd4 \xc1 \xd0\xd2",
          9 },
        { BRD_ENC_UTF16_LE, (const uint8_t *)"\x41\x00\x42\x00", 4 },
          /* unpaired surrogate units ride escapes */
        { BRD_ENC_UTF16_LE, (const uint8_t *)"\x41\x00\xd8\x00\x02\x00",
          6 },
        { BRD_ENC_UTF16_BE, (const uint8_t *)"\x00\x41\x00\x42", 4 },
    };

    /* fix the intended encodings with explicit literals above; the
     * UTF-16 cases above lack BOMs — from_mem_enc keeps our enc */
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        BrdDoc *doc = doc_from_bytes(utest_fixture, cases[i].bytes,
                                     cases[i].len, cases[i].enc);
        ASSERT_TRUE(doc != NULL);
        uint8_t *out = NULL;
        size_t out_len = 0;
        BrdSaveStats st = { .unrepr_row0 = -1 };
        serialize_of(doc, cases[i].enc, false, &out, &out_len, &st);
        ASSERT_TRUE(out != NULL);
        ASSERT_EQ(cases[i].len, out_len);
        if (out_len == cases[i].len)
            ASSERT_EQ(0, memcmp(out, cases[i].bytes, cases[i].len));
        free(out);
        close_doc(doc);
    }
}

UTEST_F(SaveFixture, RoundTripUtf16LeWithBom)
{
    const uint8_t raw[] = { 0xFF, 0xFE, 'a', 0, '\r', 0, '\n', 0, 'b', 0 };
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, sizeof raw,
                                 BRD_ENC_UTF16_LE);
    ASSERT_TRUE(doc != NULL);
    uint8_t *out = NULL;
    size_t out_len = 0;
    serialize_of(doc, BRD_ENC_UTF16_LE, true, &out, &out_len, NULL);
    ASSERT_TRUE(out != NULL);
    ASSERT_EQ(sizeof raw, out_len);
    ASSERT_EQ(0, memcmp(out, raw, sizeof raw));
    free(out);
    close_doc(doc);
}

UTEST_F(SaveFixture, RoundTripUtf16BeWithBom)
{
    const uint8_t raw[] = { 0xFE, 0xFF, 0, 'a', 0, '\r', 0, '\n', 0, 'b' };
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, sizeof raw,
                                 BRD_ENC_UTF16_BE);
    ASSERT_TRUE(doc != NULL);
    uint8_t *out = NULL;
    size_t out_len = 0;
    serialize_of(doc, BRD_ENC_UTF16_BE, true, &out, &out_len, NULL);
    ASSERT_TRUE(out != NULL);
    ASSERT_EQ(sizeof raw, out_len);
    ASSERT_EQ(0, memcmp(out, raw, sizeof raw));
    free(out);
    close_doc(doc);
}

UTEST_F(SaveFixture, BomLoadedButUncheckedNotWritten)
{
    /* a doc loaded from a BOM file saves without BOM when the Save As
     * checkbox was cleared: "as was" is only a default, bom=false wins */
    const uint8_t raw[] = { 0xFF, 0xFE, 'a', 0, 'b', 0 };
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, sizeof raw,
                                 BRD_ENC_UTF16_LE);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(doc->file->bom_len != 0);

    uint8_t *out = NULL;
    size_t out_len = 0;
    serialize_of(doc, BRD_ENC_UTF16_LE, false, &out, &out_len, NULL);
    ASSERT_TRUE(out != NULL);
    const uint8_t want[] = { 'a', 0, 'b', 0 };
    ASSERT_EQ(sizeof want, out_len);
    ASSERT_EQ(0, memcmp(out, want, sizeof want));
    free(out);
    close_doc(doc);
}

UTEST_F(SaveFixture, RoundTripBinaryWithNul)
{
    const uint8_t raw[] = { 'x', 'x', 0x00, 'y', '!', '\r', '\n', 0x00 };
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, sizeof raw,
                                 BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);
    uint8_t *out = NULL;
    size_t out_len = 0;
    serialize_of(doc, BRD_ENC_UTF8, false, &out, &out_len, NULL);
    ASSERT_TRUE(out != NULL);
    ASSERT_EQ(sizeof raw, out_len);
    ASSERT_EQ(0, memcmp(out, raw, sizeof raw));
    free(out);
    close_doc(doc);
}

/* ── edits keep everything else verbatim ─────────────────────────────── */

UTEST_F(SaveFixture, EditedLineOnlyLineChanges)
{
    /* three cp1251 lines; edit the middle one, everything else byte-wise */
    const uint8_t raw[] = "\xd2\xe5\xf1\xf2\x31\r\n"
                          "\xd2\xe5\xf1\xf2\x32\r\n"
                          "\xd2\xe5\xf1\xf2\x33";
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, 19, BRD_ENC_CP1251);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(3, doc->line_count);

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 1, 0, (const uint8_t *)"ABC", 3, &ei, &nr, &nc);

    uint8_t *out = NULL;
    size_t out_len = 0;
    BrdSaveStats st = { .unrepr_row0 = -1 };
    serialize_of(doc, BRD_ENC_CP1251, false, &out, &out_len, &st);
    ASSERT_TRUE(out != NULL);

    const uint8_t want[] = "\xd2\xe5\xf1\xf2\x31\r\n"
                           "ABC\xd2\xe5\xf1\xf2\x32\r\n"
                           "\xd2\xe5\xf1\xf2\x33";
    ASSERT_EQ(sizeof want - 1, out_len);
    ASSERT_EQ(0, memcmp(out, want, sizeof want - 1));
    ASSERT_FALSE(st.has_escapes);
    free(out);
    close_doc(doc);
}

UTEST_F(SaveFixture, EolOverrideReplacesTerminators)
{
    const uint8_t raw[] = "a\r\nb\nc\r\n";
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, 8, BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);

    BrdSaveOpts o = { BRD_ENC_UTF8, BRD_EOL_LF, false };
    size_t out_len = 0;
    uint8_t *out = brd_doc_serialize(doc, &o, &out_len, NULL);
    ASSERT_TRUE(out != NULL);
    /* lines: a, b, c, trailing empty (file ended with EOL); the forced
     * EOL applies to every line but the last one */
    const uint8_t want[] = "a\nb\nc\n";
    ASSERT_EQ(sizeof want - 1, out_len);
    ASSERT_EQ(0, memcmp(out, want, sizeof want - 1));
    free(out);

    o.eol_override = BRD_EOL_CR;
    out = brd_doc_serialize(doc, &o, &out_len, NULL);
    ASSERT_TRUE(out != NULL);
    const uint8_t want2[] = "a\rb\rc\r";
    ASSERT_EQ(sizeof want2 - 1, out_len);
    ASSERT_EQ(0, memcmp(out, want2, sizeof want2 - 1));
    free(out);
    close_doc(doc);
}

UTEST_F(SaveFixture, BomWrittenWhenAsked)
{
    const uint8_t raw[] = "hi";
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, 2, BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);

    uint8_t *out = NULL;
    size_t out_len = 0;
    serialize_of(doc, BRD_ENC_UTF8, true, &out, &out_len, NULL);
    ASSERT_TRUE(out != NULL);
    const uint8_t want[] = { 0xEF, 0xBB, 0xBF, 'h', 'i' };
    ASSERT_EQ(sizeof want, out_len);
    ASSERT_EQ(0, memcmp(out, want, sizeof want));
    free(out);

    /* retargeting the file to UTF-16: clean lines walk the codec too
     * (internal bytes are the single source for every save) */
    BrdSaveOpts o = { BRD_ENC_UTF16_LE, BRD_EOL_NONE, true };
    uint8_t *out16 = brd_doc_serialize(doc, &o, &out_len, NULL);
    ASSERT_TRUE(out16 != NULL);
    const uint8_t want16[] = { 0xFF, 0xFE, 'h', 0, 'i', 0 };
    ASSERT_EQ(sizeof want16, out_len);
    ASSERT_EQ(0, memcmp(out16, want16, sizeof want16));
    free(out16);
    close_doc(doc);
}

/* ── save-layer warnings ─────────────────────────────────────────────── */

UTEST_F(SaveFixture, UnrepresentableCountedAndReplaced)
{
    const uint8_t raw[] = "\xd2\xe5\xf1\xf2";   /* Russian "test" in 1251 */
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, 4, BRD_ENC_CP1251);
    ASSERT_TRUE(doc != NULL);

    /* type a CJK char into line 0, then save into 1251 */
    BrdEditInfo ei;
    int nr, nc;
    const uint8_t mid[] = "\xe4\xb8\xad";       /* 中 */
    brd_doc_insert_bytes(doc, 0, 2, mid, 3, &ei, &nr, &nc);

    size_t out_len = 0;
    BrdSaveStats st = { .unrepr_row0 = -1 };
    BrdSaveOpts o = { BRD_ENC_CP1251, BRD_EOL_NONE, false };
    uint8_t *out = brd_doc_serialize(doc, &o, &out_len, &st);
    ASSERT_TRUE(out != NULL);
    ASSERT_EQ(1, st.unrepr_count);
    ASSERT_EQ(0, st.unrepr_row0);
    ASSERT_EQ(5, (int)out_len);
    free(out);
    close_doc(doc);
}

UTEST_F(SaveFixture, CrossEncodingEscapeReplaced)
{
    const uint8_t raw[] = "\xd2\xe5\xf1\xf2\x98";   /* 0x98: 1251 escape;
                                                     * 0xD2 = capital TE */
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, 5, BRD_ENC_CP1251);
    ASSERT_TRUE(doc != NULL);

    /* another target encoding: the escape cannot be carried over, it
     * becomes '?' and is counted */
    BrdSaveOpts o = { BRD_ENC_CP866, BRD_EOL_NONE, false };
    size_t out_len = 0;
    BrdSaveStats st = { .unrepr_row0 = -1 };
    uint8_t *out = brd_doc_serialize(doc, &o, &out_len, &st);
    ASSERT_TRUE(out != NULL);
    ASSERT_FALSE(st.has_escapes);
    ASSERT_EQ(1, st.escape_count);
    ASSERT_EQ(0, st.unrepr_count);
    const uint8_t want[] = { 0x92, 0xA5, 0xE1, 0xE2, 0x3F };
    ASSERT_EQ(sizeof want, out_len);
    ASSERT_EQ(0, memcmp(out, want, sizeof want));
    free(out);
    close_doc(doc);
}

UTEST_F(SaveFixture, CrossEncodingEscapeToUtf8IsValid)
{
    const uint8_t raw[] = "\xd2\xe5\xf1\xf2\x98";
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, 5, BRD_ENC_CP1251);
    ASSERT_TRUE(doc != NULL);

    uint8_t *out = NULL;
    size_t out_len = 0;
    BrdSaveStats st = { .unrepr_row0 = -1 };
    serialize_of(doc, BRD_ENC_UTF8, false, &out, &out_len, &st);
    ASSERT_TRUE(out != NULL);
    ASSERT_EQ(1, st.escape_count);
    /* valid UTF-8 throughout: the escape turned into '?' */
    const uint8_t want[] = { 0xD0, 0xA2, 0xD0, 0xB5, 0xD1, 0x81, 0xD1, 0x82,
                             0x3F };
    ASSERT_EQ(sizeof want, out_len);
    ASSERT_EQ(0, memcmp(out, want, sizeof want));
    free(out);
    close_doc(doc);
}

UTEST_F(SaveFixture, CrossEncodingEscapeToUtf16)
{
    const uint8_t raw[] = "\xd2\xe5\xf1\xf2\x98";
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, 5, BRD_ENC_CP1251);
    ASSERT_TRUE(doc != NULL);

    uint8_t *out = NULL;
    size_t out_len = 0;
    BrdSaveStats st = { .unrepr_row0 = -1 };
    serialize_of(doc, BRD_ENC_UTF16_LE, false, &out, &out_len, &st);
    ASSERT_TRUE(out != NULL);
    ASSERT_EQ(1, st.escape_count);
    /* two-byte units, so the replaced escape also takes two bytes */
    const uint8_t want[] = { 0x22, 0x04, 0x35, 0x04, 0x41, 0x04, 0x42, 0x04,
                             0x3F, 0x00 };
    ASSERT_EQ(sizeof want, out_len);
    ASSERT_EQ(0, memcmp(out, want, sizeof want));
    free(out);
    close_doc(doc);
}

UTEST_F(SaveFixture, SameEncodingSaveTouchesOnlyEditedBytes)
{
    /* binary-ish 1251: NUL is ordinary text, 0x98 is an escape */
    static const uint8_t raw[] = {
        'a', 'b', 0x98, 0x00, 'c', 'd', '\r', '\n', 'e', 'f', 0x98, 'g', 'h'
    };
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, sizeof raw,
                                 BRD_ENC_CP1251);
    ASSERT_TRUE(doc != NULL);

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 0, 2, (const uint8_t *)"Z", 1, &ei, &nr, &nc);

    uint8_t *out = NULL;
    size_t out_len = 0;
    BrdSaveStats st = { .unrepr_row0 = -1 };
    serialize_of(doc, BRD_ENC_CP1251, false, &out, &out_len, &st);
    ASSERT_TRUE(out != NULL);
    static const uint8_t want[] = {
        'a', 'b', 'Z', 0x98, 0x00, 'c', 'd', '\r', '\n',
        'e', 'f', 0x98, 'g', 'h'
    };
    ASSERT_EQ(sizeof want, out_len);
    ASSERT_EQ(0, memcmp(out, want, sizeof want));
    ASSERT_EQ(0, st.escape_count);
    ASSERT_TRUE(st.has_escapes);
    free(out);
    close_doc(doc);
}

UTEST_F(SaveFixture, SameEncodingEscapeRestoresByte)
{
    const uint8_t raw[] = "\xd2\xe5\xf1\xf2\x98\ndone";
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, 10, BRD_ENC_CP1251);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(2, doc->line_count);

    /* type before the escape byte, then save into 1251: the raw byte
     * 0x98 comes back verbatim */
    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"go", 2, &ei, &nr, &nc);

    uint8_t *out = NULL;
    size_t out_len = 0;
    BrdSaveStats st = { .unrepr_row0 = -1 };
    serialize_of(doc, BRD_ENC_CP1251, false, &out, &out_len, &st);
    ASSERT_TRUE(out != NULL);
    const uint8_t want[] = "go\xd2\xe5\xf1\xf2\x98\ndone";
    ASSERT_EQ(sizeof want - 1, out_len);
    ASSERT_EQ(0, memcmp(out, want, sizeof want - 1));
    ASSERT_TRUE(st.has_escapes);
    free(out);
    close_doc(doc);
}

UTEST_F(SaveFixture, OddTailUnchangedIsNotFlagged)
{
    const uint8_t raw[] = { 0x41, 0x00, 0x41 };
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, sizeof raw,
                                 BRD_ENC_UTF16_LE);
    ASSERT_TRUE(doc != NULL);

    uint8_t *out = NULL;
    size_t out_len = 0;
    BrdSaveStats st = { .unrepr_row0 = -1 };
    serialize_of(doc, BRD_ENC_UTF16_LE, false, &out, &out_len, &st);
    ASSERT_TRUE(out != NULL);
    ASSERT_EQ(sizeof raw, out_len);
    ASSERT_EQ(0, memcmp(out, raw, sizeof raw));
    ASSERT_FALSE(st.odd_tail_shifted);
    ASSERT_TRUE(st.has_escapes);
    free(out);
    close_doc(doc);
}

UTEST_F(SaveFixture, OddTailAppendIsFlagged)
{
    const uint8_t raw[] = { 0x41, 0x00, 0x41 };
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, sizeof raw,
                                 BRD_ENC_UTF16_LE);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(1, doc->line_count);
    ASSERT_EQ(4u, brd_doc_line_len(doc, 0));   /* 'A' + 3-byte escape */

    BrdEditInfo ei;
    int nr, nc;
    brd_doc_insert_bytes(doc, 0, 4, (const uint8_t *)"B", 1, &ei, &nr, &nc);
    ASSERT_EQ(5, nc);

    uint8_t *out = NULL;
    size_t out_len = 0;
    BrdSaveStats st = { .unrepr_row0 = -1 };
    serialize_of(doc, BRD_ENC_UTF16_LE, false, &out, &out_len, &st);
    ASSERT_TRUE(out != NULL);
    const uint8_t want[] = { 0x41, 0x00, 0x41, 0x42, 0x00 };
    ASSERT_EQ(sizeof want, out_len);
    ASSERT_EQ(0, memcmp(out, want, sizeof want));
    ASSERT_TRUE(st.odd_tail_shifted);
    ASSERT_TRUE(st.has_escapes);

    uint8_t *copy = (uint8_t *)malloc(out_len + 2);
    ASSERT_TRUE(copy != NULL);
    memcpy(copy, out, out_len);
    copy[out_len]     = 0;
    copy[out_len + 1] = 0;
    free(out);

    BrdFile *re = brd_file_from_mem_enc(copy, out_len, BRD_ENC_UTF16_LE);
    ASSERT_TRUE(re != NULL);
    ASSERT_EQ(1u, re->escape_count);
    ASSERT_TRUE(re->odd_tail);
    const uint8_t *p = re->text_buf + re->line_index[0].off;
    size_t n = re->line_index[0].len;
    ASSERT_EQ('A', brd_sesc_cp_at(p, n));
    uint32_t s = brd_sesc_seq_len(p, n);
    ASSERT_EQ(0x4241u, brd_sesc_cp_at(p + s, n - s));
    s += brd_sesc_seq_len(p + s, n - s);
    ASSERT_EQ(0xDC00u, brd_sesc_cp_at(p + s, n - s));
    brd_file_close(re);
    close_doc(doc);
}

UTEST_F(SaveFixture, SourceOffsetsMatchSerializedImage)
{
    const uint8_t raw[] = "ab\r\ncd\nef";
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, sizeof raw - 1,
                                 BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);

    BrdSaveOpts u8 = { BRD_ENC_UTF8, BRD_EOL_NONE, false };
    static const struct { int row; uint32_t col; size_t caret, line; } p8[] = {
        {0, 0, 0, 0}, {0, 1, 1, 0}, {0, 2, 2, 0},
        {1, 0, 4, 4}, {1, 1, 5, 4}, {1, 2, 6, 4},
        {2, 0, 7, 7}, {2, 1, 8, 7}, {2, 2, 9, 7},
    };
    for (size_t i = 0; i < sizeof p8 / sizeof p8[0]; i++) {
        BrdSourceOffsets so;
        ASSERT_TRUE(brd_doc_source_offsets(doc, &u8, p8[i].row,
                                           p8[i].col, &so));
        ASSERT_EQ(p8[i].caret, so.caret);
        ASSERT_EQ(p8[i].line, so.line);
    }
    size_t len = 0;
    uint8_t *ser = brd_doc_serialize(doc, &u8, &len, NULL);
    ASSERT_TRUE(ser != NULL);
    ASSERT_EQ(9u, len);
    free(ser);

    BrdSaveOpts u16 = { BRD_ENC_UTF16_LE, BRD_EOL_NONE, true };
    static const struct { int row; uint32_t col; size_t caret, line; } p16[] = {
        {0, 0, 2, 2}, {0, 1, 4, 2}, {0, 2, 6, 2},
        {1, 0, 10, 10}, {1, 1, 12, 10}, {1, 2, 14, 10},
        {2, 0, 16, 16}, {2, 1, 18, 16}, {2, 2, 20, 16},
    };
    for (size_t i = 0; i < sizeof p16 / sizeof p16[0]; i++) {
        BrdSourceOffsets so;
        ASSERT_TRUE(brd_doc_source_offsets(doc, &u16, p16[i].row,
                                           p16[i].col, &so));
        ASSERT_EQ(p16[i].caret, so.caret);
        ASSERT_EQ(p16[i].line, so.line);
    }
    ser = brd_doc_serialize(doc, &u16, &len, NULL);
    ASSERT_TRUE(ser != NULL);
    ASSERT_EQ(20u, len);
    free(ser);
    close_doc(doc);

    const uint8_t empty[] = "a\n\nb";
    doc = doc_from_bytes(utest_fixture, empty, sizeof empty - 1,
                         BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);
    BrdSourceOffsets so;
    ASSERT_TRUE(brd_doc_source_offsets(doc, &u8, 1, 0, &so));
    ASSERT_EQ(2u, so.caret);                    /* empty line: start == caret */
    ASSERT_EQ(2u, so.line);
    ASSERT_TRUE(brd_doc_source_offsets(doc, &u8, 2, 0, &so));
    ASSERT_EQ(3u, so.caret);
    ASSERT_EQ(3u, so.line);
    close_doc(doc);

    const uint8_t esc[] = { 0x98 };             /* undefined in cp1251 */
    doc = doc_from_bytes(utest_fixture, esc, sizeof esc, BRD_ENC_CP1251);
    ASSERT_TRUE(doc != NULL);
    ASSERT_EQ(3u, brd_doc_line_len(doc, 0));
    BrdSaveOpts cp = { BRD_ENC_CP1251, BRD_EOL_NONE, false };
    ASSERT_TRUE(brd_doc_source_offsets(doc, &cp, 0, 3, &so));
    ASSERT_EQ(1u, so.caret);                    /* escape -> raw byte */
    ASSERT_EQ(0u, so.line);
    BrdSaveOpts x16 = { BRD_ENC_UTF16_LE, BRD_EOL_NONE, false };
    ASSERT_TRUE(brd_doc_source_offsets(doc, &x16, 0, 3, &so));
    ASSERT_EQ(2u, so.caret);                    /* escape -> '?' unit */
    close_doc(doc);
}

UTEST_F(SaveFixture, SourceOffsetsIndexSerializedImage)
{
    const uint8_t raw[] = "ab\r\ncd\nef";
    BrdDoc *doc = doc_from_bytes(utest_fixture, raw, sizeof raw - 1,
                                 BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);

    BrdSaveOpts u8 = { BRD_ENC_UTF8, BRD_EOL_LF, true };
    size_t len = 0;
    uint8_t *ser = brd_doc_serialize(doc, &u8, &len, NULL);
    ASSERT_TRUE(ser != NULL);
    ASSERT_EQ(11u, len);   /* BOM + "ab\n" + "cd\n" + "ef" */

    static const struct {
        int row; uint32_t col; size_t line, caret; char at_line, at_caret;
    } p8[] = {
        {0, 0, 3, 3, 'a', 'a'},
        {0, 1, 3, 4, 'a', 'b'},
        {1, 0, 6, 6, 'c', 'c'},
        {1, 1, 6, 7, 'c', 'd'},
        {2, 0, 9, 9, 'e', 'e'},
        {2, 1, 9, 10, 'e', 'f'},
    };
    for (size_t i = 0; i < sizeof p8 / sizeof p8[0]; i++) {
        BrdSourceOffsets so;
        ASSERT_TRUE(brd_doc_source_offsets(doc, &u8, p8[i].row,
                                           p8[i].col, &so));
        ASSERT_EQ(p8[i].line, so.line);
        ASSERT_EQ(p8[i].caret, so.caret);
        ASSERT_EQ(p8[i].at_line, (char)ser[so.line]);
        ASSERT_EQ(p8[i].at_caret, (char)ser[so.caret]);
    }
    free(ser);

    BrdSaveOpts u16 = { BRD_ENC_UTF16_LE, BRD_EOL_LF, true };
    ser = brd_doc_serialize(doc, &u16, &len, NULL);
    ASSERT_TRUE(ser != NULL);
    ASSERT_EQ(18u, len);   /* BOM + 3 lines of 2 units each + 2 LF units */

    BrdSourceOffsets so;
    ASSERT_TRUE(brd_doc_source_offsets(doc, &u16, 0, 1, &so));
    ASSERT_EQ(2u, so.line);
    ASSERT_EQ(4u, so.caret);
    ASSERT_EQ('b', (char)ser[so.caret]);
    ASSERT_EQ(0, (int)ser[so.caret + 1]);
    ASSERT_TRUE(brd_doc_source_offsets(doc, &u16, 2, 0, &so));
    ASSERT_EQ(14u, so.line);
    ASSERT_EQ('e', (char)ser[so.line]);
    free(ser);
    close_doc(doc);

    doc = doc_from_bytes(utest_fixture, raw, sizeof raw - 1, BRD_ENC_UTF8);
    ASSERT_TRUE(doc != NULL);
    BrdEditInfo ei;
    int nr = 0, nc = 0;
    ASSERT_TRUE(brd_doc_insert_bytes(doc, 0, 0, (const uint8_t *)"X", 1,
                                     &ei, &nr, &nc));
    BrdSaveOpts plain = { BRD_ENC_UTF8, BRD_EOL_NONE, false };
    ser = brd_doc_serialize(doc, &plain, &len, NULL);
    ASSERT_TRUE(ser != NULL);
    ASSERT_TRUE(brd_doc_source_offsets(doc, &plain, 0, 1, &so));
    ASSERT_EQ(0u, so.line);
    ASSERT_EQ(1u, so.caret);
    ASSERT_EQ('X', (char)ser[so.caret - 1]);
    ASSERT_EQ('a', (char)ser[so.caret]);

    ASSERT_TRUE(brd_doc_source_offsets(doc, &plain, 0, 999, &so));
    ASSERT_EQ(3u, so.caret);   /* clamped to the edited line end */
    ASSERT_FALSE(brd_doc_source_offsets(doc, &plain, -1, 0, &so));
    ASSERT_FALSE(brd_doc_source_offsets(doc, &plain, doc->line_count, 0, &so));
    ASSERT_FALSE(brd_doc_source_offsets(NULL, &plain, 0, 0, &so));
    ASSERT_FALSE(brd_doc_source_offsets(doc, NULL, 0, 0, &so));
    free(ser);
    close_doc(doc);
}

UTEST_MAIN()