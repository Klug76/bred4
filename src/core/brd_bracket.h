#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_doc.h"
#include "core/lex/brd_lang.h"

/*
 * brd_bracket.h — matching bracket pair under a caret (T7/T7.1).
 *
 * Pairs come from the language registry (VS Code language-configuration).
 * An optional lex provider marks bytes inside strings/comments: such a
 * bracket never starts a pair and does not change nesting depth. With no
 * provider the search stays byte-wise. ASCII literals are safe inside
 * UTF-8: continuation bytes are >= 0x80.
 */

#define BRD_BRACKET_MAX_BYTES (256u * 1024u)
#define BRD_BRACKET_MAX_ROWS  4096

typedef enum {
    BRD_BRACKET_NONE = 0,
    BRD_BRACKET_MATCH,
    BRD_BRACKET_UNMATCHED,
} BrdBracketKind;

typedef enum {
    BRD_BRACKET_LEX_PLAIN = 0,
    BRD_BRACKET_LEX_STRING,
    BRD_BRACKET_LEX_COMMENT,
} BrdBracketLexKind;

typedef struct {
    /* true = kind is known; false = no lex data, treat the byte as code. */
    bool (*kind_at)(void *ctx, int32_t row, uint32_t col,
                    BrdBracketLexKind *kind);
    void *ctx;
} BrdBracketLex;

typedef struct {
    uint8_t  kind;      /* BrdBracketKind                         */
    int32_t  row0;      /* opening bracket                        */
    uint32_t col0;
    uint8_t  len0;
    int32_t  row1;      /* closing bracket                        */
    uint32_t col1;
    uint8_t  len1;
} BrdBracketMatch;

typedef struct {
    BrdLang  lang;       /* BRD_LANG_NONE: no pairs              */
    const BrdBracketLex *lex; /* optional string/comment filter  */
    uint32_t max_bytes;  /* 0 = BRD_BRACKET_MAX_BYTES            */
    int32_t  max_rows;   /* 0 = BRD_BRACKET_MAX_ROWS             */
} BrdBracketOpts;

/* Bracket at `col`, else at `col-1` (both bytes of the line). With no
 * bracket under the caret, the innermost enclosing ()[]{} pair is used.
 * Returns false and zeroes *out when there is no pair, when the scan
 * exceeds a limit, or when the enclosing opener has no closer. An
 * unmatched bracket is reported with only one side valid: row0 >= 0 for
 * an opener, row1 >= 0 for a closer; the other row is -1. */
bool brd_bracket_match(BrdDoc *doc, int32_t row, uint32_t col,
                       const BrdBracketOpts *opts, BrdBracketMatch *out);
