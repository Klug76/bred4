#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/brd_cluster.h"
#include "core/brd_print.h"
#include "core/brd_print_row.h"
#include "core/brd_print_spans.h"
#include "platform/tty/tty_file_io.h"
#include "platform/tty/tty_print.h"
#include "platform/tty/tty_print_exec.h"
#include "platform/tty/tty_print_font.h"
#include "platform/tty/tty_print_font_blob.h"
#include "platform/tty/tty_print_pdf.h"
#include "platform/tty/tty_vmem.h"

#define FOOTER_GAP 6.00
#define MM_TO_PT (72.0 / 25.4)

/* Portrait page sizes in points (PDF user space). */
static const double k_paper_w[TTY_PAPER_COUNT] = { 595.28, 612.00, 612.00 };
static const double k_paper_h[TTY_PAPER_COUNT] = { 841.89, 792.00, 1008.00 };
static const char *const k_paper_name[TTY_PAPER_COUNT] = {
    "A4", "Letter", "Legal"
};

#define OUT16_CAP 16384u
#define CLUSTER_CAP 4096u

/* Light syntax palette: the k_light values of the screen theme scaled
 * to bytes (comment, string, keyword, number, const, type, function,
 * variable, punct, operator, preproc, tag, attr, markup, invalid). */
static const uint8_t k_palette[15][3] = {
    { 0x00, 0x80, 0x00 }, { 0xA3, 0x14, 0x14 }, { 0x00, 0x00, 0xCC },
    { 0x00, 0x80, 0x80 }, { 0x59, 0x1A, 0x99 }, { 0x00, 0x73, 0x99 },
    { 0x8C, 0x59, 0x00 }, { 0x40, 0x40, 0x8C }, { 0x61, 0x61, 0x61 },
    { 0x61, 0x61, 0x61 }, { 0x80, 0x40, 0x80 }, { 0x73, 0x1A, 0x1A },
    { 0x8C, 0x40, 0x0D }, { 0x6B, 0x6B, 0x6B }, { 0xCD, 0x31, 0x31 },
};

static TtyPrintFont g_font;
static int g_font_state;   /* 0 = not tried, 1 = ready, 2 = failed */

static const TtyPrintFont *print_font(void)
{
    if (g_font_state == 0) {
        g_font_state = tty_print_font_init(&g_font, tty_print_font_blob,
                                           tty_print_font_blob_len) ? 1 : 2;
    }
    return g_font_state == 1 ? &g_font : NULL;
}

void tty_print_options_default(TtyPrintOptions *opt)
{
    memset(opt, 0, sizeof *opt);
    opt->syntax_colors = false;
    opt->page_numbers = true;
    opt->font_pt = 10;
    opt->paper = TTY_PAPER_A4;
    opt->margin_x_mm = 20;
    opt->margin_y_mm = 15;
}

void tty_print_options_sanitize(TtyPrintOptions *opt)
{
    if (opt->font_pt < 6)
        opt->font_pt = 6;
    if (opt->font_pt > 24)
        opt->font_pt = 24;
    if ((unsigned)opt->paper >= TTY_PAPER_COUNT)
        opt->paper = TTY_PAPER_A4;
    if (opt->margin_x_mm > TTY_PRINT_MARGIN_MAX_MM)
        opt->margin_x_mm = TTY_PRINT_MARGIN_MAX_MM;
    if (opt->margin_y_mm > TTY_PRINT_MARGIN_MAX_MM)
        opt->margin_y_mm = TTY_PRINT_MARGIN_MAX_MM;
}

const char *tty_print_paper_name(TtyPrintPaper paper)
{
    if ((unsigned)paper >= TTY_PAPER_COUNT)
        paper = TTY_PAPER_A4;
    return k_paper_name[paper];
}

bool tty_print_paper_from_name(const char *text, uint32_t len,
                               TtyPrintPaper *out)
{
    int lo = 0;
    while (lo < (int)len && (text[lo] == ' ' || text[lo] == '\t'))
        lo++;
    int hi = (int)len;
    while (hi > lo && (text[hi - 1] == ' ' || text[hi - 1] == '\t'
                       || text[hi - 1] == '\r'))
        hi--;
    for (int i = 0; i < TTY_PAPER_COUNT; i++) {
        const char *name = k_paper_name[i];
        int n = (int)strlen(name);
        if (n != hi - lo)
            continue;
        int k = 0;
        while (k < n) {
            char a = text[lo + k];
            char b = name[k];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b)
                break;
            k++;
        }
        if (k == n) {
            *out = (TtyPrintPaper)i;
            return true;
        }
    }
    return false;
}

static uint32_t u16_cp(const uint16_t *s, uint32_t len, uint32_t *used)
{
    uint16_t u = s[0];
    if (u >= 0xD800 && u <= 0xDBFF && len >= 2
        && s[1] >= 0xDC00 && s[1] <= 0xDFFF) {
        *used = 2;
        return 0x10000u + ((uint32_t)(u - 0xD800) << 10)
             + (uint32_t)(s[1] - 0xDC00);
    }
    *used = 1;
    return u;
}

static bool parse_page_num(const char *text, uint32_t len, uint32_t *pos,
                           uint32_t *out)
{
    uint32_t v = 0;
    bool any = false;
    while (*pos < len && text[*pos] == ' ')
        (*pos)++;
    while (*pos < len && text[*pos] >= '0' && text[*pos] <= '9') {
        if (v < 100000000u)
            v = v * 10 + (uint32_t)(text[*pos] - '0');
        (*pos)++;
        any = true;
    }
    if (!any || v == 0)
        return false;
    *out = v;
    return true;
}

bool tty_print_parse_pages(const char *text, uint32_t len, uint32_t *first,
                           uint32_t *last)
{
    uint32_t pos = 0;
    *first = 0;
    *last = 0;
    while (pos < len && (text[pos] == ' ' || text[pos] == '\t'))
        pos++;
    if (pos == len)
        return true;   /* blank input = every page */
    if (!parse_page_num(text, len, &pos, first))
        return false;
    while (pos < len && (text[pos] == ' ' || text[pos] == '\t'))
        pos++;
    if (pos == len) {
        *last = *first;
        return true;
    }
    if (text[pos] != '-')
        return false;
    pos++;
    while (pos < len && (text[pos] == ' ' || text[pos] == '\t'))
        pos++;
    if (pos == len)
        return true;   /* "A-" = from A through the last page */
    if (!parse_page_num(text, len, &pos, last))
        return false;
    while (pos < len && (text[pos] == ' ' || text[pos] == '\t'))
        pos++;
    return pos == len && *last >= *first;
}

static void paint_component(TtyPrintPdf *pdf, const TtyPrintFont *font,
                            const uint16_t *u16, uint32_t len, uint32_t cells,
                            double x, double y, double cell_w)
{
    bool drew = false;
    for (uint32_t i = 0; i < len;) {
        uint32_t used = 0;
        uint32_t cp = u16_cp(u16 + i, len - i, &used);
        uint16_t gid = tty_print_font_gid(font, cp);
        if (gid) {
            tty_print_pdf_glyph(pdf, x, y, gid, cp);
            drew = true;
        }
        i += used;
    }
    if (!drew) {
        uint16_t box = tty_print_font_gid(font, 0x25A1);
        for (uint32_t c = 0; c < cells; c++)
            tty_print_pdf_glyph(pdf, x + (double)c * cell_w, y, box, 0x25A1);
    }
}

static void paint_cluster(TtyPrintPdf *pdf, const TtyPrintFont *font,
                          const BrdDisplayCluster *c, const uint16_t *u16,
                          double x, double y, double cell_w)
{
    if (!c->comp_count) {
        paint_component(pdf, font, u16 + c->u16_off, c->u16_len, c->cells,
                        x, y, cell_w);
        return;
    }
    uint32_t u16_off = c->u16_off;
    uint32_t cell_off = 0;
    for (uint32_t k = 0; k < c->comp_count; k++) {
        paint_component(pdf, font, u16 + u16_off, c->comp_u16[k],
                        c->comp_cells[k], x + (double)cell_off * cell_w,
                        y, cell_w);
        u16_off += c->comp_u16[k];
        cell_off += c->comp_cells[k];
    }
}

/* One job's sheet geometry: the page orientation is already applied to
 * page_w/page_h, the margins keep their on-paper meaning (x = left and
 * right, y = top and bottom). */
typedef struct {
    double page_w, page_h;
    double margin_x, margin_y;
    double cell_w, line_h, ascent, descent;
} PrintGeometry;

static void paint_footer(TtyPrintPdf *pdf, const TtyPrintFont *font,
                         uint64_t page, uint64_t total, const PrintGeometry *g)
{
    char text[48];
    int n = snprintf(text, sizeof text, "%llu / %llu",
                     (unsigned long long)page, (unsigned long long)total);
    if (n < 0)
        return;
    double x = g->page_w - g->margin_x - (double)n * g->cell_w;
    double y = g->margin_y + FOOTER_GAP + g->descent;
    for (int i = 0; i < n; i++) {
        uint16_t gid = tty_print_font_gid(font, (uint32_t)(unsigned char)text[i]);
        if (gid)
            tty_print_pdf_glyph(pdf, x + (double)i * g->cell_w, y, gid,
                                (uint32_t)(unsigned char)text[i]);
    }
}

static void paint_row(TtyPrintPdf *pdf, const TtyPrintFont *font,
                      BrdPrintLayout *layout, uint64_t page, uint32_t row,
                      uint32_t rows_per_page, const PrintGeometry *g,
                      const BrdPrintSpanStyle *spans, uint32_t span_n,
                      bool syntax_colors, uint16_t *out16,
                      BrdDisplayCluster *cl)
{
    BrdWrapRow wr;
    if (!brd_print_row_at(layout, page, row, &wr))
        return;
    if (row >= rows_per_page)
        return;
    uint32_t n = brd_print_row_clusters(layout, page, row, spans, span_n,
                                        out16, OUT16_CAP, cl, CLUSTER_CAP);
    if (!n)
        return;
    double y = g->page_h - g->margin_y - (double)row * g->line_h - g->ascent;
    for (uint32_t i = 0; i < n; i++) {
        const BrdDisplayCluster *c = &cl[i];
        if (c->kind == BRD_CLUSTER_TAB)
            continue;
        if (syntax_colors) {
            uint8_t style = c->style;
            if (style >= 2) {
                const uint8_t *rgb = k_palette[style - 2 < 15 ? style - 2 : 14];
                tty_print_pdf_set_color(pdf, rgb[0], rgb[1], rgb[2]);
            } else {
                tty_print_pdf_set_color(pdf, 0, 0, 0);
            }
        }
        double x = g->margin_x + (double)c->first_cell * g->cell_w;
        paint_cluster(pdf, font, c, out16, x, y, g->cell_w);
    }
}

/* Fills the sheet-dependent part of the geometry from the options. */
static TtyPrintStatus page_geometry(const TtyPrintOptions *o,
                                    const TtyPrintFont *font,
                                    PrintGeometry *g, char *msg,
                                    size_t msg_cap)
{
    double pt = (double)o->font_pt;
    g->page_w = k_paper_w[o->paper];
    g->page_h = k_paper_h[o->paper];
    if (o->landscape) {
        double t = g->page_w;
        g->page_w = g->page_h;
        g->page_h = t;
    }
    g->margin_x = (double)o->margin_x_mm * MM_TO_PT;
    g->margin_y = (double)o->margin_y_mm * MM_TO_PT;
    g->cell_w = (double)tty_print_font_advance(
                    font, tty_print_font_gid(font, 0x20)) * pt
              / (double)font->units_per_em;
    g->ascent = (double)font->ascent * pt / (double)font->units_per_em;
    g->descent = (double)(-font->descent) * pt / (double)font->units_per_em;
    g->line_h = g->ascent + g->descent;
    if (g->cell_w <= 0 || g->line_h <= 0) {
        snprintf(msg, msg_cap, "print: internal error (font metrics)");
        return TTY_PRINT_LAYOUT;
    }
    if (g->page_w - 2 * g->margin_x < g->cell_w
        || g->page_h - 2 * g->margin_y < g->line_h) {
        snprintf(msg, msg_cap, "print: margins leave no room on the sheet");
        return TTY_PRINT_LAYOUT;
    }
    return TTY_PRINT_OK;
}

static TtyPrintStatus render_pdf(BrdDoc *doc, const TtyPrintOptions *opt,
                                 uint8_t **out, uint32_t *out_len,
                                 char *msg, size_t msg_cap)
{
    *out = NULL;
    *out_len = 0;
    const TtyPrintFont *font = print_font();
    if (!doc || !font) {
        snprintf(msg, msg_cap, "print: internal error (font/document)");
        return TTY_PRINT_LAYOUT;
    }
    TtyPrintOptions o = *opt;
    tty_print_options_sanitize(&o);
    PrintGeometry g;
    TtyPrintStatus gst = page_geometry(&o, font, &g, msg, msg_cap);
    if (gst != TTY_PRINT_OK)
        return gst;
    int tab = doc->tab_size > 0 ? doc->tab_size : 4;
    BrdPrintGeom geom = brd_print_geom_fit(
        g.page_w - 2 * g.margin_x, g.page_h - 2 * g.margin_y, g.cell_w,
        g.line_h, FOOTER_GAP, (uint32_t)tab);
    BrdPrintHooks hooks = { o.progress_ud, o.progress, NULL };
    BrdPrintLayout *layout = brd_print_layout_create(doc, &geom, &hooks,
                                                     tty_vmem_ops());
    if (!layout) {
        snprintf(msg, msg_cap, "print: cannot lay out the document");
        return TTY_PRINT_LAYOUT;
    }
    uint64_t pages = brd_print_page_count(layout);
    if (pages == 0) {
        brd_print_layout_destroy(layout);
        snprintf(msg, msg_cap, "Nothing to print.");
        return TTY_PRINT_EMPTY;
    }
    uint64_t first = 1, last = pages;
    if (o.first_page || o.last_page) {
        BrdPrintPageRange req;
        req.first = o.first_page ? o.first_page : 1;
        req.last = o.last_page ? o.last_page
                 : (pages > UINT32_MAX ? UINT32_MAX : (uint32_t)pages);
        if (!brd_print_resolve_range(pages, &req, &first, &last)) {
            brd_print_layout_destroy(layout);
            snprintf(msg, msg_cap, "print: no pages in the range");
            return TTY_PRINT_RANGE;
        }
    }

    TtyPrintPdf *pdf = tty_print_pdf_create(font, "DejaVuSansMono",
                                            g.page_w, g.page_h,
                                            (double)o.font_pt);
    uint16_t *u16 = malloc((size_t)OUT16_CAP * sizeof *u16);
    BrdDisplayCluster *cl = malloc((size_t)CLUSTER_CAP * sizeof *cl);
    if (!pdf || !u16 || !cl) {
        free(u16);
        free(cl);
        tty_print_pdf_destroy(pdf);
        brd_print_layout_destroy(layout);
        snprintf(msg, msg_cap, "print: out of memory");
        return TTY_PRINT_LAYOUT;
    }

    for (uint64_t page = first; page <= last; page++) {
        BrdPrintSpanStyle *spans = NULL;
        uint32_t span_n = 0;
        if (o.syntax_colors)
            (void)brd_print_page_spans(layout, page, &spans, &span_n);
        tty_print_pdf_page_begin(pdf);
        for (uint32_t row = 0; row < geom.rows_per_page; row++) {
            paint_row(pdf, font, layout, page, row, geom.rows_per_page,
                      &g, spans, span_n, o.syntax_colors, u16, cl);
        }
        free(spans);
        if (o.page_numbers) {
            tty_print_pdf_set_color(pdf, 0, 0, 0);
            paint_footer(pdf, font, page, pages, &g);
        }
        tty_print_pdf_page_end(pdf);
    }
    free(u16);
    free(cl);
    brd_print_layout_destroy(layout);
    uint8_t *bytes = tty_print_pdf_finish(pdf, out_len);
    tty_print_pdf_destroy(pdf);
    if (!bytes) {
        snprintf(msg, msg_cap, "print: cannot build the PDF");
        return TTY_PRINT_LAYOUT;
    }
    *out = bytes;
    return TTY_PRINT_OK;
}

TtyPrintStatus tty_print_to_file(BrdDoc *doc, const TtyPrintOptions *opt,
                                 const char *path, char *msg, size_t msg_cap)
{
    uint8_t *bytes = NULL;
    uint32_t len = 0;
    TtyPrintStatus st = render_pdf(doc, opt, &bytes, &len, msg, msg_cap);
    if (st != TTY_PRINT_OK)
        return st;
    uint32_t err = 0;
    TtyFileWriteResult wr = tty_file_write_atomic_ex(path, bytes, len, &err);
    free(bytes);
    if (wr == TTY_FILE_WRITE_FAILED) {
        snprintf(msg, msg_cap, "print: cannot write the file");
        return TTY_PRINT_IO;
    }
    if (wr == TTY_FILE_WRITE_NOT_DURABLE)
        snprintf(msg, msg_cap, "Print: saved %s (durability unknown)", path);
    else
        snprintf(msg, msg_cap, "Print: saved %s", path);
    return TTY_PRINT_OK;
}

static void first_line(char *msg, size_t cap)
{
    char *nl = strchr(msg, '\n');
    if (nl)
        *nl = 0;
    if (!msg[0])
        snprintf(msg, cap, "lp failed");
}

TtyPrintStatus tty_print_to_printer(BrdDoc *doc, const TtyPrintOptions *opt,
                                    const char *printer, const char *title,
                                    char *msg, size_t msg_cap)
{
    uint8_t *bytes = NULL;
    uint32_t len = 0;
    TtyPrintStatus st = render_pdf(doc, opt, &bytes, &len, msg, msg_cap);
    if (st != TTY_PRINT_OK)
        return st;
    char path[1024];
    uint32_t err = 0;
    if (!tty_file_temp_write(bytes, len, path, sizeof path, &err)) {
        free(bytes);
        snprintf(msg, msg_cap, "print: cannot create the spool file");
        return TTY_PRINT_IO;
    }
    free(bytes);
    TtyPrintOptions o = *opt;
    tty_print_options_sanitize(&o);
    char media[32];
    snprintf(media, sizeof media, "media=%s", tty_print_paper_name(o.paper));
    const char *argv[10];
    int n = 0;
    argv[n++] = "lp";
    argv[n++] = "-t";
    argv[n++] = title && *title ? title : "br4";
    if (printer && *printer) {
        argv[n++] = "-d";
        argv[n++] = printer;
    }
    argv[n++] = "-o";
    argv[n++] = media;
    argv[n++] = path;
    argv[n] = NULL;
    char out[512];
    int code = -1;
    bool spawned = tty_print_exec_run(argv, out, sizeof out, &code);
    tty_file_temp_cleanup(path);
    if (!spawned) {
        snprintf(msg, msg_cap, "print: cannot run lp");
        return TTY_PRINT_SUBMIT;
    }
    char line[512];
    snprintf(line, sizeof line, "%s", out);
    first_line(line, sizeof line);
    if (code != 0) {
        snprintf(msg, msg_cap, "print: %s", line);
        return TTY_PRINT_SUBMIT;
    }
    snprintf(msg, msg_cap, "%s", line);
    return TTY_PRINT_OK;
}

bool tty_print_default_printer(char *name, size_t cap)
{
    name[0] = 0;
    const char *argv[] = { "lpstat", "-d", NULL };
    char out[512];
    int code = -1;
    if (!tty_print_exec_run(argv, out, sizeof out, &code))
        return false;
    const char *tag = "destination: ";
    char *hit = strstr(out, tag);
    if (code != 0 || !hit)
        return true;
    hit += strlen(tag);
    size_t n = 0;
    while (hit[n] && hit[n] != '\n' && hit[n] != '\r' && n + 1 < cap) {
        name[n] = hit[n];
        n++;
    }
    name[n] = 0;
    return true;
}
