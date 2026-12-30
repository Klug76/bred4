#include "tty_app.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/brd_oom.h"
#include "platform/tty/tty_clip_exec.h"
#include "platform/tty/tty_diag.h"
#include "platform/tty/tty_keys.h"
#include "platform/tty/tty_render.h"
#include "platform/tty/tty_scan.h"
#include "platform/tty/tty_signal.h"
#include "platform/tty/tty_vmem.h"

/*
 * The loop (plan §1): winch → resize, drain reads → decode → dispatch,
 * seal tick, budgeted background scan quants, a frame when dirty, then
 * wait; a wait timeout flushes a bare ESC. EOF exits without the save
 * prompt (nobody is left to answer it).
 */

#define TTY_IDLE_MS        16    /* input/scan work pending */
#define TTY_IDLE_SLOW_MS   120   /* nothing pending: battery-friendly */
#define TTY_PASTE_IDLE_US  2000000ull /* an unterminated paste expires */
#define TTY_SCAN_BUDGET_MS 2   /* win SCAN_BUDGET_MS */
#define TTY_POOL_MB        512 /* win_main.c parity */

static void app_oom_report(const char *source, const char *site,
                           size_t bytes, const char *detail)
{
    tty_diag_eprintf("br4: out of memory (%s %s %zu bytes%s%s)\n", source,
                     site, bytes, detail ? ": " : "", detail ? detail : "");
}

/* ── BrdEditEnv seams ───────────────────────────────────────────────── */

static void env_on_caret(void *ud)
{
    ((TtyPaneTag *)ud)->app->needs_paint = true;
}

void tty_app_note_replaced(BrdTtyApp *a, int pane, const BrdEditInfo *ei)
{
    if (!a || !ei) return;
    if (pane != 0 && pane != 1) pane = a->pane;
    a->mark_latch = false;
    tty_recovery_note_edit(a);
    BrdEditNote note = { ei, ei };
    brd_edit_apply_foreign(&a->edit[pane], &note, &a->vp_reveal[pane]);
    if (a->split)
        brd_edit_apply_foreign(&a->edit[pane ^ 1], &note,
                               &a->vp_reveal[pane ^ 1]);
    a->needs_paint = true;
}

/* The owner pane's edit fans out to the sibling through apply_foreign. */
static void env_on_doc_note(void *ud, const BrdEditNote *note)
{
    BrdTtyApp *a = ((TtyPaneTag *)ud)->app;
    a->mark_latch = false;   /* an edit ends the Ctrl+T mark */
    tty_recovery_note_edit(a);
    if (a->split)
        brd_edit_apply_foreign(&a->edit[((TtyPaneTag *)ud)->idx ^ 1], note,
                               &a->vp_reveal[((TtyPaneTag *)ud)->idx ^ 1]);
    a->needs_paint = true;
}

static bool env_clip_get(void *ud, uint8_t **out_bytes, uint32_t *out_len,
                         bool *out_column)
{
    return tty_clip_get(&((TtyPaneTag *)ud)->app->clip, out_bytes, out_len,
                        out_column);
}

static bool env_clip_set(void *ud, const uint8_t *bytes, uint32_t len,
                         bool column)
{
    BrdTtyApp *a = ((TtyPaneTag *)ud)->app;
    return tty_clip_set(&a->clip, bytes, len, column);
}

typedef enum {
    CLIP_PUB_INTERNAL = 0,
    CLIP_PUB_OSC_SENT,
    CLIP_PUB_HELPER_OK,
    CLIP_PUB_TMUX_OK,
    CLIP_PUB_TMUX_LEGACY
} TtyClipPubKind;

void tty_app_clip_publish(BrdTtyApp *a, bool is_cut)
{
    if (!a) return;
    bool prev_lost = a->cut_lost;
    bool warn_prev = prev_lost && !a->cut_lost_warned;
    const uint8_t *bytes = a->clip.bytes;
    size_t len = a->clip.len;
    TtyClipPubKind kind = CLIP_PUB_INTERNAL;
    char tool[16];
    tool[0] = 0;
    bool too_large = len > TTY_CLIP_MAX_BYTES;
    if (!too_large) {
        const char *tmux = getenv("TMUX");
        if (tmux && *tmux) {
            bool legacy = false;
            if (tty_clip_exec_tmux_write(bytes, len, &legacy))
                kind = legacy ? CLIP_PUB_TMUX_LEGACY : CLIP_PUB_TMUX_OK;
        }
        if (kind == CLIP_PUB_INTERNAL) {
            bool osc = tty_clip_osc52_publish_ok(len);
            if (osc) {
                size_t n = 0;
                uint8_t *seq = tty_clip_osc52_encode(bytes, len, 'c', false,
                                                     &n);
                if (seq) {
                    if (a->ops.write_out(a->ops.ud, seq, (int)n))
                        kind = CLIP_PUB_OSC_SENT;
                    free(seq);
                }
            }
            if (tty_clip_exec_write_info(bytes, len, tool, sizeof tool))
                kind = CLIP_PUB_HELPER_OK;
            else if (kind != CLIP_PUB_OSC_SENT)
                kind = CLIP_PUB_INTERNAL;
        }
    }
    if (is_cut) {
        a->cut_lost = kind == CLIP_PUB_INTERNAL;
        a->cut_lost_warned = false;
    } else if (warn_prev) {
        a->cut_lost_warned = true;
    }
    bool show = is_cut || kind == CLIP_PUB_INTERNAL || warn_prev;
    if (!show) return;
    char msg[512];
    size_t pos = 0;
    msg[0] = 0;
    if (warn_prev) {
        int n = snprintf(msg, sizeof msg,
                         "Previous cut was not published; it stays only in "
                         "undo.");
        if (n > 0) pos = (size_t)n < sizeof msg ? (size_t)n : sizeof msg - 1;
    }
    const char *who = is_cut ? "Cut" : "Copy";
    const char *body = NULL;
    char bodybuf[256];
    switch (kind) {
    case CLIP_PUB_TMUX_OK:
        snprintf(bodybuf, sizeof bodybuf, "%s. Stored in tmux buffer.", who);
        body = bodybuf;
        break;
    case CLIP_PUB_TMUX_LEGACY:
        snprintf(bodybuf, sizeof bodybuf,
                 "%s. Stored in tmux buffer (outer clipboard not updated).",
                 who);
        body = bodybuf;
        break;
    case CLIP_PUB_HELPER_OK:
        if (!tool[0]) snprintf(tool, sizeof tool, "helper");
        snprintf(bodybuf, sizeof bodybuf, "%s. Accepted by %s.", who, tool);
        body = bodybuf;
        break;
    case CLIP_PUB_OSC_SENT:
        snprintf(bodybuf, sizeof bodybuf,
                 "%s. Sent to terminal (unconfirmed).", who);
        body = bodybuf;
        break;
    case CLIP_PUB_INTERNAL:
    default:
        if (too_large)
            snprintf(bodybuf, sizeof bodybuf,
                     "%s. System clipboard failed; text is in br4 only "
                     "(selection too large).", who);
        else
            snprintf(bodybuf, sizeof bodybuf,
                     "%s. System clipboard failed; text is in br4 only "
                     "(clipboard helper unavailable or failed).", who);
        body = bodybuf;
        break;
    }
    if (body) {
        if (pos) snprintf(msg + pos, sizeof msg - pos, " %s", body);
        else snprintf(msg, sizeof msg, "%s", body);
    }
    if (msg[0]) tty_app_notice(a, msg);
}

/* ── lifecycle ──────────────────────────────────────────────────────── */

bool tty_app_init(BrdTtyApp *a, const BrdTtyOps *ops)
{
    memset(a, 0, sizeof *a);
    a->ops = *ops;   /* ud belongs to the seam implementation, not us */
    a->pending_open_enc = BRD_ENC_AUTO;
    a->pending_reload_enc = BRD_ENC_AUTO;
    tty_decode_init(&a->dec);
    tty_clip_store_init(&a->clip);
    tty_screen_init(&a->cur);
    tty_screen_init(&a->prev);
    tty_paint_state_init(&a->paint);
    tty_out_init(&a->out);
    tty_session_init(&a->sess);
    brd_mru_init(&a->mru);
    brd_mru_set_fold_case(&a->mru, tty_file_names_fold_case());
    tty_path_hist_init(&a->path_hist, tty_file_names_fold_case());
    brd_find_prefs_init(&a->prefs);
    tty_session_load_mru(a);
    tty_session_load_paths(a);
    tty_session_load_prefs(a);
    if (a->ops.now_us) a->now_us = a->ops.now_us(a->ops.ud);
    a->pool = flo_pool_create(TTY_POOL_MB, tty_vmem_ops());
    if (!a->pool) {
        tty_app_msg_err(a, "no memory for the document pool");
        return false;
    }
    brd_oom_set_hook(app_oom_report);
    tty_theme_dark(&a->theme);
    a->gutter = true;   /* win parity: Show Line Numbers on */
    a->settings_syntax = true;
    a->settings_diag = true;
    a->settings_print_syntax = false;
    a->settings_print_pn = true;
    a->settings_print_pt = 10;
    a->settings_print_paper = 0;          /* TTY_PAPER_A4 */
    a->settings_print_landscape = false;
    a->settings_print_margin_x_mm = 20;
    a->settings_print_margin_y_mm = 15;
    if (!tty_signal_install_app()) {
        tty_app_msg_err(a, "terminal: signal setup failed");
        return false;
    }
    (void)tty_recovery_begin(a);
    tty_session_install_new(a);
    tty_session_load_settings(a);
    return !a->failed;
}

void tty_app_close(BrdTtyApp *a)
{
    tty_signal_restore_app();
    tty_recovery_list_free(a);
    tty_recovery_end(a);
    tty_minibuf_close(a);
    brd_mru_free(&a->mru);
    tty_path_hist_free(&a->path_hist);
    brd_edit_state_close(&a->edit[0]);
    brd_edit_state_close(&a->edit[1]);
    tty_session_close(&a->sess);
    tty_clip_store_close(&a->clip);
    tty_decode_close(&a->dec);
    tty_screen_close(&a->cur);
    tty_screen_close(&a->prev);
    tty_out_close(&a->out);
    free(a->paste_buf);
    free(a->find_hl);
    if (a->pool) {
        size_t blocks = 0, bytes = 0;
        size_t kb[FLO_KIND_COUNT];
        flo_live_state(a->pool, &blocks, &bytes);
        bool report = blocks > 0;
#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
        report = true;
#endif
        if (report) {
            flo_live_state_kind(a->pool, kb, NULL);
            fprintf(stderr, "flo exit: %zu live blocks, %zu bytes%s",
                    blocks, bytes, blocks ? " - LEAK" : "");
            if (blocks)
                fprintf(stderr, " (lines %zu, gap %zu, undo %zu, other %zu)",
                        kb[FLO_KIND_LINES], kb[FLO_KIND_GAP],
                        kb[FLO_KIND_UNDO], kb[FLO_KIND_OTHER]);
            fputc('\n', stderr);
        }
        flo_pool_destroy(a->pool);
        a->pool = NULL;
    }
    memset(a, 0, sizeof *a);
}

bool tty_app_load(BrdTtyApp *a, const char *path)
{
    return tty_session_open_file(a, path);
}

void tty_app_install(BrdTtyApp *a, BrdFile *file, BrdDoc *doc,
                     const char *path)
{
    TtySession *s = &a->sess;
    if (!doc) {
        tty_app_msg_err(a, "document does not fit the pool");
        a->failed = true;
        return;
    }
    BrdDoc *old_doc = s->doc;
    BrdFile *old_file = s->file;

    tty_recovery_drop(a);
    s->recovered = false;
    a->cut_lost = false;
    a->cut_lost_warned = false;
    tty_session_resume_clear(a);
    memset(&a->elev, 0, sizeof a->elev);
    a->confirm_target = false;
    a->confirm_path_is_pdf = false;
    a->confirm_target_resume = false;
    a->confirm_path[0] = 0;

    s->file = file;
    s->doc  = doc;
    s->has_path = path != NULL;
    s->path[0] = 0;
    if (path) snprintf(s->path, sizeof s->path, "%s", path);
    s->encoding   = file ? file->encoding : BRD_ENC_UTF8;
    s->bom        = file && file->bom_len > 0;
    s->eol_policy = BRD_EOL_NONE;
    s->saved_once = false;
    s->lang       = BRD_LANG_NONE;
    a->find_info[0] = 0;
    memset(&a->find_range, 0, sizeof a->find_range);
    a->find_range_ver = 0;
    memset(&s->disk, 0, sizeof s->disk);
    /* paste_eol: CRLF for a fresh document (win parity); a loaded doc
     * keeps the first EOL brd_doc_from_file detected. */
    if (!file) (void)brd_doc_set_paste_eol(doc, BRD_EOL_CRLF);
    for (int i = 0; i < 2; i++) {
        a->pane_tag[i].app = a;
        a->pane_tag[i].idx = i;
        if (a->edit[i].wrap_layout) {
            /* an installed pane keeps its display flags and wrap mode
             * across the doc swap (win win_edit_set_doc) */
            brd_edit_swap_doc(&a->edit[i], doc, &a->vp[i]);
        } else {
            BrdEditEnv env = { .ud = &a->pane_tag[i],
                               .on_caret    = env_on_caret,
                               .on_doc_note = env_on_doc_note,
                               .clip_get    = env_clip_get,
                               .clip_set    = env_clip_set };
            brd_edit_state_init(&a->edit[i], doc, &env);
        }
    }
    if (old_doc) brd_doc_close(old_doc);
    if (old_file) brd_file_close(old_file);
    tty_app_on_resize(a);
    tty_app_focus_pane(a, a->pane);
}

void tty_app_focus_pane(BrdTtyApp *a, int pane)
{
    if (!a) return;
    if (pane != 1) pane = 0;
    if (a->pane != pane) {
        memset(&a->find_range, 0, sizeof a->find_range);
        a->find_range_ver = 0;
    }
    a->pane = pane;
    brd_edit_set_focus(&a->edit[0], pane == 0);
    brd_edit_set_focus(&a->edit[1], pane == 1);
    a->needs_paint = true;
}

/* ── screen ─────────────────────────────────────────────────────────── */

/* Install the text-area geometry; runs on every resize and whenever the
 * gutter width changes with the document shape (a new digit). */
static void app_layout(BrdTtyApp *a)
{
    int32_t chrome = TTY_MENU_BAR_ROWS + 1;
    int32_t text_rows = a->cur.rows > chrome ? a->cur.rows - chrome : 1;
    a->layout_gutter = a->gutter ? tty_render_gutter_width(a) : 0;
    for (int i = 0; i < 2; i++) {
        if (a->split) {
            /* the separator is taken out of the text area once, then the
             * rest is split; both halves must cover every remaining row */
            int32_t body = text_rows - 1;
            if (body < 2) body = 2;
            a->vp[i].rows = i == 0 ? body / 2 : body - body / 2;
        } else {
            a->vp[i].rows = text_rows;
        }
        if (a->vp[i].rows < 1) a->vp[i].rows = 1;
        a->vp[i].cells = a->cur.cols;
        if (a->layout_gutter && a->vp[i].cells > 4)
            a->vp[i].cells -= a->layout_gutter;
        if (a->vp[i].cells < 4) a->vp[i].cells = 4;
        a->vp_reveal[i] = a->vp[i];
        a->vp_reveal[i].cells += 1;   /* core reveal takes floor + 1 */
        uint32_t sync = brd_edit_wrap_sync(&a->edit[i], &a->vp[i]);
        /* win edit_resize: a width reflow reveals only a caret that was
         * in the viewport, a pure height change always does */
        bool reveal = (sync & BRD_EDIT_WRAP_SYNC_WIDTH_CHANGED)
                          ? (sync & BRD_EDIT_WRAP_SYNC_CARET_VISIBLE) != 0
                          : true;
        if (i == a->pane && reveal)
            brd_edit_reveal_caret(&a->edit[i], &a->vp_reveal[i]);
    }
    a->needs_paint = true;
}

static void app_layout_check(BrdTtyApp *a)
{
    int32_t gutter = a->gutter ? tty_render_gutter_width(a) : 0;
    if (gutter != a->layout_gutter) app_layout(a);
}

void tty_app_relayout(BrdTtyApp *a)
{
    app_layout(a);
}

void tty_app_on_resize(BrdTtyApp *a)
{
    int32_t rows = 0, cols = 0;
    if (!a->ops.get_size(a->ops.ud, &rows, &cols)) return;
    if (rows < 1) rows = 1;
    if (cols < 4) cols = 4;
    if (!tty_screen_resize(&a->cur, rows, cols)) return;
    app_layout(a);
}

bool tty_app_enter_screen(BrdTtyApp *a)
{
    if (a->alt_entered) return true;
    if (!a->ops.raw_enter(a->ops.ud)) {
        tty_app_msg_err(a, "terminal: raw mode failed");
        return false;
    }
    a->alt_entered = true;
    static const uint8_t alt[]  = "\x1b[?1049h\x1b[H\x1b[0m\x1b[2J";
    static const uint8_t bp[]   = "\x1b[?2004h";
    static const uint8_t mouse[] = "\x1b[?1000;1002;1006h";
    if (!a->ops.write_out(a->ops.ud, alt, (int)(sizeof alt - 1))) {
        a->failed = true;
        return false;
    }
    a->bracketed = true;
    a->dec.paste_bracketed = true;
    if (!a->ops.write_out(a->ops.ud, bp, (int)(sizeof bp - 1))
        || !a->ops.write_out(a->ops.ud, mouse, (int)(sizeof mouse - 1))) {
        a->failed = true;
        return false;
    }
    tty_app_on_resize(a);
    a->needs_paint = true;
    return true;
}

void tty_app_leave_screen(BrdTtyApp *a)
{
    if (!a->alt_entered) return;
    a->alt_entered = false;
    static const uint8_t off[]  = "\x1b[?2004l";
    static const uint8_t moff[] = "\x1b[?1000;1002;1006l";
    static const uint8_t reset[] = "\x1b[0m";
    static const uint8_t rm[]   = "\x1b[?1049l";
    if (a->bracketed) {
        a->bracketed = false;
        a->dec.paste_bracketed = false;
        a->ops.write_out(a->ops.ud, off, (int)(sizeof off - 1));
    }
    a->ops.write_out(a->ops.ud, moff, (int)(sizeof moff - 1));
    a->ops.write_out(a->ops.ud, reset, (int)(sizeof reset - 1));
    a->ops.write_out(a->ops.ud, rm, (int)(sizeof rm - 1));
    a->ops.raw_leave(a->ops.ud);
}

/* Stop support: the state transition is separate from the self-stop so
 * tests can drive it without sending signals. */
bool tty_app_suspend(BrdTtyApp *a)
{
    if (!a || a->suspended) return false;
    tty_app_leave_screen(a);
    tty_decode_reset_input(&a->dec);
    a->paste_on = false;
    a->paste_len = 0;
    a->paste_dropped = false;
    a->paste_stalled = false;
    a->paste_esc_candidate = false;
    a->paste_pending = false;
    a->suspended = true;
    return true;
}

bool tty_app_resume(BrdTtyApp *a)
{
    if (!a || !a->suspended) return true;
    a->suspended = false;
    /* the screen was cleared while stopped: the next diff is a full one */
    tty_screen_close(&a->prev);
    tty_screen_init(&a->prev);
    if (!tty_app_enter_screen(a)) {
        a->failed = true;
        a->quit = true;
        return false;
    }
    /* the app was blocked (sudo, job control): now_us is stale, and a
     * notice posted right after resume must get a fresh hold window */
    if (a->ops.now_us) a->now_us = a->ops.now_us(a->ops.ud);
    tty_recovery_after_resume(a);
    a->needs_paint = true;
    return true;
}

/* ── the loop ───────────────────────────────────────────────────────── */

static bool app_input_blocked(void)
{
    return tty_signal_quit_pending() || tty_signal_stop_pending();
}

static void drain_and_dispatch(BrdTtyApp *a)
{
    uint8_t buf[4096];
    for (;;) {
        if (app_input_blocked()) return;
        if (a->ops.now_us) a->now_us = a->ops.now_us(a->ops.ud);
        int n = a->ops.read_bytes(a->ops.ud, buf, (int)sizeof buf);
        if (n < 0) {
            a->failed = true;
            a->quit = true;
            return;
        }
        if (n == 0) return;
        if (a->paste_stalled && !a->paste_esc_candidate && n == 1
            && buf[0] == 0x1b
            && a->now_us >= a->paste_last_us + 1000000ull) {
            a->paste_esc_candidate = true;
            a->paste_esc_deadline_us = a->now_us + 500000ull;
            continue;
        }
        if (a->paste_esc_candidate) {
            uint8_t esc = 0x1b;
            tty_decode_feed_at(&a->dec, &esc, 1, a->now_us);
            a->paste_esc_candidate = false;
        }
        tty_decode_feed_at(&a->dec, buf, (uint32_t)n, a->now_us);
        BrdTtyEvent ev;
        while (tty_decode_pop(&a->dec, &ev)) {
            tty_keys_event(a, &ev);
            if (a->quit || app_input_blocked()) return;
        }
    }
}

static void dispatch_popped(BrdTtyApp *a)
{
    BrdTtyEvent ev;
    while (tty_decode_pop(&a->dec, &ev)) {
        tty_keys_event(a, &ev);
        if (a->quit || app_input_blocked()) return;
    }
}

/* A fast poll only while something is in flight: a held ESC, the OSC 52
 * answer, an open paste, the live-find debounce or background scans.
 * Everything else may sleep longer (undo seal granularity tolerates it). */
static int app_idle_ms(BrdTtyApp *a)
{
    if (a->msg[0] && a->msg_hold_us > a->now_us) {
        uint64_t left_ms = (a->msg_hold_us - a->now_us) / 1000u + 1u;
        return left_ms < (uint64_t)TTY_IDLE_SLOW_MS
                   ? (int)left_ms
                   : TTY_IDLE_SLOW_MS;
    }
    if (a->paste_esc_candidate || a->dec.ctrl_deadline_us
        || a->dec.esc_osc_pending)
        return TTY_IDLE_MS;
    bool bare_esc = a->dec.seq_len == 1 && a->dec.seq_esc;
    if (bare_esc) return TTY_IDLE_MS;
    if (a->dec.in_paste || a->paste_on) {
        uint64_t elapsed = a->now_us >= a->paste_last_us
                               ? a->now_us - a->paste_last_us : 0;
        uint64_t left_us = elapsed >= TTY_PASTE_IDLE_US
                               ? 0 : TTY_PASTE_IDLE_US - elapsed;
        uint64_t left_ms = left_us / 1000u + 1u;
        if (left_ms < 1) left_ms = 1;
        if (left_ms > TTY_IDLE_SLOW_MS) left_ms = TTY_IDLE_SLOW_MS;
        return (int)left_ms;
    }
    if (a->paste_pending || a->find_hl_pending || tty_scan_pending(a))
        return TTY_IDLE_MS;
    return TTY_IDLE_SLOW_MS;
}

int32_t tty_app_badge_cells(int32_t cols)
{
    if (cols >= 24) return 7;
    if (cols >= 8) return 2;
    return 0;
}

static void msg_commit(BrdTtyApp *a, bool error, uint64_t hold_us)
{
    a->msg_error = error;
    a->msg_hold_us = hold_us;
    a->needs_paint = true;
}

static void msg_set_v(BrdTtyApp *a, bool error, uint64_t hold_us,
                      const char *fmt, va_list ap)
{
    if (!a || !fmt) return;
    if (vsnprintf(a->msg, sizeof a->msg, fmt, ap) < 0) a->msg[0] = 0;
    msg_commit(a, error, hold_us);
}

void tty_app_msg_clear(BrdTtyApp *a)
{
    if (!a) return;
    if (!a->msg[0] && !a->msg_error && !a->msg_hold_us) return;
    a->msg[0] = 0;
    a->msg_error = false;
    a->msg_hold_us = 0;
    a->needs_paint = true;
}

void tty_app_msg(BrdTtyApp *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    msg_set_v(a, false, 0, fmt, ap);
    va_end(ap);
}

void tty_app_msg_hold(BrdTtyApp *a, uint64_t hold_us, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    msg_set_v(a, false, hold_us, fmt, ap);
    va_end(ap);
}

void tty_app_msg_err(BrdTtyApp *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    msg_set_v(a, true, 0, fmt, ap);
    va_end(ap);
}

void tty_app_notice_v(BrdTtyApp *a, bool error, const char *fmt, va_list ap)
{
    if (!a) return;
    msg_set_v(a, error, a->now_us + TTY_MSG_HOLD_US, fmt, ap);
}

void tty_app_notice(BrdTtyApp *a, const char *text)
{
    if (!a || !text || !*text) return;
    snprintf(a->msg, sizeof a->msg, "%s", text);
    msg_commit(a, false, a->now_us + TTY_MSG_HOLD_US);
}

void tty_app_notice_err(BrdTtyApp *a, const char *text)
{
    if (!a || !text || !*text) return;
    snprintf(a->msg, sizeof a->msg, "%s", text);
    msg_commit(a, true, a->now_us + TTY_MSG_HOLD_US);
}

void tty_app_note_edit_failure(BrdTtyApp *a, uint64_t mark)
{
    BrdOomKind kind = brd_oom_unrecovered_since(mark);
    if (kind == BRD_OOM_KIND_DOC_LIMIT)
        tty_app_notice(a, "Document size limit reached; the edit was not "
                          "applied.");
    else if (kind == BRD_OOM_KIND_MEMORY)
        tty_app_notice(a, "Not enough memory to complete the edit.");
    else if (kind == BRD_OOM_KIND_HISTORY)
        tty_app_notice(a, "Undo history limit reached; the edit was not "
                          "applied.");
}

bool tty_app_paste_target_alive(const BrdTtyApp *a)
{
    if (!a) return false;
    if (a->mode != a->paste_target_mode
        || a->pane != a->paste_target_pane)
        return false;
    uint32_t did = a->sess.doc ? a->sess.doc->doc_id : 0;
    if (did != a->paste_target_doc_id) return false;
    if (a->mode == TTY_MODE_PROMPT && a->mb_gen != a->paste_target_gen)
        return false;
    return true;
}

static void app_abort_flush(BrdTtyApp *a)
{
    tty_keys_finalize_paste(a);
    if (!tty_session_dirty(a)) return;
    bool sig = tty_signal_quit_pending();
    (void)tty_recovery_flush(a, sig ? TTY_REC_FLUSH_SIGNAL
                                     : TTY_REC_FLUSH_EOF);
    if (sig) tty_signal_clear_quit();
}

void tty_app_iterate(BrdTtyApp *a)
{
    if (a->quit) return;
    if (a->ops.now_us) a->now_us = a->ops.now_us(a->ops.ud);
    if (a->msg[0] && a->msg_hold_us && a->now_us >= a->msg_hold_us)
        tty_app_msg_clear(a);

    if (tty_signal_quit_pending()) {
        /* terminal death: a synchronous snapshot without any prompt, then
         * the normal leave path; the failure is reported by main after the
         * alt screen is gone */
        tty_keys_finalize_paste(a);
        (void)tty_recovery_flush(a, TTY_REC_FLUSH_SIGNAL);
        tty_signal_clear_quit();
        a->quit = true;
        return;
    }
    if (tty_signal_stop_pending()) {
        tty_signal_clear_stop();
        tty_keys_finalize_paste(a);
        (void)tty_recovery_flush(a, TTY_REC_FLUSH_SUSPEND);
        tty_app_suspend(a);
        tty_signal_stop_self();
        if (!tty_app_resume(a)) return;
    }
    if (a->ops.winch_pop(a->ops.ud)) tty_app_on_resize(a);
    if (a->quit) return;

    drain_and_dispatch(a);
    if (a->quit) {
        if (a->failed || tty_signal_quit_pending()) app_abort_flush(a);
        return;
    }
    tty_decode_idle(&a->dec, a->now_us);
    dispatch_popped(a);
    if (a->quit) return;
    app_layout_check(a);

    if (a->dec.in_paste && !a->paste_stalled && !a->paste_dropped) {
        uint64_t elapsed = a->now_us >= a->paste_last_us
                               ? a->now_us - a->paste_last_us : 0;
        if (elapsed >= TTY_PASTE_IDLE_US) {
            a->paste_stalled = true;
            a->needs_paint = true;
        }
    }
    if (a->paste_stalled && a->paste_esc_candidate
        && a->now_us >= a->paste_esc_deadline_us) {
        a->paste_esc_candidate = false;
        tty_decode_paste_abort(&a->dec);
        dispatch_popped(a);
        if (a->quit) return;
    }

    brd_edit_tick(&a->edit[0], a->now_us);
    brd_edit_tick(&a->edit[1], a->now_us);

    if (a->paste_pending && a->now_us >= a->paste_deadline_us) {
        /* the terminal did not answer the OSC 52 query: fall back to the
         * exec tools and remember it for the next paste */
        a->paste_pending = false;
        a->osc52_blocked = true;
        if (tty_app_paste_target_alive(a))
            tty_keys_paste_via_exec(a, a->paste_plain);
    }

    tty_scan_tick(a);
    tty_find_live_tick(a);
    tty_recovery_tick(a);

    if (a->needs_paint) tty_render_paint(a);
    if (a->quit || a->failed) {
        app_abort_flush(a);
        return;
    }

    int rc = a->ops.wait_ms ? a->ops.wait_ms(a->ops.ud, app_idle_ms(a)) : 0;
    if (rc < 0) {
        /* EOF: nobody answers the save prompt, so the dirty buffer is
         * snapshotted instead of prompting */
        tty_keys_finalize_paste(a);
        (void)tty_recovery_flush(a, TTY_REC_FLUSH_EOF);
        a->quit = true;
        return;
    }
    if (rc == 0) {
        tty_decode_idle(&a->dec, a->now_us);
        tty_decode_flush(&a->dec);
        dispatch_popped(a);
        if (a->quit) return;
        /* a flushed ESC can close the prompt: refresh the live highlight
         * cache before the frame that follows */
        tty_find_live_tick(a);
        if (a->needs_paint) tty_render_paint(a);
    }
}
