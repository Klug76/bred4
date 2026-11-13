#pragma once
#include "brd_diag.h"

#define BRD_DIAG_CKPT_ROWS 64
#define BRD_DIAG_DEPTH_MAX 512
#define BRD_DIAG_CKPT_HDR 4
#define BRD_DIAG_CKPT_BLOB_MAX (BRD_DIAG_CKPT_HDR + BRD_DIAG_DEPTH_MAX)
#define BRD_DIAG_ARENA_MAX (4u * 1024u * 1024u)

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
    uint8_t kind;       /* 0 = object, 1 = array */
    uint8_t state;      /* DiagCState */
    uint32_t open_row;
    uint32_t open_off;
} DiagFrame;

typedef struct {
    uint32_t off;
    uint16_t len;
    uint8_t valid;
    uint8_t pad;
} DiagCkpt;

struct BrdDiag {
    BrdDoc *doc;
    uint8_t lang;
    uint8_t mode;

    BrdDiagSpan *spans;
    uint32_t count, cap;
    uint32_t gen;
    uint32_t valid_to;
    int scan_row;
    uint32_t scan_off;
    uint32_t scan_version;
    bool eof_done;
    bool truncated;
    bool failed;
    int pad_rows;

    int resume_row;
    bool resume_pending;
    bool emit;
    uint32_t old_valid_to;
    int converge_max;
    int edit_min, edit_max;

    int conv_row;
    uint8_t conv_blob[BRD_DIAG_CKPT_BLOB_MAX];
    uint16_t conv_len;
    BrdDiagSpan *tail;
    uint32_t tail_count, tail_cap;

    DiagCkpt *ckpts;
    uint32_t ckpt_cap;
    uint8_t *arena;
    uint32_t arena_used, arena_cap;
    bool ckpt_full;

    DiagFrame stack[BRD_DIAG_DEPTH_MAX];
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
};

void brd_diag_add(BrdDiag *d, uint32_t row, uint32_t start, uint32_t end,
                  uint16_t code);

void brd_diag_json_init(BrdDiag *d);
void brd_diag_json_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                        uint32_t len, bool emit);
void brd_diag_json_row_end(BrdDiag *d, int row, uint32_t len, bool emit);
void brd_diag_json_eof(BrdDiag *d, int row, uint32_t col, bool emit);
