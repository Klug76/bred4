#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "core/brd_doc.h"

/*
 * brd_diag.h — structural diagnostics over a document.
 *
 * A diagnostics pass is independent of the highlight scan: it walks rows
 * sequentially, keeps a parser state, and publishes a sparse, sorted list
 * of byte ranges. The paint path reads the published list and never scans.
 */

typedef struct BrdDiag BrdDiag;

typedef enum {
    BRD_DIAG_NONE = 0,
    BRD_DIAG_JSON,
    BRD_DIAG_HTML,
    BRD_DIAG_XML,
    BRD_DIAG_LANG_COUNT
} BrdDiagLang;

typedef enum {
    BRD_DIAG_JSON_STRICT = 0,
    BRD_DIAG_JSONC,
    BRD_DIAG_JSONL,
} BrdDiagJsonMode;

typedef enum {
    BRD_DIAG_SEV_ERROR = 0,
    BRD_DIAG_SEV_WARN,
} BrdDiagSeverity;

typedef enum {
    BRD_DIAG_JSON_EXPECT_KEY = 1,
    BRD_DIAG_JSON_EXPECT_COLON,
    BRD_DIAG_JSON_EXPECT_VALUE,
    BRD_DIAG_JSON_EXPECT_COMMA,
    BRD_DIAG_JSON_TRAILING_COMMA,
    BRD_DIAG_JSON_MISMATCHED_BRACKET,
    BRD_DIAG_JSON_UNCLOSED,
    BRD_DIAG_JSON_UNEXPECTED_CONTENT,
    BRD_DIAG_JSON_INVALID_STRING,
    BRD_DIAG_JSON_INVALID_ESCAPE,
    BRD_DIAG_JSON_INVALID_NUMBER,
    BRD_DIAG_JSON_INVALID_COMMENT,
    BRD_DIAG_JSON_NESTING_TOO_DEEP,
    BRD_DIAG_MARKUP_UNCLOSED_TAG,
    BRD_DIAG_MARKUP_MISMATCHED_CLOSE,
    BRD_DIAG_MARKUP_STRAY_CLOSE,
    BRD_DIAG_MARKUP_UNTERMINATED_COMMENT,
    BRD_DIAG_MARKUP_UNTERMINATED_CDATA,
    BRD_DIAG_MARKUP_UNTERMINATED_TAG,
    BRD_DIAG_MARKUP_UNTERMINATED_DECL,
    BRD_DIAG_MARKUP_UNTERMINATED_PI,
    BRD_DIAG_MARKUP_INVALID_LT,
    BRD_DIAG_MARKUP_INVALID_ATTR,
    BRD_DIAG_MARKUP_NESTING_TOO_DEEP,
    BRD_DIAG_XML_INVALID_ENTITY,
    BRD_DIAG_XML_INVALID_COMMENT,
    BRD_DIAG_XML_UNQUOTED_ATTR,
    BRD_DIAG_XML_INVALID_NAME,
    BRD_DIAG_XML_MULTIPLE_ROOTS,
    BRD_DIAG_XML_TEXT_OUTSIDE_ROOT,
} BrdDiagCode;

typedef struct {
    uint32_t row;
    uint32_t start;      /* byte offset within the row */
    uint32_t end;        /* exclusive; end == start means a point error */
    uint16_t code;       /* BrdDiagCode */
    uint8_t  severity;   /* BrdDiagSeverity */
    uint8_t  flags;      /* internal, BRD_DIAG_SPAN_*; 0 for normal errors */
} BrdDiagSpan;

#define BRD_DIAG_MAX_SPANS_DEFAULT 100u

/* Attach replaces any previous diagnostics pass on success. Returns false
 * on OOM or when no implementation exists for `lang`; the previous pass is
 * then kept. `max_spans == 0` means no cap. */
bool     brd_diag_attach(BrdDoc *doc, BrdDiagLang lang, uint32_t mode);
bool     brd_diag_attach_limit(BrdDoc *doc, BrdDiagLang lang, uint32_t mode,
                               uint32_t max_spans);
void     brd_diag_detach(BrdDoc *doc);
void     brd_diag_free(BrdDiag *diag);

/* True when a validator implementation is registered for the language. */
bool     brd_diag_supports(BrdDiagLang lang);

/* Advances the pass by at most `byte_budget` input bytes (at least one
 * byte). Returns true when the document has been fully processed. */
bool     brd_diag_scan_step(BrdDoc *doc, uint32_t byte_budget);
bool     brd_diag_pending(const BrdDoc *doc);

uint32_t brd_diag_count(const BrdDoc *doc);
uint32_t brd_diag_gen(const BrdDoc *doc);
uint32_t brd_diag_valid_to(const BrdDoc *doc);
bool     brd_diag_truncated(const BrdDoc *doc);

/* Human-readable message for a published span code. */
const char *brd_diag_message(uint16_t code);

/* Paint-path lookup: all spans of `row`, contiguous in the store. */
int      brd_diag_line_view(const BrdDoc *doc, int row,
                            const BrdDiagSpan **out, uint32_t *count);

/* Next (dir > 0) or previous (dir < 0) span after (row, col), wrapping. */
bool     brd_diag_next(const BrdDoc *doc, int row, uint32_t col, int dir,
                       BrdDiagSpan *out);

/* Called by brd_doc_touch_content_range() after every content change. */
void     brd_diag_note_content_change_range(BrdDoc *doc, int min_row,
                                            int max_row);
