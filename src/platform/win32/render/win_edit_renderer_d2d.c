#define _CRT_SECURE_NO_WARNINGS
#include "win_edit_renderer.h"
#include "core/diag/brd_diag.h"
#include "core/brd_glyphs.h"
#include "win_edit_fonts.h"
#include "win_theme.h"
#include "platform/win32/d2d_com/win_d2d_wrap.h"
#include "platform/win32/win_log.h"
#include "core/brd_grid.h"
#include "core/brd_cluster.h"
#include "core/brd_eaw.h"
#include "core/brd_sesc.h"
#include "core/brd_wrap.h"
#include "core/lex/brd_lex.h"
#include "core/brd_bracket.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/*
 * win_edit_renderer_d2d.c — HwndRenderTarget backend (D2D 1.0 / DWrite
 * 1.0, Windows 7 base).
 *
 * Frame: Clear -> selection/xhair/bracket fills -> glyphs -> EOL markers
 * -> gutter -> EOF marker -> caret -> scan mark.
 *
 * Per-row span cache keyed (row, doc_id, h_scroll, viewport, content_version,
 * font_version, invisibles). Span cells come from the core cluster map
 * (BrdCluster.cells); DirectWrite is used for shaping and drawing only,
 * never for width decisions. Simple rows (every cluster one cell, no
 * tabs/escapes) skip per-cluster font-slot segmentation.
 */

#define FONT_PT            12.0f
#define PAD_LEFT_PX        4.0f
#define PAD_TOP_PX         1.0f
#define PAD_RIGHT_CELLS    2.0f    /* room for the EOL markers      */
#define GUTTER_RESERVE_DIGITS 1    /* spare digit cell beyond the widest number */
#define GUTTER_HIDDEN_INSET_PX 1.0f /* keeps text off the client edge */
#define SLICE_MARGIN_CELLS 4
#define CACHE_MIN_SLOTS    256
#define CACHE_MAX_SLOTS    4096
#define CACHE_NONE         UINT32_MAX

enum {
    FONT_BASE = 0, FONT_CJK = 1, FONT_SYMBOL = 2, FONT_EMOJI = 3,
    FONT_COUNT = 4,
};

static const WCHAR *const k_cjk_fonts[] = {
    L"Meiryo", L"Yu Gothic", L"MS Gothic", L"Segoe UI", NULL
};
static const WCHAR *const k_symbol_fonts[] = {
    L"Segoe UI Symbol", L"Segoe UI", NULL
};
/* The color backend draws the emoji itself; the monochrome one keeps the
 * symbol font it always used, so the HwndRT picture does not change. */
static const WCHAR *const k_emoji_color_fonts[] = {
    L"Segoe UI Emoji", L"Segoe UI Symbol", L"Segoe UI", NULL
};
static const WCHAR *const k_emoji_plain_fonts[] = {
    L"Segoe UI Symbol", L"Segoe UI Emoji", L"Segoe UI", NULL
};

static BrdColor rgb(BrdThemeColor c)
{
    BrdColor o = { c.r, c.g, c.b, c.a };
    return o;
}

static BrdColor error_badge_color(BrdThemeColor c)
{
    BrdColor o = { c.r, c.g, c.b, 0.22f };
    return o;
}

static BrdColor warn_badge_color(BrdThemeColor c)
{
    BrdColor o = { c.r, c.g, c.b, 0.22f };
    return o;
}

typedef struct {
    uint32_t u16_off;    /* segment text inside the row's UTF-16 buffer */
    uint32_t u16_len;
    uint32_t first_cl;   /* index of the first slice cluster            */
    uint32_t cl_count;
    uint8_t  slot;
    BrdTextLayout *layout; /* shaped once per row-cache lifetime (device-
                            * independent), released on invalidation */
} RowSegment;

typedef struct {
    bool     used;          /* slot holds a ready entry for its key */
    bool     tomb;          /* deleted entry: keep probing past it */
    bool     invis;
    int      row;
    int32_t  slice_first;   /* first cell of the built window (h_scroll
                             * in plain mode, the visual row start in wrap) */
    uint32_t span_cells;
    uint32_t margin;        /* slice margin cells the layout was built with */
    uint32_t version;
    uint32_t font_version;
    uint32_t lex_id;        /* attachment id; 0 = highlighting off */
    uint32_t span_gen;      /* tier-A publish generation; 0 = tier B */
    uint32_t tab_size;
    uint32_t line_len;
    uint32_t line_cells;
    bool     covers_end;   /* the slice includes the line's last cluster */
    bool     all_simple;   /* map window: every cluster 1 cell / 1 glyph */
    uint32_t doc_id;    /* not the pointer: malloc recycles addresses */

    uint32_t lru_prev, lru_next;   /* indexes in the slot table; CACHE_NONE */

    BrdSpan         *spans;
    uint32_t         span_count, span_cap;
    BrdDisplayCluster *slice_cl;
    uint32_t         cl_count, cl_cap;
    uint16_t        *u16;
    uint32_t         u16_len, u16_cap;
    RowSegment      *segs;
    uint32_t         seg_count, seg_cap;

    uint32_t         far_col;   /* last out-of-slice column looked up    */
    float            far_x;     /* its exact window-relative px          */
} RowCache;

/* Identity of a row-cache entry. The doc pointer is deliberately absent:
 * doc_id is unique per instance and malloc recycles addresses. lex_id is 0
 * while highlighting is off and lang + 1 otherwise, so turning syntax off
 * or switching language cannot reuse colours built by another lexer.
 * span_gen is the row's tier-A publish generation, not the document's
 * lex_gen: the generation moves on every background scan step, and keying
 * on it rebuilt the whole viewport per frame. Content edits drop their row
 * range through invalidate_rows instead of a document-wide version. */
typedef struct {
    uint32_t doc_id;
    int      row;
    int32_t  slice_first;
    uint32_t span_cells;
    uint32_t margin;
    bool     invis;
    uint32_t font_version;
    uint32_t lex_id;
    uint32_t span_gen;
    uint32_t tab_size;
} RowKey;

struct EditRenderer {
    BrdD2DFactory  *d2d;
    BrdDWFactory    *dw;
    BrdRenderParams *rp;
    BrdTextFormat   *fmt[FONT_COUNT];
    BrdRenderTarget *rt;
    BrdBrush        *brush_text, *brush_bg, *brush_caret, *brush_dim;
    BrdBrush        *brush_gutter;
    BrdBrush        *brush_sel, *brush_xhair, *brush_caret_blk;
    BrdBrush        *brush_bracket;
    BrdBrush        *brush_scan;
    BrdBrush        *brush_error;
    BrdBrush        *brush_error_badge;
    BrdBrush        *brush_warn;
    BrdBrush        *brush_warn_badge;
    BrdBrush        *brush_find, *brush_find_current;
    BrdBrush        *brush_find_edge, *brush_find_other_edge;
    BrdBrush        *brush_syntax[BRD_LEX_SYNTAX_COUNT];
    uint8_t          syntax_count;
    BrdTheme         theme;

    UINT     dpi;
    float    font_pt;
    float    font_px;
    float    cell_w, line_h, ascent;
    float    font_ascent[FONT_COUNT];   /* baseline per font slot      */
    uint32_t font_version;
    bool     show_gutter;
    bool     color_glyphs;          /* target can draw color glyph layers */
    WCHAR    font_families[FONT_COUNT][64];
    float    scan_mark;             /* 0..1 progress, < 0 hidden */
    HWND     hwnd;
    UINT     width, height;

    RowCache         *cache;         /* open-addressing slot table */
    uint32_t          row_cap, row_used;
    uint32_t          lru_head, lru_tail;
    uint32_t          cache_hits, cache_misses, cache_evictions;
    BrdGlyphCluster  *draw_cl;
    uint32_t          draw_cl_cap;
    uint32_t          slice_overflows;
    BrdFillRect      *fills;
    uint32_t          fills_cap;
    uint32_t          fills_dropped;
    bool              fills_warned;
    bool              warned_glyph_mismatch;
    BrdFindMatch     *find_matches;
    int32_t           find_count;
    BrdFindMatch      find_current;
    bool              find_current_valid;
    uint32_t          find_fragments_dropped;
    bool              find_dropped_warned;
    struct FindVisEntry *find_vis;
    uint32_t          find_vis_cap;
#ifdef BRED4_RENDER_DIAGNOSTICS
    int32_t           fill_calls;
    int32_t           fill_fail_from;   /* < 0: every call succeeds */
#endif
    int32_t   caretclip_row, caretclip_col, caretclip_scroll;
};

/* ── small helpers ─────────────────────────────────────────────────── */

static void row_cache_release_layouts(RowCache *c);
static void cache_clear(EditRenderer *r);
static bool cache_reserve(EditRenderer *r, uint32_t need);

static float diag_unit(const EditRenderer *r)
{
    float u = (float)r->dpi / 96.0f;
    return u < 1.0f ? 1.0f : u;
}

static bool grow(void **p, uint32_t *cap, uint32_t need, size_t elem)
{
    if (need <= *cap) return true;
    uint32_t ncap = *cap ? *cap : 64;
    while (ncap < need) ncap *= 2;
    void *q = realloc(*p, (size_t)ncap * elem);
    if (!q) return false;
    *p   = q;
    *cap = ncap;
    return true;
}

/* Gutter width in px: line-number digits plus one spare digit cell and
 * one cell of padding on each side. Cells carry DPI and font size. */
static float gutter_w(const EditRenderer *r, const BrdDoc *doc)
{
    int lines = doc && doc->line_count > 0 ? doc->line_count : 1;
    int digits = 1 + GUTTER_RESERVE_DIGITS;
    while (lines >= 10) {
        lines /= 10;
        digits++;
    }
    return (float)(digits + 2) * r->cell_w;
}

/* Gutter width at the band's left edge: the hidden gutter keeps only the
 * 1px inset, so the crosshair row starts there. */
static float gutter_w_on(const EditRenderer *r, const BrdDoc *doc)
{
    return r->show_gutter ? gutter_w(r, doc) : GUTTER_HIDDEN_INSET_PX;
}

/* Width of the painted band and numbers: zero when the gutter is off. */
static float gutter_draw_w(const EditRenderer *r, const BrdDoc *doc)
{
    return r->show_gutter ? gutter_w(r, doc) : 0.0f;
}

/* Left edge of the text area: gutter + text pad, or just the 1px inset
 * when the gutter is hidden. */
static float left_inset(const EditRenderer *r, const BrdDoc *doc)
{
    return r->show_gutter ? gutter_w(r, doc) + PAD_LEFT_PX
                          : GUTTER_HIDDEN_INSET_PX;
}

static bool view_wrap(const BrdView *view)
{
    return view->wrap && view->wrap_state != NULL;
}

/* Client x where the rendered window starts. Span coordinates are
 * relative to the window's first cell — h_scroll in plain mode, the
 * wrapped row start in wrap — so only in wrap is the horizontal offset a
 * shift of the origin (it exists below the wrap width floor only, and
 * scrolling then costs no row rebuilds). */
static float origin_x(const EditRenderer *r, const BrdView *view)
{
    float x = left_inset(r, view->doc);
    if (view_wrap(view) && view->h_scroll > 0)
        x -= (float)view->h_scroll * r->cell_w;
    return x;
}

static uint32_t viewport_cells(const EditRenderer *r, const BrdDoc *doc)
{
    float w = (float)r->width - left_inset(r, doc)
            - PAD_RIGHT_CELLS * r->cell_w;
    if (w <= 0.0f || r->cell_w <= 0.0f) return 1;
    return (uint32_t)(w / r->cell_w) + 1u;
}

static uint32_t viewport_rows(const EditRenderer *r)
{
    float h = (float)r->height - PAD_TOP_PX;
    if (h <= 0.0f || r->line_h <= 0.0f) return 1;
    return (uint32_t)(h / r->line_h) + 1u;
}

static uint8_t cluster_font_slot(const EditRenderer *r, const uint8_t *text,
                                 uint32_t len, uint32_t byte_off)
{
    uint32_t cp = brd_sesc_cp_at(text + byte_off, len - byte_off);
    /* BMP symbols/emoji (2600–27BF: ✅❤⌨…) astral emoji: dedicated slot,
     * BEFORE the 2E80 gate — the gate must not swallow them into the base
     * font: a fallback raised inside a Consolas layout lifts the whole
     * segment's line baseline */
    if ((cp >= 0x1F000u && cp <= 0x1FAFFu)
        || (cp >= 0x2600u && cp <= 0x27BFu))
        return FONT_EMOJI;
    /* VS16 or the enclosing keycap after an ASCII/text base (1️⃣, ©️)
     * makes the cluster emoji-presenting: the emoji font has a color
     * glyph for it. The monochrome path keeps the base font, whose
     * fallback pieces the grid has always used. */
    if (r->color_glyphs) {
        uint32_t next = byte_off
                      + brd_sesc_seq_len(text + byte_off,
                                         len - byte_off);
        if (next < len) {
            uint32_t cp2 = brd_sesc_cp_at(text + next, len - next);
            if (cp2 == 0xFE0Fu || cp2 == 0x20E3u)
                return FONT_EMOJI;
        }
    }
    if (cp >= 0x2E80u && brd_eaw_cells(cp) == 2u)
        return FONT_CJK;
    return FONT_BASE;
}

static uint32_t cmap_index_of_byte(const BrdDeriv *d, uint32_t byte_off)
{
    uint32_t lo = 0, hi = d->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (d->clusters[mid].byte_off <= byte_off) lo = mid + 1;
        else                                      hi = mid;
    }
    return lo == 0 ? 0 : lo - 1;
}

/* ── device resources ──────────────────────────────────────────────── */

static bool create_syntax_palette(BrdRenderTarget *rt, const BrdTheme *theme,
                                   BrdBrush **dst)
{
    for (int i = 0; i < BRD_LEX_SYNTAX_COUNT; i++) {
        dst[i] = NULL;
        if (FAILED(brd_d2d_target_create_brush(rt, rgb(theme->syntax[i]),
                                               &dst[i])))
            return false;
    }
    return true;
}

static void release_syntax_palette(BrdBrush **pal)
{
    for (int i = 0; i < BRD_LEX_SYNTAX_COUNT; i++) {
        brd_d2d_brush_release(pal[i]);
        pal[i] = NULL;
    }
}

static void release_brushes(EditRenderer *r)
{
    release_syntax_palette(r->brush_syntax);
    r->syntax_count = 0;
    brd_d2d_brush_release(r->brush_text);   r->brush_text  = NULL;
    brd_d2d_brush_release(r->brush_bg);    r->brush_bg    = NULL;
    brd_d2d_brush_release(r->brush_caret); r->brush_caret = NULL;
    brd_d2d_brush_release(r->brush_dim);   r->brush_dim   = NULL;
    brd_d2d_brush_release(r->brush_gutter); r->brush_gutter = NULL;
    brd_d2d_brush_release(r->brush_sel);        r->brush_sel        = NULL;
    brd_d2d_brush_release(r->brush_xhair);      r->brush_xhair      = NULL;
    brd_d2d_brush_release(r->brush_caret_blk);  r->brush_caret_blk  = NULL;
    brd_d2d_brush_release(r->brush_bracket);    r->brush_bracket    = NULL;
    brd_d2d_brush_release(r->brush_scan);       r->brush_scan       = NULL;
    brd_d2d_brush_release(r->brush_error);      r->brush_error      = NULL;
    brd_d2d_brush_release(r->brush_error_badge);
    r->brush_error_badge = NULL;
    brd_d2d_brush_release(r->brush_warn);       r->brush_warn       = NULL;
    brd_d2d_brush_release(r->brush_warn_badge);
    r->brush_warn_badge = NULL;
    brd_d2d_brush_release(r->brush_find);            r->brush_find            = NULL;
    brd_d2d_brush_release(r->brush_find_current);    r->brush_find_current    = NULL;
    brd_d2d_brush_release(r->brush_find_edge);       r->brush_find_edge       = NULL;
    brd_d2d_brush_release(r->brush_find_other_edge); r->brush_find_other_edge = NULL;
}

static void release_device_resources(EditRenderer *r)
{
    release_brushes(r);
    brd_d2d_target_release(r->rt);
    r->rt = NULL;
}

static bool create_standard_brushes(EditRenderer *r)
{
    const BrdTheme *t = &r->theme;
    bool ok =
        SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->text),
                                              &r->brush_text))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->bg),
                                                 &r->brush_bg))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->caret),
                                                 &r->brush_caret))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->dim),
                                                 &r->brush_dim))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->gutter),
                                                 &r->brush_gutter))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->sel),
                                                 &r->brush_sel))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->xhair),
                                                 &r->brush_xhair))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->caret_block),
                                                 &r->brush_caret_blk))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->bracket),
                                                 &r->brush_bracket))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->scan_progress),
                                                 &r->brush_scan))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->error),
                                                 &r->brush_error))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt,
                                                 error_badge_color(t->error),
                                                 &r->brush_error_badge))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->warn),
                                                 &r->brush_warn))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt,
                                                 warn_badge_color(t->warn),
                                                 &r->brush_warn_badge))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->find),
                                                 &r->brush_find))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->find_current),
                                                 &r->brush_find_current))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt, rgb(t->find_edge),
                                                 &r->brush_find_edge))
        && SUCCEEDED(brd_d2d_target_create_brush(r->rt,
                                                 rgb(t->find_other_edge),
                                                 &r->brush_find_other_edge))
        && create_syntax_palette(r->rt, t, r->brush_syntax);
    if (ok)
        r->syntax_count = (uint8_t)BRD_LEX_SYNTAX_COUNT;
    else
        win_log(WIN_LOG_ERROR, "device resources: brush creation failed");
    return ok;
}

static void pick_font_families(EditRenderer *r);
static void rebuild_fonts(EditRenderer *r);

static bool create_device_resources(EditRenderer *r)
{
    RECT rc;
    GetClientRect(r->hwnd, &rc);
    HRESULT hr = brd_d2d_create_target(
        r->d2d, r->dw, r->hwnd, (UINT32)rc.right, (UINT32)rc.bottom, r->rp,
        &r->rt);
    if (FAILED(hr)) return false;
    UINT32 tw = 0, th = 0;
    brd_d2d_target_size(r->rt, &tw, &th);
    if (tw && th) {
        r->width = tw;
        r->height = th;
    }
    bool color = brd_d2d_target_color(r->rt) != 0;
    win_log(WIN_LOG_INFO, "render: target=%s", color ? "d3d" : "d2d");
    if (r->fmt[FONT_BASE] && color != r->color_glyphs) {
        /* a recreated target may lose the color interfaces: swap the
         * emoji font slot order and rebuild the layouts accordingly */
        r->color_glyphs = color;
        pick_font_families(r);
        rebuild_fonts(r);
    } else {
        r->color_glyphs = color;
    }
    if (!create_standard_brushes(r)) {
        release_device_resources(r);
        return false;
    }
    return true;
}

/* Colors live in brushes only; the row cache holds style indices, so a
 * theme change rebuilds brushes and leaves the cache intact. */
static void d2d_set_theme(EditRenderer *r, const BrdTheme *theme)
{
    if (!r || !theme) return;
    r->theme = *theme;
    if (!r->rt) return;
    release_brushes(r);
    if (!create_standard_brushes(r)) {
        win_log(WIN_LOG_ERROR, "theme: brush creation failed");
        release_device_resources(r);
    }
}

static const WCHAR *const *font_candidates(const EditRenderer *r, int slot)
{
    if (slot == FONT_CJK) return k_cjk_fonts;
    if (slot == FONT_SYMBOL) return k_symbol_fonts;
    if (slot == FONT_EMOJI)
        return r->color_glyphs ? k_emoji_color_fonts : k_emoji_plain_fonts;
    return k_base_fonts;
}

static void pick_font_families(EditRenderer *r)
{
    for (int i = 0; i < FONT_COUNT; i++) {
        const WCHAR *const *cand = font_candidates(r, i);
        UINT32 n = 0;
        while (cand[n] != NULL) n++;
        int pick = brd_dw_pick_font_family(r->dw, cand, n);
        const WCHAR *name = pick >= 0 ? cand[pick] : cand[0];
        wcsncpy(r->font_families[i], name, 63);
        r->font_families[i][63] = 0;
        win_log(WIN_LOG_INFO, "font slot %d: '%ls'%s", i,
                r->font_families[i], pick < 0 ? " (not found, default)" : "");
    }
}

static void rebuild_fonts(EditRenderer *r)
{
    LARGE_INTEGER ptc;
    QueryPerformanceCounter(&ptc);

    /* build the new set first: a failed creation must not leave NULL
     * formats behind (measure_* dereferences them) and the old set stays
     * usable until the swap */
    BrdTextFormat *nfmt[FONT_COUNT] = { NULL };
    bool ok = true;
    for (int i = 0; i < FONT_COUNT; i++) {
        if (FAILED(brd_dw_create_text_format(r->dw, r->font_families[i],
                                             r->font_px, &nfmt[i]))
            || !nfmt[i]) {
            win_log(WIN_LOG_ERROR, "font format failed: '%ls'",
                    r->font_families[i]);
            ok = false;
            break;
        }
    }
    if (!ok) {
        for (int i = 0; i < FONT_COUNT; i++)
            if (nfmt[i]) brd_dw_text_format_release(nfmt[i]);
        win_log(WIN_LOG_ERROR, "rebuild fonts: keeping the previous set");
        return;
    }

    cache_clear(r);
    for (int i = 0; i < FONT_COUNT; i++) {
        brd_dw_text_format_release(r->fmt[i]);
        r->fmt[i] = nfmt[i];
    }
    for (int i = 0; i < FONT_COUNT; i++) {
        float asc = 0.0f;
        brd_dw_measure_ascent(r->dw, r->fmt[i], &asc);
        if (asc > 0.0f) r->font_ascent[i] = asc;
    }
    float cw = 0.0f, lh = 0.0f, asc = 0.0f;
    brd_dw_measure_cell(r->dw, r->fmt[FONT_BASE], &cw, &lh, &asc);
    if (cw > 0.0f && lh > 0.0f) {
        r->cell_w = cw;
        r->line_h = lh;
        r->ascent = asc;
    } else {
        win_log(WIN_LOG_ERROR, "font metrics unavailable, keeping the old ones");
    }
    win_log(WIN_LOG_INFO, "ascent: %.2f / %.2f / %.2f / %.2f",
            r->font_ascent[0], r->font_ascent[1], r->font_ascent[2],
            r->font_ascent[3]);
    if (win_log_prof())
        win_log(WIN_LOG_INFO, "prof: rebuild fonts %.1f ms",
                win_log_prof_ms(ptc));
    r->font_version++;
    cache_reserve(r, viewport_rows(r) * 2 + 8);
}

/* prof (BRED4_PROFILE): per-frame row-rebuild accumulators, reset by paint */
static uint32_t prof_rows_built;
static double   prof_rows_ms;

static void row_cache_release_layouts(RowCache *c)
{
    for (uint32_t i = 0; i < c->seg_count; i++) {
        if (c->segs[i].layout) {
            brd_dw_text_layout_release(c->segs[i].layout);
            c->segs[i].layout = NULL;
        }
    }
    c->seg_count = 0;
}

static void row_cache_release_buffers(RowCache *c)
{
    row_cache_release_layouts(c);
    free(c->spans);     c->spans = NULL;     c->span_count = c->span_cap = 0;
    free(c->slice_cl);  c->slice_cl = NULL;  c->cl_count = c->cl_cap = 0;
    free(c->u16);       c->u16 = NULL;       c->u16_len = c->u16_cap = 0;
    free(c->segs);      c->segs = NULL;      c->seg_count = c->seg_cap = 0;
    c->used = false;
    c->tomb = false;
}

/* ── row-cache table: open addressing + intrusive LRU ──────────────── */
/*
 * Entries are identified by a full key (doc_id, row, window, versions),
 * so visual rows of one wrapped line and different slices of the same
 * row no longer collide. Capacity follows the viewport; the table never
 * shrinks. Memory is plain heap, not flo_pool: a cache refusal must not
 * be fatal, and the pool's relocatable blocks would require handles.
 */

static uint32_t row_key_hash(const RowKey *k)
{
    uint32_t h = 2166136261u;
#define MIX32(v) do { h ^= (uint32_t)(v); h *= 16777619u; } while (0)
    MIX32(k->doc_id);
    MIX32((uint32_t)k->row);
    MIX32((uint32_t)k->slice_first);
    MIX32(k->span_cells);
    MIX32(k->margin);
    MIX32(k->invis ? 1u : 0u);
    MIX32(k->font_version);
    MIX32(k->lex_id);
    MIX32(k->span_gen);
    MIX32(k->tab_size);
#undef MIX32
    return h;
}

static bool row_key_eq(const RowCache *c, const RowKey *k)
{
    return c->doc_id      == k->doc_id
        && c->row          == k->row
        && c->slice_first  == k->slice_first
        && c->span_cells   == k->span_cells
        && c->margin       == k->margin
        && c->invis        == k->invis
        && c->font_version == k->font_version
        && c->lex_id       == k->lex_id
        && c->span_gen     == k->span_gen
        && c->tab_size     == k->tab_size;
}

static void row_key_of(const RowCache *c, RowKey *k)
{
    k->doc_id      = c->doc_id;
    k->row         = c->row;
    k->slice_first = c->slice_first;
    k->span_cells  = c->span_cells;
    k->margin      = c->margin;
    k->invis       = c->invis;
    k->font_version = c->font_version;
    k->lex_id      = c->lex_id;
    k->span_gen    = c->span_gen;
    k->tab_size    = c->tab_size;
}

static void lru_unlink(EditRenderer *r, uint32_t i)
{
    RowCache *c = &r->cache[i];
    if (c->lru_prev != CACHE_NONE)
        r->cache[c->lru_prev].lru_next = c->lru_next;
    else
        r->lru_head = c->lru_next;
    if (c->lru_next != CACHE_NONE)
        r->cache[c->lru_next].lru_prev = c->lru_prev;
    else
        r->lru_tail = c->lru_prev;
    c->lru_prev = c->lru_next = CACHE_NONE;
}

static void lru_push_front(EditRenderer *r, uint32_t i)
{
    RowCache *c = &r->cache[i];
    c->lru_prev = CACHE_NONE;
    c->lru_next = r->lru_head;
    if (r->lru_head != CACHE_NONE)
        r->cache[r->lru_head].lru_prev = i;
    r->lru_head = i;
    if (r->lru_tail == CACHE_NONE)
        r->lru_tail = i;
}

static void lru_touch(EditRenderer *r, uint32_t i)
{
    if (r->lru_head == i) return;
    lru_unlink(r, i);
    lru_push_front(r, i);
}

/* Grow the table when the viewport needs more slots. A failed growth
 * keeps the old table: the cache degrades, drawing does not fail. */
static bool cache_reserve(EditRenderer *r, uint32_t need)
{
    if (need < CACHE_MIN_SLOTS) need = CACHE_MIN_SLOTS;
    if (need > CACHE_MAX_SLOTS) need = CACHE_MAX_SLOTS;
    uint32_t cap = CACHE_MIN_SLOTS;
    while (cap < need) cap <<= 1;
    if (cap <= r->row_cap) return true;

    RowCache *nt = (RowCache *)calloc(cap, sizeof(*nt));
    if (!nt) {
        win_log(WIN_LOG_WARN, "row cache: table grow to %u failed", cap);
        return false;
    }

    uint32_t head = CACHE_NONE, tail = CACHE_NONE;
    if (r->cache) {
        uint32_t mask = cap - 1;
        for (uint32_t i = r->lru_head; i != CACHE_NONE;
             i = r->cache[i].lru_next) {
            RowKey k;
            row_key_of(&r->cache[i], &k);
            uint32_t slot = row_key_hash(&k) & mask;
            while (nt[slot].used) slot = (slot + 1) & mask;
            nt[slot] = r->cache[i];
            nt[slot].tomb = false;
            nt[slot].lru_prev = tail;
            nt[slot].lru_next = CACHE_NONE;
            if (tail != CACHE_NONE) nt[tail].lru_next = slot;
            else                    head = slot;
            tail = slot;
        }
        /* Slots outside the LRU list (cleared or tombstones) still own
         * heap buffers; the old table is about to be freed. */
        for (uint32_t i = 0; i < r->row_cap; i++)
            if (!r->cache[i].used) row_cache_release_buffers(&r->cache[i]);
    }
    free(r->cache);
    r->cache    = nt;
    r->row_cap  = cap;
    r->lru_head = head;
    r->lru_tail = tail;
    return true;
}

/* Drop every keyed entry but keep its heap buffers for reuse. */
static void cache_clear(EditRenderer *r)
{
    for (uint32_t i = 0; i < r->row_cap; i++) {
        RowCache *c = &r->cache[i];
        row_cache_release_layouts(c);
        c->used = false;
        c->tomb = false;
        c->lru_prev = c->lru_next = CACHE_NONE;
    }
    r->row_used = 0;
    r->lru_head = r->lru_tail = CACHE_NONE;
}

static RowCache *cache_lookup(EditRenderer *r, const RowKey *k,
                              uint32_t *out_index)
{
    if (r->row_cap == 0) return NULL;
    uint32_t mask = r->row_cap - 1;
    uint32_t i = row_key_hash(k) & mask;
    for (uint32_t n = 0; n < r->row_cap; n++, i = (i + 1) & mask) {
        RowCache *c = &r->cache[i];
        if (!c->used) {
            if (c->tomb) continue;
            return NULL;
        }
        if (row_key_eq(c, k)) {
            *out_index = i;
            return c;
        }
    }
    return NULL;
}

/* A slot the caller may build into. Evicts the LRU tail only when the
 * table is full; the single freed slot is then reachable by re-probing
 * from the new key's home position. */
static RowCache *cache_take_slot(EditRenderer *r, const RowKey *k,
                                 uint32_t *out_index)
{
    if (r->row_cap == 0 && !cache_reserve(r, CACHE_MIN_SLOTS)) return NULL;
    uint32_t mask = r->row_cap - 1;
    uint32_t i = row_key_hash(k) & mask;
    for (uint32_t n = 0; n < r->row_cap; n++, i = (i + 1) & mask) {
        if (!r->cache[i].used) {
            *out_index = i;
            return &r->cache[i];
        }
    }

    uint32_t v = r->lru_tail;
    if (v == CACHE_NONE) return NULL;   /* full => every entry is linked */
    row_cache_release_layouts(&r->cache[v]);
    r->cache[v].used = false;
    r->cache[v].tomb = true;
    lru_unlink(r, v);
    r->row_used--;
#ifdef BRED4_RENDER_DIAGNOSTICS
    r->cache_evictions++;
#endif

    i = row_key_hash(k) & mask;
    while (r->cache[i].used) i = (i + 1) & mask;
    *out_index = i;
    return &r->cache[i];
}

/* A content edit drops its row range; the next paint rebuilds exactly those
 * rows and keeps every unaffected cached layout. A line-count change passes
 * last = INT_MAX because the rows below shift under their old keys. */
static void d2d_invalidate_rows(EditRenderer *r, int first, int last)
{
    if (!r || !r->cache || first > last) return;
    if (first < 0) first = 0;
    for (uint32_t i = 0; i < r->row_cap; i++) {
        RowCache *c = &r->cache[i];
        if (!c->used) continue;
        if ((int)c->row < first || (int)c->row > last) continue;
        row_cache_release_layouts(c);
        c->used = false;
        c->tomb = true;
        lru_unlink(r, i);
        r->row_used--;
    }
}

/* Absolute lex spans onto slice clusters. Spans arrive in emission order:
 * the outer span first and capture sub-spans after it, so the later one is
 * the innermost and wins per byte (the same rule as brd_lex_vm.h and the
 * golden fixtures); gaps between spans stay plain. Offsets come from
 * c->spans: they are line-absolute, unlike slice_cl[].byte_off which is
 * relative to the slice. */
static void apply_lex_styles(RowCache *c, const BrdLexSpan *spans, int count)
{
    for (uint32_t i = 0; i < c->cl_count; i++)
        c->slice_cl[i].style = 0;
    for (int s = 0; s < count; s++) {
        uint32_t lo = 0, hi = c->cl_count;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            if (c->spans[mid].byte_off < spans[s].start) lo = mid + 1;
            else hi = mid;
        }
        uint8_t style = (uint8_t)(spans[s].kind + 1u);
        for (uint32_t i = lo;
             i < c->cl_count && c->spans[i].byte_off < spans[s].end; i++)
            c->slice_cl[i].style = style;
    }
}

static RowCache *ensure_row_cache_at(EditRenderer *r, const BrdView *view,
                                     int row, uint32_t first, uint32_t span,
                                     uint32_t margin, bool have_seed,
                                     uint32_t seed_cell, uint32_t seed_byte)
{
    if (row < 0 || row >= view->doc->line_count) return NULL;

    RowKey key = {
        .doc_id       = view->doc->doc_id,
        .row          = row,
        .slice_first  = (int32_t)first,
        .span_cells   = span,
        .margin       = margin,
        .invis        = view->show_invisibles,
        .font_version = r->font_version,
        .lex_id       = brd_lex_state_id(view->doc),
        .span_gen     = brd_lex_row_span_gen(view->doc, row),
        .tab_size     = (uint32_t)view->doc->tab_size,
    };

    uint32_t idx = 0;
    RowCache *c = cache_lookup(r, &key, &idx);
    if (c) {
#ifdef BRED4_RENDER_DIAGNOSTICS
        r->cache_hits++;
#endif
        lru_touch(r, idx);
        return c;
    }
#ifdef BRED4_RENDER_DIAGNOSTICS
    r->cache_misses++;
#endif

    c = cache_take_slot(r, &key, &idx);
    if (!c) return NULL;

    /* An evicted or cleared slot may still own text layouts. */
    row_cache_release_layouts(c);
    c->used = false;

    LARGE_INTEGER ptc = { 0 };
    bool prof = win_log_prof() != 0;
    if (prof) QueryPerformanceCounter(&ptc);

    /* A wrapped row's start is a known cluster boundary: seed the window
     * build there instead of scanning the line prefix (every visible row
     * of one long line would otherwise rebuild the same map). */
    BrdDeriv *d = have_seed
        ? brd_grid_ensure_map_seeded(view->doc, row, first, span,
                                     seed_cell, seed_byte)
        : brd_grid_ensure_map(view->doc, row, first, span);
    if (!d) return NULL;

    uint32_t off = 0, len = 0;
    brd_grid_slice(d, first, span, margin, &off, &len);

    /* Lex before borrowing the line bytes. Painting uses the view API: it
     * never fills the cross-line state synchronously (rows past the
     * watermark stay approximate until the scheduler catches up). */
    const BrdLexSpan *lex_spans = NULL;
    uint32_t line_len = brd_doc_line_len(view->doc, row);
    int lex_n = line_len <= BRD_LEX_LINE_MAX
        ? brd_lex_line_view(view->doc, row, 0, line_len, &lex_spans, NULL)
        : brd_lex_line_view(view->doc, row, off, off + len, &lex_spans, NULL);

    BrdLineBytes lb = brd_doc_line_bytes(view->doc, row);

    c->doc_id       = key.doc_id;
    c->row          = row;
    c->invis        = key.invis;
    c->slice_first  = key.slice_first;
    c->span_cells   = span;
    c->margin       = margin;
    c->font_version = key.font_version;
    c->lex_id       = key.lex_id;
    c->span_gen     = key.span_gen;
    c->tab_size     = key.tab_size;
    c->line_len     = lb.len;
    c->line_cells   = brd_grid_line_cells(view->doc, row);
    c->covers_end   = off + len == lb.len;
    c->all_simple   = d->all_simple;
    c->far_col      = UINT32_MAX;

    if (len == 0 || d->count == 0) {
        c->span_count = 0;
        c->cl_count   = 0;
        c->seg_count  = 0;
        c->u16_len    = 0;
    } else {
        uint32_t lo = cmap_index_of_byte(d, off);
        uint32_t hi = lo;
        while (hi + 1 < d->count && d->clusters[hi + 1].byte_off < off + len)
            hi++;
        uint32_t n_cl = hi - lo + 1;

        if (!grow((void **)&c->spans, &c->span_cap, n_cl, sizeof(BrdSpan))
            || !grow((void **)&c->slice_cl, &c->cl_cap, n_cl,
                     sizeof(BrdDisplayCluster))
            || !grow((void **)&c->u16, &c->u16_cap, len + 2u, sizeof(uint16_t))
            || !grow((void **)&c->segs, &c->seg_cap, n_cl, sizeof(RowSegment)))
            return NULL;

        uint32_t n = brd_glyphs_build(
            lb.ptr + off, len, view->doc->tab_size,
            d->clusters[lo].first_cell, c->invis,
            c->u16, c->u16_cap, c->slice_cl, n_cl);
        if (n != n_cl) {
            if (!r->warned_glyph_mismatch) {
                r->warned_glyph_mismatch = true;
                win_log(WIN_LOG_WARN,
                        "row %d: utf16 clusters %u != map %u (off %u len %u);"
                        " row blanked", row, n, n_cl, off, len);
            }
            return NULL;
        }
        c->cl_count   = n;
        c->span_count = n;
        c->u16_len    = c->slice_cl[n - 1].u16_off + c->slice_cl[n - 1].u16_len;

        const BrdCmapEntry *ents = d->clusters + lo;

        for (uint32_t i = 0; i < n; i++) {
            c->spans[i].byte_off = ents[i].byte_off;
            c->spans[i].byte_len = ents[i].byte_len;
            /* window-relative, in double: the absolute cell of a row deep
             * in a mega line is millions of px, where a float step is a
             * pixel — glyphs of one row would land on different sub-pixels */
            c->spans[i].left     = (float)(((double)ents[i].first_cell
                                            - (double)first) * (double)r->cell_w);
            c->spans[i].width    = (float)ents[i].cells * r->cell_w;
            c->spans[i].cells    = ents[i].cells;
            c->spans[i].pad      = 0;
        }

        apply_lex_styles(c, lex_spans, lex_n);

        if (d->all_simple) {
            c->seg_count = 1;
            c->segs[0].u16_off  = 0;
            c->segs[0].u16_len  = c->u16_len;
            c->segs[0].first_cl = 0;
            c->segs[0].cl_count = n;
            c->segs[0].slot     = FONT_BASE;
            c->segs[0].layout   = NULL;
        } else {
            /* segments: contiguous runs of clusters in the same font */
            c->seg_count = 0;
            for (uint32_t i = 0; i < n; ) {
                uint8_t font_slot = cluster_font_slot(r, lb.ptr + off, len,
                                                      c->slice_cl[i].byte_off);
                uint32_t j = i;
                while (j + 1 < n
                       && cluster_font_slot(r, lb.ptr + off, len,
                                            c->slice_cl[j + 1].byte_off)
                          == font_slot)
                    j++;

                RowSegment *seg = &c->segs[c->seg_count++];
                seg->u16_off  = c->slice_cl[i].u16_off;
                seg->u16_len  = c->slice_cl[j].u16_off
                              + c->slice_cl[j].u16_len - seg->u16_off;
                seg->first_cl = i;
                seg->cl_count = j - i + 1;
                seg->slot     = font_slot;
                seg->layout   = NULL;

                i = j + 1;
            }
        }

        /* acceptance counter: a layout must never exceed the slice    */
        uint32_t slice_cells = (ents[n_cl - 1].first_cell
                                + ents[n_cl - 1].cells)
                             - ents[0].first_cell;
        if (slice_cells > span + 2u * SLICE_MARGIN_CELLS + 8u) {
            r->slice_overflows++;
            win_log(WIN_LOG_DEBUG,
                    "row %d: layout %u cells exceeds slice (span %u)",
                    row, slice_cells, span);
        }

        win_log(WIN_LOG_TRACE,
                "row %d built: spans %u clusters %u segs %u len %u first_left %.1f last_right %.1f",
                row, c->span_count, c->cl_count, c->seg_count, c->line_len,
                c->spans[0].left,
                c->spans[c->span_count - 1].left
                    + c->spans[c->span_count - 1].width);

        if (win_log_get_level() >= WIN_LOG_TRACE) {
            for (uint32_t i = 0; i < c->span_count; i++)
                win_log(WIN_LOG_TRACE,
                        "row %d span[%u]: off=%u cells=%u left=%.1f w=%.1f",
                        row, i, c->spans[i].byte_off, c->spans[i].cells,
                        c->spans[i].left, c->spans[i].width);
        }
    }

    c->tomb = false;
    c->used = true;
    lru_push_front(r, idx);
    r->row_used++;
    if (prof) {
        prof_rows_ms += win_log_prof_ms(ptc);
        prof_rows_built++;
    }
    return c;
}

/* Plain (non-wrap) row window: the horizontal scroll position. */
static RowCache *ensure_row_cache(EditRenderer *r, const BrdView *view, int row)
{
    uint32_t first = view->h_scroll > 0 ? (uint32_t)view->h_scroll : 0;
    return ensure_row_cache_at(r, view, row, first,
                               viewport_cells(r, view->doc),
                               SLICE_MARGIN_CELLS, false, 0, 0);
}

/* ── frame ─────────────────────────────────────────────────────────── */

static bool fill_draw_cl(EditRenderer *r, RowCache *c, RowSegment *s)
{
#ifdef BRED4_RENDER_DIAGNOSTICS
    const int32_t call = r->fill_calls++;
    if (r->fill_fail_from >= 0 && call >= r->fill_fail_from)
        return false;
#endif
    if (!grow((void **)&r->draw_cl, &r->draw_cl_cap, s->cl_count,
              sizeof(BrdGlyphCluster)))
        return false;
    for (uint32_t k = 0; k < s->cl_count; k++) {
        uint32_t i = s->first_cl + k;
        r->draw_cl[k].text_pos = c->slice_cl[i].u16_off - s->u16_off;
        r->draw_cl[k].left     = c->spans[i].left;
        r->draw_cl[k].cols     = c->spans[i].cells;
        r->draw_cl[k].dim      = c->slice_cl[i].dim != 0;
        r->draw_cl[k].style    = c->slice_cl[i].style;
        r->draw_cl[k].color    = (s->slot == FONT_EMOJI);
        r->draw_cl[k].comp_cells = c->slice_cl[i].comp_count
                               ? c->slice_cl[i].comp_cells : NULL;
        r->draw_cl[k].comp_u16   = c->slice_cl[i].comp_count
                               ? c->slice_cl[i].comp_u16 : NULL;
        r->draw_cl[k].comp_count = c->slice_cl[i].comp_count;
    }
    return true;
}

/* Shaped layout of one segment, built once per row-cache lifetime: the
 * layout is device-independent, and recreating it on every frame made a
 * wrapped viewport of a long line pay the full shaping cost per repaint
 * (a caret move repaints the whole client area). */
static BrdTextLayout *seg_layout(EditRenderer *r, RowCache *c,
                                 RowSegment *seg)
{
    if (seg->layout) return seg->layout;
    BrdTextLayout *layout = NULL;
    if (FAILED(brd_dw_create_text_layout(
            r->dw, c->u16 + seg->u16_off, seg->u16_len,
            r->fmt[seg->slot], (float)r->width, r->line_h, &layout)))
        return NULL;
    seg->layout = layout;
    return layout;
}

static void draw_diag_underlines(EditRenderer *r, const BrdView *view,
                                 RowCache *c, float top_y);

static void draw_row(EditRenderer *r, const BrdView *view, RowCache *c,
                     float top_y)
{
    float x0 = origin_x(r, view);
    /* the paint anchor is the row's base-font baseline; per-run, not
     * per-segment: DWrite fallback fonts inflating a segment layout's
     * line ascent must not shift that segment down */
    float row_baseline = top_y + r->font_ascent[FONT_BASE];

    for (uint32_t s = 0; s < c->seg_count; s++) {
        RowSegment *seg = &c->segs[s];
        if (seg->cl_count == 0) continue;
        if (!fill_draw_cl(r, c, seg))
            continue;   /* grow failed: drawing with a short buffer would read past it */
        BrdTextLayout *layout = seg_layout(r, c, seg);
        if (!layout) continue;
        brd_dw_draw_grid_text(r->rt, layout, x0, row_baseline,
                              r->brush_text, r->brush_dim,
                              r->brush_syntax, r->syntax_count,
                              r->draw_cl, seg->cl_count, r->cell_w,
                              c->all_simple, top_y, r->line_h);
    }
    draw_diag_underlines(r, view, c, top_y);
}

/* Window-relative px of the line end. In-span columns resolve from the
 * map spans; beyond the line end, the last map span wins when the slice
 * reaches the line's last cluster, else the whole-line cell count stands
 * in (the map only covers a viewport window there). */
static float line_end_x(const EditRenderer *r, const RowCache *c)
{
    if (c->covers_end && c->span_count > 0)
        return c->spans[c->span_count - 1].left
             + c->spans[c->span_count - 1].width;
    return (float)(((double)c->line_cells - (double)c->slice_first)
                   * (double)r->cell_w);
}

/* Byte column -> cell coordinate with wrap row resolution when the view
 * wraps: the target visual row is found by binary search, the rest is a
 * walk inside that row. The grid landmark path stays for no-wrap and for
 * lines whose layout is not exact (or single-row). */
static uint32_t view_cell_of_col(const BrdView *view, int row, uint32_t col)
{
    uint32_t cell = 0;
    if (view_wrap(view)
        && brd_wrap_byte_cell(view->wrap_state, view->doc, row, col, &cell))
        return cell;
    return brd_grid_cell_of_col(view->doc, row, col);
}

static float row_col_x(EditRenderer *r, const BrdView *view, int row,
                       RowCache *c, uint32_t col)
{
    if (col == 0) return 0.0f;
    if (col >= c->line_len)
        return line_end_x(r, c);
    if (c->span_count == 0)
        return line_end_x(r, c);

    uint32_t last     = c->span_count - 1;
    uint32_t slice_hi = c->spans[last].byte_off + c->spans[last].byte_len;
    if (col >= c->spans[0].byte_off && col < slice_hi)
        return brd_grid_col_to_x(c->spans, c->span_count, col, c->line_len);

    /* column outside the slice: exact cell via the line's landmarks so
     * caret/selection geometry holds before the scroll catches up */
    if (c->far_col == col) return c->far_x;
    uint32_t cell = view_cell_of_col(view, row, col);
    c->far_col = col;
    c->far_x   = (float)(((double)cell - (double)c->slice_first)
                         * (double)r->cell_w);
    return c->far_x;
}

static bool diag_bytes_x(EditRenderer *r, const BrdView *view, RowCache *c,
                         uint32_t row, uint32_t a, uint32_t b, float *x0,
                         float *x1)
{
    uint32_t lo = 0, hi = c->line_len;
    if (c->span_count) {
        const BrdSpan *last = &c->spans[c->span_count - 1];
        lo = c->spans[0].byte_off;
        hi = last->byte_off + last->byte_len;
    }
    if (b <= a) b = a + 1;
    if (b <= lo || a >= hi) return false;
    if (a < lo) a = lo;
    if (b > hi) b = hi;
    if (b <= a) {
        if (a >= hi) return false;
        b = a + 1;
    }
    float p0 = row_col_x(r, view, (int)row, c, a);
    float p1 = row_col_x(r, view, (int)row, c, b);
    if (p1 <= p0) p1 = p0 + (r->cell_w > 2.0f ? r->cell_w : 2.0f);
    *x0 = p0;
    *x1 = p1;
    return true;
}

static void diag_span_bounds(const BrdDiagSpan *s, uint32_t *a, uint32_t *b)
{
    *a = s->start;
    *b = s->end;
    if (*b <= *a) *b = *a + 1;
}

typedef void (*DiagSegFn)(void *ctx, uint32_t row, uint32_t a, uint32_t b,
                          uint8_t severity);

static void diag_enumerate_segments(const BrdDiagSpan *spans, uint32_t n,
                                    uint32_t row, DiagSegFn fn, void *ctx)
{
    for (uint32_t i = 0; i < n; i++) {
        if (spans[i].severity != BRD_DIAG_SEV_WARN) continue;
        uint32_t a, b;
        diag_span_bounds(&spans[i], &a, &b);
        uint32_t cur = a;
        for (uint32_t j = 0; j < n && cur < b; j++) {
            if (spans[j].severity == BRD_DIAG_SEV_WARN) continue;
            uint32_t ea, eb;
            diag_span_bounds(&spans[j], &ea, &eb);
            if (eb <= cur || ea >= b) continue;
            if (ea > cur) {
                uint32_t seg_end = ea < b ? ea : b;
                fn(ctx, row, cur, seg_end, BRD_DIAG_SEV_WARN);
                cur = seg_end;
            }
            if (eb > cur) cur = eb;
        }
        if (cur < b) fn(ctx, row, cur, b, BRD_DIAG_SEV_WARN);
    }
    for (uint32_t i = 0; i < n; i++) {
        if (spans[i].severity == BRD_DIAG_SEV_WARN) continue;
        uint32_t a, b;
        diag_span_bounds(&spans[i], &a, &b);
        fn(ctx, row, a, b, BRD_DIAG_SEV_ERROR);
    }
}

static int diag_row_severity(const BrdDoc *doc, int row)
{
    const BrdDiagSpan *spans = NULL;
    uint32_t n = 0;
    if (!doc || brd_diag_line_view(doc, row, &spans, &n) <= 0) return -1;
    for (uint32_t i = 0; i < n; i++)
        if (spans[i].severity != BRD_DIAG_SEV_WARN) return BRD_DIAG_SEV_ERROR;
    return BRD_DIAG_SEV_WARN;
}

typedef struct {
    EditRenderer *r;
    const BrdView *view;
    RowCache *c;
    float ox, u, top_y;
    BrdDiagRun *out;
    uint32_t max, got;
} DiagRunCtx;

static void diag_run_emit(void *vctx, uint32_t row, uint32_t a, uint32_t b,
                          uint8_t severity)
{
    DiagRunCtx *ctx = (DiagRunCtx *)vctx;
    if (ctx->got >= ctx->max) return;
    float x0, x1;
    if (!diag_bytes_x(ctx->r, ctx->view, ctx->c, row, a, b, &x0, &x1))
        return;
    BrdDiagRun *out = &ctx->out[ctx->got++];
    out->x0 = x0 + ctx->ox;
    out->x1 = x1 + ctx->ox;
    out->y = ctx->top_y + ctx->r->line_h - ctx->u;
    out->amp = 1.5f * ctx->u;
    out->step = 3.0f * ctx->u;
    out->width = 1.5f * ctx->u;
    out->row = row;
    out->severity = severity;
    out->pad[0] = out->pad[1] = out->pad[2] = 0;
}

static uint32_t diag_runs_for_row(EditRenderer *r, const BrdView *view,
                                  RowCache *c, int row, float top_y,
                                  BrdDiagRun *out, uint32_t max)
{
    if (!view->doc || !out || max == 0) return 0;
    const BrdDiagSpan *spans = NULL;
    uint32_t n = 0;
    if (brd_diag_line_view(view->doc, row, &spans, &n) <= 0) return 0;
    DiagRunCtx ctx = {
        .r = r, .view = view, .c = c,
        .ox = origin_x(r, view), .u = diag_unit(r), .top_y = top_y,
        .out = out, .max = max, .got = 0,
    };
    diag_enumerate_segments(spans, n, (uint32_t)row, diag_run_emit, &ctx);
    return ctx.got;
}

static void diag_round_line(EditRenderer *r, BrdBrush *brush, float x0,
                            float y0, float x1, float y1, float width)
{
    brd_d2d_target_draw_line(r->rt, x0, y0, x1, y1, brush, width);
    float rad = width * 0.5f;
    brd_d2d_target_fill_ellipse(r->rt, x0, y0, rad, rad, brush);
    brd_d2d_target_fill_ellipse(r->rt, x1, y1, rad, rad, brush);
}

typedef struct {
    EditRenderer *r;
    const BrdView *view;
    RowCache *c;
    float ox, y, amp, step, width;
    uint32_t drawn;
} DiagDrawCtx;

static void diag_draw_emit(void *vctx, uint32_t row, uint32_t a, uint32_t b,
                           uint8_t severity)
{
    DiagDrawCtx *ctx = (DiagDrawCtx *)vctx;
    EditRenderer *r = ctx->r;
    BrdBrush *brush = severity == BRD_DIAG_SEV_WARN ? r->brush_warn
                                                   : r->brush_error;
    if (!brush) return;
    float x0, x1;
    if (!diag_bytes_x(r, ctx->view, ctx->c, row, a, b, &x0, &x1)) return;
    x0 += ctx->ox;
    x1 += ctx->ox;
    for (float x = x0; x < x1; x += 2.0f * ctx->step) {
        if (ctx->drawn >= 4096) return;
        float mid = x + ctx->step < x1 ? x + ctx->step : x1;
        float end = x + 2.0f * ctx->step < x1
                  ? x + 2.0f * ctx->step : x1;
        diag_round_line(r, brush, x, ctx->y, mid, ctx->y - ctx->amp,
                        ctx->width);
        if (end > mid)
            diag_round_line(r, brush, mid, ctx->y - ctx->amp, end, ctx->y,
                            ctx->width);
        ctx->drawn++;
    }
}

static void draw_diag_underlines(EditRenderer *r, const BrdView *view,
                                 RowCache *c, float top_y)
{
    if (!view->doc || (!r->brush_error && !r->brush_warn)) return;
    const BrdDiagSpan *spans = NULL;
    uint32_t n = 0;
    if (brd_diag_line_view(view->doc, c->row, &spans, &n) <= 0) return;
    float u = diag_unit(r);
    DiagDrawCtx ctx = {
        .r = r, .view = view, .c = c,
        .ox = origin_x(r, view),
        .y = top_y + r->line_h - u,
        .amp = 1.5f * u, .step = 3.0f * u, .width = 1.5f * u,
        .drawn = 0,
    };
    diag_enumerate_segments(spans, n, (uint32_t)c->row, diag_draw_emit, &ctx);
}

static void draw_eol_markers(EditRenderer *r, const BrdView *view,
                             RowCache *c, int row, float top_y)
{
    BrdLine *line = brd_doc_line(view->doc, row);
    uint16_t marks[2];
    uint32_t n = 0;
    if (line->eol == BRD_EOL_LF || line->eol == BRD_EOL_CRLF)
        marks[n++] = 0x2193;                       /* downwards arrow  */
    if (line->eol == BRD_EOL_CR || line->eol == BRD_EOL_CRLF)
        marks[n++] = 0x2190;                       /* leftwards arrow   */
    if (n == 0) return;

    float line_end = row_col_x(r, view, row, c, c->line_len);
    float x = origin_x(r, view) + line_end;
    if (x > (float)r->width) return;

    BrdTextLayout *layout = NULL;
    if (FAILED(brd_dw_create_text_layout(r->dw, marks, n,
                                         r->fmt[FONT_BASE],
                                         (float)r->width, r->line_h,
                                         &layout)))
        return;
    BrdGlyphCluster cl[2] = {0};
    for (uint32_t i = 0; i < n; i++) {
        cl[i].text_pos = i;
        cl[i].left    = (float)i * r->cell_w;
        cl[i].cols    = 1;
    }
    brd_dw_draw_grid_text(r->rt, layout, x,
                          top_y + r->font_ascent[FONT_BASE],
                          r->brush_dim, NULL, NULL, 0, cl, n,
                          r->cell_w, false, top_y, r->line_h);
    brd_dw_text_layout_release(layout);
}

/* Gutter: filled band + right-aligned 1-based line numbers. Painted
 * after the text so glyphs scrolled under it stay covered. Wrapped rows
 * keep the number on the line's first visual row only. */
static void draw_gutter_band(EditRenderer *r, const BrdView *view)
{
    float gw = gutter_draw_w(r, view->doc);
    if (gw <= 0.0f) return;
    brd_d2d_target_fill_rect(r->rt, 0.0f, 0.0f, gw, (float)r->height,
                             r->brush_gutter);
}

static void draw_gutter_number(EditRenderer *r, const BrdView *view,
                               int line, float top_y)
{
    float gw = gutter_draw_w(r, view->doc);
    if (gw <= 0.0f) return;
    WCHAR num[16];
    BrdGlyphCluster cl[16] = {0};
    int len = swprintf(num, 16, L"%d", line + 1);
    if (len <= 0) return;
    for (int i = 0; i < len; i++) {
        cl[i].text_pos = (uint32_t)i;
        cl[i].left     = (float)i * r->cell_w;
        cl[i].cols     = 1;
    }
    BrdTextLayout *layout = NULL;
    if (FAILED(brd_dw_create_text_layout(r->dw, num, (uint32_t)len,
                                         r->fmt[FONT_BASE], gw,
                                         r->line_h, &layout)))
        return;
    brd_dw_draw_grid_text(r->rt, layout,
                          gw - ((float)len + 1.0f) * r->cell_w,
                          top_y + r->font_ascent[FONT_BASE],
                          r->brush_dim, NULL, NULL, 0, cl, (uint32_t)len,
                          r->cell_w, false, top_y, r->line_h);
    brd_dw_text_layout_release(layout);
}

static int gutter_number_digits(int line)
{
    int n = line + 1;
    int len = 1;
    while (n >= 10) {
        n /= 10;
        len++;
    }
    return len;
}

static bool gutter_badge_rect(const EditRenderer *r, const BrdDoc *doc,
                              int line, float top_y, float *x, float *y,
                              float *w, float *h, float *radius)
{
    float gw = gutter_draw_w(r, doc);
    if (gw <= 0.0f || r->cell_w <= 0.0f) return false;
    float u = diag_unit(r);
    float text_w = (float)gutter_number_digits(line) * r->cell_w;
    float right_edge = gw - r->cell_w;
    float pad_x = r->cell_w - u;
    if (pad_x < 1.0f) pad_x = 1.0f;
    if (pad_x > 2.0f * u) pad_x = 2.0f * u;
    float pad_y = u;
    float bh = r->line_h - 2.0f * pad_y;
    if (bh < 1.0f) bh = 1.0f;
    *x = right_edge - text_w - pad_x;
    *y = top_y + pad_y;
    *w = text_w + 2.0f * pad_x;
    *h = bh;
    if (radius) {
        float rad = 3.0f * u;
        if (rad > bh * 0.5f) rad = bh * 0.5f;
        *radius = rad;
    }
    return true;
}

static void draw_gutter_diag_badge(EditRenderer *r, const BrdView *view,
                                   int line, float top_y)
{
    if (!view->doc) return;
    int sev = diag_row_severity(view->doc, line);
    if (sev < 0) return;
    BrdBrush *brush = sev == BRD_DIAG_SEV_WARN ? r->brush_warn_badge
                                               : r->brush_error_badge;
    if (!brush) return;
    float x, y, w, h, rad;
    if (!gutter_badge_rect(r, view->doc, line, top_y, &x, &y, &w, &h, &rad))
        return;
    brd_d2d_target_fill_round_rect(r->rt, x, y, w, h, rad, rad, brush);
}

static void draw_gutter_row(EditRenderer *r, const BrdView *view,
                            int line, float top_y)
{
    draw_gutter_diag_badge(r, view, line, top_y);
    draw_gutter_number(r, view, line, top_y);
}

/* ── wrap view helpers ──────────────────────────────────────────────── */

/* Content cell of the caret on its logical line. */
static uint32_t caret_cell_of(const BrdView *view)
{
    if (view->sel_mode == BRD_SEL_BLOCK)
        return view->caret_cell > 0 ? (uint32_t)view->caret_cell : 0u;
    return view_cell_of_col(view, view->caret_row,
                            (uint32_t)view->caret_col);
}

/* Visual row holding the caret (wrap mode). */
static int64_t wrap_caret_vrow(const BrdView *view)
{
    BrdWrapAffinity aff = view->caret_affinity == BRD_WRAP_AFFINITY_END
        ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
    return (int64_t)brd_wrap_cell_to_visual(view->wrap_state, view->doc,
                                            view->caret_row,
                                            caret_cell_of(view), aff);
}

/* Row cache of one visual row; span 0 is an empty wrapped row. */
static RowCache *wrap_row_cache(EditRenderer *r, const BrdView *view,
                                const BrdWrapRow *wr)
{
    return ensure_row_cache_at(r, view, wr->line, wr->start_cell,
                               wr->end_cell - wr->start_cell, 0,
                               true, wr->start_cell, wr->start_byte);
}

/* End-of-document marker: a dim hollow square after the last line's
 * content and its EOL arrows (on the line's last visual row in wrap). */
static void draw_eof_square(EditRenderer *r, float x, float top_y)
{
    if (x >= (float)r->width) return;
    static const WCHAR k_eof_cp = 0x25A1;    /* WHITE SQUARE */
    BrdTextLayout *layout = NULL;
    if (FAILED(brd_dw_create_text_layout(r->dw, &k_eof_cp, 1,
                                         r->fmt[FONT_SYMBOL],
                                         (float)r->width, r->line_h,
                                         &layout)))
        return;
    BrdGlyphCluster cl;
    cl.text_pos = 0;
    cl.left     = 0.0f;
    cl.cols     = 1;
    cl.dim      = 0;
    cl.style    = 0;
    cl.color    = 0;
    cl.pad[0]   = 0;
    cl.comp_cells = NULL;
    cl.comp_u16   = NULL;
    cl.comp_count = 0;
    brd_dw_draw_grid_text(r->rt, layout, x, top_y, r->brush_dim, NULL, NULL,
                          0, &cl, 1, r->cell_w, false, top_y, r->line_h);
    brd_dw_text_layout_release(layout);
}

static void draw_eof_marker(EditRenderer *r, const BrdView *view,
                            int64_t first_v, int64_t last_v, bool wrap)
{
    if (!view->show_invisibles || view->doc->line_count == 0) return;
    int last = view->doc->line_count - 1;

    if (!wrap) {
        if (last < first_v || last > last_v + 1) return;
        float x = origin_x(r, view);
        BrdLine *line = brd_doc_line(view->doc, last);
        RowCache *c = ensure_row_cache(r, view, last);
        uint32_t marks = 0;
        if (c && line) {
            if (line->eol == BRD_EOL_LF || line->eol == BRD_EOL_CRLF) marks++;
            if (line->eol == BRD_EOL_CR || line->eol == BRD_EOL_CRLF) marks++;
            x += row_col_x(r, view, last, c, c->line_len)
               + (float)marks * r->cell_w;
        }
        draw_eof_square(r, x, PAD_TOP_PX
                        + (float)(last - first_v) * r->line_h
                        + r->font_ascent[FONT_BASE]);
        return;
    }

    if (!brd_wrap_ensure_line(view->wrap_state, view->doc, last)) return;
    int64_t lr = (int64_t)brd_wrap_line_first_row(view->wrap_state, last)
               + (int64_t)brd_wrap_line_rows(view->wrap_state, last) - 1;
    if (lr < first_v || lr > last_v) return;
    BrdWrapRow wr;
    if (!brd_wrap_visual_to_row(view->wrap_state, view->doc, lr, &wr)) return;
    RowCache *c = wrap_row_cache(r, view, &wr);
    if (!c) return;
    BrdLine *line = brd_doc_line(view->doc, last);
    uint32_t marks = 0;
    if (line->eol == BRD_EOL_LF || line->eol == BRD_EOL_CRLF) marks++;
    if (line->eol == BRD_EOL_CR || line->eol == BRD_EOL_CRLF) marks++;
    float x = origin_x(r, view)
            + row_col_x(r, view, last, c, c->line_len)
            + (float)marks * r->cell_w;
    draw_eof_square(r, x, PAD_TOP_PX + (float)(lr - first_v) * r->line_h
                        + r->font_ascent[FONT_BASE]);
}

/* ── frame fills ────────────────────────────────────────────────────── */
/* Selection highlight, crosshair bands, bracket cells and the caret are
 * computed once per frame here; paint() draws them in layer order and the
 * diagnostics method hands the same geometry to tests. The tier-A scan
 * mark is the topmost layer. */

static float row_top_y(const EditRenderer *r, const BrdView *view, int row)
{
    return PAD_TOP_PX + (float)(row - view->v_scroll) * r->line_h;
}

/* Caret placement in client px: x and the width of the cluster under
 * it. STREAM derives from the row cache (col_step gives the next
 * boundary); BLOCK uses the caret CELL directly. width 0 = past the
 * line end. */
static void caret_geom(EditRenderer *r, const BrdView *view,
                       float *out_x, float *out_w)
{
    *out_x = 0.0f;
    *out_w = 0.0f;
    if (view->sel_mode == BRD_SEL_BLOCK) {
        *out_x = origin_x(r, view)
               + (float)(((double)view->caret_cell - (double)view->h_scroll)
                         * (double)r->cell_w);
        *out_w = 2.0f;
        return;
    }
    if (!view_wrap(view) && view->vspace && view->caret_cell >= 0) {
        double x = origin_x(r, view)
                 + ((double)view->caret_cell - (double)view->h_scroll)
                   * (double)r->cell_w;
        float w = r->cell_w;
        if (view->overwrite && view->doc) {
            /* At a cluster boundary the block covers the cluster that the
             * next overwrite replaces; inside a multi-cell cluster it is
             * one cell at the caret, so the position stays visible. */
            BrdGridCluster cl;
            if (brd_grid_cluster_at_cell(view->doc, view->caret_row,
                                         view->caret_cell, &cl)
                && view->caret_cell == (int32_t)cl.first_cell) {
                x = origin_x(r, view)
                  + ((double)cl.first_cell - (double)view->h_scroll)
                    * (double)r->cell_w;
                w = (float)cl.cells * r->cell_w;
            }
        }
        *out_x = (float)x;
        *out_w = w;
        return;
    }
    RowCache *c = NULL;
    float x_lo = 0.0f, x_hi = 0.0f;
    bool bounded = false;
    if (view_wrap(view)) {
        BrdWrapRow wr;
        int64_t vrow = wrap_caret_vrow(view);
        if (!brd_wrap_visual_to_row(view->wrap_state, view->doc, vrow, &wr))
            return;
        c = wrap_row_cache(r, view, &wr);
        if (!c) return;
        /* the caret must stay inside its visual row */
        x_lo = origin_x(r, view);
        x_hi = x_lo + (float)(wr.end_cell - wr.start_cell) * r->cell_w;
        bounded = true;
    } else {
        c = ensure_row_cache(r, view, view->caret_row);
    }
    if (!c) return;
    float x0 = origin_x(r, view);
    float x = x0 + row_col_x(r, view, view->caret_row, c,
                             (uint32_t)view->caret_col);
    if (bounded) {
        if (x < x_lo) x = x_lo;
        if (x > x_hi) x = x_hi;
    }
    uint32_t next = brd_grid_col_step(c->spans, c->span_count, c->line_len,
                                      (uint32_t)view->caret_col, +1);
    *out_x = x;
    *out_w = next > (uint32_t)view->caret_col
        ? x0 + row_col_x(r, view, view->caret_row, c, next) - x
        : 0.0f;
}

static void push_fill(BrdFillRect *out, uint32_t cap, uint32_t *n,
                      uint32_t *dropped, uint8_t kind, int row,
                      float x, float y, float w, float h)
{
    if (*n >= cap) {
        if (dropped) (*dropped)++;
        return;
    }
    out[*n].kind = kind;
    out[*n].row  = row;
    out[*n].x = x;  out[*n].y = y;
    out[*n].w = w;  out[*n].h = h;
    (*n)++;
}

/* One bracket cell; wrap mode resolves the visual row holding the byte. */
static void push_bracket_cell(EditRenderer *r, const BrdView *view,
                              int row, uint32_t col, uint8_t fill,
                              int64_t first_v, int64_t last_v,
                              BrdFillRect *out, uint32_t cap,
                              uint32_t *n, uint32_t *dropped)
{
    if (row < 0) return;
    RowCache *c;
    float y;
    if (view_wrap(view)) {
        uint32_t cell = view_cell_of_col(view, row, col);
        uint64_t vrow = brd_wrap_cell_to_visual(view->wrap_state, view->doc,
                                                row, cell,
                                                BRD_WRAP_AFFINITY_START);
        if ((int64_t)vrow < first_v || (int64_t)vrow >= last_v) return;
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(view->wrap_state, view->doc,
                                    (int64_t)vrow, &wr))
            return;
        c = wrap_row_cache(r, view, &wr);
        if (!c) return;
        y = PAD_TOP_PX + (float)((int64_t)vrow - first_v) * r->line_h;
    } else {
        if (row < first_v || row >= last_v) return;
        c = ensure_row_cache(r, view, row);
        if (!c) return;
        y = row_top_y(r, view, row);
    }
    float x = origin_x(r, view) + row_col_x(r, view, row, c, col);
    push_fill(out, cap, n, dropped, fill, row, x, y,
              r->cell_w, r->line_h);
}

/* Scan mark width: 4 DIP, rounded to whole client pixels. The render
 * target is identity-96 DPI, so the factor is dpi/96. */
static float scan_mark_w(const EditRenderer *r)
{
    float w = 4.0f * (float)r->dpi / 96.0f;
    int px = (int)(w + 0.5f);
    if (px < 1) px = 1;
    return (float)px;
}

/* ── find overlay ──────────────────────────────────────────────────── */

#define FIND_FRAGMENT_MAX 2048u
#define FIND_VIS_MAX      (FIND_FRAGMENT_MAX + 1u)

struct FindVisEntry {
    const BrdFindMatch *m;
    bool                current;
};

static bool find_match_equal(const BrdFindMatch *a, const BrdFindMatch *b)
{
    return a->row == b->row && a->col == b->col && a->len == b->len
        && a->end_row == b->end_row && a->end_col == b->end_col;
}

static bool find_role_on(BrdThemeColor c)
{
    return c.a > 0.0f;
}

static bool find_vis_reserve(EditRenderer *r)
{
    if (r->find_vis) return true;
    r->find_vis = (struct FindVisEntry *)calloc(FIND_VIS_MAX,
                                                sizeof *r->find_vis);
    if (!r->find_vis) return false;
    r->find_vis_cap = FIND_VIS_MAX;
    return true;
}

/* Emits one fragment of `m` for the visual row v (line) with the row cache c;
 * wrap clips the byte range to the visual row's span. */
static void push_find_fragment(EditRenderer *r, const BrdView *view,
                               bool wrap, const BrdWrapRow *wr,
                               const BrdFindMatch *m, bool current,
                               int32_t line, RowCache *c, float y,
                               BrdFillRect *out, uint32_t cap, uint32_t *n,
                               uint32_t *dropped)
{
    uint32_t s = line == m->row ? m->col : 0u;
    uint32_t e = line == m->end_row ? m->end_col : c->line_len;
    if (wrap) {
        if (s < wr->start_byte) s = wr->start_byte;
        if (e > wr->end_byte) e = wr->end_byte;
    }
    if (e <= s) return;
    float xa = origin_x(r, view) + row_col_x(r, view, line, c, s);
    float xb = origin_x(r, view) + row_col_x(r, view, line, c, e);
    float w = xb - xa;
    if (w <= 0.0f) return;

    const BrdTheme *t = &r->theme;
    if (find_role_on(current ? t->find_current : t->find))
        push_fill(out, cap, n, dropped,
                  current ? BRD_FILL_FIND_CURRENT : BRD_FILL_FIND_MATCH,
                  line, xa, y, w, r->line_h);

    bool edge_on = find_role_on(current ? t->find_edge : t->find_other_edge);
    if (edge_on) {
        float in = t->find_edge_inset;
        if (!(in >= 0.0f)) in = 0.0f;
        float max_in = (w < r->line_h ? w : r->line_h) * 0.5f;
        if (in > max_in) in = max_in;
        float ew = w - 2.0f * in;
        float eh = r->line_h - 2.0f * in;
        if (ew > 0.0f && eh > 0.0f)
            push_fill(out, cap, n, dropped,
                      current ? BRD_FILL_FIND_CURRENT_EDGE
                              : BRD_FILL_FIND_OTHER_EDGE,
                      line, xa + in, y + in, ew, eh);
    }
}

static void push_find_fills(EditRenderer *r, const BrdView *view,
                            bool window_target, int64_t first_v, int64_t last_v,
                            BrdFillRect *out, uint32_t cap, uint32_t *n,
                            uint32_t *dropped)
{
    if (!window_target) return;
    r->find_fragments_dropped = 0;
    if (!r->find_count && !r->find_current_valid) return;
    const BrdTheme *t = &r->theme;
    if (!find_role_on(t->find) && !find_role_on(t->find_current)
        && !find_role_on(t->find_edge) && !find_role_on(t->find_other_edge))
        return;
    if (first_v >= last_v || !find_vis_reserve(r)) return;

    bool wrap = view_wrap(view);
    int32_t first_line, last_line;
    if (wrap) {
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(view->wrap_state, view->doc, first_v, &wr))
            return;
        first_line = wr.line;
        if (!brd_wrap_visual_to_row(view->wrap_state, view->doc, last_v - 1,
                                    &wr))
            return;
        last_line = wr.line;
    } else {
        first_line = (int32_t)first_v;
        last_line = (int32_t)(last_v - 1);
    }

    struct FindVisEntry *vis = r->find_vis;
    uint32_t vn = 0;
    bool current_seen = false;
    int32_t i = 0;
    for (; i < r->find_count && vn < FIND_FRAGMENT_MAX; i++) {
        const BrdFindMatch *m = &r->find_matches[i];
        if (m->row > last_line || m->end_row < first_line) continue;
        bool cur = r->find_current_valid
                && find_match_equal(m, &r->find_current);
        if (cur) current_seen = true;
        vis[vn].m = m;
        vis[vn].current = cur;
        vn++;
    }
    uint32_t dropped_count = 0;
    if (i < r->find_count) {
        for (; i < r->find_count; i++) {
            const BrdFindMatch *m = &r->find_matches[i];
            if (m->row <= last_line && m->end_row >= first_line)
                dropped_count++;
        }
    }
    if (r->find_current_valid && !current_seen && vn < r->find_vis_cap) {
        vis[vn].m = &r->find_current;
        vis[vn].current = true;
        vn++;
    }

    uint32_t emitted = 0;
    /* the current match first: the fragment cap must not drop its outline */
    for (int pass = 0; pass < 2; pass++) {
        for (int64_t v = first_v; v < last_v; v++) {
            BrdWrapRow wr = { 0 };
            RowCache *c;
            int32_t line;
            float y = PAD_TOP_PX + (float)(v - first_v) * r->line_h;
            if (wrap) {
                if (!brd_wrap_visual_to_row(view->wrap_state, view->doc, v,
                                            &wr))
                    break;
                line = wr.line;
                c = wrap_row_cache(r, view, &wr);
            } else {
                line = (int32_t)v;
                c = ensure_row_cache(r, view, line);
            }
            if (!c) continue;
            for (uint32_t k = 0; k < vn; k++) {
                if ((pass == 0) != vis[k].current) continue;
                const BrdFindMatch *m = vis[k].m;
                if (line < m->row || line > m->end_row) continue;
                if (emitted >= FIND_FRAGMENT_MAX) {
                    dropped_count++;
                    continue;
                }
                emitted++;
                push_find_fragment(r, view, wrap, &wr, m, vis[k].current,
                                   line, c, y, out, cap, n, dropped);
            }
        }
    }

    r->find_fragments_dropped = dropped_count;
    if (dropped_count && !r->find_dropped_warned) {
        r->find_dropped_warned = true;
        win_log(WIN_LOG_WARN,
                "find overlay: %u fragment(s) not drawn (cap %u)",
                dropped_count, (unsigned)FIND_FRAGMENT_MAX);
    }
}

static uint32_t compute_fills(EditRenderer *r, const BrdView *view,
                              BrdFillRect *out, uint32_t cap,
                              uint32_t *dropped, bool window_target)
{
    uint32_t n = 0;
    bool wrap = view_wrap(view);
    int32_t vrows = (int32_t)viewport_rows(r);
    int64_t first_v = view->v_scroll;
    if (wrap) {
        /* the estimate undercounts until measured (see d2d_paint_rows) */
        BrdWrapRow top;
        brd_wrap_visual_to_row(view->wrap_state, view->doc, first_v, &top);
    }
    int64_t total = wrap ? (int64_t)brd_wrap_total_rows(view->wrap_state)
                         : (int64_t)view->doc->line_count;
    int64_t last_v = first_v + vrows;
    if (last_v > total) last_v = total;

    float gw = gutter_w_on(r, view->doc);

    if ((view->brk_kind == BRD_BRACKET_MATCH
         || view->brk_kind == BRD_BRACKET_UNMATCHED)
        && !view->has_selection) {
        uint8_t fill = view->brk_kind == BRD_BRACKET_UNMATCHED
            ? BRD_FILL_BRACKET_ERR : BRD_FILL_BRACKET;
        uint8_t len0 = view->brk_len0 ? view->brk_len0 : (uint8_t)1;
        uint8_t len1 = view->brk_len1 ? view->brk_len1 : (uint8_t)1;
        if (view->brk_row0 >= 0)
            for (uint8_t i = 0; i < len0; i++)
                push_bracket_cell(r, view, (int)view->brk_row0,
                                  (uint32_t)view->brk_col0 + i, fill,
                                  first_v, last_v, out, cap, &n, dropped);
        if (view->brk_row1 >= 0)
            for (uint8_t i = 0; i < len1; i++)
                push_bracket_cell(r, view, (int)view->brk_row1,
                                  (uint32_t)view->brk_col1 + i, fill,
                                  first_v, last_v, out, cap, &n, dropped);
    }

    int64_t caret_v = wrap ? wrap_caret_vrow(view)
                           : (int64_t)view->caret_row;
    bool caret_on = caret_v >= first_v && caret_v < first_v + vrows;
    float caret_y = PAD_TOP_PX + (float)(caret_v - first_v) * r->line_h;

    float cx = 0.0f, cwd = 0.0f;
    bool caret_x_on = false;
    if (caret_on) {
        caret_geom(r, view, &cx, &cwd);
        /* a caret scrolled out to the left of the window stays hidden */
        caret_x_on = cx >= left_inset(r, view->doc);
        if (caret_x_on && cx + cwd > (float)r->width) {
            caret_x_on = false;
            if (r->caretclip_row != view->caret_row
                || r->caretclip_col != view->caret_col
                || r->caretclip_scroll != view->h_scroll) {
                r->caretclip_row    = view->caret_row;
                r->caretclip_col    = view->caret_col;
                r->caretclip_scroll = view->h_scroll;
                win_log(WIN_LOG_DEBUG,
                        "hwnd %p: caret %d:%d out of clip (x %.0f w %.0f"
                        " scroll %d cells %u width %u)",
                        (void *)r->hwnd, view->caret_row, view->caret_col,
                        cx, cwd, view->h_scroll,
                        viewport_cells(r, view->doc), r->width);
            }
        }
    }

    /* Fill order: bracket cells, caret, block caret bars, crosshair,
     * selection, scan mark. The painter sizes the buffer for the viewport;
     * a short cap (diagnostics, grow failure) truncates from the end. */
    if (caret_on && caret_x_on && view->sel_mode != BRD_SEL_BLOCK) {
        /* overwrite must stay visible as a block even where there is no
         * cluster to cover: the line end, a row end, an empty line */
        if (view->overwrite) {
            float w = cwd > 0.0f ? cwd : r->cell_w;
            push_fill(out, cap, &n, dropped, BRD_FILL_CARET, view->caret_row,
                      cx, caret_y, w, r->line_h);
        } else {
            push_fill(out, cap, &n, dropped, BRD_FILL_CARET, view->caret_row,
                      cx, caret_y + 1.0f, 2.0f, r->line_h - 2.0f);
        }
    }

    /* Every row of a BLOCK selection carries a thin caret bar at the active
     * cell: a zero-width block is the aligned caret axis, a wider rectangle
     * keeps its fill and marks the active edge the same way. */
    if (!wrap && view->sel_mode == BRD_SEL_BLOCK && view->has_selection
        && view->caret_cell >= 0) {
        /* The cell index may be past 2^24: subtract in double, publish a
         * viewport-local float. */
        double ax = (double)origin_x(r, view)
                  + ((double)view->caret_cell - (double)view->h_scroll)
                    * (double)r->cell_w;
        if (ax >= (double)left_inset(r, view->doc)
            && ax + 2.0 <= (double)r->width) {
            int ar0 = view->blk_r0 > (int)first_v ? view->blk_r0
                                                  : (int)first_v;
            int ar1 = view->blk_r1 < (int)last_v - 1 ? view->blk_r1
                                                     : (int)last_v - 1;
            for (int row = ar0; row <= ar1; row++) {
                push_fill(out, cap, &n, dropped, BRD_FILL_CARET, row,
                          (float)ax, row_top_y(r, view, row),
                          2.0f, r->line_h - 2.0f);
            }
        }
    }

    if (view->show_crosshair && caret_on) {
        push_fill(out, cap, &n, dropped, BRD_FILL_XHAIR_ROW, view->caret_row,
                  gw, caret_y, (float)r->width - gw, r->line_h);
        if (caret_x_on)
            push_fill(out, cap, &n, dropped, BRD_FILL_XHAIR_COL, view->caret_row,
                      cx, 0.0f, r->cell_w, (float)r->height);
    }

    if (view->has_selection && view->sel_mode == BRD_SEL_STREAM) {
        if (!wrap) {
            /* per-row: the covered columns of each row plus its EOL zone,
             * not to the viewport edge (VS Code style) */
            int r0 = view->sel_row0 >= first_v ? view->sel_row0
                                               : (int)first_v;
            int r1 = view->sel_row1 < (int)last_v ? view->sel_row1
                                                  : (int)last_v - 1;
            for (int row = r0; row <= r1; row++) {
                RowCache *c = ensure_row_cache(r, view, row);
                if (!c) continue;
                uint32_t c0 = row == view->sel_row0
                            ? (uint32_t)view->sel_col0 : 0u;
                uint32_t c1 = row == view->sel_row1
                            ? (uint32_t)view->sel_col1 : c->line_len;
                bool eol_included = row < view->sel_row1;
                float xa = origin_x(r, view) + row_col_x(r, view, row, c, c0);
                float xb = origin_x(r, view) + row_col_x(r, view, row, c, c1);
                if (view->show_invisibles && eol_included) {
                    BrdLine *line = brd_doc_line(view->doc, row);
                    uint32_t marks = 0;
                    if (line->eol == BRD_EOL_LF || line->eol == BRD_EOL_CRLF)
                        marks++;
                    if (line->eol == BRD_EOL_CR || line->eol == BRD_EOL_CRLF)
                        marks++;
                    xb += (float)marks * r->cell_w;
                }
                if (xb > xa)
                    push_fill(out, cap, &n, dropped, BRD_FILL_SEL, row, xa,
                              row_top_y(r, view, row), xb - xa, r->line_h);
            }
        } else {
            /* every visible visual row: the byte span of the row clipped
             * by the selection's span on its logical line */
            for (int64_t v = first_v; v < last_v; v++) {
                BrdWrapRow wr;
                if (!brd_wrap_visual_to_row(view->wrap_state, view->doc,
                                            v, &wr))
                    break;
                if (wr.line < view->sel_row0 || wr.line > view->sel_row1)
                    continue;
                RowCache *c = wrap_row_cache(r, view, &wr);
                if (!c) continue;
                uint32_t s0 = wr.line == view->sel_row0
                            ? (uint32_t)view->sel_col0 : 0u;
                uint32_t s1 = wr.line == view->sel_row1
                            ? (uint32_t)view->sel_col1 : c->line_len;
                uint32_t a0 = wr.start_byte > s0 ? wr.start_byte : s0;
                uint32_t a1 = wr.end_byte < s1 ? wr.end_byte : s1;
                if (a0 >= a1) continue;
                float x0 = origin_x(r, view);
                float xa = x0 + row_col_x(r, view, wr.line, c, a0);
                float xb = x0 + row_col_x(r, view, wr.line, c, a1);
                if (view->show_invisibles && wr.end_byte == c->line_len
                    && wr.line < view->sel_row1) {
                    BrdLine *line = brd_doc_line(view->doc, wr.line);
                    uint32_t marks = 0;
                    if (line->eol == BRD_EOL_LF || line->eol == BRD_EOL_CRLF)
                        marks++;
                    if (line->eol == BRD_EOL_CR || line->eol == BRD_EOL_CRLF)
                        marks++;
                    xb += (float)marks * r->cell_w;
                }
                if (xb > xa)
                    push_fill(out, cap, &n, dropped, BRD_FILL_SEL, wr.line, xa,
                              PAD_TOP_PX + (float)(v - first_v) * r->line_h,
                              xb - xa, r->line_h);
            }
        }
    } else if (!wrap && view->has_selection
               && view->sel_mode == BRD_SEL_BLOCK) {
        int r0 = view->blk_r0 >= first_v ? view->blk_r0 : (int)first_v;
        int r1 = view->blk_r1 < (int)last_v ? view->blk_r1 : (int)last_v - 1;
        double xa = (double)origin_x(r, view)
                  + ((double)view->blk_c0 - (double)view->h_scroll)
                    * (double)r->cell_w;
        double xb = xa + (double)(view->blk_c1 - view->blk_c0)
                         * (double)r->cell_w;
        double x0 = xa > 0.0 ? xa : 0.0;
        double x1 = xb < (double)r->width ? xb : (double)r->width;
        if (x1 > x0)
            for (int row = r0; row <= r1; row++)
                push_fill(out, cap, &n, dropped, BRD_FILL_SEL, row, (float)x0,
                          row_top_y(r, view, row), (float)(x1 - x0),
                          r->line_h);
    }

    /* Tier-A scan progress: a narrow segment at the client's right edge,
     * immediately left of the native scrollbar, growing from the top. */
    float mw = scan_mark_w(r);
    if (r->scan_mark > 0.0f && (float)r->width > mw)
        push_fill(out, cap, &n, dropped, BRD_FILL_SCAN_PROGRESS, -1,
                  (float)r->width - mw, 0.0f, mw,
                  (float)r->height * r->scan_mark);

    /* last: a short diagnostics buffer drops the find overlay before the
     * selection, crosshair and caret */
    push_find_fills(r, view, window_target, first_v, last_v, out, cap, &n,
                    dropped);

    return n;
}

/* Worst case per visible row: block caret bar + block selection rectangle.
 * The rest are single fills (caret, crosshair row/col, scan mark) and the
 * bracket cells; brk_len is a byte length capped by its uint8 type. The find
 * overlay adds at most one fill and one outline per fragment. */
static uint32_t frame_fills_need(const EditRenderer *r, const BrdView *view)
{
    return 2u * viewport_rows(r) + 12u
         + (uint32_t)view->brk_len0 + (uint32_t)view->brk_len1
         + 2u * FIND_FRAGMENT_MAX + 2u;
}

static bool d2d_paint_rows(EditRenderer *r, const BrdView *view,
                           bool window_target)
{
    static bool prof_first_frame = true;
    LARGE_INTEGER ptc = { 0 };
    bool prof_frame = win_log_prof() != 0;
    if (prof_frame) {
        QueryPerformanceCounter(&ptc);
        prof_rows_built = 0;
        prof_rows_ms = 0.0;
    }

    bool wrap = view_wrap(view);
    uint32_t vrows = viewport_rows(r);
    int64_t first_v = view->v_scroll;
    if (wrap) {
        /* measure the top line before the visible range is bounded: an
         * estimate undercounts the rows the frame must paint */
        BrdWrapRow top;
        brd_wrap_visual_to_row(view->wrap_state, view->doc, first_v, &top);
    }
    int64_t total = wrap ? (int64_t)brd_wrap_total_rows(view->wrap_state)
                         : (int64_t)view->doc->line_count;
    int64_t last_v = first_v + (int64_t)vrows;
    if (last_v > total) last_v = total;

    brd_d2d_target_begin_draw(r->rt);
    brd_d2d_target_clear(r->rt, rgb(r->theme.bg));

    const uint32_t fills_need = frame_fills_need(r, view);
    if (!grow((void **)&r->fills, &r->fills_cap, fills_need,
              sizeof *r->fills) && !r->fills_warned) {
        r->fills_warned = true;
        win_log(WIN_LOG_ERROR, "frame fills: grow failed (need %u, cap %u)",
                fills_need, r->fills_cap);
    }
    r->fills_dropped = 0;
    uint32_t nf = compute_fills(r, view, r->fills, r->fills_cap,
                                &r->fills_dropped, window_target);
    if (r->fills_dropped && !r->fills_warned) {
        r->fills_warned = true;
        win_log(WIN_LOG_ERROR, "frame fills: %u dropped (need %u, cap %u)",
                r->fills_dropped, fills_need, r->fills_cap);
    }

    /* Selection highlight first, crosshair bands above it, then bracket
     * cells over both: the pair stays readable with selection and
     * crosshair; the current find outline goes above them, glyphs and caret
     * last. */
    if (r->brush_find)
        for (uint32_t i = 0; i < nf; i++) {
            const BrdFillRect *f = &r->fills[i];
            if (f->kind != BRD_FILL_FIND_MATCH) continue;
            brd_d2d_target_fill_rect(r->rt, f->x, f->y, f->w, f->h,
                                     r->brush_find);
        }
    if (r->brush_find_current)
        for (uint32_t i = 0; i < nf; i++) {
            const BrdFillRect *f = &r->fills[i];
            if (f->kind != BRD_FILL_FIND_CURRENT) continue;
            brd_d2d_target_fill_rect(r->rt, f->x, f->y, f->w, f->h,
                                     r->brush_find_current);
        }
    for (uint32_t i = 0; i < nf; i++) {
        const BrdFillRect *f = &r->fills[i];
        if (f->kind != BRD_FILL_SEL) continue;
        brd_d2d_target_fill_rect(r->rt, f->x, f->y, f->w, f->h,
                                 r->brush_sel);
    }
    for (uint32_t i = 0; i < nf; i++) {
        const BrdFillRect *f = &r->fills[i];
        if (f->kind != BRD_FILL_XHAIR_ROW && f->kind != BRD_FILL_XHAIR_COL)
            continue;
        brd_d2d_target_fill_rect(r->rt, f->x, f->y, f->w, f->h,
                                 r->brush_xhair);
    }
    for (uint32_t i = 0; i < nf; i++) {
        const BrdFillRect *f = &r->fills[i];
        if (f->kind != BRD_FILL_BRACKET) continue;
        brd_d2d_target_fill_rect(r->rt, f->x, f->y, f->w, f->h,
                                 r->brush_bracket);
    }
    for (uint32_t i = 0; i < nf; i++) {
        const BrdFillRect *f = &r->fills[i];
        if (f->kind != BRD_FILL_BRACKET_ERR) continue;
        brd_d2d_target_fill_rect(r->rt, f->x, f->y, f->w, f->h,
                                 r->brush_error);
    }
    if (r->brush_find_other_edge)
        for (uint32_t i = 0; i < nf; i++) {
            const BrdFillRect *f = &r->fills[i];
            if (f->kind != BRD_FILL_FIND_OTHER_EDGE) continue;
            brd_d2d_target_stroke_rect(r->rt, f->x, f->y, f->w, f->h, 1.0f,
                                       r->brush_find_other_edge);
        }
    if (r->brush_find_edge)
        for (uint32_t i = 0; i < nf; i++) {
            const BrdFillRect *f = &r->fills[i];
            if (f->kind != BRD_FILL_FIND_CURRENT_EDGE) continue;
            brd_d2d_target_stroke_rect(r->rt, f->x, f->y, f->w, f->h, 1.0f,
                                       r->brush_find_edge);
        }

    for (int64_t v = first_v; v < last_v; v++) {
        /* layout->Draw takes the row top; DWrite adds the line
         * baseline itself (ascent) before DrawGlyphRun */
        float top_y = PAD_TOP_PX + (float)(v - first_v) * r->line_h;
        RowCache *c;
        if (wrap) {
            BrdWrapRow wr;
            if (!brd_wrap_visual_to_row(view->wrap_state, view->doc, v, &wr))
                break;
            c = wrap_row_cache(r, view, &wr);
            if (!c) continue;
            draw_row(r, view, c, top_y);
            if (view->show_invisibles && wr.end_byte == c->line_len)
                draw_eol_markers(r, view, c, wr.line, top_y);
        } else {
            c = ensure_row_cache(r, view, (int)v);
            if (!c) continue;
            draw_row(r, view, c, top_y);
            if (view->show_invisibles)
                draw_eol_markers(r, view, c, (int)v, top_y);
        }
    }

    draw_gutter_band(r, view);
    for (int64_t v = first_v; v < last_v; v++) {
        float top_y = PAD_TOP_PX + (float)(v - first_v) * r->line_h;
        if (wrap) {
            BrdWrapRow wr;
            if (!brd_wrap_visual_to_row(view->wrap_state, view->doc, v, &wr))
                break;
            if (wr.row == 0)
                draw_gutter_row(r, view, wr.line, top_y);
        } else {
            draw_gutter_row(r, view, (int)v, top_y);
        }
    }

    draw_eof_marker(r, view, first_v, last_v, wrap);

    if (view->caret_visible) {
        for (uint32_t i = 0; i < nf; i++) {
            const BrdFillRect *f = &r->fills[i];
            if (f->kind != BRD_FILL_CARET) continue;
            bool block = f->h >= r->line_h;
            brd_d2d_target_fill_rect(r->rt, f->x, f->y, f->w, f->h,
                                     block ? r->brush_caret_blk
                                           : r->brush_caret);
            if (win_log_get_level() >= WIN_LOG_TRACE)
                win_log(WIN_LOG_TRACE,
                        "caret draw: row=%d col=%d x=%.1f y=%.1f block=%d",
                        view->caret_row, view->caret_col, f->x, f->y,
                        (int)block);
        }
    }

    if (window_target) {
        for (uint32_t i = 0; i < nf; i++) {
            const BrdFillRect *f = &r->fills[i];
            if (f->kind != BRD_FILL_SCAN_PROGRESS) continue;
            brd_d2d_target_fill_rect(r->rt, f->x, f->y, f->w, f->h,
                                     r->brush_scan);
        }
    }

    HRESULT hr = brd_d2d_target_end_draw(r->rt);
    bool ok = SUCCEEDED(hr);
    if (!ok) {
        /* the PNG path swaps a caller-owned target and brushes into r;
         * releasing them here would hand the caller dangling pointers */
        if (window_target && brd_d2d_hresult_is_recreate(hr)) {
            release_device_resources(r);
            InvalidateRect(r->hwnd, NULL, FALSE);
            win_log(WIN_LOG_WARN, "device lost: target released");
        } else {
            win_log(WIN_LOG_ERROR, "EndDraw failed: 0x%08lX",
                    (unsigned long)hr);
        }
    }
    if (prof_frame) {
        if (prof_first_frame) {
            prof_first_frame = false;
            win_log(WIN_LOG_INFO, "prof: first frame %.1f ms",
                    win_log_prof_ms(ptc));
        }
        win_log(WIN_LOG_INFO, "prof: frame %.1f ms, rows +%u in %.1f ms",
                win_log_prof_ms(ptc), prof_rows_built, prof_rows_ms);
    }
    return ok;
}

static void d2d_draw(EditRenderer *r, HWND hwnd, const BrdView *view)
{
    (void)hwnd;
    if (!r->rt && !create_device_resources(r)) {
        win_log(WIN_LOG_ERROR, "draw: device resources unavailable");
        return;
    }
    d2d_paint_rows(r, view, true);
}

#ifdef BRED4_RENDER_DIAGNOSTICS
#define PNG_DIM_MAX 16384u

static bool png_dims(uint32_t width, int rows, float line_h,
                     UINT32 *out_w, UINT32 *out_h)
{
    if (!out_w || !out_h || width == 0 || rows <= 0 || !(line_h > 0.0f))
        return false;
    const double h = (double)PAD_TOP_PX + (double)rows * (double)line_h + 2.0;
    if ((double)width > (double)PNG_DIM_MAX || h > (double)PNG_DIM_MAX)
        return false;
    *out_w = width;
    *out_h = (UINT32)h;
    return true;
}

#ifdef BRED4_RENDER_DIAGNOSTICS
bool win_edit_png_dims_debug(uint32_t width, int rows, float line_h,
                             uint32_t *out_w, uint32_t *out_h)
{
    return png_dims(width, rows, line_h, out_w, out_h);
}
#endif

static bool d2d_render_png(EditRenderer *r, const BrdView *view,
                           int first_row, int row_count, const WCHAR *path)
{
    if (!r->rt && !create_device_resources(r)) return false;
    if (first_row < 0 || first_row >= view->doc->line_count) return false;
    if (view_wrap(view)) {
        win_log(WIN_LOG_WARN, "png: wrap mode is not supported");
        return false;
    }
    if (row_count <= 0
        || first_row + row_count > view->doc->line_count)
        row_count = view->doc->line_count - first_row;

    UINT32 width = 0, height = 0;
    if (!png_dims(r->width, row_count, r->line_h, &width, &height)) {
        win_log(WIN_LOG_WARN, "png: %d rows at %.2f px do not fit %u px",
                row_count, (double)r->line_h, (unsigned)PNG_DIM_MAX);
        return false;
    }
    BrdPNGCanvas *png = NULL;
    if (FAILED(brd_png_canvas_create(r->d2d, width, height, &png))) {
        win_log(WIN_LOG_ERROR, "png: canvas create failed");
        return false;
    }
    BrdRenderTarget *target = brd_png_canvas_target(png);
    BrdBrush *bt = NULL, *bb = NULL, *bc = NULL, *bd = NULL, *bg = NULL;
    BrdBrush *bs = NULL, *bx = NULL, *bcb = NULL, *bbr = NULL;
    BrdBrush *be = NULL, *bbe = NULL, *bw = NULL, *bwb = NULL;
    BrdBrush *syn[BRD_LEX_SYNTAX_COUNT] = { 0 };
    bool brushes_ok =
        SUCCEEDED(brd_d2d_target_create_brush(target, rgb(r->theme.text), &bt))
        && SUCCEEDED(brd_d2d_target_create_brush(target, rgb(r->theme.bg), &bb))
        && SUCCEEDED(brd_d2d_target_create_brush(target, rgb(r->theme.caret), &bc))
        && SUCCEEDED(brd_d2d_target_create_brush(target, rgb(r->theme.dim), &bd))
        && SUCCEEDED(brd_d2d_target_create_brush(target, rgb(r->theme.gutter), &bg))
        && SUCCEEDED(brd_d2d_target_create_brush(target, rgb(r->theme.sel), &bs))
        && SUCCEEDED(brd_d2d_target_create_brush(target, rgb(r->theme.xhair), &bx))
        && SUCCEEDED(brd_d2d_target_create_brush(target, rgb(r->theme.caret_block), &bcb))
        && SUCCEEDED(brd_d2d_target_create_brush(target, rgb(r->theme.bracket), &bbr))
        && SUCCEEDED(brd_d2d_target_create_brush(target, rgb(r->theme.error), &be))
        && SUCCEEDED(brd_d2d_target_create_brush(target,
                                                 error_badge_color(r->theme.error),
                                                 &bbe))
        && SUCCEEDED(brd_d2d_target_create_brush(target,
                                                 rgb(r->theme.warn), &bw))
        && SUCCEEDED(brd_d2d_target_create_brush(target,
                                                 warn_badge_color(r->theme.warn),
                                                 &bwb))
        && create_syntax_palette(target, &r->theme, syn);

    bool saved = false;
    if (!brushes_ok) {
        win_log(WIN_LOG_ERROR, "png: brush creation failed");
    } else {
        BrdRenderTarget *rt_save = r->rt;
        BrdBrush *bts = r->brush_text, *bbs = r->brush_bg;
        BrdBrush *bcs = r->brush_caret, *bds = r->brush_dim;
        BrdBrush *bgs = r->brush_gutter;
        BrdBrush *bss = r->brush_sel, *bxs = r->brush_xhair;
        BrdBrush *bcbs = r->brush_caret_blk;
        BrdBrush *bbrs = r->brush_bracket;
        BrdBrush *bes = r->brush_error;
        BrdBrush *bbes = r->brush_error_badge;
        BrdBrush *bws = r->brush_warn;
        BrdBrush *bwbs = r->brush_warn_badge;
        BrdBrush *syn_save[BRD_LEX_SYNTAX_COUNT];
        memcpy(syn_save, r->brush_syntax, sizeof syn_save);
        uint8_t syntax_save = r->syntax_count;
        UINT height_save = r->height;
        r->rt            = target;
        r->brush_text    = bt;
        r->brush_bg      = bb;
        r->brush_caret   = bc;
        r->brush_dim     = bd;
        r->brush_gutter  = bg;
        r->brush_sel     = bs;
        r->brush_xhair   = bx;
        r->brush_caret_blk = bcb;
        r->brush_bracket = bbr;
        r->brush_error = be;
        r->brush_error_badge = bbe;
        r->brush_warn = bw;
        r->brush_warn_badge = bwb;
        memcpy(r->brush_syntax, syn, sizeof syn);
        r->syntax_count  = (uint8_t)BRD_LEX_SYNTAX_COUNT;
        r->height        = height;
        cache_reserve(r, viewport_rows(r) * 2 + 8);
        BrdView v = *view;
        v.v_scroll = first_row;
        bool painted = d2d_paint_rows(r, &v, false);
        r->height = height_save;
        r->rt = rt_save;
        r->brush_text = bts; r->brush_bg = bbs; r->brush_caret  = bcs;
        r->brush_dim  = bds; r->brush_gutter = bgs;
        r->brush_sel  = bss; r->brush_xhair  = bxs;
        r->brush_caret_blk = bcbs;
        r->brush_bracket = bbrs;
        r->brush_error = bes;
        r->brush_error_badge = bbes;
        r->brush_warn = bws;
        r->brush_warn_badge = bwbs;
        memcpy(r->brush_syntax, syn_save, sizeof syn_save);
        r->syntax_count = syntax_save;

        if (!painted) {
            win_log(WIN_LOG_ERROR, "png: frame failed, file not written");
        } else if (SUCCEEDED(brd_png_canvas_save(png, path))) {
            saved = true;
        }
    }

    brd_d2d_brush_release(bt);
    brd_d2d_brush_release(bb);
    brd_d2d_brush_release(bc);
    brd_d2d_brush_release(bd);
    brd_d2d_brush_release(bg);
    brd_d2d_brush_release(bs);
    brd_d2d_brush_release(bx);
    brd_d2d_brush_release(bcb);
    brd_d2d_brush_release(bbr);
    brd_d2d_brush_release(be);
    brd_d2d_brush_release(bbe);
    brd_d2d_brush_release(bw);
    brd_d2d_brush_release(bwb);
    release_syntax_palette(syn);
    brd_png_canvas_release(png);
    return saved;
}

static UINT32 d2d_record_row_glyphs_at(EditRenderer *r, const BrdView *view,
                                       int row, uint32_t first,
                                       uint32_t span, uint32_t margin,
                                       BrdGlyphPos *out, UINT32 max)
{
    RowCache *c = ensure_row_cache_at(r, view, row, first, span, margin,
                                      false, 0, 0);
    if (!c || !out || max == 0) {
        win_log(WIN_LOG_DEBUG, "record row %d: no cache", row);
        return 0;
    }
    if (win_log_get_level() >= WIN_LOG_TRACE)
        win_log(WIN_LOG_TRACE,
                "record row %d: segs=%u spans=%u line_len=%u",
                row, c->seg_count, c->span_count, c->line_len);
    for (UINT32 i = 0; i < max; i++) {
        out[i].valid_left  = -1e6f;
        out[i].valid_right = 1e6f;
    }
    float x0 = origin_x(r, view);
    UINT32 n = 0;
    for (uint32_t s = 0; s < c->seg_count && n < max; s++) {
        RowSegment *seg = &c->segs[s];
        if (seg->cl_count == 0) continue;
        if (!fill_draw_cl(r, c, seg)) continue;
        BrdTextLayout *layout = seg_layout(r, c, seg);
        if (!layout) {
            win_log(WIN_LOG_DEBUG, "record row %d: seg %u no layout", row, s);
            continue;
        }
        n += brd_dw_draw_grid_text_recorded(r->rt, layout, x0,
                                            r->draw_cl, seg->cl_count,
                                            r->cell_w, c->all_simple,
                                            out + n, max - n);
    }
    return n;
}

static UINT32 d2d_record_row_glyphs(EditRenderer *r, const BrdView *view,
                                    int row, BrdGlyphPos *out, UINT32 max)
{
    uint32_t first = view->h_scroll > 0 ? (uint32_t)view->h_scroll : 0;
    return d2d_record_row_glyphs_at(r, view, row, first,
                                    viewport_cells(r, view->doc),
                                    SLICE_MARGIN_CELLS, out, max);
}

static uint32_t d2d_record_diag_runs(EditRenderer *r, const BrdView *view,
                                     int row, BrdDiagRun *out, uint32_t max)
{
    if (!view || !view->doc || !out || max == 0) return 0;
    uint32_t first = view->h_scroll > 0 ? (uint32_t)view->h_scroll : 0;
    RowCache *c = ensure_row_cache_at(r, view, row, first,
                                      viewport_cells(r, view->doc),
                                      SLICE_MARGIN_CELLS, false, 0, 0);
    if (!c) return 0;
    float top_y = PAD_TOP_PX + (float)(row - view->v_scroll) * r->line_h;
    return diag_runs_for_row(r, view, c, row, top_y, out, max);
}

static uint32_t d2d_record_gutter_marks(EditRenderer *r,
                                        const BrdView *view,
                                        BrdGutterMark *out, uint32_t max)
{
    if (!view || !view->doc || !out || max == 0) return 0;
    bool wrap = view_wrap(view);
    int64_t first_v = view->v_scroll;
    int64_t total = wrap ? (int64_t)brd_wrap_total_rows(view->wrap_state)
                         : (int64_t)view->doc->line_count;
    int64_t last_v = first_v + (int64_t)viewport_rows(r);
    if (last_v > total) last_v = total;
    uint32_t got = 0;
    for (int64_t v = first_v; v < last_v && got < max; v++) {
        int row;
        if (wrap) {
            BrdWrapRow wr;
            if (!brd_wrap_visual_to_row(view->wrap_state, view->doc, v, &wr))
                break;
            if (wr.row != 0) continue;
            row = wr.line;
        } else {
            row = (int)v;
        }
        int sev = diag_row_severity(view->doc, row);
        if (sev < 0) continue;
        float top_y = PAD_TOP_PX + (float)(v - first_v) * r->line_h;
        BrdGutterMark *m = &out[got];
        if (!gutter_badge_rect(r, view->doc, row, top_y, &m->x, &m->y,
                               &m->w, &m->h, NULL))
            continue;
        m->row = (UINT32)row;
        m->severity = (UINT8)sev;
        m->pad[0] = m->pad[1] = m->pad[2] = 0;
        got++;
    }
    return got;
}
#endif /* BRED4_RENDER_DIAGNOSTICS */

/* ── cursor primitives ─────────────────────────────────────────────── */

static int d2d_pixel_to_col(EditRenderer *r, const BrdView *view,
                            int row, float client_x, bool *ok)
{
    if (ok) *ok = false;
    RowCache *c = ensure_row_cache(r, view, row);
    if (!c) {
        win_log(WIN_LOG_WARN, "p2c row %d: no cache", row);
        return 0;
    }
    float x = client_x - origin_x(r, view);
    uint32_t col = brd_grid_pixel_to_col(c->spans, c->span_count, x,
                                         c->line_len);
    if (col == 0 && x > 1.0f && c->span_count > 0
        && win_log_get_level() >= WIN_LOG_DEBUG)
        win_log(WIN_LOG_DEBUG,
                "p2c row %d: x=%.1f origin=%.1f last.right=%.1f len=%u",
                row, x, origin_x(r, view),
                c->spans[c->span_count - 1].left
                    + c->spans[c->span_count - 1].width,
                c->line_len);
    if (ok) *ok = true;
    return (int)col;
}

/* Wrap mode: client x -> byte column inside the visual row starting at
 * `first` and spanning `span` cells; `end_byte` is the row's end, so a
 * click past the row content lands there. */
static int d2d_pixel_to_col_slice(EditRenderer *r, const BrdView *view,
                                  int row, uint32_t vrow, uint32_t first,
                                  uint32_t span, uint32_t start_byte,
                                  uint32_t end_byte, float client_x,
                                  bool *ok)
{
    (void)vrow;
    if (ok) *ok = false;
    RowCache *c = ensure_row_cache_at(r, view, row, first, span, 0,
                                      true, first, start_byte);
    if (!c) {
        win_log(WIN_LOG_WARN, "p2c slice row %d: no cache", row);
        return 0;
    }
    float x = client_x - origin_x(r, view);
    uint32_t col = brd_grid_pixel_to_col(c->spans, c->span_count, x, end_byte);
    if (ok) *ok = true;
    return (int)col;
}

static int d2d_col_step(EditRenderer *r, const BrdView *view,
                        int row, int col, int dir)
{
    if (view_wrap(view)) {
        uint32_t cell = view_cell_of_col(view, row, (uint32_t)col);
        /* resolve the row the caret is DISPLAYED on: at a break with END
         * affinity that is the row above (the wrap point is its end), so
         * a left step leaves that row and a right step crosses over */
        BrdWrapAffinity aff = view->caret_affinity == BRD_WRAP_AFFINITY_END
            ? BRD_WRAP_AFFINITY_END : BRD_WRAP_AFFINITY_START;
        uint32_t rrow = brd_wrap_row_of_cell(view->wrap_state, view->doc,
                                             row, cell, aff);
        uint64_t vrow = brd_wrap_line_first_row(view->wrap_state, row) + rrow;
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(view->wrap_state, view->doc,
                                    (int64_t)vrow, &wr))
            return col;
        /* a step left from a continuation row's first cluster belongs to
         * the previous row: the row slice alone cannot see it */
        if (dir < 0 && (uint32_t)col == wr.start_byte && wr.start_cell > 0) {
            BrdDeriv *d = brd_grid_ensure_map(view->doc, row,
                                              wr.start_cell - 1u, 1u);
            uint32_t b = d ? brd_grid_cell_to_byte(d, wr.start_cell - 1u)
                           : UINT32_MAX;
            if (b != UINT32_MAX) return (int)b;
        }
        RowCache *c = wrap_row_cache(r, view, &wr);
        if (!c) return col;
        return (int)brd_grid_col_step(c->spans, c->span_count,
                                      wr.end_byte, (uint32_t)col, dir);
    }
    RowCache *c = ensure_row_cache(r, view, row);
    if (!c) return col;
    if (dir < 0 && (uint32_t)col >= c->line_len && c->span_count > 0) {
        /* col >= line_len: for a windowed map the drawn spans' last
         * cluster is the window edge, not the true line end; the
         * previous boundary is the cluster holding the last cell, so
         * anchor the map window at the line end */
        if (c->covers_end)
            return (int)c->spans[c->span_count - 1].byte_off;
        if (c->line_cells > 0) {
            uint32_t span  = c->span_cells;
            uint32_t first = c->line_cells > span ? c->line_cells - span : 0;
            BrdDeriv *d = brd_grid_ensure_map(view->doc, row, first, span);
            uint32_t b = d ? brd_grid_cell_to_byte(d, c->line_cells - 1)
                           : UINT32_MAX;
            if (b != UINT32_MAX) return (int)b;
        }
        return 0;
    }
    return (int)brd_grid_col_step(c->spans, c->span_count, c->line_len,
                                  (uint32_t)col, dir);
}

static float d2d_col_to_x(EditRenderer *r, const BrdView *view,
                          int row, int col, bool *ok)
{
    if (ok) *ok = false;
    if (row >= view->doc->line_count) {
        win_log(WIN_LOG_WARN, "c2x row %d out of range", row);
        return origin_x(r, view);   /* defensive: rows are clamped upstream */
    }
    if (view_wrap(view)) {
        uint32_t cell = view_cell_of_col(view, row, (uint32_t)col);
        uint32_t rrow = brd_wrap_row_of_cell(view->wrap_state, view->doc,
                                             row, cell,
                                             BRD_WRAP_AFFINITY_START);
        uint64_t vrow = brd_wrap_line_first_row(view->wrap_state, row) + rrow;
        BrdWrapRow wr;
        if (!brd_wrap_visual_to_row(view->wrap_state, view->doc,
                                    (int64_t)vrow, &wr)) {
            win_log(WIN_LOG_WARN, "c2x row %d: no visual row", row);
            return origin_x(r, view);
        }
        RowCache *c = wrap_row_cache(r, view, &wr);
        if (!c) {
            win_log(WIN_LOG_WARN, "c2x row %d: no cache", row);
            return origin_x(r, view);
        }
        if (ok) *ok = true;
        return origin_x(r, view)
             + row_col_x(r, view, row, c, (uint32_t)col);
    }
    RowCache *c = ensure_row_cache(r, view, row);
    if (!c) {
        win_log(WIN_LOG_WARN, "c2x row %d: no cache", row);
        return origin_x(r, view);
    }
    if (ok) *ok = true;
    return origin_x(r, view) + row_col_x(r, view, row, c, (uint32_t)col);
}

#ifdef BRED4_RENDER_DIAGNOSTICS
static uint32_t d2d_record_frame_fills(EditRenderer *r, const BrdView *view,
                                       BrdFillRect *out, uint32_t max)
{
    return compute_fills(r, view, out, max, NULL, true);
}

static uint32_t d2d_record_frame_fills_auto(EditRenderer *r, const BrdView *view,
                                            uint32_t *dropped)
{
    if (!r) {
        if (dropped) *dropped = 0;
        return 0;
    }
    const uint32_t need = frame_fills_need(r, view);
    uint32_t local = 0;
    if (!grow((void **)&r->fills, &r->fills_cap, need, sizeof *r->fills)) {
        if (dropped) *dropped = need;
        return 0;
    }
    const uint32_t n = compute_fills(r, view, r->fills, r->fills_cap, &local,
                                     true);
    if (dropped) *dropped = local;
    return n;
}

static void d2d_cache_stats(EditRenderer *r, uint32_t *hits, uint32_t *misses,
                            uint32_t *evictions, uint32_t *capacity,
                            uint32_t *used)
{
    *hits      = r ? r->cache_hits : 0;
    *misses    = r ? r->cache_misses : 0;
    *evictions = r ? r->cache_evictions : 0;
    *capacity  = r ? r->row_cap : 0;
    *used      = r ? r->row_used : 0;
}

static void d2d_cache_stats_reset(EditRenderer *r)
{
    if (!r) return;
    r->cache_hits = r->cache_misses = r->cache_evictions = 0;
}

static uint32_t d2d_debug_slice_overflows(EditRenderer *r)
{
    return r ? r->slice_overflows : 0;
}

static void d2d_debug_slice_overflows_reset(EditRenderer *r)
{
    if (r) r->slice_overflows = 0;
}

static void d2d_debug_fail_fill_draw(EditRenderer *r, int from)
{
    if (!r) return;
    r->fill_fail_from = from;
    r->fill_calls = 0;
}
#endif

/* ── vtable plumbing ───────────────────────────────────────────────── */

static void d2d_destroy(EditRenderer *r)
{
    if (!r) return;
    release_device_resources(r);
    if (r->cache) {
        for (uint32_t i = 0; i < r->row_cap; i++) {
            RowCache *c = &r->cache[i];
            row_cache_release_layouts(c);
            free(c->spans);
            free(c->slice_cl);
            free(c->u16);
            free(c->segs);
        }
        free(r->cache);
        r->cache = NULL;
    }
    for (int i = 0; i < FONT_COUNT; i++)
        brd_dw_text_format_release(r->fmt[i]);
    brd_dw_render_params_release(r->rp);
    brd_dw_factory_release(r->dw);
    brd_d2d_factory_release(r->d2d);
    free(r->fills);
    free(r->find_matches);
    free(r->find_vis);
    free(r->draw_cl);
    free(r);
}

static EditRenderer *d2d_create(HWND hwnd, UINT dpi)
{
    LARGE_INTEGER ptc;
    QueryPerformanceCounter(&ptc);
    EditRenderer *r = (EditRenderer *)calloc(1, sizeof(EditRenderer));
    if (!r) return NULL;
    r->hwnd = hwnd;
    r->dpi  = dpi;
    r->caretclip_row = INT32_MIN;
    r->show_gutter = true;
    r->scan_mark = -1.0f;
    r->lru_head = r->lru_tail = CACHE_NONE;
    win_theme_init(&r->theme, WIN_THEME_LIGHT);
#ifdef BRED4_RENDER_DIAGNOSTICS
    r->fill_fail_from = -1;
#endif

    if (FAILED(brd_d2d_factory_create(&r->d2d))
        || FAILED(brd_dw_factory_create(&r->dw)))
        goto fail;
    r->rp = brd_dw_build_render_params(r->dw);

    RECT rc;
    GetClientRect(hwnd, &rc);
    r->width  = (UINT)rc.right;
    r->height = (UINT)rc.bottom;
    /* The target comes first: its color capability decides which emoji
     * font the slot picks. */
    r->color_glyphs = false;
    if (!create_device_resources(r))
        goto fail;

    pick_font_families(r);
    r->font_pt = FONT_PT;
    r->font_px = r->font_pt * (float)dpi / 72.0f;
    rebuild_fonts(r);
    if (!r->fmt[FONT_BASE] || r->cell_w <= 0.0f)
        goto fail;

    cache_reserve(r, viewport_rows(r) * 2 + 8);
    if (win_log_prof())
        win_log(WIN_LOG_INFO, "prof: d2d_create %.1f ms",
                win_log_prof_ms(ptc));
    return r;

fail:
    d2d_destroy(r);
    return NULL;
}

static void d2d_resize(EditRenderer *r, UINT width, UINT height)
{
    r->width  = width;
    r->height = height;
    if (r->rt) {
        HRESULT hr = brd_d2d_target_resize(r->rt, width, height);
        if (FAILED(hr)) {
            /* Any failure after the buffers were released leaves the
             * target half-dead: drop it so the next paint recreates a
             * full one instead of presenting an invalid context. */
            if (brd_d2d_hresult_is_recreate(hr)) {
                win_log(WIN_LOG_WARN, "device lost: resize");
            } else {
                win_log(WIN_LOG_WARN,
                        "resize failed: hr=0x%08lX; recreating the target",
                        (unsigned long)hr);
            }
            release_device_resources(r);
            InvalidateRect(r->hwnd, NULL, FALSE);
        } else {
            UINT32 tw = 0, th = 0;
            brd_d2d_target_size(r->rt, &tw, &th);
            if (tw && th) {
                r->width = tw;
                r->height = th;
            }
        }
    }
    cache_clear(r);
    cache_reserve(r, viewport_rows(r) * 2 + 8);
}

static void d2d_set_dpi(EditRenderer *r, UINT dpi)
{
    if (r->dpi == dpi) return;
    r->dpi     = dpi;
    r->font_px = r->font_pt * (float)dpi / 72.0f;
    rebuild_fonts(r);
    win_log(WIN_LOG_INFO, "dpi changed: %u, font %.1f px, cell %.3f",
            dpi, r->font_px, r->cell_w);
}

static void d2d_apply_font_pt(EditRenderer *r, float pt)
{
    if (!r) return;
    if (pt < 6.0f)  pt = 6.0f;
    if (pt > 72.0f) pt = 72.0f;
    if (pt == r->font_pt) return;
    r->font_pt = pt;
    r->font_px = pt * (float)r->dpi / 72.0f;
    rebuild_fonts(r);
    win_log(WIN_LOG_INFO, "zoom: %.0f pt, cell %.3f px, line %.3f px",
            pt, r->cell_w, r->line_h);
}

static void d2d_set_zoom(EditRenderer *r, int delta_pt)
{
    if (!r || delta_pt == 0) return;
    d2d_apply_font_pt(r, r->font_pt + (float)delta_pt);
}

static void d2d_set_font_pt(EditRenderer *r, int pt)
{
    d2d_apply_font_pt(r, (float)pt);
}

static void d2d_set_gutter(EditRenderer *r, bool on)
{
    if (r) r->show_gutter = on;
}

static void d2d_set_scan_mark(EditRenderer *r, float progress)
{
    if (!r) return;
    r->scan_mark = progress < 0.0f ? -1.0f
                 : progress > 1.0f ? 1.0f : progress;
}

static void d2d_get_geometry(EditRenderer *r, const BrdDoc *doc,
                             float *out_cw, float *out_ch,
                             float *out_pad_left, float *out_pad_top,
                             float *out_pad_right)
{
    *out_cw       = r ? r->cell_w  : 8.0f;
    *out_ch       = r ? r->line_h : 16.0f;
    *out_pad_left = r ? left_inset(r, doc) : PAD_LEFT_PX;
    *out_pad_top  = PAD_TOP_PX;
    *out_pad_right = r ? PAD_RIGHT_CELLS * r->cell_w : 16.0f;
}

static float d2d_gutter_width(EditRenderer *r, const BrdDoc *doc)
{
    return r ? gutter_draw_w(r, doc) : 0.0f;
}

static void d2d_set_find_matches(EditRenderer *r, BrdFindMatch *matches,
                                 int32_t count, const BrdFindMatch *current)
{
    if (!r) { free(matches); return; }
    bool mine = matches == r->find_matches;
    if (matches && count <= 0) {
        if (mine) r->find_matches = NULL;
        free(matches);
        matches = NULL;
        mine = false;
        count = 0;
    }
    if (!mine) {
        free(r->find_matches);
        r->find_matches = matches;
    }
    r->find_count = matches ? count : 0;
    r->find_current_valid = current != NULL;
    if (current) r->find_current = *current;
    if (r->hwnd) InvalidateRect(r->hwnd, NULL, FALSE);
}

static const EditRendererVtbl k_vtbl = {
    .create                      = d2d_create,
    .destroy                     = d2d_destroy,
    .resize                      = d2d_resize,
    .set_dpi                     = d2d_set_dpi,
    .set_zoom                    = d2d_set_zoom,
    .set_font_pt                 = d2d_set_font_pt,
    .set_gutter                  = d2d_set_gutter,
    .set_scan_mark               = d2d_set_scan_mark,
    .set_theme                   = d2d_set_theme,
    .set_find_matches            = d2d_set_find_matches,
    .draw                        = d2d_draw,
    .get_geometry                = d2d_get_geometry,
    .gutter_width                = d2d_gutter_width,
    .pixel_to_col                = d2d_pixel_to_col,
    .pixel_to_col_slice          = d2d_pixel_to_col_slice,
    .col_step                    = d2d_col_step,
    .col_to_x                    = d2d_col_to_x,
#ifdef BRED4_RENDER_DIAGNOSTICS
    .record_row_glyphs           = d2d_record_row_glyphs,
    .record_row_glyphs_at        = d2d_record_row_glyphs_at,
    .record_diag_runs            = d2d_record_diag_runs,
    .record_gutter_marks         = d2d_record_gutter_marks,
    .render_png                  = d2d_render_png,
    .debug_slice_overflows       = d2d_debug_slice_overflows,
    .debug_slice_overflows_reset = d2d_debug_slice_overflows_reset,
    .debug_fail_fill_draw        = d2d_debug_fail_fill_draw,
    .record_frame_fills          = d2d_record_frame_fills,
    .record_frame_fills_auto     = d2d_record_frame_fills_auto,
    .debug_cache_stats           = d2d_cache_stats,
    .debug_cache_stats_reset     = d2d_cache_stats_reset,
#endif
    .invalidate_rows             = d2d_invalidate_rows,
};

const EditRendererVtbl *win_edit_renderer_d2d(void)
{
    return &k_vtbl;
}