#include "utest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "platform/tty/tty_clip.h"
#include "platform/tty/tty_clip_exec.h"
#include "platform/tty/tty_exec.h"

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
        TtyClipOscStatus st = tty_clip_osc52_decode(osc, out_len, &dec,
                                                    &dec_len, &sel);
        ASSERT_EQ(n ? TTY_CLIP_OSC_OK : TTY_CLIP_OSC_EMPTY, st);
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
    ASSERT_EQ(TTY_CLIP_OSC_OK, tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]52;c;QQ==\x07", 12, &out, &out_len, &sel));
    ASSERT_EQ((int)'c', (int)sel);
    ASSERT_EQ(1u, out_len);
    ASSERT_EQ('A', out[0]);
    free(out);

    /* query refusal: '?' is not an empty clip */
    ASSERT_EQ(TTY_CLIP_OSC_REFUSED, tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]52;c;?\x1b\\", 10, &out, &out_len, &sel));
    ASSERT_EQ(TTY_CLIP_OSC_REFUSED, tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]52;c;?\x07", 9, &out, &out_len, &sel));
    ASSERT_EQ(TTY_CLIP_OSC_EMPTY, tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]52;c;\x07", 8, &out, &out_len, &sel));
    ASSERT_EQ(TTY_CLIP_OSC_EMPTY, tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]52;c;\x1b\\", 9, &out, &out_len, &sel));

    /* garbage: bad header, bad terminator, bad base64, bad length */
    ASSERT_EQ(TTY_CLIP_OSC_INVALID, tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]0;title\x1b\\", 10, &out, &out_len, &sel));
    ASSERT_EQ(TTY_CLIP_OSC_INVALID, tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]52;c;QQ==xx", 14, &out, &out_len, &sel));
    ASSERT_EQ(TTY_CLIP_OSC_INVALID, tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]52;c;QQ!=", 12, &out, &out_len, &sel));
    ASSERT_EQ(TTY_CLIP_OSC_INVALID, tty_clip_osc52_decode(
        (const uint8_t *)"\x1b]52;c;QQ=", 11, &out, &out_len, &sel));
    ASSERT_EQ(TTY_CLIP_OSC_INVALID, tty_clip_osc52_decode(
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
    ASSERT_EQ(TTY_CLIP_OSC_OK,
              tty_clip_osc52_decode(osc, osc_len, &dec, &dec_len, &sel));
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

    /* restore the prod backend; the seam must not leak the stub */
    tty_clip_exec_set_backend(NULL, NULL);
}

/* The tool probe used the full 30 s exec timeout per tool, so a hung tool
 * froze the main loop for up to ~90 s. It now runs on a short deadline and
 * a timeout is not cached as "no tool": the session keeps retrying. */
static const char *const k_probe_tools[] = { "pbpaste", "xclip", "xsel" };

struct TtyClipProbe {
    char dir[256];
};

UTEST_F_SETUP(TtyClipProbe)
{
    snprintf(utest_fixture->dir, sizeof utest_fixture->dir,
             "/tmp/tty_clip_probeXXXXXX");
    ASSERT_TRUE(mkdtemp(utest_fixture->dir) != NULL);
}

UTEST_F_TEARDOWN(TtyClipProbe)
{
    (void)utest_result;
    for (size_t i = 0; i < sizeof k_probe_tools / sizeof k_probe_tools[0];
         i++) {
        char p[512];
        snprintf(p, sizeof p, "%s/%s", utest_fixture->dir,
                 k_probe_tools[i]);
        unlink(p);
    }
    rmdir(utest_fixture->dir);
    tty_clip_exec_set_backend(NULL, NULL);
    tty_clip_exec_debug_set_helper_dir(NULL);
    tty_clip_exec_debug_set_max_bytes(0);
    tty_clip_exec_debug_reset_probe();
}

UTEST_F(TtyClipProbe, ProbeHangingToolsIsBounded)
{
    for (size_t i = 0; i < sizeof k_probe_tools / sizeof k_probe_tools[0];
         i++) {
        char p[512];
        snprintf(p, sizeof p, "%s/%s", utest_fixture->dir,
                 k_probe_tools[i]);
        FILE *f = fopen(p, "wb");
        ASSERT_TRUE(f != NULL);
        fputs("#!/bin/sh\n/bin/sleep 3\n", f);
        fclose(f);
        ASSERT_EQ(0, chmod(p, 0755));
    }
    tty_clip_exec_set_backend(NULL, NULL);
    tty_clip_exec_debug_set_helper_dir(utest_fixture->dir);
    tty_clip_exec_debug_reset_probe();

    int64_t start = tty_exec_now_ms();
    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_FALSE(tty_clip_exec_read(&bytes, &len));
    ASSERT_TRUE(tty_exec_now_ms() - start < 4000);
    free(bytes);
}

UTEST_F(TtyClipProbe, ExecReadCapped)
{
    char p[512];
    snprintf(p, sizeof p, "%s/pbpaste", utest_fixture->dir);
    FILE *f = fopen(p, "wb");
    ASSERT_TRUE(f != NULL);
    fputs("#!/bin/sh\nhead -c 200 /dev/zero\n", f);
    fclose(f);
    ASSERT_EQ(0, chmod(p, 0755));
    tty_clip_exec_set_backend(NULL, NULL);
    tty_clip_exec_debug_set_helper_dir(utest_fixture->dir);
    tty_clip_exec_debug_set_max_bytes(64);
    tty_clip_exec_debug_reset_probe();

    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_FALSE(tty_clip_exec_read(&bytes, &len));
    ASSERT_TRUE(bytes == NULL);
    ASSERT_EQ(0u, len);
    tty_clip_exec_debug_set_max_bytes(0);
}

UTEST(TtyClip, Osc52PublishLimit)
{
    ASSERT_TRUE(tty_clip_osc52_publish_ok(TTY_CLIP_OSC52_MAX_BYTES));
    ASSERT_FALSE(tty_clip_osc52_publish_ok(TTY_CLIP_OSC52_MAX_BYTES + 1));
    tty_clip_debug_set_osc52_max(8);
    ASSERT_TRUE(tty_clip_osc52_publish_ok(8));
    ASSERT_FALSE(tty_clip_osc52_publish_ok(9));
    tty_clip_debug_set_osc52_max(0);
}

UTEST(TtyClip, ClipMaxRejectsOversize)
{
    uint8_t byte = 0;
    size_t over = (size_t)TTY_CLIP_MAX_BYTES + 1;
    stub_writes = 0;
    tty_clip_exec_set_backend(stub_read, stub_write);
    ASSERT_FALSE(tty_clip_exec_write(&byte, over));
    ASSERT_FALSE(tty_clip_exec_write_info(&byte, over, NULL, 0));
    ASSERT_FALSE(tty_clip_exec_tmux_write(&byte, over, NULL));
    ASSERT_EQ(0, stub_writes);
    tty_clip_exec_debug_set_max_bytes(64);
    ASSERT_TRUE(tty_clip_exec_write(&byte, 64));
    ASSERT_EQ(1, stub_writes);
    ASSERT_FALSE(tty_clip_exec_write(&byte, 65));
    ASSERT_EQ(1, stub_writes);
    tty_clip_exec_debug_set_max_bytes(0);
    tty_clip_exec_set_backend(NULL, NULL);
}

typedef struct {
    const char *key;
    bool had;
    char value[512];
} EnvKeep;

static void env_keep_save(EnvKeep *k, const char *key)
{
    k->key = key;
    const char *v = getenv(key);
    k->had = v != NULL;
    snprintf(k->value, sizeof k->value, "%s", v ? v : "");
}

static void env_keep_restore(const EnvKeep *k)
{
    if (k->had) setenv(k->key, k->value, 1);
    else unsetenv(k->key);
}

static bool env_items_has(const TtyExecEnv *env, const char *want)
{
    for (int i = 0; i < env->count; i++) {
        if (strcmp(env->items[i], want) == 0) return true;
    }
    return false;
}

UTEST(TtyClip, EnvWhitelistFiltersEnvironment)
{
    static const char *const keys[] = {
        "PATH", "HOME", "LANG", "LC_TEST_WH", "TMUX", "TMUX_TMPDIR",
        "TMUX_PANE", "BASH_ENV", "CUPS_SERVER"
    };
    EnvKeep keep[sizeof keys / sizeof keys[0]];
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        env_keep_save(&keep[i], keys[i]);
    setenv("PATH", "/evil/bin", 1);
    setenv("HOME", "/home/bred4-test", 1);
    setenv("LANG", "C.UTF-8", 1);
    setenv("LC_TEST_WH", "ru_RU.UTF-8", 1);
    setenv("TMUX", "/tmp/tmux-1,1,0", 1);
    setenv("TMUX_TMPDIR", "/tmp/tmux-tmp", 1);
    setenv("TMUX_PANE", "%7", 1);
    setenv("BASH_ENV", "/evil.sh", 1);
    setenv("CUPS_SERVER", "print.local", 1);

    TtyExecEnv env;
    ASSERT_TRUE(tty_exec_env_build(&env));
#if defined(__APPLE__)
    ASSERT_TRUE(env_items_has(&env, "PATH=/opt/homebrew/bin:/usr/local/bin:"
                                    "/usr/bin:/bin:/usr/sbin:/sbin"));
#else
    ASSERT_TRUE(env_items_has(&env, "PATH=/usr/local/bin:/usr/bin:/bin"));
#endif
    ASSERT_FALSE(env_items_has(&env, "PATH=/evil/bin"));
    ASSERT_TRUE(env_items_has(&env, "HOME=/home/bred4-test"));
    ASSERT_TRUE(env_items_has(&env, "LANG=C.UTF-8"));
    ASSERT_TRUE(env_items_has(&env, "LC_TEST_WH=ru_RU.UTF-8"));
    ASSERT_TRUE(env_items_has(&env, "TMUX=/tmp/tmux-1,1,0"));
    ASSERT_TRUE(env_items_has(&env, "TMUX_TMPDIR=/tmp/tmux-tmp"));
    ASSERT_TRUE(env_items_has(&env, "TMUX_PANE=%7"));
    ASSERT_TRUE(env_items_has(&env, "CUPS_SERVER=print.local"));
    ASSERT_FALSE(env_items_has(&env, "BASH_ENV=/evil.sh"));
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        env_keep_restore(&keep[i]);
}

UTEST_MAIN()
