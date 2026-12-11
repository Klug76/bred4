#include "brd_diag_internal.h"
#include <string.h>

/*
 * brd_diag_tcl.c — structural Tcl diagnostics: balanced braced words,
 * command substitutions and quoted words. Comments and backslash escapes
 * follow the Tcl word rules; commands and expressions are not parsed.
 */

#define TCL_CKPT_HDR 8
#define TCL_CKPT_OPEN_MAX 80
#define TCL_DEPTH_MAX 256

typedef enum {
    TCL_FRAME_BRACE = 0,
    TCL_FRAME_QUOTE,
    TCL_FRAME_BRACKET,
} TclFrameKind;

typedef struct {
    uint32_t row;
    uint32_t off;
    uint8_t  kind;
    uint8_t  pad[3];
} TclFrame;

typedef struct {
    uint8_t  word_start;
    uint8_t  command_start;
    uint8_t  pending_escape;
    uint8_t  comment;
    int      depth;
    TclFrame stack[TCL_DEPTH_MAX];
} TclState;

static TclState *tcl_state(BrdDiag *d)
{
    return (TclState *)d->state;
}

static bool is_space(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'
        || c == '\v';
}

static void tcl_init(BrdDiag *d)
{
    TclState *s = tcl_state(d);
    memset(s, 0, sizeof(*s));
    s->word_start = 1;
    s->command_start = 1;
}

static void push_frame(TclState *s, int kind, int row, uint32_t off)
{
    if (s->depth >= TCL_DEPTH_MAX) return;
    TclFrame *f = &s->stack[s->depth++];
    f->row = (uint32_t)row;
    f->off = off;
    f->kind = (uint8_t)kind;
    f->pad[0] = f->pad[1] = f->pad[2] = 0;
    if (kind == TCL_FRAME_BRACKET) {
        s->word_start = 1;
        s->command_start = 1;
    } else {
        s->word_start = 0;
        s->command_start = 0;
    }
}

static void pop_frame(TclState *s)
{
    if (s->depth <= 0) return;
    s->depth--;
    s->word_start = 0;
    s->command_start = 0;
}

static void tcl_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                     uint32_t len, bool emit)
{
    (void)emit;
    TclState *s = tcl_state(d);
    if (s->comment) return;

    uint32_t i = 0;
    while (i < len) {
        if (s->pending_escape) {
            s->pending_escape = 0;
            i++;
            continue;
        }

        uint8_t c = p[i];
        if (s->depth > 0 && s->stack[s->depth - 1].kind == TCL_FRAME_BRACE) {
            if (c == '\\') s->pending_escape = 1;
            else if (c == '{') push_frame(s, TCL_FRAME_BRACE, row, off + i);
            else if (c == '}') pop_frame(s);
            i++;
            continue;
        }
        if (s->depth > 0 && s->stack[s->depth - 1].kind == TCL_FRAME_QUOTE) {
            if (c == '\\') s->pending_escape = 1;
            else if (c == '[') push_frame(s, TCL_FRAME_BRACKET, row, off + i);
            else if (c == '"') pop_frame(s);
            i++;
            continue;
        }

        if (is_space(c)) {
            s->word_start = 1;
            i++;
            continue;
        }
        if (c == ';') {
            s->word_start = 1;
            s->command_start = 1;
            i++;
            continue;
        }
        if (c == '#' && s->command_start) {
            s->comment = 1;
            return;
        }
        if (c == '\\') {
            s->pending_escape = 1;
            i++;
            continue;
        }
        if (c == '[') {
            push_frame(s, TCL_FRAME_BRACKET, row, off + i);
            i++;
            continue;
        }
        if (c == ']') {
            if (s->depth > 0
                && s->stack[s->depth - 1].kind == TCL_FRAME_BRACKET)
                pop_frame(s);
            else {
                s->word_start = 0;
                s->command_start = 0;
            }
            i++;
            continue;
        }
        if (c == '{' && s->word_start) {
            push_frame(s, TCL_FRAME_BRACE, row, off + i);
            i++;
            continue;
        }
        if (c == '"' && s->word_start) {
            push_frame(s, TCL_FRAME_QUOTE, row, off + i);
            i++;
            continue;
        }
        s->word_start = 0;
        s->command_start = 0;
        i++;
    }
}

static void tcl_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    (void)row;
    (void)len;
    (void)emit;
    TclState *s = tcl_state(d);
    s->comment = 0;
    if (s->pending_escape) {
        /* A trailing backslash escapes the newline: the word continues. */
        s->pending_escape = 0;
        return;
    }
    if (s->depth == 0
        || s->stack[s->depth - 1].kind == TCL_FRAME_BRACKET) {
        s->word_start = 1;
        s->command_start = 1;
    }
}

static void add_eof_span(BrdDiag *d, uint32_t row, uint32_t off,
                         uint16_t code, bool emit)
{
    if (!emit) return;
    brd_diag_add_ex(d, row, off, off + 1, code, BRD_DIAG_SPAN_EOF);
}

static void tcl_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    (void)row;
    (void)col;
    TclState *s = tcl_state(d);
    for (int i = 0; i < s->depth && i < TCL_DEPTH_MAX; i++) {
        const TclFrame *f = &s->stack[i];
        uint16_t code = BRD_DIAG_TCL_UNCLOSED_BRACKET;
        if (f->kind == TCL_FRAME_BRACE) code = BRD_DIAG_TCL_UNCLOSED_BRACE;
        else if (f->kind == TCL_FRAME_QUOTE)
            code = BRD_DIAG_TCL_UNTERMINATED_STRING;
        add_eof_span(d, f->row, f->off, code, emit);
    }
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

static bool tcl_state_clean(const BrdDiag *d)
{
    const TclState *s = (const TclState *)d->state;
    return s->depth <= TCL_CKPT_OPEN_MAX && !s->pending_escape;
}

static uint16_t tcl_state_save(const BrdDiag *d, uint8_t *out)
{
    const TclState *s = (const TclState *)d->state;
    out[0] = s->word_start;
    out[1] = s->command_start;
    out[2] = s->pending_escape;
    out[3] = s->comment;
    out[4] = (uint8_t)(s->depth & 0xFF);
    out[5] = (uint8_t)((s->depth >> 8) & 0xFF);
    out[6] = 0;
    out[7] = 0;
    uint32_t n = TCL_CKPT_HDR;
    uint8_t stored = 0;
    for (int i = 0; i < s->depth && i < TCL_CKPT_OPEN_MAX; i++) {
        if (n + 12 > BRD_DIAG_CKPT_BLOB_MAX) break;
        wr32(out + n, s->stack[i].row);
        wr32(out + n + 4, s->stack[i].off);
        out[n + 8] = s->stack[i].kind;
        out[n + 9] = out[n + 10] = out[n + 11] = 0;
        n += 12;
        stored++;
    }
    out[6] = stored;
    return (uint16_t)n;
}

static void tcl_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                              int row, uint32_t off)
{
    TclState *s = tcl_state(d);
    tcl_init(d);
    if (!blob || len < TCL_CKPT_HDR) return;
    s->word_start = blob[0];
    s->command_start = blob[1];
    s->pending_escape = blob[2];
    s->comment = blob[3];
    s->depth = (int)((uint16_t)blob[4] | ((uint16_t)blob[5] << 8));
    if (s->depth > TCL_DEPTH_MAX) s->depth = TCL_DEPTH_MAX;
    int stored = blob[6];
    uint16_t p = TCL_CKPT_HDR;
    for (int i = 0; i < s->depth; i++) {
        TclFrame *f = &s->stack[i];
        if (i < stored && p + 12 <= len && p + 12 <= (int)BRD_DIAG_CKPT_BLOB_MAX) {
            f->row = rd32(blob + p);
            f->off = rd32(blob + p + 4);
            f->kind = blob[p + 8];
            p += 12;
        } else {
            f->row = (uint32_t)row;
            f->off = off;
            f->kind = TCL_FRAME_BRACKET;
        }
    }
}

static const BrdDiagImpl k_tcl_impl = {
    .state_size = sizeof(TclState),
    .init = tcl_init,
    .scan = tcl_scan,
    .row_end = tcl_row_end,
    .eof = tcl_eof,
    .state_clean = tcl_state_clean,
    .state_save = tcl_state_save,
    .state_restore = tcl_state_restore,
};

const BrdDiagImpl *brd_diag_tcl_impl(void)
{
    return &k_tcl_impl;
}
