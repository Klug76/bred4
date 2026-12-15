#define _CRT_SECURE_NO_WARNINGS
#include "win_dlg_drop.h"
#include "win_chrome.h"
#include "dlg_ids.h"
#include "win_log.h"
#include <commctrl.h>
#include <uxtheme.h>
#include <string.h>
#include <wchar.h>

typedef struct {
    const WinDropItem *items;
    int count;
    bool *checked;
    int out_count;
    int checkable;
    bool initializing;
} DropDlg;

static const WCHAR *leaf_of(const WCHAR *path)
{
    const WCHAR *a = wcsrchr(path, L'\\');
    const WCHAR *b = wcsrchr(path, L'/');
    if (!a || (b && b > a)) a = b;
    return a ? a + 1 : path;
}

static void folder_of(const WCHAR *path, WCHAR out[MAX_PATH])
{
    wcsncpy(out, path, MAX_PATH - 1);
    out[MAX_PATH - 1] = 0;
    WCHAR *a = wcsrchr(out, L'\\');
    WCHAR *b = wcsrchr(out, L'/');
    if (!b || (a && a > b)) b = a;
    if (b) *b = 0;
    if (out[0] && out[1] == L':' && !out[2]) {
        out[2] = L'\\';
        out[3] = 0;
    }
}

static int check_limit(const DropDlg *d)
{
    return d->checkable < WIN_DROP_CHECK_MAX ? d->checkable
                                             : WIN_DROP_CHECK_MAX;
}

static int checked_count(HWND list, const DropDlg *d)
{
    int n = 0;
    for (int i = 0; i < d->count; i++)
        if (!d->items[i].is_dir && ListView_GetCheckState(list, i)) n++;
    return n;
}

static void update_buttons(HWND hdlg, const DropDlg *d)
{
    HWND list = GetDlgItem(hdlg, IDC_DROP_LIST);
    int n = checked_count(list, d);
    int limit = check_limit(d);

    WCHAR text[64];
    swprintf(text, ARRAYSIZE(text), L"Open (%d)", n);
    SetDlgItemTextW(hdlg, IDOK, text);
    EnableWindow(GetDlgItem(hdlg, IDOK), n > 0);

    const WCHAR *cap = (limit > 0 && n == limit)
        ? L"Clear All"
        : (d->checkable > WIN_DROP_CHECK_MAX ? L"Select First 32"
                                             : L"Select All");
    SetDlgItemTextW(hdlg, IDC_DROP_SELECT_ALL, cap);

    int folders = d->count - d->checkable;
    if (folders > 0)
        swprintf(text, ARRAYSIZE(text),
                 L"Files to open - %d selected of %d file(s); %d folder(s) skipped",
                 n, d->checkable, folders);
    else
        swprintf(text, ARRAYSIZE(text),
                 L"Files to open - %d selected of %d file(s)",
                 n, d->checkable);
    SetDlgItemTextW(hdlg, IDC_DROP_COUNT, text);
}

static void set_all(HWND list, DropDlg *d, bool check)
{
    int limit = check_limit(d);
    int on = 0;
    for (int i = 0; i < d->count; i++) {
        if (d->items[i].is_dir) continue;
        bool mark = check && on < limit;
        if (mark) on++;
        ListView_SetItemState(list, i, INDEXTOSTATEIMAGEMASK(mark ? 2 : 1),
                              LVIS_STATEIMAGEMASK);
    }
}

static void populate(HWND hdlg, HWND list, DropDlg *d)
{
    ListView_SetExtendedListViewStyle(
        list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER
            | LVS_EX_INFOTIP);
    if (win_chrome_is_dark()) {
        const WinChromeColors *c = win_chrome_colors();
        SetWindowTheme(list, L"DarkMode_Explorer", NULL);
        ListView_SetBkColor(list, c->ctrl);
        ListView_SetTextBkColor(list, c->ctrl);
        ListView_SetTextColor(list, c->text);
    }
    SendMessageW(list, WM_SETFONT,
                 (WPARAM)SendMessageW(hdlg, WM_GETFONT, 0, 0), TRUE);
    SetWindowTextW(list, L"Files to open");

    LVCOLUMNW col;
    memset(&col, 0, sizeof col);
    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.pszText = (LPWSTR)L"Name";
    col.cx = 200;
    ListView_InsertColumn(list, 0, &col);
    col.pszText = (LPWSTR)L"Folder";
    col.cx = 160;
    ListView_InsertColumn(list, 1, &col);

    RECT rc;
    GetClientRect(list, &rc);
    int width = rc.right - rc.left;
    if (width > 80) {
        int name = width * 55 / 100;
        int folder = width - name - GetSystemMetrics(SM_CXVSCROLL) - 4;
        if (folder < 40) {
            name = width - 60;
            folder = 60;
        }
        ListView_SetColumnWidth(list, 0, name);
        ListView_SetColumnWidth(list, 1, folder);
    }

    for (int i = 0; i < d->count; i++) {
        WCHAR folder[MAX_PATH];
        folder_of(d->items[i].path, folder);

        LVITEMW it;
        memset(&it, 0, sizeof it);
        it.mask = LVIF_TEXT | LVIF_PARAM;
        it.iItem = i;
        it.pszText = (LPWSTR)leaf_of(d->items[i].path);
        it.lParam = i;
        int idx = ListView_InsertItem(list, &it);
        if (idx < 0) continue;
        ListView_SetItemText(list, idx, 1, folder);
        int img = d->items[i].is_dir ? 0 : (d->checked[i] ? 2 : 1);
        ListView_SetItemState(list, idx, INDEXTOSTATEIMAGEMASK(img),
                              LVIS_STATEIMAGEMASK);
    }
    d->initializing = false;
    win_log(WIN_LOG_INFO, "drop dialog: %d items, %d checked",
            d->count, checked_count(list, d));
}

static INT_PTR CALLBACK drop_proc(HWND hdlg, UINT msg, WPARAM wp, LPARAM lp)
{
    DropDlg *d = (DropDlg *)GetWindowLongPtrW(hdlg, DWLP_USER);

    switch (msg) {
    case WM_INITDIALOG:
        d = (DropDlg *)lp;
        if (!d) return FALSE;
        SetWindowLongPtrW(hdlg, DWLP_USER, (LONG_PTR)d);
        d->initializing = true;
        populate(hdlg, GetDlgItem(hdlg, IDC_DROP_LIST), d);
        win_chrome_theme_window(hdlg);
        update_buttons(hdlg, d);
        SetFocus(GetDlgItem(hdlg, IDC_DROP_LIST));
        return FALSE;

    case WM_NOTIFY: {
        if (!d) break;
        NMHDR *h = (NMHDR *)lp;
        if (h->idFrom != IDC_DROP_LIST) break;
        HWND list = GetDlgItem(hdlg, IDC_DROP_LIST);

        if (h->code == LVN_ITEMCHANGING) {
            if (d->initializing) break;
            NMLISTVIEW *nm = (NMLISTVIEW *)lp;
            if ((nm->uChanged & LVIF_STATE)
                && ((nm->uOldState ^ nm->uNewState) & LVIS_STATEIMAGEMASK)) {
                int idx = (int)nm->lParam;
                int old_img = (int)((nm->uOldState & LVIS_STATEIMAGEMASK) >> 12);
                int new_img = (int)((nm->uNewState & LVIS_STATEIMAGEMASK) >> 12);
                bool veto = idx < 0 || idx >= d->count
                         || d->items[idx].is_dir
                         || (new_img == 2 && old_img != 2
                             && checked_count(list, d) >= WIN_DROP_CHECK_MAX);
                if (veto) {
                    win_log(WIN_LOG_INFO,
                            "drop dialog: veto item %d %d -> %d (count %d)",
                            idx, old_img, new_img, checked_count(list, d));
                    SetWindowLongPtrW(hdlg, DWLP_MSGRESULT, TRUE);
                    return TRUE;
                }
            }
        } else if (h->code == LVN_ITEMCHANGED) {
            update_buttons(hdlg, d);
        } else if (h->code == NM_CUSTOMDRAW) {
            NMLVCUSTOMDRAW *cd = (NMLVCUSTOMDRAW *)lp;
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) {
                SetWindowLongPtrW(hdlg, DWLP_MSGRESULT, CDRF_NOTIFYITEMDRAW);
                return TRUE;
            }
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                SetWindowLongPtrW(hdlg, DWLP_MSGRESULT,
                                  CDRF_NOTIFYSUBITEMDRAW);
                return TRUE;
            }
            if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                int idx = (int)cd->nmcd.lItemlParam;
                LRESULT result = CDRF_DODEFAULT;
                if (idx >= 0 && idx < d->count && d->items[idx].is_dir) {
                    cd->clrText = win_chrome_is_dark()
                        ? win_chrome_colors()->disabled
                        : GetSysColor(COLOR_GRAYTEXT);
                    result = CDRF_NEWFONT;
                }
                SetWindowLongPtrW(hdlg, DWLP_MSGRESULT, result);
                return TRUE;
            }
        } else if (h->code == LVN_KEYDOWN) {
            NMLVKEYDOWN *kd = (NMLVKEYDOWN *)lp;
            if (kd->wVKey == L'A'
                && (GetKeyState(VK_CONTROL) & 0x8000)) {
                int n = checked_count(list, d);
                set_all(list, d, n < check_limit(d));
                update_buttons(hdlg, d);
                SetWindowLongPtrW(hdlg, DWLP_MSGRESULT, 0);
                return TRUE;
            }
        } else if (h->code == LVN_GETINFOTIPW) {
            NMLVGETINFOTIPW *tip = (NMLVGETINFOTIPW *)lp;
            if (tip->iItem >= 0 && tip->iItem < d->count && tip->pszText
                && tip->cchTextMax > 0) {
                wcsncpy(tip->pszText, d->items[tip->iItem].path,
                        (size_t)tip->cchTextMax - 1);
                tip->pszText[tip->cchTextMax - 1] = 0;
            }
        }
        break;
    }

    case WM_COMMAND:
        if (!d) break;
        switch (LOWORD(wp)) {
        case IDOK: {
            HWND list = GetDlgItem(hdlg, IDC_DROP_LIST);
            if (checked_count(list, d) == 0) return TRUE;
            d->out_count = 0;
            for (int i = 0; i < d->count; i++) {
                bool on = !d->items[i].is_dir
                       && ListView_GetCheckState(list, i) != 0;
                d->checked[i] = on;
                if (on) d->out_count++;
            }
            EndDialog(hdlg, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(hdlg, IDCANCEL);
            return TRUE;
        case IDC_DROP_SELECT_ALL: {
            HWND list = GetDlgItem(hdlg, IDC_DROP_LIST);
            int n = checked_count(list, d);
            set_all(list, d, n < check_limit(d));
            update_buttons(hdlg, d);
            return TRUE;
        }
        }
        break;

    case WM_CLOSE:
        EndDialog(hdlg, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

bool win_dlg_drop(HWND owner, HINSTANCE inst, const WinDropItem *items,
                  int count, bool *checked, int *out_count)
{
    if (!inst || !items || count <= 0 || !checked) return false;
    DropDlg d;
    memset(&d, 0, sizeof d);
    d.items = items;
    d.count = count;
    d.checked = checked;
    d.checkable = win_drop_file_count(items, count);

    INT_PTR rc = DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_DROP_LIST),
                                 owner, drop_proc, (LPARAM)&d);
    if (rc != IDOK) return false;
    if (out_count) *out_count = d.out_count;
    return true;
}
