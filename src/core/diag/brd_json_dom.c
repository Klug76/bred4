#include "brd_json_dom.h"
#include <stdlib.h>
#include <string.h>

/*
 * brd_json_dom.c — recursive-descent JSON parser into a flat node array.
 */

#define DOM_DEPTH_MAX 256

typedef struct {
    uint8_t  type;
    uint8_t  bval;
    uint16_t pad;
    uint32_t str_off;    /* pool offset of the decoded text */
    uint32_t str_len;
    int32_t  name_off;   /* pool offset of the member name, -1 if none */
    int32_t  first;      /* first child (array item / member value) */
    int32_t  next;       /* next sibling */
} DomNode;

struct BrdJsonDom {
    DomNode *nodes;
    uint32_t count, cap;
    char    *pool;
    uint32_t pool_len, pool_cap;
};

typedef struct {
    BrdJsonDom *dom;
    const char *p;
    size_t      len, pos;
    int         depth;
    bool        ok;
} DomParse;

static bool dom_reserve(BrdJsonDom *d, uint32_t need)
{
    if (need <= d->cap) return true;
    uint32_t cap = d->cap ? d->cap * 2u : 256u;
    while (cap < need) cap *= 2u;
    DomNode *n = (DomNode *)realloc(d->nodes, (size_t)cap * sizeof(*n));
    if (!n) return false;
    d->nodes = n;
    d->cap = cap;
    return true;
}

static int32_t dom_push(BrdJsonDom *d, uint8_t type)
{
    if (!dom_reserve(d, d->count + 1)) return BRD_JSON_NONE;
    DomNode *n = &d->nodes[d->count];
    memset(n, 0, sizeof(*n));
    n->type = type;
    n->name_off = -1;
    n->first = BRD_JSON_NONE;
    n->next = BRD_JSON_NONE;
    return (int32_t)d->count++;
}

static bool pool_put(BrdJsonDom *d, const char *bytes, uint32_t len,
                     uint32_t *out_off)
{
    if (d->pool_len + len > d->pool_cap) {
        uint32_t cap = d->pool_cap ? d->pool_cap * 2u : 1024u;
        while (cap < d->pool_len + len) cap *= 2u;
        char *n = (char *)realloc(d->pool, cap);
        if (!n) return false;
        d->pool = n;
        d->pool_cap = cap;
    }
    if (len) memcpy(d->pool + d->pool_len, bytes, len);
    *out_off = d->pool_len;
    d->pool_len += len;
    return true;
}

static bool pool_putc(BrdJsonDom *d, uint8_t c, uint32_t *out_off)
{
    return pool_put(d, (const char *)&c, 1, out_off);
}

/* Decodes a JSON string body (no quotes) starting at `pos`; appends the
 * decoded bytes plus a NUL terminator to the pool; `end` receives the
 * offset after the closing quote. */
static bool parse_string_body(DomParse *s, uint32_t *str_off,
                              uint32_t *str_len, size_t *end)
{
    BrdJsonDom *d = s->dom;
    uint32_t off = 0;
    uint32_t start = d->pool_len;
    for (;;) {
        if (s->pos >= s->len) return false;
        uint8_t c = (uint8_t)s->p[s->pos];
        if (c == '"') {
            s->pos++;
            break;
        }
        if (c == '\\') {
            s->pos++;
            if (s->pos >= s->len) return false;
            uint8_t e = (uint8_t)s->p[s->pos++];
            switch (e) {
            case '"': case '\\': case '/':
                if (!pool_putc(d, e, &off)) return false;
                break;
            case 'b': if (!pool_putc(d, '\b', &off)) return false; break;
            case 'f': if (!pool_putc(d, '\f', &off)) return false; break;
            case 'n': if (!pool_putc(d, '\n', &off)) return false; break;
            case 'r': if (!pool_putc(d, '\r', &off)) return false; break;
            case 't': if (!pool_putc(d, '\t', &off)) return false; break;
            case 'u': {
                if (s->pos + 4 > s->len) return false;
                unsigned v = 0;
                for (int k = 0; k < 4; k++) {
                    uint8_t h = (uint8_t)s->p[s->pos++];
                    v <<= 4;
                    if (h >= '0' && h <= '9') v |= (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') v |= (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') v |= (unsigned)(h - 'A' + 10);
                    else return false;
                }
                if (v >= 0xD800u && v <= 0xDBFFu) {
                    /* High surrogate: combine with a following \uDC00-\uDFFF. */
                    size_t save = s->pos;
                    bool paired = false;
                    if (s->pos + 6 <= s->len && s->p[s->pos] == '\\'
                        && s->p[s->pos + 1] == 'u') {
                        s->pos += 2;
                        unsigned lo = 0;
                        bool ok = true;
                        for (int k = 0; k < 4; k++) {
                            uint8_t h = (uint8_t)s->p[s->pos++];
                            lo <<= 4;
                            if (h >= '0' && h <= '9') lo |= (unsigned)(h - '0');
                            else if (h >= 'a' && h <= 'f') lo |= (unsigned)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') lo |= (unsigned)(h - 'A' + 10);
                            else { ok = false; break; }
                        }
                        if (ok && lo >= 0xDC00u && lo <= 0xDFFFu) {
                            unsigned cp = 0x10000u + ((v - 0xD800u) << 10)
                                + (lo - 0xDC00u);
                            uint8_t b[4] = {
                                (uint8_t)(0xF0u | (cp >> 18)),
                                (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu)),
                                (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu)),
                                (uint8_t)(0x80u | (cp & 0x3Fu))
                            };
                            if (!pool_put(d, (const char *)b, 4, &off))
                                return false;
                            paired = true;
                        } else {
                            s->pos = save;
                        }
                    }
                    if (paired) break;
                    v = 0xFFFDu;   /* lone surrogate: U+FFFD */
                } else if (v >= 0xDC00u && v <= 0xDFFFu) {
                    v = 0xFFFDu;
                }
                if (v < 0x80) {
                    if (!pool_putc(d, (uint8_t)v, &off)) return false;
                } else if (v < 0x800) {
                    uint8_t b[2] = { (uint8_t)(0xC0 | (v >> 6)),
                                     (uint8_t)(0x80 | (v & 0x3F)) };
                    if (!pool_put(d, (const char *)b, 2, &off)) return false;
                } else {
                    uint8_t b[3] = { (uint8_t)(0xE0 | (v >> 12)),
                                     (uint8_t)(0x80 | ((v >> 6) & 0x3F)),
                                     (uint8_t)(0x80 | (v & 0x3F)) };
                    if (!pool_put(d, (const char *)b, 3, &off)) return false;
                }
                break;
            }
            default:
                return false;
            }
            continue;
        }
        if (c < 0x20) return false;
        if (!pool_putc(d, c, &off)) return false;
        s->pos++;
    }
    if (!pool_putc(d, 0, &off)) return false;   /* NUL terminator */
    *str_off = start;
    *str_len = d->pool_len - start - 1;
    *end = s->pos;
    return true;
}

static void skip_ws(DomParse *s)
{
    while (s->pos < s->len) {
        uint8_t c = (uint8_t)s->p[s->pos];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') break;
        s->pos++;
    }
}

static int32_t parse_value(DomParse *s);

static bool parse_children(DomParse *s, int32_t node, uint8_t close)
{
    BrdJsonDom *d = s->dom;
    int32_t prev = BRD_JSON_NONE;
    skip_ws(s);
    if (s->pos < s->len && (uint8_t)s->p[s->pos] == close) {
        s->pos++;
        return true;
    }
    for (;;) {
        skip_ws(s);
        uint32_t name_off = 0;
        if (close == '}') {
            if (s->pos >= s->len || (uint8_t)s->p[s->pos] != '"') return false;
            s->pos++;
            uint32_t nlen = 0;
            if (!parse_string_body(s, &name_off, &nlen, &s->pos)) return false;
            skip_ws(s);
            if (s->pos >= s->len || (uint8_t)s->p[s->pos] != ':') return false;
            s->pos++;
            skip_ws(s);
        }
        int32_t child = parse_value(s);
        if (child < 0) return false;
        d->nodes[child].name_off = close == '}' ? (int32_t)name_off : -1;
        if (prev >= 0)
            d->nodes[prev].next = child;
        else
            d->nodes[node].first = child;
        prev = child;
        skip_ws(s);
        if (s->pos >= s->len) return false;
        uint8_t c = (uint8_t)s->p[s->pos++];
        if (c == close) return true;
        if (c != ',') return false;
    }
}

static int32_t parse_value(DomParse *s)
{
    if (s->depth >= DOM_DEPTH_MAX) {
        s->ok = false;
        return BRD_JSON_NONE;
    }
    s->depth++;
    skip_ws(s);
    if (s->pos >= s->len) {
        s->ok = false;
        s->depth--;
        return BRD_JSON_NONE;
    }
    BrdJsonDom *d = s->dom;
    uint8_t c = (uint8_t)s->p[s->pos];
    int32_t node;
    if (c == '{' || c == '[') {
        s->pos++;
        node = dom_push(d, c == '{' ? BRD_JSON_OBJECT : BRD_JSON_ARRAY);
        if (node < 0 || !parse_children(s, node, c == '{' ? '}' : ']'))
            s->ok = false;
    } else if (c == '"') {
        s->pos++;
        uint32_t off = 0, slen = 0;
        node = dom_push(d, BRD_JSON_STRING);
        if (node < 0 || !parse_string_body(s, &off, &slen, &s->pos)) {
            s->ok = false;
        } else {
            d->nodes[node].str_off = off;
            d->nodes[node].str_len = slen;
        }
    } else if (c == 't' || c == 'f' || c == 'n') {
        static const char *lits[] = { "true", "false", "null" };
        int which = c == 't' ? 0 : c == 'f' ? 1 : 2;
        size_t l = strlen(lits[which]);
        if (s->pos + l > s->len
            || memcmp(s->p + s->pos, lits[which], l) != 0) {
            s->ok = false;
            node = BRD_JSON_NONE;
        } else {
            s->pos += l;
            node = dom_push(d, which == 2 ? BRD_JSON_NULL : BRD_JSON_BOOL);
            if (node >= 0) d->nodes[node].bval = which == 0;
        }
    } else {
        size_t start = s->pos;
        if (c == '-') s->pos++;
        while (s->pos < s->len) {
            uint8_t h = (uint8_t)s->p[s->pos];
            if ((h >= '0' && h <= '9') || h == '.' || h == 'e' || h == 'E'
                || h == '+' || h == '-')
                s->pos++;
            else
                break;
        }
        if (s->pos == start) {
            s->ok = false;
            node = BRD_JSON_NONE;
        } else {
            node = dom_push(d, BRD_JSON_NUMBER);
            if (node >= 0) {
                uint32_t off = 0;
                if (!pool_put(d, s->p + start,
                              (uint32_t)(s->pos - start), &off))
                    s->ok = false;
                else {
                    d->nodes[node].str_off = off;
                    d->nodes[node].str_len = (uint32_t)(s->pos - start);
                }
            }
        }
    }
    s->depth--;
    return node;
}

bool brd_json_dom_parse(const char *text, size_t len, BrdJsonDom **out)
{
    if (!text || !out) return false;
    BrdJsonDom *d = (BrdJsonDom *)calloc(1, sizeof(*d));
    if (!d) return false;
    DomParse s = { d, text, len, 0, 1, true };
    int32_t root = parse_value(&s);
    skip_ws(&s);
    if (!s.ok || root < 0 || s.pos != s.len) {
        brd_json_dom_free(d);
        return false;
    }
    *out = d;
    return true;
}

void brd_json_dom_free(BrdJsonDom *dom)
{
    if (!dom) return;
    free(dom->nodes);
    free(dom->pool);
    free(dom);
}

BrdJsonNode brd_json_root(const BrdJsonDom *dom)
{
    return (dom && dom->count > 0) ? 0 : BRD_JSON_NONE;
}

BrdJsonType brd_json_type(const BrdJsonDom *dom, BrdJsonNode n)
{
    if (!dom || n < 0 || (uint32_t)n >= dom->count) return BRD_JSON_NULL;
    return (BrdJsonType)dom->nodes[n].type;
}

int brd_json_members(const BrdJsonDom *dom, BrdJsonNode obj)
{
    if (!dom || obj < 0) return 0;
    int n = 0;
    for (int32_t c = dom->nodes[obj].first; c >= 0; c = dom->nodes[c].next)
        n++;
    return n;
}

const char *brd_json_member_name(const BrdJsonDom *dom, BrdJsonNode obj,
                                 int index)
{
    if (!dom || obj < 0 || index < 0) return NULL;
    int32_t c = dom->nodes[obj].first;
    for (int i = 0; c >= 0 && i < index; i++) c = dom->nodes[c].next;
    if (c < 0 || dom->nodes[c].name_off < 0) return NULL;
    return dom->pool + dom->nodes[c].name_off;
}

BrdJsonNode brd_json_member_value(const BrdJsonDom *dom, BrdJsonNode obj,
                                  int index)
{
    if (!dom || obj < 0 || index < 0) return BRD_JSON_NONE;
    int32_t c = dom->nodes[obj].first;
    for (int i = 0; c >= 0 && i < index; i++) c = dom->nodes[c].next;
    return c;
}

BrdJsonNode brd_json_member(const BrdJsonDom *dom, BrdJsonNode obj,
                            const char *name)
{
    if (!dom || obj < 0 || !name) return BRD_JSON_NONE;
    return brd_json_member_n(dom, obj, name, (uint32_t)strlen(name));
}

BrdJsonNode brd_json_member_n(const BrdJsonDom *dom, BrdJsonNode obj,
                              const char *name, uint32_t name_len)
{
    if (!dom || obj < 0 || !name) return BRD_JSON_NONE;
    for (int32_t c = dom->nodes[obj].first; c >= 0; c = dom->nodes[c].next) {
        if (dom->nodes[c].name_off < 0) continue;
        const char *m = dom->pool + dom->nodes[c].name_off;
        if (strlen(m) == name_len && memcmp(m, name, name_len) == 0) return c;
    }
    return BRD_JSON_NONE;
}

uint32_t brd_json_array_len(const BrdJsonDom *dom, BrdJsonNode arr)
{
    if (!dom || arr < 0) return 0;
    uint32_t n = 0;
    for (int32_t c = dom->nodes[arr].first; c >= 0; c = dom->nodes[c].next)
        n++;
    return n;
}

BrdJsonNode brd_json_at(const BrdJsonDom *dom, BrdJsonNode arr, uint32_t i)
{
    if (!dom || arr < 0) return BRD_JSON_NONE;
    int32_t c = dom->nodes[arr].first;
    while (c >= 0 && i > 0) {
        c = dom->nodes[c].next;
        i--;
    }
    return c;
}

bool brd_json_bool(const BrdJsonDom *dom, BrdJsonNode n)
{
    if (!dom || n < 0 || dom->nodes[n].type != BRD_JSON_BOOL) return false;
    return dom->nodes[n].bval != 0;
}

const char *brd_json_str(const BrdJsonDom *dom, BrdJsonNode n, uint32_t *len)
{
    if (!dom || n < 0 || dom->nodes[n].type != BRD_JSON_STRING) return NULL;
    if (len) *len = dom->nodes[n].str_len;
    return dom->pool + dom->nodes[n].str_off;
}

const char *brd_json_scalar(const BrdJsonDom *dom, BrdJsonNode n, uint32_t *len)
{
    if (!dom || n < 0) return NULL;
    uint8_t type = dom->nodes[n].type;
    if (type != BRD_JSON_STRING && type != BRD_JSON_NUMBER) return NULL;
    if (len) *len = dom->nodes[n].str_len;
    return dom->pool + dom->nodes[n].str_off;
}

double brd_json_num_text(const char *raw, uint32_t len)
{
    char buf[64];
    uint32_t l = len;
    if (l >= sizeof(buf)) l = sizeof(buf) - 1;
    memcpy(buf, raw, l);
    buf[l] = 0;
    return strtod(buf, NULL);
}

double brd_json_num(const BrdJsonDom *dom, BrdJsonNode n)
{
    if (!dom || n < 0 || dom->nodes[n].type != BRD_JSON_NUMBER) return 0.0;
    return brd_json_num_text(dom->pool + dom->nodes[n].str_off,
                             dom->nodes[n].str_len);
}
