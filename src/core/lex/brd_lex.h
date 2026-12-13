#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_lang.h"
#include "core/brd_doc.h"

/*
 * brd_lex.h — syntax highlighting, tier B.
 *
 * Tier B is the approximate highlighter: a line-oriented lexer over
 * per-language tables (comments, strings, numbers, literal keywords and a
 * few language-specific tokens). There is no regex engine, no lookaround,
 * no backreferences, no while-contexts and no captures. It never writes
 * BrdLine.pad: authoritative states belong to tier A (brd_lex_a), which
 * is layered over it and may run its own scan.
 *
 * Cross-line state (block comments, Markdown fences/tables, XML CDATA,
 * C# verbatim and PowerShell here-strings) is kept in a separate
 * two-byte-per-row array. A request that is farther than
 * BRD_LEX_STATE_SCAN_MAX rows from the last known state starts with a
 * neutral state: the line may be coloured as ordinary text while the
 * scanner has not reached it. This is the accepted approximate fallback.
 *
 * Spans are ephemeral and valid until the next brd_lex_* call on the doc.
 */

#define BRD_LEX_LINE_MAX          32768u
#define BRD_LEX_DOC_MAX    (16u * 1024u * 1024u)
#define BRD_LEX_DOC_SLACK  (1024u * 1024u)
#define BRD_LEX_STATE_SCAN_MAX     2048u
#define BRD_LEX_KIND_MAX             15u
#define BRD_LEX_SYNTAX_COUNT        15u
#define BRD_LEX_STYLE_MAX           32u
/* Forward-search bytes one Markdown inline scan may spend (link text and
 * target closes, emphasis closes). Realistic lines stay far below it; a
 * pathological bracket run degrades to plain text instead of rescanning
 * its suffix per bracket. */
#define BRD_LEX_MD_SCAN_BUDGET (64u * 1024u)

typedef enum {
    BRD_LEX_MODE_PLAIN = 0,
    BRD_LEX_MODE_JSON,
    BRD_LEX_MODE_CSS,
    BRD_LEX_MODE_MD,
    BRD_LEX_MODE_CS,
    BRD_LEX_MODE_PS,
    BRD_LEX_MODE_HTML,
    BRD_LEX_MODE_XML,
    BRD_LEX_MODE_INI,
    BRD_LEX_MODE_BAT,
    BRD_LEX_MODE_CSV,
    BRD_LEX_MODE_PHP,
    BRD_LEX_MODE_CSV_SEMI,
    BRD_LEX_MODE_CSV_TAB,
    BRD_LEX_MODE_REG,
    BRD_LEX_MODE_CMAKE,
    BRD_LEX_MODE_WINSCP,
    BRD_LEX_MODE_SH,
    BRD_LEX_MODE_SWIFT,
    BRD_LEX_MODE_CONF,
    BRD_LEX_MODE_DECK,
} BrdLexMode;

typedef enum {
    BRD_LEX_K_PLAIN = 0,
    BRD_LEX_K_COMMENT = 1,
    BRD_LEX_K_STRING = 2,
    BRD_LEX_K_KEYWORD = 3,
    BRD_LEX_K_NUMBER = 4,
    BRD_LEX_K_CONST = 5,
    BRD_LEX_K_TYPE = 6,
    BRD_LEX_K_FUNCTION = 7,
    BRD_LEX_K_VARIABLE = 8,
    BRD_LEX_K_PUNCT = 9,
    BRD_LEX_K_OPERATOR = 10,
    BRD_LEX_K_PREPROC = 11,
    BRD_LEX_K_TAG = 12,
    BRD_LEX_K_ATTR = 13,
    BRD_LEX_K_MARKUP = 14,
    BRD_LEX_K_INVALID = 15,
} BrdLexKind;

_Static_assert(BRD_LEX_KIND_MAX == BRD_LEX_K_INVALID
               && BRD_LEX_SYNTAX_COUNT == BRD_LEX_KIND_MAX,
               "syntax palette must cover every span kind");

typedef enum {
    BRD_LEX_TIER_NONE = 0,
    BRD_LEX_TIER_B,
    BRD_LEX_TIER_A,
} BrdLexTier;

typedef enum {
    BRD_LEX_ATTACH_OK = 0,
    BRD_LEX_ATTACH_NO_TABLE,    /* no B table for the language        */
    BRD_LEX_ATTACH_TOO_LARGE,   /* document is above BRD_LEX_DOC_MAX  */
    BRD_LEX_ATTACH_OOM,
} BrdLexAttachResult;

typedef struct {
    const char *s;
    uint8_t     len;
} BrdLexPrefix;

typedef struct {
    const char *s;
    uint8_t     len;
    uint8_t     kind;
} BrdLexKw;

typedef struct {
    const char         *name;
    uint8_t             mode;
    uint8_t             flags;
    const BrdLexPrefix *line_comments;
    uint8_t             line_comment_count;
    const BrdLexPrefix *block_open;
    const BrdLexPrefix *block_close;
    const char         *quotes;
    uint8_t             quote_count;
    const BrdLexKw     *keywords;
    uint16_t            keyword_mask;
} BrdLexTable;

enum { BRD_LEX_F_ICASE = 1u, BRD_LEX_F_PREPROC = 2u,
       BRD_LEX_F_TRIPLE = 4u, BRD_LEX_F_ANGLE = 8u,
       BRD_LEX_F_CMD = 16u };

typedef struct {
    uint32_t start;
    uint32_t end;
    uint8_t  kind;
} BrdLexSpan;

/* Increments doc->lex_gen on every language/attachment change and on a
 * published tier-A scan step. */
bool     brd_lex_attach(BrdDoc *doc, BrdLang lang);
/* Same, but reports why attachment did not enable highlighting. A
 * document above BRD_LEX_DOC_MAX disables both tiers and clears pad. */
BrdLexAttachResult brd_lex_attach_ex(BrdDoc *doc, BrdLang lang);
BrdLexAttachResult brd_lex_off_reason(const BrdDoc *doc);
bool     brd_lex_doc_cap_check(BrdDoc *doc);
void     brd_lex_debug_set_doc_max(uint32_t bytes);
/* Caps-pool limit of the attached tier-A VM; no-op without a debug build. */
void     brd_lex_debug_set_cap_limit(BrdDoc *doc, uint32_t limit);
/* Test seam: fail the next line-buffer growth once (debug builds; no-op
 * otherwise). Disarm before any assertion so a failure cannot leak into
 * the next test. */
void     brd_lex_debug_fail_a_buf(bool on);
void     brd_lex_detach(BrdDoc *doc);
void     brd_lex_free(BrdLex *lex);
uint32_t brd_lex_gen(const BrdDoc *doc);
BrdLang  brd_lex_lang(const BrdDoc *doc);
/* Stable identity of the current attachment for render caches: 0 when
 * highlighting is off, otherwise language id + 1. */
uint32_t brd_lex_state_id(const BrdDoc *doc);
/* Bytes replayed by the last tier-B slice seed; bounded by the internal
 * checkpoint step. 0 when the slice was served from the span cache. */
uint32_t brd_lex_debug_slice_replay(const BrdDoc *doc);
/* Cumulative forward-search bytes spent by Markdown inline scans. Bounded
 * by BRD_LEX_MD_SCAN_BUDGET per scanned line. */
uint64_t brd_lex_debug_md_scan_bytes(void);

/* Lex [start,end) of line `row`; whole line is [0,line_len). Returns the
 * span count and points *out at the internal cache. A slice seeds its
 * state from a replay of the line prefix and does not update cross-line
 * state. The function borrows the line bytes internally, after any state
 * fill, so callers must not pass pointers obtained before this call. */
int      brd_lex_line(BrdDoc *doc, int row, uint32_t start, uint32_t end,
                      const BrdLexSpan **out, BrdLexTier *tier);
/* Same, but never runs the VM: painting is served tier-A spans only after
 * the background scan publishes the row (the row-keyed span store), or the
 * pre-edit spans of a row below an in-line edit; otherwise the caller falls
 * back to tier B (approximate). The call never moves the watermark and never
 * mutates cross-line state. */
int      brd_lex_line_view(BrdDoc *doc, int row, uint32_t start, uint32_t end,
                           const BrdLexSpan **out, BrdLexTier *tier);
/* True when the row's tier-A spans are confirmed by the background scan:
 * the paint caches use it to tell a row that still needs scanning. */
bool     brd_lex_row_spans_ready(const BrdDoc *doc, int row);
/* Paint generation of the row's tier-A spans (0 = tier B). Row caches key on
 * it so a republished row is rebuilt and an unchanged one is not; a row below
 * an in-line edit keeps its pre-edit generation until the scan confirms it. */
uint32_t brd_lex_row_span_gen(const BrdDoc *doc, int row);
/* Rows [first, last] are visible: the background scan must not evict their
 * stored spans. first > last clears the pin. The legacy call acts as owner
 * 0; with split, each pane pins its viewport under its own owner key, and
 * a pinned row is dropped only when the scan publishes a row pinned by
 * another owner. With more live owners than slots, the least recently
 * pinned owner loses its pin. */
void     brd_lex_pin_rows(BrdDoc *doc, int first, int last);
void     brd_lex_pin_rows_for(BrdDoc *doc, uintptr_t owner, int first,
                              int last);
void     brd_lex_pin_clear(BrdDoc *doc, uintptr_t owner);
/* Republish rows [first, last] that the scan already crossed but the row
 * store evicted (direct-mapped slots), up to max_rows. Runs the VM per row;
 * the platform calls it from the background tick, never from paint. */
int      brd_lex_republish_rows(BrdDoc *doc, int first, int last,
                                int max_rows);

/* ── tier-A watermark (A3) ────────────────────────────────────────────── */
/* brd_doc_touch_content() routes every content change here: it lowers
 * lex_valid_to to the first changed row and keeps the context stack at
 * that row. range is for multi-row edits (indent/replace-series). */
void     brd_lex_note_content_change(BrdDoc *doc, int min_row);
void     brd_lex_note_content_change_range(BrdDoc *doc, int min_row,
                                           int max_row);

/* Advance the authoritative scan by at most byte_budget bytes (at least
 * one row per call). Returns true when lex_valid_to reached line_count. */
bool     brd_lex_scan_step(BrdDoc *doc, uint32_t byte_budget);

/* Advance the scan towards `target_row` (inclusive; -1 = whole document).
 * Returns true when the target or the document end was reached. The budget
 * and determinism are the same as brd_lex_scan_step. */
bool     brd_lex_scan_to(BrdDoc *doc, int target_row, uint32_t byte_budget);
int      brd_lex_scan_next_row(const BrdDoc *doc);
bool     brd_lex_scan_active(const BrdDoc *doc);
/* True while any rows are still outside the authoritative scan. */
bool     brd_lex_scan_pending(const BrdDoc *doc);
/* True when the scanner hit an internal limit (caps/stack id space) and
 * this document stays on tier B until the next attach, or when a line
 * buffer allocation failed; the latter is retried by the next content
 * change. */
bool     brd_lex_scan_failed(const BrdDoc *doc);

/* Rows [0, valid_to) carry tier-A spans. */
uint32_t brd_lex_valid_to(const BrdDoc *doc);

/* Kind of the authoritative tier-A span at byte (row,col). False when the
 * row is outside the watermark or tier A is unavailable; evaluates the
 * requested row's spans but never starts the on-demand/background scan. */
bool     brd_lex_span_kind_at(BrdDoc *doc, int row, uint32_t col,
                              uint8_t *kind);
/* Same, falling back to tier-B spans (approximate; a far jump may seed the
 * B state from neutral). Never starts a tier-A scan. */
bool     brd_lex_span_kind_best(BrdDoc *doc, int row, uint32_t col,
                                uint8_t *kind);
