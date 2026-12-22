#include "brd_diag_internal.h"
#include <stdlib.h>
#include <string.h>

static uint32_t ckpt_blocks(int line_count)
{
    return (uint32_t)(line_count / BRD_DIAG_CKPT_ROWS) + 2u;
}

static bool ckpt_ensure(BrdDiag *d, int line_count)
{
    uint32_t need = ckpt_blocks(line_count);
    if (need <= d->ckpt_cap) return true;
    uint32_t cap = d->ckpt_cap ? d->ckpt_cap * 2u : 8u;
    while (cap < need) cap *= 2u;
    DiagCkpt *n = (DiagCkpt *)realloc(d->ckpts, (size_t)cap * sizeof(*n));
    if (!n) return false;
    memset(n + d->ckpt_cap, 0, (size_t)(cap - d->ckpt_cap) * sizeof(*n));
    d->ckpts = n;
    d->ckpt_cap = cap;
    return true;
}

static void ckpt_store(BrdDiag *d, int row)
{
    if (d->ckpt_full || row < 0 || (row % BRD_DIAG_CKPT_ROWS) != 0) return;
    uint32_t bi = (uint32_t)row / BRD_DIAG_CKPT_ROWS;
    if (d->impl->state_clean && !d->impl->state_clean(d)) {
        if (bi < d->ckpt_cap) d->ckpts[bi].valid = 0;
        return;
    }
    if (!ckpt_ensure(d, d->doc->line_count)) {
        d->ckpt_full = true;
        return;
    }
    uint8_t blob[BRD_DIAG_CKPT_BLOB_MAX];
    uint16_t len = d->impl->state_save(d, blob);
    if (!len || len > BRD_DIAG_CKPT_BLOB_MAX) {
        /* The state cannot be represented in a blob: skip this
         * checkpoint but keep the later (small) ones. The old blob at
         * this index belongs to another prefix and must not survive. */
        if (bi < d->ckpt_cap) d->ckpts[bi].valid = 0;
        return;
    }
    DiagCkpt *c = &d->ckpts[bi];
    if (c->valid && c->len >= len) {
        memcpy(d->arena + c->off, blob, len);
        c->len = len;
        return;
    }
    if (d->arena_used + len > d->arena_cap) {
        uint32_t cap = d->arena_cap ? d->arena_cap * 2u : 4096u;
        while (cap < d->arena_used + len && cap < BRD_DIAG_ARENA_MAX)
            cap *= 2u;
        if (cap < d->arena_used + len) {
            d->ckpt_full = true;
            return;
        }
        uint8_t *n = (uint8_t *)realloc(d->arena, cap);
        if (!n) {
            d->ckpt_full = true;
            return;
        }
        d->arena = n;
        d->arena_cap = cap;
    }
    c->off = d->arena_used;
    c->len = len;
    c->valid = 1;
    memcpy(d->arena + d->arena_used, blob, len);
    d->arena_used += len;
}

static bool ckpt_get(const BrdDiag *d, int row, const uint8_t **blob,
                     uint16_t *len)
{
    if (row < 0 || (row % BRD_DIAG_CKPT_ROWS) != 0) return false;
    uint32_t bi = (uint32_t)row / BRD_DIAG_CKPT_ROWS;
    if (bi >= d->ckpt_cap) return false;
    const DiagCkpt *c = &d->ckpts[bi];
    if (!c->valid || !c->len) return false;
    *blob = d->arena + c->off;
    *len = c->len;
    return true;
}

static bool intra_ensure(BrdDiag *d, uint32_t need)
{
    if (need <= d->intra_cap) return true;
    uint32_t cap = d->intra_cap ? d->intra_cap * 2u : 8u;
    while (cap < need) cap *= 2u;
    DiagIntraCkpt *n = (DiagIntraCkpt *)realloc(d->intra,
                                                (size_t)cap * sizeof(*n));
    if (!n) return false;
    memset(n + d->intra_cap, 0, (size_t)(cap - d->intra_cap) * sizeof(*n));
    d->intra = n;
    d->intra_cap = cap;
    return true;
}

static void intra_clear(BrdDiag *d)
{
    for (uint32_t i = 0; i < d->intra_cap; i++) d->intra[i].valid = 0;
    d->intra_count = 0;
}

/* Parser state at `byte_off` within the row currently being scanned.
 * Entries are stored in ascending offset order and their blobs are
 * reused in the arena in place when the new snapshot fits. A missed
 * boundary (non-divisor byte budget) leaves a gap of invalid slots. */
static void intra_store(BrdDiag *d, uint32_t byte_off)
{
    if (d->ckpt_full || byte_off == 0) return;
    if ((int)d->intra_row != d->scan_row) {
        d->intra_row = (uint32_t)d->scan_row;
        intra_clear(d);
    }
    uint32_t idx = byte_off / BRD_DIAG_CKPT_BYTES;
    if (d->impl->state_clean && !d->impl->state_clean(d)) {
        if (idx < d->intra_cap) d->intra[idx].valid = 0;
        return;
    }
    if (idx < d->intra_count) return;
    if (!intra_ensure(d, idx + 1)) {
        d->ckpt_full = true;
        return;
    }
    uint8_t blob[BRD_DIAG_CKPT_BLOB_MAX];
    uint16_t len = d->impl->state_save(d, blob);
    if (!len || len > BRD_DIAG_CKPT_BLOB_MAX) {
        if (idx < d->intra_cap) d->intra[idx].valid = 0;
        return;
    }
    DiagIntraCkpt *c = &d->intra[idx];
    if (c->valid && c->len >= len) {
        memcpy(d->arena + c->off, blob, len);
    } else {
        if (d->arena_used + len > d->arena_cap) {
            uint32_t cap = d->arena_cap ? d->arena_cap * 2u : 4096u;
            while (cap < d->arena_used + len && cap < BRD_DIAG_ARENA_MAX)
                cap *= 2u;
            if (cap < d->arena_used + len) {
                d->ckpt_full = true;
                return;
            }
            uint8_t *n = (uint8_t *)realloc(d->arena, cap);
            if (!n) {
                d->ckpt_full = true;
                return;
            }
            d->arena = n;
            d->arena_cap = cap;
        }
        c->off = d->arena_used;
        memcpy(d->arena + d->arena_used, blob, len);
        d->arena_used += len;
    }
    c->byte_off = byte_off;
    c->len = len;
    c->valid = 1;
    d->intra_count = idx + 1;
}

/* Nearest snapshot at or before `col` for `row`; NULL when the kept
 * intra checkpoints describe another row or start past col. */
static const DiagIntraCkpt *intra_best(const BrdDiag *d, int row,
                                       uint32_t col)
{
    if ((int)d->intra_row != row) return NULL;
    const DiagIntraCkpt *best = NULL;
    for (uint32_t i = 0; i < d->intra_count; i++) {
        const DiagIntraCkpt *c = &d->intra[i];
        if (!c->valid || c->byte_off > col) continue;
        if (!best || c->byte_off > best->byte_off) best = c;
    }
    return best;
}

static bool span_reserve(BrdDiag *d, uint32_t need)
{
    if (need <= d->cap) return true;
    uint32_t cap = d->cap ? d->cap * 2u : 64u;
    while (cap < need) cap *= 2u;
    BrdDiagSpan *n = (BrdDiagSpan *)realloc(d->spans,
                                            (size_t)cap * sizeof(*n));
    if (!n) {
        d->failed = true;
        return false;
    }
    d->spans = n;
    d->cap = cap;
    return true;
}

/* Adjacent same-code spans on one row report one problem per glyph run:
 * a multi-byte UTF-8 character feeding a per-byte state machine must not
 * inflate the counter with one error per byte. */
static bool span_adjacent(const BrdDiagSpan *p, const BrdDiagSpan *c)
{
    return p->row == c->row && p->code == c->code
        && p->severity == c->severity && p->flags == c->flags
        && p->end >= c->start;
}

static bool span_insert(BrdDiag *d, const BrdDiagSpan *in)
{
    if (!d || d->failed || d->truncated) return false;
    if (d->limit && d->count >= d->limit) {
        d->truncated = true;
        return false;
    }
    if (!span_reserve(d, d->count + 1)) return false;
    uint32_t pos = d->count;
    while (pos > 0) {
        const BrdDiagSpan *p = &d->spans[pos - 1];
        if (p->row < in->row || (p->row == in->row && p->start <= in->start))
            break;
        pos--;
    }
    if (pos > 0 && span_adjacent(&d->spans[pos - 1], in)) {
        BrdDiagSpan *p = &d->spans[pos - 1];
        if (in->end > p->end) p->end = in->end;
        return true;
    }
    if (pos < d->count)
        memmove(&d->spans[pos + 1], &d->spans[pos],
                (size_t)(d->count - pos) * sizeof(*d->spans));
    d->spans[pos] = *in;
    d->count++;
    return true;
}

void brd_diag_add_ex_sev(BrdDiag *d, uint32_t row, uint32_t start,
                         uint32_t end, uint16_t code, uint8_t flags,
                         uint8_t severity)
{
    BrdDiagSpan s;
    s.row = row;
    s.start = start;
    s.end = end < start ? start : end;
    s.code = code;
    s.severity = severity;
    s.flags = flags;
    span_insert(d, &s);
}

void brd_diag_add_ex(BrdDiag *d, uint32_t row, uint32_t start, uint32_t end,
                     uint16_t code, uint8_t flags)
{
    brd_diag_add_ex_sev(d, row, start, end, code, flags, BRD_DIAG_SEV_ERROR);
}

void brd_diag_add(BrdDiag *d, uint32_t row, uint32_t start, uint32_t end,
                  uint16_t code)
{
    brd_diag_add_ex(d, row, start, end, code, 0);
}

void brd_diag_add_warn(BrdDiag *d, uint32_t row, uint32_t start, uint32_t end,
                       uint16_t code)
{
    brd_diag_add_ex_sev(d, row, start, end, code, 0, BRD_DIAG_SEV_WARN);
}

void brd_diag_add_ex_warn(BrdDiag *d, uint32_t row, uint32_t start,
                          uint32_t end, uint16_t code, uint8_t flags)
{
    brd_diag_add_ex_sev(d, row, start, end, code, flags, BRD_DIAG_SEV_WARN);
}

static int span_cmp(const void *a, const void *b)
{
    const BrdDiagSpan *x = (const BrdDiagSpan *)a;
    const BrdDiagSpan *y = (const BrdDiagSpan *)b;
    if (x->row != y->row) return x->row < y->row ? -1 : 1;
    if (x->start != y->start) return x->start < y->start ? -1 : 1;
    if (x->end != y->end) return x->end < y->end ? -1 : 1;
    if (x->code != y->code) return x->code < y->code ? -1 : 1;
    return x->severity < y->severity ? -1 : x->severity > y->severity;
}

/* Merge a sorted batch into the sorted published list in O(count + n).
 * In-order single inserts are already O(1); this avoids the quadratic
 * shift when EOF emits a whole stack of spans in reverse order. */
static bool span_merge(BrdDiag *d, const BrdDiagSpan *src, uint32_t n)
{
    if (!d || d->failed || d->truncated || n == 0) return false;
    uint32_t allowed = n;
    if (d->limit) {
        if (d->count >= d->limit) {
            d->truncated = true;
            return false;
        }
        uint32_t room = d->limit - d->count;
        if (allowed > room) {
            allowed = room;
            d->truncated = true;
        }
    }
    if (!span_reserve(d, d->count + allowed)) return false;
    uint32_t i = d->count;
    uint32_t j = allowed;
    uint32_t k = d->count + allowed;
    while (j > 0) {
        if (i > 0 && span_cmp(&d->spans[i - 1], &src[j - 1]) > 0)
            d->spans[--k] = d->spans[--i];
        else
            d->spans[--k] = src[--j];
    }
    d->count += allowed;
    /* coalesce adjacent same-code runs the batch merge produced */
    uint32_t w = 0;
    for (uint32_t x = 0; x < d->count; x++) {
        if (w > 0 && span_adjacent(&d->spans[w - 1], &d->spans[x])) {
            if (d->spans[x].end > d->spans[w - 1].end)
                d->spans[w - 1].end = d->spans[x].end;
            continue;
        }
        d->spans[w++] = d->spans[x];
    }
    d->count = w;
    return true;
}

static void tail_clear(BrdDiag *d)
{
    d->tail_count = 0;
}

static bool tail_reserve(BrdDiag *d, uint32_t need)
{
    if (need <= d->tail_cap) return true;
    uint32_t cap = d->tail_cap ? d->tail_cap * 2u : 64u;
    while (cap < need) cap *= 2u;
    BrdDiagSpan *n = (BrdDiagSpan *)realloc(d->tail,
                                            (size_t)cap * sizeof(*n));
    if (!n) return false;
    d->tail = n;
    d->tail_cap = cap;
    return true;
}

static void tail_add_range(BrdDiag *d, const BrdDiagSpan *src, uint32_t n,
                           uint32_t min_row)
{
    if (!n) return;
    if (!tail_reserve(d, d->tail_count + n)) return;
    for (uint32_t i = 0; i < n; i++) {
        if (src[i].row < min_row) continue;
        d->tail[d->tail_count++] = src[i];
    }
}

static void tail_filter(BrdDiag *d, uint32_t min_row)
{
    uint32_t w = 0;
    for (uint32_t i = 0; i < d->tail_count; i++)
        if (d->tail[i].row >= min_row) d->tail[w++] = d->tail[i];
    d->tail_count = w;
}

static void tail_normalize(BrdDiag *d)
{
    if (d->tail_count < 2) return;
    qsort(d->tail, d->tail_count, sizeof(*d->tail), span_cmp);
    uint32_t w = 1;
    for (uint32_t i = 1; i < d->tail_count; i++) {
        const BrdDiagSpan *p = &d->tail[w - 1];
        const BrdDiagSpan *c = &d->tail[i];
        if (p->row == c->row && p->start == c->start && p->end == c->end
            && p->code == c->code && p->severity == c->severity)
            continue;
        d->tail[w++] = *c;
    }
    d->tail_count = w;
}

static bool eof_reserve(BrdDiag *d, uint32_t need)
{
    if (need <= d->eof_cap) return true;
    uint32_t cap = d->eof_cap ? d->eof_cap * 2u : 16u;
    while (cap < need) cap *= 2u;
    BrdDiagSpan *n = (BrdDiagSpan *)realloc(d->eof,
                                            (size_t)cap * sizeof(*n));
    if (!n) return false;
    d->eof = n;
    d->eof_cap = cap;
    return true;
}

/* EOF-dependent spans cannot be trusted below an edit: the final parser
 * state may change. Move them out of the published array; converge()
 * puts them back when the state at the convergence boundary matches. */
static bool eof_extract(BrdDiag *d)
{
    uint32_t w = 0;
    bool ok = true;
    for (uint32_t i = 0; i < d->count; i++) {
        if (!(d->spans[i].flags & BRD_DIAG_SPAN_EOF)) {
            d->spans[w++] = d->spans[i];
            continue;
        }
        if (!ok || !eof_reserve(d, d->eof_count + 1))
            ok = false;
        else
            d->eof[d->eof_count++] = d->spans[i];
    }
    d->count = w;
    return ok;
}

static void eof_clear(BrdDiag *d)
{
    d->eof_count = 0;
}

static uint32_t first_row_at(const BrdDiag *d, int row)
{
    uint32_t lo = 0, hi = d->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (d->spans[mid].row < (uint32_t)row) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static int conv_target(int max_row)
{
    return ((max_row / BRD_DIAG_CKPT_ROWS) + 1) * BRD_DIAG_CKPT_ROWS;
}

static void resume_pick(BrdDiag *d)
{
    int resume = d->resume_row;
    bool col_edit = d->resume_col > 0;
    d->debug_resume_block = -1;
    if (resume <= 0 && !col_edit) {
        d->impl->init(d);
        d->scan_row = 0;
        d->scan_off = 0;
        intra_clear(d);
        d->intra_row = (uint32_t)-1;
        d->emit = true;
        d->resume_pending = false;
        return;
    }
    int row = resume > 0 ? resume : 0;
    /* Resume inside the edited row at the checkpoint the keep bound was
     * computed from; the scan emits from there, so everything past the
     * kept prefix is re-derived fresh. */
    const DiagIntraCkpt *intra = col_edit
        ? intra_best(d, row, (uint32_t)d->resume_col) : NULL;
    if (intra) {
        d->impl->state_restore(d, d->arena + intra->off, intra->len,
                               row, intra->byte_off);
        d->scan_row = row;
        d->scan_off = intra->byte_off;
        d->emit = true;
        d->resume_pending = false;
        return;
    }
    int block = row > 0
        ? ((row - 1) / BRD_DIAG_CKPT_ROWS) * BRD_DIAG_CKPT_ROWS : 0;
    const uint8_t *blob = NULL;
    uint16_t len = 0;
    while (block > 0 && !ckpt_get(d, block, &blob, &len))
        block -= BRD_DIAG_CKPT_ROWS;
    if (block <= 0 && !ckpt_get(d, 0, &blob, &len)) {
        d->impl->init(d);
        d->scan_row = 0;
    } else {
        d->impl->state_restore(d, blob, len, block, 0);
        d->scan_row = block;
        d->debug_resume_block = block;
    }
    d->scan_off = 0;
    d->emit = d->scan_row >= resume;
    d->resume_pending = false;
}

static void converge(BrdDiag *d)
{
    for (uint32_t i = 0; i < d->tail_count; i++) {
        const BrdDiagSpan *s = &d->tail[i];
        if (s->row < (uint32_t)d->conv_row) continue;
        if (!span_reserve(d, d->count + 1)) break;
        if (!d->limit || d->count < d->limit) d->spans[d->count++] = *s;
        else d->truncated = true;
    }
    d->tail_count = 0;
    (void)span_merge(d, d->eof, d->eof_count);
    d->eof_count = 0;
    uint32_t v = d->old_valid_to;
    int line_count = d->doc->line_count;
    if (v > (uint32_t)line_count) v = (uint32_t)line_count;
    if (v < (uint32_t)d->conv_row) v = (uint32_t)d->conv_row;
    d->valid_to = v;
    d->scan_row = (int)v;
    d->scan_off = 0;
    d->eof_done = v >= (uint32_t)line_count;
    d->conv_row = -1;
    d->gen++;
}

static const BrdDiagImpl *impl_for(BrdDiagLang lang)
{
    switch (lang) {
    case BRD_DIAG_JSON: return brd_diag_json_impl();
    case BRD_DIAG_HTML: return brd_diag_html_impl();
    case BRD_DIAG_XML: return brd_diag_xml_impl();
    case BRD_DIAG_CSS: return brd_diag_css_impl();
    case BRD_DIAG_CSV: return brd_diag_csv_impl();
    case BRD_DIAG_SYSTEMVERILOG: return brd_diag_systemverilog_impl();
    case BRD_DIAG_TCL: return brd_diag_tcl_impl();
    case BRD_DIAG_BAT:   return brd_diag_bat_impl();
    case BRD_DIAG_REG:   return brd_diag_reg_impl();
    case BRD_DIAG_INI:   return brd_diag_ini_impl();
    case BRD_DIAG_NGINX: return brd_diag_nginx_impl();
    case BRD_DIAG_APACHE: return brd_diag_apache_impl();
    case BRD_DIAG_SSH:   return brd_diag_ssh_impl();
    case BRD_DIAG_CMAKE: return brd_diag_cmake_impl();
    case BRD_DIAG_DOCKER: return brd_diag_docker_impl();
    case BRD_DIAG_MAKE:  return brd_diag_make_impl();
    case BRD_DIAG_YAML:  return brd_diag_yaml_impl();
    case BRD_DIAG_MD:    return brd_diag_md_impl();
    case BRD_DIAG_LATEX: return brd_diag_latex_impl();
    default: return NULL;
    }
}

bool brd_diag_supports(BrdDiagLang lang)
{
    return impl_for(lang) != NULL;
}

BrdDiagLang brd_diag_lang_for(BrdLang lang)
{
    switch (lang) {
    case BRD_LANG_JSON: return BRD_DIAG_JSON;
    case BRD_LANG_HTML: return BRD_DIAG_HTML;
    case BRD_LANG_XML: return BRD_DIAG_XML;
    case BRD_LANG_CSS: return BRD_DIAG_CSS;
    case BRD_LANG_CSV:
    case BRD_LANG_SCSV:
    case BRD_LANG_TSV: return BRD_DIAG_CSV;
    case BRD_LANG_SYSTEMVERILOG: return BRD_DIAG_SYSTEMVERILOG;
    case BRD_LANG_TCL: return BRD_DIAG_TCL;
    case BRD_LANG_BAT: return BRD_DIAG_BAT;
    case BRD_LANG_REG: return BRD_DIAG_REG;
    case BRD_LANG_INI:
    case BRD_LANG_SAMBA:
    case BRD_LANG_SYSTEMD: return BRD_DIAG_INI;
    case BRD_LANG_NGINX: return BRD_DIAG_NGINX;
    case BRD_LANG_APACHE: return BRD_DIAG_APACHE;
    case BRD_LANG_SSH: return BRD_DIAG_SSH;
    case BRD_LANG_CMAKE: return BRD_DIAG_CMAKE;
    case BRD_LANG_DOCKER: return BRD_DIAG_DOCKER;
    case BRD_LANG_MAKE: return BRD_DIAG_MAKE;
    case BRD_LANG_YAML: return BRD_DIAG_YAML;
    case BRD_LANG_MD: return BRD_DIAG_MD;
    case BRD_LANG_LATEX: return BRD_DIAG_LATEX;
    default: return BRD_DIAG_NONE;
    }
}

bool brd_diag_attach(BrdDoc *doc, BrdDiagLang lang, uint32_t mode)
{
    return brd_diag_attach_limit(doc, lang, mode,
                                 BRD_DIAG_MAX_SPANS_DEFAULT);
}

bool brd_diag_attach_json_schema(BrdDoc *doc, uint32_t json_mode,
                                 const char *schema_key, uint32_t max_spans)
{
    if (!doc) return false;
    const BrdSchema *sch = schema_key ? brd_schema_get(schema_key) : NULL;
    if (schema_key && !sch) return false;   /* unknown key: fail loudly */
    if (!brd_diag_attach_limit(doc, BRD_DIAG_JSON, json_mode, max_spans))
        return false;
    doc->diag->schema = sch;
    if (sch)
        doc->diag->impl->init(doc->diag);   /* pick the schema up */
    return true;
}

bool brd_diag_attach_limit(BrdDoc *doc, BrdDiagLang lang, uint32_t mode,
                           uint32_t max_spans)
{
    if (!doc) return false;
    const BrdDiagImpl *impl = impl_for(lang);
    if (!impl) return false;
    BrdDiag *d = (BrdDiag *)calloc(1, sizeof(*d));
    if (!d) return false;
    d->doc = doc;
    d->lang = (uint8_t)lang;
    d->mode = mode;
    d->impl = impl;
    d->limit = max_spans;
    d->state = calloc(1, impl->state_size);
    if (!d->state) {
        free(d);
        return false;
    }
    d->gen = 1;
    d->conv_row = -1;
    d->resume_col = -1;
    d->debug_resume_block = -1;
    d->intra_row = (uint32_t)-1;
    d->scan_version = doc->content_version;
    d->pad_rows = doc->line_count;
    d->old_valid_to = 0;
    if (!span_reserve(d, 64) || !ckpt_ensure(d, doc->line_count)) {
        brd_diag_free(d);
        return false;
    }
    impl->init(d);
    d->emit = true;
    BrdDiag *old = doc->diag;
    doc->diag = d;
    if (old) brd_diag_free(old);
    ckpt_store(d, 0);
    return true;
}

void brd_diag_detach(BrdDoc *doc)
{
    if (!doc || !doc->diag) return;
    brd_diag_free(doc->diag);
    doc->diag = NULL;
}

void brd_diag_free(BrdDiag *d)
{
    if (!d) return;
    if (d->doc && d->doc->diag == d) d->doc->diag = NULL;
    free(d->state);
    free(d->spans);
    free(d->tail);
    free(d->eof);
    free(d->ckpts);
    free(d->intra);
    free(d->arena);
    free(d);
}

bool brd_diag_pending(const BrdDoc *doc)
{
    return doc && doc->diag && !doc->diag->eof_done && !doc->diag->failed;
}

uint32_t brd_diag_count(const BrdDoc *doc)
{
    return doc && doc->diag ? doc->diag->count : 0;
}

void brd_diag_counts(const BrdDoc *doc, uint32_t *errors,
                     uint32_t *warnings)
{
    uint32_t e = 0, w = 0;
    if (doc && doc->diag) {
        const BrdDiag *d = doc->diag;
        for (uint32_t i = 0; i < d->count; i++) {
            if (d->spans[i].severity == BRD_DIAG_SEV_WARN) w++;
            else e++;
        }
    }
    if (errors) *errors = e;
    if (warnings) *warnings = w;
}

uint32_t brd_diag_gen(const BrdDoc *doc)
{
    return doc && doc->diag ? doc->diag->gen : 0;
}

uint32_t brd_diag_valid_to(const BrdDoc *doc)
{
    return doc && doc->diag ? doc->diag->valid_to : 0;
}

bool brd_diag_truncated(const BrdDoc *doc)
{
    return doc && doc->diag && doc->diag->truncated;
}

const char *brd_diag_message(uint16_t code)
{
    switch ((BrdDiagCode)code) {
    case BRD_DIAG_JSON_SCHEMA_TYPE:
        return "Value does not match the schema type";
    case BRD_DIAG_JSON_SCHEMA_REQUIRED:
        return "Required property is missing";
    case BRD_DIAG_JSON_SCHEMA_ENUM:
        return "Value does not match the schema enum";
    case BRD_DIAG_JSON_SCHEMA_UNKNOWN_PROP:
        return "Unknown property";
    case BRD_DIAG_JSON_SCHEMA_RANGE:
        return "Value violates a schema size limit";
    case BRD_DIAG_JSON_SCHEMA_COMBINED:
        return "Value does not match any schema variant";
    case BRD_DIAG_JSON_EXPECT_KEY:
        return "Expected a property name";
    case BRD_DIAG_JSON_EXPECT_COLON:
        return "Expected ':'";
    case BRD_DIAG_JSON_EXPECT_VALUE:
        return "Expected a value";
    case BRD_DIAG_JSON_EXPECT_COMMA:
        return "Expected ',' or a closing bracket";
    case BRD_DIAG_JSON_TRAILING_COMMA:
        return "Trailing comma";
    case BRD_DIAG_JSON_MISMATCHED_BRACKET:
        return "Mismatched closing bracket";
    case BRD_DIAG_JSON_UNCLOSED:
        return "Unclosed bracket";
    case BRD_DIAG_JSON_UNEXPECTED_CONTENT:
        return "Unexpected content after the top-level value";
    case BRD_DIAG_JSON_INVALID_STRING:
        return "Unterminated string";
    case BRD_DIAG_JSON_INVALID_ESCAPE:
        return "Invalid escape sequence";
    case BRD_DIAG_JSON_INVALID_NUMBER:
        return "Invalid number";
    case BRD_DIAG_JSON_INVALID_COMMENT:
        return "Invalid comment";
    case BRD_DIAG_JSON_NESTING_TOO_DEEP:
        return "Nesting is too deep";
    case BRD_DIAG_MARKUP_UNCLOSED_TAG:
        return "Unclosed tag";
    case BRD_DIAG_MARKUP_MISMATCHED_CLOSE:
        return "Mismatched closing tag";
    case BRD_DIAG_MARKUP_STRAY_CLOSE:
        return "Unexpected closing tag";
    case BRD_DIAG_MARKUP_UNTERMINATED_COMMENT:
        return "Unterminated comment";
    case BRD_DIAG_MARKUP_UNTERMINATED_CDATA:
        return "Unterminated CDATA section";
    case BRD_DIAG_MARKUP_UNTERMINATED_TAG:
        return "Unterminated tag";
    case BRD_DIAG_MARKUP_UNTERMINATED_DECL:
        return "Unterminated declaration";
    case BRD_DIAG_MARKUP_UNTERMINATED_PI:
        return "Unterminated processing instruction";
    case BRD_DIAG_MARKUP_INVALID_LT:
        return "Expected a tag after '<'";
    case BRD_DIAG_MARKUP_INVALID_ATTR:
        return "Invalid attribute";
    case BRD_DIAG_MARKUP_NESTING_TOO_DEEP:
        return "Nesting is too deep";
    case BRD_DIAG_MARKUP_UNEXPECTED_TAG:
        return "Tag is not allowed inside its parent";
    case BRD_DIAG_XML_INVALID_ENTITY:
        return "Invalid entity reference";
    case BRD_DIAG_XML_INVALID_COMMENT:
        return "Invalid comment";
    case BRD_DIAG_XML_UNQUOTED_ATTR:
        return "Unquoted attribute value";
    case BRD_DIAG_XML_INVALID_NAME:
        return "Invalid XML name";
    case BRD_DIAG_XML_MULTIPLE_ROOTS:
        return "Multiple root elements";
    case BRD_DIAG_XML_TEXT_OUTSIDE_ROOT:
        return "Text outside the root element";
    case BRD_DIAG_CSS_STRAY_CLOSE:
        return "Unexpected '}'";
    case BRD_DIAG_CSS_UNCLOSED:
        return "Unclosed block";
    case BRD_DIAG_CSS_UNTERMINATED_COMMENT:
        return "Unterminated comment";
    case BRD_DIAG_CSS_INVALID_STRING:
        return "Unterminated string";
    case BRD_DIAG_CSV_COLUMN_MISMATCH:
        return "Field count differs from the previous records";
    case BRD_DIAG_CSV_UNCLOSED_QUOTE:
        return "Unclosed quoted field";
    case BRD_DIAG_SV_UNTERMINATED_COMMENT:
        return "Unterminated comment";
    case BRD_DIAG_SV_UNTERMINATED_STRING:
        return "Unterminated string";
    case BRD_DIAG_SV_STRAY_CLOSE:
        return "Unexpected closing bracket";
    case BRD_DIAG_SV_UNCLOSED_BRACKET:
        return "Unclosed bracket";
    case BRD_DIAG_SV_UNEXPECTED_BLOCK_END:
        return "Unexpected block end";
    case BRD_DIAG_SV_MISMATCHED_BLOCK_END:
        return "Mismatched block end";
    case BRD_DIAG_SV_UNCLOSED_BLOCK:
        return "Unclosed block";
    case BRD_DIAG_SV_NESTING_TOO_DEEP:
        return "Nesting is too deep";
    case BRD_DIAG_SV_MISSING_BACKTICK:
        return "Missing '`' before compiler directive";
    case BRD_DIAG_SV_TRAILING_COMMA:
        return "Trailing comma";
    case BRD_DIAG_SV_MISSING_COMMA:
        return "Missing comma";
    case BRD_DIAG_SV_MISSING_SEMICOLON:
        return "Missing semicolon";
    case BRD_DIAG_SV_MISSING_SEPARATOR:
        return "Missing ',' or ';'";
    case BRD_DIAG_SV_POSSIBLE_COMMENT:
        return "Possible comment: use '//'";
    case BRD_DIAG_TCL_UNCLOSED_BRACE:
        return "Unclosed brace";
    case BRD_DIAG_TCL_UNCLOSED_BRACKET:
        return "Unclosed bracket";
    case BRD_DIAG_TCL_UNTERMINATED_STRING:
        return "Unterminated string";
    case BRD_DIAG_BAT_UNCLOSED_BLOCK:
        return "Unclosed block";
    case BRD_DIAG_BAT_STRAY_CLOSE:
        return "Unexpected ')'";
    case BRD_DIAG_BAT_ELSE_WITHOUT_IF:
        return "ELSE without a matching IF block";
    case BRD_DIAG_BAT_FOR_WITHOUT_DO:
        return "FOR without DO";
    case BRD_DIAG_BAT_FOR_SINGLE_PERCENT:
        return "FOR variable needs '%%' in a batch file";
    case BRD_DIAG_BAT_IF_WITHOUT_COMMAND:
        return "IF without a command";
    case BRD_DIAG_BAT_GOTO_MISSING_LABEL:
        return "GOTO target label not found";
    case BRD_DIAG_BAT_CALL_MISSING_LABEL:
        return "CALL target label not found";
    case BRD_DIAG_REG_MISSING_HEADER:
        return "Missing registry file header";
    case BRD_DIAG_REG_UNCLOSED_SECTION:
        return "Unclosed section name";
    case BRD_DIAG_REG_INVALID_LINE:
        return "Expected a section or value line";
    case BRD_DIAG_REG_INVALID_TYPE:
        return "Invalid registry value type";
    case BRD_DIAG_REG_INVALID_DWORD:
        return "Invalid DWORD value";
    case BRD_DIAG_REG_INVALID_HEX:
        return "Invalid hexadecimal data";
    case BRD_DIAG_REG_UNCLOSED_STRING:
        return "Unterminated string";
    case BRD_DIAG_REG_CONTINUATION_EOF:
        return "Continuation at end of file";
    case BRD_DIAG_INI_UNCLOSED_SECTION:
        return "Unclosed section name";
    case BRD_DIAG_INI_INVALID_LINE:
        return "Expected 'key=value'";
    case BRD_DIAG_INI_UNTERMINATED_STRING:
        return "Unterminated string";
    case BRD_DIAG_INI_CONTINUATION_EOF:
        return "Continuation at end of file";
    case BRD_DIAG_NGINX_UNCLOSED_BLOCK:
        return "Unclosed block";
    case BRD_DIAG_NGINX_STRAY_CLOSE:
        return "Unexpected '}'";
    case BRD_DIAG_NGINX_UNTERMINATED_STRING:
        return "Unterminated string";
    case BRD_DIAG_NGINX_MISSING_SEMICOLON:
        return "Directive is missing ';'";
    case BRD_DIAG_APACHE_UNCLOSED_TAG:
        return "Unclosed tag";
    case BRD_DIAG_APACHE_MISMATCHED_TAG:
        return "Mismatched closing tag";
    case BRD_DIAG_APACHE_STRAY_CLOSE:
        return "Unexpected closing tag";
    case BRD_DIAG_SSH_EMPTY_BLOCK:
        return "HOST/MATCH without a pattern";
    case BRD_DIAG_SSH_UNTERMINATED_STRING:
        return "Unterminated string";
    case BRD_DIAG_CMAKE_UNCLOSED_PAREN:
        return "Unclosed parenthesis";
    case BRD_DIAG_CMAKE_STRAY_CLOSE:
        return "Unexpected ')'";
    case BRD_DIAG_CMAKE_UNTERMINATED_STRING:
        return "Unterminated string";
    case BRD_DIAG_CMAKE_UNCLOSED_BRACKET:
        return "Unclosed bracket argument";
    case BRD_DIAG_CMAKE_UNCLOSED_BLOCK:
        return "Unclosed block";
    case BRD_DIAG_CMAKE_UNEXPECTED_BLOCK_END:
        return "Unexpected block end";
    case BRD_DIAG_CMAKE_MISMATCHED_BLOCK_END:
        return "Mismatched block end";
    case BRD_DIAG_DOCKER_UNKNOWN_INSTRUCTION:
        return "Unknown Dockerfile instruction";
    case BRD_DIAG_DOCKER_MISSING_ARGUMENT:
        return "Instruction is missing an argument";
    case BRD_DIAG_DOCKER_FROM_NOT_FIRST:
        return "FROM must precede the other instructions";
    case BRD_DIAG_DOCKER_NO_FROM:
        return "Dockerfile has no FROM";
    case BRD_DIAG_DOCKER_INVALID_JSON:
        return "Invalid JSON array";
    case BRD_DIAG_DOCKER_CONTINUATION_EOF:
        return "Continuation at end of file";
    case BRD_DIAG_DOCKER_UNCLOSED_HEREDOC:
        return "Unclosed heredoc";
    case BRD_DIAG_MAKE_UNCLOSED_CONDITIONAL:
        return "Unclosed conditional";
    case BRD_DIAG_MAKE_UNEXPECTED_ENDIF:
        return "Unexpected endif";
    case BRD_DIAG_MAKE_ELSE_WITHOUT_IF:
        return "else without a conditional";
    case BRD_DIAG_MAKE_UNCLOSED_DEFINE:
        return "Unclosed define";
    case BRD_DIAG_MAKE_UNEXPECTED_ENDEF:
        return "Unexpected endef";
    case BRD_DIAG_MAKE_UNCLOSED_VARIABLE:
        return "Unclosed variable reference";
    case BRD_DIAG_YAML_TAB_INDENT:
        return "Tab in indentation";
    case BRD_DIAG_YAML_UNCLOSED_FLOW:
        return "Unclosed flow collection";
    case BRD_DIAG_YAML_MISMATCHED_FLOW:
        return "Mismatched flow closing bracket";
    case BRD_DIAG_YAML_UNTERMINATED_STRING:
        return "Unterminated string";
    case BRD_DIAG_MD_UNCLOSED_FENCE:
        return "Unclosed code fence";
    case BRD_DIAG_LATEX_UNCLOSED_ENV:
        return "Unclosed environment";
    case BRD_DIAG_LATEX_UNEXPECTED_ENV_END:
        return "Unexpected \\end";
    case BRD_DIAG_LATEX_MISMATCHED_ENV:
        return "Mismatched \\end";
    case BRD_DIAG_LATEX_UNCLOSED_BRACE:
        return "Unclosed brace";
    case BRD_DIAG_LATEX_STRAY_BRACE:
        return "Unexpected '}'";
    case BRD_DIAG_LATEX_UNCLOSED_MATH:
        return "Unclosed math delimiter";
    default:
        return "Error";
    }
}

int brd_diag_line_view(const BrdDoc *doc, int row, const BrdDiagSpan **out,
                       uint32_t *count)
{
    if (out) *out = NULL;
    if (count) *count = 0;
    if (!doc || !doc->diag || row < 0) return 0;
    const BrdDiag *d = doc->diag;
    uint32_t i = first_row_at(d, row);
    if (i >= d->count || d->spans[i].row != (uint32_t)row) return 0;
    uint32_t n = 0;
    while (i + n < d->count && d->spans[i + n].row == (uint32_t)row) n++;
    if (out) *out = &d->spans[i];
    if (count) *count = n;
    return (int)n;
}

bool brd_diag_next(const BrdDoc *doc, int row, uint32_t col, int dir,
                   BrdDiagSpan *out)
{
    if (!doc || !doc->diag || !out) return false;
    const BrdDiag *d = doc->diag;
    if (d->count == 0) return false;
    if (dir >= 0) {
        for (uint32_t i = 0; i < d->count; i++) {
            const BrdDiagSpan *s = &d->spans[i];
            if (s->row > (uint32_t)row
                || (s->row == (uint32_t)row && s->start > col)) {
                *out = *s;
                return true;
            }
        }
        *out = d->spans[0];
        return true;
    }
    for (uint32_t i = d->count; i > 0; i--) {
        const BrdDiagSpan *s = &d->spans[i - 1];
        if (s->row < (uint32_t)row
            || (s->row == (uint32_t)row && s->end < col)) {
            *out = *s;
            return true;
        }
    }
    *out = d->spans[d->count - 1];
    return true;
}

void brd_diag_note_content_change_range(BrdDoc *doc, int min_row, int max_row,
                                        int32_t col_min, int32_t col_max)
{
    if (!doc || !doc->diag) return;
    BrdDiag *d = doc->diag;
    if (d->failed) return;
    if (min_row < 0) min_row = 0;
    if (max_row < min_row) max_row = min_row;
    int line_count = doc->line_count;
    bool rows_changed = line_count != d->pad_rows;
    /* Never jump past rows that were neither published nor covered by
     * valid_to: the scan head is the floor for this edit. */
    int resume = min_row;
    if (d->scan_row < resume) resume = d->scan_row;
    if (d->resume_pending && d->resume_row < resume) resume = d->resume_row;
    if (resume > line_count) resume = line_count;

    /* A within-row edit can resume mid-row from an intra-row checkpoint.
     * The restore offset C doubles as the keep bound: published spans of
     * the edited row that end at or before C were derived from unchanged
     * bytes under the checkpointed state and stay valid; everything from
     * C on is re-emitted by the scan. Spans that depend on how the row
     * ENDS (unterminated string and friends) are never below C for a
     * row long enough to have checkpoints, so no special marking is
     * needed. */
    bool col_edit = !rows_changed && col_min >= 0 && col_max >= col_min
                 && resume == min_row;
    int32_t keep_off = 0;
    if (col_edit) {
        const DiagIntraCkpt *ic = intra_best(d, resume > 0 ? resume : 0,
                                             (uint32_t)col_min);
        if (ic) keep_off = (int32_t)ic->byte_off;
        while (d->intra_count > 0
               && d->intra[d->intra_count - 1].byte_off > (uint32_t)col_min) {
            d->intra[d->intra_count - 1].valid = 0;
            d->intra_count--;
        }
    } else {
        intra_clear(d);
    }
    d->resume_col = col_edit ? keep_off : -1;

    bool eof_ok = eof_extract(d);
    if (!eof_ok) {
        d->conv_row = -1;
        tail_clear(d);
        eof_clear(d);
    }

    /* Keep the pre-edit watermark while any rescan is still in flight:
     * overwriting it with a lowered valid_to makes convergence stop short
     * and re-publish the tail. */
    uint32_t old_valid = d->valid_to;
    if (d->eof_done)
        d->old_valid_to = old_valid;
    else if (old_valid > d->old_valid_to)
        d->old_valid_to = old_valid;

    uint32_t idx = first_row_at(d, resume);
    uint32_t moved = d->count - idx;
    BrdDiagSpan *tmp = NULL;
    if (col_edit && moved) {
        tmp = (BrdDiagSpan *)malloc((size_t)moved * sizeof(*tmp));
        if (tmp) {
            uint32_t w = idx, m = 0;
            for (uint32_t i = idx; i < d->count; i++) {
                BrdDiagSpan s = d->spans[i];
                if (s.row == (uint32_t)resume && s.end <= (uint32_t)keep_off)
                    d->spans[w++] = s;
                else
                    tmp[m++] = s;
            }
            d->count = w;
            moved = m;
        }
    } else if (moved) {
        tmp = (BrdDiagSpan *)malloc((size_t)moved * sizeof(*tmp));
        if (tmp) {
            memcpy(tmp, &d->spans[idx], (size_t)moved * sizeof(*tmp));
            d->count = idx;
        }
    }
    if (tmp) {
        if (!rows_changed) {
            int target = d->conv_row;
            int need = conv_target(max_row);
            if (target < need) target = need;
            const uint8_t *blob = NULL;
            uint16_t len = 0;
            if (eof_ok && target > max_row && target <= line_count
                && ckpt_get(d, target, &blob, &len)) {
                d->conv_row = target;
                memcpy(d->conv_blob, blob, len);
                d->conv_len = len;
                tail_filter(d, (uint32_t)target);
                tail_add_range(d, tmp, moved, (uint32_t)target);
                tail_normalize(d);
            } else {
                d->conv_row = -1;
                tail_clear(d);
                eof_clear(d);
            }
        } else {
            d->conv_row = -1;
            tail_clear(d);
            eof_clear(d);
        }
        free(tmp);
    } else if (moved) {
        col_edit = false;
        d->resume_col = -1;
        intra_clear(d);
        d->count = idx;
        d->conv_row = -1;
        tail_clear(d);
        eof_clear(d);
    } else if (rows_changed || d->conv_row < 0) {
        tail_clear(d);
        eof_clear(d);
    } else {
        tail_filter(d, (uint32_t)d->conv_row);
    }

    if (rows_changed) {
        d->conv_row = -1;
        d->old_valid_to = old_valid;
        eof_clear(d);
    }
    d->pad_rows = line_count;
    d->resume_row = resume;
    d->resume_pending = true;
    d->scan_row = resume;
    d->scan_off = 0;
    d->emit = false;
    d->eof_done = false;
    d->scan_version = doc->content_version;
    if (d->valid_to > (uint32_t)resume) d->valid_to = (uint32_t)resume;
    if (!d->limit || d->count < d->limit) d->truncated = false;
    d->gen++;
}

bool brd_diag_scan_step(BrdDoc *doc, uint32_t byte_budget)
{
    if (!doc || !doc->diag) return true;
    BrdDiag *d = doc->diag;
    if (d->failed) return true;
    if (d->eof_done) return true;

    if (d->scan_version != doc->content_version && !d->resume_pending) {
        d->count = 0;
        d->tail_count = 0;
        intra_clear(d);
        d->eof_count = 0;
        d->conv_row = -1;
        d->resume_row = 0;
        d->resume_pending = true;
        d->valid_to = 0;
        d->scan_row = 0;
        d->scan_off = 0;
        d->eof_done = false;
        d->scan_version = doc->content_version;
    }
    if (d->resume_pending) resume_pick(d);

    bool progress = false;
    uint32_t used = 0;
    int line_count = doc->line_count;

    for (;;) {
        if (d->scan_row >= line_count) {
            uint32_t col = d->scan_row > 0 && line_count > 0
                         ? (uint32_t)brd_doc_line_len(doc, line_count - 1) : 0;
            d->impl->eof(d, line_count > 0 ? line_count - 1 : 0, col,
                         d->emit);
            d->eof_done = true;
            d->valid_to = (uint32_t)line_count;
            tail_clear(d);
            eof_clear(d);
            d->gen++;
            progress = true;
            break;
        }
        if (d->conv_row >= 0 && d->scan_row == d->conv_row && d->emit) {
            uint8_t blob[BRD_DIAG_CKPT_BLOB_MAX];
            uint16_t len = d->impl->state_save(d, blob);
            if (!len) {
                d->conv_row = -1;
                tail_clear(d);
                eof_clear(d);
            } else if (len == d->conv_len && !memcmp(blob, d->conv_blob, len)) {
                converge(d);
                progress = true;
                break;
            } else {
                d->conv_row = -1;
                tail_clear(d);
                eof_clear(d);
            }
        }
        if (d->emit && d->scan_row >= d->resume_row && d->scan_off == 0
            && (d->scan_row % BRD_DIAG_CKPT_ROWS) == 0)
            ckpt_store(d, d->scan_row);

        BrdLineBytes b = brd_doc_line_bytes(doc, d->scan_row);
        if (d->scan_off > b.len) d->scan_off = b.len;
        uint32_t want = used < byte_budget ? byte_budget - used : 1u;
        uint32_t n = b.len - d->scan_off;
        if (n > want) n = want;
        if (n == 0 && d->scan_off == b.len) {
            d->impl->row_end(d, d->scan_row, b.len, d->emit);
            d->scan_row++;
            d->scan_off = 0;
            if (d->scan_row >= d->resume_row) d->valid_to = (uint32_t)d->scan_row;
            if (!d->emit && d->scan_row >= d->resume_row) d->emit = true;
            progress = true;
            if (used >= byte_budget) break;
            continue;
        }
        if (n == 0) break;
        d->impl->scan(d, d->scan_row, d->scan_off, b.ptr + d->scan_off, n,
                      d->emit);
        d->scan_off += n;
        used += n;
        progress = true;
        if (d->scan_off < b.len && (d->scan_off % BRD_DIAG_CKPT_BYTES) == 0)
            intra_store(d, d->scan_off);
        if (used >= byte_budget) break;
    }

    if (progress) d->gen++;
    d->scan_version = doc->content_version;
    return d->eof_done;
}
