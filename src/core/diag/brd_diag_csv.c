#include "brd_diag_internal.h"
#include <string.h>

/*
 * brd_diag_csv.c — CSV/SCSV/TSV column consistency. Every complete record
 * is checked against the first non-empty record; empty rows are skipped,
 * quoted fields may span rows, "" is an escaped quote. The delimiter
 * comes from the mode (comma / semicolon / tab).
 */

#define CSV_CKPT_HDR 28

typedef enum {
    CV_FIELD = 0,     /* unquoted field content */
    CV_QUOTED,        /* inside "..." */
    CV_QUOTED_DQ,     /* saw " inside a quoted field: escape or close */
    CV_AFTER_QUOTE,   /* past the closing quote, until the delimiter */
} CsvPhase;

typedef struct {
    uint8_t  phase;
    uint8_t  delim;
    uint8_t  have_base;
    uint8_t  field_started;
    uint32_t fields;                /* fields so far in the current record */
    uint32_t base_cols;
    uint32_t rec_row, rec_off;      /* current record start */
    uint32_t quote_row, quote_off;  /* opening quote of the quoted field */
} CsvState;

static CsvState *csv_state(BrdDiag *d)
{
    return (CsvState *)d->state;
}

static void csv_init(BrdDiag *d)
{
    CsvState *s = csv_state(d);
    memset(s, 0, sizeof(*s));
    s->delim = d->mode == BRD_DIAG_CSV_SEMICOLON ? ';'
             : d->mode == BRD_DIAG_CSV_TAB ? '\t' : ',';
}

static void record_end(BrdDiag *d, CsvState *s, bool emit)
{
    if (s->fields == 0) return;   /* empty row: not a record */
    if (!s->have_base) {
        s->base_cols = s->fields;
        s->have_base = 1;
    } else if (s->fields != s->base_cols) {
        if (emit)
            brd_diag_add_warn(d, s->rec_row, s->rec_off, s->rec_off + 1,
                              BRD_DIAG_CSV_COLUMN_MISMATCH);
    }
    s->fields = 0;
    s->field_started = 0;
}

static void csv_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                     uint32_t len, bool emit)
{
    (void)emit;
    CsvState *s = csv_state(d);
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = p[i];
        switch (s->phase) {
        case CV_QUOTED:
            if (c == '"') s->phase = CV_QUOTED_DQ;
            break;
        case CV_QUOTED_DQ:
            if (c == '"') {
                s->phase = CV_QUOTED;
                break;
            }
            s->phase = CV_AFTER_QUOTE;
            /* fall through - the byte starts the after-quote run */
        default:
            if (c == s->delim) {
                s->fields++;
                s->phase = CV_FIELD;
                s->field_started = 0;
            } else if (s->phase == CV_FIELD && c == '"' && !s->field_started) {
                s->phase = CV_QUOTED;
                s->quote_row = (uint32_t)row;
                s->quote_off = off + i;
            } else {
                s->field_started = 1;
            }
            break;
        }
    }
}

static void csv_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    CsvState *s = csv_state(d);
    if (s->phase == CV_QUOTED)
        return;   /* the record continues on the next row */
    if (s->phase == CV_QUOTED_DQ)
        s->phase = CV_AFTER_QUOTE;   /* the quote closed the field */
    record_end(d, s, emit);
    s->rec_row = (uint32_t)row + 1;
    s->rec_off = 0;
    s->phase = CV_FIELD;
    (void)len;
}

static void csv_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    (void)row;
    (void)col;
    CsvState *s = csv_state(d);
    if (s->phase == CV_QUOTED || s->phase == CV_QUOTED_DQ) {
        if (emit) {
            uint32_t end = s->quote_off + 1;
            brd_diag_add_ex(d, s->quote_row, s->quote_off, end,
                            BRD_DIAG_CSV_UNCLOSED_QUOTE, BRD_DIAG_SPAN_EOF);
        }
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

static uint16_t csv_state_save(const BrdDiag *d, uint8_t *out)
{
    const CsvState *s = (const CsvState *)d->state;
    out[0] = s->phase;
    out[1] = s->delim;
    out[2] = s->have_base ? 1 : 0;
    out[3] = s->field_started ? 1 : 0;
    wr32(out + 4, s->fields);
    wr32(out + 8, s->base_cols);
    wr32(out + 12, s->rec_row);
    wr32(out + 16, s->rec_off);
    wr32(out + 20, s->quote_row);
    wr32(out + 24, s->quote_off);
    return CSV_CKPT_HDR;
}

static void csv_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                              int row, uint32_t off)
{
    (void)row;
    (void)off;
    CsvState *s = csv_state(d);
    csv_init(d);
    if (!blob || len < CSV_CKPT_HDR) return;
    s->phase = blob[0] <= CV_AFTER_QUOTE ? blob[0] : CV_FIELD;
    s->delim = blob[1];
    s->have_base = blob[2] ? 1 : 0;
    s->field_started = blob[3] ? 1 : 0;
    s->fields = rd32(blob + 4);
    s->base_cols = rd32(blob + 8);
    s->rec_row = rd32(blob + 12);
    s->rec_off = rd32(blob + 16);
    s->quote_row = rd32(blob + 20);
    s->quote_off = rd32(blob + 24);
}

static const BrdDiagImpl k_csv_impl = {
    .state_size = sizeof(CsvState),
    .init = csv_init,
    .scan = csv_scan,
    .row_end = csv_row_end,
    .eof = csv_eof,
    .state_save = csv_state_save,
    .state_restore = csv_state_restore,
};

const BrdDiagImpl *brd_diag_csv_impl(void)
{
    return &k_csv_impl;
}
