#define _CRT_SECURE_NO_WARNINGS
#include "win_dlg_settings.h"
#include "win_dlg_settings_flow.h"
#include "win_log.h"
#include "win_chrome.h"
#include "win_print.h"
#include "dlg_ids.h"
#include <commctrl.h>
#include <string.h>
#include <wchar.h>

/* The dialog is modal and single-instance; the pages live as child
 * dialogs on the tab control. */

typedef struct {
    WinSettings *values;
    const WinDlgSettingsType *type;
    const WinSettings *applied;
    WinSettingsPage initial_page;
    WinDlgSettingsApply apply;
    void *apply_ctx;
} SettingsInit;

typedef struct {
    HWND pages[4];
    WinSettings *values;
    const WinSettings *applied;
    WinDlgSettingsApply apply;
    void *apply_ctx;
    char type_ext[WIN_PREFS_EXT_MAX];
    char type_syntax[WIN_PREFS_EXT_MAX];
    bool ready;
} SettingsDlg;

static SettingsDlg s_dlg;

static int hl_radio_mode(HWND page)
{
    if (IsDlgButtonChecked(page, IDC_SETTINGS_HL_OFF) == BST_CHECKED)
        return WIN_HL_OFF;
    if (IsDlgButtonChecked(page, IDC_SETTINGS_HL_ON) == BST_CHECKED)
        return WIN_HL_ON;
    return WIN_HL_AUTO;
}

static int theme_radio_mode(HWND page)
{
    if (IsDlgButtonChecked(page, IDC_SETTINGS_THEME_DARK) == BST_CHECKED)
        return WIN_THEME_MODE_DARK;
    if (IsDlgButtonChecked(page, IDC_SETTINGS_THEME_LIGHT) == BST_CHECKED)
        return WIN_THEME_MODE_LIGHT;
    return WIN_THEME_MODE_AUTO;
}

static int theme_radio_id(WinThemeMode mode)
{
    if (mode == WIN_THEME_MODE_LIGHT) return IDC_SETTINGS_THEME_LIGHT;
    if (mode == WIN_THEME_MODE_DARK) return IDC_SETTINGS_THEME_DARK;
    return IDC_SETTINGS_THEME_AUTO;
}

static int renderer_radio_id(WinRenderBackend backend)
{
    if (backend == WIN_RENDER_D2D) return IDC_SETTINGS_RENDERER_D2D;
    if (backend == WIN_RENDER_D3D) return IDC_SETTINGS_RENDERER_D3D;
    return IDC_SETTINGS_RENDERER_AUTO;
}

static WinRenderBackend renderer_from_page(HWND page)
{
    if (IsDlgButtonChecked(page, IDC_SETTINGS_RENDERER_D2D) == BST_CHECKED)
        return WIN_RENDER_D2D;
    if (IsDlgButtonChecked(page, IDC_SETTINGS_RENDERER_D3D) == BST_CHECKED)
        return WIN_RENDER_D3D;
    return WIN_RENDER_AUTO;
}

static void hl_lang_sync(HWND page)
{
    HWND combo = GetDlgItem(page, IDC_SETTINGS_HL_LANG);
    if (combo)
        EnableWindow(combo, hl_radio_mode(page) == WIN_HL_ON);
}

static void diag_sync(HWND page)
{
    HWND tips = GetDlgItem(page, IDC_SETTINGS_DIAG_TOOLTIPS);
    if (!tips) return;
    bool on = IsDlgButtonChecked(page, IDC_SETTINGS_DIAG_ERRORS)
              == BST_CHECKED;
    EnableWindow(tips, on);
}

static void hl_lang_fill(HWND page, BrdLang selected)
{
    HWND combo = GetDlgItem(page, IDC_SETTINGS_HL_LANG);
    if (!combo) return;
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (int lang = 1; lang < BRD_LANG_COUNT; lang++) {
        const char *name = brd_lang_display_name((BrdLang)lang);
        WCHAR label[64];
        if (!MultiByteToWideChar(CP_UTF8, 0, name, -1, label,
                                 (int)(ARRAYSIZE(label))))
            continue;
        LRESULT idx = SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)label);
        if (idx < 0) continue;
        SendMessageW(combo, CB_SETITEMDATA, (WPARAM)idx, (LPARAM)lang);
        if ((BrdLang)lang == selected)
            SendMessageW(combo, CB_SETCURSEL, (WPARAM)idx, 0);
    }
}

static void tab_combo_fill(HWND page, int tab_size)
{
    HWND combo = GetDlgItem(page, IDC_SETTINGS_TAB_SIZE);
    if (!combo) return;
    if (tab_size < 1) tab_size = 1;
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (int v = 1; v <= BRD_INDENT_TAB_SIZE_MAX; v++) {
        WCHAR label[8];
        swprintf(label, 8, L"%d", v);
        LRESULT idx = SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)label);
        if (idx < 0) continue;
        SendMessageW(combo, CB_SETITEMDATA, (WPARAM)idx, (LPARAM)v);
        if (v == tab_size)
            SendMessageW(combo, CB_SETCURSEL, (WPARAM)idx, 0);
    }
}

static void indent_mode_combo_fill(HWND page, BrdIndentMode mode)
{
    HWND combo = GetDlgItem(page, IDC_SETTINGS_INDENT_MODE);
    if (!combo) return;
    static const WCHAR *const labels[] = { L"Auto", L"Spaces", L"Tabs" };
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (int v = BRD_INDENT_AUTO; v <= BRD_INDENT_TABS; v++) {
        LRESULT idx = SendMessageW(combo, CB_ADDSTRING, 0,
                                   (LPARAM)labels[v]);
        if (idx < 0) continue;
        SendMessageW(combo, CB_SETITEMDATA, (WPARAM)idx, (LPARAM)v);
        if ((int)mode == v)
            SendMessageW(combo, CB_SETCURSEL, (WPARAM)idx, 0);
    }
}

static void font_combo_fill(HWND page, int pt)
{
    HWND combo = GetDlgItem(page, IDC_SETTINGS_FONT_SIZE);
    if (!combo) return;
    pt = win_font_pt_or_default(pt);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (int v = WIN_FONT_PT_MIN; v <= WIN_FONT_PT_MAX; v++) {
        WCHAR label[8];
        swprintf(label, 8, L"%d", v);
        LRESULT idx = SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)label);
        if (idx < 0) continue;
        SendMessageW(combo, CB_SETITEMDATA, (WPARAM)idx, (LPARAM)v);
        if (v == pt)
            SendMessageW(combo, CB_SETCURSEL, (WPARAM)idx, 0);
    }
}

static void settings_update_apply(HWND hdlg);
static void collect_print_controls(HWND page, WinSettings *values);

static INT_PTR CALLBACK page_proc(HWND hdlg, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)lp;
    if (msg == WM_INITDIALOG) return TRUE;
    if (msg == WM_COMMAND) {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (code == BN_CLICKED && id == IDC_SETTINGS_DIAG_ERRORS) {
            diag_sync(hdlg);
            settings_update_apply(GetParent(hdlg));
            return TRUE;
        }
        if (code == BN_CLICKED && id >= IDC_SETTINGS_HL_AUTO
            && id <= IDC_SETTINGS_HL_OFF) {
            hl_lang_sync(hdlg);
            settings_update_apply(GetParent(hdlg));
            return TRUE;
        }
        settings_update_apply(GetParent(hdlg));
    }
    return FALSE;
}

static int reload_radio_id(WinReloadOnActivate mode)
{
    switch (mode) {
    case WIN_RELOAD_TOAST: return IDC_SETTINGS_RELOAD_TOAST;
    case WIN_RELOAD_ASK:   return IDC_SETTINGS_RELOAD_ASK;
    case WIN_RELOAD_AUTO:
    default:               return IDC_SETTINGS_RELOAD_AUTO;
    }
}

static WinReloadOnActivate reload_from_page(HWND page)
{
    if (IsDlgButtonChecked(page, IDC_SETTINGS_RELOAD_ASK) == BST_CHECKED)
        return WIN_RELOAD_ASK;
    if (IsDlgButtonChecked(page, IDC_SETTINGS_RELOAD_TOAST) == BST_CHECKED)
        return WIN_RELOAD_TOAST;
    return WIN_RELOAD_AUTO;
}

static void place_pages(HWND hdlg)
{
    HWND tabs = GetDlgItem(hdlg, IDC_SETTINGS_TABS);
    if (!tabs) return;
    RECT rc;
    GetClientRect(tabs, &rc);
    TabCtrl_AdjustRect(tabs, FALSE, &rc);
    MapWindowPoints(tabs, hdlg, (POINT *)&rc, 2);
    for (int i = 0; i < 4; i++) {
        if (!s_dlg.pages[i]) continue;
        SetWindowPos(s_dlg.pages[i], HWND_TOP, rc.left, rc.top,
                     rc.right - rc.left, rc.bottom - rc.top,
                     SWP_NOACTIVATE);
    }
}

static void show_page(int idx)
{
    for (int i = 0; i < 4; i++) {
        if (s_dlg.pages[i])
            ShowWindow(s_dlg.pages[i], i == idx ? SW_SHOW : SW_HIDE);
    }
}

static void tabs_fill(HWND hdlg, const WCHAR *type_label)
{
    static const WCHAR *const names[WIN_SETTINGS_PAGE_TYPE] = {
        L"General", L"Editor",
    };
    for (int i = 0; i < WIN_SETTINGS_PAGE_TYPE; i++) {
        TCITEMW ti;
        memset(&ti, 0, sizeof ti);
        ti.mask = TCIF_TEXT;
        ti.pszText = (WCHAR *)names[i];
        SendDlgItemMessageW(hdlg, IDC_SETTINGS_TABS, TCM_INSERTITEMW,
                            (WPARAM)i, (LPARAM)&ti);
    }
    WCHAR item[96];
    swprintf(item, ARRAYSIZE(item), L"Current type: %ls", type_label);
    TCITEMW ti;
    memset(&ti, 0, sizeof ti);
    ti.mask = TCIF_TEXT;
    ti.pszText = item;
    SendDlgItemMessageW(hdlg, IDC_SETTINGS_TABS, TCM_INSERTITEMW,
                        (WPARAM)WIN_SETTINGS_PAGE_TYPE, (LPARAM)&ti);

    memset(&ti, 0, sizeof ti);
    ti.mask = TCIF_TEXT;
    ti.pszText = (WCHAR *)L"Print";
    SendDlgItemMessageW(hdlg, IDC_SETTINGS_TABS, TCM_INSERTITEMW,
                        (WPARAM)WIN_SETTINGS_PAGE_PRINT, (LPARAM)&ti);
}

static void collect_indent_controls(HWND page, WinSettings *values,
                                    const char *ext, const char *syntax)
{
    int want_tab = -1, want_mode = -1, want_vspace = -1;
    HWND tab = GetDlgItem(page, IDC_SETTINGS_TAB_SIZE);
    LRESULT sel = tab ? SendMessageW(tab, CB_GETCURSEL, 0, 0) : CB_ERR;
    if (sel != CB_ERR)
        want_tab = (int)SendMessageW(tab, CB_GETITEMDATA, sel, 0);
    HWND mode_combo = GetDlgItem(page, IDC_SETTINGS_INDENT_MODE);
    LRESULT msel = mode_combo
        ? SendMessageW(mode_combo, CB_GETCURSEL, 0, 0) : CB_ERR;
    if (msel != CB_ERR)
        want_mode = (int)SendMessageW(mode_combo, CB_GETITEMDATA, msel, 0);
    HWND vspace = GetDlgItem(page, IDC_SETTINGS_VSPACE_TYPE);
    if (vspace)
        want_vspace = IsDlgButtonChecked(page, IDC_SETTINGS_VSPACE_TYPE)
                      == BST_CHECKED ? 1 : 0;
    win_prefs_apply_indent_choice(values, ext, syntax, want_tab,
                                  want_mode, want_vspace);
}

static bool settings_collect_into(WinSettings *values)
{
    if (!values) return false;
    if (s_dlg.pages[WIN_SETTINGS_PAGE_APP]) {
        HWND app = s_dlg.pages[WIN_SETTINGS_PAGE_APP];
        values->reload_on_activate = reload_from_page(app);
        values->system_file_dialogs =
            IsDlgButtonChecked(app, IDC_SETTINGS_SYS_DIALOGS)
                == BST_CHECKED;
        values->theme = (uint8_t)theme_radio_mode(app);
        values->renderer = (uint8_t)renderer_from_page(app);
    }
    if (s_dlg.pages[WIN_SETTINGS_PAGE_EDITOR]) {
        HWND editor = s_dlg.pages[WIN_SETTINGS_PAGE_EDITOR];
        values->show_line_numbers =
            IsDlgButtonChecked(editor, IDC_SETTINGS_LINE_NUMBERS)
                == BST_CHECKED;
        values->find_avoid_occlusion =
            IsDlgButtonChecked(editor, IDC_SETTINGS_FIND_AVOID)
                == BST_CHECKED;
        values->highlight_brackets =
            IsDlgButtonChecked(editor, IDC_SETTINGS_BRACKETS)
                == BST_CHECKED;
        values->syntax_highlight =
            IsDlgButtonChecked(editor, IDC_SETTINGS_SYNTAX)
                == BST_CHECKED;
        HWND font = GetDlgItem(editor, IDC_SETTINGS_FONT_SIZE);
        LRESULT fsel = font
            ? SendMessageW(font, CB_GETCURSEL, 0, 0) : CB_ERR;
        values->font_pt = fsel != CB_ERR
            ? (int)SendMessageW(font, CB_GETITEMDATA, fsel, 0)
            : WIN_FONT_PT_DEFAULT;
        values->font_pt = win_font_pt_or_default(values->font_pt);
    }
    if (s_dlg.pages[WIN_SETTINGS_PAGE_TYPE] && s_dlg.type_ext[0]) {
        HWND type = s_dlg.pages[WIN_SETTINGS_PAGE_TYPE];
        int mode = hl_radio_mode(type);
        int lang = -1;
        if (mode == WIN_HL_ON) {
            HWND combo = GetDlgItem(type, IDC_SETTINGS_HL_LANG);
            LRESULT sel = combo
                ? SendMessageW(combo, CB_GETCURSEL, 0, 0) : CB_ERR;
            if (sel != CB_ERR)
                lang = (int)SendMessageW(combo, CB_GETITEMDATA,
                                         (WPARAM)sel, 0);
            if (lang <= 0 || lang >= BRD_LANG_COUNT)
                mode = WIN_HL_AUTO;
        }
        if (win_prefs_type_entry(values, s_dlg.type_ext, s_dlg.type_syntax)
            || mode != WIN_HL_AUTO)
            win_prefs_set_type_syntax(values, s_dlg.type_ext,
                                      s_dlg.type_syntax, mode, lang);
    }
    if (s_dlg.pages[WIN_SETTINGS_PAGE_TYPE] && s_dlg.type_ext[0]) {
        HWND type = s_dlg.pages[WIN_SETTINGS_PAGE_TYPE];
        const WinTypeSyntax *cur = win_prefs_type_for(
            values, s_dlg.type_ext, s_dlg.type_syntax);
        HWND errors = GetDlgItem(type, IDC_SETTINGS_DIAG_ERRORS);
        if (errors) {
            int have = cur ? cur->diag : WIN_DIAG_DEFAULT;
            int want = IsDlgButtonChecked(type, IDC_SETTINGS_DIAG_ERRORS)
                           == BST_CHECKED ? WIN_DIAG_DEFAULT : WIN_DIAG_OFF;
            if (want != have)
                win_prefs_set_diag_syntax(values, s_dlg.type_ext,
                                          s_dlg.type_syntax, want);
        }
        HWND tips = GetDlgItem(type, IDC_SETTINGS_DIAG_TOOLTIPS);
        if (tips && IsWindowEnabled(tips)) {
            cur = win_prefs_type_for(values, s_dlg.type_ext,
                                     s_dlg.type_syntax);
            int have = cur ? cur->diag_tip : WIN_DIAG_DEFAULT;
            int want = IsDlgButtonChecked(type, IDC_SETTINGS_DIAG_TOOLTIPS)
                           == BST_CHECKED ? WIN_DIAG_DEFAULT : WIN_DIAG_OFF;
            if (want != have)
                win_prefs_set_diag_tip_syntax(values, s_dlg.type_ext,
                                              s_dlg.type_syntax, want);
        }
        collect_indent_controls(type, values, s_dlg.type_ext,
                                s_dlg.type_syntax);
    }
    collect_print_controls(s_dlg.pages[WIN_SETTINGS_PAGE_PRINT], values);
    return true;
}

static void collect_print_controls(HWND page, WinSettings *values)
{
    if (!page || !values) return;
    BOOL ok = FALSE;
    UINT v = GetDlgItemInt(page, IDC_SETTINGS_PRINT_MARGIN_X, &ok, FALSE);
    if (ok && v <= WIN_PRINT_MARGIN_MAX_MM)
        values->print_margin_x_mm = (int32_t)v;
    ok = FALSE;
    v = GetDlgItemInt(page, IDC_SETTINGS_PRINT_MARGIN_Y, &ok, FALSE);
    if (ok && v <= WIN_PRINT_MARGIN_MAX_MM)
        values->print_margin_y_mm = (int32_t)v;
}

#ifdef WIN_LOG_TEST
void win_dlg_settings_test_collect_indent(HWND page, WinSettings *values,
                                          const char *ext, const char *syntax)
{
    collect_indent_controls(page, values, ext, syntax);
}

void win_dlg_settings_test_collect_print(HWND page, WinSettings *values)
{
    collect_print_controls(page, values);
}
#endif

static bool settings_collect(void)
{
    return settings_collect_into(s_dlg.values);
}

static bool settings_collect_cb(void *ctx)
{
    (void)ctx;
    return settings_collect();
}

static bool settings_has_changes(void)
{
    if (!s_dlg.values || !s_dlg.applied) return false;
    WinSettings values = *s_dlg.values;
    if (!settings_collect_into(&values)) return false;
    return !win_prefs_effective_equal(&values, s_dlg.applied);
}

static void settings_update_apply(HWND hdlg)
{
    if (!s_dlg.ready || !s_dlg.applied) return;
    EnableWindow(GetDlgItem(hdlg, IDC_SETTINGS_APPLY),
                 settings_has_changes() ? TRUE : FALSE);
}

static INT_PTR CALLBACK settings_proc(HWND hdlg, UINT msg, WPARAM wp,
                                      LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG: {
        const SettingsInit *init = (const SettingsInit *)lp;
        if (!init || !init->values) return FALSE;
        s_dlg.values = init->values;
        s_dlg.applied = init->applied;
        s_dlg.apply = init->apply;
        s_dlg.apply_ctx = init->apply_ctx;
        s_dlg.ready = false;

        HINSTANCE inst = (HINSTANCE)GetWindowLongPtrW(hdlg, GWLP_HINSTANCE);
        s_dlg.pages[WIN_SETTINGS_PAGE_APP] = CreateDialogParamW(inst,
            MAKEINTRESOURCEW(IDD_SETTINGS_APP), hdlg, page_proc, 0);
        s_dlg.pages[WIN_SETTINGS_PAGE_EDITOR] = CreateDialogParamW(inst,
            MAKEINTRESOURCEW(IDD_SETTINGS_EDITOR), hdlg, page_proc, 0);
        s_dlg.pages[WIN_SETTINGS_PAGE_TYPE] = CreateDialogParamW(inst,
            MAKEINTRESOURCEW(IDD_SETTINGS_TYPE), hdlg, page_proc, 0);
        s_dlg.pages[WIN_SETTINGS_PAGE_PRINT] = CreateDialogParamW(inst,
            MAKEINTRESOURCEW(IDD_SETTINGS_PRINT), hdlg, page_proc, 0);
        for (int i = 0; i < 4; i++) {
            if (!s_dlg.pages[i]) {
                win_log(WIN_LOG_ERROR, "settings: page %d create failed", i);
                continue;
            }
            SetParent(s_dlg.pages[i], hdlg);
            ShowWindow(s_dlg.pages[i], SW_HIDE);
        }

        HWND print_page = s_dlg.pages[WIN_SETTINGS_PAGE_PRINT];
        if (print_page) {
            SetDlgItemInt(print_page, IDC_SETTINGS_PRINT_MARGIN_X,
                          (UINT)init->values->print_margin_x_mm, FALSE);
            SetDlgItemInt(print_page, IDC_SETTINGS_PRINT_MARGIN_Y,
                          (UINT)init->values->print_margin_y_mm, FALSE);
        }

        const WCHAR *type_label =
            init->type && init->type->label ? init->type->label : L".txt";
        HWND app = s_dlg.pages[WIN_SETTINGS_PAGE_APP];
        if (app) {
            CheckRadioButton(app, IDC_SETTINGS_RELOAD_AUTO,
                             IDC_SETTINGS_RELOAD_TOAST,
                             reload_radio_id(
                                 init->values->reload_on_activate));
            CheckDlgButton(app, IDC_SETTINGS_SYS_DIALOGS,
                           init->values->system_file_dialogs
                               ? BST_CHECKED : BST_UNCHECKED);
            CheckRadioButton(app, IDC_SETTINGS_THEME_AUTO,
                             IDC_SETTINGS_THEME_DARK,
                             theme_radio_id((WinThemeMode)
                                            init->values->theme));
            CheckRadioButton(app, IDC_SETTINGS_RENDERER_AUTO,
                             IDC_SETTINGS_RENDERER_D3D,
                             renderer_radio_id(
                                 (WinRenderBackend)init->values->renderer));
        }
        HWND editor = s_dlg.pages[WIN_SETTINGS_PAGE_EDITOR];
        if (editor) {
            CheckDlgButton(editor, IDC_SETTINGS_LINE_NUMBERS,
                           init->values->show_line_numbers
                               ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(editor, IDC_SETTINGS_FIND_AVOID,
                           init->values->find_avoid_occlusion
                               ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(editor, IDC_SETTINGS_BRACKETS,
                           init->values->highlight_brackets
                               ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(editor, IDC_SETTINGS_SYNTAX,
                           init->values->syntax_highlight
                               ? BST_CHECKED : BST_UNCHECKED);
            font_combo_fill(editor, init->values->font_pt);
        }
        HWND type = s_dlg.pages[WIN_SETTINGS_PAGE_TYPE];
        if (type) {
            s_dlg.type_ext[0] = 0;
            s_dlg.type_syntax[0] = 0;
            if (init->type && init->type->ext) {
                strncpy(s_dlg.type_ext, init->type->ext,
                        sizeof s_dlg.type_ext - 1);
                s_dlg.type_ext[sizeof s_dlg.type_ext - 1] = 0;
            }
            if (init->type && init->type->syntax) {
                strncpy(s_dlg.type_syntax, init->type->syntax,
                        sizeof s_dlg.type_syntax - 1);
                s_dlg.type_syntax[sizeof s_dlg.type_syntax - 1] = 0;
            }
            const WinTypeSyntax *t = win_prefs_type_for(
                init->values, s_dlg.type_ext, s_dlg.type_syntax);
            int mode = t ? (int)t->mode : WIN_HL_AUTO;
            CheckRadioButton(type, IDC_SETTINGS_HL_AUTO,
                             IDC_SETTINGS_HL_OFF,
                             mode == WIN_HL_OFF ? IDC_SETTINGS_HL_OFF
                             : mode == WIN_HL_ON ? IDC_SETTINGS_HL_ON
                                                 : IDC_SETTINGS_HL_AUTO);
            hl_lang_fill(type, t && t->lang > 0 ? (BrdLang)t->lang
                                                : BRD_LANG_NONE);
            hl_lang_sync(type);
            int diag = t ? t->diag : WIN_DIAG_DEFAULT;
            int diag_tip = t ? t->diag_tip : WIN_DIAG_DEFAULT;
            CheckDlgButton(type, IDC_SETTINGS_DIAG_ERRORS,
                           diag == WIN_DIAG_OFF ? BST_UNCHECKED
                                                : BST_CHECKED);
            CheckDlgButton(type, IDC_SETTINGS_DIAG_TOOLTIPS,
                           diag_tip == WIN_DIAG_OFF ? BST_UNCHECKED
                                                    : BST_CHECKED);
            diag_sync(type);
            BrdIndentPrefs indent;
            win_prefs_indent_for_ext_ex(init->values, s_dlg.type_ext,
                                        s_dlg.type_syntax, &indent);
            tab_combo_fill(type, indent.tab_size);
            indent_mode_combo_fill(type, indent.mode);
            CheckDlgButton(type, IDC_SETTINGS_VSPACE_TYPE,
                           indent.vspace ? BST_CHECKED : BST_UNCHECKED);
        }
        tabs_fill(hdlg, type_label);
        place_pages(hdlg);
        int page = (int)init->initial_page;
        if (page < 0 || page > WIN_SETTINGS_PAGE_PRINT) page = 0;
        SendDlgItemMessageW(hdlg, IDC_SETTINGS_TABS, TCM_SETCURSEL,
                            (WPARAM)page, 0);
        show_page(page);
        s_dlg.ready = true;
        win_chrome_theme_window(hdlg);
        settings_update_apply(hdlg);
        SetFocus(GetDlgItem(hdlg, IDC_SETTINGS_TABS));
        return FALSE;
    }

    case WM_NOTIFY: {
        LPNMHDR nm = (LPNMHDR)lp;
        if (nm && nm->idFrom == IDC_SETTINGS_TABS
            && nm->code == TCN_SELCHANGE) {
            int sel = (int)SendDlgItemMessageW(hdlg, IDC_SETTINGS_TABS,
                                               TCM_GETCURSEL, 0, 0);
            if (sel >= 0 && sel <= WIN_SETTINGS_PAGE_PRINT) show_page(sel);
            return TRUE;
        }
        return FALSE;
    }

    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (code == BN_CLICKED && id >= IDC_SETTINGS_HL_AUTO
            && id <= IDC_SETTINGS_HL_OFF) {
            hl_lang_sync(s_dlg.pages[WIN_SETTINGS_PAGE_TYPE]);
            return TRUE;
        }
        if (code == BN_CLICKED && id == IDC_SETTINGS_DIAG_ERRORS) {
            diag_sync(s_dlg.pages[WIN_SETTINGS_PAGE_TYPE]);
            return TRUE;
        }
        WinDlgSettingsPress press;
        if (id == IDC_SETTINGS_APPLY)
            press = WIN_DLG_SETTINGS_PRESS_APPLY;
        else if (id == IDOK)
            press = WIN_DLG_SETTINGS_PRESS_OK;
        else if (id == IDCANCEL)
            press = WIN_DLG_SETTINGS_PRESS_CANCEL;
        else
            return FALSE;
        WinDlgSettingsFlow flow = {
            .ctx = s_dlg.apply_ctx,
            .collect = settings_collect_cb,
            .apply = s_dlg.apply,
            .values = s_dlg.values,
        };
        switch (win_dlg_settings_action(&flow, press)) {
        case WIN_DLG_SETTINGS_CLOSE_OK:
            EndDialog(hdlg, IDOK);
            return TRUE;
        case WIN_DLG_SETTINGS_CLOSE_CANCEL:
            EndDialog(hdlg, IDCANCEL);
            return TRUE;
        case WIN_DLG_SETTINGS_SAVE_FAILED:
            MessageBoxW(hdlg,
                        L"Could not save the settings. Check that the "
                        L"settings folder is writable.",
                        L"Bred4", MB_OK | MB_ICONERROR);
            return TRUE;
        case WIN_DLG_SETTINGS_STAY:
            win_chrome_theme_window(hdlg);
            settings_update_apply(hdlg);
            return TRUE;
        case WIN_DLG_SETTINGS_NOT_HANDLED:
        default:
            return FALSE;
        }
    }

    case WM_CLOSE:
        EndDialog(hdlg, IDCANCEL);
        return TRUE;

    case WM_SETTINGCHANGE:
        win_chrome_theme_window(hdlg);
        return FALSE;

    case WM_DESTROY:
        memset(&s_dlg, 0, sizeof s_dlg);
        return TRUE;
    }
    return FALSE;
}

INT_PTR win_dlg_settings(HWND owner, HINSTANCE inst, WinSettings *values,
                         const WinDlgSettingsType *type,
                         const WinSettings *applied,
                         WinSettingsPage initial_page,
                         WinDlgSettingsApply apply, void *apply_ctx)
{
    SettingsInit init = { .values = values, .type = type, .applied = applied,
                          .initial_page = initial_page, .apply = apply,
                          .apply_ctx = apply_ctx };
    return DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_SETTINGS), owner,
                           settings_proc, (LPARAM)&init);
}
