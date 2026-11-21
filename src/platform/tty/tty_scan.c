#include "tty_scan.h"

#include "core/brd_doc.h"
#include "core/brd_deriv.h"
#include "core/brd_edit_state.h"
#include "core/diag/brd_diag.h"
#include "core/lex/brd_lex.h"
#include "platform/tty/tty_app.h"

/* Win scan-tick constants (win_edit_internal.h), ported 1:1. */
#define TTY_SCAN_BUDGET_MS       2.0
#define TTY_SCAN_STEP_ROWS       64
#define TTY_LEX_CHUNK_BYTES      (64u * 1024u)
#define TTY_LEX_CHUNK_MIN        64u
#define TTY_LEX_CALL_TARGET_MS   2.0
#define TTY_LEX_BUDGET_MS        5.0
#define TTY_LEX_PRIME_BUDGET_MS  40.0
#define TTY_LEX_REPAIR_BUDGET_MS 3.0
#define TTY_DIAG_BUDGET_MS       2.0
#define TTY_DIAG_PRIME_BUDGET_MS 16.0
#define TTY_DIAG_CHUNK_BYTES     (16u * 1024u)
#define TTY_LEX_INPUT_QUIET_MS   120.0
#define TTY_LEX_PROGRESS_MS      50.0
#define TTY_EVICT_PERIOD_MS      1000.0
#define TTY_SCAN_OWNER           ((uintptr_t)1)

static uint64_t tick_now(BrdTtyApp *a)
{
    return a->ops.now_us ? a->ops.now_us(a->ops.ud) : a->now_us;
}

static double elapsed_ms(uint64_t t0, uint64_t now)
{
    return (double)(now - t0) / 1000.0;
}

void tty_scan_quiet_touch(BrdTtyApp *a)
{
    a->quiet_until_us = tick_now(a)
                      + (uint64_t)(TTY_LEX_INPUT_QUIET_MS * 1000.0);
}

static bool quiet_active(BrdTtyApp *a)
{
    return a->quiet_until_us != 0 && tick_now(a) < a->quiet_until_us;
}

/* ── lex ────────────────────────────────────────────────────────────── */

/* Viewport band picking the tier-A target: scan towards the bottom
 * first so the visible text becomes authoritative. */
static int lex_target(BrdTtyApp *a, int *out_vtop, int *out_vbot)
{
    BrdDoc *doc = a->edit[a->pane].view.doc;
    int rows = a->vp[a->pane].rows;
    if (rows < 1) rows = 40;
    int vtop = a->edit[a->pane].view.v_scroll > 0 ? a->edit[a->pane].view.v_scroll : 0;
    int vbot = vtop + rows;
    if (out_vtop) *out_vtop = vtop;
    if (out_vbot) *out_vbot = vbot;
    return brd_lex_valid_to(doc) < (uint32_t)vbot ? vbot + rows : -1;
}

/* Adaptive chunk around the call-target time: the core checks its byte
 * budget only between rows, so a heavy grammar on a fixed 64 KiB quantum
 * would block a whole tick. */
static void scan_lex_budget(BrdTtyApp *a, int target, double budget_ms)
{
    BrdDoc *doc = a->edit[a->pane].view.doc;
    if (a->lex_chunk == 0 || a->lex_chunk_doc != (const void *)doc) {
        a->lex_chunk     = TTY_LEX_CHUNK_MIN;
        a->lex_chunk_doc = (const void *)doc;
    }
    uint64_t t0 = tick_now(a);
    for (;;) {
        uint64_t c0 = tick_now(a);
        bool done = brd_lex_scan_to(doc, target, a->lex_chunk);
        double dt = elapsed_ms(c0, tick_now(a));
        if (dt > TTY_LEX_CALL_TARGET_MS * 2.0) {
            uint32_t half = a->lex_chunk / 2;
            a->lex_chunk = half < TTY_LEX_CHUNK_MIN ? TTY_LEX_CHUNK_MIN
                                                    : half;
        } else if (dt < TTY_LEX_CALL_TARGET_MS * 0.5
                   && a->lex_chunk < TTY_LEX_CHUNK_BYTES) {
            uint32_t twice = a->lex_chunk * 2;
            a->lex_chunk = twice > TTY_LEX_CHUNK_BYTES ? TTY_LEX_CHUNK_BYTES
                                                       : twice;
        }
        if (done) return;
        if (elapsed_ms(t0, tick_now(a)) >= budget_ms) return;
    }
}

/* The paint path never runs the VM: rows the scan head evicted from the
 * direct-mapped store come back here, bounded by the budget. */
static bool row_repairable(BrdDoc *doc, int row)
{
    if (row < 0 || row >= doc->line_count) return false;
    if ((uint32_t)row >= brd_lex_valid_to(doc)) return false;
    if (brd_lex_row_spans_ready(doc, row)) return false;
    if (brd_doc_line_len(doc, row) > BRD_LEX_LINE_MAX) return false;
    return brd_doc_line(doc, row)->pad != 0xFFFF;
}

static int scan_repair_visible(BrdTtyApp *a, double budget_ms)
{
    BrdDoc *doc = a->edit[a->pane].view.doc;
    if (!doc->lex || brd_lex_scan_failed(doc)) return 0;
    int vtop = a->edit[a->pane].view.v_scroll > 0 ? a->edit[a->pane].view.v_scroll : 0;
    int rows = a->vp[a->pane].rows;
    if (rows < 1) rows = 40;
    int last = vtop + rows + 1;
    if (last >= doc->line_count) last = doc->line_count - 1;
    int total = 0;
    uint64_t t0 = tick_now(a);
    for (;;) {
        int n = brd_lex_republish_rows(doc, vtop, last, 1);
        if (n < 1) break;
        total += n;
        if (elapsed_ms(t0, tick_now(a)) >= budget_ms) break;
    }
    return total;
}

static bool scan_visible_missing(BrdTtyApp *a)
{
    BrdDoc *doc = a->edit[a->pane].view.doc;
    if (!doc->lex || brd_lex_scan_failed(doc)) return false;
    int vtop = a->edit[a->pane].view.v_scroll > 0 ? a->edit[a->pane].view.v_scroll : 0;
    int rows = a->vp[a->pane].rows;
    if (rows < 1) rows = 40;
    int last = vtop + rows + 1;
    if (last >= doc->line_count) last = doc->line_count - 1;
    for (int r = vtop; r <= last; r++)
        if (row_repairable(doc, r)) return true;
    return false;
}

static void scan_lex_step(BrdTtyApp *a)
{
    BrdDoc *doc = a->edit[a->pane].view.doc;
    if (!doc->lex) return;

    int vtop = 0, vbot = 0;
    int target = lex_target(a, &vtop, &vbot);
    brd_lex_pin_rows_for(doc, TTY_SCAN_OWNER, vtop, vbot + 1);
    uint32_t before = brd_lex_valid_to(doc);
    bool mark_before = brd_lex_scan_pending(doc);

    if (mark_before) scan_lex_budget(a, target, TTY_LEX_BUDGET_MS);
    int repaired = scan_repair_visible(a, TTY_LEX_REPAIR_BUDGET_MS);

    uint32_t after = brd_lex_valid_to(doc);
    bool mark_after = brd_lex_scan_pending(doc);
    bool mark_due = false;
    if (mark_after && after != before) {
        uint64_t now = tick_now(a);
        if (a->lex_mark_t0 == 0
            || elapsed_ms(a->lex_mark_t0, now) >= TTY_LEX_PROGRESS_MS) {
            a->lex_mark_t0 = now;
            mark_due = true;
        }
    }
    bool crossed = after > before && before < (uint32_t)vbot
                && after > (uint32_t)vtop;
    if (repaired > 0 || crossed || mark_before != mark_after || mark_due)
        a->needs_paint = true;
}

/* ── diag ───────────────────────────────────────────────────────────── */

static void scan_diag_run(BrdTtyApp *a, double budget_ms)
{
    BrdDoc *doc = a->edit[a->pane].view.doc;
    if (!doc || !brd_diag_pending(doc)) return;
    uint64_t t0 = tick_now(a);
    uint32_t gen0 = brd_diag_gen(doc);
    for (;;) {
        brd_diag_scan_step(doc, TTY_DIAG_CHUNK_BYTES);
        if (!brd_diag_pending(doc)) break;
        if (elapsed_ms(t0, tick_now(a)) >= budget_ms) break;
    }
    if (brd_diag_gen(doc) != gen0) a->needs_paint = true;
}

/* ── the tick ───────────────────────────────────────────────────────── */

bool tty_scan_pending(BrdTtyApp *a)
{
    BrdDoc *doc = a->edit[a->pane].view.doc;
    if (!doc) return false;
    if (doc->max_scan_active) return true;
    if (brd_lex_scan_pending(doc)) return true;
    if (brd_diag_pending(doc)) return true;
    if (doc->lex && scan_visible_missing(a)) return true;
    for (int i = 0; i < 2; i++) {
        if (!a->split && i == 1) break;
        if (a->edit[i].view.wrap && a->edit[i].view.wrap_state
            && !a->edit[i].wrap_scan_idle)
            return true;
    }
    return false;
}

void tty_scan_tick(BrdTtyApp *a)
{
    BrdDoc *doc = a->edit[a->pane].view.doc;
    if (!doc) return;

    uint64_t t0 = tick_now(a);
    int pane_count = a->split ? 2 : 1;
    for (int pi = 0; pi < pane_count; pi++) {
        while (brd_edit_scan_step(&a->edit[pi], &a->vp[pi])) {
            a->needs_paint = true;
            if (elapsed_ms(t0, tick_now(a)) >= TTY_SCAN_BUDGET_MS) break;
        }
        if (elapsed_ms(t0, tick_now(a)) >= TTY_SCAN_BUDGET_MS) break;
    }

    if (!quiet_active(a)) {
        scan_lex_step(a);
        scan_diag_run(a, TTY_DIAG_BUDGET_MS);
    } else if (!brd_lex_scan_pending(doc)) {
        /* the quiet window keeps the heavy scan out of typing; the bounded
         * viewport repair has no scan step, so it runs anyway */
        if (scan_repair_visible(a, TTY_LEX_REPAIR_BUDGET_MS) > 0)
            a->needs_paint = true;
    }

    if (elapsed_ms(a->evict_t0, tick_now(a)) >= TTY_EVICT_PERIOD_MS) {
        a->evict_t0 = tick_now(a);
        BrdDerivBand band;
        band.first = a->edit[a->pane].view.v_scroll > 0
                         ? a->edit[a->pane].view.v_scroll : 0;
        band.last  = band.first + a->vp[a->pane].rows;
        if (band.last >= doc->line_count) band.last = doc->line_count - 1;
        if (doc->line_count > 0 && band.first <= band.last)
            brd_doc_deriv_evict(doc, &band, 1, 4096);
    }
}

void tty_scan_prime(BrdTtyApp *a)
{
    BrdDoc *doc = a->edit[a->pane].view.doc;
    if (!doc) return;
    int vtop = 0, vbot = 0;
    (void)lex_target(a, &vtop, &vbot);
    brd_lex_pin_rows_for(doc, TTY_SCAN_OWNER, vtop, vbot + 1);
    if (brd_lex_scan_pending(doc)) {
        int rows = a->vp[a->pane].rows;
        if (rows < 1) rows = 40;
        scan_lex_budget(a, vbot + rows, TTY_LEX_PRIME_BUDGET_MS);
    }
    scan_diag_run(a, TTY_DIAG_PRIME_BUDGET_MS);
    (void)scan_repair_visible(a, TTY_LEX_REPAIR_BUDGET_MS);
    a->evict_t0 = tick_now(a);
}

float tty_scan_progress(BrdTtyApp *a)
{
    BrdDoc *doc = a->edit[a->pane].view.doc;
    if (!doc || !doc->lex || doc->line_count <= 0
        || brd_lex_scan_failed(doc))
        return -1.0f;
    if (!brd_lex_scan_pending(doc)) return -1.0f;
    uint32_t rows = brd_lex_valid_to(doc);
    uint32_t count = (uint32_t)doc->line_count;
    if (rows > count) rows = count;
    return (float)rows / (float)count;
}
