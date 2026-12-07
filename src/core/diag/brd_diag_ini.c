#include "brd_diag_internal.h"

#include <string.h>

/*
 * brd_diag_ini.c — structural INI-family diagnostics (INI, Samba,
 * systemd, editorconfig/gitconfig): section brackets, key=value shape,
 * quoted values and backslash continuations. Key semantics are not
 * validated and duplicate keys are allowed.
 */

typedef struct {
    uint8_t  cont;
    uint8_t  pad;
    int      cont_row;
    uint32_t cont_col;
} IniState;

static IniState *ini_state(BrdDiag *d)
{
    return (IniState *)d->state;
}

static bool is_space(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'
        || c == '\v';
}

static void ini_init(BrdDiag *d)
{
    memset(d->state, 0, sizeof(IniState));
    ini_state(d)->cont_row = -1;
}

static void ini_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                     uint32_t len, bool emit)
{
    (void)d;
    (void)row;
    (void)off;
    (void)p;
    (void)len;
    (void)emit;
}

/* True when the line ends with an unquoted backslash. An unterminated
 * quoted value is not a continuation. */
static bool ini_line_cont(const uint8_t *p, uint32_t len)
{
    uint8_t quote = 0;
    bool esc = false;
    uint32_t last = 0;
    bool any = false;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = p[i];
        if (esc) {
            esc = false;
            continue;
        }
        if (quote) {
            if (c == '\\') esc = true;
            else if (c == quote) quote = 0;
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
            continue;
        }
        if (c == '\\' && i + 1 < len) {
            i++;
            continue;
        }
        if (!is_space(c)) {
            last = i;
            any = true;
        }
    }
    return any && !quote && p[last] == '\\';
}

static uint32_t quoted_end(const uint8_t *p, uint32_t start, uint32_t len,
                           uint8_t quote)
{
    uint32_t i = start + 1;
    while (i < len) {
        if (p[i] == '\\' && i + 1 < len) {
            i += 2;
            continue;
        }
        if (p[i] == quote) return i + 1;
        i++;
    }
    return 0;
}

static void ini_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    (void)len;
    IniState *s = ini_state(d);
    BrdLineBytes lb = brd_doc_line_bytes(d->doc, row);
    const uint8_t *p = lb.ptr;
    uint32_t n = lb.len;

    if (s->cont) {
        if (n == 0) return;
        if (ini_line_cont(p, n)) {
            s->cont_row = row;
            s->cont_col = n;
        } else {
            s->cont = 0;
            s->cont_row = -1;
        }
        return;
    }

    uint32_t i = 0;
    while (i < n && is_space(p[i])) i++;
    if (i >= n) return;
    if (p[i] == '#' || p[i] == ';') return;

    if (p[i] == '[') {
        uint32_t close = i + 1;
        while (close < n && p[close] != ']') close++;
        if (close >= n && emit)
            brd_diag_add(d, (uint32_t)row, i, i + 1,
                         BRD_DIAG_INI_UNCLOSED_SECTION);
        return;
    }

    uint32_t eq = i;
    while (eq < n && p[eq] != '=') eq++;
    if (eq >= n || eq == i) {
        if (emit)
            brd_diag_add(d, (uint32_t)row, i, eq < n ? eq : n,
                         BRD_DIAG_INI_INVALID_LINE);
        return;
    }

    uint32_t v = eq + 1;
    while (v < n && is_space(p[v])) v++;
    if (v < n && (p[v] == '"' || p[v] == '\'')) {
        uint32_t end = quoted_end(p, v, n, p[v]);
        if (end == 0 && emit) {
            brd_diag_add(d, (uint32_t)row, v, v + 1,
                         BRD_DIAG_INI_UNTERMINATED_STRING);
            return;
        }
    }

    if (ini_line_cont(p, n)) {
        s->cont = 1;
        s->cont_row = row;
        s->cont_col = n;
    }
}

static void ini_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    (void)row;
    (void)col;
    IniState *s = ini_state(d);
    if (!s->cont || !emit) return;
    uint32_t r = s->cont_row >= 0 ? (uint32_t)s->cont_row : 0;
    brd_diag_add_ex(d, r, s->cont_col > 0 ? s->cont_col - 1 : 0,
                    s->cont_col, BRD_DIAG_INI_CONTINUATION_EOF,
                    BRD_DIAG_SPAN_EOF);
}

static uint16_t ini_state_save(const BrdDiag *d, uint8_t *out)
{
    const IniState *s = (const IniState *)d->state;
    out[0] = s->cont;
    out[1] = 0;
    out[2] = (uint8_t)(s->cont_row & 0xFF);
    out[3] = (uint8_t)((s->cont_row >> 8) & 0xFF);
    out[4] = (uint8_t)(s->cont_col & 0xFF);
    out[5] = (uint8_t)((s->cont_col >> 8) & 0xFF);
    return 6;
}

static void ini_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                              int row, uint32_t off)
{
    (void)row;
    (void)off;
    IniState *s = ini_state(d);
    ini_init(d);
    if (!blob || len < 6) return;
    s->cont = blob[0];
    s->cont_row = (int)((uint16_t)blob[2] | ((uint16_t)blob[3] << 8));
    s->cont_col = (uint32_t)blob[4] | ((uint32_t)blob[5] << 8);
}

static const BrdDiagImpl k_ini_impl = {
    .state_size = sizeof(IniState),
    .init = ini_init,
    .scan = ini_scan,
    .row_end = ini_row_end,
    .eof = ini_eof,
    .state_clean = NULL,
    .state_save = ini_state_save,
    .state_restore = ini_state_restore,
};

const BrdDiagImpl *brd_diag_ini_impl(void)
{
    return &k_ini_impl;
}
