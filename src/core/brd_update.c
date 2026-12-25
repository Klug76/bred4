#include "brd_update.h"
#include "diag/brd_json_dom.h"
#include <string.h>

/*
 * brd_update.c — update-check logic. See brd_update.h for the contract.
 */

#define BRD_UPDATE_MANIFEST_MAX_BYTES (64ull * 1024ull * 1024ull)
#define BRD_UPDATE_LINE_MAX 1024

static const char k_notes_begin[] = "<!-- bred4:update-notes -->";
static const char k_notes_end[] = "<!-- /bred4:update-notes -->";

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool parse_u32(const char **p, const char *end, uint32_t *out)
{
    const char *s = *p;
    if (s >= end || !is_digit(*s)) return false;
    uint32_t v = 0;
    while (s < end && is_digit(*s)) {
        uint32_t d = (uint32_t)(*s - '0');
        if (v > (UINT32_MAX - d) / 10u) return false;
        v = v * 10u + d;
        s++;
    }
    *p = s;
    *out = v;
    return true;
}

bool brd_update_version_parse(const char *text, size_t len,
                              BrdUpdateVersion *out)
{
    if (!text || !out) return false;
    const char *p = text;
    const char *end = text + len;
    BrdUpdateVersion v;
    v.suffix = false;
    if (!parse_u32(&p, end, &v.major)) return false;
    if (p >= end || *p != '.') return false;
    p++;
    if (!parse_u32(&p, end, &v.minor)) return false;
    if (p >= end || *p != '.') return false;
    p++;
    if (!parse_u32(&p, end, &v.patch)) return false;
    if (p < end) {
        if (*p != '-') return false;
        p++;
        if (p >= end) return false;
        for (; p < end; p++) {
            unsigned char c = (unsigned char)*p;
            if (c <= 0x20u || c == 0x7Fu) return false;
        }
        v.suffix = true;
    }
    *out = v;
    return true;
}

int brd_update_version_compare(BrdUpdateVersion a, BrdUpdateVersion b)
{
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    if (a.suffix != b.suffix) return a.suffix ? -1 : 1;
    return 0;
}

static bool parse_tag(const char *s, size_t len, BrdUpdateVersion *out)
{
    if (len > 1 && (s[0] == 'v' || s[0] == 'V')) {
        s++;
        len--;
    }
    return brd_update_version_parse(s, len, out);
}

static bool node_string(const BrdJsonDom *dom, BrdJsonNode n, const char **s,
                        uint32_t *len)
{
    if (n < 0 || brd_json_type(dom, n) != BRD_JSON_STRING) return false;
    const char *p = brd_json_str(dom, n, len);
    if (!p) return false;
    *s = p;
    return true;
}

static bool member_string(const BrdJsonDom *dom, BrdJsonNode obj,
                          const char *name, const char **s, uint32_t *len)
{
    return node_string(dom, brd_json_member(dom, obj, name), s, len);
}

static bool member_u64(const BrdJsonDom *dom, BrdJsonNode obj,
                       const char *name, uint64_t *out)
{
    BrdJsonNode n = brd_json_member(dom, obj, name);
    if (n < 0 || brd_json_type(dom, n) != BRD_JSON_NUMBER) return false;
    uint32_t len = 0;
    const char *s = brd_json_scalar(dom, n, &len);
    if (!s || len == 0) return false;
    uint64_t v = 0;
    for (uint32_t i = 0; i < len; i++) {
        if (!is_digit(s[i])) return false;
        uint64_t d = (uint64_t)(s[i] - '0');
        if (v > (UINT64_MAX - d) / 10u) return false;
        v = v * 10u + d;
    }
    *out = v;
    return true;
}

static bool member_equals(const BrdJsonDom *dom, BrdJsonNode obj,
                          const char *name, const char *lit)
{
    uint32_t len = 0;
    const char *s = NULL;
    if (!member_string(dom, obj, name, &s, &len)) return false;
    size_t l = strlen(lit);
    return (size_t)len == l && memcmp(s, lit, l) == 0;
}

static void insert_candidate(BrdUpdateCandidates *out, const char *tag,
                             size_t tag_len, BrdUpdateVersion v)
{
    for (uint32_t i = 0; i < out->count; i++) {
        if (brd_update_version_compare(out->items[i].version, v) == 0) return;
    }
    uint32_t pos = out->count;
    for (uint32_t i = 0; i < out->count; i++) {
        if (brd_update_version_compare(v, out->items[i].version) > 0) {
            pos = i;
            break;
        }
    }
    if (pos >= BRD_UPDATE_MAX_CANDIDATES) return;
    uint32_t last = out->count < BRD_UPDATE_MAX_CANDIDATES
        ? out->count : BRD_UPDATE_MAX_CANDIDATES - 1u;
    for (uint32_t i = last; i > pos; i--) out->items[i] = out->items[i - 1u];
    memset(&out->items[pos], 0, sizeof(out->items[pos]));
    out->items[pos].version = v;
    memcpy(out->items[pos].tag, tag, tag_len);
    out->items[pos].tag[tag_len] = '\0';
    if (out->count < BRD_UPDATE_MAX_CANDIDATES) out->count++;
}

bool brd_update_releases_select(const char *json, size_t len,
                                const char *current_version,
                                BrdUpdateCandidates *out)
{
    if (!json || !out || !current_version) return false;
    BrdUpdateVersion cur;
    if (!brd_update_version_parse(current_version, strlen(current_version),
                                  &cur))
        return false;
    out->count = 0;

    BrdJsonDom *dom = NULL;
    if (!brd_json_dom_parse(json, len, &dom)) return false;
    bool ok = true;
    BrdJsonNode root = brd_json_root(dom);
    if (brd_json_type(dom, root) != BRD_JSON_ARRAY) {
        ok = false;
    } else {
        uint32_t n = brd_json_array_len(dom, root);
        for (uint32_t i = 0; i < n; i++) {
            BrdJsonNode rel = brd_json_at(dom, root, i);
            if (brd_json_type(dom, rel) != BRD_JSON_OBJECT) continue;
            BrdJsonNode draft = brd_json_member(dom, rel, "draft");
            if (brd_json_type(dom, draft) == BRD_JSON_BOOL
                && brd_json_bool(dom, draft))
                continue;
            uint32_t tag_len = 0;
            const char *tag = NULL;
            if (!member_string(dom, rel, "tag_name", &tag, &tag_len)) continue;
            if (tag_len == 0 || tag_len >= BRD_UPDATE_TAG_MAX) continue;
            BrdUpdateVersion v;
            if (!parse_tag(tag, tag_len, &v)) continue;
            if (v.suffix) continue;   /* strict X.Y.Z releases only */
            if (brd_update_version_compare(v, cur) <= 0) continue;
            insert_candidate(out, tag, tag_len, v);
        }
    }
    brd_json_dom_free(dom);
    return ok;
}

static const char *find_sub(const char *h, size_t hl, const char *n, size_t nl)
{
    if (nl == 0 || hl < nl) return NULL;
    for (size_t i = 0; i + nl <= hl; i++) {
        if (h[i] == n[0] && memcmp(h + i, n, nl) == 0) return h + i;
    }
    return NULL;
}

typedef struct {
    char  *buf;
    size_t cap;
    size_t len;
} NotesOut;

static bool notes_put(NotesOut *o, const char *s, size_t n)
{
    if (n == 0) return true;
    if (o->len + n + 1 > o->cap) return false;
    memcpy(o->buf + o->len, s, n);
    o->len += n;
    return true;
}

static size_t append_bytes(char *dst, size_t n, size_t cap, const char *src,
                           size_t len)
{
    if (n + len > cap) return n;
    memcpy(dst + n, src, len);
    return n + len;
}

static size_t transform_line(const char *line, size_t len, char *tmp,
                             size_t cap)
{
    size_t i = 0;
    size_t n = 0;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
    if (i < len && line[i] == '#') {
        while (i < len && line[i] == '#') i++;
        while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
    }
    if (i + 1 < len && (line[i] == '*' || line[i] == '-') && line[i + 1] == ' ') {
        n = append_bytes(tmp, n, cap, "\xE2\x80\xA2 ", 4);
        i += 2;
        while (i < len && line[i] == ' ') i++;
    }
    while (i < len) {
        char c = line[i];
        if (c == '`') {
            i++;
            continue;
        }
        if ((c == '*' || c == '_') && i + 1 < len && line[i + 1] == c) {
            i += 2;
            continue;
        }
        if (c == '[') {
            size_t close = i + 1;
            while (close < len && line[close] != ']') close++;
            if (close + 1 < len && line[close] == ']' && line[close + 1] == '(') {
                size_t url = close + 2;
                while (url < len && line[url] != ')') url++;
                if (url < len && line[url] == ')') {
                    size_t text_len = close - (i + 1);
                    size_t url_len = url - (close + 2);
                    size_t need = text_len + 2 + url_len + 1;
                    if (n + need <= cap) {
                        n = append_bytes(tmp, n, cap, line + i + 1, text_len);
                        n = append_bytes(tmp, n, cap, " (", 2);
                        n = append_bytes(tmp, n, cap, line + close + 2, url_len);
                        n = append_bytes(tmp, n, cap, ")", 1);
                        i = url + 1;
                        continue;
                    }
                }
            }
        }
        if (n + 1 <= cap) tmp[n++] = c;
        i++;
    }
    while (n > 0 && (tmp[n - 1] == ' ' || tmp[n - 1] == '\t')) n--;
    return n;
}

bool brd_update_notes_sanitize(const char *body, size_t len, char *out,
                               size_t cap)
{
    if (!out || cap == 0) return false;
    out[0] = '\0';
    if (!body || len == 0) return false;
    const char *begin = find_sub(body, len, k_notes_begin,
                                 sizeof(k_notes_begin) - 1);
    if (!begin) return false;
    begin += sizeof(k_notes_begin) - 1;
    const char *end = find_sub(begin, len - (size_t)(begin - body),
                               k_notes_end, sizeof(k_notes_end) - 1);
    if (!end) return false;

    NotesOut o = { out, cap, 0 };
    bool pending_blank = false;
    bool any = false;
    const char *p = begin;
    char tmp[BRD_UPDATE_LINE_MAX];
    size_t tmp_cap = sizeof(tmp) - 1;
    while (p < end) {
        const char *nl = p;
        while (nl < end && *nl != '\n') nl++;
        size_t line_len = (size_t)(nl - p);
        if (line_len > 0 && p[line_len - 1] == '\r') line_len--;
        size_t n = transform_line(p, line_len, tmp, tmp_cap);
        if (n == 0) {
            if (any) pending_blank = true;
        } else {
            bool fits = true;
            if (o.len > 0 && pending_blank) fits = notes_put(&o, "\r\n", 2);
            if (fits && o.len > 0) fits = notes_put(&o, "\r\n", 2);
            if (fits) fits = notes_put(&o, tmp, n);
            if (!fits) break;
            any = true;
            pending_blank = false;
        }
        p = nl < end ? nl + 1 : end;
    }
    out[o.len] = '\0';
    return any;
}

bool brd_update_notes_for_tag(const char *json, size_t len, const char *tag,
                              char *out, size_t cap)
{
    if (!json || !tag || !out || cap == 0) {
        if (out && cap) out[0] = '\0';
        return false;
    }
    out[0] = '\0';
    size_t tag_len = strlen(tag);
    BrdJsonDom *dom = NULL;
    if (!brd_json_dom_parse(json, len, &dom)) return false;
    bool found = false;
    BrdJsonNode root = brd_json_root(dom);
    if (brd_json_type(dom, root) == BRD_JSON_ARRAY) {
        uint32_t n = brd_json_array_len(dom, root);
        for (uint32_t i = 0; i < n && !found; i++) {
            BrdJsonNode rel = brd_json_at(dom, root, i);
            if (brd_json_type(dom, rel) != BRD_JSON_OBJECT) continue;
            uint32_t tlen = 0;
            const char *ttext = NULL;
            if (!member_string(dom, rel, "tag_name", &ttext, &tlen)) continue;
            if ((size_t)tlen != tag_len || memcmp(ttext, tag, tag_len) != 0)
                continue;
            uint32_t blen = 0;
            const char *body = NULL;
            if (!member_string(dom, rel, "body", &body, &blen)) continue;
            found = brd_update_notes_sanitize(body, blen, out, cap);
        }
    }
    brd_json_dom_free(dom);
    return found;
}

static bool release_asset_named(const BrdJsonDom *dom, BrdJsonNode rel,
                                const char *name)
{
    BrdJsonNode assets = brd_json_member(dom, rel, "assets");
    if (brd_json_type(dom, assets) != BRD_JSON_ARRAY) return false;
    uint32_t n = brd_json_array_len(dom, assets);
    size_t want = strlen(name);
    for (uint32_t i = 0; i < n; i++) {
        BrdJsonNode a = brd_json_at(dom, assets, i);
        if (brd_json_type(dom, a) != BRD_JSON_OBJECT) continue;
        uint32_t len = 0;
        const char *s = NULL;
        if (!member_string(dom, a, "name", &s, &len)) continue;
        if ((size_t)len == want && memcmp(s, name, want) == 0) return true;
    }
    return false;
}

bool brd_update_release_signed(const char *json, size_t len, const char *tag)
{
    if (!json || !tag) return false;
    size_t tag_len = strlen(tag);
    BrdJsonDom *dom = NULL;
    if (!brd_json_dom_parse(json, len, &dom)) return false;
    bool ok = false;
    BrdJsonNode root = brd_json_root(dom);
    if (brd_json_type(dom, root) == BRD_JSON_ARRAY) {
        uint32_t n = brd_json_array_len(dom, root);
        for (uint32_t i = 0; i < n && !ok; i++) {
            BrdJsonNode rel = brd_json_at(dom, root, i);
            if (brd_json_type(dom, rel) != BRD_JSON_OBJECT) continue;
            uint32_t tlen = 0;
            const char *ttext = NULL;
            if (!member_string(dom, rel, "tag_name", &ttext, &tlen)) continue;
            if ((size_t)tlen != tag_len || memcmp(ttext, tag, tag_len) != 0)
                continue;
            ok = release_asset_named(dom, rel, "bred4-win64.manifest")
                && release_asset_named(dom, rel, "bred4-win64.manifest.sig");
        }
    }
    brd_json_dom_free(dom);
    return ok;
}

static bool url_is_https(const char *s, uint32_t len)
{
    if (len < 9 || memcmp(s, "https://", 8) != 0) return false;
    for (uint32_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c <= 0x20u || c == 0x7Fu) return false;
    }
    return true;
}

bool brd_update_asset_url(const char *json, size_t len, const char *tag,
                          const char *asset_name, char *out, size_t cap)
{
    if (!json || !tag || !asset_name || !out || cap == 0) return false;
    out[0] = '\0';
    size_t tag_len = strlen(tag);
    size_t name_len = strlen(asset_name);
    BrdJsonDom *dom = NULL;
    if (!brd_json_dom_parse(json, len, &dom)) return false;

    bool ok = false;
    BrdJsonNode root = brd_json_root(dom);
    if (brd_json_type(dom, root) == BRD_JSON_ARRAY) {
        uint32_t n = brd_json_array_len(dom, root);
        for (uint32_t i = 0; i < n && !ok; i++) {
            BrdJsonNode rel = brd_json_at(dom, root, i);
            if (brd_json_type(dom, rel) != BRD_JSON_OBJECT) continue;
            uint32_t tlen = 0;
            const char *ttext = NULL;
            if (!member_string(dom, rel, "tag_name", &ttext, &tlen)) continue;
            if ((size_t)tlen != tag_len || memcmp(ttext, tag, tag_len) != 0)
                continue;
            BrdJsonNode assets = brd_json_member(dom, rel, "assets");
            if (brd_json_type(dom, assets) != BRD_JSON_ARRAY) break;
            uint32_t an = brd_json_array_len(dom, assets);
            for (uint32_t k = 0; k < an && !ok; k++) {
                BrdJsonNode a = brd_json_at(dom, assets, k);
                if (brd_json_type(dom, a) != BRD_JSON_OBJECT) continue;
                uint32_t nlen = 0;
                const char *ntext = NULL;
                if (!member_string(dom, a, "name", &ntext, &nlen)) continue;
                if ((size_t)nlen != name_len
                    || memcmp(ntext, asset_name, name_len) != 0)
                    continue;
                uint32_t ulen = 0;
                const char *url = NULL;
                if (!member_string(dom, a, "browser_download_url", &url,
                                   &ulen))
                    break;
                if (!url_is_https(url, ulen)) break;
                if ((size_t)ulen + 1 > cap) break;
                memcpy(out, url, ulen);
                out[ulen] = '\0';
                ok = true;
            }
        }
    }
    brd_json_dom_free(dom);
    return ok;
}

static bool hex_to_bytes(const char *s, uint32_t len, uint8_t *out,
                         uint32_t out_len)
{
    if (len != out_len * 2u) return false;
    for (uint32_t i = 0; i < out_len; i++) {
        unsigned v = 0;
        for (uint32_t k = 0; k < 2; k++) {
            char c = s[i * 2u + k];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
            else return false;
        }
        out[i] = (uint8_t)v;
    }
    return true;
}

static BrdUpdateManifestStatus manifest_from_root(const BrdJsonDom *dom,
                                                  BrdJsonNode root,
                                                  BrdUpdateManifest *m)
{
    if (brd_json_type(dom, root) != BRD_JSON_OBJECT)
        return BRD_UPDATE_MANIFEST_MALFORMED;

    if (brd_json_member(dom, root, "schema") < 0)
        return BRD_UPDATE_MANIFEST_BAD_FIELD;
    uint64_t schema = 0;
    if (!member_u64(dom, root, "schema", &schema))
        return BRD_UPDATE_MANIFEST_BAD_FIELD;
    if (schema != 1) return BRD_UPDATE_MANIFEST_UNSUPPORTED;

    if (brd_json_member(dom, root, "product") < 0)
        return BRD_UPDATE_MANIFEST_BAD_FIELD;
    if (!member_equals(dom, root, "product", "bred4"))
        return BRD_UPDATE_MANIFEST_UNSUPPORTED;

    if (brd_json_member(dom, root, "arch") < 0)
        return BRD_UPDATE_MANIFEST_BAD_FIELD;
    if (!member_equals(dom, root, "arch", "x64"))
        return BRD_UPDATE_MANIFEST_UNSUPPORTED;

    uint32_t vlen = 0;
    const char *vtext = NULL;
    if (!member_string(dom, root, "version", &vtext, &vlen))
        return BRD_UPDATE_MANIFEST_BAD_FIELD;
    if (vlen == 0 || vlen >= 32u) return BRD_UPDATE_MANIFEST_BAD_FIELD;
    BrdUpdateVersion version;
    if (!brd_update_version_parse(vtext, vlen, &version))
        return BRD_UPDATE_MANIFEST_BAD_FIELD;

    static const char k_prefix[] = "bred4-";
    static const char k_suffix[] = "-windows-x64.exe";
    const size_t prefix_len = sizeof(k_prefix) - 1u;
    const size_t suffix_len = sizeof(k_suffix) - 1u;
    char expected[BRD_UPDATE_ASSET_MAX];
    if (prefix_len + vlen + suffix_len >= sizeof(expected))
        return BRD_UPDATE_MANIFEST_BAD_FIELD;
    memcpy(expected, k_prefix, prefix_len);
    memcpy(expected + prefix_len, vtext, vlen);
    memcpy(expected + prefix_len + vlen, k_suffix, suffix_len);
    size_t need = prefix_len + vlen + suffix_len;

    uint32_t alen = 0;
    const char *atext = NULL;
    if (!member_string(dom, root, "asset", &atext, &alen))
        return BRD_UPDATE_MANIFEST_BAD_FIELD;
    if ((size_t)alen != need || memcmp(atext, expected, need) != 0)
        return BRD_UPDATE_MANIFEST_BAD_FIELD;

    uint64_t size = 0;
    if (!member_u64(dom, root, "size", &size))
        return BRD_UPDATE_MANIFEST_BAD_FIELD;
    if (size == 0 || size > BRD_UPDATE_MANIFEST_MAX_BYTES)
        return BRD_UPDATE_MANIFEST_BAD_FIELD;

    uint32_t hlen = 0;
    const char *htext = NULL;
    if (!member_string(dom, root, "sha256", &htext, &hlen))
        return BRD_UPDATE_MANIFEST_BAD_FIELD;
    uint8_t digest[32];
    if (!hex_to_bytes(htext, hlen, digest, sizeof(digest)))
        return BRD_UPDATE_MANIFEST_BAD_FIELD;

    m->schema = 1;
    m->version = version;
    memcpy(m->asset, atext, (size_t)alen);
    m->asset[alen] = '\0';
    m->size = size;
    memcpy(m->sha256, digest, sizeof(digest));
    return BRD_UPDATE_MANIFEST_OK;
}

BrdUpdateManifestStatus brd_update_manifest_parse(const char *json, size_t len,
                                                  BrdUpdateManifest *out)
{
    if (!json || !out) return BRD_UPDATE_MANIFEST_MALFORMED;
    BrdJsonDom *dom = NULL;
    if (!brd_json_dom_parse(json, len, &dom))
        return BRD_UPDATE_MANIFEST_MALFORMED;
    BrdUpdateManifest m;
    memset(&m, 0, sizeof(m));
    BrdUpdateManifestStatus rc = manifest_from_root(dom, brd_json_root(dom), &m);
    brd_json_dom_free(dom);
    if (rc == BRD_UPDATE_MANIFEST_OK) *out = m;
    return rc;
}

bool brd_update_manifest_installable(const BrdUpdateManifest *m)
{
    return m && !m->version.suffix;
}
