#define _CRT_SECURE_NO_WARNINGS
#include "win_dlg_filters.h"
#include "core/lex/brd_lang.h"
#include "win_log.h"
#include <string.h>
#include <wchar.h>

#define SPEC_CAP 2048
#define LABEL_CAP 48
#define DEF_CAP 16
#define LEGACY_CAP 65536

enum { FILTER_ALL_SUPPORTED = 0, FILTER_TEXT = 1 };

static WinDlgFilter g_filters[WIN_DLG_FILTER_MAX];
static WCHAR g_labels[WIN_DLG_FILTER_MAX][LABEL_CAP];
static WCHAR g_specs[WIN_DLG_FILTER_MAX][SPEC_CAP];
static WCHAR g_defs[WIN_DLG_FILTER_MAX][DEF_CAP];
static WCHAR g_legacy[LEGACY_CAP];
static size_t g_count;
static bool g_ready;

static const WCHAR *compact_group_spec(const char *id)
{
    static const struct { const char *id; const WCHAR *spec; } table[] = {
        { "programming", L"*.c;*.h;*.cpp;*.hpp;*.cs;*.js;*.ts;*.swift" },
        { "scripting",   L"*.py;*.php;*.ps1;*.sh;*.bat;*.cmd" },
        { "web",         L"*.html;*.htm;*.xml;*.css;*.md;*.svg;*.tex" },
        { "data",        L"*.json;*.yaml;*.yml;*.ini;*.conf;*.csv;*.reg" },
        { "build",       L"*.cmake;*.mk;*.dockerfile;*.service;*.target" },
        { "shaders",     L"*.hlsl;*.hlsli;*.fx;*.shader;*.compute" },
        { "vcs",         L"*.diff;*.patch" },
    };
    for (size_t i = 0; i < ARRAYSIZE(table); i++)
        if (strcmp(table[i].id, id) == 0) return table[i].spec;
    return NULL;
}

static const WCHAR k_compact_all[] =
    L"*.txt;*.md;*.json;*.c;*.h;*.cpp;*.cs;*.js;*.ts;*.html;*.css;*.py";
static const WCHAR k_compact_text[] = L"*.txt;*.log;*.text";
static const WCHAR k_compact_files[] = L"*.*";

static bool append_w(WCHAR *buf, size_t cap, size_t *len, const WCHAR *s)
{
    size_t n = wcslen(s);
    if (*len + n + 1 > cap) return false;
    memcpy(buf + *len, s, n * sizeof(WCHAR));
    *len += n;
    buf[*len] = 0;
    return true;
}

static bool append_sz(WCHAR *buf, size_t cap, size_t *len, const WCHAR *s)
{
    if (!append_w(buf, cap, len, s)) return false;
    if (*len + 1 >= cap) return false;
    (*len)++;
    buf[*len] = 0;
    return true;
}

static bool widen(const char *src, WCHAR *dst, size_t cap)
{
    return MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, (int)cap) > 0;
}

static bool append_ext(WCHAR *buf, size_t cap, size_t *len, const char *ext,
                       bool first)
{
    WCHAR tmp[32];
    if (!widen(ext, tmp, ARRAYSIZE(tmp))) return false;
    if (!append_w(buf, cap, len, first ? L"*." : L";*.")) return false;
    return append_w(buf, cap, len, tmp);
}

static bool build_group_spec(const BrdLangGroupEntry *group, WCHAR *buf,
                             WCHAR *def_ext)
{
    size_t len = 0;
    bool first = true;
    buf[0] = 0;
    for (int i = 0; i < group->count; i++) {
        const char *const *exts = brd_lang_exts((BrdLang)group->langs[i]);
        if (!exts) continue;
        for (size_t k = 0; exts[k]; k++) {
            if (first && !widen(exts[k], def_ext, DEF_CAP)) return false;
            if (!append_ext(buf, SPEC_CAP, &len, exts[k], first)) return false;
            first = false;
        }
    }
    return !first;
}

static void build_text_spec(void)
{
    static const char *const exts[] = { "txt", "log", "text", NULL };
    size_t len = 0;
    g_specs[FILTER_TEXT][0] = 0;
    for (size_t i = 0; exts[i]; i++)
        append_ext(g_specs[FILTER_TEXT], SPEC_CAP, &len, exts[i], i == 0);
}

static void build_all_supported(void)
{
    size_t len = 0;
    WCHAR *all = g_specs[FILTER_ALL_SUPPORTED];
    all[0] = 0;
    append_w(all, SPEC_CAP, &len, g_specs[FILTER_TEXT]);
    for (size_t i = FILTER_TEXT + 1; i < g_count; i++) {
        if (!g_filters[i].spec) continue;
        append_w(all, SPEC_CAP, &len, L";");
        append_w(all, SPEC_CAP, &len, g_filters[i].spec);
    }
}

/* A legacy filter entry is a label and a pattern; a label without its
 * pattern (or a truncated pattern) is worse than a shorter list, so a pair
 * is appended only when both fit together. */
static bool append_pair(WCHAR *buf, size_t cap, size_t *len,
                        const WCHAR *label, const WCHAR *spec)
{
    WCHAR pair[LABEL_CAP + SPEC_CAP + 4];
    size_t n = 0;
    pair[0] = 0;
    if (!append_sz(pair, ARRAYSIZE(pair), &n, label)) return false;
    if (!append_sz(pair, ARRAYSIZE(pair), &n, spec)) return false;
    if (n > cap || *len > cap - n) return false;
    memcpy(buf + *len, pair, n * sizeof(WCHAR));
    *len += n;
    return true;
}

bool win_dlg_filters_append_pair_debug(WCHAR *buf, size_t cap, size_t *len,
                                       const WCHAR *label, const WCHAR *spec)
{
    if (!buf || !len || !label || !spec) return false;
    return append_pair(buf, cap, len, label, spec);
}

static void build_legacy_spec(void)
{
    size_t len = 0;
    unsigned dropped = 0;
    g_legacy[0] = 0;
    for (size_t i = 0; i < g_count; i++) {
        if (!append_pair(g_legacy, LEGACY_CAP - 1, &len,
                         g_filters[i].label, g_filters[i].spec)) {
            dropped = (unsigned)(g_count - i);
            break;
        }
    }
    g_legacy[len] = 0;
    if (dropped)
        win_log(WIN_LOG_WARN, "filters: %u legacy entries dropped", dropped);
}

static void build(void)
{
    build_text_spec();
    g_filters[FILTER_ALL_SUPPORTED].label = L"All supported files";
    g_filters[FILTER_ALL_SUPPORTED].spec = g_specs[FILTER_ALL_SUPPORTED];
    g_filters[FILTER_ALL_SUPPORTED].compact_spec = k_compact_all;
    g_filters[FILTER_ALL_SUPPORTED].def_ext = L"txt";
    g_filters[FILTER_TEXT].label = L"Text files";
    g_filters[FILTER_TEXT].spec = g_specs[FILTER_TEXT];
    g_filters[FILTER_TEXT].compact_spec = k_compact_text;
    g_filters[FILTER_TEXT].def_ext = L"txt";
    g_count = FILTER_TEXT + 1;

    for (size_t g = 0; g < brd_lang_group_count(); g++) {
        if (g_count >= WIN_DLG_FILTER_MAX - 1) break;
        const BrdLangGroupEntry *group = brd_lang_group_at(g);
        if (!group) continue;
        WCHAR *def_ext = g_defs[g_count];
        WCHAR *label = g_labels[g_count];
        if (!build_group_spec(group, g_specs[g_count], def_ext)) continue;
        if (!widen(group->display, label, LABEL_CAP)) continue;
        const WCHAR *compact = compact_group_spec(group->name);
        g_filters[g_count].label = label;
        g_filters[g_count].spec = g_specs[g_count];
        g_filters[g_count].compact_spec = compact ? compact : g_specs[g_count];
        g_filters[g_count].def_ext = def_ext;
        g_count++;
    }

    build_all_supported();

    if (g_count < WIN_DLG_FILTER_MAX) {
        g_filters[g_count].label = L"All files";
        g_filters[g_count].spec = L"*.*";
        g_filters[g_count].compact_spec = k_compact_files;
        g_filters[g_count].def_ext = L"";
        g_count++;
    }

    build_legacy_spec();
}

static void ensure_built(void)
{
    if (g_ready) return;
    build();
    g_ready = true;
}

const WinDlgFilter *win_dlg_filters(size_t *count)
{
    ensure_built();
    if (count) *count = g_count;
    return g_filters;
}

size_t win_dlg_filter_default_index(bool saving)
{
    return saving ? FILTER_TEXT : FILTER_ALL_SUPPORTED;
}

const WCHAR *win_dlg_filter_legacy_spec(void)
{
    ensure_built();
    return g_legacy;
}

static void split_ext(const WCHAR *name, size_t *base_len, const WCHAR **ext)
{
    const WCHAR *base = name;
    for (const WCHAR *p = name; *p; p++)
        if (*p == L'\\' || *p == L'/') base = p + 1;
    const WCHAR *dot = wcsrchr(base, L'.');
    if (!dot || !dot[1]) {
        *base_len = dot ? (size_t)(dot - name) : wcslen(name);
        *ext = NULL;
        return;
    }
    *base_len = (size_t)(dot - name);
    *ext = dot + 1;
}

bool win_dlg_filter_sync_name(const WCHAR *name, const WCHAR *prev_ext,
                              const WCHAR *next_ext, WCHAR *out, size_t cap)
{
    if (!name || !name[0] || !prev_ext || !next_ext || !out || cap == 0)
        return false;

    size_t base_len = 0;
    const WCHAR *ext = NULL;
    split_ext(name, &base_len, &ext);

    bool auto_ext = ext == NULL;
    if (ext && prev_ext[0] && _wcsicmp(ext, prev_ext) == 0) auto_ext = true;
    if (!auto_ext) return false;
    if (ext == NULL && !next_ext[0]) return false;

    size_t ext_len = next_ext[0] ? wcslen(next_ext) + 1 : 0;
    if (base_len + ext_len + 1 > cap) return false;
    memcpy(out, name, base_len * sizeof(WCHAR));
    size_t pos = base_len;
    if (next_ext[0]) {
        out[pos++] = L'.';
        size_t n = wcslen(next_ext);
        memcpy(out + pos, next_ext, n * sizeof(WCHAR));
        pos += n;
    }
    out[pos] = 0;
    return wcscmp(out, name) != 0;
}

bool win_dlg_sys_initial_names(const WCHAR *path, WCHAR *folder,
                               size_t folder_cap, WCHAR *name,
                               size_t name_cap)
{
    if (!path || !path[0] || !folder || !folder_cap || !name || !name_cap)
        return false;
    folder[0] = 0;
    name[0] = 0;

    const size_t len = wcslen(path);
    size_t sep = (size_t)-1;
    for (size_t i = 0; i < len; i++)
        if (path[i] == L'\\' || path[i] == L'/') sep = i;

    size_t folder_len = 0;
    const WCHAR *file = path;
    if (sep != (size_t)-1) {
        folder_len = sep + 1;
        file = path + sep + 1;
        bool drive_root = folder_len == 3 && path[0] && path[1] == L':';
        while (folder_len > 1 && !drive_root
               && (path[folder_len - 1] == L'\\'
                   || path[folder_len - 1] == L'/'))
            folder_len--;
    } else if (len >= 2 && path[1] == L':') {
        folder_len = 2;
        file = path + 2;
    }

    const size_t file_len = wcslen(file);
    if (folder_len + 1 > folder_cap || file_len + 1 > name_cap)
        return false;
    memcpy(folder, path, folder_len * sizeof(WCHAR));
    folder[folder_len] = 0;
    memcpy(name, file, file_len * sizeof(WCHAR));
    name[file_len] = 0;
    return true;
}
