#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "core/lex/brd_lang.h"
#include "core/brd_indent.h"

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

/* Per-type diagnostics policy; DEFAULT means "on" for a language whose
 * validator exists. */
typedef enum {
    WIN_DIAG_DEFAULT = 0,
    WIN_DIAG_ON      = 1,
    WIN_DIAG_OFF     = 2,
} WinDiagMode;

/* Theme selector persisted as theme=auto|light|dark. The legacy
 * dark_theme=0|1 key migrates to an explicit Light/Dark, never to Auto.
 * Names are prefixed to stay distinct from the resolved WIN_THEME_*
 * palette kinds in render/win_theme.h. */
typedef enum {
    WIN_THEME_MODE_AUTO = 0,
    WIN_THEME_MODE_LIGHT = 1,
    WIN_THEME_MODE_DARK = 2,
} WinThemeMode;

/* Renderer backend persisted as renderer=auto|d2d|d3d. Auto uses the
 * D3D11 flip target when its interfaces are present and falls back to
 * the D2D HWND target. Values match BRD_RENDER_BACKEND_* by design;
 * win_main maps them explicitly. */
typedef enum {
    WIN_RENDER_D2D = 0,
    WIN_RENDER_D3D = 1,
    WIN_RENDER_AUTO = 2,
} WinRenderBackend;

/* In-memory capacity only; settings.ini is a plain key/value list and does
 * not encode the array size, so raising this needs no migration. */
#define WIN_PREFS_TYPE_MAX 64
#define WIN_PREFS_EXT_MAX  16
#define WIN_PREFS_KEY_MAX  48

#define WIN_FONT_PT_DEFAULT 12
#define WIN_FONT_PT_MIN      6
#define WIN_FONT_PT_MAX     72

/* Out-of-range values fall back to the default instead of clamping, so a
 * corrupt file does not silently pin the editor to an edge. */
int win_font_pt_or_default(int pt);

/* Resolves the mode against the system preference; Auto follows it.
 * Header-only: win_ui.c lives in object libraries linked by many test
 * targets that do not carry win_prefs.c. */
static inline bool win_prefs_theme_effective(WinThemeMode mode,
                                             bool system_dark)
{
    if (mode == WIN_THEME_MODE_DARK) return true;
    if (mode == WIN_THEME_MODE_LIGHT) return false;
    return system_dark;
}

typedef struct {
    char     ext[WIN_PREFS_EXT_MAX]; /* lowercase, no dot */
    char     syntax[WIN_PREFS_EXT_MAX]; /* language id; "" = any syntax */
    uint8_t  mode;                   /* WinHighlightMode */
    int32_t  lang;                   /* BrdLang when mode == ON */
    uint8_t  diag;                   /* WinDiagMode: error underlines */
    uint8_t  diag_tip;               /* WinDiagMode: error tooltips */
    int16_t  tab_size;               /* 0 = not set (language default) */
    int8_t   indent_mode;            /* -1 unset, 0 auto, 1 spaces, 2 tabs */
    int8_t   vspace;                 /* -1 unset, 0 off, 1 on */
} WinTypeSyntax;

typedef struct {
    WinReloadOnActivate reload_on_activate;
    bool show_line_numbers;
    bool highlight_brackets;
    bool syntax_highlight;        /* master switch for the A/B highlighter */
    uint8_t theme;                /* WinThemeMode: editor palette selector */
    uint8_t renderer;             /* WinRenderBackend: window target */
    bool system_file_dialogs;     /* use native IFileDialog open/save */
    int font_pt;                  /* base editor font size in points */
    int split_permille;   /* 50..950; invalid becomes the default */
    bool find_avoid_occlusion;   /* move the find widget off the match */
    bool print_syntax_colors;    /* [print] syntax colors, default off */
    bool print_page_numbers;     /* [print] "N / M" footer, default on  */
    int32_t print_margin_x_mm;   /* [print] left/right, 0..50, dflt 20 */
    int32_t print_margin_y_mm;   /* [print] top/bottom, 0..50, dflt 15 */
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

/* Reverts the in-memory values to a snapshot without touching the disk.
 * Used to undo a failed win_prefs_set so a pending flush keeps nothing. */
void win_prefs_restore(const WinSettings *values);

/* Retries fields that are still pending after a failed write. */
bool win_prefs_flush(void);

/* 0 = keep auto detection, 1 = use *out_lang, 2 = highlighting off.
 * The per-type entry wins over the master switch; a missing entry or the
 * Auto mode keeps the normal name/first-line detection. */
int win_prefs_highlight_for_path(const WinSettings *s, const char *utf8_path,
                                 int *out_lang);

/* Three-way merge of the per-type table for a save: `base` is what this
 * process loaded, `mine` is its current table, `theirs` is a fresh read from
 * disk. Local changes and deletions win; entries added or changed by another
 * instance survive unless this instance changed the same field. Local
 * entries are kept first; *out_dropped counts disk-only entries lost to the
 * WIN_PREFS_TYPE_MAX cap. */
uint8_t win_prefs_type_merge(const WinSettings *base, const WinSettings *mine,
                             const WinTypeSyntax *theirs,
                             uint8_t theirs_count, WinTypeSyntax *out,
                             uint8_t *out_dropped);

/* Last dot suffix, lowercase; extensionless paths use "txt". */
void win_prefs_ext_for_path(const char *utf8_path,
                            char out[WIN_PREFS_EXT_MAX]);

/* Exact (ext, syntax) entry; syntax "" is the legacy wildcard entry. */
const WinTypeSyntax *win_prefs_type_entry(const WinSettings *s,
                                          const char *ext,
                                          const char *syntax);
/* Exact entry, then the wildcard entry for the same extension. */
const WinTypeSyntax *win_prefs_type_for(const WinSettings *s,
                                        const char *ext,
                                        const char *syntax);

/* Per-type map editing (settings UI); ext is case-insensitive, no dot.
 * syntax "" edits the legacy wildcard entry. */
const WinTypeSyntax *win_prefs_type(const WinSettings *s, const char *ext);
bool win_prefs_set_type(WinSettings *s, const char *ext, int mode, int lang);
bool win_prefs_set_diag(WinSettings *s, const char *ext, int diag);
bool win_prefs_set_diag_tip(WinSettings *s, const char *ext, int diag_tip);
bool win_prefs_set_type_syntax(WinSettings *s, const char *ext,
                               const char *syntax, int mode, int lang);
bool win_prefs_set_diag_syntax(WinSettings *s, const char *ext,
                               const char *syntax, int diag);
bool win_prefs_set_diag_tip_syntax(WinSettings *s, const char *ext,
                                   const char *syntax, int diag_tip);

/* Per-type indentation overrides; tab_size 0, indent_mode -1 and negative
 * vspace leave the field unset (the language default applies). */
bool win_prefs_set_indent_syntax(WinSettings *s, const char *ext,
                                 const char *syntax, int tab_size,
                                 int indent_mode, int vspace);

/* Clears the selected per-type indentation fields back to "unset" (the
 * language default applies). An entry left with no other settings is
 * removed. */
enum {
    WIN_INDENT_CLEAR_TAB    = 1u << 0,
    WIN_INDENT_CLEAR_MODE   = 1u << 1,
    WIN_INDENT_CLEAR_VSPACE = 1u << 2,
};
bool win_prefs_clear_indent_syntax(WinSettings *s, const char *ext,
                                   const char *syntax, unsigned fields);

/* Settings UI choice: a field equal to the language default clears its
 * override; a non-default field is stored only when it differs from the
 * effective value. Pass -1 to leave a field alone. */
bool win_prefs_apply_indent_choice(WinSettings *s, const char *ext,
                                   const char *syntax, int tab_size,
                                   int indent_mode, int vspace);

/* Per-path policy with an explicit syntax; the exact entry wins over the
 * wildcard entry. */
int win_prefs_highlight_for_path_ex(const WinSettings *s,
                                    const char *utf8_path,
                                    const char *syntax, int *out_lang);
bool win_prefs_diag_for_path_ex(const WinSettings *s, const char *utf8_path,
                                const char *syntax);
bool win_prefs_diag_tip_for_path_ex(const WinSettings *s,
                                    const char *utf8_path,
                                    const char *syntax);

/* Effective indentation for a path + syntax: the per-type override over
 * brd_indent_defaults(). */
void win_prefs_indent_for_path_ex(const WinSettings *s, const char *utf8_path,
                                  const char *syntax, BrdIndentPrefs *out);
void win_prefs_indent_for_ext_ex(const WinSettings *s, const char *ext,
                                 const char *syntax, BrdIndentPrefs *out);

/* Per-path diagnostics policy; true unless the type opted out. */
bool win_prefs_diag_for_path(const WinSettings *s, const char *utf8_path);
bool win_prefs_diag_tip_for_path(const WinSettings *s, const char *utf8_path);

bool win_prefs_equal(const WinSettings *a, const WinSettings *b);

/* Same as win_prefs_equal, but per-type entries are compared by their
 * effective exact->wildcard policy; extra Auto/Default entries and
 * diagnostics On-vs-Default do not count as changes. */
bool win_prefs_effective_equal(const WinSettings *a, const WinSettings *b);
