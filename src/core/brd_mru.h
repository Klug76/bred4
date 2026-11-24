#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "brd_view_persist.h"

/*
 * brd_mru.h — recent-files list and its text form.
 *
 * Paths are opaque UTF-8 strings supplied by the platform; this module
 * performs no filesystem access. Two paths are the same entry when their
 * bytes are equal, or when they fold to the same Unicode simple case fold
 * after brd_mru_set_fold_case(true) (NTFS, APFS and HFS+ compare names
 * case-insensitively; Linux does not). A matching entry adopts the
 * caller's spelling. Link aliases, 8.3 short names and Unicode
 * normalization variants stay distinct entries by design. The format is
 * line-oriented: "version=2", then a [recent] section whose
 * lines are tab-separated records: used_ft, encoding, view flags, caret
 * row/col/cell, raw-file anchor offsets, at-eol/affinity, h/v scroll,
 * language id ("none"/"" accepted) and the percent-escaped path. Malformed
 * records are dropped individually; a bad header rejects the whole file.
 * Numeric BrdEncoding values are part of the format: append new encodings,
 * never reorder the existing ones.
 */

#define BRD_MRU_CAP 16
#define BRD_MRU_LANG_MAX 16

typedef struct {
    char           *path;      /* UTF-8, owned */
    uint64_t        used_ft;   /* FILETIME; orders entries across processes */
    int32_t         encoding;  /* BRD_ENC_AUTO or a BrdEncoding value */
    char            lang[BRD_MRU_LANG_MAX]; /* per-file language or "" = auto */
    BrdViewPersist  view;
} BrdMruEntry;

typedef struct {
    BrdMruEntry *items;
    size_t       count;
    bool         fold_case; /* platform compares names case-insensitively */
} BrdMru;

void brd_mru_init(BrdMru *m);
void brd_mru_free(BrdMru *m);

/* Path identity for lookups, merges and dedupe. Set it before parsing or
 * merging; the default is byte equality. */
void brd_mru_set_fold_case(BrdMru *m, bool fold);

/* Insert or refresh an entry and lift it to the front. path and the view
 * fields (including encoding) are copied; view->path is ignored and view
 * may be NULL (a new entry then gets BRD_ENC_AUTO). */
bool brd_mru_touch(BrdMru *m, const char *path, const BrdMruEntry *view);

/* Refresh an existing entry only; a missing path is not inserted. */
bool brd_mru_update_view(BrdMru *m, const char *path,
                         const BrdMruEntry *view);

bool brd_mru_remove(BrdMru *m, const char *path);

/* Re-key an entry after the platform canonicalizes a path (realpath and
 * the like): the old string is freed. False on a bad index or OOM. */
bool brd_mru_rekey(BrdMru *m, size_t idx, const char *path);

/* Order by used_ft and collapse entries whose paths compare equal.
 * Platforms call it after canonicalizing the loaded paths. */
void brd_mru_dedupe(BrdMru *m);

void brd_mru_clear(BrdMru *m);

/* Union by path, newer used_ft wins; the result is capped and ordered. */
void brd_mru_merge(BrdMru *dst, const BrdMru *src);

/* Store the per-file language ("", "none" or a brd_lang_name id). The
 * entry is lifted to the front; a missing path, an unknown id or a name
 * longer than the field is rejected. */
bool brd_mru_set_lang(BrdMru *m, const char *path, const char *lang);

/* Serialize to a malloc'd NUL-terminated buffer; *out_len excludes the
 * terminator. NULL on allocation failure. */
char *brd_mru_serialize(const BrdMru *m, size_t *out_len);

/* Replace m with the parsed contents. Returns false on a bad/absent
 * header (m is left empty); bad records are skipped. */
bool brd_mru_parse(BrdMru *m, const char *text, size_t len);
