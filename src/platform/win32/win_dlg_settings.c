#define _CRT_SECURE_NO_WARNINGS
#include "win_dlg_settings.h"
#include "win_log.h"
#include "dlg_ids.h"
#include <string.h>
#include <wchar.h>

/* The dialog is modal and single-instance; the pages live as child
 * dialogs inside the placeholder frame. */

typedef struct {
    WinSettings *values;
    const WCHAR *type_label;
} SettingsInit;

typedef struct {
    HWND pages[3];
    WinSettings *values;
} SettingsDlg;

static SettingsDlg s_dlg;

static INT_PTR CALLBACK page_proc(HWND hdlg, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)hdlg;
    (void)wp;
    (void)lp;
    return msg == WM_INITDIALOG ? TRUE : FALSE;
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
    HWND area = GetDlgItem(hdlg, IDC_SETTINGS_PAGE_AREA);
    RECT rc;
    if (!area || !GetWindowRect(area, &rc)) return;
    MapWindowPoints(HWND_DESKTOP, hdlg, (POINT *)&rc, 2);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    for (int i = 0; i < 3; i++) {
        if (!s_dlg.pages[i]) continue;
        SetWindowPos(s_dlg.pages[i], HWND_TOP, rc.left + 1, rc.top + 1,
                     w - 2, h - 2, SWP_NOACTIVATE);
    }
}

static void show_page(int idx)
{
    for (int i = 0; i < 3; i++) {
        if (s_dlg.pages[i])
            ShowWindow(s_dlg.pages[i], i == idx ? SW_SHOW : SW_HIDE);
    }
}

static void fill_sections(HWND hdlg, const WCHAR *type_label)
{
    HWND list = GetDlgItem(hdlg, IDC_SETTINGS_SECTIONS);
    if (!list) return;
    SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)L"Application");
    SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)L"Defaults");
    WCHAR item[64];
    swprintf(item, ARRAYSIZE(item), L"Current type: %ls", type_label);
    SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)item);
    SendMessageW(list, LB_SETCURSEL, 0, 0);
}

static INT_PTR CALLBACK settings_proc(HWND hdlg, UINT msg, WPARAM wp,
                                      LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG: {
        const SettingsInit *init = (const SettingsInit *)lp;
        if (!init || !init->values) return FALSE;
        s_dlg.values = init->values;

        HINSTANCE inst = (HINSTANCE)GetWindowLongPtrW(hdlg, GWLP_HINSTANCE);
        s_dlg.pages[0] = CreateDialogParamW(inst,
            MAKEINTRESOURCEW(IDD_SETTINGS_APP), hdlg, page_proc, 0);
        s_dlg.pages[1] = CreateDialogParamW(inst,
            MAKEINTRESOURCEW(IDD_SETTINGS_DEFAULTS), hdlg, page_proc, 0);
        s_dlg.pages[2] = CreateDialogParamW(inst,
            MAKEINTRESOURCEW(IDD_SETTINGS_TYPE), hdlg, page_proc, 0);
        for (int i = 0; i < 3; i++) {
            if (!s_dlg.pages[i]) {
                win_log(WIN_LOG_ERROR, "settings: page %d create failed", i);
                continue;
            }
            SetParent(s_dlg.pages[i], hdlg);
            ShowWindow(s_dlg.pages[i], SW_HIDE);
        }

        const WCHAR *type_label = init->type_label ? init->type_label
                                                   : L".txt";
        if (s_dlg.pages[0]) {
            CheckRadioButton(s_dlg.pages[0], IDC_SETTINGS_RELOAD_AUTO,
                             IDC_SETTINGS_RELOAD_TOAST,
                             reload_radio_id(
                                 init->values->reload_on_activate));
            CheckDlgButton(s_dlg.pages[0], IDC_SETTINGS_LINE_NUMBERS,
                           init->values->show_line_numbers
                               ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(s_dlg.pages[0], IDC_SETTINGS_FIND_AVOID,
                           init->values->find_avoid_occlusion
                               ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(s_dlg.pages[0], IDC_SETTINGS_BRACKETS,
                           init->values->highlight_brackets
                               ? BST_CHECKED : BST_UNCHECKED);
        }
        if (s_dlg.pages[2]) {
            SetDlgItemTextW(s_dlg.pages[2], IDC_SETTINGS_TYPE_LABEL,
                            type_label);
        }
        fill_sections(hdlg, type_label);
        place_pages(hdlg);
        show_page(0);
        SetFocus(GetDlgItem(hdlg, IDC_SETTINGS_SECTIONS));
        return FALSE;
    }

    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (id == IDC_SETTINGS_SECTIONS && code == LBN_SELCHANGE) {
            int sel = (int)SendDlgItemMessageW(hdlg, IDC_SETTINGS_SECTIONS,
                                               LB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < 3) show_page(sel);
            return TRUE;
        }
        if (id == IDOK) {
            if (s_dlg.values && s_dlg.pages[0]) {
                s_dlg.values->reload_on_activate =
                    reload_from_page(s_dlg.pages[0]);
                s_dlg.values->show_line_numbers =
                    IsDlgButtonChecked(s_dlg.pages[0],
                                       IDC_SETTINGS_LINE_NUMBERS)
                        == BST_CHECKED;
                s_dlg.values->find_avoid_occlusion =
                    IsDlgButtonChecked(s_dlg.pages[0],
                                       IDC_SETTINGS_FIND_AVOID)
                        == BST_CHECKED;
                s_dlg.values->highlight_brackets =
                    IsDlgButtonChecked(s_dlg.pages[0],
                                       IDC_SETTINGS_BRACKETS)
                        == BST_CHECKED;
            }
            EndDialog(hdlg, IDOK);
            return TRUE;
        }
        if (id == IDCANCEL) {
            EndDialog(hdlg, IDCANCEL);
            return TRUE;
        }
        return FALSE;
    }

    case WM_CLOSE:
        EndDialog(hdlg, IDCANCEL);
        return TRUE;

    case WM_DESTROY:
        memset(&s_dlg, 0, sizeof s_dlg);
        return TRUE;
    }
    return FALSE;
}

INT_PTR win_dlg_settings(HWND owner, HINSTANCE inst, WinSettings *values,
                         const WCHAR *type_label)
{
    SettingsInit init = { values, type_label };
    return DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_SETTINGS), owner,
                           settings_proc, (LPARAM)&init);
}
