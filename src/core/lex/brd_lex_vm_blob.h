#pragma once
#include <stdint.h>
#include "core/lex/brd_lang.h"
#include "core/lex/brd_lex_vm_tables.h"

/*
 * brd_lex_vm_blob.h — storage envelope for tier-A grammar tables.
 *
 * tools/gen_lex_vm.py emits one raw-deflate stream (level 9) per language
 * over a little-endian packed image: a fixed header (magic, version, raw
 * size, root state, counts, offsets) followed by the grammar arrays, with
 * element fields packed without C padding. brd_lex_vm_grammar() inflates
 * the stream once per process, rebuilds the BrdLexVmGrammar in heap memory
 * and caches it for the process lifetime.
 */

typedef struct {
    const unsigned char *data;
    uint32_t comp_size;
    uint32_t raw_size;
} BrdLexVmBlob;

/* Provider seam: the default provider returns the built-in blob of a
 * language; a resource-backed loader (RCDATA) can replace it later. */
typedef const BrdLexVmBlob *(*BrdLexVmBlobProviderFn)(BrdLang lang);

#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
/* Test seams: swap the byte source and drop the cached grammars. Bytes
 * already inflated stay allocated (debug builds only). */
void brd_lex_vm_debug_set_blob_provider(BrdLexVmBlobProviderFn fn);
void brd_lex_vm_debug_reset_cache(void);
#endif
