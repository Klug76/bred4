#include "win_main_internal.h"
#include "core/diag/brd_diag.h"
#include "win_enc_ui.h"
#include "win_update.h"

/* ── menus and accelerators ─────────────────────────────────────────── */

static HMENU g_syntax_menu;
static HMENU g_help_menu;

static bool menu_add_popup(HMENU parent, HMENU sub, const WCHAR *label);

static int syntax_current_id(void)
{
    const char *lang = g_session.meta.lang;
    if (!lang[0]) return IDM_VIEW_SYNTAX_AUTO;
    if (strcmp(lang, "none") == 0) return IDM_VIEW_SYNTAX_OFF;
    BrdLang id = brd_lang_from_name(lang);
    if (id == BRD_LANG_NONE) return IDM_VIEW_SYNTAX_AUTO;
    return IDM_VIEW_SYNTAX_FIRST + (int)id - 1;
}

/* Menu strings treat '&' as a mnemonic marker; double it to show the
 * character literally (group labels such as "Web & Markup"). */
static bool menu_label_utf8(const char *utf8, WCHAR *out, int cap)
{
    WCHAR tmp[64];
    if (!MultiByteToWideChar(CP_UTF8, 0, utf8, -1, tmp,
                             (int)(sizeof tmp / sizeof tmp[0])))
        return false;
    int o = 0;
    for (int i = 0; tmp[i] && o + 2 < cap; i++) {
        if (tmp[i] == L'&') out[o++] = L'&';
        out[o++] = tmp[i];
    }
    out[o] = 0;
    return true;
}

static void syntax_menu_fill(HMENU menu)
{
    AppendMenuW(menu, MF_STRING, IDM_VIEW_SYNTAX_AUTO, L"&Auto");
    AppendMenuW(menu, MF_STRING, IDM_VIEW_SYNTAX_OFF, L"&Off");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    for (size_t g = 0; g < brd_lang_group_count(); g++) {
        const BrdLangGroupEntry *grp = brd_lang_group_at(g);
        if (!grp || grp->count == 0) continue;
        HMENU sub = CreatePopupMenu();
        if (!sub) continue;
        for (int i = 0; i < grp->count; i++) {
            int lang = (int)grp->langs[i];
            const char *name = brd_lang_display_name((BrdLang)lang);
            WCHAR label[64];
            if (!menu_label_utf8(name, label,
                                 (int)(sizeof label / sizeof label[0])))
                continue;
            AppendMenuW(sub, MF_STRING, IDM_VIEW_SYNTAX_FIRST + lang - 1,
                        label);
        }
        WCHAR label[64];
        if (!menu_label_utf8(grp->display, label,
                             (int)(sizeof label / sizeof label[0]))
            || !AppendMenuW(menu, MF_POPUP, (UINT_PTR)sub, label))
            DestroyMenu(sub);
    }
}

static void syntax_menu_checks(HMENU menu)
{
    int cur = syntax_current_id();
    int count = GetMenuItemCount(menu);
    for (int i = 0; i < count; i++) {
        HMENU sub = GetSubMenu(menu, i);
        if (sub) {
            syntax_menu_checks(sub);
            continue;
        }
        UINT id = GetMenuItemID(menu, i);
        if (id == (UINT)-1) continue;   /* separator */
        if (id == IDM_VIEW_SYNTAX_AUTO || id == IDM_VIEW_SYNTAX_OFF
            || (id >= IDM_VIEW_SYNTAX_FIRST && id <= IDM_VIEW_SYNTAX_LAST))
            CheckMenuItem(menu, id, MF_BYCOMMAND
                          | (cur == (int)id ? MF_CHECKED : MF_UNCHECKED));
    }
}

void syntax_menu_update_state(void)
{
    if (g_syntax_menu) syntax_menu_checks(g_syntax_menu);
}

void syntax_show_dropdown(const NMTOOLBARW *nmtb)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    syntax_menu_fill(menu);
    syntax_menu_checks(menu);

    POINT pt;
    RECT rc;
    if (nmtb && g_toolbar && IsWindow(g_toolbar)
        && SendMessageW(g_toolbar, TB_GETRECT, (WPARAM)nmtb->iItem,
                        (LPARAM)&rc)) {
        pt.x = rc.left;
        pt.y = rc.bottom;
        MapWindowPoints(g_toolbar, HWND_DESKTOP, &pt, 1);
    } else {
        GetCursorPos(&pt);
    }
    UINT cmd = (UINT)TrackPopupMenuEx(menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
        pt.x, pt.y, g_main, NULL);
    DestroyMenu(menu);
    if (cmd) SendMessageW(g_main, WM_COMMAND, cmd, 0);
}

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
    AppendMenuW(m, MF_STRING, IDM_EDIT_PASTE_PLAIN,
                L"Paste as Plai&n Text\tCtrl+Shift+V");
    AppendMenuW(m, MF_STRING, IDM_EDIT_DELETE, L"&Delete\tDel");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_EDIT_SELECT_ALL, L"Select &All\tCtrl+A");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    HMENU conv = CreatePopupMenu();
    if (!conv) {
        win_log(WIN_LOG_ERROR, "menu: convert popup failed");
    } else {
        AppendMenuW(conv, MF_STRING, IDM_EDIT_CONVERT_SPACES, L"To &Spaces");
        AppendMenuW(conv, MF_STRING, IDM_EDIT_CONVERT_TABS, L"To &Tabs");
        if (menu_add_popup(m, conv, L"Convert &Indentation")) {
            MENUITEMINFO mii;
            memset(&mii, 0, sizeof mii);
            mii.cbSize = (UINT)sizeof mii;
            mii.fMask  = MIIM_ID;
            mii.wID    = IDM_EDIT_CONVERT_MENU;
            SetMenuItemInfoW(m, (UINT)GetMenuItemCount(m) - 1, TRUE, &mii);
        } else {
            win_log(WIN_LOG_ERROR, "menu: convert append failed");
        }
    }
    AppendMenuW(m, MF_STRING, IDM_EDIT_TRIM_TRAILING,
                L"Trim Trailing &Whitespace");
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
    EnableMenuItem(menu, IDM_EDIT_PASTE_PLAIN, MF_BYCOMMAND
                   | (paste ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_EDIT_DELETE, MF_BYCOMMAND
                   | (sel ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_EDIT_SELECT_ALL, MF_BYCOMMAND
                   | (text ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_EDIT_CONVERT_MENU, MF_BYCOMMAND
                   | (text ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_EDIT_TRIM_TRAILING, MF_BYCOMMAND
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
    EnableMenuItem(g_search_menu, IDM_SEARCH_GOTO, on);

    bool esc = g_session.doc && g_session.doc->escape_count > 0;
    UINT esc_state = MF_BYCOMMAND | (esc ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(g_search_menu, IDM_SEARCH_NEXT_UNDECODABLE, esc_state);
    EnableMenuItem(g_search_menu, IDM_SEARCH_PREV_UNDECODABLE, esc_state);

    bool err = brd_diag_count(g_session.doc) > 0;
    UINT err_state = MF_BYCOMMAND | (err ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(g_search_menu, IDM_SEARCH_NEXT_ERROR, err_state);
    EnableMenuItem(g_search_menu, IDM_SEARCH_PREV_ERROR, err_state);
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

/* Appends a popup and transfers its ownership; a failed append destroys
 * the submenu that was never handed over. */
static bool menu_add_popup(HMENU parent, HMENU sub, const WCHAR *label)
{
    if (!parent || !sub) return false;
    if (AppendMenuW(parent, MF_POPUP, (UINT_PTR)sub, label)) return true;
    DestroyMenu(sub);
    return false;
}

void build_menus(HINSTANCE inst)
{
    g_file_menu = g_recent_menu = g_edit_menu = NULL;
    g_search_menu = g_view_menu = g_syntax_menu = NULL;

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
    AppendMenuW(file, MF_STRING, IDM_FILE_NEW, L"&New\tCtrl+N");
    AppendMenuW(file, MF_STRING, IDM_FILE_OPEN, L"&Open...\tCtrl+O");
    HMENU recent = CreatePopupMenu();
    if (!recent) {
        win_log(WIN_LOG_ERROR, "menu: recent popup failed");
    } else if (menu_add_popup(file, recent, L"Open &Recent")) {
        g_recent_menu = recent;
    } else {
        win_log(WIN_LOG_ERROR, "menu: recent append failed");
    }
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    HMENU sub = CreatePopupMenu();
    if (!sub) {
        win_log(WIN_LOG_ERROR, "menu: reload popup failed");
    } else {
        AppendMenuW(sub, MF_STRING, IDM_RELOAD_AUTO, L"Auto-detect");
        AppendMenuW(sub, MF_SEPARATOR, 0, NULL);
        const BrdEncoding *encs = NULL;
        size_t enc_n = 0;
        brd_enc_list(&encs, &enc_n);
        for (size_t i = 0; i < enc_n && i <= 31; i++) {
            WCHAR nm[64];
            win_enc_name_w(encs[i], nm, ARRAYSIZE(nm));
            AppendMenuW(sub, MF_STRING, IDM_RELOAD_ENC_FIRST + (UINT)i, nm);
        }
        if (menu_add_popup(file, sub, L"Reload As")) {
            MENUITEMINFO mii;
            memset(&mii, 0, sizeof mii);
            mii.cbSize = (UINT)sizeof mii;
            mii.fMask  = MIIM_ID;
            mii.wID    = IDM_RELOAD_MENU;
            SetMenuItemInfoW(file, (UINT)GetMenuItemCount(file) - 1, TRUE,
                             &mii);
        } else {
            win_log(WIN_LOG_ERROR, "menu: reload append failed");
        }
    }
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, IDM_FILE_SAVE, L"&Save\tCtrl+S");
    AppendMenuW(file, MF_STRING, IDM_FILE_SAVE_AS,
                L"Save &As...\tCtrl+Shift+S");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, IDM_FILE_PRINT, L"&Print...\tCtrl+P");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, IDM_FILE_COPY_PATH, L"Copy Full &Path");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, IDM_FILE_EXIT, L"E&xit");
    if (!menu_add_popup(bar, file, L"&File")) {
        win_log(WIN_LOG_ERROR, "menu: file append failed");
        g_recent_menu = NULL;
        DestroyMenu(bar);
        return;
    }
    g_file_menu = file;

    /* Edit: the same popup builder serves the pane context menu */
    HMENU edit = build_edit_popup();
    if (edit) {
        if (menu_add_popup(bar, edit, L"&Edit"))
            g_edit_menu = edit;
        else
            win_log(WIN_LOG_ERROR, "menu: edit append failed");
    }

    /* Search: find/replace first, the two diagnostics entries last */
    HMENU search = CreatePopupMenu();
    if (!search) {
        win_log(WIN_LOG_ERROR, "menu: search popup failed");
    } else {
        AppendMenuW(search, MF_STRING, IDM_SEARCH_FIND, L"&Find...\tCtrl+F");
        AppendMenuW(search, MF_STRING, IDM_SEARCH_REPLACE,
                    L"&Replace...\tCtrl+H");
        AppendMenuW(search, MF_STRING, IDM_SEARCH_FIND_NEXT,
                    L"Find &Next\tF3");
        AppendMenuW(search, MF_STRING, IDM_SEARCH_FIND_PREV,
                    L"Find &Previous\tShift+F3");
        AppendMenuW(search, MF_SEPARATOR, 0, NULL);
        AppendMenuW(search, MF_STRING, IDM_SEARCH_GOTO,
                    L"&Go to Line...\tCtrl+G");
        AppendMenuW(search, MF_SEPARATOR, 0, NULL);
        AppendMenuW(search, MF_STRING, IDM_SEARCH_NEXT_UNDECODABLE,
                    L"&Next Undecodable Byte");
        AppendMenuW(search, MF_STRING, IDM_SEARCH_PREV_UNDECODABLE,
                    L"&Previous Undecodable Byte");
        AppendMenuW(search, MF_SEPARATOR, 0, NULL);
        AppendMenuW(search, MF_STRING, IDM_SEARCH_NEXT_ERROR,
                    L"Next &Error\tF8");
        AppendMenuW(search, MF_STRING, IDM_SEARCH_PREV_ERROR,
                    L"Previous E&rror\tShift+F8");
        if (menu_add_popup(bar, search, L"&Search"))
            g_search_menu = search;
        else
            win_log(WIN_LOG_ERROR, "menu: search append failed");
    }

    /* View: window-wide display options */
    HMENU view = CreatePopupMenu();
    if (!view) {
        win_log(WIN_LOG_ERROR, "menu: view popup failed");
    } else {
        AppendMenuW(view, MF_STRING, IDM_VIEW_WRAP, L"&Word Wrap\tAlt+Z");
        AppendMenuW(view, MF_STRING, IDM_VIEW_INVIS,
                    L"Show &Invisibles\tCtrl+8");
        AppendMenuW(view, MF_STRING, IDM_VIEW_LINE_NUMBERS,
                    L"Show &Line Numbers");
        AppendMenuW(view, MF_SEPARATOR, 0, NULL);
        HMENU syntax = CreatePopupMenu();
        if (!syntax) {
            win_log(WIN_LOG_ERROR, "menu: syntax popup failed");
        } else {
            syntax_menu_fill(syntax);
            if (menu_add_popup(view, syntax, L"S&yntax"))
                g_syntax_menu = syntax;
            else
                win_log(WIN_LOG_ERROR, "menu: syntax append failed");
        }
        AppendMenuW(view, MF_STRING, IDM_VIEW_SPLIT,
                    L"&Split View\tCtrl+/");
        if (menu_add_popup(bar, view, L"&View")) {
            g_view_menu = view;
        } else {
            g_syntax_menu = NULL;   /* destroyed with its parent */
            win_log(WIN_LOG_ERROR, "menu: view append failed");
        }
    }

    /* Tools: the settings UI is a stub for now */
    HMENU tools = CreatePopupMenu();
    if (!tools) {
        win_log(WIN_LOG_ERROR, "menu: tools popup failed");
    } else {
        AppendMenuW(tools, MF_STRING, IDM_TOOLS_SETTINGS,
                    L"&Settings...\tAlt+Enter");
        if (!menu_add_popup(bar, tools, L"&Tools"))
            win_log(WIN_LOG_ERROR, "menu: tools append failed");
    }

    HMENU help = CreatePopupMenu();
    if (!help) {
        win_log(WIN_LOG_ERROR, "menu: help popup failed");
    } else {
        g_help_menu = help;
        if (win_update_available()) {
            AppendMenuW(help, MF_STRING, IDM_HELP_UPDATE,
                        L"Check for &Updates...");
            AppendMenuW(help, MF_SEPARATOR, 0, NULL);
        }
        AppendMenuW(help, MF_STRING, IDM_HELP_ABOUT, L"&About Bred4");
        if (!menu_add_popup(bar, help, L"&Help"))
            win_log(WIN_LOG_ERROR, "menu: help append failed");
    }

    if (!SetMenu(g_main, bar)) {
        win_log(WIN_LOG_ERROR, "menu: SetMenu failed (err %lu)",
                GetLastError());
        g_file_menu = g_recent_menu = g_edit_menu = NULL;
        g_search_menu = g_view_menu = g_syntax_menu = NULL;
        DestroyMenu(bar);
    }

    ACCEL acc[] = {
        { FVIRTKEY | FCONTROL,          'N', IDM_FILE_NEW },
        { FVIRTKEY | FCONTROL,          'O', IDM_FILE_OPEN },
        { FVIRTKEY | FCONTROL,          'S', IDM_FILE_SAVE },
        { FVIRTKEY | FCONTROL | FSHIFT, 'S', IDM_FILE_SAVE_AS },
        { FVIRTKEY | FCONTROL,          'P', IDM_FILE_PRINT },
        { FVIRTKEY | FCONTROL,          'F', IDM_SEARCH_FIND },
        { FVIRTKEY | FCONTROL,          'H', IDM_SEARCH_REPLACE },
        { FVIRTKEY | FCONTROL,          'G', IDM_SEARCH_GOTO },
        { FVIRTKEY,                     VK_F3, IDM_SEARCH_FIND_NEXT },
        { FVIRTKEY | FSHIFT,            VK_F3, IDM_SEARCH_FIND_PREV },
        { FVIRTKEY | FALT,              VK_RETURN, IDM_TOOLS_SETTINGS_TYPE },
    };
    g_accel = CreateAcceleratorTableW(acc, 11);
    if (!g_accel)
        win_log(WIN_LOG_ERROR, "menu: accelerator table failed");
    (void)inst;
}

void file_menu_update_state(void)
{
    if (!g_file_menu) return;
    EnableMenuItem(g_file_menu, IDM_FILE_SAVE, MF_BYCOMMAND
                   | (win_session_save_enabled(&g_session)
                      ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(g_file_menu, IDM_RELOAD_MENU, MF_BYCOMMAND
                   | (g_session.meta.path[0] ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(g_file_menu, IDM_FILE_PRINT, MF_BYCOMMAND
                   | ((win_print_available() && win_session_has_text(&g_session))
                      ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(g_file_menu, IDM_FILE_COPY_PATH, MF_BYCOMMAND
                   | (g_session.meta.path[0] ? MF_ENABLED : MF_GRAYED));
}

/* Both display flags are window-wide: the frame state is the only truth. */
void view_menu_update_state(void)
{
    if (!g_view_menu) return;
    CheckMenuItem(g_view_menu, IDM_VIEW_WRAP,
                  MF_BYCOMMAND | (g_ui.wrap ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(g_view_menu, IDM_VIEW_INVIS,
                  MF_BYCOMMAND | (g_ui.invisibles ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(g_view_menu, IDM_VIEW_LINE_NUMBERS,
                  MF_BYCOMMAND | (g_ui.line_numbers ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(g_view_menu, IDM_VIEW_SPLIT,
                  MF_BYCOMMAND | (g_split_on ? MF_CHECKED : MF_UNCHECKED));
    syntax_menu_update_state();
}

HMENU win_main_menu_help(void)
{
    return g_help_menu;
}

