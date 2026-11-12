#include "brd_lex_b.h"
#include "brd_lex_scan_b.h"
#include "brd_lex_spans.h"
#include <stdlib.h>
#include <string.h>

/* Spacing of the grid checkpoints inside a line: a backward jump replays
 * at most this many bytes before the window. */
#define SLICE_CKPT_STEP 65536u

static bool ensure_state_cap(BrdLexB *b, uint32_t need)
{
    if (need <= b->state_cap) return true;
    uint32_t cap = b->state_cap ? b->state_cap : 64;
    while (cap < need) {
        if (cap > UINT32_MAX / 2u) {
            cap = need;
            break;
        }
        cap *= 2u;
    }
    uint16_t *p = (uint16_t *)realloc(b->state,
                                      (size_t)cap * sizeof(*p));
    if (!p) return false;
    memset(p + b->state_cap, 0,
           (size_t)(cap - b->state_cap) * sizeof(*p));
    b->state = p;
    b->state_cap = cap;
    return true;
}

void lexb_free(BrdLexB *b)
{
    free(b->state);
    free(b->ckpts);
    memset(b, 0, sizeof(*b));
}

void lexb_reset(BrdLexB *b, uint32_t version)
{
    b->state_version = version;
    b->state_valid_to = 0;
    b->seed_valid = 0;
    b->ckpt_count = 0;
}

LexbEnsure lexb_ensure_state(BrdLexB *b, BrdDoc *doc, const BrdLexTable *t,
                             int row)
{
    bool reset = false;
    if (b->state_version != doc->content_version) {
        lexb_reset(b, doc->content_version);
        reset = true;
    }

    uint32_t need = (uint32_t)doc->line_count + 1u;
    if (!ensure_state_cap(b, need)) return LEXB_OOM;
    if (b->state_valid_to == 0) {
        b->state[0] = 0;
        b->state_valid_to = 1;
    }

    uint32_t r = (uint32_t)row;
    if (r > b->state_valid_to
        && r - b->state_valid_to > BRD_LEX_STATE_SCAN_MAX) {
        b->state[r] = 0;
        b->state_valid_to = r + 1u;
        return reset ? LEXB_RESET : LEXB_OK;
    }

    while (b->state_valid_to <= r) {
        uint32_t at = b->state_valid_to - 1u;
        BrdLineBytes lb = brd_doc_line_bytes(doc, (int)at);
        uint16_t st = b->state[at];
        EmitCtx e = { 0 };
        scan_line(t, &st, lb.ptr, (int)lb.len, &e);
        b->state[at + 1u] = st;
        b->state_valid_to = at + 2u;
    }
    return reset ? LEXB_RESET : LEXB_OK;
}

uint16_t lexb_state_at(const BrdLexB *b, int row)
{
    if (!b->state || row < 0 || (uint32_t)row >= b->state_valid_to) return 0;
    return b->state[row];
}

void lexb_store_state(BrdLexB *b, int row, uint16_t st)
{
    if ((uint32_t)row + 1u < b->state_cap)
        b->state[row + 1u] = st;
    if (b->state_valid_to < (uint32_t)row + 2u)
        b->state_valid_to = (uint32_t)row + 2u;
}

static bool ckpt_reserve(BrdLexB *b)
{
    if (b->ckpt_count < b->ckpt_cap) return true;
    uint32_t cap = b->ckpt_cap ? b->ckpt_cap * 2u : 16u;
    SliceSeed *p = (SliceSeed *)realloc(b->ckpts,
                                        (size_t)cap * sizeof(*p));
    if (!p) return false;
    b->ckpts = p;
    b->ckpt_cap = cap;
    return true;
}

/* Grid checkpoints only arrive in increasing order: a replay from an
 * earlier one re-visits positions that are already present. */
static void ckpt_push(BrdLexB *b, uint32_t pos, const SliceSeed *s)
{
    if (b->ckpt_count > 0 && pos <= b->ckpts[b->ckpt_count - 1u].pos)
        return;
    if (!ckpt_reserve(b)) return;
    b->ckpts[b->ckpt_count] = *s;
    b->ckpts[b->ckpt_count].pos = pos;
    b->ckpt_count++;
}

static int ckpt_find(const BrdLexB *b, uint32_t start)
{
    int best = -1;
    for (uint32_t i = 0; i < b->ckpt_count; i++) {
        if (b->ckpts[i].pos > start) break;
        best = (int)i;
    }
    return best;
}

/* State of the line at byte `start` for a slice scan. The byte scanner has
 * no "inside a string/comment" state, so the prefix is replayed with the
 * same scanner from a checkpoint: strings (with escapes), regexes, line
 * and block comments all resolve exactly, without per-language heuristics.
 * The replay runs in SLICE_CKPT_STEP chunks that leave a grid checkpoint
 * behind, so a jump in either direction is bounded by the step. */
void lexb_slice_seed(BrdLexB *b, BrdDoc *doc, const BrdLexTable *t,
                     int row, const uint8_t *s, uint32_t start,
                     uint32_t len, SliceSeed *seed)
{
    uint32_t pos = 0;
    SliceSeed out = { 0 };

    if (row >= 0 && (uint32_t)row < b->state_valid_to && b->state
        && b->state_version == doc->content_version)
        out.st = b->state[row];

    if (b->slice_version != doc->content_version
        || b->slice_row != (uint32_t)row) {
        b->seed_valid = 0;
        b->ckpt_count = 0;
    }
    b->slice_row = (uint32_t)row;
    b->slice_version = doc->content_version;

    int best = -1;
    if (b->seed_valid && b->seed.pos <= start) {
        out = b->seed;
        best = (int)b->seed.pos;
    }
    int gi = ckpt_find(b, start);
    if (gi >= 0 && (int)b->ckpts[gi].pos > best) {
        out = b->ckpts[gi];
        best = (int)b->ckpts[gi].pos;
    }
    if (best < 0) {
        out = (SliceSeed){ 0 };
        if (row >= 0 && (uint32_t)row < b->state_valid_to && b->state
            && b->state_version == doc->content_version)
            out.st = b->state[row];
    }
    pos = best < 0 ? 0u : (uint32_t)best;
    b->dbg_replay = start - pos;

    while (pos < start && !out.comment) {
        if (pos % SLICE_CKPT_STEP == 0)
            ckpt_push(b, pos, &out);
        uint32_t bound = (pos / SLICE_CKPT_STEP + 1u) * SLICE_CKPT_STEP;
        if (bound > start) bound = start;

        if (out.st & LS_MLSTR) {
            if (out.st & LS_MLTRIPLE) {
                uint8_t q = (out.st & LS_MLDQ) ? '"' : '\'';
                uint32_t qpos = bound;
                if (!next_triple_char(s, pos, bound, q, &qpos)) {
                    pos = bound;
                    continue;
                }
                clear_bits(&out.st, LS_MLSTR | LS_MLDQ | LS_MLTRIPLE);
                pos = qpos + 3u;
                continue;
            }
            if (t->mode == BRD_LEX_MODE_PS) {
                uint8_t q = (out.st & LS_MLDQ) ? '"' : '\'';
                if (pos == 0 && bound >= 2 && s[0] == q && s[1] == '@') {
                    clear_bits(&out.st, LS_MLSTR | LS_MLDQ);
                    pos = 2;
                    continue;
                }
                /* A here-string closes only at column 0. */
                pos = start;
                break;
            }
            uint32_t from = pos;
            if (pos > 0 && s[pos - 1] == '"' && s[pos] == '"') from++;
            uint32_t q = bound;
            if (!next_doubled_char(s, from, bound, '"', &q)) {
                pos = bound;
                continue;
            }
            /* A pair may straddle the chunk boundary. */
            if (q + 1u == bound && bound < len && s[bound] == '"') {
                pos = bound;
                continue;
            }
            clear_bits(&out.st, LS_MLSTR | LS_MLDQ);
            pos = q + 1u;
            continue;
        }
        if (out.quote) {
            uint32_t from = pos + (out.skip ? 1u : 0u);
            uint32_t q = bound;
            bool closed = next_quoted_char(s, from, bound, out.quote,
                                           out.esc, &q);
            /* A doubled pair may straddle the chunk boundary: then the
             * closing byte is content and the string stays open. A
             * trailing backtick escapes the first byte past the chunk. */
            bool pair = out.esc != QUOTE_ESC_BACKSLASH && closed
                && q + 1u == bound && bound < len && s[bound] == out.quote;
            bool tail = !closed
                && ps_escaped_tail(s, from, bound, out.quote, out.esc);
            out.skip = 0;
            if (!closed || pair) {
                if (pair || tail) out.skip = 1;
                pos = bound;
                continue;
            }
            out.quote = 0;
            out.esc = 0;
            pos = q + 1u;
            continue;
        }
        EmitCtx ctx = { 0 };
        ctx.base = pos;
        ctx.csv_col = out.csv_col;
        scan_line(t, &out.st, s + pos, (int)(bound - pos), &ctx);
        out.csv_col = ctx.csv_col;
        if (ctx.open_quote) {
            out.quote = ctx.open_quote;
            out.esc = ctx.open_esc;
            out.skip = ps_escaped_tail(s, pos, bound, out.quote,
                                       out.esc) ? 1 : 0;
        } else if (ctx.edge_quote && bound < len
                   && s[bound] == ctx.edge_quote) {
            out.quote = ctx.edge_quote;
            out.esc = ctx.edge_esc;
            out.skip = 1;
        } else if (ctx.line_comment) {
            out.comment = 1;
        }
        pos = bound;
    }
    if (out.comment) {
        out.quote = 0;
        out.esc = 0;
        out.skip = 0;
    }

    out.pos = start;
    *seed = out;
    b->seed = out;
    b->seed_valid = 1;
}


uint32_t lexb_debug_replay(const BrdLexB *b)
{
    return b->dbg_replay;
}

int lexb_line_spans(BrdDoc *doc, BrdLexB *b, const BrdLexTable *t,
                    BrdLexSpans *s, int row, uint32_t start,
                    uint32_t end, const BrdLexSpan **out,
                    BrdLexTier *tier)
{
    uint32_t len = brd_doc_line_len(doc, row);
    if (start > len) start = len;
    if (end > len) end = len;
    if (start > end) start = end;

    /* Clamp before the cache key: a mega line maps to the same 32 KB
     * window on every call, so the cached spans must be found by it. */
    uint32_t slen = end - start;
    if (slen > BRD_LEX_LINE_MAX) {
        slen = BRD_LEX_LINE_MAX;
        end = start + slen;
    }

    int whole = start == 0 && end == len;
    int csv_mode = t->mode == BRD_LEX_MODE_CSV
        || t->mode == BRD_LEX_MODE_CSV_SEMI
        || t->mode == BRD_LEX_MODE_CSV_TAB;
    /* A slice seeds its row-start state from the previous rows as well;
     * refresh it for this version before the line bytes are borrowed. */
    LexbEnsure r = lexb_ensure_state(b, doc, t, row);
    if (r == LEXB_OOM) return 0;
    if (r == LEXB_RESET) lexs_reset(s);

    if (lexs_cache_hit(s, (uint32_t)row, start, end,
                       doc->content_version, doc->lex_gen,
                       BRD_LEX_TIER_B)) {
        if (out) *out = s->spans;
        if (tier) *tier = BRD_LEX_TIER_B;
        return (int)s->span_count;
    }
    if (!lexs_ensure_cap(s, slen + 1u)) return 0;

    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (lb.len != len) return 0;

    EmitCtx e = { 0 };
    e.out = s->spans;
    e.cap = s->span_cap;
    e.base = start;
    uint16_t st = lexb_state_at(b, row);
    uint32_t scan_from = start;
    if (slen > 0) {
        if (!lb.ptr) return 0;
        if (!whole) {
            SliceSeed seed;
            lexb_slice_seed(b, doc, t, row, lb.ptr, start,
                            len, &seed);
            st = seed.st;
            if (csv_mode) {
                e.csv_col = seed.csv_col;
                e.open_quote = seed.quote;
                e.quote_skip = seed.skip;
            } else if (seed.st & LS_MLSTR) {
                uint8_t q = (seed.st & LS_MLDQ) ? '"' : '\'';
                if (seed.st & LS_MLTRIPLE) {
                    uint32_t qpos = end;
                    bool closed = next_triple_char(lb.ptr, start, end, q,
                                                   &qpos);
                    if (closed) {
                        emit(&e, 0, (int)(qpos + 3u - start),
                             BRD_LEX_K_STRING);
                        clear_bits(&st, LS_MLSTR | LS_MLDQ | LS_MLTRIPLE);
                        scan_from = qpos + 3u;
                    } else {
                        emit(&e, 0, (int)(end - start), BRD_LEX_K_STRING);
                        scan_from = end;
                    }
                } else if (t->mode == BRD_LEX_MODE_PS) {
                    if (start == 0 && end >= 2 && lb.ptr[0] == q
                        && lb.ptr[1] == '@') {
                        emit(&e, 0, 2, BRD_LEX_K_STRING);
                        clear_bits(&st, LS_MLSTR | LS_MLDQ);
                        scan_from = 2;
                    } else {
                        emit(&e, 0, (int)(end - start), BRD_LEX_K_STRING);
                        scan_from = end;
                    }
                } else {
                    uint32_t from = start;
                    if (start > 0 && lb.ptr[start - 1] == '"'
                        && lb.ptr[start] == '"')
                        from++;
                    uint32_t qpos = end;
                    bool closed = next_doubled_char(lb.ptr, from, end, '"',
                                                    &qpos);
                    if (closed && qpos + 1u == end && end < len
                        && lb.ptr[end] == '"')
                        closed = false;
                    if (closed) {
                        emit(&e, 0, (int)(qpos + 1u - start),
                             BRD_LEX_K_STRING);
                        clear_bits(&st, LS_MLSTR | LS_MLDQ);
                        scan_from = qpos + 1u;
                    } else {
                        emit(&e, 0, (int)(end - start), BRD_LEX_K_STRING);
                        scan_from = end;
                    }
                }
            } else if (seed.comment) {
                emit(&e, 0, (int)(end - start), BRD_LEX_K_COMMENT);
                scan_from = end;
            } else if (seed.quote) {
                uint32_t from = start + (seed.skip ? 1u : 0u);
                uint32_t q = end;
                bool closed = next_quoted_char(lb.ptr, from, end,
                                               seed.quote, seed.esc, &q);
                /* A pair may straddle the window end as well. */
                if (closed && seed.esc != QUOTE_ESC_BACKSLASH
                    && q + 1u == end && end < len
                    && lb.ptr[end] == seed.quote)
                    closed = false;
                if (!closed) q = end;
                emit(&e, 0, (int)(q - start), BRD_LEX_K_STRING);
                scan_from = closed ? q + 1u : end;
            }
        }
        if (csv_mode) {
            scan_line(t, &st, lb.ptr + scan_from,
                      (int)(end - scan_from), &e);
        } else if (scan_from < end) {
            EmitCtx tail = { 0 };
            tail.out = s->spans + e.count;
            tail.cap = e.cap - e.count;
            tail.base = scan_from;
            scan_line(t, &st, lb.ptr + scan_from,
                      (int)(end - scan_from), &tail);
            e.count += tail.count;
            if (tail.overflow) e.overflow = 1;
        }
    }

    if (whole) lexb_store_state(b, row, st);

    s->span_count = e.count;
    lexs_build_kind_map(s, s->spans, e.count, start, end);
    s->cache_row = (uint32_t)row;
    s->cache_start = start;
    s->cache_end = end;
    s->cache_version = doc->content_version;
    s->cache_gen = doc->lex_gen;
    s->cache_tier = BRD_LEX_TIER_B;

    if (out) *out = s->spans;
    if (tier) *tier = BRD_LEX_TIER_B;
    return (int)e.count;
}

