#include "win_prefs.h"
#include "win_state_file.h"
#include "win_log.h"
#include "win_split.h"
#include "core/brd_ini.h"
#include <stdlib.h>
#include <string.h>

#define PREF_RELOAD  0x1u
#define PREF_LINES   0x2u
#define PREF_SPLIT   0x4u
#define PREF_FIND_AVOID 0x8u
#define PREF_BRACKETS   0x10u

static WinState g_state = { L"settings.ini", L"Local\\Bred4Prefs", NULL };
static bool g_cleanup_done;
static bool g_loaded;
static WinSettings g_current;
static WinSettings g_loaded_values;

static WinSettings prefs_defaults(void)
{
    WinSettings s = {
        .reload_on_activate = WIN_RELOAD_AUTO,
        .show_line_numbers = true,
        .highlight_brackets = true,
        .split_permille = WIN_SPLIT_PERMILLE_DEFAULT,
        .find_avoid_occlusion = false,
    };
    return s;
}

static bool parse_settings(WinSettings *out, const char *text, size_t len)
{
    *out = prefs_defaults();
    if (!text || len == 0) return false;

    BrdIniReader r;
    if (!brd_ini_r_init(&r, text, len, 1)) return false;

    BrdIniLine line;
    while (brd_ini_r_next(&r, &line)) {
        if (!line.key || strcmp(r.section, "settings") != 0) continue;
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
    brd_ini_w_key_i32(&w, "split_permille", s->split_permille);
    brd_ini_w_key_i32(&w, "find_avoid_occlusion",
                      s->find_avoid_occlusion ? 1 : 0);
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
    return mask ? save_mask(mask) : true;
}
