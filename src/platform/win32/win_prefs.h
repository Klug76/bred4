#pragma once
#include <stdbool.h>

/*
 * win_prefs.h — application preferences persisted in settings.ini.
 *
 * The module owns both the runtime copy and the disk copy. Changes are
 * merged field by field against the snapshot loaded at startup, so an
 * instance that only toggles line numbers does not overwrite a reload
 * policy changed by another instance.
 */

typedef enum {
    WIN_RELOAD_TOAST = 0,
    WIN_RELOAD_ASK   = 1,
    WIN_RELOAD_AUTO  = 2,
} WinReloadOnActivate;

typedef struct {
    WinReloadOnActivate reload_on_activate;
    bool show_line_numbers;
    bool highlight_brackets;
    int split_permille;   /* 50..950; invalid becomes the default */
    bool find_avoid_occlusion;   /* move the find widget off the match */
} WinSettings;

/* Reads settings.ini once per call; missing/corrupt file yields defaults.
 * Returns false when the file was absent or rejected. */
bool win_prefs_load(void);

/* Loads lazily on first use. */
const WinSettings *win_prefs_get(void);

/* Stores values; only fields changed since the last successful load/save
 * are written. Returns false when the disk write failed. */
bool win_prefs_set(const WinSettings *values);

/* Retries fields that are still pending after a failed write. */
bool win_prefs_flush(void);
