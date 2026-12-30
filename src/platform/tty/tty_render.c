#include "tty_render.h"

#include <stdio.h>
#include <string.h>

#include "core/brd_bracket.h"
#include "core/brd_cluster.h"
#include "core/brd_grid.h"
#include "core/brd_invis.h"
#include "core/brd_sesc.h"
#include "core/brd_width.h"
#include "core/diag/brd_diag.h"
#include "core/lex/brd_lex.h"
#include "platform/tty/tty_app.h"
#include "platform/tty/tty_scan.h"
#include "platform/tty/tty_settings.h"

/*
 * The screen is a pure view of the core pipeline: per visible row the
 * cluster map is the layout truth (the same map the caret math uses),
 * entries are emitted as cells with the plan §1 rules (tab → spaces,
 * escape → ×, control → caret notation, wide → base + continuation +
 * filler spaces). Syntax colors come from the theme palette over the
 * row's lex spans (style = kind + 1, innermost span wins, gaps plain);
 * diagnostics underline their byte ranges in the error color; the
 * bracket pair gets the bracket color. Selection and block paint REVERSE.
 */

#define TTY_STYLE_CAP 1024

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
                     uint32_t fg, uint8_t flags, uint8_t width,
                     const uint8_t *seq, uint32_t seq_len)
{
    BrdTtyCell *c = tty_screen_at(&a->cur, row, col);
    if (!c) return;
    c->cp       = cp;
    c->fg       = fg;
    c->bg       = BRD_TTY_COLOR_DEFAULT;
    c->flags    = flags;
    c->width    = width;
    c->seq      = seq;
    c->seq_len  = seq_len;
    c->seq_hash = seq_len ? seq_hash_of(seq, seq_len) : 0;
}

static uint32_t style_fg(BrdTtyApp *a, uint8_t style)
{
    /* style = kind + 1 (apply_lex_styles); the palette slot is kind − 1 */
    return style >= 2 && (uint32_t)style - 2 < BRD_LEX_SYNTAX_COUNT
               ? a->theme.syntax[style - 2]
               : BRD_TTY_COLOR_DEFAULT;
}

/* One map entry → cells. screen_first is the cell coordinate of screen
 * column 0; sel marks the whole entry (selection columns are cluster
 * boundaries, so a partial intersection is the boundary case). */
static void fill_entry(BrdTtyApp *a, int32_t row, const BrdCmapEntry *e,
                       int32_t screen_first, const uint8_t *text,
                       uint32_t text_len, bool show_invis, bool sel,
                       uint8_t style, int32_t x0)
{
    int32_t screen_c = (int32_t)e->first_cell - screen_first + x0;
    uint32_t fg = style_fg(a, style);
    uint8_t base_flags = sel ? BRD_TTY_CF_REVERSE : 0;

    if (e->kind == BRD_CLUSTER_TAB) {
        for (uint32_t i = 0; i < e->cells; i++) {
            bool arrow = show_invis && i == 0;
            cell_put(a, row, screen_c + (int32_t)i,
                     arrow ? 0x2192u : 0x20u, fg,
                     (uint8_t)(arrow ? BRD_TTY_CF_DIM : 0) | base_flags,
                     1, NULL, 0);
        }
        return;
    }
    if (e->kind == BRD_CLUSTER_ESCAPE) {
        cell_put(a, row, screen_c, 0x00D7u, fg,
                 (uint8_t)(BRD_TTY_CF_DIM | base_flags), 1, NULL, 0);
        return;
    }

    uint32_t cp = brd_sesc_cp_at(text + e->byte_off, text_len - e->byte_off);
    const uint8_t *seq = text + e->byte_off;
    uint32_t seq_len = e->byte_len;

    if (cp != 0 && !tty_paint_cp_safe(cp)) {
        /* a control unit holds two cells: C0 and DEL in caret notation,
         * C1 with the byte-escape sign */
        uint8_t cflags = (uint8_t)(BRD_TTY_CF_DIM | base_flags);
        uint32_t head = cp >= 0x80u ? 0x00D7u : '^';
        uint32_t tail = cp >= 0x80u ? 0x20u
                      : cp == 0x7Fu ? '?' : cp ^ 0x40u;
        cell_put(a, row, screen_c, head, fg, cflags, 1, NULL, 0);
        for (uint32_t i = 1; i < e->cells; i++)
            cell_put(a, row, screen_c + (int32_t)i, i == 1 ? tail : 0x20u,
                     fg, cflags, 1, NULL, 0);
        return;
    }

    if (show_invis && cp == 0x20u) {
        cp = 0x00B7u;
        seq = NULL;
        seq_len = 0;
        base_flags |= BRD_TTY_CF_DIM;
    } else if (show_invis && brd_invis_base(cp)) {
        cp = 0x00FFFDu;
        seq = NULL;
        seq_len = 0;
    }

    uint32_t w = e->cells;
    if (w <= 1) {
        cell_put(a, row, screen_c, cp, fg, base_flags, 1, seq, seq_len);
        return;
    }
    /* Wide (or multi-cell) cluster: the base occupies two cells, the
     * middle is a continuation, the tail is erasing filler — the
     * terminal's own advance is never trusted. */
    cell_put(a, row, screen_c, cp, fg, base_flags, 2, seq, seq_len);
    for (uint32_t i = 1; i < w; i++) {
        bool filler = i >= 2;
        cell_put(a, row, screen_c + (int32_t)i, filler ? 0x20u : 0, fg,
                 base_flags, (uint8_t)(filler ? 1 : 0), NULL, 0);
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
    rs.byte1  = line == v->sel_row1
                    ? (uint32_t)v->sel_col1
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

/* Syntax style per cluster: spans are line-absolute, later spans win
 * (the innermost rule of apply_lex_styles). */
static void assign_styles(uint8_t *styles, const BrdCmapEntry *ents,
                          uint32_t n_ents, const BrdLexSpan *spans,
                          int n_spans)
{
    memset(styles, 0, n_ents);
    for (int s = 0; s < n_spans; s++) {
        uint32_t lo = 0, hi = n_ents;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            if (ents[mid].byte_off < spans[s].start) lo = mid + 1;
            else hi = mid;
        }
        uint8_t style = (uint8_t)(spans[s].kind + 1u);
        for (uint32_t i = lo; i < n_ents && ents[i].byte_off < spans[s].end;
             i++)
            styles[i] = style;
    }
}

/* Paint the cells of a byte range in one color/flag set (diagnostics,
 * bracket pair). */
static void highlight_cells(BrdTtyApp *a, int32_t sr,
                            const BrdCmapEntry *ents, uint32_t n_ents,
                            int32_t screen_first, uint32_t byte0,
                            uint32_t byte1, uint32_t fg, uint8_t flags,
                            int32_t x0)
{
    for (uint32_t i = 0; i < n_ents; i++) {
        const BrdCmapEntry *e = &ents[i];
        if (e->byte_off + e->byte_len <= byte0) continue;
        if (e->byte_off >= byte1) break;
        for (uint32_t k = 0; k < e->cells; k++) {
            BrdTtyCell *c = tty_screen_at(&a->cur, sr,
                                          (int32_t)e->first_cell
                                              - screen_first
                                              + (int32_t)k + x0);
            if (!c) continue;
            c->flags |= flags;
            if (fg != BRD_TTY_COLOR_DEFAULT) c->fg = fg;
        }
    }
}

static void blank_row(BrdTtyApp *a, int32_t sr)
{
    for (int32_t c = 0; c < a->cur.cols; c++)
        cell_put(a, sr, c, 0, BRD_TTY_COLOR_DEFAULT, 0, 1, NULL, 0);
}

/* EOL marks (↓ LF, ← CR) right after the line's last cell, dim like the
 * other invisibles. The caller proves the line end is in this window:
 * the map walk stopped at the text (last cluster at or before win_end),
 * not at its own forward margin. */
static void fill_eol_marks(BrdTtyApp *a, int pane, int32_t sr, int32_t line,
                           uint32_t cells, uint32_t win_first, int32_t x0,
                           const RowSel *rs)
{
    const BrdView *v = &a->edit[pane].view;
    uint8_t eol = brd_doc_line(v->doc, line)->eol;
    uint32_t marks[2];
    uint32_t n = 0;
    if (eol == BRD_EOL_LF || eol == BRD_EOL_CRLF) marks[n++] = 0x2193u;
    if (eol == BRD_EOL_CR || eol == BRD_EOL_CRLF) marks[n++] = 0x2190u;

    for (uint32_t i = 0; i < n; i++) {
        uint32_t cell = cells + i;
        if (cell < win_first) continue;
        int32_t sc = (int32_t)(cell - win_first) + x0;
        if (sc >= a->cur.cols) continue;
        uint8_t flags = BRD_TTY_CF_DIM;
        if (rs->active) {
            bool hit = rs->cell0 >= 0
                           ? (int32_t)cell >= rs->cell0
                                 && (int32_t)cell < rs->cell1
                           : line < v->sel_row1;
            if (hit) flags |= BRD_TTY_CF_REVERSE;
        }
        cell_put(a, sr, sc, marks[i], BRD_TTY_COLOR_DEFAULT, flags, 1,
                 NULL, 0);
    }
}

/* First cached live-find match whose row is >= line (matches are sorted). */
static int32_t find_hl_lower(const BrdTtyApp *a, int line)
{
    int32_t lo = 0, hi = a->find_hl_count;
    while (lo < hi) {
        int32_t mid = (lo + hi) / 2;
        if (a->find_hl[mid].row < line) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static void fill_row(BrdTtyApp *a, int pane, int32_t sr, int64_t vrow)
{
    BrdDoc *doc = a->edit[pane].view.doc;
    int32_t cols = a->cur.cols;
    int32_t x0 = a->gutter ? tty_render_gutter_width(a) : 0;
    blank_row(a, sr);
    if (x0 >= cols) return;   /* the gutter covers the screen: no text area */
    int line;
    uint32_t win_first, win_span;
    uint32_t seed_byte = 0;
    bool have_seed = false;

    if (a->edit[pane].view.wrap) {
        BrdWrapRow wr;
        if ((int64_t)vrow
                >= (int64_t)brd_wrap_total_rows(
                       a->edit[pane].view.wrap_state)
            || !brd_wrap_visual_to_row(a->edit[pane].view.wrap_state, doc,
                                       vrow, &wr)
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
        win_first = (uint32_t)a->edit[pane].view.h_scroll;
        win_span  = (uint32_t)(cols - x0);
    }

    BrdDeriv *d = have_seed
        ? brd_grid_ensure_map_seeded(doc, line, win_first, win_span,
                                     win_first, seed_byte)
        : brd_grid_ensure_map(doc, line, win_first, win_span);
    if (!d) return;

    BrdLineBytes lb = brd_doc_line_bytes(doc, line);
    RowSel rs = row_sel(&a->edit[pane], doc, line);
    bool show_inv = a->edit[pane].view.show_invisibles;

    if (d->count == 0) {
        if (show_inv && lb.len == 0)
            fill_eol_marks(a, pane, sr, line, 0, win_first, x0, &rs);
        return;
    }

    uint32_t lo = map_entry_at(d, win_first);
    uint32_t win_end = win_first + win_span;
    uint32_t hi = lo;
    while (hi < d->count && d->clusters[hi].first_cell < win_end) hi++;
    const BrdCmapEntry *ents = d->clusters + lo;
    uint32_t n_ents = hi - lo;
    if (n_ents == 0) return;

    uint8_t styles[TTY_STYLE_CAP];
    const BrdLexSpan *spans = NULL;
    int n_spans = 0;
    if (lb.len <= BRD_LEX_LINE_MAX)
        n_spans = brd_lex_line_view(doc, line, 0, lb.len, &spans, NULL);
    else
        n_spans = brd_lex_line_view(doc, line, ents[0].byte_off,
                                    ents[n_ents - 1].byte_off
                                        + ents[n_ents - 1].byte_len,
                                    &spans, NULL);
    if (n_spans > 0 && n_ents <= TTY_STYLE_CAP)
        assign_styles(styles, ents, n_ents, spans, n_spans);
    else if (n_ents <= TTY_STYLE_CAP)
        memset(styles, 0, n_ents);

    for (uint32_t i = 0; i < n_ents; i++) {
        fill_entry(a, sr, &ents[i], (int32_t)win_first, lb.ptr, lb.len,
                   show_inv, entry_selected(&rs, &ents[i]),
                   n_ents <= TTY_STYLE_CAP ? styles[i] : 0, x0);
    }

    if (show_inv && hi == d->count) {
        const BrdCmapEntry *last = &ents[n_ents - 1];
        uint32_t cells = last->first_cell + last->cells;
        if (cells <= win_end)
            fill_eol_marks(a, pane, sr, line, cells, win_first, x0, &rs);
    }

    for (int32_t i = find_hl_lower(a, line);
         i < a->find_hl_count && a->find_hl[i].row == line; i++) {
        const BrdFindMatch *m = &a->find_hl[i];
        uint8_t ff = (uint8_t)(BRD_TTY_CF_UNDERLINE
                               | (i == a->find_hl_current
                                      ? BRD_TTY_CF_BOLD : 0));
        highlight_cells(a, sr, ents, n_ents, (int32_t)win_first,
                        m->col, m->col + m->len,
                        BRD_TTY_COLOR_DEFAULT, ff, x0);
    }

    const BrdDiagSpan *dspans = NULL;
    uint32_t n_dspans = 0;
    if (brd_diag_line_view(doc, line, &dspans, &n_dspans) > 0) {
        for (int pass = 0; pass < 2; pass++) {
            uint32_t color = pass == 0 ? a->theme.warn : a->theme.error;
            for (uint32_t i = 0; i < n_dspans; i++) {
                bool is_warn = dspans[i].severity == BRD_DIAG_SEV_WARN;
                if ((pass == 0) != is_warn) continue;
                highlight_cells(a, sr, ents, n_ents, (int32_t)win_first,
                                dspans[i].start, dspans[i].end,
                                color, BRD_TTY_CF_UNDERLINE, x0);
            }
        }
    }

    const BrdView *v = &a->edit[pane].view;
    if (v->brk_kind == BRD_BRACKET_MATCH
        || v->brk_kind == BRD_BRACKET_UNMATCHED) {
        uint32_t fg = v->brk_kind == BRD_BRACKET_UNMATCHED
            ? a->theme.error : a->theme.bracket;
        if (v->brk_row0 >= 0 && line == v->brk_row0)
            highlight_cells(a, sr, ents, n_ents, (int32_t)win_first,
                            (uint32_t)v->brk_col0,
                            (uint32_t)v->brk_col0 + v->brk_len0,
                            fg, 0, x0);
        if (v->brk_row1 >= 0 && line == v->brk_row1)
            highlight_cells(a, sr, ents, n_ents, (int32_t)win_first,
                            (uint32_t)v->brk_col1,
                            (uint32_t)v->brk_col1 + v->brk_len1,
                            fg, 0, x0);
    }
}

/* Screen cell of the caret: the same cell-first rule as win. */
static void caret_screen(BrdTtyApp *a, int pane, int32_t base,
                         int32_t *out_row, int32_t *out_col)
{
    const BrdView *v = &a->edit[pane].view;
    BrdDoc *doc = v->doc;
    int32_t sr = 0, sc = 0;

    if (v->wrap) {
        uint32_t cell = 0;
        if (!brd_wrap_byte_cell(v->wrap_state, doc, v->caret_row,
                                (uint32_t)v->caret_col, &cell))
            /* a line that fits one row has no breaks to resolve against */
            cell = brd_grid_cell_of_col(doc, v->caret_row,
                                        (uint32_t)v->caret_col);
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
    if (a->cur.rows < 1 || a->cur.cols < 1) {
        *out_row = 0;
        *out_col = 0;
        return;
    }
    int32_t rows = a->vp[pane].rows;
    int32_t cells = a->vp[pane].cells;
    if (rows > 0) {
        if (sr < 0) sr = 0;
        if (sr >= rows) sr = rows - 1;
    } else {
        sr = 0;
    }
    if (cells > 0) {
        if (sc < 0) sc = 0;
        if (sc >= cells) sc = cells - 1;
    } else {
        sc = 0;
    }
    int32_t row = (rows > 0 ? sr : 0) + base;
    int32_t col = sc + (a->gutter ? tty_render_gutter_width(a) : 0);
    if (row < 0) row = 0;
    if (row >= a->cur.rows) row = a->cur.rows - 1;
    if (col < 0) col = 0;
    if (col >= a->cur.cols) col = a->cur.cols - 1;
    *out_row = row;
    *out_col = col;
}

/* ── statusline ─────────────────────────────────────────────────────── */

static const char *eol_summary(const BrdDoc *doc)
{
    if (doc->is_mixed_eol) return "Mixed";
    return brd_eol_name(doc->paste_eol);
}

static void status_details(BrdTtyApp *a, char *out, size_t cap)
{
    if (a->mode == TTY_MODE_CONFIRM) {
        char qbuf[192];
        qbuf[0] = 0;
        const char *q = "[Modified] Save changes? (y/n/Esc)";
        if (a->confirm_target) {
            char brief[128];
            tty_render_path_brief(a->confirm_path, 60, brief, sizeof brief);
            snprintf(qbuf, sizeof qbuf, "Overwrite %s%s? (y/n/Esc)",
                     a->confirm_path_is_pdf ? "PDF " : "", brief);
            q = qbuf;
        } else if (a->confirm_goal == TTY_CONFIRM_OVERWRITE) {
            q = a->has_save_resume_goal
                    ? "File changed on disk: y=Save Over, Esc=Cancel"
                    : "File changed on disk: y=Save Over, n=Reload, Esc=Cancel";
        } else if (a->confirm_goal == TTY_CONFIRM_ELEVATE) {
            q = "Save with administrator rights? [y/N]";
        } else if (a->confirm_goal == TTY_CONFIRM_CUT_UNPUBLISHED) {
            q = "Last cut was not published; quit anyway? (y/N)";
        } else if (a->confirm_goal == TTY_CONFIRM_RELOAD) {
            q = "Discard changes and reload? (y/n/Esc)";
        } else if (a->confirm_goal == TTY_CONFIRM_NEW) {
            q = "Discard changes and create a new document? (y/n/Esc)";
        } else if (a->confirm_goal == TTY_CONFIRM_REPLACE_ALL) {
            snprintf(qbuf, sizeof qbuf, "Replace %d occurrences? (y/n/Esc)",
                     a->confirm_count);
            q = qbuf;
        } else if (a->confirm_goal == TTY_CONFIRM_RECOVERY_DELETE) {
            const char *path = "container";
            if (a->rec_list.items && a->rec_list.sel >= 0
                && a->rec_list.sel < a->rec_list.count)
                path = a->rec_list.items[a->rec_list.sel].hdr.has_path
                           ? a->rec_list.items[a->rec_list.sel].hdr.path
                           : "untitled";
            char brief[128];
            tty_render_path_brief(path, 60, brief, sizeof brief);
            snprintf(qbuf, sizeof qbuf, "Discard recovery for %s? (y/n/Esc)",
                     brief);
            q = qbuf;
        } else if (a->confirm_goal == TTY_CONFIRM_RECOVERY_OPEN) {
            q = "Save changes before opening Recovery? (y/n/Esc)";
        }
        if (a->msg[0]) snprintf(out, cap, "%s  %s", q, a->msg);
        else snprintf(out, cap, "%s", q);
        return;
    }
    if (a->msg[0]) {
        snprintf(out, cap, "%s", a->msg);
        return;
    }
    if (a->paste_stalled) {
        snprintf(out, cap,
                 "Paste stalled: input is text; Esc alone ends");
        return;
    }
    const BrdEditState *st = &a->edit[a->pane];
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
    if (tty_session_dirty(a))
        strncat(flag, "M ", sizeof flag - strlen(flag) - 1);
    if (v->overwrite) strncat(flag, "OVR ", sizeof flag - strlen(flag) - 1);
    if (a->mark_latch) strncat(flag, "SEL ", sizeof flag - strlen(flag) - 1);
    if (v->wrap) strncat(flag, "WRAP", sizeof flag - strlen(flag) - 1);
    size_t flen = strlen(flag);
    if (flen && flag[flen - 1] == ' ') flag[flen - 1] = 0;

    char tail[128];
    tail[0] = 0;
    BrdDoc *doc = a->sess.doc;
    if (a->find_info[0])
        snprintf(tail + strlen(tail), sizeof tail - strlen(tail), "%s ",
                 a->find_info);
    if (doc && doc->escape_count)
        snprintf(tail + strlen(tail), sizeof tail - strlen(tail), "×%u ",
                 doc->escape_count);
    if (a->sess.file && a->sess.file->is_binary)
        strncat(tail, "bin ", sizeof tail - strlen(tail) - 1);
    uint32_t errors = 0, warnings = 0;
    if (doc) brd_diag_counts(doc, &errors, &warnings);
    bool cut = doc && brd_diag_truncated(doc);
    if (errors)
        snprintf(tail + strlen(tail), sizeof tail - strlen(tail),
                 cut ? "%u+ err " : "%u err ", errors);
    if (warnings)
        snprintf(tail + strlen(tail), sizeof tail - strlen(tail),
                 cut ? "%u+ warn " : "%u warn ", warnings);
    float prog = tty_scan_progress(a);
    if (prog >= 0.0f)
        snprintf(tail + strlen(tail), sizeof tail - strlen(tail),
                 "scan %d%% ", (int)(prog * 100.0f));
    size_t tlen = strlen(tail);
    if (tlen && tail[tlen - 1] == ' ') tail[tlen - 1] = 0;

    snprintf(out, cap, "%s | %s%s | %s | %s | %s%s%s", pos,
             brd_enc_name(a->sess.encoding), a->sess.bom ? ", BOM" : "",
             eol_summary(doc), flag[0] ? flag : "-",
             brd_lang_display_name(a->sess.lang), tail[0] ? " | " : "",
             tail);
}

static void render_status(BrdTtyApp *a)
{
    int32_t row = a->cur.rows - 1;
    int32_t cols = a->cur.cols;
    for (int32_t c = 0; c < cols; c++)
        cell_put(a, row, c, ' ', BRD_TTY_COLOR_DEFAULT, BRD_TTY_CF_REVERSE,
                 1, NULL, 0);
    char det[320];
    status_details(a, det, sizeof det);
    size_t dl = strlen(det);
    size_t avail = (size_t)cols;
    if (a->msg[0] && a->mode != TTY_MODE_CONFIRM) {
        /* the message owns the whole row: the caret/path details of the
         * current document would only obscure what went wrong */
        int32_t badge = a->msg_error ? tty_app_badge_cells(cols) : 0;
        if (badge == 7)
            tty_render_text_utf8(a, row, 0, " ERROR ", 7, 0x000000u, 0);
        else if (badge == 2)
            tty_render_text_utf8(a, row, 0, "! ", 2, 0x000000u, 0);
        /* cell_put resets bg, so the badge background is set after its
         * glyphs: the painter diffs cells, not styles */
        for (int32_t i = 0; i < badge; i++) {
            BrdTtyCell *c = tty_screen_at(&a->cur, row, i);
            if (c) c->bg = a->theme.error;
        }
        tty_render_text_utf8(a, row, badge, a->msg,
                             (uint32_t)strlen(a->msg),
                             BRD_TTY_COLOR_DEFAULT, BRD_TTY_CF_REVERSE);
        return;
    }
    if (a->mode == TTY_MODE_CONFIRM || dl + 2 >= avail) {
        /* a modal question replaces the caret/path block outright */
        tty_render_text_utf8(a, row, 0, det, (uint32_t)dl,
                             BRD_TTY_COLOR_DEFAULT, BRD_TTY_CF_REVERSE);
        return;
    }
    const char *p = a->sess.has_path ? a->sess.path : "[No Name]";
    char pbuf[sizeof a->sess.path + 8];
    tty_render_path_brief(p, (int32_t)(avail - dl - 2), pbuf, sizeof pbuf);
    int32_t cells = tty_render_text_utf8(a, row, 0, pbuf,
                                         (uint32_t)strlen(pbuf),
                                         BRD_TTY_COLOR_DEFAULT,
                                         BRD_TTY_CF_REVERSE);
    tty_render_text_utf8(a, row, cells + 2, det, (uint32_t)dl,
                         BRD_TTY_COLOR_DEFAULT, BRD_TTY_CF_REVERSE);
}

/* ── gutter ─────────────────────────────────────────────────────────── */

int32_t tty_render_gutter_width(struct BrdTtyApp *a)
{
    if (!a->gutter) return 0;
    uint32_t n = a->sess.doc ? (uint32_t)a->sess.doc->line_count : 1;
    int32_t digits = 1;
    while (n >= 10) {
        n /= 10;
        digits++;
    }
    return digits + 1 >= 3 ? digits + 1 : 3;
}

/* Numbers sit on the first visual row of every logical line; the caret
 * line keeps the plain fg, the rest are dim. */
static void render_gutter(BrdTtyApp *a)
{
    char num[32];
    int32_t w = tty_render_gutter_width(a);
    if (w < 1) w = 1;
    if (w > (int32_t)sizeof num - 2) w = (int32_t)sizeof num - 2;
    int32_t top = TTY_MENU_BAR_ROWS;
    int pane_count = a->split ? 2 : 1;
    for (int p = 0; p < pane_count; p++) {
        int32_t base = top + (p == 1 ? a->vp[0].rows + 1 : 0);
        BrdDoc *doc = a->edit[p].view.doc;
        const BrdView *v = &a->edit[p].view;
        for (int32_t r = 0; r < a->vp[p].rows; r++) {
            int32_t sr = base + r;
            if (sr < 0 || sr >= a->cur.rows) break;
            int64_t vrow = (int64_t)v->v_scroll + r;
            int line = -1;
            if (v->wrap) {
                BrdWrapRow wr;
                if ((int64_t)vrow
                        < (int64_t)brd_wrap_total_rows(v->wrap_state)
                    && brd_wrap_visual_to_row(v->wrap_state, doc, vrow, &wr)
                    && wr.start_byte == 0
                    && (int64_t)wr.line < doc->line_count)
                    line = wr.line;
            } else if (vrow < doc->line_count) {
                line = (int)vrow;
            }
            memset(num, ' ', (size_t)w);
            num[w] = 0;
            if (line >= 0)
                snprintf(num, sizeof num, "%*d ", (int)w - 1, line + 1);
            int sev = -1;
            if (line >= 0 && doc) {
                const BrdDiagSpan *ds = NULL;
                uint32_t dn = 0;
                if (brd_diag_line_view(doc, line, &ds, &dn) > 0) {
                    sev = BRD_DIAG_SEV_WARN;
                    for (uint32_t k = 0; k < dn; k++) {
                        if (ds[k].severity != BRD_DIAG_SEV_WARN) {
                            sev = BRD_DIAG_SEV_ERROR;
                            break;
                        }
                    }
                }
            }
            uint32_t fg = sev == BRD_DIAG_SEV_ERROR
                              ? a->theme.error
                              : sev == BRD_DIAG_SEV_WARN
                                    ? a->theme.warn
                                    : line >= 0 && line == v->caret_row
                                          ? BRD_TTY_COLOR_DEFAULT
                                          : a->theme.dim;
            for (int32_t c = 0; c < w && c < a->cur.cols; c++) {
                uint8_t ch = (uint8_t)(num[c] ? num[c] : ' ');
                cell_put(a, sr, c, ch < 0x80u ? ch : '?', fg, 0, 1, NULL,
                         0);
            }
        }
    }
}

/* ── overlay primitives ─────────────────────────────────────────────── */

void tty_render_fill_rect(struct BrdTtyApp *a, int32_t row, int32_t col,
                          int32_t rows, int32_t cols, uint32_t fg,
                          uint8_t flags)
{
    for (int32_t r = row; r < row + rows; r++)
        for (int32_t c = col; c < col + cols; c++)
            cell_put(a, r, c, 0, fg, flags, 1, NULL, 0);
}

int32_t tty_render_text_out(struct BrdTtyApp *a, int32_t row, int32_t col,
                            const char *text, uint32_t fg, uint8_t flags)
{
    int32_t n = 0;
    for (const char *p = text; *p; p++, n++) {
        uint8_t b = (uint8_t)*p;
        uint32_t cp = b < 0x80u ? (uint32_t)b : '?';
        if (!tty_paint_cp_safe(cp)) cp = '?';
        cell_put(a, row, col + n, cp, fg, flags, 1, NULL, 0);
    }
    return n;
}

void tty_render_put_cp(struct BrdTtyApp *a, int32_t row, int32_t col,
                       uint32_t cp, uint32_t fg, uint8_t flags)
{
    cell_put(a, row, col, cp, fg, flags, 1, NULL, 0);
}

/* One UTF-8 scalar; false for a malformed lead byte, a broken
 * continuation, an overlong form, a surrogate or an out-of-range value. */
static bool utf8_at(const uint8_t *s, uint32_t len, uint32_t pos,
                    uint32_t *cp, uint32_t *adv)
{
    uint32_t b = s[pos];
    if (b < 0x80u) {
        *cp = b;
        *adv = 1;
        return true;
    }
    uint32_t need, v, min;
    if ((b & 0xE0u) == 0xC0u) {
        need = 1; v = b & 0x1Fu; min = 0x80u;
    } else if ((b & 0xF0u) == 0xE0u) {
        need = 2; v = b & 0x0Fu; min = 0x800u;
    } else if ((b & 0xF8u) == 0xF0u) {
        need = 3; v = b & 0x07u; min = 0x10000u;
    } else {
        return false;
    }
    if (pos + need >= len) return false;
    for (uint32_t k = 1; k <= need; k++) {
        uint32_t c = s[pos + k];
        if ((c & 0xC0u) != 0x80u) return false;
        v = (v << 6) | (c & 0x3Fu);
    }
    if (v < min || v > 0x10FFFFu || (v >= 0xD800u && v <= 0xDFFFu))
        return false;
    *cp = v;
    *adv = need + 1;
    return true;
}

/* Display width of a scalar as overlays draw it: a control codepoint
 * becomes '?', the rest follows the core width table (never below one
 * cell). */
static uint32_t utf8_width(uint32_t cp)
{
    if (!tty_paint_cp_safe(cp)) return 1;
    uint32_t w = brd_width_cells(cp);
    return w < 1 ? 1 : w;
}

int32_t tty_render_text_utf8(struct BrdTtyApp *a, int32_t row, int32_t col,
                             const char *text, uint32_t len, uint32_t fg,
                             uint8_t flags)
{
    const uint8_t *s = (const uint8_t *)text;
    int32_t x = 0;
    for (uint32_t pos = 0; pos < len; ) {
        uint32_t cp, adv;
        if (!utf8_at(s, len, pos, &cp, &adv)) {
            cp = '?';
            adv = 1;
        }
        pos += adv;
        if (!tty_paint_cp_safe(cp)) cp = '?';
        uint32_t w = utf8_width(cp);
        if (col + x + (int32_t)w > a->cur.cols) break;
        cell_put(a, row, col + x, cp, fg, flags,
                 (uint8_t)(w > 1 ? 2 : 1), NULL, 0);
        for (uint32_t i = 1; i < w; i++)
            cell_put(a, row, col + x + (int32_t)i, i >= 2 ? 0x20u : 0, fg,
                     flags, (uint8_t)(i >= 2 ? 1 : 0), NULL, 0);
        x += (int32_t)w;
    }
    return x;
}

int32_t tty_render_utf8_cells(const char *text, uint32_t len)
{
    const uint8_t *s = (const uint8_t *)text;
    int32_t cells = 0;
    for (uint32_t pos = 0; pos < len; ) {
        uint32_t cp, adv;
        if (!utf8_at(s, len, pos, &cp, &adv)) {
            cp = '?';
            adv = 1;
        }
        pos += adv;
        cells += (int32_t)utf8_width(cp);
    }
    return cells;
}

uint32_t tty_render_utf8_byte_at_cell(const char *text, uint32_t len,
                                      int32_t cell)
{
    const uint8_t *s = (const uint8_t *)text;
    int32_t x = 0;
    uint32_t pos = 0;
    while (pos < len) {
        uint32_t cp, adv;
        if (!utf8_at(s, len, pos, &cp, &adv)) {
            cp = '?';
            adv = 1;
        }
        uint32_t w = utf8_width(cp);
        if (cell < x + (int32_t)w)
            return (cell - x) * 2 >= (int32_t)w ? pos + adv : pos;
        x += (int32_t)w;
        pos += adv;
    }
    return len;
}

uint32_t tty_render_utf8_suffix(const char *text, uint32_t len,
                                int32_t room)
{
    const uint8_t *s = (const uint8_t *)text;
    int32_t cells = tty_render_utf8_cells(text, len);
    uint32_t pos = 0;
    while (cells > room && pos < len) {
        uint32_t cp, adv;
        if (!utf8_at(s, len, pos, &cp, &adv)) {
            cp = '?';
            adv = 1;
        }
        cells -= (int32_t)utf8_width(cp);
        pos += adv;
    }
    return pos;
}

/* Byte offset of the longest prefix that fits `room` cells; a wide glyph
 * whose second half would overrun stays out. */
static uint32_t cell_prefix(const char *text, uint32_t len, int32_t room)
{
    const uint8_t *s = (const uint8_t *)text;
    uint32_t pos = tty_render_utf8_byte_at_cell(text, len, room);
    if (pos > len) pos = len;
    while (pos > 0 && tty_render_utf8_cells(text, pos) > room) {
        pos--;
        while (pos > 0 && (s[pos] & 0xC0u) == 0x80u) pos--;
    }
    return pos;
}

void tty_render_path_brief(const char *path, int32_t room, char *out,
                           uint32_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!path || !path[0] || room <= 0) return;

    uint32_t len = (uint32_t)strlen(path);
    int32_t cells = tty_render_utf8_cells(path, len);
    if (cells <= room) {
        snprintf(out, cap, "%s", path);
        return;
    }
    if (room <= 3) {
        uint32_t from = tty_render_utf8_suffix(path, len, room);
        snprintf(out, cap, "%s", path + from);
        return;
    }

    uint32_t root = path[0] == '/' ? 1 : 0;
    const char *leaf = NULL;
    for (uint32_t i = len; i > root; i--) {
        if (path[i - 1] == '/') {
            leaf = path + i;
            break;
        }
    }
    if (!leaf && root < len) leaf = path + root;
    uint32_t leaf_len = leaf ? (uint32_t)strlen(leaf) : 0;
    uint32_t tail = leaf ? (uint32_t)(leaf - path) : len;
    int32_t avail = room - 2;                       /* the "…/" ellipsis */
    int32_t tail_cells = tty_render_utf8_cells(path + tail, len - tail);

    if (leaf_len > 0 && tail_cells <= avail) {
        /* The tail may grow up to 60% of the budget, never below the
         * leaf; the rest goes to the head, which ends inside a dropped
         * directory when the budget does not reach its start. */
        int32_t target = avail * 3 / 5;
        if (target > tail_cells) {
            for (uint32_t i = tail; i > root; i--) {
                if (path[i - 1] != '/') continue;
                int32_t grown = tty_render_utf8_cells(path + i, len - i);
                if (grown > target) break;
                tail = i;
                tail_cells = grown;
            }
        }
        uint32_t head = cell_prefix(path, len, avail - tail_cells);
        snprintf(out, cap, "%.*s…/%s", (int)head, path, path + tail);
        return;
    }

    /* The leaf alone does not fit: keep the root and the end of the
     * leaf, so the extension survives. */
    if (root > 0 && root + 2 < (uint32_t)room && leaf_len > 0) {
        int32_t keep = room - (int32_t)root - 2;
        uint32_t from = tty_render_utf8_suffix(leaf, leaf_len, keep);
        if (from > 0 && from < leaf_len) {
            snprintf(out, cap, "%.*s…/%s", (int)root, path, leaf + from);
            return;
        }
    }

    uint32_t from = tty_render_utf8_suffix(path, len, room - 1);
    snprintf(out, cap, "…%s", path + from);
}

/* ── frame + emit ───────────────────────────────────────────────────── */

void tty_render_paint(BrdTtyApp *a)
{
    a->needs_paint = false;

    tty_out_clear(&a->out);
    if (a->cur.rows < 1 || a->cur.cols < 1) return;
    int32_t rows = a->cur.rows;
    int32_t top = TTY_MENU_BAR_ROWS;
    for (int32_t r = 0; r < a->vp[0].rows && top + r < rows; r++)
        fill_row(a, 0, top + r, (int64_t)a->edit[0].view.v_scroll + r);
    int32_t sep_row = top + a->vp[0].rows;
    if (a->split) {
        /* the visible divider takes one row from the text area */
        if (sep_row >= 0 && sep_row < rows) {
            for (int32_t c = 0; c < a->cur.cols; c++)
                cell_put(a, sep_row, c, 0, BRD_TTY_COLOR_DEFAULT,
                         BRD_TTY_CF_REVERSE, 1, NULL, 0);
        }
        for (int32_t r = 0; r < a->vp[1].rows
                            && sep_row + 1 + r < rows; r++)
            fill_row(a, 1, sep_row + 1 + r,
                     (int64_t)a->edit[1].view.v_scroll + r);
    }
    if (a->gutter) render_gutter(a);
    /* the inactive pane's caret marks its position with an underline on
     * the cell; only the active pane gets the terminal cursor */
    if (a->split) {
        int32_t ir = 0, ic = 0;
        caret_screen(a, a->pane ^ 1,
                     top + (a->pane == 0 ? a->vp[0].rows + 1 : 0), &ir, &ic);
        BrdTtyCell *c = tty_screen_at(&a->cur, ir, ic);
        if (c) c->flags |= BRD_TTY_CF_UNDERLINE;
    }
    if (a->cur.rows > 1) {
        if (a->mode == TTY_MODE_PROMPT)
            tty_minibuf_render(a);
        else
            render_status(a);
    }
    tty_menu_render(a);
    if (a->mode == TTY_MODE_SETTINGS) tty_settings_render(a);
    if (a->mode == TTY_MODE_SAVE_OPTS) tty_save_opts_render(a);
    if (a->mode == TTY_MODE_ABOUT) tty_about_render(a);
    if (a->mode == TTY_MODE_REC_PROMPT) tty_recovery_prompt_render(a);
    if (a->mode == TTY_MODE_REC_LIST) tty_recovery_list_render(a);

    tty_paint_diff(&a->cur, &a->prev, &a->paint, &a->out);
    if (a->out.len
        && !a->ops.write_out(a->ops.ud, a->out.p, (int)a->out.len)) {
        a->failed = true;
        a->quit = true;
        return;
    }

    if (a->mode == TTY_MODE_PROMPT) {
        a->caret_row = a->cur.rows - 1;
        int col = tty_minibuf_caret_col(a);
        if (col < 0) col = 0;
        a->caret_col = col < a->cur.cols ? col : a->cur.cols - 1;
    } else {
        caret_screen(a, a->pane,
                     top + (a->pane == 1 ? a->vp[0].rows + 1 : 0),
                     &a->caret_row, &a->caret_col);
    }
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
