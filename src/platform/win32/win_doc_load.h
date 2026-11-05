#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "core/brd_detect.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/flo_pool.h"

/*
 * win_doc_load.h — the one place that turns a raw byte buffer into the
 * BrdFile + BrdDoc pair. Shared by the main loader and the open-dialog
 * preview; the pool is borrowed, the returned file/doc are owned.
 */

typedef struct {
    BrdFile *file;
    BrdDoc  *doc;
} WinLoadedDoc;

typedef enum {
    WIN_DOC_LOAD_OK = 0,
    WIN_DOC_LOAD_DECODE,   /* buffer consumed, no file produced */
    WIN_DOC_LOAD_DOC,      /* file retained in out->file, doc is NULL */
} WinDocLoadStatus;

/* Takes ownership of buf (consumed in every case). enc == BRD_ENC_AUTO
 * detects over the leading slice with hint; an explicit enc forces it.
 * On WIN_DOC_LOAD_DOC the caller owns out->file for diagnostics/close. */
WinDocLoadStatus win_doc_build_from_mem(uint8_t *buf, size_t len, int enc,
                                        BrdEncHint hint, FloPool *pool,
                                        WinLoadedDoc *out);

/* Doc first, then its file; safe on a zeroed value. */
void win_doc_loaded_close(WinLoadedDoc *d);
