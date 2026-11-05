#include "win_main_internal.h"

/* ── menus and accelerators ─────────────────────────────────────────── */

static HMENU build_edit_popup(void)
{
    HMENU m = CreatePopupMenu();
    if (!m) {
        win_log(WIN_LOG_ERROR, "menu: edit popup failed");
        return NULL;
    }
    AppendMenuW(m, MF_STRING, IDM_EDIT_UNDO, L"&Undo\tCtrl+Z");
    AppendMenuW(m, MF_STRING, IDM_EDIT_REDO, L"&Redo\tCtrl+Shift+Z");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_EDIT_CUT, L"Cu&t\tCtrl+X");
    AppendMenuW(m, MF_STRING, IDM_EDIT_COPY, L"&Copy\tCtrl+C");
    AppendMenuW(m, MF_STRING, IDM_EDIT_PASTE, L"&Paste\tCtrl+V");
    AppendMenuW(m, MF_STRING, IDM_EDIT_DELETE, L"&Delete\tDel");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_EDIT_SELECT_ALL, L"Select &All\tCtrl+A");
    return m;
}

static void edit_menu_apply_state(HMENU menu)
{
    if (!menu) return;
    bool doc   = g_session.doc != NULL;
    bool undo  = doc && brd_doc_can_undo(g_session.doc);
    bool redo  = doc && brd_doc_can_redo(g_session.doc);
    bool sel   = doc && g_active_pane && win_edit_can_copy(g_active_pane);
    bool paste = doc && win_edit_can_paste(g_active_pane);
    bool text  = win_session_has_text(&g_session);

    EnableMenuItem(menu, IDM_EDIT_UNDO, MF_BYCOMMAND
                   | (undo ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_EDIT_REDO, MF_BYCOMMAND
                   | (redo ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_EDIT_CUT, MF_BYCOMMAND
                   | (sel ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_EDIT_COPY, MF_BYCOMMAND
                   | (sel ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_EDIT_PASTE, MF_BYCOMMAND
                   | (paste ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_EDIT_DELETE, MF_BYCOMMAND
                   | (sel ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_EDIT_SELECT_ALL, MF_BYCOMMAND
                   | (text ? MF_ENABLED : MF_GRAYED));
}

void edit_menu_update_state(void)
{
    edit_menu_apply_state(g_edit_menu);
}

void search_menu_update_state(void)
{
    if (!g_search_menu) return;
    bool text = win_session_has_text(&g_session);
    UINT on = MF_BYCOMMAND | (text ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(g_search_menu, IDM_SEARCH_FIND, on);
    EnableMenuItem(g_search_menu, IDM_SEARCH_REPLACE, on);
    EnableMenuItem(g_search_menu, IDM_SEARCH_FIND_NEXT, on);
    EnableMenuItem(g_search_menu, IDM_SEARCH_FIND_PREV, on);

    bool esc = g_session.doc && g_session.doc->escape_count > 0;
    UINT esc_state = MF_BYCOMMAND | (esc ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(g_search_menu, IDM_SEARCH_NEXT_UNDECODABLE, esc_state);
    EnableMenuItem(g_search_menu, IDM_SEARCH_PREV_UNDECODABLE, esc_state);
}

/* The pane reports the right click; the frame owns the menu. Commands go
 * through the same WM_COMMAND path as the Edit menu. */
void win_edit_context_menu_show(HWND pane, POINT pt)
{
    (void)pane;
    HMENU menu = build_edit_popup();
    if (!menu) return;
    edit_menu_apply_state(menu);
    UINT cmd = (UINT)TrackPopupMenuEx(menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
        pt.x, pt.y, g_main, NULL);
    DestroyMenu(menu);
    if (cmd) SendMessageW(g_main, WM_COMMAND, cmd, 0);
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

    /* Edit: the same popup builder serves the pane context menu */
    g_edit_menu = build_edit_popup();
    if (g_edit_menu)
        AppendMenuW(bar, MF_POPUP, (UINT_PTR)g_edit_menu, L"&Edit");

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

    /* View: window-wide display options */
    HMENU view = CreatePopupMenu();
    if (!view)
        win_log(WIN_LOG_ERROR, "menu: view popup failed");
    g_view_menu = view;
    AppendMenuW(view, MF_STRING, IDM_VIEW_WRAP, L"&Word Wrap\tAlt+Z");
    AppendMenuW(view, MF_STRING, IDM_VIEW_INVIS,
                L"Show &Invisibles\tCtrl+8");
    AppendMenuW(view, MF_STRING, IDM_VIEW_LINE_NUMBERS,
                L"Show &Line Numbers");
    AppendMenuW(view, MF_SEPARATOR, 0, NULL);
    AppendMenuW(view, MF_STRING, IDM_VIEW_SPLIT,
                L"&Split View\tCtrl+/");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)view, L"&View");

    /* Tools: the settings UI is a stub for now */
    HMENU tools = CreatePopupMenu();
    if (!tools)
        win_log(WIN_LOG_ERROR, "menu: tools popup failed");
    AppendMenuW(tools, MF_STRING, IDM_TOOLS_SETTINGS, L"&Settings...");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)tools, L"&Tools");

    HMENU help = CreatePopupMenu();
    if (!help)
        win_log(WIN_LOG_ERROR, "menu: help popup failed");
    AppendMenuW(help, MF_STRING, IDM_HELP_ABOUT, L"&About Bred4");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)help, L"&Help");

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
    bool nums = g_active_pane && win_edit_get_line_numbers(g_active_pane);
    CheckMenuItem(g_view_menu, IDM_VIEW_LINE_NUMBERS,
                  MF_BYCOMMAND | (nums ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(g_view_menu, IDM_VIEW_SPLIT,
                  MF_BYCOMMAND | (g_split_on ? MF_CHECKED : MF_UNCHECKED));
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

