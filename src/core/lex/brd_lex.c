#include "brd_lex.h"
#include "brd_lex_vm.h"
#include "brd_lex_tables.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

extern const BrdLexTable *const brd_lex_tables[BRD_LANG_COUNT];

/*
 * brd_lex.c — tier-B scanner.
 *
 * The state byte is per line and never touches BrdLine.pad:
 *   bit0 block comment, bit1 MD fence, bit2 MD table, bit3 XML CDATA,
 *   bit4 block comment inside an MD fence, bits5..7 fence language id.
 */

#define LS_BLOCK        0x01u
#define LS_FENCE        0x02u
#define LS_TABLE        0x04u
#define LS_CDATA        0x08u
#define LS_FENCE_BLOCK  0x10u
#define LS_FENCE_SHIFT  5u
#define LS_FENCE_MASK   0xE0u

enum { FENCE_NONE = 0, FENCE_JSON = 1, FENCE_JS = 2, FENCE_TS = 3 };

static uint32_t g_lex_doc_max = BRD_LEX_DOC_MAX;

static inline void clear_bits(uint8_t *state, unsigned bits)
{
    *state = (uint8_t)(*state & ~bits);
}

struct BrdLex {
    BrdLang             lang;
    const BrdLexTable  *table;
    uint8_t            *state;
    uint32_t            state_cap;
    uint32_t            state_valid_to;
    uint32_t            state_version;
    uint32_t            cache_row;
    uint32_t            cache_start;
    uint32_t            cache_end;
    uint32_t            cache_version;
    uint32_t            cache_gen;
    BrdLexSpan         *spans;
    uint32_t            span_count;
    uint32_t            span_cap;
    /* First-covering-span lookup for the last computed row: a byte -> kind
     * map built with the spans, so per-position queries are O(1). */
    uint8_t            *kind_map;
    uint32_t            kind_map_cap;
    uint32_t            kind_map_start;
    uint32_t            kind_map_len;
    /* Checkpoint for slice scans: state of the line at seed_pos. */
    int                 seed_valid;
    uint8_t             seed_quote;
    uint8_t             seed_comment;
    uint8_t             seed_st;
    uint32_t            seed_row;
    uint32_t            seed_pos;
    uint32_t            seed_version;
    uint32_t            seed_gen;
    uint8_t             cache_tier;
    const BrdLexVmGrammar *a_g;
    BrdLexVm          *a_vm;
    BrdLexVmStacks      *a_st;
    uint32_t            a_scan_stack;
    uint32_t            a_old_valid_to;
    int                 a_next_row;
    int                 a_converge_max;
    bool                a_converge;
    uint32_t            a_pad_rows;
    uint8_t            *a_buf;
    uint32_t            a_buf_cap;
    bool                a_oom;
};

typedef struct {
    BrdLexSpan *out;
    uint32_t    cap;
    uint32_t    count;
    uint32_t    base;
    int         overflow;
    int         track;      /* remember the last span even without out */
    BrdLexSpan  last;
} EmitCtx;

static void build_kind_map(BrdLex *l, const BrdLexSpan *spans, uint32_t count,
                           uint32_t start, uint32_t end);

static inline int is_digit(uint8_t c) { return c >= '0' && c <= '9'; }
static inline int is_hex(uint8_t c)
{
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
static inline int is_alpha(uint8_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
static inline int is_space(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'
        || c == '\v';
}
static inline uint8_t to_lower(uint8_t c)
{
    return (c >= 'A' && c <= 'Z') ? (uint8_t)(c + 32) : c;
}

static inline void emit(EmitCtx *e, int start, int end, int kind)
{
    if (end <= start) return;
    if (!e->out) {
        if (e->track) {
            e->last.start = e->base + (uint32_t)start;
            e->last.end = e->base + (uint32_t)end;
            e->last.kind = (uint8_t)kind;
        }
        return;
    }
    if (e->count >= e->cap) {
        e->overflow = 1;
        return;
    }
    e->out[e->count].start = e->base + (uint32_t)start;
    e->out[e->count].end = e->base + (uint32_t)end;
    e->out[e->count].kind = (uint8_t)kind;
    e->count++;
}

static int is_ident_start(uint8_t c, const BrdLexTable *t)
{
    if (is_alpha(c) || c == '_' || c == '$') return 1;
    if (t->mode == BRD_LEX_MODE_CSS && (c == '-' || c == '@')) return 1;
    if (t->mode == BRD_LEX_MODE_CS && c == '@') return 1;
    return 0;
}

static int is_ident_char(uint8_t c, const BrdLexTable *t)
{
    if (is_alpha(c) || is_digit(c) || c == '_' || c == '$') return 1;
    if (t->mode == BRD_LEX_MODE_CSS && c == '-') return 1;
    if (t->mode == BRD_LEX_MODE_PS && (c == '-' || c == ':')) return 1;
    return 0;
}

static int starts_with(const uint8_t *s, int len, int i,
                       const BrdLexPrefix *p)
{
    return i + p->len <= len && memcmp(s + i, p->s, p->len) == 0;
}

static int find_prefix(const uint8_t *s, int from, int len,
                       const BrdLexPrefix *p)
{
    if (!p || p->len == 0) return -1;
    uint8_t first = (uint8_t)p->s[0];
    for (int i = from; i + p->len <= len; i++) {
        if (s[i] != first) continue;
        if (memcmp(s + i, p->s, p->len) == 0) return i;
    }
    return -1;
}

static int quote_ok(const BrdLexTable *t, uint8_t c)
{
    for (int i = 0; i < t->quote_count; i++)
        if ((uint8_t)t->quotes[i] == c) return 1;
    return 0;
}

static int scan_string(const uint8_t *s, int i, int len, uint8_t quote)
{
    int j = i + 1;
    while (j < len) {
        uint8_t c = s[j];
        if (c == '\\' && j + 1 < len) {
            j += 2;
            continue;
        }
        if (c == quote) return j + 1;
        j++;
    }
    return -1;
}

static int scan_number(const uint8_t *s, int i, int len, int css)
{
    int j = i;
    if (j + 1 < len && s[j] == '0' && (s[j + 1] == 'x' || s[j + 1] == 'X')) {
        j += 2;
        while (j < len && is_hex(s[j])) j++;
    } else {
        while (j < len && is_digit(s[j])) j++;
        if (j < len && s[j] == '.') {
            j++;
            while (j < len && is_digit(s[j])) j++;
        }
        if (j < len && (s[j] == 'e' || s[j] == 'E')) {
            int k = j + 1;
            if (k < len && (s[k] == '+' || s[k] == '-')) k++;
            if (k < len && is_digit(s[k])) {
                j = k;
                while (j < len && is_digit(s[j])) j++;
            }
        }
    }
    if (css) {
        while (j < len && (is_alpha(s[j]) || s[j] == '%')) j++;
    } else if (j < len && s[j] == 'n') {
        j++;
    }
    return j;
}

static int scan_ident(const uint8_t *s, int i, int len,
                      const BrdLexTable *t)
{
    int j = i + 1;
    while (j < len && is_ident_char(s[j], t)) j++;
    return j;
}

static int property_ahead(const uint8_t *s, int j, int len)
{
    while (j < len && is_space(s[j])) j++;
    return j < len && s[j] == ':' && !(j + 1 < len && s[j + 1] == ':');
}

static int next_ident(const uint8_t *s, int j, int len,
                      const BrdLexTable *t)
{
    while (j < len && is_space(s[j])) j++;
    return j < len && is_ident_start(s[j], t);
}

static int regex_allowed(const uint8_t *s, int i)
{
    int k = i - 1;
    while (k >= 0 && is_space(s[k])) k--;
    if (k < 0) return 1;
    uint8_t c = s[k];
    if (strchr("=(,:[!&|?{};", (char)c)) return 1;
    if (c == '>' && k > 0 && s[k - 1] == '=') return 1;
    int b = k;
    while (b >= 0 && (is_alpha(s[b]) || is_digit(s[b]) || s[b] == '_'
                      || s[b] == '$'))
        b--;
    int n = k - b;
    if (n == 6 && memcmp(s + b + 1, "return", 6) == 0) return 1;
    if (n == 4 && memcmp(s + b + 1, "case", 4) == 0) return 1;
    if (n == 6 && memcmp(s + b + 1, "typeof", 6) == 0) return 1;
    return 0;
}

static int kw_lookup(const BrdLexTable *t, const uint8_t *s, int len)
{
    if (!t->keywords || len <= 0) return 0;
    int icase = (t->flags & BRD_LEX_F_ICASE) != 0;
    uint32_t h = 2166136261u;
    for (int i = 0; i < len; i++) {
        uint8_t c = s[i];
        if (icase) c = to_lower(c);
        h = (h ^ c) * 16777619u;
    }
    uint32_t slot = h & t->keyword_mask;
    for (uint32_t probe = 0; probe <= t->keyword_mask; probe++) {
        const BrdLexKw *k = &t->keywords[slot];
        if (k->len == 0) return 0;
        if (k->len == len) {
            int eq = 1;
            for (int i = 0; i < len; i++) {
                uint8_t c = s[i];
                if (icase) c = to_lower(c);
                if ((uint8_t)k->s[i] != c) {
                    eq = 0;
                    break;
                }
            }
            if (eq) return k->kind;
        }
        slot = (slot + 1) & t->keyword_mask;
    }
    return 0;
}

static int is_tag_char(uint8_t c)
{
    return is_alpha(c) || is_digit(c) || c == '-' || c == '_' || c == ':'
        || c == '.';
}

static int fence_at(const uint8_t *s, int i, int len)
{
    if (i + 3 > len) return 0;
    uint8_t c = s[i];
    if (c != '`' && c != '~') return 0;
    return s[i + 1] == c && s[i + 2] == c;
}

static int fence_kind(const uint8_t *s, int len)
{
    int i = 0;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    int j = i;
    while (j < len && (is_alpha(s[j]) || is_digit(s[j]) || s[j] == '-'
                       || s[j] == '+' || s[j] == '#'))
        j++;
    int n = j - i;
    if (n <= 0) return FENCE_NONE;
    char buf[16];
    if (n > 15) n = 15;
    for (int k = 0; k < n; k++) buf[k] = (char)to_lower(s[i + k]);
    buf[n] = 0;
    if (!strcmp(buf, "json") || !strcmp(buf, "jsonc")) return FENCE_JSON;
    if (!strcmp(buf, "js") || !strcmp(buf, "javascript")) return FENCE_JS;
    if (!strcmp(buf, "ts") || !strcmp(buf, "typescript")) return FENCE_TS;
    return FENCE_NONE;
}

static const BrdLexTable *fence_table(int kind)
{
    switch (kind) {
    case FENCE_JSON: return brd_lex_tables[BRD_LANG_JSON];
    case FENCE_JS:   return brd_lex_tables[BRD_LANG_JS];
    case FENCE_TS:   return brd_lex_tables[BRD_LANG_TS];
    default:         return NULL;
    }
}

static int md_list_marker(const uint8_t *s, int i, int len)
{
    if (i < len && (s[i] == '-' || s[i] == '*' || s[i] == '+')
        && i + 1 < len && (s[i + 1] == ' ' || s[i + 1] == '\t'))
        return 1;
    if (i < len && is_digit(s[i])) {
        int j = i;
        while (j < len && is_digit(s[j])) j++;
        if (j < len && (s[j] == '.' || s[j] == ')') && j + 1 < len
            && (s[j + 1] == ' ' || s[j + 1] == '\t'))
            return 1;
    }
    return 0;
}

static int md_is_table_sep(const uint8_t *s, int i, int len)
{
    int pipes = 0, dashes = 0;
    for (int k = i; k < len; k++) {
        if (s[k] == '|') pipes++;
        else if (s[k] == '-') dashes++;
        else if (s[k] != ' ' && s[k] != '\t' && s[k] != ':') return 0;
    }
    return pipes > 0 && dashes > 0;
}

static int md_link_end(const uint8_t *s, int i, int len)
{
    int j = i + 1;
    int depth = 0;
    while (j < len) {
        if (s[j] == '\\') {
            j += 2;
            continue;
        }
        if (s[j] == '[') depth++;
        else if (s[j] == ']') {
            if (depth == 0) break;
            depth--;
        }
        j++;
    }
    if (j >= len) return -1;
    int close = j++;
    if (j < len && s[j] == '(') {
        int k = j + 1;
        while (k < len && s[k] != ')') k++;
        if (k < len) return k + 1;
    }
    if (j < len && s[j] == '[') {
        int k = j + 1;
        while (k < len && s[k] != ']') k++;
        if (k < len) return k + 1;
    }
    if (i + 1 < len && s[i + 1] == '^') return close + 1;
    return -1;
}

static void scan_line(const BrdLexTable *t, uint8_t *state,
                      const uint8_t *s, int len, EmitCtx *e);

static void scan_md(const BrdLexTable *t, uint8_t *state,
                    const uint8_t *s, int len, EmitCtx *e)
{
    (void)t;
    int in_fence = (*state & LS_FENCE) != 0;
    int md_table = (*state & LS_TABLE) != 0;
    int fence_block = (*state & LS_FENCE_BLOCK) != 0;
    int fkind = (int)((*state & LS_FENCE_MASK) >> LS_FENCE_SHIFT);

    int i = 0;
    while (i < len && i < 3 && s[i] == ' ') i++;

    if (in_fence) {
        if (fence_at(s, i, len)) {
            emit(e, 0, len, BRD_LEX_K_MARKUP);
            clear_bits(state, LS_FENCE | LS_FENCE_BLOCK | LS_FENCE_MASK);
            return;
        }
        const BrdLexTable *ft = fence_table(fkind);
        if (ft) {
            uint8_t inner = fence_block ? LS_BLOCK : 0;
            scan_line(ft, &inner, s, len, e);
            if (inner & LS_BLOCK) *state |= LS_FENCE_BLOCK;
            else clear_bits(state, LS_FENCE_BLOCK);
        } else {
            emit(e, 0, len, BRD_LEX_K_MARKUP);
        }
        return;
    }

    if (fence_at(s, i, len)) {
        emit(e, 0, len, BRD_LEX_K_MARKUP);
        *state |= LS_FENCE;
        clear_bits(state, LS_FENCE_BLOCK | LS_FENCE_MASK);
        *state |= (uint8_t)(fence_kind(s + i + 3, len - i - 3)
                            << LS_FENCE_SHIFT);
        return;
    }

    if (i < len && s[i] == '#') {
        int j = i;
        while (j < len && s[j] == '#') j++;
        if (j < len && (s[j] == ' ' || s[j] == '\t')) {
            emit(e, 0, len, BRD_LEX_K_MARKUP);
            return;
        }
    }

    if (i < len && s[i] == '>') {
        emit(e, 0, len, BRD_LEX_K_MARKUP);
        return;
    }

    int j = i;
    while (j < len && s[j] == ' ') j++;
    if (md_list_marker(s, j, len)) {
        emit(e, 0, len, BRD_LEX_K_MARKUP);
        return;
    }

    if (md_table && (i >= len || s[i] != '|')) {
        clear_bits(state, LS_TABLE);
        md_table = 0;
    }
    if (i < len && s[i] == '|') {
        *state |= LS_TABLE;
        emit(e, 0, len, BRD_LEX_K_MARKUP);
        return;
    }
    if (md_is_table_sep(s, i, len)) {
        *state |= LS_TABLE;
        emit(e, 0, len, BRD_LEX_K_MARKUP);
        return;
    }

    if (i < len && s[i] == '[') {
        int k = i + 1;
        while (k < len && s[k] != ']') k++;
        if (k < len) {
            int m = k + 1;
            while (m < len && (s[m] == ' ' || s[m] == '\t')) m++;
            if (m < len && s[m] == ':') {
                emit(e, 0, len, BRD_LEX_K_MARKUP);
                return;
            }
        }
    }

    for (int k = i; k < len;) {
        if (s[k] == '\\') {
            k += 2;
            continue;
        }
        if (s[k] == '`') {
            int end = k + 1;
            while (end < len && s[end] != '`') end++;
            if (end < len) {
                emit(e, k, end + 1, BRD_LEX_K_MARKUP);
                k = end + 1;
            } else {
                k++;
            }
            continue;
        }
        if (s[k] == '[' || (s[k] == '!' && k + 1 < len && s[k + 1] == '[')) {
            int start = s[k] == '!' ? k + 1 : k;
            int end = md_link_end(s, start, len);
            if (end > 0) {
                emit(e, k, end, BRD_LEX_K_MARKUP);
                k = end;
                continue;
            }
        }
        if (s[k] == '*' || s[k] == '_' || s[k] == '~') {
            uint8_t c = s[k];
            int run = 1;
            while (k + run < len && s[k + run] == c) run++;
            int end = k + run;
            int found = -1;
            while (end < len) {
                if (s[end] == '\\') {
                    end += 2;
                    continue;
                }
                if (s[end] == c) {
                    int r = 1;
                    while (end + r < len && s[end + r] == c) r++;
                    if (r >= run) {
                        found = end;
                        break;
                    }
                    end += r;
                } else {
                    end++;
                }
            }
            if (found > k + run) {
                emit(e, k, found + run, BRD_LEX_K_MARKUP);
                k = found + run;
                continue;
            }
            k += run;
            continue;
        }
        k++;
    }
}

static void scan_markup(const BrdLexTable *t, uint8_t *state,
                        const uint8_t *s, int len, EmitCtx *e)
{
    int in_block = (*state & LS_BLOCK) != 0;
    int in_cdata = (*state & LS_CDATA) != 0;
    int i = 0;

    if (in_block) {
        int j = find_prefix(s, 0, len, t->block_close);
        if (j < 0) {
            emit(e, 0, len, BRD_LEX_K_COMMENT);
            return;
        }
        emit(e, 0, j + t->block_close->len, BRD_LEX_K_COMMENT);
        i = j + t->block_close->len;
        in_block = 0;
        clear_bits(state, LS_BLOCK);
    }
    if (in_cdata) {
        int j = i;
        while (j + 2 < len
               && !(s[j] == ']' && s[j + 1] == ']' && s[j + 2] == '>'))
            j++;
        if (j + 2 < len) {
            j += 3;
            emit(e, 0, j, BRD_LEX_K_STRING);
            i = j;
            in_cdata = 0;
            clear_bits(state, LS_CDATA);
        } else {
            emit(e, 0, len, BRD_LEX_K_STRING);
            return;
        }
    }
    while (i < len) {
        if (s[i] == '<' && i + 3 < len && memcmp(s + i, "<!--", 4) == 0) {
            int j = find_prefix(s, i + 4, len, t->block_close);
            if (j < 0) {
                emit(e, i, len, BRD_LEX_K_COMMENT);
                *state |= LS_BLOCK;
                in_block = 1;
                return;
            }
            emit(e, i, j + t->block_close->len, BRD_LEX_K_COMMENT);
            i = j + t->block_close->len;
            continue;
        }
        if (s[i] == '<' && i + 8 < len
            && memcmp(s + i, "<![CDATA[", 9) == 0) {
            int j = i + 9;
            while (j + 2 < len
                   && !(s[j] == ']' && s[j + 1] == ']' && s[j + 2] == '>'))
                j++;
            if (j + 2 < len) {
                j += 3;
                emit(e, i, j, BRD_LEX_K_STRING);
                i = j;
            } else {
                emit(e, i, len, BRD_LEX_K_STRING);
                *state |= LS_CDATA;
                in_cdata = 1;
                return;
            }
            continue;
        }
        if (s[i] == '<' && i + 1 < len && s[i + 1] == '?') {
            int j = i + 2;
            while (j + 1 < len && !(s[j] == '?' && s[j + 1] == '>')) j++;
            j = (j + 1 < len) ? j + 2 : len;
            emit(e, i, j, BRD_LEX_K_TAG);
            i = j;
            continue;
        }
        if (s[i] == '<' && i + 1 < len && s[i + 1] == '!') {
            int j = i + 2;
            while (j < len && s[j] != '>') j++;
            j = (j < len) ? j + 1 : len;
            emit(e, i, j, BRD_LEX_K_TAG);
            i = j;
            continue;
        }
        if (s[i] == '<' && i + 1 < len
            && (s[i + 1] == '/' || is_alpha(s[i + 1]))) {
            int j = i;
            emit(e, j, j + 1, BRD_LEX_K_PUNCT);
            j++;
            if (j < len && s[j] == '/') {
                emit(e, j, j + 1, BRD_LEX_K_PUNCT);
                j++;
            }
            int ns = j;
            while (j < len && is_tag_char(s[j])) j++;
            if (j > ns) emit(e, ns, j, BRD_LEX_K_TAG);
            while (j < len && s[j] != '>') {
                if (is_space(s[j])) {
                    j++;
                    continue;
                }
                if (s[j] == '/') {
                    emit(e, j, j + 1, BRD_LEX_K_PUNCT);
                    j++;
                    continue;
                }
                if (s[j] == '=') {
                    emit(e, j, j + 1, BRD_LEX_K_PUNCT);
                    j++;
                    continue;
                }
                if (quote_ok(t, s[j])) {
                    int end = scan_string(s, j, len, s[j]);
                    if (end < 0) {
                        emit(e, j, len, BRD_LEX_K_STRING);
                        return;
                    }
                    emit(e, j, end, BRD_LEX_K_STRING);
                    j = end;
                    continue;
                }
                if (is_tag_char(s[j])) {
                    int end = j;
                    while (end < len && is_tag_char(s[end])) end++;
                    emit(e, j, end, BRD_LEX_K_ATTR);
                    j = end;
                    continue;
                }
                j++;
            }
            if (j < len && s[j] == '>') {
                emit(e, j, j + 1, BRD_LEX_K_PUNCT);
                j++;
            }
            i = j;
            continue;
        }
        if (s[i] == '&') {
            int j = i + 1;
            while (j < len && j - i < 12 && s[j] != ';' && !is_space(s[j]))
                j++;
            if (j < len && s[j] == ';') {
                emit(e, i, j + 1, BRD_LEX_K_CONST);
                i = j + 1;
                continue;
            }
        }
        i++;
    }
}

static void scan_ini(const BrdLexTable *t, const uint8_t *s, int len,
                     EmitCtx *e)
{
    int i = 0;
    while (i < len && is_space(s[i])) i++;
    if (i < len && (s[i] == ';' || s[i] == '#')) {
        emit(e, i, len, BRD_LEX_K_COMMENT);
        return;
    }
    if (i < len && s[i] == '[') {
        int j = i + 1;
        while (j < len && s[j] != ']') j++;
        i = (j < len) ? j + 1 : len;
    }
    int eq = -1;
    for (int k = i; k < len; k++) {
        if (s[k] == '=') {
            eq = k;
            break;
        }
        if (s[k] == ';' || s[k] == '#') break;
    }
    if (eq > i) {
        int ks = i, ke = eq;
        while (ks < ke && is_space(s[ks])) ks++;
        while (ke > ks && is_space(s[ke - 1])) ke--;
        if (ke > ks) emit(e, ks, ke, BRD_LEX_K_KEYWORD);
        emit(e, eq, eq + 1, BRD_LEX_K_PUNCT);
        i = eq + 1;
    }
    for (int k = i; k < len;) {
        if (s[k] == ';' || s[k] == '#') {
            emit(e, k, len, BRD_LEX_K_COMMENT);
            return;
        }
        if (quote_ok(t, s[k])) {
            int end = scan_string(s, k, len, s[k]);
            if (end < 0) {
                emit(e, k, len, BRD_LEX_K_STRING);
                return;
            }
            emit(e, k, end, BRD_LEX_K_STRING);
            k = end;
            continue;
        }
        k++;
    }
}

static int starts_with_icase(const uint8_t *s, int len, int i, const char *p,
                             int plen)
{
    if (i + plen > len) return 0;
    for (int k = 0; k < plen; k++)
        if (to_lower(s[i + k]) != (uint8_t)p[k]) return 0;
    return 1;
}

static void scan_bat(const BrdLexTable *t, const uint8_t *s, int len,
                     EmitCtx *e)
{
    int i = 0;
    while (i < len && is_space(s[i])) i++;
    if (i < len && s[i] == '@') i++;
    if (i < len && s[i] == ':' && i + 1 < len && s[i + 1] == ':') {
        emit(e, i, len, BRD_LEX_K_COMMENT);
        return;
    }
    if (starts_with_icase(s, len, i, "rem", 3)
        && (i + 3 == len || is_space(s[i + 3]))) {
        emit(e, i, len, BRD_LEX_K_COMMENT);
        return;
    }
    if (i < len && is_ident_start(s[i], t)) {
        int j = scan_ident(s, i, len, t);
        int kind = kw_lookup(t, s + i, j - i);
        emit(e, i, j, kind ? kind : BRD_LEX_K_KEYWORD);
        i = j;
    }
    while (i < len) {
        uint8_t c = s[i];
        if (c == '"') {
            int end = scan_string(s, i, len, c);
            if (end < 0) {
                emit(e, i, len, BRD_LEX_K_STRING);
                return;
            }
            emit(e, i, end, BRD_LEX_K_STRING);
            i = end;
            continue;
        }
        if (c == '%' || c == '!') {
            int j = i + 1;
            while (j < len && s[j] != c) j++;
            if (j < len) {
                emit(e, i, j + 1, BRD_LEX_K_VARIABLE);
                i = j + 1;
                continue;
            }
        }
        i++;
    }
}

static void scan_csv(const uint8_t *s, int len, EmitCtx *e)
{
    int i = 0;
    while (i < len) {
        if (s[i] == '"') {
            int j = i + 1;
            int end = -1;
            while (j < len) {
                if (s[j] == '"') {
                    if (j + 1 < len && s[j + 1] == '"') {
                        j += 2;
                        continue;
                    }
                    end = j + 1;
                    break;
                }
                j++;
            }
            if (end < 0) {
                emit(e, i, len, BRD_LEX_K_STRING);
                return;
            }
            emit(e, i, end, BRD_LEX_K_STRING);
            i = end;
            continue;
        }
        if (is_digit(s[i])
            || (s[i] == '.' && i + 1 < len && is_digit(s[i + 1]))) {
            int j = scan_number(s, i, len, 0);
            emit(e, i, j, BRD_LEX_K_NUMBER);
            i = j;
            continue;
        }
        i++;
    }
}

static void scan_base(const BrdLexTable *t, uint8_t *state,
                      const uint8_t *s, int len, EmitCtx *e)
{
    int in_block = (*state & LS_BLOCK) != 0;
    int i = 0;
    int expect_fn = 0, expect_type = 0, expect_var = 0;
    int plain_like = t->mode == BRD_LEX_MODE_PLAIN
        || t->mode == BRD_LEX_MODE_CS || t->mode == BRD_LEX_MODE_PS
        || t->mode == BRD_LEX_MODE_PHP;

    if (in_block) {
        int j = find_prefix(s, 0, len, t->block_close);
        if (j < 0) {
            emit(e, 0, len, BRD_LEX_K_COMMENT);
            return;
        }
        emit(e, 0, j + t->block_close->len, BRD_LEX_K_COMMENT);
        i = j + t->block_close->len;
        clear_bits(state, LS_BLOCK);
        in_block = 0;
    }

    while (i < len) {
        uint8_t c = s[i];
        if (is_space(c)) {
            i++;
            continue;
        }

        int line_comment = 0;
        if (t->mode == BRD_LEX_MODE_CS && c == '#') {
            emit(e, i, len, BRD_LEX_K_PREPROC);
            return;
        }
        for (int k = 0; k < t->line_comment_count; k++) {
            if (starts_with(s, len, i, &t->line_comments[k])) {
                line_comment = 1;
                break;
            }
        }
        if (line_comment) {
            emit(e, i, len, BRD_LEX_K_COMMENT);
            return;
        }

        if (t->block_open && starts_with(s, len, i, t->block_open)) {
            int from = i + t->block_open->len;
            int j = find_prefix(s, from, len, t->block_close);
            if (j < 0) {
                emit(e, i, len, BRD_LEX_K_COMMENT);
                *state |= LS_BLOCK;
                in_block = 1;
                return;
            }
            emit(e, i, j + t->block_close->len, BRD_LEX_K_COMMENT);
            i = j + t->block_close->len;
            continue;
        }

        if (t->mode == BRD_LEX_MODE_CS && (c == '@' || c == '$')) {
            int p = i;
            while (p < len && (s[p] == '@' || s[p] == '$')) p++;
            if (p < len && s[p] == '"') {
                int j = p + 1;
                int end = -1;
                while (j < len) {
                    if (s[j] == '"') {
                        if (j + 1 < len && s[j + 1] == '"') {
                            j += 2;
                            continue;
                        }
                        end = j + 1;
                        break;
                    }
                    j++;
                }
                if (end < 0) {
                    emit(e, i, len, BRD_LEX_K_STRING);
                    return;
                }
                emit(e, i, end, BRD_LEX_K_STRING);
                i = end;
                continue;
            }
        }

        if (quote_ok(t, c)) {
            int j = scan_string(s, i, len, c);
            if (j < 0) {
                emit(e, i, len, BRD_LEX_K_STRING);
                return;
            }
            int kind = BRD_LEX_K_STRING;
            if (t->mode == BRD_LEX_MODE_JSON) {
                int k = j;
                while (k < len && is_space(s[k])) k++;
                if (k < len && s[k] == ':') kind = BRD_LEX_K_TYPE;
            }
            emit(e, i, j, kind);
            i = j;
            continue;
        }

        if (is_digit(c) || (c == '.' && i + 1 < len && is_digit(s[i + 1]))) {
            int j = scan_number(s, i, len, t->mode == BRD_LEX_MODE_CSS);
            if (t->mode == BRD_LEX_MODE_CS) {
                while (j < len && j - i < 24
                       && strchr("fFdDmMuUlL", (char)s[j]))
                    j++;
            }
            emit(e, i, j, BRD_LEX_K_NUMBER);
            i = j;
            continue;
        }

        if (t->mode == BRD_LEX_MODE_CSS && c == '#') {
            int j = i + 1;
            while (j < len && is_hex(s[j])) j++;
            int cnt = j - i - 1;
            if (cnt == 3 || cnt == 4 || cnt == 6 || cnt == 8) {
                emit(e, i, j, BRD_LEX_K_CONST);
                i = j;
                continue;
            }
        }

        if (c == '/' && (strcmp(t->name, "JS") == 0
                         || strcmp(t->name, "TS") == 0)
            && regex_allowed(s, i)) {
            int j = i + 1;
            int end = -1;
            while (j < len) {
                if (s[j] == '\\') {
                    j += 2;
                    continue;
                }
                if (s[j] == '/') {
                    end = j + 1;
                    break;
                }
                j++;
            }
            if (end > 0) {
                while (end < len && is_alpha(s[end])) end++;
                emit(e, i, end, BRD_LEX_K_STRING);
                i = end;
                continue;
            }
        }

        if (c == '$' && (t->mode == BRD_LEX_MODE_PS
                         || t->mode == BRD_LEX_MODE_PHP)) {
            int j = i + 1;
            while (j < len && is_ident_char(s[j], t)) j++;
            if (j > i + 1) {
                int kind = 0;
                if (t->mode == BRD_LEX_MODE_PS)
                    kind = kw_lookup(t, s + i + 1, j - i - 1);
                emit(e, i, j, kind == BRD_LEX_K_CONST ? BRD_LEX_K_CONST
                                                     : BRD_LEX_K_VARIABLE);
                i = j;
                continue;
            }
        }

        if (is_ident_start(c, t)) {
            int j = scan_ident(s, i, len, t);
            int kind = kw_lookup(t, s + i, j - i);
            int after = j;
            while (after < len && is_space(s[after])) after++;
            int is_call = after < len && s[after] == '(';
            int is_dot = after < len && s[after] == '.';
            if (kind) {
                emit(e, i, j, kind);
                if (plain_like && kind == BRD_LEX_K_KEYWORD
                    && next_ident(s, j, len, t)) {
                    int wl = j - i;
                    if (wl == 8 && memcmp(s + i, "function", 8) == 0)
                        expect_fn = 1;
                    else if ((wl == 5 && memcmp(s + i, "class", 5) == 0)
                             || (wl == 9
                                 && memcmp(s + i, "interface", 9) == 0)
                             || (wl == 4 && memcmp(s + i, "type", 4) == 0)
                             || (wl == 4 && memcmp(s + i, "enum", 4) == 0)
                             || (wl == 6 && memcmp(s + i, "struct", 6) == 0)
                             || (wl == 6 && memcmp(s + i, "record", 6) == 0)
                             || (wl == 5 && memcmp(s + i, "trait", 5) == 0))
                        expect_type = 1;
                    else if ((wl == 5 && memcmp(s + i, "const", 5) == 0)
                             || (wl == 3 && memcmp(s + i, "let", 3) == 0)
                             || (wl == 3 && memcmp(s + i, "var", 3) == 0))
                        expect_var = 1;
                    else if (t->mode == BRD_LEX_MODE_CS
                             && ((wl == 9
                                  && memcmp(s + i, "namespace", 9) == 0)
                                 || (wl == 5
                                     && memcmp(s + i, "using", 5) == 0)
                                 || (wl == 3
                                     && memcmp(s + i, "new", 3) == 0)))
                        expect_type = 1;
                }
                if (t->mode == BRD_LEX_MODE_CS && kind == BRD_LEX_K_TYPE
                    && next_ident(s, j, len, t))
                    expect_var = 1;
            } else if (plain_like && expect_fn) {
                emit(e, i, j, BRD_LEX_K_FUNCTION);
                expect_fn = 0;
            } else if (plain_like && expect_type) {
                emit(e, i, j, BRD_LEX_K_TYPE);
                expect_type = 0;
            } else if (t->mode == BRD_LEX_MODE_CS && is_call) {
                emit(e, i, j, BRD_LEX_K_FUNCTION);
            } else if (plain_like && expect_var) {
                emit(e, i, j, BRD_LEX_K_VARIABLE);
                expect_var = 0;
            } else if (plain_like && is_dot) {
                emit(e, i, j, BRD_LEX_K_VARIABLE);
            } else if (t->mode == BRD_LEX_MODE_PS && j - i > 2
                       && memchr(s + i, '-', (size_t)(j - i))) {
                emit(e, i, j, BRD_LEX_K_FUNCTION);
            } else if (t->mode == BRD_LEX_MODE_CSS
                       && property_ahead(s, j, len)) {
                emit(e, i, j, BRD_LEX_K_TYPE);
            }
            i = j;
            continue;
        }

        i++;
    }
    (void)in_block;
}

static void scan_line(const BrdLexTable *t, uint8_t *state,
                      const uint8_t *s, int len, EmitCtx *e)
{
    switch (t->mode) {
    case BRD_LEX_MODE_MD:
        scan_md(t, state, s, len, e);
        break;
    case BRD_LEX_MODE_HTML:
    case BRD_LEX_MODE_XML:
        scan_markup(t, state, s, len, e);
        break;
    case BRD_LEX_MODE_INI:
        scan_ini(t, s, len, e);
        break;
    case BRD_LEX_MODE_BAT:
        scan_bat(t, s, len, e);
        break;
    case BRD_LEX_MODE_CSV:
        scan_csv(s, len, e);
        break;
    default:
        scan_base(t, state, s, len, e);
        break;
    }
}

static bool ensure_state_cap(BrdLex *l, uint32_t need)
{
    if (need <= l->state_cap) return true;
    uint32_t cap = l->state_cap ? l->state_cap : 64;
    while (cap < need) {
        if (cap > UINT32_MAX / 2u) {
            cap = need;
            break;
        }
        cap *= 2u;
    }
    uint8_t *p = (uint8_t *)realloc(l->state, cap);
    if (!p) return false;
    memset(p + l->state_cap, 0, cap - l->state_cap);
    l->state = p;
    l->state_cap = cap;
    return true;
}

static bool ensure_span_cap(BrdLex *l, uint32_t need)
{
    if (need <= l->span_cap) return true;
    uint32_t cap = l->span_cap ? l->span_cap : 64;
    while (cap < need) {
        if (cap > UINT32_MAX / 2u) {
            cap = need;
            break;
        }
        cap *= 2u;
    }
    BrdLexSpan *p = (BrdLexSpan *)realloc(l->spans,
                                          (size_t)cap * sizeof(*p));
    if (!p) return false;
    l->spans = p;
    l->span_cap = cap;
    return true;
}

static void reset_states(BrdLex *l, uint32_t version)
{
    l->state_version = version;
    l->state_valid_to = 0;
    l->cache_row = UINT32_MAX;
    l->cache_version = 0;
    l->cache_gen = 0;
    l->cache_tier = 0;
    l->span_count = 0;
}

static bool ensure_states(BrdDoc *doc, int row)
{
    BrdLex *l = doc->lex;
    if (l->state_version != doc->content_version)
        reset_states(l, doc->content_version);

    uint32_t need = (uint32_t)doc->line_count + 1u;
    if (!ensure_state_cap(l, need)) return false;
    if (l->state_valid_to == 0) {
        l->state[0] = 0;
        l->state_valid_to = 1;
    }

    uint32_t r = (uint32_t)row;
    if (r > l->state_valid_to
        && r - l->state_valid_to > BRD_LEX_STATE_SCAN_MAX) {
        l->state[r] = 0;
        l->state_valid_to = r + 1u;
        return true;
    }

    while (l->state_valid_to < r) {
        uint32_t at = l->state_valid_to;
        BrdLineBytes lb = brd_doc_line_bytes(doc, (int)at);
        uint8_t st = l->state[at];
        EmitCtx e = { NULL, 0, 0, 0, 0 };
        scan_line(l->table, &st, lb.ptr, (int)lb.len, &e);
        l->state[at + 1u] = st;
        l->state_valid_to = at + 1u;
    }
    return true;
}

static void a_release(BrdLex *l)
{
    brd_lex_vm_free(l->a_vm);
    brd_lex_vm_stacks_free(l->a_st);
    free(l->a_buf);
    l->a_g = NULL;
    l->a_vm = NULL;
    l->a_st = NULL;
    l->a_buf = NULL;
    l->a_buf_cap = 0;
    l->a_scan_stack = 0;
    l->a_old_valid_to = 0;
    l->a_next_row = 0;
    l->a_converge_max = 0;
    l->a_converge = false;
    l->a_pad_rows = 0;
    l->a_oom = false;
}

static bool a_buf_ensure(BrdLex *l, uint32_t need)
{
    if (need <= l->a_buf_cap) return true;
    uint32_t cap = l->a_buf_cap ? l->a_buf_cap : 256;
    while (cap < need) cap *= 2;
    uint8_t *p = (uint8_t *)realloc(l->a_buf, cap);
    if (!p) return false;
    l->a_buf = p;
    l->a_buf_cap = cap;
    return true;
}

static int a_eol_bytes(BrdEol e, uint8_t out[2])
{
    switch (e) {
    case BRD_EOL_LF:
        out[0] = '\n';
        return 1;
    case BRD_EOL_CR:
        out[0] = '\r';
        return 1;
    case BRD_EOL_CRLF:
        out[0] = '\r';
        out[1] = '\n';
        return 2;
    default:
        return 0;
    }
}

static void reset_doc_watermark(BrdDoc *doc)
{
    doc->lex_valid_to = 0;
    doc->lex_scan_active = false;
    doc->lex_scan_row = 0;
    doc->lex_scan_version = doc->content_version;
}

static void a_disable(BrdDoc *doc, BrdLexAttachResult reason)
{
    if (!doc) return;
    brd_lex_free(doc->lex);
    doc->lex = NULL;
    for (int r = 0; r < doc->line_count; r++)
        brd_doc_line(doc, r)->pad = 0;
    reset_doc_watermark(doc);
    doc->lex_off = (uint8_t)reason;
    doc->lex_gen++;
}

static bool doc_over_cap(BrdDoc *doc)
{
    if (!doc || !doc->lex) return false;
    if ((uint64_t)doc->text_bytes + BRD_LEX_DOC_SLACK > (uint64_t)g_lex_doc_max)
        return brd_doc_text_bytes(doc) > (uint64_t)g_lex_doc_max;
    return false;
}

bool brd_lex_doc_cap_check(BrdDoc *doc)
{
    if (!doc || !doc->lex) return true;
    if (brd_doc_text_bytes(doc) <= (uint64_t)g_lex_doc_max) return true;
    a_disable(doc, BRD_LEX_ATTACH_TOO_LARGE);
    return false;
}

BrdLexAttachResult brd_lex_off_reason(const BrdDoc *doc)
{
    return doc ? (BrdLexAttachResult)doc->lex_off : BRD_LEX_ATTACH_OK;
}

void brd_lex_debug_set_doc_max(uint32_t bytes)
{
    g_lex_doc_max = bytes ? bytes : BRD_LEX_DOC_MAX;
}

void brd_lex_debug_set_cap_limit(BrdDoc *doc, uint32_t limit)
{
#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
    if (doc && doc->lex && doc->lex->a_vm)
        brd_lex_vm_debug_set_cap_limit(doc->lex->a_vm, limit);
#else
    (void)doc;
    (void)limit;
#endif
}

BrdLexAttachResult brd_lex_attach_ex(BrdDoc *doc, BrdLang lang)
{
    if (!doc) return BRD_LEX_ATTACH_NO_TABLE;
    doc->lex_gen++;

    if (lang == BRD_LANG_NONE) {
        brd_lex_free(doc->lex);
        doc->lex = NULL;
        reset_doc_watermark(doc);
        doc->lex_off = BRD_LEX_ATTACH_OK;
        return BRD_LEX_ATTACH_OK;
    }
    if (lang >= BRD_LANG_COUNT) return BRD_LEX_ATTACH_NO_TABLE;
    const BrdLexTable *table = brd_lex_tables[lang];
    if (!table) return BRD_LEX_ATTACH_NO_TABLE;

    if (brd_doc_text_bytes(doc) > (uint64_t)g_lex_doc_max) {
        a_disable(doc, BRD_LEX_ATTACH_TOO_LARGE);
        return BRD_LEX_ATTACH_TOO_LARGE;
    }

    BrdLex *l = doc->lex;
    if (!l) {
        l = (BrdLex *)calloc(1, sizeof(*l));
        if (!l) return BRD_LEX_ATTACH_OOM;
        doc->lex = l;
    }
    a_release(l);
    l->lang = lang;
    l->table = table;
    reset_states(l, doc->content_version);
    reset_doc_watermark(doc);
    doc->lex_off = BRD_LEX_ATTACH_OK;

    l->a_g = brd_lex_vm_grammar(lang);
    if (l->a_g) {
        l->a_vm = brd_lex_vm_new(l->a_g);
        l->a_st = brd_lex_vm_stacks_new(l->a_g);
        if (!l->a_vm || !l->a_st) {
            a_release(l);
            l->a_oom = true;
        }
    }
    bool a_on = l->a_g && !l->a_oom;
    for (int r = 0; r < doc->line_count; r++)
        brd_doc_line(doc, r)->pad = a_on ? 0xFFFF : 0;
    if (a_on) {
        if (doc->line_count > 0) brd_doc_line(doc, 0)->pad = 0;
        doc->lex_valid_to = 1;
        l->a_scan_stack = 0;
        l->a_next_row = 0;
        l->a_old_valid_to = 1;
        l->a_pad_rows = (uint32_t)doc->line_count;
    }
    return BRD_LEX_ATTACH_OK;
}

bool brd_lex_attach(BrdDoc *doc, BrdLang lang)
{
    return brd_lex_attach_ex(doc, lang) == BRD_LEX_ATTACH_OK;
}

void brd_lex_detach(BrdDoc *doc)
{
    if (!doc) return;
    doc->lex_gen++;
    brd_lex_free(doc->lex);
    doc->lex = NULL;
    doc->lex_off = BRD_LEX_ATTACH_OK;
    reset_doc_watermark(doc);
}

void brd_lex_free(BrdLex *lex)
{
    if (!lex) return;
    a_release(lex);
    free(lex->state);
    free(lex->spans);
    free(lex->kind_map);
    free(lex);
}

uint32_t brd_lex_gen(const BrdDoc *doc)
{
    return doc ? doc->lex_gen : 0;
}

BrdLang brd_lex_lang(const BrdDoc *doc)
{
    return doc && doc->lex ? doc->lex->lang : BRD_LANG_NONE;
}

/* ── tier-A watermark and scan ────────────────────────────────────────── */

#define BRD_LEX_VM_RESCAN_ROWS 1024

/* A mutation that bypassed brd_doc_touch_content() leaves the scan
 * snapshot describing an older content_version. Resume from the trusted
 * watermark instead of trusting a_next_row/a_scan_stack (O4 guard). */
static void a_version_guard(BrdDoc *doc)
{
    if (doc->lex_scan_version == doc->content_version) return;
    BrdLex *l = doc->lex;
    if (!l || !l->a_vm) {
        doc->lex_scan_version = doc->content_version;
        return;
    }
    uint32_t v = doc->lex_valid_to;
    if (v > (uint32_t)doc->line_count) v = (uint32_t)doc->line_count;
    uint16_t stack = 0;
    if (v < (uint32_t)doc->line_count) {
        stack = brd_doc_line(doc, (int)v)->pad;
        if (stack == 0xFFFF) stack = 0;
    }
    l->a_next_row = (int)v;
    l->a_scan_stack = stack;
    l->a_old_valid_to = v;
    l->a_converge = false;
    l->a_converge_max = 0;
    doc->lex_scan_active = false;
    doc->lex_scan_row = (int)v;
    doc->lex_scan_version = doc->content_version;
}

void brd_lex_note_content_change_range(BrdDoc *doc, int min_row, int max_row)
{
    if (!doc) return;
    if (doc_over_cap(doc)) {
        a_disable(doc, BRD_LEX_ATTACH_TOO_LARGE);
        return;
    }
    if (min_row < 0) min_row = 0;
    if (max_row < min_row) max_row = min_row;

    BrdLex *l = doc->lex;
    uint32_t old = doc->lex_valid_to;
    if (l && l->a_vm && (uint32_t)min_row < old) {
        uint32_t ss = 0;
        if (min_row > 0) ss = brd_doc_line(doc, min_row)->pad;
        if (ss == 0xFFFF) {
            ss = 0;
            old = 0;
        }
        l->a_scan_stack = ss;
        l->a_next_row = min_row;
        l->a_old_valid_to = old;
        l->a_converge_max = max_row;
        l->a_converge = !l->a_oom && old > 0
                     && doc->line_count == (int)l->a_pad_rows;
        doc->lex_valid_to = (uint32_t)min_row;
    }
    if ((uint32_t)min_row < doc->lex_valid_to)
        doc->lex_valid_to = (uint32_t)min_row;
    doc->lex_scan_active = false;
    doc->lex_scan_row = (int)doc->lex_valid_to;
    doc->lex_scan_version = doc->content_version;
}

void brd_lex_note_content_change(BrdDoc *doc, int min_row)
{
    brd_lex_note_content_change_range(doc, min_row, min_row);
}

static bool a_scan_rows(BrdDoc *doc, int target_row, uint32_t byte_budget,
                        int row_cap, bool *out_progress)
{
    BrdLex *l = doc->lex;
    if (out_progress) *out_progress = false;
    if (!l || !l->a_vm || !l->a_st || l->a_oom) return true;

    bool progress = false;
    uint32_t budget = byte_budget;
    int rows = 0;
    int line_count = doc->line_count;
    while (l->a_next_row < line_count
           && (target_row < 0 || l->a_next_row <= target_row)
           && rows < row_cap
           && (rows == 0 || budget > 0)) {
        int row = l->a_next_row;
        BrdLineBytes lb = brd_doc_line_bytes(doc, row);
        uint32_t len = lb.len;
        if (len > BRD_LEX_LINE_MAX) {
            /* Too long for tier A: the row is rendered by tier B and the
             * context stack carries through unchanged (an approximation
             * documented in lex_a_scheduler.md). */
            uint16_t st = (uint16_t)l->a_scan_stack;
            if (st == 0xFFFF) {
                l->a_oom = true;
                break;
            }
            brd_doc_line(doc, row)->pad = st;
            if (row + 1 < line_count)
                brd_doc_line(doc, row + 1)->pad = st;
            l->a_scan_stack = st;
            l->a_next_row = row + 1;
            uint32_t nv = (uint32_t)(row + 2 <= line_count ? row + 2
                                                            : line_count);
            if (doc->lex_valid_to < nv) doc->lex_valid_to = nv;
            l->a_converge = false;
            progress = true;
            rows++;
            continue;
        }
        uint8_t eol[2];
        int elen = a_eol_bytes((BrdEol)brd_doc_line(doc, row)->eol, eol);
        uint32_t total = len + (uint32_t)elen;
        if (total == 0) {
            /* An empty last row has nothing to scan and no buffer to borrow;
             * an empty scan_row would be reported as a VM failure. */
            uint16_t st = (uint16_t)l->a_scan_stack;
            if (st == 0xFFFF) {
                l->a_oom = true;
                break;
            }
            brd_doc_line(doc, row)->pad = st;
            if (row + 1 < line_count)
                brd_doc_line(doc, row + 1)->pad = st;
            l->a_next_row = row + 1;
            uint32_t nv = (uint32_t)(row + 2 <= line_count ? row + 2
                                                            : line_count);
            if (doc->lex_valid_to < nv) doc->lex_valid_to = nv;
            progress = true;
            rows++;
            continue;
        }
        if (!a_buf_ensure(l, total)) {
            l->a_oom = true;
            break;
        }
        if (len && lb.ptr) memcpy(l->a_buf, lb.ptr, len);
        if (elen) memcpy(l->a_buf + len, eol, (size_t)elen);

        uint32_t start = l->a_scan_stack;
        if (start == 0xFFFF) {
            l->a_oom = true;
            break;
        }
        uint16_t old_next = 0xFFFF;
        if (l->a_converge && row + 1 > l->a_converge_max
            && (uint32_t)(row + 1) < l->a_old_valid_to
            && (uint32_t)(row + 1) < (uint32_t)line_count)
            old_next = brd_doc_line(doc, row + 1)->pad;

        uint32_t end = 0;
        bool overflow = false;
        int n = brd_lex_vm_scan_row(l->a_vm, l->a_st, start, l->a_buf, total,
                                   len, NULL, 0, &overflow, &end);
        if (n < 0) {
            l->a_oom = true;
            doc->lex_valid_to = 0;
            l->a_scan_stack = 0;
            l->a_next_row = 0;
            /* The row caches may still hold A spans from before the failure. */
            doc->lex_gen++;
            break;
        }
        brd_doc_line(doc, row)->pad = (uint16_t)start;
        if (row + 1 < line_count)
            brd_doc_line(doc, row + 1)->pad = (uint16_t)end;
        l->a_scan_stack = end;
        l->a_next_row = row + 1;
        uint32_t nv = (uint32_t)(row + 2 <= line_count ? row + 2
                                                        : line_count);
        if (doc->lex_valid_to < nv) doc->lex_valid_to = nv;
        progress = true;
        rows++;
        if (budget > total) budget -= total;
        else budget = 0;

        if (l->a_converge
            && row + 1 > l->a_converge_max
            && old_next != 0xFFFF && old_next == (uint16_t)end) {
            uint32_t old = l->a_old_valid_to;
            l->a_converge = false;
            if (old <= (uint32_t)line_count) {
                if (old == (uint32_t)line_count) {
                    doc->lex_valid_to = old;
                    l->a_next_row = line_count;
                    break;
                }
                uint32_t at_old = brd_doc_line(doc, (int)old)->pad;
                if (at_old != 0xFFFF) {
                    doc->lex_valid_to = old;
                    l->a_next_row = (int)old;
                    l->a_scan_stack = at_old;
                    break;
                }
            }
        }
    }
    if (out_progress) *out_progress = progress;
    return l->a_next_row >= line_count;
}

bool brd_lex_scan_to(BrdDoc *doc, int target_row, uint32_t byte_budget)
{
    if (!doc) return true;
    BrdLex *l = doc->lex;
    if (!l || !l->a_vm || l->a_oom) {
        doc->lex_scan_active = false;
        return true;
    }
    a_version_guard(doc);

    bool progress = false;
    a_scan_rows(doc, target_row, byte_budget, INT_MAX, &progress);
    if (progress) {
        doc->lex_gen++;
        l->a_pad_rows = (uint32_t)doc->line_count;
    }
    int line_count = doc->line_count;
    bool reached = target_row < 0 ? l->a_next_row >= line_count
                                  : (l->a_next_row > target_row
                                     || l->a_next_row >= line_count);
    doc->lex_scan_active = l->a_next_row < line_count;
    doc->lex_scan_row = l->a_next_row;
    doc->lex_scan_version = doc->content_version;
    return reached;
}

bool brd_lex_scan_step(BrdDoc *doc, uint32_t byte_budget)
{
    return brd_lex_scan_to(doc, -1, byte_budget);
}

int brd_lex_scan_next_row(const BrdDoc *doc)
{
    if (!doc || !doc->lex) return doc ? doc->line_count : 0;
    return doc->lex->a_next_row;
}

bool brd_lex_scan_active(const BrdDoc *doc)
{
    return doc != NULL && doc->lex_scan_active;
}

bool brd_lex_scan_pending(const BrdDoc *doc)
{
    if (!doc || !doc->lex) return false;
    const BrdLex *l = doc->lex;
    if (!l->a_vm || l->a_oom) return false;
    return l->a_next_row < doc->line_count;
}

bool brd_lex_scan_failed(const BrdDoc *doc)
{
    return doc != NULL && doc->lex != NULL && doc->lex->a_oom;
}

uint32_t brd_lex_valid_to(const BrdDoc *doc)
{
    return doc ? doc->lex_valid_to : 0;
}

static bool a_cache_hit(BrdLex *l, BrdDoc *doc, int row, uint32_t len)
{
    return l->cache_version == doc->content_version
        && l->cache_gen == doc->lex_gen
        && l->cache_row == (uint32_t)row
        && l->cache_start == 0
        && l->cache_end == len
        && l->cache_tier == BRD_LEX_TIER_A;
}

static bool a_line_spans(BrdDoc *doc, int row, uint32_t len,
                         const BrdLexSpan **out, BrdLexTier *tier)
{
    BrdLex *l = doc->lex;
    if (!l || !l->a_vm || !l->a_st || l->a_oom) return false;
    if (len > BRD_LEX_LINE_MAX) return false;
    a_version_guard(doc);

    if ((uint32_t)row >= doc->lex_valid_to) {
        bool progress = false;
        a_scan_rows(doc, row, UINT32_MAX, BRD_LEX_VM_RESCAN_ROWS, &progress);
        if (progress) {
            doc->lex_gen++;
            l->a_pad_rows = (uint32_t)doc->line_count;
        }
        if ((uint32_t)row >= doc->lex_valid_to) return false;
    }
    if (a_cache_hit(l, doc, row, len)) {
        if (out) *out = l->spans;
        if (tier) *tier = BRD_LEX_TIER_A;
        return true;
    }
    uint32_t start = brd_doc_line(doc, row)->pad;
    if (start == 0xFFFF) return false;
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (lb.len != len || (len && !lb.ptr)) return false;
    uint8_t eol[2];
    int elen = a_eol_bytes((BrdEol)brd_doc_line(doc, row)->eol, eol);
    if (!a_buf_ensure(l, len + (uint32_t)elen)) {
        l->a_oom = true;
        return false;
    }
    if (len) memcpy(l->a_buf, lb.ptr, len);
    if (elen) memcpy(l->a_buf + len, eol, (size_t)elen);

    uint32_t need = len * 3u + 32u;
    if (!ensure_span_cap(l, need)) return false;
    bool overflow = false;
    uint32_t end = 0;
    int n = brd_lex_vm_scan_row(l->a_vm, l->a_st, start, l->a_buf,
                               len + (uint32_t)elen, len,
                               (BrdLexVmSpan *)l->spans,
                               l->span_cap, &overflow, &end);
    if (n < 0) return false;
    if (overflow) {
        need = len * 6u + 64u;
        if (!ensure_span_cap(l, need)) return false;
        overflow = false;
        n = brd_lex_vm_scan_row(l->a_vm, l->a_st, start, l->a_buf,
                               len + (uint32_t)elen, len,
                               (BrdLexVmSpan *)l->spans,
                               l->span_cap, &overflow, &end);
        if (n < 0 || overflow) return false;
    }
    if (row == l->a_next_row) {
        int line_count = doc->line_count;
        if (row + 1 < line_count)
            brd_doc_line(doc, row + 1)->pad = (uint16_t)end;
        l->a_next_row = row + 1;
        l->a_scan_stack = end;
        uint32_t nv = (uint32_t)(row + 2 <= line_count ? row + 2
                                                        : line_count);
        if (doc->lex_valid_to < nv) {
            doc->lex_valid_to = nv;
            doc->lex_gen++;
        }
    }
    l->span_count = (uint32_t)n;
    build_kind_map(l, l->spans, (uint32_t)n, 0, len);
    l->cache_row = (uint32_t)row;
    l->cache_start = 0;
    l->cache_end = len;
    l->cache_version = doc->content_version;
    l->cache_gen = doc->lex_gen;
    l->cache_tier = BRD_LEX_TIER_A;
    if (out) *out = l->spans;
    if (tier) *tier = BRD_LEX_TIER_A;
    return true;
}

static bool quote_escaped(const uint8_t *s, uint32_t i)
{
    uint32_t n = 0;
    while (i > 0 && s[i - 1] == '\\') {
        n++;
        i--;
    }
    return (n & 1u) != 0;
}

static bool next_unescaped_char(const uint8_t *s, uint32_t from, uint32_t to,
                                uint8_t ch, uint32_t *out)
{
    uint32_t i = from;
    while (i < to) {
        const uint8_t *p = (const uint8_t *)memchr(s + i, ch, to - i);
        if (!p) return false;
        uint32_t pos = (uint32_t)(p - s);
        if (!quote_escaped(s, pos)) {
            *out = pos;
            return true;
        }
        i = pos + 1;
    }
    return false;
}

static bool string_delimiter(const BrdLexTable *t, uint8_t c)
{
    return quote_ok(t, c) || c == '/';
}

static bool line_comment_at(const BrdLexTable *t, const uint8_t *s, int len,
                            uint32_t pos)
{
    for (int k = 0; k < t->line_comment_count; k++)
        if (starts_with(s, len, (int)pos, &t->line_comments[k])) return true;
    return false;
}

/* State of the line at byte `start` for a slice scan. The byte scanner has
 * no "inside a string/comment" state, so the prefix is replayed with the
 * same scanner from a checkpoint: strings (with escapes), regexes, line
 * and block comments all resolve exactly, without per-language heuristics.
 * Monotonic scrolling advances the checkpoint by the delta only. */
static void slice_seed(BrdLex *l, BrdDoc *doc, int row, const uint8_t *s,
                       uint32_t start, uint8_t *st_out, uint8_t *quote_out,
                       uint8_t *comment_out)
{
    uint32_t pos = 0;
    uint8_t st = 0;
    uint8_t quote = 0;
    uint8_t comment = 0;
    if (row >= 0 && (uint32_t)row < l->state_valid_to && l->state)
        st = l->state[row];

    if (l->seed_valid && l->seed_row == (uint32_t)row
        && l->seed_version == doc->content_version
        && l->seed_gen == doc->lex_gen && l->seed_pos <= start) {
        pos = l->seed_pos;
        st = l->seed_st;
        quote = l->seed_quote;
        comment = l->seed_comment;
    }

    while (pos < start && !comment) {
        if (quote) {
            uint32_t q = start;
            if (!next_unescaped_char(s, pos, start, quote, &q)) {
                pos = start;
                break;
            }
            quote = 0;
            pos = q + 1u;
            continue;
        }
        EmitCtx ctx = { NULL, 0, 0, pos, 0, 1, { 0, 0, 0 } };
        scan_line(l->table, &st, s + pos, (int)(start - pos), &ctx);
        const BrdLexSpan *last = &ctx.last;
        if (last->end == start && last->start < start) {
            uint8_t open = s[last->start];
            /* A one-byte span is the opening delimiter alone: the string
             * continues past the prefix even though its last byte is a
             * quote. A longer span is closed when it ends with the
             * unescaped delimiter. */
            if (last->kind == BRD_LEX_K_STRING
                && string_delimiter(l->table, open)
                && !(start - last->start >= 2u && s[start - 1] == open
                     && !quote_escaped(s, start - 1)))
                quote = open;
            else if (last->kind == BRD_LEX_K_COMMENT && !(st & LS_BLOCK)
                     && line_comment_at(l->table, s, (int)start,
                                        last->start))
                comment = 1;
        }
        pos = start;
    }
    if (comment) quote = 0;

    *st_out = st;
    *quote_out = quote;
    *comment_out = comment;

    l->seed_valid = 1;
    l->seed_row = (uint32_t)row;
    l->seed_version = doc->content_version;
    l->seed_gen = doc->lex_gen;
    l->seed_pos = start;
    l->seed_st = st;
    l->seed_quote = quote;
    l->seed_comment = comment;
}

static int line_spans_b(BrdDoc *doc, int row, uint32_t start, uint32_t end,
                        const BrdLexSpan **out, BrdLexTier *tier)
{
    BrdLex *l = doc->lex;
    uint32_t len = brd_doc_line_len(doc, row);
    if (start > len) start = len;
    if (end > len) end = len;
    if (start > end) start = end;

    /* Clamp before the cache key: a mega line maps to the same 32 KB
     * window on every call, so the cached spans must be found by it. */
    uint32_t slen = end - start;
    if (slen > BRD_LEX_LINE_MAX) {
        slen = BRD_LEX_LINE_MAX;
        end = start + slen;
    }

    int whole = start == 0 && end == len;
    if (whole && !ensure_states(doc, row)) return 0;

    if (l->cache_version == doc->content_version
        && l->cache_gen == doc->lex_gen
        && l->cache_tier == BRD_LEX_TIER_B
        && l->cache_row == (uint32_t)row
        && l->cache_start == start && l->cache_end == end) {
        if (out) *out = l->spans;
        if (tier) *tier = BRD_LEX_TIER_B;
        return (int)l->span_count;
    }
    if (!ensure_span_cap(l, slen + 1u)) return 0;

    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (lb.len != len) return 0;

    EmitCtx e = { l->spans, l->span_cap, 0, start, 0 };
    uint8_t st = whole ? l->state[row] : 0;
    uint32_t scan_from = start;
    if (slen > 0) {
        if (!lb.ptr) return 0;
        if (!whole) {
            uint8_t seed_st = 0, quote = 0, comment = 0;
            slice_seed(l, doc, row, lb.ptr, start, &seed_st, &quote,
                       &comment);
            st = seed_st;
            if (comment) {
                emit(&e, 0, (int)(end - start), BRD_LEX_K_COMMENT);
                scan_from = end;
            } else if (quote) {
                uint32_t q = end;
                (void)next_unescaped_char(lb.ptr, start, end, quote, &q);
                emit(&e, 0, (int)(q - start), BRD_LEX_K_STRING);
                scan_from = q < end ? q + 1u : end;
            }
        }
        if (scan_from < end) {
            EmitCtx tail = { l->spans + e.count, e.cap - e.count, 0,
                             scan_from, 0 };
            scan_line(l->table, &st, lb.ptr + scan_from,
                      (int)(end - scan_from), &tail);
            e.count += tail.count;
            if (tail.overflow) e.overflow = 1;
        }
    }

    if (whole) {
        if ((uint32_t)row + 1u < l->state_cap)
            l->state[row + 1u] = st;
        if (l->state_valid_to < (uint32_t)row + 2u)
            l->state_valid_to = (uint32_t)row + 2u;
    }

    l->span_count = e.count;
    build_kind_map(l, l->spans, e.count, start, end);
    l->cache_row = (uint32_t)row;
    l->cache_start = start;
    l->cache_end = end;
    l->cache_version = doc->content_version;
    l->cache_gen = doc->lex_gen;
    l->cache_tier = BRD_LEX_TIER_B;

    if (out) *out = l->spans;
    if (tier) *tier = BRD_LEX_TIER_B;
    return (int)e.count;
}

int brd_lex_line(BrdDoc *doc, int row, uint32_t start, uint32_t end,
                 const BrdLexSpan **out, BrdLexTier *tier)
{
    if (out) *out = NULL;
    if (tier) *tier = BRD_LEX_TIER_NONE;
    if (!doc || !doc->lex || !doc->lex->table) return 0;
    if (row < 0 || row >= doc->line_count) return 0;

    uint32_t len = brd_doc_line_len(doc, row);
    if (start > len) start = len;
    if (end > len) end = len;
    if (start > end) start = end;

    int whole = start == 0 && end == len;
    if (whole && a_line_spans(doc, row, len, out, tier))
        return (int)doc->lex->span_count;
    return line_spans_b(doc, row, start, end, out, tier);
}

static bool span_kind_in(const BrdLexSpan *spans, int count, uint32_t col,
                         uint8_t *kind)
{
    for (int i = 0; i < count; i++) {
        if (col >= spans[i].start && col < spans[i].end) {
            if (kind) *kind = spans[i].kind;
            return true;
        }
    }
    if (kind) *kind = BRD_LEX_K_PLAIN;
    return true;
}

/* The same first-covering-span answer as span_kind_in(), precomputed for
 * every byte of the last scanned row: the bracket search asks per byte. */
static void build_kind_map(BrdLex *l, const BrdLexSpan *spans, uint32_t count,
                           uint32_t start, uint32_t end)
{
    uint32_t len = end > start ? end - start : 0;
    l->kind_map_len = 0;
    if (len == 0) return;
    if (len > l->kind_map_cap) {
        uint8_t *p = (uint8_t *)realloc(l->kind_map, len);
        if (!p) return;
        l->kind_map = p;
        l->kind_map_cap = len;
    }
    memset(l->kind_map, 0xFF, len);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t s = spans[i].start;
        uint32_t e = spans[i].end;
        if (e <= start || s >= end) continue;
        if (s < start) s = start;
        if (e > end) e = end;
        for (uint32_t b = s; b < e; b++)
            if (l->kind_map[b - start] == 0xFF)
                l->kind_map[b - start] = spans[i].kind;
    }
    l->kind_map_start = start;
    l->kind_map_len = len;
}

static bool span_kind_map_at(const BrdLex *l, uint32_t col, uint8_t *kind)
{
    if (l->kind_map_len == 0) return false;
    uint8_t v = 0xFF;
    if (col >= l->kind_map_start && col - l->kind_map_start < l->kind_map_len)
        v = l->kind_map[col - l->kind_map_start];
    if (kind) *kind = v == 0xFF ? BRD_LEX_K_PLAIN : v;
    return true;
}

bool brd_lex_span_kind_at(BrdDoc *doc, int row, uint32_t col, uint8_t *kind)
{
    if (kind) *kind = BRD_LEX_K_PLAIN;
    if (!doc || !doc->lex || !doc->lex->table) return false;
    if (row < 0 || row >= doc->line_count) return false;
    if ((uint32_t)row >= doc->lex_valid_to) return false;
    uint32_t len = brd_doc_line_len(doc, row);
    if (col > len) return false;

    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    if (!a_line_spans(doc, row, len, &spans, &tier)
        || tier != BRD_LEX_TIER_A)
        return false;
    if (span_kind_map_at(doc->lex, col, kind)) return true;
    return span_kind_in(spans, (int)doc->lex->span_count, col, kind);
}

bool brd_lex_span_kind_best(BrdDoc *doc, int row, uint32_t col, uint8_t *kind)
{
    if (brd_lex_span_kind_at(doc, row, col, kind)) return true;
    if (kind) *kind = BRD_LEX_K_PLAIN;
    if (!doc || !doc->lex || !doc->lex->table) return false;
    if (row < 0 || row >= doc->line_count) return false;
    uint32_t len = brd_doc_line_len(doc, row);
    if (col > len) return false;

    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    if (line_spans_b(doc, row, 0, len, &spans, &tier) == 0 && !spans)
        return false;
    if (span_kind_map_at(doc->lex, col, kind)) return true;
    return span_kind_in(spans, (int)doc->lex->span_count, col, kind);
}
