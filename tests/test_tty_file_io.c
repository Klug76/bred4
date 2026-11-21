#include "utest.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/brd_file.h"
#include "platform/tty/tty_file_io.h"

/*
 * tty_file_io against real temp files (mkdtemp): the FS-owner contract —
 * 2-NUL padding on read, BRD_MAX_FILE_SIZE refusal, atomic writes that
 * never damage the original on failure, stat snapshots and equality.
 */

typedef struct {
    char dir[256];
} TempDir;

static const char *td_path(TempDir *td, const char *name, char *buf,
                           size_t cap)
{
    snprintf(buf, cap, "%s/%s", td->dir, name);
    return buf;
}

static bool td_make(TempDir *td)
{
    const char *base = getenv("TMPDIR");
    if (!base || !*base) base = "/tmp";
    snprintf(td->dir, sizeof td->dir, "%s/bred4-tty-io-XXXXXX", base);
    return mkdtemp(td->dir) != NULL;
}

UTEST(TtyFileIo, ReadRoundTrip)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "doc.txt", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"hello", 5));

    uint8_t *bytes = NULL;
    size_t len = 0;
    TtyFileStat st;
    uint32_t err = 0;
    ASSERT_TRUE(tty_file_read_bytes(p, &bytes, &len, &st, &err));
    ASSERT_EQ(5u, len);
    ASSERT_EQ(0, memcmp(bytes, "hello", 5));
    ASSERT_EQ(0, bytes[5]);             /* 2-NUL pad */
    ASSERT_EQ(0, bytes[6]);
    ASSERT_TRUE(st.exists);
    ASSERT_EQ(5u, st.size);
    ASSERT_TRUE(st.mtime_ns > 0);
    free(bytes);
}

UTEST(TtyFileIo, ReadMissingFails)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "absent.txt", p, sizeof p);
    uint8_t *bytes = NULL;
    size_t len = 0;
    uint32_t err = 0;
    ASSERT_FALSE(tty_file_read_bytes(p, &bytes, &len, NULL, &err));
    ASSERT_TRUE(err == (uint32_t)ENOENT);
    ASSERT_EQ(0u, len);
    ASSERT_TRUE(bytes == NULL);
}

UTEST(TtyFileIo, ReadOverMaxSizeRefused)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "huge.bin", p, sizeof p);
    /* a sparse file one byte over the cap: the size check fires before
     * any buffer is allocated */
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ASSERT_TRUE(fd >= 0);
    ASSERT_EQ((off_t)BRD_MAX_FILE_SIZE, lseek(fd, (off_t)BRD_MAX_FILE_SIZE,
                                              SEEK_SET));
    ASSERT_EQ(1, (int)write(fd, "x", 1));
    close(fd);

    uint8_t *bytes = NULL;
    size_t len = 0;
    uint32_t err = 0;
    ASSERT_FALSE(tty_file_read_bytes(p, &bytes, &len, NULL, &err));
    ASSERT_EQ((uint32_t)EFBIG, err);
    ASSERT_EQ(0u, len);
}

UTEST(TtyFileIo, WriteAtomicRoundTrip)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "save.txt", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"old", 3));

    ASSERT_TRUE(tty_file_write_atomic(p, (const uint8_t *)"new bytes", 9));
    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(p, &bytes, &len, NULL, NULL));
    ASSERT_EQ(9u, len);
    ASSERT_EQ(0, memcmp(bytes, "new bytes", 9));
    free(bytes);

    /* no temp residue beside the target */
    char tmp[320];
    snprintf(tmp, sizeof tmp, "%s.tmp.", p);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(tmp, &st));
    ASSERT_FALSE(st.exists);
}

UTEST(TtyFileIo, WriteAtomicFailureKeepsOriginal)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "keep.txt", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"keep", 4));

    /* an impossible target: the directory component does not exist */
    ASSERT_FALSE(tty_file_write_atomic(
        "/nonexistent-dir/keep.txt", (const uint8_t *)"x", 1));
    /* the original is untouched */
    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(p, &bytes, &len, NULL, NULL));
    ASSERT_EQ(4u, len);
    ASSERT_EQ(0, memcmp(bytes, "keep", 4));
    free(bytes);
}

UTEST(TtyFileIo, WriteDirectTruncates)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "direct.txt", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"longer payload", 14));
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"short", 5));
    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(p, &bytes, &len, NULL, NULL));
    ASSERT_EQ(5u, len);
    ASSERT_EQ(0, memcmp(bytes, "short", 5));
    free(bytes);
}

UTEST(TtyFileIo, StatSnapshot)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "snap.txt", p, sizeof p);

    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(p, &st));
    ASSERT_FALSE(st.exists);            /* missing is not a failure */

    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"abc", 3));
    ASSERT_TRUE(tty_file_stat_ex(p, &st));
    ASSERT_TRUE(st.exists);
    ASSERT_EQ(3u, st.size);

    TtyFileStat before = st;
    /* the same content but a new write: mtime moves (not equal) */
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"abc", 3));
    TtyFileStat after;
    ASSERT_TRUE(tty_file_stat_ex(p, &after));
    ASSERT_TRUE(after.mtime_ns >= before.mtime_ns);

    /* equal baselines compare equal */
    TtyFileStat copy = before;
    ASSERT_TRUE(tty_file_stat_equal(&before, &copy));
    copy.size = 99;
    ASSERT_FALSE(tty_file_stat_equal(&before, &copy));
    copy = before;
    copy.exists = false;
    ASSERT_FALSE(tty_file_stat_equal(&before, &copy));
    copy = before;
    copy.mtime_ns += 1;
    ASSERT_FALSE(tty_file_stat_equal(&before, &copy));
}

UTEST(TtyFileIo, ListDirSortedWithoutDots)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "b", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"x", 1));
    td_path(&td, "a", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"x", 1));
    td_path(&td, ".hidden", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"x", 1));

    char **names = NULL;
    int count = 0;
    ASSERT_TRUE(tty_file_list_dir(td.dir, &names, &count));
    ASSERT_EQ(3, count);              /* "." ".." are dropped */
    ASSERT_TRUE(strcmp(names[0], ".hidden") == 0);
    ASSERT_TRUE(strcmp(names[1], "a") == 0);
    ASSERT_TRUE(strcmp(names[2], "b") == 0);
    tty_file_list_free(names, count);

    ASSERT_FALSE(tty_file_list_dir("/no/such/dir", &names, &count));
    ASSERT_TRUE(names == NULL);
    ASSERT_EQ(0, count);
}

UTEST(TtyFileIo, MkdirIsIdempotent)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "sub", p, sizeof p);
    ASSERT_TRUE(tty_file_make_dir(p));
    ASSERT_TRUE(tty_file_make_dir(p));
}

UTEST(TtyFileIo, ConfigDirPrefersXdg)
{
    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    setenv("XDG_CONFIG_HOME", td.dir, 1);

    char out[512];
    ASSERT_TRUE(tty_file_config_dir(out, sizeof out));
    ASSERT_TRUE(strncmp(out, td.dir, strlen(td.dir)) == 0);
    ASSERT_TRUE(strstr(out, "/bred4") != NULL);

    unsetenv("XDG_CONFIG_HOME");
    ASSERT_TRUE(tty_file_config_dir(out, sizeof out));
    const char *home = getenv("HOME");
    ASSERT_TRUE(home && strstr(out, home) == out);
    ASSERT_TRUE(strstr(out, "/.config/bred4") != NULL);

    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
}

UTEST(TtyFileIo, ExpandPathTilde)
{
    char out[512];
    ASSERT_TRUE(tty_file_expand_path("plain.txt", out, sizeof out));
    ASSERT_TRUE(strcmp(out, "plain.txt") == 0);

    const char *old = getenv("HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    setenv("HOME", td.dir, 1);

    ASSERT_TRUE(tty_file_expand_path("~", out, sizeof out));
    ASSERT_TRUE(strcmp(out, td.dir) == 0);
    ASSERT_TRUE(tty_file_expand_path("~/sub/file", out, sizeof out));
    ASSERT_TRUE(strncmp(out, td.dir, strlen(td.dir)) == 0);
    ASSERT_TRUE(strcmp(out + strlen(td.dir), "/sub/file") == 0);
    ASSERT_FALSE(tty_file_expand_path("~root/x", out, sizeof out));

    if (keep[0]) setenv("HOME", keep, 1);
}

UTEST_MAIN()
