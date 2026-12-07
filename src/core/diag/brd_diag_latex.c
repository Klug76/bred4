#include "brd_diag_internal.h"

#include <string.h>

/*
 * brd_diag_latex.c — structural LaTeX diagnostics: environment stack,
 * brace balance and math delimiters. Comments, \verb and verbatim-like
 * environments (verbatim, lstlisting, minted, alltt, comment,
 * filecontents) are skipped.
 */

#define LTX_DEPTH_MAX 64
#define LTX_CKPT_OPEN_MAX 16
#define LTX_NAME_MAX 32

typedef struct {
    uint32_t row;
    uint32_t off;
    uint8_t  name_len;
    uint8_t  pad[3];
    char     name[LTX_NAME_MAX];
} LtxEnv;

typedef struct {
    uint32_t row;
    uint32_t off;
} LtxBrace;

typedef struct {
    uint8_t  verbatim;
    uint8_t  math;
    uint8_t  pad[2];
    uint32_t math_row;
    uint32_t math_off;
    int      edepth;
    int      bdepth;
    LtxEnv   env[LTX_DEPTH_MAX];
    LtxBrace braces[LTX_DEPTH_MAX];
} LtxState;

static LtxState *ltx_state(BrdDiag *d)
{
    return (LtxState *)d->state;
}

static void ltx_init(BrdDiag *d)
{
    memset(d->state, 0, sizeof(LtxState));
}

static void ltx_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                     uint32_t len, bool emit)
{
    (void)d;
    (void)row;
    (void)off;
    (void)p;
    (void)len;
    (void)emit;
}

static bool ltx_letter(uint8_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '@';
}

static bool ltx_space(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'
        || c == '\v';
}

static bool ltx_escaped_comment(const uint8_t *p, uint32_t i)
{
    uint32_t n = 0;
    while (i > n && p[i - n - 1] == '\\') n++;
    return (n & 1u) != 0;
}

static bool skip_env(const char *name, uint8_t len)
{
    while (len > 0 && name[len - 1] == '*') len--;
    static const char *const names[] = {
        "verbatim", "Verbatim", "lstlisting", "minted", "alltt", "comment",
        "filecontents",
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        size_t n = strlen(names[i]);
        if (len == n && memcmp(name, names[i], n) == 0) return true;
    }
    return false;
}

static bool env_end_at(const uint8_t *p, uint32_t n, uint32_t i,
                       const LtxEnv *e, uint32_t *after)
{
    if (i + 5 > n || p[i] != '\\') return false;
    if (memcmp(p + i + 1, "end", 3) != 0) return false;
    uint32_t k = i + 4;
    while (k < n && ltx_space(p[k])) k++;
    if (k >= n || p[k] != '{') return false;
    k++;
    if (k + e->name_len >= n || memcmp(p + k, e->name, e->name_len) != 0)
        return false;
    k += e->name_len;
    if (k >= n || p[k] != '}') return false;
    *after = k + 1;
    return true;
}

static void ltx_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    (void)len;
    LtxState *s = ltx_state(d);
    BrdLineBytes lb = brd_doc_line_bytes(d->doc, row);
    const uint8_t *p = lb.ptr;
    uint32_t n = lb.len;
    uint32_t i = 0;

    while (i < n) {
        if (s->verbatim) {
            if (s->edepth > 0) {
                uint32_t after = 0;
                if (env_end_at(p, n, i, &s->env[s->edepth - 1], &after)) {
                    s->edepth--;
                    s->verbatim = 0;
                    i = after;
                    continue;
                }
            }
            return;
        }
        uint8_t c = p[i];
        if (c == '%' && !ltx_escaped_comment(p, i)) break;
        if (c == '\\') {
            if (i + 1 >= n) return;
            uint8_t n1 = p[i + 1];
            if (n1 == '(' || n1 == ')' || n1 == '[' || n1 == ']') {
                if (n1 == '(' && s->math == 0) {
                    s->math = 3;
                    s->math_row = (uint32_t)row;
                    s->math_off = i;
                } else if (n1 == ')' && s->math == 3) {
                    s->math = 0;
                } else if (n1 == '[' && s->math == 0) {
                    s->math = 4;
                    s->math_row = (uint32_t)row;
                    s->math_off = i;
                } else if (n1 == ']' && s->math == 4) {
                    s->math = 0;
                }
                i += 2;
                continue;
            }
            if (n1 == '{' || n1 == '}') {
                i += 2;
                continue;
            }
            uint32_t w = i + 1;
            while (w < n && ltx_letter(p[w])) w++;
            uint32_t wl = w - (i + 1);
            if (wl == 4 && memcmp(p + i + 1, "verb", 4) == 0) {
                uint32_t pos = w;
                if (pos < n && p[pos] == '*') pos++;
                if (pos < n) {
                    uint8_t delim = p[pos];
                    pos++;
                    while (pos < n && p[pos] != delim) pos++;
                    if (pos < n) pos++;
                }
                i = pos;
                continue;
            }
            if ((wl == 5 && memcmp(p + i + 1, "begin", 5) == 0)
                || (wl == 3 && memcmp(p + i + 1, "end", 3) == 0)) {
                bool begin = wl == 5;
                uint32_t k = w;
                while (k < n && ltx_space(p[k])) k++;
                if (k < n && p[k] == '{') {
                    k++;
                    uint32_t ns = k;
                    while (k < n && p[k] != '}') k++;
                    if (k < n) {
                        uint32_t nl = k - ns;
                        if (nl > LTX_NAME_MAX - 1) nl = LTX_NAME_MAX - 1;
                        if (begin) {
                            if (s->edepth < LTX_DEPTH_MAX) {
                                LtxEnv *e = &s->env[s->edepth];
                                e->row = (uint32_t)row;
                                e->off = i;
                                e->name_len = (uint8_t)nl;
                                memcpy(e->name, p + ns, nl);
                                e->name[nl] = 0;
                                s->edepth++;
                                if (skip_env(e->name, e->name_len))
                                    s->verbatim = 1;
                            }
                        } else {
                            if (s->edepth == 0) {
                                if (emit)
                                    brd_diag_add(d, (uint32_t)row, i, k + 1,
                                                 BRD_DIAG_LATEX_UNEXPECTED_ENV_END);
                            } else {
                                LtxEnv *top = &s->env[s->edepth - 1];
                                bool same = top->name_len == nl
                                    && memcmp(top->name, p + ns, nl) == 0;
                                if (!same && emit)
                                    brd_diag_add(d, (uint32_t)row, i, k + 1,
                                                 BRD_DIAG_LATEX_MISMATCHED_ENV);
                                s->edepth--;
                            }
                        }
                        i = k + 1;
                        continue;
                    }
                }
            }
            i = w > i ? w : i + 1;
            continue;
        }
        if (c == '$') {
            bool dbl = i + 1 < n && p[i + 1] == '$';
            if (dbl) {
                if (s->math == 0) {
                    s->math = 2;
                    s->math_row = (uint32_t)row;
                    s->math_off = i;
                    i += 2;
                } else if (s->math == 2) {
                    s->math = 0;
                    i += 2;
                } else if (s->math == 1) {
                    s->math = 0;
                    i++;
                } else {
                    i += 2;
                }
            } else {
                if (s->math == 0) {
                    s->math = 1;
                    s->math_row = (uint32_t)row;
                    s->math_off = i;
                } else if (s->math == 1) {
                    s->math = 0;
                }
                i++;
            }
            continue;
        }
        if (c == '{') {
            if (s->bdepth < LTX_DEPTH_MAX) {
                s->braces[s->bdepth].row = (uint32_t)row;
                s->braces[s->bdepth].off = i;
                s->bdepth++;
            }
            i++;
            continue;
        }
        if (c == '}') {
            if (s->bdepth == 0) {
                if (emit)
                    brd_diag_add(d, (uint32_t)row, i, i + 1,
                                 BRD_DIAG_LATEX_STRAY_BRACE);
            } else {
                s->bdepth--;
            }
            i++;
            continue;
        }
        i++;
    }
}

static void ltx_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    (void)row;
    (void)col;
    LtxState *s = ltx_state(d);
    if (!emit) return;
    if (s->math)
        brd_diag_add_ex(d, s->math_row, s->math_off, s->math_off + 1,
                        BRD_DIAG_LATEX_UNCLOSED_MATH,
                        BRD_DIAG_SPAN_EOF);
    for (int i = 0; i < s->edepth; i++) {
        const LtxEnv *e = &s->env[i];
        brd_diag_add_ex(d, e->row, e->off, e->off + 1,
                        BRD_DIAG_LATEX_UNCLOSED_ENV,
                        BRD_DIAG_SPAN_EOF);
    }
    for (int i = 0; i < s->bdepth; i++) {
        const LtxBrace *b = &s->braces[i];
        brd_diag_add_ex(d, b->row, b->off, b->off + 1,
                        BRD_DIAG_LATEX_UNCLOSED_BRACE,
                        BRD_DIAG_SPAN_EOF);
    }
}

static bool ltx_state_clean(const BrdDiag *d)
{
    const LtxState *s = (const LtxState *)d->state;
    return s->edepth <= LTX_CKPT_OPEN_MAX
        && s->bdepth <= LTX_CKPT_OPEN_MAX;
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

static uint16_t ltx_state_save(const BrdDiag *d, uint8_t *out)
{
    const LtxState *s = (const LtxState *)d->state;
    if (s->edepth > LTX_CKPT_OPEN_MAX || s->bdepth > LTX_CKPT_OPEN_MAX)
        return 0;
    out[0] = s->verbatim;
    out[1] = s->math;
    out[2] = (uint8_t)s->edepth;
    out[3] = (uint8_t)s->bdepth;
    wr32(out + 4, s->math_row);
    wr32(out + 8, s->math_off);
    uint32_t n = 12;
    for (int i = 0; i < s->edepth; i++) {
        const LtxEnv *e = &s->env[i];
        if (n + 40 > BRD_DIAG_CKPT_BLOB_MAX) return 0;
        wr32(out + n, e->row);
        wr32(out + n + 4, e->off);
        out[n + 8] = e->name_len;
        memcpy(out + n + 9, e->name, e->name_len);
        n += 9u + e->name_len;
    }
    for (int i = 0; i < s->bdepth; i++) {
        if (n + 8 > BRD_DIAG_CKPT_BLOB_MAX) return 0;
        wr32(out + n, s->braces[i].row);
        wr32(out + n + 4, s->braces[i].off);
        n += 8;
    }
    return (uint16_t)n;
}

static void ltx_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                              int row, uint32_t off)
{
    (void)row;
    (void)off;
    LtxState *s = ltx_state(d);
    ltx_init(d);
    if (!blob || len < 12) return;
    s->verbatim = blob[0];
    s->math = blob[1];
    s->edepth = blob[2];
    s->bdepth = blob[3];
    s->math_row = rd32(blob + 4);
    s->math_off = rd32(blob + 8);
    if (s->edepth > LTX_DEPTH_MAX) s->edepth = LTX_DEPTH_MAX;
    if (s->bdepth > LTX_DEPTH_MAX) s->bdepth = LTX_DEPTH_MAX;
    uint16_t p = 12;
    for (int i = 0; i < s->edepth; i++) {
        if (p + 9 <= len) {
            s->env[i].row = rd32(blob + p);
            s->env[i].off = rd32(blob + p + 4);
            s->env[i].name_len = blob[p + 8];
            if (s->env[i].name_len > LTX_NAME_MAX - 1)
                s->env[i].name_len = LTX_NAME_MAX - 1;
            if (p + 9u + s->env[i].name_len > len)
                s->env[i].name_len = 0;
            memcpy(s->env[i].name, blob + p + 9, s->env[i].name_len);
            s->env[i].name[s->env[i].name_len] = 0;
            p += 9u + s->env[i].name_len;
        } else {
            s->env[i].row = 0;
            s->env[i].off = 0;
            s->env[i].name_len = 0;
            s->env[i].name[0] = 0;
        }
    }
    for (int i = 0; i < s->bdepth; i++) {
        if (p + 8 <= len) {
            s->braces[i].row = rd32(blob + p);
            s->braces[i].off = rd32(blob + p + 4);
            p += 8;
        } else {
            s->braces[i].row = 0;
            s->braces[i].off = 0;
        }
    }
}

static const BrdDiagImpl k_latex_impl = {
    .state_size = sizeof(LtxState),
    .init = ltx_init,
    .scan = ltx_scan,
    .row_end = ltx_row_end,
    .eof = ltx_eof,
    .state_clean = ltx_state_clean,
    .state_save = ltx_state_save,
    .state_restore = ltx_state_restore,
};

const BrdDiagImpl *brd_diag_latex_impl(void)
{
    return &k_latex_impl;
}
