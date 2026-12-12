#include "brd_diag_internal.h"
#include <string.h>

/*
 * brd_diag_css.c — structural CSS diagnostics: brace balance, comments
 * and strings. Selectors and declarations are not validated.
 */

#define CSS_CKPT_HDR 13
#define CSS_OPEN_MAX 120
#define CSS_DEPTH_MAX 256

typedef enum {
    PH_NORMAL = 0,
    PH_COMMENT,        /* inside /'* ... */
    PH_BLOCK_COMMENT,  /* inside /'* ... *  (star seen) */
    PH_STRING,         /* inside '...' or "..." */
    PH_STRING_ESC,     /* right after a backslash inside a string */
    PH_SLASH,          /* a lone '/' at the end of the scanned chunk */
} CssPhase;

typedef struct {
    uint32_t open_row;
    uint32_t open_off;
} CssFrame;

typedef struct {
    uint8_t  phase;
    uint8_t  quote;        /* ' or " while PH_STRING */
    uint8_t  pad0, pad1;
    int      depth;
    uint32_t comment_row, comment_off;
    uint32_t quote_row, quote_off;
    CssFrame stack[CSS_DEPTH_MAX];
} CssState;

static CssState *css_state(BrdDiag *d)
{
    return (CssState *)d->state;
}

static void add_eof_span(BrdDiag *d, int row, uint32_t start, uint32_t end,
                         uint16_t code, bool emit)
{
    if (!emit) return;
    if (end < start) end = start;
    brd_diag_add_ex(d, (uint32_t)row, start, end, code, BRD_DIAG_SPAN_EOF);
}

static void css_init(BrdDiag *d)
{
    CssState *s = css_state(d);
    memset(s, 0, sizeof(*s));
}

static void css_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                     uint32_t len, bool emit)
{
    CssState *s = css_state(d);
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = p[i];
        if (s->phase == PH_SLASH) {
            if (c == '*') {          /* the pair split across chunks */
                s->phase = PH_COMMENT;
                continue;
            }
            s->phase = PH_NORMAL;
        }
        switch (s->phase) {
        case PH_COMMENT:
            if (c == '*') s->phase = PH_BLOCK_COMMENT;
            break;
        case PH_BLOCK_COMMENT:
            if (c == '/') s->phase = PH_NORMAL;
            else if (c != '*') s->phase = PH_COMMENT;
            break;
        case PH_STRING:
            if (c == '\\') {
                s->phase = PH_STRING_ESC;
            } else if (c == '\r' || c == '\n') {
                /* CSS strings cannot span lines */
                if (emit)
                    brd_diag_add(d, (uint32_t)row, s->quote_off,
                                 s->quote_off + 1, BRD_DIAG_CSS_INVALID_STRING);
                s->phase = PH_NORMAL;
            } else if (c == s->quote) {
                s->phase = PH_NORMAL;
            }
            break;
        case PH_STRING_ESC:
            s->phase = PH_STRING;
            break;
        default:
            if (c == '/') {
                if (i + 1 < len && p[i + 1] == '*') {
                    s->phase = PH_COMMENT;
                    s->comment_row = (uint32_t)row;
                    s->comment_off = off + i;
                    i++;             /* the star belongs to the opener */
                } else if (i + 1 >= len) {
                    s->phase = PH_SLASH;
                    s->comment_row = (uint32_t)row;
                    s->comment_off = off + i;
                }
            } else if (c == '\'' || c == '"') {
                s->phase = PH_STRING;
                s->quote = c;
                s->quote_row = (uint32_t)row;
                s->quote_off = off + i;
            } else if (c == '{') {
                if (s->depth < CSS_DEPTH_MAX) {
                    s->stack[s->depth].open_row = (uint32_t)row;
                    s->stack[s->depth].open_off = off + i;
                }
                s->depth++;
            } else if (c == '}') {
                if (s->depth == 0) {
                    if (emit)
                        brd_diag_add(d, (uint32_t)row, off + i, off + i + 1,
                                     BRD_DIAG_CSS_STRAY_CLOSE);
                } else {
                    s->depth--;
                }
            }
            break;
        }
    }
}

static void css_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    (void)row;
    (void)len;
    CssState *s = css_state(d);
    if (s->phase == PH_STRING || s->phase == PH_STRING_ESC) {
        /* CSS strings cannot span lines: the EOL terminates the string
         * and the error is reported at its opening quote */
        if (emit)
            brd_diag_add(d, s->quote_row, s->quote_off, s->quote_off + 1,
                         BRD_DIAG_CSS_INVALID_STRING);
        s->phase = PH_NORMAL;
    }
    if (s->phase == PH_SLASH) s->phase = PH_NORMAL;
}

static void css_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    (void)row;
    (void)col;
    CssState *s = css_state(d);
    if (s->phase == PH_COMMENT || s->phase == PH_BLOCK_COMMENT)
        add_eof_span(d, s->comment_row, s->comment_off, s->comment_off + 1,
                    BRD_DIAG_CSS_UNTERMINATED_COMMENT, emit);
    if (s->phase == PH_STRING || s->phase == PH_STRING_ESC)
        add_eof_span(d, s->quote_row, s->quote_off, s->quote_off + 1,
                    BRD_DIAG_CSS_INVALID_STRING, emit);
    int last = s->depth < CSS_DEPTH_MAX ? s->depth : CSS_DEPTH_MAX;
    for (int i = 0; i < last; i++)
        add_eof_span(d, (int)s->stack[i].open_row, s->stack[i].open_off,
                    s->stack[i].open_off + 1, BRD_DIAG_CSS_UNCLOSED, emit);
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

static uint16_t css_state_save(const BrdDiag *d, uint8_t *out)
{
    const CssState *s = (const CssState *)d->state;
    out[0] = s->phase;
    out[1] = s->quote;
    out[2] = (uint8_t)(s->depth & 0xFF);
    out[3] = (uint8_t)((s->depth >> 8) & 0xFF);
    wr32(out + 5, s->comment_row);
    wr32(out + 9, s->comment_off);
    wr32(out + 13, s->quote_row);
    wr32(out + 17, s->quote_off);
    uint32_t n = CSS_CKPT_HDR + 8;
    int opens = 0;
    for (int i = 0; i < s->depth && i < CSS_OPEN_MAX; i++) {
        if (n + 8 > BRD_DIAG_CKPT_BLOB_MAX) break;
        wr32(out + n, s->stack[i].open_row);
        wr32(out + n + 4, s->stack[i].open_off);
        n += 8;
        opens++;
    }
    out[4] = (uint8_t)opens;
    return (uint16_t)n;
}

static void css_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                              int row, uint32_t off)
{
    CssState *s = css_state(d);
    css_init(d);
    if (!blob || len < CSS_CKPT_HDR + 8) return;
    s->phase = blob[0] <= PH_SLASH ? blob[0] : PH_NORMAL;
    s->quote = blob[1];
    s->depth = (int)((uint16_t)blob[2] | ((uint16_t)blob[3] << 8));
    s->comment_row = rd32(blob + 5);
    s->comment_off = rd32(blob + 9);
    s->quote_row = rd32(blob + 13);
    s->quote_off = rd32(blob + 17);
    int opens = blob[4];
    uint16_t p = CSS_CKPT_HDR + 8;
    for (int i = 0; i < s->depth && i < CSS_DEPTH_MAX && p + 8 <= len; i++) {
        if (i < opens) {
            s->stack[i].open_row = rd32(blob + p);
            s->stack[i].open_off = rd32(blob + p + 4);
            p += 8;
        } else {
            s->stack[i].open_row = (uint32_t)row;
            s->stack[i].open_off = off;
        }
    }
}

static const BrdDiagImpl k_css_impl = {
    .state_size = sizeof(CssState),
    .init = css_init,
    .scan = css_scan,
    .row_end = css_row_end,
    .eof = css_eof,
    .state_save = css_state_save,
    .state_restore = css_state_restore,
};

const BrdDiagImpl *brd_diag_css_impl(void)
{
    return &k_css_impl;
}
