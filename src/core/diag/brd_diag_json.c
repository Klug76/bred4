#include "brd_diag_internal.h"
#include <string.h>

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
    return d->depth > 0 ? &d->stack[d->depth - 1] : NULL;
}

static void value_complete(BrdDiag *d)
{
    if (d->depth == 0) {
        d->top_done = 1;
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

static void enter_string(BrdDiag *d, int row, uint32_t off, bool is_key)
{
    d->lex = DL_STRING;
    d->tok_row = (uint32_t)row;
    d->tok_start = off;
    d->string_is_key = is_key ? 1 : 0;
    d->string_bad = 0;
}

static void close_string(BrdDiag *d)
{
    d->lex = DL_NORMAL;
    if (d->string_is_key) {
        DiagFrame *f = top_frame(d);
        if (f && f->kind == 0
            && (f->state == DC_OBJ_KEY_FIRST || f->state == DC_OBJ_KEY))
            f->state = DC_OBJ_COLON;
    } else {
        value_complete(d);
    }
    d->string_is_key = 0;
    d->string_bad = 0;
}

static void start_value(BrdDiag *d, int row, uint32_t off, uint8_t c,
                        bool emit)
{
    switch (c) {
    case '{':
    case '[':
        if (d->depth >= BRD_DIAG_DEPTH_MAX) {
            add_span(d, row, off, off + 1, BRD_DIAG_JSON_NESTING_TOO_DEEP,
                     emit);
            return;
        }
        {
            DiagFrame *f = &d->stack[d->depth++];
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
        d->lex = DL_LITERAL;
        d->lit_kind = (uint8_t)(c == 't' ? 1 : c == 'f' ? 2 : 3);
        d->lit_pos = 1;
        d->tok_row = (uint32_t)row;
        d->tok_start = off;
        return;
    default:
        if (c == '-' || is_digit(c)) {
            d->lex = DL_NUMBER;
            d->tok_row = (uint32_t)row;
            d->tok_start = off;
            d->num_state = (uint8_t)(c == '-' ? DN_SIGN
                                             : c == '0' ? DN_ZERO : DN_INT);
            d->num_bad = 0;
            return;
        }
        add_span(d, row, off, off + 1, BRD_DIAG_JSON_EXPECT_VALUE, emit);
        return;
    }
}

static void close_container(BrdDiag *d, int row, uint32_t off, uint8_t ch,
                            bool emit)
{
    uint8_t want = (uint8_t)(ch == ']');
    DiagFrame *f = top_frame(d);
    if (f && f->kind == want) {
        d->depth--;
        value_complete(d);
        return;
    }

    add_span(d, row, off, off + 1, BRD_DIAG_JSON_MISMATCHED_BRACKET, emit);
    for (int i = d->depth - 1; i >= 0; i--) {
        if (d->stack[i].kind == want) {
            d->depth = i;
            value_complete(d);
            return;
        }
    }
}

static void trailing_comma(BrdDiag *d, int row, uint32_t off, bool emit)
{
    if (d->pending_comma) {
        add_span(d, (int)d->comma_row, d->comma_off, d->comma_off + 1,
                 BRD_DIAG_JSON_TRAILING_COMMA, emit);
        d->pending_comma = 0;
    } else {
        add_span(d, row, off, off + 1, BRD_DIAG_JSON_TRAILING_COMMA, emit);
    }
}

static void step(BrdDiag *d, int row, uint32_t off, uint8_t c, bool emit)
{
    if (d->depth == 0) {
        if (d->top_done) {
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
            d->pending_comma = 1;
            d->comma_row = (uint32_t)row;
            d->comma_off = off;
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
            d->pending_comma = 1;
            d->comma_row = (uint32_t)row;
            d->comma_off = off;
            return;
        }
        add_span(d, row, off, off + 1, BRD_DIAG_JSON_EXPECT_COMMA, emit);
        if (value_starts(c)) start_value(d, row, off, c, emit);
        return;
    default:
        return;
    }
}

static void finalize_number(BrdDiag *d, uint32_t end, bool emit)
{
    bool ok = d->num_state == DN_ZERO || d->num_state == DN_INT
           || d->num_state == DN_FRAC || d->num_state == DN_EXP;
    if (!ok || d->num_bad)
        add_span(d, (int)d->tok_row, d->tok_start,
                 end > d->tok_start ? end : d->tok_start + 1,
                 BRD_DIAG_JSON_INVALID_NUMBER, emit);
    d->num_bad = 0;
    d->lex = DL_NORMAL;
    value_complete(d);
}

static void enter_comment(BrdDiag *d, int row, uint32_t off, bool block)
{
    d->tok_row = (uint32_t)row;
    d->tok_start = off;
    d->comment_row = (uint32_t)row;
    d->comment_off = off;
    d->comment = block ? 1 : 0;
    d->lex = block ? DL_BLOCK_COMMENT : DL_LINE_COMMENT;
}

static void scan_comment_start(BrdDiag *d, int row, uint32_t off, bool block,
                               bool emit)
{
    if (d->mode != BRD_DIAG_JSONC)
        add_span(d, row, off, off + 2, BRD_DIAG_JSON_INVALID_COMMENT, emit);
    enter_comment(d, row, off, block);
}

void brd_diag_json_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                        uint32_t len, bool emit)
{
    uint32_t i = 0;
    while (i < len) {
        switch (d->lex) {
        case DL_STRING:
            while (i < len) {
                uint8_t c = p[i];
                if (c == '"') {
                    i++;
                    close_string(d);
                    break;
                }
                if (c == '\\') {
                    d->esc_start = off + i;
                    i++;
                    d->lex = DL_STRING_ESC;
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
                    d->lex = DL_STRING;
                } else if (c == 'u') {
                    i++;
                    d->u_left = 4;
                    d->lex = DL_STRING_U;
                } else {
                    d->string_bad = 1;
                    add_span(d, row, d->esc_start,
                             off + i + 1 > d->esc_start + 2
                                 ? off + i + 1 : d->esc_start + 2,
                             BRD_DIAG_JSON_INVALID_ESCAPE, emit);
                    i++;
                    d->lex = DL_STRING;
                }
            }
            break;
        case DL_STRING_U:
            while (i < len && d->u_left) {
                if (!is_hex(p[i])) {
                    d->string_bad = 1;
                    add_span(d, row, d->esc_start, off + i + 1,
                             BRD_DIAG_JSON_INVALID_ESCAPE, emit);
                    d->u_left = 0;
                    d->lex = DL_STRING;
                    break;
                }
                i++;
                d->u_left--;
            }
            if (d->lex == DL_STRING_U && d->u_left == 0)
                d->lex = DL_STRING;
            break;
        case DL_NUMBER:
            while (i < len) {
                uint8_t c = p[i];
                uint8_t ns = d->num_state;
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
                    d->num_bad = 1;
                    d->num_state = DN_BAD;
                } else {
                    d->num_state = next;
                }
                i++;
            }
            if (i >= len) break;
            finalize_number(d, off + i, emit);
            break;
        case DL_LITERAL:
            while (i < len) {
                static const char *const words[3] = { "true", "false", "null" };
                const char *w = words[d->lit_kind - 1];
                if (p[i] != (uint8_t)w[d->lit_pos]) {
                    add_span(d, d->tok_row, d->tok_start, off + i + 1,
                             BRD_DIAG_JSON_EXPECT_VALUE, emit);
                    d->lex = DL_NORMAL;
                    value_complete(d);
                    break;
                }
                i++;
                d->lit_pos++;
                if (w[d->lit_pos] == 0) {
                    d->lex = DL_NORMAL;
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
                    add_span(d, (int)d->tok_row, d->tok_start,
                             d->tok_start + 2, BRD_DIAG_JSON_INVALID_COMMENT,
                             emit);
                d->comment = 0;
                d->lex = DL_LINE_COMMENT;
            } else if (p[i] == '*') {
                i++;
                scan_comment_start(d, (int)d->tok_row, d->tok_start, true,
                                   emit);
            } else {
                add_span(d, (int)d->tok_row, d->tok_start, d->tok_start + 1,
                         BRD_DIAG_JSON_UNEXPECTED_CONTENT, emit);
                d->lex = DL_NORMAL;
            }
            break;
        case DL_LINE_COMMENT:
            i = len;
            break;
        case DL_BLOCK_COMMENT:
            while (i < len) {
                if (p[i] == '*') {
                    i++;
                    d->comment = 2;
                    d->lex = DL_BLOCK_STAR;
                    break;
                }
                i++;
            }
            break;
        case DL_BLOCK_STAR:
            if (i >= len) break;
            if (p[i] == '/') {
                i++;
                d->comment = 0;
                d->lex = DL_NORMAL;
            } else if (p[i] == '*') {
                i++;
            } else {
                d->comment = 1;
                d->lex = DL_BLOCK_COMMENT;
            }
            break;
        case DL_NORMAL:
        default:
            if (is_ws(p[i])) {
                i++;
                break;
            }
            if (p[i] == '/') {
                d->tok_row = (uint32_t)row;
                d->tok_start = off + i;
                i++;
                if (i < len) {
                    if (p[i] == '/') {
                        i++;
                        if (d->mode != BRD_DIAG_JSONC)
                            add_span(d, row, off + i - 2, off + i,
                                     BRD_DIAG_JSON_INVALID_COMMENT, emit);
                        d->comment = 0;
                        d->lex = DL_LINE_COMMENT;
                    } else if (p[i] == '*') {
                        i++;
                        scan_comment_start(d, row, off + i - 2, true, emit);
                    } else {
                        add_span(d, row, off + i - 1, off + i,
                                 BRD_DIAG_JSON_UNEXPECTED_CONTENT, emit);
                    }
                } else {
                    d->lex = DL_SLASH;
                }
                break;
            }
            step(d, row, off + i, p[i], emit);
            i++;
            break;
        }
    }
}

void brd_diag_json_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    if (d->lex == DL_STRING || d->lex == DL_STRING_ESC
        || d->lex == DL_STRING_U) {
        add_span(d, row, len > 0 ? len - 1 : 0, len > 0 ? len : 1,
                 BRD_DIAG_JSON_INVALID_STRING, emit);
        d->lex = DL_NORMAL;
        if (d->string_is_key) {
            DiagFrame *f = top_frame(d);
            if (f && f->kind == 0
                && (f->state == DC_OBJ_KEY_FIRST || f->state == DC_OBJ_KEY))
                f->state = DC_OBJ_COLON;
        } else {
            value_complete(d);
        }
        d->string_is_key = 0;
        d->string_bad = 0;
    } else if (d->lex == DL_NUMBER) {
        finalize_number(d, len, emit);
    } else if (d->lex == DL_LITERAL) {
        add_span(d, (int)d->tok_row, d->tok_start,
                 len > d->tok_start ? len : d->tok_start + 1,
                 BRD_DIAG_JSON_EXPECT_VALUE, emit);
        d->lex = DL_NORMAL;
        value_complete(d);
    } else if (d->lex == DL_LINE_COMMENT) {
        d->lex = DL_NORMAL;
    } else if (d->lex == DL_SLASH) {
        add_span(d, (int)d->tok_row, d->tok_start, d->tok_start + 1,
                 BRD_DIAG_JSON_UNEXPECTED_CONTENT, emit);
        d->lex = DL_NORMAL;
    }
    d->pending_comma = 0;

    if (d->mode == BRD_DIAG_JSONL) {
        if (d->depth > 0) {
            DiagFrame *f = &d->stack[d->depth - 1];
            add_span(d, (int)f->open_row, f->open_off, f->open_off + 1,
                     BRD_DIAG_JSON_UNCLOSED, emit);
        }
        brd_diag_json_init(d);
    }
}

void brd_diag_json_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    if (d->lex == DL_STRING || d->lex == DL_STRING_ESC
        || d->lex == DL_STRING_U) {
        add_span(d, row, col > 0 ? col - 1 : 0, col > 0 ? col : col + 1,
                 BRD_DIAG_JSON_INVALID_STRING, emit);
    } else if (d->lex == DL_NUMBER) {
        finalize_number(d, col, emit);
    } else if (d->lex == DL_LITERAL) {
        add_span(d, (int)d->tok_row, d->tok_start,
                 col > d->tok_start ? col : d->tok_start + 1,
                 BRD_DIAG_JSON_EXPECT_VALUE, emit);
    } else if (d->lex == DL_SLASH) {
        add_span(d, (int)d->tok_row, d->tok_start, d->tok_start + 1,
                 BRD_DIAG_JSON_UNEXPECTED_CONTENT, emit);
    }
    if (d->comment && d->mode == BRD_DIAG_JSONC) {
        add_span(d, (int)d->comment_row, d->comment_off,
                 d->comment_off + 1, BRD_DIAG_JSON_INVALID_COMMENT, emit);
        d->comment = 0;
    }
    if (d->depth > 0) {
        DiagFrame *f = &d->stack[d->depth - 1];
        add_span(d, (int)f->open_row, f->open_off, f->open_off + 1,
                 BRD_DIAG_JSON_UNCLOSED, emit);
    }
    d->lex = DL_NORMAL;
}

void brd_diag_json_init(BrdDiag *d)
{
    d->depth = 0;
    d->comment = 0;
    d->top_done = 0;
    d->lex = DL_NORMAL;
    d->num_state = 0;
    d->u_left = 0;
    d->lit_kind = 0;
    d->lit_pos = 0;
    d->string_is_key = 0;
    d->string_bad = 0;
    d->num_bad = 0;
    d->tok_row = 0;
    d->tok_start = 0;
    d->esc_start = 0;
    d->comment_row = 0;
    d->comment_off = 0;
    d->pending_comma = 0;
    d->comma_row = 0;
    d->comma_off = 0;
}
