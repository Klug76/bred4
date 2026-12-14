#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "flo_pool.h"
#include "brd_file.h"
#include "brd_gap.h"
#include "brd_sesc.h"
#include "brd_history.h"
#include "brd_indent.h"
#include "brd_assert.h"

/*
 * brd_doc.h — editable document layer.
 *
 * Layers: BrdFile (raw bytes) → BrdDoc (editable lines) → views/renderer.
 *
 * Line storage: ONE contiguous BrdLine[] block in flo_pool (a single
 * handle below); access goes through brd_doc_line() only, so the storage
 * strategy stays an implementation detail (a chunked array can replace
 * the flat block later without touching callers).
 *
 * Line states:
 *   clean  — {text_off, text_len} reference into BrdFile.text_buf, which is
 *            the file already decoded into internal bytes; zero copies;
 *   active — first edit copied the raw span into a per-line gap buffer;
 *            the gap is the truth from then on.
 * Saving (brd_save) walks internal bytes and re-encodes them into the
 * target encoding; escapes restore the original undecodable bytes
 * exactly, so a save into the file's own encoding is byte-exact.
 *
 * All columns are BYTE OFFSETS into a line's internal representation.
 *
 * content_version is the single coarse invalidation key for everything
 * derived from content (render caches in sibling panes, wrap tables,
 * highlighting cascade); it is bumped only by brd_doc_touch_content(),
 * the single invalidation point every edit and undo/redo step goes
 * through.
 *
 * PORTING RULE: everything under src/core must compile without any
 * platform headers.
 */

#define BRD_CELLS_UNKNOWN  UINT32_MAX

/* Upper bound for the internal text of an editable document. Growth past
 * this point is refused before the pool is touched; saves and snapshots
 * of an already loaded document are not limited by it. */
#define BRD_MAX_DOC_BYTES  (256ull * 1024ull * 1024ull)

enum {
    BRD_LF_ACTIVE      = 1u << 0,   /* gap is authoritative          */
    BRD_LF_CELLS_STALE = 1u << 1,   /* cells scalar must be recomputed */
    BRD_LF_DERIV_STALE = 1u << 2,   /* deriv caches must be recomputed */
};

/* All future per-line derived caches (cluster map, highlighting spans,
 * lexer end-state) hang off this malloc'd struct, never off BrdLine
 * itself — the line struct must not grow. The doc layer owns its
 * lifetime; brd_deriv.h defines the fields and allocation API. */
typedef struct BrdDeriv BrdDeriv;
typedef struct BrdLex BrdLex;
struct BrdDiag;

typedef struct {
    uint32_t   text_off;     /* clean: byte offset in BrdFile.text_buf */
    uint32_t   text_len;     /* clean: byte length without EOL        */
    uint32_t   cells;        /* lazy: total cell count; BRD_CELLS_UNKNOWN */
    uint8_t    eol;          /* BrdEol */
    uint8_t    flags;        /* BRD_LF_* */
    uint16_t   pad;
    BrdGap    *gap;          /* non-NULL when active (ctrl malloc'd,
                              * text in flo_pool) */
    BrdDeriv  *deriv;        /* lazy derived caches; NULL until needed */
} BrdLine;

BRD_STATIC_ASSERT(sizeof(BrdLine) == 16 + 2 * sizeof(void *),
                  "BrdLine layout: 16 bytes + two pointers");

/* A match span as reported by brd_search and consumed by
 * brd_doc_replace_matches. Columns are byte offsets. A pattern may carry
 * '\n' (multi-line search): the match then starts on `row` with `len`
 * bytes (the rest of that line) and ends at `end_row`/`end_col`. For a
 * single-line match end_row == row and end_col == col + len. The replace
 * APIs accept single-line matches only. */
typedef struct {
    int32_t  row;
    uint32_t col;
    uint32_t len;
    int32_t  end_row;
    uint32_t end_col;   /* exclusive */
} BrdFindMatch;

/* One same-line replacement for brd_doc_replace_spans. Spans are applied
 * together as ONE history op; rows never move and the final line count is
 * unchanged. new_bytes may be NULL when new_len is 0. */
typedef struct {
    int32_t        row;
    uint32_t       col;
    uint32_t       old_len;
    const uint8_t *new_bytes;
    uint32_t       new_len;
} BrdReplaceSpan;

/* ── BrdEditInfo ───────────────────────────────────────────────────── */
/*
 * Returned by every editing function so the platform layer can adjust
 * cursors in OTHER panes sharing this document. Columns are byte
 * offsets. Functions fill it for THEIR OWN single-step effect (delta_rows
 * is 0 or ±1); the platform constructs is_range records by hand to
 * describe the NET effect of a multi-step operation as ONE combined
 * notification.
 */
typedef enum {
    BRD_EI_LEGACY = 0,   /* kind not set; derive from the bool flags */
    BRD_EI_SINGLE,       /* point edit: row/col + deltas          */
    BRD_EI_RANGE,        /* range replacement                      */
    BRD_EI_PREFIX,       /* line-prefix shift                      */
    BRD_EI_SERIES,       /* replace-all series                     */
    BRD_EI_BLOCK         /* multi-line block series                */
} BrdEditKind;

typedef struct BrdEditInfo {
    int  row, col;      /* is_range == false: edit position. true: (r0,c0). */
    int  delta_rows;    /* 0 = same line, +N inserted lines, -N removed. */
    int  delta_cols;    /* bytes added(+) / removed(-) on row; only
                          * meaningful when delta_rows == 0; unused when
                          * is_range == true. */
    int  split_col;     /* delta_rows != 0: the split/join column. */
    bool is_range;
    /* Same-row replacement byte counts: is_range, or a same-line
     * overwrite (both sides non-zero). The view keeps using the delta_cols
     * sign; these are for wrap/cells updates. */
    bool range_len_known;
    uint32_t range_old_len, range_new_len;
    bool is_line_prefix;        /* rows [row, row+delta_rows] shifted at
                                 * col 0 by a per-row byte delta */
    const int8_t *line_deltas;  /* is_line_prefix: signed delta per row;
                                 * NULL => uniform delta_cols. Valid only
                                 * during the synchronous notify call. */
    /* Replace-all series: same line count, arbitrary in-line span
     * replacements. series holds series_count quads of 5 u32 each:
     * {row, col_before, old_len, new_len, col_after}; rows never move.
     * col_before/new_len describe the forward direction, col_after the
     * undo direction. Valid only during the synchronous notify call. */
    bool is_series;
    bool series_undo;           /* spans describe the reverse direction */
    const uint8_t *series;
    int  series_count;
    /* Multi-line Replace All: rows of consecutive matched lines were
     * rebuilt as whole lines, so the line count may differ per run. The
     * runs are LE quads {row, old_count, new_count, first_col} (see
     * brd_series.h); rows between runs only shift. block_undo describes
     * the reverse direction (undo). Points inside a rebuilt run land on
     * (run start, first_col). */
    bool is_block;
    bool block_undo;
    const uint8_t *block_runs;
    int  block_run_count;
    /* Optional continuation. The platform chains the steps of one
     * transaction (delete selection + insert) so a sibling pane maps a
     * point through every step and clamps against the document only
     * once, when the whole chain has been applied. */
    const struct BrdEditInfo *next;
    BrdEditKind kind;           /* family tag; mirrors the bool flags */
} BrdEditInfo;

/* Constructors keep `kind` and the bool mirrors in sync. */
BrdEditInfo brd_ei_single(int row, int col, int delta_rows, int delta_cols,
                          int split_col);
BrdEditInfo brd_ei_single_len(int row, int col, int delta_rows,
                              int delta_cols, int split_col,
                              uint32_t old_len, uint32_t new_len);
BrdEditInfo brd_ei_range(int r0, int c0, int r1, int c1, bool is_insert);
BrdEditInfo brd_ei_range_len(int r0, int c0, int r1, int c1,
                             bool is_insert, uint32_t old_len,
                             uint32_t new_len);
BrdEditInfo brd_ei_prefix(int row, int span, int delta_cols,
                          const int8_t *line_deltas);
BrdEditInfo brd_ei_series(int row, int col, int count,
                          const uint8_t *series, bool undo);
BrdEditInfo brd_ei_block(int row, int col, int delta_rows, int count,
                         const uint8_t *runs, bool undo);

/* One document-change notification. `steps` is the ordered chain a reader
 * maps points through; `wrap` describes the same change for the wrap
 * layout — the steps themselves for a platform transaction, a NET record
 * for undo/redo groups (their intermediate rows may be gone from the
 * final document). Valid only during the synchronous notify call. */
typedef struct {
    const BrdEditInfo *steps;
    const BrdEditInfo *wrap;
} BrdEditNote;

/* ── BrdDoc ────────────────────────────────────────────────────────── */

typedef struct {
    uint32_t   doc_id;         /* unique per BrdDoc instance; view caches
                                key on it (malloc recycles pointers)  */
    BrdFile   *file;           /* borrowed (NULL for new documents)   */
    FloPool   *pool;           /* app-level pool                     */
    BrdGapSlab gap_slab;       /* immobile BrdGap control structs    */
    void     **lines_handle;   /* flo_pool → BrdLine[] (one block)   */
    int        line_count;
    uint32_t   content_version;  /* bumped by every content change;
                                  * cache invalidation key, not dirty */
    uint64_t   saved_state_id;   /* history state at the last save/load */
    bool       has_saved;        /* a save/load stamped saved_state_id */
    uint32_t   escape_count;     /* live byte escapes in the document */
    int        tab_size;         /* tab stop width in cells (>= 1)      */
    uint8_t    indent_mode;      /* BrdIndentMode                       */
    uint32_t   max_cells;         /* widest line in cells; grow-sync,
                                   * background shrink (render ms)   */
    int        max_cells_row;     /* argmax row; -1 = unknown        */
    bool       max_scan_active;   /* shrink pass running             */
    bool       max_scan_restart;  /* the running pass lost its base   */
    int        max_scan_row;      /* next row of the running pass    */
    uint32_t   max_scan_max;      /* pass maximum so far             */
    int        max_scan_arg;      /* row holding max_scan_max        */
    uint32_t   max_scan_version;  /* content_version at pass start   */
    /* Live BrdLine.deriv allocations settle for every painted row; the
     * eviction sweep frees far-from-viewport ones above the watermark or
     * the byte budget (brd_doc_deriv_evict). deriv_bytes is the exact
     * sizeof sum of the live ones. */
    int        deriv_count;
    int        deriv_evict_row;   /* next row of the eviction sweep    */
    uint64_t   deriv_bytes;
    BrdHistory hist;
    BrdEol     paste_eol;      /* EOL for new line breaks            */
    bool       is_mixed_eol;
    uint8_t   *scratch;        /* flatten target for active-line views */
    uint32_t   scratch_cap;
    uint32_t   scratch_row;    /* row flattened in scratch; UINT32_MAX = none */
    uint32_t   scratch_version;/* content_version the flatten was made at */
    uint32_t   scratch_gap_start; /* gap position the flatten was made at */
    uint32_t   scratch_gap_end;
    BrdLex    *lex;            /* tier-B highlighter; NULL = plain     */
    struct BrdDiag *diag;      /* structural diagnostics pass; NULL    */
    uint32_t   lex_gen;        /* invalidates row caches on language  */
    /* Tier-A (authoritative) lexer watermark. lex_valid_to is the number
     * of leading rows whose start state in BrdLine.pad may be trusted;
     * lex_scan_* describe the background pass. brd_doc_touch_content()
     * is the only writer of the invalidation part. */
    uint32_t   lex_valid_to;
    uint32_t   lex_scan_version; /* content_version the pass started at */
    int        lex_scan_row;     /* next row the pass resumes at        */
    bool       lex_scan_active;  /* a background pass is in progress    */
    /* Cached total size (line bytes + EOLs) keyed on content_version.
     * brd_doc_text_bytes() recomputes it lazily (from_file seeds it from the
     * line index with EOL units); the lex cap guard uses the cached value
     * to avoid an O(lines) pass on every edit. */
    uint64_t   text_bytes;
    uint32_t   text_bytes_version;
    uint8_t    lex_off;          /* BrdLexAttachResult when A/B is off  */
    uint64_t   max_bytes;        /* growth cap; BRD_MAX_DOC_BYTES;
                                  * exact on bulk paths, a pool-pressure
                                  * soft cap for single edits        */
    uint64_t   pool_floor;       /* free pool kept for undo/layout     */
} BrdDoc;

/* The ONLY way to reach a line struct. Re-read after any pool operation
 * (the array block may have moved). */
static inline BrdLine *brd_doc_line(BrdDoc *doc, int row)
{
    return &((BrdLine *)*doc->lines_handle)[row];
}

/* ── Lifecycle ─────────────────────────────────────────────────────── */

BrdDoc *brd_doc_new(FloPool *pool);

/* Adopts `file` into a document; the file stays with the caller on NULL.
 * A line array whose immediate allocation does not fit the pool's free
 * space is refused instead of letting the pool abort, so the caller can
 * report the refusal; the growth headroom is best-effort. The file must
 * carry a contiguous, in-bounds index ending with an unterminated line. */
typedef enum {
    BRD_DOC_LOAD_OK = 0,
    BRD_DOC_LOAD_INVALID,   /* arguments or index invariants            */
    BRD_DOC_LOAD_POOL,      /* line array over the current pool budget  */
    BRD_DOC_LOAD_OOM,       /* allocation failed                        */
} BrdDocLoadStatus;

BrdDoc *brd_doc_from_file(BrdFile *file, FloPool *pool);
BrdDoc *brd_doc_from_file_ex(BrdFile *file, FloPool *pool,
                             BrdDocLoadStatus *out_status);

/* Bytes brd_doc_from_file requests from the pool for `line_count` lines:
 * the BrdLine array plus its growth headroom. */
size_t brd_doc_line_array_bytes(int line_count);

void    brd_doc_close(BrdDoc *doc);

/* The single content-invalidation point: bumps content_version and drops
 * the tier-A watermark to min_row (nothing below the first changed row can
 * be trusted) and cancels a running scan snapshot. Every mutation calls
 * it exactly once, including undo/redo. Multi-row edits pass their last
 * changed row so the scan can converge past the untouched tail. */
void    brd_doc_touch_content(BrdDoc *doc, int min_row);
/* Same, for a within-row mutation: [col_min, col_max) is the removed
 * byte range of the line BEFORE the edit (col_min == col_max for a pure
 * insert). Ignored when the mutation changes the row count. */
void    brd_doc_touch_content_at(BrdDoc *doc, int row, int32_t col_min,
                                 int32_t col_max);
void    brd_doc_touch_content_range(BrdDoc *doc, int min_row, int max_row);

/* ── Content access ────────────────────────────────────────────────── */

/* A borrowed view of the line's internal bytes. A clean line points
 * straight into text_buf (zero copies). An active line is contiguous
 * only while its gap sits at the end (right after append-typing);
 * otherwise the view is a flatten into a doc-owned scratch buffer.
 * CONTRACT: the view dies on any brd_doc_ or flo_pool call (the pool
 * may move the block, the next view reuses the scratch); copy it out
 * if it must survive. Single-threaded, synchronous use only. */
typedef struct { const uint8_t *ptr; uint32_t len; } BrdLineBytes;

BrdLineBytes brd_doc_line_bytes(BrdDoc *doc, int row);
uint32_t     brd_doc_line_len(BrdDoc *doc, int row);   /* bytes */

/* Any text at all: more than one line or a non-empty first line. The
 * win/TTY search commands gate on this. */
bool         brd_doc_has_text(BrdDoc *doc);

/* Leading run of spaces/tabs of `row`: copies at most `cap` run bytes to
 * `dst` (may be NULL), returns the run length, and stores the run's grid
 * width under doc->tab_size in `out_cells` (may be NULL). Reads only the
 * run, never the rest of the line. */
uint32_t     brd_doc_leading_ws(BrdDoc *doc, int row, uint8_t *dst,
                                uint32_t cap, uint32_t *out_cells);

/* Total UTF-8 bytes including line breaks; recomputed lazily after a
 * content change and cached per content_version. */
uint64_t     brd_doc_text_bytes(BrdDoc *doc);

/* O(n) escape count over the current document, for tests/debug. The
 * live counter is doc->escape_count, maintained by every edit. */
uint32_t     brd_doc_recount_escapes(BrdDoc *doc);

/* Strict internal-text audit: canonical UTF-8 plus only U+DC00..DCFF
 * escapes, and doc->escape_count must match the walk. Release-safe.
 * An active line whose gap is not parked is flattened through the
 * doc-owned scratch buffer, which may grow it (heap); an out-of-heap
 * flatten parks the gap into the pool block instead, so the audit itself
 * never fails. out (optional) describes the first violation. */
typedef struct {
    uint32_t escapes;
    int      bad_row;       /* -1 when the text itself is valid */
    uint32_t bad_col;
    uint8_t  bad_byte;
    const char *why;        /* static string; NULL when valid */
    bool     counter_mismatch;
} BrdDocAudit;

bool         brd_doc_validate(BrdDoc *doc, BrdDocAudit *out);

/* Debug-only invariant check; aborts on violation, no-op in Release. */
void         brd_doc_verify(BrdDoc *doc, const char *where);

/* Free old undo groups until `target_free` bytes are available. Stops at
 * the saved baseline and at the open group; returns trimmed groups. */
int          brd_doc_trim_history(BrdDoc *doc, uint64_t target_free);

/* Test seam: override the growth cap and the free-pool floor. */
void         brd_doc_debug_set_budget(BrdDoc *doc, uint64_t max_bytes,
                                      uint64_t pool_floor);

/* Test seam: override the undo entry array cap (BRD_HIST_BYTES_MAX). */
void         brd_doc_debug_set_history_cap(BrdDoc *doc, uint64_t bytes);

/* Next (dir > 0) or previous (dir < 0) byte escape from (from_row,
 * from_col), without wrapping. The escape at the caret is skipped for
 * forward search. Returns false when none exists. */
bool         brd_doc_find_escape(BrdDoc *doc, int from_row, uint32_t from_col,
                                 int dir, int *out_row, uint32_t *out_col);

/* Clamp col to the row's byte length and snap it back to the start of
 * the grapheme cluster that contains it. Returns 0 for an invalid row. */
uint32_t     brd_doc_snap_col(BrdDoc *doc, int row, uint32_t col);

/* Nearest cluster boundary in `dir` (+1/-1) from a byte column; line end
 * when the step would run past it. Works on the document, not on a
 * renderer window. */
uint32_t     brd_doc_col_step(BrdDoc *doc, int row, uint32_t col, int dir);

/* Change the tab stop width (clamped to >= 1): every line's cells and
 * deriv caches go stale, checkpoints and landmarks are dropped, max_cells
 * is re-primed. */
void         brd_doc_set_tab_size(BrdDoc *doc, int tab_size);

/* EOL used for new line breaks: LF, CR or CRLF (NONE is not a break). */
bool         brd_doc_set_paste_eol(BrdDoc *doc, BrdEol eol);

/* Indent with spaces, tabs, or the detected dominant style (Auto). */
void         brd_doc_set_indent_mode(BrdDoc *doc, BrdIndentMode mode);

/* Effective indent style for `row`: the explicit mode, or the dominant
 * style of the line and its immediate neighbours (ties pick tabs). */
bool         brd_doc_indent_spaces(BrdDoc *doc, int row);

/* Move a point past a cluster it was merged into: when the codepoint at
 * `col` joins left (Extend/ZWJ/RI), return that cluster's end. */
uint32_t     brd_doc_join_col(BrdDoc *doc, int row, uint32_t col);

/* ── Single-line editing ───────────────────────────────────────────── */
/* All functions fill *ei on success and report the new caret position.
 * col/counts are byte offsets/lengths; the platform computes cluster byte
 * widths through the renderer seam (col_step).
 *
 * Contract: false means the document and the history are untouched and
 * *ei is zeroed; a caller must not send a change notification then.
 * true means the edit (and its undo entry) applied completely.
 *
 * Atomic on allocation failure (heap or flo pool): an edit either applies
 * completely together with its undo entry, or leaves the document and the
 * history untouched. Prepare may activate clean lines and grow gap/line
 * capacity before a refusal; that changes representation and memory, not
 * content. */

/* Insert one real codepoint (typed character). */
bool brd_doc_insert_cp(BrdDoc *doc, int row, int col, uint32_t cp,
                       BrdEditInfo *ei, int *new_row, int *new_col);

/* Overwrite mode: replace the sequence at col (or insert at line end). */
bool brd_doc_overwrite_cp(BrdDoc *doc, int row, int col, uint32_t cp,
                          BrdEditInfo *ei, int *new_row, int *new_col);

/* Insert raw internal bytes (paste; also the primitive insert_cp uses).
 * src must not point into the pool. */
bool brd_doc_insert_bytes(BrdDoc *doc, int row, int col,
                          const uint8_t *src, uint32_t len,
                          BrdEditInfo *ei, int *new_row, int *new_col);

/* Insert untrusted external UTF-8: surrogates, escape-range sequences and
 * malformed bytes are replaced with U+FFFD. The document never gains an
 * escape through this entry point. Same caret result as insert_bytes. */
bool brd_doc_insert_external_bytes(BrdDoc *doc, int row, int col,
                                   const uint8_t *src, uint32_t len,
                                   BrdEditInfo *ei, int *new_row, int *new_col);

/* Backspace: delete `count` bytes before col. At col==0 with row>0,
 * merges this line into the previous one (ei->delta_rows == -1). */
bool brd_doc_backspace(BrdDoc *doc, int row, int col, int count,
                       BrdEditInfo *ei, int *new_row, int *new_col);

/* Delete key: delete `count` bytes starting at col. At end of line (not
 * the last line) merges the next line into this one. Caret never moves. */
bool brd_doc_delete_fwd(BrdDoc *doc, int row, int col, int count,
                        BrdEditInfo *ei);

/* Bulk delete of a stream byte range over [r0, r1] inclusively: line r0
 * keeps [0, c0), line r1 keeps [c1, end), lines in between vanish; the
 * merged line takes r1's EOL. One history op — byte-exact undo. */
bool brd_doc_delete_range(BrdDoc *doc, int r0, int c0, int r1, int c1,
                          BrdEditInfo *ei);

/* Bulk insert of a pre-built blob (the piece format delete_range stores:
 * u32 piece_count, then per piece u32 len + bytes + u8 BrdEol marker,
 * the last piece's marker EOL_NONE) at (row, col) as ONE history op.
 * Piece 0 joins the target line, pieces 1..n-1 become new lines, the
 * original tail lands after the last piece. One tail copy — the paste
 * fast path (per-segment insert+enter copied the whole remaining tail
 * of a huge line once per clip line). */
bool brd_doc_insert_block(BrdDoc *doc, int row, uint32_t col,
                          const uint8_t *blob, uint32_t blob_len,
                          BrdEditInfo *ei, int *new_row, int *new_col);

/* Indent/outdent every row in [r0, r1] as ONE history op:
 *   indent  — insert one TAB at col 0;
 *   outdent — remove one leading TAB, else up to tab_size spaces.
 * deltas receives the signed byte change of every row (r1-r0+1 entries).
 * Rows whose delta is 0 stay clean. caret_row/col describe the pane caret
 * before the edit; the returned op stores the shifted caret for undo/redo
 * fallbacks. Returns false (document untouched) when outdent removes
 * nothing or a pre-allocation fails. */
bool brd_doc_indent_range(BrdDoc *doc, int r0, int r1, bool outdent,
                          int caret_row, int caret_col,
                          int8_t *deltas, BrdEditInfo *ei);

/* Effective indent style for a row: an explicit mode wins; AUTO counts the
 * non-empty samples on [row-1, row+1] and returns false when there is no
 * sample at all (callers must not guess in that case). */
bool brd_doc_indent_style(BrdDoc *doc, int row, bool *out_spaces);

/* Convert the leading spaces/tabs run of rows [r0, r1] to spaces or tabs
 * as ONE series edit (one undo record). Empty lines are left alone;
 * whitespace-only lines too unless include_ws_only. Returns true when the
 * call succeeded, with ei->is_series false when no row differed; false
 * only on an invalid range or OOM. */
bool brd_doc_convert_indent(BrdDoc *doc, int r0, int r1, bool to_spaces,
                            bool include_ws_only,
                            int caret_row, int caret_col,
                            BrdEditInfo *ei);

/* Trim trailing spaces/tabs of rows [r0, r1] as ONE series edit (one undo
 * record). Empty and already-clean lines are skipped; a whitespace-only
 * line becomes empty. Returns true when the call succeeded, with
 * ei->is_series false when no row differed; false only on an invalid range
 * or OOM. */
bool brd_doc_trim_trailing_ws(BrdDoc *doc, int r0, int r1,
                              int caret_row, int caret_col,
                              BrdEditInfo *ei);

/* Replace every span of `matches` with `rep` as ONE history entry: one
 * undo step, one content_version bump, one series notification. Spans
 * must be sorted, non-overlapping and come from brd_find_collect on this
 * document; `rep` must be sanitized internal bytes without EOLs (v1
 * replacement is single-line, so the line count never changes; a CR or LF
 * in rep is rejected). The caret parameters describe the pane caret; the
 * returned notification carries the caret mapped through the series for
 * redo. False (document and history untouched) on an invalid argument or a
 * failed pre-allocation. */
bool brd_doc_replace_matches(BrdDoc *doc,
                             const BrdFindMatch *matches, int32_t count,
                             const uint8_t *rep, uint32_t rep_len,
                             int caret_row, int caret_col,
                             BrdEditInfo *ei);

/* Multi-line variant: `rep` may carry '\n' (CR is still rejected) and
 * every match may therefore split its line. Consecutive matched rows are
 * rebuilt as one run in a single bulk; rows between runs are untouched.
 * One history entry, byte-exact undo/redo. Matches must be sorted,
 * non-overlapping and come from brd_find_collect on this document. */
bool brd_doc_replace_block(BrdDoc *doc,
                           const BrdFindMatch *matches, int32_t count,
                           const uint8_t *rep, uint32_t rep_len,
                           int caret_row, int caret_col,
                           BrdEditInfo *ei);

/* Replace arbitrary same-line spans with per-span bytes as ONE history
 * entry (one undo step, one content_version bump, one series
 * notification). Spans must be sorted by row, non-overlapping on a row,
 * and within the current line bytes; new_bytes must not contain EOLs.
 * Line count never changes. The caret parameters describe the pane caret
 * before the edit; the returned notification carries the caret mapped
 * through the series for redo. */
bool brd_doc_replace_spans(BrdDoc *doc,
                           const BrdReplaceSpan *spans, int32_t count,
                           int caret_row, int caret_col,
                           BrdEditInfo *ei);

/* Enter: split line `row` at byte offset `col`. Head keeps [0,col) and
 * gets doc->paste_eol as its terminator; the new line at row+1 holds the
 * tail plus the ORIGINAL terminator of `row`. */
bool brd_doc_enter(BrdDoc *doc, int row, int col,
                   BrdEditInfo *ei, int *new_row, int *new_col);

/* ── Undo / Redo ───────────────────────────────────────────────────── */

void brd_doc_undo_seal(BrdDoc *doc);
void brd_doc_begin_group(BrdDoc *doc);
/* pre (nullable): pane selection+caret BEFORE the edit, stored on the
 * group's first entry for undo restore; no compact range. */
void brd_doc_begin_group_pre(BrdDoc *doc, const BrdOpSelSnap *pre);
void brd_doc_end_group(BrdDoc *doc);
/* Current history position: undoable entries below it, redo above. */
int brd_doc_history_pos(const BrdDoc *doc);
/* Id of the current content state: ops[pos-1].state_id, 0 at pos == 0.
 * Undo/redo move it; the saved/loaded baseline compares against it. */
uint64_t brd_doc_state_id(const BrdDoc *doc);
/* Forget the redo tail after the caller undid a canceled transaction;
 * its payloads are freed and the entries can never be redone. Call with
 * no open group. */
void brd_doc_discard_redo(BrdDoc *doc);
/* pre (nullable): pane selection+caret BEFORE the edit, stored on the
 * group's first entry for undo restore. */
void brd_doc_begin_group_range(BrdDoc *doc, int r0, int c0, int r1, int c1,
                               bool is_insert, const BrdOpSelSnap *pre);
/* After end_group: commands that keep a selection alive report the state
 * AFTER the edit; redo restores it (see brd_doc_redo). */
void brd_doc_group_post_sel(BrdDoc *doc, const BrdOpSelSnap *post);

typedef struct {
    bool has_range;
    int  row0, col0, row1, col1;
    bool is_insert;
} BrdGroupRange;

/* Undo/redo ONE underlying op per call; *out_more == true means the
 * group is not finished — keep calling (same direction) and treat the
 * whole run as one user action. out_range (may be NULL) is sticky within
 * one group: initialize it to zero before the first call; an op without
 * a range leaves the group's annotation intact, so the completing call
 * (and the redo path, which pops the annotated group-start first) still
 * carries it. out_pre / out_post (may be NULL) carry the selection
 * snapshot of the completing op: undo returns the pre-edit pane state,
 * redo the post-edit one. */
bool brd_doc_undo(BrdDoc *doc, BrdEditInfo *ei, int *new_row, int *new_col,
                  bool *out_more, BrdGroupRange *out_range, BrdOpSelSnap *out_pre);
bool brd_doc_redo(BrdDoc *doc, BrdEditInfo *ei, int *new_row, int *new_col,
                  bool *out_more, BrdGroupRange *out_range, BrdOpSelSnap *out_post);

/* Cheap availability checks (no apply, no logging). */
bool brd_doc_can_undo(const BrdDoc *doc);
bool brd_doc_can_redo(const BrdDoc *doc);

/* ── max_cells upkeep ──────────────────────────────────────────────── */
/* Growth is synchronous (every edit op re-derives its row); shrink runs
 * as a background pass. The pass itself is pure — no clock — and must
 * be stepped by the platform timer with a wall-clock budget. */

/* Never restarts a running pass (a partial pass errs only in the
 * generous direction); arms the shrink scan when the widest line
 * changed shape or long-line cells went stale. */
void brd_doc_max_cells_scan_begin(BrdDoc *doc);

/* Process at most rows_cap rows. *done is set when the pass completed
 * and published (only full passes publish). The pass cannot fail, so the
 * result is always true; the return value only lets timer-driven callers
 * keep a uniform step signature. */
bool brd_doc_max_cells_scan_step(BrdDoc *doc, uint32_t rows_cap, bool *done);

/* Write one measured cell count: clears the stale flag and folds the value
 * into max_cells (grow-sync, shrink-scan). The row checkpoint stays with
 * the caller because incremental edits translate it separately. */
void brd_cells_publish(BrdDoc *doc, int row, uint32_t cells);

/* Full O(file) walk: recompute max_cells/max_cells_row and cancel any
 * running pass (fresh document state). */
void brd_cells_recompute_max(BrdDoc *doc);

/* Load-time prime: max_cells from line bytes plus tab slack (cheap, no
 * UTF-8 walk) and arm the exact background pass. */
void brd_cells_max_prime(BrdDoc *doc);

/* ── Text extraction ───────────────────────────────────────────────── */

/* malloc'd internal bytes of [r0,c0)..(r1,c1]; each line keeps its own
 * EOL bytes. NULL for an empty range. */
uint8_t *brd_doc_get_text_range(BrdDoc *doc,
                                int r0, int c0, int r1, int c1,
                                uint32_t *out_len);
