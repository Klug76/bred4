#include "brd_bracket.h"
#include <string.h>

typedef struct {
    const BrdLangBracketPair *pair;
    int      is_open;
    uint32_t start;
} AtPair;

static bool lit_at(const uint8_t *p, uint32_t len, uint32_t pos,
                   const char *lit, uint8_t n)
{
    return n != 0 && pos + n <= len && memcmp(p + pos, lit, n) == 0;
}

/* Earliest occurrence of the literal that covers byte `pos`. */
static bool lit_covering(const uint8_t *p, uint32_t len, uint32_t pos,
                         const char *lit, uint8_t n, uint32_t *start)
{
    if (n == 0 || pos >= len) return false;
    uint32_t from = pos + 1u >= n ? pos + 1u - n : 0u;
    for (uint32_t s = from; s <= pos; s++) {
        if (lit_at(p, len, s, lit, n)) {
            *start = s;
            return true;
        }
    }
    return false;
}

static bool pair_at(const BrdLineBytes *lb, uint32_t pos,
                    const BrdLangBracketPair *pairs, int count, AtPair *out)
{
    uint32_t best = 0;
    bool found = false;
    for (int i = 0; i < count; i++) {
        uint32_t start;
        if (lit_covering(lb->ptr, lb->len, pos, pairs[i].open,
                         pairs[i].open_len, &start)
            && pairs[i].open_len > best) {
            out->pair = &pairs[i];
            out->is_open = 1;
            out->start = start;
            best = pairs[i].open_len;
            found = true;
        }
        if (lit_covering(lb->ptr, lb->len, pos, pairs[i].close,
                         pairs[i].close_len, &start)
            && pairs[i].close_len > best) {
            out->pair = &pairs[i];
            out->is_open = 0;
            out->start = start;
            best = pairs[i].close_len;
            found = true;
        }
    }
    return found;
}

static bool code_at(const BrdBracketLex *lex, int32_t row, uint32_t col)
{
    if (!lex || !lex->kind_at) return true;
    BrdBracketLexKind kind = BRD_BRACKET_LEX_PLAIN;
    if (!lex->kind_at(lex->ctx, row, col, &kind)) return true;
    return kind == BRD_BRACKET_LEX_PLAIN;
}

static bool match_forward(BrdDoc *doc, int32_t row, uint32_t start,
                          const BrdLangBracketPair *pair,
                          const BrdBracketLex *lex,
                          uint32_t max_bytes, int32_t max_rows,
                          BrdBracketMatch *out)
{
    int32_t depth = 0;
    uint32_t used = 0;
    int32_t rows_left = max_rows;

    for (int32_t r = row; r < doc->line_count && rows_left > 0;
         r++, rows_left--) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        uint32_t i = r == row ? start : 0u;
        while (i < lb.len) {
            if (++used > max_bytes) return false;
            uint8_t b = lb.ptr[i];
            if (b == (uint8_t)pair->open[0]
                || b == (uint8_t)pair->close[0]) {
                if (!code_at(lex, r, i)) {
                    i++;
                    continue;
                }
                if (lit_at(lb.ptr, lb.len, i, pair->close,
                           pair->close_len)) {
                    if (--depth == 0) {
                        out->kind = BRD_BRACKET_MATCH;
                        out->row0 = row;
                        out->col0 = start;
                        out->len0 = pair->open_len;
                        out->row1 = r;
                        out->col1 = i;
                        out->len1 = pair->close_len;
                        return true;
                    }
                    i += pair->close_len;
                    continue;
                }
                if (lit_at(lb.ptr, lb.len, i, pair->open,
                           pair->open_len)) {
                    depth++;
                    i += pair->open_len;
                    continue;
                }
            }
            i++;
        }
    }
    return false;
}

static bool match_backward(BrdDoc *doc, int32_t row, uint32_t start,
                           const BrdLangBracketPair *pair,
                           const BrdBracketLex *lex,
                           uint32_t max_bytes, int32_t max_rows,
                           BrdBracketMatch *out)
{
    int32_t depth = 0;
    uint32_t used = 0;
    int32_t rows_left = max_rows;

    for (int32_t r = row; r >= 0 && rows_left > 0; r--, rows_left--) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        if (lb.len == 0) continue;
        uint32_t from = r == row ? start + pair->close_len - 1u
                                 : lb.len - 1u;
        if (from >= lb.len) from = lb.len - 1u;
        for (uint32_t i = from + 1u; i-- > 0; ) {
            if (++used > max_bytes) return false;
            uint8_t b = lb.ptr[i];
            if (b != (uint8_t)pair->close[0]
                && b != (uint8_t)pair->open[0])
                continue;
            if (!code_at(lex, r, i)) continue;
            if (lit_at(lb.ptr, lb.len, i, pair->close, pair->close_len)) {
                depth++;
                continue;
            }
            if (lit_at(lb.ptr, lb.len, i, pair->open, pair->open_len)) {
                if (--depth == 0) {
                    out->kind = BRD_BRACKET_MATCH;
                    out->row0 = r;
                    out->col0 = i;
                    out->len0 = pair->open_len;
                    out->row1 = row;
                    out->col1 = start;
                    out->len1 = pair->close_len;
                    return true;
                }
            }
        }
    }
    return false;
}

bool brd_bracket_match(BrdDoc *doc, int32_t row, uint32_t col,
                       const BrdBracketOpts *opts, BrdBracketMatch *out)
{
    if (out) memset(out, 0, sizeof(*out));
    if (!doc || !out || row < 0 || row >= doc->line_count) return false;

    BrdLang lang = opts ? opts->lang : BRD_LANG_NONE;
    int count = 0;
    const BrdLangBracketPair *pairs = brd_lang_brackets(lang, &count);
    if (!pairs || count <= 0) return false;

    uint32_t max_bytes = opts && opts->max_bytes
        ? opts->max_bytes : BRD_BRACKET_MAX_BYTES;
    int32_t max_rows = opts && opts->max_rows
        ? opts->max_rows : BRD_BRACKET_MAX_ROWS;
    const BrdBracketLex *lex = opts ? opts->lex : NULL;

    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (col > lb.len) col = lb.len;

    AtPair at = { NULL, 0, 0 };
    bool found = false;
    if (col < lb.len)
        found = pair_at(&lb, col, pairs, count, &at);
    if (!found && col > 0)
        found = pair_at(&lb, col - 1u, pairs, count, &at);
    if (!found) return false;
    if (!code_at(lex, row, at.start)) return false;

    if (at.is_open)
        return match_forward(doc, row, at.start, at.pair, lex,
                             max_bytes, max_rows, out);
    return match_backward(doc, row, at.start, at.pair, lex,
                          max_bytes, max_rows, out);
}
