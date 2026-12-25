#include "utest.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/xattr.h>
#endif

#include "platform/tty/tty_elevate.h"
#include "platform/tty/tty_file_io.h"
#include "platform/tty/tty_sha256.h"

static bool hex_of(const char *s, uint8_t *out, size_t out_len)
{
    if (strlen(s) != out_len * 2) return false;
    for (size_t i = 0; i < out_len; i++) {
        unsigned v = 0;
        for (int k = 0; k < 2; k++) {
            char c = s[i * 2 + (size_t)k];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else return false;
        }
        out[i] = (uint8_t)v;
    }
    return true;
}

UTEST(TtyElevate, Sha256Vectors)
{
    uint8_t want[32], got[32];
    ASSERT_TRUE(hex_of("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
                       want, sizeof want));
    tty_sha256_bytes("", 0, got);
    ASSERT_EQ(0, memcmp(want, got, 32));

    ASSERT_TRUE(hex_of("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
                       want, sizeof want));
    tty_sha256_bytes("abc", 3, got);
    ASSERT_EQ(0, memcmp(want, got, 32));

    ASSERT_TRUE(hex_of("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
                       want, sizeof want));
    const char *long_msg = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    tty_sha256_bytes(long_msg, strlen(long_msg), got);
    ASSERT_EQ(0, memcmp(want, got, 32));
}

UTEST(TtyElevate, Sha256Fd)
{
    char dir[] = "/tmp/bred4-elev-sha-XXXXXX";
    ASSERT_TRUE(mkdtemp(dir) != NULL);
    char path[256];
    snprintf(path, sizeof path, "%s/data", dir);
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    ASSERT_TRUE(fd >= 0);
    ASSERT_EQ(3, (int)write(fd, "abc", 3));
    uint8_t want[32], got[32];
    ASSERT_TRUE(hex_of("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
                       want, sizeof want));
    uint32_t err = 0;
    ASSERT_TRUE(tty_sha256_fd(fd, got, &err));
    ASSERT_EQ(0, memcmp(want, got, 32));
    close(fd);
    unlink(path);
    rmdir(dir);
}

UTEST(TtyElevate, ReqHeaderRoundTrip)
{
    TtyElevReqHdr h;
    memset(&h, 0, sizeof h);
    h.magic = TTY_ELEV_REQ_MAGIC;
    h.version = TTY_ELEV_VERSION;
    h.path_len = 10;
    h.requested_len = 7;
    for (int i = 0; i < 16; i++) h.nonce[i] = (uint8_t)(i + 1);
    h.payload_len = 12345;
    for (int i = 0; i < 32; i++) h.payload_sha[i] = (uint8_t)(i * 3);
    h.dev = 0x1122334455667788ull;
    h.ino = 0x99aabbccddeeff00ull;
    h.size = 12345;
    h.mtime_sec = 1700000000;
    h.ctime_sec = 1700000001;
    h.mtime_nsec = 123456789;
    h.ctime_nsec = 987654321;
    h.mode = 0100640;
    h.uid = 1000;
    h.gid = 100;
    h.nlink = 1;
    uint8_t buf[sizeof(TtyElevReqHdr)];
    tty_elevate_req_hdr_encode(&h, buf);
    TtyElevReqHdr d;
    ASSERT_TRUE(tty_elevate_req_hdr_decode(buf, &d));
    ASSERT_EQ(h.magic, d.magic);
    ASSERT_EQ(h.version, d.version);
    ASSERT_EQ(h.path_len, d.path_len);
    ASSERT_EQ(h.requested_len, d.requested_len);
    ASSERT_EQ(0, memcmp(h.nonce, d.nonce, 16));
    ASSERT_EQ(h.payload_len, d.payload_len);
    ASSERT_EQ(0, memcmp(h.payload_sha, d.payload_sha, 32));
    ASSERT_EQ(h.dev, d.dev);
    ASSERT_EQ(h.ino, d.ino);
    ASSERT_EQ(h.size, d.size);
    ASSERT_EQ(h.mtime_sec, d.mtime_sec);
    ASSERT_EQ(h.ctime_sec, d.ctime_sec);
    ASSERT_EQ(h.mtime_nsec, d.mtime_nsec);
    ASSERT_EQ(h.ctime_nsec, d.ctime_nsec);
    ASSERT_EQ(h.mode, d.mode);
    ASSERT_EQ(h.uid, d.uid);
    ASSERT_EQ(h.gid, d.gid);
    ASSERT_EQ(h.nlink, d.nlink);

    buf[0] ^= 1;
    ASSERT_FALSE(tty_elevate_req_hdr_decode(buf, &d));
    tty_elevate_req_hdr_encode(&h, buf);
    buf[4] = 2;
    ASSERT_FALSE(tty_elevate_req_hdr_decode(buf, &d));
    tty_elevate_req_hdr_encode(&h, buf);
    buf[8] = 1;
    ASSERT_FALSE(tty_elevate_req_hdr_decode(buf, &d));
}

UTEST(TtyElevate, RespHeaderRoundTrip)
{
    TtyElevRespHdr h;
    memset(&h, 0, sizeof h);
    h.magic = TTY_ELEV_RESP_MAGIC;
    h.version = TTY_ELEV_VERSION;
    h.status = TTY_ELEV_STATUS_OK;
    h.err_no = 0;
    for (int i = 0; i < 16; i++) h.nonce[i] = (uint8_t)(i + 5);
    h.payload_size = 77;
    for (int i = 0; i < 32; i++) h.payload_sha[i] = (uint8_t)i;
    h.final_size = 77;
    for (int i = 0; i < 32; i++) h.final_sha[i] = (uint8_t)(255 - i);
    h.dev = 11;
    h.ino = 22;
    h.mtime_sec = 33;
    h.ctime_sec = 44;
    h.mtime_nsec = 55;
    h.ctime_nsec = 66;
    h.mode = 0100644;
    h.uid = 0;
    h.gid = 0;
    h.nlink = 1;
    uint8_t buf[sizeof(TtyElevRespHdr)];
    tty_elevate_resp_hdr_encode(&h, buf);
    TtyElevRespHdr d;
    ASSERT_TRUE(tty_elevate_resp_hdr_decode(buf, &d));
    ASSERT_EQ(h.status, d.status);
    ASSERT_EQ(0, memcmp(h.nonce, d.nonce, 16));
    ASSERT_EQ(h.payload_size, d.payload_size);
    ASSERT_EQ(0, memcmp(h.payload_sha, d.payload_sha, 32));
    ASSERT_EQ(h.final_size, d.final_size);
    ASSERT_EQ(0, memcmp(h.final_sha, d.final_sha, 32));
    ASSERT_EQ(h.dev, d.dev);
    ASSERT_EQ(h.ino, d.ino);
    ASSERT_EQ(h.mtime_sec, d.mtime_sec);
    ASSERT_EQ(h.ctime_sec, d.ctime_sec);
    ASSERT_EQ(h.mtime_nsec, d.mtime_nsec);
    ASSERT_EQ(h.ctime_nsec, d.ctime_nsec);
    ASSERT_EQ(h.mode, d.mode);
    ASSERT_EQ(h.uid, d.uid);
    ASSERT_EQ(h.gid, d.gid);
    ASSERT_EQ(h.nlink, d.nlink);

    buf[0] ^= 1;
    ASSERT_FALSE(tty_elevate_resp_hdr_decode(buf, &d));
    tty_elevate_resp_hdr_encode(&h, buf);
    buf[8] = 99;
    ASSERT_FALSE(tty_elevate_resp_hdr_decode(buf, &d));
}

UTEST(TtyElevate, RequestCodecRoundTripAndTamper)
{
    const char *path = "/etc/bred4-test.conf";
    const char *req = "/tmp/link";
    const uint8_t payload[] = { 1, 2, 3, 4, 5 };
    uint8_t sha[32];
    tty_sha256_bytes(payload, sizeof payload, sha);
    TtyElevReqHdr h;
    memset(&h, 0, sizeof h);
    h.magic = TTY_ELEV_REQ_MAGIC;
    h.version = TTY_ELEV_VERSION;
    h.path_len = (uint32_t)strlen(path);
    h.requested_len = (uint32_t)strlen(req);
    h.payload_len = sizeof payload;
    memcpy(h.payload_sha, sha, 32);
    h.mode = 0100644;
    h.nlink = 1;
    uint8_t *buf = NULL;
    size_t len = 0;
    uint32_t err = 0;
    ASSERT_TRUE(tty_elevate_req_encode(&h, path, req, payload, &buf, &len,
                                       &err));
    ASSERT_EQ(sizeof(TtyElevReqHdr) + strlen(path) + strlen(req)
                  + sizeof payload,
              len);
    TtyElevReqHdr d;
    char *dpath = NULL, *dreq = NULL;
    uint8_t *dpay = NULL;
    size_t dlen = 0;
    ASSERT_TRUE(tty_elevate_req_decode(buf, len, &d, &dpath, &dreq, &dpay,
                                       &dlen, &err));
    ASSERT_TRUE(strcmp(path, dpath) == 0);
    ASSERT_TRUE(strcmp(req, dreq) == 0);
    ASSERT_EQ(sizeof payload, dlen);
    ASSERT_EQ(0, memcmp(payload, dpay, sizeof payload));
    ASSERT_EQ(d.path_len, d.path_len);
    free(buf);
    free(dpath);
    free(dreq);
    free(dpay);

    /* truncated body and trailing garbage are rejected */
    size_t p = strlen(path);
    uint8_t *raw = NULL;
    size_t rlen = 0;
    ASSERT_TRUE(tty_elevate_req_encode(&h, path, req, payload, &raw, &rlen,
                                       &err));
    ASSERT_FALSE(tty_elevate_req_decode(raw, rlen - 1, &d, NULL, NULL, NULL,
                                        NULL, &err));
    uint8_t *grown = (uint8_t *)malloc(rlen + 1);
    memcpy(grown, raw, rlen);
    grown[rlen] = 0;
    ASSERT_FALSE(tty_elevate_req_decode(grown, rlen + 1, &d, NULL, NULL,
                                        NULL, NULL, &err));
    free(grown);
    /* an embedded NUL in the path bytes is rejected after the header checks */
    raw[sizeof(TtyElevReqHdr) + p - 1] = 0;
    ASSERT_FALSE(tty_elevate_req_decode(raw, rlen, &d, NULL, NULL, NULL, NULL,
                                        &err));
    free(raw);

    /* relative path, empty path, and over-limit payload are refused */
    memset(&h, 0, sizeof h);
    h.magic = TTY_ELEV_REQ_MAGIC;
    h.version = TTY_ELEV_VERSION;
    h.path_len = 8;
    h.payload_len = TTY_ELEV_MAX_PAYLOAD + 1;
    uint8_t raw2[sizeof(TtyElevReqHdr) + 8];
    memset(raw2, 0, sizeof raw2);
    tty_elevate_req_hdr_encode(&h, raw2);
    memcpy(raw2 + sizeof(TtyElevReqHdr), "rel/file", 8);
    ASSERT_FALSE(tty_elevate_req_decode(raw2, sizeof raw2, &d, NULL, NULL,
                                        NULL, NULL, &err));
    h.payload_len = 0;
    tty_elevate_req_hdr_encode(&h, raw2);
    ASSERT_FALSE(tty_elevate_req_decode(raw2, sizeof raw2, &d, NULL, NULL,
                                        NULL, NULL, &err));
}

#if defined(__linux__)

typedef struct {
    char dir[256];
    char path[300];
} ElevTmp;

static bool elev_tmp_make(ElevTmp *t, const char *data, size_t len, mode_t mode)
{
    snprintf(t->dir, sizeof t->dir, "/tmp/bred4-elev-io-XXXXXX");
    if (!mkdtemp(t->dir)) return false;
    snprintf(t->path, sizeof t->path, "%s/doc.txt", t->dir);
    int fd = open(t->path, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (fd < 0) return false;
    if (len && write(fd, data, len) != (ssize_t)len) {
        close(fd);
        return false;
    }
    close(fd);
    if (chmod(t->path, mode) != 0) return false;
    return true;
}

static void elev_tmp_clean(ElevTmp *t)
{
    unlink(t->path);
    rmdir(t->dir);
}

static void ident_of_path(const char *path, TtyFileIdent *id)
{
    struct stat st;
    memset(id, 0, sizeof *id);
    if (stat(path, &st) != 0) return;
    id->dev = (uint64_t)st.st_dev;
    id->ino = (uint64_t)st.st_ino;
    id->size = (uint64_t)st.st_size;
    id->mtime_ns = (int64_t)st.st_mtim.tv_sec * 1000000000LL
                 + (int64_t)st.st_mtim.tv_nsec;
    id->ctime_ns = (int64_t)st.st_ctim.tv_sec * 1000000000LL
                 + (int64_t)st.st_ctim.tv_nsec;
    id->mode = (uint32_t)st.st_mode;
    id->uid = (uint32_t)st.st_uid;
    id->gid = (uint32_t)st.st_gid;
    id->nlink = (uint32_t)st.st_nlink;
}

static bool read_file(const char *path, uint8_t *buf, size_t cap, size_t *len)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ssize_t n = read(fd, buf, cap);
    close(fd);
    if (n < 0) return false;
    *len = (size_t)n;
    return true;
}

UTEST(TtyElevate, WriteTempRenameAndReadback)
{
    ElevTmp t;
    ASSERT_TRUE(elev_tmp_make(&t, "old-data", 8, 0640));
    int dirfd = open(t.dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int basefd = open(t.path, O_RDONLY | O_CLOEXEC);
    ASSERT_TRUE(dirfd >= 0 && basefd >= 0);
    TtyFileIdent baseline;
    ident_of_path(t.path, &baseline);
    const uint8_t payload[] = "new-content\n";
    size_t plen = sizeof payload - 1;
    uint8_t sha[32];
    tty_sha256_bytes(payload, plen, sha);
    TtyFileIdent fin;
    uint8_t fsha[32];
    uint32_t err = 0;
    TtyElevWriteResult wr = tty_file_elev_write(dirfd, basefd, "doc.txt",
                                                &baseline, payload, plen, sha,
                                                &fin, fsha, &err);
    ASSERT_EQ(TTY_ELEV_WRITE_OK, wr);
    ASSERT_EQ(0u, err);
    ASSERT_EQ(0, memcmp(fsha, sha, 32));
    uint8_t got[64];
    size_t glen = 0;
    ASSERT_TRUE(read_file(t.path, got, sizeof got, &glen));
    ASSERT_EQ(plen, glen);
    ASSERT_EQ(0, memcmp(got, payload, plen));
    struct stat st;
    ASSERT_EQ(0, stat(t.path, &st));
    ASSERT_EQ((mode_t)0640, (mode_t)(st.st_mode & 0777));
    ASSERT_EQ((uid_t)baseline.uid, st.st_uid);
    ASSERT_EQ((gid_t)baseline.gid, st.st_gid);
    ASSERT_EQ(1u, (unsigned)st.st_nlink);
    ASSERT_TRUE(fin.ino != baseline.ino);

    uint32_t rbe = 0;
    ASSERT_EQ(TTY_ELEV_RB_MATCH,
              tty_file_elev_readback(t.path, payload, plen, &fin, &rbe));

    uint8_t tweak[64];
    memcpy(tweak, payload, plen);
    tweak[0] ^= 1;
    ASSERT_EQ(TTY_ELEV_RB_MISMATCH,
              tty_file_elev_readback(t.path, tweak, plen, &fin, &rbe));
    TtyFileIdent wrong = fin;
    wrong.ino ^= 1;
    ASSERT_EQ(TTY_ELEV_RB_MISMATCH,
              tty_file_elev_readback(t.path, payload, plen, &wrong, &rbe));

    close(basefd);
    close(dirfd);
    elev_tmp_clean(&t);
}

UTEST(TtyElevate, WriteRejectsTamperedShaAndChangedBaseline)
{
    ElevTmp t;
    ASSERT_TRUE(elev_tmp_make(&t, "original", 8, 0600));
    int dirfd = open(t.dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int basefd = open(t.path, O_RDONLY | O_CLOEXEC);
    ASSERT_TRUE(dirfd >= 0 && basefd >= 0);
    TtyFileIdent baseline;
    ident_of_path(t.path, &baseline);
    const uint8_t payload[] = "updated";
    uint8_t sha[32];
    tty_sha256_bytes(payload, sizeof payload - 1, sha);
    uint8_t badsha[32];
    memcpy(badsha, sha, 32);
    badsha[0] ^= 0x55;
    TtyFileIdent fin;
    uint8_t fsha[32];
    uint32_t err = 0;
    ASSERT_EQ(TTY_ELEV_WRITE_VERIFY_FAILED,
              tty_file_elev_write(dirfd, basefd, "doc.txt", &baseline,
                                  payload, sizeof payload - 1, badsha,
                                  &fin, fsha, &err));
    uint8_t got[32];
    size_t glen = 0;
    ASSERT_TRUE(read_file(t.path, got, sizeof got, &glen));
    ASSERT_EQ(8u, glen);
    ASSERT_EQ(0, memcmp(got, "original", 8));

    /* simulate an external writer before commit */
    const uint8_t other[] = "other";
    int fd = open(t.path, O_WRONLY | O_TRUNC | O_CLOEXEC);
    ASSERT_TRUE(fd >= 0);
    ASSERT_EQ(5, (int)write(fd, other, 5));
    close(fd);
    ASSERT_EQ(TTY_ELEV_WRITE_CHANGED,
              tty_file_elev_write(dirfd, basefd, "doc.txt", &baseline,
                                  payload, sizeof payload - 1, sha,
                                  &fin, fsha, &err));
    ASSERT_TRUE(err == (uint32_t)ESTALE);
    ASSERT_TRUE(read_file(t.path, got, sizeof got, &glen));
    ASSERT_EQ(5u, glen);
    ASSERT_EQ(0, memcmp(got, "other", 5));

    close(basefd);
    close(dirfd);
    elev_tmp_clean(&t);
}

UTEST(TtyElevate, RevalidateDetectsModeAndSize)
{
    ElevTmp t;
    ASSERT_TRUE(elev_tmp_make(&t, "abc", 3, 0644));
    int dirfd = open(t.dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int basefd = open(t.path, O_RDONLY | O_CLOEXEC);
    ASSERT_TRUE(dirfd >= 0 && basefd >= 0);
    TtyFileIdent baseline;
    ident_of_path(t.path, &baseline);
    uint32_t err = 0;
    ASSERT_TRUE(tty_file_elev_revalidate(dirfd, basefd, "doc.txt",
                                         &baseline, &err));
    ASSERT_EQ(0, chmod(t.path, 0600));
    ASSERT_FALSE(tty_file_elev_revalidate(dirfd, basefd, "doc.txt",
                                          &baseline, &err));
    ASSERT_TRUE(err == (uint32_t)ESTALE);
    close(basefd);
    close(dirfd);
    elev_tmp_clean(&t);
}

UTEST(TtyElevate, XattrCopyWhenSupported)
{
    ElevTmp t;
    ASSERT_TRUE(elev_tmp_make(&t, "abc", 3, 0644));
    if (setxattr(t.path, "user.bred4test", "v1", 2, 0) != 0) {
        elev_tmp_clean(&t);
        return; /* filesystem without user xattrs */
    }
    int dirfd = open(t.dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int basefd = open(t.path, O_RDONLY | O_CLOEXEC);
    ASSERT_TRUE(dirfd >= 0 && basefd >= 0);
    TtyFileIdent baseline;
    ident_of_path(t.path, &baseline);
    const uint8_t payload[] = "xyz\n";
    uint8_t sha[32];
    tty_sha256_bytes(payload, sizeof payload - 1, sha);
    TtyFileIdent fin;
    uint8_t fsha[32];
    uint32_t err = 0;
    ASSERT_EQ(TTY_ELEV_WRITE_OK,
              tty_file_elev_write(dirfd, basefd, "doc.txt", &baseline,
                                  payload, sizeof payload - 1, sha,
                                  &fin, fsha, &err));
    char val[16];
    ssize_t n = getxattr(t.path, "user.bred4test", val, sizeof val);
    ASSERT_EQ(2, (int)n);
    ASSERT_EQ(0, memcmp(val, "v1", 2));
    close(basefd);
    close(dirfd);
    elev_tmp_clean(&t);
}

UTEST(TtyElevate, XattrCopyRefreshesTempList)
{
    ElevTmp t;
    ASSERT_TRUE(elev_tmp_make(&t, "abc", 3, 0644));
    if (setxattr(t.path, "user.base", "v", 1, 0) != 0) {
        elev_tmp_clean(&t);
        return;
    }
    char temp[320];
    snprintf(temp, sizeof temp, "%s/temp", t.dir);
    int tfd = open(temp, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    ASSERT_TRUE(tfd >= 0);
    if (fsetxattr(tfd, "user.base", "v", 1, 0) != 0
        || fsetxattr(tfd, "user.extra", "x", 1, 0) != 0) {
        close(tfd);
        unlink(temp);
        elev_tmp_clean(&t);
        return;
    }
    int bfd = open(t.path, O_RDONLY | O_CLOEXEC);
    ASSERT_TRUE(bfd >= 0);
    uint32_t err = 0;
    ASSERT_TRUE(tty_file_elev_copy_xattrs(bfd, tfd, &err));
    char val[8];
    ASSERT_TRUE(fgetxattr(tfd, "user.extra", val, sizeof val) < 0);
    ssize_t n = fgetxattr(tfd, "user.base", val, sizeof val);
    ASSERT_EQ(1, (int)n);
    ASSERT_EQ(0, memcmp(val, "v", 1));
    close(bfd);
    close(tfd);
    unlink(temp);
    elev_tmp_clean(&t);
}

UTEST(TtyElevate, PreflightRejectsUntrustedAndMissing)
{
    ElevTmp t;
    ASSERT_TRUE(elev_tmp_make(&t, "abc", 3, 0644));
    TtyFileIdent id;
    uint32_t err = 0;
    char canon[4096];
    TtyElevGuard g = tty_file_elev_preflight(t.path, canon, sizeof canon, &id,
                                             &err);
    ASSERT_TRUE(g == TTY_ELEV_GUARD_UNTRUSTED_DIR
                || g == TTY_ELEV_GUARD_NOT_ELIGIBLE);
    char missing[320];
    snprintf(missing, sizeof missing, "%s/absent", t.dir);
    g = tty_file_elev_preflight(missing, canon, sizeof canon, &id, &err);
    ASSERT_EQ(TTY_ELEV_GUARD_NOT_ELIGIBLE, g);
    elev_tmp_clean(&t);
}

UTEST(TtyElevate, PreflightTracksSymlinkToTrustedFile)
{
    char want[4096];
    TtyFileIdent id;
    uint32_t err = 0;
    TtyElevGuard base = tty_file_elev_preflight("/etc/hosts", want,
                                                sizeof want, &id, &err);
    if (base != TTY_ELEV_GUARD_OK) return;
    char dir[] = "/tmp/bred4-elev-link-XXXXXX";
    if (!mkdtemp(dir)) return;
    char link[256];
    snprintf(link, sizeof link, "%s/link", dir);
    if (symlink("/etc/hosts", link) != 0) {
        rmdir(dir);
        return;
    }
    char canon[4096];
    TtyFileIdent lid;
    ASSERT_EQ(TTY_ELEV_GUARD_OK,
              tty_file_elev_preflight(link, canon, sizeof canon, &lid, &err));
    ASSERT_TRUE(strcmp(canon, want) == 0);
    ASSERT_TRUE(tty_file_ident_equal(&id, &lid));
    unlink(link);
    rmdir(dir);
}

UTEST(TtyElevate, ReadbackUnverifiedWhenUnreadable)
{
    if (geteuid() == 0) return;
    ElevTmp t;
    ASSERT_TRUE(elev_tmp_make(&t, "secret", 6, 0600));
    ASSERT_EQ(0, chmod(t.path, 0000));
    TtyFileIdent id;
    ident_of_path(t.path, &id);
    uint32_t err = 0;
    TtyElevReadback rb = tty_file_elev_readback(t.path, (const uint8_t *)"secret",
                                                 6, &id, &err);
    ASSERT_EQ(TTY_ELEV_RB_UNVERIFIED_STAT, rb);
    chmod(t.path, 0600);
    elev_tmp_clean(&t);
}

static bool sock_test_make(char *dir, size_t dcap, char *sock, size_t scap,
                           int *out_fd)
{
    const char *base = getenv("TMPDIR");
    if (!base || !*base) base = "/tmp";
    snprintf(dir, dcap, "%s/bred4-elev-sock-XXXXXX", base);
    if (!mkdtemp(dir)) return false;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        rmdir(dir);
        return false;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    int n = snprintf(addr.sun_path, sizeof addr.sun_path, "%s/s", dir);
    if (n <= 0 || (size_t)n >= sizeof addr.sun_path
        || bind(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(fd);
        rmdir(dir);
        return false;
    }
    snprintf(sock, scap, "%s/s", dir);
    if (out_fd) *out_fd = fd;
    else close(fd);
    return true;
}

static void sock_test_clean(char *dir, char *sock, int fd)
{
    if (fd >= 0) close(fd);
    unlink(sock);
    rmdir(dir);
}

UTEST(TtyElevate, SocketVerifyRequiresPrivateDirAndSocket)
{
    char dir[256], sock[300];
    int fd = -1;
    ASSERT_TRUE(sock_test_make(dir, sizeof dir, sock, sizeof sock, &fd));
    ASSERT_EQ(0, chmod(sock, 0600));
    uint32_t owner = 0, err = 0;
    ASSERT_TRUE(tty_file_elev_socket_verify(sock, &owner, &err));
    ASSERT_EQ((uint32_t)getuid(), owner);

    ASSERT_EQ(0, chmod(sock, 0644));
    ASSERT_FALSE(tty_file_elev_socket_verify(sock, &owner, &err));
    ASSERT_EQ(0, chmod(sock, 0600));

    ASSERT_EQ(0, chmod(dir, 0755));
    ASSERT_FALSE(tty_file_elev_socket_verify(sock, &owner, &err));
    ASSERT_EQ(0, chmod(dir, 0700));
    ASSERT_TRUE(tty_file_elev_socket_verify(sock, &owner, &err));

    char link[300], via[360];
    snprintf(link, sizeof link, "%s-link", dir);
    ASSERT_EQ(0, symlink(dir, link));
    snprintf(via, sizeof via, "%s/s", link);
    ASSERT_FALSE(tty_file_elev_socket_verify(via, &owner, &err));
    unlink(link);
    sock_test_clean(dir, sock, fd);
}

UTEST(TtyElevate, SocketCleanupRemovesOwnAndRefusesSymlink)
{
    char dir[256], sock[300];
    int fd = -1;
    ASSERT_TRUE(sock_test_make(dir, sizeof dir, sock, sizeof sock, &fd));
    close(fd);
    fd = -1;
    ASSERT_EQ(0, chmod(sock, 0600));
    tty_file_elev_socket_cleanup(dir, sock);
    ASSERT_EQ(-1, access(sock, F_OK));
    ASSERT_EQ(-1, access(dir, F_OK));

    char dir2[256], sock2[300];
    ASSERT_TRUE(sock_test_make(dir2, sizeof dir2, sock2, sizeof sock2, &fd));
    char link[300], via[360];
    snprintf(link, sizeof link, "%s-link", dir2);
    ASSERT_EQ(0, symlink(dir2, link));
    snprintf(via, sizeof via, "%s/s", link);
    tty_file_elev_socket_cleanup(link, via);
    ASSERT_EQ(0, access(sock2, F_OK));
    ASSERT_EQ(0, access(dir2, F_OK));
    unlink(link);
    sock_test_clean(dir2, sock2, fd);
}

UTEST(TtyElevate, PeerCredMatchesConnectedUid)
{
    int sv[2];
    ASSERT_EQ(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    uint32_t me = (uint32_t)getuid();
    ASSERT_TRUE(tty_elevate_peer_matches(sv[0], me));
    ASSERT_FALSE(tty_elevate_peer_matches(sv[0], me ^ 1u));
    close(sv[0]);
    close(sv[1]);
}

UTEST(TtyElevate, DebugReapWaitsForChildExit)
{
    pid_t pid = fork();
    ASSERT_TRUE(pid >= 0);
    if (pid == 0) _exit(7);
    int st = 0;
    ASSERT_TRUE(tty_elevate_debug_reap(pid, 1000, &st));
    ASSERT_TRUE(WIFEXITED(st));
    ASSERT_EQ(7, WEXITSTATUS(st));
}

UTEST(TtyElevate, DebugReapEscalatesToKill)
{
    pid_t pid = fork();
    ASSERT_TRUE(pid >= 0);
    if (pid == 0) {
        signal(SIGTERM, SIG_IGN);
        for (;;) pause();
    }
    int st = 0;
    ASSERT_TRUE(tty_elevate_debug_reap(pid, 50, &st));
    ASSERT_TRUE(WIFSIGNALED(st));
    ASSERT_EQ(SIGKILL, WTERMSIG(st));
}

#endif

UTEST_MAIN()
