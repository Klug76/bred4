#include "brd_word.h"
#include "brd_cluster.h"
#include "brd_grid.h"
#include "brd_unicode_tables.h"
#include "brd_sesc.h"

/* VSCode WordCharacterClassifier shape: WORD runs, ASCII space/TAB runs,
 * everything else (punctuation, emoji, escapes, Unicode spaces). */
typedef enum {
    WCLS_WORD = 0,
    WCLS_WS,
    WCLS_OTHER
} WordClass;

static bool cp_is_word(uint32_t cp)
{
    if (cp == '_') return true;
    return brd_uni_range_has(brd_uni_word_char, brd_uni_word_char_count, cp);
}

/* Class and byte length of the cluster starting at off. TAB and byte
 * escape clusters are never words. */
static bool cluster_class(const uint8_t *t, uint32_t len, uint32_t off,
                          uint32_t *out_len, WordClass *out_cls)
{
    if (t[off] == 0x09) {
        *out_cls = WCLS_WS;
        *out_len = 1;
        return true;
    }
    BrdCluster c;
    if (!brd_cluster_next(t, len, off, 1, 0, &c))
        return false;
    uint32_t cp = brd_sesc_cp_at(t + off, len - off);
    bool normal = c.kind == BRD_CLUSTER_NORMAL;
    if (!normal)              *out_cls = WCLS_OTHER;
    else if (cp == 0x20)      *out_cls = WCLS_WS;
    else if (cp_is_word(cp))  *out_cls = WCLS_WORD;
    else                      *out_cls = WCLS_OTHER;
    *out_len = c.byte_len;
    return true;
}

/* Start byte of the UTF-8 sequence ending just before off (off > 0);
 * malformed bytes count as single sequences. */
static uint32_t prev_seq_start(const uint8_t *t, uint32_t off)
{
    uint32_t p = off - 1;
    while (p > 0 && (t[p] & 0xC0) == 0x80) p--;
    return p;
}

/* Start of the cluster whose last sequence ends at off (off > 0): walk
 * back through attached extend sequences. ZWJ chains decode as separate
 * runs — safe, they are all non-word. */
static uint32_t cluster_start_before(const uint8_t *t, uint32_t off)
{
    uint32_t q  = prev_seq_start(t, off);
    uint32_t cp = brd_sesc_cp_at(t + q, off - q);
    while (q > 0 && brd_cluster_cp_is_extend(cp)) {
        uint32_t nq = prev_seq_start(t, q);
        cp = brd_sesc_cp_at(t + nq, q - nq);
        q  = nq;
    }
    return q;
}

/* Walk the run of class `cls` backward from a base start q. */
static uint32_t run_start_before(const uint8_t *t, uint32_t len,
                                 uint32_t q, WordClass cls)
{
    uint32_t s = q;
    while (s > 0) {
        uint32_t pl;
        WordClass pc;
        uint32_t p = cluster_start_before(t, s);
        if (!cluster_class(t, len, p, &pl, &pc) || pc != cls) break;
        s = p;
    }
    return s;
}

uint32_t brd_word_next(const uint8_t *t, uint32_t len, uint32_t off)
{
    if (off >= len) return off;
    uint32_t clen;
    WordClass cls;
    if (!cluster_class(t, len, off, &clen, &cls)) return len;
    uint32_t p = off + clen;
    while (p < len) {
        uint32_t cl2;
        WordClass c2;
        if (!cluster_class(t, len, p, &cl2, &c2) || c2 != cls) break;
        p += cl2;
    }
    return p;
}

uint32_t brd_word_prev(const uint8_t *t, uint32_t len, uint32_t off)
{
    if (off == 0 || off > len) return 0;
    uint32_t q = cluster_start_before(t, off);
    uint32_t clen;
    WordClass cls;
    if (!cluster_class(t, len, q, &clen, &cls)) return 0;
    return run_start_before(t, len, q, cls);
}

bool brd_word_cluster_is_word(const uint8_t *t, uint32_t len, uint32_t off)
{
    uint32_t clen;
    WordClass cls;
    if (off >= len) return false;
    return cluster_class(t, len, off, &clen, &cls) && cls == WCLS_WORD;
}

bool brd_word_cluster_is_word_before(const uint8_t *t, uint32_t len,
                                     uint32_t off)
{
    if (off == 0 || off > len) return false;
    uint32_t q = cluster_start_before(t, off);
    uint32_t clen;
    WordClass cls;
    return cluster_class(t, len, q, &clen, &cls) && cls == WCLS_WORD;
}

void brd_word_expand(const uint8_t *t, uint32_t len, uint32_t off,
                     uint32_t *out_start, uint32_t *out_end)
{
    *out_start = len;
    *out_end   = len;
    if (off >= len) return;

    /* snap into the enclosing cluster (an extend sequence at off) */
    uint32_t q = off;
    while (q > 0
           && brd_cluster_cp_is_extend(brd_sesc_cp_at(t + q, len - q))) {
        q = prev_seq_start(t, q);
    }

    uint32_t clen;
    WordClass cls;
    if (!cluster_class(t, len, q, &clen, &cls)) return;

    uint32_t s = run_start_before(t, len, q, cls);
    uint32_t e = q + clen;
    while (e < len) {
        uint32_t cl2;
        WordClass c2;
        if (!cluster_class(t, len, e, &cl2, &c2) || c2 != cls) break;
        e += cl2;
    }
    *out_start = s;
    *out_end   = e;
}
