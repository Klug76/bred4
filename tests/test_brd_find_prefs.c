#include "utest.h"
#include "core/brd_find_prefs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void push(BrdFindPrefs *p, const char *text)
{
    brd_hist_push(p->find, &p->find_count,
                  (const uint8_t *)text, (uint32_t)strlen(text));
}

UTEST(BrdFindPrefs, HistPushDedupesCapsAndDropsOverlength)
{
    BrdFindPrefs p;
    brd_find_prefs_init(&p);
    push(&p, "a");
    push(&p, "b");
    push(&p, "a");
    ASSERT_EQ(2, p.find_count);
    ASSERT_EQ('a', p.find[0].text[0]);

    for (int i = 0; i < BRD_HIST_CAP + 4; i++) {
        char text[16];
        snprintf(text, sizeof text, "s%d", i);
        push(&p, text);
    }
    ASSERT_EQ(BRD_HIST_CAP, p.find_count);
    ASSERT_EQ('s', (char)p.find[0].text[0]);

    char big[BRD_HIST_TEXT_MAX + 2];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = 0;
    int before = p.find_count;
    push(&p, big);
    ASSERT_EQ(before, p.find_count);
}

UTEST(BrdFindPrefs, RoundTrip)
{
    BrdFindPrefs p;
    brd_find_prefs_init(&p);
    p.flags |= 1u | 2u;
    push(&p, "hello\tworld");
    push(&p, "100%");
    brd_hist_push(p.replace, &p.replace_count,
                  (const uint8_t *)"line\nbreak", 10);

    size_t len = 0;
    char *text = brd_find_prefs_serialize(&p, &len);
    ASSERT_TRUE(text != NULL);
    ASSERT_TRUE(strstr(text, "version=1\n") == text);

    BrdFindPrefs back;
    ASSERT_TRUE(brd_find_prefs_parse(&back, text, len));
    ASSERT_TRUE(brd_find_prefs_equal(&p, &back));
    ASSERT_EQ(BRD_FIND_PREF_WRAP | 1u | 2u, back.flags);
    free(text);
}

UTEST(BrdFindPrefs, DefaultsAndTolerance)
{
    BrdFindPrefs p;
    memset(&p, 0xaa, sizeof p);
    ASSERT_FALSE(brd_find_prefs_parse(&p, "", 0));
    ASSERT_EQ(BRD_FIND_PREF_WRAP, p.flags);
    ASSERT_EQ(0, p.find_count);

    const char bad[] = "version=5\n[find]\nflags=1\n";
    ASSERT_FALSE(brd_find_prefs_parse(&p, bad, sizeof bad - 1));
    ASSERT_EQ(BRD_FIND_PREF_WRAP, p.flags);

    const char tol[] =
        "version=1\n"
        "[find]\n"
        "flags=5\n"
        "pattern=a%09b\n"
        "pattern=%GG\n"
        "unknown=1\n"
        "[future]\n"
        "pattern=ignored\n"
        "[replace]\n"
        "text=x%25y\n";
    ASSERT_TRUE(brd_find_prefs_parse(&p, tol, sizeof tol - 1));
    ASSERT_EQ(5u, p.flags);
    ASSERT_EQ(1, p.find_count);
    ASSERT_EQ(3, (int)p.find[0].len);
    ASSERT_MEMEQ("a\tb", p.find[0].text, 3);
    ASSERT_EQ(1, p.replace_count);
    ASSERT_MEMEQ("x%y", p.replace[0].text, 3);
}

UTEST(BrdFindPrefs, MergeUnionsHistoriesAndKeepsLocalFlags)
{
    BrdFindPrefs a;
    BrdFindPrefs b;
    brd_find_prefs_init(&a);
    brd_find_prefs_init(&b);
    a.flags = 1u;
    b.flags = 2u;
    push(&a, "a");
    push(&a, "shared");
    push(&b, "b");
    push(&b, "shared");

    brd_find_prefs_merge(&a, &b);
    ASSERT_EQ(3, a.find_count);
    ASSERT_EQ('s', (char)a.find[0].text[0]);
    ASSERT_EQ('a', (char)a.find[1].text[0]);
    ASSERT_EQ('b', (char)a.find[2].text[0]);
    ASSERT_EQ(1u, a.flags);
}

UTEST(BrdFindPrefs, EqualComparesUsedEntriesOnly)
{
    BrdFindPrefs a;
    BrdFindPrefs b;
    brd_find_prefs_init(&a);
    brd_find_prefs_init(&b);
    ASSERT_TRUE(brd_find_prefs_equal(&a, &b));
    push(&a, "a");
    ASSERT_FALSE(brd_find_prefs_equal(&a, &b));
    b = a;
    ASSERT_TRUE(brd_find_prefs_equal(&a, &b));
    b.flags = 0;
    ASSERT_FALSE(brd_find_prefs_equal(&a, &b));
}

UTEST_MAIN()
