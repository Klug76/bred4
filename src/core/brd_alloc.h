#pragma once
#include <stddef.h>

/*
 * brd_alloc.h — allocation seam for the document mutation paths.
 *
 * Every fallible allocation in brd_doc.c, brd_gap.c, brd_history.c and the
 * paste scaffolding of the edit layer goes through these wrappers, so a
 * test can exhaust the C heap at a chosen allocation and check that a
 * failed edit leaves the document untouched (or reports its real delta).
 * Nothing else calls them: the seam exists for that contract, not to
 * intercept every allocation in the program.
 */

void *brd_malloc(size_t size);
void *brd_calloc(size_t count, size_t size);
void *brd_realloc(void *ptr, size_t size);

/* Test hook: the allocation with number `ordinal` (1 = the next one)
 * returns NULL; all others succeed. 0 disarms. Exactly one failure lets a
 * test sweep the ordinals and see every allocation of a path in turn.
 * Process-global and one-shot: tests must disarm (0) before any assertion,
 * otherwise a failing assert leaves the hook armed for the next test. */
void brd_alloc_fail_at(unsigned ordinal);
