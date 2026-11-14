#include "brd_diag_internal.h"
#include <string.h>

#define JSON_CKPT_HDR  4
#define JSON_DEPTH_MAX 512

typedef enum {
    DC_OBJ_KEY_FIRST = 0,
    DC_OBJ_KEY,
    DC_OBJ_COLON,
    DC_OBJ_VALUE,
    DC_OBJ_COMMA,
    DC_ARR_VALUE_FIRST,
    DC_ARR_VALUE,
    DC_ARR_COMMA,
} DiagCState;

typedef enum {
    DL_NORMAL = 0,
    DL_STRING,
    DL_STRING_ESC,
    DL_STRING_U,
    DL_NUMBER,
    DL_LITERAL,
    DL_SLASH,
    DL_BLOCK_COMMENT,
    DL_BLOCK_STAR,
    DL_LINE_COMMENT,
} DiagLex;

typedef enum {
    DN_SIGN = 0,
    DN_ZERO,
    DN_INT,
    DN_DOT,
    DN_FRAC,
    DN_E,
    DN_ESIGN,
    DN_EXP,
    DN_BAD,
} DiagNumState;

typedef struct {
    uint8_t kind;
    uint8_t state;
    uint32_t open_row;
    uint32_t open_off;
} DiagFrame;

typedef struct {
    int depth;
    uint8_t comment;
    uint8_t top_done;
    uint8_t lex;
    uint8_t num_state;
    uint8_t u_left;
    uint8_t lit_kind;
    uint8_t lit_pos;
    uint8_t string_is_key;
    uint8_t string_bad;
    uint8_t num_bad;
    uint32_t tok_row, tok_start;
    uint32_t esc_start;
    uint32_t comment_row, comment_off;
    uint8_t pending_comma;
    uint32_t comma_row, comma_off;
    DiagFrame stack[JSON_DEPTH_MAX];
} JsonState;

static JsonState *json_state(BrdDiag *d)
{
    return (JsonState *)d->state;
}

static void json_init(BrdDiag *d);

static bool is_ws(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool is_digit(uint8_t c)
{
    return c >= '0' && c <= '9';
}

static bool is_hex(uint8_t c)
{
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool value_starts(uint8_t c)
{
    return c == '{' || c == '[' || c == '"' || c == '-' || is_digit(c)
        || c == 't' || c == 'f' || c == 'n';
}

static DiagFrame *top_frame(BrdDiag *d)
{
    JsonState *s = json_state(d);
    return s->depth > 0 ? &s->stack[s->depth - 1] : NULL;
}

static void value_complete(BrdDiag *d)
{
    JsonState *s = json_state(d);
    if (s->depth == 0) {
        s->top_done = 1;
        return;
    }
    DiagFrame *f = top_frame(d);
    f->state = f->kind ? DC_ARR_COMMA : DC_OBJ_COMMA;
}

static void add_span(BrdDiag *d, int row, uint32_t start, uint32_t end,
                     uint16_t code, bool emit)
{
    if (!emit) return;
    if (end < start) end = start;
    brd_diag_add(d, (uint32_t)row, start, end, code);
}

static void add_eof_span(BrdDiag *d, int row, uint32_t start, uint32_t end,
                         uint16_t code, bool emit)
{
    if (!emit) return;
    if (end < start) end = start;
    brd_diag_add_ex(d, (uint32_t)row, start, end, code, BRD_DIAG_SPAN_EOF);
}

static void enter_string(BrdDiag *d, int row, uint32_t off, bool is_key)
{
    JsonState *s = json_state(d);
    s->lex = DL_STRING;
    s->tok_row = (uint32_t)row;
    s->tok_start = off;
    s->string_is_key = is_key ? 1 : 0;
    s->string_bad = 0;
}

static void close_string(BrdDiag *d)
{
    JsonState *s = json_state(d);
    s->lex = DL_NORMAL;
    if (s->string_is_key) {
        DiagFrame *f = top_frame(d);
        if (f && f->kind == 0
            && (f->state == DC_OBJ_KEY_FIRST || f->state == DC_OBJ_KEY))
            f->state = DC_OBJ_COLON;
    } else {
        value_complete(d);
    }
    s->string_is_key = 0;
    s->string_bad = 0;
}

static void start_value(BrdDiag *d, int row, uint32_t off, uint8_t c,
                        bool emit)
{
    JsonState *s = json_state(d);
    switch (c) {
    case '{':
    case '[':
        if (s->depth >= JSON_DEPTH_MAX) {
            add_span(d, row, off, off + 1, BRD_DIAG_JSON_NESTING_TOO_DEEP,
                     emit);
            return;
        }
        {
            DiagFrame *f = &s->stack[s->depth++];
            f->kind = (uint8_t)(c == '[');
            f->state = (uint8_t)(c == '[' ? DC_ARR_VALUE_FIRST
                                          : DC_OBJ_KEY_FIRST);
            f->open_row = (uint32_t)row;
            f->open_off = off;
        }
        return;
    case '"':
        enter_string(d, row, off, false);
        return;
    case 't':
    case 'f':
    case 'n':
        s->lex = DL_LITERAL;
        s->lit_kind = (uint8_t)(c == 't' ? 1 : c == 'f' ? 2 : 3);
        s->lit_pos = 1;
        s->tok_row = (uint32_t)row;
        s->tok_start = off;
        return;
    default:
        if (c == '-' || is_digit(c)) {
            s->lex = DL_NUMBER;
            s->tok_row = (uint32_t)row;
            s->tok_start = off;
            s->num_state = (uint8_t)(c == '-' ? DN_SIGN
                                             : c == '0' ? DN_ZERO : DN_INT);
            s->num_bad = 0;
            return;
        }
        add_span(d, row, off, off + 1, BRD_DIAG_JSON_EXPECT_VALUE, emit);
        return;
    }
}

static void close_container(BrdDiag *d, int row, uint32_t off, uint8_t ch,
                            bool emit)
{
    JsonState *s = json_state(d);
    uint8_t want = (uint8_t)(ch == ']');
    DiagFrame *f = top_frame(d);
    if (f && f->kind == want) {
        s->depth--;
        value_complete(d);
        return;
    }

    add_span(d, row, off, off + 1, BRD_DIAG_JSON_MISMATCHED_BRACKET, emit);
    for (int i = s->depth - 1; i >= 0; i--) {
        if (s->stack[i].kind == want) {
            s->depth = i;
            value_complete(d);
            return;
        }
    }
}

static void trailing_comma(BrdDiag *d, int row, uint32_t off, bool emit)
{
    JsonState *s = json_state(d);
    if (s->pending_comma) {
        add_span(d, (int)s->comma_row, s->comma_off, s->comma_off + 1,
                 BRD_DIAG_JSON_TRAILING_COMMA, emit);
        s->pending_comma = 0;
    } else {
        add_span(d, row, off, off + 1, BRD_DIAG_JSON_TRAILING_COMMA, emit);
    }
}

static void step(BrdDiag *d, int row, uint32_t off, uint8_t c, bool emit)
{
    JsonState *s = json_state(d);
    if (s->depth == 0) {
        if (s->top_done) {
            add_span(d, row, off, off + 1, BRD_DIAG_JSON_UNEXPECTED_CONTENT,
                     emit);
            if (value_starts(c)) start_value(d, row, off, c, emit);
            return;
        }
        if (c == '}' || c == ']' || c == ',' || c == ':') {
            add_span(d, row, off, off + 1, BRD_DIAG_JSON_UNEXPECTED_CONTENT,
                     emit);
            return;
        }
        start_value(d, row, off, c, emit);
        return;
    }

    DiagFrame *f = top_frame(d);
    switch (f->state) {
    case DC_OBJ_KEY_FIRST:
        if (c == '}') {
            close_container(d, row, off, c, emit);
            return;
        }
        if (c == '"') {
            enter_string(d, row, off, true);
            return;
        }
        add_span(d, row, off, off + 1, BRD_DIAG_JSON_EXPECT_KEY, emit);
        if (c == ']') close_container(d, row, off, c, emit);
        return;
    case DC_OBJ_KEY:
        if (c == '}') {
            if (d->mode != BRD_DIAG_JSONC)
                trailing_comma(d, row, off, emit);
            close_container(d, row, off, c, emit);
            return;
        }
        if (c == '"') {
            enter_string(d, row, off, true);
            return;
        }
        add_span(d, row, off, off + 1, BRD_DIAG_JSON_EXPECT_KEY, emit);
        if (c == ']') close_container(d, row, off, c, emit);
        return;
    case DC_OBJ_COLON:
        if (c == ':') {
            f->state = DC_OBJ_VALUE;
            return;
        }
        add_span(d, row, off, off + 1, BRD_DIAG_JSON_EXPECT_COLON, emit);
        if (c == '}' || c == ']') {
            close_container(d, row, off, c, emit);
            return;
        }
        if (value_starts(c)) {
            f->state = DC_OBJ_VALUE;
            start_value(d, row, off, c, emit);
        }
        return;
    case DC_OBJ_VALUE:
        if (c == '}' || c == ']') {
            add_span(d, row, off, off + 1, BRD_DIAG_JSON_EXPECT_VALUE, emit);
            close_container(d, row, off, c, emit);
            return;
        }
        if (c == ',') {
            add_span(d, row, off, off + 1, BRD_DIAG_JSON_EXPECT_VALUE, emit);
            return;
        }
        start_value(d, row, off, c, emit);
        return;
    case DC_OBJ_COMMA:
        if (c == '}' || c == ']') {
            close_container(d, row, off, c, emit);
            return;
        }
        if (c == ',') {
            f->state = DC_OBJ_KEY;
            s->pending_comma = 1;
            s->comma_row = (uint32_t)row;
            s->comma_off = off;
            return;
        }
        add_span(d, row, off, off + 1, BRD_DIAG_JSON_EXPECT_COMMA, emit);
        if (value_starts(c)) start_value(d, row, off, c, emit);
        return;
    case DC_ARR_VALUE_FIRST:
        if (c == ']') {
            close_container(d, row, off, c, emit);
            return;
        }
        if (c == ',') {
            add_span(d, row, off, off + 1, BRD_DIAG_JSON_EXPECT_VALUE, emit);
            return;
        }
        if (c == '}') {
            add_span(d, row, off, off + 1, BRD_DIAG_JSON_EXPECT_VALUE, emit);
            close_container(d, row, off, c, emit);
            return;
        }
        start_value(d, row, off, c, emit);
        return;
    case DC_ARR_VALUE:
        if (c == ']') {
            if (d->mode != BRD_DIAG_JSONC)
                trailing_comma(d, row, off, emit);
            close_container(d, row, off, c, emit);
            return;
        }
        if (c == ',') {
            add_span(d, row, off, off + 1, BRD_DIAG_JSON_EXPECT_VALUE, emit);
            return;
        }
        if (c == '}') {
            add_span(d, row, off, off + 1, BRD_DIAG_JSON_EXPECT_VALUE, emit);
            close_container(d, row, off, c, emit);
            return;
        }
        start_value(d, row, off, c, emit);
        return;
    case DC_ARR_COMMA:
        if (c == ']' || c == '}') {
            close_container(d, row, off, c, emit);
            return;
        }
        if (c == ',') {
            f->state = DC_ARR_VALUE;
            s->pending_comma = 1;
            s->comma_row = (uint32_t)row;
            s->comma_off = off;
            return;
        }
        add_span(d, row, off, off + 1, BRD_DIAG_JSON_EXPECT_COMMA, emit);
        if (value_starts(c)) start_value(d, row, off, c, emit);
        return;
    default:
        return;
    }
}

static void finalize_number(BrdDiag *d, uint32_t end, bool emit, bool eof)
{
    JsonState *s = json_state(d);
    bool ok = s->num_state == DN_ZERO || s->num_state == DN_INT
           || s->num_state == DN_FRAC || s->num_state == DN_EXP;
    if (!ok || s->num_bad) {
        if (eof)
            add_eof_span(d, (int)s->tok_row, s->tok_start,
                         end > s->tok_start ? end : s->tok_start + 1,
                         BRD_DIAG_JSON_INVALID_NUMBER, emit);
        else
            add_span(d, (int)s->tok_row, s->tok_start,
                     end > s->tok_start ? end : s->tok_start + 1,
                     BRD_DIAG_JSON_INVALID_NUMBER, emit);
    }
    s->num_bad = 0;
    s->lex = DL_NORMAL;
    value_complete(d);
}

static void enter_comment(BrdDiag *d, int row, uint32_t off, bool block)
{
    JsonState *s = json_state(d);
    s->tok_row = (uint32_t)row;
    s->tok_start = off;
    s->comment_row = (uint32_t)row;
    s->comment_off = off;
    s->comment = block ? 1 : 0;
    s->lex = block ? DL_BLOCK_COMMENT : DL_LINE_COMMENT;
}

static void scan_comment_start(BrdDiag *d, int row, uint32_t off, bool block,
                               bool emit)
{
    if (d->mode != BRD_DIAG_JSONC)
        add_span(d, row, off, off + 2, BRD_DIAG_JSON_INVALID_COMMENT, emit);
    enter_comment(d, row, off, block);
}

static void json_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                      uint32_t len, bool emit)
{
    JsonState *s = json_state(d);
    uint32_t i = 0;
    while (i < len) {
        switch (s->lex) {
        case DL_STRING:
            while (i < len) {
                uint8_t c = p[i];
                if (c == '"') {
                    i++;
                    close_string(d);
                    break;
                }
                if (c == '\\') {
                    s->esc_start = off + i;
                    i++;
                    s->lex = DL_STRING_ESC;
                    break;
                }
                if (c < 0x20)
                    add_span(d, row, off + i, off + i + 1,
                             BRD_DIAG_JSON_INVALID_STRING, emit);
                i++;
            }
            break;
        case DL_STRING_ESC:
            if (i >= len) break;
            {
                uint8_t c = p[i];
                if (c == '"' || c == '\\' || c == '/' || c == 'b' || c == 'f'
                    || c == 'n' || c == 'r' || c == 't') {
                    i++;
                    s->lex = DL_STRING;
                } else if (c == 'u') {
                    i++;
                    s->u_left = 4;
                    s->lex = DL_STRING_U;
                } else {
                    s->string_bad = 1;
                    add_span(d, row, s->esc_start,
                             off + i + 1 > s->esc_start + 2
                                 ? off + i + 1 : s->esc_start + 2,
                             BRD_DIAG_JSON_INVALID_ESCAPE, emit);
                    i++;
                    s->lex = DL_STRING;
                }
            }
            break;
        case DL_STRING_U:
            while (i < len && s->u_left) {
                if (!is_hex(p[i])) {
                    s->string_bad = 1;
                    add_span(d, row, s->esc_start, off + i + 1,
                             BRD_DIAG_JSON_INVALID_ESCAPE, emit);
                    s->u_left = 0;
                    s->lex = DL_STRING;
                    break;
                }
                i++;
                s->u_left--;
            }
            if (s->lex == DL_STRING_U && s->u_left == 0)
                s->lex = DL_STRING;
            break;
        case DL_NUMBER:
            while (i < len) {
                uint8_t c = p[i];
                uint8_t ns = s->num_state;
                uint8_t next = DN_BAD;
                if (is_digit(c)) {
                    if (ns == DN_SIGN) next = c == '0' ? DN_ZERO : DN_INT;
                    else if (ns == DN_ZERO) next = DN_BAD;
                    else if (ns == DN_INT || ns == DN_FRAC || ns == DN_EXP)
                        next = ns;
                    else if (ns == DN_DOT) next = DN_FRAC;
                    else if (ns == DN_E || ns == DN_ESIGN) next = DN_EXP;
                } else if (c == '.' && (ns == DN_ZERO || ns == DN_INT)) {
                    next = DN_DOT;
                } else if ((c == 'e' || c == 'E')
                           && (ns == DN_ZERO || ns == DN_INT || ns == DN_FRAC)) {
                    next = DN_E;
                } else if ((c == '+' || c == '-') && ns == DN_E) {
                    next = DN_ESIGN;
                } else {
                    break;
                }
                if (next == DN_BAD) {
                    s->num_bad = 1;
                    s->num_state = DN_BAD;
                } else {
                    s->num_state = next;
                }
                i++;
            }
            if (i >= len) break;
            finalize_number(d, off + i, emit, false);
            break;
        case DL_LITERAL:
            while (i < len) {
                static const char *const words[3] = { "true", "false", "null" };
                const char *w = words[s->lit_kind - 1];
                if (p[i] != (uint8_t)w[s->lit_pos]) {
                    add_span(d, s->tok_row, s->tok_start, off + i + 1,
                             BRD_DIAG_JSON_EXPECT_VALUE, emit);
                    s->lex = DL_NORMAL;
                    value_complete(d);
                    break;
                }
                i++;
                s->lit_pos++;
                if (w[s->lit_pos] == 0) {
                    s->lex = DL_NORMAL;
                    value_complete(d);
                    break;
                }
            }
            break;
        case DL_SLASH:
            if (i >= len) break;
            if (p[i] == '/') {
                i++;
                if (d->mode != BRD_DIAG_JSONC)
                    add_span(d, (int)s->tok_row, s->tok_start,
                             s->tok_start + 2, BRD_DIAG_JSON_INVALID_COMMENT,
                             emit);
                s->comment = 0;
                s->lex = DL_LINE_COMMENT;
            } else if (p[i] == '*') {
                i++;
                scan_comment_start(d, (int)s->tok_row, s->tok_start, true,
                                   emit);
            } else {
                add_span(d, (int)s->tok_row, s->tok_start, s->tok_start + 1,
                         BRD_DIAG_JSON_UNEXPECTED_CONTENT, emit);
                s->lex = DL_NORMAL;
            }
            break;
        case DL_LINE_COMMENT:
            i = len;
            break;
        case DL_BLOCK_COMMENT:
            while (i < len) {
                if (p[i] == '*') {
                    i++;
                    s->comment = 2;
                    s->lex = DL_BLOCK_STAR;
                    break;
                }
                i++;
            }
            break;
        case DL_BLOCK_STAR:
            if (i >= len) break;
            if (p[i] == '/') {
                i++;
                s->comment = 0;
                s->lex = DL_NORMAL;
            } else if (p[i] == '*') {
                i++;
            } else {
                s->comment = 1;
                s->lex = DL_BLOCK_COMMENT;
            }
            break;
        case DL_NORMAL:
        default:
            if (is_ws(p[i])) {
                i++;
                break;
            }
            if (p[i] == '/') {
                s->tok_row = (uint32_t)row;
                s->tok_start = off + i;
                i++;
                if (i < len) {
                    if (p[i] == '/') {
                        i++;
                        if (d->mode != BRD_DIAG_JSONC)
                            add_span(d, row, off + i - 2, off + i,
                                     BRD_DIAG_JSON_INVALID_COMMENT, emit);
                        s->comment = 0;
                        s->lex = DL_LINE_COMMENT;
                    } else if (p[i] == '*') {
                        i++;
                        scan_comment_start(d, row, off + i - 2, true, emit);
                    } else {
                        add_span(d, row, off + i - 1, off + i,
                                 BRD_DIAG_JSON_UNEXPECTED_CONTENT, emit);
                    }
                } else {
                    s->lex = DL_SLASH;
                }
                break;
            }
            step(d, row, off + i, p[i], emit);
            i++;
            break;
        }
    }
}

static void json_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    JsonState *s = json_state(d);
    if (s->lex == DL_STRING || s->lex == DL_STRING_ESC
        || s->lex == DL_STRING_U) {
        add_span(d, row, len > 0 ? len - 1 : 0, len > 0 ? len : 1,
                 BRD_DIAG_JSON_INVALID_STRING, emit);
        s->lex = DL_NORMAL;
        if (s->string_is_key) {
            DiagFrame *f = top_frame(d);
            if (f && f->kind == 0
                && (f->state == DC_OBJ_KEY_FIRST || f->state == DC_OBJ_KEY))
                f->state = DC_OBJ_COLON;
        } else {
            value_complete(d);
        }
        s->string_is_key = 0;
        s->string_bad = 0;
    } else if (s->lex == DL_NUMBER) {
        finalize_number(d, len, emit, false);
    } else if (s->lex == DL_LITERAL) {
        add_span(d, (int)s->tok_row, s->tok_start,
                 len > s->tok_start ? len : s->tok_start + 1,
                 BRD_DIAG_JSON_EXPECT_VALUE, emit);
        s->lex = DL_NORMAL;
        value_complete(d);
    } else if (s->lex == DL_LINE_COMMENT) {
        s->lex = DL_NORMAL;
    } else if (s->lex == DL_SLASH) {
        add_span(d, (int)s->tok_row, s->tok_start, s->tok_start + 1,
                 BRD_DIAG_JSON_UNEXPECTED_CONTENT, emit);
        s->lex = DL_NORMAL;
    }
    s->pending_comma = 0;

    if (d->mode == BRD_DIAG_JSONL) {
        if (s->depth > 0) {
            DiagFrame *f = &s->stack[s->depth - 1];
            add_span(d, (int)f->open_row, f->open_off, f->open_off + 1,
                     BRD_DIAG_JSON_UNCLOSED, emit);
        }
        json_init(d);
    }
}

static void json_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    JsonState *s = json_state(d);
    if (s->lex == DL_STRING || s->lex == DL_STRING_ESC
        || s->lex == DL_STRING_U) {
        add_eof_span(d, row, col > 0 ? col - 1 : 0, col > 0 ? col : col + 1,
                     BRD_DIAG_JSON_INVALID_STRING, emit);
    } else if (s->lex == DL_NUMBER) {
        finalize_number(d, col, emit, true);
    } else if (s->lex == DL_LITERAL) {
        add_eof_span(d, (int)s->tok_row, s->tok_start,
                     col > s->tok_start ? col : s->tok_start + 1,
                     BRD_DIAG_JSON_EXPECT_VALUE, emit);
    } else if (s->lex == DL_SLASH) {
        add_eof_span(d, (int)s->tok_row, s->tok_start, s->tok_start + 1,
                     BRD_DIAG_JSON_UNEXPECTED_CONTENT, emit);
    }
    if (s->comment && d->mode == BRD_DIAG_JSONC) {
        add_eof_span(d, (int)s->comment_row, s->comment_off,
                     s->comment_off + 1, BRD_DIAG_JSON_INVALID_COMMENT, emit);
        s->comment = 0;
    }
    if (s->depth > 0) {
        DiagFrame *f = &s->stack[s->depth - 1];
        add_eof_span(d, (int)f->open_row, f->open_off, f->open_off + 1,
                     BRD_DIAG_JSON_UNCLOSED, emit);
    }
    s->lex = DL_NORMAL;
}

static void json_init(BrdDiag *d)
{
    JsonState *s = json_state(d);
    s->depth = 0;
    s->comment = 0;
    s->top_done = 0;
    s->lex = DL_NORMAL;
    s->num_state = 0;
    s->u_left = 0;
    s->lit_kind = 0;
    s->lit_pos = 0;
    s->string_is_key = 0;
    s->string_bad = 0;
    s->num_bad = 0;
    s->tok_row = 0;
    s->tok_start = 0;
    s->esc_start = 0;
    s->comment_row = 0;
    s->comment_off = 0;
    s->pending_comma = 0;
    s->comma_row = 0;
    s->comma_off = 0;
}

static uint16_t json_state_save(const BrdDiag *d, uint8_t *out)
{
    const JsonState *s = (const JsonState *)d->state;
    out[0] = (uint8_t)(s->depth & 0xFF);
    out[1] = (uint8_t)((s->depth >> 8) & 0xFF);
    out[2] = s->comment;
    out[3] = s->top_done ? 1 : 0;
    uint16_t n = JSON_CKPT_HDR;
    for (int i = 0; i < s->depth; i++) {
        const DiagFrame *f = &s->stack[i];
        out[n++] = (uint8_t)((f->kind & 1u) | ((f->state & 7u) << 1));
    }
    return n;
}

static void json_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                               int row, uint32_t off)
{
    JsonState *s = json_state(d);
    json_init(d);
    if (!blob || len < JSON_CKPT_HDR) return;
    uint32_t depth = (uint32_t)blob[0] | ((uint32_t)blob[1] << 8);
    if (depth > JSON_DEPTH_MAX) depth = JSON_DEPTH_MAX;
    if (depth > (uint32_t)(len - JSON_CKPT_HDR))
        depth = (uint32_t)(len - JSON_CKPT_HDR);
    s->depth = (int)depth;
    s->comment = blob[2] <= 2 ? blob[2] : 0;
    /* A block comment crosses row boundaries, so its lexer state is part
     * of the checkpoint; line comments are closed by row_end. */
    s->lex = s->comment == 2 ? DL_BLOCK_STAR
            : s->comment == 1 ? DL_BLOCK_COMMENT : DL_NORMAL;
    s->top_done = blob[3] ? 1 : 0;
    for (uint32_t i = 0; i < depth; i++) {
        uint8_t b = blob[JSON_CKPT_HDR + i];
        s->stack[i].kind = (uint8_t)(b & 1u);
        s->stack[i].state = (uint8_t)((b >> 1) & 7u);
        s->stack[i].open_row = (uint32_t)row;
        s->stack[i].open_off = off;
    }
}

static const BrdDiagImpl k_json_impl = {
    .state_size = sizeof(JsonState),
    .init = json_init,
    .scan = json_scan,
    .row_end = json_row_end,
    .eof = json_eof,
    .state_save = json_state_save,
    .state_restore = json_state_restore,
};

const BrdDiagImpl *brd_diag_json_impl(void)
{
    return &k_json_impl;
}
