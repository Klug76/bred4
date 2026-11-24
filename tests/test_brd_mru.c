/*
 * tests/test_brd_mru.c — MRU list semantics and text format.
 *
 * Covers ordering, path identity (byte-exact and case-folded), the entry
 * cap, view-only updates, spelling adoption, removal/clear, merge across
 * processes, escaping round-trip for non-ASCII and control bytes, and
 * tolerant parsing of hand-edited or damaged files.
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
    v.encoding  = BRD_ENC_AUTO;
    brd_view_persist_init(&v.view);
    v.view.flags = BRD_VIEW_HAS_CARET | BRD_VIEW_HAS_CELL
                 | BRD_VIEW_HAS_SOURCE | BRD_VIEW_HAS_SCROLL;
    v.view.caret_row  = row;
    v.view.caret_col  = col;
    v.view.caret_cell = col;
    v.view.src_off = (uint64_t)col * 2;
    v.view.src_line_off = (uint64_t)col;
    v.view.src_at_eol = (col % 2) != 0;
    v.view.caret_affinity = (uint8_t)(col % 2);
    v.view.h_scroll  = row;
    v.view.v_scroll  = col;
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

    ASSERT_TRUE(touch(&m, "C:\\a.txt", 400));
    ASSERT_EQ(3u, m.count);
    ASSERT_STREQ("C:\\a.txt", m.items[0].path);
    ASSERT_STREQ("C:\\c.txt", m.items[1].path);
    ASSERT_EQ(400u, m.items[0].used_ft);

    brd_mru_free(&m);
}

UTEST(Mru, CaseVariantsDifferWhenExact)
{
    BrdMru m;
    brd_mru_init(&m);

    ASSERT_TRUE(touch(&m, "/home/u/README", 100));
    ASSERT_TRUE(touch(&m, "/home/u/readme", 200));
    ASSERT_EQ(2u, m.count);
    ASSERT_STREQ("/home/u/readme", m.items[0].path);
    ASSERT_STREQ("/home/u/README", m.items[1].path);

    brd_mru_free(&m);
}

UTEST(Mru, FoldMergesCaseVariantsAndAdoptsSpelling)
{
    BrdMru m;
    brd_mru_init(&m);
    brd_mru_set_fold_case(&m, true);

    ASSERT_TRUE(touch(&m, "C:\\Привет.txt", 100));
    ASSERT_TRUE(touch(&m, "c:\\привет.TXT", 200));
    ASSERT_EQ(1u, m.count);
    ASSERT_STREQ("c:\\привет.TXT", m.items[0].path);
    ASSERT_EQ(200u, m.items[0].used_ft);

    ASSERT_TRUE(touch(&m, "C:\\README", 300));
    ASSERT_TRUE(touch(&m, "c:\\readme", 400));
    ASSERT_EQ(2u, m.count);
    ASSERT_STREQ("c:\\readme", m.items[0].path);

    BrdMruEntry v = mk_view(500, 1, 2);
    ASSERT_TRUE(brd_mru_update_view(&m, "C:\\ReAdMe", &v));
    ASSERT_EQ(2u, m.count);
    ASSERT_STREQ("C:\\ReAdMe", m.items[0].path);
    ASSERT_EQ(1, m.items[0].view.caret_row);

    ASSERT_TRUE(brd_mru_remove(&m, "C:\\readme"));
    ASSERT_EQ(1u, m.count);

    brd_mru_free(&m);
}

UTEST(Mru, StampUsesListMax)
{
    BrdMru m;
    brd_mru_init(&m);

    ASSERT_TRUE(touch(&m, "C:\\a.txt", 100));
    ASSERT_TRUE(touch(&m, "C:\\b.txt", 500));
    ASSERT_EQ(2u, m.count);
    m.items[1].used_ft = 900;   /* a tail entry with a future stamp */

    ASSERT_TRUE(brd_mru_touch(&m, "C:\\c.txt", NULL));
    ASSERT_EQ(3u, m.count);
    ASSERT_STREQ("C:\\c.txt", m.items[0].path);
    ASSERT_EQ(901u, m.items[0].used_ft);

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
    ASSERT_TRUE(brd_mru_update_view(&m, "C:\\a.txt", &nv));
    ASSERT_EQ(1u, m.count);
    ASSERT_EQ(9, m.items[0].view.caret_row);
    ASSERT_EQ(13, m.items[0].view.caret_col);

    brd_mru_free(&m);
}

UTEST(Mru, SetLanguage)
{
    BrdMru m;
    brd_mru_init(&m);
    ASSERT_TRUE(touch(&m, "C:\\a.txt", 100));
    ASSERT_TRUE(touch(&m, "C:\\b.txt", 200));
    ASSERT_STREQ("C:\\b.txt", m.items[0].path);

    ASSERT_TRUE(brd_mru_set_lang(&m, "C:\\a.txt", "nginx"));
    ASSERT_EQ(2u, m.count);
    ASSERT_STREQ("C:\\a.txt", m.items[0].path);
    ASSERT_STREQ("nginx", m.items[0].lang);
    ASSERT_TRUE(m.items[0].used_ft > 200u);
    ASSERT_EQ(2, m.items[0].view.caret_row);   /* the view is untouched */

    ASSERT_TRUE(brd_mru_set_lang(&m, "C:\\a.txt", ""));
    ASSERT_STREQ("", m.items[0].lang);
    ASSERT_TRUE(brd_mru_set_lang(&m, "C:\\a.txt", "none"));
    ASSERT_STREQ("none", m.items[0].lang);

    ASSERT_FALSE(brd_mru_set_lang(&m, "C:\\a.txt", "klingon"));
    ASSERT_FALSE(brd_mru_set_lang(&m, "C:\\missing.txt", "nginx"));
    ASSERT_FALSE(brd_mru_set_lang(&m, NULL, "nginx"));
    ASSERT_FALSE(brd_mru_set_lang(&m, "C:\\a.txt", NULL));

    size_t len = 0;
    char *text = brd_mru_serialize(&m, &len);
    ASSERT_TRUE(text != NULL);
    BrdMru parsed;
    brd_mru_init(&parsed);
    ASSERT_TRUE(brd_mru_parse(&parsed, text, len));
    free(text);
    bool found = false;
    for (size_t i = 0; i < parsed.count; i++) {
        if (strcmp(parsed.items[i].path, "C:\\a.txt") != 0) continue;
        EXPECT_STREQ("none", parsed.items[i].lang);
        found = true;
    }
    ASSERT_TRUE(found);
    brd_mru_free(&parsed);

    brd_mru_free(&m);
}

UTEST(Mru, RemoveAndClear)
{
    BrdMru m;
    brd_mru_init(&m);

    ASSERT_TRUE(touch(&m, "C:\\a.txt", 100));
    ASSERT_TRUE(touch(&m, "C:\\b.txt", 200));
    ASSERT_TRUE(brd_mru_remove(&m, "C:\\a.txt"));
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
    v.view.h_scroll = -1;
    v.view.v_scroll = 7;
    snprintf(v.lang, sizeof v.lang, "%s", "json");
    ASSERT_TRUE(brd_mru_touch(&m, odd, &v));
    ASSERT_TRUE(touch(&m, "C:\\plain.txt", 10));

    size_t len = 0;
    char *text = brd_mru_serialize(&m, &len);
    ASSERT_TRUE(text != NULL);
    ASSERT_EQ(len, strlen(text));
    ASSERT_STRNEQ("version=2\n[recent]\n", text, 19);
    ASSERT_TRUE(strstr(text, "%25") != NULL);

    BrdMru back;
    brd_mru_init(&back);
    ASSERT_TRUE(brd_mru_parse(&back, text, len));
    ASSERT_EQ(2u, back.count);
    ASSERT_STREQ("C:\\plain.txt", back.items[0].path);
    ASSERT_EQ(BRD_ENC_AUTO, back.items[0].encoding);
    ASSERT_STREQ("", back.items[0].lang);
    ASSERT_STREQ(odd, back.items[1].path);
    ASSERT_EQ(BRD_ENC_CP1251, back.items[1].encoding);
    ASSERT_STREQ("json", back.items[1].lang);
    ASSERT_EQ(0x123456789abcdefull, back.items[1].used_ft);
    ASSERT_EQ(3, back.items[1].view.caret_row);
    ASSERT_EQ(5, back.items[1].view.caret_col);
    ASSERT_EQ(5, back.items[1].view.caret_cell);
    ASSERT_EQ(10u, back.items[1].view.src_off);
    ASSERT_EQ(5u, back.items[1].view.src_line_off);
    ASSERT_TRUE(back.items[1].view.src_at_eol);
    ASSERT_EQ(1, back.items[1].view.caret_affinity);
    ASSERT_EQ(-1, back.items[1].view.h_scroll);
    ASSERT_EQ(7, back.items[1].view.v_scroll);

    free(text);
    brd_mru_free(&back);
    brd_mru_free(&m);
}

UTEST(Mru, ParseTolerance)
{
    BrdMru m;
    brd_mru_init(&m);
    /* the fixture repeats one path in another case; a case-insensitive
     * platform must collapse it while parsing */
    brd_mru_set_fold_case(&m, true);

    ASSERT_FALSE(brd_mru_parse(&m, "", 0));
    ASSERT_EQ(0u, m.count);

    const char bad_version[] = "version=0\n[recent]\n";
    ASSERT_FALSE(brd_mru_parse(&m, bad_version,
                               sizeof bad_version - 1));
    ASSERT_EQ(0u, m.count);

    /* old versions are rejected as a whole: the format bump resets the list */
    const char old_v3[] = "version=3\n[recent]\n";
    ASSERT_FALSE(brd_mru_parse(&m, old_v3, sizeof old_v3 - 1));
    ASSERT_EQ(0u, m.count);

    const char old_v4[] = "version=4\n[recent]\n";
    ASSERT_FALSE(brd_mru_parse(&m, old_v4, sizeof old_v4 - 1));
    ASSERT_EQ(0u, m.count);

    const char empty_v2[] = "version=2\n[recent]\n";
    ASSERT_TRUE(brd_mru_parse(&m, empty_v2, sizeof empty_v2 - 1));
    ASSERT_EQ(0u, m.count);

    const char no_header[] = "[recent]\n";
    ASSERT_FALSE(brd_mru_parse(&m, no_header, sizeof no_header - 1));

    const char mixed[] =
        "; hand-edited\r\n"
        "version=2\r\n"
        "[future]\r\n"
        "0000000000000005\t1\t9\t1\t2\t-1\tffffffffffffffff\t0000000000000000\t0\t0\t4\t5\t\tC:\\skipped.txt\r\n"
        "[recent]\r\n"
        "000000000000000a\t-1\t9\t1\t2\t-1\tffffffffffffffff\t0000000000000000\t0\t0\t4\t5\tjson\tC:\\old.txt\r\n"
        "garbage line\r\n"
        "0000000000000014\t1\t9\t1\tx\t-1\tffffffffffffffff\t0000000000000000\t0\t0\t4\t5\t\tC:\\bad.txt\r\n"
        "000000000000001e\t3\t9\t1\t2\t-1\tffffffffffffffff\t0000000000000000\t0\t0\t4\t5\tnone\tC:\\new.txt\r\n"
        "0000000000000028\t99\t9\t1\t2\t-1\tffffffffffffffff\t0000000000000000\t0\t0\t4\t5\t\tC:\\badenc.txt\r\n"
        "0000000000000005\t-1\t9\t1\t2\t-1\tffffffffffffffff\t0000000000000000\t0\t0\t4\t5\t\tc:\\OLD.TXT\r\n";
    ASSERT_TRUE(brd_mru_parse(&m, mixed, sizeof mixed - 1));
    ASSERT_EQ(3u, m.count);
    ASSERT_STREQ("C:\\badenc.txt", m.items[0].path);
    ASSERT_EQ(BRD_ENC_AUTO, m.items[0].encoding);
    ASSERT_STREQ("C:\\new.txt", m.items[1].path);
    ASSERT_EQ(BRD_ENC_CP1251, m.items[1].encoding);
    ASSERT_STREQ("C:\\old.txt", m.items[2].path);
    ASSERT_EQ(BRD_ENC_AUTO, m.items[2].encoding);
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
    ASSERT_EQ(42, a.items[1].view.caret_row);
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
    ASSERT_EQ(0, m.items[0].view.caret_row);
    ASSERT_EQ(BRD_ENC_AUTO, m.items[0].encoding);

    brd_mru_free(&m);
}

UTEST(Mru, AllEncodingsRoundTrip)
{
    const BrdEncoding *list = NULL;
    size_t n = 0;
    brd_enc_list(&list, &n);
    ASSERT_TRUE(n > 0);

    for (size_t i = 0; i < n; i++) {
        BrdMru m;
        brd_mru_init(&m);
        BrdMruEntry v = mk_view(1, 2, 3);
        v.encoding = (int32_t)list[i];
        ASSERT_TRUE(brd_mru_touch(&m, "C:\\enc.txt", &v));
        size_t len = 0;
        char *text = brd_mru_serialize(&m, &len);
        ASSERT_TRUE(text != NULL);
        BrdMru back;
        brd_mru_init(&back);
        ASSERT_TRUE(brd_mru_parse(&back, text, len));
        ASSERT_EQ(1u, back.count);
        ASSERT_EQ((int)list[i], (int)back.items[0].encoding);
        free(text);
        brd_mru_free(&back);
        brd_mru_free(&m);
    }
}

UTEST(Mru, Version1Rejected)
{
    BrdMru m;
    brd_mru_init(&m);
    static const char doc[] =
        "version=1\n[recent]\n"
        "0000000000000001\t0\t0\t0\t0\t0\t-1\tC:\\a.txt\n";
    ASSERT_FALSE(brd_mru_parse(&m, doc, sizeof doc - 1));
    ASSERT_EQ(0u, m.count);
    brd_mru_free(&m);
}

UTEST(Mru, RekeyAndDedupeCollapseSpellings)
{
    BrdMru m;
    brd_mru_init(&m);
    ASSERT_TRUE(touch(&m, "./a.txt", 100));
    ASSERT_TRUE(touch(&m, "/home/u/a.txt", 200));
    ASSERT_EQ(2u, m.count);

    /* both spellings canonicalize to one path on the platform side */
    ASSERT_TRUE(brd_mru_rekey(&m, 1, "/home/u/a.txt"));
    brd_mru_dedupe(&m);
    ASSERT_EQ(1u, m.count);
    ASSERT_STREQ("/home/u/a.txt", m.items[0].path);
    ASSERT_EQ(200u, m.items[0].used_ft);   /* the newer entry survives */

    ASSERT_FALSE(brd_mru_rekey(&m, 7, "/x"));
    ASSERT_FALSE(brd_mru_rekey(&m, 0, ""));
    brd_mru_free(&m);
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
