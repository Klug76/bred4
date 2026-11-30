#include "win_dlg_save.h"
#include "win_enc_ui.h"
#include "dlg_ids.h"
#include "win_log.h"
#include "win_dlg_system.h"
#include "win_dlg_filters.h"
#include "win_toast.h"
#include "core/brd_file.h"
#include <commdlg.h>
#include <dlgs.h>
#include <uxtheme.h>
#include <string.h>

/*
 * Save As dialog (GetSaveFileName + stc32 template). Extension-conflict
 * warnings are toasts on the win_main side; the dialog only collects the
 * encoding/EOL/BOM choice.
 */

/* EOL choices are dialog semantics (NONE = "As-is"), so this small
 * table lives here; encodings come from the core's brd_enc_list. */
static const struct { BrdEol eol; const WCHAR *name; } k_eols[] = {
    { BRD_EOL_NONE, L"As-is" }, { BRD_EOL_LF, L"LF" },
    { BRD_EOL_CRLF, L"CRLF" },  { BRD_EOL_CR, L"CR" },
};

/* set by the caller before ShowDialog */
static BrdEncoding   g_cur_enc;     /* the file's current encoding */
static bool          g_cur_bom;     /* its current BOM state */

/* the only dialog state: typed values, no combo indices stored */
static BrdEncoding   g_saved_enc;
static BrdEol        g_saved_eol;
static bool          g_bom_checked;
static bool          g_saved_bom;

/* encodings able to carry a BOM: UTF-8 and UTF-16 */
static bool bom_capable(BrdEncoding e)
{
    return e == BRD_ENC_UTF8 || e == BRD_ENC_UTF16_LE
        || e == BRD_ENC_UTF16_BE;
}

static BrdEncoding combo_cur_enc(HWND hdlg)
{
    return win_enc_at_combo_index((int)SendMessageW(
        GetDlgItem(hdlg, IDC_S_ENC_COMBO), CB_GETCURSEL, 0, 0));
}

static BrdEol combo_cur_eol(HWND hdlg)
{
    int i = (int)SendMessageW(GetDlgItem(hdlg, IDC_S_EOL_COMBO),
                              CB_GETCURSEL, 0, 0);
    return (i >= 0 && (size_t)i < ARRAYSIZE(k_eols)) ? k_eols[i].eol
                                                     : BRD_EOL_NONE;
}

static bool bom_default_checked(BrdEncoding target)
{
    if (target == g_cur_enc) return g_cur_bom;   /* "keep as was" */
    return target != BRD_ENC_UTF8;               /* UTF-16: on; UTF-8: off */
}

static void sync_controls(HWND hdlg)
{
    BOOL bom_en = bom_capable(g_saved_enc);
    EnableWindow(GetDlgItem(hdlg, IDC_S_BOM), bom_en);
    if (!bom_en) g_bom_checked = false;
    SendMessageW(GetDlgItem(hdlg, IDC_S_BOM), BM_SETCHECK,
                 g_bom_checked ? BST_CHECKED : BST_UNCHECKED, 0);
}

static UINT_PTR CALLBACK save_hook(HWND hdlg, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG:
        EnableThemeDialogTexture(GetParent(hdlg), ETDT_ENABLE);
        {
            HWND combo = GetDlgItem(hdlg, IDC_S_ENC_COMBO);
            const BrdEncoding *list;
            size_t n = 0;
            brd_enc_list(&list, &n);
            for (size_t i = 0; i < n; i++) {
                WCHAR nm[24];
                win_enc_name_w(list[i], nm, ARRAYSIZE(nm));
                SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)nm);
            }
            HWND eol = GetDlgItem(hdlg, IDC_S_EOL_COMBO);
            for (size_t i = 0; i < ARRAYSIZE(k_eols); i++)
                SendMessageW(eol, CB_ADDSTRING, 0,
                             (LPARAM)k_eols[i].name);

            g_saved_enc = g_cur_enc;
            g_saved_eol = BRD_EOL_NONE;
            SendMessageW(combo, CB_SETCURSEL,
                         win_enc_combo_index(g_saved_enc), 0);
            SendMessageW(eol, CB_SETCURSEL, 0, 0);
            g_bom_checked = bom_default_checked(g_cur_enc);
            g_saved_bom = g_bom_checked;
            sync_controls(hdlg);
        }
        return 0;
    case WM_NOTIFY: {
        OFNOTIFYW *on = (OFNOTIFYW *)lp;
        if (on->hdr.code == CDN_FILEOK) {
            /* read the live combo state at OK time (the combos are live) */
            g_saved_enc = combo_cur_enc(hdlg);
            g_saved_eol = combo_cur_eol(hdlg);
            g_bom_checked = SendMessageW(GetDlgItem(hdlg, IDC_S_BOM),
                                         BM_GETCHECK, 0, 0) == BST_CHECKED;
            g_saved_bom = g_bom_checked;
        } else if (on->hdr.code == CDN_TYPECHANGE) {
            HWND parent = GetParent(hdlg);
            HWND combo = GetDlgItem(parent, cmb1);
            int index = combo
                            ? (int)SendMessageW(combo, CB_GETCURSEL, 0, 0)
                            : -1;
            if (index < 0 && on->lpOFN)
                index = (int)on->lpOFN->nFilterIndex - 1;
            size_t count = 0;
            const WinDlgFilter *filters = win_dlg_filters(&count);
            if (index >= 0 && (size_t)index < count)
                SendMessageW(parent, CDM_SETDEFEXT, 0,
                             (LPARAM)filters[index].def_ext);
        }
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_S_ENC_COMBO:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                g_saved_enc = combo_cur_enc(hdlg);
                /* retargeting: BOM default flips per the rules of the day */
                g_bom_checked = bom_default_checked(g_saved_enc);
                sync_controls(hdlg);
            }
            break;
        case IDC_S_EOL_COMBO:
            if (HIWORD(wp) == CBN_SELCHANGE)
                g_saved_eol = combo_cur_eol(hdlg);
            break;
        case IDC_S_BOM:
            if (HIWORD(wp) == BN_CLICKED)
                g_bom_checked = SendMessageW((HWND)lp, BM_GETCHECK, 0, 0)
                                == BST_CHECKED;
            break;
        }
        return 0;
    }
    return 0;
}

bool win_dlg_save_as(HWND owner, WCHAR *path, BrdEncoding *out_encoding,
                     BrdEol *out_eol, bool *out_bom, bool system_dialog)
{
    if (system_dialog) {
        WinDlgSysResult result = win_dlg_sys_save(
            owner, path, MAX_PATH, out_encoding, out_eol, out_bom);
        if (result == WIN_DLG_SYS_OK) {
            if (*out_bom && !bom_capable(*out_encoding)) *out_bom = false;
            win_log(WIN_LOG_INFO,
                    "system save-as -> %ls (enc %d eol %d bom %d)",
                    path, (int)*out_encoding, (int)*out_eol, (int)*out_bom);
            return true;
        }
        if (result == WIN_DLG_SYS_CANCEL) return false;
        if (result == WIN_DLG_SYS_TOO_LONG) {
            win_toast_show(L"The selected path is too long.");
            return false;
        }
        win_log(WIN_LOG_WARN,
                "system save-as failed; using the built-in dialog");
    }

    const WinDlgFilter *filters = win_dlg_filters(NULL);
    size_t filter_index = win_dlg_filter_default_index(true);

    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize   = sizeof ofn;
    ofn.hwndOwner     = owner;
    ofn.hInstance     = (HINSTANCE)GetModuleHandleW(NULL);
    ofn.lpstrFile     = path;
    ofn.nMaxFile      = MAX_PATH;
    ofn.nFilterIndex  = (DWORD)filter_index + 1;
    ofn.lpstrDefExt   = filters[filter_index].def_ext;
    ofn.lpstrFilter   = win_dlg_filter_legacy_spec();
    ofn.lpfnHook      = save_hook;
    ofn.lpTemplateName = MAKEINTRESOURCEW(IDD_SAVE_META);
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_EXPLORER
              | OFN_ENABLESIZING | OFN_ENABLEHOOK | OFN_ENABLETEMPLATE
              | OFN_NOCHANGEDIR;

    if (!GetSaveFileNameW(&ofn) || !path[0]) {
        DWORD err = CommDlgExtendedError();
        if (err)
            win_log(WIN_LOG_ERROR,
                    "save-as dialog failed: commdlg err %lu", err);
        else
            win_log(WIN_LOG_INFO, "save-as -> <cancel>");
        return false;
    }
    *out_encoding = g_saved_enc;
    *out_eol      = g_saved_eol;
    *out_bom      = g_saved_bom && bom_capable(g_saved_enc);
    win_log(WIN_LOG_INFO, "save-as -> %ls (enc %d eol %d bom %d)",
            path, (int)*out_encoding, (int)*out_eol, (int)*out_bom);
    return true;
}

/* call before each dialog run so the hook sees the current state */
void win_dlg_save_context(BrdEncoding cur_enc, bool cur_bom)
{
    g_cur_enc = cur_enc;
    g_cur_bom = cur_bom;
}