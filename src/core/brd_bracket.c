#include "brd_bracket.h"
#include <string.h>

typedef struct {
    const BrdLangBracketPair *pair;
    int      is_open;
    uint32_t start;
    uint8_t  len;
} AtPair;

typedef enum {
    WALK_EOF = 0,
    WALK_FOUND,
    WALK_LIMIT,
} Walk;

typedef struct {
    int32_t  row;
    uint32_t col;
} BracketPos;

static bool lit_at(const uint8_t *p, uint32_t len, uint32_t pos,
                   const char *lit, uint8_t n)
{
    return n != 0 && pos + n <= len && memcmp(p + pos, lit, n) == 0;
}

static bool ident_char(uint8_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
        || (c >= '0' && c <= '9') || c == '_' || c == '$';
}

static bool lit_word_at(const BrdLineBytes *lb, uint32_t pos, uint8_t n)
{
    if (pos > 0 && ident_char(lb->ptr[pos - 1])) return false;
    uint32_t end = pos + n;
    if (end < lb->len && ident_char(lb->ptr[end])) return false;
    return true;
}

/* Literal at `pos`, honouring the word-boundary flag of keyword pairs. */
static bool lit_match(const BrdLineBytes *lb, uint32_t pos, const char *lit,
                      uint8_t n, uint8_t flags)
{
    if (!lit_at(lb->ptr, lb->len, pos, lit, n)) return false;
    if (!(flags & BRD_BRACKET_PAIR_WORD)) return true;
    return lit_word_at(lb, pos, n);
}

/* Earliest occurrence of the literal that covers byte `pos`. */
static bool lit_covering(const BrdLineBytes *lb, uint32_t pos,
                         const char *lit, uint8_t n, uint8_t flags,
                         uint32_t *start)
{
    if (n == 0 || pos >= lb->len) return false;
    uint32_t from = pos + 1u >= n ? pos + 1u - n : 0u;
    for (uint32_t s = from; s <= pos; s++) {
        if (lit_match(lb, s, lit, n, flags)) {
            *start = s;
            return true;
        }
    }
    return false;
}

/* All pairs whose open or close literal covers `pos`, longest literal
 * first.  A closing `}` covers both `}` and `${`; the caller must try the
 * candidates in order because only one belongs to the caret's expression. */
static int pair_candidates(const BrdLineBytes *lb, uint32_t pos,
                           const BrdLangBracketPair *pairs, int count,
                           AtPair *out, int max)
{
    int n = 0;
    for (int i = 0; i < count && n < max; i++) {
        uint32_t start;
        if (lit_covering(lb, pos, pairs[i].open,
                         pairs[i].open_len, pairs[i].flags, &start) && n < max)
            out[n++] = (AtPair){ &pairs[i], 1, start, pairs[i].open_len };
        if (lit_covering(lb, pos, pairs[i].close,
                         pairs[i].close_len, pairs[i].flags, &start) && n < max)
            out[n++] = (AtPair){ &pairs[i], 0, start, pairs[i].close_len };
    }
    for (int i = 1; i < n; i++) {
        AtPair v = out[i];
        int j = i - 1;
        while (j >= 0 && out[j].len < v.len) {
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = v;
    }
    return n;
}

static bool code_at(const BrdBracketLex *lex, int32_t row, uint32_t col,
                    bool allow_comment)
{
    if (!lex || !lex->kind_at) return true;
    BrdBracketLexKind kind = BRD_BRACKET_LEX_PLAIN;
    if (!lex->kind_at(lex->ctx, row, col, &kind)) return true;
    return kind == BRD_BRACKET_LEX_PLAIN
        || (allow_comment && kind == BRD_BRACKET_LEX_COMMENT);
}

static Walk match_forward(BrdDoc *doc, int32_t row, uint32_t start,
                          const BrdLangBracketPair *pair,
                          const BrdBracketLex *lex,
                          uint32_t max_bytes, int32_t max_rows,
                          BrdBracketMatch *out)
{
    int32_t depth = 0;
    uint32_t used = 0;
    int32_t rows_left = max_rows;
    int32_t r = row;

    for (; r < doc->line_count && rows_left > 0; r++, rows_left--) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        uint32_t i = r == row ? start : 0u;
        while (i < lb.len) {
            if (++used > max_bytes) return WALK_LIMIT;
            uint8_t b = lb.ptr[i];
            if (b == (uint8_t)pair->open[0]
                || b == (uint8_t)pair->close[0]) {
                if (!code_at(lex, r, i,
                             (pair->flags & BRD_BRACKET_PAIR_COMMENT) != 0)) {
                    i++;
                    continue;
                }
                if (lit_match(&lb, i, pair->close, pair->close_len,
                              pair->flags)) {
                    if (--depth == 0) {
                        out->kind = BRD_BRACKET_MATCH;
                        out->row0 = row;
                        out->col0 = start;
                        out->len0 = pair->open_len;
                        out->row1 = r;
                        out->col1 = i;
                        out->len1 = pair->close_len;
                        return WALK_FOUND;
                    }
                    i += pair->close_len;
                    continue;
                }
                if (lit_match(&lb, i, pair->open, pair->open_len,
                              pair->flags)) {
                    depth++;
                    i += pair->open_len;
                    continue;
                }
            }
            i++;
        }
    }
    return r < doc->line_count ? WALK_LIMIT : WALK_EOF;
}

static Walk match_backward(BrdDoc *doc, int32_t row, uint32_t start,
                           const BrdLangBracketPair *pair,
                           const BrdBracketLex *lex,
                           uint32_t max_bytes, int32_t max_rows,
                           BrdBracketMatch *out)
{
    int32_t depth = 0;
    uint32_t used = 0;
    int32_t rows_left = max_rows;
    int32_t r = row;

    for (; r >= 0 && rows_left > 0; r--, rows_left--) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        if (lb.len == 0) continue;
        uint32_t from = r == row ? start + pair->close_len - 1u
                                 : lb.len - 1u;
        if (from >= lb.len) from = lb.len - 1u;
        for (uint32_t i = from + 1u; i-- > 0; ) {
            if (++used > max_bytes) return WALK_LIMIT;
            uint8_t b = lb.ptr[i];
            if (b != (uint8_t)pair->close[0]
                && b != (uint8_t)pair->open[0])
                continue;
            if (!code_at(lex, r, i,
                         (pair->flags & BRD_BRACKET_PAIR_COMMENT) != 0))
                continue;
            if (lit_match(&lb, i, pair->close, pair->close_len,
                          pair->flags)) {
                depth++;
                continue;
            }
            if (lit_match(&lb, i, pair->open, pair->open_len,
                          pair->flags)) {
                if (--depth == 0) {
                    out->kind = BRD_BRACKET_MATCH;
                    out->row0 = r;
                    out->col0 = i;
                    out->len0 = pair->open_len;
                    out->row1 = row;
                    out->col1 = start;
                    out->len1 = pair->close_len;
                    return WALK_FOUND;
                }
            }
        }
    }
    return r >= 0 ? WALK_LIMIT : WALK_EOF;
}

/* Enclosing pairs are a local aid: cap their scan much tighter than the
 * explicit bracket match so a caret move in a bracket-free run stays cheap. */
#define ENCLOSE_MAX_BYTES (64u * 1024u)
#define ENCLOSE_MAX_ROWS  512

/* Nearest opener of one simple pair that is not balanced by a closer of
 * the same type between it and the caret. */
static Walk find_opener(BrdDoc *doc, int32_t row, uint32_t col,
                        char open, char close, const BrdBracketLex *lex,
                        uint32_t max_bytes, int32_t max_rows,
                        BracketPos *out)
{
    int32_t depth = 0;
    uint32_t used = 0;
    int32_t rows_left = max_rows;
    int32_t r = row;

    for (; r >= 0 && rows_left > 0; r--, rows_left--) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        if (lb.len == 0) continue;
        uint32_t from;
        if (r == row) {
            if (col == 0) continue;
            from = col - 1u;
            if (from >= lb.len) from = lb.len - 1u;
        } else {
            from = lb.len - 1u;
        }
        for (uint32_t i = from + 1u; i-- > 0; ) {
            if (++used > max_bytes) return WALK_LIMIT;
            uint8_t b = lb.ptr[i];
            if (b != (uint8_t)open && b != (uint8_t)close) continue;
            if (!code_at(lex, r, i, false)) continue;
            if (b == (uint8_t)close) {
                depth++;
                continue;
            }
            if (depth == 0) {
                out->row = r;
                out->col = i;
                return WALK_FOUND;
            }
            depth--;
        }
    }
    return r >= 0 ? WALK_LIMIT : WALK_EOF;
}

static bool simple_pair(const BrdLangBracketPair *p)
{
    if (p->open_len != 1 || p->close_len != 1) return false;
    if (p->open[0] == '(' && p->close[0] == ')') return true;
    if (p->open[0] == '[' && p->close[0] == ']') return true;
    return p->open[0] == '{' && p->close[0] == '}';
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

    AtPair cands[16];
    int nc = 0;
    if (col < lb.len)
        nc = pair_candidates(&lb, col, pairs, count, cands, 16);
    if (nc == 0 && col > 0)
        nc = pair_candidates(&lb, col - 1u, pairs, count, cands, 16);

    if (nc > 0) {
        bool saw_limit = false;
        AtPair eof = { 0 };
        bool have_eof = false;
        for (int i = 0; i < nc; i++) {
            AtPair at = cands[i];
            if (!code_at(lex, row, at.start,
                         (at.pair->flags & BRD_BRACKET_PAIR_COMMENT) != 0))
                continue;
            Walk w = at.is_open
                ? match_forward(doc, row, at.start, at.pair, lex, max_bytes,
                                max_rows, out)
                : match_backward(doc, row, at.start, at.pair, lex, max_bytes,
                                 max_rows, out);
            if (w == WALK_FOUND) return true;
            if (w == WALK_LIMIT) {
                saw_limit = true;
            } else if (!have_eof) {
                eof = at;
                have_eof = true;
            }
        }
        if (have_eof && !saw_limit) {
            out->kind = BRD_BRACKET_UNMATCHED;
            if (eof.is_open) {
                out->row0 = row;
                out->col0 = eof.start;
                out->len0 = eof.len;
                out->row1 = -1;
            } else {
                out->row0 = -1;
                out->row1 = row;
                out->col1 = eof.start;
                out->len1 = eof.len;
            }
            return true;
        }
        return false;
    }

    const BrdLangBracketPair *best_pair = NULL;
    BracketPos best = { 0, 0 };
    bool have = false;
    uint32_t enc_bytes = max_bytes < ENCLOSE_MAX_BYTES
        ? max_bytes : ENCLOSE_MAX_BYTES;
    int32_t enc_rows = max_rows < ENCLOSE_MAX_ROWS ? max_rows : ENCLOSE_MAX_ROWS;
    for (int i = 0; i < count; i++) {
        const BrdLangBracketPair *p = &pairs[i];
        if (!simple_pair(p)) continue;
        BracketPos pos;
        Walk w = find_opener(doc, row, col, p->open[0], p->close[0], lex,
                             enc_bytes, enc_rows, &pos);
        if (w != WALK_FOUND) continue;
        if (!have || pos.row > best.row
            || (pos.row == best.row && pos.col > best.col)) {
            best = pos;
            best_pair = p;
            have = true;
        }
    }
    if (!have || !best_pair) return false;

    Walk w = match_forward(doc, best.row, best.col, best_pair, lex,
                           max_bytes, max_rows, out);
    if (w == WALK_FOUND) {
        if (out->row1 > row || (out->row1 == row && out->col1 > col))
            return true;
        return false;
    }
    if (w == WALK_LIMIT) return false;

    out->kind = BRD_BRACKET_UNMATCHED;
    out->row0 = best.row;
    out->col0 = best.col;
    out->len0 = 1;
    out->row1 = -1;
    return true;
}
