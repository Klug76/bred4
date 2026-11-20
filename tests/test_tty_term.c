#include "utest.h"
#include <string.h>

#include "platform/tty/tty_term.h"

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

UTEST_MAIN()
