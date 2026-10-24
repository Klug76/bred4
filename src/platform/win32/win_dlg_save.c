#include "win_dlg_save.h"
#include "dlg_ids.h"
#include "win_dlg_open.h"
#include "win_log.h"
#include "core/brd_file.h"
#include "core/brd_save.h"
#include "core/brd_doc.h"
#include <commdlg.h>
#include <uxtheme.h>
#include <wchar.h>
#include <string.h>
#include <stdlib.h>

/*
 * Save As dialog (GetSaveFileName + stc32 template). The hook keeps the
 * dialog open when the escape-of-old-encoding rule blocks the chosen
 * encoding; extension-conflict warnings are toasts on the win_main side.
 */

/* EOL choices are dialog semantics (NONE = "As-is"), so this small
 * table lives here; encodings come from the core's brd_enc_list. */
static const struct { BrdEol eol; const WCHAR *name; } k_eols[] = {
    { BRD_EOL_NONE, L"As-is" }, { BRD_EOL_LF, L"LF" },
    { BRD_EOL_CRLF, L"CRLF" },  { BRD_EOL_CR, L"CR" },
};

/* set by the caller before ShowDialog */
static const BrdDoc *g_doc;         /* for the escape-block check */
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

/* escape-of-old-encoding rule (D1 solution): switching the encoding is
 * blocked while escapes exist; serialize in count mode reports them */
static bool enc_change_blocked(void)
{
    if (g_saved_enc == g_cur_enc || !g_doc) return false;
    BrdSaveOpts o = { g_saved_enc, BRD_EOL_NONE, false };
    size_t len = 0;
    BrdSaveStats st = { 0, -1, false };
    BrdDoc *doc = (BrdDoc *)g_doc;
    uint8_t *probe = brd_doc_serialize(doc, &o, &len, &st);
    free(probe);
    return st.has_escapes;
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
            for (size_t i = 0; i < n; i++)
                SendMessageW(combo, CB_ADDSTRING, 0,
                             (LPARAM)win_dlg_enc_name_w(list[i]));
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
            /* read the live combo state at OK time (the combos are live)
             * and validate: the escape rule may hold the dialog open */
            g_saved_enc = combo_cur_enc(hdlg);
            g_saved_eol = combo_cur_eol(hdlg);
            g_bom_checked = SendMessageW(GetDlgItem(hdlg, IDC_S_BOM),
                                         BM_GETCHECK, 0, 0) == BST_CHECKED;
            g_saved_bom = g_bom_checked;
            if (enc_change_blocked()) {
                WCHAR text[256];
                swprintf(text, 256,
                    L"This file contains undecodable bytes (%ls). Converting "
                    L"to %ls would lose them.\n"
                    L"Keep %ls or save to the same encoding.",
                    win_dlg_enc_name_w(g_cur_enc),
                    win_dlg_enc_name_w(g_saved_enc),
                    win_dlg_enc_name_w(g_cur_enc));
                MessageBoxW(hdlg, text, L"Bred4",
                            MB_OK | MB_ICONWARNING);
                SetWindowLongPtrW(hdlg, DWLP_MSGRESULT, 1);
                return 0;
            }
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
                     BrdEol *out_eol, bool *out_bom)
{
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize   = sizeof ofn;
    ofn.hwndOwner     = owner;
    ofn.hInstance     = (HINSTANCE)GetModuleHandleW(NULL);
    ofn.lpstrFile     = path;
    ofn.nMaxFile      = MAX_PATH;
    ofn.nFilterIndex  = 1;
    ofn.lpstrDefExt   = L".txt";
    ofn.lpstrFilter   = L"All files\0*.*\0Text\0*.txt;*.md;*.json\0";
    ofn.lpfnHook      = save_hook;
    ofn.lpTemplateName = MAKEINTRESOURCEW(IDD_SAVE_META);
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_EXPLORER
              | OFN_ENABLESIZING | OFN_ENABLEHOOK | OFN_ENABLETEMPLATE;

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
void win_dlg_save_context(const BrdDoc *doc, BrdEncoding cur_enc,
                          bool cur_bom)
{
    g_doc = doc;
    g_cur_enc = cur_enc;
    g_cur_bom = cur_bom;
}