#define _CRT_SECURE_NO_WARNINGS
#include "win_dlg_open.h"
#include "win_enc_ui.h"
#include "win_file_type.h"
#include "dlg_ids.h"
#include "win_edit.h"
#include "win_log.h"
#include "win_file_io.h"
#include "win_vmem.h"
#include "win_doc_load.h"
#include "win_dlg_system.h"
#include "win_dlg_filters.h"
#include "win_toast.h"
#include "core/brd_detect.h"
#include "core/brd_doc.h"
#include "core/brd_file.h"
#include <commdlg.h>
#include <uxtheme.h>
#include <wchar.h>
#include <string.h>
#include <stdlib.h>

/*
 * Open dialog: legacy GetOpenFileName + custom template with the stc32
 * placeholder (bred3 scheme): the standard content docks into the
 * template rectangle, the right strip is the preview column (a real
 * Bred4EditCtrl from the template), the strip below stc32 holds the
 * charset row. The combo is live: WM_COMMAND reaches the hook, so the
 * preview re-decodes on every change. No windows are moved.
 */

/* ── per-hook state (module static: one dialog at a time) ───────────── */

typedef struct {
    BrdFile *file;
    BrdDoc  *doc;
} PreviewDoc;

/* Previews live in a private pool: wholesale-destroyed when the dialog
 * closes, the session pool never hosts anything but the session doc. */
static FloPool  *g_preview_pool;
static PreviewDoc g_prev;
static bool      g_detect;       /* checkbox state */
static bool      g_preview_ok;   /* layout sanity for the log */
static BrdEncoding g_manual_enc; /* the combo's encoding (UTF-8 init) */

static void empty_preview(HWND hdlg);

static void preview_close(PreviewDoc *p)
{
    if (p->doc)  { brd_doc_close(p->doc);   p->doc  = NULL; }
    if (p->file) { brd_file_close(p->file); p->file = NULL; }
}

/* Dock the new pair before releasing the old one: the pane never stands
 * without a document. Ownership moves into g_prev. */
static void preview_dock(HWND pv, PreviewDoc *next)
{
    win_edit_set_doc(pv, next->doc);
    preview_close(&g_prev);
    g_prev = *next;
    next->file = NULL;
    next->doc  = NULL;
}

/* stretch_preview — bred3's on_WM_SIZE: in screen coordinates
 * combo.top - preview.top is the full preview column height */
static void stretch_preview(HWND hdlg)
{
    HWND pv = GetDlgItem(hdlg, IDC_PREVIEW);
    HWND combo = GetDlgItem(hdlg, IDC_ENC_COMBO);
    if (!pv || !combo) return;
    RECT r, r2;
    GetWindowRect(combo, &r);
    GetWindowRect(pv, &r2);
    int h = r.top - r2.top;
    if (h > 0) g_preview_ok = true;
    SetWindowPos(pv, NULL, 0, 0, r2.right - r2.left, h,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void set_detected(HWND hdlg, const BrdFile *file, bool manual)
{
    WCHAR det[192];
    WCHAR nm[24];
    if (manual) {
        win_enc_name_w(g_manual_enc, nm, ARRAYSIZE(nm));
        swprintf(det, 192, L"Selected: %ls%s", nm,
                 file->bom_len ? L" (BOM bytes skipped)" : L"");
    } else {
        win_enc_name_w(file->encoding, nm, ARRAYSIZE(nm));
        swprintf(det, 192, L"Detected: %ls%s", nm,
                 file->bom_len ? L", BOM" : L"");
        /* soft deviation hint when the ext table disagrees */
        WCHAR ext_path[MAX_PATH];
        if (SendMessageW(GetParent(hdlg), CDM_GETFILEPATH, MAX_PATH,
                         (LPARAM)ext_path) > 0) {
            const WinFileType *type = win_file_type(ext_path);
            if (type->encoding_name && file->encoding != type->encoding) {
                WCHAR tail[64];
                swprintf(tail, 64, L" (type expects %ls)",
                         type->encoding_name);
                wcsncat(det, tail, 60);
                det[191] = 0;
            }
        }
    }
    SetWindowTextW(GetDlgItem(hdlg, IDC_ENC_DETECTED), det);
}

static void load_preview(HWND hdlg)
{
    HWND pv = GetDlgItem(hdlg, IDC_PREVIEW);
    if (!pv || !g_preview_pool) return;

    WCHAR path[MAX_PATH];
    path[0] = 0;
    if (!SendMessageW(GetParent(hdlg), CDM_GETFILEPATH, MAX_PATH,
                      (LPARAM)path) || !path[0]) {
        empty_preview(hdlg);
        return;
    }

    /* a folder or an incomplete typed path is not a preview candidate:
     * CreateFileW would fail on a directory and the WRN would be noise */
    DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES
        || (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        empty_preview(hdlg);
        return;
    }

    HANDLE h = CreateFileW(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        win_log(WIN_LOG_WARN, "open-dlg: read failed: %ls", path);
        empty_preview(hdlg);
        return;
    }
    LARGE_INTEGER sz = { 0 };
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0) {
        CloseHandle(h);
        empty_preview(hdlg);
        return;
    }
    size_t n = (unsigned long long)sz.QuadPart < BRD_DETECT_SLICE
             ? (size_t)sz.QuadPart : BRD_DETECT_SLICE;
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    DWORD rd = 0;
    if (buf && !ReadFile(h, buf, (DWORD)n, &rd, NULL)) rd = 0;
    if (!buf) {
        CloseHandle(h);
        empty_preview(hdlg);
        return;
    }
    CloseHandle(h);
    buf[rd] = 0;
    buf[rd + 1] = 0;

    BrdEncHint hint = win_file_type_hint(path);
    BrdEncoding enc = BRD_ENC_UTF8;
    if (g_detect) {
        enc = brd_detect_no_bom(buf, rd, hint);
    } else {
        enc = g_manual_enc;
    }

    /* a preview cut mid-unit must not render a phantom escape; auto
     * respects a BOM, a manual pick forces its encoding */
    if ((unsigned long long)sz.QuadPart > rd) {
        uint8_t bom_len = 0;
        BrdEncoding bom_enc = brd_file_detect_bom(buf, rd, &bom_len);
        BrdEncoding trim_enc = (g_detect && bom_len) ? bom_enc : enc;
        rd = (DWORD)brd_file_slice_complete_len(trim_enc, buf, rd);
    }

    WinLoadedDoc ld;
    WinDocLoadStatus status = win_doc_build_from_mem(
        buf, rd, g_detect ? BRD_ENC_AUTO : (int)g_manual_enc,
        hint, g_preview_pool, &ld);
    if (status != WIN_DOC_LOAD_OK) {
        win_doc_loaded_close(&ld);
        empty_preview(hdlg);
        return;
    }

    PreviewDoc next = { ld.file, ld.doc };
    preview_dock(pv, &next);
    set_detected(hdlg, g_prev.file, !g_detect);
    win_log(WIN_LOG_INFO,
            "open-dlg: preview %ls (%Iu bytes, %d lines, enc %d)",
            path, rd, g_prev.doc->line_count, (int)g_prev.file->encoding);
}

static void preview_clear(HWND pv)
{
    if (pv) win_edit_set_doc(pv, NULL);
    preview_close(&g_prev);
}

static void empty_preview(HWND hdlg)
{
    HWND pv = GetDlgItem(hdlg, IDC_PREVIEW);
    SetWindowTextW(GetDlgItem(hdlg, IDC_ENC_DETECTED), L"");
    if (!pv) return;
    static uint8_t empty[2] = { 0, 0 };

    WinLoadedDoc ld;
    if (win_doc_build_from_mem(empty, 0, BRD_ENC_AUTO, BRD_HINT_NONE,
                               g_preview_pool, &ld) != WIN_DOC_LOAD_OK) {
        win_doc_loaded_close(&ld);
        preview_clear(pv);
        return;
    }
    PreviewDoc next = { ld.file, ld.doc };
    preview_dock(pv, &next);
    win_edit_set_preview(pv, true);
}

static UINT_PTR CALLBACK open_hook(HWND hdlg, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG:
        EnableThemeDialogTexture(GetParent(hdlg), ETDT_ENABLE);
        {
            HWND combo = GetDlgItem(hdlg, IDC_ENC_COMBO);
            const BrdEncoding *list;
            size_t n = 0;
            brd_enc_list(&list, &n);
            for (size_t i = 0; i < n; i++) {
                WCHAR nm[24];
                win_enc_name_w(list[i], nm, ARRAYSIZE(nm));
                SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)nm);
            }
            g_manual_enc = BRD_ENC_UTF8;
            SendMessageW(combo, CB_SETCURSEL,
                         win_enc_combo_index(g_manual_enc), 0);
            HWND chk = GetDlgItem(hdlg, IDC_AUTO_DETECT);
            SendMessageW(chk, BM_SETCHECK, BST_CHECKED, 0);
            EnableWindow(combo, FALSE);
            SetWindowTextW(GetDlgItem(hdlg, IDC_ENC_DETECTED), L"");

            empty_preview(hdlg);
            g_detect = true;
        }
        return 0;
    case WM_SIZE:
        stretch_preview(hdlg);
        return 0;
    case WM_NOTIFY: {
        OFNOTIFYW *on = (OFNOTIFYW *)lp;
        if (on->hdr.code == CDN_INITDONE) {
            g_preview_ok = false;
            stretch_preview(hdlg);
            win_log(WIN_LOG_INFO,
                    "open-dlg: initdone (stretch %d)", (int)g_preview_ok);
        } else if (on->hdr.code == CDN_SELCHANGE) {
            load_preview(hdlg);
        }
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_ENC_COMBO:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                g_detect = false;
                SendMessageW(GetDlgItem(hdlg, IDC_AUTO_DETECT),
                             BM_SETCHECK, BST_UNCHECKED, 0);
                g_manual_enc = win_enc_at_combo_index(
                    (int)SendMessageW((HWND)lp, CB_GETCURSEL, 0, 0));
                load_preview(hdlg);
            }
            break;
        case IDC_AUTO_DETECT:
            if (HIWORD(wp) == BN_CLICKED) {
                g_detect = SendMessageW((HWND)lp, BM_GETCHECK, 0, 0)
                           == BST_CHECKED;
                EnableWindow(GetDlgItem(hdlg, IDC_ENC_COMBO), !g_detect);
                load_preview(hdlg);
            }
            break;
        }
        return 0;
    }
    return 0;
}

bool win_dlg_open_file(HWND owner, WCHAR *out_path,
                       int *out_encoding, const WCHAR *initial_dir,
                       bool system_dialog)
{
    if (system_dialog) {
        WinDlgSysResult result = win_dlg_sys_open(
            owner, out_path, MAX_PATH, initial_dir, out_encoding);
        if (result == WIN_DLG_SYS_OK) {
            win_log(WIN_LOG_INFO, "system open-dlg -> %ls (enc %d)",
                    out_path, *out_encoding);
            return true;
        }
        if (result == WIN_DLG_SYS_CANCEL) return false;
        if (result == WIN_DLG_SYS_TOO_LONG) {
            win_toast_show(L"The selected path is too long.");
            return false;
        }
        win_log(WIN_LOG_WARN,
                "system open-dlg failed; using the built-in dialog");
    }

    g_preview_pool = flo_pool_create(512, win_vmem_ops());
    g_detect = true;
    g_manual_enc = BRD_ENC_UTF8;
    g_preview_ok = false;

    WCHAR path[MAX_PATH];
    path[0] = 0;
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize   = sizeof ofn;
    ofn.hwndOwner     = owner;
    ofn.hInstance     = (HINSTANCE)GetModuleHandleW(NULL);
    ofn.lpstrFilter   = win_dlg_filter_legacy_spec();
    ofn.lpstrFile     = path;
    ofn.nMaxFile      = MAX_PATH;
    ofn.nFilterIndex  = (DWORD)win_dlg_filter_default_index(false) + 1;
    ofn.lpstrInitialDir = initial_dir;
    ofn.lpfnHook      = open_hook;
    ofn.lpTemplateName = MAKEINTRESOURCEW(IDD_OPEN_PREVIEW);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY |
                OFN_EXPLORER | OFN_ENABLESIZING | OFN_ENABLEHOOK |
                OFN_ENABLETEMPLATE | OFN_NOCHANGEDIR;

    BOOL ok = GetOpenFileNameW(&ofn);
    bool chosen = ok && path[0];
    if (chosen) {
        wcsncpy(out_path, path, MAX_PATH - 1);
        out_path[MAX_PATH - 1] = 0;
        *out_encoding = g_detect ? BRD_ENC_AUTO : (int)g_manual_enc;
        win_log(WIN_LOG_INFO, "open-dlg -> %ls (enc %d)",
                out_path, *out_encoding);
    } else {
        win_log(WIN_LOG_INFO, "open-dlg -> <cancel>");
    }
    preview_close(&g_prev);
    flo_pool_destroy(g_preview_pool);
    g_preview_pool = NULL;
    return chosen;
}