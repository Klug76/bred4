#include "brd_lex_internal.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define BRD_LEX_ONDEMAND_ROWS  64
#define BRD_LEX_ONDEMAND_BYTES (8u * 1024u)

#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
static bool g_fail_a_buf;
#endif

void brd_lex_debug_fail_a_buf(bool on)
{
#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
    g_fail_a_buf = on;
#else
    (void)on;
#endif
}

void lexa_release(BrdLex *l)
{
    brd_lex_vm_free(l->a_vm);
    brd_lex_vm_stacks_free(l->a_st);
    free(l->a_buf);
    free(l->a_rows);
    free(l->a_span_buf);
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
    l->a_edit_min = INT_MAX;
    l->a_edit_max = -1;
    l->a_note_lines = 0;
    l->a_pad_rows = 0;
    l->a_oom = false;
    l->a_oom_retry = false;
    l->a_rows = NULL;
    l->a_span_buf = NULL;
    l->a_span_used = 0;
    l->a_span_cap = 0;
    l->a_span_gen = 0;
    l->a_pin_seq = 0;
    for (int i = 0; i < BRD_LEX_PIN_SLOTS; i++) {
        l->a_pins[i].owner = 0;
        l->a_pins[i].first = -1;
        l->a_pins[i].last = -1;
        l->a_pins[i].seq = 0;
    }
}

static bool a_buf_ensure(BrdLex *l, uint32_t need)
{
    if (need <= l->a_buf_cap) return true;
#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
    if (g_fail_a_buf) {
        g_fail_a_buf = false;
        return false;
    }
#endif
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

static uint8_t a_doc_flags(const BrdDoc *doc, int row)
{
    uint8_t flags = 0;
    if (row == 0) flags |= BRD_LEX_VM_DOC_START;
    if (row + 1 >= doc->line_count) flags |= BRD_LEX_VM_DOC_END;
    return flags;
}

void lexa_reset_watermark(BrdDoc *doc)
{
    doc->lex_valid_to = 0;
    doc->lex_scan_active = false;
    doc->lex_scan_row = 0;
    doc->lex_scan_version = doc->content_version;
}

/* ── row-keyed store of tier-A spans ──────────────────────────────────── */

static void a_span_store_reset(BrdLex *l)
{
    if (l->a_rows)
        memset(l->a_rows, 0, LEX_ROW_SPAN_SLOTS * sizeof(*l->a_rows));
    l->a_span_used = 0;
}

static bool a_span_store_get(const BrdLex *l, const BrdDoc *doc, int row,
                             const BrdLexSpan **out, uint32_t *count)
{
    if (!l->a_rows || row < 0) return false;
    const BrdLexRowSpans *e =
        &l->a_rows[(uint32_t)row & (LEX_ROW_SPAN_SLOTS - 1u)];
    if (!e->valid || e->row != (uint32_t)row
        || e->version != doc->content_version)
        return false;
    if (out) *out = e->count ? l->a_span_buf + e->off : NULL;
    if (count) *count = e->count;
    return true;
}

/* Paint lookup: a row below an in-line edit still has its text, so the
 * spans published before the edit remain valid on screen until the scan
 * republishes the row. Painting those rows in tier B in the meantime only
 * flickers them to an approximation that is usually worse than the old
 * exact result. *out_old reports such an entry; the caller decides whether
 * the watermark still gates it. */
static bool a_span_store_get_view(const BrdLex *l, const BrdDoc *doc, int row,
                                  const BrdLexSpan **out, uint32_t *count,
                                  uint32_t *gen, bool *out_old)
{
    if (!l->a_rows || row < 0) return false;
    const BrdLexRowSpans *e =
        &l->a_rows[(uint32_t)row & (LEX_ROW_SPAN_SLOTS - 1u)];
    if (!e->valid || e->row != (uint32_t)row) return false;
    bool old = e->version == LEX_ROW_SPAN_OLD;
    if (!old && e->version != doc->content_version) return false;
    if (out) *out = e->count ? l->a_span_buf + e->off : NULL;
    if (count) *count = e->count;
    if (gen) *gen = e->gen;
    if (out_old) *out_old = old;
    return true;
}

/* A row's spans are immutable for a content version: the scan recomputes
 * them only after an edit, which moves the version or the tier. Rows the
 * scan already crossed therefore cost a memcpy on the paint path instead
 * of a VM pass. An empty result is stored too: it must replace the spans
 * of a row that has just become blank, or a later commit would resurrect
 * them. */
static void a_span_store_put(BrdLex *l, const BrdDoc *doc, int row,
                             const BrdLexSpan *spans, uint32_t count)
{
    uint32_t max_spans = LEX_ROW_SPAN_BYTES / (uint32_t)sizeof(BrdLexSpan);
    if (row < 0 || count > max_spans) return;
    if (!l->a_rows) {
        l->a_rows = (BrdLexRowSpans *)calloc(LEX_ROW_SPAN_SLOTS,
                                             sizeof(*l->a_rows));
        if (!l->a_rows) return;
    }
    BrdLexRowSpans *e =
        &l->a_rows[(uint32_t)row & (LEX_ROW_SPAN_SLOTS - 1u)];
    /* A scan row far ahead must not overwrite the visible band: the paint
     * path would fall back to B and recolour it until the next repair. */
    bool victim_pinned = false;
    bool row_pinned = false;
    for (int i = 0; i < BRD_LEX_PIN_SLOTS; i++) {
        const BrdLexPin *p = &l->a_pins[i];
        if (p->first < 0) continue;
        if ((int)e->row >= p->first && (int)e->row <= p->last)
            victim_pinned = true;
        if (row >= p->first && row <= p->last) row_pinned = true;
    }
    if (e->valid && e->row != (uint32_t)row && victim_pinned && !row_pinned)
        return;
    if (l->a_span_used + count > l->a_span_cap) {
        uint32_t want = l->a_span_used + count;
        if (want > max_spans) {
            a_span_store_reset(l);
            want = count;
        }
        uint32_t cap = l->a_span_cap ? l->a_span_cap : 64u * 1024u;
        while (cap < want && cap < max_spans) cap *= 2u;
        if (cap < want) return;
        if (cap > l->a_span_cap) {
            BrdLexSpan *p = (BrdLexSpan *)realloc(
                l->a_span_buf, (size_t)cap * sizeof(*p));
            if (!p) return;
            l->a_span_buf = p;
            l->a_span_cap = cap;
        }
    }
    if (count) {
        memcpy(l->a_span_buf + l->a_span_used, spans,
               (size_t)count * sizeof(*spans));
    }
    e->row = (uint32_t)row;
    e->version = doc->content_version;
    e->off = l->a_span_used;
    e->count = count;
    e->gen = ++l->a_span_gen;
    if (e->gen == 0) e->gen = ++l->a_span_gen;
    e->valid = true;
    l->a_span_used += count;
}

bool lexa_row_spans_ready(const BrdDoc *doc, int row)
{
    if (!doc || !doc->lex) return false;
    const BrdLex *l = doc->lex;
    if (!l->a_vm || (uint32_t)row >= doc->lex_valid_to) return false;
    if (brd_doc_line_len((BrdDoc *)doc, row) > BRD_LEX_LINE_MAX) return false;
    const BrdLexSpan *spans = NULL;
    uint32_t count = 0;
    return a_span_store_get(l, doc, row, &spans, &count);
}

uint32_t lexa_row_span_gen(const BrdDoc *doc, int row)
{
    if (!doc || !doc->lex) return 0;
    const BrdLex *l = doc->lex;
    if (!l->a_vm || row < 0 || row >= doc->line_count) return 0;
    if (brd_doc_line_len((BrdDoc *)doc, row) > BRD_LEX_LINE_MAX) return 0;
    uint32_t gen = 0;
    bool old = false;
    if (!a_span_store_get_view(l, doc, row, NULL, NULL, &gen, &old)) return 0;
    if (!old && (uint32_t)row >= doc->lex_valid_to) return 0;
    return gen;
}

static BrdLexPin *a_pin_slot(BrdLex *l, uintptr_t owner)
{
    BrdLexPin *free_slot = NULL;
    BrdLexPin *oldest = NULL;
    for (int i = 0; i < BRD_LEX_PIN_SLOTS; i++) {
        BrdLexPin *p = &l->a_pins[i];
        if (p->first >= 0 && p->owner == owner) return p;
        if (p->first < 0) {
            if (!free_slot) free_slot = p;
            continue;
        }
        if (!oldest || p->seq < oldest->seq) oldest = p;
    }
    /* More live owners than slots: the least recently pinned owner loses. */
    return free_slot ? free_slot : oldest;
}

void lexa_pin_clear(BrdDoc *doc, uintptr_t owner)
{
    BrdLex *l = doc ? doc->lex : NULL;
    if (!l) return;
    for (int i = 0; i < BRD_LEX_PIN_SLOTS; i++)
        if (l->a_pins[i].first >= 0 && l->a_pins[i].owner == owner)
            l->a_pins[i].first = -1;
}

void lexa_pin_rows_for(BrdDoc *doc, uintptr_t owner, int first, int last)
{
    BrdLex *l = doc ? doc->lex : NULL;
    if (!l) return;
    if (first < 0) first = 0;
    if (last < first) {
        lexa_pin_clear(doc, owner);
        return;
    }
    BrdLexPin *p = a_pin_slot(l, owner);
    p->owner = owner;
    p->first = first;
    p->last = last;
    p->seq = ++l->a_pin_seq;
}

void lexa_pin_rows(BrdDoc *doc, int first, int last)
{
    lexa_pin_rows_for(doc, 0, first, last);
}

void lexa_spans_cache_note_edit(BrdLex *l, uint32_t version, int line_count,
                                int min_row, int max_row)
{
    if (min_row < l->a_edit_min) l->a_edit_min = min_row;
    if (max_row > l->a_edit_max) l->a_edit_max = max_row;
    /* A changed line count renumbers the rows below the edit, so their old
     * spans no longer describe the text at that row: only in-line edits may
     * leave the rows below on the published spans. */
    bool shifted = l->a_note_lines != line_count;
    l->a_note_lines = line_count;
    if (!l->a_rows) return;
    for (uint32_t i = 0; i < LEX_ROW_SPAN_SLOTS; i++) {
        BrdLexRowSpans *e = &l->a_rows[i];
        if (!e->valid || e->version == version
            || e->version == LEX_ROW_SPAN_STALE)
            continue;
        int row = (int)e->row;
        if (row < min_row) {
            e->version = version;
        } else if (row > max_row && !shifted) {
            e->version = LEX_ROW_SPAN_OLD;
        } else {
            e->version = LEX_ROW_SPAN_STALE;
        }
    }
}

/* The scan reached the row where its state matches the pre-edit state:
 * every row at or below that point is unchanged, so spans published
 * before the edit apply again; rows past the watermark were never scanned
 * by this replay. */
static void a_spans_cache_commit_above(BrdLex *l, uint32_t version,
                                       int from_row)
{
    if (!l->a_rows) return;
    for (uint32_t i = 0; i < LEX_ROW_SPAN_SLOTS; i++) {
        BrdLexRowSpans *e = &l->a_rows[i];
        if (e->valid && (e->version == LEX_ROW_SPAN_STALE
                         || e->version == LEX_ROW_SPAN_OLD)
            && (int)e->row >= from_row && e->row < l->a_old_valid_to)
            e->version = version;
    }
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
            a_span_store_put(l, doc, row, NULL, 0);
            progress = true;
            rows++;
            continue;
        }
        if (!a_buf_ensure(l, total)) {
            l->a_oom = true;
            l->a_oom_retry = true;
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
        BrdLexVmSpan *sp_out = NULL;
        uint32_t sp_cap = 0;
        if (lexs_ensure_cap(&l->s, len * 3u + 32u)) {
            sp_out = (BrdLexVmSpan *)l->s.spans;
            sp_cap = l->s.span_cap;
        }
        int n = brd_lex_vm_scan_row(l->a_vm, l->a_st, start, l->a_buf, total,
                                   len, a_doc_flags(doc, row), sp_out, sp_cap,
                                   &overflow, &end);
        if (n < 0) {
            l->a_oom = true;
            l->a_oom_retry = false;
            doc->lex_valid_to = 0;
            l->a_scan_stack = 0;
            l->a_next_row = 0;
            /* The row caches may still hold A spans from before the failure. */
            doc->lex_gen++;
            break;
        }
        if (sp_out && !overflow)
            a_span_store_put(l, doc, row, l->s.spans, (uint32_t)n);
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
            && row + 1 > l->a_edit_max
            && old_next != 0xFFFF && old_next == (uint16_t)end) {
            uint32_t old = l->a_old_valid_to;
            l->a_converge = false;
            if (old > 0 && old <= (uint32_t)line_count) {
                a_spans_cache_commit_above(l, doc->content_version,
                                           row + 1);
                l->a_edit_min = INT_MAX;
                l->a_edit_max = -1;
                /* The pass writes pad[r + 1] only up to the row it
                 * reached, so lex_valid_to itself has no pad yet. */
                uint32_t at_old = brd_doc_line(doc, (int)(old - 1))->pad;
                if (at_old != 0xFFFF) {
                    doc->lex_valid_to = old;
                    l->a_next_row = (int)(old - 1);
                    l->a_scan_stack = at_old;
                    break;
                }
            }
        }
    }
    if (out_progress) *out_progress = progress;
    if (l->a_next_row >= line_count) {
        l->a_edit_min = INT_MAX;
        l->a_edit_max = -1;
    }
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

/* Scan one row from its saved start stack and publish the spans. The caller
 * owns the scan head: it may advance it with the returned end stack. */
static bool a_scan_row_publish(BrdDoc *doc, int row, uint32_t len,
                               uint32_t *out_end)
{
    BrdLex *l = doc->lex;
    uint32_t start = brd_doc_line(doc, row)->pad;
    if (start == 0xFFFF) return false;
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (lb.len != len || (len && !lb.ptr)) return false;
    uint8_t eol[2];
    int elen = a_vm_eol((BrdEol)brd_doc_line(doc, row)->eol, eol);
    if (!a_buf_ensure(l, len + (uint32_t)elen)) {
        l->a_oom = true;
        l->a_oom_retry = true;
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
                               a_doc_flags(doc, row),
                               (BrdLexVmSpan *)l->s.spans,
                               l->s.span_cap, &overflow, &end);
    if (n < 0) {
        l->a_oom = true;
        l->a_oom_retry = false;
        return false;
    }
    if (overflow) {
        need = len * 6u + 64u;
        if (!lexs_ensure_cap(&l->s, need)) return false;
        overflow = false;
        n = brd_lex_vm_scan_row(l->a_vm, l->a_st, start, l->a_buf,
                               len + (uint32_t)elen, len,
                               a_doc_flags(doc, row),
                               (BrdLexVmSpan *)l->s.spans,
                               l->s.span_cap, &overflow, &end);
        if (n < 0 || overflow) return false;
    }
    l->s.span_count = (uint32_t)n;
    a_span_store_put(l, doc, row, l->s.spans, (uint32_t)n);
    if (out_end) *out_end = end;
    return true;
}

static bool lexa_line_spans_impl(BrdDoc *doc, int row, uint32_t len,
                                 const BrdLexSpan **out, BrdLexTier *tier)
{
    BrdLex *l = doc->lex;
    if (!l || !l->a_vm || !l->a_st || l->a_oom) return false;
    if (len > BRD_LEX_LINE_MAX) return false;
    a_version_guard(doc);

    if ((uint32_t)row >= doc->lex_valid_to) {
        /* The exact API replays the rows above a requested one, within a
         * small window. Painting never comes here: the view API reads
         * published spans and falls back to tier B. */
        if ((uint32_t)row - doc->lex_valid_to >= BRD_LEX_ONDEMAND_ROWS)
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
    {
        const BrdLexSpan *cached = NULL;
        uint32_t cached_n = 0;
        if (a_span_store_get(l, doc, row, &cached, &cached_n)) {
            if (cached_n && !lexs_ensure_cap(&l->s, cached_n)) return false;
            if (cached_n)
                memcpy(l->s.spans, cached,
                       (size_t)cached_n * sizeof(*cached));
            l->s.span_count = cached_n;
            lexs_build_kind_map(&l->s, l->s.spans, cached_n, 0, len);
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
    }
    uint32_t end = 0;
    if (!a_scan_row_publish(doc, row, len, &end)) return false;
    int n = (int)l->s.span_count;
    if (row == l->a_next_row) {
        int line_count = doc->line_count;
        if (row + 1 < line_count)
            brd_doc_line(doc, row + 1)->pad = (uint16_t)end;
        l->a_next_row = row + 1;
        l->a_scan_stack = end;
        uint32_t nv = (uint32_t)(row + 2 <= line_count ? row + 2
                                                        : line_count);
        /* The row's span generation already tells the render caches that
         * it changed; bumping lex_gen here invalidated tier-B and bracket
         * caches for a mere watermark extension (the bracket path reaches
         * this block through the convergence seam). */
        if (doc->lex_valid_to < nv) doc->lex_valid_to = nv;
    }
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
    return lexa_line_spans_impl(doc, row, len, out, tier);
}

bool lexa_line_spans_view(BrdDoc *doc, int row, uint32_t len,
                          const BrdLexSpan **out, BrdLexTier *tier)
{
    if (out) *out = NULL;
    if (tier) *tier = BRD_LEX_TIER_NONE;
    BrdLex *l = doc ? doc->lex : NULL;
    if (!l || !l->a_vm || !l->a_st || l->a_oom) return false;
    if (row < 0 || row >= doc->line_count) return false;
    if (len > BRD_LEX_LINE_MAX) return false;

    const BrdLexSpan *spans = NULL;
    uint32_t count = 0;
    bool old = false;
    if (!a_span_store_get_view(l, doc, row, &spans, &count, NULL, &old))
        return false;
    /* Confirmed rows are served only above the watermark; stale-below-edit
     * rows are below it by definition and keep their previous spans. */
    if (!old && (uint32_t)row >= doc->lex_valid_to) return false;
    l->s.span_count = count;
    if (out) *out = spans;
    if (tier) *tier = BRD_LEX_TIER_A;
    return true;
}

int lexa_republish_rows(BrdDoc *doc, int first, int last, int max_rows)
{
    BrdLex *l = doc ? doc->lex : NULL;
    if (!l || !l->a_vm || !l->a_st || l->a_oom) return 0;
    a_version_guard(doc);
    if (max_rows < 1) max_rows = 1;
    if (first < 0) first = 0;
    if (last >= doc->line_count) last = doc->line_count - 1;
    int count = 0;
    for (int row = first; row <= last && count < max_rows; row++) {
        if ((uint32_t)row >= doc->lex_valid_to) break;
        /* Rows at or below the scan head are not ours: the head republishes
         * them, and below an edit their saved start stack is still stale. */
        if (row >= l->a_next_row) continue;
        uint32_t len = brd_doc_line_len(doc, row);
        if (len > BRD_LEX_LINE_MAX) continue;
        const BrdLexSpan *spans = NULL;
        uint32_t n = 0;
        if (a_span_store_get(l, doc, row, &spans, &n)) continue;
        if (a_scan_row_publish(doc, row, len, NULL)) count++;
    }
    if (count) doc->lex_gen++;
    return count;
}

