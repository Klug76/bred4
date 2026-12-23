#include "win_recovery_sched.h"
#include <string.h>

#define WIN_REC_SNAP_HEADER 32u
#define WIN_REC_SNAP_LINE    8u

static uint64_t sat_add(uint64_t a, uint64_t b)
{
    return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

uint64_t win_recovery_sched_snapshot_bound(uint64_t text_bytes,
                                           uint64_t line_count)
{
    if (line_count > (UINT64_MAX - WIN_REC_SNAP_HEADER) / WIN_REC_SNAP_LINE)
        return UINT64_MAX;
    uint64_t index = WIN_REC_SNAP_HEADER + line_count * WIN_REC_SNAP_LINE;
    if (text_bytes > UINT64_MAX - index)
        return UINT64_MAX;
    return index + text_bytes;
}

bool win_recovery_sched_fits(uint64_t text_bytes, uint64_t line_count,
                             uint64_t cap)
{
    return win_recovery_sched_snapshot_bound(text_bytes, line_count) <= cap;
}

void win_recovery_sched_note_edit(WinRecoverySched *s, uint64_t now_ms)
{
    if (!s) return;
    if (!s->active) {
        s->active = true;
        s->deadline_ms = sat_add(now_ms, WIN_REC_HARD_MS);
    }
    s->due_ms = sat_add(now_ms, WIN_REC_DEBOUNCE_MS);
}

bool win_recovery_sched_should_write(const WinRecoverySched *s,
                                     uint64_t now_ms)
{
    if (!s || !s->active) return false;
    uint64_t next = s->due_ms < s->deadline_ms ? s->due_ms : s->deadline_ms;
    return now_ms >= next;
}

uint64_t win_recovery_sched_next_ms(const WinRecoverySched *s,
                                    uint64_t now_ms)
{
    if (!s || !s->active) return 0;
    uint64_t next = s->due_ms < s->deadline_ms ? s->due_ms : s->deadline_ms;
    return next > now_ms ? next : now_ms;
}

void win_recovery_sched_written(WinRecoverySched *s)
{
    if (!s) return;
    s->active = false;
    s->due_ms = 0;
    s->deadline_ms = 0;
}

void win_recovery_sched_failed(WinRecoverySched *s, uint64_t now_ms)
{
    if (!s) return;
    s->active = true;
    s->due_ms = sat_add(now_ms, WIN_REC_DEBOUNCE_MS);
    if (s->deadline_ms < s->due_ms)
        s->deadline_ms = s->due_ms;
}

void win_recovery_sched_size_ok(WinRecoverySched *s)
{
    if (s) s->paused = false;
}

void win_recovery_sched_reset(WinRecoverySched *s)
{
    if (s) memset(s, 0, sizeof(*s));
}

WinRecAction win_recovery_sched_tick(WinRecoverySched *s, bool dirty,
                                     uint64_t text_bytes,
                                     uint64_t line_count, uint64_t now_ms)
{
    if (!s) return WIN_REC_NONE;
    if (!dirty) {
        win_recovery_sched_reset(s);
        return WIN_REC_DROP;
    }
    if (!win_recovery_sched_should_write(s, now_ms))
        return WIN_REC_NONE;
    if (!win_recovery_sched_fits(text_bytes, line_count,
                                 WIN_REC_PERIODIC_MAX)) {
        s->active = false;
        s->paused = true;
        s->due_ms = 0;
        s->deadline_ms = 0;
        return WIN_REC_PAUSE;
    }
    s->paused = false;
    return WIN_REC_WRITE;
}

WinRecAction win_recovery_sched_flush(WinRecoverySched *s, bool dirty,
                                      uint64_t text_bytes,
                                      uint64_t line_count)
{
    if (!s) return WIN_REC_NONE;
    if (!dirty) {
        win_recovery_sched_reset(s);
        return WIN_REC_DROP;
    }
    if (!s->active && !s->paused)
        return WIN_REC_NONE;
    if (!win_recovery_sched_fits(text_bytes, line_count,
                                 WIN_REC_PERIODIC_MAX)) {
        s->active = false;
        s->paused = true;
        s->due_ms = 0;
        s->deadline_ms = 0;
        return WIN_REC_PAUSE;
    }
    s->paused = false;
    return WIN_REC_WRITE;
}
