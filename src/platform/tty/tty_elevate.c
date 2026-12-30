#if defined(__linux__)
#define _GNU_SOURCE
#endif
#include "tty_elevate.h"
#include "tty_diag.h"
#include "tty_sha256.h"
#include "tty_signal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__linux__)
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#endif

_Static_assert(sizeof(TtyElevReqHdr) == 140, "request header wire size");
_Static_assert(sizeof(TtyElevRespHdr) == 168, "response header wire size");

static TtyElevBackend g_backend;
static bool g_have_backend;

void tty_elevate_set_backend(const TtyElevBackend *backend)
{
    if (backend) {
        g_backend = *backend;
        g_have_backend = true;
    } else {
        memset(&g_backend, 0, sizeof g_backend);
        g_have_backend = false;
    }
}

const char *tty_elevate_pre_message(TtyElevPre pre)
{
    switch (pre) {
    case TTY_ELEV_PRE_HARDLINK:
        return "Cannot save elevated: file has multiple hard links";
    case TTY_ELEV_PRE_SPECIAL:
        return "Cannot save elevated: file has special mode bits or security attributes";
    case TTY_ELEV_PRE_READONLY_MODE:
        return "Cannot save elevated: file is read-only";
    case TTY_ELEV_PRE_READONLY_FS:
        return "Cannot save elevated: file system is read-only";
    case TTY_ELEV_PRE_IMMUTABLE:
        return "Cannot save elevated: file is immutable";
    case TTY_ELEV_PRE_NOT_REGULAR:
        return "Cannot save elevated: not a regular file";
    case TTY_ELEV_PRE_UNTRUSTED_DIR:
        return "Cannot save elevated: file is in an untrusted directory";
    case TTY_ELEV_PRE_NO_SUDO:
        return "Cannot elevate: sudo is not available";
    case TTY_ELEV_PRE_SELF_DELETED:
        return "Cannot elevate: editor binary was updated on disk, please restart br4";
    case TTY_ELEV_PRE_SELF_UNTRUSTED:
        return "Cannot elevate: br4 must be installed root-owned in a non-writable path";
    case TTY_ELEV_PRE_NO_TTY:
        return "Cannot elevate: no terminal available";
    case TTY_ELEV_PRE_ERROR:
        return "Cannot elevate: path is not usable";
    case TTY_ELEV_PRE_OK:
    case TTY_ELEV_PRE_NOT_ELIGIBLE:
    default:
        return NULL;
    }
}

/* ── little-endian wire codecs ──────────────────────────────────────── */

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void put_u64(uint8_t *p, uint64_t v)
{
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)((v >> (8 * i)) & 0xffu);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16
         | (uint32_t)p[3] << 24;
}

static uint64_t get_u64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = (v << 8) | p[i];
    return v;
}

void tty_elevate_req_hdr_encode(const TtyElevReqHdr *h, uint8_t *out)
{
    uint8_t *p = out;
    put_u32(p, h->magic); p += 4;
    put_u32(p, h->version); p += 4;
    put_u32(p, h->flags); p += 4;
    put_u32(p, h->path_len); p += 4;
    put_u32(p, h->requested_len); p += 4;
    memcpy(p, h->nonce, 16); p += 16;
    put_u64(p, h->payload_len); p += 8;
    memcpy(p, h->payload_sha, 32); p += 32;
    put_u64(p, h->dev); p += 8;
    put_u64(p, h->ino); p += 8;
    put_u64(p, h->size); p += 8;
    put_u64(p, (uint64_t)h->mtime_sec); p += 8;
    put_u64(p, (uint64_t)h->ctime_sec); p += 8;
    put_u32(p, h->mtime_nsec); p += 4;
    put_u32(p, h->ctime_nsec); p += 4;
    put_u32(p, h->mode); p += 4;
    put_u32(p, h->uid); p += 4;
    put_u32(p, h->gid); p += 4;
    put_u32(p, h->nlink); p += 4;
}

bool tty_elevate_req_hdr_decode(const uint8_t *in, TtyElevReqHdr *h)
{
    memset(h, 0, sizeof *h);
    const uint8_t *p = in;
    h->magic = get_u32(p); p += 4;
    h->version = get_u32(p); p += 4;
    h->flags = get_u32(p); p += 4;
    h->path_len = get_u32(p); p += 4;
    h->requested_len = get_u32(p); p += 4;
    memcpy(h->nonce, p, 16); p += 16;
    h->payload_len = get_u64(p); p += 8;
    memcpy(h->payload_sha, p, 32); p += 32;
    h->dev = get_u64(p); p += 8;
    h->ino = get_u64(p); p += 8;
    h->size = get_u64(p); p += 8;
    h->mtime_sec = (int64_t)get_u64(p); p += 8;
    h->ctime_sec = (int64_t)get_u64(p); p += 8;
    h->mtime_nsec = get_u32(p); p += 4;
    h->ctime_nsec = get_u32(p); p += 4;
    h->mode = get_u32(p); p += 4;
    h->uid = get_u32(p); p += 4;
    h->gid = get_u32(p); p += 4;
    h->nlink = get_u32(p); p += 4;
    if (h->magic != TTY_ELEV_REQ_MAGIC || h->version != TTY_ELEV_VERSION)
        return false;
    if (h->flags != 0) return false;
    if (h->path_len == 0 || h->path_len >= TTY_ELEV_MAX_PATH) return false;
    if (h->requested_len >= TTY_ELEV_MAX_PATH) return false;
    if (h->payload_len > TTY_ELEV_MAX_PAYLOAD) return false;
    if (h->mtime_nsec >= 1000000000u || h->ctime_nsec >= 1000000000u)
        return false;
    return true;
}

void tty_elevate_resp_hdr_encode(const TtyElevRespHdr *h, uint8_t *out)
{
    uint8_t *p = out;
    put_u32(p, h->magic); p += 4;
    put_u32(p, h->version); p += 4;
    put_u32(p, h->status); p += 4;
    put_u32(p, h->err_no); p += 4;
    memcpy(p, h->nonce, 16); p += 16;
    put_u64(p, h->payload_size); p += 8;
    memcpy(p, h->payload_sha, 32); p += 32;
    put_u64(p, h->final_size); p += 8;
    memcpy(p, h->final_sha, 32); p += 32;
    put_u64(p, h->dev); p += 8;
    put_u64(p, h->ino); p += 8;
    put_u64(p, (uint64_t)h->mtime_sec); p += 8;
    put_u64(p, (uint64_t)h->ctime_sec); p += 8;
    put_u32(p, h->mtime_nsec); p += 4;
    put_u32(p, h->ctime_nsec); p += 4;
    put_u32(p, h->mode); p += 4;
    put_u32(p, h->uid); p += 4;
    put_u32(p, h->gid); p += 4;
    put_u32(p, h->nlink); p += 4;
}

bool tty_elevate_resp_hdr_decode(const uint8_t *in, TtyElevRespHdr *h)
{
    memset(h, 0, sizeof *h);
    const uint8_t *p = in;
    h->magic = get_u32(p); p += 4;
    h->version = get_u32(p); p += 4;
    h->status = get_u32(p); p += 4;
    h->err_no = get_u32(p); p += 4;
    memcpy(h->nonce, p, 16); p += 16;
    h->payload_size = get_u64(p); p += 8;
    memcpy(h->payload_sha, p, 32); p += 32;
    h->final_size = get_u64(p); p += 8;
    memcpy(h->final_sha, p, 32); p += 32;
    h->dev = get_u64(p); p += 8;
    h->ino = get_u64(p); p += 8;
    h->mtime_sec = (int64_t)get_u64(p); p += 8;
    h->ctime_sec = (int64_t)get_u64(p); p += 8;
    h->mtime_nsec = get_u32(p); p += 4;
    h->ctime_nsec = get_u32(p); p += 4;
    h->mode = get_u32(p); p += 4;
    h->uid = get_u32(p); p += 4;
    h->gid = get_u32(p); p += 4;
    h->nlink = get_u32(p); p += 4;
    if (h->magic != TTY_ELEV_RESP_MAGIC || h->version != TTY_ELEV_VERSION)
        return false;
    if (h->status > TTY_ELEV_STATUS_NOT_DURABLE) return false;
    if (h->mtime_nsec >= 1000000000u || h->ctime_nsec >= 1000000000u)
        return false;
    return true;
}

static bool utf8_valid(const char *s, size_t len)
{
    size_t i = 0;
    while (i < len) {
        uint8_t c = (uint8_t)s[i];
        size_t n;
        uint32_t cp;
        if (c < 0x80) { i++; continue; }
        if (c >= 0xc2 && c <= 0xdf) { n = 2; cp = c & 0x1fu; }
        else if (c >= 0xe0 && c <= 0xef) { n = 3; cp = c & 0x0fu; }
        else if (c >= 0xf0 && c <= 0xf4) { n = 4; cp = c & 0x07u; }
        else return false;
        if (i + n > len) return false;
        for (size_t k = 1; k < n; k++) {
            uint8_t b = (uint8_t)s[i + k];
            if ((b & 0xc0u) != 0x80u) return false;
            cp = (cp << 6) | (b & 0x3fu);
        }
        if (n == 3 && cp < 0x800u) return false;
        if (n == 4 && cp < 0x10000u) return false;
        if (cp >= 0xd800u && cp <= 0xdfffu) return false;
        if (cp > 0x10ffffu) return false;
        i += n;
    }
    return true;
}

static bool validate_paths(const char *path, size_t path_len,
                           const char *requested, size_t req_len)
{
    if (!path || path_len == 0 || path_len >= TTY_ELEV_MAX_PATH) return false;
    if (memchr(path, 0, path_len) != NULL) return false;
    if (path[0] != '/') return false;
    if (!utf8_valid(path, path_len)) return false;
    if (req_len) {
        if (!requested || req_len >= TTY_ELEV_MAX_PATH) return false;
        if (memchr(requested, 0, req_len) != NULL) return false;
        if (!utf8_valid(requested, req_len)) return false;
    }
    return true;
}

bool tty_elevate_req_encode(const TtyElevReqHdr *h, const char *path,
                            const char *requested, const uint8_t *payload,
                            uint8_t **out, size_t *out_len, uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    *out = NULL;
    *out_len = 0;
    if (!h || !path) {
        if (out_errno) *out_errno = (uint32_t)EINVAL;
        return false;
    }
    if (h->magic != TTY_ELEV_REQ_MAGIC || h->version != TTY_ELEV_VERSION
        || h->flags != 0 || h->payload_len > TTY_ELEV_MAX_PAYLOAD
        || h->path_len != strlen(path) || h->path_len >= TTY_ELEV_MAX_PATH
        || (requested ? strlen(requested) : 0) != h->requested_len
        || h->requested_len >= TTY_ELEV_MAX_PATH
        || h->payload_len > (uint64_t)(SIZE_MAX - 1024)) {
        if (out_errno) *out_errno = (uint32_t)EINVAL;
        return false;
    }
    if (!validate_paths(path, h->path_len, requested ? requested : "",
                        h->requested_len)) {
        if (out_errno) *out_errno = (uint32_t)EINVAL;
        return false;
    }
    if (h->payload_len && !payload) {
        if (out_errno) *out_errno = (uint32_t)EINVAL;
        return false;
    }
    size_t total = sizeof(TtyElevReqHdr) + (size_t)h->path_len
                 + (size_t)h->requested_len + (size_t)h->payload_len;
    uint8_t *buf = (uint8_t *)malloc(total);
    if (!buf) {
        if (out_errno) *out_errno = (uint32_t)ENOMEM;
        return false;
    }
    uint8_t *p = buf;
    tty_elevate_req_hdr_encode(h, p); p += sizeof(TtyElevReqHdr);
    memcpy(p, path, h->path_len); p += h->path_len;
    if (h->requested_len) {
        memcpy(p, requested, h->requested_len);
        p += h->requested_len;
    }
    if (h->payload_len) memcpy(p, payload, (size_t)h->payload_len);
    *out = buf;
    *out_len = total;
    return true;
}

bool tty_elevate_req_decode(const uint8_t *buf, size_t len, TtyElevReqHdr *h,
                            char **path, char **requested, uint8_t **payload,
                            size_t *payload_len, uint32_t *out_errno)
{
    if (out_errno) *out_errno = 0;
    if (path) *path = NULL;
    if (requested) *requested = NULL;
    if (payload) *payload = NULL;
    if (payload_len) *payload_len = 0;
    if (!buf || len < sizeof(TtyElevReqHdr)) {
        if (out_errno) *out_errno = (uint32_t)EPROTO;
        return false;
    }
    if (!tty_elevate_req_hdr_decode(buf, h)) {
        if (out_errno) *out_errno = (uint32_t)EPROTO;
        return false;
    }
    if (h->payload_len > (uint64_t)(SIZE_MAX - sizeof(TtyElevReqHdr) - 8192)) {
        if (out_errno) *out_errno = (uint32_t)EOVERFLOW;
        return false;
    }
    size_t need = sizeof(TtyElevReqHdr) + (size_t)h->path_len
                + (size_t)h->requested_len + (size_t)h->payload_len;
    if (len != need) {
        if (out_errno) *out_errno = (uint32_t)EPROTO;
        return false;
    }
    const uint8_t *p = buf + sizeof(TtyElevReqHdr);
    char *pth = (char *)malloc((size_t)h->path_len + 1);
    char *req = (char *)malloc((size_t)h->requested_len + 1);
    uint8_t *pay = NULL;
    if (h->payload_len)
        pay = (uint8_t *)malloc((size_t)h->payload_len);
    if (!pth || !req || (h->payload_len && !pay)) {
        free(pth);
        free(req);
        free(pay);
        if (out_errno) *out_errno = (uint32_t)ENOMEM;
        return false;
    }
    memcpy(pth, p, h->path_len);
    pth[h->path_len] = 0;
    p += h->path_len;
    memcpy(req, p, h->requested_len);
    req[h->requested_len] = 0;
    p += h->requested_len;
    if (h->payload_len) memcpy(pay, p, (size_t)h->payload_len);
    if (!validate_paths(pth, h->path_len, req, h->requested_len)) {
        free(pth);
        free(req);
        free(pay);
        if (out_errno) *out_errno = (uint32_t)EINVAL;
        return false;
    }
    if (path) *path = pth; else free(pth);
    if (requested) *requested = req; else free(req);
    if (payload) *payload = pay; else free(pay);
    if (payload_len) *payload_len = (size_t)h->payload_len;
    return true;
}

#if defined(__linux__)

static void ident_time_split(int64_t ns, int64_t *sec, uint32_t *nsec)
{
    int64_t s = ns / 1000000000LL;
    int64_t n = ns % 1000000000LL;
    if (n < 0) {
        n += 1000000000LL;
        s -= 1;
    }
    *sec = s;
    *nsec = (uint32_t)n;
}

static int64_t ident_time_join(int64_t sec, uint32_t nsec)
{
    return sec * 1000000000LL + (int64_t)nsec;
}

static void ident_to_req(const TtyFileIdent *id, TtyElevReqHdr *h)
{
    h->dev = id->dev;
    h->ino = id->ino;
    h->size = id->size;
    int64_t sec = 0;
    uint32_t nsec = 0;
    ident_time_split(id->mtime_ns, &sec, &nsec);
    h->mtime_sec = sec;
    h->mtime_nsec = nsec;
    ident_time_split(id->ctime_ns, &sec, &nsec);
    h->ctime_sec = sec;
    h->ctime_nsec = nsec;
    h->mode = id->mode;
    h->uid = id->uid;
    h->gid = id->gid;
    h->nlink = id->nlink;
}

static void ident_from_req(const TtyElevReqHdr *h, TtyFileIdent *id)
{
    memset(id, 0, sizeof *id);
    id->dev = h->dev;
    id->ino = h->ino;
    id->size = h->size;
    id->mtime_ns = ident_time_join(h->mtime_sec, h->mtime_nsec);
    id->ctime_ns = ident_time_join(h->ctime_sec, h->ctime_nsec);
    id->mode = h->mode;
    id->uid = h->uid;
    id->gid = h->gid;
    id->nlink = h->nlink;
}

static void ident_to_resp(const TtyFileIdent *id, TtyElevRespHdr *h)
{
    h->dev = id->dev;
    h->ino = id->ino;
    h->final_size = id->size;
    int64_t sec = 0;
    uint32_t nsec = 0;
    ident_time_split(id->mtime_ns, &sec, &nsec);
    h->mtime_sec = sec;
    h->mtime_nsec = nsec;
    ident_time_split(id->ctime_ns, &sec, &nsec);
    h->ctime_sec = sec;
    h->ctime_nsec = nsec;
    h->mode = id->mode;
    h->uid = id->uid;
    h->gid = id->gid;
    h->nlink = id->nlink;
}

static void ident_from_resp(const TtyElevRespHdr *h, TtyFileIdent *id)
{
    memset(id, 0, sizeof *id);
    id->dev = h->dev;
    id->ino = h->ino;
    id->size = h->final_size;
    id->mtime_ns = ident_time_join(h->mtime_sec, h->mtime_nsec);
    id->ctime_ns = ident_time_join(h->ctime_sec, h->ctime_nsec);
    id->mode = h->mode;
    id->uid = h->uid;
    id->gid = h->gid;
    id->nlink = h->nlink;
}

static void elev_buf_append(char *buf, size_t cap, size_t *off,
                            const char *s, size_t n)
{
    if (*off >= cap) return;
    size_t room = cap - 1 - *off;
    if (n > room) n = room;
    memcpy(buf + *off, s, n);
    *off += n;
    buf[*off] = 0;
}

static void elev_buf_append_str(char *buf, size_t cap, size_t *off,
                                const char *s)
{
    elev_buf_append(buf, cap, off, s, strlen(s));
}

static void elev_append_escape(char *buf, size_t cap, size_t *off,
                               const char *s)
{
    size_t len = strlen(s);
    size_t i = 0;
    while (i < len) {
        uint8_t c = (uint8_t)s[i];
        size_t n = 1;
        uint32_t cp = c;
        if (c >= 0xc2 && c <= 0xdf) n = 2;
        else if (c >= 0xe0 && c <= 0xef) n = 3;
        else if (c >= 0xf0 && c <= 0xf4) n = 4;
        cp = 0;
        if (n == 1) {
            cp = c;
        } else {
            cp = c & (n == 2 ? 0x1fu : (n == 3 ? 0x0fu : 0x07u));
            for (size_t k = 1; k < n && i + k < len; k++)
                cp = (cp << 6) | ((uint8_t)s[i + k] & 0x3fu);
        }
        bool bad = (cp < 0x20u || cp == 0x7fu
                    || (cp >= 0x80u && cp <= 0x9fu)
                    || (cp >= 0x202au && cp <= 0x202eu)
                    || (cp >= 0x2066u && cp <= 0x2069u)
                    || cp == 0x200eu || cp == 0x200fu || cp == 0x061cu);
        if (bad) {
            char esc[16];
            if (cp <= 0xffu)
                snprintf(esc, sizeof esc, "\\x%02X", (unsigned)cp);
            else
                snprintf(esc, sizeof esc, "\\u%04X", (unsigned)cp);
            elev_buf_append_str(buf, cap, off, esc);
        } else {
            elev_buf_append(buf, cap, off, s + i, n);
        }
        i += n;
    }
}

static bool elev_write_all(int fd, const uint8_t *bytes, size_t len)
{
    size_t put = 0;
    while (put < len) {
        ssize_t n = write(fd, bytes + put, len - put);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        put += (size_t)n;
    }
    return true;
}

static bool elev_fill_sun(struct sockaddr_un *addr, const char *path)
{
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof addr->sun_path) return false;
    memset(addr, 0, sizeof *addr);
    addr->sun_family = AF_UNIX;
    memcpy(addr->sun_path, path, n + 1);
    return true;
}

static bool elev_recv_all(int fd, uint8_t *bytes, size_t len)
{
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, bytes + got, len - got, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        got += (size_t)n;
    }
    return true;
}

static bool elev_send_all(int fd, const uint8_t *bytes, size_t len)
{
    size_t put = 0;
    while (put < len) {
        ssize_t n = send(fd, bytes + put, len - put, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        put += (size_t)n;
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

static TtyElevPre map_guard(TtyElevGuard g)
{
    switch (g) {
    case TTY_ELEV_GUARD_OK: return TTY_ELEV_PRE_OK;
    case TTY_ELEV_GUARD_NOT_ELIGIBLE: return TTY_ELEV_PRE_NOT_ELIGIBLE;
    case TTY_ELEV_GUARD_NOT_REGULAR: return TTY_ELEV_PRE_NOT_REGULAR;
    case TTY_ELEV_GUARD_HARDLINK: return TTY_ELEV_PRE_HARDLINK;
    case TTY_ELEV_GUARD_SPECIAL: return TTY_ELEV_PRE_SPECIAL;
    case TTY_ELEV_GUARD_READONLY_MODE: return TTY_ELEV_PRE_READONLY_MODE;
    case TTY_ELEV_GUARD_READONLY_FS: return TTY_ELEV_PRE_READONLY_FS;
    case TTY_ELEV_GUARD_IMMUTABLE: return TTY_ELEV_PRE_IMMUTABLE;
    case TTY_ELEV_GUARD_UNTRUSTED_DIR: return TTY_ELEV_PRE_UNTRUSTED_DIR;
    case TTY_ELEV_GUARD_ERROR:
    default: return TTY_ELEV_PRE_ERROR;
    }
}

static bool elev_find_sudo(char *out, size_t cap)
{
    static const char *const paths[] = { "/usr/bin/sudo", "/bin/sudo" };
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        uint32_t e = 0;
        if (tty_file_validate_sudo(paths[i], &e)) {
            if (strlen(paths[i]) + 1 > cap) continue;
            snprintf(out, cap, "%s", paths[i]);
            return true;
        }
    }
    return false;
}

static TtyElevPre real_preflight(const char *path, char *out_canon,
                                 size_t canon_cap)
{
    if (geteuid() == 0) return TTY_ELEV_PRE_NOT_ELIGIBLE;
    if (!tty_file_tty_available()) return TTY_ELEV_PRE_NO_TTY;
    char sudo_path[64];
    if (!elev_find_sudo(sudo_path, sizeof sudo_path))
        return TTY_ELEV_PRE_NO_SUDO;
    char exe[4096];
    uint32_t e = 0;
    if (!tty_file_self_exe_trusted(exe, sizeof exe, &e))
        return e == (uint32_t)ESTALE ? TTY_ELEV_PRE_SELF_DELETED
                                     : TTY_ELEV_PRE_SELF_UNTRUSTED;
    if (!out_canon || canon_cap == 0) return TTY_ELEV_PRE_ERROR;
    TtyFileIdent id;
    TtyElevGuard g = tty_file_elev_preflight(path, out_canon, canon_cap,
                                              &id, &e);
    if (g != TTY_ELEV_GUARD_OK) {
        if (e == ESTALE) return TTY_ELEV_PRE_NOT_ELIGIBLE;
        return map_guard(g);
    }
    if (!utf8_valid(out_canon, strlen(out_canon))) {
        out_canon[0] = 0;
        return TTY_ELEV_PRE_ERROR;
    }
    return TTY_ELEV_PRE_OK;
}

typedef struct {
    uint8_t hdr[sizeof(TtyElevReqHdr)];
    const char *canon;
    size_t canon_len;
    const char *req;
    size_t req_len;
    const uint8_t *payload;
    size_t payload_len;
    int stage;
    size_t off;
} ElevSend;

static int elev_send_step(int fd, ElevSend *s, uint32_t *out_errno)
{
    while (s->stage < 4) {
        const uint8_t *buf = NULL;
        size_t len = 0;
        if (s->stage == 0) {
            buf = s->hdr;
            len = sizeof(TtyElevReqHdr);
        } else if (s->stage == 1) {
            buf = (const uint8_t *)s->canon;
            len = s->canon_len;
        } else if (s->stage == 2) {
            buf = (const uint8_t *)s->req;
            len = s->req_len;
        } else {
            buf = s->payload;
            len = s->payload_len;
        }
        if (len == 0) {
            s->stage++;
            s->off = 0;
            continue;
        }
        ssize_t n = send(fd, buf + s->off, len - s->off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
            if (out_errno) *out_errno = (uint32_t)errno;
            return -1;
        }
        if (n == 0) {
            if (out_errno) *out_errno = (uint32_t)EIO;
            return -1;
        }
        s->off += (size_t)n;
        if (s->off == len) {
            s->stage++;
            s->off = 0;
        }
    }
    return 1;
}

#define TTY_ELEV_POLL_MS           250
#define TTY_ELEV_WAIT_MAX_MS       600000
#define TTY_ELEV_TERM_GRACE_MS     2000
#define TTY_ELEV_KILL_WAIT_MS      2000
#define TTY_ELEV_RESPONSE_REAP_MS  3000

static int64_t elev_now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static bool elev_wait_exit(pid_t pid, int wait_ms, int *status)
{
    int64_t deadline = elev_now_ms() + (wait_ms > 0 ? wait_ms : 0);
    for (;;) {
        int st = 0;
        pid_t w = waitpid(pid, &st, WNOHANG);
        if (w == pid) {
            if (status) *status = st;
            return true;
        }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0) {
            if (status) *status = st;
            return true;
        }
        int64_t now = elev_now_ms();
        if (now >= deadline) return false;
        int64_t left = deadline - now;
        int nap = left > 10 ? 10 : (int)left;
        struct timespec ts = { 0, (long)nap * 1000000L };
        nanosleep(&ts, NULL);
    }
}

static bool elev_reap_child(pid_t pid, int wait_ms, int *status)
{
    if (elev_wait_exit(pid, wait_ms, status)) return true;
    kill(pid, SIGTERM);
    if (elev_wait_exit(pid, TTY_ELEV_TERM_GRACE_MS, status)) return true;
    kill(pid, SIGKILL);
    return elev_wait_exit(pid, TTY_ELEV_KILL_WAIT_MS, status);
}

bool tty_elevate_debug_reap(pid_t pid, int wait_ms, int *out_status)
{
    int st = 0;
    bool ok = elev_reap_child(pid, wait_ms, &st);
    if (out_status) *out_status = st;
    return ok;
}

static int elev_wait_status(int status)
{
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

static int elev_status_exit(uint32_t status)
{
    switch (status) {
    case TTY_ELEV_STATUS_OK: return TTY_ELEV_EXIT_OK;
    case TTY_ELEV_STATUS_CHANGED: return TTY_ELEV_EXIT_CHANGED;
    case TTY_ELEV_STATUS_WRITE_FAILED:
    case TTY_ELEV_STATUS_NOT_DURABLE: return TTY_ELEV_EXIT_WRITE_FAILED;
    case TTY_ELEV_STATUS_CANCELLED: return TTY_ELEV_EXIT_CANCELLED;
    case TTY_ELEV_STATUS_BAD_REQUEST: return TTY_ELEV_EXIT_BAD_REQUEST;
    case TTY_ELEV_STATUS_NOT_ROOT: return TTY_ELEV_EXIT_NOT_ROOT;
    case TTY_ELEV_STATUS_VERIFY_FAILED: return TTY_ELEV_EXIT_VERIFY_FAILED;
    default: return -1;
    }
}

static bool elev_env_token_ok(const char *v)
{
    if (!v || !v[0] || strlen(v) > 120) return false;
    for (const char *p = v; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (!(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z')
            && !(c >= '0' && c <= '9') && c != '_' && c != '.' && c != '@'
            && c != '-' && c != '+' && c != ':' && c != ',')
            return false;
    }
    return true;
}

static void real_run(const char *canonical, const char *requested,
                     const uint8_t *bytes, size_t len, TtyElevOutcome *out)
{
    memset(out, 0, sizeof *out);
    out->result = TTY_ELEV_RES_FAILED;
    out->pre = TTY_ELEV_PRE_OK;
    if (!canonical || canonical[0] != '/') {
        out->err_no = (uint32_t)EINVAL;
        return;
    }
    if (len > TTY_ELEV_MAX_PAYLOAD) {
        out->err_no = (uint32_t)EFBIG;
        return;
    }
    if (!utf8_valid(canonical, strlen(canonical))) {
        out->err_no = (uint32_t)EINVAL;
        return;
    }
    TtyFileIdent baseline;
    uint32_t ge = 0;
    TtyElevGuard g = tty_file_elev_check_path(canonical, &baseline, &ge);
    if (g != TTY_ELEV_GUARD_OK) {
        out->pre = map_guard(g);
        out->err_no = ge;
        out->result = (g == TTY_ELEV_GUARD_NOT_ELIGIBLE)
                          ? TTY_ELEV_RES_FAILED : TTY_ELEV_RES_REFUSED;
        return;
    }
    uint8_t sha[32];
    tty_sha256_bytes(bytes, len, sha);

    char exe[4096];
    uint32_t e = 0;
    if (!tty_file_self_exe_trusted(exe, sizeof exe, &e)) {
        out->pre = e == (uint32_t)ESTALE ? TTY_ELEV_PRE_SELF_DELETED
                                         : TTY_ELEV_PRE_SELF_UNTRUSTED;
        out->err_no = e;
        out->result = TTY_ELEV_RES_REFUSED;
        return;
    }
    char sudo_path[64];
    if (!elev_find_sudo(sudo_path, sizeof sudo_path)) {
        out->pre = TTY_ELEV_PRE_NO_SUDO;
        out->err_no = (uint32_t)EPERM;
        out->result = TTY_ELEV_RES_REFUSED;
        return;
    }

    char sock_dir[1200];
    char sock_path[1200];
    if (!tty_file_elev_socket_create(sock_dir, sizeof sock_dir,
                                     sock_path, sizeof sock_path, &e)) {
        out->err_no = e;
        return;
    }
    int lfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (lfd < 0) {
        out->err_no = (uint32_t)errno;
        tty_file_elev_socket_cleanup(sock_dir, sock_path);
        return;
    }
    struct sockaddr_un addr;
    if (!elev_fill_sun(&addr, sock_path)) {
        out->err_no = (uint32_t)ENAMETOOLONG;
        close(lfd);
        tty_file_elev_socket_cleanup(sock_dir, sock_path);
        return;
    }
    if (bind(lfd, (struct sockaddr *)&addr, sizeof addr) != 0
        || !tty_file_elev_socket_chmod(sock_path, &e)
        || listen(lfd, 1) != 0) {
        if (!e) e = (uint32_t)errno;
        out->err_no = e;
        close(lfd);
        tty_file_elev_socket_cleanup(sock_dir, sock_path);
        return;
    }

    TtyElevReqHdr req;
    memset(&req, 0, sizeof req);
    req.magic = TTY_ELEV_REQ_MAGIC;
    req.version = TTY_ELEV_VERSION;
    req.flags = 0;
    req.path_len = (uint32_t)strlen(canonical);
    bool has_req = requested && requested[0]
                && strcmp(requested, canonical) != 0
                && utf8_valid(requested, strlen(requested))
                && strlen(requested) < TTY_ELEV_MAX_PATH;
    size_t req_len = has_req ? strlen(requested) : 0;
    req.requested_len = (uint32_t)req_len;
    if (!elev_random(req.nonce, sizeof req.nonce)) {
        out->err_no = (uint32_t)errno;
        close(lfd);
        tty_file_elev_socket_cleanup(sock_dir, sock_path);
        return;
    }
    req.payload_len = (uint64_t)len;
    memcpy(req.payload_sha, sha, 32);
    ident_to_req(&baseline, &req);

    char env_path[] = "PATH=/usr/sbin:/usr/bin:/sbin:/bin";
    char env_term[160], env_lang[160], env_lcall[160];
    char *envp[6];
    int envc = 0;
    envp[envc++] = env_path;
    const char *term = getenv("TERM");
    if (elev_env_token_ok(term)) {
        snprintf(env_term, sizeof env_term, "TERM=%s", term);
        envp[envc++] = env_term;
    }
    const char *lang = getenv("LANG");
    if (elev_env_token_ok(lang)) {
        snprintf(env_lang, sizeof env_lang, "LANG=%s", lang);
        envp[envc++] = env_lang;
    }
    const char *lcall = getenv("LC_ALL");
    if (elev_env_token_ok(lcall)) {
        snprintf(env_lcall, sizeof env_lcall, "LC_ALL=%s", lcall);
        envp[envc++] = env_lcall;
    }
    envp[envc] = NULL;

    struct sigaction old_int, old_quit, old_tstp;
    sigaction(SIGINT, NULL, &old_int);
    sigaction(SIGQUIT, NULL, &old_quit);
    sigaction(SIGTSTP, NULL, &old_tstp);
    struct sigaction ign, dfl;
    memset(&ign, 0, sizeof ign);
    ign.sa_handler = SIG_IGN;
    sigemptyset(&ign.sa_mask);
    memset(&dfl, 0, sizeof dfl);
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    sigaction(SIGINT, &ign, NULL);
    sigaction(SIGQUIT, &ign, NULL);
    sigaction(SIGTSTP, &dfl, NULL);

    pid_t pid = fork();
    if (pid < 0) {
        out->err_no = (uint32_t)errno;
        sigaction(SIGINT, &old_int, NULL);
        sigaction(SIGQUIT, &old_quit, NULL);
        sigaction(SIGTSTP, &old_tstp, NULL);
        close(lfd);
        tty_file_elev_socket_cleanup(sock_dir, sock_path);
        return;
    }
    if (pid == 0) {
        tty_signal_reset_child();
        close(lfd);
        char *argv[6];
        argv[0] = sudo_path;
        argv[1] = (char *)"--";
        argv[2] = exe;
        argv[3] = (char *)"--elevated-save";
        argv[4] = sock_path;
        argv[5] = NULL;
        execve(sudo_path, argv, envp);
        _exit(127);
    }

    int cfd = -1;
    bool connected = false;
    bool response_full = false;
    TtyElevRespHdr resp;
    memset(&resp, 0, sizeof resp);
    uint8_t rbuf[sizeof(TtyElevRespHdr)];
    size_t rgot = 0;
    bool child_exited = false;
    int wstatus = 0;
    int child_exit = -1;
    bool loop_fail = false;
    uint32_t loop_err = 0;
    int pidfd = -1;
#ifdef SYS_pidfd_open
    pidfd = (int)syscall(SYS_pidfd_open, pid, 0);
#endif
    ElevSend send_state;
    memset(&send_state, 0, sizeof send_state);
    tty_elevate_req_hdr_encode(&req, send_state.hdr);
    send_state.canon = canonical;
    send_state.canon_len = strlen(canonical);
    send_state.req = has_req ? requested : NULL;
    send_state.req_len = req_len;
    send_state.payload = bytes;
    send_state.payload_len = len;
    int64_t wait_deadline = elev_now_ms() + TTY_ELEV_WAIT_MAX_MS;
    bool cancelled = false;
    uint32_t cancel_err = 0;

    for (;;) {
        if (tty_signal_quit_pending()) {
            cancelled = true;
            cancel_err = (uint32_t)EINTR;
            break;
        }
        if (elev_now_ms() >= wait_deadline) {
            cancelled = true;
            cancel_err = (uint32_t)ETIMEDOUT;
            break;
        }
        if (!child_exited) {
            pid_t w = waitpid(pid, &wstatus, WNOHANG);
            if (w == pid) {
                child_exited = true;
                child_exit = elev_wait_status(wstatus);
            } else if (w < 0 && errno == ECHILD) {
                child_exited = true;
            }
        }
        if (child_exited && pidfd >= 0) {
            close(pidfd);
            pidfd = -1;
        }
        if (child_exited && cfd < 0) break;
        if (response_full) break;

        struct pollfd pfd[3];
        int nf = 0;
        int il = -1, ic = -1, ip = -1;
        if (cfd < 0) {
            pfd[nf].fd = lfd;
            pfd[nf].events = POLLIN;
            pfd[nf].revents = 0;
            il = nf++;
        }
        if (cfd >= 0) {
            pfd[nf].fd = cfd;
            pfd[nf].events = POLLIN;
            if (send_state.stage < 4) pfd[nf].events |= POLLOUT;
            pfd[nf].revents = 0;
            ic = nf++;
        }
        if (pidfd >= 0) {
            pfd[nf].fd = pidfd;
            pfd[nf].events = POLLIN;
            pfd[nf].revents = 0;
            ip = nf++;
        }
        int timeout = pidfd >= 0 ? TTY_ELEV_POLL_MS : 25;
        int pr = poll(pfd, (nfds_t)nf, timeout);
        if (pr < 0) {
            if (errno == EINTR) continue;
            loop_fail = true;
            loop_err = (uint32_t)errno;
            break;
        }
        if (pr == 0) continue;
        (void)ip;
        if (il >= 0 && (pfd[il].revents & (POLLIN | POLLERR | POLLHUP))) {
            int nfd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
            if (nfd >= 0) {
                if (cfd >= 0) {
                    close(nfd);
                } else {
                    struct ucred cr;
                    socklen_t cl = sizeof cr;
                    if (getsockopt(nfd, SOL_SOCKET, SO_PEERCRED, &cr, &cl) != 0
                        || cl != sizeof cr || cr.uid != 0) {
                        close(nfd);
                        loop_fail = true;
                        loop_err = (uint32_t)EACCES;
                        break;
                    }
                    cfd = nfd;
                    connected = true;
                    int sr = elev_send_step(cfd, &send_state, &loop_err);
                    if (sr < 0) {
                        loop_fail = true;
                        break;
                    }
                }
            } else if (errno != EAGAIN && errno != EWOULDBLOCK
                       && errno != EINTR) {
                loop_fail = true;
                loop_err = (uint32_t)errno;
                break;
            }
        }
        if (cfd >= 0 && ic >= 0) {
            short rev = pfd[ic].revents;
            if ((rev & POLLOUT) && send_state.stage < 4) {
                int sr = elev_send_step(cfd, &send_state, &loop_err);
                if (sr < 0) {
                    loop_fail = true;
                    break;
                }
            }
            if (rev & (POLLIN | POLLHUP | POLLERR)) {
                for (;;) {
                    if (rgot >= sizeof rbuf) {
                        response_full = true;
                        break;
                    }
                    ssize_t n = recv(cfd, rbuf + rgot, sizeof rbuf - rgot, 0);
                    if (n > 0) {
                        rgot += (size_t)n;
                        if (rgot == sizeof rbuf) {
                            response_full = true;
                            break;
                        }
                        continue;
                    }
                    if (n == 0) {
                        close(cfd);
                        cfd = -1;
                        break;
                    }
                    if (errno == EINTR) continue;
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    close(cfd);
                    cfd = -1;
                    break;
                }
                if (response_full && cfd >= 0) {
                    close(cfd);
                    cfd = -1;
                }
            }
        }
        if (loop_fail) break;
        if (child_exited && cfd < 0) break;
        if (child_exited && response_full) break;
    }

    if (cfd >= 0) close(cfd);
    close(lfd);
    if (pidfd >= 0) close(pidfd);
    if (!child_exited) {
        int st = 0;
        int first_wait = (cancelled || loop_fail) ? 0
                         : (response_full ? TTY_ELEV_RESPONSE_REAP_MS : 0);
        if (elev_reap_child(pid, first_wait, &st)) {
            wstatus = st;
            child_exited = true;
            child_exit = elev_wait_status(wstatus);
        }
    }
    sigaction(SIGINT, &old_int, NULL);
    sigaction(SIGQUIT, &old_quit, NULL);
    sigaction(SIGTSTP, &old_tstp, NULL);
    tcflush(STDIN_FILENO, TCIFLUSH);
    tty_file_elev_socket_cleanup(sock_dir, sock_path);
    out->child_exit = child_exit;

    if (cancelled) {
        out->err_no = cancel_err;
        out->result = TTY_ELEV_RES_FAILED;
        tty_secure_zero(&req, sizeof req);
        return;
    }
    if (loop_fail) {
        out->err_no = loop_err;
        out->result = TTY_ELEV_RES_FAILED;
        tty_secure_zero(&req, sizeof req);
        return;
    }
    if (!connected) {
        out->result = TTY_ELEV_RES_SUDO_FAILED;
        tty_secure_zero(&req, sizeof req);
        return;
    }
    if (!response_full || !tty_elevate_resp_hdr_decode(rbuf, &resp)) {
        out->result = TTY_ELEV_RES_UNKNOWN;
        tty_secure_zero(&req, sizeof req);
        return;
    }
    bool nonce_ok = memcmp(resp.nonce, req.nonce, sizeof req.nonce) == 0;
    bool payload_ok = resp.payload_size == (uint64_t)len
                   && memcmp(resp.payload_sha, sha, 32) == 0;
    int want_exit = elev_status_exit(resp.status);
    if (!nonce_ok || !payload_ok || want_exit < 0
        || child_exit != want_exit) {
        out->result = TTY_ELEV_RES_UNKNOWN;
        tty_secure_zero(&req, sizeof req);
        return;
    }
    out->err_no = resp.err_no;
    switch (resp.status) {
    case TTY_ELEV_STATUS_OK: {
        TtyFileIdent fin;
        ident_from_resp(&resp, &fin);
        if (resp.final_size != (uint64_t)len || fin.size != (uint64_t)len
            || memcmp(resp.final_sha, sha, 32) != 0
            || !S_ISREG((mode_t)fin.mode)
            || (fin.mode & 07777u) != (baseline.mode & 07777u)
            || fin.uid != baseline.uid || fin.gid != baseline.gid
            || fin.nlink != 1) {
            out->result = TTY_ELEV_RES_CONFLICT;
            out->err_no = (uint32_t)EIO;
            break;
        }
        out->final_ident = fin;
        uint32_t rbe = 0;
        TtyElevReadback rb = tty_file_elev_readback(canonical, bytes, len,
                                                    &fin, &rbe);
        if (rb == TTY_ELEV_RB_MATCH) {
            out->result = TTY_ELEV_RES_OK;
        } else if (rb == TTY_ELEV_RB_UNVERIFIED_STAT) {
            out->result = TTY_ELEV_RES_UNVERIFIED;
        } else if (rb == TTY_ELEV_RB_UNVERIFIED_NO_STAT) {
            out->result = TTY_ELEV_RES_UNVERIFIED_NO_STAT;
        } else {
            out->result = TTY_ELEV_RES_CONFLICT;
            out->err_no = rbe ? rbe : (uint32_t)ESTALE;
        }
        break;
    }
    case TTY_ELEV_STATUS_NOT_DURABLE: {
        TtyFileIdent fin;
        ident_from_resp(&resp, &fin);
        out->final_ident = fin;
        out->result = TTY_ELEV_RES_NOT_DURABLE;
        break;
    }
    case TTY_ELEV_STATUS_CHANGED:
        out->result = TTY_ELEV_RES_CHANGED;
        break;
    case TTY_ELEV_STATUS_CANCELLED:
        out->result = TTY_ELEV_RES_CANCELLED;
        break;
    case TTY_ELEV_STATUS_WRITE_FAILED:
    case TTY_ELEV_STATUS_VERIFY_FAILED:
    case TTY_ELEV_STATUS_BAD_REQUEST:
    case TTY_ELEV_STATUS_NOT_ROOT:
        out->result = TTY_ELEV_RES_FAILED;
        if (out->err_no == 0) {
            out->err_no = resp.status == TTY_ELEV_STATUS_NOT_ROOT
                              ? (uint32_t)EPERM : (uint32_t)EIO;
        }
        break;
    default:
        out->result = TTY_ELEV_RES_UNKNOWN;
        break;
    }
    tty_secure_zero(&req, sizeof req);
    tty_secure_zero(&resp, sizeof resp);
}

TtyElevPre tty_elevate_preflight(const char *path, char *out_canon,
                                 size_t canon_cap)
{
    if (g_have_backend && g_backend.preflight)
        return g_backend.preflight(g_backend.ud, path, out_canon, canon_cap);
    return real_preflight(path, out_canon, canon_cap);
}

void tty_elevate_run(const char *canonical, const char *requested,
                     const uint8_t *bytes, size_t len, TtyElevOutcome *out)
{
    if (g_have_backend && g_backend.run) {
        g_backend.run(g_backend.ud, canonical, requested, bytes, len, out);
        return;
    }
    real_run(canonical, requested, bytes, len, out);
}

/* ── elevated child ─────────────────────────────────────────────────── */

bool tty_elevate_peer_matches(int fd, uint32_t expected_uid)
{
    if (fd < 0) return false;
    struct ucred cr;
    socklen_t len = sizeof cr;
    memset(&cr, 0, sizeof cr);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &len) != 0)
        return false;
    if (len != sizeof cr) return false;
    return cr.uid == (uid_t)expected_uid;
}

static volatile sig_atomic_t g_child_cancel;

static void child_on_signal(int sig)
{
    (void)sig;
    g_child_cancel = 1;
}

static void child_send_response(int sock, const TtyElevReqHdr *req,
                                uint32_t status, uint32_t err_no,
                                size_t payload_size, const uint8_t *payload_sha,
                                size_t final_size, const uint8_t *final_sha,
                                const TtyFileIdent *final_ident)
{
    TtyElevRespHdr h;
    memset(&h, 0, sizeof h);
    h.magic = TTY_ELEV_RESP_MAGIC;
    h.version = TTY_ELEV_VERSION;
    h.status = status;
    h.err_no = err_no;
    memcpy(h.nonce, req->nonce, 16);
    h.payload_size = (uint64_t)payload_size;
    if (payload_sha) memcpy(h.payload_sha, payload_sha, 32);
    h.final_size = (uint64_t)final_size;
    if (final_sha) memcpy(h.final_sha, final_sha, 32);
    if (final_ident) ident_to_resp(final_ident, &h);
    uint8_t buf[sizeof(TtyElevRespHdr)];
    tty_elevate_resp_hdr_encode(&h, buf);
    (void)elev_send_all(sock, buf, sizeof buf);
    tty_secure_zero(&h, sizeof h);
    tty_secure_zero(buf, sizeof buf);
}

static bool child_write_prompt(int tty_fd, const char *canon,
                               const char *requested, uint64_t len)
{
    size_t cap = strlen(canon) * 6 + 256;
    if (requested && requested[0]) cap += strlen(requested) * 6;
    char *msg = (char *)malloc(cap);
    if (!msg) return false;
    size_t off = 0;
    msg[0] = 0;
    elev_buf_append_str(msg, cap, &off, "Full path: ");
    elev_append_escape(msg, cap, &off, canon);
    elev_buf_append_str(msg, cap, &off, "\n");
    if (requested && requested[0] && strcmp(requested, canon) != 0) {
        elev_buf_append_str(msg, cap, &off, "Requested path: ");
        elev_append_escape(msg, cap, &off, requested);
        elev_buf_append_str(msg, cap, &off, "\n");
    }
    char line[96];
    snprintf(line, sizeof line, "Size: %llu bytes\n",
             (unsigned long long)len);
    elev_buf_append_str(msg, cap, &off, line);
    elev_buf_append_str(msg, cap, &off,
                        "Action: replacing existing file\nContinue? [y/N] ");
    bool ok = elev_write_all(tty_fd, (const uint8_t *)msg, off);
    tty_secure_zero(msg, cap);
    free(msg);
    return ok;
}

/* 1 = explicit y/Y, 0 = No/cancel/EOF/signal/parent gone. */
static int child_read_answer(int tty_fd, int sock_fd)
{
    sigset_t blockset, orig;
    sigemptyset(&blockset);
    sigaddset(&blockset, SIGINT);
    sigaddset(&blockset, SIGQUIT);
    sigaddset(&blockset, SIGTERM);
    sigaddset(&blockset, SIGHUP);
    sigaddset(&blockset, SIGTSTP);
    sigprocmask(SIG_BLOCK, &blockset, &orig);
    int answer = 0;
    for (;;) {
        if (g_child_cancel) break;
        struct pollfd pfd[2];
        pfd[0].fd = tty_fd;
        pfd[0].events = POLLIN;
        pfd[0].revents = 0;
        pfd[1].fd = sock_fd;
        pfd[1].events = POLLIN;
        pfd[1].revents = 0;
        struct timespec ts = { 0, 500000000L };
        int pr = ppoll(pfd, 2, &ts, &orig);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;
        if (pfd[1].revents & (POLLHUP | POLLERR | POLLNVAL)) break;
        if (pfd[1].revents & POLLIN) {
            uint8_t scratch[64];
            ssize_t n = recv(sock_fd, scratch, sizeof scratch, 0);
            if (n <= 0) break;
        }
        if (pfd[0].revents & (POLLHUP | POLLERR | POLLNVAL)) break;
        if (pfd[0].revents & POLLIN) {
            char line[16];
            ssize_t n = read(tty_fd, line, sizeof line);
            if (n < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (n == 0) break;
            answer = (line[0] == 'y' || line[0] == 'Y') ? 1 : 0;
            break;
        }
    }
    sigprocmask(SIG_SETMASK, &orig, NULL);
    return answer;
}

static void child_install_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = child_on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGQUIT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    sigaction(SIGTSTP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
}

int tty_elevate_child_main(const char *socket_path)
{
    if (geteuid() != 0) {
        tty_diag_eprintf("br4: elevated save requires root\n");
        return TTY_ELEV_EXIT_NOT_ROOT;
    }
    if (!socket_path || socket_path[0] != '/'
        || strlen(socket_path) > TTY_ELEV_SUN_PATH_MAX) {
        tty_diag_eprintf("br4: bad elevated-save socket path\n");
        return TTY_ELEV_EXIT_BAD_REQUEST;
    }
    uint32_t sock_owner = 0;
    uint32_t sock_err = 0;
    if (!tty_file_elev_socket_verify(socket_path, &sock_owner, &sock_err)) {
        tty_diag_eprintf("br4: bad elevated-save socket path\n");
        return TTY_ELEV_EXIT_BAD_REQUEST;
    }
    int sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sock < 0) return TTY_ELEV_EXIT_BAD_REQUEST;
    struct sockaddr_un addr;
    if (!elev_fill_sun(&addr, socket_path)) {
        close(sock);
        return TTY_ELEV_EXIT_BAD_REQUEST;
    }
    if (connect(sock, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(sock);
        return TTY_ELEV_EXIT_BAD_REQUEST;
    }
    if (!tty_elevate_peer_matches(sock, sock_owner)) {
        close(sock);
        return TTY_ELEV_EXIT_BAD_REQUEST;
    }

    uint8_t hbuf[sizeof(TtyElevReqHdr)];
    if (!elev_recv_all(sock, hbuf, sizeof hbuf)) {
        close(sock);
        return TTY_ELEV_EXIT_BAD_REQUEST;
    }
    TtyElevReqHdr req;
    if (!tty_elevate_req_hdr_decode(hbuf, &req)) {
        close(sock);
        return TTY_ELEV_EXIT_BAD_REQUEST;
    }
    size_t path_len = req.path_len;
    size_t req_len = req.requested_len;
    size_t plen = (size_t)req.payload_len;
    char *path = (char *)malloc(path_len + 1);
    char *requested = (char *)malloc(req_len + 1);
    uint8_t *payload = plen ? (uint8_t *)malloc(plen) : NULL;
    if (!path || !requested || (plen && !payload)) {
        free(path); free(requested); free(payload);
        close(sock);
        return TTY_ELEV_EXIT_BAD_REQUEST;
    }
    bool ok = elev_recv_all(sock, (uint8_t *)path, path_len)
           && elev_recv_all(sock, (uint8_t *)requested, req_len)
           && (!plen || elev_recv_all(sock, payload, plen));
    path[path_len] = 0;
    requested[req_len] = 0;
    uint8_t psha[32];
    memset(psha, 0, sizeof psha);
    if (!ok) {
        free(path); free(requested);
        if (payload) { tty_secure_zero(payload, plen); free(payload); }
        close(sock);
        return TTY_ELEV_EXIT_BAD_REQUEST;
    }
    if (!validate_paths(path, path_len, requested, req_len)) {
        child_send_response(sock, &req, TTY_ELEV_STATUS_BAD_REQUEST,
                            (uint32_t)EINVAL, plen, NULL, 0, NULL, NULL);
        free(path); free(requested);
        if (payload) { tty_secure_zero(payload, plen); free(payload); }
        close(sock);
        return TTY_ELEV_EXIT_BAD_REQUEST;
    }
    tty_sha256_bytes(payload, plen, psha);
    if (memcmp(psha, req.payload_sha, 32) != 0) {
        child_send_response(sock, &req, TTY_ELEV_STATUS_BAD_REQUEST,
                            (uint32_t)EINVAL, plen, psha, 0, NULL, NULL);
        free(path); free(requested);
        if (payload) { tty_secure_zero(payload, plen); free(payload); }
        close(sock);
        return TTY_ELEV_EXIT_BAD_REQUEST;
    }

    uint32_t te = 0;
    int ttyfd = tty_file_open_tty(&te);
    if (ttyfd < 0) {
        child_send_response(sock, &req, TTY_ELEV_STATUS_WRITE_FAILED, te,
                            plen, psha, 0, NULL, NULL);
        free(path); free(requested);
        if (payload) { tty_secure_zero(payload, plen); free(payload); }
        close(sock);
        return TTY_ELEV_EXIT_WRITE_FAILED;
    }

    TtyFileIdent baseline;
    ident_from_req(&req, &baseline);
    int dirfd = -1, basefd = -1;
    char leaf[256];
    TtyFileIdent cur;
    TtyElevGuard g = tty_file_elev_open_target(path, &dirfd, &basefd, leaf,
                                               sizeof leaf, &cur, &te);
    if (g != TTY_ELEV_GUARD_OK) {
        bool changed = (te == (uint32_t)ENOENT || te == (uint32_t)ESTALE);
        uint32_t st = changed ? TTY_ELEV_STATUS_CHANGED
                              : TTY_ELEV_STATUS_WRITE_FAILED;
        child_send_response(sock, &req, st, te, plen, psha, 0, NULL, NULL);
        if (basefd >= 0) close(basefd);
        if (dirfd >= 0) close(dirfd);
        close(ttyfd);
        free(path); free(requested);
        if (payload) { tty_secure_zero(payload, plen); free(payload); }
        close(sock);
        return changed ? TTY_ELEV_EXIT_CHANGED : TTY_ELEV_EXIT_WRITE_FAILED;
    }
    if (!tty_file_ident_equal(&cur, &baseline)) {
        child_send_response(sock, &req, TTY_ELEV_STATUS_CHANGED,
                            (uint32_t)ESTALE, plen, psha, 0, NULL, NULL);
        close(basefd); close(dirfd); close(ttyfd);
        free(path); free(requested);
        tty_secure_zero(payload, plen); free(payload);
        close(sock);
        return TTY_ELEV_EXIT_CHANGED;
    }
    g = tty_file_elev_guard_target(basefd, &cur, &te);
    if (g != TTY_ELEV_GUARD_OK) {
        child_send_response(sock, &req, TTY_ELEV_STATUS_WRITE_FAILED,
                            te ? te : (uint32_t)EPERM, plen, psha, 0, NULL,
                            NULL);
        close(basefd); close(dirfd); close(ttyfd);
        free(path); free(requested);
        tty_secure_zero(payload, plen); free(payload);
        close(sock);
        return TTY_ELEV_EXIT_WRITE_FAILED;
    }

    tcflush(ttyfd, TCIFLUSH);
    g_child_cancel = 0;
    child_install_signals();
    bool wrote = child_write_prompt(ttyfd, path, requested, (uint64_t)plen);
    int answer = wrote ? child_read_answer(ttyfd, sock) : 0;
    if (!answer) {
        child_send_response(sock, &req, TTY_ELEV_STATUS_CANCELLED, 0,
                            plen, psha, 0, NULL, NULL);
        close(basefd); close(dirfd); close(ttyfd);
        free(path); free(requested);
        tty_secure_zero(payload, plen); free(payload);
        close(sock);
        return TTY_ELEV_EXIT_CANCELLED;
    }

    sigset_t block;
    sigemptyset(&block);
    sigaddset(&block, SIGINT);
    sigaddset(&block, SIGQUIT);
    sigaddset(&block, SIGTERM);
    sigaddset(&block, SIGHUP);
    sigaddset(&block, SIGTSTP);
    sigprocmask(SIG_BLOCK, &block, NULL);

    uint32_t we = 0;
    if (!tty_file_elev_revalidate(dirfd, basefd, leaf, &baseline, &we)) {
        child_send_response(sock, &req, TTY_ELEV_STATUS_CHANGED,
                            we ? we : (uint32_t)ESTALE, plen, psha, 0, NULL,
                            NULL);
        close(basefd); close(dirfd); close(ttyfd);
        free(path); free(requested);
        tty_secure_zero(payload, plen); free(payload);
        close(sock);
        return TTY_ELEV_EXIT_CHANGED;
    }
    TtyFileIdent fin;
    uint8_t fsha[32];
    memset(&fin, 0, sizeof fin);
    memset(fsha, 0, sizeof fsha);
    TtyElevWriteResult wr = tty_file_elev_write(dirfd, basefd, leaf, &baseline,
                                                payload, plen, psha, &fin,
                                                fsha, &we);
    uint32_t status = TTY_ELEV_STATUS_WRITE_FAILED;
    int exit_code = TTY_ELEV_EXIT_WRITE_FAILED;
    switch (wr) {
    case TTY_ELEV_WRITE_OK:
        status = TTY_ELEV_STATUS_OK;
        exit_code = TTY_ELEV_EXIT_OK;
        break;
    case TTY_ELEV_WRITE_NOT_DURABLE:
        status = TTY_ELEV_STATUS_NOT_DURABLE;
        exit_code = TTY_ELEV_EXIT_WRITE_FAILED;
        break;
    case TTY_ELEV_WRITE_CHANGED:
        status = TTY_ELEV_STATUS_CHANGED;
        exit_code = TTY_ELEV_EXIT_CHANGED;
        break;
    case TTY_ELEV_WRITE_VERIFY_FAILED:
        status = TTY_ELEV_STATUS_VERIFY_FAILED;
        exit_code = TTY_ELEV_EXIT_VERIFY_FAILED;
        break;
    case TTY_ELEV_WRITE_FAILED:
    default:
        status = TTY_ELEV_STATUS_WRITE_FAILED;
        exit_code = TTY_ELEV_EXIT_WRITE_FAILED;
        break;
    }
    bool has_final = wr == TTY_ELEV_WRITE_OK || wr == TTY_ELEV_WRITE_NOT_DURABLE;
    child_send_response(sock, &req, status, we, plen, psha,
                        has_final ? plen : 0, has_final ? fsha : NULL,
                        has_final ? &fin : NULL);
    close(basefd);
    close(dirfd);
    close(ttyfd);
    close(sock);
    free(path);
    free(requested);
    tty_secure_zero(payload, plen);
    free(payload);
    tty_secure_zero(&req, sizeof req);
    tty_secure_zero(psha, sizeof psha);
    tty_secure_zero(fsha, sizeof fsha);
    return exit_code;
}

#else /* !__linux__ */

TtyElevPre tty_elevate_preflight(const char *path, char *out_canon,
                                 size_t canon_cap)
{
    if (g_have_backend && g_backend.preflight)
        return g_backend.preflight(g_backend.ud, path, out_canon, canon_cap);
    (void)path;
    if (out_canon && canon_cap) out_canon[0] = 0;
    return TTY_ELEV_PRE_NOT_ELIGIBLE;
}

void tty_elevate_run(const char *canonical, const char *requested,
                     const uint8_t *bytes, size_t len, TtyElevOutcome *out)
{
    if (g_have_backend && g_backend.run) {
        g_backend.run(g_backend.ud, canonical, requested, bytes, len, out);
        return;
    }
    (void)canonical; (void)requested; (void)bytes; (void)len;
    if (out) {
        memset(out, 0, sizeof *out);
        out->result = TTY_ELEV_RES_FAILED;
        out->err_no = (uint32_t)ENOSYS;
    }
}

int tty_elevate_child_main(const char *socket_path)
{
    (void)socket_path;
    tty_diag_eprintf("br4: elevated save is not supported on this platform\n");
    return TTY_ELEV_EXIT_BAD_REQUEST;
}

bool tty_elevate_peer_matches(int fd, uint32_t expected_uid)
{
    (void)fd; (void)expected_uid;
    return false;
}

bool tty_elevate_debug_reap(pid_t pid, int wait_ms, int *out_status)
{
    (void)pid; (void)wait_ms;
    if (out_status) *out_status = 0;
    return false;
}

#endif
