#include "utest.h"
#include "core/brd_update.h"
#include "core/diag/brd_json_dom.h"
#include <string.h>

/*
 * Covers update version ordering, release selection from the GitHub releases
 * JSON, release-notes rendering, signed manifest validation and the JSON DOM
 * additions this module relies on (root accessor, surrogate pairs).
 */

static const char k_releases[] =
    "["
    "{\"tag_name\":\"v0.5.0\",\"draft\":true},"
    "{\"tag_name\":\"v0.4.0\",\"draft\":false,\"body\":\"notes-0.4.0\"},"
    "{\"tag_name\":\"v0.3.4\",\"draft\":false},"
    "{\"tag_name\":\"nightly\",\"draft\":false},"
    "{\"tag_name\":\"v0.3.3\",\"draft\":false}"
    "]";

static const char k_releases_suffix[] =
    "["
    "{\"tag_name\":\"v0.4.0-beta.2\",\"draft\":false},"
    "{\"tag_name\":\"v0.4.0\",\"draft\":false}"
    "]";

static const char k_manifest[] =
    "{\"schema\":1,\"product\":\"bred4\",\"version\":\"0.3.4\",\"arch\":\"x64\","
    "\"asset\":\"bred4-0.3.4-windows-x64.exe\",\"size\":6639104,"
    "\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\"}";

static BrdUpdateManifestStatus manifest_status(const char *json)
{
    BrdUpdateManifest m;
    return brd_update_manifest_parse(json, strlen(json), &m);
}

UTEST(BrdUpdateVersion, Parse)
{
    BrdUpdateVersion v;
    ASSERT_TRUE(brd_update_version_parse("0.3.3", 5, &v));
    ASSERT_EQ(0, (int)v.major);
    ASSERT_EQ(3, (int)v.minor);
    ASSERT_EQ(3, (int)v.patch);
    ASSERT_FALSE(v.suffix);

    ASSERT_TRUE(brd_update_version_parse("10.20.30", 8, &v));
    ASSERT_EQ(10, (int)v.major);
    ASSERT_EQ(20, (int)v.minor);
    ASSERT_EQ(30, (int)v.patch);

    ASSERT_TRUE(brd_update_version_parse("0.4.0-beta.2", 12, &v));
    ASSERT_TRUE(v.suffix);

    ASSERT_FALSE(brd_update_version_parse("", 0, &v));
    ASSERT_FALSE(brd_update_version_parse("0", 1, &v));
    ASSERT_FALSE(brd_update_version_parse("0.1", 3, &v));
    ASSERT_FALSE(brd_update_version_parse("0.1.", 4, &v));
    ASSERT_FALSE(brd_update_version_parse("1.2.3.4", 7, &v));
    ASSERT_FALSE(brd_update_version_parse("1..2", 4, &v));
    ASSERT_FALSE(brd_update_version_parse("v1.2.3", 6, &v));
    ASSERT_FALSE(brd_update_version_parse("1.2.3 ", 6, &v));
    ASSERT_FALSE(brd_update_version_parse("1.2.3-", 6, &v));
    ASSERT_FALSE(brd_update_version_parse("4294967296.0.0", 14, &v));
}

UTEST(BrdUpdateVersion, Compare)
{
    BrdUpdateVersion a, b;
    ASSERT_TRUE(brd_update_version_parse("0.3.3", 5, &a));
    ASSERT_TRUE(brd_update_version_parse("0.3.3", 5, &b));
    ASSERT_EQ(0, brd_update_version_compare(a, b));

    ASSERT_TRUE(brd_update_version_parse("0.3.4", 5, &b));
    ASSERT_EQ(-1, brd_update_version_compare(a, b));
    ASSERT_EQ(1, brd_update_version_compare(b, a));

    ASSERT_TRUE(brd_update_version_parse("0.10.0", 6, &b));
    ASSERT_EQ(1, brd_update_version_compare(b, a));
    ASSERT_TRUE(brd_update_version_parse("0.9.9", 5, &a));
    ASSERT_EQ(1, brd_update_version_compare(b, a));

    ASSERT_TRUE(brd_update_version_parse("0.4.0", 5, &a));
    ASSERT_TRUE(brd_update_version_parse("0.4.0-beta.10", 13, &b));
    ASSERT_EQ(1, brd_update_version_compare(a, b));
    ASSERT_EQ(-1, brd_update_version_compare(b, a));
}

UTEST(BrdUpdateSelect, NewestFirst)
{
    BrdUpdateCandidates c;
    ASSERT_TRUE(brd_update_releases_select(k_releases, strlen(k_releases),
                                           "0.3.3", &c));
    ASSERT_EQ(2, (int)c.count);
    ASSERT_STREQ("v0.4.0", c.items[0].tag);
    ASSERT_EQ(4, (int)c.items[0].version.minor);
    ASSERT_STREQ("v0.3.4", c.items[1].tag);
}

UTEST(BrdUpdateSelect, DraftAndGarbageSkipped)
{
    static const char json[] =
        "["
        "{\"tag_name\":\"v0.9.0\",\"draft\":true},"
        "{\"tag_name\":\"v0.8.0\"},"
        "{\"tag_name\":\"v0.7.0-beta.1\",\"draft\":false},"
        "{\"tag_name\":42,\"draft\":false},"
        "{\"draft\":false}"
        "]";
    BrdUpdateCandidates c;
    ASSERT_TRUE(brd_update_releases_select(json, strlen(json), "0.3.3", &c));
    ASSERT_EQ(1, (int)c.count);
    ASSERT_STREQ("v0.8.0", c.items[0].tag);
}

UTEST(BrdUpdateSelect, SuffixTagsSkipped)
{
    BrdUpdateCandidates c;
    ASSERT_TRUE(brd_update_releases_select(k_releases_suffix,
                                           strlen(k_releases_suffix), "0.3.3",
                                           &c));
    ASSERT_EQ(1, (int)c.count);
    ASSERT_STREQ("v0.4.0", c.items[0].tag);
}

UTEST(BrdUpdateSelect, SuffixOnlyReleasesYieldNothing)
{
    static const char json[] =
        "["
        "{\"tag_name\":\"v0.9.0-beta.1\",\"draft\":false},"
        "{\"tag_name\":\"v0.8.0-rc.1\",\"draft\":false}"
        "]";
    BrdUpdateCandidates c;
    ASSERT_TRUE(brd_update_releases_select(json, strlen(json), "0.3.3", &c));
    ASSERT_EQ(0, (int)c.count);
}

UTEST(BrdUpdateSelect, LimitsAndDuplicates)
{
    static const char json[] =
        "["
        "{\"tag_name\":\"v1.0.0\"},{\"tag_name\":\"v1.0.1\"},"
        "{\"tag_name\":\"v1.0.2\"},{\"tag_name\":\"v1.0.3\"},"
        "{\"tag_name\":\"v1.0.4\"},{\"tag_name\":\"v1.0.5\"},"
        "{\"tag_name\":\"v1.0.6\"},{\"tag_name\":\"v1.0.7\"},"
        "{\"tag_name\":\"v1.0.8\"},{\"tag_name\":\"v1.0.9\"},"
        "{\"tag_name\":\"V1.0.9\"}"
        "]";
    BrdUpdateCandidates c;
    ASSERT_TRUE(brd_update_releases_select(json, strlen(json), "0.3.3", &c));
    ASSERT_EQ(BRD_UPDATE_MAX_CANDIDATES, (int)c.count);
    ASSERT_STREQ("v1.0.9", c.items[0].tag);
    ASSERT_EQ(0, (int)c.items[7].version.minor);
    ASSERT_EQ(2, (int)c.items[7].version.patch);
}

UTEST(BrdUpdateSelect, MalformedInput)
{
    BrdUpdateCandidates c;
    ASSERT_TRUE(brd_update_releases_select("[]", 2, "0.3.3", &c));
    ASSERT_EQ(0, (int)c.count);
    ASSERT_FALSE(brd_update_releases_select("{}", 2, "0.3.3", &c));
    ASSERT_FALSE(brd_update_releases_select("[", 1, "0.3.3", &c));
    ASSERT_FALSE(brd_update_releases_select("[]", 2, "bad", &c));
    ASSERT_FALSE(brd_update_releases_select("not json", 8, "0.3.3", &c));
}

UTEST(BrdUpdateNotes, Render)
{
    static const char body[] =
        "Intro line\n"
        "<!-- bred4:update-notes -->\n"
        "### Fixes\n"
        "* Save with **admin** rights\n"
        "* `brd_update` parsing\n"
        "* Link [issue 12](https://example.com/i/12)\n"
        "\n"
        "Second paragraph\n"
        "<!-- /bred4:update-notes -->\n"
        "Tail line\n";
    char out[BRD_UPDATE_NOTES_MAX];
    ASSERT_TRUE(brd_update_notes_sanitize(body, strlen(body), out, sizeof(out)));
    ASSERT_STREQ(
        "Fixes\r\n"
        "\xE2\x80\xA2 Save with admin rights\r\n"
        "\xE2\x80\xA2 brd_update parsing\r\n"
        "\xE2\x80\xA2 Link issue 12 (https://example.com/i/12)\r\n"
        "\r\n"
        "Second paragraph",
        out);
}

UTEST(BrdUpdateNotes, CRLFAndNoMarker)
{
    static const char crlf[] =
        "<!-- bred4:update-notes -->\r\n"
        "- one\r\n"
        "<!-- /bred4:update-notes -->\r\n";
    char out[BRD_UPDATE_NOTES_MAX];
    ASSERT_TRUE(brd_update_notes_sanitize(crlf, strlen(crlf), out, sizeof(out)));
    ASSERT_STREQ("\xE2\x80\xA2 one", out);

    static const char plain[] = "No markers here\n";
    ASSERT_FALSE(brd_update_notes_sanitize(plain, strlen(plain), out,
                                           sizeof(out)));
    ASSERT_STREQ("", out);

    static const char empty[] =
        "<!-- bred4:update-notes -->\n<!-- /bred4:update-notes -->\n";
    ASSERT_FALSE(brd_update_notes_sanitize(empty, strlen(empty), out,
                                           sizeof(out)));
    ASSERT_STREQ("", out);
}

UTEST(BrdUpdateNotes, TruncatesAtLineBoundary)
{
    static const char body[] =
        "<!-- bred4:update-notes -->\n"
        "First line\n"
        "Second line that will not fit\n"
        "<!-- /bred4:update-notes -->\n";
    char out[12];
    ASSERT_TRUE(brd_update_notes_sanitize(body, strlen(body), out, sizeof(out)));
    ASSERT_STREQ("First line", out);
    ASSERT_TRUE(strlen(out) < sizeof(out));
}

UTEST(BrdUpdateNotes, ForTag)
{
    static const char json[] =
        "["
        "{\"tag_name\":\"v0.4.0\",\"body\":\"<!-- bred4:update-notes -->\\n"
        "* one\\n<!-- /bred4:update-notes -->\"},"
        "{\"tag_name\":\"v0.3.9\",\"body\":\"plain body\"}"
        "]";
    char out[BRD_UPDATE_NOTES_MAX];
    ASSERT_TRUE(brd_update_notes_for_tag(json, strlen(json), "v0.4.0", out,
                                         sizeof(out)));
    ASSERT_STREQ("\xE2\x80\xA2 one", out);
    ASSERT_FALSE(brd_update_notes_for_tag(json, strlen(json), "v0.3.9", out,
                                          sizeof(out)));
    ASSERT_FALSE(brd_update_notes_for_tag(json, strlen(json), "v0.0.1", out,
                                          sizeof(out)));
}

UTEST(BrdUpdateManifest, Valid)
{
    BrdUpdateManifest m;
    ASSERT_EQ(BRD_UPDATE_MANIFEST_OK,
              brd_update_manifest_parse(k_manifest, strlen(k_manifest), &m));
    ASSERT_EQ(1u, m.schema);
    ASSERT_EQ(3, (int)m.version.minor);
    ASSERT_EQ(4, (int)m.version.patch);
    ASSERT_STREQ("bred4-0.3.4-windows-x64.exe", m.asset);
    ASSERT_EQ((uint64_t)6639104, m.size);
    ASSERT_EQ(0x01, (int)m.sha256[0]);
    ASSERT_EQ(0x23, (int)m.sha256[1]);
    ASSERT_EQ(0xef, (int)m.sha256[31]);
}

UTEST(BrdUpdateManifest, InstallableRejectsSuffix)
{
    static const char beta[] =
        "{\"schema\":1,\"product\":\"bred4\",\"version\":\"0.4.0-beta.1\","
        "\"arch\":\"x64\",\"asset\":\"bred4-0.4.0-beta.1-windows-x64.exe\","
        "\"size\":1,"
        "\"sha256\":\"0123456789abcdef0123456789abcdef"
        "0123456789abcdef0123456789abcdef\"}";
    BrdUpdateManifest m;
    ASSERT_EQ(BRD_UPDATE_MANIFEST_OK,
              brd_update_manifest_parse(beta, strlen(beta), &m));
    ASSERT_TRUE(m.version.suffix);
    ASSERT_FALSE(brd_update_manifest_installable(&m));

    ASSERT_EQ(BRD_UPDATE_MANIFEST_OK,
              brd_update_manifest_parse(k_manifest, strlen(k_manifest), &m));
    ASSERT_TRUE(brd_update_manifest_installable(&m));
    ASSERT_FALSE(brd_update_manifest_installable(NULL));
}

UTEST(BrdUpdateManifest, Unsupported)
{
    ASSERT_EQ(BRD_UPDATE_MANIFEST_UNSUPPORTED,
              manifest_status("{\"schema\":2}"));
    ASSERT_EQ(BRD_UPDATE_MANIFEST_UNSUPPORTED,
              manifest_status("{\"schema\":1,\"product\":\"other\"}"));
    ASSERT_EQ(BRD_UPDATE_MANIFEST_UNSUPPORTED,
              manifest_status("{\"schema\":1,\"product\":\"bred4\","
                              "\"arch\":\"arm64\"}"));
}

UTEST(BrdUpdateManifest, BadFields)
{
    ASSERT_EQ(BRD_UPDATE_MANIFEST_MALFORMED, manifest_status("not json"));
    ASSERT_EQ(BRD_UPDATE_MANIFEST_MALFORMED, manifest_status("[]"));
    ASSERT_EQ(BRD_UPDATE_MANIFEST_BAD_FIELD,
              manifest_status("{\"schema\":1,\"product\":\"bred4\","
                              "\"arch\":\"x64\"}"));
    ASSERT_EQ(BRD_UPDATE_MANIFEST_BAD_FIELD,
              manifest_status("{\"schema\":1,\"product\":\"bred4\","
                              "\"arch\":\"x64\",\"version\":\"0.3.4\","
                              "\"asset\":\"bred4-0.3.5-windows-x64.exe\","
                              "\"size\":1,\"sha256\":\"00\"}"));
    ASSERT_EQ(BRD_UPDATE_MANIFEST_BAD_FIELD,
              manifest_status("{\"schema\":1,\"product\":\"bred4\","
                              "\"arch\":\"x64\",\"version\":\"0.3.4\","
                              "\"asset\":\"bred4-0.3.4-windows-x64.exe\","
                              "\"size\":0,\"sha256\":\"00\"}"));
    ASSERT_EQ(BRD_UPDATE_MANIFEST_BAD_FIELD,
              manifest_status("{\"schema\":1,\"product\":\"bred4\","
                              "\"arch\":\"x64\",\"version\":\"0.3.4\","
                              "\"asset\":\"bred4-0.3.4-windows-x64.exe\","
                              "\"size\":67108865,\"sha256\":\"00\"}"));
    ASSERT_EQ(BRD_UPDATE_MANIFEST_BAD_FIELD,
              manifest_status("{\"schema\":1,\"product\":\"bred4\","
                              "\"arch\":\"x64\",\"version\":\"0.3.4\","
                              "\"asset\":\"bred4-0.3.4-windows-x64.exe\","
                              "\"size\":1,\"sha256\":\"zz\"}"));
}

UTEST(BrdJsonDom, RootArrayAndSurrogates)
{
    static const char json[] =
        "{\"a\":\"\\uD83D\\uDE00\",\"b\":\"\\uD83D\",\"c\":\"\\uDE00\","
        "\"d\":\"\\uD83D\\u0041\"}";
    BrdJsonDom *dom = NULL;
    ASSERT_TRUE(brd_json_dom_parse(json, strlen(json), &dom));
    BrdJsonNode root = brd_json_root(dom);
    ASSERT_EQ(BRD_JSON_OBJECT, (int)brd_json_type(dom, root));

    uint32_t len = 0;
    const char *s = brd_json_str(dom, brd_json_member(dom, root, "a"), &len);
    ASSERT_EQ(4, (int)len);
    ASSERT_EQ(0, memcmp(s, "\xF0\x9F\x98\x80", 4));

    s = brd_json_str(dom, brd_json_member(dom, root, "b"), &len);
    ASSERT_EQ(3, (int)len);
    ASSERT_EQ(0, memcmp(s, "\xEF\xBF\xBD", 3));

    s = brd_json_str(dom, brd_json_member(dom, root, "c"), &len);
    ASSERT_EQ(3, (int)len);
    ASSERT_EQ(0, memcmp(s, "\xEF\xBF\xBD", 3));

    s = brd_json_str(dom, brd_json_member(dom, root, "d"), &len);
    ASSERT_EQ(4, (int)len);
    ASSERT_EQ(0, memcmp(s, "\xEF\xBF\xBD" "A", 4));
    brd_json_dom_free(dom);
}

UTEST(BrdJsonDom, RootArray)
{
    static const char json[] = "[1,2,3]";
    BrdJsonDom *dom = NULL;
    ASSERT_TRUE(brd_json_dom_parse(json, strlen(json), &dom));
    BrdJsonNode root = brd_json_root(dom);
    ASSERT_EQ(BRD_JSON_ARRAY, (int)brd_json_type(dom, root));
    ASSERT_EQ(3, (int)brd_json_array_len(dom, root));
    brd_json_dom_free(dom);
}

UTEST(BrdUpdateSigned, AssetsRequired)
{
    static const char json[] =
        "["
        "{\"tag_name\":\"v0.4.0\",\"assets\":[{\"name\":\"bred4-win64.manifest\"},"
        "{\"name\":\"bred4-win64.manifest.sig\"}]},"
        "{\"tag_name\":\"v0.3.9\",\"assets\":[{\"name\":\"bred4-win64.manifest\"}]},"
        "{\"tag_name\":\"v0.3.8\"}"
        "]";
    ASSERT_TRUE(brd_update_release_signed(json, strlen(json), "v0.4.0"));
    ASSERT_FALSE(brd_update_release_signed(json, strlen(json), "v0.3.9"));
    ASSERT_FALSE(brd_update_release_signed(json, strlen(json), "v0.3.8"));
    ASSERT_FALSE(brd_update_release_signed(json, strlen(json), "v0.0.1"));
    ASSERT_FALSE(brd_update_release_signed("[]", 2, "v0.4.0"));
}

UTEST(BrdUpdateAssets, UrlFromJson)
{
    static const char json[] =
        "[{\"tag_name\":\"v0.4.0\",\"assets\":["
        "{\"name\":\"bred4-win64.manifest\",\"browser_download_url\":"
        "\"https://example.com/dist/v0.4.0/manifest\"},"
        "{\"name\":\"bred4-win64.manifest.sig\",\"browser_download_url\":"
        "\"https://example.com/dist/v0.4.0/sig\"},"
        "{\"name\":\"bred4-0.4.0-windows-x64.exe\",\"browser_download_url\":"
        "\"https://example.com/dist/v0.4.0/bred4.exe\"}]},"
        "{\"tag_name\":\"v0.4.1\",\"assets\":["
        "{\"name\":\"bred4-win64.manifest\",\"browser_download_url\":"
        "\"http://example.com/plain\"}]}]";
    char out[256];
    ASSERT_TRUE(brd_update_asset_url(json, strlen(json), "v0.4.0",
                                     "bred4-win64.manifest", out,
                                     sizeof(out)));
    ASSERT_STREQ("https://example.com/dist/v0.4.0/manifest", out);
    ASSERT_TRUE(brd_update_asset_url(json, strlen(json), "v0.4.0",
                                     "bred4-win64.manifest.sig", out,
                                     sizeof(out)));
    ASSERT_STREQ("https://example.com/dist/v0.4.0/sig", out);
    ASSERT_TRUE(brd_update_asset_url(json, strlen(json), "v0.4.0",
                                     "bred4-0.4.0-windows-x64.exe", out,
                                     sizeof(out)));
    ASSERT_STREQ("https://example.com/dist/v0.4.0/bred4.exe", out);

    ASSERT_FALSE(brd_update_asset_url(json, strlen(json), "v0.4.0",
                                      "missing", out, sizeof(out)));
    ASSERT_FALSE(brd_update_asset_url(json, strlen(json), "v0.9.9",
                                      "bred4-win64.manifest", out,
                                      sizeof(out)));
    ASSERT_FALSE(brd_update_asset_url(json, strlen(json), "v0.4.1",
                                      "bred4-win64.manifest", out,
                                      sizeof(out)));
    char small[12];
    ASSERT_FALSE(brd_update_asset_url(json, strlen(json), "v0.4.0",
                                      "bred4-win64.manifest", small,
                                      sizeof(small)));
    ASSERT_FALSE(brd_update_asset_url("[]", 2, "v0.4.0",
                                      "bred4-win64.manifest", out,
                                      sizeof(out)));
}

UTEST_MAIN()
