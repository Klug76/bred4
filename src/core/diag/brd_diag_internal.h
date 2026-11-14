#pragma once
#include "brd_diag.h"

#define BRD_DIAG_CKPT_ROWS 64
#define BRD_DIAG_CKPT_BLOB_MAX 1024u
#define BRD_DIAG_ARENA_MAX (4u * 1024u * 1024u)

/* The span was produced by impl->eof and depends on the final document
 * state: an edit anywhere may invalidate it, so it is re-emitted instead
 * of being kept as a valid prefix span. */
#define BRD_DIAG_SPAN_EOF 0x01u

typedef struct {
    uint32_t off;
    uint16_t len;
    uint8_t valid;
    uint8_t pad;
} DiagCkpt;

/* One validator backend. Its parser state is opaque to the common pass:
 * the impl allocates it through BrdDiag.state and serializes it into the
 * checkpoints every BRD_DIAG_CKPT_ROWS rows. */
typedef struct {
    size_t   state_size;
    void   (*init)(BrdDiag *d);
    void   (*scan)(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                   uint32_t len, bool emit);
    void   (*row_end)(BrdDiag *d, int row, uint32_t len, bool emit);
    void   (*eof)(BrdDiag *d, int row, uint32_t col, bool emit);
    uint16_t (*state_save)(const BrdDiag *d, uint8_t *out);
    void   (*state_restore)(BrdDiag *d, const uint8_t *blob, uint16_t len,
                            int row, uint32_t off);
} BrdDiagImpl;

struct BrdDiag {
    BrdDoc *doc;
    uint8_t lang;
    uint32_t mode;
    const BrdDiagImpl *impl;
    void *state;

    BrdDiagSpan *spans;
    uint32_t count, cap;
    uint32_t limit;         /* 0 = no cap */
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

    int conv_row;
    uint8_t conv_blob[BRD_DIAG_CKPT_BLOB_MAX];
    uint16_t conv_len;
    BrdDiagSpan *tail;
    uint32_t tail_count, tail_cap;

    BrdDiagSpan *eof;
    uint32_t eof_count, eof_cap;

    DiagCkpt *ckpts;
    uint32_t ckpt_cap;
    uint8_t *arena;
    uint32_t arena_used, arena_cap;
    bool ckpt_full;
};

void brd_diag_add(BrdDiag *d, uint32_t row, uint32_t start, uint32_t end,
                  uint16_t code);
void brd_diag_add_ex(BrdDiag *d, uint32_t row, uint32_t start, uint32_t end,
                     uint16_t code, uint8_t flags);

const BrdDiagImpl *brd_diag_json_impl(void);
const BrdDiagImpl *brd_diag_html_impl(void);
const BrdDiagImpl *brd_diag_xml_impl(void);

/* Test seam: tag_kind() relies on the alphabetical order of k_tags. */
bool brd_diag_markup_tags_sorted(void);
