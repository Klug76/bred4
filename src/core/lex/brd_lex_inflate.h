#pragma once
#include <stddef.h>

/* Inflates one raw deflate stream. Returns 1 only when the stream ends
 * cleanly, consumes exactly src_len bytes and produces exactly dst_size
 * bytes; 0 on any failure or size mismatch. */
int brd_lex_inflate_raw(const void *src, size_t src_len,
                        void *dst, size_t dst_size);
