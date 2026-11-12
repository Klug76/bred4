#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "core/lex/brd_lang.h"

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

/* Per-type syntax policy: Auto follows the file name/first line, On uses
 * the selected language, Off disables highlighting for the type. */
typedef enum {
    WIN_HL_AUTO = 0,
    WIN_HL_ON   = 1,
    WIN_HL_OFF  = 2,
} WinHighlightMode;

#define WIN_PREFS_TYPE_MAX 16
#define WIN_PREFS_EXT_MAX  16

#define WIN_FONT_PT_DEFAULT 12
#define WIN_FONT_PT_MIN      6
#define WIN_FONT_PT_MAX     72

/* Out-of-range values fall back to the default instead of clamping, so a
 * corrupt file does not silently pin the editor to an edge. */
int win_font_pt_or_default(int pt);

typedef struct {
    char     ext[WIN_PREFS_EXT_MAX]; /* lowercase, no dot */
    uint8_t  mode;                   /* WinHighlightMode */
    int32_t  lang;                   /* BrdLang when mode == ON */
} WinTypeSyntax;

typedef struct {
    WinReloadOnActivate reload_on_activate;
    bool show_line_numbers;
    bool highlight_brackets;
    bool syntax_highlight;        /* master switch for the A/B highlighter */
    bool dark_theme;              /* editor palette: 0 light, 1 dark */
    int font_pt;                  /* base editor font size in points */
    int split_permille;   /* 50..950; invalid becomes the default */
    bool find_avoid_occlusion;   /* move the find widget off the match */
    uint8_t type_count;
    WinTypeSyntax types[WIN_PREFS_TYPE_MAX];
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

/* 0 = keep auto detection, 1 = use *out_lang, 2 = highlighting off.
 * The per-type entry wins over the master switch; a missing entry or the
 * Auto mode keeps the normal name/first-line detection. */
int win_prefs_highlight_for_path(const WinSettings *s, const char *utf8_path,
                                 int *out_lang);

/* Per-type map editing (settings UI); ext is case-insensitive, no dot. */
const WinTypeSyntax *win_prefs_type(const WinSettings *s, const char *ext);
bool win_prefs_set_type(WinSettings *s, const char *ext, int mode, int lang);

bool win_prefs_equal(const WinSettings *a, const WinSettings *b);
