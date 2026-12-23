#include "tty_prompt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/brd_grid.h"
#include "core/brd_oom.h"
#include "core/brd_sesc.h"
#include "core/brd_search.h"
#include "core/brd_word.h"

#include "platform/tty/tty_app.h"
#include "platform/tty/tty_file_io.h"
#include "platform/tty/tty_keys.h"
#include "platform/tty/tty_print.h"
#include "platform/tty/tty_render.h"

/*
 * The minibuf lives in the statusline row; the candidate panel floats
 * above it. Candidates are full buffer-replacement strings: the matching
 * directory entries (prefixed with the typed directory, "~" kept as
 * typed) and the MRU paths. The first Tab extends the input to the LCP
 * of the directory candidates (or splices the first MRU candidate when
 * the directory has no match); the next Tabs cycle the list; any edit
 * clears it.
 */

#define TTY_MB_PANEL_ROWS 8

static const char *kind_label(BrdTtyApp *a)
{
    switch (a->mb.kind) {
    case TTY_MB_OPEN:    return "Open: ";
    case TTY_MB_SAVE_AS: return "Save As: ";
    case TTY_MB_GOTO:    return "Go to line: ";
    case TTY_MB_FIND:    return "Find: ";
    case TTY_MB_REPLACE: return a->mb.phase2 ? "Replace with: " : "Replace: ";
    case TTY_MB_PRINT:       return "Printer [default]: ";
    case TTY_MB_PRINT_PAGES: return "Pages [All]: ";
    case TTY_MB_PRINT_FILE:  return "Print to PDF: ";
    default:                 return "";
    }
}

uint32_t tty_prompt_lcp(const char *const *names, int count, char *out,
                        uint32_t cap)
{
    if (count <= 0 || !names || !names[0]) return 0;
    uint32_t n = 0;
    for (;; n++) {
        char c = names[0][n];
        if (!c) break;
        bool all = true;
        for (int i = 1; i < count; i++) {
            if (names[i][n] != c) {
                all = false;
                break;
            }
        }
        if (!all) break;
    }
    if (n > cap) n = cap;
    if (n) memcpy(out, names[0], n);
    return n;
}

/* ── widget state ───────────────────────────────────────────────────── */

static void mb_clear_candidates(TtyMinibuf *mb)
{
    for (int i = 0; i < mb->name_count; i++) free(mb->names[i]);
    free(mb->names);
    mb->names = NULL;
    mb->name_count = 0;
    mb->name_sel = 0;
}

static void mb_hist_reset(TtyMinibuf *mb)
{
    mb->hist_active = false;
    mb->hist_dir = false;
    mb->hist_sel = 0;
    mb->hist_count = 0;
    mb->hist_prefix[0] = 0;
    mb->hist_saved_len = 0;
}

static void mb_field(BrdTtyApp *a, const char *text)
{
    TtyMinibuf *mb = &a->mb;
    uint32_t n = (uint32_t)strlen(text);
    if (n >= sizeof mb->buf) n = (uint32_t)sizeof mb->buf - 1;
    memcpy(mb->buf, text, n);
    mb->buf[n] = 0;
    mb->len = n;
    mb->cur = n;
}

void tty_minibuf_begin(BrdTtyApp *a, TtyMinibufKind kind,
                       const char *prefill)
{
    TtyMinibuf *mb = &a->mb;
    mb_clear_candidates(mb);
    memset(mb, 0, sizeof *mb);
    mb->kind = kind;
    mb->len = (uint32_t)strlen(prefill);
    if (mb->len >= sizeof mb->buf) mb->len = (uint32_t)sizeof mb->buf - 1;
    memcpy(mb->buf, prefill, mb->len);
    mb->buf[mb->len] = 0;
    mb->cur = mb->len;
    a->mode = TTY_MODE_PROMPT;
    a->needs_paint = true;
}

void tty_minibuf_close(BrdTtyApp *a)
{
    mb_clear_candidates(&a->mb);
    memset(&a->mb, 0, sizeof a->mb);
    a->confirm_save_as = false;
    a->mode = TTY_MODE_NONE;
    a->needs_paint = true;
}

void tty_minibuf_open_flow(BrdTtyApp *a)
{
    a->confirm_goal = TTY_CONFIRM_OPEN;
    if (tty_session_dirty(a)) {
        a->mode = TTY_MODE_CONFIRM;
        a->needs_paint = true;
        return;
    }
    tty_minibuf_begin(a, TTY_MB_OPEN, "");
}

/* Escape-free internal text is valid external UTF-8: a selection or word
 * with byte escapes is skipped rather than searched as U+FFFD. */
static bool mb_prefill_copy(const uint8_t *p, uint32_t len, char *out,
                            uint32_t cap)
{
    if (len == 0 || cap < 2) return false;
    BrdTextAudit audit;
    if (!brd_sesc_audit(p, len, &audit) || audit.escapes) return false;
    uint32_t n = len < cap - 1 ? len : cap - 1;
    while (n > 0 && n < len && (p[n] & 0xC0u) == 0x80u) n--;
    memcpy(out, p, n);
    out[n] = 0;
    return n > 0;
}

/* Single-line selection → the word under the caret → the last query. */
static void find_prefill(BrdTtyApp *a, char *out, uint32_t cap)
{
    out[0] = 0;
    BrdDoc *doc = a->sess.doc;
    if (!doc) return;
    BrdView *v = &a->edit[a->pane].view;
    int row = v->caret_row;
    if (row < 0) row = 0;
    if (row >= doc->line_count) row = doc->line_count - 1;
    uint32_t from = 0, to = 0;
    if (v->has_selection && v->sel_mode == BRD_SEL_STREAM
        && v->sel_row0 == v->sel_row1 && v->sel_col1 > v->sel_col0) {
        row = v->sel_row0;
        from = (uint32_t)v->sel_col0;
        to = (uint32_t)v->sel_col1;
    } else {
        BrdLineBytes lb = brd_doc_line_bytes(doc, row);
        uint32_t col = v->caret_col < 0 ? 0 : (uint32_t)v->caret_col;
        brd_word_expand(lb.ptr, lb.len, col, &from, &to);
    }
    if (to > from) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, row);
        if (to > lb.len) to = lb.len;
        if (mb_prefill_copy(lb.ptr + from, to - from, out, cap)) return;
    }
    if (a->find_len) {
        uint32_t n = a->find_len < cap - 1 ? a->find_len : cap - 1;
        memcpy(out, a->find_query, n);
        out[n] = 0;
    }
}

void tty_minibuf_search_begin(BrdTtyApp *a, TtyMinibufKind kind)
{
    char prefill[sizeof a->mb.buf];
    a->find_info[0] = 0;
    find_prefill(a, prefill, sizeof prefill);
    tty_minibuf_begin(a, kind, prefill);
}

/* ── editing ────────────────────────────────────────────────────────── */

/* The field the caret edits: the query, or the replacement in phase 2. */
static void mb_active(BrdTtyApp *a, char **buf, uint32_t **len, uint32_t **cur)
{
    if (a->mb.phase2) {
        *buf = a->mb.rbuf;
        *len = &a->mb.rlen;
        *cur = &a->mb.rcur;
        return;
    }
    *buf = a->mb.buf;
    *len = &a->mb.len;
    *cur = &a->mb.cur;
}

static void mb_insert(BrdTtyApp *a, const uint8_t *bytes, uint32_t len)
{
    char *buf;
    uint32_t *plen, *pcur;
    mb_active(a, &buf, &plen, &pcur);
    uint32_t room = (uint32_t)sizeof a->mb.buf - 1 - *plen;
    if (len > room) len = room;
    if (!len) return;
    /* The minibuffer is single-line: a pasted line break or another
     * control byte has no meaning here (and a '\n' inside a search
     * pattern would turn it multi-line). Tab stays: it is text. */
    uint8_t clean[sizeof a->mb.buf];
    uint32_t n = 0;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t b = bytes[i];
        if ((b < 0x20 && b != '\t') || b == 0x7F) continue;
        clean[n++] = b;
    }
    if (!n) return;
    memmove(buf + *pcur + n, buf + *pcur, *plen - *pcur + 1);
    memcpy(buf + *pcur, clean, n);
    *pcur += n;
    *plen += n;
    a->mb.edited = true;
    mb_hist_reset(&a->mb);
    mb_clear_candidates(&a->mb);
}

static void mb_delete(BrdTtyApp *a, bool fwd)
{
    char *buf;
    uint32_t *plen, *pcur;
    mb_active(a, &buf, &plen, &pcur);
    if (!fwd) {
        if (!*pcur) return;
        uint32_t start = *pcur - 1;
        while (start > 0 && (buf[start] & 0xC0) == 0x80) start--;
        memmove(buf + start, buf + *pcur, *plen - *pcur + 1);
        *plen -= *pcur - start;
        *pcur = start;
    } else {
        if (*pcur >= *plen) return;
        uint32_t end = *pcur + 1;
        while (end < *plen && (buf[end] & 0xC0) == 0x80) end++;
        memmove(buf + *pcur, buf + end, *plen - end + 1);
        *plen -= end - *pcur;
    }
    a->mb.edited = true;
    mb_hist_reset(&a->mb);
    mb_clear_candidates(&a->mb);
}

static void mb_move(BrdTtyApp *a, bool fwd)
{
    char *buf;
    uint32_t *plen, *pcur;
    mb_active(a, &buf, &plen, &pcur);
    if (!fwd) {
        if (!*pcur) return;
        (*pcur)--;
        while (*pcur > 0 && (buf[*pcur] & 0xC0) == 0x80) (*pcur)--;
    } else {
        if (*pcur >= *plen) return;
        (*pcur)++;
        while (*pcur < *plen && (buf[*pcur] & 0xC0) == 0x80) (*pcur)++;
    }
}

void tty_minibuf_paste(BrdTtyApp *a, const uint8_t *bytes, uint32_t len)
{
    mb_insert(a, bytes, len);
    a->needs_paint = true;
}

/* ── completion ─────────────────────────────────────────────────────── */

/* The replacement text for the last segment: everything after the last
 * '/' (the candidates splice over it). */
static uint32_t mb_segment(const TtyMinibuf *mb, uint32_t *out_start)
{
    uint32_t start = 0;
    for (uint32_t i = 0; i < mb->len; i++)
        if (mb->buf[i] == '/') start = i + 1;
    *out_start = start;
    return mb->len - start;
}

static bool seg_match(const char *name, const char *seg, uint32_t seg_len)
{
    return strlen(name) >= seg_len && strncmp(name, seg, seg_len) == 0;
}

static void mb_splice(BrdTtyApp *a, const char *cand)
{
    TtyMinibuf *mb = &a->mb;
    uint32_t n = (uint32_t)strlen(cand);
    if (n >= sizeof mb->buf) n = (uint32_t)sizeof mb->buf - 1;
    memcpy(mb->buf, cand, n);
    mb->buf[n] = 0;
    mb->len = n;
    mb->cur = n;
    mb->edited = true;
    mb_hist_reset(mb);
}

static char *mb_dup(const char *s, uint32_t n)
{
    char *copy = (char *)malloc((size_t)n + 1);
    if (copy) {
        memcpy(copy, s, n);
        copy[n] = 0;
    }
    return copy;
}

static void mb_load_candidates(BrdTtyApp *a)
{
    TtyMinibuf *mb = &a->mb;
    char dir[4096], exp[4096];
    uint32_t seg_start = 0;
    uint32_t seg_len = mb_segment(mb, &seg_start);
    memcpy(dir, mb->buf, seg_start);
    dir[seg_start] = 0;
    const char *real_dir = dir;
    if (dir[0] == '~' && tty_file_expand_path(dir, exp, sizeof exp))
        real_dir = exp;

    char **names = NULL;
    int count = 0;
    bool listed = real_dir[0] && tty_file_list_dir(real_dir, &names, &count);
    uint32_t cap = (uint32_t)count + (uint32_t)a->mru.count + 1;
    char **cand = (char **)malloc((size_t)cap * sizeof *cand);
    if (!cand) {
        if (listed) tty_file_list_free(names, count);
        return;
    }
    int n = 0, dir_n = 0;
    if (listed) {
        for (int i = 0; i < count; i++) {
            size_t nl = strlen(names[i]);
            if (!seg_match(names[i], mb->buf + seg_start, seg_len)) continue;
            char probe[4200];
            int pn = snprintf(probe, sizeof probe, "%s%s", real_dir,
                              names[i]);
            size_t extra = pn > 0 && (size_t)pn < sizeof probe
                               && tty_file_is_dir(probe) ? 1 : 0;
            char *full = mb_dup(mb->buf, seg_start);
            char *grown = full
                ? (char *)realloc(full, seg_start + nl + extra + 1)
                : NULL;
            if (!grown) {
                free(full);
                break;
            }
            memcpy(grown + seg_start, names[i], nl + 1);
            if (extra) {
                grown[seg_start + nl] = '/';
                grown[seg_start + nl + 1] = 0;
            }
            cand[n++] = grown;
        }
        tty_file_list_free(names, count);
        dir_n = n;
    }
    /* MRU hints: an empty segment offers the recent paths, otherwise
     * the basename must match the typed segment */
    for (size_t m = 0; m < a->mru.count; m++) {
        const char *p = a->mru.items[m].path;
        const char *base = strrchr(p, '/');
        base = base ? base + 1 : p;
        if (seg_len && !seg_match(base, mb->buf + seg_start, seg_len))
            continue;
        char *full = mb_dup(p, (uint32_t)strlen(p));
        if (!full) break;
        cand[n++] = full;
    }
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n;) {
            if (strcmp(cand[i], cand[j]) == 0) {
                free(cand[j]);
                cand[j] = cand[--n];
            } else {
                j++;
            }
        }
    if (!n) {
        free(cand);
        return;
    }
    if (dir_n > 1) {
        /* extend the segment to the common prefix of the dir candidates */
        char lcp[4096];
        uint32_t llen = tty_prompt_lcp((const char *const *)cand, dir_n,
                                       lcp, sizeof lcp);
        if (llen > seg_start && llen < sizeof mb->buf) {
            memcpy(mb->buf + seg_start, lcp + seg_start, llen - seg_start);
            mb->len = llen;
            mb->cur = llen;
            mb->buf[mb->len] = 0;
            mb->edited = true;
            mb_hist_reset(mb);
        }
    } else {
        mb_splice(a, cand[0]);
    }
    mb->names = cand;
    mb->name_count = n;
    mb->name_sel = 0;
}

static void mb_completion(BrdTtyApp *a, bool back)
{
    if (a->mb.phase2) return;   /* completion applies to the query only */
    if (a->mb.kind != TTY_MB_OPEN && a->mb.kind != TTY_MB_SAVE_AS
        && a->mb.kind != TTY_MB_PRINT_FILE)
        return;                 /* printer names and page ranges are not paths */
    TtyMinibuf *mb = &a->mb;
    if (mb->names) {
        int n = mb->name_count;
        mb->name_sel = back ? (mb->name_sel <= 0 ? n - 1 : mb->name_sel - 1)
                            : (mb->name_sel + 1) % n;
        mb_splice(a, mb->names[mb->name_sel]);
        return;
    }
    mb_load_candidates(a);
}

/* ── find (F3 / the FIND prompt) ────────────────────────────────────── */

static void hist_push(BrdHistEntry *list, int *count, const char *text,
                      uint32_t len)
{
    if (len >= BRD_HIST_TEXT_MAX) len = BRD_HIST_TEXT_MAX - 1;
    if (*count && list[0].len == len
        && memcmp(list[0].text, text, len) == 0)
        return;
    BrdHistEntry e;
    memset(&e, 0, sizeof e);
    e.len = (uint16_t)len;
    memcpy(e.text, text, len);
    int n = *count < BRD_HIST_CAP ? *count + 1 : BRD_HIST_CAP;
    memmove(&list[1], &list[0], (size_t)(n - 1) * sizeof e);
    list[0] = e;
    *count = n;
}

static void find_push_history(BrdTtyApp *a, const char *text, uint32_t len)
{
    hist_push(a->prefs.find, &a->prefs.find_count, text, len);
}

static void find_range_clear(BrdTtyApp *a)
{
    memset(&a->find_range, 0, sizeof a->find_range);
    a->find_range_ver = 0;
}

/* A snapshot is invalid as soon as the document changes: byte columns no
 * longer anchor after an edit or a doc swap. */
static bool find_range_valid(BrdTtyApp *a)
{
    if (!a->find_range.active) return false;
    if (a->find_range_ver == a->sess.doc->content_version) return true;
    find_range_clear(a);
    return false;
}

static bool find_range_capture(BrdTtyApp *a)
{
    BrdView *v = &a->edit[a->pane].view;
    if (!v->has_selection) {
        snprintf(a->msg, sizeof a->msg, "no selection to search in");
        return false;
    }
    if (v->sel_mode != BRD_SEL_STREAM) {
        snprintf(a->msg, sizeof a->msg, "block selection: search all");
        return false;
    }
    if (v->sel_row0 > v->sel_row1
        || (v->sel_row0 == v->sel_row1 && v->sel_col0 >= v->sel_col1)) {
        snprintf(a->msg, sizeof a->msg, "empty selection");
        return false;
    }
    a->find_range.active = true;
    a->find_range.row0 = v->sel_row0;
    a->find_range.col0 = (uint32_t)v->sel_col0;
    a->find_range.row1 = v->sel_row1;
    a->find_range.col1 = (uint32_t)v->sel_col1;
    a->find_range_ver = a->sess.doc->content_version;
    return true;
}

/* The prompt holds the panel convention ("\n", "\\"); the core wants the
 * decoded pattern. The caller frees the returned buffer. */
static uint8_t *find_query_build(BrdTtyApp *a, BrdFindQuery *q)
{
    memset(q, 0, sizeof *q);
    q->flags = a->prefs.flags
               & (uint32_t)(BRD_FIND_MATCH_CASE | BRD_FIND_WHOLE_WORD);
    size_t n = 0;
    uint8_t *p = brd_sesc_unescape_ui((const uint8_t *)a->find_query,
                                      a->find_len, &n);
    if (!p) {
        snprintf(a->msg, sizeof a->msg, "invalid search pattern");
        a->needs_paint = true;
        return NULL;
    }
    q->bytes = p;
    q->len = (uint32_t)n;
    if (find_range_valid(a)) q->range = a->find_range;
    return p;
}

void tty_minibuf_find_again(BrdTtyApp *a, bool backward)
{
    BrdDoc *doc = a->sess.doc;
    if (!a->find_len) {
        snprintf(a->msg, sizeof a->msg, "no search pattern");
        a->needs_paint = true;
        return;
    }
    BrdFindQuery q;
    uint8_t *pat = find_query_build(a, &q);
    if (!pat) return;
    BrdFindMatch hit;
    BrdFindStats stats;
    int from_row = a->edit[a->pane].view.caret_row;
    uint32_t from_col = (uint32_t)a->edit[a->pane].view.caret_col;
    if (backward && a->edit[a->pane].view.has_selection
        && a->edit[a->pane].view.sel_mode == BRD_SEL_STREAM) {
        /* base = the current match's start, so it excludes itself */
        from_row = a->edit[a->pane].anchor_row;
        from_col = (uint32_t)a->edit[a->pane].anchor_col;
    }
    bool ok = brd_find_search(doc, &q, from_row, from_col, backward, &hit,
                              &stats);
    if (!ok && (a->prefs.flags & BRD_FIND_PREF_WRAP))
        ok = backward
            ? brd_find_search(doc, &q, doc->line_count - 1,
                              brd_doc_line_len(doc, doc->line_count - 1),
                              true, &hit, &stats)
            : brd_find_search(doc, &q, 0, 0, false, &hit, &stats);
    free(pat);
    if (!ok) {
        snprintf(a->msg, sizeof a->msg, "not found: %.*s",
                 (int)a->find_len, a->find_query);
        a->needs_paint = true;
        return;
    }
    brd_view_clear_selection(&a->edit[a->pane].view);
    a->edit[a->pane].anchor_row   = hit.row;
    a->edit[a->pane].anchor_col   = (int)hit.col;
    a->edit[a->pane].banchor_row  = hit.row;
    a->edit[a->pane].banchor_cell = (int32_t)brd_grid_cell_of_col(doc, hit.row,
                                                         hit.col);
    brd_edit_set_caret(&a->edit[a->pane], hit.end_row, (int)hit.end_col, true);
    brd_view_set_stream(&a->edit[a->pane].view, hit.row, (int)hit.col,
                        a->edit[a->pane].view.caret_row, a->edit[a->pane].view.caret_col);
    brd_edit_finish_caret(&a->edit[a->pane], &a->vp_reveal[a->pane],
                          a->now_us);
    snprintf(a->find_info, sizeof a->find_info, "match %d of %d", stats.rank,
             stats.total);
}

/* ── live find highlights ───────────────────────────────────────────── */

#define TTY_FIND_HL_CAP   20000
#define TTY_FIND_LIVE_US  80000        /* input debounce */
#define TTY_FIND_LIVE_MAX (8u * 1024u * 1024u)

static void live_clear(BrdTtyApp *a)
{
    free(a->find_hl);
    a->find_hl = NULL;
    a->find_hl_count = 0;
    a->find_hl_current = -1;
    a->find_hl_sig = 0;
    a->find_hl_pending = false;
}

static uint64_t live_sig(BrdTtyApp *a, uint32_t flags)
{
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint32_t i = 0; i < a->mb.len; i++) {
        h ^= (uint8_t)a->mb.buf[i];
        h *= 0x100000001b3ull;
    }
    h ^= flags;
    h *= 0x100000001b3ull;
    h ^= a->sess.doc->content_version;
    h *= 0x100000001b3ull;
    return h;
}

/* Rebuild the match cache after the debounce; the first match at or after
 * the caret is the one Enter would jump to. */
void tty_find_live_tick(BrdTtyApp *a)
{
    bool active = a->mode == TTY_MODE_PROMPT && a->mb.len > 0
               && !a->mb.phase2
               && (a->mb.kind == TTY_MB_FIND || a->mb.kind == TTY_MB_REPLACE)
               && (a->prefs.flags & BRD_FIND_PREF_LIVE)
               && a->sess.doc
               && brd_doc_text_bytes(a->sess.doc) <= TTY_FIND_LIVE_MAX;
    if (!active) {
        if (a->find_hl || a->find_hl_count) {
            live_clear(a);
            a->needs_paint = true;
        }
        return;
    }

    uint32_t flags = a->prefs.flags
                     & (uint32_t)(BRD_FIND_MATCH_CASE | BRD_FIND_WHOLE_WORD);
    uint64_t sig = live_sig(a, flags);
    if (sig != a->find_hl_sig) {
        a->find_hl_sig = sig;
        a->find_hl_due_us = a->now_us + TTY_FIND_LIVE_US;
        a->find_hl_pending = true;
        return;
    }
    if (!a->find_hl_pending || a->now_us < a->find_hl_due_us) return;
    a->find_hl_pending = false;

    size_t qlen = 0;
    uint8_t *qbytes = brd_sesc_unescape_ui((const uint8_t *)a->mb.buf,
                                           a->mb.len, &qlen);
    if (!qbytes) {
        live_clear(a);
        return;
    }
    BrdFindQuery q = { 0 };
    q.flags = flags;
    q.bytes = qbytes;
    q.len   = (uint32_t)qlen;
    if (find_range_valid(a)) q.range = a->find_range;
    BrdFindMatch *all = NULL;
    int32_t count = 0, total = 0;
    bool ok = qlen > 0
           && brd_find_collect_capped(a->sess.doc, &q, TTY_FIND_HL_CAP,
                                      &all, &count, &total);
    (void)total;
    free(qbytes);
    if (!ok) {
        live_clear(a);
        a->needs_paint = true;
        return;
    }

    free(a->find_hl);
    a->find_hl = all;
    a->find_hl_count = count;

    int32_t cur = -1;
    const BrdView *v = &a->edit[a->pane].view;
    int32_t row = v->caret_row;
    uint32_t col = v->caret_col < 0 ? 0 : (uint32_t)v->caret_col;
    for (int32_t i = 0; i < count; i++) {
        const BrdFindMatch *m = &all[i];
        if (m->row > row || (m->row == row && m->col >= col)) {
            cur = i;
            break;
        }
    }
    if (cur < 0 && (a->prefs.flags & BRD_FIND_PREF_WRAP) && count > 0)
        cur = 0;
    a->find_hl_current = cur;
    a->needs_paint = true;
}

/* ── replace (the REPLACE prompt) ───────────────────────────────────── */

/* One history-op span swap; the post-edit plumbing mirrors the win
 * replace-all flow (selection clear, wrap re-derive, caret remap). */
static bool mb_replace_spans(BrdTtyApp *a, const BrdFindMatch *spans,
                             int32_t count)
{
    uint8_t *rp = NULL;
    size_t rlen_sz = 0;
    if (a->mb.rlen > 0) {
        rp = brd_sesc_unescape_ui((const uint8_t *)a->mb.rbuf,
                                  a->mb.rlen, &rlen_sz);
        if (!rp) {
            snprintf(a->msg, sizeof a->msg, "invalid replacement");
            return false;
        }
    }
    BrdDoc *doc = a->sess.doc;
    BrdEditInfo ei;
    uint64_t mark = brd_oom_mark();
    bool multiline = rp && memchr(rp, '\n', rlen_sz) != NULL;
    bool done = multiline
        ? brd_doc_replace_block(doc, spans, count, rp, (uint32_t)rlen_sz,
                                a->edit[a->pane].view.caret_row,
                                a->edit[a->pane].view.caret_col, &ei)
        : brd_doc_replace_matches(doc, spans, count, rp, (uint32_t)rlen_sz,
                                  a->edit[a->pane].view.caret_row,
                                  a->edit[a->pane].view.caret_col, &ei);
    tty_app_note_edit_failure(a, mark);
    free(rp);
    if (!done) return false;
    brd_view_clear_selection(&a->edit[a->pane].view);
    if (a->edit[a->pane].view.wrap && !multiline)
        brd_edit_set_wrap(&a->edit[a->pane], true, &a->vp[a->pane]);
    int cr = a->edit[a->pane].view.caret_row, cc = a->edit[a->pane].view.caret_col;
    brd_view_apply_edit_point(&a->edit[a->pane].view, &ei, &cr, &cc);
    brd_edit_set_caret(&a->edit[a->pane], cr, cc, true);
    if (multiline) tty_app_relayout(a);   /* the line count moved */
    brd_edit_finish_caret(&a->edit[a->pane], &a->vp_reveal[a->pane],
                          a->now_us);
    a->needs_paint = true;
    return true;
}

/* Small replace-all runs apply silently; a confirmation is only useful
 * when a mis-typed pattern would rewrite a large part of the file. */
#define REPLACE_ALL_CONFIRM_MIN 16

static void replace_all_finish(BrdTtyApp *a, BrdFindMatch *all,
                               int32_t count)
{
    if (mb_replace_spans(a, all, count)) {
        find_range_clear(a);
        if (a->mb.rlen)
            hist_push(a->prefs.replace, &a->prefs.replace_count,
                      a->mb.rbuf, a->mb.rlen);
        snprintf(a->msg, sizeof a->msg, "replaced %d", (int)count);
    }
    free(all);
    tty_minibuf_close(a);
}

static void replace_all_start(BrdTtyApp *a, bool confirmed)
{
    if (!a->find_len) return;
    BrdFindQuery q;
    uint8_t *pat = find_query_build(a, &q);
    if (!pat) return;
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    bool ok = brd_find_collect(a->sess.doc, &q, &all, &count);
    free(pat);
    if (!ok || count <= 0) {
        free(all);
        snprintf(a->msg, sizeof a->msg, "not found: %.*s",
                 (int)a->find_len, a->find_query);
        tty_minibuf_close(a);
        return;
    }
    for (int32_t i = 0; i < count; i++) {
        if (all[i].end_row != all[i].row) {
            free(all);
            snprintf(a->msg, sizeof a->msg,
                     "multi-line matches: search only");
            return;
        }
    }
    if (!confirmed && count >= REPLACE_ALL_CONFIRM_MIN) {
        a->confirm_goal = TTY_CONFIRM_REPLACE_ALL;
        a->confirm_count = (int)count;
        a->mode = TTY_MODE_CONFIRM;
        a->needs_paint = true;
        free(all);
        return;
    }
    replace_all_finish(a, all, count);
}

static void mb_replace_all(BrdTtyApp *a)
{
    replace_all_start(a, false);
}

void tty_minibuf_replace_all_run(BrdTtyApp *a)
{
    replace_all_start(a, true);
}

/* ── execution ──────────────────────────────────────────────────────── */

static void mb_expand(BrdTtyApp *a, char *out, uint32_t cap)
{
    if (!tty_file_expand_path(a->mb.buf, out, cap))
        snprintf(out, cap, "%s", a->mb.buf);
}

static void print_options(BrdTtyApp *a, TtyPrintOptions *o)
{
    tty_print_options_default(o);
    o->syntax_colors = a->settings_print_syntax;
    o->page_numbers = a->settings_print_pn;
    o->font_pt = a->settings_print_pt;
    o->paper = (TtyPrintPaper)a->settings_print_paper;
    o->landscape = a->settings_print_landscape;
    o->margin_x_mm = a->settings_print_margin_x_mm;
    o->margin_y_mm = a->settings_print_margin_y_mm;
}

static void job_title(BrdTtyApp *a, char *out, size_t cap)
{
    if (!cap) return;
    const char *src = "Untitled";
    if (a->sess.has_path) {
        src = a->sess.path;
        const char *base = strrchr(src, '/');
        if (base) src = base + 1;
    }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(out, src, n);
    out[n] = 0;
}

/* sess.path is already canonical (open/save); only the path the user
 * just submitted is resolved here. */
static bool same_as_session(BrdTtyApp *a, const char *path)
{
    if (!a->sess.has_path) return false;
    if (strcmp(path, a->sess.path) == 0) return true;
    char canon[sizeof a->sess.path];
    if (!tty_file_canonical(path, canon, sizeof canon)) return false;
    return strcmp(canon, a->sess.path) == 0;
}

static bool target_exists(const char *path)
{
    TtyFileStat st;
    memset(&st, 0, sizeof st);
    return tty_file_stat_ex(path, &st) && st.exists;
}

static bool enc_can_bom(BrdEncoding enc)
{
    return enc == BRD_ENC_UTF8 || enc == BRD_ENC_UTF16_LE
        || enc == BRD_ENC_UTF16_BE;
}

static void enc_step(BrdEncoding *enc, int delta)
{
    const BrdEncoding *list = NULL;
    size_t count = 0;
    brd_enc_list(&list, &count);
    if (!list || count == 0) return;
    size_t cur = 0;
    for (size_t i = 0; i < count; i++) {
        if (list[i] == *enc) { cur = i; break; }
    }
    int next = (int)cur + delta;
    if (next < 0) next = (int)count - 1;
    else if ((size_t)next >= count) next = 0;
    *enc = list[next];
}

static const BrdEol k_save_eols[] = {
    BRD_EOL_NONE, BRD_EOL_LF, BRD_EOL_CRLF, BRD_EOL_CR
};
static const char *const k_save_eol_names[] = {
    "As-is", "LF", "CRLF", "CR"
};

static void eol_step(BrdEol *eol, int delta)
{
    size_t count = sizeof k_save_eols / sizeof k_save_eols[0];
    size_t cur = 0;
    for (size_t i = 0; i < count; i++) {
        if (k_save_eols[i] == *eol) { cur = i; break; }
    }
    int next = (int)cur + delta;
    if (next < 0) next = (int)count - 1;
    else if ((size_t)next >= count) next = 0;
    *eol = k_save_eols[next];
}

static const char *eol_name(BrdEol eol)
{
    size_t count = sizeof k_save_eols / sizeof k_save_eols[0];
    for (size_t i = 0; i < count; i++)
        if (k_save_eols[i] == eol) return k_save_eol_names[i];
    return k_save_eol_names[0];
}

static void save_as_commit(BrdTtyApp *a, const char *path,
                           BrdEncoding encoding, bool bom, BrdEol eol,
                           bool resume)
{
    /* a failed write must not leave the session on a path that does
     * not exist: keep the old path/options until the save commits */
    TtySession *s = &a->sess;
    char old_path[sizeof s->path];
    bool old_has = s->has_path;
    BrdEncoding old_enc = s->encoding;
    bool old_bom = s->bom;
    BrdEol old_eol = s->eol_policy;

    snprintf(old_path, sizeof old_path, "%s", s->path);
    snprintf(s->path, sizeof s->path, "%s", path);
    s->has_path = true;
    s->encoding = encoding;
    s->bom = bom;
    s->eol_policy = eol;
    tty_minibuf_close(a);
    TtySaveResult r = tty_session_save(a);
    if (r == TTY_SAVE_OK) {
        tty_session_apply_language(a);
        if (resume) tty_keys_confirm_resume(a);
    } else if (r == TTY_SAVE_NEED_ELEVATE) {
        tty_session_elevate_enter(a, resume, true);
        a->elev.restore_save_as = true;
        snprintf(a->elev.old_path, sizeof a->elev.old_path, "%s", old_path);
        a->elev.old_has_path = old_has;
        a->elev.old_enc = old_enc;
        a->elev.old_bom = old_bom;
        a->elev.old_eol = old_eol;
    } else {
        snprintf(s->path, sizeof s->path, "%s", old_path);
        s->has_path = old_has;
        s->encoding = old_enc;
        s->bom = old_bom;
        s->eol_policy = old_eol;
    }
}

#define SAVE_OPT_ITEMS 3
#define SAVE_OPT_SAVE_ROW 3
#define SAVE_OPT_SEL_COUNT 4

static void save_opts_box(BrdTtyApp *a, int32_t *x, int32_t *y, int32_t *w,
                          int32_t *h)
{
    *w = 46;
    *h = 7;
    *x = (a->cur.cols - *w) / 2;
    if (*x < 0) *x = 0;
    *y = 2;
    if (*y + *h > a->cur.rows) *y = a->cur.rows - *h;
    if (*y < 1) *y = 1;
}

static const char *save_opts_value(BrdTtyApp *a, int row)
{
    TtySaveOptions *o = &a->save_opts;
    switch (row) {
    case 0: return brd_enc_name(o->encoding);
    case 1:
        if (!enc_can_bom(o->encoding)) return "n/a";
        return o->bom ? "on" : "off";
    case 2: return eol_name(o->eol);
    default: return "";
    }
}

static void save_opts_adjust(BrdTtyApp *a, int delta)
{
    TtySaveOptions *o = &a->save_opts;
    if (o->row == 0) {
        enc_step(&o->encoding, delta);
        if (!enc_can_bom(o->encoding)) o->bom = false;
    } else if (o->row == 1) {
        if (enc_can_bom(o->encoding)) o->bom = !o->bom;
    } else if (o->row == 2) {
        eol_step(&o->eol, delta);
    }
    a->needs_paint = true;
}

static void save_opts_commit(BrdTtyApp *a)
{
    TtySaveOptions o = a->save_opts;
    save_as_commit(a, o.path, o.encoding, o.bom, o.eol, o.resume);
}

void tty_save_opts_begin(BrdTtyApp *a, const char *path, bool resume)
{
    tty_minibuf_close(a);
    TtySaveOptions *o = &a->save_opts;
    snprintf(o->path, sizeof o->path, "%s", path);
    o->encoding = a->sess.encoding;
    o->bom = a->sess.bom && enc_can_bom(o->encoding);
    o->eol = a->sess.eol_policy;
    o->resume = resume;
    o->row = 0;
    a->mode = TTY_MODE_SAVE_OPTS;
    a->needs_paint = true;
}

void tty_save_opts_key(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    a->needs_paint = true;
    TtySaveOptions *o = &a->save_opts;
    if (ev->kind == BRD_TTY_EV_TEXT) {
        if (!ev->mods && ev->len == 1 && ev->bytes[0] == ' ') {
            if (o->row == SAVE_OPT_SAVE_ROW) save_opts_commit(a);
            else save_opts_adjust(a, 1);
        }
        return;
    }
    if (ev->kind != BRD_TTY_EV_KEY) return;
    switch (ev->key) {
    case BRD_TTY_KEY_ESC:
        a->mode = TTY_MODE_NONE;
        return;
    case BRD_TTY_KEY_UP:
        o->row = (o->row + SAVE_OPT_SEL_COUNT - 1) % SAVE_OPT_SEL_COUNT;
        return;
    case BRD_TTY_KEY_DOWN:
        o->row = (o->row + 1) % SAVE_OPT_SEL_COUNT;
        return;
    case BRD_TTY_KEY_LEFT:
        if (o->row != SAVE_OPT_SAVE_ROW) save_opts_adjust(a, -1);
        return;
    case BRD_TTY_KEY_RIGHT:
        if (o->row != SAVE_OPT_SAVE_ROW) save_opts_adjust(a, 1);
        return;
    case BRD_TTY_KEY_ENTER:
        if (o->row == SAVE_OPT_SAVE_ROW) save_opts_commit(a);
        else save_opts_adjust(a, 1);
        return;
    default:
        return;
    }
}

void tty_save_opts_click(BrdTtyApp *a, int32_t row, int32_t col)
{
    int32_t x, y, w, h;
    save_opts_box(a, &x, &y, &w, &h);
    a->needs_paint = true;
    if (col < x || col >= x + w || row < y || row >= y + h) {
        a->mode = TTY_MODE_NONE;
        return;
    }
    int i = row - (y + 1);
    if (i == SAVE_OPT_SAVE_ROW) {
        save_opts_commit(a);
        return;
    }
    if (i < 0 || i >= SAVE_OPT_ITEMS) return;
    a->save_opts.row = i;
    save_opts_adjust(a, 1);
}

void tty_save_opts_render(BrdTtyApp *a)
{
    static const char *const labels[SAVE_OPT_ITEMS] = {
        "Encoding", "BOM", "Line endings",
    };
    int32_t x, y, w, h;
    save_opts_box(a, &x, &y, &w, &h);
    tty_render_fill_rect(a, y, x, h, w, BRD_TTY_COLOR_DEFAULT,
                         BRD_TTY_CF_REVERSE);
    tty_render_text_out(a, y, x + 2, "Save As options",
                        BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_BOLD));
    for (int i = 0; i < SAVE_OPT_ITEMS; i++) {
        int32_t r = y + 1 + i;
        bool sel = i == a->save_opts.row;
        uint8_t flags = (uint8_t)(BRD_TTY_CF_REVERSE
                                  | (sel ? (BRD_TTY_CF_BOLD
                                            | BRD_TTY_CF_UNDERLINE)
                                         : 0));
        tty_render_text_out(a, r, x + 2, labels[i], BRD_TTY_COLOR_DEFAULT,
                            flags);
        const char *v = save_opts_value(a, i);
        int32_t vx = x + w - 2 - (int32_t)strlen(v);
        if (vx < x + 2) vx = x + 2;
        tty_render_text_out(a, r, vx, v, BRD_TTY_COLOR_DEFAULT, flags);
    }
    bool save_sel = a->save_opts.row == SAVE_OPT_SAVE_ROW;
    tty_render_text_out(a, y + 1 + SAVE_OPT_SAVE_ROW, x + w - 10,
                        "[ Save ]", BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE
                                  | (save_sel ? (BRD_TTY_CF_BOLD
                                                 | BRD_TTY_CF_UNDERLINE)
                                              : 0)));
    tty_render_text_out(a, y + h - 1, x + 2,
                        "Enter: change / save   Esc: cancel",
                        BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_DIM));
}

static void print_pdf_commit(BrdTtyApp *a, const char *path)
{
    tty_minibuf_close(a);
    TtyPrintOptions o;
    print_options(a, &o);
    char msg[256];
    TtyPrintStatus st = tty_print_to_file(a->sess.doc, &o, path, msg,
                                          sizeof msg);
    if (st == TTY_PRINT_OK) tty_session_note_path(a, path);
    tty_app_notice(a, msg);
}

static void begin_target_confirm(BrdTtyApp *a, const char *path, bool is_pdf)
{
    snprintf(a->confirm_path, sizeof a->confirm_path, "%s", path);
    a->confirm_path_is_pdf = is_pdf;
    a->confirm_target_resume = is_pdf ? false : a->confirm_save_as;
    a->confirm_target = true;
    a->mode = TTY_MODE_CONFIRM;
    a->needs_paint = true;
}

void tty_minibuf_confirm_apply(BrdTtyApp *a)
{
    if (!a->confirm_target) return;
    char path[sizeof a->confirm_path];
    snprintf(path, sizeof path, "%s", a->confirm_path);
    bool is_pdf = a->confirm_path_is_pdf;
    bool resume = a->confirm_target_resume;
    a->confirm_target = false;
    a->confirm_path_is_pdf = false;
    a->confirm_target_resume = false;
    if (is_pdf) {
        print_pdf_commit(a, path);
        return;
    }
    /* the path history records the raw spelling the user typed */
    if (a->mb.len) tty_path_hist_add(&a->path_hist, a->mb.buf);
    tty_save_opts_begin(a, path, resume);
}

static void mb_execute(BrdTtyApp *a)
{
    TtyMinibuf *mb = &a->mb;
    char path[4096];
    switch (mb->kind) {
    case TTY_MB_OPEN:
        if (!mb->len) return;
        tty_path_hist_add(&a->path_hist, mb->buf);
        mb_expand(a, path, sizeof path);
        tty_minibuf_close(a);   /* the message survives the close */
        tty_recovery_open_request(a, path, BRD_ENC_AUTO);
        return;
    case TTY_MB_SAVE_AS: {
        if (!mb->len) return;
        bool resume = a->confirm_save_as;
        mb_expand(a, path, sizeof path);
        if (same_as_session(a, path)) {
            tty_path_hist_add(&a->path_hist, mb->buf);
            tty_minibuf_close(a);
            a->save_resume = resume;
            tty_session_save_flow(a);
            return;
        }
        if (!tty_file_is_dir(path) && target_exists(path)) {
            begin_target_confirm(a, path, false);
            return;
        }
        tty_path_hist_add(&a->path_hist, mb->buf);
        tty_save_opts_begin(a, path, resume);
        return;
    }
    case TTY_MB_PRINT: {
        size_t n = mb->len < sizeof a->print_printer - 1
                       ? mb->len : sizeof a->print_printer - 1;
        memcpy(a->print_printer, mb->buf, n);
        a->print_printer[n] = 0;
        tty_minibuf_close(a);
        tty_minibuf_begin(a, TTY_MB_PRINT_PAGES, "");
        return;
    }
    case TTY_MB_PRINT_PAGES: {
        uint32_t first = 0, last = 0;
        if (!tty_print_parse_pages(mb->buf, mb->len, &first, &last)) {
            snprintf(a->msg, sizeof a->msg, "print: bad page range");
            a->needs_paint = true;
            return;   /* the prompt stays open */
        }
        tty_minibuf_close(a);
        TtyPrintOptions o;
        print_options(a, &o);
        o.first_page = first;
        o.last_page = last;
        char title[128];
        job_title(a, title, sizeof title);
        char msg[256];
        (void)tty_print_to_printer(a->sess.doc, &o, a->print_printer, title,
                                   msg, sizeof msg);
        tty_app_notice(a, msg);
        return;
    }
    case TTY_MB_PRINT_FILE:
        if (!mb->len) return;
        mb_expand(a, path, sizeof path);
        if (!tty_file_is_dir(path) && target_exists(path)) {
            begin_target_confirm(a, path, true);
            return;
        }
        print_pdf_commit(a, path);
        return;
    case TTY_MB_FIND:
        if (!mb->len) return;   /* an empty query keeps the prompt open */
        find_push_history(a, mb->buf, mb->len);
        memcpy(a->find_query, mb->buf, mb->len);
        a->find_len = mb->len;
        a->find_has = true;
        tty_minibuf_find_again(a, false);
        tty_minibuf_close(a);
        return;
    case TTY_MB_REPLACE:
        if (!mb->phase2) {
            if (!mb->len) return;   /* an empty query keeps the prompt */
            find_push_history(a, mb->buf, mb->len);
            memcpy(a->find_query, mb->buf, mb->len);
            a->find_len = mb->len;
            a->find_has = true;
            tty_minibuf_find_again(a, false);
            if (!a->edit[a->pane].view.has_selection) {
                tty_minibuf_close(a);   /* not found: the message stays */
                return;
            }
            mb->phase2 = true;
            mb->rlen = 0;
            mb->rcur = 0;
            a->needs_paint = true;
            return;
        }
        if (!a->edit[a->pane].view.has_selection
            || a->edit[a->pane].view.caret_row != a->edit[a->pane].view.sel_row0) {
            tty_minibuf_find_again(a, false);
            return;
        }
        if (a->edit[a->pane].view.sel_row0
            != a->edit[a->pane].view.sel_row1) {
            snprintf(a->msg, sizeof a->msg,
                     "multi-line matches: search only");
            a->needs_paint = true;
            return;
        }
        BrdFindMatch one;
        one.row = a->edit[a->pane].view.sel_row0;
        one.col = (uint32_t)a->edit[a->pane].view.sel_col0;
        one.len = (uint32_t)(a->edit[a->pane].view.caret_col
                             - a->edit[a->pane].view.sel_col0);
        one.end_row = one.row;
        one.end_col = one.col + one.len;
        if (!mb_replace_spans(a, &one, 1)) return;
        find_range_clear(a);
        if (mb->rlen)
            hist_push(a->prefs.replace, &a->prefs.replace_count,
                      mb->rbuf, mb->rlen);
        tty_minibuf_find_again(a, false);   /* the next occurrence */
        if (!a->edit[a->pane].view.has_selection)
            tty_minibuf_close(a);           /* exhausted: the msg stays */
        return;
    case TTY_MB_GOTO: {
        uint32_t i = 0;
        while (i < mb->len && (mb->buf[i] == ' ' || mb->buf[i] == '\t')) i++;
        if (i >= mb->len) return;   /* empty input keeps the prompt open */
        long n = 0;
        bool any = false;
        while (i < mb->len && mb->buf[i] >= '0' && mb->buf[i] <= '9') {
            if (n < 100000000) n = n * 10 + (mb->buf[i] - '0');
            i++;
            any = true;
        }
        if (!any) return;
        if (n < 1) n = 1;
        if (n > a->sess.doc->line_count) n = a->sess.doc->line_count;
        tty_minibuf_close(a);
        brd_edit_goto_line(&a->edit[a->pane], (int)n, a->now_us,
                           &a->vp_reveal[a->pane]);
        return;
    }
    default:
        return;
    }
}

/* ── keys ───────────────────────────────────────────────────────────── */

/* Up/Down walk the find history (name_sel doubles as the cursor). */
static void mb_find_history(BrdTtyApp *a, int dir)
{
    TtyMinibuf *mb = &a->mb;
    if (mb->kind != TTY_MB_FIND && mb->kind != TTY_MB_REPLACE) return;
    const BrdHistEntry *list = mb->phase2 ? a->prefs.replace
                                          : a->prefs.find;
    int count = mb->phase2 ? a->prefs.replace_count : a->prefs.find_count;
    if (!count) return;
    int idx = dir > 0 ? (mb->name_sel >= count - 1 ? count - 1
                                                   : mb->name_sel + 1)
                      : (mb->name_sel <= 0 ? -1 : mb->name_sel - 1);
    mb_clear_candidates(mb);   /* zeroes name_sel: keep the index aside */
    mb->name_sel = idx;
    char *buf;
    uint32_t *plen, *pcur;
    mb_active(a, &buf, &plen, &pcur);
    if (idx < 0) {
        buf[0] = 0;
        *plen = 0;
        *pcur = 0;
        return;
    }
    memcpy(buf, list[idx].text, list[idx].len);
    buf[list[idx].len] = 0;
    *plen = list[idx].len;
    *pcur = list[idx].len;
}

static bool path_kind(TtyMinibufKind kind)
{
    return kind == TTY_MB_OPEN || kind == TTY_MB_SAVE_AS;
}

/* A prefill is not a typed prefix: only an edited field filters. */
static void mb_hist_snapshot(BrdTtyApp *a)
{
    TtyMinibuf *mb = &a->mb;
    char prefix[TTY_PATH_HIST_TEXT_MAX];
    if (mb->edited) {
        if (!tty_file_expand_path(mb->buf, prefix, (uint32_t)sizeof prefix))
            snprintf(prefix, sizeof prefix, "%s", mb->buf);
    } else {
        prefix[0] = 0;
    }
    snprintf(mb->hist_prefix, sizeof mb->hist_prefix, "%s", prefix);
    mb->hist_count = (int)tty_path_hist_match(&a->path_hist, prefix,
                                              mb->hist_items);
}

static void mb_last_dir(BrdTtyApp *a, char *out, size_t cap)
{
    if (!cap) return;
    size_t n = strlen(a->path_last_dir);
    if (n >= cap) n = cap - 1;
    memcpy(out, a->path_last_dir, n);
    bool has_slash = n > 0 && out[n - 1] == '/';
    if (!has_slash && n + 1 < cap) out[n++] = '/';
    out[n] = 0;
}

static void mb_path_history(BrdTtyApp *a, int dir)
{
    TtyMinibuf *mb = &a->mb;

    if (dir > 0) {   /* older */
        if (mb->hist_active) {
            if (mb->hist_sel + 1 < mb->hist_count) {
                mb->hist_sel++;
                mb_field(a, mb->hist_items[mb->hist_sel]);
            }
            return;
        }
        if (mb->hist_dir) {
            mb_hist_snapshot(a);
            if (!mb->hist_count) return;
            mb->hist_active = true;
            mb->hist_sel = 0;
            mb_field(a, mb->hist_items[0]);
            return;
        }
        if (!mb->edited && mb->len == 0 && a->path_last_dir[0]) {
            char field[sizeof mb->buf];
            mb_last_dir(a, field, sizeof field);
            mb->hist_saved_len = 0;
            mb->hist_saved[0] = 0;
            mb->hist_dir = true;
            mb_field(a, field);
            return;
        }
        mb_hist_snapshot(a);
        if (!mb->hist_count) return;
        mb->hist_saved_len = mb->len;
        memcpy(mb->hist_saved, mb->buf, (size_t)mb->len + 1);
        mb->hist_active = true;
        mb->hist_sel = 0;
        mb_field(a, mb->hist_items[0]);
        return;
    }

    /* newer */
    if (mb->hist_dir && !mb->hist_active) {
        mb->hist_dir = false;
        mb_field(a, mb->hist_saved_len ? mb->hist_saved : "");
        mb->hist_saved_len = 0;
        return;
    }
    if (!mb->hist_active) return;
    if (mb->hist_sel > 0) {
        mb->hist_sel--;
        mb_field(a, mb->hist_items[mb->hist_sel]);
        return;
    }
    mb->hist_active = false;
    mb->hist_count = 0;
    mb->hist_prefix[0] = 0;
    if (mb->hist_dir) {
        char field[sizeof mb->buf];
        mb_last_dir(a, field, sizeof field);
        mb_field(a, field);
        return;
    }
    mb_field(a, mb->hist_saved_len ? mb->hist_saved : "");
    mb->hist_saved_len = 0;
}

static void mb_arrow(BrdTtyApp *a, int dir)
{
    if (a->mb.names) {
        mb_completion(a, dir > 0);
        return;
    }
    if (path_kind(a->mb.kind))
        mb_path_history(a, dir);
    else
        mb_find_history(a, dir);
}

static void mb_toggle_flag(BrdTtyApp *a, uint32_t bit, const char *name)
{
    a->prefs.flags ^= bit;
    snprintf(a->msg, sizeof a->msg, "%s %s", name,
             a->prefs.flags & bit ? "on" : "off");
}

void tty_minibuf_key(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    a->needs_paint = true;
    if (ev->kind == BRD_TTY_EV_KEY) {
        switch (ev->key) {
        case BRD_TTY_KEY_ESC:
            if (a->mb.names) {
                /* the panel closes first: one Esc should not throw away
                 * the path the user is still editing */
                mb_clear_candidates(&a->mb);
                return;
            }
            tty_minibuf_close(a);
            return;
        case BRD_TTY_KEY_ENTER: {
            bool backward = (ev->mods & BRD_TTY_MOD_SHIFT) != 0;
            bool search_field = a->mb.kind == TTY_MB_FIND
                             || (a->mb.kind == TTY_MB_REPLACE
                                 && !a->mb.phase2);
            if (backward && search_field) {
                if (!a->mb.len) return;
                find_push_history(a, a->mb.buf, a->mb.len);
                memcpy(a->find_query, a->mb.buf, a->mb.len);
                a->find_len = a->mb.len;
                a->find_has = true;
                tty_minibuf_find_again(a, true);
                if (a->mb.kind == TTY_MB_FIND) tty_minibuf_close(a);
                return;
            }
            mb_execute(a);
            return;
        }
        case BRD_TTY_KEY_LEFT:      mb_move(a, false); return;
        case BRD_TTY_KEY_RIGHT:     mb_move(a, true); return;
        case BRD_TTY_KEY_HOME:      a->mb.cur = 0; a->mb.rcur = 0; return;
        case BRD_TTY_KEY_END:       a->mb.cur = a->mb.len;
                                    a->mb.rcur = a->mb.rlen; return;
        case BRD_TTY_KEY_BACKSPACE: mb_delete(a, false); return;
        case BRD_TTY_KEY_DELETE:    mb_delete(a, true); return;
        case BRD_TTY_KEY_TAB:
            mb_completion(a, (ev->mods & BRD_TTY_MOD_SHIFT) != 0);
            return;
        /* a visible panel takes the arrows; without one they walk the
         * path history (Open / Save As) or the find history */
        case BRD_TTY_KEY_UP:        mb_arrow(a, 1); return;
        case BRD_TTY_KEY_DOWN:      mb_arrow(a, -1); return;
        default:                    return;
        }
    }
    if (ev->kind != BRD_TTY_EV_TEXT) return;
    if (ev->mods == BRD_TTY_MOD_ALT) {
        uint32_t ch = tty_key_qwerty_letter(tty_ev_first_cp(ev));
        if (ch >= 'A' && ch <= 'Z') ch += 0x20;
        bool search_prompt = a->mb.kind == TTY_MB_FIND
                          || a->mb.kind == TTY_MB_REPLACE;
        if (search_prompt && ch == 'c')
            mb_toggle_flag(a, BRD_FIND_MATCH_CASE, "match case");
        if (search_prompt && ch == 'w')
            mb_toggle_flag(a, BRD_FIND_WHOLE_WORD, "whole word");
        if (search_prompt && ch == 'o')
            mb_toggle_flag(a, BRD_FIND_PREF_WRAP, "wrap");
        if (search_prompt && ch == 's') {
            if (find_range_valid(a)) {
                find_range_clear(a);
                snprintf(a->msg, sizeof a->msg, "selection off");
            } else if (find_range_capture(a)) {
                snprintf(a->msg, sizeof a->msg, "selection on");
            }
            a->needs_paint = true;
        }
        if (ch == 'a' && a->mb.kind == TTY_MB_REPLACE && a->mb.phase2)
            mb_replace_all(a);
        return;
    }
    if (ev->mods == BRD_TTY_MOD_CTRL) {
        uint32_t ch = tty_key_qwerty_letter(tty_ev_first_cp(ev));
        if (ch == 'v')      tty_keys_paste_flow(a, false);
        else if (ch == 'p') mb_arrow(a, 1);
        else if (ch == 'n') mb_arrow(a, -1);
        return;
    }
    if (ev->mods) return;
    const uint8_t *src = ev->utf8_len ? ev->utf8 : ev->bytes;
    uint32_t len = ev->utf8_len ? ev->utf8_len : ev->len;
    if (len) mb_insert(a, src, len);
}

/* ── render ─────────────────────────────────────────────────────────── */

static uint32_t mb_field_shift(BrdTtyApp *a, int32_t cols);

void tty_minibuf_click(BrdTtyApp *a, int32_t row, int32_t col)
{
    if (row != a->cur.rows - 1) return;
    int32_t cell = col - (int32_t)strlen(kind_label(a));
    char *buf;
    uint32_t *plen, *pcur;
    mb_active(a, &buf, &plen, &pcur);
    if (cell < 0) {
        *pcur = 0;              /* the label maps to the field start */
    } else {
        /* the field is drawn as a suffix: map the screen cell to the
         * buffer cell through the same left truncation */
        int32_t total = tty_render_utf8_cells(buf, *plen);
        uint32_t shift = mb_field_shift(a, a->cur.cols);
        uint32_t from = tty_render_utf8_suffix(buf, *plen,
                                               total - (int32_t)shift);
        int32_t start_cell = total
            - tty_render_utf8_cells(buf + from, *plen - from);
        *pcur = tty_render_utf8_byte_at_cell(buf, *plen, cell + start_cell);
    }
    a->needs_paint = true;
}

/* Display cells from the row start to the caret (label included). */
static uint32_t mb_caret_cells(BrdTtyApp *a)
{
    const char *label = kind_label(a);
    const char *buf = a->mb.phase2 ? a->mb.rbuf : a->mb.buf;
    uint32_t cur = a->mb.phase2 ? a->mb.rcur : a->mb.cur;
    return (uint32_t)tty_render_utf8_cells(label, (uint32_t)strlen(label))
         + (uint32_t)tty_render_utf8_cells(buf, cur);
}

/* Cells dropped from the front of the field so the caret stays visible
 * (the label itself never scrolls away); 0 while the input fits. */
static uint32_t mb_field_shift(BrdTtyApp *a, int32_t cols)
{
    uint32_t label_cells = (uint32_t)tty_render_utf8_cells(
        kind_label(a), (uint32_t)strlen(kind_label(a)));
    uint32_t field_caret = mb_caret_cells(a) - label_cells;
    uint32_t field_cols = cols > (int32_t)label_cells
                              ? (uint32_t)(cols - label_cells)
                              : 0;
    if (field_cols == 0 || field_caret < field_cols) return 0;
    return field_caret - field_cols + 1;
}

int tty_minibuf_caret_col(BrdTtyApp *a)
{
    uint32_t label_cells = (uint32_t)tty_render_utf8_cells(
        kind_label(a), (uint32_t)strlen(kind_label(a)));
    uint32_t col = mb_caret_cells(a) - mb_field_shift(a, a->cur.cols);
    if (col < label_cells) col = label_cells;
    return (int)col;
}

static void mb_render_panel(BrdTtyApp *a)
{
    TtyMinibuf *mb = &a->mb;
    if (!mb->names) return;
    int32_t cols = a->cur.cols;
    int32_t last_row = a->cur.rows - 2;
    if (last_row < 1) return;
    int shown = mb->name_count < TTY_MB_PANEL_ROWS ? mb->name_count
                                                   : TTY_MB_PANEL_ROWS;
    if (shown > last_row) shown = last_row;
    int start = mb->name_sel + 1 > shown ? mb->name_sel + 1 - shown : 0;

    int32_t width = 4;
    for (int i = 0; i < mb->name_count; i++) {
        int32_t need = 2 + tty_render_utf8_cells(mb->names[i],
                                                 (uint32_t)strlen(
                                                     mb->names[i]));
        if (need > width) width = need;
    }
    if (width > cols) width = cols;

    tty_render_fill_rect(a, last_row - shown + 1, 0, shown, width,
                         BRD_TTY_COLOR_DEFAULT, BRD_TTY_CF_REVERSE);
    for (int s = 0; s < shown; s++) {
        int i = start + s;
        bool selected = i == mb->name_sel;
        uint32_t fg = BRD_TTY_COLOR_DEFAULT;
        uint8_t flags = (uint8_t)((selected ? (BRD_TTY_CF_BOLD
                                              | BRD_TTY_CF_UNDERLINE)
                                            : 0) | BRD_TTY_CF_REVERSE);
        /* left-truncate long paths: the tail is what identifies them */
        const char *nm = mb->names[i];
        size_t len = strlen(nm);
        uint32_t from = tty_render_utf8_suffix(nm, (uint32_t)len,
                                               width - 2);
        tty_render_text_utf8(a, last_row - shown + 1 + s, 1, nm + from,
                             (uint32_t)(len - from), fg, flags);
    }
}

void tty_minibuf_render(BrdTtyApp *a)
{
    int32_t row = a->cur.rows - 1;
    int32_t cols = a->cur.cols;
    mb_render_panel(a);
    tty_render_fill_rect(a, row, 0, 1, cols, BRD_TTY_COLOR_DEFAULT,
                         BRD_TTY_CF_REVERSE);
    const char *label = kind_label(a);
    tty_render_text_out(a, row, 0, label, BRD_TTY_COLOR_DEFAULT,
                        BRD_TTY_CF_REVERSE);
    int32_t x = (int32_t)tty_render_utf8_cells(label, (uint32_t)strlen(label));
    const char *src = a->mb.phase2 ? a->mb.rbuf : a->mb.buf;
    uint32_t slen = a->mb.phase2 ? a->mb.rlen : a->mb.len;
    uint32_t total = (uint32_t)tty_render_utf8_cells(src, slen);
    uint32_t shift = mb_field_shift(a, cols);
    uint32_t from = tty_render_utf8_suffix(src, slen,
                                           (int32_t)(total - shift));
    x += tty_render_text_utf8(a, row, x, src + from, slen - from,
                              BRD_TTY_COLOR_DEFAULT, BRD_TTY_CF_REVERSE);
    if ((a->mb.kind == TTY_MB_FIND || a->mb.kind == TTY_MB_REPLACE)
        && x + 1 < cols) {
        static const struct {
            const char *mark;
            uint32_t    bit;
        } k_marks[] = {
            { " Aa", BRD_FIND_MATCH_CASE },
            { " ab", BRD_FIND_WHOLE_WORD },
        };
        x += 1;
        for (int m = 0; m < 2 && x < cols; m++) {
            bool on = a->prefs.flags & k_marks[m].bit;
            x += tty_render_text_out(a, row, x, k_marks[m].mark,
                                     on ? a->theme.menu_hot_fg
                                        : BRD_TTY_COLOR_DEFAULT,
                                     (uint8_t)(on ? BRD_TTY_CF_REVERSE
                                                  : (BRD_TTY_CF_DIM
                                                     | BRD_TTY_CF_REVERSE)));
        }
        if (find_range_valid(a) && x + 1 < cols)
            x += tty_render_text_out(a, row, x, " Sel",
                                     a->theme.menu_hot_fg,
                                     (uint8_t)BRD_TTY_CF_REVERSE);
    }
}
