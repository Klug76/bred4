#include "brd_diag_internal.h"

#include <string.h>

/*
 * brd_diag_reg.c — structural Windows Registry (.reg) diagnostics:
 * header, sections, value shape and data types. Values and UTF-16
 * payloads are not decoded.
 */

#define REG_LINE_MAX 16384u

typedef struct {
    uint8_t  buf[REG_LINE_MAX];
    uint32_t len;
    uint32_t seg_start;
    uint8_t  overflow;
    uint8_t  header;      /* 0 unseen, 1 present, 2 missing reported */
    uint8_t  in_section;
    uint8_t  cont;
    int      cont_row;
} RegState;

static RegState *reg_state(BrdDiag *d)
{
    return (RegState *)d->state;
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

static bool ci_eq(const uint8_t *p, uint32_t len, const char *lit)
{
    size_t n = strlen(lit);
    if (len != n) return false;
    for (size_t i = 0; i < n; i++)
        if (lower(p[i]) != lower((uint8_t)lit[i])) return false;
    return true;
}

static void reg_init(BrdDiag *d)
{
    memset(d->state, 0, sizeof(RegState));
    reg_state(d)->cont_row = -1;
}

static void reg_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                     uint32_t len, bool emit)
{
    (void)row;
    (void)off;
    (void)emit;
    RegState *s = reg_state(d);
    if (s->overflow || len == 0) return;
    if (s->len + len > REG_LINE_MAX) {
        s->overflow = 1;
        return;
    }
    memcpy(s->buf + s->len, p, len);
    s->len += len;
}

static bool reg_line_cont(const uint8_t *p, uint32_t len)
{
    bool quote = false;
    bool esc = false;
    uint32_t last = 0;
    bool any = false;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = p[i];
        if (esc) {
            esc = false;
            continue;
        }
        if (quote && c == '\\') {
            esc = true;
            continue;
        }
        if (c == '"') {
            quote = !quote;
            continue;
        }
        if (!is_space(c)) {
            last = i;
            any = true;
        }
    }
    return any && !quote && p[last] == '\\';
}

static void reg_add(BrdDiag *d, int row, const RegState *s, uint32_t row_len,
                    uint32_t start, uint32_t end, uint16_t code)
{
    uint32_t a = start >= s->seg_start ? start - s->seg_start : 0;
    uint32_t b = end >= s->seg_start ? end - s->seg_start : 0;
    if (a > row_len) a = row_len;
    if (b > row_len) b = row_len;
    if (b < a) b = a;
    brd_diag_add(d, (uint32_t)row, a, b, code);
}

static bool hex_digit(uint8_t c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')
        || (c >= 'A' && c <= 'F');
}

static bool valid_dword(const uint8_t *p, uint32_t start, uint32_t end)
{
    while (start < end && is_space(p[start])) start++;
    while (end > start && is_space(p[end - 1])) end--;
    if (start >= end || end - start > 8) return false;
    for (uint32_t i = start; i < end; i++)
        if (!hex_digit(p[i])) return false;
    return true;
}

static bool valid_hex(const uint8_t *p, uint32_t start, uint32_t end)
{
    uint32_t i = start;
    for (;;) {
        while (i < end && (is_space(p[i]) || p[i] == '\\')) i++;
        if (i >= end) return true;
        if (!hex_digit(p[i]) || i + 1 >= end || !hex_digit(p[i + 1]))
            return false;
        i += 2;
        while (i < end && (is_space(p[i]) || p[i] == '\\')) i++;
        if (i >= end) return true;
        if (p[i] == ',') {
            i++;
            continue;
        }
        return false;
    }
}

/* Quoted string starting at `start` (the opening quote). Returns the index
 * after the closing quote, or 0 when unterminated. */
static uint32_t quoted_end(const uint8_t *p, uint32_t start, uint32_t len)
{
    uint32_t i = start + 1;
    while (i < len) {
        if (p[i] == '\\' && i + 1 < len) {
            i += 2;
            continue;
        }
        if (p[i] == '"') return i + 1;
        i++;
    }
    return 0;
}

static void reg_parse(BrdDiag *d, int row, uint32_t row_len, const uint8_t *p,
                      uint32_t len, bool emit)
{
    RegState *s = reg_state(d);
    uint32_t i = 0;
    while (i < len && is_space(p[i])) i++;
    if (i >= len) return;
    if (p[i] == ';') return;

    if (s->header == 0) {
        uint32_t e = len;
        while (e > i && is_space(p[e - 1])) e--;
        if (ci_eq(p + i, e - i, "Windows Registry Editor Version 5.00")
            || ci_eq(p + i, e - i, "REGEDIT4")) {
            s->header = 1;
            return;
        }
        s->header = 2;
        if (emit) reg_add(d, row, s, row_len, i, i + 1,
                          BRD_DIAG_REG_MISSING_HEADER);
    }

    if (p[i] == '[') {
        uint32_t close = i + 1;
        while (close < len && p[close] != ']') close++;
        if (close >= len) {
            if (emit) reg_add(d, row, s, row_len, i, i + 1,
                              BRD_DIAG_REG_UNCLOSED_SECTION);
            s->in_section = 0;
            return;
        }
        s->in_section = 1;
        return;
    }

    if (!s->in_section) {
        if (emit) reg_add(d, row, s, row_len, i, i + 1,
                          BRD_DIAG_REG_INVALID_LINE);
        return;
    }

    uint32_t key_end = 0;
    if (p[i] == '@') {
        key_end = i + 1;
    } else if (p[i] == '"') {
        key_end = quoted_end(p, i, len);
        if (key_end == 0) {
            if (emit) reg_add(d, row, s, row_len, i, i + 1,
                              BRD_DIAG_REG_UNCLOSED_STRING);
            return;
        }
    } else {
        if (emit) reg_add(d, row, s, row_len, i, i + 1,
                          BRD_DIAG_REG_INVALID_LINE);
        return;
    }

    uint32_t eq = key_end;
    while (eq < len && is_space(p[eq])) eq++;
    if (eq >= len || p[eq] != '=') {
        if (emit) reg_add(d, row, s, row_len,
                          key_end > i ? key_end - 1 : i, key_end,
                          BRD_DIAG_REG_INVALID_LINE);
        return;
    }
    uint32_t v = eq + 1;
    while (v < len && is_space(p[v])) v++;
    uint32_t ve = len;
    while (ve > v && is_space(p[ve - 1])) ve--;
    if (v >= ve) {
        if (emit) reg_add(d, row, s, row_len, v, v,
                          BRD_DIAG_REG_INVALID_TYPE);
        return;
    }

    if (p[v] == '-' && v + 1 == ve) return;
    if (p[v] == '"') {
        uint32_t end = quoted_end(p, v, len);
        if (end == 0 && emit)
            reg_add(d, row, s, row_len, v, v + 1,
                    BRD_DIAG_REG_UNCLOSED_STRING);
        return;
    }
    if (ci_eq(p + v, ve - v > 6 ? 6 : ve - v, "dword:")) {
        if (!valid_dword(p, v + 6, ve) && emit)
            reg_add(d, row, s, row_len, v, ve,
                    BRD_DIAG_REG_INVALID_DWORD);
        return;
    }
    if (ci_eq(p + v, ve - v > 4 ? 4 : ve - v, "hex:")) {
        if (!valid_hex(p, v + 4, ve) && emit)
            reg_add(d, row, s, row_len, v, ve, BRD_DIAG_REG_INVALID_HEX);
        return;
    }
    if (ve - v >= 5 && ci_eq(p + v, 4, "hex(")) {
        uint32_t k = v + 4;
        if (k >= ve || !(hex_digit(p[k]) || p[k] == 'b' || p[k] == 'B')) {
            if (emit) reg_add(d, row, s, row_len, v, ve,
                              BRD_DIAG_REG_INVALID_TYPE);
            return;
        }
        k++;
        if (k >= ve || p[k] != ')') {
            if (emit) reg_add(d, row, s, row_len, v, ve,
                              BRD_DIAG_REG_INVALID_TYPE);
            return;
        }
        k++;
        if (k >= ve || p[k] != ':') {
            if (emit) reg_add(d, row, s, row_len, v, ve,
                              BRD_DIAG_REG_INVALID_TYPE);
            return;
        }
        if (!valid_hex(p, k + 1, ve) && emit)
            reg_add(d, row, s, row_len, v, ve, BRD_DIAG_REG_INVALID_HEX);
        return;
    }
    if (emit)
        reg_add(d, row, s, row_len, v, ve, BRD_DIAG_REG_INVALID_TYPE);
}

static void reg_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    RegState *s = reg_state(d);
    if (s->overflow) {
        s->overflow = 0;
        s->len = 0;
        s->seg_start = 0;
        s->cont = 0;
        return;
    }
    if (s->len == 0) return;
    if (len == 0 && s->cont) return;

    uint32_t cur_len = len;
    const uint8_t *cur = s->buf + s->seg_start;
    if (cur_len > s->len - s->seg_start)
        cur_len = s->len - s->seg_start;
    if (reg_line_cont(cur, cur_len)) {
        s->seg_start = s->len;
        s->cont = 1;
        s->cont_row = row;
        return;
    }

    reg_parse(d, row, cur_len, s->buf, s->len, emit);
    s->len = 0;
    s->seg_start = 0;
    s->cont = 0;
    s->cont_row = -1;
}

static void reg_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    (void)row;
    (void)col;
    RegState *s = reg_state(d);
    if (s->cont && emit)
        brd_diag_add_ex(d, (uint32_t)(s->cont_row >= 0 ? s->cont_row : row),
                        col > 0 ? col - 1 : 0, col,
                        BRD_DIAG_REG_CONTINUATION_EOF,
                        BRD_DIAG_SPAN_EOF);
}

static bool reg_state_clean(const BrdDiag *d)
{
    const RegState *s = (const RegState *)d->state;
    return s->len == 0 && !s->overflow;
}

static uint16_t reg_state_save(const BrdDiag *d, uint8_t *out)
{
    const RegState *s = (const RegState *)d->state;
    if (s->len != 0) return 0;
    out[0] = s->header;
    out[1] = s->in_section;
    return 2;
}

static void reg_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                              int row, uint32_t off)
{
    (void)row;
    (void)off;
    RegState *s = reg_state(d);
    reg_init(d);
    if (!blob || len < 2) return;
    s->header = blob[0];
    s->in_section = blob[1];
}

static const BrdDiagImpl k_reg_impl = {
    .state_size = sizeof(RegState),
    .init = reg_init,
    .scan = reg_scan,
    .row_end = reg_row_end,
    .eof = reg_eof,
    .state_clean = reg_state_clean,
    .state_save = reg_state_save,
    .state_restore = reg_state_restore,
};

const BrdDiagImpl *brd_diag_reg_impl(void)
{
    return &k_reg_impl;
}
