#include "brd_diag_internal.h"

#include <string.h>

/*
 * brd_diag_make.c — structural Makefile diagnostics: conditional and
 * define/endef balance, plus unclosed $(...) / ${...} references. Recipe
 * bodies are not parsed.
 */

#define MAKE_DEPTH_MAX 128
#define MAKE_CKPT_OPEN_MAX 24

enum { MAKE_IF = 0, MAKE_DEFINE = 1 };

typedef struct {
    uint32_t row;
    uint32_t off;
    uint8_t  kind;
    uint8_t  pad[3];
} MakeFrame;

typedef struct {
    uint32_t row;
    uint32_t off;
    uint8_t  close;
    uint8_t  pad[3];
} MakeVar;

typedef struct {
    uint8_t  cont;
    uint8_t  pad[3];
    int      depth;
    int      var_depth;
    MakeFrame stack[MAKE_DEPTH_MAX];
    MakeVar   vars[MAKE_DEPTH_MAX];
} MakeState;

static MakeState *make_state(BrdDiag *d)
{
    return (MakeState *)d->state;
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

static void make_init(BrdDiag *d)
{
    memset(d->state, 0, sizeof(MakeState));
}

static void make_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                      uint32_t len, bool emit)
{
    (void)d;
    (void)row;
    (void)off;
    (void)p;
    (void)len;
    (void)emit;
}

static bool word_is(const uint8_t *p, uint32_t start, uint32_t end,
                    const char *lit)
{
    size_t n = strlen(lit);
    if (end - start != n) return false;
    for (size_t i = 0; i < n; i++)
        if (lower(p[start + i]) != (uint8_t)lit[i]) return false;
    return true;
}

static bool line_cont(const uint8_t *p, uint32_t len)
{
    uint32_t e = len;
    while (e > 0 && is_space(p[e - 1])) e--;
    return e > 0 && p[e - 1] == '\\';
}

static bool make_var_scan(BrdDiag *d, int row, const uint8_t *p,
                          uint32_t len, bool emit)
{
    (void)emit;
    MakeState *s = make_state(d);
    bool comment = false;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = p[i];
        if (c == '#') {
            comment = true;
            break;
        }
        if (c == ')' || c == '}') {
            if (s->var_depth > 0
                && s->vars[s->var_depth - 1].close == c)
                s->var_depth--;
            continue;
        }
        if (c != '$') continue;
        if (i + 1 >= len) break;
        if (p[i + 1] == '$') {
            i++;
            continue;
        }
        uint8_t close = 0;
        if (p[i + 1] == '(') close = ')';
        else if (p[i + 1] == '{') close = '}';
        else continue;
        if (s->var_depth < MAKE_DEPTH_MAX) {
            s->vars[s->var_depth].row = (uint32_t)row;
            s->vars[s->var_depth].off = i;
            s->vars[s->var_depth].close = close;
            s->var_depth++;
        }
        i++;
    }
    return comment;
}

static void make_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    (void)len;
    MakeState *s = make_state(d);
    BrdLineBytes lb = brd_doc_line_bytes(d->doc, row);
    const uint8_t *p = lb.ptr;
    uint32_t n = lb.len;

    if (s->cont) {
        if (s->cont == 1 && make_var_scan(d, row, p, n, emit))
            s->cont = 2;
        if (line_cont(p, n)) return;
        s->cont = 0;
        return;
    }
    if (n > 0 && p[0] == '\t') return;

    uint32_t i = 0;
    while (i < n && is_space(p[i])) i++;
    if (i >= n || p[i] == '#') {
        if (line_cont(p, n)) s->cont = 2;
        return;
    }

    uint32_t e = i;
    while (e < n && !is_space(p[e])) e++;

    bool top_define = s->depth > 0
        && s->stack[s->depth - 1].kind == MAKE_DEFINE;

    if (word_is(p, i, e, "define")) {
        if (s->depth < MAKE_DEPTH_MAX) {
            s->stack[s->depth].row = (uint32_t)row;
            s->stack[s->depth].off = i;
            s->stack[s->depth].kind = MAKE_DEFINE;
            s->depth++;
        }
        bool comment = make_var_scan(d, row, p, n, emit);
        if (line_cont(p, n)) s->cont = comment ? 2 : 1;
        return;
    }
    if (word_is(p, i, e, "endef")) {
        if (s->depth == 0 || s->stack[s->depth - 1].kind != MAKE_DEFINE) {
            if (emit)
                brd_diag_add(d, (uint32_t)row, i, e,
                             BRD_DIAG_MAKE_UNEXPECTED_ENDEF);
        } else {
            s->depth--;
        }
        return;
    }
    if (top_define) return;

    if (word_is(p, i, e, "else")) {
        if (s->depth == 0 || s->stack[s->depth - 1].kind != MAKE_IF) {
            if (emit)
                brd_diag_add(d, (uint32_t)row, i, e,
                             BRD_DIAG_MAKE_ELSE_WITHOUT_IF);
        }
        make_var_scan(d, row, p, n, emit);
        return;
    }
    if (word_is(p, i, e, "endif")) {
        if (s->depth == 0 || s->stack[s->depth - 1].kind != MAKE_IF) {
            if (emit)
                brd_diag_add(d, (uint32_t)row, i, e,
                             BRD_DIAG_MAKE_UNEXPECTED_ENDIF);
        } else {
            s->depth--;
        }
        return;
    }
    if (word_is(p, i, e, "ifeq") || word_is(p, i, e, "ifneq")
        || word_is(p, i, e, "ifdef") || word_is(p, i, e, "ifndef")) {
        if (s->depth < MAKE_DEPTH_MAX) {
            s->stack[s->depth].row = (uint32_t)row;
            s->stack[s->depth].off = i;
            s->stack[s->depth].kind = MAKE_IF;
            s->depth++;
        }
    }

    bool comment = make_var_scan(d, row, p, n, emit);
    if (line_cont(p, n)) s->cont = comment ? 2 : 1;
}

static void make_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    (void)row;
    (void)col;
    MakeState *s = make_state(d);
    if (!emit) return;
    for (int i = 0; i < s->depth; i++) {
        const MakeFrame *f = &s->stack[i];
        uint16_t code = f->kind == MAKE_DEFINE
            ? BRD_DIAG_MAKE_UNCLOSED_DEFINE
            : BRD_DIAG_MAKE_UNCLOSED_CONDITIONAL;
        brd_diag_add_ex(d, f->row, f->off, f->off + 1, code,
                        BRD_DIAG_SPAN_EOF);
    }
    for (int i = 0; i < s->var_depth; i++) {
        const MakeVar *v = &s->vars[i];
        brd_diag_add_ex(d, v->row, v->off, v->off + 1,
                        BRD_DIAG_MAKE_UNCLOSED_VARIABLE,
                        BRD_DIAG_SPAN_EOF);
    }
}

static bool make_state_clean(const BrdDiag *d)
{
    const MakeState *s = (const MakeState *)d->state;
    return s->depth <= MAKE_CKPT_OPEN_MAX
        && s->var_depth <= MAKE_CKPT_OPEN_MAX;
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

static uint16_t make_state_save(const BrdDiag *d, uint8_t *out)
{
    const MakeState *s = (const MakeState *)d->state;
    if (s->depth > MAKE_CKPT_OPEN_MAX || s->var_depth > MAKE_CKPT_OPEN_MAX)
        return 0;
    out[0] = s->cont;
    out[1] = (uint8_t)s->depth;
    out[2] = (uint8_t)s->var_depth;
    out[3] = 0;
    uint32_t n = 4;
    for (int i = 0; i < s->depth; i++) {
        if (n + 9 > BRD_DIAG_CKPT_BLOB_MAX) return 0;
        wr32(out + n, s->stack[i].row);
        wr32(out + n + 4, s->stack[i].off);
        out[n + 8] = s->stack[i].kind;
        n += 9;
    }
    for (int i = 0; i < s->var_depth; i++) {
        if (n + 12 > BRD_DIAG_CKPT_BLOB_MAX) return 0;
        wr32(out + n, s->vars[i].row);
        wr32(out + n + 4, s->vars[i].off);
        out[n + 8] = s->vars[i].close;
        out[n + 9] = out[n + 10] = out[n + 11] = 0;
        n += 12;
    }
    return (uint16_t)n;
}

static void make_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                               int row, uint32_t off)
{
    MakeState *s = make_state(d);
    make_init(d);
    if (!blob || len < 4) return;
    s->cont = blob[0];
    if (s->cont > 2) s->cont = 0;
    s->depth = blob[1];
    s->var_depth = blob[2];
    if (s->depth > MAKE_DEPTH_MAX) s->depth = MAKE_DEPTH_MAX;
    if (s->var_depth > MAKE_DEPTH_MAX) s->var_depth = MAKE_DEPTH_MAX;
    uint16_t p = 4;
    for (int i = 0; i < s->depth; i++) {
        if (p + 9 <= len) {
            s->stack[i].row = rd32(blob + p);
            s->stack[i].off = rd32(blob + p + 4);
            s->stack[i].kind = blob[p + 8];
            p += 9;
        } else {
            s->stack[i].row = (uint32_t)row;
            s->stack[i].off = off;
            s->stack[i].kind = MAKE_IF;
        }
    }
    for (int i = 0; i < s->var_depth; i++) {
        if (p + 12 <= len) {
            s->vars[i].row = rd32(blob + p);
            s->vars[i].off = rd32(blob + p + 4);
            s->vars[i].close = blob[p + 8];
            p += 12;
        } else {
            s->vars[i].row = (uint32_t)row;
            s->vars[i].off = off;
            s->vars[i].close = ')';
        }
    }
}

static const BrdDiagImpl k_make_impl = {
    .state_size = sizeof(MakeState),
    .init = make_init,
    .scan = make_scan,
    .row_end = make_row_end,
    .eof = make_eof,
    .state_clean = make_state_clean,
    .state_save = make_state_save,
    .state_restore = make_state_restore,
};

const BrdDiagImpl *brd_diag_make_impl(void)
{
    return &k_make_impl;
}
