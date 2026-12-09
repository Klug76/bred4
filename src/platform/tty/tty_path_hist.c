#include "tty_path_hist.h"

#include <stdlib.h>
#include <string.h>

#include "core/brd_fold_table.h"
#include "core/brd_sesc.h"
#include "platform/tty/tty_file_io.h"

static uint32_t text_copy(const char *raw, char *out, uint32_t cap)
{
    if (cap < 2) return 0;
    uint32_t n = 0;
    for (const char *p = raw; *p && n < cap - 1; p++) {
        if (*p == '\n' || *p == '\r') continue;
        out[n++] = *p;
    }
    out[n] = 0;
    return n;
}

static void expand_copy(const char *in, char *out, uint32_t cap)
{
    if (tty_file_expand_path(in, out, cap)) return;
    uint32_t n = (uint32_t)strlen(in);
    if (n >= cap) n = cap - 1;
    memcpy(out, in, n);
    out[n] = 0;
}

static bool fold_prefix(const char *text, size_t tl, const char *prefix,
                        size_t pl)
{
    size_t ti = 0, pi = 0;
    while (pi < pl) {
        if (ti >= tl) return false;
        const uint8_t *t = (const uint8_t *)text + ti;
        const uint8_t *p = (const uint8_t *)prefix + pi;
        if (brd_uni_fold(brd_sesc_cp_at(t, tl - ti))
            != brd_uni_fold(brd_sesc_cp_at(p, pl - pi)))
            return false;
        ti += brd_sesc_seq_len(t, tl - ti);
        pi += brd_sesc_seq_len(p, pl - pi);
    }
    return true;
}

static bool fold_equal(const char *a, size_t al, const char *b, size_t bl)
{
    size_t ai = 0, bi = 0;
    while (ai < al && bi < bl) {
        const uint8_t *pa = (const uint8_t *)a + ai;
        const uint8_t *pb = (const uint8_t *)b + bi;
        if (brd_uni_fold(brd_sesc_cp_at(pa, al - ai))
            != brd_uni_fold(brd_sesc_cp_at(pb, bl - bi)))
            return false;
        ai += brd_sesc_seq_len(pa, al - ai);
        bi += brd_sesc_seq_len(pb, bl - bi);
    }
    return ai == al && bi == bl;
}

static bool key_eq(const TtyPathHist *h, const char *a, const char *b)
{
    char ea[TTY_PATH_HIST_TEXT_MAX], eb[TTY_PATH_HIST_TEXT_MAX];
    expand_copy(a, ea, (uint32_t)sizeof ea);
    expand_copy(b, eb, (uint32_t)sizeof eb);
    if (h->fold_case) return fold_equal(ea, strlen(ea), eb, strlen(eb));
    return strcmp(ea, eb) == 0;
}

static int find_item(const TtyPathHist *h, const char *raw)
{
    for (uint32_t i = 0; i < h->count; i++)
        if (key_eq(h, h->items[i], raw)) return (int)i;
    return -1;
}

static bool ensure_items(TtyPathHist *h)
{
    if (h->items) return true;
    h->items = (char **)malloc((size_t)TTY_PATH_HIST_CAP * sizeof *h->items);
    if (!h->items) return false;
    h->cap = TTY_PATH_HIST_CAP;
    return true;
}

static char *dup_text(const char *s, uint32_t n)
{
    char *p = (char *)malloc((size_t)n + 1);
    if (p) memcpy(p, s, (size_t)n + 1);
    return p;
}

void tty_path_hist_init(TtyPathHist *h, bool fold_case)
{
    if (!h) return;
    memset(h, 0, sizeof *h);
    h->fold_case = fold_case;
}

void tty_path_hist_free(TtyPathHist *h)
{
    if (!h) return;
    for (uint32_t i = 0; i < h->count; i++) free(h->items[i]);
    free(h->items);
    memset(h, 0, sizeof *h);
}

void tty_path_hist_add(TtyPathHist *h, const char *raw)
{
    if (!h || !raw) return;
    char text[TTY_PATH_HIST_TEXT_MAX];
    uint32_t n = text_copy(raw, text, (uint32_t)sizeof text);
    if (!n || !ensure_items(h)) return;
    char *copy = dup_text(text, n);
    if (!copy) return;
    int idx = find_item(h, text);
    if (idx >= 0) {
        free(h->items[idx]);
        memmove(&h->items[1], &h->items[0],
                (size_t)idx * sizeof *h->items);
    } else {
        if (h->count == TTY_PATH_HIST_CAP) {
            free(h->items[TTY_PATH_HIST_CAP - 1]);
            h->count--;
        }
        memmove(&h->items[1], &h->items[0],
                (size_t)h->count * sizeof *h->items);
        h->count++;
    }
    h->items[0] = copy;
}

void tty_path_hist_append(TtyPathHist *h, const char *raw)
{
    if (!h || !raw || h->count >= TTY_PATH_HIST_CAP) return;
    char text[TTY_PATH_HIST_TEXT_MAX];
    uint32_t n = text_copy(raw, text, (uint32_t)sizeof text);
    if (!n || !ensure_items(h)) return;
    if (find_item(h, text) >= 0) return;
    char *copy = dup_text(text, n);
    if (!copy) return;
    h->items[h->count++] = copy;
}

const char *tty_path_hist_at(const TtyPathHist *h, uint32_t idx)
{
    if (!h || idx >= h->count) return NULL;
    return h->items[idx];
}

uint32_t tty_path_hist_match(const TtyPathHist *h, const char *prefix,
                             const char *out[TTY_PATH_HIST_CAP])
{
    if (!h || !prefix || !out) return 0;
    char pe[TTY_PATH_HIST_TEXT_MAX];
    expand_copy(prefix, pe, (uint32_t)sizeof pe);
    size_t pl = strlen(pe);
    uint32_t n = 0;
    for (uint32_t i = 0; i < h->count; i++) {
        char ee[TTY_PATH_HIST_TEXT_MAX];
        expand_copy(h->items[i], ee, (uint32_t)sizeof ee);
        bool hit = h->fold_case
            ? fold_prefix(ee, strlen(ee), pe, pl)
            : strncmp(ee, pe, pl) == 0;
        if (hit) out[n++] = h->items[i];
    }
    return n;
}
