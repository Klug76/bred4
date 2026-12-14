#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * brd_oom.h — cross-module out-of-memory reporting hook and the small
 * journal the UI uses to explain a rejected edit.
 *
 * Core stays portable (no platform headers, no logging of its own): an
 * exhausted allocation goes through brd_oom_report() instead. The
 * platform side installs a hook that routes the report into the app log;
 * with no hook installed the report is dropped (tests keep the plain
 * stderr prints). Every report is also recorded in the journal, whether
 * a hook is installed or not.
 *
 * source: "flo"      — the floating pool refused an allocation (doc text,
 *                      gap buffers, line arrays all live in it). Edit
 *                      paths use the try-API, report, and return false;
 *                      a report from an invariant path (fatal wrapper,
 *                      missed reserve in a commit phase) is followed by
 *                      abort.
 *         "malloc",
 *         "calloc"   — the C heap ran out (control structs, temp buffers).
 *                      A document mutation returns false before its first
 *                      change and leaves the document and the history
 *                      untouched (brd_doc.h). One exception is fatal by
 *                      contract: a history push without reserved capacity
 *                      ("history.push.unreserved") reports and aborts —
 *                      the edit has already landed by then.
 *         "limit"    — a growth guard refused the edit because the
 *                      document size cap would be exceeded. The mutation
 *                      returns false before changing anything.
 *         "pressure" — a growth guard refused the edit because the free
 *                      pool would drop below its floor even after the
 *                      undo history was trimmed. Memory pressure, not a
 *                      document-size limit.
 *         "history"  — the undo entry array hit BRD_HIST_BYTES_MAX even
 *                      after trimming the oldest groups (an open group
 *                      or a single command can block the cut). The
 *                      mutation returns false before changing anything.
 *         "api"      — an internal API contract was violated (currently a
 *                      pool pointer passed as an insert source). The
 *                      caller aborts after this report.
 * site:   name of the failing allocation; bytes: requested size (0 when
 *         not applicable, e.g. slot exhaustion); detail: extra formatted
 *         info or NULL. source and site must have static lifetime.
 *
 * Threads: brd_oom_report runs on whatever thread hit the failure and
 * records the report in that thread's journal. The hook is read
 * atomically and must be thread-safe and logging-only; brd_oom_set_hook
 * is called before threads start.
 */
typedef void (*BrdOomFn)(const char *source, const char *site,
                         size_t bytes, const char *detail);

void brd_oom_set_hook(BrdOomFn fn);
void brd_oom_report(const char *source, const char *site,
                    size_t bytes, const char *detail);

/* UI-facing classification of a report. */
typedef enum {
    BRD_OOM_KIND_NONE = 0,
    BRD_OOM_KIND_MEMORY,     /* flo / malloc / calloc / pressure */
    BRD_OOM_KIND_DOC_LIMIT,  /* limit: the document size cap */
    BRD_OOM_KIND_HISTORY,    /* history: the undo storage cap */
    BRD_OOM_KIND_INTERNAL    /* api / unknown: log only, never a notice */
} BrdOomKind;

/* The journal keeps the last few reports so the UI can ask "did anything
 * go wrong during this command?". A command takes a mark before the edit;
 * a trim+retry that succeeds calls brd_oom_recover_since(mark); when the
 * command is over, brd_oom_unrecovered_since(mark) names the earliest
 * failure that nobody recovered. The command's bool result is not part of
 * this decision: a multi-step paste can return true after a failed
 * insert, and a retried allocation returns true after a report.
 *
 * Ownership: the journal belongs to the thread that issued the mark.
 * A mark, its recover_since, and its unrecovered_since must all run on
 * the reporting thread; reports from other threads (a print worker, a
 * background job) are invisible to that command, and its recover_since
 * leaves them untouched. The hook still sees every thread's reports. */

uint64_t   brd_oom_mark(void);
BrdOomKind brd_oom_unrecovered_since(uint64_t mark);
void       brd_oom_recover_since(uint64_t mark);
