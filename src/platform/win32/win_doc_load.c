#include "win_doc_load.h"
#include <stdlib.h>

WinDocLoadStatus win_doc_build_from_mem(uint8_t *buf, size_t len, int enc,
                                        BrdEncHint hint, FloPool *pool,
                                        WinLoadedDoc *out)
{
    if (out) {
        out->file = NULL;
        out->doc = NULL;
    }
    if (!buf || !out || !pool) {
        free(buf);
        return WIN_DOC_LOAD_DECODE;
    }

    bool auto_enc = enc == BRD_ENC_AUTO;
    BrdEncoding pick = auto_enc
        ? brd_detect_no_bom(buf, len < BRD_DETECT_SLICE ? len : BRD_DETECT_SLICE,
                            hint)
        : (BrdEncoding)enc;

    BrdFile *file = auto_enc
        ? brd_file_from_mem_enc(buf, len, pick)
        : brd_file_from_mem_force(buf, len, pick);
    if (!file) return WIN_DOC_LOAD_DECODE;

    BrdDoc *doc = brd_doc_from_file(file, pool);
    if (!doc) {
        out->file = file;
        return WIN_DOC_LOAD_DOC;
    }
    /* Seed the scroll width cheaply; the exact cell pass runs on the
     * background timer, so opening does not walk every cluster. */
    brd_cells_max_prime(doc);
    out->file = file;
    out->doc = doc;
    return WIN_DOC_LOAD_OK;
}

void win_doc_loaded_close(WinLoadedDoc *d)
{
    if (!d) return;
    if (d->doc) {
        brd_doc_close(d->doc);
        d->doc = NULL;
    }
    if (d->file) {
        brd_file_close(d->file);
        d->file = NULL;
    }
}
