#include "brd_lex_internal.h"
#include "brd_lex_a.h"
#include "brd_lex_vm.h"
#include "brd_lex_tables.h"
#include <stdlib.h>

extern const BrdLexTable *const brd_lex_tables[BRD_LANG_COUNT];

/*
 * brd_lex.c — highlighter facade: attachment policy, line dispatch between
 * the tiers, and the public span-kind lookups. The tiers live in
 * brd_lex_a.c / brd_lex_b.c / brd_lex_scan_b.c; the shared span output is
 * brd_lex_spans.c.
 */

static uint32_t g_lex_doc_max = BRD_LEX_DOC_MAX;

static void reset_states(BrdLex *l, uint32_t version)
{
    lexb_reset(&l->b, version);
    lexs_reset(&l->s);
}

static void a_disable(BrdDoc *doc, BrdLexAttachResult reason)
{
    if (!doc) return;
    brd_lex_free(doc->lex);
    doc->lex = NULL;
    for (int r = 0; r < doc->line_count; r++)
        brd_doc_line(doc, r)->pad = 0;
    lexa_reset_watermark(doc);
    doc->lex_off = (uint8_t)reason;
    doc->lex_gen++;
}

static bool doc_over_cap(BrdDoc *doc)
{
    if (!doc || !doc->lex) return false;
    if ((uint64_t)doc->text_bytes + BRD_LEX_DOC_SLACK > (uint64_t)g_lex_doc_max)
        return brd_doc_text_bytes(doc) > (uint64_t)g_lex_doc_max;
    return false;
}

void brd_lex_note_content_change_range(BrdDoc *doc, int min_row, int max_row)
{
    if (!doc) return;
    if (doc_over_cap(doc)) {
        a_disable(doc, BRD_LEX_ATTACH_TOO_LARGE);
        return;
    }
    if (min_row < 0) min_row = 0;
    if (max_row < min_row) max_row = min_row;

    BrdLex *l = doc->lex;
    if (l && l->a_oom_retry) {
        l->a_oom = false;
        l->a_oom_retry = false;
    }
    uint32_t old = doc->lex_valid_to;
    if (l) lexa_spans_cache_note_edit(l, doc->content_version, doc->line_count,
                                      min_row, max_row);
    if (l && l->a_vm && (uint32_t)min_row < old) {
        uint32_t ss = 0;
        if (min_row > 0) ss = brd_doc_line(doc, min_row)->pad;
        if (ss == 0xFFFF) {
            ss = 0;
            old = 0;
        }
        l->a_scan_stack = ss;
        l->a_next_row = min_row;
        l->a_old_valid_to = old;
        l->a_converge_max = max_row;
        l->a_converge = !l->a_oom && old > 0
                     && doc->line_count == (int)l->a_pad_rows;
        doc->lex_valid_to = (uint32_t)min_row;
    } else if (l && l->a_converge
               && (uint32_t)min_row < l->a_old_valid_to) {
        /* An edit below the scan head is not covered by the armed replay:
         * the saved watermark predates it, so its rows must be rescanned. */
        l->a_old_valid_to = (uint32_t)min_row;
    }
    if ((uint32_t)min_row < doc->lex_valid_to)
        doc->lex_valid_to = (uint32_t)min_row;
    doc->lex_scan_active = false;
    doc->lex_scan_row = (int)doc->lex_valid_to;
    doc->lex_scan_version = doc->content_version;
}

void brd_lex_note_content_change(BrdDoc *doc, int min_row)
{
    brd_lex_note_content_change_range(doc, min_row, min_row);
}

bool brd_lex_doc_cap_check(BrdDoc *doc)
{
    if (!doc || !doc->lex) return true;
    if (brd_doc_text_bytes(doc) <= (uint64_t)g_lex_doc_max) return true;
    a_disable(doc, BRD_LEX_ATTACH_TOO_LARGE);
    return false;
}

BrdLexAttachResult brd_lex_off_reason(const BrdDoc *doc)
{
    return doc ? (BrdLexAttachResult)doc->lex_off : BRD_LEX_ATTACH_OK;
}

void brd_lex_debug_set_doc_max(uint32_t bytes)
{
    g_lex_doc_max = bytes ? bytes : BRD_LEX_DOC_MAX;
}

void brd_lex_debug_set_cap_limit(BrdDoc *doc, uint32_t limit)
{
#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
    if (doc && doc->lex && doc->lex->a_vm)
        brd_lex_vm_debug_set_cap_limit(doc->lex->a_vm, limit);
#else
    (void)doc;
    (void)limit;
#endif
}

BrdLexAttachResult brd_lex_attach_ex(BrdDoc *doc, BrdLang lang)
{
    if (!doc) return BRD_LEX_ATTACH_NO_TABLE;
    doc->lex_gen++;

    if (lang == BRD_LANG_NONE) {
        brd_lex_free(doc->lex);
        doc->lex = NULL;
        lexa_reset_watermark(doc);
        doc->lex_off = BRD_LEX_ATTACH_OK;
        return BRD_LEX_ATTACH_OK;
    }
    if (lang >= BRD_LANG_COUNT) return BRD_LEX_ATTACH_NO_TABLE;
    const BrdLexTable *table = brd_lex_tables[lang];
    if (!table) return BRD_LEX_ATTACH_NO_TABLE;

    if (brd_doc_text_bytes(doc) > (uint64_t)g_lex_doc_max) {
        a_disable(doc, BRD_LEX_ATTACH_TOO_LARGE);
        return BRD_LEX_ATTACH_TOO_LARGE;
    }

    BrdLex *l = doc->lex;
    if (!l) {
        l = (BrdLex *)calloc(1, sizeof(*l));
        if (!l) return BRD_LEX_ATTACH_OOM;
        doc->lex = l;
    }
    lexa_release(l);
    l->lang = lang;
    l->table = table;
    l->a_note_lines = doc->line_count;
    reset_states(l, doc->content_version);
    lexa_reset_watermark(doc);
    doc->lex_off = BRD_LEX_ATTACH_OK;

    l->a_g = brd_lex_vm_grammar(lang);
    if (l->a_g) {
        l->a_vm = brd_lex_vm_new(l->a_g);
        l->a_st = brd_lex_vm_stacks_new(l->a_g);
        if (!l->a_vm || !l->a_st) {
            lexa_release(l);
            l->a_oom = true;
        }
    }
    bool a_on = l->a_g && !l->a_oom;
    for (int r = 0; r < doc->line_count; r++)
        brd_doc_line(doc, r)->pad = a_on ? 0xFFFF : 0;
    if (a_on) {
        if (doc->line_count > 0) brd_doc_line(doc, 0)->pad = 0;
        doc->lex_valid_to = 1;
        l->a_scan_stack = 0;
        l->a_next_row = 0;
        l->a_old_valid_to = 1;
        l->a_pad_rows = (uint32_t)doc->line_count;
    }
    return BRD_LEX_ATTACH_OK;
}

bool brd_lex_attach(BrdDoc *doc, BrdLang lang)
{
    return brd_lex_attach_ex(doc, lang) == BRD_LEX_ATTACH_OK;
}

void brd_lex_detach(BrdDoc *doc)
{
    if (!doc) return;
    doc->lex_gen++;
    brd_lex_free(doc->lex);
    doc->lex = NULL;
    doc->lex_off = BRD_LEX_ATTACH_OK;
    lexa_reset_watermark(doc);
}

void brd_lex_free(BrdLex *lex)
{
    if (!lex) return;
    lexa_release(lex);
    lexb_free(&lex->b);
    lexs_free(&lex->s);
    free(lex);
}

uint32_t brd_lex_gen(const BrdDoc *doc)
{
    return doc ? doc->lex_gen : 0;
}

uint32_t brd_lex_debug_slice_replay(const BrdDoc *doc)
{
    return doc && doc->lex ? lexb_debug_replay(&doc->lex->b) : 0;
}

BrdLang brd_lex_lang(const BrdDoc *doc)
{
    return doc && doc->lex ? doc->lex->lang : BRD_LANG_NONE;
}

uint32_t brd_lex_state_id(const BrdDoc *doc)
{
    if (!doc || !doc->lex) return 0;
    return (uint32_t)doc->lex->lang + 1u;
}

/* ── tier-A watermark and scan ────────────────────────────────────────── */


/* A mutation that bypassed brd_doc_touch_content() leaves the scan
 * snapshot describing an older content_version. Resume from the trusted
 * watermark instead of trusting a_next_row/a_scan_stack (O4 guard). */
int brd_lex_line(BrdDoc *doc, int row, uint32_t start, uint32_t end,
                 const BrdLexSpan **out, BrdLexTier *tier)
{
    if (out) *out = NULL;
    if (tier) *tier = BRD_LEX_TIER_NONE;
    if (!doc || !doc->lex || !doc->lex->table) return 0;
    if (row < 0 || row >= doc->line_count) return 0;

    uint32_t len = brd_doc_line_len(doc, row);
    if (start > len) start = len;
    if (end > len) end = len;
    if (start > end) start = end;

    int whole = start == 0 && end == len;
    if (whole && lexa_line_spans(doc, row, len, out, tier))
        return (int)doc->lex->s.span_count;
    return lexb_line_spans(doc, &doc->lex->b, doc->lex->table, &doc->lex->s, row, start, end, out, tier);
}

/* Painting path: authoritative rows stay tier A, rows past the watermark
 * come back as tier B without scanning.  brd_lex_line() may replay the rows
 * above a requested one; doing that from a row walk cascades into a
 * synchronous catch-up (Page Down froze for hundreds of ms). */
int brd_lex_line_view(BrdDoc *doc, int row, uint32_t start, uint32_t end,
                      const BrdLexSpan **out, BrdLexTier *tier)
{
    if (out) *out = NULL;
    if (tier) *tier = BRD_LEX_TIER_NONE;
    if (!doc || !doc->lex || !doc->lex->table) return 0;
    if (row < 0 || row >= doc->line_count) return 0;

    uint32_t len = brd_doc_line_len(doc, row);
    if (start > len) start = len;
    if (end > len) end = len;
    if (start > end) start = end;

    int whole = start == 0 && end == len;
    if (whole && lexa_line_spans_view(doc, row, len, out, tier))
        return (int)doc->lex->s.span_count;
    return lexb_line_spans(doc, &doc->lex->b, doc->lex->table, &doc->lex->s, row, start, end, out, tier);
}

bool brd_lex_row_spans_ready(const BrdDoc *doc, int row)
{
    return doc && doc->lex ? lexa_row_spans_ready(doc, row) : false;
}

uint32_t brd_lex_row_span_gen(const BrdDoc *doc, int row)
{
    return doc && doc->lex ? lexa_row_span_gen(doc, row) : 0;
}

void brd_lex_pin_rows(BrdDoc *doc, int first, int last)
{
    if (doc) lexa_pin_rows(doc, first, last);
}

void brd_lex_pin_rows_for(BrdDoc *doc, uintptr_t owner, int first, int last)
{
    if (doc) lexa_pin_rows_for(doc, owner, first, last);
}

void brd_lex_pin_clear(BrdDoc *doc, uintptr_t owner)
{
    if (doc) lexa_pin_clear(doc, owner);
}

int brd_lex_republish_rows(BrdDoc *doc, int first, int last, int max_rows)
{
    if (!doc || !doc->lex || !doc->lex->table) return 0;
    return lexa_republish_rows(doc, first, last, max_rows);
}

bool brd_lex_span_kind_at(BrdDoc *doc, int row, uint32_t col, uint8_t *kind)
{
    if (kind) *kind = BRD_LEX_K_PLAIN;
    if (!doc || !doc->lex || !doc->lex->table) return false;
    if (row < 0 || row >= doc->line_count) return false;
    if ((uint32_t)row >= doc->lex_valid_to) return false;
    uint32_t len = brd_doc_line_len(doc, row);
    if (col > len) return false;

    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    if (!lexa_line_spans(doc, row, len, &spans, &tier)
        || tier != BRD_LEX_TIER_A)
        return false;
    if (lexs_kind_map_at(&doc->lex->s, col, kind)) return true;
    return lexs_span_kind_in(spans, (int)doc->lex->s.span_count, col, kind);
}

bool brd_lex_span_kind_best(BrdDoc *doc, int row, uint32_t col, uint8_t *kind)
{
    if (brd_lex_span_kind_at(doc, row, col, kind)) return true;
    if (kind) *kind = BRD_LEX_K_PLAIN;
    if (!doc || !doc->lex || !doc->lex->table) return false;
    if (row < 0 || row >= doc->line_count) return false;
    uint32_t len = brd_doc_line_len(doc, row);
    if (col > len) return false;

    const BrdLexSpan *spans = NULL;
    BrdLexTier tier = BRD_LEX_TIER_NONE;
    /* A mega-line is classified in 32 KB blocks around the query: the
     * bracket filter walks it byte by byte, so each block is seeded from
     * the checkpoint grid once and then served from the span cache. */
    uint32_t start = 0, end = len;
    if (len > BRD_LEX_LINE_MAX) {
        start = (col / BRD_LEX_LINE_MAX) * BRD_LEX_LINE_MAX;
        end = start + BRD_LEX_LINE_MAX;
        if (end > len) end = len;
    }
    if (lexb_line_spans(doc, &doc->lex->b, doc->lex->table, &doc->lex->s, row, start, end, &spans, &tier) == 0 && !spans)
        return false;
    if (lexs_kind_map_at(&doc->lex->s, col, kind)) return true;
    return lexs_span_kind_in(spans, (int)doc->lex->s.span_count, col, kind);
}
