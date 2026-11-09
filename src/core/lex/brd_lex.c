#include "brd_lex.h"
#include "brd_lex_scan_b.h"
#include "brd_lex_vm.h"
#include "brd_lex_tables.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

extern const BrdLexTable *const brd_lex_tables[BRD_LANG_COUNT];

/*
 * brd_lex.c — highlighter facade. The tier-B byte scanner lives in
 * brd_lex_scan_b.c; this file owns cross-row state, slice checkpoints,
 * the span cache/kind map, tier-A integration and the public API.
 */

static uint32_t g_lex_doc_max = BRD_LEX_DOC_MAX;

/* Spacing of the grid checkpoints inside a line: a backward jump replays
 * at most this many bytes before the window. */
#define SLICE_CKPT_STEP 65536u

/* State of the line at `pos`: a scanner checkpoint. It depends on the
 * line content and the table only, so lex_gen (tier-A progress) does not
 * invalidate it; attach/version resets do. */
typedef struct {
    uint32_t pos;
    uint16_t st;
    uint8_t  quote;
    uint8_t  esc;
    uint8_t  skip;      /* s[pos] pairs with s[pos - 1] */
    uint8_t  comment;
} SliceSeed;

struct BrdLex {
    BrdLang             lang;
    const BrdLexTable  *table;
    uint16_t           *state;
    uint32_t            state_cap;
    uint32_t            state_valid_to;
    uint32_t            state_version;
    uint32_t            cache_row;
    uint32_t            cache_start;
    uint32_t            cache_end;
    uint32_t            cache_version;
    uint32_t            cache_gen;
    BrdLexSpan         *spans;
    uint32_t            span_count;
    uint32_t            span_cap;
    /* First-covering-span lookup for the last computed row: a byte -> kind
     * map built with the spans, so per-position queries are O(1). */
    uint8_t            *kind_map;
    uint32_t            kind_map_cap;
    uint32_t            kind_map_start;
    uint32_t            kind_map_len;
    /* Slice scan: the last explored position plus a grid checkpoint every
     * SLICE_CKPT_STEP bytes of the same line, so both directions are
     * bounded. All entries are for slice_row/slice_version. */
    int                 seed_valid;
    SliceSeed           seed;
    SliceSeed          *ckpts;
    uint32_t            ckpt_count;
    uint32_t            ckpt_cap;
    uint32_t            slice_row;
    uint32_t            slice_version;
    uint32_t            dbg_replay;
    uint8_t             cache_tier;
    const BrdLexVmGrammar *a_g;
    BrdLexVm          *a_vm;
    BrdLexVmStacks      *a_st;
    uint32_t            a_scan_stack;
    uint32_t            a_old_valid_to;
    int                 a_next_row;
    int                 a_converge_max;
    bool                a_converge;
    uint32_t            a_pad_rows;
    uint8_t            *a_buf;
    uint32_t            a_buf_cap;
    bool                a_oom;
};


static void build_kind_map(BrdLex *l, const BrdLexSpan *spans, uint32_t count,
                           uint32_t start, uint32_t end);

static bool ensure_state_cap(BrdLex *l, uint32_t need)
{
    if (need <= l->state_cap) return true;
    uint32_t cap = l->state_cap ? l->state_cap : 64;
    while (cap < need) {
        if (cap > UINT32_MAX / 2u) {
            cap = need;
            break;
        }
        cap *= 2u;
    }
    uint16_t *p = (uint16_t *)realloc(l->state,
                                      (size_t)cap * sizeof(*p));
    if (!p) return false;
    memset(p + l->state_cap, 0,
           (size_t)(cap - l->state_cap) * sizeof(*p));
    l->state = p;
    l->state_cap = cap;
    return true;
}

static bool ensure_span_cap(BrdLex *l, uint32_t need)
{
    if (need <= l->span_cap) return true;
    uint32_t cap = l->span_cap ? l->span_cap : 64;
    while (cap < need) {
        if (cap > UINT32_MAX / 2u) {
            cap = need;
            break;
        }
        cap *= 2u;
    }
    BrdLexSpan *p = (BrdLexSpan *)realloc(l->spans,
                                          (size_t)cap * sizeof(*p));
    if (!p) return false;
    l->spans = p;
    l->span_cap = cap;
    return true;
}

static void reset_states(BrdLex *l, uint32_t version)
{
    l->state_version = version;
    l->state_valid_to = 0;
    l->cache_row = UINT32_MAX;
    l->cache_version = 0;
    l->cache_gen = 0;
    l->cache_tier = 0;
    l->span_count = 0;
    l->seed_valid = 0;
    l->ckpt_count = 0;
}

static bool ensure_states(BrdDoc *doc, int row)
{
    BrdLex *l = doc->lex;
    if (l->state_version != doc->content_version)
        reset_states(l, doc->content_version);

    uint32_t need = (uint32_t)doc->line_count + 1u;
    if (!ensure_state_cap(l, need)) return false;
    if (l->state_valid_to == 0) {
        l->state[0] = 0;
        l->state_valid_to = 1;
    }

    uint32_t r = (uint32_t)row;
    if (r > l->state_valid_to
        && r - l->state_valid_to > BRD_LEX_STATE_SCAN_MAX) {
        l->state[r] = 0;
        l->state_valid_to = r + 1u;
        return true;
    }

    while (l->state_valid_to <= r) {
        uint32_t at = l->state_valid_to - 1u;
        BrdLineBytes lb = brd_doc_line_bytes(doc, (int)at);
        uint16_t st = l->state[at];
        EmitCtx e = { NULL, 0, 0, 0, 0 };
        scan_line(l->table, &st, lb.ptr, (int)lb.len, &e);
        l->state[at + 1u] = st;
        l->state_valid_to = at + 2u;
    }
    return true;
}

static void a_release(BrdLex *l)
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

static int a_eol_bytes(BrdEol e, uint8_t out[2])
{
    switch (e) {
    case BRD_EOL_LF:
        out[0] = '\n';
        return 1;
    case BRD_EOL_CR:
        out[0] = '\r';
        return 1;
    case BRD_EOL_CRLF:
        out[0] = '\r';
        out[1] = '\n';
        return 2;
    default:
        return 0;
    }
}

static void reset_doc_watermark(BrdDoc *doc)
{
    doc->lex_valid_to = 0;
    doc->lex_scan_active = false;
    doc->lex_scan_row = 0;
    doc->lex_scan_version = doc->content_version;
}

static void a_disable(BrdDoc *doc, BrdLexAttachResult reason)
{
    if (!doc) return;
    brd_lex_free(doc->lex);
    doc->lex = NULL;
    for (int r = 0; r < doc->line_count; r++)
        brd_doc_line(doc, r)->pad = 0;
    reset_doc_watermark(doc);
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
        reset_doc_watermark(doc);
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
    a_release(l);
    l->lang = lang;
    l->table = table;
    reset_states(l, doc->content_version);
    reset_doc_watermark(doc);
    doc->lex_off = BRD_LEX_ATTACH_OK;

    l->a_g = brd_lex_vm_grammar(lang);
    if (l->a_g) {
        l->a_vm = brd_lex_vm_new(l->a_g);
        l->a_st = brd_lex_vm_stacks_new(l->a_g);
        if (!l->a_vm || !l->a_st) {
            a_release(l);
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
    reset_doc_watermark(doc);
}

void brd_lex_free(BrdLex *lex)
{
    if (!lex) return;
    a_release(lex);
    free(lex->state);
    free(lex->spans);
    free(lex->kind_map);
    free(lex->ckpts);
    free(lex);
}

uint32_t brd_lex_gen(const BrdDoc *doc)
{
    return doc ? doc->lex_gen : 0;
}

uint32_t brd_lex_debug_slice_replay(const BrdDoc *doc)
{
    return doc && doc->lex ? doc->lex->dbg_replay : 0;
}

BrdLang brd_lex_lang(const BrdDoc *doc)
{
    return doc && doc->lex ? doc->lex->lang : BRD_LANG_NONE;
}

/* ── tier-A watermark and scan ────────────────────────────────────────── */

#define BRD_LEX_VM_RESCAN_ROWS 1024

/* A mutation that bypassed brd_doc_touch_content() leaves the scan
 * snapshot describing an older content_version. Resume from the trusted
 * watermark instead of trusting a_next_row/a_scan_stack (O4 guard). */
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
    uint32_t old = doc->lex_valid_to;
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
        int elen = a_eol_bytes((BrdEol)brd_doc_line(doc, row)->eol, eol);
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
    return l->cache_version == doc->content_version
        && l->cache_gen == doc->lex_gen
        && l->cache_row == (uint32_t)row
        && l->cache_start == 0
        && l->cache_end == len
        && l->cache_tier == BRD_LEX_TIER_A;
}

static bool a_line_spans(BrdDoc *doc, int row, uint32_t len,
                         const BrdLexSpan **out, BrdLexTier *tier)
{
    BrdLex *l = doc->lex;
    if (!l || !l->a_vm || !l->a_st || l->a_oom) return false;
    if (len > BRD_LEX_LINE_MAX) return false;
    a_version_guard(doc);

    if ((uint32_t)row >= doc->lex_valid_to) {
        bool progress = false;
        a_scan_rows(doc, row, UINT32_MAX, BRD_LEX_VM_RESCAN_ROWS, &progress);
        if (progress) {
            doc->lex_gen++;
            l->a_pad_rows = (uint32_t)doc->line_count;
        }
        if ((uint32_t)row >= doc->lex_valid_to) return false;
    }
    if (a_cache_hit(l, doc, row, len)) {
        if (out) *out = l->spans;
        if (tier) *tier = BRD_LEX_TIER_A;
        return true;
    }
    uint32_t start = brd_doc_line(doc, row)->pad;
    if (start == 0xFFFF) return false;
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (lb.len != len || (len && !lb.ptr)) return false;
    uint8_t eol[2];
    int elen = a_eol_bytes((BrdEol)brd_doc_line(doc, row)->eol, eol);
    if (!a_buf_ensure(l, len + (uint32_t)elen)) {
        l->a_oom = true;
        return false;
    }
    if (len) memcpy(l->a_buf, lb.ptr, len);
    if (elen) memcpy(l->a_buf + len, eol, (size_t)elen);

    uint32_t need = len * 3u + 32u;
    if (!ensure_span_cap(l, need)) return false;
    bool overflow = false;
    uint32_t end = 0;
    int n = brd_lex_vm_scan_row(l->a_vm, l->a_st, start, l->a_buf,
                               len + (uint32_t)elen, len,
                               (BrdLexVmSpan *)l->spans,
                               l->span_cap, &overflow, &end);
    if (n < 0) return false;
    if (overflow) {
        need = len * 6u + 64u;
        if (!ensure_span_cap(l, need)) return false;
        overflow = false;
        n = brd_lex_vm_scan_row(l->a_vm, l->a_st, start, l->a_buf,
                               len + (uint32_t)elen, len,
                               (BrdLexVmSpan *)l->spans,
                               l->span_cap, &overflow, &end);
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
    l->span_count = (uint32_t)n;
    build_kind_map(l, l->spans, (uint32_t)n, 0, len);
    l->cache_row = (uint32_t)row;
    l->cache_start = 0;
    l->cache_end = len;
    l->cache_version = doc->content_version;
    l->cache_gen = doc->lex_gen;
    l->cache_tier = BRD_LEX_TIER_A;
    if (out) *out = l->spans;
    if (tier) *tier = BRD_LEX_TIER_A;
    return true;
}

static bool ckpt_reserve(BrdLex *l)
{
    if (l->ckpt_count < l->ckpt_cap) return true;
    uint32_t cap = l->ckpt_cap ? l->ckpt_cap * 2u : 16u;
    SliceSeed *p = (SliceSeed *)realloc(l->ckpts,
                                        (size_t)cap * sizeof(*p));
    if (!p) return false;
    l->ckpts = p;
    l->ckpt_cap = cap;
    return true;
}

/* Grid checkpoints only arrive in increasing order: a replay from an
 * earlier one re-visits positions that are already present. */
static void ckpt_push(BrdLex *l, uint32_t pos, const SliceSeed *s)
{
    if (l->ckpt_count > 0 && pos <= l->ckpts[l->ckpt_count - 1u].pos)
        return;
    if (!ckpt_reserve(l)) return;
    l->ckpts[l->ckpt_count] = *s;
    l->ckpts[l->ckpt_count].pos = pos;
    l->ckpt_count++;
}

static int ckpt_find(const BrdLex *l, uint32_t start)
{
    int best = -1;
    for (uint32_t i = 0; i < l->ckpt_count; i++) {
        if (l->ckpts[i].pos > start) break;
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
static void slice_seed(BrdLex *l, BrdDoc *doc, int row, const uint8_t *s,
                       uint32_t start, uint32_t len, SliceSeed *seed)
{
    uint32_t pos = 0;
    SliceSeed out = { 0, 0, 0, 0, 0, 0 };

    if (row >= 0 && (uint32_t)row < l->state_valid_to && l->state
        && l->state_version == doc->content_version)
        out.st = l->state[row];

    if (l->slice_version != doc->content_version
        || l->slice_row != (uint32_t)row) {
        l->seed_valid = 0;
        l->ckpt_count = 0;
    }
    l->slice_row = (uint32_t)row;
    l->slice_version = doc->content_version;

    int best = -1;
    if (l->seed_valid && l->seed.pos <= start) {
        out = l->seed;
        best = (int)l->seed.pos;
    }
    int gi = ckpt_find(l, start);
    if (gi >= 0 && (int)l->ckpts[gi].pos > best) {
        out = l->ckpts[gi];
        best = (int)l->ckpts[gi].pos;
    }
    if (best < 0) {
        out = (SliceSeed){ 0, 0, 0, 0, 0, 0 };
        if (row >= 0 && (uint32_t)row < l->state_valid_to && l->state
            && l->state_version == doc->content_version)
            out.st = l->state[row];
    }
    pos = best < 0 ? 0u : (uint32_t)best;
    l->dbg_replay = start - pos;

    while (pos < start && !out.comment) {
        if (pos % SLICE_CKPT_STEP == 0)
            ckpt_push(l, pos, &out);
        uint32_t bound = (pos / SLICE_CKPT_STEP + 1u) * SLICE_CKPT_STEP;
        if (bound > start) bound = start;

        if (out.st & LS_MLSTR) {
            if (l->table->mode == BRD_LEX_MODE_PS) {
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
        EmitCtx ctx = { NULL, 0, 0, pos, 0 };
        scan_line(l->table, &out.st, s + pos, (int)(bound - pos), &ctx);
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
    l->seed = out;
    l->seed_valid = 1;
}

static int line_spans_b(BrdDoc *doc, int row, uint32_t start, uint32_t end,
                        const BrdLexSpan **out, BrdLexTier *tier)
{
    BrdLex *l = doc->lex;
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
    /* A slice seeds its row-start state from the previous rows as well;
     * refresh it for this version before the line bytes are borrowed. */
    if (!ensure_states(doc, row)) return 0;

    if (l->cache_version == doc->content_version
        && l->cache_gen == doc->lex_gen
        && l->cache_tier == BRD_LEX_TIER_B
        && l->cache_row == (uint32_t)row
        && l->cache_start == start && l->cache_end == end) {
        if (out) *out = l->spans;
        if (tier) *tier = BRD_LEX_TIER_B;
        return (int)l->span_count;
    }
    if (!ensure_span_cap(l, slen + 1u)) return 0;

    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (lb.len != len) return 0;

    EmitCtx e = { l->spans, l->span_cap, 0, start, 0 };
    uint16_t st = l->state[row];
    uint32_t scan_from = start;
    if (slen > 0) {
        if (!lb.ptr) return 0;
        if (!whole) {
            SliceSeed seed;
            slice_seed(l, doc, row, lb.ptr, start, len, &seed);
            st = seed.st;
            if (seed.st & LS_MLSTR) {
                uint8_t q = (seed.st & LS_MLDQ) ? '"' : '\'';
                if (l->table->mode == BRD_LEX_MODE_PS) {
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
        if (scan_from < end) {
            EmitCtx tail = { l->spans + e.count, e.cap - e.count, 0,
                             scan_from, 0 };
            scan_line(l->table, &st, lb.ptr + scan_from,
                      (int)(end - scan_from), &tail);
            e.count += tail.count;
            if (tail.overflow) e.overflow = 1;
        }
    }

    if (whole) {
        if ((uint32_t)row + 1u < l->state_cap)
            l->state[row + 1u] = st;
        if (l->state_valid_to < (uint32_t)row + 2u)
            l->state_valid_to = (uint32_t)row + 2u;
    }

    l->span_count = e.count;
    build_kind_map(l, l->spans, e.count, start, end);
    l->cache_row = (uint32_t)row;
    l->cache_start = start;
    l->cache_end = end;
    l->cache_version = doc->content_version;
    l->cache_gen = doc->lex_gen;
    l->cache_tier = BRD_LEX_TIER_B;

    if (out) *out = l->spans;
    if (tier) *tier = BRD_LEX_TIER_B;
    return (int)e.count;
}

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
    if (whole && a_line_spans(doc, row, len, out, tier))
        return (int)doc->lex->span_count;
    return line_spans_b(doc, row, start, end, out, tier);
}

static bool span_kind_in(const BrdLexSpan *spans, int count, uint32_t col,
                         uint8_t *kind)
{
    for (int i = 0; i < count; i++) {
        if (col >= spans[i].start && col < spans[i].end) {
            if (kind) *kind = spans[i].kind;
            return true;
        }
    }
    if (kind) *kind = BRD_LEX_K_PLAIN;
    return true;
}

/* The same first-covering-span answer as span_kind_in(), precomputed for
 * every byte of the last scanned row: the bracket search asks per byte. */
static void build_kind_map(BrdLex *l, const BrdLexSpan *spans, uint32_t count,
                           uint32_t start, uint32_t end)
{
    uint32_t len = end > start ? end - start : 0;
    l->kind_map_len = 0;
    if (len == 0) return;
    if (len > l->kind_map_cap) {
        uint8_t *p = (uint8_t *)realloc(l->kind_map, len);
        if (!p) return;
        l->kind_map = p;
        l->kind_map_cap = len;
    }
    memset(l->kind_map, 0xFF, len);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t s = spans[i].start;
        uint32_t e = spans[i].end;
        if (e <= start || s >= end) continue;
        if (s < start) s = start;
        if (e > end) e = end;
        for (uint32_t b = s; b < e; b++)
            if (l->kind_map[b - start] == 0xFF)
                l->kind_map[b - start] = spans[i].kind;
    }
    l->kind_map_start = start;
    l->kind_map_len = len;
}

static bool span_kind_map_at(const BrdLex *l, uint32_t col, uint8_t *kind)
{
    if (l->kind_map_len == 0) return false;
    uint8_t v = 0xFF;
    if (col >= l->kind_map_start && col - l->kind_map_start < l->kind_map_len)
        v = l->kind_map[col - l->kind_map_start];
    if (kind) *kind = v == 0xFF ? BRD_LEX_K_PLAIN : v;
    return true;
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
    if (!a_line_spans(doc, row, len, &spans, &tier)
        || tier != BRD_LEX_TIER_A)
        return false;
    if (span_kind_map_at(doc->lex, col, kind)) return true;
    return span_kind_in(spans, (int)doc->lex->span_count, col, kind);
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
    if (line_spans_b(doc, row, start, end, &spans, &tier) == 0 && !spans)
        return false;
    if (span_kind_map_at(doc->lex, col, kind)) return true;
    return span_kind_in(spans, (int)doc->lex->span_count, col, kind);
}
