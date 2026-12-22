#include "brd_diag_internal.h"
#include <string.h>

#define MARKUP_DEPTH_MAX 512
/* Fixed-size stack state: longer names compare by their 63-byte prefix. */
#define MARKUP_NAME_MAX 64
#define MARKUP_ENTITY_MAX 32
#define MARKUP_CKPT_HDR 8

#define MK_VOID     0x01u
#define MK_RAW      0x02u
#define MK_OPTIONAL 0x04u
#define MK_P_CLOSER 0x08u

typedef enum {
    MP_TEXT = 0,
    MP_LT,
    MP_LT_SLASH,
    MP_LT_BANG,
    MP_TAG_NAME,
    MP_CLOSE_NAME,
    MP_TAG_AFTER_NAME,
    MP_CLOSE_AFTER_NAME,
    MP_ATTR_NAME,
    MP_ATTR_AFTER_NAME,
    MP_ATTR_VALUE,
    MP_ATTR_QVALUE,
    MP_ATTR_UVALUE,
    MP_TAG_SLASH,
    MP_COMMENT,
    MP_COMMENT_DASH,
    MP_COMMENT_END,
    MP_CDATA,
    MP_CDATA_B1,
    MP_CDATA_B2,
    MP_PI,
    MP_PI_Q,
    MP_DECL,
    MP_DECL_Q,
    MP_RAW,
    MP_RAW_LT,
    MP_RAW_NAME,
    MP_RAW_AFTER_NAME,
    MP_ENTITY,
    MP_ENTITY_NAME,
    MP_ENTITY_DEC,
    MP_ENTITY_HEX,
    MP_COUNT
} MarkupPhase;

typedef struct {
    uint32_t open_row;
    uint32_t open_off;
    uint8_t  len;
    uint8_t  kind;
    char     name[MARKUP_NAME_MAX];
} MarkupFrame;

typedef struct {
    uint8_t  phase;
    uint8_t  quote;
    uint8_t  decl_quote;
    uint8_t  self_close;
    uint8_t  attr_eq;
    uint8_t  root_seen;
    uint8_t  root_closed;
    uint8_t  text_out;
    uint8_t  comment_bad;
    uint8_t  subset_depth;
    uint8_t  raw_after_ws;
    uint8_t  match_kind;
    uint8_t  match_pos;
    uint8_t  raw_match_pos;
    uint8_t  entity_back;
    uint8_t  name_len;
    uint8_t  attr_nlen;
    uint16_t entity_len;
    uint16_t attr_len;
    uint32_t tag_row, tag_off;
    uint32_t name_row, name_off;
    uint32_t name_end_row, name_end_off;
    uint32_t comment_row, comment_off;
    uint32_t dash_row, dash_off;
    uint32_t entity_row, entity_off;
    uint32_t attr_row, attr_off;
    int      depth;
    char     name[MARKUP_NAME_MAX];
    char     attr_name[MARKUP_NAME_MAX];
    MarkupFrame stack[MARKUP_DEPTH_MAX];
} MarkupState;

typedef struct {
    const char *name;
    uint8_t     len;
    uint8_t     kind;
} MarkupTagDef;

static const MarkupTagDef k_tags[] = {
    { "address", 7, MK_P_CLOSER },
    { "area", 4, MK_VOID },
    { "article", 7, MK_P_CLOSER },
    { "aside", 5, MK_P_CLOSER },
    { "base", 4, MK_VOID },
    { "basefont", 8, MK_VOID },
    { "bgsound", 7, MK_VOID },
    { "blockquote", 10, MK_P_CLOSER },
    { "body", 4, MK_OPTIONAL },
    { "br", 2, MK_VOID },
    { "caption", 7, MK_OPTIONAL },
    { "col", 3, MK_VOID },
    { "colgroup", 8, MK_OPTIONAL },
    { "dd", 2, MK_OPTIONAL },
    { "details", 7, MK_P_CLOSER },
    { "dialog", 6, MK_P_CLOSER },
    { "div", 3, MK_P_CLOSER },
    { "dl", 2, MK_P_CLOSER },
    { "dt", 2, MK_OPTIONAL },
    { "embed", 5, MK_VOID },
    { "fieldset", 8, MK_P_CLOSER },
    { "figcaption", 10, MK_P_CLOSER },
    { "figure", 6, MK_P_CLOSER },
    { "footer", 6, MK_P_CLOSER },
    { "form", 4, MK_P_CLOSER },
    { "frame", 5, MK_VOID },
    { "h1", 2, MK_P_CLOSER },
    { "h2", 2, MK_P_CLOSER },
    { "h3", 2, MK_P_CLOSER },
    { "h4", 2, MK_P_CLOSER },
    { "h5", 2, MK_P_CLOSER },
    { "h6", 2, MK_P_CLOSER },
    { "head", 4, MK_OPTIONAL },
    { "header", 6, MK_P_CLOSER },
    { "hgroup", 6, MK_P_CLOSER },
    { "hr", 2, MK_VOID | MK_P_CLOSER },
    { "html", 4, MK_OPTIONAL },
    { "iframe", 6, MK_RAW },
    { "img", 3, MK_VOID },
    { "input", 5, MK_VOID },
    { "keygen", 6, MK_VOID },
    { "li", 2, MK_OPTIONAL },
    { "link", 4, MK_VOID },
    { "main", 4, MK_P_CLOSER },
    { "menu", 4, MK_P_CLOSER },
    { "meta", 4, MK_VOID },
    { "nav", 3, MK_P_CLOSER },
    { "noembed", 7, MK_RAW },
    { "noframes", 8, MK_RAW },
    { "ol", 2, MK_P_CLOSER },
    { "optgroup", 8, MK_OPTIONAL },
    { "option", 6, MK_OPTIONAL },
    { "p", 1, MK_OPTIONAL | MK_P_CLOSER },
    { "param", 5, MK_VOID },
    { "plaintext", 9, MK_RAW | MK_OPTIONAL },
    { "pre", 3, MK_P_CLOSER },
    { "rp", 2, MK_OPTIONAL },
    { "rt", 2, MK_OPTIONAL },
    { "script", 6, MK_RAW },
    { "search", 6, MK_P_CLOSER },
    { "section", 7, MK_P_CLOSER },
    { "source", 6, MK_VOID },
    { "style", 5, MK_RAW },
    { "table", 5, MK_P_CLOSER },
    { "tbody", 5, MK_OPTIONAL },
    { "td", 2, MK_OPTIONAL },
    { "textarea", 8, MK_RAW },
    { "tfoot", 5, MK_OPTIONAL },
    { "th", 2, MK_OPTIONAL },
    { "thead", 5, MK_OPTIONAL },
    { "title", 5, MK_RAW },
    { "tr", 2, MK_OPTIONAL },
    { "track", 5, MK_VOID },
    { "ul", 2, MK_P_CLOSER },
    { "wbr", 3, MK_VOID },
    { "xmp", 3, MK_RAW },
};

static MarkupState *mstate(BrdDiag *d)
{
    return (MarkupState *)d->state;
}

static bool is_space(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f';
}

static uint8_t ascii_lower(uint8_t c)
{
    return c >= 'A' && c <= 'Z' ? (uint8_t)(c + 32) : c;
}

static bool is_name_start(uint8_t c, bool xml)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c >= 0x80)
        return true;
    return xml && (c == '_' || c == ':');
}

static bool is_name_char(uint8_t c, bool xml)
{
    if (is_name_start(c, xml)) return true;
    if (c >= '0' && c <= '9') return true;
    if (c == '-' || c == '.') return true;
    return xml && c == ':';
}

static uint8_t tag_kind(const char *name, int len)
{
    int lo = 0, hi = (int)(sizeof(k_tags) / sizeof(k_tags[0])) - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        const MarkupTagDef *t = &k_tags[mid];
        int n = len < (int)t->len ? len : (int)t->len;
        int cmp = memcmp(name, t->name, (size_t)n);
        if (cmp == 0) {
            if (len == (int)t->len) return t->kind;
            cmp = len < (int)t->len ? -1 : 1;
        }
        if (cmp < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return 0;
}

static bool name_eq(const char *a, int alen, const char *b)
{
    size_t blen = strlen(b);
    return (size_t)alen == blen && memcmp(a, b, blen) == 0;
}

static bool qname_bad(const char *n, int len)
{
    int colons = 0;
    for (int i = 0; i < len; i++) {
        if (n[i] != ':') continue;
        if (i == 0 || i == len - 1) return true;
        if (++colons > 1) return true;
    }
    return false;
}

static void add_span(BrdDiag *d, int row, uint32_t start, uint32_t end,
                     uint16_t code, bool emit)
{
    if (!emit) return;
    if (end < start) end = start;
    brd_diag_add(d, (uint32_t)row, start, end, code);
}

static void add_eof_span(BrdDiag *d, int row, uint32_t start, uint32_t end,
                         uint16_t code, bool emit)
{
    if (!emit) return;
    if (end < start) end = start;
    brd_diag_add_ex(d, (uint32_t)row, start, end, code, BRD_DIAG_SPAN_EOF);
}

static void name_reset(MarkupState *s, uint32_t row, uint32_t off)
{
    s->name_len = 0;
    s->name_row = row;
    s->name_off = off;
    s->name[0] = 0;
}

static void name_push(MarkupState *s, uint8_t c, bool html)
{
    if (html) c = ascii_lower(c);
    if (s->name_len < MARKUP_NAME_MAX - 1) {
        s->name[s->name_len++] = (char)c;
        s->name[s->name_len] = 0;
    }
}

static void attr_reset(MarkupState *s, uint32_t row, uint32_t off)
{
    s->attr_row = row;
    s->attr_off = off;
    s->attr_len = 0;
    s->attr_nlen = 0;
    s->attr_eq = 0;
    s->quote = 0;
    s->attr_name[0] = 0;
}

static void attr_push(MarkupState *s, uint8_t c)
{
    if (s->attr_nlen < MARKUP_NAME_MAX - 1) {
        s->attr_name[s->attr_nlen++] = (char)c;
        s->attr_name[s->attr_nlen] = 0;
    }
    if (s->attr_len < 0xFFFFu) s->attr_len++;
}

static void attr_name_done(BrdDiag *d, MarkupState *s, bool html, bool emit)
{
    if (!html && qname_bad(s->attr_name, s->attr_nlen)) {
        uint32_t end = s->attr_off + (s->attr_len ? s->attr_len : 1u);
        add_span(d, (int)s->attr_row, s->attr_off, end,
                 BRD_DIAG_XML_INVALID_NAME, emit);
    }
}

static uint32_t tag_end(const MarkupState *s)
{
    if (s->name_end_row == s->name_row && s->name_end_off >= s->name_off)
        return s->name_end_off;
    return s->name_off + (s->name_len ? s->name_len : 1u);
}

static bool frame_name_eq(const MarkupFrame *f, const char *name, int len)
{
    return f->len == (uint8_t)len && memcmp(f->name, name, (size_t)len) == 0;
}

static bool start_closes(const MarkupFrame *top, const char *name, int len,
                         uint8_t kind)
{
    if (!(top->kind & MK_OPTIONAL)) return false;
    const char *t = top->name;
    int tl = top->len;
    if (name_eq(t, tl, "li")) return name_eq(name, len, "li");
    if (name_eq(t, tl, "dt") || name_eq(t, tl, "dd"))
        return name_eq(name, len, "dt") || name_eq(name, len, "dd");
    if (name_eq(t, tl, "p")) return (kind & MK_P_CLOSER) != 0;
    if (name_eq(t, tl, "rt") || name_eq(t, tl, "rp"))
        return name_eq(name, len, "rt") || name_eq(name, len, "rp");
    if (name_eq(t, tl, "optgroup")) return name_eq(name, len, "optgroup");
    if (name_eq(t, tl, "option"))
        return name_eq(name, len, "option") || name_eq(name, len, "optgroup");
    if (name_eq(t, tl, "thead") || name_eq(t, tl, "tbody"))
        return name_eq(name, len, "tbody") || name_eq(name, len, "tfoot");
    if (name_eq(t, tl, "tfoot")) return name_eq(name, len, "tbody");
    if (name_eq(t, tl, "tr"))
        return name_eq(name, len, "tr") || name_eq(name, len, "tbody")
            || name_eq(name, len, "tfoot");
    if (name_eq(t, tl, "td") || name_eq(t, tl, "th"))
        return name_eq(name, len, "td") || name_eq(name, len, "th")
            || name_eq(name, len, "tr") || name_eq(name, len, "tbody")
            || name_eq(name, len, "tfoot");
    if (name_eq(t, tl, "head")) {
        return !(name_eq(name, len, "base")
                 || name_eq(name, len, "basefont")
                 || name_eq(name, len, "bgsound")
                 || name_eq(name, len, "link")
                 || name_eq(name, len, "meta")
                 || name_eq(name, len, "title")
                 || name_eq(name, len, "style")
                 || name_eq(name, len, "script")
                 || name_eq(name, len, "noscript")
                 || name_eq(name, len, "template")
                 || name_eq(name, len, "head"));
    }
    /* The HTML parser closes an open caption/column group on the table
     * section and cell tags ("in caption" / "in column group" modes). */
    if (name_eq(t, tl, "caption")) {
        return name_eq(name, len, "caption") || name_eq(name, len, "colgroup")
            || name_eq(name, len, "tbody") || name_eq(name, len, "td")
            || name_eq(name, len, "tfoot") || name_eq(name, len, "th")
            || name_eq(name, len, "thead") || name_eq(name, len, "tr");
    }
    if (name_eq(t, tl, "colgroup")) {
        return name_eq(name, len, "caption") || name_eq(name, len, "col")
            || name_eq(name, len, "colgroup") || name_eq(name, len, "tbody")
            || name_eq(name, len, "td") || name_eq(name, len, "tfoot")
            || name_eq(name, len, "th") || name_eq(name, len, "thead")
            || name_eq(name, len, "tr");
    }
    return false;
}

/* Content model: child tag -> allowed enclosing parents. Checked against
 * the nearest enclosing frame; optional frames the parser would close and
 * unknown (custom) containers are skipped to avoid false positives. */
typedef struct {
    const char *name;
    const char *parents;   /* comma-separated allowed parent names */
} MarkupContentDef;

static const MarkupContentDef k_content[] = {
    { "caption", "table" },
    { "colgroup", "table" },
    { "dd", "dl" },
    { "dt", "dl" },
    { "legend", "fieldset" },
    { "li", "menu,ol,ul" },
    { "optgroup", "select" },
    { "option", "datalist,optgroup,select" },
    { "param", "object" },
    { "source", "audio,picture,video" },
    { "summary", "details" },
    { "tbody", "table" },
    { "td", "tr" },
    { "tfoot", "table" },
    { "th", "tr" },
    { "thead", "table" },
    { "tr", "table,tbody,tfoot,thead" },
    { "track", "audio,video" },
};

static const MarkupContentDef *content_def(const char *name, int len)
{
    int lo = 0, hi = (int)(sizeof(k_content) / sizeof(k_content[0])) - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        const MarkupContentDef *c = &k_content[mid];
        size_t clen = strlen(c->name);
        int n = len < (int)clen ? len : (int)clen;
        int cmp = memcmp(name, c->name, (size_t)n);
        if (cmp == 0) {
            if (len == (int)clen) return c;
            cmp = len < (int)clen ? -1 : 1;
        }
        if (cmp < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return NULL;
}

static bool parent_allowed(const char *parents, const char *name, int len)
{
    const char *p = parents;
    while (*p) {
        const char *e = p;
        while (*e && *e != ',') e++;
        size_t plen = (size_t)(e - p);
        if ((size_t)len == plen && memcmp(name, p, plen) == 0) return true;
        p = *e ? e + 1 : e;
    }
    return false;
}

static void check_content(BrdDiag *d, MarkupState *s, bool emit, int row,
                          uint32_t start, uint32_t end)
{
    const MarkupContentDef *c = content_def(s->name, s->name_len);
    if (!c || s->depth == 0) return;
    for (int k = s->depth - 1; k >= 0; k--) {
        const MarkupFrame *f = &s->stack[k];
        if (parent_allowed(c->parents, f->name, (int)f->len)) return;
        if (f->kind & MK_OPTIONAL) continue;
        if (tag_kind(f->name, (int)f->len) == 0) return;
        break;
    }
    if (emit)
        brd_diag_add_warn(d, (uint32_t)row, start, end,
                          BRD_DIAG_MARKUP_UNEXPECTED_TAG);
}

static void start_tag(BrdDiag *d, MarkupState *s, bool html, bool emit)
{
    uint8_t kind = html ? tag_kind(s->name, s->name_len) : 0;
    int row = (int)s->tag_row;
    uint32_t start = s->tag_off;
    uint32_t end = tag_end(s);

    if (!html && qname_bad(s->name, s->name_len))
        add_span(d, row, s->name_off,
                 s->name_off + (s->name_len ? s->name_len : 1u),
                 BRD_DIAG_XML_INVALID_NAME, emit);

    if (!html && s->depth == 0) {
        if (s->root_seen && s->root_closed)
            add_span(d, row, start, end, BRD_DIAG_XML_MULTIPLE_ROOTS, emit);
        else if (!s->root_seen)
            s->root_seen = 1;
    }
    if (html) {
        /* Checked before the implicit closes: the pop loop removes the
         * legitimate parent (tbody/tr before td), the walk below instead
         * skips optional frames itself. */
        check_content(d, s, emit, row, start, end);
        while (s->depth > 0 && start_closes(&s->stack[s->depth - 1],
                                            s->name, s->name_len, kind))
            s->depth--;
    }

    if (s->self_close) {
        if (!html && s->depth == 0 && s->root_seen && !s->root_closed)
            s->root_closed = 1;
        s->phase = MP_TEXT;
        return;
    }
    if (html && (kind & MK_VOID)) {
        s->phase = MP_TEXT;
        return;
    }
    if (s->depth >= MARKUP_DEPTH_MAX) {
        add_span(d, row, start, end, BRD_DIAG_MARKUP_NESTING_TOO_DEEP, emit);
        s->phase = MP_TEXT;
        return;
    }
    MarkupFrame *f = &s->stack[s->depth++];
    f->open_row = s->tag_row;
    f->open_off = s->tag_off;
    f->len = s->name_len;
    f->kind = kind;
    memcpy(f->name, s->name, (size_t)s->name_len);
    f->name[s->name_len] = 0;
    s->phase = (html && (kind & MK_RAW)) ? MP_RAW : MP_TEXT;
}

static void close_tag(BrdDiag *d, MarkupState *s, bool html, bool emit)
{
    int row = (int)s->tag_row;
    uint32_t start = s->tag_off;
    uint32_t end = tag_end(s);

    if (!html && qname_bad(s->name, s->name_len))
        add_span(d, row, s->name_off,
                 s->name_off + (s->name_len ? s->name_len : 1u),
                 BRD_DIAG_XML_INVALID_NAME, emit);

    uint8_t kind = html ? tag_kind(s->name, s->name_len) : 0;
    bool ignore = html && (kind & (MK_VOID | MK_OPTIONAL));
    if (s->depth == 0) {
        if (!ignore)
            add_span(d, row, start, end, BRD_DIAG_MARKUP_STRAY_CLOSE, emit);
        s->phase = MP_TEXT;
        return;
    }
    int k = s->depth - 1;
    while (k >= 0 && !frame_name_eq(&s->stack[k], s->name, s->name_len))
        k--;
    if (k < 0) {
        if (!ignore)
            add_span(d, row, start, end, BRD_DIAG_MARKUP_STRAY_CLOSE, emit);
    } else {
        bool clean = true;
        for (int i = k + 1; i < s->depth; i++) {
            if (!(html && (s->stack[i].kind & MK_OPTIONAL))) {
                clean = false;
                break;
            }
        }
        if (!clean)
            add_span(d, row, start, end, BRD_DIAG_MARKUP_MISMATCHED_CLOSE,
                     emit);
        s->depth = k;
        if (!html && s->depth == 0) s->root_closed = 1;
    }
    s->phase = MP_TEXT;
}

static void pop_raw(MarkupState *s)
{
    if (s->depth > 0) s->depth--;
    s->phase = MP_TEXT;
}

static void enter_entity(BrdDiag *d, MarkupState *s, int row, uint32_t pos,
                         MarkupPhase back)
{
    (void)d;
    s->entity_back = (uint8_t)back;
    s->entity_row = (uint32_t)row;
    s->entity_off = pos;
    s->entity_len = 0;
    s->phase = MP_ENTITY;
}

static void invalid_entity(BrdDiag *d, MarkupState *s, int row, uint32_t pos,
                           uint32_t row_len, bool emit)
{
    uint32_t end = s->entity_row == (uint32_t)row ? pos + 1
                                                  : s->entity_off + 1;
    if (end > row_len) end = row_len;
    if (end <= s->entity_off) end = s->entity_off + 1;
    add_span(d, (int)s->entity_row, s->entity_off, end,
             BRD_DIAG_XML_INVALID_ENTITY, emit);
    s->phase = s->entity_back;
}

static void markup_init(BrdDiag *d)
{
    MarkupState *s = mstate(d);
    memset(s, 0, sizeof(*s));
    s->phase = MP_TEXT;
}

static uint16_t markup_state_save(const BrdDiag *d, uint8_t *out)
{
    const MarkupState *s = (const MarkupState *)d->state;
    uint16_t n = 0;
    uint8_t flags = 0;
    if (s->self_close) flags |= 2u;
    if (s->attr_eq) flags |= 4u;
    if (s->root_seen) flags |= 8u;
    if (s->root_closed) flags |= 16u;
    if (s->text_out) flags |= 32u;
    if (s->comment_bad) flags |= 64u;
    if (s->raw_after_ws) flags |= 128u;
    out[n++] = s->phase;
    out[n++] = flags;
    out[n++] = s->quote;
    out[n++] = s->decl_quote;
    out[n++] = s->subset_depth;
    out[n++] = s->name_len;
    out[n++] = (uint8_t)(s->depth & 0xFF);
    out[n++] = (uint8_t)((s->depth >> 8) & 0xFF);
    if (n + s->name_len > BRD_DIAG_CKPT_BLOB_MAX) return 0;
    memcpy(out + n, s->name, s->name_len);
    n = (uint16_t)(n + s->name_len);
    for (int i = 0; i < s->depth; i++) {
        const MarkupFrame *f = &s->stack[i];
        if (n + 1u + f->len > BRD_DIAG_CKPT_BLOB_MAX) return 0;
        out[n++] = f->len;
        memcpy(out + n, f->name, f->len);
        n = (uint16_t)(n + f->len);
    }
    return n;
}

static void markup_state_restore(BrdDiag *d, const uint8_t *blob,
                                 uint16_t len, int row, uint32_t off)
{
    MarkupState *s = mstate(d);
    markup_init(d);
    if (!blob || len < MARKUP_CKPT_HDR) return;

    s->phase = blob[0];
    if (s->phase >= MP_COUNT) s->phase = MP_TEXT;
    uint8_t flags = blob[1];
    s->self_close = (flags & 2u) != 0;
    s->attr_eq = (flags & 4u) != 0;
    s->root_seen = (flags & 8u) != 0;
    s->root_closed = (flags & 16u) != 0;
    s->text_out = (flags & 32u) != 0;
    s->comment_bad = (flags & 64u) != 0;
    s->raw_after_ws = (flags & 128u) != 0;
    /* 0 means "not inside a quoted value"; canonicalizing it to '"' would
     * make the restored state differ from the checkpoint blob. */
    s->quote = (blob[2] == '\'' || blob[2] == '"') ? blob[2] : 0;
    s->decl_quote = (blob[3] == '\'' || blob[3] == '"') ? blob[3] : 0;
    s->subset_depth = blob[4];
    s->name_len = blob[5];
    if (s->name_len >= MARKUP_NAME_MAX) s->name_len = MARKUP_NAME_MAX - 1;
    uint32_t depth = (uint32_t)blob[6] | ((uint32_t)blob[7] << 8);
    if (depth > MARKUP_DEPTH_MAX) depth = MARKUP_DEPTH_MAX;

    uint32_t pos = MARKUP_CKPT_HDR;
    if (s->name_len && pos + s->name_len <= len) {
        memcpy(s->name, blob + pos, s->name_len);
        s->name[s->name_len] = 0;
        pos += s->name_len;
    } else {
        s->name_len = 0;
        s->name[0] = 0;
    }
    bool html = d->lang == BRD_DIAG_HTML;
    int parsed = 0;
    for (uint32_t i = 0; i < depth; i++) {
        if (pos >= len) break;
        uint8_t flen = blob[pos++];
        if (flen >= MARKUP_NAME_MAX) flen = MARKUP_NAME_MAX - 1;
        if (pos + flen > len) break;
        MarkupFrame *f = &s->stack[i];
        f->len = flen;
        memcpy(f->name, blob + pos, flen);
        f->name[flen] = 0;
        f->kind = html ? tag_kind(f->name, flen) : 0;
        f->open_row = (uint32_t)row;
        f->open_off = off;
        pos += flen;
        parsed++;
    }
    s->depth = parsed;

    if (s->depth == 0 && (s->phase == MP_RAW || s->phase == MP_RAW_LT
                          || s->phase == MP_RAW_NAME
                          || s->phase == MP_RAW_AFTER_NAME))
        s->phase = MP_TEXT;
    if (s->phase == MP_LT || s->phase == MP_LT_SLASH
        || s->phase == MP_LT_BANG)
        s->phase = MP_TEXT;
    if (s->phase == MP_TAG_NAME) s->phase = MP_TAG_AFTER_NAME;
    if (s->phase == MP_CLOSE_NAME) s->phase = MP_CLOSE_AFTER_NAME;
    if (s->phase == MP_ATTR_NAME) s->phase = MP_ATTR_AFTER_NAME;
    if (s->phase == MP_ATTR_UVALUE) s->phase = MP_TAG_AFTER_NAME;
    if (s->phase == MP_RAW_LT || s->phase == MP_RAW_NAME) s->phase = MP_RAW;
    if (s->phase >= MP_ENTITY && s->phase <= MP_ENTITY_HEX)
        s->phase = MP_TEXT;

    s->tag_row = (uint32_t)row;
    s->tag_off = off;
    s->name_row = (uint32_t)row;
    s->name_off = off;
    s->name_end_row = (uint32_t)row;
    s->name_end_off = off + (s->name_len ? s->name_len : 1u);
    s->comment_row = (uint32_t)row;
    s->comment_off = off;
    s->dash_row = (uint32_t)row;
    s->dash_off = off;
    s->entity_row = (uint32_t)row;
    s->entity_off = off;
    s->attr_row = (uint32_t)row;
    s->attr_off = off;
}

static void markup_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                        uint32_t len, bool emit)
{
    MarkupState *s = mstate(d);
    bool html = d->lang == BRD_DIAG_HTML;
    uint32_t i = 0;

    while (i < len) {
        uint8_t c = p[i];
        uint32_t pos = off + i;
        switch ((MarkupPhase)s->phase) {
        case MP_TEXT:
            if (c == '<') {
                s->tag_row = (uint32_t)row;
                s->tag_off = pos;
                s->name_len = 0;
                s->name[0] = 0;
                s->self_close = 0;
                s->attr_eq = 0;
                s->text_out = 0;
                s->phase = MP_LT;
                i++;
                break;
            }
            if (!html && s->depth == 0) {
                /* One span per text run; whitespace does not split it. */
                if (!is_space(c) && !s->text_out) {
                    add_span(d, row, pos, pos + 1,
                             BRD_DIAG_XML_TEXT_OUTSIDE_ROOT, emit);
                    s->text_out = 1;
                }
                i++;
                break;
            }
            if (!html && c == '&') {
                enter_entity(d, s, row, pos, MP_TEXT);
                i++;
                break;
            }
            i++;
            break;

        case MP_LT:
            if (c == '/') {
                s->phase = MP_LT_SLASH;
                i++;
            } else if (c == '!') {
                s->phase = MP_LT_BANG;
                s->match_kind = 0;
                s->match_pos = 0;
                i++;
            } else if (c == '?') {
                s->comment_row = s->tag_row;
                s->comment_off = s->tag_off;
                s->phase = html ? MP_DECL : MP_PI;
                i++;
            } else if (is_name_start(c, !html)) {
                name_reset(s, (uint32_t)row, pos);
                name_push(s, c, html);
                s->phase = MP_TAG_NAME;
                i++;
            } else {
                if (!html)
                    add_span(d, row, s->tag_off, s->tag_off + 1,
                             BRD_DIAG_MARKUP_INVALID_LT, emit);
                s->phase = MP_TEXT;
                i++;
            }
            break;

        case MP_LT_SLASH:
            if (is_name_start(c, !html)) {
                name_reset(s, (uint32_t)row, pos);
                name_push(s, c, html);
                s->phase = MP_CLOSE_NAME;
            } else {
                if (!html)
                    add_span(d, row, s->tag_off, s->tag_off + 1,
                             BRD_DIAG_MARKUP_INVALID_LT, emit);
                s->phase = MP_TEXT;
            }
            i++;
            break;

        case MP_LT_BANG:
            if (s->match_kind == 0) {
                if (c == '-') {
                    s->match_kind = 1;
                    s->match_pos = 1;
                    i++;
                } else if (c == '[') {
                    s->match_kind = 2;
                    s->match_pos = 1;
                    i++;
                } else {
                    s->comment_row = s->tag_row;
                    s->comment_off = s->tag_off;
                    s->phase = MP_DECL;
                }
                break;
            }
            if (s->match_kind == 1) {
                if (c == '-') {
                    s->comment_row = s->tag_row;
                    s->comment_off = s->tag_off;
                    s->comment_bad = 0;
                    s->phase = MP_COMMENT;
                    i++;
                } else {
                    s->comment_row = s->tag_row;
                    s->comment_off = s->tag_off;
                    s->phase = MP_DECL;
                }
                break;
            }
            {
                static const char k_cdata[] = "CDATA[";
                int idx = (int)s->match_pos - 1;
                if (idx >= 0 && idx < 6 && c == (uint8_t)k_cdata[idx]) {
                    s->match_pos++;
                    i++;
                    if (s->match_pos == 7) {
                        s->comment_row = s->tag_row;
                        s->comment_off = s->tag_off;
                        s->phase = MP_CDATA;
                        if (!html && s->depth == 0)
                            add_span(d, row, s->tag_off, s->tag_off + 1,
                                     BRD_DIAG_XML_TEXT_OUTSIDE_ROOT, emit);
                    }
                } else {
                    s->comment_row = s->tag_row;
                    s->comment_off = s->tag_off;
                    s->phase = MP_DECL;
                }
            }
            break;

        case MP_TAG_NAME:
            if (is_name_char(c, !html)) {
                name_push(s, c, html);
                i++;
            } else if (is_space(c)) {
                s->name_end_row = (uint32_t)row;
                s->name_end_off = pos;
                s->phase = MP_TAG_AFTER_NAME;
                i++;
            } else if (c == '/') {
                s->name_end_row = (uint32_t)row;
                s->name_end_off = pos;
                s->phase = MP_TAG_SLASH;
                i++;
            } else if (c == '>') {
                s->name_end_row = (uint32_t)row;
                s->name_end_off = pos;
                i++;
                start_tag(d, s, html, emit);
            } else if (html) {
                name_push(s, c, html);
                i++;
            } else {
                add_span(d, row, pos, pos + 1,
                         BRD_DIAG_XML_INVALID_NAME, emit);
                i++;
            }
            break;

        case MP_CLOSE_NAME:
            if (is_name_char(c, !html)) {
                name_push(s, c, html);
                i++;
            } else if (is_space(c)) {
                s->name_end_row = (uint32_t)row;
                s->name_end_off = pos;
                s->phase = MP_CLOSE_AFTER_NAME;
                i++;
            } else if (c == '>') {
                s->name_end_row = (uint32_t)row;
                s->name_end_off = pos;
                i++;
                close_tag(d, s, html, emit);
            } else if (html) {
                if (c != '/') name_push(s, c, html);
                i++;
            } else {
                add_span(d, row, pos, pos + 1,
                         BRD_DIAG_XML_INVALID_NAME, emit);
                i++;
            }
            break;

        case MP_TAG_AFTER_NAME:
            if (is_space(c)) {
                i++;
            } else if (c == '>') {
                i++;
                start_tag(d, s, html, emit);
            } else if (c == '/') {
                s->phase = MP_TAG_SLASH;
                i++;
            } else if (c == '=') {
                add_span(d, row, pos, pos + 1,
                         BRD_DIAG_MARKUP_INVALID_ATTR, emit);
                i++;
            } else {
                attr_reset(s, (uint32_t)row, pos);
                attr_push(s, c);
                if (!html && !is_name_char(c, true))
                    add_span(d, row, pos, pos + 1,
                             BRD_DIAG_MARKUP_INVALID_ATTR, emit);
                s->phase = MP_ATTR_NAME;
                i++;
            }
            break;

        case MP_CLOSE_AFTER_NAME:
            if (is_space(c)) {
                i++;
            } else if (c == '>') {
                i++;
                close_tag(d, s, html, emit);
            } else {
                i++;
            }
            break;

        case MP_ATTR_NAME:
            if (c == '=') {
                attr_name_done(d, s, html, emit);
                s->attr_eq = 1;
                s->phase = MP_ATTR_VALUE;
                i++;
            } else if (is_space(c)) {
                attr_name_done(d, s, html, emit);
                s->phase = MP_ATTR_AFTER_NAME;
                i++;
            } else if (c == '/') {
                attr_name_done(d, s, html, emit);
                if (!html && !s->attr_eq)
                    add_span(d, (int)s->attr_row, s->attr_off,
                             s->attr_off + (s->attr_len ? s->attr_len : 1u),
                             BRD_DIAG_MARKUP_INVALID_ATTR, emit);
                s->phase = MP_TAG_SLASH;
                i++;
            } else if (c == '>') {
                attr_name_done(d, s, html, emit);
                if (!html && !s->attr_eq)
                    add_span(d, (int)s->attr_row, s->attr_off,
                             s->attr_off + (s->attr_len ? s->attr_len : 1u),
                             BRD_DIAG_MARKUP_INVALID_ATTR, emit);
                i++;
                start_tag(d, s, html, emit);
            } else {
                if (!html && !is_name_char(c, true))
                    add_span(d, row, pos, pos + 1,
                             BRD_DIAG_MARKUP_INVALID_ATTR, emit);
                attr_push(s, c);
                i++;
            }
            break;

        case MP_ATTR_AFTER_NAME:
            if (is_space(c)) {
                i++;
            } else if (c == '=') {
                s->attr_eq = 1;
                s->phase = MP_ATTR_VALUE;
                i++;
            } else if (c == '/') {
                if (!html)
                    add_span(d, (int)s->attr_row, s->attr_off,
                             s->attr_off + (s->attr_len ? s->attr_len : 1u),
                             BRD_DIAG_MARKUP_INVALID_ATTR, emit);
                s->phase = MP_TAG_SLASH;
                i++;
            } else if (c == '>') {
                if (!html)
                    add_span(d, (int)s->attr_row, s->attr_off,
                             s->attr_off + (s->attr_len ? s->attr_len : 1u),
                             BRD_DIAG_MARKUP_INVALID_ATTR, emit);
                i++;
                start_tag(d, s, html, emit);
            } else {
                if (!html)
                    add_span(d, (int)s->attr_row, s->attr_off,
                             s->attr_off + (s->attr_len ? s->attr_len : 1u),
                             BRD_DIAG_MARKUP_INVALID_ATTR, emit);
                attr_reset(s, (uint32_t)row, pos);
                attr_push(s, c);
                s->phase = MP_ATTR_NAME;
                i++;
            }
            break;

        case MP_ATTR_VALUE:
            if (is_space(c)) {
                i++;
            } else if (c == '"' || c == '\'') {
                s->quote = c;
                s->phase = MP_ATTR_QVALUE;
                i++;
            } else if (c == '>') {
                if (!html)
                    add_span(d, (int)s->attr_row, s->attr_off,
                             s->attr_off + (s->attr_len ? s->attr_len : 1u),
                             BRD_DIAG_MARKUP_INVALID_ATTR, emit);
                i++;
                start_tag(d, s, html, emit);
            } else if (c == '/') {
                if (!html)
                    add_span(d, (int)s->attr_row, s->attr_off,
                             s->attr_off + (s->attr_len ? s->attr_len : 1u),
                             BRD_DIAG_MARKUP_INVALID_ATTR, emit);
                s->phase = MP_TAG_SLASH;
                i++;
            } else {
                if (!html)
                    add_span(d, row, pos, pos + 1,
                             BRD_DIAG_XML_UNQUOTED_ATTR, emit);
                s->attr_row = (uint32_t)row;
                s->attr_off = pos;
                s->phase = MP_ATTR_UVALUE;
            }
            break;

        case MP_ATTR_QVALUE:
            if (c == s->quote) {
                s->phase = MP_TAG_AFTER_NAME;
                i++;
            } else if (!html && c == '&') {
                enter_entity(d, s, row, pos, MP_ATTR_QVALUE);
                i++;
            } else if (!html && c == '<') {
                add_span(d, row, pos, pos + 1,
                         BRD_DIAG_MARKUP_INVALID_LT, emit);
                i++;
            } else {
                i++;
            }
            break;

        case MP_ATTR_UVALUE:
            if (is_space(c)) {
                s->phase = MP_TAG_AFTER_NAME;
                i++;
            } else if (c == '>' || c == '/') {
                s->phase = MP_TAG_AFTER_NAME;
            } else {
                i++;
            }
            break;

        case MP_TAG_SLASH:
            if (c == '>') {
                s->self_close = 1;
                i++;
                start_tag(d, s, html, emit);
            } else if (is_space(c)) {
                i++;
            } else {
                if (!html)
                    add_span(d, row, pos, pos + 1,
                             BRD_DIAG_MARKUP_INVALID_ATTR, emit);
                s->phase = MP_TAG_AFTER_NAME;
                i++;
            }
            break;

        case MP_COMMENT:
            if (c == '-') {
                s->dash_row = (uint32_t)row;
                s->dash_off = pos;
                s->phase = MP_COMMENT_DASH;
            }
            i++;
            break;

        case MP_COMMENT_DASH:
            if (c == '-') {
                s->phase = MP_COMMENT_END;
            } else {
                s->phase = MP_COMMENT;
                break;
            }
            i++;
            break;

        case MP_COMMENT_END:
            if (c == '>') {
                s->phase = MP_TEXT;
                i++;
            } else if (c == '-') {
                i++;
            } else {
                if (!html && !s->comment_bad) {
                    add_span(d, (int)s->dash_row, s->dash_off,
                             s->dash_off + 2, BRD_DIAG_XML_INVALID_COMMENT,
                             emit);
                    s->comment_bad = 1;
                }
                s->phase = MP_COMMENT;
            }
            break;

        case MP_CDATA:
            if (c == ']') s->phase = MP_CDATA_B1;
            i++;
            break;

        case MP_CDATA_B1:
            if (c == ']') {
                s->phase = MP_CDATA_B2;
                i++;
            } else {
                s->phase = MP_CDATA;
            }
            break;

        case MP_CDATA_B2:
            if (c == '>') {
                s->phase = MP_TEXT;
                i++;
            } else if (c == ']') {
                i++;
            } else {
                s->phase = MP_CDATA;
            }
            break;

        case MP_PI:
            if (c == '?') {
                s->phase = MP_PI_Q;
                i++;
            } else {
                i++;
            }
            break;

        case MP_PI_Q:
            if (c == '>') {
                s->phase = MP_TEXT;
                i++;
            } else {
                s->phase = MP_PI;
            }
            break;

        case MP_DECL:
            if (c == '"' || c == '\'') {
                s->decl_quote = c;
                s->phase = MP_DECL_Q;
                i++;
            } else if (!html && c == '[') {
                if (s->subset_depth < 255) s->subset_depth++;
                i++;
            } else if (!html && c == ']') {
                if (s->subset_depth > 0) s->subset_depth--;
                i++;
            } else if (c == '>') {
                i++;
                if (html || s->subset_depth == 0) s->phase = MP_TEXT;
            } else {
                i++;
            }
            break;

        case MP_DECL_Q:
            if (c == s->decl_quote) s->phase = MP_DECL;
            i++;
            break;

        case MP_RAW: {
            if (s->depth == 0) {
                s->phase = MP_TEXT;
                break;
            }
            const uint8_t *lt = (const uint8_t *)memchr(p + i, '<', len - i);
            if (!lt) {
                i = len;
                break;
            }
            i = (uint32_t)(lt - p);
            s->tag_row = (uint32_t)row;
            s->tag_off = off + i;
            s->phase = MP_RAW_LT;
            i++;
            break;
        }

        case MP_RAW_LT:
            if (c == '/') {
                s->raw_match_pos = 0;
                s->phase = MP_RAW_NAME;
                i++;
            } else {
                s->phase = MP_RAW;
            }
            break;

        case MP_RAW_NAME: {
            if (s->depth == 0) {
                s->phase = MP_TEXT;
                break;
            }
            const MarkupFrame *top = &s->stack[s->depth - 1];
            uint8_t lc = html ? ascii_lower(c) : c;
            if (s->raw_match_pos < top->len
                && lc == (uint8_t)top->name[s->raw_match_pos]) {
                s->raw_match_pos++;
                i++;
                if (s->raw_match_pos == top->len) {
                    s->phase = MP_RAW_AFTER_NAME;
                    s->raw_after_ws = 0;
                }
            } else {
                s->phase = MP_RAW;
            }
            break;
        }

        case MP_RAW_AFTER_NAME:
            if (!s->raw_after_ws) {
                if (is_space(c)) {
                    s->raw_after_ws = 1;
                    i++;
                } else if (c == '>') {
                    i++;
                    pop_raw(s);
                } else if (c == '/') {
                    s->raw_after_ws = 1;
                    i++;
                } else {
                    s->phase = MP_RAW;
                }
            } else {
                if (c == '>') {
                    i++;
                    pop_raw(s);
                } else {
                    i++;
                }
            }
            break;

        case MP_ENTITY:
            if (c == '#') {
                s->entity_len = 0;
                s->phase = MP_ENTITY_DEC;
                i++;
            } else if (is_name_start(c, true)) {
                s->entity_len = 1;
                s->phase = MP_ENTITY_NAME;
                i++;
            } else {
                invalid_entity(d, s, row, pos, len, emit);
            }
            break;

        case MP_ENTITY_NAME:
            if (is_name_char(c, true) && s->entity_len < MARKUP_ENTITY_MAX) {
                s->entity_len++;
                i++;
            } else if (c == ';' && s->entity_len > 0) {
                s->phase = s->entity_back;
                i++;
            } else {
                invalid_entity(d, s, row, pos, len, emit);
            }
            break;

        case MP_ENTITY_DEC:
            if (s->entity_len == 0 && (c == 'x' || c == 'X')) {
                s->phase = MP_ENTITY_HEX;
                i++;
            } else if (c >= '0' && c <= '9'
                       && s->entity_len < MARKUP_ENTITY_MAX) {
                s->entity_len++;
                i++;
            } else if (c == ';' && s->entity_len > 0) {
                s->phase = s->entity_back;
                i++;
            } else {
                invalid_entity(d, s, row, pos, len, emit);
            }
            break;

        case MP_ENTITY_HEX:
            if (((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')
                 || (c >= 'A' && c <= 'F'))
                && s->entity_len < MARKUP_ENTITY_MAX) {
                s->entity_len++;
                i++;
            } else if (c == ';' && s->entity_len > 0) {
                s->phase = s->entity_back;
                i++;
            } else {
                invalid_entity(d, s, row, pos, len, emit);
            }
            break;

        default:
            s->phase = MP_TEXT;
            i++;
            break;
        }
    }
}

static void markup_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    MarkupState *s = mstate(d);
    bool html = d->lang == BRD_DIAG_HTML;
    s->text_out = 0;
    switch ((MarkupPhase)s->phase) {
    case MP_LT:
    case MP_LT_SLASH:
        if (!html)
            add_span(d, row, s->tag_off, s->tag_off + 1,
                     BRD_DIAG_MARKUP_INVALID_LT, emit);
        s->phase = MP_TEXT;
        break;
    case MP_LT_BANG:
        s->comment_row = s->tag_row;
        s->comment_off = s->tag_off;
        s->phase = MP_DECL;
        break;
    case MP_TAG_NAME:
        s->name_end_row = (uint32_t)row;
        s->name_end_off = len;
        s->phase = MP_TAG_AFTER_NAME;
        break;
    case MP_CLOSE_NAME:
        s->name_end_row = (uint32_t)row;
        s->name_end_off = len;
        s->phase = MP_CLOSE_AFTER_NAME;
        break;
    case MP_ATTR_NAME:
        attr_name_done(d, s, html, emit);
        s->phase = MP_ATTR_AFTER_NAME;
        break;
    case MP_ATTR_UVALUE:
        s->phase = MP_TAG_AFTER_NAME;
        break;
    case MP_COMMENT_DASH:
    case MP_COMMENT_END:
        s->phase = MP_COMMENT;
        break;
    case MP_CDATA_B1:
    case MP_CDATA_B2:
        s->phase = MP_CDATA;
        break;
    case MP_PI_Q:
        s->phase = MP_PI;
        break;
    case MP_RAW_LT:
    case MP_RAW_NAME:
        s->phase = MP_RAW;
        break;
    case MP_ENTITY:
    case MP_ENTITY_NAME:
    case MP_ENTITY_DEC:
    case MP_ENTITY_HEX:
        invalid_entity(d, s, row, len, len, emit);
        break;
    default:
        break;
    }
}

static void markup_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    MarkupState *s = mstate(d);
    bool html = d->lang == BRD_DIAG_HTML;
    (void)row;
    (void)col;
    switch ((MarkupPhase)s->phase) {
    case MP_LT:
    case MP_LT_SLASH:
        if (!html)
            add_eof_span(d, (int)s->tag_row, s->tag_off, s->tag_off + 1,
                         BRD_DIAG_MARKUP_INVALID_LT, emit);
        break;
    case MP_LT_BANG:
        add_eof_span(d, (int)s->tag_row, s->tag_off, s->tag_off + 1,
                     BRD_DIAG_MARKUP_UNTERMINATED_DECL, emit);
        break;
    case MP_TAG_NAME:
    case MP_CLOSE_NAME:
    case MP_TAG_AFTER_NAME:
    case MP_CLOSE_AFTER_NAME:
    case MP_ATTR_NAME:
    case MP_ATTR_AFTER_NAME:
    case MP_ATTR_VALUE:
    case MP_ATTR_QVALUE:
    case MP_ATTR_UVALUE:
    case MP_TAG_SLASH:
        add_eof_span(d, (int)s->tag_row, s->tag_off, s->tag_off + 1,
                     BRD_DIAG_MARKUP_UNTERMINATED_TAG, emit);
        break;
    case MP_COMMENT:
    case MP_COMMENT_DASH:
    case MP_COMMENT_END:
        add_eof_span(d, (int)s->comment_row, s->comment_off,
                     s->comment_off + 1, BRD_DIAG_MARKUP_UNTERMINATED_COMMENT,
                     emit);
        break;
    case MP_CDATA:
    case MP_CDATA_B1:
    case MP_CDATA_B2:
        add_eof_span(d, (int)s->comment_row, s->comment_off,
                     s->comment_off + 1, BRD_DIAG_MARKUP_UNTERMINATED_CDATA,
                     emit);
        break;
    case MP_PI:
    case MP_PI_Q:
        add_eof_span(d, (int)s->comment_row, s->comment_off,
                     s->comment_off + 1, BRD_DIAG_MARKUP_UNTERMINATED_PI,
                     emit);
        break;
    case MP_DECL:
    case MP_DECL_Q:
        add_eof_span(d, (int)s->comment_row, s->comment_off,
                     s->comment_off + 1, BRD_DIAG_MARKUP_UNTERMINATED_DECL,
                     emit);
        break;
    case MP_ENTITY:
    case MP_ENTITY_NAME:
    case MP_ENTITY_DEC:
    case MP_ENTITY_HEX:
        add_eof_span(d, (int)s->entity_row, s->entity_off,
                     s->entity_off + 1, BRD_DIAG_XML_INVALID_ENTITY, emit);
        break;
    default:
        break;
    }

    for (int i = s->depth - 1; i >= 0; i--) {
        const MarkupFrame *f = &s->stack[i];
        if (html && (f->kind & MK_OPTIONAL)) continue;
        uint32_t end = f->open_off + 1u + f->len;
        add_eof_span(d, (int)f->open_row, f->open_off, end,
                     BRD_DIAG_MARKUP_UNCLOSED_TAG, emit);
    }
}

static const BrdDiagImpl k_markup_impl = {
    .state_size = sizeof(MarkupState),
    .init = markup_init,
    .scan = markup_scan,
    .row_end = markup_row_end,
    .eof = markup_eof,
    .state_save = markup_state_save,
    .state_restore = markup_state_restore,
};

bool brd_diag_markup_tags_sorted(void)
{
    for (size_t i = 1; i < sizeof(k_tags) / sizeof(k_tags[0]); i++)
        if (strcmp(k_tags[i - 1].name, k_tags[i].name) >= 0) return false;
    return true;
}

bool brd_diag_markup_content_sorted(void)
{
    for (size_t i = 1; i < sizeof(k_content) / sizeof(k_content[0]); i++)
        if (strcmp(k_content[i - 1].name, k_content[i].name) >= 0) return false;
    return true;
}

const BrdDiagImpl *brd_diag_html_impl(void)
{
    return &k_markup_impl;
}

const BrdDiagImpl *brd_diag_xml_impl(void)
{
    return &k_markup_impl;
}
