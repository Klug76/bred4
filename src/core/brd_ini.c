#include "brd_ini.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static void w_put(BrdIniWriter *w, const char *s, size_t n)
{
    if (!w || !w->ok) return;
    if (w->len + n + 1 > w->cap) {
        size_t cap = w->cap ? w->cap : 256;
        while (cap < w->len + n + 1) cap *= 2;
        char *p = (char *)realloc(w->p, cap);
        if (!p) { w->ok = false; return; }
        w->p = p;
        w->cap = cap;
    }
    memcpy(w->p + w->len, s, n);
    w->len += n;
    w->p[w->len] = 0;
}

void brd_ini_w_init(BrdIniWriter *w)
{
    if (!w) return;
    memset(w, 0, sizeof *w);
    w->ok = true;
}

void brd_ini_w_free(BrdIniWriter *w)
{
    if (!w) return;
    free(w->p);
    memset(w, 0, sizeof *w);
}

void brd_ini_w_raw(BrdIniWriter *w, const char *s, size_t n)
{
    if (!s || !n) return;
    w_put(w, s, n);
}

void brd_ini_w_escaped(BrdIniWriter *w, const uint8_t *s, size_t n)
{
    static const char hex[] = "0123456789ABCDEF";
    if (!s) return;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = s[i];
        if (c == '%' || c < 0x20 || c == 0x7f) {
            char e[3] = { '%', hex[c >> 4], hex[c & 15] };
            w_put(w, e, 3);
        } else {
            w_put(w, (const char *)&s[i], 1);
        }
    }
}

void brd_ini_w_header(BrdIniWriter *w, uint32_t version)
{
    char num[32];
    int k = snprintf(num, sizeof num, "version=%u\n", (unsigned)version);
    if (k <= 0 || (size_t)k >= sizeof num) { if (w) w->ok = false; return; }
    w_put(w, num, (size_t)k);
}

void brd_ini_w_section(BrdIniWriter *w, const char *name)
{
    if (!name) { if (w) w->ok = false; return; }
    w_put(w, "[", 1);
    w_put(w, name, strlen(name));
    w_put(w, "]\n", 2);
}

static void w_key_prefix(BrdIniWriter *w, const char *key)
{
    if (!key) { if (w) w->ok = false; return; }
    w_put(w, key, strlen(key));
    w_put(w, "=", 1);
}

void brd_ini_w_key_i32(BrdIniWriter *w, const char *key, int32_t v)
{
    char num[24];
    int k = snprintf(num, sizeof num, "%d\n", (int)v);
    if (k <= 0 || (size_t)k >= sizeof num) { if (w) w->ok = false; return; }
    w_key_prefix(w, key);
    w_put(w, num, (size_t)k);
}

void brd_ini_w_key_u32(BrdIniWriter *w, const char *key, uint32_t v)
{
    char num[24];
    int k = snprintf(num, sizeof num, "%u\n", (unsigned)v);
    if (k <= 0 || (size_t)k >= sizeof num) { if (w) w->ok = false; return; }
    w_key_prefix(w, key);
    w_put(w, num, (size_t)k);
}

void brd_ini_w_key_u64_hex(BrdIniWriter *w, const char *key, uint64_t v)
{
    char num[32];
    int k = snprintf(num, sizeof num, "%016llx\n",
                     (unsigned long long)v);
    if (k <= 0 || (size_t)k >= sizeof num) { if (w) w->ok = false; return; }
    w_key_prefix(w, key);
    w_put(w, num, (size_t)k);
}

void brd_ini_w_key_escaped(BrdIniWriter *w, const char *key,
                           const uint8_t *text, size_t len)
{
    w_key_prefix(w, key);
    brd_ini_w_escaped(w, text, len);
    w_put(w, "\n", 1);
}

char *brd_ini_w_finish(BrdIniWriter *w, size_t *out_len)
{
    if (!w) return NULL;
    if (!w->ok) {
        brd_ini_w_free(w);
        return NULL;
    }
    if (!w->p) {
        w->p = (char *)malloc(1);
        if (!w->p) return NULL;
        w->p[0] = 0;
    }
    if (out_len) *out_len = w->len;
    char *p = w->p;
    w->p = NULL;
    w->len = 0;
    w->cap = 0;
    w->ok = true;
    return p;
}

static bool next_raw_line(BrdIniReader *r, const char **out, size_t *out_len)
{
    if (!r || r->pos >= r->len) return false;
    size_t start = r->pos;
    size_t end = start;
    while (end < r->len && r->text[end] != '\n') end++;
    size_t len = end - start;
    if (len && r->text[start + len - 1] == '\r') len--;
    r->pos = end < r->len ? end + 1 : r->len;
    *out = r->text + start;
    *out_len = len;
    return true;
}

bool brd_ini_r_init(BrdIniReader *r, const char *text, size_t len,
                    uint32_t version)
{
    if (!r || !text || !len) return false;
    memset(r, 0, sizeof *r);
    r->text = text;
    r->len = len;

    char want[32];
    int k = snprintf(want, sizeof want, "version=%u",
                     (unsigned)version);
    if (k <= 0 || (size_t)k >= sizeof want) return false;

    const char *line;
    size_t line_len;
    while (next_raw_line(r, &line, &line_len)) {
        if (line_len == 0 || line[0] == ';' || line[0] == '#') continue;
        if (line_len != (size_t)k || memcmp(line, want, (size_t)k) != 0)
            return false;
        r->section[0] = 0;
        return true;
    }
    return false;
}

bool brd_ini_r_next(BrdIniReader *r, BrdIniLine *line)
{
    if (!r || !line) return false;
    for (;;) {
        const char *s;
        size_t n;
        if (!next_raw_line(r, &s, &n)) return false;
        if (n == 0 || s[0] == ';' || s[0] == '#') continue;

        if (s[0] == '[') {
            if (n >= 2 && s[n - 1] == ']') {
                size_t name_len = n - 2;
                if (name_len >= sizeof r->section)
                    name_len = sizeof r->section - 1;
                memcpy(r->section, s + 1, name_len);
                r->section[name_len] = 0;
            } else {
                r->section[0] = 0;
            }
            continue;
        }

        size_t eq = 0;
        while (eq < n && s[eq] != '=') eq++;
        line->raw = s;
        line->raw_len = n;
        line->key = line->value = NULL;
        line->key_len = line->value_len = 0;
        if (eq < n) {
            line->key = s;
            line->key_len = eq;
            line->value = s + eq + 1;
            line->value_len = n - eq - 1;
        } else {
            line->value = s;
            line->value_len = n;
        }
        return true;
    }
}

bool brd_ini_parse_i32(const char *s, size_t n, int32_t *out)
{
    char tmp[24];
    if (!s || !out || n == 0 || n >= sizeof tmp) return false;
    memcpy(tmp, s, n);
    tmp[n] = 0;
    char *end = NULL;
    errno = 0;
    long v = strtol(tmp, &end, 10);
    if (end != tmp + n || errno == ERANGE
        || v < INT32_MIN || v > INT32_MAX)
        return false;
    *out = (int32_t)v;
    return true;
}

bool brd_ini_parse_u32(const char *s, size_t n, uint32_t *out)
{
    char tmp[24];
    if (!s || !out || n == 0 || n >= sizeof tmp) return false;
    memcpy(tmp, s, n);
    tmp[n] = 0;
    char *end = NULL;
    errno = 0;
    unsigned long v = strtoul(tmp, &end, 10);
    if (tmp[0] == '-' || end != tmp + n || errno == ERANGE
        || v > UINT32_MAX)
        return false;
    *out = (uint32_t)v;
    return true;
}

bool brd_ini_parse_u64_hex(const char *s, size_t n, uint64_t *out)
{
    char tmp[32];
    if (!s || !out || n == 0 || n >= sizeof tmp) return false;
    memcpy(tmp, s, n);
    tmp[n] = 0;
    char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(tmp, &end, 16);
    if (tmp[0] == '-' || end != tmp + n || errno == ERANGE) return false;
    *out = (uint64_t)v;
    return true;
}

static int hex_digit(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

char *brd_ini_unescape(const char *s, size_t n)
{
    if (!s) return NULL;
    char *out = (char *)malloc(n + 1);
    if (!out) return NULL;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c != '%') {
            out[o++] = (char)c;
            continue;
        }
        if (i + 2 >= n) { free(out); return NULL; }
        int hi = hex_digit((unsigned char)s[i + 1]);
        int lo = hex_digit((unsigned char)s[i + 2]);
        if (hi < 0 || lo < 0) { free(out); return NULL; }
        unsigned v = (unsigned)(hi * 16 + lo);
        if (v == 0) { free(out); return NULL; }
        out[o++] = (char)(unsigned char)v;
        i += 2;
    }
    out[o] = 0;
    return out;
}
