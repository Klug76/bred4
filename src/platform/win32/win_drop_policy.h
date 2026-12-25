#pragma once
#include <windows.h>
#include <stdbool.h>

/*
 * win_drop_policy.h — pure decisions for the multi-file drop list.
 *
 * Input paths are already normalized by win_path_lexical(); this module
 * performs no I/O, creates no windows and reads no settings, so it is
 * testable without a desktop. Ordinal case-insensitive comparisons keep
 * the decisions locale-independent.
 */

#define WIN_DROP_DIRECT_MAX   3
#define WIN_DROP_CHECK_MAX    32
#define WIN_DROP_COLLECT_MAX  512

typedef struct {
    const WCHAR *path;
    bool is_dir;
} WinDropItem;

typedef enum {
    WIN_DROP_MODE_NONE = 0,   /* nothing to open */
    WIN_DROP_MODE_DIRECT,     /* 1..3 files, no dialog */
    WIN_DROP_MODE_DIALOG,     /* 4+ files, checkbox list */
} WinDropMode;

typedef struct {
    WinDropMode mode;
    int files;                /* non-directory items */
} WinDropDecision;

bool win_drop_path_eq(const WCHAR *a, const WCHAR *b);

/* Removes empty paths and duplicates in place; the first occurrence
 * wins. Returns the new count. */
int win_drop_dedupe(WinDropItem *items, int count);

int win_drop_file_count(const WinDropItem *items, int count);

WinDropDecision win_drop_decide(const WinDropItem *items, int count);

/* Checks the first min(WIN_DROP_CHECK_MAX, files) files; folders stay
 * unchecked. */
void win_drop_default_checked(const WinDropItem *items, int count,
                              bool *checked);

/* First checked file index, or -1. */
int win_drop_first_checked(const WinDropItem *items, int count,
                           const bool *checked);

/* Toast text for dropped items whose path does not fit MAX_PATH; empty when
 * nothing was skipped. */
void win_drop_skip_notice(unsigned skipped, WCHAR *out, size_t cap);
