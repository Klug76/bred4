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
 * source: "flo"    — the floating pool is exhausted (doc text, gap
 *                    buffers, line arrays all live in it). The pool
 *                    itself aborts right after the report: callers never
 *                    see a failure, no graceful path exists.
 *         "malloc" — the C heap ran out (control structs, temp buffers).
 *                    The caller returns a graceful NULL; an edit refuses
 *                    the whole operation and leaves the document untouched
 *                    (brd_doc.h), so the report is informational.
 * site:   name of the failing allocation; bytes: requested size (0 when
 *         not applicable, e.g. slot exhaustion); detail: extra formatted
 *         info or NULL.
 */
typedef void (*BrdOomFn)(const char *source, const char *site,
                         size_t bytes, const char *detail);

void brd_oom_set_hook(BrdOomFn fn);
void brd_oom_report(const char *source, const char *site,
                    size_t bytes, const char *detail);