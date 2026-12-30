#if defined(__linux__)
#define _GNU_SOURCE
#endif
#include "tty_file_io.h"
#include "tty_sha256.h"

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
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/statvfs.h>
#include <sys/xattr.h>
#elif defined(__APPLE__)
#include <sys/xattr.h>
#endif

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

static int g_debug_dir_sync_fail;
static int g_debug_mkstemp_fail;
static int g_debug_remove_fail;
static int g_debug_move_fail;
static size_t g_debug_read_cap;

void tty_file_debug_set_mkstemp_fail(int err)
{
    g_debug_mkstemp_fail = err;
}

void tty_file_debug_set_read_cap(size_t bytes)
{
    g_debug_read_cap = bytes;
}

void tty_file_debug_set_remove_fail(int err)
{
    g_debug_remove_fail = err;
}

void tty_file_debug_set_move_fail(int err)
{
    g_debug_move_fail = err;
}

static size_t read_want(size_t got, size_t len)
{
    size_t want = len - got;
    if (g_debug_read_cap && got + want > g_debug_read_cap)
        want = g_debug_read_cap > got ? g_debug_read_cap - got : 0;
    return want;
}

bool tty_file_read_bytes(const char *path, uint8_t **out, size_t *out_len,
                         TtyFileStat *out_stat, uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    if (out_stat) *out_stat = (TtyFileStat){ 0 };
    *out = NULL;
    *out_len = 0;

    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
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
        if (out_errno)
            *out_errno = (uint32_t)(S_ISDIR(st.st_mode) ? EISDIR : EINVAL);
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
        size_t want = read_want(got, len);
        ssize_t n = want ? read(fd, buf + got, want) : 0;
        if (n < 0) {
            if (errno == EINTR) continue;
            if (out_errno) *out_errno = (uint32_t)errno;
            free(buf);
            close(fd);
            return false;
        }
        if (n == 0) {              /* short before the stat size: a shrink */
            if (out_errno) *out_errno = (uint32_t)EIO;
            free(buf);
            close(fd);
            return false;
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

static int g_debug_dir_sync_fail;

void tty_file_debug_set_dir_sync_fail(int err)
{
    g_debug_dir_sync_fail = err;
}

static bool fsync_parent_dir(const char *path, uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    if (g_debug_dir_sync_fail) {
        if (out_errno) *out_errno = (uint32_t)g_debug_dir_sync_fail;
        return false;
    }
    char *copy = strdup(path);
    if (!copy) {
        if (out_errno) *out_errno = (uint32_t)ENOMEM;
        return false;
    }
    char *slash = strrchr(copy, '/');
    const char *dir = ".";
    if (slash) {
        if (slash == copy) slash[1] = 0;
        else *slash = 0;
        dir = copy;
    }
    int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    bool ok = false;
    if (fd < 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
    } else {
        ok = true;
        if (fsync(fd) != 0) {
            ok = false;
            if (out_errno) *out_errno = (uint32_t)errno;
        }
        if (close(fd) != 0 && ok) {
            ok = false;
            if (out_errno) *out_errno = (uint32_t)errno;
        }
    }
    free(copy);
    return ok;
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

static bool g_debug_meta_mismatch;
static bool g_debug_meta_change;

void tty_file_debug_set_meta_mismatch(bool on)
{
    g_debug_meta_mismatch = on;
}

void tty_file_debug_set_meta_change_before_rename(bool on)
{
    g_debug_meta_change = on;
}

typedef struct {
    char    *name;
    uint8_t *val;
    size_t   len;
} MetaXattr;

typedef struct {
    MetaXattr *items;
    size_t     count;
} MetaXattrSet;

static void meta_xs_free(MetaXattrSet *xs)
{
    if (!xs) return;
    for (size_t i = 0; i < xs->count; i++) {
        free(xs->items[i].name);
        free(xs->items[i].val);
    }
    free(xs->items);
    xs->items = NULL;
    xs->count = 0;
}

static int meta_xattr_cmp(const void *a, const void *b)
{
    const MetaXattr *xa = (const MetaXattr *)a;
    const MetaXattr *xb = (const MetaXattr *)b;
    return strcmp(xa->name, xb->name);
}

static ssize_t x_list(int fd, char *buf, size_t cap)
{
#if defined(__APPLE__)
    return flistxattr(fd, buf, cap, 0);
#else
    return flistxattr(fd, buf, cap);
#endif
}

static ssize_t x_get(int fd, const char *name, void *buf, size_t cap)
{
#if defined(__APPLE__)
    return fgetxattr(fd, name, buf, cap, 0, 0);
#else
    return fgetxattr(fd, name, buf, cap);
#endif
}

static int x_set(int fd, const char *name, const void *buf, size_t cap)
{
#if defined(__APPLE__)
    return fsetxattr(fd, name, buf, cap, 0, 0);
#else
    return fsetxattr(fd, name, buf, cap, 0);
#endif
}

static bool meta_xs_collect_fd(int fd, MetaXattrSet *out, uint32_t *out_errno)
{
    memset(out, 0, sizeof *out);
    ssize_t n = x_list(fd, NULL, 0);
    if (n < 0) {
        if (errno == ENOTSUP || errno == EOPNOTSUPP) return true;
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    if (n == 0) return true;
    char *names = (char *)malloc((size_t)n);
    if (!names) {
        if (out_errno) *out_errno = (uint32_t)ENOMEM;
        return false;
    }
    ssize_t got = x_list(fd, names, (size_t)n);
    if (got < 0) {
        uint32_t e = (uint32_t)errno;
        free(names);
        if (out_errno) *out_errno = e;
        return false;
    }
    size_t pos = 0;
    while (pos < (size_t)got) {
        const char *name = names + pos;
        size_t sl = strnlen(name, (size_t)got - pos);
        if (sl == 0 || sl == (size_t)got - pos) break;
        ssize_t vlen = x_get(fd, name, NULL, 0);
        if (vlen < 0) {
            if (errno == ENODATA) {
                pos += sl + 1;
                continue;
            }
            uint32_t e = (uint32_t)errno;
            free(names);
            meta_xs_free(out);
            if (out_errno) *out_errno = e;
            return false;
        }
        MetaXattr *grown = (MetaXattr *)realloc(
            out->items, (out->count + 1) * sizeof *out->items);
        if (!grown) {
            free(names);
            meta_xs_free(out);
            if (out_errno) *out_errno = (uint32_t)ENOMEM;
            return false;
        }
        out->items = grown;
        MetaXattr *it = &out->items[out->count];
        memset(it, 0, sizeof *it);
        it->name = strdup(name);
        it->len = (size_t)vlen;
        if (vlen > 0) {
            it->val = (uint8_t *)malloc((size_t)vlen);
            if (it->val && x_get(fd, name, it->val, (size_t)vlen) < 0) {
                uint32_t e = (uint32_t)errno;
                free(names);
                meta_xs_free(out);
                if (out_errno) *out_errno = e;
                return false;
            }
        }
        if (!it->name || (vlen > 0 && !it->val)) {
            free(names);
            meta_xs_free(out);
            if (out_errno) *out_errno = (uint32_t)ENOMEM;
            return false;
        }
        out->count++;
        pos += sl + 1;
    }
    free(names);
    if (out->count > 1)
        qsort(out->items, out->count, sizeof *out->items, meta_xattr_cmp);
    return true;
}

static bool meta_xs_has_forbidden(const MetaXattrSet *xs)
{
    for (size_t i = 0; i < xs->count; i++) {
        const char *n = xs->items[i].name;
        if (strcmp(n, "security.capability") == 0
            || strcmp(n, "security.ima") == 0
            || strcmp(n, "security.evm") == 0)
            return true;
    }
    return false;
}

static TtyFileRefuseReason meta_xs_diff(const MetaXattrSet *a,
                                        const MetaXattrSet *b)
{
    size_t i = 0, j = 0;
    while (i < a->count || j < b->count) {
        int c = 0;
        if (i >= a->count) c = 1;
        else if (j >= b->count) c = -1;
        else c = strcmp(a->items[i].name, b->items[j].name);
        if (c == 0) {
            if (a->items[i].len != b->items[j].len
                || (a->items[i].len
                    && memcmp(a->items[i].val, b->items[j].val,
                              a->items[i].len) != 0)) {
                return strstr(a->items[i].name, "posix_acl")
                           ? TTY_FILE_REFUSE_ACL : TTY_FILE_REFUSE_XATTR;
            }
            i++;
            j++;
            continue;
        }
        const char *name = c < 0 ? a->items[i].name : b->items[j].name;
        return strstr(name, "posix_acl") ? TTY_FILE_REFUSE_ACL
                                         : TTY_FILE_REFUSE_XATTR;
    }
    return TTY_FILE_REFUSE_NONE;
}

static bool meta_snapshot_path(const char *path, struct stat *st,
                               MetaXattrSet *xs, uint32_t *out_errno)
{
    memset(xs, 0, sizeof *xs);
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    if (fstat(fd, st) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        close(fd);
        return false;
    }
    bool ok = meta_xs_collect_fd(fd, xs, out_errno);
    close(fd);
    return ok;
}

static bool meta_apply_fd(int fd, const struct stat *orig_st,
                          const MetaXattrSet *orig_xs, uint32_t *out_errno,
                          TtyFileRefuseReason *out_refuse)
{
    if (fchown(fd, orig_st->st_uid, orig_st->st_gid) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        if (out_refuse)
            *out_refuse = orig_st->st_uid != geteuid() ? TTY_FILE_REFUSE_OWNER
                                                       : TTY_FILE_REFUSE_GROUP;
        return false;
    }
    if (fchmod(fd, orig_st->st_mode & 07777) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        if (out_refuse) *out_refuse = TTY_FILE_REFUSE_MODE;
        return false;
    }
    for (size_t i = 0; i < orig_xs->count; i++) {
        const MetaXattr *it = &orig_xs->items[i];
        if (x_set(fd, it->name, it->len ? (const void *)it->val
                                         : (const void *)"",
                  it->len) != 0) {
            if (out_errno) *out_errno = (uint32_t)errno;
            if (out_refuse)
                *out_refuse = strstr(it->name, "posix_acl")
                                  ? TTY_FILE_REFUSE_ACL
                                  : TTY_FILE_REFUSE_XATTR;
            return false;
        }
    }
    return true;
}

static bool meta_verify_fd(int fd, const struct stat *orig_st,
                           const MetaXattrSet *orig_xs, uint32_t *out_errno,
                           TtyFileRefuseReason *out_refuse)
{
    struct stat st;
    if (fstat(fd, &st) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        if (out_refuse) *out_refuse = TTY_FILE_REFUSE_UNREADABLE;
        return false;
    }
    if (st.st_uid != orig_st->st_uid || st.st_gid != orig_st->st_gid) {
        if (out_errno) *out_errno = (uint32_t)EPERM;
        if (out_refuse)
            *out_refuse = st.st_uid != orig_st->st_uid
                              ? TTY_FILE_REFUSE_OWNER : TTY_FILE_REFUSE_GROUP;
        return false;
    }
    if ((st.st_mode & 07777) != (orig_st->st_mode & 07777)) {
        if (out_errno) *out_errno = (uint32_t)EPERM;
        if (out_refuse) *out_refuse = TTY_FILE_REFUSE_MODE;
        return false;
    }
    MetaXattrSet cur;
    if (!meta_xs_collect_fd(fd, &cur, out_errno)) {
        if (out_refuse) *out_refuse = TTY_FILE_REFUSE_UNREADABLE;
        return false;
    }
    TtyFileRefuseReason r = meta_xs_diff(orig_xs, &cur);
    meta_xs_free(&cur);
    if (r != TTY_FILE_REFUSE_NONE) {
        if (out_errno) *out_errno = (uint32_t)EPERM;
        if (out_refuse) *out_refuse = r;
        return false;
    }
    return true;
}

TtyFileWriteResult tty_file_write_atomic_reason(const char *path,
                                                const uint8_t *bytes,
                                                size_t len,
                                                uint32_t *out_errno,
                                                TtyFileRefuseReason *out_refuse)
{
    if (out_errno) *out_errno = 0;
    if (out_refuse) *out_refuse = TTY_FILE_REFUSE_NONE;

    /* a symlink keeps pointing at its target: write (and rename) there */
    char *target = resolve_write_target(path);
    if (!target) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return TTY_FILE_WRITE_FAILED;
    }
    struct stat st;
    struct stat lnow;
    bool have_old = false;
    mode_t mode = 0644;
    MetaXattrSet orig_xs;
    memset(&orig_xs, 0, sizeof orig_xs);
    if (lstat(target, &lnow) == 0) {
        if (!S_ISREG(lnow.st_mode)) {
            if (out_errno)
                *out_errno = (uint32_t)(S_ISDIR(lnow.st_mode) ? EISDIR : EINVAL);
            free(target);
            return TTY_FILE_WRITE_FAILED;
        }
        if (lnow.st_nlink > 1) {
            if (out_errno) *out_errno = (uint32_t)EPERM;
            if (out_refuse) *out_refuse = TTY_FILE_REFUSE_HARDLINK;
            free(target);
            return TTY_FILE_WRITE_FAILED;
        }
        if ((lnow.st_mode & 07000) != 0) {
            if (out_errno) *out_errno = (uint32_t)EPERM;
            if (out_refuse) *out_refuse = TTY_FILE_REFUSE_SPECIAL;
            free(target);
            return TTY_FILE_WRITE_FAILED;
        }
        if (lnow.st_uid != geteuid() && geteuid() != 0) {
            if (out_errno) *out_errno = (uint32_t)EPERM;
            if (out_refuse) *out_refuse = TTY_FILE_REFUSE_OWNER;
            free(target);
            return TTY_FILE_WRITE_FAILED;
        }
        uint32_t se = 0;
        if (!meta_snapshot_path(target, &st, &orig_xs, &se)) {
            if (out_errno) *out_errno = se;
            if (out_refuse) *out_refuse = TTY_FILE_REFUSE_UNREADABLE;
            free(target);
            return TTY_FILE_WRITE_FAILED;
        }
        if (st.st_dev != lnow.st_dev || st.st_ino != lnow.st_ino) {
            if (out_errno) *out_errno = (uint32_t)EAGAIN;
            if (out_refuse) *out_refuse = TTY_FILE_REFUSE_CHANGED;
            meta_xs_free(&orig_xs);
            free(target);
            return TTY_FILE_WRITE_FAILED;
        }
        if (meta_xs_has_forbidden(&orig_xs)) {
            if (out_errno) *out_errno = (uint32_t)EPERM;
            if (out_refuse) *out_refuse = TTY_FILE_REFUSE_SECURITY;
            meta_xs_free(&orig_xs);
            free(target);
            return TTY_FILE_WRITE_FAILED;
        }
        have_old = true;
        mode = st.st_mode & 0777;
    } else if (errno != ENOENT) {
        if (out_errno) *out_errno = (uint32_t)errno;
        free(target);
        return TTY_FILE_WRITE_FAILED;
    } else {
        mode_t um = umask(0);
        umask(um);
        mode = 0666 & ~um;
    }

    size_t plen = strlen(target);
    char *tmp = (char *)malloc(plen + 16);
    if (!tmp) {
        meta_xs_free(&orig_xs);
        free(target);
        if (out_errno) *out_errno = (uint32_t)ENOMEM;
        return TTY_FILE_WRITE_FAILED;
    }
    snprintf(tmp, plen + 16, "%s.tmp.XXXXXX", target);

    int err = 0;
    TtyFileRefuseReason ref = TTY_FILE_REFUSE_NONE;
    bool created = false;
    int fd = -1;
    if (g_debug_mkstemp_fail) {
        err = g_debug_mkstemp_fail;
    } else {
        fd = mkstemp(tmp);
        if (fd < 0) err = errno;
        else created = true;
    }
    if (fd >= 0) {
        if (!err && fchmod(fd, mode) != 0) err = errno;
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
        if (!err && have_old) {
            uint32_t me = 0;
            if (!meta_apply_fd(fd, &st, &orig_xs, &me, &ref)) {
                err = me ? (int)me : EPERM;
            }
            if (!err && g_debug_meta_mismatch) {
                err = EPERM;
                ref = TTY_FILE_REFUSE_XATTR;
            }
            if (!err && !meta_verify_fd(fd, &st, &orig_xs, &me, &ref)) {
                err = me ? (int)me : EPERM;
            }
        }
        if (!err && fsync(fd) != 0) err = errno;
        if (close(fd) != 0 && !err) err = errno;
        if (!err && have_old) {
            struct stat now;
            bool changed = g_debug_meta_change;
            if (!changed) {
                if (lstat(target, &now) != 0) {
                    changed = true;
                } else if (now.st_dev != st.st_dev || now.st_ino != st.st_ino
                           || now.st_size != st.st_size
                           || stat_mtime_ns(&now) != stat_mtime_ns(&st)
                           || now.st_mode != st.st_mode
                           || now.st_uid != st.st_uid
                           || now.st_gid != st.st_gid
                           || now.st_nlink != st.st_nlink) {
                    changed = true;
                }
            }
            if (!changed) {
                struct stat now2;
                MetaXattrSet now_xs;
                uint32_t ne = 0;
                if (!meta_snapshot_path(target, &now2, &now_xs, &ne)) {
                    err = ne ? (int)ne : EIO;
                    ref = TTY_FILE_REFUSE_UNREADABLE;
                } else {
                    if (now2.st_dev != st.st_dev || now2.st_ino != st.st_ino
                        || now2.st_size != st.st_size
                        || stat_mtime_ns(&now2) != stat_mtime_ns(&st)
                        || meta_xs_diff(&orig_xs, &now_xs)
                               != TTY_FILE_REFUSE_NONE) {
                        changed = true;
                    }
                    meta_xs_free(&now_xs);
                }
            }
            if (!err && changed) {
                err = EAGAIN;
                ref = TTY_FILE_REFUSE_CHANGED;
            }
        }
        if (!err && rename(tmp, target) != 0) err = errno;
    }
    if (err && created) {
        unlink(tmp);
    } else if (!err) {
        uint32_t derr = 0;
        if (!fsync_parent_dir(target, &derr)) {
            free(tmp);
            free(target);
            meta_xs_free(&orig_xs);
            if (out_errno) *out_errno = derr;
            return TTY_FILE_WRITE_NOT_DURABLE;
        }
    }
    free(tmp);
    free(target);
    meta_xs_free(&orig_xs);
    if (out_errno) *out_errno = (uint32_t)err;
    if (out_refuse) *out_refuse = ref;
    return err == 0 ? TTY_FILE_WRITE_OK : TTY_FILE_WRITE_FAILED;
}

TtyFileWriteResult tty_file_write_atomic_ex(const char *path,
                                            const uint8_t *bytes, size_t len,
                                            uint32_t *out_errno)
{
    return tty_file_write_atomic_reason(path, bytes, len, out_errno, NULL);
}

bool tty_file_write_atomic(const char *path, const uint8_t *bytes,
                           size_t len, uint32_t *out_errno)
{
    return tty_file_write_atomic_ex(path, bytes, len, out_errno)
           == TTY_FILE_WRITE_OK;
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
    bool created = false;
    int fd = -1;
    if (g_debug_mkstemp_fail) {
        err = g_debug_mkstemp_fail;
    } else {
        fd = mkstemp(tmp);
        if (fd < 0) err = errno;
        else created = true;
    }
    if (fd >= 0) {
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
    if (err && created) unlink(tmp);
    free(tmp);
    uint32_t derr = 0;
    if (!err && !fsync_parent_dir(path, &derr)) {
        if (out_errno) *out_errno = derr;
        return false;
    }
    if (out_errno) *out_errno = (uint32_t)err;
    return err == 0;
}

static bool read_open_regular(const char *path, int *out_fd,
                              struct stat *out_st, uint32_t *out_errno)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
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
        size_t want = read_want(got, len);
        ssize_t n = want ? read(fd, buf + got, want) : 0;
        if (n < 0) {
            if (errno == EINTR) continue;
            if (out_errno) *out_errno = (uint32_t)errno;
            free(buf);
            close(fd);
            return false;
        }
        if (n == 0) {
            if (out_errno) *out_errno = (uint32_t)EIO;
            free(buf);
            close(fd);
            return false;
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
    if (g_debug_read_cap && want > g_debug_read_cap)
        want = g_debug_read_cap;
    size_t got = 0;
    while (got < want) {
        ssize_t n = read(fd, out + got, want - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return false;
        }
        if (n == 0) {
            close(fd);
            return false;
        }
        got += (size_t)n;
    }
    close(fd);
    *out_len = got;
    return true;
}

bool tty_file_remove(const char *path)
{
    if (g_debug_remove_fail) {
        errno = g_debug_remove_fail;
        return false;
    }
    if (unlink(path) == 0) return true;
    return errno == ENOENT;
}

bool tty_file_move(const char *from, const char *to)
{
    if (g_debug_move_fail) {
        errno = g_debug_move_fail;
        return false;
    }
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

bool tty_file_find_helper(const char *const *candidates, char *out,
                          size_t cap, uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    if (out && cap) out[0] = 0;
    if (!candidates || !out || cap == 0) {
        if (out_errno) *out_errno = (uint32_t)EINVAL;
        return false;
    }
    for (int i = 0; candidates[i]; i++) {
        const char *p = candidates[i];
        if (!p[0] || p[0] != '/') {
            if (out_errno) *out_errno = (uint32_t)EINVAL;
            return false;
        }
        struct stat st;
        if (stat(p, &st) != 0) {
            int e = errno;
            if (e == ENOENT || e == ENOTDIR) continue;
            if (out_errno) *out_errno = (uint32_t)e;
            return false;
        }
        if (!S_ISREG(st.st_mode) || (st.st_mode & 0111) == 0
            || (st.st_mode & 0022) != 0) {
            if (out_errno) *out_errno = (uint32_t)EACCES;
            return false;
        }
        if (access(p, X_OK) != 0) {
            if (out_errno) *out_errno = (uint32_t)errno;
            return false;
        }
        size_t n = strlen(p);
        if (n + 1 > cap) {
            if (out_errno) *out_errno = (uint32_t)ENAMETOOLONG;
            return false;
        }
        memcpy(out, p, n + 1);
        return true;
    }
    if (out_errno) *out_errno = (uint32_t)ENOENT;
    return false;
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
    struct stat st;
    if (lstat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    if (final_mode == 0700
        && (st.st_uid != geteuid() || (st.st_mode & 0777u) != 0700))
        return false;
    return true;
}

bool tty_file_make_dir(const char *path)
{
    return tty_file_make_dirs(path, 0755);
}

#define TTY_FILE_LOCK_WAIT_MS 1000

static int64_t lock_now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static bool lock_fd_wait(int fd, int wait_ms)
{
    int64_t deadline = lock_now_ms() + (wait_ms > 0 ? wait_ms : 0);
    for (;;) {
        if (flock(fd, LOCK_EX | LOCK_NB) == 0) return true;
        int e = errno;
        if (e == EINTR) continue;
        if (e != EWOULDBLOCK && e != EAGAIN) return false;
        if (wait_ms <= 0 || lock_now_ms() >= deadline) return false;
        struct timespec nap = { 0, 10 * 1000000L };
        nanosleep(&nap, NULL);
    }
}

static bool lock_dir_wait(const char *dir, TtyFileLock *lock, int wait_ms)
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

    if (!lock_fd_wait(fd, wait_ms)) {
        close(fd);
        return false;
    }
    lock->fd = fd;
    return true;
}

bool tty_file_lock_acquire(const char *dir, TtyFileLock *lock)
{
    return lock_dir_wait(dir, lock, TTY_FILE_LOCK_WAIT_MS);
}

bool tty_file_lock_acquire_timeout(const char *dir, TtyFileLock *lock,
                                   int wait_ms)
{
    return lock_dir_wait(dir, lock, wait_ms > 0 ? wait_ms : 0);
}

bool tty_file_lock_try_acquire(const char *dir, TtyFileLock *lock)
{
    return lock_dir_wait(dir, lock, 0);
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

    if (!lock_fd_wait(fd, wait ? TTY_FILE_LOCK_WAIT_MS : 0)) {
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

/* ── elevated-save filesystem primitives ────────────────────────────── */

bool tty_file_ident_equal(const TtyFileIdent *a, const TtyFileIdent *b)
{
    return a->dev == b->dev && a->ino == b->ino && a->size == b->size
        && a->mtime_ns == b->mtime_ns && a->ctime_ns == b->ctime_ns
        && a->mode == b->mode && a->uid == b->uid && a->gid == b->gid
        && a->nlink == b->nlink;
}

#if defined(__linux__)

static int64_t stat_ts_ns(const struct timespec *ts)
{
    return (int64_t)ts->tv_sec * 1000000000LL + (int64_t)ts->tv_nsec;
}

static void ident_from_stat(const struct stat *st, TtyFileIdent *id)
{
    memset(id, 0, sizeof *id);
    id->dev = (uint64_t)st->st_dev;
    id->ino = (uint64_t)st->st_ino;
    id->size = (uint64_t)st->st_size;
    id->mtime_ns = stat_ts_ns(&st->st_mtim);
    id->ctime_ns = stat_ts_ns(&st->st_ctim);
    id->mode = (uint32_t)st->st_mode;
    id->uid = (uint32_t)st->st_uid;
    id->gid = (uint32_t)st->st_gid;
    id->nlink = (uint32_t)st->st_nlink;
}

static bool canon_split(const char *canon, char *dir, size_t dir_cap,
                        char *leaf, size_t leaf_cap)
{
    if (!canon || canon[0] != '/') return false;
    size_t len = strlen(canon);
    if (len < 2 || len >= 4096 || canon[len - 1] == '/') return false;
    const char *slash = strrchr(canon, '/');
    if (!slash || !slash[1]) return false;
    size_t llen = strlen(slash + 1);
    if (llen >= leaf_cap || llen > 255) return false;
    memcpy(leaf, slash + 1, llen + 1);
    if (slash == canon) {
        if (dir_cap < 2) return false;
        dir[0] = '/';
        dir[1] = 0;
        return true;
    }
    size_t dlen = (size_t)(slash - canon);
    if (dlen >= dir_cap) return false;
    memcpy(dir, canon, dlen);
    dir[dlen] = 0;
    return true;
}

static bool dir_trusted(const struct stat *st)
{
    return S_ISDIR(st->st_mode) && st->st_uid == 0
        && (st->st_mode & 0022) == 0;
}

/* Walk the canonical parent path from / through openat(O_PATH ...). The final
 * directory is opened for reading when need_fd is set (fsync/openat/renameat),
 * otherwise O_PATH is enough for fstatat/openat. */
static TtyElevGuard trusted_dir_open(const char *dir_path, bool need_fd,
                                     int *out_fd, uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    *out_fd = -1;
    int flags = need_fd ? (O_RDONLY | O_DIRECTORY | O_CLOEXEC)
                        : (O_PATH | O_DIRECTORY | O_CLOEXEC);
    bool root_only = strcmp(dir_path, "/") == 0;
    int fd = open("/", flags);
    if (fd < 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return TTY_ELEV_GUARD_ERROR;
    }
    struct stat st;
    if (fstat(fd, &st) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        close(fd);
        return TTY_ELEV_GUARD_ERROR;
    }
    if (!dir_trusted(&st)) {
        close(fd);
        return TTY_ELEV_GUARD_UNTRUSTED_DIR;
    }
    if (root_only) {
        *out_fd = fd;
        return TTY_ELEV_GUARD_OK;
    }
    const char *p = dir_path + 1;
    while (*p) {
        const char *slash = strchr(p, '/');
        size_t clen = slash ? (size_t)(slash - p) : strlen(p);
        if (clen == 0 || clen > 255) {
            close(fd);
            if (out_errno) *out_errno = (uint32_t)ENAMETOOLONG;
            return TTY_ELEV_GUARD_ERROR;
        }
        char comp[256];
        memcpy(comp, p, clen);
        comp[clen] = 0;
        bool last = slash == NULL;
        int cflags = (last && need_fd)
                         ? (O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)
                         : (O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        int nfd = openat(fd, comp, cflags);
        if (nfd < 0) {
            int e = errno;
            close(fd);
            if (out_errno) *out_errno = (uint32_t)e;
            if (e == EACCES || e == ENOENT)
                return TTY_ELEV_GUARD_NOT_ELIGIBLE;
            if (e == ELOOP || e == ENOTDIR)
                return TTY_ELEV_GUARD_UNTRUSTED_DIR;
            if (e == ENAMETOOLONG)
                return TTY_ELEV_GUARD_NOT_ELIGIBLE;
            return TTY_ELEV_GUARD_ERROR;
        }
        close(fd);
        fd = nfd;
        if (fstat(fd, &st) != 0) {
            if (out_errno) *out_errno = (uint32_t)errno;
            close(fd);
            return TTY_ELEV_GUARD_ERROR;
        }
        if (!dir_trusted(&st)) {
            close(fd);
            return TTY_ELEV_GUARD_UNTRUSTED_DIR;
        }
        p += clen;
        if (*p == '/') p++;
    }
    *out_fd = fd;
    return TTY_ELEV_GUARD_OK;
}

static bool xattr_name_in(const char *names, size_t len, const char *name)
{
    size_t pos = 0;
    size_t nlen = strlen(name);
    while (pos < len) {
        size_t r = len - pos;
        size_t sl = strnlen(names + pos, r);
        if (sl == r) break;
        if (sl == nlen && memcmp(names + pos, name, nlen) == 0)
            return true;
        pos += sl + 1;
    }
    return false;
}

static const char *const k_forbidden_xattrs[] = {
    "security.capability",
    "security.ima",
    "security.evm"
};

static bool xattr_list_alloc(int fd, char **out_buf, size_t *out_len,
                             bool *out_supported, uint32_t *out_errno)
{
    *out_buf = NULL;
    *out_len = 0;
    *out_supported = false;
    for (int tries = 0; tries < 4; tries++) {
        ssize_t n = flistxattr(fd, NULL, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == ENOTSUP || errno == EOPNOTSUPP) {
                *out_supported = false;
                return true;
            }
            if (out_errno) *out_errno = (uint32_t)errno;
            return false;
        }
        if (n == 0) {
            *out_supported = true;
            return true;
        }
        char *buf = (char *)malloc((size_t)n);
        if (!buf) {
            if (out_errno) *out_errno = (uint32_t)ENOMEM;
            return false;
        }
        ssize_t m = flistxattr(fd, buf, (size_t)n);
        if (m < 0) {
            int e = errno;
            free(buf);
            if (e == EINTR || e == ERANGE) continue;
            if (e == ENOTSUP || e == EOPNOTSUPP) {
                *out_supported = false;
                return true;
            }
            if (out_errno) *out_errno = (uint32_t)e;
            return false;
        }
        *out_buf = buf;
        *out_len = (size_t)m;
        *out_supported = true;
        return true;
    }
    if (out_errno) *out_errno = (uint32_t)EIO;
    return false;
}

static bool xattr_get_alloc(int fd, const char *name, uint8_t **out,
                            size_t *out_len, uint32_t *out_errno)
{
    *out = NULL;
    *out_len = 0;
    for (int tries = 0; tries < 4; tries++) {
        ssize_t n = fgetxattr(fd, name, NULL, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (out_errno) *out_errno = (uint32_t)errno;
            return false;
        }
        uint8_t *val = (uint8_t *)malloc((size_t)n ? (size_t)n : 1u);
        if (!val) {
            if (out_errno) *out_errno = (uint32_t)ENOMEM;
            return false;
        }
        ssize_t m = fgetxattr(fd, name, val, (size_t)n);
        if (m < 0) {
            int e = errno;
            free(val);
            if (e == EINTR || e == ERANGE) continue;
            if (out_errno) *out_errno = (uint32_t)e;
            return false;
        }
        *out = val;
        *out_len = (size_t)m;
        return true;
    }
    if (out_errno) *out_errno = (uint32_t)EIO;
    return false;
}

static bool xattr_check_forbidden(int fd, uint32_t *out_errno)
{
    char *names = NULL;
    size_t len = 0;
    bool supported = false;
    if (!xattr_list_alloc(fd, &names, &len, &supported, out_errno))
        return false;
    if (!supported) return true;   /* the filesystem has no xattrs at all */
    bool forbidden = false;
    for (size_t i = 0; i < sizeof k_forbidden_xattrs / sizeof k_forbidden_xattrs[0];
         i++) {
        if (xattr_name_in(names, len, k_forbidden_xattrs[i])) {
            forbidden = true;
            break;
        }
    }
    free(names);
    if (forbidden) {
        if (out_errno) *out_errno = (uint32_t)EPERM;
        return false;
    }
    return true;
}

static bool fs_is_readonly(int fd, uint32_t *out_errno)
{
    struct statvfs sv;
    if (fstatvfs(fd, &sv) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    if (sv.f_flag & ST_RDONLY) {
        if (out_errno) *out_errno = (uint32_t)EROFS;
        return false;
    }
    return true;
}

static bool fs_path_is_readonly(const char *path, uint32_t *out_errno)
{
    struct statvfs sv;
    if (statvfs(path, &sv) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    if (sv.f_flag & ST_RDONLY) {
        if (out_errno) *out_errno = (uint32_t)EROFS;
        return false;
    }
    return true;
}

static bool file_is_immutable(int fd, uint32_t *out_errno)
{
    int flags = 0;
    if (ioctl(fd, FS_IOC_GETFLAGS, &flags) != 0) {
        int e = errno;
        if (e == ENOTTY || e == EOPNOTSUPP || e == EINVAL || e == ENOSYS
            || e == EACCES || e == EPERM)
            return true;
        if (out_errno) *out_errno = (uint32_t)e;
        return false;
    }
    if (flags & FS_IMMUTABLE_FL) {
        if (out_errno) *out_errno = (uint32_t)EPERM;
        return false;
    }
    return true;
}

static TtyElevGuard basic_ident_checks(const TtyFileIdent *id)
{
    if (!S_ISREG((mode_t)id->mode)) return TTY_ELEV_GUARD_NOT_REGULAR;
    if (id->nlink > 1) return TTY_ELEV_GUARD_HARDLINK;
    if ((id->mode & 07000u) != 0) return TTY_ELEV_GUARD_SPECIAL;
    if ((id->mode & 0222u) == 0) return TTY_ELEV_GUARD_READONLY_MODE;
    return TTY_ELEV_GUARD_OK;
}

static TtyElevGuard fd_extra_checks(int fd, const char *path_for_vfs,
                                    uint32_t *out_errno)
{
    uint32_t e = 0;
    if (!xattr_check_forbidden(fd, &e)) {
        if (e == EPERM) return TTY_ELEV_GUARD_SPECIAL;
        if (out_errno) *out_errno = e;
        return TTY_ELEV_GUARD_ERROR;
    }
    if (!file_is_immutable(fd, &e)) {
        if (e == EPERM) return TTY_ELEV_GUARD_IMMUTABLE;
        if (out_errno) *out_errno = e;
        return TTY_ELEV_GUARD_ERROR;
    }
    if (path_for_vfs) {
        if (!fs_path_is_readonly(path_for_vfs, &e)) {
            if (e == EROFS) return TTY_ELEV_GUARD_READONLY_FS;
            if (out_errno) *out_errno = e;
            return TTY_ELEV_GUARD_ERROR;
        }
    } else {
        if (!fs_is_readonly(fd, &e)) {
            if (e == EROFS) return TTY_ELEV_GUARD_READONLY_FS;
            if (out_errno) *out_errno = e;
            return TTY_ELEV_GUARD_ERROR;
        }
    }
    return TTY_ELEV_GUARD_OK;
}

static TtyElevGuard guard_canon_impl(const char *canon, TtyFileIdent *out_ident,
                                     uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    char dir[4096];
    char leaf[256];
    if (!canon_split(canon, dir, sizeof dir, leaf, sizeof leaf)) {
        if (out_errno) *out_errno = (uint32_t)ENAMETOOLONG;
        return TTY_ELEV_GUARD_NOT_ELIGIBLE;
    }
    int dirfd = -1;
    TtyElevGuard g = trusted_dir_open(dir, false, &dirfd, out_errno);
    if (g != TTY_ELEV_GUARD_OK) return g;

    struct stat st;
    if (fstatat(dirfd, leaf, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        int e = errno;
        close(dirfd);
        if (out_errno) *out_errno = (uint32_t)e;
        if (e == ENOENT || e == ENOTDIR || e == EACCES || e == EPERM
            || e == ELOOP)
            return TTY_ELEV_GUARD_NOT_ELIGIBLE;
        return TTY_ELEV_GUARD_ERROR;
    }
    TtyFileIdent id;
    ident_from_stat(&st, &id);
    g = basic_ident_checks(&id);
    if (g != TTY_ELEV_GUARD_OK) {
        close(dirfd);
        return g;
    }

    int basefd = openat(dirfd, leaf, O_RDONLY | O_NOFOLLOW | O_NONBLOCK
                                     | O_CLOEXEC);
    if (basefd >= 0) {
        struct stat fst;
        if (fstat(basefd, &fst) != 0) {
            int e = errno;
            if (out_errno) *out_errno = (uint32_t)e;
            close(basefd);
            close(dirfd);
            return TTY_ELEV_GUARD_ERROR;
        }
        TtyFileIdent fid;
        ident_from_stat(&fst, &fid);
        if (!tty_file_ident_equal(&id, &fid)) {
            close(basefd);
            close(dirfd);
            if (out_errno) *out_errno = (uint32_t)ESTALE;
            return TTY_ELEV_GUARD_NOT_ELIGIBLE;
        }
        g = basic_ident_checks(&fid);
        if (g == TTY_ELEV_GUARD_OK)
            g = fd_extra_checks(basefd, NULL, out_errno);
        close(basefd);
        if (g != TTY_ELEV_GUARD_OK) {
            close(dirfd);
            return g;
        }
        id = fid;
    } else if (errno == EACCES || errno == EPERM) {
        uint32_t e = 0;
        if (!fs_path_is_readonly(canon, &e)) {
            close(dirfd);
            if (out_errno) *out_errno = e;
            return e == EROFS ? TTY_ELEV_GUARD_READONLY_FS
                              : TTY_ELEV_GUARD_ERROR;
        }
    } else {
        int e = errno;
        close(dirfd);
        if (out_errno) *out_errno = (uint32_t)e;
        if (e == ELOOP) return TTY_ELEV_GUARD_NOT_REGULAR;
        if (e == ENOENT || e == ENOTDIR) return TTY_ELEV_GUARD_NOT_ELIGIBLE;
        return TTY_ELEV_GUARD_ERROR;
    }
    close(dirfd);
    if (out_ident) *out_ident = id;
    return TTY_ELEV_GUARD_OK;
}

TtyElevGuard tty_file_elev_preflight(const char *path, char *out_canon,
                                     size_t canon_cap, TtyFileIdent *out_ident,
                                     uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    if (out_canon && canon_cap) out_canon[0] = 0;
    char *abs = realpath(path, NULL);
    if (!abs) {
        int e = errno;
        if (out_errno) *out_errno = (uint32_t)e;
        if (e == ENOENT || e == ENOTDIR || e == EACCES || e == EPERM
            || e == ELOOP)
            return TTY_ELEV_GUARD_NOT_ELIGIBLE;
        return TTY_ELEV_GUARD_ERROR;
    }
    size_t n = strlen(abs);
    if (n >= 4096) {
        free(abs);
        if (out_errno) *out_errno = (uint32_t)ENAMETOOLONG;
        return TTY_ELEV_GUARD_ERROR;
    }
    if (out_canon && canon_cap) {
        if (n >= canon_cap) {
            free(abs);
            if (out_errno) *out_errno = (uint32_t)ENAMETOOLONG;
            return TTY_ELEV_GUARD_ERROR;
        }
        memcpy(out_canon, abs, n + 1);
    }
    char canon[4096];
    memcpy(canon, abs, n + 1);
    free(abs);
    return guard_canon_impl(canon, out_ident, out_errno);
}

TtyElevGuard tty_file_elev_check_path(const char *canon, TtyFileIdent *out_ident,
                                      uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    if (!canon || canon[0] != '/')
        return TTY_ELEV_GUARD_NOT_ELIGIBLE;
    return guard_canon_impl(canon, out_ident, out_errno);
}

TtyElevGuard tty_file_elev_open_target(const char *canon, int *out_dirfd,
                                       int *out_basefd, char *out_leaf,
                                       size_t leaf_cap, TtyFileIdent *out_ident,
                                       uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    *out_dirfd = -1;
    *out_basefd = -1;
    if (out_leaf && leaf_cap) out_leaf[0] = 0;
    char dir[4096];
    char leaf[256];
    if (!canon_split(canon, dir, sizeof dir, leaf, sizeof leaf)) {
        if (out_errno) *out_errno = (uint32_t)ENAMETOOLONG;
        return TTY_ELEV_GUARD_NOT_ELIGIBLE;
    }
    int dirfd = -1;
    TtyElevGuard g = trusted_dir_open(dir, true, &dirfd, out_errno);
    if (g != TTY_ELEV_GUARD_OK) return g;

    struct stat lst;
    if (fstatat(dirfd, leaf, &lst, AT_SYMLINK_NOFOLLOW) != 0) {
        int e = errno;
        close(dirfd);
        if (out_errno) *out_errno = (uint32_t)e;
        return (e == ENOENT || e == ENOTDIR || e == EACCES || e == EPERM)
                   ? TTY_ELEV_GUARD_NOT_ELIGIBLE
                   : TTY_ELEV_GUARD_ERROR;
    }
    if (!S_ISREG(lst.st_mode)) {
        close(dirfd);
        return TTY_ELEV_GUARD_NOT_REGULAR;
    }
    int basefd = openat(dirfd, leaf, O_RDONLY | O_NOFOLLOW | O_NONBLOCK
                                     | O_CLOEXEC);
    if (basefd < 0) {
        int e = errno;
        close(dirfd);
        if (out_errno) *out_errno = (uint32_t)e;
        if (e == EACCES || e == EPERM || e == ENOENT)
            return TTY_ELEV_GUARD_NOT_ELIGIBLE;
        if (e == ELOOP) return TTY_ELEV_GUARD_NOT_REGULAR;
        return TTY_ELEV_GUARD_ERROR;
    }
    struct stat st;
    if (fstat(basefd, &st) != 0) {
        int e = errno;
        close(basefd);
        close(dirfd);
        if (out_errno) *out_errno = (uint32_t)e;
        return TTY_ELEV_GUARD_ERROR;
    }
    TtyFileIdent id;
    ident_from_stat(&st, &id);
    *out_dirfd = dirfd;
    *out_basefd = basefd;
    if (out_leaf) snprintf(out_leaf, leaf_cap, "%s", leaf);
    if (out_ident) *out_ident = id;
    return TTY_ELEV_GUARD_OK;
}

TtyElevGuard tty_file_elev_guard_target(int base_fd, const TtyFileIdent *id,
                                        uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    TtyElevGuard g = basic_ident_checks(id);
    if (g != TTY_ELEV_GUARD_OK) return g;
    return fd_extra_checks(base_fd, NULL, out_errno);
}

bool tty_file_elev_revalidate(int dir_fd, int base_fd, const char *leaf,
                              const TtyFileIdent *baseline,
                              uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    struct stat st;
    if (fstatat(dir_fd, leaf, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        int e = errno;
        if (out_errno)
            *out_errno = (e == ENOENT || e == ENOTDIR || e == ELOOP)
                             ? (uint32_t)ESTALE
                             : (uint32_t)e;
        return false;
    }
    TtyFileIdent id;
    ident_from_stat(&st, &id);
    if (!tty_file_ident_equal(&id, baseline)) {
        if (out_errno) *out_errno = (uint32_t)ESTALE;
        return false;
    }
    if (fstat(base_fd, &st) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    ident_from_stat(&st, &id);
    if (!tty_file_ident_equal(&id, baseline)) {
        if (out_errno) *out_errno = (uint32_t)ESTALE;
        return false;
    }
    return true;
}

static bool elev_random(void *buf, size_t len)
{
    uint8_t *p = (uint8_t *)buf;
    size_t left = len;
    while (left) {
        ssize_t n = getrandom(p, left, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) continue;
        p += n;
        left -= (size_t)n;
    }
    return true;
}

static bool write_all_fd(int fd, const uint8_t *bytes, size_t len,
                         uint32_t *out_errno)
{
    size_t put = 0;
    while (put < len) {
        ssize_t n = write(fd, bytes + put, len - put);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (out_errno) *out_errno = (uint32_t)errno;
            return false;
        }
        if (n == 0) {
            if (out_errno) *out_errno = (uint32_t)EIO;
            return false;
        }
        put += (size_t)n;
    }
    return true;
}

static bool xattr_names_equal_sets(const char *a, size_t alen,
                                   const char *b, size_t blen)
{
    size_t pos = 0;
    while (pos < alen) {
        size_t sl = strnlen(a + pos, alen - pos);
        if (sl == alen - pos) return false;
        if (!xattr_name_in(b, blen, a + pos)) return false;
        pos += sl + 1;
    }
    pos = 0;
    while (pos < blen) {
        size_t sl = strnlen(b + pos, blen - pos);
        if (sl == blen - pos) return false;
        if (!xattr_name_in(a, alen, b + pos)) return false;
        pos += sl + 1;
    }
    return true;
}

static bool elev_copy_xattrs(int base_fd, int temp_fd, uint32_t *out_errno)
{
    char *bnames = NULL, *tnames = NULL;
    size_t blen = 0, tlen = 0;
    bool bsup = false, tsup = false;
    if (!xattr_list_alloc(base_fd, &bnames, &blen, &bsup, out_errno))
        return false;
    if (!bsup) {
        free(bnames);
        return true;
    }
    size_t pos = 0;
    while (pos < blen) {
        size_t sl = strnlen(bnames + pos, blen - pos);
        if (sl == blen - pos) {
            free(bnames);
            if (out_errno) *out_errno = (uint32_t)EIO;
            return false;
        }
        const char *name = bnames + pos;
        uint8_t *val = NULL;
        size_t vlen = 0;
        if (!xattr_get_alloc(base_fd, name, &val, &vlen, out_errno)) {
            free(bnames);
            return false;
        }
        if (fsetxattr(temp_fd, name, val, vlen, 0) != 0) {
            int e = errno;
            tty_secure_zero(val, vlen);
            free(val);
            free(bnames);
            if (out_errno) *out_errno = (uint32_t)e;
            return false;
        }
        tty_secure_zero(val, vlen);
        free(val);
        pos += sl + 1;
    }
    if (!xattr_list_alloc(temp_fd, &tnames, &tlen, &tsup, out_errno)) {
        free(bnames);
        return false;
    }
    if (!tsup) {
        free(tnames);
        free(bnames);
        if (out_errno) *out_errno = (uint32_t)EOPNOTSUPP;
        return false;
    }
    pos = 0;
    while (pos < tlen) {
        size_t sl = strnlen(tnames + pos, tlen - pos);
        if (sl == tlen - pos) {
            free(tnames);
            free(bnames);
            if (out_errno) *out_errno = (uint32_t)EIO;
            return false;
        }
        const char *name = tnames + pos;
        if (!xattr_name_in(bnames, blen, name)) {
            if (fremovexattr(temp_fd, name) != 0 && errno != ENODATA) {
                int e = errno;
                free(tnames);
                free(bnames);
                if (out_errno) *out_errno = (uint32_t)e;
                return false;
            }
        }
        pos += sl + 1;
    }
    free(tnames);
    tnames = NULL;
    tlen = 0;
    if (!xattr_list_alloc(temp_fd, &tnames, &tlen, &tsup, out_errno)) {
        free(bnames);
        return false;
    }
    if (!tsup) {
        free(tnames);
        free(bnames);
        if (out_errno) *out_errno = (uint32_t)EOPNOTSUPP;
        return false;
    }
    /* verify the exact sets and values */
    if (!xattr_names_equal_sets(bnames, blen, tnames, tlen)) {
        free(tnames);
        free(bnames);
        if (out_errno) *out_errno = (uint32_t)EIO;
        return false;
    }
    pos = 0;
    while (pos < blen) {
        size_t sl = strnlen(bnames + pos, blen - pos);
        const char *name = bnames + pos;
        uint8_t *bv = NULL, *tv = NULL;
        size_t bvlen = 0, tvlen = 0;
        bool ok = xattr_get_alloc(base_fd, name, &bv, &bvlen, out_errno)
               && xattr_get_alloc(temp_fd, name, &tv, &tvlen, out_errno);
        if (ok && (bvlen != tvlen || (bvlen && memcmp(bv, tv, bvlen) != 0)))
            ok = false;
        if (bv) { tty_secure_zero(bv, bvlen); free(bv); }
        if (tv) { tty_secure_zero(tv, tvlen); free(tv); }
        if (!ok) {
            if (out_errno && *out_errno == 0) *out_errno = (uint32_t)EIO;
            free(tnames);
            free(bnames);
            return false;
        }
        pos += sl + 1;
    }
    free(tnames);
    free(bnames);
    return true;
}

bool tty_file_elev_copy_xattrs(int base_fd, int temp_fd, uint32_t *out_errno)
{
    return elev_copy_xattrs(base_fd, temp_fd, out_errno);
}

TtyElevWriteResult tty_file_elev_write(int dir_fd, int base_fd,
                                       const char *leaf,
                                       const TtyFileIdent *baseline,
                                       const uint8_t *bytes, size_t len,
                                       const uint8_t sha[32],
                                       TtyFileIdent *out_final,
                                       uint8_t out_sha[32],
                                       uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    if (out_final) memset(out_final, 0, sizeof *out_final);
    if (out_sha) memset(out_sha, 0, 32);
    uint32_t e = 0;
    if (!tty_file_elev_revalidate(dir_fd, base_fd, leaf, baseline, &e)) {
        if (out_errno) *out_errno = e ? e : (uint32_t)ESTALE;
        return TTY_ELEV_WRITE_CHANGED;
    }

    char tmp[64] = { 0 };
    int tfd = -1;
    bool created = false;
    for (int attempt = 0; attempt < 16; attempt++) {
        uint8_t rnd[12];
        if (!elev_random(rnd, sizeof rnd)) {
            e = (uint32_t)errno;
            break;
        }
        char hex[25];
        static const char digits[] = "0123456789abcdef";
        for (size_t i = 0; i < sizeof rnd; i++) {
            hex[i * 2] = digits[rnd[i] >> 4];
            hex[i * 2 + 1] = digits[rnd[i] & 0x0f];
        }
        hex[24] = 0;
        tty_secure_zero(rnd, sizeof rnd);
        snprintf(tmp, sizeof tmp, ".bred4-elev-%s", hex);
        tfd = openat(dir_fd, tmp, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW
                                    | O_CLOEXEC, 0600);
        if (tfd >= 0) {
            created = true;
            break;
        }
        if (errno == EEXIST) continue;
        e = (uint32_t)errno;
        break;
    }
    if (!created) {
        if (out_errno) *out_errno = e ? e : (uint32_t)EEXIST;
        return TTY_ELEV_WRITE_FAILED;
    }

    TtyElevWriteResult res = TTY_ELEV_WRITE_FAILED;
    bool renamed = false;
    if (fchmod(tfd, 0600) != 0) {
        e = (uint32_t)errno;
        goto done;
    }
    if (!write_all_fd(tfd, bytes, len, &e)) goto done;
    if (fsync(tfd) != 0) {
        e = (uint32_t)errno;
        goto done;
    }
    uint8_t check[32];
    if (!tty_sha256_fd(tfd, check, &e)) goto done;
    if (memcmp(check, sha, 32) != 0) {
        tty_secure_zero(check, sizeof check);
        e = (uint32_t)EIO;
        res = TTY_ELEV_WRITE_VERIFY_FAILED;
        goto done;
    }
    tty_secure_zero(check, sizeof check);
    if (fchown(tfd, (uid_t)baseline->uid, (gid_t)baseline->gid) != 0) {
        e = (uint32_t)errno;
        goto done;
    }
    if (fchmod(tfd, (mode_t)(baseline->mode & 0777u)) != 0) {
        e = (uint32_t)errno;
        goto done;
    }
    if (!elev_copy_xattrs(base_fd, tfd, &e)) goto done;

    struct stat tst;
    if (fstat(tfd, &tst) != 0) {
        e = (uint32_t)errno;
        goto done;
    }
    if (!S_ISREG(tst.st_mode) || (uint64_t)tst.st_size != (uint64_t)len
        || (uint32_t)tst.st_uid != baseline->uid
        || (uint32_t)tst.st_gid != baseline->gid
        || (uint32_t)(tst.st_mode & 07777u)
               != (baseline->mode & 07777u)) {
        e = (uint32_t)EIO;
        goto done;
    }
    if (fsync(tfd) != 0) {
        e = (uint32_t)errno;
        goto done;
    }
    if (!tty_file_elev_revalidate(dir_fd, base_fd, leaf, baseline, &e)) {
        res = TTY_ELEV_WRITE_CHANGED;
        if (!e) e = (uint32_t)ESTALE;
        goto done;
    }
    if (renameat(dir_fd, tmp, dir_fd, leaf) != 0) {
        e = (uint32_t)errno;
        goto done;
    }
    renamed = true;

    uint32_t dur_err = 0;
    if (fsync(dir_fd) != 0) dur_err = (uint32_t)errno;
    if (fstat(tfd, &tst) != 0) {
        e = (uint32_t)errno;
        res = TTY_ELEV_WRITE_NOT_DURABLE;
        goto done;
    }
    TtyFileIdent fin;
    ident_from_stat(&tst, &fin);
    uint8_t fsha[32];
    if (!tty_sha256_fd(tfd, fsha, &e)) {
        res = TTY_ELEV_WRITE_NOT_DURABLE;
        goto done;
    }
    if (out_final) *out_final = fin;
    if (out_sha) memcpy(out_sha, fsha, 32);
    if (dur_err) {
        e = dur_err;
        res = TTY_ELEV_WRITE_NOT_DURABLE;
    } else {
        res = TTY_ELEV_WRITE_OK;
    }

done:
    if (tfd >= 0) close(tfd);
    if (created && !renamed) unlinkat(dir_fd, tmp, 0);
    if (out_errno) *out_errno = e;
    return res;
}

TtyElevReadback tty_file_elev_readback(const char *canon,
                                       const uint8_t *bytes, size_t len,
                                       const TtyFileIdent *final_ident,
                                       uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    struct stat st;
    if (lstat(canon, &st) != 0) {
        int e = errno;
        if (out_errno) *out_errno = (uint32_t)e;
        if (e == EACCES || e == EPERM)
            return TTY_ELEV_RB_UNVERIFIED_NO_STAT;
        if (e == ENOENT || e == ENOTDIR || e == ELOOP)
            return TTY_ELEV_RB_MISMATCH;
        return TTY_ELEV_RB_ERROR;
    }
    TtyFileIdent id;
    ident_from_stat(&st, &id);
    if (!tty_file_ident_equal(&id, final_ident)) {
        if (out_errno) *out_errno = (uint32_t)ESTALE;
        return TTY_ELEV_RB_MISMATCH;
    }
    int fd = open(canon, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        int e = errno;
        if (out_errno) *out_errno = (uint32_t)e;
        if (e == EACCES || e == EPERM) return TTY_ELEV_RB_UNVERIFIED_STAT;
        if (e == ENOENT || e == ELOOP) return TTY_ELEV_RB_MISMATCH;
        return TTY_ELEV_RB_ERROR;
    }
    struct stat fst;
    if (fstat(fd, &fst) != 0) {
        int e = errno;
        close(fd);
        if (out_errno) *out_errno = (uint32_t)e;
        return TTY_ELEV_RB_ERROR;
    }
    TtyFileIdent fid;
    ident_from_stat(&fst, &fid);
    if (!tty_file_ident_equal(&fid, final_ident)) {
        close(fd);
        if (out_errno) *out_errno = (uint32_t)ESTALE;
        return TTY_ELEV_RB_MISMATCH;
    }
    uint8_t buf[65536];
    size_t got = 0;
    while (got < len) {
        size_t want = len - got;
        if (want > sizeof buf) want = sizeof buf;
        ssize_t n = read(fd, buf, want);
        if (n < 0) {
            if (errno == EINTR) continue;
            int e = errno;
            close(fd);
            if (out_errno) *out_errno = (uint32_t)e;
            return TTY_ELEV_RB_ERROR;
        }
        if (n == 0 || memcmp(buf, bytes + got, (size_t)n) != 0) {
            close(fd);
            if (out_errno) *out_errno = (uint32_t)ESTALE;
            return TTY_ELEV_RB_MISMATCH;
        }
        got += (size_t)n;
    }
    uint8_t extra = 0;
    for (;;) {
        ssize_t n = read(fd, &extra, 1);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            int e = errno;
            close(fd);
            if (out_errno) *out_errno = (uint32_t)e;
            return TTY_ELEV_RB_ERROR;
        }
        if (n > 0) {
            close(fd);
            if (out_errno) *out_errno = (uint32_t)ESTALE;
            return TTY_ELEV_RB_MISMATCH;
        }
        break;
    }
    close(fd);
    return TTY_ELEV_RB_MATCH;
}

bool tty_file_elev_socket_create(char *out_dir, size_t dir_cap,
                                 char *out_sock, size_t sock_cap,
                                 uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    if (dir_cap) out_dir[0] = 0;
    if (sock_cap) out_sock[0] = 0;
    const char *xdg = getenv("XDG_RUNTIME_DIR");
    bool use_xdg = false;
    if (xdg && xdg[0]) {
        struct stat st;
        if (stat(xdg, &st) == 0 && S_ISDIR(st.st_mode)
            && st.st_uid == geteuid() && (st.st_mode & 0777) == 0700)
            use_xdg = true;
    }
    for (int attempt = 0; attempt < 2; attempt++) {
        char tmpl[1200];
        if (use_xdg)
            snprintf(tmpl, sizeof tmpl, "%s/bred4-elevate-XXXXXX", xdg);
        else
            snprintf(tmpl, sizeof tmpl, "/tmp/bred4-elevate-XXXXXX");
        if (!mkdtemp(tmpl)) {
            if (out_errno) *out_errno = (uint32_t)errno;
            return false;
        }
        if (chmod(tmpl, 0700) != 0) {
            int e = errno;
            rmdir(tmpl);
            if (out_errno) *out_errno = (uint32_t)e;
            return false;
        }
        char sock[1200];
        int n = snprintf(sock, sizeof sock, "%s/s", tmpl);
        if (n <= 0 || (size_t)n >= sizeof sock || (size_t)n > 107
            || strlen(tmpl) >= dir_cap || (size_t)n >= sock_cap) {
            rmdir(tmpl);
            if (use_xdg) {
                use_xdg = false;
                continue;
            }
            if (out_errno) *out_errno = (uint32_t)ENAMETOOLONG;
            return false;
        }
        snprintf(out_dir, dir_cap, "%s", tmpl);
        snprintf(out_sock, sock_cap, "%s", sock);
        return true;
    }
    if (out_errno) *out_errno = (uint32_t)ENAMETOOLONG;
    return false;
}

bool tty_file_elev_socket_chmod(const char *sock, uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    if (chmod(sock, 0600) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    return true;
}

bool tty_file_elev_socket_verify(const char *sock, uint32_t *out_owner,
                                 uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    if (out_owner) *out_owner = 0;
    if (!sock || sock[0] != '/') {
        if (out_errno) *out_errno = (uint32_t)EINVAL;
        return false;
    }
    const char *slash = strrchr(sock, '/');
    if (!slash || slash == sock || !slash[1]) {
        if (out_errno) *out_errno = (uint32_t)EINVAL;
        return false;
    }
    if (strchr(slash + 1, '/') || strlen(slash + 1) > 255) {
        if (out_errno) *out_errno = (uint32_t)EINVAL;
        return false;
    }
    size_t dlen = (size_t)(slash - sock);
    char dir[1200];
    if (dlen >= sizeof dir) {
        if (out_errno) *out_errno = (uint32_t)ENAMETOOLONG;
        return false;
    }
    memcpy(dir, sock, dlen);
    dir[dlen] = 0;

    int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dfd < 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    struct stat dst;
    if (fstat(dfd, &dst) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        close(dfd);
        return false;
    }
    if (!S_ISDIR(dst.st_mode) || (dst.st_mode & 0777u) != 0700) {
        if (out_errno) *out_errno = (uint32_t)EPERM;
        close(dfd);
        return false;
    }
    struct stat sst;
    if (fstatat(dfd, slash + 1, &sst, AT_SYMLINK_NOFOLLOW) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        close(dfd);
        return false;
    }
    if (!S_ISSOCK(sst.st_mode) || sst.st_uid != dst.st_uid
        || (sst.st_mode & 0777u) != 0600) {
        if (out_errno) *out_errno = (uint32_t)EPERM;
        close(dfd);
        return false;
    }
    if (out_owner) *out_owner = (uint32_t)dst.st_uid;
    close(dfd);
    return true;
}

void tty_file_elev_socket_cleanup(const char *dir, const char *sock)
{
    if (!dir || !dir[0] || !sock || !sock[0]) return;
    size_t dlen = strlen(dir);
    if (strncmp(sock, dir, dlen) != 0 || sock[dlen] != '/'
        || !sock[dlen + 1])
        return;
    const char *leaf = sock + dlen + 1;
    if (strchr(leaf, '/') || strlen(leaf) > 255) return;
    int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dfd < 0) return;
    struct stat st;
    if (fstat(dfd, &st) != 0 || !S_ISDIR(st.st_mode)
        || st.st_uid != geteuid() || (st.st_mode & 0777u) != 0700) {
        close(dfd);
        return;
    }
    (void)unlinkat(dfd, leaf, 0);
    close(dfd);
    (void)rmdir(dir);
}

int tty_file_open_tty(uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    int fd = open("/dev/tty", O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (fd < 0 && out_errno) *out_errno = (uint32_t)errno;
    return fd;
}

bool tty_file_tty_available(void)
{
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) return false;
    int fd = tty_file_open_tty(NULL);
    if (fd < 0) return false;
    close(fd);
    return true;
}

bool tty_file_self_exe(char *out, size_t cap, uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    if (cap < 2) {
        if (out_errno) *out_errno = (uint32_t)ENAMETOOLONG;
        return false;
    }
    ssize_t n = readlink("/proc/self/exe", out, cap - 1);
    if (n < 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    if ((size_t)n >= cap - 1) {
        if (out_errno) *out_errno = (uint32_t)ENAMETOOLONG;
        return false;
    }
    out[n] = 0;
    static const char k_deleted[] = " (deleted)";
    size_t dlen = sizeof k_deleted - 1;
    if ((size_t)n >= dlen && strcmp(out + (size_t)n - dlen, k_deleted) == 0) {
        if (out_errno) *out_errno = (uint32_t)ESTALE;
        out[0] = 0;
        return false;
    }
    return true;
}

static uint16_t acl_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)p[1] << 8);
}

static uint32_t acl_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16
         | (uint32_t)p[3] << 24;
}

bool tty_file_acl_has_write(const uint8_t *acl, size_t len)
{
    /* POSIX ACL xattr: u32 version=2, then (u16 tag, u16 perm, u32 id). */
    if (!acl || len < 4 || (len - 4) % 8 != 0) return true;
    if (acl_u32(acl) != 2) return true;
    uint16_t mask = 0;
    bool have_mask = false;
    for (size_t off = 4; off < len; off += 8) {
        uint16_t tag = acl_u16(acl + off);
        uint16_t perm = acl_u16(acl + off + 2);
        if (tag == 0x10) { mask = perm; have_mask = true; }
        else if (tag != 0x01 && tag != 0x02 && tag != 0x04 && tag != 0x08
                 && tag != 0x20)
            return true;
    }
    for (size_t off = 4; off < len; off += 8) {
        uint16_t tag = acl_u16(acl + off);
        uint16_t perm = acl_u16(acl + off + 2);
        if (tag == 0x01 || tag == 0x10) continue;  /* owner/root or mask */
        uint16_t eff = (tag == 0x20 || !have_mask) ? perm
                                                   : (uint16_t)(perm & mask);
        if (eff & 2u) return true;
    }
    return false;
}

static bool path_acl_has_write(const char *path, bool *out_write,
                               uint32_t *out_errno)
{
    *out_write = false;
    ssize_t n = lgetxattr(path, "system.posix_acl_access", NULL, 0);
    if (n < 0) {
        if (errno == ENODATA || errno == ENOTSUP || errno == EOPNOTSUPP)
            return true;
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    if (n == 0) return true;
    uint8_t *buf = (uint8_t *)malloc((size_t)n);
    if (!buf) {
        if (out_errno) *out_errno = (uint32_t)ENOMEM;
        return false;
    }
    ssize_t got = lgetxattr(path, "system.posix_acl_access", buf, (size_t)n);
    if (got < 0) {
        uint32_t e = (uint32_t)errno;
        free(buf);
        if (out_errno) *out_errno = e;
        return false;
    }
    *out_write = tty_file_acl_has_write(buf, (size_t)got);
    free(buf);
    return true;
}

static bool path_component_trusted(const char *path, bool final,
                                   uint32_t *out_errno)
{
    struct stat st;
    if (lstat(path, &st) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    if (st.st_uid != 0 || (st.st_mode & 0022) != 0
        || (final ? (!S_ISREG(st.st_mode) || (st.st_mode & 0111) == 0)
                  : !S_ISDIR(st.st_mode))) {
        if (out_errno) *out_errno = (uint32_t)EPERM;
        return false;
    }
    bool write_acl = false;
    uint32_t e = 0;
    if (!path_acl_has_write(path, &write_acl, &e)) {
        if (out_errno) *out_errno = e;
        return false;
    }
    if (write_acl) {
        if (out_errno) *out_errno = (uint32_t)EPERM;
        return false;
    }
    return true;
}

bool tty_file_exec_path_trusted(const char *path, char *out, size_t cap,
                                uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    if (out && cap) out[0] = 0;
    if (!path || !path[0]) {
        if (out_errno) *out_errno = (uint32_t)EINVAL;
        return false;
    }
    char *abs = realpath(path, NULL);
    if (!abs) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    size_t len = strlen(abs);
    if (len == 0 || len >= 4096 || (out && len >= cap)) {
        free(abs);
        if (out_errno) *out_errno = (uint32_t)ENAMETOOLONG;
        return false;
    }
    if (!path_component_trusted("/", false, out_errno)) {
        free(abs);
        return false;
    }
    char prefix[4096];
    for (size_t i = 1; i <= len; i++) {
        if (abs[i] != '/' && abs[i] != '\0') continue;
        memcpy(prefix, abs, i);
        prefix[i] = 0;
        if (!path_component_trusted(prefix, i == len, out_errno)) {
            free(abs);
            return false;
        }
    }
    if (out) memcpy(out, abs, len + 1);
    free(abs);
    return true;
}

bool tty_file_self_exe_trusted(char *out, size_t cap, uint32_t *out_errno)
{
    char exe[4096];
    uint32_t e = 0;
    if (!tty_file_self_exe(exe, sizeof exe, &e)) {
        if (out_errno) *out_errno = e;
        if (out && cap) out[0] = 0;
        return false;
    }
    return tty_file_exec_path_trusted(exe, out, cap, out_errno);
}

bool tty_file_validate_sudo(const char *path, uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    struct stat st;
    if (stat(path, &st) != 0) {
        if (out_errno) *out_errno = (uint32_t)errno;
        return false;
    }
    if (!S_ISREG(st.st_mode) || st.st_uid != 0
        || (st.st_mode & S_ISUID) == 0 || (st.st_mode & 0022) != 0) {
        if (out_errno) *out_errno = (uint32_t)EPERM;
        return false;
    }
    return true;
}

#else /* !__linux__ */

TtyElevGuard tty_file_elev_preflight(const char *path, char *out_canon,
                                     size_t canon_cap, TtyFileIdent *out_ident,
                                     uint32_t *out_errno)
{
    (void)path; (void)out_canon; (void)canon_cap; (void)out_ident;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return TTY_ELEV_GUARD_ERROR;
}

TtyElevGuard tty_file_elev_check_path(const char *canon, TtyFileIdent *out_ident,
                                      uint32_t *out_errno)
{
    (void)canon; (void)out_ident;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return TTY_ELEV_GUARD_ERROR;
}

TtyElevGuard tty_file_elev_open_target(const char *canon, int *out_dirfd,
                                       int *out_basefd, char *out_leaf,
                                       size_t leaf_cap, TtyFileIdent *out_ident,
                                       uint32_t *out_errno)
{
    (void)canon; (void)out_leaf; (void)leaf_cap; (void)out_ident;
    if (out_dirfd) *out_dirfd = -1;
    if (out_basefd) *out_basefd = -1;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return TTY_ELEV_GUARD_ERROR;
}

TtyElevGuard tty_file_elev_guard_target(int base_fd, const TtyFileIdent *id,
                                        uint32_t *out_errno)
{
    (void)base_fd; (void)id;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return TTY_ELEV_GUARD_ERROR;
}

bool tty_file_elev_revalidate(int dir_fd, int base_fd, const char *leaf,
                              const TtyFileIdent *baseline,
                              uint32_t *out_errno)
{
    (void)dir_fd; (void)base_fd; (void)leaf; (void)baseline;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return false;
}

TtyElevWriteResult tty_file_elev_write(int dir_fd, int base_fd,
                                       const char *leaf,
                                       const TtyFileIdent *baseline,
                                       const uint8_t *bytes, size_t len,
                                       const uint8_t sha[32],
                                       TtyFileIdent *out_final,
                                       uint8_t out_sha[32],
                                       uint32_t *out_errno)
{
    (void)dir_fd; (void)base_fd; (void)leaf; (void)baseline; (void)bytes;
    (void)len; (void)sha; (void)out_final; (void)out_sha;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return TTY_ELEV_WRITE_FAILED;
}

bool tty_file_elev_copy_xattrs(int base_fd, int temp_fd, uint32_t *out_errno)
{
    (void)base_fd; (void)temp_fd;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return false;
}

TtyElevReadback tty_file_elev_readback(const char *canon,
                                       const uint8_t *bytes, size_t len,
                                       const TtyFileIdent *final_ident,
                                       uint32_t *out_errno)
{
    (void)canon; (void)bytes; (void)len; (void)final_ident;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return TTY_ELEV_RB_ERROR;
}

bool tty_file_elev_socket_create(char *out_dir, size_t dir_cap,
                                 char *out_sock, size_t sock_cap,
                                 uint32_t *out_errno)
{
    (void)out_dir; (void)dir_cap; (void)out_sock; (void)sock_cap;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return false;
}

bool tty_file_elev_socket_chmod(const char *sock, uint32_t *out_errno)
{
    (void)sock;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return false;
}

bool tty_file_elev_socket_verify(const char *sock, uint32_t *out_owner,
                                 uint32_t *out_errno)
{
    (void)sock; (void)out_owner;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return false;
}

void tty_file_elev_socket_cleanup(const char *dir, const char *sock)
{
    (void)dir; (void)sock;
}

int tty_file_open_tty(uint32_t *out_errno)
{
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return -1;
}

bool tty_file_tty_available(void)
{
    return false;
}

bool tty_file_self_exe(char *out, size_t cap, uint32_t *out_errno)
{
    (void)out; (void)cap;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return false;
}

bool tty_file_self_exe_trusted(char *out, size_t cap, uint32_t *out_errno)
{
    (void)out; (void)cap;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return false;
}

bool tty_file_exec_path_trusted(const char *path, char *out, size_t cap,
                                uint32_t *out_errno)
{
    (void)path; (void)out; (void)cap;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return false;
}

bool tty_file_acl_has_write(const uint8_t *acl, size_t len)
{
    (void)acl; (void)len;
    return true;
}

bool tty_file_validate_sudo(const char *path, uint32_t *out_errno)
{
    (void)path;
    if (out_errno) *out_errno = (uint32_t)ENOSYS;
    return false;
}

#endif
