#include "brd_lex_inflate.h"
#include <stdlib.h>
#include "core/lex/miniz/miniz_tinfl.h"

int brd_lex_inflate_raw(const void *src, size_t src_len,
                        void *dst, size_t dst_size)
{
    tinfl_decompressor *d;
    size_t in_used = src_len;
    size_t out_used = dst_size;
    tinfl_status st;

    if (!src || !dst)
        return 0;
    d = (tinfl_decompressor *)malloc(sizeof(*d));
    if (!d)
        return 0;
    tinfl_init(d);
    st = tinfl_decompress(d, (const mz_uint8 *)src, &in_used,
                          (mz_uint8 *)dst, (mz_uint8 *)dst, &out_used,
                          TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    free(d);
    return st == TINFL_STATUS_DONE && in_used == src_len
        && out_used == dst_size;
}
