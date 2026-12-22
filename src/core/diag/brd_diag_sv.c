#include "brd_diag_internal.h"
#include <string.h>

/*
 * brd_diag_sv.c — structural SystemVerilog diagnostics: bracket and block
 * keyword balance, block comments and strings. Preprocessor lines and
 * escaped identifiers are skipped; declarations are not parsed.
 */

#define SV_CKPT_HDR 76
#define SV_CKPT_OPEN_MAX 79
#define SV_DEPTH_MAX 256

typedef enum {
    SV_NORMAL = 0,
    SV_LINE_COMMENT,
    SV_BLOCK_COMMENT,
    SV_BLOCK_STAR,
    SV_STRING,
    SV_STRING_ESC,
    SV_ESCAPED_ID,
} SvPhase;

typedef enum {
    SV_BLOCK_MODULE = 0,
    SV_BLOCK_MACROMODULE,
    SV_BLOCK_BEGIN,
    SV_BLOCK_CASE,
    SV_BLOCK_CASEX,
    SV_BLOCK_CASEZ,
    SV_BLOCK_RANDCASE,
    SV_BLOCK_GENERATE,
    SV_BLOCK_FORK,
    SV_BLOCK_CHECKER,
} SvBlockOpen;

typedef enum {
    SV_SIG_NONE = 0,
    SV_SIG_OP,
    SV_SIG_VALUE,
} SvSig;

typedef struct {
    uint32_t row;
    uint32_t off;
    uint8_t  kind;      /* 0 = bracket, 1 = block */
    uint8_t  open;      /* bracket char or SvBlockOpen */
    uint16_t pad;
} SvFrame;

typedef struct {
    uint8_t  phase;
    uint8_t  quote;
    uint8_t  pp_skip;
    uint8_t  pp_cont;
    uint8_t  pp_check;
    uint8_t  pending_slash;
    uint8_t  comma_pending;
    uint8_t  list_active;
    uint8_t  elem_phase;
    uint8_t  last_tok;
    uint8_t  sel_active;
    uint8_t  pending_param;
    uint8_t  stmt_active;
    uint8_t  stmt_kind;
    uint8_t  stmt_phase;
    uint8_t  stmt_last_tok;
    uint8_t  stmt_sel_active;
    uint8_t  stmt_last_len;
    uint8_t  ident_active;
    uint8_t  ident_overflow;
    uint8_t  ident_len;
    uint8_t  ident_buf[16];
    uint8_t  port_list_pending;
    uint8_t  header_import;
    uint8_t  last_sig;
    uint8_t  list_last_len;
    uint32_t list_last_row, list_last_off;
    uint32_t slash_row, slash_off;
    uint32_t ident_row, ident_off;
    uint32_t comment_row, comment_off;
    uint32_t quote_row, quote_off;
    uint32_t comma_row, comma_off;
    uint16_t list_depth;
    uint16_t sel_depth;
    uint16_t stmt_sel_depth;
    uint16_t br_depth;
    uint32_t stmt_last_row, stmt_last_off;
    int      depth;
    SvFrame  stack[SV_DEPTH_MAX];
} SvState;

static SvState *sv_state(BrdDiag *d)
{
    return (SvState *)d->state;
}

static bool is_space(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'
        || c == '\v';
}

static bool ident_start(uint8_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool ident_char(uint8_t c)
{
    return ident_start(c) || (c >= '0' && c <= '9') || c == '$';
}

static bool tok_eq(const uint8_t *p, uint32_t n, const char *lit)
{
    size_t len = strlen(lit);
    return n == len && memcmp(p, lit, len) == 0;
}

static int block_open_id(const uint8_t *p, uint32_t n)
{
    if (tok_eq(p, n, "module")) return SV_BLOCK_MODULE;
    if (tok_eq(p, n, "macromodule")) return SV_BLOCK_MACROMODULE;
    if (tok_eq(p, n, "begin")) return SV_BLOCK_BEGIN;
    if (tok_eq(p, n, "case")) return SV_BLOCK_CASE;
    if (tok_eq(p, n, "casex")) return SV_BLOCK_CASEX;
    if (tok_eq(p, n, "casez")) return SV_BLOCK_CASEZ;
    if (tok_eq(p, n, "randcase")) return SV_BLOCK_RANDCASE;
    if (tok_eq(p, n, "generate")) return SV_BLOCK_GENERATE;
    if (tok_eq(p, n, "fork")) return SV_BLOCK_FORK;
    if (tok_eq(p, n, "checker")) return SV_BLOCK_CHECKER;
    return -1;
}

static bool block_close_matches(uint8_t open, const uint8_t *p, uint32_t n)
{
    switch (open) {
    case SV_BLOCK_MODULE:
    case SV_BLOCK_MACROMODULE:
        return tok_eq(p, n, "endmodule");
    case SV_BLOCK_BEGIN:
        return tok_eq(p, n, "end");
    case SV_BLOCK_CASE:
    case SV_BLOCK_CASEX:
    case SV_BLOCK_CASEZ:
    case SV_BLOCK_RANDCASE:
        return tok_eq(p, n, "endcase");
    case SV_BLOCK_GENERATE:
        return tok_eq(p, n, "endgenerate");
    case SV_BLOCK_FORK:
        return tok_eq(p, n, "join") || tok_eq(p, n, "join_any")
            || tok_eq(p, n, "join_none");
    case SV_BLOCK_CHECKER:
        return tok_eq(p, n, "endchecker");
    default:
        return false;
    }
}

static bool block_is_close(const uint8_t *p, uint32_t n)
{
    return tok_eq(p, n, "endmodule") || tok_eq(p, n, "end")
        || tok_eq(p, n, "endcase") || tok_eq(p, n, "endgenerate")
        || tok_eq(p, n, "endchecker")
        || tok_eq(p, n, "join") || tok_eq(p, n, "join_any")
        || tok_eq(p, n, "join_none");
}

static uint8_t block_open_len(uint8_t open)
{
    switch (open) {
    case SV_BLOCK_MODULE: return 6;
    case SV_BLOCK_MACROMODULE: return 11;
    case SV_BLOCK_BEGIN: return 5;
    case SV_BLOCK_CASE: return 4;
    case SV_BLOCK_CASEX: return 5;
    case SV_BLOCK_CASEZ: return 5;
    case SV_BLOCK_RANDCASE: return 8;
    case SV_BLOCK_GENERATE: return 8;
    case SV_BLOCK_FORK: return 4;
    case SV_BLOCK_CHECKER: return 7;
    default: return 1;
    }
}

static uint8_t bracket_close(uint8_t open)
{
    if (open == '(') return ')';
    if (open == '[') return ']';
    if (open == '{') return '}';
    return 0;
}

/* Length of a compiler-directive name without the leading backtick. */
static int directive_word_len(const uint8_t *p, uint32_t len, uint32_t pos)
{
    static const char *const words[] = {
        "ifdef", "ifndef", "define", "undef", "undefineall", "elsif",
        "endif", "include", "timescale", "default_nettype", "resetall",
        "celldefine", "endcelldefine", "pragma", "line", "begin_keywords",
        "end_keywords", "unconnected_drive", "nounconnected_drive",
    };
    if (pos >= len || !ident_start(p[pos])) return 0;
    uint32_t n = 0;
    while (pos + n < len && ident_char(p[pos + n])) n++;
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
        size_t wl = strlen(words[i]);
        if (wl == n && memcmp(p + pos, words[i], wl) == 0) return (int)n;
    }
    return 0;
}

/* Index of the bracket frame matching `c`, above the nearest block frame.
 * Brackets are only closed inside their enclosing block. */
static int find_bracket_frame(const SvState *s, uint8_t c)
{
    for (int i = s->depth - 1; i >= 0; i--) {
        if (s->stack[i].kind != 0) return -1;
        if (bracket_close(s->stack[i].open) == c) return i;
    }
    return -1;
}

/* Index of the topmost block frame when it matches the closing word. */
static int find_block_frame(const SvState *s, const uint8_t *p, uint32_t n)
{
    for (int i = s->depth - 1; i >= 0; i--) {
        if (s->stack[i].kind != 1) continue;
        return block_close_matches(s->stack[i].open, p, n) ? i : -1;
    }
    return -1;
}

/* A close token proves the frames above it were never closed; report them
 * at their openers and drop them so the enclosing context can resync. */
static void report_unclosed_above(SvState *s, int keep, bool emit, BrdDiag *d)
{
    for (int i = keep + 1; i < s->depth; i++) {
        const SvFrame *f = &s->stack[i];
        uint16_t code = f->kind == 0 ? BRD_DIAG_SV_UNCLOSED_BRACKET
                                     : BRD_DIAG_SV_UNCLOSED_BLOCK;
        uint8_t n = f->kind == 0 ? 1 : block_open_len(f->open);
        if (emit)
            brd_diag_add(d, f->row, f->off, f->off + n, code);
    }
}

enum {
    SV_ELEM_START = 0,
    SV_ELEM_NAME,
    SV_ELEM_EXPR,
};

enum {
    SV_TOK_NONE = 0,
    SV_TOK_VALUE,
    SV_TOK_OP,
};

/* ── statement termination and declaration separators ────────────────── */

enum {
    SV_STMT_GENERIC = 0,
    SV_STMT_LOCALPARAM,
};

static bool stmt_is_type(const uint8_t *p, uint32_t n)
{
    static const char *const words[] = {
        "bit", "logic", "reg", "byte", "shortint", "int", "longint",
        "integer", "time", "real", "realtime", "shortreal", "string",
        "var", "wire", "wand", "wor", "tri", "triand", "trior", "trireg",
        "tri0", "tri1", "supply0", "supply1", "uwire", "interconnect",
        "chandle", "event", "void", "genvar", "signed", "unsigned",
        "packed", "struct", "enum", "union",
    };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++)
        if (tok_eq(p, n, words[i])) return true;
    return false;
}

static bool stmt_is_start(const uint8_t *p, uint32_t n)
{
    static const char *const words[] = {
        "assign", "typedef", "import", "export", "return", "break",
        "continue", "localparam", "parameter",
    };
    if (stmt_is_type(p, n)) return true;
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++)
        if (tok_eq(p, n, words[i])) return true;
    return false;
}

static bool stmt_is_block(const uint8_t *p, uint32_t n)
{
    static const char *const words[] = {
        "end", "endmodule", "endinterface", "endprogram", "endchecker",
        "endclass", "endpackage", "endconfig", "endfunction", "endtask",
        "endproperty", "endsequence", "endgroup", "endprimitive",
        "endclocking", "endgenerate", "endcase", "join", "join_any",
        "join_none", "begin", "else", "case", "casex", "casez", "randcase",
        "if", "for", "while", "repeat", "forever", "do", "always",
        "always_comb", "always_ff", "always_latch", "initial", "final",
        "generate", "module", "interface", "package", "program", "class",
        "function", "task", "property", "sequence", "checker", "covergroup",
        "fork", "specify", "endspecify", "clocking", "endclocking",
        "primitive", "endprimitive", "config", "endconfig", "table",
        "endtable", "default",
    };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++)
        if (tok_eq(p, n, words[i])) return true;
    return false;
}

static bool stmt_is_opword(const uint8_t *p, uint32_t n)
{
    static const char *const words[] = {
        "inside", "with", "dist", "matches", "iff", "and", "or", "not",
        "intersect", "throughout", "within", "before", "after", "until",
        "until_with", "implies", "nexttime",
    };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++)
        if (tok_eq(p, n, words[i])) return true;
    return false;
}

static void stmt_reset(SvState *s)
{
    s->stmt_active = 0;
    s->stmt_kind = SV_STMT_GENERIC;
    s->stmt_phase = SV_ELEM_START;
    s->stmt_last_tok = SV_TOK_OP;
    s->stmt_sel_active = 0;
    s->stmt_last_len = 0;
}

static void stmt_start(SvState *s, uint8_t kind)
{
    s->stmt_active = 1;
    s->stmt_kind = kind;
    s->stmt_phase = SV_ELEM_START;
    s->stmt_last_tok = SV_TOK_OP;
    s->stmt_sel_active = 0;
    s->stmt_last_len = 0;
}

static void stmt_set_last(SvState *s, int row, uint32_t off, uint32_t n)
{
    s->stmt_last_row = (uint32_t)row;
    s->stmt_last_off = off;
    s->stmt_last_len = n > 255 ? 255 : (uint8_t)n;
}

static void stmt_missing_semi(SvState *s, bool emit, BrdDiag *d)
{
    if (emit && s->stmt_last_len)
        brd_diag_add(d, s->stmt_last_row, s->stmt_last_off,
                     s->stmt_last_off + s->stmt_last_len,
                     BRD_DIAG_SV_MISSING_SEMICOLON);
}

static void stmt_missing_sep(int row, uint32_t off, uint32_t n, bool emit,
                             BrdDiag *d)
{
    if (emit)
        brd_diag_add(d, (uint32_t)row, off, off + n,
                     BRD_DIAG_SV_MISSING_SEPARATOR);
}

static void stmt_ident(SvState *s, const uint8_t *p, uint32_t n, int row,
                       uint32_t off, bool emit, BrdDiag *d)
{
    if (s->br_depth != 0) return;
    if (stmt_is_block(p, n)) {
        if (s->stmt_active) {
            stmt_missing_semi(s, emit, d);
            stmt_reset(s);
        }
        return;
    }
    if (!s->stmt_active) {
        if (!stmt_is_start(p, n)) return;
        stmt_start(s, tok_eq(p, n, "localparam") || tok_eq(p, n, "parameter")
                      ? SV_STMT_LOCALPARAM : SV_STMT_GENERIC);
        stmt_set_last(s, row, off, n);
        return;
    }
    if (stmt_is_type(p, n)) {
        if (s->stmt_phase == SV_ELEM_START) {
            s->stmt_last_tok = SV_TOK_OP;
            stmt_set_last(s, row, off, n);
        } else if (s->stmt_last_tok == SV_TOK_VALUE) {
            stmt_missing_semi(s, emit, d);
            stmt_start(s, SV_STMT_GENERIC);
            stmt_set_last(s, row, off, n);
        } else {
            s->stmt_phase = SV_ELEM_EXPR;
            s->stmt_last_tok = SV_TOK_VALUE;
            stmt_set_last(s, row, off, n);
        }
        return;
    }
    if (tok_eq(p, n, "parameter") || tok_eq(p, n, "localparam")) {
        if (s->stmt_last_tok == SV_TOK_VALUE) {
            /* A new declaration keyword after a completed value means the
             * previous declaration never ended; a repeated keyword inside
             * one declaration list is preceded by a comma. */
            stmt_missing_semi(s, emit, d);
            stmt_start(s, SV_STMT_LOCALPARAM);
        } else {
            s->stmt_phase = SV_ELEM_START;
            s->stmt_last_tok = SV_TOK_OP;
        }
        stmt_set_last(s, row, off, n);
        return;
    }
    if (stmt_is_start(p, n)) {
        if (s->stmt_last_tok == SV_TOK_VALUE) {
            stmt_missing_semi(s, emit, d);
            stmt_start(s, SV_STMT_GENERIC);
        }
        s->stmt_last_tok = SV_TOK_OP;
        stmt_set_last(s, row, off, n);
        return;
    }
    if (stmt_is_opword(p, n)) {
        s->stmt_phase = SV_ELEM_EXPR;
        s->stmt_last_tok = SV_TOK_OP;
        stmt_set_last(s, row, off, n);
        return;
    }
    switch (s->stmt_phase) {
    case SV_ELEM_START:
        s->stmt_phase = SV_ELEM_NAME;
        s->stmt_last_tok = SV_TOK_VALUE;
        break;
    case SV_ELEM_NAME:
        s->stmt_last_tok = SV_TOK_VALUE;
        break;
    default:
        if (s->stmt_last_tok == SV_TOK_VALUE) {
            if (s->stmt_kind == SV_STMT_LOCALPARAM)
                stmt_missing_sep(row, off, n, emit, d);
            s->stmt_phase = SV_ELEM_NAME;
        }
        s->stmt_last_tok = SV_TOK_VALUE;
        break;
    }
    stmt_set_last(s, row, off, n);
}

static void stmt_value(SvState *s, int row, uint32_t off, uint32_t n,
                       bool emit, BrdDiag *d)
{
    if (s->br_depth != 0 || !s->stmt_active) return;
    stmt_set_last(s, row, off, n);
    if (s->stmt_kind == SV_STMT_LOCALPARAM) {
        if (s->stmt_phase == SV_ELEM_NAME && s->stmt_last_tok == SV_TOK_VALUE)
            stmt_missing_sep(row, off, n, emit, d);
        s->stmt_phase = SV_ELEM_EXPR;
        s->stmt_last_tok = SV_TOK_VALUE;
    } else {
        if (s->stmt_phase == SV_ELEM_START) s->stmt_phase = SV_ELEM_EXPR;
        s->stmt_last_tok = SV_TOK_VALUE;
    }
}

static void stmt_comma(SvState *s, int row, uint32_t off)
{
    if (s->br_depth != 0 || !s->stmt_active) return;
    stmt_set_last(s, row, off, 1);
    s->stmt_phase = SV_ELEM_START;
    s->stmt_last_tok = SV_TOK_OP;
    s->stmt_sel_active = 0;
}

static void stmt_open(SvState *s, uint8_t c, int row, uint32_t off)
{
    if (s->br_depth != 0 || !s->stmt_active) return;
    stmt_set_last(s, row, off, 1);
    if (s->stmt_kind == SV_STMT_LOCALPARAM) {
        if (c == '[' && (s->stmt_phase == SV_ELEM_START
                         || s->stmt_phase == SV_ELEM_NAME)) {
            s->stmt_sel_active = 1;
            s->stmt_sel_depth = (uint16_t)(s->depth + 1);
        } else {
            s->stmt_phase = SV_ELEM_EXPR;
            s->stmt_last_tok = SV_TOK_OP;
        }
    } else {
        s->stmt_last_tok = SV_TOK_OP;
    }
}

static void stmt_close(SvState *s, int row, uint32_t off, uint32_t pre)
{
    if (s->br_depth != 0 || !s->stmt_active) return;
    stmt_set_last(s, row, off, 1);
    if (s->stmt_kind == SV_STMT_LOCALPARAM) {
        if (s->stmt_sel_active && pre == (uint32_t)s->stmt_sel_depth) {
            s->stmt_sel_active = 0;
            s->stmt_last_tok = s->stmt_phase == SV_ELEM_NAME
                ? SV_TOK_VALUE : SV_TOK_OP;
        } else {
            s->stmt_last_tok = SV_TOK_VALUE;
            if (s->stmt_phase == SV_ELEM_START)
                s->stmt_phase = SV_ELEM_EXPR;
        }
    } else {
        s->stmt_last_tok = SV_TOK_VALUE;
    }
}

static void stmt_op(SvState *s, uint8_t c, int row, uint32_t off, uint32_t n)
{
    if (s->br_depth != 0 || !s->stmt_active) return;
    stmt_set_last(s, row, off, n);
    if (s->stmt_kind == SV_STMT_LOCALPARAM) {
        if (c == '=' && (s->stmt_phase == SV_ELEM_START
                         || s->stmt_phase == SV_ELEM_NAME))
            s->stmt_phase = SV_ELEM_EXPR;
        else if (s->stmt_phase == SV_ELEM_NAME)
            s->stmt_phase = SV_ELEM_EXPR;
    }
    s->stmt_last_tok = SV_TOK_OP;
}

static void stmt_scope(SvState *s, int row, uint32_t off)
{
    if (s->br_depth != 0 || !s->stmt_active) return;
    stmt_set_last(s, row, off, 2);
    s->stmt_last_tok = SV_TOK_OP;
}

static void stmt_hash(SvState *s, int row, uint32_t off)
{
    if (s->br_depth != 0 || !s->stmt_active) return;
    stmt_set_last(s, row, off, 1);
    s->stmt_last_tok = SV_TOK_OP;
}

static bool list_type_word(const uint8_t *p, uint32_t n)
{
    static const char *const words[] = {
        "bit", "logic", "reg", "byte", "shortint", "int", "longint",
        "integer", "time", "shortreal", "real", "realtime", "string",
        "type", "signed", "unsigned", "var", "wire", "wand", "wor", "tri",
        "triand", "trior", "trireg", "tri0", "tri1", "supply0", "supply1",
        "uwire", "struct", "enum", "union", "packed", "interconnect",
        "chandle", "event", "void", "genvar", "input", "output", "inout",
        "ref",
    };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++)
        if (tok_eq(p, n, words[i])) return true;
    return false;
}

static bool list_operator_word(const uint8_t *p, uint32_t n)
{
    static const char *const words[] = {
        "inside", "with", "dist", "matches", "iff", "and", "or", "not",
        "intersect", "throughout", "within", "before", "after", "until",
        "until_with", "implies", "nexttime",
    };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++)
        if (tok_eq(p, n, words[i])) return true;
    return false;
}

static bool list_terminator_word(const uint8_t *p, uint32_t n)
{
    static const char *const words[] = {
        "end", "endmodule", "endinterface", "endprogram", "endchecker",
        "endclass", "endpackage", "endconfig", "endfunction", "endtask",
        "endproperty", "endsequence", "endgroup", "endprimitive",
        "endclocking", "endgenerate", "join", "join_any", "join_none",
        "begin", "else", "case", "casex", "casez", "randcase", "if", "for",
        "while", "always", "always_comb", "always_ff", "always_latch",
        "assign", "initial", "generate", "module", "interface", "package",
        "program", "class", "function", "task", "property", "sequence",
        "checker", "covergroup", "fork", "import", "export", "typedef",
        "return", "break", "continue", "default",
    };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++)
        if (tok_eq(p, n, words[i])) return true;
    return false;
}

static void list_reset(SvState *s)
{
    s->list_active = 0;
    s->elem_phase = SV_ELEM_START;
    s->last_tok = SV_TOK_OP;
    s->sel_active = 0;
    s->list_depth = 0;
    s->sel_depth = 0;
    s->list_last_len = 0;
}

static void list_start(SvState *s)
{
    s->list_active = 1;
    s->list_depth = (uint16_t)s->depth;
    s->elem_phase = SV_ELEM_START;
    s->last_tok = SV_TOK_OP;
    s->sel_active = 0;
    s->sel_depth = 0;
    s->list_last_len = 0;
}

static void list_note_tok(SvState *s, int row, uint32_t off, uint32_t n)
{
    if (!s->list_active || s->depth != (int)s->list_depth) return;
    s->list_last_row = (uint32_t)row;
    s->list_last_off = off;
    s->list_last_len = n > 255 ? 255 : (uint8_t)n;
}

static bool list_direction_word(const uint8_t *p, uint32_t n)
{
    return tok_eq(p, n, "input") || tok_eq(p, n, "output")
        || tok_eq(p, n, "inout") || tok_eq(p, n, "ref");
}

static void list_missing_comma(SvState *s, int row, uint32_t off, uint32_t n,
                               bool emit, BrdDiag *d)
{
    if (!emit) return;
    if (s->list_last_len)
        brd_diag_add(d, s->list_last_row, s->list_last_off,
                     s->list_last_off + s->list_last_len,
                     BRD_DIAG_SV_MISSING_COMMA);
    else
        brd_diag_add(d, (uint32_t)row, off, off + n,
                     BRD_DIAG_SV_MISSING_COMMA);
}

static void list_ident(SvState *s, const uint8_t *p, uint32_t n, int row,
                       uint32_t off, bool emit, BrdDiag *d)
{
    if (!s->list_active || s->depth != (int)s->list_depth) return;
    if (list_terminator_word(p, n)) {
        list_reset(s);
        return;
    }
    if (list_direction_word(p, n)) {
        if ((s->elem_phase == SV_ELEM_NAME
             || s->elem_phase == SV_ELEM_EXPR)
            && s->last_tok == SV_TOK_VALUE)
            list_missing_comma(s, row, off, n, emit, d);
        s->elem_phase = SV_ELEM_START;
        s->last_tok = SV_TOK_OP;
        s->sel_active = 0;
        list_note_tok(s, row, off, n);
        return;
    }
    if (tok_eq(p, n, "parameter") || tok_eq(p, n, "localparam")) {
        if (s->elem_phase == SV_ELEM_EXPR && s->last_tok == SV_TOK_VALUE)
            list_missing_comma(s, row, off, n, emit, d);
        s->elem_phase = SV_ELEM_START;
        s->last_tok = SV_TOK_OP;
        list_note_tok(s, row, off, n);
        return;
    }
    if (list_operator_word(p, n)) {
        s->elem_phase = SV_ELEM_EXPR;
        s->last_tok = SV_TOK_OP;
        list_note_tok(s, row, off, n);
        return;
    }
    if (s->elem_phase == SV_ELEM_START && list_type_word(p, n)) {
        s->last_tok = SV_TOK_OP;
        list_note_tok(s, row, off, n);
        return;
    }
    switch (s->elem_phase) {
    case SV_ELEM_START:
        s->elem_phase = SV_ELEM_NAME;
        s->last_tok = SV_TOK_VALUE;
        break;
    case SV_ELEM_NAME:
        /* Type/name ambiguity: `parameter my_type P` is legal. */
        s->last_tok = SV_TOK_VALUE;
        break;
    default:
        if (s->last_tok == SV_TOK_VALUE) {
            list_missing_comma(s, row, off, n, emit, d);
            s->elem_phase = SV_ELEM_NAME;
        }
        s->last_tok = SV_TOK_VALUE;
        break;
    }
    list_note_tok(s, row, off, n);
}

static void sv_init(BrdDiag *d)
{
    SvState *s = sv_state(d);
    memset(s, 0, sizeof(*s));
    s->pp_check = 1;
}

static void push_frame(SvState *s, int kind, int open, int row, uint32_t off,
                       bool emit, BrdDiag *d)
{
    if (s->depth >= SV_DEPTH_MAX) {
        if (emit)
            brd_diag_add(d, (uint32_t)row, off, off + 1,
                         BRD_DIAG_SV_NESTING_TOO_DEEP);
        return;
    }
    SvFrame *f = &s->stack[s->depth++];
    f->row = (uint32_t)row;
    f->off = off;
    f->kind = (uint8_t)kind;
    f->open = (uint8_t)open;
    f->pad = 0;
    if (kind == 0) s->br_depth++;
}

static void pop_to(SvState *s, int new_depth)
{
    for (int i = new_depth; i < s->depth; i++)
        if (s->stack[i].kind == 0 && s->br_depth > 0) s->br_depth--;
    s->depth = new_depth;
}

static void handle_close(SvState *s, uint8_t c, int row, uint32_t off,
                         bool emit, BrdDiag *d)
{
    (void)row;
    (void)off;
    int mi = find_bracket_frame(s, c);
    if (mi >= 0) {
        report_unclosed_above(s, mi, emit, d);
        pop_to(s, mi);
        return;
    }
    if (emit)
        brd_diag_add(d, (uint32_t)row, off, off + 1,
                     BRD_DIAG_SV_STRAY_CLOSE);
}

static bool header_keyword(const uint8_t *p, uint32_t n)
{
    return tok_eq(p, n, "module") || tok_eq(p, n, "macromodule")
        || tok_eq(p, n, "interface") || tok_eq(p, n, "program")
        || tok_eq(p, n, "checker");
}

static bool ident_is_keyword(const uint8_t *p, uint32_t n)
{
    return block_open_id(p, n) >= 0 || block_is_close(p, n)
        || stmt_is_block(p, n) || stmt_is_start(p, n)
        || list_type_word(p, n) || list_direction_word(p, n)
        || list_operator_word(p, n);
}

static void handle_ident(SvState *s, const uint8_t *p, uint32_t n, int row,
                         uint32_t off, bool emit, BrdDiag *d)
{
    s->last_sig = ident_is_keyword(p, n) ? SV_SIG_OP : SV_SIG_VALUE;
    if (header_keyword(p, n)) s->port_list_pending = 1;
    if (tok_eq(p, n, "import") && s->port_list_pending)
        s->header_import = 1;
    stmt_ident(s, p, n, row, off, emit, d);
    list_ident(s, p, n, row, off, emit, d);
    int open = block_open_id(p, n);
    if (open >= 0) {
        push_frame(s, 1, open, row, off, emit, d);
        return;
    }
    if (!block_is_close(p, n)) return;
    int mi = find_block_frame(s, p, n);
    if (mi >= 0) {
        report_unclosed_above(s, mi, emit, d);
        pop_to(s, mi);
        return;
    }
    if (emit) {
        uint16_t code = BRD_DIAG_SV_UNEXPECTED_BLOCK_END;
        if (s->depth > 0 && s->stack[s->depth - 1].kind == 1)
            code = BRD_DIAG_SV_MISMATCHED_BLOCK_END;
        brd_diag_add(d, (uint32_t)row, off, off + n, code);
    }
}

static void sv_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                    uint32_t len, bool emit)
{
    SvState *s = sv_state(d);
    uint32_t i = 0;

    if (s->pp_skip) return;

    if (s->pending_slash) {
        s->pp_check = 0;
        if (len > 0) {
            s->pending_slash = 0;
            if (p[0] == '/') {
                s->phase = SV_LINE_COMMENT;
                return;
            }
            if (p[0] == '*') {
                s->phase = SV_BLOCK_COMMENT;
                s->comment_row = (uint32_t)row;
                s->comment_off = off > 0 ? off - 1 : 0;
                i = 1;
            } else if (s->last_sig != SV_SIG_VALUE) {
                if (emit)
                    brd_diag_add_warn(d, s->slash_row, s->slash_off,
                                      s->slash_off + 1,
                                      BRD_DIAG_SV_POSSIBLE_COMMENT);
                if (s->stmt_active) stmt_reset(s);
                s->phase = SV_LINE_COMMENT;
                return;
            } else {
                s->last_sig = SV_SIG_OP;
            }
        }
    }

    if (s->pp_check && s->phase == SV_NORMAL) {
        uint32_t j = i;
        while (j < len && is_space(p[j])) j++;
        if (j == len) return;
        if (p[j] == '`') {
            s->comma_pending = 0;
            s->pending_param = 0;
            s->last_tok = SV_TOK_OP;
            s->pp_skip = 1;
            s->pp_check = 0;
            return;
        }
        int dw = directive_word_len(p, len, j);
        if (dw > 0) {
            uint32_t k = j + (uint32_t)dw;
            while (k < len && is_space(p[k])) k++;
            bool looks_like_directive = k == len || ident_start(p[k])
                || (p[k] >= '0' && p[k] <= '9') || p[k] == '('
                || p[k] == '$' || p[k] == '\\' || p[k] == '"';
            if (looks_like_directive) {
                if (emit)
                    brd_diag_add_warn(d, (uint32_t)row, off + j,
                                      off + j + (uint32_t)dw,
                                      BRD_DIAG_SV_MISSING_BACKTICK);
                s->comma_pending = 0;
                s->pending_param = 0;
                s->last_tok = SV_TOK_OP;
                s->pp_skip = 1;
                s->pp_check = 0;
                return;
            }
        }
        s->pp_check = 0;
        i = j;
    }

    while (i < len) {
        uint8_t c = p[i];
        if (s->ident_active) {
            while (i < len && ident_char(p[i])) {
                if (!s->ident_overflow) {
                    if (s->ident_len < sizeof(s->ident_buf) - 1)
                        s->ident_buf[s->ident_len++] = p[i];
                    else
                        s->ident_overflow = 1;
                }
                i++;
            }
            if (i == len) return;
            if (!s->ident_overflow)
                handle_ident(s, s->ident_buf, s->ident_len,
                             (int)s->ident_row, s->ident_off, emit, d);
            s->ident_active = 0;
            continue;
        }
        switch (s->phase) {
        case SV_LINE_COMMENT:
            return;
        case SV_BLOCK_COMMENT:
            if (c == '*') s->phase = SV_BLOCK_STAR;
            i++;
            continue;
        case SV_BLOCK_STAR:
            if (c == '/') s->phase = SV_NORMAL;
            else if (c != '*') s->phase = SV_BLOCK_COMMENT;
            i++;
            continue;
        case SV_STRING:
            if (c == '\\') s->phase = SV_STRING_ESC;
            else if (c == '"') {
                s->phase = SV_NORMAL;
                s->last_sig = SV_SIG_VALUE;
            } else if (c == '\r' || c == '\n') {
                if (emit)
                    brd_diag_add(d, s->quote_row, s->quote_off,
                                 s->quote_off + 1,
                                 BRD_DIAG_SV_UNTERMINATED_STRING);
                s->phase = SV_NORMAL;
            }
            i++;
            continue;
        case SV_STRING_ESC:
            s->phase = SV_STRING;
            i++;
            continue;
        case SV_ESCAPED_ID:
            if (is_space(c)) s->phase = SV_NORMAL;
            i++;
            continue;
        default:
            break;
        }

        if (is_space(c)) {
            i++;
            continue;
        }
        bool param_open = s->pending_param && c == '(';
        s->pending_param = 0;
        if (c == '/') {
            if (i + 1 < len) {
                if (p[i + 1] == '/') {
                    s->phase = SV_LINE_COMMENT;
                    return;
                }
                if (p[i + 1] == '*') {
                    s->phase = SV_BLOCK_COMMENT;
                    s->comment_row = (uint32_t)row;
                    s->comment_off = off + i;
                    i += 2;
                    continue;
                }
                if (p[i + 1] == '=') {
                    stmt_op(s, c, row, off + i, 2);
                    s->last_sig = SV_SIG_OP;
                    i += 2;
                    continue;
                }
                if (s->last_sig != SV_SIG_VALUE) {
                    if (emit)
                        brd_diag_add_warn(d, (uint32_t)row, off + i,
                                          off + i + 1,
                                          BRD_DIAG_SV_POSSIBLE_COMMENT);
                    if (s->stmt_active) stmt_reset(s);
                    s->phase = SV_LINE_COMMENT;
                    return;
                }
                s->last_sig = SV_SIG_OP;
            } else {
                s->pending_slash = 1;
                s->slash_row = (uint32_t)row;
                s->slash_off = off + i;
                return;
            }
        }
        if (c == '"') {
            s->comma_pending = 0;
            s->last_sig = SV_SIG_VALUE;
            stmt_value(s, row, off + i, 1, emit, d);
            if (s->list_active && s->depth == (int)s->list_depth) {
                if (s->elem_phase == SV_ELEM_NAME
                    && s->last_tok == SV_TOK_VALUE)
                    list_missing_comma(s, row, off + i, 1, emit, d);
                s->elem_phase = SV_ELEM_EXPR;
                s->last_tok = SV_TOK_VALUE;
                list_note_tok(s, row, off + i, 1);
            }
            s->phase = SV_STRING;
            s->quote = c;
            s->quote_row = (uint32_t)row;
            s->quote_off = off + i;
            i++;
            continue;
        }
        if (c == '\\') {
            s->comma_pending = 0;
            s->last_sig = SV_SIG_VALUE;
            s->phase = SV_ESCAPED_ID;
            i++;
            continue;
        }
        if (c == '#') {
            stmt_hash(s, row, off + i);
            s->last_sig = SV_SIG_OP;
            if (s->list_active && s->depth == (int)s->list_depth)
                s->last_tok = SV_TOK_OP;
            if (!s->list_active)
                s->pending_param = 1;
            i++;
            continue;
        }
        if (c == '(' || c == '[' || c == '{') {
            s->comma_pending = 0;
            bool port_open = !param_open && c == '(' && s->br_depth == 0
                && s->port_list_pending;
            if (param_open) {
                s->last_sig = SV_SIG_OP;
                push_frame(s, 0, c, row, off + i, emit, d);
                list_start(s);
                i++;
                continue;
            }
            if (port_open) {
                s->port_list_pending = 0;
                s->header_import = 0;
                s->last_sig = SV_SIG_OP;
                push_frame(s, 0, c, row, off + i, emit, d);
                list_start(s);
                i++;
                continue;
            }
            s->last_sig = SV_SIG_OP;
            stmt_open(s, c, row, off + i);
            if (s->list_active && s->depth == (int)s->list_depth) {
                bool attr_open = c == '(' && i + 1 < len
                    && p[i + 1] == '*';
                if ((c == '[' || attr_open)
                    && (s->elem_phase == SV_ELEM_START
                        || s->elem_phase == SV_ELEM_NAME)) {
                    s->sel_active = 1;
                    s->sel_depth = (uint16_t)(s->depth + 1);
                } else if (c == '[') {
                    s->last_tok = SV_TOK_OP;
                } else {
                    s->elem_phase = SV_ELEM_EXPR;
                    s->last_tok = SV_TOK_OP;
                }
            }
            push_frame(s, 0, c, row, off + i, emit, d);
            i++;
            continue;
        }
        if (c == ')' || c == ']' || c == '}') {
            uint32_t pre = (uint32_t)s->depth;
            if (s->comma_pending) {
                if (emit)
                    brd_diag_add(d, s->comma_row, s->comma_off,
                                 s->comma_off + 1,
                                 BRD_DIAG_SV_TRAILING_COMMA);
                s->comma_pending = 0;
            }
            bool list_close = s->list_active
                && pre == (uint32_t)s->list_depth;
            handle_close(s, c, row, off + i, emit, d);
            stmt_close(s, row, off + i, pre);
            if (list_close) {
                list_reset(s);
            } else if (s->list_active) {
                if (s->depth < (int)s->list_depth) {
                    list_reset(s);
                } else if (s->depth == (int)s->list_depth) {
                    if (s->sel_active && pre == (uint32_t)s->sel_depth) {
                        s->sel_active = 0;
                        s->last_tok = s->elem_phase == SV_ELEM_NAME
                            ? SV_TOK_VALUE : SV_TOK_OP;
                    } else {
                        s->last_tok = SV_TOK_VALUE;
                        if (s->elem_phase == SV_ELEM_START)
                            s->elem_phase = SV_ELEM_EXPR;
                    }
                }
            }
            if (s->list_active && s->depth == (int)s->list_depth)
                list_note_tok(s, row, off + i, 1);
            s->last_sig = SV_SIG_VALUE;
            i++;
            continue;
        }
        if (c == ';') {
            s->comma_pending = 0;
            s->pending_param = 0;
            s->last_sig = SV_SIG_OP;
            if (s->br_depth == 0) {
                if (s->header_import)
                    s->header_import = 0;
                else
                    s->port_list_pending = 0;
            }
            if (s->list_active && s->depth == (int)s->list_depth)
                list_reset(s);
            if (s->stmt_active && s->br_depth == 0)
                stmt_reset(s);
            i++;
            continue;
        }
        if (c == ',') {
            s->last_sig = SV_SIG_OP;
            stmt_comma(s, row, off + i);
            if (s->list_active && s->depth == (int)s->list_depth) {
                s->elem_phase = SV_ELEM_START;
                s->last_tok = SV_TOK_OP;
                s->sel_active = 0;
                list_note_tok(s, row, off + i, 1);
            }
            s->comma_pending = 1;
            s->comma_row = (uint32_t)row;
            s->comma_off = off + i;
            i++;
            continue;
        }
        if (c >= '0' && c <= '9') {
            uint32_t k = i + 1;
            while (k < len && (ident_char(p[k]) || p[k] == '.')) k++;
            s->last_sig = SV_SIG_VALUE;
            stmt_value(s, row, off + i, k - i, emit, d);
            if (s->list_active && s->depth == (int)s->list_depth) {
                if (s->elem_phase == SV_ELEM_NAME
                    && s->last_tok == SV_TOK_VALUE)
                    list_missing_comma(s, row, off + i, k - i, emit, d);
                s->elem_phase = SV_ELEM_EXPR;
                s->last_tok = SV_TOK_VALUE;
                list_note_tok(s, row, off + i, k - i);
            }
            i = k;
            continue;
        }
        if (c == ':' && i + 1 < len && p[i + 1] == ':') {
            s->last_sig = SV_SIG_OP;
            stmt_scope(s, row, off + i);
            if (s->list_active && s->depth == (int)s->list_depth) {
                s->last_tok = SV_TOK_OP;
                list_note_tok(s, row, off + i, 2);
            }
            i += 2;
            continue;
        }
        if (ident_start(c)) {
            s->comma_pending = 0;
            s->pending_param = 0;
            s->ident_active = 1;
            s->ident_overflow = 0;
            s->ident_len = 0;
            s->ident_row = (uint32_t)row;
            s->ident_off = off + i;
            continue;
        }
        s->comma_pending = 0;
        s->pending_param = 0;
        s->last_sig = SV_SIG_OP;
        stmt_op(s, c, row, off + i, 1);
        if (s->list_active && s->depth == (int)s->list_depth) {
            if (s->elem_phase == SV_ELEM_NAME)
                s->elem_phase = SV_ELEM_EXPR;
            s->last_tok = SV_TOK_OP;
            list_note_tok(s, row, off + i, 1);
        }
        i++;
    }
}

static void sv_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    SvState *s = sv_state(d);
    if (s->ident_active) {
        if (!s->ident_overflow)
            handle_ident(s, s->ident_buf, s->ident_len,
                         (int)s->ident_row, s->ident_off, emit, d);
        s->ident_active = 0;
    }
    if (s->pending_slash) {
        if (s->last_sig != SV_SIG_VALUE) {
            if (emit)
                brd_diag_add_warn(d, s->slash_row, s->slash_off,
                                  s->slash_off + 1,
                                  BRD_DIAG_SV_POSSIBLE_COMMENT);
            if (s->stmt_active) stmt_reset(s);
        } else {
            s->last_sig = SV_SIG_OP;
        }
        s->pending_slash = 0;
    }
    s->pending_param = 0;


    if (s->phase == SV_LINE_COMMENT || s->phase == SV_ESCAPED_ID)
        s->phase = SV_NORMAL;
    else if (s->phase == SV_STRING_ESC)
        s->phase = SV_STRING;
    else if (s->phase == SV_STRING) {
        if (emit)
            brd_diag_add(d, s->quote_row, s->quote_off, s->quote_off + 1,
                         BRD_DIAG_SV_UNTERMINATED_STRING);
        s->phase = SV_NORMAL;
    }
    s->pp_check = s->phase == SV_NORMAL;

    if (s->pp_skip) {
        BrdLineBytes lb = brd_doc_line_bytes(d->doc, row);
        uint32_t last = lb.len < len ? lb.len : len;
        while (last > 0 && is_space(lb.ptr[last - 1])) last--;
        s->pp_cont = last > 0 && lb.ptr[last - 1] == '\\';
        s->pp_skip = s->pp_cont;
    } else {
        s->pp_cont = 0;
    }
}

static void add_eof_span(BrdDiag *d, uint32_t row, uint32_t start,
                         uint32_t end, uint16_t code, bool emit)
{
    if (!emit) return;
    if (end < start) end = start;
    brd_diag_add_ex(d, row, start, end, code, BRD_DIAG_SPAN_EOF);
}

static void sv_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    (void)row;
    (void)col;
    SvState *s = sv_state(d);
    if (s->phase == SV_BLOCK_COMMENT || s->phase == SV_BLOCK_STAR)
        add_eof_span(d, s->comment_row, s->comment_off,
                     s->comment_off + 2, BRD_DIAG_SV_UNTERMINATED_COMMENT,
                     emit);
    if (s->phase == SV_STRING || s->phase == SV_STRING_ESC)
        add_eof_span(d, s->quote_row, s->quote_off, s->quote_off + 1,
                     BRD_DIAG_SV_UNTERMINATED_STRING, emit);
    if (s->stmt_active)
        stmt_missing_semi(s, emit, d);

    for (int i = 0; i < s->depth && i < SV_DEPTH_MAX; i++) {
        const SvFrame *f = &s->stack[i];
        uint16_t code = f->kind == 0 ? BRD_DIAG_SV_UNCLOSED_BRACKET
                                     : BRD_DIAG_SV_UNCLOSED_BLOCK;
        uint8_t n = f->kind == 0 ? 1 : block_open_len(f->open);
        add_eof_span(d, f->row, f->off, f->off + n, code, emit);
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

static bool sv_state_clean(const BrdDiag *d)
{
    const SvState *s = (const SvState *)d->state;
    return s->depth <= SV_CKPT_OPEN_MAX && !s->ident_active
        && !s->pending_slash && !s->pending_param;
}

static uint16_t sv_state_save(const BrdDiag *d, uint8_t *out)
{
    const SvState *s = (const SvState *)d->state;
    out[0] = s->phase;
    out[1] = s->quote;
    out[2] = s->pp_skip;
    out[3] = s->pp_cont;
    out[4] = (uint8_t)(s->depth & 0xFF);
    out[5] = (uint8_t)((s->depth >> 8) & 0xFF);
    out[6] = s->pp_check;
    out[7] = 0;
    wr32(out + 8, s->comment_row);
    wr32(out + 12, s->comment_off);
    wr32(out + 16, s->quote_row);
    wr32(out + 20, s->quote_off);
    wr32(out + 24, s->comma_row);
    wr32(out + 28, s->comma_off);
    out[32] = s->comma_pending;
    out[33] = 0;
    out[34] = 0;
    out[35] = 0;
    out[36] = s->list_active;
    out[37] = s->elem_phase;
    out[38] = s->last_tok;
    out[39] = s->sel_active;
    out[40] = (uint8_t)(s->list_depth & 0xFF);
    out[41] = (uint8_t)((s->list_depth >> 8) & 0xFF);
    out[42] = (uint8_t)(s->sel_depth & 0xFF);
    out[43] = (uint8_t)((s->sel_depth >> 8) & 0xFF);
    out[44] = 0;
    out[45] = 0;
    out[46] = 0;
    out[47] = 0;
    out[48] = s->stmt_active;
    out[49] = s->stmt_kind;
    out[50] = s->stmt_phase;
    out[51] = s->stmt_last_tok;
    out[52] = s->stmt_sel_active;
    out[53] = s->stmt_last_len;
    out[54] = (uint8_t)(s->stmt_sel_depth & 0xFF);
    out[55] = (uint8_t)((s->stmt_sel_depth >> 8) & 0xFF);
    wr32(out + 56, s->stmt_last_row);
    wr32(out + 60, s->stmt_last_off);
    out[64] = s->port_list_pending;
    out[65] = s->header_import;
    out[66] = s->last_sig;
    out[67] = s->list_last_len;
    wr32(out + 68, s->list_last_row);
    wr32(out + 72, s->list_last_off);
    uint32_t n = SV_CKPT_HDR;
    uint8_t stored = 0;
    for (int i = 0; i < s->depth && i < SV_CKPT_OPEN_MAX; i++) {
        if (n + 12 > BRD_DIAG_CKPT_BLOB_MAX) break;
        wr32(out + n, s->stack[i].row);
        wr32(out + n + 4, s->stack[i].off);
        out[n + 8] = s->stack[i].kind;
        out[n + 9] = s->stack[i].open;
        out[n + 10] = 0;
        out[n + 11] = 0;
        n += 12;
        stored++;
    }
    out[7] = stored;
    return (uint16_t)n;
}

static void sv_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                             int row, uint32_t off)
{
    SvState *s = sv_state(d);
    sv_init(d);
    if (!blob || len < SV_CKPT_HDR) return;
    s->phase = blob[0] <= SV_ESCAPED_ID ? blob[0] : SV_NORMAL;
    s->quote = blob[1];
    s->pp_skip = blob[2];
    s->pp_cont = blob[3];
    s->pp_check = blob[6];
    s->depth = (int)((uint16_t)blob[4] | ((uint16_t)blob[5] << 8));
    s->comment_row = rd32(blob + 8);
    s->comment_off = rd32(blob + 12);
    s->quote_row = rd32(blob + 16);
    s->quote_off = rd32(blob + 20);
    s->comma_row = rd32(blob + 24);
    s->comma_off = rd32(blob + 28);
    s->comma_pending = blob[32] != 0;
    s->list_active = blob[36] != 0;
    s->elem_phase = blob[37] <= SV_ELEM_EXPR ? blob[37] : SV_ELEM_START;
    s->last_tok = blob[38] <= SV_TOK_OP ? blob[38] : SV_TOK_OP;
    s->sel_active = blob[39] != 0;
    s->list_depth = (uint16_t)((uint16_t)blob[40] | ((uint16_t)blob[41] << 8));
    s->sel_depth = (uint16_t)((uint16_t)blob[42] | ((uint16_t)blob[43] << 8));
    s->stmt_active = blob[48] != 0;
    s->stmt_kind = blob[49] <= SV_STMT_LOCALPARAM ? blob[49] : SV_STMT_GENERIC;
    s->stmt_phase = blob[50] <= SV_ELEM_EXPR ? blob[50] : SV_ELEM_START;
    s->stmt_last_tok = blob[51] <= SV_TOK_OP ? blob[51] : SV_TOK_OP;
    s->stmt_sel_active = blob[52] != 0;
    s->stmt_last_len = blob[53];
    s->stmt_sel_depth = (uint16_t)((uint16_t)blob[54] | ((uint16_t)blob[55] << 8));
    s->stmt_last_row = rd32(blob + 56);
    s->stmt_last_off = rd32(blob + 60);
    s->port_list_pending = blob[64] != 0;
    s->header_import = blob[65] != 0;
    s->last_sig = blob[66] <= SV_SIG_VALUE ? blob[66] : SV_SIG_NONE;
    s->list_last_len = blob[67];
    s->list_last_row = rd32(blob + 68);
    s->list_last_off = rd32(blob + 72);
    if (s->depth > SV_DEPTH_MAX) s->depth = SV_DEPTH_MAX;
    int stored = blob[7];
    uint16_t p = SV_CKPT_HDR;
    for (int i = 0; i < s->depth; i++) {
        SvFrame *f = &s->stack[i];
        if (i < stored && p + 12 <= len && p + 12 <= (int)BRD_DIAG_CKPT_BLOB_MAX) {
            f->row = rd32(blob + p);
            f->off = rd32(blob + p + 4);
            f->kind = blob[p + 8];
            f->open = blob[p + 9];
            p += 12;
        } else {
            f->row = (uint32_t)row;
            f->off = off;
            f->kind = 0;
            f->open = '(';
        }
        f->pad = 0;
    }
    s->br_depth = 0;
    for (int i = 0; i < s->depth; i++)
        if (s->stack[i].kind == 0) s->br_depth++;
}

static const BrdDiagImpl k_sv_impl = {
    .state_size = sizeof(SvState),
    .init = sv_init,
    .scan = sv_scan,
    .row_end = sv_row_end,
    .eof = sv_eof,
    .state_clean = sv_state_clean,
    .state_save = sv_state_save,
    .state_restore = sv_state_restore,
};

const BrdDiagImpl *brd_diag_systemverilog_impl(void)
{
    return &k_sv_impl;
}
