#include "win_prefs.h"
#include "win_state_file.h"
#include "win_log.h"
#include "core/brd_ini.h"
#include <stdlib.h>
#include <string.h>

#define PREF_RELOAD  0x1u
#define PREF_LINES   0x2u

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

    uint32_t mask = 0;
    if (values->reload_on_activate != g_loaded_values.reload_on_activate)
        mask |= PREF_RELOAD;
    if (values->show_line_numbers != g_loaded_values.show_line_numbers)
        mask |= PREF_LINES;

    g_current = *values;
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
    return mask ? save_mask(mask) : true;
}
