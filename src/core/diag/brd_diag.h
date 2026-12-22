#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "core/brd_doc.h"
#include "core/lex/brd_lang.h"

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
    BRD_DIAG_CSS,
    BRD_DIAG_CSV,
    BRD_DIAG_SYSTEMVERILOG,
    BRD_DIAG_TCL,
    BRD_DIAG_BAT,
    BRD_DIAG_REG,
    BRD_DIAG_INI,
    BRD_DIAG_NGINX,
    BRD_DIAG_APACHE,
    BRD_DIAG_SSH,
    BRD_DIAG_CMAKE,
    BRD_DIAG_DOCKER,
    BRD_DIAG_MAKE,
    BRD_DIAG_YAML,
    BRD_DIAG_MD,
    BRD_DIAG_LATEX,
    BRD_DIAG_LANG_COUNT
} BrdDiagLang;

typedef enum {
    BRD_DIAG_JSON_STRICT = 0,
    BRD_DIAG_JSONC,
    BRD_DIAG_JSONL,
} BrdDiagJsonMode;

typedef enum {
    BRD_DIAG_CSV_COMMA = 0,
    BRD_DIAG_CSV_SEMICOLON,
    BRD_DIAG_CSV_TAB,
} BrdDiagCsvMode;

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
    BRD_DIAG_JSON_SCHEMA_TYPE,
    BRD_DIAG_JSON_SCHEMA_REQUIRED,
    BRD_DIAG_JSON_SCHEMA_ENUM,
    BRD_DIAG_JSON_SCHEMA_UNKNOWN_PROP,
    BRD_DIAG_JSON_SCHEMA_RANGE,
    BRD_DIAG_JSON_SCHEMA_COMBINED,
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
    BRD_DIAG_MARKUP_UNEXPECTED_TAG,
    BRD_DIAG_XML_INVALID_ENTITY,
    BRD_DIAG_XML_INVALID_COMMENT,
    BRD_DIAG_XML_UNQUOTED_ATTR,
    BRD_DIAG_XML_INVALID_NAME,
    BRD_DIAG_XML_MULTIPLE_ROOTS,
    BRD_DIAG_XML_TEXT_OUTSIDE_ROOT,
    BRD_DIAG_CSS_STRAY_CLOSE,
    BRD_DIAG_CSS_UNCLOSED,
    BRD_DIAG_CSS_UNTERMINATED_COMMENT,
    BRD_DIAG_CSS_INVALID_STRING,
    BRD_DIAG_CSV_COLUMN_MISMATCH,
    BRD_DIAG_CSV_UNCLOSED_QUOTE,
    BRD_DIAG_SV_UNTERMINATED_COMMENT,
    BRD_DIAG_SV_UNTERMINATED_STRING,
    BRD_DIAG_SV_STRAY_CLOSE,
    BRD_DIAG_SV_UNCLOSED_BRACKET,
    BRD_DIAG_SV_UNEXPECTED_BLOCK_END,
    BRD_DIAG_SV_MISMATCHED_BLOCK_END,
    BRD_DIAG_SV_UNCLOSED_BLOCK,
    BRD_DIAG_SV_NESTING_TOO_DEEP,
    BRD_DIAG_SV_MISSING_BACKTICK,
    BRD_DIAG_SV_TRAILING_COMMA,
    BRD_DIAG_SV_MISSING_COMMA,
    BRD_DIAG_SV_MISSING_SEMICOLON,
    BRD_DIAG_SV_MISSING_SEPARATOR,
    BRD_DIAG_SV_POSSIBLE_COMMENT,
    BRD_DIAG_TCL_UNCLOSED_BRACE,
    BRD_DIAG_TCL_UNCLOSED_BRACKET,
    BRD_DIAG_TCL_UNTERMINATED_STRING,
    BRD_DIAG_BAT_UNCLOSED_BLOCK,
    BRD_DIAG_BAT_STRAY_CLOSE,
    BRD_DIAG_BAT_ELSE_WITHOUT_IF,
    BRD_DIAG_BAT_FOR_WITHOUT_DO,
    BRD_DIAG_BAT_FOR_SINGLE_PERCENT,
    BRD_DIAG_BAT_IF_WITHOUT_COMMAND,
    BRD_DIAG_BAT_GOTO_MISSING_LABEL,
    BRD_DIAG_BAT_CALL_MISSING_LABEL,
    BRD_DIAG_REG_MISSING_HEADER,
    BRD_DIAG_REG_UNCLOSED_SECTION,
    BRD_DIAG_REG_INVALID_LINE,
    BRD_DIAG_REG_INVALID_TYPE,
    BRD_DIAG_REG_INVALID_DWORD,
    BRD_DIAG_REG_INVALID_HEX,
    BRD_DIAG_REG_UNCLOSED_STRING,
    BRD_DIAG_REG_CONTINUATION_EOF,
    BRD_DIAG_INI_UNCLOSED_SECTION,
    BRD_DIAG_INI_INVALID_LINE,
    BRD_DIAG_INI_UNTERMINATED_STRING,
    BRD_DIAG_INI_CONTINUATION_EOF,
    BRD_DIAG_NGINX_UNCLOSED_BLOCK,
    BRD_DIAG_NGINX_STRAY_CLOSE,
    BRD_DIAG_NGINX_UNTERMINATED_STRING,
    BRD_DIAG_NGINX_MISSING_SEMICOLON,
    BRD_DIAG_APACHE_UNCLOSED_TAG,
    BRD_DIAG_APACHE_MISMATCHED_TAG,
    BRD_DIAG_APACHE_STRAY_CLOSE,
    BRD_DIAG_SSH_EMPTY_BLOCK,
    BRD_DIAG_SSH_UNTERMINATED_STRING,
    BRD_DIAG_CMAKE_UNCLOSED_PAREN,
    BRD_DIAG_CMAKE_STRAY_CLOSE,
    BRD_DIAG_CMAKE_UNTERMINATED_STRING,
    BRD_DIAG_CMAKE_UNCLOSED_BRACKET,
    BRD_DIAG_CMAKE_UNCLOSED_BLOCK,
    BRD_DIAG_CMAKE_UNEXPECTED_BLOCK_END,
    BRD_DIAG_CMAKE_MISMATCHED_BLOCK_END,
    BRD_DIAG_DOCKER_UNKNOWN_INSTRUCTION,
    BRD_DIAG_DOCKER_MISSING_ARGUMENT,
    BRD_DIAG_DOCKER_FROM_NOT_FIRST,
    BRD_DIAG_DOCKER_NO_FROM,
    BRD_DIAG_DOCKER_INVALID_JSON,
    BRD_DIAG_DOCKER_CONTINUATION_EOF,
    BRD_DIAG_DOCKER_UNCLOSED_HEREDOC,
    BRD_DIAG_MAKE_UNCLOSED_CONDITIONAL,
    BRD_DIAG_MAKE_UNEXPECTED_ENDIF,
    BRD_DIAG_MAKE_ELSE_WITHOUT_IF,
    BRD_DIAG_MAKE_UNCLOSED_DEFINE,
    BRD_DIAG_MAKE_UNEXPECTED_ENDEF,
    BRD_DIAG_MAKE_UNCLOSED_VARIABLE,
    BRD_DIAG_YAML_TAB_INDENT,
    BRD_DIAG_YAML_UNCLOSED_FLOW,
    BRD_DIAG_YAML_MISMATCHED_FLOW,
    BRD_DIAG_YAML_UNTERMINATED_STRING,
    BRD_DIAG_MD_UNCLOSED_FENCE,
    BRD_DIAG_LATEX_UNCLOSED_ENV,
    BRD_DIAG_LATEX_UNEXPECTED_ENV_END,
    BRD_DIAG_LATEX_MISMATCHED_ENV,
    BRD_DIAG_LATEX_UNCLOSED_BRACE,
    BRD_DIAG_LATEX_STRAY_BRACE,
    BRD_DIAG_LATEX_UNCLOSED_MATH,
} BrdDiagCode;

typedef struct {
    uint32_t row;
    uint32_t start;      /* byte offset within the row */
    uint32_t end;        /* exclusive; end == start means a point error */
    uint16_t code;       /* BrdDiagCode */
    uint8_t  severity;   /* BrdDiagSeverity */
    uint8_t  flags;      /* internal, BRD_DIAG_SPAN_*; 0 for normal spans */
} BrdDiagSpan;

#define BRD_DIAG_MAX_SPANS_DEFAULT 100u

/* Attach replaces any previous diagnostics pass on success. Returns false
 * on OOM or when no implementation exists for `lang`; the previous pass is
 * then kept. `max_spans == 0` means no cap. */
bool     brd_diag_attach(BrdDoc *doc, BrdDiagLang lang, uint32_t mode);
bool     brd_diag_attach_limit(BrdDoc *doc, BrdDiagLang lang, uint32_t mode,
                               uint32_t max_spans);
/* JSON attach with a registered schema (brd_schema_register); an unknown
 * key is rejected and the previous pass is kept. Non-JSON languages ignore
 * the key. */
bool     brd_diag_attach_json_schema(BrdDoc *doc, uint32_t json_mode,
                                     const char *schema_key,
                                     uint32_t max_spans);
void     brd_diag_detach(BrdDoc *doc);
void     brd_diag_free(BrdDiag *diag);

/* True when a validator implementation is registered for the language. */
bool     brd_diag_supports(BrdDiagLang lang);

/* BrdLang -> validator; BRD_DIAG_NONE when the language has none. */
BrdDiagLang brd_diag_lang_for(BrdLang lang);

/* Advances the pass by at most `byte_budget` input bytes (at least one
 * byte). Returns true when the document has been fully processed. */
bool     brd_diag_scan_step(BrdDoc *doc, uint32_t byte_budget);
bool     brd_diag_pending(const BrdDoc *doc);

uint32_t brd_diag_count(const BrdDoc *doc);
void     brd_diag_counts(const BrdDoc *doc, uint32_t *errors,
                         uint32_t *warnings);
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

/* Called by brd_doc_touch_content*() after every content change.
 * [col_min, col_max) is the removed byte range within `min_row` before
 * the edit (-1 = unknown or multi-row); published spans of that row that
 * end at or before col_min stay valid. */
void     brd_diag_note_content_change_range(BrdDoc *doc, int min_row,
                                            int max_row, int32_t col_min,
                                            int32_t col_max);
