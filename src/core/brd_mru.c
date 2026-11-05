#include "brd_mru.h"
#include "brd_file.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static const char k_header[] = "version=5\n[recent]\n";

static int is_fold(int c)
{
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static bool path_eq(const char *a, const char *b)
{
    while (*a && *b) {
        if (is_fold((unsigned char)*a) != is_fold((unsigned char)*b))
            return false;
        a++;
        b++;
    }
    return *a == *b;
}

static char *dup_str(const char *s)
{
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static BrdMruEntry *find_mut(BrdMru *m, const char *path)
{
    for (size_t i = 0; i < m->count; i++)
        if (path_eq(m->items[i].path, path)) return &m->items[i];
    return NULL;
}

static void view_copy(BrdMruEntry *dst, const BrdMruEntry *view)
{
    if (!view) return;
    dst->encoding       = view->encoding;
    dst->caret_row      = view->caret_row;
    dst->caret_col      = view->caret_col;
    dst->src_off        = view->src_off;
    dst->src_line_off   = view->src_line_off;
    dst->src_at_eol     = view->src_at_eol;
    dst->src_affinity   = view->src_affinity;
    dst->h_scroll       = view->h_scroll;
    dst->v_scroll       = view->v_scroll;
}

static uint64_t stamp(const BrdMru *m, uint64_t requested)
{
    uint64_t top = m->count ? m->items[0].used_ft : 0;
    return requested > top ? requested : top + 1;
}

static void lift_to_front(BrdMru *m, size_t idx)
{
    if (idx == 0) return;
    BrdMruEntry e = m->items[idx];
    memmove(m->items + 1, m->items, idx * sizeof *m->items);
    m->items[0] = e;
}

static bool insert_front(BrdMru *m, const BrdMruEntry *e)
{
    BrdMruEntry *p = (BrdMruEntry *)realloc(
        m->items, (m->count + 1) * sizeof *p);
    if (!p) return false;
    m->items = p;
    memmove(m->items + 1, m->items, m->count * sizeof *m->items);
    m->items[0] = *e;
    m->count++;
    return true;
}

void brd_hist_push(BrdHistEntry *list, int *count,
                   const uint8_t *text, uint32_t len)
{
    if (!list || !count || !text || len == 0) return;
    if (len > BRD_HIST_TEXT_MAX) return;

    int at = -1;
    for (int i = 0; i < *count; i++)
        if (list[i].len == len && memcmp(list[i].text, text, len) == 0) {
            at = i;
            break;
        }
    int last;
    if (at >= 0)
        last = at;
    else if (*count < BRD_HIST_CAP)
        last = (*count)++;
    else
        last = BRD_HIST_CAP - 1;
    for (int i = last; i > 0; i--) list[i] = list[i - 1];
    list[0].len = (uint16_t)len;
    memcpy(list[0].text, text, len);
}

static void settings_defaults(BrdSettings *s)
{
    s->reload_on_activate = BRD_RELOAD_AUTO;
    s->show_line_numbers = true;
}

void brd_mru_init(BrdMru *m)
{
    m->items = NULL;
    m->count = 0;
    memset(&m->find, 0, sizeof m->find);
    settings_defaults(&m->settings);
    m->settings_dirty = false;
}

/* A rejected or absent header leaves the caller with defaults. */
static void reset_parsed(BrdMru *m)
{
    brd_mru_clear(m);
    memset(&m->find, 0, sizeof m->find);
    settings_defaults(&m->settings);
    m->settings_dirty = false;
}

void brd_mru_free(BrdMru *m)
{
    if (!m) return;
    for (size_t i = 0; i < m->count; i++) free(m->items[i].path);
    free(m->items);
    m->items = NULL;
    m->count = 0;
}

bool brd_mru_touch(BrdMru *m, const char *path, const BrdMruEntry *view)
{
    if (!m || !path || !path[0]) return false;

    BrdMruEntry *e = find_mut(m, path);
    if (e) {
        e->used_ft = stamp(m, view ? view->used_ft : 0);
        view_copy(e, view);
        lift_to_front(m, (size_t)(e - m->items));
        return true;
    }

    BrdMruEntry ne;
    memset(&ne, 0, sizeof ne);
    ne.src_off = UINT64_MAX;
    ne.path = dup_str(path);
    if (!ne.path) return false;
    ne.encoding = BRD_MRU_ENC_AUTO;
    ne.used_ft = stamp(m, view ? view->used_ft : 0);
    view_copy(&ne, view);
    if (!insert_front(m, &ne)) {
        free(ne.path);
        return false;
    }
    if (m->count > BRD_MRU_CAP) {
        free(m->items[m->count - 1].path);
        m->count--;
    }
    return true;
}

bool brd_mru_update_view(BrdMru *m, const char *path,
                         const BrdMruEntry *view)
{
    if (!m || !path) return false;
    BrdMruEntry *e = find_mut(m, path);
    if (!e) return false;
    e->used_ft = stamp(m, view ? view->used_ft : 0);
    view_copy(e, view);
    lift_to_front(m, (size_t)(e - m->items));
    return true;
}

bool brd_mru_remove(BrdMru *m, const char *path)
{
    if (!m || !path) return false;
    for (size_t i = 0; i < m->count; i++) {
        if (!path_eq(m->items[i].path, path)) continue;
        free(m->items[i].path);
        memmove(m->items + i, m->items + i + 1,
                (m->count - i - 1) * sizeof *m->items);
        m->count--;
        return true;
    }
    return false;
}

void brd_mru_clear(BrdMru *m)
{
    if (!m) return;
    for (size_t i = 0; i < m->count; i++) free(m->items[i].path);
    m->count = 0;
}

static int cmp_desc(const void *a, const void *b)
{
    const BrdMruEntry *x = (const BrdMruEntry *)a;
    const BrdMruEntry *y = (const BrdMruEntry *)b;
    if (x->used_ft < y->used_ft) return 1;
    if (x->used_ft > y->used_ft) return -1;
    return 0;
}

static void normalize(BrdMru *m)
{
    if (m->count > 1) qsort(m->items, m->count, sizeof *m->items, cmp_desc);

    size_t kept = 0;
    for (size_t i = 0; i < m->count; i++) {
        bool dup = false;
        for (size_t j = 0; j < kept; j++) {
            if (path_eq(m->items[i].path, m->items[j].path)) {
                dup = true;
                break;
            }
        }
        if (dup) {
            free(m->items[i].path);
            continue;
        }
        if (kept != i) m->items[kept] = m->items[i];
        kept++;
    }
    while (kept > BRD_MRU_CAP) {
        kept--;
        free(m->items[kept].path);
    }
    m->count = kept;
}

/* The writer owns its find prefs; a disk copy fills them only when the
 * in-memory side never touched find (a second instance that only saved
 * the recent list must not wipe the history). */
static void merge_find_prefs(BrdFindPrefs *dst, const BrdFindPrefs *src)
{
    bool dst_empty = dst->find_count == 0 && dst->replace_count == 0
                  && dst->flags == 0;
    bool src_has   = src->find_count > 0 || src->replace_count > 0
                  || src->flags != 0;
    if (dst_empty && src_has) *dst = *src;
}

void brd_mru_merge(BrdMru *dst, const BrdMru *src)
{
    if (!dst || !src) return;

    merge_find_prefs(&dst->find, &src->find);
    if (!dst->settings_dirty)
        dst->settings = src->settings;
    if (src->count == 0) return;

    BrdMruEntry tmp[BRD_MRU_CAP * 2];
    size_t n = 0;
    bool ok = true;

    for (size_t i = 0; i < dst->count && ok; i++) {
        tmp[n] = dst->items[i];
        tmp[n].path = dup_str(dst->items[i].path);
        if (!tmp[n].path) ok = false;
        else n++;
    }
    for (size_t i = 0; i < src->count && ok && n < BRD_MRU_CAP * 2; i++) {
        size_t j = 0;
        while (j < n && !path_eq(tmp[j].path, src->items[i].path)) j++;
        if (j < n) {
            if (src->items[i].used_ft > tmp[j].used_ft) {
                char *copy = dup_str(src->items[i].path);
                if (!copy) { ok = false; break; }
                free(tmp[j].path);
                tmp[j] = src->items[i];
                tmp[j].path = copy;
            }
            continue;
        }
        tmp[n] = src->items[i];
        tmp[n].path = dup_str(src->items[i].path);
        if (!tmp[n].path) { ok = false; break; }
        n++;
    }

    if (!ok) {
        for (size_t i = 0; i < n; i++) free(tmp[i].path);
        return;
    }

    qsort(tmp, n, sizeof *tmp, cmp_desc);
    if (n > BRD_MRU_CAP) {
        for (size_t i = BRD_MRU_CAP; i < n; i++) free(tmp[i].path);
        n = BRD_MRU_CAP;
    }

    for (size_t i = 0; i < dst->count; i++) free(dst->items[i].path);
    free(dst->items);

    dst->items = (BrdMruEntry *)malloc(n * sizeof *dst->items);
    if (!dst->items) {
        for (size_t i = 0; i < n; i++) free(tmp[i].path);
        dst->count = 0;
        return;
    }
    memcpy(dst->items, tmp, n * sizeof *dst->items);
    dst->count = n;
}

typedef struct {
    char  *p;
    size_t len;
    size_t cap;
    bool   ok;
} Out;

static void out_put(Out *o, const char *s, size_t n)
{
    if (!o->ok) return;
    if (o->len + n + 1 > o->cap) {
        size_t cap = o->cap ? o->cap : 256;
        while (cap < o->len + n + 1) cap *= 2;
        char *p = (char *)realloc(o->p, cap);
        if (!p) { o->ok = false; return; }
        o->p = p;
        o->cap = cap;
    }
    memcpy(o->p + o->len, s, n);
    o->len += n;
    o->p[o->len] = 0;
}

static void escaped_put_n(Out *o, const uint8_t *s, size_t n)
{
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < n; i++) {
        unsigned char c = s[i];
        if (c == '%' || c < 0x20 || c == 0x7f) {
            char e[3] = { '%', hex[c >> 4], hex[c & 15] };
            out_put(o, e, 3);
        } else {
            out_put(o, (const char *)&s[i], 1);
        }
    }
}

static void escaped_put(Out *o, const char *s)
{
    escaped_put_n(o, (const uint8_t *)s, strlen(s));
}

char *brd_mru_serialize(const BrdMru *m, size_t *out_len)
{
    Out o = { NULL, 0, 0, true };
    out_put(&o, k_header, sizeof k_header - 1);

    for (size_t i = 0; m && i < m->count && o.ok; i++) {
        const BrdMruEntry *e = &m->items[i];
        if (!e->path) continue;
        char num[128];
        int k = snprintf(num, sizeof num,
                         "%016llx\t%d\t%d\t%016llx\t%016llx\t%d\t%d\t%d\t%d\t%d\t",
                         (unsigned long long)e->used_ft,
                         (int)e->caret_row, (int)e->caret_col,
                         (unsigned long long)e->src_off,
                         (unsigned long long)e->src_line_off,
                         e->src_at_eol ? 1 : 0, (int)e->src_affinity,
                         (int)e->h_scroll, (int)e->v_scroll,
                         (int)e->encoding);
        if (k <= 0 || (size_t)k >= sizeof num) { o.ok = false; break; }
        out_put(&o, num, (size_t)k);
        escaped_put(&o, e->path);
        out_put(&o, "\n", 1);
    }

    if (m && o.ok) {
        char num[32];
        out_put(&o, "[find]\n", 7);
        int k = snprintf(num, sizeof num, "flags=%u\n",
                         (unsigned)m->find.flags);
        if (k <= 0 || (size_t)k >= sizeof num) o.ok = false;
        else out_put(&o, num, (size_t)k);
        for (int i = 0; i < m->find.find_count && o.ok; i++) {
            out_put(&o, "pattern=", 8);
            escaped_put_n(&o, m->find.find[i].text,
                          m->find.find[i].len);
            out_put(&o, "\n", 1);
        }
        out_put(&o, "[replace]\n", 10);
        for (int i = 0; i < m->find.replace_count && o.ok; i++) {
            out_put(&o, "text=", 5);
            escaped_put_n(&o, m->find.replace[i].text,
                          m->find.replace[i].len);
            out_put(&o, "\n", 1);
        }
        out_put(&o, "[settings]\n", 11);
        out_put(&o, "reload_on_activate=", 19);
        char v = (char)('0' + (int)m->settings.reload_on_activate);
        if (v < '0' || v > '2') v = '2';
        out_put(&o, &v, 1);
        out_put(&o, "\n", 1);
        out_put(&o, "show_line_numbers=", 18);
        out_put(&o, m->settings.show_line_numbers ? "1\n" : "0\n", 2);
    }

    if (!o.ok) {
        free(o.p);
        return NULL;
    }
    if (!o.p) {
        o.p = (char *)malloc(1);
        if (!o.p) return NULL;
        o.p[0] = 0;
    }
    if (out_len) *out_len = o.len;
    return o.p;
}

static bool parse_u64(const char *s, size_t n, uint64_t *out)
{
    char tmp[32];
    if (n == 0 || n >= sizeof tmp) return false;
    memcpy(tmp, s, n);
    tmp[n] = 0;
    char *end = NULL;
    unsigned long long v = strtoull(tmp, &end, 16);
    if (end != tmp + n) return false;
    *out = (uint64_t)v;
    return true;
}

static bool parse_i32(const char *s, size_t n, int32_t *out)
{
    char tmp[24];
    if (n == 0 || n >= sizeof tmp) return false;
    memcpy(tmp, s, n);
    tmp[n] = 0;
    char *end = NULL;
    long v = strtol(tmp, &end, 10);
    if (end != tmp + n || v < INT32_MIN || v > INT32_MAX) return false;
    *out = (int32_t)v;
    return true;
}

static int hex_digit(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static char *escaped_decode(const char *s, size_t n)
{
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

static bool append_entry(BrdMru *m, BrdMruEntry *e)
{
    BrdMruEntry *p = (BrdMruEntry *)realloc(
        m->items, (m->count + 1) * sizeof *p);
    if (!p) return false;
    m->items = p;
    m->items[m->count++] = *e;
    return true;
}

static bool parse_record(BrdMru *m, const char *line, size_t len)
{
    size_t tab[10];
    int nt = 0;
    for (size_t i = 0; i < len && nt < 10; i++)
        if (line[i] == '\t') tab[nt++] = i;
    if (nt < 10) return true;

    const char *f[10];
    size_t fl[10];
    size_t start = 0;
    for (int i = 0; i < 10; i++) {
        f[i]  = line + start;
        fl[i] = tab[i] - start;
        start = tab[i] + 1;
    }
    const char *path = line + start;
    size_t path_len = len - start;
    if (path_len == 0) return true;

    BrdMruEntry e;
    memset(&e, 0, sizeof e);
    int32_t enc = BRD_MRU_ENC_AUTO;
    int32_t at_eol = 0, affinity = 0;
    if (!parse_u64(f[0], fl[0], &e.used_ft)
        || !parse_i32(f[1], fl[1], &e.caret_row)
        || !parse_i32(f[2], fl[2], &e.caret_col)
        || !parse_u64(f[3], fl[3], &e.src_off)
        || !parse_u64(f[4], fl[4], &e.src_line_off)
        || !parse_i32(f[5], fl[5], &at_eol)
        || !parse_i32(f[6], fl[6], &affinity)
        || !parse_i32(f[7], fl[7], &e.h_scroll)
        || !parse_i32(f[8], fl[8], &e.v_scroll))
        return true;
    if ((at_eol != 0 && at_eol != 1) || (affinity != 0 && affinity != 1))
        return true;
    e.src_at_eol = at_eol != 0;
    e.src_affinity = (uint8_t)affinity;
    if (!parse_i32(f[9], fl[9], &enc)
        || enc < BRD_MRU_ENC_AUTO || enc > BRD_ENC_KOI8_R)
        enc = BRD_MRU_ENC_AUTO;
    e.encoding = enc;

    e.path = escaped_decode(path, path_len);
    if (!e.path) return true;
    if (!append_entry(m, &e)) {
        free(e.path);
        return false;
    }
    return true;
}

static bool hist_decode(const char *s, size_t n, BrdHistEntry *out)
{
    if (n == 0 || n > BRD_HIST_TEXT_MAX) return false;
    char *dec = escaped_decode(s, n);
    if (!dec) return false;
    size_t dlen = strlen(dec);
    bool ok = dlen > 0 && dlen <= BRD_HIST_TEXT_MAX;
    if (ok) {
        out->len = (uint16_t)dlen;
        memcpy(out->text, dec, dlen);
    }
    free(dec);
    return ok;
}

static void parse_find_line(BrdMru *m, const char *line, size_t len)
{
    size_t eq = 0;
    while (eq < len && line[eq] != '=') eq++;
    if (eq == len) return;
    const char *val = line + eq + 1;
    size_t vlen = len - eq - 1;

    if (eq == 5 && memcmp(line, "flags", 5) == 0) {
        char tmp[16];
        if (vlen == 0 || vlen >= sizeof tmp) return;
        memcpy(tmp, val, vlen);
        tmp[vlen] = 0;
        char *end = NULL;
        unsigned long v = strtoul(tmp, &end, 10);
        if (end == tmp + vlen) m->find.flags = (uint32_t)v;
        return;
    }
    if (eq == 7 && memcmp(line, "pattern", 7) == 0) {
        if (m->find.find_count >= BRD_HIST_CAP) return;
        BrdHistEntry e;
        if (hist_decode(val, vlen, &e))
            m->find.find[m->find.find_count++] = e;
    }
}

static void parse_replace_line(BrdMru *m, const char *line, size_t len)
{
    size_t eq = 0;
    while (eq < len && line[eq] != '=') eq++;
    if (eq == len) return;
    if (eq != 4 || memcmp(line, "text", 4) != 0) return;
    if (m->find.replace_count >= BRD_HIST_CAP) return;
    BrdHistEntry e;
    if (hist_decode(line + eq + 1, len - eq - 1, &e))
        m->find.replace[m->find.replace_count++] = e;
}

static void parse_settings_line(BrdMru *m, const char *line, size_t len)
{
    static const char reload[] = "reload_on_activate=";
    static const char nums[] = "show_line_numbers=";
    if (len > sizeof reload - 1
        && memcmp(line, reload, sizeof reload - 1) == 0) {
        const char *val = line + sizeof reload - 1;
        size_t vlen = len - (sizeof reload - 1);
        if (vlen != 1 || val[0] < '0' || val[0] > '2') return;
        m->settings.reload_on_activate = (BrdReloadOnActivate)(val[0] - '0');
        return;
    }
    if (len > sizeof nums - 1
        && memcmp(line, nums, sizeof nums - 1) == 0) {
        const char *val = line + sizeof nums - 1;
        size_t vlen = len - (sizeof nums - 1);
        if (vlen != 1) return;
        if (val[0] == '0') m->settings.show_line_numbers = false;
        else if (val[0] == '1') m->settings.show_line_numbers = true;
    }
}

bool brd_mru_parse(BrdMru *m, const char *text, size_t len)
{
    if (!m) return false;
    reset_parsed(m);
    if (!text || len == 0) return false;

    enum { SEC_NONE, SEC_RECENT, SEC_FIND, SEC_REPLACE, SEC_SETTINGS };
    bool version_seen = false;
    int section = SEC_NONE;
    size_t pos = 0;

    while (pos < len) {
        size_t end = pos;
        while (end < len && text[end] != '\n') end++;
        size_t line_len = end - pos;
        if (line_len && text[pos + line_len - 1] == '\r') line_len--;
        const char *line = text + pos;
        pos = end < len ? end + 1 : len;

        if (line_len == 0 || line[0] == ';' || line[0] == '#') continue;

        if (!version_seen) {
            static const char ver[] = "version=5";
            if (line_len != sizeof ver - 1
                || memcmp(line, ver, sizeof ver - 1) != 0) {
                reset_parsed(m);
                return false;
            }
            version_seen = true;
            continue;
        }

        if (line[0] == '[') {
            if (line_len == 8 && memcmp(line, "[recent]", 8) == 0)
                section = SEC_RECENT;
            else if (line_len == 6 && memcmp(line, "[find]", 6) == 0)
                section = SEC_FIND;
            else if (line_len == 9 && memcmp(line, "[replace]", 9) == 0)
                section = SEC_REPLACE;
            else if (line_len == 10 && memcmp(line, "[settings]", 10) == 0)
                section = SEC_SETTINGS;
            else
                section = SEC_NONE;
            continue;
        }
        if (section == SEC_FIND) {
            parse_find_line(m, line, line_len);
            continue;
        }
        if (section == SEC_REPLACE) {
            parse_replace_line(m, line, line_len);
            continue;
        }
        if (section == SEC_SETTINGS) {
            parse_settings_line(m, line, line_len);
            continue;
        }
        if (section != SEC_RECENT) continue;

        if (!parse_record(m, line, line_len)) {
            reset_parsed(m);
            return false;
        }
    }

    if (!version_seen) {
        reset_parsed(m);
        return false;
    }
    normalize(m);
    return true;
}
