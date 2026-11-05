#include "utest.h"
#include "core/brd_ini.h"
#include <stdlib.h>
#include <string.h>

UTEST(BrdIni, WriterShape)
{
    BrdIniWriter w;
    brd_ini_w_init(&w);
    brd_ini_w_header(&w, 1);
    brd_ini_w_section(&w, "settings");
    brd_ini_w_key_i32(&w, "reload_on_activate", 2);
    brd_ini_w_key_u32(&w, "flags", 4);
    brd_ini_w_key_u64_hex(&w, "used_ft", 0xff);
    size_t len = 0;
    char *text = brd_ini_w_finish(&w, &len);
    ASSERT_TRUE(text != NULL);
    ASSERT_STREQ("version=1\n"
                 "[settings]\n"
                 "reload_on_activate=2\n"
                 "flags=4\n"
                 "used_ft=00000000000000ff\n", text);
    ASSERT_EQ(strlen(text), len);
    free(text);
}

UTEST(BrdIni, ReaderSectionsKeysAndRaw)
{
    const char text[] =
        "; comment\r\n"
        "# another\r\n"
        "version=1\r\n"
        "\r\n"
        "[settings]\r\n"
        "flags=4\r\n"
        "[future]\r\n"
        "x=y\r\n"
        "[recent]\r\n"
        "raw\tline\r\n";

    BrdIniReader r;
    ASSERT_TRUE(brd_ini_r_init(&r, text, sizeof text - 1, 1));

    BrdIniLine line;
    ASSERT_TRUE(brd_ini_r_next(&r, &line));
    ASSERT_STREQ("settings", r.section);
    ASSERT_TRUE(line.key != NULL);
    ASSERT_EQ(5, (int)line.key_len);
    ASSERT_EQ(1, (int)line.value_len);
    ASSERT_MEMEQ("flags", line.key, 5);
    ASSERT_MEMEQ("4", line.value, 1);

    ASSERT_TRUE(brd_ini_r_next(&r, &line));
    ASSERT_STREQ("future", r.section);
    ASSERT_EQ(1, (int)line.key_len);
    ASSERT_EQ(1, (int)line.value_len);
    ASSERT_MEMEQ("x", line.key, 1);
    ASSERT_MEMEQ("y", line.value, 1);

    ASSERT_TRUE(brd_ini_r_next(&r, &line));
    ASSERT_STREQ("recent", r.section);
    ASSERT_TRUE(line.key == NULL);
    ASSERT_EQ(8, (int)line.value_len);
    ASSERT_MEMEQ("raw\tline", line.value, 8);

    ASSERT_FALSE(brd_ini_r_next(&r, &line));
}

UTEST(BrdIni, EscapingRoundTrip)
{
    const uint8_t src[] = { 'a', '\t', '\n', '%', 0x7f, 0xc3, 0x9f };
    BrdIniWriter w;
    brd_ini_w_init(&w);
    brd_ini_w_header(&w, 1);
    brd_ini_w_section(&w, "x");
    brd_ini_w_key_escaped(&w, "k", src, sizeof src);
    size_t len = 0;
    char *text = brd_ini_w_finish(&w, &len);
    ASSERT_TRUE(text != NULL);
    const char *line = strstr(text, "k=");
    ASSERT_TRUE(line != NULL);
    line += 2;
    size_t n = len - (size_t)(line - text) - 1;
    char *back = brd_ini_unescape(line, n);
    ASSERT_TRUE(back != NULL);
    ASSERT_MEMEQ(src, back, sizeof src);
    ASSERT_EQ(0, (int)back[sizeof src]);
    free(back);
    free(text);
}

UTEST(BrdIni, BadHeaders)
{
    BrdIniReader r;
    const char wrong[] = "version=2\n[a]\n";
    ASSERT_FALSE(brd_ini_r_init(&r, wrong, sizeof wrong - 1, 1));

    const char missing[] = "[a]\n";
    ASSERT_FALSE(brd_ini_r_init(&r, missing, sizeof missing - 1, 1));

    const char late[] = "[a]\nversion=1\n";
    ASSERT_FALSE(brd_ini_r_init(&r, late, sizeof late - 1, 1));

    const char empty[] = "";
    ASSERT_FALSE(brd_ini_r_init(&r, empty, 0, 1));

    const char ok[] = "; c\n\nversion=1\n";
    ASSERT_TRUE(brd_ini_r_init(&r, ok, sizeof ok - 1, 1));
}

UTEST(BrdIni, NumberParsing)
{
    int32_t i = 0;
    ASSERT_TRUE(brd_ini_parse_i32("0", 1, &i));       ASSERT_EQ(0, (int)i);
    ASSERT_TRUE(brd_ini_parse_i32("-1", 2, &i));      ASSERT_EQ(-1, (int)i);
    ASSERT_TRUE(brd_ini_parse_i32("2147483647", 10, &i));
    ASSERT_TRUE(brd_ini_parse_i32("-2147483648", 11, &i));
    ASSERT_FALSE(brd_ini_parse_i32("2147483648", 10, &i));
    ASSERT_FALSE(brd_ini_parse_i32("", 0, &i));
    ASSERT_FALSE(brd_ini_parse_i32("1x", 2, &i));

    uint32_t u = 0;
    ASSERT_TRUE(brd_ini_parse_u32("4294967295", 10, &u));
    ASSERT_EQ(4294967295u, u);
    ASSERT_FALSE(brd_ini_parse_u32("4294967296", 10, &u));
    ASSERT_FALSE(brd_ini_parse_u32("-1", 2, &u));

    uint64_t h = 0;
    ASSERT_TRUE(brd_ini_parse_u64_hex("10", 2, &h));  ASSERT_EQ(16, (int)h);
    ASSERT_TRUE(brd_ini_parse_u64_hex("ff", 2, &h));  ASSERT_EQ(255, (int)h);
    ASSERT_TRUE(brd_ini_parse_u64_hex("ffffffffffffffff", 16, &h));
    ASSERT_EQ(UINT64_MAX, h);
    ASSERT_FALSE(brd_ini_parse_u64_hex("gg", 2, &h));
    ASSERT_FALSE(brd_ini_parse_u64_hex("", 0, &h));
}

UTEST(BrdIni, UnescapeRejectsBadForms)
{
    char *p = brd_ini_unescape("a%09b", 5);
    ASSERT_TRUE(p != NULL);
    ASSERT_STREQ("a\tb", p);
    free(p);

    p = brd_ini_unescape("%25", 3);
    ASSERT_TRUE(p != NULL);
    ASSERT_STREQ("%", p);
    free(p);

    ASSERT_TRUE(brd_ini_unescape("%", 1) == NULL);
    ASSERT_TRUE(brd_ini_unescape("%0", 2) == NULL);
    ASSERT_TRUE(brd_ini_unescape("%GG", 3) == NULL);
    ASSERT_TRUE(brd_ini_unescape("%00", 3) == NULL);
}

UTEST(BrdIni, EmptyWriter)
{
    BrdIniWriter w;
    brd_ini_w_init(&w);
    size_t len = 1;
    char *text = brd_ini_w_finish(&w, &len);
    ASSERT_TRUE(text != NULL);
    ASSERT_EQ(0, (int)len);
    ASSERT_STREQ("", text);
    free(text);
}

UTEST_MAIN()
