#include "brd_lex_scan_b.h"
#include <stdatomic.h>
#include <string.h>

extern const BrdLexTable *const brd_lex_tables[BRD_LANG_COUNT];

/* Forward-search bytes spent by Markdown inline scans; the regression test
 * asserts the per-line budget against it. */
static _Atomic uint64_t g_md_scan_bytes;

uint64_t brd_lex_debug_md_scan_bytes(void)
{
    return atomic_load_explicit(&g_md_scan_bytes, memory_order_relaxed);
}

enum { FENCE_NONE = 0, FENCE_JSON = 1, FENCE_JS = 2, FENCE_TS = 3 };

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

bool next_doubled_char(const uint8_t *s, uint32_t from, uint32_t to,
                              uint8_t ch, uint32_t *out)
{
    uint32_t i = from;
    while (i < to) {
        if (s[i] != ch) {
            i++;
            continue;
        }
        if (i + 1 < to && s[i + 1] == ch) {
            i += 2;
            continue;
        }
        *out = i;
        return true;
    }
    return false;
}

bool next_triple_char(const uint8_t *s, uint32_t from, uint32_t to,
                      uint8_t quote, uint32_t *out)
{
    for (uint32_t i = from; i + 2u < to; i++) {
        if (s[i] != quote) continue;
        if (s[i + 1u] == quote && s[i + 2u] == quote
            && !quote_escaped(s, i)) {
            *out = i;
            return true;
        }
    }
    return false;
}

static bool next_ps_char(const uint8_t *s, uint32_t from, uint32_t to,
                         uint8_t quote, uint32_t *out)
{
    uint32_t i = from;
    while (i < to) {
        uint8_t c = s[i];
        if (c == '`' && quote == '"' && i + 1 < to) {
            i += 2;
            continue;
        }
        if (c == quote) {
            if (i + 1 < to && s[i + 1] == quote) {
                i += 2;
                continue;
            }
            *out = i;
            return true;
        }
        i++;
    }
    return false;
}

bool next_quoted_char(const uint8_t *s, uint32_t from, uint32_t to,
                             uint8_t quote, uint8_t esc, uint32_t *out)
{
    if (esc == QUOTE_ESC_DOUBLED)
        return next_doubled_char(s, from, to, quote, out);
    if (esc == QUOTE_ESC_PS)
        return next_ps_char(s, from, to, quote, out);
    return next_unescaped_char(s, from, to, quote, out);
}

/* True when the range ends with a backtick run that escapes the following
 * byte of a PowerShell double-quoted string. */
bool ps_escaped_tail(const uint8_t *s, uint32_t from, uint32_t to,
                            uint8_t quote, uint8_t esc)
{
    if (esc != QUOTE_ESC_PS || quote != '"') return false;
    uint32_t n = 0;
    while (to > from && s[to - 1] == '`') {
        n++;
        to--;
    }
    return (n & 1u) != 0;
}

static int scan_string(const uint8_t *s, int i, int len, uint8_t quote)
{
    uint32_t end = 0;
    if (next_unescaped_char(s, (uint32_t)i + 1u, (uint32_t)len, quote, &end))
        return (int)end + 1;
    return -1;
}

static int scan_string_ps(const uint8_t *s, int i, int len, uint8_t quote)
{
    uint32_t end = 0;
    if (next_ps_char(s, (uint32_t)i + 1u, (uint32_t)len, quote, &end))
        return (int)end + 1;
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

/* Forward-search budget of one Markdown inline scan. The searches below
 * re-examine the line suffix per construct, which is quadratic on lines of
 * unmatched brackets; the budget turns the worst case into a couple of
 * passes and leaves the rest of such a line plain. */
typedef struct {
    int      left;   /* remaining search bytes */
    uint32_t spent;  /* consumed by this scan, for the debug counter */
} MdScan;

static void md_spend(MdScan *md, int used)
{
    if (used <= 0) return;
    if (used >= md->left) {
        md->spent += (uint32_t)md->left;
        md->left = 0;
    } else {
        md->left -= used;
        md->spent += (uint32_t)used;
    }
}

static int md_limit(const MdScan *md, int from, int len)
{
    int64_t limit = (int64_t)from + md->left;
    return limit < len ? (int)limit : len;
}

/* Matching `]` plus the `(...)`/`[...]` target. When the budget runs out
 * mid-search the construct is not recognised (the caller stops scanning
 * constructs) — it never means "found". */
static int md_link_end(const uint8_t *s, int i, int len, MdScan *md)
{
    if (md->left <= 0) return -1;
    int limit = md_limit(md, i, len);
    int j = i + 1;
    int depth = 0;
    while (j < limit) {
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
    if (j >= limit && limit < len) {
        md_spend(md, limit - i);
        return -1;
    }
    if (j >= len) {
        md_spend(md, len - i);
        return -1;
    }
    md_spend(md, j - i);
    int close = j++;
    if (j < len && s[j] == '(') {
        limit = md_limit(md, j, len);
        int k = j + 1;
        while (k < limit && s[k] != ')') k++;
        md_spend(md, (k < limit ? k : limit) - j);
        if (k < limit) return k + 1;
        if (limit < len) return -1;
    }
    if (j < len && s[j] == '[') {
        if (md->left <= 0) return -1;
        limit = md_limit(md, j, len);
        int k = j + 1;
        while (k < limit && s[k] != ']') k++;
        md_spend(md, (k < limit ? k : limit) - j);
        if (k < limit) return k + 1;
        if (limit < len) return -1;
    }
    if (i + 1 < len && s[i + 1] == '^') return close + 1;
    return -1;
}


static void scan_md(const BrdLexTable *t, uint16_t *state,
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
            uint16_t inner = fence_block ? LS_BLOCK : 0;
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

    MdScan md = { (int)BRD_LEX_MD_SCAN_BUDGET, 0 };
    for (int k = i; k < len;) {
        if (md.left <= 0) break;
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
            int end = md_link_end(s, start, len, &md);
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
            int start = k + run;
            int limit = md_limit(&md, start, len);
            int end = start;
            int found = -1;
            while (end < limit) {
                if (s[end] == '\\') {
                    end += 2;
                    continue;
                }
                if (s[end] == c) {
                    int r = 1;
                    while (r < run && end + r < len && s[end + r] == c) r++;
                    if (r >= run) {
                        found = end;
                        break;
                    }
                    end += r;
                } else {
                    end++;
                }
            }
            md_spend(&md, (found >= 0 ? found : end) - start);
            if (found > k + run) {
                emit(e, k, found + run, BRD_LEX_K_MARKUP);
                k = found + run;
                continue;
            }
            if (md.left <= 0) break;
            k += run;
            continue;
        }
        k++;
    }
    if (md.spent)
        atomic_fetch_add_explicit(&g_md_scan_bytes, md.spent,
                                  memory_order_relaxed);
}

static void scan_markup(const BrdLexTable *t, uint16_t *state,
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
                        e->open_quote = s[j];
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

static int conf_ident_char(uint8_t c)
{
    return is_alpha(c) || is_digit(c) || c == '_' || c == '-';
}

static int conf_comment(const BrdLexTable *t, const uint8_t *s, int i,
                        int len, EmitCtx *e)
{
    for (int k = 0; k < t->line_comment_count; k++) {
        if (starts_with(s, len, i, &t->line_comments[k])) {
            emit(e, i, len, BRD_LEX_K_COMMENT);
            e->line_comment = 1;
            return 1;
        }
    }
    return 0;
}

/* `$name`, `${name}`, `%{name}` and the single-letter `%h` forms; returns
 * the end offset or 0 when no variable starts at i. */
static int conf_variable(const uint8_t *s, int i, int len)
{
    uint8_t c = s[i];
    int j = i + 1;
    if (j < len && s[j] == '{') {
        j++;
        while (j < len && s[j] != '}' && !is_space(s[j])) j++;
        if (j < len && s[j] == '}') j++;
    } else if (j < len
               && (is_alpha(s[j]) || s[j] == '_'
                   || (c == '$' && is_digit(s[j])))) {
        if (c == '$') {
            while (j < len && (is_alpha(s[j]) || is_digit(s[j])
                               || s[j] == '_'))
                j++;
        } else {
            j++;   /* %h, %p: a single option letter */
        }
    }
    return j > i + 1 ? j : 0;
}

/* `<VirtualHost *:80>` and `</VirtualHost>`: the name is a tag, the
 * arguments keep the ordinary token colours. */
static int conf_container(const BrdLexTable *t, const uint8_t *s, int i,
                          int len, EmitCtx *e)
{
    emit(e, i, i + 1, BRD_LEX_K_PUNCT);
    int j = i + 1;
    if (j < len && s[j] == '/') {
        emit(e, j, j + 1, BRD_LEX_K_PUNCT);
        j++;
    }
    int start = j;
    while (j < len && (is_alpha(s[j]) || is_digit(s[j]) || s[j] == '_'))
        j++;
    if (j > start) emit(e, start, j, BRD_LEX_K_TAG);
    while (j < len && s[j] != '>') {
        if (conf_comment(t, s, j, len, e)) return len;
        if (quote_ok(t, s[j])) {
            int end = scan_string(s, j, len, s[j]);
            if (end < 0) {
                emit(e, j, len, BRD_LEX_K_STRING);
                e->open_quote = s[j];
                return len;
            }
            emit(e, j, end, BRD_LEX_K_STRING);
            j = end;
            continue;
        }
        if (is_digit(s[j])) {
            int end = scan_number(s, j, len, 0);
            emit(e, j, end, BRD_LEX_K_NUMBER);
            j = end;
            continue;
        }
        int var = (s[j] == '$' || s[j] == '%')
                      ? conf_variable(s, j, len) : 0;
        if (var > 0) {
            emit(e, j, var, BRD_LEX_K_VARIABLE);
            j = var;
            continue;
        }
        j++;
    }
    if (j < len) {
        emit(e, j, j + 1, BRD_LEX_K_PUNCT);
        j++;
    }
    return j;
}

static void scan_conf(const BrdLexTable *t, uint16_t *state,
                      const uint8_t *s, int len, EmitCtx *e)
{
    int cont = (*state & LS_CONF_CONT) != 0;
    clear_bits(state, LS_CONF_CONT);
    int stmt = !cont;
    int angle = (t->flags & BRD_LEX_F_ANGLE) != 0;
    int i = 0;
    while (i < len) {
        uint8_t c = s[i];
        if (is_space(c)) {
            i++;
            continue;
        }
        if (conf_comment(t, s, i, len, e)) return;
        if (stmt && angle && c == '<') {
            i = conf_container(t, s, i, len, e);
            stmt = 1;
            continue;
        }
        if (quote_ok(t, c)) {
            int end = scan_string(s, i, len, c);
            if (end < 0) {
                emit(e, i, len, BRD_LEX_K_STRING);
                e->open_quote = c;
                return;
            }
            emit(e, i, end, BRD_LEX_K_STRING);
            i = end;
            stmt = 0;
            continue;
        }
        if (c == '$' || c == '%') {
            int end = conf_variable(s, i, len);
            if (end > 0) {
                emit(e, i, end, BRD_LEX_K_VARIABLE);
                i = end;
                stmt = 0;
                continue;
            }
            i++;
            continue;
        }
        if (is_digit(c)) {
            int j = scan_number(s, i, len, 0);
            emit(e, i, j, BRD_LEX_K_NUMBER);
            i = j;
            stmt = 0;
            continue;
        }
        if (is_alpha(c) || c == '_') {
            int j = i + 1;
            while (j < len && conf_ident_char(s[j])) j++;
            int kind = kw_lookup(t, s + i, j - i);
            if (stmt) emit(e, i, j, kind ? kind : BRD_LEX_K_KEYWORD);
            else if (kind) emit(e, i, j, kind);
            i = j;
            stmt = 0;
            continue;
        }
        if (c == '{' || c == '}' || c == ';') {
            stmt = 1;
            i++;
            continue;
        }
        if (c == '\\') {
            int j = i + 1;
            while (j < len && is_space(s[j])) j++;
            if (j >= len) {
                *state |= LS_CONF_CONT;
                return;
            }
        }
        stmt = 0;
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
        e->line_comment = 1;
        return;
    }
    if (i < len && s[i] == '[') {
        int open = i;
        int j = i + 1;
        while (j < len && s[j] != ']') j++;
        int ns = open + 1, ne = j;
        while (ns < ne && is_space(s[ns])) ns++;
        while (ne > ns && is_space(s[ne - 1])) ne--;
        emit(e, open, open + 1, BRD_LEX_K_PUNCT);
        if (ne > ns) emit(e, ns, ne, BRD_LEX_K_TAG);
        if (j < len) {
            emit(e, j, j + 1, BRD_LEX_K_PUNCT);
            i = j + 1;
        } else {
            i = len;
        }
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
            e->line_comment = 1;
            return;
        }
        if (quote_ok(t, s[k])) {
            int end = scan_string(s, k, len, s[k]);
            if (end < 0) {
                emit(e, k, len, BRD_LEX_K_STRING);
                e->open_quote = s[k];
                return;
            }
            emit(e, k, end, BRD_LEX_K_STRING);
            k = end;
            continue;
        }
        if ((s[k] == '%' || s[k] == '$') && k + 1 < len
            && (is_alpha(s[k + 1]) || s[k + 1] == '{')) {
            int j = k + 1;
            if (s[j] == '{') {
                j++;
                while (j < len && s[j] != '}' && !is_space(s[j])) j++;
                if (j < len && s[j] == '}') j++;
            } else {
                j++;
                while (j < len && (is_alpha(s[j]) || is_digit(s[j]))) j++;
            }
            emit(e, k, j, BRD_LEX_K_VARIABLE);
            k = j;
            continue;
        }
        if (is_digit(s[k])) {
            int j = scan_number(s, k, len, 0);
            emit(e, k, j, BRD_LEX_K_NUMBER);
            k = j;
            continue;
        }
        if (is_alpha(s[k]) || s[k] == '_') {
            int j = k + 1;
            while (j < len && (is_alpha(s[j]) || is_digit(s[j])
                               || s[j] == '_' || s[j] == '-'
                               || s[j] == '.'))
                j++;
            int kind = kw_lookup(t, s + k, j - k);
            if (kind) emit(e, k, j, kind);
            k = j;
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

static int reg_comment(const uint8_t *s, int i, int len, EmitCtx *e)
{
    if (i < len && s[i] == ';') {
        emit(e, i, len, BRD_LEX_K_COMMENT);
        e->line_comment = 1;
        return 1;
    }
    return 0;
}

static int reg_type(const uint8_t *s, int i, int len, EmitCtx *e)
{
    int n = 0;
    if (starts_with_icase(s, len, i, "dword", 5)) {
        emit(e, i, i + 5, BRD_LEX_K_TYPE);
        n = 5;
    } else if (starts_with_icase(s, len, i, "hex", 3)) {
        emit(e, i, i + 3, BRD_LEX_K_TYPE);
        n = 3;
        if (i + n < len && s[i + n] == '(') {
            int j = i + n + 1;
            while (j < len && is_hex(s[j])) j++;
            if (j < len && s[j] == ')') {
                emit(e, i + n, i + n + 1, BRD_LEX_K_OPERATOR);
                if (j > i + n + 1)
                    emit(e, i + n + 1, j, BRD_LEX_K_NUMBER);
                emit(e, j, j + 1, BRD_LEX_K_OPERATOR);
                n = j + 1 - i;
            }
        }
    } else {
        return 0;
    }
    if (i + n < len && s[i + n] == ':') {
        emit(e, i + n, i + n + 1, BRD_LEX_K_OPERATOR);
        n++;
    }
    return n;
}

static void scan_reg(const BrdLexTable *t, const uint8_t *s, int len,
                     EmitCtx *e)
{
    (void)t;
    int i = 0;
    while (i < len && is_space(s[i])) i++;
    if (i >= len || reg_comment(s, i, len, e)) return;

    if (starts_with_icase(s, len, i, "windows registry editor version", 31)
        || starts_with_icase(s, len, i, "regedit4", 8)) {
        emit(e, i, len, BRD_LEX_K_KEYWORD);
        return;
    }

    if (s[i] == '[') {
        emit(e, i, i + 1, BRD_LEX_K_PUNCT);
        int j = i + 1;
        while (j < len && s[j] != ']') j++;
        if (j > i + 1) emit(e, i + 1, j, BRD_LEX_K_TAG);
        if (j < len) {
            emit(e, j, j + 1, BRD_LEX_K_PUNCT);
            i = j + 1;
        } else {
            i = len;
        }
        while (i < len && is_space(s[i])) i++;
        reg_comment(s, i, len, e);
        return;
    }

    if (s[i] == '@') {
        emit(e, i, i + 1, BRD_LEX_K_ATTR);
        i++;
    } else if (s[i] == '"') {
        int end = scan_string(s, i, len, '"');
        if (end < 0) {
            emit(e, i, len, BRD_LEX_K_ATTR);
            return;
        }
        emit(e, i, end, BRD_LEX_K_ATTR);
        i = end;
    }
    while (i < len && is_space(s[i])) i++;
    if (i < len && s[i] == '=') {
        emit(e, i, i + 1, BRD_LEX_K_PUNCT);
        i++;
    }

    while (i < len) {
        if (reg_comment(s, i, len, e)) return;
        uint8_t c = s[i];
        if (is_space(c)) {
            i++;
        } else if (c == '"') {
            int end = scan_string(s, i, len, '"');
            if (end < 0) {
                emit(e, i, len, BRD_LEX_K_STRING);
                e->open_quote = '"';
                return;
            }
            emit(e, i, end, BRD_LEX_K_STRING);
            i = end;
        } else if (c == '-') {
            emit(e, i, i + 1, BRD_LEX_K_OPERATOR);
            i++;
        } else if (c == '\\' && i + 1 == len) {
            emit(e, i, i + 1, BRD_LEX_K_OPERATOR);
            i++;
        } else if (is_alpha(c)) {
            int n = reg_type(s, i, len, e);
            i += n ? n : 1;
        } else if (is_hex(c)) {
            int j = i + 1;
            while (j < len && is_hex(s[j])) j++;
            emit(e, i, j, BRD_LEX_K_NUMBER);
            i = j;
        } else if (c == ',' || c == ':' || c == '(' || c == ')') {
            emit(e, i, i + 1, BRD_LEX_K_OPERATOR);
            i++;
        } else {
            i++;
        }
    }
}

static void scan_bat(const BrdLexTable *t, const uint8_t *s, int len,
                     EmitCtx *e)
{
    int i = 0;
    while (i < len && is_space(s[i])) i++;
    if (i < len && s[i] == '@') i++;
    for (int k = 0; k < t->line_comment_count; k++) {
        const BrdLexPrefix *p = &t->line_comments[k];
        if (p->len == 0 || !starts_with_icase(s, len, i, p->s, p->len))
            continue;
        /* Word prefixes (REM) need a boundary; punctuation does not. */
        if (is_alpha((uint8_t)p->s[p->len - 1u]) && i + p->len < len
            && !is_space(s[i + p->len]))
            continue;
        emit(e, i, len, BRD_LEX_K_COMMENT);
        e->line_comment = 1;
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
                e->open_quote = c;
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

static void scan_csv(const BrdLexTable *t, const uint8_t *s, int len,
                     EmitCtx *e)
{
    static const uint8_t kinds[10] = {
        BRD_LEX_K_PUNCT, BRD_LEX_K_KEYWORD, BRD_LEX_K_FUNCTION,
        BRD_LEX_K_COMMENT, BRD_LEX_K_STRING, BRD_LEX_K_VARIABLE,
        BRD_LEX_K_NUMBER, BRD_LEX_K_TYPE, BRD_LEX_K_MARKUP,
        BRD_LEX_K_CONST,
    };
    uint8_t delim = t->mode == BRD_LEX_MODE_CSV_SEMI ? ';'
                  : t->mode == BRD_LEX_MODE_CSV_TAB ? '\t' : ',';
    int quotes = t->quote_count > 0;
    int i = e->quote_skip ? 1 : 0;
    int field_start = 0;
    int in_quotes = e->open_quote != 0;
    int closed_at_end = 0;
    uint32_t col = e->csv_col;
    e->quote_skip = 0;
    e->open_quote = 0;
    e->open_esc = 0;
    e->edge_quote = 0;
    e->edge_esc = 0;

    while (i < len) {
        uint8_t c = s[i];
        if (in_quotes) {
            if (c == '"') {
                if (i + 1 < len && s[i + 1] == '"') {
                    i += 2;
                } else {
                    in_quotes = 0;
                    i++;
                    if (i == len) closed_at_end = 1;
                }
            } else {
                i++;
            }
            continue;
        }
        if (quotes && c == '"') {
            in_quotes = 1;
            closed_at_end = 0;
            i++;
            continue;
        }
        if (c == delim) {
            emit(e, field_start, i + 1, kinds[col % 10u]);
            col++;
            field_start = i + 1;
        }
        i++;
    }
    if (field_start < len)
        emit(e, field_start, len, kinds[col % 10u]);
    e->csv_col = col;
    if (in_quotes) {
        e->open_quote = '"';
        e->open_esc = QUOTE_ESC_DOUBLED;
    } else if (closed_at_end) {
        e->edge_quote = '"';
        e->edge_esc = QUOTE_ESC_DOUBLED;
    }
}

static void scan_base(const BrdLexTable *t, uint16_t *state,
                      const uint8_t *s, int len, EmitCtx *e)
{
    int in_block = (*state & LS_BLOCK) != 0;
    int i = 0;
    int expect_fn = 0, expect_type = 0, expect_var = 0;
    int plain_like = t->mode == BRD_LEX_MODE_PLAIN
        || t->mode == BRD_LEX_MODE_CS || t->mode == BRD_LEX_MODE_PS
        || t->mode == BRD_LEX_MODE_PHP || t->mode == BRD_LEX_MODE_CMAKE
        || t->mode == BRD_LEX_MODE_WINSCP
        || t->mode == BRD_LEX_MODE_SH || t->mode == BRD_LEX_MODE_SWIFT;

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

    /* A multi-line string continues on this row. Cross-line scans and the
     * slice seed only reach this path at column 0, so the closing mark is
     * at the start of the segment. */
    if (*state & LS_MLSTR) {
        if (*state & LS_MLTRIPLE) {
            uint8_t q = (*state & LS_MLDQ) ? '"' : '\'';
            uint32_t close = 0;
            if (next_triple_char(s, 0, (uint32_t)len, q, &close)) {
                emit(e, 0, (int)close + 3, BRD_LEX_K_STRING);
                clear_bits(state, LS_MLSTR | LS_MLDQ | LS_MLTRIPLE);
                i = (int)close + 3;
            } else {
                emit(e, 0, len, BRD_LEX_K_STRING);
                return;
            }
        } else if (t->mode == BRD_LEX_MODE_CS) {
            uint32_t close = 0;
            if (next_doubled_char(s, 0, (uint32_t)len, '"', &close)) {
                emit(e, 0, (int)close + 1, BRD_LEX_K_STRING);
                clear_bits(state, LS_MLSTR | LS_MLDQ);
                i = (int)close + 1;
            } else {
                emit(e, 0, len, BRD_LEX_K_STRING);
                return;
            }
        } else if (t->mode == BRD_LEX_MODE_PS) {
            uint8_t q = (*state & LS_MLDQ) ? '"' : '\'';
            if (len >= 2 && s[0] == q && s[1] == '@') {
                emit(e, 0, 2, BRD_LEX_K_STRING);
                clear_bits(state, LS_MLSTR | LS_MLDQ);
                i = 2;
            } else {
                emit(e, 0, len, BRD_LEX_K_STRING);
                return;
            }
        }
    }

    while (i < len) {
        uint8_t c = s[i];
        if (is_space(c)) {
            i++;
            continue;
        }

        int line_comment = 0;
        if (c == '#' && (t->mode == BRD_LEX_MODE_CS
                         || (t->flags & BRD_LEX_F_PREPROC))) {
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
            e->line_comment = 1;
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
                    e->open_quote = '"';
                    e->open_esc = QUOTE_ESC_DOUBLED;
                    /* Only a verbatim chain (@ in the prefix) continues
                     * on the next row; a regular $"..." string does not. */
                    if (memchr(s + i, '@', (size_t)(p - i)))
                        *state |= LS_MLSTR | LS_MLDQ;
                    return;
                }
                emit(e, i, end, BRD_LEX_K_STRING);
                if (end == len) {
                    e->edge_quote = '"';
                    e->edge_esc = QUOTE_ESC_DOUBLED;
                }
                i = end;
                continue;
            }
        }

        /* PowerShell here-string opener: @" or @' with nothing but
         * whitespace after it on the row. */
        if (t->mode == BRD_LEX_MODE_PS && c == '@'
            && i + 1 < len && (s[i + 1] == '"' || s[i + 1] == '\'')) {
            int j = i + 2;
            while (j < len && is_space(s[j])) j++;
            if (j == len) {
                emit(e, i, len, BRD_LEX_K_STRING);
                *state |= LS_MLSTR;
                if (s[i + 1] == '"') *state |= LS_MLDQ;
                else clear_bits(state, LS_MLDQ);
                return;
            }
        }

        /* Python triple-quoted strings; the prefix (r, b, f, u) is left
         * unclassified in tier B and tier A repaints it. */
        if ((t->flags & BRD_LEX_F_TRIPLE) && (c == '\'' || c == '"')
            && i + 2 < len && s[i + 1] == c && s[i + 2] == c) {
            uint32_t close = 0;
            if (next_triple_char(s, (uint32_t)i + 3u, (uint32_t)len, c,
                                 &close)) {
                emit(e, i, (int)close + 3, BRD_LEX_K_STRING);
                i = (int)close + 3;
                continue;
            }
            emit(e, i, len, BRD_LEX_K_STRING);
            *state |= LS_MLSTR | LS_MLTRIPLE;
            if (c == '"') *state |= LS_MLDQ;
            else clear_bits(state, LS_MLDQ);
            return;
        }

        if (quote_ok(t, c)) {
            int j = t->mode == BRD_LEX_MODE_PS
                ? scan_string_ps(s, i, len, c) : scan_string(s, i, len, c);
            if (j < 0) {
                emit(e, i, len, BRD_LEX_K_STRING);
                e->open_quote = c;
                if (t->mode == BRD_LEX_MODE_PS)
                    e->open_esc = QUOTE_ESC_PS;
                return;
            }
            int kind = BRD_LEX_K_STRING;
            if (t->mode == BRD_LEX_MODE_JSON) {
                int k = j;
                while (k < len && is_space(s[k])) k++;
                if (k < len && s[k] == ':') kind = BRD_LEX_K_TYPE;
            } else if (t->mode == BRD_LEX_MODE_PS && j == len) {
                e->edge_quote = c;
                e->edge_esc = QUOTE_ESC_PS;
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

        if (c == '$' && t->mode == BRD_LEX_MODE_CMAKE) {
            int j = i + 1;
            uint8_t close = 0;
            if (j < len && s[j] == '{') {
                close = '}';
            } else if (j < len && s[j] == '<') {
                close = '>';
            } else if (starts_with_icase(s, len, j, "env{", 4)) {
                j += 4;
                close = '}';
            } else if (starts_with_icase(s, len, j, "cache{", 6)) {
                j += 6;
                close = '}';
            }
            if (close) {
                int k = j;
                while (k < len && s[k] != close) k++;
                if (k < len) k++;
                emit(e, i, k, close == '>' ? BRD_LEX_K_CONST
                                           : BRD_LEX_K_VARIABLE);
                i = k;
                continue;
            }
        }

        if (c == '$' && (t->mode == BRD_LEX_MODE_PS
                         || t->mode == BRD_LEX_MODE_PHP
                         || t->mode == BRD_LEX_MODE_SH)) {
            if (t->mode == BRD_LEX_MODE_SH) {
                if (i + 1 < len && (is_digit(s[i + 1])
                                    || s[i + 1] == '?' || s[i + 1] == '!'
                                    || s[i + 1] == '#' || s[i + 1] == '@'
                                    || s[i + 1] == '*' || s[i + 1] == '$'
                                    || s[i + 1] == '-')) {
                    emit(e, i, i + 2, BRD_LEX_K_VARIABLE);
                    i += 2;
                    continue;
                }
                if (i + 1 < len && s[i + 1] == '{') {
                    int k = i + 2;
                    while (k < len && s[k] != '}') k++;
                    if (k < len) k++;
                    emit(e, i, k, BRD_LEX_K_VARIABLE);
                    i = k;
                    continue;
                }
            }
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

        if (c == '@' && t->mode == BRD_LEX_MODE_SWIFT
            && i + 1 < len && is_ident_start(s[i + 1], t)) {
            int j = i + 1;
            while (j < len && is_ident_char(s[j], t)) j++;
            emit(e, i, j, BRD_LEX_K_ATTR);
            i = j;
            continue;
        }

        if (c == '-' && t->mode == BRD_LEX_MODE_WINSCP
            && i + 1 < len && is_alpha(s[i + 1])) {
            int j = i + 1;
            while (j < len && (is_alpha(s[j]) || is_digit(s[j])
                               || s[j] == '_' || s[j] == '-'))
                j++;
            emit(e, i, j, BRD_LEX_K_ATTR);
            i = j;
            continue;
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
            } else if ((t->mode == BRD_LEX_MODE_CS
                        || t->mode == BRD_LEX_MODE_CMAKE) && is_call) {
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

static int deck_number(const uint8_t *s, int i, int len)
{
    int j = i;
    if (j < len && (s[j] == '+' || s[j] == '-')) j++;
    int digits = 0;
    while (j < len && is_digit(s[j])) { j++; digits++; }
    int dot = 0;
    if (j < len && s[j] == '.') {
        dot = 1;
        j++;
        while (j < len && is_digit(s[j])) { j++; digits++; }
    }
    if (!digits) return i;
    if (j < len && (s[j] == 'e' || s[j] == 'E')) {
        int k = j + 1;
        if (k < len && (s[k] == '+' || s[k] == '-')) k++;
        if (k < len && is_digit(s[k])) {
            j = k + 1;
            while (j < len && is_digit(s[j])) j++;
        }
    } else if (dot && j + 1 < len && (s[j] == '+' || s[j] == '-')
               && is_digit(s[j + 1])) {
        j += 2;
        while (j < len && is_digit(s[j])) j++;
    }
    return j;
}

static int deck_string_end(const uint8_t *s, int i, int len)
{
    int j = i + 1;
    while (j < len) {
        if (s[j] == '"') return j + 1;
        j++;
    }
    return len;
}

static int deck_output_message(const uint8_t *s, int i, int len)
{
    if (i + 7 > len || memcmp(s + i, "Message", 7) != 0) return 0;
    int j = i + 7;
    while (j < len && is_space(s[j])) j++;
    return j < len && is_digit(s[j]);
}

static void scan_deck(const BrdLexTable *t, uint16_t *state,
                      const uint8_t *s, int len, EmitCtx *e)
{
    int cmd = (t->flags & BRD_LEX_F_CMD) != 0;
    int first = e->base == 0;
    int deck = cmd && (*state & LS_DECK) != 0;
    int set_deck = 0;
    int i = 0;

    while (i < len) {
        uint8_t c = s[i];
        if (is_space(c)) {
            i++;
            continue;
        }

        if (first && c == '$') {
            emit(e, i, len, BRD_LEX_K_COMMENT);
            e->line_comment = 1;
            return;
        }
        if (first && cmd && (c == 'c' || c == 'C')
            && (i + 1 == len || is_space(s[i + 1])) && !deck) {
            emit(e, i, len, BRD_LEX_K_COMMENT);
            e->line_comment = 1;
            return;
        }

        if (c == '*') {
            int j = i + 1;
            while (j < len && (is_alpha(s[j]) || is_digit(s[j])
                               || s[j] == '_'))
                j++;
            emit(e, i, j, BRD_LEX_K_KEYWORD);
            if (cmd && first) {
                if (starts_with_icase(s, len, i, "*end", 4) && j == i + 4)
                    set_deck = -1;
                else
                    set_deck = 1;
            }
            i = j;
            first = 0;
            continue;
        }

        if (first && cmd && is_alpha(c)
            && deck_output_message(s, i, len))
            return;

        if (c == '&') {
            int j = i + 1;
            if (j < len && (is_alpha(s[j]) || s[j] == '_')) {
                j++;
                while (j < len && (is_alpha(s[j]) || is_digit(s[j])
                                   || s[j] == '_'))
                    j++;
                emit(e, i, j, BRD_LEX_K_VARIABLE);
                i = j;
                first = 0;
                continue;
            }
        }

        if (quote_ok(t, c)) {
            int j = deck_string_end(s, i, len);
            emit(e, i, j, BRD_LEX_K_STRING);
            i = j;
            first = 0;
            continue;
        }

        if (is_digit(c)
            || (c == '.' && i + 1 < len && is_digit(s[i + 1]))
            || ((c == '+' || c == '-') && i + 1 < len
                && (is_digit(s[i + 1]) || s[i + 1] == '.'))) {
            int j = deck_number(s, i, len);
            if (j > i) {
                emit(e, i, j, BRD_LEX_K_NUMBER);
                i = j;
                first = 0;
                continue;
            }
        }

        if (first && cmd && !deck && (is_alpha(c) || c == '_')) {
            int j = i + 1;
            while (j < len && (is_alpha(s[j]) || is_digit(s[j])
                               || s[j] == '_'))
                j++;
            emit(e, i, j, BRD_LEX_K_FUNCTION);
            i = j;
            first = 0;
            continue;
        }

        if (is_alpha(c) || c == '_') {
            int j = i + 1;
            while (j < len && (is_alpha(s[j]) || is_digit(s[j])
                               || s[j] == '_'))
                j++;
            i = j;
            first = 0;
            continue;
        }

        first = 0;
        i++;
    }

    if (cmd && e->base == 0 && set_deck != 0)
        *state = set_deck > 0 ? (uint16_t)(*state | LS_DECK)
                              : (uint16_t)(*state & ~LS_DECK);
}

void scan_line(const BrdLexTable *t, uint16_t *state,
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
    case BRD_LEX_MODE_CONF:
        scan_conf(t, state, s, len, e);
        break;
    case BRD_LEX_MODE_DECK:
        scan_deck(t, state, s, len, e);
        break;
    case BRD_LEX_MODE_REG:
        scan_reg(t, s, len, e);
        break;
    case BRD_LEX_MODE_BAT:
        scan_bat(t, s, len, e);
        break;
    case BRD_LEX_MODE_CSV:
    case BRD_LEX_MODE_CSV_SEMI:
    case BRD_LEX_MODE_CSV_TAB:
        scan_csv(t, s, len, e);
        break;
    default:
        scan_base(t, state, s, len, e);
        break;
    }
}
