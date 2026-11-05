/*
 * tests/test_brd_mru.c — MRU list semantics and text format.
 *
 * Covers ordering, case-insensitive dedup, the entry cap, view-only
 * updates, removal/clear, merge across processes, escaping round-trip
 * for non-ASCII and control bytes, and tolerant parsing of hand-edited
 * or damaged files.
 */

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "utest.h"
#include "core/brd_mru.h"
#include "core/brd_file.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static BrdMruEntry mk_view(uint64_t used_ft, int32_t row, int32_t col)
{
    BrdMruEntry v;
    memset(&v, 0, sizeof v);
    v.used_ft   = used_ft;
    v.encoding  = BRD_MRU_ENC_AUTO;
    v.caret_row = row;
    v.caret_col = col;
    v.src_off = (uint64_t)col * 2;
    v.src_line_off = (uint64_t)col;
    v.src_at_eol = (col % 2) != 0;
    v.src_affinity = (uint8_t)(col % 2);
    v.h_scroll  = row;
    v.v_scroll  = col;
    return v;
}

static bool touch(BrdMru *m, const char *path, uint64_t used_ft)
{
    BrdMruEntry v = mk_view(used_ft, (int32_t)(used_ft % 7),
                            (int32_t)(used_ft % 11));
    return brd_mru_touch(m, path, &v);
}

UTEST(Mru, OrderAndDedup)
{
    BrdMru m;
    brd_mru_init(&m);

    ASSERT_TRUE(touch(&m, "C:\\a.txt", 100));
    ASSERT_TRUE(touch(&m, "C:\\b.txt", 200));
    ASSERT_TRUE(touch(&m, "C:\\c.txt", 300));
    ASSERT_EQ(3u, m.count);
    ASSERT_STREQ("C:\\c.txt", m.items[0].path);
    ASSERT_STREQ("C:\\b.txt", m.items[1].path);
    ASSERT_STREQ("C:\\a.txt", m.items[2].path);

    ASSERT_TRUE(touch(&m, "c:\\A.TXT", 400));
    ASSERT_EQ(3u, m.count);
    ASSERT_STREQ("C:\\a.txt", m.items[0].path);
    ASSERT_STREQ("C:\\c.txt", m.items[1].path);
    ASSERT_EQ(400u, m.items[0].used_ft);

    brd_mru_free(&m);
}

UTEST(Mru, CapDropsOldest)
{
    BrdMru m;
    brd_mru_init(&m);

    char path[32];
    for (unsigned i = 0; i < BRD_MRU_CAP + 5; i++) {
        snprintf(path, sizeof path, "C:\\f%u.txt", i);
        ASSERT_TRUE(touch(&m, path, 100 + i));
    }
    ASSERT_EQ((size_t)BRD_MRU_CAP, m.count);
    ASSERT_STREQ("C:\\f20.txt", m.items[0].path);
    ASSERT_STREQ("C:\\f5.txt", m.items[BRD_MRU_CAP - 1].path);

    brd_mru_free(&m);
}

UTEST(Mru, UpdateViewDoesNotInsert)
{
    BrdMru m;
    brd_mru_init(&m);

    BrdMruEntry v = mk_view(100, 4, 8);
    ASSERT_FALSE(brd_mru_update_view(&m, "C:\\none.txt", &v));
    ASSERT_EQ(0u, m.count);

    ASSERT_TRUE(touch(&m, "C:\\a.txt", 100));
    BrdMruEntry nv = mk_view(200, 9, 13);
    ASSERT_TRUE(brd_mru_update_view(&m, "c:\\A.txt", &nv));
    ASSERT_EQ(1u, m.count);
    ASSERT_EQ(9, m.items[0].caret_row);
    ASSERT_EQ(13, m.items[0].caret_col);

    brd_mru_free(&m);
}

UTEST(Mru, RemoveAndClear)
{
    BrdMru m;
    brd_mru_init(&m);

    ASSERT_TRUE(touch(&m, "C:\\a.txt", 100));
    ASSERT_TRUE(touch(&m, "C:\\b.txt", 200));
    ASSERT_TRUE(brd_mru_remove(&m, "c:\\A.TXT"));
    ASSERT_EQ(1u, m.count);
    ASSERT_STREQ("C:\\b.txt", m.items[0].path);
    ASSERT_FALSE(brd_mru_remove(&m, "C:\\a.txt"));

    brd_mru_clear(&m);
    ASSERT_EQ(0u, m.count);

    brd_mru_free(&m);
}

UTEST(Mru, SerializeParseRoundTrip)
{
    BrdMru m;
    brd_mru_init(&m);

    const char *odd = "C:\\dir\\\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5"
                      "\xD1\x82 100%\tline\nnext\x01.bin";
    BrdMruEntry v = mk_view(0x123456789abcdefull, 3, 5);
    v.encoding = BRD_ENC_CP1251;
    v.h_scroll = -1;
    v.v_scroll = 7;
    ASSERT_TRUE(brd_mru_touch(&m, odd, &v));
    ASSERT_TRUE(touch(&m, "C:\\plain.txt", 10));

    size_t len = 0;
    char *text = brd_mru_serialize(&m, &len);
    ASSERT_TRUE(text != NULL);
    ASSERT_EQ(len, strlen(text));
    ASSERT_STRNEQ("version=5\n[recent]\n", text, 19);
    ASSERT_TRUE(strstr(text, "%25") != NULL);

    BrdMru back;
    brd_mru_init(&back);
    ASSERT_TRUE(brd_mru_parse(&back, text, len));
    ASSERT_EQ(2u, back.count);
    ASSERT_STREQ("C:\\plain.txt", back.items[0].path);
    ASSERT_EQ(BRD_MRU_ENC_AUTO, back.items[0].encoding);
    ASSERT_STREQ(odd, back.items[1].path);
    ASSERT_EQ(BRD_ENC_CP1251, back.items[1].encoding);
    ASSERT_EQ(0x123456789abcdefull, back.items[1].used_ft);
    ASSERT_EQ(3, back.items[1].caret_row);
    ASSERT_EQ(5, back.items[1].caret_col);
    ASSERT_EQ(10u, back.items[1].src_off);
    ASSERT_EQ(5u, back.items[1].src_line_off);
    ASSERT_TRUE(back.items[1].src_at_eol);
    ASSERT_EQ(1, back.items[1].src_affinity);
    ASSERT_EQ(-1, back.items[1].h_scroll);
    ASSERT_EQ(7, back.items[1].v_scroll);

    free(text);
    brd_mru_free(&back);
    brd_mru_free(&m);
}

UTEST(Mru, ParseTolerance)
{
    BrdMru m;
    brd_mru_init(&m);

    ASSERT_FALSE(brd_mru_parse(&m, "", 0));
    ASSERT_EQ(0u, m.count);

    const char bad_version[] = "version=1\n[recent]\n";
    ASSERT_FALSE(brd_mru_parse(&m, bad_version,
                               sizeof bad_version - 1));
    ASSERT_EQ(0u, m.count);

    /* v3/v4 are rejected as a whole: the format bump resets the settings */
    const char old_v3[] = "version=3\n[recent]\n";
    ASSERT_FALSE(brd_mru_parse(&m, old_v3, sizeof old_v3 - 1));
    ASSERT_EQ(0u, m.count);

    const char old_v4[] = "version=4\n[recent]\n";
    ASSERT_FALSE(brd_mru_parse(&m, old_v4, sizeof old_v4 - 1));
    ASSERT_EQ(0u, m.count);

    const char empty_v5[] = "version=5\n[recent]\n";
    ASSERT_TRUE(brd_mru_parse(&m, empty_v5, sizeof empty_v5 - 1));
    ASSERT_EQ(0u, m.count);
    ASSERT_EQ(0, m.find.find_count);

    const char no_header[] = "[recent]\n";
    ASSERT_FALSE(brd_mru_parse(&m, no_header, sizeof no_header - 1));

    const char mixed[] =
        "; hand-edited\r\n"
        "version=5\r\n"
        "[future]\r\n"
        "0000000000000005\t1\t2\t0000000000000000\t0000000000000000\t0\t0\t4\t5\t-1\tC:\\skipped.txt\r\n"
        "[recent]\r\n"
        "000000000000000a\t1\t2\t0000000000000000\t0000000000000000\t0\t0\t4\t5\t-1\tC:\\old.txt\r\n"
        "garbage line\r\n"
        "0000000000000014\t1\tx\t0000000000000000\t0000000000000000\t0\t0\t4\t5\t3\tC:\\bad.txt\r\n"
        "000000000000001e\t1\t2\t0000000000000000\t0000000000000000\t0\t0\t4\t5\t3\tC:\\new.txt\r\n"
        "0000000000000028\t1\t2\t0000000000000000\t0000000000000000\t0\t0\t4\t5\t99\tC:\\badenc.txt\r\n"
        "0000000000000005\t1\t2\t0000000000000000\t0000000000000000\t0\t0\t4\t5\t-1\tc:\\OLD.TXT\r\n";
    ASSERT_TRUE(brd_mru_parse(&m, mixed, sizeof mixed - 1));
    ASSERT_EQ(3u, m.count);
    ASSERT_STREQ("C:\\badenc.txt", m.items[0].path);
    ASSERT_EQ(BRD_MRU_ENC_AUTO, m.items[0].encoding);
    ASSERT_STREQ("C:\\new.txt", m.items[1].path);
    ASSERT_EQ(BRD_ENC_CP1251, m.items[1].encoding);
    ASSERT_STREQ("C:\\old.txt", m.items[2].path);
    ASSERT_EQ(BRD_MRU_ENC_AUTO, m.items[2].encoding);
    ASSERT_EQ(0x28u, m.items[0].used_ft);

    brd_mru_free(&m);
}

UTEST(Mru, MergeKeepsNewer)
{
    BrdMru a, b;
    brd_mru_init(&a);
    brd_mru_init(&b);

    ASSERT_TRUE(touch(&a, "C:\\a.txt", 100));
    ASSERT_TRUE(touch(&a, "C:\\b.txt", 500));

    BrdMruEntry v = mk_view(600, 42, 43);
    v.encoding = BRD_ENC_CP866;
    ASSERT_TRUE(brd_mru_touch(&b, "C:\\b.txt", &v));
    ASSERT_TRUE(touch(&b, "C:\\c.txt", 700));

    brd_mru_merge(&a, &b);
    ASSERT_EQ(3u, a.count);
    ASSERT_STREQ("C:\\c.txt", a.items[0].path);
    ASSERT_STREQ("C:\\b.txt", a.items[1].path);
    ASSERT_EQ(42, a.items[1].caret_row);
    ASSERT_EQ(BRD_ENC_CP866, a.items[1].encoding);
    ASSERT_STREQ("C:\\a.txt", a.items[2].path);

    brd_mru_free(&b);
    brd_mru_free(&a);
}

UTEST(Mru, MergeHonoursCap)
{
    BrdMru a, b;
    brd_mru_init(&a);
    brd_mru_init(&b);

    char path[32];
    for (unsigned i = 0; i < BRD_MRU_CAP; i++) {
        snprintf(path, sizeof path, "C:\\a%u.txt", i);
        ASSERT_TRUE(touch(&a, path, 100 + i));
    }
    for (unsigned i = 0; i < BRD_MRU_CAP; i++) {
        snprintf(path, sizeof path, "C:\\b%u.txt", i);
        ASSERT_TRUE(touch(&b, path, 1000 + i));
    }

    brd_mru_merge(&a, &b);
    ASSERT_EQ((size_t)BRD_MRU_CAP, a.count);
    ASSERT_STREQ("C:\\b15.txt", a.items[0].path);
    ASSERT_STREQ("C:\\b0.txt", a.items[BRD_MRU_CAP - 1].path);

    brd_mru_free(&b);
    brd_mru_free(&a);
}

UTEST(Mru, NullViewStillOrders)
{
    BrdMru m;
    brd_mru_init(&m);

    ASSERT_TRUE(brd_mru_touch(&m, "C:\\a.txt", NULL));
    ASSERT_TRUE(brd_mru_touch(&m, "C:\\b.txt", NULL));
    ASSERT_EQ(2u, m.count);
    ASSERT_TRUE(m.items[0].used_ft > m.items[1].used_ft);
    ASSERT_STREQ("C:\\b.txt", m.items[0].path);
    ASSERT_EQ(0, m.items[0].caret_row);
    ASSERT_EQ(BRD_MRU_ENC_AUTO, m.items[0].encoding);

    brd_mru_free(&m);
}

/* ── find/replace history (settings format v4) ───────────────────────── */

UTEST(Mru, HistPushDedupesAndCaps)
{
    BrdHistEntry list[BRD_HIST_CAP];
    int count = 0;
    memset(list, 0, sizeof list);

    brd_hist_push(list, &count, (const uint8_t *)"alpha", 5);
    brd_hist_push(list, &count, (const uint8_t *)"beta", 4);
    ASSERT_EQ(2, count);
    ASSERT_EQ(4, (int)list[0].len);
    ASSERT_TRUE(memcmp(list[0].text, "beta", 4) == 0);

    /* an existing entry moves to the front without duplication */
    brd_hist_push(list, &count, (const uint8_t *)"alpha", 5);
    ASSERT_EQ(2, count);
    ASSERT_TRUE(memcmp(list[0].text, "alpha", 5) == 0);

    char buf[32];
    for (int i = 0; i < 30; i++) {
        int n = snprintf(buf, sizeof buf, "p%02d", i);
        brd_hist_push(list, &count, (const uint8_t *)buf, (uint32_t)n);
    }
    ASSERT_EQ(BRD_HIST_CAP, count);
    ASSERT_TRUE(memcmp(list[0].text, "p29", 3) == 0);

    /* texts beyond the storage cap are not remembered */
    const uint8_t *first = list[0].text;
    uint16_t first_len = list[0].len;
    static uint8_t big[BRD_HIST_TEXT_MAX + 1];
    memset(big, 'x', sizeof big);
    brd_hist_push(list, &count, big, (uint32_t)sizeof big);
    ASSERT_EQ(BRD_HIST_CAP, count);
    ASSERT_EQ(first_len, list[0].len);
    ASSERT_TRUE(memcmp(list[0].text, first, first_len) == 0);
}

UTEST(Mru, FindPrefsRoundTrip)
{
    BrdMru m;
    brd_mru_init(&m);
    BrdMruEntry v = mk_view(1, 0, 0);
    ASSERT_TRUE(brd_mru_touch(&m, "C:\\a.txt", &v));

    m.find.flags = 0x07u;   /* case + whole word + wrap */
    static const uint8_t p1[] = {
        0xC3, 0x9C, 'n', 0xC3, 0xAF, ' ', '%', '2', '5', ' ',
        0xD0, 0xBF, 0xD1, 0x80, 0xD0, 0xB8,
    };
    brd_hist_push(m.find.find, &m.find.find_count, p1,
                  (uint32_t)sizeof p1);
    brd_hist_push(m.find.find, &m.find.find_count,
                  (const uint8_t *)"plain", 5);
    ASSERT_EQ(2, m.find.find_count);
    brd_hist_push(m.find.replace, &m.find.replace_count,
                  (const uint8_t *)"rep\tace", 7);

    size_t len = 0;
    char *text = brd_mru_serialize(&m, &len);
    ASSERT_TRUE(text != NULL);
    ASSERT_TRUE(strstr(text, "version=5") != NULL);
    ASSERT_TRUE(strstr(text, "[find]") != NULL);
    ASSERT_TRUE(strstr(text, "[replace]") != NULL);

    BrdMru r;
    brd_mru_init(&r);
    ASSERT_TRUE(brd_mru_parse(&r, text, len));
    free(text);

    ASSERT_EQ(1u, r.count);
    ASSERT_EQ(0x07u, r.find.flags);
    ASSERT_EQ(2, r.find.find_count);
    /* most recent first: "plain" was pushed after p1 */
    ASSERT_EQ(5, (int)r.find.find[0].len);
    ASSERT_TRUE(memcmp(r.find.find[0].text, "plain", 5) == 0);
    ASSERT_EQ((int)sizeof p1, (int)r.find.find[1].len);
    ASSERT_TRUE(memcmp(r.find.find[1].text, p1, sizeof p1) == 0);
    ASSERT_EQ(1, r.find.replace_count);
    ASSERT_EQ(7, (int)r.find.replace[0].len);
    ASSERT_TRUE(memcmp(r.find.replace[0].text, "rep\tace", 7) == 0);

    brd_mru_free(&r);
    brd_mru_free(&m);
}

UTEST(Mru, Version2Rejected)
{
    BrdMru m;
    brd_mru_init(&m);
    static const char doc[] =
        "version=2\n[recent]\n"
        "0000000000000001\t0\t0\t0\t0\t0\t-1\tC:\\a.txt\n";
    ASSERT_FALSE(brd_mru_parse(&m, doc, sizeof doc - 1));
    ASSERT_EQ(0u, m.count);
    ASSERT_EQ(0, m.find.find_count);
    brd_mru_free(&m);
}

UTEST(Mru, MergeFillsFindPrefsOnlyWhenMemoryNeverTouched)
{
    BrdMru mem, disk, other;
    brd_mru_init(&mem);
    brd_mru_init(&disk);
    brd_mru_init(&other);

    disk.find.flags = 2;
    brd_hist_push(disk.find.find, &disk.find.find_count,
                  (const uint8_t *)"disk", 4);
    brd_mru_merge(&mem, &disk);
    ASSERT_EQ(2u, mem.find.flags);
    ASSERT_EQ(1, mem.find.find_count);

    /* a writer that owns find prefs keeps them */
    other.find.flags = 5;
    brd_mru_merge(&mem, &other);
    ASSERT_EQ(2u, mem.find.flags);
    ASSERT_EQ(1, mem.find.find_count);

    brd_mru_free(&other);
    brd_mru_free(&disk);
    brd_mru_free(&mem);
}

UTEST(Mru, SettingsRoundTrip)
{
    BrdMru m;
    brd_mru_init(&m);
    ASSERT_EQ(BRD_RELOAD_AUTO, m.settings.reload_on_activate);
    ASSERT_TRUE(m.settings.show_line_numbers);
    m.settings.reload_on_activate = BRD_RELOAD_TOAST;
    m.settings.show_line_numbers = false;
    m.settings_dirty = true;

    size_t len = 0;
    char *text = brd_mru_serialize(&m, &len);
    ASSERT_TRUE(text != NULL);
    ASSERT_TRUE(strstr(text, "[settings]") != NULL);
    ASSERT_TRUE(strstr(text, "reload_on_activate=0") != NULL);
    ASSERT_TRUE(strstr(text, "show_line_numbers=0") != NULL);

    BrdMru r;
    brd_mru_init(&r);
    ASSERT_TRUE(brd_mru_parse(&r, text, len));
    free(text);
    ASSERT_EQ(BRD_RELOAD_TOAST, r.settings.reload_on_activate);
    ASSERT_FALSE(r.settings.show_line_numbers);
    ASSERT_FALSE(r.settings_dirty);
    brd_mru_free(&r);

    m.settings.reload_on_activate = BRD_RELOAD_ASK;
    text = brd_mru_serialize(&m, &len);
    ASSERT_TRUE(text != NULL);
    ASSERT_TRUE(strstr(text, "reload_on_activate=1") != NULL);
    ASSERT_TRUE(strstr(text, "show_line_numbers=0") != NULL);
    brd_mru_init(&r);
    ASSERT_TRUE(brd_mru_parse(&r, text, len));
    free(text);
    ASSERT_EQ(BRD_RELOAD_ASK, r.settings.reload_on_activate);
    ASSERT_FALSE(r.settings.show_line_numbers);
    brd_mru_free(&r);

    brd_mru_free(&m);
}

UTEST(Mru, SettingsDefaultsAndTolerance)
{
    BrdMru m;
    brd_mru_init(&m);
    ASSERT_EQ(BRD_RELOAD_AUTO, m.settings.reload_on_activate);
    ASSERT_TRUE(m.settings.show_line_numbers);

    static const char no_section[] = "version=5\n[recent]\n";
    ASSERT_TRUE(brd_mru_parse(&m, no_section, sizeof no_section - 1));
    ASSERT_EQ(BRD_RELOAD_AUTO, m.settings.reload_on_activate);
    ASSERT_TRUE(m.settings.show_line_numbers);

    /* the old key is not read any more */
    static const char legacy[] =
        "version=5\n[settings]\nprompt_reload=0\n";
    ASSERT_TRUE(brd_mru_parse(&m, legacy, sizeof legacy - 1));
    ASSERT_EQ(BRD_RELOAD_AUTO, m.settings.reload_on_activate);
    ASSERT_TRUE(m.settings.show_line_numbers);

    static const char bad[] =
        "version=5\n[settings]\nreload_on_activate=3\n";
    ASSERT_TRUE(brd_mru_parse(&m, bad, sizeof bad - 1));
    ASSERT_EQ(BRD_RELOAD_AUTO, m.settings.reload_on_activate);
    ASSERT_TRUE(m.settings.show_line_numbers);

    static const char toast[] =
        "version=5\n[settings]\nreload_on_activate=0\n";
    ASSERT_TRUE(brd_mru_parse(&m, toast, sizeof toast - 1));
    ASSERT_EQ(BRD_RELOAD_TOAST, m.settings.reload_on_activate);

    static const char ask[] =
        "version=5\n[settings]\nreload_on_activate=1\n";
    ASSERT_TRUE(brd_mru_parse(&m, ask, sizeof ask - 1));
    ASSERT_EQ(BRD_RELOAD_ASK, m.settings.reload_on_activate);
    ASSERT_TRUE(m.settings.show_line_numbers);

    static const char no_numbers[] =
        "version=5\n[settings]\nshow_line_numbers=0\n";
    ASSERT_TRUE(brd_mru_parse(&m, no_numbers, sizeof no_numbers - 1));
    ASSERT_FALSE(m.settings.show_line_numbers);

    static const char bad_numbers[] =
        "version=5\n[settings]\nshow_line_numbers=2\n";
    ASSERT_TRUE(brd_mru_parse(&m, bad_numbers, sizeof bad_numbers - 1));
    ASSERT_TRUE(m.settings.show_line_numbers);

    brd_mru_free(&m);
}

UTEST(Mru, MergeSettingsOnlyWhenNotDirty)
{
    BrdMru mem, disk;
    brd_mru_init(&mem);
    brd_mru_init(&disk);
    disk.settings.reload_on_activate = BRD_RELOAD_TOAST;
    disk.settings.show_line_numbers = false;

    brd_mru_merge(&mem, &disk);
    ASSERT_EQ(BRD_RELOAD_TOAST, mem.settings.reload_on_activate);
    ASSERT_FALSE(mem.settings.show_line_numbers);

    BrdMru own;
    brd_mru_init(&own);
    own.settings.reload_on_activate = BRD_RELOAD_ASK;
    own.settings.show_line_numbers = true;
    own.settings_dirty = true;
    brd_mru_merge(&own, &disk);
    ASSERT_EQ(BRD_RELOAD_ASK, own.settings.reload_on_activate);
    ASSERT_TRUE(own.settings.show_line_numbers);

    brd_mru_free(&own);
    brd_mru_free(&disk);
    brd_mru_free(&mem);
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
#if defined(_WIN32) && defined(_DEBUG)
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX
                 | SEM_NOOPENFILEERRORBOX);
#endif
    setvbuf(stdout, NULL, _IONBF, 0);
    return utest_main(argc, argv);
}
