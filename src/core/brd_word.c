#include "brd_word.h"
#include "brd_cluster.h"
#include "brd_grid.h"
#include "brd_unicode_tables.h"
#include "brd_sesc.h"

static bool cp_is_word(uint32_t cp)
{
    if (cp == '_') return true;
    return brd_uni_range_has(brd_uni_word_char, brd_uni_word_char_count, cp);
}

/* Word-ness and byte length of the cluster starting at off. TAB and byte
 * escape clusters are never words. */
static bool cluster_class(const uint8_t *t, uint32_t len, uint32_t off,
                          uint32_t *out_len, bool *out_word)
{
    if (t[off] == 0x09) {
        *out_word = false;
        *out_len  = 1;
        return true;
    }
    BrdCluster c;
    if (!brd_cluster_next(t, len, off, 1, 0, &c))
        return false;
    uint32_t cp = brd_sesc_cp_at(t + off, len - off);
    *out_word = c.kind == BRD_CLUSTER_NORMAL && cp_is_word(cp);
    *out_len  = c.byte_len;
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

/* Walk the run of class `word` backward from a base start q. */
static uint32_t run_start_before(const uint8_t *t, uint32_t len,
                                 uint32_t q, bool word)
{
    uint32_t s = q;
    while (s > 0) {
        uint32_t pl;
        bool pw;
        uint32_t p = cluster_start_before(t, s);
        if (!cluster_class(t, len, p, &pl, &pw) || pw != word) break;
        s = p;
    }
    return s;
}

uint32_t brd_word_next(const uint8_t *t, uint32_t len, uint32_t off)
{
    if (off >= len) return off;
    uint32_t clen;
    bool word;
    if (!cluster_class(t, len, off, &clen, &word)) return len;
    uint32_t p = off + clen;
    if (word) {
        while (p < len && cluster_class(t, len, p, &clen, &word) && word)
            p += clen;
        return p;
    }
    while (p < len && cluster_class(t, len, p, &clen, &word) && !word)
        p += clen;
    return p;
}

uint32_t brd_word_prev(const uint8_t *t, uint32_t len, uint32_t off)
{
    if (off == 0 || off > len) return 0;
    uint32_t q = cluster_start_before(t, off);
    uint32_t clen;
    bool word;
    if (!cluster_class(t, len, q, &clen, &word)) return 0;
    return run_start_before(t, len, q, word);
}

bool brd_word_cluster_is_word(const uint8_t *t, uint32_t len, uint32_t off)
{
    uint32_t clen;
    bool word;
    if (off >= len) return false;
    return cluster_class(t, len, off, &clen, &word) && word;
}

bool brd_word_cluster_is_word_before(const uint8_t *t, uint32_t len,
                                     uint32_t off)
{
    if (off == 0 || off > len) return false;
    uint32_t q = cluster_start_before(t, off);
    uint32_t clen;
    bool word;
    return cluster_class(t, len, q, &clen, &word) && word;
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
    bool word;
    if (!cluster_class(t, len, q, &clen, &word)) return;

    uint32_t s = run_start_before(t, len, q, word);
    uint32_t e = q + clen;
    while (e < len) {
        uint32_t cl2;
        bool w2;
        if (!cluster_class(t, len, e, &cl2, &w2) || w2 != word) break;
        e += cl2;
    }
    *out_start = s;
    *out_end   = e;
}