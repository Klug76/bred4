#include "brd_lex_internal.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define BRD_LEX_ONDEMAND_ROWS  64
#define BRD_LEX_ONDEMAND_BYTES (8u * 1024u)

void lexa_release(BrdLex *l)
{
    brd_lex_vm_free(l->a_vm);
    brd_lex_vm_stacks_free(l->a_st);
    free(l->a_buf);
    l->a_g = NULL;
    l->a_vm = NULL;
    l->a_st = NULL;
    l->a_buf = NULL;
    l->a_buf_cap = 0;
    l->a_scan_stack = 0;
    l->a_old_valid_to = 0;
    l->a_next_row = 0;
    l->a_converge_max = 0;
    l->a_converge = false;
    l->a_pad_rows = 0;
    l->a_oom = false;
}

static bool a_buf_ensure(BrdLex *l, uint32_t need)
{
    if (need <= l->a_buf_cap) return true;
    uint32_t cap = l->a_buf_cap ? l->a_buf_cap : 256;
    while (cap < need) cap *= 2;
    uint8_t *p = (uint8_t *)realloc(l->a_buf, cap);
    if (!p) return false;
    l->a_buf = p;
    l->a_buf_cap = cap;
    return true;
}

/* TextMate tokenizes a line as its content plus a single '\n'. Feeding the
 * document's real EOL bytes breaks $-anchored rules on CRLF: `$` sits before
 * '\r', while patterns such as `(?=$\n)` expect '\n' next. */
static int a_vm_eol(BrdEol e, uint8_t out[2])
{
    switch (e) {
    case BRD_EOL_LF:
    case BRD_EOL_CR:
    case BRD_EOL_CRLF:
        out[0] = '\n';
        return 1;
    default:
        return 0;
    }
}

void lexa_reset_watermark(BrdDoc *doc)
{
    doc->lex_valid_to = 0;
    doc->lex_scan_active = false;
    doc->lex_scan_row = 0;
    doc->lex_scan_version = doc->content_version;
}

static void a_version_guard(BrdDoc *doc)
{
    if (doc->lex_scan_version == doc->content_version) return;
    BrdLex *l = doc->lex;
    if (!l || !l->a_vm) {
        doc->lex_scan_version = doc->content_version;
        return;
    }
    uint32_t v = doc->lex_valid_to;
    if (v > (uint32_t)doc->line_count) v = (uint32_t)doc->line_count;
    uint16_t stack = 0;
    if (v < (uint32_t)doc->line_count) {
        stack = brd_doc_line(doc, (int)v)->pad;
        if (stack == 0xFFFF) stack = 0;
    }
    l->a_next_row = (int)v;
    l->a_scan_stack = stack;
    l->a_old_valid_to = v;
    l->a_converge = false;
    l->a_converge_max = 0;
    doc->lex_scan_active = false;
    doc->lex_scan_row = (int)v;
    doc->lex_scan_version = doc->content_version;
}

static bool a_scan_rows(BrdDoc *doc, int target_row, uint32_t byte_budget,
                        int row_cap, bool *out_progress)
{
    BrdLex *l = doc->lex;
    if (out_progress) *out_progress = false;
    if (!l || !l->a_vm || !l->a_st || l->a_oom) return true;

    bool progress = false;
    uint32_t budget = byte_budget;
    int rows = 0;
    int line_count = doc->line_count;
    while (l->a_next_row < line_count
           && (target_row < 0 || l->a_next_row <= target_row)
           && rows < row_cap
           && (rows == 0 || budget > 0)) {
        int row = l->a_next_row;
        BrdLineBytes lb = brd_doc_line_bytes(doc, row);
        uint32_t len = lb.len;
        if (len > BRD_LEX_LINE_MAX) {
            /* Too long for tier A: the row is rendered by tier B and the
             * context stack carries through unchanged (an approximation
             * documented in lex_a_scheduler.md). */
            uint16_t st = (uint16_t)l->a_scan_stack;
            if (st == 0xFFFF) {
                l->a_oom = true;
                break;
            }
            brd_doc_line(doc, row)->pad = st;
            if (row + 1 < line_count)
                brd_doc_line(doc, row + 1)->pad = st;
            l->a_scan_stack = st;
            l->a_next_row = row + 1;
            uint32_t nv = (uint32_t)(row + 2 <= line_count ? row + 2
                                                            : line_count);
            if (doc->lex_valid_to < nv) doc->lex_valid_to = nv;
            l->a_converge = false;
            progress = true;
            rows++;
            continue;
        }
        uint8_t eol[2];
        int elen = a_vm_eol((BrdEol)brd_doc_line(doc, row)->eol, eol);
        uint32_t total = len + (uint32_t)elen;
        if (total == 0) {
            /* An empty last row has nothing to scan and no buffer to borrow;
             * an empty scan_row would be reported as a VM failure. */
            uint16_t st = (uint16_t)l->a_scan_stack;
            if (st == 0xFFFF) {
                l->a_oom = true;
                break;
            }
            brd_doc_line(doc, row)->pad = st;
            if (row + 1 < line_count)
                brd_doc_line(doc, row + 1)->pad = st;
            l->a_next_row = row + 1;
            uint32_t nv = (uint32_t)(row + 2 <= line_count ? row + 2
                                                            : line_count);
            if (doc->lex_valid_to < nv) doc->lex_valid_to = nv;
            progress = true;
            rows++;
            continue;
        }
        if (!a_buf_ensure(l, total)) {
            l->a_oom = true;
            break;
        }
        if (len && lb.ptr) memcpy(l->a_buf, lb.ptr, len);
        if (elen) memcpy(l->a_buf + len, eol, (size_t)elen);

        uint32_t start = l->a_scan_stack;
        if (start == 0xFFFF) {
            l->a_oom = true;
            break;
        }
        uint16_t old_next = 0xFFFF;
        if (l->a_converge && row + 1 > l->a_converge_max
            && (uint32_t)(row + 1) < l->a_old_valid_to
            && (uint32_t)(row + 1) < (uint32_t)line_count)
            old_next = brd_doc_line(doc, row + 1)->pad;

        uint32_t end = 0;
        bool overflow = false;
        int n = brd_lex_vm_scan_row(l->a_vm, l->a_st, start, l->a_buf, total,
                                   len, NULL, 0, &overflow, &end);
        if (n < 0) {
            l->a_oom = true;
            doc->lex_valid_to = 0;
            l->a_scan_stack = 0;
            l->a_next_row = 0;
            /* The row caches may still hold A spans from before the failure. */
            doc->lex_gen++;
            break;
        }
        brd_doc_line(doc, row)->pad = (uint16_t)start;
        if (row + 1 < line_count)
            brd_doc_line(doc, row + 1)->pad = (uint16_t)end;
        l->a_scan_stack = end;
        l->a_next_row = row + 1;
        uint32_t nv = (uint32_t)(row + 2 <= line_count ? row + 2
                                                        : line_count);
        if (doc->lex_valid_to < nv) doc->lex_valid_to = nv;
        progress = true;
        rows++;
        if (budget > total) budget -= total;
        else budget = 0;

        if (l->a_converge
            && row + 1 > l->a_converge_max
            && old_next != 0xFFFF && old_next == (uint16_t)end) {
            uint32_t old = l->a_old_valid_to;
            l->a_converge = false;
            if (old <= (uint32_t)line_count) {
                if (old == (uint32_t)line_count) {
                    doc->lex_valid_to = old;
                    l->a_next_row = line_count;
                    break;
                }
                uint32_t at_old = brd_doc_line(doc, (int)old)->pad;
                if (at_old != 0xFFFF) {
                    doc->lex_valid_to = old;
                    l->a_next_row = (int)old;
                    l->a_scan_stack = at_old;
                    break;
                }
            }
        }
    }
    if (out_progress) *out_progress = progress;
    return l->a_next_row >= line_count;
}

bool brd_lex_scan_to(BrdDoc *doc, int target_row, uint32_t byte_budget)
{
    if (!doc) return true;
    BrdLex *l = doc->lex;
    if (!l || !l->a_vm || l->a_oom) {
        doc->lex_scan_active = false;
        return true;
    }
    a_version_guard(doc);

    bool progress = false;
    a_scan_rows(doc, target_row, byte_budget, INT_MAX, &progress);
    if (progress) {
        doc->lex_gen++;
        l->a_pad_rows = (uint32_t)doc->line_count;
    }
    int line_count = doc->line_count;
    bool reached = target_row < 0 ? l->a_next_row >= line_count
                                  : (l->a_next_row > target_row
                                     || l->a_next_row >= line_count);
    doc->lex_scan_active = l->a_next_row < line_count;
    doc->lex_scan_row = l->a_next_row;
    doc->lex_scan_version = doc->content_version;
    return reached;
}

bool brd_lex_scan_step(BrdDoc *doc, uint32_t byte_budget)
{
    return brd_lex_scan_to(doc, -1, byte_budget);
}

int brd_lex_scan_next_row(const BrdDoc *doc)
{
    if (!doc || !doc->lex) return doc ? doc->line_count : 0;
    return doc->lex->a_next_row;
}

bool brd_lex_scan_active(const BrdDoc *doc)
{
    return doc != NULL && doc->lex_scan_active;
}

bool brd_lex_scan_pending(const BrdDoc *doc)
{
    if (!doc || !doc->lex) return false;
    const BrdLex *l = doc->lex;
    if (!l->a_vm || l->a_oom) return false;
    return l->a_next_row < doc->line_count;
}

bool brd_lex_scan_failed(const BrdDoc *doc)
{
    return doc != NULL && doc->lex != NULL && doc->lex->a_oom;
}

uint32_t brd_lex_valid_to(const BrdDoc *doc)
{
    return doc ? doc->lex_valid_to : 0;
}

static bool a_cache_hit(BrdLex *l, BrdDoc *doc, int row, uint32_t len)
{
    return l->s.cache_version == doc->content_version
        && l->s.cache_gen == doc->lex_gen
        && l->s.cache_row == (uint32_t)row
        && l->s.cache_start == 0
        && l->s.cache_end == len
        && l->s.cache_tier == BRD_LEX_TIER_A;
}

static bool lexa_line_spans_impl(BrdDoc *doc, int row, uint32_t len,
                                 const BrdLexSpan **out, BrdLexTier *tier,
                                 bool allow_scan)
{
    BrdLex *l = doc->lex;
    if (!l || !l->a_vm || !l->a_st || l->a_oom) return false;
    if (len > BRD_LEX_LINE_MAX) return false;
    a_version_guard(doc);

    if ((uint32_t)row >= doc->lex_valid_to) {
        /* The exact API replays the rows above a requested one, within a
         * small window. The view API (painting) never scans: a row walk
         * asks for the visible rows top to bottom, so any per-call allowance
         * cascades into a synchronous catch-up and froze Page Down for
         * hundreds of milliseconds on heavy grammars. */
        if (!allow_scan
            || (uint32_t)row - doc->lex_valid_to >= BRD_LEX_ONDEMAND_ROWS)
            return false;
        bool progress = false;
        a_scan_rows(doc, row, BRD_LEX_ONDEMAND_BYTES,
                    BRD_LEX_ONDEMAND_ROWS, &progress);
        if (progress) {
            doc->lex_gen++;
            l->a_pad_rows = (uint32_t)doc->line_count;
        }
        if ((uint32_t)row >= doc->lex_valid_to) return false;
    }
    if (a_cache_hit(l, doc, row, len)) {
        if (out) *out = l->s.spans;
        if (tier) *tier = BRD_LEX_TIER_A;
        return true;
    }
    uint32_t start = brd_doc_line(doc, row)->pad;
    if (start == 0xFFFF) return false;
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (lb.len != len || (len && !lb.ptr)) return false;
    uint8_t eol[2];
    int elen = a_vm_eol((BrdEol)brd_doc_line(doc, row)->eol, eol);
    if (!a_buf_ensure(l, len + (uint32_t)elen)) {
        l->a_oom = true;
        return false;
    }
    if (len) memcpy(l->a_buf, lb.ptr, len);
    if (elen) memcpy(l->a_buf + len, eol, (size_t)elen);

    uint32_t need = len * 3u + 32u;
    if (!lexs_ensure_cap(&l->s, need)) return false;
    bool overflow = false;
    uint32_t end = 0;
    int n = brd_lex_vm_scan_row(l->a_vm, l->a_st, start, l->a_buf,
                               len + (uint32_t)elen, len,
                               (BrdLexVmSpan *)l->s.spans,
                               l->s.span_cap, &overflow, &end);
    if (n < 0) return false;
    if (overflow) {
        need = len * 6u + 64u;
        if (!lexs_ensure_cap(&l->s, need)) return false;
        overflow = false;
        n = brd_lex_vm_scan_row(l->a_vm, l->a_st, start, l->a_buf,
                               len + (uint32_t)elen, len,
                               (BrdLexVmSpan *)l->s.spans,
                               l->s.span_cap, &overflow, &end);
        if (n < 0 || overflow) return false;
    }
    if (row == l->a_next_row) {
        int line_count = doc->line_count;
        if (row + 1 < line_count)
            brd_doc_line(doc, row + 1)->pad = (uint16_t)end;
        l->a_next_row = row + 1;
        l->a_scan_stack = end;
        uint32_t nv = (uint32_t)(row + 2 <= line_count ? row + 2
                                                        : line_count);
        if (doc->lex_valid_to < nv) {
            doc->lex_valid_to = nv;
            doc->lex_gen++;
        }
    }
    l->s.span_count = (uint32_t)n;
    lexs_build_kind_map(&l->s, l->s.spans, (uint32_t)n, 0, len);
    l->s.cache_row = (uint32_t)row;
    l->s.cache_start = 0;
    l->s.cache_end = len;
    l->s.cache_version = doc->content_version;
    l->s.cache_gen = doc->lex_gen;
    l->s.cache_tier = BRD_LEX_TIER_A;
    if (out) *out = l->s.spans;
    if (tier) *tier = BRD_LEX_TIER_A;
    return true;
}

bool lexa_line_spans(BrdDoc *doc, int row, uint32_t len,
                     const BrdLexSpan **out, BrdLexTier *tier)
{
    return lexa_line_spans_impl(doc, row, len, out, tier, true);
}

bool lexa_line_spans_view(BrdDoc *doc, int row, uint32_t len,
                          const BrdLexSpan **out, BrdLexTier *tier)
{
    return lexa_line_spans_impl(doc, row, len, out, tier, false);
}

