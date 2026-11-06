#include "utest.h"
#include "core/brd_find_prefs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void push_to(BrdHistEntry *list, int *count, const char *text)
{
    uint32_t len = (uint32_t)strlen(text);
    if (len == 0 || len > BRD_HIST_TEXT_MAX) return;

    int at = -1;
    for (int i = 0; i < *count; i++)
        if (list[i].len == len
            && memcmp(list[i].text, text, len) == 0) {
            at = i;
            break;
        }
    int last;
    if (at >= 0)                    last = at;
    else if (*count < BRD_HIST_CAP) last = (*count)++;
    else                            last = BRD_HIST_CAP - 1;
    for (int i = last; i > 0; i--) list[i] = list[i - 1];
    list[0].len = (uint16_t)len;
    memcpy(list[0].text, text, len);
}

static void push(BrdFindPrefs *p, const char *text)
{
    push_to(p->find, &p->find_count, text);
}

static void push_replace(BrdFindPrefs *p, const char *text)
{
    push_to(p->replace, &p->replace_count, text);
}

UTEST(BrdFindPrefs, ParseCapsHistoryAndDropsOverlength)
{
    char text[2048];
    size_t used = (size_t)snprintf(text, sizeof text, "version=1\n[find]\n");
    used += (size_t)snprintf(text + used, sizeof text - used, "pattern=");
    for (int i = 0; i < BRD_HIST_TEXT_MAX + 2; i++) text[used++] = 'x';
    text[used++] = '\n';
    for (int i = 0; i < BRD_HIST_CAP + 4; i++) {
        used += (size_t)snprintf(text + used, sizeof text - used,
                                 "pattern=p%d\n", i);
    }
    text[used] = 0;

    BrdFindPrefs p;
    ASSERT_TRUE(brd_find_prefs_parse(&p, text, used));
    ASSERT_EQ(BRD_HIST_CAP, p.find_count);
    ASSERT_MEMEQ("p0", p.find[0].text, 2);
    ASSERT_MEMEQ("p15", p.find[15].text, 3);

    BrdFindPrefs a, b;
    brd_find_prefs_init(&a);
    brd_find_prefs_init(&b);
    for (int i = 0; i < BRD_HIST_CAP; i++) {
        char item[16];
        snprintf(item, sizeof item, "a%d", i);
        push(&a, item);
    }
    for (int i = 0; i < 4; i++) {
        char item[16];
        snprintf(item, sizeof item, "b%d", i);
        push(&b, item);
    }
    brd_find_prefs_merge(&a, &b);
    ASSERT_EQ(BRD_HIST_CAP, a.find_count);
}

UTEST(BrdFindPrefs, RoundTrip)
{
    BrdFindPrefs p;
    brd_find_prefs_init(&p);
    p.flags |= 1u | 2u;
    push(&p, "hello\tworld");
    push(&p, "100%");
    push_replace(&p, "line\nbreak");

    size_t len = 0;
    char *text = brd_find_prefs_serialize(&p, &len);
    ASSERT_TRUE(text != NULL);
    ASSERT_TRUE(strstr(text, "version=1\n") == text);

    BrdFindPrefs back;
    ASSERT_TRUE(brd_find_prefs_parse(&back, text, len));
    ASSERT_TRUE(brd_find_prefs_equal(&p, &back));
    ASSERT_EQ(BRD_FIND_PREF_WRAP | BRD_FIND_PREF_LIVE | 1u | 2u, back.flags);
    free(text);
}

UTEST(BrdFindPrefs, DefaultsAndTolerance)
{
    BrdFindPrefs p;
    memset(&p, 0xaa, sizeof p);
    ASSERT_FALSE(brd_find_prefs_parse(&p, "", 0));
    ASSERT_EQ(BRD_FIND_PREF_WRAP | BRD_FIND_PREF_LIVE, p.flags);
    ASSERT_EQ(0, p.find_count);

    const char bad[] = "version=5\n[find]\nflags=1\n";
    ASSERT_FALSE(brd_find_prefs_parse(&p, bad, sizeof bad - 1));
    ASSERT_EQ(BRD_FIND_PREF_WRAP | BRD_FIND_PREF_LIVE, p.flags);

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
