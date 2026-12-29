#if !defined(__APPLE__)
#define _XOPEN_SOURCE 700   /* posix_openpt/ptsname on glibc */
#define _DEFAULT_SOURCE
#endif
#include "utest.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include "platform/tty/tty_term.h"

#ifndef PENDIN
#define PENDIN 0
#endif

/*
 * The terminal seam: the contract is driven through a fake ops struct
 * (the POSIX implementation is a thin wrapper — only a non-NULL smoke
 * check here, never real termios calls: ctest may run with a live
 * stdin tty).
 */

typedef struct {
    int enters, leaves;
    int reads, writes, waits;
    int winch;
    bool raw_ok, size_ok;
    bool write_ok;
    int wait_rc;
    uint64_t now;
    const char *next_read;
} FakeTerm;

static bool fake_enter(void *ud)
{
    ((FakeTerm *)ud)->enters++;
    return ((FakeTerm *)ud)->raw_ok;
}

static void fake_leave(void *ud)
{
    ((FakeTerm *)ud)->leaves++;
}

static int fake_read(void *ud, uint8_t *buf, int cap)
{
    FakeTerm *f = (FakeTerm *)ud;
    f->reads++;
    if (!f->next_read) return 0;
    size_t n = strlen(f->next_read);
    if ((int)n > cap) n = (size_t)cap;
    memcpy(buf, f->next_read, n);
    f->next_read = NULL;
    return (int)n;
}

static bool fake_size(void *ud, int32_t *rows, int32_t *cols)
{
    (void)ud;
    if (!((FakeTerm *)ud)->size_ok) return false;
    *rows = 24;
    *cols = 80;
    return true;
}

static bool fake_winch(void *ud)
{
    FakeTerm *f = (FakeTerm *)ud;
    if (!f->winch) return false;
    f->winch--;
    return true;
}

static bool fake_write(void *ud, const uint8_t *bytes, int len)
{
    FakeTerm *f = (FakeTerm *)ud;
    f->writes++;
    return f->write_ok && bytes && len >= 0;
}

static int fake_wait(void *ud, int timeout_ms)
{
    FakeTerm *f = (FakeTerm *)ud;
    f->waits++;
    (void)timeout_ms;
    return f->wait_rc;
}

static uint64_t fake_now(void *ud)
{
    FakeTerm *f = (FakeTerm *)ud;
    return f->now;
}

UTEST(TtyTerm, PosixOpsSmoke)
{
    const BrdTtyOps *ops = tty_term_ops();
    ASSERT_TRUE(ops != NULL);
    ASSERT_TRUE(ops->raw_enter != NULL);
    ASSERT_TRUE(ops->raw_leave != NULL);
    ASSERT_TRUE(ops->read_bytes != NULL);
    ASSERT_TRUE(ops->get_size != NULL);
    ASSERT_TRUE(ops->winch_pop != NULL);
    ASSERT_TRUE(ops->write_out != NULL);
    ASSERT_TRUE(ops->wait_ms != NULL);
    ASSERT_TRUE(ops->now_us != NULL);
    /* consume-once semantics on the real flag (idle: no resize) */
    ASSERT_FALSE(ops->winch_pop(NULL));
}

UTEST(TtyTerm, FakeOpsContract)
{
    FakeTerm f = { .raw_ok = true, .size_ok = true, .write_ok = true,
                   .wait_rc = 1 };
    BrdTtyOps ops = { .ud = &f,
                      .raw_enter = fake_enter, .raw_leave = fake_leave,
                      .read_bytes = fake_read, .get_size = fake_size,
                      .winch_pop = fake_winch, .write_out = fake_write,
                      .wait_ms = fake_wait, .now_us = fake_now };

    ASSERT_TRUE(ops.raw_enter(ops.ud));
    ASSERT_EQ(1, f.enters);

    uint8_t buf[32];
    ASSERT_EQ(0, ops.read_bytes(ops.ud, buf, sizeof buf));
    ASSERT_EQ(1, f.reads);

    f.next_read = "\x1b[A";
    ASSERT_EQ(3, ops.read_bytes(ops.ud, buf, sizeof buf));
    ASSERT_EQ(0, memcmp(buf, "\x1b[A", 3));

    int32_t rows = 0, cols = 0;
    ASSERT_TRUE(ops.get_size(ops.ud, &rows, &cols));
    ASSERT_EQ(24, rows);
    ASSERT_EQ(80, cols);
    f.size_ok = false;
    ASSERT_FALSE(ops.get_size(ops.ud, &rows, &cols));

    ASSERT_FALSE(ops.winch_pop(ops.ud));
    f.winch = 2;
    ASSERT_TRUE(ops.winch_pop(ops.ud));
    ASSERT_TRUE(ops.winch_pop(ops.ud));
    ASSERT_FALSE(ops.winch_pop(ops.ud));   /* consumed once */

    ASSERT_TRUE(ops.write_out(ops.ud, (const uint8_t *)"x", 1));
    ASSERT_EQ(1, f.writes);
    f.write_ok = false;
    ASSERT_FALSE(ops.write_out(ops.ud, (const uint8_t *)"x", 1));

    ASSERT_EQ(1, ops.wait_ms(ops.ud, 16));
    ASSERT_EQ(1, f.waits);
    f.wait_rc = 0;
    ASSERT_EQ(0, ops.wait_ms(ops.ud, 16));
    f.wait_rc = -1;
    ASSERT_EQ(-1, ops.wait_ms(ops.ud, 16));

    f.now = 1234;
    ASSERT_EQ((uint64_t)1234, ops.now_us(ops.ud));

    ops.raw_leave(ops.ud);
    ASSERT_EQ(1, f.leaves);
}

UTEST(TtyTerm, EnterFailureStillLeaves)
{
    /* raw_enter refuses (e.g. stdin is not a tty): raw_leave must stay
     * harmless — the pairing is the caller's loop invariant */
    FakeTerm f = { .raw_ok = false };
    BrdTtyOps ops = { .ud = &f,
                      .raw_enter = fake_enter, .raw_leave = fake_leave,
                      .read_bytes = fake_read, .get_size = fake_size,
                      .winch_pop = fake_winch };
    ASSERT_FALSE(ops.raw_enter(ops.ud));
    ops.raw_leave(ops.ud);
    ASSERT_EQ(1, f.leaves);
}

UTEST(TtyTerm, RawModeOnPty)
{
    pid_t pid = fork();
    ASSERT_TRUE(pid >= 0);
    if (pid == 0) {
        int m = posix_openpt(O_RDWR | O_NOCTTY);
        if (m < 0) _exit(2);
        if (grantpt(m) != 0 || unlockpt(m) != 0) _exit(3);
        char *name = ptsname(m);
        if (!name) _exit(4);
        int s = open(name, O_RDWR | O_NOCTTY);
        if (s < 0) _exit(5);
        if (dup2(s, 0) < 0 || dup2(s, 1) < 0) _exit(6);
        struct termios orig;
        if (tcgetattr(0, &orig) != 0) _exit(7);
        const BrdTtyOps *ops = tty_term_ops();
        if (!ops->raw_enter(NULL)) _exit(8);
        struct termios raw;
        if (tcgetattr(0, &raw) != 0) _exit(9);
        if (raw.c_lflag & (ECHO | ECHONL | ICANON | ISIG | IEXTEN))
            _exit(10);
        if (raw.c_iflag & (IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR
                           | IGNCR | ICRNL | IXON))
            _exit(11);
        if (raw.c_oflag & OPOST) _exit(12);
        if ((raw.c_cflag & CSIZE) != CS8 || (raw.c_cflag & PARENB))
            _exit(13);
        if (raw.c_cc[VMIN] != 0 || raw.c_cc[VTIME] != 0) _exit(14);
        ops->raw_leave(NULL);
        struct termios back;
        if (tcgetattr(0, &back) != 0) _exit(15);
        if (back.c_iflag != orig.c_iflag || back.c_oflag != orig.c_oflag
            || back.c_cflag != orig.c_cflag)
            _exit(16);
        if ((back.c_lflag & ~(tcflag_t)PENDIN)
            != (orig.c_lflag & ~(tcflag_t)PENDIN))
            _exit(17);
        _exit(0);
    }
    int status = 0;
    ASSERT_TRUE(waitpid(pid, &status, 0) == pid);
    ASSERT_TRUE(WIFEXITED(status));
    ASSERT_EQ(0, WEXITSTATUS(status));
}

UTEST_MAIN()
