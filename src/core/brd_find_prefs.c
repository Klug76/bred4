#include "brd_find_prefs.h"
#include "brd_ini.h"
#include <stdlib.h>
#include <string.h>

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

void brd_find_prefs_init(BrdFindPrefs *p)
{
    if (!p) return;
    memset(p, 0, sizeof *p);
    p->flags = BRD_FIND_PREF_WRAP;
}

static bool hist_equal(const BrdHistEntry *a, const BrdHistEntry *b)
{
    return a->len == b->len
        && memcmp(a->text, b->text, a->len) == 0;
}

bool brd_find_prefs_equal(const BrdFindPrefs *a, const BrdFindPrefs *b)
{
    if (!a || !b) return a == b;
    if (a->flags != b->flags
        || a->find_count != b->find_count
        || a->replace_count != b->replace_count)
        return false;
    for (int i = 0; i < a->find_count; i++)
        if (!hist_equal(&a->find[i], &b->find[i])) return false;
    for (int i = 0; i < a->replace_count; i++)
        if (!hist_equal(&a->replace[i], &b->replace[i])) return false;
    return true;
}

char *brd_find_prefs_serialize(const BrdFindPrefs *p, size_t *out_len)
{
    BrdIniWriter w;
    brd_ini_w_init(&w);
    brd_ini_w_header(&w, 1);
    if (!p) return brd_ini_w_finish(&w, out_len);

    brd_ini_w_section(&w, "find");
    brd_ini_w_key_u32(&w, "flags", p->flags);
    for (int i = 0; i < p->find_count && w.ok; i++)
        brd_ini_w_key_escaped(&w, "pattern", p->find[i].text,
                              p->find[i].len);

    brd_ini_w_section(&w, "replace");
    for (int i = 0; i < p->replace_count && w.ok; i++)
        brd_ini_w_key_escaped(&w, "text", p->replace[i].text,
                              p->replace[i].len);
    return brd_ini_w_finish(&w, out_len);
}

static bool hist_decode(const char *s, size_t n, BrdHistEntry *out)
{
    if (n == 0 || n > BRD_HIST_TEXT_MAX) return false;
    char *dec = brd_ini_unescape(s, n);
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

bool brd_find_prefs_parse(BrdFindPrefs *p, const char *text, size_t len)
{
    if (!p) return false;
    brd_find_prefs_init(p);
    if (!text || len == 0) return false;

    BrdIniReader r;
    if (!brd_ini_r_init(&r, text, len, 1)) return false;

    BrdIniLine line;
    while (brd_ini_r_next(&r, &line)) {
        if (!line.key) continue;
        if (strcmp(r.section, "find") == 0) {
            if (line.key_len == 5 && memcmp(line.key, "flags", 5) == 0) {
                uint32_t v = 0;
                if (brd_ini_parse_u32(line.value, line.value_len, &v))
                    p->flags = v;
            } else if (line.key_len == 7
                       && memcmp(line.key, "pattern", 7) == 0) {
                if (p->find_count >= BRD_HIST_CAP) continue;
                BrdHistEntry e;
                if (hist_decode(line.value, line.value_len, &e))
                    p->find[p->find_count++] = e;
            }
        } else if (strcmp(r.section, "replace") == 0) {
            if (line.key_len == 4 && memcmp(line.key, "text", 4) == 0) {
                if (p->replace_count >= BRD_HIST_CAP) continue;
                BrdHistEntry e;
                if (hist_decode(line.value, line.value_len, &e))
                    p->replace[p->replace_count++] = e;
            }
        }
    }
    return true;
}

static void merge_list(BrdHistEntry *dst, int *dst_count,
                       const BrdHistEntry *src, int src_count)
{
    for (int i = 0; i < src_count && *dst_count < BRD_HIST_CAP; i++) {
        bool seen = false;
        for (int j = 0; j < *dst_count; j++)
            if (hist_equal(&dst[j], &src[i])) { seen = true; break; }
        if (!seen) dst[(*dst_count)++] = src[i];
    }
}

void brd_find_prefs_merge(BrdFindPrefs *dst, const BrdFindPrefs *disk)
{
    if (!dst || !disk) return;
    merge_list(dst->find, &dst->find_count, disk->find, disk->find_count);
    merge_list(dst->replace, &dst->replace_count,
               disk->replace, disk->replace_count);
}
