#pragma once
#include <stddef.h>

/*
 * brd_oom.h — cross-module out-of-memory reporting hook.
 *
 * Core stays portable (no platform headers, no logging of its own): an
 * exhausted allocation goes through brd_oom_report() instead. The
 * platform side installs a hook that routes the report into the app log;
 * with no hook installed the report is dropped (tests keep the plain
 * stderr prints).
 *
 * source: "flo"    — the floating pool refused an allocation (doc text,
 *                    gap buffers, line arrays all live in it). Edit
 *                    paths use the try-API, report, and return false;
 *                    a report from an invariant path (fatal wrapper,
 *                    missed reserve in a commit phase) is followed by
 *                    abort.
 *         "malloc" — the C heap ran out (control structs, temp buffers).
 *                    A document mutation returns false before its first
 *                    change and leaves the document and the history
 *                    untouched (brd_doc.h). One exception is fatal by
 *                    contract: a history push without reserved capacity
 *                    ("history.push.unreserved") reports and aborts —
 *                    the edit has already landed by then.
 *         "limit"  — a growth guard refused the edit: the document size
 *                    cap or the pool free floor would be exceeded. The
 *                    mutation returns false before changing anything.
 *         "api"    — an internal API contract was violated (currently a
 *                    pool pointer passed as an insert source). The
 *                    caller aborts after this report.
 * site:   name of the failing allocation; bytes: requested size (0 when
 *         not applicable, e.g. slot exhaustion); detail: extra formatted
 *         info or NULL.
 */
typedef void (*BrdOomFn)(const char *source, const char *site,
                         size_t bytes, const char *detail);

void brd_oom_set_hook(BrdOomFn fn);
void brd_oom_report(const char *source, const char *site,
                    size_t bytes, const char *detail);