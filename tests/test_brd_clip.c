/*
 * tests/test_brd_clip.c — clipboard payload policy shared by the
 * platform layers: the internal-bytes -> external UTF-8 conversion and
 * the vscode-editor-data column marker.
 */

#include "utest.h"
#include "core/brd_clip.h"
#include "core/diag/brd_json_dom.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool bytes_are(const uint8_t *b, uint32_t n, const char *want)
{
    size_t w = strlen(want);
    return n == w && (n == 0 || memcmp(b, want, n) == 0);
}

/* Escaped raw byte 0x80 in the internal representation: U+DC80. */
static const char esc80[] = "\xED\xB2\x80";

static bool conv(const char *in, BrdEol eol, uint8_t **out, uint32_t *out_len)
{
    return brd_clip_external_bytes((const uint8_t *)in, (uint32_t)strlen(in),
                                   eol, out, out_len);
}

UTEST(CoreClip, ExternalBytesEolAndSeparators)
{
    uint8_t *out = NULL;
    uint32_t n = 0;

    /* CRLF pair -> one separator; the target EOL is emitted per row */
    ASSERT_TRUE(conv("ab\r\ncd", BRD_EOL_LF, &out, &n));
    ASSERT_TRUE(bytes_are(out, n, "ab\ncd"));
    free(out);
    ASSERT_TRUE(conv("ab\r\ncd", BRD_EOL_CRLF, &out, &n));
    ASSERT_TRUE(bytes_are(out, n, "ab\r\ncd"));
    free(out);
    /* lone CR and lone LF are separators too */
    ASSERT_TRUE(conv("a\rb\nc", BRD_EOL_LF, &out, &n));
    ASSERT_TRUE(bytes_are(out, n, "a\nb\nc"));
    free(out);
    /* empty payload: nothing allocated */
    ASSERT_TRUE(conv("", BRD_EOL_LF, &out, &n));
    ASSERT_TRUE(out == NULL && n == 0);
    /* no separators: bytes pass through, UTF-8 intact */
    ASSERT_TRUE(conv("ключ", BRD_EOL_LF, &out, &n));
    ASSERT_TRUE(bytes_are(out, n, "ключ"));
    free(out);
}

UTEST(CoreClip, ExternalBytesEscapeBecomesReplacement)
{
    uint8_t *out = NULL;
    uint32_t n = 0;
    /* internal esca + text + escape: both escapes are U+FFFD */
    char in[32];
    snprintf(in, sizeof in, "a%s" "b" "%s", esc80, esc80);
    ASSERT_TRUE(conv(in, BRD_EOL_LF, &out, &n));
    ASSERT_TRUE(bytes_are(out, n, "a\xEF\xBF\xBD" "b\xEF\xBF\xBD"));
    free(out);
}

UTEST(CoreClip, VscodeJsonShape)
{
    uint8_t *json = NULL;
    uint32_t n = 0;
    ASSERT_TRUE(brd_clip_vscode_json((const uint8_t *)"A\tB\r\nC\"D",
                                     (uint32_t)strlen("A\tB\r\nC\"D"),
                                     &json, &n));
    BrdJsonDom *dom = NULL;
    ASSERT_TRUE(brd_json_dom_parse((const char *)json, n, &dom));
    BrdJsonNode ver = brd_json_member(dom, 0, "version");
    BrdJsonNode from = brd_json_member(dom, 0, "isFromEmptySelection");
    BrdJsonNode blk = brd_json_member(dom, 0, "isBlock");
    BrdJsonNode rows = brd_json_member(dom, 0, "multicursorText");
    BrdJsonNode mode = brd_json_member(dom, 0, "mode");
    ASSERT_EQ(BRD_JSON_NUMBER, brd_json_type(dom, ver));
    ASSERT_TRUE(brd_json_num(dom, ver) == 1.0);
    ASSERT_EQ(BRD_JSON_BOOL, brd_json_type(dom, from));
    ASSERT_TRUE(!brd_json_bool(dom, from));
    ASSERT_EQ(BRD_JSON_BOOL, brd_json_type(dom, blk));
    ASSERT_TRUE(brd_json_bool(dom, blk));
    ASSERT_EQ(BRD_JSON_ARRAY, brd_json_type(dom, rows));
    ASSERT_EQ(2u, brd_json_array_len(dom, rows));
    uint32_t rn = 0;
    const char *r0 = brd_json_str(dom, brd_json_at(dom, rows, 0), &rn);
    ASSERT_TRUE(rn == 3 && memcmp(r0, "A\tB", 3) == 0);
    const char *r1 = brd_json_str(dom, brd_json_at(dom, rows, 1), &rn);
    ASSERT_TRUE(rn == 3 && memcmp(r1, "C\"D", 3) == 0);
    ASSERT_EQ(BRD_JSON_NULL, brd_json_type(dom, mode));
    brd_json_dom_free(dom);
    free(json);
}

UTEST(CoreClip, VscodeJsonEscapedRowContent)
{
    uint8_t *json = NULL;
    uint32_t n = 0;
    char in[32];
    snprintf(in, sizeof in, "x%s" "y", esc80);
    ASSERT_TRUE(brd_clip_vscode_json((const uint8_t *)in, (uint32_t)strlen(in),
                                     &json, &n));
    BrdJsonDom *dom = NULL;
    ASSERT_TRUE(brd_json_dom_parse((const char *)json, n, &dom));
    BrdJsonNode rows = brd_json_member(dom, 0, "multicursorText");
    uint32_t rn = 0;
    const char *r0 = brd_json_str(dom, brd_json_at(dom, rows, 0), &rn);
    ASSERT_TRUE(rn == 5 && memcmp(r0, "x\xEF\xBF\xBD" "y", 5) == 0);
    brd_json_dom_free(dom);
    free(json);
    /* an empty payload still carries one empty row */
    ASSERT_TRUE(brd_clip_vscode_json((const uint8_t *)"", 0, &json, &n));
    ASSERT_TRUE(brd_json_dom_parse((const char *)json, n, &dom));
    rows = brd_json_member(dom, 0, "multicursorText");
    ASSERT_EQ(1u, brd_json_array_len(dom, rows));
    brd_json_dom_free(dom);
    free(json);
}

UTEST(CoreClip, VscodeIsBlock)
{
    const char *yes = "{\"version\":1,\"isFromEmptySelection\":false,"
                      "\"isBlock\":true,\"multicursorText\":[\"a\"],"
                      "\"mode\":null}";
    ASSERT_TRUE(brd_clip_vscode_is_block((const uint8_t *)yes,
                                         (uint32_t)strlen(yes)));
    const char *no_ver = "{\"version\":2,\"isBlock\":true}";
    ASSERT_TRUE(!brd_clip_vscode_is_block((const uint8_t *)no_ver,
                                          (uint32_t)strlen(no_ver)));
    const char *no_blk = "{\"version\":1,\"isBlock\":false}";
    ASSERT_TRUE(!brd_clip_vscode_is_block((const uint8_t *)no_blk,
                                          (uint32_t)strlen(no_blk)));
    const char *garbage = "not json";
    ASSERT_TRUE(!brd_clip_vscode_is_block((const uint8_t *)garbage,
                                          (uint32_t)strlen(garbage)));
    ASSERT_TRUE(!brd_clip_vscode_is_block(NULL, 0));
    /* the marker is a small object: above 64 KiB it is refused */
    size_t big_len = 65537;
    uint8_t *big = (uint8_t *)malloc(big_len);
    ASSERT_TRUE(big != NULL);
    memset(big, ' ', big_len);
    memcpy(big, yes, strlen(yes));
    ASSERT_TRUE(!brd_clip_vscode_is_block(big, (uint32_t)big_len));
    free(big);
}

UTEST_MAIN()
