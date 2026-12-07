#include "brd_diag_internal.h"

#include <string.h>

/*
 * brd_diag_apache.c — structural Apache httpd config diagnostics:
 * <VirtualHost>/<Directory>/<IfModule> tag balance. Directives and
 * quoted arguments are not parsed; tags must start a line.
 */

#define APACHE_DEPTH_MAX 128
#define APACHE_CKPT_OPEN_MAX 80

typedef struct {
    uint32_t row;
    uint32_t off;
    uint32_t hash;
} ApacheFrame;

typedef struct {
    int         depth;
    uint8_t     depth_err;
    uint8_t     pad[3];
    ApacheFrame stack[APACHE_DEPTH_MAX];
} ApacheState;

static ApacheState *apache_state(BrdDiag *d)
{
    return (ApacheState *)d->state;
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

static uint32_t name_hash(const uint8_t *p, uint32_t start, uint32_t end)
{
    uint32_t h = 2166136261u;
    while (start < end && is_space(p[start])) start++;
    while (end > start && is_space(p[end - 1])) end--;
    for (uint32_t i = start; i < end; i++)
        h = (h ^ lower(p[i])) * 16777619u;
    return h;
}

static void apache_init(BrdDiag *d)
{
    memset(d->state, 0, sizeof(ApacheState));
}

static void apache_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                        uint32_t len, bool emit)
{
    (void)d;
    (void)row;
    (void)off;
    (void)p;
    (void)len;
    (void)emit;
}

static void apache_push(BrdDiag *d, int row, uint32_t off, uint32_t hash,
                        bool emit)
{
    ApacheState *s = apache_state(d);
    if (s->depth >= APACHE_DEPTH_MAX) {
        if (!s->depth_err) {
            s->depth_err = 1;
            if (emit) {
                const ApacheFrame *f = &s->stack[0];
                brd_diag_add(d, f->row, f->off, f->off + 1,
                             BRD_DIAG_APACHE_UNCLOSED_TAG);
            }
        }
        return;
    }
    s->stack[s->depth].row = (uint32_t)row;
    s->stack[s->depth].off = off;
    s->stack[s->depth].hash = hash;
    s->depth++;
}

static void apache_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    (void)len;
    ApacheState *s = apache_state(d);
    BrdLineBytes lb = brd_doc_line_bytes(d->doc, row);
    const uint8_t *p = lb.ptr;
    uint32_t n = lb.len;
    uint32_t i = 0;
    while (i < n && is_space(p[i])) i++;
    if (i >= n || p[i] == '#') return;
    if (p[i] != '<') return;

    if (i + 1 < n && p[i + 1] == '!') return;
    bool closing = i + 1 < n && p[i + 1] == '/';
    uint32_t name_start = i + (closing ? 2u : 1u);
    uint32_t close = name_start;
    while (close < n && p[close] != '>') close++;
    if (close >= n) {
        if (emit)
            brd_diag_add(d, (uint32_t)row, i, i + 1,
                         BRD_DIAG_APACHE_UNCLOSED_TAG);
        return;
    }
    uint32_t name_end = name_start;
    while (name_end < close && !is_space(p[name_end])) name_end++;
    uint32_t hash = name_hash(p, name_start, name_end);
    if (closing) {
        if (s->depth == 0) {
            if (emit)
                brd_diag_add(d, (uint32_t)row, i, close + 1,
                             BRD_DIAG_APACHE_STRAY_CLOSE);
            return;
        }
        const ApacheFrame *top = &s->stack[s->depth - 1];
        if (top->hash != hash && emit)
            brd_diag_add(d, (uint32_t)row, i, close + 1,
                         BRD_DIAG_APACHE_MISMATCHED_TAG);
        s->depth--;
        return;
    }

    bool self_close = close > name_start && p[close - 1] == '/';
    if (self_close) return;
    if (close == name_start) return;
    apache_push(d, row, i, hash, emit);
}

static void apache_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    (void)row;
    (void)col;
    ApacheState *s = apache_state(d);
    if (!emit) return;
    for (int i = 0; i < s->depth; i++) {
        const ApacheFrame *f = &s->stack[i];
        brd_diag_add_ex(d, f->row, f->off, f->off + 1,
                        BRD_DIAG_APACHE_UNCLOSED_TAG,
                        BRD_DIAG_SPAN_EOF);
    }
}

static bool apache_state_clean(const BrdDiag *d)
{
    const ApacheState *s = (const ApacheState *)d->state;
    return s->depth <= APACHE_CKPT_OPEN_MAX;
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

static uint16_t apache_state_save(const BrdDiag *d, uint8_t *out)
{
    const ApacheState *s = (const ApacheState *)d->state;
    out[0] = (uint8_t)(s->depth & 0xFF);
    out[1] = (uint8_t)((s->depth >> 8) & 0xFF);
    out[2] = s->depth_err;
    out[3] = 0;
    uint32_t n = 4;
    uint8_t stored = 0;
    for (int i = 0; i < s->depth && i < APACHE_CKPT_OPEN_MAX; i++) {
        if (n + 12 > BRD_DIAG_CKPT_BLOB_MAX) break;
        wr32(out + n, s->stack[i].row);
        wr32(out + n + 4, s->stack[i].off);
        wr32(out + n + 8, s->stack[i].hash);
        n += 12;
        stored++;
    }
    out[3] = stored;
    return (uint16_t)n;
}

static void apache_state_restore(BrdDiag *d, const uint8_t *blob,
                                 uint16_t len, int row, uint32_t off)
{
    ApacheState *s = apache_state(d);
    apache_init(d);
    if (!blob || len < 4) return;
    s->depth = (int)((uint16_t)blob[0] | ((uint16_t)blob[1] << 8));
    s->depth_err = blob[2];
    if (s->depth > APACHE_DEPTH_MAX) s->depth = APACHE_DEPTH_MAX;
    int stored = blob[3];
    uint16_t p = 4;
    for (int i = 0; i < s->depth; i++) {
        if (i < stored && p + 12 <= len) {
            s->stack[i].row = rd32(blob + p);
            s->stack[i].off = rd32(blob + p + 4);
            s->stack[i].hash = rd32(blob + p + 8);
            p += 12;
        } else {
            s->stack[i].row = (uint32_t)row;
            s->stack[i].off = off;
            s->stack[i].hash = 0;
        }
    }
}

static const BrdDiagImpl k_apache_impl = {
    .state_size = sizeof(ApacheState),
    .init = apache_init,
    .scan = apache_scan,
    .row_end = apache_row_end,
    .eof = apache_eof,
    .state_clean = apache_state_clean,
    .state_save = apache_state_save,
    .state_restore = apache_state_restore,
};

const BrdDiagImpl *brd_diag_apache_impl(void)
{
    return &k_apache_impl;
}
