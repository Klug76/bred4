#include "brd_mru.h"
#include "brd_file.h"
#include "brd_fold_table.h"
#include "brd_ini.h"
#include "brd_sesc.h"
#include "core/lex/brd_lang.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static bool path_eq_fold(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    size_t ia = 0, ib = 0;
    while (ia < la && ib < lb) {
        const uint8_t *pa = (const uint8_t *)a + ia;
        const uint8_t *pb = (const uint8_t *)b + ib;
        uint32_t ca = brd_uni_fold(brd_sesc_cp_at(pa, la - ia));
        uint32_t cb = brd_uni_fold(brd_sesc_cp_at(pb, lb - ib));
        if (ca != cb) return false;
        ia += brd_sesc_seq_len(pa, la - ia);
        ib += brd_sesc_seq_len(pb, lb - ib);
    }
    return ia == la && ib == lb;
}

static bool path_eq(const BrdMru *m, const char *a, const char *b)
{
    if (m->fold_case) return path_eq_fold(a, b);
    return strcmp(a, b) == 0;
}

static char *dup_str(const char *s)
{
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static void adopt_spelling(BrdMruEntry *e, const char *path)
{
    if (strcmp(e->path, path) == 0) return;
    char *copy = dup_str(path);
    if (!copy) return;
    free(e->path);
    e->path = copy;
}

static BrdMruEntry *find_mut(BrdMru *m, const char *path)
{
    for (size_t i = 0; i < m->count; i++)
        if (path_eq(m, m->items[i].path, path)) return &m->items[i];
    return NULL;
}

static void view_copy(BrdMruEntry *dst, const BrdMruEntry *view)
{
    if (!view) return;
    dst->encoding = view->encoding;
    memcpy(dst->lang, view->lang, BRD_MRU_LANG_MAX);
    dst->lang[BRD_MRU_LANG_MAX - 1] = 0;
    dst->view = view->view;
}

static uint64_t stamp(const BrdMru *m, uint64_t requested)
{
    uint64_t top = 0;
    for (size_t i = 0; i < m->count; i++)
        if (m->items[i].used_ft > top) top = m->items[i].used_ft;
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

void brd_mru_init(BrdMru *m)
{
    m->items = NULL;
    m->count = 0;
    m->fold_case = false;
}

void brd_mru_set_fold_case(BrdMru *m, bool fold)
{
    if (m) m->fold_case = fold;
}

/* A rejected or absent header leaves the caller with an empty list. */
static void reset_parsed(BrdMru *m)
{
    brd_mru_clear(m);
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
        adopt_spelling(e, path);
        lift_to_front(m, (size_t)(e - m->items));
        return true;
    }

    BrdMruEntry ne;
    memset(&ne, 0, sizeof ne);
    brd_view_persist_init(&ne.view);
    ne.view.flags = BRD_VIEW_HAS_CARET;
    ne.path = dup_str(path);
    if (!ne.path) return false;
    ne.encoding = BRD_ENC_AUTO;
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
    adopt_spelling(e, path);
    lift_to_front(m, (size_t)(e - m->items));
    return true;
}

bool brd_mru_set_lang(BrdMru *m, const char *path, const char *lang)
{
    if (!m || !path || !lang) return false;
    if (lang[0] && strcmp(lang, "none") != 0
        && brd_lang_from_name(lang) == BRD_LANG_NONE)
        return false;
    size_t n = strlen(lang);
    if (n >= BRD_MRU_LANG_MAX) return false;
    BrdMruEntry *e = find_mut(m, path);
    if (!e) return false;
    memcpy(e->lang, lang, n + 1);
    adopt_spelling(e, path);
    e->used_ft = stamp(m, 0);
    lift_to_front(m, (size_t)(e - m->items));
    return true;
}

bool brd_mru_remove(BrdMru *m, const char *path)
{
    if (!m || !path) return false;
    for (size_t i = 0; i < m->count; i++) {
        if (!path_eq(m, m->items[i].path, path)) continue;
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
            if (path_eq(m, m->items[i].path, m->items[j].path)) {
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

bool brd_mru_rekey(BrdMru *m, size_t idx, const char *path)
{
    if (!m || !path || !path[0] || idx >= m->count) return false;
    char *copy = dup_str(path);
    if (!copy) return false;
    free(m->items[idx].path);
    m->items[idx].path = copy;
    return true;
}

void brd_mru_dedupe(BrdMru *m)
{
    if (m) normalize(m);
}

void brd_mru_merge(BrdMru *dst, const BrdMru *src)
{
    if (!dst || !src) return;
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
        while (j < n && !path_eq(dst, tmp[j].path, src->items[i].path)) j++;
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

char *brd_mru_serialize(const BrdMru *m, size_t *out_len)
{
    BrdIniWriter w;
    brd_ini_w_init(&w);
    brd_ini_w_header(&w, 2);
    brd_ini_w_section(&w, "recent");

    for (size_t i = 0; m && i < m->count && w.ok; i++) {
        const BrdMruEntry *e = &m->items[i];
        if (!e->path) continue;
        char num[160];
        int k = snprintf(num, sizeof num,
                         "%016llx\t%d\t%u\t%d\t%d\t%d\t%016llx\t%016llx"
                         "\t%d\t%d\t%d\t%d\t",
                         (unsigned long long)e->used_ft,
                         (int)e->encoding,
                         (unsigned)e->view.flags,
                         (int)e->view.caret_row, (int)e->view.caret_col,
                         (int)e->view.caret_cell,
                         (unsigned long long)e->view.src_off,
                         (unsigned long long)e->view.src_line_off,
                         e->view.src_at_eol ? 1 : 0,
                         (int)e->view.caret_affinity,
                         (int)e->view.h_scroll, (int)e->view.v_scroll);
        if (k <= 0 || (size_t)k >= sizeof num) { w.ok = false; break; }
        brd_ini_w_raw(&w, num, (size_t)k);
        brd_ini_w_escaped(&w, (const uint8_t *)e->lang, strlen(e->lang));
        brd_ini_w_raw(&w, "\t", 1);
        brd_ini_w_escaped(&w, (const uint8_t *)e->path, strlen(e->path));
        brd_ini_w_raw(&w, "\n", 1);
    }

    return brd_ini_w_finish(&w, out_len);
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
    size_t tab[13];
    int nt = 0;
    for (size_t i = 0; i < len && nt < 13; i++)
        if (line[i] == '\t') tab[nt++] = i;
    if (nt < 13) return true;

    const char *f[13];
    size_t fl[13];
    size_t start = 0;
    for (int i = 0; i < 13; i++) {
        f[i]  = line + start;
        fl[i] = tab[i] - start;
        start = tab[i] + 1;
    }
    const char *path = line + start;
    size_t path_len = len - start;
    if (path_len == 0) return true;

    BrdMruEntry e;
    memset(&e, 0, sizeof e);
    brd_view_persist_init(&e.view);

    int32_t enc = BRD_ENC_AUTO;
    int32_t at_eol = 0, affinity = 0;
    uint32_t flags = 0;
    if (!brd_ini_parse_u64_hex(f[0], fl[0], &e.used_ft)
        || !brd_ini_parse_u32(f[2], fl[2], &flags)
        || !brd_ini_parse_i32(f[3], fl[3], &e.view.caret_row)
        || !brd_ini_parse_i32(f[4], fl[4], &e.view.caret_col)
        || !brd_ini_parse_i32(f[5], fl[5], &e.view.caret_cell)
        || !brd_ini_parse_u64_hex(f[6], fl[6], &e.view.src_off)
        || !brd_ini_parse_u64_hex(f[7], fl[7], &e.view.src_line_off)
        || !brd_ini_parse_i32(f[8], fl[8], &at_eol)
        || !brd_ini_parse_i32(f[9], fl[9], &affinity)
        || !brd_ini_parse_i32(f[10], fl[10], &e.view.h_scroll)
        || !brd_ini_parse_i32(f[11], fl[11], &e.view.v_scroll))
        return true;
    if ((flags & ~BRD_VIEW_KNOWN_FLAGS) != 0
        || (at_eol != 0 && at_eol != 1)
        || (affinity != 0 && affinity != 1))
        return true;

    e.view.flags = flags;
    e.view.src_at_eol = (uint8_t)at_eol;
    e.view.caret_affinity = (uint8_t)affinity;
    if (!(flags & BRD_VIEW_HAS_SOURCE)) {
        e.view.src_off = UINT64_MAX;
        e.view.src_line_off = 0;
    }
    if (!(flags & BRD_VIEW_HAS_CELL)) e.view.caret_cell = -1;
    if (!(flags & BRD_VIEW_HAS_SCROLL)) {
        e.view.h_scroll = 0;
        e.view.v_scroll = 0;
    }
    if (!brd_view_persist_valid(&e.view)) return true;

    if (!brd_ini_parse_i32(f[1], fl[1], &enc)
        || (enc != BRD_ENC_AUTO && !brd_enc_is_valid(enc)))
        enc = BRD_ENC_AUTO;
    e.encoding = enc;

    char *lname = brd_ini_unescape(f[12], fl[12]);
    if (!lname) return true;
    if (lname[0]) {
        BrdLang lang = brd_lang_from_name(lname);
        if (lang != BRD_LANG_NONE) {
            snprintf(e.lang, sizeof e.lang, "%s", brd_lang_name(lang));
        } else if (strcmp(lname, "none") == 0) {
            snprintf(e.lang, sizeof e.lang, "%s", "none");
        }
    }
    free(lname);

    e.path = brd_ini_unescape(path, path_len);
    if (!e.path) return true;
    if (!append_entry(m, &e)) {
        free(e.path);
        return false;
    }
    return true;
}

bool brd_mru_parse(BrdMru *m, const char *text, size_t len)
{
    if (!m) return false;
    reset_parsed(m);
    if (!text || len == 0) return false;

    BrdIniReader r;
    if (!brd_ini_r_init(&r, text, len, 2)) {
        reset_parsed(m);
        return false;
    }

    BrdIniLine line;
    while (brd_ini_r_next(&r, &line)) {
        if (strcmp(r.section, "recent") != 0) continue;
        if (!parse_record(m, line.raw, line.raw_len)) {
            reset_parsed(m);
            return false;
        }
    }

    normalize(m);
    return true;
}