#include "win_prefs.h"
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

static WinSettings prefs_defaults(void)
{
    WinSettings s = {
        .reload_on_activate = WIN_RELOAD_AUTO,
        .show_line_numbers = true,
        .highlight_brackets = true,
        .syntax_highlight = true,
        .dark_theme = false,
        .font_pt = WIN_FONT_PT_DEFAULT,
        .split_permille = WIN_SPLIT_PERMILLE_DEFAULT,
        .find_avoid_occlusion = false,
    };
    return s;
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

static WinTypeSyntax *type_find_mut(WinSettings *s, const char *ext)
{
    char norm[WIN_PREFS_EXT_MAX];
    if (!ext_normalize(ext, strlen(ext), norm)) return NULL;
    for (uint8_t i = 0; i < s->type_count; i++)
        if (strcmp(s->types[i].ext, norm) == 0) return &s->types[i];
    return NULL;
}

const WinTypeSyntax *win_prefs_type(const WinSettings *s, const char *ext)
{
    if (!s || !ext) return NULL;
    char norm[WIN_PREFS_EXT_MAX];
    if (!ext_normalize(ext, strlen(ext), norm)) return NULL;
    for (uint8_t i = 0; i < s->type_count; i++)
        if (strcmp(s->types[i].ext, norm) == 0) return &s->types[i];
    return NULL;
}

static WinTypeSyntax *type_ensure_mut(WinSettings *s, const char *ext)
{
    WinTypeSyntax *t = type_find_mut(s, ext);
    if (t) return t;
    char norm[WIN_PREFS_EXT_MAX];
    if (!ext_normalize(ext, strlen(ext), norm)) return NULL;
    if (s->type_count >= WIN_PREFS_TYPE_MAX) return NULL;
    t = &s->types[s->type_count++];
    memset(t, 0, sizeof *t);
    memcpy(t->ext, norm, strlen(norm) + 1);
    t->lang = -1;
    return t;
}

bool win_prefs_set_type(WinSettings *s, const char *ext, int mode, int lang)
{
    if (!s || !ext || mode < WIN_HL_AUTO || mode > WIN_HL_OFF) return false;
    if (mode == WIN_HL_ON
        && (lang <= BRD_LANG_NONE || lang >= BRD_LANG_COUNT))
        return false;

    WinTypeSyntax *t = type_ensure_mut(s, ext);
    if (!t) return false;
    t->mode = (uint8_t)mode;
    t->lang = mode == WIN_HL_ON ? lang : -1;
    return true;
}

static bool diag_mode_ok(int mode)
{
    return mode >= WIN_DIAG_DEFAULT && mode <= WIN_DIAG_OFF;
}

bool win_prefs_set_diag(WinSettings *s, const char *ext, int diag)
{
    if (!s || !ext || !diag_mode_ok(diag)) return false;
    WinTypeSyntax *t = type_ensure_mut(s, ext);
    if (!t) return false;
    t->diag = (uint8_t)diag;
    return true;
}

bool win_prefs_set_diag_tip(WinSettings *s, const char *ext, int diag_tip)
{
    if (!s || !ext || !diag_mode_ok(diag_tip)) return false;
    WinTypeSyntax *t = type_ensure_mut(s, ext);
    if (!t) return false;
    t->diag_tip = (uint8_t)diag_tip;
    return true;
}

static const WinTypeSyntax *type_for_path(const WinSettings *s,
                                          const char *utf8_path)
{
    char ext[WIN_PREFS_EXT_MAX];
    if (!ext_from_path(utf8_path, ext)) {
        /* Extensionless files use the ".txt" type the settings page shows. */
        memcpy(ext, "txt", 4);
    }
    return win_prefs_type(s, ext);
}

bool win_prefs_diag_for_path(const WinSettings *s, const char *utf8_path)
{
    if (!s) return true;
    const WinTypeSyntax *t = type_for_path(s, utf8_path);
    return !(t && t->diag == WIN_DIAG_OFF);
}

bool win_prefs_diag_tip_for_path(const WinSettings *s, const char *utf8_path)
{
    if (!s) return true;
    const WinTypeSyntax *t = type_for_path(s, utf8_path);
    return !(t && t->diag_tip == WIN_DIAG_OFF);
}

int win_prefs_highlight_for_path(const WinSettings *s, const char *utf8_path,
                                 int *out_lang)
{
    if (!s) return 2;
    {
        const WinTypeSyntax *t = type_for_path(s, utf8_path);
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

static int parse_diag_value(const char *v, size_t n)
{
    if (n == 2 && memcmp(v, "on", 2) == 0) return WIN_DIAG_ON;
    if (n == 3 && memcmp(v, "off", 3) == 0) return WIN_DIAG_OFF;
    return -1;
}

static bool parse_settings(WinSettings *out, const char *text, size_t len)
{
    *out = prefs_defaults();
    if (!text || len == 0) return false;

    BrdIniReader r;
    if (!brd_ini_r_init(&r, text, len, 1)) return false;

    BrdIniLine line;
    while (brd_ini_r_next(&r, &line)) {
        if (!line.key) continue;
        if (strcmp(r.section, "highlight") == 0) {
            if (line.key_len > 5 && memcmp(line.key, "type.", 5) == 0) {
                char ext[WIN_PREFS_EXT_MAX];
                if (ext_normalize(line.key + 5, line.key_len - 5, ext)) {
                    WinTypeSyntax t;
                    memset(&t, 0, sizeof t);
                    if (parse_type_value(line.value, line.value_len, &t))
                        win_prefs_set_type(out, ext, t.mode, t.lang);
                }
            }
            continue;
        }
        if (strcmp(r.section, "diagnostics") == 0) {
            if (line.key_len > 5 && memcmp(line.key, "type.", 5) == 0) {
                char ext[WIN_PREFS_EXT_MAX];
                if (ext_normalize(line.key + 5, line.key_len - 5, ext)) {
                    int v = parse_diag_value(line.value, line.value_len);
                    if (v >= 0) win_prefs_set_diag(out, ext, v);
                }
            } else if (line.key_len > 8
                       && memcmp(line.key, "tooltip.", 8) == 0) {
                char ext[WIN_PREFS_EXT_MAX];
                if (ext_normalize(line.key + 8, line.key_len - 8, ext)) {
                    int v = parse_diag_value(line.value, line.value_len);
                    if (v >= 0) win_prefs_set_diag_tip(out, ext, v);
                }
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
        } else if (line.key_len == 10
                   && memcmp(line.key, "dark_theme", 10) == 0) {
            if (line.value_len != 1) continue;
            if (line.value[0] == '0') out->dark_theme = false;
            else if (line.value[0] == '1') out->dark_theme = true;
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
        }
    }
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
    brd_ini_w_key_i32(&w, "dark_theme", s->dark_theme ? 1 : 0);
    brd_ini_w_key_i32(&w, "font_pt", s->font_pt);
    brd_ini_w_key_i32(&w, "split_permille", s->split_permille);
    brd_ini_w_key_i32(&w, "find_avoid_occlusion",
                      s->find_avoid_occlusion ? 1 : 0);
    if (s->type_count) {
        brd_ini_w_section(&w, "highlight");
        for (uint8_t i = 0; i < s->type_count; i++) {
            const WinTypeSyntax *t = &s->types[i];
            char key[WIN_PREFS_EXT_MAX + 8];
            char val[WIN_PREFS_EXT_MAX + 8];
            snprintf(key, sizeof key, "type.%s", t->ext);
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
            char key[WIN_PREFS_EXT_MAX + 10];
            if (t->diag != WIN_DIAG_DEFAULT) {
                const char *v = t->diag == WIN_DIAG_OFF ? "off" : "on";
                snprintf(key, sizeof key, "type.%s", t->ext);
                brd_ini_w_key_escaped(&w, key, (const uint8_t *)v,
                                      strlen(v));
            }
            if (t->diag_tip != WIN_DIAG_DEFAULT) {
                const char *v = t->diag_tip == WIN_DIAG_OFF ? "off" : "on";
                snprintf(key, sizeof key, "tooltip.%s", t->ext);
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
            || strcmp(x->ext, y->ext) != 0)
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
        && a->dark_theme == b->dark_theme
        && a->font_pt == b->font_pt
        && highlight_equal(a, b);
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
    if (win_state_read(file, &text, &len)) {
        WinSettings parsed;
        if (parse_settings(&parsed, text, len)) disk = parsed;
        free(text);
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
        disk.type_count = g_current.type_count;
        memcpy(disk.types, g_current.types,
               (size_t)g_current.type_count * sizeof g_current.types[0]);
    }
    if (mask & PREF_THEME)
        disk.dark_theme = g_current.dark_theme;
    if (mask & PREF_FONT)
        disk.font_pt = win_font_pt_or_default(g_current.font_pt);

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
    if (v.dark_theme != g_loaded_values.dark_theme)
        mask |= PREF_THEME;
    if (v.font_pt != g_loaded_values.font_pt)
        mask |= PREF_FONT;

    g_current = v;
    if (!mask) return true;
    return save_mask(mask);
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
    if (g_current.dark_theme != g_loaded_values.dark_theme)
        mask |= PREF_THEME;
    if (g_current.font_pt != g_loaded_values.font_pt)
        mask |= PREF_FONT;
    return mask ? save_mask(mask) : true;
}
