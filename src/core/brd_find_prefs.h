#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * brd_find_prefs.h — find/replace history and options, and their text form.
 *
 * This store is independent of the recent-files list: the platform writes it
 * to find.ini. Texts are internal UTF-8 bytes without a NUL; entries longer
 * than BRD_HIST_TEXT_MAX are not remembered. flags persists the search
 * options (bits 0-1 are brd_search flags, bit 2 is wrap, bit 3 is
 * search-as-you-type).
 */

#define BRD_HIST_CAP 16
#define BRD_HIST_TEXT_MAX 256
#define BRD_FIND_PREF_WRAP 4u
#define BRD_FIND_PREF_LIVE 8u

typedef struct {
    uint16_t len;
    uint8_t  text[BRD_HIST_TEXT_MAX];
} BrdHistEntry;

typedef struct {
    BrdHistEntry find[BRD_HIST_CAP];
    int          find_count;
    BrdHistEntry replace[BRD_HIST_CAP];
    int          replace_count;
    uint32_t     flags;
} BrdFindPrefs;

/* Empty histories, wrap and search-as-you-type on. */
void brd_find_prefs_init(BrdFindPrefs *p);
bool brd_find_prefs_equal(const BrdFindPrefs *a, const BrdFindPrefs *b);

/* Serialize to a malloc'd NUL-terminated buffer; *out_len excludes the
 * terminator. NULL on allocation failure. */
char *brd_find_prefs_serialize(const BrdFindPrefs *p, size_t *out_len);

/* Replaces p with the parsed contents; a bad/absent header leaves defaults
 * and returns false. Malformed entries are dropped individually. */
bool brd_find_prefs_parse(BrdFindPrefs *p, const char *text, size_t len);

/* Keep the local flags; append disk-only history entries at the tail. */
void brd_find_prefs_merge(BrdFindPrefs *dst, const BrdFindPrefs *disk);
