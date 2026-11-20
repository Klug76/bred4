#include "tty_render.h"

#include <stdio.h>
#include <string.h>

#include "core/brd_cluster.h"
#include "core/brd_grid.h"
#include "core/brd_invis.h"
#include "core/brd_sesc.h"
#include "platform/tty/tty_app.h"

/*
 * The screen is a pure view of the core pipeline: per visible row the
 * cluster map is the layout truth (the same map the caret math uses),
 * entries are emitted as cells with the plan §1 rules (tab → spaces,
 * escape → ×, wide → base + continuation + filler spaces). No syntax
 * colors yet — T3.2 attaches the palette; selection/block paint REVERSE.
 */

#define TTY_SLICE_MARGIN_CELLS 4

typedef struct {
    bool     active;
    uint32_t byte0, byte1;   /* selected byte range within the line */
    int32_t  cell0, cell1;   /* selected cell range (block) */
} RowSel;

static uint64_t seq_hash_of(const uint8_t *p, uint32_t n)
{
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint32_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

static void cell_put(BrdTtyApp *a, int32_t row, int32_t col, uint32_t cp,
                     uint8_t flags, uint8_t width, const uint8_t *seq,
                     uint32_t seq_len)
{
    BrdTtyCell *c = tty_screen_at(&a->cur, row, col);
    if (!c) return;
    c->cp       = cp;
    c->fg       = BRD_TTY_COLOR_DEFAULT;
    c->bg       = BRD_TTY_COLOR_DEFAULT;
    c->flags    = flags;
    c->width    = width;
    c->seq      = seq;
    c->seq_len  = (uint8_t)seq_len;
    c->seq_hash = seq_len ? seq_hash_of(seq, seq_len) : 0;
}

/* One map entry → cells. screen_first is the cell coordinate of screen
 * column 0; sel marks the whole entry (selection columns are cluster
 * boundaries, so a partial intersection is the boundary case). */
static void fill_entry(BrdTtyApp *a, int32_t row, const BrdCmapEntry *e,
                       int32_t screen_first, const uint8_t *text,
                       uint32_t text_len, bool show_invis, bool sel)
{
    int32_t screen_c = (int32_t)e->first_cell - screen_first;
    uint8_t dim      = 0;

    if (e->kind == BRD_CLUSTER_TAB) {
        for (uint32_t i = 0; i < e->cells; i++) {
            bool arrow = show_invis && i == 0;
            cell_put(a, row, screen_c + (int32_t)i,
                     arrow ? 0x2192u : 0x20u,
                     (uint8_t)(arrow ? BRD_TTY_CF_DIM : 0)
                         | (sel ? BRD_TTY_CF_REVERSE : 0),
                     1, NULL, 0);
        }
        return;
    }
    if (e->kind == BRD_CLUSTER_ESCAPE) {
        cell_put(a, row, screen_c, 0x00D7u,
                 BRD_TTY_CF_DIM | (sel ? BRD_TTY_CF_REVERSE : 0), 1, NULL, 0);
        return;
    }

    uint32_t cp = brd_sesc_cp_at(text + e->byte_off, text_len - e->byte_off);
    const uint8_t *seq = text + e->byte_off;
    uint32_t seq_len = e->byte_len;

    if (show_invis && cp == 0x20u) {
        cp = 0x00B7u;
        seq = NULL;
        seq_len = 0;
        dim = BRD_TTY_CF_DIM;
    } else if (show_invis && brd_invis_base(cp)) {
        cp = 0x00FFFDu;
        seq = NULL;
        seq_len = 0;
    }

    uint8_t flags = dim | (sel ? BRD_TTY_CF_REVERSE : 0);
    uint32_t w = e->cells;
    if (w <= 1) {
        cell_put(a, row, screen_c, cp, flags, 1, seq, seq_len);
        return;
    }
    /* Wide (or multi-cell) cluster: the base occupies two cells, the
     * middle is a continuation, the tail is erasing filler — the
     * terminal's own advance is never trusted. */
    cell_put(a, row, screen_c, cp, flags, 2, seq, seq_len);
    for (uint32_t i = 1; i < w; i++) {
        bool filler = i >= 2;
        cell_put(a, row, screen_c + (int32_t)i, filler ? 0x20u : 0,
                 flags, (uint8_t)(filler ? 1 : 0), NULL, 0);
    }
}

/* First entry whose cells reach past win_first (entries are sorted by
 * first_cell). */
static uint32_t map_entry_at(const BrdDeriv *d, uint32_t win_first)
{
    uint32_t lo = 0, hi = d->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if ((uint32_t)d->clusters[mid].first_cell
                + d->clusters[mid].cells
            <= win_first)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static RowSel row_sel(const BrdEditState *st, BrdDoc *doc, int line)
{
    RowSel rs = { .active = false, .cell0 = -1, .cell1 = -1 };
    const BrdView *v = &st->view;
    if (!v->has_selection || v->sel_mode == BRD_SEL_NONE) return rs;
    if (v->sel_mode == BRD_SEL_BLOCK) {
        if (line < v->blk_r0 || line > v->blk_r1) return rs;
        rs.active = true;
        rs.byte0  = 0;
        rs.byte1  = 0;
        rs.cell0  = v->blk_c0;
        rs.cell1  = v->blk_c1;
        return rs;
    }
    if (line < v->sel_row0 || line > v->sel_row1) return rs;
    rs.active = true;
    rs.byte0  = line == v->sel_row0 ? v->sel_col0 : 0;
    rs.byte1  = line == v->sel_row1 ? v->sel_col1
                                    : brd_doc_line_len(doc, line);
    return rs;
}

static bool entry_selected(const RowSel *rs, const BrdCmapEntry *e)
{
    if (!rs->active) return false;
    if (rs->cell0 >= 0)
        return (int32_t)(e->first_cell + e->cells) > rs->cell0
            && (int32_t)e->first_cell < rs->cell1;
    return e->byte_off + e->byte_len > rs->byte0
        && e->byte_off < rs->byte1;
}

/* Every frame rebuilds from scratch: stale cells from the previous
 * frame (a shrunk line, undo, scrolling) must not survive. */
static void blank_row(BrdTtyApp *a, int32_t sr)
{
    for (int32_t c = 0; c < a->cur.cols; c++)
        cell_put(a, sr, c, 0, 0, 1, NULL, 0);
}

static void fill_row(BrdTtyApp *a, int32_t sr, int64_t vrow)
{
    BrdDoc *doc = a->edit.view.doc;
    int32_t cols = a->cur.cols;
    blank_row(a, sr);
    int line;
    uint32_t win_first, win_span;
    uint32_t seed_byte = 0;
    bool have_seed = false;

    if (a->edit.view.wrap) {
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(a->edit.view.wrap_state, doc, vrow,
                                    &wr)
            || (int64_t)wr.line >= doc->line_count)
            return;
        line      = wr.line;
        win_first = wr.start_cell;
        win_span  = wr.end_cell > wr.start_cell
                        ? wr.end_cell - wr.start_cell
                        : 1;
        seed_byte = wr.start_byte;
        have_seed = true;
    } else {
        if ((int64_t)vrow >= doc->line_count) return;
        line      = (int)vrow;
        win_first = (uint32_t)a->edit.view.h_scroll;
        win_span  = (uint32_t)cols;
    }

    BrdDeriv *d = have_seed
        ? brd_grid_ensure_map_seeded(doc, line, win_first, win_span,
                                     win_first, seed_byte)
        : brd_grid_ensure_map(doc, line, win_first, win_span);
    if (!d || d->count == 0) return;

    BrdLineBytes lb = brd_doc_line_bytes(doc, line);
    RowSel rs = row_sel(&a->edit, doc, line);

    uint32_t lo = map_entry_at(d, win_first);
    uint32_t win_end = win_first + win_span;
    for (uint32_t i = lo; i < d->count && d->clusters[i].first_cell < win_end;
         i++) {
        fill_entry(a, sr, &d->clusters[i], (int32_t)win_first, lb.ptr,
                   lb.len, a->edit.view.show_invisibles,
                   entry_selected(&rs, &d->clusters[i]));
    }
}

/* Screen cell of the caret: the same cell-first rule as win. */
static void caret_screen(BrdTtyApp *a, int32_t *out_row, int32_t *out_col)
{
    const BrdView *v = &a->edit.view;
    BrdDoc *doc = v->doc;
    int32_t sr = 0, sc = 0;

    if (v->wrap) {
        uint32_t cell = 0;
        brd_wrap_byte_cell(v->wrap_state, doc, v->caret_row,
                           (uint32_t)v->caret_col, &cell);
        int64_t vrow = (int64_t)brd_wrap_cell_to_visual(
            v->wrap_state, doc, v->caret_row, cell, v->caret_affinity);
        BrdWrapRow wr;
        sr = (int32_t)(vrow - v->v_scroll);
        if (brd_wrap_visual_to_row(v->wrap_state, doc, vrow, &wr))
            sc = (int32_t)(cell - wr.start_cell);
    } else {
        uint32_t cell = v->caret_cell >= 0
                            ? (uint32_t)v->caret_cell
                            : brd_grid_cell_of_col(doc, v->caret_row,
                                                   (uint32_t)v->caret_col);
        sr = v->caret_row - v->v_scroll;
        sc = (int32_t)(cell - (uint32_t)v->h_scroll);
    }
    if (sr < 0) sr = 0;
    if (sr >= a->vp.rows) sr = a->vp.rows - 1;
    if (sc < 0) sc = 0;
    if (sc >= a->cur.cols) sc = a->cur.cols - 1;
    *out_row = sr;
    *out_col = sc;
}

/* ── statusline ─────────────────────────────────────────────────────── */

static const char *eol_summary(const BrdDoc *doc)
{
    if (doc->is_mixed_eol) return "Mixed";
    return brd_eol_name(doc->paste_eol);
}

static void status_details(BrdTtyApp *a, char *out, size_t cap)
{
    if (a->prompt == TTY_PROMPT_SAVE_DIRTY) {
        snprintf(out, cap, "[Modified] Save changes? (y/n/Esc)");
        return;
    }
    if (a->msg[0]) {
        snprintf(out, cap, "%s", a->msg);
        return;
    }
    const BrdEditState *st = &a->edit;
    const BrdView *v = &st->view;
    char pos[64];
    if (v->wrap || v->caret_cell < 0) {
        BrdDeriv *d = brd_grid_ensure_map_whole(st->view.doc, v->caret_row);
        uint32_t chcol = d ? brd_grid_char_col(d, (uint32_t)v->caret_col)
                           : (uint32_t)v->caret_col;
        snprintf(pos, sizeof pos, "Ln %d, Col %u", v->caret_row + 1,
                 chcol + 1);
    } else {
        snprintf(pos, sizeof pos, "Ln %d, Col %d", v->caret_row + 1,
                 v->caret_cell + 1);
    }
    char flag[32];
    flag[0] = 0;
    if (brd_edit_dirty(a->sess.doc, a->sess.saved_once))
        strncat(flag, "M ", sizeof flag - strlen(flag) - 1);
    if (v->overwrite) strncat(flag, "OVR ", sizeof flag - strlen(flag) - 1);
    if (v->wrap) strncat(flag, "WRAP", sizeof flag - strlen(flag) - 1);
    size_t flen = strlen(flag);
    if (flen && flag[flen - 1] == ' ') flag[flen - 1] = 0;
    snprintf(out, cap, "%s | %s%s | %s | %s | %s", pos,
             brd_enc_name(a->sess.encoding), a->sess.bom ? ", BOM" : "",
             eol_summary(st->view.doc), flag[0] ? flag : "-",
             brd_lang_display_name(a->sess.lang));
}

static void render_status(BrdTtyApp *a)
{
    int32_t row = a->cur.rows - 1;
    int32_t cols = a->cur.cols;
    char det[320];
    status_details(a, det, sizeof det);
    size_t dl = strlen(det);
    size_t avail = (size_t)cols;
    char text[1024];
    memset(text, 0, sizeof text);
    if (dl + 2 >= avail) {
        snprintf(text, sizeof text, "%s", det);
    } else {
        const char *p = a->sess.has_path ? a->sess.path : "[No Name]";
        size_t plen = strlen(p);
        size_t room = avail - dl - 2;
        char pbuf[768];
        if (plen <= room) {
            snprintf(pbuf, sizeof pbuf, "%s", p);
        } else {
            /* "…" is one cell but three bytes: keep the tail a few
             * bytes shorter so the row still fits cols cells */
            size_t tail = room >= 4 ? room - 3 : 0;
            snprintf(pbuf, sizeof pbuf, "…%s", p + plen - tail);
        }
        snprintf(text, sizeof text, "%s  %s", pbuf, det);
    }
    for (int32_t c = 0; c < cols; c++) {
        uint8_t ch = (uint8_t)text[c];
        cell_put(a, row, c, ch == 0 ? ' ' : ch < 0x80 ? ch : '?',
                 BRD_TTY_CF_REVERSE, 1, NULL, 0);
    }
}

/* ── frame + emit ───────────────────────────────────────────────────── */

void tty_render_paint(BrdTtyApp *a)
{
    a->needs_paint = false;

    tty_out_clear(&a->out);
    for (int32_t r = 0; r < a->vp.rows; r++)
        fill_row(a, r, (int64_t)a->edit.view.v_scroll + r);
    if (a->cur.rows > 1) render_status(a);

    tty_paint_diff(&a->cur, &a->prev, &a->paint, &a->out);
    if (a->out.len
        && !a->ops.write_out(a->ops.ud, a->out.p, (int)a->out.len)) {
        a->failed = true;
        a->quit = true;
        return;
    }

    caret_screen(a, &a->caret_row, &a->caret_col);
    char cup[32];
    int n = snprintf(cup, sizeof cup, "\x1b[%d;%dH", a->caret_row + 1,
                     a->caret_col + 1);
    if (n > 0
        && !a->ops.write_out(a->ops.ud, (const uint8_t *)cup, n)) {
        a->failed = true;
        a->quit = true;
        return;
    }
    a->paint.crow = a->caret_row;
    a->paint.ccol = a->caret_col;
    a->paint.have_pos = true;
}
