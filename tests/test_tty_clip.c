#include "utest.h"
#include <stdlib.h>
#include <string.h>

#include "platform/tty/tty_clip.h"
#include "platform/tty/tty_clip_exec.h"

/*
 * OSC 52 codec and the in-session clip store behind the BrdEditEnv
 * seam. Contract checks: get false = nothing ever stored, true with
 * len 0 = an empty clip; the column marker survives in the store only.
 */

UTEST(TtyClip, Base64RoundTrip)
{
    static const size_t sizes[] = { 0, 1, 2, 3, 4, 5, 255, 256, 1000 };
    for (size_t t = 0; t < sizeof(sizes) / sizeof(sizes[0]); t++) {
        size_t n = sizes[t];
        uint8_t *src = (uint8_t *)malloc(n ? n : 1);
        ASSERT_TRUE(src != NULL);
        for (size_t i = 0; i < n; i++) src[i] = (uint8_t)(i * 37 + t);
        size_t out_len = 0;
        uint8_t *osc = tty_clip_osc52_encode(src, n, 'c', false, &out_len);
        ASSERT_TRUE(osc != NULL);
        uint8_t *dec = NULL;
        size_t dec_len = 0;
        char sel = 0;
        ASSERT_TRUE(tty_clip_osc52_decode(osc, out_len, &dec, &dec_len,
                                          &sel));
        ASSERT_EQ((int)'c', (int)sel);
        ASSERT_EQ(n, dec_len);
        if (n) ASSERT_EQ(0, memcmp(src, dec, n));
        free(dec);
        free(osc);
        free(src);
    }
}

UTEST(TtyClip, EncodeShape)
{
    size_t len = 0;
    uint8_t *p = tty_clip_osc52_encode((const uint8_t *)"abc", 3, 'c',
                                       false, &len);
    ASSERT_TRUE(p != NULL);
    const char *want = "\x1b]52;c;YWJj\x1b\\";
    ASSERT_EQ((size_t)strlen(want), len);
    ASSERT_EQ(0, memcmp(p, want, len));
    free(p);

    p = tty_clip_osc52_encode((const uint8_t *)"A", 1, 'p', false, &len);
    const char *want_p = "\x1b]52;p;QQ==\x1b\\";
    ASSERT_EQ((size_t)strlen(want_p), len);
    ASSERT_EQ(0, memcmp(p, want_p, len));
    free(p);

    p = tty_clip_osc52_encode(NULL, 0, 's', true, &len);
    const char *want_q = "\x1b]52;s;?\x1b\\";
    ASSERT_EQ((size_t)strlen(want_q), len);
    ASSERT_EQ(0, memcmp(p, want_q, len));
    free(p);

    p = tty_clip_osc52_encode(NULL, 0, 'c', false, &len);
    const char *want_e = "\x1b]52;c;\x1b\\";
    ASSERT_EQ((size_t)strlen(want_e), len);
    ASSERT_EQ(0, memcmp(p, want_e, len));
    free(p);
}

UTEST(TtyClip, DecodeShapes)
{
    uint8_t *out = NULL;
    size_t out_len = 0;
    char sel = 0;

    /* BEL terminator */
    ASSERT_TRUE(tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]52;c;QQ==\x07", 12, &out, &out_len, &sel));
    ASSERT_EQ((int)'c', (int)sel);
    ASSERT_EQ(1u, out_len);
    ASSERT_EQ('A', out[0]);
    free(out);

    /* the query response: an empty clip */
    ASSERT_TRUE(tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]52;c;?\x1b\\", 10, &out, &out_len, &sel));
    ASSERT_EQ(0u, out_len);
    free(out);

    /* garbage: bad header, bad terminator, bad base64, bad length */
    ASSERT_FALSE(tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]0;title\x1b\\", 10, &out, &out_len, &sel));
    ASSERT_FALSE(tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]52;c;QQ==xx", 14, &out, &out_len, &sel));
    ASSERT_FALSE(tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]52;c;QQ!=", 12, &out, &out_len, &sel));
    ASSERT_FALSE(tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]52;c;QQ=", 11, &out, &out_len, &sel));
    ASSERT_FALSE(tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]52;c;A", 9, &out, &out_len, &sel));
}

UTEST(TtyClip, StoreSeam)
{
    BrdTtyClipStore c;
    tty_clip_store_init(&c);

    /* nothing stored yet: get refuses (BrdEditEnv "no clip" contract) */
    uint8_t *bytes = NULL;
    uint32_t len = 0;
    bool column = true;
    ASSERT_FALSE(tty_clip_get(&c, &bytes, &len, &column));

    tty_clip_set(&c, (const uint8_t *)"hi", 2, true);
    ASSERT_TRUE(tty_clip_get(&c, &bytes, &len, &column));
    ASSERT_EQ(2u, len);
    ASSERT_TRUE(column);
    ASSERT_EQ(0, memcmp(bytes, "hi", 2));
    free(bytes);

    /* an empty copy: get succeeds with len 0 (an empty clip) */
    tty_clip_set(&c, NULL, 0, false);
    bytes = NULL;
    len = 1234;
    column = true;
    ASSERT_TRUE(tty_clip_get(&c, &bytes, &len, &column));
    ASSERT_EQ(0u, len);
    ASSERT_FALSE(column);
    free(bytes);

    tty_clip_store_close(&c);
}

UTEST(TtyClip, LargePayloadRoundTrip)
{
    size_t n = 100000;
    uint8_t *src = (uint8_t *)malloc(n);
    ASSERT_TRUE(src != NULL);
    for (size_t i = 0; i < n; i++) src[i] = (uint8_t)(i * 31 + 7);
    size_t osc_len = 0;
    uint8_t *osc = tty_clip_osc52_encode(src, n, 'c', false, &osc_len);
    ASSERT_TRUE(osc != NULL);
    uint8_t *dec = NULL;
    size_t dec_len = 0;
    char sel = 0;
    ASSERT_TRUE(tty_clip_osc52_decode(osc, osc_len, &dec, &dec_len, &sel));
    ASSERT_EQ(n, dec_len);
    ASSERT_EQ(0, memcmp(src, dec, n));
    free(dec);
    free(osc);
    free(src);
}


static int stub_writes;
static bool stub_read(uint8_t **out, size_t *out_len)
{
    const char *payload = "stub";
    *out_len = strlen(payload);
    *out = (uint8_t *)malloc(*out_len);
    memcpy(*out, payload, *out_len);
    return true;
}

static bool stub_write(const uint8_t *bytes, size_t len)
{
    (void)bytes;
    (void)len;
    stub_writes++;
    return true;
}

UTEST(TtyClipExec, BackendSeam)
{
    uint8_t *bytes = NULL;
    size_t len = 0;
    tty_clip_exec_set_backend(stub_read, stub_write);
    ASSERT_TRUE(tty_clip_exec_read(&bytes, &len));
    ASSERT_EQ((size_t)4, len);
    ASSERT_EQ(0, memcmp(bytes, "stub", 4));
    free(bytes);

    stub_writes = 0;
    ASSERT_TRUE(tty_clip_exec_write((const uint8_t *)"x", 1));
    ASSERT_EQ(1, stub_writes);

    /* restore the prod (popen) backend; a smoke read either works or
     * fails cleanly — the tests never assert real clipboard content */
    tty_clip_exec_set_backend(NULL, NULL);
    bytes = NULL;
    (void)tty_clip_exec_read(&bytes, &len);
    free(bytes);
}

UTEST_MAIN()
