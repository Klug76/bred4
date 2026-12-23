#pragma once
#include <stdint.h>
#include <stdbool.h>

/*
 * brd_word.h — word boundaries for double-click, Ctrl+Left/Right and
 * word delete.
 *
 * Three classes: WORD = Alphabetic | Nd | '_' with its attached grapheme
 * extends (é is one word); WS = ASCII space and TAB; OTHER = everything
 * else (punctuation, byte escapes, emoji, Unicode spaces). Movement,
 * double-click and word delete cover ONE class run per press — a
 * whitespace run never merges with adjacent punctuation.
 *
 * All offsets are byte offsets; callers hand cluster-boundary offsets.
 */

/* End of the class run starting at off (word runs include extends). */
uint32_t brd_word_next(const uint8_t *text, uint32_t len, uint32_t off);

/* Start of the class run ending at off. */
uint32_t brd_word_prev(const uint8_t *text, uint32_t len, uint32_t off);

/* Boundaries of the class run containing off (snapped into the
 * enclosing cluster first); past the end yields {len, len}. A mark
 * cluster right after a TAB snaps to the TAB and yields its run. */
void brd_word_expand(const uint8_t *t, uint32_t len, uint32_t off,
                     uint32_t *out_start, uint32_t *out_end);

/* Word-ness of the cluster starting at off (false past the end).
 * TAB and byte-escape clusters are never words. */
bool brd_word_cluster_is_word(const uint8_t *t, uint32_t len, uint32_t off);

/* Word-ness of the cluster ending at off (false at 0). */
bool brd_word_cluster_is_word_before(const uint8_t *t, uint32_t len,
                                     uint32_t off);