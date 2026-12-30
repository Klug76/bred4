#include "tty_paint.h"

#include "tty_theme.h"

#include <stdlib.h>
#include <string.h>

/*
 * Emit order is fixed for snapshot determinism: CUP (when the cursor
 * moves), then SGR (on attribute change, always reset+re-emit), then the
 * text bytes. A trailing run of default cells reaching the row end
 * collapses into erase-to-EOL (guarded by an SGR reset so EL never
 * paints with a leftover background).
 */

static bool cell_is_default(const BrdTtyCell *c)
{
    return c->cp == 0 && c->fg == BRD_TTY_COLOR_DEFAULT
        && c->bg == BRD_TTY_COLOR_DEFAULT && c->flags == 0 && c->width == 1;
}

static bool cell_eq(const BrdTtyCell *a, const BrdTtyCell *b)
{
    return a->cp == b->cp && a->fg == b->fg && a->bg == b->bg
        && a->flags == b->flags && a->width == b->width
        && a->seq_len == b->seq_len
        && (a->seq_len == 0 || a->seq_hash == b->seq_hash);
}

/* ── out buffer ─────────────────────────────────────────────────────── */

void tty_out_init(BrdTtyOut *o)
{
    memset(o, 0, sizeof *o);
}

void tty_out_close(BrdTtyOut *o)
{
    free(o->p);
    memset(o, 0, sizeof *o);
}

void tty_out_clear(BrdTtyOut *o)
{
    o->len = 0;
}

static bool out_reserve(BrdTtyOut *o, size_t extra)
{
    if (o->len + extra <= o->cap) return true;
    size_t cap = o->cap ? o->cap : 256;
    while (cap < o->len + extra) cap *= 2;
    uint8_t *p = (uint8_t *)realloc(o->p, cap);
    if (!p) return false;
    o->p   = p;
    o->cap = cap;
    return true;
}

static void out_put(BrdTtyOut *o, const void *bytes, size_t n)
{
    if (!out_reserve(o, n)) return;
    memcpy(o->p + o->len, bytes, n);
    o->len += n;
}

static void out_str(BrdTtyOut *o, const char *s)
{
    out_put(o, s, strlen(s));
}

static void out_u32(BrdTtyOut *o, uint32_t v)
{
    char tmp[12];
    int n = 0;
    if (v == 0) {
        tmp[n++] = '0';
    } else {
        char rev[12];
        int r = 0;
        while (v) {
            rev[r++] = (char)('0' + v % 10);
            v /= 10;
        }
        while (r) tmp[n++] = rev[--r];
    }
    out_put(o, tmp, (size_t)n);
}

/* ── cells ──────────────────────────────────────────────────────────── */

void tty_screen_init(BrdTtyScreen *s)
{
    memset(s, 0, sizeof *s);
}

bool tty_screen_resize(BrdTtyScreen *s, int32_t rows, int32_t cols)
{
    if (rows <= 0 || cols <= 0) return false;
    size_t n = (size_t)rows * (size_t)cols;
    BrdTtyCell *p = (BrdTtyCell *)realloc(s->cells, n * sizeof *p);
    if (!p) return false;
    s->cells = p;
    s->rows  = rows;
    s->cols  = cols;
    BrdTtyCell blank = { .cp = 0, .fg = BRD_TTY_COLOR_DEFAULT,
                         .bg = BRD_TTY_COLOR_DEFAULT, .flags = 0,
                         .width = 1 };
    for (size_t i = 0; i < n; i++) p[i] = blank;
    return true;
}

void tty_screen_close(BrdTtyScreen *s)
{
    free(s->cells);
    memset(s, 0, sizeof *s);
}

BrdTtyCell *tty_screen_at(BrdTtyScreen *s, int32_t row, int32_t col)
{
    if (!s->cells || row < 0 || col < 0 || row >= s->rows || col >= s->cols)
        return NULL;
    return &s->cells[(size_t)row * (size_t)s->cols + (size_t)col];
}

bool tty_paint_cp_safe(uint32_t cp)
{
    return cp >= 0x20u && (cp < 0x7Fu || cp > 0x9Fu);
}

static void utf8_put(BrdTtyOut *o, uint32_t cp)
{
    char b[4];
    uint32_t n;
    if (cp < 0x80) {
        b[0] = (char)cp;
        n = 1;
    } else if (cp < 0x800) {
        b[0] = (char)(0xC0 | (cp >> 6));
        b[1] = (char)(0x80 | (cp & 0x3F));
        n = 2;
    } else if (cp < 0x10000) {
        b[0] = (char)(0xE0 | (cp >> 12));
        b[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[2] = (char)(0x80 | (cp & 0x3F));
        n = 3;
    } else {
        b[0] = (char)(0xF0 | (cp >> 18));
        b[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        b[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[3] = (char)(0x80 | (cp & 0x3F));
        n = 4;
    }
    out_put(o, b, n);
}

/* ── diff painter ───────────────────────────────────────────────────── */

/* Internal wrapper: the public state plus the buffer this diff writes. */
typedef struct {
    BrdTtyPaintState *st;
    BrdTtyOut        *out_buf;
} PaintCtx;

void tty_paint_state_init(BrdTtyPaintState *st)
{
    memset(st, 0, sizeof *st);
    st->fg = BRD_TTY_COLOR_DEFAULT;
    st->bg = BRD_TTY_COLOR_DEFAULT;
}

void tty_paint_set_color256(BrdTtyPaintState *st, bool on)
{
    st->color256 = on;
}

static void paint_goto(PaintCtx *ps, int32_t row, int32_t col)
{
    if (!ps->st->have_pos || ps->st->crow != row || ps->st->ccol != col) {
        out_str(ps->out_buf, "\x1b[");
        out_u32(ps->out_buf, (uint32_t)(row + 1));
        out_str(ps->out_buf, ";");
        out_u32(ps->out_buf, (uint32_t)(col + 1));
        out_str(ps->out_buf, "H");
        ps->st->crow = row;
        ps->st->ccol = col;
        ps->st->have_pos = true;
    }
}

static void paint_sgr(PaintCtx *ps, const BrdTtyCell *c)
{
    out_str(ps->out_buf, "\x1b[0");
    if (c->flags & BRD_TTY_CF_BOLD)      out_str(ps->out_buf, ";1");
    if (c->flags & BRD_TTY_CF_DIM)       out_str(ps->out_buf, ";2");
    if (c->flags & BRD_TTY_CF_ITALIC)    out_str(ps->out_buf, ";3");
    if (c->flags & BRD_TTY_CF_UNDERLINE) out_str(ps->out_buf, ";4");
    if (c->flags & BRD_TTY_CF_REVERSE)   out_str(ps->out_buf, ";7");
    if (c->fg != BRD_TTY_COLOR_DEFAULT) {
        if (ps->st->color256) {
            out_str(ps->out_buf, ";38;5;");
            out_u32(ps->out_buf, tty_color_quantize_256(c->fg));
        } else {
            out_str(ps->out_buf, ";38;2;");
            out_u32(ps->out_buf, (c->fg >> 16) & 0xFF);
            out_str(ps->out_buf, ";");
            out_u32(ps->out_buf, (c->fg >> 8) & 0xFF);
            out_str(ps->out_buf, ";");
            out_u32(ps->out_buf, c->fg & 0xFF);
        }
    } else {
        out_str(ps->out_buf, ";39");
    }
    if (c->bg != BRD_TTY_COLOR_DEFAULT) {
        if (ps->st->color256) {
            out_str(ps->out_buf, ";48;5;");
            out_u32(ps->out_buf, tty_color_quantize_256(c->bg));
        } else {
            out_str(ps->out_buf, ";48;2;");
            out_u32(ps->out_buf, (c->bg >> 16) & 0xFF);
            out_str(ps->out_buf, ";");
            out_u32(ps->out_buf, (c->bg >> 8) & 0xFF);
            out_str(ps->out_buf, ";");
            out_u32(ps->out_buf, c->bg & 0xFF);
        }
    } else {
        out_str(ps->out_buf, ";49");
    }
    out_str(ps->out_buf, "m");
    ps->st->fg        = c->fg;
    ps->st->bg        = c->bg;
    ps->st->flags     = c->flags;
    ps->st->have_attr = true;
}

static bool attr_eq(PaintCtx *ps, const BrdTtyCell *c)
{
    return ps->st->have_attr && ps->st->fg == c->fg && ps->st->bg == c->bg
        && ps->st->flags == c->flags;
}

#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
#include <stdio.h>
/* A control codepoint in the stream is a producer bug; a C1 one is the
 * UTF-8 pair C2 80..9F. */
static void paint_check(const BrdTtyCell *c)
{
    if (c->cp == 0) return;
    bool bad = !tty_paint_cp_safe(c->cp);
    for (uint32_t i = 0; !bad && i < c->seq_len; i++) {
        uint8_t b = c->seq[i];
        bad = b < 0x20u || b == 0x7Fu
              || (b == 0xC2u && i + 1 < c->seq_len && c->seq[i + 1] < 0xA0u);
    }
    if (bad) {
        fprintf(stderr, "br4: control codepoint in the terminal stream "
                        "(cell U+%04X)\n", c->cp);
        abort();
    }
}
#else
#define paint_check(c) ((void)(c))
#endif

/* Write one row segment [c0, c1) (c1 exclusive, no continuation cells
 * inside), then leave the cursor past the segment. */
static void paint_run(PaintCtx *ps, const BrdTtyScreen *cur,
                      int32_t row, int32_t c0, int32_t c1)
{
    for (int32_t c = c0; c < c1; c++) {
        const BrdTtyCell *cell = &cur->cells[(size_t)row
                                             * (size_t)cur->cols + (size_t)c];
        if (cell->width == 0) continue;   /* continuation half */
        paint_check(cell);
        paint_goto(ps, row, c);
        if (!attr_eq(ps, cell)) paint_sgr(ps, cell);
        if (cell->cp == 0) out_str(ps->out_buf, " ");
        else if (cell->seq_len) out_put(ps->out_buf, cell->seq, cell->seq_len);
        else utf8_put(ps->out_buf, cell->cp);
        /* the terminal's advance for the glyph just written is not
         * necessarily `width` cells (emoji components, ZWJ glue,
         * halfwidth kana, zero-width invisibles): re-anchor the next
         * cell with an explicit CUP instead of trusting it. Plain
         * ASCII always advances exactly one cell. */
        if (cell->seq_len || cell->cp > 0x7Fu || cell->width != 1)
            ps->st->have_pos = false;
        else {
            ps->st->ccol = c + 1;
            ps->st->have_pos = true;
        }
        /* a wide chunk can also be laid out wider than the model's own
         * cells (Terminal.app draws ZWJ chains component by component):
         * blank cells right of it may keep the overflow. Repaint that
         * blank run cell by cell — erase-to-EOL would eat text outside
         * the changed run (the live-highlight frame erases the rest of
         * every matched line). */
        if (cell->seq_len) {
            int32_t ce = c + cell->width;
            int32_t t = ce;
            while (t < cur->cols) {
                const BrdTtyCell *e = &cur->cells[(size_t)row
                                                  * (size_t)cur->cols
                                                  + (size_t)t];
                if (e->width != 1 || (e->cp != 0 && e->cp != 0x20)
                    || e->flags != 0 || e->bg != BRD_TTY_COLOR_DEFAULT)
                    break;
                t++;
            }
            if (t == cur->cols && t > ce) {
                /* blanks to the row end: one erase is cheap and safe */
                if (ps->st->bg != BRD_TTY_COLOR_DEFAULT
                    || ps->st->flags != 0) {
                    out_str(ps->out_buf, "\x1b[0m");
                    ps->st->fg = BRD_TTY_COLOR_DEFAULT;
                    ps->st->bg = BRD_TTY_COLOR_DEFAULT;
                    ps->st->flags = 0;
                    ps->st->have_attr = true;
                }
                paint_goto(ps, row, ce);
                out_str(ps->out_buf, "\x1b[K");
                ps->st->ccol = cur->cols;
                ps->st->have_pos = true;
            } else {
                /* a mid-row run: clear it cell by cell, EL would eat the
                 * text the incremental frame did not touch */
                for (int32_t k = ce; k < t; k++) {
                    paint_goto(ps, row, k);
                    out_str(ps->out_buf, " ");
                }
                if (t > ce) {
                    ps->st->ccol = t;
                    ps->st->have_pos = true;
                }
            }
        }
    }
}

void tty_paint_diff(const BrdTtyScreen *cur, BrdTtyScreen *prev,
                    BrdTtyPaintState *st, BrdTtyOut *out)
{
    if (!cur->cells) return;
    PaintCtx ctx = { .st = st, .out_buf = out };
    PaintCtx *ps = &ctx;

    bool full = prev->rows != cur->rows || prev->cols != cur->cols
             || prev->cells == NULL;
    if (full) {
        out_str(out, "\x1b[0m\x1b[2J");
        ps->st->have_pos = false;
        ps->st->fg = BRD_TTY_COLOR_DEFAULT;
        ps->st->bg = BRD_TTY_COLOR_DEFAULT;
        ps->st->flags = 0;
        ps->st->have_attr = false;
        for (int32_t r = 0; r < cur->rows; r++) {
            int32_t last = cur->cols;
            /* drop a fully-default row tail: nothing to paint */
            while (last > 0) {
                const BrdTtyCell *c = &cur->cells[(size_t)r
                                                  * (size_t)cur->cols
                                                  + (size_t)(last - 1)];
                if (!cell_is_default(c)) break;
                last--;
            }
            if (last > 0) paint_run(ps, cur, r, 0, last);
        }
    } else {
        for (int32_t r = 0; r < cur->rows; r++) {
            int32_t c0 = -1, c1 = -1;
            for (int32_t c = 0; c < cur->cols; c++) {
                const BrdTtyCell *a = &cur->cells[(size_t)r
                                                  * (size_t)cur->cols
                                                  + (size_t)c];
                const BrdTtyCell *b = &prev->cells[(size_t)r
                                                   * (size_t)prev->cols
                                                   + (size_t)c];
                if (!cell_eq(a, b)) {
                    if (c0 < 0) c0 = c;
                    c1 = c + 1;
                }
            }
            if (c0 < 0) continue;
            /* continuation halves left of c0 belong to a changed wide
             * glyph: widen the run to keep the pair */
            if (c0 > 0 && cur->cells[(size_t)r * (size_t)cur->cols
                                     + (size_t)c0 - 1].width == 2)
                c0--;
            /* a span that is all-default to the row end collapses into
             * erase-to-EOL (content erased with the default background) */
            bool blank_to_eol = true;
            for (int32_t c = c0; c < cur->cols; c++) {
                if (!cell_is_default(&cur->cells[(size_t)r
                                                 * (size_t)cur->cols
                                                 + (size_t)c])) {
                    blank_to_eol = false;
                    break;
                }
            }
            if (blank_to_eol) {
                paint_goto(ps, r, c0);
                /* EL paints with the effective background, which under
                 * REVERSE is the foreground: reset the whole SGR state */
                if (ps->st->bg != BRD_TTY_COLOR_DEFAULT
                    || ps->st->flags != 0) {
                    out_str(out, "\x1b[0m");
                    ps->st->fg = BRD_TTY_COLOR_DEFAULT;
                    ps->st->bg = BRD_TTY_COLOR_DEFAULT;
                    ps->st->flags = 0;
                    ps->st->have_attr = true;
                }
                out_str(out, "\x1b[K");
                ps->st->ccol = cur->cols;
                ps->st->have_pos = true;
            } else {
                paint_run(ps, cur, r, c0, c1);
            }
        }
    }

    /* prev := cur (the caller keeps it for the next incremental diff) */
    if (prev->rows != cur->rows || prev->cols != cur->cols
        || prev->cells == NULL) {
        free(prev->cells);
        prev->cells = (BrdTtyCell *)malloc((size_t)cur->rows
                                           * (size_t)cur->cols
                                           * sizeof(BrdTtyCell));
        prev->rows = cur->rows;
        prev->cols = cur->cols;
    }
    if (prev->cells)
        memcpy(prev->cells, cur->cells,
               (size_t)cur->rows * (size_t)cur->cols * sizeof(BrdTtyCell));
}
