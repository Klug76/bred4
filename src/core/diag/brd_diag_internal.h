#pragma once
#include "brd_diag.h"
#include "brd_schema.h"
#include "brd_json_dom.h"

#define BRD_DIAG_CKPT_ROWS 64
#define BRD_DIAG_CKPT_BLOB_MAX 1024u
#define BRD_DIAG_ARENA_MAX (4u * 1024u * 1024u)
/* Intra-row checkpoint interval: rows longer than this get a parser-state
 * snapshot every BRD_DIAG_CKPT_BYTES bytes, so an edit inside a mega-row
 * resumes from the nearest snapshot instead of the row start. Stores only
 * hit the interval exactly, so byte budgets must be a divisor of it
 * (production chunks are; the tests use 1 / 4 KiB). */
#define BRD_DIAG_CKPT_BYTES (64u * 1024u)

/* The span was produced by impl->eof and depends on the final document
 * state: an edit anywhere may invalidate it, so it is re-emitted instead
 * of being kept as a valid prefix span. */
#define BRD_DIAG_SPAN_EOF 0x01u

/* Checkpoint blobs are little-endian and private to the pass, so the
 * backends share one pair of 32-bit codecs instead of hand-rolling
 * byte shifts. */
static inline void brd_diag_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static inline uint32_t brd_diag_get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

typedef struct {
    uint32_t off;
    uint16_t len;
    uint8_t valid;
    uint8_t pad;
} DiagCkpt;

/* Parser state inside one long row; entries live in the shared arena and
 * are kept for the row currently being scanned (intra_row). */
typedef struct {
    uint32_t byte_off;      /* byte offset within the row */
    uint32_t off;           /* arena offset */
    uint16_t len;
    uint8_t  valid;
    uint8_t  pad;
} DiagIntraCkpt;

/* One validator backend. Its parser state is opaque to the common pass:
 * the impl allocates it through BrdDiag.state and serializes it into the
 * checkpoints every BRD_DIAG_CKPT_ROWS rows. state_clean (NULL = always)
 * reports that state_save would capture the full state; mid-token states
 * (open string, number, literal, deferred error) are not serializable and
 * the driver skips a checkpoint there instead of storing a partial one. */
typedef struct {
    size_t   state_size;
    void   (*init)(BrdDiag *d);
    void   (*scan)(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                   uint32_t len, bool emit);
    void   (*row_end)(BrdDiag *d, int row, uint32_t len, bool emit);
    void   (*eof)(BrdDiag *d, int row, uint32_t col, bool emit);
    bool   (*state_clean)(const BrdDiag *d);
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
    const BrdSchema *schema;   /* JSON validator: NULL = off */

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
    int32_t resume_col;     /* intra-row restore offset for a within-row
                             * edit (the keep bound); 0 = row start,
                             * -1 = not a within-row edit */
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
    DiagIntraCkpt *intra;
    uint32_t intra_cap, intra_count;
    uint32_t intra_row;
    uint8_t *arena;
    uint32_t arena_used, arena_cap;
    bool ckpt_full;

    /* Test seam: the checkpoint block the last resume restored (-1 = none). */
    int debug_resume_block;
};

void brd_diag_add(BrdDiag *d, uint32_t row, uint32_t start, uint32_t end,
                  uint16_t code);
void brd_diag_add_ex(BrdDiag *d, uint32_t row, uint32_t start, uint32_t end,
                     uint16_t code, uint8_t flags);
void brd_diag_add_ex_sev(BrdDiag *d, uint32_t row, uint32_t start,
                         uint32_t end, uint16_t code, uint8_t flags,
                         uint8_t severity);
void brd_diag_add_warn(BrdDiag *d, uint32_t row, uint32_t start, uint32_t end,
                       uint16_t code);
void brd_diag_add_ex_warn(BrdDiag *d, uint32_t row, uint32_t start,
                          uint32_t end, uint16_t code, uint8_t flags);

const BrdDiagImpl *brd_diag_json_impl(void);
const BrdDiagImpl *brd_diag_html_impl(void);
const BrdDiagImpl *brd_diag_xml_impl(void);
const BrdDiagImpl *brd_diag_css_impl(void);
const BrdDiagImpl *brd_diag_csv_impl(void);
const BrdDiagImpl *brd_diag_systemverilog_impl(void);
const BrdDiagImpl *brd_diag_tcl_impl(void);
const BrdDiagImpl *brd_diag_bat_impl(void);
const BrdDiagImpl *brd_diag_reg_impl(void);
const BrdDiagImpl *brd_diag_ini_impl(void);
const BrdDiagImpl *brd_diag_nginx_impl(void);
const BrdDiagImpl *brd_diag_apache_impl(void);
const BrdDiagImpl *brd_diag_ssh_impl(void);
const BrdDiagImpl *brd_diag_cmake_impl(void);
const BrdDiagImpl *brd_diag_docker_impl(void);
const BrdDiagImpl *brd_diag_make_impl(void);
const BrdDiagImpl *brd_diag_yaml_impl(void);
const BrdDiagImpl *brd_diag_md_impl(void);
const BrdDiagImpl *brd_diag_latex_impl(void);

/* Test seam: tag_kind() relies on the alphabetical order of k_tags. */
bool brd_diag_markup_tags_sorted(void);
/* Test seam: content_def() relies on the alphabetical order of k_content. */
bool brd_diag_markup_content_sorted(void);
