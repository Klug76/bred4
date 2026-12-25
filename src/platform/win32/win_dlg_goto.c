#define _CRT_SECURE_NO_WARNINGS
#include "win_dlg_goto.h"
#include "win_chrome.h"
#include "dlg_ids.h"
#include <stdio.h>
#include <wchar.h>

typedef struct {
    int line_count;
    int current_line;
    int out_line;
} GotoInit;

static INT_PTR CALLBACK goto_proc(HWND hdlg, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG: {
        GotoInit *init = (GotoInit *)lp;
        if (!init) return FALSE;
        SetWindowLongPtrW(hdlg, DWLP_USER, (LONG_PTR)init);

        WCHAR label[64];
        swprintf(label, ARRAYSIZE(label), L"Line number (1 - %d):",
                 init->line_count);
        SetDlgItemTextW(hdlg, IDC_GOTO_LABEL, label);
        SetDlgItemInt(hdlg, IDC_GOTO_EDIT, (UINT)init->current_line, FALSE);
        SendDlgItemMessageW(hdlg, IDC_GOTO_EDIT, EM_SETSEL, 0, (LPARAM)-1);
        win_chrome_theme_window(hdlg);
        SetFocus(GetDlgItem(hdlg, IDC_GOTO_EDIT));
        return FALSE;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            GotoInit *init = (GotoInit *)GetWindowLongPtrW(hdlg, DWLP_USER);
            if (!init) return TRUE;
            BOOL ok = FALSE;
            UINT v = GetDlgItemInt(hdlg, IDC_GOTO_EDIT, &ok, FALSE);
            if (!ok) {
                SendDlgItemMessageW(hdlg, IDC_GOTO_EDIT, EM_SETSEL, 0,
                                    (LPARAM)-1);
                SetFocus(GetDlgItem(hdlg, IDC_GOTO_EDIT));
                return TRUE;
            }
            if (v < 1u) v = 1u;
            if (!win_dlg_goto_resolve(v, ok, init->line_count,
                                      &init->out_line)) {
                if (init->line_count < 1) {
                    EndDialog(hdlg, IDCANCEL);
                    return TRUE;
                }
                SendDlgItemMessageW(hdlg, IDC_GOTO_EDIT, EM_SETSEL, 0,
                                    (LPARAM)-1);
                SetFocus(GetDlgItem(hdlg, IDC_GOTO_EDIT));
                return TRUE;
            }
            EndDialog(hdlg, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) {
            EndDialog(hdlg, IDCANCEL);
            return TRUE;
        }
        return FALSE;
    case WM_CLOSE:
        EndDialog(hdlg, IDCANCEL);
        return TRUE;
    case WM_SETTINGCHANGE:
        win_chrome_theme_window(hdlg);
        return FALSE;
    }
    return FALSE;
}

bool win_dlg_goto_line(HWND owner, HINSTANCE inst, int line_count,
                       int current_line, int *out_line)
{
    if (!out_line) return false;
    GotoInit init = { .line_count = line_count,
                      .current_line = current_line,
                      .out_line = current_line };
    INT_PTR rc = DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_GOTO_LINE), owner,
                                 goto_proc, (LPARAM)&init);
    if (rc != IDOK) return false;
    *out_line = init.out_line;
    return true;
}
