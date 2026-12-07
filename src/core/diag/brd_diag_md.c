#include "brd_diag_internal.h"

#include <string.h>

/*
 * brd_diag_md.c — structural Markdown diagnostics: unclosed fenced code
 * blocks. Indented code blocks and inline markup are not interpreted.
 */

typedef struct {
    uint8_t  fence;
    uint8_t  fence_len;
    uint8_t  pad[2];
    uint32_t fence_row;
    uint32_t fence_off;
} MdState;

static MdState *md_state(BrdDiag *d)
{
    return (MdState *)d->state;
}

static bool is_space(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'
        || c == '\v';
}

static void md_init(BrdDiag *d)
{
    memset(d->state, 0, sizeof(MdState));
}

static void md_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                    uint32_t len, bool emit)
{
    (void)d;
    (void)row;
    (void)off;
    (void)p;
    (void)len;
    (void)emit;
}

static uint32_t fence_run(const uint8_t *p, uint32_t n, uint8_t c)
{
    uint32_t k = 0;
    while (k < n && p[k] == c) k++;
    return k;
}

static void md_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    (void)len;
    (void)emit;
    MdState *s = md_state(d);
    BrdLineBytes lb = brd_doc_line_bytes(d->doc, row);
    const uint8_t *p = lb.ptr;
    uint32_t n = lb.len;
    uint32_t i = 0;
    while (i < n && i < 3 && p[i] == ' ') i++;
    if (i >= n) return;
    if (p[i] != '`' && p[i] != '~') return;
    uint32_t run = fence_run(p + i, n - i, p[i]);

    if (s->fence) {
        if (p[i] == s->fence && run >= s->fence_len) {
            uint32_t k = i + run;
            while (k < n && is_space(p[k])) k++;
            if (k == n) {
                s->fence = 0;
                s->fence_len = 0;
            }
        }
        return;
    }
    if (run < 3) return;
    s->fence = p[i];
    s->fence_len = (uint8_t)(run > 255 ? 255 : run);
    s->fence_row = (uint32_t)row;
    s->fence_off = i;
}

static void md_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    (void)row;
    (void)col;
    MdState *s = md_state(d);
    if (!emit || !s->fence) return;
    brd_diag_add_ex(d, s->fence_row, s->fence_off, s->fence_off + 1,
                    BRD_DIAG_MD_UNCLOSED_FENCE,
                    BRD_DIAG_SPAN_EOF);
}

static uint16_t md_state_save(const BrdDiag *d, uint8_t *out)
{
    const MdState *s = (const MdState *)d->state;
    out[0] = s->fence;
    out[1] = s->fence_len;
    out[2] = (uint8_t)(s->fence_row & 0xFF);
    out[3] = (uint8_t)((s->fence_row >> 8) & 0xFF);
    out[4] = (uint8_t)(s->fence_off & 0xFF);
    out[5] = (uint8_t)((s->fence_off >> 8) & 0xFF);
    return 6;
}

static void md_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                             int row, uint32_t off)
{
    (void)row;
    (void)off;
    MdState *s = md_state(d);
    md_init(d);
    if (!blob || len < 6) return;
    s->fence = blob[0];
    s->fence_len = blob[1];
    s->fence_row = (uint32_t)blob[2] | ((uint32_t)blob[3] << 8);
    s->fence_off = (uint32_t)blob[4] | ((uint32_t)blob[5] << 8);
}

static const BrdDiagImpl k_md_impl = {
    .state_size = sizeof(MdState),
    .init = md_init,
    .scan = md_scan,
    .row_end = md_row_end,
    .eof = md_eof,
    .state_clean = NULL,
    .state_save = md_state_save,
    .state_restore = md_state_restore,
};

const BrdDiagImpl *brd_diag_md_impl(void)
{
    return &k_md_impl;
}
