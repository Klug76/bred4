#include "win_find.h"
#include "win_edit.h"
#include "win_log.h"
#include "win_toast.h"
#include "win_chrome.h"
#include "core/brd_search.h"
#include "core/brd_sesc.h"
#include <uxtheme.h>
#include <vssym32.h>
#include <wchar.h>
#include <string.h>

static WinFindServices g_find_services;

void win_find_set_services(const WinFindServices *services)
{
    g_find_services = services ? *services : (WinFindServices){ 0 };
}

static HWND find_pane(int index)
{
    return g_find_services.pane ? g_find_services.pane(index) : NULL;
}

static UINT svc_dpi(void)
{
    return g_find_services.dpi ? g_find_services.dpi() : 96;
}

static HINSTANCE svc_instance(void)
{
    return g_find_services.instance ? g_find_services.instance() : NULL;
}

static int svc_dialog(PCWSTR icon, const WCHAR *instruction,
                      const WCHAR *content, const TASKDIALOG_BUTTON *btns,
                      UINT n, int default_id, int cancel_id)
{
    return g_find_services.dialog_buttons
        ? g_find_services.dialog_buttons(icon, instruction, content, btns, n,
                                         default_id, cancel_id)
        : 0;
}

/*
 * win_find.c — find/replace widget: an OWNED POPUP laid over the
 * top-right corner of the active pane, built from standard comctl v6
 * controls (the editor and its dialogs are light-themed; dark controls
 * do not exist on the Win7 floor).
 *
 * A popup rather than a child of the frame: the panes paint their whole
 * client area through Direct2D and carry no WS_CLIPSIBLINGS, so a child
 * sibling would be overpainted by every pane frame (only the controls
 * repainted by mouse hover stayed visible). The toast solves the same
 * overlap the same way.
 *
 * Owned state is frame-wide: pattern, replacement, options and history
 * survive closing the widget and are shared by both panes. The current
 * match is per pane (win_edit); the counter shows the active pane's own
 * match. Navigation, the counter and replace-all all use the shared
 * non-overlapping enumeration in brd_search.
 */

#define FIND_WND_CLASS   L"Bred4FindWnd"
#define FIND_HIST_MAX    16
#define FIND_TEXT_MAX    1024
/* The widget is an overlay: it fades so the text under it stays readable,
 * both without the keyboard focus and while it covers the current match. */
#define FIND_ALPHA_PCT    75
#define FIND_LIVE_TIMER   1
#define FIND_LIVE_MS      150
#define FIND_HL_TIMER     2
#define FIND_HL_MS        200
#define FIND_HL_CAP       20000
/* TTY_FIND_LIVE_MAX: above this the live/auto overlay is skipped */
#define FIND_HL_MAX_BYTES (8u * 1024u * 1024u)
/* Small replace-all runs apply silently; a confirmation is only useful
 * when a mistake would touch many matches. */
#define REPLACE_ALL_CONFIRM_MIN 16

enum {
    FC_FIND = 100,
    FC_REPLACE,
    FC_COUNTER,
    FC_CASE,
    FC_WORD,
    FC_WRAP,
    FC_LIVE,
    FC_SEL,
    FC_PREV,
    FC_NEXT,
    FC_REPLACE_ONE,
    FC_REPLACE_ALL,
    FC_EXPAND,
    FC_CLOSE,
};

typedef WCHAR FindHistRow[FIND_TEXT_MAX];

/* Last executed search: the overlay always mirrors this query, not the
 * controls as they are now (Live off may leave the text unsearched). */
typedef struct {
    bool         valid;
    HWND         pane;
    uint32_t     doc_id;
    char         pat[FIND_TEXT_MAX * 4];
    uint32_t     len;
    uint32_t     flags;
    BrdFindRange range;
} FindSnapshot;

static struct {
    HWND self, parent, pane;
    HWND tooltip;
    HWND combo_find, combo_rep, counter;
    HWND btn_case, btn_word, btn_wrap, btn_live, btn_sel;
    HWND btn_prev, btn_next, btn_replace, btn_all, btn_expand, btn_close;
    HFONT font;
    UINT dpi;
    bool open;
    bool with_replace;
    uint32_t flags;
    bool wrap;
    bool live;
    bool in_sel;                /* Find in Selection toggle is on */
    BrdFindRange sel_range;     /* snapshot captured when it turned on */
    FindSnapshot snap;          /* query of the last executed search */
    int32_t hl_count;           /* matches currently in the overlay */
    int32_t hl_cap;             /* FIND_HL_CAP; debug-tunable */
    size_t  hl_max_bytes;       /* FIND_HL_MAX_BYTES; debug-tunable */
    bool    hl_large_ok;        /* the pending timer may collect a big doc */
    int replacing;              /* a replace call is editing the doc */
    bool confirming;            /* the Replace All dialog is up        */
    bool typed;                 /* the find text changed while live was on */
    WCHAR pattern[FIND_TEXT_MAX];
    WCHAR replace[FIND_TEXT_MAX];
    FindHistRow find_hist[FIND_HIST_MAX];
    int find_hist_count;
    FindHistRow rep_hist[FIND_HIST_MAX];
    int rep_hist_count;
    bool inited;
    bool headless;
    HWND headless_focus;
    bool prefs_loaded;
    WinFindCorner corner;
    BYTE alpha;
    bool laid_out;
    int laid_w, laid_h;
    bool laid_replace;
} F;

static BrdFindPrefs g_saved;

/* Kept outside F so the widget can be re-created after an abnormal
 * destruction (Alt+F4 / DestroyWindow) without losing its owner. */
static HWND g_parent;
static HINSTANCE g_inst;

/* Application preference; survives win_find_init/destroy. */
static bool g_avoid_occlusion;

static void find_avoid_occlusion(void);
static bool find_covers_match(void);

static int find_scale(int dip)
{
    return MulDiv(dip, (int)(F.dpi ? F.dpi : 96), 96);
}

static void find_apply_alpha(BYTE alpha)
{
    if (!F.self || F.alpha == alpha) return;
    F.alpha = alpha;
    SetLayeredWindowAttributes(F.self, 0, alpha, LWA_ALPHA);
}

static HWND find_focus(void)
{
    return F.headless ? F.headless_focus : GetFocus();
}

static void find_update_alpha(void)
{
    if (!F.open) return;
    HWND f = find_focus();
    bool focused = f == F.self || (f && IsChild(F.self, f));
    bool covered = focused && find_covers_match();
    find_apply_alpha(focused && !covered
                         ? 255
                         : (BYTE)MulDiv(255, FIND_ALPHA_PCT, 100));
}

static void find_set_focus(HWND wnd)
{
    if (F.headless) {
        F.headless_focus = wnd;
        find_update_alpha();
        return;
    }
    SetFocus(wnd);
}

/* ── small helpers ───────────────────────────────────────────────────── */

static uint32_t read_text_utf8(HWND ctl, char *buf, int cap)
{
    WCHAR w[FIND_TEXT_MAX];
    int n = GetWindowTextW(ctl, w, FIND_TEXT_MAX);
    if (n <= 0) return 0;
    int bytes = WideCharToMultiByte(CP_UTF8, 0, w, n, buf, cap, NULL, NULL);
    if (bytes <= 0) return 0;

    size_t ulen = 0;
    uint8_t *un = brd_sesc_unescape_ui((const uint8_t *)buf, (size_t)bytes,
                                       &ulen);
    if (!un) return 0;
    memcpy(buf, un, ulen);
    free(un);
    return (uint32_t)ulen;
}

static void set_counter_text(const WCHAR *text)
{
    if (F.counter) SetWindowTextW(F.counter, text);
}

static void set_counter_match(int rank, int total)
{
    WCHAR b[64];
    if (total < 0)
        swprintf(b, 64, L"%d of ?", rank);
    else
        swprintf(b, 64, L"%d of %d", rank, total);
    set_counter_text(b);
}

/* No fresh rank (the document changed since the search): the total is still
 * exact from the highlight collect. */
static void set_counter_total(int total)
{
    if (total <= 0) {
        set_counter_text(L"No results");
        return;
    }
    WCHAR b[64];
    if (total == 1)
        swprintf(b, 64, L"1 match");
    else
        swprintf(b, 64, L"%d matches", total);
    set_counter_text(b);
}

/* An empty query has nothing to act on: navigation and replace stay
 * unavailable until the user types. Options and close stay enabled. */
static void update_action_buttons(void)
{
    bool on = F.combo_find && GetWindowTextLengthW(F.combo_find) > 0;
    EnableWindow(F.btn_prev, on);
    EnableWindow(F.btn_next, on);
    EnableWindow(F.btn_replace, on);
    EnableWindow(F.btn_all, on);
}

static void counter_from_pane(void)
{
    if (!F.pane) return;
    BrdFindOutcome o;
    if (!win_edit_find_state(F.pane, &o)) {
        set_counter_text(L"\u2014");
        return;
    }
    if (o.total == 0) {
        set_counter_text(L"No results");
        return;
    }
    set_counter_match(o.rank, o.total);
}

static void hist_push(FindHistRow hist[FIND_HIST_MAX], int *count,
                      const WCHAR *text)
{
    if (!text || !text[0]) return;
    int at = -1;
    for (int i = 0; i < *count; i++)
        if (wcscmp(hist[i], text) == 0) {
            at = i;
            break;
        }
    int last;
    if (at >= 0) {
        last = at;
    } else {
        last = *count < FIND_HIST_MAX ? (*count)++ : FIND_HIST_MAX - 1;
    }
    for (int i = last; i > 0; i--)
        lstrcpynW(hist[i], hist[i - 1], FIND_TEXT_MAX);
    lstrcpynW(hist[0], text, FIND_TEXT_MAX);
}

static void hist_fill_combo(HWND combo, FindHistRow hist[FIND_HIST_MAX],
                            int count)
{
    /* CB_RESETCONTENT clears the edit text of an editable combo: keep it */
    WCHAR text[FIND_TEXT_MAX];
    int n = GetWindowTextW(combo, text, FIND_TEXT_MAX);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < count; i++)
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)hist[i]);
    if (n > 0) SetWindowTextW(combo, text);
}

static void read_options(void)
{
    F.flags = 0;
    if (SendMessageW(F.btn_case, BM_GETCHECK, 0, 0) == BST_CHECKED)
        F.flags |= BRD_FIND_MATCH_CASE;
    if (SendMessageW(F.btn_word, BM_GETCHECK, 0, 0) == BST_CHECKED)
        F.flags |= BRD_FIND_WHOLE_WORD;
    F.wrap = SendMessageW(F.btn_wrap, BM_GETCHECK, 0, 0) == BST_CHECKED;
    F.live = SendMessageW(F.btn_live, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

/* Find in Selection: the toggle snapshots the pane's stream selection and
 * the pane keeps the range, so every find/count/replace call reads it.
 * A block selection is refused (D7: the range is stream-only). */
static bool pane_stream_span(BrdView *out)
{
    if (!F.pane) return false;
    win_edit_get_view(F.pane, out);
    if (!out->has_selection || out->sel_mode != BRD_SEL_STREAM) return false;
    if (out->sel_row0 > out->sel_row1) return false;
    return out->sel_row0 < out->sel_row1
        || out->sel_col0 < out->sel_col1;
}

static void sel_range_clear(void)
{
    F.in_sel = false;
    memset(&F.sel_range, 0, sizeof F.sel_range);
    if (F.pane) win_edit_set_find_range(F.pane, NULL);
    if (F.btn_sel)
        SendMessageW(F.btn_sel, BM_SETCHECK, BST_UNCHECKED, 0);
}

static bool sel_range_capture(void)
{
    BrdView v;
    if (!pane_stream_span(&v)) return false;
    F.sel_range.active = true;
    F.sel_range.row0 = v.sel_row0;
    F.sel_range.col0 = (uint32_t)v.sel_col0;
    F.sel_range.row1 = v.sel_row1;
    F.sel_range.col1 = (uint32_t)v.sel_col1;
    F.in_sel = true;
    win_edit_set_find_range(F.pane, &F.sel_range);
    return true;
}

/* Keeps the toggle honest: the pane range can disappear under an open
 * widget (Reload, doc swap). */
static void sel_toggle_sync(void)
{
    if (!F.btn_sel) return;
    if (F.in_sel && F.pane) {
        BrdFindRange cur;
        win_edit_get_find_range(F.pane, &cur);
        if (!cur.active) sel_range_clear();
    }
    BrdView v;
    EnableWindow(F.btn_sel, F.in_sel || pane_stream_span(&v));
}

/* A single ordinary character (letter, digit, space or TAB) is almost
 * always an accidental search and would push real queries out of the
 * 16-entry history; a single punctuation or exotic character may be a
 * meaningful query. Multi-unit texts (including surrogate pairs) pass. */
static bool hist_worth_remembering(const WCHAR *text)
{
    if (!text || !text[0]) return false;
    if (text[1] != 0) return true;
    if (text[0] == L'\t') return false;
    WORD type = 0;
    if (!GetStringTypeW(CT_CTYPE1, text, 1, &type)) return true;
    return (type & (C1_ALPHA | C1_DIGIT | C1_SPACE)) == 0;
}

static void remember_find(void)
{
    GetWindowTextW(F.combo_find, F.pattern, FIND_TEXT_MAX);
    if (hist_worth_remembering(F.pattern)) {
        hist_push(F.find_hist, &F.find_hist_count, F.pattern);
        hist_fill_combo(F.combo_find, F.find_hist, F.find_hist_count);
    }
}

static void remember_replace(void)
{
    GetWindowTextW(F.combo_rep, F.replace, FIND_TEXT_MAX);
    if (hist_worth_remembering(F.replace)) {
        hist_push(F.rep_hist, &F.rep_hist_count, F.replace);
        hist_fill_combo(F.combo_rep, F.rep_hist, F.rep_hist_count);
    }
}

/* ── persistence (find.ini through win_find_store) ───────────────────── */

static void hist_from_prefs(const BrdHistEntry *src, int count,
                            FindHistRow dst[FIND_HIST_MAX], int *out)
{
    *out = 0;
    for (int i = 0; i < count && i < FIND_HIST_MAX; i++) {
        int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                    (const char *)src[i].text, src[i].len,
                                    dst[i], FIND_TEXT_MAX - 1);
        if (n > 0) {
            dst[i][n] = 0;
            (*out)++;
        }
    }
}

static void hist_to_prefs(const FindHistRow src[FIND_HIST_MAX], int count,
                          BrdHistEntry *dst, int *out)
{
    *out = 0;
    for (int i = 0; i < count && *out < BRD_HIST_CAP; i++) {
        int wlen = lstrlenW(src[i]);
        if (wlen <= 0) continue;
        char buf[BRD_HIST_TEXT_MAX + 1];
        int bytes = WideCharToMultiByte(CP_UTF8, 0, src[i], wlen, buf,
                                         BRD_HIST_TEXT_MAX, NULL, NULL);
        if (bytes <= 0) continue;   /* does not fit: not remembered */
        dst[*out].len = (uint16_t)bytes;
        memcpy(dst[*out].text, buf, (size_t)bytes);
        (*out)++;
    }
}

static void prefs_load(void)
{
    if (F.prefs_loaded) return;
    F.prefs_loaded = true;

    BrdFindPrefs p;
    brd_find_prefs_init(&p);
    if (g_find_services.prefs_load)
        g_find_services.prefs_load(&p);
    g_saved = p;

    F.flags = p.flags & (BRD_FIND_MATCH_CASE | BRD_FIND_WHOLE_WORD);
    F.wrap = (p.flags & BRD_FIND_PREF_WRAP) != 0;
    F.live = (p.flags & BRD_FIND_PREF_LIVE) != 0;
    hist_from_prefs(p.find, p.find_count, F.find_hist,
                    &F.find_hist_count);
    hist_from_prefs(p.replace, p.replace_count, F.rep_hist,
                    &F.rep_hist_count);
    if (F.find_hist_count > 0)
        lstrcpynW(F.pattern, F.find_hist[0], FIND_TEXT_MAX);

    SendMessageW(F.btn_case, BM_SETCHECK,
                 (F.flags & BRD_FIND_MATCH_CASE) ? BST_CHECKED
                                                : BST_UNCHECKED, 0);
    SendMessageW(F.btn_word, BM_SETCHECK,
                 (F.flags & BRD_FIND_WHOLE_WORD) ? BST_CHECKED
                                                : BST_UNCHECKED, 0);
    SendMessageW(F.btn_wrap, BM_SETCHECK,
                 F.wrap ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(F.btn_live, BM_SETCHECK,
                 F.live ? BST_CHECKED : BST_UNCHECKED, 0);
    InvalidateRect(F.btn_expand, NULL, FALSE);
}

static void prefs_save(void)
{
    if (!F.prefs_loaded) return;

    BrdFindPrefs next;
    brd_find_prefs_init(&next);
    next.flags = F.flags & (BRD_FIND_MATCH_CASE | BRD_FIND_WHOLE_WORD);
    if (F.wrap) next.flags |= BRD_FIND_PREF_WRAP;
    if (F.live) next.flags |= BRD_FIND_PREF_LIVE;
    hist_to_prefs(F.find_hist, F.find_hist_count,
                  next.find, &next.find_count);
    hist_to_prefs(F.rep_hist, F.rep_hist_count,
                  next.replace, &next.replace_count);

    if (brd_find_prefs_equal(&next, &g_saved)) return;
    if (!g_find_services.prefs_save
        || g_find_services.prefs_save(&next))
        g_saved = next;
}

/* ── search actions ──────────────────────────────────────────────────── */

static void cancel_live_timer(void)
{
    if (F.self) KillTimer(F.self, FIND_LIVE_TIMER);
}

static void cancel_hl_timer(void)
{
    if (F.self) KillTimer(F.self, FIND_HL_TIMER);
}

static void clear_highlight(void)
{
    if (F.pane) win_edit_set_find_matches(F.pane, NULL, 0, NULL);
    F.hl_count = 0;
}

/* Remembers the query of the search that is about to run (or just ran):
 * pattern bytes as passed to the search, flags, the Find in Selection range
 * and the pane/document identity. */
static void snap_take(const char *pat, uint32_t len)
{
    F.snap.valid = false;
    if (!F.pane || !pat || !len || len >= sizeof F.snap.pat) return;
    memcpy(F.snap.pat, pat, len);
    F.snap.pat[len] = 0;
    F.snap.len = len;
    F.snap.flags = F.flags;
    F.snap.range = F.sel_range;
    F.snap.pane = F.pane;
    F.snap.doc_id = win_edit_doc_id(F.pane);
    F.snap.valid = true;
}

/* Rebuilds the find overlay from the last executed query. allow_large=false
 * is the live/auto path: above the 8 MiB guard the overlay stays empty. */
static void highlight_now(bool allow_large)
{
    if (!F.open || !F.pane || !F.snap.valid || F.snap.pane != F.pane
        || F.snap.doc_id != win_edit_doc_id(F.pane)) {
        clear_highlight();
        return;
    }
    if (!allow_large && F.hl_max_bytes
        && win_edit_doc_text_bytes(F.pane) > F.hl_max_bytes) {
        clear_highlight();
        return;
    }

    BrdFindMatch *all = NULL;
    int32_t count = 0, total = 0;
    if (!win_edit_find_collect_capped(F.pane, (const uint8_t *)F.snap.pat,
                                      F.snap.len, F.snap.flags,
                                      &F.snap.range, F.hl_cap, &all, &count,
                                      &total)) {
        clear_highlight();
        return;
    }

    BrdFindMatch cur;
    bool has_cur = win_edit_find_current(F.pane, &cur);
    BrdFindOutcome o = { false, 0, 0 };
    bool fresh = has_cur && win_edit_find_state(F.pane, &o) && o.found;
    if (fresh) {
        int32_t known = total;
        int32_t t2 = BRD_FIND_TOTAL_UNKNOWN;
        if (win_edit_find_total_range(F.pane, (const uint8_t *)F.snap.pat,
                                      F.snap.len, F.snap.flags,
                                      &F.snap.range, &t2)
            && t2 >= 0)
            known = t2;
        set_counter_match(o.rank, known);
    } else {
        has_cur = false;
        set_counter_total(total);
    }

    if (count <= 0) {
        free(all);
        all = NULL;
    }
    win_edit_set_find_matches(F.pane, all, count, has_cur ? &cur : NULL);
    F.hl_count = all ? count : 0;
}

static void schedule_highlight(bool allow_large)
{
    if (!F.self || !F.pane) return;
    cancel_hl_timer();
    F.hl_large_ok = allow_large;
    if (!F.headless && SetTimer(F.self, FIND_HL_TIMER, FIND_HL_MS, NULL))
        return;
    highlight_now(allow_large);
}

/* The live path never toasts or writes history: every keystroke would
 * otherwise spam both. The counter is the only feedback. */
static void live_search_now(int32_t anchor_row, uint32_t anchor_col)
{
    cancel_hl_timer();
    if (!F.pane) return;
    char pat[FIND_TEXT_MAX * 4];
    uint32_t plen = read_text_utf8(F.combo_find, pat, (int)sizeof pat);
    if (!plen) {
        set_counter_text(L"\u2014");
        clear_highlight();
        F.snap.valid = false;
        return;
    }
    BrdFindOutcome o;
    win_edit_find_live(F.pane, (const uint8_t *)pat, plen, F.flags, F.wrap,
                       anchor_row, anchor_col, &o);
    if (o.found) find_avoid_occlusion();
    snap_take(pat, plen);
    highlight_now(false);
}

static void schedule_live_search(void)
{
    if (!F.live || !F.open || !F.self) return;
    if (!F.headless && SetTimer(F.self, FIND_LIVE_TIMER, FIND_LIVE_MS, NULL))
        return;
    live_search_now(-1, 0);
}

static void do_search(bool backward, bool restart)
{
    cancel_live_timer();
    cancel_hl_timer();
    if (!F.pane) return;
    char pat[FIND_TEXT_MAX * 4];
    uint32_t plen = read_text_utf8(F.combo_find, pat, (int)sizeof pat);
    if (!plen) {
        set_counter_text(L"\u2014");
        clear_highlight();
        F.snap.valid = false;
        return;
    }
    remember_find();

    BrdFindOutcome o;
    win_edit_find_next(F.pane, (const uint8_t *)pat, plen, F.flags, backward,
                       F.wrap, restart, &o);
    if (o.found) {
        set_counter_match(o.rank, o.total);
        find_avoid_occlusion();
    } else {
        int32_t total = o.total;
        if (total < 0) {
            /* A miss without wrap does not tell "no match at all" from
             * "no more matches"; the rare edge pays one full pass. */
            win_edit_find_total(F.pane, (const uint8_t *)pat, plen, F.flags,
                                &total);
        }
        if (total == 0) {
            set_counter_text(L"No results");
            win_toast_show(L"No matches found.");
        } else {
            win_toast_show(L"No more matches.");
        }
    }
    snap_take(pat, plen);
    highlight_now(true);
}

static void do_replace_one(void)
{
    if (F.replacing || F.confirming) return;
    cancel_live_timer();
    cancel_hl_timer();
    if (!F.pane) return;
    clear_highlight();
    F.snap.valid = false;
    char pat[FIND_TEXT_MAX * 4];
    char rep[FIND_TEXT_MAX * 4];
    uint32_t plen = read_text_utf8(F.combo_find, pat, (int)sizeof pat);
    if (!plen) return;
    uint32_t rlen = read_text_utf8(F.combo_rep, rep, (int)sizeof rep);
    remember_find();
    remember_replace();

    const bool had_range = F.sel_range.active;
    BrdFindOutcome o;
    F.replacing++;
    bool ok = win_edit_replace_one(F.pane, (const uint8_t *)pat, plen,
                                   F.flags, (const uint8_t *)rep, rlen,
                                   F.wrap, &o);
    F.replacing--;
    if (!ok) {
        if (o.found && win_edit_find_hit_multiline(F.pane)) {
            win_toast_show(L"Multi-line: search only.");
            return;
        }
        if (!o.found && o.total == 0) {
            set_counter_text(L"No results");
            win_toast_show(L"No matches found.");
        }
        return;
    }
    if (o.found) {
        set_counter_match(o.rank, o.total);
    } else if (o.total == 0) {
        set_counter_text(L"No results");
    } else {
        win_toast_show(L"No more matches.");
    }
    /* byte columns in the snapshot no longer anchor after an edit */
    sel_range_clear();
    find_avoid_occlusion();
    if (!had_range) {
        snap_take(pat, plen);
        highlight_now(true);
    }
}

static void do_replace_all(void)
{
    if (F.replacing || F.confirming) return;
    cancel_live_timer();
    cancel_hl_timer();
    if (!F.pane) return;
    clear_highlight();
    F.snap.valid = false;
    char pat[FIND_TEXT_MAX * 4];
    char rep[FIND_TEXT_MAX * 4];
    uint32_t plen = read_text_utf8(F.combo_find, pat, (int)sizeof pat);
    if (!plen) return;
    uint32_t rlen = read_text_utf8(F.combo_rep, rep, (int)sizeof rep);
    remember_find();
    remember_replace();

    const bool had_range = F.sel_range.active;
    BrdFindMatch *all = NULL;
    int32_t count = 0;
    bool collected = win_edit_find_collect(F.pane, (const uint8_t *)pat,
                                           plen, F.flags, &all, &count);
    if (!collected) {
        free(all);
        set_counter_text(L"\u2014");
        return;
    }
    if (count == 0) {
        free(all);
        set_counter_text(L"No results");
        win_toast_show(L"No matches found.");
        return;
    }

    for (int32_t i = 0; i < count; i++) {
        if (all[i].end_row != all[i].row) {
            free(all);
            win_toast_show(L"Multi-line: search only.");
            return;
        }
    }

    if (count >= REPLACE_ALL_CONFIRM_MIN) {
        WCHAR content[128];
        swprintf(content, 128, L"Replace %d occurrence(s)?", count);
        TASKDIALOG_BUTTON btns[2] = {
            { 1, L"Replace" },
            { 2, L"Cancel" },
        };
        /* The dialog is modal to the frame, but the popup is owned by it:
         * disable the widget and keep the reentry guard until it closes. */
        F.confirming = true;
        EnableWindow(F.self, FALSE);
        int rc = svc_dialog(NULL, L"Replace All", content, btns, 2, 1, 2);
        EnableWindow(F.self, TRUE);
        F.confirming = false;
        /* The dialog owns focus while it is open: return it to the widget
         * on both confirm and cancel. */
        find_set_focus(F.combo_find);
        if (rc != 1) {
            free(all);
            return;
        }
    }

    int32_t replaced = 0;
    F.replacing++;
    bool replaced_ok = win_edit_replace_matches(F.pane, all, count,
                                                (const uint8_t *)rep, rlen,
                                                &replaced);
    F.replacing--;
    free(all);
    if (!replaced_ok)
        return;

    sel_range_clear();
    WCHAR msg[128];
    swprintf(msg, 128, L"Replaced %d occurrence(s).", replaced);
    win_toast_show(msg);
    if (!had_range) {
        snap_take(pat, plen);
        highlight_now(true);
    } else {
        set_counter_text(L"No results");
    }
}

/* ── layout ──────────────────────────────────────────────────────────── */

static void layout_controls(int w, int h)
{
    (void)h;
    const int pad  = find_scale(4);
    const int gap  = find_scale(4);
    const int row_gap = find_scale(8);
    const int row  = find_scale(28);
    const int chev = find_scale(24);
    const int cnt  = find_scale(120);
    const int tog1 = find_scale(30);
    const int tog2 = find_scale(30);
    const int tog3 = find_scale(30);
    const int tog4 = find_scale(30);
    const int tog5 = find_scale(30);
    const int nav  = find_scale(28);

    int y = pad;
    int x = pad;
    MoveWindow(F.btn_expand, x, y, chev, row, TRUE);
    x += chev + gap;

    /* every item after the combo is preceded by one gap, then the right
     * pad: counter, five toggles, prev, next, close */
    int fixed = gap + cnt + gap + tog1 + gap + tog2 + gap + tog3 + gap
              + tog4 + gap + tog5 + gap + nav + gap + nav + gap + nav;
    int combo_w = w - x - fixed - pad;
    if (combo_w < find_scale(80)) combo_w = find_scale(80);
    MoveWindow(F.combo_find, x, y, combo_w, row, TRUE);
    x += combo_w + gap;

    MoveWindow(F.counter, x, y, cnt, row, TRUE);
    x += cnt + gap;
    MoveWindow(F.btn_case, x, y, tog1, row, TRUE);
    x += tog1 + gap;
    MoveWindow(F.btn_word, x, y, tog2, row, TRUE);
    x += tog2 + gap;
    MoveWindow(F.btn_wrap, x, y, tog3, row, TRUE);
    x += tog3 + gap;
    MoveWindow(F.btn_live, x, y, tog4, row, TRUE);
    x += tog4 + gap;
    MoveWindow(F.btn_sel, x, y, tog5, row, TRUE);
    x += tog5 + gap;
    MoveWindow(F.btn_prev, x, y, nav, row, TRUE);
    x += nav + gap;
    MoveWindow(F.btn_next, x, y, nav, row, TRUE);
    x += nav + gap;
    MoveWindow(F.btn_close, x, y, nav, row, TRUE);

    y += row + row_gap;
    x = pad + chev + gap;
    int all_w = find_scale(96);
    int rep_w = find_scale(80);
    int rep_x = w - pad - all_w - gap - rep_w;
    int rep_combo_w = rep_x - gap - x;
    if (rep_combo_w < find_scale(80)) rep_combo_w = find_scale(80);
    MoveWindow(F.combo_rep, x, y, rep_combo_w, row, TRUE);
    MoveWindow(F.btn_replace, rep_x, y, rep_w, row, TRUE);
    MoveWindow(F.btn_all, w - pad - all_w, y, all_w, row, TRUE);

    int show_rep = F.with_replace ? SW_SHOW : SW_HIDE;
    ShowWindow(F.combo_rep, show_rep);
    ShowWindow(F.btn_replace, show_rep);
    ShowWindow(F.btn_all, show_rep);
}

/* The combo window height includes its drop-down list; keeping it at the
 * row height would leave a one-item list without CB_SETMINVISIBLE (Vista+
 * comctl v6, our Win7 floor). The minimum visible-item count keeps the
 * list usable while the window itself never overlaps the row below — the
 * un-dropped part of a tall combo window paints its own (white) background
 * and would cover the next row and the widget frame. */

static void widget_size(int *out_w, int *out_h)
{
    const int pad  = find_scale(4);
    const int row_gap = find_scale(8);
    const int row  = find_scale(28);
    /* the combo sits optically low in its slot, so the bottom edge needs
     * a little more air than the top one */
    const int pad_bottom = find_scale(8);
    *out_w = find_scale(610);
    *out_h = pad + row + (F.with_replace ? row_gap + row : 0) + pad_bottom;
}

/* Widget origin inside the anchor's CLIENT rect for a dock corner. */
static void widget_origin(const RECT *client, int w, int h,
                          WinFindCorner corner, int *out_x, int *out_y)
{
    bool at_right = corner == WIN_FIND_CORNER_TOP_RIGHT
                 || corner == WIN_FIND_CORNER_BOTTOM_RIGHT;
    bool at_bottom = corner == WIN_FIND_CORNER_BOTTOM_RIGHT
                  || corner == WIN_FIND_CORNER_BOTTOM_LEFT;
    int x = at_right ? client->right - w - find_scale(8)
                     : client->left + find_scale(8);
    int y = at_bottom ? client->bottom - h - find_scale(4)
                      : client->top + find_scale(4);
    if (x < client->left) x = client->left;
    if (y < client->top) y = client->top;
    *out_x = x;
    *out_y = y;
}

static void widget_rect_client(const RECT *client, int w, int h,
                               WinFindCorner corner, RECT *out)
{
    int x, y;
    widget_origin(client, w, h, corner, &x, &y);
    out->left = x;
    out->top = y;
    out->right = x + w;
    out->bottom = y + h;
}

static void widget_relayout(void)
{
    if (!F.self || !F.parent) return;
    F.dpi = svc_dpi();
    sel_toggle_sync();

    int w, h;
    widget_size(&w, &h);

    /* the widget must not cover the scroll bars (they are non-client), so
     * the corner is computed in CLIENT coordinates and moved to the screen */
    HWND anchor = F.pane ? F.pane : find_pane(0);
    RECT client;
    GetClientRect(anchor, &client);
    int cx, cy;
    widget_origin(&client, w, h, F.corner, &cx, &cy);
    POINT origin = { 0, 0 };
    ClientToScreen(anchor, &origin);
    int x = origin.x + cx;
    int y = origin.y + cy;

    RECT cur;
    GetWindowRect(F.self, &cur);
    bool moved = cur.left != x || cur.top != y;
    bool resized = cur.right - cur.left != w || cur.bottom - cur.top != h;
    bool shown = IsWindowVisible(F.self) != 0;
    bool want_show = F.open && !F.headless;
    if (moved || resized || shown != want_show) {
        UINT flags = SWP_NOACTIVATE;
        if (want_show && !shown) flags |= SWP_SHOWWINDOW;
        if (!want_show && shown) flags |= SWP_HIDEWINDOW;
        SetWindowPos(F.self, HWND_TOP, x, y, w, h, flags);
    }

    /* A pure move (window drag) must not re-lay out or repaint: the popup
     * is repositioned on every WM_MOVE, and a full relayout per step makes
     * the layered window flicker. Child controls follow their parent
     * automatically and keep their pixels. */
    if (F.laid_out && !resized && F.laid_w == w && F.laid_h == h
        && F.laid_replace == F.with_replace) {
        if (F.open && !shown)
            InvalidateRect(F.self, NULL, TRUE);
        return;
    }
    /* a popup shown with SWP_SHOWWINDOW may only get its changed area in
     * the update region; the frame must be drawn when it appears or its
     * size changes */
    if (F.open) InvalidateRect(F.self, NULL, TRUE);
    layout_controls(w, h);
    F.laid_out = true;
    F.laid_w = w;
    F.laid_h = h;
    F.laid_replace = F.with_replace;
}

static int64_t rect_overlap_area(const RECT *a, const RECT *b)
{
    LONG l = a->left > b->left ? a->left : b->left;
    LONG t = a->top > b->top ? a->top : b->top;
    LONG r = a->right < b->right ? a->right : b->right;
    LONG btm = a->bottom < b->bottom ? a->bottom : b->bottom;
    if (r <= l || btm <= t) return 0;
    return (int64_t)(r - l) * (int64_t)(btm - t);
}

static bool find_covers_match(void)
{
    if (!F.pane) return false;
    RECT match;
    if (!win_edit_match_rect(F.pane, &match)) return false;

    RECT client;
    GetClientRect(F.pane, &client);
    int w, h;
    widget_size(&w, &h);

    int gap = find_scale(4);
    RECT inflated = { match.left - gap, match.top - gap,
                      match.right + gap, match.bottom + gap };
    RECT wr;
    widget_rect_client(&client, w, h, F.corner, &wr);
    return rect_overlap_area(&wr, &inflated) > 0;
}

/* The current match must stay visible: when the widget covers it, move
 * the widget to the nearest free corner. Text, scroll and layout stay
 * untouched — a short document cannot be scrolled out of trouble. */
static void find_move_off_match(const RECT *match)
{
    RECT client;
    GetClientRect(F.pane, &client);
    int w, h;
    widget_size(&w, &h);

    int gap = find_scale(4);
    RECT inflated = { match->left - gap, match->top - gap,
                      match->right + gap, match->bottom + gap };

    RECT cur;
    widget_rect_client(&client, w, h, F.corner, &cur);
    int64_t cur_area = rect_overlap_area(&cur, &inflated);
    if (cur_area == 0) return;

    /* mirrors first (smallest jump), then the diagonal */
    WinFindCorner candidates[3];
    switch (F.corner) {
    case WIN_FIND_CORNER_TOP_RIGHT:
        candidates[0] = WIN_FIND_CORNER_BOTTOM_RIGHT;
        candidates[1] = WIN_FIND_CORNER_TOP_LEFT;
        candidates[2] = WIN_FIND_CORNER_BOTTOM_LEFT;
        break;
    case WIN_FIND_CORNER_BOTTOM_RIGHT:
        candidates[0] = WIN_FIND_CORNER_TOP_RIGHT;
        candidates[1] = WIN_FIND_CORNER_BOTTOM_LEFT;
        candidates[2] = WIN_FIND_CORNER_TOP_LEFT;
        break;
    case WIN_FIND_CORNER_TOP_LEFT:
        candidates[0] = WIN_FIND_CORNER_BOTTOM_LEFT;
        candidates[1] = WIN_FIND_CORNER_TOP_RIGHT;
        candidates[2] = WIN_FIND_CORNER_BOTTOM_RIGHT;
        break;
    default:
        candidates[0] = WIN_FIND_CORNER_TOP_LEFT;
        candidates[1] = WIN_FIND_CORNER_BOTTOM_RIGHT;
        candidates[2] = WIN_FIND_CORNER_TOP_RIGHT;
        break;
    }

    WinFindCorner best = F.corner;
    int64_t best_area = cur_area;
    for (int i = 0; i < 3; i++) {
        RECT r;
        widget_rect_client(&client, w, h, candidates[i], &r);
        int64_t area = rect_overlap_area(&r, &inflated);
        if (area == 0) {
            best = candidates[i];
            break;
        }
        if (area < best_area) {
            best = candidates[i];
            best_area = area;
        }
    }
    if (best != F.corner) {
        F.corner = best;
        widget_relayout();
    }
}

static void find_avoid_occlusion(void)
{
    if (!F.inited || !F.open || !F.pane) return;

    RECT match;
    if (g_avoid_occlusion && win_edit_match_rect(F.pane, &match))
        find_move_off_match(&match);
    /* refresh even without a match: a stale dim must clear */
    find_update_alpha();
}

/* ── window proc ─────────────────────────────────────────────────────── */

static void on_toggle(void)
{
    read_options();
    cancel_hl_timer();
    char pat[FIND_TEXT_MAX * 4];
    if (read_text_utf8(F.combo_find, pat, (int)sizeof pat) > 0)
        do_search(false, true);   /* re-evaluate the current match */
}

static void toggle_expand(void)
{
    F.with_replace = !F.with_replace;
    InvalidateRect(F.btn_expand, NULL, FALSE);
    widget_relayout();
    find_avoid_occlusion();
}

/* Owner-draw chevron: a text glyph sits low in its em box, so the two
 * strokes are drawn geometrically centered instead. */
static void draw_expand_button(const DRAWITEMSTRUCT *dis)
{
    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;

    if (win_chrome_is_dark()) {
        /* The system button themes paint light-styled; use the chrome
         * palette instead. */
        FillRect(dc, &rc, pressed ? win_chrome_hot_brush()
                                  : win_chrome_ctrl_brush());
        FrameRect(dc, &rc, win_chrome_edge_brush());
    } else {
        HTHEME theme = OpenThemeData(dis->hwndItem, L"BUTTON");
        if (theme) {
            DrawThemeBackground(theme, dc, BP_PUSHBUTTON,
                                pressed ? PBS_PRESSED : PBS_NORMAL, &rc,
                                NULL);
            CloseThemeData(theme);
        } else {
            DrawFrameControl(dc, &rc, DFC_BUTTON,
                             DFCS_BUTTONPUSH | (pressed ? DFCS_PUSHED : 0));
        }
    }

    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    if (pressed) {
        cx += 1;
        cy += 1;
    }
    COLORREF glyph = win_chrome_is_dark()
        ? win_chrome_colors()->text
        : GetSysColor(COLOR_BTNTEXT);
    HPEN pen = CreatePen(PS_SOLID, 2, glyph);
    HGDIOBJ old = SelectObject(dc, pen);
    if (F.with_replace) {
        MoveToEx(dc, cx - 4, cy - 2, NULL);
        LineTo(dc, cx, cy + 2);
        LineTo(dc, cx + 4, cy - 2);
    } else {
        MoveToEx(dc, cx - 2, cy - 4, NULL);
        LineTo(dc, cx + 2, cy);
        LineTo(dc, cx - 2, cy + 4);
    }
    SelectObject(dc, old);
    DeleteObject(pen);
}

static LRESULT CALLBACK find_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CTLCOLORSTATIC:
        if (win_chrome_is_dark()) {
            SetBkColor((HDC)wp, win_chrome_colors()->ctrl);
            SetTextColor((HDC)wp, win_chrome_colors()->text);
            return (LRESULT)win_chrome_ctrl_brush();
        }
        SetBkColor((HDC)wp, GetSysColor(COLOR_BTNFACE));
        SetTextColor((HDC)wp, GetSysColor(COLOR_BTNTEXT));
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);

    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (id == IDOK) {
            HWND f = find_focus();
            bool on_replace = f && (f == F.combo_rep
                                    || IsChild(F.combo_rep, f));
            bool shift = !F.headless && (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            bool ctrl = !F.headless && (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (on_replace && !shift && !ctrl)
                do_replace_one();
            else if (ctrl)
                do_replace_one();
            else
                do_search(shift, false);
            return 0;
        }
        if (id == IDCANCEL) {
            win_find_close();
            return 0;
        }
        find_update_alpha();
        switch (id) {
        case FC_FIND:
            if (code == CBN_EDITCHANGE || code == CBN_SELCHANGE) {
                cancel_hl_timer();
                if (F.pane) win_edit_find_clear(F.pane);
                char now[FIND_TEXT_MAX * 4];
                uint32_t nl = read_text_utf8(F.combo_find, now,
                                             (int)sizeof now);
                if (!F.snap.valid || nl != F.snap.len
                    || memcmp(now, F.snap.pat, nl) != 0) {
                    /* the box no longer shows the last searched query */
                    clear_highlight();
                    F.snap.valid = false;
                }
                update_action_buttons();
                if (F.live) {
                    F.typed = true;
                    schedule_live_search();
                } else if (code == CBN_EDITCHANGE) {
                    set_counter_text(L"\u2014");
                }
            }
            return 0;
        case FC_REPLACE:
            return 0;
        case FC_CASE:
        case FC_WORD:
        case FC_WRAP:
        case FC_LIVE:
            if (code == BN_CLICKED) on_toggle();
            return 0;
        case FC_SEL:
            if (code == BN_CLICKED) {
                cancel_hl_timer();
                bool on = SendMessageW(F.btn_sel, BM_GETCHECK, 0, 0)
                          == BST_CHECKED;
                if (on && !sel_range_capture()) {
                    sel_range_clear();
                    win_toast_show(L"Select some text first.");
                } else if (!on) {
                    sel_range_clear();
                }
                sel_toggle_sync();
                update_action_buttons();
                if (F.live) schedule_live_search();
            }
            return 0;
        case FC_PREV:
            if (code == BN_CLICKED) do_search(true, false);
            return 0;        case FC_NEXT:
            if (code == BN_CLICKED) do_search(false, false);
            return 0;
        case FC_REPLACE_ONE:
            if (code == BN_CLICKED) do_replace_one();
            return 0;
        case FC_REPLACE_ALL:
            if (code == BN_CLICKED) do_replace_all();
            return 0;
        case FC_EXPAND:
            if (code == BN_CLICKED) toggle_expand();
            return 0;
        case FC_CLOSE:
            if (code == BN_CLICKED) win_find_close();
            return 0;
        default:
            return 0;
        }
    }

    case WM_TIMER:
        if (wp == FIND_LIVE_TIMER) {
            KillTimer(wnd, FIND_LIVE_TIMER);
            live_search_now(-1, 0);
            return 0;
        }
        if (wp == FIND_HL_TIMER) {
            KillTimer(wnd, FIND_HL_TIMER);
            highlight_now(F.hl_large_ok);
            return 0;
        }
        break;

    case WM_DRAWITEM: {
        const DRAWITEMSTRUCT *dis = (const DRAWITEMSTRUCT *)lp;
        if (dis && dis->CtlID == FC_EXPAND) draw_expand_button(dis);
        return TRUE;
    }

    case WM_ERASEBKGND:
        return 1;   /* the whole client is repainted in WM_PAINT */

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(wnd, &ps);
        RECT rc;
        GetClientRect(wnd, &rc);
        if (win_chrome_is_dark()) {
            FillRect(dc, &rc, win_chrome_dlg_brush());
            FrameRect(dc, &rc, win_chrome_edge_brush());
        } else {
            FillRect(dc, &rc, GetSysColorBrush(COLOR_BTNFACE));
            FrameRect(dc, &rc, GetSysColorBrush(COLOR_BTNSHADOW));
        }
        EndPaint(wnd, &ps);
        return 0;
    }

    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ACTIVATE:
    case WM_ACTIVATEAPP:
        find_update_alpha();
        break;

    case WM_CLOSE:
        win_find_close();
        return 0;

    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_CLOSE) {
            win_find_close();
            return 0;
        }
        break;

    case WM_NCDESTROY: {
        bool headless = F.headless;
        HWND parent = F.parent;
        cancel_live_timer();
        cancel_hl_timer();
        clear_highlight();
        win_edit_set_find_open(find_pane(0), false);
        win_edit_set_find_open(find_pane(1), false);
        if (F.font) DeleteObject(F.font);
        memset(&F, 0, sizeof F);
        F.headless = headless;
        F.parent = parent;
        break;
    }

    default:
        break;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

/* ── control creation ────────────────────────────────────────────────── */

/* A failed build leaves no half-created widget behind: the popup owns the
 * controls and the tooltip, so destroying it is enough. The headless flag
 * belongs to the test harness, not to the widget instance. */
static void widget_abandon(void)
{
    bool headless = F.headless;
    cancel_live_timer();
    cancel_hl_timer();
    if (F.self) DestroyWindow(F.self);
    if (F.font) DeleteObject(F.font);
    memset(&F, 0, sizeof F);
    F.headless = headless;
}

static bool g_fail_init_pending;
static bool g_init_failing;

static HWND make_control(const WCHAR *cls, const WCHAR *text, DWORD style,
                         int id)
{
    if (g_init_failing) {
        g_init_failing = false;
        return NULL;
    }
    HWND h = CreateWindowExW(0, cls, text,
                             WS_CHILD | style, 0, 0, 10, 10,
                             F.self, (HMENU)(INT_PTR)id, svc_instance(), NULL);
    if (h && F.font) SendMessageW(h, WM_SETFONT, (WPARAM)F.font, TRUE);
    return h;
}

static void add_tool(HWND ctl, const WCHAR *text)
{
    if (!F.tooltip || !ctl) return;
    TOOLINFOW ti;
    memset(&ti, 0, sizeof ti);
    ti.cbSize   = sizeof ti;
    ti.uFlags   = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd     = F.self;
    ti.uId      = (UINT_PTR)ctl;
    ti.lpszText = (WCHAR *)text;
    SendMessageW(F.tooltip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
}

bool win_find_init(HWND parent, HINSTANCE inst)
{
    if (F.inited) return true;
    bool headless = F.headless;
    bool fail_once = g_fail_init_pending;
    const int32_t hl_cap = F.hl_cap > 0 ? F.hl_cap : FIND_HL_CAP;
    const size_t hl_max = F.hl_max_bytes > 0 ? F.hl_max_bytes
                                             : FIND_HL_MAX_BYTES;
    g_fail_init_pending = false;
    g_parent = parent;
    g_inst = inst;
    memset(&F, 0, sizeof F);
    F.headless = headless;
    F.parent = parent;
    F.hl_cap = hl_cap;
    F.hl_max_bytes = hl_max;

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize        = sizeof wc;
    wc.lpfnWndProc   = find_proc;
    wc.hInstance     = inst;
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = FIND_WND_CLASS;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;

    DWORD ex_style = WS_EX_TOOLWINDOW | WS_EX_LAYERED;
    if (F.headless) ex_style |= WS_EX_NOACTIVATE;
    F.self = CreateWindowExW(ex_style, FIND_WND_CLASS,
                             NULL, WS_POPUP, 0, 0, 0, 0, parent, NULL, inst,
                             NULL);
    if (!F.self) return false;

    NONCLIENTMETRICSW ncm;
    memset(&ncm, 0, sizeof ncm);
    ncm.cbSize = sizeof ncm;
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0))
        F.font = CreateFontIndirectW(&ncm.lfMessageFont);

    DWORD tip_ex = WS_EX_TOPMOST;
    if (F.headless) tip_ex |= WS_EX_NOACTIVATE;
    F.tooltip = CreateWindowExW(tip_ex, TOOLTIPS_CLASSW, NULL,
                                WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                0, 0, 0, 0, F.self, NULL, inst, NULL);

    g_init_failing = fail_once;
    F.btn_expand = make_control(L"BUTTON", NULL,
                                WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW
                                    | BS_NOTIFY,
                                FC_EXPAND);
    F.combo_find = make_control(L"COMBOBOX", NULL,
                                WS_VISIBLE | WS_TABSTOP | WS_VSCROLL
                                    | CBS_DROPDOWN | CBS_AUTOHSCROLL,
                                FC_FIND);
    F.counter    = make_control(L"STATIC", L"\u2014",
                                WS_VISIBLE | SS_CENTERIMAGE | SS_LEFTNOWORDWRAP,
                                FC_COUNTER);
    F.btn_case   = make_control(L"BUTTON", L"Aa",
                                WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX
                                    | BS_PUSHLIKE | BS_NOTIFY,
                                FC_CASE);
    F.btn_word   = make_control(L"BUTTON", L"ab",
                                WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX
                                    | BS_PUSHLIKE | BS_NOTIFY,
                                FC_WORD);
    F.btn_wrap   = make_control(L"BUTTON", L"\u21BB",
                                WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX
                                    | BS_PUSHLIKE | BS_NOTIFY,
                                FC_WRAP);
    F.btn_live   = make_control(L"BUTTON", L"\u21AF",
                                WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX
                                    | BS_PUSHLIKE | BS_NOTIFY,
                                FC_LIVE);
    F.btn_sel    = make_control(L"BUTTON", L"\u25AD",
                                WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX
                                    | BS_PUSHLIKE | BS_NOTIFY,
                                FC_SEL);
    F.btn_prev   = make_control(L"BUTTON", L"\u25B2",
                                WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON
                                    | BS_NOTIFY,
                                FC_PREV);
    F.btn_next   = make_control(L"BUTTON", L"\u25BC",
                                WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON
                                    | BS_NOTIFY,
                                FC_NEXT);
    F.btn_close  = make_control(L"BUTTON", L"\u2716",
                                WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON
                                    | BS_NOTIFY,
                                FC_CLOSE);
    F.combo_rep  = make_control(L"COMBOBOX", NULL,
                                WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWN
                                    | CBS_AUTOHSCROLL,
                                FC_REPLACE);
    F.btn_replace = make_control(L"BUTTON", L"Replace",
                                 WS_TABSTOP | BS_PUSHBUTTON | BS_NOTIFY,
                                 FC_REPLACE_ONE);
    F.btn_all     = make_control(L"BUTTON", L"Replace All",
                                 WS_TABSTOP | BS_PUSHBUTTON | BS_NOTIFY,
                                 FC_REPLACE_ALL);

    if (!F.combo_find || !F.combo_rep || !F.counter || !F.btn_case
        || !F.btn_word || !F.btn_wrap || !F.btn_live || !F.btn_sel
        || !F.btn_prev || !F.btn_next || !F.btn_replace || !F.btn_all
        || !F.btn_expand || !F.btn_close) {
        g_init_failing = false;
        widget_abandon();
        return false;
    }

    SendMessageW(F.combo_find, CB_LIMITTEXT, FIND_TEXT_MAX - 1, 0);
    SendMessageW(F.combo_rep, CB_LIMITTEXT, FIND_TEXT_MAX - 1, 0);
    SendMessageW(F.combo_find, CB_SETMINVISIBLE, 12, 0);
    SendMessageW(F.combo_rep, CB_SETMINVISIBLE, 12, 0);
    update_action_buttons();

    add_tool(F.btn_case, L"Match Case (Alt+C)");
    add_tool(F.btn_word, L"Match Whole Word (Alt+W)");
    add_tool(F.btn_wrap, L"Wrap Around (Alt+O)");
    add_tool(F.btn_live, L"Search As You Type (Alt+T)");
    add_tool(F.btn_sel, L"Find In Selection");
    add_tool(F.btn_expand, L"Show Replace");
    add_tool(F.btn_close, L"Close (Esc)");

    F.dpi = svc_dpi();
    F.inited = true;
    return true;
}

void win_find_destroy(void)
{
    cancel_live_timer();
    cancel_hl_timer();
    if (F.typed) remember_find();
    prefs_save();
    clear_highlight();
    if (F.self) DestroyWindow(F.self);
    if (F.font) DeleteObject(F.font);
    memset(&F, 0, sizeof F);
    g_parent = NULL;
    g_inst = NULL;
}

/* ── frame API ───────────────────────────────────────────────────────── */

bool win_find_is_open(void)
{
    return F.inited && F.open;
}

void win_find_apply_theme(void)
{
    if (!F.inited) return;
    win_chrome_theme_window(F.self);
    win_chrome_theme_window(F.tooltip);
    /* The combo's edit child keeps its previous text colors on a live theme
     * switch: the popup-wide redraw reaches the combo but not its edit. */
    if (F.combo_find) {
        COMBOBOXINFO ci;
        memset(&ci, 0, sizeof ci);
        ci.cbSize = sizeof ci;
        if (GetComboBoxInfo(F.combo_find, &ci) && ci.hwndItem)
            InvalidateRect(ci.hwndItem, NULL, TRUE);
    }
    InvalidateRect(F.self, NULL, TRUE);
}

void win_find_layout(HWND parent)
{
    if (!F.inited) return;
    if (parent) F.parent = parent;
    widget_relayout();
    find_avoid_occlusion();
}

/* Any edit drifts the snapshot's byte columns: drop the toggle. The
 * widget's own replace calls keep it until they return (the advance inside
 * a replace must still stay in the selection). */
void win_find_on_doc_changed(void)
{
    if (!F.inited || F.replacing) return;
    cancel_hl_timer();
    clear_highlight();
    if (F.in_sel) {
        /* the snapshot's byte range no longer anchors after the edit */
        sel_range_clear();
        F.snap.valid = false;
        return;
    }
    if (F.open && F.snap.valid) schedule_highlight(false);
}

static void find_target_pane(HWND pane)
{
    if (F.pane && F.pane != pane) {
        win_edit_set_find_matches(F.pane, NULL, 0, NULL);
        F.hl_count = 0;
        F.snap.valid = false;
    }
    F.pane = pane;
}

void win_find_set_avoid_occlusion(bool on)
{
    if (g_avoid_occlusion == on) return;
    g_avoid_occlusion = on;
    if (!F.inited || !F.open) return;
    if (!on) {
        F.corner = WIN_FIND_CORNER_TOP_RIGHT;
        widget_relayout();
    }
    find_avoid_occlusion();
}

void win_find_set_pane(HWND pane)
{
    if (!F.inited || !pane) return;
    cancel_hl_timer();
    if (F.open && F.pane && F.pane != pane) {
        win_edit_set_find_open(F.pane, false);
        win_edit_set_find_open(pane, true);
    }
    if (F.pane != pane) sel_range_clear();
    find_target_pane(pane);
    if (F.headless && F.headless_focus
        && (F.headless_focus == F.self
            || IsChild(F.self, F.headless_focus)))
        F.headless_focus = pane;
    if (F.open) {
        widget_relayout();
        counter_from_pane();
        find_avoid_occlusion();
    }
}

void win_find_open(HWND pane, bool with_replace)
{
    if (!F.inited) {
        if (!g_parent || !g_inst) return;
        if (!win_find_init(g_parent, g_inst)) return;
    }
    cancel_hl_timer();
    find_target_pane(pane);
    prefs_load();

    bool just_opened = !F.open;
    int32_t pre_row = -1;
    uint32_t pre_col = 0;
    if (just_opened) {
        /* fill the dropdowns first: CB_RESETCONTENT also clears the edit
         * text of an editable combo */
        hist_fill_combo(F.combo_find, F.find_hist, F.find_hist_count);
        hist_fill_combo(F.combo_rep, F.rep_hist, F.rep_hist_count);

        WCHAR pre[257];
        size_t n = win_edit_find_prefill(pane, pre, 257, &pre_row, &pre_col);
        if (n > 0)
            SetWindowTextW(F.combo_find, pre);
        else if (F.pattern[0])
            SetWindowTextW(F.combo_find, F.pattern);
        /* the replacement field starts empty: the last used text is one
         * click away in the dropdown */
        F.replace[0] = 0;
        SetWindowTextW(F.combo_rep, L"");

        F.open = true;
        F.typed = false;
        F.corner = WIN_FIND_CORNER_TOP_RIGHT;
        win_edit_set_find_open(pane, true);
        counter_from_pane();
        update_action_buttons();
        sel_toggle_sync();
    }
    bool was_replace = F.with_replace;
    F.with_replace = with_replace;
    if (F.with_replace != was_replace)
        InvalidateRect(F.btn_expand, NULL, FALSE);
    F.dpi = svc_dpi();
    find_apply_alpha(255);
    widget_relayout();
    find_avoid_occlusion();
    /* VSCode parity: an open widget with search-as-you-type already shows
     * the count; the prefill anchor keeps the seeded word as the match. */
    if (just_opened && F.live)
        live_search_now(pre_row, pre_col);
    find_set_focus(F.combo_find);
    SendMessageW(F.combo_find, CB_SETEDITSEL, 0, MAKELPARAM(0, -1));
    win_log(WIN_LOG_INFO, "find: widget open (replace %d, pane %d)",
            F.with_replace ? 1 : 0,
            (int)(F.pane == find_pane(1)));
}

void win_find_close(void)
{
    if (!F.inited || !F.open) return;
    cancel_live_timer();
    cancel_hl_timer();
    clear_highlight();
    F.snap.valid = false;
    sel_range_clear();
    /* the live query was actually searched: keep it for F3 and history */
    if (F.typed) {
        remember_find();
        F.typed = false;
    }
    F.open = false;
    ShowWindow(F.self, SW_HIDE);
    win_edit_set_find_open(find_pane(0), false);
    win_edit_set_find_open(find_pane(1), false);
    if (F.pane) find_set_focus(F.pane);
    prefs_save();
    win_log(WIN_LOG_INFO, "find: widget closed");
}

void win_find_repeat(HWND pane, bool backward)
{
    if (!F.inited) return;
    find_target_pane(pane);
    /* an open widget searches whatever is typed, not the last committed
     * pattern: F3 must not overwrite the live query */
    if (F.open) {
        do_search(backward, false);
        return;
    }
    if (!F.pattern[0]) {
        win_find_open(pane, false);
        return;
    }
    SetWindowTextW(F.combo_find, F.pattern);
    do_search(backward, false);
}

static void toggle_button(HWND btn);

bool win_find_dialog_message(MSG *msg)
{
    if (!F.inited || !F.open || !msg) return false;
    HWND f = find_focus();
    if (!f || (f != F.self && !IsChild(F.self, f))) return false;

    /* option mnemonics: the toggle labels are the VSCode glyphs, so they
     * carry no '&' accelerators of their own */
    if (msg->message == WM_SYSKEYDOWN
        && (msg->lParam & (1L << 29)) != 0) {
        switch (msg->wParam) {
        case 'C': toggle_button(F.btn_case); return true;
        case 'W': toggle_button(F.btn_word); return true;
        case 'O': toggle_button(F.btn_wrap); return true;
        case 'T': toggle_button(F.btn_live); return true;
        default: break;
        }
    }
    return IsDialogMessageW(F.self, msg) != 0;
}

/* ── test seams ──────────────────────────────────────────────────────── */

void win_find_debug_set_text(const WCHAR *find_text, const WCHAR *replace_text)
{
    if (!F.inited) return;
    if (find_text) SetWindowTextW(F.combo_find, find_text);
    if (replace_text) SetWindowTextW(F.combo_rep, replace_text);
    update_action_buttons();
}

void win_find_debug_type(const WCHAR *find_text)
{
    if (!F.inited || !find_text) return;
    SetWindowTextW(F.combo_find, find_text);
    SendMessageW(F.self, WM_COMMAND,
                 MAKEWPARAM(FC_FIND, CBN_EDITCHANGE), (LPARAM)F.combo_find);
}

bool win_find_debug_live(void)
{
    return F.inited && F.live;
}

/* Drives the Find in Selection toggle through the same capture path the
 * checkbox uses; returns the effective state. */
bool win_find_debug_in_selection(bool on)
{
    if (!F.inited) return false;
    if (on) {
        if (!sel_range_capture()) {
            sel_range_clear();
            return false;
        }
    } else {
        sel_range_clear();
    }
    sel_toggle_sync();
    return F.in_sel;
}

bool win_find_debug_selection_range(BrdFindRange *out)
{
    if (!F.inited || !F.in_sel) {
        if (out) memset(out, 0, sizeof *out);
        return false;
    }
    if (out) *out = F.sel_range;
    return true;
}

bool win_find_debug_enabled(int button)
{
    if (!F.inited) return false;
    HWND hwnd = NULL;
    switch (button) {
    case WIN_FIND_BTN_PREV:        hwnd = F.btn_prev;    break;
    case WIN_FIND_BTN_NEXT:        hwnd = F.btn_next;    break;
    case WIN_FIND_BTN_REPLACE_ONE: hwnd = F.btn_replace; break;
    case WIN_FIND_BTN_REPLACE_ALL: hwnd = F.btn_all;     break;
    default: return false;
    }
    return hwnd && IsWindowEnabled(hwnd);
}

bool win_find_debug_widget_enabled(void)
{
    return F.inited && F.self && IsWindowEnabled(F.self);
}

static void toggle_button(HWND btn)
{
    LRESULT st = SendMessageW(btn, BM_GETCHECK, 0, 0);
    SendMessageW(btn, BM_SETCHECK,
                 st == BST_CHECKED ? BST_UNCHECKED : BST_CHECKED, 0);
    on_toggle();
}

static void debug_toggle(HWND btn)
{
    toggle_button(btn);
}

void win_find_debug_exec(int cmd)
{
    if (!F.inited) return;
    switch (cmd) {
    case WIN_FIND_CMD_NEXT:         do_search(false, false); break;
    case WIN_FIND_CMD_PREV:         do_search(true, false);  break;
    case WIN_FIND_CMD_REPLACE_ONE:  do_replace_one();        break;
    case WIN_FIND_CMD_REPLACE_ALL:  do_replace_all();        break;
    case WIN_FIND_CMD_TOGGLE_CASE:  debug_toggle(F.btn_case); break;
    case WIN_FIND_CMD_TOGGLE_WORD:  debug_toggle(F.btn_word); break;
    case WIN_FIND_CMD_TOGGLE_WRAP:  debug_toggle(F.btn_wrap); break;
    case WIN_FIND_CMD_TOGGLE_LIVE:  debug_toggle(F.btn_live); break;
    case WIN_FIND_CMD_TOGGLE_EXPAND:
        toggle_expand();
        break;
    case WIN_FIND_CMD_ESCAPE:       win_find_close(); break;
    case WIN_FIND_CMD_CLOSE:
        if (F.btn_close) SendMessageW(F.btn_close, BM_CLICK, 0, 0);
        break;
    default: break;
    }
}

int win_find_debug_counter(WCHAR *out, int cap)
{
    if (!F.inited || !out || cap <= 0) return 0;
    return GetWindowTextW(F.counter, out, cap);
}

int win_find_debug_text(WCHAR *find_out, int cap, WCHAR *rep_out, int rep_cap)
{
    if (!F.inited) return 0;
    int n = 0;
    if (find_out && cap > 0)
        n = GetWindowTextW(F.combo_find, find_out, cap);
    if (rep_out && rep_cap > 0)
        GetWindowTextW(F.combo_rep, rep_out, rep_cap);
    return n;
}

int win_find_debug_hist(int replace_list, int index, WCHAR *out, int cap)
{
    if (!F.inited || !out || cap <= 0) return 0;
    FindHistRow *hist = replace_list ? F.rep_hist : F.find_hist;
    int count = replace_list ? F.rep_hist_count : F.find_hist_count;
    if (index < 0 || index >= count) {
        out[0] = 0;
        return 0;
    }
    lstrcpynW(out, hist[index], cap);
    return lstrlenW(out);
}

int win_find_debug_combo_count(int replace_list)
{
    if (!F.inited) return 0;
    return (int)SendMessageW(replace_list ? F.combo_rep : F.combo_find,
                             CB_GETCOUNT, 0, 0);
}

int win_find_debug_combo_item(int replace_list, int index, WCHAR *out,
                              int cap)
{
    if (!F.inited || !out || cap <= 0 || index < 0) return 0;
    HWND combo = replace_list ? F.combo_rep : F.combo_find;
    LRESULT len = SendMessageW(combo, CB_GETLBTEXTLEN, (WPARAM)index, 0);
    if (len < 0 || len >= cap) {
        out[0] = 0;
        return 0;
    }
    SendMessageW(combo, CB_GETLBTEXT, (WPARAM)index, (LPARAM)out);
    return (int)len;
}

int win_find_debug_corner(void)
{
    return F.inited ? (int)F.corner : -1;
}

int win_find_debug_alpha(void)
{
    return F.inited ? (int)F.alpha : -1;
}

int32_t win_find_debug_highlight_count(void)
{
    return F.inited ? F.hl_count : -1;
}

void win_find_debug_set_highlight_cap(int32_t cap)
{
    F.hl_cap = cap > 0 ? cap : FIND_HL_CAP;
}

void win_find_debug_set_highlight_max_bytes(unsigned long long bytes)
{
    F.hl_max_bytes = bytes ? (size_t)bytes : (size_t)FIND_HL_MAX_BYTES;
}

bool win_find_debug_rect(RECT *out)
{
    if (!F.inited || !F.open || !F.pane || !out) return false;
    RECT client;
    GetClientRect(F.pane, &client);
    int w, h;
    widget_size(&w, &h);
    widget_rect_client(&client, w, h, F.corner, out);
    return true;
}

void win_find_set_headless(bool on)
{
    F.headless = on;
    F.headless_focus = NULL;
    HWND wins[2] = { F.self, F.tooltip };
    for (int i = 0; i < 2; i++) {
        if (!wins[i]) continue;
        LONG_PTR ex = GetWindowLongPtrW(wins[i], GWL_EXSTYLE);
        if (on)
            ex |= WS_EX_NOACTIVATE;
        else
            ex &= ~WS_EX_NOACTIVATE;
        SetWindowLongPtrW(wins[i], GWL_EXSTYLE, ex);
    }
    find_update_alpha();
}

bool win_find_debug_visible(void)
{
    return F.self && IsWindowVisible(F.self) != 0;
}

bool win_find_debug_popup_noactivate(void)
{
    return F.self
        && (GetWindowLongPtrW(F.self, GWL_EXSTYLE) & WS_EX_NOACTIVATE) != 0;
}

/* Fault injection for the partial-build path: the next init fails one
 * control creation. The order is one-shot and never outlives that init. */
void win_find_debug_fail_init_once(void)
{
    g_fail_init_pending = true;
}

/* The class is the truth, not F.self: a half-created widget that dropped
 * its handle without destroying the window must still be visible here.
 * The pid filter keeps the check hermetic when another bred4 instance is
 * running on the same desktop. */
bool win_find_debug_widget_alive(void)
{
    DWORD self_pid = GetCurrentProcessId();
    HWND w = NULL;
    while ((w = FindWindowExW(NULL, w, FIND_WND_CLASS, NULL)) != NULL) {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid == self_pid) return true;
    }
    return false;
}

HWND win_find_debug_popup(void)
{
    return F.inited ? F.self : NULL;
}

bool win_find_debug_focus_find_field(void)
{
    HWND f = find_focus();
    return f && (f == F.combo_find || IsChild(F.combo_find, f));
}

void win_find_debug_clear_focus(void)
{
    if (!F.headless) return;
    F.headless_focus = NULL;
    find_update_alpha();
}
