#include "brd_diag_internal.h"

#include <string.h>

/*
 * brd_diag_nginx.c — structural nginx diagnostics: brace balance,
 * quoted strings and directives that never reach ';' or '{'. The parser
 * is token-oriented: newlines are ordinary whitespace, so directives may
 * span lines.
 */

#define NGX_DEPTH_MAX 256
#define NGX_CKPT_OPEN_MAX 80

typedef struct {
    uint32_t row;
    uint32_t off;
} NgxFrame;

typedef struct {
    uint8_t  quote;
    uint8_t  comment;
    uint8_t  esc;
    uint8_t  pending;
    uint8_t  depth_err;
    uint8_t  pad[3];
    uint32_t pending_row;
    uint32_t pending_off;
    uint32_t quote_row;
    uint32_t quote_off;
    int      depth;
    NgxFrame stack[NGX_DEPTH_MAX];
} NgxState;

static NgxState *ngx_state(BrdDiag *d)
{
    return (NgxState *)d->state;
}

static bool is_space(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'
        || c == '\v';
}

static void ngx_init(BrdDiag *d)
{
    memset(d->state, 0, sizeof(NgxState));
}

static void ngx_push(BrdDiag *d, int row, uint32_t off, bool emit)
{
    NgxState *s = ngx_state(d);
    if (s->depth >= NGX_DEPTH_MAX) {
        if (!s->depth_err) {
            s->depth_err = 1;
            if (emit) {
                const NgxFrame *f = &s->stack[0];
                brd_diag_add(d, f->row, f->off, f->off + 1,
                             BRD_DIAG_NGINX_UNCLOSED_BLOCK);
            }
        }
        return;
    }
    s->stack[s->depth].row = (uint32_t)row;
    s->stack[s->depth].off = off;
    s->depth++;
}

static void ngx_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                     uint32_t len, bool emit)
{
    NgxState *s = ngx_state(d);
    if (s->comment) return;

    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = p[i];
        if (s->esc) {
            s->esc = 0;
            continue;
        }
        if (s->quote) {
            if (c == '\\') s->esc = 1;
            else if (c == s->quote) s->quote = 0;
            continue;
        }
        if (c == '#') {
            s->comment = 1;
            return;
        }
        if (c == '"' || c == '\'') {
            s->quote = c;
            s->quote_row = (uint32_t)row;
            s->quote_off = off + i;
            continue;
        }
        if (c == '\\') {
            s->esc = 1;
            continue;
        }
        if (c == '{') {
            s->pending = 0;
            ngx_push(d, row, off + i, emit);
            continue;
        }
        if (c == '}') {
            if (s->pending) {
                if (emit)
                    brd_diag_add(d, s->pending_row, s->pending_off,
                                 s->pending_off + 1,
                                 BRD_DIAG_NGINX_MISSING_SEMICOLON);
                s->pending = 0;
            }
            if (s->depth == 0) {
                if (emit)
                    brd_diag_add(d, (uint32_t)row, off + i, off + i + 1,
                                 BRD_DIAG_NGINX_STRAY_CLOSE);
            } else {
                s->depth--;
            }
            continue;
        }
        if (c == ';') {
            s->pending = 0;
            continue;
        }
        if (!is_space(c) && !s->pending) {
            s->pending = 1;
            s->pending_row = (uint32_t)row;
            s->pending_off = off + i;
        }
    }
}

static void ngx_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    (void)row;
    (void)len;
    (void)emit;
    NgxState *s = ngx_state(d);
    s->comment = 0;
    s->esc = 0;
}

static void ngx_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    (void)row;
    (void)col;
    NgxState *s = ngx_state(d);
    if (!emit) return;
    if (s->quote) {
        brd_diag_add_ex(d, s->quote_row, s->quote_off, s->quote_off + 1,
                        BRD_DIAG_NGINX_UNTERMINATED_STRING,
                        BRD_DIAG_SPAN_EOF);
    } else if (s->pending) {
        brd_diag_add_ex(d, s->pending_row, s->pending_off,
                        s->pending_off + 1,
                        BRD_DIAG_NGINX_MISSING_SEMICOLON,
                        BRD_DIAG_SPAN_EOF);
    }
    for (int i = 0; i < s->depth; i++) {
        const NgxFrame *f = &s->stack[i];
        brd_diag_add_ex(d, f->row, f->off, f->off + 1,
                        BRD_DIAG_NGINX_UNCLOSED_BLOCK,
                        BRD_DIAG_SPAN_EOF);
    }
}

static bool ngx_state_clean(const BrdDiag *d)
{
    const NgxState *s = (const NgxState *)d->state;
    return s->depth <= NGX_CKPT_OPEN_MAX;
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

static uint16_t ngx_state_save(const BrdDiag *d, uint8_t *out)
{
    const NgxState *s = (const NgxState *)d->state;
    out[0] = s->quote;
    out[1] = s->comment;
    out[2] = s->esc;
    out[3] = s->pending;
    out[4] = (uint8_t)(s->depth & 0xFF);
    out[5] = (uint8_t)((s->depth >> 8) & 0xFF);
    out[6] = s->depth_err;
    out[7] = 0;
    wr32(out + 8, s->pending_row);
    wr32(out + 12, s->pending_off);
    wr32(out + 16, s->quote_row);
    wr32(out + 20, s->quote_off);
    uint32_t n = 24;
    uint8_t stored = 0;
    for (int i = 0; i < s->depth && i < NGX_CKPT_OPEN_MAX; i++) {
        if (n + 8 > BRD_DIAG_CKPT_BLOB_MAX) break;
        wr32(out + n, s->stack[i].row);
        wr32(out + n + 4, s->stack[i].off);
        n += 8;
        stored++;
    }
    out[7] = stored;
    return (uint16_t)n;
}

static void ngx_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                              int row, uint32_t off)
{
    NgxState *s = ngx_state(d);
    ngx_init(d);
    if (!blob || len < 24) return;
    s->quote = blob[0];
    s->comment = blob[1];
    s->esc = blob[2];
    s->pending = blob[3];
    s->depth = (int)((uint16_t)blob[4] | ((uint16_t)blob[5] << 8));
    s->depth_err = blob[6];
    s->pending_row = rd32(blob + 8);
    s->pending_off = rd32(blob + 12);
    s->quote_row = rd32(blob + 16);
    s->quote_off = rd32(blob + 20);
    if (s->depth > NGX_DEPTH_MAX) s->depth = NGX_DEPTH_MAX;
    int stored = blob[7];
    uint16_t p = 24;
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

static const BrdDiagImpl k_nginx_impl = {
    .state_size = sizeof(NgxState),
    .init = ngx_init,
    .scan = ngx_scan,
    .row_end = ngx_row_end,
    .eof = ngx_eof,
    .state_clean = ngx_state_clean,
    .state_save = ngx_state_save,
    .state_restore = ngx_state_restore,
};

const BrdDiagImpl *brd_diag_nginx_impl(void)
{
    return &k_nginx_impl;
}
