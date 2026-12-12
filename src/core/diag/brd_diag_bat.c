#include "brd_diag_internal.h"

#include <stdlib.h>
#include <string.h>

/*
 * brd_diag_bat.c — structural Batch/CMD diagnostics: block parentheses,
 * FOR/IF shape, and GOTO/CALL label references. Command semantics and
 * argument values are not parsed.
 */

#define BAT_LINE_MAX 16384u
#define BAT_DEPTH_MAX 256
#define BAT_CKPT_OPEN_MAX 80
#define BAT_TOK_MAX 256
#define BAT_LABEL_MAX 512
#define BAT_LABEL_NAME_MAX 64

typedef struct {
    uint32_t row;
    uint32_t off;
} BatFrame;

typedef struct {
    uint8_t  buf[BAT_LINE_MAX];
    uint32_t len;
    uint8_t  overflow;
    uint8_t  depth_err;
    int      depth;
    BatFrame stack[BAT_DEPTH_MAX];
} BatState;

enum {
    BAT_TOK_WORD = 0,
    BAT_TOK_OP,
    BAT_TOK_LP,
    BAT_TOK_RP,
    BAT_TOK_SEP,
};

typedef struct {
    uint32_t start;
    uint32_t end;
    uint8_t  kind;
} BatTok;

static BatState *bat_state(BrdDiag *d)
{
    return (BatState *)d->state;
}

static bool is_space(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'
        || c == '\v';
}

static uint8_t lower(uint8_t c)
{
    return c >= 'A' && c <= 'Z' ? (uint8_t)(c + 32) : c;
}

static void bat_init(BrdDiag *d)
{
    memset(d->state, 0, sizeof(BatState));
}

static void bat_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                     uint32_t len, bool emit)
{
    (void)row;
    (void)off;
    (void)emit;
    BatState *s = bat_state(d);
    if (s->overflow || len == 0) return;
    if (s->len + len > BAT_LINE_MAX) {
        s->overflow = 1;
        return;
    }
    memcpy(s->buf + s->len, p, len);
    s->len += len;
}

static bool tok_word_eq(const uint8_t *p, const BatTok *t, const char *lit)
{
    size_t n = strlen(lit);
    if (t->kind != BAT_TOK_WORD || t->end - t->start != n) return false;
    for (size_t i = 0; i < n; i++)
        if (lower(p[t->start + i]) != (uint8_t)lit[i]) return false;
    return true;
}

static bool word_eq(const uint8_t *p, uint32_t start, uint32_t end,
                    const char *lit)
{
    BatTok t = { start, end, BAT_TOK_WORD };
    return tok_word_eq(p, &t, lit);
}

/* Tokenizes one physical line. Quoted strings and percent/bang variables
 * stay inside a word; only command separators and parentheses split. */
static int bat_tokenize(const uint8_t *p, uint32_t len, BatTok *out, int cap)
{
    int n = 0;
    uint32_t i = 0;
    while (i < len) {
        uint8_t c = p[i];
        if (is_space(c)) {
            i++;
            continue;
        }
        if (n >= cap) return -1;
        BatTok t;
        t.start = i;
        if (c == '(' || c == ')') {
            t.kind = c == '(' ? BAT_TOK_LP : BAT_TOK_RP;
            i++;
            t.end = i;
            out[n++] = t;
            continue;
        }
        if (c == '&' || c == '|') {
            i++;
            if (i < len && p[i] == c) i++;
            t.kind = BAT_TOK_SEP;
            t.end = i;
            out[n++] = t;
            continue;
        }
        if (c == '"') {
            i++;
            while (i < len && p[i] != '"') i++;
            if (i < len) i++;
            t.kind = BAT_TOK_WORD;
            t.end = i;
            out[n++] = t;
            continue;
        }
        if (c == '=' && i + 1 < len && p[i + 1] == '=') {
            i += 2;
            t.kind = BAT_TOK_OP;
            t.end = i;
            out[n++] = t;
            continue;
        }
        t.kind = BAT_TOK_WORD;
        while (i < len) {
            c = p[i];
            if (is_space(c) || c == '(' || c == ')' || c == '&' || c == '|'
                || c == '"')
                break;
            if (c == '=' && i + 1 < len && p[i + 1] == '=') break;
            if (c == '^' && i + 1 < len) {
                i += 2;
                continue;
            }
            i++;
        }
        if (i == t.start) i++;
        t.end = i;
        out[n++] = t;
    }
    return n;
}

static void bat_push(BatState *s, BrdDiag *d, int row, uint32_t off,
                     bool emit)
{
    if (s->depth >= BAT_DEPTH_MAX) {
        if (!s->depth_err) {
            s->depth_err = 1;
            if (emit) {
                const BatFrame *f = &s->stack[0];
                brd_diag_add(d, f->row, f->off, f->off + 1,
                             BRD_DIAG_BAT_UNCLOSED_BLOCK);
            }
        }
        return;
    }
    s->stack[s->depth].row = (uint32_t)row;
    s->stack[s->depth].off = off;
    s->depth++;
}

static void bat_pop(BatState *s)
{
    if (s->depth > 0) s->depth--;
}

/* Logical-line spans are emitted at the last physical row; offsets past
 * that row's length collapse to its end (the docker_add pattern). */
static void bat_add(BrdDiag *d, int row, uint32_t row_len, uint32_t start,
                    uint32_t end, uint16_t code)
{
    if (start > row_len) start = row_len;
    if (end > row_len) end = row_len;
    if (end < start) end = start;
    brd_diag_add(d, (uint32_t)row, start, end, code);
}

/* IF condition parser. Returns the index of the token after the condition;
 * sets *expect_block when that token is the block-opening '('. */
static int bat_parse_if(BatState *s, BrdDiag *d, int row, uint32_t row_len,
                        const uint8_t *p, const BatTok *t, int n, int start,
                        bool emit, bool *expect_block)
{
    int j = start + 1;
    if (j >= n) {
        if (emit)
            bat_add(d, row, row_len, t[start].start, t[start].end,
                    BRD_DIAG_BAT_IF_WITHOUT_COMMAND);
        return n;
    }
    if (tok_word_eq(p, &t[j], "/i")) j++;
    if (j < n && tok_word_eq(p, &t[j], "not")) j++;
    if (j >= n) {
        if (emit)
            bat_add(d, row, row_len, t[start].start, t[start].end,
                    BRD_DIAG_BAT_IF_WITHOUT_COMMAND);
        return n;
    }

    if (tok_word_eq(p, &t[j], "exist") || tok_word_eq(p, &t[j], "defined")
        || tok_word_eq(p, &t[j], "errorlevel")
        || tok_word_eq(p, &t[j], "cmdextversion")) {
        if (j + 1 >= n) {
            if (emit)
                bat_add(d, row, row_len, t[start].start, t[start].end,
                        BRD_DIAG_BAT_IF_WITHOUT_COMMAND);
            return n;
        }
        j += 2;
    } else {
        if (j + 2 >= n) return n;
        bool op = t[j + 1].kind == BAT_TOK_OP;
        if (!op) {
            op = tok_word_eq(p, &t[j + 1], "equ")
              || tok_word_eq(p, &t[j + 1], "neq")
              || tok_word_eq(p, &t[j + 1], "lss")
              || tok_word_eq(p, &t[j + 1], "leq")
              || tok_word_eq(p, &t[j + 1], "gtr")
              || tok_word_eq(p, &t[j + 1], "geq");
        }
        if (!op) return n;
        j += 3;
    }

    if (j >= n) {
        if (emit)
            bat_add(d, row, row_len, t[start].start, t[start].end,
                    BRD_DIAG_BAT_IF_WITHOUT_COMMAND);
        return n;
    }
    *expect_block = t[j].kind == BAT_TOK_LP;
    (void)s;
    return j;
}

/* FOR header parser: variable check, IN set, DO. Returns the token after
 * DO; sets *expect_block for a following '('. */
static int bat_parse_for(BatState *s, BrdDiag *d, int row, uint32_t row_len,
                         const uint8_t *p, const BatTok *t, int n, int start,
                         bool emit, bool *expect_block)
{
    (void)s;
    int in = -1;
    for (int i = start + 1; i < n; i++) {
        if (tok_word_eq(p, &t[i], "in")) {
            in = i;
            break;
        }
        if (t[i].kind == BAT_TOK_SEP) break;
    }
    if (in < 0) return n;

    if (in - 1 > start) {
        const BatTok *v = &t[in - 1];
        if (v->kind == BAT_TOK_WORD && v->end > v->start
            && p[v->start] == '%') {
            bool doubled = v->end - v->start >= 2 && p[v->start + 1] == '%';
            if (!doubled && emit)
                bat_add(d, row, row_len, v->start, v->end,
                        BRD_DIAG_BAT_FOR_SINGLE_PERCENT);
        }
    }

    int k = in + 1;
    if (k >= n || t[k].kind != BAT_TOK_LP) return n;
    int paren = 1;
    k++;
    while (k < n && paren > 0) {
        if (t[k].kind == BAT_TOK_LP) paren++;
        else if (t[k].kind == BAT_TOK_RP) paren--;
        k++;
    }
    int do_idx = -1;
    for (int i = k; i < n; i++) {
        if (tok_word_eq(p, &t[i], "do")) {
            do_idx = i;
            break;
        }
        if (t[i].kind == BAT_TOK_SEP) break;
    }
    if (do_idx < 0) {
        if (emit)
            bat_add(d, row, row_len, t[start].start, t[start].end,
                    BRD_DIAG_BAT_FOR_WITHOUT_DO);
        return n;
    }
    int next = do_idx + 1;
    if (next < n && t[next].kind == BAT_TOK_LP) *expect_block = true;
    return next;
}

static void bat_parse_line(BatState *s, BrdDiag *d, int row, uint32_t row_len,
                           const uint8_t *p, uint32_t len, bool emit)
{
    uint32_t i = 0;
    while (i < len && is_space(p[i])) i++;
    if (i < len && p[i] == '@') i++;
    if (i >= len) return;
    if (p[i] == ':' ) {
        if (i + 1 < len && p[i + 1] == ':') return;
        return;
    }
    if (word_eq(p, i, i + 3 < len ? i + 3 : len, "rem")
        && (i + 3 >= len || is_space(p[i + 3])))
        return;

    BatTok t[BAT_TOK_MAX];
    int n = bat_tokenize(p + i, len - i, t, BAT_TOK_MAX);
    if (n <= 0) return;
    for (int k = 0; k < n; k++) {
        t[k].start += i;
        t[k].end += i;
    }

    uint8_t par[BAT_TOK_MAX];
    int pdep = 0;
    bool cmd_start = true;
    bool expect_block = false;
    bool prev_close = false;

    for (int k = 0; k < n;) {
        const BatTok *tok = &t[k];
        if (tok->kind == BAT_TOK_SEP) {
            cmd_start = true;
            expect_block = false;
            prev_close = false;
            k++;
            continue;
        }
        if (tok->kind == BAT_TOK_LP) {
            bool block = expect_block || (cmd_start && pdep == 0);
            if (pdep < BAT_TOK_MAX) par[pdep++] = block ? 1 : 0;
            if (block) {
                uint32_t off = tok->start < row_len ? tok->start : row_len;
                bat_push(s, d, row, off, emit);
            }
            expect_block = false;
            cmd_start = true;
            prev_close = false;
            k++;
            continue;
        }
        if (tok->kind == BAT_TOK_RP) {
            if (pdep > 0) {
                uint8_t block = par[--pdep];
                if (block) bat_pop(s);
                prev_close = block != 0;
                cmd_start = true;
                k++;
                continue;
            }
            if (cmd_start) {
                if (s->depth > 0) {
                    bat_pop(s);
                    prev_close = true;
                } else {
                    if (emit)
                        bat_add(d, row, row_len, tok->start, tok->end,
                                BRD_DIAG_BAT_STRAY_CLOSE);
                    prev_close = false;
                }
                cmd_start = true;
                k++;
                continue;
            }
            prev_close = false;
            k++;
            continue;
        }

        if (!cmd_start) {
            prev_close = false;
            k++;
            continue;
        }

        expect_block = false;
        if (tok_word_eq(p, tok, "else")) {
            if (!prev_close && emit)
                bat_add(d, row, row_len, tok->start, tok->end,
                        BRD_DIAG_BAT_ELSE_WITHOUT_IF);
            cmd_start = true;
            prev_close = false;
            expect_block = true;
            k++;
            continue;
        }
        if (tok_word_eq(p, tok, "if")) {
            bool eb = false;
            k = bat_parse_if(s, d, row, row_len, p, t, n, k, emit, &eb);
            expect_block = eb;
            cmd_start = true;
            prev_close = false;
            continue;
        }
        if (tok_word_eq(p, tok, "for")) {
            bool eb = false;
            k = bat_parse_for(s, d, row, row_len, p, t, n, k, emit, &eb);
            expect_block = eb;
            cmd_start = true;
            prev_close = false;
            continue;
        }
        cmd_start = false;
        prev_close = false;
        k++;
    }
}

static bool bat_line_caret_cont(const uint8_t *p, uint32_t len,
                                uint32_t *caret_off)
{
    bool quote = false;
    uint32_t last = 0;
    bool any = false;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = p[i];
        if (quote) {
            if (c == '"') quote = false;
            continue;
        }
        if (c == '"') {
            quote = true;
            continue;
        }
        if (c == '^') {
            if (i + 1 < len) {
                i++;
                continue;
            }
            last = i;
            any = true;
            continue;
        }
        if (!is_space(c)) {
            last = i;
            any = true;
        }
    }
    if (any && !quote && p[last] == '^') {
        if (caret_off) *caret_off = last;
        return true;
    }
    return false;
}

static void bat_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    BatState *s = bat_state(d);
    if (s->overflow) {
        s->overflow = 0;
        s->len = 0;
        return;
    }
    if (s->len == 0) return;
    /* a caret line continues onto the next physical row: cmd escapes the
     * line break itself, so the trailing caret is dropped before the
     * next row's bytes are appended and the whole logical line is parsed
     * when it finally ends */
    uint32_t caret = 0;
    if (bat_line_caret_cont(s->buf, s->len, &caret)) {
        s->len = caret;
        return;
    }
    bat_parse_line(s, d, row, len, s->buf, s->len, emit);
    s->len = 0;
}

static bool label_name(const uint8_t *p, uint32_t len, char *out,
                       uint32_t cap)
{
    uint32_t i = 0;
    while (i < len && is_space(p[i])) i++;
    if (i < len && p[i] == '@') i++;
    if (i >= len || p[i] != ':') return false;
    if (i + 1 < len && p[i + 1] == ':') return false;
    i++;
    uint32_t n = 0;
    while (i < len && !is_space(p[i])) {
        if (n + 1 >= cap) return false;
        out[n++] = (char)lower(p[i++]);
    }
    if (n == 0) return false;
    out[n] = 0;
    return true;
}

static bool label_exists(char labels[][BAT_LABEL_NAME_MAX], int count,
                         const char *name)
{
    for (int i = 0; i < count; i++)
        if (strcmp(labels[i], name) == 0) return true;
    return false;
}

static void bat_add_label_ref(BrdDiag *d, char labels[][BAT_LABEL_NAME_MAX],
                              int label_count, int row, const uint8_t *p,
                              const BatTok *t, bool call, bool emit)
{
    if (!emit || t->kind != BAT_TOK_WORD) return;
    uint32_t start = t->start;
    uint32_t end = t->end;
    if (start >= end) return;
    if (p[start] == '"') return;
    for (uint32_t i = start; i < end; i++)
        if (p[i] == '%') return;

    if (call) {
        if (p[start] != ':') return;
        start++;
    } else if (p[start] == ':') {
        start++;
    }
    if (start >= end) return;

    char name[BAT_LABEL_NAME_MAX];
    uint32_t n = 0;
    while (start < end) {
        if (n + 1 >= sizeof(name)) return;
        name[n++] = (char)lower(p[start++]);
    }
    name[n] = 0;
    if (!call && n == 3 && memcmp(name, "eof", 3) == 0) return;
    if (label_exists(labels, label_count, name)) return;

    uint16_t code = call ? BRD_DIAG_BAT_CALL_MISSING_LABEL
                         : BRD_DIAG_BAT_GOTO_MISSING_LABEL;
    brd_diag_add_ex(d, (uint32_t)row, t->start, t->end, code,
                    BRD_DIAG_SPAN_EOF);
}

static void bat_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    BatState *s = bat_state(d);
    /* a logical line still pending at EOF is parsed here; `col` is the
     * last physical row's length for the span clamp */
    if (s->overflow) {
        s->overflow = 0;
        s->len = 0;
    }
    if (s->len != 0) {
        bat_parse_line(s, d, row, col, s->buf, s->len, emit);
        s->len = 0;
    }
    for (int i = 0; i < s->depth; i++) {
        const BatFrame *f = &s->stack[i];
        if (emit)
            brd_diag_add_ex(d, f->row, f->off, f->off + 1,
                            BRD_DIAG_BAT_UNCLOSED_BLOCK,
                            BRD_DIAG_SPAN_EOF);
    }
    if (!emit) return;

    char (*labels)[BAT_LABEL_NAME_MAX] =
        (char (*)[BAT_LABEL_NAME_MAX])calloc(BAT_LABEL_MAX,
                                             BAT_LABEL_NAME_MAX);
    if (!labels) return;
    int label_count = 0;
    bool labels_ok = true;
    BrdDoc *doc = d->doc;
    int rows = doc->line_count;

    for (int r = 0; r < rows && labels_ok; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        char name[BAT_LABEL_NAME_MAX];
        if (!label_name(lb.ptr, lb.len, name, sizeof(name))) continue;
        if (label_count >= BAT_LABEL_MAX) {
            labels_ok = false;
            break;
        }
        size_t n = strlen(name);
        memcpy(labels[label_count], name, n + 1);
        label_count++;
    }
    if (!labels_ok) {
        free(labels);
        return;
    }

    for (int r = 0; r < rows; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        const uint8_t *p = lb.ptr;
        uint32_t len = lb.len;
        uint32_t i = 0;
        while (i < len && is_space(p[i])) i++;
        if (i < len && p[i] == '@') i++;
        if (i >= len || p[i] == ':') continue;
        if (word_eq(p, i, i + 3 < len ? i + 3 : len, "rem")
            && (i + 3 >= len || is_space(p[i + 3])))
            continue;

        BatTok t[BAT_TOK_MAX];
        int n = bat_tokenize(p + i, len - i, t, BAT_TOK_MAX);
        if (n <= 0) continue;
        for (int k = 0; k < n; k++) {
            t[k].start += i;
            t[k].end += i;
        }

        bool cmd_start = true;
        for (int k = 0; k < n;) {
            const BatTok *tok = &t[k];
            if (tok->kind == BAT_TOK_SEP || tok->kind == BAT_TOK_LP
                || tok->kind == BAT_TOK_RP) {
                cmd_start = true;
                k++;
                continue;
            }
            if (tok->kind != BAT_TOK_WORD) {
                cmd_start = false;
                k++;
                continue;
            }
            if (!cmd_start) {
                k++;
                continue;
            }
            if (tok_word_eq(p, tok, "if")) {
                bool eb = false;
                k = bat_parse_if(s, d, r, len, p, t, n, k, false, &eb);
                cmd_start = true;
                continue;
            }
            if (tok_word_eq(p, tok, "for")) {
                bool eb = false;
                k = bat_parse_for(s, d, r, len, p, t, n, k, false, &eb);
                cmd_start = true;
                continue;
            }
            if (tok_word_eq(p, tok, "else")) {
                cmd_start = true;
                k++;
                continue;
            }
            bool goto_cmd = tok_word_eq(p, tok, "goto");
            bool call_cmd = tok_word_eq(p, tok, "call");
            if ((goto_cmd || call_cmd) && k + 1 < n)
                bat_add_label_ref(d, labels, label_count, r, p, &t[k + 1],
                                  call_cmd, emit);
            cmd_start = false;
            k += 2;
        }
    }
    free(labels);
}

static bool bat_state_clean(const BrdDiag *d)
{
    const BatState *s = (const BatState *)d->state;
    return s->len == 0 && s->depth <= BAT_CKPT_OPEN_MAX && !s->overflow;
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t bat_state_save(const BrdDiag *d, uint8_t *out)
{
    const BatState *s = (const BatState *)d->state;
    if (s->len != 0) return 0;
    out[0] = (uint8_t)(s->depth & 0xFF);
    out[1] = (uint8_t)((s->depth >> 8) & 0xFF);
    out[2] = s->depth_err;
    out[3] = 0;
    uint32_t n = 4;
    uint8_t stored = 0;
    for (int i = 0; i < s->depth && i < BAT_CKPT_OPEN_MAX; i++) {
        if (n + 8 > BRD_DIAG_CKPT_BLOB_MAX) break;
        wr32(out + n, s->stack[i].row);
        wr32(out + n + 4, s->stack[i].off);
        n += 8;
        stored++;
    }
    out[3] = stored;
    return (uint16_t)n;
}

static void bat_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                              int row, uint32_t off)
{
    BatState *s = bat_state(d);
    bat_init(d);
    if (!blob || len < 4) return;
    s->depth = (int)((uint16_t)blob[0] | ((uint16_t)blob[1] << 8));
    s->depth_err = blob[2];
    if (s->depth > BAT_DEPTH_MAX) s->depth = BAT_DEPTH_MAX;
    int stored = blob[3];
    uint16_t p = 4;
    for (int i = 0; i < s->depth; i++) {
        if (i < stored && p + 8 <= len) {
            s->stack[i].row = rd32(blob + p);
            s->stack[i].off = rd32(blob + p + 4);
            p += 8;
        } else {
            s->stack[i].row = (uint32_t)row;
            s->stack[i].off = off;
        }
    }
}

static const BrdDiagImpl k_bat_impl = {
    .state_size = sizeof(BatState),
    .init = bat_init,
    .scan = bat_scan,
    .row_end = bat_row_end,
    .eof = bat_eof,
    .state_clean = bat_state_clean,
    .state_save = bat_state_save,
    .state_restore = bat_state_restore,
};

const BrdDiagImpl *brd_diag_bat_impl(void)
{
    return &k_bat_impl;
}
