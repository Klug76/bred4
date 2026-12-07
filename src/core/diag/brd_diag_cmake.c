#include "brd_diag_internal.h"

#include <string.h>

/*
 * brd_diag_cmake.c — structural CMake diagnostics: command parentheses,
 * quoted/bracket arguments and block commands (if/foreach/while/function/
 * macro/block).
 */

#define CMK_DEPTH_MAX 128
#define CMK_CKPT_OPEN_MAX 24
#define CMK_WORD_MAX 24

enum {
    CMK_BLOCK_IF = 1,
    CMK_BLOCK_FOREACH,
    CMK_BLOCK_WHILE,
    CMK_BLOCK_FUNCTION,
    CMK_BLOCK_MACRO,
    CMK_BLOCK_BLOCK,
};

typedef struct {
    uint32_t row;
    uint32_t off;
    uint8_t  kind;
    uint8_t  pad[3];
} CmkFrame;

typedef struct {
    uint8_t  quote;
    uint8_t  esc;
    uint8_t  comment;
    uint8_t  bracket;
    uint8_t  bracket_eq;
    uint8_t  at_cmd;
    uint8_t  word_len;
    uint8_t  word_overflow;
    uint32_t quote_row, quote_off;
    uint32_t bracket_row, bracket_off;
    uint32_t word_row, word_off;
    char     word[CMK_WORD_MAX];
    int      pdepth;
    int      bdepth;
    CmkFrame pstack[CMK_DEPTH_MAX];
    CmkFrame bstack[CMK_DEPTH_MAX];
} CmkState;

static CmkState *cmk_state(BrdDiag *d)
{
    return (CmkState *)d->state;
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

static void cmk_init(BrdDiag *d)
{
    memset(d->state, 0, sizeof(CmkState));
    CmkState *s = cmk_state(d);
    s->at_cmd = 1;
    s->word_row = 0;
    s->word_off = 0;
}

static bool word_eq(const CmkState *s, const char *lit)
{
    size_t n = strlen(lit);
    if (s->word_overflow || s->word_len != n) return false;
    for (size_t i = 0; i < n; i++)
        if (lower((uint8_t)s->word[i]) != (uint8_t)lit[i]) return false;
    return true;
}

static int block_kind(const CmkState *s)
{
    if (word_eq(s, "if")) return CMK_BLOCK_IF;
    if (word_eq(s, "foreach")) return CMK_BLOCK_FOREACH;
    if (word_eq(s, "while")) return CMK_BLOCK_WHILE;
    if (word_eq(s, "function")) return CMK_BLOCK_FUNCTION;
    if (word_eq(s, "macro")) return CMK_BLOCK_MACRO;
    if (word_eq(s, "block")) return CMK_BLOCK_BLOCK;
    return 0;
}

static int close_kind(const CmkState *s)
{
    if (word_eq(s, "endif")) return CMK_BLOCK_IF;
    if (word_eq(s, "endforeach")) return CMK_BLOCK_FOREACH;
    if (word_eq(s, "endwhile")) return CMK_BLOCK_WHILE;
    if (word_eq(s, "endfunction")) return CMK_BLOCK_FUNCTION;
    if (word_eq(s, "endmacro")) return CMK_BLOCK_MACRO;
    if (word_eq(s, "endblock")) return CMK_BLOCK_BLOCK;
    return 0;
}

/* Detects a CMake bracket open at `i` ("[" "="* "["); returns the index
 * after it, or 0. */
static uint32_t bracket_open(const uint8_t *p, uint32_t len, uint32_t i,
                             uint8_t *eq)
{
    if (i >= len || p[i] != '[') return 0;
    uint32_t j = i + 1;
    uint32_t n = 0;
    while (j < len && p[j] == '=') {
        j++;
        n++;
    }
    if (j >= len || p[j] != '[' || n > 8) return 0;
    *eq = (uint8_t)n;
    return j + 1;
}

static bool bracket_close(const uint8_t *p, uint32_t len, uint32_t i,
                          uint8_t eq, uint32_t *after)
{
    if (i >= len || p[i] != ']') return false;
    uint32_t j = i + 1;
    for (uint32_t k = 0; k < eq; k++)
        if (j >= len || p[j++] != '=') return false;
    if (j >= len || p[j] != ']') return false;
    *after = j + 1;
    return true;
}

static void cmk_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                     uint32_t len, bool emit)
{
    CmkState *s = cmk_state(d);
    if (s->comment) return;

    uint32_t i = 0;
    while (i < len) {
        uint8_t c = p[i];
        if (s->bracket) {
            uint32_t after = 0;
            if (bracket_close(p, len, i, s->bracket_eq, &after)) {
                s->bracket = 0;
                i = after;
            } else {
                i++;
            }
            continue;
        }
        if (s->esc) {
            s->esc = 0;
            i++;
            continue;
        }
        if (s->quote) {
            if (c == '\\') s->esc = 1;
            else if (c == '"') s->quote = 0;
            i++;
            continue;
        }
        if (c == '#') {
            uint8_t eq = 0;
            uint32_t after = 0;
            if (i + 1 < len && p[i + 1] == '[')
                after = bracket_open(p, len, i + 1, &eq);
            if (after) {
                s->bracket = 1;
                s->bracket_eq = eq;
                s->bracket_row = (uint32_t)row;
                s->bracket_off = off + i;
                i = after;
                continue;
            }
            s->comment = 1;
            return;
        }
        if (c == '"') {
            s->quote = 1;
            s->quote_row = (uint32_t)row;
            s->quote_off = off + i;
            i++;
            continue;
        }
        if (c == '[') {
            uint8_t eq = 0;
            uint32_t after = bracket_open(p, len, i, &eq);
            if (after) {
                s->bracket = 1;
                s->bracket_eq = eq;
                s->bracket_row = (uint32_t)row;
                s->bracket_off = off + i;
                i = after;
                continue;
            }
        }
        if (c == '(') {
            if (s->at_cmd && !s->word_overflow && s->word_len > 0) {
                int open = block_kind(s);
                int close = close_kind(s);
                if (open) {
                    if (s->bdepth < CMK_DEPTH_MAX) {
                        s->bstack[s->bdepth].row = s->word_row;
                        s->bstack[s->bdepth].off = s->word_off;
                        s->bstack[s->bdepth].kind = (uint8_t)open;
                        s->bdepth++;
                    }
                } else if (close) {
                    if (s->bdepth == 0) {
                        if (emit)
                            brd_diag_add(d, s->word_row, s->word_off,
                                         s->word_off + s->word_len,
                                         BRD_DIAG_CMAKE_UNEXPECTED_BLOCK_END);
                    } else {
                        CmkFrame *top = &s->bstack[s->bdepth - 1];
                        if (top->kind != close && emit)
                            brd_diag_add(d, s->word_row, s->word_off,
                                         s->word_off + s->word_len,
                                         BRD_DIAG_CMAKE_MISMATCHED_BLOCK_END);
                        s->bdepth--;
                    }
                }
            }
            if (s->pdepth < CMK_DEPTH_MAX) {
                s->pstack[s->pdepth].row = (uint32_t)row;
                s->pstack[s->pdepth].off = off + i;
                s->pstack[s->pdepth].kind = 0;
                s->pdepth++;
            }
            s->at_cmd = 0;
            s->word_len = 0;
            s->word_overflow = 0;
            i++;
            continue;
        }
        if (c == ')') {
            if (s->pdepth == 0) {
                if (emit)
                    brd_diag_add(d, (uint32_t)row, off + i, off + i + 1,
                                 BRD_DIAG_CMAKE_STRAY_CLOSE);
            } else {
                s->pdepth--;
            }
            s->at_cmd = s->pdepth == 0;
            s->word_len = 0;
            s->word_overflow = 0;
            i++;
            continue;
        }
        if (is_space(c)) {
            i++;
            continue;
        }
        if (s->at_cmd) {
            uint8_t ch = (uint8_t)c;
            bool ident = (ch >= 'a' && ch <= 'z')
                || (ch >= 'A' && ch <= 'Z') || ch == '_';
            if (ident) {
                if (s->word_len == 0) {
                    s->word_row = (uint32_t)row;
                    s->word_off = off + i;
                }
                if (s->word_len + 1 < CMK_WORD_MAX)
                    s->word[s->word_len++] = (char)ch;
                else
                    s->word_overflow = 1;
                i++;
                continue;
            }
            s->at_cmd = 0;
            s->word_len = 0;
            s->word_overflow = 0;
        }
        i++;
    }
}

static void cmk_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    (void)row;
    (void)len;
    (void)emit;
    CmkState *s = cmk_state(d);
    s->comment = 0;
    s->word_len = 0;
    s->word_overflow = 0;
    if (s->pdepth == 0) s->at_cmd = 1;
}

static void cmk_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    (void)row;
    (void)col;
    CmkState *s = cmk_state(d);
    if (!emit) return;
    if (s->quote)
        brd_diag_add_ex(d, s->quote_row, s->quote_off,
                        s->quote_off + 1,
                        BRD_DIAG_CMAKE_UNTERMINATED_STRING,
                        BRD_DIAG_SPAN_EOF);
    if (s->bracket)
        brd_diag_add_ex(d, s->bracket_row, s->bracket_off,
                        s->bracket_off + 1,
                        BRD_DIAG_CMAKE_UNCLOSED_BRACKET,
                        BRD_DIAG_SPAN_EOF);
    for (int i = 0; i < s->pdepth; i++) {
        const CmkFrame *f = &s->pstack[i];
        brd_diag_add_ex(d, f->row, f->off, f->off + 1,
                        BRD_DIAG_CMAKE_UNCLOSED_PAREN,
                        BRD_DIAG_SPAN_EOF);
    }
    for (int i = 0; i < s->bdepth; i++) {
        const CmkFrame *f = &s->bstack[i];
        brd_diag_add_ex(d, f->row, f->off, f->off + 1,
                        BRD_DIAG_CMAKE_UNCLOSED_BLOCK,
                        BRD_DIAG_SPAN_EOF);
    }
}

static bool cmk_state_clean(const BrdDiag *d)
{
    const CmkState *s = (const CmkState *)d->state;
    return s->pdepth <= CMK_CKPT_OPEN_MAX
        && s->bdepth <= CMK_CKPT_OPEN_MAX;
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

static uint16_t cmk_state_save(const BrdDiag *d, uint8_t *out)
{
    const CmkState *s = (const CmkState *)d->state;
    out[0] = s->quote;
    out[1] = s->esc;
    out[2] = s->comment;
    out[3] = s->bracket;
    out[4] = s->bracket_eq;
    out[5] = s->at_cmd;
    out[6] = (uint8_t)(s->pdepth & 0xFF);
    out[7] = (uint8_t)(s->bdepth & 0xFF);
    wr32(out + 8, s->quote_row);
    wr32(out + 12, s->quote_off);
    wr32(out + 16, s->bracket_row);
    wr32(out + 20, s->bracket_off);
    uint32_t n = 24;
    uint8_t pstored = 0, bstored = 0;
    for (int i = 0; i < s->pdepth && i < CMK_CKPT_OPEN_MAX; i++) {
        if (n + 8 > BRD_DIAG_CKPT_BLOB_MAX) break;
        wr32(out + n, s->pstack[i].row);
        wr32(out + n + 4, s->pstack[i].off);
        n += 8;
        pstored++;
    }
    for (int i = 0; i < s->bdepth && i < CMK_CKPT_OPEN_MAX; i++) {
        if (n + 9 > BRD_DIAG_CKPT_BLOB_MAX) break;
        wr32(out + n, s->bstack[i].row);
        wr32(out + n + 4, s->bstack[i].off);
        out[n + 8] = s->bstack[i].kind;
        n += 9;
        bstored++;
    }
    out[6] = pstored;
    out[7] = bstored;
    return (uint16_t)n;
}

static void cmk_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                              int row, uint32_t off)
{
    CmkState *s = cmk_state(d);
    cmk_init(d);
    if (!blob || len < 24) return;
    s->quote = blob[0];
    s->esc = blob[1];
    s->comment = blob[2];
    s->bracket = blob[3];
    s->bracket_eq = blob[4];
    s->at_cmd = blob[5];
    s->pdepth = blob[6];
    s->bdepth = blob[7];
    s->quote_row = rd32(blob + 8);
    s->quote_off = rd32(blob + 12);
    s->bracket_row = rd32(blob + 16);
    s->bracket_off = rd32(blob + 20);
    uint16_t p = 24;
    for (int i = 0; i < s->pdepth; i++) {
        if (p + 8 <= len) {
            s->pstack[i].row = rd32(blob + p);
            s->pstack[i].off = rd32(blob + p + 4);
            s->pstack[i].kind = 0;
            p += 8;
        } else {
            s->pstack[i].row = (uint32_t)row;
            s->pstack[i].off = off;
            s->pstack[i].kind = 0;
        }
    }
    for (int i = 0; i < s->bdepth; i++) {
        if (p + 9 <= len) {
            s->bstack[i].row = rd32(blob + p);
            s->bstack[i].off = rd32(blob + p + 4);
            s->bstack[i].kind = blob[p + 8];
            p += 9;
        } else {
            s->bstack[i].row = (uint32_t)row;
            s->bstack[i].off = off;
            s->bstack[i].kind = CMK_BLOCK_IF;
        }
    }
}

static const BrdDiagImpl k_cmake_impl = {
    .state_size = sizeof(CmkState),
    .init = cmk_init,
    .scan = cmk_scan,
    .row_end = cmk_row_end,
    .eof = cmk_eof,
    .state_clean = cmk_state_clean,
    .state_save = cmk_state_save,
    .state_restore = cmk_state_restore,
};

const BrdDiagImpl *brd_diag_cmake_impl(void)
{
    return &k_cmake_impl;
}
