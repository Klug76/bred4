#include "win_main_internal.h"

/* ── menus and accelerators ─────────────────────────────────────────── */

static void append_asset(const WCHAR *dir, const WIN32_FIND_DATAW *fd)
{
    WCHAR **paths = (WCHAR **)realloc(
        g_asset_paths, (size_t)(g_asset_count + 1) * sizeof(WCHAR *));
    if (!paths) return;
    g_asset_paths = paths;

    size_t n = wcslen(dir) + wcslen(fd->cFileName) + 2;
    WCHAR *full = (WCHAR *)malloc(n * sizeof(WCHAR));
    if (!full) return;
    wcscpy(full, dir);
    wcscat(full, L"\\");
    wcscat(full, fd->cFileName);
    g_asset_paths[g_asset_count++] = full;
}

void build_menus(HINSTANCE inst)
{
    HMENU bar = CreateMenu();
    if (!bar) {
        win_log(WIN_LOG_ERROR, "menu: CreateMenu failed");
        return;
    }

    /* File */
    HMENU file = CreatePopupMenu();
    if (!file) {
        win_log(WIN_LOG_ERROR, "menu: file popup failed");
        DestroyMenu(bar);
        return;
    }
    g_file_menu = file;
    AppendMenuW(file, MF_STRING, IDM_FILE_NEW, L"&New\tCtrl+N");
    AppendMenuW(file, MF_STRING, IDM_FILE_OPEN, L"&Open...\tCtrl+O");
    g_recent_menu = CreatePopupMenu();
    if (!g_recent_menu)
        win_log(WIN_LOG_ERROR, "menu: recent popup failed");
    AppendMenuW(file, MF_POPUP, (UINT_PTR)g_recent_menu, L"Open &Recent");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    HMENU sub = CreatePopupMenu();
    if (!sub)
        win_log(WIN_LOG_ERROR, "menu: reload popup failed");
    AppendMenuW(sub, MF_STRING, IDM_RELOAD_AUTO,
                L"Auto-detect");
    AppendMenuW(sub, MF_STRING, IDM_RELOAD_UTF8,
                L"UTF-8");
    AppendMenuW(sub, MF_STRING, IDM_RELOAD_UTF16_LE,
                L"UTF-16 LE");
    AppendMenuW(sub, MF_STRING, IDM_RELOAD_UTF16_BE,
                L"UTF-16 BE");
    AppendMenuW(sub, MF_STRING, IDM_RELOAD_CP1251,
                L"windows-1251");
    AppendMenuW(sub, MF_STRING, IDM_RELOAD_CP866,
                L"OEM-866");
    AppendMenuW(sub, MF_STRING, IDM_RELOAD_KOI8R,
                L"KOI8-R");
    AppendMenuW(file, MF_POPUP, (UINT_PTR)sub, L"Reload As");
    MENUITEMINFO mii;
    memset(&mii, 0, sizeof mii);
    mii.cbSize = (UINT)sizeof mii;
    mii.fMask  = MIIM_ID;
    mii.wID    = IDM_RELOAD_MENU;
    SetMenuItemInfoW(file, (UINT)GetMenuItemCount(file) - 1, TRUE, &mii);
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, IDM_FILE_SAVE, L"&Save\tCtrl+S");
    AppendMenuW(file, MF_STRING, IDM_FILE_SAVE_AS,
                L"Save &As...\tCtrl+Shift+S");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, IDM_FILE_EXIT, L"E&xit");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)(HMENU)file, L"&File");

    /* View: window-wide display options; the rest of the menu arrives
     * with M7 */
    HMENU view = CreatePopupMenu();
    if (!view)
        win_log(WIN_LOG_ERROR, "menu: view popup failed");
    g_view_menu = view;
    AppendMenuW(view, MF_STRING, IDM_VIEW_WRAP, L"&Word Wrap\tAlt+Z");
    AppendMenuW(view, MF_STRING, IDM_VIEW_INVIS,
                L"Show &Invisibles\tCtrl+8");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)view, L"&View");

    /* Search: find/replace first, the two diagnostics entries last */
    HMENU search = CreatePopupMenu();
    if (!search)
        win_log(WIN_LOG_ERROR, "menu: search popup failed");
    g_search_menu = search;
    AppendMenuW(search, MF_STRING, IDM_SEARCH_FIND, L"&Find...\tCtrl+F");
    AppendMenuW(search, MF_STRING, IDM_SEARCH_REPLACE,
                L"&Replace...\tCtrl+H");
    AppendMenuW(search, MF_STRING, IDM_SEARCH_FIND_NEXT,
                L"Find &Next\tF3");
    AppendMenuW(search, MF_STRING, IDM_SEARCH_FIND_PREV,
                L"Find &Previous\tShift+F3");
    AppendMenuW(search, MF_SEPARATOR, 0, NULL);
    AppendMenuW(search, MF_STRING, IDM_SEARCH_NEXT_UNDECODABLE,
                L"&Next Undecodable Byte");
    AppendMenuW(search, MF_STRING, IDM_SEARCH_PREV_UNDECODABLE,
                L"&Previous Undecodable Byte");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)search, L"&Search");

    /* Debug menu: every file under the assets directory, capped by the
     * command id range reserved for it */
    HMENU dbg = CreatePopupMenu();
    if (!dbg)
        win_log(WIN_LOG_ERROR, "menu: debug popup failed");
    WCHAR pattern[MAX_PATH];
    wcscpy(pattern, BRED4_ASSETS_DIR);
    wcscat(pattern, L"\\*");

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            if (g_asset_count >= IDM_FILE_FIRST - IDM_ASSET_FIRST) {
                static bool warned;
                if (!warned) {
                    warned = true;
                    win_log(WIN_LOG_ERROR,
                            "debug menu full: %ls skipped", fd.cFileName);
                }
                continue;
            }
            append_asset(BRED4_ASSETS_DIR, &fd);
            AppendMenuW(dbg, MF_STRING,
                        IDM_ASSET_FIRST + g_asset_count - 1,
                        fd.cFileName);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)(HMENU)dbg, L"&Debug");
    if (!SetMenu(g_main, bar))
        win_log(WIN_LOG_ERROR, "menu: SetMenu failed (err %lu)",
                GetLastError());

    ACCEL acc[] = {
        { FVIRTKEY | FCONTROL,          'N', IDM_FILE_NEW },
        { FVIRTKEY | FCONTROL,          'O', IDM_FILE_OPEN },
        { FVIRTKEY | FCONTROL,          'S', IDM_FILE_SAVE },
        { FVIRTKEY | FCONTROL | FSHIFT, 'S', IDM_FILE_SAVE_AS },
        { FVIRTKEY | FCONTROL,          'F', IDM_SEARCH_FIND },
        { FVIRTKEY | FCONTROL,          'H', IDM_SEARCH_REPLACE },
        { FVIRTKEY,                     VK_F3, IDM_SEARCH_FIND_NEXT },
        { FVIRTKEY | FSHIFT,            VK_F3, IDM_SEARCH_FIND_PREV },
    };
    g_accel = CreateAcceleratorTableW(acc, 8);
    if (!g_accel)
        win_log(WIN_LOG_ERROR, "menu: accelerator table failed");
    (void)inst;
}

void file_menu_update_state(void)
{
    if (!g_file_menu) return;
    EnableMenuItem(g_file_menu, IDM_FILE_SAVE, MF_BYCOMMAND
                   | (win_session_dirty(&g_session) ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(g_file_menu, IDM_RELOAD_MENU, MF_BYCOMMAND
                   | (g_session.meta.path[0] ? MF_ENABLED : MF_GRAYED));
}

/* Both display flags are window-wide: any pane reports the same state. */
void view_menu_update_state(void)
{
    if (!g_view_menu) return;
    bool wrap = g_active_pane && win_edit_get_wrap(g_active_pane);
    CheckMenuItem(g_view_menu, IDM_VIEW_WRAP,
                  MF_BYCOMMAND | (wrap ? MF_CHECKED : MF_UNCHECKED));
    bool invis = g_active_pane && win_edit_get_invisibles(g_active_pane);
    CheckMenuItem(g_view_menu, IDM_VIEW_INVIS,
                  MF_BYCOMMAND | (invis ? MF_CHECKED : MF_UNCHECKED));
}

/* document EOL line for the status bar (wide-name table: brd_eol_name
 * is a core UTF-8 helper, unusable in %ls formatting) */
static const WCHAR *w_eol_name(BrdEol e)
{
    switch (e) {
    case BRD_EOL_LF:   return L"LF";
    case BRD_EOL_CR:   return L"CR";
    case BRD_EOL_CRLF: return L"CRLF";
    default:           return L"CRLF";
    }
}

static const WCHAR *doc_eol_summary(void)
{
    if (!g_session.doc) return L"CRLF";
    return g_session.doc->is_mixed_eol ? L"Mixed"
                               : w_eol_name(g_session.doc->paste_eol);
}

void update_status_doc(void)
{
    if (!g_status) return;
    /* part 2: encoding [+BOM], part 3: EOL, part 4: load diagnostics */
    WCHAR enc[40];
    WCHAR nm[24];
    win_dlg_enc_name_w(g_session.meta.encoding, nm, ARRAYSIZE(nm));
    swprintf(enc, 40, L"%ls%ls", nm, g_session.meta.bom ? L", BOM" : L"");
    SendMessageW(g_status, SB_SETTEXTW, 2, (LPARAM)enc);
    SendMessageW(g_status, SB_SETTEXTW, 3, (LPARAM)doc_eol_summary());

    WCHAR diag[32] = L"";
    if (g_session.doc && g_session.doc->escape_count) {
        swprintf(diag, ARRAYSIZE(diag), L"\u00D7%u", g_session.doc->escape_count);
    }
    if (g_session.file && g_session.file->is_binary) {
        size_t used = wcslen(diag);
        wcsncat(diag, used ? L" bin" : L"bin",
                ARRAYSIZE(diag) - used - 1);
    }
    SendMessageW(g_status, SB_SETTEXTW, 4, (LPARAM)diag);
}

