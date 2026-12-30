#include "utest.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/xattr.h>
#endif

#include "core/brd_file.h"
#include "core/brd_file_error.h"
#include "platform/tty/tty_file_io.h"
#include "platform/tty/tty_file_error.h"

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
    const int n = snprintf(buf, cap, "%s/%s", td->dir, name);
    if (n < 0 || (size_t)n >= cap) {
        if (cap) buf[0] = 0;
    }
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

    uint32_t err = 7;
    ASSERT_TRUE(tty_file_write_atomic(p, (const uint8_t *)"new bytes", 9,
                                      &err));
    ASSERT_EQ(0u, err);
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
    uint32_t err = 0;
    ASSERT_FALSE(tty_file_write_atomic(
        "/nonexistent-dir/keep.txt", (const uint8_t *)"x", 1, &err));
    ASSERT_EQ((uint32_t)ENOENT, err);
    /* the original is untouched */
    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(p, &bytes, &len, NULL, NULL));
    ASSERT_EQ(4u, len);
    ASSERT_EQ(0, memcmp(bytes, "keep", 4));
    free(bytes);
}

UTEST(TtyFileIo, WriteAtomicKeepsMode)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "mode.txt", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"old", 3));
    ASSERT_EQ(0, chmod(p, 0640));

    ASSERT_TRUE(tty_file_write_atomic(p, (const uint8_t *)"new", 3, NULL));
    struct stat st;
    ASSERT_EQ(0, stat(p, &st));
    ASSERT_EQ((mode_t)0640, (mode_t)(st.st_mode & 07777));
}

UTEST(TtyFileIo, WriteAtomicKeepsSymlink)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char real[300], link[300];
    td_path(&td, "real.txt", real, sizeof real);
    td_path(&td, "link.txt", link, sizeof link);
    ASSERT_TRUE(tty_file_write_direct(real, (const uint8_t *)"old", 3));
    ASSERT_EQ(0, symlink(real, link));

    ASSERT_TRUE(tty_file_write_atomic(link, (const uint8_t *)"new", 3, NULL));

    struct stat st;
    ASSERT_EQ(0, lstat(link, &st));
    ASSERT_TRUE(S_ISLNK(st.st_mode));   /* the link is still a link */
    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(real, &bytes, &len, NULL, NULL));
    ASSERT_EQ(3u, len);
    ASSERT_EQ(0, memcmp(bytes, "new", 3));
    free(bytes);
}

UTEST(TtyFileIo, WriteAtomicResolvesDanglingSymlink)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char real[300], link[300];
    td_path(&td, "new-target.txt", real, sizeof real);
    td_path(&td, "dangling.txt", link, sizeof link);
    ASSERT_EQ(0, symlink(real, link));          /* absolute, target absent */

    ASSERT_TRUE(tty_file_write_atomic(link, (const uint8_t *)"new", 3, NULL));

    struct stat st;
    ASSERT_EQ(0, lstat(link, &st));
    ASSERT_TRUE(S_ISLNK(st.st_mode));
    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(real, &bytes, &len, NULL, NULL));
    ASSERT_EQ(3u, len);
    ASSERT_EQ(0, memcmp(bytes, "new", 3));
    free(bytes);
}

UTEST(TtyFileIo, WriteAtomicRelativeDanglingSymlink)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char sub[300], link[300], real[300];
    td_path(&td, "sub", sub, sizeof sub);
    ASSERT_EQ(0, mkdir(sub, 0755));
    td_path(&td, "sub/link.txt", link, sizeof link);
    td_path(&td, "sub/target.txt", real, sizeof real);
    ASSERT_EQ(0, symlink("target.txt", link));

    ASSERT_TRUE(tty_file_write_atomic(link, (const uint8_t *)"rel", 3, NULL));

    struct stat st;
    ASSERT_EQ(0, lstat(link, &st));
    ASSERT_TRUE(S_ISLNK(st.st_mode));
    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(real, &bytes, &len, NULL, NULL));
    ASSERT_EQ(3u, len);
    ASSERT_EQ(0, memcmp(bytes, "rel", 3));
    free(bytes);
}

UTEST(TtyFileIo, WriteAtomicDanglingMissingDirKeepsLink)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char link[300];
    td_path(&td, "keep-link.txt", link, sizeof link);
    ASSERT_EQ(0, symlink("missing-dir/target.txt", link));

    uint32_t err = 0;
    ASSERT_FALSE(tty_file_write_atomic(link, (const uint8_t *)"x", 1, &err));
    ASSERT_EQ((uint32_t)ENOENT, err);
    struct stat st;
    ASSERT_EQ(0, lstat(link, &st));
    ASSERT_TRUE(S_ISLNK(st.st_mode));
}

UTEST(TtyFileIo, WriteAtomicFollowsSymlinkChain)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char first[300], second[300], real[300];
    td_path(&td, "first.txt", first, sizeof first);
    td_path(&td, "second.txt", second, sizeof second);
    td_path(&td, "final.txt", real, sizeof real);
    ASSERT_EQ(0, symlink("second.txt", first));
    ASSERT_EQ(0, symlink("final.txt", second));

    ASSERT_TRUE(tty_file_write_atomic(first, (const uint8_t *)"chain", 5,
                                      NULL));

    struct stat st;
    ASSERT_EQ(0, lstat(first, &st));
    ASSERT_TRUE(S_ISLNK(st.st_mode));
    ASSERT_EQ(0, lstat(second, &st));
    ASSERT_TRUE(S_ISLNK(st.st_mode));
    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(real, &bytes, &len, NULL, NULL));
    ASSERT_EQ(5u, len);
    ASSERT_EQ(0, memcmp(bytes, "chain", 5));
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

UTEST(TtyFileIo, MkdirCreatesMissingParents)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "missing/.config/bred4", p, sizeof p);
    ASSERT_TRUE(tty_file_make_dir(p));
    struct stat st;
    ASSERT_EQ(0, stat(p, &st));
    ASSERT_TRUE(S_ISDIR(st.st_mode));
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

UTEST(TtyFileIo, LockLifecycle)
{
    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    setenv("XDG_CONFIG_HOME", td.dir, 1);
    char dir[1024];
    ASSERT_TRUE(tty_file_config_dir(dir, sizeof dir));

    TtyFileLock lock;
    ASSERT_TRUE(tty_file_lock_acquire(dir, &lock));
    char path[1200];
    snprintf(path, sizeof path, "%s/state.lock", dir);
    ASSERT_EQ(0, access(path, F_OK));
    tty_file_lock_release(&lock);
    tty_file_lock_release(&lock);   /* idempotent */
    ASSERT_TRUE(tty_file_lock_try_acquire(dir, &lock));
    tty_file_lock_release(&lock);

    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyFileIo, LockBlocksAnotherDescriptor)
{
    const char *old = getenv("XDG_CONFIG_HOME");
    char keep[512] = { 0 };
    if (old) snprintf(keep, sizeof keep, "%s", old);
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    setenv("XDG_CONFIG_HOME", td.dir, 1);
    char dir[1024];
    ASSERT_TRUE(tty_file_config_dir(dir, sizeof dir));

    TtyFileLock held, blocked;
    ASSERT_TRUE(tty_file_lock_acquire(dir, &held));
    ASSERT_FALSE(tty_file_lock_try_acquire(dir, &blocked));
    tty_file_lock_release(&held);
    ASSERT_TRUE(tty_file_lock_try_acquire(dir, &blocked));
    tty_file_lock_release(&blocked);

    if (keep[0]) setenv("XDG_CONFIG_HOME", keep, 1);
    else unsetenv("XDG_CONFIG_HOME");
}

UTEST(TtyFileIo, LockAcquireTimeoutWhenHeld)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    TtyFileLock held = { -1 };
    ASSERT_TRUE(tty_file_lock_acquire(td.dir, &held));
    TtyFileLock other = { -1 };
    ASSERT_FALSE(tty_file_lock_acquire_timeout(td.dir, &other, 20));
    ASSERT_EQ(-1, other.fd);
    tty_file_lock_release(&held);
    ASSERT_TRUE(tty_file_lock_acquire_timeout(td.dir, &other, 20));
    tty_file_lock_release(&other);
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

UTEST(TtyFileIo, WriteAtomicDirSyncFailureReportsNotDurable)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "save.txt", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"old", 3));

    tty_file_debug_set_dir_sync_fail(EIO);
    uint32_t err = 0;
    TtyFileWriteResult r = tty_file_write_atomic_ex(
        p, (const uint8_t *)"new bytes", 9, &err);
    ASSERT_EQ(TTY_FILE_WRITE_NOT_DURABLE, r);
    ASSERT_EQ((uint32_t)EIO, err);
    ASSERT_FALSE(tty_file_write_atomic(p, (const uint8_t *)"other", 5, &err));
    tty_file_debug_set_dir_sync_fail(0);

    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(p, &bytes, &len, NULL, NULL));
    ASSERT_EQ(5u, len);
    ASSERT_EQ(0, memcmp(bytes, "other", 5));
    free(bytes);
}

UTEST(TtyFileIo, PrivateWriteDirSyncFailureFails)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "rec.tcr", p, sizeof p);

    tty_file_debug_set_dir_sync_fail(EIO);
    uint32_t err = 0;
    ASSERT_FALSE(tty_file_write_atomic_private(
        p, (const uint8_t *)"h", 1, (const uint8_t *)"body", 4, &err));
    ASSERT_EQ((uint32_t)EIO, err);
    tty_file_debug_set_dir_sync_fail(0);

    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(p, &bytes, &len, NULL, NULL));
    ASSERT_EQ(5u, len);
    ASSERT_EQ(0, memcmp(bytes, "hbody", 5));
    free(bytes);
}

UTEST(TtyFileIo, NonRegularFilesRejected)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char fifo[300];
    td_path(&td, "pipe", fifo, sizeof fifo);
    ASSERT_EQ(0, mkfifo(fifo, 0600));

    uint8_t *bytes = NULL;
    size_t len = 0;
    uint32_t err = 0;
    ASSERT_FALSE(tty_file_read_bytes(fifo, &bytes, &len, NULL, &err));
    ASSERT_EQ((uint32_t)EINVAL, err);
    err = 0;
    ASSERT_FALSE(tty_file_read_limited(fifo, 1024, &bytes, &len, NULL, &err));
    ASSERT_EQ((uint32_t)EINVAL, err);
    uint8_t buf[16];
    size_t plen = 0;
    ASSERT_FALSE(tty_file_read_prefix(fifo, sizeof buf, buf, &plen, NULL));

    err = 0;
    ASSERT_FALSE(tty_file_read_bytes(td.dir, &bytes, &len, NULL, &err));
    ASSERT_EQ((uint32_t)EISDIR, err);
}

UTEST(TtyFileIo, ShortReadIsError)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "short.txt", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"0123456789", 10));

    tty_file_debug_set_read_cap(5);
    uint8_t *bytes = NULL;
    size_t len = 0;
    uint32_t err = 0;
    ASSERT_FALSE(tty_file_read_bytes(p, &bytes, &len, NULL, &err));
    ASSERT_EQ((uint32_t)EIO, err);
    err = 0;
    ASSERT_FALSE(tty_file_read_limited(p, 100, &bytes, &len, NULL, &err));
    ASSERT_EQ((uint32_t)EIO, err);
    tty_file_debug_set_read_cap(0);
    ASSERT_TRUE(tty_file_read_bytes(p, &bytes, &len, NULL, &err));
    ASSERT_EQ(10u, len);
    free(bytes);
}

UTEST(TtyFileIo, MkstempFailureKeepsTemplateFile)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300], tmpl[340];
    td_path(&td, "doc.txt", p, sizeof p);
    snprintf(tmpl, sizeof tmpl, "%s.tmp.XXXXXX", p);
    ASSERT_TRUE(tty_file_write_direct(tmpl, (const uint8_t *)"keep", 4));

    tty_file_debug_set_mkstemp_fail(EEXIST);
    uint32_t err = 0;
    TtyFileWriteResult r = tty_file_write_atomic_ex(
        p, (const uint8_t *)"new", 3, &err);
    ASSERT_EQ(TTY_FILE_WRITE_FAILED, r);
    ASSERT_EQ((uint32_t)EEXIST, err);
    err = 0;
    ASSERT_FALSE(tty_file_write_atomic_private(
        p, (const uint8_t *)"h", 1, (const uint8_t *)"b", 1, &err));
    ASSERT_EQ((uint32_t)EEXIST, err);
    tty_file_debug_set_mkstemp_fail(0);

    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(tmpl, &st));
    ASSERT_TRUE(st.exists);
}

UTEST(TtyFileIo, MakeDirsPrivateChecks)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char nested[400];
    td_path(&td, "state/recovery", nested, sizeof nested);
    ASSERT_TRUE(tty_file_make_dirs(nested, 0700));
    struct stat st;
    ASSERT_EQ(0, lstat(nested, &st));
    ASSERT_EQ((mode_t)0700, (mode_t)(st.st_mode & 0777));

    ASSERT_EQ(0, chmod(nested, 0755));
    ASSERT_FALSE(tty_file_make_dirs(nested, 0700));
    ASSERT_EQ(0, lstat(nested, &st));
    ASSERT_EQ((mode_t)0755, (mode_t)(st.st_mode & 0777));

    ASSERT_EQ(0, chmod(nested, 0700));
    char link[430];
    snprintf(link, sizeof link, "%s-link", nested);
    ASSERT_EQ(0, symlink(nested, link));
    ASSERT_FALSE(tty_file_make_dirs(link, 0700));
    unlink(link);
}

#if defined(__linux__)
UTEST(TtyFileIo, AtomicWritePreservesXattr)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "attr.txt", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"old", 3));
    if (setxattr(p, "user.bred4save", "v1", 2, 0) != 0) return;
    ASSERT_TRUE(tty_file_write_atomic(p, (const uint8_t *)"new data", 8,
                                      NULL));
    char val[16];
    ssize_t n = getxattr(p, "user.bred4save", val, sizeof val);
    ASSERT_EQ(2, (int)n);
    ASSERT_EQ(0, memcmp(val, "v1", 2));
}
#endif

UTEST(TtyFileIo, WriteAtomicRefusesHardlink)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300], q[300];
    td_path(&td, "one.txt", p, sizeof p);
    td_path(&td, "two.txt", q, sizeof q);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"old", 3));
    ASSERT_EQ(0, link(p, q));
    uint32_t err = 0;
    TtyFileRefuseReason ref = TTY_FILE_REFUSE_NONE;
    ASSERT_EQ(TTY_FILE_WRITE_FAILED,
              tty_file_write_atomic_reason(p, (const uint8_t *)"new", 3,
                                           &err, &ref));
    ASSERT_EQ(TTY_FILE_REFUSE_HARDLINK, ref);
    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(p, &bytes, &len, NULL, NULL));
    ASSERT_EQ(3u, len);
    ASSERT_EQ(0, memcmp(bytes, "old", 3));
    free(bytes);
}

UTEST(TtyFileIo, WriteAtomicRefusesSpecialBits)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "suid.txt", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"old", 3));
    ASSERT_EQ(0, chmod(p, 04755));
    uint32_t err = 0;
    TtyFileRefuseReason ref = TTY_FILE_REFUSE_NONE;
    ASSERT_EQ(TTY_FILE_WRITE_FAILED,
              tty_file_write_atomic_reason(p, (const uint8_t *)"new", 3,
                                           &err, &ref));
    ASSERT_EQ(TTY_FILE_REFUSE_SPECIAL, ref);
    struct stat st;
    ASSERT_EQ(0, stat(p, &st));
    ASSERT_EQ((mode_t)04755, (mode_t)(st.st_mode & 07777));
    ASSERT_EQ(0, chmod(p, 0644));
}

UTEST(TtyFileIo, WriteAtomicMetadataMismatchLeavesOriginal)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "meta.txt", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"old", 3));
    uint32_t err = 0;
    TtyFileRefuseReason ref = TTY_FILE_REFUSE_NONE;
    tty_file_debug_set_meta_mismatch(true);
    ASSERT_EQ(TTY_FILE_WRITE_FAILED,
              tty_file_write_atomic_reason(p, (const uint8_t *)"new", 3,
                                           &err, &ref));
    tty_file_debug_set_meta_mismatch(false);
    ASSERT_TRUE(ref == TTY_FILE_REFUSE_XATTR || ref == TTY_FILE_REFUSE_MODE
                || ref == TTY_FILE_REFUSE_OWNER);
    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(p, &bytes, &len, NULL, NULL));
    ASSERT_EQ(3u, len);
    ASSERT_EQ(0, memcmp(bytes, "old", 3));
    free(bytes);
}

UTEST(TtyFileIo, WriteAtomicOriginalChangeBeforeRenameRefused)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "race.txt", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"old", 3));
    uint32_t err = 0;
    TtyFileRefuseReason ref = TTY_FILE_REFUSE_NONE;
    tty_file_debug_set_meta_change_before_rename(true);
    ASSERT_EQ(TTY_FILE_WRITE_FAILED,
              tty_file_write_atomic_reason(p, (const uint8_t *)"new", 3,
                                           &err, &ref));
    tty_file_debug_set_meta_change_before_rename(false);
    ASSERT_EQ(TTY_FILE_REFUSE_CHANGED, ref);
    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_bytes(p, &bytes, &len, NULL, NULL));
    ASSERT_EQ(3u, len);
    ASSERT_EQ(0, memcmp(bytes, "old", 3));
    free(bytes);
}

UTEST(TtyFileError, KindMap)
{
    ASSERT_EQ(BRD_FILE_ERR_NOT_FOUND, tty_file_error_kind(ENOENT, false));
    ASSERT_EQ(BRD_FILE_ERR_ACCESS_DENIED, tty_file_error_kind(EACCES, false));
    ASSERT_EQ(BRD_FILE_ERR_ACCESS_DENIED, tty_file_error_kind(EPERM, true));
    ASSERT_EQ(BRD_FILE_ERR_IS_DIRECTORY, tty_file_error_kind(EISDIR, false));
    ASSERT_EQ(BRD_FILE_ERR_PATH_NOT_FOUND, tty_file_error_kind(ENOTDIR, false));
    ASSERT_EQ(BRD_FILE_ERR_READ_ONLY, tty_file_error_kind(EROFS, true));
    ASSERT_EQ(BRD_FILE_ERR_DISK_FULL, tty_file_error_kind(ENOSPC, true));
    ASSERT_EQ(BRD_FILE_ERR_TOO_LARGE, tty_file_error_kind(EFBIG, false));
    ASSERT_EQ(BRD_FILE_ERR_NAME_TOO_LONG,
              tty_file_error_kind(ENAMETOOLONG, false));
    ASSERT_EQ(BRD_FILE_ERR_IN_USE, tty_file_error_kind(EBUSY, false));
    ASSERT_EQ(BRD_FILE_ERR_IN_USE, tty_file_error_kind(ETXTBSY, true));
    ASSERT_EQ(BRD_FILE_ERR_EXISTS, tty_file_error_kind(EEXIST, true));
    ASSERT_EQ(BRD_FILE_ERR_OUT_OF_MEMORY, tty_file_error_kind(ENOMEM, false));
    ASSERT_EQ(BRD_FILE_ERR_DEVICE_NOT_READY,
              tty_file_error_kind(ENODEV, false));
    ASSERT_EQ(BRD_FILE_ERR_NETWORK, tty_file_error_kind(EHOSTUNREACH, false));
    ASSERT_EQ(BRD_FILE_ERR_READ_FAILED, tty_file_error_kind(EIO, false));
    ASSERT_EQ(BRD_FILE_ERR_WRITE_FAILED, tty_file_error_kind(EIO, true));
    ASSERT_EQ(BRD_FILE_ERR_NONE, tty_file_error_kind(0, false));
    ASSERT_EQ(BRD_FILE_ERR_OTHER, tty_file_error_kind(999999, false));
}

UTEST(TtyFileError, TextParity)
{
    ASSERT_TRUE(strcmp(tty_file_error_text(BRD_FILE_ERR_NOT_FOUND),
                       "file not found") == 0);
    ASSERT_TRUE(strcmp(tty_file_error_text(BRD_FILE_ERR_PATH_NOT_FOUND),
                       "path not found") == 0);
    ASSERT_TRUE(strcmp(tty_file_error_text(BRD_FILE_ERR_ACCESS_DENIED),
                       "access is denied") == 0);
    ASSERT_TRUE(strcmp(tty_file_error_text(BRD_FILE_ERR_IN_USE),
                       "the file is in use by another program") == 0);
    ASSERT_TRUE(strcmp(tty_file_error_text(BRD_FILE_ERR_DISK_FULL),
                       "the disk is full") == 0);
    ASSERT_TRUE(strcmp(tty_file_error_text(BRD_FILE_ERR_READ_ONLY),
                       "the disk or file is write-protected") == 0);
    ASSERT_TRUE(strcmp(tty_file_error_text(BRD_FILE_ERR_READ_FAILED),
                       "the file could not be read") == 0);
    ASSERT_TRUE(strcmp(tty_file_error_text(BRD_FILE_ERR_WRITE_FAILED),
                       "the file could not be written") == 0);
    ASSERT_TRUE(strcmp(tty_file_error_text(BRD_FILE_ERR_IS_DIRECTORY),
                       "the path is a directory") == 0);
    ASSERT_TRUE(tty_file_error_text(BRD_FILE_ERR_OTHER) == NULL);
}

static void acl_entry(uint8_t *p, uint16_t tag, uint16_t perm, uint32_t id)
{
    p[0] = (uint8_t)(tag & 0xff);
    p[1] = (uint8_t)(tag >> 8);
    p[2] = (uint8_t)(perm & 0xff);
    p[3] = (uint8_t)(perm >> 8);
    p[4] = (uint8_t)(id & 0xff);
    p[5] = (uint8_t)((id >> 8) & 0xff);
    p[6] = (uint8_t)((id >> 16) & 0xff);
    p[7] = (uint8_t)((id >> 24) & 0xff);
}

UTEST(TtyFileIo, AclWriteGrantDetection)
{
#if defined(__linux__)
    uint8_t acl[4 + 5 * 8] = { 2, 0, 0, 0 };
    acl_entry(acl + 4, 0x01, 6, 0xffffffffu);   /* owner rw */
    acl_entry(acl + 12, 0x02, 2, 1234);          /* named user -w- */
    acl_entry(acl + 20, 0x04, 4, 0xffffffffu);  /* group r-- */
    acl_entry(acl + 28, 0x10, 2, 0xffffffffu);  /* mask -w- */
    acl_entry(acl + 36, 0x20, 4, 0xffffffffu);  /* other r-- */
    ASSERT_TRUE(tty_file_acl_has_write(acl, sizeof acl));
    acl_entry(acl + 12, 0x02, 0, 1234);          /* named user no perms */
    ASSERT_FALSE(tty_file_acl_has_write(acl, sizeof acl));
    acl_entry(acl + 36, 0x20, 6, 0xffffffffu);  /* other rw */
    ASSERT_TRUE(tty_file_acl_has_write(acl, sizeof acl));
    ASSERT_TRUE(tty_file_acl_has_write(acl, 5)); /* malformed fails closed */
#endif
}

UTEST(TtyFileIo, FindHelperValidatesCandidates)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char exe[300], dirp[300], noexec[300], groupw[300], otherw[300];
    char link[300], dangling[300], missing[300];
    td_path(&td, "exe", exe, sizeof exe);
    td_path(&td, "dir", dirp, sizeof dirp);
    td_path(&td, "noexec", noexec, sizeof noexec);
    td_path(&td, "groupw", groupw, sizeof groupw);
    td_path(&td, "otherw", otherw, sizeof otherw);
    td_path(&td, "link", link, sizeof link);
    td_path(&td, "dangling", dangling, sizeof dangling);
    td_path(&td, "missing", missing, sizeof missing);

    ASSERT_TRUE(tty_file_write_direct(exe, (const uint8_t *)"#!/bin/sh\n",
                                      10));
    ASSERT_TRUE(tty_file_write_direct(noexec,
                                      (const uint8_t *)"#!/bin/sh\n", 10));
    ASSERT_TRUE(tty_file_write_direct(groupw,
                                      (const uint8_t *)"#!/bin/sh\n", 10));
    ASSERT_TRUE(tty_file_write_direct(otherw,
                                      (const uint8_t *)"#!/bin/sh\n", 10));
    ASSERT_EQ(0, chmod(exe, 0755));
    ASSERT_EQ(0, chmod(noexec, 0644));
    ASSERT_EQ(0, chmod(groupw, 0775));
    ASSERT_EQ(0, chmod(otherw, 0757));
    ASSERT_EQ(0, mkdir(dirp, 0755));
    ASSERT_EQ(0, symlink(exe, link));
    ASSERT_EQ(0, symlink(missing, dangling));

    char out[512];
    uint32_t err = 0;
    const char *c_missing_valid[] = { missing, exe, NULL };
    ASSERT_TRUE(tty_file_find_helper(c_missing_valid, out, sizeof out,
                                     &err));
    ASSERT_EQ(0, strcmp(out, exe));
    ASSERT_EQ(0u, err);

    const char *c_dir[] = { dirp, exe, NULL };
    ASSERT_FALSE(tty_file_find_helper(c_dir, out, sizeof out, &err));
    const char *c_noexec[] = { noexec, exe, NULL };
    ASSERT_FALSE(tty_file_find_helper(c_noexec, out, sizeof out, &err));
    const char *c_groupw[] = { groupw, exe, NULL };
    ASSERT_FALSE(tty_file_find_helper(c_groupw, out, sizeof out, &err));
    const char *c_otherw[] = { otherw, exe, NULL };
    ASSERT_FALSE(tty_file_find_helper(c_otherw, out, sizeof out, &err));

    const char *c_link[] = { link, NULL };
    ASSERT_TRUE(tty_file_find_helper(c_link, out, sizeof out, &err));
    ASSERT_EQ(0, strcmp(out, link));
    const char *c_dangling[] = { dangling, exe, NULL };
    ASSERT_TRUE(tty_file_find_helper(c_dangling, out, sizeof out, &err));
    ASSERT_EQ(0, strcmp(out, exe));

    const char *c_rel[] = { "xclip", NULL };
    ASSERT_FALSE(tty_file_find_helper(c_rel, out, sizeof out, &err));
    ASSERT_EQ((uint32_t)EINVAL, err);
    const char *c_none[] = { missing, NULL };
    ASSERT_FALSE(tty_file_find_helper(c_none, out, sizeof out, &err));
    ASSERT_EQ((uint32_t)ENOENT, err);
}

UTEST(TtyFileIo, ExecPathTrustRequiresRootOwnedChain)
{
#if defined(__linux__)
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    char p[300];
    td_path(&td, "tool", p, sizeof p);
    ASSERT_TRUE(tty_file_write_direct(p, (const uint8_t *)"x", 1));
    ASSERT_EQ(0, chmod(p, 0755));
    char canon[4096];
    uint32_t err = 0;
    ASSERT_FALSE(tty_file_exec_path_trusted(p, canon, sizeof canon, &err));
    ASSERT_TRUE(err == (uint32_t)EPERM || err == (uint32_t)EACCES
                || err == (uint32_t)ENOENT);
    if (access("/bin/sh", X_OK) == 0)
        ASSERT_TRUE(tty_file_exec_path_trusted("/bin/sh", canon,
                                               sizeof canon, &err));
    if (geteuid() != 0)
        ASSERT_FALSE(tty_file_self_exe_trusted(canon, sizeof canon, &err));
#endif
}

UTEST_MAIN()
