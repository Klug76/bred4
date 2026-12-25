#include "win_prefs.h"
#include "win_print.h"
#include "win_state_file.h"
#include "win_log.h"
#include "win_split.h"
#include "core/brd_ini.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PREF_RELOAD  0x1u
#define PREF_LINES   0x2u
#define PREF_SPLIT   0x4u
#define PREF_FIND_AVOID 0x8u
#define PREF_BRACKETS   0x10u
#define PREF_HIGHLIGHT  0x20u
#define PREF_THEME      0x40u
#define PREF_FONT       0x80u
#define PREF_FILE_DIALOGS 0x100u
#define PREF_RENDERER   0x200u
#define PREF_PRINT      0x400u
#define PREF_PRINT_MARGIN 0x800u

static WinState g_state = { L"settings.ini", L"Local\\Bred4Prefs", NULL };
static bool g_cleanup_done;
static bool g_loaded;
static WinSettings g_current;
static WinSettings g_loaded_values;

int win_font_pt_or_default(int pt)
{
    if (pt < WIN_FONT_PT_MIN || pt > WIN_FONT_PT_MAX)
        return WIN_FONT_PT_DEFAULT;
    return pt;
}

static const char *theme_name(WinThemeMode mode)
{
    switch (mode) {
    case WIN_THEME_MODE_LIGHT: return "light";
    case WIN_THEME_MODE_DARK:  return "dark";
    case WIN_THEME_MODE_AUTO:  break;
    }
    return "auto";
}

static void theme_from_value(const char *v, size_t len,
                             uint8_t *out, bool *have)
{
    if (len == 4 && memcmp(v, "auto", 4) == 0)
        *out = WIN_THEME_MODE_AUTO;
    else if (len == 5 && memcmp(v, "light", 5) == 0)
        *out = WIN_THEME_MODE_LIGHT;
    else if (len == 4 && memcmp(v, "dark", 4) == 0)
        *out = WIN_THEME_MODE_DARK;
    else
        return;
    *have = true;
}

static const char *renderer_name(WinRenderBackend backend)
{
    switch (backend) {
    case WIN_RENDER_D2D: return "d2d";
    case WIN_RENDER_D3D: return "d3d";
    case WIN_RENDER_AUTO: break;
    }
    return "auto";
}

static bool renderer_from_value(const char *v, size_t len, uint8_t *out)
{
    if (len == 4 && memcmp(v, "auto", 4) == 0)  { *out = WIN_RENDER_AUTO; return true; }
    if (len == 3 && memcmp(v, "d2d", 3) == 0)   { *out = WIN_RENDER_D2D;  return true; }
    if (len == 3 && memcmp(v, "d3d", 3) == 0)   { *out = WIN_RENDER_D3D;  return true; }
    return false;
}

static WinSettings prefs_defaults(void)
{
    WinSettings s = {
        .reload_on_activate = WIN_RELOAD_AUTO,
        .show_line_numbers = true,
        .highlight_brackets = true,
        .syntax_highlight = true,
        .theme = WIN_THEME_MODE_AUTO,
        .renderer = WIN_RENDER_AUTO,
        .system_file_dialogs = false,
        .font_pt = WIN_FONT_PT_DEFAULT,
        .split_permille = WIN_SPLIT_PERMILLE_DEFAULT,
        .find_avoid_occlusion = false,
        .print_syntax_colors = false,
        .print_page_numbers = true,
        .print_margin_x_mm = WIN_PRINT_MARGIN_X_DEFAULT,
        .print_margin_y_mm = WIN_PRINT_MARGIN_Y_DEFAULT,
    };
    return s;
}

static int32_t margin_mm_or_default(int32_t mm, int32_t fallback)
{
    return mm >= 0 && mm <= WIN_PRINT_MARGIN_MAX_MM ? mm : fallback;
}

static bool parse_margin_mm(const char *v, size_t len, int32_t *out)
{
    if (!v || !out || len == 0 || len > 2) return false;
    int32_t mm = 0;
    for (size_t i = 0; i < len; i++) {
        if (v[i] < '0' || v[i] > '9') return false;
        mm = mm * 10 + (v[i] - '0');
    }
    if (mm > WIN_PRINT_MARGIN_MAX_MM) return false;
    *out = mm;
    return true;
}

static bool ext_char_ok(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
        || c == '-' || c == '_' || c == '+' || c == '.';
}

static bool ext_normalize(const char *src, size_t len,
                          char out[WIN_PREFS_EXT_MAX])
{
    if (!src || len == 0 || len >= WIN_PREFS_EXT_MAX) return false;
    for (size_t i = 0; i < len; i++) {
        char c = src[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (!ext_char_ok(c)) return false;
        out[i] = c;
    }
    out[len] = 0;
    return true;
}

static bool ext_from_path(const char *path, char out[WIN_PREFS_EXT_MAX])
{
    if (!path || !path[0]) return false;
    const char *base = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    const char *dot = NULL;
    for (const char *p = base; *p; p++)
        if (*p == '.') dot = p;
    if (!dot || !dot[1]) return false;
    return ext_normalize(dot + 1, (size_t)(strlen(dot + 1)), out);
}

void win_prefs_ext_for_path(const char *utf8_path,
                            char out[WIN_PREFS_EXT_MAX])
{
    if (!ext_from_path(utf8_path, out)) memcpy(out, "txt", 4);
}

static bool syntax_char_ok(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
        || c == '-' || c == '_';
}

static bool syntax_normalize(const char *src, size_t len,
                             char out[WIN_PREFS_EXT_MAX])
{
    if (!src || len == 0 || len >= WIN_PREFS_EXT_MAX) return false;
    char norm[WIN_PREFS_EXT_MAX];
    for (size_t i = 0; i < len; i++) {
        char c = src[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (!syntax_char_ok(c)) return false;
        norm[i] = c;
    }
    norm[len] = 0;
    if (strcmp(norm, "none") != 0
        && brd_lang_from_name(norm) == BRD_LANG_NONE)
        return false;
    memcpy(out, norm, len + 1);
    return true;
}

static bool syntax_arg_normalize(const char *syntax,
                                 char out[WIN_PREFS_EXT_MAX])
{
    if (!syntax || !syntax[0]) {
        out[0] = 0;
        return true;
    }
    return syntax_normalize(syntax, strlen(syntax), out);
}

static bool parse_type_value(const char *v, size_t n, WinTypeSyntax *out)
{
    if (n == 4 && memcmp(v, "auto", 4) == 0) {
        out->mode = WIN_HL_AUTO;
        out->lang = -1;
        return true;
    }
    if (n == 3 && memcmp(v, "off", 3) == 0) {
        out->mode = WIN_HL_OFF;
        out->lang = -1;
        return true;
    }
    if (n > 3 && memcmp(v, "on:", 3) == 0) {
        char name[WIN_PREFS_EXT_MAX];
        size_t len = n - 3;
        if (len >= sizeof name) return false;
        memcpy(name, v + 3, len);
        name[len] = 0;
        BrdLang lang = brd_lang_from_name(name);
        if (lang == BRD_LANG_NONE) return false;
        out->mode = WIN_HL_ON;
        out->lang = (int32_t)lang;
        return true;
    }
    return false;
}

static bool type_key_parse(const char *src, size_t len,
                           char ext[WIN_PREFS_EXT_MAX],
                           char syntax[WIN_PREFS_EXT_MAX])
{
    if (!src || len == 0) return false;
    const char *at = (const char *)memchr(src, '@', len);
    size_t ext_len = at ? (size_t)(at - src) : len;
    if (!ext_normalize(src, ext_len, ext)) return false;
    if (!at) {
        syntax[0] = 0;
        return true;
    }
    return syntax_normalize(at + 1, len - ext_len - 1, syntax);
}

static void type_key_format(char *buf, size_t cap, const char *prefix,
                            const WinTypeSyntax *t)
{
    if (t->syntax[0])
        snprintf(buf, cap, "%s%s@%s", prefix, t->ext, t->syntax);
    else
        snprintf(buf, cap, "%s%s", prefix, t->ext);
}

static bool type_key_normalize(const char *ext, const char *syntax,
                               char ext_out[WIN_PREFS_EXT_MAX],
                               char syntax_out[WIN_PREFS_EXT_MAX])
{
    if (!ext_normalize(ext, strlen(ext), ext_out)) return false;
    return syntax_arg_normalize(syntax, syntax_out);
}

static WinTypeSyntax *type_find_mut(WinSettings *s, const char *ext,
                                    const char *syntax)
{
    char e[WIN_PREFS_EXT_MAX], syn[WIN_PREFS_EXT_MAX];
    if (!type_key_normalize(ext, syntax, e, syn)) return NULL;
    for (uint8_t i = 0; i < s->type_count; i++)
        if (strcmp(s->types[i].ext, e) == 0
            && strcmp(s->types[i].syntax, syn) == 0)
            return &s->types[i];
    return NULL;
}

const WinTypeSyntax *win_prefs_type_entry(const WinSettings *s,
                                          const char *ext,
                                          const char *syntax)
{
    if (!s || !ext) return NULL;
    char e[WIN_PREFS_EXT_MAX], syn[WIN_PREFS_EXT_MAX];
    if (!type_key_normalize(ext, syntax, e, syn)) return NULL;
    for (uint8_t i = 0; i < s->type_count; i++)
        if (strcmp(s->types[i].ext, e) == 0
            && strcmp(s->types[i].syntax, syn) == 0)
            return &s->types[i];
    return NULL;
}

const WinTypeSyntax *win_prefs_type_for(const WinSettings *s,
                                        const char *ext,
                                        const char *syntax)
{
    const WinTypeSyntax *t = win_prefs_type_entry(s, ext, syntax);
    if (t) return t;
    if (syntax && syntax[0])
        return win_prefs_type_entry(s, ext, "");
    return NULL;
}

const WinTypeSyntax *win_prefs_type(const WinSettings *s, const char *ext)
{
    return win_prefs_type_entry(s, ext, "");
}

static const WinTypeSyntax *type_find_raw(const WinTypeSyntax *items,
                                          uint8_t count, const char *ext,
                                          const char *syntax)
{
    for (uint8_t i = 0; i < count; i++)
        if (strcmp(items[i].ext, ext) == 0
            && strcmp(items[i].syntax, syntax) == 0)
            return &items[i];
    return NULL;
}

static void type_default_entry(WinTypeSyntax *t, const WinTypeSyntax *key)
{
    memset(t, 0, sizeof *t);
    memcpy(t->ext, key->ext, sizeof t->ext);
    memcpy(t->syntax, key->syntax, sizeof t->syntax);
    t->lang = -1;
    t->indent_mode = -1;
    t->vspace = -1;
}

static bool type_fields_equal(const WinTypeSyntax *a, const WinTypeSyntax *b)
{
    return a->mode == b->mode && a->lang == b->lang
        && a->diag == b->diag && a->diag_tip == b->diag_tip
        && a->tab_size == b->tab_size
        && a->indent_mode == b->indent_mode && a->vspace == b->vspace;
}

static WinTypeSyntax type_merge_fields(const WinTypeSyntax *base,
                                       const WinTypeSyntax *mine,
                                       const WinTypeSyntax *theirs)
{
    WinTypeSyntax out = *mine;
#define MERGE_FIELD(f) out.f = (mine->f != base->f) ? mine->f : theirs->f
    MERGE_FIELD(mode);
    MERGE_FIELD(lang);
    MERGE_FIELD(diag);
    MERGE_FIELD(diag_tip);
    MERGE_FIELD(tab_size);
    MERGE_FIELD(indent_mode);
    MERGE_FIELD(vspace);
#undef MERGE_FIELD
    return out;
}

uint8_t win_prefs_type_merge(const WinSettings *base, const WinSettings *mine,
                             const WinTypeSyntax *theirs,
                             uint8_t theirs_count, WinTypeSyntax *out,
                             uint8_t *out_dropped)
{
    if (out_dropped) *out_dropped = 0;
    if (!base || !mine || !out) return 0;

    uint8_t n = 0;
    uint8_t dropped = 0;
    for (uint8_t i = 0; i < mine->type_count; i++) {
        const WinTypeSyntax *m = &mine->types[i];
        const WinTypeSyntax *b = type_find_raw(base->types, base->type_count,
                                               m->ext, m->syntax);
        const WinTypeSyntax *t = theirs
            ? type_find_raw(theirs, theirs_count, m->ext, m->syntax) : NULL;
        if (b && !t) {
            /* the other instance deleted it; its own edits still win */
            if (type_fields_equal(m, b)) continue;
            out[n++] = *m;
            continue;
        }
        WinTypeSyntax bdef, tdef;
        if (!b) { type_default_entry(&bdef, m); b = &bdef; }
        if (!t) { type_default_entry(&tdef, m); t = &tdef; }
        out[n++] = type_merge_fields(b, m, t);
    }
    for (uint8_t i = 0; i < theirs_count; i++) {
        const WinTypeSyntax *t = &theirs[i];
        if (type_find_raw(mine->types, mine->type_count, t->ext, t->syntax))
            continue;
        if (type_find_raw(base->types, base->type_count, t->ext, t->syntax))
            continue;                      /* deleted by this instance */
        if (n >= WIN_PREFS_TYPE_MAX) {
            dropped++;
            continue;
        }
        out[n++] = *t;
    }
    if (out_dropped) *out_dropped = dropped;
    return n;
}

static WinTypeSyntax *type_ensure_mut(WinSettings *s, const char *ext,
                                      const char *syntax)
{
    WinTypeSyntax *t = type_find_mut(s, ext, syntax);
    if (t) return t;
    char e[WIN_PREFS_EXT_MAX], syn[WIN_PREFS_EXT_MAX];
    if (!type_key_normalize(ext, syntax, e, syn)) return NULL;
    if (s->type_count >= WIN_PREFS_TYPE_MAX) return NULL;
    t = &s->types[s->type_count++];
    memset(t, 0, sizeof *t);
    memcpy(t->ext, e, strlen(e) + 1);
    memcpy(t->syntax, syn, strlen(syn) + 1);
    t->lang = -1;
    t->indent_mode = -1;
    t->vspace = -1;
    return t;
}

bool win_prefs_set_type_syntax(WinSettings *s, const char *ext,
                               const char *syntax, int mode, int lang)
{
    if (!s || !ext || mode < WIN_HL_AUTO || mode > WIN_HL_OFF) return false;
    if (mode == WIN_HL_ON
        && (lang <= BRD_LANG_NONE || lang >= BRD_LANG_COUNT))
        return false;

    WinTypeSyntax *t = type_ensure_mut(s, ext, syntax);
    if (!t) return false;
    t->mode = (uint8_t)mode;
    t->lang = mode == WIN_HL_ON ? lang : -1;
    return true;
}

bool win_prefs_set_type(WinSettings *s, const char *ext, int mode, int lang)
{
    return win_prefs_set_type_syntax(s, ext, "", mode, lang);
}

static bool diag_mode_ok(int mode)
{
    return mode >= WIN_DIAG_DEFAULT && mode <= WIN_DIAG_OFF;
}

bool win_prefs_set_diag_syntax(WinSettings *s, const char *ext,
                               const char *syntax, int diag)
{
    if (!s || !ext || !diag_mode_ok(diag)) return false;
    WinTypeSyntax *t = type_ensure_mut(s, ext, syntax);
    if (!t) return false;
    t->diag = (uint8_t)diag;
    return true;
}

bool win_prefs_set_diag(WinSettings *s, const char *ext, int diag)
{
    return win_prefs_set_diag_syntax(s, ext, "", diag);
}

bool win_prefs_set_diag_tip_syntax(WinSettings *s, const char *ext,
                                   const char *syntax, int diag_tip)
{
    if (!s || !ext || !diag_mode_ok(diag_tip)) return false;
    WinTypeSyntax *t = type_ensure_mut(s, ext, syntax);
    if (!t) return false;
    t->diag_tip = (uint8_t)diag_tip;
    return true;
}

bool win_prefs_set_diag_tip(WinSettings *s, const char *ext, int diag_tip)
{
    return win_prefs_set_diag_tip_syntax(s, ext, "", diag_tip);
}

bool win_prefs_set_indent_syntax(WinSettings *s, const char *ext,
                                 const char *syntax, int tab_size,
                                 int indent_mode, int vspace)
{
    if (!s || !ext) return false;
    if (tab_size < 0 || tab_size > BRD_INDENT_TAB_SIZE_MAX) return false;
    if (indent_mode < -1 || indent_mode > BRD_INDENT_TABS) return false;
    if (vspace < -1 || vspace > 1) return false;
    if (tab_size == 0 && indent_mode < 0 && vspace < 0) return false;
    WinTypeSyntax *t = type_ensure_mut(s, ext, syntax);
    if (!t) return false;
    if (tab_size > 0) t->tab_size = (int16_t)tab_size;
    if (indent_mode >= 0) t->indent_mode = (int8_t)indent_mode;
    if (vspace >= 0) t->vspace = (int8_t)vspace;
    return true;
}

bool win_prefs_clear_indent_syntax(WinSettings *s, const char *ext,
                                   const char *syntax, unsigned fields)
{
    if (!s || !ext) return false;
    WinTypeSyntax *t = type_find_mut(s, ext, syntax);
    if (!t) return true;
    if (fields & WIN_INDENT_CLEAR_TAB)    t->tab_size = 0;
    if (fields & WIN_INDENT_CLEAR_MODE)   t->indent_mode = -1;
    if (fields & WIN_INDENT_CLEAR_VSPACE) t->vspace = -1;

    if (t->mode != WIN_HL_AUTO || t->lang >= 0
        || t->diag != WIN_DIAG_DEFAULT || t->diag_tip != WIN_DIAG_DEFAULT
        || t->tab_size > 0 || t->indent_mode >= 0 || t->vspace >= 0)
        return true;
    int idx = (int)(t - s->types);
    memmove(&s->types[idx], &s->types[idx + 1],
            (size_t)(s->type_count - idx - 1) * sizeof s->types[0]);
    s->type_count--;
    memset(&s->types[s->type_count], 0, sizeof s->types[0]);
    return true;
}

static const WinTypeSyntax *type_for_path(const WinSettings *s,
                                          const char *utf8_path,
                                          const char *syntax)
{
    char ext[WIN_PREFS_EXT_MAX];
    win_prefs_ext_for_path(utf8_path, ext);
    return win_prefs_type_for(s, ext, syntax);
}

bool win_prefs_diag_for_path_ex(const WinSettings *s, const char *utf8_path,
                                const char *syntax)
{
    if (!s) return true;
    const WinTypeSyntax *t = type_for_path(s, utf8_path, syntax);
    return !(t && t->diag == WIN_DIAG_OFF);
}

bool win_prefs_diag_tip_for_path_ex(const WinSettings *s,
                                    const char *utf8_path,
                                    const char *syntax)
{
    if (!s) return true;
    const WinTypeSyntax *t = type_for_path(s, utf8_path, syntax);
    return !(t && t->diag_tip == WIN_DIAG_OFF);
}

int win_prefs_highlight_for_path_ex(const WinSettings *s,
                                    const char *utf8_path,
                                    const char *syntax, int *out_lang)
{
    if (!s) return 2;
    {
        const WinTypeSyntax *t = type_for_path(s, utf8_path, syntax);
        if (t) {
            if (t->mode == WIN_HL_OFF) return 2;
            if (t->mode == WIN_HL_ON) {
                if (out_lang) *out_lang = (int)t->lang;
                return 1;
            }
            /* Auto entry falls through to the master switch. */
        }
    }
    return s->syntax_highlight ? 0 : 2;
}

bool win_prefs_diag_for_path(const WinSettings *s, const char *utf8_path)
{
    return win_prefs_diag_for_path_ex(s, utf8_path, "");
}

bool win_prefs_diag_tip_for_path(const WinSettings *s, const char *utf8_path)
{
    return win_prefs_diag_tip_for_path_ex(s, utf8_path, "");
}

int win_prefs_highlight_for_path(const WinSettings *s, const char *utf8_path,
                                 int *out_lang)
{
    return win_prefs_highlight_for_path_ex(s, utf8_path, "", out_lang);
}

static void indent_resolve(const WinSettings *s, const char *ext,
                           const char *syntax, BrdLang lang,
                           BrdIndentPrefs *out)
{
    *out = brd_indent_defaults(lang);
    const WinTypeSyntax *t = s ? win_prefs_type_for(s, ext, syntax) : NULL;
    if (!t) return;
    if (t->tab_size > 0) out->tab_size = t->tab_size;
    if (t->indent_mode >= 0) out->mode = (BrdIndentMode)t->indent_mode;
    if (t->vspace >= 0) out->vspace = t->vspace != 0;
}

bool win_prefs_apply_indent_choice(WinSettings *s, const char *ext,
                                   const char *syntax, int tab_size,
                                   int indent_mode, int vspace)
{
    if (!s || !ext) return false;
    BrdLang lang = syntax && syntax[0]
        ? brd_lang_from_name(syntax) : BRD_LANG_NONE;
    BrdIndentPrefs def = brd_indent_defaults(lang);
    BrdIndentPrefs cur;
    indent_resolve(s, ext, syntax, lang, &cur);

    if (tab_size > 0) {
        if (tab_size == def.tab_size)
            win_prefs_clear_indent_syntax(s, ext, syntax,
                                          WIN_INDENT_CLEAR_TAB);
        else if (tab_size != cur.tab_size)
            win_prefs_set_indent_syntax(s, ext, syntax, tab_size, -1, -1);
    }
    if (indent_mode >= 0) {
        if (indent_mode == (int)def.mode)
            win_prefs_clear_indent_syntax(s, ext, syntax,
                                          WIN_INDENT_CLEAR_MODE);
        else if (indent_mode != (int)cur.mode)
            win_prefs_set_indent_syntax(s, ext, syntax, 0, indent_mode, -1);
    }
    if (vspace >= 0) {
        if ((vspace != 0) == def.vspace)
            win_prefs_clear_indent_syntax(s, ext, syntax,
                                          WIN_INDENT_CLEAR_VSPACE);
        else if ((vspace != 0) != cur.vspace)
            win_prefs_set_indent_syntax(s, ext, syntax, 0, -1, vspace);
    }
    return true;
}

void win_prefs_indent_for_ext_ex(const WinSettings *s, const char *ext,
                                 const char *syntax, BrdIndentPrefs *out)
{
    if (!out || !ext) return;
    BrdLang lang = syntax && syntax[0]
        ? brd_lang_from_name(syntax) : BRD_LANG_NONE;
    indent_resolve(s, ext, syntax, lang, out);
}

void win_prefs_indent_for_path_ex(const WinSettings *s, const char *utf8_path,
                                  const char *syntax, BrdIndentPrefs *out)
{
    if (!out) return;
    char ext[WIN_PREFS_EXT_MAX];
    win_prefs_ext_for_path(utf8_path, ext);
    BrdLang lang;
    if (syntax && syntax[0])
        lang = brd_lang_from_name(syntax);
    else
        lang = utf8_path ? brd_lang_from_path(utf8_path) : BRD_LANG_NONE;
    indent_resolve(s, ext, syntax, lang, out);
}

static int parse_diag_value(const char *v, size_t n)
{
    if (n == 2 && memcmp(v, "on", 2) == 0) return WIN_DIAG_ON;
    if (n == 3 && memcmp(v, "off", 3) == 0) return WIN_DIAG_OFF;
    return -1;
}

static int parse_indent_mode(const char *v, size_t n)
{
    if (n == 4 && memcmp(v, "auto", 4) == 0) return BRD_INDENT_AUTO;
    if (n == 6 && memcmp(v, "spaces", 6) == 0) return BRD_INDENT_SPACES;
    if (n == 4 && memcmp(v, "tabs", 4) == 0) return BRD_INDENT_TABS;
    return -1;
}

static int parse_indent_bool(const char *v, size_t n)
{
    if (n == 2 && memcmp(v, "on", 2) == 0) return 1;
    if (n == 3 && memcmp(v, "off", 3) == 0) return 0;
    return -1;
}

static bool parse_settings(WinSettings *out, const char *text, size_t len)
{
    *out = prefs_defaults();
    if (!text || len == 0) return false;

    bool have_theme = false;
    bool have_legacy = false;
    bool legacy_dark = false;

    BrdIniReader r;
    if (!brd_ini_r_init(&r, text, len, 1)) return false;

    BrdIniLine line;
    while (brd_ini_r_next(&r, &line)) {
        if (!line.key) continue;
        if (strcmp(r.section, "highlight") == 0) {
            if (line.key_len > 5 && memcmp(line.key, "type.", 5) == 0) {
                char ext[WIN_PREFS_EXT_MAX], syntax[WIN_PREFS_EXT_MAX];
                if (type_key_parse(line.key + 5, line.key_len - 5,
                                   ext, syntax)) {
                    WinTypeSyntax t;
                    memset(&t, 0, sizeof t);
                    if (parse_type_value(line.value, line.value_len, &t))
                        win_prefs_set_type_syntax(out, ext, syntax,
                                                  t.mode, t.lang);
                }
            }
            continue;
        }
        if (strcmp(r.section, "diagnostics") == 0) {
            if (line.key_len > 5 && memcmp(line.key, "type.", 5) == 0) {
                char ext[WIN_PREFS_EXT_MAX], syntax[WIN_PREFS_EXT_MAX];
                if (type_key_parse(line.key + 5, line.key_len - 5,
                                   ext, syntax)) {
                    int v = parse_diag_value(line.value, line.value_len);
                    if (v >= 0)
                        win_prefs_set_diag_syntax(out, ext, syntax, v);
                }
            } else if (line.key_len > 8
                       && memcmp(line.key, "tooltip.", 8) == 0) {
                char ext[WIN_PREFS_EXT_MAX], syntax[WIN_PREFS_EXT_MAX];
                if (type_key_parse(line.key + 8, line.key_len - 8,
                                   ext, syntax)) {
                    int v = parse_diag_value(line.value, line.value_len);
                    if (v >= 0)
                        win_prefs_set_diag_tip_syntax(out, ext, syntax, v);
                }
            }
            continue;
        }
        if (strcmp(r.section, "indent") == 0) {
            char ext[WIN_PREFS_EXT_MAX], syntax[WIN_PREFS_EXT_MAX];
            if (line.key_len > 4 && memcmp(line.key, "tab.", 4) == 0) {
                if (type_key_parse(line.key + 4, line.key_len - 4,
                                   ext, syntax)) {
                    int32_t v;
                    if (brd_ini_parse_i32(line.value, line.value_len, &v)
                        && v >= 1 && v <= BRD_INDENT_TAB_SIZE_MAX)
                        win_prefs_set_indent_syntax(out, ext, syntax,
                                                    (int)v, -1, -1);
                }
            } else if (line.key_len > 7
                       && memcmp(line.key, "indent.", 7) == 0) {
                if (type_key_parse(line.key + 7, line.key_len - 7,
                                   ext, syntax)) {
                    int v = parse_indent_mode(line.value, line.value_len);
                    if (v >= 0)
                        win_prefs_set_indent_syntax(out, ext, syntax,
                                                    0, v, -1);
                }
            } else if (line.key_len > 7
                       && memcmp(line.key, "vspace.", 7) == 0) {
                if (type_key_parse(line.key + 7, line.key_len - 7,
                                   ext, syntax)) {
                    int v = parse_indent_bool(line.value, line.value_len);
                    if (v >= 0)
                        win_prefs_set_indent_syntax(out, ext, syntax,
                                                    0, -1, v);
                }
            }
            continue;
        }
        if (strcmp(r.section, "print") == 0) {
            if (line.key_len == 19
                && memcmp(line.key, "print_syntax_colors", 19) == 0) {
                if (line.value_len != 1) continue;
                if (line.value[0] == '0')
                    out->print_syntax_colors = false;
                else if (line.value[0] == '1')
                    out->print_syntax_colors = true;
            } else if (line.key_len == 18
                       && memcmp(line.key, "print_page_numbers", 18) == 0) {
                if (line.value_len != 1) continue;
                if (line.value[0] == '0')
                    out->print_page_numbers = false;
                else if (line.value[0] == '1')
                    out->print_page_numbers = true;
            } else if (line.key_len == 17
                       && memcmp(line.key, "print_margin_x_mm", 17) == 0) {
                int32_t mm = 0;
                if (parse_margin_mm(line.value, line.value_len, &mm))
                    out->print_margin_x_mm = mm;
            } else if (line.key_len == 17
                       && memcmp(line.key, "print_margin_y_mm", 17) == 0) {
                int32_t mm = 0;
                if (parse_margin_mm(line.value, line.value_len, &mm))
                    out->print_margin_y_mm = mm;
            }
            continue;
        }
        if (strcmp(r.section, "settings") != 0) continue;
        if (line.key_len == 18
            && memcmp(line.key, "reload_on_activate", 18) == 0) {
            if (line.value_len != 1
                || line.value[0] < '0' || line.value[0] > '2')
                continue;
            out->reload_on_activate =
                (WinReloadOnActivate)(line.value[0] - '0');
        } else if (line.key_len == 17
                   && memcmp(line.key, "show_line_numbers", 17) == 0) {
            if (line.value_len != 1) continue;
            if (line.value[0] == '0') out->show_line_numbers = false;
            else if (line.value[0] == '1') out->show_line_numbers = true;
        } else if (line.key_len == 18
                   && memcmp(line.key, "highlight_brackets", 18) == 0) {
            if (line.value_len != 1) continue;
            if (line.value[0] == '0') out->highlight_brackets = false;
            else if (line.value[0] == '1') out->highlight_brackets = true;
        } else if (line.key_len == 16
                   && memcmp(line.key, "syntax_highlight", 16) == 0) {
            if (line.value_len != 1) continue;
            if (line.value[0] == '0') out->syntax_highlight = false;
            else if (line.value[0] == '1') out->syntax_highlight = true;
        } else if (line.key_len == 5
                   && memcmp(line.key, "theme", 5) == 0) {
            theme_from_value(line.value, line.value_len, &out->theme,
                             &have_theme);
        } else if (line.key_len == 8
                   && memcmp(line.key, "renderer", 8) == 0) {
            (void)renderer_from_value(line.value, line.value_len,
                                      &out->renderer);
        } else if (line.key_len == 10
                   && memcmp(line.key, "dark_theme", 10) == 0) {
            if (line.value_len != 1) continue;
            if (line.value[0] == '0') { legacy_dark = false; have_legacy = true; }
            else if (line.value[0] == '1') { legacy_dark = true; have_legacy = true; }
        } else if (line.key_len == 7
                   && memcmp(line.key, "font_pt", 7) == 0) {
            int32_t v;
            if (!brd_ini_parse_i32(line.value, line.value_len, &v)) continue;
            if (win_font_pt_or_default((int)v) != (int)v) continue;
            out->font_pt = (int)v;
        } else if (line.key_len == 14
                   && memcmp(line.key, "split_permille", 14) == 0) {
            int32_t v;
            if (!brd_ini_parse_i32(line.value, line.value_len, &v)) continue;
            if (win_split_permille_or_default((int)v) != (int)v) continue;
            out->split_permille = (int)v;
        } else if (line.key_len == 20
                   && memcmp(line.key, "find_avoid_occlusion", 20) == 0) {
            if (line.value_len != 1) continue;
            if (line.value[0] == '0') out->find_avoid_occlusion = false;
            else if (line.value[0] == '1') out->find_avoid_occlusion = true;
        } else if (line.key_len == 19
                   && memcmp(line.key, "system_file_dialogs", 19) == 0) {
            if (line.value_len != 1) continue;
            if (line.value[0] == '0') out->system_file_dialogs = false;
            else if (line.value[0] == '1') out->system_file_dialogs = true;
        }
    }

    /* The new key wins regardless of key order in the file; the legacy
     * bool migrates to an explicit Light/Dark, never to Auto. */
    if (!have_theme && have_legacy)
        out->theme = legacy_dark ? WIN_THEME_MODE_DARK
                                 : WIN_THEME_MODE_LIGHT;
    return true;
}

static char *serialize_settings(const WinSettings *s, size_t *out_len)
{
    BrdIniWriter w;
    brd_ini_w_init(&w);
    brd_ini_w_header(&w, 1);
    brd_ini_w_section(&w, "settings");
    brd_ini_w_key_i32(&w, "reload_on_activate",
                      (int)s->reload_on_activate);
    brd_ini_w_key_i32(&w, "show_line_numbers",
                      s->show_line_numbers ? 1 : 0);
    brd_ini_w_key_i32(&w, "highlight_brackets",
                      s->highlight_brackets ? 1 : 0);
    brd_ini_w_key_i32(&w, "syntax_highlight", s->syntax_highlight ? 1 : 0);
    {
        const char *theme = theme_name((WinThemeMode)s->theme);
        brd_ini_w_key_escaped(&w, "theme", (const uint8_t *)theme,
                              strlen(theme));
    }
    {
        const char *renderer = renderer_name((WinRenderBackend)s->renderer);
        brd_ini_w_key_escaped(&w, "renderer", (const uint8_t *)renderer,
                              strlen(renderer));
    }
    brd_ini_w_key_i32(&w, "font_pt", s->font_pt);
    brd_ini_w_key_i32(&w, "split_permille", s->split_permille);
    brd_ini_w_key_i32(&w, "find_avoid_occlusion",
                      s->find_avoid_occlusion ? 1 : 0);
    brd_ini_w_key_i32(&w, "system_file_dialogs",
                      s->system_file_dialogs ? 1 : 0);
    brd_ini_w_section(&w, "print");
    brd_ini_w_key_i32(&w, "print_syntax_colors",
                      s->print_syntax_colors ? 1 : 0);
    brd_ini_w_key_i32(&w, "print_page_numbers",
                      s->print_page_numbers ? 1 : 0);
    brd_ini_w_key_i32(&w, "print_margin_x_mm", s->print_margin_x_mm);
    brd_ini_w_key_i32(&w, "print_margin_y_mm", s->print_margin_y_mm);
    if (s->type_count) {
        brd_ini_w_section(&w, "highlight");
        for (uint8_t i = 0; i < s->type_count; i++) {
            const WinTypeSyntax *t = &s->types[i];
            char key[WIN_PREFS_KEY_MAX];
            char val[WIN_PREFS_KEY_MAX];
            type_key_format(key, sizeof key, "type.", t);
            if (t->mode == WIN_HL_AUTO)
                snprintf(val, sizeof val, "auto");
            else if (t->mode == WIN_HL_OFF)
                snprintf(val, sizeof val, "off");
            else
                snprintf(val, sizeof val, "on:%s",
                         brd_lang_name((BrdLang)t->lang));
            brd_ini_w_key_escaped(&w, key, (const uint8_t *)val,
                                  strlen(val));
        }
    }
    bool have_diag = false;
    for (uint8_t i = 0; i < s->type_count; i++) {
        if (s->types[i].diag != WIN_DIAG_DEFAULT
            || s->types[i].diag_tip != WIN_DIAG_DEFAULT) {
            have_diag = true;
            break;
        }
    }
    if (have_diag) {
        brd_ini_w_section(&w, "diagnostics");
        for (uint8_t i = 0; i < s->type_count; i++) {
            const WinTypeSyntax *t = &s->types[i];
            char key[WIN_PREFS_KEY_MAX];
            if (t->diag != WIN_DIAG_DEFAULT) {
                const char *v = t->diag == WIN_DIAG_OFF ? "off" : "on";
                type_key_format(key, sizeof key, "type.", t);
                brd_ini_w_key_escaped(&w, key, (const uint8_t *)v,
                                      strlen(v));
            }
            if (t->diag_tip != WIN_DIAG_DEFAULT) {
                const char *v = t->diag_tip == WIN_DIAG_OFF ? "off" : "on";
                type_key_format(key, sizeof key, "tooltip.", t);
                brd_ini_w_key_escaped(&w, key, (const uint8_t *)v,
                                      strlen(v));
            }
        }
    }
    bool have_indent = false;
    for (uint8_t i = 0; i < s->type_count; i++) {
        const WinTypeSyntax *t = &s->types[i];
        if (t->tab_size > 0 || t->indent_mode >= 0 || t->vspace >= 0) {
            have_indent = true;
            break;
        }
    }
    if (have_indent) {
        brd_ini_w_section(&w, "indent");
        for (uint8_t i = 0; i < s->type_count; i++) {
            const WinTypeSyntax *t = &s->types[i];
            char key[WIN_PREFS_KEY_MAX];
            char val[WIN_PREFS_KEY_MAX];
            if (t->tab_size > 0) {
                type_key_format(key, sizeof key, "tab.", t);
                snprintf(val, sizeof val, "%d", (int)t->tab_size);
                brd_ini_w_key_escaped(&w, key, (const uint8_t *)val,
                                      strlen(val));
            }
            if (t->indent_mode >= 0) {
                const char *v = t->indent_mode == BRD_INDENT_SPACES ? "spaces"
                              : t->indent_mode == BRD_INDENT_TABS ? "tabs"
                              : "auto";
                type_key_format(key, sizeof key, "indent.", t);
                brd_ini_w_key_escaped(&w, key, (const uint8_t *)v,
                                      strlen(v));
            }
            if (t->vspace >= 0) {
                const char *v = t->vspace ? "on" : "off";
                type_key_format(key, sizeof key, "vspace.", t);
                brd_ini_w_key_escaped(&w, key, (const uint8_t *)v,
                                      strlen(v));
            }
        }
    }
    return brd_ini_w_finish(&w, out_len);
}

bool win_prefs_load(void)
{
    g_loaded = true;
    g_current = prefs_defaults();
    g_loaded_values = g_current;

    WCHAR file[MAX_PATH], tmp[MAX_PATH];
    if (!win_state_paths(&g_state, file, tmp)) return false;
    win_state_cleanup_tmp(&g_state, &g_cleanup_done);

    char *text = NULL;
    size_t len = 0;
    if (!win_state_read(file, &text, &len)) return false;

    WinSettings parsed;
    bool ok = parse_settings(&parsed, text, len);
    free(text);
    if (!ok) {
        win_log(WIN_LOG_WARN, "prefs: settings file rejected");
        return false;
    }
    g_current = parsed;
    g_loaded_values = parsed;
    return true;
}

const WinSettings *win_prefs_get(void)
{
    if (!g_loaded) win_prefs_load();
    return &g_current;
}

static bool highlight_equal(const WinSettings *a, const WinSettings *b)
{
    if (a->syntax_highlight != b->syntax_highlight) return false;
    if (a->type_count != b->type_count) return false;
    for (uint8_t i = 0; i < a->type_count; i++) {
        const WinTypeSyntax *x = &a->types[i];
        const WinTypeSyntax *y = &b->types[i];
        if (x->mode != y->mode || x->lang != y->lang
            || x->diag != y->diag || x->diag_tip != y->diag_tip
            || x->tab_size != y->tab_size
            || x->indent_mode != y->indent_mode
            || x->vspace != y->vspace
            || strcmp(x->ext, y->ext) != 0
            || strcmp(x->syntax, y->syntax) != 0)
            return false;
    }
    return true;
}

bool win_prefs_equal(const WinSettings *a, const WinSettings *b)
{
    if (!a || !b) return false;
    return a->reload_on_activate == b->reload_on_activate
        && a->show_line_numbers == b->show_line_numbers
        && a->highlight_brackets == b->highlight_brackets
        && a->split_permille == b->split_permille
        && a->find_avoid_occlusion == b->find_avoid_occlusion
        && a->theme == b->theme
        && a->renderer == b->renderer
        && a->system_file_dialogs == b->system_file_dialogs
        && a->font_pt == b->font_pt
        && a->print_syntax_colors == b->print_syntax_colors
        && a->print_page_numbers == b->print_page_numbers
        && a->print_margin_x_mm == b->print_margin_x_mm
        && a->print_margin_y_mm == b->print_margin_y_mm
        && highlight_equal(a, b);
}

static bool type_effective_equal(const WinTypeSyntax *x,
                                 const WinTypeSyntax *y)
{
    uint8_t xm = x ? x->mode : WIN_HL_AUTO;
    uint8_t ym = y ? y->mode : WIN_HL_AUTO;
    if (xm != ym) return false;
    if (xm == WIN_HL_ON) {
        int32_t xl = x ? x->lang : -1;
        int32_t yl = y ? y->lang : -1;
        if (xl != yl) return false;
    }
    /* Diagnostics distinguish only "disabled"; ON and DEFAULT both enable. */
    uint8_t xd = x ? x->diag : WIN_DIAG_DEFAULT;
    uint8_t yd = y ? y->diag : WIN_DIAG_DEFAULT;
    if ((xd == WIN_DIAG_OFF) != (yd == WIN_DIAG_OFF)) return false;
    uint8_t xt = x ? x->diag_tip : WIN_DIAG_DEFAULT;
    uint8_t yt = y ? y->diag_tip : WIN_DIAG_DEFAULT;
    if ((xt == WIN_DIAG_OFF) != (yt == WIN_DIAG_OFF)) return false;
    int16_t xts = x ? x->tab_size : 0;
    int16_t yts = y ? y->tab_size : 0;
    if (xts != yts) return false;
    int8_t xis = x ? x->indent_mode : -1;
    int8_t yis = y ? y->indent_mode : -1;
    if (xis != yis) return false;
    int8_t xvs = x ? x->vspace : -1;
    int8_t yvs = y ? y->vspace : -1;
    return xvs == yvs;
}

bool win_prefs_effective_equal(const WinSettings *a, const WinSettings *b)
{
    if (!a || !b) return false;
    if (a->reload_on_activate != b->reload_on_activate
        || a->show_line_numbers != b->show_line_numbers
        || a->highlight_brackets != b->highlight_brackets
        || a->syntax_highlight != b->syntax_highlight
        || a->theme != b->theme
        || a->renderer != b->renderer
        || a->system_file_dialogs != b->system_file_dialogs
        || a->font_pt != b->font_pt
        || a->split_permille != b->split_permille
        || a->find_avoid_occlusion != b->find_avoid_occlusion
        || a->print_syntax_colors != b->print_syntax_colors
        || a->print_page_numbers != b->print_page_numbers
        || a->print_margin_x_mm != b->print_margin_x_mm
        || a->print_margin_y_mm != b->print_margin_y_mm)
        return false;
    for (uint8_t i = 0; i < a->type_count; i++) {
        const WinTypeSyntax *x = &a->types[i];
        const WinTypeSyntax *y = win_prefs_type_for(b, x->ext, x->syntax);
        if (!type_effective_equal(x, y)) return false;
    }
    for (uint8_t i = 0; i < b->type_count; i++) {
        const WinTypeSyntax *y = &b->types[i];
        const WinTypeSyntax *x = win_prefs_type_for(a, y->ext, y->syntax);
        if (!type_effective_equal(x, y)) return false;
    }
    return true;
}

static bool save_mask(uint32_t mask)
{
    WCHAR file[MAX_PATH], tmp[MAX_PATH];
    if (!win_state_paths(&g_state, file, tmp)) return false;

    bool held = false;
    if (!win_state_lock(&g_state, &held)) {
        win_log(WIN_LOG_WARN, "prefs: lock not acquired, save skipped");
        return false;
    }

    WinSettings disk = prefs_defaults();
    char *text = NULL;
    size_t len = 0;
    WinStateReadStatus rs = win_state_read_ex(file, &text, &len);
    if (rs == WIN_STATE_READ_OK) {
        WinSettings parsed;
        if (parse_settings(&parsed, text, len)) {
            disk = parsed;
        } else {
            /* keep the rejected file for the user and start from defaults */
            WCHAR bad[MAX_PATH];
            if (win_state_quarantine(file, bad))
                win_log(WIN_LOG_WARN, "prefs: rejected file kept as %ls", bad);
        }
        free(text);
    } else if (rs == WIN_STATE_READ_OVERSIZE) {
        /* the file is beyond the cap: its content cannot be parsed, keep it
         * aside for the user and write from defaults plus the changed keys */
        WCHAR bad[MAX_PATH];
        if (win_state_quarantine(file, bad))
            win_log(WIN_LOG_WARN, "prefs: oversized file kept as %ls", bad);
    } else if (rs == WIN_STATE_READ_UNREADABLE) {
        /* a read failure is not an empty file: writing defaults would reset
         * every preference that is not in this mask */
        win_log(WIN_LOG_WARN, "prefs: settings unreadable, save skipped");
        win_state_unlock(&g_state, held);
        return false;
    }
    if (mask & PREF_RELOAD)
        disk.reload_on_activate = g_current.reload_on_activate;
    if (mask & PREF_LINES)
        disk.show_line_numbers = g_current.show_line_numbers;
    if (mask & PREF_BRACKETS)
        disk.highlight_brackets = g_current.highlight_brackets;
    if (mask & PREF_SPLIT)
        disk.split_permille = g_current.split_permille;
    if (mask & PREF_FIND_AVOID)
        disk.find_avoid_occlusion = g_current.find_avoid_occlusion;
    if (mask & PREF_HIGHLIGHT) {
        disk.syntax_highlight = g_current.syntax_highlight;
        WinTypeSyntax theirs[WIN_PREFS_TYPE_MAX];
        const uint8_t theirs_count = disk.type_count;
        memcpy(theirs, disk.types, (size_t)theirs_count * sizeof theirs[0]);
        uint8_t dropped = 0;
        disk.type_count = win_prefs_type_merge(&g_loaded_values, &g_current,
                                               theirs, theirs_count,
                                               disk.types, &dropped);
        if (dropped)
            win_log(WIN_LOG_WARN,
                    "prefs: %u per-type entries dropped (cap %u)",
                    (unsigned)dropped, (unsigned)WIN_PREFS_TYPE_MAX);
    }
    if (mask & PREF_THEME)
        disk.theme = g_current.theme;
    if (mask & PREF_RENDERER)
        disk.renderer = g_current.renderer;
    if (mask & PREF_FILE_DIALOGS)
        disk.system_file_dialogs = g_current.system_file_dialogs;
    if (mask & PREF_FONT)
        disk.font_pt = win_font_pt_or_default(g_current.font_pt);
    if (mask & PREF_PRINT) {
        disk.print_syntax_colors = g_current.print_syntax_colors;
        disk.print_page_numbers = g_current.print_page_numbers;
    }
    if (mask & PREF_PRINT_MARGIN) {
        disk.print_margin_x_mm = g_current.print_margin_x_mm;
        disk.print_margin_y_mm = g_current.print_margin_y_mm;
    }

    size_t out_len = 0;
    char *out = serialize_settings(&disk, &out_len);
    bool ok = out && win_state_commit(&g_state, tmp, file, out, out_len);
    free(out);
    if (ok) {
        g_current = disk;
        g_loaded_values = disk;
    }
    win_state_unlock(&g_state, held);
    return ok;
}

bool win_prefs_set(const WinSettings *values)
{
    if (!values) return false;
    if (!g_loaded) win_prefs_load();

    WinSettings v = *values;
    v.split_permille = win_split_permille_or_default(v.split_permille);
    v.font_pt = win_font_pt_or_default(v.font_pt);
    v.print_margin_x_mm = margin_mm_or_default(v.print_margin_x_mm,
                                               WIN_PRINT_MARGIN_X_DEFAULT);
    v.print_margin_y_mm = margin_mm_or_default(v.print_margin_y_mm,
                                               WIN_PRINT_MARGIN_Y_DEFAULT);

    uint32_t mask = 0;
    if (v.reload_on_activate != g_loaded_values.reload_on_activate)
        mask |= PREF_RELOAD;
    if (v.show_line_numbers != g_loaded_values.show_line_numbers)
        mask |= PREF_LINES;
    if (v.highlight_brackets != g_loaded_values.highlight_brackets)
        mask |= PREF_BRACKETS;
    if (v.split_permille != g_loaded_values.split_permille)
        mask |= PREF_SPLIT;
    if (v.find_avoid_occlusion != g_loaded_values.find_avoid_occlusion)
        mask |= PREF_FIND_AVOID;
    if (!highlight_equal(&v, &g_loaded_values))
        mask |= PREF_HIGHLIGHT;
    if (v.theme != g_loaded_values.theme)
        mask |= PREF_THEME;
    if (v.renderer != g_loaded_values.renderer)
        mask |= PREF_RENDERER;
    if (v.system_file_dialogs != g_loaded_values.system_file_dialogs)
        mask |= PREF_FILE_DIALOGS;
    if (v.font_pt != g_loaded_values.font_pt)
        mask |= PREF_FONT;
    if (v.print_syntax_colors != g_loaded_values.print_syntax_colors
        || v.print_page_numbers != g_loaded_values.print_page_numbers)
        mask |= PREF_PRINT;
    if (v.print_margin_x_mm != g_loaded_values.print_margin_x_mm
        || v.print_margin_y_mm != g_loaded_values.print_margin_y_mm)
        mask |= PREF_PRINT_MARGIN;

    g_current = v;
    if (!mask) return true;
    return save_mask(mask);
}

void win_prefs_restore(const WinSettings *values)
{
    if (!values) return;
    g_current = *values;
}

bool win_prefs_flush(void)
{
    if (!g_loaded) return true;
    uint32_t mask = 0;
    if (g_current.reload_on_activate != g_loaded_values.reload_on_activate)
        mask |= PREF_RELOAD;
    if (g_current.show_line_numbers != g_loaded_values.show_line_numbers)
        mask |= PREF_LINES;
    if (g_current.highlight_brackets != g_loaded_values.highlight_brackets)
        mask |= PREF_BRACKETS;
    if (g_current.split_permille != g_loaded_values.split_permille)
        mask |= PREF_SPLIT;
    if (g_current.find_avoid_occlusion
        != g_loaded_values.find_avoid_occlusion)
        mask |= PREF_FIND_AVOID;
    if (!highlight_equal(&g_current, &g_loaded_values))
        mask |= PREF_HIGHLIGHT;
    if (g_current.theme != g_loaded_values.theme)
        mask |= PREF_THEME;
    if (g_current.renderer != g_loaded_values.renderer)
        mask |= PREF_RENDERER;
    if (g_current.system_file_dialogs
        != g_loaded_values.system_file_dialogs)
        mask |= PREF_FILE_DIALOGS;
    if (g_current.font_pt != g_loaded_values.font_pt)
        mask |= PREF_FONT;
    if (g_current.print_syntax_colors != g_loaded_values.print_syntax_colors
        || g_current.print_page_numbers != g_loaded_values.print_page_numbers)
        mask |= PREF_PRINT;
    if (g_current.print_margin_x_mm != g_loaded_values.print_margin_x_mm
        || g_current.print_margin_y_mm != g_loaded_values.print_margin_y_mm)
        mask |= PREF_PRINT_MARGIN;
    return mask ? save_mask(mask) : true;
}
