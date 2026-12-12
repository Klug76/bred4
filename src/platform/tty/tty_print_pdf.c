#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "platform/tty/tty_print_pdf.h"

typedef struct {
    uint8_t *data;
    uint32_t len, cap;
    bool err;
} TtyBuf;

typedef struct {
    uint8_t *data;
    uint32_t len;
} TtyPdfPage;

typedef struct {
    uint16_t gid;
    uint16_t adv;
    uint32_t cp;
} TtyPdfUsed;

struct TtyPrintPdf {
    const TtyPrintFont *font;
    char name[64];
    double page_w, page_h, font_pt;
    uint16_t dw;
    uint8_t r, g, b;
    bool color_on;
    bool page_open;
    bool err;
    TtyBuf cur;
    TtyPdfPage *pages;
    uint32_t npages, cap_pages;
    TtyPdfUsed *used;
    uint32_t nused, cap_used;
};

/* Test seam: count buffer growth and fail a chosen ordinal. The writer
 * runs on one thread and only tests arm the hook. */
static uint32_t g_alloc_fail_at;
static uint32_t g_alloc_count;

void tty_print_pdf_debug_fail_alloc_at(uint32_t n)
{
    g_alloc_fail_at = n;
    g_alloc_count = 0;
}

uint32_t tty_print_pdf_debug_alloc_count(void)
{
    return g_alloc_count;
}

static void buf_bytes(TtyBuf *b, const void *src, uint32_t n)
{
    if (b->err)
        return;
    if (n > UINT32_MAX - b->len) {
        b->err = true;
        return;
    }
    uint32_t need = b->len + n;
    if (need > b->cap) {
        g_alloc_count++;
        if (g_alloc_fail_at && g_alloc_count == g_alloc_fail_at) {
            b->err = true;
            return;
        }
        uint32_t cap = b->cap ? b->cap : 4096;
        while (cap < need) {
            if (cap > UINT32_MAX / 2) {
                cap = need;
                break;
            }
            cap *= 2;
        }
        uint8_t *p = realloc(b->data, cap);
        if (!p) {
            b->err = true;
            return;
        }
        b->data = p;
        b->cap = cap;
    }
    memcpy(b->data + b->len, src, n);
    b->len = need;
}

static void buf_str(TtyBuf *b, const char *s)
{
    buf_bytes(b, s, (uint32_t)strlen(s));
}

static void buf_uint(TtyBuf *b, uint32_t v)
{
    char s[16];
    uint32_t n = 0;
    do {
        s[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    for (uint32_t i = 0; i < n / 2; i++) {
        char t = s[i];
        s[i] = s[n - 1 - i];
        s[n - 1 - i] = t;
    }
    buf_bytes(b, s, n);
}

static void buf_int(TtyBuf *b, int32_t v)
{
    int64_t n = v;
    if (n < 0) {
        buf_str(b, "-");
        n = -n;
    }
    buf_uint(b, (uint32_t)n);
}

static void buf_fixed(TtyBuf *b, double v)
{
    char s[32];
    uint32_t n = 0;
    bool neg = v < 0;
    long long scaled;
    if (neg)
        v = -v;
    if (v > 1e9) {
        b->err = true;
        return;
    }
    scaled = (long long)(v * 100.0 + 0.5);
    if (neg && scaled) {
        s[n++] = '-';
    }
    char ip[16];
    uint32_t in = 0;
    long long whole = scaled / 100;
    do {
        ip[in++] = (char)('0' + (int)(whole % 10));
        whole /= 10;
    } while (whole);
    while (in)
        s[n++] = ip[--in];
    s[n++] = '.';
    s[n++] = (char)('0' + (int)(scaled / 10 % 10));
    s[n++] = (char)('0' + (int)(scaled % 10));
    buf_bytes(b, s, n);
}

static void buf_hex4(TtyBuf *b, uint16_t v)
{
    static const char hex[] = "0123456789ABCDEF";
    char s[4];
    s[0] = hex[v >> 12 & 0xF];
    s[1] = hex[v >> 8 & 0xF];
    s[2] = hex[v >> 4 & 0xF];
    s[3] = hex[v & 0xF];
    buf_bytes(b, s, 4);
}

static void buf_cp16(TtyBuf *b, uint32_t cp)
{
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu))
        cp = 0xFFFDu;
    if (cp >= 0x10000u) {
        uint32_t v = cp - 0x10000u;
        buf_hex4(b, (uint16_t)(0xD800u + (v >> 10)));
        buf_hex4(b, (uint16_t)(0xDC00u + (v & 0x3FFu)));
    } else {
        buf_hex4(b, (uint16_t)cp);
    }
}

static void buf_free(TtyBuf *b)
{
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
    b->err = false;
}

/* Font units to PDF glyph space (1000 units per em). */
static uint16_t adv1000(const TtyPrintFont *f, uint16_t adv)
{
    uint32_t v = (uint32_t)adv * 1000u + f->units_per_em / 2u;
    return (uint16_t)(v / f->units_per_em);
}

static bool grow_pages(TtyPrintPdf *p)
{
    if (p->npages < p->cap_pages)
        return true;
    uint32_t cap = p->cap_pages ? p->cap_pages * 2 : 8;
    TtyPdfPage *v = realloc(p->pages, (size_t)cap * sizeof *v);
    if (!v)
        return false;
    p->pages = v;
    p->cap_pages = cap;
    return true;
}

static TtyPdfUsed *used_find(TtyPrintPdf *p, uint16_t gid, uint32_t *adv)
{
    for (uint32_t i = 0; i < p->nused; i++) {
        if (p->used[i].gid == gid) {
            *adv = p->used[i].adv;
            return &p->used[i];
        }
    }
    if (p->nused == p->cap_used) {
        uint32_t cap = p->cap_used ? p->cap_used * 2 : 64;
        TtyPdfUsed *v = realloc(p->used, (size_t)cap * sizeof *v);
        if (!v)
            return NULL;
        p->used = v;
        p->cap_used = cap;
    }
    TtyPdfUsed *u = &p->used[p->nused++];
    u->gid = gid;
    u->adv = adv1000(p->font, tty_print_font_advance(p->font, gid));
    u->cp = 0;
    *adv = u->adv;
    return u;
}

TtyPrintPdf *tty_print_pdf_create(const TtyPrintFont *font,
                                  const char *font_name,
                                  double page_w, double page_h,
                                  double font_pt)
{
    if (!font || !font_name || !font_name[0] || page_w <= 0 || page_h <= 0
        || font_pt <= 0
        || strlen(font_name) >= sizeof(((TtyPrintPdf *)0)->name))
        return NULL;
    TtyPrintPdf *p = calloc(1, sizeof *p);
    if (!p)
        return NULL;
    p->font = font;
    memcpy(p->name, font_name, strlen(font_name));
    p->page_w = page_w;
    p->page_h = page_h;
    p->font_pt = font_pt;
    {
        uint16_t space = tty_print_font_gid(font, 0x20);
        uint16_t adv = space ? tty_print_font_advance(font, space) : 0;
        if (!adv)
            adv = font->advance_max;
        p->dw = adv1000(font, adv);
    }
    if (p->dw == 0)
        p->dw = 500;
    return p;
}

void tty_print_pdf_destroy(TtyPrintPdf *p)
{
    if (!p)
        return;
    buf_free(&p->cur);
    for (uint32_t i = 0; i < p->npages; i++)
        free(p->pages[i].data);
    free(p->pages);
    free(p->used);
    free(p);
}

void tty_print_pdf_page_begin(TtyPrintPdf *p)
{
    if (!p || p->err)
        return;
    if (p->page_open) {
        tty_print_pdf_page_end(p);
        if (p->err)
            return;
    }
    p->cur.len = 0;
    p->color_on = false;
    p->r = p->g = p->b = 0;
    buf_str(&p->cur, "BT\n/F1 ");
    buf_fixed(&p->cur, p->font_pt);
    buf_str(&p->cur, " Tf\n");
    if (p->cur.err) {
        p->err = true;
        return;
    }
    p->page_open = true;
}

void tty_print_pdf_page_end(TtyPrintPdf *p)
{
    if (!p || p->err || !p->page_open)
        return;
    buf_str(&p->cur, "ET\n");
    if (p->cur.err) {
        p->err = true;
        return;
    }
    if (!grow_pages(p)) {
        p->err = true;
        return;
    }
    p->pages[p->npages].data = p->cur.data;
    p->pages[p->npages].len = p->cur.len;
    p->npages++;
    p->cur.data = NULL;
    p->cur.len = p->cur.cap = 0;
    p->page_open = false;
}

bool tty_print_pdf_set_color(TtyPrintPdf *p, uint8_t r, uint8_t g, uint8_t b)
{
    if (!p || p->err)
        return false;
    if (!p->page_open)
        tty_print_pdf_page_begin(p);
    if (p->err)
        return false;
    if (p->r == r && p->g == g && p->b == b
        && (p->color_on || (r == 0 && g == 0 && b == 0)))
        return true;
    buf_uint(&p->cur, r);
    buf_str(&p->cur, " ");
    buf_uint(&p->cur, g);
    buf_str(&p->cur, " ");
    buf_uint(&p->cur, b);
    buf_str(&p->cur, " rg\n");
    p->color_on = true;
    p->r = r;
    p->g = g;
    p->b = b;
    if (p->cur.err) {
        p->err = true;
        return false;
    }
    return true;
}

bool tty_print_pdf_glyph(TtyPrintPdf *p, double x, double y,
                         uint16_t gid, uint32_t cp)
{
    if (!p || p->err)
        return false;
    if (!p->page_open)
        tty_print_pdf_page_begin(p);
    if (p->err)
        return false;
    uint32_t adv;
    TtyPdfUsed *u = used_find(p, gid, &adv);
    if (!u) {
        p->err = true;
        return false;
    }
    if (u->cp == 0 && gid != 0)
        u->cp = cp;
    buf_str(&p->cur, "1 0 0 1 ");
    buf_fixed(&p->cur, x);
    buf_str(&p->cur, " ");
    buf_fixed(&p->cur, y);
    buf_str(&p->cur, " Tm <");
    buf_hex4(&p->cur, gid);
    buf_str(&p->cur, "> Tj\n");
    if (p->cur.err) {
        p->err = true;
        return false;
    }
    return true;
}

static void obj_begin(TtyBuf *out, uint32_t *offs, uint32_t id)
{
    offs[id] = out->len;
    buf_uint(out, id);
    buf_str(out, " 0 obj\n");
}

static void obj_end(TtyBuf *out)
{
    buf_str(out, "endobj\n");
}

static void obj_stream(TtyBuf *out, uint32_t *offs, uint32_t id,
                       const uint8_t *data, uint32_t len, bool font_file,
                       uint32_t length1)
{
    obj_begin(out, offs, id);
    buf_str(out, "<< /Length ");
    buf_uint(out, len);
    if (font_file) {
        buf_str(out, " /Length1 ");
        buf_uint(out, length1);
    }
    buf_str(out, " >>\nstream\n");
    buf_bytes(out, data, len);
    buf_str(out, "\nendstream\n");
    obj_end(out);
}

static void write_tounicode(TtyPrintPdf *p, TtyBuf *out)
{
    buf_str(out, "/CIDInit /ProcSet findresource begin\n"
                 "12 dict begin\nbegincmap\n"
                 "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS)"
                 " /Supplement 0 >> def\n"
                 "/CMapName /Adobe-Identity-UCS def\n"
                 "/CMapType 2 def\n"
                 "1 begincodespacerange\n<0000> <FFFF>\n"
                 "endcodespacerange\n");
    uint32_t done = 0;
    while (done < p->nused) {
        uint32_t chunk = p->nused - done;
        if (chunk > 100)
            chunk = 100;
        buf_uint(out, chunk);
        buf_str(out, " beginbfchar\n");
        for (uint32_t i = done; i < done + chunk; i++) {
            buf_str(out, "<");
            buf_hex4(out, p->used[i].gid);
            buf_str(out, "> <");
            buf_cp16(out, p->used[i].cp ? p->used[i].cp : 0xFFFDu);
            buf_str(out, ">\n");
        }
        buf_str(out, "endbfchar\n");
        done += chunk;
    }
    buf_str(out, "endcmap\n"
                 "CMapName currentdict /CMap defineresource pop\n"
                 "end\nend\n");
}

static void write_w(TtyPrintPdf *p, TtyBuf *out)
{
    buf_str(out, "[");
    for (uint32_t i = 0; i < p->nused; i++) {
        if (p->used[i].adv == p->dw)
            continue;
        buf_str(out, " ");
        buf_uint(out, p->used[i].gid);
        buf_str(out, " [");
        buf_uint(out, p->used[i].adv);
        buf_str(out, "]");
    }
    buf_str(out, " ]");
}

uint8_t *tty_print_pdf_finish(TtyPrintPdf *p, uint32_t *out_len)
{
    if (!p || p->err)
        return NULL;
    tty_print_pdf_page_end(p);
    if (p->err || p->npages == 0)
        return NULL;

    const uint32_t n = p->npages;
    const uint32_t id_type0 = 3 + 2 * n;
    const uint32_t id_cid = id_type0 + 1;
    const uint32_t id_desc = id_type0 + 2;
    const uint32_t id_file = id_type0 + 3;
    const uint32_t id_tounicode = id_type0 + 4;
    const uint32_t total = id_tounicode;
    uint32_t *offs = calloc((size_t)total + 1, sizeof *offs);
    if (!offs)
        return NULL;

    TtyBuf out = {0};
    buf_str(&out, "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");

    obj_begin(&out, offs, 1);
    buf_str(&out, "<< /Type /Catalog /Pages 2 0 R >>\n");
    obj_end(&out);

    obj_begin(&out, offs, 2);
    buf_str(&out, "<< /Type /Pages /Kids [");
    for (uint32_t i = 0; i < n; i++) {
        if (i)
            buf_str(&out, " ");
        buf_uint(&out, 3 + 2 * i);
        buf_str(&out, " 0 R");
    }
    buf_str(&out, "] /Count ");
    buf_uint(&out, n);
    buf_str(&out, " >>\n");
    obj_end(&out);

    for (uint32_t i = 0; i < n; i++) {
        uint32_t page = 3 + 2 * i;
        uint32_t content = page + 1;
        obj_begin(&out, offs, page);
        buf_str(&out, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ");
        buf_fixed(&out, p->page_w);
        buf_str(&out, " ");
        buf_fixed(&out, p->page_h);
        buf_str(&out, "] /Resources << /Font << /F1 ");
        buf_uint(&out, id_type0);
        buf_str(&out, " 0 R >> >> /Contents ");
        buf_uint(&out, content);
        buf_str(&out, " 0 R >>\n");
        obj_end(&out);
        obj_stream(&out, offs, content, p->pages[i].data, p->pages[i].len,
                   false, 0);
    }

    obj_begin(&out, offs, id_type0);
    buf_str(&out, "<< /Type /Font /Subtype /Type0 /BaseFont /");
    buf_str(&out, p->name);
    buf_str(&out, " /Encoding /Identity-H /DescendantFonts [");
    buf_uint(&out, id_cid);
    buf_str(&out, " 0 R] /ToUnicode ");
    buf_uint(&out, id_tounicode);
    buf_str(&out, " 0 R >>\n");
    obj_end(&out);

    obj_begin(&out, offs, id_cid);
    buf_str(&out, "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /");
    buf_str(&out, p->name);
    buf_str(&out, " /CIDSystemInfo << /Registry (Adobe)"
                 " /Ordering (Identity) /Supplement 0 >> /FontDescriptor ");
    buf_uint(&out, id_desc);
    buf_str(&out, " 0 R /DW ");
    buf_uint(&out, p->dw);
    buf_str(&out, " /W ");
    write_w(p, &out);
    buf_str(&out, " /CIDToGIDMap /Identity >>\n");
    obj_end(&out);

    obj_begin(&out, offs, id_desc);
    buf_str(&out, "<< /Type /FontDescriptor /FontName /");
    buf_str(&out, p->name);
    buf_str(&out, " /Flags 33 /FontBBox [");
    buf_int(&out, p->font->x_min);
    buf_str(&out, " ");
    buf_int(&out, p->font->y_min);
    buf_str(&out, " ");
    buf_int(&out, p->font->x_max);
    buf_str(&out, " ");
    buf_int(&out, p->font->y_max);
    buf_str(&out, "] /ItalicAngle 0 /Ascent ");
    buf_int(&out, p->font->ascent);
    buf_str(&out, " /Descent ");
    buf_int(&out, p->font->descent);
    buf_str(&out, " /CapHeight ");
    buf_int(&out, p->font->ascent);
    buf_str(&out, " /StemV 80 /FontFile2 ");
    buf_uint(&out, id_file);
    buf_str(&out, " 0 R >>\n");
    obj_end(&out);

    obj_stream(&out, offs, id_file, p->font->data, p->font->len, true,
               p->font->len);

    TtyBuf tounicode = {0};
    write_tounicode(p, &tounicode);
    if (tounicode.err)
        out.err = true;   /* the xref would keep a zero ToUnicode offset */
    else
        obj_stream(&out, offs, id_tounicode, tounicode.data, tounicode.len,
                   false, 0);
    buf_free(&tounicode);

    if (out.err) {
        free(offs);
        buf_free(&out);
        return NULL;
    }

    uint32_t xref = out.len;
    buf_str(&out, "xref\n0 ");
    buf_uint(&out, total + 1);
    buf_str(&out, "\n0000000000 65535 f \n");
    for (uint32_t i = 1; i <= total; i++) {
        char entry[24];
        uint32_t off = offs[i];
        for (int d = 9; d >= 0; d--) {
            entry[d] = (char)('0' + off % 10);
            off /= 10;
        }
        memcpy(entry + 10, " 00000 n \n", 10);
        buf_bytes(&out, entry, 20);
    }
    buf_str(&out, "trailer\n<< /Size ");
    buf_uint(&out, total + 1);
    buf_str(&out, " /Root 1 0 R >>\nstartxref\n");
    buf_uint(&out, xref);
    buf_str(&out, "\n%%EOF\n");
    free(offs);
    if (out.err) {
        buf_free(&out);
        return NULL;
    }
    if (out_len)
        *out_len = out.len;
    return out.data;
}
