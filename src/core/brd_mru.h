#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * brd_mru.h — recent-files list, find/replace history and their text form.
 *
 * Paths are opaque UTF-8 strings supplied by the platform; this module
 * performs no filesystem access. Entries are ordered most recent first.
 * The format is line-oriented: "version=5", then sections [recent],
 * [find], [replace] and [settings]. A [recent] line is a tab-separated
 * record (used_ft, caret row/col, raw-file anchor offsets, h/v scroll,
 * encoding; encoding precedes the path, -1 means auto-detect). A [find]
 * line is "flags=<decimal>" or "pattern=<percent-escaped UTF-8>"; a
 * [replace] line is "text=<percent-escaped UTF-8>"; [settings] lines are
 * "reload_on_activate=0|1|2" (0 = toast, 1 = ask, 2 = automatic; absent
 * means automatic) and "show_line_numbers=0|1" (absent means shown).
 * Numeric BrdEncoding values are part of the format:
 * append new encodings, never reorder the existing ones. Malformed records
 * are dropped individually; a bad header rejects the whole file.
 * version<=4 files are not read: the list and the find history reset once
 * (the project is not beta).
 */

#define BRD_MRU_CAP 16
#define BRD_MRU_ENC_AUTO (-1)

typedef struct {
    char    *path;         /* UTF-8, owned */
    uint64_t used_ft;      /* FILETIME; orders entries across processes */
    int32_t  encoding;     /* BRD_MRU_ENC_AUTO or a BrdEncoding value */
    int32_t  caret_row;
    int32_t  caret_col;
    uint64_t src_off;      /* UINT64_MAX = no raw-file anchor */
    uint64_t src_line_off;
    bool     src_at_eol;
    uint8_t  src_affinity; /* BRD_WRAP_AFFINITY_* */
    int32_t  h_scroll;
    int32_t  v_scroll;
} BrdMruEntry;

/* Find/replace history entries: internal UTF-8 bytes without NUL. Texts
 * longer than this are not remembered, which keeps the settings file
 * small (32 entries fit comfortably in the 64-KiB read budget). */
#define BRD_HIST_CAP 16
#define BRD_HIST_TEXT_MAX 256

typedef struct {
    uint16_t len;
    uint8_t  text[BRD_HIST_TEXT_MAX];
} BrdHistEntry;

/* Persisted [find] option bits. Bits 0-1 are BrdFindFlags; the platform
 * adds wrap (default on). The replace row is not persisted: Ctrl+F always
 * opens it collapsed and Ctrl+H always expands it. */
#define BRD_FIND_PREF_WRAP    4u

/* Find options, persisted with the history: bit 0 = match case,
 * bit 1 = whole word, bit 2 = wrap around. */
typedef struct {
    BrdHistEntry find[BRD_HIST_CAP];
    int          find_count;
    BrdHistEntry replace[BRD_HIST_CAP];
    int          replace_count;
    uint32_t     flags;
} BrdFindPrefs;

/* What to do on window activation when the file changed on disk. */
typedef enum {
    BRD_RELOAD_TOAST = 0,   /* notify only */
    BRD_RELOAD_ASK   = 1,   /* ask before reloading */
    BRD_RELOAD_AUTO  = 2,   /* silent reload of a clean buffer; default */
} BrdReloadOnActivate;

/* Application options persisted in [settings]. */
typedef struct {
    BrdReloadOnActivate reload_on_activate;
    bool show_line_numbers;
} BrdSettings;

typedef struct {
    BrdMruEntry *items;
    size_t       count;
    BrdFindPrefs find;
    BrdSettings  settings;
    /* An explicit in-memory change wins over the disk copy during the
     * read-merge-write in win_mru_save(). */
    bool         settings_dirty;
} BrdMru;

/* Push text to the front of one history list: exact dedupe, capped, and
 * texts beyond BRD_HIST_TEXT_MAX are not stored. */
void brd_hist_push(BrdHistEntry *list, int *count,
                   const uint8_t *text, uint32_t len);

void brd_mru_init(BrdMru *m);
void brd_mru_free(BrdMru *m);

/* Insert or refresh an entry and lift it to the front. path and the view
 * fields (including encoding) are copied; view->path is ignored and view
 * may be NULL (a new entry then gets BRD_MRU_ENC_AUTO). */
bool brd_mru_touch(BrdMru *m, const char *path, const BrdMruEntry *view);

/* Refresh an existing entry only; a missing path is not inserted. */
bool brd_mru_update_view(BrdMru *m, const char *path,
                         const BrdMruEntry *view);

bool brd_mru_remove(BrdMru *m, const char *path);
void brd_mru_clear(BrdMru *m);

/* Union by path, newer used_ft wins; the result is capped and ordered. */
void brd_mru_merge(BrdMru *dst, const BrdMru *src);

/* Serialize to a malloc'd NUL-terminated buffer; *out_len excludes the
 * terminator. NULL on allocation failure. */
char *brd_mru_serialize(const BrdMru *m, size_t *out_len);

/* Replace m with the parsed contents. Returns false on a bad/absent
 * header (m is left empty); bad records are skipped. */
bool brd_mru_parse(BrdMru *m, const char *text, size_t len);
