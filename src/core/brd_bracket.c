#include "brd_bracket.h"
#include <string.h>

typedef struct {
    uint8_t open;
    uint8_t close;
} Pair;

static const Pair k_code[] = { { '(', ')' }, { '[', ']' }, { '{', '}' } };
static const Pair k_json[] = { { '[', ']' }, { '{', '}' } };

static int pairs_for(BrdLang lang, const Pair **out)
{
    switch (lang) {
    case BRD_LANG_NONE:
    case BRD_LANG_CSV:
        return 0;
    case BRD_LANG_JSON:
        *out = k_json;
        return (int)(sizeof(k_json) / sizeof(k_json[0]));
    default:
        *out = k_code;
        return (int)(sizeof(k_code) / sizeof(k_code[0]));
    }
}

static int pair_index(const Pair *pairs, int count, uint8_t c, int *is_open)
{
    for (int i = 0; i < count; i++) {
        if (pairs[i].open == c) {
            *is_open = 1;
            return i;
        }
        if (pairs[i].close == c) {
            *is_open = 0;
            return i;
        }
    }
    return -1;
}

static bool match_at(BrdDoc *doc, int32_t row, uint32_t col,
                     const Pair *pairs, int count, uint8_t c,
                     uint32_t max_bytes, int32_t max_rows, BrdBracketMatch *out)
{
    int is_open = 0;
    int pi = pair_index(pairs, count, c, &is_open);
    if (pi < 0) return false;

    const Pair pair = pairs[pi];
    uint32_t budget = max_bytes;
    int32_t rows_left = max_rows;
    uint32_t used = 0;

    if (is_open) {
        int32_t depth = 0;
        for (int32_t r = row; r < doc->line_count && rows_left > 0;
             r++, rows_left--) {
            BrdLineBytes lb = brd_doc_line_bytes(doc, r);
            uint32_t from = (r == row) ? col : 0u;
            for (uint32_t i = from; i < lb.len; i++) {
                if (++used > budget) return false;
                uint8_t b = lb.ptr[i];
                if (b == pair.open) {
                    depth++;
                } else if (b == pair.close && --depth == 0) {
                    out->kind = BRD_BRACKET_MATCH;
                    out->row0 = row;
                    out->col0 = col;
                    out->row1 = r;
                    out->col1 = i;
                    return true;
                }
            }
        }
        return false;
    }

    int32_t depth = 0;
    for (int32_t r = row; r >= 0 && rows_left > 0; r--, rows_left--) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        uint32_t from = (r == row) ? col : (lb.len ? lb.len - 1u : 0u);
        if (lb.len == 0) continue;
        for (uint32_t i = from + 1u; i-- > 0; ) {
            if (++used > budget) return false;
            uint8_t b = lb.ptr[i];
            if (b == pair.close) {
                depth++;
            } else if (b == pair.open && --depth == 0) {
                out->kind = BRD_BRACKET_MATCH;
                out->row0 = r;
                out->col0 = i;
                out->row1 = row;
                out->col1 = col;
                return true;
            }
            if (i == 0) break;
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
    const Pair *pairs = NULL;
    int count = pairs_for(lang, &pairs);
    if (count == 0) return false;

    uint32_t max_bytes = opts && opts->max_bytes
        ? opts->max_bytes : BRD_BRACKET_MAX_BYTES;
    int32_t max_rows = opts && opts->max_rows
        ? opts->max_rows : BRD_BRACKET_MAX_ROWS;

    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (col > lb.len) col = lb.len;

    uint32_t bcol = col;
    uint8_t c = 0;
    int is_open = 0;
    int pi = -1;
    if (col < lb.len)
        pi = pair_index(pairs, count, lb.ptr[col], &is_open);
    if (pi < 0 && col > 0) {
        pi = pair_index(pairs, count, lb.ptr[col - 1u], &is_open);
        bcol = col - 1u;
    }
    if (pi < 0) return false;
    c = lb.ptr[bcol];

    return match_at(doc, row, bcol, pairs, count, c,
                    max_bytes, max_rows, out);
}
