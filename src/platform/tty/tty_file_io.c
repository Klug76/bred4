#include "tty_file_io.h"

#include "core/brd_file.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static uint64_t stat_mtime_ns(const struct stat *st)
{
#if defined(__APPLE__)
    return (uint64_t)st->st_mtimespec.tv_sec * 1000000000u
         + (uint64_t)st->st_mtimespec.tv_nsec;
#else
    return (uint64_t)st->st_mtim.tv_sec * 1000000000u
         + (uint64_t)st->st_mtim.tv_nsec;
#endif
}

bool tty_file_read_bytes(const char *path, uint8_t **out, size_t *out_len,
                         TtyFileStat *out_stat, uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    if (out_stat) *out_stat = (TtyFileStat){ 0 };
    *out = NULL;
    *out_len = 0;

    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    struct stat st;
    if (fstat(fd, &st) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        close(fd);
        return false;
    }
    if (out_stat) {
        out_stat->exists   = true;
        out_stat->size     = (uint64_t)st.st_size;
        out_stat->mtime_ns = stat_mtime_ns(&st);
    }
    if ((uint64_t)st.st_size > BRD_MAX_FILE_SIZE) {
        if (out_errno) *out_errno = (uint32_t)EFBIG;
        close(fd);
        return false;
    }

    size_t len = (size_t)st.st_size;
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) {
        if (out_errno) *out_errno = (uint32_t)ENOMEM;
        close(fd);
        return false;
    }
    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fd, buf + got, len - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (out_errno) *out_errno = (uint32_t)errno;
            free(buf);
            close(fd);
            return false;
        }
        if (n == 0) {              /* the file shrank under the read */
            len = got;
            break;
        }
        got += (size_t)n;
    }
    close(fd);
    buf[got] = 0;
    buf[got + 1] = 0;
    *out = buf;
    *out_len = got;
    return true;
}

static void fsync_parent_dir(const char *path)
{
    char *copy = strdup(path);
    if (!copy) return;
    char *slash = strrchr(copy, '/');
    const char *dir = ".";
    if (slash) {
        if (slash == copy) slash[1] = 0;
        else *slash = 0;
        dir = copy;
    }
    int fd = open(dir, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        (void)fsync(fd);
        close(fd);
    }
    free(copy);
}

/* Follow symlinks to the path an atomic replace must rename onto. The
 * final target may not exist yet: a dangling link is resolved rather than
 * replaced. Cycles and permission failures refuse the write. */
static char *resolve_write_target(const char *path)
{
    enum { MAX_LINKS = 40 };
    char *cur = strdup(path);
    if (!cur) return NULL;

    for (int depth = 0; depth < MAX_LINKS; depth++) {
        struct stat st;
        if (lstat(cur, &st) == 0) {
            if (!S_ISLNK(st.st_mode)) return cur;
        } else if (errno == ENOENT) {
            return cur;             /* a new file or a dangling target */
        } else {
            int e = errno;
            free(cur);
            errno = e;
            return NULL;
        }

        size_t cap = (size_t)st.st_size + 1;
        if (cap < 256) cap = 256;
        char *link = NULL;
        for (;;) {
            char *buf = (char *)malloc(cap);
            if (!buf) {
                free(cur);
                errno = ENOMEM;
                return NULL;
            }
            ssize_t n = readlink(cur, buf, cap);
            if (n < 0) {
                int e = errno;
                free(buf);
                free(cur);
                errno = e;
                return NULL;
            }
            if ((size_t)n < cap) {
                buf[n] = 0;
                link = buf;
                break;
            }
            free(buf);
            if (cap > (size_t)1 << 20) {
                free(cur);
                errno = ENAMETOOLONG;
                return NULL;
            }
            cap *= 2;
        }

        char *next;
        if (link[0] == '/') {
            next = link;
        } else {
            const char *slash = strrchr(cur, '/');
            size_t dlen = slash ? (size_t)(slash - cur) : 0;
            size_t need = dlen + (slash ? 1 : 0) + strlen(link) + 1;
            next = (char *)malloc(need);
            if (!next) {
                free(link);
                free(cur);
                errno = ENOMEM;
                return NULL;
            }
            if (slash) snprintf(next, need, "%.*s/%s", (int)dlen, cur, link);
            else       snprintf(next, need, "%s", link);
            free(link);
        }
        free(cur);
        cur = next;
    }
    free(cur);
    errno = ELOOP;
    return NULL;
}

bool tty_file_write_atomic(const char *path, const uint8_t *bytes,
                           size_t len, uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;

    struct stat st;
    mode_t mode;
    if (stat(path, &st) == 0) {
        mode = st.st_mode & 0777;   /* no setuid/setgid on rewritten data */
    } else if (errno != ENOENT) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    } else {
        mode_t um = umask(0);
        umask(um);
        mode = 0666 & ~um;
    }

    /* a symlink keeps pointing at its target: write (and rename) there */
    char *target = resolve_write_target(path);
    if (!target) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    size_t plen = strlen(target);
    char *tmp = (char *)malloc(plen + 16);
    if (!tmp) {
        free(target);
        if (out_errno) *out_errno = (uint32_t)ENOMEM;
        return false;
    }
    snprintf(tmp, plen + 16, "%s.tmp.XXXXXX", target);

    int err = 0;
    int fd = mkstemp(tmp);
    if (fd < 0) {
        err = errno;
    } else {
        if (fchmod(fd, mode) != 0) err = errno;
        size_t put = 0;
        while (!err && put < len) {
            ssize_t n = write(fd, bytes + put, len - put);
            if (n < 0) {
                if (errno == EINTR) continue;
                err = errno;
                break;
            }
            put += (size_t)n;
        }
        if (!err && fsync(fd) != 0) err = errno;
        if (close(fd) != 0 && !err) err = errno;
        if (!err && rename(tmp, target) != 0) err = errno;
    }
    if (err) unlink(tmp);
    else fsync_parent_dir(target);
    free(tmp);
    free(target);
    if (out_errno) *out_errno = (uint32_t)err;
    return err == 0;
}

bool tty_file_write_atomic_private(const char *path, const uint8_t *hdr,
                                   size_t hdr_len, const uint8_t *body,
                                   size_t body_len, uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    size_t plen = strlen(path);
    char *tmp = (char *)malloc(plen + 16);
    if (!tmp) {
        if (out_errno) *out_errno = (uint32_t)ENOMEM;
        return false;
    }
    snprintf(tmp, plen + 16, "%s.tmp.XXXXXX", path);

    int err = 0;
    int fd = mkstemp(tmp);
    if (fd < 0) {
        err = errno;
    } else {
        if (fchmod(fd, 0600) != 0) err = errno;
        size_t put = 0;
        while (!err && put < hdr_len) {
            ssize_t n = write(fd, hdr + put, hdr_len - put);
            if (n < 0) {
                if (errno == EINTR) continue;
                err = errno;
                break;
            }
            put += (size_t)n;
        }
        put = 0;
        while (!err && put < body_len) {
            ssize_t n = write(fd, body + put, body_len - put);
            if (n < 0) {
                if (errno == EINTR) continue;
                err = errno;
                break;
            }
            put += (size_t)n;
        }
        if (!err && fsync(fd) != 0) err = errno;
        if (close(fd) != 0 && !err) err = errno;
        /* rename replaces a symlink at the target instead of following
         * it: the recovery store must never write through a planted link */
        if (!err && rename(tmp, path) != 0) err = errno;
    }
    if (err) unlink(tmp);
    else fsync_parent_dir(path);
    free(tmp);
    if (out_errno) *out_errno = (uint32_t)err;
    return err == 0;
}

static bool read_open_regular(const char *path, int *out_fd,
                              struct stat *out_st, uint32_t *out_errno)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    struct stat st;
    if (fstat(fd, &st) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        close(fd);
        return false;
    }
    if (!S_ISREG(st.st_mode)) {
        if (out_errno) *out_errno = (uint32_t)EINVAL;
        close(fd);
        return false;
    }
    *out_fd = fd;
    if (out_st) *out_st = st;
    return true;
}

bool tty_file_read_limited(const char *path, size_t max, uint8_t **out,
                           size_t *out_len, TtyFileStat *out_stat,
                           uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    if (out_stat) *out_stat = (TtyFileStat){ 0 };
    *out = NULL;
    *out_len = 0;

    int fd = -1;
    struct stat st;
    if (!read_open_regular(path, &fd, &st, out_errno)) return false;
    if (out_stat) {
        out_stat->exists   = true;
        out_stat->size     = (uint64_t)st.st_size;
        out_stat->mtime_ns = stat_mtime_ns(&st);
    }
    if ((uint64_t)st.st_size > (uint64_t)max) {
        if (out_errno) *out_errno = (uint32_t)EFBIG;
        close(fd);
        return false;
    }

    size_t len = (size_t)st.st_size;
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) {
        if (out_errno) *out_errno = (uint32_t)ENOMEM;
        close(fd);
        return false;
    }
    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fd, buf + got, len - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (out_errno) *out_errno = (uint32_t)errno;
            free(buf);
            close(fd);
            return false;
        }
        if (n == 0) {
            len = got;
            break;
        }
        got += (size_t)n;
    }
    close(fd);
    buf[got] = 0;
    buf[got + 1] = 0;
    *out = buf;
    *out_len = got;
    return true;
}

bool tty_file_read_prefix(const char *path, size_t cap, uint8_t *out,
                          size_t *out_len, TtyFileStat *out_stat)
{
    if (out_stat) *out_stat = (TtyFileStat){ 0 };
    *out_len = 0;
    int fd = -1;
    struct stat st;
    if (!read_open_regular(path, &fd, &st, NULL)) return false;
    if (out_stat) {
        out_stat->exists   = true;
        out_stat->size     = (uint64_t)st.st_size;
        out_stat->mtime_ns = stat_mtime_ns(&st);
    }
    size_t want = (uint64_t)st.st_size < (uint64_t)cap ? (size_t)st.st_size
                                                       : cap;
    size_t got = 0;
    while (got < want) {
        ssize_t n = read(fd, out + got, want - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return false;
        }
        if (n == 0) break;
        got += (size_t)n;
    }
    close(fd);
    *out_len = got;
    return true;
}

bool tty_file_remove(const char *path)
{
    if (unlink(path) == 0) return true;
    return errno == ENOENT;
}

bool tty_file_move(const char *from, const char *to)
{
    return rename(from, to) == 0;
}

bool tty_file_write_direct(const char *path, const uint8_t *bytes,
                           size_t len)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    size_t put = 0;
    bool ok = true;
    while (ok && put < len) {
        ssize_t n = write(fd, bytes + put, len - put);
        if (n < 0) {
            if (errno == EINTR) continue;
            ok = false;
            break;
        }
        put += (size_t)n;
    }
    close(fd);
    return ok;
}

bool tty_file_temp_write(const uint8_t *bytes, size_t len, char *path,
                         size_t cap, uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    path[0] = 0;
    const char *dir = getenv("TMPDIR");
    if (!dir || !*dir) dir = "/tmp";
    int n = snprintf(path, cap, "%s/bred4-print-XXXXXX", dir);
    if (n < 0 || (size_t)n >= cap) {
        if (out_errno) *out_errno = (uint32_t)ENAMETOOLONG;
        path[0] = 0;
        return false;
    }
    int fd = mkstemp(path);
    if (fd < 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        path[0] = 0;
        return false;
    }
    bool ok = true;
    size_t put = 0;
    while (ok && put < len) {
        ssize_t w = write(fd, bytes + put, len - put);
        if (w < 0) {
            if (errno == EINTR) continue;
            ok = false;
            break;
        }
        put += (size_t)w;
    }
    if (close(fd) != 0) ok = false;
    if (!ok) {
        if (out_errno) *out_errno = (uint32_t)errno;
        unlink(path);
        path[0] = 0;
    }
    return ok;
}

void tty_file_temp_cleanup(const char *path)
{
    if (path && *path) unlink(path);
}

bool tty_file_stat_ex(const char *path, TtyFileStat *out)
{
    memset(out, 0, sizeof *out);
    struct stat st;
    if (stat(path, &st) != 0) {
        if (errno == ENOENT || errno == ENOTDIR) return true;
        return false;   /* exists but not queryable */
    }
    out->exists   = true;
    out->size     = (uint64_t)st.st_size;
    out->mtime_ns = stat_mtime_ns(&st);
    return true;
}

bool tty_file_stat_equal(const TtyFileStat *a, const TtyFileStat *b)
{
    return a->exists == b->exists && a->size == b->size
        && a->mtime_ns == b->mtime_ns;
}

bool tty_file_canonical(const char *path, char *out, size_t cap)
{
    if (!path || !path[0] || cap == 0) return false;
    char *abs = realpath(path, NULL);
    if (!abs) return false;
    size_t n = strlen(abs);
    bool ok = n < cap;
    if (ok) memcpy(out, abs, n + 1);
    free(abs);
    return ok;
}

bool tty_file_names_fold_case(void)
{
#if defined(__APPLE__)
    return true;
#else
    return false;
#endif
}

bool tty_file_is_dir(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int list_cmp(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

bool tty_file_list_dir(const char *path, char ***out_names, int *out_count)
{
    *out_names = NULL;
    *out_count = 0;
    DIR *d = opendir(path);
    if (!d) return false;
    char **names = NULL;
    int count = 0, cap = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        const char *nm = e->d_name;
        if (nm[0] == '.' && (!nm[1] || (nm[1] == '.' && !nm[2]))) continue;
        if (count == cap) {
            int ncap = cap ? cap * 2 : 32;
            char **grown = (char **)realloc(names, (size_t)ncap * sizeof *grown);
            if (!grown) break;
            names = grown;
            cap = ncap;
        }
        char *copy = (char *)malloc(strlen(nm) + 1);
        if (!copy) break;
        strcpy(copy, nm);
        names[count++] = copy;
    }
    closedir(d);
    if (count) qsort(names, (size_t)count, sizeof *names, list_cmp);
    *out_names = names;
    *out_count = count;
    return true;
}

void tty_file_list_free(char **names, int count)
{
    for (int i = 0; i < count; i++) free(names[i]);
    free(names);
}

bool tty_file_config_dir(char *out, uint32_t cap)
{
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    int n;
    if (xdg && xdg[0])
        n = snprintf(out, cap, "%s/bred4", xdg);
    else if (home && home[0])
        n = snprintf(out, cap, "%s/.config/bred4", home);
    else
        return false;
    return n > 0 && (uint32_t)n < cap;
}

bool tty_file_state_dir(char *out, uint32_t cap)
{
    const char *env = getenv("BRED4_RECOVERY_DIR");
    if (env && env[0]) {
        int n = snprintf(out, cap, "%s", env);
        return n > 0 && (uint32_t)n < cap;
    }
    const char *xdg = getenv("XDG_STATE_HOME");
    const char *home = getenv("HOME");
    int n;
    if (xdg && xdg[0])
        n = snprintf(out, cap, "%s/bred4/recovery", xdg);
    else if (home && home[0])
        n = snprintf(out, cap, "%s/.local/state/bred4/recovery", home);
    else
        return false;
    return n > 0 && (uint32_t)n < cap;
}

bool tty_file_make_dirs(const char *path, uint32_t final_mode)
{
    if (!path || !path[0]) return false;
    char tmp[1200];
    size_t len = strlen(path);
    if (len >= sizeof tmp) return false;
    memcpy(tmp, path, len + 1);
    if (tmp[len - 1] == '/') tmp[len - 1] = 0;
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return false;
        *p = '/';
    }
    if (mkdir(tmp, (mode_t)final_mode) != 0 && errno != EEXIST) return false;
    return true;
}

bool tty_file_make_dir(const char *path)
{
    if (mkdir(path, 0755) == 0) return true;
    return errno == EEXIST;
}

static bool lock_dir(const char *dir, TtyFileLock *lock, int op)
{
    lock->fd = -1;
    if (!dir || !dir[0]) return false;
    (void)tty_file_make_dir(dir);
    char path[1200];
    int n = snprintf(path, sizeof path, "%s/state.lock", dir);
    if (n <= 0 || (size_t)n >= sizeof path) return false;

    int fd = -1;
    do {
        fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) return false;

    int rc;
    do {
        rc = flock(fd, op);
    } while (rc != 0 && errno == EINTR);
    if (rc != 0) {
        close(fd);
        return false;
    }
    lock->fd = fd;
    return true;
}

bool tty_file_lock_acquire(const char *dir, TtyFileLock *lock)
{
    return lock_dir(dir, lock, LOCK_EX);
}

bool tty_file_lock_try_acquire(const char *dir, TtyFileLock *lock)
{
    return lock_dir(dir, lock, LOCK_EX | LOCK_NB);
}

void tty_file_lock_release(TtyFileLock *lock)
{
    if (!lock || lock->fd < 0) return;
    (void)flock(lock->fd, LOCK_UN);
    close(lock->fd);
    lock->fd = -1;
}

bool tty_file_lock_path(const char *path, TtyFileLock *lock, bool wait,
                        bool create, bool *out_exists)
{
    lock->fd = -1;
    if (out_exists) *out_exists = false;
    if (!path || !path[0]) return false;

    int flags = O_RDWR | O_CLOEXEC | O_NOFOLLOW;
    if (create) flags |= O_CREAT;
    int fd = -1;
    do {
        fd = open(path, flags, 0600);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        if (out_exists) {
            struct stat st;
            *out_exists = lstat(path, &st) == 0;
        }
        return false;
    }
    if (out_exists) *out_exists = true;

    int rc;
    int op = LOCK_EX | (wait ? 0 : LOCK_NB);
    do {
        rc = flock(fd, op);
    } while (rc != 0 && errno == EINTR);
    if (rc != 0) {
        close(fd);
        return false;
    }
    lock->fd = fd;
    return true;
}

bool tty_file_expand_path(const char *in, char *out, uint32_t cap)
{
    if (in[0] != '~') {
        uint32_t n = (uint32_t)strlen(in);
        if (n >= cap) return false;
        memcpy(out, in, n + 1);
        return true;
    }
    if (in[1] && in[1] != '/') return false;   /* the "~user" form stays raw */
    const char *home = getenv("HOME");
    if (!home || !home[0]) return false;
    if (!in[1]) {
        uint32_t n = (uint32_t)strlen(home);
        if (n >= cap) return false;
        memcpy(out, home, n + 1);
        return true;
    }
    int n = snprintf(out, cap, "%s/%s", home, in + 2);
    return n > 0 && (uint32_t)n < cap;
}
