#include "brd_diag_internal.h"

#include <string.h>

/*
 * brd_diag_ssh.c — structural ssh_config diagnostics: HOST/MATCH lines
 * need a pattern, and double-quoted values must close on the line.
 */

typedef struct {
    uint8_t unused;
} SshState;

static void ssh_init(BrdDiag *d)
{
    memset(d->state, 0, sizeof(SshState));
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

static void ssh_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                     uint32_t len, bool emit)
{
    (void)d;
    (void)row;
    (void)off;
    (void)p;
    (void)len;
    (void)emit;
}

static bool token_is(const uint8_t *p, uint32_t start, uint32_t end,
                     const char *lit)
{
    size_t n = strlen(lit);
    if (end - start != n) return false;
    for (size_t i = 0; i < n; i++)
        if (lower(p[start + i]) != (uint8_t)lit[i]) return false;
    return true;
}

static void ssh_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    (void)len;
    BrdLineBytes lb = brd_doc_line_bytes(d->doc, row);
    const uint8_t *p = lb.ptr;
    uint32_t n = lb.len;
    uint32_t i = 0;
    while (i < n && is_space(p[i])) i++;
    if (i >= n || p[i] == '#') return;

    uint32_t key_end = i;
    while (key_end < n && !is_space(p[key_end])) key_end++;
    bool host = token_is(p, i, key_end, "host");
    bool match = token_is(p, i, key_end, "match");
    if (host || match) {
        uint32_t arg = key_end;
        while (arg < n && is_space(p[arg])) arg++;
        if (arg >= n && emit)
            brd_diag_add(d, (uint32_t)row, i, key_end,
                         BRD_DIAG_SSH_EMPTY_BLOCK);
    }

    uint8_t quote = 0;
    uint32_t quote_at = 0;
    for (uint32_t k = 0; k < n; k++) {
        if (p[k] == '\\' && k + 1 < n) {
            k++;
            continue;
        }
        if (quote) {
            if (p[k] == quote) quote = 0;
        } else if (p[k] == '"') {
            quote = '"';
            quote_at = k;
        }
    }
    if (quote && emit)
        brd_diag_add(d, (uint32_t)row, quote_at, quote_at + 1,
                     BRD_DIAG_SSH_UNTERMINATED_STRING);
}

static void ssh_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    (void)d;
    (void)row;
    (void)col;
    (void)emit;
}

static uint16_t ssh_state_save(const BrdDiag *d, uint8_t *out)
{
    (void)d;
    out[0] = 0;
    return 1;
}

static void ssh_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                              int row, uint32_t off)
{
    (void)blob;
    (void)len;
    (void)row;
    (void)off;
    ssh_init(d);
}

static const BrdDiagImpl k_ssh_impl = {
    .state_size = sizeof(SshState),
    .init = ssh_init,
    .scan = ssh_scan,
    .row_end = ssh_row_end,
    .eof = ssh_eof,
    .state_clean = NULL,
    .state_save = ssh_state_save,
    .state_restore = ssh_state_restore,
};

const BrdDiagImpl *brd_diag_ssh_impl(void)
{
    return &k_ssh_impl;
}
