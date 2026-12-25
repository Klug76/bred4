#include "platform/win32/win_dlg_filters.h"
#include "platform/win32/win_dlg_goto.h"
#include "core/lex/brd_lang.h"
#include "utest.h"
#include <wchar.h>

static int spec_has(const WCHAR *spec, const char *ext)
{
    WCHAR token[64] = { L'*', L'.', 0 };
    int n = MultiByteToWideChar(CP_UTF8, 0, ext, -1, token + 2, 60);
    if (n <= 0) return 0;
    size_t len = wcslen(token);
    for (const WCHAR *p = spec; (p = wcsstr(p, token)) != NULL; p += len)
        if (p[len] == L';' || p[len] == 0) return 1;
    return 0;
}

static int spec_ok(const WCHAR *spec)
{
    size_t len = wcslen(spec);
    if (len <= 2 || spec[len - 1] == L';') return 0;
    if (wcschr(spec, L' ') || wcsstr(spec, L";;")) return 0;
    for (const WCHAR *t = spec; *t;) {
        if (t[0] != L'*' || t[1] != L'.') return 0;
        const WCHAR *end = wcschr(t, L';');
        if (end && end <= t + 2) return 0;
        if (!end) break;
        t = end + 1;
    }
    return 1;
}

UTEST(DlgFilters, CoversRegistry)
{
    size_t count = 0;
    const WinDlgFilter *filters = win_dlg_filters(&count);
    ASSERT_TRUE(filters != NULL);
    ASSERT_TRUE(count >= 3);
    ASSERT_TRUE(count <= WIN_DLG_FILTER_MAX);
    ASSERT_TRUE(wcscmp(filters[0].label, L"All supported files") == 0);
    ASSERT_TRUE(wcscmp(filters[1].label, L"Text files") == 0);
    ASSERT_TRUE(wcscmp(filters[count - 1].label, L"All files") == 0);
    ASSERT_TRUE(wcscmp(filters[count - 1].spec, L"*.*") == 0);

    const WCHAR *all = filters[0].spec;
    ASSERT_TRUE(wcsstr(all, L"*.*") == NULL);
    ASSERT_TRUE(spec_has(all, "txt"));
    ASSERT_TRUE(spec_has(all, "log"));
    ASSERT_TRUE(spec_has(all, "text"));
    for (int lang = 1; lang < BRD_LANG_COUNT; lang++) {
        const char *const *exts = brd_lang_exts((BrdLang)lang);
        if (!exts) continue;
        for (size_t i = 0; exts[i]; i++) {
            if (!spec_has(all, exts[i])) {
                UTEST_PRINTF("missing .%s\n", exts[i]);
                ASSERT_TRUE(0);
            }
        }
    }
}

UTEST(DlgFilters, DefExts)
{
    size_t count = 0;
    const WinDlgFilter *filters = win_dlg_filters(&count);
    for (size_t i = 0; i < count; i++) {
        ASSERT_TRUE(filters[i].def_ext != NULL);
        ASSERT_TRUE(wcschr(filters[i].def_ext, L'.') == NULL);
        if (i + 1 < count) ASSERT_TRUE(filters[i].def_ext[0] != 0);
    }
    ASSERT_TRUE(wcscmp(filters[0].def_ext, L"txt") == 0);
    ASSERT_TRUE(wcscmp(filters[1].def_ext, L"txt") == 0);
    ASSERT_TRUE(filters[count - 1].def_ext[0] == 0);
}

UTEST(DlgFilters, LegacySpec)
{
    size_t count = 0;
    const WinDlgFilter *filters = win_dlg_filters(&count);
    const WCHAR *p = win_dlg_filter_legacy_spec();
    for (size_t i = 0; i < count; i++) {
        ASSERT_TRUE(*p != 0);
        ASSERT_TRUE(wcscmp(p, filters[i].label) == 0);
        p += wcslen(p) + 1;
        ASSERT_TRUE(*p != 0);
        ASSERT_TRUE(wcscmp(p, filters[i].spec) == 0);
        ASSERT_TRUE(spec_ok(p));
        p += wcslen(p) + 1;
    }
    ASSERT_TRUE(p[0] == 0);
    ASSERT_TRUE(p[1] == 0);
}

static size_t spec_tokens(const WCHAR *spec)
{
    size_t n = 1;
    for (; *spec; spec++)
        if (*spec == L';') n++;
    return n;
}

UTEST(DlgFilters, NativeSpecs)
{
    size_t count = 0;
    const WinDlgFilter *f = win_dlg_filters(&count);
    for (size_t i = 0; i < count; i++) {
        ASSERT_TRUE(f[i].compact_spec != NULL);
        ASSERT_TRUE(spec_ok(f[i].compact_spec));
        ASSERT_TRUE(spec_tokens(f[i].compact_spec) <= 12);
        ASSERT_TRUE(wcslen(f[i].compact_spec) <= 120);
    }
    ASSERT_TRUE(wcslen(f[0].compact_spec) < wcslen(f[0].spec));
    ASSERT_TRUE(wcscmp(f[count - 1].compact_spec, L"*.*") == 0);
}

static int sync_ok(const WCHAR *name, const WCHAR *prev, const WCHAR *next,
                   const WCHAR *want)
{
    WCHAR out[64];
    int changed = win_dlg_filter_sync_name(name, prev, next, out,
                                           ARRAYSIZE(out));
    if (changed != (wcscmp(name, want) != 0)) return 0;
    if (changed && wcscmp(out, want) != 0) return 0;
    return 1;
}

UTEST(DlgFilters, SyncName)
{
    ASSERT_TRUE(sync_ok(L"2.json", L"json", L"html", L"2.html"));
    ASSERT_TRUE(sync_ok(L"2.html", L"json", L"html", L"2.html"));
    ASSERT_TRUE(sync_ok(L"2", L"txt", L"json", L"2.json"));
    ASSERT_TRUE(sync_ok(L"2", L"txt", L"", L"2"));
    ASSERT_TRUE(sync_ok(L"2.json", L"json", L"", L"2"));
    ASSERT_TRUE(sync_ok(L"notes.md", L"txt", L"html", L"notes.md"));
    ASSERT_TRUE(sync_ok(L"2.", L"txt", L"json", L"2.json"));
    ASSERT_TRUE(sync_ok(L"C:\\dir\\2.json", L"json", L"cmake",
                        L"C:\\dir\\2.cmake"));
    ASSERT_TRUE(sync_ok(L"C:\\dir\\2.json", L"json", L"", L"C:\\dir\\2"));
    ASSERT_TRUE(sync_ok(L"", L"json", L"html", L""));
    ASSERT_TRUE(sync_ok(L".gitignore", L"txt", L"json", L".gitignore"));
}

UTEST(DlgFilters, Defaults)
{
    size_t count = 0;
    const WinDlgFilter *filters = win_dlg_filters(&count);
    size_t open_index = win_dlg_filter_default_index(false);
    size_t save_index = win_dlg_filter_default_index(true);
    ASSERT_TRUE(open_index < count);
    ASSERT_TRUE(save_index < count);
    ASSERT_TRUE(wcscmp(filters[open_index].label, L"All supported files") == 0);
    ASSERT_TRUE(wcscmp(filters[save_index].label, L"Text files") == 0);
    ASSERT_TRUE(win_dlg_filters(NULL) == filters);
}

static bool initial_names(const WCHAR *path, const WCHAR *want_folder,
                          const WCHAR *want_name)
{
    WCHAR folder[MAX_PATH];
    WCHAR name[MAX_PATH];
    if (!win_dlg_sys_initial_names(path, folder, MAX_PATH, name, MAX_PATH))
        return false;
    return wcscmp(folder, want_folder) == 0 && wcscmp(name, want_name) == 0;
}

UTEST(DlgFilters, SysInitialNames)
{
    ASSERT_TRUE(initial_names(L"foo.txt", L"", L"foo.txt"));
    ASSERT_TRUE(initial_names(L"sub\\foo.txt", L"sub", L"foo.txt"));
    ASSERT_TRUE(initial_names(L"C:\\", L"C:\\", L""));
    ASSERT_TRUE(initial_names(L"C:\\dir\\", L"C:\\dir", L""));
    ASSERT_TRUE(initial_names(L"C:foo.txt", L"C:", L"foo.txt"));
    ASSERT_TRUE(initial_names(L"C:\\dir\\foo.txt", L"C:\\dir", L"foo.txt"));
    ASSERT_TRUE(initial_names(L"\\\\srv\\share\\a.txt", L"\\\\srv\\share",
                              L"a.txt"));
    ASSERT_TRUE(initial_names(L"a/b/c.txt", L"a/b", L"c.txt"));
    ASSERT_TRUE(initial_names(L"\\foo.txt", L"\\", L"foo.txt"));

    WCHAR folder[4];
    WCHAR name[4];
    ASSERT_FALSE(win_dlg_sys_initial_names(L"", folder, 4, name, 4));
    ASSERT_FALSE(win_dlg_sys_initial_names(L"longname.txt", folder, 4, name,
                                           4));
}

UTEST(DlgFilters, AppendPairIsAtomic)
{
    WCHAR buf[16];
    for (int i = 0; i < 16; i++) buf[i] = L'x';
    size_t len = 0;
    ASSERT_TRUE(win_dlg_filters_append_pair_debug(buf, 10, &len,
                                                  L"A", L"*.a"));
    ASSERT_EQ(6u, len);
    ASSERT_EQ(0, wcscmp(buf, L"A"));
    ASSERT_EQ(0, wcscmp(buf + 2, L"*.a"));
    ASSERT_FALSE(win_dlg_filters_append_pair_debug(buf, 10, &len,
                                                   L"B", L"*.b"));
    ASSERT_EQ(6u, len);
    ASSERT_EQ(L'x', buf[6]);   /* nothing written past the first pair */
}

UTEST(DlgFilters, GotoResolveClamps)
{
    int line = 0;
    ASSERT_FALSE(win_dlg_goto_resolve(0, FALSE, 10, &line));
    ASSERT_FALSE(win_dlg_goto_resolve(5, TRUE, 0, &line));
    ASSERT_FALSE(win_dlg_goto_resolve(5, TRUE, -3, &line));
    ASSERT_FALSE(win_dlg_goto_resolve(5, TRUE, 10, NULL));
    ASSERT_TRUE(win_dlg_goto_resolve(0, TRUE, 10, &line));
    ASSERT_EQ(1, line);
    ASSERT_TRUE(win_dlg_goto_resolve(7, TRUE, 10, &line));
    ASSERT_EQ(7, line);
    ASSERT_TRUE(win_dlg_goto_resolve(99, TRUE, 10, &line));
    ASSERT_EQ(10, line);
}

UTEST_MAIN()
