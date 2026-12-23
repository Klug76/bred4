#pragma once
#include <stdbool.h>
#include <stdint.h>

/*
 * win_recovery_sched.h — periodic recovery snapshot policy.
 *
 * Pure state machine: no Win32, no clock. The caller passes monotonic
 * milliseconds and document sizes; the module decides whether to write,
 * pause (snapshot bound over the cap) or drop a stale container.
 */

enum {
    WIN_REC_DEBOUNCE_MS  = 3000,
    WIN_REC_HARD_MS      = 15000,
    WIN_REC_PERIODIC_MAX = 16u << 20,
};

typedef struct {
    bool     active;       /* edits since the last snapshot */
    bool     paused;       /* the >cap notice was logged for this episode */
    uint64_t due_ms;       /* debounce deadline */
    uint64_t deadline_ms;  /* hard deadline of one continuous edit series */
} WinRecoverySched;

typedef enum {
    WIN_REC_NONE = 0,
    WIN_REC_DROP,          /* the document is clean: delete the container */
    WIN_REC_PAUSE,         /* the snapshot would exceed the cap: do not write */
    WIN_REC_WRITE,
} WinRecAction;

/* Upper bound of brd_doc_snapshot: fixed v2 header (32), the per-line
 * index (8) and the line bytes. text_bytes includes EOL units, the
 * snapshot body does not, so the bound is conservative. */
uint64_t win_recovery_sched_snapshot_bound(uint64_t text_bytes,
                                           uint64_t line_count);
bool win_recovery_sched_fits(uint64_t text_bytes, uint64_t line_count,
                             uint64_t cap);

void     win_recovery_sched_note_edit(WinRecoverySched *s, uint64_t now_ms);
bool     win_recovery_sched_should_write(const WinRecoverySched *s,
                                         uint64_t now_ms);
/* Absolute deadline for SetTimer; 0 means "do not arm" (inactive). */
uint64_t win_recovery_sched_next_ms(const WinRecoverySched *s,
                                    uint64_t now_ms);
void     win_recovery_sched_written(WinRecoverySched *s);
void     win_recovery_sched_failed(WinRecoverySched *s, uint64_t now_ms);
void     win_recovery_sched_size_ok(WinRecoverySched *s);
void     win_recovery_sched_reset(WinRecoverySched *s);

WinRecAction win_recovery_sched_tick(WinRecoverySched *s, bool dirty,
                                     uint64_t text_bytes,
                                     uint64_t line_count, uint64_t now_ms);
WinRecAction win_recovery_sched_flush(WinRecoverySched *s, bool dirty,
                                      uint64_t text_bytes,
                                      uint64_t line_count);
