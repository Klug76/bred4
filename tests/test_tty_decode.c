#include "utest.h"
#include <stdlib.h>
#include <string.h>

#include "platform/tty/tty_decode.h"

/*
 * Headless driving of the terminal input decoder: fixtures for the
 * xterm legacy sequences, kitty CSI u, modifyOtherKeys, bracketed
 * paste, the OSC 52 response and resize reports; the split-feed
 * invariant (byte-at-a-time == whole-buffer, modulo TEXT/PASTE run
 * boundaries which are an optimization, not semantics).
 */

#define ESC "\x1b"

typedef struct {
    BrdTtyEvKind kind;
    BrdTtyKey    key;
    uint32_t     mods;
    char         text[256];
    uint32_t     text_len;
    int32_t      rows, cols;
    bool         owned;
} RecEvent;

typedef struct {
    RecEvent v[64];
    int      n;
    int      fail;
} RecStream;

#define REEXPECT(stream, cond) do { if (!(cond)) (stream).fail++; } while (0)

static void rec_add(RecStream *s, const BrdTtyEvent *ev)
{
    REEXPECT(*s, s->n < 64);
    if (s->n >= 64) return;
    RecEvent *r = &s->v[s->n++];
    r->kind  = ev->kind;
    r->key   = ev->key;
    r->mods  = ev->mods;
    r->owned = ev->owned;
    r->rows  = ev->rows;
    r->cols  = ev->cols;
    r->text_len = 0;
    if (ev->kind == BRD_TTY_EV_TEXT || ev->kind == BRD_TTY_EV_PASTE
        || ev->kind == BRD_TTY_EV_OSC52) {
        const uint8_t *src = ev->bytes;
        uint32_t n = ev->len;
        if (ev->utf8_len) {
            src = ev->utf8;
            n = ev->utf8_len;
        }
        REEXPECT(*s, n <= sizeof r->text);
        if (n > sizeof r->text) n = (uint32_t)sizeof r->text;
        memcpy(r->text, src, n);
        r->text_len = n;
    }
}

/* Consecutive TEXT (same mods) and PASTE events merge: run boundaries
 * are a feed-size artifact, not semantics. */
static void rec_normalize(RecStream *s)
{
    int w = 0;
    for (int i = 0; i < s->n; i++) {
        if (w > 0) {
            RecEvent *prev = &s->v[w - 1];
            bool same = s->v[i].kind == prev->kind
                     && s->v[i].mods == prev->mods
                     && (s->v[i].kind == BRD_TTY_EV_TEXT
                         || s->v[i].kind == BRD_TTY_EV_PASTE);
            if (same && prev->text_len + s->v[i].text_len
                        <= sizeof prev->text) {
                memcpy(prev->text + prev->text_len, s->v[i].text,
                       s->v[i].text_len);
                prev->text_len += s->v[i].text_len;
                continue;
            }
        }
        if (w != i) s->v[w] = s->v[i];
        w++;
    }
    s->n = w;
}

/* Run one fixture through the decoder; split=true feeds one byte at a
 * time (with a flush at the end, as the caller's read timeout would). */
static void rec_run(RecStream *s, const char *bytes, bool split,
                    bool bracket)
{
    memset(s, 0, sizeof *s);
    BrdTtyDecode dec;
    tty_decode_init(&dec);
    dec.paste_bracketed = bracket;
    size_t n = strlen(bytes);
    if (split) {
        for (size_t i = 0; i < n; i++)
            tty_decode_feed(&dec, (const uint8_t *)bytes + i, 1);
    } else {
        tty_decode_feed(&dec, (const uint8_t *)bytes, (uint32_t)n);
    }
    tty_decode_flush(&dec);
    BrdTtyEvent ev;
    while (tty_decode_pop(&dec, &ev)) {
        rec_add(s, &ev);
        if (ev.owned) free((void *)ev.bytes);
    }
    tty_decode_close(&dec);
    rec_normalize(s);
}

static void rec_expect_key(RecStream *s, int idx, BrdTtyKey key,
                           uint32_t mods)
{
    REEXPECT(*s, s->n > idx);
    if (s->n <= idx) return;
    REEXPECT(*s, s->v[idx].kind == BRD_TTY_EV_KEY);
    REEXPECT(*s, s->v[idx].key == key);
    REEXPECT(*s, s->v[idx].mods == mods);
}

static void rec_expect_text(RecStream *s, int idx, uint32_t mods,
                            const char *text)
{
    REEXPECT(*s, s->n > idx);
    if (s->n <= idx) return;
    REEXPECT(*s, s->v[idx].kind == BRD_TTY_EV_TEXT);
    REEXPECT(*s, s->v[idx].mods == mods);
    REEXPECT(*s, s->v[idx].text_len == strlen(text));
    if (s->v[idx].text_len == strlen(text))
        REEXPECT(*s, memcmp(s->v[idx].text, text, s->v[idx].text_len) == 0);
}

UTEST(TtyDecode, ArrowsAndModifiers)
{
    RecStream s;
    rec_run(&s, ESC "[A" ESC "[B" ESC "[1;5C" ESC "[1;2D" ESC "OA" ESC "OB",
            false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(6, s.n);
    rec_expect_key(&s, 0, BRD_TTY_KEY_UP, 0);
    rec_expect_key(&s, 1, BRD_TTY_KEY_DOWN, 0);
    rec_expect_key(&s, 2, BRD_TTY_KEY_RIGHT, BRD_TTY_MOD_CTRL);
    rec_expect_key(&s, 3, BRD_TTY_KEY_LEFT, BRD_TTY_MOD_SHIFT);
    rec_expect_key(&s, 4, BRD_TTY_KEY_UP, 0);
    rec_expect_key(&s, 5, BRD_TTY_KEY_DOWN, 0);
}

UTEST(TtyDecode, HomeEndPageInsertDelete)
{
    RecStream s;
    rec_run(&s, ESC "[H" ESC "[F" ESC "[1~" ESC "[2~" ESC "[3~" ESC "[4~"
                 ESC "[5~" ESC "[6~" ESC "[7~" ESC "[8~" ESC "[3;5~",
            false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(11, s.n);
    rec_expect_key(&s, 0, BRD_TTY_KEY_HOME, 0);
    rec_expect_key(&s, 1, BRD_TTY_KEY_END, 0);
    rec_expect_key(&s, 2, BRD_TTY_KEY_HOME, 0);
    rec_expect_key(&s, 3, BRD_TTY_KEY_INSERT, 0);
    rec_expect_key(&s, 4, BRD_TTY_KEY_DELETE, 0);
    rec_expect_key(&s, 5, BRD_TTY_KEY_END, 0);
    rec_expect_key(&s, 6, BRD_TTY_KEY_PAGE_UP, 0);
    rec_expect_key(&s, 7, BRD_TTY_KEY_PAGE_DOWN, 0);
    rec_expect_key(&s, 8, BRD_TTY_KEY_HOME, 0);
    rec_expect_key(&s, 9, BRD_TTY_KEY_END, 0);
    rec_expect_key(&s, 10, BRD_TTY_KEY_DELETE, BRD_TTY_MOD_CTRL);
}

UTEST(TtyDecode, FunctionKeys)
{
    RecStream s;
    rec_run(&s, ESC "OP" ESC "OQ" ESC "OR" ESC "OS"
                 ESC "[15~" ESC "[17~" ESC "[18~" ESC "[19~" ESC "[20~"
                 ESC "[21~" ESC "[23~" ESC "[24~",
            false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(12, s.n);
    rec_expect_key(&s, 0, BRD_TTY_KEY_F1, 0);
    rec_expect_key(&s, 3, BRD_TTY_KEY_F4, 0);
    rec_expect_key(&s, 4, BRD_TTY_KEY_F5, 0);
    rec_expect_key(&s, 11, BRD_TTY_KEY_F12, 0);
}

UTEST(TtyDecode, CprIsNotF3)
{
    RecStream s;
    rec_run(&s, ESC "[1;2R" ESC "[12;40R", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(0, s.n);
}

UTEST(TtyDecode, Ss3F3StillWorks)
{
    RecStream s;
    rec_run(&s, ESC "OR", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    rec_expect_key(&s, 0, BRD_TTY_KEY_F3, 0);
}

UTEST(TtyDecode, InvalidCsiUCodepoints)
{
    RecStream s;
    rec_run(&s, ESC "[0u" ESC "[55296u" ESC "[1114112u"
                 ESC "[27;1;55296~",
            false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(0, s.n);

    rec_run(&s, ESC "[97u", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    rec_expect_text(&s, 0, 0, "a");
}

UTEST(TtyDecode, LinuxConsoleFunctionKeys)
{
    RecStream s;
    rec_run(&s, ESC "[[A" ESC "[[B" ESC "[[C" ESC "[[D" ESC "[[E",
            false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(5, s.n);
    rec_expect_key(&s, 0, BRD_TTY_KEY_F1, 0);
    rec_expect_key(&s, 1, BRD_TTY_KEY_F2, 0);
    rec_expect_key(&s, 2, BRD_TTY_KEY_F3, 0);
    rec_expect_key(&s, 3, BRD_TTY_KEY_F4, 0);
    rec_expect_key(&s, 4, BRD_TTY_KEY_F5, 0);
}

UTEST(TtyDecode, AltCyrillicLetter)
{
    RecStream s;
    rec_run(&s, ESC "\xd1\x8f", false, false);   /* Alt+YA (RU z key) */
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    rec_expect_text(&s, 0, BRD_TTY_MOD_ALT, "\xd1\x8f");

    /* the ESC + UTF-8 pair split across reads still assembles */
    rec_run(&s, ESC "\xd1\x8f", true, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    rec_expect_text(&s, 0, BRD_TTY_MOD_ALT, "\xd1\x8f");
}

UTEST(TtyDecode, EnterTabBackspace)
{
    RecStream s;
    rec_run(&s, "\r\n\t" ESC "[Z\x7f\x08", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(5, s.n);
    rec_expect_key(&s, 0, BRD_TTY_KEY_ENTER, 0);
    rec_expect_key(&s, 1, BRD_TTY_KEY_TAB, 0);
    rec_expect_key(&s, 2, BRD_TTY_KEY_TAB, BRD_TTY_MOD_SHIFT);
    rec_expect_key(&s, 3, BRD_TTY_KEY_BACKSPACE, 0);
    rec_expect_key(&s, 4, BRD_TTY_KEY_BACKSPACE, BRD_TTY_MOD_CTRL);
}

UTEST(TtyDecode, AltPrefixAndBareEscape)
{
    RecStream s;
    rec_run(&s, ESC "c", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    rec_expect_text(&s, 0, BRD_TTY_MOD_ALT, "c");

    rec_run(&s, ESC, false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);                       /* flush resolves the bare ESC */
    rec_expect_key(&s, 0, BRD_TTY_KEY_ESC, 0);
    rec_run(&s, ESC, true, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    rec_expect_key(&s, 0, BRD_TTY_KEY_ESC, 0);

    /* text after a flushed ESC keeps flowing */
    rec_run(&s, ESC "x", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    rec_expect_text(&s, 0, BRD_TTY_MOD_ALT, "x");
}

UTEST(TtyDecode, CtrlLetterNormalization)
{
    RecStream s;
    rec_run(&s, "\x01\x03\x1a\x1c\x00", false, false);
    ASSERT_EQ(0, s.fail);
    /* the recorder merges same-mod TEXT events: one ctrl-letter run */
    ASSERT_EQ(1, s.n);
    rec_expect_text(&s, 0, BRD_TTY_MOD_CTRL, "acz\\ ");
}

UTEST(TtyDecode, KittyCSIu)
{
    RecStream s;
    rec_run(&s, ESC "[97;5u" ESC "[13u" ESC "[27u" ESC "[127;2u"
                 ESC "[104u", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(5, s.n);
    rec_expect_text(&s, 0, BRD_TTY_MOD_CTRL, "a");
    rec_expect_key(&s, 1, BRD_TTY_KEY_ENTER, 0);
    rec_expect_key(&s, 2, BRD_TTY_KEY_ESC, 0);
    rec_expect_key(&s, 3, BRD_TTY_KEY_BACKSPACE, BRD_TTY_MOD_ALT);
    rec_expect_text(&s, 4, 0, "h");
}

UTEST(TtyDecode, ModifyOtherKeys)
{
    RecStream s;
    rec_run(&s, ESC "[27;5;99~" ESC "[27;1;13~", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(2, s.n);
    rec_expect_text(&s, 0, BRD_TTY_MOD_CTRL, "c");
    rec_expect_key(&s, 1, BRD_TTY_KEY_ENTER, 0);
}

UTEST(TtyDecode, ResizeReport)
{
    RecStream s;
    rec_run(&s, ESC "[8;24;80t", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    REEXPECT(s, s.v[0].kind == BRD_TTY_EV_RESIZE);
    REEXPECT(s, s.v[0].rows == 24);
    REEXPECT(s, s.v[0].cols == 80);
}

UTEST(TtyDecode, BracketedPaste)
{
    RecStream s;
    rec_run(&s, ESC "[200~hello world\n" ESC "[201~x", false, true);
    ASSERT_EQ(4, s.n);
    REEXPECT(s, s.v[0].kind == BRD_TTY_EV_PASTE_BEGIN);
    REEXPECT(s, s.v[1].kind == BRD_TTY_EV_PASTE);
    REEXPECT(s, s.v[1].text_len == 12);
    REEXPECT(s, memcmp(s.v[1].text, "hello world\n", 12) == 0);
    REEXPECT(s, s.v[2].kind == BRD_TTY_EV_PASTE_END);
    rec_expect_text(&s, 3, 0, "x");
    ASSERT_EQ(0, s.fail);

    /* the closer split across feeds */
    rec_run(&s, ESC "[200~ab" ESC "[2", true, true);
    ASSERT_EQ(2, s.n);
    REEXPECT(s, s.v[0].kind == BRD_TTY_EV_PASTE_BEGIN);
    REEXPECT(s, s.v[1].kind == BRD_TTY_EV_PASTE);
    REEXPECT(s, s.v[1].text_len == 2);
    ASSERT_EQ(0, s.fail);
    rec_run(&s, "01~def", false, true);
    /* fresh decoder: the split case must complete within one stream */
    {
        BrdTtyDecode dec;
        tty_decode_init(&dec);
        dec.paste_bracketed = true;
        tty_decode_feed(&dec, (const uint8_t *)ESC "[200~ab" ESC "[2", 11);
        tty_decode_feed(&dec, (const uint8_t *)"01~def", 6);
        tty_decode_flush(&dec);
        RecStream t;
        memset(&t, 0, sizeof t);
        BrdTtyEvent ev;
        while (tty_decode_pop(&dec, &ev)) rec_add(&t, &ev);
        tty_decode_close(&dec);
        rec_normalize(&t);
        ASSERT_EQ(4, t.n);
        REEXPECT(t, t.v[0].kind == BRD_TTY_EV_PASTE_BEGIN);
        REEXPECT(t, t.v[1].kind == BRD_TTY_EV_PASTE);
        REEXPECT(t, t.v[1].text_len == 2);
        REEXPECT(t, t.v[2].kind == BRD_TTY_EV_PASTE_END);
        REEXPECT(t, t.v[3].kind == BRD_TTY_EV_TEXT);
        REEXPECT(t, t.v[3].text_len == 3);
        REEXPECT(t, memcmp(t.v[3].text, "def", 3) == 0);
        ASSERT_EQ(0, t.fail);
    }
}

UTEST(TtyDecode, BracketedPasteOffIgnoresClosers)
{
    RecStream s;
    rec_run(&s, ESC "[200~ab" ESC "[201~cd", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);   /* the sequences are ignored: one text run abcd */
    rec_expect_text(&s, 0, 0, "abcd");
}

UTEST(TtyDecode, Utf8PassesThrough)
{
    RecStream s;
    rec_run(&s, "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"
                "\xE4\xBD\xA0\xE5\xA5\xBD", false, false);
    ASSERT_EQ(0, s.fail);
    /* same mods → one merged TEXT run carrying the raw bytes */
    ASSERT_EQ(1, s.n);
    rec_expect_text(&s, 0, 0,
                    "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"
                    "\xE4\xBD\xA0\xE5\xA5\xBD");
}

UTEST(TtyDecode, Utf8SplitByReadBoundary)
{
    /* one read ends on a lead byte: the decoder holds it for the tail,
     * so the core never sees a lone lead (two TEXT events would merge
     * in the recorder, so the boundaries are checked raw) */
    BrdTtyDecode d;
    tty_decode_init(&d);
    tty_decode_feed(&d, (const uint8_t *)"\xD0", 1);
    BrdTtyEvent ev;
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_feed(&d, (const uint8_t *)"\xBF", 1);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_TEXT, (int)ev.kind);
    ASSERT_EQ(2, (int)ev.utf8_len);
    ASSERT_EQ(0, memcmp(ev.utf8, "\xD0\xBF", 2));
    ASSERT_FALSE(tty_decode_pop(&d, &ev));

    /* a 4-byte scalar split in two reads holds three bytes */
    tty_decode_feed(&d, (const uint8_t *)"\xF0\x9F", 2);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_feed(&d, (const uint8_t *)"\x98\x80", 2);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ(4, (int)ev.utf8_len);
    ASSERT_EQ(0, memcmp(ev.utf8, "\xF0\x9F\x98\x80", 4));
    ASSERT_FALSE(tty_decode_pop(&d, &ev));

    /* a non-continuation resolves the held prefix as text */
    tty_decode_feed(&d, (const uint8_t *)"\xD0", 1);
    tty_decode_feed(&d, (const uint8_t *)"A", 1);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ(1, (int)ev.utf8_len);
    ASSERT_EQ(0, memcmp(ev.utf8, "\xD0", 1));
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ(1, (int)ev.len);
    ASSERT_EQ(0, memcmp(ev.bytes, "A", 1));

    tty_decode_close(&d);
}

UTEST(TtyDecode, EscEscInOneFeed)
{
    RecStream s;
    rec_run(&s, ESC ESC, false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(2, s.n);
    rec_expect_key(&s, 0, BRD_TTY_KEY_ESC, 0);
    rec_expect_key(&s, 1, BRD_TTY_KEY_ESC, 0);

    /* split by reads with a flush between gives the same two presses */
    rec_run(&s, ESC ESC, true, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(2, s.n);
    rec_expect_key(&s, 0, BRD_TTY_KEY_ESC, 0);
    rec_expect_key(&s, 1, BRD_TTY_KEY_ESC, 0);

    /* the second ESC still opens a sequence: ESC, then Up */
    rec_run(&s, ESC ESC "[A", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(2, s.n);
    rec_expect_key(&s, 0, BRD_TTY_KEY_ESC, 0);
    rec_expect_key(&s, 1, BRD_TTY_KEY_UP, 0);
}

UTEST(TtyDecode, MouseBurstKeepsRelease)
{
    /* a 4 KiB read of dense SGR reports carries more events than the old
     * 32-slot queue held; the RELEASE at the end must survive */
    char buf[1024];
    size_t n = 0;
    for (int i = 0; i < 40; i++)
        n += (size_t)snprintf(buf + n, sizeof buf - n, ESC "[<32;%d;2M",
                              i + 1);
    n += (size_t)snprintf(buf + n, sizeof buf - n, ESC "[<0;5;2m");

    BrdTtyDecode d;
    tty_decode_init(&d);
    tty_decode_feed(&d, (const uint8_t *)buf, (uint32_t)n);
    BrdTtyEvent ev;
    int count = 0;
    int last = BRD_TTY_MOUSE_NONE;
    while (tty_decode_pop(&d, &ev)) {
        if (ev.kind != BRD_TTY_EV_MOUSE) continue;
        count++;
        last = ev.mouse_act;
    }
    ASSERT_EQ(41, count);
    ASSERT_EQ((int)BRD_TTY_MOUSE_RELEASE, last);
    tty_decode_close(&d);
}

UTEST(TtyDecode, JunkDoesNotSwallowText)
{
    RecStream s;
    rec_run(&s, "ok" ESC "[?12;34h" ESC "[9999~" ESC "[<999;2;3M" "go",
            false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    rec_expect_text(&s, 0, 0, "okgo");
}

UTEST(TtyDecode, Osc52Response)
{
    RecStream s;
    rec_run(&s, ESC "]52;c;QQ==" ESC "\\", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    REEXPECT(s, s.v[0].kind == BRD_TTY_EV_OSC52);
    REEXPECT(s, s.v[0].owned);
    REEXPECT(s, s.v[0].text_len == 13);
    REEXPECT(s, memcmp(s.v[0].text, ESC "]52;c;QQ==" ESC "\\", 13) == 0);

    /* split across feeds, BEL terminator */
    rec_run(&s, ESC "]52;c;aGVs" "bG8=\x07", true, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    REEXPECT(s, s.v[0].kind == BRD_TTY_EV_OSC52);
    REEXPECT(s, s.v[0].owned);

    /* non-52 OSC drops silently */
    rec_run(&s, ESC "]0;title" ESC "\\", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(0, s.n);
}

UTEST(TtyDecode, SplitFeedInvariant)
{
    static const char *fixtures[] = {
        "abc", ESC "[A" ESC "[1;5B" ESC "OP" ESC "[3~" ESC "[Z",
        "\r\t\x7f\x08\x01\x1a",
        ESC "[97;5u" ESC "[13u", ESC "[27;5;99~", ESC "[8;24;80t",
        ESC "[200~hello\nworld" ESC "[201~done",
        "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82",
        ESC "]52;c;QQ==" ESC "\\", ESC "c" ESC, "ok" ESC "[?25l" "go",
    };
    for (size_t f = 0; f < sizeof(fixtures) / sizeof(fixtures[0]); f++) {
        bool bracket = strstr(fixtures[f], "[200~") != NULL;
        RecStream whole, split;
        rec_run(&whole, fixtures[f], false, bracket);
        rec_run(&split, fixtures[f], true, bracket);
        ASSERT_EQ(0, whole.fail);
        ASSERT_EQ(0, split.fail);
        ASSERT_EQ((int)whole.n, (int)split.n);
        for (int i = 0; i < whole.n && i < split.n; i++) {
            ASSERT_EQ((int)whole.v[i].kind, (int)split.v[i].kind);
            ASSERT_EQ((int)whole.v[i].key, (int)split.v[i].key);
            ASSERT_EQ((int)whole.v[i].mods, (int)split.v[i].mods);
            ASSERT_EQ((int)whole.v[i].text_len, (int)split.v[i].text_len);
            if (whole.v[i].text_len == split.v[i].text_len)
                ASSERT_EQ(0, memcmp(whole.v[i].text, split.v[i].text,
                                    whole.v[i].text_len));
        }
    }
}

UTEST(TtyDecode, OversizedOscSkipsToTerminator)
{
    /* a >8 MiB OSC payload is dropped whole: its tail must not be
     * reparsed as typed text */
    const size_t payload = (size_t)8 * 1024 * 1024 + 64;
    uint8_t *buf = (uint8_t *)malloc(payload + 16);
    ASSERT_TRUE(buf != NULL);
    memcpy(buf, "\x1b]52;c;", 7);
    memset(buf + 7, 'A', payload);
    size_t n = 7 + payload;
    buf[n++] = 0x07;        /* the oversized run still ends at BEL */
    buf[n++] = 'Y';

    BrdTtyDecode d;
    tty_decode_init(&d);
    tty_decode_feed(&d, buf, (uint32_t)n);
    BrdTtyEvent ev;
    int osc = 0, texts = 0;
    bool saw_y = false;
    while (tty_decode_pop(&d, &ev)) {
        if (ev.kind == BRD_TTY_EV_OSC52) {
            osc++;
        } else if (ev.kind == BRD_TTY_EV_TEXT) {
            texts++;
            if (ev.utf8_len == 1 && ev.utf8[0] == 'Y') saw_y = true;
            if (ev.len == 1 && ev.bytes[0] == 'Y') saw_y = true;
        }
    }
    ASSERT_EQ(0, osc);
    ASSERT_EQ(1, texts);
    ASSERT_TRUE(saw_y);
    tty_decode_close(&d);
    free(buf);
}

UTEST(TtyDecode, MouseSgr1006)
{
    BrdTtyDecode d;
    tty_decode_init(&d);

    tty_decode_feed(&d, (const uint8_t *)"\x1b[<0;10;5M", 10);
    BrdTtyEvent ev;
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_MOUSE, (int)ev.kind);
    ASSERT_EQ((int)BRD_TTY_MOUSE_PRESS, (int)ev.mouse_act);
    ASSERT_EQ(0u, (size_t)ev.mouse_btn);
    ASSERT_EQ(9, ev.mouse_col);
    ASSERT_EQ(4, ev.mouse_row);
    ASSERT_EQ(0u, (size_t)ev.mods);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));

    tty_decode_feed(&d, (const uint8_t *)"\x1b[<0;10;5m", 10);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_MOUSE_RELEASE, (int)ev.mouse_act);

    tty_decode_feed(&d, (const uint8_t *)"\x1b[<32;12;6M", 11);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_MOUSE_DRAG, (int)ev.mouse_act);
    ASSERT_EQ(11, ev.mouse_col);
    ASSERT_EQ(5, ev.mouse_row);

    tty_decode_feed(&d, (const uint8_t *)"\x1b[<64;1;1M", 10);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_MOUSE_WHEEL_UP, (int)ev.mouse_act);

    tty_decode_feed(&d, (const uint8_t *)"\x1b[<65;1;1M", 10);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_MOUSE_WHEEL_DOWN, (int)ev.mouse_act);

    tty_decode_feed(&d, (const uint8_t *)"\x1b[<4;2;2M", 9);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_MOUSE_PRESS, (int)ev.mouse_act);
    ASSERT_EQ(BRD_TTY_MOD_SHIFT, ev.mods);

    tty_decode_close(&d);
}

UTEST(TtyDecode, MouseJunkDropped)
{
    BrdTtyDecode d;
    tty_decode_init(&d);
    tty_decode_feed(&d, (const uint8_t *)"\x1b[<300;1;1M", 11);
    tty_decode_feed(&d, (const uint8_t *)"\x1b[<0;0;5M", 9);
    tty_decode_feed(&d, (const uint8_t *)"\x1b[<66;1;1M", 10);
    tty_decode_feed(&d, (const uint8_t *)"\x1b[<3;1;1M", 9);
    BrdTtyEvent ev;
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_close(&d);
}

UTEST(TtyDecode, MouseX10PayloadIsNotTyped)
{
    RecStream s;
    /* button, x and y are three raw bytes after CSI M: the app asks for
     * SGR, so they must not reach the document as text */
    rec_run(&s, ESC "[M!!\"x", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    rec_expect_text(&s, 0, 0, "x");

    /* the count survives a read boundary */
    rec_run(&s, ESC "[M!!\"x", true, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    rec_expect_text(&s, 0, 0, "x");

    /* SS3 M is a keypad key and a parameterized CSI M carries its data
     * inline (urxvt): neither takes the text that follows */
    rec_run(&s, ESC "OMx", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    rec_expect_text(&s, 0, 0, "x");

    rec_run(&s, ESC "[32;10;10Mx", false, false);
    ASSERT_EQ(0, s.fail);
    ASSERT_EQ(1, s.n);
    rec_expect_text(&s, 0, 0, "x");
}

/* Dense C0/ENTER input emits one event per byte; a single 4 KiB feed used
 * to overflow the fixed 512-slot queue and drop the rest. */
UTEST(TtyDecode, DenseEnterFeedKeepsEveryEvent)
{
    BrdTtyDecode d;
    tty_decode_init(&d);
    uint8_t in[4096];
    memset(in, '\r', sizeof in);
    tty_decode_feed(&d, in, sizeof in);

    int events = 0;
    BrdTtyEvent ev;
    while (tty_decode_pop(&d, &ev)) {
        ASSERT_EQ((int)BRD_TTY_EV_KEY, (int)ev.kind);
        ASSERT_EQ((int)BRD_TTY_KEY_ENTER, (int)ev.key);
        events++;
    }
    ASSERT_EQ(4096, events);
    tty_decode_close(&d);
}

/* The queue must also carry the paste delimiters and payload through a
 * dense prefix: a dropped BEGIN/END left the paste state desynchronized. */
UTEST(TtyDecode, DensePrefixKeepsPasteSequence)
{
    static const uint8_t paste[] = ESC "[200~hello" ESC "[201~";
    uint8_t in[512 + sizeof paste];
    memset(in, '\r', 512);
    memcpy(in + 512, paste, sizeof paste);

    BrdTtyDecode d;
    tty_decode_init(&d);
    d.paste_bracketed = true;
    tty_decode_feed(&d, in, sizeof in);

    int enters = 0, begin = 0, end = 0;
    bool payload = false;
    BrdTtyEvent ev;
    while (tty_decode_pop(&d, &ev)) {
        if (ev.kind == BRD_TTY_EV_KEY && ev.key == BRD_TTY_KEY_ENTER) enters++;
        else if (ev.kind == BRD_TTY_EV_PASTE_BEGIN) begin++;
        else if (ev.kind == BRD_TTY_EV_PASTE) {
            if (ev.len == 5 && memcmp(ev.bytes, "hello", 5) == 0) payload = true;
        } else if (ev.kind == BRD_TTY_EV_PASTE_END) end++;
    }
    ASSERT_EQ(512, enters);
    ASSERT_EQ(1, begin);
    ASSERT_EQ(1, end);
    ASSERT_TRUE(payload);
    tty_decode_close(&d);
}

static void rec_run_paused(RecStream *s, const char *bytes, size_t cut,
                           bool bracket)
{
    memset(s, 0, sizeof *s);
    BrdTtyDecode dec;
    tty_decode_init(&dec);
    dec.paste_bracketed = bracket;
    size_t n = strlen(bytes);
    if (cut > n) cut = n;
    tty_decode_feed(&dec, (const uint8_t *)bytes, (uint32_t)cut);
    tty_decode_flush(&dec);
    tty_decode_feed(&dec, (const uint8_t *)bytes + cut, (uint32_t)(n - cut));
    tty_decode_flush(&dec);
    BrdTtyEvent ev;
    while (tty_decode_pop(&dec, &ev)) {
        rec_add(s, &ev);
        if (ev.owned) free((void *)ev.bytes);
    }
    tty_decode_close(&dec);
    rec_normalize(s);
}

static bool rec_same(const RecStream *a, const RecStream *b)
{
    if (a->fail || b->fail || a->n != b->n) return false;
    for (int i = 0; i < a->n; i++) {
        const RecEvent *x = &a->v[i], *y = &b->v[i];
        if (x->kind != y->kind || x->key != y->key || x->mods != y->mods
            || x->rows != y->rows || x->cols != y->cols
            || x->text_len != y->text_len)
            return false;
        if (x->text_len && memcmp(x->text, y->text, x->text_len) != 0)
            return false;
    }
    return true;
}

UTEST(TtyDecode, FlushKeepsPartialSequence)
{
    BrdTtyDecode d;
    BrdTtyEvent ev;
    tty_decode_init(&d);
    tty_decode_feed(&d, (const uint8_t *)ESC "[", 2);
    tty_decode_flush(&d);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_feed(&d, (const uint8_t *)"A", 1);
    tty_decode_flush(&d);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_KEY, (int)ev.kind);
    ASSERT_EQ((int)BRD_TTY_KEY_UP, (int)ev.key);
    tty_decode_close(&d);

    tty_decode_init(&d);
    tty_decode_feed(&d, (const uint8_t *)ESC "]52;c;", 7);
    tty_decode_flush(&d);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_feed(&d, (const uint8_t *)"QQ==" ESC "\\", 6);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_OSC52, (int)ev.kind);
    free((void *)ev.bytes);
    tty_decode_close(&d);

    tty_decode_init(&d);
    tty_decode_feed(&d, (const uint8_t *)ESC "O", 2);
    tty_decode_flush(&d);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_feed(&d, (const uint8_t *)"A", 1);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_KEY, (int)ev.kind);
    tty_decode_close(&d);

    tty_decode_init(&d);
    tty_decode_feed(&d, (const uint8_t *)ESC "\xd1", 2);
    tty_decode_flush(&d);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_feed(&d, (const uint8_t *)"\x8f", 1);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_TEXT, (int)ev.kind);
    ASSERT_EQ((uint32_t)BRD_TTY_MOD_ALT, ev.mods);
    ASSERT_EQ(2u, ev.utf8_len);
    tty_decode_close(&d);
}

UTEST(TtyDecode, SplitWithPauseInvariant)
{
    static const char *fixtures[] = {
        "abc", ESC "[A" ESC "[1;5B" ESC "OP" ESC "[3~" ESC "[Z",
        "\r\t\x7f\x08\x01\x1a",
        ESC "[97;5u" ESC "[13u", ESC "[27;5;99~", ESC "[8;24;80t",
        ESC "[200~hello\nworld" ESC "[201~done",
        "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82",
        ESC "]52;c;QQ==" ESC "\\", ESC "c" ESC, "ok" ESC "[?25l" "go",
        ESC "\xd1\x8f" "x",
    };
    for (size_t f = 0; f < sizeof(fixtures) / sizeof(fixtures[0]); f++) {
        bool bracket = strstr(fixtures[f], "[200~") != NULL;
        RecStream whole;
        rec_run(&whole, fixtures[f], false, bracket);
        ASSERT_EQ(0, whole.fail);
        size_t n = strlen(fixtures[f]);
        for (size_t cut = 1; cut < n; cut++) {
            if ((unsigned char)fixtures[f][cut - 1] == 0x1B) continue;
            RecStream paused;
            rec_run_paused(&paused, fixtures[f], cut, bracket);
            ASSERT_EQ(0, paused.fail);
            ASSERT_TRUE(rec_same(&whole, &paused));
        }
    }
}

UTEST(TtyDecode, LongCsiTailIsDropped)
{
    uint8_t in[128];
    size_t n = 0;
    in[n++] = 0x1B;
    in[n++] = '[';
    for (int i = 0; i < 70; i++) in[n++] = '1';
    in[n++] = '~';
    in[n++] = 'a';
    BrdTtyDecode d;
    tty_decode_init(&d);
    tty_decode_feed(&d, in, (uint32_t)n);
    BrdTtyEvent ev;
    int texts = 0;
    bool saw_a = false, saw_digit = false;
    while (tty_decode_pop(&d, &ev)) {
        if (ev.kind != BRD_TTY_EV_TEXT) continue;
        texts++;
        if ((ev.utf8_len == 1 && ev.utf8[0] == 'a')
            || (ev.len == 1 && ev.bytes[0] == 'a'))
            saw_a = true;
        if ((ev.utf8_len == 1 && ev.utf8[0] == '1')
            || (ev.len && ev.bytes[0] == '1'))
            saw_digit = true;
    }
    ASSERT_EQ(1, texts);
    ASSERT_TRUE(saw_a);
    ASSERT_FALSE(saw_digit);
    tty_decode_close(&d);
}

UTEST(TtyDecode, CsiParamSaturates)
{
    BrdTtyDecode d;
    tty_decode_init(&d);
    d.paste_bracketed = true;
    tty_decode_feed(&d, (const uint8_t *)ESC "[4294967496~", 13);
    BrdTtyEvent ev;
    int events = 0;
    while (tty_decode_pop(&d, &ev)) events++;
    ASSERT_EQ(0, events);
    tty_decode_close(&d);

    tty_decode_init(&d);
    tty_decode_feed(&d, (const uint8_t *)ESC "[8;2147483648;80t", 18);
    events = 0;
    while (tty_decode_pop(&d, &ev)) events++;
    ASSERT_EQ(0, events);
    tty_decode_close(&d);
}

UTEST(TtyDecode, C1CsiOscAndDcsConsumed)
{
    BrdTtyDecode d;
    BrdTtyEvent ev;
    tty_decode_init(&d);
    const uint8_t up[] = { 0x9B, 'A' };
    tty_decode_feed(&d, up, sizeof up);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_KEY, (int)ev.kind);
    ASSERT_EQ((int)BRD_TTY_KEY_UP, (int)ev.key);
    tty_decode_close(&d);

    tty_decode_init(&d);
    const uint8_t osc[] = { 0x9D, '5', '2', ';', 'c', ';', 'Q', 'Q', '=',
                            '=', 0x9C };
    tty_decode_feed(&d, osc, sizeof osc);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_OSC52, (int)ev.kind);
    ASSERT_EQ(13u, ev.len);
    free((void *)ev.bytes);
    tty_decode_close(&d);

    tty_decode_init(&d);
    const uint8_t dcs[] = { 0x90, '1', '$', 'r', 0x9C, 'a' };
    tty_decode_feed(&d, dcs, sizeof dcs);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_TEXT, (int)ev.kind);
    ASSERT_EQ(1u, ev.len);
    ASSERT_EQ('a', ev.bytes[0]);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_close(&d);

    const char *seven[] = {
        ESC "P1$r" "x" ESC "\\" "b",
        ESC "_payload" ESC "\\" "c",
        ESC "^pm" ESC "\\" "d",
        ESC "Xsos" ESC "\\" "e",
    };
    const char expect[] = "bcde";
    for (size_t i = 0; i < sizeof seven / sizeof seven[0]; i++) {
        tty_decode_init(&d);
        tty_decode_feed(&d, (const uint8_t *)seven[i],
                        (uint32_t)strlen(seven[i]));
        ASSERT_TRUE(tty_decode_pop(&d, &ev));
        ASSERT_EQ((int)BRD_TTY_EV_TEXT, (int)ev.kind);
        ASSERT_EQ(1u, ev.len);
        ASSERT_EQ(expect[i], ev.bytes[0]);
        ASSERT_FALSE(tty_decode_pop(&d, &ev));
        tty_decode_close(&d);
    }
}

UTEST(TtyDecode, Utf8C1ControlsConsumed)
{
    BrdTtyDecode d;
    BrdTtyEvent ev;
    tty_decode_init(&d);
    const uint8_t csi[] = { 0xC2, 0x9B, 'A' };
    tty_decode_feed(&d, csi, sizeof csi);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_KEY, (int)ev.kind);
    ASSERT_EQ((int)BRD_TTY_KEY_UP, (int)ev.key);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_close(&d);

    tty_decode_init(&d);
    tty_decode_feed(&d, (const uint8_t *)"\xc2", 1);
    tty_decode_flush(&d);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    const uint8_t rest[] = { 0x9B, 'B' };
    tty_decode_feed(&d, rest, sizeof rest);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_KEY, (int)ev.kind);
    ASSERT_EQ((int)BRD_TTY_KEY_DOWN, (int)ev.key);
    tty_decode_close(&d);
}

UTEST(TtyDecode, CrLfSingleEnter)
{
    BrdTtyDecode d;
    BrdTtyEvent ev;
    tty_decode_init(&d);
    tty_decode_feed(&d, (const uint8_t *)"\r\n", 2);
    int enters = 0;
    while (tty_decode_pop(&d, &ev)) {
        if (ev.kind == BRD_TTY_EV_KEY && ev.key == BRD_TTY_KEY_ENTER)
            enters++;
    }
    ASSERT_EQ(1, enters);
    tty_decode_close(&d);

    tty_decode_init(&d);
    tty_decode_feed(&d, (const uint8_t *)"\r\n\r\n", 4);
    enters = 0;
    while (tty_decode_pop(&d, &ev)) {
        if (ev.kind == BRD_TTY_EV_KEY && ev.key == BRD_TTY_KEY_ENTER)
            enters++;
    }
    ASSERT_EQ(2, enters);
    tty_decode_close(&d);

    tty_decode_init(&d);
    tty_decode_feed(&d, (const uint8_t *)"\r", 1);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_KEY_ENTER, (int)ev.key);
    tty_decode_feed(&d, (const uint8_t *)"\n", 1);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_close(&d);

    tty_decode_init(&d);
    tty_decode_feed(&d, (const uint8_t *)"\rX", 2);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_KEY_ENTER, (int)ev.key);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_TEXT, (int)ev.kind);
    ASSERT_EQ('X', ev.bytes[0]);
    tty_decode_close(&d);
}

UTEST(TtyDecode, NulIsCtrlSpace)
{
    BrdTtyDecode d;
    BrdTtyEvent ev;
    tty_decode_init(&d);
    const uint8_t in[] = { 'a', 0x00, 'b' };
    tty_decode_feed(&d, in, sizeof in);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_TEXT, (int)ev.kind);
    ASSERT_EQ(1u, ev.len);
    ASSERT_EQ('a', ev.bytes[0]);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_TEXT, (int)ev.kind);
    ASSERT_EQ((uint32_t)BRD_TTY_MOD_CTRL, ev.mods);
    ASSERT_EQ(1u, ev.utf8_len);
    ASSERT_EQ(' ', ev.utf8[0]);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_TEXT, (int)ev.kind);
    ASSERT_EQ(1u, ev.len);
    ASSERT_EQ('b', ev.bytes[0]);
    tty_decode_close(&d);
}

UTEST(TtyDecode, UnterminatedOscRecoversOnDeadline)
{
    BrdTtyDecode d;
    BrdTtyEvent ev;
    tty_decode_init(&d);
    uint64_t t = 1000000ull;
    tty_decode_feed_at(&d, (const uint8_t *)ESC "]52;c;AAAA", 11, t);
    tty_decode_feed_at(&d, (const uint8_t *)"BBBB", 4, t + 100000ull);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_idle(&d, t + 299999ull);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_idle(&d, t + 300000ull);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_feed_at(&d, (const uint8_t *)"X", 1, t + 300001ull);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_TEXT, (int)ev.kind);
    ASSERT_EQ(1u, ev.len);
    ASSERT_EQ('X', ev.bytes[0]);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_close(&d);
}

UTEST(TtyDecode, UnterminatedDcsRecoversOnDeadline)
{
    BrdTtyDecode d;
    BrdTtyEvent ev;
    tty_decode_init(&d);
    tty_decode_feed_at(&d, (const uint8_t *)ESC "Pabc", 5, 1000000ull);
    tty_decode_idle(&d, 1300000ull);
    tty_decode_feed_at(&d, (const uint8_t *)"Y", 1, 1300000ull);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_TEXT, (int)ev.kind);
    ASSERT_EQ('Y', ev.bytes[0]);
    tty_decode_close(&d);
}

UTEST(TtyDecode, AltBracketResolvesAsAltText)
{
    BrdTtyDecode d;
    BrdTtyEvent ev;
    tty_decode_init(&d);
    tty_decode_feed_at(&d, (const uint8_t *)ESC "]", 2, 1000000ull);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_flush(&d);
    ASSERT_FALSE(tty_decode_pop(&d, &ev));
    tty_decode_idle(&d, 1300000ull);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_TEXT, (int)ev.kind);
    ASSERT_EQ((uint32_t)BRD_TTY_MOD_ALT, ev.mods);
    ASSERT_EQ(1u, ev.utf8_len);
    ASSERT_EQ(']', ev.utf8[0]);
    tty_decode_close(&d);

    tty_decode_init(&d);
    tty_decode_feed(&d, (const uint8_t *)ESC "]x", 3);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_TEXT, (int)ev.kind);
    ASSERT_EQ((uint32_t)BRD_TTY_MOD_ALT, ev.mods);
    ASSERT_EQ(']', ev.utf8[0]);
    ASSERT_TRUE(tty_decode_pop(&d, &ev));
    ASSERT_EQ((int)BRD_TTY_EV_TEXT, (int)ev.kind);
    ASSERT_EQ('x', ev.bytes[0]);
    tty_decode_close(&d);
}

UTEST(TtyDecode, OversizedOscRawStTerminator)
{
    const size_t payload = (size_t)8 * 1024 * 1024 + 64;
    uint8_t *buf = (uint8_t *)malloc(payload + 16);
    ASSERT_TRUE(buf != NULL);
    memcpy(buf, "\x1b]52;c;", 7);
    memset(buf + 7, 'A', payload);
    size_t n = 7 + payload;
    buf[n++] = 0x9C;
    buf[n++] = 'Z';
    BrdTtyDecode d;
    BrdTtyEvent ev;
    tty_decode_init(&d);
    tty_decode_feed(&d, buf, (uint32_t)n);
    bool saw_z = false;
    while (tty_decode_pop(&d, &ev)) {
        if (ev.kind == BRD_TTY_EV_TEXT && ev.len == 1 && ev.bytes[0] == 'Z')
            saw_z = true;
        if (ev.owned) free((void *)ev.bytes);
    }
    ASSERT_TRUE(saw_z);
    tty_decode_close(&d);
    free(buf);
}

UTEST(TtyDecode, StrayPasteEndEventAfterAbort)
{
    BrdTtyDecode d;
    BrdTtyEvent ev;
    tty_decode_init(&d);
    d.paste_bracketed = true;
    const char *start = ESC "[200~abc";
    tty_decode_feed(&d, (const uint8_t *)start, (uint32_t)strlen(start));
    tty_decode_paste_abort(&d);
    while (tty_decode_pop(&d, &ev)) {
        if (ev.owned) free((void *)ev.bytes);
    }
    const char *close = ESC "[201~";
    tty_decode_feed(&d, (const uint8_t *)close, (uint32_t)strlen(close));
    bool stray = false;
    while (tty_decode_pop(&d, &ev)) {
        if (ev.kind == BRD_TTY_EV_PASTE_STRAY) stray = true;
        if (ev.owned) free((void *)ev.bytes);
    }
    ASSERT_TRUE(stray);
    tty_decode_close(&d);
}

UTEST_MAIN()
