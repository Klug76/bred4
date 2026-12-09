#include "utest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/tty/tty_path_hist.h"

static char *home_save(void)
{
    const char *home = getenv("HOME");
    if (!home) return NULL;
    size_t n = strlen(home);
    char *copy = (char *)malloc(n + 1);
    if (copy) memcpy(copy, home, n + 1);
    return copy;
}

static void home_restore(char *saved)
{
    if (saved) {
        setenv("HOME", saved, 1);
        free(saved);
    } else {
        unsetenv("HOME");
    }
}

UTEST(TtyPathHist, AddMoveToFront)
{
    TtyPathHist h;
    tty_path_hist_init(&h, false);
    tty_path_hist_add(&h, "a");
    tty_path_hist_add(&h, "b");
    tty_path_hist_add(&h, "a");
    ASSERT_EQ(2u, h.count);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&h, 0), "a") == 0);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&h, 1), "b") == 0);
    tty_path_hist_free(&h);
}

UTEST(TtyPathHist, CapDropsOldest)
{
    TtyPathHist h;
    tty_path_hist_init(&h, false);
    char buf[16];
    for (int i = 0; i < 40; i++) {
        snprintf(buf, sizeof buf, "/p/%d", i);
        tty_path_hist_add(&h, buf);
    }
    ASSERT_EQ((uint32_t)TTY_PATH_HIST_CAP, h.count);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&h, 0), "/p/39") == 0);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&h, TTY_PATH_HIST_CAP - 1),
                     "/p/8") == 0);
    tty_path_hist_free(&h);
}

UTEST(TtyPathHist, TildeKeyAdoptsNewSpelling)
{
    char *saved = home_save();
    setenv("HOME", "/home/tester", 1);
    TtyPathHist h;
    tty_path_hist_init(&h, false);
    tty_path_hist_add(&h, "~/x");
    tty_path_hist_add(&h, "/home/tester/x");
    ASSERT_EQ(1u, h.count);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&h, 0), "/home/tester/x") == 0);
    tty_path_hist_free(&h);
    home_restore(saved);
}

UTEST(TtyPathHist, ExpandFailureKeepsRawKey)
{
    char *saved = home_save();
    unsetenv("HOME");
    TtyPathHist h;
    tty_path_hist_init(&h, false);
    tty_path_hist_add(&h, "~/x");
    tty_path_hist_add(&h, "/home/tester/x");
    ASSERT_EQ(2u, h.count);
    tty_path_hist_add(&h, "~user/x");
    ASSERT_EQ(3u, h.count);
    tty_path_hist_free(&h);
    home_restore(saved);
}

UTEST(TtyPathHist, RelativePathsStayLiteral)
{
    TtyPathHist h;
    tty_path_hist_init(&h, false);
    tty_path_hist_add(&h, "rel/a");
    tty_path_hist_add(&h, "./rel/a");
    ASSERT_EQ(2u, h.count);
    tty_path_hist_free(&h);
}

UTEST(TtyPathHist, FoldCase)
{
    TtyPathHist h;
    tty_path_hist_init(&h, true);
    tty_path_hist_add(&h, "/Tmp/\xC3\x84");
    tty_path_hist_add(&h, "/tmp/\xC3\xA4");
    ASSERT_EQ(1u, h.count);
    tty_path_hist_free(&h);

    tty_path_hist_init(&h, false);
    tty_path_hist_add(&h, "/Tmp/\xC3\x84");
    tty_path_hist_add(&h, "/tmp/\xC3\xA4");
    ASSERT_EQ(2u, h.count);
    tty_path_hist_free(&h);
}

UTEST(TtyPathHist, AppendKeepsFirstSpelling)
{
    TtyPathHist h;
    tty_path_hist_init(&h, false);
    tty_path_hist_append(&h, "a");
    tty_path_hist_append(&h, "b");
    tty_path_hist_append(&h, "a");
    ASSERT_EQ(2u, h.count);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&h, 0), "a") == 0);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&h, 1), "b") == 0);
    tty_path_hist_free(&h);
}

UTEST(TtyPathHist, AppendCapKeepsPrefix)
{
    TtyPathHist h;
    tty_path_hist_init(&h, false);
    char buf[16];
    for (int i = 0; i < 40; i++) {
        snprintf(buf, sizeof buf, "/p/%d", i);
        tty_path_hist_append(&h, buf);
    }
    ASSERT_EQ((uint32_t)TTY_PATH_HIST_CAP, h.count);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&h, 0), "/p/0") == 0);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&h, TTY_PATH_HIST_CAP - 1),
                     "/p/31") == 0);
    tty_path_hist_free(&h);
}

UTEST(TtyPathHist, MatchExpandsPrefix)
{
    char *saved = home_save();
    setenv("HOME", "/home/tester", 1);
    TtyPathHist h;
    tty_path_hist_init(&h, false);
    tty_path_hist_add(&h, "rel/c.txt");
    tty_path_hist_add(&h, "/tmp/b.txt");
    tty_path_hist_add(&h, "~/proj/a.txt");
    const char *out[TTY_PATH_HIST_CAP];

    ASSERT_EQ(3u, tty_path_hist_match(&h, "", out));
    ASSERT_TRUE(strcmp(out[0], "~/proj/a.txt") == 0);
    ASSERT_TRUE(strcmp(out[2], "rel/c.txt") == 0);

    ASSERT_EQ(1u, tty_path_hist_match(&h, "~", out));
    ASSERT_TRUE(strcmp(out[0], "~/proj/a.txt") == 0);
    ASSERT_EQ(1u, tty_path_hist_match(&h, "/tmp", out));
    ASSERT_TRUE(strcmp(out[0], "/tmp/b.txt") == 0);
    ASSERT_EQ(1u, tty_path_hist_match(&h, "rel", out));
    ASSERT_EQ(0u, tty_path_hist_match(&h, "/nope", out));
    ASSERT_EQ(0u, tty_path_hist_match(&h, "/tmp/b.txt/extra", out));

    tty_path_hist_free(&h);
    home_restore(saved);
}

UTEST(TtyPathHist, MatchFoldCase)
{
    TtyPathHist h;
    tty_path_hist_init(&h, true);
    tty_path_hist_add(&h, "/Tmp/File.txt");
    const char *out[TTY_PATH_HIST_CAP];
    ASSERT_EQ(1u, tty_path_hist_match(&h, "/tmp/f", out));
    ASSERT_EQ(0u, tty_path_hist_match(&h, "/tmp/g", out));
    tty_path_hist_free(&h);
}

UTEST(TtyPathHist, SanitizeAndLengthCap)
{
    TtyPathHist h;
    tty_path_hist_init(&h, false);
    tty_path_hist_add(&h, "a\nb");
    ASSERT_EQ(1u, h.count);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&h, 0), "ab") == 0);
    tty_path_hist_add(&h, "ab");
    ASSERT_EQ(1u, h.count);
    ASSERT_TRUE(strcmp(tty_path_hist_at(&h, 0), "ab") == 0);
    tty_path_hist_add(&h, "");
    tty_path_hist_add(&h, "\r\n");
    ASSERT_EQ(1u, h.count);

    char long_text[5000];
    memset(long_text, 'x', sizeof long_text - 1);
    long_text[sizeof long_text - 1] = 0;
    tty_path_hist_add(&h, long_text);
    ASSERT_EQ(2u, h.count);
    ASSERT_EQ((size_t)TTY_PATH_HIST_TEXT_MAX - 1,
              strlen(tty_path_hist_at(&h, 0)));
    tty_path_hist_free(&h);
}

UTEST(TtyPathHist, BoundsAndFree)
{
    TtyPathHist h;
    tty_path_hist_init(&h, false);
    ASSERT_TRUE(tty_path_hist_at(&h, 0) == NULL);
    tty_path_hist_add(&h, "x");
    ASSERT_TRUE(strcmp(tty_path_hist_at(&h, 0), "x") == 0);
    ASSERT_TRUE(tty_path_hist_at(&h, 1) == NULL);
    tty_path_hist_free(&h);
    ASSERT_EQ(0u, h.count);
    ASSERT_TRUE(h.items == NULL);
}

UTEST_MAIN()
